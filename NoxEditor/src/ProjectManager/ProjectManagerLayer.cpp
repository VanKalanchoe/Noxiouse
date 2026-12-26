#include "ProjectManagerLayer.h"

#include "NoxCore/Scripting/ScriptEngine.h"

#include <algorithm>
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
#include "NoxCore/UI/Core/UILayer.h"
#include "NoxCore/Utils/Utils.h"

namespace Nox
{
    namespace
    {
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

        uint32_t PictureSlot(const Ref<Texture2D>& texture)
        {
            return texture ? texture->GetDescriptorIndexSlot() : ProjectManagerView::kNoPicture; // (~0u: not on the GPU yet, as kNoPicture)
        }
    }

    ProjectManagerLayer::ProjectManagerLayer() : Layer("ProjectManagerLayer")
    {
        if (auto win = Application::Get().getWindow(); win && win->getHandle())
            SDL_SetWindowTitle(win->getHandle(), (std::string("Nox Project Manager - ") + kEngineVersion).c_str());

        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer)
            return;

        ProjectManagerView::Callbacks callbacks;
        callbacks.Open = [this](const std::string& id) { OpenProjectFile(id); };
        callbacks.ShowInFolder = [](const std::string& id) { ShowInFolder(std::filesystem::path(id).parent_path()); };
        callbacks.Remove = [this](const std::string& id)
        {
            ProjectLibrary::ForgetRecentProject(id);
            if (m_View)
                m_View->ShowError("");
            RefreshEntries();
            ShowProjects();
        };
        callbacks.OpenOther = [this]()
        {
            Utility::OpenFileAsync("Nox Project\0nproj\0", [this, alive = m_Alive](std::string file)
            {
                if (*alive && !file.empty())
                    OpenProjectFile(file);
            });
        };
        callbacks.SetOpenLast = [](bool value) { ProjectLibrary::SetOpenLastProjectAtStartup(value); };
        callbacks.Validate = [this](const ProjectManagerView::NewProjectForm& form) { return ProjectLibrary::ValidateNewProject(Settings(form)); };
        callbacks.ProjectFile = [this](const ProjectManagerView::NewProjectForm& form)
        {
            const ProjectLibrary::NewProjectSettings settings = Settings(form);
            return (settings.Location / settings.Name / (settings.Name + ".nproj")).generic_string();
        };
        callbacks.Create = [this](const ProjectManagerView::NewProjectForm& form) { CreateProject(form); };
        // Where the project goes, in the same Explorer-style dialog as Import (a save dialog: the folder and the project's name at once --
        // the project is made in <folder>/<name>/; SDL's folder picker on Windows is the old tree view).
        callbacks.BrowseLocation = [this]()
        {
            const ProjectManagerView::NewProjectForm& form = m_View->GetForm();
            const std::string name = form.Name.empty() ? std::string("MyGame") : form.Name;
            const std::string start = form.Location.empty() ? std::string() : (std::filesystem::path(form.Location) / (name + ".nproj")).string();
            Utility::SaveFileAsync("Nox Project\0nproj\0", start, [this, alive = m_Alive](std::string chosen)
            {
                if (!*alive || chosen.empty() || !m_View)
                    return;
                const std::filesystem::path path(chosen);
                m_View->SetFormLocation(path.parent_path().generic_string(), path.stem().string());
            });
        };
        callbacks.DeleteTemplate = [this](int index)
        {
            if (index < 0 || index >= static_cast<int>(m_Templates.size()))
                return;
            std::string error;
            if (!ProjectLibrary::DeleteUserTemplate(m_Templates[index].Folder, error))
            {
                m_View->ShowDialogError(error);
                return;
            }
            m_View->GetForm().Template = 0;
            RefreshTemplates();
            ShowTemplates();
        };
        callbacks.Defer = [](std::function<void()> action) { Application::Get().QueueAfterFrame(std::move(action)); };

        m_View = std::make_unique<ProjectManagerView>(uiLayer->GetContext(), std::move(callbacks), kEngineVersion,
                                                      ProjectLibrary::GetOpenLastProjectAtStartup());
        m_View->GetForm().Location = ProjectLibrary::GetDefaultProjectLocation().generic_string();

        RefreshEntries();
        RefreshTemplates();
        ShowProjects();
        ShowTemplates();
        uiLayer->SetRoot(m_View->GetRoot());

        // No project yet: straight to New Project (Unreal's browser opens on its templates when nothing was opened before).
        if (m_Projects.empty())
            Application::Get().QueueAfterFrame([this, alive = m_Alive]()
            {
                if (*alive && m_View)
                    m_View->OpenNewProjectDialog();
            });
    }

    ProjectManagerLayer::~ProjectManagerLayer()
    {
        *m_Alive = false;
        // The program ending here (not a project opening): the .NET runtime an editor before it kept (File > Project Manager) ends.
        if (!m_Opening)
            ScriptEngine::Shutdown();
        m_View.reset();
        for (Entry& entry : m_Projects)
            if (entry.Thumbnail)
                Renderer::DeferAssetRelease(entry.Thumbnail);
        for (auto& [path, picture] : m_Pictures)
            if (picture)
                Renderer::DeferAssetRelease(picture);
    }

    void ProjectManagerLayer::OnUpdate(Timestep ts)
    {
        if (m_Opening || !m_View)
            return;

        // Live-detect projects moved or deleted on disk while Project Manager is open so their cards
        // immediately gray out as "Not found on disk" without waiting for a click.
        m_DiskCheckTimer += ts.GetSeconds();
        if (m_DiskCheckTimer < 1.0f)
            return;
        m_DiskCheckTimer = 0.0f;

        bool changed = false;
        std::error_code error;
        for (const Entry& entry : m_Projects)
        {
            const bool existsNow = std::filesystem::exists(entry.File, error);
            if (existsNow != entry.Exists)
            {
                changed = true;
                break;
            }
        }
        if (changed)
        {
            RefreshEntries();
            ShowProjects();
        }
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
        if (m_Opening || projectFile.empty() || !m_View)
            return;

        std::error_code error;
        if (!std::filesystem::exists(projectFile, error))
        {
            m_View->ShowError("The project file " + projectFile.generic_string() + " does not exist (moved or deleted?).");
            return;
        }
        if (const std::string problem = ProjectLibrary::CheckProjectCompatibility(projectFile); !problem.empty())
        {
            m_View->ShowError(problem);
            return;
        }
        m_View->ShowError({});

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
    }

    void ProjectManagerLayer::ShowProjects()
    {
        std::vector<ProjectManagerView::ProjectCard> cards;
        cards.reserve(m_Projects.size());
        for (const Entry& entry : m_Projects)
        {
            ProjectManagerView::ProjectCard card;
            card.Id = entry.File.generic_string();
            card.Name = entry.Name;
            card.Folder = entry.File.parent_path().generic_string();
            card.Edited = entry.Modified;
            card.Problem = entry.Problem;
            card.Exists = entry.Exists;
            card.Sample = entry.Sample;
            card.Picture = PictureSlot(entry.Thumbnail);
            cards.push_back(std::move(card));
        }
        m_View->SetProjects(std::move(cards));
    }

    void ProjectManagerLayer::ShowTemplates()
    {
        std::vector<ProjectManagerView::TemplateCard> cards;
        cards.reserve(m_Templates.size());
        for (const ProjectLibrary::TemplateInfo& info : m_Templates)
        {
            ProjectManagerView::TemplateCard card;
            card.Name = info.Name;
            card.Summary = info.Summary;
            card.Description = info.Description;
            card.User = info.Kind == ProjectLibrary::ProjectTemplate::User;
            if (card.User)
            {
                if (!info.EngineVersion.empty())
                    card.Note = "Saved with Nox " + info.EngineVersion + " from the project " + info.SourceName + ".";
                card.FixedUnits = info.WorldUnitsPerMeter == 100.0f ? "Centimeters" : info.WorldUnitsPerMeter == 1.0f ? "Meters" : "Custom";
            }
            else if (info.Kind == ProjectLibrary::ProjectTemplate::TwoD)
                card.FixedUnits = "Pixels, 16 a meter";
            card.Picture = PictureSlot(TemplatePicture(info.Picture));
            cards.push_back(std::move(card));
        }
        m_View->SetTemplates(std::move(cards));
    }

    ProjectLibrary::NewProjectSettings ProjectManagerLayer::Settings(const ProjectManagerView::NewProjectForm& form) const
    {
        ProjectLibrary::NewProjectSettings settings;
        if (form.Template >= 0 && form.Template < static_cast<int>(m_Templates.size()))
            settings.Template = m_Templates[form.Template];
        settings.Name = form.Name;
        settings.Location = form.Location;
        settings.WorldUnitsPerMeter = settings.Template.Kind == ProjectLibrary::ProjectTemplate::User || settings.Template.Kind == ProjectLibrary::ProjectTemplate::TwoD
                                    ? settings.Template.WorldUnitsPerMeter
                                    : (form.Units == 0 ? 100.0f : 1.0f);
        settings.Versioning = form.Versioning == 0 ? ProjectLibrary::VersionControl::Git
                            : form.Versioning == 1 ? ProjectLibrary::VersionControl::GitLfs
                            : ProjectLibrary::VersionControl::None;
        return settings;
    }

    void ProjectManagerLayer::CreateProject(const ProjectManagerView::NewProjectForm& form)
    {
        std::string error;
        const std::filesystem::path created = ProjectLibrary::CreateProject(Settings(form), error);
        if (created.empty())
        {
            // The dialog closed with the click: open it again with what went wrong (what was typed is kept).
            m_View->OpenNewProjectDialog();
            m_View->ShowDialogError("New Project: " + error);
            return;
        }
        OpenProjectFile(created);
    }
}
