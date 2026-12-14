#include "NoxCore/Navigation/SceneNavigation.h"

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/DynamicMesh.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Spline/SplineMeshBuilder.h"
#include "NoxCore/Voxel/VoxelCollision.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>

namespace Nox
{
    namespace
    {
        void AppendWorldBoxTriangles(NavInputGeometry3D& geo, const glm::dmat4& worldMat, const glm::dvec3& halfExtents)
        {
            const uint32_t base = static_cast<uint32_t>(geo.Positions.size());
            const glm::dvec3 corners[8] = {
                { -halfExtents.x, -halfExtents.y, -halfExtents.z },
                {  halfExtents.x, -halfExtents.y, -halfExtents.z },
                {  halfExtents.x, -halfExtents.y,  halfExtents.z },
                { -halfExtents.x, -halfExtents.y,  halfExtents.z },
                { -halfExtents.x,  halfExtents.y, -halfExtents.z },
                {  halfExtents.x,  halfExtents.y, -halfExtents.z },
                {  halfExtents.x,  halfExtents.y,  halfExtents.z },
                { -halfExtents.x,  halfExtents.y,  halfExtents.z }
            };
            for (const glm::dvec3& c : corners)
                geo.Positions.push_back(glm::dvec3(worldMat * glm::dvec4(c, 1.0)));

            const uint32_t idx[] = {
                4, 7, 6, 4, 6, 5,
                0, 1, 2, 0, 2, 3,
                0, 4, 5, 0, 5, 1,
                3, 2, 6, 3, 6, 7,
                0, 3, 7, 0, 7, 4,
                1, 5, 6, 1, 6, 2
            };
            for (uint32_t i : idx)
                geo.Indices.push_back(base + i);
        }

        void ComputeWorldAABB(const glm::dmat4& worldMat, const glm::dvec3& halfExtents, glm::dvec3& outMin, glm::dvec3& outMax)
        {
            outMin = glm::dvec3(std::numeric_limits<double>::max());
            outMax = glm::dvec3(std::numeric_limits<double>::lowest());
            for (int sx = -1; sx <= 1; sx += 2)
            {
                for (int sy = -1; sy <= 1; sy += 2)
                {
                    for (int sz = -1; sz <= 1; sz += 2)
                    {
                        const glm::dvec3 p = glm::dvec3(worldMat * glm::dvec4(sx * halfExtents.x, sy * halfExtents.y, sz * halfExtents.z, 1.0));
                        outMin = glm::min(outMin, p);
                        outMax = glm::max(outMax, p);
                    }
                }
            }
        }
    }

    NavAgentProfile SceneNavigation::ProfileFromBounds(const NavBoundsComponent& bounds)
    {
        NavAgentProfile p;
        p.Name = "Default";
        p.RadiusMeters = std::max(bounds.AgentRadiusMeters, 0.05f);
        p.HeightMeters = std::max(bounds.AgentHeightMeters, 0.2f);
        p.MaxClimbMeters = std::max(bounds.MaxClimbMeters, 0.0f);
        p.MaxSlopeDegrees = std::clamp(bounds.MaxSlopeDegrees, 1.0f, 89.0f);
        p.TileSizeMeters = std::max(bounds.TileSizeMeters, 4.0f);
        p.CellSizeMeters = std::max(bounds.CellSizeMeters, 0.05f);
        p.CellHeightMeters = std::max(bounds.CellSizeMeters, 0.05f);
        return p;
    }

    void SceneNavigation::CollectGeometry3D(
        Scene& scene,
        const NavBoundsComponent& bounds,
        const glm::dmat4& boundsWorldMatrix,
        NavInputGeometry3D& outGeo)
    {
        outGeo = {};
        ComputeWorldAABB(boundsWorldMatrix, glm::dvec3(bounds.HalfExtents), outGeo.BoundsMin, outGeo.BoundsMax);

        const std::filesystem::path assetDir = Project::GetActive() ? Project::GetActiveAssetDirectory() : std::filesystem::path();

        // 1. Static meshes & dynamic meshes (excluding dynamic RigidBody3D and NavAgent/NavObstacle entities).
        if (bounds.IncludeStaticMeshes)
        {
            auto view = scene.GetAllEntitiesWith<WorldTransformComponent, MeshComponent>();
            for (auto entityHandle : view)
            {
                Entity entity(entityHandle, &scene);
                if (entity.HasComponent<InactiveInHierarchyComponent>() ||
                    entity.HasComponent<NavAgentComponent>() ||
                    entity.HasComponent<NavObstacleComponent>())
                    continue;
                if (entity.HasComponent<RigidBody3DComponent>() &&
                    entity.GetComponent<RigidBody3DComponent>().Type != RigidBody3DComponent::BodyType::Static)
                    continue;

                const auto& wtc = view.get<WorldTransformComponent>(entityHandle);
                const auto& mc = view.get<MeshComponent>(entityHandle);
                if (mc.Mesh == 0)
                    continue;

                // DynamicMeshes (procedural spline meshes, voxel pieces, script meshes)
                if (const auto* dynTris = DynamicMeshes::GetTriangles(mc.Mesh))
                {
                    const uint32_t base = static_cast<uint32_t>(outGeo.Positions.size());
                    outGeo.Positions.reserve(outGeo.Positions.size() + dynTris->Positions.size());
                    for (const glm::vec3& p : dynTris->Positions)
                        outGeo.Positions.push_back(glm::dvec3(wtc.WorldMatrix * glm::dvec4(p, 1.0)));
                    outGeo.Indices.reserve(outGeo.Indices.size() + dynTris->Indices.size());
                    for (uint32_t idx : dynTris->Indices)
                        outGeo.Indices.push_back(base + idx);
                    continue;
                }

                // Cooked disk/pack StaticMesh or Mesh asset
                const AssetType type = AssetManager::GetAssetType(mc.Mesh);
                if ((type == AssetType::StaticMesh || type == AssetType::Mesh) && !assetDir.empty())
                {
                    const auto cooked = MeshImporter::ReadCookedMesh(assetDir, AssetManager::GetMetadata(mc.Mesh));
                    if (!cooked)
                        continue;

                    for (const MeshData& meshData : cooked->Submeshes)
                    {
                        for (size_t d = 0; d < meshData.Draws.size() && d < meshData.Bounds.size(); ++d)
                        {
                            if (meshData.Bounds[d].lodLevel != 0)
                                continue;
                            const shaderio::MeshletDraw& draw = meshData.Draws[d];
                            for (uint32_t t = 0; t < draw.triangleCount; ++t)
                            {
                                const uint32_t base = static_cast<uint32_t>(outGeo.Positions.size());
                                for (uint32_t c = 0; c < 3; ++c)
                                {
                                    const uint32_t vIdx = draw.globalVertexOffset +
                                        meshData.MeshletVertices[draw.vertexOffset + meshData.MeshletTriangles[draw.triangleOffset + t * 3 + c]];
                                    const glm::vec3 lp = meshData.Vertices[vIdx].pos;
                                    outGeo.Positions.push_back(glm::dvec3(wtc.WorldMatrix * glm::dvec4(lp, 1.0)));
                                    outGeo.Indices.push_back(base + c);
                                }
                            }
                        }
                    }
                }
            }

            // Fallback: static BoxCollider3DComponent / PlaneCollider3DComponent without a MeshComponent (e.g. invisible floors).
            auto boxView = scene.GetAllEntitiesWith<WorldTransformComponent, BoxCollider3DComponent>();
            for (auto entityHandle : boxView)
            {
                Entity entity(entityHandle, &scene);
                if (entity.HasComponent<InactiveInHierarchyComponent>() || entity.HasComponent<MeshComponent>() ||
                    entity.HasComponent<NavObstacleComponent>() || entity.HasComponent<NavAgentComponent>())
                    continue;
                if (entity.HasComponent<RigidBody3DComponent>() &&
                    entity.GetComponent<RigidBody3DComponent>().Type != RigidBody3DComponent::BodyType::Static)
                    continue;
                const auto& wtc = boxView.get<WorldTransformComponent>(entityHandle);
                const auto& bc = boxView.get<BoxCollider3DComponent>(entityHandle);
                AppendWorldBoxTriangles(outGeo, wtc.WorldMatrix, glm::dvec3(bc.HalfExtents));
            }
        }

        // 2. NavModifierComponent area boxes
        {
            auto modView = scene.GetAllEntitiesWith<WorldTransformComponent, NavModifierComponent>();
            for (auto entityHandle : modView)
            {
                Entity entity(entityHandle, &scene);
                if (entity.HasComponent<InactiveInHierarchyComponent>())
                    continue;
                const auto& wtc = modView.get<WorldTransformComponent>(entityHandle);
                const auto& mod = modView.get<NavModifierComponent>(entityHandle);
                NavAreaBoxModifier box;
                ComputeWorldAABB(wtc.WorldMatrix, glm::dvec3(mod.HalfExtents), box.Min, box.Max);
                box.AreaId = static_cast<NavAreaId>(std::min<uint32_t>(mod.AreaId, kNavAreaWalkable));
                outGeo.AreaModifiers.push_back(box);
            }
        }

        // 3. NavLinkComponent off-mesh connections
        {
            auto linkView = scene.GetAllEntitiesWith<WorldTransformComponent, NavLinkComponent>();
            for (auto entityHandle : linkView)
            {
                Entity entity(entityHandle, &scene);
                if (entity.HasComponent<InactiveInHierarchyComponent>())
                    continue;
                const auto& wtc = linkView.get<WorldTransformComponent>(entityHandle);
                const auto& link = linkView.get<NavLinkComponent>(entityHandle);
                NavOffMeshLinkDesc desc;
                desc.Start = glm::dvec3(wtc.WorldMatrix * glm::dvec4(link.StartOffset, 1.0));
                desc.End = glm::dvec3(wtc.WorldMatrix * glm::dvec4(link.EndOffset, 1.0));
                desc.RadiusMeters = std::max(link.RadiusMeters, 0.1f);
                desc.Bidirectional = link.Bidirectional;
                desc.AreaId = static_cast<NavAreaId>(std::min<uint32_t>(link.AreaId, kNavAreaWalkable));
                desc.Flags = kNavFlagOffMesh | kNavFlagWalk;
                outGeo.OffMeshLinks.push_back(desc);
            }
        }
    }

    void SceneNavigation::CollectGeometry2D(
        Scene& scene,
        const NavBoundsComponent& bounds,
        const glm::dmat4& boundsWorldMatrix,
        NavInputGeometry2D& outGeo)
    {
        outGeo = {};
        const bool isXY = (bounds.SpaceMode != NavSpaceMode::PlaneXZ);
        glm::dvec3 bMin, bMax;
        ComputeWorldAABB(boundsWorldMatrix, glm::dvec3(bounds.HalfExtents), bMin, bMax);

        outGeo.PlaneHeight = isXY ? boundsWorldMatrix[3].z : boundsWorldMatrix[3].y;
        outGeo.BoundsMin = isXY ? glm::dvec2(bMin.x, bMin.y) : glm::dvec2(bMin.x, bMin.z);
        outGeo.BoundsMax = isXY ? glm::dvec2(bMax.x, bMax.y) : glm::dvec2(bMax.x, bMax.z);

        // Outer walkable rectangle
        NavPolygon2D arena;
        arena.AreaId = kNavAreaWalkable;
        arena.Points = {
            { outGeo.BoundsMin.x, outGeo.BoundsMin.y },
            { outGeo.BoundsMax.x, outGeo.BoundsMin.y },
            { outGeo.BoundsMax.x, outGeo.BoundsMax.y },
            { outGeo.BoundsMin.x, outGeo.BoundsMax.y }
        };
        outGeo.WalkablePolygons.push_back(std::move(arena));

        auto to2D = [&](const glm::dvec3& p) -> glm::dvec2
        {
            return isXY ? glm::dvec2(p.x, p.y) : glm::dvec2(p.x, p.z);
        };

        if (bounds.Include2DColliders)
        {
            // Static BoxCollider2DComponent -> obstacle polygon
            auto boxView = scene.GetAllEntitiesWith<WorldTransformComponent, BoxCollider2DComponent>();
            for (auto entityHandle : boxView)
            {
                Entity entity(entityHandle, &scene);
                if (entity.HasComponent<InactiveInHierarchyComponent>() || entity.HasComponent<NavAgentComponent>())
                    continue;
                if (entity.HasComponent<RigidBody2DComponent>() &&
                    entity.GetComponent<RigidBody2DComponent>().Type != RigidBody2DComponent::BodyType::Static)
                    continue;
                const auto& wtc = boxView.get<WorldTransformComponent>(entityHandle);
                const auto& bc = boxView.get<BoxCollider2DComponent>(entityHandle);

                NavPolygon2D obs;
                obs.AreaId = kNavAreaNull;
                const glm::dvec2 off(bc.Offset.x, bc.Offset.y);
                const glm::dvec2 sz(bc.Size.x, bc.Size.y);
                const glm::dvec3 localCorners[4] = {
                    { off.x - sz.x, off.y - sz.y, 0.0 },
                    { off.x + sz.x, off.y - sz.y, 0.0 },
                    { off.x + sz.x, off.y + sz.y, 0.0 },
                    { off.x - sz.x, off.y + sz.y, 0.0 }
                };
                for (const glm::dvec3& lc : localCorners)
                    obs.Points.push_back(to2D(glm::dvec3(wtc.WorldMatrix * glm::dvec4(lc, 1.0))));
                outGeo.ObstaclePolygons.push_back(std::move(obs));
            }

            // Static CircleCollider2DComponent -> 12-gon obstacle polygon
            auto circleView = scene.GetAllEntitiesWith<WorldTransformComponent, CircleCollider2DComponent>();
            for (auto entityHandle : circleView)
            {
                Entity entity(entityHandle, &scene);
                if (entity.HasComponent<InactiveInHierarchyComponent>() || entity.HasComponent<NavAgentComponent>())
                    continue;
                if (entity.HasComponent<RigidBody2DComponent>() &&
                    entity.GetComponent<RigidBody2DComponent>().Type != RigidBody2DComponent::BodyType::Static)
                    continue;
                const auto& wtc = circleView.get<WorldTransformComponent>(entityHandle);
                const auto& cc = circleView.get<CircleCollider2DComponent>(entityHandle);

                NavPolygon2D obs;
                obs.AreaId = kNavAreaNull;
                constexpr int kSides = 12;
                constexpr double kTwoPi = 6.28318530717958647692;
                for (int i = 0; i < kSides; ++i)
                {
                    const double a = (kTwoPi * i) / kSides;
                    const glm::dvec3 lp(cc.Offset.x + std::cos(a) * cc.Radius, cc.Offset.y + std::sin(a) * cc.Radius, 0.0);
                    obs.Points.push_back(to2D(glm::dvec3(wtc.WorldMatrix * glm::dvec4(lp, 1.0))));
                }
                outGeo.ObstaclePolygons.push_back(std::move(obs));
            }

            // SplineCollider2DComponent (closed loops become solid obstacle polygons)
            auto splineColView = scene.GetAllEntitiesWith<WorldTransformComponent, SplineCollider2DComponent>();
            for (auto entityHandle : splineColView)
            {
                Entity entity(entityHandle, &scene);
                if (entity.HasComponent<InactiveInHierarchyComponent>())
                    continue;
                const auto& wtc = splineColView.get<WorldTransformComponent>(entityHandle);
                const auto& sc2d = splineColView.get<SplineCollider2DComponent>(entityHandle);
                Entity splineEnt = sc2d.SplineEntity != 0 ? scene.GetEntityByUUID(sc2d.SplineEntity) : entity;
                if (!splineEnt || !splineEnt.HasComponent<SplineComponent>())
                    continue;

                auto& sp = splineEnt.GetComponent<SplineComponent>();
                sp.SyncCurveSettings();
                const bool isLoop = sc2d.IsLoop || sp.Curve.IsClosed();
                if (!isLoop)
                    continue;
                const auto pts = SplineMeshBuilder::BuildCollider2DPoints(sp.Curve, sc2d.MaxError, sc2d.MaxSegmentLength, { 1.0f, 1.0f }, true);
                if (pts.size() < 3)
                    continue;

                NavPolygon2D obs;
                obs.AreaId = kNavAreaNull;
                const bool curveXZ = (sp.Curve.GetDimension() == SplineDimension::PlaneXZ);
                for (const glm::vec2& p : pts)
                {
                    const glm::dvec3 lp = curveXZ ? glm::dvec3(p.x, 0.0, p.y) : glm::dvec3(p.x, p.y, 0.0);
                    obs.Points.push_back(to2D(glm::dvec3(wtc.WorldMatrix * glm::dvec4(lp, 1.0))));
                }
                outGeo.ObstaclePolygons.push_back(std::move(obs));
            }
        }

        // NavModifierComponent with AreaId == 0 -> obstacle cutout
        {
            auto modView = scene.GetAllEntitiesWith<WorldTransformComponent, NavModifierComponent>();
            for (auto entityHandle : modView)
            {
                Entity entity(entityHandle, &scene);
                if (entity.HasComponent<InactiveInHierarchyComponent>())
                    continue;
                const auto& wtc = modView.get<WorldTransformComponent>(entityHandle);
                const auto& mod = modView.get<NavModifierComponent>(entityHandle);
                if (!mod.IncludeIn2D || mod.AreaId != kNavAreaNull)
                    continue;

                glm::dvec3 mMin, mMax;
                ComputeWorldAABB(wtc.WorldMatrix, glm::dvec3(mod.HalfExtents), mMin, mMax);
                const glm::dvec2 p0 = to2D(mMin);
                const glm::dvec2 p1 = to2D(mMax);
                NavPolygon2D obs;
                obs.AreaId = kNavAreaNull;
                obs.Points = { { p0.x, p0.y }, { p1.x, p0.y }, { p1.x, p1.y }, { p0.x, p1.y } };
                outGeo.ObstaclePolygons.push_back(std::move(obs));
            }
        }

        // NavLinkComponent off-mesh connections
        {
            auto linkView = scene.GetAllEntitiesWith<WorldTransformComponent, NavLinkComponent>();
            for (auto entityHandle : linkView)
            {
                Entity entity(entityHandle, &scene);
                if (entity.HasComponent<InactiveInHierarchyComponent>())
                    continue;
                const auto& wtc = linkView.get<WorldTransformComponent>(entityHandle);
                const auto& link = linkView.get<NavLinkComponent>(entityHandle);
                NavOffMeshLinkDesc desc;
                desc.Start = glm::dvec3(wtc.WorldMatrix * glm::dvec4(link.StartOffset, 1.0));
                desc.End = glm::dvec3(wtc.WorldMatrix * glm::dvec4(link.EndOffset, 1.0));
                desc.RadiusMeters = std::max(link.RadiusMeters, 0.1f);
                desc.Bidirectional = link.Bidirectional;
                desc.AreaId = static_cast<NavAreaId>(std::min<uint32_t>(link.AreaId, kNavAreaWalkable));
                desc.Flags = kNavFlagOffMesh | kNavFlagWalk;
                outGeo.OffMeshLinks.push_back(desc);
            }
        }
    }

    bool SceneNavigation::SaveToFile(const NavWorld& world, const std::filesystem::path& filepath)
    {
        const std::vector<uint8_t> bytes = world.SerializeBinary();
        if (bytes.empty())
            return false;

        std::error_code ec;
        if (filepath.has_parent_path())
            std::filesystem::create_directories(filepath.parent_path(), ec);

        std::ofstream out(filepath, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            NOX_CORE_ERROR("NavMesh: failed to write '{}'", filepath.string());
            return false;
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    }

    bool SceneNavigation::LoadFromFile(NavWorld& world, const std::filesystem::path& filepath)
    {
        std::vector<char> raw;
        if (!VFS::ReadBytes(filepath, raw) || raw.empty())
            return false;
        return world.DeserializeBinary(reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
    }
}
