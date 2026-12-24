#include "VoxelRayScene.h"

#include "NoxCore/Renderer/Renderer2D.h" // MAX_FRAMES_IN_FLIGHT
#include "NoxCore/Renderer/UploadManager.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"

#include <algorithm>
#include <cstring>

namespace Nox
{
    namespace
    {
        // A frame's share: boxes built while everything is there but what changed, and while the world is still being built the first time.
        // Building one costs well under a microsecond on the GPU; the CPU reads each brick's occupancy for its tight box.
        constexpr uint32_t BoxesPerFrame = 16384;
        constexpr uint32_t BoxesPerFrameLoading = 65536;
        constexpr uint64_t ScratchPerFrame = 32ull * 1024 * 1024;
        constexpr uint64_t ScratchAlignment = 256;
        constexpr double LevelHysteresis = 4.0; // voxels (as the chunk meshes')
        constexpr double LevelStep = 4.0;
        constexpr uint32_t EntryUnits = VoxelRayScene::InstanceBit; // the blocks an instance ID can name

        NriAccelerationStructureBuildDesc BuildDesc(const NriAccelerationStructureAabbsDesc& boxes)
        {
            NriAccelerationStructureBuildDesc desc{};
            desc.type = NRI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL;
            desc.flags = NRI_AS_BUILD_PREFER_FAST_TRACE;
            desc.aabbs = &boxes;
            desc.aabbCount = 1;
            return desc;
        }
        NriAccelerationStructureAabbsDesc BoxesDesc(uint64_t address, uint32_t count)
        {
            return { .aabbBufferAddress = address, .stride = static_cast<uint32_t>(sizeof(Voxel::Gpu::RayBox)), .primitiveCount = count, .isOpaque = true };
        }
        uint64_t AlignUp(uint64_t value, uint64_t alignment) { return (value + alignment - 1) / alignment * alignment; }
    }

    int VoxelRayScene::DesiredLevel(const glm::ivec3& chunk, int current) const
    {
        if (m_Lod <= 0.0f)
            return 0;
        // A little past the drawn bricks' own change (they fade until 1.25 x the distance): what a ray meets is never coarser than the
        // voxels drawn there -- a coarser cell encloses them, and their shadow rays would begin inside it (VoxelChunkMeshes::Sync's rule).
        const double d1 = static_cast<double>(m_Lod) * 1.25 + 2.0 * LevelHysteresis, d2 = 2.0 * d1;
        const glm::dvec3 lo = glm::dvec3(chunk) * 64.0, hi = lo + 64.0;
        const double d = glm::length(glm::max(glm::max(lo - m_Eye, m_Eye - hi), glm::dvec3(0.0)));
        const auto plain = [&](double slack) { return d < d1 + slack ? 0 : (d < d2 + slack ? 1 : 2); };
        if (current < 0)
            return plain(0.0);
        return std::clamp(current, plain(LevelHysteresis), plain(-LevelHysteresis));
    }

    void VoxelRayScene::SetWritten(uint32_t slot, uint64_t sequence)
    {
        if (slot >= m_Slots.size())
            m_Slots.resize(slot + 1);
        m_Slots[slot].Written = std::max(m_Slots[slot].Written, sequence);
    }

    void VoxelRayScene::FreeLater(std::optional<Structure>& structure)
    {
        if (structure)
            m_Freed.push_back({ m_Frame, std::move(structure), {} });
        structure.reset();
    }

    void VoxelRayScene::FreeLater(nri::Buffer& buffer)
    {
        if (buffer)
            m_Freed.push_back({ m_Frame, std::nullopt, std::move(buffer) });
        buffer = {};
    }

    void VoxelRayScene::Destroy(Structure& structure)
    {
        structure.As.reset(); // (before its storage)
        StorageBlock& block = m_Blocks[structure.Block];
        block.Allocator->free(structure.Storage);
        m_UsedBytes -= structure.Bytes;
        // An empty block goes, one is kept for what comes next (the indices of the others stay).
        if (--block.Live == 0 &&
            std::count_if(m_Blocks.begin(), m_Blocks.end(), [](const StorageBlock& b) { return b.Buffer && b.Live == 0; }) > 1)
        {
            block.Buffer = {};
            block.Allocator.reset();
        }
        if (m_EntryAllocator)
            m_EntryAllocator->free(structure.Entries);
    }

    void VoxelRayScene::Collect()
    {
        ++m_Frame;
        std::erase_if(m_Freed, [this](Freed& freed)
        {
            if (freed.Frame + MAX_FRAMES_IN_FLIGHT + 1 > m_Frame)
                return false;
            if (freed.Old)
                Destroy(*freed.Old);
            return true;
        });
    }

    void VoxelRayScene::Release(bool later)
    {
        for (Slot& slot : m_Slots)
        {
            FreeLater(slot.Current);
            FreeLater(slot.Next);
        }
        m_Slots.clear();
        m_Built.clear();
        m_Builds.clear();
        for (nri::Buffer& input : m_Input)
            FreeLater(input);
        m_InputMapped = {};
        FreeLater(m_Scratch);
        FreeLater(m_NextEntries);
        FreeLater(m_Entries);
        m_Generation = ~0ull;
        m_Source = m_Shared = nullptr;
        m_Sequence = 0;
        m_Resident = 0;
        m_LevelsEye = glm::dvec3(1.0e30);
        m_InstanceCount = m_Boxes = m_Waiting = 0;
        m_Complete = false;
        if (!later)
        {
            for (Freed& freed : m_Freed)
                if (freed.Old)
                    Destroy(*freed.Old);
            m_Freed.clear();
            m_Blocks.clear();
            m_EntryAllocator.reset();
            m_EntryData = {};
        }
    }

    bool VoxelRayScene::Allocate(nri::Device& device, uint64_t bytes, Structure& structure)
    {
        const uint32_t units = static_cast<uint32_t>((bytes + StorageUnit - 1) / StorageUnit);
        const auto take = [&](uint32_t index)
        {
            StorageBlock& block = m_Blocks[index];
            const OffsetAllocator::Allocation allocation = block.Allocator->allocate(units);
            if (allocation.offset == OffsetAllocator::Allocation::NO_SPACE)
                return false;
            structure.Block = index;
            structure.Storage = allocation;
            structure.Bytes = uint64_t(units) * StorageUnit;
            ++block.Live;
            m_UsedBytes += structure.Bytes;
            return true;
        };
        for (uint32_t index = 0; index < m_Blocks.size(); ++index)
            if (m_Blocks[index].Buffer && take(index))
                return true;
        const auto unused = std::find_if(m_Blocks.begin(), m_Blocks.end(), [](const StorageBlock& block) { return !block.Buffer; });
        const uint32_t index = static_cast<uint32_t>(unused - m_Blocks.begin());
        if (unused == m_Blocks.end())
            m_Blocks.emplace_back();
        const uint64_t size = std::max(StorageBlockBytes, uint64_t(units) * StorageUnit);
        m_Blocks[index].Buffer = device.createBuffer(nri::BufferDesc{ .size = size, .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE });
        m_Blocks[index].Buffer.setDebugName("Voxel Ray Boxes");
        m_Blocks[index].Allocator = std::make_unique<OffsetAllocator::Allocator>(static_cast<uint32_t>(size / StorageUnit), 32u * 1024u);
        return take(index);
    }

    bool VoxelRayScene::Update(nri::Device& device, UploadManager& uploads, const FrameInfo& frame)
    {
        Collect();
        m_Builds.clear();
        const Voxel::VoxelSceneWorld& world = *frame.World;
        const Voxel::Gpu::PackedWorld& packed = world.Packed();
        bool changed = false;

        // Another world, or this one packed again (its slots are new ones): from the start.
        const bool shared = m_Source != nullptr && m_Shared == world.GpuSource() && m_Generation == world.Generation();
        if (shared && m_Source != static_cast<const void*>(&world))
        {
            // The world this one was copied from, or its copy (Play, Stop): the same slots, their writes a history of its own -- every slot is
            // looked at again, its boxes traced until then.
            if (m_Sequence != world.SlotSequence())
                for (Slot& slot : m_Slots)
                {
                    slot.Written = slot.Built = 0;
                    slot.Exists = false;
                }
            m_Source = &world;
            m_Sequence = world.SlotSequence();
        }
        if (!shared)
        {
            changed = m_InstanceCount > 0;
            Release(true);
            m_Source = &world;
            m_Shared = world.GpuSource();
            m_Generation = world.Generation();
            m_Sequence = world.SlotSequence();
            m_Slots.resize(packed.Chunks.size());
        }

        // Last frame's builds are traced from now on.
        if (m_NextEntries)
        {
            FreeLater(m_Entries);
            m_Entries = std::move(m_NextEntries);
            m_NextEntries = {};
        }
        for (const uint32_t index : m_Built)
        {
            Slot& slot = m_Slots[index];
            if (!slot.Next)
                continue; // (it left meanwhile)
            if (slot.Current)
            {
                m_Boxes -= slot.Current->Boxes;
                --m_InstanceCount;
                FreeLater(slot.Current);
            }
            slot.Current = std::move(slot.Next);
            slot.Next.reset();
            m_Boxes += slot.Current->Boxes;
            ++m_InstanceCount;
            changed = true;
        }
        m_Built.clear();

        // The slots written since. (The drawn tables may be a write or two behind the world: a slot waits until they hold it.)
        if (world.SlotSequence() != m_Sequence)
        {
            if (m_Sequence + 1 < world.OldestSlotSequence())
                for (uint32_t slot = 0; slot < packed.Chunks.size(); ++slot)
                    SetWritten(slot, world.SlotSequence());
            else
            {
                const auto& writes = world.SlotWrites();
                for (auto write = std::lower_bound(writes.begin(), writes.end(), m_Sequence + 1,
                                                   [](const Voxel::VoxelSceneWorld::SlotWrite& w, uint64_t sequence) { return w.Sequence < sequence; });
                     write != writes.end(); ++write)
                    SetWritten(write->Slot, write->Sequence);
            }
            m_Sequence = world.SlotSequence();
        }
        if (m_Slots.size() < packed.Chunks.size())
            m_Slots.resize(packed.Chunks.size());

        // Every chunk's level for the camera now.
        m_Eye = frame.Camera / frame.VoxelSize;
        m_Lod = frame.LodDistance;
        const bool levels = glm::length(m_Eye - m_LevelsEye) >= LevelStep || m_Lod != m_LevelsLod;
        if (levels)
        {
            m_LevelsEye = m_Eye;
            m_LevelsLod = m_Lod;
        }

        m_Order.clear();
        const uint32_t resident = std::min<uint32_t>(frame.ResidentChunks, static_cast<uint32_t>(m_Slots.size()));
        for (uint32_t index = 0; index < resident; ++index)
        {
            Slot& slot = m_Slots[index];
            if (slot.Written > frame.DrawnSequence)
                continue; // (what the drawn tables hold there is what it was built from)
            const glm::ivec3 chunk = packed.Chunks[index].Chunk;
            const bool exists = (packed.Chunks[index].Flags & Voxel::Gpu::ChunkFree) == 0u;
            if (slot.Written > slot.Built || !slot.Exists)
            {
                // Another chunk took the slot, or none has it now: its boxes would find the wrong bricks.
                if (slot.Current && (!exists || slot.Current->Chunk != chunk))
                {
                    m_Boxes -= slot.Current->Boxes;
                    --m_InstanceCount;
                    FreeLater(slot.Current);
                    slot.Level = -1;
                    changed = true;
                }
                slot.Done = false;
                slot.Built = slot.Written;
            }
            slot.Exists = exists;
            if (!exists)
            {
                slot.Done = true;
                continue;
            }
            if (levels || !slot.Done)
            {
                const int level = DesiredLevel(chunk, slot.Level);
                if (level != slot.Level)
                {
                    slot.Level = static_cast<int8_t>(level);
                    slot.Done = false;
                }
            }
            if (!slot.Done)
            {
                const glm::dvec3 centre = (glm::dvec3(chunk) + 0.5) * 64.0;
                m_Order.emplace_back(glm::length(centre - m_Eye), index);
            }
        }
        m_Resident = resident;

        // This frame's builds, the nearest first.
        std::sort(m_Order.begin(), m_Order.end());
        const uint32_t boxLimit = m_Complete ? BoxesPerFrame : BoxesPerFrameLoading;
        m_BoxScratch.clear();
        uint64_t scratch = 0;
        size_t taken = 0;
        std::vector<std::pair<uint32_t, uint32_t>> written; // the entries' ranges (words)
        if (!m_EntryAllocator && !m_Order.empty())
            m_EntryAllocator = std::make_unique<OffsetAllocator::Allocator>(EntryUnits, 64u * 1024u);
        for (; taken < m_Order.size() && m_BoxScratch.size() < boxLimit && scratch < ScratchPerFrame; ++taken)
        {
            const uint32_t index = m_Order[taken].second;
            Slot& slot = m_Slots[index];
            const uint64_t first = m_BoxScratch.size();
            m_EntryScratch.clear();
            const uint32_t count = Voxel::Gpu::AppendRayBoxes(packed, index, static_cast<uint32_t>(slot.Level), world.SurfaceBricks(index), m_BoxScratch, m_EntryScratch);
            if (count == 0)
            {
                // Nothing to meet there now (dug away, or all inside the ground).
                if (slot.Current)
                {
                    m_Boxes -= slot.Current->Boxes;
                    --m_InstanceCount;
                    FreeLater(slot.Current);
                    changed = true;
                }
                slot.Done = true;
                continue;
            }
            const NriAccelerationStructureAabbsDesc boxes = BoxesDesc(0, count);
            const NriAccelerationStructureBuildDesc desc = BuildDesc(boxes);
            const nri::AccelerationStructureBuildSizes sizes = nriGetAccelerationStructureBuildSizes(device.handle(), &desc);
            Structure structure;
            structure.Boxes = count;
            structure.Chunk = packed.Chunks[index].Chunk;
            structure.Level = static_cast<uint8_t>(slot.Level);
            structure.Entries = m_EntryAllocator->allocate((count + EntryBlock - 1) / EntryBlock);
            if (structure.Entries.offset == OffsetAllocator::Allocation::NO_SPACE)
            {
                m_BoxScratch.resize(first);
                break; // (freed ones come back in a frame or two)
            }
            if (!Allocate(device, sizes.accelerationStructureSize, structure))
            {
                m_EntryAllocator->free(structure.Entries);
                m_BoxScratch.resize(first);
                break;
            }
            const NriAccelerationStructureDesc description{
                .type = NRI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL,
                .storageBuffer = m_Blocks[structure.Block].Buffer.handle(),
                .bufferOffset = uint64_t(structure.Storage.offset) * StorageUnit,
                .size = sizes.accelerationStructureSize
            };
            NriAccelerationStructure raw = nullptr;
            nri::checkResult(nriCreateAccelerationStructure(device.handle(), &description, &raw), "nriCreateAccelerationStructure (voxel boxes)");
            structure.As = nri::AccelerationStructure(raw);

            const uint32_t firstWord = structure.Entries.offset * EntryBlock;
            if (m_EntryData.size() < firstWord + m_EntryScratch.size())
                m_EntryData.resize(firstWord + m_EntryScratch.size());
            std::copy(m_EntryScratch.begin(), m_EntryScratch.end(), m_EntryData.begin() + firstWord);
            written.emplace_back(firstWord, static_cast<uint32_t>(m_EntryScratch.size()));

            m_Builds.push_back({ index, first * sizeof(Voxel::Gpu::RayBox), scratch, count });
            scratch += AlignUp(sizes.buildScratchSize, ScratchAlignment);
            slot.Next = std::move(structure);
            slot.Done = true;
            m_Built.push_back(index);
        }
        m_Waiting = static_cast<uint32_t>(m_Order.size() - taken);
        if (m_Waiting == 0 && m_Builds.empty() && resident == packed.Chunks.size())
            m_Complete = true;

        if (!m_Builds.empty())
        {
            // The boxes into this frame slot's input, room for the builds' scratch.
            m_FrameSlot = frame.FrameSlot % static_cast<uint32_t>(m_Input.size());
            nri::Buffer& input = m_Input[m_FrameSlot];
            const uint64_t bytes = m_BoxScratch.size() * sizeof(Voxel::Gpu::RayBox);
            if (!input || input.getSize() < bytes)
            {
                FreeLater(input);
                input = device.createBuffer(nri::BufferDesc{ .size = std::max<uint64_t>(bytes + bytes / 2, 512 * 1024), .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE_INSTANCE });
                input.setDebugName("Voxel Ray Box Input");
                m_InputMapped[m_FrameSlot] = input.map(0, input.getSize());
            }
            std::memcpy(m_InputMapped[m_FrameSlot], m_BoxScratch.data(), bytes);
            if (!m_Scratch || m_Scratch.getSize() < scratch)
            {
                FreeLater(m_Scratch);
                m_Scratch = device.createBuffer(nri::BufferDesc{ .size = scratch + scratch / 2, .usage = NRI_BUFFER_USAGE_ACCELERATION_STRUCTURE_SCRATCH });
                m_Scratch.setDebugName("Voxel Ray Box Scratch");
            }

            // The entries: their own words -- or, outgrown, all of them into a bigger buffer (read from the next frame on, as the builds).
            const uint64_t entryBytes = m_EntryData.size() * sizeof(uint32_t);
            if (!m_Entries || m_Entries.getSize() < entryBytes)
            {
                m_NextEntries = device.createBuffer(nri::BufferDesc{ .size = std::max<uint64_t>(entryBytes + entryBytes / 2, 1024 * 1024), .usage = NRI_BUFFER_USAGE_STORAGE, .sharedAcrossQueues = true });
                m_NextEntries.setDebugName("Voxel Ray Entries");
                written.assign(1, { 0u, static_cast<uint32_t>(m_EntryData.size()) });
            }
            nri::Buffer& entries = m_NextEntries ? m_NextEntries : m_Entries;
            uint64_t words = 0;
            for (const auto& [_, count] : written)
                words += count;
            const StagingSpan staging = uploads.ReserveStaging(words * sizeof(uint32_t));
            uint64_t at = 0;
            for (const auto& [first, count] : written)
            {
                std::memcpy(staging.data + at, m_EntryData.data() + first, count * sizeof(uint32_t));
                uploads.CopyToBuffer(staging, at, count * sizeof(uint32_t), entries, uint64_t(first) * sizeof(uint32_t));
                at += count * sizeof(uint32_t);
            }
            uploads.Commit(staging, true); // (the next frame waits for them)
        }

        changed |= m_InstanceCount > 0 && (m_RenderOrigin != frame.RenderOrigin || m_VoxelSize != frame.VoxelSize);
        m_RenderOrigin = frame.RenderOrigin;
        m_VoxelSize = frame.VoxelSize;
        return changed;
    }

    void VoxelRayScene::RecordBuilds(nri::CommandBuffer& commands)
    {
        // Each with its own scratch: they may run side by side, one barrier for all.
        const uint64_t input = m_Input[m_FrameSlot].getDeviceAddress(), scratch = m_Scratch.getDeviceAddress();
        for (const Build& build : m_Builds)
        {
            const Slot& slot = m_Slots[build.Slot];
            if (!slot.Next)
                continue;
            const NriAccelerationStructureAabbsDesc boxes = BoxesDesc(input + build.InputOffset, build.Boxes);
            const NriAccelerationStructureBuildDesc desc = BuildDesc(boxes);
            nriCmdBuildAccelerationStructure(commands.handle(), &desc, scratch + build.ScratchOffset, slot.Next->As.handle());
        }
        nriCmdAccelerationStructureBarrier(commands.handle(), NRI_AS_BARRIER_BUILD_TO_BUILD);
        m_Builds.clear();
    }

    void VoxelRayScene::WriteInstances(std::span<nri::AccelerationStructureInstance> out) const
    {
        size_t count = 0;
        for (const Slot& slot : m_Slots)
        {
            if (!slot.Current || count >= out.size())
                continue;
            const Structure& structure = *slot.Current;
            nri::AccelerationStructureInstance record{};
            const glm::vec3 corner(glm::dvec3(structure.Chunk) * 64.0 * m_VoxelSize - m_RenderOrigin);
            for (int row = 0; row < 3; ++row)
            {
                record.transform.matrix[row][row] = static_cast<float>(m_VoxelSize);
                record.transform.matrix[row][3] = corner[row];
            }
            record.instanceCustomIndex = InstanceBit | structure.Entries.offset;
            record.mask = 0x01;
            record.instanceShaderBindingTableRecordOffset = HitGroup;
            record.flags = 0;
            record.accelerationStructureReference = structure.As.getDeviceAddress();
            out[count++] = record;
        }
    }

    VoxelRayScene::Stats VoxelRayScene::GetStats() const
    {
        Stats stats{ .Chunks = m_InstanceCount, .Boxes = m_Boxes, .Waiting = m_Waiting, .Bytes = 0, .UsedBytes = m_UsedBytes };
        const auto add = [&stats](const nri::Buffer& buffer) { stats.Bytes += buffer ? buffer.getSize() : 0; };
        for (const StorageBlock& block : m_Blocks)
            add(block.Buffer);
        for (const nri::Buffer& input : m_Input)
            add(input);
        for (const Freed& freed : m_Freed)
            add(freed.Buffer);
        add(m_Scratch);
        add(m_Entries);
        add(m_NextEntries);
        return stats;
    }
}
