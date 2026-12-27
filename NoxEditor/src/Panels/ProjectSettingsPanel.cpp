#include "ProjectSettingsPanel.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>

#include <stb_image.h>

#include <NoxUI/Widgets/UIPropertyRows.h>
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Asset/MaterialSerializer.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Version.h"
#include "NoxCore/Core/Window.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Project/ProjectRendererSettings.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Utils/Utils.h"
#include <SDL3/SDL_misc.h>
#include "Panels/InspectorWidgets.h"
#include "Panels/InputSettingsPage.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UICategorySidebar.h>
#include <NoxUI/Widgets/UIChoiceList.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIIcon.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UISegmentedControl.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Widgets/UISettingsView.h>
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

        constexpr const char* kSavedNote = "Saved in the project file at each change.";

        // The category list (groups Project / Engine). Colours only show with the theme's "category_icons: color" (no blue).
        const std::vector<NoxUI::UICategorySidebar::Item>& Categories()
        {
            static const std::vector<NoxUI::UICategorySidebar::Item> items{
                { "description", "Description", "lucide:info", "Project", "name company version copyright icon", { 0.85f, 0.62f, 0.22f, 1.0f } },
                { "maps", "Maps", "lucide:map", "Project", "start scene level", { 0.24f, 0.68f, 0.48f, 1.0f } },
                { "game", "Packaged Game", "lucide:package", "Project", "window resolution fullscreen borderless", { 0.85f, 0.47f, 0.23f, 1.0f } },
                { "scripts", "C# Scripts", "lucide:file-code", "Project", "scripts folder csharp code source build binaries intermediate", { 0.45f, 0.62f, 0.86f, 1.0f } },
                { "rendering", "Rendering", "lucide:sparkles", "Engine", "quality preset style", { 0.83f, 0.37f, 0.56f, 1.0f } },
                { "input", "Input", "lucide:gamepad-2", "Engine", "keys mapping context action", { 0.61f, 0.75f, 0.23f, 1.0f } },
                { "surfaces", "Physical Surfaces", "lucide:layers", "Engine", "physics footsteps", { 0.72f, 0.54f, 0.35f, 1.0f } },
                { "editor", "Units", "lucide:ruler", "Editor", "display units cm m meters centimeters measure", { 0.55f, 0.60f, 0.70f, 1.0f } },
            };
            return items;
        }
    }

    NoxUI::UIPropertyRows ProjectSettingsPanel::BeginPage(const std::string& id, const std::string& title, const std::string& subtitle,
                                                         const std::string& subtitleTooltip)
    {
        for (const NoxUI::UICategorySidebar::Item& item : Categories())
            if (item.Id == id)
                return m_View->AddPage(item, title, subtitle, subtitleTooltip, m_Context);
        return m_View->AddPage({ id, title }, title, subtitle, subtitleTooltip, m_Context);
    }

    const Ref<NoxUI::UIElement>& ProjectSettingsPanel::BuildUI(NoxUI::UIContext* context)
    {
        m_Context = context;
        m_SurfaceFields.clear();
        m_Rebuild = false;
        // The root stays (it is in a window); built again, only its pages change. Left: the category list with its search; right:
        // the picked category's page (a title, one muted line, then its rows -- flat, no collapsing sections). NoxUI::UISettingsView.
        if (!m_View)
        {
            m_View = NoxUI::MakeUI<NoxUI::UISettingsView>();
            m_View->RowStyle.Switches = true;
            m_View->TooltipFooter = kSavedNote;
            m_View->SetSelected("description");
        }
        m_Root = m_View;
        m_View->Clear();

        ProjectConfig* config = Config();
        Renderer* r = m_Hooks.Render;
        if (!config || !r)
        {
            m_View->Finish();
            return m_Root;
        }

        // ---- Description (Unreal's Project > Description): what players see of the packaged game ----
        {
            NoxUI::UIPropertyRows description = BeginPage("description", "Description", "What players see of the packaged game.",
                "The packaged game's name, maker, version and icon: its window title, the executable's icon and Details tab (Windows), "
                "the player's folder for settings and saves, and C# Game.DisplayName / Version / Company.");
            auto save = []() { Project::SaveActive(); };
            NoxUI::UIPropertyRows game = description.Card("Game", "lucide:gamepad-2");
            game.String("Display Name", &config->DisplayName, config->Name, save,
                        "The game's name players see: the window title, the executable's description. Empty: the project's name.");
            game.String("Company", &config->Company, "Nox", save,
                        "Who makes the game: the executable's company, and with the project's name the player's folder "
                        "(%APPDATA%/<Company>/<Name> on Windows). Change it before you ship: players' settings and saves stay in the old folder.");
            Ref<NoxUI::UIElement> version = game.String("Version", &config->Version, "1.0.0", save,
                "major.minor[.patch[.build]] (a tag after - is kept as text: 1.2.0-beta): C# Game.Version. At the right: the version the "
                "Windows executable gets (its Details tab), 0.0.0.0 when the text does not start with numbers.");
            if (auto* field = NoxUI::UIPropertyRows::Find<NoxUI::UITextInput>(version.get()))
            {
                field->SuffixBoxed = true;
                NoxUI::AppendSync(*field, [field]()
                {
                    const ProjectConfig* c = Config();
                    std::array<uint16_t, 4> numbers{};
                    const bool valid = c && ParseVersionNumbers(c->Version, numbers);
                    std::string suffix = valid ? std::format("Windows {}.{}.{}.{}", numbers[0], numbers[1], numbers[2], numbers[3]) : "Windows 0.0.0.0";
                    if (field->Suffix != suffix)
                        field->Suffix = std::move(suffix);
                });
            }
            game.String("Copyright", &config->Copyright, "(c) 2026 My Studio", save, "The executable's copyright line (Windows: Details tab).");

            // The icon at the sizes the packaged game is made with, and on a taskbar.
            NoxUI::UIPropertyRows icon = description.Card("Icon", "lucide:image");
            Ref<NoxUI::UIButton> chooseIcon(new NoxUI::UIButton("Choose Icon", [this]()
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
            }));
            chooseIcon->Icon = "lucide:image-plus";
            chooseIcon->Tooltip = "A PNG, square, 256 x 256 or larger (made into the sizes 16 to 256 when the game is packaged). One outside the "
                                  "project folder is copied into it as Icon.png.";
            Ref<NoxUI::UIButton> clearIcon(new NoxUI::UIButton("Clear", [this]()
            {
                if (ProjectConfig* c = Config())
                {
                    c->Icon.clear();
                    Project::SaveActive();
                    m_Rebuild = true;
                }
            }));
            clearIcon->Icon = "lucide:x";
            clearIcon->Tooltip = "The game goes back to NoxRuntime's own icon.";
            clearIcon->SetEnabled(!config->Icon.empty());

            const NoxUI::UITextureID iconTexture = LoadIconPreview();
            Ref<NoxUI::UIStackBox> sizes = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 18.0f);
            sizes->StyleClass = "IconPreview";
            sizes->WidthMode = NoxUI::UISizeMode::Fill;
            if (iconTexture != NoxUI::kInvalidTextureID)
            {
                // (the sizes Windows shows an executable's icon at, from the ones the packager writes: 16 to 256)
                for (const float size : { 64.0f, 48.0f, 32.0f, 16.0f })
                {
                    Ref<NoxUI::UIImage> image(new NoxUI::UIImage(iconTexture, { size, size }));
                    image->CornerRadius = NoxUI::UICornerRadius::All(size * 0.22f);
                    image->Stretch = NoxUI::UIImageStretch::Uniform;
                    image->HAlign = NoxUI::UIAlignment::Center;
                    auto caption = NoxUI::Label(std::format("{}", static_cast<int>(size)), 13.0f).TextColor("TextFaint").Get();
                    caption->HAlign = NoxUI::UIAlignment::Center;
                    auto column = NoxUI::VStack(6.0f, { image, caption }).Get();
                    column->VAlign = NoxUI::UIAlignment::End;
                    sizes->AddChild(column);
                }
            }
            else
            {
                const std::string text = config->Icon.empty() ? "NoxRuntime's own icon" : config->Icon.generic_string() + " could not be read";
                auto none = NoxUI::Label(text).TextColor(config->Icon.empty() ? "TextMuted" : "Warning").Get();
                none->VAlign = NoxUI::UIAlignment::Center;
                sizes->AddChild(none);
            }
            sizes->Tooltip = config->Icon.empty() ? std::string("No icon chosen: the game keeps NoxRuntime's.") : config->Icon.generic_string();
            icon.Row("Image", std::vector<NoxUI::Ref<NoxUI::UIElement>>{ sizes, chooseIcon, clearIcon }, "The executable's and the game window's icon.");

            // The taskbar: the start button, two other programs, the game (running: the line under it).
            Ref<NoxUI::UIStackBox> taskbar = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
            taskbar->StyleClass = "TaskbarPreview";
            taskbar->DrawBackground = true;
            taskbar->WidthMode = NoxUI::UISizeMode::Fill;
            const auto slot = [](Ref<NoxUI::UIElement> content, bool running)
            {
                Ref<NoxUI::UIStackBox> box = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
                box->StyleClass = "TaskbarSlot";
                box->StyleVariant = running ? "on" : "";
                box->DrawBackground = true;
                box->VAlign = NoxUI::UIAlignment::Center;
                const auto spacer = []() { Ref<NoxUI::UIElement> e(new NoxUI::UIElement()); e->HeightMode = NoxUI::UISizeMode::Fill; return e; };
                box->AddChild(spacer());
                content->HAlign = NoxUI::UIAlignment::Center;
                box->AddChild(content);
                box->AddChild(spacer());
                if (running)
                {
                    Ref<NoxUI::UIElement> mark(new NoxUI::UIElement());
                    mark->StyleClass = "TaskbarMark";
                    mark->DrawBackground = true;
                    mark->HAlign = NoxUI::UIAlignment::Center;
                    box->AddChild(mark);
                }
                return box;
            };
            const auto app = []()
            {
                Ref<NoxUI::UIElement> e(new NoxUI::UIElement());
                e->StyleClass = "TaskbarApp";
                e->DrawBackground = true;
                return e;
            };
            const auto fill = []() { Ref<NoxUI::UIElement> e(new NoxUI::UIElement()); e->WidthMode = NoxUI::UISizeMode::Fill; return e; };
            taskbar->AddChild(fill());
            Ref<NoxUI::UIIcon> start(new NoxUI::UIIcon("lucide:layout-grid", 20.0f));
            start->InlineStyle.TextToken = "TextMuted";
            taskbar->AddChild(slot(start, false));
            taskbar->AddChild(slot(app(), false));
            taskbar->AddChild(slot(app(), false));
            if (iconTexture != NoxUI::kInvalidTextureID)
            {
                Ref<NoxUI::UIImage> mine(new NoxUI::UIImage(iconTexture, { 24.0f, 24.0f }));
                mine->CornerRadius = NoxUI::UICornerRadius::All(5.0f);
                taskbar->AddChild(slot(mine, true));
            }
            else
                taskbar->AddChild(slot(app(), true));
            taskbar->AddChild(slot(app(), false));
            taskbar->AddChild(fill());
            taskbar->Tooltip = "How the game shows on the Windows taskbar while it runs (24 px at 100 % scale).";
            icon.Row("Taskbar", taskbar);
        }

        // ---- Maps ----
        {
            NoxUI::UIPropertyRows maps = BeginPage("maps", "Maps", "The scene the editor and the game start in.");
            // The list is read when the page is built; a scene saved later shows after the window is opened again.
            const auto scenes = Scenes();
            const size_t sceneCount = scenes.size();
            NoxUI::UIPropertyRows start = maps.Card("Start Scene", "lucide:map",
                [sceneCount]() { return sceneCount == 1 ? std::string("1 scene") : std::format("{} scenes", sceneCount); },
                "The scene the editor opens this project with, and the packaged game starts in (Unreal's Editor Startup Map / Game Default Map).");
            std::vector<NoxUI::UIOptionList::Option> options{ { "None", "An empty scene", "lucide:square-dashed" } };
            for (const auto& scene : scenes)
                options.push_back({ std::filesystem::path(scene.first).stem().string(), scene.first, "lucide:map" });
            const auto pickedIndex = [scenes]()
            {
                const ProjectConfig* c = Config();
                if (!c || c->StartScene == 0)
                    return 0;
                for (size_t i = 0; i < scenes.size(); ++i)
                    if (scenes[i].second == c->StartScene)
                        return static_cast<int>(i) + 1;
                return 0;
            };
            Ref<NoxUI::UIOptionList> list(new NoxUI::UIOptionList(std::move(options), pickedIndex(), [scenes](int index)
            {
                if (ProjectConfig* c = Config())
                {
                    c->StartScene = index == 0 ? AssetHandle(0) : scenes[static_cast<size_t>(index - 1)].second;
                    Project::SaveActive();
                }
            }));
            NoxUI::AppendSync(*list, [list = list.get(), pickedIndex]()
            {
                const int index = pickedIndex();
                if (list->GetSelectedIndex() != index)
                    list->SetSelectedIndex(index);
            });
            start.GetBody()->AddChild(list);
            if (scenes.empty())
                start.Note("No scenes yet: save one (File > Save Scene As).");
        }

        // ---- C# Scripts: where the code lives (Unreal's Source/ beside Content/) ----
        {
            NoxUI::UIPropertyRows page = BeginPage("scripts", "C# Scripts", "Where the project's C# code lives.",
                "The scripts folder holds the .csproj and the .cs files, beside Assets (Unreal keeps Source/ beside Content/). Its build "
                "goes to Intermediate/Scripts/ (obj) and Binaries/Scripts/ (the dll), which version control leaves out.");
            NoxUI::UIPropertyRows card = page.Card("Scripts Folder", "lucide:folder-open");
            card.Text([]()
            {
                const std::filesystem::path scripts = Project::GetActiveScriptsDirectory();
                const std::filesystem::path relative = scripts.lexically_relative(Project::GetActiveProjectDirectory());
                return (relative.empty() ? scripts : relative).generic_string() + "/";
            });
            Ref<NoxUI::UIButton> choose(new NoxUI::UIButton("Choose Folder", [this]()
            {
                const std::string start = Project::GetActiveProjectDirectory().string();
                Utility::OpenFolderAsync(start.c_str(), [this](std::string chosen)
                {
                    if (chosen.empty() || !Project::GetActive() || !m_Hooks.MoveScriptsFolder)
                        return;
                    std::error_code error;
                    const std::filesystem::path project = std::filesystem::weakly_canonical(Project::GetActiveProjectDirectory(), error);
                    const std::filesystem::path picked = std::filesystem::weakly_canonical(chosen, error);
                    const std::filesystem::path relative = picked.lexically_relative(project);
                    bool moved = false;
                    m_ScriptsFolderMessage = (relative.empty() || *relative.begin() == "..")
                        ? std::string("Pick a folder inside the project folder (") + project.generic_string() + ").": m_Hooks.MoveScriptsFolder(relative, moved);
                    m_Rebuild = true;
                });
            }));
            choose->Icon = "lucide:folder-open";
            choose->Tooltip = "Moves the scripts folder (with its .csproj and .cs files) to a folder inside the project: an empty one, or a new one "
                              "made in the dialog. Paths in the .csproj follow; the next script build compiles from there.";
            Ref<NoxUI::UIButton> open(new NoxUI::UIButton("Show in Explorer", []()
            {
                const std::string url = "file:///" + Project::GetActiveScriptsDirectory().generic_string();
                SDL_OpenURL(url.c_str());
            }));
            open->Icon = "lucide:external-link";
            card.Row("Folder", std::vector<NoxUI::Ref<NoxUI::UIElement>>{ choose, open });
            if (!m_ScriptsFolderMessage.empty())
                card.Note(m_ScriptsFolderMessage);
            card.Note("Not allowed: the Assets folder, Intermediate/, Binaries/, Saved/, Build/, .nox/, a folder outside the project, or one "
                      "that already holds files.");
        }

        // ---- Rendering ----
        {
            NoxUI::UIPropertyRows rendering = BeginPage("rendering", "Rendering", "The quality preset and the settings saved on top of it.",
                "The project opens with the preset; the settings below replace the preset's choice for one feature each. Renderer "
                "Settings (Window > Renderer Settings) changes them for this session only.");
            std::vector<std::string> names{ std::string("Auto (") + Renderer::GetQualityName(r->GetRecommendedQuality()) + " for this GPU)" };
            for (Renderer::RenderQuality quality : kQualities)
                names.push_back(Renderer::GetQualityName(quality));
            names.push_back("Custom (keep the settings, no preset at start)");
            Hooks hooks = m_Hooks;
            NoxUI::UIPropertyRows quality = rendering.Card("Quality", "lucide:sparkles",
                [r]() { return std::string("Now: ") + Renderer::GetQualityName(r->GetCurrentQuality()); });
            quality.Choice("Render Quality", std::move(names),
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

            quality.Check("Ray Tracing", []() { const ProjectConfig* c = Config(); return c && c->RayTracing; },
                [r, hooks](bool on)
                {
                    ProjectConfig* c = Config();
                    if (!c)
                        return;
                    c->RayTracing = on;
                    r->setRayTracingAllowed(on);
                    if (c->RenderQuality != "Custom" && hooks.ApplyQuality)
                    {
                        hooks.ApplyQuality(static_cast<int>(c->RenderQuality == "Auto" ? r->GetRecommendedQuality()
                                                                                         : Renderer::ParseQualityName(c->RenderQuality, Renderer::RenderQuality::Custom)));
                        r->ApplyProjectRendererSettings(c->Renderer);
                    }
                    Project::SaveActive();
                },
                "On: the game can trace rays. Players whose graphics card can do it pick a ray traced quality; everyone else plays with raster "
                "lighting, and the game prepares only what it uses. Off: the ray traced presets run as raster ones and the packaged game leaves "
                "their shaders out: smaller, for 2D games and games that never trace rays.");

            // How 2D pictures are read when neither the texture (Pixel Art) nor the component (Filter) says.
            NoxUI::UIPropertyRows sprites = rendering.Card("2D", "lucide:image");
            sprites.Choice("2D Texture Filter", { "Linear (smooth)", "Nearest (hard pixels)" },
                []() { const ProjectConfig* c = Config(); return c && c->SpriteFilter == "Nearest" ? 1 : 0; },
                [](int index)
                {
                    if (ProjectConfig* c = Config())
                    {
                        c->SpriteFilter = index == 1 ? "Nearest" : "Linear";
                        Project::SaveActive();
                    }
                },
                "How sprites, tiles and 2D particles are drawn larger than their picture, when their Filter is Project Default. Textures marked Pixel Art "
                "keep hard pixels either way.");

            // Step 6: Rendering Style (Physical / Stylized) + async project audit of non-physical materials (Toon / Custom Lit).
            NoxUI::UIPropertyRows style = rendering.Card("Style", "lucide:palette");
            style.Choice("Rendering Style",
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
                style.Note("Non-physical materials: scanning the project's materials.");
            }
            else if (m_AuditResult.NonPhysical.empty())
            {
                style.Note("Non-physical materials: none (" + std::to_string(m_AuditResult.TotalMaterials) + " materials checked).");
            }
            else
            {
                const std::string header = "Non-physical materials (" + std::to_string(m_AuditResult.NonPhysical.size()) + " of " +
                                           std::to_string(m_AuditResult.TotalMaterials) +
                                           (config->RenderingStyle == "Stylized" ? " - allowed in Stylized style)" : " - flagged in Physical style)");
                style.Note(header);
                for (const std::string& entry : m_AuditResult.NonPhysical)
                    style.Note(entry);
            }
            auto refreshBtn = NoxUI::Button(m_AuditRunning ? "Scanning" : "Rescan Materials", [this]()
            {
                if (!m_AuditRunning)
                {
                    StartMaterialAudit();
                    m_Rebuild = true;
                }
            });
            refreshBtn->SetEnabled(!m_AuditRunning);
            refreshBtn->Tooltip = "Scan all project .nmat files asynchronously for Toon / Custom Lit materials.";
            refreshBtn->HAlign = NoxUI::UIAlignment::Start;
            style.Row("", refreshBtn);

            NoxUI::UIPropertyRows savedRows = rendering.Card("Saved on top of the preset", "lucide:list-checks", {},
                "The .nproj's Renderer settings: the editor and the packaged game start with them.");
            ProjectRendererSettings* saved = &config->Renderer;
            const auto choice = [&savedRows, saved, r](const std::string& label, int32_t ProjectRendererSettings::*field,
                                                      std::vector<std::pair<int32_t, const char*>> options)
            {
                std::vector<std::string> names{ "Preset's" };
                for (const auto& option : options)
                    names.push_back(option.second);
                savedRows.Choice(label, std::move(names),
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
            choice("Variable Rate Lighting", &ProjectRendererSettings::VariableRateLighting, { { 0, "Off" }, { 1, "On" } });
            choice("Volumetric Fog", &ProjectRendererSettings::VolumetricFog, { { 0, "Off" }, { 1, "On" } });
            choice("Bloom", &ProjectRendererSettings::Bloom, { { 0, "Off" }, { 1, "On" } });
            choice("Depth of Field", &ProjectRendererSettings::DepthOfField, { { 0, "Off" }, { 1, "On" } });
            choice("Motion Blur", &ProjectRendererSettings::MotionBlur, { { 0, "Off" }, { 1, "On" } });
            choice("Order-Independent Transparency", &ProjectRendererSettings::OIT, { { 0, "Off" }, { 1, "Weighted Blended" }, { 2, "AVBOIT" } });
            choice("Upscaler", &ProjectRendererSettings::Upscaler, { { 0, "Off" }, { 1, "Native" }, { 2, "Quality" }, { 3, "Balanced" }, { 4, "Performance" }, { 5, "Ultra Performance" } });
            choice("Temporal Anti-Aliasing", &ProjectRendererSettings::TAA, { { 0, "Off" }, { 1, "On" } });
        }

        // ---- Input ----
        {
            NoxUI::UIPropertyRows input = BeginPage("input", "Input", "The key bindings that work from the first frame of Play and of the game.",
                "How input works (Unreal's Enhanced Input), in three parts:\n"
                "1. An Input Action is something the player does: IA_Jump (a button), IA_Move (two axes).\n"
                "2. An Input Mapping Context binds keys, mouse buttons and gamepad sticks to actions: Space to IA_Jump, W A S D to IA_Move.\n"
                "3. The contexts listed here are on from the first frame (Unreal's Default Mapping Contexts); scripts turn others on and off "
                "(Input.AddMappingContext / RemoveMappingContext). A script reads an action -- Input.Action(\"IA_Jump\").Triggered, "
                "Input.Action(\"IA_Move\").Vector2 -- so players can rebind its keys.\n"
                "Make both in the Content Browser: Add > Input Action / Input Mapping Context; double-click one to edit it (or Edit Keys "
                "here for a default context). A script can also read a key directly (Input.IsKeyDown(KeyCode.Space)) without any of this.\n"
                "Players' rebound keys: InputBindings.yaml in the player's folder (Play: <Project>/Saved/Player).");
            // The one-screen input map (InputSettingsPage): context tabs, actions with key chips, settings inline.
            input.GetBody()->AddChild(m_InputPage.GetRoot(context));
            m_View->SetPageVariant("input", "wide"); // (a table: the theme's wider page)
        }

        // ---- Packaged game ----
        {
            NoxUI::UIPropertyRows page = BeginPage("game", "Packaged Game", "How the game's window opens.",
                "Players' own settings (window, resolution, v-sync, quality, volume, the game's values): Settings.yaml in the player's "
                "folder (Play: <Project>/Saved/Player). Saves: SaveGames/ there.");
            NoxUI::UIPropertyRows window = page.Card("Window", "lucide:app-window");

            // The modes as pictures of a screen: a window on it, a window covering it, the display itself.
            static const char* modes[] = { "Windowed", "Borderless", "Fullscreen" };
            const auto screen = [](float inset, bool titleBar, const char* token)
            {
                return [inset, titleBar, token](NoxUI::UIDrawList& drawList, const NoxUI::UIRect& rect, const NoxUI::UITheme& theme, bool)
                {
                    const float h = rect.Height();
                    const glm::vec2 min{ rect.Min.x + rect.Width() * inset, rect.Min.y + h * inset * 0.8f };
                    const glm::vec2 max{ rect.Max.x - rect.Width() * inset, rect.Max.y - h * inset * 0.8f };
                    const float radius = h * 0.06f;
                    drawList.AddRoundedRect(min, max, theme.GetToken(token), glm::vec4(radius));
                    if (titleBar)
                        drawList.AddRoundedRect(min, { max.x, min.y + h * 0.11f }, theme.GetToken("BorderHover"), glm::vec4(radius, radius, 0.0f, 0.0f));
                };
            };
            Ref<NoxUI::UIPictureChoice> mode(new NoxUI::UIPictureChoice({
                    { modes[0], "A window on the desktop", screen(0.2f, true, "Surface3"),
                      "A window players can move and resize (Default Resolution, fitted to the screen)." },
                    { modes[1], "Covers the screen", screen(0.06f, false, "Surface3"),
                      "A window without edges covering the screen at the desktop's resolution: switching to other programs is quick." },
                    { modes[2], "Switches the display", screen(0.0f, false, "SurfaceOn"),
                      "Exclusive fullscreen: the display switches to the game's resolution." } },
                [] { const ProjectConfig* c = Config(); return c ? static_cast<int>(ParseWindowMode(c->WindowMode)) : 1; }(),
                [](int index) { if (ProjectConfig* c = Config()) { c->WindowMode = modes[index]; Project::SaveActive(); } }));
            NoxUI::AppendSync(*mode, [mode = mode.get()]()
            {
                const ProjectConfig* c = Config();
                const int index = c ? static_cast<int>(ParseWindowMode(c->WindowMode)) : 1;
                if (mode->GetSelectedIndex() != index)
                    mode->SetSelectedIndex(index);
            });
            window.Row("Mode", mode, "How the packaged game opens (NoxRuntime). Alt+Enter toggles a window in the game. A player's choice "
                                     "(C# GameSettings.WindowMode) wins.");

            // Width x height, each a number field with its unit at the right.
            const auto setWidth = [](int value) { if (ProjectConfig* c = Config()) { c->ResolutionWidth = static_cast<uint32_t>(value); Project::SaveActive(); } };
            const auto setHeight = [](int value) { if (ProjectConfig* c = Config()) { c->ResolutionHeight = static_cast<uint32_t>(value); Project::SaveActive(); } };
            Ref<NoxUI::UIDragScalar> width = NoxUI::UIPropertyRows::IntField(
                []() { const ProjectConfig* c = Config(); return c ? static_cast<int>(c->ResolutionWidth) : 1920; }, setWidth, 320, 16384, true);
            Ref<NoxUI::UIDragScalar> height = NoxUI::UIPropertyRows::IntField(
                []() { const ProjectConfig* c = Config(); return c ? static_cast<int>(c->ResolutionHeight) : 1080; }, setHeight, 240, 16384, true);
            for (const auto& [field, unit] : { std::pair{ width, "width" }, std::pair{ height, "height" } })
            {
                field->ShowFill = false; // (a size, not a share of a range)
                field->Suffix = unit;
                field->WidthMode = NoxUI::UISizeMode::Fill;
            }
            auto times = NoxUI::Label("\xC3\x97").TextColor("TextFaint").Get(); // (x)
            times->VAlign = NoxUI::UIAlignment::Center;
            window.Row("Resolution", std::vector<NoxUI::Ref<NoxUI::UIElement>>{ width, times, height },
                       "The game window's size in pixels when it opens Windowed (fitted to the screen), until the player picks a resolution "
                       "(C# GameSettings.Resolution).");

            // Common sizes in one click; none is picked while the size is another.
            static constexpr std::array<std::pair<uint32_t, uint32_t>, 4> presets{ { { 1280, 720 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 } } };
            const auto presetIndex = []()
            {
                const ProjectConfig* c = Config();
                for (size_t i = 0; c && i < presets.size(); ++i)
                    if (presets[i].first == c->ResolutionWidth && presets[i].second == c->ResolutionHeight)
                        return static_cast<int>(i);
                return -1;
            };
            std::vector<std::string> presetNames;
            for (const auto& [w, h] : presets)
                presetNames.push_back(std::format("{} \xC3\x97 {}", w, h));
            Ref<NoxUI::UISegmentedControl> sizes(new NoxUI::UISegmentedControl(std::move(presetNames), presetIndex(), [](int index)
            {
                if (ProjectConfig* c = Config())
                {
                    c->ResolutionWidth = presets[static_cast<size_t>(index)].first;
                    c->ResolutionHeight = presets[static_cast<size_t>(index)].second;
                    Project::SaveActive();
                }
            }));
            NoxUI::AppendSync(*sizes, [sizes = sizes.get(), presetIndex]()
            {
                const int index = presetIndex();
                if (sizes->GetSelectedIndex() != index)
                    sizes->SetSelectedIndex(index);
            });
            window.Row("Presets", sizes, "Sets the resolution above to a common size.");
        }

        // ---- Physics ----
        {
            NoxUI::UIPropertyRows physics = BeginPage("surfaces", "Physical Surfaces", "The surface types materials and bodies pick.",
                "Unreal's Physical Surface types: materials (Material editor) and bodies (Rigid Body 3D) pick one; footstep notifies play a "
                "sound per surface. Rename a surface in its field (Enter or click away applies it); materials and the open scene's bodies "
                "that use it follow.");
            NoxUI::UIPropertyRows card = physics.Card("Surfaces", "lucide:layers", []()
            {
                const ProjectConfig* c = Config();
                const size_t count = c ? c->PhysicalSurfaces.size() : 0;
                return count == 1 ? std::string("1 surface") : std::format("{} surfaces", count);
            });
            // The rows are built again on their own (a surface added or removed), in a box of the card's: dividers between them too.
            m_Surfaces = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            m_Surfaces->StyleClass = "SettingsCardRows";
            m_Surfaces->WidthMode = NoxUI::UISizeMode::Fill;
            m_SurfaceStyle = card.GetStyle();
            card.GetBody()->AddChild(m_Surfaces);
            RebuildSurfaces();
        }

        // ---- Editor > Units (Unreal: Editor Preferences > Units & Measurement) ----
        {
            NoxUI::UIPropertyRows units = BeginPage("editor", "Units", "How the editor writes lengths.",
                "The size readouts (Inspector, Content Browser) and the Measure Tool. The world's own unit (1 unit = 1 cm here) does not change.");
            NoxUI::UIPropertyRows card = units.Card("Display Units", "lucide:ruler");
            card.Choice("Lengths", { "Centimeters (cm)", "Meters (m)", "Auto (cm below 1 m, m above)", "World units (pixels in a 2D game)" },
                []()
                {
                    const ProjectConfig* c = Config();
                    return !c ? 0 : static_cast<int>(WorldUnits::ParseDisplayUnit(c->DisplayUnit));
                },
                [](int index)
                {
                    ProjectConfig* c = Config();
                    if (!c)
                        return;
                    const auto unit = static_cast<WorldUnits::DisplayUnit>(std::clamp(index, 0, 3));
                    c->DisplayUnit = WorldUnits::DisplayUnitName(unit);
                    WorldUnits::SetDisplayUnit(unit);
                    Project::SaveActive();
                });
        }

        m_View->Finish();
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
        NoxUI::UIPropertyRows rows(m_Surfaces, m_Context);
        rows.SetStyle(m_SurfaceStyle);
        std::vector<std::string>& surfaces = config->PhysicalSurfaces;
        for (size_t i = 0; i < surfaces.size(); ++i)
        {
            if (i == 0)
            {
                auto label = NoxUI::Label(surfaces[0]).TextColor("TextMuted").Get();
                label->VAlign = NoxUI::UIAlignment::Center;
                rows.Row("Default", label, "A material or body without a surface has this one. It is always there.");
                m_SurfaceFields.push_back(nullptr);
                continue;
            }
            auto field = NoxUI::MakeUI<NoxUI::UITextInput>();
            field->Text = surfaces[i];
            field->WidthMode = NoxUI::UISizeMode::Fill;
            field->OnSubmit = [this, i](const std::string& text) { CommitSurface(i, text); };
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
            rows.Row(std::format("Surface {}", i), std::vector<NoxUI::Ref<NoxUI::UIElement>>{ field, remove });
            m_SurfaceFields.push_back(field);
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
        add->Icon = "lucide:plus";
        add->HAlign = NoxUI::UIAlignment::Start;
        rows.Row("", add);
    }

    NoxUI::UITextureID ProjectSettingsPanel::LoadIconPreview()
    {
        // The project's icon as a texture for the Description page, read again when its file or its time changes (a new icon
        // copied over Icon.png keeps the name).
        const ProjectConfig* config = Config();
        std::string key;
        std::filesystem::path file;
        if (config && !config->Icon.empty())
        {
            file = config->Icon.is_absolute() ? config->Icon : Project::GetProjectDirectory() / config->Icon;
            std::error_code error;
            const auto time = std::filesystem::last_write_time(file, error);
            key = file.generic_string() + "|" + (error ? std::string("missing") : std::to_string(time.time_since_epoch().count()));
        }
        if (key == m_IconKey)
            return m_IconTexture;
        if (m_IconTexture != NoxUI::kInvalidTextureID)
            NoxUI::UIImage::DestroyTexture(m_IconTexture);
        m_IconTexture = NoxUI::kInvalidTextureID;
        m_IconKey = key;
        if (file.empty())
            return m_IconTexture;
        int width = 0, height = 0, channels = 0;
        if (stbi_uc* pixels = stbi_load(file.string().c_str(), &width, &height, &channels, 4))
        {
            m_IconTexture = NoxUI::UIImage::UploadTextureRGBA8(static_cast<uint32_t>(width), static_cast<uint32_t>(height), pixels, true);
            stbi_image_free(pixels);
        }
        else
            NOX_CORE_WARN("Project Settings: the icon {} could not be read ({})", file.generic_string(), stbi_failure_reason());
        return m_IconTexture;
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
        m_InputPage.Update();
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
