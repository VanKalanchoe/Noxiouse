#include "VoxelSceneWorld.h"

#include "VoxReader.h"
#include "VoxelBiomeTerrain.h"
#include "VoxelGenerator.h"
#include "VoxelMeshState.h"
#include "VoxelStamp.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Profiling/Profiler.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <future>
#include <limits>
#include <optional>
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
        m_Cancel->store(true, std::memory_order_relaxed);
        if (m_Thread.joinable())
            m_Thread.join();
        FinishStreaming(); // (column jobs read the generator)
    }

    void VoxelSceneWorld::Build()
    {
        const auto start = std::chrono::steady_clock::now();
        VoxelWorldSettings settings;
        settings.VoxelSize = std::clamp(m_Desc.VoxelSize, 0.05f, 1.0f);
        settings.Seed = m_Desc.Seed;

        std::shared_ptr<const VoxelGenerator> generator;
        std::shared_ptr<const std::vector<uint8_t>> passableMaterials, leafMaterials; // (null: none)
        if (m_Desc.Terrain && m_Desc.Generator)
        {
            auto biomes = std::make_shared<VoxelBiomeTerrain>(*m_Desc.Generator, settings.VoxelSize, settings.Seed, m_Table,
                [folder = m_Desc.AssetFolder](const std::string& file, Vox::Scene& scene, std::string& error)
                {
                    std::vector<char> data; // (from the packaged game's pack too)
                    if (!VFS::ReadBytes(folder / std::filesystem::u8path(file), data))
                    {
                        error = "the file is not there";
                        return false;
                    }
                    return Vox::ReadVox(reinterpret_cast<const uint8_t*>(data.data()), data.size(), scene, error);
                });
            if (biomes->Error().empty())
            {
                m_GeneratorHash = biomes->Hash();
                generator = std::make_shared<VoxelGenerator>(biomes, settings.VoxelSize, settings.Seed);
                auto passable = std::make_shared<std::vector<uint8_t>>(m_Table.Size(), uint8_t(0));
                auto leaves = std::make_shared<std::vector<uint8_t>>(m_Table.Size(), uint8_t(0));
                bool anyLeaves = false;
                for (size_t id = 0; id < m_Table.Size(); ++id)
                {
                    const VoxelMaterial& material = m_Table.Get(static_cast<MaterialId>(id));
                    (*passable)[id] = material.Passable;
                    (*leaves)[id] = material.Leaves ? VoxelWorld::Leaf : material.Trunk ? VoxelWorld::Trunk : VoxelWorld::NoLeaf;
                    anyLeaves = anyLeaves || material.Leaves;
                }
                passableMaterials = std::move(passable);
                if (anyLeaves)
                    leafMaterials = std::move(leaves);
                m_Warning = biomes->Warning();
            }
            else
                m_Warning = "the World Generator cannot be used, the default terrain is shown: " + biomes->Error();
        }
        if (m_Desc.Terrain && !generator)
        {
            m_Table = {};
            const VoxelGeneratorSettings terrain = MakeDefaultTerrain(m_Table);
            m_GeneratorHash = terrain.Hash();
            generator = std::make_shared<VoxelGenerator>(terrain, settings.VoxelSize, settings.Seed);
        }
        m_World = std::make_unique<VoxelWorld>(settings, generator);
        m_World->SetPassable(passableMaterials);
        m_World->SetLeaves(leafMaterials);
        m_World->SetSecretLayer(m_Desc.SecretLayer); // (a client that hides underground content: the public layer only, §3b)

        // The region: every column of it, from one chunk below its lowest surface to its highest (chunks above are empty, chunks further
        // down solid and enclosed -- nothing to draw until digging reaches them, VX5).
        // (Streaming: a small area first -- the world shows and Play starts at once -- the streamer fills the view distance, nearest first.)
        const int32_t radius = m_Desc.Streaming ? std::clamp(std::min(m_Desc.ViewDistance, 4), 1, 64) : std::clamp(m_Desc.RegionRadius, 1, 32);
        if (generator)
        {
            int32_t lowest = std::numeric_limits<int32_t>::max(), highest = std::numeric_limits<int32_t>::min();
            for (int32_t z = -radius; z < radius; ++z)
                for (int32_t x = -radius; x < radius; ++x)
                    if (const ColumnHeights* column = m_World->Column(x, z))
                    {
                        lowest = std::min(lowest, column->MinSurface);
                        highest = std::max(highest, column->MaxContent);
                    }
            if (lowest <= highest)
                m_World->LoadRegion(glm::ivec3(-radius, FloorDiv(lowest, ChunkSize) - 1, -radius),
                                    glm::ivec3(radius - 1, FloorDiv(highest, ChunkSize), radius - 1));
        }

        glm::ivec3 stampMin(1), stampMax(0); // (the chunks the stamp wrote into; none: min > max)
        if (!m_Desc.StampFile.empty())
        {
            Vox::Scene scene;
            std::string error;
            if (!Vox::ReadVoxFile(m_Desc.StampFile, scene, error))
                m_Warning += (m_Warning.empty() ? "" : "; ") + ("the stamp " + m_Desc.StampFile.filename().string() + " could not be read: " + error);
            else
            {
                StampOptions options;
                options.Origin = m_Desc.StampPosition;
                options.Pivot = StampPivot::BottomCenter;
                options.Materials = StampMaterials::AddEntries;
                options.NamePrefix = m_Desc.StampFile.stem().string();
                options.FootstepSurface = m_Desc.StampSurface;
                if (m_Desc.StampOnTerrain && generator)
                {
                    const glm::ivec3 chunk = ChunkOf(glm::ivec3(m_Desc.StampPosition.x, 0, m_Desc.StampPosition.z));
                    const glm::ivec3 local = LocalOf(glm::ivec3(m_Desc.StampPosition.x, 0, m_Desc.StampPosition.z));
                    if (const ColumnHeights* column = m_World->Column(chunk.x, chunk.z))
                        options.Origin.y += column->Heights[local.x + local.z * ChunkSize] + 1; // on top of the surface voxel
                }
                const StampResult stamped = StampVoxScene(*m_World, m_Table, scene, options);
                m_StampedVoxels = stamped.Voxels;
                if (stamped.Voxels > 0)
                {
                    stampMin = ChunkOf(stamped.Min);
                    stampMax = ChunkOf(stamped.Max);
                }
            }
        }

        // The table is complete now: which materials are glass.
        auto clear = std::make_shared<std::vector<uint8_t>>(m_Table.Size(), uint8_t(0));
        bool anyClear = false;
        for (size_t id = 1; id < m_Table.Size(); ++id)
        {
            (*clear)[id] = m_Table.Get(static_cast<MaterialId>(id)).IsClear();
            anyClear = anyClear || (*clear)[id] != 0;
        }
        if (anyClear)
            m_World->SetClear(std::move(clear));

        // Block textures (by material name; a stamped model's materials are "<file name> <palette index>").
        for (const VoxelBlockTexture& block : m_Desc.BlockTextures)
        {
            const MaterialId id = m_Table.Find(block.Material);
            if (id == Air)
            {
                if (!block.Material.empty())
                    m_Warning += (m_Warning.empty() ? "" : "; ") + ("block textures name a material the world does not have (" + block.Material + ")");
                continue;
            }
            VoxelMaterial& material = m_Table.Edit(id);
            material.TopTexture = block.Top;
            material.SideTexture = block.Side;
            material.BottomTexture = block.Bottom;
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
        m_World->ForEachChunk([this](const glm::ivec3& chunk, const VoxelChunk&)
        {
            m_Columns[ChunkKey(glm::ivec3(chunk.x, 0, chunk.z))].push_back(chunk.y);
        });
        if (m_Desc.Streaming)
        {
            // Room for the steady state: about pi (ViewDistance + 2)^2 columns of as many chunks as the first build's columns hold (a
            // third more), so streaming reuses freed space instead of repacking as the world fills.
            const double columns = 3.14159 * std::pow(std::clamp(m_Desc.ViewDistance, 1, 64) + 2.0, 2.0) * 1.33;
            const double perColumn = m_Columns.empty() ? 4.0 : static_cast<double>(m_Packed.Chunks.size()) / static_cast<double>(m_Columns.size());
            const double scale = std::max(1.0, columns * perColumn / std::max<double>(static_cast<double>(m_Packed.Chunks.size()), 1.0));
            m_Packed.ChunkCapacity = std::max<uint32_t>(m_Packed.ChunkCapacity, static_cast<uint32_t>(columns * perColumn) + 16);
            m_Packed.PoolCapacity = std::max<uint32_t>(m_Packed.PoolCapacity, static_cast<uint32_t>(std::min(m_Packed.Pool.size() * scale + (1u << 20), 1.0e9)));
            m_Packed.PaletteCapacity = std::max<uint32_t>(m_Packed.PaletteCapacity, static_cast<uint32_t>(std::min(m_Packed.Palettes.size() * scale + (1u << 16), 2.0e8)));
            // A stamped model's chunks are kept (encoded) when streamed out -- only those it wrote into (every chunk of the first build
            // was before: each zstd-encoded on the scene's thread as it streamed out, 2.5-5 ms a column in the user's 1 m world).
            if (stampMin.x <= stampMax.x)
                m_World->ForEachChunk([&](const glm::ivec3& chunk, const VoxelChunk&)
                {
                    if (glm::all(glm::greaterThanEqual(chunk, stampMin)) && glm::all(glm::lessThanEqual(chunk, stampMax)))
                        m_KeepChunks.insert(ChunkKey(chunk));
                });
        }
        m_Materials = Gpu::PackMaterials(m_Table);
        IndexSlots();
        ReserveStorage();
        m_BuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        m_Ready.store(true, std::memory_order_release);
    }

    // ---- Editing (VX5) ----------------------------------------------------------------------------------------------------------

    VoxelSceneWorld::VoxelSceneWorld(CloneTag, const VoxelSceneWorld& source)
        : m_Desc(source.m_Desc), m_World(source.m_World->Clone()), m_Table(source.m_Table), m_Packed(source.m_Packed),
          m_Materials(source.m_Materials), m_Warning(source.m_Warning), m_BuildMs(source.m_BuildMs), m_StampedVoxels(source.m_StampedVoxels),
          m_GpuSource(source.GpuSource()), m_Generation(source.m_Generation), m_EditRevision(source.m_EditRevision),
          m_EditsSinceRepack(source.m_EditsSinceRepack), m_SlotOf(source.m_SlotOf), m_EditedChunks(source.m_EditedChunks),
          m_GeneratorHash(source.m_GeneratorHash), m_SurfaceOf(source.m_SurfaceOf), m_SurfaceRanges(source.m_SurfaceRanges),
          m_FreeSurface(source.m_FreeSurface), m_FreePool(source.m_FreePool),
          m_FreePalettes(source.m_FreePalettes), m_FreeSlots(source.m_FreeSlots), m_PaletteWords(source.m_PaletteWords),
          m_RetiredPool(source.m_RetiredPool),
          m_RetiredPalettes(source.m_RetiredPalettes), m_RetiredSlots(source.m_RetiredSlots), m_Frame(source.m_Frame),
          m_PoolWrites(source.m_PoolWrites), m_PaletteWrites(source.m_PaletteWrites), m_WriteSequence(source.m_WriteSequence),
          m_OldestWriteSequence(source.m_OldestWriteSequence), m_GridRevision(source.m_GridRevision), m_SlotWrites(source.m_SlotWrites),
          m_SkyWrites(source.m_SkyWrites), m_SurfaceWrites(source.m_SurfaceWrites), m_ChangedBoxes(source.m_ChangedBoxes),
          m_OldestChangedRevision(source.m_OldestChangedRevision), m_SlotSequence(source.m_SlotSequence), m_OldestSlotSequence(source.m_OldestSlotSequence),
          m_GridSequence(source.m_GridSequence), m_SurfaceSequence(source.m_SurfaceSequence), m_Columns(source.m_Columns),
          m_Retained(source.m_Retained), m_KeepChunks(source.m_KeepChunks), m_ColumnsLoaded(source.m_ColumnsLoaded),
          m_ColumnsUnloaded(source.m_ColumnsUnloaded)
    {
        ReserveStorage(); // (a copied vector holds only its size)
        m_StreamCenters = source.m_StreamCenters;
        m_ColumnsRevision = source.m_ColumnsRevision + 1;
        {
            const std::scoped_lock lock(source.m_FarEditsMutex);
            m_FarEdits = source.m_FarEdits;
        }
        m_CopiedFrom = source.m_Id;
        m_BaseWriteSequence = source.m_WriteSequence;
        m_BaseSlotSequence = source.m_SlotSequence;
        m_BaseGeneration = source.m_Generation;
        // (Columns the source was still generating are not the copy's: it starts them again.)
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
        m_PaletteWords.resize(m_Packed.Chunks.size());
        for (uint32_t slot = 0; slot < m_Packed.Chunks.size(); ++slot)
            m_PaletteWords[slot] = m_Packed.Chunks[slot].PaletteSize; // (packed exactly)
        for (uint32_t slot = 0; slot < m_Packed.Chunks.size(); ++slot)
            if ((m_Packed.Chunks[slot].Flags & Gpu::ChunkFree) == 0u)
                m_SlotOf[ChunkKey(m_Packed.Chunks[slot].Chunk)] = slot;
        for (uint32_t entry : m_Packed.SurfaceList)
        {
            const uint32_t slot = Gpu::SurfaceSlot(entry);
            if (entry != Gpu::SurfaceHole && slot < m_SurfaceOf.size())
                m_SurfaceOf[slot].push_back(static_cast<uint16_t>(Gpu::SurfaceBrick(entry)));
        }
        // (Assembled: each slot's bricks together, in slot order -- its range exactly that long.)
        m_SurfaceRanges.assign(m_Packed.Chunks.size(), {});
        for (uint32_t slot = 0; slot < m_Packed.Chunks.size() && slot < m_Packed.SurfaceEnd.size(); ++slot)
        {
            const uint32_t begin = slot == 0 ? 0u : m_Packed.SurfaceEnd[slot - 1];
            m_SurfaceRanges[slot] = { begin, m_Packed.SurfaceEnd[slot] - begin };
        }
        m_FreeSurface.clear();
        ++m_SurfaceSequence; // (the renderer uploads the list whole)
    }

    bool VoxelSceneWorld::WriteSurface(uint32_t slot)
    {
        const std::vector<uint16_t>& bricks = m_SurfaceOf[slot];
        SurfaceRange& range = m_SurfaceRanges[slot];
        const uint32_t count = static_cast<uint32_t>(bricks.size());
        auto record = [this](uint32_t offset, uint32_t words)
        {
            m_SurfaceWrites.push_back({ offset, words, ++m_SlotSequence });
            if (m_SurfaceWrites.size() > 65536)
            {
                m_SurfaceWrites.erase(m_SurfaceWrites.begin(), m_SurfaceWrites.begin() + 32768);
                m_OldestSlotSequence = std::max(m_OldestSlotSequence, m_SurfaceWrites.front().Sequence);
            }
        };
        if (count > range.Capacity || count == 0)
        {
            // Too small (or no longer needed): all holes, free for another slot.
            if (range.Capacity > 0)
            {
                std::fill_n(m_Packed.SurfaceList.begin() + range.Offset, range.Capacity, Gpu::SurfaceHole);
                record(range.Offset, range.Capacity);
                m_FreeSurface[range.Capacity].push_back(range.Offset);
            }
            range = {};
            if (count == 0)
                return true;
            // Room rounded up to 32 entries: the slot can grow a little in place, few holes for the culling pass to skip.
            const uint32_t capacity = (count + 31u) / 32u * 32u;
            uint32_t offset = 0;
            if (!AllocateWords(m_Packed.SurfaceList, m_Packed.ChunkCapacity * Gpu::BrickTableStride, m_FreeSurface, capacity, offset))
                return false;
            range = { offset, capacity };
        }
        for (uint32_t i = 0; i < range.Capacity; ++i)
            m_Packed.SurfaceList[range.Offset + i] = i < count ? Gpu::SurfaceEntry(slot, bricks[i]) : Gpu::SurfaceHole;
        record(range.Offset, range.Capacity);
        return true;
    }

    std::vector<VoxelSceneWorld::TableRange> VoxelSceneWorld::TableChangesSince(const TableCopy& copy) const
    {
        std::vector<TableRange> ranges;
        const uint64_t slots = m_Packed.Chunks.size();
        auto whole = [&](Table which, uint64_t count)
        {
            if (count > 0)
                ranges.push_back({ which, 0, count });
        };
        if (!copy.Valid || copy.SlotSequence < m_OldestSlotSequence)
        {
            whole(Table::Chunks, slots);
            whole(Table::BrickTable, m_Packed.BrickTable.size());
            whole(Table::SkyLight, m_Packed.SkyLight.size());
            whole(Table::Grid, m_Packed.Grid.size());
            whole(Table::SurfaceList, m_Packed.SurfaceList.size());
            return ranges;
        }
        // Slots: runs of neighbouring changed slots, each one range per table.
        auto changed = [&](const std::vector<SlotWrite>& writes)
        {
            std::vector<uint32_t> list;
            for (auto write = std::lower_bound(writes.begin(), writes.end(), copy.SlotSequence + 1,
                                               [](const SlotWrite& w, uint64_t sequence) { return w.Sequence < sequence; });
                 write != writes.end(); ++write)
                if (write->Slot < slots)
                    list.push_back(write->Slot);
            std::sort(list.begin(), list.end());
            list.erase(std::unique(list.begin(), list.end()), list.end());
            return list;
        };
        auto runs = [](const std::vector<uint32_t>& list, const auto& job)
        {
            for (size_t i = 0; i < list.size();)
            {
                size_t j = i + 1;
                while (j < list.size() && list[j] == list[j - 1] + 1)
                    ++j;
                job(uint64_t(list[i]), uint64_t(list[j - 1]) + 1 - list[i]);
                i = j;
            }
        };
        auto sky = [&](uint64_t first, uint64_t count)
        {
            const uint64_t end = std::min<uint64_t>((first + count) * Gpu::SkyLightWordsPerChunk, m_Packed.SkyLight.size());
            if (end > first * Gpu::SkyLightWordsPerChunk)
                ranges.push_back({ Table::SkyLight, first * Gpu::SkyLightWordsPerChunk, end - first * Gpu::SkyLightWordsPerChunk });
        };
        runs(changed(m_SlotWrites), [&](uint64_t first, uint64_t count)
        {
            ranges.push_back({ Table::Chunks, first, count });
            ranges.push_back({ Table::BrickTable, first * Gpu::BrickTableStride, count * Gpu::BrickTableStride });
            sky(first, count);
        });
        runs(changed(m_SkyWrites), sky);
        if (copy.GridSequence != m_GridSequence)
            whole(Table::Grid, m_Packed.Grid.size());
        if (copy.SurfaceSequence != m_SurfaceSequence)
            whole(Table::SurfaceList, m_Packed.SurfaceList.size());
        else
        {
            std::vector<std::pair<uint64_t, uint64_t>> written; // first, end
            for (auto write = std::lower_bound(m_SurfaceWrites.begin(), m_SurfaceWrites.end(), copy.SlotSequence + 1,
                                               [](const GpuWrite& w, uint64_t sequence) { return w.Sequence < sequence; });
                 write != m_SurfaceWrites.end(); ++write)
                if (write->Offset < m_Packed.SurfaceList.size())
                    written.emplace_back(write->Offset, std::min<uint64_t>(uint64_t(write->Offset) + write->Count, m_Packed.SurfaceList.size()));
            std::sort(written.begin(), written.end());
            for (size_t i = 0; i < written.size();)
            {
                uint64_t first = written[i].first, end = written[i].second;
                for (++i; i < written.size() && written[i].first <= end; ++i)
                    end = std::max(end, written[i].second);
                ranges.push_back({ Table::SurfaceList, first, end - first });
            }
        }
        return ranges;
    }

    bool VoxelSceneWorld::GpuWritesOfCopy(const VoxelSceneWorld& copy, std::vector<GpuWrite>& pool, std::vector<GpuWrite>& palettes) const
    {
        pool.clear();
        palettes.clear();
        if (copy.m_CopiedFrom != m_Id || copy.m_Generation != m_Generation || copy.m_BaseGeneration != m_Generation ||
            m_WriteSequence != copy.m_BaseWriteSequence || m_SlotSequence != copy.m_BaseSlotSequence)
            return false;
        // (The pages the copy wrote since it was made, runs of them merged; what it appended past this world's words is clipped away:
        // nothing of this world refers to it.)
        auto collect = [](const std::vector<uint64_t>& pages, size_t size, std::vector<GpuWrite>& out)
        {
            const size_t count = std::min(pages.size() * 64, (size + DirtyPageWords - 1) / DirtyPageWords);
            for (size_t page = 0; page < count;)
            {
                if ((pages[page / 64] >> (page % 64) & 1u) == 0)
                {
                    ++page;
                    continue;
                }
                size_t end = page + 1;
                while (end < count && (pages[end / 64] >> (end % 64) & 1u) != 0)
                    ++end;
                const size_t first = page * DirtyPageWords, last = std::min(end * DirtyPageWords, size);
                out.push_back({ static_cast<uint32_t>(first), static_cast<uint32_t>(last - first), 0 });
                page = end;
            }
        };
        collect(copy.m_PoolDirtyPages, m_Packed.Pool.size(), pool);
        collect(copy.m_PaletteDirtyPages, m_Packed.Palettes.size(), palettes);
        return true;
    }

    void VoxelSceneWorld::MarkDirty(std::vector<uint64_t>& pages, uint32_t offset, uint32_t count)
    {
        if (count == 0)
            return;
        const uint32_t first = offset / DirtyPageWords, last = (offset + count - 1) / DirtyPageWords;
        if (pages.size() * 64 <= last)
            pages.resize(last / 64 + 1, 0ull);
        for (uint32_t page = first; page <= last; ++page)
            pages[page / 64] |= 1ull << (page % 64);
    }

    void VoxelSceneWorld::ReserveStorage()
    {
        const size_t slots = std::max<size_t>(m_Packed.ChunkCapacity, m_Packed.Chunks.size());
        m_Packed.Chunks.reserve(slots);
        m_Packed.BrickTable.reserve(slots * Gpu::BrickTableStride);
        m_Packed.SurfaceList.reserve(slots * Gpu::BrickTableStride);
        m_Packed.SkyLight.reserve(slots * Gpu::SkyLightWordsPerChunk);
        m_Packed.PoolEnd.reserve(slots);
        m_Packed.PaletteEnd.reserve(slots);
        m_Packed.SurfaceEnd.reserve(slots);
        m_Packed.Pool.reserve(std::max<size_t>(m_Packed.PoolCapacity, m_Packed.Pool.size()));
        m_Packed.Palettes.reserve(std::max<size_t>(m_Packed.PaletteCapacity, m_Packed.Palettes.size()));
        m_Packed.Paths.reserve(slots);
    }

    void VoxelSceneWorld::NoteChanged(const glm::ivec3& min, const glm::ivec3& max)
    {
        m_ChangedBoxes.push_back({ min, max, m_EditRevision });
        if (m_ChangedBoxes.size() > 16384)
        {
            m_ChangedBoxes.erase(m_ChangedBoxes.begin(), m_ChangedBoxes.begin() + 8192);
            m_OldestChangedRevision = m_ChangedBoxes.front().Revision;
        }
    }

    void VoxelSceneWorld::NoteChangedChunks(const std::vector<glm::ivec3>& chunks)
    {
        ankerl::unordered_dense::map<uint64_t, glm::ivec2> columns; // column key -> lowest, highest chunk y
        for (const glm::ivec3& chunk : chunks)
        {
            auto [entry, added] = columns.try_emplace(ChunkKey(glm::ivec3(chunk.x, 0, chunk.z)), glm::ivec2(chunk.y));
            entry->second = glm::ivec2(std::min(entry->second.x, chunk.y), std::max(entry->second.y, chunk.y));
        }
        for (const auto& [key, ys] : columns)
        {
            const glm::ivec3 column = ChunkFromKey(key);
            NoteChanged(glm::ivec3(column.x, ys.x, column.z) * ChunkSize, glm::ivec3(column.x + 1, ys.y + 1, column.z + 1) * ChunkSize);
        }
    }

    void VoxelSceneWorld::SlotChanged(uint32_t slot)
    {
        RecordSlot(m_SlotWrites, slot);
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
        const uint32_t oldChunks = m_Packed.ChunkCapacity, oldPool = m_Packed.PoolCapacity, oldPalettes = m_Packed.PaletteCapacity;
        m_Packed = Gpu::AssembleWorld(chunks, GridMargin);
        if (m_Desc.Streaming)
        {
            // (An endless world ran out of room: half as much again, never less than it had -- streaming keeps filling it.)
            Gpu::ReserveCapacity(m_Packed, std::max<uint32_t>(oldChunks, static_cast<uint32_t>(m_Packed.Chunks.size() * 3 / 2)));
            m_Packed.PoolCapacity = std::max<uint32_t>(m_Packed.PoolCapacity, static_cast<uint32_t>(std::min<uint64_t>(uint64_t(oldPool) * 3 / 2, Gpu::EntryPayload)));
            m_Packed.PaletteCapacity = std::max<uint32_t>(m_Packed.PaletteCapacity, static_cast<uint32_t>(std::min<uint64_t>(uint64_t(oldPalettes) * 3 / 2, 0x7fffffffu)));
        }
        else
            Gpu::ReserveCapacity(m_Packed);
        IndexSlots();
        ReserveStorage();
        ++m_Generation;
        m_EditsSinceRepack = 0;
        // (new buffers: no free ranges, nothing quarantined -- the renderer uploads everything of a new generation)
        m_SlotWrites.clear();
        m_SkyWrites.clear();
        m_SurfaceWrites.clear();
        m_OldestSlotSequence = m_SlotSequence;
        ++m_GridSequence;
        m_FreePool.clear();
        m_FreePalettes.clear();
        m_FreeSlots.clear();
        m_RetiredPool.clear();
        m_RetiredPalettes.clear();
        m_RetiredSlots.clear();
    }

    bool VoxelSceneWorld::InRegion(const glm::ivec3& chunk) const
    {
        if (m_Desc.Streaming)
            return true; // (an endless world: edits go wherever the brush is)
        const int32_t radius = std::clamp(m_Desc.RegionRadius, 1, 32);
        return chunk.x >= -radius && chunk.x < radius && chunk.z >= -radius && chunk.z < radius;
    }

    VoxelSceneWorld::EditResult VoxelSceneWorld::Apply(const VoxelBrush& brush, const std::function<bool(const glm::ivec3& chunk)>& only,
                                                       const EditOptions& options)
    {
        const auto start = std::chrono::steady_clock::now();
        EditResult result;
        // (Streaming: chunks kept while streamed out come back first -- an edit changes them as they were left. They count as loaded by
        // the edit: the scene's collision and chunk meshes learn of them from the result -- before, they never did.)
        std::vector<glm::ivec3> restored;
        if (m_Desc.Streaming && !m_Retained.empty())
            restored = RestoreRetained(ChunkOf(brush.MinVoxel()), ChunkOf(brush.MaxVoxel()));
        // Inside the region's columns only (outside them nothing was generated: no half-chunks of terrain appear beyond its edge).
        result.Brush = ApplyBrush(*m_World, brush, [this](const glm::ivec3& chunk) { return InRegion(chunk); }, only);
        NoteChunks(result.Brush.LoadedChunks);
        result.Brush.LoadedChunks.insert(result.Brush.LoadedChunks.end(), restored.begin(), restored.end());
        if (result.Brush.ChangedVoxels == 0 && result.Brush.LoadedChunks.empty())
            return result;
        result.ChangedMin = brush.MinVoxel();
        result.ChangedMax = brush.MaxVoxel();
        // Falling pieces (VX8): what the dig left hanging, out of the world -- the same on every machine (the voxels alone decide).
        if (options.LoosePieces && !only && brush.Operation == BrushOperation::Subtract && result.Brush.ChangedVoxels > 0)
        {
            NOX_PROFILE_SCOPE("Voxel Loose Pieces");
            result.Pieces = FindLoosePieces(*m_World, brush.MinVoxel(), brush.MaxVoxel(), options.PieceLimits);
            ankerl::unordered_dense::set<uint64_t> listed;
            for (const std::vector<glm::ivec3>* list : { &result.Brush.ChangedChunks, &result.Brush.LoadedChunks })
                for (const glm::ivec3& chunk : *list)
                    listed.insert(ChunkKey(chunk));
            for (const LoosePiece& piece : result.Pieces)
            {
                TakeOut(piece, [&](const glm::ivec3& voxel, MaterialId material)
                {
                    VoxelChunk* chunk = m_World->Find(ChunkOf(voxel));
                    if (!chunk)
                        return;
                    const glm::ivec3 local = LocalOf(voxel);
                    chunk->Set(local.x, local.y, local.z, material);
                    if (material == Air)
                        ++result.Brush.ChangedVoxels;
                    if (listed.insert(ChunkKey(ChunkOf(voxel))).second)
                        result.Brush.ChangedChunks.push_back(ChunkOf(voxel));
                });
                result.ChangedMin = glm::min(result.ChangedMin, piece.Min);
                result.ChangedMax = glm::max(result.ChangedMax, piece.Max);
            }
            std::sort(result.Brush.ChangedChunks.begin(), result.Brush.ChangedChunks.end(),
                      [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x); });
        }
        CommitEdit(result, result.ChangedMin, result.ChangedMax);
        result.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return result;
    }

    VoxelSceneWorld::EditResult VoxelSceneWorld::ReplaceChunks(std::vector<std::pair<glm::ivec3, std::unique_ptr<VoxelChunk>>> chunks, glm::ivec3& lo,
                                                               glm::ivec3& hi, bool edited)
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
        CommitEdit(result, lo, hi, edited);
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

    // ---- GPU space (VX6): free slots and ranges, quarantined until no frame can still read them ------------------------------------

    namespace
    {
        constexpr uint64_t QuarantineFrames = 8; // (frames in flight and a table switch that waited, with margin)

        uint32_t PaletteClass(uint32_t size)
        {
            uint32_t words = 4;
            while (words < size)
                words <<= 1;
            return words;
        }
    }

    void VoxelSceneWorld::BeginFrame()
    {
        ++m_Frame;
        auto release = [this](std::vector<RetiredRange>& retired, ankerl::unordered_dense::map<uint32_t, std::vector<uint32_t>>& free)
        {
            std::erase_if(retired, [&](const RetiredRange& range)
            {
                if (m_Frame < range.Frame + QuarantineFrames)
                    return false;
                free[range.Size].push_back(range.Offset);
                return true;
            });
        };
        release(m_RetiredPool, m_FreePool);
        release(m_RetiredPalettes, m_FreePalettes);
        std::erase_if(m_RetiredSlots, [this](const std::pair<uint32_t, uint64_t>& slot)
        {
            if (m_Frame < slot.second + QuarantineFrames)
                return false;
            m_FreeSlots.push_back(slot.first);
            return true;
        });
    }

    bool VoxelSceneWorld::AllocateWords(std::vector<uint32_t>& buffer, uint32_t capacity, ankerl::unordered_dense::map<uint32_t, std::vector<uint32_t>>& free,
                                        uint32_t size, uint32_t& offset)
    {
        if (auto found = free.find(size); found != free.end() && !found->second.empty())
        {
            offset = found->second.back();
            found->second.pop_back();
            return true;
        }
        if (buffer.size() + size <= capacity)
        {
            offset = static_cast<uint32_t>(buffer.size());
            buffer.resize(buffer.size() + size, 0u);
            return true;
        }
        // The buffer is handed out to its end: the front of the smallest larger free range, the rest stays free.
        auto larger = free.end();
        for (auto it = free.begin(); it != free.end(); ++it)
            if (it->first > size && !it->second.empty() && (larger == free.end() || it->first < larger->first))
                larger = it;
        if (larger == free.end())
            return false;
        const uint32_t rest = larger->first - size;
        offset = larger->second.back();
        larger->second.pop_back();
        free[rest].push_back(offset + size);
        return true;
    }

    void VoxelSceneWorld::RecordWrite(std::vector<GpuWrite>& writes, uint32_t offset, uint32_t count)
    {
        writes.push_back({ offset, count, ++m_WriteSequence });
        // Bounded: a renderer further behind than this uploads the buffers whole (OldestWriteSequence).
        if (writes.size() > 65536)
        {
            writes.erase(writes.begin(), writes.begin() + 32768);
            m_OldestWriteSequence = writes.front().Sequence;
        }
    }

    void VoxelSceneWorld::RecordSlot(std::vector<SlotWrite>& writes, uint32_t slot)
    {
        writes.push_back({ slot, ++m_SlotSequence });
        if (writes.size() > 65536)
        {
            writes.erase(writes.begin(), writes.begin() + 32768);
            m_OldestSlotSequence = std::max(m_OldestSlotSequence, writes.front().Sequence);
        }
    }

    void VoxelSceneWorld::RetireChunkData(uint32_t slot)
    {
        Gpu::ChunkRecord& record = m_Packed.Chunks[slot];
        for (uint32_t brick = 0; brick < Gpu::BrickTableStride; ++brick)
        {
            uint32_t& entry = m_Packed.BrickTable[slot * Gpu::BrickTableStride + brick];
            if ((entry & Gpu::EntryFull) != 0u)
                m_RetiredPool.push_back({ entry & Gpu::EntryPayload, Gpu::BrickWords(m_Packed.Pool.data() + (entry & Gpu::EntryPayload)), m_Frame });
            entry = Gpu::EntryEmpty;
        }
        if (m_PaletteWords[slot] > 0)
            m_RetiredPalettes.push_back({ record.PaletteOffset, m_PaletteWords[slot], m_Frame });
        m_PaletteWords[slot] = 0;
        record.PaletteSize = 0;
    }

    bool VoxelSceneWorld::PackIntoSlot(const glm::ivec3& position, bool& regrid, std::optional<Gpu::PackedChunk> prepacked)
    {
        std::optional<Gpu::PackedChunk> packed = prepacked ? std::move(prepacked) : Gpu::PackChunk(*m_World, position);
        if (!packed)
            return true;
        auto found = m_SlotOf.find(ChunkKey(position));
        uint32_t slot = 0;
        if (found == m_SlotOf.end())
        {
            if (packed->Bricks.empty() && packed->SurfaceBricks.empty() &&
                std::all_of(packed->Entries.begin(), packed->Entries.end(), [](uint32_t e) { return e == Gpu::EntryEmpty; }))
                return true; // (all air: nothing to draw, no slot)
            if (!m_FreeSlots.empty())
            {
                slot = m_FreeSlots.back();
                m_FreeSlots.pop_back();
                m_Packed.Chunks[slot] = Gpu::ChunkRecord{};
                std::fill_n(m_Packed.BrickTable.begin() + static_cast<std::ptrdiff_t>(slot) * Gpu::BrickTableStride, Gpu::BrickTableStride, Gpu::EntryEmpty);
                m_SurfaceOf[slot].clear();
                m_PaletteWords[slot] = 0;
                // (open sky until the worker's sky light arrives, as a new slot -- not the chunk that was here before)
                if ((size_t(slot) + 1) * Gpu::SkyLightWordsPerChunk <= m_Packed.SkyLight.size())
                    std::fill_n(m_Packed.SkyLight.begin() + static_cast<std::ptrdiff_t>(slot) * Gpu::SkyLightWordsPerChunk, Gpu::SkyLightWordsPerChunk, 0x0f0f0f0fu);
            }
            else
            {
                if (m_Packed.Chunks.size() >= m_Packed.ChunkCapacity)
                    return false;
                slot = static_cast<uint32_t>(m_Packed.Chunks.size());
                m_Packed.Chunks.emplace_back();
                m_Packed.BrickTable.resize(m_Packed.BrickTable.size() + Gpu::BrickTableStride, Gpu::EntryEmpty);
                m_Packed.PoolEnd.push_back(0);
                m_Packed.PaletteEnd.push_back(0);
                m_Packed.SurfaceEnd.push_back(0);
                m_SurfaceOf.emplace_back();
                m_SurfaceRanges.emplace_back();
                m_PaletteWords.push_back(0);
            }
            m_Packed.Chunks[slot].Chunk = position;
            m_SlotOf[ChunkKey(position)] = slot;
            const glm::ivec3 g = position - m_Packed.GridMin;
            if (glm::any(glm::lessThan(g, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(g, m_Packed.GridSize)))
                regrid = true; // (the grid is built again around every slot once all are packed)
            else
            {
                m_Packed.Grid[g.x + m_Packed.GridSize.x * (g.y + m_Packed.GridSize.y * static_cast<size_t>(g.z))] = slot;
                ++m_GridSequence;
            }
        }
        else
            slot = found->second;

        // Only what changed is written: a full brick whose words are already in the pool keeps its place (the chunk's palette indices
        // stay put as it grows), the palette too when it is the same; replaced words are retired.
        Gpu::ChunkRecord& record = m_Packed.Chunks[slot];
        const bool samePalette = record.PaletteSize == packed->Palette.size() &&
                                 record.PaletteOffset + record.PaletteSize <= m_Packed.Palettes.size() &&
                                 std::equal(packed->Palette.begin(), packed->Palette.end(), m_Packed.Palettes.begin() + record.PaletteOffset);
        std::array<uint32_t, Gpu::BrickTableStride> entries{};
        std::vector<RetiredRange> retire;
        for (uint32_t brick = 0; brick < Gpu::BrickTableStride; ++brick)
        {
            const uint32_t entry = packed->Entries[brick];
            const uint32_t old = m_Packed.BrickTable[slot * Gpu::BrickTableStride + brick];
            const bool oldFull = (old & Gpu::EntryFull) != 0u;
            const uint32_t oldBrickWords = oldFull ? Gpu::BrickWords(m_Packed.Pool.data() + (old & Gpu::EntryPayload)) : 0u;
            if ((entry & Gpu::EntryFull) == 0u)
            {
                entries[brick] = entry;
                if (oldFull)
                    retire.push_back({ old & Gpu::EntryPayload, oldBrickWords, m_Frame });
                continue;
            }
            const uint32_t* fresh = packed->Bricks.data() + (entry & Gpu::EntryPayload);
            const uint32_t brickWords = Gpu::BrickWords(fresh);
            if (samePalette && oldBrickWords == brickWords &&
                std::equal(fresh, fresh + brickWords, m_Packed.Pool.begin() + (old & Gpu::EntryPayload)))
            {
                entries[brick] = old;
                continue;
            }
            uint32_t offset = 0;
            if (!AllocateWords(m_Packed.Pool, m_Packed.PoolCapacity, m_FreePool, brickWords, offset))
                return false;
            std::copy(fresh, fresh + brickWords, m_Packed.Pool.begin() + offset);
            RecordWrite(m_PoolWrites, offset, brickWords);
            if (m_CopiedFrom != 0)
                MarkDirty(m_PoolDirtyPages, offset, brickWords);
            entries[brick] = Gpu::EntryFull | offset;
            if (oldFull)
                retire.push_back({ old & Gpu::EntryPayload, oldBrickWords, m_Frame });
        }
        if (!samePalette)
        {
            uint32_t offset = 0;
            const uint32_t words = PaletteClass(static_cast<uint32_t>(packed->Palette.size()));
            if (!AllocateWords(m_Packed.Palettes, m_Packed.PaletteCapacity, m_FreePalettes, words, offset))
                return false;
            std::copy(packed->Palette.begin(), packed->Palette.end(), m_Packed.Palettes.begin() + offset);
            RecordWrite(m_PaletteWrites, offset, static_cast<uint32_t>(packed->Palette.size()));
            if (m_CopiedFrom != 0)
                MarkDirty(m_PaletteDirtyPages, offset, static_cast<uint32_t>(packed->Palette.size()));
            if (m_PaletteWords[slot] > 0)
                retire.push_back({ record.PaletteOffset | 0x80000000u, m_PaletteWords[slot], m_Frame });
            m_PaletteWords[slot] = words;
            record.PaletteOffset = offset;
            record.PaletteSize = static_cast<uint32_t>(packed->Palette.size());
        }
        for (const RetiredRange& range : retire)
        {
            if ((range.Offset & 0x80000000u) != 0u)
                m_RetiredPalettes.push_back({ range.Offset & 0x7fffffffu, range.Size, range.Frame });
            else
                m_RetiredPool.push_back(range);
        }
        std::copy(entries.begin(), entries.end(), m_Packed.BrickTable.begin() + static_cast<std::ptrdiff_t>(slot) * Gpu::BrickTableStride);
        record.Chunk = position;
        record.Flags = 0u;
        m_SurfaceOf[slot] = std::move(packed->SurfaceBricks);
        m_Packed.Paths.resize(m_Packed.Chunks.size());
        m_Packed.Paths[slot] = std::move(packed->Paths);
        SlotChanged(slot);
        return WriteSurface(slot);
    }

    VoxelSceneWorld::EditResult VoxelSceneWorld::UnloadChunks(const std::vector<glm::ivec3>& chunks)
    {
        const auto start = std::chrono::steady_clock::now();
        EditResult result;
        // Each slot's words retired, the slot freed (out of the grid, its record marked free), the chunk out of the world; then the face
        // neighbours repacked (their bricks on the shared face may be exposed now: a missing chunk is air to the surface test).
        ankerl::unordered_dense::set<uint64_t> removed;
        // The chunks are freed on a worker (each frees its bricks' storage: on the scene's thread that was part of a 5-18 ms streaming step
        // while the meshing threads allocated alongside).
        auto trash = std::make_shared<std::vector<std::unique_ptr<VoxelChunk>>>();
        struct Disposal
        {
            std::shared_ptr<std::vector<std::unique_ptr<VoxelChunk>>>& Trash;
            VoxelWorkers* Workers;
            ~Disposal()
            {
                if (Trash->empty())
                    return;
                if (Workers)
                    Workers->Run([chunks = std::move(Trash)]() mutable { chunks->clear(); });
                else
                    Trash->clear();
            }
        } disposal{ trash, m_Workers.get() };
        for (const glm::ivec3& position : chunks)
        {
            if (!m_World->Find(position))
                continue;
            if (auto found = m_SlotOf.find(ChunkKey(position)); found != m_SlotOf.end())
            {
                const uint32_t slot = found->second;
                RetireChunkData(slot);
                m_Packed.Chunks[slot].Flags = Gpu::ChunkFree;
                if (slot < m_Packed.Paths.size())
                    m_Packed.Paths[slot].reset();
                m_SurfaceOf[slot].clear();
                WriteSurface(slot); // (frees its range: cannot fail)
                const glm::ivec3 g = position - m_Packed.GridMin;
                if (!glm::any(glm::lessThan(g, glm::ivec3(0))) && !glm::any(glm::greaterThanEqual(g, m_Packed.GridSize)))
                    m_Packed.Grid[g.x + m_Packed.GridSize.x * (g.y + m_Packed.GridSize.y * static_cast<size_t>(g.z))] = Gpu::NoChunk;
                ++m_GridSequence;
                SlotChanged(slot);
                m_RetiredSlots.emplace_back(slot, m_Frame);
                m_SlotOf.erase(found);
            }
            trash->push_back(m_World->Take(position));
            m_EditedChunks.erase(ChunkKey(position));
            removed.insert(ChunkKey(position));
            result.Brush.ChangedChunks.push_back(position);
        }
        if (removed.empty())
            return result;
        // A face neighbour's bricks on the shared face may be exposed now (a missing chunk is air): its non-empty bricks there join its
        // surface list -- a superset of the exposed ones (the culling pass rejects the hidden), no voxels scanned.
        static constexpr glm::ivec3 faces[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        std::vector<uint32_t> grown;
        for (uint64_t key : removed)
            for (const glm::ivec3& face : faces)
            {
                const glm::ivec3 next = ChunkFromKey(key) + face;
                const auto slot = m_SlotOf.find(ChunkKey(next));
                if (removed.contains(ChunkKey(next)) || slot == m_SlotOf.end())
                    continue;
                // The neighbour's layer of bricks against the removed chunk, at every level (VX6 brick mips): the axis of `face`, at
                // its low end (the removed chunk lies below it on that axis) or its high end.
                const int axis = face.x != 0 ? 0 : (face.y != 0 ? 1 : 2);
                std::vector<uint16_t>& surface = m_SurfaceOf[slot->second];
                const size_t before = surface.size();
                for (uint32_t lod = 0; lod < Gpu::LodLevels; ++lod)
                {
                    const int n = static_cast<int>(Gpu::LodBricksPerAxis[lod]);
                    const int layer = face[axis] > 0 ? 0 : n - 1;
                    for (int a = 0; a < n; ++a)
                        for (int b = 0; b < n; ++b)
                        {
                            glm::ivec3 brick(0);
                            brick[axis] = layer;
                            brick[(axis + 1) % 3] = a;
                            brick[(axis + 2) % 3] = b;
                            const uint16_t index = static_cast<uint16_t>(Gpu::LodBrickIndex(lod, brick));
                            if (m_Packed.BrickTable[slot->second * Gpu::BrickTableStride + index] != Gpu::EntryEmpty &&
                                std::find(surface.begin(), surface.end(), index) == surface.end())
                                surface.push_back(index);
                        }
                }
                std::sort(surface.begin(), surface.end());
                if (surface.size() != before)
                    grown.push_back(slot->second);
            }
        std::sort(grown.begin(), grown.end());
        grown.erase(std::unique(grown.begin(), grown.end()), grown.end());
        for (uint32_t slot : grown)
            if (!WriteSurface(slot))
            {
                Repack(); // (out of room in the surface list: rare -- it holds a whole chunk's bricks per slot)
                result.Repacked = true;
                break;
            }
        m_SkyLightStale = true;
        ++m_EditsSinceRepack;
        ++m_EditRevision;
        {
            std::vector<glm::ivec3> gone;
            gone.reserve(removed.size());
            for (uint64_t key : removed)
                gone.push_back(ChunkFromKey(key));
            NoteChangedChunks(gone);
        }
        UpdateSkyLight();
        result.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return result;
    }

    void VoxelSceneWorld::CommitEdit(EditResult& result, const glm::ivec3& lo, const glm::ivec3& hi, bool edited)
    {
        NOX_PROFILE_SCOPE("Voxel Edit Commit");
        if (edited)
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

        // Each into its slot (a new chunk: a free slot, else a new one), its changed bricks and palette written into free ranges or the
        // spare room (VX6: freed ranges come back after a quarantine). Out of room: everything repacked; a chunk outside the grid: only
        // the grid built again around the slots.
        bool repack = false, regrid = false;
        std::vector<std::optional<Gpu::PackedChunk>> packed(result.RepackedChunks.size()); // (packed on worker threads, put in here)
        VoxelParallelFor(packed.size(), VoxelBuildThreads(), [&](size_t i) { packed[i] = Gpu::PackChunk(*m_World, result.RepackedChunks[i]); });
        for (size_t i = 0; i < packed.size(); ++i)
            if (packed[i] && !PackIntoSlot(result.RepackedChunks[i], regrid, std::move(packed[i])))
            {
                repack = true;
                break;
            }
        if (!repack && regrid)
        {
            Gpu::BuildChunkGrid(m_Packed, GridMargin);
            ++m_GridRevision;
            ++m_GridSequence;
        }

        if (repack)
        {
            Repack();
            result.Repacked = true;
        }
        else
        {
            // New slots get open sky until the worker's sky light arrives (a frame or two).
            m_Packed.SkyLight.resize(m_Packed.Chunks.size() * Gpu::SkyLightWordsPerChunk, 0x0f0f0f0fu);
            m_SkyLightStale = true;
            ++m_EditsSinceRepack;
        }
        ++m_EditRevision;
        NoteChanged(lo, hi + glm::ivec3(1));
        NoteChangedChunks(result.Brush.LoadedChunks);
        UpdateSkyLight();
    }

    // ---- Streaming (VX6) ----------------------------------------------------------------------------------------------------------

    void VoxelSceneWorld::NoteChunks(const std::vector<glm::ivec3>& chunks)
    {
        // Chunks an edit loaded below a loaded column belong to it (they go when it goes).
        for (const glm::ivec3& chunk : chunks)
            if (auto column = m_Columns.find(ChunkKey(glm::ivec3(chunk.x, 0, chunk.z))); column != m_Columns.end() &&
                std::find(column->second.begin(), column->second.end(), chunk.y) == column->second.end())
                column->second.push_back(chunk.y);
    }

    std::vector<glm::ivec3> VoxelSceneWorld::RestoreRetained(const glm::ivec3& chunkMin, const glm::ivec3& chunkMax)
    {
        std::vector<std::pair<glm::ivec3, std::unique_ptr<VoxelChunk>>> back;
        for (int32_t z = chunkMin.z; z <= chunkMax.z; ++z)
            for (int32_t y = chunkMin.y; y <= chunkMax.y; ++y)
                for (int32_t x = chunkMin.x; x <= chunkMax.x; ++x)
                {
                    const glm::ivec3 position(x, y, z);
                    auto found = m_Retained.find(ChunkKey(position));
                    if (found == m_Retained.end() || m_World->Find(position))
                        continue;
                    auto chunk = std::make_unique<VoxelChunk>();
                    std::string error;
                    if (VoxelChunk::Decode(found->second, *chunk, error))
                        back.emplace_back(position, std::move(chunk));
                    m_Retained.erase(found);
                }
        if (back.empty())
            return {};
        std::vector<glm::ivec3> positions;
        for (const auto& [position, chunk] : back)
            positions.push_back(position);
        glm::ivec3 lo, hi;
        ReplaceChunks(std::move(back), lo, hi, true);
        NoteChunks(positions);
        return positions;
    }

    VoxelSceneWorld::StreamResult VoxelSceneWorld::Stream(const std::vector<glm::dvec3>& sources, uint32_t maxColumns, uint32_t maxJobs)
    {
        StreamResult result;
        const VoxelGenerator* generator = m_World->Generator();
        if (!m_Desc.Streaming || !generator || sources.empty())
            return result;
        const int32_t radius = std::clamp(m_Desc.ViewDistance, 1, 64);
        const int64_t keep2 = int64_t(radius + 2) * (radius + 2), want2 = int64_t(radius) * radius;
        std::vector<glm::ivec2> centers;
        for (const glm::dvec3& source : sources)
            centers.emplace_back(FloorDiv(static_cast<int32_t>(std::floor(source.x)), ChunkSize), FloorDiv(static_cast<int32_t>(std::floor(source.z)), ChunkSize));
        if (centers != m_StreamCenters)
        {
            m_StreamCenters = centers;
            ++m_ColumnsRevision;
        }
        auto distance2 = [&centers](const glm::ivec2& column)
        {
            int64_t best = std::numeric_limits<int64_t>::max();
            for (const glm::ivec2& center : centers)
                best = std::min(best, int64_t(column.x - center.x) * (column.x - center.x) + int64_t(column.y - center.y) * (column.y - center.y));
            return best;
        };
        auto columnKey = [](const glm::ivec2& column) { return ChunkKey(glm::ivec3(column.x, 0, column.y)); };
        auto since = [](std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
        const auto inStart = std::chrono::steady_clock::now();
        const double skyBefore = m_SkyMs;

        // 1. Finished columns in (still wanted, not loaded meanwhile; a kept chunk instead of the generated one). Packed on the worker,
        //    with neighbours outside the column taken for air: their surface lists are supersets, so no neighbour is repacked (a chunk
        //    coming in only hides bricks; the culling pass rejects the hidden ones).
        std::vector<StreamedChunk> batch;
        uint32_t taken = 0;
        for (auto job = m_ColumnJobs.begin(); job != m_ColumnJobs.end() && taken < maxColumns;)
        {
            if (job->Chunks.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            {
                ++job;
                continue;
            }
            std::vector<StreamedChunk> chunks = job->Chunks.get();
            const uint64_t key = columnKey(job->Column);
            if (distance2(job->Column) <= keep2 && !m_Columns.contains(key))
            {
                std::vector<int32_t>& ys = m_Columns[key];
                // Kept chunks of this column outside the heights it was generated at (an edit loaded them below it, or built above
                // it): back too -- before, a dig's bottom chunk stayed away until the next edit there (the hole opened to nothing).
                if (!m_Retained.empty())
                    for (int32_t y = m_World->MinChunkY(); y <= m_World->MaxChunkY(); ++y)
                    {
                        const glm::ivec3 position(job->Column.x, y, job->Column.y);
                        if (std::any_of(chunks.begin(), chunks.end(), [&](const StreamedChunk& c) { return c.Position.y == y; }) ||
                            !m_Retained.contains(ChunkKey(position)))
                            continue;
                        StreamedChunk extra;
                        extra.Position = position;
                        extra.Data = std::make_unique<VoxelChunk>(); // (decoded below with the others: Retained)
                        chunks.push_back(std::move(extra));
                    }
                for (StreamedChunk& chunk : chunks)
                {
                    ys.push_back(chunk.Position.y);
                    if (m_World->Find(chunk.Position))
                        continue; // (an edit loaded it meanwhile)
                    if (auto kept = m_Retained.find(ChunkKey(chunk.Position)); kept != m_Retained.end())
                    {
                        std::string error;
                        auto restored = std::make_unique<VoxelChunk>();
                        if (VoxelChunk::Decode(kept->second, *restored, error))
                        {
                            chunk.Data = std::move(restored);
                            chunk.Packed.reset(); // (packed here, from the world)
                            if (!m_KeepChunks.contains(kept->first))
                                m_EditedChunks.insert(kept->first);
                        }
                        m_Retained.erase(kept);
                    }
                    batch.push_back(std::move(chunk));
                }
                ++m_ColumnsLoaded;
                ++m_ColumnsRevision;
                ++taken;
            }
            job = m_ColumnJobs.erase(job);
        }
        if (!batch.empty())
        {
            const auto t = std::chrono::steady_clock::now();
            result.LoadedMin = glm::ivec3(std::numeric_limits<int32_t>::max());
            result.LoadedMax = glm::ivec3(std::numeric_limits<int32_t>::min());
            for (StreamedChunk& chunk : batch)
                if (m_World->Insert(chunk.Position, std::move(chunk.Data)))
                {
                    result.Loaded.Brush.LoadedChunks.push_back(chunk.Position);
                    result.LoadedMin = glm::min(result.LoadedMin, chunk.Position * ChunkSize);
                    result.LoadedMax = glm::max(result.LoadedMax, chunk.Position * ChunkSize + glm::ivec3(ChunkSize - 1));
                }
                else
                    chunk.Packed.reset();
            bool repack = false, regrid = false;
            for (StreamedChunk& chunk : batch)
                if (m_World->Find(chunk.Position) && !PackIntoSlot(chunk.Position, regrid, std::move(chunk.Packed)))
                {
                    repack = true;
                    break;
                }
            if (repack)
            {
                Repack();
                result.Loaded.Repacked = true;
            }
            else if (!result.Loaded.Brush.LoadedChunks.empty())
            {
                if (regrid)
                {
                    Gpu::BuildChunkGrid(m_Packed, GridMargin);
                    ++m_GridRevision;
                    ++m_GridSequence;
                }
                m_Packed.SkyLight.resize(m_Packed.Chunks.size() * Gpu::SkyLightWordsPerChunk, 0x0f0f0f0fu);
                m_SkyLightStale = true;
                ++m_EditsSinceRepack;
            }
            if (!result.Loaded.Brush.LoadedChunks.empty())
            {
                ++m_EditRevision;
                NoteChangedChunks(result.Loaded.Brush.LoadedChunks);
                UpdateSkyLight();
            }
            m_LoadMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        }

        result.SkyMs = m_SkyMs - skyBefore;
        result.InMs = since(inStart) - result.SkyMs;
        result.ColumnsIn = taken;
        result.ChunksIn = static_cast<uint32_t>(result.Loaded.Brush.LoadedChunks.size());
        const auto outStart = std::chrono::steady_clock::now();

        // 2. Columns beyond the view distance (and two chunks of slack) out -- a few a call; edited and stamped chunks kept encoded.
        std::vector<glm::ivec3> out;
        uint32_t dropped = 0;
        for (auto column = m_Columns.begin(); column != m_Columns.end() && dropped < maxColumns;)
        {
            const glm::ivec3 c = ChunkFromKey(column->first);
            if (distance2(glm::ivec2(c.x, c.z)) <= keep2)
            {
                ++column;
                continue;
            }
            if (std::ranges::any_of(column->second, [&](int32_t y) { return m_EditedChunks.contains(ChunkKey(glm::ivec3(c.x, y, c.z))); }))
                KeepFarLook({ c.x, c.z });
            for (int32_t y : column->second)
            {
                const glm::ivec3 position(c.x, y, c.z);
                const uint64_t key = ChunkKey(position);
                if (const VoxelChunk* chunk = m_World->Find(position))
                {
                    if (m_EditedChunks.contains(key) || m_KeepChunks.contains(key))
                        m_Retained[key] = chunk->Encode(1); // (zstd's fastest level: kept in memory only)
                    out.push_back(position);
                }
            }
            column = m_Columns.erase(column);
            ++m_ColumnsUnloaded;
            ++m_ColumnsRevision;
            ++dropped;
        }
        if (!out.empty())
        {
            const auto t = std::chrono::steady_clock::now();
            result.Unloaded = UnloadChunks(out);
            m_UnloadMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        }
        result.OutMs = since(outStart);
        result.ColumnsOut = dropped;
        result.ChunksOut = static_cast<uint32_t>(out.size());
        const auto queueStart = std::chrono::steady_clock::now();
        struct QueueTimer
        {
            double& Ms;
            std::chrono::steady_clock::time_point Start;
            ~QueueTimer() { Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count(); }
        } queueTimer{ result.QueueMs, queueStart };

        // 3. Missing columns within the view distance, nearest first, onto worker threads.
        if (m_ColumnJobs.size() < maxJobs)
        {
            ankerl::unordered_dense::set<uint64_t> running;
            for (const ColumnJob& job : m_ColumnJobs)
                running.insert(columnKey(job.Column));
            std::vector<std::pair<int64_t, glm::ivec2>> missing;
            ankerl::unordered_dense::set<uint64_t> seen;
            for (const glm::ivec2& center : centers)
                for (int32_t dz = -radius; dz <= radius; ++dz)
                    for (int32_t dx = -radius; dx <= radius; ++dx)
                    {
                        const glm::ivec2 column = center + glm::ivec2(dx, dz);
                        const uint64_t key = columnKey(column);
                        if (int64_t(dx) * dx + int64_t(dz) * dz > want2 || m_Columns.contains(key) || running.contains(key) || !seen.insert(key).second)
                            continue;
                        missing.emplace_back(distance2(column), column);
                    }
            std::sort(missing.begin(), missing.end(), [](const auto& a, const auto& b)
            {
                return a.first != b.first ? a.first < b.first : std::tie(a.second.x, a.second.y) < std::tie(b.second.x, b.second.y);
            });
            const bool secret = m_World->SecretLayer();
            const int32_t minY = m_World->MinChunkY(), maxY = m_World->MaxChunkY();
            for (size_t i = 0; i < missing.size() && m_ColumnJobs.size() < maxJobs; ++i)
            {
                const glm::ivec2 column = missing[i].second;
                ColumnJob job;
                job.Column = column;
                // Its surface heights, then every chunk from one below its lowest surface to its highest (as the first build's region).
                const VoxelWorldSettings settings = m_World->Settings();
                if (!m_Workers)
                    m_Workers = std::make_unique<VoxelWorkers>(std::max(1u, std::min(VoxelBuildThreads() - 1u, 8u)));
                auto task = std::make_shared<std::packaged_task<std::vector<StreamedChunk>()>>([generator, column, secret, minY, maxY, settings, clear = m_World->ClearShared(),
                                                                                               cancel = m_Cancel]()
                {
                    std::vector<StreamedChunk> chunks;
                    if (cancel->load(std::memory_order_relaxed))
                        return chunks; // (the world is going away)
                    const ColumnHeights heights = generator->Column(column.x, column.y);
                    const int32_t low = std::max(FloorDiv(heights.MinSurface, ChunkSize) - 1, minY);
                    const int32_t high = std::min(FloorDiv(heights.MaxContent, ChunkSize), maxY);
                    VoxelWorld local(settings); // (the column alone: its chunks see each other, the rest is air to the surface test)
                    local.SetClear(clear);
                    for (int32_t y = low; y <= high; ++y)
                    {
                        StreamedChunk chunk;
                        chunk.Position = glm::ivec3(column.x, y, column.y);
                        chunk.Data = std::make_unique<VoxelChunk>();
                        generator->Generate(chunk.Position, heights, secret, *chunk.Data);
                        local.Insert(chunk.Position, std::make_unique<VoxelChunk>(*chunk.Data));
                        chunks.push_back(std::move(chunk));
                    }
                    for (StreamedChunk& chunk : chunks)
                        chunk.Packed = Gpu::PackChunk(local, chunk.Position);
                    return chunks;
                });
                job.Chunks = task->get_future();
                m_Workers->Run([task]() { (*task)(); });
                m_ColumnJobs.push_back(std::move(job));
            }
        }
        return result;
    }

    bool VoxelSceneWorld::DrawsColumn(const glm::ivec2& column) const
    {
        if (!m_Columns.contains(ChunkKey(glm::ivec3(column.x, 0, column.y))))
            return false;
        const int64_t reach = std::clamp(m_Desc.ViewDistance, 1, 64) + 1;
        return std::ranges::any_of(m_StreamCenters, [&](const glm::ivec2& center)
        {
            const int64_t dx = column.x - center.x, dz = column.y - center.y;
            return dx * dx + dz * dz <= reach * reach;
        });
    }

    bool VoxelSceneWorld::AnyColumnDrawnWithin(const glm::dvec2& low, const glm::dvec2& high) const
    {
        const double reach = (std::clamp(m_Desc.ViewDistance, 1, 64) + 3.0) * ChunkSize;
        return std::ranges::any_of(m_StreamCenters, [&](const glm::ivec2& center)
        {
            const glm::dvec2 at = (glm::dvec2(center) + 0.5) * static_cast<double>(ChunkSize);
            return glm::length(glm::max(glm::max(low - at, at - high), glm::dvec2(0.0))) <= reach;
        });
    }

    void VoxelSceneWorld::KeepFarLook(const glm::ivec2& column)
    {
        const auto found = m_Columns.find(ChunkKey(glm::ivec3(column.x, 0, column.y)));
        if (found == m_Columns.end() || found->second.empty())
            return;
        const auto [lowest, highest] = std::minmax_element(found->second.begin(), found->second.end());
        const int32_t bottom = *lowest * ChunkSize, top = (*highest + 1) * ChunkSize - 1;
        std::vector<const VoxelChunk*> chunks;
        for (int32_t y = *lowest; y <= *highest; ++y)
            chunks.push_back(m_World->Find({ column.x, y, column.y }));
        FarColumn look{};
        constexpr int32_t Side = ChunkSize / FarEditCell;
        for (int32_t i = 0; i < Side * Side; ++i)
        {
            // Four voxel columns of each square, from the top down: the first voxels, the air below them (a crown, a roof), the ground.
            int32_t ground = 0, low = 0, high = 0, crowns = 0;
            VoxelFarCell& cell = look[i];
            for (int32_t s = 0; s < 4; ++s)
            {
                const int32_t x = i % Side * FarEditCell + (s & 1 ? 6 : 2), z = i / Side * FarEditCell + (s & 2 ? 6 : 2);
                auto at = [&](int32_t y) -> MaterialId
                {
                    const VoxelChunk* chunk = chunks[static_cast<size_t>((y - bottom) / ChunkSize)];
                    return chunk ? chunk->Get(x, (y - bottom) % ChunkSize, z) : Air;
                };
                int32_t y = top;
                while (y > bottom && at(y) == Air)
                    --y;
                const int32_t first = y;
                while (y > bottom && at(y) != Air && first - y < 4 * ChunkSize)
                    --y;
                const int32_t under = y + 1;
                int32_t air = 0;
                while (y > bottom && at(y) == Air)
                    --y, ++air;
                if (air >= FarEditCell / 2 && y > bottom)
                {
                    ++crowns;
                    high += first + 1;
                    low += under;
                    cell.CrownMaterial = at(first);
                    ground += y + 1;
                    cell.GroundMaterial = at(y);
                }
                else
                {
                    ground += first + 1;
                    cell.GroundMaterial = at(first);
                }
            }
            cell.Ground = FloorDiv(ground, 4);
            if (crowns >= 2)
            {
                cell.CrownTop = FloorDiv(high, crowns);
                cell.CrownLow = std::max(FloorDiv(low, crowns), cell.Ground);
            }
        }
        const uint64_t key = ChunkKey(glm::ivec3(column.x, 0, column.y));
        const std::scoped_lock lock(m_FarEditsMutex);
        m_FarEdits[key] = look;
        m_FarEditsChanged.push_back(key);
    }

    std::vector<uint64_t> VoxelSceneWorld::TakeFarEditedColumns() const
    {
        const std::scoped_lock lock(m_FarEditsMutex);
        return std::exchange(m_FarEditsChanged, {});
    }

    void VoxelSceneWorld::ApplyFarEdits(const glm::ivec2& low, int32_t cell, int32_t count, std::vector<VoxelFarCell>& cells) const
    {
        const std::scoped_lock lock(m_FarEditsMutex);
        if (m_FarEdits.empty())
            return;
        // Each square of the kept look into the cell its middle lies in (or, smaller cells, into all it covers); a cell takes the highest.
        ankerl::unordered_dense::map<size_t, VoxelFarCell> taken;
        constexpr int32_t Side = ChunkSize / FarEditCell;
        const glm::ivec2 high = low + cell * count;
        for (const auto& [key, look] : m_FarEdits)
        {
            const glm::ivec3 column = ChunkFromKey(key);
            const glm::ivec2 corner(column.x * ChunkSize, column.z * ChunkSize);
            if (corner.x + ChunkSize <= low.x || corner.x >= high.x || corner.y + ChunkSize <= low.y || corner.y >= high.y)
                continue;
            for (int32_t i = 0; i < Side * Side; ++i)
            {
                const glm::ivec2 from = corner + glm::ivec2(i % Side, i / Side) * FarEditCell;
                for (int32_t z = cell / 2; z < FarEditCell + cell / 2; z += std::min(cell, FarEditCell))
                    for (int32_t x = cell / 2; x < FarEditCell + cell / 2; x += std::min(cell, FarEditCell))
                    {
                        const glm::ivec2 at = from + (cell < FarEditCell ? glm::ivec2(x, z) : glm::ivec2(FarEditCell / 2)) - low;
                        if (at.x >= 0 && at.y >= 0 && at.x < cell * count && at.y < cell * count)
                        {
                            const auto [entry, fresh] = taken.try_emplace(at.x / cell + static_cast<size_t>(at.y / cell) * count, look[i]);
                            if (!fresh && std::max(look[i].Ground, look[i].CrownTop) > std::max(entry->second.Ground, entry->second.CrownTop))
                                entry->second = look[i];
                        }
                        if (cell >= FarEditCell)
                            z = x = FarEditCell + cell; // (once)
                    }
            }
        }
        for (const auto& [index, look] : taken)
            cells[index] = look;
    }

    void VoxelSceneWorld::FinishStreaming()
    {
        for (ColumnJob& job : m_ColumnJobs)
            if (job.Chunks.valid())
                job.Chunks.wait();
    }

    VoxelSceneWorld::StreamStats VoxelSceneWorld::GetStreamStats() const
    {
        StreamStats stats;
        stats.Columns = m_Columns.size();
        stats.InFlight = m_ColumnJobs.size();
        stats.Retained = m_Retained.size();
        stats.ColumnsLoaded = m_ColumnsLoaded;
        stats.ColumnsUnloaded = m_ColumnsUnloaded;
        stats.LoadMs = m_LoadMs;
        stats.UnloadMs = m_UnloadMs;
        stats.SkyMs = m_SkyMs;
        return stats;
    }

    bool VoxelSceneWorld::UpdateSkyLight()
    {
        const auto skyStart = std::chrono::steady_clock::now();
        struct SkyTimer
        {
            double& Total;
            std::chrono::steady_clock::time_point Start;
            ~SkyTimer() { Total += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count(); }
        } skyTimer{ m_SkyMs, skyStart };
        // The sky light floods the whole grid (a cave opened to the sky lights up as far as the light reaches): ~10 ms for a few hundred
        // chunks -- on a worker thread from a copy of the brick table, the result swapped in here (the next frame or the one after).
        bool changed = false;
        if (m_SkyJob.valid() && m_SkyJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            SkyJobResult job = m_SkyJob.get();
            if (job.Generation == m_Generation && job.SkyLight.size() <= m_Packed.Chunks.size() * Gpu::SkyLightWordsPerChunk)
            {
                // Only the slots whose words changed are logged (the renderer uploads those).
                const uint64_t skySequenceBefore = m_SlotSequence;
                for (uint32_t slot = 0; slot * Gpu::SkyLightWordsPerChunk < job.SkyLight.size(); ++slot)
                {
                    const auto first = job.SkyLight.begin() + static_cast<std::ptrdiff_t>(slot) * Gpu::SkyLightWordsPerChunk;
                    const auto mine = m_Packed.SkyLight.begin() + static_cast<std::ptrdiff_t>(slot) * Gpu::SkyLightWordsPerChunk;
                    if (!std::equal(first, first + Gpu::SkyLightWordsPerChunk, mine))
                    {
                        std::copy(first, first + Gpu::SkyLightWordsPerChunk, mine);
                        RecordSlot(m_SkyWrites, slot);
                        changed = true;
                    }
                }
                if (changed)
                {
                    ++m_EditRevision; // (the renderer uploads what changed)
                    std::vector<glm::ivec3> lit;
                    for (const SlotWrite& write : m_SkyWrites)
                        if (write.Sequence > skySequenceBefore && write.Slot < m_Packed.Chunks.size() && (m_Packed.Chunks[write.Slot].Flags & Gpu::ChunkFree) == 0u)
                            lit.push_back(m_Packed.Chunks[write.Slot].Chunk);
                    NoteChangedChunks(lit);
                }
            }
        }
        // (At most four starts a second: streaming changes the world nearly every frame, and a start copies the brick table.)
        if (m_SkyLightStale && !m_SkyJob.valid() && std::chrono::steady_clock::now() - m_LastSkyStart >= std::chrono::milliseconds(250))
        {
            m_SkyLightStale = false;
            m_LastSkyStart = std::chrono::steady_clock::now();
            // (The records and a pointer a slot to how light passes its bricks: a copy on this thread.)
            Gpu::PackedWorld input;
            input.Chunks = m_Packed.Chunks;
            input.GridMin = m_Packed.GridMin;
            input.GridSize = m_Packed.GridSize;
            input.Grid = m_Packed.Grid;
            input.Paths = m_Packed.Paths;
            m_SkyJob = std::async(std::launch::async, [input = std::move(input), generation = m_Generation, cancel = m_Cancel]() mutable
            {
                VoxelLowerThreadPriority(false); // (the frame goes first)
                Gpu::ComputeSkyLight(input, cancel.get());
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

    std::vector<glm::ivec3> VoxelSceneWorld::RetainedChunks() const
    {
        std::vector<glm::ivec3> chunks;
        chunks.reserve(m_Retained.size());
        for (const auto& [key, _] : m_Retained)
            chunks.push_back(ChunkFromKey(key));
        return chunks;
    }

    const std::vector<uint8_t>* VoxelSceneWorld::RetainedEncoding(const glm::ivec3& chunk) const
    {
        const auto found = m_Retained.find(ChunkKey(chunk));
        return found != m_Retained.end() ? &found->second : nullptr;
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
