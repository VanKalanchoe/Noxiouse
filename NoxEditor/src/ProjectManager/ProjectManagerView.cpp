#include "ProjectManagerView.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIBadge.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UIModal.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include <NoxUI/Widgets/UISegmentedControl.h>
#include <NoxUI/Widgets/UITextInput.h>

namespace Nox
{
    namespace
    {
        using NoxUI::UIAlignment;
        using NoxUI::UISizeMode;

        constexpr uint32_t kMaxCardColumns = 64; // (a cap only: the theme's PMGrid min_column_width decides how many fit)

        std::string ToLower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        // A label whose colour, size and font are its theme class's (the Project Manager's sizes all live in the theme).
        NoxUI::Ref<NoxUI::UILabel> ClassLabel(const std::string& text, const char* styleClass, const char* variant = "")
        {
            auto label = NoxUI::MakeUI<NoxUI::UILabel>(text);
            label->StyleClass = styleClass;
            label->StyleVariant = variant;
            return label;
        }

        // A stack whose gap (and, with `padded`, padding) come from its theme class.
        NoxUI::Ref<NoxUI::UIStackBox> ClassStack(NoxUI::UIOrientation orientation, const char* styleClass, bool padded = false)
        {
            auto box = NoxUI::MakeUI<NoxUI::UIStackBox>(orientation, 0.0f);
            box->StyleClass = styleClass;
            box->PaddingFromStyle = padded;
            return box;
        }

        // `content` centred on both axes in a box of the theme class (its size, fill and corners).
        NoxUI::Ref<NoxUI::UIStackBox> CentredIn(const char* styleClass, const char* variant, const NoxUI::Ref<NoxUI::UIElement>& content)
        {
            auto box = ClassStack(NoxUI::UIOrientation::Vertical, styleClass);
            box->StyleVariant = variant;
            box->DrawBackground = true;
            content->HAlign = UIAlignment::Center;
            content->WidthMode = UISizeMode::Auto;
            // (spacers above and below: a stack puts its children from the top)
            box->AddChild(NoxUI::Spacer());
            box->AddChild(content);
            box->AddChild(NoxUI::Spacer());
            return box;
        }

        // The engine's mark: an "N" on a white square (theme classes PMLogo / PMLogoLetter; "large" on the empty list).
        NoxUI::Ref<NoxUI::UIElement> LogoMark(const char* variant = "")
        {
            auto mark = CentredIn("PMLogo", variant, ClassLabel("N", "PMLogoLetter", variant));
            mark->VAlign = UIAlignment::Center;
            return mark;
        }

        // A project's picture at the top of its card, or its first letter on a tile of the same size (theme class ProjectPicture:
        // its height, fill and the card's top corners).
        NoxUI::Ref<NoxUI::UIElement> CardPicture(uint32_t slot, const std::string& name)
        {
            if (slot != ProjectManagerView::kNoPicture)
            {
                auto image = NoxUI::MakeUI<NoxUI::UIImage>(slot);
                image->StyleClass = "ProjectPicture";
                image->CornerRadiusFromStyle = true;
                image->Stretch = NoxUI::UIImageStretch::UniformToFill;
                image->WidthMode = UISizeMode::Fill;
                return image;
            }
            const std::string initial(1, name.empty() ? '?' : static_cast<char>(std::toupper(static_cast<unsigned char>(name.front()))));
            auto tile = CentredIn("ProjectPicture", "", ClassLabel(initial, "ProjectPictureLetter"));
            tile->WidthMode = UISizeMode::Fill;
            return tile;
        }

        // A template's picture, or its first letter on a tile, at the size of its theme class (NPTemplatePicture, NPPreviewPicture:
        // width, height, corners); `letterVariant` the letter's size (NPPictureLetter, "large" on the big preview).
        NoxUI::Ref<NoxUI::UIElement> TemplatePicture(uint32_t slot, const std::string& name, const char* styleClass, const char* letterVariant)
        {
            if (slot != ProjectManagerView::kNoPicture)
            {
                auto image = NoxUI::MakeUI<NoxUI::UIImage>(slot);
                image->StyleClass = styleClass;
                image->CornerRadiusFromStyle = true;
                image->Stretch = NoxUI::UIImageStretch::UniformToFill;
                image->VAlign = UIAlignment::Center;
                return image;
            }
            const std::string initial(1, name.empty() ? '?' : static_cast<char>(std::toupper(static_cast<unsigned char>(name.front()))));
            auto tile = CentredIn(styleClass, "", ClassLabel(initial, "NPPictureLetter", letterVariant));
            tile->VAlign = UIAlignment::Center;
            return tile;
        }

        // A left click released over the element calls `onLeft`, a right click `onRight` with where it was.
        void MakeClickable(NoxUI::UIElement* element, std::function<void()> onLeft, std::function<void(float, float)> onRight = {})
        {
            element->HitTestMode = NoxUI::UIHitTestMode::Self;
            element->Focusable = true;
            element->OnMouseUp = [element, onLeft = std::move(onLeft), onRight = std::move(onRight)](const NoxUI::UIPointerEvent& e)
            {
                if (!element->GetBounds().Contains(e.Position))
                    return false;
                if (e.Button == 1 && onLeft)
                {
                    onLeft();
                    return true;
                }
                if (e.Button == 3 && onRight)
                {
                    onRight(e.Position.x, e.Position.y);
                    return true;
                }
                return false;
            };
        }

        // A row of the New Project form (NPFormRow): the name on the left (NPFormLabel: its width; "top" for a field with a note
        // under it, the label at its control's middle), the field filling the rest.
        NoxUI::Ref<NoxUI::UIElement> FormRow(const std::string& label, const NoxUI::Ref<NoxUI::UIElement>& field, bool topAligned = false)
        {
            auto name = ClassLabel(label, "NPFormLabel", topAligned ? "top" : "");
            name->PaddingFromStyle = true;
            name->VAlign = topAligned ? UIAlignment::Start : UIAlignment::Center;
            field->WidthMode = UISizeMode::Fill;
            auto row = ClassStack(NoxUI::UIOrientation::Horizontal, "NPFormRow");
            row->WidthMode = UISizeMode::Fill;
            row->HeightMode = UISizeMode::Auto;
            row->AddChild(name);
            row->AddChild(field);
            return row;
        }

        // A note under a field, wrapped (NPNote).
        NoxUI::Ref<NoxUI::UILabel> Note(const std::string& text = {})
        {
            auto label = ClassLabel(text, "NPNote");
            label->WordWrap = true;
            label->WidthMode = UISizeMode::Fill;
            return label;
        }

        NoxUI::Ref<NoxUI::UIElement> Pill(const std::string& text)
        {
            auto pill = NoxUI::MakeUI<NoxUI::UIBadge>(text);
            pill->StyleClass = "Pill";
            pill->VAlign = UIAlignment::Center;
            return pill;
        }

        const char* kUnitsNotes[] = {
            "1 unit = 1 cm, like Unreal. Imported models are scaled to it; it cannot change later without re-placing what is built.",
            "1 unit = 1 m, like Godot and Unity. Imported models are scaled to it; it cannot change later without re-placing what is built."
        };
        const char* kVersioningNotes[] = {
            "Writes a .gitignore and a .gitattributes. Run git init in the project folder yourself.",
            "Like Git, and stores pictures, models, sounds and cooked assets with Git LFS (git lfs install once per computer).",
            "No version control files."
        };
    }

    ProjectManagerView::ProjectManagerView(NoxUI::UIContext& context, Callbacks callbacks, std::string version, bool openLast)
        : m_Context(context), m_Callbacks(std::move(callbacks)), m_Version(std::move(version)), m_OpenLast(openLast)
    {
        BuildRoot();
    }

    ProjectManagerView::~ProjectManagerView()
    {
        *m_Alive = false;
        if (IsNewProjectDialogOpen())
            m_Context.ClearOverlay();
    }

    NoxUI::Ref<NoxUI::UIElement> ProjectManagerView::GetRoot() const
    {
        return m_Root;
    }

    void ProjectManagerView::Defer(std::function<void()> action)
    {
        auto guarded = [alive = m_Alive, action = std::move(action)]()
        {
            if (*alive)
                action();
        };
        if (m_Callbacks.Defer)
            m_Callbacks.Defer(std::move(guarded));
        else
            guarded();
    }

    // ---- The projects --------------------------------------------------------------------------------------------------------------

    void ProjectManagerView::BuildRoot()
    {
        // Top bar (theme PMTopBar): the engine's mark and name; the start-up choice and the version at the right; a line under it.
        auto brandText = ClassStack(NoxUI::UIOrientation::Vertical, "PMBrandText");
        brandText->AddChild(ClassLabel("Nox", "PMBrandName"));
        brandText->AddChild(ClassLabel("Project Manager", "PMBrandSub"));
        brandText->VAlign = UIAlignment::Center;
        auto brand = ClassStack(NoxUI::UIOrientation::Horizontal, "PMBrand");
        brand->AddChild(LogoMark());
        brand->AddChild(brandText);
        brand->VAlign = UIAlignment::Center;
        auto openLast = NoxUI::CheckBox("Reopen last project", m_OpenLast, [this](bool value)
        {
            m_OpenLast = value;
            if (m_Callbacks.SetOpenLast)
                m_Callbacks.SetOpenLast(value);
        }).Tooltip("Open the last project when the editor starts, without this window\n(the editor's File > Project Manager shows it again)")
          .VAlign(UIAlignment::Center);
        auto version = ClassLabel(m_Version, "PMVersion");
        version->VAlign = UIAlignment::Center;
        auto topBar = ClassStack(NoxUI::UIOrientation::Horizontal, "PMTopBar", true);
        topBar->DrawBackground = true;
        topBar->WidthMode = UISizeMode::Fill;
        topBar->AddChild(brand);
        topBar->AddChild(NoxUI::Spacer());
        topBar->AddChild(openLast);
        topBar->AddChild(version);
        auto topBarEdge = NoxUI::MakeUI<NoxUI::UIElement>();
        topBarEdge->StyleClass = "PMTopBarEdge";
        topBarEdge->DrawBackground = true;
        topBarEdge->WidthMode = UISizeMode::Fill;

        // Header (PMHeader): the title and how many at the left; Search, Open and New Project at the right (PMActions), ending on
        // the grid's right edge, under the title in a narrow window.
        auto title = ClassStack(NoxUI::UIOrientation::Vertical, "PMTitleBlock");
        title->AddChild(ClassLabel("Projects", "PMTitle"));
        m_CountLabel = ClassLabel({}, "PMCount");
        title->AddChild(m_CountLabel);
        title->VAlign = UIAlignment::End;
        auto search = NoxUI::MakeUI<NoxUI::UISearchBar>("Search projects");
        search->WidthMode = UISizeMode::Fill;
        search->VAlign = UIAlignment::Center;
        search->OnSearchChanged = [this](const std::string& query)
        {
            m_Search = query;
            RebuildProjects();
        };
        auto openOther = NoxUI::Button("Open", [this]()
        {
            if (m_Callbacks.OpenOther)
                m_Callbacks.OpenOther();
        }).Tooltip("Open a project (.nproj) that is not in the list").VAlign(UIAlignment::Center);
        auto newProject = NoxUI::Button("New Project", [this]() { OpenNewProjectDialog(); })
                              .Tooltip("Make a project from a template")
                              .VAlign(UIAlignment::Center);
        auto actions = ClassStack(NoxUI::UIOrientation::Horizontal, "PMActions");
        actions->WidthMode = UISizeMode::Fill;
        actions->FlexWeight = 1000.0f; // (takes the header's free room first, up to its max_width; the spacer before it the rest)
        actions->VAlign = UIAlignment::End;
        actions->AddChild(search);
        actions->AddChild(openOther);
        actions->AddChild(newProject);
        auto header = ClassStack(NoxUI::UIOrientation::Horizontal, "PMHeader");
        header->WidthMode = UISizeMode::Fill;
        header->AddChild(title);
        header->AddChild(NoxUI::Spacer());
        header->AddChild(actions);
        m_Actions = actions.get();

        m_ErrorLabel = ClassLabel({}, "PMError");
        m_ErrorLabel->WordWrap = true;
        m_ErrorLabel->WidthMode = UISizeMode::Fill;
        m_ErrorLabel->Visible = false;

        // The page (PMPage): the window's width less the theme's margins, in a scroll view as wide as the window (its scroll bar
        // at the window's edge); the grid adds columns as the window grows. The projects go into m_ProjectArea.
        m_ProjectArea = NoxUI::VStack(0.0f, {}).FillWidth();
        m_ProjectArea->HeightMode = UISizeMode::Auto;
        auto page = ClassStack(NoxUI::UIOrientation::Vertical, "PMPage", true);
        page->WidthMode = UISizeMode::Fill;
        page->HeightMode = UISizeMode::Auto;
        page->AddChild(header);
        page->AddChild(m_ErrorLabel);
        page->AddChild(m_ProjectArea);
        m_ProjectScroll = NoxUI::Scroll({ page }, 0.0f);
        m_ProjectScroll->WidthMode = UISizeMode::Fill;
        m_ProjectScroll->HeightMode = UISizeMode::Fill;

        m_Root = NoxUI::VStack(0.0f, { topBar, topBarEdge, m_ProjectScroll }).Fill().Style("Background").Background(true);
        RebuildProjects();
    }

    void ProjectManagerView::SetProjects(std::vector<ProjectCard> projects)
    {
        m_Projects = std::move(projects);
        RebuildProjects();
    }

    void ProjectManagerView::ShowError(const std::string& text)
    {
        if (!m_ErrorLabel)
            return;
        m_ErrorLabel->Text = text;
        m_ErrorLabel->Visible = !text.empty();
    }

    void ProjectManagerView::RebuildProjects()
    {
        if (!m_ProjectArea)
            return;
        m_ProjectArea->ClearChildren();
        if (m_Actions)
            m_Actions->Visible = !m_Projects.empty(); // (no projects: the empty list's own Open and New Project)
        if (m_CountLabel)
            m_CountLabel->Text = m_Projects.empty() ? std::string("Make your first project from a template")
                               : std::to_string(m_Projects.size()) + (m_Projects.size() == 1 ? " project" : " projects");

        if (m_Projects.empty())
        {
            // No projects yet (PMEmpty): the big mark, a title, one line and the two buttons, centred.
            auto empty = ClassStack(NoxUI::UIOrientation::Vertical, "PMEmpty", true);
            empty->HAlign = UIAlignment::Center;
            empty->HeightMode = UISizeMode::Auto;
            auto centred = [](NoxUI::Ref<NoxUI::UIElement> element)
            {
                element->HAlign = UIAlignment::Center;
                return element;
            };
            empty->AddChild(centred(LogoMark("large")));
            empty->AddChild(centred(ClassLabel("No projects yet", "PMEmptyTitle")));
            empty->AddChild(centred(ClassLabel("Pick a template, give it a name and the editor opens it. Or open a .nproj that is somewhere on disk.",
                                               "PMEmptyHint")));
            auto buttons = ClassStack(NoxUI::UIOrientation::Horizontal, "PMEmptyButtons");
            buttons->AddChild(NoxUI::Button("Open", [this]() { if (m_Callbacks.OpenOther) m_Callbacks.OpenOther(); }));
            buttons->AddChild(NoxUI::Button("New Project", [this]() { OpenNewProjectDialog(); }));
            empty->AddChild(centred(buttons));
            m_ProjectArea->AddChild(empty);
            return;
        }

        // The cards (PMGrid): as many columns as fit, each at least the theme's min_column_width, stretched to fill the row.
        const std::string needle = ToLower(m_Search);
        auto grid = NoxUI::MakeUI<NoxUI::UIGridBox>(kMaxCardColumns, 0.0f, 0.0f);
        grid->StyleClass = "PMGrid";
        grid->WidthMode = UISizeMode::Fill;
        grid->HeightMode = UISizeMode::Auto;
        grid->ClipChildren = false;
        const float unavailableOpacity = m_Context.GetTheme()
            ? m_Context.GetTheme()->Resolve("ProjectCard", "", NoxUI::UIState::Normal).Metric("unavailable_opacity", 1.0f) : 1.0f;
        int shown = 0;
        for (const ProjectCard& project : m_Projects)
        {
            if (!needle.empty() && ToLower(project.Name).find(needle) == std::string::npos &&
                ToLower(project.Folder).find(needle) == std::string::npos)
                continue;
            ++shown;

            const bool canOpen = project.Exists && project.Problem.empty();
            auto name = ClassLabel(project.Name, "ProjectName");
            name->WidthMode = UISizeMode::Fill;
            name->VAlign = UIAlignment::Center;
            auto more = NoxUI::Button("...", {}).Tooltip("Show in Folder, Remove from List").VAlign(UIAlignment::Center);
            more->StyleClass = "ProjectMore";
            more->IconReplacesText = true;
            NoxUI::UIButton* moreRaw = more.Get().get();
            more->OnClick = [this, moreRaw, project]()
            {
                const NoxUI::UIRect& b = moreRaw->GetBounds();
                ShowProjectMenu(project, b.Min.x, b.Max.y + 4.0f);
            };
            auto nameRow = ClassStack(NoxUI::UIOrientation::Horizontal, "ProjectNameRow");
            nameRow->WidthMode = UISizeMode::Fill;
            nameRow->AddChild(name);
            if (project.Sample)
                nameRow->AddChild(Pill("Sample"));
            nameRow->AddChild(more);

            auto folder = ClassLabel(project.Folder, "ProjectPath");
            folder->WidthMode = UISizeMode::Fill;
            NoxUI::Ref<NoxUI::UILabel> status;
            if (!project.Exists)
                status = ClassLabel("Not found on disk", "ProjectEdited", "danger");
            else if (!project.Problem.empty())
                status = ClassLabel("Made with a newer Nox", "ProjectEdited", "warning");
            else
                status = ClassLabel(project.Edited.empty() ? std::string() : "Edited " + project.Edited, "ProjectEdited");
            status->WidthMode = UISizeMode::Fill;

            auto info = ClassStack(NoxUI::UIOrientation::Vertical, "ProjectInfo", true);
            info->WidthMode = UISizeMode::Fill;
            info->HeightMode = UISizeMode::Auto;
            info->AddChild(nameRow);
            info->AddChild(folder);
            info->AddChild(status);

            auto card = ClassStack(NoxUI::UIOrientation::Vertical, "ProjectCard");
            card->DrawBackground = true;
            card->WidthMode = UISizeMode::Fill;
            card->HeightMode = UISizeMode::Auto;
            card->Opacity = canOpen ? 1.0f : unavailableOpacity;
            // The folder is on the card (as Godot's project list shows it); a tooltip only says why a project cannot be opened.
            card->Tooltip = canOpen ? std::string() : (project.Exists ? project.Problem : project.Id + "\nThe project file is gone (moved or deleted?)");
            card->AddChild(CardPicture(project.Picture, project.Name));
            card->AddChild(info);
            MakeClickable(card.get(),
                [this, id = project.Id]() { if (m_Callbacks.Open) m_Callbacks.Open(id); },
                [this, project](float x, float y) { ShowProjectMenu(project, x, y); });
            grid->AddChild(card);
        }

        if (shown == 0)
            m_ProjectArea->AddChild(ClassLabel("No project matches \"" + m_Search + "\".", "PMEmptyHint"));
        else
            m_ProjectArea->AddChild(grid);
    }

    void ProjectManagerView::ShowProjectMenu(const ProjectCard& project, float x, float y)
    {
        const std::string id = project.Id;
        std::vector<NoxUI::UIMenuItem> items;
        NoxUI::UIMenuItem open;
        open.Label = "Open";
        open.Enabled = project.Exists && project.Problem.empty();
        open.OnTrigger = [this, id]() { if (m_Callbacks.Open) m_Callbacks.Open(id); };
        items.push_back(open);
        NoxUI::UIMenuItem folder;
        folder.Label = "Show in Folder";
        folder.Enabled = project.Exists;
        folder.OnTrigger = [this, id]() { if (m_Callbacks.ShowInFolder) m_Callbacks.ShowInFolder(id); };
        items.push_back(folder);
        NoxUI::UIMenuItem separator;
        separator.IsSeparator = true;
        items.push_back(separator);
        NoxUI::UIMenuItem remove;
        remove.Label = "Remove from List";
        remove.Enabled = !project.Sample;
        remove.Tooltip = project.Sample ? "The sample project is always listed" : "Takes it off this list only: nothing is deleted";
        remove.OnTrigger = [this, id]() { Defer([this, id]() { if (m_Callbacks.Remove) m_Callbacks.Remove(id); }); };
        items.push_back(remove);
        NoxUI::UIMenuPopup::ShowContextMenu(m_Context, { x, y }, std::move(items));
    }

    // ---- New Project ---------------------------------------------------------------------------------------------------------------

    void ProjectManagerView::SetTemplates(std::vector<TemplateCard> templates)
    {
        m_Templates = std::move(templates);
        m_Form.Template = m_Templates.empty() ? 0 : std::clamp(m_Form.Template, 0, static_cast<int>(m_Templates.size()) - 1);
        if (IsNewProjectDialogOpen())
        {
            RebuildTemplateList();
            RebuildTemplatePreview();
            UpdateDialog();
        }
    }

    bool ProjectManagerView::IsNewProjectDialogOpen() const
    {
        // (the dialog lives in the context's overlay: closed, nothing holds it but us)
        return m_Dialog && m_Dialog->GetParent() != nullptr;
    }

    void ProjectManagerView::SetFormLocation(const std::string& location, const std::string& name)
    {
        m_Form.Location = location;
        if (!name.empty())
            m_Form.Name = name;
        if (m_LocationInput)
            m_LocationInput->Text = m_Form.Location;
        if (m_NameInput)
            m_NameInput->Text = m_Form.Name;
        UpdateDialog();
    }

    void ProjectManagerView::ShowDialogError(const std::string& text)
    {
        m_DialogError = text;
        UpdateDialog();
    }

    void ProjectManagerView::RebuildTemplateList()
    {
        if (!m_TemplateList)
            return;
        m_TemplateList->ClearChildren();
        m_TemplateRows.clear();
        for (int i = 0; i < static_cast<int>(m_Templates.size()); ++i)
        {
            const TemplateCard& info = m_Templates[i];
            auto name = ClassLabel(info.Name, "NPTemplateName");
            name->WidthMode = UISizeMode::Fill;
            name->VAlign = UIAlignment::Center;
            auto nameRow = ClassStack(NoxUI::UIOrientation::Horizontal, "NPTemplateNameRow");
            nameRow->WidthMode = UISizeMode::Fill;
            nameRow->AddChild(name);
            if (info.User)
                nameRow->AddChild(Pill("Yours"));
            auto summary = ClassLabel(info.Summary, "NPTemplateSummary");
            summary->WidthMode = UISizeMode::Fill;
            auto text = ClassStack(NoxUI::UIOrientation::Vertical, "NPTemplateText");
            text->WidthMode = UISizeMode::Fill;
            text->VAlign = UIAlignment::Center;
            text->AddChild(nameRow);
            text->AddChild(summary);
            auto row = ClassStack(NoxUI::UIOrientation::Horizontal, "TemplateCard", true);
            row->StyleVariant = m_Form.Template == i ? "selected" : "";
            row->DrawBackground = true;
            row->WidthMode = UISizeMode::Fill;
            row->Tooltip = info.User ? "Your template (File > Save Project as Template)" : "Made by the engine";
            row->AddChild(TemplatePicture(info.Picture, info.Name, "NPTemplatePicture", ""));
            row->AddChild(text);
            row->HeightMode = UISizeMode::Auto;
            NoxUI::UIElement* raw = row.get();
            MakeClickable(raw, [this, i]()
            {
                if (m_Form.Template == i)
                    return;
                m_Form.Template = i;
                for (int r = 0; r < static_cast<int>(m_TemplateRows.size()); ++r)
                    m_TemplateRows[r]->StyleVariant = r == i ? "selected" : "";
                Defer([this]()
                {
                    RebuildTemplatePreview();
                    UpdateDialog();
                });
            });
            m_TemplateRows.push_back(raw);
            m_TemplateList->AddChild(row);
        }
    }

    void ProjectManagerView::RebuildTemplatePreview()
    {
        if (!m_TemplatePreview || !m_UnitsField)
            return;
        m_TemplatePreview->ClearChildren();
        m_UnitsField->ClearChildren();
        m_UnitsNote = nullptr;
        if (m_Templates.empty())
        {
            m_TemplatePreview->AddChild(Note("No templates were found next to the editor (its templates folder)."));
            return;
        }
        const int index = std::clamp(m_Form.Template, 0, static_cast<int>(m_Templates.size()) - 1);
        const TemplateCard& info = m_Templates[index];

        auto description = ClassLabel(info.Description.empty() ? info.Summary : info.Description, "NPPreviewDescription");
        description->WordWrap = true;
        description->WidthMode = UISizeMode::Fill;
        auto text = ClassStack(NoxUI::UIOrientation::Vertical, "NPPreviewText");
        text->WidthMode = UISizeMode::Fill;
        text->HeightMode = UISizeMode::Auto;
        text->AddChild(ClassLabel(info.Name, "NPPreviewName"));
        text->AddChild(description);
        if (!info.Note.empty())
            text->AddChild(Note(info.Note));
        if (info.User)
            text->AddChild(NoxUI::Button("Delete Template", [this, index]()
            {
                Defer([this, index]() { if (m_Callbacks.DeleteTemplate) m_Callbacks.DeleteTemplate(index); });
            }).Tooltip("Deletes this template's folder; projects made from it are not touched").HAlign(UIAlignment::Start));
        m_TemplatePreview->AddChild(TemplatePicture(info.Picture, info.Name, "NPPreviewPicture", "large"));
        m_TemplatePreview->AddChild(text);

        // World Units: chosen here, or the user template's own.
        if (!info.FixedUnits.empty())
            m_UnitsField->AddChild(Note(info.FixedUnits + " (saved with the template)"));
        else
        {
            auto units = NoxUI::MakeUI<NoxUI::UISegmentedControl>(std::vector<std::string>{ "Centimeters", "Meters" }, m_Form.Units,
                [this](int value)
                {
                    m_Form.Units = value;
                    UpdateDialog();
                });
            units->Tooltip = "What one unit of a position is. Imported models are scaled to it.";
            m_UnitsField->AddChild(units);
            m_UnitsNote = Note();
            m_UnitsField->AddChild(m_UnitsNote);
        }
    }

    void ProjectManagerView::UpdateDialog()
    {
        if (m_UnitsNote)
            m_UnitsNote->Text = kUnitsNotes[std::clamp(m_Form.Units, 0, 1)];
        if (m_VersioningNote)
            m_VersioningNote->Text = kVersioningNotes[std::clamp(m_Form.Versioning, 0, 2)];

        const std::string problem = m_Callbacks.Validate ? m_Callbacks.Validate(m_Form) : std::string();
        const std::string shownError = !m_DialogError.empty() ? m_DialogError : problem;
        if (m_CreatesLabel)
        {
            m_CreatesLabel->Text = problem.empty() && m_Callbacks.ProjectFile ? "Creates " + m_Callbacks.ProjectFile(m_Form) : std::string();
            m_CreatesLabel->Visible = problem.empty() && m_DialogError.empty();
        }
        if (m_DialogErrorLabel)
        {
            m_DialogErrorLabel->Text = shownError;
            m_DialogErrorLabel->Visible = !shownError.empty();
        }
    }

    void ProjectManagerView::OpenNewProjectDialog()
    {
        if (IsNewProjectDialogOpen())
            return;

        // Left (NPTemplates): the templates, in a scroll of the theme's height.
        m_TemplateList = ClassStack(NoxUI::UIOrientation::Vertical, "NPTemplateList");
        m_TemplateList->WidthMode = UISizeMode::Fill;
        m_TemplateList->HeightMode = UISizeMode::Auto;
        RebuildTemplateList();
        auto listScroll = NoxUI::Scroll({ m_TemplateList }, 0.0f);
        listScroll->StyleClass = "NPTemplateScroll";
        listScroll->WidthMode = UISizeMode::Fill;
        auto left = ClassStack(NoxUI::UIOrientation::Vertical, "NPTemplates");
        left->HeightMode = UISizeMode::Auto;
        left->AddChild(ClassLabel("TEMPLATES", "NPHeading"));
        left->AddChild(listScroll);

        // Right (NPRight): the picked template, then the project's name, folder and defaults.
        m_TemplatePreview = ClassStack(NoxUI::UIOrientation::Horizontal, "NPPreview");
        m_TemplatePreview->WidthMode = UISizeMode::Fill;
        m_TemplatePreview->HeightMode = UISizeMode::Auto;
        m_UnitsField = ClassStack(NoxUI::UIOrientation::Vertical, "NPField");
        m_UnitsField->WidthMode = UISizeMode::Fill;
        m_UnitsField->HeightMode = UISizeMode::Auto;

        m_NameInput = NoxUI::TextInput(m_Form.Name, "Project name").FillWidth();
        m_NameInput->Tooltip = "Also the folder, the C# namespace and the scripts' assembly: letters A-Z, digits and _, not starting with a digit.";
        m_NameInput->OnChanged = [this](const std::string& value)
        {
            m_Form.Name = value;
            m_DialogError.clear();
            UpdateDialog();
        };
        m_NameInput->OnSubmit = [this](const std::string&)
        {
            if (m_Callbacks.Validate && !m_Callbacks.Validate(m_Form).empty())
                return;
            const NewProjectForm form = m_Form;
            m_Context.ClearOverlay();
            if (m_Callbacks.Create)
                m_Callbacks.Create(form);
        };
        m_LocationInput = NoxUI::TextInput(m_Form.Location, "Folder").FillWidth();
        m_LocationInput->OnChanged = [this](const std::string& value)
        {
            m_Form.Location = value;
            m_DialogError.clear();
            UpdateDialog();
        };
        auto browse = NoxUI::Button("Browse", [this]()
        {
            if (m_Callbacks.BrowseLocation)
                m_Callbacks.BrowseLocation();
        }).Tooltip("Pick the folder (and type the name): the project is made in <folder>/<name>/");
        auto location = ClassStack(NoxUI::UIOrientation::Horizontal, "NPLocation");
        location->WidthMode = UISizeMode::Fill;
        location->AddChild(m_LocationInput);
        location->AddChild(browse);

        auto versioning = NoxUI::MakeUI<NoxUI::UISegmentedControl>(std::vector<std::string>{ "Git", "Git LFS", "None" }, m_Form.Versioning,
            [this](int value)
            {
                m_Form.Versioning = value;
                UpdateDialog();
            });
        m_VersioningNote = Note();
        auto versioningField = ClassStack(NoxUI::UIOrientation::Vertical, "NPField");
        versioningField->WidthMode = UISizeMode::Fill;
        versioningField->HeightMode = UISizeMode::Auto;
        versioningField->AddChild(versioning);
        versioningField->AddChild(m_VersioningNote);

        m_CreatesLabel = Note();
        m_DialogErrorLabel = ClassLabel({}, "NPError");
        m_DialogErrorLabel->WordWrap = true;
        m_DialogErrorLabel->WidthMode = UISizeMode::Fill;
        m_DialogErrorLabel->Visible = false;

        auto form = ClassStack(NoxUI::UIOrientation::Vertical, "NPForm");
        form->WidthMode = UISizeMode::Fill;
        form->HeightMode = UISizeMode::Auto;
        form->AddChild(FormRow("Project Name", m_NameInput));
        form->AddChild(FormRow("Location", location));
        form->AddChild(FormRow("World Units", m_UnitsField, true));
        form->AddChild(FormRow("Version Control", versioningField, true));

        auto right = ClassStack(NoxUI::UIOrientation::Vertical, "NPRight");
        right->WidthMode = UISizeMode::Fill;
        right->HeightMode = UISizeMode::Auto;
        right->AddChild(m_TemplatePreview);
        right->AddChild(NoxUI::Separator());
        right->AddChild(form);
        right->AddChild(m_CreatesLabel);
        right->AddChild(m_DialogErrorLabel);

        auto content = ClassStack(NoxUI::UIOrientation::Horizontal, "NPContent", true);
        content->WidthMode = UISizeMode::Fill;
        content->HeightMode = UISizeMode::Auto;
        content->AddChild(left);
        content->AddChild(right);
        m_Dialog = content;

        RebuildTemplatePreview();
        UpdateDialog();

        std::vector<NoxUI::UIModal::Button> buttons;
        buttons.push_back({ "Create Project", [this]()
        {
            // (the dialog is closed by now; a failure opens it again with the error)
            if (m_Callbacks.Create)
                m_Callbacks.Create(m_Form);
        }, true, [this]() { return !m_Callbacks.Validate || m_Callbacks.Validate(m_Form).empty(); } });
        buttons.push_back({ "Cancel", {}, false, {} });
        // (the dialog's width: the theme's NPDialog width)
        const float width = m_Context.GetTheme() ? m_Context.GetTheme()->Resolve("NPDialog", "", NoxUI::UIState::Normal).Width : 0.0f;
        NoxUI::UIModal::ShowCustom(m_Context, "New Project", m_Dialog, std::move(buttons), width > 0.0f ? width : 1000.0f);
        m_Context.SetFocus(m_NameInput.get());
    }
}
