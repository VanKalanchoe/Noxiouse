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
#include <NoxUI/Widgets/UISegmentedControl.h>
#include <NoxUI/Widgets/UITreeView.h>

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

        std::string FormatLength(float worldUnits)
        {
            return std::format("{:.3g} m", WorldUnits::ToMeters(worldUnits));
        }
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

        // Left: the outline -- its tabs, a search field, the tree.
        auto outline = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        outline->StyleClass = "InspectorRoot";
        outline->StyleClasses = { "MeshOutline" };
        outline->PaddingFromStyle = true;
        outline->WidthMode = NoxUI::UISizeMode::Auto;
        outline->HeightMode = NoxUI::UISizeMode::Fill;
        std::vector<std::string> tabs = { "Nodes", "Materials" };
        if (m_Type == AssetType::Mesh)
            tabs.insert(tabs.begin(), "Skeleton");
        m_Tabs = Ref<NoxUI::UISegmentedControl>(new NoxUI::UISegmentedControl(tabs, 0, [this](int index)
        {
            const int offset = m_Type == AssetType::Mesh ? 0 : 1;
            SetTab(static_cast<OutlineTab>(index + offset));
        }));
        m_Tabs->WidthMode = NoxUI::UISizeMode::Fill;
        auto search = NoxUI::MakeUI<NoxUI::UISearchBar>("Search");
        search->WidthMode = NoxUI::UISizeMode::Fill;
        search->OnSearchChanged = [this](const std::string& text)
        {
            m_Search = Lower(text);
            m_RebuildOutline = true;
        };
        Ref<NoxUI::UIElement> tabsRef = m_Tabs;
        Ref<NoxUI::UIElement> searchRef = search;
        auto header = NoxUI::VStack(6.0f, { tabsRef, searchRef }).FillWidth().Get();
        header->StyleClass = "InspectorHeader";
        header->PaddingFromStyle = true;
        header->HeightMode = NoxUI::UISizeMode::Auto;
        outline->AddChild(header);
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

        // Middle: the preview with its bars -- view modes, Skeleton, the LOD settings (left); Preview Lights, Reset View (right); the
        // distance and LOD Error at the bottom.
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

        m_LitButton = MakeBarButton("ViewportBarButton", "Lit", "lucide:lightbulb", "Lit: the mesh as it is lit", true, [this]()
        {
            m_View.Unlit = false;
            m_View.ClusterLod = false;
            RefreshViewButtons();
        });
        m_UnlitButton = MakeBarButton("ViewportBarButton", "Unlit", "lucide:lightbulb-off", "Unlit: base colours without lighting", true, [this]()
        {
            m_View.Unlit = true;
            m_View.ClusterLod = false;
            RefreshViewButtons();
        });
        m_LodColorsButton = MakeBarButton("ViewportBarButton", "Cluster LOD Level", "lucide:layers",
            "Cluster LOD Level: each cluster in the colour of its level -- green the original triangles, then yellow, orange, red, "
            "magenta, blue as they get simpler", true, [this]()
        {
            m_View.ClusterLod = true;
            m_View.Unlit = false;
            RefreshViewButtons();
        });
        m_WireButton = MakeBarButton("ViewportBarButton", "Wireframe", "lucide:grid-3x3", "Wireframe: the triangles' edges over the image", true, [this]()
        {
            m_View.Wireframe = !m_View.Wireframe;
            RefreshViewButtons();
        });
        m_BonesButton = MakeBarButton("ViewportBarButton", "Skeleton", "lucide:bone", "Skeleton: the bones and sockets over the preview", true, [this]()
        {
            m_ShowBones = !m_ShowBones;
            RefreshViewButtons();
        });
        m_BonesButton->Visible = m_Type == AssetType::Mesh;
        m_FullDetailButton = MakeBarButton("ViewportBarButton", "Full Detail", "lucide:gem",
            "Full Detail: only the original triangles, however far away (to compare with the simplified clusters)", true, [this]()
        {
            m_View.Lod.FullDetail = !m_View.Lod.FullDetail;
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
        bars->VAlign = NoxUI::UIAlignment::Start;
        bars->AddChild(MakeBarGroup("ViewportBar", { m_LitButton, m_UnlitButton, m_LodColorsButton }));
        bars->AddChild(MakeBarGroup("ViewportBar", { m_WireButton, m_BonesButton, m_FullDetailButton }));
        bars->AddChild(MakeFiller());
        bars->AddChild(MakeBarGroup("ViewportBar", { m_LightsButton, reset }));
        stage->AddChild(bars);

        // Bottom: how far the camera is, and the preview's own LOD Error (px) -- the Render Graph window's setting, for this preview.
        m_Distance = NoxUI::Label("").Get();
        m_Distance->StyleClass = "ViewportBarText";
        m_Distance->Tooltip = "The camera's distance to the mesh's centre (mouse wheel: closer / further)";
        m_LodError = Ref<NoxUI::UIDragScalar>(new NoxUI::UIDragScalar(m_View.Lod.ErrorPixels, 0.02f, [this](float value)
        {
            m_View.Lod.ErrorPixels = value;
        }));
        m_LodError->Min = 0.0f;
        m_LodError->Max = 8.0f;
        m_LodError->Format = "{:.2f}";
        m_LodError->Suffix = "px";
        m_LodError->Tooltip = "LOD Error (px): how far a simplified cluster may be from the original, in pixels of this preview (as the Render "
                              "Graph window's LOD Error (px), for this preview only). Higher: simpler sooner.";
        m_LodError->WidthMode = NoxUI::UISizeMode::Fixed;
        m_LodError->MinSize = { 150.0f, 0.0f };
        m_LodError->MaxSize = { 150.0f, 1e6f };
        auto lodLabel = NoxUI::Label("LOD Error").Get();
        lodLabel->StyleClass = "ViewportBarText";
        lodLabel->Tooltip = m_LodError->Tooltip;
        Ref<NoxUI::UIElement> distanceRef = m_Distance;
        Ref<NoxUI::UIElement> lodLabelRef = lodLabel;
        Ref<NoxUI::UIElement> lodRef = m_LodError;
        auto bottom = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
        bottom->StyleClass = "ViewportBarRow";
        bottom->PaddingFromStyle = true;
        bottom->WidthMode = NoxUI::UISizeMode::Fill;
        bottom->HeightMode = NoxUI::UISizeMode::Auto;
        bottom->VAlign = NoxUI::UIAlignment::End;
        bottom->AddChild(MakeBarGroup("ViewportBar", { distanceRef, lodLabelRef, lodRef }));
        stage->AddChild(bottom);
        body->AddChild(stage);
        RefreshViewButtons();

        // Right: Details of the picked part (DetailsSections), with a filter.
        auto details = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        details->StyleClass = "InspectorRoot";
        details->StyleClasses = { "MaterialDetails" };
        details->PaddingFromStyle = true;
        details->WidthMode = NoxUI::UISizeMode::Auto;
        details->HeightMode = NoxUI::UISizeMode::Fill;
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
        auto on = [](const Ref<NoxUI::UIButton>& button, bool state)
        {
            if (button)
                button->StyleVariant = state ? "on" : "";
        };
        on(m_LitButton, !m_View.Unlit && !m_View.ClusterLod);
        on(m_UnlitButton, m_View.Unlit);
        on(m_LodColorsButton, m_View.ClusterLod);
        on(m_WireButton, m_View.Wireframe);
        on(m_BonesButton, m_ShowBones);
        on(m_FullDetailButton, m_View.Lod.FullDetail);
        on(m_LightsButton, !m_View.Lighting.SceneLights);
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
        LivePreviewCamera camera;
        if (m_Distance && AssetPreviewRenderer::Get().GetLivePreviewCamera(m_Handle, camera))
        {
            const std::string text = "Distance " + FormatLength(camera.Distance);
            if (m_Distance->Text != text)
                m_Distance->Text = text;
        }
        if (m_LodError && !m_LodError->IsInteracting())
            m_LodError->Value = m_View.Lod.ErrorPixels;
    }

    void MeshEditor::SetTab(OutlineTab tab)
    {
        m_Tab = tab;
        m_RebuildOutline = true;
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
        auto expanded = [this](uint64_t id) { const auto found = m_Collapsed.find(id); return found == m_Collapsed.end() || !found->second; };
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
        DetailsSections sections(m_Details, context, m_ExpandedSections, "MeshSection_", {});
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
            rows.AddReadonly("Submeshes", std::to_string(mesh.SubmeshCount()));
            rows.AddReadonly("Material Slots", std::to_string(m_Slots.size()));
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
            rows.AddReadonly("Morph Targets", std::to_string(GetMeshMorphTargets(m_Handle).size()));
            rows.AddReadonly("Streams Geometry", streamed ? "Yes (pages load as the camera needs them)" : "No");
            rows.AddReadonly("Level of Detail", "Built on import (cluster LODs): see Cluster LOD Level in the preview");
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
            rows.AddReadonly("Translation", std::format("{:.3g}, {:.3g}, {:.3g}", node.Translation.x, node.Translation.y, node.Translation.z));
            rows.AddReadonly("Rotation", std::format("{:.3g}, {:.3g}, {:.3g} deg", rotation.x, rotation.y, rotation.z));
            rows.AddReadonly("Scale", std::format("{:.3g}, {:.3g}, {:.3g}", node.Scale.x, node.Scale.y, node.Scale.z));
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
            rows.AddReadonly("Rest Translation", std::format("{:.3g}, {:.3g}, {:.3g}", translation.x, translation.y, translation.z));
            rows.AddReadonly("Rest Rotation", std::format("{:.3g}, {:.3g}, {:.3g} deg", rotation.x, rotation.y, rotation.z));
            rows.AddReadonly("Rest Scale", std::format("{:.3g}, {:.3g}, {:.3g}", scale.x, scale.y, scale.z));
            InspectorCardBuilder sockets = sections.Builder("Sockets");
            int count = 0;
            for (const SkeletonSocket& socket : m_Sockets)
            {
                if (socket.Bone == node->Name)
                {
                    sockets.AddReadonly("Socket", socket.Name);
                    ++count;
                }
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
            rows.AddVec3("Rotation (deg)", &m_SocketRotationDegrees, 0.5f, [this, index]()
            {
                m_Sockets[index].RotationOffset = glm::radians(m_SocketRotationDegrees);
                CommitSockets();
            }, "The socket's turn in the bone's space");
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
