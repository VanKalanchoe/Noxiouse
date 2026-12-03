#include "JoltVoxelShape.h"

#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>

#include <vector>

namespace Nox
{
    JoltVoxelChunkShape CreateVoxelChunkShape(std::span<const glm::vec3> positions, std::span<const uint32_t> indices,
                                              std::span<const uint16_t> materials, std::span<const JPH::PhysicsMaterial* const> joltMaterialOf,
                                              float nativePerWorld)
    {
        JoltVoxelChunkShape out;
        if (indices.size() < 3 || materials.size() * 3 != indices.size())
        {
            out.Error = "no triangles, or not one material per triangle";
            return out;
        }
        // The chunk's materials in first-use order; each triangle's index in that list.
        std::vector<uint32_t> localOf(joltMaterialOf.size(), UINT32_MAX);
        std::vector<const JPH::PhysicsMaterial*> local;
        for (uint16_t material : materials)
        {
            if (material >= joltMaterialOf.size())
            {
                out.Error = "material " + std::to_string(material) + " has no Jolt material";
                return out;
            }
            if (localOf[material] == UINT32_MAX)
            {
                localOf[material] = static_cast<uint32_t>(local.size());
                local.push_back(joltMaterialOf[material]);
            }
        }

        JPH::VertexList vertices;
        vertices.reserve(positions.size());
        for (const glm::vec3& p : positions)
            vertices.push_back(JPH::Float3(p.x * nativePerWorld, p.y * nativePerWorld, p.z * nativePerWorld));
        constexpr uint32_t perShape = 32;
        const uint32_t groups = (static_cast<uint32_t>(local.size()) + perShape - 1) / perShape;
        std::vector<JPH::IndexedTriangleList> triangles(groups);
        for (size_t t = 0; t < materials.size(); ++t)
        {
            const uint32_t a = indices[t * 3], b = indices[t * 3 + 1], c = indices[t * 3 + 2];
            if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size())
            {
                out.Error = "triangle " + std::to_string(t) + " indexes past the vertices";
                return out;
            }
            const uint32_t index = localOf[materials[t]];
            triangles[index / perShape].push_back(JPH::IndexedTriangle(a, b, c, index % perShape));
        }

        JPH::StaticCompoundShapeSettings compound;
        for (uint32_t g = 0; g < groups; ++g)
        {
            if (triangles[g].empty())
                continue;
            JPH::PhysicsMaterialList list;
            for (uint32_t i = g * perShape; i < std::min<uint32_t>((g + 1) * perShape, static_cast<uint32_t>(local.size())); ++i)
                list.push_back(local[i]);
            // (One group: the vertices are moved in; split, each group gets them all -- Jolt keeps only the ones its triangles use.)
            JPH::MeshShapeSettings settings(groups == 1 ? std::move(vertices) : JPH::VertexList(vertices), std::move(triangles[g]), std::move(list));
            JPH::Shape::ShapeResult result = settings.Create();
            if (result.HasError())
            {
                out.Error = result.GetError().c_str();
                return out;
            }
            if (groups == 1)
            {
                out.Shape = result.Get();
                return out;
            }
            compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), result.Get());
        }
        JPH::Shape::ShapeResult result = compound.Create();
        if (result.HasError())
            out.Error = result.GetError().c_str();
        else
            out.Shape = result.Get();
        return out;
    }
}
