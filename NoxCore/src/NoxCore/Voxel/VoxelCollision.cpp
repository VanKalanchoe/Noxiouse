#include "VoxelCollision.h"

#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Voxel/VoxelChunkMesher.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"
#include "NoxCore/Voxel/VoxelWorld.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <tuple>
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
            {
                m_State = std::make_unique<VoxelMeshState>(false, true);
                m_VoxelSize = WorldUnits::FromMeters(m_World->Desc().VoxelSize);
                m_Chunks = Build(*m_World->World(), m_VoxelSize, &m_Cancel, m_State.get());
                IndexChunks();
            }
            uint64_t triangles = 0;
            for (const Chunk& chunk : m_Chunks)
                triangles += chunk.Indices.size() / 3;
            m_Triangles = triangles;
            m_BuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            m_Ready.store(!m_Cancel.load(), std::memory_order_release);
        });
    }

    VoxelCollision::VoxelCollision(std::shared_ptr<const VoxelSceneWorld> world, std::unique_ptr<VoxelWorld> snapshot, std::vector<glm::ivec3> keep,
                                   uint32_t threads, float voxelSize)
        : m_World(std::move(world)), m_Snapshot(std::move(snapshot)), m_VoxelSize(voxelSize)
    {
        m_Thread = std::thread([this, threads, keep = std::move(keep)]()
        {
            VoxelLowerThreadPriority(false); // (the frame goes first)
            const auto start = std::chrono::steady_clock::now();
            m_State = std::make_unique<VoxelMeshState>(false, true);
            m_Chunks = Build(*m_Snapshot, m_VoxelSize, &m_Cancel, m_State.get(), threads);
            ankerl::unordered_dense::set<uint64_t> wanted;
            for (const glm::ivec3& chunk : keep)
                wanted.insert(ChunkKey(chunk));
            std::erase_if(m_Chunks, [&wanted](const Chunk& chunk) { return !wanted.contains(ChunkKey(chunk.Coord)); });
            IndexChunks();
            uint64_t triangles = 0;
            for (const Chunk& chunk : m_Chunks)
                triangles += chunk.Indices.size() / 3;
            m_Triangles = triangles;
            m_Snapshot.reset();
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
        return Build(voxels, voxelSize, cancel, nullptr);
    }

    VoxelCollision::Chunk VoxelCollision::BuildChunk(const VoxelMeshState& state, const glm::ivec3& coord, float voxelSize)
    {
        const glm::ivec3 anchor = coord * ChunkSize;
        VoxelCollisionMesh mesh;
        for (int p = 0; p < 8; ++p)
        {
            const VoxelPart part{ coord, p };
            const std::vector<VoxelQuad>& quads = state.Quads(part);
            if (!quads.empty())
                BuildCollision(quads, part.Origin(), anchor, &state.Corners(), voxelSize, mesh);
        }
        Chunk chunk;
        chunk.Coord = coord;
        chunk.Origin = glm::dvec3(anchor) * static_cast<double>(voxelSize);
        chunk.Positions = std::move(mesh.Positions);
        chunk.Indices = std::move(mesh.Indices);
        chunk.Materials = std::move(mesh.Materials);
        return chunk;
    }

    std::vector<VoxelCollision::Chunk> VoxelCollision::Build(const VoxelWorld& voxels, float voxelSize, const std::atomic<bool>* cancel, VoxelMeshState* state, uint32_t threads)
    {
        auto cancelled = [cancel]() { return cancel && cancel->load(std::memory_order_relaxed); };
        // Every part of every chunk with voxels meshed, one corner set over all of them (VoxelMeshState: a rectangle's edge is split
        // where any neighbour's corner lies on it, across chunks too); then each chunk's parts into its mesh, on worker threads.
        VoxelMeshState local(false, true);
        VoxelMeshState& meshing = state ? *state : local;
        if (!meshing.Build(voxels, cancel, threads))
            return {};
        const std::vector<glm::ivec3> chunks = meshing.Chunks();
        std::vector<Chunk> result(chunks.size());
        VoxelParallelFor(chunks.size(), threads == 0 ? VoxelBuildThreads() : threads, [&](size_t c)
        {
            if (!cancelled())
                result[c] = BuildChunk(meshing, chunks[c], voxelSize);
        });
        std::erase_if(result, [](const Chunk& chunk) { return chunk.Indices.empty(); });
        return result;
    }

    // ---- Edits (VX5) ------------------------------------------------------------------------------------------------------------

    VoxelCollision::VoxelCollision(CloneTag, const VoxelCollision& source, std::shared_ptr<const VoxelSceneWorld> world)
        : m_World(std::move(world)), m_Chunks(source.m_Chunks), m_Triangles(source.m_Triangles), m_BuildMs(source.m_BuildMs),
          m_State(source.m_State ? std::make_unique<VoxelMeshState>(*source.m_State) : nullptr), m_VoxelSize(source.m_VoxelSize)
    {
        IndexChunks();
        m_Ready.store(true, std::memory_order_release);
    }

    std::shared_ptr<VoxelCollision> VoxelCollision::CloneFor(std::shared_ptr<const VoxelSceneWorld> world) const
    {
        return std::make_shared<VoxelCollision>(CloneTag{}, *this, std::move(world));
    }

    void VoxelCollision::IndexChunks()
    {
        m_ChunkIndex.clear();
        for (uint32_t i = 0; i < m_Chunks.size(); ++i)
            m_ChunkIndex[ChunkKey(m_Chunks[i].Coord)] = i;
    }

    std::vector<VoxelCollision::Chunk> VoxelCollision::Update(const VoxelWorld& voxels, const glm::ivec3& editMin, const glm::ivec3& editMax,
                                                             const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks)
    {
        std::vector<Chunk> rebuilt;
        if (!m_State)
            return rebuilt;
        // The parts whose triangles changed (VoxelMeshState::Update), then their chunks rebuilt whole.
        std::vector<VoxelPart> parts;
        {
            NOX_PROFILE_SCOPE("Voxel Edit Meshing");
            parts = m_State->Update(voxels, editMin, editMax, changedChunks, loadedChunks);
        }
        NOX_PROFILE_SCOPE("Voxel Edit Triangles");
        ankerl::unordered_dense::set<uint64_t> rebuild; // chunks whose triangles change
        for (const VoxelPart& part : parts)
            rebuild.insert(ChunkKey(part.Chunk));

        // 4. Those chunks' triangles from their rectangles and the corner set (the same as a full build gives).
        uint64_t triangles = m_Triangles;
        const std::vector<uint64_t> keys(rebuild.begin(), rebuild.end());
        std::vector<Chunk> built(keys.size());
        VoxelParallelFor(keys.size(), VoxelBuildThreads(), [&](size_t i) { built[i] = BuildChunk(*m_State, ChunkFromKey(keys[i]), m_VoxelSize); });
        for (size_t i = 0; i < keys.size(); ++i)
        {
            const uint64_t key = keys[i];
            Chunk& result = built[i];
            if (const auto found = m_ChunkIndex.find(key); found != m_ChunkIndex.end())
            {
                triangles -= m_Chunks[found->second].Indices.size() / 3;
                m_Chunks[found->second] = result;
            }
            else
            {
                m_ChunkIndex[key] = static_cast<uint32_t>(m_Chunks.size());
                m_Chunks.push_back(result);
            }
            triangles += result.Indices.size() / 3;
            rebuilt.push_back(std::move(result));
        }
        m_Triangles = triangles;
        std::sort(rebuilt.begin(), rebuilt.end(), [](const Chunk& a, const Chunk& b) { return std::tie(a.Coord.y, a.Coord.z, a.Coord.x) < std::tie(b.Coord.y, b.Coord.z, b.Coord.x); });
        return rebuilt;
    }
}
