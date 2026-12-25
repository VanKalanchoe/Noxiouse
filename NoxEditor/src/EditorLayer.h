#pragma once

#include <array>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "EditorHistory.h"
#include "EditorViewport.h"
#include "GamePackager.h"
#include "Panels/ContentBrowserPanel.h"
#include "Panels/InspectorPanel.h"
#include "Panels/OutputLogPanel.h"
#include "Panels/AssetEditor.h"
#include "Panels/LevelsPanel.h"
#include "Panels/MixerPanel.h"
#include "Panels/ProfilerPanel.h"
#include "Panels/RenderGraphPanel.h"
#include "Panels/PreviewScene.h"
#include "Panels/TilePalettePanel.h"
#include "Panels/WorldPartitionPanel.h"
#include "Panels/ProjectSettingsPanel.h"
#include "Panels/RendererSettingsPanel.h"
#include "Panels/NodeGraph/NodeGraphEditor.h"
#include "EditorCommands.h"
#include "EditorSelection.h"
#include "Panels/SceneHierarchyPanel.h"
#include "ProjectManager/ProcessLauncher.h"
#include "ScriptBuilder.h"
#include "StreamingTestWorld.h"
#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Asset/PrimitiveShapes.h"
#include "NoxCore/Core/Layer.h"
#include "NoxCore/Events/InputEvents.h"
#include "NoxCore/Core/Ref.h"
#include "NoxCore/Renderer/Texture2D.h"
#include "NoxCore/Network/NetSession.h"
#include "NoxCore/Renderer/EditorCamera.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Scene/SceneLoader.h"
#include <NoxUI/Layout/UIWindow.h>
#include <NoxUI/Widgets/UIMenu.h>

namespace Nox::Mcp
{
    class McpEditor;
}

namespace NoxUI
{
        class UIDockSpace;
        class UIButton;
        class UIDrawerHost;
        class UIElement;
        class UIImage;
        class UILabel;
        class UIStackBox;
        class UIWindow;
    }

namespace Nox
{
    class Renderer;
    class Renderer2D;
    class Scene;


    class EditorLayer : public Layer
    {
    public:
        explicit EditorLayer(std::filesystem::path projectFile = {}, bool createBasicScene = false);
        ~EditorLayer() override;

        void OnUpdate(Timestep ts) override;
        void OnEvent(Event& event) override;

    private:
        enum class SceneState
        {
            Edit = 0,
            Play = 1,
            Simulate = 2
        };

        // Blocking (the start-up loop, before the editor runs); the menus use the Async ones (the dialog does not stop the editor).
        bool NewProject();
        bool OpenProject();
        void NewProjectAsync();
        // File > Save All: the scene, the asset editors, materials edited in the Inspector, the mixer.
        void SaveAll();
        void OpenProjectAsync();
        bool OpenProject(const std::filesystem::path& path);
        bool OpenStartupProject(const std::filesystem::path& failed = {});
        void OpenProjectManager();

        void NewScene();
        void OpenScene(AssetHandle handle);
        void FinishSceneLoad();
        // `then` runs once the scene is written or not (an untitled scene asks for its name first, without stopping the editor).
        void SaveScene(std::function<void(bool saved)> then = {});
        void SaveSceneAs(std::function<void(bool saved)> then = {});
        bool SaveSceneTo(std::filesystem::path path);
        // Unsaved work (the scene, open graphs, the mixer): asked about before what would drop it -- Save (then go on), Don't Save
        // (the edits are dropped: graphs go back to their files; then go on), Cancel. `action` names what would happen ("opening
        // the project"); `scope` is what the action drops (a new scene drops the scene, not an open graph's edits). Without
        // unsaved work in scope it goes on at once.
        enum UnsavedScope : uint32_t { UnsavedScene = 1, UnsavedAssets = 2, UnsavedMixer = 4, UnsavedAll = 7 }; // (assets: the open asset editors)
        void ConfirmUnsavedChanges(const std::string& action, std::function<void()> proceed, uint32_t scope = UnsavedAll);
        bool HasUnsavedChanges(uint32_t scope = UnsavedAll) const;
        // Save / Don't Save / Cancel: the dialog every unsaved-changes question uses.
        void ShowSaveChangesDialog(const std::string& text, std::function<void()> save, std::function<void()> dontSave);
        void UpdateSceneDirtyState();
        // The scene the editor shows changed (opened, Play / Stop, undo put another copy back): the selection and the panels follow.
        void SetSceneContext(const Ref<Scene>& scene);
        void SerializeScene(const Ref<Scene>& scene, const std::filesystem::path& path);

        void CreateBasicScene();
        void Create2DScene(); // the 2D template's (Entities2D::BuildTemplate), as CreateBasicScene
        // The Basic template's input (Unreal's templates' IA_ / IMC_ assets): Input/IA_Move, IA_MouseLook, IA_GamepadLook, IA_Fly,
        // IA_Fast, IA_LookHold and IMC_Default (the project's default context), made once -- the starting set for the game's own player (FlyCamera reads the keys directly, like the editor camera).
        void CreateBasicInput();
        void CreateShape(PrimitiveShape shape, const std::string& folder = {});
        void PlaceAssets(const std::vector<AssetHandle>& handles, const glm::dvec3& point, const std::string& folder);
        void FocusOnEntity(Entity entity);
        void SnapSelectionToFloor();
        void SnapSelectionToGrid();
        AssetHandle GetShapeAsset(PrimitiveShape shape);
        // The Basic template's floor material (Unreal's WorldGridMaterial): a grid texture made here (1 m squares, 10 cm lines) laid out
        // in world space by a material graph (World Position / 1 m -> Texture Sample), so it stays true however the floor is scaled. In the
        // project's Materials/WorldGrid/ (the project's own, shipped like any of its assets); 0 when it could not be made.
        AssetHandle GetWorldGridMaterial();
        AssetHandle RegisterSceneAsset(const std::filesystem::path& scenePath);
        void AdoptStartSceneIfNone(const std::filesystem::path& scenePath);
        void ApplyBasicSceneView();
        void CaptureProjectThumbnail();

        void SaveEditorCameras();
        bool RestoreEditorCameras();
        void BuildScriptsIfNeverBuilt();
        std::string CustomLitSignature() const;
        void PollCustomLitShaders();
        void WriteMaterialShaderEditorSettings();

        void UpdateHistory();
        void Undo();
        void Redo();
        void RestoreHistoryState(const std::string& text);
        void UnloadUnusedAssets();

        void OnScenePlay();
        void OnSceneSimulate();
        void OnSceneStop();
        void OnScenePause();

        enum class PlayNetMode : uint8_t { Standalone = 0, ListenServer, Client };
        struct PlayNetSettings
        {
            PlayNetMode Mode = PlayNetMode::Standalone;
            int Players = 2;
            int Emulation = 0;
            int Port = Net::DefaultPort;
            bool SaveWithoutAsking = false;
            bool DebugTrace = false;
        };
        std::filesystem::path EditorSceneAssetPath() const;
        AssetHandle EditorSceneHandle() const;
        void BeginMultiplayerPlay();
        void StartPlayScene(Scene::NetMode netMode);
        void EndMultiplayerPlay();
        bool LaunchPlayer(const std::vector<std::string>& arguments, bool console, const char* what);
        void ShowPlaySettingsOverlay(NoxUI::UIElement* anchor);
        void ShowSaveAndPlayOverlay();

        enum class ViewportLayout { One = 0, TwoSideBySide, TwoStacked, Three, Four };
        void ApplyViewportLayout(ViewportLayout layout);
        int m_LastViewportLayout = 0; // (the layout last picked; one viewport at start; the tool strip shows its picture while the viewports match it)
        void OpenViewport(int index);
        void CloseViewport(int index);
        void ActivateViewport(int index);
        void SyncViewportTabBars();
        int HoveredViewport() const;
        int OpenViewportCount() const;
        void SubmitExtraViewports(Timestep ts);
        void SyncCameraProxyMeshes();
        // A viewport slot shows its picture (the renderer's own view while it is in use, else its extra view) with its bar on top.
        void SetViewportSlotContent(int index, const Ref<NoxUI::UIElement>& host);
        // The viewport in use's view mode and Show flags onto the renderer's own view (every frame).
        void ApplyActiveViewportView();
        void SyncViewportBars();
        void LoadViewportPrefs();
        void SaveViewportPrefs() const;

        void SetViewMode(EditorViewMode mode);
        void UpdateView2D(bool cameraRestored); // a scene was opened: the 2D view for a 2D one (Editor2D.h)
        int GridPlaneAxis() const;
        void SyncOrthoRenderSettings(bool wasOrthographic);
        void OnOverlayRender();
        void DrawWorldGrid();
        void DrawReferenceFigure(const glm::dvec3& worldPosition);
        void DrawPhysicsColliders3D();
        void RefreshStatusBar();
        void OpenProfilerWindow();    // (Window > Profiler; the status bar's Profiler button)
        void OpenRenderGraphWindow(); // (Window > Render Graph; the status bar's Render Graph button)
        void RefreshToolBar();
        void RefreshDocumentTabs();
        void RefreshSceneLoadOverlay();

        void BuildUI(bool loadSavedLayout = true);

        // The layout files live with the project (<Project>/Saved/Layout, like Unreal's Saved/Config): every project keeps its own,
        // nothing in the engine's folder is written. Reset Layout runs at the start of the next frame (not inside the menu's click).
        std::filesystem::path LayoutDirectory() const;
        void SaveLayoutFiles();
        void ResetLayout();
        // The Content Browser and the Output Log live in the drawer (Unreal's Content Drawer: slides up over the viewport from the
        // status bar, Ctrl+Space / `) until "Dock in Layout" docks them as tabs under the viewport.
        enum class DrawerPage : uint8_t { None = 0, Content, Log };
        void ShowPage(DrawerPage page);   // the drawer opened on it, or its docked tab brought to the front
        void ToggleDrawer(DrawerPage page);
        void OpenDrawer(DrawerPage page);
        void CloseDrawer();
        bool IsDrawerOpen() const;
        void DockPage(DrawerPage page);   // "Dock in Layout"
        void UndockPage(DrawerPage page); // back into the drawer
        void ShowOutputLog() { ShowPage(DrawerPage::Log); }
        bool IsPanelDocked(const std::string& title) const;

        // Entities from the hierarchy as a .nprefab in `relativeFolder` (the dragged one, or the selection it is part of).
        AssetHandle CreatePrefab(UUID dragged, const std::filesystem::path& relativeFolder);

        // Prefab Mode (F1, EditorLayerPrefab.cpp): the prefab's entities as a scene of their own, edited in isolation (double-click a
        // prefab). The level waits aside -- its history, unsaved state, camera and assets kept -- and comes back on Exit. Save writes
        // the .nprefab (a variant: its changes to its base), reloads the asset and spawns the level's instances again. Ctrl+S saves
        // the prefab; Play, Simulate, the level's panels and HLOD builds wait; leaving with changes asks Save / Don't Save / Cancel.
        void OpenPrefabMode(AssetHandle prefab);
        bool SavePrefabMode();
        void UpdatePrefabMode();
        // A prefab's Create Variant: "<Base> Variant" next to it.
        AssetHandle CreateVariant(AssetHandle base, const std::filesystem::path& relativeFolder);
        // Replace References: asks about unsaved asset editors, rewrites the files, reads the loaded users again, respawns the open
        // scene's instances of rewritten prefabs and replaces the asset in the open scene (one undo step).
        void ReplaceReferences(AssetHandle from, AssetHandle to);
        void ApplyReplaceReferences(AssetHandle from, AssetHandle to);
        // A toast at the bottom right (above the status bar).
        void Notify(NoxUI::UINotificationSeverity severity, std::string title, std::string message = {});

        Renderer* m_Renderer = nullptr;
        Renderer2D* m_Renderer2D = nullptr;

        Ref<Scene> m_EditorScene;
        Ref<Scene> m_ActiveScene;
        std::filesystem::path m_EditorScenePath;
        Scope<SceneLoader> m_SceneLoad;
        AssetHandle m_SceneLoadHandle = 0;

        EditorCamera m_EditorCamera;
        SceneState m_SceneState = SceneState::Edit;

        static constexpr int kMaxViewports = 4;
        struct ViewportSlot
        {
            const char* Title = "Viewport";
            bool Open = false;
            bool CameraSet = false;
            EditorCamera Camera;
            glm::uvec2 Size = { 0, 0 };
            bool Hovered = false;
            bool Submitted = false;

            uint32_t ShowFlags = Renderer::ExtraViewOutline;
            bool ShowGrid = true;
            int ResolutionIndex = 0;
            bool Realtime = true;
            bool ShowCameraPosition = false;

            glm::mat4 DrawnViewProjection{ 0.0f };
            glm::uvec2 DrawnSize{ 0, 0 };
            uint32_t DrawnFlags = 0;
            size_t DrawnHistory = SIZE_MAX;
            size_t DrawnSelection = 0;
            float SinceDrawn = 0.0f;
        };
        std::array<ViewportSlot, kMaxViewports> m_Viewports;
        int m_ActiveViewport = 0;

        PlayNetSettings m_PlayNet;
        std::unique_ptr<Net::NetSession> m_PlaySession;
        std::vector<std::unique_ptr<ChildProcess>> m_PlayProcesses;
        bool m_PlayWaitingForServer = false;
        bool m_PlaySessionEnded = false;
        bool m_OpenSaveAndPlay = false;

        struct OrthoSavedSettings
        {
            bool Valid = false;
            bool Dlss = false;
            bool RayTracing = false;
            bool PathTracing = false;
        } m_OrthoSaved;

        EditorHistory m_History;
        bool m_HistoryCheckRequested = false;
        bool m_TimelinePreviewWasOn = false; // (UpdateHistory: a check when a timeline preview ends)
        // The scene changed since it was opened or saved: an undo step was taken (or one undone / redone) since then.
        bool m_SceneDirty = false;
        bool m_SceneCleanPending = true; // set on open / new / save: the history position then is the clean one
        size_t m_HistoryPositionSeen = 0;
        std::string m_WindowTitleShown;

        ScriptBuilder m_ScriptBuilder;
        Scope<StreamingTestWorldGenerator> m_TestWorldGeneration;
        // File > Package Game / Server, Create > Streaming Test World (EditorLayerDialogs.cpp).
        void ShowPackageDialog(bool server);
        // File > Save Project as Template...: copies the project into the user templates the Project Manager lists.
        void ShowSaveTemplateDialog();
        void ShowStreamingTestWorldDialog();
        void CancelStreamingTestWorld();
        // The MCP server (EditorLayerMcp.cpp; NoxEditor's tools through Mcp::EditorContext). An MCP edit names the next undo step.
        std::string m_HistoryExternalStep;
#if NOX_WITH_MCP
        void CreateMcpServer();
        void UpdateMcpServer();
        void DestroyMcpServer();
        std::vector<NoxUI::UIMenuItem> BuildMcpMenu();
        std::unique_ptr<Mcp::McpEditor> m_Mcp;
#endif
        PackageSettings m_PackageSettings;
        // The package running or last run (File > Package Game / Package Server, MCP package_game): on a worker, the editor keeps
        // running; OnUpdate announces its end once (PollPackageJob).
        std::chrono::steady_clock::time_point m_OpenStarted; // the constructor's start (the Project Manager's click)
        bool m_OpenTimingLogged = false;
        // File > Project Manager (OpenProjectManager): the destructor closes the project but keeps the .NET runtime for the next one.
        bool m_ReturningToProjectManager = false;
        std::shared_ptr<PackageJob> m_PackageJob;
        bool m_PackageAnnounced = true;
        void PollPackageJob();
        std::shared_ptr<PackageJob> StartPackageJob(const PackageSettings& settings, std::string& error);
        std::string m_PackageOutputText;
        StreamingTestWorldGenerator::Settings m_TestWorldSettings = [] { StreamingTestWorldGenerator::Settings s; s.TargetGigabytes = 2.0f; return s; }();
        std::optional<glm::dvec3> m_FocusOnOpen;

        bool m_CreateBasicScene = false;
        bool m_ApplyBasicSceneView = false;
        bool m_ThumbnailPending = false;
        float m_ThumbnailTimer = 0.0f;

        float m_CustomLitPollTimer = 0.0f;
        std::string m_CustomLitSignature;

        bool m_UnloadUnusedAssetsRequested = false;
        std::chrono::steady_clock::time_point m_LastUnloadSweep{};
        std::unordered_set<AssetHandle> m_EditorSceneReferences;
        bool m_EditorSceneReferencesValid = false;

        float m_StatusRefreshTimer = 0.0f;
        float m_FpsAccumulator = 0.0f;
        uint32_t m_FpsFrames = 0;

        std::array<Ref<NoxUI::UIElement>, kMaxViewports> m_ViewportSlotRoots;
        Ref<NoxUI::UIDockSpace> m_ViewportDockSpace;
        Ref<NoxUI::UIElement> m_ActiveViewportHost;
        Ref<NoxUI::UIImage> m_ViewportImage;
        Ref<ViewportCanvas> m_ViewportCanvas;
        std::array<Ref<NoxUI::UIElement>, kMaxViewports> m_ExtraViewportHosts;
        std::array<Ref<NoxUI::UIImage>, kMaxViewports> m_ExtraViewportImages;
        std::array<Ref<ExtraViewportCanvas>, kMaxViewports> m_ExtraViewportCanvases;
        ViewportToolState m_ViewportTools;
        ViewportToolStrip m_ToolStrip;                                     // the tools above the viewports (all of them)
        std::array<ViewportHeaderBar, kMaxViewports> m_ViewportBars;        // each viewport's own bar
        std::array<Ref<NoxUI::UIElement>, kMaxViewports> m_ViewportBarRoots;
        Ref<NoxUI::UIElement> m_ToolStripRoot;
        Entity m_HoveredEntity;
        AssetHandle m_CameraProxyMesh = 0;
        const Scene* m_CameraProxyScene = nullptr;
        std::unordered_map<uint32_t, std::vector<uint32_t>> m_CameraProxyInstances;

        // The document tabs (the scene + open asset editors) sit in the viewports' top row while the scene is shown
        // (m_ViewportTabsSlot) and in a row above the asset editor while one is shown (m_AssetTabRow); RefreshDocumentTabs moves
        // the one strip between the two.
        Ref<NoxUI::UIStackBox> m_DocumentTabsBox;
        Ref<NoxUI::UIStackBox> m_ViewportTopRow;
        Ref<NoxUI::UIStackBox> m_ViewportTabsSlot;
        Ref<NoxUI::UIStackBox> m_AssetTabRow;
        Ref<NoxUI::UIOverlayBox> m_WorkspaceHost;
        std::string m_LastSceneTabLabel;

        Ref<NoxUI::UIStackBox> m_ToolBar;          // the play controls' pill, centred in the menu bar's row
        Ref<NoxUI::UIButton> m_PlayBtnWrap;
        Ref<NoxUI::UIButton> m_SimulateBtnWrap;
        Ref<NoxUI::UIButton> m_PauseBtnWrap;
        Ref<NoxUI::UIButton> m_StepBtnWrap;
        Ref<NoxUI::UIButton> m_PlaySettingsCogBtn;
        Ref<NoxUI::UILabel> m_PlayNetStatusLabel;
        struct PrefabModeState
        {
            bool Active = false;
            AssetHandle Prefab = 0;
            std::string Name;
            bool Variant = false;                 // the scene holds an instance of its base carrying the variant's changes
            UUID Root = 0;                        // the prefab's root entity in the prefab scene
            std::vector<UUID> PreviewEntities;    // the light it is seen in (the level's sun and sky): never saved
            int FramePending = 0;                 // frames until the camera frames the prefab (it spawns over a frame or two)
        };
        PrefabModeState m_PrefabMode;
        struct ParkedDocument
        {
            uint64_t Id;
            Ref<Scene> World;
            std::filesystem::path Path;
            EditorHistory History;
            EditorCamera Camera;
            PrefabModeState Prefab;
            bool Dirty;
            bool CleanPending;
            size_t Position;
            std::vector<UUID> Selected;
        };
        std::vector<ParkedDocument> m_Parked;
        uint64_t m_DocumentId = 1, m_NextDocumentId = 2;
        struct DocumentItem
        {
            std::string Key, Label, Type, Icon;
            bool Dirty;
            uint64_t Id;
            AssetHandle Asset;
        };
        std::vector<DocumentItem> m_Items;
        Ref<NoxUI::UIElement> m_TabScroller, m_TabPicker;
        void ParkDocument();
        void ActivateDocument(uint64_t id, bool keep = true);
        void CloseDocument(uint64_t id);
        void SaveDirtyDocuments(std::function<void()> done);
        void SelectItem(DocumentItem item);
        void ShowDocuments();
        void SaveWorkspace();
        void RestoreWorkspace();
        void TickWorkspace();
        bool m_WorkspacePending = false, m_WorkspaceWritable = true;
        std::vector<AssetHandle> m_Reopen;
        size_t m_ReopenIndex = 0;
        bool m_KeepUntitled = false;
        AssetHandle m_Resume = 0;
        int m_RestorePolicy = 0;
        bool m_SavingAs = false;

        Ref<NoxUI::UIElement> m_SceneLoadBanner;
        Ref<NoxUI::UILabel> m_SceneLoadTitleLabel;
        Ref<NoxUI::UILabel> m_SceneLoadStageLabel;
        Ref<NoxUI::UIElement> m_SceneLoadProgressFill;

        Ref<NoxUI::UILabel> m_FpsLabel;
        Ref<NoxUI::UIElement> m_StatusBar;
        Ref<NoxUI::UIElement> m_StatusActivity; // left: Ready / loading / streaming / importing / building
        Ref<NoxUI::UIElement> m_StatusCounts;   // beside the Output Log tab: warnings and errors in the log (click: the Output Log)
        Ref<NoxUI::UIButton> m_StatusSaveState; // right end: All saved / Unsaved (click: Save All)
        bool m_ResetLayoutRequested = false;
        bool m_LayoutBuilt = false;
        uint64_t m_SavedMainDockVersion = 0;
        uint64_t m_SavedViewportDockVersion = 0;
        float m_LayoutAutoSaveTimer = 0.0f;
        bool m_LayoutAutoSavePending = false;
        uint64_t m_LastScriptBuildNotified = 0;
        void OpenAsset(AssetHandle handle);
        // Asset editors (E6): which editor opens which asset type is registered once (RegisterAssetEditors); the manager owns
        // the open windows, asks before one with unsaved edits closes and ends an editor whose window is gone.
        void RegisterAssetEditors();
        AssetEditorManager m_AssetEditors;

        // Window > Renderer Settings (this session's rendering) and Window > Project Settings (what the project keeps); floating
        // windows, updated while open (R1).
        RendererSettingsPanel m_RendererSettings;
        ProjectSettingsPanel m_ProjectSettings;
        LevelsPanel m_LevelsPanel;          // Window > Levels (L1)
        WorldPartitionPanel m_WorldPartitionPanel; // Window > World Partition (L1)
        TilePalettePanel m_TilePalette;            // Window > Tile Palette
        MixerPanel m_MixerPanel;                   // Window > Mixer (A1)
        ProfilerPanel m_ProfilerPanel;             // Window > Profiler (P1)
        RenderGraphPanel m_RenderGraphPanel;       // Window > Render Graph (P1)
        PreviewSceneSettingsWindow m_PreviewSceneWindow; // Window > Preview Scene Settings (the asset windows' preview scene)
        Scope<HLODBuilder> m_HLODBuild;              // Build HLODs: a step a frame while it runs
        void StartHLODBuild();
        void CancelHLODBuild(const char* reason); // (the scene changes, Play / Simulate start)
        // A tool window floating over the editor, `size` by default and never smaller than `minSize` when the editor's window has
        // room (both fitted inside it otherwise), centred.
        void OpenToolWindow(const std::string& title, const Ref<NoxUI::UIElement>& root, NoxUI::UIVec2 size, NoxUI::UIVec2 minSize = { 0.0f, 0.0f });
        // Window > Mixer, and a double-click on the project's .nmixer in the Content Drawer.
        void OpenMixerWindow();
        bool CanCloseMixerWindow(); // unsaved: asks Save / Don't Save first (false: kept open, the answer closes it)
        void UpdateToolWindows();
        void ApplyQualityPreset(int quality);

        // What is selected: the editor's, read and changed by every panel, the viewports and the shortcuts (E3).
        EditorSelection m_Selection;
        // What the menus and keys run (E4; EditorLayerCommands.cpp).
        EditorCommandList m_Commands;
        void RegisterCommands();
        // A key press: the focused widget first, then the command bound to it. True: dispatched here (the UI layer must not
        // dispatch it again).
        bool DispatchCommandKey(KeyPressedEvent& key);
        bool IsLevelFocus() const;
        std::filesystem::path KeyBindingsPath() const;
        void OpenKeyboardShortcuts();
        void RebuildKeyboardShortcuts();
        Ref<NoxUI::UIStackBox> m_ShortcutsList;
        std::string m_CaptureCommand; // the command whose key the Keyboard Shortcuts window waits for
        bool m_CapturePrimary = true;
        SceneHierarchyPanel m_SceneHierarchyPanel;
        InspectorPanel m_InspectorPanel;
        ContentBrowserPanel m_ContentBrowserPanel;
        OutputLogPanel m_OutputLogPanel;
        Ref<NoxUI::UIElement> m_ContentBrowserRoot;
        Ref<NoxUI::UIElement> m_OutputLogRoot;
        Ref<NoxUI::UIDrawerHost> m_CenterArea;   // the dock space with the drawer over it
        Ref<NoxUI::UIElement> m_ContentDockButton, m_LogDockButton;
        Ref<NoxUI::UIElement> m_ContentDrawerTab, m_LogDrawerTab; // in the status bar
        DrawerPage m_DrawerPage = DrawerPage::None;
        float m_DrawerFraction = 0.42f;
        bool m_ShowSceneHierarchy = true;
        bool m_ShowInspector = true;
        bool m_ShowToolBar = true;
        bool m_ViewportMouseCaptured = false;
        bool m_CursorHidden = false;
        bool m_PlayMouseReleased = false;  // Shift+F1 while playing: the mouse is the editor's until the viewport is clicked
        bool m_PlayMouseHintShown = false; // (said once a session)

        // Tracked features intentionally deferred until their corresponding V2 panels exist:
        // - Content Browser: prefab variants, Replace References, the asset preview panel (thumbnails, browser, drag and drop,
        //   Create Prefab are in)
        // - Settings & Stats windows (render quality / RT / NRD / post-process / physics collider toggle UI)
        // - Output Log, Profiler, Render Graph, World Partition (HLOD), Levels, Audio Mixer panels
        // - Node Graph / Animation Clip / Timeline panels
        // - Modal dialogs (Package Game/Server, Streaming Test World)
    };
}
