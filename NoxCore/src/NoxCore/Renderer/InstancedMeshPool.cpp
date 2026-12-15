#include "InstancedMeshPool.h"

#include <glm/gtc/matrix_transform.hpp>

namespace Nox
{
    InstanceBatchHandle InstancedMeshPool::CreateBatch(AssetHandle mesh, AssetHandle material, uint32_t initialCapacity)
    {
        const uint32_t id = m_NextBatchId++;
        Batch b;
        b.Handle = InstanceBatchHandle{ id };
        b.Mesh = mesh;
        b.Material = material;
        if (initialCapacity > 0)
        {
            b.Positions.reserve(initialCapacity);
            b.Rotations.reserve(initialCapacity);
            b.Scales.reserve(initialCapacity);
            b.CustomData.reserve(initialCapacity);
            b.Flags.reserve(initialCapacity);
            b.SlotToHandle.reserve(initialCapacity);
            b.HandleToSlot.reserve(initialCapacity);
        }
        m_Batches.emplace(id, std::move(b));
        return InstanceBatchHandle{ id };
    }

    bool InstancedMeshPool::DestroyBatch(InstanceBatchHandle batch)
    {
        return m_Batches.erase(batch.Id) > 0;
    }

    void InstancedMeshPool::Clear()
    {
        m_Batches.clear();
    }

    InstancedMeshPool::Batch* InstancedMeshPool::FindBatch(InstanceBatchHandle batch)
    {
        auto it = m_Batches.find(batch.Id);
        return it != m_Batches.end() ? &it->second : nullptr;
    }

    const InstancedMeshPool::Batch* InstancedMeshPool::GetBatch(InstanceBatchHandle batch) const
    {
        auto it = m_Batches.find(batch.Id);
        return it != m_Batches.end() ? &it->second : nullptr;
    }

    InstanceHandle InstancedMeshPool::AddInstance(InstanceBatchHandle batch, const InstanceData& data)
    {
        Batch* b = FindBatch(batch);
        if (!b)
            return {};
        const uint32_t slot = static_cast<uint32_t>(b->Positions.size());
        const uint32_t handleId = b->NextInstanceId++;
        b->Positions.push_back(data.Position);
        b->Rotations.push_back(data.Rotation);
        b->Scales.push_back(data.Scale);
        b->CustomData.push_back(data.CustomData);
        b->Flags.push_back(data.Flags);
        b->SlotToHandle.push_back(handleId);
        b->HandleToSlot[handleId] = slot;
        ++b->Version;
        return InstanceHandle{ handleId };
    }

    bool InstancedMeshPool::UpdateInstance(InstanceBatchHandle batch, InstanceHandle instance, const InstanceData& data)
    {
        Batch* b = FindBatch(batch);
        if (!b)
            return false;
        auto it = b->HandleToSlot.find(instance.Id);
        if (it == b->HandleToSlot.end())
            return false;
        const uint32_t slot = it->second;
        b->Positions[slot] = data.Position;
        b->Rotations[slot] = data.Rotation;
        b->Scales[slot] = data.Scale;
        b->CustomData[slot] = data.CustomData;
        b->Flags[slot] = data.Flags;
        ++b->Version;
        return true;
    }

    bool InstancedMeshPool::RemoveInstance(InstanceBatchHandle batch, InstanceHandle instance)
    {
        Batch* b = FindBatch(batch);
        if (!b)
            return false;
        auto it = b->HandleToSlot.find(instance.Id);
        if (it == b->HandleToSlot.end())
            return false;

        const uint32_t slot = it->second;
        const uint32_t lastSlot = static_cast<uint32_t>(b->Positions.size() - 1);
        if (slot != lastSlot)
        {
            b->Positions[slot] = b->Positions[lastSlot];
            b->Rotations[slot] = b->Rotations[lastSlot];
            b->Scales[slot] = b->Scales[lastSlot];
            b->CustomData[slot] = b->CustomData[lastSlot];
            b->Flags[slot] = b->Flags[lastSlot];
            const uint32_t movedHandle = b->SlotToHandle[lastSlot];
            b->SlotToHandle[slot] = movedHandle;
            b->HandleToSlot[movedHandle] = slot;
        }
        b->Positions.pop_back();
        b->Rotations.pop_back();
        b->Scales.pop_back();
        b->CustomData.pop_back();
        b->Flags.pop_back();
        b->SlotToHandle.pop_back();
        b->HandleToSlot.erase(it);
        ++b->Version;
        return true;
    }

    bool InstancedMeshPool::UploadBulk(InstanceBatchHandle batch, std::span<const InstanceData> instances)
    {
        Batch* b = FindBatch(batch);
        if (!b)
            return false;

        const size_t n = instances.size();
        b->Positions.resize(n);
        b->Rotations.resize(n);
        b->Scales.resize(n);
        b->CustomData.resize(n);
        b->Flags.resize(n);
        b->SlotToHandle.resize(n);
        b->HandleToSlot.clear();
        b->HandleToSlot.reserve(n);
        b->NextInstanceId = static_cast<uint32_t>(n + 1);

        for (size_t i = 0; i < n; ++i)
        {
            b->Positions[i] = instances[i].Position;
            b->Rotations[i] = instances[i].Rotation;
            b->Scales[i] = instances[i].Scale;
            b->CustomData[i] = instances[i].CustomData;
            b->Flags[i] = instances[i].Flags;
            const uint32_t hid = static_cast<uint32_t>(i + 1);
            b->SlotToHandle[i] = hid;
            b->HandleToSlot[hid] = static_cast<uint32_t>(i);
        }
        ++b->Version;
        return true;
    }

    uint32_t InstancedMeshPool::GetInstanceCount(InstanceBatchHandle batch) const
    {
        const Batch* b = GetBatch(batch);
        return b ? static_cast<uint32_t>(b->Positions.size()) : 0u;
    }

    size_t InstancedMeshPool::BuildGpuPackets(InstanceBatchHandle batch, const glm::dvec3& cameraWorldPos,
                                              std::vector<GpuInstancePacket>& outPackets) const
    {
        outPackets.clear();
        const Batch* b = GetBatch(batch);
        if (!b || b->Positions.empty())
            return 0;

        outPackets.reserve(b->Positions.size());
        for (size_t i = 0; i < b->Positions.size(); ++i)
        {
            if ((b->Flags[i] & InstanceFlags::Visible) == 0)
                continue;

            const glm::vec3 relPos = glm::vec3(b->Positions[i] - cameraWorldPos);
            const glm::mat3 rot = glm::mat3_cast(b->Rotations[i]);
            const glm::vec3 s = b->Scales[i];

            GpuInstancePacket pkt;
            pkt.Row0 = glm::vec4(rot[0][0] * s.x, rot[1][0] * s.y, rot[2][0] * s.z, relPos.x);
            pkt.Row1 = glm::vec4(rot[0][1] * s.x, rot[1][1] * s.y, rot[2][1] * s.z, relPos.y);
            pkt.Row2 = glm::vec4(rot[0][2] * s.x, rot[1][2] * s.y, rot[2][2] * s.z, relPos.z);
            pkt.CustomData = b->CustomData[i];
            outPackets.push_back(pkt);
        }
        return outPackets.size();
    }
}
