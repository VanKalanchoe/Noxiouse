#include "NoxCore/Scene/InstanceBatches.h"

#include "NoxCore/Renderer/Renderer.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>

namespace Nox
{
    namespace
    {
        // New copies registered per frame over all batches: a batch of 100k copies appears over a few frames instead of stalling one
        // (the scene spreads new mesh entities the same way).
        constexpr uint32_t RegistrationsPerFrame = 16384;

        glm::dmat4 CopyMatrix(const glm::dvec3& position, const glm::vec3& rotation, const glm::vec3& scale)
        {
            // As TransformComponent::GetTransform: translate * rotate (quaternion of the Euler angles) * scale.
            const glm::mat4 turn = glm::mat4_cast(glm::quat(rotation));
            return glm::translate(glm::dmat4(1.0), position) * glm::dmat4(turn) * glm::scale(glm::dmat4(1.0), glm::dvec3(scale));
        }
    }

    uint32_t InstanceBatches::Create(const MeshComponent& mesh, const MaterialComponent* material, const glm::vec3& scale, int32_t ownerEntityID)
    {
        if (mesh.Mesh == 0)
            return 0;
        const uint32_t id = m_NextBatch++;
        Batch& batch = m_Batches[id];
        batch.Mesh.Mesh = mesh.Mesh;
        batch.Mesh.SubmeshIndex = mesh.SubmeshIndex;
        batch.Mesh.SubmeshCount = mesh.SubmeshCount;
        if (material)
        {
            // The slots' materials only: per-entity parameters would give every batch a material record of its own.
            batch.Material.MaterialAssets = material->MaterialAssets;
            batch.HasMaterial = true;
        }
        batch.Scale = scale;
        batch.Owner = ownerEntityID;
        return id;
    }

    void InstanceBatches::Destroy(Renderer* renderer, uint32_t id)
    {
        auto found = m_Batches.find(id);
        if (found == m_Batches.end())
            return;
        if (renderer)
            RemoveInstances(*renderer, found->second);
        m_Batches.erase(found);
    }

    bool InstanceBatches::SetTransforms(uint32_t id, std::span<const glm::dvec3> positions, std::span<const glm::vec3> rotations)
    {
        auto found = m_Batches.find(id);
        if (found == m_Batches.end())
            return false;
        Batch& batch = found->second;
        const bool turned = rotations.size() >= positions.size();
        const size_t kept = std::min(batch.Transforms.size(), positions.size());
        batch.Transforms.resize(positions.size());
        // Only the copies that moved go to the renderer (Sync): a copy set where it already is costs a compare, not a GPU scene
        // update, so a batch whose copies mostly stand still (backed-up belts) is cheap.
        for (size_t i = 0; i < positions.size(); ++i)
        {
            const glm::dmat4 matrix = CopyMatrix(positions[i], turned ? rotations[i] : glm::vec3(0.0f), batch.Scale);
            if (i < kept && batch.Transforms[i] == matrix)
                continue;
            batch.Transforms[i] = matrix;
            if (i < batch.Registered)
                batch.Moved.push_back(static_cast<uint32_t>(i));
        }
        return true;
    }

    uint32_t InstanceBatches::GetCount(uint32_t id) const
    {
        auto found = m_Batches.find(id);
        return found != m_Batches.end() ? static_cast<uint32_t>(found->second.Transforms.size()) : 0;
    }

    void InstanceBatches::RemoveInstances(Renderer& renderer, Batch& batch)
    {
        renderer.RemoveMeshInstances(batch.Instances);
        batch.Instances.clear();
        batch.Registered = 0;
    }

    void InstanceBatches::Sync(Renderer& renderer, bool rebound, std::span<const int32_t> invalidated, std::vector<AssetHandle>& missingAssets)
    {
        uint32_t budget = RegistrationsPerFrame;
        std::vector<uint32_t> added;
        for (auto& [id, batch] : m_Batches)
        {
            // Every instance of the scene is gone (another scene drew), or the mesh was unloaded under them: register again.
            const bool lost = rebound || std::find(invalidated.begin(), invalidated.end(), batch.Owner) != invalidated.end();
            if (lost)
            {
                if (!rebound)
                    renderer.RemoveMeshInstances(batch.Instances);
                batch.Instances.clear();
                batch.Registered = 0;
                batch.Moved.clear();
            }

            const uint32_t wanted = static_cast<uint32_t>(batch.Transforms.size());

            // Fewer copies: the last ones go.
            if (batch.Registered > wanted)
            {
                const size_t keep = static_cast<size_t>(wanted) * batch.InstancesPerCopy;
                renderer.RemoveMeshInstances(std::span<const uint32_t>(batch.Instances).subspan(keep));
                batch.Instances.resize(keep);
                batch.Registered = wanted;
            }

            // The copies with instances that moved since the last frame follow their transforms.
            if (batch.InstancesPerCopy > 0)
            {
                const std::span<const uint32_t> instances(batch.Instances);
                for (uint32_t copy : batch.Moved)
                {
                    if (copy < batch.Registered)
                        renderer.SetMeshInstancesTransform(instances.subspan(static_cast<size_t>(copy) * batch.InstancesPerCopy, batch.InstancesPerCopy),
                                                           batch.Transforms[copy]);
                }
            }
            batch.Moved.clear();

            // More copies: registered within the frame's budget (at their current transform), the rest next frame.
            while (batch.Registered < wanted && budget > 0)
            {
                added.clear();
                const bool complete = renderer.AddMeshInstances(batch.Transforms[batch.Registered], batch.Mesh, batch.HasMaterial ? &batch.Material : nullptr,
                                                                batch.Owner, added, missingAssets);
                if (!complete || added.empty())
                {
                    // The mesh or a material is not loaded yet (requested through missingAssets), or the mesh draws nothing: no half copies.
                    renderer.RemoveMeshInstances(added);
                    break;
                }
                if (batch.InstancesPerCopy == 0)
                    batch.InstancesPerCopy = static_cast<uint32_t>(added.size());
                if (added.size() != batch.InstancesPerCopy)
                {
                    renderer.RemoveMeshInstances(added); // (the mesh changed its submeshes while loading: start over next frame)
                    RemoveInstances(renderer, batch);
                    batch.InstancesPerCopy = 0;
                    break;
                }
                batch.Instances.insert(batch.Instances.end(), added.begin(), added.end());
                ++batch.Registered;
                --budget;
            }
        }
    }

    void InstanceBatches::CollectAssetReferences(std::unordered_set<AssetHandle>& outHandles) const
    {
        for (const auto& [id, batch] : m_Batches)
        {
            outHandles.insert(batch.Mesh.Mesh);
            outHandles.insert(batch.Material.MaterialAssets.begin(), batch.Material.MaterialAssets.end());
        }
    }

    InstanceBatches::Stats InstanceBatches::GetStats() const
    {
        Stats stats;
        stats.Batches = static_cast<uint32_t>(m_Batches.size());
        for (const auto& [id, batch] : m_Batches)
        {
            stats.Copies += static_cast<uint32_t>(batch.Transforms.size());
            stats.Registered += batch.Registered;
        }
        return stats;
    }
}
