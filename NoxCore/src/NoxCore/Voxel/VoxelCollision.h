#pragma once
// The voxel world's collision (docs/plans/Voxel_Plan_2026-11.md §7, VX4): per chunk a static triangle mesh from the binary greedy mesher -- the
// same watertight triangles as the chunk meshes (corners of neighbouring rectangles inserted on every edge: no T-junction gaps for a
// character's foot or a ray), welded, each triangle with its voxel material (a hit's surface: footsteps). Built on worker threads once
// the world is ready; Scene hands the chunks to the physics scene as static bodies (IPhysics3DScene::SetVoxelChunkCollider) while Play or
// Simulate runs. Edits (VX5): Update rebuilds only what an edit changed -- the parts within a voxel of it meshed again, and the chunks
// whose triangles that changes (its own, and a neighbour when a rectangle corner on their shared boundary came or went: the neighbour's
// edges split there too) -- from the rectangles and corner set kept from the build, so the result is the same as a full build.

#include "VoxelChunkMesher.h"
#include "VoxelMeshState.h"
#include "VoxelTypes.h"

#include <ankerl/unordered_dense.h>
#include <glm/glm.hpp>

#include <array>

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
        // Some chunks only (VX6, an endless world: those near the players), built on a worker thread from `snapshot` -- a copy of those
        // chunks and a ring around them (the ring's own triangles left out: its outer faces met missing chunks) -- so the scene world can
        // stream and be edited meanwhile, on `threads` threads (0: all); `world` is the scene world they came from (Update meshes it).
        VoxelCollision(std::shared_ptr<const VoxelSceneWorld> world, std::unique_ptr<VoxelWorld> snapshot, std::vector<glm::ivec3> keep, uint32_t threads,
                       float voxelSizeWorldUnits);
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

        // ---- Edits (VX5; the world's thread, once ready) ----
        // A ready copy for another world with the same voxels (VoxelSceneWorld::CloneForEditing): the same chunks and meshing state.
        std::shared_ptr<VoxelCollision> CloneFor(std::shared_ptr<const VoxelSceneWorld> world) const;
        // After an edit of `voxels` (the world this collision was built from, edited): the voxels in [editMin, editMax] changed, in
        // `changedChunks`, and `loadedChunks` are new. Returns the chunks whose triangles changed, new (an empty one: none left) --
        // what goes to the physics scene (IPhysics3DScene::SetVoxelColliders); Chunks() holds them too.
        std::vector<Chunk> Update(const VoxelWorld& voxels, const glm::ivec3& editMin, const glm::ivec3& editMax,
                                  const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks);

        // The build with its meshing state kept (what Update needs; the chunk meshes keep their own, VoxelMeshState).
        static std::vector<Chunk> Build(const VoxelWorld& voxels, float voxelSizeWorldUnits, const std::atomic<bool>* cancel, VoxelMeshState* state, uint32_t threads = 0);
        // One chunk's triangles from a meshing state (a full build's and Update's: the same result).
        static Chunk BuildChunk(const VoxelMeshState& state, const glm::ivec3& chunk, float voxelSizeWorldUnits);

    private:
        struct CloneTag {};
    public:
        VoxelCollision(CloneTag, const VoxelCollision& source, std::shared_ptr<const VoxelSceneWorld> world); // (CloneFor's)
    private:
        void IndexChunks();
        std::shared_ptr<const VoxelSceneWorld> m_World;
        std::vector<Chunk> m_Chunks;
        ankerl::unordered_dense::map<uint64_t, uint32_t> m_ChunkIndex; // chunk key -> index in m_Chunks
        std::unique_ptr<VoxelMeshState> m_State;
        std::unique_ptr<VoxelWorld> m_Snapshot; // (a partial build's input, freed once built)
        float m_VoxelSize = 1.0f;
        uint64_t m_Triangles = 0;
        double m_BuildMs = 0.0;
        std::atomic<bool> m_Ready{ false };
        std::atomic<bool> m_Cancel{ false };
        std::thread m_Thread;
    };
}
