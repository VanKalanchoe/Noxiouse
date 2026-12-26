#pragma once
// Instance batches (GS4 part 2, docs/plans/Generic_Simulation_And_World_Systems_Plan_2026-12.md): many copies of one mesh drawn without an entity
// each -- Unreal's Instanced Static Mesh, Unity's Graphics.RenderMeshInstanced, Godot's MultiMesh. A script makes a batch from a template
// entity (its mesh, its materials and its scale) and hands it all transforms in one call per frame (C# Nox.InstanceBatch); the copies
// are ordinary GPU scene instances, so they get the visibility buffer and its culling, shadows, ray tracing and picking like any mesh
// (picking selects the batch's owner entity). Nothing is serialized: a batch lives until its script disposes of it or Play stops.
//
// Main thread only. The scene registers the copies with the renderer in SyncGpuScene (Sync below): new copies a budget a frame,
// transforms of the copies that exist every frame they were set.

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Scene/Components.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Nox
{
    class Renderer;

    class InstanceBatches
    {
    public:
        // A batch of copies of the template's mesh (MeshComponent) with its material overrides (MaterialComponent, may be null) and its
        // scale. ownerEntityID: what picking a copy selects (the entity of the script that made it). 0 when the template has no mesh.
        uint32_t Create(const MeshComponent& mesh, const MaterialComponent* material, const glm::vec3& scale, int32_t ownerEntityID);
        void Destroy(Renderer* renderer, uint32_t batch);
        bool Exists(uint32_t batch) const { return m_Batches.contains(batch); }

        // The copies from now on: one per position, turned by the Euler angles in radians (as a Transform's Rotation) beside it
        // (rotations may be empty: not turned). Fewer than before removes the rest, more adds copies. Only copies whose transform
        // changed reach the renderer.
        bool SetTransforms(uint32_t batch, std::span<const glm::dvec3> positions, std::span<const glm::vec3> rotations);
        uint32_t GetCount(uint32_t batch) const;

        // Scene::SyncGpuScene, every frame. rebound: another scene drew last, every instance is gone. invalidated: entity ids whose
        // mesh was unloaded under their instances (a batch with that owner registers again). Assets not loaded yet go to
        // missingAssets (requested by the scene), and the batch tries again next frame.
        void Sync(Renderer& renderer, bool rebound, std::span<const int32_t> invalidated, std::vector<AssetHandle>& missingAssets);

        // The meshes and materials the batches draw with: in use, although no entity names them (Scene::CollectAssetReferences).
        void CollectAssetReferences(std::unordered_set<AssetHandle>& outHandles) const;

        struct Stats
        {
            uint32_t Batches = 0;
            uint32_t Copies = 0;       // transforms handed in
            uint32_t Registered = 0;   // copies with GPU instances
        };
        Stats GetStats() const;

    private:
        struct Batch
        {
            MeshComponent Mesh;
            MaterialComponent Material;
            bool HasMaterial = false;
            glm::vec3 Scale{ 1.0f };
            int32_t Owner = -1;
            std::vector<glm::dmat4> Transforms;       // what the script set
            std::vector<uint32_t> Instances;          // GPU instances: InstancesPerCopy per registered copy, in copy order
            uint32_t InstancesPerCopy = 0;            // the mesh's drawn submeshes (known once the first copy is registered)
            uint32_t Registered = 0;                  // copies with instances
            std::vector<uint32_t> Moved;              // registered copies whose transform changed since the last Sync
        };

        void RemoveInstances(Renderer& renderer, Batch& batch);

        std::unordered_map<uint32_t, Batch> m_Batches;
        uint32_t m_NextBatch = 1;
    };
}
