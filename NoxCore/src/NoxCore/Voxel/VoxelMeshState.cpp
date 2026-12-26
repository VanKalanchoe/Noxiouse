#include "VoxelMeshState.h"

#include "VoxelChunk.h"
#include "VoxelWorld.h"

#include <algorithm>
#include <iterator>
#include <thread>
#include <tuple>

#ifdef _WIN32
// Last: its macros must not reach the engine's headers.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace Nox::Voxel
{
    uint32_t VoxelBuildThreads()
    {
        return std::max(1u, std::min<uint32_t>(std::thread::hardware_concurrency(), 16u));
    }

    namespace
    {
        // 0: normal, 1: below normal (generation), 2: lowest (meshing).
        thread_local int t_LowPriority = 0;

        void LowerThisThread(int level)
        {
#ifdef _WIN32
            ::SetThreadPriority(::GetCurrentThread(), level >= 2 ? THREAD_PRIORITY_LOWEST : THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
            setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), level >= 2 ? 10 : 5); // (Linux: per thread)
#endif
            t_LowPriority = level;
        }
    }

    void VoxelLowerThreadPriority(bool lowest)
    {
        const int level = lowest ? 2 : 1;
        if (t_LowPriority != level)
            LowerThisThread(level);
    }

    void VoxelParallelFor(size_t count, uint32_t threads, const std::function<void(size_t)>& job)
    {
        std::atomic<size_t> next{ 0 };
        auto work = [&]()
        {
            for (size_t i = next++; i < count; i = next++)
                job(i);
        };
        const int low = t_LowPriority;
        std::vector<std::thread> workers;
        for (uint32_t t = 1; t < std::max(threads, 1u) && t < count; ++t)
            workers.emplace_back([&work, low]()
            {
                if (low != 0)
                    LowerThisThread(low);
                work();
            });
        work();
        for (std::thread& worker : workers)
            worker.join();
    }

    VoxelWorkers::VoxelWorkers(uint32_t threads)
    {
        for (uint32_t i = 0; i < std::max(threads, 1u); ++i)
            m_Threads.emplace_back([this]()
            {
                // Below normal, as the other background voxel work: the endless world's columns are generated here, up to 8 threads that
                // at normal priority took cores from the main thread (its streaming step 9-38 ms in the user's profiles).
                VoxelLowerThreadPriority(false); // (below normal: above the meshing)
                for (;;)
                {
                    std::function<void()> job;
                    {
                        std::unique_lock lock(m_Mutex);
                        m_Wake.wait(lock, [this]() { return m_Stop || !m_Jobs.empty(); });
                        if (m_Jobs.empty())
                            return; // (stopping, nothing left)
                        job = std::move(m_Jobs.front());
                        m_Jobs.pop_front();
                    }
                    job();
                }
            });
    }

    VoxelWorkers::~VoxelWorkers()
    {
        {
            std::lock_guard lock(m_Mutex);
            m_Stop = true;
        }
        m_Wake.notify_all();
        for (std::thread& thread : m_Threads)
            thread.join();
    }

    void VoxelWorkers::Run(std::function<void()> job)
    {
        {
            std::lock_guard lock(m_Mutex);
            m_Jobs.push_back(std::move(job));
        }
        m_Wake.notify_one();
    }

    namespace
    {
        bool PartOrder(const VoxelPart& a, const VoxelPart& b)
        {
            return std::tie(a.Chunk.y, a.Chunk.z, a.Chunk.x, a.Index) < std::tie(b.Chunk.y, b.Chunk.z, b.Chunk.x, b.Index);
        }

        bool SameQuads(const std::vector<VoxelQuad>& a, const std::vector<VoxelQuad>& b)
        {
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const VoxelQuad& x, const VoxelQuad& y)
            {
                return x.Face == y.Face && x.Slice == y.Slice && x.A == y.A && x.B == y.B && x.W == y.W && x.H == y.H && x.Material == y.Material;
            });
        }
    }

    bool VoxelMeshState::Build(const VoxelWorld& voxels, const std::atomic<bool>* cancel, uint32_t threads, const ChunkFilter* filter)
    {
        auto cancelled = [cancel]() { return cancel && cancel->load(std::memory_order_relaxed); };
        std::vector<glm::ivec3> chunks;
        voxels.ForEachChunk([&chunks, filter](const glm::ivec3& chunk, const VoxelChunk& data)
        {
            if (!data.IsEmpty() && (!filter || (*filter)(chunk)))
                chunks.push_back(chunk);
        });
        std::sort(chunks.begin(), chunks.end(), [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x); });
        std::vector<std::vector<VoxelQuad>> quads(chunks.size() * 8);
        VoxelParallelFor(quads.size(), threads == 0 ? VoxelBuildThreads() : threads, [&](size_t i)
        {
            if (!cancelled())
                MeshChunkPart(voxels, chunks[i / 8], VoxelPart{ chunks[i / 8], static_cast<int>(i % 8) }.Offset(), quads[i], m_CornerLevels, m_Collision);
        });
        if (cancelled())
            return false;
        m_Quads.clear();
        m_Corners = {};
        for (size_t c = 0; c < chunks.size(); ++c)
        {
            std::array<std::vector<VoxelQuad>, 8>& parts = m_Quads[ChunkKey(chunks[c])];
            for (int p = 0; p < 8; ++p)
            {
                m_Corners.Add(chunks[c], VoxelPart{ chunks[c], p }.Offset(), quads[c * 8 + p]);
                parts[p] = std::move(quads[c * 8 + p]);
            }
        }
        return true;
    }

    const std::vector<VoxelQuad>& VoxelMeshState::Quads(const VoxelPart& part) const
    {
        static const std::vector<VoxelQuad> none;
        const auto found = m_Quads.find(ChunkKey(part.Chunk));
        return found == m_Quads.end() || part.Index < 0 || part.Index > 7 ? none : found->second[part.Index];
    }

    std::vector<glm::ivec3> VoxelMeshState::Chunks() const
    {
        std::vector<glm::ivec3> chunks;
        chunks.reserve(m_Quads.size());
        for (const auto& [key, _] : m_Quads)
            chunks.push_back(ChunkFromKey(key));
        std::sort(chunks.begin(), chunks.end(), [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x); });
        return chunks;
    }

    std::vector<VoxelPart> VoxelMeshState::EditCandidates(const VoxelWorld& voxels, const glm::ivec3& editMin, const glm::ivec3& editMax,
                                                          const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks,
                                                          const ChunkFilter* filter)
    {
        // The parts whose rectangles may have changed: a part's faces depend on its voxels and the one-voxel layer around it -- those
        // within a voxel of the edit; every part of a newly loaded chunk and of its neighbours (they had taken it for air).
        ankerl::unordered_dense::set<uint64_t> fullChunks;
        for (const glm::ivec3& chunk : loadedChunks)
        {
            fullChunks.insert(ChunkKey(chunk));
            static constexpr glm::ivec3 faces[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
            for (const glm::ivec3& face : faces)
                fullChunks.insert(ChunkKey(chunk + face));
        }
        std::vector<VoxelPart> candidates;
        auto addParts = [&](const glm::ivec3& chunk)
        {
            const bool full = fullChunks.contains(ChunkKey(chunk));
            for (int p = 0; p < 8; ++p)
            {
                const glm::ivec3 origin = VoxelPart{ chunk, p }.Origin();
                const glm::ivec3 lo = origin - glm::ivec3(1), hi = origin + glm::ivec3(MeshPartSize);
                if (full || !(glm::any(glm::lessThan(hi, editMin)) || glm::any(glm::greaterThan(lo, editMax))))
                    candidates.push_back({ chunk, p });
            }
        };
        // (Every chunk within a voxel of the edit, not only the changed ones: a face on a chunk's border depends on the voxel across
        // it -- an edit of the neighbour's last layer changes this chunk's faces with none of its voxels.)
        ankerl::unordered_dense::set<uint64_t> seen;
        if (!changedChunks.empty() || !loadedChunks.empty())
        {
            const glm::ivec3 lo = ChunkOf(editMin - glm::ivec3(1)), hi = ChunkOf(editMax + glm::ivec3(1));
            for (int z = lo.z; z <= hi.z; ++z)
                for (int y = lo.y; y <= hi.y; ++y)
                    for (int x = lo.x; x <= hi.x; ++x)
                        if (seen.insert(ChunkKey(glm::ivec3(x, y, z))).second)
                            addParts(glm::ivec3(x, y, z));
        }
        for (const glm::ivec3& chunk : loadedChunks)
            if (seen.insert(ChunkKey(chunk)).second)
                addParts(chunk);
        for (uint64_t key : fullChunks)
            if (seen.insert(key).second)
                addParts(ChunkFromKey(key));
        std::erase_if(candidates, [&voxels, filter](const VoxelPart& part) // (not loaded or not held: nothing to mesh here)
                      { return !voxels.Find(part.Chunk) || (filter && !(*filter)(part.Chunk)); });
        return candidates;
    }

    std::vector<VoxelPart> VoxelMeshState::Update(const VoxelWorld& voxels, const glm::ivec3& editMin, const glm::ivec3& editMax,
                                                  const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks)
    {
        // 1. The parts whose rectangles may have changed (EditCandidates).
        const std::vector<VoxelPart> candidates = EditCandidates(voxels, editMin, editMax, changedChunks, loadedChunks);

        // 2. Each meshed again; its old rectangles' corners out of the set, the new ones in; the corners that came or went noted.
        ankerl::unordered_dense::set<uint64_t> dirtyKeys; // chunk key * 8 + part (as a set of parts)
        std::vector<VoxelPart> dirty;
        auto markDirty = [&](const VoxelPart& part)
        {
            const uint64_t key = ChunkKey(part.Chunk) * 8u + static_cast<uint64_t>(part.Index);
            if (dirtyKeys.insert(key).second)
                dirty.push_back(part);
        };
        std::vector<glm::ivec3> changedCorners;
        // (Meshed on worker threads -- a large tree that comes loose touches dozens of parts -- and put in one by one, in order.)
        std::vector<std::vector<VoxelQuad>> fresh(candidates.size());
        VoxelParallelFor(candidates.size(), VoxelBuildThreads(), [&](size_t i)
        {
            MeshChunkPart(voxels, candidates[i].Chunk, candidates[i].Offset(), fresh[i], m_CornerLevels, m_Collision);
        });
        for (size_t i = 0; i < candidates.size(); ++i)
            SetPartQuads(candidates[i], std::move(fresh[i]), changedCorners, markDirty);
        // 3. A corner that came or went splits (or no longer splits) the edges of every part whose closed box holds it -- also across
        //    part and chunk boundaries.
        MarkCornerParts(changedCorners, markDirty);
        std::sort(dirty.begin(), dirty.end(), PartOrder);
        return dirty;
    }

    namespace
    {
        // A part's corner points on its border (world voxels; a coordinate on a part boundary), sorted, each once.
        void BorderCorners(const VoxelPart& part, const std::vector<VoxelQuad>& quads, std::vector<glm::ivec3>& out)
        {
            const glm::ivec3 origin = PartOrigin(part.Chunk, part.Offset());
            for (const VoxelQuad& quad : quads)
            {
                glm::vec3 corners[4];
                QuadCorners(quad, corners);
                for (const glm::vec3& corner : corners)
                {
                    const glm::ivec3 local(corner); // (0..32 in the part)
                    if (local.x % MeshPartSize == 0 || local.y % MeshPartSize == 0 || local.z % MeshPartSize == 0)
                        out.push_back(origin + local);
                }
            }
            std::sort(out.begin(), out.end(), [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
            out.erase(std::unique(out.begin(), out.end()), out.end());
        }
    }

    void VoxelMeshState::SetPartQuads(const VoxelPart& part, std::vector<VoxelQuad>&& fresh, std::vector<glm::ivec3>& changedCorners,
                                      const std::function<void(const VoxelPart&)>& markDirty)
    {
        std::array<std::vector<VoxelQuad>, 8>& cached = m_Quads[ChunkKey(part.Chunk)];
        if (SameQuads(fresh, cached[part.Index]))
            return;
        // Only the corners on the part's border can split another part's edges: one inside it lies in no other part's box, and this part
        // is marked below anyway. (Every corner was collected and sorted before: a 1 m chunk's parts have thousands each, and that was
        // half of a streaming task -- the user's chunks loaded slower than flight.)
        std::vector<glm::ivec3> oldCorners, newCorners;
        BorderCorners(part, cached[part.Index], oldCorners);
        BorderCorners(part, fresh, newCorners);
        m_Corners.Remove(part.Chunk, part.Offset(), cached[part.Index]);
        m_Corners.Add(part.Chunk, part.Offset(), fresh);
        std::set_symmetric_difference(oldCorners.begin(), oldCorners.end(), newCorners.begin(), newCorners.end(), std::back_inserter(changedCorners),
                                      [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
        cached[part.Index] = std::move(fresh);
        markDirty(part);
    }

    void VoxelMeshState::MarkCornerParts(const std::vector<glm::ivec3>& corners, const std::function<void(const VoxelPart&)>& markDirty) const
    {
        for (const glm::ivec3& corner : corners)
        {
            const glm::ivec3 lo(FloorDiv(corner.x - 1, MeshPartSize), FloorDiv(corner.y - 1, MeshPartSize), FloorDiv(corner.z - 1, MeshPartSize));
            const glm::ivec3 hi(FloorDiv(corner.x, MeshPartSize), FloorDiv(corner.y, MeshPartSize), FloorDiv(corner.z, MeshPartSize));
            for (int z = lo.z; z <= hi.z; ++z)
                for (int y = lo.y; y <= hi.y; ++y)
                    for (int x = lo.x; x <= hi.x; ++x)
                    {
                        const glm::ivec3 global(x, y, z); // in parts
                        const glm::ivec3 chunk(FloorDiv(x, ChunkSize / MeshPartSize), FloorDiv(y, ChunkSize / MeshPartSize), FloorDiv(z, ChunkSize / MeshPartSize));
                        if (!m_Quads.contains(ChunkKey(chunk)))
                            continue;
                        const glm::ivec3 offset = global - chunk * (ChunkSize / MeshPartSize);
                        markDirty({ chunk, offset.x + 2 * offset.y + 4 * offset.z });
                    }
        }
    }

    namespace
    {
        // The 26 neighbours: a part's faces read the voxel layer around it, its corner occlusion the edges and corners of that layer too.
        constexpr std::array<glm::ivec3, 26> NeighbourSteps = []()
        {
            std::array<glm::ivec3, 26> steps{};
            int n = 0;
            for (int z = -1; z <= 1; ++z)
                for (int y = -1; y <= 1; ++y)
                    for (int x = -1; x <= 1; ++x)
                        if (x != 0 || y != 0 || z != 0)
                            steps[n++] = glm::ivec3(x, y, z);
            return steps;
        }();
        // Part `offset` (0 or 1 per axis) of a chunk lies against the neighbour at `step` (its layer reaches into it).
        bool PartFaces(const glm::ivec3& offset, const glm::ivec3& step)
        {
            for (int a = 0; a < 3; ++a)
                if (step[a] != 0 && offset[a] != (step[a] > 0 ? 1 : 0))
                    return false;
            return true;
        }
    }

    std::vector<VoxelPart> VoxelMeshState::StreamCandidates(const VoxelWorld& voxels, const std::vector<glm::ivec3>& loaded,
                                                            const std::vector<glm::ivec3>& unloaded, const ChunkFilter* filter)
    {
        auto there = [&voxels, filter](const glm::ivec3& chunk) { return voxels.Find(chunk) && (!filter || (*filter)(chunk)); };
        // A loaded chunk: all its parts. A neighbour of a loaded or unloaded chunk: only its parts against it -- 4 across a face, 2 along
        // an edge, 1 at a corner (a part's faces and corner occlusion read one voxel beyond it; the others are 32 voxels away from the chunk
        // that came or went).
        // (Parts kept as parts: a chunk key uses nearly all 64 bits, so "key * 8 + part" cannot be decoded again.)
        ankerl::unordered_dense::map<uint64_t, uint8_t> masks; // chunk key -> which of its 8 parts
        ankerl::unordered_dense::map<uint64_t, glm::ivec3> positions;
        auto add = [&](const glm::ivec3& chunk, int part)
        {
            masks[ChunkKey(chunk)] |= static_cast<uint8_t>(1u << part);
            positions.try_emplace(ChunkKey(chunk), chunk);
        };
        for (const glm::ivec3& chunk : loaded)
            if (there(chunk))
                for (int p = 0; p < 8; ++p)
                    add(chunk, p);
        auto addFace = [&](const glm::ivec3& changed)
        {
            for (const glm::ivec3& step : NeighbourSteps)
            {
                const glm::ivec3 neighbour = changed + step;
                if (!there(neighbour))
                    continue;
                for (int p = 0; p < 8; ++p)
                    if (PartFaces(VoxelPart{ neighbour, p }.Offset(), -step)) // (the neighbour's parts facing back at the chunk)
                        add(neighbour, p);
            }
        };
        for (const glm::ivec3& chunk : loaded)
            addFace(chunk);
        for (const glm::ivec3& chunk : unloaded)
            addFace(chunk);
        std::vector<VoxelPart> parts;
        for (const auto& [key, mask] : masks)
            for (int p = 0; p < 8; ++p)
                if ((mask >> p) & 1u)
                    parts.push_back({ positions[key], p });
        std::sort(parts.begin(), parts.end(), PartOrder);
        return parts;
    }

    std::vector<glm::ivec3> VoxelMeshState::SnapshotChunks(const VoxelWorld& voxels, const std::vector<VoxelPart>& parts)
    {
        ankerl::unordered_dense::set<uint64_t> keys;
        for (const VoxelPart& part : parts)
        {
            keys.insert(ChunkKey(part.Chunk));
            const glm::ivec3 offset = part.Offset();
            for (const glm::ivec3& step : NeighbourSteps) // (only the neighbours the part's border layer reaches into)
                if (PartFaces(offset, step) && voxels.Find(part.Chunk + step))
                    keys.insert(ChunkKey(part.Chunk + step));
        }
        std::vector<glm::ivec3> chunks;
        chunks.reserve(keys.size());
        for (uint64_t key : keys)
            chunks.push_back(ChunkFromKey(key));
        return chunks;
    }

    void VoxelMeshChanges::AddEdit(const glm::ivec3& editMin, const glm::ivec3& editMax, const std::vector<glm::ivec3>& changedChunks,
                                   const std::vector<glm::ivec3>& loadedChunks)
    {
        m_Edits.push_back({ editMin, editMax, changedChunks, loadedChunks });
    }

    void VoxelMeshChanges::AddStream(const std::vector<glm::ivec3>& loaded, const std::vector<glm::ivec3>& unloaded)
    {
        m_Loaded.insert(m_Loaded.end(), loaded.begin(), loaded.end());
        m_Unloaded.insert(m_Unloaded.end(), unloaded.begin(), unloaded.end());
    }

    void VoxelMeshChanges::Clear()
    {
        m_Edits.clear();
        m_Loaded.clear();
        m_Unloaded.clear();
    }

    VoxelMeshChanges::Task VoxelMeshChanges::TakeTask(const VoxelWorld& world, size_t maxChunks, const ChunkFilter* filter)
    {
        Task task;
        auto there = [&world, filter](const glm::ivec3& chunk) { return world.Find(chunk) && (!filter || (*filter)(chunk)); };
        // A part of the streamed chunks (no edit queued): the first maxChunks of them, every event of a chunk taken goes with it.
        std::vector<glm::ivec3> takeLoaded, takeUnloaded;
        if (maxChunks > 0 && m_Edits.empty() && m_Loaded.size() + m_Unloaded.size() > maxChunks)
        {
            ankerl::unordered_dense::set<uint64_t> taken;
            for (const std::vector<glm::ivec3>* list : { &m_Unloaded, &m_Loaded }) // (out first: the state stays smaller)
                for (const glm::ivec3& chunk : *list)
                    if (taken.size() < maxChunks)
                        taken.insert(ChunkKey(chunk));
            auto split = [&taken](std::vector<glm::ivec3>& from, std::vector<glm::ivec3>& into)
            {
                std::vector<glm::ivec3> rest;
                for (const glm::ivec3& chunk : from)
                    (taken.contains(ChunkKey(chunk)) ? into : rest).push_back(chunk);
                from = std::move(rest);
            };
            split(m_Loaded, takeLoaded);
            split(m_Unloaded, takeUnloaded);
        }
        else
        {
            takeLoaded = std::move(m_Loaded);
            takeUnloaded = std::move(m_Unloaded);
            m_Loaded.clear();
            m_Unloaded.clear();
        }
        // Net of what happened since the last task: a chunk there now counts as loaded, one gone as unloaded.
        std::vector<glm::ivec3> loaded, unloaded;
        ankerl::unordered_dense::set<uint64_t> seen;
        for (const glm::ivec3& chunk : takeLoaded)
            if (there(chunk) && seen.insert(ChunkKey(chunk)).second)
                loaded.push_back(chunk);
        for (const glm::ivec3& chunk : takeUnloaded)
        {
            if (!there(chunk))
            {
                if (seen.insert(ChunkKey(chunk)).second)
                    unloaded.push_back(chunk);
            }
            else if (seen.insert(ChunkKey(chunk)).second)
                loaded.push_back(chunk); // (unloaded and loaded again since: its parts meshed afresh)
        }
        std::vector<VoxelPart> parts = VoxelMeshState::StreamCandidates(world, loaded, unloaded, filter);
        for (const Edit& edit : m_Edits)
        {
            const std::vector<VoxelPart> more = VoxelMeshState::EditCandidates(world, edit.Min, edit.Max, edit.Changed, edit.Loaded, filter);
            parts.insert(parts.end(), more.begin(), more.end());
        }
        std::sort(parts.begin(), parts.end(), [](const VoxelPart& a, const VoxelPart& b) { return PartOrder(a, b); });
        parts.erase(std::unique(parts.begin(), parts.end()), parts.end());
        task.Parts = std::move(parts);
        task.Unloaded = std::move(unloaded);
        task.Loaded = std::move(loaded);
        task.Snapshot = std::make_unique<VoxelWorld>(world.Settings());
        task.Snapshot->SetClear(world.ClearShared());
        for (const glm::ivec3& chunk : VoxelMeshState::SnapshotChunks(world, task.Parts))
            task.Snapshot->Insert(chunk, std::make_unique<VoxelChunk>(*world.Find(chunk)));
        task.SnapshotChunks = task.Snapshot->ChunkCount();
        m_Edits.clear(); // (the streamed chunks not taken stay queued)
        return task;
    }

    std::vector<VoxelPart> VoxelMeshChanges::Run(VoxelMeshState& state, Task& task, std::vector<VoxelPart>* removed, uint32_t threads)
    {
        std::vector<std::vector<VoxelQuad>> quads = VoxelMeshState::MeshParts(*task.Snapshot, task.Parts, threads, state.CornerLevels());
        return state.ApplyStream(task.Unloaded, task.Parts, std::move(quads), removed);
    }

    std::vector<std::vector<VoxelQuad>> VoxelMeshState::MeshParts(const VoxelWorld& voxels, const std::vector<VoxelPart>& parts, uint32_t threads,
                                                                  bool cornerLevels)
    {
        std::vector<std::vector<VoxelQuad>> quads(parts.size());
        VoxelParallelFor(parts.size(), threads == 0 ? VoxelBuildThreads() : threads, [&](size_t i)
        {
            if (voxels.Find(parts[i].Chunk))
                MeshChunkPart(voxels, parts[i].Chunk, parts[i].Offset(), quads[i], cornerLevels);
        });
        return quads;
    }

    std::vector<VoxelPart> VoxelMeshState::ApplyStream(const std::vector<glm::ivec3>& unloaded, const std::vector<VoxelPart>& parts,
                                                       std::vector<std::vector<VoxelQuad>> quads, std::vector<VoxelPart>* removed)
    {
        ankerl::unordered_dense::set<uint64_t> dirtyKeys;
        std::vector<VoxelPart> dirty;
        auto markDirty = [&](const VoxelPart& part)
        {
            const uint64_t key = ChunkKey(part.Chunk) * 8u + static_cast<uint64_t>(part.Index);
            if (dirtyKeys.insert(key).second)
                dirty.push_back(part);
        };
        std::vector<glm::ivec3> changedCorners, partCorners;
        // The unloaded chunks out: their corners out of the set (those that went split other parts' edges no more -- only corners on the
        // chunk's outer faces can lie in another chunk's parts; the rest touched only the chunk's own parts, gone with it).
        ankerl::unordered_dense::set<uint64_t> gone;
        for (const glm::ivec3& chunk : unloaded)
        {
            const auto found = m_Quads.find(ChunkKey(chunk));
            if (found == m_Quads.end())
                continue;
            gone.insert(found->first);
            const glm::ivec3 lo = chunk * ChunkSize, hi = lo + glm::ivec3(ChunkSize);
            for (int p = 0; p < 8; ++p)
            {
                const glm::ivec3 offset = VoxelPart{ chunk, p }.Offset();
                partCorners.clear();
                BorderCorners({ chunk, p }, found->second[p], partCorners); // (the chunk's faces are part borders)
                for (const glm::ivec3& corner : partCorners)
                    if (glm::any(glm::equal(corner, lo)) || glm::any(glm::equal(corner, hi)))
                        changedCorners.push_back(corner);
                m_Corners.Remove(chunk, offset, found->second[p]);
                if (removed && !found->second[p].empty())
                    removed->push_back({ chunk, p });
            }
            m_Quads.erase(found);
        }
        // The parts' new rectangles in (a part of a chunk unloaded in this step: not any more).
        for (size_t i = 0; i < parts.size() && i < quads.size(); ++i)
            if (!gone.contains(ChunkKey(parts[i].Chunk)))
                SetPartQuads(parts[i], std::move(quads[i]), changedCorners, markDirty);
        std::sort(changedCorners.begin(), changedCorners.end(), [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
        changedCorners.erase(std::unique(changedCorners.begin(), changedCorners.end()), changedCorners.end());
        MarkCornerParts(changedCorners, markDirty);
        std::sort(dirty.begin(), dirty.end(), PartOrder);
        return dirty;
    }
}
