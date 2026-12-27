#include "CameraProxyMesh.h"
#include "EditorLayer.h"
#include "NoxCore/Core/GameControl.h"
#include "Panels/AssetWindowLayout.h"
#include "EditorUIState.h"
#include "VoxelBrushTool.h"
#include "Editor2D.h"
#include "Entities2D.h"
#include "SplineEditTool.h"
#include "NoxCore/Audio/GameMusic.h"
#include "NoxCore/Input/InputSystem.h"
#include "NoxCore/Project/PlayerSettings.h"
#include "NoxCore/Input/InputAssets.h"
#include <NoxUI/Rendering/UIFont.h>
#if NOX_WITH_MCP
#include "McpEditor.h"
#endif
#include "Panels/AssetPreviewRenderer.h"
#include "Panels/InspectorWidgets.h"
#include "Panels/AnimationClipEditor.h"
#include "Panels/TimelineEditor.h"
#include "Panels/VfxEditor.h"
#include "Panels/UIStudioEditor.h"
#include "Panels/MaterialEditor.h"
#include "Panels/MeshEditor.h"
#include "Panels/InputAssetEditors.h"
#include "Panels/SpriteFramesEditor.h"
#include "Panels/TileSetEditor.h"
#include "Panels/WorldGeneratorEditor.h"
#include "Panels/MaterialEdits.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <sstream>
#include <system_error>
#include <unordered_set>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/quaternion.hpp>
#include <stb_image_write.h>
#include "json.hpp"

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/Material.h"
#include "NoxCore/Asset/MaterialSerializer.h"
#include "NoxCore/Core/Version.h"
#include "NoxCore/Asset/SceneImporter.h"
#include "NoxCore/Asset/TextureImporter.h"
#include "NoxCore/Audio/AudioMixer.h"
#include "NoxCore/Console/Console.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/SplashWindow.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/Window.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Events/InputEvents.h"
#include "NoxCore/Network/NetReplication.h"
#include "NoxCore/Network/NetSession.h"
#include "NoxCore/Physics/MeshColliderGeometry.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/CustomLitShaders.h"
#include "NoxCore/Renderer/MaterialGraph.h"
#include "NoxCore/Renderer/DynamicMesh.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/HLODBuilder.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/EntityBounds.h"
#include "NoxCore/Scene/ModelInstance.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Scene/SceneSerializer.h"
#include "NoxCore/Navigation/NavWorld.h"
#include "NoxCore/Scripting/ScriptEngine.h"
#include <NoxUI/Layout/UIDrawerHost.h>
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include "NoxCore/UI/Core/UILayer.h"
#include "NoxCore/UI/GameUIManager.h"
#include <NoxUI/Core/UIViewportManager.h>
#include <NoxUI/Layout/UIDockSpace.h>
#include <NoxUI/Layout/UITabPanel.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UIIcons.h>
#include <NoxUI/Rendering/UISvgIcons.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UICheckBox.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIModal.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UIPopup.h>
#include <NoxUI/Widgets/UISlider.h>
#include <NoxUI/Widgets/UITextInput.h>
#include "NoxCore/Utils/Utils.h"
#include "ProjectManager/ProcessLauncher.h"
#include "ProjectManager/ProjectManagerLayer.h"
#include "ProjectManager/ProjectLibrary.h"

namespace Nox
{
    namespace
    {
        void ActivateDockedTab(NoxUI::UIDockSpace& dock, const std::string& title); // (below)

        // In <Project>/Saved/Layout (EditorLayer::LayoutDirectory).
        // ("2": the layouts saved before the drawer had the Content Browser and the Output Log docked; they start fresh once.)
        constexpr const char* kLayoutFile = "Editor.2.nlayout";
        constexpr const char* kViewportDockLayoutFile = "EditorViewportDock.nlayout";
        constexpr const char* kViewportPrefsFile = "EditorViewports.txt";
        constexpr float kStatusBarHeight = 28.0f; // fallback for themes without a status bar height

        // The status bar's left side: a dot (green: nothing is running; amber, pulsing: something loads, streams, imports or
        // builds) and what it is.
        class StatusActivityElement final : public NoxUI::UIElement
        {
        public:
            std::string Text = "Ready";
            bool Busy = false;

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override
            {
                return { 26.0f + NoxUI::UILabel::MeasureText(Text, nullptr, kFont).x + 8.0f, kStatusBarHeight - 4.0f };
            }

            void OnUpdate(float dt) override { m_Time += dt; }

            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect& b = GetBounds();
                const NoxUI::UIVec2 dot{ b.Min.x + 12.0f, b.Center().y };
                const NoxUI::UIColor ready = NoxUI::ThemeColor("StatusGood", { 0.36f, 0.80f, 0.46f, 1.0f });
                const NoxUI::UIColor busy = NoxUI::ThemeColor("StatusBusy", { 0.96f, 0.70f, 0.26f, 1.0f });
                if (Busy)
                {
                    const float pulse = 0.5f + 0.5f * std::sin(m_Time * 5.0f);
                    d.AddRoundedRect(dot - NoxUI::UIVec2{ 7.0f }, dot + NoxUI::UIVec2{ 7.0f }, { busy.r, busy.g, busy.b, 0.25f * pulse }, glm::vec4(7.0f));
                }
                d.AddRoundedRect(dot - NoxUI::UIVec2{ 4.0f }, dot + NoxUI::UIVec2{ 4.0f }, Busy ? busy : ready, glm::vec4(4.0f));
                const NoxUI::UIColor text = Busy ? theme.GetToken("Text", { 0.92f, 0.93f, 0.95f, 1.0f }) : theme.GetToken("TextMuted", { 0.58f, 0.62f, 0.69f, 1.0f });
                const std::string shown = NoxUI::UILabel::ElideText(Text, nullptr, kFont, std::max(0.0f, b.Width() - 30.0f));
                const NoxUI::UIVec2 size = NoxUI::UILabel::MeasureText(shown, nullptr, kFont);
                d.AddText(shown, nullptr, { b.Min.x + 24.0f, b.Center().y - size.y * 0.5f }, kFont, text);
            }

        private:
            static constexpr float kFont = 15.0f;
            float m_Time = 0.0f;
        };

        // A tab of the status bar's left end ("Content Drawer", "Output Log"): flat text; while its page is shown, the text lit and
        // an Accent line above it; under the mouse a solid StatusTabHover fill (no see-through fills).
        class StatusTabButton final : public NoxUI::UIElement
        {
        public:
            StatusTabButton(std::string label, std::string icon, std::function<void()> onClick)
                : m_Label(std::move(label)), m_Icon(std::move(icon)), m_OnClick(std::move(onClick))
            {
                HitTestMode = NoxUI::UIHitTestMode::Self;
                VAlign = NoxUI::UIAlignment::Center;
            }

            bool Active = false;

            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1)
                    return false;
                if (m_OnClick)
                    m_OnClick();
                return true;
            }
            bool OnPointerEnter(const NoxUI::UIPointerEvent&) override { m_Hovered = true; return false; }
            bool OnPointerLeave(const NoxUI::UIPointerEvent&) override { m_Hovered = false; return false; }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override
            {
                return { NoxUI::UILabel::MeasureText(m_Label, nullptr, kFont).x + 24.0f + (m_Icon.empty() ? 0.0f : kIcon + kIconGap), kStatusBarHeight - 4.0f };
            }

            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect& b = GetBounds();
                const NoxUI::UIColor accent = theme.GetToken("Accent", { 0.259f, 0.529f, 0.961f, 1.0f });
                if (m_Hovered)
                    d.AddRoundedRect(b.Min, b.Max, theme.GetToken("StatusTabHover", theme.GetToken("ControlHover", { 0.13f, 0.14f, 0.16f, 1.0f })), glm::vec4(4.0f));
                if (Active)
                    d.AddRoundedRect(b.Min, { b.Max.x, b.Min.y + 2.0f }, theme.GetToken("TabUnderline", accent), glm::vec4(0.f));
                const NoxUI::UIColor text = (Active || m_Hovered) ? theme.GetToken("Text", { 0.92f, 0.93f, 0.95f, 1.0f })
                                                               : theme.GetToken("TextMuted", { 0.58f, 0.62f, 0.69f, 1.0f });
                const NoxUI::UIVec2 size = NoxUI::UILabel::MeasureText(m_Label, nullptr, kFont);
                // The icon left of the label, the pair centred.
                const float total = size.x + (m_Icon.empty() ? 0.0f : kIcon + kIconGap);
                float x = b.Center().x - total * 0.5f;
                if (!m_Icon.empty())
                {
                    const NoxUI::UIVec2 iconMin{ x, b.Center().y - kIcon * 0.5f };
                    NoxUI::UISvgIcons::Get().Draw(d, m_Icon, iconMin, iconMin + NoxUI::UIVec2{ kIcon, kIcon }, text, 2.0f);
                    x += kIcon + kIconGap;
                }
                d.AddText(m_Label, nullptr, { x, b.Center().y - size.y * 0.5f }, kFont, text);
            }

        private:
            static constexpr float kFont = 14.0f;
            static constexpr float kIcon = 14.0f;
            static constexpr float kIconGap = 6.0f;
            std::string m_Label;
            std::string m_Icon;
            std::function<void()> m_OnClick;
            bool m_Hovered = false;
        };

        // The status bar's right side: the log's warnings and errors since its last Clear; a click opens the Output Log.
        class StatusCountsElement final : public NoxUI::UIElement
        {
        public:
            StatusCountsElement(const OutputLogPanel& log, std::function<void()> onClick)
                : m_Log(log), m_OnClick(std::move(onClick))
            {
                HitTestMode = NoxUI::UIHitTestMode::Self;
                Tooltip = "Warnings and errors in the Output Log since its last Clear -- click to open it";
            }

            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1)
                    return false;
                if (m_OnClick)
                    m_OnClick();
                return true;
            }
            bool OnPointerEnter(const NoxUI::UIPointerEvent&) override { m_Hovered = true; return false; }
            bool OnPointerLeave(const NoxUI::UIPointerEvent&) override { m_Hovered = false; return false; }

        protected:
            // As wide as its two counts with their marks (drawn from the right edge in OnPaint), so it sits right after the Output
            // Log tab.
            NoxUI::UIVec2 ComputeDesiredSize() override
            {
                const float errorW = NoxUI::UILabel::MeasureText(std::to_string(m_Log.GetErrorCount()), nullptr, kFont).x;
                const float warnW = NoxUI::UILabel::MeasureText(std::to_string(m_Log.GetWarningCount()), nullptr, kFont).x;
                return { std::ceil(errorW + warnW + 64.0f), kStatusBarHeight - 4.0f };
            }

            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect& b = GetBounds();
                if (m_Hovered)
                    d.AddRoundedRect(b.Min, b.Max, NoxUI::ThemeColor("StatusCountsFill", { 1.0f, 1.0f, 1.0f, 0.06f }), glm::vec4(4.0f));
                const NoxUI::UIColor muted = theme.GetToken("TextMuted", { 0.58f, 0.62f, 0.69f, 1.0f });
                const size_t warnings = m_Log.GetWarningCount(), errors = m_Log.GetErrorCount();
                const NoxUI::UIColor warnColor = warnings > 0 ? NoxUI::ThemeColor("StatusWarning", { 0.96f, 0.74f, 0.28f, 1.0f }) : muted;
                const NoxUI::UIColor errorColor = errors > 0 ? NoxUI::ThemeColor("StatusError", { 0.95f, 0.38f, 0.38f, 1.0f }) : muted;
                const std::string errorText = std::to_string(errors);
                const std::string warnText = std::to_string(warnings);
                const float errorW = NoxUI::UILabel::MeasureText(errorText, nullptr, kFont).x;
                const float warnW = NoxUI::UILabel::MeasureText(warnText, nullptr, kFont).x;
                const float cy = b.Center().y;

                // Right to left: errors, then warnings.
                float x = b.Max.x - 10.0f - errorW;
                d.AddText(errorText, nullptr, { x, cy - NoxUI::UILabel::MeasureText(errorText, nullptr, kFont).y * 0.5f }, kFont, errorColor);
                const NoxUI::UIVec2 disc{ x - 11.0f, cy };
                d.AddRoundedRect(disc - NoxUI::UIVec2{ 6.5f }, disc + NoxUI::UIVec2{ 6.5f }, { errorColor.r, errorColor.g, errorColor.b, 0.22f }, glm::vec4(6.5f), 1.5f, errorColor);
                NoxUI::Icons::DrawSegment(d, disc + NoxUI::UIVec2{ -2.6f, -2.6f }, disc + NoxUI::UIVec2{ 2.6f, 2.6f }, 1.6f, errorColor);
                NoxUI::Icons::DrawSegment(d, disc + NoxUI::UIVec2{ -2.6f, 2.6f }, disc + NoxUI::UIVec2{ 2.6f, -2.6f }, 1.6f, errorColor);

                x = disc.x - 18.0f - warnW;
                d.AddText(warnText, nullptr, { x, cy - NoxUI::UILabel::MeasureText(warnText, nullptr, kFont).y * 0.5f }, kFont, warnColor);
                const NoxUI::UIVec2 tri{ x - 11.0f, cy + 0.5f };
                NoxUI::Icons::DrawSegment(d, { tri.x - 6.5f, tri.y + 5.5f }, { tri.x, tri.y - 6.0f }, 1.6f, warnColor);
                NoxUI::Icons::DrawSegment(d, { tri.x, tri.y - 6.0f }, { tri.x + 6.5f, tri.y + 5.5f }, 1.6f, warnColor);
                NoxUI::Icons::DrawSegment(d, { tri.x + 6.5f, tri.y + 5.5f }, { tri.x - 6.5f, tri.y + 5.5f }, 1.6f, warnColor);
                NoxUI::Icons::DrawSegment(d, { tri.x, tri.y - 2.2f }, { tri.x, tri.y + 1.6f }, 1.6f, warnColor);
                NoxUI::Icons::DrawSegment(d, { tri.x, tri.y + 3.4f }, { tri.x, tri.y + 3.6f }, 1.8f, warnColor);
            }

        private:
            static constexpr float kFont = 14.0f;
            const OutputLogPanel& m_Log;
            std::function<void()> m_OnClick;
            bool m_Hovered = false;
        };
        constexpr const char* kViewportTitles[4] = { "Viewport", "Viewport 2", "Viewport 3", "Viewport 4" };
        constexpr int kDefaultSlotViewModes[4] = { 0, 0, 0, 0 };

        std::filesystem::path EditorCamerasFile()
        {
            return Project::GetProjectDirectory() / "Cache" / "EditorCameras.txt";
        }

        std::vector<std::string> ReadEditorCameraLines()
        {
            std::vector<std::string> lines;
            std::ifstream in(EditorCamerasFile());
            for (std::string line; std::getline(in, line);)
            {
                if (!line.empty())
                    lines.push_back(line);
            }
            return lines;
        }
    }

    EditorLayer::EditorLayer(std::filesystem::path projectFile, bool createBasicScene)
        : Layer("EditorLayer")
        , m_EditorCamera(30.0f, 1.778f, 0.01f, 1000.0f)
        , m_CreateBasicScene(createBasicScene)
    {
        // How long opening the project takes, by part (logged at the end and at the editor's first frame): the Project Manager's
        // click runs this constructor between two frames.
        using OpenClock = std::chrono::steady_clock;
        const OpenClock::time_point openStart = OpenClock::now();
        auto msSince = [](OpenClock::time_point from) { return std::chrono::duration<double, std::milli>(OpenClock::now() - from).count(); };
        m_OpenStarted = openStart;
        Application& app = Application::Get();
        m_Renderer = app.GetRenderer();
        m_Renderer2D = m_Renderer ? m_Renderer->getRenderer2D() : nullptr;

        for (int i = 0; i < kMaxViewports; ++i)
        {
            m_Viewports[i].Title = kViewportTitles[i];
            m_Viewports[i].Camera = m_EditorCamera;
            m_Viewports[i].Camera.SetViewMode(static_cast<EditorViewMode>(kDefaultSlotViewModes[i]));
        }
        m_Viewports[0].Open = true;

        m_EditorScene = CreateRef<Scene>();
        m_ActiveScene = m_EditorScene;
        m_SceneHierarchyPanel.SetFocusEntityCallback([this](Entity entity) { FocusOnEntity(entity); });
        m_SceneHierarchyPanel.SetCreateShapeCallback([this](PrimitiveShape shape, const std::string& folder) { CreateShape(shape, folder); });
        m_SceneHierarchyPanel.SetSceneMutatedCallback([this]() { m_HistoryCheckRequested = true; });
        m_SceneHierarchyPanel.SetPlacePoint2DCallback([this]()
        {
            const glm::dvec3 focus = m_EditorCamera.GetFocalPoint();
            return Editor2D::Get().View2D ? glm::dvec3(glm::round(glm::dvec2(focus)), 0.0) : glm::dvec3(0.0);
        });
        m_SceneHierarchyPanel.SetSelection(&m_Selection);
        m_InspectorPanel.SetSelection(&m_Selection);

        m_InspectorPanel.SetSceneMutatedCallback([this]() { m_HistoryCheckRequested = true; });
        m_InspectorPanel.SetTagChangedCallback([this]() { m_SceneHierarchyPanel.MarkDirty(); });
        m_InspectorPanel.SetOpenAssetCallback([this](AssetHandle h) { OpenAsset(h); });
        m_InspectorPanel.SetVoxelBrushToggledCallback([this]()
        {
            if (VoxelBrushTool::Get().Enabled)
            {
                m_ViewportTools.MeasureTool = false;
                m_ViewportTools.MeasureStage = 0;
            }
            SyncViewportBars();
        });
        m_InspectorPanel.SetSelectEntityCallback([this](Entity entity)
        {
            if (entity)
                m_Selection.Select(entity);
            else
                m_Selection.Clear();
        });
        SetSceneContext(m_ActiveScene);

        m_SceneHierarchyPanel.SetCreatePrefabCallback([this](UUID entity)
        {
            // Into the folder the Content Browser shows, like entities dragged into it.
            const AssetHandle created = CreatePrefab(entity, m_ContentBrowserPanel.CurrentFolder());
            if (created == 0)
            {
                Notify(NoxUI::UINotificationSeverity::Error, "Prefab not created", "See the Output Log for why.");
                return;
            }
            Notify(NoxUI::UINotificationSeverity::Success, "Prefab created", "In " + (m_ContentBrowserPanel.CurrentFolder().empty() ? std::string("Assets") : m_ContentBrowserPanel.CurrentFolder().generic_string()));
            m_ContentBrowserPanel.ShowNewAsset(created);
        });
        m_ContentBrowserPanel.SetOpenAssetCallback([this](AssetHandle handle) { OpenAsset(handle); });
        // The Inspector's asset fields: Use Selected, Find in Content Drawer (opens the drawer, or brings its docked tab to the
        // front), a double click on the picture.
        SetAssetFieldHooks({
            [this]() { return m_ContentBrowserPanel.GetSelectedAsset(); },
            [this](AssetHandle handle)
            {
                ShowPage(DrawerPage::Content);
                m_ContentBrowserPanel.RevealAsset(handle);
            },
            [this](AssetHandle handle) { OpenAsset(handle); } });
        m_ContentBrowserPanel.SetCreateVariantCallback([this](AssetHandle base, const std::filesystem::path& folder) { return CreateVariant(base, folder); });
        m_ContentBrowserPanel.SetReplaceReferencesCallback([this](AssetHandle from, AssetHandle to) { ReplaceReferences(from, to); });
        m_ContentBrowserPanel.SetCreatePrefabCallback([this](uint64_t dragId, const std::filesystem::path& folder)
        {
            // The hierarchy's drag id of an entity row is the entity's UUID (SceneHierarchyPanel::NodeIdForEntity).
            return CreatePrefab(UUID(dragId), folder);
        });
        m_ContentBrowserPanel.SetSceneReferencesCallback([this](std::unordered_set<AssetHandle>& handles)
        {
            for (const auto& doc : m_Parked) doc.World->CollectAssetReferences(handles);
            if (m_EditorScene)
                m_EditorScene->CollectAssetReferences(handles);
            if (m_ActiveScene && m_ActiveScene != m_EditorScene)
                m_ActiveScene->CollectAssetReferences(handles);
        });
        m_ContentBrowserPanel.SetNotifyCallback([this](NoxUI::UINotification note)
        {
            Notify(note.Severity, std::move(note.Title), std::move(note.Message));
        });

        // The Content Browser's pictures: meshes, prefabs and material spheres drawn by the renderer's thumbnail view.
        AssetPreviewRenderer::SetRenderer(m_Renderer);
        SetPreviewSceneSettingsOpener([this]()
        {
            UILayer* uiLayer = Application::Get().GetUILayer();
            if (!uiLayer)
                return;
            if (!m_PreviewSceneWindow.GetRoot())
                m_PreviewSceneWindow.BuildUI(&uiLayer->GetContext());
            OpenToolWindow("Preview Scene Settings", m_PreviewSceneWindow.GetRoot(), { 420.0f, 720.0f });
        });
        AssetPreviewRenderer::Get().SetShapeProvider([this](PrimitiveShape shape) { return GetShapeAsset(shape); });

        if (!projectFile.empty())
            NOX_CORE_INFO("Loading project {}", projectFile.generic_string());
        const double panelsMs = msSince(openStart);
        const OpenClock::time_point projectStart = OpenClock::now();
        if ((projectFile.empty() || !OpenProject(projectFile)) && !OpenStartupProject(projectFile))
        {
            SDL_Event event{};
            event.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&event);
        }

        if (m_ApplyBasicSceneView)
            ApplyBasicSceneView();

        const double projectMs = msSince(projectStart);
        const OpenClock::time_point scriptsStart = OpenClock::now();
        if (!ScriptEngine::Initialize(SDL_GetBasePath(), true) && !ScriptEngine::IsInitialized())
            NOX_CORE_ERROR("Failed to initialize the .NET scripting backend");
        BuildScriptsIfNeverBuilt();
        const double scriptsMs = msSince(scriptsStart);
        const OpenClock::time_point uiStart = OpenClock::now();

        Net::RegisterConsoleVariables();
        if (const char* exec = app.GetSpecification().CommandLineArgs.Value("--exec"))
            Console::Get().Execute(exec);

        RegisterCommands();
        RegisterAssetEditors();
#if NOX_WITH_MCP
        CreateMcpServer();
#endif
        LoadViewportPrefs(); // the project's (Saved/Layout)
        if (!LayoutDirectory().empty())
            EditorUIState::Get().Load(LayoutDirectory() / "ExpandedSections.txt"); // which sections the user left open (before BuildUI)
        BuildUI(true);
        NOX_CORE_INFO("Project open: {:.0f} ms (editor panels and icons {:.0f}, project, assets and scene {:.0f}, .NET scripting {:.0f}, "
                      "commands, MCP and the editor's UI {:.0f} ms)",
                      msSince(openStart), panelsMs, projectMs, scriptsMs, msSince(uiStart));
    }

    EditorLayer::~EditorLayer()
    {
        if (m_CursorHidden)
        {
            SDL_ShowCursor();
            m_CursorHidden = false;
        }
#if NOX_WITH_MCP
        DestroyMcpServer(); // (first: its calls reach into the editor)
#endif
        m_PackageJob.reset(); // (a package still being written is cancelled and its thread joined, before the project goes)
        EditorUIState::Get().SaveIfChanged(true); // (the panels' section maps are still alive here)
        EndMultiplayerPlay();
        SaveEditorCameras();
        // Back to the Project Manager: only the project's assembly goes (a .NET runtime cannot start twice in one process; the next
        // project's OpenProject loads its own). The program ending: the runtime too.
        if (m_ReturningToProjectManager)
            ScriptEngine::UnloadProjectAssembly();
        else
            ScriptEngine::Shutdown();

        if (UILayer* uiLayer = Application::Get().GetUILayer())
        {
            if (const auto& dock = uiLayer->GetDockSpaceRef())
            {
                dock->CanClosePanel = nullptr; // (it asks this layer)
            }
        }
        SaveWorkspace();
        m_Parked.clear();
        m_AssetEditors.CloseAll(); // (while the project's assets are still loaded; their windows are not saved in the layout)
        SaveLayoutFiles();
        AssetPreviewRenderer::Get().Clear();
        AssetPreviewRenderer::Get().SetShapeProvider({}); // (it called into this layer)
        AssetPreviewRenderer::SetRenderer(nullptr);
        SetPreviewSceneSettingsOpener({}); // (it reaches this layer)
        SetAssetFieldHooks({}); // (they reach this layer)
        if (Project::GetActive() && Project::GetActive()->GetEditorAssetManager())
            Project::GetActive()->GetEditorAssetManager()->Shutdown();
        if (m_ReturningToProjectManager)
            Project::CloseActive(); // (its assets go with it; the GPU finished with them before this layer was popped)
    }

    void EditorLayer::BuildScriptsIfNeverBuilt()
    {
        if (!ScriptEngine::IsInitialized() || !Project::GetActive() || ScriptEngine::GetProjectScriptsProject().empty())
            return;
        std::filesystem::path core, game;
        if (!ScriptEngine::FindAssemblies(core, game))
            m_ScriptBuilder.RequestBuild();
    }

    bool EditorLayer::NewProject()
    {
        std::filesystem::path path = Utility::SaveFile("Nox Project\0nproj\0");
        if (path.empty())
            return false;
        ProjectLibrary::NewProjectSettings settings;
        settings.Name = path.stem().string();
        settings.Location = path.parent_path();
        std::string error;
        const std::filesystem::path projectFile = ProjectLibrary::CreateProject(settings, error);
        if (projectFile.empty())
        {
            NOX_CORE_ERROR("New Project: {}", error);
            return false;
        }
        m_CreateBasicScene = true;
        return OpenProject(projectFile);
    }

    void EditorLayer::SaveAll()
    {
        // Assets first (they do not ask anything); the scene last (an untitled one asks for its name).
        m_AssetEditors.SaveAll();
        MaterialEdits::SaveAll();
        m_AssetEditors.EndPreviews(); // (a timeline's poses are not saved into the scene)
        if (AudioMixer::IsDirty())
            AudioMixer::Save();
        if (m_SceneDirty || m_EditorScenePath.empty())
            SaveScene();
        if (!HasUnsavedChanges(UnsavedAssets | UnsavedMixer))
            Notify(NoxUI::UINotificationSeverity::Success, "Saved", "Everything that was unsaved.");
    }

    void EditorLayer::NewProjectAsync()
    {
        Utility::SaveFileAsync("Nox Project\0nproj\0", [this](std::string chosen)
        {
            if (chosen.empty())
                return;
            const std::filesystem::path path(chosen);
            ProjectLibrary::NewProjectSettings settings;
            settings.Name = path.stem().string();
            settings.Location = path.parent_path();
            std::string error;
            const std::filesystem::path projectFile = ProjectLibrary::CreateProject(settings, error);
            if (projectFile.empty())
            {
                NOX_CORE_ERROR("New Project: {}", error);
                Notify(NoxUI::UINotificationSeverity::Error, "Project not made", error);
                return;
            }
            m_CreateBasicScene = true;
            OpenProject(projectFile);
        });
    }

    void EditorLayer::OpenProjectAsync()
    {
        Utility::OpenFileAsync("Nox Project\0nproj\0", [this](std::string chosen)
        {
            if (!chosen.empty())
                OpenProject(std::filesystem::path(chosen));
        });
    }

    bool EditorLayer::OpenProject()
    {
        const std::string filepath = Utility::OpenFile("Nox Project\0nproj\0");
        if (filepath.empty())
            return false;
        return OpenProject(filepath);
    }

    bool EditorLayer::OpenProject(const std::filesystem::path& path)
    {
        if (path.empty())
            return false;

        const bool hadProject = Project::GetActive() != nullptr;
        if (hadProject)
        {
            // The graph and material windows show the project being left: closed while it is still loaded (unsaved edits were
            // asked about before; what is left goes back to the files).
            SaveWorkspace();
            m_AssetEditors.CloseAll();
            MaterialEdits::Clear(); // (asked about before: what is left belonged to the project being left)
            SaveLayoutFiles(); // the project being left keeps its layout
        }
        if (const std::string problem = ProjectLibrary::CheckProjectCompatibility(path); !problem.empty())
        {
            NOX_CORE_ERROR("Could not open the project '{}': {}", path.string(), problem);
            Notify(NoxUI::UINotificationSeverity::Error, "Project not opened", problem);
            return false;
        }
        // The steps: on the start-up screen during the editor's own start; a project opened later (Project Manager, File > Open
        // Project, a recent project) shows them in the splash window the start shows first (SplashWindow), in front of the editor, so
        // the editor never looks frozen while the project loads. It goes when OpenProject returns.
        std::unique_ptr<SplashWindow> openingWindow;
        if (m_Renderer && !m_Renderer->isStarting() && !Application::Get().GetSpecification().CommandLineArgs.HasSwitch("--nosplash"))
        {
            auto win = Application::Get().getWindow();
            openingWindow = std::make_unique<SplashWindow>("Opening " + path.stem().string(), path.generic_string(), win ? win->getHandle() : nullptr);
            if (!openingWindow->IsShown())
                openingWindow.reset();
        }
        auto startupStep = [this, &openingWindow](const std::string& step, const std::string& detail)
        {
            if (openingWindow)
                openingWindow->SetStep(step, detail);
            else if (m_Renderer)
                m_Renderer->showStartupStep(step, detail);
        };
        startupStep("Opening " + path.stem().string(), path.generic_string());
        if (!Project::Load(path))
        {
            NOX_CORE_ERROR("Could not open the project '{}'", path.string());
            Notify(NoxUI::UINotificationSeverity::Error, "Project not opened", path.filename().string() + " -- see the Output Log.");
            return false;
        }
        AssetPreviewRenderer::Get().Clear(); // the thumbnails were the other project's

        Ref<Project> project = Project::GetActive();
        ProjectLibrary::RememberRecentProject(path);
        if (auto win = Application::Get().getWindow(); win && win->getHandle() && project)
            SDL_SetWindowTitle(win->getHandle(), ("Nox Editor - " + project->GetConfig().Name).c_str());

        m_EditorCamera.ApplyWorldUnitDefaults();
        if (m_Renderer && project)
        {
            m_Renderer->setRayTracingAllowed(project->GetConfig().RayTracing);
            m_Renderer->ApplyQualitySetting(project->GetConfig().RenderQuality);
            m_Renderer->ApplyProjectRendererSettings(project->GetConfig().Renderer);
        }
        if (project && project->GetEditorAssetManager())
        {
            startupStep("Reading the assets", "The asset registry and the files that changed since the last opening.");
            project->GetEditorAssetManager()->Init();
            if (project->GetEditorAssetManager()->IsRegistryUnreadable())
                Notify(NoxUI::UINotificationSeverity::Error, "Asset list not readable",
                       "Scenes may miss their models. The old list is kept beside it (.unreadable) -- see the Output Log.");
            // A model or texture changed on disk (Blender exported over it): its Content Browser thumbnails are drawn again (the scene
            // already shows the reimported asset).
            project->GetEditorAssetManager()->SetSourcesChangedCallback([](const std::vector<AssetHandle>& handles)
            {
                for (AssetHandle handle : handles)
                    AssetPreviewRenderer::Get().Invalidate(handle);
            });
        }
        AudioMixer::LoadProjectMixer(true);
        // NoxAudio writes the project's mixer file the first time (a new project), not the asset manager, so it was never in the asset
        // registry: Package Game then left it out (*the game uses the default buses*). It is registered here like any asset file.
        if (project && project->GetEditorAssetManager())
        {
            const std::filesystem::path mixer = AudioMixer::ProjectMixerPath(project->GetConfig().AudioMixer);
            std::error_code error;
            const auto manager = project->GetEditorAssetManager();
            if (std::filesystem::exists(Project::GetActiveAssetDirectory() / mixer, error) && !manager->FindHandleByPath(mixer, AssetType::AudioMixer))
            {
                manager->RegisterExistingFile(mixer, AssetType::AudioMixer);
                NOX_CORE_INFO("Audio: registered the project's mixer {} as an asset", mixer.generic_string());
            }
        }
        if (m_Renderer)
            m_Renderer->InitializeCustomLitShaders();

        m_CustomLitSignature = CustomLitSignature();
        if (!m_CustomLitSignature.empty())
            WriteMaterialShaderEditorSettings();

        // The C# scripts live beside Assets/ (Unreal's Source/ beside Content/), their build output in Intermediate/ and Binaries/: a
        // project made before 2026-12-18 has them moved out of Assets/Scripts first (once; the .nproj then says ScriptsDirectory).
        {
            bool moved = false;
            const std::string notMoved = ProjectLibrary::MigrateScriptsLayout(Project::GetActiveProjectDirectory(), Project::GetActiveAssetDirectory(),
                                                                              Project::GetActive()->GetConfig(), moved);
            if (moved)
            {
                Project::SaveActive();
                Notify(NoxUI::UINotificationSeverity::Info, "C# scripts moved",
                       "Assets/Scripts is now " + Project::GetActive()->GetConfig().ScriptsDirectory.generic_string() +
                       "/ beside Assets; builds go to Intermediate/ and Binaries/.");
            }
            if (!notMoved.empty())
            {
                NOX_CORE_WARN("Scripts: {}", notMoved);
                Notify(NoxUI::UINotificationSeverity::Warning, "C# scripts", notMoved);
            }
        }

        // The scripts project finds this computer's engine through Intermediate/Nox.Engine.props (written on every opening, as Unity
        // regenerates its .csproj files); one made before that names an absolute path and is upgraded first.
        {
            std::string propsError;
            if (!ProjectLibrary::WriteEngineProps(Project::GetActiveProjectDirectory(), propsError))
                NOX_CORE_WARN("Scripts: {}", propsError);
            if (const std::filesystem::path csproj = ScriptEngine::GetProjectScriptsProject(); !csproj.empty())
                ProjectLibrary::UpgradeScriptsProject(csproj, Project::GetActiveProjectDirectory());
        }
        m_ScriptBuilder.SetProject(ScriptEngine::GetProjectScriptsProject());
        if (ScriptEngine::IsInitialized())
        {
            startupStep("Loading the scripts", "The project's C# assembly.");
            ScriptEngine::LoadProjectAssembly();
            BuildScriptsIfNeverBuilt();
        }

        if (hadProject)
        {
            m_Parked.clear();
            m_Items.clear();
            m_PrefabMode = {};
            m_EditorScene = m_ActiveScene = CreateRef<Scene>();
            m_History.Clear();
            m_SceneCleanPending = true;
            m_Selection.Clear();
            SetSceneContext(m_ActiveScene);
            m_EditorScenePath.clear();
            m_SceneDirty = false;
        }
        m_WorkspacePending = true;
        m_WorkspaceWritable = true;
        m_KeepUntitled = false;
        m_Reopen.clear();
        m_Resume = 0;
        m_RestorePolicy = 0;
        const AssetHandle startScene = project ? project->GetConfig().StartScene : AssetHandle(0);
        if (startScene != 0)
        {
            startupStep("Opening the start scene", "Its entities, then the assets it uses (streamed in after the first frames).");
            OpenScene(startScene);
        }
        else if (hadProject)
            NewScene();

        // A new Basic project's scene (Saved/NewProject.txt until it is saved: a first opening that failed builds it the next time).
        const bool basicPending = project && ProjectLibrary::HasPendingBasicScene(Project::GetActiveProjectDirectory());
        if ((m_CreateBasicScene || basicPending) && project && project->GetConfig().StartScene == 0)
            CreateBasicScene();
        else if (basicPending)
            ProjectLibrary::ClearPendingBasicScene(Project::GetActiveProjectDirectory()); // (it has a Start Scene: nothing to build)
        else if (project && project->GetConfig().StartScene == 0 && ProjectLibrary::HasPending2DScene(Project::GetActiveProjectDirectory()))
            Create2DScene();
        m_CreateBasicScene = false;

        {
            std::error_code error;
            m_ThumbnailPending = !std::filesystem::exists(ProjectLibrary::ThumbnailPath(Project::GetActiveProjectDirectory()), error);
            m_ThumbnailTimer = 0.0f;
        }
        m_Commands.Load(KeyBindingsPath()); // (this project's key bindings)
        m_ProjectSettings.MarkDirty();       // (its rows read the project that is open)
        m_ContentBrowserPanel.Refresh();
        if (project)
            Notify(NoxUI::UINotificationSeverity::Success, "Project opened", project->GetConfig().Name);
        return true;
    }

    bool EditorLayer::OpenStartupProject(const std::filesystem::path& failed)
    {
        const std::string message = failed.empty()
            ? std::string("No project is open. Open an existing project (.nproj) or make a new one.")
            : "The project " + failed.generic_string() + " could not be opened (the log says why).\n"
              "Open another project (.nproj) or make a new one.";
        while (true)
        {
            const SDL_MessageBoxButtonData buttons[] = {
                { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Open Project" },
                { 0, 1, "New Project" },
                { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 2, "Quit" },
            };
            SDL_MessageBoxData box{};
            box.flags = SDL_MESSAGEBOX_INFORMATION | SDL_MESSAGEBOX_BUTTONS_LEFT_TO_RIGHT;
            box.window = Application::Get().getWindow()->getHandle();
            box.title = "Nox Editor";
            box.message = message.c_str();
            box.numbuttons = SDL_arraysize(buttons);
            box.buttons = buttons;
            int choice = 2;
            if (!SDL_ShowMessageBox(&box, &choice) || choice == 2)
                return false;
            if (choice == 0 ? OpenProject() : NewProject())
                return true;
        }
    }

    void EditorLayer::OpenProjectManager()
    {
        // In this editor (Unreal's and Godot's project browsers come back the same way): no second program, no second start of the
        // graphics device and the pipelines (~4 s). Unsaved changes were asked about before (ConfirmUnsavedChanges).
        if (m_SceneState != SceneState::Edit)
            OnSceneStop();
        m_ReturningToProjectManager = true;
        const std::string projectName = Project::GetActive() ? Project::GetActive()->GetConfig().Name : std::string();
        NOX_CORE_INFO("Project Manager: closing {} (in this editor)", projectName);
        // After this frame: nothing of the editor runs while it goes.
        Application::Get().QueueAfterFrame([]()
        {
            const auto started = std::chrono::steady_clock::now();
            Application& app = Application::Get();
            // The frames in flight drew the project's meshes and textures: they finish before its assets go.
            if (Renderer* renderer = app.GetRenderer())
                renderer->WaitDeviceIdle();
            app.PopLayer<EditorLayer>(); // (its destructor saves the layout, closes the asset editors, scripts and the project)
            if (UILayer* ui = app.GetUILayer())
                ui->ResetDockSpace(); // the editor's panels and their torn-out windows (they called into the layer just gone)
            app.PushLayer<ProjectManagerLayer>();
            NOX_CORE_INFO("Project Manager: back in {:.0f} ms",
                          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        });
    }

    void EditorLayer::NewScene()
    {
        if (m_SavingAs || m_SceneLoad) return;
        CancelHLODBuild("new scene");
        if (m_SceneState != SceneState::Edit)
            OnSceneStop();
        SaveEditorCameras();
        m_HoveredEntity = Entity();
        ParkDocument();
        m_EditorScene = CreateRef<Scene>();
        m_ActiveScene = m_EditorScene;
        SetSceneContext(m_ActiveScene);
        m_EditorScenePath.clear();
        m_KeepUntitled = true;
        m_UnloadUnusedAssetsRequested = true;
        m_SceneCleanPending = true;
        RefreshDocumentTabs();
#if NOX_PROFILE_STATS
        Profiler::Get().ResetStats();
#endif
    }

    void EditorLayer::OpenScene(AssetHandle handle)
    {
        CancelHLODBuild("another scene opened");
        if (handle == 0 || !Project::GetActive())
            return;
        if (m_SceneState != SceneState::Edit)
            OnSceneStop();
        const std::filesystem::path rel = Project::GetActive()->GetEditorAssetManager()->GetFilePath(handle);
        if (rel.empty())
            return;
        if (m_SavingAs || m_SceneLoad) return;
        if (rel == m_EditorScenePath)
        {
            m_AssetEditors.SetActiveWorkspaceTab(0);
            return;
        }
        for (const auto& doc : m_Parked)
            if (doc.Path == rel)
            {
                ActivateDocument(doc.Id);
                return;
            }
        m_SceneLoad = CreateScope<SceneLoader>(Project::GetActiveAssetDirectory() / rel);
        m_SceneLoadHandle = handle;
    }

    void EditorLayer::FinishSceneLoad()
    {
        Scope<SceneLoader> load = std::move(m_SceneLoad);
        const AssetHandle handle = std::exchange(m_SceneLoadHandle, AssetHandle(0));
        if (!load || !Project::GetActive())
            return;
        if (load->Failed())
        {
            Notify(NoxUI::UINotificationSeverity::Error, "Scene not opened",
                   Project::GetActive()->GetEditorAssetManager()->GetFilePath(handle).filename().string() + " could not be read -- see the Output Log.");
            return;
        }
        if (m_SceneState != SceneState::Edit)
            OnSceneStop();

        Ref<Scene> newScene = load->GetScene();
        newScene->LoadSubLevelsForEditing();
        if (m_ViewportImage)
        {
            const NoxUI::UIRect& bounds = m_ViewportImage->GetBounds();
            const uint32_t w = static_cast<uint32_t>(std::max(0.0f, std::floor(bounds.Width())));
            const uint32_t h = static_cast<uint32_t>(std::max(0.0f, std::floor(bounds.Height())));
            if (w > 0 && h > 0)
                newScene->OnViewportResize(w, h);
        }

        SaveEditorCameras();
        m_HoveredEntity = Entity();
        ParkDocument();
        m_EditorScene = newScene;
        m_ActiveScene = m_EditorScene;
        m_EditorScenePath = Project::GetActive()->GetEditorAssetManager()->GetFilePath(handle);
        SetSceneContext(m_ActiveScene);
        RefreshSceneLoadOverlay();

        const bool cameraRestored = RestoreEditorCameras();
        UpdateView2D(cameraRestored);
        if (!cameraRestored && !m_FocusOnOpen && !m_Parked.empty() && m_Parked.back().Prefab.Active)
            for (auto it = m_Parked.rbegin(); it != m_Parked.rend(); ++it)
                if (!it->Prefab.Active)
                {
                    m_EditorCamera = it->Camera;
                    break;
                }
        if (!cameraRestored && !m_FocusOnOpen && m_EditorScene->IsWorldPartitioned() && !m_EditorScene->GetWorldPartition().Cells.empty())
        {
            glm::dvec3 lowest(std::numeric_limits<double>::max()), highest(std::numeric_limits<double>::lowest());
            for (const auto& [coord, cell] : m_EditorScene->GetWorldPartition().Cells)
            {
                lowest = glm::min(lowest, cell.BoundsMin);
                highest = glm::max(highest, cell.BoundsMax);
            }
            m_FocusOnOpen = (lowest + highest) * 0.5;
        }
        if (m_FocusOnOpen)
        {
            m_EditorCamera.SetFocalPoint(*m_FocusOnOpen);
            m_EditorCamera.SetDistance(WorldUnits::FromMeters(180.0f));
            m_EditorCamera.SetOrientation(0.45f, 0.0f);
            m_FocusOnOpen.reset();
        }
        if (m_EditorScene->IsWorldPartitioned())
        {
            m_EditorScene->LoadWorldCells(
                m_EditorScene->WorldCellsAround(
                    m_EditorCamera.GetFocalPoint(),
                    WorldUnits::FromMeters(m_EditorScene->GetWorldPartition().Settings.LoadingRange)
                )
            );
        }
        m_UnloadUnusedAssetsRequested = true;
#if NOX_PROFILE_STATS
        Profiler::Get().ResetStats();
#endif
        m_SceneCleanPending = true;
        RefreshDocumentTabs();
        Notify(NoxUI::UINotificationSeverity::Info, "Scene opened", m_EditorScenePath.filename().string());
    }

    void EditorLayer::SaveScene(std::function<void(bool saved)> then)
    {
        if (!m_ActiveScene || !Project::GetActive())
        {
            if (then)
                then(false);
            return;
        }
        if (AudioMixer::IsDirty())
            AudioMixer::Save();
        if (m_PrefabMode.Active)
        {
            // Ctrl+S in Prefab Mode saves the prefab, never the level.
            const bool saved = SavePrefabMode();
            if (then)
                then(saved);
            return;
        }
        if (m_EditorScenePath.empty())
        {
            SaveSceneAs(std::move(then)); // (never saved: named first, in a dialog that does not stop the editor)
            return;
        }
        const std::filesystem::path fullPath = m_EditorScenePath.is_absolute()
            ? m_EditorScenePath
            : Project::GetActiveAssetDirectory() / m_EditorScenePath;
        std::error_code error;
        std::filesystem::create_directories(fullPath.parent_path(), error);
        const auto before = std::filesystem::last_write_time(fullPath, error);
        const bool existed = !error;
        SerializeScene(m_ActiveScene, fullPath);
        const auto after = std::filesystem::last_write_time(fullPath, error);
        if (error || (existed && after == before))
        {
            Notify(NoxUI::UINotificationSeverity::Error, "Scene not saved", fullPath.filename().string() + " could not be written -- see the Output Log.");
            if (then)
                then(false);
            return;
        }
        AdoptStartSceneIfNone(fullPath);
        CaptureProjectThumbnail();
        m_SceneDirty = false;
        m_HistoryPositionSeen = m_History.GetPosition();
        Notify(NoxUI::UINotificationSeverity::Success, "Scene saved", m_EditorScenePath.generic_string());
        if (then)
            then(true);
    }

    void EditorLayer::SaveSceneAs(std::function<void(bool saved)> then)
    {
        if (!m_ActiveScene || !Project::GetActive())
        {
            if (then)
                then(false);
            return;
        }
        if (m_PrefabMode.Active)
        {
            const bool saved = SavePrefabMode(); // (a prefab is saved where it is; Duplicate in the Content Browser copies it)
            if (then)
                then(saved);
            return;
        }
        // The dialog does not stop the editor (E7); the scene is written when it answers.
        if (m_SavingAs) return;
        m_SavingAs = true;
        Utility::SaveFileAsync("Nox Scene *.nox\0nox\0", [this, then](std::string chosen)
        {
            m_SavingAs = false;
            const bool saved = !chosen.empty() && SaveSceneTo(chosen);
            if (then)
                then(saved);
        });
    }

    bool EditorLayer::SaveSceneTo(std::filesystem::path path)
    {
        if (!m_ActiveScene || !Project::GetActive() || path.empty() || m_PrefabMode.Active)
            return false;
        m_AssetEditors.EndPreviews();
        if (!path.has_extension())
            path += ".nox";
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        for (const auto& d : m_Parked)
            if (!d.Path.empty() && std::filesystem::equivalent(Project::GetActiveAssetDirectory() / d.Path, path, error))
            {
                Notify(NoxUI::UINotificationSeverity::Error, "Scene not saved", "That file is open in another tab.");
                return false;
            }
        error.clear();
        const auto before = std::filesystem::last_write_time(path, error);
        const bool existed = !error;
        m_ActiveScene->CopyWorldCellsTo(path);
        SerializeScene(m_ActiveScene, path);
        if ((std::filesystem::last_write_time(path, error) == before && existed) || error)
        {
            Notify(NoxUI::UINotificationSeverity::Error, "Scene not saved", path.filename().string() + " could not be written -- see the Output Log.");
            return false;
        }

        const std::filesystem::path rel = std::filesystem::relative(path, Project::GetActiveAssetDirectory(), error);
        if (!error && !rel.empty() && !rel.native().starts_with(std::filesystem::path("..").native()))
            m_EditorScenePath = rel;
        else
            m_EditorScenePath = path;

        AdoptStartSceneIfNone(path);
        CaptureProjectThumbnail();
        m_ContentBrowserPanel.Refresh();
        m_SceneDirty = false;
        m_HistoryPositionSeen = m_History.GetPosition();
        Notify(NoxUI::UINotificationSeverity::Success, "Scene saved", m_EditorScenePath.generic_string());
        return true;
    }

    void EditorLayer::SerializeScene(const Ref<Scene>& scene, const std::filesystem::path& path)
    {
        SceneImporter::SaveScene(scene, path);
    }

    void EditorLayer::PlaceAssets(const std::vector<AssetHandle>& handles, const glm::dvec3& point, const std::string& folder)
    {
        if (!m_ActiveScene || !Project::GetActive())
            return;
        m_Selection.Clear();
        Entity lastCreated;
        for (AssetHandle handle : handles)
        {
            const AssetType type = AssetManager::GetAssetType(handle);
            if (type == AssetType::Prefab && m_PrefabMode.Active && handle == m_PrefabMode.Prefab)
            {
                // (an instance of the prefab inside itself would spawn itself without end)
                Notify(NoxUI::UINotificationSeverity::Warning, "Not placed", "A prefab cannot contain an instance of itself.");
                continue;
            }
            if (type == AssetType::Prefab)
            {
                const AssetMetadata& prefabMetadata = Project::GetActive()->GetEditorAssetManager()->GetMetadata(handle);
                std::string prefabName = prefabMetadata.FilePath.filename().stem().string();
                Entity prefabRoot = m_ActiveScene->CreateEntity(prefabName.empty() ? "Prefab" : prefabName);
                auto& prefabInstance = prefabRoot.AddComponent<PrefabInstanceComponent>();
                prefabInstance.Prefab = handle;
                prefabInstance.InitTransform = true;
                prefabRoot.GetComponent<TransformComponent>().Translation = point;
                if (!folder.empty())
                    prefabRoot.AddComponent<FolderComponent>(folder);
                prefabRoot.MarkTransformDirty();
                AssetManager::RequestAsset(handle);
                lastCreated = prefabRoot;
                continue;
            }
            if (Entities2D::CanPlace(type))
            {
                lastCreated = Entities2D::CreateFromAsset(*m_ActiveScene, handle, point);
                if (lastCreated && !folder.empty())
                    lastCreated.AddComponent<FolderComponent>(folder);
                continue;
            }
            if (type != AssetType::Mesh && type != AssetType::StaticMesh)
                continue;

            const AssetMetadata& metadata = Project::GetActive()->GetEditorAssetManager()->GetMetadata(handle);
            std::string entityName = metadata.FilePath.filename().stem().string();
            Entity root = m_ActiveScene->CreateEntity(entityName.empty() ? "Model" : entityName);
            auto& instance = root.AddComponent<ModelInstanceComponent>();
            instance.Model = handle;
            instance.AtFileLayout = true;
            root.GetComponent<TransformComponent>().Translation = point;
            if (!folder.empty())
                root.AddComponent<FolderComponent>(folder);
            root.MarkTransformDirty();
            AssetManager::RequestAsset(handle);
            lastCreated = root;
        }
        if (lastCreated)
            m_Selection.Select(lastCreated);
        m_SceneHierarchyPanel.MarkDirty();
        m_HistoryCheckRequested = true;
    }

    void EditorLayer::CreateShape(PrimitiveShape shape, const std::string& folder)
    {
        if (!m_ActiveScene)
            return;
        const AssetHandle mesh = GetShapeAsset(shape);
        if (mesh == 0)
            return;
        PlaceAssets({ mesh }, m_EditorCamera.GetPosition() + glm::dvec3(m_EditorCamera.GetForwardDirection() * m_EditorCamera.GetDistance()), folder);
    }

    void EditorLayer::FocusOnEntity(Entity entity)
    {
        if (!entity || !m_ActiveScene)
            return;

        glm::dvec3 centre;
        glm::vec3 boxSize{ 0.0f };
        const WorldBounds bounds = ComputeWorldBounds(*m_ActiveScene, entity);
        if (bounds.Valid)
        {
            centre = bounds.Center();
            boxSize = bounds.Size();
        }
        else if (entity.HasComponent<WorldTransformComponent>())
        {
            centre = entity.GetComponent<WorldTransformComponent>().GetPosition();
        }
        else
        {
            return;
        }

        m_ViewportTools.ViewTurn.Active = false;

        if (m_EditorCamera.IsOrthographic())
        {
            const float orthoRadius = bounds.Valid
                ? std::max({ boxSize.x, boxSize.y, boxSize.z }) * 0.5f
                : 0.0f;
            m_EditorCamera.Focus(centre, orthoRadius);
            return;
        }

        const float tanHalfFov = std::max(std::tan(glm::radians(m_EditorCamera.GetFOV()) * 0.5f), 0.01f);
        const float aspect = std::max(m_EditorCamera.GetAspectRatio(), 0.25f);
        float focusDist = WorldUnits::FromMeters(2.2f);
        if (bounds.Valid)
        {
            const float distV = (0.5f * boxSize.y * 1.18f) / tanHalfFov;
            const float distH = (0.5f * std::max(boxSize.x, boxSize.z) * 1.18f) / (tanHalfFov * aspect);
            focusDist = std::max({ distV, distH, WorldUnits::FromCentimeters(45.0f) });
        }
        const double entityRadius = bounds.Valid ? 0.5 * static_cast<double>(glm::length(boxSize)) : 0.0;

        // Avoid placing the camera behind an occluding mesh (e.g. looking sideways through a nearby ramp/wall).
        std::unordered_set<UUID> excluded;
        std::function<void(Entity)> excludeSubtree = [&](Entity e)
        {
            excluded.insert(e.GetUUID());
            if (!e.HasComponent<RelationshipComponent>())
                return;
            for (UUID cid : e.GetComponent<RelationshipComponent>().Children)
            {
                if (Entity c = m_ActiveScene->GetEntityByUUID(cid))
                    excludeSubtree(c);
            }
        };
        excludeSubtree(entity);

        struct Occluder
        {
            glm::dmat4 InvWorld;
            glm::vec3 LocalMin;
            glm::vec3 LocalMax;
        };
        std::vector<Occluder> occluders;
        auto meshView = m_ActiveScene->GetAllEntitiesWith<MeshComponent, WorldTransformComponent>();
        for (auto handle : meshView)
        {
            Entity cand(handle, m_ActiveScene.get());
            if (!cand || excluded.contains(cand.GetUUID()) || !m_ActiveScene->IsActiveInHierarchy(cand))
                continue;
            const WorldBounds wb = ComputeWorldBounds(*m_ActiveScene, cand, false);
            if (!wb.Valid)
                continue;
            if (wb.Max.y <= (bounds.Valid ? bounds.Min.y + boxSize.y * 0.15 : centre.y))
                continue;
            glm::vec3 lMin, lMax;
            if (!ComputeLocalMeshBounds(cand, lMin, lMax))
                continue;
            const glm::dmat4& w = cand.GetComponent<WorldTransformComponent>().WorldMatrix;
            if (std::abs(glm::determinant(w)) < 1e-12)
                continue;
            occluders.push_back({ glm::inverse(w), lMin, lMax });
        }

        auto clearFraction = [&](float pitch, float yaw, float dist) -> double
        {
            const glm::quat q(glm::vec3(-pitch, -yaw, 0.0f));
            const glm::vec3 fwd = glm::rotate(q, glm::vec3(0.0f, 0.0f, -1.0f));
            const glm::dvec3 camPos = centre - glm::dvec3(fwd) * static_cast<double>(dist);
            const double startT = (dist > 1e-3f) ? std::clamp((entityRadius * 0.55) / static_cast<double>(dist), 0.02, 0.5) : 0.02;

            double bestT = 1.0;
            for (const Occluder& occ : occluders)
            {
                const glm::dvec3 oA = glm::dvec3(occ.InvWorld * glm::dvec4(centre, 1.0));
                const glm::dvec3 oB = glm::dvec3(occ.InvWorld * glm::dvec4(camPos, 1.0));
                const glm::dvec3 oD = oB - oA;

                double tMin = startT;
                double tMax = bestT;
                bool hit = true;
                for (int axis = 0; axis < 3; ++axis)
                {
                    const double b0 = static_cast<double>(occ.LocalMin[axis]);
                    const double b1 = static_cast<double>(occ.LocalMax[axis]);
                    if (std::abs(oD[axis]) < 1e-9)
                    {
                        if (oA[axis] < b0 || oA[axis] > b1) { hit = false; break; }
                    }
                    else
                    {
                        double t1 = (b0 - oA[axis]) / oD[axis];
                        double t2 = (b1 - oA[axis]) / oD[axis];
                        if (t1 > t2) std::swap(t1, t2);
                        tMin = std::max(tMin, t1);
                        tMax = std::min(tMax, t2);
                        if (tMin > tMax) { hit = false; break; }
                    }
                }
                if (hit && tMin < bestT)
                    bestT = tMin;
            }
            return bestT;
        };

        float targetPitch = m_EditorCamera.GetPitch();
        float targetYaw = m_EditorCamera.GetYaw();
        double bestFrac = clearFraction(targetPitch, targetYaw, focusDist);
        if (bestFrac < 0.999)
        {
            float frontYaw = targetYaw;
            if (entity.HasComponent<WorldTransformComponent>())
            {
                const glm::mat4 w = m_Renderer
                    ? m_Renderer->ToRenderSpace(entity.GetComponent<WorldTransformComponent>().WorldMatrix)
                    : glm::mat4(entity.GetComponent<WorldTransformComponent>().WorldMatrix);
                const glm::vec3 entFwd = glm::vec3(w[2]);
                if (glm::length(glm::vec2(entFwd.x, entFwd.z)) > 1e-4f)
                    frontYaw = -std::atan2(entFwd.x, entFwd.z);
            }

            const float candidatePitches[] = { std::clamp(targetPitch, 0.08f, 0.45f), 0.22f, 0.45f };
            const float yawOffsets[] = { 0.0f, 0.55f, -0.55f, 1.1f, -1.1f, 1.57f, -1.57f, 2.2f, -2.2f, 3.14159f };
            float bestCandidatePitch = targetPitch;
            float bestCandidateYaw = targetYaw;
            double bestCandidateFrac = bestFrac;

            auto tryCandidates = [&](float baseYaw)
            {
                for (float p : candidatePitches)
                {
                    for (float dy : yawOffsets)
                    {
                        const float y = baseYaw + dy;
                        const double f = clearFraction(p, y, focusDist);
                        if (f > bestCandidateFrac)
                        {
                            bestCandidateFrac = f;
                            bestCandidatePitch = p;
                            bestCandidateYaw = y;
                            if (bestCandidateFrac >= 0.999)
                                return true;
                        }
                    }
                }
                return false;
            };

            if (!tryCandidates(targetYaw))
                tryCandidates(frontYaw);

            if (bestCandidateFrac > bestFrac + 0.05)
            {
                targetPitch = bestCandidatePitch;
                targetYaw = bestCandidateYaw;
                bestFrac = bestCandidateFrac;
                m_EditorCamera.SetOrientation(targetPitch, targetYaw);
            }
            if (bestFrac < 0.999)
                focusDist = std::max(focusDist * static_cast<float>(bestFrac) * 0.88f, WorldUnits::FromCentimeters(40.0f));
        }

        m_EditorCamera.SetFocalPoint(centre);
        m_EditorCamera.SetDistance(focusDist);
    }

    void EditorLayer::SnapSelectionToFloor()
    {
        if (!m_ActiveScene || !m_Renderer)
            return;
        const auto& selection = m_Selection.GetEntities();
        if (selection.empty())
            return;

        std::vector<Entity> tops;
        for (Entity entity : selection)
        {
            if (!entity)
                continue;
            const bool parentSelected = entity.HasComponent<RelationshipComponent>() &&
                                        entity.GetComponent<RelationshipComponent>().Parent != 0 &&
                                        m_Selection.Contains(m_ActiveScene->GetEntityByUUID(entity.GetComponent<RelationshipComponent>().Parent));
            if (!parentSelected)
                tops.push_back(entity);
        }

        std::unordered_set<UUID> excluded;
        std::function<void(Entity)> exclude = [&](Entity entity)
        {
            excluded.insert(entity.GetUUID());
            if (!entity.HasComponent<RelationshipComponent>())
                return;
            for (UUID childID : entity.GetComponent<RelationshipComponent>().Children)
            {
                if (Entity child = m_ActiveScene->GetEntityByUUID(childID))
                    exclude(child);
            }
        };
        for (Entity top : tops)
            exclude(top);

        for (Entity top : tops)
        {
            const WorldBounds mover = ComputeWorldBounds(*m_ActiveScene, top);
            if (!mover.Valid)
                continue;
            const double centreY = 0.5 * (mover.Min.y + mover.Max.y);

            double floorY = 0.0;
            bool found = false;
            for (auto handle : m_ActiveScene->GetAllEntitiesWith<MeshComponent, WorldTransformComponent>())
            {
                Entity candidate(handle, m_ActiveScene.get());
                if (excluded.contains(candidate.GetUUID()))
                    continue;
                const WorldBounds bounds = ComputeWorldBounds(*m_ActiveScene, candidate, false);
                if (!bounds.Valid)
                    continue;
                const bool overlapsX = bounds.Min.x < mover.Max.x && bounds.Max.x > mover.Min.x;
                const bool overlapsZ = bounds.Min.z < mover.Max.z && bounds.Max.z > mover.Min.z;
                if (!overlapsX || !overlapsZ || bounds.Max.y > centreY)
                    continue;
                if (!found || bounds.Max.y > floorY)
                {
                    floorY = bounds.Max.y;
                    found = true;
                }
            }

            struct SnapRays
            {
                UUID Entity = 0;
                double BoundsFloor = 0.0;
                double OriginY = 0.0;
                int Pending = 0;
                bool Hit = false;
                float NearestDistance = 0.0f;
            };
            auto snap = std::make_shared<SnapRays>();
            snap->Entity = top.GetUUID();
            snap->BoundsFloor = floorY;
            snap->OriginY = mover.Min.y - WorldUnits::FromMeters(0.01f);
            const glm::dvec3 centre = mover.Center();
            const glm::dvec3 halfInset = 0.25 * (mover.Max - mover.Min);
            const glm::vec2 offsets[5] = { { 0.0f, 0.0f }, { -1.0f, -1.0f }, { 1.0f, -1.0f }, { -1.0f, 1.0f }, { 1.0f, 1.0f } };
            snap->Pending = 5;
            for (const glm::vec2& offset : offsets)
            {
                const glm::dvec3 origin(centre.x + offset.x * halfInset.x, snap->OriginY, centre.z + offset.y * halfInset.z);
                m_Renderer->RequestRaycast(origin, glm::vec3(0.0f, -1.0f, 0.0f), WorldUnits::FromMeters(1000.0f), [this, snap](bool hit, float distance)
                {
                    if (hit && (!snap->Hit || distance < snap->NearestDistance))
                    {
                        snap->Hit = true;
                        snap->NearestDistance = distance;
                    }
                    if (--snap->Pending > 0)
                        return;
                    Entity entity = m_ActiveScene ? m_ActiveScene->GetEntityByUUID(snap->Entity) : Entity{};
                    if (!entity || !entity.HasComponent<WorldTransformComponent>())
                        return;
                    const WorldBounds now = ComputeWorldBounds(*m_ActiveScene, entity);
                    if (!now.Valid)
                        return;
                    const double floor = snap->Hit ? snap->OriginY - snap->NearestDistance : snap->BoundsFloor;
                    const double drop = floor - now.Min.y;
                    entity.SetWorldTransform(glm::translate(glm::dmat4(1.0), glm::dvec3(0.0, drop, 0.0)) *
                                             entity.GetComponent<WorldTransformComponent>().WorldMatrix);
                    m_HistoryCheckRequested = true;
                });
            }
        }
    }

    void EditorLayer::SnapSelectionToGrid()
    {
        if (!m_ActiveScene)
            return;
        const float step = m_ViewportTools.LocationSnapWorldUnits();
        if (step <= 0.0f)
            return;
        for (Entity entity : m_Selection.GetEntities())
        {
            if (!entity || !entity.HasComponent<WorldTransformComponent>())
                continue;
            const bool parentSelected = entity.HasComponent<RelationshipComponent>() &&
                                        entity.GetComponent<RelationshipComponent>().Parent != 0 &&
                                        m_Selection.Contains(m_ActiveScene->GetEntityByUUID(entity.GetComponent<RelationshipComponent>().Parent));
            if (parentSelected)
                continue;
            glm::dmat4 world = entity.GetComponent<WorldTransformComponent>().WorldMatrix;
            const glm::dvec3 position(world[3]);
            const double gridStep = step;
            world[3] = glm::dvec4(glm::round(position / gridStep) * gridStep, 1.0);
            entity.SetWorldTransform(world);
        }
        m_HistoryCheckRequested = true;
    }

    AssetHandle EditorLayer::GetShapeAsset(PrimitiveShape shape)
    {
        Ref<Project> project = Project::GetActive();
        if (!project)
            return 0;

        auto assetManager = project->GetEditorAssetManager();
        const std::string name = PrimitiveShapes::GetName(shape);
        const std::filesystem::path meshPath = std::filesystem::path("Shapes") / (name + ".nsmesh");
        if (const AssetHandle existing = assetManager->FindHandleByPath(meshPath, AssetType::StaticMesh); existing != 0)
            return existing;

        const std::filesystem::path sourcePath = std::filesystem::path("Shapes") / (name + ".gltf");
        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
        if (!std::filesystem::exists(assetDirectory / sourcePath) && PrimitiveShapes::WriteGltf(shape, assetDirectory / "Shapes").empty())
        {
            NOX_CORE_ERROR("Could not write the {} shape into {}", name, (assetDirectory / "Shapes").generic_string());
            return 0;
        }

        MeshImportSettings settings;
        settings.ImportSkeletalMeshes = false;
        settings.ImportAnimations = false;
        settings.StaticCombine = MeshCombineMode::CombineAll;
        settings.ImportScale = WorldUnits::PerSourceUnit(WorldUnits::SourceUnit::Meters);
        if (!assetManager->ImportModel(sourcePath, meshPath, settings))
            return 0;
        return assetManager->FindHandleByPath(meshPath, AssetType::StaticMesh);
    }

    AssetHandle EditorLayer::RegisterSceneAsset(const std::filesystem::path& scenePath)
    {
        Ref<Project> project = Project::GetActive();
        if (!project || scenePath.empty())
            return 0;
        auto assets = project->GetEditorAssetManager();
        std::error_code error;
        const std::filesystem::path relative = std::filesystem::relative(scenePath, Project::GetActiveAssetDirectory(), error);
        if (error || relative.empty() || relative.native().starts_with(std::filesystem::path("..").native()))
            return 0;
        AssetHandle handle = assets->FindHandleByPath(relative, AssetType::Scene);
        if (handle == 0)
        {
            assets->ImportAsset(relative, relative, AssetType::Scene);
            handle = assets->FindHandleByPath(relative, AssetType::Scene);
        }
        return handle;
    }

    void EditorLayer::AdoptStartSceneIfNone(const std::filesystem::path& scenePath)
    {
        Ref<Project> project = Project::GetActive();
        if (!project || project->GetConfig().StartScene != 0)
            return;
        if (const AssetHandle handle = RegisterSceneAsset(scenePath); handle != 0)
        {
            project->GetConfig().StartScene = handle;
            Project::SaveActive();
            NOX_CORE_INFO("Start Scene: {} (the project opens with it; Settings > Start Scene changes it)", scenePath.filename().string());
        }
    }

    void EditorLayer::CreateBasicInput()
    {
        Ref<Project> project = Project::GetActive();
        if (!project)
            return;
        auto assets = project->GetEditorAssetManager();
        const std::filesystem::path folder = Project::GetActiveAssetDirectory() / "Input";
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        if (error)
            return;

        // An action file (kept if it is there already) and its handle.
        auto action = [&](const char* name, InputValueType type, const char* description) -> AssetHandle
        {
            const std::filesystem::path relative = std::filesystem::path("Input") / (std::string(name) + ".ninputaction");
            if (const AssetHandle existing = assets->FindHandleByPath(relative, AssetType::InputAction))
                return existing;
            InputActionData data;
            data.ValueType = type;
            data.Description = description;
            if (!std::filesystem::exists(Project::GetActiveAssetDirectory() / relative, error) &&
                !InputAssetIO::SaveAction(Project::GetActiveAssetDirectory() / relative, data))
                return 0;
            assets->ImportAsset(relative, relative, AssetType::InputAction);
            return assets->FindHandleByPath(relative, AssetType::InputAction);
        };
        const AssetHandle move = action("IA_Move", InputValueType::Axis2D, "Walk / fly: X right, Y forward");
        const AssetHandle mouseLook = action("IA_MouseLook", InputValueType::Axis2D, "The mouse's motion (pixels this frame, Y up), while IA_LookHold is held");
        const AssetHandle gamepadLook = action("IA_GamepadLook", InputValueType::Axis2D, "The right stick, scaled to pixels a frame like the mouse");
        const AssetHandle fly = action("IA_Fly", InputValueType::Axis1D, "Up (+1) and down (-1)");
        const AssetHandle fast = action("IA_Fast", InputValueType::Bool, "Held: move faster");
        const AssetHandle lookHold = action("IA_LookHold", InputValueType::Bool, "Held: the mouse looks (the cursor is locked)");

        const std::filesystem::path contextRelative = "Input/IMC_Default.ninputcontext";
        AssetHandle context = assets->FindHandleByPath(contextRelative, AssetType::InputMappingContext);
        if (!context && !std::filesystem::exists(Project::GetActiveAssetDirectory() / contextRelative, error))
        {
            InputModifier swizzle;
            swizzle.Type = InputModifierType::Swizzle;
            InputModifier negateX;
            negateX.Type = InputModifierType::Negate;
            negateX.NegateY = negateX.NegateZ = false;
            InputModifier negateY;
            negateY.Type = InputModifierType::Negate;
            negateY.NegateX = negateY.NegateZ = false;
            InputModifier deadZone; // (Radial 0.2..1)
            InputModifier stickToPixels;
            stickToPixels.Type = InputModifierType::Scale;
            stickToPixels.Scale = { 12.0f, 12.0f, 1.0f };

            InputMappingContextData data;
            data.Description = "The Basic template's controls: keyboard and mouse, and a gamepad";
            auto map = [&](AssetHandle target, Key key, std::vector<InputModifier> modifiers, const char* mappable = "", const char* display = "")
            {
                data.Mappings.push_back({ static_cast<uint64_t>(target), key, std::move(modifiers), {}, mappable, display });
            };
            map(move, Key::W, { swizzle }, "MoveForward", "Move Forward");
            map(move, Key::S, { swizzle, negateY }, "MoveBack", "Move Back");
            map(move, Key::A, { negateX }, "MoveLeft", "Move Left");
            map(move, Key::D, {}, "MoveRight", "Move Right");
            map(move, Key::GamepadLeftStick, { deadZone });
            map(mouseLook, Key::MouseXY, {});
            map(gamepadLook, Key::GamepadRightStick, { deadZone, stickToPixels });
            map(fly, Key::E, {}, "FlyUp", "Fly Up");
            map(fly, Key::Q, { negateX }, "FlyDown", "Fly Down");
            map(fly, Key::GamepadRightTrigger, {});
            map(fly, Key::GamepadLeftTrigger, { negateX });
            map(fast, Key::LeftShift, {}, "Fast", "Move Faster");
            map(fast, Key::GamepadLeftShoulder, {});
            map(lookHold, Key::MouseRight, {}, "LookHold", "Hold to Look");
            if (InputAssetIO::SaveContext(Project::GetActiveAssetDirectory() / contextRelative, data))
            {
                assets->ImportAsset(contextRelative, contextRelative, AssetType::InputMappingContext);
                context = assets->FindHandleByPath(contextRelative, AssetType::InputMappingContext);
            }
        }
        if (context && project->GetConfig().InputContexts.empty())
        {
            project->GetConfig().InputContexts.push_back({ context, 0 });
            Project::SaveActive();
            NOX_CORE_INFO("Input: Input/IMC_Default is the project's default mapping context (Project Settings > Input)");
        }
    }

    void EditorLayer::CreateBasicScene()
    {
        NewScene();
        Scene& scene = *m_EditorScene;

        const std::string lighting = "Lighting";
        scene.AddFolder(lighting);

        Entity sky = scene.CreateEntity("Sky");
        auto& skyEnv = sky.AddComponent<EnvironmentLightComponent>();
        skyEnv.Source = EnvironmentSource::ProceduralSky;
        skyEnv.HeightFog = true;
        sky.AddComponent<FolderComponent>(lighting);

        Entity sun = scene.CreateEntity("Sun");
        sun.AddComponent<FolderComponent>(lighting);
        sun.AddComponent<DirectionalLightComponent>().Intensity = DefaultSkySunIntensity;
        sun.GetComponent<TransformComponent>().Rotation = glm::eulerAngles(DefaultSkySunRotation());
        sun.MarkTransformDirty();

        if (const AssetHandle plane = GetShapeAsset(PrimitiveShape::Plane); plane != 0)
        {
            Entity floor = scene.CreateEntity("Floor");
            auto& instance = floor.AddComponent<ModelInstanceComponent>();
            instance.Model = plane;
            instance.AtFileLayout = true;
            auto& floorTransform = floor.GetComponent<TransformComponent>();
            floorTransform.Translation = glm::dvec3(0.0, 0.0, 0.0);
            floorTransform.Scale = glm::vec3(50.0f, 1.0f, 50.0f);
            floor.MarkTransformDirty();
            if (const AssetHandle grid = GetWorldGridMaterial(); grid != 0)
                floor.AddComponent<MaterialComponent>().MaterialAssets = { grid };
            floor.AddComponent<RigidBody3DComponent>().Type = RigidBody3DComponent::BodyType::Static;
            auto& box = floor.AddComponent<BoxCollider3DComponent>();
            box.HalfExtents = glm::vec3(WorldUnits::FromMeters(0.5f), WorldUnits::FromMeters(0.05f), WorldUnits::FromMeters(0.5f));
            box.Offset = glm::vec3(0.0f, -WorldUnits::FromMeters(0.05f), 0.0f);
            AssetManager::RequestAsset(plane);
        }

        CreateBasicInput();

        // A perspective camera that flies in Play (the project's FlyCamera behaviour: the editor camera's fly mode).
        Entity camera = scene.CreateEntity("Camera");
        auto& cameraComponent = camera.AddComponent<CameraComponent>();
        cameraComponent.Primary = true;
        cameraComponent.Camera.SetProjectionType(SceneCamera::ProjectionType::Perspective);
        auto& cameraTransform = camera.GetComponent<TransformComponent>();
        cameraTransform.Translation = glm::dvec3(0.0, WorldUnits::FromMeters(2.0f), WorldUnits::FromMeters(8.0f));
        cameraTransform.Rotation = glm::vec3(glm::radians(-12.0f), 0.0f, 0.0f);
        camera.MarkTransformDirty();
        if (const std::filesystem::path csproj = ScriptEngine::GetProjectScriptsProject();
            !csproj.empty() && (std::filesystem::exists(csproj.parent_path() / "FlyCamera.cs") || std::filesystem::exists(csproj.parent_path() / "Source" / "FlyCamera.cs")))
            camera.AddComponent<ScriptComponent>().ClassNames = { Project::GetActive()->GetConfig().Name + ".FlyCamera" };

        const std::filesystem::path path = Project::GetActiveAssetDirectory() / "Scenes" / "Main.nox";
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        SerializeScene(m_EditorScene, path);
        m_EditorScenePath = path;
        AdoptStartSceneIfNone(path);
        ProjectLibrary::ClearPendingBasicScene(Project::GetActiveProjectDirectory());
        SetSceneContext(m_ActiveScene);
        m_HistoryCheckRequested = true;
        m_ApplyBasicSceneView = true;
        ApplyBasicSceneView();
    }

    void EditorLayer::Create2DScene()
    {
        NewScene();
        Entities2D::BuildTemplate(*m_EditorScene);
        const std::filesystem::path path = Project::GetActiveAssetDirectory() / "Scenes" / "Main.nox";
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        SerializeScene(m_EditorScene, path);
        m_EditorScenePath = path;
        AdoptStartSceneIfNone(path);
        ProjectLibrary::ClearPendingBasicScene(Project::GetActiveProjectDirectory());
        SetSceneContext(m_ActiveScene);
        m_HistoryCheckRequested = true;
        UpdateView2D(false);
    }

    AssetHandle EditorLayer::GetWorldGridMaterial()
    {
        Ref<Project> project = Project::GetActive();
        if (!project)
            return 0;
        auto assets = project->GetEditorAssetManager();
        const std::filesystem::path folder = "Materials/WorldGrid";
        const std::filesystem::path materialPath = folder / "WorldGrid.nmat";
        if (const AssetHandle existing = assets->FindHandleByPath(materialPath, AssetType::Material); existing != 0)
            return existing;

        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
        std::error_code error;
        std::filesystem::create_directories(assetDirectory / folder, error);

        // UE5-style WorldGrid texture: one 5 m x 5 m tile (1024 px) on a clean light neutral grey --
        // bold dark border every 5 m (aligning with the 10 m viewport grid), crisp 1 m lines, and faint 50 cm subdivisions.
        const std::filesystem::path texturePath = folder / "WorldGrid.png";
        if (!std::filesystem::exists(assetDirectory / texturePath, error))
        {
            constexpr int size = 1024;
            std::vector<uint8_t> pixels(size * size * 3);
            auto lineShade = [](int p) -> int
            {
                const int fromMajor = std::min(p, size - 1 - p); // 5 m crisp UE 5.8 major border (thin, not thick black bars)
                if (fromMajor < 3)
                    return 112;
                // 5 subdivisions of 1 m each
                const double mDist = std::abs(std::fmod(static_cast<double>(p) * 5.0 / size + 0.5, 1.0) - 0.5) * (size / 5.0);
                if (mDist < 1.2)
                    return 156; // 1 m crisp line
                // 10 subdivisions of 50 cm each
                const double halfDist = std::abs(std::fmod(static_cast<double>(p) * 10.0 / size + 0.5, 1.0) - 0.5) * (size / 10.0);
                if (halfDist < 0.7)
                    return 186; // 50 cm subtle line
                return 0;
            };
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x)
                {
                    int shade = 206;
                    const int a = lineShade(x), b = lineShade(y);
                    if (a != 0)
                        shade = std::min(shade, a);
                    if (b != 0)
                        shade = std::min(shade, b);
                    uint8_t* pixel = &pixels[(static_cast<size_t>(y) * size + x) * 3];
                    pixel[0] = pixel[1] = pixel[2] = static_cast<uint8_t>(shade);
                }
            if (!stbi_write_png((assetDirectory / texturePath).string().c_str(), size, size, 3, pixels.data(), size * 3))
            {
                NOX_CORE_ERROR("World grid: could not write {}", (assetDirectory / texturePath).generic_string());
                return 0;
            }
        }
        if (assets->FindHandleByPath(texturePath, AssetType::Texture2D) == 0)
            assets->ImportAsset(texturePath, {}, AssetType::Texture2D);
        const AssetHandle texture = assets->FindHandleByPath(texturePath, AssetType::Texture2D);
        if (texture == 0)
        {
            NOX_CORE_ERROR("World grid: {} could not be imported", texturePath.generic_string());
            return 0;
        }

        // True UE 5.8 triplanar WorldAlignedTexture graph: blends XZ (floor), XY (N/S walls), and ZY (E/W walls)
        // by abs(PixelNormal)^8 so floors, ramps, and vertical walls all show crisp 1 m / 5 m squares with zero stretching.
        const std::filesystem::path graphPath = folder / "WorldGrid.nmatgraph";
        if (!std::filesystem::exists(assetDirectory / graphPath, error))
        {
            const float tileUnits = WorldUnits::FromMeters(5.0f);
            const uint64_t texId = static_cast<uint64_t>(texture);
            const std::string graph = std::format(
                "Domain: MaterialGraph\n"
                "OutputNode: 1\n"
                "NextNodeId: 18\n"
                "Nodes:\n"
                "  - Id: 1\n    Type: Material Output\n    Position: [1200, 0]\n    Properties:\n      []\n"
                "  - Id: 2\n    Type: World Position\n    Position: [0, 0]\n    Properties:\n      []\n"
                "  - Id: 3\n    Type: Divide\n    Position: [180, 0]\n    Properties:\n"
                "      - Name: A\n        Value:\n          Float: 0\n"
                "      - Name: B\n        Value:\n          Float: {}\n"
                "  - Id: 4\n    Type: Component Mask\n    Position: [360, -140]\n    Properties:\n"
                "      - Name: R\n        Value:\n          Bool: true\n"
                "      - Name: G\n        Value:\n          Bool: false\n"
                "      - Name: B\n        Value:\n          Bool: true\n"
                "      - Name: A\n        Value:\n          Bool: false\n"
                "  - Id: 5\n    Type: Texture Sample\n    Position: [560, -140]\n    Properties:\n"
                "      - Name: Texture\n        Value:\n          U64: {}\n"
                "      - Name: Parameter Name\n        Value:\n          Str: Grid\n"
                "      - Name: Normal Map\n        Value:\n          Bool: false\n"
                "  - Id: 6\n    Type: Constant\n    Position: [960, 260]\n    Properties:\n"
                "      - Name: Value\n        Value:\n          Float: 0.78\n"
                "  - Id: 7\n    Type: Component Mask\n    Position: [360, 0]\n    Properties:\n"
                "      - Name: R\n        Value:\n          Bool: true\n"
                "      - Name: G\n        Value:\n          Bool: true\n"
                "      - Name: B\n        Value:\n          Bool: false\n"
                "      - Name: A\n        Value:\n          Bool: false\n"
                "  - Id: 8\n    Type: Texture Sample\n    Position: [560, 0]\n    Properties:\n"
                "      - Name: Texture\n        Value:\n          U64: {}\n"
                "      - Name: Parameter Name\n        Value:\n          Str: Grid\n"
                "      - Name: Normal Map\n        Value:\n          Bool: false\n"
                "  - Id: 9\n    Type: Component Mask\n    Position: [360, 140]\n    Properties:\n"
                "      - Name: R\n        Value:\n          Bool: false\n"
                "      - Name: G\n        Value:\n          Bool: true\n"
                "      - Name: B\n        Value:\n          Bool: true\n"
                "      - Name: A\n        Value:\n          Bool: false\n"
                "  - Id: 10\n    Type: Texture Sample\n    Position: [560, 140]\n    Properties:\n"
                "      - Name: Texture\n        Value:\n          U64: {}\n"
                "      - Name: Parameter Name\n        Value:\n          Str: Grid\n"
                "      - Name: Normal Map\n        Value:\n          Bool: false\n"
                "  - Id: 11\n    Type: Pixel Normal\n    Position: [0, 320]\n    Properties:\n      []\n"
                "  - Id: 12\n    Type: Abs\n    Position: [180, 320]\n    Properties:\n      []\n"
                "  - Id: 13\n    Type: Power\n    Position: [360, 320]\n    Properties:\n"
                "      - Name: Base\n        Value:\n          Float: 0\n"
                "      - Name: Exponent\n        Value:\n          Float: 8\n"
                "  - Id: 14\n    Type: Component Mask\n    Position: [560, 300]\n    Properties:\n"
                "      - Name: R\n        Value:\n          Bool: true\n"
                "      - Name: G\n        Value:\n          Bool: false\n"
                "      - Name: B\n        Value:\n          Bool: false\n"
                "      - Name: A\n        Value:\n          Bool: false\n"
                "  - Id: 15\n    Type: Component Mask\n    Position: [560, 420]\n    Properties:\n"
                "      - Name: R\n        Value:\n          Bool: false\n"
                "      - Name: G\n        Value:\n          Bool: true\n"
                "      - Name: B\n        Value:\n          Bool: false\n"
                "      - Name: A\n        Value:\n          Bool: false\n"
                "  - Id: 16\n    Type: Lerp\n    Position: [780, 60]\n    Properties:\n"
                "      - Name: A\n        Value:\n          Float: 0\n"
                "      - Name: B\n        Value:\n          Float: 1\n"
                "      - Name: Alpha\n        Value:\n          Float: 0.5\n"
                "  - Id: 17\n    Type: Lerp\n    Position: [980, 0]\n    Properties:\n"
                "      - Name: A\n        Value:\n          Float: 0\n"
                "      - Name: B\n        Value:\n          Float: 1\n"
                "      - Name: Alpha\n        Value:\n          Float: 0.5\n"
                "Links:\n"
                "  - FromNode: 2\n    FromPin: 0\n    ToNode: 3\n    ToPin: 0\n"
                "  - FromNode: 3\n    FromPin: 0\n    ToNode: 4\n    ToPin: 0\n"
                "  - FromNode: 4\n    FromPin: 0\n    ToNode: 5\n    ToPin: 0\n"
                "  - FromNode: 3\n    FromPin: 0\n    ToNode: 7\n    ToPin: 0\n"
                "  - FromNode: 7\n    FromPin: 0\n    ToNode: 8\n    ToPin: 0\n"
                "  - FromNode: 3\n    FromPin: 0\n    ToNode: 9\n    ToPin: 0\n"
                "  - FromNode: 9\n    FromPin: 0\n    ToNode: 10\n    ToPin: 0\n"
                "  - FromNode: 11\n    FromPin: 0\n    ToNode: 12\n    ToPin: 0\n"
                "  - FromNode: 12\n    FromPin: 0\n    ToNode: 13\n    ToPin: 0\n"
                "  - FromNode: 13\n    FromPin: 0\n    ToNode: 14\n    ToPin: 0\n"
                "  - FromNode: 13\n    FromPin: 0\n    ToNode: 15\n    ToPin: 0\n"
                "  - FromNode: 8\n    FromPin: 0\n    ToNode: 16\n    ToPin: 0\n"
                "  - FromNode: 10\n    FromPin: 0\n    ToNode: 16\n    ToPin: 1\n"
                "  - FromNode: 14\n    FromPin: 0\n    ToNode: 16\n    ToPin: 2\n"
                "  - FromNode: 16\n    FromPin: 0\n    ToNode: 17\n    ToPin: 0\n"
                "  - FromNode: 5\n    FromPin: 0\n    ToNode: 17\n    ToPin: 1\n"
                "  - FromNode: 15\n    FromPin: 0\n    ToNode: 17\n    ToPin: 2\n"
                "  - FromNode: 17\n    FromPin: 0\n    ToNode: 1\n    ToPin: 0\n"
                "  - FromNode: 6\n    FromPin: 0\n    ToNode: 1\n    ToPin: 2\n"
                "Parameters:\n"
                "  []\n",
                tileUnits, texId, texId, texId);
            std::ofstream(assetDirectory / graphPath, std::ios::binary | std::ios::trunc) << graph;
        }
        if (assets->FindHandleByPath(graphPath, AssetType::MaterialGraph) == 0 && assets->RegisterExistingFile(graphPath, AssetType::MaterialGraph) == 0)
        {
            NOX_CORE_ERROR("World grid: {} could not be registered", graphPath.generic_string());
            return 0;
        }

        MaterialData material;
        material.Name = "WorldGrid";
        material.SurfaceGraph = graphPath.generic_string();
        material.RoughnessFactor = 0.85f;
        if (!MaterialSerializer::Serialize(assetDirectory / materialPath, material))
        {
            NOX_CORE_ERROR("World grid: could not write {}", (assetDirectory / materialPath).generic_string());
            return 0;
        }
        const AssetHandle handle = assets->RegisterExistingFile(materialPath, AssetType::Material);
        if (handle != 0)
            NOX_CORE_INFO("World grid: {} (1 m squares, 10 cm lines, laid out in world space by {})", materialPath.generic_string(), graphPath.generic_string());
        return handle;
    }

    void EditorLayer::ApplyBasicSceneView()
    {
        m_EditorCamera.SetFocalPoint(glm::dvec3(0.0));
        m_EditorCamera.SetDistance(WorldUnits::FromMeters(15.0f));
        m_EditorCamera.SetOrientation(glm::radians(25.0f), glm::radians(35.0f));
    }

    void EditorLayer::CaptureProjectThumbnail()
    {
        Ref<Project> project = Project::GetActive();
        Ref<Texture2D> image = m_Renderer ? m_Renderer->GetSceneResourceRef() : nullptr;
        if (!project || !image || image->GetWidth() < 16 || image->GetHeight() < 16)
            return;
        const std::filesystem::path file = ProjectLibrary::ThumbnailPath(Project::GetActiveProjectDirectory());
        const bool bgra = m_Renderer->IsSurfaceFormatBGRA();
        m_Renderer->ReadbackTexture(std::move(image), [file, bgra](std::vector<uint8_t> pixels, uint32_t width, uint32_t height)
        {
            if (pixels.size() != static_cast<size_t>(width) * height * 4 || width == 0 || height == 0)
                return;
            constexpr uint32_t outWidth = 384, outHeight = 216;
            uint32_t cropWidth = width, cropHeight = static_cast<uint32_t>(width * 9ull / 16ull);
            if (cropHeight > height)
            {
                cropHeight = height;
                cropWidth = static_cast<uint32_t>(height * 16ull / 9ull);
            }
            const uint32_t x0 = (width - cropWidth) / 2, y0 = (height - cropHeight) / 2;
            std::vector<uint8_t> out(static_cast<size_t>(outWidth) * outHeight * 4);
            for (uint32_t y = 0; y < outHeight; ++y)
            {
                for (uint32_t x = 0; x < outWidth; ++x)
                {
                    const uint32_t sx0 = x0 + x * cropWidth / outWidth, sx1 = std::max(sx0 + 1, x0 + (x + 1) * cropWidth / outWidth);
                    const uint32_t sy0 = y0 + y * cropHeight / outHeight, sy1 = std::max(sy0 + 1, y0 + (y + 1) * cropHeight / outHeight);
                    uint32_t sum[3] = { 0, 0, 0 }, count = 0;
                    for (uint32_t sy = sy0; sy < sy1 && sy < height; ++sy)
                    {
                        for (uint32_t sx = sx0; sx < sx1 && sx < width; ++sx)
                        {
                            const uint8_t* texel = &pixels[(static_cast<size_t>(sy) * width + sx) * 4];
                            sum[0] += texel[0];
                            sum[1] += texel[1];
                            sum[2] += texel[2];
                            ++count;
                        }
                    }
                    uint8_t* target = &out[(static_cast<size_t>(y) * outWidth + x) * 4];
                    count = std::max(count, 1u);
                    target[0] = static_cast<uint8_t>(sum[bgra ? 2 : 0] / count);
                    target[1] = static_cast<uint8_t>(sum[1] / count);
                    target[2] = static_cast<uint8_t>(sum[bgra ? 0 : 2] / count);
                    target[3] = 255;
                }
            }
            std::error_code error;
            std::filesystem::create_directories(file.parent_path(), error);
            if (!stbi_write_png(file.string().c_str(), outWidth, outHeight, 4, out.data(), outWidth * 4))
                NOX_CORE_WARN("Project thumbnail: cannot write {}", file.generic_string());
        });
    }

    void EditorLayer::SaveEditorCameras()
    {
        if (!Project::GetActive() || m_EditorScenePath.empty())
            return;
        const std::string scene = m_EditorScenePath.generic_string();
        std::vector<std::string> lines = ReadEditorCameraLines();
        std::erase_if(lines, [&](const std::string& line) { return line.rfind(scene + "|", 0) == 0; });
        for (int index = 0; index < kMaxViewports; ++index)
        {
            const ViewportSlot& slot = m_Viewports[index];
            if (index != m_ActiveViewport && !slot.CameraSet)
                continue;
            const EditorCamera& camera = index == m_ActiveViewport ? m_EditorCamera : slot.Camera;
            const glm::dvec3 focal = camera.GetFocalPoint();
            char line[512];
            std::snprintf(line, sizeof(line), "%s|%d|%.17g %.17g %.17g %.6g %.6g %.6g %d %.6g",
                          scene.c_str(), index, focal.x, focal.y, focal.z,
                          camera.GetDistance(), camera.GetPitch(), camera.GetYaw(),
                          static_cast<int>(camera.GetViewMode()), camera.GetOrthoHalfHeight());
            lines.push_back(line);
        }
        std::error_code error;
        std::filesystem::create_directories(EditorCamerasFile().parent_path(), error);
        std::ofstream out(EditorCamerasFile(), std::ios::trunc);
        for (const std::string& entry : lines)
            out << entry << "\n";
    }

    bool EditorLayer::RestoreEditorCameras()
    {
        bool activeRestored = false;
        if (!Project::GetActive() || m_EditorScenePath.empty())
            return activeRestored;
        const std::string prefix = m_EditorScenePath.generic_string() + "|";
        for (const std::string& line : ReadEditorCameraLines())
        {
            if (line.rfind(prefix, 0) != 0)
                continue;
            int index = -1, mode = 0;
            glm::dvec3 focal(0.0);
            float distance = 0.0f, pitch = 0.0f, yaw = 0.0f, orthoHalfHeight = 10.0f;
            if (sscanf(line.c_str() + prefix.size(), "%d|%lf %lf %lf %f %f %f %d %f",
                       &index, &focal.x, &focal.y, &focal.z, &distance, &pitch, &yaw,
                       &mode, &orthoHalfHeight) != 9 || index < 0 || index >= kMaxViewports ||
                mode < 0 || mode > static_cast<int>(EditorViewMode::Right))
                continue;
            EditorCamera& camera = index == m_ActiveViewport ? m_EditorCamera : m_Viewports[index].Camera;
            camera.SetViewMode(static_cast<EditorViewMode>(mode));
            camera.SetFocalPoint(focal);
            camera.SetDistance(distance);
            camera.SetOrientation(pitch, yaw);
            if (camera.IsOrthographic())
                camera.SetOrthoHalfHeight(orthoHalfHeight);
            m_Viewports[index].CameraSet = true;
            activeRestored |= (index == m_ActiveViewport);
        }
        return activeRestored;
    }

    void EditorLayer::WriteMaterialShaderEditorSettings()
    {
        const std::filesystem::path projectDirectory = Project::GetActiveProjectDirectory();
        const std::filesystem::path shaderFolder = std::filesystem::absolute("assets/shaders").lexically_normal();
        CustomLitShaders::WriteCodeEditorConfig(projectDirectory, shaderFolder);

        const std::filesystem::path settingsPath = projectDirectory / ".vscode" / "settings.json";
        const std::string folder = shaderFolder.generic_string();
        nlohmann::json settings = nlohmann::json::object();
        std::error_code error;
        if (std::filesystem::exists(settingsPath, error))
        {
            std::ifstream file(settingsPath, std::ios::binary);
            std::stringstream text;
            text << file.rdbuf();
            settings = nlohmann::json::parse(text.str(), nullptr, false);
            if (settings.is_discarded() || !settings.is_object())
                return;
        }
        nlohmann::json& paths = settings["slang.additionalSearchPaths"];
        if (!paths.is_array())
            paths = nlohmann::json::array();
        for (const nlohmann::json& path : paths)
        {
            if (path.is_string() && path.get<std::string>() == folder)
                return;
        }
        paths.push_back(folder);
        std::filesystem::create_directories(settingsPath.parent_path(), error);
        std::ofstream out(settingsPath, std::ios::binary | std::ios::trunc);
        out << settings.dump(4) << "\n";
    }

    std::string EditorLayer::CustomLitSignature() const
    {
        std::string signature;
        const Ref<Project> project = Project::GetActive();
        if (!project)
            return signature;
        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
        for (const auto& [handle, metadata] : project->GetEditorAssetManager()->GetAssetRegistry())
        {
            if (metadata.Type != AssetType::MaterialShader && metadata.Type != AssetType::MaterialGraph)
                continue;
            std::error_code error;
            const std::filesystem::path file = assetDirectory / metadata.FilePath;
            const auto written = std::filesystem::last_write_time(file, error);
            const auto size = error ? 0 : std::filesystem::file_size(file, error);
            signature += metadata.FilePath.generic_string() + '|' +
                         std::to_string(error ? 0ll : static_cast<long long>(written.time_since_epoch().count())) + '|' +
                         std::to_string(size) + '\n';
        }
        return signature;
    }

    void EditorLayer::PollCustomLitShaders()
    {
        if (!m_Renderer || !Project::GetActive())
            return;
        std::string signature = CustomLitSignature();
        if (signature == m_CustomLitSignature)
            return;
        m_CustomLitSignature = std::move(signature);
        bool complete = true;
        const std::vector<CustomLitSource> sources = CustomLitShaders::GatherProjectSources(complete);
        if (!sources.empty())
            WriteMaterialShaderEditorSettings();
        bool graphsComplete = true;
        const std::vector<ProjectMaterialGraph> graphs = GatherProjectMaterialGraphs(graphsComplete);
        NOX_CORE_INFO("Custom Lit: Material Shaders or material graphs changed, building them again");
        m_Renderer->SetCustomLitShaders(sources, graphs);
    }

    void EditorLayer::UpdateHistory()
    {
        if (m_SceneState != SceneState::Edit || !m_ActiveScene || !Project::GetActive())
            return;
        EditorHistory::FrameInfo frame;
        frame.InteractionActive = m_ViewportTools.GizmoUsing || Editor2D::Get().IsStroking();
        frame.InteractionEnded = m_HistoryCheckRequested || (m_ViewportTools.GizmoWasUsing && !m_ViewportTools.GizmoUsing);
        // A timeline preview poses its targets (not edits): nothing is taken while it runs; when it ends (what they had back) the
        // scene is checked once, so an edit made meanwhile to something else becomes a step then.
        const bool previewing = m_AssetEditors.AnyPreviewing();
        if (previewing)
        {
            frame.InteractionActive = true;
            frame.InteractionEnded = false;
        }
        else if (m_TimelinePreviewWasOn)
            frame.InteractionEnded = true;
        m_TimelinePreviewWasOn = previewing;
        m_ViewportTools.GizmoWasUsing = m_ViewportTools.GizmoUsing;
        m_HistoryCheckRequested = false;
        frame.AssetsLoading = Project::GetActive()->GetEditorAssetManager()->GetLoadingCount() > 0;
        if (Entity watched = m_Selection.GetPrimary())
            frame.Watched = watched.GetUUID();
        frame.ExternalStep = std::move(m_HistoryExternalStep); // (an MCP edit this frame: one step with its name)
        m_HistoryExternalStep.clear();
        m_History.Update(m_ActiveScene, frame);
        UpdateSceneDirtyState();
    }

    void EditorLayer::UpdateSceneDirtyState()
    {
        const size_t position = m_History.GetPosition();
        if (m_SceneCleanPending)
        {
            m_SceneCleanPending = false;
            m_SceneDirty = false;
            m_HistoryPositionSeen = position;
        }
        else if (position != m_HistoryPositionSeen)
        {
            m_SceneDirty = true;
            m_HistoryPositionSeen = position;
        }
        UpdatePrefabMode();
        // The window's title: project, scene, and * while there is something unsaved (as every editor does).
        if (auto win = Application::Get().getWindow(); win && win->getHandle() && Project::GetActive())
        {
            const std::string scene = m_PrefabMode.Active ? "Prefab: " + m_PrefabMode.Name
                                    : m_EditorScenePath.empty() ? std::string("Untitled") : m_EditorScenePath.stem().string();
            const std::string title = "Nox Editor - " + Project::GetActive()->GetConfig().Name + " - " + scene + (HasUnsavedChanges() ? " *" : "");
            if (title != m_WindowTitleShown)
            {
                m_WindowTitleShown = title;
                SDL_SetWindowTitle(win->getHandle(), title.c_str());
            }
        }
    }

    void EditorLayer::SetSceneContext(const Ref<Scene>& scene)
    {
        // The selection first: the panels read it for the new scene (same ids kept: undo / redo, Play; others dropped).
        m_Selection.SetScene(scene);
        m_SceneHierarchyPanel.SetContext(scene);
        m_InspectorPanel.SetContext(scene);
    }

    bool EditorLayer::HasUnsavedChanges(uint32_t scope) const
    {
        if ((scope & UnsavedScene) && (m_SceneDirty || std::any_of(m_Parked.begin(), m_Parked.end(), [](const auto& d) { return d.Dirty; })))
            return true;
        if ((scope & UnsavedMixer) && AudioMixer::IsDirty())
            return true;
        return (scope & UnsavedAssets) && (m_AssetEditors.HasUnsaved() || MaterialEdits::Any());
    }

    void EditorLayer::ShowSaveChangesDialog(const std::string& text, std::function<void()> save, std::function<void()> dontSave)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;
        Ref<NoxUI::UILabel> label(new NoxUI::UILabel(text, 16.0f));
        label->WordWrap = true;
        label->WidthMode = NoxUI::UISizeMode::Fill;
        std::vector<NoxUI::UIModal::Button> buttons;
        buttons.push_back({ "Save", std::move(save), true });
        buttons.push_back({ "Don't Save", std::move(dontSave) });
        buttons.push_back({ "Cancel", {} });
        NoxUI::UIModal::ShowCustom(uiLayer->GetContext(), "Save changes?", label, std::move(buttons), 480.0f);
    }

    void EditorLayer::ConfirmUnsavedChanges(const std::string& action, std::function<void()> proceed, uint32_t scope)
    {
        if (scope & UnsavedScene)
        {
            m_AssetEditors.EndPreviews();
            m_HistoryCheckRequested = true;
            UpdateHistory();
        }
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!HasUnsavedChanges(scope) || !uiLayer)
        {
            if (proceed)
                proceed();
            return;
        }
        // What is unsaved, by name.
        std::vector<std::string> unsaved;
        if ((scope & UnsavedScene) && m_SceneDirty)
            unsaved.push_back(m_PrefabMode.Active ? "the prefab " + m_PrefabMode.Name : "the scene " + (m_EditorScenePath.empty() ? std::string("(untitled)") : m_EditorScenePath.filename().string()));
        if (scope & UnsavedScene)
            for (const auto& d : m_Parked)
                if (d.Dirty)
                    unsaved.push_back(d.Prefab.Active ? "the prefab " + d.Prefab.Name : d.Path.empty() ? "Untitled" : d.Path.filename().string());
        if (scope & UnsavedAssets)
        {
            for (std::string& name : m_AssetEditors.UnsavedNames())
                unsaved.push_back(std::move(name));
            for (AssetHandle material : MaterialEdits::Unsaved()) // (edited in the Inspector, no window open)
                if (!m_AssetEditors.Find(material))
                    unsaved.push_back("the material " + AssetDisplayName(material));
        }
        if ((scope & UnsavedMixer) && AudioMixer::IsDirty())
            unsaved.push_back("the audio mixer");
        std::string list;
        for (size_t i = 0; i < unsaved.size(); ++i)
            list += (i == 0 ? "" : i + 1 == unsaved.size() ? " and " : ", ") + unsaved[i];

        ShowSaveChangesDialog("You have unsaved changes in " + list + ".\nSave them before " + action + "?",
            [this, proceed, scope]()
            {
                const auto finish = [this, proceed, scope]()
                {
                    if (scope & UnsavedAssets)
                    {
                        m_AssetEditors.SaveAll();
                        MaterialEdits::SaveAll();
                    }
                    if ((scope & UnsavedMixer) && AudioMixer::IsDirty())
                        AudioMixer::Save();
                    // Still unsaved (Save As was cancelled, a file could not be written): nothing is dropped.
                    if (HasUnsavedChanges(scope))
                    {
                        Notify(NoxUI::UINotificationSeverity::Warning, "Not everything was saved", "Nothing was closed: save again or choose Don't Save.");
                        return;
                    }
                    if (proceed)
                        proceed();
                };
                // The scene first: an untitled one asks for its name, and the rest goes on when that dialog answers.
                if (scope & UnsavedScene)
                    SaveDirtyDocuments(finish);
                else
                    finish();
            },
            [this, proceed, scope]()
            {
                if (scope & UnsavedScene)
                    m_SceneDirty = false; // (what follows replaces it; the title must not keep the *)
                // The asset editors' edits are dropped: back to their files (a playing scene runs what is saved again).
                if (scope & UnsavedAssets)
                {
                    m_AssetEditors.RevertAll();
                    MaterialEdits::RevertAll();
                }
                if (proceed)
                    proceed();
            });
    }

    void EditorLayer::Undo()
    {
        if (m_SceneState != SceneState::Edit || !m_History.CanUndo() || m_HLODBuild) // (an HLOD build reads the scene it started from)
            return;
        m_AssetEditors.EndPreviews(); // (a timeline's poses come off first; it poses again from the restored scene)
        const std::string name = m_History.GetUndoName();
        RestoreHistoryState(m_History.StepBack());
        NOX_CORE_INFO("Undo: {}", name);
    }

    void EditorLayer::Redo()
    {
        if (m_SceneState != SceneState::Edit || !m_History.CanRedo() || m_HLODBuild)
            return;
        m_AssetEditors.EndPreviews();
        const std::string name = m_History.GetRedoName();
        RestoreHistoryState(m_History.StepForward());
        NOX_CORE_INFO("Redo: {}", name);
    }

    void EditorLayer::RestoreHistoryState(const std::string& text)
    {
        NOX_PROFILE_SCOPE("Undo Restore");
        Ref<Scene> restored = CreateRef<Scene>();
        SceneSerializer serializer(restored);
        if (!serializer.DeserializeText(text))
        {
            NOX_CORE_ERROR("Undo / redo: the history state could not be read; the scene is left as it is");
            return;
        }

        if (m_ViewportImage)
        {
            const NoxUI::UIRect& bounds = m_ViewportImage->GetBounds();
            const uint32_t w = static_cast<uint32_t>(std::max(0.0f, std::floor(bounds.Width())));
            const uint32_t h = static_cast<uint32_t>(std::max(0.0f, std::floor(bounds.Height())));
            if (w > 0 && h > 0)
                restored->OnViewportResize(w, h);
        }
        m_HoveredEntity = Entity();
        restored->AdoptWorldState(*m_EditorScene);
        m_EditorScene = restored;
        m_ActiveScene = restored;
        SetSceneContext(restored); // (the selection carries over by id)
        m_UnloadUnusedAssetsRequested = true;
        m_History.OnSceneRestored(restored);
    }

    void EditorLayer::UnloadUnusedAssets()
    {
        if (!Project::GetActive() || !Project::GetActive()->GetEditorAssetManager())
            return;
        std::unordered_set<AssetHandle> referencedAssets;
        if (m_EditorScene && m_ActiveScene != m_EditorScene)
        {
            if (!m_EditorSceneReferencesValid)
            {
                m_EditorSceneReferences.clear();
                m_EditorScene->CollectAssetReferences(m_EditorSceneReferences);
                m_EditorSceneReferencesValid = true;
            }
            referencedAssets = m_EditorSceneReferences;
        }
        else if (m_EditorScene)
        {
            m_EditorScene->CollectAssetReferences(referencedAssets);
            m_EditorSceneReferencesValid = false;
        }
        if (m_ActiveScene && m_ActiveScene != m_EditorScene)
            m_ActiveScene->CollectAssetReferences(referencedAssets);
        for (auto& doc : m_Parked)
            doc.World->CollectAssetReferences(referencedAssets);
        AssetPreviewRenderer::Get().CollectAssetReferences(referencedAssets); // what the thumbnails draw right now
        if (m_Renderer)
            m_Renderer->CollectAssetReferences(referencedAssets);             // a voxel world's block textures (also while loading)
        m_ContentBrowserPanel.CollectAssetReferences(referencedAssets);       // textures shown as tile pictures
        if (m_HLODBuild)                                                       // the cell being built waits for its models and prefabs
            m_HLODBuild->CollectAssetReferences(referencedAssets);
        Project::GetActive()->GetEditorAssetManager()->UnloadUnusedAssets(referencedAssets);
    }

    void EditorLayer::OnScenePlay()
    {
        if (m_Renderer)
            m_Renderer->RequestSettingsLog("NoxEditor Play"); // (to compare with NoxRuntime's line)
        if (m_PrefabMode.Active)
        {
            Notify(NoxUI::UINotificationSeverity::Info, "Not in Prefab Mode", "Exit Prefab Mode (toolbar) to play the level.");
            return;
        }
        CancelHLODBuild("Play");
        m_AssetEditors.EndPreviews(); // (Play copies the scene: without the timeline's poses)
        m_EditorSceneReferencesValid = false;
        SetViewMode(EditorViewMode::Perspective);
        if (m_SceneState == SceneState::Simulate)
            OnSceneStop();

        if (m_PlayNet.Mode != PlayNetMode::Standalone)
        {
            if (!m_PlayNet.SaveWithoutAsking)
            {
                m_OpenSaveAndPlay = true;
                return;
            }
            SaveScene();
            BeginMultiplayerPlay();
            RefreshToolBar();
            return;
        }

        m_AssetEditors.SetActiveWorkspaceTab(0);
        m_SceneState = SceneState::Play;
        StartPlayScene(Scene::NetMode::Standalone);
        RefreshToolBar();
    }

    void EditorLayer::StartPlayScene(Scene::NetMode netMode)
    {
        m_HoveredEntity = Entity();
        m_ActiveScene = Scene::Copy(m_EditorScene);
        m_ActiveScene->SetNetMode(netMode);
        if (m_PlaySession && m_PlaySession->GetReplication())
            m_PlaySession->GetReplication()->SetScene(m_ActiveScene.get());
        m_ActiveScene->SetRenderer(m_Renderer);
        m_ActiveScene->SetRenderer2D(m_Renderer2D);
        if (m_ViewportImage)
        {
            const NoxUI::UIRect& bounds = m_ViewportImage->GetBounds();
            const uint32_t w = static_cast<uint32_t>(std::max(0.0f, std::floor(bounds.Width())));
            const uint32_t h = static_cast<uint32_t>(std::max(0.0f, std::floor(bounds.Height())));
            if (w > 0 && h > 0)
                m_ActiveScene->OnViewportResize(w, h);
        }
        m_ActiveScene->OnRuntimeStart();
        SetSceneContext(m_ActiveScene);
    }

    bool EditorLayer::LaunchPlayer(const std::vector<std::string>& arguments, bool console, const char* what)
    {
#ifdef _WIN32
        const std::filesystem::path runtime = std::filesystem::path(Application::GetExecutableRootPath()) / "NoxRuntime.exe";
#else
        const std::filesystem::path runtime = std::filesystem::path(Application::GetExecutableRootPath()) / "NoxRuntime";
#endif
        std::error_code exists;
        if (!std::filesystem::exists(runtime, exists))
        {
            NOX_CORE_ERROR("Multiplayer Play: NoxRuntime is not next to the editor ({}); build the NoxRuntime target", runtime.generic_string());
            return false;
        }
        auto process = std::make_unique<ChildProcess>();
        std::string error;
        if (!process->Launch(runtime, arguments, console, error))
        {
            NOX_CORE_ERROR("Multiplayer Play: could not start {} ({})", what, error);
            return false;
        }
        NOX_CORE_INFO("Multiplayer Play: started {}", what);
        m_PlayProcesses.push_back(std::move(process));
        return true;
    }

    std::filesystem::path EditorLayer::EditorSceneAssetPath() const
    {
        if (m_EditorScenePath.empty() || !Project::GetActive())
            return {};
        if (!m_EditorScenePath.is_absolute())
            return m_EditorScenePath.lexically_normal();
        std::error_code error;
        const std::filesystem::path relative = std::filesystem::relative(m_EditorScenePath, Project::GetActiveAssetDirectory(), error);
        if (error || relative.empty() || *relative.begin() == "..")
            return {};
        return relative.lexically_normal();
    }

    AssetHandle EditorLayer::EditorSceneHandle() const
    {
        const std::filesystem::path relative = EditorSceneAssetPath();
        if (relative.empty())
            return 0;
        return Project::GetActive()->GetEditorAssetManager()->ResolvePath(relative, AssetType::Scene);
    }

    void EditorLayer::BeginMultiplayerPlay()
    {
        if (m_EditorScenePath.empty() || !Project::GetActive())
        {
            NOX_CORE_WARN("Multiplayer Play: save the scene first (the other players load it from disk)");
            return;
        }
        std::filesystem::path projectFile;
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(Project::GetProjectDirectory(), error))
        {
            if (entry.is_regular_file(error) && entry.path().extension() == ".nproj")
            {
                projectFile = entry.path();
                break;
            }
        }
        const std::string scene = EditorSceneAssetPath().generic_string();
        const AssetHandle sceneHandle = EditorSceneHandle();
        if (projectFile.empty())
        {
            NOX_CORE_ERROR("Multiplayer Play: no .nproj file in {}", Project::GetProjectDirectory().generic_string());
            return;
        }
        if (scene.empty() || sceneHandle == 0)
        {
            NOX_CORE_ERROR("Multiplayer Play: the scene '{}' is not an asset of the project (save it under {})",
                           m_EditorScenePath.generic_string(), Project::GetActiveAssetDirectory().generic_string());
            return;
        }

        static const char* emulationNames[] = { "off", "average", "bad" };
        const std::string emulation = emulationNames[std::clamp(m_PlayNet.Emulation, 0, 2)];
        Net::NetEmulation emulationValues;
        Net::NetEmulation::FromPreset(emulation, emulationValues);
        const uint16_t port = static_cast<uint16_t>(std::clamp(m_PlayNet.Port, 1, 65535));

        SDL_Rect usable{ 0, 0, 1920, 1080 };
        SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable);
        const int windowWidth = std::min(usable.w / 2, 1280);
        const int windowHeight = std::min(usable.h / 2, 720);
        auto playerArguments = [&](int player)
        {
            const int slot = (player - 2) % 4;
            return std::vector<std::string>{
                projectFile.string(),
                "--connect=127.0.0.1:" + std::to_string(port),
                "--connect-retry=30",
                "--windowed",
                "--nosplash", // (no splash window in front of the editor for every player)
                "--name=Player" + std::to_string(player),
                "--scene=" + scene,
                "--net-emulation=" + emulation,
                std::format("--window-size={},{}", windowWidth, windowHeight),
                std::format("--window-pos={},{}", usable.x + (slot % 2) * windowWidth, usable.y + (slot / 2) * windowHeight)
            };
        };
        auto withDebug = [this](std::vector<std::string> arguments)
        {
            if (m_PlayNet.DebugTrace)
                arguments.push_back("--net-debug");
            return arguments;
        };

        Net::NetSessionConfig config;
        config.Port = port;
        config.Emulation = emulationValues;
        config.PlayerName = "Player1";
        config.DebugTrace = m_PlayNet.DebugTrace;
        m_PlaySessionEnded = false;

        if (m_PlayNet.Mode == PlayNetMode::ListenServer)
        {
            config.Role = Net::SessionRole::ListenServer;
            m_PlaySession = std::make_unique<Net::NetSession>(config);
            m_PlaySession->FillWelcome = [this, sceneHandle](Net::NetWelcome& welcome)
            {
                welcome.ServerTick = m_ActiveScene ? m_ActiveScene->GetTick() : 0;
                welcome.TickRate = static_cast<uint16_t>(Scene::TickRate);
                welcome.SceneHandle = static_cast<uint64_t>(sceneHandle);
            };
            if (!m_PlaySession->Start())
            {
                NOX_CORE_ERROR("Multiplayer Play: port {} cannot be opened (another server running? change it in the Play settings)", port);
                m_PlaySession.reset();
                return;
            }
            m_SceneState = SceneState::Play;
            StartPlayScene(Scene::NetMode::Server);
        }
        else
        {
            if (!LaunchPlayer(withDebug({ projectFile.string(), "--server", "--port=" + std::to_string(port),
                                          "--scene=" + scene, "--net-emulation=" + emulation }),
                              true, "the dedicated server"))
                return;
            config.Role = Net::SessionRole::Client;
            config.Address = "127.0.0.1:" + std::to_string(port);
            config.ConnectRetrySeconds = 30.0;
            m_PlaySession = std::make_unique<Net::NetSession>(config);
            m_PlaySession->OnJoined = [this, sceneHandle](AssetHandle serverScene)
            {
                if (serverScene != sceneHandle)
                    return false;
                m_PlayWaitingForServer = false;
                StartPlayScene(Scene::NetMode::Client);
                return true;
            };
            m_PlaySession->OnLeft = [this](Net::DisconnectReason reason, const std::string& text, bool)
            {
                NOX_CORE_WARN("Multiplayer Play: the session ended -- {} ({})", Net::ToString(reason), text);
                m_PlaySessionEnded = true;
            };
            m_SceneState = SceneState::Play;
            m_PlayWaitingForServer = true;
            if (!m_PlaySession->Start())
                m_PlaySessionEnded = true;
        }

        for (int player = 2; player <= std::clamp(m_PlayNet.Players, 1, 8); ++player)
            LaunchPlayer(withDebug(playerArguments(player)), false, std::format("player {}", player).c_str());
    }

    void EditorLayer::EndMultiplayerPlay()
    {
        // The session first (the players hear "server shut down" and log it), then the players' processes are closed.
        m_PlaySession.reset();
        m_PlayProcesses.clear();
        m_PlaySessionEnded = false;
    }

    void EditorLayer::ShowPlaySettingsOverlay(NoxUI::UIElement* anchor)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer || !anchor)
            return;

        NoxUI::UIContext& ctx = uiLayer->GetContext();
        auto backdrop = NoxUI::MakeUI<NoxUI::UIAnchorBox>();
        backdrop->WidthMode = NoxUI::UISizeMode::Fill;
        backdrop->HeightMode = NoxUI::UISizeMode::Fill;
        backdrop->HitTestMode = NoxUI::UIHitTestMode::Self;

        auto card = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 8.0f);
        card->StyleClass = "Surface";
        card->DrawBackground = true;
        card->HitTestMode = NoxUI::UIHitTestMode::Self;
        card->Padding = NoxUI::UIThickness::All(12.0f);
        card->WidthMode = NoxUI::UISizeMode::Fixed;
        card->HeightMode = NoxUI::UISizeMode::Auto;
        card->FixedSize = { 310.0f, 0.0f };

        const NoxUI::UIRect anchorBounds = anchor->GetBounds();
        float leftX = anchorBounds.Min.x;
        float topY = anchorBounds.Max.y + 4.0f;
        if (const auto& root = ctx.GetRoot())
        {
            const NoxUI::UIRect& rootBounds = root->GetBounds();
            if (rootBounds.Width() > 330.0f)
                leftX = std::clamp(leftX, 8.0f, rootBounds.Max.x - 320.0f);
            if (rootBounds.Height() > 360.0f)
                topY = std::clamp(topY, 8.0f, rootBounds.Max.y - 340.0f);
        }
        card->AnchorMin = { 0.0f, 0.0f };
        card->AnchorMax = { 0.0f, 0.0f };
        card->AnchorOffsets = { leftX, topY, 0.0f, 0.0f };

        auto title = NoxUI::Label("Multiplayer Play Settings").Get();
        card->AddChild(title);
        card->AddChild(NoxUI::Separator().Get());

        auto modeLabel = NoxUI::Label("Net Mode").Get();
        card->AddChild(modeLabel);
        std::array<Ref<NoxUI::UIButton>, 3> modeBtns;
        std::array<Ref<NoxUI::UIButton>, 3> emuBtns;
        Ref<NoxUI::UISlider> playersSlider;
        Ref<NoxUI::UILabel> playersLabel;
        Ref<NoxUI::UITextInput> portInput;
        Ref<NoxUI::UICheckBox> saveCheck;
        Ref<NoxUI::UICheckBox> debugCheck;

        auto syncControls = [this, &modeBtns, &emuBtns, &playersSlider, &playersLabel, &portInput, &saveCheck, &debugCheck]() mutable
        {
            const bool netEnabled = m_PlayNet.Mode != PlayNetMode::Standalone;
            for (int i = 0; i < 3; ++i)
            {
                if (modeBtns[i])
                    modeBtns[i]->StyleVariant = (static_cast<int>(m_PlayNet.Mode) == i) ? "on" : "";
                if (emuBtns[i])
                {
                    emuBtns[i]->StyleVariant = (m_PlayNet.Emulation == i) ? "on" : "";
                    emuBtns[i]->SetEnabled(netEnabled);
                }
            }
            if (playersLabel)
                playersLabel->Text = std::format("Number of Players: {}", m_PlayNet.Players);
            if (playersSlider)
                playersSlider->SetEnabled(netEnabled);
            if (portInput)
                portInput->SetEnabled(netEnabled);
            if (saveCheck)
                saveCheck->SetEnabled(netEnabled);
            if (debugCheck)
                debugCheck->SetEnabled(netEnabled);
        };

        const char* modeLabels[3] = { "Standalone", "Listen Server", "Client" };
        auto modeRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 4.0f);
        modeRow->WidthMode = NoxUI::UISizeMode::Fill;
        modeRow->HeightMode = NoxUI::UISizeMode::Auto;
        for (int i = 0; i < 3; ++i)
        {
            modeBtns[i] = NoxUI::MakeUI<NoxUI::UIButton>(modeLabels[i]);
            modeBtns[i]->WidthMode = NoxUI::UISizeMode::Fill;
            modeBtns[i]->Padding = NoxUI::UIThickness::Symmetric(6.0f, 4.0f);
            modeRow->AddChild(modeBtns[i]);
        }
        card->AddChild(modeRow);

        playersLabel = NoxUI::Label(std::format("Number of Players: {}", m_PlayNet.Players)).Get();
        card->AddChild(playersLabel);
        playersSlider = NoxUI::MakeUI<NoxUI::UISlider>(static_cast<float>(m_PlayNet.Players), 1.0f, 8.0f);
        playersSlider->Step = 1.0f;
        playersSlider->Format = "{:.0f}";
        playersSlider->WidthMode = NoxUI::UISizeMode::Fill;
        playersSlider->OnChanged = [this, playersLabel](float value)
        {
            m_PlayNet.Players = std::clamp(static_cast<int>(std::round(value)), 1, 8);
            if (playersLabel)
                playersLabel->Text = std::format("Number of Players: {}", m_PlayNet.Players);
        };
        card->AddChild(playersSlider);

        card->AddChild(NoxUI::Label("Network Emulation").Get());
        const char* emuLabels[3] = { "Off", "Average", "Bad" };
        auto emuRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 4.0f);
        emuRow->WidthMode = NoxUI::UISizeMode::Fill;
        emuRow->HeightMode = NoxUI::UISizeMode::Auto;
        for (int i = 0; i < 3; ++i)
        {
            emuBtns[i] = NoxUI::MakeUI<NoxUI::UIButton>(emuLabels[i]);
            emuBtns[i]->WidthMode = NoxUI::UISizeMode::Fill;
            emuBtns[i]->Padding = NoxUI::UIThickness::Symmetric(6.0f, 4.0f);
            emuRow->AddChild(emuBtns[i]);
        }
        card->AddChild(emuRow);

        auto portRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 8.0f);
        portRow->WidthMode = NoxUI::UISizeMode::Fill;
        portRow->HeightMode = NoxUI::UISizeMode::Auto;
        portRow->AddChild(NoxUI::Label("Port").VAlign(NoxUI::UIAlignment::Center).Get());
        portInput = NoxUI::MakeUI<NoxUI::UITextInput>(std::to_string(m_PlayNet.Port), "7777");
        portInput->WidthMode = NoxUI::UISizeMode::Fill;
        portInput->OnChanged = [this](const std::string& txt)
        {
            const int parsed = std::atoi(txt.c_str());
            if (parsed > 0)
                m_PlayNet.Port = std::clamp(parsed, 1, 65535);
        };
        portRow->AddChild(portInput);
        card->AddChild(portRow);

        saveCheck = NoxUI::MakeUI<NoxUI::UICheckBox>("Save the scene without asking", m_PlayNet.SaveWithoutAsking);
        saveCheck->OnChanged = [this](bool v) { m_PlayNet.SaveWithoutAsking = v; };
        card->AddChild(saveCheck);

        debugCheck = NoxUI::MakeUI<NoxUI::UICheckBox>("Network debug log (--net-debug)", m_PlayNet.DebugTrace);
        debugCheck->OnChanged = [this](bool v) { m_PlayNet.DebugTrace = v; };
        card->AddChild(debugCheck);

        auto closeRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
        closeRow->WidthMode = NoxUI::UISizeMode::Fill;
        closeRow->HeightMode = NoxUI::UISizeMode::Auto;
        auto closeSpacer = NoxUI::MakeUI<NoxUI::UIElement>();
        closeSpacer->WidthMode = NoxUI::UISizeMode::Fill;
        auto closeBtn = NoxUI::MakeUI<NoxUI::UIButton>("Done", [&ctx]() { ctx.ClearOverlay(); });
        closeBtn->Padding = NoxUI::UIThickness::Symmetric(12.0f, 4.0f);
        closeRow->AddChild(closeSpacer);
        closeRow->AddChild(closeBtn);
        card->AddChild(closeRow);

        for (int i = 0; i < 3; ++i)
        {
            modeBtns[i]->OnClick = [this, i, modeBtns, emuBtns, playersSlider, playersLabel, portInput, saveCheck, debugCheck]()
            {
                m_PlayNet.Mode = static_cast<PlayNetMode>(i);
                const bool netEnabled = m_PlayNet.Mode != PlayNetMode::Standalone;
                for (int j = 0; j < 3; ++j)
                {
                    modeBtns[j]->StyleVariant = (i == j) ? "on" : "";
                    emuBtns[j]->StyleVariant = (m_PlayNet.Emulation == j) ? "on" : "";
                    emuBtns[j]->SetEnabled(netEnabled);
                }
                playersLabel->Text = std::format("Number of Players: {}", m_PlayNet.Players);
                playersSlider->SetEnabled(netEnabled);
                portInput->SetEnabled(netEnabled);
                saveCheck->SetEnabled(netEnabled);
                debugCheck->SetEnabled(netEnabled);
            };
            emuBtns[i]->OnClick = [this, i, emuBtns]()
            {
                m_PlayNet.Emulation = i;
                for (int j = 0; j < 3; ++j)
                    emuBtns[j]->StyleVariant = (i == j) ? "on" : "";
            };
        }

        syncControls();

        NoxUI::UIElement* cardPtr = card.get();
        backdrop->OnMouseDown = [cardPtr, &ctx](const NoxUI::UIPointerEvent& e)
        {
            if (!cardPtr->GetBounds().Contains(e.Position))
            {
                ctx.ClearOverlay();
                return true;
            }
            return false;
        };
        backdrop->AddChild(card);
        ctx.SetOverlay(backdrop);
    }

    void EditorLayer::ShowSaveAndPlayOverlay()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;

        NoxUI::UIContext& ctx = uiLayer->GetContext();
        auto backdrop = NoxUI::MakeUI<NoxUI::UIAnchorBox>();
        backdrop->WidthMode = NoxUI::UISizeMode::Fill;
        backdrop->HeightMode = NoxUI::UISizeMode::Fill;
        backdrop->HitTestMode = NoxUI::UIHitTestMode::Self;
        backdrop->DrawBackground = true;
        backdrop->StyleClass = "Backdrop";

        auto card = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 10.0f);
        card->StyleClass = "Surface";
        card->DrawBackground = true;
        card->HitTestMode = NoxUI::UIHitTestMode::Self;
        card->Padding = NoxUI::UIThickness::All(16.0f);
        card->WidthMode = NoxUI::UISizeMode::Fixed;
        card->HeightMode = NoxUI::UISizeMode::Auto;
        card->FixedSize = { 390.0f, 0.0f };
        card->AnchorMin = { 0.5f, 0.5f };
        card->AnchorMax = { 0.5f, 0.5f };
        card->AnchorOffsets = { -195.0f, -95.0f, 195.0f, 95.0f };

        card->AddChild(NoxUI::Label("Save and Play").Get());
        auto desc = NoxUI::Label("Multiplayer Play starts the other players (NoxRuntime) on the saved scene: the scene is saved first.").Get();
        desc->WordWrap = true;
        card->AddChild(desc);

        auto dontAsk = NoxUI::CheckBox("Don't ask again (this session)", m_PlayNet.SaveWithoutAsking,
                                    [this](bool checked) { m_PlayNet.SaveWithoutAsking = checked; }).Get();
        card->AddChild(dontAsk);

        auto btnRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 8.0f);
        btnRow->WidthMode = NoxUI::UISizeMode::Fill;
        btnRow->HeightMode = NoxUI::UISizeMode::Auto;
        auto spacer = NoxUI::MakeUI<NoxUI::UIElement>();
        spacer->WidthMode = NoxUI::UISizeMode::Fill;
        auto saveBtn = NoxUI::MakeUI<NoxUI::UIButton>("Save and Play", [this, &ctx]()
        {
            ctx.ClearOverlay();
            SaveScene();
            BeginMultiplayerPlay();
            RefreshToolBar();
        });
        saveBtn->StyleVariant = "primary";
        saveBtn->Padding = NoxUI::UIThickness::Symmetric(12.0f, 5.0f);

        auto cancelBtn = NoxUI::MakeUI<NoxUI::UIButton>("Cancel", [this, &ctx]()
        {
            m_PlayNet.SaveWithoutAsking = false;
            ctx.ClearOverlay();
        });
        cancelBtn->Padding = NoxUI::UIThickness::Symmetric(12.0f, 5.0f);

        btnRow->AddChild(spacer);
        btnRow->AddChild(saveBtn);
        btnRow->AddChild(cancelBtn);
        card->AddChild(btnRow);

        backdrop->AddChild(card);
        ctx.SetOverlay(backdrop);
    }

    void EditorLayer::OnSceneSimulate()
    {
        if (m_PrefabMode.Active)
        {
            Notify(NoxUI::UINotificationSeverity::Info, "Not in Prefab Mode", "Exit Prefab Mode (toolbar) to simulate the level.");
            return;
        }
        CancelHLODBuild("Simulate");
        m_AssetEditors.EndPreviews();
        m_EditorSceneReferencesValid = false;
        if (m_SceneState == SceneState::Play)
            OnSceneStop();
        m_SceneState = SceneState::Simulate;
        m_HoveredEntity = Entity();
        m_ActiveScene = Scene::Copy(m_EditorScene);
        SetSceneContext(m_ActiveScene);
        m_ActiveScene->SetRenderer(m_Renderer);
        m_ActiveScene->SetRenderer2D(m_Renderer2D);
        const glm::dvec3 streamingSource = m_EditorCamera.GetPosition();
        m_ActiveScene->OnSimulationStart(&streamingSource);
        RefreshToolBar();
    }

    void EditorLayer::OnSceneStop()
    {
        const bool started = !(m_SceneState == SceneState::Play && m_PlayWaitingForServer);
        // (Each part timed: a slow Stop says in the Output Log where its time went.)
        using StopClock = std::chrono::steady_clock;
        const StopClock::time_point stopStart = StopClock::now();
        auto since = [](StopClock::time_point from) { return std::chrono::duration<double, std::milli>(StopClock::now() - from).count(); };
        EndMultiplayerPlay();
        const double multiplayerMs = since(stopStart);
        m_PlayWaitingForServer = false;
        const StopClock::time_point runtimeStart = StopClock::now();
        if (m_SceneState == SceneState::Play && started)
            m_ActiveScene->OnRuntimeStop();
        else if (m_SceneState == SceneState::Simulate)
            m_ActiveScene->OnSimulationStop();
        const double runtimeMs = since(runtimeStart);

        m_SceneState = SceneState::Edit;
        InputSystem::EndPlay();
        GameMusic::EndPlay();
        PlayerSettings::EndPlay(); // (the next Play reads Settings.yaml again)
        if (Input::IsRelativeMouseMode())
            Input::SetRelativeMouseMode(false);
        Input::ClearInjected();
        m_HoveredEntity = Entity();
        const StopClock::time_point releaseStart = StopClock::now();
        m_ActiveScene = m_EditorScene; // (the Play scene is destroyed here unless something still holds it)
        const double releaseMs = since(releaseStart);
        SetSceneContext(m_ActiveScene);
        m_UnloadUnusedAssetsRequested = true;
        RefreshToolBar();
        if (since(stopStart) > 100.0)
            NOX_CORE_INFO("Stop took {:.0f} ms: multiplayer {:.0f} ms, the scripts' and physics' stop {:.0f} ms, the Play scene released {:.0f} ms, the editor's "
                          "scene set up {:.0f} ms", since(stopStart), multiplayerMs, runtimeMs, releaseMs, since(releaseStart) - releaseMs);
    }

    void EditorLayer::OnScenePause()
    {
        if (m_SceneState != SceneState::Edit && m_ActiveScene)
            m_ActiveScene->SetPaused(true);
    }

    void EditorLayer::LoadViewportPrefs()
    {
        if (LayoutDirectory().empty())
            return;
        std::ifstream in(LayoutDirectory() / kViewportPrefsFile);
        if (!in.is_open())
            return;
        for (std::string line; std::getline(in, line);)
        {
            // Renderer Settings > Voxel World (saved with the viewports since 2026-12-05: the user's LOD distances were lost at every start).
            if (m_Renderer && line.rfind("Voxel", 0) == 0)
            {
                int mode = 0, traced = 1;
                float value = 0.0f;
                if (sscanf(line.c_str(), "VoxelVisibility=%d", &mode) == 1 && mode >= 0 && mode <= 2)
                    m_Renderer->SetVoxelVisibility(static_cast<Renderer::VoxelVisibility>(mode));
                else if (sscanf(line.c_str(), "VoxelLodDistance=%f", &value) == 1)
                    m_Renderer->SetVoxelLodDistance(value);
                else if (sscanf(line.c_str(), "VoxelMeshLodDistance=%f", &value) == 1)
                    m_Renderer->SetVoxelMeshLodDistance(value);
                else if (sscanf(line.c_str(), "VoxelRayTracing=%d", &traced) == 1)
                    m_Renderer->SetVoxelRayTracing(traced != 0);
                else if (sscanf(line.c_str(), "VoxelUploadBudget=%f", &value) == 1)
                    m_Renderer->SetVoxelUploadBudget(value);
                continue;
            }
            // Content Browser > Import's file dialog: the folder it opens in.
            if (line.rfind("LastImportFolder=", 0) == 0)
            {
                m_ContentBrowserPanel.SetLastImportFolder(line.substr(std::strlen("LastImportFolder=")));
                continue;
            }
            int index = 0, open = 0, view = 0, grid = 1, resolution = 0, realtime = 1, cameraPos = 0;
            unsigned flags = Renderer::ExtraViewOutline;
            const int read = sscanf(line.c_str(), "Viewport%d=%d,%d,%u,%d,%d,%d,%d",
                                    &index, &open, &view, &flags, &grid, &resolution, &realtime, &cameraPos);
            if (read >= 3 && index >= 0 && index < kMaxViewports && view >= 0 && view <= static_cast<int>(EditorViewMode::Right))
            {
                ViewportSlot& slot = m_Viewports[index];
                slot.Open = (index == 0) || (open != 0);
                slot.Camera.SetViewMode(static_cast<EditorViewMode>(view));
                if (read >= 7)
                {
                    slot.ShowFlags = flags;
                    slot.ShowGrid = (grid != 0);
                    slot.ResolutionIndex = std::clamp(resolution, 0, 2);
                    slot.Realtime = (realtime != 0);
                    slot.ShowCameraPosition = (read == 8 && cameraPos != 0);
                }
                if (index == 0)
                    m_EditorCamera.SetViewMode(static_cast<EditorViewMode>(view));
            }
        }
    }

    void EditorLayer::SaveViewportPrefs() const
    {
        if (LayoutDirectory().empty())
            return;
        std::error_code error;
        std::filesystem::create_directories(LayoutDirectory(), error);
        std::ofstream out(LayoutDirectory() / kViewportPrefsFile, std::ios::trunc);
        if (!out.is_open())
            return;
        for (int index = 0; index < kMaxViewports; ++index)
        {
            const ViewportSlot& slot = m_Viewports[index];
            const int view = static_cast<int>(index == m_ActiveViewport ? m_EditorCamera.GetViewMode() : slot.Camera.GetViewMode());
            out << "Viewport" << index << "="
                << (slot.Open ? 1 : 0) << ","
                << view << ","
                << slot.ShowFlags << ","
                << (slot.ShowGrid ? 1 : 0) << ","
                << slot.ResolutionIndex << ","
                << (slot.Realtime ? 1 : 0) << ","
                << (slot.ShowCameraPosition ? 1 : 0) << "\n";
        }
        if (m_Renderer)
            out << "VoxelVisibility=" << static_cast<int>(m_Renderer->GetVoxelVisibility()) << "\n"
                << "VoxelLodDistance=" << m_Renderer->GetVoxelLodDistance() << "\n"
                << "VoxelMeshLodDistance=" << m_Renderer->GetVoxelMeshLodDistance() << "\n"
                << "VoxelRayTracing=" << (m_Renderer->GetVoxelRayTracing() ? 1 : 0) << "\n"
                << "VoxelUploadBudget=" << m_Renderer->GetVoxelUploadBudget() << "\n";
        if (!m_ContentBrowserPanel.GetLastImportFolder().empty())
            out << "LastImportFolder=" << m_ContentBrowserPanel.GetLastImportFolder() << "\n";
    }

    void EditorLayer::OpenViewport(int index)
    {
        if (index < 0 || index >= kMaxViewports)
            return;
        ViewportSlot& slot = m_Viewports[index];
        if (!slot.CameraSet)
        {
            const EditorViewMode keepMode = slot.Camera.GetViewMode();
            slot.Camera = m_EditorCamera;
            slot.Camera.SetViewMode(keepMode);
            slot.CameraSet = true;
        }
        slot.Open = true;

        if (index > 0)
        {
            if (m_ViewportSlotRoots[index] && m_ExtraViewportHosts[index] && index != m_ActiveViewport)
            {
                SetViewportSlotContent(index, m_ExtraViewportHosts[index]);
            }
            if (m_ViewportDockSpace && !m_ViewportDockSpace->FindNodeByPanelTitle(slot.Title))
            {
                const NoxUI::UIDockDropZone zone = (index == 2) ? NoxUI::UIDockDropZone::Bottom : NoxUI::UIDockDropZone::Right;
                const std::string target = (index == 3 && m_Viewports[1].Open) ? std::string(m_Viewports[1].Title) : std::string("Viewport");
                const NoxUI::UIDockDropZone useZone = (index == 3 && m_Viewports[1].Open) ? NoxUI::UIDockDropZone::Bottom : zone;
                m_ViewportDockSpace->AddPanel(slot.Title, m_ViewportSlotRoots[index], useZone, target, 0.5f);
            }
        }
        SyncViewportTabBars();
    }

    void EditorLayer::CloseViewport(int index)
    {
        if (index <= 0 || index >= kMaxViewports)
            return;
        if (m_ActiveViewport == index)
            ActivateViewport(0);

        ViewportSlot& slot = m_Viewports[index];
        slot.Open = false;
        slot.Hovered = false;
        slot.Size = { 0, 0 };
        slot.DrawnSize = { 0, 0 };
        if (m_Renderer && m_Renderer->GetExtraViewTexture(static_cast<uint32_t>(index)))
            m_Renderer->ReleaseExtraView(static_cast<uint32_t>(index));
        if (m_ExtraViewportImages[index])
            m_ExtraViewportImages[index]->TextureId = ~0u;

        if (m_ViewportDockSpace)
            m_ViewportDockSpace->RemovePanel(slot.Title);
        SyncViewportTabBars();
    }

    void EditorLayer::ActivateViewport(int index)
    {
        if (index < 0 || index >= kMaxViewports || index == m_ActiveViewport)
            return;

        ViewportSlot& previous = m_Viewports[m_ActiveViewport];
        ViewportSlot& next = m_Viewports[index];
        if (!next.Open)
            OpenViewport(index);
        if (!next.CameraSet)
        {
            const EditorViewMode keepMode = next.Camera.GetViewMode();
            next.Camera = m_EditorCamera;
            next.Camera.SetViewMode(keepMode);
            next.CameraSet = true;
        }

        const bool wasOrthographic = m_EditorCamera.IsOrthographic();
        const int prevIdx = m_ActiveViewport;
        previous.Camera = m_EditorCamera;
        previous.CameraSet = true;
        previous.DrawnSize = { 0, 0 };
        m_EditorCamera = next.Camera;
        m_ActiveViewport = index;
        // The renderer's view mode becomes this viewport's (a debug view other than Base Color stays with the viewport it was used in).
        if (m_Renderer)
            m_Renderer->setDebugMode((next.ShowFlags & Renderer::ExtraViewUnlit) ? 1u : 0u);

        if (m_ViewportSlotRoots[prevIdx] && m_ExtraViewportHosts[prevIdx])
        {
            SetViewportSlotContent(prevIdx, m_ExtraViewportHosts[prevIdx]);
        }
        if (m_ViewportSlotRoots[index] && m_ActiveViewportHost)
        {
            SetViewportSlotContent(index, m_ActiveViewportHost);
            const NoxUI::UIRect& b = m_ViewportSlotRoots[index]->GetBounds();
            const float pixelScale = m_ViewportCanvas ? m_ViewportCanvas->PixelScale() : 1.0f; // (the camera works in render pixels)
            if (b.Width() > 1.0f && b.Height() > 1.0f)
                m_EditorCamera.SetViewportSize(std::floor(b.Width() * pixelScale), std::floor(b.Height() * pixelScale));
        }

        m_HoveredEntity = Entity();
        m_ViewportTools.IsBoxSelecting = false;
        SyncOrthoRenderSettings(wasOrthographic);
        if (m_Renderer)
            m_Renderer->ResetCameraHistory();
        SyncViewportBars();
    }

    void EditorLayer::ApplyViewportLayout(ViewportLayout layout)
    {
        if (!m_ViewportDockSpace)
            return;
        m_LastViewportLayout = static_cast<int>(layout);

        const auto& dock = m_ViewportDockSpace;
        int count = 1;
        switch (layout)
        {
        case ViewportLayout::One: count = 1; break;
        case ViewportLayout::TwoSideBySide:
        case ViewportLayout::TwoStacked: count = 2; break;
        case ViewportLayout::Three: count = 3; break;
        case ViewportLayout::Four: count = 4; break;
        }

        if (m_ActiveViewport >= count)
            ActivateViewport(0);

        for (int index = 1; index < kMaxViewports; ++index)
        {
            dock->RemovePanel(m_Viewports[index].Title);
            m_Viewports[index].Open = false;
            m_Viewports[index].Hovered = false;
            m_Viewports[index].Size = { 0, 0 };
            m_Viewports[index].DrawnSize = { 0, 0 };
            if (m_Renderer && m_Renderer->GetExtraViewTexture(static_cast<uint32_t>(index)))
                m_Renderer->ReleaseExtraView(static_cast<uint32_t>(index));
            if (m_ExtraViewportImages[index])
                m_ExtraViewportImages[index]->TextureId = ~0u;
        }

        if (!dock->FindNodeByPanelTitle("Viewport") && m_ViewportSlotRoots[0])
        {
            const NoxUI::UIDockNodeFlags vpFlags = (count > 1)
                ? NoxUI::UIDockNodeFlags::NoUndocking
                : (NoxUI::UIDockNodeFlags::NoUndocking | NoxUI::UIDockNodeFlags::NoTabBar);
            dock->AddPanel("Viewport", m_ViewportSlotRoots[0], NoxUI::UIDockDropZone::Center, {}, 0.5f, vpFlags);
        }

        auto prepareSlot = [this](int index)
        {
            ViewportSlot& slot = m_Viewports[index];
            if (!slot.CameraSet)
            {
                const EditorViewMode keepMode = slot.Camera.GetViewMode();
                slot.Camera = m_EditorCamera;
                slot.Camera.SetViewMode(keepMode);
                slot.CameraSet = true;
            }
            slot.Open = true;
            if (index != m_ActiveViewport && m_ViewportSlotRoots[index] && m_ExtraViewportHosts[index])
            {
                SetViewportSlotContent(index, m_ExtraViewportHosts[index]);
            }
        };

        for (int i = 1; i < count; ++i)
            prepareSlot(i);

        switch (layout)
        {
        case ViewportLayout::One:
            break;
        case ViewportLayout::TwoSideBySide:
            dock->AddPanel(m_Viewports[1].Title, m_ViewportSlotRoots[1], NoxUI::UIDockDropZone::Right, "Viewport", 0.5f);
            break;
        case ViewportLayout::TwoStacked:
            dock->AddPanel(m_Viewports[1].Title, m_ViewportSlotRoots[1], NoxUI::UIDockDropZone::Bottom, "Viewport", 0.5f);
            break;
        case ViewportLayout::Three:
            dock->AddPanel(m_Viewports[1].Title, m_ViewportSlotRoots[1], NoxUI::UIDockDropZone::Right, "Viewport", 0.4f);
            dock->AddPanel(m_Viewports[2].Title, m_ViewportSlotRoots[2], NoxUI::UIDockDropZone::Bottom, m_Viewports[1].Title, 0.5f);
            break;
        case ViewportLayout::Four:
            dock->AddPanel(m_Viewports[1].Title, m_ViewportSlotRoots[1], NoxUI::UIDockDropZone::Right, "Viewport", 0.5f);
            dock->AddPanel(m_Viewports[2].Title, m_ViewportSlotRoots[2], NoxUI::UIDockDropZone::Bottom, "Viewport", 0.5f);
            dock->AddPanel(m_Viewports[3].Title, m_ViewportSlotRoots[3], NoxUI::UIDockDropZone::Bottom, m_Viewports[1].Title, 0.5f);
            break;
        }
        SyncViewportTabBars();
    }

    void EditorLayer::SyncViewportTabBars()
    {
        if (!m_ViewportDockSpace)
            return;
        const bool multi = (OpenViewportCount() > 1);
        const NoxUI::UIDockNodeFlags vpFlags = multi
            ? NoxUI::UIDockNodeFlags::NoUndocking
            : (NoxUI::UIDockNodeFlags::NoUndocking | NoxUI::UIDockNodeFlags::NoTabBar);
        m_ViewportDockSpace->SetPanelFlags("Viewport", vpFlags);
    }

    int EditorLayer::HoveredViewport() const
    {
        for (int index = 0; index < kMaxViewports; ++index)
        {
            if (m_Viewports[index].Open && m_Viewports[index].Hovered)
                return index;
        }
        return -1;
    }

    int EditorLayer::OpenViewportCount() const
    {
        int count = 0;
        for (const ViewportSlot& slot : m_Viewports)
            count += slot.Open ? 1 : 0;
        return count;
    }

    void EditorLayer::SubmitExtraViewports(Timestep ts)
    {
        if (!m_Renderer)
            return;
        const float cell = std::max(m_ViewportTools.LocationSnapWorldUnits(), WorldUnits::FromMeters(1.0f));
        for (int index = 0; index < kMaxViewports; ++index)
        {
            ViewportSlot& slot = m_Viewports[index];
            slot.Submitted = false;
            if (index == m_ActiveViewport || !slot.Open || slot.Size.x == 0 || slot.Size.y == 0)
            {
                slot.DrawnSize = { 0, 0 };
                continue;
            }

            const float width = static_cast<float>(slot.Size.x);
            const float height = static_cast<float>(slot.Size.y);
            if (slot.Camera.GetAspectRatio() != width / height)
                slot.Camera.SetViewportSize(width, height);
            slot.Camera.OnUpdate(ts, false);

            const uint32_t divisor = 1u << std::clamp(slot.ResolutionIndex, 0, 2);
            const glm::uvec2 drawSize = glm::max(slot.Size / divisor, glm::uvec2(1));
            uint32_t flags = slot.ShowFlags;

            const glm::mat4 viewProjection = slot.Camera.GetProjection() * slot.Camera.GetViewMatrix(m_Renderer->GetRenderOrigin());
            size_t selection = m_Selection.GetEntities().size();
            for (const Entity& selected : m_Selection.GetEntities())
                selection = selection * 31 + static_cast<uint32_t>(selected);
            slot.SinceDrawn += ts.GetSeconds();
            if (!slot.Realtime && m_SceneState == SceneState::Edit && slot.DrawnSize == drawSize && slot.DrawnFlags == flags &&
                slot.DrawnViewProjection == viewProjection && slot.DrawnHistory == m_History.GetPosition() && slot.DrawnSelection == selection &&
                !m_ViewportTools.GizmoUsing && slot.SinceDrawn < 2.0f && m_Renderer->GetExtraViewTexture(static_cast<uint32_t>(index)))
            {
                slot.Submitted = true;
                continue;
            }

            slot.DrawnSize = drawSize;
            slot.DrawnFlags = flags;
            slot.DrawnViewProjection = viewProjection;
            slot.DrawnHistory = m_History.GetPosition();
            slot.DrawnSelection = selection;
            slot.SinceDrawn = 0.0f;

            shaderio::PushConstantGrid grid{};
            const bool showGrid = (m_SceneState != SceneState::Play && slot.ShowGrid);
            if (showGrid)
            {
                const EditorViewMode mode = slot.Camera.GetViewMode();
                const int axis = (mode == EditorViewMode::Front || mode == EditorViewMode::Back) ? 2 :
                                 (mode == EditorViewMode::Left || mode == EditorViewMode::Right) ? 0 : 1;
                grid = slot.Camera.IsOrthographic()
                    ? Renderer2D::MakeGrid(slot.Camera.GetFocalPoint(), m_Renderer->GetRenderOrigin(), cell, axis, slot.Camera.GetOrthoHalfHeight())
                    : Renderer2D::MakeGrid(slot.Camera.GetPosition(), m_Renderer->GetRenderOrigin(), cell, 1, slot.Camera.GetDistance());
            }
            if (m_SceneState == SceneState::Play)
                flags &= ~Renderer::ExtraViewOutline;

            m_Renderer->SubmitExtraView(static_cast<uint32_t>(index), slot.Camera, nri::Extent2D{ drawSize.x, drawSize.y }, showGrid ? &grid : nullptr, false, flags);
            slot.Submitted = true;
        }

        // Selected Camera live Picture-in-Picture preview (UE5 / Unity style; zero cost when no Camera is selected).
        Entity selected = m_Selection.GetPrimary();
        if (m_SceneState != SceneState::Play && m_ActiveScene && selected &&
            selected.HasComponent<CameraComponent>() && selected.HasComponent<WorldTransformComponent>() &&
            m_ActiveScene->IsActiveInHierarchy(selected))
        {
            const auto& cc = selected.GetComponent<CameraComponent>();
            const auto& wtc = selected.GetComponent<WorldTransformComponent>();
            SceneCamera previewCam = cc.Camera;
            constexpr uint32_t kPiPWidth = 480;
            constexpr uint32_t kPiPHeight = 270;
            previewCam.SetViewportSize(kPiPWidth, kPiPHeight);
            const bool isOrtho = (previewCam.GetProjectionType() == SceneCamera::ProjectionType::Orthographic);
            const float nearClip = isOrtho ? previewCam.GetOrthographicNearClip() : previewCam.GetPerspectiveNearClip();
            m_Renderer->SubmitExtraView(Renderer::CameraPreviewView, previewCam, wtc.WorldMatrix,
                                        nri::Extent2D{ kPiPWidth, kPiPHeight }, nearClip, isOrtho, Renderer::ExtraViewNoOverlay);
        }
        else if (m_Renderer->GetExtraViewTexture(Renderer::CameraPreviewView))
        {
            m_Renderer->ReleaseExtraView(Renderer::CameraPreviewView);
        }
    }

    void EditorLayer::SyncCameraProxyMeshes()
    {
        if (!m_Renderer || !m_ActiveScene)
        {
            m_CameraProxyInstances.clear();
            m_CameraProxyScene = nullptr;
            return;
        }

        // Scene::SyncGpuScene calls BindGpuScene(sceneID) whenever the active scene swaps, clearing prior GPU instances.
        if (m_CameraProxyScene != m_ActiveScene.get())
        {
            m_CameraProxyInstances.clear();
            m_CameraProxyScene = m_ActiveScene.get();
        }

        auto removeAllProxies = [&]()
        {
            for (auto& [key, slots] : m_CameraProxyInstances)
            {
                if (!slots.empty())
                    m_Renderer->RemoveMeshInstances(slots);
            }
            m_CameraProxyInstances.clear();
        };

        if (m_SceneState == SceneState::Play || !m_ViewportTools.ShowLightGizmos)
        {
            removeAllProxies();
            return;
        }

        if (m_CameraProxyMesh == 0 || !DynamicMeshes::Exists(m_CameraProxyMesh))
        {
            removeAllProxies();
            m_CameraProxyMesh = CreateStudioCameraProxyMesh();
            if (m_CameraProxyMesh == 0)
                return;
        }

        std::unordered_set<uint32_t> alive;
        const glm::dvec3 eyePos = m_EditorCamera.GetPosition();
        const double hideDist = static_cast<double>(WorldUnits::FromMeters(0.55f));

        auto cameras = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, CameraComponent>();
        for (auto entity : cameras)
        {
            if (!m_ActiveScene->IsShownInEditor(entity))
                continue;

            const uint32_t key = static_cast<uint32_t>(entity);
            alive.insert(key);

            const auto& wtc = cameras.get<WorldTransformComponent>(entity);
            // Strip scale so the studio camera model keeps realistic physical proportions.
            glm::dmat4 rigidWorld(1.0);
            for (int c = 0; c < 3; ++c)
            {
                const glm::dvec3 col(wtc.WorldMatrix[c]);
                const double len = glm::length(col);
                rigidWorld[c] = glm::dvec4(len > 1e-6 ? (col / len) : glm::dvec3(c == 0 ? 1.0 : 0.0, c == 1 ? 1.0 : 0.0, c == 2 ? 1.0 : 0.0), 0.0);
            }
            rigidWorld[3] = wtc.WorldMatrix[3];

            const bool hide = glm::length(glm::dvec3(wtc.WorldMatrix[3]) - eyePos) < hideDist;

            auto it = m_CameraProxyInstances.find(key);
            if (it != m_CameraProxyInstances.end() && !it->second.empty())
            {
                m_Renderer->SetMeshInstancesTransform(it->second, rigidWorld);
                m_Renderer->SetMeshInstancesHidden(it->second, hide);
            }
            else
            {
                MeshComponent mc;
                mc.Mesh = m_CameraProxyMesh;
                mc.SubmeshIndex = 0;
                mc.SubmeshCount = UINT32_MAX;
                std::vector<uint32_t> slots;
                std::vector<AssetHandle> missing;
                m_Renderer->AddMeshInstances(rigidWorld, mc, nullptr, static_cast<int32_t>(key),
                                             slots, missing, hide, /*rayTracedOnly=*/false, /*editorProxy=*/true);
                if (!slots.empty())
                    m_CameraProxyInstances[key] = std::move(slots);
            }
        }

        for (auto it = m_CameraProxyInstances.begin(); it != m_CameraProxyInstances.end(); )
        {
            if (alive.find(it->first) == alive.end())
            {
                if (!it->second.empty())
                    m_Renderer->RemoveMeshInstances(it->second);
                it = m_CameraProxyInstances.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void EditorLayer::SetViewportSlotContent(int index, const Ref<NoxUI::UIElement>& host)
    {
        const Ref<NoxUI::UIElement>& root = m_ViewportSlotRoots[index];
        if (!root || !host)
            return;
        root->ClearChildren();
        root->AddChild(host);
        if (m_ViewportBarRoots[index])
            root->AddChild(m_ViewportBarRoots[index]);
    }

    void EditorLayer::ApplyActiveViewportView()
    {
        if (!m_Renderer)
            return;
        ViewportSlot& slot = m_Viewports[m_ActiveViewport];
        // The renderer's debug view is the viewport in use's view mode (Renderer Settings can change it too): Base Color is Unlit.
        if (m_Renderer->getDebugMode() == 1)
            slot.ShowFlags |= Renderer::ExtraViewUnlit;
        else
            slot.ShowFlags &= ~Renderer::ExtraViewUnlit;
        uint32_t flags = slot.ShowFlags;
        // A game being played shows its sky and particles whatever the viewport's Show says (the editor's view, not the game's).
        if (m_SceneState == SceneState::Play)
            flags &= ~(Renderer::ExtraViewNoSky | Renderer::ExtraViewNoParticles);
        m_Renderer->setMainViewFlags(flags);
        m_Renderer->setWireframeOverlay((slot.ShowFlags & Renderer::ExtraViewWireframe) != 0);
    }

    void EditorLayer::SyncViewportBars()
    {
        m_ToolStrip.Sync();
        for (int index = 0; index < kMaxViewports; ++index)
        {
            if (m_Viewports[index].Open)
                m_ViewportBars[index].Sync();
        }
    }

    int EditorLayer::GridPlaneAxis() const
    {
        switch (m_EditorCamera.GetViewMode())
        {
        case EditorViewMode::Front:
        case EditorViewMode::Back: return 2;
        case EditorViewMode::Left:
        case EditorViewMode::Right: return 0;
        default: return 1;
        }
    }

    void EditorLayer::SetViewMode(EditorViewMode mode)
    {
        Editor2D::Get().View2D = false; // (the 2D view is the front view: who wants it says so after this)
        const bool wasOrthographic = m_EditorCamera.IsOrthographic();
        m_EditorCamera.SetViewMode(mode);
        SyncOrthoRenderSettings(wasOrthographic);
    }

    void EditorLayer::UpdateView2D(bool cameraRestored)
    {
        // A scene of sprites opens in the 2D view: on its game camera's picture the first time, as it was left after that.
        Editor2D& tools = Editor2D::Get();
        const bool is2D = m_ActiveScene && Entities2D::IsScene2D(*m_ActiveScene);
        if (is2D && !cameraRestored)
        {
            SetViewMode(EditorViewMode::Front);
            for (auto handle : m_ActiveScene->GetAllEntitiesWith<CameraComponent, TransformComponent>())
            {
                Entity entity(handle, m_ActiveScene.get());
                const auto& camera = entity.GetComponent<CameraComponent>();
                if (!camera.Primary || camera.Camera.GetProjectionType() != SceneCamera::ProjectionType::Orthographic)
                    continue;
                m_EditorCamera.SetFocalPoint(glm::dvec3(glm::dvec2(entity.GetComponent<TransformComponent>().Translation), 0.0));
                m_EditorCamera.SetOrthoHalfHeight(camera.Camera.GetOrthographicSize() * 0.6f);
                break;
            }
        }
        tools.View2D = is2D && m_EditorCamera.GetViewMode() == EditorViewMode::Front;
        if (m_ViewportCanvas) // (the first scene opens before the UI is built)
            SyncViewportBars();
    }

    void EditorLayer::SyncOrthoRenderSettings(bool wasOrthographic)
    {
        if (!m_Renderer)
            return;
        const bool isOrthographic = m_EditorCamera.IsOrthographic();
        if (isOrthographic && !wasOrthographic)
        {
            m_OrthoSaved = { true, m_Renderer->isDLSSEnabled(), m_Renderer->getRayTracingEnabled(), m_Renderer->isPathTracingEnabled() };
            m_Renderer->setDLSSEnabled(false);
            m_Renderer->setRayTracingEnabled(false);
            m_Renderer->setPathTracingEnabled(false);
        }
        else if (!isOrthographic && wasOrthographic && m_OrthoSaved.Valid)
        {
            m_Renderer->setDLSSEnabled(m_OrthoSaved.Dlss);
            m_Renderer->setRayTracingEnabled(m_OrthoSaved.RayTracing);
            m_Renderer->setPathTracingEnabled(m_OrthoSaved.PathTracing);
            m_OrthoSaved.Valid = false;
        }
    }

    void EditorLayer::DrawWorldGrid()
    {
        if (!m_Renderer2D || !m_Renderer)
            return;
        const float cell = Editor2D::Get().View2D ? Editor2D::Get().GridUnits() : std::max(m_ViewportTools.LocationSnapWorldUnits(), WorldUnits::FromMeters(1.0f));
        if (m_EditorCamera.IsOrthographic())
            m_Renderer2D->DrawGrid(m_EditorCamera.GetFocalPoint(), m_Renderer->GetRenderOrigin(), cell, GridPlaneAxis(), m_EditorCamera.GetOrthoHalfHeight());
        else
            m_Renderer2D->DrawGrid(m_EditorCamera.GetPosition(), m_Renderer->GetRenderOrigin(), cell, 1, m_EditorCamera.GetDistance());
    }

    void EditorLayer::DrawReferenceFigure(const glm::dvec3& worldPosition)
    {
        if (!m_Renderer2D || !m_Renderer)
            return;
        const glm::vec3 position = m_Renderer->ToRenderSpace(worldPosition);
        auto cm = [](float centimeters) { return WorldUnits::FromCentimeters(centimeters); };
        const glm::vec4 color(1.0f, 0.62f, 0.2f, 0.9f);

        auto box = [&](float minX, float maxX, float minY, float maxY, float minZ, float maxZ)
        {
            const glm::vec3 low = position + glm::vec3(cm(minX), cm(minY), cm(minZ));
            const glm::vec3 high = position + glm::vec3(cm(maxX), cm(maxY), cm(maxZ));
            const glm::vec3 corners[8] = {
                { low.x, low.y, low.z }, { high.x, low.y, low.z }, { high.x, low.y, high.z }, { low.x, low.y, high.z },
                { low.x, high.y, low.z }, { high.x, high.y, low.z }, { high.x, high.y, high.z }, { low.x, high.y, high.z }
            };
            constexpr int edges[12][2] = { {0,1},{1,2},{2,3},{3,0}, {4,5},{5,6},{6,7},{7,4}, {0,4},{1,5},{2,6},{3,7} };
            for (const auto& edge : edges)
                m_Renderer2D->DrawThinLine(corners[edge[0]], corners[edge[1]], color);
        };

        box(-18.0f, -1.0f, 0.0f, 88.0f, -10.0f, 10.0f);
        box(1.0f, 18.0f, 0.0f, 88.0f, -10.0f, 10.0f);
        box(-22.0f, 22.0f, 88.0f, 143.0f, -11.0f, 11.0f);
        box(-31.0f, -22.0f, 83.0f, 143.0f, -5.0f, 5.0f);
        box(22.0f, 31.0f, 83.0f, 143.0f, -5.0f, 5.0f);
        box(-4.0f, 4.0f, 143.0f, 151.0f, -4.0f, 4.0f);
        box(-10.0f, 10.0f, 151.0f, 180.0f, -12.0f, 12.0f);
    }

    namespace
    {
        glm::vec3 DecomposeWorldScale(const glm::mat4& worldMatrix)
        {
            return glm::vec3(
                glm::length(glm::vec3(worldMatrix[0])),
                glm::length(glm::vec3(worldMatrix[1])),
                glm::length(glm::vec3(worldMatrix[2])));
        }

        glm::mat4 RigidPart(const glm::mat4& worldMatrix)
        {
            glm::mat4 result = worldMatrix;
            for (int c = 0; c < 3; ++c)
            {
                const float l = glm::length(glm::vec3(worldMatrix[c]));
                if (l > 1e-6f)
                    result[c] = glm::vec4(glm::vec3(worldMatrix[c]) / l, 0.0f);
            }
            return result;
        }
    }

    void EditorLayer::DrawPhysicsColliders3D()
    {
        if (!m_ActiveScene || !m_Renderer || !m_Renderer2D)
            return;

        constexpr glm::vec4 kActiveColor(0.2f, 1.0f, 0.3f, 0.9f);
        constexpr glm::vec4 kInactiveColor(1.0f, 0.3f, 0.25f, 0.9f);
        constexpr glm::vec4 kCharacterColor(0.3f, 0.75f, 1.0f, 0.9f);
        constexpr int kCircleSegments = 32;

        auto colorOf = [this, kActiveColor, kInactiveColor](entt::entity handle)
        {
            for (Entity entity(handle, m_ActiveScene.get()); entity; entity = entity.GetParent())
            {
                if (entity.HasComponent<RigidBody3DComponent>())
                    return kActiveColor;
            }
            return kInactiveColor;
        };
        auto line = [this](const glm::vec3& a, const glm::vec3& b, const glm::vec4& color) { m_Renderer2D->DrawXRayLine(a, b, color); };

        auto drawCircle = [&](const glm::mat4& transform, const glm::vec3& centre, float radius, int axis, const glm::vec4& color)
        {
            const int a = (axis + 1) % 3, b = (axis + 2) % 3;
            glm::vec3 previous(0.0f);
            for (int i = 0; i <= kCircleSegments; ++i)
            {
                const float t = glm::two_pi<float>() * static_cast<float>(i) / kCircleSegments;
                glm::vec3 local = centre;
                local[a] += std::cos(t) * radius;
                local[b] += std::sin(t) * radius;
                const glm::vec3 point = glm::vec3(transform * glm::vec4(local, 1.0f));
                if (i > 0)
                    line(previous, point, color);
                previous = point;
            }
        };

        auto drawCapsule = [&](const glm::mat4& transform, const glm::vec3& centre, float halfHeight, float top, float bottom, const glm::vec4& color)
        {
            const float sine = halfHeight > 1e-6f ? std::clamp((bottom - top) / (2.0f * halfHeight), -1.0f, 1.0f) : 0.0f;
            const float tangent = std::asin(sine);
            const glm::vec3 topCentre = centre + glm::vec3(0.0f, halfHeight, 0.0f);
            const glm::vec3 bottomCentre = centre - glm::vec3(0.0f, halfHeight, 0.0f);
            auto at = [&](const glm::vec3& c, float radius, const glm::vec3& across, float angle)
            {
                return glm::vec3(transform * glm::vec4(c + radius * (std::cos(angle) * across + std::sin(angle) * glm::vec3(0.0f, 1.0f, 0.0f)), 1.0f));
            };
            auto arc = [&](const glm::vec3& c, float radius, const glm::vec3& across, float from, float to)
            {
                constexpr int kSegments = 16;
                glm::vec3 previous = at(c, radius, across, from);
                for (int i = 1; i <= kSegments; ++i)
                {
                    const glm::vec3 point = at(c, radius, across, from + (to - from) * static_cast<float>(i) / kSegments);
                    line(previous, point, color);
                    previous = point;
                }
            };
            for (const glm::vec3& across : { glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f) })
            {
                arc(topCentre, top, across, tangent, glm::pi<float>() - tangent);
                arc(bottomCentre, bottom, across, glm::pi<float>() - tangent, glm::two_pi<float>() + tangent);
                line(at(topCentre, top, across, tangent), at(bottomCentre, bottom, across, tangent), color);
                line(at(topCentre, top, across, glm::pi<float>() - tangent), at(bottomCentre, bottom, across, glm::pi<float>() - tangent), color);
            }
            drawCircle(transform, topCentre + glm::vec3(0.0f, top * sine, 0.0f), top * std::cos(tangent), 1, color);
            drawCircle(transform, bottomCentre + glm::vec3(0.0f, bottom * sine, 0.0f), bottom * std::cos(tangent), 1, color);
        };

        auto boxView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, BoxCollider3DComponent>();
        for (auto entity : boxView)
        {
            if (!m_ActiveScene->IsShownInEditor(entity))
                continue;
            auto [wtc, box] = boxView.get<WorldTransformComponent, BoxCollider3DComponent>(entity);
            const glm::vec4 color = colorOf(entity);
            const glm::vec3 halfExtents = box.HalfExtents * DecomposeWorldScale(m_Renderer->ToRenderSpace(wtc.WorldMatrix));
            const glm::mat4 transform = RigidPart(m_Renderer->ToRenderSpace(wtc.WorldMatrix));
            glm::vec3 corners[8];
            for (int i = 0; i < 8; ++i)
            {
                const glm::vec3 sign((i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f);
                corners[i] = glm::vec3(transform * glm::vec4(box.Offset + sign * halfExtents, 1.0f));
            }
            constexpr int edges[12][2] = { {0,1},{2,3},{4,5},{6,7}, {0,2},{1,3},{4,6},{5,7}, {0,4},{1,5},{2,6},{3,7} };
            for (const auto& edge : edges)
                line(corners[edge[0]], corners[edge[1]], color);
        }

        auto sphereView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, SphereCollider3DComponent>();
        for (auto entity : sphereView)
        {
            if (!m_ActiveScene->IsShownInEditor(entity))
                continue;
            auto [wtc, sphere] = sphereView.get<WorldTransformComponent, SphereCollider3DComponent>(entity);
            const glm::vec4 color = colorOf(entity);
            const glm::vec3 worldScale = DecomposeWorldScale(m_Renderer->ToRenderSpace(wtc.WorldMatrix));
            const float radius = sphere.Radius * std::max({ worldScale.x, worldScale.y, worldScale.z });
            const glm::mat4 transform = RigidPart(m_Renderer->ToRenderSpace(wtc.WorldMatrix));
            for (int axis = 0; axis < 3; ++axis)
                drawCircle(transform, sphere.Offset, radius, axis, color);
        }

        auto capsuleView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, CapsuleCollider3DComponent>();
        for (auto entity : capsuleView)
        {
            if (!m_ActiveScene->IsShownInEditor(entity))
                continue;
            auto [wtc, capsule] = capsuleView.get<WorldTransformComponent, CapsuleCollider3DComponent>(entity);
            const glm::vec3 worldScale = DecomposeWorldScale(m_Renderer->ToRenderSpace(wtc.WorldMatrix));
            const float horizontal = std::max(worldScale.x, worldScale.z);
            const float top = capsule.Radius * horizontal;
            const float bottom = capsule.BottomRadius > 0.0f ? capsule.BottomRadius * horizontal : top;
            drawCapsule(RigidPart(m_Renderer->ToRenderSpace(wtc.WorldMatrix)), capsule.Offset, capsule.HalfHeight * worldScale.y, top, bottom, colorOf(entity));
        }

        auto characterView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, CharacterController3DComponent>();
        for (auto entity : characterView)
        {
            if (!m_ActiveScene->IsShownInEditor(entity))
                continue;
            auto [wtc, controller] = characterView.get<WorldTransformComponent, CharacterController3DComponent>(entity);
            const float radius = std::max(controller.Radius, WorldUnits::FromCentimeters(1.0f));
            const float halfHeight = 0.5f * std::max(controller.Height, 0.0f);
            const glm::mat4 transform = glm::translate(glm::mat4(1.0f), m_Renderer->ToRenderSpace(wtc.GetPosition()));
            drawCapsule(transform, glm::vec3(0.0f, halfHeight + radius, 0.0f), halfHeight, radius, radius, kCharacterColor);
        }

        auto cylinderView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, CylinderCollider3DComponent>();
        for (auto entity : cylinderView)
        {
            if (!m_ActiveScene->IsShownInEditor(entity))
                continue;
            auto [wtc, cylinder] = cylinderView.get<WorldTransformComponent, CylinderCollider3DComponent>(entity);
            const glm::vec4 color = colorOf(entity);
            const glm::vec3 worldScale = DecomposeWorldScale(m_Renderer->ToRenderSpace(wtc.WorldMatrix));
            const float halfHeight = cylinder.HalfHeight * worldScale.y;
            const float horizontal = std::max(worldScale.x, worldScale.z);
            const float top = cylinder.Radius * horizontal;
            const float bottom = (cylinder.BottomRadius > 0.0f ? cylinder.BottomRadius : cylinder.Radius) * horizontal;
            const glm::mat4 transform = RigidPart(m_Renderer->ToRenderSpace(wtc.WorldMatrix));
            const glm::vec3 topCentre = cylinder.Offset + glm::vec3(0.0f, halfHeight, 0.0f);
            const glm::vec3 bottomCentre = cylinder.Offset - glm::vec3(0.0f, halfHeight, 0.0f);
            if (top > 0.0f)
                drawCircle(transform, topCentre, top, 1, color);
            drawCircle(transform, bottomCentre, bottom, 1, color);
            for (int i = 0; i < 8; ++i)
            {
                const float t = glm::quarter_pi<float>() * static_cast<float>(i);
                const glm::vec3 direction(std::cos(t), 0.0f, std::sin(t));
                line(glm::vec3(transform * glm::vec4(topCentre + direction * top, 1.0f)),
                     glm::vec3(transform * glm::vec4(bottomCentre + direction * bottom, 1.0f)), color);
            }
        }

        glm::dvec3 viewPosition = m_EditorCamera.GetPosition();
        if (m_SceneState == SceneState::Play)
        {
            if (Entity camera = m_ActiveScene->GetPrimaryCameraEntity())
                viewPosition = camera.GetComponent<WorldTransformComponent>().GetPosition();
        }
        const glm::vec3 eye = m_Renderer->ToRenderSpace(viewPosition);
        auto planeView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, PlaneCollider3DComponent>();
        for (auto entity : planeView)
        {
            if (!m_ActiveScene->IsShownInEditor(entity))
                continue;
            auto [wtc, plane] = planeView.get<WorldTransformComponent, PlaneCollider3DComponent>(entity);
            const glm::vec4 color = colorOf(entity);
            const glm::vec3 worldScale = DecomposeWorldScale(m_Renderer->ToRenderSpace(wtc.WorldMatrix));
            const glm::mat4 transform = RigidPart(m_Renderer->ToRenderSpace(wtc.WorldMatrix));
            auto point = [&](float x, float y, float z) { return glm::vec3(transform * glm::vec4(plane.Offset + glm::vec3(x, y, z), 1.0f)); };
            if (plane.HalfSize.x > 0.0f && plane.HalfSize.y > 0.0f)
            {
                const float x = plane.HalfSize.x * worldScale.x, z = plane.HalfSize.y * worldScale.z;
                line(point(-x, 0, -z), point(x, 0, -z), color);
                line(point(x, 0, -z), point(x, 0, z), color);
                line(point(x, 0, z), point(-x, 0, z), color);
                line(point(-x, 0, z), point(-x, 0, -z), color);
                line(point(0, 0, 0), point(0, WorldUnits::FromMeters(1.0f), 0), color);
                continue;
            }
            glm::vec4 endlessColor = color;
            for (Entity owner(entity, m_ActiveScene.get()); owner; owner = owner.GetParent())
            {
                if (owner.HasComponent<RigidBody3DComponent>())
                {
                    if (owner.GetComponent<RigidBody3DComponent>().Type == RigidBody3DComponent::BodyType::Dynamic)
                        endlessColor = kInactiveColor;
                    break;
                }
            }
            const glm::vec3 origin = point(0, 0, 0);
            const glm::vec3 alongX = glm::vec3(transform[0]), alongZ = glm::vec3(transform[2]);
            const float step = WorldUnits::FromMeters(5.0f);
            const float reach = WorldUnits::FromMeters(50.0f);
            const float nearX = std::round(glm::dot(eye - origin, alongX) / step) * step;
            const float nearZ = std::round(glm::dot(eye - origin, alongZ) / step) * step;
            for (float offset = -reach; offset <= reach + 0.5f * step; offset += step)
            {
                line(point(nearX - reach, 0, nearZ + offset), point(nearX + reach, 0, nearZ + offset), endlessColor);
                line(point(nearX + offset, 0, nearZ - reach), point(nearX + offset, 0, nearZ + reach), endlessColor);
            }
            line(origin, point(0, WorldUnits::FromMeters(1.0f), 0), endlessColor);
        }

        auto animatorView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, AnimatorComponent>();
        for (auto entity : animatorView)
        {
            if (!m_ActiveScene->IsShownInEditor(entity))
                continue;
            auto [wtc, animator] = animatorView.get<WorldTransformComponent, AnimatorComponent>(entity);
            const AnimationGraphInstance& graph = animator.GraphInstance;
            if (graph.FootProbes.empty())
                continue;
            const glm::mat4 world = m_Renderer->ToRenderSpace(wtc.WorldMatrix);
            const float meter = WorldUnits::FromMeters(1.0f);
            for (const AnimFootProbe& probe : graph.FootProbes)
            {
                const glm::vec3 foot = glm::vec3(world * glm::vec4(probe.Position, 1.0f));
                const glm::vec3 start = foot + glm::vec3(0.0f, probe.Up * meter, 0.0f);
                const glm::vec3 end = foot - glm::vec3(0.0f, probe.Down * meter, 0.0f);
                const auto ground = graph.FootGround.find(probe.Bone);
                if (ground == graph.FootGround.end() || !ground->second.Hit)
                {
                    line(start, end, NoxUI::ThemeColor("DebugFootNoGround", { 1.0f, 0.25f, 0.2f, 1.0f }));
                    continue;
                }
                const glm::vec3 hit = glm::vec3(world * glm::vec4(ground->second.Point, 1.0f));
                const glm::vec4 green(0.2f, 1.0f, 0.3f, 1.0f);
                line(start, hit, green);
                const float c = WorldUnits::FromCentimeters(4.0f);
                line(hit - glm::vec3(c, 0, 0), hit + glm::vec3(c, 0, 0), green);
                line(hit - glm::vec3(0, 0, c), hit + glm::vec3(0, 0, c), green);
                line(hit, hit + glm::vec3(world * glm::vec4(ground->second.Normal, 0.0f)) * (3.0f * c), green);
            }
        }

        auto meshView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, MeshCollider3DComponent>();
        for (auto entity : meshView)
        {
            if (!m_ActiveScene->IsShownInEditor(entity))
                continue;
            auto [wtc, mesh] = meshView.get<WorldTransformComponent, MeshCollider3DComponent>(entity);
            if (mesh.Mesh == 0)
                continue;
            bool dynamic = false;
            for (Entity owner(entity, m_ActiveScene.get()); owner; owner = owner.GetParent())
            {
                if (owner.HasComponent<RigidBody3DComponent>())
                {
                    dynamic = owner.GetComponent<RigidBody3DComponent>().Type == RigidBody3DComponent::BodyType::Dynamic;
                    break;
                }
            }
            const std::vector<glm::vec3>& lines = MeshColliderWireframe(mesh, mesh.Convex || dynamic);
            const glm::vec4 color = colorOf(entity);
            const glm::mat4 world = m_Renderer->ToRenderSpace(wtc.WorldMatrix);
            for (size_t i = 0; i + 1 < lines.size(); i += 2)
                line(glm::vec3(world * glm::vec4(lines[i], 1.0f)), glm::vec3(world * glm::vec4(lines[i + 1], 1.0f)), color);
        }
    }

    void EditorLayer::OnOverlayRender()
    {
        if (!m_Renderer || !m_Renderer2D || !m_ActiveScene)
            return;

        if (m_SceneState == SceneState::Play)
        {
            Entity camera = m_ActiveScene->GetPrimaryCameraEntity();
            if (!camera)
                return;
            m_Renderer->BeginScene(camera.GetComponent<CameraComponent>().Camera, camera.GetComponent<WorldTransformComponent>().WorldMatrix);
        }
        else
        {
            m_Renderer->BeginScene(m_EditorCamera);
        }

        if (m_SceneState != SceneState::Play && m_Viewports[m_ActiveViewport].ShowGrid)
            DrawWorldGrid();

        if (m_SceneState != SceneState::Play && m_ViewportTools.ShowReferenceFigure)
        {
            glm::dvec3 underCursor;
            const bool vpHovered = m_ViewportCanvas && NoxUI::HasState(m_ViewportCanvas->GetState(), NoxUI::UIState::Hovered);
            if (m_ViewportTools.ReferenceFigureAtCursor && vpHovered && m_ViewportCanvas->PickWorldPoint(underCursor))
                m_ViewportTools.ReferenceFigurePosition = underCursor;
            DrawReferenceFigure(m_ViewportTools.ReferenceFigureAtCursor ? m_ViewportTools.ReferenceFigurePosition : glm::dvec3(0.0));
        }

        if (m_SceneState != SceneState::Play)
        {
            Entity selected = m_Selection.GetPrimary();

            if (m_ViewportTools.ShowLightGizmos)
            {
                auto safeDir = [](const glm::vec3& v, const glm::vec3& fallback) -> glm::vec3
                {
                    const float l = glm::length(v);
                    return l > 1e-6f ? (v / l) : fallback;
                };

                auto lightTint = [](const glm::vec3& rgb, float intensity, float alpha) -> glm::vec4
                {
                    if (intensity <= 1e-4f)
                        return glm::vec4(0.55f, 0.60f, 0.68f, alpha * 0.55f);
                    const glm::vec3 clamped = glm::clamp(rgb, glm::vec3(0.0f), glm::vec3(1.0f));
                    return glm::vec4(glm::mix(clamped, glm::vec3(0.95f, 0.96f, 1.0f), 0.28f), alpha);
                };

                auto drawArrow = [&](const glm::vec3& from, const glm::vec3& to, const glm::vec3& sideHint, const glm::vec4& col, float headRatio = 0.16f)
                {
                    m_Renderer2D->DrawXRayLine(from, to, col);
                    const glm::vec3 d = to - from;
                    const float len = glm::length(d);
                    if (len < 1e-4f)
                        return;
                    const glm::vec3 fwd = d / len;
                    glm::vec3 side = glm::cross(fwd, sideHint);
                    if (glm::length(side) < 1e-4f)
                        side = glm::cross(fwd, glm::vec3(1.0f, 0.0f, 0.0f));
                    side = glm::normalize(side);
                    const glm::vec3 up = glm::normalize(glm::cross(side, fwd));
                    const float headLen = std::clamp(len * headRatio, WorldUnits::FromCentimeters(4.0f), WorldUnits::FromCentimeters(22.0f));
                    const float headW = headLen * 0.45f;
                    const glm::vec3 base = to - fwd * headLen;
                    m_Renderer2D->DrawXRayLine(to, base + side * headW, col);
                    m_Renderer2D->DrawXRayLine(to, base - side * headW, col);
                    m_Renderer2D->DrawXRayLine(to, base + up * headW, col);
                    m_Renderer2D->DrawXRayLine(to, base - up * headW, col);
                };

                auto drawRing = [&](const glm::vec3& centre, const glm::vec3& u, const glm::vec3& v, float radius, int segments, const glm::vec4& col)
                {
                    if (radius <= 1e-4f)
                        return;
                    glm::vec3 prev = centre + u * radius;
                    for (int i = 1; i <= segments; ++i)
                    {
                        const float a = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(segments);
                        const glm::vec3 cur = centre + (u * std::cos(a) + v * std::sin(a)) * radius;
                        m_Renderer2D->DrawXRayLine(prev, cur, col);
                        prev = cur;
                    }
                };

                // 1. Directional Lights: 3 clean parallel sunbeam arrows along -Z (longer when selected).
                auto dirLights = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, DirectionalLightComponent>();
                for (auto entity : dirLights)
                {
                    if (!m_ActiveScene->IsShownInEditor(entity))
                        continue;
                    auto [wtc, light] = dirLights.get<WorldTransformComponent, DirectionalLightComponent>(entity);
                    const bool isSel = selected && static_cast<entt::entity>(selected) == entity;
                    const glm::mat4 world = m_Renderer->ToRenderSpace(wtc.WorldMatrix);
                    const glm::vec3 centre = glm::vec3(world[3]);
                    const glm::vec3 right = safeDir(glm::vec3(world[0]), glm::vec3(1, 0, 0));
                    const glm::vec3 up = safeDir(glm::vec3(world[1]), glm::vec3(0, 1, 0));
                    const glm::vec3 fwd = -safeDir(glm::vec3(world[2]), glm::vec3(0, 0, 1));
                    const float rayLen = WorldUnits::FromMeters(isSel ? 2.2f : 1.0f);
                    const float spread = WorldUnits::FromMeters(isSel ? 0.32f : 0.20f);
                    const glm::vec4 col = lightTint(light.Color, light.Intensity, isSel ? 0.95f : 0.65f);
                    const glm::vec3 startBase = centre + fwd * WorldUnits::FromMeters(0.22f);
                    const glm::vec3 offsets[3] = {
                        glm::vec3(0.0f),
                        right * spread - up * (spread * 0.55f),
                        -right * spread - up * (spread * 0.55f)
                    };
                    for (int r = 0; r < 3; ++r)
                        drawArrow(startBase + offsets[r], startBase + offsets[r] + fwd * rayLen, up, col, 0.14f);
                    if (isSel)
                        drawRing(centre, right, up, spread * 1.15f, 24, { col.r, col.g, col.b, 0.5f });
                }

                // 2. Point Lights: compact source bulb ring always; 3 orthogonal Range rings when selected (Smart Context).
                auto pointLights = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, PointLightComponent>();
                for (auto entity : pointLights)
                {
                    if (!m_ActiveScene->IsShownInEditor(entity))
                        continue;
                    auto [wtc, light] = pointLights.get<WorldTransformComponent, PointLightComponent>(entity);
                    const bool isSel = selected && static_cast<entt::entity>(selected) == entity;
                    const glm::mat4 world = m_Renderer->ToRenderSpace(wtc.WorldMatrix);
                    const glm::vec3 centre = glm::vec3(world[3]);
                    const glm::vec3 rx(1, 0, 0), ry(0, 1, 0), rz(0, 0, 1);
                    const glm::vec4 col = lightTint(light.Color, light.Intensity, isSel ? 0.90f : 0.45f);
                    const float bulbR = std::max(light.Radius, WorldUnits::FromCentimeters(8.0f));
                    if (isSel)
                    {
                        drawRing(centre, rx, ry, bulbR, 20, col);
                        drawRing(centre, rx, rz, bulbR, 20, col);
                        const glm::vec4 rangeCol(col.r, col.g, col.b, 0.65f);
                        drawRing(centre, rx, ry, light.Range, 48, rangeCol);
                        drawRing(centre, rx, rz, light.Range, 48, rangeCol);
                        drawRing(centre, ry, rz, light.Range, 48, rangeCol);
                    }
                    else if (light.Radius > WorldUnits::FromCentimeters(8.0f))
                    {
                        drawRing(centre, rx, rz, light.Radius, 24, col);
                    }
                }

                // 3. Spot Lights: compact directional cone stub always; full inner hotspot + outer falloff cones when selected.
                auto spotLights = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, SpotLightComponent>();
                for (auto entity : spotLights)
                {
                    if (!m_ActiveScene->IsShownInEditor(entity))
                        continue;
                    auto [wtc, light] = spotLights.get<WorldTransformComponent, SpotLightComponent>(entity);
                    const bool isSel = selected && static_cast<entt::entity>(selected) == entity;
                    const glm::mat4 world = m_Renderer->ToRenderSpace(wtc.WorldMatrix);
                    const glm::vec3 centre = glm::vec3(world[3]);
                    const glm::vec3 right = safeDir(glm::vec3(world[0]), glm::vec3(1, 0, 0));
                    const glm::vec3 up = safeDir(glm::vec3(world[1]), glm::vec3(0, 1, 0));
                    const glm::vec3 fwd = -safeDir(glm::vec3(world[2]), glm::vec3(0, 0, 1));
                    const float outerRad = glm::radians(std::clamp(light.OuterAngle, 1.0f, 89.0f));
                    const float innerRad = glm::radians(std::clamp(light.InnerAngle, 0.5f, std::min(light.OuterAngle, 88.5f)));
                    const float coneLen = isSel ? std::max(light.Range, WorldUnits::FromMeters(0.5f))
                                                : std::min(std::max(light.Range, WorldUnits::FromMeters(0.5f)), WorldUnits::FromMeters(1.25f));
                    const glm::vec4 outerCol = lightTint(light.Color, light.Intensity, isSel ? 0.78f : 0.48f);
                    const glm::vec4 innerCol = lightTint(light.Color, light.Intensity, 0.96f);

                    const float outerDist = coneLen * std::cos(outerRad);
                    const float outerR = coneLen * std::sin(outerRad);
                    const glm::vec3 outerCap = centre + fwd * outerDist;
                    drawRing(outerCap, right, up, outerR, isSel ? 40 : 24, outerCol);
                    const glm::vec3 ribDirs[4] = { right, -right, up, -up };
                    for (int r = 0; r < 4; ++r)
                        m_Renderer2D->DrawXRayLine(centre, outerCap + ribDirs[r] * outerR, outerCol);

                    if (isSel)
                    {
                        // Inner hotspot cone
                        const float innerDist = coneLen * std::cos(innerRad);
                        const float innerR = coneLen * std::sin(innerRad);
                        const glm::vec3 innerCap = centre + fwd * innerDist;
                        drawRing(innerCap, right, up, innerR, 32, innerCol);
                        for (int r = 0; r < 4; ++r)
                            m_Renderer2D->DrawXRayLine(centre, innerCap + ribDirs[r] * innerR, { innerCol.r, innerCol.g, innerCol.b, 0.55f });

                        // Clean spherical range cap arcs across outer cone (UE5/Godot style, no stray sphere)
                        constexpr int kArcSteps = 16;
                        for (int p = 0; p < 2; ++p)
                        {
                            const glm::vec3 axis = (p == 0) ? right : up;
                            glm::vec3 prev = centre + (fwd * std::cos(-outerRad) + axis * std::sin(-outerRad)) * coneLen;
                            for (int s = 1; s <= kArcSteps; ++s)
                            {
                                const float a = glm::mix(-outerRad, outerRad, static_cast<float>(s) / kArcSteps);
                                const glm::vec3 cur = centre + (fwd * std::cos(a) + axis * std::sin(a)) * coneLen;
                                m_Renderer2D->DrawXRayLine(prev, cur, { outerCol.r, outerCol.g, outerCol.b, 0.55f });
                                prev = cur;
                            }
                        }
                    }
                }

                // 4. Rect Area Lights: exact Width x Height emitting panel + front normal arrow.
                auto rectLights = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, RectLightComponent>();
                for (auto entity : rectLights)
                {
                    if (!m_ActiveScene->IsShownInEditor(entity))
                        continue;
                    auto [wtc, light] = rectLights.get<WorldTransformComponent, RectLightComponent>(entity);
                    const bool isSel = selected && static_cast<entt::entity>(selected) == entity;
                    const glm::mat4 world = m_Renderer->ToRenderSpace(wtc.WorldMatrix);
                    const glm::vec3 centre = glm::vec3(world[3]);
                    const glm::vec3 halfX = glm::vec3(world[0]) * (0.5f * light.Width);
                    const glm::vec3 halfY = glm::vec3(world[1]) * (0.5f * light.Height);
                    const glm::vec3 corners[4] = { centre - halfX - halfY, centre + halfX - halfY, centre + halfX + halfY, centre - halfX + halfY };
                    const glm::vec4 colour = lightTint(light.Color, light.Intensity, isSel ? 0.96f : 0.72f);
                    for (int i = 0; i < 4; ++i)
                        m_Renderer2D->DrawXRayLine(corners[i], corners[(i + 1) % 4], colour);
                    const glm::vec3 fwd = -safeDir(glm::vec3(world[2]), glm::vec3(0, 0, 1));
                    const glm::vec3 up = safeDir(glm::vec3(world[1]), glm::vec3(0, 1, 0));
                    const float arrowLen = std::max(0.55f * (glm::length(halfX) + glm::length(halfY)), WorldUnits::FromMeters(0.35f));
                    drawArrow(centre, centre + fwd * arrowLen, up, colour, 0.22f);
                    if (isSel && light.Range > 1e-3f)
                    {
                        const glm::vec3 rEnd = centre + fwd * light.Range;
                        m_Renderer2D->DrawXRayLine(centre + fwd * arrowLen, rEnd, { colour.r, colour.g, colour.b, 0.35f });
                        drawRing(rEnd, safeDir(glm::vec3(world[0]), glm::vec3(1, 0, 0)), up, WorldUnits::FromMeters(0.15f), 16, { colour.r, colour.g, colour.b, 0.5f });
                    }
                }

                // 5. Disc Area Lights: exact circular Radius emitting disc + front normal arrow.
                auto discLights = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, DiscLightComponent>();
                for (auto entity : discLights)
                {
                    if (!m_ActiveScene->IsShownInEditor(entity))
                        continue;
                    auto [wtc, light] = discLights.get<WorldTransformComponent, DiscLightComponent>(entity);
                    const bool isSel = selected && static_cast<entt::entity>(selected) == entity;
                    const glm::mat4 world = m_Renderer->ToRenderSpace(wtc.WorldMatrix);
                    const glm::vec3 centre = glm::vec3(world[3]);
                    const float scale = glm::max(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])));
                    const glm::vec3 right = safeDir(glm::vec3(world[0]), glm::vec3(1, 0, 0));
                    const glm::vec3 up = safeDir(glm::vec3(world[1]), glm::vec3(0, 1, 0));
                    const glm::vec3 fwd = -safeDir(glm::vec3(world[2]), glm::vec3(0, 0, 1));
                    const float rad = std::max(light.Radius * scale, WorldUnits::FromCentimeters(5.0f));
                    const glm::vec4 colour = lightTint(light.Color, light.Intensity, isSel ? 0.96f : 0.72f);
                    drawRing(centre, right, up, rad, isSel ? 40 : 32, colour);
                    const float arrowLen = std::max(rad * 1.15f, WorldUnits::FromMeters(0.35f));
                    drawArrow(centre, centre + fwd * arrowLen, up, colour, 0.22f);
                    if (isSel && light.Range > 1e-3f)
                    {
                        const glm::vec3 rEnd = centre + fwd * light.Range;
                        m_Renderer2D->DrawXRayLine(centre + fwd * arrowLen, rEnd, { colour.r, colour.g, colour.b, 0.35f });
                        drawRing(rEnd, right, up, WorldUnits::FromMeters(0.15f), 16, { colour.r, colour.g, colour.b, 0.5f });
                    }
                }

                // (Camera entities use real smooth PBR Studio Cinema Camera proxy meshes synced in SyncCameraProxyMeshes.)
            } // ShowLightGizmos

            auto probes = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, ReflectionProbeComponent>();
            for (auto entity : probes)
            {
                if (!m_ActiveScene->IsShownInEditor(entity))
                    continue;
                auto [wtc, probe] = probes.get<WorldTransformComponent, ReflectionProbeComponent>(entity);
                const bool isSel = selected && static_cast<entt::entity>(selected) == entity;
                if (!isSel)
                    continue;
                const glm::mat4 world = m_Renderer->ToRenderSpace(wtc.WorldMatrix);
                if (probe.Source == ReflectionProbeSource::CapturedScene && glm::dot(probe.CaptureOffset, probe.CaptureOffset) > 0.f)
                {
                    const auto origin = glm::vec3(world[3]);
                    const auto center = glm::vec3(world * glm::vec4(probe.CaptureOffset, 1.f));
                    const glm::vec4 marker(1.f, .75f, .3f, .95f);
                    m_Renderer2D->DrawXRayLine(origin, center, marker);
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        glm::vec3 arm(0.f);
                        arm[axis] = WorldUnits::FromMeters(.12f);
                        m_Renderer2D->DrawXRayLine(center - arm, center + arm, marker);
                    }
                }
                glm::vec3 corners[8];
                for (int i = 0; i < 8; ++i)
                    corners[i] = glm::vec3(world * glm::vec4((i & 1) ? probe.Extents.x : -probe.Extents.x, (i & 2) ? probe.Extents.y : -probe.Extents.y,
                                                             (i & 4) ? probe.Extents.z : -probe.Extents.z, 1.0f));
                const glm::vec4 colour(0.4f, 0.8f, 1.0f, 0.85f);
                for (int i = 0; i < 8; ++i)
                    for (int axis = 1; axis < 8; axis <<= 1)
                        if (!(i & axis))
                            m_Renderer2D->DrawXRayLine(corners[i], corners[i | axis], colour);
            }

            auto volumes = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, IrradianceVolumeComponent>();
            for (auto entity : volumes)
            {
                if (!m_ActiveScene->IsShownInEditor(entity))
                    continue;
                auto [wtc, volume] = volumes.get<WorldTransformComponent, IrradianceVolumeComponent>(entity);
                const bool isSel = selected && static_cast<entt::entity>(selected) == entity;
                if (!isSel)
                    continue;
                const glm::mat4 world = m_Renderer->ToRenderSpace(wtc.WorldMatrix);
                glm::vec3 corners[8];
                for (int i = 0; i < 8; ++i)
                    corners[i] = glm::vec3(world * glm::vec4((i & 1) ? volume.Extents.x : -volume.Extents.x, (i & 2) ? volume.Extents.y : -volume.Extents.y,
                                                             (i & 4) ? volume.Extents.z : -volume.Extents.z, 1.0f));
                const glm::vec4 colour(1.0f, 0.75f, 0.3f, 0.85f);
                for (int i = 0; i < 8; ++i)
                    for (int axis = 1; axis < 8; axis <<= 1)
                        if (!(i & axis))
                            m_Renderer2D->DrawXRayLine(corners[i], corners[i | axis], colour);

                if (!m_ViewportTools.ShowProbeGrid) continue;
                const auto n = Renderer::IrradianceGridCounts(volume.Extents,
                    {glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2]))}, volume.ProbeSpacing);
                const bool active = m_Renderer->activeIrradianceVolumeId() == uint64_t(selected.GetUUID());
                const auto extents = glm::max(volume.Extents, glm::vec3(.001f));
                const auto cell = 2.f * extents / glm::vec3(n - 1u);
                // Bound the overlay cost, keeping both outer faces of each axis in the sample.
                const auto samples = n.x * n.y * n.z <= 3000u ? n : glm::min(n, glm::uvec3(14));
                for (uint32_t z = 0; z < samples.z; ++z)
                    for (uint32_t y = 0; y < samples.y; ++y)
                        for (uint32_t x = 0; x < samples.x; ++x)
                        {
                            const auto index = glm::uvec3(x,y,z) * (n - 1u) / (samples - 1u);
                            const auto pos = glm::vec3(world * glm::vec4(glm::vec3(index) * cell - extents, 1.f));
                            const bool ready = active && m_Renderer->irradianceProbeReady((index.z * n.y + index.y) * n.x + index.x);
                            const auto tint = ready ? colour : glm::vec4(.7f,.76f,.85f,.55f);
                            for (int axis = 0; axis < 2; ++axis)
                            {
                                const auto arm = glm::vec3(world[axis]) * cell[axis] * .025f;
                                m_Renderer2D->DrawXRayLine(pos - arm, pos + arm, tint);
                            }
                        }
            }

            // SplineComponent viewport debug visualization (2D & 3D, LWC-safe via ToRenderSpace).
            if (m_ViewportTools.ShowSplines)
            {
            auto splines = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, SplineComponent>();
            for (auto entity : splines)
            {
                if (!m_ActiveScene->IsShownInEditor(entity))
                    continue;
                auto [wtc, spline] = splines.get<WorldTransformComponent, SplineComponent>(entity);
                if (!spline.ShowDebug)
                    continue;
                spline.SyncCurveSettings();
                const bool isSelected = selected && static_cast<entt::entity>(selected) == entity;
                const glm::dmat4 worldMat = wtc.WorldMatrix;
                auto toRender = [&](const glm::dvec3& localPos) -> glm::vec3
                {
                    return m_Renderer->ToRenderSpace(glm::dvec3(worldMat * glm::dvec4(localPos, 1.0)));
                };

                const glm::vec4 curveColor = isSelected ? glm::vec4(1.0f, 0.92f, 0.35f, 1.0f) : spline.DebugColor;
                const auto samples = spline.Curve.SamplePolyline(WorldUnits::FromMeters(0.02f), WorldUnits::FromMeters(1.0f));
                for (size_t i = 1; i < samples.size(); ++i)
                    m_Renderer2D->DrawXRayLine(toRender(samples[i - 1].Frame.Position), toRender(samples[i].Frame.Position), curveColor);

                // Directional chevrons & (when selected) up-vector ticks along curve (UE5 Spline style).
                const double totalLen = spline.Curve.GetTotalLength();
                const double stepDist = WorldUnits::FromMeters(2.0f);
                const float chevronSz = WorldUnits::FromMeters(0.18f);
                const float upTickSz = WorldUnits::FromMeters(0.28f);
                const glm::vec4 upTickCol(0.35f, 0.95f, 0.55f, 0.85f);
                if (totalLen > stepDist * 0.5)
                {
                    for (double d = stepDist * 0.5; d < totalLen; d += stepDist)
                    {
                        const SplineFrame f = spline.Curve.EvaluateFrame(d);
                        const glm::vec3 tip = toRender(f.Position);
                        const glm::vec3 wFwd = glm::normalize(glm::vec3(worldMat * glm::dvec4(f.Forward, 0.0)));
                        const glm::vec3 wRight = glm::normalize(glm::vec3(worldMat * glm::dvec4(f.Right, 0.0)));
                        const glm::vec3 wUp = glm::normalize(glm::vec3(worldMat * glm::dvec4(f.Up, 0.0)));
                        m_Renderer2D->DrawXRayLine(tip, tip - wFwd * chevronSz + wRight * (chevronSz * 0.55f), curveColor);
                        m_Renderer2D->DrawXRayLine(tip, tip - wFwd * chevronSz - wRight * (chevronSz * 0.55f), curveColor);
                        if (isSelected)
                            m_Renderer2D->DrawXRayLine(tip, tip + wUp * upTickSz, upTickCol);
                    }
                }

                // Draw knot cross markers (and Bezier tangent handles when selected).
                const float markerSize = WorldUnits::FromMeters(isSelected ? 0.12f : 0.07f);
                const glm::vec4 knotColor = isSelected ? glm::vec4(1.0f, 1.0f, 1.0f, 1.0f) : glm::vec4(curveColor.r, curveColor.g, curveColor.b, 0.85f);
                const glm::vec4 handleColor(0.95f, 0.45f, 0.95f, 0.9f);
                for (const SplineKnot& knot : spline.Curve.GetKnots())
                {
                    const glm::vec3 p = toRender(knot.Position);
                    m_Renderer2D->DrawXRayLine(p - glm::vec3(markerSize, 0.0f, 0.0f), p + glm::vec3(markerSize, 0.0f, 0.0f), knotColor);
                    m_Renderer2D->DrawXRayLine(p - glm::vec3(0.0f, markerSize, 0.0f), p + glm::vec3(0.0f, markerSize, 0.0f), knotColor);
                    m_Renderer2D->DrawXRayLine(p - glm::vec3(0.0f, 0.0f, markerSize), p + glm::vec3(0.0f, 0.0f, markerSize), knotColor);
                    if (isSelected && (knot.Mode == SplineKnotMode::BezierAligned || knot.Mode == SplineKnotMode::BezierBroken))
                    {
                        if (glm::length(knot.TangentIn) > 1e-4f)
                            m_Renderer2D->DrawXRayLine(p, toRender(knot.Position + glm::dvec3(knot.TangentIn)), handleColor);
                        if (glm::length(knot.TangentOut) > 1e-4f)
                            m_Renderer2D->DrawXRayLine(p, toRender(knot.Position + glm::dvec3(knot.TangentOut)), handleColor);
                    }
                }
            }

            // SplineGraphComponent viewport debug visualization (edges, arrows, blocked, transitions, occupancy).
            auto graphs = m_ActiveScene->GetAllEntitiesWith<SplineGraphComponent>();
            for (auto entity : graphs)
            {
                if (!m_ActiveScene->IsShownInEditor(entity))
                    continue;
                auto& sg = graphs.get<SplineGraphComponent>(entity);
                if (!sg.ShowDebug || !sg.Graph)
                    continue;
                const bool isSelected = selected && static_cast<entt::entity>(selected) == entity;
                const float nodeSize = WorldUnits::FromMeters(isSelected ? 0.14f : 0.09f);
                const float arrowSize = WorldUnits::FromMeters(0.25f);
                const float occOffset = WorldUnits::FromMeters(0.08f);

                sg.Graph->ForEachEdge([&](const SplineGraphEdge& edge)
                {
                    const glm::vec4 col = edge.Blocked ? glm::vec4(0.95f, 0.2f, 0.2f, 1.0f)
                                                       : (isSelected ? glm::vec4(1.0f, 0.85f, 0.3f, 1.0f) : sg.DebugColor);
                    const auto samples = edge.Curve.SamplePolyline(WorldUnits::FromMeters(0.03f), WorldUnits::FromMeters(1.5f));
                    for (size_t i = 1; i < samples.size(); ++i)
                        m_Renderer2D->DrawXRayLine(m_Renderer->ToRenderSpace(samples[i - 1].Frame.Position),
                                                   m_Renderer->ToRenderSpace(samples[i].Frame.Position), col);

                    if (edge.Direction != SplineEdgeDirection::Bidirectional && edge.Length > 1e-3)
                    {
                        const SplineFrame mid = edge.Curve.EvaluateFrame(edge.Length * 0.5);
                        const glm::vec3 tip = m_Renderer->ToRenderSpace(mid.Position);
                        const glm::vec3 dir = (edge.Direction == SplineEdgeDirection::ForwardOnly) ? mid.Forward : -mid.Forward;
                        const glm::vec3 wingL = tip - dir * arrowSize + mid.Right * (arrowSize * 0.5f);
                        const glm::vec3 wingR = tip - dir * arrowSize - mid.Right * (arrowSize * 0.5f);
                        m_Renderer2D->DrawXRayLine(tip, wingL, col);
                        m_Renderer2D->DrawXRayLine(tip, wingR, col);
                    }

                    // Visualize active occupancy intervals as glowing orange-gold parallel rails
                    if (sg.Occupancy)
                    {
                        if (const auto* intervals = sg.Occupancy->GetEdgeIntervals(edge.Id))
                        {
                            const glm::vec4 occCol(1.0f, 0.45f, 0.1f, 0.95f);
                            for (const auto& iv : *intervals)
                            {
                                const int steps = std::clamp(static_cast<int>(std::ceil((iv.End - iv.Start) / WorldUnits::FromMeters(0.5f))), 2, 16);
                                for (int s = 0; s < steps; ++s)
                                {
                                    const double d0 = glm::mix(iv.Start, iv.End, static_cast<double>(s) / steps);
                                    const double d1 = glm::mix(iv.Start, iv.End, static_cast<double>(s + 1) / steps);
                                    const SplineFrame f0 = edge.Curve.EvaluateFrame(d0);
                                    const SplineFrame f1 = edge.Curve.EvaluateFrame(d1);
                                    const glm::vec3 a = m_Renderer->ToRenderSpace(f0.Position) + f0.Up * occOffset;
                                    const glm::vec3 b = m_Renderer->ToRenderSpace(f1.Position) + f1.Up * occOffset;
                                    m_Renderer2D->DrawXRayLine(a + f0.Right * occOffset, b + f1.Right * occOffset, occCol);
                                    m_Renderer2D->DrawXRayLine(a - f0.Right * occOffset, b - f1.Right * occOffset, occCol);
                                }
                            }
                        }
                    }
                });

                // Visualize allowed transitions at the selected junction node as green arcs
                const auto selNodeId = SplineEditTool::Get().SelectedGraphNode;
                if (isSelected && selNodeId.IsValid())
                {
                    if (const SplineGraphNode* node = sg.Graph->GetNode(selNodeId))
                    {
                        const double arcDist = WorldUnits::FromMeters(0.6f);
                        const glm::vec4 allowCol(0.2f, 0.95f, 0.45f, 0.9f);
                        const glm::vec4 banCol(0.95f, 0.25f, 0.25f, 0.5f);
                        for (const SplineGraphTransition& tr : node->Transitions)
                        {
                            const SplineGraphEdge* eFrom = sg.Graph->GetEdge(tr.FromEdge);
                            const SplineGraphEdge* eTo = sg.Graph->GetEdge(tr.ToEdge);
                            if (!eFrom || !eTo)
                                continue;
                            const double dFrom = (eFrom->NodeB == selNodeId) ? std::max(0.0, eFrom->Length - arcDist) : std::min(eFrom->Length, arcDist);
                            const double dTo   = (eTo->NodeA == selNodeId)   ? std::min(eTo->Length, arcDist)         : std::max(0.0, eTo->Length - arcDist);
                            const glm::vec3 pFrom = m_Renderer->ToRenderSpace(eFrom->Curve.EvaluatePosition(dFrom));
                            const glm::vec3 pMid  = m_Renderer->ToRenderSpace(node->Position) + glm::vec3(0.0f, WorldUnits::FromMeters(0.15f), 0.0f);
                            const glm::vec3 pTo   = m_Renderer->ToRenderSpace(eTo->Curve.EvaluatePosition(dTo));
                            const glm::vec4 tc = tr.Allowed ? allowCol : banCol;
                            m_Renderer2D->DrawXRayLine(pFrom, pMid, tc);
                            m_Renderer2D->DrawXRayLine(pMid, pTo, tc);
                        }
                    }
                }

                const glm::vec4 juncColor(0.95f, 0.95f, 1.0f, 0.95f);
                sg.Graph->ForEachNode([&](const SplineGraphNode& node)
                {
                    const glm::vec3 p = m_Renderer->ToRenderSpace(node.Position);
                    m_Renderer2D->DrawXRayLine(p - glm::vec3(nodeSize, 0.0f, 0.0f), p + glm::vec3(nodeSize, 0.0f, 0.0f), juncColor);
                    m_Renderer2D->DrawXRayLine(p - glm::vec3(0.0f, nodeSize, 0.0f), p + glm::vec3(0.0f, nodeSize, 0.0f), juncColor);
                    m_Renderer2D->DrawXRayLine(p - glm::vec3(0.0f, 0.0f, nodeSize), p + glm::vec3(0.0f, 0.0f, nodeSize), juncColor);
                });
            }
            } // ShowSplines

            // SplineCollider2DComponent chain wireframe when selected.
            if (selected && selected.HasComponent<SplineCollider2DComponent>() && selected.HasComponent<WorldTransformComponent>() &&
                m_ActiveScene->IsShownInEditor(selected))
            {
                const auto& sc2d = selected.GetComponent<SplineCollider2DComponent>();
                Entity splineEnt;
                if (sc2d.SplineEntity != 0)
                    splineEnt = m_ActiveScene->GetEntityByUUID(sc2d.SplineEntity);
                else if (selected.HasComponent<SplineComponent>())
                    splineEnt = selected;
                else if (selected.HasComponent<RelationshipComponent>())
                    splineEnt = m_ActiveScene->GetEntityByUUID(selected.GetComponent<RelationshipComponent>().Parent);

                if (splineEnt && splineEnt.HasComponent<SplineComponent>())
                {
                    auto& splineComp = splineEnt.GetComponent<SplineComponent>();
                    splineComp.SyncCurveSettings();
                    const bool isLoop = sc2d.IsLoop || splineComp.Curve.IsClosed();
                    const auto& tc = selected.GetComponent<TransformComponent>();
                    const std::vector<glm::vec2> pts = SplineMeshBuilder::BuildCollider2DPoints(
                        splineComp.Curve, sc2d.MaxError, sc2d.MaxSegmentLength, glm::vec2(tc.Scale.x, tc.Scale.y), isLoop);
                    const bool useXZ = (splineComp.Curve.GetDimension() == SplineDimension::PlaneXZ);
                    const glm::dmat4 worldMat = selected.GetComponent<WorldTransformComponent>().WorldMatrix;
                    const glm::vec4 colColor(0.25f, 0.95f, 0.45f, 1.0f);
                    auto toRenderPt = [&](const glm::vec2& p) -> glm::vec3
                    {
                        const glm::dvec3 local = useXZ
                            ? glm::dvec3(p.x / std::max(std::abs(tc.Scale.x), 1e-4f), 0.0, p.y / std::max(std::abs(tc.Scale.y), 1e-4f))
                            : glm::dvec3(p.x / std::max(std::abs(tc.Scale.x), 1e-4f), p.y / std::max(std::abs(tc.Scale.y), 1e-4f), 0.0);
                        return m_Renderer->ToRenderSpace(glm::dvec3(worldMat * glm::dvec4(local, 1.0)));
                    };
                    for (size_t i = 1; i < pts.size(); ++i)
                        m_Renderer2D->DrawXRayLine(toRenderPt(pts[i - 1]), toRenderPt(pts[i]), colColor);
                    if (isLoop && pts.size() >= 3)
                        m_Renderer2D->DrawXRayLine(toRenderPt(pts.back()), toRenderPt(pts.front()), colColor);
                }
            }

            // Navigation Mesh viewport debug overlay (UE5/Unity style: per-area colored depth-tested mesh + bright contours,
            // smooth parabolic NavLink arcs, dynamic obstacle wireframes, and live NavAgent footprint + velocity + target).
            if (m_ViewportTools.ShowNavMesh)
            {
                bool showNavDebug = false;
                auto drawWireBox = [&](const glm::dmat4& worldMat, const glm::dvec3& halfExt, const glm::vec4& color)
                {
                    glm::vec3 c[8];
                    int k = 0;
                    for (int sx = -1; sx <= 1; sx += 2)
                        for (int sy = -1; sy <= 1; sy += 2)
                            for (int sz = -1; sz <= 1; sz += 2)
                                c[k++] = m_Renderer->ToRenderSpace(glm::dvec3(worldMat * glm::dvec4(sx * halfExt.x, sy * halfExt.y, sz * halfExt.z, 1.0)));
                    for (int i = 0; i < 8; ++i)
                        for (int bit = 1; bit < 8; bit <<= 1)
                            if (!(i & bit))
                                m_Renderer2D->DrawXRayLine(c[i], c[i | bit], color);
                };

                auto areaColor = [](NavAreaId area) -> glm::vec4
                {
                    if (area == kNavAreaWalkable)
                        return { 0.12f, 0.88f, 0.38f, 0.72f }; // UE5 emerald green
                    if (area == kNavAreaNull)
                        return { 0.95f, 0.22f, 0.22f, 0.85f };
                    const float h = std::fmod(static_cast<float>(area) * 0.6180339f, 1.0f);
                    return { 0.25f + 0.65f * std::abs(std::sin(h * 6.2831f)),
                             0.35f + 0.55f * std::abs(std::sin((h + 0.33f) * 6.2831f)),
                             0.35f + 0.55f * std::abs(std::sin((h + 0.66f) * 6.2831f)), 0.78f };
                };

                auto navBoundsView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, NavBoundsComponent>();
                for (auto e : navBoundsView)
                {
                    if (!m_ActiveScene->IsShownInEditor(e))
                        continue;
                    const auto& nb = navBoundsView.get<NavBoundsComponent>(e);
                    if (nb.ShowDebug)
                        showNavDebug = true;
                    if (selected && static_cast<entt::entity>(selected) == e)
                    {
                        const auto& wtc = navBoundsView.get<WorldTransformComponent>(e);
                        drawWireBox(wtc.WorldMatrix, glm::dvec3(nb.HalfExtents), { 0.2f, 0.85f, 1.0f, 0.9f });
                    }
                }

                if (showNavDebug)
                {
                    if (const auto navWorld = m_ActiveScene->GetNavWorld(); navWorld && navWorld->IsBaked(0))
                    {
                        static const NavWorld* s_CachedNavPtr = nullptr;
                        static uint64_t s_CachedNavRev = 0;
                        static NavDebugMesh s_CachedNavDebug;
                        const uint64_t rev = navWorld->GetRevision();
                        if (s_CachedNavPtr != navWorld.get() || s_CachedNavRev != rev)
                        {
                            s_CachedNavPtr = navWorld.get();
                            s_CachedNavRev = rev;
                            s_CachedNavDebug = navWorld->BuildDebugMesh(0);
                        }

                        const glm::vec4 borderCol(0.32f, 1.0f, 0.68f, 0.95f);
                        const glm::dvec3 lift = (navWorld->GetSpaceMode() == NavSpaceMode::PlaneXY)
                            ? glm::dvec3(0.0, 0.0, WorldUnits::FromMeters(0.02f))
                            : glm::dvec3(0.0, WorldUnits::FromMeters(0.04f), 0.0);

                        for (size_t i = 0; i + 2 < s_CachedNavDebug.Indices.size(); i += 3)
                        {
                            const size_t triIdx = i / 3;
                            const NavAreaId area = (triIdx < s_CachedNavDebug.TriangleAreas.size()) ? s_CachedNavDebug.TriangleAreas[triIdx] : kNavAreaWalkable;
                            const glm::vec4 col = areaColor(area);
                            const glm::vec3 a = m_Renderer->ToRenderSpace(s_CachedNavDebug.Vertices[s_CachedNavDebug.Indices[i + 0]] + lift);
                            const glm::vec3 b = m_Renderer->ToRenderSpace(s_CachedNavDebug.Vertices[s_CachedNavDebug.Indices[i + 1]] + lift);
                            const glm::vec3 c = m_Renderer->ToRenderSpace(s_CachedNavDebug.Vertices[s_CachedNavDebug.Indices[i + 2]] + lift);
                            m_Renderer2D->DrawThinLine(a, b, col);
                            m_Renderer2D->DrawThinLine(b, c, col);
                            m_Renderer2D->DrawThinLine(c, a, col);
                        }
                        for (size_t i = 0; i + 1 < s_CachedNavDebug.BoundaryEdges.size(); i += 2)
                        {
                            m_Renderer2D->DrawXRayLine(
                                m_Renderer->ToRenderSpace(s_CachedNavDebug.BoundaryEdges[i] + lift),
                                m_Renderer->ToRenderSpace(s_CachedNavDebug.BoundaryEdges[i + 1] + lift),
                                borderCol);
                        }
                    }
                }

                // NavLinkComponent smooth 12-segment parabolic arcs + arrowheads
                auto navLinks = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, NavLinkComponent>();
                for (auto e : navLinks)
                {
                    if (!m_ActiveScene->IsShownInEditor(e))
                        continue;
                    const auto& wtc = navLinks.get<WorldTransformComponent>(e);
                    const auto& link = navLinks.get<NavLinkComponent>(e);
                    const glm::dvec3 p0 = glm::dvec3(wtc.WorldMatrix * glm::dvec4(link.StartOffset, 1.0));
                    const glm::dvec3 p1 = glm::dvec3(wtc.WorldMatrix * glm::dvec4(link.EndOffset, 1.0));
                    const double archHeight = std::max<double>(WorldUnits::FromMeters(0.5f), glm::length(p1 - p0) * 0.22);
                    const glm::vec4 linkCol(1.0f, 0.85f, 0.18f, 0.95f);
                    constexpr int kArcSteps = 12;
                    for (int s = 0; s < kArcSteps; ++s)
                    {
                        const double t0 = static_cast<double>(s) / kArcSteps;
                        const double t1 = static_cast<double>(s + 1) / kArcSteps;
                        const glm::dvec3 a = glm::mix(p0, p1, t0) + glm::dvec3(0.0, 4.0 * archHeight * t0 * (1.0 - t0), 0.0);
                        const glm::dvec3 b = glm::mix(p0, p1, t1) + glm::dvec3(0.0, 4.0 * archHeight * t1 * (1.0 - t1), 0.0);
                        m_Renderer2D->DrawXRayLine(m_Renderer->ToRenderSpace(a), m_Renderer->ToRenderSpace(b), linkCol);
                    }
                }

                // Live NavAgentComponent footprint ring, height, velocity vector & target beacon
                auto navAgents = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, NavAgentComponent>();
                for (auto e : navAgents)
                {
                    if (!m_ActiveScene->IsShownInEditor(e))
                        continue;
                    const auto& wtc = navAgents.get<WorldTransformComponent>(e);
                    const auto& ag = navAgents.get<NavAgentComponent>(e);
                    const bool isSel = selected && static_cast<entt::entity>(selected) == e;
                    if (!showNavDebug && !isSel)
                        continue;

                    const glm::vec3 base = m_Renderer->ToRenderSpace(glm::dvec3(wtc.WorldMatrix[3]));
                    const float rad = WorldUnits::FromMeters(ag.RadiusMeters);
                    const float h = WorldUnits::FromMeters(ag.HeightMeters);
                    const glm::vec4 ringCol = isSel ? glm::vec4(0.35f, 0.95f, 1.0f, 0.95f) : glm::vec4(0.25f, 0.8f, 0.95f, 0.7f);
                    constexpr int kRingSegs = 20;
                    for (int s = 0; s < kRingSegs; ++s)
                    {
                        const float a0 = glm::two_pi<float>() * s / kRingSegs;
                        const float a1 = glm::two_pi<float>() * (s + 1) / kRingSegs;
                        const glm::vec3 p0 = base + glm::vec3(std::cos(a0) * rad, 0.0f, std::sin(a0) * rad);
                        const glm::vec3 p1 = base + glm::vec3(std::cos(a1) * rad, 0.0f, std::sin(a1) * rad);
                        m_Renderer2D->DrawXRayLine(p0, p1, ringCol);
                    }
                    m_Renderer2D->DrawXRayLine(base, base + glm::vec3(0.0f, h, 0.0f), ringCol);
                    if (glm::length(ag.DesiredVelocity) > 1.0f)
                        m_Renderer2D->DrawXRayLine(base + glm::vec3(0.0f, h * 0.5f, 0.0f),
                                                   base + glm::vec3(0.0f, h * 0.5f, 0.0f) + ag.DesiredVelocity * 0.35f,
                                                   { 0.2f, 1.0f, 0.35f, 1.0f });
                    if (ag.HasDestination)
                    {
                        const glm::vec3 dst = m_Renderer->ToRenderSpace(ag.Destination);
                        const float pin = WorldUnits::FromMeters(0.25f);
                        const glm::vec4 dstCol(0.2f, 0.95f, 1.0f, 0.95f);
                        m_Renderer2D->DrawXRayLine(base, dst, { 0.2f, 0.95f, 1.0f, 0.45f });
                        m_Renderer2D->DrawXRayLine(dst, dst + glm::vec3(0.0f, pin * 3.0f, 0.0f), dstCol);
                        m_Renderer2D->DrawXRayLine(dst - glm::vec3(pin, 0, 0), dst + glm::vec3(pin, 0, 0), dstCol);
                        m_Renderer2D->DrawXRayLine(dst - glm::vec3(0, 0, pin), dst + glm::vec3(0, 0, pin), dstCol);
                    }
                }

                // Selected NavModifierComponent / NavObstacleComponent bounds
                if (selected && selected.HasComponent<WorldTransformComponent>() && m_ActiveScene->IsShownInEditor(selected))
                {
                    const auto& wtc = selected.GetComponent<WorldTransformComponent>();
                    if (selected.HasComponent<NavModifierComponent>())
                    {
                        const auto& mod = selected.GetComponent<NavModifierComponent>();
                        const glm::vec4 col = (mod.AreaId == kNavAreaNull) ? glm::vec4(0.95f, 0.25f, 0.25f, 0.9f) : glm::vec4(0.35f, 0.9f, 0.45f, 0.9f);
                        drawWireBox(wtc.WorldMatrix, glm::dvec3(mod.HalfExtents), col);
                    }
                    if (selected.HasComponent<NavObstacleComponent>())
                    {
                        const auto& ob = selected.GetComponent<NavObstacleComponent>();
                        const glm::dvec3 ext = (ob.Shape == NavObstacleComponent::ShapeKind::Cylinder)
                            ? glm::dvec3(ob.Radius, ob.Height * 0.5f, ob.Radius)
                            : glm::dvec3(ob.HalfExtents);
                        drawWireBox(wtc.WorldMatrix, ext, { 1.0f, 0.55f, 0.15f, 0.95f });
                    }
                }
            } // ShowNavMesh

            if (selected && selected.HasComponent<AudioSourceComponent>() && selected.HasComponent<WorldTransformComponent>() &&
                selected.GetComponent<AudioSourceComponent>().Spatial && m_ActiveScene->IsShownInEditor(selected))
            {
                const auto& source = selected.GetComponent<AudioSourceComponent>();
                const glm::vec3 centre = glm::vec3(m_Renderer->ToRenderSpace(selected.GetComponent<WorldTransformComponent>().WorldMatrix)[3]);
                auto sphere = [&](float meters, const glm::vec4& colour)
                {
                    const float radius = WorldUnits::FromMeters(meters);
                    constexpr int Segments = 48;
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        const int a = (axis + 1) % 3, b = (axis + 2) % 3;
                        for (int i = 0; i < Segments; ++i)
                        {
                            const float t0 = glm::two_pi<float>() * static_cast<float>(i) / Segments;
                            const float t1 = glm::two_pi<float>() * static_cast<float>(i + 1) / Segments;
                            glm::vec3 p0 = centre, p1 = centre;
                            p0[a] += std::cos(t0) * radius; p0[b] += std::sin(t0) * radius;
                            p1[a] += std::cos(t1) * radius; p1[b] += std::sin(t1) * radius;
                            m_Renderer2D->DrawXRayLine(p0, p1, colour);
                        }
                    }
                };
                sphere(source.Spatialization.MinDistance, NoxUI::ThemeColor("AudioMinDistance", { 0.55f, 0.85f, 1.0f, 0.9f }));
                sphere(source.Spatialization.MaxDistance, NoxUI::ThemeColor("AudioMaxDistance", { 0.2f, 0.4f, 1.0f, 0.7f }));
            }

            constexpr glm::vec4 kVolumeColor(1.0f, 0.55f, 0.1f, 0.9f);
            constexpr glm::vec4 kAudioVolumeColor(0.3f, 0.6f, 1.0f, 0.9f);
            constexpr int edges[12][2] = { {0,1},{2,3},{4,5},{6,7}, {0,2},{1,3},{4,6},{5,7}, {0,4},{1,5},{2,6},{3,7} };
            auto drawBox = [&](const WorldTransformComponent& wtc, const glm::vec3& halfExtents, const glm::vec4& color)
            {
                glm::vec3 corners[8];
                for (int i = 0; i < 8; ++i)
                {
                    const glm::vec3 sign((i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f);
                    corners[i] = glm::vec3(m_Renderer->ToRenderSpace(wtc.WorldMatrix) * glm::vec4(sign * halfExtents, 1.0f));
                }
                for (const auto& edge : edges)
                    m_Renderer2D->DrawXRayLine(corners[edge[0]], corners[edge[1]], color);
            };
            auto streamView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, LevelStreamingVolumeComponent>();
            for (auto entity : streamView)
            {
                if (!m_ActiveScene->IsShownInEditor(entity))
                    continue;
                auto [wtc, volume] = streamView.get<WorldTransformComponent, LevelStreamingVolumeComponent>(entity);
                drawBox(wtc, volume.HalfExtents, kVolumeColor);
            }
            constexpr glm::vec4 kPostProcessVolumeColor(0.75f, 0.45f, 1.0f, 0.9f);
            auto postView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, PostProcessVolumeComponent>();
            for (auto entity : postView)
            {
                if (!m_ActiveScene->IsShownInEditor(entity))
                    continue;
                auto [wtc, volume] = postView.get<WorldTransformComponent, PostProcessVolumeComponent>(entity);
                if (!volume.Unbound)
                    drawBox(wtc, volume.HalfExtents, kPostProcessVolumeColor);
            }
            auto audioView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, AudioVolumeComponent>();
            for (auto entity : audioView)
            {
                if (!m_ActiveScene->IsShownInEditor(entity))
                    continue;
                auto [wtc, volume] = audioView.get<WorldTransformComponent, AudioVolumeComponent>(entity);
                drawBox(wtc, volume.HalfExtents, kAudioVolumeColor);
            }
            constexpr glm::vec4 kProbeVolumeColor(0.35f, 0.9f, 0.55f, 0.9f);
            auto probeView = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, AcousticProbeVolumeComponent>();
            for (auto entity : probeView)
            {
                if (!m_ActiveScene->IsShownInEditor(entity))
                    continue;
                auto [wtc, volume] = probeView.get<WorldTransformComponent, AcousticProbeVolumeComponent>(entity);
                drawBox(wtc, volume.HalfExtents, kProbeVolumeColor);
                if (selected != Entity(entity, m_ActiveScene.get()) || volume.BakedData == 0 || AssetManager::RequestAsset(volume.BakedData) != AssetState::Ready)
                    continue;
                const Ref<AcousticData> data = AssetManager::GetAsset<AcousticData>(volume.BakedData);
                const float arm = WorldUnits::FromMeters(0.15f);
                for (const glm::vec3& probe : data->ProbePositions)
                {
                    const glm::vec3 p = glm::vec3(m_Renderer->ToRenderSpace(data->Origin + glm::dvec3(probe)));
                    m_Renderer2D->DrawXRayLine(p - glm::vec3(arm, 0, 0), p + glm::vec3(arm, 0, 0), kProbeVolumeColor);
                    m_Renderer2D->DrawXRayLine(p - glm::vec3(0, arm, 0), p + glm::vec3(0, arm, 0), kProbeVolumeColor);
                    m_Renderer2D->DrawXRayLine(p - glm::vec3(0, 0, arm), p + glm::vec3(0, 0, arm), kProbeVolumeColor);
                }
            }
        }

        // A world's loaded cells: the content bounds of each, in green (World Partition window open, Show in Viewport).
        if (m_WorldPartitionPanel.GetRoot() && m_WorldPartitionPanel.ShowCellsInViewport() && m_ActiveScene && m_ActiveScene->IsWorldPartitioned())
        {
            UILayer* ui = Application::Get().GetUILayer();
            if (ui && ui->GetDockSpaceRef() && ui->GetDockSpaceRef()->HasPanel("World Partition"))
            {
                constexpr glm::vec4 kCellColor(0.3f, 0.85f, 0.45f, 0.8f);
                constexpr int edges[12][2] = { {0,1},{2,3},{4,5},{6,7}, {0,2},{1,3},{4,6},{5,7}, {0,4},{1,5},{2,6},{3,7} };
                const WorldPartition& world = m_ActiveScene->GetWorldPartition();
                for (const WorldCellCoord& cell : m_ActiveScene->GetLoadedWorldCells(false))
                {
                    const auto info = world.Cells.find(cell);
                    if (info == world.Cells.end())
                        continue;
                    glm::vec3 corners[8];
                    for (int i = 0; i < 8; ++i)
                        corners[i] = m_Renderer->ToRenderSpace(glm::dvec3((i & 1) ? info->second.BoundsMax.x : info->second.BoundsMin.x,
                                                                          (i & 2) ? info->second.BoundsMax.y : info->second.BoundsMin.y,
                                                                          (i & 4) ? info->second.BoundsMax.z : info->second.BoundsMin.z));
                    for (const auto& edge : edges)
                        m_Renderer2D->DrawXRayLine(corners[edge[0]], corners[edge[1]], kCellColor);
                }
            }
        }

        if (m_ViewportTools.ShowPhysicsColliders)
        {
            {
                auto view = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, BoxCollider2DComponent>();
                for (auto entity : view)
                {
                    auto [wtc, bc2d] = view.get<WorldTransformComponent, BoxCollider2DComponent>(entity);
                    glm::mat4 transform = m_Renderer->ToRenderSpace(wtc.WorldMatrix) *
                                          glm::translate(glm::mat4(1.0f), glm::vec3(bc2d.Offset, 0.001f)) *
                                          glm::scale(glm::mat4(1.0f), glm::vec3(bc2d.Size * 2.0f, 1.0f));
                    m_Renderer2D->DrawRect(transform, glm::vec4(0, 1, 0, 1));
                }
            }
            {
                auto view = m_ActiveScene->GetAllEntitiesWith<WorldTransformComponent, CircleCollider2DComponent>();
                for (auto entity : view)
                {
                    auto [wtc, cc2d] = view.get<WorldTransformComponent, CircleCollider2DComponent>(entity);
                    glm::mat4 transform = m_Renderer->ToRenderSpace(wtc.WorldMatrix) *
                                          glm::translate(glm::mat4(1.0f), glm::vec3(cc2d.Offset, 0.001f)) *
                                          glm::scale(glm::mat4(1.0f), glm::vec3(cc2d.Radius * 2.0f));
                    m_Renderer2D->DrawCircle(transform, glm::vec4(0, 1, 0, 1), 0.01f);
                }
            }
            DrawPhysicsColliders3D();
        }

        m_Renderer->EndScene();
    }

    void EditorLayer::ParkDocument()
    {
        m_AssetEditors.EndPreviews();
        m_AssetEditors.SetActiveWorkspaceTab(0);
        if (m_EditorScene)
        {
            m_HistoryCheckRequested = true;
            UpdateHistory();
            if (m_PrefabMode.Active || !m_EditorScenePath.empty() || m_SceneDirty || m_KeepUntitled)
            {
                auto& d = m_Parked.emplace_back();
                d.Id = m_DocumentId;
                d.World = m_EditorScene;
                d.Path = m_EditorScenePath;
                d.History = std::move(m_History);
                d.Camera = m_EditorCamera;
                d.Prefab = std::move(m_PrefabMode);
                d.Dirty = m_SceneDirty;
                d.CleanPending = m_SceneCleanPending;
                d.Position = m_HistoryPositionSeen;
                for (auto entity : m_Selection.GetEntities())
                    if (entity) d.Selected.push_back(entity.GetUUID());
            }
        }
        m_Selection.Clear();
        m_KeepUntitled = false;
        m_DocumentId = m_NextDocumentId++;
        m_History = {};
        m_PrefabMode = {};
        m_SceneDirty = false;
        m_SceneCleanPending = true;
        m_HistoryPositionSeen = 0;
    }

    void EditorLayer::ActivateDocument(uint64_t id, bool keep)
    {
        if (m_SavingAs || m_HLODBuild || m_SceneLoad) return;
        if (id == m_DocumentId)
        {
            m_AssetEditors.SetActiveWorkspaceTab(0);
            RefreshDocumentTabs();
            return;
        }
        auto it = std::find_if(m_Parked.begin(), m_Parked.end(), [id](const auto& d) { return d.Id == id; });
        if (it == m_Parked.end()) return;
        if (m_SceneState != SceneState::Edit) OnSceneStop();
        m_AssetEditors.SetActiveWorkspaceTab(0);
        auto d = std::move(*it);
        m_Parked.erase(it);
        SaveEditorCameras();
        if (keep)
            ParkDocument();
        else
        {
            m_AssetEditors.EndPreviews();
            m_AssetEditors.SetActiveWorkspaceTab(0);
            m_Selection.Clear();
        }
        m_HoveredEntity = {};
        m_DocumentId = d.Id;
        m_KeepUntitled = true;
        m_EditorScene = m_ActiveScene = d.World;
        m_EditorScenePath = d.Path;
        m_EditorCamera = d.Camera;
        UpdateView2D(true);
        m_History = std::move(d.History);
        m_PrefabMode = std::move(d.Prefab);
        m_SceneDirty = d.Dirty;
        m_SceneCleanPending = d.CleanPending;
        m_HistoryPositionSeen = d.Position;
        SetSceneContext(m_ActiveScene);
        std::vector<Entity> selected;
        for (auto uuid : d.Selected)
            if (Entity entity = d.World->GetEntityByUUID(uuid)) selected.push_back(entity);
        m_Selection.Set(selected);
        m_EditorSceneReferencesValid = false;
        m_UnloadUnusedAssetsRequested = true;
        RefreshDocumentTabs();
        RefreshToolBar();
    }

    void EditorLayer::CloseDocument(uint64_t id)
    {
        if (m_SavingAs || m_HLODBuild || m_SceneLoad || m_SceneState != SceneState::Edit) return;
        if (id != m_DocumentId)
        {
            auto it = std::find_if(m_Parked.begin(), m_Parked.end(), [id](const auto& d) { return d.Id == id; });
            if (it == m_Parked.end()) return;
            if (!it->Dirty)
            {
                m_Parked.erase(it);
                m_UnloadUnusedAssetsRequested = true;
                RefreshDocumentTabs();
                return;
            }
        }
        ActivateDocument(id);
        if (id != m_DocumentId) return;
        m_AssetEditors.EndPreviews();
        m_HistoryCheckRequested = true;
        UpdateHistory();
        auto close = [this, id]() {
            if (id != m_DocumentId) return;
            if (!m_Parked.empty())
                ActivateDocument(m_Parked.back().Id, false);
            else
            {
                m_EditorScene = nullptr;
                m_PrefabMode = {};
                NewScene();
            }
        };
        if (!m_SceneDirty) return close();
        const std::string name = m_PrefabMode.Active ? m_PrefabMode.Name : m_EditorScenePath.empty() ? "Untitled" : m_EditorScenePath.stem().string();
        ShowSaveChangesDialog("Save changes to " + name + " before closing?",
            [this, close]() { SaveScene([close](bool saved) { if (saved) close(); }); }, close);
    }

    void EditorLayer::SaveDirtyDocuments(std::function<void()> done)
    {
        if (!m_SceneDirty)
        {
            for (const auto& d : m_Parked)
                if (d.Dirty)
                {
                    const auto id = d.Id;
                    ActivateDocument(id);
                    if (m_DocumentId != id) return;
                    break;
                }
        }
        if (!m_SceneDirty) return done();
        SaveScene([this, done](bool ok) { if (ok) SaveDirtyDocuments(done); });
    }

    void EditorLayer::SelectItem(DocumentItem item)
    {
        if (item.Id) ActivateDocument(item.Id);
        else m_AssetEditors.SetActiveWorkspaceTab(item.Asset);
    }

    namespace
    {
        class DocumentStrip final : public NoxUI::UIElement
        {
        public:
            NoxUI::UIVec2 ComputeDesiredSize() override
            {
                if (!GetChildren().empty()) GetChildren().front()->Measure();
                return {0.f, 36.f};
            }
            float Offset = 0;
            int Reveal = -1;
            int Active = -1;
            float LastWidth = 0;
            bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
            {
                Offset -= (e.ScrollDelta.x + e.ScrollDelta.y) * 72;
                InvalidateCaches();
                return true;
            }
            void ArrangeChildren(const NoxUI::UIRect& r) override
            {
                if (GetChildren().empty()) return;
                if (Reveal >= 0) Active = Reveal;
                if (LastWidth != r.Width())
                {
                    LastWidth = r.Width();
                    Reveal = Active;
                }
                const auto& row = GetChildren().front();
                const float width = row->GetDesiredSize().x;
                float x = 0;
                for (int i = 0; i < int(row->GetChildren().size()); ++i)
                {
                    float w = row->GetChildren()[i]->GetDesiredSize().x;
                    if (i == Reveal)
                        Offset = std::clamp(Offset, x + std::min(w, r.Width()) - r.Width(), x);
                    x += w;
                }
                Reveal = -1;
                Offset = std::clamp(Offset, 0.f, std::max(0.f, width - r.Width()));
                row->Arrange({{r.Min.x - Offset, r.Min.y}, {r.Min.x - Offset + width, r.Max.y}});
            }
        };
    }

    void EditorLayer::ShowDocuments()
    {
        if (!m_TabPicker || !Application::Get().GetUILayer()) return;
        auto& context = Application::Get().GetUILayer()->GetContext();
        auto input = NoxUI::MakeUI<NoxUI::UITextInput>("", "Search open documents");
        auto list = NoxUI::MakeUI<NoxUI::UIScrollView>();
        auto panel = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 8.f);
        panel->WidthMode = panel->HeightMode = NoxUI::UISizeMode::Fixed;
        panel->FixedSize = {350.f, std::min(550.f, 72.f + 38.f * m_Items.size())};
        panel->Padding = NoxUI::UIThickness::All(12.f);
        panel->StyleClass = "DocTab.onpanel";
        panel->DrawBackground = true;
        input->WidthMode = list->WidthMode = list->HeightMode = NoxUI::UISizeMode::Fill;
        panel->AddChild(input);
        panel->AddChild(list);
        auto pick = [this, &context](DocumentItem item) { context.ClearOverlay(); SelectItem(item); };
        auto first = std::make_shared<DocumentItem>();
        input->OnChanged = [this, list, pick, first](std::string query)
        {
            list->ClearChildren();
            list->ScrollOffsetY = 0;
            *first = {};
            auto lower = [](unsigned char ch) { return char(std::tolower(ch)); };
            std::transform(query.begin(), query.end(), query.begin(), lower);
            for (auto item : m_Items)
            {
                auto name = item.Label + "   " + item.Type;
                auto test = name;
                std::transform(test.begin(), test.end(), test.begin(), lower);
                if (test.find(query) == std::string::npos) continue;
                if (first->Key.empty()) *first = item;
                auto button = NoxUI::MakeUI<NoxUI::UIButton>(name + (item.Dirty ? " *" : ""), [pick, item]() { pick(item); });
                button->Icon = item.Icon;
                button->DrawBackground = false;
                button->HeightMode = NoxUI::UISizeMode::Fixed;
                button->FixedSize.y = 34.f;
                button->Tooltip = name;
                button->WidthMode = NoxUI::UISizeMode::Fill;
                list->AddChild(button);
            }
        };
        input->OnSubmit = [pick, first](const auto&) { if (!first->Key.empty()) pick(*first); };
        input->OnChanged("");
        NoxUI::UIPopup::Show(context, m_TabPicker->GetBounds(), panel, true);
        context.SetFocus(input.get());
    }

    void EditorLayer::SaveWorkspace()
    {
        if (!m_WorkspaceWritable || m_WorkspacePending || !m_Reopen.empty() || !m_LayoutBuilt || LayoutDirectory().empty()) return;
        const auto path = LayoutDirectory() / "Workspace.txt";
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        auto temp = path;
        temp += ".tmp";
        std::ofstream out(temp);
        auto manager = Project::GetActive()->GetEditorAssetManager();
        const auto ui = m_AssetEditors.GetActiveWorkspaceTab();
        std::vector<uint64_t> ids;
        uint64_t active = 0;
        for (const auto& item : m_Items)
        {
            AssetHandle handle = item.Asset;
            if (item.Id && !handle)
            {
                if (item.Id == m_DocumentId) handle = EditorSceneHandle();
                else for (const auto& d : m_Parked)
                    if (d.Id == item.Id && !d.Path.empty())
                        handle = manager->FindHandleByPath(d.Path, AssetType::Scene);
            }
            if (!handle) continue;
            if (ui ? handle == ui : item.Id == m_DocumentId) active = handle;
            ids.push_back(handle);
        }
        out << "NoxWorkspace1 " << m_RestorePolicy << ' ' << active << ' ' << ids.size();
        for (auto id : ids) out << ' ' << id;
        out.close();
        if (out) std::filesystem::rename(temp, path, ec);
        if (!out || ec) NOX_CORE_WARN("Could not save workspace: {}", path.string());
    }

    void EditorLayer::RestoreWorkspace()
    {
        m_WorkspacePending = false;
        const auto path = LayoutDirectory() / "Workspace.txt";
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) && !ec) return;
        std::ifstream in(path);
        std::string version;
        int policy;
        uint64_t active, count;
        auto invalid = [&]() {
            m_WorkspaceWritable = false;
            Notify(NoxUI::UINotificationSeverity::Warning, "Workspace not restored", "Unreadable Workspace.txt was preserved.");
        };
        if (!(in >> version >> policy >> active >> count) || version != "NoxWorkspace1" || policy < 0 || policy > 2 || count > 10000)
            return invalid();
        std::vector<AssetHandle> ids;
        for (uint64_t i = 0; i < count; ++i)
        {
            uint64_t id;
            if (!(in >> id) || !id) return invalid();
            if (AssetManager::IsAssetHandleValid(id)) ids.emplace_back(id);
            else Notify(NoxUI::UINotificationSeverity::Warning, "Document missing", "An asset from the previous workspace is unavailable.");
        }
        if (!(in >> std::ws).eof()) return invalid();
        m_RestorePolicy = policy;
        if (ids.empty() || policy == 2 || (ids.size() == 1 && ids.front() == EditorSceneHandle())) return;
        auto restore = [this, ids, active]() {
            m_ReopenIndex = 0;
            m_Reopen = ids;
            m_Resume = active;
        };
        if (policy == 1) return restore();
        NoxUI::UIModal::ShowCustom(Application::Get().GetUILayer()->GetContext(), "Restore previous workspace?",
            NoxUI::MakeUI<NoxUI::UILabel>("Reopen " + std::to_string(ids.size()) + " documents in their previous order?", 16.f),
            {{"Keep layout only", []() {}}, {"Restore workspace", restore, true}}, 480.f);
    }

    void EditorLayer::TickWorkspace()
    {
        if (!m_LayoutBuilt || m_SceneLoad || !Project::GetActive() || m_SavingAs) return;
        if (m_AssetTabRow && m_AssetTabRow->Visible && m_ViewportTabsSlot && m_WorkspaceHost)
        {
            const auto& host = m_WorkspaceHost->GetBounds();
            const auto& slot = m_ViewportTabsSlot->GetBounds();
            if (slot.Width() > 0 && host.Width() > 0)
                m_AssetTabRow->Margin = { std::max(0.f, slot.Min.x - host.Min.x), 0.f,
                                          std::max(0.f, host.Max.x - slot.Max.x), 0.f };
        }
        if (m_WorkspacePending) return RestoreWorkspace();
        if (m_Reopen.empty()) return;
        // Allow each asynchronous scene load to finish before activating the next document.
        if (m_ReopenIndex < m_Reopen.size())
        {
            const auto asset = m_Reopen[m_ReopenIndex++];
            const auto type = AssetManager::GetAssetType(asset);
            if (type == AssetType::Scene || type == AssetType::Prefab || type == AssetType::UIDocument)
                OpenAsset(asset);
            return;
        }
        auto rank = [&](const DocumentItem& item) {
            return std::find(m_Reopen.begin(), m_Reopen.end(), item.Asset);
        };
        std::stable_sort(m_Items.begin(), m_Items.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
        for (auto item : m_Items)
            if (item.Asset == m_Resume)
            {
                SelectItem(item);
                break;
            }
        // A project opens its start scene before offering restoration. Drop that clean bootstrap
        // document only when it was absent from the saved list and another world loaded.
        const AssetHandle start = Project::GetActive()->GetConfig().StartScene;
        if (start && std::find(m_Reopen.begin(), m_Reopen.end(), start) == m_Reopen.end())
        {
            if (EditorSceneHandle() == start && !m_SceneDirty && !m_Parked.empty())
            {
                const auto ui = m_AssetEditors.GetActiveWorkspaceTab();
                ActivateDocument(m_Parked.back().Id, false);
                if (ui) m_AssetEditors.SetActiveWorkspaceTab(ui);
            }
            else
            {
                const auto path = Project::GetActive()->GetEditorAssetManager()->GetFilePath(start);
                if (!path.empty())
                    std::erase_if(m_Parked, [&](const auto& d) { return !d.Dirty && d.Path == path; });
            }
        }
        m_Reopen.clear();
        RefreshDocumentTabs();
        m_Resume = 0;
    }

    void EditorLayer::RefreshDocumentTabs()
    {
        if (!m_DocumentTabsBox || !m_WorkspaceHost)
            return;

        UILayer* uiLayer = Application::Get().GetUILayer();
        const Ref<NoxUI::UIDockSpace> sceneDock = uiLayer ? uiLayer->GetDockSpaceRef() : nullptr;

        const AssetHandle activeTab = m_AssetEditors.GetActiveWorkspaceTab();
        const auto tabs = m_AssetEditors.GetWorkspaceTabs();

        const std::string sceneLabel = (m_PrefabMode.Active ? ("Prefab: " + m_PrefabMode.Name)
                                      : (m_EditorScenePath.empty() ? std::string("Untitled") : m_EditorScenePath.stem().string()))
                                     + (m_SceneDirty ? " *" : "");
        m_LastSceneTabLabel = sceneLabel;

        // 1. The tabs, like the docked panels' tabs (theme classes DocTab / DocTabLine): full-height cells on the dark row; the shown one
        //    ("on") in the colour of what is under it -- the tool strip's over the scene, the panel's over an asset editor -- with
        //    the line above it, its text white; the others muted.
        m_DocumentTabsBox->ClearChildren();

        auto makeTabChip = [&](const std::string& label, const char* icon, bool active, std::function<void()> onSelect, std::function<void()> onClose)
        {
            const auto index = m_DocumentTabsBox->GetChildren().size();
            auto chip = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
            chip->StyleClass = "DocTabContent";
            chip->PaddingFromStyle = true;
            chip->WidthMode = NoxUI::UISizeMode::Auto;
            chip->HeightMode = NoxUI::UISizeMode::Fill;

            Ref<NoxUI::UIButton> selectBtn(new NoxUI::UIButton(label, std::move(onSelect)));
            selectBtn->OnMouseDown = [](const auto&) { return true; };
            selectBtn->OnMouseUp = [this, index](const auto& e)
            {
                if (e.Button != 1 || index >= m_Items.size()) return false;
                const auto& cells = m_DocumentTabsBox->GetChildren();
                for (size_t j = 0; j < cells.size(); ++j)
                    if (index != j && cells[j]->GetBounds().Contains(e.Position))
                    {
                        auto item = m_Items[index];
                        m_Items.erase(m_Items.begin() + index);
                        m_Items.insert(m_Items.begin() + j, item);
                        SelectItem(item);
                        RefreshDocumentTabs();
                        return true;
                    }
                return false;
            };
            selectBtn->StyleClass = "DocTabSelect";
            if (selectBtn->GetText().size() > 22) selectBtn->Tooltip = label;
            selectBtn->WidthMode = NoxUI::UISizeMode::Fixed;
            selectBtn->FixedSize.x = std::clamp(std::ceil(NoxUI::UILabel::MeasureText(label, nullptr, 14.f).x) + 48.f, 72.f, 240.f);
            selectBtn->AutoIcon = false;
            selectBtn->Icon = icon;
            selectBtn->DrawBackground = false;
            selectBtn->HeightMode = NoxUI::UISizeMode::Fill;
            selectBtn->Padding = NoxUI::UIThickness::Symmetric(8.0f, 0.0f);
            selectBtn->InlineStyle.BorderThickness = 0.0f;
            selectBtn->InlineStyle.TextToken = active ? "Text" : "TextMuted";
            selectBtn->VAlign = NoxUI::UIAlignment::Center;
            chip->AddChild(selectBtn);

            if (onClose)
            {
                Ref<NoxUI::UIButton> closeBtn(new NoxUI::UIButton("x", std::move(onClose)));
                closeBtn->IconReplacesText = true;
                closeBtn->IconSize = 14.0f;
                closeBtn->WidthMode = NoxUI::UISizeMode::Fixed;
                closeBtn->HeightMode = NoxUI::UISizeMode::Fixed;
                closeBtn->FixedSize = { 24.0f, 24.0f };
                closeBtn->Padding = NoxUI::UIThickness::All(0.0f);
                closeBtn->DrawBackground = false;
                closeBtn->InlineStyle.TextToken = "TextMuted";
                closeBtn->Tooltip = "Close tab";
                closeBtn->VAlign = NoxUI::UIAlignment::Center;
                chip->AddChild(closeBtn);
            }

            auto line = NoxUI::MakeUI<NoxUI::UIElement>();
            line->StyleClass = "DocTabLine";
            line->DrawBackground = active;
            line->WidthMode = NoxUI::UISizeMode::Fill;
            line->HeightMode = NoxUI::UISizeMode::Fixed;
            line->FixedSize = { 0.0f, 2.0f };
            line->HitTestMode = NoxUI::UIHitTestMode::None;

            auto tab = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            tab->StyleClass = "DocTab";
            tab->StyleVariant = active ? (activeTab == 0 ? "on" : "onpanel") : "";
            tab->DrawBackground = true;
            tab->PaddingFromStyle = true;
            tab->WidthMode = NoxUI::UISizeMode::Auto;
            tab->HeightMode = NoxUI::UISizeMode::Auto; // (DocTab's height)
            tab->AddChild(line);
            tab->AddChild(chip);
            m_DocumentTabsBox->AddChild(tab);
        };

        std::vector<DocumentItem> items;
        auto world = [&](uint64_t id, const auto& path, const auto& prefab, bool dirty)
        {
            items.push_back({ "d" + std::to_string(id), prefab.Active ? prefab.Name : path.empty() ? "Untitled" : path.stem().string(),
                prefab.Active ? "Prefab" : "Scene", prefab.Active ? "lucide:box" : "lucide:clapperboard", dirty, id,
                prefab.Active ? prefab.Prefab : !Project::GetActive() || path.empty() ? AssetHandle(0)
                    : Project::GetActive()->GetEditorAssetManager()->FindHandleByPath(path, AssetType::Scene) });
        };
        for (auto& d : m_Parked) world(d.Id, d.Path, d.Prefab, d.Dirty);
        world(m_DocumentId, m_EditorScenePath, m_PrefabMode, m_SceneDirty);
        for (const auto& t : tabs)
            items.push_back({ "u" + std::to_string(uint64_t(t.Handle)), t.Name, "UI", "lucide:panels-top-left", t.Dirty, 0, t.Handle });
        auto order = [&](const auto& item) {
            return std::find_if(m_Items.begin(), m_Items.end(), [&](const auto& old) { return old.Key == item.Key; }) - m_Items.begin();
        };
        std::stable_sort(items.begin(), items.end(), [&](const auto& a, const auto& b) { return order(a) < order(b); });
        m_Items = std::move(items);
        for (const auto& item : m_Items)
        {
            const bool active = item.Id ? !activeTab && item.Id == m_DocumentId : item.Asset == activeTab;
            if (active) static_cast<DocumentStrip*>(m_TabScroller.get())->Reveal = int(m_DocumentTabsBox->GetChildren().size());
            makeTabChip(item.Label + (item.Dirty ? " *" : ""), item.Icon.c_str(), active,
                [this, item]() { SelectItem(item); },
                [this, item]() {
                    if (item.Id) CloseDocument(item.Id);
                    else m_AssetEditors.RequestCloseWorkspaceTab(item.Asset);
                });
        }
        static_cast<NoxUI::UIButton*>(m_TabPicker.get())->SetText(std::to_string(m_Items.size()));
        const auto& home = activeTab == 0 ? m_ViewportTabsSlot : m_AssetTabRow;
        if (m_TabScroller->GetParent() != home.get())
        {
            if (activeTab != 0)
            {
                const auto& slot = m_ViewportTabsSlot->GetBounds();
                const auto& host = m_WorkspaceHost->GetBounds();
                if (slot.Width() > 0)
                    m_AssetTabRow->Margin = { std::max(0.f, slot.Min.x - host.Min.x), 0.f,
                                              std::max(0.f, host.Max.x - slot.Max.x), 0.f };
            }
            for (auto& parent : { m_ViewportTabsSlot, m_AssetTabRow })
            {
                parent->RemoveChild(m_TabScroller);
                parent->RemoveChild(m_TabPicker);
            }
            home->AddChild(m_TabScroller);
            home->AddChild(m_TabPicker);
        }
        m_AssetTabRow->Visible = activeTab != 0;

        // 3. Sync full-workspace host: swap entire 3D Scene DockSpace vs active Document Tab root
        m_WorkspaceHost->ClearChildren();
        if (sceneDock)
        {
            // Keep measuring the scene columns during a window resize in UI Studio.
            sceneDock->Visible = true;
            sceneDock->Visibility = activeTab == 0 ? NoxUI::UIVisibility::Visible : NoxUI::UIVisibility::Hidden;
            m_WorkspaceHost->AddChild(sceneDock);
        }
        for (const auto& tab : tabs)
        {
            if (!tab.Root)
                continue;
            tab.Root->Visible = (activeTab == tab.Handle);
            m_WorkspaceHost->AddChild(tab.Root);
        }
    }

    void EditorLayer::RefreshToolBar()
    {
        const bool isPlay = m_SceneState == SceneState::Play;
        const bool isSim = m_SceneState == SceneState::Simulate;
        const bool isEdit = m_SceneState == SceneState::Edit;
        const bool isPaused = !isEdit && m_ActiveScene && m_ActiveScene->IsPaused();
        const bool prefab = m_PrefabMode.Active;

        if (m_PlayBtnWrap)
            m_PlayBtnWrap->Visible = !prefab && (isEdit || isPlay);
        if (m_SimulateBtnWrap)
            m_SimulateBtnWrap->Visible = !prefab && (isEdit || isSim);
        if (m_PauseBtnWrap)
            m_PauseBtnWrap->Visible = !isEdit;
        if (m_StepBtnWrap)
            m_StepBtnWrap->Visible = !isEdit && isPaused;

        // Running: Play / Simulate turn into Stop (a square) with the "on" look; Pause shows "on" while paused.
        if (m_PlayBtnWrap)
        {
            m_PlayBtnWrap->Icon = isPlay ? "lucide:square" : "lucide:play";
            m_PlayBtnWrap->SetText(isPlay ? "Stop" : "Play");
            m_PlayBtnWrap->StyleVariant = isPlay ? "on" : "";
        }
        if (m_SimulateBtnWrap)
        {
            m_SimulateBtnWrap->Icon = isSim ? "lucide:square" : "lucide:atom";
            m_SimulateBtnWrap->SetText(isSim ? "Stop" : "Simulate");
            m_SimulateBtnWrap->StyleVariant = isSim ? "on" : "";
        }
        if (m_PauseBtnWrap)
            m_PauseBtnWrap->StyleVariant = isPaused ? "on" : "";
        if (m_PlaySettingsCogBtn)
        {
            m_PlaySettingsCogBtn->SetEnabled(isEdit);
            m_PlaySettingsCogBtn->Visible = !prefab;
        }
        if (m_PlayNetStatusLabel)
        {
            if (m_PlaySession)
            {
                m_PlayNetStatusLabel->Visible = true;
                m_PlayNetStatusLabel->Text = m_PlayWaitingForServer
                    ? ("Waiting for dedicated server -- " + m_PlaySession->Describe())
                    : m_PlaySession->Describe();
            }
            else
            {
                m_PlayNetStatusLabel->Visible = false;
            }
        }
    }

    void EditorLayer::RefreshSceneLoadOverlay()
    {
        if (!m_SceneLoadBanner)
            return;
        if (!m_SceneLoad)
        {
            m_SceneLoadBanner->Visible = false;
            return;
        }
        m_SceneLoadBanner->Visible = true;
        if (m_SceneLoadTitleLabel)
            m_SceneLoadTitleLabel->Text = "Opening " + m_SceneLoad->GetPath().filename().string();
        if (m_SceneLoadStageLabel)
        {
            char pct[128];
            std::snprintf(pct, sizeof(pct), "%s (%.0f%%)", m_SceneLoad->GetStage().c_str(), m_SceneLoad->GetProgress() * 100.0f);
            m_SceneLoadStageLabel->Text = pct;
        }
        if (m_SceneLoadProgressFill)
            m_SceneLoadProgressFill->FixedSize.x = std::clamp(m_SceneLoad->GetProgress(), 0.0f, 1.0f) * 300.0f;
    }

    void EditorLayer::OpenProfilerWindow()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;
        if (!m_ProfilerPanel.GetRoot())
            m_ProfilerPanel.BuildUI(&uiLayer->GetContext());
        OpenToolWindow("Profiler", m_ProfilerPanel.GetRoot(), { 1440.0f, 860.0f }); // (the timeline with the scope table beside it)
    }

    void EditorLayer::OpenRenderGraphWindow()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;
        if (!m_RenderGraphPanel.GetRoot())
        {
            m_RenderGraphPanel.SetRenderer(m_Renderer);
            m_RenderGraphPanel.BuildUI(&uiLayer->GetContext());
        }
        OpenToolWindow("Render Graph", m_RenderGraphPanel.GetRoot(), { 1440.0f, 860.0f }); // (the tool strip and the grid with its side pane)
    }

    void EditorLayer::RefreshStatusBar()
    {
        // The save state (right end): "All saved", or "Unsaved" with a dot while the scene, an asset editor or the mixer has changes.
        if (m_StatusSaveState)
        {
            const bool unsaved = HasUnsavedChanges();
            m_StatusSaveState->SetText(unsaved ? "Unsaved" : "All saved");
            m_StatusSaveState->Icon = unsaved ? "lucide:circle-dot" : "lucide:check";
            m_StatusSaveState->StyleVariant = unsaved ? "unsaved" : "";
            m_StatusSaveState->Tooltip = unsaved ? "The scene, an asset editor or the mixer has unsaved changes. Click: Save All (File > Save All)."
                                                 : "Nothing to save";
        }

        auto* activity = static_cast<StatusActivityElement*>(m_StatusActivity.get());
        if (!activity || !m_Renderer || !Project::GetActive() || !Project::GetActive()->GetEditorAssetManager())
            return;
        auto assetManager = Project::GetActive()->GetEditorAssetManager();
        const EditorAssetManager::ImportProgress import = assetManager->GetImportProgress();
        const size_t loading = assetManager->GetLoadingCount();
        const size_t streaming = assetManager->GetStreamingCount();
        const double pendingMB = static_cast<double>(assetManager->GetPendingUploadBytes()) / (1024.0 * 1024.0);
        const size_t blasBuilds = m_Renderer->GetPendingBlasBuilds();

        // Most important first: what the user started (an import, a script build, a scene opening), then background work.
        std::string text;
        if (import.Imports > 0)
            text = import.Total == 0 ? std::string("Importing: reading the file") : std::format("Importing meshes {} / {}", import.Done, import.Total);
        else if (m_ScriptBuilder.IsBuilding())
            text = "Building scripts";
        else if (m_SceneLoad)
            text = "Opening scene";
        else if (m_TestWorldGeneration)
            text = std::format("Generating the streaming test world {:.0f} %: {}", m_TestWorldGeneration->GetProgress() * 100.0f, m_TestWorldGeneration->GetStage());
        else if (m_HLODBuild)
            text = std::format("Building HLODs {:.0f} %: {}", m_HLODBuild->GetProgress() * 100.0f, m_HLODBuild->GetStage());
        else if (const std::string busy = m_ContentBrowserPanel.GetBusyText(); !busy.empty())
            text = busy;
        if (loading > 0 || streaming > 0 || blasBuilds > 0)
        {
            std::string background;
            auto add = [&background](const std::string& part)
            {
                background += (background.empty() ? "" : "   |   ") + part;
            };
            if (loading > 0)
                add(std::format("Loading {} asset{}", loading, loading == 1 ? "" : "s"));
            if (streaming > 0)
                add(std::format("Streaming {} texture{}", streaming, streaming == 1 ? "" : "s"));
            if (pendingMB >= 0.05)
                add(std::format("{:.1f} MB to upload", pendingMB));
            if (blasBuilds > 0)
                add(std::format("{} BLAS build{}", blasBuilds, blasBuilds == 1 ? "" : "s"));
            text += (text.empty() ? "" : "   |   ") + background;
        }
        if (const auto& index = assetManager->GetReferenceIndex(); index && index->GetProgress().Building)
        {
            // The reference cache being built (a project's first open, or files changed since the last session).
            const AssetReferenceIndex::Progress progress = index->GetProgress();
            text += (text.empty() ? "" : "   |   ") + std::format("Indexing asset references {} / {}", progress.Done, progress.Total);
        }
        activity->Busy = !text.empty();
        activity->Text = text.empty() ? std::string("Ready") : text;
    }

    void EditorLayer::OnUpdate(Timestep ts)
    {
        if (!Project::GetActive())
            return;

#if NOX_WITH_MCP
        UpdateMcpServer(); // (the tool calls that came in run here, at the start of the frame)
#endif
        PollPackageJob(); // (File > Package Game runs on a worker thread: its notification when it ends)
        EditorUIState::Get().SaveIfChanged(); // (sections opened or closed: written within a second)
        if (!m_OpenTimingLogged)
        {
            // The first frame of the editor: what the user waits for after clicking a project (the rest of the start-up -- textures,
            // pipelines of the scene's materials -- streams in afterwards and has its own lines).
            m_OpenTimingLogged = true;
            NOX_CORE_INFO("Project open: the editor's first frame {:.0f} ms after the click",
                          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_OpenStarted).count());
        }
        if (m_ResetLayoutRequested)
        {
            // Here, between frames: the menu that asked for it is gone and no UI event is being dispatched.
            m_ResetLayoutRequested = false;
            ResetLayout();
        }

        // ImGui-style automatic layout persistence: debounce saves 0.6s after any dock/split/tab/float change.
        if (m_LayoutBuilt)
        {
            UILayer* uiLayer = Application::Get().GetUILayer();
            const auto& mainDock = uiLayer ? uiLayer->GetDockSpaceRef() : Ref<NoxUI::UIDockSpace>();
            const uint64_t mainVer = mainDock ? mainDock->GetLayoutVersion() : 0;
            const uint64_t vpVer = m_ViewportDockSpace ? m_ViewportDockSpace->GetLayoutVersion() : 0;
            if (mainVer != m_SavedMainDockVersion || vpVer != m_SavedViewportDockVersion)
            {
                m_SavedMainDockVersion = mainVer;
                m_SavedViewportDockVersion = vpVer;
                m_LayoutAutoSavePending = true;
                m_LayoutAutoSaveTimer = 0.6f;
            }
            if (m_LayoutAutoSavePending)
            {
                const bool dragging = (mainDock && mainDock->IsDragging()) || (m_ViewportDockSpace && m_ViewportDockSpace->IsDragging());
                if (!dragging)
                {
                    m_LayoutAutoSaveTimer -= ts.GetSeconds();
                    if (m_LayoutAutoSaveTimer <= 0.0f)
                    {
                        m_LayoutAutoSavePending = false;
                        SaveLayoutFiles();
                    }
                }
            }
        }

        if (m_OpenSaveAndPlay)
        {
            m_OpenSaveAndPlay = false;
            ShowSaveAndPlayOverlay();
        }

        if (m_ThumbnailPending && m_SceneState == SceneState::Edit && !m_SceneLoad)
        {
            m_ThumbnailTimer += ts;
            if (m_ThumbnailTimer > 4.0f)
            {
                m_ThumbnailPending = false;
                CaptureProjectThumbnail();
            }
        }

        if (m_SceneLoad && m_SceneLoad->Step(8.0))
            FinishSceneLoad();

        TickWorkspace();
        m_CustomLitPollTimer += ts;
        if (m_CustomLitPollTimer > 0.5f)
        {
            m_CustomLitPollTimer = 0.0f;
            PollCustomLitShaders();
        }

        if (m_TestWorldGeneration && m_TestWorldGeneration->Step())
        {
            const AssetHandle scene = m_TestWorldGeneration->Failed() ? AssetHandle(0) : m_TestWorldGeneration->GetScene();
            const glm::dvec3 middle = m_TestWorldGeneration->GetMiddle();
            m_TestWorldGeneration.reset();
            if (scene != 0)
            {
                m_FocusOnOpen = middle;
                OpenScene(scene);
            }
        }

        // Build HLODs: a step a frame; done, the scene is saved (its index names the new HLOD cells).
        if (m_HLODBuild && m_HLODBuild->Step())
        {
            const bool failed = m_HLODBuild->Failed();
            const size_t built = m_HLODBuild->GetBuiltCount();
            m_HLODBuild.reset();
            if (!failed)
                SaveScene();
            NOX_CORE_INFO("Build HLODs: {} ({} HLODs)", failed ? "failed (see above)" : "done", built);
            Notify(failed ? NoxUI::UINotificationSeverity::Error : NoxUI::UINotificationSeverity::Success, failed ? "HLOD build failed" : "HLODs built",
                   failed ? std::string("See the Output Log.") : std::to_string(built) + " HLODs; the scene was saved.");
        }

        m_ScriptBuilder.Update();
        if (const ScriptBuilder::BuildResult& build = m_ScriptBuilder.GetLastResult(); build.Number != m_LastScriptBuildNotified)
        {
            m_LastScriptBuildNotified = build.Number;
            size_t errors = 0, warnings = 0;
            for (const ScriptDiagnostic& diagnostic : build.Diagnostics)
                (diagnostic.Severity == "error" ? errors : warnings) += 1;
            if (build.Succeeded)
                Notify(NoxUI::UINotificationSeverity::Success, build.Reloaded ? "Scripts built and reloaded" : "Scripts built",
                       std::format("{:.1f} s{}", build.Seconds, warnings > 0 ? std::format(", {} warning{}", warnings, warnings == 1 ? "" : "s") : std::string()));
            else
                Notify(NoxUI::UINotificationSeverity::Error, "Script build failed",
                       std::format("{} error{} -- the Output Log lists them.", errors, errors == 1 ? "" : "s"));
        }

        auto assetManager = Project::GetActive()->GetEditorAssetManager();
        if (assetManager)
        {
            if (m_EditorScene && m_EditorScene->ConsumeAssetReferencesChanged())
            {
                m_UnloadUnusedAssetsRequested = true;
                m_EditorSceneReferencesValid = false;
            }
            if (m_ActiveScene && m_ActiveScene != m_EditorScene && m_ActiveScene->ConsumeAssetReferencesChanged())
                m_UnloadUnusedAssetsRequested = true;
            if (assetManager->ConsumeLoadsSettledAfterSweep())
                m_UnloadUnusedAssetsRequested = true;
            if (m_UnloadUnusedAssetsRequested && std::chrono::steady_clock::now() - m_LastUnloadSweep >= std::chrono::seconds(1))
            {
                NOX_PROFILE_SCOPE("Unload Unused Assets");
                m_UnloadUnusedAssetsRequested = false;
                m_LastUnloadSweep = std::chrono::steady_clock::now();
                UnloadUnusedAssets();
            }

            for (const ModelInstance::LevelDescription& level : assetManager->ConsumeLevelImports())
            {
                if (m_EditorScene)
                {
                    if (Entity imported = ModelInstance::SpawnLevel(*m_EditorScene, level))
                    {
                        m_Selection.Select(imported);
                        m_SceneHierarchyPanel.MarkDirty();
                    }
                }
            }

            assetManager->Update();
        }

        RefreshSceneLoadOverlay();
        m_ContentBrowserPanel.Update(ts);
        m_OutputLogPanel.Update(ts);

        // The drawer: an asset dragged out of it closes it (the viewport under it takes the drop); its tabs show what is open;
        // "Dock in Layout" only while a page is in the drawer.
        if (UILayer* uiLayer = Application::Get().GetUILayer(); uiLayer && IsDrawerOpen())
        {
            const NoxUI::UIContext& ui = uiLayer->GetContext();
            if (ui.IsDragging() && m_CenterArea && !m_CenterArea->DrawerRect().Contains(ui.GetLastMousePos()))
                CloseDrawer();
        }
        const bool contentDocked = IsPanelDocked("Content Browser"), logDocked = IsPanelDocked("Output Log");
        if (auto* tab = static_cast<StatusTabButton*>(m_ContentDrawerTab.get()))
            tab->Active = IsDrawerOpen() && m_DrawerPage == DrawerPage::Content;
        if (auto* tab = static_cast<StatusTabButton*>(m_LogDrawerTab.get()))
            tab->Active = IsDrawerOpen() && m_DrawerPage == DrawerPage::Log;
        if (m_ContentDockButton)
            m_ContentDockButton->Visible = !contentDocked;
        if (m_LogDockButton)
            m_LogDockButton->Visible = !logDocked;

        if (!m_Renderer || !m_ActiveScene || !m_ViewportImage)
            return;

        const bool wantHideCursor = m_EditorCamera.ShouldHideCursor() || (m_SceneState != SceneState::Edit &&
                                    (Input::IsRelativeMouseMode() || (!Input::IsGameCursorVisible() && Input::GameCursorInView())));
        if (wantHideCursor != m_CursorHidden)
        {
            if (wantHideCursor)
                SDL_HideCursor();
            else
                SDL_ShowCursor();
            m_CursorHidden = wantHideCursor;
        }

        // The viewport renders at its size in pixels: UI units x the window's display scale x the editor's UI scale (a
        // 1000-unit-wide viewport at 150 % renders 1500 pixels wide, drawn 1:1). Picking and the camera use the same pixels.
        const float pixelScale = m_ViewportCanvas ? m_ViewportCanvas->PixelScale() : 1.0f;
        const NoxUI::UIRect& bounds = m_ViewportImage->GetBounds();
        const uint32_t wantW = static_cast<uint32_t>(std::max(0.0f, std::floor(bounds.Width() * pixelScale)));
        const uint32_t wantH = static_cast<uint32_t>(std::max(0.0f, std::floor(bounds.Height() * pixelScale)));
        if (wantW > 0 && wantH > 0)
        {
            m_ActiveScene->OnViewportResize(wantW, wantH);
            const nri::Extent2D currentSize = m_Renderer->getViewPortSize();
            UILayer* uiLayer = Application::Get().GetUILayer();
            const bool dockDragging = (uiLayer && uiLayer->GetDockSpace() && uiLayer->GetDockSpace()->IsDragging()) ||
                                      (m_ViewportDockSpace && m_ViewportDockSpace->IsDragging());
            if (!dockDragging && (wantW != currentSize.width || wantH != currentSize.height))
            {
                m_Renderer->onViewportSizeChange({wantW, wantH});
                m_EditorCamera.SetViewportSize(static_cast<float>(wantW), static_cast<float>(wantH));
            }
        }

        const NoxUI::UIElement* targetEl = m_ViewportCanvas ? static_cast<const NoxUI::UIElement*>(m_ViewportCanvas.get())
                                                         : static_cast<const NoxUI::UIElement*>(m_ViewportImage.get());
        const bool hovered = targetEl && NoxUI::HasState(targetEl->GetState(), NoxUI::UIState::Hovered);
        const bool focused = targetEl && NoxUI::HasState(targetEl->GetState(), NoxUI::UIState::Focused);

        m_Viewports[m_ActiveViewport].Size = { wantW, wantH };
        m_Viewports[m_ActiveViewport].Hovered = hovered;
        for (int index = 0; index < kMaxViewports; ++index)
        {
            if (index == m_ActiveViewport)
                continue;
            ViewportSlot& slot = m_Viewports[index];
            if (slot.Open && m_ExtraViewportImages[index] && m_ExtraViewportCanvases[index])
            {
                const NoxUI::UIRect& eb = m_ExtraViewportImages[index]->GetBounds();
                const float extraScale = m_ExtraViewportCanvases[index]->PixelScale(); // (its own window's scale)
                slot.Size = {
                    static_cast<uint32_t>(std::max(0.0f, std::floor(eb.Width() * extraScale))),
                    static_cast<uint32_t>(std::max(0.0f, std::floor(eb.Height() * extraScale)))
                };
                slot.Hovered = NoxUI::HasState(m_ExtraViewportCanvases[index]->GetState(), NoxUI::UIState::Hovered);
            }
            else
            {
                slot.Size = { 0, 0 };
                slot.Hovered = false;
            }
        }

        // A game that holds the mouse keeps it (and the keys) wherever the UI's cursor is. Shift+F1 (Play.ReleaseMouse) gives the mouse back
        // to the editor until the viewport is clicked.
        const bool playing = m_SceneState == SceneState::Play, heldByGame = playing && Input::IsRelativeMouseMode();
        if (!playing || (hovered && Input::IsKeyDown(Key::MouseLeft)))
            m_PlayMouseReleased = false;
        Input::SetGameInputEnabled((focused || hovered || heldByGame) && !m_PlayMouseReleased, (hovered || heldByGame) && !m_PlayMouseReleased);
        if (heldByGame && !m_PlayMouseHintShown)
        {
            m_PlayMouseHintShown = true;
            const EditorCommand* release = m_Commands.Find("Play.ReleaseMouse");
            const std::string keys = release ? release->Key.ToString() : std::string();
            if (!keys.empty())
                Notify(NoxUI::UINotificationSeverity::Info, keys + " gives the mouse back", "A click in the viewport goes on playing.");
        }
        // Where the cursor is over the game's view (C# Input.MousePosition, Camera.ScreenPointToRay): the viewport image's bounds.
        if (UILayer* cursorLayer = Application::Get().GetUILayer(); cursorLayer && bounds.Width() > 0.0f && bounds.Height() > 0.0f)
        {
            const glm::vec2 mouse = cursorLayer->GetContext().GetLastMousePos();
            Input::SetGameCursor({ (mouse.x - bounds.Min.x) / bounds.Width(), (mouse.y - bounds.Min.y) / bounds.Height() }, hovered);
        }

        m_ActiveScene->SetRenderer(m_Renderer);
        m_ActiveScene->SetRenderer2D(m_Renderer2D);

        switch (m_SceneState)
        {
        case SceneState::Edit:
            m_EditorCamera.OnUpdate(ts, hovered || m_ViewportMouseCaptured);
            m_ActiveScene->OnUpdateEditor(ts, m_EditorCamera);
            break;
        case SceneState::Simulate:
            m_EditorCamera.OnUpdate(ts, hovered || m_ViewportMouseCaptured);
            m_ActiveScene->OnUpdateSimulation(ts, m_EditorCamera);
            break;
        case SceneState::Play:
            if (m_PlaySession)
                m_PlaySession->Receive(static_cast<float>(ts));
            if (m_PlaySessionEnded)
            {
                OnSceneStop();
                break;
            }
            if (!m_PlayWaitingForServer)
                m_ActiveScene->OnUpdateRuntime(ts);
            if (GameControl::TakeQuitRequest()) // (Game.Quit in a script: the game ends, the editor stays)
            {
                OnSceneStop();
                break;
            }
            if (m_PlaySession)
            {
                m_PlaySession->AfterScene(static_cast<float>(ts));
                m_PlaySession->Send();
            }
            break;
        }

        m_Viewports[m_ActiveViewport].Camera = m_EditorCamera;
        m_Viewports[m_ActiveViewport].CameraSet = true;

        if (m_ViewportCanvas)
        {
            const NoxUI::UIRect& vpBounds = m_ViewportCanvas->GetBounds();
            glm::vec2 mouse = Input::GetMousePosition();
            if (UILayer* uiLayer = Application::Get().GetUILayer())
                mouse = uiLayer->GetContext().GetLastMousePos();

            // (in render pixels, as the pick requests read them)
            const int mouseX = static_cast<int>((mouse.x - vpBounds.Min.x) * pixelScale);
            const int mouseY = static_cast<int>((mouse.y - vpBounds.Min.y) * pixelScale);
            const int vpW = static_cast<int>(vpBounds.Width() * pixelScale);
            const int vpH = static_cast<int>(vpBounds.Height() * pixelScale);
            if (mouseX >= 0 && mouseY >= 0 && mouseX < vpW && mouseY < vpH)
            {
                const int32_t pixelData = m_Renderer->getPickedEntityID();
                m_HoveredEntity = pixelData == -1 ? Entity() : Entity(static_cast<entt::entity>(pixelData), m_ActiveScene.get());

                if (!m_ViewportTools.IsBoxSelecting)
                {
                    if (hovered)
                        m_Renderer->setPickRequest(mouseX, mouseY, true);
                }
                else
                {
                    const glm::vec2 boxMin = glm::vec2(
                        std::min(m_ViewportTools.BoxSelectStart.x, m_ViewportTools.BoxSelectEnd.x) - vpBounds.Min.x,
                        std::min(m_ViewportTools.BoxSelectStart.y, m_ViewportTools.BoxSelectEnd.y) - vpBounds.Min.y) * pixelScale;
                    const glm::vec2 boxMax = glm::vec2(
                        std::max(m_ViewportTools.BoxSelectStart.x, m_ViewportTools.BoxSelectEnd.x) - vpBounds.Min.x,
                        std::max(m_ViewportTools.BoxSelectStart.y, m_ViewportTools.BoxSelectEnd.y) - vpBounds.Min.y) * pixelScale;
                    const int startX = std::max(0, static_cast<int>(boxMin.x));
                    const int startY = std::max(0, static_cast<int>(boxMin.y));
                    const int width = std::max(1, static_cast<int>(boxMax.x - boxMin.x));
                    const int height = std::max(1, static_cast<int>(boxMax.y - boxMin.y));
                    m_Renderer->setBoxPickRequest(startX, startY, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
                }
            }
        }

        m_Selection.Prune(); // (entities destroyed this frame -- by a script, a shortcut, the hierarchy -- are not selected)
        if (m_ViewportCanvas)
            Editor2D::Get().Update(m_ViewportCanvas->View2D());
        if (m_ShowSceneHierarchy)
            m_SceneHierarchyPanel.Update();
        if (m_ShowInspector)
        {
            m_InspectorPanel.Update();
        }
        m_AssetEditors.Update();
        {
            const std::string sceneLabel = (m_PrefabMode.Active ? ("Prefab: " + m_PrefabMode.Name)
                                          : (m_EditorScenePath.empty() ? std::string("Untitled") : m_EditorScenePath.stem().string()))
                                         + (m_SceneDirty ? " *" : "");
            if (sceneLabel != m_LastSceneTabLabel)
                RefreshDocumentTabs();
        }
        UpdateToolWindows();

        std::vector<int32_t> selectedIDs;
        for (const Entity& entity : m_Selection.GetEntities())
        {
            if (entity)
                selectedIDs.push_back(static_cast<int32_t>(static_cast<uint32_t>(entity)));
        }
        m_Renderer->SetSelectedEntityID(selectedIDs);
        ApplyActiveViewportView();

        SyncCameraProxyMeshes();
        OnOverlayRender();
        SubmitExtraViewports(ts);
        AssetPreviewRenderer::Get().Update(); // the Content Browser thumbnail in progress
        UpdateHistory();
        RefreshToolBar();
        SyncViewportBars();

        m_StatusRefreshTimer += ts;
        if (m_StatusRefreshTimer >= 0.25f)
        {
            m_StatusRefreshTimer = 0.0f;
            RefreshStatusBar();
        }

        m_FpsAccumulator += ts;
        ++m_FpsFrames;
        if (m_FpsAccumulator >= 0.25f)
        {
            if (m_FpsLabel)
            {
                char fpsBuf[32];
                const float fps = static_cast<float>(m_FpsFrames) / m_FpsAccumulator;
                std::snprintf(fpsBuf, sizeof(fpsBuf), "FPS: %.1f", fps);
                m_FpsLabel->Text = fpsBuf;
            }
            m_FpsAccumulator = 0.0f;
            m_FpsFrames = 0;
        }

        Texture2D* sceneTex = m_Renderer->GetSceneResource();
        m_ViewportImage->TextureId = sceneTex ? sceneTex->GetDescriptorIndexSlot() : ~0u;
        for (int index = 0; index < kMaxViewports; ++index)
        {
            if (!m_ExtraViewportImages[index])
                continue;
            if (index != m_ActiveViewport && m_Viewports[index].Open && m_Viewports[index].Submitted)
            {
                Texture2D* extraTex = m_Renderer->GetExtraViewTexture(static_cast<uint32_t>(index));
                m_ExtraViewportImages[index]->TextureId = extraTex ? extraTex->GetDescriptorIndexSlot() : ~0u;
            }
            else
            {
                m_ExtraViewportImages[index]->TextureId = ~0u;
            }
        }
    }

    void EditorLayer::OnEvent(Event& event)
    {
        if (!Project::GetActive())
            return;

        if (event.GetEventType() == EventType::ExternalFileDrop)
        {
            const auto& drop = static_cast<const ExternalFileDropEvent&>(event);
            // Into the folder the Content Browser shows (a model opens the import dialog first).
            ShowPage(DrawerPage::Content);
            m_ContentBrowserPanel.ImportFile(drop.GetPath());
            event.Handled = true;
            return;
        }

        // The window's close button / Alt+F4 with unsaved work: kept open, asked first (Application quits after Save / Don't Save).
        if (event.GetEventType() == EventType::WindowClose && HasUnsavedChanges())
        {
            event.Handled = true;
            ConfirmUnsavedChanges("quitting", []() { Application::Get().Shutdown(); });
            return;
        }

        // A press outside the open drawer closes it (not while one of its menus or dialogs is open, and not on the status bar's
        // tabs, which toggle it themselves).
        if (event.GetEventType() == EventType::MouseButtonPressed && IsDrawerOpen())
        {
            if (UILayer* uiLayer = Application::Get().GetUILayer())
            {
                const NoxUI::UIContext& ui = uiLayer->GetContext();
                const NoxUI::UIVec2 pos = ui.GetLastMousePos();
                const bool onTab = (m_ContentDrawerTab && m_ContentDrawerTab->GetBounds().Contains(pos)) ||
                                   (m_LogDrawerTab && m_LogDrawerTab->GetBounds().Contains(pos));
                if (!ui.GetOverlay() && m_CenterArea && !m_CenterArea->DrawerRect().Contains(pos) && !onTab)
                    CloseDrawer();
            }
        }

        // Keys: the focused widget first, then the editor's commands (EditorLayerCommands.cpp).
        if (event.GetEventType() == EventType::KeyPressed)
        {
            if (DispatchCommandKey(static_cast<KeyPressedEvent&>(event)))
            {
                event.Handled = true;
                return;
            }
        }

        const NoxUI::UIElement* scrollEl = m_ViewportSlotRoots[m_ActiveViewport]
            ? m_ViewportSlotRoots[m_ActiveViewport].get()
            : (m_ViewportCanvas ? static_cast<const NoxUI::UIElement*>(m_ViewportCanvas.get())
                                : static_cast<const NoxUI::UIElement*>(m_ViewportImage.get()));
        if (!scrollEl)
            return;

        // Play-in-Viewport: forward pointer, scroll, keyboard & text events (plus 3D camera ray for World-Space UI)
        // directly to the active scene's isolated GameUIManager.
        if (m_SceneState == SceneState::Play && m_ActiveScene && m_ViewportImage)
        {
            const NoxUI::UIRect& vpBounds = m_ViewportImage->GetBounds();
            const float vpW = std::max(1.0f, vpBounds.Width());
            const float vpH = std::max(1.0f, vpBounds.Height());
            const nri::Extent2D outSize = m_Renderer ? m_Renderer->getOutputSize() : nri::Extent2D{ static_cast<uint32_t>(vpW), static_cast<uint32_t>(vpH) };
            const float scaleX = static_cast<float>(std::max(1u, outSize.width)) / vpW;
            const float scaleY = static_cast<float>(std::max(1u, outSize.height)) / vpH;

            auto computePlayRay = [this, outSize](float px, float py, glm::dvec3& outOrigin, glm::vec3& outDir) -> bool
            {
                if (outSize.width == 0 || outSize.height == 0)
                    return false;
                return m_ActiveScene->ScreenPointToRay({ px / static_cast<float>(outSize.width), py / static_cast<float>(outSize.height) }, outOrigin, outDir);
            };

            glm::vec2 mousePos = Input::GetMousePosition();
            if (UILayer* uiLayer = Application::Get().GetUILayer())
                mousePos = uiLayer->GetContext().GetLastMousePos();

            GameUIManager& gameUI = m_ActiveScene->GetGameUI();
            // (a held mouse has no cursor: it presses nothing in the game's UI; a release still goes there)
            const bool insideVp = vpBounds.Contains({ mousePos.x, mousePos.y }) &&
                                  (!Input::IsRelativeMouseMode() || event.GetEventType() == EventType::MouseButtonReleased);
            const float localX = (mousePos.x - vpBounds.Min.x) * scaleX;
            const float localY = (mousePos.y - vpBounds.Min.y) * scaleY;

            if (event.GetEventType() == EventType::MouseMoved && insideVp)
            {
                glm::dvec3 ro{}; glm::vec3 rd{};
                const bool hasRay = computePlayRay(localX, localY, ro, rd);
                gameUI.DispatchPointerMove(localX, localY, hasRay ? &ro : nullptr, hasRay ? &rd : nullptr);
            }
            else if (event.GetEventType() == EventType::MouseButtonPressed && insideVp)
            {
                const auto& btn = static_cast<const MouseButtonPressedEvent&>(event);
                glm::dvec3 ro{}; glm::vec3 rd{};
                const bool hasRay = computePlayRay(localX, localY, ro, rd);
                if (gameUI.DispatchPointerDown(localX, localY, btn.GetMouseButton(), hasRay ? &ro : nullptr, hasRay ? &rd : nullptr))
                {
                    event.Handled = true;
                    return;
                }
            }
            else if (event.GetEventType() == EventType::MouseButtonReleased && insideVp)
            {
                const auto& btn = static_cast<const MouseButtonReleasedEvent&>(event);
                glm::dvec3 ro{}; glm::vec3 rd{};
                const bool hasRay = computePlayRay(localX, localY, ro, rd);
                gameUI.DispatchPointerUp(localX, localY, btn.GetMouseButton(), hasRay ? &ro : nullptr, hasRay ? &rd : nullptr);
            }
            else if (event.GetEventType() == EventType::MouseScrolled && insideVp)
            {
                const auto& scr = static_cast<const MouseScrolledEvent&>(event);
                glm::dvec3 ro{}; glm::vec3 rd{};
                const bool hasRay = computePlayRay(localX, localY, ro, rd);
                if (gameUI.DispatchScroll(localX, localY, static_cast<float>(scr.GetXOffset()), static_cast<float>(scr.GetYOffset()),
                                          hasRay ? &ro : nullptr, hasRay ? &rd : nullptr))
                {
                    event.Handled = true;
                    return;
                }
            }
            else if (event.GetEventType() == EventType::TextInput && gameUI.WantsCaptureKeyboard())
            {
                const auto& txt = static_cast<const TextInputEvent&>(event);
                if (gameUI.DispatchTextInput(txt.GetText()))
                {
                    event.Handled = true;
                    return;
                }
            }
            else if (event.GetEventType() == EventType::KeyPressed && gameUI.WantsCaptureKeyboard())
            {
                const auto& kp = static_cast<const KeyPressedEvent&>(event);
                if (gameUI.DispatchKeyDown(static_cast<NoxUI::UIKey>(kp.GetKeyCode()), kp.GetModifiers(), kp.IsRepeat()))
                {
                    event.Handled = true;
                    return;
                }
            }
        }

        if (event.GetEventType() == EventType::MouseScrolled && m_SceneState == SceneState::Edit)
        {
            const NoxUI::UIElement* hoveredUi = nullptr;
            glm::vec2 mouse = Input::GetMousePosition();
            if (UILayer* uiLayer = Application::Get().GetUILayer())
            {
                hoveredUi = uiLayer->GetContext().GetHovered();
                mouse = uiLayer->GetContext().GetLastMousePos();
            }
            const bool activeViewportHovered =
                (m_ViewportCanvas && (hoveredUi == m_ViewportCanvas.get() || NoxUI::HasState(m_ViewportCanvas->GetState(), NoxUI::UIState::Hovered))) ||
                (m_ExtraViewportCanvases[m_ActiveViewport] && hoveredUi == m_ExtraViewportCanvases[m_ActiveViewport].get());
            if (activeViewportHovered)
            {
                const NoxUI::UIRect& b = scrollEl->GetBounds();
                m_EditorCamera.SetCursorPosition({ mouse.x - b.Min.x, mouse.y - b.Min.y });
                m_EditorCamera.OnEvent(event);
            }
        }
        else if (event.GetEventType() == EventType::MouseButtonReleased)
        {
            const bool anyDown = Input::IsKeyDown(Key::MouseLeft) ||
                                 Input::IsKeyDown(Key::MouseRight) ||
                                 Input::IsKeyDown(Key::MouseMiddle);
            if (!anyDown)
                m_ViewportMouseCaptured = false;
        }
    }

    void EditorLayer::BuildUI(bool loadSavedLayout)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;

        if (const auto& dock = uiLayer->GetDockSpaceRef())
        {
            dock->ClearPanels();
            dock->CanClosePanel = [this](const std::string& title) { return title == "Mixer" ? CanCloseMixerWindow() : m_AssetEditors.CanClosePanel(title); };
        }

        m_ViewportImage = NoxUI::MakeUI<NoxUI::UIImage>();
        m_ViewportImage->AnchorMin = { 0.0f, 0.0f };
        m_ViewportImage->AnchorMax = { 1.0f, 1.0f };
        m_ViewportImage->AnchorOffsets = { 0.0f, 0.0f, 0.0f, 0.0f };
        m_ViewportImage->HitTestMode = NoxUI::UIHitTestMode::None;

        m_ViewportCanvas = NoxUI::MakeUI<ViewportCanvas>();
        m_ViewportCanvas->AnchorMin = { 0.0f, 0.0f };
        m_ViewportCanvas->AnchorMax = { 1.0f, 1.0f };
        m_ViewportCanvas->AnchorOffsets = { 0.0f, 0.0f, 0.0f, 0.0f };
        m_ViewportCanvas->HitTestMode = NoxUI::UIHitTestMode::Self;
        m_ViewportCanvas->Focusable = true;
        m_ViewportCanvas->Bind({
            .Render = m_Renderer,
            .Camera = &m_EditorCamera,
            .ActiveScene = &m_ActiveScene,
            .Selection = &m_Selection,
            .HoveredEntity = &m_HoveredEntity,
            .Tools = &m_ViewportTools,
            .IsPlayModeFn = [this]() { return m_SceneState == SceneState::Play; },
            .IsEditModeFn = [this]() { return m_SceneState == SceneState::Edit; },
            .ShowCameraPositionFn = [this]() { return m_Viewports[m_ActiveViewport].ShowCameraPosition; },
            .ShowActiveFrameFn = [this]() { return OpenViewportCount() > 1; },
            .GridPlaneAxisFn = [this]() { return GridPlaneAxis(); },
            .OnSceneMutated = [this]() { m_HistoryCheckRequested = true; },
            .OnCaptureChanged = [this](bool captured, int) { m_ViewportMouseCaptured = captured; },
            // The Voxel Brush's click: an undo step named after it (the component's edits changed), or why nothing happened.
            .OnVoxelBrush = [this](bool applied, const std::string& message)
            {
                if (applied)
                {
                    m_HistoryExternalStep = m_HistoryExternalStep.empty() ? std::string("Voxel Brush") : m_HistoryExternalStep;
                    m_HistoryCheckRequested = true;
                }
                else
                    Notify(NoxUI::UINotificationSeverity::Info, "Voxel Brush", message);
            }
        });
        Editor2D::Get().OnEdited = [this](const std::string& step)
        {
            m_HistoryExternalStep = step;
            m_HistoryCheckRequested = true;
        };
        m_TilePalette.Target = [this]() { return m_Selection.GetEntities().size() == 1 ? m_Selection.GetEntities().front() : Entity{}; };
        m_TilePalette.OpenAsset = [this](AssetHandle handle) { OpenAsset(handle); };
        Editor2D::Get().ShowPalette = [this]()
        {
            if (!m_TilePalette.GetRoot())
                m_TilePalette.Build();
            OpenToolWindow("Tile Palette", m_TilePalette.GetRoot(), { 560.0f, 640.0f }, { 360.0f, 320.0f });
        };
        Editor2D::Get().Say = [this](const std::string& message) { Notify(NoxUI::UINotificationSeverity::Info, "2D Tools", message); };
        // Assets dragged from the Content Browser: meshes and prefabs are placed where the pointer is (on the surface under it,
        // else on the ground plane); a scene opens.
        m_ViewportCanvas->OnDrop = [this](const NoxUI::UIDragPayload& payload) -> bool
        {
            if (payload.Type != "CONTENT_BROWSER_ITEM" && payload.Type != "CONTENT_BROWSER_ITEMS")
                return false;
            if (m_SceneState != SceneState::Edit)
            {
                Notify(NoxUI::UINotificationSeverity::Info, "Stop Play to place assets", "Assets are placed in the edited scene.");
                return true;
            }
            std::vector<AssetHandle> place;
            for (uint64_t id : payload.Ids.empty() ? std::vector<uint64_t>{ payload.UserId } : payload.Ids)
            {
                const AssetHandle handle(id);
                const AssetType type = AssetManager::GetAssetType(handle);
                if (type == AssetType::Scene && payload.Ids.size() <= 1)
                {
                    OpenScene(handle);
                    return true;
                }
                if (type == AssetType::Mesh || type == AssetType::StaticMesh || type == AssetType::Prefab || Entities2D::CanPlace(type))
                    place.push_back(handle);
            }
            if (place.empty())
            {
                Notify(NoxUI::UINotificationSeverity::Info, "Nothing to place", "Meshes, prefabs, textures, sprite frames, tile sets and scenes can be dropped into the viewport.");
                return true;
            }
            glm::dvec3 point{ 0.0 };
            const NoxUI::UIContext* dropContext = NoxUI::UIContext::GetCurrent();
            const bool on2D = Editor2D::Get().View2D && dropContext &&
                              Editor2D::Get().PlanePoint(m_ViewportCanvas->View2D(), dropContext->GetLastMousePos(), point);
            if (!on2D && !m_ViewportCanvas->PickWorldPoint(point))
                point = m_EditorCamera.GetFocalPoint();
            PlaceAssets(place, point, {});
            return true;
        };

        // The tools for every viewport, in one strip between the tab row and the viewports.
        m_ToolStripRoot = m_ToolStrip.Build(m_Renderer, &m_ViewportTools, {
            .SnapToGrid = [this]() { SnapSelectionToGrid(); },
            .ApplyLayout = [this](int layout) { ApplyViewportLayout(static_cast<ViewportLayout>(layout)); },
            .OpenViewportCount = [this]() { return OpenViewportCount(); },
            .CurrentLayout = [this]()
            {
                static constexpr int kCounts[] = { 1, 2, 2, 3, 4 };
                return (m_LastViewportLayout >= 0 && kCounts[m_LastViewportLayout] == OpenViewportCount()) ? m_LastViewportLayout : -1;
            }
        });

        // Floating scene load progress banner inside the bottom center of the viewport
        m_SceneLoadTitleLabel = NoxUI::Label("Opening scene").Get();
        m_SceneLoadStageLabel = NoxUI::Label("").Get();
        m_SceneLoadStageLabel->UseColorOverride = true;
        m_SceneLoadStageLabel->ColorOverride = NoxUI::ThemeColor("SceneLoadText", { 0.72f, 0.76f, 0.82f, 1.0f });

        auto progressTrack = NoxUI::MakeUI<NoxUI::UIElement>();
        progressTrack->WidthMode = NoxUI::UISizeMode::Fixed;
        progressTrack->HeightMode = NoxUI::UISizeMode::Fixed;
        progressTrack->FixedSize = { 300.0f, 6.0f };
        progressTrack->DrawBackground = true;
        progressTrack->StyleClass = "Surface";
        progressTrack->ClipChildren = true;

        m_SceneLoadProgressFill = NoxUI::MakeUI<NoxUI::UIElement>();
        m_SceneLoadProgressFill->WidthMode = NoxUI::UISizeMode::Fixed;
        m_SceneLoadProgressFill->HeightMode = NoxUI::UISizeMode::Fill;
        m_SceneLoadProgressFill->FixedSize = { 0.0f, 6.0f };
        m_SceneLoadProgressFill->DrawBackground = true;
        m_SceneLoadProgressFill->StyleClass = "ProgressFill";
        progressTrack->AddChild(m_SceneLoadProgressFill);

        m_SceneLoadBanner = NoxUI::VStack(4.0f, { m_SceneLoadTitleLabel, m_SceneLoadStageLabel, progressTrack })
            .Padding(10.0f, 8.0f)
            .Style("Surface")
            .Background(true)
            .Get();
        m_SceneLoadBanner->WidthMode = NoxUI::UISizeMode::Auto;
        m_SceneLoadBanner->HeightMode = NoxUI::UISizeMode::Auto;
        m_SceneLoadBanner->AnchorMin = { 0.5f, 1.0f };
        m_SceneLoadBanner->AnchorMax = { 0.5f, 1.0f };
        m_SceneLoadBanner->AnchorOffsets = { -160.0f, -96.0f, 160.0f, -20.0f };
        m_SceneLoadBanner->Visible = false;

        auto viewportHost = NoxUI::MakeUI<NoxUI::UIAnchorBox>();
        viewportHost->WidthMode = NoxUI::UISizeMode::Fill;
        viewportHost->HeightMode = NoxUI::UISizeMode::Fill;
        viewportHost->AnchorMin = { 0.0f, 0.0f };
        viewportHost->AnchorMax = { 1.0f, 1.0f };
        viewportHost->AnchorOffsets = { 0.0f, 0.0f, 0.0f, 0.0f };
        viewportHost->AddChild(m_ViewportImage);
        viewportHost->AddChild(m_ViewportCanvas);
        viewportHost->AddChild(m_SceneLoadBanner);
        m_ActiveViewportHost = viewportHost;

        for (int index = 0; index < kMaxViewports; ++index)
        {
            auto extraImg = NoxUI::MakeUI<NoxUI::UIImage>();
            extraImg->AnchorMin = { 0.0f, 0.0f };
            extraImg->AnchorMax = { 1.0f, 1.0f };
            extraImg->AnchorOffsets = { 0.0f, 0.0f, 0.0f, 0.0f };
            extraImg->HitTestMode = NoxUI::UIHitTestMode::None;
            m_ExtraViewportImages[index] = extraImg;

            auto extraCanvas = NoxUI::MakeUI<ExtraViewportCanvas>();
            extraCanvas->AnchorMin = { 0.0f, 0.0f };
            extraCanvas->AnchorMax = { 1.0f, 1.0f };
            extraCanvas->AnchorOffsets = { 0.0f, 0.0f, 0.0f, 0.0f };
            extraCanvas->HitTestMode = NoxUI::UIHitTestMode::Self;
            extraCanvas->Bind({
                .Index = index,
                .Render = m_Renderer,
                .Camera = &m_Viewports[index].Camera,
                .Selection = &m_Selection,
                .GizmoMode = &m_ViewportTools.GizmoMode,
                .Space = &m_ViewportTools.Space,
                .ShowCameraPosition = &m_Viewports[index].ShowCameraPosition,
                .ShowFlags = &m_Viewports[index].ShowFlags,
                .ResolutionIndex = &m_Viewports[index].ResolutionIndex,
                .Realtime = &m_Viewports[index].Realtime,
                .IsPlayModeFn = [this]() { return m_SceneState == SceneState::Play; },
                .HasImageFn = [this, index]() { return m_ExtraViewportImages[index] && m_ExtraViewportImages[index]->TextureId != ~0u; },
                .OnActivate = [this](int idx) { ActivateViewport(idx); }
            });
            m_ExtraViewportCanvases[index] = extraCanvas;

            auto extraHost = NoxUI::MakeUI<NoxUI::UIAnchorBox>();
            extraHost->WidthMode = NoxUI::UISizeMode::Fill;
            extraHost->HeightMode = NoxUI::UISizeMode::Fill;
            extraHost->AnchorMin = { 0.0f, 0.0f };
            extraHost->AnchorMax = { 1.0f, 1.0f };
            extraHost->AnchorOffsets = { 0.0f, 0.0f, 0.0f, 0.0f };
            extraHost->AddChild(extraImg);
            extraHost->AddChild(extraCanvas);
            m_ExtraViewportHosts[index] = extraHost;

            auto root = NoxUI::MakeUI<NoxUI::UIAnchorBox>();
            root->WidthMode = NoxUI::UISizeMode::Fill;
            root->HeightMode = NoxUI::UISizeMode::Fill;
            m_ViewportSlotRoots[index] = root;
            m_ViewportBarRoots[index] = m_ViewportBars[index].Build({
                .Render = m_Renderer,
                .Tools = &m_ViewportTools,
                .Camera = [this, index]() -> EditorCamera* { return index == m_ActiveViewport ? &m_EditorCamera : &m_Viewports[index].Camera; },
                .IsActive = [this, index]() { return index == m_ActiveViewport; },
                .SetViewMode = [this, index](EditorViewMode mode)
                {
                    if (index == m_ActiveViewport)
                        SetViewMode(mode);
                    else
                        m_Viewports[index].Camera.SetViewMode(mode);
                },
                .ShowFlags = &m_Viewports[index].ShowFlags,
                .ShowGrid = &m_Viewports[index].ShowGrid,
                .ResolutionIndex = &m_Viewports[index].ResolutionIndex,
                .Realtime = &m_Viewports[index].Realtime,
                .ShowCameraPosition = &m_Viewports[index].ShowCameraPosition
            });
            SetViewportSlotContent(index, index == m_ActiveViewport ? m_ActiveViewportHost : m_ExtraViewportHosts[index]);
        }

        // Play / Simulate / Pause / Step / Play Settings: flat icon buttons (Lucide), centred in the menu bar's row.
        // The text is the tooltip's subject and what a program without the icon set shows.
        const auto makePlayButton = [](const std::string& text, const char* icon, const std::string& tip, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> btn(new NoxUI::UIButton(text, std::move(onClick)));
            btn->Icon = icon;
            btn->IconReplacesText = true;
            btn->IconSize = 18.0f;
            btn->Tooltip = tip;
            btn->WidthMode = NoxUI::UISizeMode::Fixed;
            btn->HeightMode = NoxUI::UISizeMode::Fixed;
            btn->FixedSize = { 36.0f, 30.0f };
            btn->Padding = NoxUI::UIThickness::All(0.0f);
            btn->VAlign = NoxUI::UIAlignment::Center;
            btn->StyleClass = "ToolButton"; // (flat like the tools: no fill at rest, one tone under the mouse, "on" while it runs)
            return btn;
        };

        m_PlayBtnWrap = makePlayButton("Play", "lucide:play", "Play / Stop (Esc)", [this]()
        {
            if (m_SceneState == SceneState::Play)
                OnSceneStop();
            else
                OnScenePlay();
        });
        m_PlayBtnWrap->InlineStyle.TextToken = "Success"; // (Play in green, as in Unreal: the one coloured button)

        m_SimulateBtnWrap = makePlayButton("Simulate", "lucide:atom", "Simulate / Stop: physics and scripts run, you keep the editor camera", [this]()
        {
            if (m_SceneState == SceneState::Simulate)
                OnSceneStop();
            else
                OnSceneSimulate();
        });

        m_PauseBtnWrap = makePlayButton("Pause", "lucide:pause", "Pause / Resume", [this]()
        {
            if (m_SceneState != SceneState::Edit && m_ActiveScene)
                m_ActiveScene->SetPaused(!m_ActiveScene->IsPaused());
            RefreshToolBar();
        });

        m_StepBtnWrap = makePlayButton("Step", "lucide:step-forward", "Step one frame", [this]()
        {
            if (m_SceneState != SceneState::Edit && m_ActiveScene)
                m_ActiveScene->Step();
        });

        m_PlaySettingsCogBtn = makePlayButton("Play Settings", "lucide:settings",
            "Play Settings (Multiplayer: Net Mode, Players, Emulation)",
            [this]() { ShowPlaySettingsOverlay(m_PlaySettingsCogBtn.get()); });

        m_PlayNetStatusLabel = NoxUI::Label("").VAlign(NoxUI::UIAlignment::Center).Margin(8.0f, 0.0f).TextColor("TextMuted");
        m_PlayNetStatusLabel->Visible = false;

        m_ToolBar = NoxUI::HStack(2.0f, {
            m_PlayBtnWrap,
            m_SimulateBtnWrap,
            m_PauseBtnWrap,
            m_StepBtnWrap,
            m_PlaySettingsCogBtn
        }).Style("PlayControls").Get(); // (plain icon buttons on the menu row: no pill behind them, U10 part 4)
        m_ToolBar->PaddingFromStyle = true;
        m_ToolBar->WidthMode = NoxUI::UISizeMode::Auto;
        m_ToolBar->HeightMode = NoxUI::UISizeMode::Auto;
        m_ToolBar->VAlign = NoxUI::UIAlignment::Center;
        m_ToolBar->Visible = m_ShowToolBar;
        RefreshToolBar();

        // The same strip follows the scene viewport origin across document types.
        m_DocumentTabsBox = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        m_DocumentTabsBox->WidthMode = NoxUI::UISizeMode::Auto;
        m_DocumentTabsBox->HeightMode = NoxUI::UISizeMode::Auto;
        m_DocumentTabsBox->VAlign = NoxUI::UIAlignment::Start;
        m_TabScroller = NoxUI::MakeUI<DocumentStrip>();
        m_TabScroller->WidthMode = NoxUI::UISizeMode::Fill;
        m_TabScroller->HeightMode = NoxUI::UISizeMode::Fixed;
        m_TabScroller->FixedSize.y = 36.f;
        m_TabScroller->ClipChildren = true;
        m_TabScroller->AddChild(m_DocumentTabsBox);
        auto picker = NoxUI::MakeUI<NoxUI::UIButton>("1", [this]() { ShowDocuments(); });
        picker->Icon = "lucide:layers";
        picker->Chevron = true;
        picker->Tooltip = "Open Documents (Ctrl+K)";
        picker->VAlign = NoxUI::UIAlignment::Center;
        m_TabPicker = picker;

        // Scroll the labels independently of the pinned document picker.
        m_ViewportTabsSlot = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        m_ViewportTabsSlot->WidthMode = NoxUI::UISizeMode::Fill;
        m_ViewportTabsSlot->HeightMode = NoxUI::UISizeMode::Fill;
        m_ViewportTabsSlot->ClipChildren = true;
        m_ViewportTopRow = NoxUI::HStack(0.0f, { m_ViewportTabsSlot }).Style("DocTabRow").Background(true).Get(); // (the dark tab row)
        m_ViewportTopRow->PaddingFromStyle = true;
        m_ViewportTopRow->WidthMode = NoxUI::UISizeMode::Fill;
        m_ViewportTopRow->HeightMode = NoxUI::UISizeMode::Fixed;
        m_ViewportTopRow->FixedSize.y = 36.f;

        // The tab row above an asset editor (shown only while one is shown: the scene's tabs are in the viewports' row).
        m_AssetTabRow = NoxUI::HStack(0.0f, {}).Style("DocTabRow").Background(true).Get(); // (the dark tab row, as over the viewports)
        m_AssetTabRow->PaddingFromStyle = true;
        m_AssetTabRow->StyleClasses = { "NoDividerBefore" }; // (the menu row above it is lighter: no line needed)
        m_AssetTabRow->WidthMode = NoxUI::UISizeMode::Fill;
        m_AssetTabRow->HeightMode = NoxUI::UISizeMode::Auto;
        m_AssetTabRow->ClipChildren = true;
        m_AssetTabRow->Visible = false;

        // Inner dock space inside "Viewports" holds Viewport 1..4 (matching ImGui NoxViewportDockSpace),
        // so Toolbar / Scene Hierarchy can dock across the full width/height of all 4 viewports cleanly.
        m_ViewportDockSpace = NoxUI::MakeUI<NoxUI::UIDockSpace>();
        m_ViewportDockSpace->WidthMode = NoxUI::UISizeMode::Fill;
        m_ViewportDockSpace->HeightMode = NoxUI::UISizeMode::Fill;
        m_ViewportDockSpace->SetContext(&uiLayer->GetContext());
        m_ViewportDockSpace->AddPanel(
            "Viewport",
            m_ViewportSlotRoots[0],
            NoxUI::UIDockDropZone::Center,
            {},
            0.5f,
            (OpenViewportCount() > 1)
                ? NoxUI::UIDockNodeFlags::NoUndocking
                : (NoxUI::UIDockNodeFlags::NoUndocking | NoxUI::UIDockNodeFlags::NoTabBar)
        );

        for (int index = 1; index < kMaxViewports; ++index)
        {
            if (m_Viewports[index].Open)
            {
                const NoxUI::UIDockDropZone zone = (index == 2) ? NoxUI::UIDockDropZone::Bottom : NoxUI::UIDockDropZone::Right;
                const std::string target = (index == 3 && m_Viewports[1].Open) ? std::string(m_Viewports[1].Title) : std::string("Viewport");
                const NoxUI::UIDockDropZone useZone = (index == 3 && m_Viewports[1].Open) ? NoxUI::UIDockDropZone::Bottom : zone;
                m_ViewportDockSpace->AddPanel(m_Viewports[index].Title, m_ViewportSlotRoots[index], useZone, target, 0.5f);
            }
        }

        // Dock outer panels: Viewports Center -> Scene Hierarchy Left -> Toolbar Top of Viewports (no tab strip)
        auto viewportsRoot = NoxUI::VStack(0.0f, { m_ViewportTopRow, m_ToolStripRoot, m_ViewportDockSpace }).Get();
        viewportsRoot->WidthMode = NoxUI::UISizeMode::Fill;
        viewportsRoot->HeightMode = NoxUI::UISizeMode::Fill;
        uiLayer->AddPanel(
            "Viewports",
            viewportsRoot,
            NoxUI::UIDockDropZone::Center,
            {},
            0.5f,
            NoxUI::UIDockNodeFlags::CentralNode
        );

        if (m_ShowSceneHierarchy)
        {
            uiLayer->AddPanel(
                "Scene Hierarchy",
                m_SceneHierarchyPanel.BuildUI(),
                NoxUI::UIDockDropZone::Left,
                "Viewports",
                0.155f
            );
        }

        auto openRendererSettings = [this, uiLayer]()
        {
            if (!m_RendererSettings.GetRoot())
                m_RendererSettings.BuildUI(&uiLayer->GetContext());
            OpenToolWindow("Renderer Settings", m_RendererSettings.GetRoot(), { 1400.0f, 900.0f }, { 1100.0f, 700.0f });
        };
        m_InspectorPanel.SetRendererSettingsCallback([this, openRendererSettings]() {
            openRendererSettings();
            m_RendererSettings.ShowShadows();
        });
        if (m_ShowInspector)
        {
            uiLayer->AddPanel(
                "Inspector",
                m_InspectorPanel.BuildUI(),
                NoxUI::UIDockDropZone::Right,
                "Viewports",
                0.29f
            );
        }

        // The Content Browser and the Output Log: in the drawer (opened from the status bar), or docked under the viewports when
        // the saved layout has them there ("Dock in Layout").
        auto dockButton = [this](DrawerPage page)
        {
            Ref<NoxUI::UIButton> button = NoxUI::MakeUI<NoxUI::UIButton>("Dock in Layout", [this, page]() { DockPage(page); });
            button->Padding = NoxUI::UIThickness::Symmetric(10.0f, 2.0f);
            button->HeightMode = NoxUI::UISizeMode::Fixed;
            button->FixedSize = { 0.0f, 26.0f };
            button->Tooltip = "Keep it open as a tab under the viewport (Window > Back to Drawer puts it back here)";
            return button;
        };
        m_ContentDockButton = dockButton(DrawerPage::Content);
        m_LogDockButton = dockButton(DrawerPage::Log);
        m_ContentBrowserPanel.SetToolbarExtra(m_ContentDockButton);
        m_OutputLogPanel.SetToolbarExtra(m_LogDockButton);
        m_ContentBrowserRoot = m_ContentBrowserPanel.BuildUI();
        m_OutputLogRoot = m_OutputLogPanel.BuildUI();

        std::string savedLayout;
        if (loadSavedLayout)
        {
            std::ifstream layoutFile(LayoutDirectory() / kLayoutFile);
            std::stringstream ss;
            ss << layoutFile.rdbuf();
            savedLayout = ss.str();
        }
        if (savedLayout.find("Content Browser") != std::string::npos)
            uiLayer->AddPanel("Content Browser", m_ContentBrowserRoot, NoxUI::UIDockDropZone::Bottom, "Viewports", 0.30f);
        if (savedLayout.find("Output Log") != std::string::npos)
        {
            const bool besideBrowser = savedLayout.find("Content Browser") != std::string::npos;
            uiLayer->AddPanel("Output Log", m_OutputLogRoot, besideBrowser ? NoxUI::UIDockDropZone::Center : NoxUI::UIDockDropZone::Bottom,
                              besideBrowser ? "Content Browser" : "Viewports", 0.30f);
        }

        // Full-workspace tab host inside UIDrawerHost: child 0 is the 3D Scene UIDockSpace,
        // and any open Unreal-style document tabs (e.g. UI Studio .nui screens) swap in cleanly here
        // while keeping the Content Drawer & Output Log accessible over every tab.
        m_WorkspaceHost = NoxUI::MakeUI<NoxUI::UIOverlayBox>();
        m_WorkspaceHost->WidthMode = NoxUI::UISizeMode::Fill;
        m_WorkspaceHost->HeightMode = NoxUI::UISizeMode::Fill;
        m_WorkspaceHost->StyleClass = "Workspace"; // (the room around the lifted panels: the page shows there)
        m_WorkspaceHost->PaddingFromStyle = true;
        m_WorkspaceHost->AddChild(uiLayer->GetDockSpaceRef());

        m_CenterArea = Ref<NoxUI::UIDrawerHost>(new NoxUI::UIDrawerHost(m_WorkspaceHost));
        m_CenterArea->HeightFraction = m_DrawerFraction;
        m_CenterArea->OnResized = [this](float fraction) { m_DrawerFraction = fraction; };
        m_DrawerPage = DrawerPage::None;

        // Status bar (sheet u10-4-ayu-mirage.png): the drawer's tabs, the log's warnings / errors beside the Output Log tab and what
        // runs on the left; the Profiler and the Render Graph, and whether everything is saved, on the right. Toasts stack above it
        // at the right.
        Ref<StatusTabButton> contentTab(new StatusTabButton("Content Drawer", "lucide:folder", [this]() { ToggleDrawer(DrawerPage::Content); }));
        contentTab->Tooltip = "The Content Browser (Ctrl+Space)";
        Ref<StatusTabButton> logTab(new StatusTabButton("Output Log", "lucide:square-terminal", [this]() { ToggleDrawer(DrawerPage::Log); }));
        logTab->Tooltip = "The Output Log and the console's Cmd line (the ` key)";
        m_ContentDrawerTab = contentTab;
        m_LogDrawerTab = logTab;
        m_StatusActivity = NoxUI::MakeUI<StatusActivityElement>();
        m_StatusActivity->WidthMode = NoxUI::UISizeMode::Fill;
        m_StatusActivity->Margin = NoxUI::UIThickness{ 8.0f, 0.0f, 0.0f, 0.0f };
        m_StatusActivity->Tooltip = "Imports, script builds, assets loading and textures streaming show here; Ready when nothing runs";
        m_StatusCounts = Ref<NoxUI::UIElement>(new StatusCountsElement(m_OutputLogPanel, [this]() { ShowOutputLog(); }));
        auto statusIcon = [](const char* icon, const char* tooltip, std::function<void()> onClick)
        {
            auto button = NoxUI::Button(tooltip, std::move(onClick)).Tooltip(tooltip).Get();
            button->StyleClass = "StatusIconButton";
            button->Icon = icon;
            button->IconReplacesText = true;
            button->AutoIcon = false;
            button->WidthMode = NoxUI::UISizeMode::Auto;
            button->HeightMode = NoxUI::UISizeMode::Auto;
            button->VAlign = NoxUI::UIAlignment::Center;
            return button;
        };
        auto profilerButton = statusIcon("lucide:activity", "Profiler", [this]() { OpenProfilerWindow(); });
        auto renderGraphButton = statusIcon("lucide:workflow", "Render Graph", [this]() { OpenRenderGraphWindow(); });
        // Everything saved, or what is not (the scene, an asset editor, the mixer): a click saves all, as File > Save All.
        auto saveState = NoxUI::Button("All saved", [this]() { if (HasUnsavedChanges()) m_Commands.Execute("File.SaveAll"); }).Get();
        saveState->StyleClass = "StatusSaveState";
        saveState->Icon = "lucide:check";
        saveState->AutoIcon = false;
        saveState->WidthMode = NoxUI::UISizeMode::Auto;
        saveState->HeightMode = NoxUI::UISizeMode::Auto;
        saveState->VAlign = NoxUI::UIAlignment::Center;
        m_StatusSaveState = saveState;
        m_StatusCounts->VAlign = NoxUI::UIAlignment::Center;
        m_StatusBar = NoxUI::HStack(4.0f, { contentTab, logTab, m_StatusActivity, m_StatusCounts, profilerButton, renderGraphButton, saveState })
                          .Style("StatusBar").Background(true).Get();
        m_StatusBar->PaddingFromStyle = true;
        m_StatusBar->WidthMode = NoxUI::UISizeMode::Fill;
        m_StatusBar->HeightMode = NoxUI::UISizeMode::Auto;
        const auto& theme = uiLayer->GetContext().GetTheme();
        const float barHeight = theme ? theme->Resolve("StatusBar", "", NoxUI::UIState::Normal).Height : 0.0f;
        uiLayer->GetContext().SetToastBottomInset((barHeight > 0.0f ? barHeight : kStatusBarHeight) + 6.0f);
        RefreshStatusBar();

        if (loadSavedLayout)
        {
            bool shouldLoad = true;
            std::ifstream layoutFile(LayoutDirectory() / kLayoutFile);
            if (layoutFile.is_open())
            {
                std::stringstream ss;
                ss << layoutFile.rdbuf();
                const std::string saved = ss.str();
                if (saved.find("Viewports") == std::string::npos)
                    shouldLoad = false;
            }
            if (shouldLoad)
            {
                if (const auto& dock = uiLayer->GetDockSpaceRef(); dock && std::filesystem::exists(LayoutDirectory() / kLayoutFile))
                {
                    dock->LoadLayout(LayoutDirectory() / kLayoutFile);
                    // Upgrade older saved layouts that still had the legacy proportional Toolbar panel docked above Viewports.
                    dock->RemovePanel("Toolbar");
                }
                if (m_ViewportDockSpace && std::filesystem::exists(LayoutDirectory() / kViewportDockLayoutFile))
                    m_ViewportDockSpace->LoadLayout(LayoutDirectory() / kViewportDockLayoutFile);
            }
        }
        SyncViewportTabBars();

        auto menuBar = NoxUI::MakeUI<NoxUI::UIMenuBar>();
        menuBar->AddDynamicMenu("File", [this, uiLayer]() -> std::vector<NoxUI::UIMenuItem>
        {
            return {
                {"New Project", "", [this]() { ConfirmUnsavedChanges("making a new project", [this]() { NewProjectAsync(); }); }},
                {"Open Project", m_Commands.ShortcutText("File.OpenProject"), [this]() { m_Commands.Execute("File.OpenProject"); }},
                {"Project Manager", "", [this]() { ConfirmUnsavedChanges("closing this project", [this]() { OpenProjectManager(); }); }, false, true, false, false,
                 "Close this project and show the Project Manager (unsaved changes are asked about first)."},
                {"", "", {}, true},
                {"New Scene", m_Commands.ShortcutText("File.NewScene"), [this]() { m_Commands.Execute("File.NewScene"); }},
                {"Save", m_Commands.ShortcutText("File.SaveScene"), [this]() { m_Commands.Execute("File.SaveScene"); }},
                {"Save Scene As", m_Commands.ShortcutText("File.SaveSceneAs"), [this]() { m_Commands.Execute("File.SaveSceneAs"); }},
                {"Save All", m_Commands.ShortcutText("File.SaveAll"), [this]() { m_Commands.Execute("File.SaveAll"); }, false, true, false, false,
                 "The scene, every asset editor's unsaved edits, the materials edited in the Inspector and the mixer."},
                {"", "", {}, true},
                {"Save Project as Template", "", [this]() { ShowSaveTemplateDialog(); }, false, true, false, false,
                 "Copies this project (assets, scenes, scripts, settings) into your templates: the Project Manager's New Project page lists it."},
                {"", "", {}, true},
                {"Package Game", "", [this]() { ShowPackageDialog(false); }, false, true, false, false,
                 "A folder that runs the game on its own (the runtime, scripts, shaders and the cooked assets the scenes need)."},
                {"Package Server", "", [this]() { ShowPackageDialog(true); }, false, true, false, false,
                 "A dedicated server build (no window, GPU or sound; clients join with --connect)."},
                {"", "", {}, true},
                {"Save Layout", "", [this]()
                {
                    SaveLayoutFiles();
                    Notify(NoxUI::UINotificationSeverity::Success, "Layout saved", "In the project's Saved/Layout folder (it is also saved on exit).");
                }},
                {"Exit", "Alt+F4", [this]() { ConfirmUnsavedChanges("quitting", []() { Application::Get().Shutdown(); }); }}
            };
        });

        menuBar->AddDynamicMenu("Edit", [this]() -> std::vector<NoxUI::UIMenuItem>
        {
            const bool editing = m_SceneState == SceneState::Edit;
            const std::string undoLabel = m_History.CanUndo() ? "Undo " + m_History.GetUndoName() : std::string("Undo");
            const std::string redoLabel = m_History.CanRedo() ? "Redo " + m_History.GetRedoName() : std::string("Redo");
            char historyText[96];
            const size_t steps = m_History.GetStateCount() > 0 ? m_History.GetStateCount() - 1 : 0;
            std::snprintf(historyText, sizeof(historyText), "History: %zu steps, %.1f MB",
                          steps, static_cast<double>(m_History.GetMemoryBytes()) / (1024.0 * 1024.0));
            return {
                {undoLabel, m_Commands.ShortcutText("Edit.Undo"), [this]() { m_Commands.Execute("Edit.Undo"); }, false, m_Commands.CanExecute("Edit.Undo")},
                {redoLabel, m_Commands.ShortcutText("Edit.Redo"), [this]() { m_Commands.Execute("Edit.Redo"); }, false, m_Commands.CanExecute("Edit.Redo")},
                {"", "", {}, true},
                {"Duplicate", m_Commands.ShortcutText("Edit.Duplicate"), [this]() { m_Commands.Execute("Edit.Duplicate"); }, false, m_Commands.CanExecute("Edit.Duplicate")},
                {"Delete", m_Commands.ShortcutText("Edit.Delete"), [this]() { m_Commands.Execute("Edit.Delete"); }, false, m_Commands.CanExecute("Edit.Delete")},
                {"Snap Selection to Floor", m_Commands.ShortcutText("Edit.SnapToFloor"), [this]() { m_Commands.Execute("Edit.SnapToFloor"); }, false, m_Commands.CanExecute("Edit.SnapToFloor")},
                {"", "", {}, true},
                {"Keyboard Shortcuts", "", [this]() { m_Commands.Execute("Edit.KeyboardShortcuts"); }, false, true, false, false,
                 "Every command and its keys; click a key to change it."},
                {"", "", {}, true},
                {historyText, "", {}, false, false, false, true}
            };
        });

        // (No Create menu: entities and shapes are made with the Scene Hierarchy's + button or a right-click in it, as in Unreal and
        // Godot. The editor's own tools are under Tools.)
        menuBar->AddDynamicMenu("Tools", [this]() -> std::vector<NoxUI::UIMenuItem>
        {
            std::vector<NoxUI::UIMenuItem> items = {
                {"Streaming Test World", "", [this]() { ShowStreamingTestWorldDialog(); }, false, !m_TestWorldGeneration && m_SceneState == SceneState::Edit, false, false,
                 "A world partition larger than RAM and VRAM (every cell its own terrain mesh and texture), to fly through and see streaming keep up."},
                {"Cancel Streaming Test World", "", [this]() { CancelStreamingTestWorld(); }, false, m_TestWorldGeneration != nullptr, false, false,
                 "Stops the generation (what was written stays on disk, unregistered)."}
            };
#if NOX_WITH_MCP
            items.push_back({"", "", {}, true});
            items.push_back({"MCP Server", "", {}, false, true, false, false, "", BuildMcpMenu()});
#endif
            return items;
        });

        menuBar->AddDynamicMenu("Window", [this, uiLayer, openRendererSettings]() -> std::vector<NoxUI::UIMenuItem>
        {
            std::vector<NoxUI::UIMenuItem> viewportItems = {
                {"1 Viewport", "", [this]() { ApplyViewportLayout(ViewportLayout::One); }},
                {"2 Side by Side", "", [this]() { ApplyViewportLayout(ViewportLayout::TwoSideBySide); }},
                {"2 Stacked", "", [this]() { ApplyViewportLayout(ViewportLayout::TwoStacked); }},
                {"3 Viewports", "", [this]() { ApplyViewportLayout(ViewportLayout::Three); }},
                {"4 Viewports (2 x 2)", "", [this]() { ApplyViewportLayout(ViewportLayout::Four); }},
                {"", "", {}, true}
            };
            for (int index = 1; index < kMaxViewports; ++index)
            {
                const bool open = m_Viewports[index].Open;
                viewportItems.push_back({
                    m_Viewports[index].Title,
                    "",
                    [this, index, open]()
                    {
                        if (open)
                            CloseViewport(index);
                        else
                            OpenViewport(index);
                    },
                    false, true, open
                });
            }
            viewportItems.push_back({"", "", {}, true});
            viewportItems.push_back({"Click a viewport to use it; drag its tab to move it", "", {}, false, false, false, true});

            std::vector<NoxUI::UIMenuItem> animGraphItems;
            if (Ref<Project> project = Project::GetActive(); project && project->GetEditorAssetManager())
            {
                for (const auto& [handle, metadata] : project->GetEditorAssetManager()->GetAssetRegistry())
                {
                    if (metadata.Type != AssetType::AnimationGraph)
                        continue;
                    const AssetHandle graphHandle = handle;
                    animGraphItems.push_back({metadata.FilePath.stem().string(), "", [this, graphHandle]() { OpenAsset(graphHandle); }, false, true, false, false,
                                              "Opens the graph in its editor window"});
                }
            }
            if (animGraphItems.empty())
                animGraphItems.push_back({"No .nanimgraph assets found", "", {}, false, false, false, true});

            return {
                {"Scene Hierarchy", "", [this, uiLayer]()
                {
                    m_ShowSceneHierarchy = !m_ShowSceneHierarchy;
                    if (const auto& dock = uiLayer->GetDockSpaceRef())
                    {
                        if (m_ShowSceneHierarchy)
                            dock->AddPanel("Scene Hierarchy", m_SceneHierarchyPanel.BuildUI(), NoxUI::UIDockDropZone::Left, "Viewports", 0.155f);
                        else
                            dock->RemovePanel("Scene Hierarchy");
                    }
                }, false, true, m_ShowSceneHierarchy},
                {"Inspector", "", [this, uiLayer]()
                {
                    m_ShowInspector = !m_ShowInspector;
                    if (const auto& dock = uiLayer->GetDockSpaceRef())
                    {
                        if (m_ShowInspector)
                        {
                            dock->AddPanel("Inspector", m_InspectorPanel.BuildUI(), NoxUI::UIDockDropZone::Right, "Viewports", 0.29f);
                            m_InspectorPanel.MarkDirty();
                            m_InspectorPanel.Update();
                        }
                        else
                        {
                            dock->RemovePanel("Inspector");
                        }
                    }
                }, false, true, m_ShowInspector},
                {"Play Controls", "", [this]()
                {
                    m_ShowToolBar = !m_ShowToolBar;
                    if (m_ToolBar)
                        m_ToolBar->Visible = m_ShowToolBar;
                }, false, true, m_ShowToolBar},
                {"Renderer Settings", "", openRendererSettings, false, true, false, false, "How this session renders: debug views, exposure, upscaling, shadows, ray tracing, GI, denoisers, streaming, post effects (not saved)."},
                {"Project Settings", "", [this, uiLayer]()
                {
                    if (!m_ProjectSettings.GetRoot())
                        m_ProjectSettings.BuildUI(&uiLayer->GetContext());
                    OpenToolWindow("Project Settings", m_ProjectSettings.GetRoot(), { 1400.0f, 900.0f }, { 1100.0f, 700.0f });
                }, false, true, false, false, "What the project keeps: start scene, render quality and its saved settings, game window, physical surfaces."},
                {"Render Graph", "", [this]() { OpenRenderGraphWindow(); }, false, true, false, false, "The frame's passes, resources, validation and a texture inspector; culling and LOD switches."},
                {"Tile Palette", "", []() { if (Editor2D::Get().ShowPalette) Editor2D::Get().ShowPalette(); }, false, true, false, false, "The tiles to paint the selected Tilemap with."},
                {"Preview Scene Settings", "", []() { OpenPreviewSceneSettingsWindow(); }, false, true, false, false,
                 "The asset windows' preview scene: floor, grid, light, environment, sky lighting and profiles (Unreal's Preview Scene Settings)."},
                {"Content Browser", m_Commands.ShortcutText("Window.ContentDrawer"), [this]() { ShowPage(DrawerPage::Content); }, false, true, false, false,
                 "In the drawer over the viewport (or its tab, when it is docked in the layout)."},
                {"Output Log", m_Commands.ShortcutText("Window.OutputLogCommand"), [this]() { ShowPage(DrawerPage::Log); }},
                {IsPanelDocked("Content Browser") ? "Content Browser: Back to Drawer" : "Content Browser: Dock in Layout", "",
                 [this]() { if (IsPanelDocked("Content Browser")) UndockPage(DrawerPage::Content); else DockPage(DrawerPage::Content); }},
                {IsPanelDocked("Output Log") ? "Output Log: Back to Drawer" : "Output Log: Dock in Layout", "",
                 [this]() { if (IsPanelDocked("Output Log")) UndockPage(DrawerPage::Log); else DockPage(DrawerPage::Log); }},
                {"Profiler", "", [this]() { OpenProfilerWindow(); }, false, true, false, false, "Frame times, the frame's timeline per thread and GPU queue, scopes, spikes and captures."},
                {"World Partition", "", [this, uiLayer]()
                {
                    if (!m_WorldPartitionPanel.GetRoot())
                        m_WorldPartitionPanel.BuildUI(&uiLayer->GetContext());
                    OpenToolWindow("World Partition", m_WorldPartitionPanel.GetRoot(), { 1100.0f, 700.0f });
                }, false, true, false, false, "A world's cells on a map: load and unload them, its settings, HLODs."},
                {"Levels", "", [this, uiLayer]()
                {
                    if (!m_LevelsPanel.GetRoot())
                        m_LevelsPanel.BuildUI(&uiLayer->GetContext());
                    OpenToolWindow("Levels", m_LevelsPanel.GetRoot(), { 1000.0f, 420.0f });
                }, false, true, false, false, "The open scene and its sub-levels: current, visible, locked, loading, placement."},
                {AudioMixer::IsDirty() ? "Mixer *" : "Mixer", "", [this]() { OpenMixerWindow(); }, false, true, false, false, "The project's audio mixer: buses, effects, sends, ducking, snapshots, acoustics (* : unsaved)."},
                {"Viewports", "", {}, false, true, false, false, "", std::move(viewportItems)},
                {"Animation Graphs", "", {}, false, true, false, false, "", std::move(animGraphItems)},
                {"", "", {}, true},
                {"Open Documents", m_Commands.ShortcutText("Window.Documents"), [this]() { ShowDocuments(); }},
                {"Restore Documents", "", [this]() {
                    NoxUI::UIModal::ShowCustom(Application::Get().GetUILayer()->GetContext(), "Restore Documents",
                        NoxUI::MakeUI<NoxUI::UILabel>("When reopening this project", 16.f),
                        {{"Ask", [this]() { m_RestorePolicy = 0; }}, {"Always", [this]() { m_RestorePolicy = 1; }},
                         {"Never", [this]() { m_RestorePolicy = 2; }}}, 460.f);
                }},
                {"Reset Layout", "", [this]() { ConfirmUnsavedChanges("resetting the layout (it closes the asset editor windows)", [this]() { m_ResetLayoutRequested = true; }, UnsavedAssets); }, false, true, false, false,
                 "Back to the default panels (closes windows torn off into their own OS window and the graph and material windows); the saved layout is replaced."},
                {"Reload Theme", "", [uiLayer]() { uiLayer->ReloadTheme(); }}
            };
        });

        menuBar->AddDynamicMenu("Script", [this]() -> std::vector<NoxUI::UIMenuItem>
        {
            const bool waitForDbg = ScriptEngine::GetWaitForDebugger();
            const bool canReload = ScriptEngine::IsInitialized();
            std::vector<NoxUI::UIMenuItem> items = {
                {"Build and Reload", m_Commands.ShortcutText("Script.Build"), [this]() { m_Commands.Execute("Script.Build"); }, false, m_Commands.CanExecute("Script.Build")},
                {"Reload assembly", m_Commands.ShortcutText("Script.ReloadAssembly"), [this]() { m_Commands.Execute("Script.ReloadAssembly"); }, false, canReload},
                {"Build on Save", "", [this]() { m_ScriptBuilder.AutoBuild = !m_ScriptBuilder.AutoBuild; }, false, true, m_ScriptBuilder.AutoBuild, false,
                 "Saving a .cs file of the project builds its scripts and reloads them a moment later."},
                {"Wait for Debugger on Play", "", [waitForDbg]() { ScriptEngine::SetWaitForDebugger(!waitForDbg); }, false, true, waitForDbg, false,
                 "Play waits (up to 60 s) until a .NET debugger attaches to the editor, then breaks once."}
            };
            if (!m_ScriptBuilder.GetStatus().empty())
            {
                items.push_back({"", "", {}, true});
                items.push_back({m_ScriptBuilder.GetStatus(), "", {}, false, false, false, true});
            }
            return items;
        });

        Renderer* renderer = Application::Get().GetRenderer();
        auto vsyncBox = NoxUI::CheckBox("VSync", renderer ? renderer->getVSync() : false, [renderer](bool enabled)
        {
            if (renderer)
                renderer->setVSync(enabled);
        }).VAlign(NoxUI::UIAlignment::Center).Margin(6.0f, 0.0f);

        m_FpsLabel = NoxUI::Label("FPS: --.-").VAlign(NoxUI::UIAlignment::Center).Margin(10.0f, 0.0f);
        m_FpsLabel->UseColorOverride = true;
        m_FpsLabel->ColorOverride = NoxUI::ThemeColor("FpsText", { 0.72f, 0.76f, 0.82f, 1.0f });

        // The menu bar's row: the menus at the left, the play controls in the middle of the window (one place for the whole editor,
        // as Unity's toolbar and Unreal's Play), the multiplayer status, VSync and FPS at the right. The two sides share the width
        // equally, so the pill stays centred; each side clips what does not fit.
        menuBar->DrawBackground = false;
        menuBar->WidthMode = NoxUI::UISizeMode::Auto;
        auto menuSide = NoxUI::HStack(0.0f, { menuBar }).Get();
        menuSide->WidthMode = NoxUI::UISizeMode::Fill;
        menuSide->HeightMode = NoxUI::UISizeMode::Auto;
        menuSide->ClipChildren = true;
        auto statusSpacer = NoxUI::MakeUI<NoxUI::UIElement>();
        statusSpacer->WidthMode = NoxUI::UISizeMode::Fill;
        auto statusSide = NoxUI::HStack(0.0f, { statusSpacer, m_PlayNetStatusLabel, vsyncBox, m_FpsLabel }).Get();
        statusSide->WidthMode = NoxUI::UISizeMode::Fill;
        statusSide->HeightMode = NoxUI::UISizeMode::Fill;
        statusSide->ClipChildren = true;
        auto menuRow = NoxUI::HStack(8.0f, { menuSide, m_ToolBar, statusSide }).Get();
        menuRow->StyleClass = "MenuBar";
        menuRow->DrawBackground = true;
        menuRow->WidthMode = NoxUI::UISizeMode::Fill;
        menuRow->HeightMode = NoxUI::UISizeMode::Fixed;
        menuRow->FixedSize.y = 38.f;
        menuRow->Padding = NoxUI::UIThickness::Symmetric(0.0f, 3.0f);
        menuRow->Margin = NoxUI::UIThickness::Symmetric(0.0f, 0.0f);

        // The window: one colour, a 1 px line over the status bar (EditorShell's gap and divider); the menu row needs none, the dark
        // tab rows under it already part it from the panels.
        m_CenterArea->StyleClasses = { "NoDividerBefore" };
        uiLayer->SetRoot(
            NoxUI::VStack(0.0f, {
                           menuRow,
                           m_AssetTabRow,
                           m_CenterArea,
                           m_StatusBar
                       })
            .Padding(0.0f)
            .Style("EditorShell")
            .Background(true)
        );
        RefreshDocumentTabs();
        m_LayoutBuilt = true;
        if (const auto& dock = uiLayer->GetDockSpaceRef())
            m_SavedMainDockVersion = dock->GetLayoutVersion();
        if (m_ViewportDockSpace)
            m_SavedViewportDockVersion = m_ViewportDockSpace->GetLayoutVersion();
        m_LayoutAutoSavePending = false;
    }

    void EditorLayer::OpenAsset(AssetHandle handle)
    {
        if (handle == 0 || !AssetManager::IsAssetHandleValid(handle))
            return;

        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer || !uiLayer->GetDockSpaceRef())
            return;

        const AssetType type = AssetManager::GetAssetType(handle);
        if (type == AssetType::Scene)
        {
            OpenScene(handle);
            return;
        }
        if (type == AssetType::Prefab)
        {
            OpenPrefabMode(handle);
            return;
        }
        // A mixer (.nmixer): the project plays through one (Project::AudioMixer, Audio/Mixer.nmixer by default) and the Mixer window
        // edits that one -- as Unreal opens a Submix asset in its own editor. Another .nmixer is not loaded by the engine, so there is
        // nothing to edit it with; say so instead of "no editor".
        if (type == AssetType::AudioMixer)
        {
            const Ref<Project> project = Project::GetActive();
            const std::filesystem::path projectMixer = project ? AudioMixer::ProjectMixerPath(project->GetConfig().AudioMixer) : std::filesystem::path();
            const std::filesystem::path path = project ? project->GetEditorAssetManager()->GetFilePath(handle) : std::filesystem::path();
            if (!project || path.lexically_normal() == projectMixer.lexically_normal())
                OpenMixerWindow();
            else
                Notify(NoxUI::UINotificationSeverity::Info, AssetDisplayName(handle) + " is not the project's mixer",
                       "The game plays through " + projectMixer.generic_string() + " (the project file's AudioMixer); Window > Mixer edits that one. "
                       "This file is not loaded.");
            return;
        }
        // The editor registered for the type (RegisterAssetEditors); one tab or window per asset.
        if (m_AssetEditors.Open(handle) || !AssetManager::IsAssetHandleValid(handle))
        {
            if (m_AssetEditors.GetActiveWorkspaceTab() == handle && IsDrawerOpen())
                CloseDrawer();
            return;
        }
        if (!m_AssetEditors.HasEditorFor(type))
            Notify(NoxUI::UINotificationSeverity::Info, "No editor for " + AssetDisplayName(handle) + " yet",
                   "NoxEditor opens scenes, prefabs, materials, meshes, graphs, animation clips and timelines so far; the old NoxEditor has the other editors.");
    }

    void EditorLayer::RegisterAssetEditors()
    {
        AssetEditorRegistry& registry = m_AssetEditors.GetRegistry();
        const auto graph = [](AssetHandle handle) -> std::unique_ptr<AssetEditor> { return std::make_unique<NodeGraphEditor>(handle); };
        registry.Register(AssetType::AnimationGraph, graph);
        registry.Register(AssetType::AudioGraph, graph);
        registry.Register(AssetType::MaterialGraph, graph);
        registry.Register(AssetType::Material, [](AssetHandle handle) -> std::unique_ptr<AssetEditor> { return std::make_unique<MaterialEditor>(handle); });
        // Meshes (.nmesh skinned, .nsmesh static): the Mesh window -- outline, preview with its own LOD settings, details.
        const auto mesh = [this](AssetHandle handle) -> std::unique_ptr<AssetEditor>
        {
            MeshEditor::Hooks hooks;
            hooks.ActiveScene = [this]() { return m_ActiveScene; };
            return std::make_unique<MeshEditor>(handle, std::move(hooks));
        };
        registry.Register(AssetType::Mesh, mesh);
        registry.Register(AssetType::StaticMesh, mesh);
        registry.Register(AssetType::AnimationSequence, [](AssetHandle handle) -> std::unique_ptr<AssetEditor> { return std::make_unique<AnimationClipEditor>(handle); });
        registry.Register(AssetType::InputAction, [](AssetHandle handle) -> std::unique_ptr<AssetEditor> { return std::make_unique<InputActionEditor>(handle); });
        registry.Register(AssetType::InputMappingContext, [](AssetHandle handle) -> std::unique_ptr<AssetEditor> { return std::make_unique<InputMappingContextEditor>(handle); });
        registry.Register(AssetType::SpriteFrames, [](AssetHandle handle) -> std::unique_ptr<AssetEditor> { return std::make_unique<SpriteFramesEditor>(handle); });
        registry.Register(AssetType::TileSet, [](AssetHandle handle) -> std::unique_ptr<AssetEditor> { return std::make_unique<TileSetEditor>(handle); });
        registry.Register(AssetType::VoxelWorldGenerator, [this](AssetHandle handle) -> std::unique_ptr<AssetEditor>
        {
            // The map shows the open scene's world: its seed and voxel size.
            return std::make_unique<WorldGeneratorEditor>(handle, [this, handle](int32_t& seed, float& voxelSize)
            {
                if (!m_ActiveScene)
                    return false;
                for (const auto entity : m_ActiveScene->GetAllEntitiesWith<VoxelWorldComponent>())
                {
                    const VoxelWorldComponent& world = Entity{ entity, m_ActiveScene.get() }.GetComponent<VoxelWorldComponent>();
                    if (world.Generator != handle)
                        continue;
                    seed = world.Seed;
                    voxelSize = world.VoxelSize;
                    return true;
                }
                return false;
            });
        });
        registry.Register(AssetType::Timeline, [this](AssetHandle handle) -> std::unique_ptr<AssetEditor>
        {
            TimelineEditor::Hooks timelineHooks;
            timelineHooks.ActiveScene = [this]() { return m_ActiveScene; };
            timelineHooks.Editing = [this]() { return m_SceneState == SceneState::Edit; };
            timelineHooks.Selected = [this]() { return m_Selection.GetPrimary(); };
            return std::make_unique<TimelineEditor>(handle, std::move(timelineHooks));
        });
        registry.Register(AssetType::Vfx, [this](AssetHandle handle) -> std::unique_ptr<AssetEditor>
        {
            VfxEditor::Hooks vfxHooks;
            vfxHooks.ActiveScene = [this]() { return m_ActiveScene; };
            return std::make_unique<VfxEditor>(handle, std::move(vfxHooks));
        });
        registry.Register(AssetType::UIDocument, [this](AssetHandle handle) -> std::unique_ptr<AssetEditor>
        {
            UIStudioEditor::Hooks uiHooks;
            uiHooks.ActiveScene = [this]() { return m_ActiveScene; };
            return std::make_unique<UIStudioEditor>(handle, std::move(uiHooks));
        });

        AssetEditorManager::Hooks hooks;
        hooks.Notify = [this](NoxUI::UINotification note) { Notify(note.Severity, std::move(note.Title), std::move(note.Message)); };
        hooks.AskSave = [this](const std::string& text, std::function<void()> save, std::function<void()> dontSave)
        {
            ShowSaveChangesDialog(text, std::move(save), std::move(dontSave));
        };
        hooks.OpenAsset = [this](AssetHandle handle) { OpenAsset(handle); };
        hooks.OnWorkspaceTabsChanged = [this]() { RefreshDocumentTabs(); };
        m_AssetEditors.SetHooks(std::move(hooks));

        RendererSettingsPanel::Hooks rendererHooks;
        rendererHooks.Render = m_Renderer;
        rendererHooks.Camera = &m_EditorCamera;
        rendererHooks.Hovered = [this]() { return m_HoveredEntity; };
        rendererHooks.DumpFrameGraph = [this]()
        {
            // Next to Nox.log; open the .dot files with GraphViz.
            const std::filesystem::path directory = std::filesystem::current_path();
            if (!m_ActiveScene || !m_ActiveScene->DumpSystemGraphs(directory))
                return false;
            Notify(NoxUI::UINotificationSeverity::Success, "Frame graph written", (directory / "SceneUpdate.dot").generic_string());
            return true;
        };
        m_RendererSettings.SetHooks(std::move(rendererHooks));

        ProjectSettingsPanel::Hooks projectHooks;
        projectHooks.Render = m_Renderer;
        projectHooks.ApplyQuality = [this](int quality) { ApplyQualityPreset(quality); };
        projectHooks.OpenAsset = [this](uint64_t handle) { OpenAsset(AssetHandle(handle)); };
        projectHooks.HasUnsavedEditor = [this](uint64_t handle)
        {
            const AssetEditor* editor = m_AssetEditors.Find(AssetHandle(handle));
            return editor && editor->IsDirty();
        };
        projectHooks.AssetWritten = [this](uint64_t handle)
        {
            if (AssetEditor* editor = m_AssetEditors.Find(AssetHandle(handle)); editor && !editor->IsDirty())
                editor->RevertToDisk();
        };
        projectHooks.AssetsCreated = [this]() { m_ContentBrowserPanel.Refresh(); };
        projectHooks.MoveScriptsFolder = [this](const std::filesystem::path& relative, bool& moved) -> std::string
        {
            moved = false;
            if (!Project::GetActive())
                return "No project is open.";
            if (m_ScriptBuilder.IsBuilding())
                return "A script build is running: wait for it to finish (the status bar), then choose the folder again.";
            // The build's file watcher lets go of the folder first (on Windows a watched folder cannot be renamed).
            m_ScriptBuilder.SetProject({});
            std::string message;
            moved = ProjectLibrary::MoveScriptsFolder(Project::GetActiveProjectDirectory(), Project::GetActiveAssetDirectory(),
                                                      Project::GetActive()->GetConfig(), relative, message);
            if (moved)
                Project::SaveActive();
            m_ScriptBuilder.SetProject(ScriptEngine::GetProjectScriptsProject());
            m_ContentBrowserPanel.Refresh();
            if (!moved)
            {
                Notify(NoxUI::UINotificationSeverity::Error, "Scripts folder not moved", message);
                return message;
            }
            m_ScriptBuilder.RequestBuild();
            const std::string where = Project::GetActive()->GetConfig().ScriptsDirectory.generic_string() + "/";
            Notify(message.empty() ? NoxUI::UINotificationSeverity::Success : NoxUI::UINotificationSeverity::Warning, "Scripts folder moved",
                   message.empty() ? "The C# scripts are in " + where + " now; building them." : message);
            return message.empty() ? "Moved to " + where + "." : message;
        };
        projectHooks.SurfaceRenamed = [this](const std::string& from, const std::string& to)
        {
            if (!m_ActiveScene)
                return;
            bool changed = false;
            for (auto [entity, body] : m_ActiveScene->GetAllEntitiesWith<RigidBody3DComponent>().each())
            {
                if (body.PhysicalSurface == from)
                {
                    body.PhysicalSurface = to;
                    changed = true;
                }
            }
            if (changed)
                m_HistoryCheckRequested = true; // (the scene changed: an undo step, and unsaved)
        };
        m_ProjectSettings.SetHooks(std::move(projectHooks));

        LevelsPanel::Hooks levelHooks;
        levelHooks.ActiveScene = [this]() { return m_ActiveScene; };
        levelHooks.Editing = [this]() { return m_SceneState == SceneState::Edit && !m_PrefabMode.Active; };
        levelHooks.OpenScene = [this]() { return EditorSceneHandle(); };
        levelHooks.Selection = [this]() { return m_Selection.GetEntities(); };
        levelHooks.Save = [this]() { SaveScene(); };
        levelHooks.SceneChanged = [this]() { m_HistoryCheckRequested = true; m_SceneHierarchyPanel.MarkDirty(); };
        levelHooks.AskSave = [this](const std::string& text, std::function<void()> save, std::function<void()> dontSave)
        {
            ShowSaveChangesDialog(text, std::move(save), std::move(dontSave));
        };
        m_LevelsPanel.SetHooks(std::move(levelHooks));

        WorldPartitionPanel::Hooks worldHooks;
        worldHooks.ActiveScene = [this]() { return m_ActiveScene; };
        worldHooks.Editing = [this]() { return m_SceneState == SceneState::Edit && !m_PrefabMode.Active; };
        worldHooks.StreamingSource = [this]()
        {
            // The camera the cells stream around: the primary camera in Play, the editor camera in Simulate; editing, what the
            // editor camera looks at (where a world opens its cells).
            glm::dvec3 source = m_SceneState == SceneState::Edit ? m_EditorCamera.GetFocalPoint() : m_EditorCamera.GetPosition();
            if (m_SceneState == SceneState::Play && m_ActiveScene)
                if (Entity camera = m_ActiveScene->GetPrimaryCameraEntity(); camera && camera.HasComponent<WorldTransformComponent>())
                    source = camera.GetComponent<WorldTransformComponent>().GetPosition();
            return source;
        };
        worldHooks.Save = [this]() { SaveScene(); };
        worldHooks.SceneChanged = [this]() { m_HistoryCheckRequested = true; };
        worldHooks.BuildHLODs = [this]() { StartHLODBuild(); };
        worldHooks.RunningBuild = [this]() -> const HLODBuilder* { return m_HLODBuild.get(); };
        worldHooks.AskSave = [this](const std::string& text, std::function<void()> save, std::function<void()> dontSave)
        {
            ShowSaveChangesDialog(text, std::move(save), std::move(dontSave));
        };
        m_WorldPartitionPanel.SetHooks(std::move(worldHooks));
    }

    void EditorLayer::CancelHLODBuild(const char* reason)
    {
        if (!m_HLODBuild)
            return;
        NOX_CORE_WARN("Build HLODs cancelled ({}): the HLODs built so far are imported, the HLOD grid is not written", reason);
        Notify(NoxUI::UINotificationSeverity::Warning, "HLOD build cancelled", std::string(reason) + ": the HLOD grid was not written.");
        m_HLODBuild.reset();
    }

    void EditorLayer::StartHLODBuild()
    {
        if (m_HLODBuild || m_SceneLoad || m_SceneState != SceneState::Edit || m_PrefabMode.Active || !m_EditorScene || !m_EditorScene->IsWorldPartitioned())
            return;
        if (m_EditorScenePath.empty())
        {
            Notify(NoxUI::UINotificationSeverity::Warning, "Save the scene first", "Its cells are built from their files.");
            return;
        }
        SaveScene(); // the cells' files are what is built
        m_HLODBuild = CreateScope<HLODBuilder>(m_EditorScene);
        if (m_HLODBuild->Failed())
        {
            m_HLODBuild.reset();
            Notify(NoxUI::UINotificationSeverity::Error, "HLOD build not started", "See the Output Log.");
        }
    }


    void EditorLayer::ApplyQualityPreset(int quality)
    {
        if (!m_Renderer)
            return;
        m_Renderer->ApplyQualityPreset(static_cast<Renderer::RenderQuality>(quality));
        // An orthographic view stays raster only; the preset's features come back when it is left.
        if (m_EditorCamera.IsOrthographic())
        {
            m_OrthoSaved = { true, m_Renderer->isDLSSEnabled(), m_Renderer->getRayTracingEnabled(), m_Renderer->isPathTracingEnabled() };
            m_Renderer->setDLSSEnabled(false);
            m_Renderer->setRayTracingEnabled(false);
            m_Renderer->setPathTracingEnabled(false);
        }
    }

    void EditorLayer::OpenMixerWindow()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;
        if (!m_MixerPanel.GetRoot())
            m_MixerPanel.BuildUI(&uiLayer->GetContext());
        OpenToolWindow("Mixer", m_MixerPanel.GetRoot(), { 1440.0f, 820.0f });
    }

    bool EditorLayer::CanCloseMixerWindow()
    {
        // The Mixer holds the project's mixer, not an asset editor's: unsaved, its window asks like an asset editor's (Save / Don't
        // Save / Cancel). Don't Save reads the file again (the window's history starts over).
        if (!AudioMixer::IsDirty())
            return true;
        auto close = []()
        {
            UILayer* uiLayer = Application::Get().GetUILayer();
            const auto& dock = uiLayer ? uiLayer->GetDockSpaceRef() : nullptr;
            if (dock && !dock->RemovePanel("Mixer"))
                if (NoxUI::UIViewportManager* windows = uiLayer->GetViewportManager())
                    windows->ClosePanel("Mixer");
        };
        const std::string file = AudioMixer::GetPath().empty() ? std::string("the mixer") : AudioMixer::GetPath().filename().string();
        ShowSaveChangesDialog("Save changes to " + file + " before closing the Mixer?",
            [close]()
            {
                if (AudioMixer::Save() && !AudioMixer::IsDirty())
                    close();
            },
            [this, close]()
            {
                AudioMixer::LoadProjectMixer(false);
                m_MixerPanel.Reloaded();
                close();
            });
        return false;
    }

    void EditorLayer::OpenToolWindow(const std::string& title, const Ref<NoxUI::UIElement>& root, NoxUI::UIVec2 size, NoxUI::UIVec2 minSize)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer || !uiLayer->GetDockSpaceRef() || !root)
            return;
        const auto& dock = uiLayer->GetDockSpaceRef();
        if (const Ref<NoxUI::UIWindow> window = dock->FindFloatingWindow(title))
        {
            if (window->OnActivate)
                window->OnActivate();
            return;
        }
        if (dock->FindNodeByPanelTitle(title))
        {
            ActivateDockedTab(*dock, title);
            return;
        }
        if (dock->HasPanel(title))
            return; // (torn off into its own OS window)
        // Fitted inside the editor's window (a small screen or a large UI scale leaves less room than asked), centred in it.
        const NoxUI::UIRect area = dock->GetBounds();
        const NoxUI::UIVec2 room{ std::max(320.0f, area.Width() - 48.0f), std::max(240.0f, area.Height() - 48.0f) };
        const NoxUI::UIVec2 fitted{ std::min(size.x, room.x), std::min(size.y, room.y) };
        const NoxUI::UIVec2 pos{ std::floor((area.Width() - fitted.x) * 0.5f), std::floor((area.Height() - fitted.y) * 0.5f) };
        if (const Ref<NoxUI::UIWindow> window = OpenRememberedWindow(*dock, title, root, pos, fitted, "Tool-" + title))
            window->MinSize = { std::max(window->MinSize.x, std::min(minSize.x, room.x)), std::max(window->MinSize.y, std::min(minSize.y, room.y)) };
    }

    void EditorLayer::UpdateToolWindows()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        const auto& dock = uiLayer ? uiLayer->GetDockSpaceRef() : nullptr;
        if (!dock)
            return;
        if (m_RendererSettings.GetRoot() && dock->HasPanel("Renderer Settings"))
            m_RendererSettings.Update();
        if (m_ProjectSettings.GetRoot() && dock->HasPanel("Project Settings"))
            m_ProjectSettings.Update();
        if (m_LevelsPanel.GetRoot() && dock->HasPanel("Levels"))
            m_LevelsPanel.Update();
        if (m_WorldPartitionPanel.GetRoot() && dock->HasPanel("World Partition"))
            m_WorldPartitionPanel.Update();
        if (m_MixerPanel.GetRoot() && dock->HasPanel("Mixer"))
            m_MixerPanel.Update();
        if (m_TilePalette.GetRoot() && dock->HasPanel("Tile Palette"))
            m_TilePalette.Update();
        if (m_PreviewSceneWindow.GetRoot() && dock->HasPanel("Preview Scene Settings"))
            m_PreviewSceneWindow.Update();
        // (every frame: closed, it stops the profiler keeping frames)
        m_ProfilerPanel.Update(m_ProfilerPanel.GetRoot() && dock->HasPanel("Profiler"));
        m_RenderGraphPanel.Update(m_RenderGraphPanel.GetRoot() && dock->HasPanel("Render Graph")); // (closed: no report is made)
    }

    std::filesystem::path EditorLayer::LayoutDirectory() const
    {
        if (!Project::GetActive())
            return {};
        return Project::GetProjectDirectory() / "Saved" / "Layout";
    }

    void EditorLayer::SaveLayoutFiles()
    {
        const std::filesystem::path directory = LayoutDirectory();
        if (directory.empty() || !m_LayoutBuilt)
            return;
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (UILayer* uiLayer = Application::Get().GetUILayer())
        {
            if (const auto& dock = uiLayer->GetDockSpaceRef())
                dock->SaveLayout(directory / kLayoutFile);
        }
        if (m_ViewportDockSpace)
            m_ViewportDockSpace->SaveLayout(directory / kViewportDockLayoutFile);
        SaveViewportPrefs();
    }

    void EditorLayer::ResetLayout()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;

        // Panels torn off into OS windows close first: the default layout docks every panel again, and a window left open would
        // keep a second copy of one.
        if (NoxUI::UIViewportManager* windows = uiLayer->GetViewportManager())
            windows->Shutdown();

        // The saved files go, so the next start shows the default layout too (until the layout is saved again on exit).
        std::error_code error;
        for (const char* file : { kLayoutFile, kViewportDockLayoutFile, kViewportPrefsFile })
            std::filesystem::remove(LayoutDirectory() / file, error);

        for (int i = 0; i < kMaxViewports; ++i)
        {
            m_Viewports[i].Open = (i == 0);
            m_Viewports[i].Camera.SetViewMode(static_cast<EditorViewMode>(kDefaultSlotViewModes[i]));
        }
        m_EditorCamera.SetViewMode(static_cast<EditorViewMode>(kDefaultSlotViewModes[0]));
        m_ActiveViewport = 0;
        m_ShowSceneHierarchy = true;
        m_ShowInspector = true;
        m_ShowToolBar = true;
        m_AssetEditors.CloseAll(); // (their windows go with the old layout; unsaved edits were asked about)
        m_DrawerPage = DrawerPage::None;
        m_DrawerFraction = 0.42f;

        BuildUI(false);
        SaveLayoutFiles();
        Notify(NoxUI::UINotificationSeverity::Success, "Layout reset", "The default panels are back.");
    }

    bool EditorLayer::IsPanelDocked(const std::string& title) const
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        return uiLayer && uiLayer->GetDockSpaceRef() && uiLayer->GetDockSpaceRef()->FindNodeByPanelTitle(title) != nullptr;
    }

    namespace
    {
        const char* PageTitle(int page) { return page == 2 ? "Output Log" : "Content Browser"; }

        void ActivateDockedTab(NoxUI::UIDockSpace& dock, const std::string& title)
        {
            if (Ref<NoxUI::UIDockNode> node = dock.FindNodeByPanelTitle(title); node && node->TabPanel)
            {
                for (size_t i = 0; i < node->TabPanel->GetTabCount(); ++i)
                {
                    if (node->TabPanel->GetTabTitle(i) == title)
                        node->TabPanel->SetActiveTab(i);
                }
            }
        }
    }

    bool EditorLayer::IsDrawerOpen() const
    {
        return m_CenterArea && m_CenterArea->Open;
    }

    void EditorLayer::ShowPage(DrawerPage page)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer || !uiLayer->GetDockSpaceRef() || page == DrawerPage::None)
            return;
        const std::string title = PageTitle(static_cast<int>(page));
        if (IsPanelDocked(title))
        {
            ActivateDockedTab(*uiLayer->GetDockSpaceRef(), title);
            return;
        }
        OpenDrawer(page);
    }

    void EditorLayer::ToggleDrawer(DrawerPage page)
    {
        if (IsPanelDocked(PageTitle(static_cast<int>(page))))
        {
            ShowPage(page);
            return;
        }
        if (IsDrawerOpen() && m_DrawerPage == page)
            CloseDrawer();
        else
            OpenDrawer(page);
    }

    void EditorLayer::OpenDrawer(DrawerPage page)
    {
        if (!m_CenterArea || page == DrawerPage::None || IsPanelDocked(PageTitle(static_cast<int>(page))))
            return;
        Ref<NoxUI::UIElement> root = page == DrawerPage::Content ? m_ContentBrowserRoot : m_OutputLogRoot;
        if (!root)
            return;
        m_CenterArea->SetPage(root);
        m_DrawerPage = page;
        m_CenterArea->HeightFraction = m_DrawerFraction;
        m_CenterArea->Open = true;
    }

    void EditorLayer::CloseDrawer()
    {
        if (m_CenterArea)
            m_CenterArea->Open = false;
    }

    void EditorLayer::DockPage(DrawerPage page)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer || !uiLayer->GetDockSpaceRef() || page == DrawerPage::None)
            return;
        const auto& dock = uiLayer->GetDockSpaceRef();
        const std::string title = PageTitle(static_cast<int>(page));
        if (dock->FindNodeByPanelTitle(title))
            return;
        Ref<NoxUI::UIElement> root = page == DrawerPage::Content ? m_ContentBrowserRoot : m_OutputLogRoot;
        if (!root)
            return;
        // Out of the drawer (closed at once: the page is needed in the dock now).
        if (m_DrawerPage == page)
        {
            if (m_CenterArea)
            {
                m_CenterArea->SetPage({});
                m_CenterArea->CloseNow();
            }
            m_DrawerPage = DrawerPage::None;
        }
        // Under the viewports, as a tab beside the other page when that one is docked already.
        const std::string partner = PageTitle(page == DrawerPage::Log ? 1 : 2);
        if (dock->FindNodeByPanelTitle(partner))
            dock->AddPanel(title, root, NoxUI::UIDockDropZone::Center, partner);
        else
            dock->AddPanel(title, root, NoxUI::UIDockDropZone::Bottom, "Viewports", 0.30f);
        ActivateDockedTab(*dock, title);
    }

    void EditorLayer::UndockPage(DrawerPage page)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer || !uiLayer->GetDockSpaceRef())
            return;
        uiLayer->GetDockSpaceRef()->RemovePanel(PageTitle(static_cast<int>(page)));
        OpenDrawer(page);
    }

    AssetHandle EditorLayer::CreatePrefab(UUID dragged, const std::filesystem::path& relativeFolder)
    {
        if (!m_ActiveScene || !Project::GetActive())
            return 0;
        Entity draggedEntity = m_ActiveScene->GetEntityByUUID(dragged);
        if (!draggedEntity)
        {
            NOX_CORE_WARN("Create Prefab: drag entities from the Scene Hierarchy (a folder row is not an entity)");
            return 0;
        }

        // The dragged entity, or the whole selection when it is part of it; the dragged one first (the pivot of the others).
        std::vector<Entity> entities{ draggedEntity };
        if (m_Selection.Contains(draggedEntity))
        {
            for (Entity selected : m_Selection.GetEntities())
            {
                if (selected && !(selected == draggedEntity))
                    entities.push_back(selected);
            }
        }

        std::string name = entities.size() == 1 ? draggedEntity.GetName() : std::string("New Prefab");
        for (char& character : name)
        {
            if (std::strchr("\\/:*?\"<>|", character) != nullptr)
                character = '_';
        }
        if (name.empty())
            name = "New Prefab";

        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
        std::filesystem::path relativePath = relativeFolder / (name + ".nprefab");
        for (int suffix = 2; std::filesystem::exists(assetDirectory / relativePath); ++suffix)
            relativePath = relativeFolder / (name + " " + std::to_string(suffix) + ".nprefab");

        if (!SceneSerializer::SerializePrefab(*m_ActiveScene, entities, relativePath.stem().string(), assetDirectory / relativePath))
        {
            NOX_CORE_ERROR("Create Prefab: could not write {}", relativePath.generic_string());
            return 0;
        }
        return Project::GetActive()->GetEditorAssetManager()->RegisterExistingFile(relativePath, AssetType::Prefab);
    }

    void EditorLayer::Notify(NoxUI::UINotificationSeverity severity, std::string title, std::string message)
    {
        if (UILayer* uiLayer = Application::Get().GetUILayer())
            uiLayer->GetContext().PushNotification({ severity, std::move(title), std::move(message) });
    }
}
