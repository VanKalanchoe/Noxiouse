#pragma once
// The block preset's third primary-visibility candidate (docs/plans/Voxel_Plan_2026-11.md §1 Block-style worlds, VX2 part 2): the voxel world
// drawn as ordinary meshes. Each 32^3 part of every chunk is meshed by binary greedy meshing (Voxel/VoxelChunkMesher.h) on worker threads
// and becomes a memory StaticMesh -- one submesh per surface class (roughness, metallic, emission) with the voxels' base colours as vertex
// colours -- registered as mesh instances of the Voxel World entity. So the chunk meshes get everything a mesh has: the visibility
// buffer and its culling, shadow maps, ray tracing (BLAS per part), picking. Chosen with Renderer Settings > Voxel World > Voxel Primary
// Visibility > Chunk Meshes. Main thread, except the build.
//
// Edits (VX5 part 4) and streaming (VX6 part 3): the meshing state is kept (Voxel/VoxelMeshState, as the collision's). Edits and stream
// steps are queued (Voxel::VoxelMeshChanges) and taken together into a task -- the parts they can change and a snapshot of the chunks
// those need, made on the scene's thread -- that a worker meshes, applies to the state and turns into the changed parts' meshes; the
// scene's thread then replaces those parts' meshes and instances, a few a frame. One task at a time, in order: the same triangles as a
// full build. Part uploads as an asset load's: the ranges and staging taken on the scene's thread, the vertices packed into the staging
// by a job, the copies recorded and the meshes published when it is done -- the old mesh of a part drawn until its new one is there. An endless world's first build reads a snapshot too (the world keeps changing meanwhile). A Play session shares the
// editor's meshes until its first edit, then takes a copy (CloneForEditing) that shares the parts it has not changed, so Stop shows the
// editor's meshes again without a build.
//
// Level of detail (VX6 part 4): with Renderer Settings > Voxel World > LOD Distance (voxels) above 0, the chunks nearer than it are drawn
// at full detail (the meshing state holds only them: Voxel::ChunkFilter), the others as one coarse mesh per chunk -- 2^3-voxel cells
// up to twice the distance, 4^3 beyond (Voxel::MeshCoarseChunk) -- meshed by a second worker task. A chunk changes level as the camera
// moves (half a brick of hysteresis); the mesh it had stays drawn until the new one is on the GPU, so it never leaves a hole.

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Renderer/DataTypes.h"
#include "NoxCore/Voxel/VoxelMeshState.h"

#include <ankerl/unordered_dense.h>

#include <atomic>
#include <chrono>
#include <deque>
#include <future>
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
        VoxelChunkMeshes(); // (out of line: the upload batch is defined in the .cpp)
        ~VoxelChunkMeshes(); // waits for a build; parts no other copy shares are released (their instances stop drawing)
        VoxelChunkMeshes(const VoxelChunkMeshes&) = delete;
        VoxelChunkMeshes& operator=(const VoxelChunkMeshes&) = delete;

        // Each frame the scene updates its GPU scene (Scene::SyncGpuScene). wanted: the meshes drawn -- built for `world` when not yet
        // (a world of its own replaces the old meshes), a few parts uploaded and registered each frame, edited parts replaced; not
        // wanted: their instances removed (the meshes kept for the next switch; edits still followed). rebound: the renderer dropped
        // every instance (another scene rendered).
        // faces: which are meshed. All: Chunk Meshes draw the world. Glowing (VX11): Brick Boxes or Compute Rays draw it and rays meet it as
        // boxes (VoxelRayScene.h) -- only the faces of glowing voxels are meshed, in the ray tracing scene only: the light sampling picks its points on triangles. Chunks without a
        // glowing material take no part. Their levels switch where the boxes' do (at the end of the bricks' fade band, 1.25 LOD Distance).
        // Glass: with those two again, the glass voxels (VoxelMaterial::IsClear), which the bricks leave out: see-through meshes at full detail.
        enum class Faces : uint8_t { All, Glowing, Glass };
        // A glass surface's see-through settings (none for an opaque one; the falling pieces' sections use it too).
        static void ApplyGlass(MaterialData& material, const Voxel::VoxelMeshSurface& surface);
        void Sync(Renderer& renderer, const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, bool wanted, int32_t entityID, bool rebound,
                  Faces faces = Faces::All);

        // The world these meshes show was edited (Scene::OnVoxelWorldEdited: every edit path), or replaced by its editable copy with the
        // same voxels before the edit (`world`: the scene's world now). The parts it changed are meshed again at the next Sync.
        void OnWorldEdited(const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, const glm::ivec3& editMin, const glm::ivec3& editMax,
                           const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks);
        // An endless world streamed (Scene::UpdateVoxelStreaming): the chunks put in and taken out; their parts and their neighbours' are
        // meshed again on a worker.
        void OnWorldStreamed(const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, const std::vector<glm::ivec3>& loaded,
                             const std::vector<glm::ivec3>& unloaded);
        // The scene's editable copy of the world these meshes show (VoxelSceneWorld::CloneForEditing: the same voxels) replaces it: the
        // meshes are the copy's (no build).
        void AdoptWorld(const std::shared_ptr<const Voxel::VoxelSceneWorld>& world);
        // Before the world is edited: a build still reading it finishes first (a build from a snapshot -- an endless world's -- reads no
        // world: not waited for).
        void WaitForBuild();
        // A copy for a scene that edits a world these meshes were shared with (a Play session's first edit): the parts are shared until
        // replaced, the drawn instances move to the copy (this one registers its own again when its scene is drawn: `rebound`).
        // Null while the first build has not finished (the copy then builds its own). The uploads in flight are published first (renderer:
        // the scene's; null: dropped -- a headless scene draws nothing).
        std::shared_ptr<VoxelChunkMeshes> CloneForEditing(Renderer* renderer);

        struct Stats
        {
            bool Building = false;
            uint32_t Parts = 0;     // parts with faces
            uint32_t Uploaded = 0;  // of them on the GPU
            uint64_t Quads = 0;
            uint64_t Triangles = 0;
            double BuildMs = 0.0;   // meshing + clusters, all worker threads
            bool Drawn = false;     // every part uploaded and registered
            uint64_t PartsRemeshed = 0; // by edits and streaming so far
            double LastEditMs = 0.0;    // the last task's meshing on the worker
            uint32_t CoarseChunks = 0;  // chunks drawn coarse (level of detail)
        };
        Stats GetStats() const;

    private:
        // One part's uploaded mesh: freed when no copy holds it any more.
        struct PartMesh
        {
            Ref<StaticMesh> Mesh;
            AssetHandle Handle = 0;
            uint32_t Quads = 0;
            uint64_t Triangles = 0;
            ~PartMesh();
        };
        struct PartGeometry
        {
            Voxel::VoxelPart Part;     // (a coarse chunk: its chunk, index 0)
            uint64_t Key = 0;          // PartKey, or CoarseKey for a coarse chunk
            int Level = 0;             // 0: a full-detail part; 1, 2: a coarse chunk
            double Distance = 0.0; // from the origin (the upload order)
            uint32_t Quads = 0;
            uint64_t Triangles = 0;
            std::vector<MeshData> Submeshes;
            std::vector<MaterialData> Materials;
        };
        struct Slot
        {
            std::shared_ptr<PartMesh> Mesh;
            std::vector<uint32_t> Instances; // registered with the renderer (empty: not drawn)
        };
        // A worker's task done: the parts that left with their chunks, the changed parts' new geometry (none: the part has no faces now).
        struct TaskResult
        {
            std::vector<Voxel::VoxelPart> Removed;
            std::vector<PartGeometry> Geometry;
            size_t Parts = 0;
            uint64_t Serial = 0;
            double Milliseconds = 0.0;
            double MeshingMs = 0.0; // of it: the parts' rectangles (greedy meshing + the state); the rest is their meshes (clusters)
        };

        using TexturePaths = ankerl::unordered_dense::map<uint64_t, std::string>;
        static PartGeometry MeshPart(const Voxel::VoxelMeshState& state, const Voxel::VoxelSceneWorld& world, const Voxel::VoxelPart& part,
                                     const TexturePaths* textures, Faces faces);
        // A chunk's coarse mesh at `level` (1, 2), watertight within itself (its own corner set).
        static PartGeometry MeshCoarse(const Voxel::VoxelSceneWorld& world, const glm::ivec3& chunk, const Voxel::VoxelChunk& data, int level,
                                       const TexturePaths* textures, Faces faces);
        // The renderer's submeshes for a mesh (one per surface class), with clusters.
        static void FillGeometry(PartGeometry& geometry, const Voxel::VoxelPartMesh& mesh, const glm::dvec3& corner, const TexturePaths* textures,
                                 Faces faces);
        // Whether a chunk takes part: every one, or with m_Faces those whose palette has a glowing or a glass material.
        bool TakesPart(const Voxel::VoxelChunk* chunk) const;
        void Release(Renderer* renderer);
        // `fine`: the chunks drawn at full detail (null: all); `coarse`: the others with their level.
        void Build(std::shared_ptr<const Voxel::VoxelSceneWorld> world, std::shared_ptr<const Voxel::VoxelWorld> snapshot,
                   std::shared_ptr<const ankerl::unordered_dense::set<uint64_t>> fine, std::vector<std::pair<glm::ivec3, int>> coarse);
        void RemoveInstances(Renderer& renderer);
        // The task in flight finished (waits for it): its result into the parts waiting to be replaced.
        void TakeTaskResult();
        void LaunchTask();
        // Parts that left removed, the uploads in flight published when written, the next parts' uploads begun.
        void ReplaceParts(Renderer& renderer);
        struct UploadBatch;
        void BeginUploads(Renderer& renderer);
        void FinishUploads(Renderer& renderer, bool wait);
        void DropUploads(); // (waits for the jobs)
        // Slot keys: a full-detail part's, a coarse chunk's (the top bit tells them apart).
        static constexpr uint64_t CoarseBit = 1ull << 63;
        static uint64_t PartKey(const Voxel::VoxelPart& part) { return (Voxel::ChunkKey(part.Chunk) * 8u + static_cast<uint64_t>(part.Index)) & ~CoarseBit; }
        static uint64_t CoarseKey(const glm::ivec3& chunk) { return (Voxel::ChunkKey(chunk) * 8u) | CoarseBit; }

        // Level of detail (scene thread).
        int DesiredLevel(const glm::ivec3& chunk, int current) const; // -1 current: a chunk not placed yet
        void UpdateLevels(); // every chunk's level for the camera now: the changes queued
        void ChunkLoaded(const glm::ivec3& chunk);   // streamed in (or loaded by an edit)
        void ChunkUnloaded(const glm::ivec3& chunk); // streamed out
        void RemoveCoarse(uint64_t chunkKey, const glm::ivec3& chunk); // its coarse mesh goes (now)
        void ReleaseHeld(uint64_t chunkKey);         // its full-detail parts kept for a coarse mesh go (now)
        void UpdateRetirements();                    // coarse meshes whose full-detail parts are all drawn now go
        void LaunchCoarseTask();
        void TakeCoarseResult();
        // The build's meshes not uploaded yet whose part or chunk has newer geometry waiting, or left: skipped (uploaded after the newer
        // one, they would replace it).
        void DropStaleBuilt();

        std::shared_ptr<const Voxel::VoxelSceneWorld> m_World;
        // The block textures' asset paths (texture handle -> registry path; the meshes' materials name them as an imported mesh's do), read
        // from the asset registry on the main thread when the build starts -- the workers read this copy.
        std::shared_ptr<const TexturePaths> m_TexturePaths;
        std::thread m_Thread;
        std::atomic<bool> m_Ready{ false };
        std::atomic<bool> m_Cancel{ false };
        std::unique_ptr<Voxel::VoxelMeshState> m_State; // the build's (read once m_Ready)
        std::vector<PartGeometry> m_Built;              // the build's output, uploaded a few a frame
        size_t m_NextUpload = 0;
        double m_BuildMs = 0.0;

        ankerl::unordered_dense::map<uint64_t, Slot> m_Slots;   // part key -> its mesh and instances
        Voxel::VoxelMeshChanges m_Changes;                      // edits and stream steps not yet in a task
        std::future<TaskResult> m_Task;                         // the task in flight (it alone touches m_State meanwhile)
        ankerl::unordered_dense::map<uint64_t, PartGeometry> m_Replace; // parts whose new geometry waits (a few replaced a frame)
        ankerl::unordered_dense::set<uint64_t> m_Remove;        // parts that left with their chunks (removed at once)
        std::deque<std::unique_ptr<UploadBatch>> m_Uploads;     // batches whose vertices jobs pack (published in order, a few in flight)

        // Level of detail (VX6 part 4).
        struct ChunkLevel
        {
            glm::ivec3 Chunk{ 0 };
            int Level = 0; // drawn at: 0 full detail, 1 or 2 coarse
        };
        ankerl::unordered_dense::map<uint64_t, ChunkLevel> m_Levels; // chunk key -> the level it is drawn at (every loaded chunk)
        Voxel::ChunkFilter m_FineFilter;                        // the meshing state's chunks: those at level 0
        float m_LodVoxels = 0.0f;                               // Renderer Settings' LOD Distance (voxels); 0: off
        Faces m_Faces = Faces::All;                             // (Sync; the glowing ones are registered ray traced only)
        // A replaced part's old mesh while its new one waits for its BLAS (VX7): kept in the ray tracing scene (ray traced only, if it
        // was drawn) so the rays never miss the part; removed once the new mesh is traced.
        struct Fading
        {
            uint64_t Key = 0;
            std::shared_ptr<PartMesh> Old;
            std::vector<uint32_t> Instances;
            std::shared_ptr<PartMesh> New; // (null: the part has no faces now)
        };
        std::vector<Fading> m_Fading;
        void UpdateFading(Renderer& renderer, bool all); // all: every old mesh goes now
        glm::dvec3 m_Eye{ 0.0 };                                // the camera, in voxels
        glm::dvec3 m_LevelsEye{ 1.0e30 };                       // where the levels were last placed from
        float m_LevelsLod = -1.0f;
        ankerl::unordered_dense::set<uint64_t> m_CoarseQueue;   // chunk keys whose coarse mesh is to be made (at their level)
        struct CoarseResult
        {
            std::vector<PartGeometry> Geometry;
            double Milliseconds = 0.0;
        };
        std::future<CoarseResult> m_CoarseTask;
        double m_LastCoarseMs = 0.0;
        // Going coarse: the chunk's full-detail parts the state removed, kept drawn until its coarse mesh is (chunk key -> part keys).
        ankerl::unordered_dense::set<uint64_t> m_ToCoarse;
        ankerl::unordered_dense::map<uint64_t, std::vector<uint64_t>> m_Held;
        // Going to full detail: the coarse mesh stays until the task that puts the chunk into the state is taken and its parts are drawn.
        struct Retire
        {
            glm::ivec3 Chunk{ 0 };
            uint64_t Task = 0; // that task's serial (0: not taken yet)
            bool Taken = false;
        };
        ankerl::unordered_dense::map<uint64_t, Retire> m_Retire;
        uint64_t m_TaskSerial = 0;
        bool m_SnapshotBuild = false;                           // the build reads a snapshot: changes are queued from its start
        // The scene thread's cost (logged when a frame's is high: what to look at).
        double m_FrameTakeMs = 0.0, m_FrameReplaceMs = 0.0;
        size_t m_FrameSnapshotChunks = 0, m_FrameReplacedParts = 0;
        uint64_t m_FrameReplacedTriangles = 0;
        std::chrono::steady_clock::time_point m_LastSlowLog{};
        int32_t m_EntityID = -1;
        uint64_t m_PartsRemeshed = 0;
        double m_LastEditMs = 0.0;
        double m_LastMeshingMs = 0.0;
        size_t m_LastTaskParts = 0;
    };
}
