#include "MeshEditor.h"

#include "Panels/InspectorWidgets.h"
#include "NoxCore/Animation/Skeleton.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/UI/Core/UILayer.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UISvgIcons.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include <NoxUI/Widgets/UITreeView.h>
#include <NoxUI/Widgets/UIVectorEdit.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <unordered_set>

namespace Nox
{
    namespace
    {
        constexpr float kDefaultPitch = 15.0f;
        constexpr float kDefaultYaw = -35.0f;

        // Tree row ids: the kind in the high bits, the index + 1 below (0 is "no row").
        constexpr uint64_t kAssetRow = 1ull << 56;
        uint64_t RowId(MeshEditor::PickKind kind, int32_t index)
        {
            return (static_cast<uint64_t>(kind) + 1) << 56 | static_cast<uint64_t>(static_cast<uint32_t>(index + 1));
        }
        MeshEditor::Pick PickOf(uint64_t id)
        {
            MeshEditor::Pick pick;
            if (id == 0)
                return pick;
            pick.Kind = static_cast<MeshEditor::PickKind>((id >> 56) - 1);
            pick.Index = static_cast<int32_t>(static_cast<uint32_t>(id & 0xFFFFFFFFull)) - 1;
            return pick;
        }

        std::string Lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return text;
        }

        // The colours the preview draws its bones in (theme tokens, DefaultDark.nstyle): bones, the picked bone, sockets.
        constexpr NoxUI::UIThemeToken kBone{ "PreviewBone", { 0.79f, 0.78f, 0.76f, 1.0f } };
        constexpr NoxUI::UIThemeToken kBonePicked{ "PreviewBoneSelected", { 1.0f, 0.80f, 0.40f, 1.0f } };
        constexpr NoxUI::UIThemeToken kSocket{ "PreviewSocket", { 0.53f, 0.85f, 0.42f, 1.0f } };

        // A button of the toolbar (ToolButton) or of the preview's bars (ViewportBarButton): icon and text, or the icon alone.
        Ref<NoxUI::UIButton> MakeBarButton(const char* styleClass, const std::string& text, const char* icon, const std::string& tooltip,
                                           bool iconOnly, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> button(new NoxUI::UIButton(text, std::move(onClick)));
            button->StyleClass = styleClass;
            button->Icon = icon;
            button->AutoIcon = false;
            button->IconReplacesText = iconOnly;
            button->Tooltip = tooltip;
            button->WidthMode = NoxUI::UISizeMode::Auto;
            button->HeightMode = NoxUI::UISizeMode::Auto;
            button->VAlign = NoxUI::UIAlignment::Center;
            return button;
        }

        Ref<NoxUI::UIStackBox> MakeBarGroup(const char* styleClass, std::vector<Ref<NoxUI::UIElement>> children)
        {
            auto group = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
            for (Ref<NoxUI::UIElement>& child : children)
                group->AddChild(std::move(child));
            group->StyleClass = styleClass;
            group->DrawBackground = true;
            group->PaddingFromStyle = true;
            group->WidthMode = NoxUI::UISizeMode::Auto;
            group->HeightMode = NoxUI::UISizeMode::Auto;
            group->VAlign = NoxUI::UIAlignment::Center;
            group->HitTestMode = NoxUI::UIHitTestMode::Self;
            return group;
        }

        Ref<NoxUI::UIElement> MakeFiller()
        {
            auto filler = NoxUI::MakeUI<NoxUI::UIElement>();
            filler->WidthMode = NoxUI::UISizeMode::Fill;
            filler->HitTestMode = NoxUI::UIHitTestMode::None;
            return filler;
        }

        void PaintIcon(NoxUI::UIDrawList& d, const char* icon, NoxUI::UIVec2 center, float size, NoxUI::UIColor color)
        {
            const float half = size * 0.5f;
            NoxUI::UISvgIcons::Get().Draw(d, icon, { center.x - half, center.y - half }, { center.x + half, center.y + half }, color);
        }

        // The node's rest transform as its parts (a node with a rest matrix: decomposed).
        void RestParts(const Node& node, glm::vec3& translation, glm::vec3& rotationDegrees, glm::vec3& scale)
        {
            glm::quat rotation = node.RestRotation;
            translation = node.RestTranslation;
            scale = node.RestScale;
            if (node.HasRestMatrix)
            {
                glm::vec3 skew;
                glm::vec4 perspective;
                glm::decompose(node.RestMatrix, scale, rotation, translation, skew, perspective);
            }
            rotationDegrees = glm::degrees(glm::eulerAngles(rotation));
        }

        // The live preview: the rendered picture (drag to turn, L + drag for the lights, wheel to zoom), the skeleton's bones and sockets
        // drawn over it with the preview camera of last frame (AssetPreviewRenderer::GetLivePreviewCamera).
        class MeshPreviewImage final : public NoxUI::UIImage
        {
        public:
            MeshPreviewImage(LivePreviewOptions* view, AssetHandle mesh, const std::vector<MeshEditor::Joint>* joints,
                             const std::vector<SkeletonSocket>* sockets, const bool* showBones, const MeshEditor::Pick* pick)
                : NoxUI::UIImage(~0u, { 64.0f, 64.0f }), m_View(view), m_Mesh(mesh), m_Joints(joints), m_Sockets(sockets),
                  m_ShowBones(showBones), m_Pick(pick)
            {
                HitTestMode = NoxUI::UIHitTestMode::Self;
                Stretch = NoxUI::UIImageStretch::Fill;
                Tooltip = "Drag to turn, L + drag to turn the light, mouse wheel to zoom";
            }

            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1)
                    return false;
                m_Dragging = true;
                m_Last = e.Position;
                return true;
            }
            bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
            {
                if (!m_Dragging)
                    return false;
                const float dx = (e.Position.x - m_Last.x) * 0.4f;
                const float dy = (e.Position.y - m_Last.y) * 0.4f;
                m_Last = e.Position;
                if (Input::IsKeyDown(Key::L) && !m_View->Lighting.SceneLights)
                {
                    m_View->Lighting.LightYaw = std::fmod(m_View->Lighting.LightYaw + dx, 360.0f);
                    m_View->Lighting.LightPitch = std::clamp(m_View->Lighting.LightPitch + dy, -89.0f, 89.0f);
                    return true;
                }
                m_View->Yaw += dx;
                m_View->Pitch = std::clamp(m_View->Pitch + dy, -85.0f, 85.0f);
                return true;
            }
            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button == 1)
                    m_Dragging = false;
                return true;
            }
            bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
            {
                if (e.ScrollDelta.y == 0.0f)
                    return false;
                // (Further than the Material window: a mesh is looked at from a distance to see its LODs.)
                m_View->Zoom = std::clamp(m_View->Zoom * (e.ScrollDelta.y > 0.0f ? 0.9f : 1.0f / 0.9f), 0.2f, 60.0f);
                return true;
            }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return { 0.0f, 0.0f }; }

            void OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme& theme) override
            {
                NoxUI::UIImage::OnPaint(drawList, theme);
                LivePreviewCamera camera;
                if (!*m_ShowBones || m_Joints->empty() || TextureId == ~0u || !AssetPreviewRenderer::Get().GetLivePreviewCamera(m_Mesh, camera))
                    return;
                const NoxUI::UIRect bounds = GetBounds();
                auto project = [&](const glm::vec3& point, glm::vec2& out)
                {
                    const glm::vec4 clip = camera.ViewProjection * glm::vec4(point - camera.LocalCenter, 1.0f);
                    if (clip.w <= 1e-5f)
                        return false;
                    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
                    out = { bounds.Min.x + (ndc.x * 0.5f + 0.5f) * bounds.Width(), bounds.Min.y + (0.5f - ndc.y * 0.5f) * bounds.Height() };
                    return true;
                };
                auto line = [&](glm::vec2 a, glm::vec2 b, float thickness, const NoxUI::UIColor& color)
                {
                    drawList.AddBezier(a, glm::mix(a, b, 1.0f / 3.0f), glm::mix(a, b, 2.0f / 3.0f), b, thickness, color);
                };
                auto dot = [&](glm::vec2 at, float radius, const NoxUI::UIColor& color)
                {
                    drawList.AddRoundedRect(at - glm::vec2(radius), at + glm::vec2(radius), color, glm::vec4(radius));
                };

                drawList.PushClipRect(bounds.Min, bounds.Max);
                const NoxUI::UIColor bone = kBone.Get();
                const NoxUI::UIColor picked = kBonePicked.Get();
                const int32_t pickedNode = m_Pick->Kind == MeshEditor::PickKind::Bone ? m_Pick->Index : -1;
                for (const MeshEditor::Joint& joint : *m_Joints)
                {
                    glm::vec2 at;
                    if (!project(glm::vec3(joint.BindPose[3]), at))
                        continue;
                    const bool isPicked = joint.Node == pickedNode;
                    if (joint.Parent >= 0)
                    {
                        glm::vec2 parent;
                        if (project(glm::vec3((*m_Joints)[joint.Parent].BindPose[3]), parent))
                            line(parent, at, isPicked ? 2.5f : 1.5f, isPicked ? picked : bone);
                    }
                    dot(at, isPicked ? 4.0f : 2.5f, isPicked ? picked : bone);
                }
                // Sockets: a dot where each sits (its bone's bind pose and its offset), the picked one larger.
                const NoxUI::UIColor socketColor = kSocket.Get();
                for (size_t index = 0; index < m_Sockets->size(); ++index)
                {
                    const SkeletonSocket& socket = (*m_Sockets)[index];
                    for (const MeshEditor::Joint& joint : *m_Joints)
                    {
                        if (joint.Name != socket.Bone)
                            continue;
                        const glm::vec3 position = glm::vec3(joint.BindPose * glm::vec4(socket.Offset, 1.0f));
                        glm::vec2 at;
                        if (project(position, at))
                        {
                            const bool isPicked = m_Pick->Kind == MeshEditor::PickKind::Socket && m_Pick->Index == static_cast<int32_t>(index);
                            dot(at, isPicked ? 5.0f : 3.5f, isPicked ? picked : socketColor);
                        }
                        break;
                    }
                }
                drawList.PopClipRect();
            }

        private:
            LivePreviewOptions* m_View = nullptr;
            AssetHandle m_Mesh = 0;
            const std::vector<MeshEditor::Joint>* m_Joints = nullptr;
            const std::vector<SkeletonSocket>* m_Sockets = nullptr;
            const bool* m_ShowBones = nullptr;
            const MeshEditor::Pick* m_Pick = nullptr;
            bool m_Dragging = false;
            NoxUI::UIVec2 m_Last{ 0.0f, 0.0f };
        };

        // The loaded mesh asset's parts, whichever of the two it is.
        struct MeshView
        {
            const StaticMesh* Static = nullptr;
            const Mesh* Skinned = nullptr;
            explicit operator bool() const { return Static || Skinned; }
            size_t SubmeshCount() const { return Static ? Static->GetSubMeshCount() : Skinned->GetSubMeshCount(); }
            const MeshHandle& Submesh(size_t i) const { return Static ? Static->GetSubMesh(i) : Skinned->GetSubMesh(i); }
            const std::string& SubmeshName(size_t i) const { return Static ? Static->GetSubmeshName(i) : Skinned->GetSubmeshName(i); }
            const MaterialData& Material(size_t i) const { return Static ? Static->GetMaterial(i) : Skinned->GetMaterial(i); }
            const std::vector<AssetHandle>& MaterialAssets() const { return Static ? Static->GetMaterialAssets() : Skinned->GetMaterialAssets(); }
            const std::vector<AssetHandle>& Imported() const { return Static ? Static->GetImportedMaterialAssets() : Skinned->GetImportedMaterialAssets(); }
            const std::vector<MeshNodeData>& Nodes() const { return Static ? Static->GetNodes() : Skinned->GetNodes(); }
            AssetHandle Skeleton() const { return Static ? Static->GetSkeletonAsset() : Skinned->GetSkeletonAsset(); }
            const std::vector<AssetHandle>& Animations() const { return Static ? Static->GetAnimationAssets() : Skinned->GetAnimationAssets(); }
        };

        MeshView ViewOf(AssetHandle handle)
        {
            MeshView view;
            const AssetType type = AssetManager::GetAssetType(handle);
            if (type == AssetType::StaticMesh)
                view.Static = AssetManager::FindLoadedAsset<StaticMesh>(handle);
            else if (type == AssetType::Mesh)
                view.Skinned = AssetManager::FindLoadedAsset<Mesh>(handle);
            return view;
        }

        std::string AssetLabel(AssetHandle handle)
        {
            return handle != 0 && AssetManager::IsAssetHandleValid(handle) ? AssetDisplayName(handle) : std::string("None");
        }

        // A number as the window shows it (never "e-06"): at most `decimals` decimals, the trailing zeros dropped, what rounds to zero
        // (import noise like -6.44e-06) shown as 0.
        std::string FormatNumber(double value, int decimals)
        {
            if (!std::isfinite(value))
                return "-";
            if (std::abs(value) < 0.5 * std::pow(10.0, -decimals))
                value = 0.0;
            std::string text = std::format("{:.{}f}", value, decimals);
            if (text.find('.') != std::string::npos)
            {
                while (text.back() == '0')
                    text.pop_back();
                if (text.back() == '.')
                    text.pop_back();
            }
            return text == "-0" ? "0" : text;
        }

        // A count with thousands separators ("12,480"), as Unreal's viewport stats show them.
        std::string FormatCount(uint64_t count)
        {
            std::string digits = std::to_string(count);
            for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3)
                digits.insert(static_cast<size_t>(at), ",");
            return digits;
        }

        // A length in metres: two decimals below 10 m, one below 100 m, none above ("1.85 m", "24.5 m", "312 m").
        std::string FormatLength(float worldUnits)
        {
            const double meters = WorldUnits::ToMeters(worldUnits);
            const double size = std::abs(meters);
            return FormatNumber(meters, size < 10.0 ? 2 : size < 100.0 ? 1 : 0) + " m";
        }

        // A read-only X / Y / Z row (the Details' vector fields, Unreal's Transform rows): the values rounded to 3 decimals, the
        // fields not draggable.
        void AddReadonlyVec3(InspectorCardBuilder& rows, const std::string& label, const glm::vec3& value, const std::string& tooltip)
        {
            auto snap = [](float v) { return std::abs(v) < 5e-4f ? 0.0f : v; };
            auto vec = NoxUI::MakeUI<NoxUI::UIVectorEdit>(3, glm::vec4(snap(value.x), snap(value.y), snap(value.z), 0.0f), 0.0f);
            vec->SetFormat("{:.3f}");
            vec->SetEnabled(false);
            for (const Ref<NoxUI::UIElement>& axis : vec->GetChildren())
            {
                axis->SetEnabled(false);
                axis->Tooltip = tooltip;
            }
            rows.AddRow(label, vec, tooltip);
        }

        // Triangles and vertices of a submesh as uploaded (its finest clusters: the BLAS's triangle list holds the original
        // triangles); false for streamed geometry, whose arrays hold only the pages loaded.
        bool SubmeshCounts(const MeshHandle& submesh, uint64_t& triangles, uint64_t& vertices)
        {
            if (submesh.streamingId != UINT32_MAX)
                return false;
            triangles += submesh.rtIndices.count / 3;
            vertices += submesh.vertices.count;
            return true;
        }

        // An outline / Details tab: icon and name, the theme's underline under the shown one (Tab / Tab.active, as the Input
        // Settings' context tabs; theme classes PanelTab / PanelTab.active).
        class OutlineTabButton final : public NoxUI::UIButton
        {
        public:
            OutlineTabButton(const std::string& text, const char* icon, bool active, std::function<void()> onClick)
                : NoxUI::UIButton(text, std::move(onClick))
            {
                StyleClass = active ? "PanelTab.active" : "PanelTab";
                Icon = icon;
                AutoIcon = false;
                WidthMode = NoxUI::UISizeMode::Auto;
                VAlign = NoxUI::UIAlignment::Center;
            }

            void OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme& theme) override
            {
                NoxUI::UIButton::OnPaint(drawList, theme);
                if (StyleClass != "PanelTab.active")
                    return;
                const NoxUI::UIRect& b = GetBounds();
                const float inset = std::min(GetStyle().Metric("underline_inset", 10.0f), b.Width() * 0.2f);
                const float height = GetStyle().Metric("underline_height", 2.0f);
                drawList.AddRoundedRect({ b.Min.x + inset, b.Max.y - height }, { b.Max.x - inset, b.Max.y },
                                        theme.GetToken("Accent", { 1.0f, 1.0f, 1.0f, 1.0f }), glm::vec4(1.0f));
            }
        };

        // The preview's stats at its top left, as Unreal's mesh editors print them over the viewport ("LOD: 0", "Triangles: ...",
        // "Vertices: ..."): a line each, shadowed so they read on any background. Not hit-tested (the preview turns under it).
        class PreviewStats final : public NoxUI::UIElement
        {
        public:
            PreviewStats()
            {
                StyleClass = "ViewportBarText";
                HitTestMode = NoxUI::UIHitTestMode::None;
                WidthMode = NoxUI::UISizeMode::Fill;
                HeightMode = NoxUI::UISizeMode::Auto;
            }

            void SetLines(std::vector<std::pair<std::string, std::string>> lines)
            {
                // (A class without its own state hash is drawn again every frame: no cache to clear.)
                m_Lines = std::move(lines);
            }

        protected:
            float LineHeight() const { return std::max(GetStyle().FontSize, 11.0f) * 1.4f; }
            NoxUI::UIVec2 ComputeDesiredSize() override { return { 0.0f, LineHeight() * static_cast<float>(m_Lines.size()) + 8.0f }; }

            void OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect& b = GetBounds();
                const float size = std::max(GetStyle().FontSize, 11.0f);
                const NoxUI::UIColor value = theme.GetToken("Text", GetStyle().TextColor);
                const NoxUI::UIColor label = theme.GetToken("TextMuted", { 0.65f, 0.67f, 0.72f, 1.0f });
                const NoxUI::UIColor shadow{ 0.0f, 0.0f, 0.0f, 0.55f };
                float labelWidth = 0.0f;
                for (const auto& [name, text] : m_Lines)
                    labelWidth = std::max(labelWidth, NoxUI::UILabel::MeasureText(name, nullptr, size).x);
                float y = b.Min.y + 4.0f;
                const float x = b.Min.x + 12.0f;
                drawList.PushClipRect(b.Min, b.Max);
                for (const auto& [name, text] : m_Lines)
                {
                    drawList.AddText(name, nullptr, { x + 1.0f, y + 1.0f }, size, shadow);
                    drawList.AddText(name, nullptr, { x, y }, size, label);
                    drawList.AddText(text, nullptr, { x + labelWidth + 10.0f, y + 1.0f }, size, shadow);
                    drawList.AddText(text, nullptr, { x + labelWidth + 9.0f, y }, size, value);
                    y += LineHeight();
                }
                drawList.PopClipRect();
            }

        private:
            std::vector<std::pair<std::string, std::string>> m_Lines;
        };
    }

    MeshEditor::MeshEditor(AssetHandle mesh, Hooks hooks)
        : m_Handle(mesh), m_Name(AssetDisplayName(mesh)), m_Type(AssetManager::GetAssetType(mesh)), m_Hooks(std::move(hooks))
    {
        m_View.Pitch = kDefaultPitch;
        m_View.Yaw = kDefaultYaw;
        m_View.Lod.Own = true;
        m_Tab = m_Type == AssetType::Mesh ? OutlineTab::Skeleton : OutlineTab::Nodes;
    }

    std::string MeshEditor::GetWindowTitle() const
    {
        return (m_Type == AssetType::Mesh ? "Skeletal Mesh: " : "Static Mesh: ") + m_Name;
    }

    Ref<NoxUI::UIElement> MeshEditor::BuildUI()
    {
        // Theme classes (style guide): MaterialEditorRoot / MaterialEditorBody (the page and its panes with lines between, as the
        // Material window), ToolStrip / ToolGroup / ToolButton, .MeshOutline (the outline column's width), MaterialPreview,
        // ViewportBarRow / ViewportBar / ViewportBarButton, .MaterialDetails, InspectorRoot / InspectorHeader / InspectorSections.
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "MaterialEditorRoot";
        root->DrawBackground = true;
        root->PaddingFromStyle = true;
        root->ChildStyleVariant = "panel";

        // Toolbar: Find in Content Drawer, Reimport; Open Animation at the right (a skeletal mesh with clips). Slots and sockets are
        // kept as they change (the asset's registry entry), so there is no Save.
        auto find = MakeBarButton("ToolButton", "Find in Content Drawer", "lucide:folder-search", "Show this mesh in the Content Drawer", false,
            [this]() { RevealInContentDrawer(m_Handle); });
        auto reimport = MakeBarButton("ToolButton", "Reimport", "lucide:refresh-cw", "Cook the mesh again from its source file (its slots and sockets stay)", false,
            [this]()
            {
                if (const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr)
                {
                    assets->ReimportAsset(m_Handle, true);
                    m_Loaded = false;
                    m_RebuildOutline = m_RebuildDetails = true;
                    AssetPreviewRenderer::Get().RefreshAsset(m_Handle);
                }
            });
        m_AnimationButton = MakeBarButton("ToolButton", "Open Animation", "lucide:film", "Open the mesh's first animation clip in the Animation window", false,
            [this]()
            {
                if (!m_Animations.empty() && OpenAsset)
                    OpenAsset(m_Animations.front());
            });
        m_AnimationButton->Visible = false;
        auto toolbar = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        toolbar->StyleClass = "ToolStrip";
        toolbar->DrawBackground = true;
        toolbar->PaddingFromStyle = true;
        toolbar->WidthMode = NoxUI::UISizeMode::Fill;
        toolbar->HeightMode = NoxUI::UISizeMode::Auto;
        toolbar->VAlign = NoxUI::UIAlignment::Center;
        toolbar->AddChild(MakeBarGroup("ToolGroup", { find, reimport }));
        toolbar->AddChild(MakeFiller());
        toolbar->AddChild(MakeBarGroup("ToolGroup", { m_AnimationButton }));
        root->AddChild(toolbar);

        auto body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        body->StyleClass = "MaterialEditorBody";
        body->PaddingFromStyle = true;
        body->WidthMode = NoxUI::UISizeMode::Fill;
        body->HeightMode = NoxUI::UISizeMode::Fill;
        root->AddChild(body);

        // Left: the outline -- its tabs (Skeleton / Nodes / Materials, underlined as Unreal's and Godot's panel tabs), a search row with
        // the tree's menu (...), the tree.
        auto outline = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        outline->StyleClass = "InspectorRoot";
        outline->StyleClasses = { "MeshOutline" };
        outline->PaddingFromStyle = true;
        outline->WidthMode = NoxUI::UISizeMode::Auto;
        outline->HeightMode = NoxUI::UISizeMode::Fill;
        m_OutlineHeader = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        m_OutlineHeader->StyleClass = "InspectorHeader";
        m_OutlineHeader->PaddingFromStyle = true;
        m_OutlineHeader->WidthMode = NoxUI::UISizeMode::Fill;
        m_OutlineHeader->HeightMode = NoxUI::UISizeMode::Auto;
        outline->AddChild(m_OutlineHeader);
        RebuildOutlineHeader();
        m_Tree = Ref<NoxUI::UITreeView>(new NoxUI::UITreeView());
        m_Tree->WidthMode = NoxUI::UISizeMode::Fill;
        m_Tree->HeightMode = NoxUI::UISizeMode::Fill;
        m_Tree->ShowTagDots = false;
        m_Tree->EmptyText = "Loading";
        m_Tree->OnSelect = [this](uint64_t id) { SetPick(id == kAssetRow ? Pick{} : PickOf(id)); };
        m_Tree->OnClearSelection = [this]() { SetPick(Pick{}); };
        m_Tree->OnToggleExpand = [this](uint64_t id, bool expanded) { m_Collapsed[id] = !expanded; };
        m_Tree->OnContextMenu = [this](uint64_t id, const NoxUI::UIVec2& screenPos)
        {
            // Right-click a bone: Add Socket (Unreal's Skeleton Tree, "Right-click on a Bone ... and select Add Socket"); a socket:
            // Delete Socket.
            NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
            const Pick pick = PickOf(id);
            if (!ctx || (pick.Kind != PickKind::Bone && pick.Kind != PickKind::Socket))
                return;
            SetPick(pick);
            std::vector<NoxUI::UIMenuItem> items;
            if (pick.Kind == PickKind::Bone)
            {
                const Skeleton* skeleton = m_Skeleton != 0 ? AssetManager::FindLoadedAsset<Skeleton>(m_Skeleton) : nullptr;
                if (!skeleton || pick.Index < 0 || pick.Index >= static_cast<int32_t>(skeleton->AllNodes.size()))
                    return;
                items.push_back({ "Add Socket", "", [this, bone = skeleton->AllNodes[pick.Index]->Name]() { AddSocket(bone); } });
            }
            else
            {
                items.push_back({ "Delete Socket", "", [this, index = pick.Index]()
                {
                    if (index < 0 || index >= static_cast<int32_t>(m_Sockets.size()))
                        return;
                    m_Sockets.erase(m_Sockets.begin() + index);
                    CommitSockets();
                    m_Pick = Pick{};
                    m_RebuildOutline = m_RebuildDetails = true;
                } });
            }
            NoxUI::UIMenuPopup::ShowContextMenu(*ctx, screenPos, std::move(items));
        };
        outline->AddChild(m_Tree);
        body->AddChild(outline);

        // Middle: the preview, its bar on top -- the view mode menu (Lit), the LOD menu (LOD Auto), Skeleton (left); Preview Lights,
        // Reset View (right) -- and its stats under the bar (Unreal's Static / Skeletal Mesh Editor: View Mode and LOD menus in the
        // viewport toolbar, "LOD / Triangles / Vertices" printed at the viewport's top left).
        auto stage = NoxUI::MakeUI<NoxUI::UIOverlayBox>();
        stage->StyleClass = "MaterialPreview";
        stage->DrawBackground = true;
        stage->WidthMode = NoxUI::UISizeMode::Fill;
        stage->HeightMode = NoxUI::UISizeMode::Fill;
        Ref<MeshPreviewImage> preview(new MeshPreviewImage(&m_View, m_Handle, &m_Joints, &m_Sockets, &m_ShowBones, &m_Pick));
        preview->WidthMode = NoxUI::UISizeMode::Fill;
        preview->HeightMode = NoxUI::UISizeMode::Fill;
        m_Preview = preview;
        stage->AddChild(preview);

        m_ViewModeButton = MakeBarButton("ViewportBarButton", "Lit", "", "View Mode: Lit, Unlit or Cluster LOD Level; Wireframe over any of them", false,
            [this]() { ShowViewModeMenu(); });
        m_ViewModeButton->Chevron = true;
        m_LodButton = MakeBarButton("ViewportBarButton", "LOD Auto", "", "LOD: Auto (the clusters this distance needs) or LOD 0 (the original "
            "triangles only); the preview's own LOD Error", false, [this]() { ShowLodMenu(); });
        m_LodButton->Chevron = true;
        m_BonesButton = MakeBarButton("ViewportBarButton", "Skeleton", "lucide:bone", "Skeleton: the bones and sockets over the preview", true, [this]()
        {
            m_ShowBones = !m_ShowBones;
            RefreshViewButtons();
        });
        m_LightsButton = MakeBarButton("ViewportBarButton", "Preview Lights", "lucide:sun",
            "Preview Lights: lit by its own lights (L + drag turns them); off: by the open scene's lights", true, [this]()
        {
            m_View.Lighting.SceneLights = !m_View.Lighting.SceneLights;
            RefreshViewButtons();
        });
        auto reset = MakeBarButton("ViewportBarButton", "Reset View", "lucide:rotate-ccw", "Reset View: the first angle, distance and light", true, [this]()
        {
            m_View.Pitch = kDefaultPitch;
            m_View.Yaw = kDefaultYaw;
            m_View.Zoom = 1.0f;
            m_View.Lighting.LightYaw = 0.0f;
            m_View.Lighting.LightPitch = 0.0f;
        });
        auto bars = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
        bars->StyleClass = "ViewportBarRow";
        bars->PaddingFromStyle = true;
        bars->WidthMode = NoxUI::UISizeMode::Fill;
        bars->HeightMode = NoxUI::UISizeMode::Auto;
        bars->AddChild(MakeBarGroup("ViewportBar", { m_ViewModeButton }));
        bars->AddChild(MakeBarGroup("ViewportBar", { m_LodButton }));
        if (m_Type == AssetType::Mesh)
            bars->AddChild(MakeBarGroup("ViewportBar", { m_BonesButton }));
        bars->AddChild(MakeFiller());
        bars->AddChild(MakeBarGroup("ViewportBar", { m_LightsButton, reset }));
        m_Stats = Ref<NoxUI::UIElement>(new PreviewStats());
        auto top = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        top->WidthMode = NoxUI::UISizeMode::Fill;
        top->HeightMode = NoxUI::UISizeMode::Auto;
        top->VAlign = NoxUI::UIAlignment::Start;
        top->AddChild(bars);
        top->AddChild(m_Stats);
        stage->AddChild(top);
        body->AddChild(stage);
        RefreshViewButtons();

        // Right: Details of the picked part (DetailsSections), its tab and a filter (Unreal's Details panel: "Search Details").
        auto details = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        details->StyleClass = "InspectorRoot";
        details->StyleClasses = { "MaterialDetails" };
        details->PaddingFromStyle = true;
        details->WidthMode = NoxUI::UISizeMode::Auto;
        details->HeightMode = NoxUI::UISizeMode::Fill;
        {
            auto tabRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
            tabRow->WidthMode = NoxUI::UISizeMode::Fill;
            tabRow->HeightMode = NoxUI::UISizeMode::Auto;
            tabRow->AddChild(Ref<NoxUI::UIElement>(new OutlineTabButton("Details", "lucide:sliders-horizontal", true, {})));
            auto filter = NoxUI::MakeUI<NoxUI::UISearchBar>("Filter properties");
            filter->WidthMode = NoxUI::UISizeMode::Fill;
            filter->OnSearchChanged = [this](const std::string& text)
            {
                m_Filter = text;
                m_RebuildDetails = true;
            };
            auto header = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
            header->StyleClass = "InspectorHeader";
            header->PaddingFromStyle = true;
            header->WidthMode = NoxUI::UISizeMode::Fill;
            header->HeightMode = NoxUI::UISizeMode::Auto;
            header->AddChild(tabRow);
            header->AddChild(filter);
            details->AddChild(header);
        }
        auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
        scroll->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->HeightMode = NoxUI::UISizeMode::Fill;
        scroll->ChildSpacing = 0.0f;
        details->AddChild(scroll);
        m_Details = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_Details->StyleClass = "InspectorSections";
        m_Details->WidthMode = NoxUI::UISizeMode::Fill;
        m_Details->HeightMode = NoxUI::UISizeMode::Auto;
        scroll->AddChild(m_Details);
        body->AddChild(details);

        Update();
        return root;
    }

    void MeshEditor::RefreshViewButtons()
    {
        if (m_ViewModeButton)
        {
            const char* mode = m_View.ClusterLod ? "Cluster LOD Level" : m_View.Unlit ? "Unlit" : "Lit";
            m_ViewModeButton->SetText(m_View.Wireframe ? std::string(mode) + " + Wireframe" : std::string(mode));
        }
        if (m_LodButton)
            m_LodButton->SetText(m_View.Lod.FullDetail ? "LOD 0" : "LOD Auto");
        if (m_BonesButton)
            m_BonesButton->StyleVariant = m_ShowBones ? "on" : "";
        if (m_LightsButton)
            m_LightsButton->StyleVariant = !m_View.Lighting.SceneLights ? "on" : "";
    }

    void MeshEditor::ShowViewModeMenu()
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx || !m_ViewModeButton)
            return;
        auto mode = [this](bool unlit, bool clusterLod)
        {
            return [this, unlit, clusterLod]()
            {
                m_View.Unlit = unlit;
                m_View.ClusterLod = clusterLod;
                RefreshViewButtons();
            };
        };
        const bool lit = !m_View.Unlit && !m_View.ClusterLod;
        std::vector<NoxUI::UIMenuItem> items;
        items.push_back({ "Lit", "", mode(false, false), false, true, lit, false, "The mesh as it is lit" });
        items.push_back({ "Unlit", "", mode(true, false), false, true, m_View.Unlit, false, "Base colours without lighting" });
        items.push_back({ "Cluster LOD Level", "", mode(false, true), false, true, m_View.ClusterLod, false,
                          "Each cluster in the colour of its level: green the original triangles, then yellow, orange, red, magenta, blue as "
                          "they get simpler" });
        items.push_back({ "", "", {}, true });
        items.push_back({ "Wireframe", "", [this]() { m_View.Wireframe = !m_View.Wireframe; RefreshViewButtons(); }, false, true,
                          m_View.Wireframe, false, "The triangles' edges over the picture" });
        NoxUI::UIMenuPopup::ShowPopupMenu(*ctx, m_ViewModeButton->GetBounds(), std::move(items));
    }

    void MeshEditor::ShowLodMenu()
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx || !m_LodButton)
            return;
        std::vector<NoxUI::UIMenuItem> items;
        items.push_back({ "LOD Auto", "", [this]() { m_View.Lod.FullDetail = false; RefreshViewButtons(); }, false, true, !m_View.Lod.FullDetail,
                          false, "The clusters this distance needs (as in the game)" });
        items.push_back({ "LOD 0 (Full Detail)", "", [this]() { m_View.Lod.FullDetail = true; RefreshViewButtons(); }, false, true,
                          m_View.Lod.FullDetail, false, "Only the original triangles, however far away" });
        items.push_back({ "", "", {}, true });
        // The preview's own LOD Error (Renderer::SetExtraViewLod; the scene's viewports keep theirs): the Render Graph window's
        // "LOD Error (px)" values.
        NoxUI::UIMenuItem error{ "LOD Error: " + FormatNumber(m_View.Lod.ErrorPixels, 2) + " px" };
        error.Tooltip = "How far a simplified cluster may be from the original, in pixels of this preview. Higher: simpler sooner.";
        for (float pixels : { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f })
            error.SubItems.push_back({ FormatNumber(pixels, 2) + " px", "", [this, pixels]() { m_View.Lod.ErrorPixels = pixels; }, false,
                                       !m_View.Lod.FullDetail, std::abs(m_View.Lod.ErrorPixels - pixels) < 1e-3f });
        error.Enabled = !m_View.Lod.FullDetail;
        items.push_back(std::move(error));
        NoxUI::UIMenuPopup::ShowPopupMenu(*ctx, m_LodButton->GetBounds(), std::move(items));
    }

    void MeshEditor::UpdateStats()
    {
        auto* stats = static_cast<PreviewStats*>(m_Stats.get());
        const MeshView mesh = m_Loaded ? ViewOf(m_Handle) : MeshView{};
        if (!stats || !mesh)
            return;
        std::vector<std::pair<std::string, std::string>> lines;
        lines.push_back({ "LOD", m_View.Lod.FullDetail ? "0 (Full Detail)" : "Auto, LOD Error " + FormatNumber(m_View.Lod.ErrorPixels, 2) + " px" });
        LivePreviewCamera camera;
        if (AssetPreviewRenderer::Get().GetLivePreviewCamera(m_Handle, camera))
            lines.push_back({ "Distance", FormatLength(camera.Distance) });
        uint64_t triangles = 0, vertices = 0;
        bool counted = true;
        for (size_t i = 0; i < mesh.SubmeshCount(); ++i)
            counted &= SubmeshCounts(mesh.Submesh(i), triangles, vertices);
        if (counted)
        {
            lines.push_back({ "Triangles", FormatCount(triangles) });
            lines.push_back({ "Vertices", FormatCount(vertices) });
        }
        else
            lines.push_back({ "Geometry", "Streamed (pages load as the camera needs them)" });
        lines.push_back({ "Submeshes", FormatCount(mesh.SubmeshCount()) });
        stats->SetLines(std::move(lines));
    }

    bool MeshEditor::LoadMesh()
    {
        if (m_Loaded)
            return true;
        if (AssetManager::RequestAsset(m_Handle) != AssetState::Ready)
            return false;
        const MeshView mesh = ViewOf(m_Handle);
        if (!mesh)
            return false;

        // The material slots: one per material the mesh was imported with (its submeshes grouped by their imported .nmat, else by
        // the embedded material's name), as Unreal lists a mesh's material slots.
        m_Slots.clear();
        std::unordered_map<std::string, size_t> slotByKey;
        const std::vector<AssetHandle>& imported = mesh.Imported();
        for (uint32_t submesh = 0; submesh < mesh.SubmeshCount(); ++submesh)
        {
            const AssetHandle importedAsset = submesh < imported.size() ? imported[submesh] : AssetHandle(0);
            const std::string key = importedAsset != 0 ? std::to_string(static_cast<uint64_t>(importedAsset)) : "embedded:" + mesh.Material(submesh).Name;
            auto [found, added] = slotByKey.try_emplace(key, m_Slots.size());
            if (added)
            {
                Slot slot;
                slot.Imported = importedAsset;
                slot.Name = importedAsset != 0 ? AssetLabel(importedAsset) : (mesh.Material(submesh).Name.empty() ? "Material" : mesh.Material(submesh).Name);
                m_Slots.push_back(std::move(slot));
            }
            m_Slots[found->second].Submeshes.push_back(submesh);
        }

        // The skeleton: its joints' bind poses (the bones over the preview) and its sockets.
        m_Skeleton = mesh.Skeleton();
        m_Animations = mesh.Animations();
        m_Joints.clear();
        m_Sockets.clear();
        if (m_Skeleton != 0 && AssetManager::IsAssetHandleValid(m_Skeleton))
        {
            if (AssetManager::RequestAsset(m_Skeleton) != AssetState::Ready)
                return false;
            if (const Skeleton* skeleton = AssetManager::FindLoadedAsset<Skeleton>(m_Skeleton))
            {
                std::unordered_map<int32_t, size_t> jointOf;
                for (const Skin* skin : skeleton->Skins)
                {
                    for (size_t i = 0; i < skin->Joints.size() && i < skin->InverseBindMatrices.size(); ++i)
                    {
                        const Node* node = skin->Joints[i];
                        if (!node || jointOf.contains(node->Index))
                            continue;
                        jointOf[node->Index] = m_Joints.size();
                        m_Joints.push_back({ node->Index, node->Name, -1, glm::inverse(skin->InverseBindMatrices[i]) });
                    }
                }
                for (Joint& joint : m_Joints)
                {
                    const Node* node = joint.Node < static_cast<int32_t>(skeleton->AllNodes.size()) ? skeleton->AllNodes[joint.Node] : nullptr;
                    for (const Node* parent = node ? node->Parent : nullptr; parent; parent = parent->Parent)
                    {
                        if (const auto found = jointOf.find(parent->Index); found != jointOf.end())
                        {
                            joint.Parent = static_cast<int32_t>(found->second);
                            break;
                        }
                    }
                }
            }
            m_Sockets = AssetManager::GetMetadata(m_Skeleton).Sockets;
        }
        if (m_AnimationButton)
            m_AnimationButton->Visible = !m_Animations.empty();
        if (m_Tree)
            m_Tree->EmptyText = "Nothing here";
        m_Loaded = true;
        return true;
    }

    void MeshEditor::Update()
    {
        if (!m_Tree)
            return;
        if (m_RebuildHeader)
        {
            m_RebuildHeader = false;
            RebuildOutlineHeader();
        }
        const bool loaded = LoadMesh();
        if (loaded && m_RebuildOutline)
            RebuildOutline();
        if (loaded && m_RebuildDetails)
            RebuildDetails();

        if (auto* preview = static_cast<NoxUI::UIImage*>(m_Preview.get()))
        {
            const NoxUI::UIRect bounds = preview->GetBounds();
            const NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
            const float scale = ctx ? ctx->GetEffectiveUIScale() : 1.0f;
            const uint32_t width = static_cast<uint32_t>(std::max(bounds.Width() * scale, 0.0f));
            const uint32_t height = static_cast<uint32_t>(std::max(bounds.Height() * scale, 0.0f));
            Texture2D* image = width >= 16 && height >= 16 ? AssetPreviewRenderer::Get().GetLivePreview(m_Handle, width, height, m_View) : nullptr;
            preview->TextureId = image ? image->GetDescriptorIndexSlot() : ~0u;
        }
        UpdateStats();
    }

    void MeshEditor::SetTab(OutlineTab tab)
    {
        m_Tab = tab;
        m_Search.clear();
        m_RebuildOutline = true;
        m_RebuildHeader = true; // (in Update: the tab clicked is inside the header)
    }

    void MeshEditor::RebuildOutlineHeader()
    {
        if (!m_OutlineHeader)
            return;
        m_OutlineHeader->ClearChildren();
        auto tabRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
        tabRow->WidthMode = NoxUI::UISizeMode::Fill;
        tabRow->HeightMode = NoxUI::UISizeMode::Auto;
        auto addTab = [&](OutlineTab tab, const char* text, const char* icon, const char* tooltip)
        {
            Ref<OutlineTabButton> button(new OutlineTabButton(text, icon, m_Tab == tab, [this, tab]() { if (m_Tab != tab) SetTab(tab); }));
            button->Tooltip = tooltip;
            tabRow->AddChild(button);
        };
        if (m_Type == AssetType::Mesh)
            addTab(OutlineTab::Skeleton, "Skeleton", "lucide:bone", "The skeleton's bones and the sockets on them (right-click a bone: Add Socket)");
        addTab(OutlineTab::Nodes, "Nodes", "lucide:list-tree", "The model's nodes as its file nests them, with their submeshes");
        addTab(OutlineTab::Materials, "Materials", "lucide:palette", "The mesh's material slots (one per imported material)");
        m_OutlineHeader->AddChild(tabRow);

        // The search names what the tab lists; "..." holds the tree's commands (Unreal's Skeleton Tree: search field and its menu).
        const char* placeholder = m_Tab == OutlineTab::Skeleton ? "Search bones" : m_Tab == OutlineTab::Nodes ? "Search nodes" : "Search materials";
        auto search = NoxUI::MakeUI<NoxUI::UISearchBar>(placeholder);
        search->WidthMode = NoxUI::UISizeMode::Fill;
        search->OnSearchChanged = [this](const std::string& text)
        {
            m_Search = Lower(text);
            m_RebuildOutline = true;
        };
        Ref<NoxUI::UIButton> more = MakeBarButton("ToolButton", "Tree options", "lucide:ellipsis", "Expand All, Collapse All", true, {});
        NoxUI::UIButton* moreRaw = more.get();
        more->OnClick = [this, moreRaw]()
        {
            NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
            if (!ctx)
                return;
            std::vector<NoxUI::UIMenuItem> items;
            items.push_back({ "Expand All", "", [this]() { m_Collapsed.clear(); m_ExpandByDefault = true; m_RebuildOutline = true; } });
            items.push_back({ "Collapse All", "", [this]() { m_Collapsed.clear(); m_ExpandByDefault = false; m_RebuildOutline = true; } });
            NoxUI::UIMenuPopup::ShowPopupMenu(*ctx, moreRaw->GetBounds(), std::move(items), true);
        };
        auto searchRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 4.0f);
        searchRow->WidthMode = NoxUI::UISizeMode::Fill;
        searchRow->HeightMode = NoxUI::UISizeMode::Auto;
        searchRow->VAlign = NoxUI::UIAlignment::Center;
        searchRow->AddChild(search);
        if (m_Tab != OutlineTab::Materials)
            searchRow->AddChild(more);
        m_OutlineHeader->AddChild(searchRow);
    }

    void MeshEditor::SetPick(const Pick& pick)
    {
        m_Pick = pick;
        m_RebuildDetails = true;
    }

    AssetHandle MeshEditor::SlotMaterial(uint32_t submesh) const
    {
        const AssetMetadata metadata = AssetManager::GetMetadata(m_Handle);
        return submesh < metadata.MaterialSlots.size() ? metadata.MaterialSlots[submesh] : AssetHandle(0);
    }

    void MeshEditor::RebuildOutline()
    {
        m_RebuildOutline = false;
        const MeshView mesh = ViewOf(m_Handle);
        if (!mesh)
            return;
        auto matches = [this](const std::string& label) { return m_Search.empty() || Lower(label).find(m_Search) != std::string::npos; };
        auto expanded = [this](uint64_t id) { const auto found = m_Collapsed.find(id); return found == m_Collapsed.end() ? m_ExpandByDefault : !found->second; };
        auto icon = [](const char* name)
        {
            return [name](NoxUI::UIDrawList& d, NoxUI::UIVec2 center, float size, NoxUI::UIColor color) { PaintIcon(d, name, center, size, color); };
        };
        std::vector<NoxUI::UITreeNode> rows;

        if (m_Tab == OutlineTab::Skeleton)
        {
            const Skeleton* skeleton = m_Skeleton != 0 ? AssetManager::FindLoadedAsset<Skeleton>(m_Skeleton) : nullptr;
            if (skeleton)
            {
                // Bones as the skeleton nests them, each bone's sockets under it; while searching, the matches and the bones above them.
                std::function<bool(const Node*, NoxUI::UITreeNode&)> build = [&](const Node* node, NoxUI::UITreeNode& out) -> bool
                {
                    out.Id = RowId(PickKind::Bone, node->Index);
                    out.Label = node->Name.empty() ? "Node " + std::to_string(node->Index) : node->Name;
                    out.Expanded = expanded(out.Id) || !m_Search.empty();
                    out.Draggable = false;
                    out.OnPaintIcon = icon("lucide:bone");
                    bool any = matches(out.Label);
                    for (size_t index = 0; index < m_Sockets.size(); ++index)
                    {
                        if (m_Sockets[index].Bone != node->Name || !matches(m_Sockets[index].Name))
                            continue;
                        NoxUI::UITreeNode socket;
                        socket.Id = RowId(PickKind::Socket, static_cast<int32_t>(index));
                        socket.Label = m_Sockets[index].Name;
                        socket.Draggable = false;
                        socket.OnPaintIcon = icon("lucide:anchor");
                        out.Children.push_back(std::move(socket));
                        any = true;
                    }
                    for (const Node* child : node->Children)
                    {
                        NoxUI::UITreeNode childRow;
                        if (child && build(child, childRow))
                        {
                            out.Children.push_back(std::move(childRow));
                            any = true;
                        }
                    }
                    return any;
                };
                for (const Node* root : skeleton->RootNodes)
                {
                    NoxUI::UITreeNode row;
                    if (root && build(root, row))
                        rows.push_back(std::move(row));
                }
            }
        }
        else if (m_Tab == OutlineTab::Nodes)
        {
            // The mesh itself (the asset's details), then the model's nodes as its file nests them with their submeshes; a mesh without
            // nodes lists its submeshes.
            NoxUI::UITreeNode asset;
            asset.Id = kAssetRow;
            asset.Label = m_Name;
            asset.Draggable = false;
            asset.OnPaintIcon = icon(m_Type == AssetType::Mesh ? "lucide:person-standing" : "lucide:box");
            rows.push_back(std::move(asset));

            const std::vector<MeshNodeData>& nodes = mesh.Nodes();
            auto submeshRow = [&](uint32_t submesh)
            {
                NoxUI::UITreeNode row;
                row.Id = RowId(PickKind::Submesh, static_cast<int32_t>(submesh));
                row.Label = mesh.SubmeshName(submesh).empty() ? "Submesh " + std::to_string(submesh) : mesh.SubmeshName(submesh);
                const std::vector<AssetHandle>& assets = mesh.MaterialAssets();
                row.Badge = submesh < assets.size() && assets[submesh] != 0 ? AssetLabel(assets[submesh]) : mesh.Material(submesh).Name;
                row.Draggable = false;
                row.OnPaintIcon = icon("lucide:triangle");
                return row;
            };
            std::vector<std::vector<int32_t>> children(nodes.size());
            std::vector<int32_t> roots;
            for (int32_t index = 0; index < static_cast<int32_t>(nodes.size()); ++index)
            {
                const int32_t parent = nodes[index].Parent;
                if (parent == -1)
                    roots.push_back(index);
                else if (parent >= 0 && parent < static_cast<int32_t>(nodes.size()))
                    children[parent].push_back(index);
            }
            std::function<bool(int32_t, NoxUI::UITreeNode&)> build = [&](int32_t index, NoxUI::UITreeNode& out) -> bool
            {
                const MeshNodeData& node = nodes[index];
                out.Id = RowId(PickKind::Node, index);
                out.Label = node.Name.empty() ? "Node " + std::to_string(index) : node.Name;
                out.Expanded = expanded(out.Id) || !m_Search.empty();
                out.Draggable = false;
                out.OnPaintIcon = icon("lucide:git-fork");
                bool any = matches(out.Label);
                if (node.FirstSubmesh != UINT32_MAX)
                {
                    for (uint32_t submesh = node.FirstSubmesh; submesh < node.FirstSubmesh + node.SubmeshCount && submesh < mesh.SubmeshCount(); ++submesh)
                    {
                        NoxUI::UITreeNode row = submeshRow(submesh);
                        if (!matches(row.Label))
                            continue;
                        out.Children.push_back(std::move(row));
                        any = true;
                    }
                }
                for (int32_t child : children[index])
                {
                    NoxUI::UITreeNode childRow;
                    if (build(child, childRow))
                    {
                        out.Children.push_back(std::move(childRow));
                        any = true;
                    }
                }
                return any;
            };
            for (int32_t root : roots)
            {
                NoxUI::UITreeNode row;
                if (build(root, row))
                    rows.push_back(std::move(row));
            }
            if (roots.empty())
            {
                for (uint32_t submesh = 0; submesh < mesh.SubmeshCount(); ++submesh)
                {
                    NoxUI::UITreeNode row = submeshRow(submesh);
                    if (matches(row.Label))
                        rows.push_back(std::move(row));
                }
            }
        }
        else
        {
            const std::vector<AssetHandle>& assets = mesh.MaterialAssets();
            for (size_t index = 0; index < m_Slots.size(); ++index)
            {
                const Slot& slot = m_Slots[index];
                const uint32_t first = slot.Submeshes.front();
                const AssetHandle current = first < assets.size() ? assets[first] : AssetHandle(0);
                NoxUI::UITreeNode row;
                row.Id = RowId(PickKind::Slot, static_cast<int32_t>(index));
                row.Label = current != 0 ? AssetLabel(current) : slot.Name;
                row.Badge = slot.Submeshes.size() == 1 ? "1 submesh" : std::to_string(slot.Submeshes.size()) + " submeshes";
                row.Draggable = false;
                row.OnPaintIcon = icon("lucide:palette");
                if (matches(row.Label) || matches(slot.Name))
                    rows.push_back(std::move(row));
            }
        }

        m_Tree->SetNodes(std::move(rows));
        const uint64_t picked = m_Pick.Kind == PickKind::Asset ? kAssetRow : RowId(m_Pick.Kind, m_Pick.Index);
        m_Tree->SetSelectedId(picked);
    }

    void MeshEditor::ApplySlot(const Slot& slot, AssetHandle material)
    {
        const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
        if (!assets)
            return;
        std::vector<AssetHandle> slots = assets->GetMetadata(m_Handle).MaterialSlots;
        for (uint32_t submesh : slot.Submeshes)
        {
            if (submesh >= slots.size())
                slots.resize(submesh + 1, AssetHandle(0));
            // (The imported material picked again is the same as no slot.)
            slots[submesh] = material == slot.Imported ? AssetHandle(0) : material;
        }
        assets->SetMeshMaterialSlots(m_Handle, std::move(slots));
        if (m_Hooks.ActiveScene)
            if (Ref<Scene> scene = m_Hooks.ActiveScene())
                scene->RefreshMeshEntities(m_Handle);
        AssetPreviewRenderer::Get().RefreshAsset(m_Handle);
        m_RebuildOutline = m_RebuildDetails = true;
    }

    void MeshEditor::ApplySubmeshMaterial(uint32_t submesh, AssetHandle material)
    {
        Slot single;
        const MeshView mesh = ViewOf(m_Handle);
        if (mesh && submesh < mesh.Imported().size())
            single.Imported = mesh.Imported()[submesh];
        single.Submeshes = { submesh };
        ApplySlot(single, material);
    }

    void MeshEditor::CommitSockets()
    {
        if (const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr; assets && m_Skeleton != 0)
            assets->SetSkeletonSockets(m_Skeleton, m_Sockets);
    }

    std::string MeshEditor::UniqueSocketName(const std::string& base) const
    {
        auto taken = [this](const std::string& name)
        {
            return std::any_of(m_Sockets.begin(), m_Sockets.end(), [&](const SkeletonSocket& socket) { return socket.Name == name; });
        };
        if (!taken(base))
            return base;
        for (int n = 1;; ++n)
        {
            const std::string name = base + "_" + std::to_string(n);
            if (!taken(name))
                return name;
        }
    }

    void MeshEditor::AddSocket(const std::string& bone)
    {
        SkeletonSocket socket;
        socket.Name = UniqueSocketName(bone + "_Socket");
        socket.Bone = bone;
        m_Sockets.push_back(socket);
        CommitSockets();
        m_Pick = { PickKind::Socket, static_cast<int32_t>(m_Sockets.size() - 1) };
        m_RebuildOutline = m_RebuildDetails = true;
    }

    void MeshEditor::RebuildDetails()
    {
        m_RebuildDetails = false;
        m_Details->ClearChildren();
        const MeshView mesh = ViewOf(m_Handle);
        if (!mesh)
            return;
        UILayer* uiLayer = Application::Get().GetUILayer();
        NoxUI::UIContext* context = uiLayer ? &uiLayer->GetContext() : nullptr;
        DetailsSections sections(m_Details, context, m_ExpandedSections, "MeshSection_", m_Filter);
        const Skeleton* skeleton = m_Skeleton != 0 ? AssetManager::FindLoadedAsset<Skeleton>(m_Skeleton) : nullptr;
        const std::vector<AssetHandle>& assets = mesh.MaterialAssets();

        auto materialRows = [&](InspectorCardBuilder& rows, AssetHandle imported, AssetHandle current, std::function<void(AssetHandle)> assign)
        {
            rows.AddAssetSlot("Material", current, { AssetType::Material }, std::move(assign), "None (the imported material)");
            rows.AddReadonly("Imported Material", AssetLabel(imported));
            if (current != imported)
                rows.AddStatusNote("Set on the asset: every entity drawing this mesh uses it (an entity's Material component still overrides it).");
        };

        switch (m_Pick.Kind)
        {
        case PickKind::Asset:
        default:
        {
            sections.Add({ "Geometry", true });
            sections.Add({ "Animations", true });
            InspectorCardBuilder rows = sections.Builder("Geometry");
            rows.AddReadonly("Type", m_Type == AssetType::Mesh ? "Skeletal Mesh" : "Static Mesh");
            rows.AddReadonly("Submeshes", FormatCount(mesh.SubmeshCount()));
            rows.AddReadonly("Material Slots", FormatCount(m_Slots.size()));
            glm::vec3 lowest(FLT_MAX), highest(-FLT_MAX);
            bool streamed = false;
            for (size_t i = 0; i < mesh.SubmeshCount(); ++i)
            {
                const MeshHandle& submesh = mesh.Submesh(i);
                streamed |= submesh.streamingId != UINT32_MAX;
                if (!submesh.hasBounds)
                    continue;
                lowest = glm::min(lowest, submesh.boundsMin);
                highest = glm::max(highest, submesh.boundsMax);
            }
            if (lowest.x <= highest.x)
            {
                const glm::vec3 size = highest - lowest;
                rows.AddReadonly("Size", FormatLength(size.x) + " x " + FormatLength(size.y) + " x " + FormatLength(size.z));
            }
            uint64_t triangles = 0, vertices = 0;
            bool counted = true;
            for (size_t i = 0; i < mesh.SubmeshCount(); ++i)
                counted &= SubmeshCounts(mesh.Submesh(i), triangles, vertices);
            if (counted)
            {
                rows.AddReadonly("Triangles", FormatCount(triangles));
                rows.AddReadonly("Vertices", FormatCount(vertices));
            }
            rows.AddReadonly("Morph Targets", FormatCount(GetMeshMorphTargets(m_Handle).size()));
            rows.AddReadonly("Streams Geometry", streamed ? "Yes" : "No");
            rows.AddReadonly("Level of Detail", "Cluster LODs");
            if (skeleton)
                rows.AddReadonly("Skeleton", AssetLabel(m_Skeleton));
            InspectorCardBuilder clips = sections.Builder("Animations");
            if (m_Animations.empty())
                clips.AddStatusNote("No animation clips were imported with it.");
            for (AssetHandle clip : m_Animations)
                clips.AddReadonly("Clip", AssetLabel(clip));
            break;
        }
        case PickKind::Submesh:
        {
            const uint32_t index = static_cast<uint32_t>(m_Pick.Index);
            if (index >= mesh.SubmeshCount())
                break;
            sections.Add({ "Submesh", true });
            sections.Add({ "Material", true });
            InspectorCardBuilder rows = sections.Builder("Submesh");
            rows.AddReadonly("Name", mesh.SubmeshName(index).empty() ? "Submesh " + std::to_string(index) : mesh.SubmeshName(index));
            rows.AddReadonly("Index", std::to_string(index));
            const MeshHandle& submesh = mesh.Submesh(index);
            uint64_t triangles = 0, vertices = 0;
            if (SubmeshCounts(submesh, triangles, vertices))
            {
                rows.AddReadonly("Triangles", FormatCount(triangles));
                rows.AddReadonly("Vertices", FormatCount(vertices));
            }
            if (submesh.hasBounds)
            {
                const glm::vec3 size = submesh.boundsMax - submesh.boundsMin;
                rows.AddReadonly("Size", FormatLength(size.x) + " x " + FormatLength(size.y) + " x " + FormatLength(size.z));
            }
            InspectorCardBuilder material = sections.Builder("Material");
            const AssetHandle imported = index < mesh.Imported().size() ? mesh.Imported()[index] : AssetHandle(0);
            const AssetHandle current = index < assets.size() ? assets[index] : AssetHandle(0);
            materialRows(material, imported, current, [this, index](AssetHandle picked) { ApplySubmeshMaterial(index, picked); });
            break;
        }
        case PickKind::Slot:
        {
            if (m_Pick.Index < 0 || m_Pick.Index >= static_cast<int32_t>(m_Slots.size()))
                break;
            const Slot slot = m_Slots[m_Pick.Index];
            sections.Add({ "Material Slot", true });
            InspectorCardBuilder rows = sections.Builder("Material Slot");
            const uint32_t first = slot.Submeshes.front();
            const AssetHandle current = first < assets.size() ? assets[first] : AssetHandle(0);
            materialRows(rows, slot.Imported, current, [this, slot](AssetHandle picked) { ApplySlot(slot, picked); });
            rows.AddReadonly("Submeshes", std::to_string(slot.Submeshes.size()));
            break;
        }
        case PickKind::Node:
        {
            const std::vector<MeshNodeData>& nodes = mesh.Nodes();
            if (m_Pick.Index < 0 || m_Pick.Index >= static_cast<int32_t>(nodes.size()))
                break;
            const MeshNodeData& node = nodes[m_Pick.Index];
            sections.Add({ "Node", true });
            InspectorCardBuilder rows = sections.Builder("Node");
            rows.AddReadonly("Name", node.Name);
            rows.AddReadonly("Parent", node.Parent >= 0 && node.Parent < static_cast<int32_t>(nodes.size()) ? nodes[node.Parent].Name : "None");
            const glm::vec3 rotation = glm::degrees(glm::eulerAngles(node.Rotation));
            AddReadonlyVec3(rows, "Translation", node.Translation, "The node's position in its parent, as the file stores it (read-only)");
            AddReadonlyVec3(rows, "Rotation", rotation, "The node's rotation in its parent, in degrees (read-only)");
            AddReadonlyVec3(rows, "Scale", node.Scale, "The node's scale (read-only)");
            rows.AddReadonly("Submeshes", node.FirstSubmesh == UINT32_MAX ? "0" : std::to_string(node.SubmeshCount));
            break;
        }
        case PickKind::Bone:
        {
            const Node* node = skeleton && m_Pick.Index >= 0 && m_Pick.Index < static_cast<int32_t>(skeleton->AllNodes.size())
                ? skeleton->AllNodes[m_Pick.Index] : nullptr;
            if (!node)
                break;
            sections.Add({ "Bone", true });
            sections.Add({ "Sockets", true });
            InspectorCardBuilder rows = sections.Builder("Bone");
            rows.AddReadonly("Name", node->Name);
            rows.AddReadonly("Parent", node->Parent ? node->Parent->Name : "None");
            glm::vec3 translation, rotation, scale;
            RestParts(*node, translation, rotation, scale);
            AddReadonlyVec3(rows, "Rest Translation", translation, "The bone's rest position in its parent bone (read-only: the imported pose)");
            AddReadonlyVec3(rows, "Rest Rotation", rotation, "The bone's rest rotation in its parent bone, in degrees (read-only)");
            AddReadonlyVec3(rows, "Rest Scale", scale, "The bone's rest scale (read-only)");
            InspectorCardBuilder sockets = sections.Builder("Sockets");
            int count = 0;
            for (const SkeletonSocket& socket : m_Sockets)
            {
                if (socket.Bone != node->Name)
                    continue;
                // Each socket on the bone: its name and where it sits (pick it in the tree to edit it).
                sockets.AddSubheader(socket.Name, "A socket on this bone: pick it in the Skeleton tree to edit it");
                AddReadonlyVec3(sockets, "Offset", socket.Offset, "Where the socket sits, in the bone's space");
                AddReadonlyVec3(sockets, "Rotation Offset", glm::degrees(socket.RotationOffset), "The socket's turn in the bone's space, in degrees");
                ++count;
            }
            if (count == 0)
                sockets.AddStatusNote("No sockets on this bone.");
            auto add = MakeBarButton("Button", "Add Socket", "lucide:plus", "A socket on this bone (a Bone Socket component attaches to it by name)", false,
                [this, bone = node->Name]() { AddSocket(bone); });
            sockets.Body->AddChild(add);
            break;
        }
        case PickKind::Socket:
        {
            if (m_Pick.Index < 0 || m_Pick.Index >= static_cast<int32_t>(m_Sockets.size()))
                break;
            const int32_t index = m_Pick.Index;
            sections.Add({ "Socket", true });
            InspectorCardBuilder rows = sections.Builder("Socket");
            SkeletonSocket& socket = m_Sockets[index];
            // The name: unique on the skeleton (a Bone Socket component finds it by name).
            rows.AddString("Name", &socket.Name, "Socket name", [this, index]()
            {
                SkeletonSocket& edited = m_Sockets[index];
                const std::string wanted = edited.Name.empty() ? edited.Bone + "_Socket" : edited.Name;
                edited.Name.clear();
                edited.Name = UniqueSocketName(wanted);
                CommitSockets();
                m_RebuildOutline = true;
            }, "The name a Bone Socket component's Socket Name uses");
            rows.AddReadonly("Bone", socket.Bone);
            rows.AddLengthVec3("Offset", &socket.Offset, [this]() { CommitSockets(); }, "Where the socket sits, in the bone's space");
            // Degrees in the field; radians on the socket (as the Bone Socket component keeps them).
            m_SocketRotationDegrees = glm::degrees(socket.RotationOffset);
            rows.AddVec3("Rotation Offset", &m_SocketRotationDegrees, 0.5f, [this, index]()
            {
                m_Sockets[index].RotationOffset = glm::radians(m_SocketRotationDegrees);
                CommitSockets();
            }, "The socket's turn in the bone's space, in degrees");
            rows.AddVec3("Scale", &socket.Scale, 0.02f, [this]() { CommitSockets(); });
            auto remove = MakeBarButton("Button", "Delete Socket", "lucide:trash-2", "Remove this socket (Bone Socket components using it stay where they are)", false,
                [this, index]()
                {
                    if (index >= static_cast<int32_t>(m_Sockets.size()))
                        return;
                    m_Sockets.erase(m_Sockets.begin() + index);
                    CommitSockets();
                    m_Pick = Pick{};
                    m_RebuildOutline = m_RebuildDetails = true;
                });
            rows.Body->AddChild(remove);
            break;
        }
        }
        sections.Finish();
    }
}
