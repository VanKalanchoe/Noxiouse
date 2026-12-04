#pragma once
// A scene's voxel world (docs/Voxel_Plan_2026-11.md §5, VX2): what a Voxel World component describes -- generated terrain in a region
// around the world origin, a MagicaVoxel model stamped into it -- built on a worker thread (generation, stamping, packing for the GPU),
// then handed to the renderer whole. One build per description: a changed description starts a new build, the old world stays drawn
// until the new one is ready. Streaming by distance replaces the fixed region in VX6.
//
// Editing (VX5): a Play session edits its own copy (CloneForEditing: the editor's world stays as it was when Play stops); Apply runs a
// brush, repacks the chunks it changed and appends their bricks and palettes to the GPU buffers' spare room (PackedWorld capacities --
// what is already on the GPU is never overwritten, so a frame in flight reads valid data), rebuilds the small tables (brick table,
// chunk records, surface list, sky light) and counts a revision; out of room, or reaching outside the chunk grid, it repacks everything
// (a new generation: new GPU buffers).

#include "VoxelBrush.h"
#include "VoxelEdits.h"
#include "VoxelGpuData.h"
#include "VoxelMaterialTable.h"

#include <ankerl/unordered_dense.h>

#include <atomic>
#include <filesystem>
#include <future>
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
        std::shared_ptr<const VoxelEdits> Edits; // the scene's saved edits (VX5 part 2), replayed after generation and stamping
        bool SecretLayer = true;         // generate the secret layer (ores); off: a multiplayer client that hides underground content (§3b)
        bool operator==(const VoxelSceneWorldDesc& other) const
        {
            const bool editsEqual = Edits == other.Edits || ((!Edits || Edits->Empty()) && (!other.Edits || other.Edits->Empty())) ||
                                    (Edits && other.Edits && Edits->Hash() == other.Edits->Hash());
            return VoxelSize == other.VoxelSize && Seed == other.Seed && Terrain == other.Terrain && RegionRadius == other.RegionRadius &&
                   StampFile == other.StampFile && StampPosition == other.StampPosition && StampOnTerrain == other.StampOnTerrain && editsEqual &&
                   SecretLayer == other.SecretLayer;
        }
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

        // ---- Editing (VX5; on one thread -- the scene's -- while nothing else reads this world) ----
        // A ready copy with the same contents and GPU layout: the renderer keeps the buffers it uploaded for GpuSource().
        std::shared_ptr<VoxelSceneWorld> CloneForEditing() const;
        // The world whose GPU buffers hold this one's contents as uploaded (itself, or the world it was cloned from).
        const VoxelSceneWorld* GpuSource() const { return m_GpuSource ? m_GpuSource : this; }
        struct EditResult
        {
            BrushResult Brush;
            std::vector<glm::ivec3> RepackedChunks; // the chunks whose voxels or surface changed (their collision is rebuilt)
            bool Repacked = false;                  // everything repacked (a new generation)
            double Milliseconds = 0.0;
        };
        // Applies a brush inside the region's columns (digging below the loaded chunks loads them: generated rock). `only`: limited to
        // the chunks it accepts (ApplyBrush's).
        EditResult Apply(const VoxelBrush& brush, const std::function<bool(const glm::ivec3& chunk)>& only = {});
        // Chunks from elsewhere (the server's copies, VX5 part 3) replace these whole (a null one: generated again, what the sender has
        // when it never loaded that chunk) -- outside the region's columns they are refused --
        // and are repacked as an edit's are. Brush.ChangedChunks / LoadedChunks list them (replaced / new); `lo` / `hi` get the voxel
        // box they cover (what the collision update takes).
        EditResult ReplaceChunks(std::vector<std::pair<glm::ivec3, std::unique_ptr<VoxelChunk>>> chunks, glm::ivec3& lo, glm::ivec3& hi);
        // Single voxels set to materials (the server's reveals of its secret layer, §3b): only those in the region's columns; a chunk not
        // loaded is loaded (generated) first. Repacked as an edit; `lo` / `hi` the voxel box they cover.
        EditResult SetVoxels(const std::vector<std::pair<glm::ivec3, MaterialId>>& voxels, glm::ivec3& lo, glm::ivec3& hi);
        // Whether a chunk lies in the region's columns (where edits and replaced chunks may go).
        bool InRegion(const glm::ivec3& chunk) const;
        // The editor edited this world in place and saved the edit in the component: the description says so (no rebuild).
        void SetAppliedEdits(std::shared_ptr<const VoxelEdits> edits) { m_Desc.Edits = std::move(edits); }
        // Every chunk the saved edits and Apply changed (what compacting the edits snapshots).
        std::vector<glm::ivec3> EditedChunks() const;
        // The terrain generator's settings hash (0: no terrain) -- saved with the edits.
        uint64_t GeneratorHash() const { return m_GeneratorHash; }
        // Repacks (new GPU buffers): 0 for a world never repacked.
        uint64_t Generation() const { return m_Generation; }
        // Edits since the world was built (the small tables change with each).
        uint64_t EditRevision() const { return m_EditRevision; }
        // Whether chunk slots [0, n) still hold a prefix of every buffer (PackedWorld::PoolEnd ...: the renderer's few-chunks-a-frame
        // upload). False once an edit appended a chunk's data at the end.
        bool PrefixLayoutValid() const { return m_EditsSinceRepack == 0; }
        // Each frame (the scene's thread): takes the sky light a worker computed after the last edits (true: it changed -- the revision
        // counted), and starts the next computation when edits came since. FinishSkyLight waits for it (tests, saving).
        bool UpdateSkyLight();
        void FinishSkyLight();

    private:
        struct CloneTag {};
    public:
        VoxelSceneWorld(CloneTag, const VoxelSceneWorld& source); // (CloneForEditing's)
    private:
        void Build();
        void IndexSlots();
        void Repack();
        void RebuildSurfaceList();
        // An edit's second half: the changed and loaded chunks (and the face neighbours [lo, hi] reaches) repacked into spare room.
        void CommitEdit(EditResult& result, const glm::ivec3& lo, const glm::ivec3& hi);

        VoxelSceneWorldDesc m_Desc;
        std::unique_ptr<VoxelWorld> m_World;
        VoxelMaterialTable m_Table;
        Gpu::PackedWorld m_Packed;
        std::vector<Gpu::Material> m_Materials;
        std::string m_Warning;
        double m_BuildMs = 0.0;
        uint64_t m_StampedVoxels = 0;
        // Editing.
        const VoxelSceneWorld* m_GpuSource = nullptr;
        uint64_t m_Generation = 0;
        uint64_t m_EditRevision = 0;
        uint64_t m_EditsSinceRepack = 0;
        ankerl::unordered_dense::map<uint64_t, uint32_t> m_SlotOf;  // chunk key -> slot
        ankerl::unordered_dense::set<uint64_t> m_EditedChunks;      // chunk keys
        uint64_t m_GeneratorHash = 0;
        std::vector<std::vector<uint16_t>> m_SurfaceOf;              // per slot its surface bricks
        struct SkyJobResult
        {
            uint64_t Generation = 0;
            std::vector<uint32_t> SkyLight;
        };
        std::future<SkyJobResult> m_SkyJob;
        bool m_SkyLightStale = false;
        std::atomic<bool> m_Ready{ false };
        std::thread m_Thread;
    };
}
