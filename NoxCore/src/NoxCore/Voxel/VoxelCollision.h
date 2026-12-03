#pragma once
// The voxel world's collision (docs/Voxel_Plan_2026-11.md §7, VX4): per chunk a static triangle mesh from the binary greedy mesher -- the
// same watertight triangles as the chunk meshes (corners of neighbouring rectangles inserted on every edge: no T-junction gaps for a
// character's foot or a ray), welded, each triangle with its voxel material (a hit's surface: footsteps). Built on worker threads once
// the world is ready; Scene hands the chunks to the physics scene as static bodies (IPhysics3DScene::SetVoxelChunkCollider) while Play or
// Simulate runs. Edits (VX5) will rebuild the chunks they touch.

#include "VoxelTypes.h"

#include <glm/glm.hpp>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace Nox::Voxel
{
    class VoxelSceneWorld;
    class VoxelWorld;

    class VoxelCollision
    {
    public:
        struct Chunk
        {
            glm::ivec3 Coord{ 0 };
            glm::dvec3 Origin{ 0.0 };           // the chunk's corner, world units (the body stands here)
            std::vector<glm::vec3> Positions;   // world units relative to Origin
            std::vector<uint32_t> Indices;      // counter-clockwise from outside the solid
            std::vector<MaterialId> Materials;  // one per triangle
        };

        explicit VoxelCollision(std::shared_ptr<const VoxelSceneWorld> world); // starts building
        ~VoxelCollision();                                                     // stops and waits
        VoxelCollision(const VoxelCollision&) = delete;
        VoxelCollision& operator=(const VoxelCollision&) = delete;

        const VoxelSceneWorld* World() const { return m_World.get(); }
        bool IsReady() const { return m_Ready.load(std::memory_order_acquire); }
        // Once IsReady.
        const std::vector<Chunk>& Chunks() const { return m_Chunks; }
        uint64_t Triangles() const { return m_Triangles; }
        double BuildMilliseconds() const { return m_BuildMs; }

        // The build itself (also what the offline tests call, on the calling thread): a scene's world, or any loaded world with its
        // voxel size in world units.
        static std::vector<Chunk> Build(const VoxelSceneWorld& world, const std::atomic<bool>* cancel = nullptr);
        static std::vector<Chunk> Build(const VoxelWorld& voxels, float voxelSizeWorldUnits, const std::atomic<bool>* cancel = nullptr);

    private:
        std::shared_ptr<const VoxelSceneWorld> m_World;
        std::vector<Chunk> m_Chunks;
        uint64_t m_Triangles = 0;
        double m_BuildMs = 0.0;
        std::atomic<bool> m_Ready{ false };
        std::atomic<bool> m_Cancel{ false };
        std::thread m_Thread;
    };
}
