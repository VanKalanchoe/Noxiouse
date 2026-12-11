#pragma once

#include <cstdint>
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
    // The editor's first window when no project is given (Unreal's Project Browser, Godot's Project Manager). A sidebar (Projects,
    // New Project, Open Project...) and two pages:
    // - Projects: the recent projects as cards with their thumbnails; a click selects one, a double-click opens it; the bar at the
    //   bottom shows the selected one with Show in Folder, Remove from List and Open.
    // - New Project: the templates (the engine's and the user's own) as cards; the chosen one's picture and description with the two
    //   choices a project needs before it exists (World Units, Version Control); the bar at the bottom names the project, picks its
    //   folder and creates it.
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
        void BuildUI();
        void ShowPage(Page page);
        void Navigate(Page page);

        Ref<NoxUI::UIElement> BuildRecentPage();
        void RebuildProjectList();
        void SelectProject(const std::filesystem::path& file);
        void UpdateSelectionBar();
        const Entry* FindEntry(const std::filesystem::path& file) const;

        Ref<NoxUI::UIElement> BuildNewProjectPage();
        void RebuildTemplateTiles();
        void RebuildTemplateDetails();
        void UpdateNewProjectPreview();
        void UpdateChoiceNotes();
        void CreateProject();
        ProjectLibrary::NewProjectSettings CurrentSettings() const;

        void OpenProjectFile(const std::filesystem::path& projectFile);
        Ref<Texture2D> TemplatePicture(const std::filesystem::path& picture);

        std::vector<Entry> m_Projects;
        std::vector<ProjectLibrary::TemplateInfo> m_Templates;
        std::map<std::filesystem::path, Ref<Texture2D>> m_Pictures; // template pictures by path
        bool m_Opening = false;
        Page m_Page = Page::Recent;

        std::string m_SearchFilter;
        std::string m_NewName = "MyGame";
        std::string m_NewLocation;
        int m_TemplateIndex = 0;   // into m_Templates
        int m_UnitsIndex = 0;      // 0: cm (100), 1: m (1)
        int m_VersioningIndex = 0; // 0: Git, 1: Git LFS, 2: none
        bool m_OpenLast = false;

        // The selected project card, and the last click on a card (a second click on the same one soon after opens it).
        std::filesystem::path m_SelectedProject;
        std::filesystem::path m_LastClickedProject;
        uint64_t m_LastClickTicks = 0;

        Ref<NoxUI::UIStackBox> m_Content;
        Ref<NoxUI::UIStackBox> m_RecentNav;
        Ref<NoxUI::UIStackBox> m_NewNav;
        Ref<NoxUI::UILabel> m_ProjectCount;

        // Projects page
        Ref<NoxUI::UIScrollView> m_ProjectList;
        std::vector<std::pair<std::filesystem::path, NoxUI::UIElement*>> m_ProjectCards;
        Ref<NoxUI::UILabel> m_OpenErrorLabel;
        Ref<NoxUI::UILabel> m_SelectedName;
        Ref<NoxUI::UILabel> m_SelectedPath;
        Ref<NoxUI::UIButton> m_OpenButton;
        Ref<NoxUI::UIButton> m_ShowFolderButton;
        Ref<NoxUI::UIButton> m_RemoveButton;

        // New Project page
        Ref<NoxUI::UIElement> m_TemplateTiles;
        std::vector<NoxUI::UIElement*> m_TemplateTileElements;
        Ref<NoxUI::UIStackBox> m_TemplateDetails;
        Ref<NoxUI::UILabel> m_UnitsNote;
        Ref<NoxUI::UILabel> m_VersioningNote;
        Ref<NoxUI::UITextInput> m_NameInput;
        Ref<NoxUI::UITextInput> m_LocationInput;
        Ref<NoxUI::UILabel> m_CreatesLabel;
        Ref<NoxUI::UILabel> m_ErrorLabel;
        Ref<NoxUI::UIButton> m_CreateButton;
    };
}
