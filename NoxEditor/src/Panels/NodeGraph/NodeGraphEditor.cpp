#include "NodeGraphEditor.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>

#include "NodeGraphCanvas.h"
#include "StateMachineView.h"
#include "Panels/AssetPreviewRenderer.h"
#include "Panels/InspectorWidgets.h"
#include "Panels/PanelChrome.h"
#include "Panels/LivePreviewImage.h"
#include "Panels/PreviewScene.h"
#include "NoxCore/Asset/Material.h"
#include "NoxCore/Animation/AnimPose.h"
#include "NoxCore/Animation/AnimationGraphInstance.h"
#include "NoxCore/Audio/AudioEngine.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Animation/Skeleton.h"
#include "NoxCore/Asset/NodeGraphSerializer.h"
#include "NoxCore/Audio/AudioGraph.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Font.h"
#include "NoxCore/Renderer/MaterialGraph.h"
#include "NoxCore/Renderer/Renderer.h"
#include <NoxUI/Widgets/UICurveEditor.h>
#include <NoxUI/Widgets/UILevelMeter.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UIIcons.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UICheckBox.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UIPanZoom.h>
#include <NoxUI/Rendering/UISvgIcons.h>
#include <NoxUI/Widgets/UIPopup.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include <NoxUI/Widgets/UITextInput.h>

namespace Nox
{
    namespace
    {
        std::filesystem::path NodeGraphPrefsPath()
        {
            if (auto project = Project::GetActive())
                return project->GetProjectDirectory() / "Saved" / "Layout" / "NodeGraphPrefs.txt";
            return {};
        }

        std::unordered_map<std::string, bool> LoadNodeGraphPrefs()
        {
            std::unordered_map<std::string, bool> prefs;
            const std::filesystem::path path = NodeGraphPrefsPath();
            if (path.empty())
                return prefs;
            std::ifstream in(path);
            for (std::string line; std::getline(in, line);)
            {
                const size_t eq = line.find('=');
                if (eq == std::string::npos)
                    continue;
                const std::string key = line.substr(0, eq);
                const std::string val = line.substr(eq + 1);
                prefs[key] = (val == "1" || val == "true");
            }
            return prefs;
        }

        void SaveNodeGraphPref(const std::string& key, bool value)
        {
            const std::filesystem::path path = NodeGraphPrefsPath();
            if (path.empty())
                return;
            auto prefs = LoadNodeGraphPrefs();
            prefs[key] = value;
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            std::ofstream out(path, std::ios::trunc);
            if (!out.is_open())
                return;
            for (const auto& [k, v] : prefs)
                out << k << "=" << (v ? 1 : 0) << "\n";
        }

        // A parameter's readers (nodes naming it) and the transition rules testing it, in this graph and every state under it.
        void RenameParameterReferences(NodeGraph& graph, const std::string& oldName, const std::string& newName)
        {
            for (GraphNode& node : graph.Nodes)
            {
                if (auto reference = node.Properties.find(kParameterReferenceProperty); reference != node.Properties.end())
                    if (auto* name = std::get_if<std::string>(&reference->second); name && *name == oldName)
                        *name = newName;
                for (NodeTransition& transition : node.Transitions)
                    for (TransitionRule& rule : transition.Rules)
                        if (rule.Parameter == oldName)
                            rule.Parameter = newName;
                for (NodeSubGraph& state : node.SubGraphs)
                    RenameParameterReferences(state.Graph, oldName, newName);
            }
        }

        Ref<NoxUI::UILabel> MutedLabel(const std::string& text, float size = 14.0f)
        {
            Ref<NoxUI::UILabel> label(new NoxUI::UILabel(text, size));
            label->UseColorOverride = true;
            label->ColorOverride = NoxUI::ThemeColor("TextMuted", { 0.60f, 0.64f, 0.72f, 1.0f });
            label->WordWrap = true;
            label->WidthMode = NoxUI::UISizeMode::Fill;
            return label;
        }

        // Modern rounded status pill in the toolbar (colored pulsing dot + concise status text, full info in Tooltip).
        class CompileStatusPill final : public NoxUI::UIElement
        {
        public:
            std::string Text;
            NoxUI::UIColor Accent{ 0.55f, 0.82f, 0.60f, 1.0f };
            bool Pulsing = false;

            CompileStatusPill()
            {
                HitTestMode = NoxUI::UIHitTestMode::Self;
                VAlign = NoxUI::UIAlignment::Center;
                HeightMode = NoxUI::UISizeMode::Fixed;
                FixedSize = { 0.0f, 24.0f };
            }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override
            {
                const float textW = NoxUI::UILabel::MeasureText(Text, nullptr, kFont).x;
                return { std::clamp(textW + 34.0f, 96.0f, 440.0f), 24.0f };
            }

            void OnUpdate(float dt) override { m_Time += dt; }

            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
            {
                const NoxUI::UIRect& b = GetBounds();
                const float radius = b.Height() * 0.5f;
                const NoxUI::UIColor fill{ Accent.r, Accent.g, Accent.b, 0.14f };
                const NoxUI::UIColor border{ Accent.r, Accent.g, Accent.b, 0.45f };
                d.AddRoundedRect(b.Min, b.Max, fill, glm::vec4(radius), 1.0f, border);

                const NoxUI::UIVec2 dot{ b.Min.x + 12.0f, b.Center().y };
                if (Pulsing)
                {
                    const float pulse = 0.5f + 0.5f * std::sin(m_Time * 5.0f);
                    d.AddRoundedRect(dot - NoxUI::UIVec2{ 6.5f }, dot + NoxUI::UIVec2{ 6.5f },
                                     { Accent.r, Accent.g, Accent.b, 0.28f * pulse }, glm::vec4(6.5f));
                }
                d.AddRoundedRect(dot - NoxUI::UIVec2{ 3.5f }, dot + NoxUI::UIVec2{ 3.5f }, Accent, glm::vec4(3.5f));

                const std::string shown = NoxUI::UILabel::ElideText(Text, nullptr, kFont, std::max(0.0f, b.Width() - 32.0f));
                const NoxUI::UIVec2 size = NoxUI::UILabel::MeasureText(shown, nullptr, kFont);
                d.AddText(shown, nullptr, { b.Min.x + 22.0f, b.Center().y - size.y * 0.5f }, kFont, Accent);
            }

        private:
            static constexpr float kFont = 13.5f;
            float m_Time = 0.0f;
        };

        // Slim vertical edge rail with a centered pill-shaped chevron handle (< / >) to collapse or expand a side drawer.
        class DrawerEdgeHandle final : public NoxUI::UIElement
        {
        public:
            DrawerEdgeHandle(bool rightSide, std::function<bool()> isOpen, std::function<void()> onToggle, std::string tooltip)
                : m_RightSide(rightSide), m_IsOpen(std::move(isOpen)), m_OnToggle(std::move(onToggle))
            {
                HitTestMode = NoxUI::UIHitTestMode::Self;
                WidthMode = NoxUI::UISizeMode::Fixed;
                HeightMode = NoxUI::UISizeMode::Fill;
                FixedSize = { 14.0f, 0.0f };
                Tooltip = std::move(tooltip);
            }

            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1)
                    return false;
                if (m_OnToggle)
                    m_OnToggle();
                return true;
            }
            bool OnPointerEnter(const NoxUI::UIPointerEvent&) override { m_Hovered = true; return false; }
            bool OnPointerLeave(const NoxUI::UIPointerEvent&) override { m_Hovered = false; return false; }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return { 14.0f, 48.0f }; }

            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect& b = GetBounds();
                const NoxUI::UIColor bg = theme.GetToken("Surface0", { 0.122f, 0.141f, 0.188f, 1.0f });
                const NoxUI::UIColor border = theme.GetToken("Border", { 0.184f, 0.208f, 0.259f, 1.0f });
                const NoxUI::UIColor hoverFill = theme.GetToken("RowHover", { 0.157f, 0.180f, 0.231f, 1.0f });
                const NoxUI::UIColor hoverBorder = theme.GetToken("SurfaceOn", { 0.247f, 0.275f, 0.333f, 1.0f });
                const NoxUI::UIColor surface = theme.GetToken("Surface2", { 0.173f, 0.196f, 0.251f, 1.0f });
                const NoxUI::UIColor muted = theme.GetToken("TextMuted", { 0.439f, 0.478f, 0.549f, 1.0f });

                d.AddRoundedRect(b.Min, b.Max, bg);
                const float lineX = m_RightSide ? (b.Max.x - 1.0f) : b.Min.x;
                d.AddRoundedRect({ lineX, b.Min.y }, { lineX + 1.0f, b.Max.y }, border);

                const float cy = b.Center().y;
                const NoxUI::UIRect tab{ { b.Min.x + 1.0f, cy - 22.0f }, { b.Max.x - 1.0f, cy + 22.0f } };
                const NoxUI::UIColor tabFill = m_Hovered ? hoverFill : surface;
                const NoxUI::UIColor tabBorder = m_Hovered ? hoverBorder : border;
                d.AddRoundedRect(tab.Min, tab.Max, tabFill, glm::vec4(6.0f), 1.0f, tabBorder);

                const bool open = m_IsOpen && m_IsOpen();
                const bool pointRight = m_RightSide ? open : !open;
                const float cx = tab.Center().x;
                const float dir = pointRight ? 2.2f : -2.2f;
                const NoxUI::UIColor iconColor = m_Hovered ? theme.GetToken("Text", { 0.996f, 0.980f, 0.925f, 1.0f }) : muted;
                NoxUI::Icons::DrawSegment(d, { cx - dir, cy - 4.0f }, { cx + dir, cy }, 1.6f, iconColor);
                NoxUI::Icons::DrawSegment(d, { cx + dir, cy }, { cx - dir, cy + 4.0f }, 1.6f, iconColor);
            }

        private:
            bool m_RightSide = true;
            bool m_Hovered = false;
            std::function<bool()> m_IsOpen;
            std::function<void()> m_OnToggle;
        };

        // The colour of a parameter's type: its pin colour on the nodes (Pin<Type> in the theme).
        NoxUI::UIColor ParameterColor(const GraphParameter& parameter)
        {
            const std::string type = GraphParameterTypeName(parameter);
            if (type == "Trigger") return NoxUI::ThemeColor("PinTrigger", { 0.949f, 0.949f, 0.949f, 1.0f });
            if (type == "Bool")    return NoxUI::ThemeColor("PinBool", { 0.851f, 0.451f, 0.451f, 1.0f });
            if (type == "Int")     return NoxUI::ThemeColor("PinInt", { 0.400f, 0.851f, 0.851f, 1.0f });
            return NoxUI::ThemeColor("PinFloat", { 0.549f, 0.851f, 0.549f, 1.0f });
        }

        // The default value as the list shows it (a trigger has none).
        std::string ParameterValueText(const GraphParameter& parameter)
        {
            if (parameter.IsTrigger)
                return {};
            if (const float* value = std::get_if<float>(&parameter.DefaultValue))
            {
                char text[32];
                std::snprintf(text, sizeof(text), "%.2f", *value);
                return text;
            }
            if (const int32_t* number = std::get_if<int32_t>(&parameter.DefaultValue))
                return std::to_string(*number);
            if (const bool* flag = std::get_if<bool>(&parameter.DefaultValue))
                return *flag ? "true" : "false";
            return {};
        }

        bool HoverWithin(const NoxUI::UIContext* context, const NoxUI::UIElement* element)
        {
            for (const NoxUI::UIElement* e = context ? context->GetHovered() : nullptr; e; e = e->GetParent())
                if (e == element)
                    return true;
            return false;
        }

        // One parameter in the list (Unreal's My Blueprint variables): a dot in its type's pin colour, the name, the type, the default
        // value. A click selects it (Details shows it), a right-click offers Delete, a drag onto the graph makes a node reading it.
        class ParameterRow final : public NoxUI::UIStackBox
        {
        public:
            explicit ParameterRow(const NoxUI::UIContext* context) : NoxUI::UIStackBox(NoxUI::UIOrientation::Horizontal, 0.0f), m_Context(context)
            {
                StyleClass = "GraphParameterRow";
                PaddingFromStyle = true;
                WidthMode = NoxUI::UISizeMode::Fill;
                HeightMode = NoxUI::UISizeMode::Auto;
                VAlign = NoxUI::UIAlignment::Center;
                HitTestMode = NoxUI::UIHitTestMode::Self;
            }
            std::function<bool()> IsSelected;
            std::function<void()> OnSelect;
            std::function<void(const NoxUI::UIVec2&)> OnContext;

            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (!GetBounds().Contains(e.Position))
                    return NoxUI::UIStackBox::OnPointerUp(e);
                if (e.Button == 1 && OnSelect)
                {
                    OnSelect();
                    return true;
                }
                if (e.Button == 3 && OnContext)
                {
                    OnContext(e.Position);
                    return true;
                }
                return NoxUI::UIStackBox::OnPointerUp(e);
            }

        protected:
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect b = GetBounds();
                if (IsSelected && IsSelected())
                    d.AddRoundedRect(b.Min, b.Max, theme.GetToken("RowSelected", { 0.184f, 0.208f, 0.259f, 1.0f }));
                else if (HoverWithin(m_Context, this))
                    d.AddRoundedRect(b.Min, b.Max, theme.GetToken("RowHover", { 0.157f, 0.180f, 0.231f, 1.0f }));
                NoxUI::UIStackBox::OnPaint(d, theme);
            }

        private:
            const NoxUI::UIContext* m_Context;
        };

        // A filled circle in a colour (the parameter's type).
        class ColorDot final : public NoxUI::UIElement
        {
        public:
            explicit ColorDot(NoxUI::UIColor color, bool square = false) : m_Color(color), m_Square(square)
            {
                WidthMode = NoxUI::UISizeMode::Fixed;
                HeightMode = NoxUI::UISizeMode::Fixed;
                FixedSize = { 9.0f, 9.0f };
                VAlign = NoxUI::UIAlignment::Center;
            }
        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return FixedSize; }
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
            {
                const NoxUI::UIRect b = GetBounds();
                d.AddRoundedRect(b.Min, b.Max, m_Color, glm::vec4(m_Square ? 2.0f : b.Width() * 0.5f));
            }
        private:
            NoxUI::UIColor m_Color;
            bool m_Square = false;
        };

        // A Lucide icon in a theme colour (a Palette category's chevron).
        class IconGlyph final : public NoxUI::UIElement
        {
        public:
            IconGlyph(std::string icon, NoxUI::UIThemeToken color) : m_Icon(std::move(icon)), m_Color(color)
            {
                WidthMode = NoxUI::UISizeMode::Fixed;
                HeightMode = NoxUI::UISizeMode::Fixed;
                FixedSize = { 14.0f, 14.0f };
                VAlign = NoxUI::UIAlignment::Center;
            }
        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return FixedSize; }
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
            {
                const NoxUI::UIRect b = GetBounds();
                NoxUI::UISvgIcons::Get().Draw(d, m_Icon, b.Min, b.Max, m_Color.Get());
            }
        private:
            std::string m_Icon;
            NoxUI::UIThemeToken m_Color;
        };

        // A small picture of the whole graph (Godot's GraphEdit minimap, Unity's GraphView MiniMap): every node as a box, a frame
        // for the part the view shows; a click or a drag in it moves the view there. Its size is the theme's GraphMinimap width /
        // height metrics.
        class GraphMinimap final : public NoxUI::UIElement
        {
        public:
            std::function<NoxUI::UIPanZoom*()> View;            // the shown canvas' view (null: none)
            std::function<NoxUI::UIRect()> ViewBounds;          // the shown canvas' bounds on screen
            std::function<void(std::vector<std::pair<NoxUI::UIVec2, NoxUI::UIVec2>>&)> Boxes;

            GraphMinimap()
            {
                StyleClass = "GraphMinimap";
                WidthMode = NoxUI::UISizeMode::Fixed;
                HeightMode = NoxUI::UISizeMode::Fixed;
                VAlign = NoxUI::UIAlignment::End;
                HitTestMode = NoxUI::UIHitTestMode::Self;
                Tooltip = "Minimap: click or drag to move the view there";
                FixedSize = { 180.0f, 110.0f };
                if (NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent(); context && context->GetTheme())
                {
                    const NoxUI::UIStyleBox style = context->GetTheme()->Resolve("GraphMinimap", "", NoxUI::UIState::Normal);
                    FixedSize = { style.Metric("width", 180.0f), style.Metric("height", 110.0f) };
                }
            }

            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1)
                    return NoxUI::UIElement::OnPointerDown(e);
                m_Dragging = true;
                MoveViewTo(e.Position);
                return true;
            }
            bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
            {
                if (m_Dragging && NoxUI::UIContext::IsMouseButtonHeld())
                {
                    MoveViewTo(e.Position);
                    return true;
                }
                m_Dragging = false;
                return NoxUI::UIElement::OnPointerMove(e);
            }
            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 1 && m_Dragging)
                {
                    m_Dragging = false;
                    return true;
                }
                return NoxUI::UIElement::OnPointerUp(e);
            }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return FixedSize; }

            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect b = GetBounds();
                d.AddRoundedRect(b.Min, b.Max, theme.GetToken("GraphMinimap", { 0.094f, 0.110f, 0.149f, 0.902f }), glm::vec4(6.0f), 1.0f,
                                 theme.GetToken("Border", { 0.184f, 0.208f, 0.259f, 1.0f }));
                if (!Fit())
                    return;
                const NoxUI::UIColor boxColor = theme.GetToken("Surface3", { 0.204f, 0.227f, 0.282f, 1.0f });
                for (const auto& [min, max] : m_Boxes)
                {
                    const NoxUI::UIVec2 a = ToMap(min), c = ToMap(max);
                    d.AddRoundedRect(a, glm::max(c, a + NoxUI::UIVec2(2.0f)), boxColor, glm::vec4(2.0f));
                }
                const NoxUI::UIVec2 a = glm::max(ToMap(m_ViewMin), b.Min + NoxUI::UIVec2(1.0f));
                const NoxUI::UIVec2 c = glm::min(ToMap(m_ViewMax), b.Max - NoxUI::UIVec2(1.0f));
                if (c.x > a.x && c.y > a.y)
                    d.AddRoundedRect(a, c, NoxUI::UIColor(0.0f), glm::vec4(2.0f), 1.0f, theme.GetToken("PropertyLabel", { 0.792f, 0.784f, 0.757f, 1.0f }));
            }

        private:
            // The graph's boxes and the view's frame (graph units) mapped into the minimap: false when there is nothing to show.
            bool Fit()
            {
                NoxUI::UIPanZoom* view = View ? View() : nullptr;
                if (!view || !ViewBounds || !Boxes)
                    return false;
                Boxes(m_Boxes);
                const NoxUI::UIRect viewBounds = ViewBounds();
                if (viewBounds.Width() < 1.0f || viewBounds.Height() < 1.0f)
                    return false;
                m_ViewMin = view->ToGraph(viewBounds, viewBounds.Min);
                m_ViewMax = view->ToGraph(viewBounds, viewBounds.Max);
                NoxUI::UIVec2 min = m_ViewMin, max = m_ViewMax;
                for (const auto& [lo, hi] : m_Boxes)
                {
                    min = glm::min(min, lo);
                    max = glm::max(max, hi);
                }
                const NoxUI::UIRect b = GetBounds();
                const float pad = 6.0f;
                const NoxUI::UIVec2 size = glm::max(max - min, NoxUI::UIVec2(1.0f));
                m_Scale = std::min((b.Width() - pad * 2.0f) / size.x, (b.Height() - pad * 2.0f) / size.y);
                if (m_Scale <= 0.0f)
                    return false;
                m_Origin = b.Center() - (min + max) * 0.5f * m_Scale;
                return true;
            }
            NoxUI::UIVec2 ToMap(const NoxUI::UIVec2& p) const { return m_Origin + p * m_Scale; }

            void MoveViewTo(const NoxUI::UIVec2& screen)
            {
                if (!Fit())
                    return;
                if (NoxUI::UIPanZoom* view = View())
                    view->CenterOn(ViewBounds(), (screen - m_Origin) / m_Scale);
            }

            std::vector<std::pair<NoxUI::UIVec2, NoxUI::UIVec2>> m_Boxes;
            NoxUI::UIVec2 m_ViewMin{ 0.0f }, m_ViewMax{ 0.0f }, m_Origin{ 0.0f };
            float m_Scale = 1.0f;
            bool m_Dragging = false;
        };
    }

    NodeGraphEditor::NodeGraphEditor(AssetHandle graph)
        : m_Handle(graph)
    {
        m_Asset = AssetManager::GetAsset<NodeGraphAsset>(graph);
        const std::string domain = m_Asset ? m_Asset->Graph.Domain : std::string();
        m_Kind = domain == kAudioGraphDomain ? "Audio Graph" : domain == kMaterialGraphDomain ? "Material Graph" : "Animation Graph";
        m_Title = m_Kind;
        if (auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr)
        {
            if (const auto found = assets->GetAssetRegistry().find(graph); found != assets->GetAssetRegistry().end())
                m_Title = found->second.FilePath.stem().string();
        }
        if (m_Asset)
        {
            m_Committed = m_Asset->Graph;
            m_DiskVersion = m_Asset->DiskVersion;
        }
    }

    NodeGraphEditor::~NodeGraphEditor()
    {
        // Closed: the asset matches the file again. The editor asked about unsaved edits before closing the window (Save / Don't
        // Save); edits still here (the editor shutting down) are dropped, never kept in memory as if saved. A version from disk it
        // had not taken is what the file holds now.
        Notify = nullptr; // (whoever listened may be going away too)
        StopAudioPreview(); // (closing the window stops what it plays)
        ClosePopup(); // (its rows call into this editor)
        if (m_PreviewMaterial != 0 && Project::GetActive())
        {
            AssetPreviewRenderer::Get().RefreshAsset(m_PreviewMaterial); // (its live preview taken down first)
            Project::GetActiveAssetManager().RemoveMemoryAsset(m_PreviewMaterial);
        }
        if (m_Asset && (m_Dirty || m_Asset->DiskGraph))
            RevertToDisk();
        if (m_Asset)
            m_Asset->HasUnsavedEdits = false;
    }

    Ref<NoxUI::UIElement> NodeGraphEditor::BuildUI()
    {
        // The window's root: keys typed in it that its children leave (Ctrl+S, Ctrl+Z ...) come here.
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        root->OnKey = [this](const NoxUI::UIKeyEvent& e) { return HandleKey(e); };
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "MaterialEditorRoot";
        root->DrawBackground = true;
        root->PaddingFromStyle = true;

        // The tool strip: Save, Undo, Redo as icons; Frame; a material graph's compile status; what the graph is, at the right.
        const bool isMaterialGraph = m_Asset && m_Asset->Graph.Domain == kMaterialGraphDomain;
        Ref<NoxUI::UIStackBox> toolbar = PanelChrome::Row("ToolStrip", 6.0f);
        m_SaveButton = PanelChrome::ToolButton("Save", "lucide:save", "Write the graph to its file (Ctrl+S)", true, [this]() { Save(); });
        m_UndoButton = PanelChrome::ToolButton("Undo", "lucide:undo-2", "Undo (Ctrl+Z)", true, [this]() { Undo(); });
        m_RedoButton = PanelChrome::ToolButton("Redo", "lucide:redo-2", "Redo (Ctrl+Y)", true, [this]() { Redo(); });
        toolbar->AddChild(PanelChrome::ToolGroup({ m_SaveButton, m_UndoButton, m_RedoButton }));
        toolbar->AddChild(PanelChrome::ToolGroup({ PanelChrome::ToolButton("Frame", "lucide:scan", "The selection, or the whole graph, in view (F)", false,
                                                                           [this]() { FrameShown(); }) }));
        if (isMaterialGraph)
        {
            Ref<CompileStatusPill> pill(new CompileStatusPill());
            m_CompileStatus = pill;
            m_CompileStatusDirty = true;
        }
        toolbar->AddChild(PanelChrome::Filler());
        m_Status = PanelChrome::MutedLabel("");
        m_Status->WordWrap = false;
        toolbar->AddChild(m_Status);
        if (m_CompileStatus)
            toolbar->AddChild(m_CompileStatus);
        root->AddChild(toolbar);

        // Animation and audio graphs: Parameters | canvas | Preview + Details (Unreal's Animation Blueprint editor: My Blueprint,
        // Graph, Details). Material graphs: Preview + Details | canvas over Stats | Palette (Unreal's Material Editor). The side
        // panels are InspectorRoot with their width from the theme (.GraphParameters, .GraphDetails, .GraphPalette).
        auto sidePanel = [](const char* widthClass, Ref<NoxUI::UIStackBox>& content, Ref<NoxUI::UIElement> top = {})
        {
            auto panel = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            panel->StyleClass = "InspectorRoot";
            panel->StyleClasses = { widthClass };
            panel->PaddingFromStyle = true;
            panel->WidthMode = NoxUI::UISizeMode::Auto;
            panel->HeightMode = NoxUI::UISizeMode::Fill;
            if (top)
                panel->AddChild(top);
            auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
            scroll->WidthMode = NoxUI::UISizeMode::Fill;
            scroll->HeightMode = NoxUI::UISizeMode::Fill;
            scroll->ChildSpacing = 0.0f;
            panel->AddChild(scroll);
            content = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            content->StyleClass = "GraphPaneBody";
            content->PaddingFromStyle = true;
            content->WidthMode = NoxUI::UISizeMode::Fill;
            content->HeightMode = NoxUI::UISizeMode::Auto;
            scroll->AddChild(content);
            return panel;
        };
        const std::string domainKey = m_Asset && !m_Asset->Graph.Domain.empty() ? m_Asset->Graph.Domain : std::string("default");
        const auto savedPrefs = LoadNodeGraphPrefs();
        auto prefOr = [&](const std::string& suffix, bool fallback) -> bool
        {
            if (auto it = savedPrefs.find(domainKey + "." + suffix); it != savedPrefs.end())
                return it->second;
            return fallback;
        };

        Ref<NoxUI::UIStackBox> left;
        Ref<NoxUI::UIStackBox> right;
        Ref<NoxUI::UIStackBox> detailsBody;
        if (isMaterialGraph)
        {
            // Left: the graph on a shape (the Material window's preview, through a material of this window that uses the graph),
            // its bars over it; Details below.
            left = sidePanel("GraphDetails", detailsBody, BuildMaterialPreview());
            auto search = NoxUI::MakeUI<NoxUI::UISearchBar>("Search nodes");
            search->WidthMode = NoxUI::UISizeMode::Fill;
            search->OnSearchChanged = [this](const std::string& text)
            {
                m_PaletteFilter = text;
                m_PaletteDirty = true;
            };
            Ref<NoxUI::UIElement> searchRef = search;
            Ref<NoxUI::UIStackBox> paletteHeader(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 0.0f));
            paletteHeader->StyleClass = "InspectorHeader";
            paletteHeader->PaddingFromStyle = true;
            paletteHeader->WidthMode = NoxUI::UISizeMode::Fill;
            paletteHeader->HeightMode = NoxUI::UISizeMode::Auto;
            Ref<NoxUI::UIStackBox> paletteTitle = PanelChrome::Row("GraphPaneHeader", 6.0f, false);
            paletteTitle->AddChild(PanelChrome::Text("Palette", "GraphPaneTitle"));
            paletteHeader->AddChild(paletteTitle);
            paletteHeader->AddChild(searchRef);
            Ref<NoxUI::UIStackBox> paletteBody;
            right = sidePanel("GraphPalette", paletteBody, paletteHeader);
            m_Palette = paletteBody;
            m_PaletteDirty = true;
        }
        else
        {
            Ref<NoxUI::UIStackBox> parametersBody;
            left = sidePanel("GraphParameters", parametersBody);
            m_Parameters = parametersBody;
            right = sidePanel("GraphDetails", detailsBody);
            m_PreviewBox = Ref<NoxUI::UIStackBox>(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 4.0f));
            m_PreviewBox->WidthMode = NoxUI::UISizeMode::Fill;
            m_PreviewBox->StyleClass = "GraphPreviewCard";
            m_PreviewBox->PaddingFromStyle = true;
            m_PreviewBox->DrawBackground = true;
            detailsBody->AddChild(m_PreviewBox);
            m_PreviewDirty = true;
        }
        m_Details = Ref<NoxUI::UIStackBox>(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 6.0f));
        m_Details->WidthMode = NoxUI::UISizeMode::Fill;
        detailsBody->AddChild(m_Details);
        left->Visible = prefOr("LeftOpen", true);
        right->Visible = prefOr("RightOpen", true);
        m_LeftPanel = left;
        m_RightPanel = right;

        m_Canvas = Ref<NodeGraphCanvas>(new NodeGraphCanvas());
        m_Canvas->Parameters = m_Asset ? &m_Asset->Graph.Parameters : nullptr;
        m_Canvas->OnEdited = [this](bool structural) { OnCanvasEdited(structural); };
        m_Canvas->OnSelectionChanged = [this]() { m_DetailsDirty = true; if (m_SelectedParameter >= 0) { m_SelectedParameter = -1; m_ParametersDirty = true; } };
        m_Canvas->OnOpenNode = [this](uint32_t nodeId) { m_Path.push_back(nodeId); }; // (shown by the next update's ResolvePath)
        m_Canvas->OnEditValue = [this](uint32_t nodeId, const std::string& property, const NoxUI::UIRect& at) { ShowValuePopup(nodeId, property, at); };
        m_Canvas->SetGraph(m_Asset ? &m_Asset->Graph : nullptr);

        m_StateView = Ref<StateMachineView>(new StateMachineView());
        m_StateView->Visible = false;
        m_StateView->OnEdited = [this](bool structural) { OnCanvasEdited(structural); };
        m_StateView->OnSelectionChanged = [this]() { m_DetailsDirty = true; if (m_SelectedParameter >= 0) { m_SelectedParameter = -1; m_ParametersDirty = true; } };
        m_StateView->OnOpenState = [this](uint32_t state) { m_Path.push_back(state); };
        m_StateView->FirstParameter = [this]() { return m_Asset && !m_Asset->Graph.Parameters.empty() ? m_Asset->Graph.Parameters.front().Name : std::string(); };

        // The middle: the canvas or the states view, with bars over it (Godot's GraphEdit menu panel): where the window is in the
        // graph at the top left (shown below the top level), the minimap at the bottom left, the zoom at the bottom right.
        m_Canvas->ShowZoomLabel = false;
        m_StateView->ShowZoomLabel = false;
        Ref<NoxUI::UIOverlayBox> middle = NoxUI::MakeUI<NoxUI::UIOverlayBox>();
        middle->WidthMode = NoxUI::UISizeMode::Fill;
        middle->HeightMode = NoxUI::UISizeMode::Fill;
        middle->ClipChildren = true;
        middle->AddChild(m_Canvas);
        middle->AddChild(m_StateView);

        Ref<NoxUI::UIStackBox> top = PanelChrome::Row("ViewportBarRow", 6.0f, false);
        top->VAlign = NoxUI::UIAlignment::Start;
        m_Breadcrumb = PanelChrome::Group("ViewportBar", {});
        m_Breadcrumb->Visible = false;
        top->AddChild(m_Breadcrumb);
        top->AddChild(PanelChrome::Filler());
        middle->AddChild(top);

        m_ShowMinimap = prefOr("Minimap", false);
        Ref<GraphMinimap> minimap(new GraphMinimap());
        minimap->View = [this]() -> NoxUI::UIPanZoom* { return ShownView(); };
        minimap->ViewBounds = [this]() { return ShownViewBounds(); };
        minimap->Boxes = [this](std::vector<std::pair<NoxUI::UIVec2, NoxUI::UIVec2>>& out)
        {
            out.clear();
            if (m_StateView && m_StateView->Visible)
                m_StateView->CollectBoxes(out);
            else if (m_Canvas)
                m_Canvas->CollectBoxes(out);
        };
        minimap->Visible = m_ShowMinimap;
        NoxUI::UIElement* minimapRaw = minimap.get();
        NoxUI::AppendSync(*minimap, [this, minimapRaw]() { minimapRaw->Visible = m_ShowMinimap; });

        auto zoomBy = [this](float steps)
        {
            if (NoxUI::UIPanZoom* view = ShownView())
            {
                const NoxUI::UIRect bounds = ShownViewBounds();
                view->ZoomAt(bounds, bounds.Center(), steps);
            }
        };
        Ref<NoxUI::UIButton> zoomLabel = PanelChrome::Button("ViewportBarButton", "100 %", nullptr, "Zoom to 100 %", false, [this]()
        {
            if (NoxUI::UIPanZoom* view = ShownView())
                view->ResetZoom(ShownViewBounds());
        });
        NoxUI::UIButton* zoomLabelRaw = zoomLabel.get();
        NoxUI::AppendSync(*zoomLabel, [this, zoomLabelRaw]()
        {
            const NoxUI::UIPanZoom* view = ShownView();
            const std::string text = std::to_string(static_cast<int>(std::lround((view ? view->Zoom : 1.0f) * 100.0f))) + " %";
            if (zoomLabelRaw->GetText() != text)
                zoomLabelRaw->SetText(text);
        });
        Ref<NoxUI::UIStackBox> bottom = PanelChrome::Row("ViewportBarRow", 6.0f, false);
        bottom->VAlign = NoxUI::UIAlignment::End;
        bottom->AddChild(minimap);
        bottom->AddChild(PanelChrome::Filler());
        bottom->AddChild(PanelChrome::Group("ViewportBar", {
            PanelChrome::Button("ViewportBarButton", "Zoom Out", "lucide:minus", "Zoom out (mouse wheel)", true, [zoomBy]() { zoomBy(-1.0f); }),
            zoomLabel,
            PanelChrome::Button("ViewportBarButton", "Zoom In", "lucide:plus", "Zoom in (mouse wheel)", true, [zoomBy]() { zoomBy(1.0f); }),
            PanelChrome::ToggleButton("ViewportBarButton", "Minimap", "lucide:map", "Minimap: the whole graph, with a frame for the part in view", true,
                                      [this]() { return m_ShowMinimap; },
                                      [this, domainKey](bool on)
                                      {
                                          m_ShowMinimap = on;
                                          SaveNodeGraphPref(domainKey + ".Minimap", on);
                                      }) }));
        middle->AddChild(bottom);

        Ref<NoxUI::UIStackBox> body(new NoxUI::UIStackBox(NoxUI::UIOrientation::Horizontal, 0.0f));
        body->WidthMode = NoxUI::UISizeMode::Fill;
        body->HeightMode = NoxUI::UISizeMode::Fill;
        body->AddChild(left);
        body->AddChild(Ref<DrawerEdgeHandle>(new DrawerEdgeHandle(
            false,
            [this]() { return m_LeftPanel && m_LeftPanel->Visible; },
            [this, domainKey]()
            {
                if (m_LeftPanel)
                {
                    m_LeftPanel->Visible = !m_LeftPanel->Visible;
                    SaveNodeGraphPref(domainKey + ".LeftOpen", m_LeftPanel->Visible);
                }
            },
            isMaterialGraph ? "Show or hide the Preview and Details" : "Show or hide the Parameters")));
        if (isMaterialGraph)
        {
            // The graph over the Stats pane (Unreal's Material Editor: the compile result always in view).
            Ref<NoxUI::UIStackBox> centre(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 0.0f));
            centre->StyleClass = "MaterialEditorRoot";
            centre->PaddingFromStyle = true;
            centre->WidthMode = NoxUI::UISizeMode::Fill;
            centre->HeightMode = NoxUI::UISizeMode::Fill;
            centre->AddChild(middle);
            m_Stats = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            m_Stats->StyleClass = "GraphStats";
            m_Stats->PaddingFromStyle = true;
            m_Stats->DrawBackground = true;
            m_Stats->WidthMode = NoxUI::UISizeMode::Fill;
            m_Stats->HeightMode = NoxUI::UISizeMode::Auto;
            centre->AddChild(m_Stats);
            body->AddChild(centre);
        }
        else
            body->AddChild(middle);
        body->AddChild(Ref<DrawerEdgeHandle>(new DrawerEdgeHandle(
            true,
            [this]() { return m_RightPanel && m_RightPanel->Visible; },
            [this, domainKey]()
            {
                if (m_RightPanel)
                {
                    m_RightPanel->Visible = !m_RightPanel->Visible;
                    SaveNodeGraphPref(domainKey + ".RightOpen", m_RightPanel->Visible);
                }
            },
            isMaterialGraph ? "Show or hide the Palette" : "Show or hide the Preview and Details")));
        body->AddChild(right);
        root->AddChild(body);

        m_Root = root;
        m_DetailsDirty = m_ParametersDirty = true;
        m_PathLabels.clear();
        ResolvePath();
        Update();
        return m_Root;
    }

    // ------------------------------------------------------------------------------------------------------------------------------

    NoxUI::UIPanZoom* NodeGraphEditor::ShownView()
    {
        if (m_StateView && m_StateView->Visible)
            return &m_StateView->GetView();
        return m_Canvas ? &m_Canvas->GetView() : nullptr;
    }

    NoxUI::UIRect NodeGraphEditor::ShownViewBounds() const
    {
        if (m_StateView && m_StateView->Visible)
            return m_StateView->GetBounds();
        return m_Canvas ? m_Canvas->GetBounds() : NoxUI::UIRect{};
    }

    void NodeGraphEditor::FrameShown()
    {
        if (m_StateView && m_StateView->Visible)
            m_StateView->FrameAll();
        else if (m_Canvas)
            m_Canvas->FrameSelection();
    }


    Ref<NoxUI::UIElement> NodeGraphEditor::BuildMaterialPreview()
    {
        // The graph needs a material to be drawn: one of this window's, in memory only (no file, not in the Content Browser), that
        // uses the graph as its surface -- the graph as last built (Save builds it).
        if (m_PreviewMaterial == 0 && Project::GetActive())
        {
            Ref<Material> material = CreateRef<Material>();
            material->GetData().Name = m_Title + " (graph preview)";
            m_MaterialView.Scene = true; // (as the Material window: on a floor in the preview scene)
            material->GetData().SurfaceGraph = AssetManager::GetMetadata(m_Handle).FilePath.generic_string();
            const AssetHandle handle;
            Project::GetActiveAssetManager().AddMemoryAsset(handle, Ref<Asset>(material));
            m_PreviewMaterial = handle;
        }

        auto stage = NoxUI::MakeUI<NoxUI::UIOverlayBox>();
        stage->StyleClass = "MaterialPreview";
        stage->StyleClasses = { "GraphPreview" };
        stage->DrawBackground = true;
        stage->WidthMode = NoxUI::UISizeMode::Fill;
        stage->HeightMode = NoxUI::UISizeMode::Fixed;
        float height = 240.0f;
        if (NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent(); context && context->GetTheme())
            height = context->GetTheme()->Resolve("GraphPreview", "", NoxUI::UIState::Normal).Metric("height", height);
        stage->FixedSize = { 0.0f, height };
        Ref<LivePreviewImage> image(new LivePreviewImage(&m_MaterialView));
        image->WidthMode = NoxUI::UISizeMode::Fill;
        image->HeightMode = NoxUI::UISizeMode::Fill;
        m_MaterialPreview = image;
        stage->AddChild(image);

        // The shape (the Material window's), the preview's own lights, the first view.
        const char* icons[] = { "lucide:circle", "lucide:box", "lucide:square" };
        const char* names[] = { "Sphere", "Box", "Plane" };
        const PrimitiveShape shapes[] = { PrimitiveShape::Sphere, PrimitiveShape::Cube, PrimitiveShape::Plane };
        std::vector<Ref<NoxUI::UIElement>> shapeButtons;
        for (int i = 0; i < 3; ++i)
        {
            const PrimitiveShape shape = shapes[i];
            std::string lower = names[i];
            lower[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(lower[0])));
            shapeButtons.push_back(PanelChrome::ToggleButton("ViewportBarButton", names[i], icons[i], std::string(names[i]) + ": show the graph on a " + lower, true,
                                                             [this, shape]() { return m_MaterialView.Shape == shape; },
                                                             [this, shape](bool) { m_MaterialView.Shape = shape; }));
        }
        Ref<NoxUI::UIStackBox> bars = PanelChrome::Row("ViewportBarRow", 6.0f, false);
        bars->VAlign = NoxUI::UIAlignment::Start;
        bars->AddChild(PanelChrome::Group("ViewportBar", std::move(shapeButtons)));
        bars->AddChild(PanelChrome::Filler());
        bars->AddChild(PanelChrome::Group("ViewportBar", {
            PanelChrome::ToggleButton("ViewportBarButton", "Preview Lights", "lucide:sun",
                                      "Preview Lights: lit by the preview scene's light (L + drag turns it); off: by the open scene's lights", true,
                                      [this]() { return !m_MaterialView.Lighting.SceneLights; },
                                      [this](bool on) { m_MaterialView.Lighting.SceneLights = !on; }),
            PanelChrome::Button("ViewportBarButton", "Preview Scene Settings", "lucide:settings-2",
                                "Preview Scene Settings: the preview's floor, light, environment and profile (Window > Preview Scene Settings)", true,
                                []() { OpenPreviewSceneSettingsWindow(); }),
            PanelChrome::Button("ViewportBarButton", "Reset View", "lucide:rotate-ccw", "Reset View: the first angle, distance and light", true, [this]()
            {
                const LivePreviewOptions first;
                m_MaterialView.Pitch = first.Pitch;
                m_MaterialView.Yaw = first.Yaw;
                m_MaterialView.Zoom = first.Zoom;
                m_MaterialView.Lighting.LightYaw = 0.0f;
                m_MaterialView.Lighting.LightPitch = 0.0f;
            }) }));
        stage->AddChild(bars);
        return stage;
    }

    void NodeGraphEditor::UpdateMaterialPreview()
    {
        auto* image = static_cast<NoxUI::UIImage*>(m_MaterialPreview.get());
        if (!image || m_PreviewMaterial == 0 || !m_LeftPanel || !m_LeftPanel->Visible)
            return;
        // Drawn at the picture's size in pixels (the UI's scale included), as the Material window does.
        const NoxUI::UIRect bounds = image->GetBounds();
        const NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        const float scale = ctx ? ctx->GetEffectiveUIScale() : 1.0f;
        const uint32_t width = static_cast<uint32_t>(std::max(bounds.Width() * scale, 0.0f));
        const uint32_t height = static_cast<uint32_t>(std::max(bounds.Height() * scale, 0.0f));
        Texture2D* texture = width >= 16 && height >= 16 ? AssetPreviewRenderer::Get().GetLivePreview(m_PreviewMaterial, width, height, m_MaterialView) : nullptr;
        image->TextureId = texture ? texture->GetDescriptorIndexSlot() : ~0u;
    }

    void NodeGraphEditor::SyncPreviewMaterial(uint32_t outputs)
    {
        // What the graph sets decides how its material draws: Opacity -> translucent, Opacity Mask -> masked, Custom Light /
        // Custom Ambient -> Custom Lit (the graph's own lighting); else opaque Default Lit.
        Material* material = m_PreviewMaterial != 0 ? AssetManager::FindLoadedAsset<Material>(m_PreviewMaterial) : nullptr;
        if (!material)
            return;
        MaterialData& data = material->GetData();
        const AlphaMode mode = (outputs & MaterialGraphOutputOpacity) != 0 ? AlphaMode::Blend
                             : (outputs & MaterialGraphOutputOpacityMask) != 0 ? AlphaMode::Mask : AlphaMode::Opaque;
        const MaterialShadingModel model = (outputs & (MaterialGraphOutputCustomLight | MaterialGraphOutputCustomAmbient)) != 0
                                         ? MaterialShadingModel::CustomLit : MaterialShadingModel::DefaultLit;
        if (data.Mode == mode && data.ShadingModel == model)
            return;
        data.Mode = mode;
        data.ShadingModel = model;
        AssetPreviewRenderer::Get().RefreshAsset(m_PreviewMaterial); // (placed again: its draw bucket follows the mode)
        Renderer::MarkMeshMaterialsChanged();
    }

    void NodeGraphEditor::RebuildPalette()
    {
        m_PaletteDirty = false;
        if (!m_Palette || !m_Asset)
            return;
        m_Palette->ClearChildren();
        // Unreal's Palette: every node type by category; a name dragged onto the graph is that node there. A search opens every
        // category and keeps the names holding it.
        std::string filter = m_PaletteFilter;
        std::transform(filter.begin(), filter.end(), filter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent();
        const std::vector<const NodeTypeDesc*> types = NodeGraphCanvas::PaletteTypes(m_Asset->Graph.Domain);
        size_t shown = 0;
        for (size_t i = 0; i < types.size();)
        {
            const std::string category = types[i]->Category.empty() ? std::string("Other") : types[i]->Category;
            size_t end = i;
            std::vector<const NodeTypeDesc*> matching;
            while (end < types.size() && (types[end]->Category.empty() ? std::string("Other") : types[end]->Category) == category)
            {
                std::string name = types[end]->TypeName;
                std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (filter.empty() || name.find(filter) != std::string::npos)
                    matching.push_back(types[end]);
                ++end;
            }
            i = end;
            if (matching.empty())
                continue;
            const bool open = !filter.empty() || m_PaletteOpen[category];
            Ref<ParameterRow> header(new ParameterRow(context));
            header->StyleClass = "PaletteCategoryRow";
            header->OnSelect = [this, category]()
            {
                m_PaletteOpen[category] = !m_PaletteOpen[category];
                m_PaletteDirty = true;
            };
            header->AddChild(Ref<IconGlyph>(new IconGlyph(open ? "lucide:chevron-down" : "lucide:chevron-right", NoxUI::UIThemeToken{ "TextMuted", { 0.439f, 0.478f, 0.549f, 1.0f } })));
            header->AddChild(Ref<ColorDot>(new ColorDot(NodeGraphCanvas::CategoryColorOf(category), true)));
            Ref<NoxUI::UILabel> title = PanelChrome::Text(category, "PaletteCategory");
            title->WordWrap = false;
            title->HitTestMode = NoxUI::UIHitTestMode::None;
            header->AddChild(title);
            m_Palette->AddChild(header);
            if (!open)
                continue;
            for (const NodeTypeDesc* type : matching)
            {
                Ref<ParameterRow> item(new ParameterRow(context));
                item->StyleClass = "PaletteItemRow";
                item->Tooltip = "Drag onto the graph to add a " + type->TypeName + " node";
                const std::string typeName = type->TypeName;
                item->OnDragStart = [typeName]() -> std::optional<NoxUI::UIDragPayload>
                {
                    NoxUI::UIDragPayload payload;
                    payload.Type = NodeGraphCanvas::kNodeTypeDragType;
                    payload.Text = typeName;
                    return payload;
                };
                Ref<NoxUI::UILabel> name = PanelChrome::Text(type->TypeName, "PaletteItem");
                name->WordWrap = false;
                name->HitTestMode = NoxUI::UIHitTestMode::None;
                item->AddChild(name);
                m_Palette->AddChild(item);
                ++shown;
            }
        }
        if (types.empty() || (!filter.empty() && shown == 0))
            m_Palette->AddChild(PanelChrome::MutedLabel(types.empty() ? "No node types for this graph." : "No node holds \"" + m_PaletteFilter + "\"."));
    }

    void NodeGraphEditor::Update()
    {
        if (!m_Asset)
            return;
        FollowDiskChanges();
        // A finished edit is one history step: a value dragged in Details is finished when the mouse button comes up.
        if (m_EditPending && !NoxUI::UIContext::IsMouseButtonHeld())
            CommitHistory();
        if (m_ParametersDirty)
            RebuildParameters();
        ResolvePath();
        if (!m_PreviewSearched)
            FindPreviewMesh();
        if (m_DetailsDirty)
            RebuildDetails();
        if (m_CompileStatus)
        {
            if (const Renderer* renderer = Application::Get().GetRenderer())
            {
                const Renderer::CustomLitStatus& gpu = renderer->GetCustomLitStatus();
                if (gpu.Version != m_LastGpuBuildVersion || gpu.Building != m_LastGpuBuilding ||
                    gpu.GraphsLive != m_LastGpuGraphsLive || m_Dirty != m_LastCompileDirty)
                {
                    m_LastGpuBuildVersion = gpu.Version;
                    m_LastGpuBuilding = gpu.Building;
                    m_LastGpuGraphsLive = gpu.GraphsLive;
                    m_LastCompileDirty = m_Dirty;
                    m_CompileStatusDirty = true;
                }
            }
        }
        if (m_CompileStatusDirty)
            RefreshCompileStatus();
        if (m_PaletteDirty)
            RebuildPalette();
        UpdateMaterialPreview();
        if (m_PreviewBox)
        {
            if (m_PreviewDirty)
                RebuildPreview();
            if (m_Asset->Graph.Domain == kAudioGraphDomain)
                UpdateAudioPreview();
            else
                UpdateAnimationPreview();
        }
        RefreshToolbar();
    }

    void NodeGraphEditor::FollowDiskChanges()
    {
        // The file changed on disk (a pull, another tool, MCP): the asset manager reloaded it. Without edits of this window the
        // graph was replaced in place -- the window takes it (an undo step: Ctrl+Z goes back to what it showed) and builds its
        // rows again, which pointed into the old graph. With unsaved edits the new version waits (DiskGraph) and the window says so.
        if (m_Asset->DiskVersion == m_DiskVersion)
            return;
        m_DiskVersion = m_Asset->DiskVersion;
        if (m_Asset->DiskGraph)
        {
            if (Notify)
                Notify({ NoxUI::UINotificationSeverity::Warning, m_Title + " changed on disk",
                         "Your unsaved edits are kept: Save writes them over the file; closing the window and choosing Don't Save takes the file's version." });
            return;
        }
        ClosePopup();
        m_CompileStatusDirty = true;
        m_UndoStack.push_back(std::move(m_Committed));
        m_RedoStack.clear();
        m_Committed = m_Asset->Graph;
        m_EditPending = false;
        ResolvePath();
        if (m_Canvas)
            m_Canvas->ReloadGraph();
        RebuildParameters();
        RebuildDetails();
        if (Notify)
            Notify({ NoxUI::UINotificationSeverity::Info, m_Title + " reloaded", "The file changed on disk (Ctrl+Z goes back to what was shown)." });
    }

    void NodeGraphEditor::RefreshToolbar()
    {
        if (m_SaveButton)
        {
            // Only something to save makes it a button to press (Unreal greys it out too).
            RefreshSaveButton(*m_SaveButton, m_Dirty, m_Handle, "Ctrl+S in this window");
        }
        if (m_UndoButton)
            m_UndoButton->SetEnabled(!m_UndoStack.empty() || m_EditPending);
        if (m_RedoButton)
            m_RedoButton->SetEnabled(!m_RedoStack.empty() && !m_EditPending);
        if (m_Status)
        {
            const size_t nodes = m_Asset ? m_Asset->Graph.Nodes.size() : 0;
            const std::string text = m_Kind + " \xC2\xB7 " + std::to_string(nodes) + (nodes == 1 ? " node" : " nodes");
            if (m_Status->Text != text)
                m_Status->Text = text;
        }
    }

    bool NodeGraphEditor::HandleKey(const NoxUI::UIKeyEvent& e)
    {
        if ((e.Modifiers & NoxUI::UIMod::Ctrl) == 0)
            return false;
        switch (static_cast<NoxUI::UIKey>(e.KeyCode))
        {
        case NoxUI::UIKey::S: Save(); return true;
        case NoxUI::UIKey::Z: if (e.Modifiers & NoxUI::UIMod::Shift) Redo(); else Undo(); return true;
        case NoxUI::UIKey::Y: Redo(); return true;
        default: return false;
        }
    }

    void NodeGraphEditor::OnCanvasEdited(bool structural)
    {
        MarkEdited(structural);
        m_DetailsDirty = true; // (a wire into an input: its value row shows "connected")
    }

    void NodeGraphEditor::MarkEdited(bool structural)
    {
        if (!m_Asset)
            return;
        m_Dirty = true;
        m_EditPending = true;
        m_Asset->HasUnsavedEdits = true;
        // What the graph computes changed: compiled again, so a playing scene uses it now (moving a node changes nothing to run).
        if (structural)
        {
            m_Asset->Recompile();
            m_CompileStatusDirty = true;
        }
    }

    void NodeGraphEditor::CommitHistory()
    {
        constexpr size_t kMaxSteps = 200;
        m_UndoStack.push_back(std::move(m_Committed));
        if (m_UndoStack.size() > kMaxSteps)
            m_UndoStack.erase(m_UndoStack.begin());
        m_Committed = m_Asset->Graph;
        m_RedoStack.clear();
        m_EditPending = false;
    }

    void NodeGraphEditor::RestoreGraph(NodeGraph graph)
    {
        ClosePopup(); // (its rows point into the graph being replaced)
        m_CompileStatusDirty = true;
        m_Asset->Graph = std::move(graph);
        m_Committed = m_Asset->Graph;
        m_EditPending = false;
        m_Dirty = true;
        m_Asset->HasUnsavedEdits = true;
        m_Asset->Recompile();
        ResolvePath(); // (a state's graph shown lives inside the graph that was replaced: the canvas takes its new address)
        if (m_Canvas)
            m_Canvas->ReloadGraph();
        // The Details and Parameters rows pointed into the graph that was replaced: built again now, before anything uses them.
        RebuildParameters();
        RebuildDetails();
    }

    void NodeGraphEditor::Undo()
    {
        if (!m_Asset)
            return;
        if (m_EditPending)
            CommitHistory(); // an edit not finished yet is undone as a step of its own
        if (m_UndoStack.empty())
            return;
        m_RedoStack.push_back(m_Asset->Graph);
        NodeGraph previous = std::move(m_UndoStack.back());
        m_UndoStack.pop_back();
        RestoreGraph(std::move(previous));
    }

    void NodeGraphEditor::Redo()
    {
        if (!m_Asset || m_RedoStack.empty() || m_EditPending)
            return; // (something edited since the undo: redoing would throw it away)
        m_UndoStack.push_back(m_Asset->Graph);
        NodeGraph next = std::move(m_RedoStack.back());
        m_RedoStack.pop_back();
        RestoreGraph(std::move(next));
    }

    void NodeGraphEditor::Save()
    {
        auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
        if (!m_Asset || !assets || !m_Dirty)
            return; // (Ctrl+S with nothing changed: nothing to write, no toast)
        const auto found = assets->GetAssetRegistry().find(m_Handle);
        if (found == assets->GetAssetRegistry().end())
        {
            NOX_CORE_ERROR("Graph save: handle {} is not in the asset registry", static_cast<uint64_t>(m_Handle));
            return;
        }
        if (m_EditPending)
            CommitHistory();
        const std::filesystem::path path = Project::GetActiveAssetDirectory() / found->second.FilePath;
        if (!NodeGraphSerializer::Serialize(path, m_Asset->Graph))
        {
            if (Notify)
                Notify({ NoxUI::UINotificationSeverity::Error, "Graph not saved", path.filename().string() + " could not be written -- see the Output Log." });
            return;
        }
        m_Dirty = false;
        m_Asset->HasUnsavedEdits = false;
        m_Asset->DiskGraph.reset(); // (a version from disk that waited is overwritten now: closing must not bring it back)
        assets->NoteSourceWritten(m_Handle); // (its own save is no change on disk to reload)
        if (Notify)
            Notify({ NoxUI::UINotificationSeverity::Success, "Graph saved", found->second.FilePath.generic_string() });
    }

    bool NodeGraphEditor::ApplyExternalEdit(NodeGraph replacement)
    {
        if (!m_Asset)
            return false;
        if (m_EditPending)
            CommitHistory();
        m_UndoStack.push_back(m_Asset->Graph);
        m_RedoStack.clear();
        RestoreGraph(std::move(replacement)); // (marks it edited, recompiles, rebuilds the rows)
        Save();
        return !m_Dirty;
    }

    bool NodeGraphEditor::RevertToDisk()
    {
        if (!m_Asset)
            return false;
        if (!m_Dirty && !m_Asset->DiskGraph)
            return true;
        NodeGraph fromDisk;
        if (m_Asset->DiskGraph)
        {
            // The file changed while this window had edits: that version is what the file holds.
            fromDisk = std::move(*m_Asset->DiskGraph);
            m_Asset->DiskGraph.reset();
        }
        else
        {
            bool read = false;
            if (auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr)
            {
                const auto& registry = assets->GetAssetRegistry();
                if (const auto found = registry.find(m_Handle); found != registry.end())
                    read = NodeGraphSerializer::Deserialize(Project::GetActiveAssetDirectory() / found->second.FilePath, fromDisk);
            }
            if (!read)
            {
                if (Notify)
                    Notify({ NoxUI::UINotificationSeverity::Error, "Changes not discarded",
                             m_Title + ": the file could not be read back -- see the Output Log. The edits stay." });
                return false;
            }
        }
        ClosePopup();
        m_CompileStatusDirty = true;
        m_Asset->Graph = std::move(fromDisk);
        m_Asset->HasUnsavedEdits = false;
        m_Asset->Recompile();
        m_Committed = m_Asset->Graph;
        m_UndoStack.clear();
        m_RedoStack.clear();
        m_EditPending = false;
        m_Dirty = false;
        ResolvePath();
        if (m_Canvas)
            m_Canvas->ReloadGraph();
        m_ParametersDirty = true;
        m_DetailsDirty = true;
        return true;
    }

    // ------------------------------------------------------------------------------------------------------------------------------

    void NodeGraphEditor::RebuildParameters()
    {
        m_ParametersDirty = false;
        m_PreviewDirty = true; // (the preview lists the parameters too)
        if (!m_Parameters)
            return;
        m_Parameters->ClearChildren();
        if (!m_Asset)
            return;

        // The heading with "+" (Float / Int / Bool / Trigger), then one compact row per parameter.
        Ref<NoxUI::UIStackBox> header = PanelChrome::Row("GraphPaneHeader", 6.0f, false);
        header->AddChild(PanelChrome::Text("Parameters", "GraphPaneTitle"));
        header->AddChild(PanelChrome::Filler());
        Ref<NoxUI::UIButton> add = PanelChrome::Button("ViewportBarButton", "Add Parameter", "lucide:plus",
                                                       "Add Parameter: a value the game sets from scripts (Animator.SetFloat ...) and the graph reads", true, {});
        NoxUI::UIButton* addRaw = add.get();
        add->OnClick = [this, addRaw]()
        {
            NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
            if (!ctx)
                return;
            auto addParameter = [this](NodeGraphValue value, bool trigger)
            {
                std::vector<GraphParameter>& parameters = m_Asset->Graph.Parameters;
                std::string name = "NewParameter";
                for (int n = 2; std::any_of(parameters.begin(), parameters.end(), [&](const GraphParameter& p) { return p.Name == name; }); ++n)
                    name = "NewParameter" + std::to_string(n);
                parameters.push_back({ name, value, trigger });
                m_SelectedParameter = static_cast<int>(parameters.size()) - 1;
                MarkEdited(true);
                m_ParametersDirty = true;
                m_DetailsDirty = true;
            };
            std::vector<NoxUI::UIMenuItem> items;
            items.push_back({ "Float", "", [addParameter]() { addParameter(0.0f, false); } });
            items.push_back({ "Int", "", [addParameter]() { addParameter(int32_t(0), false); } });
            items.push_back({ "Bool", "", [addParameter]() { addParameter(false, false); } });
            items.push_back({ "Trigger", "", [addParameter]() { addParameter(false, true); }, false, true, false, false, "Fired once (a jump, a hit): true for one update." });
            NoxUI::UIMenuPopup::ShowPopupMenu(*ctx, addRaw->GetBounds(), std::move(items));
        };
        header->AddChild(add);
        m_Parameters->AddChild(header);

        std::vector<GraphParameter>& parameters = m_Asset->Graph.Parameters;
        if (m_SelectedParameter >= static_cast<int>(parameters.size()))
            m_SelectedParameter = -1;
        NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent();
        for (size_t index = 0; index < parameters.size(); ++index)
        {
            const GraphParameter& parameter = parameters[index];
            Ref<ParameterRow> row(new ParameterRow(context));
            row->Tooltip = "Click: its settings in Details. Drag onto the graph for a node that reads it. Right-click: Delete.";
            row->IsSelected = [this, index]() { return m_SelectedParameter == static_cast<int>(index); };
            row->OnSelect = [this, index]()
            {
                m_SelectedParameter = static_cast<int>(index);
                m_DetailsDirty = true;
            };
            row->OnContext = [this, index](const NoxUI::UIVec2& at)
            {
                NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
                if (!ctx)
                    return;
                std::vector<NoxUI::UIMenuItem> items;
                items.push_back({ "Delete", "", [this, index]() { DeleteParameter(index); }, false, true, false, false,
                                  "Nodes reading it then read nothing (their value is the type's default)" });
                NoxUI::UIMenuPopup::ShowContextMenu(*ctx, at, std::move(items));
            };
            // Dragged onto the canvas: a Get node of it there.
            row->OnDragStart = [this, index]() -> std::optional<NoxUI::UIDragPayload>
            {
                if (!m_Asset || index >= m_Asset->Graph.Parameters.size())
                    return std::nullopt;
                NoxUI::UIDragPayload payload;
                payload.Type = NodeGraphCanvas::kParameterDragType;
                payload.Text = m_Asset->Graph.Parameters[index].Name;
                return payload;
            };
            row->AddChild(Ref<ColorDot>(new ColorDot(ParameterColor(parameter))));
            Ref<NoxUI::UILabel> name = PanelChrome::Text(parameter.Name, "GraphParameterName");
            name->WordWrap = false;
            name->HitTestMode = NoxUI::UIHitTestMode::None;
            row->AddChild(name);
            Ref<NoxUI::UILabel> type = PanelChrome::Text(GraphParameterTypeName(parameter), "GraphParameterType");
            type->WordWrap = false;
            type->HitTestMode = NoxUI::UIHitTestMode::None;
            row->AddChild(type);
            row->AddChild(PanelChrome::Filler());
            Ref<NoxUI::UILabel> value = PanelChrome::Text(ParameterValueText(parameter), "GraphParameterValue");
            value->WordWrap = false;
            value->HitTestMode = NoxUI::UIHitTestMode::None;
            row->AddChild(value);
            m_Parameters->AddChild(row);
        }
        Ref<NoxUI::UILabel> hint = PanelChrome::MutedLabel(parameters.empty()
            ? "None yet. A parameter is set by the game and read in the graph with a Get node (right-click the canvas)."
            : "Drag onto the graph for a node that reads it");
        hint->WordWrap = true;
        hint->WidthMode = NoxUI::UISizeMode::Fill;
        hint->StyleClasses = { "GraphPaneNote" };
        m_Parameters->AddChild(hint);
    }

    void NodeGraphEditor::DeleteParameter(size_t index)
    {
        std::vector<GraphParameter>& list = m_Asset->Graph.Parameters;
        if (index < list.size())
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));
        m_SelectedParameter = -1;
        MarkEdited(true);
        m_ParametersDirty = true;
        m_DetailsDirty = true;
    }

    void NodeGraphEditor::BuildParameterDetails(size_t index)
    {
        GraphParameter& parameter = m_Asset->Graph.Parameters[index];
        Ref<NoxUI::UIStackBox> body(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 4.0f));
        body->WidthMode = NoxUI::UISizeMode::Fill;
        m_Details->AddChild(body);
        InspectorCardBuilder builder{ body, [this](bool) { MarkEdited(true); m_ParametersDirty = true; }, NoxUI::UIContext::GetCurrent() };
        auto lastName = std::make_shared<std::string>(parameter.Name);
        builder.AddString("Name", &parameter.Name, "Name", [this, index, lastName]()
        {
            // Every node and transition rule reading it follows the new name.
            GraphParameter& renamed = m_Asset->Graph.Parameters[index];
            RenameParameterReferences(m_Asset->Graph, *lastName, renamed.Name);
            *lastName = renamed.Name;
            m_ParametersDirty = true;
        });
        builder.AddReadonly("Type", GraphParameterTypeName(parameter));
        if (!parameter.IsTrigger)
        {
            if (auto* value = std::get_if<float>(&parameter.DefaultValue))
                builder.AddFloat("Default", value, 0.01f);
            else if (auto* number = std::get_if<int32_t>(&parameter.DefaultValue))
                builder.AddInt32("Default", number);
            else if (auto* flag = std::get_if<bool>(&parameter.DefaultValue))
                builder.AddBool("Default", flag);
        }
        Ref<NoxUI::UIButton> remove = PanelChrome::Button("Button", "Delete", "lucide:trash-2",
                                                          "Delete: nodes reading it then read nothing (their value is the type's default)", false,
                                                          [this, index]() { DeleteParameter(index); });
        remove->HAlign = NoxUI::UIAlignment::End;
        body->AddChild(remove);
    }

    void NodeGraphEditor::RebuildDetails()
    {
        m_DetailsDirty = false;
        if (!m_Details)
            return;
        m_Details->ClearChildren();
        Ref<NoxUI::UIStackBox> header = PanelChrome::Row("GraphPaneHeader", 8.0f, false);
        header->AddChild(PanelChrome::Text("Details", "GraphPaneTitle"));
        m_Details->AddChild(header);
        if (!m_Asset || !m_Canvas)
            return;
        // A parameter picked in the list: its settings (Unreal's My Blueprint variable in Details).
        if (m_SelectedParameter >= 0 && m_SelectedParameter < static_cast<int>(m_Asset->Graph.Parameters.size()))
        {
            header->AddChild(PanelChrome::Text(m_Asset->Graph.Parameters[static_cast<size_t>(m_SelectedParameter)].Name, "GraphPaneSubject"));
            BuildParameterDetails(static_cast<size_t>(m_SelectedParameter));
            return;
        }
        if (m_ShownMachine)
        {
            BuildMachineDetails(*m_ShownMachine);
            return;
        }
        const std::vector<uint32_t>& selection = m_Canvas->GetSelectedNodes();
        if (selection.empty())
        {
            m_Details->AddChild(MutedLabel("Select a node to edit its properties.\n\nRight-click the canvas to add a node; drag from a pin to "
                                           "connect; Alt+click a pin to cut its wires; double-click a wire for a reroute; F frames the graph.", 13.5f));
            return;
        }
        if (selection.size() > 1)
        {
            m_Details->AddChild(MutedLabel(std::to_string(selection.size()) + " nodes selected.", 14.0f));
            return;
        }
        NodeGraph& graph = m_Canvas->GetGraph() ? *m_Canvas->GetGraph() : m_Asset->Graph; // (a state's graph when one is open)
        GraphNode* node = nullptr;
        for (GraphNode& candidate : graph.Nodes)
            if (candidate.Id == selection.front())
                node = &candidate;
        if (!node)
            return;
        const NodeTypeDesc* type = NodeTypeRegistry::Find(graph.Domain, node->TypeName);
        Ref<NoxUI::UILabel> name(new NoxUI::UILabel(node->TypeName, 15.5f));
        m_Details->AddChild(name);
        if (!type)
        {
            m_Details->AddChild(MutedLabel("This node's type is not registered in this build: it is kept as it is.", 13.5f));
            return;
        }
        if (!type->Category.empty())
            m_Details->AddChild(MutedLabel(type->Category + (node->Id == graph.OutputNode ? "   |   the graph's output" : std::string()), 13.5f));

        Ref<NoxUI::UIStackBox> body(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 4.0f));
        body->WidthMode = NoxUI::UISizeMode::Fill;
        m_Details->AddChild(body);
        InspectorCardBuilder builder{ body, [this](bool) { MarkEdited(true); }, NoxUI::UIContext::GetCurrent() };
        const uint32_t nodeId = node->Id;
        auto addProperty = [&](const std::string& key, const std::string& label)
        {
            AddValueEditor(builder, nodeId, key, label, [this]() { m_DetailsDirty = true; });
        };

        // Properties the type declares, in its order (the variable input count is the + / - Pin buttons').
        std::unordered_set<std::string> shown{ kVariableInputCountProperty };
        bool anyProperty = false;
        for (const auto& [key, defaultValue] : type->DefaultProperties)
        {
            if (shown.contains(key))
                continue;
            if (!anyProperty)
                builder.AddSubheader("Properties");
            anyProperty = true;
            node->Properties.try_emplace(key, defaultValue);
            addProperty(key, key == kParameterReferenceProperty ? "Parameter" : key);
            shown.insert(key);
        }

        // The value inputs: the value each uses while no wire comes in.
        const NodePinList pins = ResolveNodePins(*type, node->Properties);
        bool anyInput = false;
        for (uint32_t pin = 0; pin < pins.Inputs.size(); ++pin)
        {
            const std::string& pinName = pins.Inputs[pin].Name;
            if (shown.contains(pinName) || !node->Properties.contains(pinName))
                continue;
            if (!anyInput)
                builder.AddSubheader("Inputs", "The value an input uses while no wire comes into it");
            anyInput = true;
            shown.insert(pinName);
            const bool connected = std::any_of(graph.Links.begin(), graph.Links.end(),
                                               [&](const GraphLink& l) { return l.ToNode == node->Id && l.ToPin == pin; });
            if (connected)
                builder.AddReadonly(pinName, "connected");
            else
                addProperty(pinName, pinName);
        }

        // Unreal's Add Pin: one more of the type's variable input group, or the last one away (its wires with it).
        if (!type->VariableInputs.empty())
        {
            const uint32_t variable = VariableInputCount(*type, node->Properties);
            Ref<NoxUI::UIStackBox> row(new NoxUI::UIStackBox(NoxUI::UIOrientation::Horizontal, 6.0f));
            Ref<NoxUI::UIButton> addPin(new NoxUI::UIButton("Add Pin", [this, nodeId, type, variable]()
            {
                for (GraphNode& n : ShownGraph().Nodes)
                {
                    if (n.Id != nodeId)
                        continue;
                    for (const NodePinDesc& pin : type->VariableInputs)
                        if (const auto literal = type->VariableInputLiterals.find(pin.Name); literal != type->VariableInputLiterals.end())
                            n.Properties.try_emplace(pin.Name + " " + std::to_string(variable), literal->second);
                    n.Properties[kVariableInputCountProperty] = static_cast<int32_t>(variable + 1);
                }
                MarkEdited(true);
                m_DetailsDirty = true;
            }));
            row->AddChild(addPin);
            if (variable > type->MinVariableInputs)
            {
                Ref<NoxUI::UIButton> removePin(new NoxUI::UIButton("- Pin", [this, nodeId, type, variable, inputCount = static_cast<uint32_t>(pins.Inputs.size())]()
                {
                    const uint32_t firstOfLast = inputCount - static_cast<uint32_t>(type->VariableInputs.size());
                    std::erase_if(ShownGraph().Links, [&](const GraphLink& l) { return l.ToNode == nodeId && l.ToPin >= firstOfLast; });
                    for (GraphNode& n : ShownGraph().Nodes)
                    {
                        if (n.Id != nodeId)
                            continue;
                        for (const NodePinDesc& pin : type->VariableInputs)
                            n.Properties.erase(pin.Name + " " + std::to_string(variable - 1));
                        n.Properties[kVariableInputCountProperty] = static_cast<int32_t>(variable - 1);
                    }
                    MarkEdited(true);
                    m_DetailsDirty = true;
                }));
                row->AddChild(removePin);
            }
            builder.AddRow("Inputs", row, "Add or remove one of the node's repeating inputs");
        }

        // Anything else the node carries (a property its type no longer declares is kept, shown here).
        bool anyOther = false;
        for (auto& [key, value] : node->Properties)
        {
            if (shown.contains(key))
                continue;
            if (!anyOther)
                builder.AddSubheader("Other");
            anyOther = true;
            shown.insert(key);
            builder.AddReadonly(key, "kept from an older version of the node");
        }
        if (!anyProperty && !anyInput && type->VariableInputs.empty())
            m_Details->AddChild(MutedLabel("This node has nothing to set."));
    }

    // ------------------------------------------------------------------------------------------------------------------------------

    void NodeGraphEditor::AddValueEditor(InspectorCardBuilder& builder, uint32_t nodeId, const std::string& key, const std::string& label,
                                           std::function<void()> rebuild)
    {
        NodeGraph& graph = ShownGraph();
        GraphNode* node = nullptr;
        for (GraphNode& candidate : graph.Nodes)
            if (candidate.Id == nodeId)
                node = &candidate;
        const NodeTypeDesc* type = node ? NodeTypeRegistry::Find(graph.Domain, node->TypeName) : nullptr;
        if (!node || !type)
            return;
        auto edited = [this]() { MarkEdited(true); };
        NodeGraphValue& value = node->Properties[key];
        if (key == kParameterReferenceProperty)
        {
            std::vector<std::string> names;
            int selected = -1;
            for (const GraphParameter& parameter : m_Asset->Graph.Parameters) // (the asset's: a state's graph reads them too)
            {
                if (!type->ParameterType.empty() && type->ParameterType != GraphParameterTypeName(parameter))
                    continue;
                if (const auto* current = std::get_if<std::string>(&value); current && *current == parameter.Name)
                    selected = static_cast<int>(names.size());
                names.push_back(parameter.Name);
            }
            if (names.empty())
            {
                builder.AddReadonly(label, "No parameter of this type (Add on the left)");
                return;
            }
            builder.AddEnum(label, names, selected, [this, nodeId, names](int index)
            {
                for (GraphNode& n : ShownGraph().Nodes)
                    if (n.Id == nodeId && index >= 0 && index < static_cast<int>(names.size()))
                        n.Properties[kParameterReferenceProperty] = names[static_cast<size_t>(index)];
                MarkEdited(true);
            });
            return;
        }
        const auto hint = type->PropertyAssetTypeHints.find(key);
        const auto range = type->PropertyRanges.find(key);
        const auto choices = type->PropertyEnums.find(key);
        const bool bone = hint != type->PropertyAssetTypeHints.end() && hint->second == "Bone";
        if (auto* flag = std::get_if<bool>(&value))
            builder.AddBool(label, flag, edited);
        else if (auto* number = std::get_if<int32_t>(&value))
        {
            if (choices != type->PropertyEnums.end())
                builder.AddEnum(label, choices->second, *number, [this, number](int index) { *number = index; MarkEdited(true); });
            else if (range != type->PropertyRanges.end()) // (e.g. an Instrument node's Voices, 1 .. 32)
                builder.AddInt32(label, number, static_cast<int32_t>(range->second.first), static_cast<int32_t>(range->second.second), edited);
            else
                builder.AddInt32(label, number, 0, 0, edited);
        }
        else if (auto* real = std::get_if<float>(&value))
        {
            if (range != type->PropertyRanges.end())
                builder.AddSlider(label, real, range->second.first, range->second.second, edited);
            else
                builder.AddFloat(label, real, 0.01f, 0.0f, 0.0f, "{:.3f}", edited);
        }
        else if (auto* pair = std::get_if<glm::vec2>(&value))
            builder.AddVec2(label, pair, 0.01f, edited);
        else if (auto* color = std::get_if<glm::vec4>(&value))
            builder.AddColor4(label, color, edited);
        else if (auto* handle = std::get_if<uint64_t>(&value))
        {
            std::vector<AssetType> accepted;
            if (hint != type->PropertyAssetTypeHints.end())
                if (const AssetType assetType = AssetTypeFromString(hint->second); assetType != AssetType::None)
                    accepted.push_back(assetType);
            builder.AddAssetSlot(label, AssetHandle(*handle), accepted, [this, handle](AssetHandle picked)
            {
                *handle = static_cast<uint64_t>(picked);
                MarkEdited(true);
                m_PreviewSearched = m_PreviewMesh != 0; // (a clip picked: the bone list may now find its skeleton)
            });
        }
        else if (auto* text = bone ? std::get_if<std::string>(&value) : nullptr)
        {
            // A bone: a button reading the bone (marked when the preview skeleton has no bone of that name) that opens the picker.
            const Skeleton* skeleton = m_PreviewSkeleton != 0 ? AssetManager::FindLoadedAsset<Skeleton>(m_PreviewSkeleton) : nullptr;
            const bool known = !skeleton || text->empty() ||
                               std::any_of(skeleton->AllNodes.begin(), skeleton->AllNodes.end(), [&](const Node* n) { return n && n->Name == *text; });
            Ref<NoxUI::UIButton> pick(new NoxUI::UIButton(text->empty() ? std::string("(pick a bone)") : *text + (known ? "" : "  (not in the skeleton)")));
            pick->WidthMode = NoxUI::UISizeMode::Fill;
            pick->Tooltip = skeleton ? "Pick from the preview skeleton's bones, or type a name" : "Type the bone's name, or pick a preview mesh to list its bones";
            NoxUI::UIButton* raw = pick.get();
            pick->OnClick = [this, nodeId, key, raw]() { ShowBonePicker(nodeId, key, raw->GetBounds()); };
            // (the button follows the value: a pick or an undo changes it)
            NoxUI::AppendSync(*raw, [this, nodeId, key, raw]()
            {
                for (const GraphNode& n : ShownGraph().Nodes)
                    if (n.Id == nodeId)
                        if (const auto found = n.Properties.find(key); found != n.Properties.end())
                            if (const auto* name = std::get_if<std::string>(&found->second))
                            {
                                const std::string shown = name->empty() ? std::string("(pick a bone)") : *name;
                                if (raw->GetText().rfind(shown, 0) != 0)
                                    raw->SetText(shown);
                            }
            });
            builder.AddRow(label, pick);
        }
        else if (auto* plain = std::get_if<std::string>(&value))
            builder.AddString(label, plain, "", edited);
        else if (std::holds_alternative<NodeGraphCurve>(value))
        {
            // The curve drawn and shaped by hand, then its keys as numbers, + Key and Smooth.
            const auto curveOf = [this, nodeId, key]() -> NodeGraphCurve*
            {
                for (GraphNode& n : ShownGraph().Nodes)
                    if (n.Id == nodeId)
                        if (auto found = n.Properties.find(key); found != n.Properties.end())
                            return std::get_if<NodeGraphCurve>(&found->second);
                return nullptr;
            };
            builder.AddSubheader(label, "x (what comes in) -> y (what goes out)");
            // The curve to see and shape (UI::UICurveEditor over the node's keys): drag a key, double-click to add one, right-click a key
            // to remove it; the view follows the keys.
            Ref<NoxUI::UICurveEditor> view(new NoxUI::UICurveEditor({}));
            view->RangeMode = NoxUI::UICurveEditor::Range::FitKeys;
            view->AddOnDoubleClick = true;
            view->Keys = [curveOf]() -> std::vector<NoxUI::UIVec2>* { NodeGraphCurve* c = curveOf(); return c ? &c->Keys : nullptr; };
            view->Evaluator = [curveOf](float x) { const NodeGraphCurve* c = curveOf(); return c ? c->Evaluate(x) : 0.0f; };
            view->OnChanging = [this]() { MarkEdited(true); };
            view->OnKeyCountChanged = [this, rebuild]() { MarkEdited(true); if (rebuild) rebuild(); };
            view->HeightMode = NoxUI::UISizeMode::Fixed;
            view->FixedSize = { 0.0f, 120.0f };
            view->Padding = NoxUI::UIThickness::All(4.0f);
            view->Tooltip = "Drag a key; double-click to add one; right-click a key to remove it.";
            builder.Body->AddChild(view);
            NodeGraphCurve* curve = curveOf();
            for (size_t k = 0; curve && k < curve->Keys.size(); ++k)
            {
                // A key's x stays between its neighbours (the keys stay in order: no row jumps to another key).
                builder.AddVec2("Key " + std::to_string(k + 1), &curve->Keys[k], 0.01f, [this, curveOf, k]()
                {
                    if (NodeGraphCurve* c = curveOf(); c && k < c->Keys.size())
                    {
                        if (k > 0)
                            c->Keys[k].x = std::max(c->Keys[k].x, c->Keys[k - 1].x);
                        if (k + 1 < c->Keys.size())
                            c->Keys[k].x = std::min(c->Keys[k].x, c->Keys[k + 1].x);
                    }
                    MarkEdited(true);
                });
            }
            Ref<NoxUI::UIStackBox> row(new NoxUI::UIStackBox(NoxUI::UIOrientation::Horizontal, 6.0f));
            Ref<NoxUI::UIButton> addKey(new NoxUI::UIButton("Add Key", [this, curveOf, rebuild]()
            {
                if (NodeGraphCurve* c = curveOf())
                    c->Keys.push_back(c->Keys.empty() ? glm::vec2(0.0f) : c->Keys.back() + glm::vec2(1.0f, 0.0f));
                MarkEdited(true);
                if (rebuild)
                    rebuild();
            }));
            addKey->Tooltip = "A key one unit after the last";
            row->AddChild(addKey);
            if (curve && !curve->Keys.empty())
            {
                Ref<NoxUI::UIButton> removeKey(new NoxUI::UIButton("- Key", [this, curveOf, rebuild]()
                {
                    if (NodeGraphCurve* c = curveOf(); c && !c->Keys.empty())
                        c->Keys.pop_back();
                    MarkEdited(true);
                    if (rebuild)
                        rebuild();
                }));
                removeKey->Tooltip = "Removes the last key (right-click a key on the curve to remove that one)";
                row->AddChild(removeKey);
            }
            builder.AddRow("Keys", row);
            if (curve)
                builder.AddBool("Smooth", &curve->Smooth, edited, "Off: straight lines between the keys. On: smooth through them.");
        }
    }

    void NodeGraphEditor::ClosePopup()
    {
        ++*m_PopupGeneration; // (a popup asked to show again is not shown: it belonged to what is closing)
        if (m_PopupOpen && *m_PopupOpen && m_PopupContext) // (still up: its context is alive -- the flag drops with the popup)
            m_PopupContext->ClearOverlay();
        m_PopupOpen.reset();
        m_PopupContext = nullptr;
    }

    void NodeGraphEditor::DeferPopup(std::function<void()> show)
    {
        // Next frame, not from inside the click that changed the popup's shape (that would destroy the button running it); skipped
        // when the popup was closed meanwhile or the editor is gone.
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx)
        {
            show();
            return;
        }
        ctx->Defer([token = std::weak_ptr<uint32_t>(m_PopupGeneration), generation = *m_PopupGeneration, show = std::move(show)]()
        {
            const std::shared_ptr<uint32_t> alive = token.lock();
            if (alive && *alive == generation)
                show();
        });
    }

    void NodeGraphEditor::ShowValuePopup(uint32_t nodeId, const std::string& key, const NoxUI::UIRect& at)
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx || !m_Asset)
            return;
        // A bone opens its picker straight away (the popup would only hold its button).
        for (const GraphNode& n : ShownGraph().Nodes)
            if (n.Id == nodeId)
                if (const NodeTypeDesc* type = NodeTypeRegistry::Find(ShownGraph().Domain, n.TypeName))
                    if (const auto hint = type->PropertyAssetTypeHints.find(key); hint != type->PropertyAssetTypeHints.end() && hint->second == "Bone")
                    {
                        ShowBonePicker(nodeId, key, at);
                        return;
                    }
        Ref<NoxUI::UIStackBox> box(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 4.0f));
        box->Padding = NoxUI::UIThickness::All(10.0f);
        box->FixedSize = { 340.0f, 0.0f };
        InspectorCardBuilder builder{ box, [this](bool) { MarkEdited(true); }, ctx };
        AddValueEditor(builder, nodeId, key, key, [this, nodeId, key, at]() { DeferPopup([this, nodeId, key, at]() { ShowValuePopup(nodeId, key, at); }); });
        m_PopupOpen = NoxUI::UIPopup::Show(*ctx, at, box);
        m_PopupContext = ctx;
        m_DetailsDirty = true; // (Details shows the same value: built again so both point at it)
    }

    void NodeGraphEditor::ShowBonePicker(uint32_t nodeId, const std::string& key, const NoxUI::UIRect& at)
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx || !m_Asset)
            return;
        std::string current;
        for (const GraphNode& n : ShownGraph().Nodes)
            if (n.Id == nodeId)
                if (const auto found = n.Properties.find(key); found != n.Properties.end())
                    if (const auto* name = std::get_if<std::string>(&found->second))
                        current = *name;
        // Choosing: the value set (one step), the popup closed. Copied first: closing destroys the button that called it.
        auto choose = [this, nodeId, key, ctx](const std::string& bone)
        {
            const std::string chosen = bone;
            const uint32_t id = nodeId;
            const std::string property = key;
            NoxUI::UIContext* context = ctx;
            NodeGraphEditor* self = this;
            context->ClearOverlay(); // (nothing of this lambda is used after: it goes with the popup)
            for (GraphNode& n : self->ShownGraph().Nodes)
                if (n.Id == id)
                    n.Properties[property] = chosen;
            self->MarkEdited(true);
            self->m_DetailsDirty = true;
        };

        Ref<NoxUI::UIStackBox> box(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 6.0f));
        box->Padding = NoxUI::UIThickness::All(10.0f);
        box->FixedSize = { 300.0f, 0.0f };
        const Skeleton* skeleton = m_PreviewSkeleton != 0 ? AssetManager::FindLoadedAsset<Skeleton>(m_PreviewSkeleton) : nullptr;
        if (m_PreviewSkeleton != 0 && !skeleton)
            AssetManager::RequestAsset(m_PreviewSkeleton);
        if (!skeleton)
        {
            box->AddChild(MutedLabel(m_PreviewSkeleton != 0 ? "The preview skeleton is loading: open the picker again in a moment."
                                                             : "No preview mesh: pick the skeletal mesh this graph animates to list its bones, or type the bone's name below."));
            InspectorCardBuilder slot{ box, {}, ctx };
            slot.AddAssetSlot("Preview Mesh", m_PreviewMesh, { AssetType::Mesh }, [this, nodeId, key, at](AssetHandle mesh)
            {
                SetPreviewMesh(mesh);
                DeferPopup([this, nodeId, key, at]() { ShowBonePicker(nodeId, key, at); }); // (next frame: this slot goes with the popup)
            });
        }
        else
        {
            const std::string skeletonName = AssetDisplayName(m_PreviewSkeleton);
            box->AddChild(MutedLabel("Bones of " + skeletonName));
            // The skin's joints and the nodes above them (a mesh node under the armature is not a bone), in tree order.
            std::unordered_set<const Node*> joints;
            for (const Skin* skin : skeleton->Skins)
                if (skin)
                    joints.insert(skin->Joints.begin(), skin->Joints.end());
            std::function<bool(const Node*)> holdsJoint = [&](const Node* n)
            {
                if (!n)
                    return false;
                if (joints.empty() || joints.contains(n))
                    return true;
                return std::any_of(n->Children.begin(), n->Children.end(), [&](const Node* child) { return holdsJoint(child); });
            };
            auto bones = std::make_shared<std::vector<std::pair<std::string, int>>>();
            std::function<void(const Node*, int)> walk = [&](const Node* n, int depth)
            {
                if (!n || !holdsJoint(n))
                    return;
                bones->emplace_back(n->Name, depth);
                for (const Node* child : n->Children)
                    walk(child, depth + 1);
            };
            for (const Node* root : skeleton->RootNodes)
                walk(root, 0);

            Ref<NoxUI::UITextInput> search(new NoxUI::UITextInput("", "Search bones"));
            search->WidthMode = NoxUI::UISizeMode::Fill;
            box->AddChild(search);
            Ref<NoxUI::UIScrollView> scroll(new NoxUI::UIScrollView());
            scroll->WidthMode = NoxUI::UISizeMode::Fill;
            scroll->HeightMode = NoxUI::UISizeMode::Fixed;
            scroll->FixedSize = { 0.0f, 260.0f };
            box->AddChild(scroll);
            Ref<NoxUI::UIStackBox> list(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 1.0f));
            list->WidthMode = NoxUI::UISizeMode::Fill;
            scroll->AddChild(list);
            NoxUI::UIStackBox* listRaw = list.get();
            auto fill = [listRaw, bones, choose, current](const std::string& filterText)
            {
                listRaw->ClearChildren();
                std::string filter = filterText;
                std::transform(filter.begin(), filter.end(), filter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                for (const auto& [name, depth] : *bones)
                {
                    std::string lower = name;
                    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (!filter.empty() && lower.find(filter) == std::string::npos)
                        continue;
                    // Indented by depth while the whole tree shows; a flat list of matches while searching.
                    const std::string shown = (filter.empty() ? std::string(static_cast<size_t>(std::min(depth, 12)) * 2, ' ') : std::string()) + name;
                    Ref<NoxUI::UIButton> row(new NoxUI::UIButton(shown, [choose, name]() { choose(name); }));
                    row->WidthMode = NoxUI::UISizeMode::Fill;
                    if (name == current)
                        row->StyleVariant = "on";
                    listRaw->AddChild(row);
                }
            };
            search->OnChanged = [fill](const std::string& text) { fill(text); };
            fill("");
        }
        // Or typed (Enter): a bone the preview skeleton does not have (another rig), or clearing it.
        Ref<NoxUI::UITextInput> typed(new NoxUI::UITextInput(current, "Bone name, Enter to set"));
        typed->WidthMode = NoxUI::UISizeMode::Fill;
        typed->OnSubmit = [choose](const std::string& text) { choose(text); };
        box->AddChild(typed);
        m_PopupOpen = NoxUI::UIPopup::Show(*ctx, at, box);
        m_PopupContext = ctx;
    }

    void NodeGraphEditor::FindPreviewMesh()
    {
        m_PreviewSearched = true;
        auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
        if (!assets || !m_Asset || m_Asset->Graph.Domain == kAudioGraphDomain || m_Asset->Graph.Domain == kMaterialGraphDomain || m_PreviewMesh != 0)
            return;
        // The first clip the graph plays (in it or a state under it): a skeletal mesh cooked from the same model, else one in its folder.
        AssetHandle clip = 0;
        std::function<void(const NodeGraph&)> findClip = [&](const NodeGraph& graph)
        {
            for (const GraphNode& node : graph.Nodes)
            {
                for (const auto& [name, value] : node.Properties)
                    if (const auto* handle = std::get_if<uint64_t>(&value); handle && clip == 0 && *handle != 0 &&
                        AssetManager::IsAssetHandleValid(*handle) && AssetManager::GetAssetType(*handle) == AssetType::AnimationSequence)
                        clip = *handle;
                for (const NodeSubGraph& state : node.SubGraphs)
                    findClip(state.Graph);
            }
        };
        findClip(m_Asset->Graph);
        if (clip == 0)
            return;
        const AssetMetadata& clipMetadata = assets->GetMetadata(clip);
        AssetHandle sameSource = 0, sameFolder = 0;
        for (const auto& [handle, metadata] : assets->GetAssetRegistry())
        {
            if (metadata.Type != AssetType::Mesh)
                continue;
            if (!clipMetadata.SourceFilePath.empty() && metadata.SourceFilePath == clipMetadata.SourceFilePath && sameSource == 0)
                sameSource = handle;
            if (metadata.FilePath.parent_path() == clipMetadata.FilePath.parent_path() && sameFolder == 0)
                sameFolder = handle;
        }
        SetPreviewMesh(sameSource != 0 ? sameSource : sameFolder);
    }

    void NodeGraphEditor::SetPreviewMesh(AssetHandle mesh)
    {
        m_PreviewMesh = mesh;
        m_PreviewSkeleton = 0;
        if (mesh != 0)
            if (auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr)
                m_PreviewSkeleton = assets->FindSkeletonOf(mesh);
        if (m_PreviewSkeleton != 0)
            AssetManager::RequestAsset(m_PreviewSkeleton); // (loaded for the bone list)
        m_DetailsDirty = true;
    }

    void NodeGraphEditor::RefreshCompileStatus()
    {
        m_CompileStatusDirty = false;
        auto* pill = static_cast<CompileStatusPill*>(m_CompileStatus.get());
        if (!pill || !m_Asset)
            return;
        // Compiled here from the graph as it is on the canvas, so an error shows while editing.
        const MaterialGraphProgram program = CompileMaterialGraph(m_Asset->Graph);
        if (!program.Valid)
        {
            pill->Accent = NoxUI::ThemeColor("Danger", { 1.0f, 0.4f, 0.4f, 1.0f });
            pill->Pulsing = false;
            pill->Text = "Error: " + program.Error;
            pill->Tooltip = "Graph does not compile:\n" + program.Error;
            FillStats(pill->Accent, "Graph does not compile: " + program.Error, {}, {}, {});
            return;
        }
        static constexpr const char* kOutputNames[] = { "Base Color", "Metallic", "Roughness", "Normal", "Emissive", "Ambient Occlusion", "Opacity",
                                                        "Opacity Mask", "World Position Offset", "Custom Light", "Custom Ambient",
                                                        "Vertex Normal", "Vertex Color", "Vertex Interpolators",
                                                        "Specular", "Specular Color", "Clear Coat", "Clear Coat Roughness", "Clear Coat Normal",
                                                        "Sheen Color", "Sheen Roughness", "Anisotropy", "Anisotropy Direction",
                                                        "Transmission", "IOR", "Thickness", "Attenuation Color", "Attenuation Distance",
                                                        "Diffuse Transmission", "Iridescence", "Iridescence Thickness", "Dispersion" };
        std::string outputs;
        for (uint32_t bit = 0; bit < std::size(kOutputNames); ++bit)
            if ((program.Outputs & (1u << bit)) != 0)
                outputs += std::string(outputs.empty() ? "" : ", ") + kOutputNames[bit];
        if ((program.Outputs2 & MaterialGraphOutput2SubsurfaceColor) != 0)
            outputs += std::string(outputs.empty() ? "" : ", ") + "Subsurface Color";
        if ((program.Outputs2 & MaterialGraphOutput2AOLightAffect) != 0)
            outputs += std::string(outputs.empty() ? "" : ", ") + "AO Light Affect";
        if ((program.Outputs2 & MaterialGraphOutput2PixelDepthOffset) != 0)
            outputs += std::string(outputs.empty() ? "" : ", ") + "Pixel Depth Offset";
        std::string parameters;
        for (const MaterialGraphParameter& parameter : program.Parameters)
            if (!parameter.Name.starts_with('#'))
                parameters += std::string(parameters.empty() ? "" : ", ") + parameter.Name;

        const Renderer* renderer = Application::Get().GetRenderer();
        const Renderer::CustomLitStatus* gpu = renderer ? &renderer->GetCustomLitStatus() : nullptr;
        std::string shortState = "Ready";
        std::string detailState = "Ready on GPU";
        NoxUI::UIColor color = NoxUI::ThemeColor("Success", { 0.529f, 0.851f, 0.424f, 1.0f });
        bool pulsing = false;
        if (gpu && gpu->Building)
        {
            shortState = gpu->GraphsLive ? "Finishing RT & Previews" : "Building Shaders";
            detailState = gpu->GraphsLive ? "Opaque surfaces are live; finishing previews and ray tracing variants." : "Compiling material graph shaders on GPU";
            color = NoxUI::ThemeColor("Warning", { 1.0f, 0.8f, 0.4f, 1.0f });
            pulsing = true;
        }
        else if (gpu && !gpu->Message.empty())
        {
            shortState = "Shader Error";
            detailState = "GPU shader build error:\n" + gpu->Message;
            color = NoxUI::ThemeColor("Danger", { 1.0f, 0.4f, 0.4f, 1.0f });
        }
        else if (m_Dirty)
        {
            shortState = "Unsaved (Ctrl+S)";
            detailState = "Graph is valid. Press Ctrl+S to save and rebuild GPU shaders.";
            color = NoxUI::ThemeColor("Warning", { 1.0f, 0.8f, 0.4f, 1.0f });
        }

        const bool wpoWithoutBounds = (program.Outputs & MaterialGraphOutputWorldPositionOffset) != 0 && program.MaxDisplacement <= 0.0f;
        std::string tooltip = detailState +
                              "\nSets: " + (outputs.empty() ? std::string("nothing yet (connect Material Output)") : outputs) +
                              "\nParameters: " + (parameters.empty() ? std::string("none") : parameters);
        if (wpoWithoutBounds)
        {
            tooltip += "\n\nWarning: set Max World Position Offset Displacement on Material Output, or the mesh may be culled when pushed outside its bounds.";
            if (!gpu || gpu->Message.empty())
                color = NoxUI::ThemeColor("Warning", { 1.0f, 0.8f, 0.4f, 1.0f });
        }

        pill->Accent = color;
        pill->Pulsing = pulsing;
        pill->Text = outputs.empty() ? shortState : (shortState + "  |  " + outputs);
        pill->Tooltip = std::move(tooltip);
        FillStats(color, detailState, outputs.empty() ? std::string("nothing yet (connect Material Output)") : outputs,
                  parameters.empty() ? std::string("none") : parameters,
                  wpoWithoutBounds ? std::string("Set Max World Position Offset Displacement on Material Output, or the mesh may be culled when pushed outside its bounds.")
                                   : std::string());
        SyncPreviewMaterial(program.Outputs);
    }

    void NodeGraphEditor::FillStats(const NoxUI::UIColor& stateColor, const std::string& state, const std::string& sets, const std::string& parameters,
                                    const std::string& warning)
    {
        // Unreal's Stats panel: the compile result always in view (the pill's tooltip laid open). Instruction counts: not in Nox.
        if (!m_Stats)
            return;
        m_Stats->ClearChildren();
        Ref<NoxUI::UIStackBox> head = PanelChrome::Row("GraphStatsRow", 8.0f, false);
        head->AddChild(PanelChrome::Text("Stats", "GraphPaneTitle"));
        head->AddChild(Ref<ColorDot>(new ColorDot(stateColor)));
        // (the first line of the state: a build error's message follows on its own rows)
        const size_t newline = state.find('\n');
        Ref<NoxUI::UILabel> stateLabel = PanelChrome::Text(state.substr(0, newline), "GraphStatsValue");
        stateLabel->UseColorOverride = true;
        stateLabel->ColorOverride = stateColor;
        head->AddChild(stateLabel);
        m_Stats->AddChild(head);
        if (newline != std::string::npos)
        {
            Ref<NoxUI::UILabel> message = PanelChrome::Text(state.substr(newline + 1), "GraphStatsValue");
            message->WordWrap = true;
            message->WidthMode = NoxUI::UISizeMode::Fill;
            m_Stats->AddChild(message);
        }
        auto row = [this](const char* label, const std::string& value)
        {
            Ref<NoxUI::UIStackBox> line = PanelChrome::Row("GraphStatsRow", 8.0f, false);
            Ref<NoxUI::UILabel> name = PanelChrome::Text(label, "GraphStatsLabel");
            name->StyleClasses = { "GraphStatsLabelColumn" };
            line->AddChild(name);
            Ref<NoxUI::UILabel> text = PanelChrome::Text(value, "GraphStatsValue");
            text->WordWrap = true;
            text->WidthMode = NoxUI::UISizeMode::Fill;
            line->AddChild(text);
            m_Stats->AddChild(line);
        };
        if (!sets.empty())
            row("Sets", sets);
        if (!parameters.empty())
            row("Parameters", parameters);
        if (!warning.empty())
        {
            Ref<NoxUI::UILabel> text = PanelChrome::Text(warning, "GraphStatsValue");
            text->UseColorOverride = true;
            text->ColorOverride = NoxUI::ThemeColor("Warning", { 1.0f, 0.8f, 0.4f, 1.0f });
            text->WordWrap = true;
            text->WidthMode = NoxUI::UISizeMode::Fill;
            m_Stats->AddChild(text);
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------

    NodeGraph& NodeGraphEditor::ShownGraph()
    {
        return m_Canvas && m_Canvas->GetGraph() ? *m_Canvas->GetGraph() : m_Asset->Graph;
    }

    void NodeGraphEditor::ResolvePath()
    {
        if (!m_Asset || !m_Canvas || !m_StateView)
            return;
        NodeGraph* graph = &m_Asset->Graph;
        GraphNode* machine = nullptr;
        std::vector<std::string> labels{ m_Title };
        for (size_t i = 0; i < m_Path.size(); ++i)
        {
            if (i % 2 == 0)
            {
                const auto found = std::find_if(graph->Nodes.begin(), graph->Nodes.end(), [&](const GraphNode& n) { return n.Id == m_Path[i]; });
                if (found == graph->Nodes.end() || !NodeTypeRegistry::Find(graph->Domain, found->TypeName) ||
                    !NodeTypeRegistry::Find(graph->Domain, found->TypeName)->OwnsSubGraphs)
                {
                    m_Path.resize(i);
                    break;
                }
                machine = &*found;
                labels.push_back(machine->TypeName);
            }
            else
            {
                const auto found = std::find_if(machine->SubGraphs.begin(), machine->SubGraphs.end(), [&](const NodeSubGraph& st) { return st.Id == m_Path[i]; });
                if (found == machine->SubGraphs.end())
                {
                    m_Path.resize(i);
                    break;
                }
                graph = &found->Graph;
                machine = nullptr;
                labels.push_back(found->Name.empty() ? std::string("State") : found->Name);
            }
        }
        if (m_Path.size() % 2 == 0)
            machine = nullptr;

        const bool moved = m_Path != m_ShownPath;
        m_ShownPath = m_Path;
        if (machine)
        {
            m_StateView->SetMachine(machine, m_Asset->Graph.Domain);
            m_StateView->Visible = true;
            m_Canvas->Visible = false;
        }
        else
        {
            m_StateView->SetMachine(nullptr, m_Asset->Graph.Domain);
            // Another place: shown fresh (framed); the same graph at a new address (undo): the view stays.
            if (moved)
                m_Canvas->SetGraph(graph);
            else if (m_Canvas->GetGraph() != graph)
                m_Canvas->RebindGraph(graph);
            m_StateView->Visible = false;
            m_Canvas->Visible = true;
        }
        if (moved || machine != m_ShownMachine)
            m_DetailsDirty = true;
        m_ShownMachine = machine;
        if (moved)
            ClosePopup(); // (a value popup belongs to the place it was opened in)
        if (labels != m_PathLabels)
        {
            m_PathLabels = std::move(labels);
            RebuildBreadcrumb();
        }
    }

    void NodeGraphEditor::RebuildBreadcrumb()
    {
        if (!m_Breadcrumb)
            return;
        m_Breadcrumb->ClearChildren();
        m_Breadcrumb->Visible = m_PathLabels.size() > 1;
        if (!m_Breadcrumb->Visible)
            return;
        // Up one level, then every level: a click goes back to it.
        // (every click here only changes the path: the next update shows it and builds this bar again, never mid-click)
        m_Breadcrumb->AddChild(PanelChrome::Button("ViewportBarButton", "Up", "lucide:corner-left-up", "Up: back to where this was opened from", true,
                                                   [this]() { if (!m_Path.empty()) m_Path.pop_back(); }));
        for (size_t k = 0; k < m_PathLabels.size(); ++k)
        {
            if (k > 0)
                m_Breadcrumb->AddChild(PanelChrome::Text(">", "ViewportBarText"));
            if (k + 1 == m_PathLabels.size())
            {
                m_Breadcrumb->AddChild(PanelChrome::Text(m_PathLabels[k], "GraphBreadcrumbCurrent"));
                continue;
            }
            m_Breadcrumb->AddChild(PanelChrome::Button("ViewportBarButton", m_PathLabels[k], nullptr, "Back to " + m_PathLabels[k], false,
                                                       [this, k]() { m_Path.resize(k); }));
        }
    }

    void NodeGraphEditor::BuildMachineDetails(GraphNode& machine)
    {
        Ref<NoxUI::UIStackBox> body(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 4.0f));
        body->WidthMode = NoxUI::UISizeMode::Fill;
        m_Details->AddChild(body);
        InspectorCardBuilder builder{ body, [this](bool) { MarkEdited(true); }, NoxUI::UIContext::GetCurrent() };
        auto edited = [this]() { MarkEdited(true); };
        const auto stateName = [&machine](uint32_t id) -> std::string
        {
            for (const NodeSubGraph& state : machine.SubGraphs)
                if (state.Id == id)
                    return state.Name.empty() ? std::string("State") : state.Name;
            return "?";
        };
        const int transitionIndex = m_StateView->SelectedTransition;
        const uint32_t stateId = m_StateView->SelectedState;

        if (transitionIndex >= 0 && transitionIndex < static_cast<int>(machine.Transitions.size()))
        {
            NodeTransition& transition = machine.Transitions[static_cast<size_t>(transitionIndex)];
            m_Details->AddChild(Ref<NoxUI::UILabel>(new NoxUI::UILabel("Transition: " + stateName(transition.FromState) + " -> " + stateName(transition.ToState), 14.5f)));
            builder.AddFloat("Blend Time (s)", &transition.Duration, 0.01f, 0.0f, 10.0f, "{:.2f}", edited, "How long the two states blend");
            builder.AddBool("Ease In/Out", &transition.EaseInOut, edited, "Smooth start and end of the blend (off: linear)");
            builder.AddBool("At End of State", &transition.AtStateEnd, edited,
                            "Also waits for the state's animation to end (Unity's Has Exit Time): the blend starts Blend Time before its clips end. "
                            "With no rules below it fires at the end alone (Jump Start -> Jump Loop). Uncheck Loop on those clips.");
            builder.AddSubheader(transition.AtStateEnd ? "Rules (all must hold; none: at the end alone)" : "Rules (all must hold)",
                                 "Parameter, comparison, value: set by the game (Animator.SetFloat ...)");
            static const std::vector<std::string> kCompareNames{ "==", "!=", ">", ">=", "<", "<=", "is true", "is false" };
            std::vector<std::string> parameterNames;
            for (const GraphParameter& parameter : m_Asset->Graph.Parameters)
                parameterNames.push_back(parameter.Name);
            const size_t machineIndex = static_cast<size_t>(transitionIndex);
            for (size_t r = 0; r < transition.Rules.size(); ++r)
            {
                TransitionRule& rule = transition.Rules[r];
                const auto selected = std::find(parameterNames.begin(), parameterNames.end(), rule.Parameter);
                builder.AddEnum("Rule " + std::to_string(r + 1), parameterNames.empty() ? std::vector<std::string>{ "(no parameters)" } : parameterNames,
                                selected == parameterNames.end() ? -1 : static_cast<int>(selected - parameterNames.begin()),
                                [this, &machine, machineIndex, r, parameterNames](int index)
                {
                    if (index < 0 || index >= static_cast<int>(parameterNames.size()) || machineIndex >= machine.Transitions.size() ||
                        r >= machine.Transitions[machineIndex].Rules.size())
                        return;
                    TransitionRule& changed = machine.Transitions[machineIndex].Rules[r];
                    changed.Parameter = parameterNames[static_cast<size_t>(index)];
                    // The value takes the parameter's kind (a bool / trigger is tested with is true / is false).
                    for (const GraphParameter& parameter : m_Asset->Graph.Parameters)
                        if (parameter.Name == changed.Parameter)
                        {
                            if (parameter.IsTrigger || std::holds_alternative<bool>(parameter.DefaultValue))
                            {
                                if (changed.Compare != TransitionCompare::IsTrue && changed.Compare != TransitionCompare::IsFalse)
                                    changed.Compare = TransitionCompare::IsTrue;
                            }
                            else if (changed.Value.index() != parameter.DefaultValue.index())
                                changed.Value = std::holds_alternative<int32_t>(parameter.DefaultValue) ? NodeGraphValue(int32_t(0)) : NodeGraphValue(0.0f);
                        }
                    MarkEdited(true);
                    m_DetailsDirty = true;
                });
                builder.AddEnum("  Compare", kCompareNames, static_cast<int>(rule.Compare), [this, &rule](int index)
                {
                    rule.Compare = static_cast<TransitionCompare>(index);
                    MarkEdited(true);
                    m_DetailsDirty = true; // (is true / is false take no value)
                });
                if (rule.Compare != TransitionCompare::IsTrue && rule.Compare != TransitionCompare::IsFalse)
                {
                    if (auto* real = std::get_if<float>(&rule.Value))
                        builder.AddFloat("  Value", real, 0.01f, 0.0f, 0.0f, "{:.3f}", edited);
                    else if (auto* number = std::get_if<int32_t>(&rule.Value))
                        builder.AddInt32("  Value", number, 0, 0, edited);
                    else if (auto* flag = std::get_if<bool>(&rule.Value))
                        builder.AddBool("  Value", flag, edited);
                }
                Ref<NoxUI::UIButton> remove(new NoxUI::UIButton("Remove Rule", [this, &machine, machineIndex, r]()
                {
                    if (machineIndex < machine.Transitions.size() && r < machine.Transitions[machineIndex].Rules.size())
                        machine.Transitions[machineIndex].Rules.erase(machine.Transitions[machineIndex].Rules.begin() + static_cast<std::ptrdiff_t>(r));
                    MarkEdited(true);
                    m_DetailsDirty = true;
                }));
                remove->Padding = NoxUI::UIThickness::Symmetric(8.0f, 2.0f);
                builder.AddRow("", remove);
            }
            Ref<NoxUI::UIStackBox> row(new NoxUI::UIStackBox(NoxUI::UIOrientation::Horizontal, 6.0f));
            Ref<NoxUI::UIButton> addRule(new NoxUI::UIButton("Add Rule", [this, &machine, machineIndex]()
            {
                if (machineIndex < machine.Transitions.size())
                    machine.Transitions[machineIndex].Rules.push_back({ m_Asset->Graph.Parameters.empty() ? std::string() : m_Asset->Graph.Parameters.front().Name,
                                                                       TransitionCompare::Greater, 0.0f });
                MarkEdited(true);
                m_DetailsDirty = true;
            }));
            row->AddChild(addRule);
            Ref<NoxUI::UIButton> remove(new NoxUI::UIButton("Delete Transition", [this, &machine, machineIndex]()
            {
                if (machineIndex < machine.Transitions.size())
                    machine.Transitions.erase(machine.Transitions.begin() + static_cast<std::ptrdiff_t>(machineIndex));
                m_StateView->Select(0, -1);
                MarkEdited(true);
                m_DetailsDirty = true;
            }));
            row->AddChild(remove);
            builder.AddRow("", row);
            if (m_Asset->Graph.Parameters.empty())
                m_Details->AddChild(MutedLabel("No parameters yet: Add on the left (a Float Speed, a Trigger Jump), then pick it in a rule."));
            return;
        }

        NodeSubGraph* state = nullptr;
        for (NodeSubGraph& candidate : machine.SubGraphs)
            if (candidate.Id == stateId)
                state = &candidate;
        if (state)
        {
            m_Details->AddChild(Ref<NoxUI::UILabel>(new NoxUI::UILabel("State", 14.5f)));
            builder.AddString("Name", &state->Name, "State", [this]() { MarkEdited(true); m_PathLabels.clear(); });
            const bool entry = StateMachineView::EntryState(machine) == state->Id;
            if (entry)
                builder.AddReadonly("Entry", "The machine starts in this state");
            Ref<NoxUI::UIStackBox> row(new NoxUI::UIStackBox(NoxUI::UIOrientation::Horizontal, 6.0f));
            const uint32_t id = state->Id;
            Ref<NoxUI::UIButton> open(new NoxUI::UIButton("Open State Graph", [this, id]() { m_Path.push_back(id); }));
            open->Tooltip = "What this state plays (double-click the state too)";
            row->AddChild(open);
            if (!entry)
            {
                Ref<NoxUI::UIButton> setEntry(new NoxUI::UIButton("Set as Entry State", [this, &machine, id]()
                {
                    StateMachineView::SetEntryState(machine, id);
                    MarkEdited(true);
                    m_DetailsDirty = true;
                }));
                row->AddChild(setEntry);
            }
            builder.AddRow("", row);
            Ref<NoxUI::UIButton> remove(new NoxUI::UIButton("Delete State", [this, &machine, id]()
            {
                StateMachineView::DeleteState(machine, id);
                m_StateView->Select(0, -1);
                MarkEdited(true);
                m_DetailsDirty = true;
            }));
            remove->Tooltip = "With its transitions (Ctrl+Z brings it back)";
            builder.AddRow("", remove);
            builder.AddReadonly("Its Graph", std::to_string(state->Graph.Nodes.size()) + " nodes");
            return;
        }
        m_Details->AddChild(MutedLabel(std::to_string(machine.SubGraphs.size()) + " states, " + std::to_string(machine.Transitions.size()) +
                                       " transitions.\n\nRight-click: Add State. Drag from a state's round handle onto another state: a transition "
                                       "(click its middle button to edit its rules). Double-click a state: what it plays. F frames the states."));
    }

    // ------------------------------------------------------------------------------------------------------------------------------

    void NodeGraphEditor::ShowPreviewMeshMenu(const NoxUI::UIRect& anchor)
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
        if (!ctx || !assets)
            return;
        // Skeletal meshes: meshes with a skeleton beside them (the rule the import links them by).
        std::vector<std::pair<std::string, AssetHandle>> meshes;
        for (const auto& [handle, metadata] : assets->GetAssetRegistry())
            if (metadata.Type == AssetType::Mesh && assets->FindSkeletonOf(handle) != 0)
                meshes.emplace_back(metadata.FilePath.generic_string(), handle);
        std::sort(meshes.begin(), meshes.end());
        std::vector<NoxUI::UIMenuItem> items;
        for (const auto& [path, handle] : meshes)
            items.push_back({ path, "", [this, handle]()
            {
                SetPreviewMesh(handle);
                m_AnimPreview.reset(); // (playheads from the start)
                m_PreviewDirty = true;
            }, false, true, handle == m_PreviewMesh });
        if (items.empty())
            items.push_back({ "No skeletal mesh in the project (import a skinned model)", "", {}, false, false, false, true });
        NoxUI::UIMenuPopup::ShowPopupMenu(*ctx, anchor, std::move(items));
    }

    void NodeGraphEditor::RebuildPreview()
    {
        m_PreviewDirty = false;
        m_PreviewImage = nullptr;
        if (!m_PreviewBox || !m_Asset)
            return;
        m_PreviewBox->ClearChildren();
        m_PreviewBox->AddChild(Ref<NoxUI::UILabel>(new NoxUI::UILabel("Preview", 15.0f)));
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        const auto smallButton = [](const std::string& text, std::function<void()> onClick, const std::string& tooltip)
        {
            Ref<NoxUI::UIButton> b(new NoxUI::UIButton(text, std::move(onClick)));
            b->Padding = NoxUI::UIThickness::Symmetric(10.0f, 2.0f);
            b->Tooltip = tooltip;
            return b;
        };
        const bool audio = m_Asset->Graph.Domain == kAudioGraphDomain;
        Ref<NoxUI::UIStackBox> controls(new NoxUI::UIStackBox(NoxUI::UIOrientation::Horizontal, 6.0f));
        controls->WidthMode = NoxUI::UISizeMode::Fill;
        m_PreviewBox->AddChild(controls);
        if (audio)
        {
            Ref<NoxUI::UIButton> play = smallButton("Play", {}, "Plays the graph as it is now; an edit is heard at once (a value change goes into the playing sound)");
            NoxUI::UIButton* playRaw = play.get();
            play->OnClick = [this]()
            {
                if (m_AudioWanted)
                    StopAudioPreview();
                else
                    m_AudioWanted = true;
            };
            NoxUI::AppendSync(*playRaw, [this, playRaw]()
            {
                const char* text = m_AudioWanted ? "Stop" : "Play";
                if (playRaw->GetText() != text)
                    playRaw->SetText(text);
                playRaw->StyleVariant = m_AudioWanted ? "on" : "";
            });
            controls->AddChild(play);
            Ref<NoxUI::UILabel> status = MutedLabel("", 13.0f);
            status->VAlign = NoxUI::UIAlignment::Center;
            NoxUI::UILabel* statusRaw = status.get();
            NoxUI::AppendSync(*statusRaw, [this, statusRaw]()
            {
                statusRaw->Text = !m_AudioError.empty() ? "Cannot play: " + m_AudioError : !m_AudioProgram ? std::string("Loading") : std::string();
            });
            controls->AddChild(status);
            // The voice's output level, left and right: bars over -60 .. 0 dB, red at 0 dB and above, the dB written on them.
            Ref<NoxUI::UILevelMeter> meter(new NoxUI::UILevelMeter(NoxUI::UIOrientation::Horizontal));
            meter->MinDb = -60.0f;
            meter->MaxDb = 0.0f;
            meter->LoudDb = meter->ClipDb = 0.0f;
            meter->HitTestMode = NoxUI::UIHitTestMode::None;
            meter->AutoTooltip = false;
            meter->HeightMode = NoxUI::UISizeMode::Fixed;
            meter->FixedSize = { 0.0f, 32.0f };
            meter->Source = [this]()
            {
                const glm::vec2 peak = m_AudioVoice != 0 ? AudioEngine::GetVoicePeak(m_AudioVoice) : glm::vec2(0.0f);
                return NoxUI::UILevelMeter::Values{ 0.0f, 0.0f, peak.x, peak.y };
            };
            m_PreviewBox->AddChild(meter);
        }
        else
        {
            const std::string meshName = m_PreviewMesh != 0 ? AssetDisplayName(m_PreviewMesh) : std::string("(pick a skeletal mesh)");
            Ref<NoxUI::UIButton> mesh = smallButton(meshName, {}, "The skeletal mesh the graph plays on (its skeleton lists the bones in bone pickers too)");
            NoxUI::UIButton* meshRaw = mesh.get();
            mesh->OnClick = [this, meshRaw]() { ShowPreviewMeshMenu(meshRaw->GetBounds()); };
            controls->AddChild(mesh);
            Ref<NoxUI::UIButton> play = smallButton("Pause", [this]() { m_AnimPlaying = !m_AnimPlaying; }, "Plays / holds the playheads");
            NoxUI::UIButton* playRaw = play.get();
            NoxUI::AppendSync(*playRaw, [this, playRaw]()
            {
                const char* text = m_AnimPlaying ? "Pause" : "Play";
                if (playRaw->GetText() != text)
                    playRaw->SetText(text);
            });
            controls->AddChild(play);
            controls->AddChild(smallButton("Restart", [this]() { m_AnimPreview.reset(); }, "Every playhead from the start, the parameters back to their defaults"));
            controls->AddChild(smallButton("Preview Scene Settings", []() { OpenPreviewSceneSettingsWindow(); },
                                           "The preview's floor, light, environment and profile (Window > Preview Scene Settings)"));
            if (m_PreviewMesh == 0)
            {
                m_PreviewBox->AddChild(MutedLabel("Pick a skeletal mesh to see the graph play (found from the graph's clips when it plays one)."));
                return;
            }
            Ref<NoxUI::UIImage> image(new NoxUI::UIImage(~0u, { 280.0f, 280.0f }));
            image->WidthMode = NoxUI::UISizeMode::Fixed;
            image->HeightMode = NoxUI::UISizeMode::Fixed;
            image->FixedSize = { 280.0f, 280.0f };
            image->HAlign = NoxUI::UIAlignment::Center;
            image->Tooltip = "The graph's pose on the preview mesh, every frame";
            m_PreviewImage = image;
            m_PreviewBox->AddChild(image);
            Ref<NoxUI::UILabel> notify = MutedLabel("", 13.0f);
            NoxUI::UILabel* notifyRaw = notify.get();
            NoxUI::AppendSync(*notifyRaw, [this, notifyRaw]()
            {
                notifyRaw->Text = m_PreviewNotifyAge < 1.5f ? "Notify: " + m_PreviewNotify : std::string();
                notifyRaw->ColorOverride = NoxUI::ThemeColor("Warning", { 1.0f, 0.8f, 0.4f, 1.0f });
            });
            m_PreviewBox->AddChild(notify);
        }

        // The parameters, as a script would set them while it plays (not saved: the graph's defaults are in Parameters).
        const std::vector<GraphParameter>& parameters = m_Asset->Graph.Parameters;
        if (parameters.empty())
            return;
        Ref<NoxUI::UIStackBox> rowsBox(new NoxUI::UIStackBox(NoxUI::UIOrientation::Vertical, 3.0f));
        rowsBox->WidthMode = NoxUI::UISizeMode::Fill;
        m_PreviewBox->AddChild(rowsBox);
        InspectorCardBuilder rows{ rowsBox, {}, ctx };
        for (const GraphParameter& parameter : parameters)
        {
            const std::string name = parameter.Name;
            if (parameter.IsTrigger)
            {
                rows.AddRow(name, smallButton("Fire", [this, name]()
                {
                    if (m_Asset->Graph.Domain == kAudioGraphDomain)
                    {
                        if (m_AudioProgram && m_AudioVoice != 0)
                            AudioEngine::FireGraphParameter(m_AudioVoice, m_AudioProgram->FindParameter(name));
                    }
                    else if (m_AnimPreview)
                        m_AnimPreview->SetBool(name, true); // (true for one update)
                }, "Fires it once, as a script would"));
                continue;
            }
            // The value now: the preview's own, else the graph's default.
            const auto current = [this, name, audio]() -> NodeGraphValue
            {
                const GraphParameter* declared = nullptr;
                for (const GraphParameter& p : m_Asset->Graph.Parameters)
                    if (p.Name == name)
                        declared = &p;
                const NodeGraphValue fallback = declared ? declared->DefaultValue : NodeGraphValue(0.0f);
                if (audio)
                {
                    const auto set = m_AudioValues.find(name);
                    return set != m_AudioValues.end() && set->second.index() == fallback.index() ? set->second : fallback;
                }
                if (!m_AnimPreview)
                    return fallback;
                if (std::holds_alternative<bool>(fallback))
                    return m_AnimPreview->GetBool(name);
                if (std::holds_alternative<int32_t>(fallback))
                    return static_cast<int32_t>(m_AnimPreview->GetFloat(name));
                return m_AnimPreview->GetFloat(name);
            };
            const auto apply = [this, name, audio](const NodeGraphValue& value)
            {
                if (audio)
                {
                    m_AudioValues[name] = value;
                    if (m_AudioProgram && m_AudioVoice != 0)
                        AudioEngine::SetGraphParameter(m_AudioVoice, m_AudioProgram->FindParameter(name), NodeGraphValueToFloat(value));
                }
                else if (m_AnimPreview)
                {
                    if (const bool* flag = std::get_if<bool>(&value))
                        m_AnimPreview->SetBool(name, *flag);
                    else
                        m_AnimPreview->SetFloat(name, NodeGraphValueToFloat(value));
                }
            };
            if (std::holds_alternative<bool>(parameter.DefaultValue))
            {
                Ref<NoxUI::UICheckBox> box(new NoxUI::UICheckBox("", false, [apply](bool on) { apply(on); }));
                NoxUI::UICheckBox* boxRaw = box.get();
                NoxUI::AppendSync(*boxRaw, [boxRaw, current]() { const NodeGraphValue v = current(); boxRaw->Checked = std::holds_alternative<bool>(v) && std::get<bool>(v); });
                rows.AddRow(name, box);
            }
            else
            {
                const bool isInt = std::holds_alternative<int32_t>(parameter.DefaultValue);
                Ref<NoxUI::UIDragScalar> drag(new NoxUI::UIDragScalar(0.0f, isInt ? 0.1f : 0.01f, [apply, isInt](float v)
                {
                    apply(isInt ? NodeGraphValue(static_cast<int32_t>(std::round(v))) : NodeGraphValue(v));
                }));
                drag->Format = isInt ? "{:.0f}" : "{:.3f}";
                NoxUI::UIDragScalar* dragRaw = drag.get();
                NoxUI::AppendSync(*dragRaw, [dragRaw, current]() { if (!dragRaw->IsInteracting()) dragRaw->Value = NodeGraphValueToFloat(current()); });
                rows.AddRow(name, drag);
            }
            if (audio)
            {
                // Changed here: Reset goes back to following the graph's default.
                Ref<NoxUI::UIButton> reset = smallButton("Reset", [this, name]()
                {
                    m_AudioValues.erase(name);
                    if (m_AudioProgram && m_AudioVoice != 0)
                    {
                        const int32_t index = m_AudioProgram->FindParameter(name);
                        for (const GraphParameter& p : m_Asset->Graph.Parameters)
                            if (p.Name == name)
                                AudioEngine::SetGraphParameter(m_AudioVoice, index, NodeGraphValueToFloat(p.DefaultValue));
                    }
                }, "Changed here for the preview only: back to the default set in Parameters");
                NoxUI::UIButton* resetRaw = reset.get();
                NoxUI::AppendSync(*resetRaw, [this, resetRaw, name]() { resetRaw->Visible = m_AudioValues.contains(name); });
                rows.AddRow("", reset);
            }
        }
    }

    void NodeGraphEditor::UpdateAnimationPreview()
    {
        const auto now = std::chrono::steady_clock::now();
        const float dt = m_PreviewTick.time_since_epoch().count() == 0 ? 0.0f : std::min(std::chrono::duration<float>(now - m_PreviewTick).count(), 0.1f);
        m_PreviewTick = now;
        m_PreviewNotifyAge += dt;
        auto* image = static_cast<NoxUI::UIImage*>(m_PreviewImage.get());
        if (!image || m_PreviewMesh == 0)
            return;
        if (!m_AnimPreview)
            m_AnimPreview = std::make_unique<AnimationGraphInstance>();
        // One evaluation a frame (the graph as edited: Recompile after each change), its pose on the mesh.
        std::vector<AssetHandle> missing;
        m_AnimPreview->Sync(m_Handle, missing);
        for (AssetHandle asset : missing)
            AssetManager::RequestAsset(asset);
        const Skeleton* skeleton = m_PreviewSkeleton != 0 && AssetManager::RequestAsset(m_PreviewSkeleton) == AssetState::Ready
            ? AssetManager::FindLoadedAsset<Skeleton>(m_PreviewSkeleton) : nullptr;
        m_PreviewBones.clear();
        if (skeleton && !skeleton->AllNodes.empty())
            if (const AnimPose* pose = m_AnimPreview->Evaluate(dt, m_AnimPlaying, *skeleton))
                ApplyPoseToSkeleton(*pose, *skeleton, m_PreviewBones);
        if (!m_AnimPreview->GetFiredNotifies().empty())
        {
            m_PreviewNotify = m_AnimPreview->GetFiredNotifies().back().Name;
            m_PreviewNotifyAge = 0.0f;
        }
        Texture2D* texture = AssetPreviewRenderer::Get().GetPosePreview(m_PreviewMesh, m_PreviewBones, { m_Handle, m_PreviewSkeleton }, 280);
        image->TextureId = texture ? texture->GetDescriptorIndexSlot() : ~0u;
    }

    void NodeGraphEditor::StopAudioPreview()
    {
        if (m_AudioVoice != 0)
            AudioEngine::Stop(m_AudioVoice, 0.05f);
        m_AudioVoice = 0;
        m_AudioWanted = false;
        m_AudioProgram = nullptr;
    }

    void NodeGraphEditor::UpdateAudioPreview()
    {
        // Only while it plays or is asked to: the program is built from the graph as edited (the cache hands out a new one per edit).
        if (!m_AudioWanted && m_AudioVoice == 0)
            return;
        m_AudioError.clear();
        const std::shared_ptr<const AudioGraphProgram> program = GetAudioGraphProgram(m_Handle, &m_AudioError);
        if (m_AudioVoice != 0 && !AudioEngine::IsPlaying(m_AudioVoice))
        {
            // It ended by itself (its Output's On Finished): a one-shot graph played once.
            m_AudioVoice = 0;
            m_AudioWanted = false;
            return;
        }
        // An edit that changed only values (a frequency, a gain) goes into the playing sound, as MetaSounds does; a parameter's default
        // changed in Parameters follows too, unless set here.
        std::vector<std::pair<uint32_t, float>> literalChanges;
        if (m_AudioVoice != 0 && program && m_AudioProgram && program != m_AudioProgram && m_AudioProgram->LiteralChanges(*program, literalChanges))
        {
            for (const auto& [slot, value] : literalChanges)
                AudioEngine::SetGraphConstant(m_AudioVoice, slot, value);
            const auto& before = m_AudioProgram->GetParameters();
            const auto& after = program->GetParameters();
            for (size_t i = 0; i < after.size() && i < before.size(); ++i)
                if (after[i].Default != before[i].Default && !m_AudioValues.contains(after[i].Name))
                    AudioEngine::SetGraphParameter(m_AudioVoice, static_cast<int32_t>(i), after[i].Default);
            m_AudioProgram = program;
        }
        if (m_AudioWanted && program && (m_AudioVoice == 0 || program != m_AudioProgram))
        {
            // Any other edit: the new graph replaces the playing one (crossfaded), with the values set here.
            if (m_AudioVoice != 0)
                AudioEngine::Stop(m_AudioVoice, 0.02f);
            AudioPlayDesc desc;
            desc.Graph = program;
            desc.GraphParameters = m_AudioValues;
            desc.Bus = NoxAudio::kAudioBusMaster;
            desc.Group = NoxAudio::AudioVoiceGroup::Editor;
            desc.FadeIn = m_AudioVoice != 0 ? 0.02f : 0.0f;
            m_AudioVoice = AudioEngine::Play(desc);
            m_AudioProgram = program;
            if (m_AudioVoice == 0)
                m_AudioWanted = false;
        }
    }
}
