#pragma once
// The land beyond an endless voxel world's View Distance as meshes (docs/plans/Voxel_Plan_2026-11.md, VX10; Voxel/VoxelFarLand.h says which
// tiles and what is in them): worker threads make the tiles, a few a frame go to the GPU, each is a memory StaticMesh registered as an
// instance of the Voxel World entity -- so it is culled, lit and fogged as every mesh. A tile stays drawn until everything that replaces
// it is on the GPU -- and, while the scene is ray traced, in a BLAS of its own: the rays see the same land. It redraws no cached shadow map or
// light probe (GpuScene's Distant instances).
// Main thread, except the workers' jobs. The editor's scene and the Play session started from it share one.

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Renderer/DataTypes.h"
#include "NoxCore/Voxel/VoxelFarLand.h"

#include <ankerl/unordered_dense.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace Nox
{
    class Renderer;
    class StaticMesh;
    namespace Voxel
    {
        class VoxelSceneWorld;
        class VoxelWorkers;
    }

    class VoxelFarLandMeshes
    {
    public:
        VoxelFarLandMeshes(); // (out of line: Tile is defined in the .cpp)
        ~VoxelFarLandMeshes();
        VoxelFarLandMeshes(const VoxelFarLandMeshes&) = delete;
        VoxelFarLandMeshes& operator=(const VoxelFarLandMeshes&) = delete;

        // Each frame the scene updates its GPU scene (Scene::SyncGpuScene). `farDistance`: metres (0, or no endless world: none is drawn
        // and nothing is kept). `rebound`: the renderer dropped every instance (another scene rendered). `rayTraced`: the tiles are in
        // the ray tracing scene too; a change makes every tile again, the old ones drawn until then (so no memory is held for rays nobody
        // traces).
        void Sync(Renderer& renderer, const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, float farDistance, int32_t entityID, bool rebound, bool rayTraced);

        struct Stats
        {
            uint32_t Tiles = 0;   // drawn
            uint32_t Waiting = 0; // wanted, not drawn yet
            uint64_t Triangles = 0;
        };
        Stats GetStats() const;

    private:
        struct Tile;
        struct Shared; // what the jobs and this share
        struct Writing;

        void Release(Renderer* renderer);
        void RemoveInstances(Renderer& renderer);
        void UpdateWanted(const Voxel::VoxelSceneWorld& world);
        void StartJobs(const std::shared_ptr<const Voxel::VoxelSceneWorld>& world);
        void Upload(Renderer& renderer);
        void Publish(Renderer& renderer, Writing& writing);
        void Show(Renderer& renderer);

        std::shared_ptr<const Voxel::VoxelGenerator> m_Generator; // the land these tiles show
        Voxel::VoxelFarLayout m_Layout;
        ankerl::unordered_dense::set<uint64_t> m_Split;
        std::vector<Voxel::VoxelFarTile> m_Wanted;
        ankerl::unordered_dense::map<uint64_t, std::unique_ptr<Tile>> m_Tiles;
        std::shared_ptr<Shared> m_Shared;
        std::vector<std::shared_ptr<Writing>> m_Writes;
        std::unique_ptr<Voxel::VoxelWorkers> m_Workers;
        glm::dvec2 m_Eye{ 0.0 };                 // world voxels
        glm::dvec2 m_WantedEye{ 1.0e30 };
        uint64_t m_WantedColumns = ~0ull;        // VoxelSceneWorld::ColumnsRevision they were chosen at
        int32_t m_EntityID = -1;
        bool m_RayTraced = false;
    };
}
