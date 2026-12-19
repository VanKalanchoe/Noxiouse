#include "MeshEditor.h"

#include "Panels/InspectorWidgets.h"
#include "Panels/PanelTabButton.h"
#include "Panels/PreviewScene.h"
#include "NoxCore/Animation/AnimPose.h"
#include "NoxCore/Animation/AnimationSequence.h"
#include "NoxCore/Animation/Skeleton.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Physics/MeshColliderGeometry.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/ModelInstance.h"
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
#include <NoxUI/Widgets/UISlider.h>
#include <NoxUI/Widgets/UITreeView.h>
#include <NoxUI/Widgets/UIVectorEdit.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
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
        // The Bounds (box and sphere) and Collision (the nodes' colliders) overlays.
        constexpr NoxUI::UIThemeToken kBounds{ "PreviewBounds", { 1.0f, 0.68f, 0.40f, 1.0f } };
        constexpr NoxUI::UIThemeToken kCollision{ "PreviewCollision", { 0.58f, 0.90f, 0.80f, 1.0f } };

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
                             const std::vector<glm::mat4>* posedJoints, const std::vector<SkeletonSocket>* sockets, const bool* showBones,
                             const MeshEditor::Pick* pick, const std::vector<MeshEditor::OverlayLine>* overlay, const bool* showBounds,
                             const bool* showCollision)
                : NoxUI::UIImage(~0u, { 64.0f, 64.0f }), m_View(view), m_Mesh(mesh), m_Joints(joints), m_PosedJoints(posedJoints),
                  m_Sockets(sockets), m_ShowBones(showBones), m_Pick(pick), m_Overlay(overlay), m_ShowBounds(showBounds),
                  m_ShowCollision(showCollision)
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
                if (Input::IsKeyDown(Key::L) && !m_View->Lighting.SceneLights && m_View->Scene)
                {
                    // The preview scene's light, fixed in the world (the current Preview Scene Settings profile's).
                    TurnPreviewSceneLight(dx, -dy);
                    return true;
                }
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
                const bool bones = *m_ShowBones && !m_Joints->empty();
                const bool overlay = (*m_ShowBounds || *m_ShowCollision) && !m_Overlay->empty();
                if ((!bones && !overlay) || TextureId == ~0u || !AssetPreviewRenderer::Get().GetLivePreviewCamera(m_Mesh, camera))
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
                // Bounds and colliders first (under the bones): each line clipped to the part in front of the camera.
                if (overlay)
                {
                    const NoxUI::UIColor boundsColor = kBounds.Get();
                    const NoxUI::UIColor collisionColor = kCollision.Get();
                    for (const MeshEditor::OverlayLine& segment : *m_Overlay)
                    {
                        if (segment.Collision ? !*m_ShowCollision : !*m_ShowBounds)
                            continue;
                        glm::vec2 a, b;
                        if (project(segment.From, a) && project(segment.To, b))
                            line(a, b, 1.25f, segment.Collision ? collisionColor : boundsColor);
                    }
                }
                if (!bones)
                {
                    drawList.PopClipRect();
                    return;
                }
                // The joints as the animation bar poses them (model space), else their bind pose.
                const bool posed = m_PosedJoints->size() == m_Joints->size();
                auto jointMatrix = [&](size_t index) -> const glm::mat4& { return posed ? (*m_PosedJoints)[index] : (*m_Joints)[index].BindPose; };
                const NoxUI::UIColor bone = kBone.Get();
                const NoxUI::UIColor picked = kBonePicked.Get();
                const int32_t pickedNode = m_Pick->Kind == MeshEditor::PickKind::Bone ? m_Pick->Index : -1;
                for (size_t index = 0; index < m_Joints->size(); ++index)
                {
                    const MeshEditor::Joint& joint = (*m_Joints)[index];
                    glm::vec2 at;
                    if (!project(glm::vec3(jointMatrix(index)[3]), at))
                        continue;
                    const bool isPicked = joint.Node == pickedNode;
                    if (joint.Parent >= 0)
                    {
                        glm::vec2 parent;
                        if (project(glm::vec3(jointMatrix(static_cast<size_t>(joint.Parent))[3]), parent))
                            line(parent, at, isPicked ? 2.5f : 1.5f, isPicked ? picked : bone);
                    }
                    dot(at, isPicked ? 4.0f : 2.5f, isPicked ? picked : bone);
                }
                // Sockets: a dot where each sits (its bone's bind pose and its offset), the picked one larger.
                const NoxUI::UIColor socketColor = kSocket.Get();
                for (size_t index = 0; index < m_Sockets->size(); ++index)
                {
                    const SkeletonSocket& socket = (*m_Sockets)[index];
                    for (size_t jointIndex = 0; jointIndex < m_Joints->size(); ++jointIndex)
                    {
                        if ((*m_Joints)[jointIndex].Name != socket.Bone)
                            continue;
                        const glm::vec3 position = glm::vec3(jointMatrix(jointIndex) * glm::vec4(socket.Offset, 1.0f));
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
            const std::vector<glm::mat4>* m_PosedJoints = nullptr;
            const std::vector<SkeletonSocket>* m_Sockets = nullptr;
            const bool* m_ShowBones = nullptr;
            const MeshEditor::Pick* m_Pick = nullptr;
            const std::vector<MeshEditor::OverlayLine>* m_Overlay = nullptr;
            const bool* m_ShowBounds = nullptr;
            const bool* m_ShowCollision = nullptr;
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

        using OutlineTabButton = PanelTabButton;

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
        m_View.Scene = true; // (UE's Static / Skeletal Mesh editors: the asset on a floor in the preview scene)
        m_Tab = m_Type == AssetType::Mesh ? OutlineTab::Skeleton : OutlineTab::Nodes;
    }

    MeshEditor::~MeshEditor()
    {
        // Closed: unsaved slots go back to the saved ones (closed with unsaved edits, the manager asked first: Save or Revert ran). The
        // skeleton's sockets too -- unless another Mesh window of a mesh with the same skeleton still shows them: they stay its unsaved
        // edits (its Save writes them).
        if (const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr)
        {
            if (m_HeldMesh != 0 && assets->HasUnsavedEdits(m_HeldMesh))
                assets->RevertHeldEdits(m_HeldMesh);
            if (m_HeldSkeleton != 0 && assets->HeldEditHolders(m_HeldSkeleton) <= 1 && assets->HasUnsavedEdits(m_HeldSkeleton))
                assets->RevertHeldEdits(m_HeldSkeleton);
        }
        ReleaseEdits();
    }

    void MeshEditor::HoldEdits()
    {
        const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
        if (!assets)
            return;
        // Once per asset for this window (a reload after a reimport may bring another skeleton).
        auto hold = [&](AssetHandle& held, AssetHandle wanted)
        {
            if (held == wanted)
                return;
            if (held != 0)
                assets->ReleaseHeldEdits(held);
            held = wanted;
            if (held != 0)
                assets->HoldSavedEdits(held);
        };
        hold(m_HeldMesh, m_Handle);
        hold(m_HeldSkeleton, m_Skeleton);
        m_SeenSocketsVersion = SkeletonSocketsVersion();
    }

    void MeshEditor::ReleaseEdits()
    {
        if (const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr)
        {
            if (m_HeldMesh != 0)
                assets->ReleaseHeldEdits(m_HeldMesh);
            if (m_HeldSkeleton != 0)
                assets->ReleaseHeldEdits(m_HeldSkeleton);
        }
        m_HeldMesh = m_HeldSkeleton = 0;
    }

    void MeshEditor::FollowSharedSockets()
    {
        if (m_Skeleton == 0 || SkeletonSocketsVersion() == m_SeenSocketsVersion)
            return;
        m_SeenSocketsVersion = SkeletonSocketsVersion();
        std::vector<SkeletonSocket> current = AssetManager::GetMetadata(m_Skeleton).Sockets;
        const bool same = current.size() == m_Sockets.size() &&
                          std::equal(current.begin(), current.end(), m_Sockets.begin(), [](const SkeletonSocket& a, const SkeletonSocket& b)
                          {
                              return a.Name == b.Name && a.Bone == b.Bone && a.Offset == b.Offset && a.RotationOffset == b.RotationOffset &&
                                     a.Scale == b.Scale;
                          });
        if (same)
            return;
        m_Sockets = std::move(current);
        if (m_Pick.Kind == PickKind::Socket && m_Pick.Index >= static_cast<int32_t>(m_Sockets.size()))
            m_Pick = Pick{};
        m_RebuildOutline = m_RebuildDetails = true;
    }

    bool MeshEditor::IsDirty() const
    {
        const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
        return assets && (assets->HasUnsavedEdits(m_Handle) || (m_Skeleton != 0 && assets->HasUnsavedEdits(m_Skeleton)));
    }

    void MeshEditor::Save()
    {
        const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
        if (!assets || !IsDirty())
            return;
        assets->SaveHeldEdits(m_Handle);
        if (m_Skeleton != 0)
            assets->SaveHeldEdits(m_Skeleton); // (another Mesh window of the same skeleton sees it saved too)
        if (Notify)
            Notify({ NoxUI::UINotificationSeverity::Success, "Mesh saved", m_Name + ": material slots and sockets written to the asset registry" });
    }

    bool MeshEditor::RevertToDisk()
    {
        const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
        if (!assets)
            return false;
        if (!IsDirty())
            return true;
        const bool slotsChanged = assets->HasUnsavedEdits(m_Handle);
        assets->RevertHeldEdits(m_Handle);
        if (m_Skeleton != 0)
        {
            assets->RevertHeldEdits(m_Skeleton);
            m_Sockets = AssetManager::GetMetadata(m_Skeleton).Sockets;
        }
        if (slotsChanged)
        {
            if (m_Hooks.ActiveScene)
                if (Ref<Scene> scene = m_Hooks.ActiveScene())
                    scene->RefreshMeshEntities(m_Handle);
            AssetPreviewRenderer::Get().RefreshAsset(m_Handle);
        }
        m_SeenSocketsVersion = SkeletonSocketsVersion();
        if (m_Pick.Kind == PickKind::Socket && m_Pick.Index >= static_cast<int32_t>(m_Sockets.size()))
            m_Pick = Pick{};
        m_RebuildOutline = m_RebuildDetails = true;
        return true;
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

        // Toolbar: Save (lit while there are unsaved slot or socket edits), Revert; Find in Content Drawer, Reimport; Open Animation at
        // the right (a skeletal mesh with clips).
        m_SaveButton = MakeBarButton("ToolButton", "Save", "lucide:save", "Save", false, [this]() { Save(); });
        m_RevertButton = MakeBarButton("ToolButton", "Revert", "lucide:undo-2",
            "Drop the unsaved changes: the material slots and sockets as they were last saved", false, [this]() { RevertToDisk(); });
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
        toolbar->AddChild(MakeBarGroup("ToolGroup", { m_SaveButton, m_RevertButton }));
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
        Ref<MeshPreviewImage> preview(new MeshPreviewImage(&m_View, m_Handle, &m_Joints, &m_PosedJoints, &m_Sockets, &m_ShowBones, &m_Pick,
                                                           &m_OverlayLines, &m_ShowBounds, &m_ShowCollision));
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
        m_BoundsButton = MakeBarButton("ViewportBarButton", "Bounds", "lucide:scan",
            "Bounds: the mesh's bounding box and sphere (what culling and the shadows' range use)", true, [this]()
        {
            m_ShowBounds = !m_ShowBounds;
            RefreshViewButtons();
        });
        m_CollisionButton = MakeBarButton("ViewportBarButton", "Collision", "lucide:shield", "Collision: the colliders its nodes carry", true, [this]()
        {
            m_ShowCollision = !m_ShowCollision;
            RefreshViewButtons();
        });
        m_BonesButton = MakeBarButton("ViewportBarButton", "Skeleton", "lucide:bone", "Skeleton: the bones and sockets over the preview", true, [this]()
        {
            m_ShowBones = !m_ShowBones;
            RefreshViewButtons();
        });
        m_LightsButton = MakeBarButton("ViewportBarButton", "Preview Lights", "lucide:sun",
            "Preview Lights: lit by the preview scene's light (Preview Scene Settings; L + drag turns it); off: by the open scene's lights", true, [this]()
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
            bars->AddChild(MakeBarGroup("ViewportBar", { m_BoundsButton, m_CollisionButton, m_BonesButton }));
        else
            bars->AddChild(MakeBarGroup("ViewportBar", { m_BoundsButton, m_CollisionButton }));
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

        // The animation bar at the preview's bottom (a skeletal mesh): the clip posing it (Reference Pose: none), Play / Pause, Loop,
        // the play rate, the scrubber and the time -- Unreal's Skeletal Mesh Editor preview (Preview Scene Settings > Animation,
        // the viewport's transport bar).
        if (m_Type == AssetType::Mesh)
        {
            m_ClipButton = MakeBarButton("ViewportBarButton", "Reference Pose", "lucide:film", "The clip posing the preview (Reference Pose: the bind pose)",
                false, [this]() { ShowClipMenu(); });
            m_ClipButton->Chevron = true;
            m_PlayButton = MakeBarButton("ViewportBarButton", "Play", "lucide:play", "Play / Pause", true, [this]()
            {
                if (m_PreviewClip == 0)
                    return;
                if (!m_Playing && !m_Looping && m_ClipTime >= m_ClipLength)
                    m_ClipTime = 0.0f;
                m_Playing = !m_Playing;
                m_LastTick = 0;
                RefreshAnimationBar();
            });
            m_LoopButton = MakeBarButton("ViewportBarButton", "Loop", "lucide:repeat", "Loop: start again at the end", true, [this]()
            {
                m_Looping = !m_Looping;
                RefreshAnimationBar();
            });
            m_RateButton = MakeBarButton("ViewportBarButton", "1.0×", "", "Play rate", false, [this]() { ShowRateMenu(); });
            m_Scrubber = Ref<NoxUI::UISlider>(new NoxUI::UISlider(0.0f, 0.0f, 1.0f, [this](float value)
            {
                m_ClipTime = value;
                m_Playing = false; // (scrubbing, as Unreal's timeline)
                RefreshAnimationBar();
            }));
            m_Scrubber->ShowValue = false;
            m_Scrubber->WidthMode = NoxUI::UISizeMode::Fill;
            m_Scrubber->VAlign = NoxUI::UIAlignment::Center;
            m_Scrubber->Tooltip = "Drag to scrub the clip";
            m_TimeLabel = NoxUI::MakeUI<NoxUI::UILabel>("");
            m_TimeLabel->StyleClass = "ViewportBarText";
            m_TimeLabel->VAlign = NoxUI::UIAlignment::Center;
            m_TimeLabel->Margin = NoxUI::UIThickness{ 8.0f, 0.0f, 4.0f, 0.0f };
            auto transport = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
            transport->WidthMode = NoxUI::UISizeMode::Fill;
            transport->HeightMode = NoxUI::UISizeMode::Auto;
            transport->VAlign = NoxUI::UIAlignment::Center;
            transport->AddChild(m_ClipButton);
            transport->AddChild(m_PlayButton);
            transport->AddChild(m_LoopButton);
            transport->AddChild(m_RateButton);
            transport->AddChild(m_Scrubber);
            transport->AddChild(m_TimeLabel);
            auto bar = MakeBarGroup("ViewportBar", { transport });
            bar->WidthMode = NoxUI::UISizeMode::Fill;
            auto bottom = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            bottom->StyleClass = "ViewportBarRow";
            bottom->PaddingFromStyle = true;
            bottom->WidthMode = NoxUI::UISizeMode::Fill;
            bottom->HeightMode = NoxUI::UISizeMode::Auto;
            bottom->VAlign = NoxUI::UIAlignment::End;
            bottom->AddChild(bar);
            m_AnimationBar = bottom;
            stage->AddChild(bottom);
            RefreshAnimationBar();
        }
        body->AddChild(stage);
        RefreshViewButtons();

        // Right: Details of the picked part (DetailsSections), its tab and a filter (Unreal's Details panel: "Search Details").
        auto details = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        details->StyleClass = "InspectorRoot";
        details->StyleClasses = { "MaterialDetails" };
        details->PaddingFromStyle = true;
        details->WidthMode = NoxUI::UISizeMode::Auto;
        details->HeightMode = NoxUI::UISizeMode::Fill;
        m_DetailsHeader = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        m_DetailsHeader->StyleClass = "InspectorHeader";
        m_DetailsHeader->PaddingFromStyle = true;
        m_DetailsHeader->WidthMode = NoxUI::UISizeMode::Fill;
        m_DetailsHeader->HeightMode = NoxUI::UISizeMode::Auto;
        details->AddChild(m_DetailsHeader);
        RebuildDetailsHeader();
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
        if (m_BoundsButton)
            m_BoundsButton->StyleVariant = m_ShowBounds ? "on" : "";
        if (m_CollisionButton)
        {
            m_CollisionButton->StyleVariant = m_ShowCollision ? "on" : "";
            m_CollisionButton->Tooltip = m_ColliderCount == 0 ? "Collision: this mesh's nodes carry no colliders (nothing to show)"
                : std::format("Collision: the colliders its nodes carry ({})", m_ColliderCount);
        }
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

        // Clips cooked from the same model file (the Animation Clip window finds its preview mesh the same way) join the mesh's own.
        if (const auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr)
        {
            const AssetMetadata& own = assets->GetMetadata(m_Handle);
            if (!own.SourceFilePath.empty())
            {
                std::vector<AssetHandle> sameSource;
                for (const auto& [handle, metadata] : assets->GetAssetRegistry())
                    if (metadata.Type == AssetType::AnimationSequence && metadata.SourceFilePath == own.SourceFilePath &&
                        std::find(m_Animations.begin(), m_Animations.end(), handle) == m_Animations.end())
                        sameSource.push_back(handle);
                std::sort(sameSource.begin(), sameSource.end(), [](AssetHandle a, AssetHandle b) { return AssetLabel(a) < AssetLabel(b); });
                m_Animations.insert(m_Animations.end(), sameSource.begin(), sameSource.end());
            }
        }
        // The morph targets (the Morph Targets tab), at their defaults.
        m_MorphTargets = GetMeshMorphTargets(m_Handle);
        m_MorphWeights.clear();
        for (const auto& [name, weight] : m_MorphTargets)
            m_MorphWeights[name] = weight;

        m_Loaded = true;
        HoldEdits();
        BuildOverlayLines();
        RefreshViewButtons();
        RefreshAnimationBar();
        m_RebuildDetailsHeader = true;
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
        // The Preview Scene Settings tab follows the profiles changed in another window (one picked, added, removed).
        if (m_DetailsTab == DetailsTab::PreviewScene && PreviewSceneProfiles::Get().ListVersion() != m_SeenPreviewSceneVersion)
            m_RebuildDetails = true;
        if (m_RebuildDetailsHeader)
        {
            m_RebuildDetailsHeader = false;
            RebuildDetailsHeader();
        }
        const bool loaded = LoadMesh();
        if (loaded)
            FollowSharedSockets();
        if (loaded && m_RebuildOutline)
            RebuildOutline();
        if (loaded && m_RebuildDetails)
            RebuildDetails();

        const bool dirty = IsDirty();
        if (m_SaveButton)
            RefreshSaveButton(*m_SaveButton, dirty, m_Handle, "Writes the material slots and the skeleton's sockets to the asset registry");
        if (m_RevertButton && m_RevertButton->IsEnabled() != dirty)
            m_RevertButton->SetEnabled(dirty);
        if (loaded)
            UpdateAnimation();
        m_View.MorphWeights = m_MorphWeights;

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
        {
            assets->SetSkeletonSockets(m_Skeleton, m_Sockets);
            m_SeenSocketsVersion = SkeletonSocketsVersion(); // (this window's own change: nothing to follow)
        }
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
        if (m_DetailsTab == DetailsTab::MorphTargets)
        {
            RebuildMorphTargets();
            return;
        }
        if (m_DetailsTab == DetailsTab::PreviewScene)
        {
            m_SeenPreviewSceneVersion = PreviewSceneProfiles::Get().ListVersion();
            UILayer* sceneLayer = Application::Get().GetUILayer();
            BuildPreviewSceneSettings(m_Details, sceneLayer ? &sceneLayer->GetContext() : nullptr, m_ExpandedSections, Lower(m_Filter),
                                      [this]() { m_RebuildDetails = true; });
            return;
        }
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
    void MeshEditor::RebuildDetailsHeader()
    {
        if (!m_DetailsHeader)
            return;
        m_DetailsHeader->ClearChildren();
        // Details and, on a skeletal mesh, Morph Targets (Unreal's Details / Morph Target Previewer tab pair); the filter under them.
        auto tabRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
        tabRow->WidthMode = NoxUI::UISizeMode::Fill;
        tabRow->HeightMode = NoxUI::UISizeMode::Auto;
        auto addTab = [&](DetailsTab tab, const std::string& text, const char* icon, const char* tooltip)
        {
            Ref<OutlineTabButton> button(new OutlineTabButton(text, icon, m_DetailsTab == tab, [this, tab]()
            {
                if (m_DetailsTab == tab)
                    return;
                m_DetailsTab = tab;
                m_RebuildDetails = true;
                m_RebuildDetailsHeader = true; // (in Update: the tab clicked is inside the header)
            }));
            button->Tooltip = tooltip;
            tabRow->AddChild(button);
        };
        addTab(DetailsTab::Details, "Details", "lucide:sliders-horizontal", "The picked bone, socket, node, submesh or slot (the mesh when nothing is picked)");
        if (m_Type == AssetType::Mesh)
            addTab(DetailsTab::MorphTargets, m_MorphTargets.empty() ? std::string("Morph Targets") : std::format("Morph Targets ({})", m_MorphTargets.size()),
                   "lucide:smile", "Morph Targets: weights for the preview only (an entity's weights are set in its Mesh component)");
        addTab(DetailsTab::PreviewScene, "Preview Scene Settings", "lucide:sun",
               "Preview Scene Settings: the floor, light, environment and profile every asset window's preview shows (Unreal's tab of that name)");
        m_DetailsHeader->AddChild(tabRow);
        auto filter = NoxUI::MakeUI<NoxUI::UISearchBar>(m_DetailsTab == DetailsTab::MorphTargets ? "Search morph targets" : "Filter properties");
        filter->WidthMode = NoxUI::UISizeMode::Fill;
        filter->OnSearchChanged = [this](const std::string& text)
        {
            m_Filter = text;
            m_RebuildDetails = true;
        };
        m_Filter.clear();
        m_DetailsHeader->AddChild(filter);
    }

    void MeshEditor::RebuildMorphTargets()
    {
        m_Details->ClearChildren();
        UILayer* uiLayer = Application::Get().GetUILayer();
        NoxUI::UIContext* context = uiLayer ? &uiLayer->GetContext() : nullptr;
        DetailsSections sections(m_Details, context, m_ExpandedSections, "MeshMorph_", {});
        sections.Add({ "Morph Targets", true });
        InspectorCardBuilder rows = sections.Builder("Morph Targets");
        if (m_MorphTargets.empty())
        {
            rows.AddStatusNote("This mesh has no morph targets (blend shapes were not in its file).");
            sections.Finish();
            return;
        }
        rows.AddStatusNote("Preview only, not saved. Entities: Mesh component > Morph rows.");
        const std::string filter = Lower(m_Filter);
        int shown = 0;
        for (const auto& [name, defaultWeight] : m_MorphTargets)
        {
            if (!filter.empty() && Lower(name).find(filter) == std::string::npos)
                continue;
            rows.AddSlider(name, &m_MorphWeights[name], 0.0f, 1.0f, {}, std::format("Morph target {} (default {})", name, FormatNumber(defaultWeight, 2)));
            ++shown;
        }
        if (shown == 0)
            rows.AddStatusNote("No morph target matches the search.");
        auto reset = MakeBarButton("Button", "Reset Morphs to Defaults", "lucide:rotate-ccw", "Every weight back to the mesh's default", false, [this]()
        {
            for (const auto& [name, weight] : m_MorphTargets)
                m_MorphWeights[name] = weight;
            m_RebuildDetails = true; // (the sliders show the defaults)
        });
        rows.Body->AddChild(reset);
        sections.Finish();
    }

    void MeshEditor::BuildOverlayLines()
    {
        m_OverlayLines.clear();
        m_ColliderCount = 0;
        const MeshView mesh = ViewOf(m_Handle);
        if (!mesh)
            return;
        auto add = [this](const glm::vec3& a, const glm::vec3& b, bool collision) { m_OverlayLines.push_back({ a, b, collision }); };
        auto box = [&](const glm::mat4& frame, const glm::vec3& lo, const glm::vec3& hi, bool collision)
        {
            auto corner = [&](int bits) { return glm::vec3(frame * glm::vec4((bits & 1) ? hi.x : lo.x, (bits & 2) ? hi.y : lo.y, (bits & 4) ? hi.z : lo.z, 1.0f)); };
            for (int edge = 0; edge < 12; ++edge)
            {
                // The 12 edges: along x (bit 0), y (bit 1), z (bit 2) from the 4 corners without that bit.
                const int axis = edge / 4, rest = edge % 4;
                const int low = axis == 0 ? (rest << 1) : axis == 1 ? ((rest & 1) | ((rest & 2) << 1)) : rest;
                add(corner(low), corner(low | (1 << axis)), collision);
            }
        };
        // A circle of `radius` around `center` in the plane of axes u and v (frame space), as 32 segments.
        auto circle = [&](const glm::mat4& frame, const glm::vec3& center, const glm::vec3& u, const glm::vec3& v, float radius, bool collision,
                          float fromTurn = 0.0f, float toTurn = 1.0f)
        {
            constexpr int kSegments = 32;
            const int segments = std::max(2, static_cast<int>(kSegments * (toTurn - fromTurn)));
            glm::vec3 previous{ 0.0f };
            for (int i = 0; i <= segments; ++i)
            {
                const float angle = glm::two_pi<float>() * (fromTurn + (toTurn - fromTurn) * static_cast<float>(i) / static_cast<float>(segments));
                const glm::vec3 point = glm::vec3(frame * glm::vec4(center + radius * (std::cos(angle) * u + std::sin(angle) * v), 1.0f));
                if (i > 0)
                    add(previous, point, collision);
                previous = point;
            }
        };
        const glm::vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1);

        // Where the preview draws each node's geometry (AssetPreviewRenderer::Place, as a plain drag into the scene places it): a
        // skinned character as one mesh in its own space, any other model node by node at its world transform in the model's space.
        const std::vector<MeshNodeData>& nodes = mesh.Nodes();
        const std::vector<glm::mat4> world = ModelInstance::NodeWorldTransforms(nodes);
        bool skinned = false;
        if (mesh.Skeleton() != 0)
            if (const Skeleton* skeleton = AssetManager::FindLoadedAsset<Skeleton>(mesh.Skeleton()))
                skinned = !skeleton->Skins.empty();
        const bool hasLayoutNodes = std::any_of(nodes.begin(), nodes.end(), [](const MeshNodeData& node) { return node.Parent == MeshNodeData::FileLayoutParent; });

        // Bounds: the drawn geometry's box and the sphere around it (Unreal's Show > Bounds: box and sphere).
        glm::vec3 lowest(FLT_MAX), highest(-FLT_MAX);
        auto addSubmeshes = [&](const glm::mat4& frame, size_t first, size_t count)
        {
            const size_t last = std::min(mesh.SubmeshCount(), count == UINT32_MAX ? mesh.SubmeshCount() : first + count);
            for (size_t i = std::min(first, last); i < last; ++i)
            {
                const MeshHandle& submesh = mesh.Submesh(i);
                if (!submesh.hasBounds)
                    continue;
                for (int bits = 0; bits < 8; ++bits)
                {
                    const glm::vec3 corner((bits & 1) ? submesh.boundsMax.x : submesh.boundsMin.x, (bits & 2) ? submesh.boundsMax.y : submesh.boundsMin.y,
                                           (bits & 4) ? submesh.boundsMax.z : submesh.boundsMin.z);
                    const glm::vec3 placed = glm::vec3(frame * glm::vec4(corner, 1.0f));
                    lowest = glm::min(lowest, placed);
                    highest = glm::max(highest, placed);
                }
            }
        };
        bool drewNodes = false;
        if (!skinned)
        {
            for (size_t index = 0; index < nodes.size(); ++index)
            {
                const MeshNodeData& node = nodes[index];
                if (node.SubmeshCount == 0 || node.FirstSubmesh == UINT32_MAX || node.Parent == MeshNodeData::OutsideScene ||
                    (hasLayoutNodes && node.Parent == MeshNodeData::FileLayoutParent))
                    continue;
                addSubmeshes(world[index], node.FirstSubmesh, node.SubmeshCount);
                drewNodes = true;
            }
        }
        if (!drewNodes)
            addSubmeshes(glm::mat4(1.0f), 0, UINT32_MAX);
        if (lowest.x <= highest.x)
        {
            box(glm::mat4(1.0f), lowest, highest, false);
            const glm::vec3 center = (lowest + highest) * 0.5f;
            const float radius = glm::length(highest - lowest) * 0.5f;
            circle(glm::mat4(1.0f), center, X, Y, radius, false);
            circle(glm::mat4(1.0f), center, X, Z, radius, false);
            circle(glm::mat4(1.0f), center, Y, Z, radius, false);
        }

        // Collision: each node's collider (NodePhysics, what a placed model's node entity gets as its collider component) at its
        // node's world transform -- the frame the node entity has in the scene, and the one the preview draws the node's geometry in.
        for (int32_t index = 0; index < static_cast<int32_t>(nodes.size()); ++index)
        {
            const MeshNodeData& node = nodes[index];
            const NodePhysics& physics = node.Physics;
            if (physics.Shape == NodePhysics::ShapeType::None || node.Parent == MeshNodeData::OutsideScene ||
                (hasLayoutNodes && node.Parent == MeshNodeData::FileLayoutParent))
                continue;
            const glm::mat4& frame = world[static_cast<size_t>(index)];
            ++m_ColliderCount;
            const glm::vec3 size = physics.Size;
            switch (physics.Shape)
            {
            case NodePhysics::ShapeType::Box:
                box(frame, -size, size, true);
                break;
            case NodePhysics::ShapeType::Sphere:
                circle(frame, glm::vec3(0.0f), X, Y, size.x, true);
                circle(frame, glm::vec3(0.0f), X, Z, size.x, true);
                circle(frame, glm::vec3(0.0f), Y, Z, size.x, true);
                break;
            case NodePhysics::ShapeType::Capsule:
            case NodePhysics::ShapeType::Cylinder:
            {
                // Along y: top radius x, half height y, bottom radius z (0: the same as the top).
                const float top = size.x, bottom = size.z > 0.0f ? size.z : size.x, half = size.y;
                const glm::vec3 up(0.0f, half, 0.0f);
                circle(frame, up, X, Z, top, true);
                circle(frame, -up, X, Z, bottom, true);
                for (const glm::vec3& side : { X, -X, Z, -Z })
                    add(glm::vec3(frame * glm::vec4(up + side * top, 1.0f)), glm::vec3(frame * glm::vec4(-up + side * bottom, 1.0f)), true);
                if (physics.Shape == NodePhysics::ShapeType::Capsule)
                {
                    // The two half spheres: arcs over the top and under the bottom in both upright planes.
                    circle(frame, up, X, Y, top, true, 0.0f, 0.5f);
                    circle(frame, up, Z, Y, top, true, 0.0f, 0.5f);
                    circle(frame, -up, X, Y, bottom, true, 0.5f, 1.0f);
                    circle(frame, -up, Z, Y, bottom, true, 0.5f, 1.0f);
                }
                break;
            }
            case NodePhysics::ShapeType::Plane:
            {
                // Half sizes in x and z; 0 (unbounded): drawn as large as the mesh's bounds.
                const float reach = lowest.x <= highest.x ? glm::length(highest - lowest) : WorldUnits::FromMeters(1.0f);
                const float hx = size.x > 0.0f ? size.x : reach, hz = size.z > 0.0f ? size.z : reach;
                box(frame, glm::vec3(-hx, 0.0f, -hz), glm::vec3(hx, 0.0f, hz), true);
                break;
            }
            case NodePhysics::ShapeType::Mesh:
            {
                // The triangles (or with Convex the hull) physics builds, the same wireframe the scene's collision view draws.
                if (physics.ColliderSubmeshCount == 0)
                    break;
                MeshCollider3DComponent collider;
                collider.Mesh = m_Handle;
                collider.SubmeshIndex = physics.ColliderFirstSubmesh;
                collider.SubmeshCount = physics.ColliderSubmeshCount;
                collider.Convex = physics.Convex;
                const std::vector<glm::vec3>& segments = MeshColliderWireframe(collider, physics.Convex);
                for (size_t i = 0; i + 1 < segments.size(); i += 2)
                    add(glm::vec3(frame * glm::vec4(segments[i], 1.0f)), glm::vec3(frame * glm::vec4(segments[i + 1], 1.0f)), true);
                break;
            }
            default:
                break;
            }
        }
    }

    void MeshEditor::SetPreviewClip(AssetHandle clip)
    {
        m_PreviewClip = clip;
        m_ClipTime = 0.0f;
        m_ClipLength = 0.0f;
        m_Playing = clip != 0; // (picking a clip plays it, as Unreal's preview animation)
        m_LastTick = 0;
        if (clip == 0)
            m_PosedJoints.clear();
        RefreshAnimationBar();
    }

    void MeshEditor::ShowClipMenu()
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx || !m_ClipButton)
            return;
        std::vector<NoxUI::UIMenuItem> items;
        items.push_back({ "Reference Pose", "", [this]() { SetPreviewClip(0); }, false, true, m_PreviewClip == 0, false,
                          "The bind pose (no animation)" });
        if (!m_Animations.empty())
            items.push_back({ "", "", {}, true });
        for (AssetHandle clip : m_Animations)
            items.push_back({ AssetLabel(clip), "", [this, clip]() { SetPreviewClip(clip); }, false, true, m_PreviewClip == clip });
        if (m_Animations.empty())
        {
            NoxUI::UIMenuItem none{ "No clips were imported with this mesh" };
            none.IsInfo = true;
            items.push_back(std::move(none));
        }
        NoxUI::UIMenuPopup::ShowPopupMenu(*ctx, m_ClipButton->GetBounds(), std::move(items));
    }

    void MeshEditor::ShowRateMenu()
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx || !m_RateButton)
            return;
        std::vector<NoxUI::UIMenuItem> items;
        for (float rate : { 0.1f, 0.25f, 0.5f, 1.0f, 1.5f, 2.0f })
            items.push_back({ FormatNumber(rate, 2) + "×", "", [this, rate]() { m_PlayRate = rate; RefreshAnimationBar(); }, false, true,
                              std::abs(m_PlayRate - rate) < 1e-3f });
        NoxUI::UIMenuPopup::ShowPopupMenu(*ctx, m_RateButton->GetBounds(), std::move(items));
    }

    void MeshEditor::UpdateAnimation()
    {
        // The clip's pose at its time, skinned as an Animator without joint entities does (the Animation Clip window's preview).
        m_View.Bones.clear();
        if (m_PreviewClip == 0 || m_Skeleton == 0)
            return;
        const Skeleton* skeleton = AssetManager::FindLoadedAsset<Skeleton>(m_Skeleton);
        const AnimationSequence* clip = AssetManager::RequestAsset(m_PreviewClip) == AssetState::Ready
            ? AssetManager::FindLoadedAsset<AnimationSequence>(m_PreviewClip) : nullptr;
        if (!skeleton || !clip || skeleton->AllNodes.empty())
            return;
        if (m_ClipLength != clip->Duration)
        {
            m_ClipLength = clip->Duration;
            RefreshAnimationBar();
        }

        const uint64_t now = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        const float dt = m_LastTick == 0 ? 0.0f
            : std::min(std::chrono::duration<float>(std::chrono::steady_clock::duration(static_cast<std::chrono::steady_clock::rep>(now - m_LastTick))).count(), 0.1f);
        m_LastTick = now;
        const float length = std::max(m_ClipLength, 1e-3f);
        if (m_Playing && !(m_Scrubber && m_Scrubber->IsInteracting()))
        {
            m_ClipTime += dt * m_PlayRate;
            if (m_ClipTime > length)
            {
                if (m_Looping)
                    m_ClipTime = std::fmod(m_ClipTime, length);
                else
                {
                    m_ClipTime = length;
                    m_Playing = false;
                }
            }
            RefreshAnimationBar();
        }

        AnimPose pose;
        SampleClipPose(*clip, m_ClipTime, *skeleton, pose);
        std::vector<glm::mat4> globals;
        ApplyPoseToSkeleton(pose, *skeleton, m_View.Bones, &globals);
        // The bones over the picture follow: each joint's model-space matrix (global = skinning * bind pose).
        m_PosedJoints.resize(m_Joints.size());
        for (size_t i = 0; i < m_Joints.size(); ++i)
        {
            const int32_t node = m_Joints[i].Node;
            m_PosedJoints[i] = node >= 0 && node < static_cast<int32_t>(globals.size()) ? globals[node] : m_Joints[i].BindPose;
        }
    }

    void MeshEditor::RefreshAnimationBar()
    {
        if (!m_ClipButton)
            return;
        const bool hasClip = m_PreviewClip != 0;
        const std::string clipName = hasClip ? AssetLabel(m_PreviewClip) : std::string("Reference Pose");
        if (m_ClipButton->GetText() != clipName)
            m_ClipButton->SetText(clipName);
        m_PlayButton->Icon = m_Playing ? "lucide:pause" : "lucide:play";
        m_PlayButton->Tooltip = !hasClip ? "Pick a clip to play (the menu at the left)" : m_Playing ? "Pause" : "Play";
        m_PlayButton->SetEnabled(hasClip);
        m_LoopButton->StyleVariant = m_Looping ? "on" : "";
        const std::string rate = FormatNumber(m_PlayRate, 2) + "×";
        if (m_RateButton->GetText() != rate)
            m_RateButton->SetText(rate);
        m_Scrubber->Max = std::max(m_ClipLength, 1e-3f);
        if (!m_Scrubber->IsInteracting())
            m_Scrubber->Value = std::clamp(m_ClipTime, 0.0f, m_Scrubber->Max);
        m_Scrubber->SetEnabled(hasClip);
        const std::string time = hasClip ? std::format("{:.2f} / {:.2f} s", m_ClipTime, m_ClipLength) : std::string("Bind pose");
        if (m_TimeLabel->Text != time)
            m_TimeLabel->Text = time;
    }
}
