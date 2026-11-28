#include "VoxelChunkMeshes.h"

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Voxel/VoxelChunkMesher.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>

namespace Nox
{
    namespace
    {
        // Parts uploaded per frame (their clusters are built already; this is the copy into the geometry streams and the BLAS queue).
        constexpr size_t UploadsPerFrame = 48;

        // A tangent for an axis-aligned face (no UVs to derive one from): the next axis around.
        glm::vec4 TangentFor(const glm::vec3& normal)
        {
            if (std::abs(normal.x) > 0.5f)
                return glm::vec4(0.0f, 0.0f, normal.x > 0.0f ? -1.0f : 1.0f, 1.0f);
            if (std::abs(normal.y) > 0.5f)
                return glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
            return glm::vec4(normal.z > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f, 1.0f);
        }
    }

    VoxelChunkMeshes::~VoxelChunkMeshes()
    {
        m_Cancel = true;
        if (m_Thread.joinable())
            m_Thread.join();
        Release(nullptr);
    }

    void VoxelChunkMeshes::Release(Renderer* renderer)
    {
        if (renderer && !m_Instances.empty())
            renderer->RemoveMeshInstances(m_Instances);
        m_Instances.clear();
        m_Registered = 0;
        // (a mesh's geometry released without the renderer removing its instances first: UnloadMesh deactivates them)
        for (const Ref<StaticMesh>& mesh : m_Meshes)
            mesh->ReleaseGeometry();
        if (Project::GetActive())
            for (AssetHandle handle : m_Handles)
                Project::GetActiveAssetManager().RemoveMemoryAsset(handle);
        m_Meshes.clear();
        m_Handles.clear();
    }

    void VoxelChunkMeshes::Build(std::shared_ptr<const Voxel::VoxelSceneWorld> world)
    {
        const auto start = std::chrono::steady_clock::now();
        const Voxel::VoxelWorld& voxels = *world->World();
        const Voxel::VoxelMaterialTable& materials = world->MaterialTable();
        const float voxelSize = WorldUnits::FromMeters(world->Desc().VoxelSize);

        // Every part of every chunk with voxels, meshed on worker threads (the world is read-only once built).
        std::vector<std::pair<glm::ivec3, glm::ivec3>> jobs;
        voxels.ForEachChunk([&jobs](const glm::ivec3& chunk, const Voxel::VoxelChunk& data)
        {
            if (!data.IsEmpty())
                for (int32_t p = 0; p < 8; ++p)
                    jobs.emplace_back(chunk, glm::ivec3(p & 1, (p >> 1) & 1, (p >> 2) & 1));
        });
        std::vector<PartGeometry> parts(jobs.size());
        std::atomic<size_t> next{ 0 };
        auto work = [&]()
        {
            std::vector<Voxel::VoxelQuad> quads;
            for (size_t i = next++; i < jobs.size() && !m_Cancel; i = next++)
            {
                quads.clear();
                Voxel::MeshChunkPart(voxels, jobs[i].first, jobs[i].second, quads);
                if (quads.empty())
                    continue;
                const Voxel::VoxelPartMesh mesh = Voxel::BuildPartMesh(quads, materials, voxelSize);
                PartGeometry& part = parts[i];
                part.Corner = glm::dvec3(jobs[i].first * Voxel::ChunkSize + jobs[i].second * Voxel::MeshPartSize) * static_cast<double>(voxelSize);
                part.Quads = mesh.Quads;
                for (const Voxel::VoxelMeshSurface& surface : mesh.Surfaces)
                {
                    MeshData data;
                    data.Name = "Voxel Surface";
                    data.VertexColors = true;
                    data.Vertices.resize(surface.Positions.size());
                    for (size_t v = 0; v < surface.Positions.size(); ++v)
                    {
                        shaderio::Vertex& vertex = data.Vertices[v];
                        vertex.pos = surface.Positions[v];
                        vertex.normal = surface.Normals[v];
                        vertex.tangent = TangentFor(surface.Normals[v]);
                        vertex.color = surface.Colors[v];
                    }
                    MeshImporter::BuildRuntimeGeometry(data, surface.Indices, false);
                    if (data.Draws.empty())
                        continue;
                    MaterialData material;
                    material.Name = "Voxel Surface";
                    material.BaseColorFactor = glm::vec4(1.0f); // (the colour is the vertices')
                    material.RoughnessFactor = std::clamp(surface.Roughness, 0.0f, 1.0f);
                    material.MetallicFactor = std::clamp(surface.Metallic, 0.0f, 1.0f);
                    material.EmissiveFactor = surface.Emission;
                    part.Submeshes.push_back(std::move(data));
                    part.Materials.push_back(material);
                }
            }
        };
        const uint32_t threads = std::max(1u, std::min<uint32_t>(std::thread::hardware_concurrency(), 16u));
        std::vector<std::thread> workers;
        for (uint32_t t = 1; t < threads; ++t)
            workers.emplace_back(work);
        work();
        for (std::thread& worker : workers)
            worker.join();

        std::erase_if(parts, [](const PartGeometry& part) { return part.Submeshes.empty(); });
        // Nearest the origin first (uploaded first, as the brick map's chunks).
        std::sort(parts.begin(), parts.end(), [](const PartGeometry& a, const PartGeometry& b)
        {
            return a.Corner.x * a.Corner.x + a.Corner.z * a.Corner.z < b.Corner.x * b.Corner.x + b.Corner.z * b.Corner.z;
        });
        uint64_t quads = 0, triangles = 0;
        for (const PartGeometry& part : parts)
        {
            quads += part.Quads;
            triangles += part.Quads * 2ull;
        }
        m_Parts = std::move(parts);
        m_Quads = quads;
        m_Triangles = triangles;
        m_BuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        m_Ready.store(true, std::memory_order_release);
    }

    void VoxelChunkMeshes::Sync(Renderer& renderer, const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, bool wanted, int32_t entityID,
                                bool rebound)
    {
        if (rebound)
        {
            m_Instances.clear(); // (the renderer dropped them)
            m_Registered = 0;
        }
        // Another world (or none): the old meshes go.
        if (world != m_World)
        {
            m_Cancel = true;
            if (m_Thread.joinable())
                m_Thread.join();
            m_Cancel = false;
            Release(&renderer);
            m_Parts.clear();
            m_Ready = false;
            m_World = world;
        }
        if (!wanted || !m_World || !m_World->IsReady())
        {
            if (!m_Instances.empty())
                renderer.RemoveMeshInstances(m_Instances);
            m_Instances.clear();
            m_Registered = 0;
            return;
        }
        if (!m_Ready && !m_Thread.joinable())
            m_Thread = std::thread([this, built = m_World]() { Build(built); });
        if (!m_Ready.load(std::memory_order_acquire))
            return;
        if (m_Thread.joinable())
        {
            m_Thread.join();
            NOX_CORE_INFO("Voxel World chunk meshes: {} parts, {} quads ({} triangles) built in {:.0f} ms", m_Parts.size(), m_Quads, m_Triangles,
                          m_BuildMs);
        }

        // A few parts a frame onto the GPU, each a memory StaticMesh (as DynamicMeshes makes them).
        for (size_t uploads = 0; uploads < UploadsPerFrame && m_Meshes.size() < m_Parts.size() && Project::GetActive(); ++uploads)
        {
            PartGeometry& part = m_Parts[m_Meshes.size()];
            Ref<StaticMesh> mesh = CreateRef<StaticMesh>();
            for (size_t s = 0; s < part.Submeshes.size(); ++s)
            {
                mesh->m_SubMeshes.push_back(Renderer::UploadMesh(part.Submeshes[s], true));
                mesh->m_SubmeshNames.push_back(part.Submeshes[s].Name);
            }
            mesh->m_Materials = part.Materials;
            mesh->m_MaterialAssets.assign(part.Submeshes.size(), AssetHandle(0));
            part.Submeshes.clear(); // (on the GPU now; the CPU copy is not needed)
            part.Submeshes.shrink_to_fit();
            const AssetHandle handle;
            Project::GetActiveAssetManager().AddMemoryAsset(handle, Ref<Asset>(mesh));
            m_Meshes.push_back(mesh);
            m_Handles.push_back(handle);
        }

        // Their instances: the Voxel World entity's (picking selects it).
        if (entityID != m_EntityID && !m_Instances.empty())
        {
            renderer.RemoveMeshInstances(m_Instances);
            m_Instances.clear();
            m_Registered = 0;
        }
        m_EntityID = entityID;
        std::vector<AssetHandle> missing;
        for (; m_Registered < m_Meshes.size(); ++m_Registered)
        {
            const glm::dmat4 transform = glm::translate(glm::dmat4(1.0), m_Parts[m_Registered].Corner);
            renderer.AddMeshInstances(transform, MeshComponent(m_Handles[m_Registered]), nullptr, entityID, m_Instances, missing);
        }
    }

    VoxelChunkMeshes::Stats VoxelChunkMeshes::GetStats() const
    {
        Stats stats;
        stats.Building = m_World && !m_Ready.load(std::memory_order_acquire) && m_Thread.joinable();
        if (!m_Ready.load(std::memory_order_acquire))
            return stats;
        stats.Parts = static_cast<uint32_t>(m_Parts.size());
        stats.Uploaded = static_cast<uint32_t>(m_Meshes.size());
        stats.Quads = m_Quads;
        stats.Triangles = m_Triangles;
        stats.BuildMs = m_BuildMs;
        stats.Drawn = stats.Uploaded == stats.Parts && m_Registered == m_Meshes.size() && !m_Instances.empty();
        return stats;
    }
}
