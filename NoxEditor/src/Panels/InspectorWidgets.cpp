#include <limits>
#include "InspectorWidgets.h"

#include "Assets2D.h"
#include "MaterialEdits.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <string_view>
#include <unordered_map>

#include <SDL3/SDL_misc.h>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Asset/Material.h"
#include "NoxCore/Asset/MaterialSerializer.h"
#include "NoxCore/Audio/SpatialAudio.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/NodeGraph/NodeGraphAsset.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/MaterialGraph.h"
#include "NoxCore/Renderer/Renderer.h"
#include "Panels/AssetPreviewRenderer.h"
#include <NoxUI/Widgets/UIPropertyRows.h>
#include <NoxUI/Widgets/UISearchPicker.h>
#include <NoxUI/Widgets/UIIconButton.h>
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UIIcons.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UICheckBox.h>
#include <NoxUI/Widgets/UIColorPicker.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIDropdown.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UIPickerField.h>
#include <NoxUI/Widgets/UIThumbnail.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UISlider.h>
#include <NoxUI/Widgets/UITextInput.h>
#include <NoxUI/Widgets/UIToggleSwitch.h>
#include <NoxUI/Widgets/UIVectorEdit.h>

namespace Nox
{
    namespace
    {
        void FollowAssetPicture(NoxUI::UIThumbnail& thumb, AssetHandle handle);

        // The "..." button of a card or row (opens a menu under itself).
        Ref<NoxUI::UIIconButton> MakeMoreButton(std::function<void(const NoxUI::UIRect&)> onOpen, std::string tooltip)
        {
            Ref<NoxUI::UIIconButton> button(new NoxUI::UIIconButton([](NoxUI::UIDrawList& drawList, const NoxUI::UIRect& b, const NoxUI::UIColor& color)
            {
                NoxUI::Icons::DrawMoreDots(drawList, b.Center(), 12.0f, color, true);
            }, std::move(tooltip)));
            button->WidthMode = NoxUI::UISizeMode::Auto; // (its size is the theme's .CardMore, as a card's "..." button)
            button->HeightMode = NoxUI::UISizeMode::Auto;
            button->StyleClasses = { "CardMore" };
            button->OnClickAt = std::move(onOpen);
            return button;
        }



        // A small chevron that opens and closes what is under its row (a material's properties under its slot).


        std::string TexturePathDisplayName(const std::string& path, const char* emptyText = "None")
        {
            if (path.empty())
                return emptyText;
            return std::filesystem::path(path).filename().string();
        }
    }

    std::string ToLowerStr(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    LengthUnitInfo GetLengthUnitInfo(float representativeWorldValue)
    {
        const WorldUnits::DisplayUnit displayUnit = WorldUnits::GetDisplayUnit();
        if (displayUnit == WorldUnits::DisplayUnit::Units)
            return { 1.0f, "units", false };
        bool useMeters = displayUnit == WorldUnits::DisplayUnit::Meters;
        if (displayUnit == WorldUnits::DisplayUnit::Auto)
            useMeters = WorldUnits::ToMeters(std::abs(representativeWorldValue)) >= 1.0f;
        return useMeters
            ? LengthUnitInfo{ WorldUnits::FromMeters(1.0f), "m", true }
            : LengthUnitInfo{ WorldUnits::FromCentimeters(1.0f), "cm", false };
    }

    bool ScriptUnitFactor(const std::string& unit, float& worldUnitsPerDisplayUnit)
    {
        if (unit == "cm" || unit == "cm/s") { worldUnitsPerDisplayUnit = WorldUnits::FromCentimeters(1.0f); return true; }
        if (unit == "m" || unit == "m/s") { worldUnitsPerDisplayUnit = WorldUnits::FromMeters(1.0f); return true; }
        if (unit == "mm") { worldUnitsPerDisplayUnit = WorldUnits::FromMeters(0.001f); return true; }
        if (unit == "km/h") { worldUnitsPerDisplayUnit = WorldUnits::FromMeters(1000.0f) / 3600.0f; return true; }
        return false;
    }

    std::string AssetDisplayName(AssetHandle handle, const char* emptyText)
    {
        if (handle == 0)
            return emptyText;
        if (!AssetManager::IsAssetHandleValid(handle) || !Project::GetActive() || !Project::GetActive()->GetEditorAssetManager())
            return "Invalid Asset";
        const AssetMetadata meta = Project::GetActive()->GetEditorAssetManager()->GetMetadata(handle);
        if (meta.FilePath.empty())
            return "(built at run time)";
        return meta.FilePath.filename().string();
    }

    std::vector<AssetPickerOption> CollectAssetPickerOptions(const std::vector<AssetType>& acceptedTypes)
    {
        std::vector<AssetPickerOption> out;
        if (!Project::GetActive() || !Project::GetActive()->GetEditorAssetManager())
            return out;
        for (const auto& [handle, meta] : Project::GetActive()->GetEditorAssetManager()->GetAssetRegistry())
        {
            if (std::find(acceptedTypes.begin(), acceptedTypes.end(), meta.Type) == acceptedTypes.end())
                continue;
            AssetPickerOption opt;
            opt.Handle = handle;
            if (meta.FilePath.empty())
            {
                opt.Label = std::to_string(static_cast<uint64_t>(handle));
            }
            else
            {
                opt.Label = meta.FilePath.filename().string();
                const std::string parent = meta.FilePath.parent_path().generic_string();
                if (!parent.empty())
                    opt.Detail = parent;
            }
            out.push_back(std::move(opt));
        }
        std::sort(out.begin(), out.end(), [](const AssetPickerOption& a, const AssetPickerOption& b)
        {
            const int cmp = ToLowerStr(a.Label).compare(ToLowerStr(b.Label));
            if (cmp != 0)
                return cmp < 0;
            return a.Detail < b.Detail;
        });
        return out;
    }

    void ShowSearchableAssetPicker(
        NoxUI::UIContext& context,
        const NoxUI::UIRect& triggerBounds,
        const std::string& emptyLabel,
        AssetHandle currentHandle,
        std::vector<AssetPickerOption> options,
        std::function<void(AssetHandle)> onPick,
        bool alignRight)
    {
        // The library's searchable popup (UI::UISearchPicker) over the assets; Id is the handle.
        std::vector<NoxUI::UISearchPickerOption> rows;
        rows.reserve(options.size());
        for (AssetPickerOption& option : options)
            rows.push_back({ std::move(option.Label), std::move(option.Detail), static_cast<uint64_t>(option.Handle) });
        NoxUI::UISearchPickerSettings settings;
        settings.Placeholder = "Filter assets";
        settings.NoneLabel = emptyLabel;
        settings.NoMatches = "No matching assets";
        settings.AlignRight = alignRight;
        settings.MinWidth = 340.f;
        settings.DecorateRow = [](const NoxUI::Ref<NoxUI::UIButton>& button, uint64_t id, bool current) -> NoxUI::Ref<NoxUI::UIElement> {
            auto line = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.f);
            line->WidthMode = NoxUI::UISizeMode::Fill;
            line->StyleClass = "AssetChoice";
            line->DrawBackground = true;
            line->PaddingFromStyle = true;
            if (current) line->StyleVariant = "current";
            auto thumb = NoxUI::MakeUI<NoxUI::UIThumbnail>();
            thumb->StyleClasses = {"AssetChoicePicture"};
            thumb->VAlign = NoxUI::UIAlignment::Center;
            thumb->Icon = "lucide:rotate-ccw";
            if (id && AssetManager::IsAssetHandleValid(AssetHandle(id)))
            {
                thumb->Icon = AssetTypeIcon(AssetManager::GetAssetType(AssetHandle(id)));
                FollowAssetPicture(*thumb, AssetHandle(id));
            }
            thumb->OnClick = button->OnClick;
            line->AddChild(thumb);
            button->StyleClass = "AssetChoiceName";
            button->StyleVariant = "";
            button->AlignStart = true;
            button->AutoIcon = false;
            if (current) button->Icon = "lucide:check";
            button->VAlign = NoxUI::UIAlignment::Center;
            line->AddChild(button);
            return line;
        };
        NoxUI::UISearchPicker::Show(context, triggerBounds, std::move(rows), static_cast<uint64_t>(currentHandle),
                                 [onPick = std::move(onPick)](uint64_t id) { if (onPick) onPick(AssetHandle(id)); }, std::move(settings));
    }

    InspectorCardResult CreateCollapsibleCard(
        const std::string& title,
        bool expanded,
        std::function<void(bool)> onExpandChanged,
        bool removable,
        std::function<void()> onReset,
        std::function<void()> onRemove,
        std::function<std::vector<NoxUI::UIMenuItem>()> extra)
    {
        // The library's card (UI::UICollapsibleCard); its "..." menu: Reset Component / Remove Component.
        std::function<std::vector<NoxUI::UIMenuItem>()> menu;
        if (extra || onReset || (removable && onRemove))
            menu = [onReset, removable, onRemove, extra]()
            {
                auto items = extra ? extra() : std::vector<NoxUI::UIMenuItem>{};
                if (onReset)
                    items.push_back({ "Reset Component", "", onReset });
                if (removable && onRemove)
                {
                    if (!items.empty())
                        items.push_back({ "", "", {}, true });
                    items.push_back({ "Remove Component", "", onRemove });
                }
                return items;
            };
        NoxUI::UICollapsibleCard card = NoxUI::UICollapsibleCard::Create(title, expanded, std::move(onExpandChanged), std::move(menu),
                                                                         "Component options", ComponentCardIcon(title));
        return { card.Card, card.Body };
    }

    const char* ComponentCardIcon(std::string_view title)
    {
        // (the display names of ComponentReflection.cpp and the Inspector's own cards; the Scene Hierarchy's EntityIcon picks the
        // same icons)
        static const std::unordered_map<std::string_view, const char*> kIcons = {
            { "Transform", "lucide:axis-3d" },
            { "Mesh", "lucide:box" },
            { "Material", "lucide:palette" },
            { "Model Instance", "lucide:boxes" },
            { "Prefab Instance", "lucide:package" },
            { "Prefab Node", "lucide:package" },
            { "Camera", "lucide:camera" },
            { "Script", "lucide:file-code" },
            { "Animator", "lucide:person-standing" },
            { "Bone Socket", "lucide:bone" },
            { "Timeline Player", "lucide:clapperboard" },
            { "Metadata", "lucide:tag" },
            { "Directional Light", "lucide:sun" },
            { "Point Light", "lucide:lightbulb" },
            { "Spot Light", "lucide:flashlight" },
            { "Rect Light", "lucide:rectangle-horizontal" },
            { "Disc Light", "lucide:circle-dot" },
            { "Environment Light", "lucide:cloud-sun" },
            { "Reflection Probe", "lucide:globe" },
            { "Irradiance Volume", "lucide:grid-3x3" },
            { "Sprite Renderer", "lucide:image" },
            { "Circle Renderer", "lucide:image" },
            { "Animated Sprite", "lucide:film" },
            { "Camera 2D", "lucide:video" },
            { "Parallax 2D", "lucide:layers" },
            { "Light 2D", "lucide:lightbulb" },
            { "Light Occluder 2D", "lucide:square-dashed" },
            { "Environment 2D", "lucide:cloud-sun" },
            { "Line Renderer 2D", "lucide:spline" },
            { "Particles 2D", "lucide:sparkles" },
            { "Tilemap", "lucide:grid-3x3" },
            { "Capsule Collider 2D", "lucide:pill" },
            { "Polygon Collider 2D", "lucide:square-dashed" },
            { "Character Body 2D", "lucide:footprints" },
            { "Joint 2D", "lucide:link" },
            { "Trail Renderer", "lucide:spline" },
            { "Beam Renderer", "lucide:spline" },
            { "Text Renderer", "lucide:type" },
            { "Projected Decal", "lucide:sticker" },
            { "Screen-Space Distortion", "lucide:waves" },
            { "Heterogeneous Volume", "lucide:cloud" },
            { "Local Fog Volume", "lucide:cloud-fog" },
            { "Post Process Volume", "lucide:aperture" },
            { "Voxel World", "lucide:blocks" },
            { "Particle Emitter", "lucide:sparkles" },
            { "VFX System", "lucide:sparkles" },
            { "UI Document", "lucide:app-window" },
            { "Rigidbody 3D", "lucide:weight" },
            { "Rigidbody 2D", "lucide:weight" },
            { "Box Collider 3D", "lucide:square-dashed" },
            { "Box Collider 2D", "lucide:square-dashed" },
            { "Sphere Collider 3D", "lucide:circle-dashed" },
            { "Circle Collider 2D", "lucide:circle-dashed" },
            { "Capsule Collider 3D", "lucide:pill" },
            { "Cylinder Collider 3D", "lucide:cylinder" },
            { "Plane Collider 3D", "lucide:square-dashed-bottom" },
            { "Mesh Collider 3D", "lucide:scan" },
            { "Character Controller 3D", "lucide:footprints" },
            { "Physics Joint 3D", "lucide:link" },
            { "Collision Filter 3D", "lucide:filter" },
            { "Audio Source", "lucide:volume-2" },
            { "Audio Listener", "lucide:ear" },
            { "Audio Volume", "lucide:audio-lines" },
            { "Acoustic Probe Volume", "lucide:audio-lines" },
            { "Impact Sound", "lucide:drum" },
            { "World Partition", "lucide:layout-grid" },
            { "World Streaming Source", "lucide:map-pin" },
            { "Level Streaming Volume", "lucide:map" },
            { "Network Identity", "lucide:network" },
            { "Spline", "lucide:spline" },
            { "Spline Graph", "lucide:waypoints" },
            { "Spline Follower", "lucide:route" },
            { "Spline Edge Ref", "lucide:git-fork" },
            { "Spline Mesh", "lucide:spline" },
            { "Spline Instancer", "lucide:copy-plus" },
            { "Spline Collider 2D", "lucide:spline" },
            { "NavMesh Bounds", "lucide:scan-line" },
            { "NavMesh Modifier", "lucide:shield-alert" },
            { "NavMesh Link", "lucide:link-2" },
            { "NavMesh Obstacle", "lucide:octagon-alert" },
            { "NavMesh Agent", "lucide:bot" },
        };
        const auto it = kIcons.find(title);
        return it != kIcons.end() ? it->second : "lucide:puzzle";
    }

    Ref<NoxUI::UIElement> CreateExpandToggle(bool expanded, std::function<void(bool)> onToggle, const std::string& tooltip)
    {
        // A chevron that opens or closes something: the accent colour while open or under the pointer.
        Ref<NoxUI::UIIconButton> button(new NoxUI::UIIconButton({}, tooltip));
        NoxUI::UIIconButton* raw = button.get(); // (its Active is the open state)
        button->DrawIcon = [raw](NoxUI::UIDrawList& drawList, const NoxUI::UIRect& b, const NoxUI::UIColor& color)
        {
            NoxUI::Icons::DrawChevron(drawList, b.Center(), 8.0f, raw->Active, color, 1.7f);
        };
        button->WidthMode = NoxUI::UISizeMode::Auto; // (a square of the row's height: the theme's .RowIcon)
        button->HeightMode = NoxUI::UISizeMode::Auto;
        button->StyleClasses = { "RowIcon" };
        button->Toggle = true;
        button->Active = expanded;
        button->ActiveStyle = NoxUI::UIIconButton::ActiveLook::Tint;
        button->OnToggled = std::move(onToggle);
        return button;
    }

    Ref<NoxUI::UIToggleSwitch> CreateSwitch(bool value, std::function<void(bool)> onChanged, std::function<bool()> current,
                                            const std::string& label)
    {
        Ref<NoxUI::UIToggleSwitch> toggle(new NoxUI::UIToggleSwitch(label, value, std::move(onChanged)));
        toggle->SnapAnimation();
        if (current)
            NoxUI::AppendSync(*toggle, [sw = toggle.get(), current = std::move(current)]()
            {
                if (!NoxUI::HasState(sw->GetState(), NoxUI::UIState::Pressed))
                    sw->SetChecked(current());
            });
        return toggle;
    }

    Ref<NoxUI::UIElement> CreateMoreButton(std::function<void(const NoxUI::UIRect&)> onOpen, const std::string& tooltip)
    {
        return MakeMoreButton(std::move(onOpen), tooltip);
    }

    bool InspectorCardBuilder::Shows(const std::string& label) const
    {
        if (Filter.empty())
            return true;
        std::string lower = label;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return lower.find(Filter) != std::string::npos;
    }

    void InspectorCardBuilder::AddRow(const std::string& labelText, const Ref<NoxUI::UIElement>& editor, const std::string& tooltip)
    {
        if (!Shows(labelText))
            return;
        NoxUI::UIPropertyRows(Body, Context).Row(labelText, editor, tooltip);
    }

    void InspectorCardBuilder::AddSubheader(const std::string& title, const std::string& tooltip)
    {
        if (!Filter.empty())
            return;
        NoxUI::UIPropertyRows(Body, Context).Header(title, tooltip);
    }

    void InspectorCardBuilder::AddSeparator()
    {
        if (!Filter.empty())
            return;
        NoxUI::UIPropertyRows(Body, Context).Separator();
    }

    void InspectorCardBuilder::AddStatusNote(const std::string& text, const char* tone)
    {
        if (!Filter.empty())
            return;
        auto lbl = NoxUI::Label(text);
        lbl->StyleClass = "InspectorNote";
        lbl->StyleVariant = tone ? tone : "";
        lbl->WordWrap = true;
        lbl->WidthMode = NoxUI::UISizeMode::Fill;
        Body->AddChild(lbl);
    }

    void InspectorCardBuilder::AddBool(const std::string& label, bool* target, std::function<void()> onChange, const std::string& tooltip)
    {
        AddRow(label, CreateSwitch(*target, [mutate = OnMutate, target, onChange](bool v)
        {
            *target = v;
            if (onChange) onChange();
            if (mutate) mutate(false);
        }, [target]() { return *target; }), tooltip);
    }

    void InspectorCardBuilder::AddFloat(const std::string& label, float* target, float speed, float minV, float maxV,
                                        const char* fmt, std::function<void()> onChange, const std::string& tooltip)
    {
        auto drag = NoxUI::MakeUI<NoxUI::UIDragScalar>(*target, speed, [mutate = OnMutate, target, onChange](float v)
        {
            *target = v;
            if (onChange) onChange();
            if (mutate) mutate(false);
        });
        drag->WidthMode = NoxUI::UISizeMode::Fill;
        drag->Min = minV;
        drag->Max = maxV;
        drag->Format = fmt;
        AddRow(label, drag, tooltip);
        NoxUI::AppendSync(*Raw(drag), [drag = Raw(drag), target]()
        {
            if (!drag->IsInteracting())
                drag->Value = *target;
        });
    }

    Ref<NoxUI::UIDragScalar> CreateSliderField(float value, float minV, float maxV, std::function<void(float)> onChanged)
    {
        return NoxUI::UIPropertyRows::SliderField(value, minV, maxV, std::move(onChanged));
    }

    void InspectorCardBuilder::AddSlider(const std::string& label, float* target, float minV, float maxV,
                                         std::function<void()> onChange, const std::string& tooltip)
    {
        // A slider you can also type into: the number field with its fill bar (Unreal's numeric entry box).
        auto slider = CreateSliderField(*target, minV, maxV, [mutate = OnMutate, target, onChange](float v)
        {
            *target = v;
            if (onChange) onChange();
            if (mutate) mutate(false);
        });
        if (!tooltip.empty())
            slider->Tooltip = tooltip;
        AddRow(label, slider, tooltip);
        NoxUI::AppendSync(*Raw(slider), [slider = Raw(slider), target]()
        {
            if (!slider->IsInteracting())
                slider->Value = *target;
        });
    }

    void InspectorCardBuilder::AddUInt32(const std::string& label, uint32_t* target, uint32_t minV, uint32_t maxV,
                                         std::function<void()> onChange, const std::string& tooltip)
    {
        auto drag = NoxUI::MakeUI<NoxUI::UIDragScalar>(static_cast<float>(*target), 0.25f, [mutate = OnMutate, target, minV, maxV, onChange](float v)
        {
            uint32_t next = static_cast<uint32_t>(std::max(0.0f, std::round(v)));
            if (maxV > minV)
                next = std::clamp(next, minV, maxV);
            *target = next;
            if (onChange) onChange();
            if (mutate) mutate(false);
        });
        drag->WidthMode = NoxUI::UISizeMode::Fill;
        drag->Format = "{:.0f}";
        drag->Min = static_cast<float>(minV);
        drag->Max = static_cast<float>(maxV);
        AddRow(label, drag, tooltip);
        NoxUI::AppendSync(*Raw(drag), [drag = Raw(drag), target]()
        {
            if (!drag->IsInteracting())
                drag->Value = static_cast<float>(*target);
        });
    }

    void InspectorCardBuilder::AddInt32(const std::string& label, int32_t* target, int32_t minV, int32_t maxV,
                                        std::function<void()> onChange, const std::string& tooltip)
    {
        auto drag = NoxUI::MakeUI<NoxUI::UIDragScalar>(static_cast<float>(*target), 0.25f, [mutate = OnMutate, target, minV, maxV, onChange](float v)
        {
            int32_t next = static_cast<int32_t>(std::round(v));
            if (maxV > minV)
                next = std::clamp(next, minV, maxV);
            *target = next;
            if (onChange) onChange();
            if (mutate) mutate(false);
        });
        drag->WidthMode = NoxUI::UISizeMode::Fill;
        drag->Format = "{:.0f}";
        drag->Min = static_cast<float>(minV);
        drag->Max = static_cast<float>(maxV);
        AddRow(label, drag, tooltip);
        NoxUI::AppendSync(*Raw(drag), [drag = Raw(drag), target]()
        {
            if (!drag->IsInteracting())
                drag->Value = static_cast<float>(*target);
        });
    }

    void InspectorCardBuilder::AddLength(const std::string& label, float* worldValue, float minWorld, float maxWorld,
                                         const char* rateSuffix, std::function<void()> onChange, const std::string& tooltip, bool unitInTooltip)
    {
        const LengthUnitInfo unit = GetLengthUnitInfo(*worldValue);
        const float displayVal = *worldValue / unit.Factor;
        const float speed = std::max(unit.Meters ? 0.005f : 0.5f, std::abs(displayVal) * 0.02f);
        auto drag = NoxUI::MakeUI<NoxUI::UIDragScalar>(displayVal, speed, [mutate = OnMutate, worldValue, factor = unit.Factor, onChange](float d)
        {
            *worldValue = d * factor;
            if (onChange) onChange();
            if (mutate) mutate(false);
        });
        drag->WidthMode = NoxUI::UISizeMode::Fill;
        drag->Min = minWorld / unit.Factor;
        drag->Max = maxWorld == std::numeric_limits<float>::max() ? maxWorld : maxWorld / unit.Factor;
        const std::string units = std::string(" (") + unit.Suffix + rateSuffix + ")";
        if (unitInTooltip) drag->Tooltip = tooltip + units;
        AddRow(unitInTooltip ? label : label + units, drag, unitInTooltip ? drag->Tooltip : tooltip);
        NoxUI::AppendSync(*Raw(drag), [drag = Raw(drag), worldValue, factor = unit.Factor]()
        {
            if (!drag->IsInteracting())
                drag->Value = *worldValue / factor;
        });
    }

    void InspectorCardBuilder::AddVec2(const std::string& label, glm::vec2* target, float speed,
                                       std::function<void()> onChange, const std::string& tooltip)
    {
        auto vec = NoxUI::MakeUI<NoxUI::UIVectorEdit>(2, glm::vec4(target->x, target->y, 0.0f, 0.0f), speed,
            [mutate = OnMutate, target, onChange](const glm::vec4& v)
            {
                target->x = v.x;
                target->y = v.y;
                if (onChange) onChange();
                if (mutate) mutate(false);
            });
        AddRow(label, vec, tooltip);
        NoxUI::AppendSync(*Raw(vec), [vec = Raw(vec), target]()
        {
            if (!vec->IsEditing())
                vec->SetValue({ target->x, target->y, 0.0f, 0.0f }, false);
        });
    }

    void InspectorCardBuilder::AddVec3(const std::string& label, glm::vec3* target, float speed,
                                       std::function<void()> onChange, const std::string& tooltip)
    {
        auto vec = NoxUI::MakeUI<NoxUI::UIVectorEdit>(3, glm::vec4(*target, 0.0f), speed,
            [mutate = OnMutate, target, onChange](const glm::vec4& v)
            {
                target->x = v.x;
                target->y = v.y;
                target->z = v.z;
                if (onChange) onChange();
                if (mutate) mutate(false);
            });
        AddRow(label, vec, tooltip);
        NoxUI::AppendSync(*Raw(vec), [vec = Raw(vec), target]()
        {
            if (!vec->IsEditing())
                vec->SetValue(glm::vec4(*target, 0.0f), false);
        });
    }

    void InspectorCardBuilder::AddLengthVec3(const std::string& label, glm::vec3* worldVec,
                                             std::function<void()> onChange, const std::string& tooltip)
    {
        const float largest = std::max({ std::abs(worldVec->x), std::abs(worldVec->y), std::abs(worldVec->z) });
        const LengthUnitInfo unit = GetLengthUnitInfo(largest);
        const float speed = unit.Meters ? 0.05f : 5.0f;
        const glm::vec3 initial = *worldVec / unit.Factor;
        auto vec = NoxUI::MakeUI<NoxUI::UIVectorEdit>(3, glm::vec4(initial, 0.0f), speed,
            [mutate = OnMutate, worldVec, factor = unit.Factor, onChange](const glm::vec4& v)
            {
                *worldVec = glm::vec3(v.x, v.y, v.z) * factor;
                if (onChange) onChange();
                if (mutate) mutate(false);
            });
        AddRow(label + " (" + unit.Suffix + ")", vec, tooltip);
        NoxUI::AppendSync(*Raw(vec), [vec = Raw(vec), worldVec, factor = unit.Factor]()
        {
            if (!vec->IsEditing())
                vec->SetValue(glm::vec4(*worldVec / factor, 0.0f), false);
        });
    }

    void InspectorCardBuilder::AddColor3(const std::string& label, glm::vec3* target, std::function<void()> onChange)
    {
        if (!Shows(label))
            return;
        NoxUI::UIPropertyRows(Body, Context).Color3(label, target, [mutate = OnMutate, onChange]()
        {
            if (onChange) onChange();
            if (mutate) mutate(false);
        });
    }

    void InspectorCardBuilder::AddColor4(const std::string& label, glm::vec4* target, std::function<void()> onChange)
    {
        if (!Shows(label))
            return;
        NoxUI::UIPropertyRows(Body, Context).Color4(label, target, [mutate = OnMutate, onChange]()
        {
            if (onChange) onChange();
            if (mutate) mutate(false);
        });
    }

    void InspectorCardBuilder::AddString(const std::string& label, std::string* target, const std::string& placeholder,
                                         std::function<void()> onChange, const std::string& tooltip)
    {
        if (!Shows(label))
            return;
        NoxUI::UIPropertyRows(Body, Context).String(label, target, placeholder, [mutate = OnMutate, onChange]()
        {
            if (onChange) onChange();
            if (mutate) mutate(false);
        }, tooltip);
    }

    void InspectorCardBuilder::AddReadonly(const std::string& label, const std::string& value)
    {
        auto lbl = NoxUI::Label(value);
        lbl->StyleClass = "InspectorReadonly";
        AddRow(label, lbl);
    }

    void InspectorCardBuilder::AddEnum(const std::string& label, std::vector<std::string> items, int selectedIdx,
                                       std::function<void(int)> onSelect, const std::string& tooltip)
    {
        auto dd = NoxUI::MakeUI<NoxUI::UIDropdown>(Context, std::move(items), selectedIdx,
            [mutate = OnMutate, onSelect](int idx)
            {
                if (onSelect) onSelect(idx);
                if (mutate) mutate(true);
            });
        dd->WidthMode = NoxUI::UISizeMode::Fill;
        AddRow(label, dd, tooltip);
    }

    void InspectorCardBuilder::AddAssetSlot(const std::string& label, AssetHandle current,
                                            std::vector<AssetType> acceptedTypes,
                                            std::function<void(AssetHandle)> onAssign,
                                            const char* emptyText)
    {
        // An asset field (CreateAssetField): the picture, the picker whose list's first row clears the slot, Use Selected, Find.
        AssetFieldDesc desc;
        desc.Current = current;
        desc.Types = std::move(acceptedTypes);
        desc.Placeholder = desc.EmptyText = emptyText ? emptyText : "None";
        desc.OnAssign = [mutate = OnMutate, onAssign = std::move(onAssign)](AssetHandle picked)
        {
            if (onAssign) onAssign(picked);
            if (mutate) mutate(true);
        };
        AddRow(label, CreateAssetField(std::move(desc)));
    }

    namespace
    {
        AssetFieldHooks& FieldHooks()
        {
            static AssetFieldHooks hooks;
            return hooks;
        }

        bool AcceptsType(const std::vector<AssetType>& types, AssetHandle handle)
        {
            if (handle == 0 || !AssetManager::IsAssetHandleValid(handle))
                return false;
            const AssetType type = AssetManager::GetAssetType(handle);
            return types.empty() || std::find(types.begin(), types.end(), type) != types.end();
        }

        // The asset's picture on the thumbnail, kept up to date while it is shown: a mesh's or material's rendered thumbnail (the
        // Content Drawer's, drawn in the background on first request), a texture itself (its middle square, loaded in the
        // background). Other assets, and ones whose picture is not there yet, show their type's icon.
        void FollowAssetPicture(NoxUI::UIThumbnail& thumb, AssetHandle handle)
        {
            if (handle == 0 || !AssetManager::IsAssetHandleValid(handle))
                return;
            const AssetType type = AssetManager::GetAssetType(handle);
            if (!AssetPreviewRenderer::CanRender(type) && type != AssetType::Texture2D)
                return;
            NoxUI::AppendSync(thumb, [t = &thumb, handle, type]()
            {
                NoxUI::UITextureID picture = NoxUI::kInvalidTextureID;
                NoxUI::UIVec2 uv0{ 0.0f, 0.0f }, uv1{ 1.0f, 1.0f };
                if (type == AssetType::Texture2D)
                {
                    if (AssetManager::RequestAsset(handle) == AssetState::Ready)
                        if (const Texture2D* texture = AssetManager::FindLoadedAsset<Texture2D>(handle); texture && texture->GetDescriptorIndexSlot() != ~0u)
                        {
                            // The middle square, the right way up.
                            const float w = static_cast<float>(std::max(texture->GetWidth(), 1u));
                            const float h = static_cast<float>(std::max(texture->GetHeight(), 1u));
                            const float cu = w > h ? (1.0f - h / w) * 0.5f : 0.0f;
                            const float cv = h > w ? (1.0f - w / h) * 0.5f : 0.0f;
                            picture = texture->GetDescriptorIndexSlot();
                            const bool flipped = Assets2D::TextureFlipped(handle);
                            uv0 = { cu, flipped ? 1.0f - cv : cv };
                            uv1 = { 1.0f - cu, flipped ? cv : 1.0f - cv };
                        }
                }
                else if (Ref<Texture2D> image = AssetPreviewRenderer::Get().GetThumbnail(handle); image && image->GetDescriptorIndexSlot() != ~0u)
                {
                    picture = image->GetDescriptorIndexSlot(); // (rendered previews are square and upright)
                }
                t->Picture = picture;
                t->PictureUV0 = uv0;
                t->PictureUV1 = uv1;
            });
        }
    }

    void SetAssetFieldHooks(AssetFieldHooks hooks)
    {
        FieldHooks() = std::move(hooks);
    }

    void RevealInContentDrawer(AssetHandle handle)
    {
        if (handle != 0 && FieldHooks().Reveal)
            FieldHooks().Reveal(handle);
    }

    Ref<NoxUI::UIElement> MakeAssetFieldButton(const char* icon, const std::string& tooltip, std::function<void()> onClick)
    {
        auto button = NoxUI::Button("", std::move(onClick)).Tooltip(tooltip).Get();
        button->Icon = icon;
        button->IconReplacesText = true;
        button->AutoIcon = false;
        button->WidthMode = NoxUI::UISizeMode::Auto; // (the theme's .AssetFieldButton gives its size)
        button->HeightMode = NoxUI::UISizeMode::Auto;
        button->StyleClasses = { "AssetFieldButton" };
        return button;
    }

    Ref<NoxUI::UIElement> CreateAssetField(AssetFieldDesc desc)
    {
        const bool valid = desc.Current != 0 && AssetManager::IsAssetHandleValid(desc.Current);
        const AssetType iconType = valid ? AssetManager::GetAssetType(desc.Current)
                                         : (desc.Types.empty() ? AssetType::None : desc.Types.front());
        auto assign = std::make_shared<std::function<void(AssetHandle)>>(std::move(desc.OnAssign));

        auto field = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        field->StyleClass = desc.AssignmentRow ? "InspectorAsset" : "AssetField";
        field->WidthMode = NoxUI::UISizeMode::Fill;
        field->VAlign = NoxUI::UIAlignment::Center;

        // The picture (double click: the asset's editor).
        Ref<NoxUI::UIThumbnail> thumb(new NoxUI::UIThumbnail());
        thumb->StyleClasses.emplace_back(desc.Compact ? "CompactThumbnail" : "InspectorThumbnail");
        thumb->Icon = AssetTypeIcon(iconType);
        thumb->Empty = !valid;
        thumb->Tooltip = valid ? "Double-click to open" : std::string();
        if (valid)
        {
            FollowAssetPicture(*thumb, desc.Current);
            thumb->OnActivate = [current = desc.Current]()
            {
                if (FieldHooks().Open)
                    FieldHooks().Open(current);
            };
        }
        field->AddChild(thumb);

        auto column = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        column->StyleClass = "AssetFieldColumn";
        column->WidthMode = NoxUI::UISizeMode::Fill;
        column->FlexWeight = 1.0f;

        Ref<NoxUI::UIPickerField> picker(new NoxUI::UIPickerField(desc.Name.empty() && valid ? AssetDisplayName(desc.Current) : desc.Name));
        picker->Placeholder = desc.Placeholder;
        picker->ShowTile = false; // (the picture is beside it)
        picker->Tooltip = desc.Tooltip;
        if (desc.OnOpen)
            picker->OnOpen = std::move(desc.OnOpen);
        else
            picker->OnOpen = [assign, current = desc.Current, types = desc.Types, empty = desc.EmptyText](const NoxUI::UIRect& bounds)
            {
                NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
                if (!ctx)
                    return;
                ShowSearchableAssetPicker(*ctx, bounds, empty, current, CollectAssetPickerOptions(types),
                    [assign](AssetHandle picked) { if (*assign) (*assign)(picked); }, false);
            };
        if (desc.AssignmentRow)
        {
            if (desc.Overridden) picker->StyleClasses.emplace_back("AssignmentOverride");
            picker->StyleClasses.emplace_back("AssignmentPicker");
            if (desc.Compact) picker->StyleClasses.emplace_back("CompactAssignment");
            if (valid && desc.Name.empty())
            {
                const auto stem = AssetManager::GetMetadata(desc.Current).FilePath.stem().string();
                if (!stem.empty()) picker->Text = stem;
            }
            picker->VAlign = NoxUI::UIAlignment::Center;
            field->AddChild(picker);
            auto open = MakeAssetFieldButton("lucide:external-link", iconType == AssetType::Material ? "Open Material Editor" : "Open Mesh Editor", thumb->OnActivate);
            open->StyleClasses = {"AssignmentAction"};
            open->VAlign = NoxUI::UIAlignment::Center;
            open->SetEnabled(valid);
            field->AddChild(open);
            if (valid)
            {
                thumb->OnClick = thumb->OnActivate;
                thumb->Tooltip = "Open in asset editor";
            }
            auto show = [assign, valid, current = desc.Current, types = desc.Types, extra = std::move(desc.ExtraActions)](const NoxUI::UIRect& bounds) {
                auto* ctx = NoxUI::UIContext::GetCurrent();
                if (!ctx) return;
                const AssetHandle selected = FieldHooks().SelectedAsset ? FieldHooks().SelectedAsset() : AssetHandle(0);
                std::vector<NoxUI::UIMenuItem> items{
                    {"Use selected asset", "", [selected, assign]() { if (*assign) (*assign)(selected); }, false, AcceptsType(types, selected)},
                    {"Find in Drawer", "", [current]() { RevealInContentDrawer(current); }, false, valid},
                    {"Open in editor", "", [current]() { if (FieldHooks().Open) FieldHooks().Open(current); }, false, valid}
                };
                if (extra)
                {
                    auto more = extra();
                    items.insert(items.end(), more.begin(), more.end());
                }
                else if (current != 0)
                    items.push_back({"Clear", "", [assign]() { if (*assign) (*assign)(AssetHandle(0)); }});
                NoxUI::UIMenuPopup::ShowPopupMenu(*ctx, bounds, std::move(items), true);
            };
            picker->OnContextMenu = show;
            auto more = CreateMoreButton(show, "Asset actions");
            more->StyleClasses = {"AssignmentAction"};
            more->VAlign = NoxUI::UIAlignment::Center;
            field->AddChild(more);
        }
        else
        {
            column->AddChild(picker);

            auto buttons = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            buttons->StyleClass = "AssetFieldButtons";
            buttons->AddChild(MakeAssetFieldButton("lucide:arrow-left", "Use the asset selected in the Content Drawer",
                [assign, types = desc.Types]()
                {
                    const AssetHandle selected = FieldHooks().SelectedAsset ? FieldHooks().SelectedAsset() : AssetHandle(0);
                    if (AcceptsType(types, selected) && *assign)
                        (*assign)(selected);
                }));
            if (valid)
                buttons->AddChild(MakeAssetFieldButton("lucide:folder-search", "Find in Content Drawer", [current = desc.Current]()
                {
                    if (FieldHooks().Reveal)
                        FieldHooks().Reveal(current);
                }));
            for (auto& extra : desc.Buttons)
                buttons->AddChild(extra);
            column->AddChild(buttons);
            field->AddChild(column);

        }

        // An asset dragged from the Content Drawer.
        field->CanDrop = [types = desc.Types](const NoxUI::UIDragPayload& payload)
        {
            return payload.Type == "CONTENT_BROWSER_ITEM" && AcceptsType(types, AssetHandle(payload.UserId));
        };
        field->OnDrop = [assign, types = desc.Types](const NoxUI::UIDragPayload& payload)
        {
            const AssetHandle dropped(payload.UserId);
            if (payload.Type != "CONTENT_BROWSER_ITEM" || !AcceptsType(types, dropped) || !*assign)
                return false;
            (*assign)(dropped);
            return true;
        };
        return field;
    }

    const char* AssetTypeIcon(AssetType type)
    {
        switch (type)
        {
            case AssetType::Scene: return "lucide:clapperboard";
            case AssetType::Texture2D: return "lucide:image";
            case AssetType::MeshSource:
            case AssetType::Mesh:
            case AssetType::StaticMesh: return "lucide:box";
            case AssetType::SkeletalMesh: return "lucide:person-standing";
            case AssetType::Material: return "lucide:palette";
            case AssetType::MaterialGraph: return "lucide:workflow";
            case AssetType::MaterialShader: return "lucide:file-code";
            case AssetType::Skeleton: return "lucide:bone";
            case AssetType::AnimationSequence: return "lucide:film";
            case AssetType::AnimationGraph: return "lucide:workflow";
            case AssetType::Prefab: return "lucide:package";
            case AssetType::Timeline: return "lucide:clapperboard";
            case AssetType::Font: return "lucide:type";
            case AssetType::AudioClip: return "lucide:audio-lines";
            case AssetType::AudioGraph: return "lucide:workflow";
            case AssetType::AudioMixer: return "lucide:sliders-horizontal";
            case AssetType::AcousticData: return "lucide:ear";
            case AssetType::Volume: return "lucide:cloud";
            case AssetType::Vfx: return "lucide:sparkles";
            case AssetType::UIDocument: return "lucide:app-window";
            case AssetType::InputAction: return "lucide:gamepad-2";
            case AssetType::InputMappingContext: return "lucide:keyboard";
            case AssetType::SpriteFrames: return "lucide:film";
            case AssetType::TileSet: return "lucide:grid-2x2";
            case AssetType::VoxelWorldGenerator: return "lucide:mountain";
            default: return "lucide:file";
        }
    }

    void NotifyMaterialEdited(AssetHandle handle)
    {
        // Changed in memory and marked unsaved; the Material window's Save (or the editor's Save All / "Save changes?") writes it.
        MaterialEdits::MarkEdited(handle);
    }

    DetailsSections::DetailsSections(Ref<NoxUI::UIStackBox> parent, NoxUI::UIContext* context, std::unordered_map<std::string, bool>& expanded,
                                     std::string keyPrefix, std::string filter, std::function<void(bool)> onMutate)
        : m_Parent(std::move(parent)), m_Context(context), m_Expanded(&expanded), m_KeyPrefix(std::move(keyPrefix)),
          m_Filter(std::move(filter)), m_OnMutate(std::move(onMutate))
    {
    }

    void DetailsSections::Add(const Info& info)
    {
        const std::string key = m_KeyPrefix + info.Title;
        if (!m_Expanded->contains(key))
            (*m_Expanded)[key] = info.OpenAtFirst;
        const bool filtering = !m_Filter.empty();
        NoxUI::UICollapsibleCard card = NoxUI::UICollapsibleCard::Create(info.Title, filtering || (*m_Expanded)[key],
            [expanded = m_Expanded, key, filtering](bool next)
            {
                if (!filtering) // (opened by the filter: not remembered)
                    (*expanded)[key] = next;
            });
        card.Card->StyleClass = "InspectorSection"; // (flat: a line between the sections, InspectorSections / DetailsSections)
        m_Parent->AddChild(card.Card);
        m_Sections.push_back({ info.Title, Made{ card.Card, card.Body } });
    }

    InspectorCardBuilder DetailsSections::Builder(const std::string& title) const
    {
        Ref<NoxUI::UIStackBox> target = m_Parent;
        for (const auto& [made, parts] : m_Sections)
            if (made == title)
                target = parts.Body;
        std::string lowerTitle = title;
        std::transform(lowerTitle.begin(), lowerTitle.end(), lowerTitle.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        const bool titleMatches = lowerTitle.find(m_Filter) != std::string::npos;
        return InspectorCardBuilder{ target, m_OnMutate, m_Context, titleMatches ? std::string() : m_Filter };
    }

    void DetailsSections::Finish()
    {
        // A section with no rows is not shown (Material Layers with Specular-Glossiness, Physics & Audio without a project, and
        // what the filter left out).
        for (const auto& [title, parts] : m_Sections)
            parts.Card->Visible = !parts.Body->GetChildren().empty();
    }

    const std::vector<DetailsSections::Info>& MaterialDetailsSections()
    {
        static const std::vector<DetailsSections::Info> sections = {
            { "Surface", true },
            { "Textures", true },
            { "Rendering", true },
            { "Transmission", false },
            { "Material Layers", false },
            { "UV Channels", false },
            { "Surface Graph / Shader", false },
            { "Physics & Audio", false },
        };
        return sections;
    }

    void PopulateMaterialPropertiesUI(
        AssetHandle handle,
        MaterialData& data,
        InspectorCardBuilder& c,
        std::unordered_map<std::string, bool>& expandedSections,
        const MaterialPropertiesCallbacks& callbacks)
    {
        // The rows go into sections (callbacks.Section: the Material window's and the Inspector's, DetailsSections); else one list.
        const bool sections = static_cast<bool>(callbacks.Section);
        std::unordered_map<std::string, InspectorCardBuilder> sectionBuilders; // (nodes: the pointers stay valid)
        InspectorCardBuilder* cur = &c;
        auto use = [&](const std::string& title)
        {
            if (!sections)
                return;
            auto it = sectionBuilders.find(title);
            if (it == sectionBuilders.end())
                it = sectionBuilders.emplace(title, callbacks.Section(title)).first;
            cur = &it->second;
        };

        if (callbacks.InlineSave)
        {
            auto line = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            line->StyleClass = "FieldRow";
            line->WidthMode = NoxUI::UISizeMode::Fill;
            auto label = NoxUI::Label("Unsaved changes");
            label->StyleClass = "InspectorNote";
            label->StyleVariant = "warning";
            label->VAlign = NoxUI::UIAlignment::Center;
            line->AddChild(label);
            auto save = NoxUI::Button("Save", [handle]() { MaterialEdits::Save(handle); });
            save->StyleVariant = "primary";
            save->Tooltip = "Write the material to its file (File > Save All saves every unsaved material)";
            line->AddChild(save);
            auto revert = NoxUI::Button("Revert", [handle, rebuild = callbacks.RequestRebuild]()
            {
                if (MaterialEdits::Revert(handle) && rebuild)
                    rebuild(); // (the rows pointed at the values that were replaced)
            });
            revert->Tooltip = "Drop the changes: the material as its file has it";
            line->AddChild(revert);
            Ref<NoxUI::UIStackBox> lineRef = line;
            cur->Body->AddChild(lineRef);
            NoxUI::AppendSync(*lineRef, [line = lineRef.get(), handle]() { line->Visible = MaterialEdits::IsUnsaved(handle); });
        }

        auto notifySaved = [handle]() { NotifyMaterialEdited(handle); };
        // By value: the callbacks are a temporary of the caller, and these run long after this function returned.
        auto notifySavedRebuild = [handle, requestRebuild = callbacks.RequestRebuild]()
        {
            NotifyMaterialEdited(handle);
            if (requestRebuild)
                requestRebuild();
        };

        if (handle != 0 && Project::GetActive() && Project::GetActive()->GetEditorAssetManager())
        {
            use("Physics & Audio");
            auto assets = Project::GetActive()->GetEditorAssetManager();
            const NoxAudio::AcousticMaterial chosen = assets->GetMetadata(handle).AudioSettings.Acoustic;
            const NoxAudio::AcousticMaterial resolved = ResolveAcousticMaterial(chosen, data.MetallicFactor, data.TransmissionFactor, data.Mode == AlphaMode::Blend);
            std::vector<std::string> acousticNames;
            for (uint8_t i = 0; i < static_cast<uint8_t>(NoxAudio::AcousticMaterial::Count); ++i)
            {
                const NoxAudio::AcousticMaterial opt = static_cast<NoxAudio::AcousticMaterial>(i);
                if (opt == NoxAudio::AcousticMaterial::Auto)
                    acousticNames.push_back("Auto (" + std::string(NoxAudio::AcousticMaterialToString(resolved)) + ")");
                else
                    acousticNames.push_back(std::string(NoxAudio::AcousticMaterialToString(opt)));
            }
            cur->AddEnum("Acoustic Material", std::move(acousticNames), static_cast<int>(chosen),
                [assets, handle](int idx)
                {
                    assets->SetAcousticMaterial(handle, static_cast<NoxAudio::AcousticMaterial>(idx));
                    SpatialAudio::MaterialsChanged();
                },
                "How this surface transmits and absorbs sound in Steam Audio.");

            const auto& surfaces = Project::GetActive()->GetConfig().PhysicalSurfaces;
            const std::string curSurf = assets->GetMetadata(handle).PhysicalSurface;
            std::vector<std::string> surfItems = { "Default" };
            int surfIdx = 0;
            for (const std::string& s : surfaces)
            {
                if (s.empty() || s == "Default")
                    continue;
                if (s == curSurf)
                    surfIdx = static_cast<int>(surfItems.size());
                surfItems.push_back(s);
            }
            cur->AddEnum("Physical Surface", std::move(surfItems), surfIdx,
                [assets, handle, surfaces](int idx)
                {
                    std::string picked;
                    if (idx > 0)
                    {
                        int cursor = 1;
                        for (const std::string& s : surfaces)
                        {
                            if (s.empty() || s == "Default")
                                continue;
                            if (cursor == idx) { picked = s; break; }
                            ++cursor;
                        }
                    }
                    assets->SetPhysicalSurface(handle, picked);
                },
                "Surface type for footsteps / physics sounds.");
            if (!sections)
                cur->AddSeparator();
        }

        auto addTextureSlot = [&](const std::string& label, std::string& texturePath, const std::string& tooltip = {})
        {
            // An asset field (CreateAssetField): the texture itself as the picture; the list's "None" row clears it.
            auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
            AssetFieldDesc desc;
            // Found as the renderer finds it (FindTextureAsset: an absolute path made relative to Assets, the cooked .ntex beside a
            // source image), so the field shows the texture the preview draws -- the registry's exact path alone missed those.
            desc.Current = (assets && !texturePath.empty()) ? FindTextureAsset(texturePath) : AssetHandle(0);
            desc.Types = { AssetType::Texture2D };
            desc.Name = texturePath.empty() ? std::string() : TexturePathDisplayName(texturePath);
            desc.OnAssign = [&texturePath, notifySavedRebuild](AssetHandle picked)
            {
                auto mgr = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
                if (!mgr)
                    return;
                if (picked == 0)
                    texturePath.clear();
                else
                {
                    const auto& m = mgr->GetMetadata(picked);
                    texturePath = m.SourceFilePath.empty() ? m.FilePath.generic_string() : m.SourceFilePath.generic_string();
                }
                notifySavedRebuild();
            };
            cur->AddRow(label, CreateAssetField(std::move(desc)), tooltip);
        };

        const bool specularGlossiness = (data.Workflow == 1.0f);
        use("Surface");
        if (specularGlossiness)
        {
            cur->AddReadonly("Workflow", "Specular-Glossiness");
            cur->AddColor4("Diffuse", &data.DiffuseFactor, notifySaved);
            cur->AddColor3("Specular", reinterpret_cast<glm::vec3*>(&data.SpecularFactor), notifySaved);
            cur->AddSlider("Glossiness", &data.SpecularFactor.a, 0.0f, 1.0f, notifySaved);
        }
        else
        {
            cur->AddReadonly("Workflow", "Metallic-Roughness");
            cur->AddColor4("Base Color", &data.BaseColorFactor, notifySaved);
            cur->AddSlider("Metallic", &data.MetallicFactor, 0.0f, 1.0f, notifySaved);
            cur->AddSlider("Roughness", &data.RoughnessFactor, 0.0f, 1.0f, notifySaved);
        }

        cur->AddColor3("Emissive", &data.EmissiveFactor, notifySaved);
        cur->AddFloat("Emissive Strength", &data.emissiveStrength, 0.05f, 0.0f, 100.0f, "{:.2f}", notifySaved);
        use("Transmission");
        cur->AddSlider("Transmission", &data.TransmissionFactor, 0.0f, 1.0f, notifySaved);
        cur->AddFloat("IOR", &data.IOR, 0.01f, 1.0f, 3.0f, "{:.2f}", notifySaved);
        cur->AddFloat("Thickness", &data.Thickness, 0.01f, 0.0f, 10.0f, "{:.2f}", notifySaved);
        cur->AddColor3("Attenuation Color", &data.AttenuationColor, notifySaved);
        cur->AddFloat("Attenuation Dist", &data.AttenuationDistance, 0.05f, 0.0f, 100000.0f, "{:.2f}", notifySaved);
        cur->AddSlider("Diffuse Trans", &data.DiffuseTransmission, 0.0f, 1.0f, notifySaved);
        auto addDepthBias = [&]() { cur->AddFloat("Depth Bias", &data.DepthBias, 0.00001f, 0.0f, 1.0f, "{:.5f}", notifySaved); };
        if (!sections)
            addDepthBias(); // (the Material window: under Rendering, after Two Sided)

        use("Textures");
        if (!sections)
            cur->AddSeparator();
        addTextureSlot(specularGlossiness ? "Diffuse Tex" : "Base Color Tex", data.BaseColorTexturePath);
        addTextureSlot(specularGlossiness ? "Spec Gloss Tex" : "Metal Rough Tex", data.MetallicRoughnessTexturePath);
        addTextureSlot("Normal Tex", data.NormalTexturePath);
        cur->AddFloat("Normal Strength", &data.NormalScale, 0.02f, 0.0f, 4.0f, "{:.2f}", notifySaved);
        addTextureSlot("Occlusion Tex", data.OcclusionTexturePath);
        cur->AddSlider("AO Strength", &data.OcclusionStrength, 0.0f, 1.0f, notifySaved);
        addTextureSlot("Emissive Tex", data.EmissiveTexturePath);
        addTextureSlot("Transmission Tex", data.TransmissionTexturePath);

        if (!specularGlossiness)
        {
            // The Inspector: a card in the list; the Material window: its own section.
            use("Material Layers");
            InspectorCardResult layersCard;
            InspectorCardBuilder lc = *cur;
            if (!sections)
            {
                const std::string layersKey = "MatLayers_" + std::to_string(static_cast<uint64_t>(handle));
                bool layersOpen = expandedSections.contains(layersKey) ? expandedSections[layersKey] : false;
                layersCard = CreateCollapsibleCard("Material Layers", layersOpen,
                    [&expandedSections, layersKey](bool next) { expandedSections[layersKey] = next; }, false, {}, {});
                lc = InspectorCardBuilder{ layersCard.Body, cur->OnMutate, cur->Context, cur->Filter };
            }
            lc.AddSubheader("Clear Coat");
            lc.AddSlider("Clear Coat", &data.ClearcoatFactor, 0.0f, 1.0f, notifySaved);
            lc.AddSlider("Coat Roughness", &data.ClearcoatRoughnessFactor, 0.0f, 1.0f, notifySaved);
            lc.AddFloat("Coat Normal Scale", &data.ClearcoatNormalScale, 0.02f, 0.0f, 4.0f, "{:.2f}", notifySaved);
            lc.AddSubheader("Sheen");
            lc.AddColor3("Sheen Color", &data.SheenColorFactor, notifySaved);
            lc.AddSlider("Sheen Roughness", &data.SheenRoughnessFactor, 0.0f, 1.0f, notifySaved);
            lc.AddSubheader("Specular & Iridescence");
            lc.AddSlider("Specular", &data.SpecularStrength, 0.0f, 1.0f, notifySaved);
            lc.AddColor3("Specular Color", &data.SpecularColorFactor, notifySaved);
            lc.AddSlider("Iridescence", &data.IridescenceFactor, 0.0f, 1.0f, notifySaved);
            lc.AddFloat("Film IOR", &data.IridescenceIOR, 0.01f, 1.0f, 3.0f, "{:.2f}", notifySaved);
            lc.AddFloat("Film Min (nm)", &data.IridescenceThicknessMinimum, 5.0f, 0.0f, 2000.0f, "{:.0f}", notifySaved);
            lc.AddFloat("Film Max (nm)", &data.IridescenceThicknessMaximum, 5.0f, 0.0f, 2000.0f, "{:.0f}", notifySaved);
            lc.AddSubheader("Anisotropy & Dispersion");
            lc.AddSlider("Anisotropy", &data.AnisotropyStrength, 0.0f, 1.0f, notifySaved);
            lc.AddFloat("Dispersion", &data.Dispersion, 0.01f, 0.0f, 3.0f, "{:.2f}", notifySaved);
            if (layersCard.Card)
                cur->Body->AddChild(layersCard.Card);
        }

        use("UV Channels");
        InspectorCardResult uvCard;
        InspectorCardBuilder uvc = *cur;
        if (!sections)
        {
            const std::string uvKey = "MatUV_" + std::to_string(static_cast<uint64_t>(handle));
            bool uvOpen = expandedSections.contains(uvKey) ? expandedSections[uvKey] : false;
            uvCard = CreateCollapsibleCard("UV Channels", uvOpen,
                [&expandedSections, uvKey](bool next) { expandedSections[uvKey] = next; }, false, {}, {});
            uvc = InspectorCardBuilder{ uvCard.Body, cur->OnMutate, cur->Context, cur->Filter };
        }
        for (int ch = 0; ch < MaxMaterialUVChannels; ++ch)
        {
            MaterialUVChannel& channel = data.UVChannels[ch];
            uvc.AddSubheader("Channel " + std::to_string(ch));
            uvc.AddInt32("Mesh UV Set", &channel.Source, 0, 1, notifySaved);
            uvc.AddVec2("Tiling", &channel.Scale, 0.02f, notifySaved);
            uvc.AddVec2("Offset", &channel.Offset, 0.02f, notifySaved);
        }
        if (uvCard.Card)
            cur->Body->AddChild(uvCard.Card);

        use("Rendering");
        if (!sections)
            cur->AddSeparator();
        cur->AddEnum("Blend Mode", { "Opaque", "Masked", "Translucent" }, static_cast<int>(data.Mode),
            [&data, notifySavedRebuild](int idx)
            {
                data.Mode = static_cast<AlphaMode>(idx);
                notifySavedRebuild();
            });
        if (data.Mode == AlphaMode::Mask)
            cur->AddFloat("Alpha Cutoff", &data.AlphaMaskCutoff, 0.005f, 0.0f, 1.0f, "{:.3f}", notifySaved);
        cur->AddBool("Two Sided", &data.DoubleSided, notifySaved);
        if (sections)
            addDepthBias();

        cur->AddEnum("Shading Model", { "Default Lit", "Unlit", "Toon", "Custom Lit", "Subsurface" }, static_cast<int>(data.ShadingModel),
            [&data, notifySavedRebuild](int idx)
            {
                data.ShadingModel = static_cast<MaterialShadingModel>(idx);
                notifySavedRebuild();
            });

        // Step 6: gentle advisory when the project's Rendering Style is Physical and this material uses a non-physical shading model.
        if (const Ref<Project> activeProj = Project::GetActive();
            activeProj && activeProj->GetConfig().RenderingStyle != "Stylized" &&
            (data.ShadingModel == MaterialShadingModel::Toon || data.ShadingModel == MaterialShadingModel::CustomLit))
        {
            cur->AddStatusNote("The project's Rendering Style is Physical: set it to Stylized in Project Settings to use this shading model.", "warning");
        }

        if (data.ShadingModel == MaterialShadingModel::Subsurface)
        {
            cur->AddSubheader("Subsurface Scattering");
            cur->AddColor3("Subsurface Color", &data.SubsurfaceColor, notifySaved);
            cur->AddSlider("Opacity (Thickness)", &data.SubsurfaceOpacity, 0.0f, 1.0f, notifySaved);
            cur->AddSlider("Scatter Radius", &data.SubsurfaceRadius, 0.0f, 2.0f, notifySaved);
            addTextureSlot("Subsurface Texture", data.SubsurfaceColorTexture.Path);
        }
        else if (data.ShadingModel == MaterialShadingModel::Toon)
        {
            cur->AddSubheader("Toon Shading");
            cur->AddInt32("Bands", &data.ToonBands, 1, 8, notifySaved);
            cur->AddSlider("Band Softness", &data.ToonBandSoftness, 0.0f, 1.0f, notifySaved);
            addTextureSlot("Ramp Texture", data.ToonRampTexture.Path);
            cur->AddSlider("Spec Size", &data.ToonSpecularSize, 0.0f, 1.0f, notifySaved);
            cur->AddSlider("Spec Softness", &data.ToonSpecularSoftness, 0.0f, 1.0f, notifySaved);
            cur->AddSlider("Spec Intensity", &data.ToonSpecularIntensity, 0.0f, 8.0f, notifySaved);
            cur->AddColor3("Rim Color", &data.ToonRimColor, notifySaved);
            cur->AddSlider("Rim Width", &data.ToonRimWidth, 0.0f, 1.0f, notifySaved);
            cur->AddSlider("Rim Intensity", &data.ToonRimIntensity, 0.0f, 8.0f, notifySaved);
        }
        else if (data.ShadingModel == MaterialShadingModel::CustomLit)
        {
            cur->AddSubheader("Custom Lit Shader");
            auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
            const AssetHandle currentShader = (assets && !data.CustomShader.empty())
                ? assets->FindHandleByPath(data.CustomShader, AssetType::MaterialShader)
                : AssetHandle(0);

            auto shRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            shRow->StyleClass = "FieldRow";
            shRow->WidthMode = NoxUI::UISizeMode::Fill;
            auto pickBtn = NoxUI::Button(TexturePathDisplayName(data.CustomShader));
            pickBtn->AutoIcon = false; // shows the file, not an action
            pickBtn->WidthMode = NoxUI::UISizeMode::Fill;
            pickBtn->FlexWeight = 1.0f;
            pickBtn->TextElide = NoxUI::UITextElide::Middle;
        pickBtn->TextElide = NoxUI::UITextElide::Middle; // an asset's name keeps its start and its end
            NoxUI::UIButton* shBtnPtr = pickBtn.Get().get();
            pickBtn->OnClick = [shBtnPtr, currentShader, assets, &data, notifySavedRebuild]()
            {
                NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
                if (!ctx || !assets)
                    return;
                ShowSearchableAssetPicker(
                    *ctx, shBtnPtr->GetBounds(), "None", currentShader,
                    CollectAssetPickerOptions({ AssetType::MaterialShader }),
                    [assets, &data, notifySavedRebuild](AssetHandle picked)
                    {
                        data.CustomShader = picked != 0 ? assets->GetMetadata(picked).FilePath.generic_string() : std::string();
                        notifySavedRebuild();
                    });
            };
            shRow->AddChild(pickBtn);
            if (!data.CustomShader.empty())
            {
                auto openExtBtn = NoxUI::Button("Open", [&data, assets, currentShader]()
                {
                    const std::string rel = currentShader != 0 && assets
                        ? assets->GetMetadata(currentShader).FilePath.generic_string()
                        : data.CustomShader;
                    const std::string url = "file:///" + std::filesystem::absolute(Project::GetActiveAssetDirectory() / rel).generic_string();
                    SDL_OpenURL(url.c_str());
                }).Tooltip("Open .slang file in external code editor");
                shRow->AddChild(openExtBtn);
            }
            cur->AddRow("Material Shader", shRow);

            for (int p = 0; p < MaterialCustomParameterCount; ++p)
                cur->AddColor4("Parameter " + std::to_string(p + 1), &data.CustomParameters[p], notifySaved);
            addTextureSlot("Custom Tex 1 (sRGB)", data.CustomTexture1.Path);
            addTextureSlot("Custom Tex 2 (lin)", data.CustomTexture2.Path);
        }

        // Material Graph / Surface Shader section (step 4 & step 5)
        {
            use("Surface Graph / Shader");
            if (!sections)
                cur->AddSubheader("Surface Graph / Shader");
            auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
            AssetHandle currentGraph = 0;
            if (assets && !data.SurfaceGraph.empty())
            {
                currentGraph = assets->FindHandleByPath(data.SurfaceGraph, AssetType::MaterialGraph);
                if (currentGraph == 0)
                    currentGraph = assets->FindHandleByPath(data.SurfaceGraph, AssetType::MaterialShader);
            }

            auto grRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            grRow->StyleClass = "FieldRow";
            grRow->WidthMode = NoxUI::UISizeMode::Fill;
            auto pickBtn = NoxUI::Button(TexturePathDisplayName(data.SurfaceGraph));
            pickBtn->AutoIcon = false; // shows the file, not an action
            pickBtn->WidthMode = NoxUI::UISizeMode::Fill;
            pickBtn->FlexWeight = 1.0f;
            pickBtn->TextElide = NoxUI::UITextElide::Middle;
            NoxUI::UIButton* grBtnPtr = pickBtn.Get().get();
            pickBtn->OnClick = [grBtnPtr, currentGraph, assets, &data, notifySavedRebuild]()
            {
                NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
                if (!ctx || !assets)
                    return;
                ShowSearchableAssetPicker(
                    *ctx, grBtnPtr->GetBounds(), "None", currentGraph,
                    CollectAssetPickerOptions({ AssetType::MaterialGraph, AssetType::MaterialShader }),
                    [assets, &data, notifySavedRebuild](AssetHandle picked)
                    {
                        data.SurfaceGraph = picked != 0 ? assets->GetMetadata(picked).FilePath.generic_string() : std::string();
                        notifySavedRebuild();
                    });
            };
            grRow->AddChild(pickBtn);
            const bool isShaderAsset = assets && currentGraph != 0 &&
                                       assets->GetMetadata(currentGraph).Type == AssetType::MaterialShader;
            if (currentGraph != 0 && isShaderAsset)
            {
                auto openExtBtn = NoxUI::Button("Open", [assets, currentGraph]()
                {
                    const std::string rel = assets->GetMetadata(currentGraph).FilePath.generic_string();
                    const std::string url = "file:///" + std::filesystem::absolute(Project::GetActiveAssetDirectory() / rel).generic_string();
                    SDL_OpenURL(url.c_str());
                }).Tooltip("Open .slang file in external code editor");
                grRow->AddChild(openExtBtn);
            }
            else if (currentGraph != 0 && callbacks.OpenAsset)
            {
                auto openBtn = NoxUI::Button("Open", [callbacks, currentGraph]() { callbacks.OpenAsset(currentGraph); });
                grRow->AddChild(openBtn);
            }
            if (!data.SurfaceGraph.empty())
            {
                auto clrBtn = NoxUI::Button("x", [&data, notifySavedRebuild]()
                {
                    data.SurfaceGraph.clear();
                    notifySavedRebuild();
                }).Tooltip("Clear surface graph / shader");
                clrBtn->IconReplacesText = true;
                clrBtn->StyleClasses = { "RowIcon" }; // (a square button of the row's height)
                grRow->AddChild(clrBtn);
            }
            cur->AddRow("Surface Graph", grRow);

            if (!data.SurfaceGraph.empty() && currentGraph != 0 && isShaderAsset)
            {
                cur->AddStatusNote("Hand-written Slang surface() shader active.", "good");
            }
            else if (!data.SurfaceGraph.empty() && currentGraph != 0)
            {
                const Ref<NodeGraphAsset> graphAsset = AssetManager::GetAsset<NodeGraphAsset>(currentGraph);
                const MaterialGraphProgram program = graphAsset ? CompileMaterialGraph(graphAsset->Graph) : MaterialGraphProgram{};
                if (!graphAsset)
                    cur->AddStatusNote("Graph asset not loaded in project Assets.", "warning");
                else if (!program.Valid)
                    cur->AddStatusNote("Graph compile error: " + program.Error, "error");
                else
                {
                    for (const MaterialGraphParameter& param : program.Parameters)
                    {
                        if (param.Name.starts_with('#'))
                            continue;
                        const bool isTex = (param.Type == MaterialGraphParameter::Kind::Texture);
                        auto it = std::find_if(data.GraphParameters.begin(), data.GraphParameters.end(), [&](const MaterialGraphParameterValue& v)
                        {
                            return v.Name == param.Name && v.IsTexture == isTex;
                        });
                        const bool overridden = (it != data.GraphParameters.end());

                        auto paramRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                        paramRow->StyleClass = "FieldRow";
                        paramRow->WidthMode = NoxUI::UISizeMode::Fill;
                        paramRow->VAlign = NoxUI::UIAlignment::Center;
                        auto ovCb = NoxUI::CheckBox("", overridden, [assets, &data, param, isTex, notifySavedRebuild](bool next)
                        {
                            auto found = std::find_if(data.GraphParameters.begin(), data.GraphParameters.end(), [&](const MaterialGraphParameterValue& v)
                            {
                                return v.Name == param.Name && v.IsTexture == isTex;
                            });
                            if (next && found == data.GraphParameters.end())
                            {
                                MaterialGraphParameterValue added;
                                added.Name = param.Name;
                                added.IsTexture = isTex;
                                added.Value = param.Default;
                                if (isTex && param.DefaultTexture != 0 && AssetManager::IsAssetHandleValid(param.DefaultTexture) && assets)
                                    added.Texture = assets->GetMetadata(param.DefaultTexture).FilePath.generic_string();
                                data.GraphParameters.push_back(std::move(added));
                            }
                            else if (!next && found != data.GraphParameters.end())
                            {
                                data.GraphParameters.erase(found);
                            }
                            notifySavedRebuild();
                        }).Tooltip("Checked: override graph default");
                        paramRow->AddChild(ovCb);

                        if (isTex)
                        {
                            if (overridden)
                            {
                                const AssetHandle texHandle = assets ? assets->FindHandleByPath(it->Texture, AssetType::Texture2D) : AssetHandle(0);
                                auto texBtn = NoxUI::Button(TexturePathDisplayName(it->Texture));
                                texBtn->AutoIcon = false; // shows the file, not an action
                                texBtn->WidthMode = NoxUI::UISizeMode::Fill;
                                texBtn->FlexWeight = 1.0f;
                                NoxUI::UIButton* tbPtr = texBtn.Get().get();
                                texBtn->OnClick = [tbPtr, texHandle, assets, &data, paramName = param.Name, notifySavedRebuild]()
                                {
                                    NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
                                    if (!ctx || !assets) return;
                                    ShowSearchableAssetPicker(*ctx, tbPtr->GetBounds(), "None", texHandle,
                                        CollectAssetPickerOptions({ AssetType::Texture2D }),
                                        [assets, &data, paramName, notifySavedRebuild](AssetHandle h)
                                        {
                                            for (auto& gp : data.GraphParameters)
                                            {
                                                if (gp.Name == paramName && gp.IsTexture)
                                                {
                                                    gp.Texture = h != 0 ? assets->GetMetadata(h).FilePath.generic_string() : std::string();
                                                    break;
                                                }
                                            }
                                            notifySavedRebuild();
                                        });
                                };
                                paramRow->AddChild(texBtn);
                            }
                            else
                            {
                                auto lbl = NoxUI::Label(AssetDisplayName(param.DefaultTexture) + " (default)");
                                lbl->StyleClass = "InspectorNote";
                                paramRow->AddChild(lbl);
                            }
                        }
                        else if (param.Type == MaterialGraphParameter::Kind::Scalar)
                        {
                            auto drag = NoxUI::MakeUI<NoxUI::UIDragScalar>(overridden ? it->Value.x : param.Default.x, 0.01f,
                                [&data, paramName = param.Name, overridden, notifySaved](float v)
                                {
                                    if (!overridden) return;
                                    for (auto& gp : data.GraphParameters)
                                    {
                                        if (gp.Name == paramName && !gp.IsTexture)
                                        {
                                            gp.Value.x = v;
                                            break;
                                        }
                                    }
                                    notifySaved();
                                });
                            drag->WidthMode = NoxUI::UISizeMode::Fill;
                            drag->FlexWeight = 1.0f;
                            drag->SetEnabled(overridden);
                            paramRow->AddChild(drag);
                        }
                        else
                        {
                            auto col = NoxUI::MakeUI<NoxUI::UIColorEdit>(cur->Context, overridden ? it->Value : param.Default,
                                [&data, paramName = param.Name, overridden, notifySaved](const NoxUI::UIColor& v)
                                {
                                    if (!overridden) return;
                                    for (auto& gp : data.GraphParameters)
                                    {
                                        if (gp.Name == paramName && !gp.IsTexture)
                                        {
                                            gp.Value = v;
                                            break;
                                        }
                                    }
                                    notifySaved();
                                });
                            col->WidthMode = NoxUI::UISizeMode::Fill;
                            col->FlexWeight = 1.0f;
                            col->SetEnabled(overridden);
                            paramRow->AddChild(col);
                        }
                        cur->AddRow(param.Name, paramRow);
                    }
                }
            }
        }
    }
}
