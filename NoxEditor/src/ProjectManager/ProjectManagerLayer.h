#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "NoxCore/Core/Layer.h"
#include "NoxCore/Core/Ref.h"
#include "NoxCore/Renderer/Texture2D.h"
#include "ProjectManager/ProjectLibrary.h"
#include "ProjectManager/ProjectManagerView.h"

namespace Nox
{
    // The editor's first window when no project is given (Unreal's Project Browser, Godot's Project Manager). The window itself is
    // ProjectManagerView (widgets only); this layer is its data and actions: the recent projects and their pictures, the templates,
    // creating a project (ProjectLibrary) and opening one in the editor.
    class ProjectManagerLayer : public Layer
    {
    public:
        ProjectManagerLayer();
        ~ProjectManagerLayer() override;

        void OnUpdate(Timestep ts) override;

    private:
        struct Entry
        {
            std::filesystem::path File;
            std::string Name;
            std::string Modified;
            std::string Problem; // why this editor cannot open it (ProjectLibrary::CheckProjectCompatibility); empty: it can
            bool Exists = false;
            bool Sample = false;
            Ref<Texture2D> Thumbnail;
        };

        void RefreshEntries();
        void RefreshTemplates();
        void ShowProjects();
        void ShowTemplates();
        void OpenProjectFile(const std::filesystem::path& projectFile);
        void CreateProject(const ProjectManagerView::NewProjectForm& form);
        ProjectLibrary::NewProjectSettings Settings(const ProjectManagerView::NewProjectForm& form) const;
        Ref<Texture2D> TemplatePicture(const std::filesystem::path& picture);

        // Dialogs answer later (E7): their callbacks check this (false once the layer is gone).
        std::shared_ptr<bool> m_Alive = std::make_shared<bool>(true);
        std::vector<Entry> m_Projects;
        std::vector<ProjectLibrary::TemplateInfo> m_Templates;
        std::map<std::filesystem::path, Ref<Texture2D>> m_Pictures; // template pictures by path
        bool m_Opening = false;
        float m_DiskCheckTimer = 0.0f;
        std::unique_ptr<ProjectManagerView> m_View;
    };
}
