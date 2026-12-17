#include "InputSettingsPage.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Input/InputAssets.h"
#include "NoxCore/Input/InputMapEditing.h"
#include "NoxCore/Project/Project.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIKeyChip.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UIPropertyRows.h>
#include <NoxUI/Widgets/UISegmentedControl.h>
#include <NoxUI/Widgets/UITextInput.h>

namespace Nox
{
    namespace
    {
        ProjectConfig* Config()
        {
            return Project::GetActive() ? &Project::GetActive()->GetConfig() : nullptr;
        }

        EditorAssetManager* Assets()
        {
            return Project::GetActive() ? Project::GetActive()->GetEditorAssetManager().get() : nullptr;
        }

        std::string Stem(uint64_t handle)
        {
            if (!handle || !AssetManager::IsAssetHandleValid(handle))
                return {};
            return AssetManager::GetMetadata(handle).FilePath.stem().string();
        }

        // "Jump" for IA_Jump, "Default" for IMC_Default.
        std::string DisplayName(uint64_t handle)
        {
            return std::string(StripInputPrefix(Stem(handle)));
        }

        std::filesystem::path AssetFile(uint64_t handle)
        {
            return Project::GetActiveAssetDirectory() / AssetManager::GetMetadata(handle).FilePath;
        }

        Ref<InputMappingContextAsset> LoadContext(uint64_t handle)
        {
            if (!handle || AssetManager::GetAssetType(handle) != AssetType::InputMappingContext)
                return {};
            return AssetManager::GetAsset<InputMappingContextAsset>(handle);
        }

        Ref<InputActionAsset> LoadAction(uint64_t handle)
        {
            if (!handle || AssetManager::GetAssetType(handle) != AssetType::InputAction)
                return {};
            return AssetManager::GetAsset<InputActionAsset>(handle);
        }

        // The project's input actions, by the name the page shows.
        std::vector<uint64_t> ProjectActions()
        {
            std::vector<std::pair<std::string, uint64_t>> named;
            if (EditorAssetManager* assets = Assets())
                for (const auto& [handle, metadata] : assets->GetAssetRegistry())
                    if (metadata.Type == AssetType::InputAction)
                        named.emplace_back(std::string(StripInputPrefix(metadata.FilePath.stem().string())), handle);
            std::sort(named.begin(), named.end());
            std::vector<uint64_t> handles;
            for (const auto& [name, handle] : named)
                handles.push_back(handle);
            return handles;
        }

        std::vector<uint64_t> ProjectContexts()
        {
            std::vector<uint64_t> handles;
            if (EditorAssetManager* assets = Assets())
                for (const auto& [handle, metadata] : assets->GetAssetRegistry())
                    if (metadata.Type == AssetType::InputMappingContext)
                        handles.push_back(handle);
            std::sort(handles.begin(), handles.end(), [](uint64_t a, uint64_t b) { return Stem(a) < Stem(b); });
            return handles;
        }

        bool IsDefaultContext(const ProjectConfig& config, uint64_t context)
        {
            return std::any_of(config.InputContexts.begin(), config.InputContexts.end(),
                               [context](const ProjectInputContext& entry) { return entry.Context == context; });
        }

        const char* DirectionIcon(InputKeyDirection direction)
        {
            switch (direction)
            {
            case InputKeyDirection::PositiveX: return "lucide:arrow-right";
            case InputKeyDirection::NegativeX: return "lucide:arrow-left";
            case InputKeyDirection::PositiveY: return "lucide:arrow-up";
            case InputKeyDirection::NegativeY: return "lucide:arrow-down";
            case InputKeyDirection::PositiveZ: return "lucide:arrow-up-from-dot";
            case InputKeyDirection::NegativeZ: return "lucide:arrow-down-to-dot";
            default: return "";
            }
        }

        const char* DeviceIcon(Key key)
        {
            switch (GetKeyDevice(key))
            {
            case KeyDevice::Mouse: return "lucide:mouse";
            case KeyDevice::Gamepad: return "lucide:gamepad-2";
            default: return "lucide:keyboard";
            }
        }

        // The directions an action of this type offers a key ("Positive" / "Negative" for one axis).
        std::vector<std::pair<InputKeyDirection, std::string>> DirectionChoices(InputValueType type)
        {
            if (type == InputValueType::Axis1D)
                return { { InputKeyDirection::PositiveX, "Positive (+1)" }, { InputKeyDirection::NegativeX, "Negative (-1)" } };
            std::vector<std::pair<InputKeyDirection, std::string>> choices{
                { InputKeyDirection::PositiveY, "Up (+Y)" }, { InputKeyDirection::NegativeY, "Down (-Y)" },
                { InputKeyDirection::NegativeX, "Left (-X)" }, { InputKeyDirection::PositiveX, "Right (+X)" } };
            if (type == InputValueType::Axis3D)
            {
                choices.push_back({ InputKeyDirection::PositiveZ, "Forward (+Z)" });
                choices.push_back({ InputKeyDirection::NegativeZ, "Back (-Z)" });
            }
            return choices;
        }

        // What "Fires" offers, as the action's triggers (none: Unreal's implicit Down).
        const std::vector<std::string>& FiresLabels()
        {
            static const std::vector<std::string> labels{ "While held", "When pressed", "When released", "After holding", "On a tap",
                                                          "Custom (set in the action's window)" };
            return labels;
        }

        int FiresIndex(const std::vector<InputTrigger>& triggers)
        {
            if (triggers.empty())
                return 0;
            if (triggers.size() == 1)
            {
                const InputTrigger defaults;
                const InputTrigger& t = triggers[0];
                const bool plain = t.ActuationThreshold == defaults.ActuationThreshold;
                switch (t.Type)
                {
                case InputTriggerType::Down: if (plain) return 0; break;
                case InputTriggerType::Pressed: if (plain) return 1; break;
                case InputTriggerType::Released: if (plain) return 2; break;
                case InputTriggerType::Hold: if (plain) return 3; break;
                case InputTriggerType::Tap: if (plain) return 4; break;
                default: break;
                }
            }
            return 5;
        }

        // A context tab: a flat button with the theme's underline when it is the shown one (as UITabPanel's tabs).
        class ContextTab : public NoxUI::UIButton
        {
        public:
            ContextTab(const std::string& text, bool active, std::function<void()> onClick)
                : NoxUI::UIButton(text, std::move(onClick))
            {
                StyleClass = active ? "Tab.active" : "Tab";
                AutoIcon = false;
            }

            void OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme& theme) override
            {
                NoxUI::UIButton::OnPaint(drawList, theme);
                if (StyleClass != "Tab.active")
                    return;
                // (the theme's Tab.active metrics: the underline's height and its inset from the tab's sides, a fifth at most)
                const NoxUI::UIRect& b = GetBounds();
                const float inset = std::min(GetStyle().Metric("underline_inset", 10.0f), b.Width() * 0.2f);
                const float height = GetStyle().Metric("underline_height", 2.0f);
                drawList.AddRoundedRect({ b.Min.x + inset, b.Max.y - height }, { b.Max.x - inset, b.Max.y },
                                        theme.GetToken("Accent", { 1.0f, 1.0f, 1.0f, 1.0f }), glm::vec4(1.0f));
            }
        };

        // A stack whose gap (and, with `padded`, padding) come from its theme class.
        Ref<NoxUI::UIStackBox> ClassStack(NoxUI::UIOrientation orientation, const char* styleClass, bool padded = false)
        {
            auto box = NoxUI::MakeUI<NoxUI::UIStackBox>(orientation, 0.0f);
            box->StyleClass = styleClass;
            box->PaddingFromStyle = padded;
            return box;
        }

        // A label whose font, size and colour come from its theme class.
        Ref<NoxUI::UILabel> ClassLabel(const std::string& text, const char* styleClass)
        {
            auto label = NoxUI::MakeUI<NoxUI::UILabel>(text);
            label->StyleClass = styleClass;
            return label;
        }

        // One line of the table (concept F): up to five cells (chevron, ACTION, TYPE, BINDINGS to the right edge, the row's menu; any
        // may be null) at the table's column widths, each centred on the line's height. The headings and every action row use it, so
        // their columns always line up. The widths are the theme's InputTableLine metrics: the name column narrows with the page
        // (name_ratio of the row, from name_min to name_max); a row narrower than type_from leaves the type column out (the open row
        // shows it). The fallbacks are the same values, for a theme without the class.
        class TableLine : public NoxUI::UIElement
        {
        public:
            TableLine(Ref<NoxUI::UIElement> lead, Ref<NoxUI::UIElement> name, Ref<NoxUI::UIElement> type, Ref<NoxUI::UIElement> bindings,
                      Ref<NoxUI::UIElement> menu, const char* variant = "")
                : m_Cells{ lead, name, type, bindings, menu }
            {
                StyleClass = "InputTableLine";
                StyleVariant = variant;
                PaddingFromStyle = true;
                WidthMode = NoxUI::UISizeMode::Fill;
                HeightMode = NoxUI::UISizeMode::Auto;
                DrawBackground = false;
                for (const auto& cell : m_Cells)
                    if (cell)
                        AddChild(cell);
            }

            void ApplyStyleLayout(const NoxUI::UIStyleBox& style) override
            {
                m_Columns.Chevron = style.Metric("chevron_width", 30.0f);
                m_Columns.Gap = style.Metric("column_gap", 8.0f);
                m_Columns.NameMin = style.Metric("name_min", 110.0f);
                m_Columns.NameMax = style.Metric("name_max", 190.0f);
                m_Columns.NameRatio = style.Metric("name_ratio", 0.24f);
                m_Columns.Type = style.Metric("type_width", 110.0f);
                m_Columns.TypeFrom = style.Metric("type_from", 600.0f);
                m_Columns.Menu = style.Metric("menu_width", 30.0f);
            }

            const std::type_info& StateHashClass() const override { return typeid(TableLine); }
            void HashState(NoxUI::UIStateHasher& h) const override
            {
                NoxUI::UIElement::HashState(h);
                h(m_Columns.Chevron, m_Columns.Gap, m_Columns.NameMin, m_Columns.NameMax, m_Columns.NameRatio, m_Columns.Type, m_Columns.TypeFrom,
                  m_Columns.Menu);
            }

            float ComputeHeightForWidth(float width) override
            {
                const auto widths = Widths(std::max(0.0f, width - Padding.Horizontal()));
                float height = 0.0f;
                for (size_t i = 0; i < m_Cells.size(); ++i)
                    if (m_Cells[i] && widths[i] > 0.0f)
                        height = std::max(height, m_Cells[i]->HeightForWidth(widths[i]));
                return height + Padding.Vertical();
            }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override
            {
                float height = 0.0f;
                for (const auto& cell : m_Cells)
                    if (cell)
                        height = std::max(height, cell->Measure().y);
                const Columns& c = m_Columns;
                return { c.Chevron + c.NameMax + c.Type + c.Menu + 4.0f * c.Gap + Padding.Horizontal(), height + Padding.Vertical() };
            }

            void ArrangeChildren(const NoxUI::UIRect& rect) override
            {
                const auto widths = Widths(rect.Width());
                float x = rect.Min.x;
                for (size_t i = 0; i < m_Cells.size(); ++i)
                {
                    const Ref<NoxUI::UIElement>& cell = m_Cells[i];
                    if (cell)
                    {
                        cell->Visibility = widths[i] > 0.0f ? NoxUI::UIVisibility::Visible : NoxUI::UIVisibility::Collapsed;
                        const float h = std::min(rect.Height(), cell->HeightForWidth(widths[i]));
                        const float y = rect.Min.y + (rect.Height() - h) * 0.5f;
                        // (the menu sits at the right edge)
                        const float cellX = i == 4 ? rect.Max.x - widths[i] : x;
                        cell->Arrange({ { cellX, y }, { cellX + widths[i], y + h } });
                    }
                    if (widths[i] > 0.0f)
                        x += widths[i] + m_Columns.Gap;
                }
            }

        private:
            struct Columns
            {
                float Chevron = 30.0f, Gap = 8.0f, NameMin = 110.0f, NameMax = 190.0f, NameRatio = 0.24f, Type = 110.0f, TypeFrom = 600.0f,
                      Menu = 30.0f;
            };

            std::array<float, 5> Widths(float width) const
            {
                const Columns& c = m_Columns;
                const bool type = width >= c.TypeFrom;
                const float name = std::clamp(width * c.NameRatio, c.NameMin, std::max(c.NameMin, c.NameMax));
                const float fixed = c.Chevron + name + (type ? c.Type : 0.0f) + c.Menu + (type ? 4.0f : 3.0f) * c.Gap;
                return { c.Chevron, name, type ? c.Type : 0.0f, std::max(0.0f, width - fixed), c.Menu };
            }

            std::array<Ref<NoxUI::UIElement>, 5> m_Cells;
            Columns m_Columns;
        };

        // An open row's setting: the label column of concept F (150 to 170 px), so labels are not cut short in the two columns.
        const char* TypeLabel(InputValueType type)
        {
            switch (type)
            {
            case InputValueType::Axis1D: return "Axis 1D";
            case InputValueType::Axis2D: return "Axis 2D";
            case InputValueType::Axis3D: return "Axis 3D";
            default: return "Button";
            }
        }

        const char* ScriptMember(InputValueType type)
        {
            return type == InputValueType::Bool ? ".Triggered" : type == InputValueType::Axis1D ? ".Value"
                 : type == InputValueType::Axis2D ? ".Vector2" : ".Vector3";
        }

        // A square button with an icon (Cancel): a Button in the look of where it sits, its size the theme's .InputIconButton.
        Ref<NoxUI::UIButton> IconButton(const std::string& text, const char* icon, const std::string& tooltip, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> button(new NoxUI::UIButton(text, std::move(onClick)));
            button->Icon = icon;
            button->IconReplacesText = true;
            button->Tooltip = tooltip;
            button->StyleClasses = { "InputIconButton" };
            button->VAlign = NoxUI::UIAlignment::Center;
            return button;
        }

        // An icon button without a fill of its own (a row's chevron and menu, the tabs' +): it shows on mouse over (.InputFlatIcon).
        Ref<NoxUI::UIButton> FlatIconButton(const std::string& text, const char* icon, const std::string& tooltip, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> button = IconButton(text, icon, tooltip, std::move(onClick));
            button->StyleClass = "MenuTrigger";
            button->StyleClasses = { "InputFlatIcon" };
            return button;
        }

        // The table's column headings: small capitals in the faint text colour (InputColumnHeading).
        Ref<NoxUI::UILabel> ColumnHeading(const std::string& text)
        {
            auto label = ClassLabel(text, "InputColumnHeading");
            label->VAlign = NoxUI::UIAlignment::Center;
            return label;
        }
    }

    const Ref<NoxUI::UIStackBox>& InputSettingsPage::GetRoot(NoxUI::UIContext* context)
    {
        m_Context = context;
        if (!m_Root)
        {
            m_Root = ClassStack(NoxUI::UIOrientation::Vertical, "InputPage");
            m_Root->WidthMode = NoxUI::UISizeMode::Fill;
            m_Rebuild = true;
        }
        if (m_Rebuild)
            Rebuild();
        // (Project Settings builds its pages again now and then: the root moves into the new Input page)
        if (NoxUI::UIElement* parent = m_Root->GetParent())
            parent->RemoveChild(m_Root);
        return m_Root;
    }

    uint64_t InputSettingsPage::SelectedContext()
    {
        const ProjectConfig* config = Config();
        if (!config)
            return 0;
        if (m_Selected && IsDefaultContext(*config, m_Selected) && LoadContext(m_Selected))
            return m_Selected;
        m_Selected = 0;
        for (const auto& entry : config->InputContexts)
            if (LoadContext(entry.Context))
                return m_Selected = entry.Context;
        return 0;
    }

    void InputSettingsPage::Rebuild()
    {
        m_Rebuild = false;
        if (!m_Root)
            return;
        m_Root->ClearChildren();
        if (!Config())
            return;
        SelectedContext();
        BuildTabs(*m_Root);
        BuildAddAction(*m_Root);
        if (!m_Message.empty())
        {
            auto message = ClassLabel(m_Message, "InputMessage");
            message->WordWrap = true;
            message->WidthMode = NoxUI::UISizeMode::Fill;
            m_Root->AddChild(message);
        }
        const std::vector<uint64_t> actions = ProjectActions();
        if (actions.empty())
        {
            auto none = ClassLabel("No actions yet: type a name above (Jump, Move, Look) and press Enter.", "InputEmpty");
            none->WordWrap = true;
            none->WidthMode = NoxUI::UISizeMode::Fill;
            m_Root->AddChild(none);
        }
        else
        {
            m_Root->AddChild(Ref<TableLine>(new TableLine(nullptr, ColumnHeading("ACTION"), ColumnHeading("TYPE"), ColumnHeading("BINDINGS"),
                                                          nullptr, "headings")));
        }
        auto list = ClassStack(NoxUI::UIOrientation::Vertical, "InputActionList");
        list->WidthMode = NoxUI::UISizeMode::Fill;
        for (uint64_t action : actions)
            BuildAction(*list, action);
        m_Root->AddChild(list);
    }

    void InputSettingsPage::BuildTabs(NoxUI::UIStackBox& parent)
    {
        ProjectConfig* config = Config();
        // The tabs and the line under them (the open tab's underline sits on it), then the theme's space below (InputTabStrip).
        auto strip = ClassStack(NoxUI::UIOrientation::Vertical, "InputTabStrip", true);
        strip->WidthMode = NoxUI::UISizeMode::Fill;
        auto row = ClassStack(NoxUI::UIOrientation::Horizontal, "InputTabs");
        row->WidthMode = NoxUI::UISizeMode::Fill;
        for (const auto& entry : config->InputContexts)
        {
            const uint64_t context = entry.Context;
            if (!LoadContext(context))
                continue;
            Ref<ContextTab> tab(new ContextTab(DisplayName(context), context == m_Selected, [this, context]()
            {
                m_Selected = context;
                m_Rebuild = true;
            }));
            tab->Tooltip = Stem(context) + ": on from the first frame of Play and of the game.";
            row->AddChild(tab);
        }

        if (m_NamingContext)
        {
            auto field = NoxUI::MakeUI<NoxUI::UITextInput>("", "Context name, then Enter");
            field->StyleClasses = { "InputContextName" };
            field->VAlign = NoxUI::UIAlignment::Center;
            field->OnSubmit = [this](const std::string& text)
            {
                if (const uint64_t made = CreateContext(text))
                {
                    m_Selected = made;
                    m_NamingContext = false;
                }
                m_Rebuild = true;
            };
            row->AddChild(field);
            row->AddChild(IconButton("Cancel", "lucide:x", "Do not make a context", [this]() { m_NamingContext = false; m_Rebuild = true; }));
            if (m_Context)
                m_Context->SetFocus(field.get());
        }
        else
        {
            auto plus = FlatIconButton("Add Context", "lucide:plus", "A new mapping context (on from the start), or one of the project's", nullptr);
            NoxUI::UIButton* plusPtr = plus.get();
            plus->OnClick = ([this, plusPtr]()
            {
                std::vector<NoxUI::UIMenuItem> items;
                items.push_back({ "New Context", "", [this]() { m_NamingContext = true; m_Rebuild = true; } });
                const ProjectConfig* c = Config();
                bool separator = false;
                for (uint64_t context : ProjectContexts())
                {
                    if (!c || IsDefaultContext(*c, context))
                        continue;
                    if (!separator)
                    {
                        NoxUI::UIMenuItem line;
                        line.IsSeparator = true;
                        items.push_back(line);
                        separator = true;
                    }
                    items.push_back({ "Turn On " + Stem(context) + " From the Start", "", [this, context]()
                    {
                        if (ProjectConfig* cfg = Config())
                        {
                            cfg->InputContexts.push_back({ context, 0 });
                            Project::SaveActive();
                            m_Selected = context;
                            m_Rebuild = true;
                        }
                    } });
                }
                if (m_Context)
                    NoxUI::UIMenuPopup::ShowPopupMenu(*m_Context, plusPtr->GetBounds(), std::move(items));
            });
            row->AddChild(plus);
        }
        BuildContextControls(*row);
        strip->AddChild(row);
        auto line = NoxUI::MakeUI<NoxUI::UIElement>();
        line->StyleClass = "Separator";
        line->StyleClasses = { "InputTabLine" };
        line->DrawBackground = true;
        line->WidthMode = NoxUI::UISizeMode::Fill;
        strip->AddChild(line);
        parent.AddChild(strip);

        // Default entries whose asset is gone (deleted, renamed outside the editor).
        const size_t missing = static_cast<size_t>(std::count_if(config->InputContexts.begin(), config->InputContexts.end(),
            [](const ProjectInputContext& entry) { return !LoadContext(entry.Context); }));
        if (missing > 0)
        {
            auto line = ClassLabel(std::format("{} of the start contexts point to no context asset.", missing), "InputMessage");
            line->VAlign = NoxUI::UIAlignment::Center;
            Ref<NoxUI::UIButton> clean(new NoxUI::UIButton("Remove Them", [this]()
            {
                if (ProjectConfig* c = Config())
                {
                    std::erase_if(c->InputContexts, [](const ProjectInputContext& entry) { return !LoadContext(entry.Context); });
                    Project::SaveActive();
                    m_Rebuild = true;
                }
            }));
            auto missingRow = ClassStack(NoxUI::UIOrientation::Horizontal, "InputMissing");
            missingRow->AddChild(line);
            missingRow->AddChild(clean);
            parent.AddChild(missingRow);
        }
    }

    void InputSettingsPage::BuildContextControls(NoxUI::UIStackBox& row)
    {
        const uint64_t context = m_Selected;
        auto spacer = NoxUI::MakeUI<NoxUI::UIElement>();
        spacer->DrawBackground = false;
        spacer->WidthMode = NoxUI::UISizeMode::Fill;
        spacer->HitTestMode = NoxUI::UIHitTestMode::None;
        row.AddChild(spacer);
        if (!context)
            return;

        const std::string priorityHelp = "When two contexts bind the same key, the one with the higher Priority gets it first; if its action has "
                                         "Consume Input on, the lower contexts do not see that key. Ties: the one later in the tabs wins.";
        // Priority, its field and the context's menu (InputPriority: their gap).
        auto controls = ClassStack(NoxUI::UIOrientation::Horizontal, "InputPriority");
        controls->VAlign = NoxUI::UIAlignment::Center;
        auto label = ClassLabel("Priority", "InputPriorityLabel");
        label->VAlign = NoxUI::UIAlignment::Center;
        label->Tooltip = priorityHelp;
        controls->AddChild(label);
        int priority = 0;
        if (const ProjectConfig* c = Config())
            for (const auto& entry : c->InputContexts)
                if (entry.Context == context)
                    priority = entry.Priority;
        Ref<NoxUI::UIDragScalar> field(new NoxUI::UIDragScalar(static_cast<float>(priority), 0.1f));
        field->Min = -1000.0f;
        field->Max = 1000.0f;
        field->Step = 1.0f;
        field->Format = "{:.0f}";
        field->Tooltip = priorityHelp + " Drag or type a whole number.";
        field->StyleClasses = { "InputPriorityField" };
        field->VAlign = NoxUI::UIAlignment::Center;
        field->OnCommitted = [context](float value)
        {
            if (ProjectConfig* c = Config())
                for (auto& entry : c->InputContexts)
                    if (entry.Context == context)
                    {
                        entry.Priority = static_cast<int>(std::lround(value));
                        Project::SaveActive();
                    }
        };
        controls->AddChild(field);

        auto more = FlatIconButton("Context Options", "lucide:ellipsis", "Open " + Stem(context) + ", or take it off the start list", nullptr);
        NoxUI::UIButton* morePtr = more.get();
        more->OnClick = ([this, context, morePtr]()
        {
            std::vector<NoxUI::UIMenuItem> items;
            items.push_back({ "Open Context", "", [this, context]() { if (m_Hooks.OpenAsset) m_Hooks.OpenAsset(context); } });
            items.push_back({ "Not From the Start", "", [this, context]()
            {
                if (ProjectConfig* c = Config())
                {
                    std::erase_if(c->InputContexts, [context](const ProjectInputContext& entry) { return entry.Context == context; });
                    Project::SaveActive();
                    m_Rebuild = true;
                }
            } });
            items[0].Tooltip = "The " + Stem(context) + " window: every mapping with its modifiers and triggers (what this page sets, and more).";
            items[1].Tooltip = "Take " + Stem(context) + " off the start list (the asset stays; a script can still turn it on with "
                               "Input.AddMappingContext(\"" + DisplayName(context) + "\", priority)).";
            if (m_Context)
                NoxUI::UIMenuPopup::ShowPopupMenu(*m_Context, morePtr->GetBounds(), std::move(items));
        });
        controls->AddChild(more);
        row.AddChild(controls);
    }

    void InputSettingsPage::BuildAddAction(NoxUI::UIStackBox& parent)
    {
        auto field = NoxUI::MakeUI<NoxUI::UITextInput>("", "New action name");
        field->WidthMode = NoxUI::UISizeMode::Fill;
        field->VAlign = NoxUI::UIAlignment::Center;
        field->Tooltip = "Type a name and press Enter (or Add Action): makes Input/IA_<Name>.ninputaction of the type picked at the right. "
                         "Scripts read it by its name: Input.Action(\"Jump\").Triggered. The first action also makes Input/IMC_Default and "
                         "turns it on from the start.";
        auto create = [this](const std::string& text)
        {
            if (const uint64_t made = CreateAction(text, static_cast<InputValueType>(m_NewType)))
            {
                m_Open.insert(made);
                m_Message.clear();
            }
            m_Rebuild = true;
        };
        field->OnSubmit = create;

        Ref<NoxUI::UISegmentedControl> kind(new NoxUI::UISegmentedControl(
            std::vector<std::string>{ "Button", "Axis 1D", "Axis 2D", "Axis 3D" }, m_NewType, [this](int index) { m_NewType = index; }));
        kind->Tooltip = "The new action's value. Button: pressed or not (Jump). Axis 1D: one number (Zoom). Axis 2D: X and Y (Move, Look). "
                        "Axis 3D: X, Y and Z (flying).";
        kind->StyleClasses = { "InputValueKind" };
        kind->VAlign = NoxUI::UIAlignment::Center;

        NoxUI::UITextInput* fieldPtr = field.get();
        Ref<NoxUI::UIButton> add(new NoxUI::UIButton("Add Action", [fieldPtr, create]() { create(fieldPtr->Text); }));
        add->Icon = "lucide:plus";
        add->Tooltip = "Make the action named in the field, of the type picked at its right";
        add->VAlign = NoxUI::UIAlignment::Center;

        // The type and Add Action stay together; a narrow page puts them under the name field instead of squeezing the field away.
        // (InputAddRow: the gaps, the space above and below, and the width below which it stacks)
        auto typeAndAdd = ClassStack(NoxUI::UIOrientation::Horizontal, "InputAddType");
        typeAndAdd->VAlign = NoxUI::UIAlignment::Center;
        typeAndAdd->AddChild(kind);
        typeAndAdd->AddChild(add);
        auto row = ClassStack(NoxUI::UIOrientation::Horizontal, "InputAddRow", true);
        row->WidthMode = NoxUI::UISizeMode::Fill;
        row->AddChild(field);
        row->AddChild(typeAndAdd);
        parent.AddChild(row);
    }

    void InputSettingsPage::BuildAction(NoxUI::UIStackBox& parent, uint64_t action)
    {
        const Ref<InputActionAsset> actionAsset = LoadAction(action);
        if (!actionAsset)
            return;
        const InputValueType type = actionAsset->Data.ValueType;
        const std::string name = DisplayName(action);
        const uint64_t context = m_Selected;
        const Ref<InputMappingContextAsset> contextAsset = LoadContext(context);
        const bool open = m_Open.contains(action);

        // One row of the table (concept F): the chevron, the name, the type, the keys, the row's menu. An open row is a rounded
        // block (InputAction.open: the "RowOpen" grey) with the action's settings in two columns under it; its controls take the
        // theme's "inset" look (concept F: fields and the type's well a step darker, key chips and "+" a step lighter).
        auto block = ClassStack(NoxUI::UIOrientation::Vertical, "InputAction", true);
        block->StyleVariant = open ? "open" : "";
        block->WidthMode = NoxUI::UISizeMode::Fill;
        block->DrawBackground = open;

        auto chevron = FlatIconButton(open ? "Close" : "Open", open ? "lucide:chevron-down" : "lucide:chevron-right",
                                      open ? "Hide its settings" : "Show its settings", [this, action]()
        {
            if (!m_Open.erase(action))
                m_Open.insert(action);
            m_Rebuild = true;
        });
        auto title = ClassLabel(name, "InputActionName");
        title->VAlign = NoxUI::UIAlignment::Center;
        title->Elide = NoxUI::UITextElide::End;
        title->Tooltip = Stem(action) + " (" + AssetManager::GetMetadata(action).FilePath.generic_string() + ")";
        auto typeLabel = ClassLabel(TypeLabel(type), "InputActionType");
        typeLabel->VAlign = NoxUI::UIAlignment::Center;
        typeLabel->Elide = NoxUI::UITextElide::End;
        typeLabel->Tooltip = std::format("In a script: Input.Action(\"{}\"){} (change the type in the row's settings).", name, ScriptMember(type));

        // The keys this context binds to the action.
        auto chips = NoxUI::MakeUI<NoxUI::UIWrapBox>();
        chips->StyleClass = "InputKeys";
        chips->WidthMode = NoxUI::UISizeMode::Fill;
        chips->VAlign = NoxUI::UIAlignment::Center;
        if (contextAsset)
        {
            const auto& mappings = contextAsset->Data.Mappings;
            for (size_t i = 0; i < mappings.size(); ++i)
            {
                const InputKeyMapping& mapping = mappings[i];
                if (mapping.Action != action)
                    continue;
                bool custom = false;
                const InputKeyDirection direction = DirectionOfModifiers(mapping.Modifiers, &custom);
                const bool takesDirection = KeyTakesDirection(mapping.BoundKey, type);
                Ref<NoxUI::UIKeyChip> chip(new NoxUI::UIKeyChip(KeyDisplayName(mapping.BoundKey)));
                chip->Icon = custom ? "lucide:sliders-horizontal" : (takesDirection ? DirectionIcon(direction) : DeviceIcon(mapping.BoundKey));
                std::string tip = std::string(KeyName(mapping.BoundKey));
                if (custom)
                    tip += ": has modifiers of its own (Open Context to see them).";
                else if (takesDirection)
                    tip += std::format(": pushes {} {}.", name, DirectionName(direction));
                tip += " Click to change it; the x removes it.";
                if (m_ListenAction == action && m_ListenReplace == static_cast<int>(i))
                {
                    chip->SetText("Press a key");
                    chip->StyleVariant = "on";
                }
                chip->Tooltip = tip;
                const Key boundKey = mapping.BoundKey;
                chip->OnRemove = [this, context, action, i, boundKey]()
                {
                    EditContext(context, [action, i, boundKey](InputMappingContextData& data)
                    {
                        if (i < data.Mappings.size() && data.Mappings[i].Action == action && data.Mappings[i].BoundKey == boundKey)
                            data.Mappings.erase(data.Mappings.begin() + static_cast<std::ptrdiff_t>(i));
                    });
                };
                NoxUI::UIKeyChip* chipPtr = chip.get();
                chip->OnClick = ([this, context, action, i, type, takesDirection, chipPtr]()
                {
                    std::vector<NoxUI::UIMenuItem> items;
                    if (takesDirection)
                    {
                        for (const auto& [choice, label] : DirectionChoices(type))
                        {
                            items.push_back({ label, "", [this, context, action, i, choice]()
                            {
                                EditContext(context, [action, i, choice](InputMappingContextData& data)
                                {
                                    if (i < data.Mappings.size() && data.Mappings[i].Action == action)
                                    {
                                        InputKeyMapping& m = data.Mappings[i];
                                        const InputKeyDirection old = DirectionOfModifiers(m.Modifiers);
                                        m.Modifiers = WithDirection(m.Modifiers, choice);
                                        // (a rebindable key's name follows its direction: "Move Up")
                                        if (!m.PlayerMappableName.empty() && m.PlayerMappableName.ends_with(std::string(DirectionName(old))))
                                            m.PlayerMappableName = MappableNameFor(StripInputPrefix(Stem(action)), choice);
                                    }
                                });
                            } });
                        }
                        NoxUI::UIMenuItem line;
                        line.IsSeparator = true;
                        items.push_back(line);
                    }
                    items.push_back({ "Change Key", "", [this, action, i]() { StartListening(action, static_cast<int>(i)); } });
                    if (m_Context)
                        NoxUI::UIMenuPopup::ShowPopupMenu(*m_Context, chipPtr->GetBounds(), std::move(items));
                });
                chips->AddChild(chip);
            }
        }

        if (m_ListenAction == action && m_ListenReplace < 0)
        {
            // Listening: keys and gamepad inputs are read as they are pressed; the mouse by these buttons (a click in the page is a
            // mouse press too).
            Ref<NoxUI::UIKeyChip> waiting(new NoxUI::UIKeyChip("Press a key, button or stick"));
            waiting->StyleVariant = "on";
            waiting->AutoIcon = false;
            waiting->Tooltip = "Keyboard keys and gamepad buttons, triggers and sticks are read as you press them. Esc cancels.";
            chips->AddChild(waiting);
            auto pick = [this](const std::string& text, Key key)
            {
                Ref<NoxUI::UIButton> button(new NoxUI::UIButton(text, [this, key]() { BindKey(key); }));
                button->AutoIcon = false;
                button->Icon = "lucide:mouse";
                button->StyleClasses = { "InputMousePick" };
                return button;
            };
            chips->AddChild(pick("Left Click", Key::MouseLeft));
            chips->AddChild(pick("Right Click", Key::MouseRight));
            chips->AddChild(pick("Middle Click", Key::MouseMiddle));
            if (type == InputValueType::Axis2D || type == InputValueType::Axis3D)
                chips->AddChild(pick("Mouse Move", Key::MouseXY));
            if (type == InputValueType::Axis1D || type == InputValueType::Bool)
                chips->AddChild(pick("Mouse Wheel", Key::MouseWheel));
            chips->AddChild(IconButton("Cancel", "lucide:x", "Stop listening (Esc)", [this]() { StopListening(); }));
        }
        if (!(m_ListenAction == action && m_ListenReplace < 0))
        {
            // "+" after the keys, the size of a key chip.
            auto plus = IconButton("Add Key", "lucide:plus", context ? "Bind a key: press it next (or a gamepad button or stick)"
                                                                     : "Make a context first (the + at the tabs)",
                                   [this, action]() { StartListening(action, -1); });
            plus->StyleClass = "KeyChip";
            plus->StyleClasses = { "InputAddKey" };
            plus->SetEnabled(context != 0);
            chips->AddChild(plus);
        }

        auto more = FlatIconButton("Action Options", "lucide:ellipsis", "Open " + Stem(action) + " or the context", nullptr);
        NoxUI::UIButton* morePtr = more.get();
        more->OnClick = ([this, action, context, morePtr]()
        {
            std::vector<NoxUI::UIMenuItem> items;
            items.push_back({ "Open Action", "", [this, action]() { if (m_Hooks.OpenAsset) m_Hooks.OpenAsset(action); } });
            items.back().Tooltip = "The " + Stem(action) + " window: its triggers and modifiers in full. To delete the action, delete it in "
                                   "the Content Browser (folder " + AssetManager::GetMetadata(action).FilePath.parent_path().generic_string() + ").";
            if (context)
            {
                items.push_back({ "Open Context", "", [this, context]() { if (m_Hooks.OpenAsset) m_Hooks.OpenAsset(context); } });
                items.back().Tooltip = "The " + Stem(context) + " window: every mapping with its modifiers and triggers.";
            }
            if (m_Context)
                NoxUI::UIMenuPopup::ShowPopupMenu(*m_Context, morePtr->GetBounds(), std::move(items));
        });
        block->AddChild(Ref<TableLine>(new TableLine(chevron, title, typeLabel, chips, more)));

        if (open)
        {
            // (InputActionDetails: under the name column -- its left padding is the table's chevron_width + column_gap)
            auto details = ClassStack(NoxUI::UIOrientation::Vertical, "InputActionDetails", true);
            details->WidthMode = NoxUI::UISizeMode::Fill;
            NoxUI::UIPropertyRows rows(details, m_Context);
            NoxUI::UIPropertyRows::Style detailStyle;
            detailStyle.Switches = true; // switches, as on the other settings pages
            // (a very narrow page: the label above its control -- the theme's InputActionDetails metric row_stack_below)
            if (const NoxUI::UITheme* theme = m_Context ? m_Context->GetTheme().get() : nullptr)
                detailStyle.StackBelowWidth = theme->Resolve("InputActionDetails", "", NoxUI::UIState::Normal).Metric("row_stack_below", 0.0f);
            rows.SetStyle(detailStyle);
            // Under the type: two columns (concept F) -- Fires, Dead Zone and Players Can Rebind at the left, Consume Input at the right.
            // (InputActionColumns: their gap, and the width below which they are one column; InputActionColumn: the rows' gap)
            auto columns = ClassStack(NoxUI::UIOrientation::Horizontal, "InputActionColumns");
            columns->WidthMode = NoxUI::UISizeMode::Fill;
            auto leftBox = ClassStack(NoxUI::UIOrientation::Vertical, "InputActionColumn");
            leftBox->WidthMode = NoxUI::UISizeMode::Fill;
            auto rightBox = ClassStack(NoxUI::UIOrientation::Vertical, "InputActionColumn");
            rightBox->WidthMode = NoxUI::UISizeMode::Fill;
            columns->AddChild(leftBox);
            columns->AddChild(rightBox);
            NoxUI::UIPropertyRows left(leftBox, m_Context);
            left.SetStyle(detailStyle);
            NoxUI::UIPropertyRows right(rightBox, m_Context);
            right.SetStyle(detailStyle);

            Ref<NoxUI::UISegmentedControl> kind(new NoxUI::UISegmentedControl(
                std::vector<std::string>{ "Button", "Axis 1D", "Axis 2D", "Axis 3D" }, static_cast<int>(type),
                [this, action](int index)
                {
                    EditAction(action, [index](InputActionData& data) { data.ValueType = static_cast<InputValueType>(index); });
                }));
            kind->StyleClasses = { "InputValueKind" }; // (not the row's whole width)
            rows.Row("Value", kind, "Button: pressed or not (Jump). Axis 1D: one number (Zoom, Throttle). Axis 2D: X and Y (Move, Look). "
                                    "Axis 3D: X, Y and Z (flying). Scripts: .Triggered, .Value (Axis 1D), .Vector2, .Vector3.");

            details->AddChild(columns);

            left.Choice("Fires", FiresLabels(),
                [action]() { const Ref<InputActionAsset> a = LoadAction(action); return a ? FiresIndex(a->Data.Triggers) : 0; },
                [this, action](int index)
                {
                    if (index >= 5)
                        return;
                    EditAction(action, [index](InputActionData& data)
                    {
                        static const InputTriggerType types[] = { InputTriggerType::Down, InputTriggerType::Pressed, InputTriggerType::Released,
                                                                  InputTriggerType::Hold, InputTriggerType::Tap };
                        data.Triggers.clear();
                        if (index > 0)
                        {
                            InputTrigger trigger;
                            trigger.Type = types[index];
                            data.Triggers.push_back(trigger);
                        }
                    });
                },
                "When .Triggered is true. While held: every frame the key is down. When pressed: once as it goes down. When released: once "
                "as it is let go. After holding: once after it is held half a second. On a tap: when it is let go within 0.2 s. Times and "
                "more kinds: Open Action.");

            // The sticks' dead zone: on this context's analog keys for the action (their own Dead Zone modifier).
            const bool hasAnalog = contextAsset && std::any_of(contextAsset->Data.Mappings.begin(), contextAsset->Data.Mappings.end(),
                [action](const InputKeyMapping& m) { return m.Action == action && GetKeyKind(m.BoundKey) != KeyKind::Button &&
                                                            GetKeyDevice(m.BoundKey) == KeyDevice::Gamepad; });
            if (hasAnalog)
            {
                left.Slider("Dead Zone",
                    [context, action]()
                    {
                        if (const Ref<InputMappingContextAsset> c = LoadContext(context))
                            for (const InputKeyMapping& m : c->Data.Mappings)
                                if (m.Action == action && GetKeyDevice(m.BoundKey) == KeyDevice::Gamepad && GetKeyKind(m.BoundKey) != KeyKind::Button)
                                    for (const InputModifier& modifier : m.Modifiers)
                                        if (modifier.Type == InputModifierType::DeadZone)
                                            return modifier.Lower;
                        return 0.0f;
                    },
                    [this, context, action](float value)
                    {
                        EditContext(context, [action, value](InputMappingContextData& data)
                        {
                            for (InputKeyMapping& m : data.Mappings)
                            {
                                if (m.Action != action || GetKeyDevice(m.BoundKey) != KeyDevice::Gamepad || GetKeyKind(m.BoundKey) == KeyKind::Button)
                                    continue;
                                auto it = std::find_if(m.Modifiers.begin(), m.Modifiers.end(),
                                                       [](const InputModifier& x) { return x.Type == InputModifierType::DeadZone; });
                                if (value <= 0.001f)
                                {
                                    if (it != m.Modifiers.end())
                                        m.Modifiers.erase(it);
                                }
                                else if (it != m.Modifiers.end())
                                    it->Lower = value;
                                else
                                {
                                    InputModifier deadZone;
                                    deadZone.Lower = value;
                                    if (GetKeyKind(m.BoundKey) == KeyKind::Axis1D)
                                        deadZone.DeadZone = InputDeadZoneKind::Axial;
                                    m.Modifiers.push_back(deadZone);
                                }
                            }
                        });
                    },
                    0.0f, 0.9f, "{:.2f}", "How far a stick must move before it counts (its drift at rest reads 0). 0: none.");
            }

            right.Check("Consume Input",
                [action]() { const Ref<InputActionAsset> a = LoadAction(action); return a && a->Data.ConsumeInput; },
                [this, action](bool value) { EditAction(action, [value](InputActionData& data) { data.ConsumeInput = value; }); },
                "On: while this action uses a key, contexts with a lower Priority do not see that key.");

            left.Check("Players Can Rebind",
                [context, action]()
                {
                    if (const Ref<InputMappingContextAsset> c = LoadContext(context))
                        for (const InputKeyMapping& m : c->Data.Mappings)
                            if (m.Action == action && !m.PlayerMappableName.empty())
                                return true;
                    return false;
                },
                [this, context, action, type](bool value)
                {
                    const std::string base(StripInputPrefix(Stem(action)));
                    EditContext(context, [action, type, value, base](InputMappingContextData& data)
                    {
                        for (InputKeyMapping& m : data.Mappings)
                        {
                            if (m.Action != action)
                                continue;
                            const InputKeyDirection direction = KeyTakesDirection(m.BoundKey, type) ? DirectionOfModifiers(m.Modifiers) : InputKeyDirection::None;
                            m.PlayerMappableName = value ? MappableNameFor(base, direction) : std::string();
                        }
                    });
                },
                "On: a game's controls menu can change these keys (Input.Rebind), by the names \"" + name + "\" or, for a key that "
                "pushes an axis, \"" + name + " Up\" / \"Down\" / \"Left\" / \"Right\". Players' choices are saved per player.");

            NoxUI::UIPropertyRows notes(details, m_Context);
            notes.Note(std::format("In a script: Input.Action(\"{}\"){}", name, ScriptMember(type)));
            block->AddChild(details);
        }
        parent.AddChild(block);
    }

    bool InputSettingsPage::EditContext(uint64_t context, const std::function<void(InputMappingContextData&)>& edit)
    {
        if (m_Hooks.HasUnsavedEditor && m_Hooks.HasUnsavedEditor(context))
        {
            m_Message = Stem(context) + " has unsaved changes in its window: save or close it there, then change it here.";
            m_Rebuild = true;
            return false;
        }
        const Ref<InputMappingContextAsset> asset = LoadContext(context);
        if (!asset)
            return false;
        edit(asset->Data);
        if (!InputAssetIO::SaveContext(AssetFile(context), asset->Data))
            m_Message = "Could not write " + AssetFile(context).generic_string() + ".";
        else
            m_Message.clear();
        if (m_Hooks.AssetWritten)
            m_Hooks.AssetWritten(context);
        m_Rebuild = true;
        return true;
    }

    bool InputSettingsPage::EditAction(uint64_t action, const std::function<void(InputActionData&)>& edit)
    {
        if (m_Hooks.HasUnsavedEditor && m_Hooks.HasUnsavedEditor(action))
        {
            m_Message = Stem(action) + " has unsaved changes in its window: save or close it there, then change it here.";
            m_Rebuild = true;
            return false;
        }
        const Ref<InputActionAsset> asset = LoadAction(action);
        if (!asset)
            return false;
        edit(asset->Data);
        if (!InputAssetIO::SaveAction(AssetFile(action), asset->Data))
            m_Message = "Could not write " + AssetFile(action).generic_string() + ".";
        else
            m_Message.clear();
        if (m_Hooks.AssetWritten)
            m_Hooks.AssetWritten(action);
        m_Rebuild = true;
        return true;
    }

    void InputSettingsPage::StartListening(uint64_t action, int replaceIndex)
    {
        m_ListenAction = action;
        m_ListenReplace = replaceIndex;
        m_ListenFrame = m_Frame;
        m_Rebuild = true;
    }

    void InputSettingsPage::StopListening()
    {
        m_ListenAction = 0;
        m_ListenReplace = -1;
        m_Rebuild = true;
    }

    void InputSettingsPage::BindKey(Key pressed)
    {
        const uint64_t action = m_ListenAction;
        const int replace = m_ListenReplace;
        StopListening();
        const uint64_t context = m_Selected;
        const Ref<InputActionAsset> actionAsset = LoadAction(action);
        if (!actionAsset || !context || pressed == Key::None)
            return;
        const InputValueType type = actionAsset->Data.ValueType;
        const Key key = KeyToBind(pressed, type);
        const std::string base(StripInputPrefix(Stem(action)));
        if (const Ref<InputMappingContextAsset> c = LoadContext(context))
        {
            for (size_t i = 0; i < c->Data.Mappings.size(); ++i)
            {
                const InputKeyMapping& m = c->Data.Mappings[i];
                if (m.Action == action && m.BoundKey == key && static_cast<int>(i) != replace)
                {
                    m_Message = std::format("{} is already bound to {} in {}.", KeyDisplayName(key), base, Stem(context));
                    m_Rebuild = true;
                    return;
                }
            }
        }
        EditContext(context, [&](InputMappingContextData& data)
        {
            const bool rebindable = std::any_of(data.Mappings.begin(), data.Mappings.end(),
                                                [action](const InputKeyMapping& m) { return m.Action == action && !m.PlayerMappableName.empty(); });
            if (replace >= 0 && static_cast<size_t>(replace) < data.Mappings.size() && data.Mappings[static_cast<size_t>(replace)].Action == action)
            {
                InputKeyMapping& m = data.Mappings[static_cast<size_t>(replace)];
                m.BoundKey = key;
                // A key that pushes no way (a stick) keeps no direction; one that does keeps the old one.
                if (!KeyTakesDirection(key, type))
                    m.Modifiers = WithDirection(m.Modifiers, InputKeyDirection::None);
                return;
            }
            InputKeyMapping mapping;
            mapping.Action = action;
            mapping.BoundKey = key;
            mapping.Modifiers = ModifiersForNewKey(key, type);
            if (rebindable)
                mapping.PlayerMappableName = MappableNameFor(base, KeyTakesDirection(key, type) ? DefaultDirection(key, type) : InputKeyDirection::None);
            data.Mappings.push_back(std::move(mapping));
        });
    }

    uint64_t InputSettingsPage::CreateAction(const std::string& typed, InputValueType type)
    {
        EditorAssetManager* assets = Assets();
        ProjectConfig* config = Config();
        if (!assets || !config)
            return 0;
        const std::string name = SanitizeInputName(typed);
        if (name.empty())
        {
            m_Message = "Type the action's name: letters and digits (Jump, Move, Look).";
            return 0;
        }
        for (uint64_t existing : ProjectActions())
        {
            if (InputNameMatch(Stem(existing), name) > 0)
            {
                m_Message = std::format("There is already an action {} ({}).", DisplayName(existing),
                                        AssetManager::GetMetadata(existing).FilePath.generic_string());
                return 0;
            }
        }
        const std::filesystem::path relative = std::filesystem::path("Input") / ("IA_" + name + ".ninputaction");
        const std::filesystem::path absolute = Project::GetActiveAssetDirectory() / relative;
        std::error_code error;
        std::filesystem::create_directories(absolute.parent_path(), error);
        InputActionData data;
        data.ValueType = type;
        if (std::filesystem::exists(absolute) || !InputAssetIO::SaveAction(absolute, data))
        {
            m_Message = "Could not make " + relative.generic_string() + ".";
            return 0;
        }
        const uint64_t handle = assets->RegisterExistingFile(relative, AssetType::InputAction);
        NOX_CORE_INFO("Project Settings > Input: made the action {}", relative.generic_string());
        // A first context, turned on from the start, so the action's keys work in Play at once.
        if (!SelectedContext())
            if (const uint64_t context = CreateContext("Default"))
                m_Selected = context;
        if (m_Hooks.AssetsCreated)
            m_Hooks.AssetsCreated();
        return handle;
    }

    uint64_t InputSettingsPage::CreateContext(const std::string& typed)
    {
        EditorAssetManager* assets = Assets();
        ProjectConfig* config = Config();
        if (!assets || !config)
            return 0;
        const std::string name = SanitizeInputName(typed);
        if (name.empty())
        {
            m_Message = "Type the context's name: letters and digits (Default, Vehicle, Menu).";
            return 0;
        }
        for (uint64_t existing : ProjectContexts())
        {
            if (InputNameMatch(Stem(existing), name) > 0)
            {
                // An existing context of that name: turned on from the start rather than made twice.
                if (!IsDefaultContext(*config, existing))
                {
                    config->InputContexts.push_back({ existing, 0 });
                    Project::SaveActive();
                }
                return existing;
            }
        }
        const std::filesystem::path relative = std::filesystem::path("Input") / ("IMC_" + name + ".ninputcontext");
        const std::filesystem::path absolute = Project::GetActiveAssetDirectory() / relative;
        std::error_code error;
        std::filesystem::create_directories(absolute.parent_path(), error);
        if (std::filesystem::exists(absolute) || !InputAssetIO::SaveContext(absolute, InputMappingContextData{}))
        {
            m_Message = "Could not make " + relative.generic_string() + ".";
            return 0;
        }
        const uint64_t handle = assets->RegisterExistingFile(relative, AssetType::InputMappingContext);
        config->InputContexts.push_back({ handle, 0 });
        Project::SaveActive();
        NOX_CORE_INFO("Project Settings > Input: made the context {} (on from the start)", relative.generic_string());
        if (m_Hooks.AssetsCreated)
            m_Hooks.AssetsCreated();
        return handle;
    }

    void InputSettingsPage::Update()
    {
        ++m_Frame;
        if (m_ListenAction && m_Frame > m_ListenFrame + 1)
        {
            const Key pressed = Input::GetDevices().FirstPressedKey();
            // (mouse buttons: every click in the page is one -- the mouse has its own buttons while listening)
            if (pressed != Key::None && GetKeyDevice(pressed) != KeyDevice::Mouse)
            {
                if (pressed == Key::Escape)
                    StopListening();
                else
                    BindKey(pressed);
            }
        }
        if (m_Rebuild && m_Root)
            Rebuild();
    }
}
