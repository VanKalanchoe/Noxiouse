#include "VoxelCollision.h"

#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Voxel/VoxelChunkMesher.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"
#include "NoxCore/Voxel/VoxelWorld.h"

#include <algorithm>
#include <chrono>
#include <functional>

namespace Nox::Voxel
{
    VoxelCollision::VoxelCollision(std::shared_ptr<const VoxelSceneWorld> world)
        : m_World(std::move(world))
    {
        m_Thread = std::thread([this]()
        {
            const auto start = std::chrono::steady_clock::now();
            if (m_World && m_World->IsReady() && m_World->World())
                m_Chunks = Build(*m_World, &m_Cancel);
            uint64_t triangles = 0;
            for (const Chunk& chunk : m_Chunks)
                triangles += chunk.Indices.size() / 3;
            m_Triangles = triangles;
            m_BuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            m_Ready.store(!m_Cancel.load(), std::memory_order_release);
        });
    }

    VoxelCollision::~VoxelCollision()
    {
        m_Cancel = true;
        if (m_Thread.joinable())
            m_Thread.join();
    }

    std::vector<VoxelCollision::Chunk> VoxelCollision::Build(const VoxelSceneWorld& scene, const std::atomic<bool>* cancel)
    {
        return Build(*scene.World(), WorldUnits::FromMeters(scene.Desc().VoxelSize), cancel);
    }

    std::vector<VoxelCollision::Chunk> VoxelCollision::Build(const VoxelWorld& voxels, float voxelSize, const std::atomic<bool>* cancel)
    {
        auto cancelled = [cancel]() { return cancel && cancel->load(std::memory_order_relaxed); };

        // Every part of every chunk with voxels (as the chunk meshes: VoxelChunkMeshes::Build), meshed on worker threads; then one corner
        // set over all of them (a rectangle's edge is split where any neighbour's corner lies on it, across chunks too); then each chunk's
        // parts into its mesh.
        std::vector<glm::ivec3> chunks;
        voxels.ForEachChunk([&chunks](const glm::ivec3& chunk, const VoxelChunk& data)
        {
            if (!data.IsEmpty())
                chunks.push_back(chunk);
        });
        std::sort(chunks.begin(), chunks.end(), [](const glm::ivec3& a, const glm::ivec3& b)
        {
            return a.y != b.y ? a.y < b.y : (a.z != b.z ? a.z < b.z : a.x < b.x);
        });
        const uint32_t threads = std::max(1u, std::min<uint32_t>(std::thread::hardware_concurrency(), 16u));
        auto parallel = [threads](size_t count, const std::function<void(size_t)>& job)
        {
            std::atomic<size_t> next{ 0 };
            auto work = [&]()
            {
                for (size_t i = next++; i < count; i = next++)
                    job(i);
            };
            std::vector<std::thread> workers;
            for (uint32_t t = 1; t < threads; ++t)
                workers.emplace_back(work);
            work();
            for (std::thread& worker : workers)
                worker.join();
        };
        auto partOf = [](int p) { return glm::ivec3(p & 1, (p >> 1) & 1, (p >> 2) & 1); };
        std::vector<std::vector<VoxelQuad>> quads(chunks.size() * 8);
        parallel(quads.size(), [&](size_t i)
        {
            if (!cancelled())
                MeshChunkPart(voxels, chunks[i / 8], partOf(static_cast<int>(i % 8)), quads[i]);
        });
        VoxelCornerSet corners;
        for (size_t i = 0; i < quads.size() && !cancelled(); ++i)
            corners.Add(chunks[i / 8], partOf(static_cast<int>(i % 8)), quads[i]);

        std::vector<Chunk> result(chunks.size());
        parallel(chunks.size(), [&](size_t c)
        {
            if (cancelled())
                return;
            const glm::ivec3 anchor = chunks[c] * ChunkSize;
            VoxelCollisionMesh mesh;
            for (int p = 0; p < 8; ++p)
            {
                const std::vector<VoxelQuad>& partQuads = quads[c * 8 + p];
                if (!partQuads.empty())
                    BuildCollision(partQuads, PartOrigin(chunks[c], partOf(p)), anchor, &corners, voxelSize, mesh);
            }
            Chunk& chunk = result[c];
            chunk.Coord = chunks[c];
            chunk.Origin = glm::dvec3(anchor) * static_cast<double>(voxelSize);
            chunk.Positions = std::move(mesh.Positions);
            chunk.Indices = std::move(mesh.Indices);
            chunk.Materials = std::move(mesh.Materials);
        });
        std::erase_if(result, [](const Chunk& chunk) { return chunk.Indices.empty(); });
        return result;
    }
}
