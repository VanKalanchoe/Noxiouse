#pragma once

#include "EditorUIState.h"
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "NoxCore/Core/Ref.h"
#include "NoxCore/Core/UUID.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include <NoxUI/Core/UIElement.h>

namespace NoxUI
{
        class UIButton;
        class UILabel;
        class UIScrollView;
        class UISearchBar;
        class UIStackBox;
        class UITextInput;
        class UIToggleSwitch;
    }

namespace Nox
{
    class EditorSelection;


    // Native Nox::UI entity properties / component inspector for NoxEditor.
    class InspectorPanel
    {
    public:
        InspectorPanel();
        ~InspectorPanel();

        const Ref<NoxUI::UIElement>& BuildUI();
        const Ref<NoxUI::UIElement>& GetRoot() const { return m_Root; }

        void SetContext(const Ref<Scene>& context);
        // The editor's selection: the inspector shows its primary (and applies transform deltas to the rest).
        void SetSelection(const EditorSelection* selection) { m_SelectionSource = selection; m_SeenSelectionVersion = 0; }
        void Update();
        void MarkDirty() { m_Dirty = true; }

        void SetSceneMutatedCallback(std::function<void()> cb) { m_OnSceneMutated = std::move(cb); }
        void SetTagChangedCallback(std::function<void()> cb) { m_OnTagChanged = std::move(cb); }
        void SetSelectEntityCallback(std::function<void(Entity)> cb) { m_OnSelectEntity = std::move(cb); }
        void SetRendererSettingsCallback(std::function<void()> cb) { m_OpenRendererSettings = std::move(cb); }
        void SetOpenAssetCallback(std::function<void(AssetHandle)> cb) { m_OnOpenAsset = std::move(cb); }
        // The Voxel World card's Brush Tool box was ticked or cleared (the editor turns the Measure Tool off and syncs the toolbar).
        void SetVoxelBrushToggledCallback(std::function<void()> cb) { m_OnVoxelBrushToggled = std::move(cb); }

    private:
        uint64_t ComputeEntitySignature() const;
        void RebuildContent();
        void SyncLiveFields();
        void ShowAddComponentMenu(const NoxUI::UIRect& triggerBounds);
        void NotifyMutated(bool markDirty = false);
        void FollowSelection();

        Ref<Scene> m_Context;
        Ref<Scene> m_ReviewScene;
        Ref<Scene> m_ReturnScene;
        UUID m_ReviewId = 0;
        void ToggleComponentReview();
        const EditorSelection* m_SelectionSource = nullptr;
        uint64_t m_SeenSelectionVersion = 0;
        Entity m_Primary;                 // (resolved from the selection at its last change)
        std::vector<Entity> m_Selection;
        UUID m_LastEntityID = 0;
        size_t m_LastSelectionCount = 0;
        uint64_t m_LastSignature = 0;
        WorldUnits::DisplayUnit m_LastDisplayUnit = WorldUnits::DisplayUnit::Auto;
        std::string m_Filter, m_Isolate;
        std::vector<std::string> m_Components;
        EditorSectionState m_Options{ "InspectorOptions" };
        EditorSectionState m_Favorites{ "InspectorFavorites" };
        bool m_Pinned = false, m_ModifiedOnly = false, m_FavoritesOnly = false;
        int m_OverridePage = 0;
        std::string m_ClipboardType;
        std::unordered_map<std::string, std::string> m_Clipboard;
        Ref<NoxUI::UIStackBox> m_TabActions;
        Ref<NoxUI::UIScrollView> m_Navigator;
        Ref<NoxUI::UIButton> m_Pin, m_Star, m_Changed, m_Jump, m_Mode, m_Advanced;
        void ShowOptions();
        void ShowJump();
        void InspectComponent(std::string title);
        void SyncHeader();

        std::function<void()> m_OpenRendererSettings;
        enum class ShadowMode { Off, Maps, Rays };
        ShadowMode m_SunMode = ShadowMode::Rays, m_LocalMode = ShadowMode::Rays;
        bool m_Dirty = true;
        size_t m_MaterialPart = 0;
        AssetHandle m_CopiedMaterial = 0;
        bool m_AllAnimClips = false;
        UUID m_PendingSplit = 0;

        Ref<NoxUI::UIElement> m_Root;
        Ref<NoxUI::UIStackBox> m_HeaderBox;
        Ref<NoxUI::UIToggleSwitch> m_ActiveSwitch;
        Ref<NoxUI::UITextInput> m_NameInput;
        Ref<NoxUI::UILabel> m_SubheaderLabel;
        Ref<NoxUI::UILabel> m_SelectionBadge;
        Ref<NoxUI::UISearchBar> m_FilterBar;
        Ref<NoxUI::UIScrollView> m_ScrollView;
        // The components' sections, one under the other with a line between (theme class InspectorSections), in m_ScrollView.
        Ref<NoxUI::UIStackBox> m_Sections;
        Ref<NoxUI::UIStackBox> m_EmptyState;

        EditorSectionState m_ExpandedCards{ "Inspector" }; // component cards by title (saved per project)

        std::function<void()> m_OnSceneMutated;
        std::function<void()> m_OnTagChanged;
        std::function<void(Entity)> m_OnSelectEntity;
        std::function<void(AssetHandle)> m_OnOpenAsset;
        std::function<void()> m_OnVoxelBrushToggled;
    };
}
