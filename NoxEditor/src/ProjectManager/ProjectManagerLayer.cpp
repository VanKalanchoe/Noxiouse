#include "ProjectManagerLayer.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>

#include <SDL3/SDL_misc.h>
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
#include <NoxUI/Widgets/UIDropdown.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include "NoxCore/Utils/Utils.h"

namespace Nox
{
    namespace
    {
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

        NoxUI::UIColor Muted() { return NoxUI::ThemeColor("TextMuted", { 0.58f, 0.62f, 0.69f, 1.0f }); }
        NoxUI::UIColor ErrorRed() { return NoxUI::ThemeColor("StatusError", { 0.92f, 0.36f, 0.38f, 1.0f }); }

        Ref<NoxUI::UILabel> MutedLabel(const std::string& text, bool wrap = true)
        {
            auto label = NoxUI::Label(text).FillWidth();
            label->WordWrap = wrap;
            label->UseColorOverride = true;
            label->ColorOverride = Muted();
            return label;
        }

        // A picture, or the first letter of `name` on a card of the same size when there is none.
        Ref<NoxUI::UIElement> PictureOrInitial(const Ref<Texture2D>& picture, const std::string& name, float width, float height, bool fillWidth)
        {
            if (picture && picture->GetDescriptorIndexSlot() != ~0u)
            {
                auto image = NoxUI::MakeUI<NoxUI::UIImage>(picture->GetDescriptorIndexSlot(), NoxUI::UIVec2{ width, height });
                image->CornerRadius = NoxUI::UICornerRadius::All(4.0f);
                if (fillWidth)
                {
                    image->WidthMode = NoxUI::UISizeMode::Fill;
                    image->HeightMode = NoxUI::UISizeMode::Auto;
                    image->AspectRatio = width / height;
                }
                return image;
            }
            const std::string initial(1, name.empty() ? '?' : static_cast<char>(std::toupper(static_cast<unsigned char>(name.front()))));
            auto initialLabel = NoxUI::Label(initial, height * 0.5f).Fill().Align(NoxUI::UIAlignment::Center, NoxUI::UIAlignment::Center);
            initialLabel->UseColorOverride = true;
            initialLabel->ColorOverride = NoxUI::ThemeColor("ProjectInitial", { 0.78f, 0.84f, 0.94f, 1.0f });
            auto box = NoxUI::VStack(0.0f, { initialLabel }).Style("Card").Background(true);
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

        const char* kUnitsChoices[] = { "Centimeters (1 unit = 1 cm, like Unreal)", "Meters (1 unit = 1 m, like Godot / Unity)" };
        const char* kVersioningChoices[] = { "Git (.gitignore + .gitattributes)", "Git with LFS for large files", "None" };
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
            if (m_OpenErrorLabel)
            {
                m_OpenErrorLabel->Text = text;
                m_OpenErrorLabel->Visible = true;
            }
            if (m_Page != Page::Recent)
                ShowPage(Page::Recent);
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
    }

    void ProjectManagerLayer::RefreshTemplates()
    {
        m_Templates = ProjectLibrary::ListTemplates();
        m_TemplateIndex = std::clamp(m_TemplateIndex, 0, static_cast<int>(m_Templates.size()) - 1);
    }

    void ProjectManagerLayer::RebuildProjectList()
    {
        if (!m_ProjectList)
            return;

        m_ProjectList->ClearChildren();
        const std::string needle = ToLower(m_SearchFilter);
        const NoxUI::UIColor accent = NoxUI::ThemeColor("Accent", { 0.26f, 0.53f, 0.96f, 1.0f });
        const NoxUI::UIColor missingRed = NoxUI::ThemeColor("StatusError", { 0.84f, 0.31f, 0.33f, 1.0f });
        const NoxUI::UIColor warning = NoxUI::ThemeColor("Warning", { 0.85f, 0.62f, 0.22f, 1.0f });

        int shown = 0;
        for (const Entry& entry : m_Projects)
        {
            if (!needle.empty())
            {
                const std::string hayName = ToLower(entry.Name);
                const std::string hayPath = ToLower(entry.File.generic_string());
                if (hayName.find(needle) == std::string::npos && hayPath.find(needle) == std::string::npos)
                    continue;
            }
            ++shown;

            auto titleRow = NoxUI::HStack(8.0f, { NoxUI::Label(entry.Name).VAlign(NoxUI::UIAlignment::Center) });
            auto badge = [&](const char* text, const NoxUI::UIColor& color)
            {
                auto b = NoxUI::MakeUI<NoxUI::UIBadge>(text, color);
                b->VAlign = NoxUI::UIAlignment::Center;
                titleRow->AddChild(b);
            };
            if (entry.Sample)
                badge("Sample", accent);
            if (!entry.Exists)
                badge("Missing", missingRed);
            if (!entry.Problem.empty())
                badge("Newer Nox", warning);
            if (!entry.Modified.empty())
            {
                auto modLabel = MutedLabel(entry.Modified, false);
                modLabel->WidthMode = NoxUI::UISizeMode::Auto;
                modLabel->VAlign = NoxUI::UIAlignment::Center;
                titleRow->AddChild(modLabel);
            }

            auto pathLabel = MutedLabel(entry.Problem.empty() ? entry.File.parent_path().generic_string() : entry.Problem);
            if (!entry.Exists || !entry.Problem.empty())
                pathLabel->ColorOverride = entry.Exists ? warning : missingRed;

            auto infoCol = NoxUI::VStack(4.0f, { titleRow, pathLabel }).FillWidth().VAlign(NoxUI::UIAlignment::Center);
            const bool canOpen = entry.Exists && entry.Problem.empty();
            auto openBtn = NoxUI::Button("Open", [this, file = entry.File]() { OpenProjectFile(file); })
                               .Primary().Enabled(canOpen).VAlign(NoxUI::UIAlignment::Center);
            auto folderBtn = NoxUI::Button("Show in Folder", [folder = entry.File.parent_path()]() { ShowInFolder(folder); })
                                 .Enabled(entry.Exists).VAlign(NoxUI::UIAlignment::Center);
            auto actions = NoxUI::HStack(6.0f, { openBtn, folderBtn }).VAlign(NoxUI::UIAlignment::Center);
            if (!entry.Sample)
            {
                auto removeBtn = NoxUI::Button("Remove from List", [this, file = entry.File]()
                {
                    ProjectLibrary::ForgetRecentProject(file);
                    RefreshEntries();
                    RebuildProjectList();
                }).Tooltip("Takes it off this list only: nothing is deleted").VAlign(NoxUI::UIAlignment::Center);
                actions->AddChild(removeBtn);
            }

            auto card = NoxUI::HStack(12.0f, { PictureOrInitial(entry.Thumbnail, entry.Name, 128.0f, 72.0f, false), infoCol, actions })
                            .Style("Panel")
                            .Background(true)
                            .Padding(10.0f)
                            .FillWidth();
            card->HeightMode = NoxUI::UISizeMode::Auto;
            m_ProjectList->AddChild(card);
        }

        if (shown == 0)
            m_ProjectList->AddChild(MutedLabel(m_Projects.empty()
                ? "No projects yet. Make one under New Project, or open a .nproj with Open Other..."
                : "No project matches the search."));
    }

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

    void ProjectManagerLayer::RebuildTemplateTiles()
    {
        if (!m_TemplateTiles)
            return;
        m_TemplateTiles->ClearChildren();
        for (int i = 0; i < static_cast<int>(m_Templates.size()); ++i)
        {
            const ProjectLibrary::TemplateInfo& info = m_Templates[i];
            auto tile = NoxUI::VStack(6.0f, {
                PictureOrInitial(TemplatePicture(info.Picture), info.Name, 192.0f, 108.0f, false),
                NoxUI::Label(info.Name),
                MutedLabel(info.Summary)
            })
            .Style("TemplateCard", m_TemplateIndex == i ? "selected" : "")
            .Background(true)
            .Padding(8.0f)
            .Tooltip(info.Kind == ProjectLibrary::ProjectTemplate::User ? "Your template (File > Save Project as Template...)" : "Made by the engine")
            .FixedSize(208.0f, 0.0f);
            tile->HeightMode = NoxUI::UISizeMode::Auto;
            tile->HitTestMode = NoxUI::UIHitTestMode::Self;
            tile->Focusable = true;
            NoxUI::UIElement* raw = tile.Get().get();
            tile->OnMouseUp = [this, i, raw](const NoxUI::UIPointerEvent& e)
            {
                if (e.Button != 1 || !raw->GetBounds().Contains(e.Position))
                    return false;
                m_TemplateIndex = i;
                // (deferred: this tile is among the children rebuilt)
                Application::Get().QueueAfterFrame([this, alive = m_Alive]()
                {
                    if (!*alive)
                        return;
                    RebuildTemplateTiles();
                    RebuildTemplateDetails();
                    UpdateNewProjectPreview();
                });
                return true;
            };
            m_TemplateTiles->AddChild(tile);
        }
    }

    void ProjectManagerLayer::RebuildTemplateDetails()
    {
        if (!m_TemplateDetails || m_Templates.empty())
            return;
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;
        m_TemplateDetails->ClearChildren();
        const ProjectLibrary::TemplateInfo& info = m_Templates[std::clamp(m_TemplateIndex, 0, static_cast<int>(m_Templates.size()) - 1)];
        const bool user = info.Kind == ProjectLibrary::ProjectTemplate::User;

        m_TemplateDetails->AddChild(PictureOrInitial(TemplatePicture(info.Picture), info.Name, 320.0f, 180.0f, true));
        m_TemplateDetails->AddChild(NoxUI::Label(info.Name, 24.0f));
        m_TemplateDetails->AddChild(MutedLabel(info.Description.empty() ? info.Summary : info.Description));
        if (user && !info.EngineVersion.empty())
            m_TemplateDetails->AddChild(MutedLabel("Saved with Nox " + info.EngineVersion + " from the project " + info.SourceName + "."));
        m_TemplateDetails->AddChild(NoxUI::Separator());
        m_TemplateDetails->AddChild(NoxUI::Label("Project Defaults"));

        m_TemplateDetails->AddChild(NoxUI::Label("World Units"));
        if (user)
            m_TemplateDetails->AddChild(MutedLabel(std::string("From the template: ") + (info.WorldUnitsPerMeter == 100.0f ? kUnitsChoices[0]
                                                   : info.WorldUnitsPerMeter == 1.0f ? kUnitsChoices[1] : "custom")));
        else
        {
            auto units = NoxUI::MakeUI<NoxUI::UIDropdown>(&uiLayer->GetContext(), std::vector<std::string>{ kUnitsChoices[0], kUnitsChoices[1] },
                                                          m_UnitsIndex, [this](int idx) { m_UnitsIndex = idx; UpdateNewProjectPreview(); });
            units->WidthMode = NoxUI::UISizeMode::Fill;
            units->Tooltip = "What one unit of a position is. Imported models are scaled to it. The one choice that cannot be changed later\n"
                             "without re-placing what is built -- which is why it is asked here and the rest is in Project Settings.";
            m_TemplateDetails->AddChild(units);
        }

        m_TemplateDetails->AddChild(NoxUI::Label("Version Control"));
        auto versioning = NoxUI::MakeUI<NoxUI::UIDropdown>(&uiLayer->GetContext(),
                                                           std::vector<std::string>{ kVersioningChoices[0], kVersioningChoices[1], kVersioningChoices[2] },
                                                           m_VersioningIndex, [this](int idx) { m_VersioningIndex = idx; UpdateNewProjectPreview(); });
        versioning->WidthMode = NoxUI::UISizeMode::Fill;
        versioning->Tooltip = "Git: a .gitignore (caches, builds, the MCP token in .nox/) and a .gitattributes (line endings, binary files).\n"
                              "Git with LFS: pictures, models, sounds and cooked assets stored with Git LFS (run `git lfs install` once per computer).\n"
                              "Run `git init` in the project folder yourself: the files only prepare it.";
        m_TemplateDetails->AddChild(versioning);
        m_TemplateDetails->AddChild(MutedLabel("Everything else -- render quality, window mode, physics surfaces -- is in Project Settings once the project is open."));

        if (user)
        {
            m_TemplateDetails->AddChild(NoxUI::Separator());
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

    Ref<NoxUI::UIElement> ProjectManagerLayer::BuildRecentPage()
    {
        m_OpenErrorLabel = NoxUI::Label().FillWidth();
        m_OpenErrorLabel->WordWrap = true;
        m_OpenErrorLabel->UseColorOverride = true;
        m_OpenErrorLabel->ColorOverride = ErrorRed();
        m_OpenErrorLabel->Visible = false;

        auto searchBar = NoxUI::MakeUI<NoxUI::UISearchBar>("Search recent projects...");
        searchBar->OnSearchChanged = [this](const std::string& q)
        {
            m_SearchFilter = q;
            RebuildProjectList();
        };

        m_ProjectList = NoxUI::Scroll({}, 10.0f);
        m_ProjectList->WidthMode = NoxUI::UISizeMode::Fill;
        m_ProjectList->HeightMode = NoxUI::UISizeMode::Fill;
        RebuildProjectList();

        return NoxUI::Card("Recent Projects", { m_OpenErrorLabel, searchBar, m_ProjectList }).Fill();
    }

    Ref<NoxUI::UIElement> ProjectManagerLayer::BuildNewProjectPage()
    {
        // Templates (left) and the chosen one's details (right).
        auto wrap = NoxUI::Wrap(10.0f, 10.0f, {});
        wrap->WidthMode = NoxUI::UISizeMode::Fill;
        wrap->HeightMode = NoxUI::UISizeMode::Auto;
        m_TemplateTiles = wrap.Get();
        RebuildTemplateTiles();
        auto templatesScroll = NoxUI::Scroll({ wrap }, 8.0f);
        templatesScroll->WidthMode = NoxUI::UISizeMode::Fill;
        templatesScroll->HeightMode = NoxUI::UISizeMode::Fill;
        auto templatesCard = NoxUI::Card("Templates", { templatesScroll }).Fill(1.6f);

        m_TemplateDetails = NoxUI::VStack(8.0f, {}).FillWidth();
        m_TemplateDetails->HeightMode = NoxUI::UISizeMode::Auto;
        RebuildTemplateDetails();
        auto detailsScroll = NoxUI::Scroll({ m_TemplateDetails }, 8.0f);
        detailsScroll->WidthMode = NoxUI::UISizeMode::Fill;
        detailsScroll->HeightMode = NoxUI::UISizeMode::Fill;
        auto detailsCard = NoxUI::Card("Details", { detailsScroll }).Fill(1.0f);

        // Name and location (bottom), Unreal's Project Location / Project Name row.
        m_NameInput = NoxUI::TextInput(m_NewName, "Project name").FillWidth();
        m_NameInput->Tooltip = "Also the folder, the C# namespace and the scripts' assembly: letters A-Z, digits and _, not starting with a digit.";
        m_NameInput->OnChanged = [this](const std::string& s)
        {
            m_NewName = s;
            UpdateNewProjectPreview();
        };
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

        m_CreatesLabel = MutedLabel({});
        m_ErrorLabel = NoxUI::Label().FillWidth();
        m_ErrorLabel->WordWrap = true;
        m_ErrorLabel->UseColorOverride = true;
        m_ErrorLabel->ColorOverride = ErrorRed();
        m_ErrorLabel->Visible = false;

        m_CreateButton = NoxUI::Button("Create", [this]()
        {
            const ProjectLibrary::NewProjectSettings settings = CurrentSettings();
            std::string error;
            const std::filesystem::path created = ProjectLibrary::CreateProject(settings, error);
            if (created.empty())
            {
                if (m_ErrorLabel)
                {
                    m_ErrorLabel->Text = "New Project: " + error;
                    m_ErrorLabel->Visible = true;
                }
                return;
            }
            OpenProjectFile(created);
        }).Primary().Tooltip("Makes the project and opens it in the editor");

        auto locationLabel = NoxUI::Label("Location").VAlign(NoxUI::UIAlignment::Center);
        auto nameLabel = NoxUI::Label("Name").VAlign(NoxUI::UIAlignment::Center);
        auto bottom = NoxUI::VStack(6.0f, {
            NoxUI::HStack(8.0f, { locationLabel, m_LocationInput, browseFolderBtn, nameLabel, m_NameInput, m_CreateButton }).FillWidth(),
            m_CreatesLabel,
            m_ErrorLabel
        })
        .Style("Panel")
        .Background(true)
        .Padding(12.0f)
        .FillWidth();
        bottom->HeightMode = NoxUI::UISizeMode::Auto;

        UpdateNewProjectPreview();
        return NoxUI::VStack(12.0f, {
            NoxUI::HStack(12.0f, { templatesCard, detailsCard }).Fill(),
            bottom
        }).Fill();
    }

    void ProjectManagerLayer::ShowPage(Page page)
    {
        m_Page = page;
        if (m_RecentNav)
            m_RecentNav->StyleVariant = page == Page::Recent ? "primary" : "";
        if (m_NewNav)
            m_NewNav->StyleVariant = page == Page::NewProject ? "primary" : "";
        if (!m_Content)
            return;
        m_Content->ClearChildren();
        m_ProjectList = nullptr;
        m_TemplateTiles = nullptr;
        m_TemplateDetails = nullptr;
        m_NameInput = nullptr;
        m_LocationInput = nullptr;
        m_CreatesLabel = nullptr;
        m_ErrorLabel = nullptr;
        m_CreateButton = nullptr;
        m_OpenErrorLabel = nullptr;
        m_Content->AddChild(page == Page::Recent ? BuildRecentPage() : BuildNewProjectPage());
    }

    void ProjectManagerLayer::BuildUI()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;

        auto title = NoxUI::Label("Nox Project Manager", 22.0f);
        auto version = MutedLabel(std::string("Nox ") + kEngineVersion + "  -  every game is its own project: its own folder, assets, scenes and C# scripts.");
        auto topBar = NoxUI::HStack(12.0f, {
            NoxUI::VStack(2.0f, { title, version }).FillWidth(),
            NoxUI::CheckBox("Open the last project when the editor starts", m_OpenLast, [this](bool v)
            {
                m_OpenLast = v;
                ProjectLibrary::SetOpenLastProjectAtStartup(v);
            }).VAlign(NoxUI::UIAlignment::Center)
        })
        .Style("TopBar")
        .Background(true)
        .Padding(16.0f, 12.0f)
        .FillWidth();
        topBar->HeightMode = NoxUI::UISizeMode::Auto;

        // Sidebar: the two pages, and a .nproj that is not listed.
        auto navigate = [this](Page page)
        {
            Application::Get().QueueAfterFrame([this, page, alive = m_Alive]()
            {
                if (*alive)
                    ShowPage(page);
            });
        };
        m_RecentNav = NoxUI::Button("Recent Projects", [navigate]() { navigate(Page::Recent); }).FillWidth();
        m_NewNav = NoxUI::Button("New Project", [navigate]() { navigate(Page::NewProject); }).FillWidth();
        auto openOther = NoxUI::Button("Open Other...", [this]()
        {
            Utility::OpenFileAsync("Nox Project\0nproj\0", [this, alive = m_Alive](std::string file)
            {
                if (*alive && !file.empty())
                    OpenProjectFile(file);
            });
        }).Tooltip("Opens a project (.nproj) that is not in the list").FillWidth();
        auto sidebar = NoxUI::VStack(8.0f, { m_RecentNav, m_NewNav, NoxUI::Separator(), openOther })
                           .Style("Panel")
                           .Background(true)
                           .Padding(10.0f);
        sidebar->WidthMode = NoxUI::UISizeMode::Fixed;
        sidebar->FixedSize.x = 200.0f;
        sidebar->HeightMode = NoxUI::UISizeMode::Fill;

        m_Content = NoxUI::VStack(0.0f, {}).Fill();
        ShowPage(m_Page);

        uiLayer->SetRoot(
            NoxUI::VStack(14.0f, {
                topBar,
                NoxUI::HStack(14.0f, { sidebar, m_Content }).Fill()
            })
            .Padding(16.0f)
            .Style("Background")
            .Background(true)
        );
    }
}
