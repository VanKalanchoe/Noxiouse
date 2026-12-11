#include "ProjectManagerView.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UIWrapBox.h>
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

        constexpr float kCardMinWidth = 260.0f; // the grid fits as many columns of at least this as the window has room for
        constexpr float kCardGap = 20.0f;
        constexpr float kScrollBarRoom = 14.0f;
        constexpr float kCardRadius = 10.0f;
        constexpr float kDialogWidth = 1000.0f;
        constexpr float kTemplateColumn = 300.0f;
        constexpr float kFormLabelWidth = 124.0f;

        NoxUI::UIColor Accent() { return NoxUI::ThemeColor("Accent", { 0.26f, 0.53f, 0.96f, 1.0f }); }
        NoxUI::UIColor Muted() { return NoxUI::ThemeColor("TextMuted", { 0.58f, 0.62f, 0.69f, 1.0f }); }
        NoxUI::UIColor ErrorRed() { return NoxUI::ThemeColor("Danger", { 0.84f, 0.31f, 0.33f, 1.0f }); }
        NoxUI::UIColor WarningAmber() { return NoxUI::ThemeColor("Warning", { 0.85f, 0.62f, 0.22f, 1.0f }); }

        std::string ToLower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        // Text in one colour; `wrap` false: one line, cut with "..." when it does not fit.
        NoxUI::Ref<NoxUI::UILabel> Text(const std::string& text, float fontSize, const NoxUI::UIColor* color = nullptr, bool wrap = false)
        {
            auto label = NoxUI::Label(text, fontSize).FillWidth();
            label->WordWrap = wrap;
            if (color)
            {
                label->UseColorOverride = true;
                label->ColorOverride = *color;
            }
            return label;
        }

        NoxUI::Ref<NoxUI::UILabel> MutedText(const std::string& text, float fontSize, bool wrap = false)
        {
            const NoxUI::UIColor muted = Muted();
            return Text(text, fontSize, &muted, wrap);
        }

        NoxUI::Ref<NoxUI::UILabel> ErrorText()
        {
            const NoxUI::UIColor red = ErrorRed();
            auto label = Text({}, 15.0f, &red, true);
            label->Visible = false;
            return label;
        }

        NoxUI::Ref<NoxUI::UIElement> Badge(const std::string& text, const NoxUI::UIColor& color)
        {
            auto badge = NoxUI::MakeUI<NoxUI::UIBadge>(text, color);
            badge->VAlign = UIAlignment::Center;
            return badge;
        }

        // The engine's mark: an "N" on an accent square.
        NoxUI::Ref<NoxUI::UIElement> LogoMark(float size)
        {
            auto letter = Text("N", size * 0.58f);
            letter->InlineStyle.TextToken = "OnAccent"; // (read when drawn: dark on the white accent)
            letter->WidthMode = UISizeMode::Auto;
            letter->HAlign = UIAlignment::Center;
            auto mark = NoxUI::VStack(0.0f, { NoxUI::Spacer(), letter, NoxUI::Spacer() })
                            .Bg("Accent")
                            .Background(true)
                            .Radius(size * 0.24f)
                            .FixedSize(size, size);
            mark->VAlign = UIAlignment::Center;
            return mark;
        }

        // A picture (a texture slot), or the name's first letter on a tile of the same size when there is none.
        NoxUI::Ref<NoxUI::UIElement> Picture(uint32_t slot, const std::string& name, float width, float height, const NoxUI::UICornerRadius& radius)
        {
            if (slot != ProjectManagerView::kNoPicture)
            {
                auto image = NoxUI::MakeUI<NoxUI::UIImage>(slot, NoxUI::UIVec2{ width, height });
                image->CornerRadius = radius;
                return image;
            }
            const std::string initial(1, name.empty() ? '?' : static_cast<char>(std::toupper(static_cast<unsigned char>(name.front()))));
            auto letter = Text(initial, std::max(14.0f, height * 0.40f));
            letter->InlineStyle.TextToken = "ProjectInitial"; // (read when drawn; the text colour when the theme has no such token)
            letter->WidthMode = UISizeMode::Auto;
            letter->HAlign = UIAlignment::Center;
            // (spacers above and below: a stack puts its children from the top)
            auto tile = NoxUI::VStack(0.0f, { NoxUI::Spacer(), letter, NoxUI::Spacer() })
                            .Style("ProjectThumb").Background(true).Radius(radius).FixedSize(width, height);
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

        // A row of the New Project form: the name on the left, the field on the right.
        NoxUI::Ref<NoxUI::UIElement> FormRow(const std::string& label, const NoxUI::Ref<NoxUI::UIElement>& field, bool topAligned = false)
        {
            auto name = NoxUI::Label(label, 16.0f);
            name->WidthMode = UISizeMode::Fixed;
            name->FixedSize.x = kFormLabelWidth;
            name->VAlign = topAligned ? UIAlignment::Start : UIAlignment::Center;
            if (topAligned)
                name->Margin = NoxUI::UIThickness{ 0.0f, 7.0f, 0.0f, 0.0f };
            field->WidthMode = UISizeMode::Fill;
            auto row = NoxUI::HStack(12.0f, { name, field }).FillWidth();
            row->HeightMode = UISizeMode::Auto;
            return row;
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
        // Top bar: the engine's mark and name; the start-up choice and the version at the right.
        auto brand = NoxUI::HStack(12.0f, {
            LogoMark(36.0f),
            NoxUI::VStack(0.0f, { NoxUI::Label("Nox", 22.0f), MutedText("Project Manager", 14.0f) }).VAlign(UIAlignment::Center)
        }).VAlign(UIAlignment::Center);
        auto openLast = NoxUI::CheckBox("Reopen last project", m_OpenLast, [this](bool value)
        {
            m_OpenLast = value;
            if (m_Callbacks.SetOpenLast)
                m_Callbacks.SetOpenLast(value);
        }).Tooltip("Open the last project when the editor starts, without this window\n(the editor's File > Project Manager shows it again)")
          .VAlign(UIAlignment::Center);
        auto version = MutedText("Nox " + m_Version, 14.0f);
        version->WidthMode = UISizeMode::Auto;
        version->VAlign = UIAlignment::Center;
        auto topBar = NoxUI::HStack(20.0f, { brand, NoxUI::Spacer(), openLast, version })
                          .Style("PMTopBar")
                          .Background(true)
                          .Padding(28.0f, 14.0f)
                          .FillWidth();
        topBar->HeightMode = UISizeMode::Auto;

        // Header: the title and how many, then search, Open... and New Project.
        m_CountLabel = MutedText({}, 15.0f);
        auto title = NoxUI::VStack(2.0f, { NoxUI::Label("Projects", 28.0f), m_CountLabel }).FillWidth().VAlign(UIAlignment::Center);
        auto search = NoxUI::MakeUI<NoxUI::UISearchBar>("Search projects");
        m_SearchBar = search.get();
        search->WidthMode = UISizeMode::Fixed;
        search->FixedSize.x = 280.0f;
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
        }).Tooltip("Open a project (.nproj) that is not in the list").Padding(16.0f, 7.0f).VAlign(UIAlignment::Center);
        auto newProject = NoxUI::Button("New Project", [this]() { OpenNewProjectDialog(); })
                              .Primary()
                              .Tooltip("Make a project from a template")
                              .Padding(18.0f, 7.0f)
                              .VAlign(UIAlignment::Center);
        auto header = NoxUI::HStack(10.0f, { title, search, openOther, newProject }).FillWidth();
        header->HeightMode = UISizeMode::Auto;

        m_ErrorLabel = ErrorText();

        m_ProjectScroll = NoxUI::Scroll({}, 0.0f);
        m_ProjectScroll->WidthMode = UISizeMode::Fill;
        m_ProjectScroll->HeightMode = UISizeMode::Fill;
        // Responsive: as many columns as fit, the cards stretched to fill the row (rebuilt when the window's width changes them).
        NoxUI::AppendSync(*m_ProjectScroll, [this]()
        {
            const float width = m_ProjectScroll->GetBounds().Width() - kScrollBarRoom;
            if (width < kCardMinWidth || std::fabs(width - m_LayoutWidth) < 1.0f)
                return;
            m_LayoutWidth = width;
            const int columns = std::max(1, static_cast<int>((width + kCardGap) / (kCardMinWidth + kCardGap)));
            const float cardWidth = std::floor((width - kCardGap * static_cast<float>(columns - 1)) / static_cast<float>(columns));
            if (std::fabs(cardWidth - m_CardWidth) >= 1.0f)
            {
                m_CardWidth = cardWidth;
                Defer([this]() { RebuildProjects(); });
            }
        });

        auto body = NoxUI::VStack(18.0f, { header, m_ErrorLabel, m_ProjectScroll }).Fill().Padding(32.0f, 26.0f);

        m_Root = NoxUI::VStack(0.0f, { topBar, body }).Fill().Style("Background").Background(true);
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
        if (!m_ProjectScroll)
            return;
        m_ProjectScroll->ClearChildren();
        if (m_SearchBar)
            m_SearchBar->Visible = !m_Projects.empty(); // (nothing to search)
        if (m_CountLabel)
            m_CountLabel->Text = m_Projects.empty() ? std::string("Make your first project from a template")
                               : std::to_string(m_Projects.size()) + (m_Projects.size() == 1 ? " project" : " projects")
                                 + "  -  click one to open it, right-click for more";

        if (m_Projects.empty())
        {
            auto hint = MutedText("Pick a template, give it a name and the editor opens it. Or open a .nproj that is somewhere on disk.", 16.0f);
            hint->WidthMode = UISizeMode::Auto;
            hint->HAlign = UIAlignment::Center;
            auto title = NoxUI::Label("No projects yet", 26.0f).HAlign(UIAlignment::Center);
            auto icon = LogoMark(72.0f);
            icon->HAlign = UIAlignment::Center;
            auto buttons = NoxUI::HStack(10.0f, {
                NoxUI::Button("Open", [this]() { if (m_Callbacks.OpenOther) m_Callbacks.OpenOther(); }).Padding(16.0f, 8.0f),
                NoxUI::Button("New Project", [this]() { OpenNewProjectDialog(); }).Primary().Padding(20.0f, 8.0f)
            }).HAlign(UIAlignment::Center).Margin(NoxUI::UIThickness{ 0.0f, 10.0f, 0.0f, 0.0f });
            auto empty = NoxUI::VStack(10.0f, { icon, title, hint, buttons })
                             .HAlign(UIAlignment::Center)
                             .Margin(NoxUI::UIThickness{ 0.0f, 90.0f, 0.0f, 0.0f });
            m_ProjectScroll->AddChild(empty);
            return;
        }

        const std::string needle = ToLower(m_Search);
        auto grid = NoxUI::Wrap(kCardGap, kCardGap, {});
        grid->WidthMode = UISizeMode::Fill;
        grid->HeightMode = UISizeMode::Auto;
        int shown = 0;
        for (const ProjectCard& project : m_Projects)
        {
            if (!needle.empty() && ToLower(project.Name).find(needle) == std::string::npos &&
                ToLower(project.Folder).find(needle) == std::string::npos)
                continue;
            ++shown;

            const bool canOpen = project.Exists && project.Problem.empty();
            auto name = NoxUI::Label(project.Name, 18.0f).FillWidth().VAlign(UIAlignment::Center);
            auto more = NoxUI::Button("...", {}).Tooltip("More: Show in Folder, Remove from List").Padding(8.0f, 1.0f).VAlign(UIAlignment::Center);
            more->IconReplacesText = true;
            NoxUI::UIButton* moreRaw = more.Get().get();
            more->OnClick = [this, moreRaw, project]()
            {
                const NoxUI::UIRect& b = moreRaw->GetBounds();
                ShowProjectMenu(project, b.Min.x, b.Max.y + 4.0f);
            };
            auto nameRow = NoxUI::HStack(6.0f, { name }).FillWidth();
            if (project.Sample)
                nameRow->AddChild(Badge("Sample", Accent()));
            nameRow->AddChild(more);

            auto status = NoxUI::HStack(6.0f, {}).FillWidth();
            if (!project.Exists)
            {
                const NoxUI::UIColor red = ErrorRed();
                status->AddChild(Text("Not found on disk", 14.0f, &red));
            }
            else if (!project.Problem.empty())
            {
                const NoxUI::UIColor amber = WarningAmber();
                status->AddChild(Text("Made with a newer Nox", 14.0f, &amber));
            }
            else
                status->AddChild(MutedText(project.Edited.empty() ? std::string() : "Edited " + project.Edited, 14.0f));

            auto info = NoxUI::VStack(4.0f, { nameRow, MutedText(project.Folder, 14.0f), status }).FillWidth().Padding(14.0f, 12.0f);
            info->HeightMode = UISizeMode::Auto;

            auto card = NoxUI::VStack(0.0f, {
                Picture(project.Picture, project.Name, m_CardWidth, std::floor(m_CardWidth * 9.0f / 16.0f), { kCardRadius, kCardRadius, 0.0f, 0.0f }),
                info
            })
            .Style("ProjectCard")
            .Background(true)
            .Opacity(canOpen ? 1.0f : 0.72f)
            .Tooltip(canOpen ? project.Id : (project.Exists ? project.Problem : project.Id + "\nThe project file is gone (moved or deleted?)"))
            .FixedSize(m_CardWidth, 0.0f);
            card->HeightMode = UISizeMode::Auto;
            MakeClickable(card.Get().get(),
                [this, id = project.Id]() { if (m_Callbacks.Open) m_Callbacks.Open(id); },
                [this, project](float x, float y) { ShowProjectMenu(project, x, y); });
            grid->AddChild(card);
        }

        if (shown == 0)
            m_ProjectScroll->AddChild(MutedText("No project matches \"" + m_Search + "\".", 16.0f));
        else
            m_ProjectScroll->AddChild(grid);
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
            auto nameRow = NoxUI::HStack(6.0f, { NoxUI::Label(info.Name, 17.0f).FillWidth().VAlign(UIAlignment::Center) }).FillWidth();
            if (info.User)
                nameRow->AddChild(Badge("Yours", Accent()));
            auto text = NoxUI::VStack(3.0f, { nameRow, MutedText(info.Summary, 14.0f) }).FillWidth().VAlign(UIAlignment::Center);
            auto row = NoxUI::HStack(12.0f, { Picture(info.Picture, info.Name, 96.0f, 54.0f, NoxUI::UICornerRadius::All(6.0f)), text })
                           .Style("TemplateCard", m_Form.Template == i ? "selected" : "")
                           .Background(true)
                           .Padding(8.0f)
                           .FillWidth()
                           .Tooltip(info.User ? "Your template (File > Save Project as Template)" : "Made by the engine");
            row->HeightMode = UISizeMode::Auto;
            NoxUI::UIElement* raw = row.Get().get();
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
            m_TemplatePreview->AddChild(MutedText("No templates were found next to the editor (its templates folder).", 15.0f, true));
            return;
        }
        const int index = std::clamp(m_Form.Template, 0, static_cast<int>(m_Templates.size()) - 1);
        const TemplateCard& info = m_Templates[index];

        auto text = NoxUI::VStack(6.0f, {
            NoxUI::Label(info.Name, 22.0f),
            MutedText(info.Description.empty() ? info.Summary : info.Description, 15.0f, true)
        }).FillWidth();
        text->HeightMode = UISizeMode::Auto;
        if (!info.Note.empty())
            text->AddChild(MutedText(info.Note, 14.0f, true));
        if (info.User)
            text->AddChild(NoxUI::Button("Delete Template", [this, index]()
            {
                Defer([this, index]() { if (m_Callbacks.DeleteTemplate) m_Callbacks.DeleteTemplate(index); });
            }).Tooltip("Deletes this template's folder; projects made from it are not touched").HAlign(UIAlignment::Start));
        m_TemplatePreview->AddChild(Picture(info.Picture, info.Name, 240.0f, 135.0f, NoxUI::UICornerRadius::All(8.0f)));
        m_TemplatePreview->AddChild(text);

        // World Units: chosen here, or the user template's own.
        if (!info.FixedUnits.empty())
            m_UnitsField->AddChild(MutedText(info.FixedUnits + " (saved with the template)", 15.0f));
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
            m_UnitsNote = MutedText({}, 14.0f, true);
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

        // Left: the templates.
        m_TemplateList = NoxUI::VStack(8.0f, {}).FillWidth();
        m_TemplateList->HeightMode = UISizeMode::Auto;
        RebuildTemplateList();
        auto listScroll = NoxUI::Scroll({ m_TemplateList }, 0.0f);
        listScroll->WidthMode = UISizeMode::Fill;
        listScroll->HeightMode = UISizeMode::Fixed;
        listScroll->FixedSize.y = 440.0f;
        auto left = NoxUI::VStack(8.0f, { MutedText("TEMPLATES", 13.0f), listScroll });
        left->WidthMode = UISizeMode::Fixed;
        left->FixedSize.x = kTemplateColumn;
        left->HeightMode = UISizeMode::Auto;

        // Right: the chosen template, then the project's name, folder and defaults.
        m_TemplatePreview = NoxUI::HStack(18.0f, {}).FillWidth();
        m_TemplatePreview->HeightMode = UISizeMode::Auto;
        m_UnitsField = NoxUI::VStack(6.0f, {}).FillWidth();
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
        auto location = NoxUI::HStack(6.0f, { m_LocationInput, browse }).FillWidth();

        auto versioning = NoxUI::MakeUI<NoxUI::UISegmentedControl>(std::vector<std::string>{ "Git", "Git LFS", "None" }, m_Form.Versioning,
            [this](int value)
            {
                m_Form.Versioning = value;
                UpdateDialog();
            });
        m_VersioningNote = MutedText({}, 14.0f, true);
        auto versioningField = NoxUI::VStack(6.0f, { versioning, m_VersioningNote }).FillWidth();
        versioningField->HeightMode = UISizeMode::Auto;

        m_CreatesLabel = MutedText({}, 14.0f);
        m_DialogErrorLabel = ErrorText();

        auto form = NoxUI::VStack(14.0f, {
            FormRow("Project Name", m_NameInput),
            FormRow("Location", location),
            FormRow("World Units", m_UnitsField, true),
            FormRow("Version Control", versioningField, true)
        }).FillWidth();
        form->HeightMode = UISizeMode::Auto;

        auto right = NoxUI::VStack(16.0f, {
            m_TemplatePreview,
            NoxUI::Separator(),
            form,
            MutedText("Everything else (render quality, window mode, physics) is in Project Settings once the project is open.", 14.0f, true),
            m_CreatesLabel,
            m_DialogErrorLabel
        }).FillWidth();
        right->HeightMode = UISizeMode::Auto;

        auto content = NoxUI::HStack(24.0f, { left, right }).FillWidth().Margin(NoxUI::UIThickness{ 0.0f, 8.0f, 0.0f, 8.0f });
        content->HeightMode = UISizeMode::Auto;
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
        NoxUI::UIModal::ShowCustom(m_Context, "New Project", m_Dialog, std::move(buttons), kDialogWidth);
        m_Context.SetFocus(m_NameInput.get());
    }
}
