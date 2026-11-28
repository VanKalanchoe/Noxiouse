#pragma once
// The block preset's third primary-visibility candidate (docs/Voxel_Plan_2026-11.md §1 Block-style worlds, VX2 part 2): the voxel world
// drawn as ordinary meshes. Each 32^3 part of every chunk is meshed by binary greedy meshing (Voxel/VoxelChunkMesher.h) on worker threads
// and becomes a memory StaticMesh -- one submesh per surface class (roughness, metallic, emission) with the voxels' base colours as vertex
// colours -- registered as mesh instances of the Voxel World entity. So the chunk meshes get everything a mesh has: the visibility
// buffer and its culling, shadow maps, ray tracing (BLAS per part), picking. Chosen with Renderer Settings > Voxel World > Voxel Primary
// Visibility > Chunk Meshes. Main thread, except the build.

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Renderer/DataTypes.h"

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace Nox
{
    class Renderer;
    class StaticMesh;
    namespace Voxel { class VoxelSceneWorld; }

    class VoxelChunkMeshes
    {
    public:
        VoxelChunkMeshes() = default;
        ~VoxelChunkMeshes(); // waits for a build; the meshes' geometry is released (their instances stop drawing)
        VoxelChunkMeshes(const VoxelChunkMeshes&) = delete;
        VoxelChunkMeshes& operator=(const VoxelChunkMeshes&) = delete;

        // Each frame the scene updates its GPU scene (Scene::SyncGpuScene). wanted: the meshes drawn -- built for `world` when not yet
        // (a world of its own replaces the old meshes), a few parts uploaded and registered each frame; not wanted: their instances
        // removed (the meshes kept for the next switch). rebound: the renderer dropped every instance (another scene rendered).
        void Sync(Renderer& renderer, const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, bool wanted, int32_t entityID, bool rebound);

        struct Stats
        {
            bool Building = false;
            uint32_t Parts = 0;     // parts with faces
            uint32_t Uploaded = 0;  // of them on the GPU
            uint64_t Quads = 0;
            uint64_t Triangles = 0;
            double BuildMs = 0.0;   // meshing + clusters, all worker threads
            bool Drawn = false;     // every part uploaded and registered
        };
        Stats GetStats() const;

    private:
        struct PartGeometry
        {
            glm::dvec3 Corner{ 0.0 }; // the instance's translation, world units (the shared anchor)
            glm::dvec3 Center{ 0.0 }; // the part's corner, for the upload order
            uint32_t Quads = 0;
            uint64_t Triangles = 0;
            std::vector<MeshData> Submeshes;
            std::vector<MaterialData> Materials;
        };

        void Release(Renderer* renderer);
        void Build(std::shared_ptr<const Voxel::VoxelSceneWorld> world);

        std::shared_ptr<const Voxel::VoxelSceneWorld> m_World;
        std::thread m_Thread;
        std::atomic<bool> m_Ready{ false };
        std::atomic<bool> m_Cancel{ false };
        std::vector<PartGeometry> m_Parts; // the build's output (read once m_Ready)
        double m_BuildMs = 0.0;
        uint64_t m_Quads = 0;
        uint64_t m_Triangles = 0;

        std::vector<Ref<StaticMesh>> m_Meshes; // uploaded parts, in m_Parts order
        std::vector<AssetHandle> m_Handles;
        size_t m_Registered = 0;               // meshes whose instances are registered
        std::vector<uint32_t> m_Instances;
        int32_t m_EntityID = -1;
    };
}
