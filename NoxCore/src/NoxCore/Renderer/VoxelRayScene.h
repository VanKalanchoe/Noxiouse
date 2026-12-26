#pragma once
// The voxel world in the ray tracing scene, on the GPU (docs/plans/Voxel_Plan_2026-11.md, VX11): one bottom level structure of boxes per chunk --
// its surface bricks at the level it is traced at (Voxel/VoxelRayBoxes.h) -- and the list of surface entries its boxes name, which the
// shaders walk (VoxelRays.slang). No triangles: a chunk costs its boxes, not its faces.
//
// Follows the voxel tables the frame draws (Renderer::updateVoxelWorld): a chunk is built once the drawn copy of the tables holds it, and
// again when an edit changes it or the camera's distance its level; a chunk whose slot another one took leaves the same frame. A frame's
// builds are limited (the nearest first), a finished one is traced from the next frame on and the structure it replaces freed once no
// frame in flight reads it. Main thread.

#include "NoxCore/Renderer/GeometryArena.h" // (offsetAllocator.hpp, which has no include guard)
#include "NoxCore/Voxel/VoxelRayBoxes.h"

#include <NRIHPP/NRIExtensions.hpp>

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Nox
{
    class UploadManager;
    namespace Voxel { class VoxelSceneWorld; }

    class VoxelRayScene
    {
    public:
        // The instance ID of a chunk's boxes (VoxelRays.slang): this bit, and where its entries begin, in blocks.
        static constexpr uint32_t InstanceBit = 0x800000u;
        static constexpr uint32_t EntryBlock = 8;
        // Their hit group in the path tracer's shader table (0: opaque triangles, 1: alpha tested ones).
        static constexpr uint32_t HitGroup = 2;

        struct FrameInfo
        {
            const Voxel::VoxelSceneWorld* World = nullptr;
            uint32_t FrameSlot = 0;        // of the frames in flight
            uint32_t ResidentChunks = 0;   // slots the drawn tables hold
            uint64_t DrawnSequence = 0;    // the slot writes they hold (VoxelSceneWorld::SlotWrites)
            double VoxelSize = 1.0;        // world units
            glm::dvec3 RenderOrigin{ 0.0 }; // world units
            glm::dvec3 Camera{ 0.0 };      // world units
            float LodDistance = 0.0f;      // voxels: full detail nearer than it, 2^3 cells up to twice it, 4^3 beyond (0: always full)
        };
        // Before the frame's TLAS instances are written: last frame's builds taken, this frame's chosen (RecordBuilds). Returns whether the
        // instances changed.
        bool Update(nri::Device& device, UploadManager& uploads, const FrameInfo& frame);
        // This frame's builds (in a pass before the TLAS build).
        bool HasBuilds() const { return !m_Builds.empty(); }
        void RecordBuilds(nri::CommandBuffer& commands);
        // Everything freed; the GPU must be idle, or `later` keeps it until no frame reads it (Update or Collect frees it then).
        void Release(bool later);
        void Collect(); // a frame without Update: what no frame reads any more is freed

        uint32_t InstanceCount() const { return m_InstanceCount; }
        void WriteInstances(std::span<nri::AccelerationStructureInstance> out) const; // InstanceCount() of them
        // The surface entries (GpuVoxelWorld::rayEntriesReference); null before the first build.
        const nri::Buffer* Entries() const { return m_Entries ? &m_Entries : nullptr; }
        // Every chunk the drawn tables held was built once: the voxels can be traced (later chunks join as they are built).
        bool IsComplete() const { return m_Complete; }

        struct Stats
        {
            uint32_t Chunks = 0;   // with a structure
            uint32_t Boxes = 0;
            uint32_t Waiting = 0;  // chunks to build
            uint64_t Bytes = 0;    // on the GPU: the structures' storage, scratch, inputs and entries
            uint64_t UsedBytes = 0; // of it the live structures
        };
        Stats GetStats() const;

    private:
        static constexpr uint32_t StorageUnit = 256; // a structure's offset alignment in its buffer
        static constexpr uint64_t StorageBlockBytes = 16ull * 1024 * 1024;
        static constexpr uint32_t NoBlock = ~0u;

        struct Structure
        {
            nri::AccelerationStructure As;
            uint32_t Block = NoBlock;
            OffsetAllocator::Allocation Storage;
            OffsetAllocator::Allocation Entries; // blocks of EntryBlock
            uint32_t Boxes = 0;
            uint64_t Bytes = 0;
            glm::ivec3 Chunk{ 0 };
            uint8_t Level = 0;
        };
        struct StorageBlock
        {
            nri::Buffer Buffer;
            std::unique_ptr<OffsetAllocator::Allocator> Allocator;
            uint32_t Live = 0;
        };
        struct Slot
        {
            std::optional<Structure> Current; // traced
            std::optional<Structure> Next;    // built this frame, traced from the next on
            uint64_t Written = 0;             // the last write of the slot (its sequence)
            uint64_t Built = 0;               // the write Current / Next was built after
            int8_t Level = -1;                // wanted
            bool Exists = false;              // a chunk the drawn tables hold
            bool Done = false;                // built (or without boxes) at that write and level
        };
        struct Build
        {
            uint32_t Slot = 0;
            uint64_t InputOffset = 0, ScratchOffset = 0;
            uint32_t Boxes = 0;
        };
        struct Freed
        {
            uint64_t Frame = 0;
            std::optional<Structure> Old;
            nri::Buffer Buffer;
        };

        int DesiredLevel(const glm::ivec3& chunk, int current) const;
        void SetWritten(uint32_t slot, uint64_t sequence);
        void FreeLater(std::optional<Structure>& structure);
        void FreeLater(nri::Buffer& buffer);
        void Destroy(Structure& structure);
        bool Allocate(nri::Device& device, uint64_t bytes, Structure& structure);

        std::vector<Slot> m_Slots;
        std::vector<uint32_t> m_Built;    // slots with a Next
        std::vector<Build> m_Builds;      // this frame's
        std::vector<StorageBlock> m_Blocks;
        std::vector<Freed> m_Freed;
        std::array<nri::Buffer, 2> m_Input; // the boxes, per frame in flight (mapped)
        std::array<void*, 2> m_InputMapped{};
        nri::Buffer m_Scratch;
        uint32_t m_FrameSlot = 0;

        // The surface entries: a CPU copy (a grown buffer is filled from it), the buffer read and the one read from the next frame on.
        std::unique_ptr<OffsetAllocator::Allocator> m_EntryAllocator;
        std::vector<uint32_t> m_EntryData;
        nri::Buffer m_Entries, m_NextEntries;

        // What the slots follow.
        uint64_t m_Generation = ~0ull;
        const void* m_Source = nullptr; // the world
        const void* m_Shared = nullptr; // what it and its copies have in common (VoxelSceneWorld::GpuSource)
        uint64_t m_Sequence = 0;
        uint32_t m_Resident = 0;
        glm::dvec3 m_Eye{ 0.0 };       // voxels
        glm::dvec3 m_LevelsEye{ 1.0e30 };
        float m_Lod = 0.0f, m_LevelsLod = -1.0f;
        glm::dvec3 m_RenderOrigin{ 0.0 };
        double m_VoxelSize = 1.0;
        uint64_t m_Frame = 0;
        uint32_t m_InstanceCount = 0;
        uint32_t m_Boxes = 0, m_Waiting = 0;
        uint64_t m_UsedBytes = 0;
        bool m_Complete = false;

        std::vector<Voxel::Gpu::RayBox> m_BoxScratch;
        std::vector<uint32_t> m_EntryScratch;
        std::vector<std::pair<double, uint32_t>> m_Order;
    };
}
