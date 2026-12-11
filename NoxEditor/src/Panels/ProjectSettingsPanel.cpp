#include "ProjectSettingsPanel.h"

#include <algorithm>
#include <chrono>

#include <NoxUI/Widgets/UIPropertyRows.h>
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Asset/MaterialSerializer.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Version.h"
#include "NoxCore/Core/Window.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Project/ProjectRendererSettings.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Utils/Utils.h"
#include "Panels/InspectorWidgets.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UITextInput.h>

namespace Nox
{
    namespace
    {
        ProjectConfig* Config()
        {
            return Project::GetActive() ? &Project::GetActive()->GetConfig() : nullptr;
        }

        // The scenes of the project, sorted by path, for the Start Scene choice ("(none)" first).
        std::vector<std::pair<std::string, AssetHandle>> Scenes()
        {
            std::vector<std::pair<std::string, AssetHandle>> scenes;
            if (auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr)
                for (const auto& [handle, metadata] : assets->GetAssetRegistry())
                    if (metadata.Type == AssetType::Scene)
                        scenes.emplace_back(metadata.FilePath.generic_string(), handle);
            std::sort(scenes.begin(), scenes.end());
            return scenes;
        }

        constexpr auto kQualities = Renderer::QualityPresets;
    }

    const Ref<NoxUI::UIElement>& ProjectSettingsPanel::BuildUI(NoxUI::UIContext* context)
    {
        m_Context = context;
        m_SurfaceFields.clear();
        m_Rebuild = false;
        // The root stays (it is in a window); built again, only what is in it changes.
        Ref<NoxUI::UIStackBox> root = m_Root ? Ref<NoxUI::UIStackBox>(static_cast<NoxUI::UIStackBox*>(m_Root.get())) : Ref<NoxUI::UIStackBox>(NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f));
        root->ClearChildren();
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "Surface";
        root->DrawBackground = true;
        auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
        scroll->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->HeightMode = NoxUI::UISizeMode::Fill;
        root->AddChild(scroll);
        m_Body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        m_Body->WidthMode = NoxUI::UISizeMode::Fill;
        m_Body->Padding = NoxUI::UIThickness::All(8.0f);
        scroll->AddChild(m_Body);
        m_Root = root;

        ProjectConfig* config = Config();
        Renderer* r = m_Hooks.Render;
        if (!config || !r)
            return m_Root;
        NoxUI::UIPropertyRows rows(m_Body, context);
        rows.Note("Saved in the project file at each change.");

        // ---- Description (Unreal's Project > Description): what players see of the packaged game ----
        {
            NoxUI::UIPropertyRows description = rows.Section("Description", true, m_Expanded.Get(),
                "The packaged game's name, maker, version and icon: its window title, the executable's icon and Details tab (Windows), "
                "the player's folder for settings and saves, and C# Game.DisplayName / Version / Company.");
            auto save = []() { Project::SaveActive(); };
            description.String("Display Name", &config->DisplayName, config->Name, save,
                               "The game's name players see: the window title, the executable's description. Empty: the project's name.");
            description.String("Company", &config->Company, "Nox", save,
                               "Who makes the game: the executable's company, and with the project's name the player's folder "
                               "(%APPDATA%/<Company>/<Name> on Windows). Change it before you ship: players' settings and saves stay in the old folder.");
            description.String("Version", &config->Version, "1.0.0", save,
                               "major.minor[.patch[.build]] (a tag after - is kept as text: 1.2.0-beta). The executable's version, C# Game.Version.");
            description.Text([]()
            {
                const ProjectConfig* c = Config();
                std::array<uint16_t, 4> numbers{};
                if (!c || !ParseVersionNumbers(c->Version, numbers))
                    return std::string("Version: not major.minor[.patch[.build]] numbers -- the executable gets 0.0.0.0");
                return std::format("Executable version: {}.{}.{}.{}", numbers[0], numbers[1], numbers[2], numbers[3]);
            });
            description.String("Copyright", &config->Copyright, "(c) 2026 My Studio", save, "The executable's copyright line (Windows: Details tab).");
            description.Text([]()
            {
                const ProjectConfig* c = Config();
                return std::string("Icon: ") + (c && !c->Icon.empty() ? c->Icon.generic_string() : std::string("(none: the default icon)"));
            });
            description.Button("Choose Icon...", [this]()
            {
                Utility::OpenFileAsync("PNG image\0png\0", [this](std::string chosen)
                {
                    ProjectConfig* c = Config();
                    if (chosen.empty() || !c)
                        return;
                    // Inside the project folder: kept where it is; elsewhere: copied in as Icon.png at the project's root (the project
                    // carries its icon; not Build/, which new projects' .gitignore leaves out as packaged output).
                    const std::filesystem::path projectDirectory = Project::GetProjectDirectory();
                    std::error_code error;
                    const std::filesystem::path picked = std::filesystem::weakly_canonical(chosen, error);
                    std::filesystem::path relative = picked.lexically_relative(std::filesystem::weakly_canonical(projectDirectory, error));
                    if (relative.empty() || relative.native().starts_with(std::filesystem::path("..").native()))
                    {
                        std::filesystem::copy_file(picked, projectDirectory / "Icon.png", std::filesystem::copy_options::overwrite_existing, error);
                        if (error)
                        {
                            NOX_CORE_ERROR("Project Settings: the icon could not be copied into {}: {}", projectDirectory.generic_string(), error.message());
                            return;
                        }
                        relative = "Icon.png";
                    }
                    c->Icon = relative;
                    Project::SaveActive();
                    m_Rebuild = true;
                });
            }, "A PNG, square, 256 x 256 or larger (made into the sizes 16 to 256 when the game is packaged). One outside the project folder is "
               "copied into it as Icon.png.");
            description.Button("Clear Icon", [this]()
            {
                if (ProjectConfig* c = Config())
                {
                    c->Icon.clear();
                    Project::SaveActive();
                    m_Rebuild = true;
                }
            });
        }

        // ---- Maps ----
        {
            NoxUI::UIPropertyRows maps = rows.Section("Maps", true, m_Expanded.Get());
            // The list is read when the row is made; a scene saved later shows after the panel is opened again.
            const auto scenes = Scenes();
            std::vector<std::string> names{ "(none: an empty scene)" };
            for (const auto& scene : scenes)
                names.push_back(scene.first);
            maps.Choice("Start Scene", std::move(names),
                [scenes]()
                {
                    const ProjectConfig* c = Config();
                    if (!c || c->StartScene == 0)
                        return 0;
                    for (size_t i = 0; i < scenes.size(); ++i)
                        if (scenes[i].second == c->StartScene)
                            return static_cast<int>(i) + 1;
                    return 0;
                },
                [scenes](int index)
                {
                    if (ProjectConfig* c = Config())
                    {
                        c->StartScene = index == 0 ? AssetHandle(0) : scenes[static_cast<size_t>(index - 1)].second;
                        Project::SaveActive();
                    }
                },
                "The scene the editor opens this project with, and the packaged game starts in (Unreal's Editor Startup Map / Game Default Map).");
            if (scenes.empty())
                maps.Note("No scenes yet: save one (File > Save Scene As...).");
        }

        // ---- Rendering ----
        {
            NoxUI::UIPropertyRows rendering = rows.Section("Rendering", true, m_Expanded.Get());
            std::vector<std::string> names{ std::string("Auto (") + Renderer::GetQualityName(r->GetRecommendedQuality()) + " for this GPU)" };
            for (Renderer::RenderQuality quality : kQualities)
                names.push_back(Renderer::GetQualityName(quality));
            names.push_back("Custom (keep the settings, no preset at start)");
            Hooks hooks = m_Hooks;
            rendering.Choice("Render Quality", std::move(names),
                []()
                {
                    const ProjectConfig* c = Config();
                    if (!c || c->RenderQuality == "Auto")
                        return 0;
                    // (by the preset it means: a project saved with an old name -- "Low", "Raster (All)" -- shows its new one)
                    const Renderer::RenderQuality saved = Renderer::ParseQualityName(c->RenderQuality, Renderer::RenderQuality::Custom);
                    for (size_t i = 0; i < std::size(kQualities); ++i)
                        if (saved == kQualities[i])
                            return static_cast<int>(i) + 1;
                    return static_cast<int>(std::size(kQualities)) + 1;
                },
                [r, hooks](int index)
                {
                    ProjectConfig* c = Config();
                    if (!c)
                        return;
                    if (index == 0)
                    {
                        c->RenderQuality = "Auto";
                        if (hooks.ApplyQuality)
                            hooks.ApplyQuality(static_cast<int>(r->GetRecommendedQuality()));
                    }
                    else if (index <= static_cast<int>(std::size(kQualities)))
                    {
                        const Renderer::RenderQuality quality = kQualities[static_cast<size_t>(index - 1)];
                        c->RenderQuality = Renderer::GetQualityName(quality);
                        if (hooks.ApplyQuality)
                            hooks.ApplyQuality(static_cast<int>(quality));
                    }
                    else
                        c->RenderQuality = "Custom";
                    Project::SaveActive();
                },
                std::string("Each preset sets every feature on or off. Raster rungs trace no rays: Raster Low: shadow maps, SSAO, SSR, raster probe "
                "volume GI, ") + r->getUpscalerName() + " Performance. Raster Medium: + contact shadows, GTAO, " + r->getUpscalerName() +
                " Balanced. Raster High: + SSGI, Auto Exposure, OIT. Ray Traced Low: RT sun shadows, screen-probe GI (24 px), SSAO, " +
                r->getUpscalerName() + " Performance. Ray Traced Medium: + RT reflections, probes 16 px, " + r->getUpscalerName() +
                " Balanced. Ray Traced High: + RTAO, RT glass, " + r->getUpscalerName() + " Quality. Ray Traced Ultra: High with every light shadowed, " +
                r->getUpscalerDenoiserToggleName() + ", Auto Exposure, OIT. The project opens with it; changing a setting in Renderer Settings makes it Custom for "
                "this session.");
            rendering.Text([r]() { return std::string("The renderer's settings now equal: ") + Renderer::GetQualityName(r->GetCurrentQuality()); });

            // Step 6: Rendering Style (Physical / Stylized) + async project audit of non-physical materials (Toon / Custom Lit).
            rendering.Choice("Rendering Style",
                { "Physical (PBR - audit non-physical materials)", "Stylized (Toon / Custom Lit allowed)" },
                []()
                {
                    const ProjectConfig* c = Config();
                    return (c && c->RenderingStyle == "Stylized") ? 1 : 0;
                },
                [this](int index)
                {
                    if (ProjectConfig* c = Config())
                    {
                        c->RenderingStyle = (index == 1) ? "Stylized" : "Physical";
                        Project::SaveActive();
                        m_Rebuild = true;
                    }
                },
                "Physical keeps the project PBR-focused and flags Toon / Custom Lit materials; Stylized enables stylized shading without warnings.");

            if (!m_AuditCompleted && !m_AuditRunning)
                StartMaterialAudit();

            if (m_AuditRunning)
            {
                rendering.Note("Non-physical materials: scanning project materials in background...");
            }
            else if (m_AuditResult.NonPhysical.empty())
            {
                rendering.Note("Non-physical materials: none (" + std::to_string(m_AuditResult.TotalMaterials) + " project materials checked).");
            }
            else
            {
                const std::string header = "Non-physical materials (" + std::to_string(m_AuditResult.NonPhysical.size()) + " of " +
                                           std::to_string(m_AuditResult.TotalMaterials) +
                                           (config->RenderingStyle == "Stylized" ? " - allowed in Stylized style)" : " - flagged in Physical style)");
                rendering.Header(header, "Materials using Toon or Custom Lit shading models.");
                for (const std::string& entry : m_AuditResult.NonPhysical)
                    rendering.Note("  - " + entry);
            }
            auto refreshBtn = NoxUI::Button(m_AuditRunning ? "Scanning..." : "Rescan Materials", [this]()
            {
                if (!m_AuditRunning)
                {
                    StartMaterialAudit();
                    m_Rebuild = true;
                }
            });
            refreshBtn->SetEnabled(!m_AuditRunning);
            refreshBtn->Padding = NoxUI::UIThickness::Symmetric(10.0f, 3.0f);
            refreshBtn->Tooltip = "Scan all project .nmat files asynchronously for Toon / Custom Lit materials.";
            rendering.GetBody()->AddChild(refreshBtn);

            rendering.Header("Saved on top of the preset", "The .nproj's Renderer settings: the editor and the packaged game start with them.");
            ProjectRendererSettings* saved = &config->Renderer;
            const auto choice = [&rendering, saved, r](const std::string& label, int32_t ProjectRendererSettings::*field,
                                                      std::vector<std::pair<int32_t, const char*>> options)
            {
                std::vector<std::string> names{ "Preset's" };
                for (const auto& option : options)
                    names.push_back(option.second);
                rendering.Choice(label, std::move(names),
                    [saved, field, options]()
                    {
                        for (size_t i = 0; i < options.size(); ++i)
                            if (options[i].first == saved->*field)
                                return static_cast<int>(i) + 1;
                        return 0;
                    },
                    [saved, field, options, r](int index)
                    {
                        saved->*field = index == 0 ? -1 : options[static_cast<size_t>(index - 1)].first;
                        r->ApplyProjectRendererSettings(*saved);
                        Project::SaveActive();
                    });
            };
            choice("Ray Tracing Resolution", &ProjectRendererSettings::RayTracingResolution, { { 1, "Full" }, { 2, "Half" } });
            choice("Diffuse GI", &ProjectRendererSettings::DiffuseGI, { { 0, "Environment (IBL)" }, { 1, "DDGI" }, { 2, "ReSTIR GI" }, { 3, "Screen Probes" }, { 4, "Raster Probe Volume" } });
            choice("Shadowed Lights", &ProjectRendererSettings::ShadowedLights, { { 0, "All" }, { 1, "1" }, { 2, "2" }, { 4, "4" }, { 8, "8" } });
            choice("Shadows", &ProjectRendererSettings::Shadows, { { 0, "Off" }, { 1, "On" } });
            choice("Sun Shadows", &ProjectRendererSettings::SunShadows, { { 0, "Ray Traced" }, { 1, "Shadow Maps" } });
            choice("Local Light Shadows", &ProjectRendererSettings::LocalShadows, { { 0, "Ray Traced" }, { 1, "Shadow Maps" } });
            choice("Contact Shadows", &ProjectRendererSettings::ContactShadows, { { 0, "Off" }, { 1, "On" } });
            choice("Screen-Space AO", &ProjectRendererSettings::SSAOMethod, { { 0, "Classic SSAO" }, { 1, "GTAO" } });
            choice("Screen-Space Reflections", &ProjectRendererSettings::SSR, { { 0, "Off" }, { 1, "On" } });
            choice("Screen-Space GI", &ProjectRendererSettings::SSGI, { { 0, "Off" }, { 1, "On" } });
            choice("Volumetric Fog", &ProjectRendererSettings::VolumetricFog, { { 0, "Off" }, { 1, "On" } });
            choice("Bloom", &ProjectRendererSettings::Bloom, { { 0, "Off" }, { 1, "On" } });
            choice("Depth of Field", &ProjectRendererSettings::DepthOfField, { { 0, "Off" }, { 1, "On" } });
            choice("Motion Blur", &ProjectRendererSettings::MotionBlur, { { 0, "Off" }, { 1, "On" } });
            choice("Order-Independent Transparency", &ProjectRendererSettings::OIT, { { 0, "Off" }, { 1, "Weighted Blended" }, { 2, "AVBOIT" } });
            choice("Temporal Anti-Aliasing", &ProjectRendererSettings::TAA, { { 0, "Off" }, { 1, "On" } });
        }

        // ---- Input ----
        {
            NoxUI::UIPropertyRows input = rows.Section("Input", true, m_Expanded.Get(),
                "Which key bindings work from the start of Play (NoxEditor) and of the game (NoxRuntime) -- Unreal's Default Mapping "
                "Contexts. Scripts turn others on and off (Input.AddMappingContext / RemoveMappingContext).");
            input.Note("How input works (Unreal's Enhanced Input), in three parts:\n"
                       "1. An Input Action is something the player does: IA_Jump (a button), IA_Move (two axes).\n"
                       "2. An Input Mapping Context binds keys, mouse buttons and gamepad sticks to actions: Space to IA_Jump, W A S D to IA_Move.\n"
                       "3. The contexts listed below are on from the first frame. A script reads an action -- "
                       "Input.Action(\"IA_Jump\").Triggered, Input.Action(\"IA_Move\").Vector2 -- so players can rebind its keys.\n"
                       "Make both in the Content Browser: + Add > Input Action / Input Mapping Context; double-click one to edit it (or Edit Keys... "
                       "below for a default context: keys are added in its Mappings card with Add Mapping, not here). A "
                       "script can also read a key directly (Input.IsKeyDown(KeyCode.Space)) without any of this.");
            input.Note("Priority: when two contexts bind the same key, the one with the higher Priority gets it first; if its action has "
                       "Consume Input ticked, the lower contexts do not see that key.");
            for (size_t i = 0; i < config->InputContexts.size(); ++i)
            {
                InspectorCardBuilder slot{ input.GetBody(), {}, context };
                slot.AddAssetSlot("Default Context " + std::to_string(i + 1), config->InputContexts[i].Context, { AssetType::InputMappingContext },
                    [this, i](AssetHandle handle)
                    {
                        ProjectConfig* c = Config();
                        if (!c || i >= c->InputContexts.size())
                            return;
                        c->InputContexts[i].Context = handle;
                        Project::SaveActive();
                        m_Rebuild = true;
                    }, "(pick an Input Mapping Context)");
                NoxUI::UIPropertyRows details = input.Group();
                details.Int("Priority",
                    [i]() { const ProjectConfig* c = Config(); return c && i < c->InputContexts.size() ? c->InputContexts[i].Priority : 0; },
                    [i](int value)
                    {
                        ProjectConfig* c = Config();
                        if (!c || i >= c->InputContexts.size())
                            return;
                        c->InputContexts[i].Priority = value;
                        Project::SaveActive();
                    }, -1000, 1000, "Higher first. Ties: the one later in this list wins.", true);
                // The keys are not set here: they are the context asset's own mappings (its editor window, as in Unreal).
                if (config->InputContexts[i].Context != 0 && m_Hooks.OpenAsset)
                    details.Button("Edit Keys...", [this, i]()
                    {
                        const ProjectConfig* c = Config();
                        if (c && i < c->InputContexts.size() && c->InputContexts[i].Context != 0 && m_Hooks.OpenAsset)
                            m_Hooks.OpenAsset(static_cast<uint64_t>(c->InputContexts[i].Context));
                    }, "Opens this Input Mapping Context's window: its Mappings card binds keys, mouse and gamepad to actions (Add Mapping)");
                details.Button("Remove", [this, i]()
                {
                    ProjectConfig* c = Config();
                    if (!c || i >= c->InputContexts.size())
                        return;
                    c->InputContexts.erase(c->InputContexts.begin() + static_cast<std::ptrdiff_t>(i));
                    Project::SaveActive();
                    m_Rebuild = true;
                }, "Take this context off the default list (the asset stays)");
            }
            if (config->InputContexts.empty())
                input.Note("None yet: Content Browser > + Add > Input Mapping Context, then Add Default Context here and pick it.");
            input.Button("Add Default Context", [this]()
            {
                if (ProjectConfig* c = Config())
                {
                    c->InputContexts.push_back({});
                    Project::SaveActive();
                    m_Rebuild = true;
                }
            });
            input.Note("Players' rebound keys: InputBindings.yaml in the player's folder (Play: <Project>/Saved/Player).");
        }

        // ---- Packaged game ----
        {
            NoxUI::UIPropertyRows game = rows.Section("Packaged Game", false, m_Expanded.Get());
            static const char* modes[] = { "Windowed", "Borderless", "Fullscreen" };
            game.Choice("Game Window", { modes[0], modes[1], modes[2] },
                []() { const ProjectConfig* c = Config(); return c ? static_cast<int>(ParseWindowMode(c->WindowMode)) : 1; },
                [](int index) { if (ProjectConfig* c = Config()) { c->WindowMode = modes[index]; Project::SaveActive(); } },
                "How the packaged game opens (NoxRuntime): Borderless covers the screen at the desktop's resolution, Fullscreen switches "
                "the display (exclusive). Alt+Enter toggles a window in the game. A player's choice (C# GameSettings.WindowMode) wins.");
            game.Int("Default Resolution Width", []() { const ProjectConfig* c = Config(); return c ? static_cast<int>(c->ResolutionWidth) : 1920; },
                [](int value) { if (ProjectConfig* c = Config()) { c->ResolutionWidth = static_cast<uint32_t>(value); Project::SaveActive(); } }, 320, 16384,
                "The game window's width in pixels when it opens Windowed (fitted to the screen), until the player picks a resolution "
                "(C# GameSettings.Resolution).", true);
            game.Int("Default Resolution Height", []() { const ProjectConfig* c = Config(); return c ? static_cast<int>(c->ResolutionHeight) : 1080; },
                [](int value) { if (ProjectConfig* c = Config()) { c->ResolutionHeight = static_cast<uint32_t>(value); Project::SaveActive(); } }, 240, 16384,
                "The game window's height in pixels when it opens Windowed.", true);
            game.Note("Players' own settings (window, resolution, v-sync, quality, volume, the game's values): Settings.yaml in the player's "
                      "folder (Play: <Project>/Saved/Player). Saves: SaveGames/ there.");
        }

        // ---- Physics ----
        {
            NoxUI::UIPropertyRows physics = rows.Section("Physical Surfaces", false, m_Expanded.Get(),
                "Unreal's Physical Surface types: materials (Material editor) and bodies (Rigid Body 3D) pick one; footstep notifies play a sound per surface.");
            physics.Note("Rename a surface in its field (Enter or click away applies it); materials and the open scene's bodies that use it follow.");
            m_Surfaces = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 3.0f);
            m_Surfaces->WidthMode = NoxUI::UISizeMode::Fill;
            physics.GetBody()->AddChild(m_Surfaces);
            RebuildSurfaces();
        }
        return m_Root;
    }

    void ProjectSettingsPanel::RebuildSurfaces()
    {
        m_SurfacesDirty = false;
        m_SurfaceFields.clear();
        if (!m_Surfaces)
            return;
        m_Surfaces->ClearChildren();
        ProjectConfig* config = Config();
        if (!config)
            return;
        std::vector<std::string>& surfaces = config->PhysicalSurfaces;
        for (size_t i = 0; i < surfaces.size(); ++i)
        {
            auto row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
            row->WidthMode = NoxUI::UISizeMode::Fill;
            if (i == 0)
            {
                auto label = NoxUI::Label("Default  (a surface without one; always there)", 13.5f);
                row->AddChild(label);
                m_SurfaceFields.push_back(nullptr);
                m_Surfaces->AddChild(row);
                continue;
            }
            auto field = NoxUI::MakeUI<NoxUI::UITextInput>();
            field->Text = surfaces[i];
            field->WidthMode = NoxUI::UISizeMode::Fill;
            field->OnSubmit = [this, i](const std::string& text) { CommitSurface(i, text); };
            row->AddChild(field);
            Ref<NoxUI::UIButton> remove(new NoxUI::UIButton("Remove", [this, i]()
            {
                ProjectConfig* c = Config();
                if (!c || i >= c->PhysicalSurfaces.size())
                    return;
                c->PhysicalSurfaces.erase(c->PhysicalSurfaces.begin() + static_cast<std::ptrdiff_t>(i));
                Project::SaveActive();
                m_SurfacesDirty = true; // (built again next frame, not inside this button's click)
            }));
            remove->Tooltip = "Materials and bodies that use it keep its name (they count as Default until it is added again).";
            row->AddChild(remove);
            m_SurfaceFields.push_back(field);
            m_Surfaces->AddChild(row);
        }
        Ref<NoxUI::UIButton> add(new NoxUI::UIButton("Add Surface", [this]()
        {
            ProjectConfig* c = Config();
            if (!c)
                return;
            std::string name = "New Surface";
            for (int suffix = 2; std::find(c->PhysicalSurfaces.begin(), c->PhysicalSurfaces.end(), name) != c->PhysicalSurfaces.end(); ++suffix)
                name = "New Surface " + std::to_string(suffix);
            c->PhysicalSurfaces.push_back(name);
            Project::SaveActive();
            m_SurfacesDirty = true;
        }));
        add->HAlign = NoxUI::UIAlignment::Start;
        m_Surfaces->AddChild(add);
    }

    void ProjectSettingsPanel::CommitSurface(size_t index, const std::string& typed)
    {
        ProjectConfig* config = Config();
        if (!config || index == 0 || index >= config->PhysicalSurfaces.size())
            return;
        std::vector<std::string>& surfaces = config->PhysicalSurfaces;
        const std::string from = surfaces[index];
        const bool taken = std::find(surfaces.begin(), surfaces.end(), typed) != surfaces.end();
        if (typed.empty() || typed == from || taken)
        {
            m_SurfacesDirty = true; // (the old name back in the field)
            return;
        }
        surfaces[index] = typed;
        Project::SaveActive();
        // The old editor renamed only the list: every material using the name lost its surface. Materials keep theirs in the asset
        // registry (one write); bodies in the open scene follow through the hook.
        if (auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr)
        {
            std::vector<AssetHandle> users;
            for (const auto& [handle, metadata] : assets->GetAssetRegistry())
                if (metadata.Type == AssetType::Material && metadata.PhysicalSurface == from)
                    users.push_back(handle);
            for (AssetHandle handle : users)
                assets->SetPhysicalSurface(handle, typed);
        }
        if (m_Hooks.SurfaceRenamed)
            m_Hooks.SurfaceRenamed(from, typed);
    }

    void ProjectSettingsPanel::StartMaterialAudit()
    {
        if (m_AuditRunning)
            return;
        std::vector<std::pair<std::string, std::filesystem::path>> candidates;
        if (const Ref<Project> proj = Project::GetActive())
        {
            if (const auto assets = proj->GetEditorAssetManager())
            {
                const std::filesystem::path assetDir = Project::GetActiveAssetDirectory();
                for (const auto& [handle, meta] : assets->GetAssetRegistry())
                {
                    if (meta.Type == AssetType::Material && !meta.FilePath.empty())
                        candidates.emplace_back(meta.FilePath.generic_string(), assetDir / meta.FilePath);
                }
            }
        }
        m_AuditRunning = true;
        m_AuditFuture = std::async(std::launch::async, [files = std::move(candidates)]() -> MaterialAuditResult
        {
            MaterialAuditResult result;
            result.TotalMaterials = files.size();
            for (const auto& [rel, fullPath] : files)
            {
                MaterialData mat;
                if (!MaterialSerializer::Deserialize(fullPath, mat))
                    continue;
                if (mat.ShadingModel == MaterialShadingModel::Toon)
                    result.NonPhysical.push_back(rel + "  (Toon)");
                else if (mat.ShadingModel == MaterialShadingModel::CustomLit)
                    result.NonPhysical.push_back(rel + "  (Custom Lit)");
            }
            std::sort(result.NonPhysical.begin(), result.NonPhysical.end());
            return result;
        });
    }

    void ProjectSettingsPanel::Update()
    {
        if (m_AuditRunning && m_AuditFuture.valid() &&
            m_AuditFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            m_AuditResult = m_AuditFuture.get();
            m_AuditRunning = false;
            m_AuditCompleted = true;
            m_Rebuild = true;
        }
        if (m_Rebuild)
            BuildUI(m_Context);
        if (m_SurfacesDirty)
            RebuildSurfaces();
        // A surface field left with an edit not applied by Enter: applied now (or put back).
        if (ProjectConfig* config = Config())
        {
            for (size_t i = 1; i < m_SurfaceFields.size() && i < config->PhysicalSurfaces.size(); ++i)
            {
                const Ref<NoxUI::UITextInput>& field = m_SurfaceFields[i];
                if (field && !NoxUI::HasState(field->GetState(), NoxUI::UIState::Focused) && field->Text != config->PhysicalSurfaces[i])
                    CommitSurface(i, field->Text);
            }
        }
    }
}
