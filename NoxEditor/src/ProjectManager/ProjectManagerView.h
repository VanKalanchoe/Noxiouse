#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <NoxUI/Core/UIRef.h>

namespace NoxUI
{
    class UIButton;
    class UIContext;
    class UIElement;
    class UILabel;
    class UIScrollView;
    class UIStackBox;
    class UITextInput;
}

namespace Nox
{
    // The Project Manager's window as NoxUI widgets only -- no engine, no files: ProjectManagerLayer gives it the data (the projects,
    // the templates, pictures as texture slots) and does what its callbacks ask. Kept apart so it can be drawn without the engine
    // (a picture of it, made by a test program) and so the window's look and its file side change separately.
    //
    // One screen: the projects as cards (a click opens one, right-click or "..." for Show in Folder / Remove from List), with search,
    // Open... and New Project. New Project is a dialog over it: the templates on the left, the chosen one with its name, folder and
    // the two defaults on the right, Create Project at the bottom right -- everything in one place, like Godot's and Unity Hub's.
    class ProjectManagerView
    {
    public:
        static constexpr uint32_t kNoPicture = ~0u;

        struct ProjectCard
        {
            std::string Id;      // the .nproj (what the callbacks get back)
            std::string Name;
            std::string Folder;  // shown under the name
            std::string Edited;  // "2 days ago"; empty: not known
            std::string Problem; // why it cannot be opened (made by a newer Nox); empty: it can
            bool Exists = true;
            bool Sample = false;
            uint32_t Picture = kNoPicture; // texture slot of its picture (16:9)
        };

        struct TemplateCard
        {
            std::string Name;
            std::string Summary;
            std::string Description;
            std::string Note;       // a line under the description (a user template: saved with which Nox, from which project)
            std::string FixedUnits; // a user template's own world units ("Centimeters"); empty: chosen in the dialog
            bool User = false;
            uint32_t Picture = kNoPicture;
        };

        // What the New Project dialog holds.
        struct NewProjectForm
        {
            int Template = 0;
            std::string Name = "MyGame";
            std::string Location;
            int Units = 0;      // 0: centimeters, 1: meters
            int Versioning = 0; // 0: Git, 1: Git LFS, 2: none
        };

        struct Callbacks
        {
            std::function<void(const std::string& id)> Open;
            std::function<void(const std::string& id)> ShowInFolder;
            std::function<void(const std::string& id)> Remove;
            std::function<void()> OpenOther;
            std::function<void(bool)> SetOpenLast;
            // The problem with the form ("" when it can be created) and the project file it would make.
            std::function<std::string(const NewProjectForm&)> Validate;
            std::function<std::string(const NewProjectForm&)> ProjectFile;
            std::function<void(const NewProjectForm&)> Create;
            std::function<void()> BrowseLocation; // answers later with SetFormLocation
            std::function<void(int templateIndex)> DeleteTemplate;
            // Runs a change after this frame (a widget must not rebuild the list it sits in from its own click).
            std::function<void(std::function<void()>)> Defer;
        };

        ProjectManagerView(NoxUI::UIContext& context, Callbacks callbacks, std::string version, bool openLast);
        ~ProjectManagerView();

        // The window's root (UIContext::SetRoot).
        NoxUI::Ref<NoxUI::UIElement> GetRoot() const;

        void SetProjects(std::vector<ProjectCard> projects);
        void SetTemplates(std::vector<TemplateCard> templates);
        void ShowError(const std::string& text); // over the projects; empty hides it

        void OpenNewProjectDialog();
        bool IsNewProjectDialogOpen() const;
        NewProjectForm& GetForm() { return m_Form; }
        void SetFormLocation(const std::string& location, const std::string& name);
        void ShowDialogError(const std::string& text); // in the dialog (a create that failed)

    private:
        void BuildRoot();
        void RebuildProjects();
        void ShowProjectMenu(const ProjectCard& project, float x, float y);
        void RebuildTemplateList();
        void RebuildTemplatePreview();
        void UpdateDialog();
        void Defer(std::function<void()> action);

        NoxUI::UIContext& m_Context;
        Callbacks m_Callbacks;
        std::string m_Version;
        bool m_OpenLast = false;
        std::shared_ptr<bool> m_Alive = std::make_shared<bool>(true);

        std::vector<ProjectCard> m_Projects;
        std::vector<TemplateCard> m_Templates;
        std::string m_Search;
        NewProjectForm m_Form;
        std::string m_DialogError;
        float m_CardWidth = 272.0f;  // the project cards' width (fits the window: see BuildRoot)
        float m_LayoutWidth = 0.0f;  // the list's width it was worked out for

        NoxUI::Ref<NoxUI::UIStackBox> m_Root;
        NoxUI::Ref<NoxUI::UILabel> m_CountLabel;
        NoxUI::UIElement* m_SearchBar = nullptr;
        NoxUI::Ref<NoxUI::UILabel> m_ErrorLabel;
        NoxUI::Ref<NoxUI::UIScrollView> m_ProjectScroll;

        // The New Project dialog (while it is open)
        NoxUI::Ref<NoxUI::UIElement> m_Dialog;
        NoxUI::Ref<NoxUI::UIStackBox> m_TemplateList;
        std::vector<NoxUI::UIElement*> m_TemplateRows;
        NoxUI::Ref<NoxUI::UIStackBox> m_TemplatePreview;
        NoxUI::Ref<NoxUI::UIStackBox> m_UnitsField;
        NoxUI::Ref<NoxUI::UILabel> m_UnitsNote;
        NoxUI::Ref<NoxUI::UILabel> m_VersioningNote;
        NoxUI::Ref<NoxUI::UITextInput> m_NameInput;
        NoxUI::Ref<NoxUI::UITextInput> m_LocationInput;
        NoxUI::Ref<NoxUI::UILabel> m_CreatesLabel;
        NoxUI::Ref<NoxUI::UILabel> m_DialogErrorLabel;
    };
}
