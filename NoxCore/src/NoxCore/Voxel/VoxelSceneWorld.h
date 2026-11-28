#pragma once
// A scene's voxel world (docs/Voxel_Plan_2026-11.md §5, VX2): what a Voxel World component describes -- generated terrain in a region
// around the world origin, a MagicaVoxel model stamped into it -- built on a worker thread (generation, stamping, packing for the GPU),
// then handed to the renderer whole. One build per description: a changed description starts a new build, the old world stays drawn
// until the new one is ready. Streaming by distance replaces the fixed region in VX6, edits arrive in VX5.

#include "VoxelGpuData.h"
#include "VoxelMaterialTable.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

namespace Nox::Voxel
{
    struct VoxelSceneWorldDesc
    {
        float VoxelSize = 0.1f;         // metres
        int32_t Seed = 1337;
        bool Terrain = true;            // the default terrain generator (MakeDefaultTerrain); off: an empty world (only the stamp)
        int32_t RegionRadius = 4;       // chunks: x and z in [-radius, radius - 1]
        std::filesystem::path StampFile; // a .vox (absolute); empty: none
        glm::ivec3 StampPosition{ 0 };  // world voxels: the model's bottom centre
        bool StampOnTerrain = true;     // StampPosition.y is added to the terrain's surface height below the model's centre
        bool operator==(const VoxelSceneWorldDesc&) const = default;
    };

    class VoxelSceneWorld
    {
    public:
        explicit VoxelSceneWorld(const VoxelSceneWorldDesc& desc); // starts the build
        ~VoxelSceneWorld();                                         // waits for it
        VoxelSceneWorld(const VoxelSceneWorld&) = delete;
        VoxelSceneWorld& operator=(const VoxelSceneWorld&) = delete;

        const VoxelSceneWorldDesc& Desc() const { return m_Desc; }
        // The build finished (any thread). Everything below is read-only and valid from then on.
        bool IsReady() const { return m_Ready.load(std::memory_order_acquire); }

        // What went wrong without stopping the build (an unreadable stamp file); empty when nothing did.
        const std::string& Warning() const { return m_Warning; }
        // Every buffer the GPU reads, assembled (chunk slots in the order the renderer uploads them).
        const Gpu::PackedWorld& Packed() const { return m_Packed; }
        const std::vector<Gpu::Material>& Materials() const { return m_Materials; }
        const VoxelWorld* World() const { return m_World.get(); }
        const VoxelMaterialTable& MaterialTable() const { return m_Table; }
        double BuildMilliseconds() const { return m_BuildMs; }
        uint64_t StampedVoxels() const { return m_StampedVoxels; }

    private:
        void Build();

        VoxelSceneWorldDesc m_Desc;
        std::unique_ptr<VoxelWorld> m_World;
        VoxelMaterialTable m_Table;
        Gpu::PackedWorld m_Packed;
        std::vector<Gpu::Material> m_Materials;
        std::string m_Warning;
        double m_BuildMs = 0.0;
        uint64_t m_StampedVoxels = 0;
        std::atomic<bool> m_Ready{ false };
        std::thread m_Thread;
    };
}
