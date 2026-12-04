#pragma once
// What the voxel world's meshes are built from, kept for edits (docs/Voxel_Plan_2026-11.md §5 / §7, VX4 / VX5): every 32^3 part's
// rectangles from the binary greedy mesher and the corner set over all of them (a rectangle's edge is split wherever another
// rectangle's corner lies on it: watertight, no T-junctions, also across parts and chunks). The collision (VoxelCollision, per chunk) and
// the chunk meshes (Renderer/VoxelChunkMeshes, per part) both build their triangles from it, so both stay the same as a full build
// after edits: Update re-meshes only the parts an edit can have changed and says which parts' triangles changed -- those re-meshed with
// other rectangles, and those whose edges a corner that came or went splits (a part's closed box holds it).

#include "VoxelChunkMesher.h"
#include "VoxelTypes.h"

#include <ankerl/unordered_dense.h>
#include <glm/glm.hpp>

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace Nox::Voxel
{
    class VoxelWorld;

    struct VoxelPart
    {
        glm::ivec3 Chunk{ 0 };
        int Index = 0; // 0 .. 7: x + 2y + 4z of the 32^3 part in its chunk
        glm::ivec3 Offset() const { return { Index & 1, (Index >> 1) & 1, (Index >> 2) & 1 }; }
        glm::ivec3 Origin() const { return PartOrigin(Chunk, Offset()); }
        bool operator==(const VoxelPart& other) const { return Chunk == other.Chunk && Index == other.Index; }
    };

    class VoxelMeshState
    {
    public:
        // Every part of every chunk with voxels, meshed on worker threads (`threads` 0: one per hardware thread, at most 16), then the
        // corner set. False when cancelled (the state is then incomplete).
        bool Build(const VoxelWorld& voxels, const std::atomic<bool>* cancel = nullptr, uint32_t threads = 0);
        // After an edit of the world it was built from: the voxels in [editMin, editMax] changed in `changedChunks`, `loadedChunks` are new.
        // Returns the parts whose triangles change (sorted y, z, x, then index); their rectangles and the corner set are current.
        std::vector<VoxelPart> Update(const VoxelWorld& voxels, const glm::ivec3& editMin, const glm::ivec3& editMax,
                                      const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks);

        // A part's rectangles (empty: no faces, or a chunk it does not know).
        const std::vector<VoxelQuad>& Quads(const VoxelPart& part) const;
        const VoxelCornerSet& Corners() const { return m_Corners; }
        // The chunks it holds (sorted y, z, x).
        std::vector<glm::ivec3> Chunks() const;
        bool HasChunk(const glm::ivec3& chunk) const { return m_Quads.contains(ChunkKey(chunk)); }

    private:
        ankerl::unordered_dense::map<uint64_t, std::array<std::vector<VoxelQuad>, 8>> m_Quads; // per chunk key, per part
        VoxelCornerSet m_Corners;
    };

    // The worker-thread loop the voxel builds share: job(i) for i in [0, count) on `threads` threads (the caller's one of them).
    void VoxelParallelFor(size_t count, uint32_t threads, const std::function<void(size_t)>& job);
    uint32_t VoxelBuildThreads();

    // A few persistent worker threads running queued jobs in order (VX6 streaming: a thread per job cost up to ~30 ms to start a burst).
    // The destructor finishes the queued jobs and joins.
    class VoxelWorkers
    {
    public:
        explicit VoxelWorkers(uint32_t threads);
        ~VoxelWorkers();
        VoxelWorkers(const VoxelWorkers&) = delete;
        VoxelWorkers& operator=(const VoxelWorkers&) = delete;
        void Run(std::function<void()> job);

    private:
        std::vector<std::thread> m_Threads;
        std::deque<std::function<void()>> m_Jobs;
        std::mutex m_Mutex;
        std::condition_variable m_Wake;
        bool m_Stop = false;
    };
}
