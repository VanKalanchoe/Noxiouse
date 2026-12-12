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
                const NoxUI::UIRect& b = GetBounds();
                const float inset = std::min(10.0f, b.Width() * 0.2f);
                drawList.AddRoundedRect({ b.Min.x + inset, b.Max.y - 2.0f }, { b.Max.x - inset, b.Max.y },
                                        theme.GetToken("Accent", { 1.0f, 1.0f, 1.0f, 1.0f }), glm::vec4(1.0f));
            }
        };

        // The table's columns (concept F): the chevron, ACTION, TYPE, then BINDINGS to the right edge, then the row's menu. The name
        // column narrows with the page (110 to 190 px); a page too narrow for the type column leaves it out (the open row shows it).
        constexpr float kChevronWidth = 30.0f;
        constexpr float kColumnGap = 8.0f;
        constexpr float kMinNameWidth = 110.0f;
        constexpr float kNameWidth = 190.0f;
        constexpr float kTypeWidth = 110.0f;
        constexpr float kTypeColumnFrom = 600.0f; // the row's width from which TYPE shows
        constexpr float kMenuWidth = 30.0f;

        // One line of the table: up to five cells (chevron, name, type, bindings, menu; any may be null) at the table's column widths,
        // each centred on the line's height. The headings and every action row use it, so their columns always line up.
        class TableLine : public NoxUI::UIElement
        {
        public:
            TableLine(Ref<NoxUI::UIElement> lead, Ref<NoxUI::UIElement> name, Ref<NoxUI::UIElement> type, Ref<NoxUI::UIElement> bindings,
                      Ref<NoxUI::UIElement> menu)
                : m_Cells{ lead, name, type, bindings, menu }
            {
                WidthMode = NoxUI::UISizeMode::Fill;
                HeightMode = NoxUI::UISizeMode::Auto;
                DrawBackground = false;
                for (const auto& cell : m_Cells)
                    if (cell)
                        AddChild(cell);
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
                return { kChevronWidth + kNameWidth + kTypeWidth + kMenuWidth + 4.0f * kColumnGap + Padding.Horizontal(), height + Padding.Vertical() };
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
                        x += widths[i] + kColumnGap;
                }
            }

        private:
            std::array<float, 5> Widths(float width) const
            {
                const bool type = width >= kTypeColumnFrom;
                const float name = std::clamp(width * 0.24f, kMinNameWidth, kNameWidth);
                const float fixed = kChevronWidth + name + (type ? kTypeWidth : 0.0f) + kMenuWidth + (type ? 4.0f : 3.0f) * kColumnGap;
                return { kChevronWidth, name, type ? kTypeWidth : 0.0f, std::max(0.0f, width - fixed), kMenuWidth };
            }

            std::array<Ref<NoxUI::UIElement>, 5> m_Cells;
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

        Ref<NoxUI::UIButton> IconButton(const std::string& text, const char* icon, const std::string& tooltip, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> button(new NoxUI::UIButton(text, std::move(onClick)));
            button->Icon = icon;
            button->IconReplacesText = true;
            button->Tooltip = tooltip;
            button->WidthMode = NoxUI::UISizeMode::Fixed;
            button->HeightMode = NoxUI::UISizeMode::Fixed;
            button->FixedSize = { 34.0f, 34.0f };
            button->Padding = NoxUI::UIThickness::All(0.0f);
            button->VAlign = NoxUI::UIAlignment::Center;
            return button;
        }

        // An icon button without a fill of its own (a row's chevron and menu, the tabs' +): it shows on mouse over.
        Ref<NoxUI::UIButton> FlatIconButton(const std::string& text, const char* icon, const std::string& tooltip, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> button = IconButton(text, icon, tooltip, std::move(onClick));
            button->StyleClass = "MenuTrigger";
            button->FixedSize = { 30.0f, 30.0f };
            return button;
        }

        // The table's column headings: small capitals in the faint text colour.
        Ref<NoxUI::UILabel> ColumnHeading(const std::string& text, float width)
        {
            auto label = NoxUI::Label(text, 13.0f).TextColor("TextFaint").Font("SemiBold").VAlign(NoxUI::UIAlignment::Center).Get();
            if (width > 0.0f)
            {
                label->WidthMode = NoxUI::UISizeMode::Fixed;
                label->FixedSize = { width, 0.0f };
            }
            return label;
        }
    }

    const Ref<NoxUI::UIStackBox>& InputSettingsPage::GetRoot(NoxUI::UIContext* context)
    {
        m_Context = context;
        if (!m_Root)
        {
            m_Root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 10.0f);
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
            auto message = NoxUI::Label(m_Message, 15.0f).TextColor("Warning").Get();
            message->WordWrap = true;
            message->WidthMode = NoxUI::UISizeMode::Fill;
            m_Root->AddChild(message);
        }
        const std::vector<uint64_t> actions = ProjectActions();
        if (actions.empty())
        {
            auto none = NoxUI::Label("No actions yet: type a name above (Jump, Move, Look) and press Enter.", 15.0f).TextColor("TextMuted").Get();
            none->WordWrap = true;
            none->WidthMode = NoxUI::UISizeMode::Fill;
            m_Root->AddChild(none);
        }
        else
        {
            Ref<TableLine> headings(new TableLine(nullptr, ColumnHeading("ACTION", 0.0f), ColumnHeading("TYPE", 0.0f),
                                                  ColumnHeading("BINDINGS", 0.0f), nullptr));
            headings->Padding = NoxUI::UIThickness{ 8.0f, 4.0f, 8.0f, 0.0f };
            m_Root->AddChild(headings);
        }
        auto list = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 4.0f);
        list->WidthMode = NoxUI::UISizeMode::Fill;
        for (uint64_t action : actions)
            BuildAction(*list, action);
        m_Root->AddChild(list);
    }

    void InputSettingsPage::BuildTabs(NoxUI::UIStackBox& parent)
    {
        ProjectConfig* config = Config();
        auto row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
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
            field->WidthMode = NoxUI::UISizeMode::Fixed;
            field->FixedSize = { 240.0f, 36.0f };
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
        parent.AddChild(row);
        // The line the open tab's underline sits on.
        auto line = NoxUI::MakeUI<NoxUI::UIElement>();
        line->StyleClass = "Separator";
        line->DrawBackground = true;
        line->WidthMode = NoxUI::UISizeMode::Fill;
        line->HeightMode = NoxUI::UISizeMode::Fixed;
        line->FixedSize = { 0.0f, 1.0f };
        line->Margin = NoxUI::UIThickness{ 0.0f, -10.0f, 0.0f, 4.0f };
        parent.AddChild(line);

        // Default entries whose asset is gone (deleted, renamed outside the editor).
        const size_t missing = static_cast<size_t>(std::count_if(config->InputContexts.begin(), config->InputContexts.end(),
            [](const ProjectInputContext& entry) { return !LoadContext(entry.Context); }));
        if (missing > 0)
        {
            auto line = NoxUI::Label(std::format("{} of the start contexts point to no context asset.", missing), 15.0f).TextColor("Warning")
                            .VAlign(NoxUI::UIAlignment::Center).Get();
            Ref<NoxUI::UIButton> clean(new NoxUI::UIButton("Remove Them", [this]()
            {
                if (ProjectConfig* c = Config())
                {
                    std::erase_if(c->InputContexts, [](const ProjectInputContext& entry) { return !LoadContext(entry.Context); });
                    Project::SaveActive();
                    m_Rebuild = true;
                }
            }));
            parent.AddChild(NoxUI::HStack(10.0f, { line, clean }).Get());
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
        auto label = NoxUI::Label("Priority", 16.0f).TextColor("TextMuted").VAlign(NoxUI::UIAlignment::Center).Get();
        label->Tooltip = priorityHelp;
        label->Margin = NoxUI::UIThickness{ 0.0f, 0.0f, 6.0f, 0.0f };
        row.AddChild(label);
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
        field->WidthMode = NoxUI::UISizeMode::Fixed;
        field->HeightMode = NoxUI::UISizeMode::Fixed;
        field->FixedSize = { 64.0f, 34.0f };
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
        row.AddChild(field);

        auto more = FlatIconButton("Context Options", "lucide:ellipsis", "Open " + Stem(context) + ", or take it off the start list", nullptr);
        more->Margin = NoxUI::UIThickness{ 6.0f, 0.0f, 0.0f, 0.0f };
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
        row.AddChild(more);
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
        kind->WidthMode = NoxUI::UISizeMode::Fill;
        kind->MaxSize.x = 340.0f;
        kind->VAlign = NoxUI::UIAlignment::Center;

        NoxUI::UITextInput* fieldPtr = field.get();
        Ref<NoxUI::UIButton> add(new NoxUI::UIButton("Add Action", [fieldPtr, create]() { create(fieldPtr->Text); }));
        add->Icon = "lucide:plus";
        add->Tooltip = "Make the action named in the field, of the type picked at its right";
        add->VAlign = NoxUI::UIAlignment::Center;

        // The type and Add Action stay together; a narrow page puts them under the name field instead of squeezing the field away.
        auto typeAndAdd = NoxUI::HStack(10.0f, { kind, add }).Get();
        typeAndAdd->VAlign = NoxUI::UIAlignment::Center;
        auto row = NoxUI::HStack(10.0f, { field, typeAndAdd }).Get();
        row->WidthMode = NoxUI::UISizeMode::Fill;
        row->StackBelowWidth = 720.0f;
        row->StackedSpacing = 8.0f;
        row->Margin = NoxUI::UIThickness{ 0.0f, 4.0f, 0.0f, 6.0f };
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
        // block (the "RowOpen" grey) with the action's settings in two columns under it.
        auto block = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        block->WidthMode = NoxUI::UISizeMode::Fill;
        block->Padding = NoxUI::UIThickness{ 8.0f, 8.0f, 8.0f, open ? 14.0f : 8.0f };
        block->DrawBackground = open;
        block->InlineStyle.FillToken = "RowOpen";
        block->InlineStyle.CornerRadius = NoxUI::UICornerRadius::All(12.0f);
        // An open row is a filled block: its controls take the theme's "inset" look (concept F: fields and the type's well a step
        // darker, key chips and "+" a step lighter).
        block->ChildStyleVariant = open ? "inset" : "";

        auto chevron = FlatIconButton(open ? "Close" : "Open", open ? "lucide:chevron-down" : "lucide:chevron-right",
                                      open ? "Hide its settings" : "Show its settings", [this, action]()
        {
            if (!m_Open.erase(action))
                m_Open.insert(action);
            m_Rebuild = true;
        });
        auto title = NoxUI::Label(name, 17.0f).Font("SemiBold").VAlign(NoxUI::UIAlignment::Center).Get();
        title->Elide = NoxUI::UITextElide::End;
        title->Tooltip = Stem(action) + " (" + AssetManager::GetMetadata(action).FilePath.generic_string() + ")";
        auto typeLabel = NoxUI::Label(TypeLabel(type), 15.0f).TextColor("TextMuted").VAlign(NoxUI::UIAlignment::Center).Get();
        typeLabel->Elide = NoxUI::UITextElide::End;
        typeLabel->Tooltip = std::format("In a script: Input.Action(\"{}\"){} (change the type in the row's settings).", name, ScriptMember(type));

        // The keys this context binds to the action.
        auto chips = NoxUI::MakeUI<NoxUI::UIWrapBox>(6.0f, 6.0f);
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
                button->Padding = NoxUI::UIThickness::Symmetric(12.0f, 6.0f);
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
            plus->FixedSize = { 32.0f, 32.0f };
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
            auto details = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 10.0f);
            details->WidthMode = NoxUI::UISizeMode::Fill;
            details->Margin = NoxUI::UIThickness{ kChevronWidth + kColumnGap, 6.0f, 8.0f, 0.0f };
            NoxUI::UIPropertyRows rows(details, m_Context);
            NoxUI::UIPropertyRows::Style detailStyle;
            detailStyle.Switches = true; // switches, as on the other settings pages
            detailStyle.SliderWithField = true;
            detailStyle.GroupIndent = 24.0f;
            detailStyle.StackBelowWidth = 380.0f; // (a very narrow page: the label above its control)
            detailStyle.MinLabelWidth = 150.0f;   // (concept F: each column's labels 170 px, never squeezed below 150)
            rows.SetStyle(detailStyle);
            // Under the type: two columns (concept F) -- Fires, Dead Zone and Players Can Rebind at the left, Consume Input at the right.
            auto columns = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 40.0f);
            columns->WidthMode = NoxUI::UISizeMode::Fill;
            columns->StackBelowWidth = 820.0f; // (narrower: one column)
            columns->StackedSpacing = 8.0f;
            auto leftBox = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 8.0f);
            leftBox->WidthMode = NoxUI::UISizeMode::Fill;
            auto rightBox = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 8.0f);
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
            kind->WidthMode = NoxUI::UISizeMode::Fill; // (not the row's whole width)
            kind->MaxSize.x = 340.0f;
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
