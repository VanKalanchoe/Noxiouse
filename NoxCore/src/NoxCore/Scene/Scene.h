#pragma once
#include <set>

#include <ankerl/unordered_dense.h>
#include <entt/entt.hpp>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <chrono>
#include <box2d/id.h>

#include "EntityCommandBuffer.h"
#include "WorldPartition.h"
#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Core/UUID.h"
#include "NoxCore/Core/Timestep.h"
#include "NoxCore/Renderer/EditorCamera.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Simulation/SimScheduler.h"
#include <NoxTasks/SystemGraph.h>
#include <NoxTasks/WorkerLocal.h>

namespace Nox
{
    class Entity; // Forward declaration
    namespace Voxel { struct VoxelWorldGen; class VoxelSceneWorld; class VoxelCollision; struct VoxelBrush; struct VoxelSceneWorldDesc; struct BrushResult; class VoxelDebris;
                      struct LoosePiece; struct VoxelEditOptions; }
    class VoxelChunkMeshes;
    class InstanceBatches;
    class VoxelFarLandMeshes;
    class NavWorld;
    struct AnimatorComponent;
    class IPhysics3DScene;
    class Physics2DWorld;
    struct PhysicsContact3D;
    class SceneLoader;
    class Timeline;
    struct TimelineKey;
    struct TimelineAudioVoice;
    class GameUIManager;

    class Scene : public Asset
    {
    public:
        // The entities drawing this mesh register their draws again (its material slots changed on the asset: the Mesh window).
        void RefreshMeshEntities(AssetHandle mesh);
        Scene();
        ~Scene();

        static Ref<Scene> Copy(Ref<Scene> other);

        virtual AssetType GetType() const { return AssetType::Scene;};

        // Creates an entity, auto-generates a UUID, and assigns a name
        Entity CreateEntity(const std::string& name = std::string());
        // Creates an entity with a specific UUID (crucial for loading saved games!)
        Entity CreateEntityWithUUID(UUID uuid, const std::string& name = std::string());
        void DestroyEntity(Entity entity);

        void OnRuntimeStart();
        void OnRuntimeStop();

        // `streamingSource`: where the world partition's cells are streamed around (the editor camera); Play uses the primary camera.
        void OnSimulationStart(const glm::dvec3* streamingSource = nullptr);
        void OnSimulationStop();

        void OnUpdateRuntime(Timestep ts);
        void OnUpdateSimulation(Timestep ts, EditorCamera& camera);
        void OnUpdateEditor(Timestep ts, EditorCamera& camera);
        void OnViewportResize(uint32_t width, uint32_t height);

        Entity DuplicateEntity(Entity entity);

        Entity FindEntityByName(std::string_view name);
        Entity GetEntityByUUID(UUID uuid);

        Entity GetPrimaryCameraEntity();
        // Where the primary camera's First Person FOV and Scale put a point of the hands or the weapon (FirstPersonView.h); the identity
        // without a camera that has them.
        glm::dmat4 GetFirstPersonTransform();
        // The ray through a point of the game view (Unreal's DeprojectScreenPositionToWorld): `normalized` 0..1 from the view's top-left
        // corner; origin (world units) and unit direction through the primary camera as it is now. False without a primary camera.
        bool ScreenPointToRay(const glm::vec2& normalized, glm::dvec3& origin, glm::vec3& direction);
        glm::uvec2 GetViewportSize() const { return { m_ViewportWidth, m_ViewportHeight }; }
        // Unity's activeInHierarchy: false when the entity or one above it is switched off (InactiveComponent).
        bool IsActiveInHierarchy(entt::entity entity) const { return !m_Registry.all_of<InactiveInHierarchyComponent>(entity); }
        // The Scene Hierarchy's eye (EditorHiddenComponent): hidden in the editor's view only, it and everything under it.
        void SetHiddenInEditor(Entity entity, bool hidden);
        bool IsHiddenInEditor(entt::entity entity) const { return m_Registry.all_of<EditorHiddenComponent>(entity); }
        // Drawn in the editor's view: active, and neither it nor one above it hidden by the eye.
        bool IsShownInEditor(entt::entity entity) const
        {
            return !m_Registry.any_of<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>(entity);
        }

        bool IsRunning() const { return m_IsRunning; }
        // The scene's part in a multiplayer game (docs/plans/Networking_Plan_2026-11.md, NET2; Unreal's ENetMode): on a client the entities
        // with a NetworkIdentityComponent are the server's, shown here -- their physics bodies follow the replicated transform and
        // their character controllers are not simulated. Set before OnRuntimeStart.
        enum class NetMode : uint8_t { Standalone, Server, Client };
        void SetNetMode(NetMode mode) { m_NetMode = mode; }
        NetMode GetNetMode() const { return m_NetMode; }
        // A replicated entity of the server's on this client (a proxy).
        bool IsNetProxy(entt::entity entity) const
        {
            return m_NetMode == NetMode::Client && m_Registry.all_of<NetworkIdentityComponent>(entity);
        }
        // This client's id (a client's scene): the characters it owns are simulated here (predicted), the others are proxies.
        void SetNetLocalClient(uint32_t client) { m_NetLocalClient = client; }
        bool IsNetCharacterProxy(entt::entity entity) const
        {
            return IsNetProxy(entity) && (m_NetLocalClient == 0 || m_Registry.get<NetworkIdentityComponent>(entity).Owner != m_NetLocalClient);
        }
        bool IsPaused() const { return m_IsPaused; }
        void SetPaused(bool paused) { m_IsPaused = paused; }
        void Step(int frames = 1);

        // The game's clock (C# Time; Unity's Time.timeScale, Unreal's Global Time Dilation): how fast the world runs. At 0 it stands
        // still -- physics, animations, particles; scripts are still updated, with a delta time of 0 -- while the game's UI documents go
        // on: a pause menu, an upgrade choice, a frozen moment on a heavy hit. It is the tick scheduler's scale (C# Sim.TimeScale). A
        // networked game always runs at 1 (its machines share the tick): false, nothing changed.
        bool SetTimeScale(float scale)
        {
            if (m_NetMode != NetMode::Standalone)
                return false;
            m_SimScheduler.SetTimeScale(scale);
            return true;
        }
        float GetTimeScale() const { return m_SimScheduler.GetTimeScale(); }
        struct GameClock
        {
            double Elapsed = 0.0;         // seconds of the world since Play began (scaled)
            double UnscaledElapsed = 0.0; // the same in real seconds (without the time the editor or a tool had Play paused)
            float DeltaTime = 0.0f;       // this frame's step of each
            float UnscaledDeltaTime = 0.0f;
            uint64_t Frame = 0;           // frames updated since Play began
        };
        const GameClock& GetClock() const { return m_Clock; }

        // The fixed simulation tick (docs/plans/Networking_Plan_2026-11.md): scripts' OnFixedUpdate and the 3D physics step together, as
        // many a frame as its time holds (AdvanceTicks) -- the tick the network numbers its snapshots and inputs by.
        static constexpr uint32_t TickRate = 60;
        static constexpr float TickSeconds = 1.0f / static_cast<float>(TickRate);
        // Fixed ticks simulated since the scene was made (Play, Simulate).
        uint64_t GetTick() const { return m_SimScheduler.GetCurrentTick(); }
        SimScheduler& GetSimScheduler() { return m_SimScheduler; }
        const SimScheduler& GetSimScheduler() const { return m_SimScheduler; }

        template<typename... Components>
        auto GetAllEntitiesWith()
        {
            return m_Registry.view<Components...>();
        }

        entt::registry& GetRegistry() { return m_Registry; }
        const entt::registry& GetRegistry() const { return m_Registry; }

        void SetRenderer(Renderer* renderer);
        void SetRenderer2D(Renderer2D* renderer) { m_renderer2D = renderer; }

        GameUIManager& GetGameUI();
        const GameUIManager* FindGameUI() const { return m_GameUI.get(); }

        // Every asset handle this scene's components reference - the roots for unloading unused assets.
        void CollectAssetReferences(std::unordered_set<AssetHandle>& outHandles);
        // The Timeline window's preview while editing: the player's timeline posed at `time` seconds on its targets (written into
        // their components, like a Play frame would).
        void PreviewTimeline(Entity player, float time);
        // A timeline track's target: the entity reached from the player by a path of child names ("" = the player itself).
        Entity FindTimelineTarget(Entity player, const std::string& path);
        // The Audio tracks' sections sounding at `time` (its Sub-Timelines' included): an id per track path and section, the key, the
        // time in its sound, the track's target. SyncTimelineAudio starts / keeps / stops the voices for them in `sections` (Play: the
        // player's, Game group; the Timeline window's preview: its own, Editor group).
        struct TimelineAudioSection
        {
            uint64_t Id = 0;
            const TimelineKey* Key = nullptr;
            float SoundTime = 0.0f;
            UUID Target = 0; // 0: none
        };
        void CollectTimelineAudio(Entity player, const Timeline& timeline, float time, std::vector<TimelineAudioSection>& out);
        void SyncTimelineAudio(const std::vector<TimelineAudioSection>& wanted, std::unordered_map<uint64_t, TimelineAudioVoice>& sections,
                               NoxAudio::AudioVoiceGroup group);

        // True once after entities were destroyed since the last call, i.e. assets may have become unused.
        bool ConsumeAssetReferencesChanged() { return std::exchange(m_AssetReferencesChanged, false); }

        // Writes the scene's system graphs as GraphViz DOT files (SceneUpdate.dot, SceneSubmit.dot) into directory.
        bool DumpSystemGraphs(const std::filesystem::path& directory);

        IPhysics3DScene* GetPhysics3DScene() { return m_Physics3DScene.get(); }
        // Null outside of Play / Simulate.
        Physics2DWorld* GetPhysics2D() const { return m_Physics2D.get(); }

        // The scene's voxel world (VX5: digging and building). Null without one, or until its first build is ready.
        const Voxel::VoxelSceneWorld* GetVoxelWorld() const { return m_VoxelWorld.get(); }
        // Many copies of one mesh without an entity each (GS4 part 2, C# Nox.InstanceBatch); made on first use, never copied or saved.
        InstanceBatches& GetInstanceBatches();
        Renderer* GetRenderer() const { return m_renderer; }
        // A brush edit (Play / Simulate; the main thread): the first one gives this scene its own copy of the world (Stop discards the
        // edits, the editor's world stays), the GPU world and the collision follow. Refused (a warning, once) while Renderer Settings >
        // Voxel Primary Visibility is Chunk Meshes -- they are not rebuilt after edits yet.
        struct VoxelEditSummary
        {
            bool Applied = false;
            uint64_t ChangedVoxels = 0;
            std::vector<std::pair<uint16_t, uint32_t>> Removed; // material id, voxels removed
            double Milliseconds = 0.0;                          // the edit, the collision rebuild and the physics bodies
        };
        VoxelEditSummary ApplyVoxelBrush(const Voxel::VoxelBrush& brush);
        // Falling pieces (VX8): an edit's loose pieces (VoxelSceneWorld::EditResult::Pieces) dropped as physics bodies -- in Play, with
        // physics; each a "Voxel Piece" entity with its voxels' mesh and a compound of boxes. Removed after the Voxel World's Piece
        // Lifetime. The edit options for this scene's world (the component's Falling Pieces while the game runs).
        void SpawnVoxelPieces(const std::vector<Voxel::LoosePiece>& pieces);
        Voxel::VoxelEditOptions VoxelEditOptionsNow() const;
        // VX8 part 2: a brush on the fallen pieces too -- each piece it reaches loses the voxels it holds (their mesh and collider made
        // again, the body keeping its motion); a piece cut in two becomes two; one dug away goes. What it removed is added to `removed`
        // (sorted by material); returns the voxels removed. Only while the game runs.
        uint64_t DigVoxelPieces(const Voxel::VoxelBrush& brush, std::vector<std::pair<uint16_t, uint32_t>>& removed);
        // The nearest fallen piece a ray hits (world units): where, its face's normal, the hit voxel's centre and material, the piece entity.
        struct VoxelPieceHit
        {
            glm::dvec3 Point{ 0.0 };
            glm::vec3 Normal{ 0.0f };
            double Distance = 0.0;
            glm::dvec3 VoxelCenter{ 0.0 };
            uint16_t Material = 0;
            UUID Piece = 0;
        };
        bool RaycastVoxelPieces(const glm::dvec3& origin, const glm::vec3& direction, double maxDistance, VoxelPieceHit& hit);
        // Multiplayer clients (NetReplication): a piece the server replicates, made from its contents (Voxel::EncodePiece) with the
        // server's id -- the client's predicted copy with the same key goes; and new contents for one already here (dug on the server).
        Entity SpawnReplicatedVoxelPiece(UUID id, std::span<const uint8_t> content, const TransformComponent& transform);
        bool SetVoxelPieceContent(Entity entity, std::span<const uint8_t> content);
        // Who places a settling piece's voxels: a multiplayer server's voxel sync (NetReplication installs it: placed there and sent to
        // every client); none: this scene sets them itself (single player).
        using VoxelPlaceHandler = std::function<void(const std::vector<std::pair<glm::ivec3, uint16_t>>&)>;
        void SetVoxelPlaceHandler(VoxelPlaceHandler handler) { m_VoxelPlaceHandler = std::move(handler); }
        // How long a client's predicted piece waits for the server's before it goes (seconds).
        static constexpr float PredictedPieceSeconds = 3.0f;
        // Multiplayer's voxel sync (VX5 part 3, Voxel/VoxelNetSync): the ready world this scene edits (its own copy, made on the first
        // call; null while none is built), and what follows a change made to it directly -- the collision of the chunks it touched
        // (`lo` / `hi`: the voxel box) and their physics bodies.
        Voxel::VoxelSceneWorld* EditableVoxelWorld();
        // `brush`: the brush's result when a brush made the change (its removed voxels throw debris while the game runs).
        void OnVoxelWorldEdited(const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks, const glm::ivec3& lo,
                                const glm::ivec3& hi, const Voxel::BrushResult* brush = nullptr);
        // The editor's Voxel Brush tool (VX5 part 2; Edit mode only): the brush where the ray from the viewport camera meets the world --
        // Dig and Paint at the hit, Build half its size out along the face -- applied to the edited scene's world in place and saved in
        // the Voxel World component's edits (an undo step: the scene's text changed). `operation` 0 dig, 1 build, 2 paint; `shape` 0
        // sphere, 1 box, 2 cylinder; sizes in world units. False when nothing was hit or changed (`message` says why).
        bool ApplyEditorVoxelBrush(const glm::dvec3& rayOrigin, const glm::vec3& rayDirection, int operation, int shape, float size, float noise,
                                   const std::string& material, uint32_t seed, std::string& message);

        struct VoxelWorldCacheEntry
        {
            std::shared_ptr<Voxel::VoxelSceneWorld> World;
            std::shared_ptr<Voxel::VoxelCollision> Collision;
        };

        // Runtime: places a prefab in the scene and spawns it at once (see PrefabInstance::Instantiate); physics bodies and scripts
        // of its entities start as if the scene had begun with them. Returns the instance root (invalid when it fails).
        // rootId: the root's UUID (a client's copy of an entity the server spawned has the server's ids); 0: a new one.
        Entity Instantiate(AssetHandle prefab, const glm::dvec3& position, UUID rootId = UUID(0));
        // Destroys the entity at the end of the script update (a script may destroy itself: nothing in the middle of a frame's
        // script loop is removed).
        void QueueDestroy(Entity entity);
        // While the scene runs: a C# class added to the entity's Script component, its OnCreate at the end of this frame's script update.
        void AddScript(Entity entity, const std::string& className);

        // Level streaming (Unreal's): a level is another scene file (a scene asset) loaded into this running scene, its entities
        // marked with LevelComponent, and unloaded again (its entities destroyed). It is read on a thread and its entities created a
        // slice a frame (SceneLoader); its scripts, particles, timelines and physics start once the whole level is in, as if the scene
        // had begun with them, and it is drawn once its meshes are all in too (StreamedLevel::Shown). Both happen at the start of the next frame (UpdateLevelStreaming), so a script may call them. Play and
        // Simulate; Level Streaming Volumes call them too. A level whose entity IDs are already in the scene (a scene saved as a copy
        // of another) is refused.
        enum class LevelState : uint8_t
        {
            Unloaded,
            Loading,
            Loaded
        };
        bool LoadLevel(AssetHandle level);
        void UnloadLevel(AssetHandle level);
        LevelState GetLevelState(AssetHandle level) const;
        // The streamed levels and world cells in this scene (LevelComponent::Level of their entities): every one being loaded or in
        // (`inOnly` false), or only those completely in the scene (networking: the server's and a client's level visibility).
        void GetStreamedLevels(std::vector<uint64_t>& outLevels, bool inOnly) const;
        // More streaming sources (they activate, at the grid's loading range): a server streams the world around its clients' players
        // (Unreal's world partition server streaming). Replaced each time; empty: none.
        void SetExtraStreamingSources(std::vector<glm::dvec3> positions) { m_ExtraStreamingSources = std::move(positions); }

        // Sub-levels (Unreal's Levels window, Backlog L1): other scenes (scene assets) edited together with this one, the persistent
        // level. While editing, their entities are in this scene, each root marked with LevelComponent (an entity belongs to its
        // root's level: a tree is never split between files), and a save writes every sub-level's entities into its own file; this
        // scene's file lists the sub-levels only. In Play an Always Loaded sub-level is in from the start, the others are loaded by
        // a volume or a script (LoadLevel) -- both as edited, unsaved changes included. Not in a world (its cells split it already).
        struct SubLevel
        {
            AssetHandle Level = 0;
            bool AlwaysLoaded = true; // else streamed: Level Streaming Volumes or Scene.LoadLevel bring it in
            bool Visible = true;      // editor: hidden, its entities are kept aside (nothing draws, lights, picks or simulates them)
            bool Locked = false;      // editor: its entities cannot be selected
            bool Loaded = false;      // editor: its entities were read (only then does a save write its file)
            // Level transform (Unreal's: translation and yaw): where the level's own space sits in this scene. Applied to its root
            // entities when it is read, taken back out when it is saved -- its file keeps the level where it was built.
            glm::dvec3 Offset{ 0.0 }; // world units
            float Yaw = 0.0f;         // radians, around the up axis
            glm::dmat4 GetTransform() const;
            bool HasTransform() const { return Offset != glm::dvec3(0.0) || Yaw != 0.0f; }
        };
        const std::vector<SubLevel>& GetSubLevels() const { return m_SubLevels; }
        const SubLevel* FindSubLevel(AssetHandle level) const;
        // Editor: lists a scene asset as a sub-level and reads its entities into this scene. False (logged) when it cannot be: not a
        // scene, this scene itself, listed already, a world, or its entity IDs are in this scene already (a copy of it).
        bool AddSubLevel(AssetHandle level, bool alwaysLoaded = true);
        // Editor: unlisted, its entities leave this scene (what was not saved into its file is lost).
        void RemoveSubLevel(AssetHandle level);
        void SetSubLevelAlwaysLoaded(AssetHandle level, bool alwaysLoaded);
        void SetSubLevelVisible(AssetHandle level, bool visible);
        void SetSubLevelLocked(AssetHandle level, bool locked);
        // Editor: moves the level's entities by the change from its old transform to this one (a locked level is left alone).
        void SetSubLevelTransform(AssetHandle level, const glm::dvec3& offset, float yaw);
        // Editor: where new root entities go (0: this scene). Unreal's current level.
        AssetHandle GetCurrentLevel() const { return m_CurrentLevel; }
        void SetCurrentLevel(AssetHandle level);
        // The level an entity is saved into: its root's (0: this scene).
        AssetHandle GetEntityLevel(Entity entity) const;
        bool IsEntityLocked(Entity entity) const;
        // Editor: the entities' roots, with everything under them, into a level (0: this scene). Locked levels are left alone.
        void MoveToLevel(const std::vector<Entity>& entities, AssetHandle level);
        // Editor, once the scene file is read: every listed sub-level's entities read into this scene (hidden ones kept aside).
        void LoadSubLevelsForEditing();
        // The root entities of a sub-level, in this scene or kept aside while it is hidden (the scene they are in: outScene).
        std::vector<Entity> GetSubLevelRoots(AssetHandle level, Scene*& outScene);

        // World partition (WorldPartition.h, docs/plans/Engine_Architecture_Plan_2026.md §5.13.1): the spatially loaded root entities are
        // kept in grid cells, each in its own file next to the scene, and streamed like levels -- around the streaming sources in Play
        // and Simulate (WorldStreamingSourceComponent, the camera), by hand in the editor.
        WorldPartition& GetWorldPartition() { return m_World; }
        const WorldPartition& GetWorldPartition() const { return m_World; }
        bool IsWorldPartitioned() const { return m_World.Settings.Enabled; }
        // Makes the scene a world (or applies new settings): the cells of the spatially loaded entities in memory count as loaded, their
        // files are written on the next save. A new cell size needs every cell loaded (the next save re-partitions the world).
        void EnableWorldPartition(const WorldPartitionSettings& settings);
        // Whether a root entity is kept in a cell (else in the scene file: sky, sun, cameras, logic, a WorldPartitionComponent's choice).
        bool IsSpatiallyLoaded(Entity root);
        // The cell a root entity is kept in, as a save would place it now; false: always loaded (a child, or no world partition).
        bool GetWorldCell(Entity root, WorldCellCoord& outCell);
        // A model or prefab instance (or any tree) as separate entities, each part with something in the world a root where it stands,
        // filed in a folder named after it: a world partitions per root, and one instance would be one cell (Bistro). Not for an
        // animated tree. Returns how many parts became roots; 0 with `outError` when it cannot.
        int SplitIntoSeparateEntities(Entity root, std::string& outError);
        // The spatially loaded root entities in memory by cell.
        std::map<WorldCellCoord, std::vector<Entity>> CollectWorldCellRoots();
        // By hand (the editor): read on a thread and created a slice a frame like levels; unloading destroys the cell's entities.
        void LoadWorldCells(const std::vector<WorldCellCoord>& cells);
        void UnloadWorldCells(const std::vector<WorldCellCoord>& cells);
        // Loaded here: in the world (activated); Loading: any stage before.
        LevelState GetWorldCellState(const WorldCellCoord& cell) const;
        // Unreal's runtime cell states (§5.13.3): Loaded -- built in a scene of its own (nothing draws or simulates it) and its assets
        // requested; Activating -- its entities going into the world, a slice a frame; Activated -- in the world.
        enum class WorldCellStage { Unloaded, Loading, Loaded, Activating, Activated };
        WorldCellStage GetWorldCellStage(const WorldCellCoord& cell) const;
        // Unreal's IsStreamingCompleted: every world cell whose content is within `range` (world units) of a point has reached `stage`
        // (Loaded: also those activating or activated; Activated: in the world). E.g. a teleport waits for its target to be Loaded.
        bool IsWorldStreamingCompleted(const glm::dvec3& point, float range, WorldCellStage stage) const;
        // What the cells activated since Play / Simulate began cost (§5.13.4; Unreal's stat streaming): reading and parsing their
        // files on workers, building them and copying them into the world on the main thread, waiting for their assets, and the
        // time from a cell being wanted to it being in the world.
        struct WorldStreamingCounters
        {
            uint64_t CellsActivated = 0;
            uint64_t EntitiesActivated = 0;
            uint64_t CellsCooked = 0;      // of them, read from their cooked files (§5.13.4)
            double ReadMs = 0.0;           // workers: read, parsed, built
            double BuildMs = 0.0;          // main thread: a worker's result taken, or a session snapshot copied
            double ActivateMs = 0.0;       // main thread
            double AssetWaitSeconds = 0.0;
            double LatencySeconds = 0.0;   // summed: divide by CellsActivated
            double MaxLatencySeconds = 0.0;
        };
        const WorldStreamingCounters& GetWorldStreamingCounters() const { return m_WorldStreamingCounters; }
        // includeLoading: also the cells on their way in (and the loaded ones not activated).
        std::vector<WorldCellCoord> GetLoadedWorldCells(bool includeLoading, int32_t grid = WorldGrid::WorldGridIndex) const;
        bool IsWorldStreamingBusy() const; // a cell is loading, activating or about to unload
        // The indexed cells whose content is within `range` (world units) of a point, horizontally.
        std::vector<WorldCellCoord> WorldCellsAround(const glm::dvec3& point, float range, int32_t grid = WorldGrid::WorldGridIndex) const;
        // HLODs (§5.13.2) while editing: the HLOD grid streams around the editor camera when shown (World Partition panel).
        void SetShowHLODs(bool show) { m_ShowHLODs = show; }
        bool GetShowHLODs() const { return m_ShowHLODs; }
        // Whether a loaded cell's entities differ from its file (unsaved changes).
        bool IsWorldCellModified(const WorldCellCoord& cell);
        // Saving (SceneSerializer::Serialize): writes the cell files of the scene saved as `scenePath` and the index; the entities written
        // into cells are added to `outSavedInCells` (the scene file leaves them out). False on a write error.
        bool SaveWorldCells(const std::filesystem::path& scenePath, std::unordered_set<UUID>& outSavedInCells);
        // Save As: the cell files are copied to the new scene file's cell folder, which the scene uses from then on.
        bool CopyWorldCellsTo(const std::filesystem::path& scenePath);
        // An undo step restored into a new scene: the world's settings, index, loaded cells and where roots came from carry over.
        void AdoptWorldState(Scene& from);

        // Outliner folders (FolderComponent paths). Folders that hold entities exist through them; this list keeps the ones the
        // user made and left empty. Paths use '/' for nesting.
        const std::vector<std::string>& GetFolders() const { return m_Folders; }
        void AddFolder(const std::string& path);
        // Removes the folder and its subfolders; their entities go back to the top level.
        void RemoveFolder(const std::string& path);
        void RenameFolder(const std::string& from, const std::string& to);
        // Folders the outliner shows folded (Unreal's actor folder bIsInitiallyExpanded): saved with the scene, so they stay folded
        // when it is opened again, after an undo, or in another session.
        bool IsFolderCollapsed(const std::string& path) const { return m_CollapsedFolders.contains(path); }
        void SetFolderCollapsed(const std::string& path, bool collapsed);
        const std::set<std::string>& GetCollapsedFolders() const { return m_CollapsedFolders; }

        // Audio sources (AudioSourceComponent) in Play / Simulate: plays the entity's clip (from the start; once loaded, if it is not
        // yet), or stops it with a fade. No-ops outside Play / Simulate and on switched-off entities.
        void PlayAudioSource(Entity entity);
        void StopAudioSource(Entity entity, float fadeOutSeconds = 0.0f);
        bool IsAudioSourcePlaying(Entity entity) const;
        bool IsAudioRunning() const { return m_AudioRunning; } // Play or Simulate
        // A sound (a clip or an audio graph) played once (Audio.PlayOneShot): at a point (3D, the default Min / Max Distance) or as it is
        // (2D); played as soon as it is loaded. Stopped with the rest when Play ends.
        void PlayOneShot(AssetHandle sound, const glm::dvec3& position, float volume, bool spatial, uint64_t bus);
        // The same with every voice setting (distance curve, pitch, ...): Impact Sound and particle sounds.
        void PlayOneShot(AssetHandle sound, const AudioPlayDesc& desc);
        // A sound with a handle (C# Audio.Play; SceneSounds.cpp): the id is 0 when it did not start (no such sound, its limits); one
        // that is still loading starts once it is in. An id of a sound that ended finds nothing, and every call with it does nothing.
        struct GameSound
        {
            AssetHandle Sound = 0;
            AudioPlayDesc Desc;
            NoxAudio::AudioVoiceHandle Voice = 0;
            bool Loading = false;
            bool Paused = false;
        };
        uint64_t PlayGameSound(AssetHandle sound, const AudioPlayDesc& desc);
        GameSound* FindGameSound(uint64_t id);
        void StopGameSound(uint64_t id, float fadeOutSeconds);
        void StopAllGameSounds(float fadeOutSeconds);
        void SetGameSoundVolume(uint64_t id, float volume, float seconds);
        float GetGameSoundVolume(uint64_t id);
        void SetGameSoundPitch(uint64_t id, float pitch);
        float GetGameSoundPitch(uint64_t id);
        void SetGameSoundPosition(uint64_t id, const glm::dvec3& position);
        void SetGameSoundPaused(uint64_t id, bool paused);
        float GetGameSoundTime(uint64_t id);
        // The physical surface (Project Settings: Physical Surfaces) of what a ray hit (RayCastHit's HitEntity and Submesh): the body's
        // override (Rigidbody 3D > Physical Surface), else the hit material's (Material editor > Physical Surface), else "Default".
        std::string GetPhysicalSurface(Entity entity, int32_t submesh = -1);
        // A bone of the animator on `animatorEntity`, in world space. False: no such bone (or no skeleton yet).
        bool GetBoneWorldPosition(entt::entity animatorEntity, const std::string& bone, glm::dvec3& out);
        // An Audio Source's audio graph parameter (AudioSourceComponent.SetFloat / SetInt / SetBool): kept for its next Play this
        // session, and sent to its sound if it plays; a trigger parameter (Trigger) fires on the playing sound.
        void SetAudioSourceParameter(Entity entity, const std::string& name, const NodeGraphValue& value);
        void FireAudioSourceParameter(Entity entity, const std::string& name);

        // Syncs SplineComponent / SplineGraphComponent settings and advances SplineFollowerComponent entities by deltaTime (> 0).
        void StepSplines(float deltaTime);
        // Main thread: polls async SplineMeshComponent jobs, launches dirty spline mesh builds on JobSystem,
        // and syncs SplineInstancerComponent transient child entities.
        void SyncSplineGeometry(bool synchronous = false);

        // Navigation Mesh (NAV1-NAV3): 3D Recast + 2D Clipper2 + unified Detour runtime & DetourCrowd.
        std::shared_ptr<NavWorld> GetNavWorld() const { return m_NavWorld; }
        bool BakeNavMesh(bool async = false, bool saveAsset = false);
        void ClearNavMesh();
        bool LoadSavedNavMesh();
        void SaveWorldCellNavMeshes() const;
        bool IsNavMeshBakeInFlight() const;
    private:
        template<typename T>
        void OnComponentAdded(Entity entity, T& component);

        void OnPhysics2DStart();
        void OnPhysics2DStop();
        void OnPhysics2DComponentChanged(entt::registry& registry, entt::entity entity);

        void OnPhysics3DStart();
        void OnPhysics3DStop();

        // Frame graph (§5.3): Game Update systems, then (after BeginScene on the main thread) the submission systems.
        void RegisterSystems();
        void FlushPendingDestroy();
        void StartPendingScripts();
        void StartLateEntities(const std::vector<Entity>& entities); // spawned while the scene runs
        void RunUpdateSystems(Timestep ts, bool stepPhysics, bool stepAnimation);
        void RunSubmitSystems();
        // Main thread after each graph: deferred structural changes, then loads of assets the systems found unloaded.
        void ApplySyncPoint();
        void UpdateWorldTransformsNow(); // world transforms computed at once (before the physics makes its bodies)
        // Main thread after the update systems (§5.5): brings the renderer's GPU scene up to date with what changed.
        void SyncGpuScene();
        // EnTT signals of the components that decide a mesh entity's GPU instances.
        void OnMeshEntityChanged(entt::registry& registry, entt::entity entity);
        // Active / inactive (InactiveComponent): an entity switched, or moved under another parent, is queued; ApplyActiveChanges
        // brings InactiveInHierarchyComponent up to date below it and re-registers what changed (meshes, physics).
        void OnActiveChanged(entt::registry& registry, entt::entity entity);
        void ApplyActiveChanges();
        void RefreshActiveTree(entt::entity root);
        // EnTT signals of the 3D physics components: added or removed while the physics scene runs (Duplicate, a script's
        // AddComponent, the properties panel), the entity's body / character is made again after the update systems.
        void OnPhysics3DComponentChanged(entt::registry& registry, entt::entity entity);
        void SyncPendingPhysics3D();

        // Level streaming, at the start of a running frame: the volumes against the streaming source, the unloads, then the loads for
        // LevelStreamingBudgetMs.
        void UpdateLevelStreaming(const glm::dvec3* source, float deltaTime);
        struct StreamedLevel;
        void FinishLevelLoad(StreamedLevel& streamed, const std::vector<UUID>& created, const std::vector<UUID>& heldPhysics);
        void DestroyLevelEntities(AssetHandle level);
        // World partition: the copy of an edited world turned into in-memory cells and the cells around the sources loaded (Play /
        // Simulate start), then every frame the cells near a source wanted, the ones every source has left unloaded.
        void BeginWorldStreaming(const glm::dvec3* source);
        // `composedSources`: the sources' places from their transforms up the parents (before the first update: no world transforms).
        void UpdateWorldStreaming(const glm::dvec3* source, bool composedSources = false);
        // A streaming source: where, how far (times the grid's loading range), and whether the cells it reaches are activated or
        // only loaded (WorldStreamingSourceComponent; the camera activates).
        struct StreamingSource
        {
            glm::dvec3 Position{ 0.0 };
            float RangeScale = 1.0f;
            bool Activate = true;
        };
        void CollectStreamingSources(const glm::dvec3* source, std::vector<StreamingSource>& outSources, bool composed);
        // The cells of every grid (onlyGrid -1) or of one near the sources wanted -- activated where an activating source reaches them,
        // else loaded -- the ones all of them have left unloaded.
        void StreamWorldCells(const std::vector<StreamingSource>& sources, int32_t onlyGrid);
        void UpdateEditorHLODs(const glm::dvec3& camera);
        // HLODs whose cell is loaded and drawn are hidden (left out of the GPU scene), the others shown (SyncGpuScene).
        void UpdateHLODVisibility();
        // Streamed levels complete and ready are shown (SyncGpuScene, before the HLODs: no frame shows neither a cell nor its HLOD).
        void UpdateStreamedLevelVisibility();
        // The levels (asset handles, world cell IDs) with a mesh entity not registered with all its assets yet.
        void CollectLevelsNotReady(std::unordered_set<uint64_t>& outLevels) const;
        glm::dvec3 ComposedWorldPosition(Entity entity);
        void QueueWorldCellLoad(const WorldCellCoord& cell, bool activate = true);
        // A cell built from its file (or a Play session's text) into a scene of its own: the loader, a slice a frame.
        void StageWorldCell(StreamedLevel& streamed);
        // One cell's next step: building it (staged), then -- its target activated, its assets in or waited for long enough -- its
        // entities copied into this scene. Activated: complete (the caller finishes it, FinishLevelLoad).
        enum class CellStep { Busy, Activated, Failed };
        CellStep StepWorldCell(StreamedLevel& streamed, double budgetMs, float deltaTime, bool waitForAssets);
        bool ActivateWorldCellEntities(StreamedLevel& streamed, double budgetMs); // true once every staged entity is in
        // Out of the world: a cell activated (or being activated) whose target became Loaded, or that is unloaded.
        void RemoveWorldCellFromWorld(StreamedLevel& streamed);
        void DestroyWorldCellEntities(const WorldCellCoord& cell);
        void DispatchPhysics2DEvents();
        // OnTriggerEnter / Exit and OnCollisionEnter of this frame's 3D physics steps, to the scripts of both entities.
        void DispatchPhysics3DEvents(uint32_t ticks);
        // 2D (Scene2D.cpp, SceneTilemap.cpp)
        void UpdateSprites2D();
        bool UpdateCameras2D(float deltaTime);
        // Seen through the editor's camera (Edit, Simulate): the 2D cameras' zoom and the parallax layers' copies, nothing moves.
        void Update2DView();
        void ApplyCamera2DZoom();
        void ShowWorldMatrix(entt::entity entity, const glm::dmat4& world); // its children follow; its transform stays
        // `cameraPosition` null: the editor's view, the layers stay where they are placed and only show their copies.
        bool UpdateParallax2D(float deltaTime, const glm::dvec2* cameraPosition, const glm::vec2& viewSize);
        void SubmitTilemaps();
        void UpdateTilemapColliders();
        void CollectAssetReferences2D(std::unordered_set<AssetHandle>& outHandles) const;
        // After a copy of an entity's components: no Box2D bodies, animations from the start, tilemap cells of its own.
        static void Reset2DRuntimeState(entt::registry& registry, entt::entity entity);
        void OnSplineMeshDestroyed(entt::registry& registry, entt::entity entity);
        void OnSplineInstancerDestroyed(entt::registry& registry, entt::entity entity);

        // Systems (run as tasks).
        void UpdatePhysics2D();
        void UpdatePhysics3D();
        void UpdateAnimators();
        // One animator's step (a task of UpdateAnimators).
        void UpdateAnimator(entt::entity entity, AnimatorComponent& animator, float ts);
        // Places the entities with a BoneSocketComponent on their bone (after the animators).
        void UpdateBoneSockets();
        // Sequencer timelines (TimelinePlayerComponent): played in Play and Simulate from their start.
        void StartTimelines();
        void UpdateTimelines();
        void UpdateSplines();
        void UpdateNavigation();
        void PollAsyncNavMeshBake();
        void OnNavObstacleDestroyed(entt::registry& registry, entt::entity entity);
        void OnNavAgentDestroyed(entt::registry& registry, entt::entity entity);
        // cameraCuts: Camera Cut tracks switch the primary camera (Play only: the editor previews through its own camera).
        // `depth`: how deep in Sub-Timeline tracks (a timeline nesting itself stops at 8).
        void ApplyTimeline(Entity player, const Timeline& timeline, float time, bool cameraCuts = false, int depth = 0);
        // The event names the playhead passed from `from` to `to`, the Sub-Timelines' included.
        void CollectTimelineEvents(const Timeline& timeline, float from, float to, bool wrapped, std::vector<std::string>& out, int depth = 0);
        // The Audio tracks' sections at the player's time, its Sub-Timelines' included: started, kept, or stopped (paused, outside).
        void UpdateTimelineAudio(Entity playerEntity, TimelinePlayerComponent& player, const Timeline& timeline);
        void SubmitLights();
        void Submit2D();
        void SubmitLights2D();
        // Particle emitters (ParticleSystem.h): simulated every frame the scene steps (the editor's too), restarted by Play / Simulate.
        void StartParticles();
        void UpdateParticles();
        void SubmitParticles();
        // The Post Process Volume that applies at this frame's camera (Unbound, or the camera inside its box; the highest Priority),
        // handed to the renderer -- or none (its Renderer Settings apply).
        void SubmitPostProcess();
        // The scene's voxel world (VoxelWorldComponent; the first enabled one): built on a worker thread from the component's fields,
        // rebuilt when they change (the old world stays drawn until the new one is ready), handed to the renderer once ready
        // (SubmitVoxelWorld). Main thread, every frame (headless too: a dedicated server needs the collision). Its collision (VX4) is
        // built on a worker thread once the world is ready and goes to the physics scene while Play / Simulate runs; `wait` (Play /
        // Simulate start): the world and its collision are finished first, as a level load, so nothing falls through the ground.
        void UpdateVoxelWorld(bool wait = false);
        // Main thread, once a frame in Play: the fallen pieces age (gone after their lifetime) and settle back into the world (Pieces Settle).
        void UpdateVoxelPieces(float deltaTime);
        // A resting piece's voxels into the world where they lie (only into air, and only when one stands on a world voxel); false: not now.
        bool SettleVoxelPiece(Entity entity);
        VoxelPlaceHandler m_VoxelPlaceHandler;
        void UpdateVoxelCollision();
        static const VoxelWorldCacheEntry* FindCachedVoxelWorld(const Voxel::VoxelSceneWorldDesc& desc);
        static void RememberVoxelWorld(const std::shared_ptr<Voxel::VoxelSceneWorld>& world, const std::shared_ptr<Voxel::VoxelCollision>& collision);
        void SubmitVoxelWorld();
        // An endless world (VX6): the stream sources (world voxels), streaming, and the collision near them.
        std::vector<glm::dvec3> VoxelStreamSources() const;
        void UpdateVoxelStreaming(float collisionDistanceMeters, bool wait);
        // Before the first edit: this scene's own copy of the world and its collision (`editsLogged`: the editor's, whose edits go into
        // the component's log and the world's description).
        void MakeVoxelWorldEditable(bool editsLogged);
        // Audio (docs/plans/Audio_Architecture_Plan_2026.md): Play / Simulate start the Play On Start sources and stop every game voice at
        // the end; each frame the listener (an AudioListenerComponent, else the camera) and the playing sources' positions and
        // settings go to the AudioEngine, after the late update.
        void StartAudio();
        void StopAudio();
        void UpdateAudio(const glm::dmat4& cameraWorld);
        // Sounds from the frame's events: Impact Sounds from the contacts physics began, particle burst sounds.
        void PlayEventSounds();
        uint32_t m_EventSoundRandom = 0x2545F491u;
        void OnAudioSourceDestroyed(entt::registry& registry, entt::entity entity);

        const std::vector<glm::mat4>* GetBoneTransforms(entt::entity entity, const glm::dmat4& meshWorld);

        std::string MakeUniqueDuplicateName(const std::string& baseName);
    private:
        struct SystemFrameInput
        {
            float Timestep = 0.0f;
            bool StepPhysics = false;
            bool StepAnimation = false;
            uint32_t FixedTicks = 0; // the 3D physics' steps this frame (AdvanceTicks)
            float TickAlpha = 0.0f;  // how far into the next tick: bodies drawn between their last two poses
        };
        // Adds the frame's time to the tick accumulator: the ticks it holds now (scripts' OnFixedUpdate), counted for the physics
        // (RunUpdateSystems) and the tick number.
        uint32_t AdvanceTicks(float ts);

    private:
        entt::registry m_Registry;
        uint32_t m_ViewportWidth = 0, m_ViewportHeight = 0;
        float nearPlane, farPlane;

        std::unique_ptr<Physics2DWorld> m_Physics2D;
        std::unique_ptr<IPhysics3DScene> m_Physics3DScene;
        std::vector<std::string> m_Folders;
        std::set<std::string> m_CollapsedFolders;
        bool m_IsRunning = false;
        NetMode m_NetMode = NetMode::Standalone;
        uint32_t m_NetLocalClient = 0;
        bool m_TimelinesRunning = false; // Play or Simulate
        bool m_AudioRunning = false;     // Play or Simulate
        // One-shots asked for while their clip was loading (UpdateAudio plays them once it is in).
        struct PendingOneShot
        {
            AssetHandle Sound = 0;
            AudioPlayDesc Desc;
        };
        std::vector<PendingOneShot> m_PendingOneShots;
        bool StartOneShot(PendingOneShot& shot); // false: its sound is still loading
        // 3D one-shots playing: Audio Volumes keep filtering them while they play.
        struct OneShotVoice
        {
            NoxAudio::AudioVoiceHandle Voice = 0;
            glm::dvec3 Position{ 0.0 };
            AudioVoiceEnvironment Environment;
        };
        std::vector<OneShotVoice> m_OneShotVoices;
        // Where the Audio Volumes want a 3D sound at `position` heard by the listener now, and how fast it gets there.
        struct AudioEnvironment
        {
            AudioVoiceEnvironment Target;
            float FadeTime = 0.5f;
        };
        AudioEnvironment AudioEnvironmentAt(const glm::dvec3& position) const;
        std::unordered_map<uint64_t, GameSound> m_GameSounds;
        bool StartGameSound(GameSound& sound); // false: it does not play
        void UpdateGameSounds(const std::function<void(AudioVoiceEnvironment&, const AudioEnvironment&)>& blend);
        glm::dvec3 m_AudioListenerPosition{ 0.0 };
        // The acoustic scene (Steam Audio, SpatialAudio.h): the static meshes placed in it, by entity id; re-placed when one moves,
        // its mesh or materials change, removed when it goes.
        struct AcousticEntry
        {
            AssetHandle Mesh = 0;
            uint32_t FirstSubmesh = 0;
            uint32_t SubmeshCount = 0;
            glm::dmat4 World{ 1.0 };
            std::vector<NoxAudio::AcousticMaterial> Materials;
            bool Placed = false;
            uint64_t Seen = 0;
        };
        std::unordered_map<uint64_t, AcousticEntry> m_AcousticEntries;
        std::unordered_map<uint64_t, AssetHandle> m_AcousticBatches; // Acoustic Probe Volumes in the simulation: entity -> its baked data
        uint64_t m_AcousticFrame = 0;
        uint32_t m_AcousticMaterialVersion = 0;
        void UpdateAcousticScene();
    public:
        // The static meshes as the acoustic scene takes them (Acoustic Probe Volumes are baked against them). Returns how many were
        // left out because their mesh or materials are still loading.
        uint32_t GatherAcousticInstances(std::vector<AcousticInstance>& out);
    private:
        bool ResolveAcousticMaterials(entt::entity entity, std::vector<NoxAudio::AcousticMaterial>& outMaterials) const;
        std::chrono::steady_clock::time_point m_AudioLastUpdate{}; // (the volumes' blending runs on real time: also while paused)
        std::vector<UUID> m_PendingDestroy;
        std::vector<UUID> m_PendingScriptStart;
        std::vector<std::pair<UUID, std::string>> m_PendingScriptAdds; // (AddScript)
        uint32_t m_Repeat2DUpdate = 0;
        std::unordered_set<UUID> m_PendingPhysics3D;
        // Voxel pieces whose body is made again (dug: a new shape): their motion, given back once the body exists.
        std::unordered_map<UUID, std::pair<glm::vec3, glm::vec3>> m_PieceMotion;
        // A piece from its grid: its mesh and boxes made (again); false when it has no voxels left.
        bool RebuildVoxelPiece(Entity entity);
        Entity SpawnVoxelPiece(std::shared_ptr<Voxel::VoxelWorld> grid, const glm::dvec3& center, const TransformComponent& transform,
                               uint64_t key = 0, UUID id = 0, bool later = false);
        void OnVoxelPieceDestroyed(entt::registry& registry, entt::entity entity);
        glm::dmat4 VoxelPieceToWorldVoxels(Entity entity) const;
        std::vector<entt::entity> m_PendingActiveChanges;
        bool m_IsPaused = false;
        int m_StepFrames = 0;
        SimScheduler m_SimScheduler;
        GameClock m_Clock;
        // What was inside each 3D trigger after the last step (UUIDs, sorted), by the trigger's: entered and left are the differences.
        std::map<uint64_t, std::vector<uint64_t>> m_InsideTriggers3D;
        std::vector<PhysicsContact3D> m_FrameContacts3D; // contacts begun this frame (impact sounds, OnCollisionEnter)
        float m_FixedTimeAccumulator = 0.0f; // seconds into the next fixed tick (AdvanceTicks)
        uint32_t m_PendingTicks = 0;         // ticks the physics owes (AdvanceTicks -> RunUpdateSystems)
        uint64_t m_Tick = 0;
        bool m_AssetReferencesChanged = false;

        std::unordered_map<UUID, entt::entity> m_EntityMap;

        // Level streaming: the levels loaded or on their way, and the volume timers (UpdateLevelStreaming).
        struct StreamedLevel
        {
            AssetHandle Level = 0;              // the level asset, or a world cell's ID (WorldGrid::CellID)
            bool IsCell = false;
            WorldCellCoord Cell;
            std::string Name;                   // for the log
            std::unique_ptr<SceneLoader> Loader; // while loading
            std::vector<entt::entity> HeldPhysics2D; // the same for 2D bodies
            std::vector<UUID> HeldPhysics;      // 3D physics bodies made once the level is complete, not while its floor is missing
            bool Loaded = false;                // in the scene (a cell: activated)
            bool Failed = false;                // refused or unreadable: volumes leave it until the source has left them
            bool UnloadQueued = false;
            float OutsideTime = 0.0f;           // seconds no volume naming it has held the streaming source
            // Drawn (Unreal's ULevel::bRequireFullVisibilityToRender): until then its meshes are registered hidden, and once it is complete
            // and every one of them is registered with its assets (or MaxLevelShowWaitSeconds after completion), all show in one frame.
            bool Shown = false;
            std::chrono::steady_clock::time_point CompletedAt{};

            // World cells (§5.13.3): built into a scene of their own first (Loaded), then copied into this one (Activated).
            bool Activate = true;                 // the target: in the world, or only loaded
            bool Empty = false;                   // nothing to load (no file yet, or emptied in the editor): Loaded at once
            Ref<Scene> Staged;                    // loaded, not (yet) activated: nothing draws or simulates it
            std::vector<UUID> StagedEntities;     // in file order
            std::vector<AssetHandle> Assets;      // what the staged cell references, requested once it is built
            size_t AssetsReady = 0;               // how many of them have finished (in order)
            float AssetWait = 0.0f;               // seconds its activation has waited for them
            size_t ActivateNext = 0;              // the next staged entity copied into the world
            std::vector<UUID> ActivatedEntities;  // copied so far
            // Its costs (WorldStreamingCounters), from the request that staged it.
            std::chrono::steady_clock::time_point Requested{};
            double ReadMs = 0.0, BuildMs = 0.0, ActivateMs = 0.0;
            uint32_t BuildSteps = 0, ActivateSteps = 0;
            bool Cooked = false;
        };
        std::vector<StreamedLevel> m_Levels;
        std::vector<glm::dvec3> m_ExtraStreamingSources;
        WorldPartition m_World;
        // Play / Simulate of an edited world: the cells the editor had loaded stay in the world as the session begins, and this is
        // each as it was then (its entities, every component, in a scene of their own): streamed out and back, it is built from
        // here -- unsaved changes included -- with a copy, not a text round trip.
        struct WorldCellSnapshot
        {
            Ref<Scene> Entities;
            std::vector<UUID> Order; // roots, each before its children
        };
        std::map<WorldCellCoord, WorldCellSnapshot> m_WorldSnapshots;
        // These entities of another scene copied into this one (same IDs, every component).
        void CopyEntitiesFrom(Scene& source, const std::vector<UUID>& ids);

        // Sub-levels (L1).
        std::vector<SubLevel> m_SubLevels;
        AssetHandle m_CurrentLevel = 0;
        bool m_SubLevelEditing = false; // the editor's scene: new roots go into the current level, a detached entity keeps its level
        // A hidden sub-level's entities, kept aside in a scene of their own (Order: roots, each before its children).
        struct SubLevelStash
        {
            Ref<Scene> Entities;
            std::vector<UUID> Order;
            std::vector<UUID> Roots;
        };
        std::map<AssetHandle, SubLevelStash> m_HiddenSubLevels;
        // Play / Simulate: a streamed sub-level as edited (its entities, every component), loaded from here by LoadLevel.
        std::map<AssetHandle, SubLevelStash> m_LevelSnapshots;
        bool ReadSubLevelEntities(AssetHandle level); // the level's file read into this scene, its roots tagged
        void StartLevelLoad(StreamedLevel& streamed); // from the editor's copy (m_LevelSnapshots) or its file
        void LoadAlwaysLoadedSubLevels();
        void HideSubLevel(AssetHandle level);
        void ShowSubLevel(AssetHandle level);
        void TagLevelTree(Entity root, AssetHandle level); // LevelComponent on the root and everything under it (0: removed)
        // Roots (no parent) moved by `transform` in world space (their trees follow).
        static void TransformRoots(const std::vector<Entity>& roots, const glm::dmat4& transform);
        // The trees of the given roots as IDs, each before its children.
        static std::vector<UUID> TreeOrder(Scene& scene, const std::vector<Entity>& roots);
        // A built cell's references requested (Loaded: in when it activates).
        void RequestWorldCellAssets(StreamedLevel& streamed);
        bool m_WorldStreaming = false; // Play / Simulate of a world: cells follow the streaming sources
        WorldStreamingCounters m_WorldStreamingCounters;
        bool m_ShowHLODs = true;       // editing: the HLOD grid streams around the editor camera
        std::vector<StreamingSource> m_StreamingSources;

        // Frame graph
        NoxTasks::SystemGraph m_UpdateSystems{ "Scene Update" };
        NoxTasks::SystemGraph m_SubmitSystems{ "Scene Submit" };
        // SubmitVoxelWorld: the world drawn, the one being built, and builds abandoned before they finished (kept until their thread
        // ends, so a changed field never waits for an old build). Shared with the scene Play copies.
        std::shared_ptr<Voxel::VoxelSceneWorld> m_VoxelWorld;
        std::shared_ptr<Voxel::VoxelSceneWorld> m_VoxelWorldBuilding;
        std::vector<std::shared_ptr<Voxel::VoxelSceneWorld>> m_VoxelWorldsRetiring;
        int32_t m_VoxelWorldEntity = -1; // the component's entity (the chunk meshes' instances are its)
        // The world's collision (shared with Play), and the one in the physics scene now (its bodies' material ids are its world's).
        std::shared_ptr<Voxel::VoxelCollision> m_VoxelCollision;
        std::shared_ptr<Voxel::VoxelCollision> m_VoxelCollisionInPhysics;
        bool m_VoxelWorldEditable = false; // this scene's own copy (ApplyVoxelBrush)
        bool m_VoxelWorldEditsLogged = false; // ... made by the editor's Voxel Brush: its description holds the edit log (the cache may keep it)
        std::unique_ptr<Voxel::VoxelDebris> m_VoxelDebris; // the edits' debris (VX5 part 4b; while the game runs)
        // Endless worlds' collision near the players (VX6): the build in flight, its near set's key, the edits made since its snapshot,
        // and each chunk's triangles' hash in the physics scene (what changed is sent).
        std::shared_ptr<Voxel::VoxelCollision> m_VoxelNearBuild;
        // ... and then its chunks other than the physics scene's with their shapes (they point into the build's triangles).
        struct VoxelNearSnapshot; // before it: the chunks' copy, a few a frame
        std::unique_ptr<VoxelNearSnapshot> m_VoxelNearSnapshot;
        std::future<void> m_VoxelNearRelease; // the collision before, freed off the frame
        struct VoxelNearShapes;
        std::unique_ptr<VoxelNearShapes> m_VoxelNearShapes;
        // An edit's chunk shapes, made on worker threads (tens of milliseconds a chunk) and put into the physics scene a few frames later;
        // the pieces that came loose wait for them with their bodies: until then the old ground is still where they are.
        struct VoxelEditShapes;
        std::unique_ptr<VoxelEditShapes> m_VoxelEditShapes;
        VoxelEditShapes& VoxelEditQueue();
        void UpdateVoxelEditShapes();
        void DropVoxelEditShapes();
        // A piece's mesh and boxes from its voxels (any thread), and into its entity.
        struct VoxelPieceBuild;
        static VoxelPieceBuild BuildVoxelPiece(const Voxel::VoxelWorld& grid, const glm::dvec3& center, const Voxel::VoxelSceneWorld& world);
        void ApplyVoxelPieceBuild(Entity entity, VoxelPieceBuild&& build);
        void BuildVoxelPieceLater(Entity entity);
        void FinishVoxelPiece(Entity entity); // (its build in flight, if any, in now)
        uint64_t m_VoxelNearKey = 0, m_VoxelNearBuildKey = 0;
        uint64_t VoxelModelRevision(const Voxel::VoxelWorldGen& generator, const std::filesystem::path& folder);
        uint64_t m_VoxelModelTimes = 0; // (0: not looked yet)
        std::chrono::steady_clock::time_point m_VoxelModelsNextLook{};
        // The columns (x, z chunk) the endless world's collision covers -- those of its chunks (the applied build), and the build in
        // flight's; bodies and characters outside wait in place (UpdateVoxelSuspension).
        ankerl::unordered_dense::set<uint64_t> m_VoxelNearColumns, m_VoxelNearBuildColumns;
        ankerl::unordered_dense::set<uint32_t> m_VoxelSuspendedBodies, m_VoxelSuspendedCharacters;
        void UpdateVoxelSuspension();
        struct VoxelEditBox
        {
            glm::ivec3 Min{ 0 }, Max{ 0 };
            std::vector<glm::ivec3> Changed, Loaded;
        };
        std::vector<VoxelEditBox> m_VoxelNearBuildEdits; // edits since the build's snapshot: applied to its result before it is used
        ankerl::unordered_dense::map<uint64_t, uint64_t> m_VoxelPhysicsHashes;
        entt::entity m_VoxelCollisionOwner = entt::null;
        // The world as chunk meshes while Renderer Settings > Voxel Primary Visibility is Chunk Meshes (SyncGpuScene; shared with Play).
        std::shared_ptr<VoxelChunkMeshes> m_VoxelChunkMeshes;
        std::shared_ptr<VoxelChunkMeshes> m_VoxelGlass; // the glass voxels beside Brick Boxes / Compute Rays (null: the world has had none)
        std::unique_ptr<InstanceBatches> m_InstanceBatches; // scripts' instance batches (SyncGpuScene registers them)
        std::shared_ptr<VoxelFarLandMeshes> m_VoxelFarLand; // the land beyond an endless world's View Distance (shared with Play)
        std::chrono::steady_clock::time_point m_VoxelStreamSlowLog{}; // (a slow streaming step logged at most once a second)
        SystemFrameInput m_FrameInput;
        double m_TileAnimationTime = 0.0; // seconds animated tiles ran (SubmitTilemaps): one clock, so every map's water moves together
        NoxTasks::WorkerLocal<EntityCommandBuffer> m_CommandBuffers;
        NoxTasks::WorkerLocal<std::vector<AssetHandle>> m_MissingAssets;

        // GPU scene registration: the renderer's instances of each mesh entity (one per drawn submesh).
        struct MeshRegistration
        {
            std::vector<uint32_t> Instances;
            bool Skinned = false;
            bool Morphed = false; // an instance has morph targets: its weights are handed over every frame
            bool Parameterized = false; // material parameters (MaterialComponent::Parameters): its records are refreshed every frame
            bool FirstPerson = false; // MeshComponent::FirstPerson: placed again every frame, around the camera
            bool Hidden = false; // its streamed level is not shown yet (StreamedLevel::Shown)
        };
        uint64_t m_SceneID = 0;
        std::unordered_map<entt::entity, MeshRegistration> m_MeshRegistrations;
        std::vector<entt::entity> m_SkinnedMeshEntities;
        std::vector<entt::entity> m_MorphedMeshEntities;
        std::vector<entt::entity> m_ParameterizedMeshEntities;
        std::vector<entt::entity> m_FirstPersonMeshEntities;
        std::vector<const std::vector<glm::mat4>*> m_SkinnedBones; // SyncGpuScene: each skinned mesh's joint matrices this frame
        static constexpr uint32_t SkinnedMeshesPerTask = 8;
        // UpdateAnimators: the animators by node table (SharesNodeTable, Key: the table's first node), and where each group starts.
        struct AnimatorTask
        {
            bool SharesNodeTable = false;
            uint64_t Key = 0; // the table's first node, else the entity
            entt::entity Entity = entt::null;
        };
        static constexpr uint32_t AnimatorGroupsPerTask = 2;
        std::vector<AnimatorTask> m_AnimatorOrder;
        std::vector<uint32_t> m_AnimatorGroups;
        std::vector<entt::entity> m_PendingMeshEntities; // (re)registered at the next sync
        // Animated characters held back until their animation can pose them (AnimationGraphInstance::IsPoseReady): since when.
        std::unordered_map<entt::entity, std::chrono::steady_clock::time_point> m_AnimationWaits;
        NoxTasks::WorkerLocal<std::vector<entt::entity>> m_MovedEntities; // world transform changed (transform propagation)
        struct SplineGeometryState;
        std::unique_ptr<SplineGeometryState> m_SplineGeometry;
        std::shared_ptr<NavWorld> m_NavWorld;
        bool m_NavDirtyFromVoxelEdit = false;

        // Allow the Entity class to access m_Registry to add/get components
        friend class Entity;
        friend class SceneSerializer;
        friend class SceneHierarchyPanel;

        Renderer* m_renderer = nullptr;
        Renderer2D* m_renderer2D = nullptr;
        std::unique_ptr<GameUIManager> m_GameUI;

        friend class GameUIManager;
    };
}
