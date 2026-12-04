#include "VoxelSceneWorld.h"

#include "VoxReader.h"
#include "VoxelStamp.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <future>
#include <limits>
#include <tuple>

namespace Nox::Voxel
{
    namespace
    {
        constexpr int32_t GridMargin = 2;
    }

    VoxelSceneWorld::VoxelSceneWorld(const VoxelSceneWorldDesc& desc)
        : m_Desc(desc)
    {
        m_Thread = std::thread([this]() { Build(); });
    }

    VoxelSceneWorld::~VoxelSceneWorld()
    {
        if (m_Thread.joinable())
            m_Thread.join();
    }

    void VoxelSceneWorld::Build()
    {
        const auto start = std::chrono::steady_clock::now();
        VoxelWorldSettings settings;
        settings.VoxelSize = std::clamp(m_Desc.VoxelSize, 0.05f, 1.0f);
        settings.Seed = m_Desc.Seed;

        std::shared_ptr<const VoxelGenerator> generator;
        if (m_Desc.Terrain)
        {
            const VoxelGeneratorSettings terrain = MakeDefaultTerrain(m_Table);
            m_GeneratorHash = terrain.Hash();
            generator = std::make_shared<VoxelGenerator>(terrain, settings.VoxelSize, settings.Seed);
        }
        m_World = std::make_unique<VoxelWorld>(settings, generator);
        m_World->SetSecretLayer(m_Desc.SecretLayer); // (a client that hides underground content: the public layer only, §3b)

        // The region: every column of it, from one chunk below its lowest surface to its highest (chunks above are empty, chunks further
        // down solid and enclosed -- nothing to draw until digging reaches them, VX5).
        const int32_t radius = std::clamp(m_Desc.RegionRadius, 1, 32);
        if (generator)
        {
            int32_t lowest = std::numeric_limits<int32_t>::max(), highest = std::numeric_limits<int32_t>::min();
            for (int32_t z = -radius; z < radius; ++z)
                for (int32_t x = -radius; x < radius; ++x)
                    if (const ColumnHeights* column = m_World->Column(x, z))
                    {
                        lowest = std::min(lowest, column->MinSurface);
                        highest = std::max(highest, column->MaxSurface);
                    }
            if (lowest <= highest)
                m_World->LoadRegion(glm::ivec3(-radius, FloorDiv(lowest, ChunkSize) - 1, -radius),
                                    glm::ivec3(radius - 1, FloorDiv(highest, ChunkSize), radius - 1));
        }

        if (!m_Desc.StampFile.empty())
        {
            Vox::Scene scene;
            std::string error;
            if (!Vox::ReadVoxFile(m_Desc.StampFile, scene, error))
                m_Warning = "the stamp " + m_Desc.StampFile.filename().string() + " could not be read: " + error;
            else
            {
                StampOptions options;
                options.Origin = m_Desc.StampPosition;
                options.Pivot = StampPivot::BottomCenter;
                options.Materials = StampMaterials::AddEntries;
                options.NamePrefix = m_Desc.StampFile.stem().string();
                if (m_Desc.StampOnTerrain && generator)
                {
                    const glm::ivec3 chunk = ChunkOf(glm::ivec3(m_Desc.StampPosition.x, 0, m_Desc.StampPosition.z));
                    const glm::ivec3 local = LocalOf(glm::ivec3(m_Desc.StampPosition.x, 0, m_Desc.StampPosition.z));
                    if (const ColumnHeights* column = m_World->Column(chunk.x, chunk.z))
                        options.Origin.y += column->Heights[local.x + local.z * ChunkSize] + 1; // on top of the surface voxel
                }
                m_StampedVoxels = StampVoxScene(*m_World, m_Table, scene, options).Voxels;
            }
        }

        // The scene's saved edits (VX5 part 2): on the terrain and stamp they were made on -- on other terrain they are applied anyway,
        // and the warning says so.
        if (m_Desc.Edits && !m_Desc.Edits->Empty())
        {
            const VoxelEdits& edits = *m_Desc.Edits;
            auto warn = [this](const std::string& text) { m_Warning += (m_Warning.empty() ? "" : "; ") + text; };
            if (edits.GeneratorHash != m_GeneratorHash || edits.Seed != m_Desc.Seed || std::abs(edits.VoxelSize - settings.VoxelSize) > 1e-6f)
                warn("the saved edits were made on other terrain (the generator, seed or voxel size changed since): they are applied on this one");
            uint32_t missing = 0;
            for (const glm::ivec3& chunk : edits.ApplyTo(*m_World, m_Table, [radius](const glm::ivec3& c)
                 { return c.x >= -radius && c.x < radius && c.z >= -radius && c.z < radius; }, missing))
                m_EditedChunks.insert(ChunkKey(chunk));
            if (missing > 0)
                warn(std::to_string(missing) + " saved edit(s) name a material the world does not have (skipped)");
        }

        // Chunks nearest the origin first: they are uploaded first (a few a frame), so the middle of the world appears first.
        std::vector<glm::ivec3> positions;
        m_World->ForEachChunk([&positions](const glm::ivec3& chunk, const VoxelChunk& data)
        {
            if (!data.IsEmpty())
                positions.push_back(chunk);
        });
        std::sort(positions.begin(), positions.end(), [](const glm::ivec3& a, const glm::ivec3& b)
        {
            const int64_t da = int64_t(a.x) * a.x + int64_t(a.z) * a.z, db = int64_t(b.x) * b.x + int64_t(b.z) * b.z;
            return da != db ? da < db : std::tie(a.y, a.x, a.z) < std::tie(b.y, b.x, b.z);
        });
        std::vector<Gpu::PackedChunk> chunks;
        chunks.reserve(positions.size());
        for (const glm::ivec3& chunk : positions)
            if (std::optional<Gpu::PackedChunk> packed = Gpu::PackChunk(*m_World, chunk))
                chunks.push_back(std::move(*packed));
        // (A grid with two chunks of room on every side and spare GPU capacity: edits -- VX5 -- that load chunks below or build above,
        // and that grow a chunk's bricks, need no new buffers.)
        m_Packed = Gpu::AssembleWorld(chunks, GridMargin);
        Gpu::ReserveCapacity(m_Packed);
        m_Materials = Gpu::PackMaterials(m_Table);
        IndexSlots();
        m_BuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        m_Ready.store(true, std::memory_order_release);
    }

    // ---- Editing (VX5) ----------------------------------------------------------------------------------------------------------

    VoxelSceneWorld::VoxelSceneWorld(CloneTag, const VoxelSceneWorld& source)
        : m_Desc(source.m_Desc), m_World(source.m_World->Clone()), m_Table(source.m_Table), m_Packed(source.m_Packed),
          m_Materials(source.m_Materials), m_Warning(source.m_Warning), m_BuildMs(source.m_BuildMs), m_StampedVoxels(source.m_StampedVoxels),
          m_GpuSource(source.GpuSource()), m_Generation(source.m_Generation), m_EditRevision(source.m_EditRevision),
          m_EditsSinceRepack(source.m_EditsSinceRepack), m_SlotOf(source.m_SlotOf), m_EditedChunks(source.m_EditedChunks),
          m_GeneratorHash(source.m_GeneratorHash), m_SurfaceOf(source.m_SurfaceOf)
    {
        m_Ready.store(true, std::memory_order_release);
    }

    std::shared_ptr<VoxelSceneWorld> VoxelSceneWorld::CloneForEditing() const
    {
        return std::make_shared<VoxelSceneWorld>(CloneTag{}, *this);
    }

    void VoxelSceneWorld::IndexSlots()
    {
        m_SlotOf.clear();
        m_SurfaceOf.assign(m_Packed.Chunks.size(), {});
        for (uint32_t slot = 0; slot < m_Packed.Chunks.size(); ++slot)
            m_SlotOf[ChunkKey(m_Packed.Chunks[slot].Chunk)] = slot;
        for (uint32_t entry : m_Packed.SurfaceList)
        {
            const uint32_t slot = entry >> 9u;
            if (slot < m_SurfaceOf.size())
                m_SurfaceOf[slot].push_back(static_cast<uint16_t>(entry & 511u));
        }
    }

    void VoxelSceneWorld::RebuildSurfaceList()
    {
        m_Packed.SurfaceList.clear();
        for (uint32_t slot = 0; slot < m_SurfaceOf.size(); ++slot)
        {
            for (uint16_t brick : m_SurfaceOf[slot])
                m_Packed.SurfaceList.push_back(slot << 9u | brick);
            if (slot < m_Packed.SurfaceEnd.size())
                m_Packed.SurfaceEnd[slot] = static_cast<uint32_t>(m_Packed.SurfaceList.size());
        }
    }

    void VoxelSceneWorld::Repack()
    {
        // Every chunk with voxels, the existing slots' order first (the middle of the world stays first), new chunks after.
        std::vector<glm::ivec3> order;
        ankerl::unordered_dense::set<uint64_t> seen;
        for (const Gpu::ChunkRecord& record : m_Packed.Chunks)
            if (const VoxelChunk* chunk = m_World->Find(record.Chunk); chunk && !chunk->IsEmpty() && seen.insert(ChunkKey(record.Chunk)).second)
                order.push_back(record.Chunk);
        std::vector<glm::ivec3> added;
        m_World->ForEachChunk([&](const glm::ivec3& position, const VoxelChunk& chunk)
        {
            if (!chunk.IsEmpty() && !seen.contains(ChunkKey(position)))
                added.push_back(position);
        });
        std::sort(added.begin(), added.end(), [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x); });
        order.insert(order.end(), added.begin(), added.end());
        std::vector<Gpu::PackedChunk> chunks;
        chunks.reserve(order.size());
        for (const glm::ivec3& position : order)
            if (std::optional<Gpu::PackedChunk> packed = Gpu::PackChunk(*m_World, position))
                chunks.push_back(std::move(*packed));
        m_Packed = Gpu::AssembleWorld(chunks, GridMargin);
        Gpu::ReserveCapacity(m_Packed);
        IndexSlots();
        ++m_Generation;
        m_EditsSinceRepack = 0;
    }

    bool VoxelSceneWorld::InRegion(const glm::ivec3& chunk) const
    {
        const int32_t radius = std::clamp(m_Desc.RegionRadius, 1, 32);
        return chunk.x >= -radius && chunk.x < radius && chunk.z >= -radius && chunk.z < radius;
    }

    VoxelSceneWorld::EditResult VoxelSceneWorld::Apply(const VoxelBrush& brush, const std::function<bool(const glm::ivec3& chunk)>& only)
    {
        const auto start = std::chrono::steady_clock::now();
        EditResult result;
        // Inside the region's columns only (outside them nothing was generated: no half-chunks of terrain appear beyond its edge).
        result.Brush = ApplyBrush(*m_World, brush, [this](const glm::ivec3& chunk) { return InRegion(chunk); }, only);
        if (result.Brush.ChangedVoxels == 0 && result.Brush.LoadedChunks.empty())
            return result;
        CommitEdit(result, brush.MinVoxel(), brush.MaxVoxel());
        result.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return result;
    }

    VoxelSceneWorld::EditResult VoxelSceneWorld::ReplaceChunks(std::vector<std::pair<glm::ivec3, std::unique_ptr<VoxelChunk>>> chunks, glm::ivec3& lo,
                                                               glm::ivec3& hi)
    {
        const auto start = std::chrono::steady_clock::now();
        EditResult result;
        lo = glm::ivec3(std::numeric_limits<int32_t>::max());
        hi = glm::ivec3(std::numeric_limits<int32_t>::min());
        for (auto& [position, data] : chunks)
        {
            if (!InRegion(position) || position.y < m_World->MinChunkY() || position.y > m_World->MaxChunkY())
                continue;
            const bool existed = m_World->Find(position) != nullptr;
            if (!data)
            {
                // What the generator makes there (the sender never loaded it).
                if (existed)
                    m_World->Unload(position);
                if (!m_World->Load(position))
                    continue;
            }
            else if (!m_World->Insert(position, std::move(data)))
                continue; // (outside the vertical limits)
            (existed ? result.Brush.ChangedChunks : result.Brush.LoadedChunks).push_back(position);
            lo = glm::min(lo, position * ChunkSize);
            hi = glm::max(hi, position * ChunkSize + glm::ivec3(ChunkSize - 1));
        }
        if (result.Brush.ChangedChunks.empty() && result.Brush.LoadedChunks.empty())
        {
            lo = hi = glm::ivec3(0);
            return result;
        }
        CommitEdit(result, lo, hi);
        result.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return result;
    }

    VoxelSceneWorld::EditResult VoxelSceneWorld::SetVoxels(const std::vector<std::pair<glm::ivec3, MaterialId>>& voxels, glm::ivec3& lo, glm::ivec3& hi)
    {
        const auto start = std::chrono::steady_clock::now();
        EditResult result;
        lo = glm::ivec3(std::numeric_limits<int32_t>::max());
        hi = glm::ivec3(std::numeric_limits<int32_t>::min());
        ankerl::unordered_dense::set<uint64_t> changed, loaded;
        for (const auto& [voxel, material] : voxels)
        {
            const glm::ivec3 chunkPos = ChunkOf(voxel);
            if (!InRegion(chunkPos))
                continue;
            VoxelChunk* chunk = m_World->Find(chunkPos);
            if (!chunk)
            {
                chunk = m_World->Load(chunkPos);
                if (!chunk)
                    continue; // (outside the vertical limits)
                loaded.insert(ChunkKey(chunkPos));
            }
            const glm::ivec3 local = LocalOf(voxel);
            if (chunk->Get(local.x, local.y, local.z) == material)
                continue;
            chunk->Set(local.x, local.y, local.z, material);
            ++result.Brush.ChangedVoxels;
            changed.insert(ChunkKey(chunkPos));
            lo = glm::min(lo, voxel);
            hi = glm::max(hi, voxel);
        }
        for (uint64_t key : loaded)
            result.Brush.LoadedChunks.push_back(ChunkFromKey(key));
        for (uint64_t key : changed)
            if (!loaded.contains(key))
                result.Brush.ChangedChunks.push_back(ChunkFromKey(key));
        if (result.Brush.ChangedVoxels == 0 && result.Brush.LoadedChunks.empty())
        {
            lo = hi = glm::ivec3(0);
            return result;
        }
        if (lo.x > hi.x) // (only loaded chunks, nothing set)
        {
            lo = result.Brush.LoadedChunks.front() * ChunkSize;
            hi = lo + glm::ivec3(ChunkSize - 1);
        }
        CommitEdit(result, lo, hi);
        result.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return result;
    }

    void VoxelSceneWorld::CommitEdit(EditResult& result, const glm::ivec3& lo, const glm::ivec3& hi)
    {
        for (const std::vector<glm::ivec3>* list : { &result.Brush.ChangedChunks, &result.Brush.LoadedChunks })
            for (const glm::ivec3& chunk : *list)
                m_EditedChunks.insert(ChunkKey(chunk));

        // The chunks to repack: the changed and loaded ones, and the face neighbours whose bricks on the shared face may have become
        // visible or hidden (the surface test reads across): those of a changed chunk the brush reaches the face of, every neighbour of
        // a newly loaded chunk (before, they took it for air).
        ankerl::unordered_dense::set<uint64_t> keys;
        auto add = [&](const glm::ivec3& chunk)
        {
            if (m_World->Find(chunk))
                keys.insert(ChunkKey(chunk));
        };
        static constexpr glm::ivec3 faces[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        for (const glm::ivec3& chunk : result.Brush.ChangedChunks)
        {
            add(chunk);
            const glm::ivec3 first = chunk * ChunkSize, last = first + glm::ivec3(ChunkSize - 1);
            for (int axis = 0; axis < 3; ++axis)
            {
                glm::ivec3 step(0);
                step[axis] = 1;
                if (hi[axis] >= last[axis])
                    add(chunk + step);
                if (lo[axis] <= first[axis])
                    add(chunk - step);
            }
        }
        for (const glm::ivec3& chunk : result.Brush.LoadedChunks)
        {
            add(chunk);
            for (const glm::ivec3& face : faces)
                add(chunk + face);
        }
        for (uint64_t key : keys)
            result.RepackedChunks.push_back(ChunkFromKey(key));
        std::sort(result.RepackedChunks.begin(), result.RepackedChunks.end(), [](const glm::ivec3& a, const glm::ivec3& b)
        {
            return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x);
        });

        // Each into its slot (a new chunk: a new slot), its bricks and palette appended to the spare room. Out of room, or a chunk
        // outside the grid: everything repacked.
        bool repack = false;
        for (const glm::ivec3& position : result.RepackedChunks)
        {
            std::optional<Gpu::PackedChunk> packed = Gpu::PackChunk(*m_World, position);
            if (!packed)
                continue;
            auto found = m_SlotOf.find(ChunkKey(position));
            uint32_t slot = 0;
            if (found == m_SlotOf.end())
            {
                if (packed->Bricks.empty() && packed->SurfaceBricks.empty() &&
                    std::all_of(packed->Entries.begin(), packed->Entries.end(), [](uint32_t e) { return e == Gpu::EntryEmpty; }))
                    continue; // (all air: nothing to draw, no slot)
                const glm::ivec3 g = position - m_Packed.GridMin;
                if (m_Packed.Chunks.size() >= m_Packed.ChunkCapacity || glm::any(glm::lessThan(g, glm::ivec3(0))) ||
                    glm::any(glm::greaterThanEqual(g, m_Packed.GridSize)))
                {
                    repack = true;
                    break;
                }
                slot = static_cast<uint32_t>(m_Packed.Chunks.size());
                m_Packed.Chunks.emplace_back();
                m_Packed.BrickTable.resize(m_Packed.BrickTable.size() + Gpu::BricksPerChunk, Gpu::EntryEmpty);
                m_Packed.PoolEnd.push_back(0);
                m_Packed.PaletteEnd.push_back(0);
                m_Packed.SurfaceEnd.push_back(0);
                m_SurfaceOf.emplace_back();
                m_SlotOf[ChunkKey(position)] = slot;
                m_Packed.Grid[g.x + m_Packed.GridSize.x * (g.y + m_Packed.GridSize.y * static_cast<size_t>(g.z))] = slot;
            }
            else
                slot = found->second;
            // Only what changed is appended: a full brick whose words are already in the pool (an untouched brick -- the chunk's
            // palette indices stay put as it grows) keeps its place, the palette too when it is the same. (A face neighbour usually
            // appends nothing: only its surface list changes.)
            Gpu::ChunkRecord& record = m_Packed.Chunks[slot];
            const bool samePalette = record.PaletteSize == packed->Palette.size() &&
                                     record.PaletteOffset + record.PaletteSize <= m_Packed.Palettes.size() &&
                                     std::equal(packed->Palette.begin(), packed->Palette.end(), m_Packed.Palettes.begin() + record.PaletteOffset);
            const bool sameWidth = (record.Flags & Gpu::ChunkTwoByteIndices) == (packed->TwoByteIndices ? Gpu::ChunkTwoByteIndices : 0u);
            const uint32_t brickWords = Gpu::FullBrickWords(packed->TwoByteIndices);
            std::array<uint32_t, Gpu::BricksPerChunk> entries{};
            uint32_t appendWords = 0;
            for (uint32_t brick = 0; brick < Gpu::BricksPerChunk; ++brick)
            {
                const uint32_t entry = packed->Entries[brick];
                if ((entry & Gpu::EntryFull) == 0u)
                {
                    entries[brick] = entry;
                    continue;
                }
                const uint32_t old = m_Packed.BrickTable[slot * Gpu::BricksPerChunk + brick];
                const uint32_t* fresh = packed->Bricks.data() + (entry & Gpu::EntryPayload);
                if (samePalette && sameWidth && (old & Gpu::EntryFull) != 0u && (old & Gpu::EntryPayload) + brickWords <= m_Packed.Pool.size() &&
                    std::equal(fresh, fresh + brickWords, m_Packed.Pool.begin() + (old & Gpu::EntryPayload)))
                    entries[brick] = old;
                else
                {
                    entries[brick] = Gpu::EntryFull | (static_cast<uint32_t>(m_Packed.Pool.size()) + appendWords); // (placed below)
                    appendWords += brickWords;
                }
            }
            if (m_Packed.Pool.size() + appendWords > m_Packed.PoolCapacity ||
                (!samePalette && m_Packed.Palettes.size() + packed->Palette.size() > m_Packed.PaletteCapacity))
            {
                repack = true;
                break;
            }
            for (uint32_t brick = 0; brick < Gpu::BricksPerChunk; ++brick)
            {
                const uint32_t entry = packed->Entries[brick];
                if ((entry & Gpu::EntryFull) != 0u && (entries[brick] & Gpu::EntryPayload) >= m_Packed.Pool.size())
                {
                    const uint32_t* fresh = packed->Bricks.data() + (entry & Gpu::EntryPayload);
                    m_Packed.Pool.insert(m_Packed.Pool.end(), fresh, fresh + brickWords); // (in the order the offsets were given)
                }
                m_Packed.BrickTable[slot * Gpu::BricksPerChunk + brick] = entries[brick];
            }
            record.Chunk = position;
            if (!samePalette)
            {
                record.PaletteOffset = static_cast<uint32_t>(m_Packed.Palettes.size());
                record.PaletteSize = static_cast<uint32_t>(packed->Palette.size());
                m_Packed.Palettes.insert(m_Packed.Palettes.end(), packed->Palette.begin(), packed->Palette.end());
            }
            record.Flags = packed->TwoByteIndices ? Gpu::ChunkTwoByteIndices : 0u;
            m_SurfaceOf[slot] = std::move(packed->SurfaceBricks);
        }

        if (repack)
        {
            Repack();
            result.Repacked = true;
        }
        else
        {
            RebuildSurfaceList();
            // New slots get open sky until the worker's sky light arrives (a frame or two).
            m_Packed.SkyLight.resize(m_Packed.Chunks.size() * Gpu::SkyLightWordsPerChunk, 0x0f0f0f0fu);
            m_SkyLightStale = true;
            ++m_EditsSinceRepack;
        }
        ++m_EditRevision;
        UpdateSkyLight();
    }

    bool VoxelSceneWorld::UpdateSkyLight()
    {
        // The sky light floods the whole grid (a cave opened to the sky lights up as far as the light reaches): ~10 ms for a few hundred
        // chunks -- on a worker thread from a copy of the brick table, the result swapped in here (the next frame or the one after).
        bool changed = false;
        if (m_SkyJob.valid() && m_SkyJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            SkyJobResult job = m_SkyJob.get();
            if (job.Generation == m_Generation && job.SkyLight.size() <= m_Packed.Chunks.size() * Gpu::SkyLightWordsPerChunk)
            {
                std::copy(job.SkyLight.begin(), job.SkyLight.end(), m_Packed.SkyLight.begin());
                ++m_EditRevision; // (the renderer uploads the tables again)
                changed = true;
            }
        }
        if (m_SkyLightStale && !m_SkyJob.valid())
        {
            m_SkyLightStale = false;
            Gpu::PackedWorld input;
            input.Chunks = m_Packed.Chunks;
            input.BrickTable = m_Packed.BrickTable;
            input.GridMin = m_Packed.GridMin;
            input.GridSize = m_Packed.GridSize;
            input.Grid = m_Packed.Grid;
            m_SkyJob = std::async(std::launch::async, [input = std::move(input), generation = m_Generation]() mutable
            {
                Gpu::ComputeSkyLight(input);
                return SkyJobResult{ generation, std::move(input.SkyLight) };
            });
        }
        return changed;
    }

    void VoxelSceneWorld::FinishSkyLight()
    {
        while (m_SkyLightStale || m_SkyJob.valid())
        {
            if (m_SkyJob.valid())
                m_SkyJob.wait();
            UpdateSkyLight();
        }
    }

    std::vector<glm::ivec3> VoxelSceneWorld::EditedChunks() const
    {
        std::vector<glm::ivec3> chunks;
        chunks.reserve(m_EditedChunks.size());
        for (uint64_t key : m_EditedChunks)
            chunks.push_back(ChunkFromKey(key));
        return chunks;
    }
}
