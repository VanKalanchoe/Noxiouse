#pragma once

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "NoxCore/Asset/Asset.h"

namespace Nox
{
    struct InstanceBatchHandle
    {
        uint32_t Id = 0;
        constexpr bool IsValid() const { return Id != 0; }
        constexpr explicit operator bool() const { return Id != 0; }
        constexpr bool operator==(const InstanceBatchHandle&) const = default;
    };

    struct InstanceHandle
    {
        uint32_t Id = 0;
        constexpr bool IsValid() const { return Id != 0; }
        constexpr explicit operator bool() const { return Id != 0; }
        constexpr bool operator==(const InstanceHandle&) const = default;
    };

    namespace InstanceFlags
    {
        inline constexpr uint32_t Visible = 1u << 0;
        inline constexpr uint32_t CastShadow = 1u << 1;
        inline constexpr uint32_t Default = Visible | CastShadow;
    }

    // Per-instance payload (authoritative double world position + float orientation/scale + vec4 custom data).
    struct InstanceData
    {
        glm::dvec3 Position{ 0.0 };
        glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
        glm::vec3 Scale{ 1.0f };
        glm::vec4 CustomData{ 0.0f };
        uint32_t Flags = InstanceFlags::Default;
    };

    // Compact GPU-ready camera-relative transform (row-major 3x4 = 48 bytes) + custom data (16 bytes) = 64 bytes.
    struct GpuInstancePacket
    {
        glm::vec4 Row0{ 1.0f, 0.0f, 0.0f, 0.0f };
        glm::vec4 Row1{ 0.0f, 1.0f, 0.0f, 0.0f };
        glm::vec4 Row2{ 0.0f, 0.0f, 1.0f, 0.0f };
        glm::vec4 CustomData{ 0.0f };
    };
    static_assert(sizeof(GpuInstancePacket) == 64);

    // No-entity dynamic instancing pool (GS4): dense SoA batches with O(1) swap-and-pop removal,
    // bulk span upload, and camera-relative float3x4 rebasing for GpuScene / visibility-buffer culling.
    class InstancedMeshPool
    {
    public:
        struct Batch
        {
            InstanceBatchHandle Handle;
            AssetHandle Mesh = 0;
            AssetHandle Material = 0;

            // Dense SoA arrays
            std::vector<glm::dvec3> Positions;
            std::vector<glm::quat> Rotations;
            std::vector<glm::vec3> Scales;
            std::vector<glm::vec4> CustomData;
            std::vector<uint32_t> Flags;
            std::vector<uint32_t> SlotToHandle;

            std::unordered_map<uint32_t, uint32_t> HandleToSlot;
            uint32_t NextInstanceId = 1;
            uint64_t Version = 0;
        };

        InstanceBatchHandle CreateBatch(AssetHandle mesh, AssetHandle material, uint32_t initialCapacity = 0);
        bool DestroyBatch(InstanceBatchHandle batch);
        void Clear();

        InstanceHandle AddInstance(InstanceBatchHandle batch, const InstanceData& data);
        bool UpdateInstance(InstanceBatchHandle batch, InstanceHandle instance, const InstanceData& data);
        bool RemoveInstance(InstanceBatchHandle batch, InstanceHandle instance);

        // Replaces all instances in a batch from a contiguous span (0 per-object overhead for 50k+ moving items).
        bool UploadBulk(InstanceBatchHandle batch, std::span<const InstanceData> instances);

        uint32_t GetInstanceCount(InstanceBatchHandle batch) const;
        size_t GetBatchCount() const { return m_Batches.size(); }
        const Batch* GetBatch(InstanceBatchHandle batch) const;
        const std::unordered_map<uint32_t, Batch>& GetAllBatches() const { return m_Batches; }

        // Builds camera-relative float3x4 GPU packets for all visible instances in `batch`.
        size_t BuildGpuPackets(InstanceBatchHandle batch, const glm::dvec3& cameraWorldPos,
                               std::vector<GpuInstancePacket>& outPackets) const;

    private:
        Batch* FindBatch(InstanceBatchHandle batch);

        uint32_t m_NextBatchId = 1;
        std::unordered_map<uint32_t, Batch> m_Batches;
    };
}
