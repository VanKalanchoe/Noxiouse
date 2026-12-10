#pragma once

#include <memory>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "NoxCore/Core/Layer.h"
#include "NoxCore/Core/Ref.h"
#include "NoxCore/Renderer/Texture2D.h"
#include "ProjectManager/ProjectLibrary.h"

namespace NoxUI
{
    class UIButton;
    class UIElement;
    class UILabel;
    class UIScrollView;
    class UIStackBox;
    class UITextInput;
}

namespace Nox
{
    // The editor's first window when no project is given (Unreal's Project Browser, Godot's Project Manager): a sidebar with Recent
    // Projects and New Project; New Project shows the templates (the engine's and the user's own) with the chosen one's picture and
    // description, the few choices a project needs before it exists (World Units, Version Control), and its name and location.
    class ProjectManagerLayer : public Layer
    {
    public:
        ProjectManagerLayer();
        ~ProjectManagerLayer() override;

        void OnUpdate(Timestep ts) override;

    private:
        // Dialogs answer later (E7): their callbacks check this (false once the layer is gone).
        std::shared_ptr<bool> m_Alive = std::make_shared<bool>(true);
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
        enum class Page { Recent, NewProject };

        void RefreshEntries();
        void RefreshTemplates();
        void RebuildProjectList();
        void BuildUI();
        void ShowPage(Page page);
        Ref<NoxUI::UIElement> BuildRecentPage();
        Ref<NoxUI::UIElement> BuildNewProjectPage();
        void RebuildTemplateTiles();
        void RebuildTemplateDetails();
        void OpenProjectFile(const std::filesystem::path& projectFile);
        void UpdateNewProjectPreview();
        ProjectLibrary::NewProjectSettings CurrentSettings() const;
        Ref<Texture2D> TemplatePicture(const std::filesystem::path& picture);

        std::vector<Entry> m_Projects;
        std::vector<ProjectLibrary::TemplateInfo> m_Templates;
        std::map<std::filesystem::path, Ref<Texture2D>> m_Pictures; // template pictures by path
        bool m_Opening = false;
        Page m_Page = Page::Recent;

        std::string m_SearchFilter;
        std::string m_NewName = "MyGame";
        std::string m_NewLocation;
        int m_TemplateIndex = 0; // into m_Templates
        int m_UnitsIndex = 0;    // 0: cm (100), 1: m (1)
        int m_VersioningIndex = 0; // 0: Git, 1: Git LFS, 2: none
        bool m_OpenLast = false;

        Ref<NoxUI::UIStackBox> m_Content;
        Ref<NoxUI::UIButton> m_RecentNav;
        Ref<NoxUI::UIButton> m_NewNav;
        Ref<NoxUI::UIScrollView> m_ProjectList;
        Ref<NoxUI::UIElement> m_TemplateTiles;
        Ref<NoxUI::UIStackBox> m_TemplateDetails;
        Ref<NoxUI::UILabel> m_OpenErrorLabel;
        Ref<NoxUI::UITextInput> m_NameInput;
        Ref<NoxUI::UITextInput> m_LocationInput;
        Ref<NoxUI::UILabel> m_CreatesLabel;
        Ref<NoxUI::UILabel> m_ErrorLabel;
        Ref<NoxUI::UIButton> m_CreateButton;
    };
}
