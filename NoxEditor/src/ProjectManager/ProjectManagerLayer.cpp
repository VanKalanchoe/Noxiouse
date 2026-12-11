#include "ProjectManagerLayer.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>

#include <SDL3/SDL_misc.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include "EditorLayer.h"
#include <NoxUI/Core/UIContext.h>
#include "NoxCore/Asset/TextureImporter.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Version.h"
#include "NoxCore/Core/Window.h"
#include "NoxCore/Renderer/Renderer.h"
#include <NoxUI/Core/UIBuilder.h>
#include "NoxCore/UI/Core/UILayer.h"
#include <NoxUI/Layout/UIWrapBox.h>
#include <NoxUI/Widgets/UIBadge.h>
#include <NoxUI/Widgets/UIIcon.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include <NoxUI/Widgets/UISegmentedControl.h>
#include "NoxCore/Utils/Utils.h"

namespace Nox
{
    namespace
    {
        // A second click on the same project card within this time opens it (NoxUI's pointer events carry no click count).
        constexpr uint64_t kDoubleClickMs = 450;

        constexpr float kSidebarWidth = 248.0f;
        constexpr float kProjectCardWidth = 264.0f;
        constexpr float kTemplateCardWidth = 232.0f;
        constexpr float kDetailsWidth = 380.0f;

        std::string ToLower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        std::string Age(const std::filesystem::path& file)
        {
            std::error_code error;
            const auto written = std::filesystem::last_write_time(file, error);
            if (error)
                return {};
            const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
                std::filesystem::file_time_type::clock::now() - written).count();
            char text[64];
            if (seconds < 60)
                return "just now";
            if (seconds < 3600)
                std::snprintf(text, sizeof(text), "%lld minutes ago", static_cast<long long>(seconds / 60));
            else if (seconds < 86400)
                std::snprintf(text, sizeof(text), "%lld hours ago", static_cast<long long>(seconds / 3600));
            else
                std::snprintf(text, sizeof(text), "%lld days ago", static_cast<long long>(seconds / 86400));
            return text;
        }

        void ShowInFolder(const std::filesystem::path& folder)
        {
            SDL_OpenURL(("file:///" + folder.generic_string()).c_str());
        }

        NoxUI::UIColor Accent() { return NoxUI::ThemeColor("Accent", { 0.26f, 0.53f, 0.96f, 1.0f }); }
        NoxUI::UIColor Muted() { return NoxUI::ThemeColor("TextMuted", { 0.58f, 0.62f, 0.69f, 1.0f }); }
        NoxUI::UIColor ErrorRed() { return NoxUI::ThemeColor("StatusError", { 0.92f, 0.36f, 0.38f, 1.0f }); }
        NoxUI::UIColor WarningAmber() { return NoxUI::ThemeColor("Warning", { 0.85f, 0.62f, 0.22f, 1.0f }); }

        // Muted text; `wrap` false: one line, cut with "..." when it does not fit.
        Ref<NoxUI::UILabel> MutedLabel(const std::string& text, bool wrap = true, float fontSize = 0.0f)
        {
            auto label = NoxUI::Label(text, fontSize).FillWidth();
            label->WordWrap = wrap;
            label->UseColorOverride = true;
            label->ColorOverride = Muted();
            return label;
        }

        Ref<NoxUI::UILabel> ErrorLabel()
        {
            auto label = NoxUI::Label().FillWidth();
            label->WordWrap = true;
            label->UseColorOverride = true;
            label->ColorOverride = ErrorRed();
            label->Visible = false;
            return label;
        }

        // A small upper-case heading over a group of fields (WORLD UNITS, PROJECT NAME, ...).
        Ref<NoxUI::UILabel> SectionLabel(const std::string& text)
        {
            auto label = MutedLabel(text, false, 14.0f);
            label->Margin = NoxUI::UIThickness{ 0.0f, 6.0f, 0.0f, 0.0f };
            return label;
        }

        Ref<NoxUI::UIElement> Badge(const std::string& text, const NoxUI::UIColor& color)
        {
            auto badge = NoxUI::MakeUI<NoxUI::UIBadge>(text, color);
            badge->VAlign = NoxUI::UIAlignment::Center;
            return badge;
        }

        // A picture, or the first letter of `name` on a tile of the same size when there is none.
        Ref<NoxUI::UIElement> PictureOrInitial(const Ref<Texture2D>& picture, const std::string& name, float width, float height, bool fillWidth)
        {
            if (picture && picture->GetDescriptorIndexSlot() != ~0u)
            {
                auto image = NoxUI::MakeUI<NoxUI::UIImage>(picture->GetDescriptorIndexSlot(), NoxUI::UIVec2{ width, height });
                image->CornerRadius = NoxUI::UICornerRadius::All(6.0f);
                if (fillWidth)
                {
                    image->WidthMode = NoxUI::UISizeMode::Fill;
                    image->HeightMode = NoxUI::UISizeMode::Auto;
                    image->AspectRatio = width / height;
                }
                return image;
            }
            const std::string initial(1, name.empty() ? '?' : static_cast<char>(std::toupper(static_cast<unsigned char>(name.front()))));
            auto initialLabel = NoxUI::Label(initial, height * 0.42f).Fill().Align(NoxUI::UIAlignment::Center, NoxUI::UIAlignment::Center);
            initialLabel->UseColorOverride = true;
            initialLabel->ColorOverride = NoxUI::ThemeColor("ProjectInitial", { 0.78f, 0.84f, 0.94f, 1.0f });
            auto box = NoxUI::VStack(0.0f, { initialLabel }).Style("ProjectThumb").Background(true);
            if (fillWidth)
            {
                box->WidthMode = NoxUI::UISizeMode::Fill;
                box->HeightMode = NoxUI::UISizeMode::Fixed;
                box->FixedSize.y = height;
            }
            else
                box.FixedSize(width, height);
            return box;
        }

        // A clickable element: a left click that is released over it calls `onClick` (the TemplateCard pattern; the element is not
        // a button so it can hold a picture and several lines).
        void MakeClickable(NoxUI::UIElement* element, std::function<void()> onClick)
        {
            element->HitTestMode = NoxUI::UIHitTestMode::Self;
            element->Focusable = true;
            element->OnMouseUp = [element, onClick = std::move(onClick)](const NoxUI::UIPointerEvent& e)
            {
                if (e.Button != 1 || !element->GetBounds().Contains(e.Position))
                    return false;
                onClick();
                return true;
            };
        }

        const char* kUnitsNotes[] = {
            "1 unit = 1 cm, like Unreal. Imported models are scaled to it.",
            "1 unit = 1 m, like Godot and Unity. Imported models are scaled to it."
        };
        const char* kUnitsNoteTail = "The one default that cannot be changed later without re-placing what is built.";
        const char* kVersioningNotes[] = {
            "Adds a .gitignore (caches, builds, the MCP token in .nox/) and a .gitattributes (line endings, binary files). "
            "Run git init in the project folder yourself.",
            "Like Git, and stores pictures, models, sounds and cooked assets with Git LFS (run git lfs install once per computer).",
            "No version control files are written."
        };
    }

    ProjectManagerLayer::ProjectManagerLayer() : Layer("ProjectManagerLayer")
    {
        if (auto win = Application::Get().getWindow(); win && win->getHandle())
            SDL_SetWindowTitle(win->getHandle(), (std::string("Nox Project Manager - ") + kEngineVersion).c_str());

        m_OpenLast = ProjectLibrary::GetOpenLastProjectAtStartup();
        m_NewLocation = ProjectLibrary::GetDefaultProjectLocation().generic_string();

        RefreshEntries();
        RefreshTemplates();
        // No project yet: straight to New Project (Unreal's browser opens on its templates when nothing was opened before).
        m_Page = m_Projects.empty() ? Page::NewProject : Page::Recent;
        BuildUI();
    }

    ProjectManagerLayer::~ProjectManagerLayer()
    {
        *m_Alive = false;
        for (Entry& entry : m_Projects)
            if (entry.Thumbnail)
                Renderer::DeferAssetRelease(entry.Thumbnail);
        for (auto& [path, picture] : m_Pictures)
            if (picture)
                Renderer::DeferAssetRelease(picture);
    }

    void ProjectManagerLayer::OnUpdate(Timestep /*ts*/)
    {
    }

    Ref<Texture2D> ProjectManagerLayer::TemplatePicture(const std::filesystem::path& picture)
    {
        if (picture.empty())
            return nullptr;
        if (const auto found = m_Pictures.find(picture); found != m_Pictures.end())
            return found->second;
        std::error_code error;
        Ref<Texture2D> texture;
        if (std::filesystem::exists(picture, error))
            texture = TextureImporter::LoadTexture2D(picture, { .flip = false, .generateMips = false });
        m_Pictures[picture] = texture;
        return texture;
    }

    void ProjectManagerLayer::OpenProjectFile(const std::filesystem::path& projectFile)
    {
        if (m_Opening || projectFile.empty())
            return;

        auto showError = [this](const std::string& text)
        {
            if (m_Page != Page::Recent)
                ShowPage(Page::Recent);
            if (m_OpenErrorLabel)
            {
                m_OpenErrorLabel->Text = text;
                m_OpenErrorLabel->Visible = true;
            }
        };
        std::error_code error;
        if (!std::filesystem::exists(projectFile, error))
        {
            showError("The project file " + projectFile.generic_string() + " does not exist (moved or deleted?).");
            return;
        }
        if (const std::string problem = ProjectLibrary::CheckProjectCompatibility(projectFile); !problem.empty())
        {
            showError(problem);
            return;
        }

        if (m_OpenErrorLabel)
            m_OpenErrorLabel->Visible = false;

        ProjectLibrary::RememberRecentProject(projectFile);
        m_Opening = true;

        // (a new Basic project's scene is built by the editor from the project's Saved/NewProject.txt)
        const std::filesystem::path file = projectFile;
        Application::Get().QueueAfterFrame([file]()
        {
            Application& app = Application::Get();
            app.PopLayer<ProjectManagerLayer>();
            app.PushLayer<EditorLayer>(file, false);
        });
    }

    void ProjectManagerLayer::RefreshEntries()
    {
        for (Entry& entry : m_Projects)
            if (entry.Thumbnail)
                Renderer::DeferAssetRelease(entry.Thumbnail);
        m_Projects.clear();

        auto pushEntry = [this](const std::filesystem::path& file, bool isSample)
        {
            std::error_code error;
            Entry e;
            e.File = file;
            e.Exists = std::filesystem::exists(file, error);
            e.Sample = isSample;
            e.Name = e.Exists ? ProjectLibrary::ReadProjectName(file) : file.stem().string();
            e.Modified = e.Exists ? Age(file) : std::string();
            e.Problem = e.Exists ? ProjectLibrary::CheckProjectCompatibility(file) : std::string();
            const std::filesystem::path pic = e.Exists ? ProjectLibrary::FindProjectPicture(file) : std::filesystem::path();
            if (!pic.empty())
                e.Thumbnail = TextureImporter::LoadTexture2D(pic, { .flip = false, .generateMips = false });
            m_Projects.push_back(std::move(e));
        };

        const std::filesystem::path sample = ProjectLibrary::FindSampleProject();
        for (const std::filesystem::path& file : ProjectLibrary::LoadRecentProjects())
            pushEntry(file, !sample.empty() && file == sample);

        if (!sample.empty())
        {
            const bool alreadyListed = std::any_of(m_Projects.begin(), m_Projects.end(), [&sample](const Entry& e) { return e.File == sample; });
            if (!alreadyListed)
                pushEntry(sample, true);
        }

        // Keep the selection when the project is still listed; otherwise the first one (the most recently opened).
        if (!FindEntry(m_SelectedProject))
            m_SelectedProject = m_Projects.empty() ? std::filesystem::path() : m_Projects.front().File;

        if (m_ProjectCount)
            m_ProjectCount->Text = std::to_string(m_Projects.size());
    }

    void ProjectManagerLayer::RefreshTemplates()
    {
        m_Templates = ProjectLibrary::ListTemplates();
        m_TemplateIndex = std::clamp(m_TemplateIndex, 0, static_cast<int>(m_Templates.size()) - 1);
    }

    const ProjectManagerLayer::Entry* ProjectManagerLayer::FindEntry(const std::filesystem::path& file) const
    {
        if (file.empty())
            return nullptr;
        for (const Entry& entry : m_Projects)
            if (entry.File == file)
                return &entry;
        return nullptr;
    }

    // ---- Projects page ------------------------------------------------------------------------------------------------------------

    void ProjectManagerLayer::RebuildProjectList()
    {
        if (!m_ProjectList)
            return;

        m_ProjectList->ClearChildren();
        m_ProjectCards.clear();

        if (m_Projects.empty())
        {
            // Empty state: what to do next, in the middle of the page.
            auto icon = NoxUI::MakeUI<NoxUI::UIIcon>("cube", 56.0f);
            icon->UseCustomColor = true;
            icon->Color = Accent();
            icon->HAlign = NoxUI::UIAlignment::Center;
            auto hint = MutedLabel("Make one from a template, or open a project (.nproj) that is somewhere on disk.");
            hint->WidthMode = NoxUI::UISizeMode::Auto;
            hint->WordWrap = false;
            hint->HAlign = NoxUI::UIAlignment::Center;
            auto buttons = NoxUI::HStack(10.0f, {
                NoxUI::Button("New Project", [this]() { Navigate(Page::NewProject); }).Primary(),
                NoxUI::Button("Open Project...", [this]()
                {
                    Utility::OpenFileAsync("Nox Project\0nproj\0", [this, alive = m_Alive](std::string file)
                    {
                        if (*alive && !file.empty())
                            OpenProjectFile(file);
                    });
                })
            }).HAlign(NoxUI::UIAlignment::Center);
            auto empty = NoxUI::VStack(12.0f, { icon, NoxUI::Label("No projects yet", 24.0f).HAlign(NoxUI::UIAlignment::Center), hint, buttons })
                             .HAlign(NoxUI::UIAlignment::Center)
                             .Margin(0.0f, 80.0f);
            m_ProjectList->AddChild(empty);
            UpdateSelectionBar();
            return;
        }

        const std::string needle = ToLower(m_SearchFilter);
        auto grid = NoxUI::Wrap(16.0f, 16.0f, {});
        grid->WidthMode = NoxUI::UISizeMode::Fill;
        grid->HeightMode = NoxUI::UISizeMode::Auto;

        for (const Entry& entry : m_Projects)
        {
            if (!needle.empty())
            {
                const std::string hayName = ToLower(entry.Name);
                const std::string hayPath = ToLower(entry.File.generic_string());
                if (hayName.find(needle) == std::string::npos && hayPath.find(needle) == std::string::npos)
                    continue;
            }

            auto titleRow = NoxUI::HStack(6.0f, { NoxUI::Label(entry.Name, 19.0f).FillWidth().VAlign(NoxUI::UIAlignment::Center) }).FillWidth();
            if (entry.Sample)
                titleRow->AddChild(Badge("Sample", Accent()));
            if (!entry.Exists)
                titleRow->AddChild(Badge("Missing", ErrorRed()));
            if (!entry.Problem.empty())
                titleRow->AddChild(Badge("Newer Nox", WarningAmber()));

            auto pathLabel = MutedLabel(entry.File.parent_path().generic_string(), false, 15.0f);
            auto ageLabel = MutedLabel(!entry.Exists ? "Not found on disk"
                                       : !entry.Problem.empty() ? "Made with a newer Nox"
                                       : entry.Modified.empty() ? std::string() : "Edited " + entry.Modified, false, 15.0f);
            if (!entry.Exists || !entry.Problem.empty())
                ageLabel->ColorOverride = entry.Exists ? WarningAmber() : ErrorRed();

            const bool selected = entry.File == m_SelectedProject;
            auto card = NoxUI::VStack(8.0f, {
                PictureOrInitial(entry.Thumbnail, entry.Name, kProjectCardWidth - 16.0f, (kProjectCardWidth - 16.0f) * 9.0f / 16.0f, false),
                titleRow,
                NoxUI::VStack(2.0f, { pathLabel, ageLabel }).FillWidth()
            })
            .Style("ProjectCard", selected ? "selected" : "")
            .Background(true)
            .Padding(8.0f)
            .Tooltip(entry.Problem.empty() ? entry.File.generic_string() + "\nDouble-click to open" : entry.Problem)
            .FixedSize(kProjectCardWidth, 0.0f);
            card->HeightMode = NoxUI::UISizeMode::Auto;

            NoxUI::UIElement* raw = card.Get().get();
            MakeClickable(raw, [this, file = entry.File]()
            {
                const uint64_t now = SDL_GetTicks();
                const bool secondClick = file == m_LastClickedProject && now - m_LastClickTicks <= kDoubleClickMs;
                m_LastClickedProject = secondClick ? std::filesystem::path() : file;
                m_LastClickTicks = now;
                SelectProject(file);
                if (secondClick)
                    if (const Entry* e = FindEntry(file); e && e->Exists && e->Problem.empty())
                        OpenProjectFile(file);
            });
            m_ProjectCards.emplace_back(entry.File, raw);
            grid->AddChild(card);
        }

        if (m_ProjectCards.empty())
            m_ProjectList->AddChild(MutedLabel("No project matches \"" + m_SearchFilter + "\"."));
        else
            m_ProjectList->AddChild(grid);
        UpdateSelectionBar();
    }

    void ProjectManagerLayer::SelectProject(const std::filesystem::path& file)
    {
        m_SelectedProject = file;
        // (only the cards' look changes: no rebuild, so the card that was clicked stays alive)
        for (auto& [cardFile, card] : m_ProjectCards)
            card->StyleVariant = cardFile == file ? "selected" : "";
        UpdateSelectionBar();
    }

    void ProjectManagerLayer::UpdateSelectionBar()
    {
        const Entry* entry = FindEntry(m_SelectedProject);
        if (m_SelectedName)
            m_SelectedName->Text = entry ? entry->Name : std::string("No project selected");
        if (m_SelectedPath)
        {
            m_SelectedPath->Text = !entry ? std::string("Click a project to select it, double-click to open it.")
                                 : !entry->Problem.empty() ? entry->Problem
                                 : entry->File.generic_string();
            m_SelectedPath->ColorOverride = entry && !entry->Exists ? ErrorRed() : entry && !entry->Problem.empty() ? WarningAmber() : Muted();
        }
        const bool canOpen = entry && entry->Exists && entry->Problem.empty();
        if (m_OpenButton)
            m_OpenButton->SetEnabled(canOpen);
        if (m_ShowFolderButton)
            m_ShowFolderButton->SetEnabled(entry && entry->Exists);
        if (m_RemoveButton)
            m_RemoveButton->SetEnabled(entry && !entry->Sample);
    }

    Ref<NoxUI::UIElement> ProjectManagerLayer::BuildRecentPage()
    {
        auto searchBar = NoxUI::MakeUI<NoxUI::UISearchBar>("Search projects...");
        searchBar->WidthMode = NoxUI::UISizeMode::Fixed;
        searchBar->FixedSize.x = 300.0f;
        searchBar->VAlign = NoxUI::UIAlignment::Center;
        searchBar->OnSearchChanged = [this](const std::string& q)
        {
            m_SearchFilter = q;
            RebuildProjectList();
        };
        if (!m_SearchFilter.empty())
            searchBar->SetQuery(m_SearchFilter);

        auto header = NoxUI::HStack(12.0f, {
            NoxUI::VStack(2.0f, {
                NoxUI::Label("Projects", 28.0f),
                MutedLabel("Click a project to select it, double-click to open it.", false)
            }).FillWidth().VAlign(NoxUI::UIAlignment::Center),
            searchBar,
            NoxUI::Button("New Project", [this]() { Navigate(Page::NewProject); })
                .Primary()
                .Tooltip("Make a new project from a template")
                .VAlign(NoxUI::UIAlignment::Center)
        }).FillWidth();
        header->HeightMode = NoxUI::UISizeMode::Auto;

        m_OpenErrorLabel = ErrorLabel();

        m_ProjectList = NoxUI::Scroll({}, 10.0f);
        m_ProjectList->WidthMode = NoxUI::UISizeMode::Fill;
        m_ProjectList->HeightMode = NoxUI::UISizeMode::Fill;

        // The bar at the bottom: the selected project and what can be done with it.
        m_SelectedName = NoxUI::Label({}, 19.0f).FillWidth();
        m_SelectedPath = MutedLabel({}, false, 15.0f);
        m_ShowFolderButton = NoxUI::Button("Show in Folder", [this]()
        {
            if (const Entry* e = FindEntry(m_SelectedProject))
                ShowInFolder(e->File.parent_path());
        }).Tooltip("Opens the project's folder in the file browser").VAlign(NoxUI::UIAlignment::Center);
        m_RemoveButton = NoxUI::Button("Remove from List", [this]()
        {
            const std::filesystem::path file = m_SelectedProject;
            if (file.empty())
                return;
            ProjectLibrary::ForgetRecentProject(file);
            Application::Get().QueueAfterFrame([this, alive = m_Alive]()
            {
                if (!*alive)
                    return;
                m_SelectedProject.clear();
                RefreshEntries();
                RebuildProjectList();
            });
        }).Tooltip("Takes it off this list only: nothing is deleted").VAlign(NoxUI::UIAlignment::Center);
        m_OpenButton = NoxUI::Button("Open", [this]() { OpenProjectFile(m_SelectedProject); })
                           .Primary()
                           .Tooltip("Opens the selected project in the editor")
                           .VAlign(NoxUI::UIAlignment::Center);
        m_OpenButton->MinSize.x = 110.0f;

        auto footer = NoxUI::HStack(10.0f, {
            NoxUI::VStack(2.0f, { m_SelectedName, m_SelectedPath }).FillWidth().VAlign(NoxUI::UIAlignment::Center),
            m_ShowFolderButton,
            m_RemoveButton,
            m_OpenButton
        })
        .Style("PMFooter")
        .Background(true)
        .Padding(16.0f, 12.0f)
        .FillWidth();
        footer->HeightMode = NoxUI::UISizeMode::Auto;

        RebuildProjectList();

        return NoxUI::VStack(16.0f, { header, m_OpenErrorLabel, m_ProjectList, footer }).Fill();
    }

    // ---- New Project page ---------------------------------------------------------------------------------------------------------

    ProjectLibrary::NewProjectSettings ProjectManagerLayer::CurrentSettings() const
    {
        ProjectLibrary::NewProjectSettings settings;
        if (m_TemplateIndex >= 0 && m_TemplateIndex < static_cast<int>(m_Templates.size()))
            settings.Template = m_Templates[m_TemplateIndex];
        settings.Name = m_NewName;
        settings.Location = m_NewLocation;
        settings.WorldUnitsPerMeter = settings.Template.Kind == ProjectLibrary::ProjectTemplate::User ? settings.Template.WorldUnitsPerMeter
                                    : (m_UnitsIndex == 0 ? 100.0f : 1.0f);
        settings.Versioning = m_VersioningIndex == 0 ? ProjectLibrary::VersionControl::Git
                            : m_VersioningIndex == 1 ? ProjectLibrary::VersionControl::GitLfs
                            : ProjectLibrary::VersionControl::None;
        return settings;
    }

    void ProjectManagerLayer::UpdateNewProjectPreview()
    {
        const ProjectLibrary::NewProjectSettings settings = CurrentSettings();
        const std::string err = ProjectLibrary::ValidateNewProject(settings);
        if (m_CreatesLabel)
        {
            m_CreatesLabel->Text = err.empty() ? "Creates " + (settings.Location / settings.Name / (settings.Name + ".nproj")).generic_string() : std::string();
            m_CreatesLabel->Visible = err.empty();
        }
        if (m_ErrorLabel)
        {
            m_ErrorLabel->Text = err;
            m_ErrorLabel->Visible = !err.empty();
        }
        if (m_CreateButton)
            m_CreateButton->SetEnabled(err.empty());
    }

    void ProjectManagerLayer::UpdateChoiceNotes()
    {
        if (m_UnitsNote)
            m_UnitsNote->Text = std::string(kUnitsNotes[std::clamp(m_UnitsIndex, 0, 1)]) + " " + kUnitsNoteTail;
        if (m_VersioningNote)
            m_VersioningNote->Text = kVersioningNotes[std::clamp(m_VersioningIndex, 0, 2)];
    }

    void ProjectManagerLayer::CreateProject()
    {
        const ProjectLibrary::NewProjectSettings settings = CurrentSettings();
        if (!ProjectLibrary::ValidateNewProject(settings).empty())
        {
            UpdateNewProjectPreview();
            return;
        }
        std::string error;
        const std::filesystem::path created = ProjectLibrary::CreateProject(settings, error);
        if (created.empty())
        {
            if (m_ErrorLabel)
            {
                m_ErrorLabel->Text = "New Project: " + error;
                m_ErrorLabel->Visible = true;
            }
            if (m_CreatesLabel)
                m_CreatesLabel->Visible = false;
            return;
        }
        OpenProjectFile(created);
    }

    void ProjectManagerLayer::RebuildTemplateTiles()
    {
        if (!m_TemplateTiles)
            return;
        m_TemplateTiles->ClearChildren();
        m_TemplateTileElements.clear();
        for (int i = 0; i < static_cast<int>(m_Templates.size()); ++i)
        {
            const ProjectLibrary::TemplateInfo& info = m_Templates[i];
            const bool user = info.Kind == ProjectLibrary::ProjectTemplate::User;
            auto titleRow = NoxUI::HStack(6.0f, { NoxUI::Label(info.Name, 19.0f).FillWidth().VAlign(NoxUI::UIAlignment::Center) }).FillWidth();
            if (user)
                titleRow->AddChild(Badge("Yours", Accent()));
            auto tile = NoxUI::VStack(6.0f, {
                PictureOrInitial(TemplatePicture(info.Picture), info.Name, kTemplateCardWidth - 16.0f, (kTemplateCardWidth - 16.0f) * 9.0f / 16.0f, false),
                titleRow,
                MutedLabel(info.Summary, true, 15.0f)
            })
            .Style("TemplateCard", m_TemplateIndex == i ? "selected" : "")
            .Background(true)
            .Padding(8.0f)
            .Tooltip(user ? "Your template (File > Save Project as Template...)" : "Made by the engine")
            .FixedSize(kTemplateCardWidth, 0.0f);
            tile->HeightMode = NoxUI::UISizeMode::Auto;

            NoxUI::UIElement* raw = tile.Get().get();
            MakeClickable(raw, [this, i]()
            {
                if (m_TemplateIndex == i)
                    return;
                m_TemplateIndex = i;
                // Only the tiles' look changes (the clicked tile stays alive); the details panel is not a tile and is rebuilt.
                for (int t = 0; t < static_cast<int>(m_TemplateTileElements.size()); ++t)
                    m_TemplateTileElements[t]->StyleVariant = t == i ? "selected" : "";
                Application::Get().QueueAfterFrame([this, alive = m_Alive]()
                {
                    if (!*alive)
                        return;
                    RebuildTemplateDetails();
                    UpdateNewProjectPreview();
                });
            });
            m_TemplateTileElements.push_back(raw);
            m_TemplateTiles->AddChild(tile);
        }
    }

    void ProjectManagerLayer::RebuildTemplateDetails()
    {
        if (!m_TemplateDetails)
            return;
        m_TemplateDetails->ClearChildren();
        m_UnitsNote = nullptr;
        m_VersioningNote = nullptr;
        if (m_Templates.empty())
        {
            m_TemplateDetails->AddChild(MutedLabel("No templates were found next to the editor (its templates folder)."));
            return;
        }
        const ProjectLibrary::TemplateInfo& info = m_Templates[std::clamp(m_TemplateIndex, 0, static_cast<int>(m_Templates.size()) - 1)];
        const bool user = info.Kind == ProjectLibrary::ProjectTemplate::User;

        m_TemplateDetails->AddChild(PictureOrInitial(TemplatePicture(info.Picture), info.Name, kDetailsWidth - 36.0f, (kDetailsWidth - 36.0f) * 9.0f / 16.0f, true));
        m_TemplateDetails->AddChild(NoxUI::Label(info.Name, 24.0f));
        m_TemplateDetails->AddChild(MutedLabel(info.Description.empty() ? info.Summary : info.Description));
        if (user && !info.EngineVersion.empty())
            m_TemplateDetails->AddChild(MutedLabel("Saved with Nox " + info.EngineVersion + " from the project " + info.SourceName + ".", true, 15.0f));

        // World Units: what one unit of a position is.
        m_TemplateDetails->AddChild(SectionLabel("WORLD UNITS"));
        if (user)
        {
            const char* units = info.WorldUnitsPerMeter == 100.0f ? "Centimeters" : info.WorldUnitsPerMeter == 1.0f ? "Meters" : "Custom";
            m_TemplateDetails->AddChild(NoxUI::Label(std::string(units) + " (from the template)"));
        }
        else
        {
            auto units = NoxUI::MakeUI<NoxUI::UISegmentedControl>(std::vector<std::string>{ "Centimeters", "Meters" }, m_UnitsIndex,
                [this](int idx)
                {
                    m_UnitsIndex = idx;
                    UpdateChoiceNotes();
                    UpdateNewProjectPreview();
                });
            units->Tooltip = "What one unit of a position is. Imported models are scaled to it. The one choice that cannot be changed later\n"
                             "without re-placing what is built -- which is why it is asked here and the rest is in Project Settings.";
            m_TemplateDetails->AddChild(units);
            m_UnitsNote = MutedLabel({}, true, 15.0f);
            m_TemplateDetails->AddChild(m_UnitsNote);
        }

        // Version Control: which files prepare the folder for Git.
        m_TemplateDetails->AddChild(SectionLabel("VERSION CONTROL"));
        auto versioning = NoxUI::MakeUI<NoxUI::UISegmentedControl>(std::vector<std::string>{ "Git", "Git LFS", "None" }, m_VersioningIndex,
            [this](int idx)
            {
                m_VersioningIndex = idx;
                UpdateChoiceNotes();
                UpdateNewProjectPreview();
            });
        versioning->Tooltip = "Git: a .gitignore and a .gitattributes. Git LFS: large files stored with Git LFS. None: no files.\n"
                              "Run `git init` in the project folder yourself: the files only prepare it.";
        m_TemplateDetails->AddChild(versioning);
        m_VersioningNote = MutedLabel({}, true, 15.0f);
        m_TemplateDetails->AddChild(m_VersioningNote);
        UpdateChoiceNotes();

        m_TemplateDetails->AddChild(NoxUI::Separator());
        m_TemplateDetails->AddChild(MutedLabel("Everything else -- render quality, window mode, physics surfaces -- is in Project Settings once the project is open.", true, 15.0f));

        if (user)
        {
            m_TemplateDetails->AddChild(NoxUI::Button("Delete Template", [this, folder = info.Folder]()
            {
                std::string error;
                if (!ProjectLibrary::DeleteUserTemplate(folder, error))
                {
                    if (m_ErrorLabel)
                    {
                        m_ErrorLabel->Text = error;
                        m_ErrorLabel->Visible = true;
                    }
                    return;
                }
                Application::Get().QueueAfterFrame([this, alive = m_Alive]()
                {
                    if (!*alive)
                        return;
                    m_TemplateIndex = 0;
                    RefreshTemplates();
                    RebuildTemplateTiles();
                    RebuildTemplateDetails();
                    UpdateNewProjectPreview();
                });
            }).Tooltip("Deletes the template's folder (" + info.Folder.generic_string() + "); projects made from it are not touched"));
        }
    }

    Ref<NoxUI::UIElement> ProjectManagerLayer::BuildNewProjectPage()
    {
        auto header = NoxUI::VStack(2.0f, {
            NoxUI::Label("New Project", 28.0f),
            MutedLabel("Pick a template, check its two defaults on the right, then name the project and create it.", false)
        }).FillWidth();
        header->HeightMode = NoxUI::UISizeMode::Auto;

        // Templates (left) and the chosen one's details (right).
        auto wrap = NoxUI::Wrap(16.0f, 16.0f, {});
        wrap->WidthMode = NoxUI::UISizeMode::Fill;
        wrap->HeightMode = NoxUI::UISizeMode::Auto;
        m_TemplateTiles = wrap.Get();
        RebuildTemplateTiles();
        auto templatesScroll = NoxUI::Scroll({ wrap }, 8.0f);
        templatesScroll->WidthMode = NoxUI::UISizeMode::Fill;
        templatesScroll->HeightMode = NoxUI::UISizeMode::Fill;

        m_TemplateDetails = NoxUI::VStack(10.0f, {}).FillWidth();
        m_TemplateDetails->HeightMode = NoxUI::UISizeMode::Auto;
        auto detailsScroll = NoxUI::Scroll({ m_TemplateDetails }, 8.0f);
        detailsScroll->WidthMode = NoxUI::UISizeMode::Fill;
        detailsScroll->HeightMode = NoxUI::UISizeMode::Fill;
        auto detailsPanel = NoxUI::VStack(0.0f, { detailsScroll }).Style("PMDetails").Background(true).Padding(18.0f);
        detailsPanel->WidthMode = NoxUI::UISizeMode::Fixed;
        detailsPanel->FixedSize.x = kDetailsWidth;
        detailsPanel->HeightMode = NoxUI::UISizeMode::Fill;

        // Name, location and Create (bottom), Unreal's Project Name / Project Location row.
        m_NameInput = NoxUI::TextInput(m_NewName, "Project name").FillWidth();
        m_NameInput->Tooltip = "Also the folder, the C# namespace and the scripts' assembly: letters A-Z, digits and _, not starting with a digit.";
        m_NameInput->OnChanged = [this](const std::string& s)
        {
            m_NewName = s;
            UpdateNewProjectPreview();
        };
        m_NameInput->OnSubmit = [this](const std::string&) { CreateProject(); };
        m_LocationInput = NoxUI::TextInput(m_NewLocation, "Folder path").FillWidth();
        m_LocationInput->OnChanged = [this](const std::string& s)
        {
            m_NewLocation = s;
            UpdateNewProjectPreview();
        };
        // Where the project goes, in the same Explorer-style dialog as Import (a save dialog: the folder and the project's name at once --
        // the project is made in <folder>/<name>/; SDL's folder picker on Windows is the old tree view).
        auto browseFolderBtn = NoxUI::Button("Browse...", [this]()
        {
            const std::string name = m_NewName.empty() ? std::string("MyGame") : m_NewName;
            const std::string start = m_NewLocation.empty() ? std::string() : (std::filesystem::path(m_NewLocation) / (name + ".nproj")).string();
            Utility::SaveFileAsync("Nox Project\0nproj\0", start, [this, alive = m_Alive](std::string chosen)
            {
                if (!*alive || chosen.empty())
                    return;
                const std::filesystem::path path(chosen);
                m_NewLocation = path.parent_path().generic_string();
                m_NewName = path.stem().string();
                if (m_LocationInput)
                    m_LocationInput->Text = m_NewLocation;
                if (m_NameInput)
                    m_NameInput->Text = m_NewName;
                UpdateNewProjectPreview();
            });
        }).Tooltip("Choose the folder and type the project's name: it is made in <folder>/<name>/");

        m_CreatesLabel = MutedLabel({}, false, 15.0f);
        m_ErrorLabel = ErrorLabel();

        m_CreateButton = NoxUI::Button("Create Project", [this]() { CreateProject(); })
                             .Primary()
                             .Padding(22.0f, 8.0f)
                             .Tooltip("Makes the project and opens it in the editor")
                             .VAlign(NoxUI::UIAlignment::End);

        auto nameField = NoxUI::VStack(4.0f, { SectionLabel("PROJECT NAME"), m_NameInput });
        nameField->WidthMode = NoxUI::UISizeMode::Fixed;
        nameField->FixedSize.x = 260.0f;
        nameField->HeightMode = NoxUI::UISizeMode::Auto;
        auto locationField = NoxUI::VStack(4.0f, {
            SectionLabel("LOCATION"),
            NoxUI::HStack(6.0f, { m_LocationInput, browseFolderBtn }).FillWidth()
        }).FillWidth();
        locationField->HeightMode = NoxUI::UISizeMode::Auto;

        auto footer = NoxUI::VStack(6.0f, {
            NoxUI::HStack(16.0f, { nameField, locationField, m_CreateButton }).FillWidth(),
            m_CreatesLabel,
            m_ErrorLabel
        })
        .Style("PMFooter")
        .Background(true)
        .Padding(16.0f, 12.0f)
        .FillWidth();
        footer->HeightMode = NoxUI::UISizeMode::Auto;

        RebuildTemplateDetails();
        UpdateNewProjectPreview();
        return NoxUI::VStack(16.0f, {
            header,
            NoxUI::HStack(20.0f, { templatesScroll, detailsPanel }).Fill(),
            footer
        }).Fill();
    }

    // ---- Window ---------------------------------------------------------------------------------------------------------------------

    void ProjectManagerLayer::Navigate(Page page)
    {
        // (deferred: the click may come from a button on the page that is replaced)
        Application::Get().QueueAfterFrame([this, page, alive = m_Alive]()
        {
            if (*alive)
                ShowPage(page);
        });
    }

    void ProjectManagerLayer::ShowPage(Page page)
    {
        m_Page = page;
        if (m_RecentNav)
            m_RecentNav->StyleVariant = page == Page::Recent ? "active" : "";
        if (m_NewNav)
            m_NewNav->StyleVariant = page == Page::NewProject ? "active" : "";
        if (!m_Content)
            return;
        m_Content->ClearChildren();
        m_ProjectList = nullptr;
        m_ProjectCards.clear();
        m_OpenErrorLabel = nullptr;
        m_SelectedName = nullptr;
        m_SelectedPath = nullptr;
        m_OpenButton = nullptr;
        m_ShowFolderButton = nullptr;
        m_RemoveButton = nullptr;
        m_TemplateTiles = nullptr;
        m_TemplateTileElements.clear();
        m_TemplateDetails = nullptr;
        m_UnitsNote = nullptr;
        m_VersioningNote = nullptr;
        m_NameInput = nullptr;
        m_LocationInput = nullptr;
        m_CreatesLabel = nullptr;
        m_ErrorLabel = nullptr;
        m_CreateButton = nullptr;
        m_Content->AddChild(page == Page::Recent ? BuildRecentPage() : BuildNewProjectPage());
    }

    void ProjectManagerLayer::BuildUI()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;

        // Brand: the engine's mark and name.
        auto logo = NoxUI::MakeUI<NoxUI::UIIcon>("cube", 30.0f);
        logo->UseCustomColor = true;
        logo->Color = Accent();
        logo->VAlign = NoxUI::UIAlignment::Center;
        auto brand = NoxUI::HStack(10.0f, {
            logo,
            NoxUI::VStack(0.0f, { NoxUI::Label("Nox", 24.0f), MutedLabel("Project Manager", false, 15.0f) }).FillWidth().VAlign(NoxUI::UIAlignment::Center)
        }).FillWidth().Margin(NoxUI::UIThickness{ 4.0f, 0.0f, 0.0f, 14.0f });
        brand->HeightMode = NoxUI::UISizeMode::Auto;

        // A sidebar row: an icon, its text and, optionally, a count at the right.
        auto navItem = [](const char* glyph, const std::string& text, Ref<NoxUI::UILabel> trailing, std::function<void()> onClick)
        {
            auto icon = NoxUI::MakeUI<NoxUI::UIIcon>(glyph, 18.0f);
            icon->UseCustomColor = true;
            icon->Color = Muted();
            icon->VAlign = NoxUI::UIAlignment::Center;
            auto row = NoxUI::HStack(10.0f, { icon, NoxUI::Label(text).FillWidth().VAlign(NoxUI::UIAlignment::Center) })
                           .Style("NavItem")
                           .Background(true)
                           .Padding(12.0f, 9.0f)
                           .FillWidth();
            row->HeightMode = NoxUI::UISizeMode::Auto;
            if (trailing)
            {
                trailing->WidthMode = NoxUI::UISizeMode::Auto;
                trailing->VAlign = NoxUI::UIAlignment::Center;
                row->AddChild(trailing);
            }
            MakeClickable(row.Get().get(), std::move(onClick));
            return row;
        };

        m_ProjectCount = MutedLabel(std::to_string(m_Projects.size()), false, 15.0f);
        m_RecentNav = navItem("monitor", "Projects", m_ProjectCount, [this]() { Navigate(Page::Recent); }).Tooltip("Your recent projects");
        m_NewNav = navItem("play", "New Project", nullptr, [this]() { Navigate(Page::NewProject); }).Tooltip("Make a project from a template");
        auto openProject = navItem("pin", "Open Project...", nullptr, [this]()
        {
            Utility::OpenFileAsync("Nox Project\0nproj\0", [this, alive = m_Alive](std::string file)
            {
                if (*alive && !file.empty())
                    OpenProjectFile(file);
            });
        }).Tooltip("Opens a project (.nproj) that is not in the list");

        auto openLast = NoxUI::CheckBox("Reopen last project", m_OpenLast, [this](bool v)
        {
            m_OpenLast = v;
            ProjectLibrary::SetOpenLastProjectAtStartup(v);
        }).Tooltip("Open the last project when the editor starts, without this window\n(the editor's File > Project Manager... shows it again)");
        auto versionLabel = MutedLabel(std::string("Nox ") + kEngineVersion, false, 14.0f);
        versionLabel->Margin = NoxUI::UIThickness{ 0.0f, 6.0f, 0.0f, 0.0f };

        auto sidebar = NoxUI::VStack(4.0f, {
            brand,
            m_RecentNav,
            m_NewNav,
            NoxUI::Separator().Margin(4.0f, 8.0f),
            openProject,
            NoxUI::Spacer(),
            NoxUI::Separator().Margin(0.0f, 8.0f),
            openLast,
            versionLabel
        })
        .Style("PMSidebar")
        .Background(true)
        .Padding(14.0f, 20.0f);
        sidebar->WidthMode = NoxUI::UISizeMode::Fixed;
        sidebar->FixedSize.x = kSidebarWidth;
        sidebar->HeightMode = NoxUI::UISizeMode::Fill;

        m_Content = NoxUI::VStack(0.0f, {}).Fill();
        ShowPage(m_Page);

        uiLayer->SetRoot(
            NoxUI::HStack(0.0f, {
                sidebar,
                NoxUI::VStack(0.0f, { m_Content }).Fill().Padding(28.0f, 24.0f)
            })
            .Fill()
            .Style("Background")
            .Background(true)
        );
    }
}
