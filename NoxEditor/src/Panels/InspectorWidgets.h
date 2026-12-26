#pragma once
#include <NoxUI/Widgets/UIMenu.h>

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Core/Ref.h"
#include "NoxCore/Renderer/DataTypes.h"
#include <NoxUI/Core/UIElement.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIToggleSwitch.h>

namespace NoxUI
{
        class UIContext;
        class UIDragScalar;
        class UIPickerField;
        class UIScrollView;
        class UIStackBox;
    }

namespace Nox
{

    struct LengthUnitInfo
    {
        float Factor = 1.0f;
        const char* Suffix = "m";
        bool Meters = true;
    };

    LengthUnitInfo GetLengthUnitInfo(float representativeWorldValue);
    bool ScriptUnitFactor(const std::string& unit, float& worldUnitsPerDisplayUnit);
    std::string AssetDisplayName(AssetHandle handle, const char* emptyText = "None");
    std::string ToLowerStr(std::string s);

    struct AssetPickerOption
    {
        std::string Label;
        std::string Detail;
        AssetHandle Handle = 0;
    };

    std::vector<AssetPickerOption> CollectAssetPickerOptions(const std::vector<AssetType>& acceptedTypes);

    // Opens a fast, searchable, viewport-clamped asset picker popup anchored to triggerBounds.
    void ShowSearchableAssetPicker(
        NoxUI::UIContext& context,
        const NoxUI::UIRect& triggerBounds,
        const std::string& emptyLabel,
        AssetHandle currentHandle,
        std::vector<AssetPickerOption> options,
        std::function<void(AssetHandle)> onPick,
        bool alignRight = false);


    struct InspectorCardResult
    {
        Ref<NoxUI::UIStackBox> Card;
        Ref<NoxUI::UIStackBox> Body;
    };

    // A component card (UI::UICollapsibleCard, sheet u9c-2-inspector.png): the chevron, the component's icon (ComponentCardIcon
    // of the title), the title and the "..." menu (Reset Component / Remove Component).
    InspectorCardResult CreateCollapsibleCard(
        const std::string& title,
        bool expanded,
        std::function<void(bool)> onExpandChanged,
        bool removable,
        std::function<void()> onReset,
        std::function<void()> onRemove,
        std::function<std::vector<NoxUI::UIMenuItem>()> extra = {});

    // The Lucide icon of a component card, by its title (the component's display name; the Scene Hierarchy shows the same icons
    // in front of entities): "lucide:puzzle" for one without its own.
    const char* ComponentCardIcon(std::string_view title);
    // The Lucide icon of an asset type (on an asset field's tile).
    const char* AssetTypeIcon(AssetType type);
    // An asset field as Unreal's details panel has it: the asset's picture at the left (theme class Thumbnail, 64 px; a double
    // click opens the asset), at the right the picker (its name; a click opens the searchable list, whose "None" row clears it)
    // and a row of small buttons (class .AssetFieldButton): Use Selected (the asset selected in the Content Drawer), Find in
    // Content Drawer, then the caller's own (Edit, ...). An asset dragged from the Content Drawer onto it is taken when it is
    // one of Types (the field lights up only then).
    struct AssetFieldDesc
    {
        AssetHandle Current = 0;               // what the field shows (the picture, the name, Find)
        std::vector<AssetType> Types;          // what it accepts (the list, drops, Use Selected); the first names its icon
        std::string Name;                      // the name shown; empty: the asset's name
        std::string Placeholder = "None";      // shown when Current is 0
        bool AssignmentRow = false;
        bool Compact = false;
        bool Overridden = false;
        std::function<std::vector<NoxUI::UIMenuItem>()> ExtraActions;
        std::string EmptyText = "None";        // the list's first row (picks 0)
        std::string Tooltip;
        std::function<void(AssetHandle)> OnAssign;              // a pick, a drop, Use Selected (0: cleared)
        std::function<void(const NoxUI::UIRect&)> OnOpen;      // a list of its own instead of the default one
        std::vector<Ref<NoxUI::UIElement>> Buttons;             // more small buttons after Find (MakeAssetFieldButton)
    };
    Ref<NoxUI::UIElement> CreateAssetField(AssetFieldDesc desc);
    // A small icon button for an asset field's button row (class .AssetFieldButton).
    Ref<NoxUI::UIElement> MakeAssetFieldButton(const char* icon, const std::string& tooltip, std::function<void()> onClick);

    // What asset fields reach outside the Inspector (EditorLayer sets them): the Content Drawer's selected asset, showing an
    // asset in it, opening an asset's editor.
    struct AssetFieldHooks
    {
        std::function<AssetHandle()> SelectedAsset;
        std::function<void(AssetHandle)> Reveal;
        std::function<void(AssetHandle)> Open;
    };
    void SetAssetFieldHooks(AssetFieldHooks hooks);
    // The asset shown and selected in the Content Drawer (the asset fields' Find in Content Drawer; the Material window's toolbar).
    void RevealInContentDrawer(AssetHandle handle);

    // The small chevron that opens what is under a row (a material's properties under its slot): it flips its own state and
    // calls onToggle(expanded) -- the caller shows or hides the section, no rebuild of the panel. The three dots open a row's
    // menu (onOpen gets the button's bounds, to anchor the menu).
    Ref<NoxUI::UIElement> CreateExpandToggle(bool expanded, std::function<void(bool)> onToggle, const std::string& tooltip = {});
    Ref<NoxUI::UIElement> CreateMoreButton(std::function<void(const NoxUI::UIRect&)> onOpen, const std::string& tooltip = "Options");

    // An on / off value as a switch (sheet u9c-2-inspector.png). With `current`, kept in step with it every frame while it is not
    // being pressed (a value a script or the animation changes).
    Ref<NoxUI::UIToggleSwitch> CreateSwitch(bool value, std::function<void(bool)> onChanged, std::function<bool()> current = {},
                                            const std::string& label = {});

    // A 0..1 (or min..max) value as one field: its fill bar is the slider (drag across it), a click types the exact value.
    Ref<NoxUI::UIDragScalar> CreateSliderField(float value, float minV, float maxV, std::function<void(float)> onChanged);

    // Two-column property row builder with live two-way sync callbacks. The editors it makes keep copies of what they call
    // (OnMutate), never a pointer to the builder: builders are locals of the function that fills a card.
    // The element a Ref or a UI builder holds, by raw pointer: a sync (UIElement::OnSync) lives in the element itself, so it must not
    // hold a Ref to it.
    template <typename Holder>
    auto* Raw(const Holder& holder)
    {
        return holder.operator->();
    }

    struct InspectorCardBuilder
    {
        Ref<NoxUI::UIStackBox> Body;
        std::function<void(bool)> OnMutate;
        NoxUI::UIContext* Context = nullptr;
        // Lower-case text a row's label must contain to be added (the Material window's Filter properties field); empty: every
        // row. While it is set the subheaders, separators and notes are left out too (they would stand alone).
        std::string Filter;

        bool Shows(const std::string& label) const;

        static constexpr float kLabelRatio = 0.39f;

        void AddRow(const std::string& labelText, const Ref<NoxUI::UIElement>& editor, const std::string& tooltip = {});
        void AddSubheader(const std::string& title, const std::string& tooltip = {});
        void AddSeparator();
        // A line of text across the card (theme class InspectorNote; tone "" muted, "good", "warning", "error").
        void AddStatusNote(const std::string& text, const char* tone = "");
        void AddBool(const std::string& label, bool* target, std::function<void()> onChange = {}, const std::string& tooltip = {});
        void AddFloat(const std::string& label, float* target, float speed = 0.1f, float minV = 0.0f, float maxV = 0.0f,
                      const char* fmt = "{:.3f}", std::function<void()> onChange = {}, const std::string& tooltip = {});
        void AddSlider(const std::string& label, float* target, float minV, float maxV,
                       std::function<void()> onChange = {}, const std::string& tooltip = {});
        void AddUInt32(const std::string& label, uint32_t* target, uint32_t minV = 0, uint32_t maxV = 0,
                       std::function<void()> onChange = {}, const std::string& tooltip = {});
        void AddInt32(const std::string& label, int32_t* target, int32_t minV = 0, int32_t maxV = 0,
                      std::function<void()> onChange = {}, const std::string& tooltip = {});
        void AddLength(const std::string& label, float* worldValue, float minWorld = 0.0f, float maxWorld = 0.0f,
                       const char* rateSuffix = "", std::function<void()> onChange = {}, const std::string& tooltip = {}, bool unitInTooltip = false);
        void AddVec2(const std::string& label, glm::vec2* target, float speed = 0.05f,
                     std::function<void()> onChange = {}, const std::string& tooltip = {});
        void AddVec3(const std::string& label, glm::vec3* target, float speed = 0.05f,
                     std::function<void()> onChange = {}, const std::string& tooltip = {});
        void AddLengthVec3(const std::string& label, glm::vec3* worldVec,
                           std::function<void()> onChange = {}, const std::string& tooltip = {});
        void AddColor3(const std::string& label, glm::vec3* target, std::function<void()> onChange = {});
        void AddColor4(const std::string& label, glm::vec4* target, std::function<void()> onChange = {});
        void AddString(const std::string& label, std::string* target, const std::string& placeholder = {},
                       std::function<void()> onChange = {}, const std::string& tooltip = {});
        void AddReadonly(const std::string& label, const std::string& value);
        void AddEnum(const std::string& label, std::vector<std::string> items, int selectedIdx,
                     std::function<void(int)> onSelect, const std::string& tooltip = {});
        void AddAssetSlot(const std::string& label, AssetHandle current,
                          std::vector<AssetType> acceptedTypes,
                          std::function<void(AssetHandle)> onAssign,
                          const char* emptyText = "None");
    };

    struct MaterialPropertiesCallbacks
    {
        std::function<void(AssetHandle)> OpenAsset;
        std::function<void()> RequestRebuild;
        // A line at the top, shown while the material is unsaved: Save / Revert (the Inspector's card; the Material window has
        // its own toolbar).
        bool InlineSave = false;
        // The rows go into sections (MaterialDetailsSections: Surface, Textures, Rendering, Transmission, Material Layers,
        // UV Channels, Surface Graph / Shader, Physics & Audio), each asked for by its title -- the Material window's and the
        // Inspector's (DetailsSections). Unset: one list, with Material Layers and UV Channels as cards in it.
        std::function<InspectorCardBuilder(const std::string& title)> Section;
    };

    // A Details panel's sections: collapsible, flat sections over the properties, as every Unreal asset editor shows them (its
    // Material, Static Mesh and Skeletal Mesh editors: a toolbar, the preview viewport, Preview Scene Settings and a Details panel
    // of categories -- dev.epicgames.com "Static Mesh Editor UI", "Skeletal Mesh Editor"). Made in order under a parent, each
    // open or closed as last left (expanded[keyPrefix + title], else OpenAtFirst); a filter (lower case) opens them all and keeps
    // the rows whose label contains it, all of a section whose title does. Builder(title) gives the rows' builder of a section
    // (the parent for a title not made); Finish() hides the sections left empty. The Material window and the Inspector's
    // material use it; meant for the mesh editors next.
    class DetailsSections
    {
    public:
        struct Info
        {
            std::string Title;
            bool OpenAtFirst = false;
        };

        DetailsSections(Ref<NoxUI::UIStackBox> parent, NoxUI::UIContext* context, std::unordered_map<std::string, bool>& expanded,
                        std::string keyPrefix, std::string filter = {}, std::function<void(bool)> onMutate = {});
        void Add(const Info& info);
        InspectorCardBuilder Builder(const std::string& title) const;
        void Finish();

    private:
        struct Made
        {
            Ref<NoxUI::UIStackBox> Card;
            Ref<NoxUI::UIStackBox> Body;
        };
        Ref<NoxUI::UIStackBox> m_Parent;
        NoxUI::UIContext* m_Context = nullptr;
        std::unordered_map<std::string, bool>* m_Expanded = nullptr;
        std::string m_KeyPrefix;
        std::string m_Filter;
        std::function<void(bool)> m_OnMutate;
        std::vector<std::pair<std::string, Made>> m_Sections; // (in their order)
    };

    // A material's sections, top to bottom, and the ones open the first time (Unreal's Material Instance Editor and Godot's
    // material inspector group them the same way: the surface's values, its textures, how it is drawn).
    const std::vector<DetailsSections::Info>& MaterialDetailsSections();

    // An edit of a material's values: drawn with them now, marked unsaved (MaterialEdits; nothing is written per change).
    void NotifyMaterialEdited(AssetHandle handle);

    // Populates full native Nox::UI material properties (used by Quick Edit in Inspector AND standalone Material Editor V2 windows).
    void PopulateMaterialPropertiesUI(
        AssetHandle handle,
        MaterialData& data,
        InspectorCardBuilder& c,
        std::unordered_map<std::string, bool>& expandedSections,
        const MaterialPropertiesCallbacks& callbacks = {});
}
