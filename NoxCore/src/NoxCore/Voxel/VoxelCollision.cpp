#include "VoxelCollision.h"

#include "NoxCore/Core/WorldUnits.h"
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
                m_State = std::make_unique<MeshState>();
                m_Chunks = Build(*m_World->World(), WorldUnits::FromMeters(m_World->Desc().VoxelSize), &m_Cancel, m_State.get());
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

    std::vector<VoxelCollision::Chunk> VoxelCollision::Build(const VoxelWorld& voxels, float voxelSize, const std::atomic<bool>* cancel, MeshState* state)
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
        if (state && !cancelled())
        {
            // Kept for edits (Update): every part's rectangles and the corner set over them.
            state->VoxelSize = voxelSize;
            for (size_t c = 0; c < chunks.size(); ++c)
            {
                std::array<std::vector<VoxelQuad>, 8>& parts = state->Quads[ChunkKey(chunks[c])];
                for (int p = 0; p < 8; ++p)
                    parts[p] = std::move(quads[c * 8 + p]);
            }
            state->Corners = std::move(corners);
        }
        return result;
    }

    // ---- Edits (VX5) ------------------------------------------------------------------------------------------------------------

    VoxelCollision::VoxelCollision(CloneTag, const VoxelCollision& source, std::shared_ptr<const VoxelSceneWorld> world)
        : m_World(std::move(world)), m_Chunks(source.m_Chunks), m_Triangles(source.m_Triangles), m_BuildMs(source.m_BuildMs),
          m_State(source.m_State ? std::make_unique<MeshState>(*source.m_State) : nullptr)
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
        MeshState& state = *m_State;
        auto partOf = [](int p) { return glm::ivec3(p & 1, (p >> 1) & 1, (p >> 2) & 1); };

        // 1. The parts whose rectangles may have changed: a part's faces depend on its voxels and the one-voxel layer around it -- those
        //    within a voxel of the edit; every part of a newly loaded chunk and of its neighbours (they had taken it for air).
        ankerl::unordered_dense::set<uint64_t> fullChunks;
        for (const glm::ivec3& chunk : loadedChunks)
        {
            fullChunks.insert(ChunkKey(chunk));
            static constexpr glm::ivec3 faces[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
            for (const glm::ivec3& face : faces)
                fullChunks.insert(ChunkKey(chunk + face));
        }
        std::vector<std::pair<glm::ivec3, int>> parts; // chunk, part index
        auto addParts = [&](const glm::ivec3& chunk)
        {
            const bool full = fullChunks.contains(ChunkKey(chunk));
            for (int p = 0; p < 8; ++p)
            {
                const glm::ivec3 origin = PartOrigin(chunk, partOf(p));
                const glm::ivec3 lo = origin - glm::ivec3(1), hi = origin + glm::ivec3(MeshPartSize);
                if (full || !(glm::any(glm::lessThan(hi, editMin)) || glm::any(glm::greaterThan(lo, editMax))))
                    parts.emplace_back(chunk, p);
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

        // 2. Each meshed again; its old rectangles' corners out of the set, the new ones in; the corners that came or went noted.
        ankerl::unordered_dense::set<uint64_t> rebuild; // chunks whose triangles change
        std::vector<glm::ivec3> changedCorners, oldCorners, newCorners;
        std::vector<VoxelQuad> fresh;
        for (const auto& [chunk, p] : parts)
        {
            if (!voxels.Find(chunk))
                continue; // (not loaded: nothing to mesh)
            std::array<std::vector<VoxelQuad>, 8>& cached = state.Quads[ChunkKey(chunk)];
            fresh.clear();
            MeshChunkPart(voxels, chunk, partOf(p), fresh);
            const bool same = fresh.size() == cached[p].size() && std::equal(fresh.begin(), fresh.end(), cached[p].begin(), [](const VoxelQuad& a, const VoxelQuad& b)
            {
                return a.Face == b.Face && a.Slice == b.Slice && a.A == b.A && a.B == b.B && a.W == b.W && a.H == b.H && a.Material == b.Material;
            });
            if (same)
                continue;
            oldCorners.clear();
            newCorners.clear();
            VoxelCornerSet::Corners(chunk, partOf(p), cached[p], oldCorners);
            VoxelCornerSet::Corners(chunk, partOf(p), fresh, newCorners);
            state.Corners.Remove(chunk, partOf(p), cached[p]);
            state.Corners.Add(chunk, partOf(p), fresh);
            std::set_symmetric_difference(oldCorners.begin(), oldCorners.end(), newCorners.begin(), newCorners.end(), std::back_inserter(changedCorners),
                                          [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
            cached[p] = fresh;
            rebuild.insert(ChunkKey(chunk));
        }
        // 3. A corner that came or went on a chunk's boundary splits (or no longer splits) the neighbour's edges there too: every chunk
        //    whose closed box holds it is rebuilt (corners inside a chunk only touch that chunk).
        for (const glm::ivec3& corner : changedCorners)
        {
            const glm::ivec3 lo(FloorDiv(corner.x - 1, ChunkSize), FloorDiv(corner.y - 1, ChunkSize), FloorDiv(corner.z - 1, ChunkSize));
            const glm::ivec3 hi = ChunkOf(corner);
            for (int z = lo.z; z <= hi.z; ++z)
                for (int y = lo.y; y <= hi.y; ++y)
                    for (int x = lo.x; x <= hi.x; ++x)
                        if (state.Quads.contains(ChunkKey(glm::ivec3(x, y, z))))
                            rebuild.insert(ChunkKey(glm::ivec3(x, y, z)));
        }

        // 4. Those chunks' triangles from their rectangles and the corner set (the same as a full build gives).
        uint64_t triangles = m_Triangles;
        for (uint64_t key : rebuild)
        {
            const glm::ivec3 chunk = ChunkFromKey(key);
            const glm::ivec3 anchor = chunk * ChunkSize;
            VoxelCollisionMesh mesh;
            const std::array<std::vector<VoxelQuad>, 8>& cached = state.Quads[key];
            for (int p = 0; p < 8; ++p)
                if (!cached[p].empty())
                    BuildCollision(cached[p], PartOrigin(chunk, partOf(p)), anchor, &state.Corners, state.VoxelSize, mesh);
            Chunk result;
            result.Coord = chunk;
            result.Origin = glm::dvec3(anchor) * static_cast<double>(state.VoxelSize);
            result.Positions = std::move(mesh.Positions);
            result.Indices = std::move(mesh.Indices);
            result.Materials = std::move(mesh.Materials);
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
