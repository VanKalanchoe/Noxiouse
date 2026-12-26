#pragma once
// A scene's voxel world (docs/plans/Voxel_Plan_2026-11.md §5, VX2): what a Voxel World component describes -- generated terrain in a region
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
#include "VoxelConnectivity.h"
#include "VoxelEdits.h"
#include "VoxelGenerator.h"
#include "VoxelGpuData.h"
#include "VoxelMaterialTable.h"
#include "VoxelWorldGen.h"

#include <ankerl/unordered_dense.h>

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace Nox::Voxel
{
    class VoxelWorkers;

    struct VoxelSceneWorldDesc
    {
        float VoxelSize = 0.1f;         // metres
        int32_t Seed = 1337;
        // A World Generator asset's data (VoxelWorldGen.h) for the terrain; null: the default terrain. Its models are read from AssetFolder;
        // ModelRevision: raised by the scene when one of them changed on disk (the world is built again).
        std::shared_ptr<const VoxelWorldGen> Generator;
        std::filesystem::path AssetFolder;
        uint64_t ModelRevision = 0;
        bool Terrain = true;            // the default terrain generator (MakeDefaultTerrain); off: an empty world (only the stamp)
        int32_t RegionRadius = 4;       // chunks: x and z in [-radius, radius - 1]
        std::filesystem::path StampFile; // a .vox (absolute); empty: none
        glm::ivec3 StampPosition{ 0 };  // world voxels: the model's bottom centre
        bool StampOnTerrain = true;     // StampPosition.y is added to the terrain's surface height below the model's centre
        std::string StampSurface;       // the stamped materials' footstep surface (empty: Default)
        std::shared_ptr<const VoxelEdits> Edits; // the scene's saved edits (VX5 part 2), replayed after generation and stamping
        bool SecretLayer = true;         // generate the secret layer (ores); off: a multiplayer client that hides underground content (§3b)
        // Streaming by distance (VX6): an endless world -- the columns within ViewDistance chunks of the streaming sources (Stream) are
        // generated on worker threads, those beyond it (with two chunks of slack) unloaded; RegionRadius is then unused (the first build
        // loads ViewDistance around the origin).
        bool Streaming = false;
        int32_t ViewDistance = 8;        // chunks (64 voxels each), horizontally
        std::vector<VoxelBlockTexture> BlockTextures; // applied to the material table after generation and stamping
        float CornerOcclusion = 0.5f;    // corner ambient occlusion (0: none, 1: a corner between two solid neighbours black in ambient light)
        bool ScreenSpaceOcclusion = false; // SSAO / GTAO on the voxels as well
        float TracedOcclusion = 0.0f;      // short rays through the voxels, on top of the corners (0: none)
        float OcclusionDistance = 0.8f;    // their length, metres
        bool operator==(const VoxelSceneWorldDesc& other) const
        {
            const bool editsEqual = Edits == other.Edits || ((!Edits || Edits->Empty()) && (!other.Edits || other.Edits->Empty())) ||
                                    (Edits && other.Edits && Edits->Hash() == other.Edits->Hash());
            const bool generatorEqual = Generator == other.Generator || (Generator && other.Generator && *Generator == *other.Generator);
            return generatorEqual && AssetFolder == other.AssetFolder && ModelRevision == other.ModelRevision && VoxelSize == other.VoxelSize && Seed == other.Seed && Terrain == other.Terrain && RegionRadius == other.RegionRadius &&
                   StampFile == other.StampFile && StampPosition == other.StampPosition && StampOnTerrain == other.StampOnTerrain && StampSurface == other.StampSurface && editsEqual &&
                   SecretLayer == other.SecretLayer && Streaming == other.Streaming && ViewDistance == other.ViewDistance &&
                   BlockTextures == other.BlockTextures && CornerOcclusion == other.CornerOcclusion &&
                   ScreenSpaceOcclusion == other.ScreenSpaceOcclusion && TracedOcclusion == other.TracedOcclusion &&
                   OcclusionDistance == other.OcclusionDistance;
        }
    };

    // How VoxelSceneWorld::Apply edits (outside the class: a default argument of its own member).
    struct VoxelEditOptions
    {
        bool LoosePieces = false;    // after a dig: unconnected groups out of the world (VX8)
        LoosePieceLimits PieceLimits;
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
            // Falling pieces (VX8, EditOptions::LoosePieces): the groups the dig left unconnected, taken out of the world (their chunks
            // are in Brush.ChangedChunks); the scene drops them as bodies. ChangedMin / ChangedMax: the voxel box everything the edit
            // changed lies in (the brush's, grown by the pieces').
            std::vector<LoosePiece> Pieces;
            glm::ivec3 ChangedMin{ 0 }, ChangedMax{ -1 };
            // Voxels the brush dug out of fallen pieces (VX8 part 2; filled by the scene, not by Apply) -- also counted in Brush.Removed.
            uint64_t PieceVoxelsRemoved = 0;
        };
        using EditOptions = VoxelEditOptions;
        // Applies a brush inside the region's columns (digging below the loaded chunks loads them: generated rock). `only`: limited to
        // the chunks it accepts (ApplyBrush's; no falling pieces then -- they need the whole neighbourhood).
        EditResult Apply(const VoxelBrush& brush, const std::function<bool(const glm::ivec3& chunk)>& only = {}, const EditOptions& options = {});
        // Chunks from elsewhere (the server's copies, VX5 part 3) replace these whole (a null one: generated again, what the sender has
        // when it never loaded that chunk) -- outside the region's columns they are refused --
        // and are repacked as an edit's are. Brush.ChangedChunks / LoadedChunks list them (replaced / new); `lo` / `hi` get the voxel
        // box they cover (what the collision update takes).
        EditResult ReplaceChunks(std::vector<std::pair<glm::ivec3, std::unique_ptr<VoxelChunk>>> chunks, glm::ivec3& lo, glm::ivec3& hi,
                                 bool edited = true);
        // Single voxels set to materials (the server's reveals of its secret layer, §3b): only those in the region's columns; a chunk not
        // loaded is loaded (generated) first. Repacked as an edit; `lo` / `hi` the voxel box they cover.
        EditResult SetVoxels(const std::vector<std::pair<glm::ivec3, MaterialId>>& voxels, glm::ivec3& lo, glm::ivec3& hi);
        // Chunks out of the world (streaming, VX6): their slots and GPU words freed (reused after a quarantine), the face neighbours
        // repacked. Brush.ChangedChunks lists the chunks removed.
        EditResult UnloadChunks(const std::vector<glm::ivec3>& chunks);
        // Once a frame (the scene's): freed slots and words older than a few frames become reusable (no frame in flight reads them).
        void BeginFrame();
        // Streaming (VX6; Desc().Streaming): once a frame with the sources (world voxels: cameras, players). Starts generating the
        // missing columns within the view distance (nearest first, at most `maxJobs` columns in flight), puts in up to `maxColumns`
        // finished ones and unloads the columns beyond it. Edited chunks (and a stamped model's) are kept, encoded, while unloaded and
        // come back as they were. Returns what changed (the collision and chunk meshes follow it).
        struct StreamResult
        {
            EditResult Loaded;   // Brush.LoadedChunks / ChangedChunks: chunks put in
            glm::ivec3 LoadedMin{ 0 }, LoadedMax{ 0 };
            EditResult Unloaded; // Brush.ChangedChunks: chunks taken out
            // Where this call's time went (the scene's thread; the voxel core has no profiler scopes -- Scene logs a slow step): columns
            // put in (their chunks inserted and packed into slots), the sky light (a worker's result taken, the next started), columns
            // taken out, missing columns queued.
            double InMs = 0.0, SkyMs = 0.0, OutMs = 0.0, QueueMs = 0.0;
            uint32_t ColumnsIn = 0, ColumnsOut = 0, ChunksIn = 0, ChunksOut = 0;
        };
        StreamResult Stream(const std::vector<glm::dvec3>& sources, uint32_t maxColumns = 8, uint32_t maxJobs = 32);
        // Waits for every column in flight (tests, shutdown).
        void FinishStreaming();
        struct StreamStats
        {
            size_t Columns = 0;     // loaded
            size_t InFlight = 0;    // being generated
            size_t Retained = 0;    // chunks kept encoded while unloaded
            uint64_t ColumnsLoaded = 0, ColumnsUnloaded = 0;
            double LoadMs = 0.0, UnloadMs = 0.0, SkyMs = 0.0; // totals: putting columns in, taking them out, starting the sky light
        };
        StreamStats GetStreamStats() const;
        // The land beyond the view distance (VoxelFarLand.h) leaves out the columns these voxels draw. ColumnsRevision is raised when
        // DrawsColumn's answers may have changed. A column on its way out counts as not drawn a chunk before it goes.
        bool DrawsColumn(const glm::ivec2& column) const;
        uint64_t ColumnsRevision() const { return m_ColumnsRevision; }
        // Whether a box (world voxels, x and z) comes near enough to a streaming source to hold a column drawn.
        bool AnyColumnDrawnWithin(const glm::dvec2& low, const glm::dvec2& high) const;
        // What players built and dug, seen from far away: an edited column's look is kept (in squares of FarEditCell voxels) as it is
        // streamed out, and laid over the generated cells here. Any thread.
        static constexpr int32_t FarEditCell = 8;
        void ApplyFarEdits(const glm::ivec2& low, int32_t cell, int32_t count, std::vector<VoxelFarCell>& cells) const;
        // The columns whose kept look changed since the last call (ChunkKey of (x, 0, z)).
        std::vector<uint64_t> TakeFarEditedColumns() const;
        // GPU words written somewhere other than the buffers' ends since the generation began (VX6: reused ranges), in order: the
        // renderer uploads those after the last sequence it uploaded. A renderer behind OldestWriteSequence uploads the buffers whole.
        struct GpuWrite
        {
            uint32_t Offset = 0, Count = 0;
            uint64_t Sequence = 0;
        };
        const std::vector<GpuWrite>& PoolWrites() const { return m_PoolWrites; }
        const std::vector<GpuWrite>& PaletteWrites() const { return m_PaletteWrites; }
        uint64_t WriteSequence() const { return m_WriteSequence; }
        uint64_t OldestWriteSequence() const { return m_OldestWriteSequence; }
        // Counts each time the chunk grid was built again (it moved or grew).
        uint64_t GridRevision() const { return m_GridRevision; }
        // The small tables' changes since the generation began (VX6: the renderer uploads only what changed into each of its copies):
        // chunk slots whose record, brick table and sky light words changed (SlotWrites), slots whose sky light alone changed
        // (SkyWrites), one sequence for both; and counters for the grid and the surface list (uploaded whole when they changed).
        struct SlotWrite
        {
            uint32_t Slot = 0;
            uint64_t Sequence = 0;
        };
        const std::vector<SlotWrite>& SlotWrites() const { return m_SlotWrites; }
        const std::vector<SlotWrite>& SkyWrites() const { return m_SkyWrites; }
        // The surface list's ranges written (each slot has a range rounded up to 32 entries, holes -- Gpu::SurfaceHole -- after its
        // bricks; a range freed is all holes, reused by a slot needing that much), on the slots' sequence.
        const std::vector<GpuWrite>& SurfaceWrites() const { return m_SurfaceWrites; }
        uint64_t SlotSequence() const { return m_SlotSequence; }
        // A slot's surface bricks, of every level (the boxes it has in the ray tracing scene: Voxel/VoxelRayBoxes.h).
        std::span<const uint16_t> SurfaceBricks(uint32_t slot) const
        {
            return slot < m_SurfaceOf.size() ? std::span<const uint16_t>(m_SurfaceOf[slot]) : std::span<const uint16_t>();
        }
        uint64_t OldestSlotSequence() const { return m_OldestSlotSequence; } // a copy older than this uploads the tables whole
        uint64_t GridSequence() const { return m_GridSequence; }
        uint64_t SurfaceSequence() const { return m_SurfaceSequence; }
        // What a copy of the small tables holds (the renderer keeps three) and what to write into it to make it current: ranges of
        // Chunks (records), BrickTable, SkyLight, Grid and SurfaceList (words) -- neighbouring slots and touching ranges merged; the
        // grid whole when it changed; everything when the copy is not Valid or older than the log. TablesState: what it holds after.
        struct TableCopy
        {
            bool Valid = false;
            uint64_t SlotSequence = 0, GridSequence = 0, SurfaceSequence = 0;
        };
        enum class Table : uint8_t { Chunks, BrickTable, SkyLight, Grid, SurfaceList };
        struct TableRange
        {
            Table Which = Table::Chunks;
            uint64_t First = 0, Count = 0; // records (Chunks) or words
        };
        std::vector<TableRange> TableChangesSince(const TableCopy& copy) const;
        // Back to this world from a copy of it (CloneForEditing: a Play session) whose edits went into the same GPU pool and palettes
        // (VX6: Stop): the pool and palette ranges the copy wrote since it was made -- write them again from this world's data instead
        // of uploading everything. False when that cannot be known: `copy` is not a copy of this world, it repacked, its log no longer
        // reaches back, or this world changed since. (The copy marks the 4096-word pages it writes, never forgetting any: the ranges are
        // those pages -- a write log of a long session no longer reaches back.)
        bool GpuWritesOfCopy(const VoxelSceneWorld& copy, std::vector<GpuWrite>& pool, std::vector<GpuWrite>& palettes) const;
        TableCopy TablesState() const { return { true, m_SlotSequence, m_GridSequence, m_SurfaceSequence }; }
        // Whether a chunk lies in the region's columns (where edits and replaced chunks may go).
        bool InRegion(const glm::ivec3& chunk) const;
        // The editor edited this world in place and saved the edit in the component: the description says so (no rebuild).
        void SetAppliedEdits(std::shared_ptr<const VoxelEdits> edits) { m_Desc.Edits = std::move(edits); }
        // Every chunk the saved edits and Apply changed (what compacting the edits snapshots).
        std::vector<glm::ivec3> EditedChunks() const;
        // An endless world's chunks kept encoded while streamed out (edited or stamped), and one's encoding (null: not kept) -- what
        // compacting the edits snapshots for chunks not loaded.
        std::vector<glm::ivec3> RetainedChunks() const;
        const std::vector<uint8_t>* RetainedEncoding(const glm::ivec3& chunk) const;
        // The terrain generator's settings hash (0: no terrain) -- saved with the edits.
        uint64_t GeneratorHash() const { return m_GeneratorHash; }
        // Repacks (new GPU buffers): 0 for a world never repacked.
        uint64_t Generation() const { return m_Generation; }
        // Edits since the world was built (the small tables change with each).
        uint64_t EditRevision() const { return m_EditRevision; }
        // Where each revision changed the world (VX6): boxes of world voxels [Min, Max) -- an edit's box, the columns a stream step put in
        // or took out, the chunks whose sky light changed -- so views that keep what they drew (shadow cascades, probes) redraw only
        // there. Boxes of revisions before OldestChangedRevision were dropped (a reader further behind treats everything as changed).
        struct ChangedBox
        {
            glm::ivec3 Min{ 0 }, Max{ 0 };
            uint64_t Revision = 0;
        };
        const std::vector<ChangedBox>& ChangedBoxes() const { return m_ChangedBoxes; }
        uint64_t OldestChangedRevision() const { return m_OldestChangedRevision; }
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
        // A slot's surface bricks (m_SurfaceOf) into its range of the surface list -- a bigger range when they outgrow it, none when
        // there are none; false when the list is out of room.
        bool WriteSurface(uint32_t slot);
        // The packed buffers' storage reserved up to their GPU capacity: growing never copies them (a 250 MB pool doubling took 200 ms).
        void ReserveStorage();
        // A slot's record / brick table changed: logged for the renderer, its brick kinds (the sky light's input) updated.
        void SlotChanged(uint32_t slot);
        // A changed box at the current revision (after the revision was counted); chunks merged into one box per column.
        void NoteChanged(const glm::ivec3& min, const glm::ivec3& max);
        void NoteChangedChunks(const std::vector<glm::ivec3>& chunks);
        // An edit's second half: the changed and loaded chunks (and the face neighbours [lo, hi] reaches) repacked into spare room.
        void CommitEdit(EditResult& result, const glm::ivec3& lo, const glm::ivec3& hi, bool edited = true);
        // A chunk into its slot (a free one, else a new one): false when the buffers are out of room; `regrid`: it lies outside the grid.
        bool PackIntoSlot(const glm::ivec3& position, bool& regrid, std::optional<Gpu::PackedChunk> prepacked = std::nullopt);
        struct RetiredRange
        {
            uint32_t Offset = 0, Size = 0;
            uint64_t Frame = 0;
        };
        bool AllocateWords(std::vector<uint32_t>& buffer, uint32_t capacity, ankerl::unordered_dense::map<uint32_t, std::vector<uint32_t>>& free,
                           uint32_t size, uint32_t& offset);
        void RecordWrite(std::vector<GpuWrite>& writes, uint32_t offset, uint32_t count);
        void RetireChunkData(uint32_t slot);
        void RecordSlot(std::vector<SlotWrite>& writes, uint32_t slot);
        // Streaming (VX6).
        struct StreamedChunk
        {
            glm::ivec3 Position{ 0 };
            std::unique_ptr<VoxelChunk> Data;
            std::optional<Gpu::PackedChunk> Packed; // packed on the worker (neighbours outside its column taken for air)
        };
        struct ColumnJob
        {
            glm::ivec2 Column{ 0 };
            std::future<std::vector<StreamedChunk>> Chunks;
        };
        // The kept chunks in [chunkMin, chunkMax] back into the world (packed); returns their positions.
        std::vector<glm::ivec3> RestoreRetained(const glm::ivec3& chunkMin, const glm::ivec3& chunkMax);
        void NoteChunks(const std::vector<glm::ivec3>& chunks);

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
        struct SurfaceRange
        {
            uint32_t Offset = 0, Capacity = 0;
        };
        std::vector<SurfaceRange> m_SurfaceRanges;                   // per slot its range of the surface list
        ankerl::unordered_dense::map<uint32_t, std::vector<uint32_t>> m_FreeSurface; // free ranges by size (no quarantine: the
                                                                     // renderer writes the list into a copy no frame in flight reads)
        // GPU space (VX6): reusable ranges by size (pool: brick words; palettes: power-of-two classes) and slots; freed ones wait in
        // quarantine for a few frames first.
        ankerl::unordered_dense::map<uint32_t, std::vector<uint32_t>> m_FreePool, m_FreePalettes;
        std::vector<uint32_t> m_FreeSlots;
        std::vector<uint32_t> m_PaletteWords; // per slot: the palette words it holds (a build packs them exactly, later ones a size class)
        std::vector<RetiredRange> m_RetiredPool, m_RetiredPalettes;
        std::vector<std::pair<uint32_t, uint64_t>> m_RetiredSlots;
        uint64_t m_Frame = 0;
        std::vector<GpuWrite> m_PoolWrites, m_PaletteWrites;
        uint64_t m_WriteSequence = 0;
        uint64_t m_OldestWriteSequence = 0;
        uint64_t m_GridRevision = 0;
        std::vector<SlotWrite> m_SlotWrites, m_SkyWrites;
        std::vector<GpuWrite> m_SurfaceWrites;
        std::vector<ChangedBox> m_ChangedBoxes;
        uint64_t m_OldestChangedRevision = 0;
        uint64_t m_SlotSequence = 0, m_OldestSlotSequence = 0, m_GridSequence = 0, m_SurfaceSequence = 0;
        std::chrono::steady_clock::time_point m_LastSkyStart{};
        // Streaming (VX6): the loaded columns (their chunk Ys), the columns being generated, the chunks kept while unloaded.
        ankerl::unordered_dense::map<uint64_t, std::vector<int32_t>> m_Columns;
        std::vector<ColumnJob> m_ColumnJobs;
        std::vector<glm::ivec2> m_StreamCenters; // the sources' columns at the last Stream
        uint64_t m_ColumnsRevision = 0;
        // Edited columns' look from far away (a copy made for editing has its own).
        using FarColumn = std::array<VoxelFarCell, (ChunkSize / FarEditCell) * (ChunkSize / FarEditCell)>;
        void KeepFarLook(const glm::ivec2& column);
        mutable std::mutex m_FarEditsMutex;
        ankerl::unordered_dense::map<uint64_t, FarColumn> m_FarEdits;
        mutable std::vector<uint64_t> m_FarEditsChanged;
        std::unique_ptr<VoxelWorkers> m_Workers; // (made on the first Stream)
        // Set when the world goes away: queued column jobs and the sky light worker stop early (Stop of a Play session waited for
        // dozens of columns to be generated for nothing).
        // Every world's own number (a pointer could be reused by a later world); a copy (CloneForEditing): the number of the world it
        // was made from and that world's sequences then.
        static inline std::atomic<uint64_t> s_NextId{ 1 };
        uint64_t m_Id = s_NextId++;
        uint64_t m_CopiedFrom = 0;
        uint64_t m_BaseWriteSequence = 0, m_BaseSlotSequence = 0, m_BaseGeneration = 0;
        static constexpr uint32_t DirtyPageWords = 4096;
        std::vector<uint64_t> m_PoolDirtyPages, m_PaletteDirtyPages; // a copy's: bit per DirtyPageWords words it wrote since it was made
        static void MarkDirty(std::vector<uint64_t>& pages, uint32_t offset, uint32_t count);
        std::shared_ptr<std::atomic<bool>> m_Cancel = std::make_shared<std::atomic<bool>>(false);
        ankerl::unordered_dense::map<uint64_t, std::vector<uint8_t>> m_Retained;
        ankerl::unordered_dense::set<uint64_t> m_KeepChunks; // chunks of the first build that a stamp changed: kept when unloaded
        uint64_t m_ColumnsLoaded = 0, m_ColumnsUnloaded = 0;
        double m_LoadMs = 0.0, m_UnloadMs = 0.0, m_SkyMs = 0.0;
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
