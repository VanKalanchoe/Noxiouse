#include "LevelsPanel.h"

#include <filesystem>
#include <format>

#include "PanelChrome.h"
#include "Panels/InspectorWidgets.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Scene/SceneSerializer.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UISvgIcons.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIDropdown.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UIModal.h>
#include <NoxUI/Widgets/UIPopup.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UITextInput.h>

namespace Nox
{
    namespace
    {
        constexpr float kRadiansToDegrees = 57.29578f;

        const NoxUI::UIThemeToken kText{ "Text", { 0.996f, 0.98f, 0.925f, 1.0f } };
        const NoxUI::UIThemeToken kMuted{ "TextMuted", { 0.439f, 0.478f, 0.549f, 1.0f } };
        const NoxUI::UIThemeToken kFaint{ "TextFaint", { 0.282f, 0.31f, 0.369f, 1.0f } };
        const NoxUI::UIThemeToken kHover{ "RowHover", { 0.157f, 0.18f, 0.231f, 1.0f } };
        const NoxUI::UIThemeToken kSelected{ "RowSelected", { 0.184f, 0.208f, 0.259f, 1.0f } };
        const NoxUI::UIThemeToken kIconHover{ "Surface3", { 0.204f, 0.227f, 0.282f, 1.0f } };
        const NoxUI::UIThemeToken kCurrent{ "LevelCurrent", { 0.996f, 0.98f, 0.925f, 1.0f } };
        const NoxUI::UIThemeToken kHidden{ "LevelHidden", { 0.282f, 0.31f, 0.369f, 1.0f } };
        const NoxUI::UIThemeToken kWarning{ "Warning", { 1.0f, 0.8f, 0.4f, 1.0f } };
        const NoxUI::UIThemeToken kDanger{ "Danger", { 1.0f, 0.4f, 0.4f, 1.0f } };

        std::string LevelName(AssetHandle level)
        {
            return AssetManager::IsAssetHandleValid(level) ? AssetManager::GetMetadata(level).FilePath.stem().string() : std::string("(missing scene)");
        }

        const char* StateText(Scene::LevelState state)
        {
            return state == Scene::LevelState::Loaded ? "loaded" : state == Scene::LevelState::Loading ? "loading" : "unloaded";
        }

        Ref<NoxUI::UILabel> Muted(const std::string& text)
        {
            return PanelChrome::MutedLabel(text);
        }

        Ref<NoxUI::UIElement> FixedWidth(Ref<NoxUI::UIElement> element, float width)
        {
            element->WidthMode = NoxUI::UISizeMode::Fixed;
            element->FixedSize = { width, element->FixedSize.y > 0.0f ? element->FixedSize.y : 24.0f };
            element->VAlign = NoxUI::UIAlignment::Center;
            return element;
        }

        // A table cell of a theme class (.LevelsToggleColumn, .LevelsLoadingColumn ...: its width) holding one control.
        Ref<NoxUI::UIStackBox> Cell(const char* widthClass, Ref<NoxUI::UIElement> child = nullptr)
        {
            auto cell = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            cell->StyleClasses = { widthClass };
            cell->WidthMode = NoxUI::UISizeMode::Auto;
            cell->HeightMode = NoxUI::UISizeMode::Auto;
            cell->VAlign = NoxUI::UIAlignment::Center;
            if (child)
                cell->AddChild(std::move(child));
            return cell;
        }

        // Whether the element under the pointer is `element` or inside it.
        bool HoverWithin(const NoxUI::UIContext* context, const NoxUI::UIElement* element)
        {
            for (const NoxUI::UIElement* e = context ? context->GetHovered() : nullptr; e; e = e->GetParent())
                if (e == element)
                    return true;
            return false;
        }

        // A level's row: RowSelected while it is the current level, RowHover while the pointer is anywhere on it (its controls too).
        class LevelRow final : public NoxUI::UIStackBox
        {
        public:
            LevelRow(const NoxUI::UIContext* context) : NoxUI::UIStackBox(NoxUI::UIOrientation::Horizontal, 0.0f), m_Context(context)
            {
                StyleClass = "LevelsRow";
                PaddingFromStyle = true;
                WidthMode = NoxUI::UISizeMode::Fill;
                HeightMode = NoxUI::UISizeMode::Auto;
                HitTestMode = NoxUI::UIHitTestMode::Self;
            }
            std::function<bool()> IsCurrent;
            bool Hovered() const { return HoverWithin(m_Context, this); }
        protected:
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect b = GetBounds();
                if (IsCurrent && IsCurrent())
                    d.AddRoundedRect(b.Min, b.Max, kSelected.Get());
                else if (Hovered())
                    d.AddRoundedRect(b.Min, b.Max, kHover.Get());
                NoxUI::UIStackBox::OnPaint(d, theme);
            }
        private:
            const NoxUI::UIContext* m_Context;
        };

        // An icon in a level's row: a switch (Visible: eye / eye-off; Locked: lock / lock-open), Remove (trash), or a column's
        // heading. Text while on or under the pointer, TextMuted otherwise, TextFaint when it cannot be used.
        class RowIcon final : public NoxUI::UIElement
        {
        public:
            RowIcon(std::function<std::string()> icon, std::string tooltip, std::function<void()> onClick = {})
                : Icon(std::move(icon)), OnClick(std::move(onClick))
            {
                Tooltip = std::move(tooltip);
                FixedSize = { 26.0f, 26.0f };
                WidthMode = NoxUI::UISizeMode::Fixed;
                HeightMode = NoxUI::UISizeMode::Fixed;
                VAlign = NoxUI::UIAlignment::Center;
                HitTestMode = NoxUI::UIHitTestMode::Self;
                Interactive = static_cast<bool>(OnClick);
            }
            std::function<std::string()> Icon;
            std::function<void()> OnClick;
            std::function<bool()> On;   // drawn in Text (locked, visible)
            std::function<bool()> Show; // drawn at all (Remove: on the hovered and the current row)

            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 1 && OnClick && IsEnabled() && (!Show || Show()) && GetBounds().Contains(e.Position))
                {
                    OnClick();
                    return true;
                }
                return NoxUI::UIElement::OnPointerUp(e);
            }
        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return FixedSize; }
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
            {
                if (Show && !Show())
                    return;
                const NoxUI::UIRect b = GetBounds();
                const bool hovered = OnClick && IsEnabled() && NoxUI::HasState(GetState(), NoxUI::UIState::Hovered);
                if (hovered)
                    d.AddRoundedRect(b.Min, b.Max, kIconHover.Get(), glm::vec4(4.0f));
                const glm::vec4 color = !IsEnabled() ? glm::vec4(kFaint.Get()) : (hovered || (On && On())) ? glm::vec4(kText.Get()) : glm::vec4(kMuted.Get());
                const float half = 8.0f;
                const NoxUI::UIVec2 c{ (b.Min.x + b.Max.x) * 0.5f, (b.Min.y + b.Max.y) * 0.5f };
                NoxUI::UISvgIcons::Get().Draw(d, Icon ? Icon() : std::string(), { c.x - half, c.y - half }, { c.x + half, c.y + half }, color);
            }
        };

        // The Current column: a radio dot (the current level filled); faded where a level cannot be current.
        class RadioDot final : public NoxUI::UIElement
        {
        public:
            RadioDot(std::function<bool()> on, std::function<void()> onClick, std::string tooltip) : On(std::move(on)), OnClick(std::move(onClick))
            {
                Tooltip = std::move(tooltip);
                FixedSize = { 26.0f, 26.0f };
                WidthMode = NoxUI::UISizeMode::Fixed;
                HeightMode = NoxUI::UISizeMode::Fixed;
                VAlign = NoxUI::UIAlignment::Center;
                HitTestMode = NoxUI::UIHitTestMode::Self;
                Interactive = true;
            }
            std::function<bool()> On;
            std::function<void()> OnClick;

            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 1 && OnClick && IsEnabled() && GetBounds().Contains(e.Position))
                {
                    OnClick();
                    return true;
                }
                return NoxUI::UIElement::OnPointerUp(e);
            }
        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return FixedSize; }
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
            {
                const NoxUI::UIRect b = GetBounds();
                const NoxUI::UIVec2 c{ (b.Min.x + b.Max.x) * 0.5f, (b.Min.y + b.Max.y) * 0.5f };
                const bool on = On && On();
                const bool hovered = IsEnabled() && NoxUI::HasState(GetState(), NoxUI::UIState::Hovered);
                const glm::vec4 ring = on ? glm::vec4(kCurrent.Get()) : !IsEnabled() ? glm::vec4(kFaint.Get()) : hovered ? glm::vec4(kText.Get()) : glm::vec4(kMuted.Get());
                const float r = 7.0f;
                d.AddRoundedRect({ c.x - r, c.y - r }, { c.x + r, c.y + r }, glm::vec4(0.0f), glm::vec4(r), 1.5f, ring);
                if (on)
                    d.AddRoundedRect({ c.x - 3.5f, c.y - 3.5f }, { c.x + 3.5f, c.y + 3.5f }, kCurrent.Get(), glm::vec4(3.5f));
            }
        };
    }

    void LevelsPanel::Changed() const
    {
        if (m_Hooks.SceneChanged)
            m_Hooks.SceneChanged();
    }

    const Ref<NoxUI::UIElement>& LevelsPanel::BuildUI(NoxUI::UIContext* context)
    {
        // Theme classes: MaterialEditorRoot (lines between the parts), ToolStrip / ToolGroup / ToolButton, LevelsHeader / LevelsHeading
        // (the column headings), LevelsRow (a level), LevelsName / LevelsNameCurrent, .LevelsToggleColumn / .LevelsLoadingColumn /
        // .LevelsPlacementColumn / .LevelsPlacementIconColumn (the columns' widths), PanelFooter (the warning and the last message).
        using namespace PanelChrome;
        m_Context = context;
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "MaterialEditorRoot";
        root->DrawBackground = true;
        root->PaddingFromStyle = true;
        m_Root = root;
        std::function<Ref<Scene>()> getScene = m_Hooks.ActiveScene;

        // ---- The tool strip: Add Existing Level, New Level | Move Selection to Current ----
        {
            auto strip = Row("ToolStrip");
            Ref<NoxUI::UIButton> addExisting = ToolButton("Add Existing Level", "lucide:folder-plus",
                "Add Existing Level: a scene made on its own, edited here together with this one (it keeps its own file)", false, {});
            NoxUI::UIButton* addRaw = addExisting.get();
            addExisting->OnClick = [this, getScene, addRaw]()
            {
                const Ref<Scene> s = getScene ? getScene() : nullptr;
                auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
                if (!s || !assets || !m_Context)
                    return;
                const AssetHandle openScene = m_Hooks.OpenScene ? m_Hooks.OpenScene() : AssetHandle(0);
                std::vector<NoxUI::UIMenuItem> items;
                for (const auto& [handle, metadata] : assets->GetAssetRegistry())
                {
                    if (metadata.Type != AssetType::Scene || handle == openScene || s->FindSubLevel(handle))
                        continue;
                    const AssetHandle h = handle;
                    const std::string stem = metadata.FilePath.stem().string();
                    items.push_back({ stem, "", [this, getScene, h, stem]()
                    {
                        const Ref<Scene> target = getScene();
                        const bool added = target && target->AddSubLevel(h);
                        if (m_Message)
                            m_Message->Text = added ? "Added " + stem : "Could not add " + stem + " (see the log)";
                        if (added)
                            Changed();
                    }, false, true, false, false, metadata.FilePath.generic_string() });
                }
                if (items.empty())
                    items.push_back({ "No other scenes in the project", "", {}, false, false, false, true });
                NoxUI::UIMenuPopup::ShowPopupMenu(*m_Context, addRaw->GetBounds(), std::move(items));
            };
            Ref<NoxUI::UIButton> newLevel = ToolButton("New Level", "lucide:file-plus",
                "New Level: makes an empty scene file next to the open scene, adds it as a sub-level and makes it the current level", false,
                [this]() { ShowNewLevelDialog(); });
            strip->AddChild(ToolGroup({ addExisting, newLevel }));

            Ref<NoxUI::UIButton> move = ToolButton("Move Selection to Current", "lucide:arrow-right-to-line", "", false, [this, getScene]()
            {
                const Ref<Scene> s = getScene ? getScene() : nullptr;
                const std::vector<Entity> selection = m_Hooks.Selection ? m_Hooks.Selection() : std::vector<Entity>{};
                if (!s || selection.empty())
                    return;
                s->MoveToLevel(selection, s->GetCurrentLevel());
                Changed();
            });
            NoxUI::AppendSync(*move, [this, raw = move.get(), getScene]()
            {
                const bool any = m_Hooks.Selection && !m_Hooks.Selection().empty();
                raw->SetEnabled(any);
                const Ref<Scene> s = getScene ? getScene() : nullptr;
                const AssetHandle current = s ? s->GetCurrentLevel() : AssetHandle(0);
                std::string tip = "Move Selection to Current: the selected entities (with their parents and children: a tree stays in one level) "
                                  "into the current level (" + (current != 0 ? LevelName(current) : std::string("the persistent level")) + ")";
                if (raw->Tooltip != tip)
                    raw->Tooltip = std::move(tip);
            });
            strip->AddChild(ToolGroup({ move }));
            strip->VeilWhenDisabled = true; // (Play / Simulate: greyed out; set in Rebuild)
            m_Strip = strip;
            root->AddChild(strip);
        }

        // ---- The levels table ----
        auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
        scroll->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->HeightMode = NoxUI::UISizeMode::Fill;
        scroll->ChildSpacing = 0.0f;
        root->AddChild(scroll);
        m_Body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_Body->WidthMode = NoxUI::UISizeMode::Fill;
        m_Body->HeightMode = NoxUI::UISizeMode::Auto;
        scroll->AddChild(m_Body);

        // ---- The footer: the never-saved warning, the last message (Added ..., Created ...), the Play note ----
        {
            auto footer = Row("PanelFooter", 8.0f, false);
            Ref<RowIcon> warnIcon(new RowIcon([]() { return std::string("lucide:triangle-alert"); }, ""));
            warnIcon->On = []() { return true; };
            Ref<NoxUI::UILabel> warning = Muted("The scene was never saved: save it to keep its sub-level list.");
            warning->UseColorOverride = true;
            warning->ColorOverride = kWarning.Get();
            m_Message = Muted("");
            footer->AddChild(warnIcon);
            footer->AddChild(warning);
            footer->AddChild(m_Message);
            std::function<bool()> editing = m_Hooks.Editing;
            NoxUI::AppendSync(*footer, [this, raw = footer.get(), warnRaw = warning.get(), iconRaw = warnIcon.get(), getScene, editing]()
            {
                const Ref<Scene> s = getScene ? getScene() : nullptr;
                const bool edit = editing && editing();
                const bool warn = edit && s && !s->GetSubLevels().empty() && (!m_Hooks.OpenScene || m_Hooks.OpenScene() == 0);
                warnRaw->Visible = warn;
                iconRaw->Visible = warn;
                warnRaw->ColorOverride = kWarning.Get();
                if (!edit)
                {
                    const char* play = "Play / Simulate: Always Loaded levels are in from the start, the others follow their volumes and scripts.";
                    if (m_Message->Text != play)
                        m_Message->Text = play;
                }
                raw->Visible = warn || !m_Message->Text.empty();
            });
            m_Footer = footer;
            root->AddChild(footer);
        }

        m_Rebuild = true;
        Update();
        return m_Root;
    }

    uint64_t LevelsPanel::Signature() const
    {
        // What changes the rows themselves: the scene, its levels, edit or play, world partition.
        const Ref<Scene> scene = m_Hooks.ActiveScene ? m_Hooks.ActiveScene() : nullptr;
        uint64_t h = reinterpret_cast<uintptr_t>(scene.get()) * 0x9E3779B97F4A7C15ull;
        if (!scene)
            return h;
        h ^= (m_Hooks.Editing && m_Hooks.Editing() ? 1ull : 2ull) + (h << 6) + (h >> 2);
        h ^= (scene->IsWorldPartitioned() ? 3ull : 4ull) + (h << 6) + (h >> 2);
        for (const Scene::SubLevel& level : scene->GetSubLevels())
            h ^= static_cast<uint64_t>(level.Level) + (level.Loaded ? 7ull : 11ull) + (h << 6) + (h >> 2);
        return h;
    }

    void LevelsPanel::Update()
    {
        if (!m_Body)
            return;
        const uint64_t signature = Signature();
        if (m_Rebuild || signature != m_Signature)
        {
            m_Signature = signature;
            m_Rebuild = false;
            Rebuild();
        }
    }

    void LevelsPanel::Rebuild()
    {
        using namespace PanelChrome;
        m_Body->ClearChildren();
        const Ref<Scene> scene = m_Hooks.ActiveScene ? m_Hooks.ActiveScene() : nullptr;
        const bool editing = m_Hooks.Editing && m_Hooks.Editing();
        m_Strip->Visible = scene && !scene->IsWorldPartitioned();
        m_Strip->SetEnabled(editing);
        if (!editing && m_Message && m_Message->Text.rfind("Play", 0) != 0)
            m_Message->Text.clear();
        if (!scene || scene->IsWorldPartitioned())
        {
            auto page = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            page->StyleClass = "WorldPartitionConvert";
            page->PaddingFromStyle = true;
            page->WidthMode = NoxUI::UISizeMode::Fill;
            auto note = Muted(!scene ? "No scene" : "The scene is a world: it has no sub-levels (its cells are loaded in Window > World Partition).");
            note->WordWrap = true;
            note->WidthMode = NoxUI::UISizeMode::Fill;
            page->AddChild(note);
            m_Body->AddChild(page);
            return;
        }
        std::function<Ref<Scene>()> getScene = m_Hooks.ActiveScene;
        NoxUI::UIElement* rootRaw = m_Root.get();
        // Narrower than the theme's LevelsRow metrics narrow_below (700): the Placement column shows only its icon (the style guide:
        // tables drop their least important column first).
        const NoxUI::UITheme* theme = m_Context ? m_Context->GetTheme().get() : nullptr;
        const float narrowBelow = theme ? theme->Resolve("LevelsRow", "", NoxUI::UIState::Normal).Metric("narrow_below", 700.0f) : 700.0f;
        const auto narrow = [rootRaw, narrowBelow]() { return rootRaw->GetBounds().Width() < narrowBelow; };
        const auto placementCell = [narrow](Ref<NoxUI::UIElement> child)
        {
            Ref<NoxUI::UIStackBox> cell = Cell(".LevelsPlacementColumn", std::move(child));
            NoxUI::AppendSync(*cell, [raw = cell.get(), narrow]()
            {
                const char* width = narrow() ? ".LevelsPlacementIconColumn" : ".LevelsPlacementColumn";
                if (raw->StyleClasses.empty() || raw->StyleClasses.front() != width)
                    raw->StyleClasses = { width };
            });
            return cell;
        };

        // ---- Column headings: Current / Visible / Locked as icons (the words in their tooltips), Level, Loading, Placement ----
        {
            auto header = Row("LevelsHeader", 0.0f, false);
            const auto headingIcon = [](const char* icon, const char* tip)
            {
                return Cell(".LevelsToggleColumn", Ref<NoxUI::UIElement>(new RowIcon([icon]() { return std::string(icon); }, tip)));
            };
            header->AddChild(headingIcon("lucide:circle-dot", "Current: where new entities go"));
            header->AddChild(headingIcon("lucide:eye", "Visible"));
            header->AddChild(headingIcon("lucide:lock", "Locked"));
            auto level = Text("LEVEL", "LevelsHeading");
            level->WidthMode = NoxUI::UISizeMode::Fill;
            level->Margin.Left = 34.0f; // (over the names, past the row's level icon)
            header->AddChild(level);
            header->AddChild(Cell(".LevelsLoadingColumn", Text("LOADING", "LevelsHeading")));
            header->AddChild(placementCell(Text("PLACEMENT", "LevelsHeading")));
            header->AddChild(Cell(".LevelsToggleColumn"));
            m_Body->AddChild(header);
        }

        // ---- The persistent level: the scene itself ----
        {
            Ref<LevelRow> row(new LevelRow(m_Context));
            row->IsCurrent = [getScene]() { Ref<Scene> s = getScene(); return s && s->GetCurrentLevel() == 0; };
            Ref<RadioDot> current(new RadioDot(row->IsCurrent, [this, getScene]()
            {
                if (Ref<Scene> s = getScene())
                {
                    s->SetCurrentLevel(0);
                    Changed();
                }
            }, "Current: new entities go into it"));
            current->SetEnabled(editing);
            row->AddChild(Cell(".LevelsToggleColumn", current));
            row->AddChild(Cell(".LevelsToggleColumn"));
            row->AddChild(Cell(".LevelsToggleColumn"));
            row->AddChild(Ref<NoxUI::UIElement>(new RowIcon([]() { return std::string("lucide:earth"); }, "The persistent level: the open scene")));
            const AssetHandle openScene = m_Hooks.OpenScene ? m_Hooks.OpenScene() : AssetHandle(0);
            auto name = Text("Persistent Level", "LevelsName");
            name->Margin.Left = 8.0f;
            row->AddChild(name);
            auto scene = Muted(openScene != 0 ? LevelName(openScene) : std::string("unsaved scene"));
            scene->Margin.Left = 8.0f;
            scene->WidthMode = NoxUI::UISizeMode::Fill;
            row->AddChild(scene);
            NoxUI::UILabel* nameRaw = name.get();
            NoxUI::AppendSync(*name, [nameRaw, isCurrent = row->IsCurrent]()
            {
                const char* style = isCurrent() ? "LevelsNameCurrent" : "LevelsName";
                if (nameRaw->StyleClass != style)
                    nameRaw->StyleClass = style;
            });
            row->AddChild(Cell(".LevelsLoadingColumn", Muted("always")));
            row->AddChild(placementCell(nullptr));
            row->AddChild(Cell(".LevelsToggleColumn"));
            m_Body->AddChild(row);
        }

        for (const Scene::SubLevel& subLevel : scene->GetSubLevels())
        {
            const AssetHandle level = subLevel.Level;
            // Each row reads its level again (the list can change under it): a level gone is skipped until the rows are rebuilt.
            const auto find = [getScene, level]() -> const Scene::SubLevel*
            {
                const Ref<Scene> s = getScene();
                return s ? s->FindSubLevel(level) : nullptr;
            };
            Ref<LevelRow> row(new LevelRow(m_Context));
            row->IsCurrent = [getScene, level]() { Ref<Scene> s = getScene(); return s && s->GetCurrentLevel() == level; };
            LevelRow* rowRaw = row.get();

            Ref<RadioDot> current(new RadioDot(row->IsCurrent, [this, getScene, level]()
            {
                if (Ref<Scene> s = getScene())
                {
                    s->SetCurrentLevel(level);
                    Changed();
                }
            }, "Current: new entities go into it (a level must be loaded, visible and unlocked)"));
            row->AddChild(Cell(".LevelsToggleColumn", current));

            Ref<RowIcon> visible(new RowIcon([find]() { const Scene::SubLevel* now = find(); return std::string(!now || now->Visible ? "lucide:eye" : "lucide:eye-off"); },
                "Visible: shown in the editor. Hidden: its entities are kept aside (not drawn, lit, picked or simulated); it is still saved. In Play "
                "its loading setting decides, not this.", [this, getScene, find, level]()
            {
                const Scene::SubLevel* now = find();
                if (Ref<Scene> s = getScene(); s && now)
                {
                    s->SetSubLevelVisible(level, !now->Visible);
                    Changed();
                }
            }));
            visible->On = [find]() { const Scene::SubLevel* now = find(); return now && now->Visible; };
            visible->SetEnabled(editing);
            row->AddChild(Cell(".LevelsToggleColumn", visible));

            Ref<RowIcon> locked(new RowIcon([find]() { const Scene::SubLevel* now = find(); return std::string(now && now->Locked ? "lucide:lock" : "lucide:lock-open"); },
                "Locked: its entities cannot be selected (so not moved, edited or deleted)", [this, getScene, find, level]()
            {
                const Scene::SubLevel* now = find();
                if (Ref<Scene> s = getScene(); s && now)
                {
                    s->SetSubLevelLocked(level, !now->Locked);
                    Changed();
                }
            }));
            locked->On = [find]() { const Scene::SubLevel* now = find(); return now && now->Locked; };
            locked->SetEnabled(editing);
            row->AddChild(Cell(".LevelsToggleColumn", locked));

            row->AddChild(Ref<NoxUI::UIElement>(new RowIcon([]() { return std::string("lucide:clapperboard"); }, "A sub-level: a scene of its own")));
            auto name = Text(LevelName(level), "LevelsName");
            Ref<NoxUI::UILabel> nameRef = name;
            nameRef->WidthMode = NoxUI::UISizeMode::Fill;
            nameRef->Margin.Left = 8.0f;
            nameRef->Tooltip = AssetManager::IsAssetHandleValid(level) ? AssetManager::GetMetadata(level).FilePath.generic_string() : std::string();
            row->AddChild(nameRef);

            auto loading = NoxUI::MakeUI<NoxUI::UIDropdown>(m_Context, std::vector<std::string>{ "Always Loaded", "Streamed" }, subLevel.AlwaysLoaded ? 0 : 1,
                [this, getScene, level](int index)
                {
                    if (Ref<Scene> s = getScene())
                    {
                        s->SetSubLevelAlwaysLoaded(level, index == 0);
                        Changed();
                    }
                });
            loading->Tooltip = "Loading. Always Loaded: in from the start of Play, with the persistent level. Streamed: loaded by Level Streaming "
                               "Volumes naming it, or a script (Scene.LoadLevel).";
            loading->WidthMode = NoxUI::UISizeMode::Fill;
            loading->SetEnabled(editing);
            row->AddChild(Cell(".LevelsLoadingColumn", loading));

            Ref<NoxUI::UIButton> placement = PanelChrome::Button("Button", "as built", "lucide:move-3d",
                "Placement: the level transform -- moves and turns the whole level (all its entities) at once. Its file keeps it where it was "
                "built; the offset is applied when it is read and taken out when it is saved.", false, {});
            NoxUI::UIButton* placementRaw = placement.get();
            placement->OnClick = [this, level, placementRaw]() { ShowPlacement(level, placementRaw->GetBounds()); };
            placement->WidthMode = NoxUI::UISizeMode::Fill;
            row->AddChild(placementCell(placement));

            Ref<RowIcon> remove(new RowIcon([]() { return std::string("lucide:trash-2"); }, "Remove from this scene (its file stays)", [this, getScene, level]()
            {
                const auto removeLevel = [this, getScene, level]()
                {
                    if (Ref<Scene> s = getScene())
                    {
                        s->RemoveSubLevel(level);
                        Changed();
                    }
                };
                if (!m_Hooks.AskSave)
                {
                    removeLevel();
                    return;
                }
                // Save / Don't Save / Cancel, as every other question that can drop edits.
                m_Hooks.AskSave("Remove " + LevelName(level) + " from this scene? Its file stays; changes to it not saved yet are lost unless "
                                "saved now.",
                    [this, removeLevel]() { if (m_Hooks.Save) m_Hooks.Save(); removeLevel(); },
                    removeLevel);
            }));
            remove->Show = [rowRaw]() { return rowRaw->Hovered() || (rowRaw->IsCurrent && rowRaw->IsCurrent()); };
            remove->SetEnabled(editing);
            row->AddChild(Cell(".LevelsToggleColumn", remove));
            m_Body->AddChild(row);

            NoxUI::AppendSync(*row, [=]() // (on the row: what it updates is inside it)
            {
                const Scene::SubLevel* now = find();
                if (!now)
                    return;
                const Ref<Scene> s = getScene();
                current->SetEnabled(editing && now->Loaded && now->Visible && !now->Locked);
                if (loading->GetSelectedIndex() != (now->AlwaysLoaded ? 0 : 1))
                    loading->SetSelectedIndex(now->AlwaysLoaded ? 0 : 1, false);
                std::string text = LevelName(level);
                if (editing && !now->Loaded)
                    text += "  (not read: see the log; its file is not written)";
                if (!editing && s)
                    text += std::string("  (") + StateText(s->GetLevelState(level)) + ")";
                if (nameRef->Text != text)
                    nameRef->Text = text;
                const bool isCurrent = s && s->GetCurrentLevel() == level;
                const char* style = isCurrent ? "LevelsNameCurrent" : "LevelsName";
                if (nameRef->StyleClass != style)
                    nameRef->StyleClass = style;
                nameRef->UseColorOverride = !now->Visible;
                nameRef->ColorOverride = kHidden.Get();
                const double meter = static_cast<double>(WorldUnits::FromMeters(1.0f));
                const std::string place = now->HasTransform()
                    ? std::format("{:.1f}, {:.1f}, {:.1f} m  {:.0f} deg", now->Offset.x / meter, now->Offset.y / meter, now->Offset.z / meter, now->Yaw * kRadiansToDegrees)
                    : std::string("as built");
                if (placement->GetText() != place)
                    placement->SetText(place);
                placement->IconReplacesText = narrow();
                placement->SetEnabled(editing && !now->Locked);
            });
        }
    }

    void LevelsPanel::ShowPlacement(AssetHandle level, const NoxUI::UIRect& anchor)
    {
        const Ref<Scene> scene = m_Hooks.ActiveScene ? m_Hooks.ActiveScene() : nullptr;
        const Scene::SubLevel* subLevel = scene ? scene->FindSubLevel(level) : nullptr;
        if (!subLevel || !m_Context)
            return;
        std::function<Ref<Scene>()> getScene = m_Hooks.ActiveScene;
        auto box = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 4.0f);
        box->Padding = NoxUI::UIThickness::All(10.0f);
        box->FixedSize = { 300.0f, 0.0f };
        box->AddChild(NoxUI::Label(LevelName(level), 14.0f));
        const double meter = static_cast<double>(WorldUnits::FromMeters(1.0f));
        // Each field writes its part of the transform, reading the others from the scene (so the three axes and the yaw stay one).
        const auto apply = [this, getScene, level, meter](int axis, float value)
        {
            const Ref<Scene> s = getScene();
            const Scene::SubLevel* now = s ? s->FindSubLevel(level) : nullptr;
            if (!now)
                return;
            glm::dvec3 offset = now->Offset;
            float yaw = now->Yaw;
            if (axis < 3)
                offset[axis] = static_cast<double>(value) * meter;
            else
                yaw = value / kRadiansToDegrees;
            s->SetSubLevelTransform(level, offset, yaw);
            Changed();
        };
        const char* labels[] = { "Offset X (m)", "Offset Y (m)", "Offset Z (m)", "Yaw (deg)" };
        for (int axis = 0; axis < 4; ++axis)
        {
            auto row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
            row->WidthMode = NoxUI::UISizeMode::Fill;
            row->AddChild(FixedWidth(Muted(labels[axis]), 100.0f));
            const float value = axis < 3 ? static_cast<float>(subLevel->Offset[axis] / meter) : subLevel->Yaw * kRadiansToDegrees;
            auto field = NoxUI::MakeUI<NoxUI::UIDragScalar>(value, axis < 3 ? 0.05f : 0.5f, [apply, axis](float v) { apply(axis, v); });
            field->WidthMode = NoxUI::UISizeMode::Fill;
            field->Format = axis < 3 ? "{:.2f}" : "{:.1f}";
            if (axis == 3)
            {
                field->Min = -360.0f;
                field->Max = 360.0f;
            }
            row->AddChild(field);
            box->AddChild(row);
        }
        Ref<NoxUI::UIButton> reset = PanelChrome::Button("Button", "Reset", "lucide:rotate-ccw", "Reset: back to where it was built", false, [this, getScene, level]()
        {
            if (Ref<Scene> s = getScene())
            {
                s->SetSubLevelTransform(level, glm::dvec3(0.0), 0.0f);
                Changed();
            }
            if (m_Context)
                m_Context->ClearOverlay();
        });
        reset->WidthMode = NoxUI::UISizeMode::Fill;
        box->AddChild(reset);
        NoxUI::UIPopup::Show(*m_Context, anchor, box);
    }

    void LevelsPanel::ShowNewLevelDialog()
    {
        if (!m_Context)
            return;
        const AssetHandle openScene = m_Hooks.OpenScene ? m_Hooks.OpenScene() : AssetHandle(0);
        const std::filesystem::path folder = openScene != 0 ? AssetManager::GetMetadata(openScene).FilePath.parent_path() : std::filesystem::path();
        auto content = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        content->WidthMode = NoxUI::UISizeMode::Fill;
        content->AddChild(NoxUI::Label("A new empty level in " + (folder.empty() ? std::string("the assets folder") : "Assets/" + folder.generic_string()), 14.0f));
        auto name = NoxUI::MakeUI<NoxUI::UITextInput>();
        name->Text = "NewLevel";
        name->WidthMode = NoxUI::UISizeMode::Fill;
        content->AddChild(name);
        auto error = Muted("");
        Ref<NoxUI::UILabel> errorRef = error;
        errorRef->UseColorOverride = true;
        errorRef->ColorOverride = NoxUI::ThemeColor("Danger", { 1.0f, 0.4f, 0.4f, 1.0f });
        errorRef->WordWrap = true;
        errorRef->WidthMode = NoxUI::UISizeMode::Fill;
        content->AddChild(errorRef);
        NoxUI::UITextInput* nameRaw = name.get();
        const auto create = [this, nameRaw, errorRef]()
        {
            const Ref<Scene> s = m_Hooks.ActiveScene ? m_Hooks.ActiveScene() : nullptr;
            std::string message;
            if (s && CreateLevel(*s, nameRaw->Text, message))
            {
                if (m_Message)
                    m_Message->Text = message;
                Changed();
                if (m_Context)
                    m_Context->ClearOverlay();
                return;
            }
            errorRef->Text = message; // (the dialog stays: fix the name)
        };
        name->OnSubmit = [create](const std::string&) { create(); };
        // Create keeps the dialog open on an error (a modal button closes it): the field's Enter and this button run the same check.
        Ref<NoxUI::UIButton> createButton(new NoxUI::UIButton("Create", create));
        createButton->StyleVariant = "primary";
        createButton->HAlign = NoxUI::UIAlignment::Start;
        content->AddChild(createButton);
        NoxUI::UIModal::ShowCustom(*m_Context, "New Level", content, { { "Cancel", {} } }, 440.0f);
        m_Context->SetFocus(nameRaw);
    }

    bool LevelsPanel::CreateLevel(Scene& scene, const std::string& name, std::string& message)
    {
        if (name.empty() || name.find_first_of("/\\:*?\"<>|") != std::string::npos)
        {
            message = "Give it a name without / \\ : * ? \" < > |";
            return false;
        }
        const AssetHandle openScene = m_Hooks.OpenScene ? m_Hooks.OpenScene() : AssetHandle(0);
        const std::filesystem::path folder = openScene != 0 ? AssetManager::GetMetadata(openScene).FilePath.parent_path() : std::filesystem::path();
        const std::filesystem::path relative = (folder / (name + ".nox")).lexically_normal();
        const std::filesystem::path path = Project::GetActiveAssetDirectory() / relative;
        if (std::filesystem::exists(path))
        {
            message = relative.generic_string() + " exists already (use Add Existing Level)";
            return false;
        }
        // Written by the scene serializer (the old panel wrote the file's text by hand, a second copy of the format).
        SceneSerializer(CreateRef<Scene>()).Serialize(path);
        if (!std::filesystem::exists(path))
        {
            message = path.generic_string() + " could not be written";
            return false;
        }
        EditorAssetManager& assets = *Project::GetActive()->GetEditorAssetManager();
        AssetHandle handle = assets.FindHandleByPath(relative, AssetType::Scene);
        if (handle == 0)
            handle = assets.RegisterExistingFile(relative, AssetType::Scene);
        if (handle == 0 || !scene.AddSubLevel(handle))
        {
            message = relative.generic_string() + " was written but could not be added (see the log)";
            return false;
        }
        scene.SetCurrentLevel(handle);
        message = "Created " + relative.generic_string() + " (the current level now)";
        NOX_CORE_INFO("New level '{}'", relative.generic_string());
        return true;
    }
}
