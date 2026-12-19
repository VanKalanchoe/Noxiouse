#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "NoxCore/Asset/AssetMetadata.h"
#include "NoxCore/Core/Ref.h"
#include "Panels/AssetEditor.h"
#include "Panels/AssetPreviewRenderer.h"
#include "Panels/AssetWindowLayout.h"
#include "Panels/PreviewScene.h"
#include <memory>

namespace NoxUI
{
    class UIButton;
    class UIDragScalar;
    class UILabel;
    class UISegmentedControl;
    class UISlider;
    class UIStackBox;
    class UITreeView;
}

namespace Nox
{
    class Scene;

    // A mesh or a static mesh in its own window (sheet docs/ui-concepts/mesh-b.png, the user's pick): Unreal's Skeletal Mesh Editor
    // layout (dev.epicgames.com "Skeletal Mesh Editor": Skeleton Tree | Viewport | Details) and Godot's Advanced Import Settings
    // (trees | 3D preview | inspector). Left, what the mesh is made of in tabs -- Skeleton (bones and their sockets; skeletal meshes),
    // Nodes (the model's nodes and their submeshes), Materials (its material slots); in the middle the live preview with its own view
    // modes and its own cluster LOD settings (Renderer::SetExtraViewLod: they leave the scene's viewports alone), the bones drawn over
    // it, the animation bar under it (a clip posing the preview); right, the Details of what is picked and the Morph Targets tab
    // (weights for the preview, Unreal's Morph Target Previewer). Each is a docked panel (U12, sheet u12-3-mesh-docked.png;
    // AssetWindowLayout): Outline, Viewport, Details, Morph Targets (skeletal meshes), Preview Scene Settings. Material slots and sockets are the asset's (AssetMetadata::
    // MaterialSlots / Sockets): a change applies at once, to the preview and to every entity drawing the mesh, and is unsaved until
    // Save (Unreal's dirty package: EditorAssetManager::HoldSavedEdits keeps the registry file as it was; Revert puts it back).
    class MeshEditor final : public AssetEditor
    {
    public:
        struct Hooks
        {
            std::function<Ref<Scene>()> ActiveScene; // told to register the mesh's entities again when a slot changes
        };

        MeshEditor(AssetHandle mesh, Hooks hooks);
        ~MeshEditor() override;

        AssetHandle GetHandle() const override { return m_Handle; }
        const std::string& GetName() const override { return m_Name; }
        const char* GetKind() const override { return "mesh"; }
        std::string GetWindowTitle() const override;
        NoxUI::UIVec2 GetDefaultSize() const override { return { 1280.0f, 760.0f }; }

        Ref<NoxUI::UIElement> BuildUI() override;
        void Update() override;
        bool IsDirty() const override;
        void Save() override;
        bool RevertToDisk() override;

        // What is picked in the outline (and shown in Details), and what the preview draws over the picture.
        enum class PickKind : uint8_t { Asset, Node, Submesh, Slot, Bone, Socket };
        struct Pick
        {
            PickKind Kind = PickKind::Asset;
            int32_t Index = -1; // node / submesh / slot / skeleton node / socket index
        };
        // A skeleton node's bind pose in the mesh's space (the inverse of its inverse bind matrix), for the bones over the preview.
        struct Joint
        {
            int32_t Node = -1;
            std::string Name; // the skeleton node's (sockets name their bone)
            int32_t Parent = -1; // the nearest joint above it (an index into the joints), -1: none
            glm::mat4 BindPose{ 1.0f };
        };
        // A line the preview draws over the picture (the Bounds and Collision overlays), in the mesh's space.
        struct OverlayLine
        {
            glm::vec3 From{ 0.0f };
            glm::vec3 To{ 0.0f };
            bool Collision = false; // false: bounds
        };
        // A material slot (one per material the mesh was imported with, as Unreal lists them): its submeshes.
        struct Slot
        {
            AssetHandle Imported = 0;
            std::string Name;
            std::vector<uint32_t> Submeshes;
        };

    private:
        enum class OutlineTab : uint8_t { Skeleton, Nodes, Materials };

        bool LoadMesh();            // the mesh (and its skeleton) loaded: the slots, joints and sockets read; false while loading
        void RebuildOutline();
        void RebuildDetails();
        void SetTab(OutlineTab tab);
        void RebuildOutlineHeader(); // the outline's tabs and its search row (the search names what the tab lists)
        void SetPick(const Pick& pick);
        void RefreshViewButtons();
        void ShowViewModeMenu();     // "Lit" menu: Lit / Unlit / Cluster LOD Level, Wireframe
        void ShowLodMenu();          // "LOD Auto" menu: LOD Auto / LOD 0 (Full Detail), LOD Error
        void UpdateStats();          // the text at the preview's top left (Unreal's viewport stats)
        void ApplySlot(const Slot& slot, AssetHandle material);
        void ApplySubmeshMaterial(uint32_t submesh, AssetHandle material);
        void CommitSockets();       // the working copy into the skeleton's registry entry
        std::string UniqueSocketName(const std::string& base) const;
        void AddSocket(const std::string& bone);
        AssetHandle SlotMaterial(uint32_t submesh) const; // what the asset's slots say for it now (0: the imported one)
        void HoldEdits();            // the registry keeps the saved slots / sockets until Save (EditorAssetManager::HoldSavedEdits), once per asset
        void ReleaseEdits();         // this window's holds end (closing; another Mesh window of the same skeleton keeps its own)
        void FollowSharedSockets();  // another Mesh window changed, saved or reverted the shared skeleton's sockets: show them
        void RebuildMorphTargets();  // the Morph Targets panel's rows
        void BuildOverlayLines();    // the Bounds box and sphere, the nodes' colliders
        void SetPreviewClip(AssetHandle clip); // 0: Reference Pose
        void ShowClipMenu();
        void ShowRateMenu();
        void UpdateAnimation();      // advances the clip and poses the preview (every frame)
        void RefreshAnimationBar();

        AssetHandle m_Handle = 0;
        std::string m_Name;
        AssetType m_Type = AssetType::None;
        Hooks m_Hooks;
        bool m_Loaded = false;
        AssetHandle m_Skeleton = 0;
        std::vector<AssetHandle> m_Animations;
        std::vector<Slot> m_Slots;
        std::vector<Joint> m_Joints;
        std::vector<SkeletonSocket> m_Sockets; // the skeleton's (working copy, written to its registry entry on every change)
        uint32_t m_SeenSocketsVersion = 0;      // SkeletonSocketsVersion() when m_Sockets last matched the registry
        AssetHandle m_HeldMesh = 0, m_HeldSkeleton = 0; // what this window holds (EditorAssetManager::HoldSavedEdits)

        OutlineTab m_Tab = OutlineTab::Nodes;
        Pick m_Pick;
        std::string m_Search; // lower case
        std::unordered_map<std::string, bool> m_ExpandedSections;
        std::unordered_map<uint64_t, bool> m_Collapsed; // tree rows opened / closed by the user (true: closed)
        bool m_ExpandByDefault = true; // rows the user has not touched (Collapse All: closed)
        std::string m_Filter; // the Details' filter
        bool m_RebuildOutline = true;
        bool m_RebuildDetails = true;
        bool m_RebuildHeader = false;

        LivePreviewOptions m_View;
        bool m_ShowBones = true;
        bool m_ShowBounds = false;
        bool m_ShowCollision = false;
        std::vector<OverlayLine> m_OverlayLines;
        uint32_t m_ColliderCount = 0; // nodes with a collider (the Collision button's tooltip)
        // The animation bar: the clip posing the preview (0: Reference Pose), its time, play / loop / rate; the joints as posed
        // (model space, one per m_Joints entry; empty: the bind pose) for the bones over the picture.
        AssetHandle m_PreviewClip = 0;
        float m_ClipTime = 0.0f;
        float m_ClipLength = 0.0f;
        float m_PlayRate = 1.0f;
        bool m_Playing = false;
        bool m_Looping = true;
        uint64_t m_LastTick = 0;
        std::vector<glm::mat4> m_PosedJoints;
        // The Morph Targets tab: the preview's weights by target (starting at the targets' defaults).
        std::vector<std::pair<std::string, float>> m_MorphTargets;
        std::map<std::string, float> m_MorphWeights;
        std::string m_MorphFilter; // the Morph Targets panel's search (lower case)
        bool m_RebuildMorph = true;
        PreviewSceneSettingsWindow m_PreviewScene; // the Preview Scene Settings panel
        std::unique_ptr<AssetWindowLayout> m_Layout; // (StaticMeshEditor / SkeletalMeshEditor: their panels differ)
        glm::vec3 m_SocketRotationDegrees{ 0.0f }; // the picked socket's rotation as the Details field shows it

        Ref<NoxUI::UIStackBox> m_OutlineHeader;
        Ref<NoxUI::UITreeView> m_Tree;
        Ref<NoxUI::UIStackBox> m_Details;
        Ref<NoxUI::UIElement> m_Preview;
        Ref<NoxUI::UIButton> m_ViewModeButton;
        Ref<NoxUI::UIButton> m_LodButton;
        Ref<NoxUI::UIButton> m_BonesButton;
        Ref<NoxUI::UIButton> m_LightsButton;
        Ref<NoxUI::UIElement> m_Stats;
        Ref<NoxUI::UIButton> m_AnimationButton;
        Ref<NoxUI::UIButton> m_SaveButton;
        Ref<NoxUI::UIButton> m_RevertButton;
        Ref<NoxUI::UIButton> m_BoundsButton;
        Ref<NoxUI::UIButton> m_CollisionButton;
        Ref<NoxUI::UIStackBox> m_MorphBody;
        Ref<NoxUI::UIElement> m_AnimationBar;
        Ref<NoxUI::UIButton> m_ClipButton;
        Ref<NoxUI::UIButton> m_PlayButton;
        Ref<NoxUI::UIButton> m_LoopButton;
        Ref<NoxUI::UIButton> m_RateButton;
        Ref<NoxUI::UISlider> m_Scrubber;
        Ref<NoxUI::UILabel> m_TimeLabel;
        bool m_Scrubbing = false;
    };
}
