#pragma once
// What the voxel world's meshes are built from, kept for edits (docs/plans/Voxel_Plan_2026-11.md §5 / §7, VX4 / VX5): every 32^3 part's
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

    // Which loaded chunks a meshing state holds (VX6 part 4, the chunk meshes' level of detail: the chunks drawn at full detail; the others
    // are drawn coarse). Null: every loaded chunk. A part of a held chunk is still meshed against the voxels of the chunks next to it,
    // held or not.
    using ChunkFilter = std::function<bool(const glm::ivec3&)>;

    class VoxelMeshState
    {
    public:
        // `cornerLevels`: the quads carry their corner light levels (the chunk meshes' corner occlusion; MeshChunkPart); off: collision.
        // `collision`: voxels of the world's passable materials left out (MeshChunkPart; Build and Update).
        explicit VoxelMeshState(bool cornerLevels = false, bool collision = false) : m_CornerLevels(cornerLevels), m_Collision(collision) {}
        bool CornerLevels() const { return m_CornerLevels; }
        // Every part of every chunk with voxels, meshed on worker threads (`threads` 0: one per hardware thread, at most 16), then the
        // corner set. False when cancelled (the state is then incomplete).
        bool Build(const VoxelWorld& voxels, const std::atomic<bool>* cancel = nullptr, uint32_t threads = 0, const ChunkFilter* filter = nullptr);
        // After an edit of the world it was built from: the voxels in [editMin, editMax] changed in `changedChunks`, `loadedChunks` are new.
        // Returns the parts whose triangles change (sorted y, z, x, then index); their rectangles and the corner set are current.
        std::vector<VoxelPart> Update(const VoxelWorld& voxels, const glm::ivec3& editMin, const glm::ivec3& editMax,
                                      const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks);

        // Streaming (VX6 part 3), in three steps so the meshing runs on worker threads: (1) StreamCandidates (the scene's thread, reads
        // `voxels` only to know which chunks are there) -- every part of a loaded chunk and of the face neighbours of loaded and unloaded
        // chunks; (2) MeshParts (any thread) -- their rectangles from a world holding those chunks and their face neighbours (a snapshot);
        // (3) ApplyStream (the scene's thread) -- the unloaded chunks out of the state, the parts' new rectangles in. Returns the parts whose
        // triangles change, as Update; `removed`: the parts that left with their chunks. The result equals a full Build of the world then.
        static std::vector<VoxelPart> StreamCandidates(const VoxelWorld& voxels, const std::vector<glm::ivec3>& loaded, const std::vector<glm::ivec3>& unloaded,
                                                       const ChunkFilter* filter = nullptr);
        // The parts an edit may change (Update's first step): those within a voxel of [editMin, editMax] in the chunks there, every part of
        // a loaded chunk and of its face neighbours -- only chunks `voxels` holds. MeshParts + ApplyStream (no unloaded chunks) then do what
        // Update does, off the scene's thread.
        static std::vector<VoxelPart> EditCandidates(const VoxelWorld& voxels, const glm::ivec3& editMin, const glm::ivec3& editMax,
                                                     const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks,
                                                     const ChunkFilter* filter = nullptr);
        // The chunks a snapshot for MeshParts must hold: the candidates' chunks and their face neighbours (those `voxels` holds).
        static std::vector<glm::ivec3> SnapshotChunks(const VoxelWorld& voxels, const std::vector<VoxelPart>& parts);
        static std::vector<std::vector<VoxelQuad>> MeshParts(const VoxelWorld& voxels, const std::vector<VoxelPart>& parts, uint32_t threads = 0,
                                                             bool cornerLevels = false);
        std::vector<VoxelPart> ApplyStream(const std::vector<glm::ivec3>& unloaded, const std::vector<VoxelPart>& parts,
                                           std::vector<std::vector<VoxelQuad>> quads, std::vector<VoxelPart>* removed = nullptr);

        // A part's rectangles (empty: no faces, or a chunk it does not know).
        const std::vector<VoxelQuad>& Quads(const VoxelPart& part) const;
        const VoxelCornerSet& Corners() const { return m_Corners; }
        // The chunks it holds (sorted y, z, x).
        std::vector<glm::ivec3> Chunks() const;
        bool HasChunk(const glm::ivec3& chunk) const { return m_Quads.contains(ChunkKey(chunk)); }

    private:
        // A part's new rectangles into the state (the corner set follows); the corners that came or went collected, the part noted dirty
        // when its rectangles changed.
        void SetPartQuads(const VoxelPart& part, std::vector<VoxelQuad>&& fresh, std::vector<glm::ivec3>& changedCorners,
                          const std::function<void(const VoxelPart&)>& markDirty);
        // Every part whose closed box holds one of the corners (their edges split differently now).
        void MarkCornerParts(const std::vector<glm::ivec3>& corners, const std::function<void(const VoxelPart&)>& markDirty) const;

        ankerl::unordered_dense::map<uint64_t, std::array<std::vector<VoxelQuad>, 8>> m_Quads; // per chunk key, per part
        VoxelCornerSet m_Corners;
        bool m_CornerLevels = false;
        bool m_Collision = false;
    };

    // What a meshing state that follows a world still has to take in (VX6 part 3): edits and stream steps queued on the scene's thread,
    // taken all together into one task -- its candidate parts and a snapshot of the chunks they need made there (TakeTask), meshed and
    // applied on a worker (Run). Tasks run one at a time, in the order they were taken: the state then equals a full build of the world
    // as it was when the last task was taken (NoxToolsTest "voxel chunk meshes in an endless world").
    class VoxelMeshChanges
    {
    public:
        void AddEdit(const glm::ivec3& editMin, const glm::ivec3& editMax, const std::vector<glm::ivec3>& changedChunks,
                     const std::vector<glm::ivec3>& loadedChunks);
        void AddStream(const std::vector<glm::ivec3>& loaded, const std::vector<glm::ivec3>& unloaded);
        bool Empty() const { return m_Edits.empty() && m_Loaded.empty() && m_Unloaded.empty(); }
        void Clear();

        struct Task
        {
            std::vector<VoxelPart> Parts;        // to mesh again
            std::vector<glm::ivec3> Unloaded;    // to take out (not in the world any more)
            std::unique_ptr<VoxelWorld> Snapshot; // the parts' chunks and their face neighbours, copied
            size_t SnapshotChunks = 0;
            std::vector<glm::ivec3> Loaded;      // the chunks it puts into the state (netted)
        };
        // The task for what is queued: the candidates in the world as it is now (a chunk unloaded and loaded again since: loaded), the
        // chunks they need copied. Everything when an edit is queued (it waits for no other task); otherwise at most `maxChunks` streamed
        // chunks (0: all), the rest left for the next task -- short tasks keep an edit's wait short. (The world as it is now is what is
        // meshed, so taking part of the queue changes nothing in the end: a chunk left over is meshed again with its neighbours later.)
        // `filter`: the chunks the state holds (a chunk is "there" when loaded and passing it; null: every loaded chunk) -- a chunk leaving
        // the filter is queued as unloaded, one entering it as loaded.
        Task TakeTask(const VoxelWorld& world, size_t maxChunks = 0, const ChunkFilter* filter = nullptr);
        bool HasEdits() const { return !m_Edits.empty(); }
        // A task into a state (any thread; one task at a time per state, in order): returns the parts whose triangles change;
        // `removed`: the parts that left with their chunks.
        static std::vector<VoxelPart> Run(VoxelMeshState& state, Task& task, std::vector<VoxelPart>* removed = nullptr, uint32_t threads = 0);

    private:
        struct Edit
        {
            glm::ivec3 Min{ 0 }, Max{ 0 };
            std::vector<glm::ivec3> Changed, Loaded;
        };
        std::vector<Edit> m_Edits;
        std::vector<glm::ivec3> m_Loaded, m_Unloaded;
    };

    // The worker-thread loop the voxel builds share: job(i) for i in [0, count) on `threads` threads (the caller's one of them).
    // Called from a thread that lowered itself (VoxelLowerThreadPriority), the helper threads it starts run below normal too.
    void VoxelParallelFor(size_t count, uint32_t threads, const std::function<void(size_t)>& job);
    uint32_t VoxelBuildThreads();
    // The calling thread runs below normal priority from now on, and so do the threads its VoxelParallelFor starts: background voxel
    // work (the chunk meshes' streaming tasks) never takes a core from the main thread. (At normal priority 16 meshing threads on a
    // 16-thread CPU held the editor's main thread off for 25-31 ms at a time -- the user's 1 m Chunk Meshes profile.)
    // `lowest`: the lowest priority (meshing: chunk meshes, collision), below the world's generation (below normal) -- the columns come
    // first, nothing can be meshed before them (with both at one level the meshing held the generation back: the land came later).
    void VoxelLowerThreadPriority(bool lowest = true);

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
