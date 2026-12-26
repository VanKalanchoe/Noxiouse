#include <limits>
#include "InspectorPanel.h"

#include "EditorSelection.h"
#include "Panels/RendererSettingsPanel.h"
#include <NoxUI/Widgets/UIPropertyRows.h>
#include "NoxCore/Core/Application.h"
#include "InspectorWidgets.h"
#include "NoxCore/Utils/Utils.h"
#include <NoxUI/Widgets/UIPickerField.h>
#include "Panels/AssetPreviewRenderer.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <type_traits>

#include <glm/gtc/constants.hpp>
#include <SDL3/SDL_mouse.h>

#include "NoxCore/Animation/AnimationSequence.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Asset/Material.h"
#include "NoxCore/Asset/MaterialSerializer.h"
#include "NoxCore/Asset/VfxAsset.h"
#include "NoxCore/Navigation/NavWorld.h"
#include "NoxCore/Renderer/DynamicMesh.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Renderer/MaterialGraph.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/EntityBounds.h"
#include "NoxCore/Scene/MaterialVariants.h"
#include "NoxCore/Scene/ModelInstance.h"
#include "NoxCore/Scene/Prefab.h"
#include "NoxCore/Scene/PrefabInstance.h"
#include "NoxCore/Scripting/IScriptBackend.h"
#include "NoxCore/Scripting/ScriptEngine.h"
#include "NoxCore/Voxel/VoxelEdits.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"
#include "VoxelBrushTool.h"
#include "Panels/Inspector2D.h"
#include "SplineEditTool.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIPopup.h>
#include <NoxUI/Layout/UITabPanel.h>
#include <NoxUI/Layout/UIWrapBox.h>
#include <NoxUI/Widgets/UIModal.h>
#include <NoxUI/Widgets/UICheckBox.h>
#include <NoxUI/Widgets/UIColorPicker.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIDropdown.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include <NoxUI/Widgets/UISeparator.h>
#include <NoxUI/Widgets/UISlider.h>
#include <NoxUI/Widgets/UITextInput.h>
#include <NoxUI/Widgets/UIVectorEdit.h>

namespace Nox
{
    namespace
    {
        int64_t ReadEnumFieldValue(const FieldDesc& field, const void* instance)
        {
            if (field.Size == 1)      return static_cast<int64_t>(field.ConstRef<uint8_t>(instance));
            if (field.Size == 2)      return static_cast<int64_t>(field.ConstRef<uint16_t>(instance));
            if (field.Size == 4)      return static_cast<int64_t>(field.ConstRef<int32_t>(instance));
            if (field.Size == 8)      return field.ConstRef<int64_t>(instance);
            return 0;
        }

        void WriteEnumFieldValue(const FieldDesc& field, void* instance, int64_t value)
        {
            if (field.Size == 1)      field.Ref<uint8_t>(instance) = static_cast<uint8_t>(value);
            else if (field.Size == 2) field.Ref<uint16_t>(instance) = static_cast<uint16_t>(value);
            else if (field.Size == 4) field.Ref<int32_t>(instance) = static_cast<int32_t>(value);
            else if (field.Size == 8) field.Ref<int64_t>(instance) = value;
        }

        std::string FormatReflectedReadonlyValue(const FieldDesc& field, const void* instance)
        {
            switch (field.Kind)
            {
            case FieldKind::Bool:        return field.ConstRef<bool>(instance) ? "True" : "False";
            case FieldKind::Int32:       return std::to_string(field.ConstRef<int32_t>(instance));
            case FieldKind::UInt32:      return std::to_string(field.ConstRef<uint32_t>(instance));
            case FieldKind::Int64:       return std::to_string(field.ConstRef<int64_t>(instance));
            case FieldKind::UInt64:      return std::to_string(field.ConstRef<uint64_t>(instance));
            case FieldKind::Float:
            {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.3f", field.ConstRef<float>(instance));
                return buf;
            }
            case FieldKind::Double:
            {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.4f", field.ConstRef<double>(instance));
                return buf;
            }
            case FieldKind::String:      return field.ConstRef<std::string>(instance);
            case FieldKind::AssetHandle: return AssetDisplayName(field.ConstRef<AssetHandle>(instance), "None");
            case FieldKind::EntityUUID:  return std::to_string(static_cast<uint64_t>(field.ConstRef<UUID>(instance)));
            case FieldKind::IVec2:
            {
                const glm::ivec2 value = field.ConstRef<glm::ivec2>(instance);
                return std::to_string(value.x) + ", " + std::to_string(value.y);
            }
            case FieldKind::Enum:
            {
                const int64_t raw = ReadEnumFieldValue(field, instance);
                if (field.Enum)
                {
                    if (const EnumEntry* entry = field.Enum->FindByValue(raw))
                        return entry->DisplayName.empty() ? entry->Name : entry->DisplayName;
                }
                return std::to_string(raw);
            }
            default: return {};
            }
        }

        bool MatchesFilter(const std::string& filterLower, const std::string& haystack);

        void CopyReflectedFieldValue(const FieldDesc& field, const void* srcInstance, void* dstInstance)
        {
            if (!srcInstance || !dstInstance)
                return;
            if (field.Kind == FieldKind::String)
            {
                field.Ref<std::string>(dstInstance) = field.ConstRef<std::string>(srcInstance);
            }
            else if (field.Kind == FieldKind::Struct)
            {
                if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId))
                {
                    for (const FieldDesc& sub : nested->Fields)
                        CopyReflectedFieldValue(sub, field.ConstPtr(srcInstance), field.Ptr(dstInstance));
                }
            }
            else if (field.Size > 0)
            {
                std::memcpy(field.Ptr(dstInstance), field.ConstPtr(srcInstance), field.Size);
            }
        }

        // Editor-only projections. Serialization, animation and prefab keys keep the original
        // vector fields. Edits, multi-selection and resets operate on just the displayed scalar.
        const TypeDesc* EnvironmentInspector(const TypeDesc* source)
        {
            if (!source || source != TypeRegistry::Get().Find<EnvironmentLightComponent>()) return source;
            static const TypeDesc view = [source]() {
                TypeDesc result = *source;
                result.Fields.clear();
                using Env = EnvironmentLightComponent;
                auto sky = [](const void* ptr) { return static_cast<const Env*>(ptr)->Source == EnvironmentSource::ProceduralSky; };
                auto moon = [sky](const void* ptr) { return sky(ptr) && static_cast<const Env*>(ptr)->Moon; };
                auto clouds = [sky](const void* ptr) { return sky(ptr) && static_cast<const Env*>(ptr)->Clouds; };
                auto manual = [moon](const void* ptr) { return moon(ptr) && !static_cast<const Env*>(ptr)->MoonOppositeSun; };
                for (auto f : source->Fields)
                {
                    const std::string key = f.Name;
                    f.Flags &= ~(FieldFlags::HiddenInInspector | FieldFlags::Slider);
                    f.Category = "Light";
                    auto number = [&](const char* title, float speed, float low, float high, const char* tip) {
                        f.DisplayName = title;
                        f.Tooltip = tip;
                        f.Speed = speed;
                        f.HasMin = f.HasMax = true;
                        f.Min = low;
                        f.Max = high;
                    };
                    if (key == "RadianceScale")
                    {
                        f.Kind = FieldKind::Float;
                        f.Size = sizeof(float);
                        f.Offset += offsetof(glm::vec3, x);
                        number("Intensity", .02f, 0.f, std::numeric_limits<float>::max(), "Ambient lighting multiplier. Stored in Radiance Scale X.");
                    }
                    else if (key == "Source" && f.Enum)
                    {
                        static const EnumDesc choices = [&]() {
                            EnumDesc options = *f.Enum;
                            for (auto& entry : options.Entries)
                                if (entry.Name == "Texture") entry.DisplayName = "HDR Texture";
                            return options;
                        }();
                        f.Enum = &choices;
                    }
                    else if (key == "TexturePath")
                    {
                        f.DisplayName = "Texture";
                        f.Tooltip = "Choose an HDR or DDS environment from the project Assets folder.";
                        f.Flags |= FieldFlags::RebuildsInspector;
                    }
                    else if (key == "Rotation") f.Tooltip = "Degrees around the world Y axis.";
                    else if (key.starts_with("Cloud"))
                    {
                        f.Category = "Clouds";
                        if (key != "Clouds") f.VisibleIf = clouds;
                        if (key == "CloudBottomKm") number("Base Altitude", .01f, 0.f, 90.f, "Cloud base in kilometers.");
                        if (key == "CloudThicknessKm") number("Thickness", .01f, .05f, 20.f, "Cloud layer depth in kilometers.");
                        if (key == "CloudScaleKm") number("Cloud Scale", .05f, .1f, 100.f, "Cloud feature size in kilometers.");
                        if (key == "CloudWind" || key == "CloudOffsetKm")
                        {
                            const bool wind = key == "CloudWind";
                            f.Kind = FieldKind::Float;
                            f.Size = sizeof(float);
                            number(wind ? "Wind X" : "Offset X", wind ? .1f : .01f, -std::numeric_limits<float>::max(),
                                   std::numeric_limits<float>::max(), wind ? "Wind speed in meters per second." : "Cloud offset in kilometers.");
                            f.Name = key + ".X";
                            result.Fields.push_back(f);
                            f.Name = key + ".Z";
                            f.DisplayName = wind ? "Wind Z" : "Offset Z";
                            f.Offset += offsetof(glm::vec2, y);
                        }
                    }
                    else if (key.starts_with("Moon") || key.starts_with("Star"))
                    {
                        f.Category = "Night";
                        if (key == "Moon" || key == "Stars" || key == "MoonOppositeSun") f.Flags |= FieldFlags::RebuildsInspector;
                        if (key.starts_with("Moon") && key != "Moon") f.VisibleIf = moon;
                        if (key == "MoonIntensity")
                        {
                            number("Moon Intensity", .0001f, 0.f, std::numeric_limits<float>::max(), "Illuminance at full moon.");
                            f.Format = "{:.4f}";
                        }
                        if (key == "MoonColor") f.DisplayName = "Moon Color";
                        if (key == "MoonAngularDiameter") number("Angular Diameter", .01f, .01f, 180.f, "Moon diameter in degrees.");
                        if (key == "MoonOppositeSun") f.DisplayName = "Opposite Sun";
                        if (key == "MoonElevation" || key == "MoonAzimuth")
                        {
                            f.VisibleIf = manual;
                            if (key == "MoonElevation") number("Elevation", .5f, -90.f, 90.f, "Degrees above the horizon.");
                            else number("Azimuth", .5f, 0.f, 360.f, "Degrees from positive Z towards positive X.");
                        }
                        if (key == "StarIntensity")
                        {
                            f.VisibleIf = [sky](const void* ptr) { return sky(ptr) && static_cast<const Env*>(ptr)->Stars; };
                            number("Star Intensity", .01f, 0.f, std::numeric_limits<float>::max(), "Brightness after sunset.");
                        }
                    }
                    else if (key == "HeightFog" || key.starts_with("Fog"))
                    {
                        f.Category = "Fog";
                        if (key == "FogSunExponent")
                        {
                            f.VisibleIf = [](const void* ptr) { return static_cast<const Env*>(ptr)->HeightFog; };
                            number("Glow Exponent", .1f, 0.f, 100.f, "Concentrates the fog glow around the sun.");
                        }
                    }
                    else if (key != "Enabled" && key != "Source")
                    {
                        f.Category = "Atmosphere";
                        f.VisibleIf = sky;
                        if (key == "AltitudeKm") number("Altitude", .01f, 0.f, 99.f, "Observer altitude in kilometers.");
                        if (key == "AerialPerspectiveScale") number("Aerial Perspective", .01f, 0.f, 10.f, "The haze on far-away things: 1 as in nature, more is thicker, 0 none. Use 0 in a closed building; the haze is then not computed.");
                        if (key == "SunThroughAtmosphere") f.DisplayName = "Sun Through Atmosphere";
                    }
                    result.Fields.push_back(std::move(f));
                }
                auto order = [](const FieldDesc& f) {
                    if (f.Category == "Light") return f.Name == "Enabled" ? 0 : f.Name == "Source" ? 1 : f.Name == "RadianceScale" ? 2 : 3;
                    return f.Category == "Atmosphere" ? 4 : f.Category == "Clouds" ? 5 : f.Category == "Night" ? 6 : 7;
                };
                std::stable_sort(result.Fields.begin(), result.Fields.end(), [&](const auto& a, const auto& b) { return order(a) < order(b); });
                return result;
            }();
            return &view;
        }

        bool EnvironmentAdvanced(const FieldDesc& field)
        {
            const auto* original = TypeRegistry::Get().Find<EnvironmentLightComponent>()->FindField(field.Name.substr(0, field.Name.find('.')));
            return original && original->HasFlag(FieldFlags::HiddenInInspector);
        }

        bool MatchesFieldFilter(const std::string& filterLower, const FieldDesc& field)
        {
            if (filterLower.empty())
                return true;
            return MatchesFilter(filterLower, field.Label())
                || MatchesFilter(filterLower, field.Name)
                || (!field.Tooltip.empty() && MatchesFilter(filterLower, field.Tooltip))
                || (!field.Category.empty() && MatchesFilter(filterLower, field.Category));
        }

        bool AnyFieldMatchesFilter(const std::string& filterLower, const TypeDesc& desc, const void* instance)
        {
            if (filterLower.empty())
                return true;
            for (const FieldDesc& field : desc.Fields)
            {
                if (field.HasFlag(FieldFlags::HiddenInInspector))
                    continue;
                if (field.VisibleIf && instance && !field.VisibleIf(instance))
                    continue;
                if (field.Kind == FieldKind::Struct)
                {
                    if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId))
                    {
                        const void* nestedInst = instance ? field.ConstPtr(instance) : nullptr;
                        if (AnyFieldMatchesFilter(filterLower, *nested, nestedInst))
                            return true;
                    }
                    continue;
                }
                if (MatchesFieldFilter(filterLower, field))
                    return true;
            }
            return false;
        }

        void PopulateReflectedFields(InspectorCardBuilder& c, const TypeDesc& desc, void* instance, Entity entity, Scene* scene,
                                     const TypeDesc* rootDesc, const std::vector<Entity>& selection,
                                     const std::string& fieldFilterLower, size_t offsetFromRoot = 0, bool showAdvanced = false)
        {
            if (!instance)
                return;

            const bool environment = desc.Name == "EnvironmentLightComponent";
            const bool irradiance = desc.Name == "IrradianceVolumeComponent";
            const bool probe = desc.Name == "ReflectionProbeComponent";
            const bool multiEdit = selection.size() > 1 && rootDesc && rootDesc->EntityOps.Has && rootDesc->EntityOps.Get;
            std::string lastCategory;
            for (const FieldDesc& field : desc.Fields)
            {
                if (field.HasFlag(FieldFlags::HiddenInInspector))
                    continue;
                if (field.VisibleIf && !field.VisibleIf(instance))
                    continue;

                if (field.Kind == FieldKind::Struct)
                {
                    if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId))
                    {
                        if (!fieldFilterLower.empty() && !AnyFieldMatchesFilter(fieldFilterLower, *nested, field.ConstPtr(instance)))
                            continue;
                        if (!field.HasFlag(FieldFlags::FlattenStruct))
                            c.AddSubheader(field.Label(), field.Tooltip);
                        PopulateReflectedFields(c, *nested, field.Ptr(instance), entity, scene, rootDesc,
                                                selection, fieldFilterLower, offsetFromRoot + field.Offset);
                    }
                    continue;
                }

                if (environment && !showAdvanced && fieldFilterLower.empty() && EnvironmentAdvanced(field))
                    continue;
                if (!fieldFilterLower.empty() && !MatchesFieldFilter(fieldFilterLower, field))
                    continue;

                if (!field.Category.empty() && field.Category != lastCategory)
                {
                    if (environment && fieldFilterLower.empty())
                    {
                        auto band = NoxUI::Label(field.Category);
                        band->StyleClass = "EnvironmentBand";
                        band->DrawBackground = true;
                        band->PaddingFromStyle = true;
                        band->WidthMode = NoxUI::UISizeMode::Fill;
                        band->VAlign = NoxUI::UIAlignment::Center;
                        c.Body->AddChild(band);
                    }
                    else c.AddSubheader(field.Category);
                    lastCategory = field.Category;
                }

                const std::string& label = field.Label();

                if (field.HasFlag(FieldFlags::ReadOnly))
                {
                    if (field.Kind == FieldKind::Bool)
                        c.AddReadonly(label, field.ConstRef<bool>(instance) ? "Yes" : "No");
                    else
                        c.AddReadonly(label, FormatReflectedReadonlyValue(field, instance));
                    continue;
                }

                const bool rebuilds = field.HasFlag(FieldFlags::RebuildsInspector);
                std::function<void()> onChange;
                if (field.OnChanged || desc.OnPostEditInstance || (rootDesc && rootDesc->EntityOps.OnPostEdit) || rebuilds || multiEdit)
                {
                    const TypeDesc* localDesc = &desc;
                    const FieldDesc* fieldPtr = &field;
                    const bool isRoot = (&desc == rootDesc);
                    auto mutate = c.OnMutate;
                    onChange = [entity, scene, rootDesc, localDesc, fieldPtr, isRoot, instance, rebuilds, mutate, multiEdit, selection, offsetFromRoot]() mutable
                    {
                        void* targetInst = instance;
                        if (rootDesc && rootDesc->EntityOps.Get && entity)
                        {
                            if (void* rootInst = rootDesc->EntityOps.Get(entity))
                                targetInst = isRoot ? rootInst : static_cast<void*>(static_cast<std::byte*>(rootInst) + offsetFromRoot);
                            else
                                return;
                        }
                        if (fieldPtr->OnChanged)
                            fieldPtr->OnChanged(targetInst);
                        if (localDesc->OnPostEditInstance)
                            localDesc->OnPostEditInstance(targetInst);
                        if (rootDesc && rootDesc->EntityOps.OnPostEdit && scene && entity)
                            rootDesc->EntityOps.OnPostEdit(*scene, entity);

                        // Multi-entity editing: propagate edited field to all other selected entities sharing this component.
                        if (multiEdit && rootDesc && rootDesc->EntityOps.Has && rootDesc->EntityOps.Get)
                        {
                            for (Entity other : selection)
                            {
                                if (!other || other == entity || (scene && scene->IsEntityLocked(other)) || !rootDesc->EntityOps.Has(other))
                                    continue;
                                void* otherRoot = rootDesc->EntityOps.Get(other);
                                if (!otherRoot)
                                    continue;
                                void* otherInst = isRoot ? otherRoot : static_cast<void*>(static_cast<std::byte*>(otherRoot) + offsetFromRoot);
                                CopyReflectedFieldValue(*fieldPtr, targetInst, otherInst);
                                if (fieldPtr->OnChanged)
                                    fieldPtr->OnChanged(otherInst);
                                if (localDesc->OnPostEditInstance)
                                    localDesc->OnPostEditInstance(otherInst);
                                if (rootDesc->EntityOps.OnPostEdit && scene)
                                    rootDesc->EntityOps.OnPostEdit(*scene, other);
                            }
                        }

                        if (rebuilds && mutate)
                            mutate(true);
                    };
                }

                // Whole-number pairs, layer masks, an animation's name (Inspector2D).
                if (Inspector2D::AddField(c, field, rootDesc, entity, scene, [entity, rootDesc, instance, offsetFromRoot]() mutable -> void*
                    {
                        if (!rootDesc || !rootDesc->EntityOps.Get)
                            return instance;
                        void* root = entity ? rootDesc->EntityOps.Get(entity) : nullptr;
                        return root ? static_cast<void*>(static_cast<std::byte*>(root) + offsetFromRoot) : nullptr;
                    }, onChange))
                    continue;

                switch (field.Kind)
                {
                case FieldKind::Bool:
                    c.AddBool(label, &field.Ref<bool>(instance), std::move(onChange), field.Tooltip);
                    break;
                case FieldKind::Int32:
                    c.AddInt32(label, &field.Ref<int32_t>(instance),
                               field.HasMin ? static_cast<int32_t>(field.Min) : 0,
                               field.HasMax ? static_cast<int32_t>(field.Max) : 0,
                               std::move(onChange), field.Tooltip);
                    break;
                case FieldKind::UInt32:
                    if (field.Enum && !field.Enum->Entries.empty())
                    {
                        std::vector<std::string> items;
                        items.reserve(field.Enum->Entries.size());
                        const int64_t currentVal = static_cast<int64_t>(field.ConstRef<uint32_t>(instance));
                        int selectedIdx = 0;
                        for (size_t i = 0; i < field.Enum->Entries.size(); ++i)
                        {
                            const auto& entry = field.Enum->Entries[i];
                            items.push_back(entry.DisplayName.empty() ? entry.Name : entry.DisplayName);
                            if (entry.Value == currentVal)
                                selectedIdx = static_cast<int>(i);
                        }
                        const FieldDesc* fieldPtr = &field;
                        const bool isRoot = (&desc == rootDesc);
                        c.AddEnum(label, std::move(items), selectedIdx,
                                  [entity, rootDesc, fieldPtr, isRoot, instance, cb = std::move(onChange)](int idx) mutable
                                  {
                                      if (!fieldPtr->Enum || idx < 0 || static_cast<size_t>(idx) >= fieldPtr->Enum->Entries.size())
                                          return;
                                      void* targetInst = instance;
                                      if (isRoot && rootDesc && rootDesc->EntityOps.Get)
                                      {
                                          if (!entity)
                                              return;
                                          targetInst = rootDesc->EntityOps.Get(entity);
                                          if (!targetInst)
                                              return;
                                      }
                                      fieldPtr->Ref<uint32_t>(targetInst) = static_cast<uint32_t>(fieldPtr->Enum->Entries[static_cast<size_t>(idx)].Value);
                                      if (cb)
                                          cb();
                                  },
                                  field.Tooltip);
                    }
                    else
                    {
                        c.AddUInt32(label, &field.Ref<uint32_t>(instance),
                                    field.HasMin ? static_cast<uint32_t>(field.Min) : 0u,
                                    field.HasMax ? static_cast<uint32_t>(field.Max) : 0u,
                                    std::move(onChange), field.Tooltip);
                    }
                    break;
                case FieldKind::Float:
                    if (environment && field.Name == "Rotation")
                    {
                        auto* radians = &field.Ref<float>(instance);
                        auto angle = NoxUI::MakeUI<NoxUI::UIDragScalar>(glm::degrees(*radians), .5f,
                            [radians, onChange, mutate = c.OnMutate](float degrees) {
                                *radians = glm::radians(degrees);
                                if (onChange) onChange();
                                if (mutate) mutate(false);
                            });
                        angle->WidthMode = NoxUI::UISizeMode::Fill;
                        angle->Format = "{:.2f}";
                        NoxUI::AppendSync(*angle, [raw = angle.get(), radians]() {
                            if (!raw->IsInteracting()) raw->Value = glm::degrees(*radians);
                        });
                        c.AddRow(label, angle, field.Tooltip);
                    }
                    else if (field.Unit == FieldUnit::Length)
                    {
                        const bool localRadius = irradiance || probe || environment || &desc == TypeRegistry::Get().Find<PointLightComponent>() ||
                                                 &desc == TypeRegistry::Get().Find<SpotLightComponent>() ||
                                                 &desc == TypeRegistry::Get().Find<RectLightComponent>() ||
                                                 &desc == TypeRegistry::Get().Find<DiscLightComponent>();
                        c.AddLength(label, &field.Ref<float>(instance),
                                    irradiance ? WorldUnits::FromMeters(.1f) : environment && field.Name == "FogHeight" ? -std::numeric_limits<float>::max() :
                                        field.HasMin ? static_cast<float>(field.Min) : 0.0f,
                                    localRadius ? std::numeric_limits<float>::max() :
                                        field.HasMax ? static_cast<float>(field.Max) : 0.0f,
                                    "", std::move(onChange), field.Tooltip, localRadius);
                    }
                    else if (field.Unit == FieldUnit::MetersPerSecond)
                    {
                        c.AddLength(label, &field.Ref<float>(instance),
                                    field.HasMin ? static_cast<float>(field.Min) : 0.0f,
                                    field.HasMax ? static_cast<float>(field.Max) : 0.0f,
                                    "/s", std::move(onChange), field.Tooltip);
                    }
                    else if (field.Unit == FieldUnit::MetersPerSecondSquared)
                    {
                        c.AddLength(label, &field.Ref<float>(instance),
                                    field.HasMin ? static_cast<float>(field.Min) : 0.0f,
                                    field.HasMax ? static_cast<float>(field.Max) : 0.0f,
                                    "/s^2", std::move(onChange), field.Tooltip);
                    }
                    else
                    {
                        const char* fmt = field.Format.empty() ? "{:.3f}" : field.Format.c_str();
                        c.AddFloat(label, &field.Ref<float>(instance),
                                   field.Speed,
                                   field.HasMin ? static_cast<float>(field.Min) : 0.0f,
                                   field.HasMax ? static_cast<float>(field.Max) : 0.0f,
                                   fmt, std::move(onChange), field.Tooltip);
                    }
                    if (probe && field.Name == "Intensity" && fieldFilterLower.empty())
                    {
                        auto dimensions = NoxUI::Label("");
                        dimensions->StyleClass = "InspectorReadonly";
                        dimensions->WordWrap = true;
                        dimensions->WidthMode = NoxUI::UISizeMode::Fill;
                        auto update = [raw = Raw(dimensions), entity]() mutable {
                            if (!entity || !entity.HasComponent<ReflectionProbeComponent>() || !entity.HasComponent<WorldTransformComponent>()) return;
                            const auto& e = entity.GetComponent<ReflectionProbeComponent>().Extents;
                            const auto& world = entity.GetComponent<WorldTransformComponent>().WorldMatrix;
                            const glm::vec3 size = 2.f * e * glm::vec3(glm::length(glm::dvec3(world[0])), glm::length(glm::dvec3(world[1])), glm::length(glm::dvec3(world[2])));
                            auto unit = GetLengthUnitInfo(std::max({size.x, size.y, size.z}));
                            raw->Text = std::format("{:.2f} × {:.2f} × {:.2f} {}", size.x / unit.Factor, size.y / unit.Factor, size.z / unit.Factor, unit.Suffix);
                        };
                        update();
                        NoxUI::AppendSync(*dimensions, update);
                        c.AddRow("Full Size", dimensions, "Scaled width, height and depth of the influence box.");
                    }
                    break;
                case FieldKind::Vec2:
                    if (field.Unit == FieldUnit::Length)
                    {
                        auto& v = field.Ref<glm::vec2>(instance);
                        c.AddLength(label + " X", &v.x, 0.0f, 0.0f, "", onChange, field.Tooltip);
                        c.AddLength(label + " Z", &v.y, 0.0f, 0.0f, "", std::move(onChange), field.Tooltip);
                    }
                    else
                    {
                        c.AddVec2(label, &field.Ref<glm::vec2>(instance), field.Speed, std::move(onChange), field.Tooltip);
                    }
                    break;
                case FieldKind::Vec3:
                    if (probe || irradiance)
                    {
                        const bool offset = field.Name == "CaptureOffset";
                        auto axes = [&]<class Component>(glm::vec3 Component::*member) {
                            const auto& vector = static_cast<Component*>(instance)->*member;
                            const auto unit = GetLengthUnitInfo(std::max({std::abs(vector.x), std::abs(vector.y), std::abs(vector.z)}));
                            auto edit = NoxUI::MakeUI<NoxUI::UIVectorEdit>(3, glm::vec4(vector / unit.Factor, 0.f), unit.Meters ? .05f : 5.f);
                            auto apply = [member, selection, entity, scene, mutate = c.OnMutate](int axis, float value) {
                                auto set = [&](Entity e) {
                                    if (e && e.HasComponent<Component>() && !scene->IsEntityLocked(e))
                                        (e.GetComponent<Component>().*member)[axis] = value;
                                };
                                if (selection.size() > 1) for (Entity e : selection) set(e);
                                else set(entity);
                                if (mutate) mutate(false);
                            };
                            edit->OnAxisChanged = [apply, unit](int axis, float value) { apply(axis, value * unit.Factor); };
                            for (int j = 0; j < 3; ++j)
                            {
                                auto* axis = edit->Axis(j);
                                axis->StyleClasses.emplace_back("TransformAxis");
                                if (!offset)
                                {
                                    axis->Min = WorldUnits::FromMeters(.001f) / unit.Factor;
                                    axis->Max = std::numeric_limits<float>::max();
                                }
                                axis->ResetOnPrefixClick = true;
                                axis->OnPrefixClick = [apply, member, j]() { apply(j, (Component{}.*member)[j]); };
                            }
                            auto sync = [raw = edit.get(), member, entity, selection, unit]() mutable {
                                if (!entity || !entity.HasComponent<Component>() || raw->IsEditing()) return;
                                const auto& value = entity.GetComponent<Component>().*member;
                                for (int j = 0; j < 3; ++j)
                                    raw->Axis(j)->Mixed = std::any_of(selection.begin(), selection.end(), [&](Entity e) {
                                        return e && e.HasComponent<Component>() && (e.GetComponent<Component>().*member)[j] != value[j];
                                    });
                                raw->SetValue(glm::vec4(value / unit.Factor, 0.f), false);
                            };
                            sync();
                            NoxUI::AppendSync(*edit, sync);
                            NoxUI::UIPropertyRows rows(c.Body, c.Context);
                            auto style = rows.GetStyle();
                            style.Variant = "transform";
                            rows.SetStyle(style);
                            rows.Row(label, edit, field.Tooltip + " (" + unit.Suffix + ")");
                        };
                        if (irradiance) axes(&IrradianceVolumeComponent::Extents);
                        else axes(offset ? &ReflectionProbeComponent::CaptureOffset : &ReflectionProbeComponent::Extents);
                    }
                    else if (field.Unit == FieldUnit::Length)
                        c.AddLengthVec3(label, &field.Ref<glm::vec3>(instance), std::move(onChange), field.Tooltip);
                    else
                        c.AddVec3(label, &field.Ref<glm::vec3>(instance), field.Speed, std::move(onChange), field.Tooltip);
                    break;
                case FieldKind::IVec3:
                {
                    const FieldDesc* fieldPtr = &field;
                    const bool isRoot = (&desc == rootDesc);
                    const glm::ivec3 initial = field.ConstRef<glm::ivec3>(instance);
                    auto mutate = c.OnMutate;
                    auto ivecEdit = NoxUI::MakeUI<NoxUI::UIVectorEdit>(
                        3, glm::vec4(glm::vec3(initial), 0.0f), 1.0f,
                        [entity, rootDesc, fieldPtr, isRoot, instance, cb = std::move(onChange), mutate](const glm::vec4& v) mutable
                        {
                            void* targetInst = instance;
                            if (isRoot && rootDesc && rootDesc->EntityOps.Get)
                            {
                                if (!entity)
                                    return;
                                targetInst = rootDesc->EntityOps.Get(entity);
                                if (!targetInst)
                                    return;
                            }
                            fieldPtr->Ref<glm::ivec3>(targetInst) = glm::ivec3(glm::round(glm::vec3(v)));
                            if (cb)
                                cb();
                            if (mutate)
                                mutate(false);
                        });
                    c.AddRow(label, ivecEdit, field.Tooltip);
                    NoxUI::AppendSync(*Raw(ivecEdit), [ivecEdit = Raw(ivecEdit), entity, rootDesc, fieldPtr, isRoot, instance]() mutable
                    {
                        if (ivecEdit->IsEditing())
                            return;
                        const void* targetInst = instance;
                        if (isRoot && rootDesc && rootDesc->EntityOps.GetConst)
                        {
                            if (!entity)
                                return;
                            targetInst = rootDesc->EntityOps.GetConst(entity);
                            if (!targetInst)
                                return;
                        }
                        const glm::ivec3 cur = fieldPtr->ConstRef<glm::ivec3>(targetInst);
                        ivecEdit->SetValue(glm::vec4(glm::vec3(cur), 0.0f), false);
                    });
                    break;
                }
                case FieldKind::Color3:
                    c.AddColor3(label, &field.Ref<glm::vec3>(instance), std::move(onChange));
                    break;
                case FieldKind::Color4:
                    c.AddColor4(label, &field.Ref<glm::vec4>(instance), std::move(onChange));
                    break;
                case FieldKind::String:
                    if ((environment && field.Name == "TexturePath") || (probe && field.Name == "CubemapPath"))
                    {
                        const auto& path = field.ConstRef<std::string>(instance);
                        auto picker = NoxUI::MakeUI<NoxUI::UIPickerField>(std::filesystem::path(path).filename().string());
                        picker->ShowTile = false;
                        picker->OnOpen = [entity, scene, probe, onChange, anchor = std::make_shared<int>(0)](const NoxUI::UIRect&) {
                            Utility::OpenFileAsync("Environment map\0hdr;dds\0", [entity, scene, probe, onChange, alive = std::weak_ptr<int>(anchor)](std::string chosen) mutable {
                                if (alive.expired() || chosen.empty() || !Project::GetActive() || !entity ||
                                    scene->IsEntityLocked(entity)) return;
                                if (probe ? !entity.HasComponent<ReflectionProbeComponent>() : !entity.HasComponent<EnvironmentLightComponent>()) return;
                                std::error_code ec;
                                const auto relative = std::filesystem::relative(chosen, Project::GetActiveAssetDirectory(), ec);
                                const auto ext = ToLowerStr(relative.extension().string());
                                if (ec || relative.empty() || *relative.begin() == ".." || (ext != ".hdr" && ext != ".dds"))
                                {
                                    if (auto* ui = NoxUI::UIContext::GetCurrent())
                                        NoxUI::UIModal::ShowCustom(*ui, "Environment texture", NoxUI::Label("Choose an HDR or DDS file inside the project Assets folder."), {{"Close", {}}}, 520.f);
                                    return;
                                }
                                if (probe)
                                {
                                    auto& component = entity.GetComponent<ReflectionProbeComponent>();
                                    component.CubemapPath = relative.generic_string();
                                    ++component.Revision;
                                }
                                else entity.GetComponent<EnvironmentLightComponent>().TexturePath = relative.generic_string();
                                if (onChange) onChange();
                            });
                        };
                        c.AddRow(label, picker, path.empty() ? field.Tooltip : path);
                        break;
                    }
                    c.AddString(label, &field.Ref<std::string>(instance), field.Placeholder, std::move(onChange), field.Tooltip);
                    break;
                case FieldKind::Enum:
                    if (field.Enum && !field.Enum->Entries.empty())
                    {
                        std::vector<std::string> items;
                        items.reserve(field.Enum->Entries.size());
                        const int64_t currentVal = ReadEnumFieldValue(field, instance);
                        int selectedIdx = 0;
                        for (size_t i = 0; i < field.Enum->Entries.size(); ++i)
                        {
                            const auto& entry = field.Enum->Entries[i];
                            items.push_back(entry.DisplayName.empty() ? entry.Name : entry.DisplayName);
                            if (entry.Value == currentVal)
                                selectedIdx = static_cast<int>(i);
                        }
                        const FieldDesc* fieldPtr = &field;
                        const bool isRoot = (&desc == rootDesc);
                        c.AddEnum(label, std::move(items), selectedIdx,
                                  [entity, rootDesc, fieldPtr, isRoot, instance, cb = std::move(onChange)](int idx) mutable
                                  {
                                      if (!fieldPtr->Enum || idx < 0 || static_cast<size_t>(idx) >= fieldPtr->Enum->Entries.size())
                                          return;
                                      void* targetInst = instance;
                                      if (isRoot && rootDesc && rootDesc->EntityOps.Get)
                                      {
                                          if (!entity)
                                              return;
                                          targetInst = rootDesc->EntityOps.Get(entity);
                                          if (!targetInst)
                                              return;
                                      }
                                      WriteEnumFieldValue(*fieldPtr, targetInst, fieldPtr->Enum->Entries[static_cast<size_t>(idx)].Value);
                                      if (cb)
                                          cb();
                                  },
                                  field.Tooltip);
                    }
                    break;
                case FieldKind::AssetHandle:
                {
                    const FieldDesc* fieldPtr = &field;
                    const bool isRoot = (&desc == rootDesc);
                    const char* emptyText = field.EmptyAssetText.empty() ? "None" : field.EmptyAssetText.c_str();
                    c.AddAssetSlot(label, field.ConstRef<AssetHandle>(instance), field.AssetTypes,
                                   [entity, rootDesc, fieldPtr, isRoot, instance, cb = std::move(onChange)](AssetHandle handle) mutable
                                   {
                                       void* targetInst = instance;
                                       if (isRoot && rootDesc && rootDesc->EntityOps.Get)
                                       {
                                           if (!entity)
                                               return;
                                           targetInst = rootDesc->EntityOps.Get(entity);
                                           if (!targetInst)
                                               return;
                                       }
                                       fieldPtr->Ref<AssetHandle>(targetInst) = handle;
                                       if (cb)
                                           cb();
                                   },
                                   emptyText);
                    break;
                }
                case FieldKind::Struct:
                    break;
                default:
                    c.AddReadonly(label, FormatReflectedReadonlyValue(field, instance));
                    break;
                }
            }
        }

        // An override's value as text, asset handles shown as the asset's file name.
        std::string PrettyOverrideValue(const std::string& text)
        {
            std::string result;
            for (size_t i = 0; i < text.size();)
            {
                if (!std::isdigit(static_cast<unsigned char>(text[i])))
                {
                    result += text[i++];
                    continue;
                }
                size_t end = i;
                while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end])))
                    ++end;
                const std::string digits = text.substr(i, end - i);
                i = end;
                if (digits.size() >= 10 && digits.size() <= 20)
                {
                    const AssetHandle handle(std::strtoull(digits.c_str(), nullptr, 10));
                    if (handle != 0 && AssetManager::IsAssetHandleValid(handle))
                    {
                        result += AssetDisplayName(handle);
                        continue;
                    }
                }
                result += digits;
            }
            return result.size() > 120 ? result.substr(0, 117) + "..." : result;
        }
    }

    namespace
    {
        using CardBuilder = InspectorCardBuilder;

        bool MatchesFilter(const std::string& filterLower, const std::string& haystack)
        {
            if (filterLower.empty())
                return true;
            return ToLowerStr(haystack).find(filterLower) != std::string::npos;
        }

        uint64_t MixHash(uint64_t h, uint64_t v)
        {
            h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
            return h;
        }

        uint64_t HashText(std::string_view text)
        {
            uint64_t h = 0xcbf29ce484222325ull;
            for (unsigned char c : text)
            {
                h ^= c;
                h *= 0x100000001b3ull;
            }
            return h;
        }

        template <typename Collider>
        bool FitColliderToMesh(Entity entity, Collider& collider)
        {
            glm::vec3 lowest, highest;
            if (!ComputeLocalMeshBounds(entity, lowest, highest))
                return false;
            const glm::vec3 half = glm::max((highest - lowest) * 0.5f, glm::vec3(WorldUnits::FromMeters(0.001f)));
            const glm::vec3 center = (highest + lowest) * 0.5f;
            glm::vec3 scale(1.0f);
            if (entity.HasComponent<WorldTransformComponent>())
            {
                const glm::dmat4& world = entity.GetComponent<WorldTransformComponent>().WorldMatrix;
                scale = glm::vec3(glm::length(glm::dvec3(world[0])), glm::length(glm::dvec3(world[1])), glm::length(glm::dvec3(world[2])));
            }
            const float flat = std::max(half.x, half.z);
            if constexpr (std::is_same_v<Collider, BoxCollider3DComponent>)
                collider.HalfExtents = half;
            else if constexpr (std::is_same_v<Collider, SphereCollider3DComponent>)
                collider.Radius = std::max({ half.x, half.y, half.z });
            else if constexpr (std::is_same_v<Collider, CapsuleCollider3DComponent>)
            {
                collider.Radius = flat;
                collider.BottomRadius = 0.0f;
                collider.HalfHeight = std::max(half.y - flat, WorldUnits::FromMeters(0.001f));
            }
            else if constexpr (std::is_same_v<Collider, CylinderCollider3DComponent>)
            {
                collider.Radius = flat;
                collider.BottomRadius = 0.0f;
                collider.HalfHeight = half.y;
            }
            collider.Offset = center * scale;
            return true;
        }
    }

    namespace
    {
        Ref<NoxUI::UIButton> InspectorAction(const char* icon, const std::string& tip, std::function<void()> run)
        {
            auto b = NoxUI::MakeUI<NoxUI::UIButton>("", std::move(run));
            b->StyleClasses = { "InspectorAction" };
            b->VAlign = NoxUI::UIAlignment::Center;
            b->AutoIcon = false;
            b->Icon = icon;
            b->Tooltip = tip;
            return b;
        }

        void SetMarked(NoxUI::UIButton& b, bool value)
        {
            if ((b.StyleClasses.size() > 1) == value) return;
            b.StyleClasses.resize(1);
            if (value) b.StyleClasses.emplace_back("InspectorChosen");
        }

        template<class... Ts>
        const void* InspectorDefaults(const TypeDesc* desc, ComponentGroup<Ts...>)
        {
            auto get = [desc]<class T>() -> const void* {
                if constexpr (std::is_default_constructible_v<T>)
                    if (TypeRegistry::Get().Find<T>() == desc)
                    {
                        static const T initial{};
                        return &initial;
                    }
                return nullptr;
            };
            const void* result = nullptr;
            ((result = result ? result : get.template operator()<Ts>()), ...);
            return result;
        }

        bool EditableField(const FieldDesc& f)
        {
            return f.Kind != FieldKind::Struct && !(f.Flags & (FieldFlags::Transient | FieldFlags::HiddenInInspector | FieldFlags::ReadOnly));
        }

        std::string InspectorValue(const FieldDesc& f, const void* data)
        {
            if (f.Kind == FieldKind::String) return f.ConstRef<std::string>(data);
            return std::string(static_cast<const char*>(f.ConstPtr(data)), f.Size);
        }

        void ConfirmInspector(const std::string& title, const std::string& text, std::function<void()> run)
        {
            auto label = NoxUI::MakeUI<NoxUI::UILabel>(text, 16.f);
            label->WordWrap = true;
            if (auto* ctx = NoxUI::UIContext::GetCurrent())
                NoxUI::UIModal::ShowCustom(*ctx, title, label, {{"Cancel", {}}, {title, std::move(run), true}}, 480.f);
        }

        void InspectorPicker(NoxUI::UIContext& context, const NoxUI::UIRect& anchor,
                             std::vector<NoxUI::UIMenuItem> items, const std::string& hint)
        {
            auto query = NoxUI::MakeUI<NoxUI::UITextInput>("", hint);
            query->WidthMode = NoxUI::UISizeMode::Fill;
            auto list = NoxUI::MakeUI<NoxUI::UIScrollView>();
            list->WidthMode = list->HeightMode = NoxUI::UISizeMode::Fill;
            auto popup = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 8.f);
            popup->WidthMode = popup->HeightMode = NoxUI::UISizeMode::Fixed;
            popup->FixedSize = {332.f, std::min(460.f, 72.f + 36.f * items.size())};
            popup->Padding = NoxUI::UIThickness::All(10.f);
            popup->StyleClass = "InspectorSection";
            popup->InlineStyle.FillToken = "PanelSurface";
            popup->DrawBackground = true;
            popup->AddChild(query);
            popup->AddChild(list);
            auto first = std::make_shared<std::function<void()>>();
            query->OnChanged = [items = std::move(items), list, first, &context](const std::string& text) {
                list->ClearChildren();
                list->ScrollOffsetY = 0;
                *first = {};
                const auto filter = ToLowerStr(text);
                auto append = [&](const auto& entry) {
                    if (entry.IsSeparator || entry.Label.empty() || !entry.OnTrigger) return;
                    auto run = [&context, action = entry.OnTrigger]() { context.ClearOverlay(); action(); };
                    auto button = NoxUI::MakeUI<NoxUI::UIButton>(entry.Label, run);
                    button->SetEnabled(entry.Enabled);
                    button->WidthMode = NoxUI::UISizeMode::Fill;
                    button->AlignStart = true;
                    button->Icon = ComponentCardIcon(entry.Label);
                    button->StyleClasses = { "InspectorNav" };
                    button->Tooltip = entry.Enabled ? entry.Tooltip : "Already attached to this entity";
                    list->AddChild(button);
                    if (entry.Enabled && !*first) *first = run;
                };
                for (auto& item : items)
                {
                    if (item.SubItems.empty())
                    {
                        if (MatchesFilter(filter, item.Label)) append(item);
                        continue;
                    }
                    bool heading = false;
                    for (auto& entry : item.SubItems)
                    {
                        if (!MatchesFilter(filter, item.Label + " " + entry.Label)) continue;
                        if (!heading)
                        {
                            auto group = NoxUI::MakeUI<NoxUI::UILabel>(item.Label, 14.f);
                            group->StyleClass = "InspectorMeta";
                            list->AddChild(group);
                            heading = true;
                        }
                        append(entry);
                    }
                }
                if (list->GetChildren().empty())
                    list->AddChild(NoxUI::MakeUI<NoxUI::UILabel>("No matching components", 14.f));
            };
            query->OnSubmit = [first](const std::string&) { auto run = *first; if (run) run(); };
            query->OnChanged("");
            NoxUI::UIPopup::Show(context, anchor, popup, true);
            context.SetFocus(query.get());
        }
    }

    void InspectorPanel::SyncHeader()
    {
        if (!m_TabActions || !m_Root) return;
        NoxUI::UIStackBox* bar = nullptr;
        for (auto* parent = m_Root->GetParent(); parent; parent = parent->GetParent())
            if (auto* panel = dynamic_cast<NoxUI::UITabPanel*>(parent))
            {
                bar = panel->GetTabBar().get();
                break;
            }
        if (bar && m_TabActions->GetParent() != bar)
            bar->AddChild(m_TabActions);
        m_TabActions->Visible = m_Root->Visible;
        m_Pin->SetEnabled(bool(m_Primary) && !m_ReturnScene);
        m_Pin->Icon = m_Pinned ? "lucide:lock" : "lucide:lock-open";
        m_Pin->Tooltip = m_Pinned ? "Unlock and follow selection" : "Lock Inspector to selection";
        SetMarked(*m_Pin, m_Pinned);
        SetMarked(*m_Star, m_FavoritesOnly);
        SetMarked(*m_Changed, m_ModifiedOnly);
        SetMarked(*m_Jump, !m_Isolate.empty());
        m_Advanced->Visible = m_Primary && m_Primary.HasComponent<EnvironmentLightComponent>();
        SetMarked(*m_Advanced, m_Options.Map["Advanced"]);
        m_Jump->Visible = true;
    }

    void InspectorPanel::InspectComponent(std::string title)
    {
        m_Isolate = std::move(title);
        if (!m_Isolate.empty()) m_ExpandedCards.Map[m_Isolate] = true;
        m_Filter.clear();
        m_FilterBar->SetQuery("");
        m_FavoritesOnly = m_ModifiedOnly = false;
        m_ScrollView->ScrollOffsetY = 0;
        m_Dirty = true;
    }

    void InspectorPanel::ShowJump()
    {
        if (auto* ctx = NoxUI::UIContext::GetCurrent())
        {
            std::vector<NoxUI::UIMenuItem> entries = {{"All components", "", [this]() { InspectComponent(""); }}};
            for (const auto& title : m_Components)
                entries.push_back({title, "", [this, title]() { InspectComponent(title); }});
            InspectorPicker(*ctx, m_Jump->GetBounds(), std::move(entries), "Jump to component");
        }
    }

    void InspectorPanel::ShowOptions()
    {
        auto* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx) return;
        auto expand = [this](bool open) {
            for (const auto& title : m_Components) m_ExpandedCards.Map[title] = open;
            InspectComponent("");
        };
        auto view = [this](bool nav) {
            m_Options.Map["Navigator"] = nav;
            InspectComponent("");
        };
        const bool nav = m_Options.Map["Navigator"];
        std::vector<NoxUI::UIMenuItem> choices{
            {"Stack", "", [view]() { view(false); }, false, true, !nav},
            {"Navigator", "", [view]() { view(true); }, false, true, nav},
            {"", "", {}, true},
            {"Material Rows", "", [this]() { m_Options.Map["FocusedMaterial"] = false; m_Dirty = true; }, false, true, !m_Options.Map["FocusedMaterial"]},
            {"Focused Material", "", [this]() { m_Options.Map["FocusedMaterial"] = true; m_Dirty = true; }, false, true, m_Options.Map["FocusedMaterial"]},
            {"", "", {}, true},
            {"Compact asset rows", "", [this]() { m_Options.Map["CompactAssets"] = !m_Options.Map["CompactAssets"]; m_Dirty = true; }, false, true, m_Options.Map["CompactAssets"]},
            {"Show Advanced", "", [this]() { m_Options.Map["Advanced"] = !m_Options.Map["Advanced"]; m_Dirty = true; }, false, true, m_Options.Map["Advanced"]},
            {"Expand All", "", [expand]() { expand(true); }},
            {"Collapse All", "", [expand]() { expand(false); }},
            {"Clear Filters", "", [this]() { InspectComponent(""); }},
            {"", "", {}, true},
            {"Preview All Components", "", [this]() { ToggleComponentReview(); }, false, bool(m_Context), bool(m_ReturnScene)}
        };
        NoxUI::UIMenuPopup::ShowPopupMenu(*ctx, m_TabActions->GetBounds(), std::move(choices), true);
    }

    InspectorPanel::InspectorPanel() = default;
    InspectorPanel::~InspectorPanel() = default;

    const Ref<NoxUI::UIElement>& InspectorPanel::BuildUI()
    {
        m_ActiveSwitch = CreateSwitch(true, [this](bool active)
        {
            if (!m_Primary || !m_Context)
                return;
            if (m_Context->IsEntityLocked(m_Primary))
            {
                m_ActiveSwitch->SetChecked(!m_Primary.HasComponent<InactiveComponent>());
                return;
            }
            if (active && m_Primary.HasComponent<InactiveComponent>())
                m_Primary.RemoveComponent<InactiveComponent>();
            else if (!active && !m_Primary.HasComponent<InactiveComponent>())
                m_Primary.AddComponent<InactiveComponent>();
            NotifyMutated(true);
        });
        m_ActiveSwitch->Tooltip = "Active. Off: no rendering, physics, animation or scripts.";
        m_ActiveSwitch->VAlign = NoxUI::UIAlignment::Center;

        m_NameInput = NoxUI::MakeUI<NoxUI::UITextInput>("", "Entity Name");
        m_NameInput->WidthMode = NoxUI::UISizeMode::Fill;
        m_NameInput->FlexWeight = 1.0f;
        m_NameInput->VAlign = NoxUI::UIAlignment::Center;
        m_NameInput->OnChanged = [this](const std::string& name)
        {
            if (!m_Primary || !m_Context || m_Context->IsEntityLocked(m_Primary) || !m_Primary.HasComponent<TagComponent>())
                return;
            m_Primary.GetComponent<TagComponent>().Tag = name;
            if (m_OnTagChanged)
                m_OnTagChanged();
            NotifyMutated(false);
        };

        auto addCompBtn = NoxUI::Button("Add").Tooltip("Add a component to this entity");
        addCompBtn->StyleClasses = {"InspectorAdd"};
        addCompBtn->Icon = "lucide:plus";
        addCompBtn->WidthMode = NoxUI::UISizeMode::Auto;
        addCompBtn->HeightMode = NoxUI::UISizeMode::Auto;
        addCompBtn->VAlign = NoxUI::UIAlignment::Center;
        NoxUI::UIButton* addCompPtr = addCompBtn.Get().get();
        addCompBtn->OnClick = [this, addCompPtr]()
        {
            ShowAddComponentMenu(addCompPtr->GetBounds());
        };

        // The sizes and colours are the theme's: InspectorNameRow, InspectorHeader (gaps), InspectorMeta (the size line;
        // ".inactive" when the entity is off), InspectorSelection, InspectorEmptyTitle / InspectorEmptyHint, InspectorRoot.
        NoxUI::AppendSync(*addCompPtr, [this, addCompPtr]() {
            addCompPtr->SetEnabled(!m_ReturnScene && m_Context && m_Primary && !m_Context->IsEntityLocked(m_Primary));
            addCompPtr->Tooltip = m_Selection.size() > 1 ? "Add to the primary entity" : "Add a component to this entity";
        });
        auto nameRow = NoxUI::HStack(0.0f, { m_ActiveSwitch, m_NameInput, addCompBtn }).FillWidth();
        nameRow->StyleClass = "InspectorNameRow";
        nameRow->HeightMode = NoxUI::UISizeMode::Auto;
        nameRow->VAlign = NoxUI::UIAlignment::Center;

        m_SubheaderLabel = NoxUI::Label("");
        m_SubheaderLabel->StyleClass = "InspectorMeta";

        m_SelectionBadge = NoxUI::Label("");
        m_SelectionBadge->StyleClass = "InspectorSelection";
        m_SelectionBadge->Visible = false;

        m_FilterBar = NoxUI::MakeUI<NoxUI::UISearchBar>("Search properties");
        m_FilterBar->WidthMode = NoxUI::UISizeMode::Fill;
        m_FilterBar->OnSearchChanged = [this](const std::string& q)
        {
            m_Filter = q;
            m_OverridePage = 0;
            m_ScrollView->ScrollOffsetY = 0;
            m_Dirty = true;
        };

        m_Pin = InspectorAction("lucide:lock-open", "Lock Inspector to selection", [this]() {
            m_Pinned = !m_Pinned;
            if (!m_Pinned) m_SeenSelectionVersion = 0;
            m_Dirty = true;
        });
        auto options = InspectorAction("lucide:settings-2", "Inspector view options", [this]() { ShowOptions(); });
        auto spacer = NoxUI::MakeUI<NoxUI::UIElement>();
        spacer->WidthMode = NoxUI::UISizeMode::Fill;
        m_TabActions = NoxUI::HStack(2.f, {spacer, m_Pin, options}).FillWidth();
        m_TabActions->VAlign = NoxUI::UIAlignment::Center;
        m_Jump = InspectorAction("lucide:list-tree", "Jump to component", [this]() { ShowJump(); });
        m_Star = InspectorAction("lucide:star", "Show favorites", [this]() {
            m_FavoritesOnly = !m_FavoritesOnly;
            m_ModifiedOnly = false;
            m_Dirty = true;
        });
        m_Changed = InspectorAction("lucide:list-filter", "Show modified properties", [this]() {
            m_ModifiedOnly = !m_ModifiedOnly;
            m_FavoritesOnly = false;
            m_Dirty = true;
        });
        m_Mode = NoxUI::MakeUI<NoxUI::UIButton>("Set value", [this]() {
            m_Options.Map["Offset"] = !m_Options.Map["Offset"];
            m_Dirty = true;
        });
        m_Mode->Tooltip = "Set an axis on every selected entity or add an offset to each.";
        m_SelectionBadge->WidthMode = NoxUI::UISizeMode::Fill;
        auto selectionRow = NoxUI::HStack(4.f, {m_SelectionBadge, m_Mode}).FillWidth();
        auto searchIcon = InspectorAction("lucide:search", "Focus property search", [this]() {
            if (auto* ctx = NoxUI::UIContext::GetCurrent())
                ctx->SetFocus(m_FilterBar->GetChildren().front().get());
        });
        searchIcon->StyleClasses = {"InspectorSearchIcon"};
        m_Advanced = NoxUI::Button("Advanced", [this]() { m_Options.Map["Advanced"] = !m_Options.Map["Advanced"]; m_Dirty = true; });
        m_Advanced->AutoIcon = false;
        m_Advanced->StyleClasses = { "InspectorNav" };
        m_Advanced->Tooltip = "Show advanced properties. Search includes hidden advanced values.";
        auto filterActions = NoxUI::HStack(2.f, {m_Jump, m_Star, m_Changed, m_Advanced});
        auto filters = NoxUI::HStack(0.f, {searchIcon, m_FilterBar, filterActions}).FillWidth();
        filters->StyleClass = "InspectorNameRow";
        m_Navigator = NoxUI::MakeUI<NoxUI::UIScrollView>();
        m_Navigator->WidthMode = NoxUI::UISizeMode::Fill;
        m_Navigator->HeightMode = NoxUI::UISizeMode::Fixed;
        m_Navigator->ChildSpacing = 0.f;
        m_HeaderBox = NoxUI::VStack(0.0f, { nameRow, m_SubheaderLabel, selectionRow, filters, m_Navigator }).FillWidth();
        m_HeaderBox->StyleClass = "InspectorHeader";
        m_HeaderBox->PaddingFromStyle = true;
        m_HeaderBox->HeightMode = NoxUI::UISizeMode::Auto;
        m_HeaderBox->Visible = false;

        m_ScrollView = NoxUI::MakeUI<NoxUI::UIScrollView>();
        m_ScrollView->WidthMode = NoxUI::UISizeMode::Fill;
        m_ScrollView->HeightMode = NoxUI::UISizeMode::Fill;
        m_ScrollView->ChildSpacing = 0.0f;
        // The sections: flat (no card), a line between them, the full width of the panel (InspectorSections, InspectorSection).
        m_Sections = NoxUI::VStack(0.0f, {}).FillWidth();
        m_Sections->StyleClass = "InspectorSections";
        m_Sections->HeightMode = NoxUI::UISizeMode::Auto;

        auto emptyTitle = NoxUI::Label("No Entity Selected");
        emptyTitle->StyleClass = "InspectorEmptyTitle";
        emptyTitle->HAlign = NoxUI::UIAlignment::Center;

        auto emptyHint = NoxUI::Label("Select an entity in the Scene Hierarchy or the viewport.");
        emptyHint->StyleClass = "InspectorEmptyHint";
        emptyHint->HAlign = NoxUI::UIAlignment::Center;

        m_EmptyState = NoxUI::VStack(0.0f, { emptyTitle, emptyHint }).Fill();
        m_EmptyState->StyleClass = "InspectorEmpty";
        m_EmptyState->VAlign = NoxUI::UIAlignment::Center;
        m_EmptyState->HAlign = NoxUI::UIAlignment::Center;

        m_Root = NoxUI::VStack(0.0f, { m_HeaderBox, m_ScrollView, m_EmptyState }).Fill();
        m_Root->StyleClass = "InspectorRoot";
        m_Root->PaddingFromStyle = true;

        m_Dirty = true;
        RebuildContent();
        return m_Root;
    }

    void InspectorPanel::ToggleComponentReview()
    {
        if (m_ReturnScene)
        {
            auto scene = m_ReturnScene;
            m_ReturnScene = nullptr;
            SetContext(scene);
            InspectComponent("");
            return;
        }
        if (!m_Context) return;
        EnsureCoreComponentReflectionRegistered();
        // Keep this scene out of EditorLayer, simulation, serialization and selection history.
        // Retain it until the panel dies so detached controls never reference freed storage.
        if (!m_ReviewScene)
        {
            m_ReviewScene = CreateRef<Scene>();
            auto sample = m_ReviewScene->CreateEntity("All Components (preview)");
            m_ReviewId = sample.GetUUID();
            for (const auto* desc : TypeRegistry::Get().AllComponents())
                if (desc->EntityOps.Has && desc->EntityOps.Add && !desc->EntityOps.Has(sample))
                    desc->EntityOps.Add(sample);
            // These editor-only cards have no reflection registration.
            sample.AddComponent<ModelInstanceComponent>();
            sample.AddComponent<PrefabInstanceComponent>();
            sample.AddComponent<PrefabNodeComponent>().Instance = sample.GetUUID();
            auto& filters = sample.GetComponent<CollisionFilter3DComponent>();
            filters.Systems = { "Player" };
            filters.CollideWith = { "World", "Props" };
            filters.NotCollideWith = { "Triggers" };
            sample.GetComponent<MetadataComponent>().Values.emplace_back("Category", "Preview");
        }
        auto scene = m_Context;
        SetContext(m_ReviewScene);
        m_ReturnScene = scene;
        m_Primary = m_ReviewScene->GetEntityByUUID(m_ReviewId);
        m_Selection = { m_Primary };
        InspectComponent("");
    }

    void InspectorPanel::SetContext(const Ref<Scene>& context)
    {
        if (m_ReturnScene == context && context) return;
        if (m_Context == context)
            return;
        m_Pinned = false;
        m_Isolate.clear();
        m_OverridePage = 0;
        m_Clipboard.clear();
        m_ClipboardType.clear();
        m_ReturnScene = nullptr;
        m_Context = context;
        m_Primary = {};
        m_CopiedMaterial = 0;
        m_MaterialPart = 0;
        m_Selection.clear();
        m_SeenSelectionVersion = 0; // (read again for this scene)
        m_LastEntityID = 0;
        m_LastSignature = 0;
        m_Dirty = true;
    }

    void InspectorPanel::FollowSelection()
    {
        if (m_ReturnScene) return;
        // Any change of the editor's selection is a new set of rows: other entities, or the same ones with new handles (undo put
        // another copy of the scene back, Play started). Comparing only the primary and the count missed A,B -> A,C.
        if (m_Pinned && m_Primary && std::all_of(m_Selection.begin(), m_Selection.end(), [](Entity e) { return bool(e); }))
            return;
        if (m_Pinned)
        {
            m_Pinned = false;
            m_SeenSelectionVersion = 0;
        }
        if (!m_SelectionSource || m_SelectionSource->GetVersion() == m_SeenSelectionVersion)
            return;
        m_SeenSelectionVersion = m_SelectionSource->GetVersion();
        m_Isolate.clear();
        m_OverridePage = 0;
        m_MaterialPart = 0;
        m_Primary = m_SelectionSource->GetPrimary();
        m_Selection = m_SelectionSource->GetEntities();
        m_Dirty = true;
    }

    void InspectorPanel::NotifyMutated(bool markDirty)
    {
        if (markDirty)
            m_Dirty = true;
        if (m_OnSceneMutated)
            m_OnSceneMutated();
    }

    uint64_t InspectorPanel::ComputeEntitySignature() const
    {
        if (!m_Primary || !m_Context)
            return 0;

        Entity primary = m_Primary;
        uint64_t h = 0x517cc1b727220a95ull;
        h = MixHash(h, primary.GetUUID());
        h = MixHash(h, m_Selection.size());
        h = MixHash(h, static_cast<uint64_t>(WorldUnits::GetDisplayUnit()));
        h = MixHash(h, m_Context->IsEntityLocked(primary) ? 1ull : 0ull);
        h = MixHash(h, m_Context->IsRunning() ? 1ull : 0ull);
        h = MixHash(h, primary.HasComponent<InactiveComponent>() ? 1ull : 0ull);
        h = MixHash(h, primary.HasComponent<TransformComponent>() ? 1ull : 0ull);
        h = MixHash(h, primary.HasComponent<ModelInstanceComponent>() ? 1ull : 0ull);
        h = MixHash(h, primary.HasComponent<PrefabInstanceComponent>() ? 1ull : 0ull);
        h = MixHash(h, primary.HasComponent<PrefabNodeComponent>() ? 1ull : 0ull);
        if (primary.HasComponent<MeshComponent>())
        {
            const auto& mc = primary.GetComponent<MeshComponent>();
            h = MixHash(h, mc.Mesh);
            h = MixHash(h, mc.SubmeshIndex);
            h = MixHash(h, mc.SubmeshCount);
            if (mc.Mesh != 0 && AssetManager::IsAssetHandleValid(mc.Mesh))
            {
                if (AssetManager::GetAssetType(mc.Mesh) == AssetType::StaticMesh)
                {
                    if (auto* mesh = AssetManager::FindLoadedAsset<StaticMesh>(mc.Mesh))
                        h = MixHash(h, mesh->GetSubMeshCount());
                }
                else if (auto* mesh = AssetManager::FindLoadedAsset<Mesh>(mc.Mesh))
                    h = MixHash(h, mesh->GetSubMeshCount());
            }
        }
        if (primary.HasComponent<MaterialComponent>())
        {
            const auto& mat = primary.GetComponent<MaterialComponent>();
            h = MixHash(h, 100ull + mat.MaterialAssets.size());
            for (auto handle : mat.MaterialAssets) h = MixHash(h, handle);
            h = MixHash(h, mat.Parameters.size() * 31ull + mat.GraphParameters.size() * 7ull);
        }
        h = MixHash(h, Inspector2D::Signature(primary));
        EnsureCoreComponentReflectionRegistered();
        for (const TypeDesc* desc : TypeRegistry::Get().AllComponents())
        {
            if (!desc || !desc->EntityOps.Has)
                continue;
            const bool has = desc->EntityOps.Has(primary);
            h = MixHash(h, has ? (desc->Id | 1ull) : 0ull);
            if (has && desc->EntityOps.GetConst)
            {
                if (const void* inst = desc->EntityOps.GetConst(primary))
                {
                    for (const FieldDesc& f : desc->Fields)
                    {
                        if (!f.HasFlag(FieldFlags::RebuildsInspector))
                            continue;
                        if (f.Kind == FieldKind::Bool)
                            h = MixHash(h, f.ConstRef<bool>(inst) ? 0x101ull : 0x100ull);
                        else if (f.Kind == FieldKind::Enum)
                            h = MixHash(h, static_cast<uint64_t>(ReadEnumFieldValue(f, inst)) + 0x200ull);
                        else if (f.Kind == FieldKind::AssetHandle)
                            h = MixHash(h, static_cast<uint64_t>(f.ConstRef<AssetHandle>(inst)));
                    }
                }
            }
        }
        if (primary.HasComponent<AnimatorComponent>())
        {
            const auto& anim = primary.GetComponent<AnimatorComponent>();
            h = MixHash(h, 150ull + static_cast<uint64_t>(anim.Animation));
            h = MixHash(h, static_cast<uint64_t>(anim.Graph));
            h = MixHash(h, anim.RootMotion ? 1ull : 0ull);
            h = MixHash(h, anim.GraphInstance.Parameters.size());
        }
        h = MixHash(h, primary.HasComponent<AudioSourceComponent>() ? 1ull : 0ull);
        h = MixHash(h, primary.HasComponent<ParticleEmitterComponent>() ? 1ull : 0ull);
        if (primary.HasComponent<CameraComponent>())
            h = MixHash(h, 300ull + static_cast<uint64_t>(primary.GetComponent<CameraComponent>().Camera.GetProjectionType())
                           + (primary.GetComponent<CameraComponent>().AutoExposure ? 10ull : 0ull));
        if (primary.HasComponent<ScriptComponent>())
        {
            const auto& sc = primary.GetComponent<ScriptComponent>();
            h = MixHash(h, 400ull + sc.ClassNames.size());
            for (const std::string& cn : sc.ClassNames)
                h = MixHash(h, HashText(cn));
        }
        if (primary.HasComponent<MetadataComponent>())
            h = MixHash(h, 500ull + primary.GetComponent<MetadataComponent>().Values.size());
        if (primary.HasComponent<NavBoundsComponent>())
        {
            const auto nav = m_Context->GetNavWorld();
            h = MixHash(h, m_Context->IsNavMeshBakeInFlight() ? 601ull : 600ull);
            h = MixHash(h, (nav && nav->IsBaked(0)) ? 611ull : 610ull);
            h = MixHash(h, nav ? static_cast<uint64_t>(nav->GetTileCount(0)) : 0ull);
        }
        if (primary.HasComponent<SplineComponent>())
            h = MixHash(h, 620ull + primary.GetComponent<SplineComponent>().Curve.GetKnotCount());
        if (primary.HasComponent<SplineGraphComponent>())
        {
            const auto& sg = primary.GetComponent<SplineGraphComponent>();
            h = MixHash(h, 630ull + (sg.Graph ? (sg.Graph->GetLiveNodeCount() * 31ull + sg.Graph->GetLiveEdgeCount()) : 0ull));
        }
        if (primary.HasComponent<SplineInstancerComponent>())
            h = MixHash(h, 640ull + primary.GetComponent<SplineInstancerComponent>().SpawnedEntities.size());
        return h;
    }

    void InspectorPanel::Update()
    {
        if (const auto* renderer = Application::Get().GetRenderer())
        {
            const auto mode = !renderer->getShadowsEnabled() ? ShadowMode::Off :
                renderer->getSunShadowMapsActive() ? ShadowMode::Maps : ShadowMode::Rays;
            const auto localMode = !renderer->getShadowsEnabled() ? ShadowMode::Off :
                renderer->getLocalShadowMapsActive() ? ShadowMode::Maps : ShadowMode::Rays;
            if (m_SunMode != mode || m_LocalMode != localMode)
            {
                m_LocalMode = localMode;
                m_SunMode = mode;
                m_Dirty = true;
            }
        }
        if (m_PendingSplit != 0 && m_Context)
        {
            if (Entity root = m_Context->GetEntityByUUID(m_PendingSplit))
            {
                std::string error;
                if (m_Context->SplitIntoSeparateEntities(root, error) == 0 && !error.empty())
                    NOX_CORE_WARN("Split Into Separate Entities: {}", error);
                m_Primary = {};
                m_Selection.clear();
                if (m_OnSelectEntity)
                    m_OnSelectEntity({});
                if (m_OnTagChanged)
                    m_OnTagChanged();
                m_Dirty = true;
                NotifyMutated(false);
            }
            m_PendingSplit = 0;
        }

        FollowSelection();
        SyncHeader();
        if (!m_ScrollView)
            return;

        const uint64_t sig = ComputeEntitySignature();
        const WorldUnits::DisplayUnit unit = WorldUnits::GetDisplayUnit();
        if (m_Dirty || sig != m_LastSignature || unit != m_LastDisplayUnit)
        {
            m_LastSignature = sig;
            m_LastDisplayUnit = unit;
            m_LastEntityID = m_Primary ? m_Primary.GetUUID() : UUID(0);
            m_LastSelectionCount = m_Selection.size();
            m_Dirty = false;
            RebuildContent();
        }
        else
        {
            SyncLiveFields();
        }
    }

    void InspectorPanel::SyncLiveFields()
    {
        if (!m_Primary)
            return;

        if (m_ActiveSwitch && !NoxUI::HasState(m_ActiveSwitch->GetState(), NoxUI::UIState::Pressed))
            m_ActiveSwitch->SetChecked(!m_Primary.HasComponent<InactiveComponent>());

        if (m_NameInput && !NoxUI::HasState(m_NameInput->GetState(), NoxUI::UIState::Focused) && m_Primary.HasComponent<TagComponent>())
        {
            const std::string& tag = m_Primary.GetComponent<TagComponent>().Tag;
            if (m_NameInput->Text != tag)
                m_NameInput->Text = tag;
        }

    }

    void InspectorPanel::RebuildContent()
    {
        if (!m_ScrollView || !m_HeaderBox || !m_EmptyState)
            return;

        m_Components.clear();
        m_Navigator->ClearChildren();
        m_Navigator->Visible = m_Options.Map["Navigator"];
        m_ScrollView->ClearChildren();
        m_Sections->ClearChildren();
        m_Sections->HitTestMode = m_ReturnScene ? NoxUI::UIHitTestMode::None : NoxUI::UIHitTestMode::PassThrough;
        m_NameInput->GetParent()->HitTestMode = m_ReturnScene ? NoxUI::UIHitTestMode::None : NoxUI::UIHitTestMode::PassThrough;
        m_ScrollView->AddChild(m_Sections);

        if (!m_Primary || !m_Context)
        {
            m_HeaderBox->Visible = false;
            m_ScrollView->Visible = false;
            m_EmptyState->Visible = true;
            return;
        }

        m_HeaderBox->Visible = true;
        m_ScrollView->Visible = true;
        m_EmptyState->Visible = false;

        if (m_ActiveSwitch)
        {
            m_ActiveSwitch->SetEnabled(!m_ReturnScene);
            m_ActiveSwitch->SetChecked(!m_Primary.HasComponent<InactiveComponent>());
            m_ActiveSwitch->SnapAnimation();
        }
        if (m_NameInput && m_Primary.HasComponent<TagComponent>())
            m_NameInput->Text = m_Primary.GetComponent<TagComponent>().Tag;

        if (m_SubheaderLabel)
        {
            const bool inactive = m_Primary.HasComponent<InactiveComponent>();
            m_SubheaderLabel->Text = inactive ? "Inactive" : "";
            m_SubheaderLabel->StyleVariant = inactive ? "inactive" : "";
            m_SubheaderLabel->Visible = inactive;
        }

        m_Mode->Visible = m_Selection.size() > 1;
        m_Mode->GetParent()->Visible = m_Mode->Visible;
        m_Mode->SetText(m_Options.Map["Offset"] ? "Offset" : "Set value");
        m_NameInput->SetEnabled(!m_ReturnScene && m_Selection.size() <= 1 && !m_Context->IsEntityLocked(m_Primary));
        if (m_SelectionBadge)
        {
            if (m_Selection.size() > 1)
            {
                m_SelectionBadge->Text = std::to_string(m_Selection.size()) + " selected · Transform";
                m_SelectionBadge->Visible = true;
            }
            else
            {
                m_SelectionBadge->Visible = false;
            }
        }

        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        const std::string filterLower = ToLowerStr(m_Filter);
        Entity entity = m_Primary;

        std::unordered_map<std::string, size_t> partIndices;
        std::unordered_map<std::string, std::string> assetSearch;
        auto makeCard = [&](const std::string& title, bool removable,
                            std::function<void()> onReset,
                            std::function<void()> onRemove,
                            const std::function<void(CardBuilder&)>& populate,
                            bool bypassTitleFilter = false)
        {
            if (m_ReturnScene && std::find(m_Components.begin(), m_Components.end(), title) != m_Components.end()) return;
            m_Components.push_back(title);
            if (!m_Isolate.empty() && title != m_Isolate) return;
            const bool match = MatchesFilter(filterLower, title) || bypassTitleFilter;
            const TypeDesc* type = nullptr;
            for (auto* desc : TypeRegistry::Get().AllComponents())
                if (desc->DisplayName == title && desc->EntityOps.Has && desc->EntityOps.Get && desc->EntityOps.Has(entity))
                {
                    type = desc;
                    break;
                }
            const void* initial = type ? InspectorDefaults(type, AllComponents{}) : nullptr;
            type = EnvironmentInspector(type);
            auto write = [this, type, entity, initial](const std::unordered_map<std::string, std::string>& values, int axis = -1) {
                auto set = [&](Entity e) {
                    if (!e || !type || !type->EntityOps.Has(e) || m_Context->IsEntityLocked(e)) return;
                    void* instance = type->EntityOps.Get(e);
                    for (const auto& f : type->Fields)
                    {
                        auto it = values.find(f.Name);
                        if (!EditableField(f) || it == values.end()) continue;
                        if (axis >= 0)
                        {
                            if (f.Kind == FieldKind::Vec2) f.Ref<glm::vec2>(instance)[axis] = f.ConstRef<glm::vec2>(initial)[axis];
                            else if (f.Kind == FieldKind::Vec3) f.Ref<glm::vec3>(instance)[axis] = f.ConstRef<glm::vec3>(initial)[axis];
                            else if (f.Kind == FieldKind::IVec3) f.Ref<glm::ivec3>(instance)[axis] = f.ConstRef<glm::ivec3>(initial)[axis];
                            else continue;
                        }
                        else if (f.Kind == FieldKind::String) f.Ref<std::string>(instance) = it->second;
                        else if (it->second.size() == f.Size) std::memcpy(f.Ptr(instance), it->second.data(), f.Size);
                        else continue;
                        if (f.OnChanged) f.OnChanged(instance);
                    }
                    if (type->OnPostEditInstance) type->OnPostEditInstance(instance);
                    if (type->EntityOps.OnPostEdit) type->EntityOps.OnPostEdit(*m_Context, e);
                    if (type == TypeRegistry::Get().Find<TransformComponent>()) e.MarkTransformDirty();
                    if (type == TypeRegistry::Get().Find<MeshComponent>())
                    {
                        if (values.contains("MeshHandle") && !values.contains("SubmeshIndex"))
                            e.GetComponent<MeshComponent>().SubmeshIndex = 0;
                        e.PatchComponent<MeshComponent>();
                    }
                };
                if (m_Selection.size() > 1) for (Entity e : m_Selection) set(e);
                else set(entity);
                NotifyMutated(true);
            };
            auto menu = [this, type, title, entity, write]() {
                std::vector<NoxUI::UIMenuItem> items;
                items.push_back({m_Isolate.empty() ? "Focus Component" : "Show All Components", "", [this, title]() { InspectComponent(m_Isolate.empty() ? title : ""); }});
                if (type && std::any_of(type->Fields.begin(), type->Fields.end(), EditableField))
                {
                    items.push_back({"Copy Properties", "", [this, type, entity]() {
                        if (!entity || !type->EntityOps.Has(entity)) return;
                        m_Clipboard.clear();
                        m_ClipboardType = type->Name;
                        for (const auto& f : type->Fields)
                            if (EditableField(f)) m_Clipboard[f.Name] = InspectorValue(f, type->EntityOps.Get(entity));
                    }});
                    if (m_ClipboardType == type->Name && !m_Context->IsEntityLocked(entity))
                        items.push_back({"Paste Properties", "", [this, write]() { write(m_Clipboard); }});
                }
                return items;
            };

            if (!m_ExpandedCards.Map.contains(title))
                m_ExpandedCards.Map[title] = true;
            bool expanded = m_ReturnScene || !filterLower.empty() || m_ExpandedCards.Map[title];

            if (title == "Transform" && m_Selection.size() > 1)
                onReset = [this]() {
                    for (Entity e : m_Selection)
                        if (e && e.HasComponent<TransformComponent>() && !m_Context->IsEntityLocked(e))
                        {
                            auto& t = e.GetComponent<TransformComponent>();
                            t.Translation = glm::dvec3(0.);
                            t.Rotation = glm::vec3(0.f);
                            t.Scale = glm::vec3(1.f);
                            e.MarkTransformDirty();
                        }
                };
            if (m_Context->IsEntityLocked(entity))
            {
                onReset = {};
                onRemove = {};
            }
            auto res = CreateCollapsibleCard(
                title,
                expanded,
                [this, title](bool next) { m_ExpandedCards.Map[title] = next; },
                removable,
                onReset ? [this, onReset]() { onReset(); NotifyMutated(true); } : std::function<void()>{},
                (removable && onRemove) ? [this, onRemove]() { onRemove(); NotifyMutated(true); } : std::function<void()>{}, menu);

            CardBuilder builder{
                res.Body,
                [this](bool rebuild) { NotifyMutated(rebuild); },
                ctx
            };
            populate(builder);
            if (title == "Transform")
            {
                auto link = InspectorAction(m_Options.Map["Link"] ? "lucide:link-2" : "lucide:unlink", "Preserve scale ratios", [this]() {
                    m_Options.Map["Link"] = !m_Options.Map["Link"];
                    m_Dirty = true;
                });
                SetMarked(*link, m_Options.Map["Link"]);
                res.Card->GetChildren().front()->AddChild(link);
            }
            bool any = false;
            for (auto& child : res.Body->GetChildren())
            {
                auto* row = dynamic_cast<NoxUI::UIPropertyRow*>(child.get());
                auto* label = row ? dynamic_cast<NoxUI::UILabel*>(row->LabelWidget().get()) : nullptr;
                if (!label || label->Text.empty())
                {
                    if (m_FavoritesOnly || (title != "Prefab Instance" && (!match || m_ModifiedOnly))) child->Visible = false;
                    any |= child->Visible;
                    continue;
                }
                if (title == "Mesh" || title == "Material") row->StyleVariant = m_Options.Map["CompactAssets"] ? "compactAssignment" : "assignment";
                const bool local = title == "Point Light" || title == "Spot Light" || title == "Rect Light" || title == "Disc Light";
                const bool probeAxes = (title == "Reflection Probe" || title == "Irradiance Volume") && (label->Text == "Offset" || label->Text == "Extents");
                const bool light = title == "Directional Light" || title == "Environment Light" || ((title == "Reflection Probe" || title == "Irradiance Volume") && !probeAxes) || local;
                if (light && label->Text == "Shadow Samples" && (local ? m_LocalMode : m_SunMode) != ShadowMode::Rays)
                {
                    child->Visible = false;
                    continue;
                }
                if (light || (title != "Transform" && title != "Mesh" && title != "Material" && row->StyleVariant.empty())) row->StyleVariant = "sun";
                if (title != "Transform")
                    for (auto& widget : row->ValueWidget()->GetChildren())
                        if (auto* drag = dynamic_cast<NoxUI::UIDragScalar*>(widget.get()))
                        {
                            drag->StyleClasses.emplace_back("LightValue");
                            drag->TrimZeros = true;
                        }
                const std::string name = label->Text;
                const bool part = title == "Material" && partIndices.contains(name);
                const std::string key = part ? "Material/Slot " + std::to_string(partIndices.at(name)) :
                    title == "Environment Light" && name == "Intensity" ? "Environment Light/Radiance Scale" :
                    title == "Environment Light" && name == "Texture" ? "Environment Light/Texture Path" :
                    title == "Mesh" && name == "Asset" ? "Mesh/Mesh Asset" :
                    local && name == "Attenuation Radius" ? title + "/Range" :
                    title == "Disc Light" && name == "Source Radius" ? "Disc Light/Radius" :
                    title == "Rect Light" && name == "Source Width" ? "Rect Light/Width" :
                    title == "Rect Light" && name == "Source Height" ? "Rect Light/Height" :
                    local && name == "Inner Cone Angle" ? title + "/Inner Angle" :
                    local && name == "Outer Cone Angle" ? title + "/Outer Angle" :
                    light && name == "Source Angle" ? "Directional Light/Angular Diameter" : title + "/" + name;
                const auto base = name.substr(0, name.find(" ("));
                const FieldDesc* field = nullptr;
                if (type && initial)
                    for (const auto& f : type->Fields)
                        if (EditableField(f) && (name == f.Label() || base == f.Label() || base == f.Name ||
                            (title == "Transform" && name == "Position" && f.Name == "Translation") ||
                            (title == "Mesh" && name == "Asset" && f.Name == "MeshHandle"))) { field = &f; break; }
                auto changed = [this, field, initial, entity, type, part, index = part ? partIndices.at(name) : size_t(0)]() {
                    if (part)
                    {
                        Entity target = entity;
                        if (!target || !target.HasComponent<MaterialComponent>()) return false;
                        const auto& refs = target.GetComponent<MaterialComponent>().MaterialAssets;
                        return index < refs.size() && refs[index] != 0;
                    }
                    auto differs = [&](Entity e) {
                        return field && e && type->EntityOps.Has(e) &&
                            (field->Kind == FieldKind::String
                                ? field->ConstRef<std::string>(initial) != field->ConstRef<std::string>(type->EntityOps.Get(e))
                                : std::memcmp(field->ConstPtr(initial), field->ConstPtr(type->EntityOps.Get(e)), field->Size) != 0);
                    };
                    return m_Selection.size() > 1 ? std::any_of(m_Selection.begin(), m_Selection.end(), differs) : differs(entity);
                };
                bool advanced = (title == "Mesh" && (base == "Submesh Count" || base == "Submesh Index")) || (!part && base == "Root Bone");
                bool favorite = m_Favorites.Map.contains(key) && m_Favorites.Map.at(key);
                if ((!match && !MatchesFilter(filterLower, name) && (!assetSearch.contains(key) || !MatchesFilter(filterLower, assetSearch.at(key)))) || (m_FavoritesOnly && !favorite) ||
                    (m_ModifiedOnly && !changed()) || (advanced && filterLower.empty() && !favorite && !m_Options.Map["Advanced"]))
                {
                    child->Visible = false;
                    continue;
                }
                any = true;
                auto reset = [field, initial, write]() {
                    if (field) write({{field->Name, InspectorValue(*field, initial)}});
                };
                row->SetLabelMenu([this, key, favorite, changed, reset, field]() {
                    std::vector<NoxUI::UIMenuItem> items;
                    items.push_back({favorite ? "Remove Favorite" : "Add Favorite", "", [this, key, favorite]() {
                        m_Favorites.Map[key] = !favorite;
                        m_Dirty = true;
                    }});
                    if (field && changed()) items.push_back({"Reset to Default", "", reset});
                    return items;
                });
                // Keep the action column outside the editor even when no reset is available.
                // Transform has per-axis resets and needs the full width for its three values.
                bool axisReset = probeAxes;
                if (field && title != "Transform" && !probeAxes &&
                    (field->Kind == FieldKind::Vec2 || field->Kind == FieldKind::Vec3 || field->Kind == FieldKind::IVec3))
                {
                    for (auto& control : row->ValueWidget()->GetChildren())
                        if (auto* vector = dynamic_cast<NoxUI::UIVectorEdit*>(control.get()))
                        {
                            axisReset = true;
                            row->StyleVariant = "transform";
                            for (int j = 0; j < (field->Kind == FieldKind::Vec2 ? 2 : 3); ++j)
                                if (auto* axis = vector->Axis(j))
                                {
                                    axis->StyleClasses.emplace_back("TransformAxis");
                                    axis->ResetOnPrefixClick = true;
                                    axis->OnPrefixClick = [field, write, j]() { write({{field->Name, {}}}, j); };
                                }
                        }
                }
                if (field && EditableField(*field) && title != "Transform" && !axisReset)
                {
                    auto button = InspectorAction("lucide:rotate-ccw", "Reset to component default", reset);
                    auto value = row->ValueWidget();
                    const auto& controls = value->GetChildren();
                    if (std::none_of(controls.begin(), controls.end(), [](const auto& control) {
                            return control->WidthMode == NoxUI::UISizeMode::Fill;
                        }))
                    {
                        auto space = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.f);
                        space->WidthMode = NoxUI::UISizeMode::Fill;
                        space->HitTestMode = NoxUI::UIHitTestMode::None;
                        value->AddChild(space);
                    }
                    value->AddChild(button);
                    auto sync = [this, changed, button]() {
                        const bool show = changed();
                        button->Visible = true;
                        button->Opacity = show ? 1.f : 0.f;
                        button->HitTestMode = show ? NoxUI::UIHitTestMode::Self : NoxUI::UIHitTestMode::None;
                        button->SetEnabled(show);
                        if (!show && m_ModifiedOnly && !NoxUI::UIContext::IsMouseButtonHeld()) m_Dirty = true;
                    };
                    sync();
                    NoxUI::AppendSync(*row, sync);
                }
            }
            if (!any && (!match || m_FavoritesOnly || m_ModifiedOnly)) return;
            res.Body->SetEnabled(!m_Context->IsEntityLocked(entity));

            res.Card->StyleClass = "InspectorSection"; // (flat: the Inspector's sections, not cards)
            m_Sections->AddChild(res.Card);
        };

        EnsureCoreComponentReflectionRegistered();
        auto makeReflectedCard = [&](const TypeDesc* desc, std::function<void(CardBuilder&)> extraRows = {})
        {
            if (!desc || !desc->EntityOps.Has || !desc->EntityOps.Has(entity))
                return;
            void* compPtr = desc->EntityOps.Get ? desc->EntityOps.Get(entity) : nullptr;
            const bool titleMatches = filterLower.empty()
                || MatchesFilter(filterLower, desc->DisplayName)
                || MatchesFilter(filterLower, desc->Name);
            const bool fieldMatches = !titleMatches && AnyFieldMatchesFilter(filterLower, *desc, compPtr);
            if (!titleMatches && !fieldMatches && !extraRows) { m_Components.push_back(desc->DisplayName); return; }

            const std::string fieldFilter = titleMatches ? std::string() : filterLower;
            const bool removable = desc->HasFlag(TypeFlags::Removable);
            std::function<void()> onReset;
            if (desc->EntityOps.Reset)
                onReset = [entity, desc]() mutable { desc->EntityOps.Reset(entity); };
            std::function<void()> onRemove;
            if (removable && desc->EntityOps.Remove)
                onRemove = [entity, desc]() mutable { desc->EntityOps.Remove(entity); };
            makeCard(desc->DisplayName, removable, std::move(onReset), std::move(onRemove),
                     [this, entity, desc, fieldFilter, extra = std::move(extraRows)](CardBuilder& c) mutable
                     {
                         if (void* comp = desc->EntityOps.Get ? desc->EntityOps.Get(entity) : nullptr)
                             PopulateReflectedFields(c, *desc, comp, entity, m_Context.get(), desc, m_Selection, fieldFilter, 0, m_Options.Map["Advanced"] || m_ModifiedOnly || m_FavoritesOnly);
                         if (extra)
                             extra(c);
                     },
                     titleMatches || fieldMatches);
        };

        // Prefab Instance card: where it comes from (a variant: of what), the way out (Unpack), and its overrides -- each one reverted,
        // applied to its prefab, or (an instance inside another prefab) applied to the outer prefab.
        if (entity.HasComponent<PrefabInstanceComponent>())
        {
            makeCard("Prefab Instance", false, {}, {}, [this, entity, filterLower](CardBuilder& c) mutable
            {
                const AssetHandle prefabHandle = entity.GetComponent<PrefabInstanceComponent>().Prefab;
                c.AddReadonly("Asset", prefabHandle ? AssetDisplayName(prefabHandle, "(missing asset)") : "None");
                if (const Prefab* prefabAsset = AssetManager::FindLoadedAsset<Prefab>(prefabHandle);
                    prefabAsset && prefabAsset->Base != 0 && AssetManager::IsAssetHandleValid(prefabAsset->Base))
                    c.AddReadonly("Variant of", AssetDisplayName(prefabAsset->Base));
                auto actions = NoxUI::MakeUI<NoxUI::UIWrapBox>();
                actions->StyleClass = "FieldRow";
                actions->WidthMode = NoxUI::UISizeMode::Fill;
                if (m_OnOpenAsset && AssetManager::IsAssetHandleValid(prefabHandle))
                {
                    auto openBtn = NoxUI::Button("Open", [this, prefabHandle]() { m_OnOpenAsset(prefabHandle); })
                        .Tooltip("Prefab Mode: the prefab on its own; Save there updates every instance.");
                    actions->AddChild(openBtn);
                }
                auto unpackBtn = NoxUI::Button("Unpack", [this, entity]() { ConfirmInspector("Unpack", "Remove the prefab link and keep nested instances?", [this, entity]()
                {
                    PrefabInstance::Unpack(*m_Context, entity);
                    NotifyMutated(true);
                }); }).Tooltip("Turn this instance into ordinary entities (nested instances stay instances).");
                actions->AddChild(unpackBtn);
                auto unpackAllBtn = NoxUI::Button("Unpack Completely", [this, entity]() { ConfirmInspector("Unpack Completely", "Remove this prefab link and every nested link?", [this, entity]()
                {
                    PrefabInstance::UnpackCompletely(*m_Context, entity);
                    NotifyMutated(true);
                }); }).Tooltip("Ordinary entities all the way down: the instances inside it are unpacked too.");
                actions->AddChild(unpackAllBtn);
                c.Body->AddChild(actions);

                // Overrides: what differs from the prefab (worked out from the spawned entities).
                const std::vector<PrefabInstance::OverrideEntry> overrides = PrefabInstance::ListOverrides(*m_Context, entity);
                c.AddSubheader("Overrides (" + std::to_string(overrides.size()) + ")",
                               "What you change on this instance (fields, components, entities) is kept on it as an override. Revert drops it; Apply writes it into the prefab (every instance takes it).");
                if (overrides.empty())
                    c.AddStatusNote("Nothing differs from the prefab.");
                using Kind = PrefabInstance::OverrideEntry::EntryKind;
                const auto componentName = [](std::string name)
                {
                    if (name.size() > 9 && name.compare(name.size() - 9, 9, "Component") == 0)
                        name.resize(name.size() - 9);
                    return name;
                };
                const bool nested = entity.HasComponent<PrefabNodeComponent>();
                constexpr int pageSize = 24;
                int matches = 0;
                for (size_t i = 0; i < overrides.size(); ++i)
                {
                    const PrefabInstance::OverrideEntry& entry = overrides[i];
                    const std::string target = entry.TargetName.empty() ? std::string("?") : entry.TargetName;
                    std::string label;
                    switch (entry.Kind)
                    {
                    case Kind::Property: label = target + ": " + componentName(entry.Component) + "." + entry.Field + " = " + PrettyOverrideValue(entry.Value); break;
                    case Kind::RemovedEntity: label = "- Entity: " + target + " (deleted)"; break;
                    case Kind::RemovedComponent: label = "- Component: " + target + " / " + componentName(entry.Component); break;
                    case Kind::AddedComponent: label = "+ Component: " + target + " / " + componentName(entry.Component); break;
                    case Kind::AddedEntity: label = "+ Entity: " + entry.Name + " (below " + target + ")"; break;
                    }
                    if (!MatchesFilter(filterLower, "Prefab Instance Overrides " + label)) continue;
                    if (matches++ / pageSize != m_OverridePage) continue;
                    auto row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                    row->StyleClass = "FieldRow";
                    row->WidthMode = NoxUI::UISizeMode::Fill;
                    Ref<NoxUI::UILabel> text(new NoxUI::UILabel(label));
                    text->StyleClass = "InspectorNote";
                    text->StyleVariant = "prefab";
                    text->WidthMode = NoxUI::UISizeMode::Fill;
                    text->VAlign = NoxUI::UIAlignment::Center;
                    text->WordWrap = true;
                    text->Tooltip = label;
                    row->AddChild(text);
                    // (the entry is copied into each button: the list is worked out again after any of them runs)
                    auto revert = NoxUI::Button("Revert", [this, entity, entry]() mutable
                    {
                        PrefabInstance::RevertOverride(*m_Context, entity, &entry);
                        NotifyMutated(true);
                    }).Tooltip("Back to the prefab's value for this one.");
                    row->AddChild(revert);
                    auto apply = NoxUI::Button("Apply", [this, entity, entry]() { ConfirmInspector("Apply", "Write this override to the prefab file for all instances?", [this, entity, entry]() mutable
                    {
                        const AssetHandle applied = entity.GetComponent<PrefabInstanceComponent>().Prefab;
                        if (PrefabInstance::ApplyOverride(*m_Context, entity, entry))
                            AssetPreviewRenderer::Get().Invalidate(applied);
                        NotifyMutated(true);
                    }); }).Tooltip("Writes this change into the prefab file now: every instance takes it.");
                    row->AddChild(apply);
                    if (nested)
                    {
                        auto outer = NoxUI::Button("Apply to Outer", [this, entity, entry]() { ConfirmInspector("Apply to Outer", "Write this override to the outer prefab for all instances?", [this, entity, entry]() mutable
                        {
                            Entity outerRoot = m_Context->GetEntityByUUID(entity.GetComponent<PrefabNodeComponent>().Instance);
                            const AssetHandle applied = outerRoot && outerRoot.HasComponent<PrefabInstanceComponent>() ? outerRoot.GetComponent<PrefabInstanceComponent>().Prefab : AssetHandle(0);
                            if (PrefabInstance::ApplyOverrideToOuter(*m_Context, entity, entry) && applied != 0)
                                AssetPreviewRenderer::Get().Invalidate(applied);
                            NotifyMutated(true);
                        }); }).Tooltip("Writes this change into the prefab this instance is part of (its own prefab stays as it is).");
                        row->AddChild(outer);
                    }
                    c.AddRow("", row);
                }
                const int last = std::max(0, (matches - 1) / pageSize);
                if (m_OverridePage > last) { m_OverridePage = last; m_Dirty = true; }
                if (last)
                {
                    auto paging = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 4.f);
                    if (m_OverridePage) paging->AddChild(NoxUI::Button("Previous", [this]() { --m_OverridePage; m_Dirty = true; }));
                    if (m_OverridePage < last) paging->AddChild(NoxUI::Button("Next", [this]() { ++m_OverridePage; m_Dirty = true; }));
                    c.Body->AddChild(paging);
                }
                // An edit to the instance (a field typed, a child added) changes the list: worked out again twice a second while no
                // mouse button is held (a rebuild in the middle of a drag would end the drag), the card rebuilt when it differs.
                NoxUI::AppendSync(*c.Body, [this, id = entity.GetUUID(), builtCount = overrides.size(), frame = 0]() mutable
                {
                    if (++frame < 30 || NoxUI::UIContext::IsMouseButtonHeld())
                        return;
                    frame = 0;
                    Entity now = m_Context ? m_Context->GetEntityByUUID(id) : Entity();
                    if (now && now.HasComponent<PrefabInstanceComponent>() && PrefabInstance::ListOverrides(*m_Context, now).size() != builtCount)
                        m_Dirty = true;
                });
                if (!overrides.empty())
                {
                    auto revertAll = NoxUI::Button("Revert All (" + std::to_string(overrides.size()) + ")", [this, entity]() { ConfirmInspector("Revert All", "Discard all overrides, including those outside the current filter and page?", [this, entity]()
                    {
                        PrefabInstance::RevertOverride(*m_Context, entity, nullptr);
                        NotifyMutated(true);
                    }); });
                    c.AddRow("", revertAll);
                }
            });
        }

        if (entity.HasComponent<PrefabNodeComponent>())
        {
            Entity instance = m_Context->GetEntityByUUID(entity.GetComponent<PrefabNodeComponent>().Instance);
            makeCard("Prefab Node", false, {}, {}, [this, instance](CardBuilder& c) mutable
            {
                c.AddReadonly("Instance", instance ? instance.GetName() : "(missing)");
                if (instance && m_OnSelectEntity)
                {
                    auto selBtn = NoxUI::Button("Select Instance Root", [this, instance]() { m_OnSelectEntity(instance); });
                    c.AddRow("Navigate", selBtn);
                }
            });
        }

        // Transform Component
        if (entity.HasComponent<TransformComponent>())
        {
            makeCard("Transform", false,
                     [entity]() mutable
                     {
                         auto& tc = entity.GetComponent<TransformComponent>();
                         tc.Translation = glm::dvec3(0.0);
                         tc.Rotation = glm::vec3(0.0f);
                         tc.Scale = glm::vec3(1.0f);
                         entity.MarkTransformDirty();
                     },
                     {},
                     [this, entity](CardBuilder& c) mutable
                     {
                         auto& tc = entity.GetComponent<TransformComponent>();

                         const double largest = std::max({ std::abs(tc.Translation.x), std::abs(tc.Translation.y), std::abs(tc.Translation.z) });
                         const LengthUnitInfo unit = GetLengthUnitInfo(static_cast<float>(largest));
                         const float posSpeed = unit.Meters ? 0.05f : 5.0f;

                         NoxUI::UIPropertyRows rows(c.Body, c.Context);
                         auto style = rows.GetStyle();
                         style.Variant = "transform";
                         rows.SetStyle(style);
                         const bool offset = m_Selection.size() > 1 && m_Options.Map["Offset"];
                         for (int kind = 0; kind < 3; ++kind)
                         {
                             const double factor = kind == 0 ? unit.Factor : kind == 1 ? glm::radians(1.0) : 1.0;
                             auto readAxis = [kind, factor](Entity e, int i) {
                                 const auto& t = e.GetComponent<TransformComponent>();
                                 return float((kind == 0 ? t.Translation[i] : kind == 1 ? t.Rotation[i] : t.Scale[i]) / factor);
                             };
                             auto edit = NoxUI::MakeUI<NoxUI::UIVectorEdit>(3, glm::vec4(0.f), kind == 0 ? posSpeed : kind == 1 ? .5f : .01f);
                             auto apply = [this, entity, kind, factor, offset](int i, float v, bool reset) {
                                 auto update = [&](Entity e) {
                                     if (!e || !e.HasComponent<TransformComponent>() || m_Context->IsEntityLocked(e)) return;
                                     const bool add = offset && !reset;
                                     if (add && kind == 0 && e.HasComponent<RelationshipComponent>())
                                     {
                                         auto parent = m_Context->GetEntityByUUID(e.GetComponent<RelationshipComponent>().Parent);
                                         if (parent && !m_Context->IsEntityLocked(parent) && std::find(m_Selection.begin(), m_Selection.end(), parent) != m_Selection.end()) return;
                                     }
                                     auto& t = e.GetComponent<TransformComponent>();
                                     if (kind == 0) t.Translation[i] = (add ? t.Translation[i] : 0.) + v * factor;
                                     if (kind == 1) t.Rotation[i] = (add ? t.Rotation[i] : 0.f) + float(v * factor);
                                     if (kind == 2)
                                     {
                                         const float old = t.Scale[i], next = (add ? old : 0.f) + v;
                                         if (!reset && m_Options.Map["Link"] && std::abs(old) > 1e-7f)
                                             t.Scale *= next / old;
                                         t.Scale[i] = next;
                                     }
                                     e.MarkTransformDirty();
                                 };
                                 if (m_Selection.size() <= 1) update(entity);
                                 else for (Entity e : m_Selection) update(e);
                                 NotifyMutated(false);
                             };
                             auto previous = std::make_shared<glm::vec3>(0.f);
                             edit->OnAxisChanged = [apply, previous, offset](int i, float v) {
                                 apply(i, offset ? v - (*previous)[i] : v, false);
                                 (*previous)[i] = v;
                             };
                             for (int i = 0; i < 3; ++i)
                             {
                                 auto* axis = edit->Axis(i);
                                 axis->StyleClasses.emplace_back("TransformAxis");
                                 axis->ResetOnPrefixClick = true;
                                 axis->OnPrefixClick = [apply, i, kind]() { apply(i, kind == 2 ? 1.f : 0.f, true); };
                                 axis->OnCommitted = [previous, i, offset, axis](float) {
                                     (*previous)[i] = 0.f;
                                     if (offset) axis->Value = 0.f;
                                 };
                             }
                             auto sync = [this, entity, raw = Raw(edit), readAxis, offset]() {
                                 if (!entity || raw->IsEditing()) return;
                                 glm::vec4 values(0.f);
                                 for (int i = 0; i < 3; ++i)
                                 {
                                     if (!offset) values[i] = readAxis(entity, i);
                                     raw->Axis(i)->Mixed = !offset && std::any_of(m_Selection.begin(), m_Selection.end(), [&](Entity e) {
                                         return e && e.HasComponent<TransformComponent>() && readAxis(e, i) != values[i];
                                     });
                                 }
                                 raw->SetValue(values, false);
                             };
                             sync();
                             NoxUI::AppendSync(*Raw(edit), sync);
                             rows.Row(kind == 0 ? "Position" : kind == 1 ? "Rotation" : "Scale", edit,
                                 kind == 0 ? (unit.Meters ? "Local position in meters" : "Local position in centimeters") :
                                 kind == 1 ? "Local rotation in degrees" : "Local scale");
                         }
                     });
        }

        // Model Instance
        if (entity.HasComponent<ModelInstanceComponent>())
        {
            makeCard("Model Instance", true, {},
                     [entity]() mutable { entity.RemoveComponent<ModelInstanceComponent>(); },
                     [this, entity](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<ModelInstanceComponent>();
                         c.AddReadonly("Model", AssetDisplayName(comp.Model));
                         c.AddReadonly("Status", !comp.Model ? "No model assigned" : comp.Spawned ? "Spawned" : "Loading");
                         if (!comp.RemovedNodes.empty())
                         {
                             auto restoreBtn = NoxUI::Button("Restore Removed Nodes (" + std::to_string(comp.RemovedNodes.size()) + ")",
                                 [this, entity]() { ModelInstance::Respawn(*m_Context, entity); NotifyMutated(true); });
                             c.AddRow("Nodes", restoreBtn);
                         }
                         auto splitBtn = NoxUI::Button("Split Into Separate Entities", [this, entity]()
                         {
                             m_PendingSplit = Entity(entity).GetUUID();
                         });
                         splitBtn->SetEnabled(comp.Spawned && !m_Context->IsRunning());
                         c.AddRow("Convert", splitBtn);
                     });
        }

        // Mesh Component
        if (entity.HasComponent<MeshComponent>())
        {
            makeCard("Mesh", true,
                     [entity]() mutable
                     {
                         auto& comp = entity.GetComponent<MeshComponent>();
                         comp.SubmeshIndex = 0;
                         comp.SubmeshCount = 1;
                         comp.MorphWeights.clear();
                         entity.PatchComponent<MeshComponent>();
                     },
                     [entity]() mutable { entity.RemoveComponent<MeshComponent>(); },
                     [this, entity, &assetSearch](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<MeshComponent>();
                         AssetFieldDesc mesh;
                         mesh.AssignmentRow = true;
                         mesh.Compact = m_Options.Map["CompactAssets"];
                         mesh.Current = comp.Mesh;
                         mesh.Types = {AssetType::Mesh, AssetType::StaticMesh, AssetType::MeshSource};
                         mesh.Tooltip = AssetDisplayName(comp.Mesh);
                         assetSearch["Mesh/Mesh Asset"] = mesh.Tooltip;
                         mesh.OnAssign = [this, entity](AssetHandle h) mutable {
                             if (!entity || !entity.HasComponent<MeshComponent>() || m_Context->IsEntityLocked(entity)) return;
                             auto& mc = entity.GetComponent<MeshComponent>();
                             mc.Mesh = h;
                             mc.SubmeshIndex = 0;
                             m_MaterialPart = 0;
                             entity.PatchComponent<MeshComponent>();
                             NotifyMutated(true);
                         };
                         c.AddRow("Asset", CreateAssetField(std::move(mesh)));
                         if (comp.Mesh != 0)
                         {
                             auto patch = [entity]() mutable { entity.PatchComponent<MeshComponent>(); };
                             c.AddUInt32("Submesh Index", &comp.SubmeshIndex, 0, 0, patch);
                             c.AddUInt32("Submesh Count", &comp.SubmeshCount, 0, 0, patch);
                             c.AddBool("First Person", &comp.FirstPerson);

                             const auto targets = GetMeshMorphTargets(comp.Mesh);
                             for (const auto& [name, defaultWeight] : targets)
                             {
                                 const auto found = comp.MorphWeights.find(name);
                                 float weight = found != comp.MorphWeights.end() ? found->second : defaultWeight;
                                 auto slider = CreateSliderField(weight, 0.0f, 1.0f, [entity, name](float v) mutable
                                 {
                                     entity.GetComponent<MeshComponent>().MorphWeights[name] = v;
                                 });
                                 c.AddRow("Morph: " + name, slider);
                             }
                             if (!targets.empty() && !comp.MorphWeights.empty())
                             {
                                 auto resetMorphBtn = NoxUI::Button("Reset Morphs to Defaults", [this, entity]() mutable
                                 {
                                     entity.GetComponent<MeshComponent>().MorphWeights.clear();
                                     NotifyMutated(true);
                                 });
                                 c.AddRow("Morphs", resetMorphBtn);
                             }
                         }
                     });
        }

        // Material Component
        if (entity.HasComponent<MaterialComponent>())
        {
            makeCard("Material", true,
                     [entity]() mutable
                     {
                         entity.GetComponent<MaterialComponent>().MaterialAssets.clear();
                         // Assignment reset leaves existing instance and graph values intact.
                         entity.PatchComponent<MaterialComponent>();
                     },
                     [entity]() mutable { entity.RemoveComponent<MaterialComponent>(); },
                     [this, entity, &partIndices, &assetSearch, &filterLower](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<MaterialComponent>();
                         auto setOverride = [this, entity](size_t slot, AssetHandle material) mutable
                         {
                             if (!entity || !entity.HasComponent<MaterialComponent>() || m_Context->IsEntityLocked(entity)) return;
                             auto& mc = entity.GetComponent<MaterialComponent>();
                             if (mc.MaterialAssets.size() <= slot)
                                 mc.MaterialAssets.resize(slot + 1, AssetHandle(0));
                             mc.MaterialAssets[slot] = material;
                             while (!mc.MaterialAssets.empty() && mc.MaterialAssets.back() == 0)
                                 mc.MaterialAssets.pop_back();
                             entity.PatchComponent<MaterialComponent>();
                             NotifyMutated(true);
                         };

                         const std::vector<AssetHandle>* meshMaterials = nullptr;
                         size_t first = 0, end = comp.MaterialAssets.size();
                         std::vector<std::string> names;
                         if (entity.HasComponent<MeshComponent>())
                         {
                             const auto& mc = entity.GetComponent<MeshComponent>();
                             auto bind = [&](const auto* mesh) {
                                 if (!mesh) return;
                                 meshMaterials = &mesh->GetMaterialAssets();
                                 end = std::max({end, meshMaterials->size(), mesh->GetSubMeshCount()});
                                 names.resize(end);
                                 for (size_t i = 0; i < mesh->GetSubMeshCount(); ++i)
                                     names[i] = mesh->GetSubmeshName(i);
                                 if (!m_Options.Map["Advanced"] && (filterLower.empty() || MatchesFilter(filterLower, "Material")) && !m_ModifiedOnly && !m_FavoritesOnly)
                                 {
                                     first = std::min<size_t>(mc.SubmeshIndex, end);
                                     if (mc.SubmeshCount != UINT32_MAX)
                                         end = std::min(end, first + std::max(mc.SubmeshCount, 1u));
                                 }
                             };
                             if (mc.Mesh != 0 && AssetManager::IsAssetHandleValid(mc.Mesh))
                             {
                                 const auto type = AssetManager::GetAssetType(mc.Mesh);
                                 if (type == AssetType::StaticMesh) bind(AssetManager::FindLoadedAsset<StaticMesh>(mc.Mesh));
                                 else if (type == AssetType::Mesh || type == AssetType::MeshSource) bind(AssetManager::FindLoadedAsset<Mesh>(mc.Mesh));
                             }
                         }
                         if (!end) end = 1;
                         names.resize(end);
                         if (first >= end) first = 0;
                         std::vector<std::string> parts;
                         for (size_t slot = first; slot < end; ++slot)
                         {
                             std::string name = names[slot];
                             if (name.empty() || name == "Default")
                                 name = end == 1 ? "Material" : "Part " + std::to_string(slot + 1);
                             const auto baseName = name;
                             for (size_t suffix = 2; partIndices.contains(name) || name == "Part" || name == "Look"; ++suffix)
                                 name = baseName + " (" + std::to_string(suffix) + ")";
                             partIndices[name] = slot;
                             parts.push_back(name);
                         }
                         // Leave the same trailing column as the Open and Actions icons.
                         auto addChoice = [&c](const std::string& label, const Ref<NoxUI::UIDropdown>& choice, const std::string& tip) {
                             choice->WidthMode = NoxUI::UISizeMode::Fill;
                             auto field = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.f);
                             field->StyleClass = "InspectorAsset";
                             field->WidthMode = NoxUI::UISizeMode::Fill;
                             field->AddChild(choice);
                             auto space = NoxUI::MakeUI<NoxUI::UIElement>();
                             space->StyleClass = "AssignmentRail";
                             field->AddChild(space);
                             c.AddRow(label, field, tip);
                         };
                         const bool focused = m_Options.Map["FocusedMaterial"] && parts.size() > 1 &&
                             filterLower.empty() && !m_ModifiedOnly && !m_FavoritesOnly;
                         if (focused)
                         {
                             if (m_MaterialPart < first || m_MaterialPart >= end) m_MaterialPart = first;
                             auto choosePart = NoxUI::MakeUI<NoxUI::UIDropdown>(c.Context, parts, static_cast<int>(m_MaterialPart - first), [this, first](int idx) {
                                 if (idx >= 0) m_MaterialPart = first + size_t(idx);
                                 m_Dirty = true;
                             });
                             addChoice("Part", choosePart, "Choose which part to assign.");
                             partIndices["Material"] = m_MaterialPart;
                         }
                         for (size_t slot = first; slot < end; ++slot)
                         {
                             if (focused && slot != m_MaterialPart) continue;
                             const AssetHandle assigned = slot < comp.MaterialAssets.size() ? comp.MaterialAssets[slot] : AssetHandle(0);
                             AssetHandle handle = assigned;
                             if (handle == 0 && meshMaterials && slot < meshMaterials->size()) handle = (*meshMaterials)[slot];
                             const bool valid = handle != 0 && AssetManager::IsAssetHandleValid(handle) &&
                                                AssetManager::GetAssetType(handle) == AssetType::Material;
                             const auto& part = parts[slot - first];
                             AssetFieldDesc mat;
                             mat.Current = valid ? handle : AssetHandle(0);
                             mat.Types = {AssetType::Material};
                             mat.AssignmentRow = true;
                             mat.Compact = m_Options.Map["CompactAssets"];
                             mat.Overridden = assigned != 0;
                             mat.EmptyText = meshMaterials ? "Use mesh default" : "Clear material";
                             mat.Placeholder = handle != 0 ? "Missing material" : "None";
                             mat.Tooltip = part + " · " + (valid ? AssetDisplayName(handle) : mat.Placeholder);
                             assetSearch["Material/Slot " + std::to_string(slot)] = mat.Tooltip;
                             mat.OnAssign = [setOverride, slot](AssetHandle picked) mutable { setOverride(slot, picked); };
                             mat.ExtraActions = [this, handle, assigned, valid, slot, setOverride, hasMesh = meshMaterials != nullptr]() mutable {
                                 std::vector<NoxUI::UIMenuItem> items;
                                 items.push_back({"Copy material", "", [this, handle]() { m_CopiedMaterial = handle; }, false, valid});
                                 const bool canPaste = m_CopiedMaterial != 0 && AssetManager::IsAssetHandleValid(m_CopiedMaterial) &&
                                     AssetManager::GetAssetType(m_CopiedMaterial) == AssetType::Material;
                                 items.push_back({"Paste material", "", [this, slot, setOverride]() mutable {
                                     setOverride(slot, m_CopiedMaterial);
                                 }, false, canPaste});
                                 Ref<Material> slotMaterial = valid && AssetManager::IsAssetHandleValid(handle)
                                     ? AssetManager::GetAsset<Material>(handle) : nullptr;
                                 // An independent copy of the material's asset, assigned to this slot.
                                 std::function<void()> makeUnique;
                                 if (slotMaterial)
                                 {
                                     makeUnique = [handle, mat = slotMaterial, slot, setOverride]() mutable
                                     {
                                         if (!Project::GetActive() || !Project::GetActive()->GetEditorAssetManager())
                                             return;
                                         auto mgr = Project::GetActive()->GetEditorAssetManager();
                                         const auto& metadata = mgr->GetMetadata(handle);
                                         std::filesystem::path uniquePath = metadata.FilePath.parent_path() /
                                             (metadata.FilePath.stem().string() + "_Instance_" +
                                              std::to_string(static_cast<uint64_t>(AssetHandle())) + ".nmat");
                                         std::error_code ec;
                                         if (std::filesystem::exists(Project::GetActiveAssetDirectory() / uniquePath, ec) || ec) return;
                                         if (MaterialSerializer::Serialize(Project::GetActiveAssetDirectory() / uniquePath, mat->GetData()))
                                         {
                                             mgr->ImportAsset(uniquePath, uniquePath, AssetType::Material);
                                             for (const auto& [uniqueHandle, uniqueMeta] : mgr->GetAssetRegistry())
                                             {
                                                 if (uniqueMeta.Type == AssetType::Material && uniqueMeta.FilePath == uniquePath)
                                                 {
                                                     setOverride(slot, uniqueHandle);
                                                     break;
                                                 }
                                             }
                                         }
                                     };
                                 }
                                 if (makeUnique) items.push_back({"Make Unique", "", makeUnique});
                                 if (assigned != 0) items.push_back({hasMesh ? "Use mesh default" : "Clear material", "",
                                     [slot, setOverride]() mutable { setOverride(slot, AssetHandle(0)); }});
                                 return items;
                             };
                             c.AddRow(focused ? "Material" : part, CreateAssetField(std::move(mat)));
                         }
                         const auto variants = MaterialVariants::List(*m_Context, entity);
                         if (!variants.empty())
                         {
                             const auto current = MaterialVariants::Current(*m_Context, entity);
                             std::vector<std::string> looks{"Default"};
                             looks.insert(looks.end(), variants.begin(), variants.end());
                             int index = 0;
                             if (!current) { index = static_cast<int>(looks.size()); looks.push_back("Custom"); }
                             else if (!current->empty())
                                 index = static_cast<int>(std::find(looks.begin(), looks.end(), *current) - looks.begin());
                             auto chooseLook = NoxUI::MakeUI<NoxUI::UIDropdown>(c.Context, looks, index, [this, entity, variants](int idx) mutable {
                                 m_Dirty = true;
                                 if (idx < 0 || size_t(idx) > variants.size()) return;
                                 ConfirmInspector("Apply look", "Replace material assignments on this model and its children?",
                                     [this, entity, look = idx ? variants[idx - 1] : std::string()]() mutable {
                                         if (entity && !m_Context->IsEntityLocked(entity) && MaterialVariants::Select(*m_Context, entity, look))
                                             NotifyMutated(true);
                                     });
                             });
                             addChoice("Look", chooseLook, "Imported material sets for this model and its children.");
                         }
                     });
        }

        // Lights & Environment
        auto shadowLink = [this](CardBuilder& c, ShadowMode mode, bool casts, const char* label, bool fixedSamples = false)
        {
            if ((mode == ShadowMode::Rays && !fixedSamples) || !casts) return;
            auto link = NoxUI::MakeUI<NoxUI::UIButton>(mode == ShadowMode::Rays ? "Ray Traced" : mode == ShadowMode::Maps ? "Shadow Maps" : "Off", m_OpenRendererSettings);
            link->Icon = "lucide:external-link";
            link->AutoIcon = false;
            link->WidthMode = NoxUI::UISizeMode::Fill;
            link->StyleClasses = { "SunSettingsLink" };
            link->Tooltip = "Open Renderer Settings > Shadows. The renderer setting applies across the scene.";
            c.AddRow(label, link);
        };
        makeReflectedCard(TypeRegistry::Get().Find<DirectionalLightComponent>(), [&, entity](CardBuilder& c) mutable
        {
            shadowLink(c, m_SunMode, entity.GetComponent<DirectionalLightComponent>().CastShadows, "Sun Shadows");
        });
        makeReflectedCard(TypeRegistry::Get().Find<PointLightComponent>(), [&, entity](CardBuilder& c) mutable
        {
            shadowLink(c, m_LocalMode, entity.GetComponent<PointLightComponent>().CastShadows, "Local Shadows");
        });
        makeReflectedCard(TypeRegistry::Get().Find<SpotLightComponent>(), [&, entity](CardBuilder& c) mutable
        {
            shadowLink(c, m_LocalMode, entity.GetComponent<SpotLightComponent>().CastShadows, "Local Shadows");
        });
        makeReflectedCard(TypeRegistry::Get().Find<RectLightComponent>(), [&, entity](CardBuilder& c) mutable
        {
            shadowLink(c, m_LocalMode, entity.GetComponent<RectLightComponent>().CastShadows, "Local Shadows", true);
        });
        makeReflectedCard(TypeRegistry::Get().Find<DiscLightComponent>(), [&, entity](CardBuilder& c) mutable
        {
            shadowLink(c, m_LocalMode, entity.GetComponent<DiscLightComponent>().CastShadows, "Local Shadows", true);
        });
        makeReflectedCard(TypeRegistry::Get().Find<ReflectionProbeComponent>(), [this, entity](CardBuilder& c) mutable
        {
            const bool supplied = entity.GetComponent<ReflectionProbeComponent>().Source == ReflectionProbeSource::SpecifiedCubemap;
            if (supplied && entity.GetComponent<ReflectionProbeComponent>().CubemapPath.empty()) return;
            auto refresh = NoxUI::Button(supplied ? "Reload" : "Recapture", [this, entity]() mutable
            {
                auto request = [&](Entity e) {
                    if (e && e.HasComponent<ReflectionProbeComponent>() && !m_Context->IsEntityLocked(e))
                        ++e.GetComponent<ReflectionProbeComponent>().Revision;
                };
                if (m_Selection.size() > 1) for (Entity e : m_Selection) request(e);
                else request(entity);
            });
            refresh->Icon = "lucide:rotate-cw";
            refresh->WidthMode = NoxUI::UISizeMode::Fill;
            refresh->StyleClasses = { "SunSettingsLink" };
            c.AddRow("Capture", refresh);
        });
        makeReflectedCard(TypeRegistry::Get().Find<IrradianceVolumeComponent>(), [this, entity](CardBuilder& c) mutable
        {
            auto grid = NoxUI::Label("");
            auto status = NoxUI::Label("");
            for (auto* line : { Raw(grid), Raw(status) })
            {
                line->StyleClass = "InspectorReadonly";
                line->WordWrap = true;
                line->WidthMode = NoxUI::UISizeMode::Fill;
            }
            status->StyleClass = "InspectorNote";
            status->StyleVariant = "warning";
            auto recapBtn = NoxUI::Button("Recapture", [this, entity]() mutable
            {
                auto* renderer = Application::Get().GetRenderer();
                if (renderer && entity && entity.HasComponent<IrradianceVolumeComponent>() &&
                    !m_Context->IsEntityLocked(entity) && renderer->activeIrradianceVolumeId() == uint64_t(entity.GetUUID()))
                    ++entity.GetComponent<IrradianceVolumeComponent>().Revision;
            });
            recapBtn->Icon = "lucide:rotate-cw";
            recapBtn->WidthMode = NoxUI::UISizeMode::Fill;
            recapBtn->StyleClasses = { "SunSettingsLink" };
            auto update = [entity, info = Raw(grid), state = Raw(status), button = Raw(recapBtn)]() mutable {
                if (!entity || !entity.HasComponent<IrradianceVolumeComponent>() || !entity.HasComponent<WorldTransformComponent>()) return;
                const auto& v = entity.GetComponent<IrradianceVolumeComponent>();
                const auto& w = entity.GetComponent<WorldTransformComponent>().WorldMatrix;
                const auto n = Renderer::IrradianceGridCounts(v.Extents,
                    {glm::length(glm::vec3(w[0])), glm::length(glm::vec3(w[1])), glm::length(glm::vec3(w[2]))}, v.ProbeSpacing);
                const auto total = n.x * n.y * n.z;
                info->Text = std::format("{} × {} × {}   ·   {} probes{}", n.x, n.y, n.z, total,
                    std::max({n.x,n.y,n.z}) == 32 ? "   ·   32 per axis limit" : "");
                const auto* renderer = Application::Get().GetRenderer();
                const uint64_t active = renderer ? renderer->activeIrradianceVolumeId() : 0;
                button->SetEnabled(active && active == uint64_t(entity.GetUUID()));
                if (!active) state->Text = "Inactive · Raster Probe Volume unavailable";
                else if (active != uint64_t(entity.GetUUID())) state->Text = "Inactive · Another volume was submitted first";
                else if (renderer->getIrradianceProbeCount() != total) state->Text = "Updating grid";
                else if (auto pending = renderer->getIrradianceProbesQueued())
                    state->Text = std::format("{} / {} captured", total - std::min(pending, total), total);
                else state->Text = std::format("Ready · {} probes", total);
            };
            update();
            NoxUI::AppendSync(*grid, update);
            status->Tooltip = "Window > Renderer Settings > Raster GI, Fog and Probes > Raster Probe Volume (Diffuse GI)";
            c.Body->AddChild(grid);
            c.Body->AddChild(status);
            c.AddRow("Capture", recapBtn);
        });
        makeReflectedCard(EnvironmentInspector(TypeRegistry::Get().Find<EnvironmentLightComponent>()));

        // Camera
        if (entity.HasComponent<CameraComponent>())
        {
            makeCard("Camera", true,
                     [entity]() mutable { entity.GetComponent<CameraComponent>() = CameraComponent{}; },
                     [entity]() mutable { entity.RemoveComponent<CameraComponent>(); },
                     [this, entity](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<CameraComponent>();
                         auto& cam = comp.Camera;
                         c.AddBool("Primary", &comp.Primary);
                         c.AddBool("Auto Exposure", &comp.AutoExposure);
                         if (!comp.AutoExposure)
                             c.AddFloat("Manual EV100", &comp.ManualEV100, 0.1f, -10.0f, 20.0f, "{:.1f}");
                         c.AddFloat("Exposure Comp", &comp.ExposureCompensation, 0.05f, -12.0f, 12.0f);
                         if (comp.AutoExposure)
                         {
                             c.AddFloat("Min EV", &comp.AutoExposureMinEV, 0.1f, -16.0f, 16.0f);
                             c.AddFloat("Max EV", &comp.AutoExposureMaxEV, 0.1f, -16.0f, 16.0f);
                         }
                         c.AddEnum("Projection", { "Perspective", "Orthographic" }, static_cast<int>(cam.GetProjectionType()),
                             [&cam](int idx) { cam.SetProjectionType(static_cast<SceneCamera::ProjectionType>(idx)); });
                         if (cam.GetProjectionType() == SceneCamera::ProjectionType::Perspective)
                         {
                             float fovDeg = glm::degrees(cam.GetPerspectiveVerticalFOV());
                             auto fovDrag = NoxUI::MakeUI<NoxUI::UIDragScalar>(fovDeg, 0.5f, [this, &cam](float v)
                             {
                                 cam.SetPerspectiveVerticalFOV(glm::radians(std::clamp(v, 5.0f, 175.0f)));
                                 NotifyMutated(false);
                             });
                             fovDrag->WidthMode = NoxUI::UISizeMode::Fill;
                             fovDrag->Min = 5.0f;
                             fovDrag->Max = 175.0f;
                             c.AddRow("Vertical FOV", fovDrag);
                             c.AddFloat("First Person FOV", &comp.FirstPersonFOV, 0.5f, 0.0f, 170.0f, "{:.1f}");
                             c.AddFloat("First Person Scale", &comp.FirstPersonScale, 0.01f, 0.01f, 1.0f, "{:.2f}");

                             const float nearFactor = GetLengthUnitInfo(cam.GetPerspectiveNearClip()).Factor;
                             const char* nearSuffix = GetLengthUnitInfo(cam.GetPerspectiveNearClip()).Suffix;
                             auto nearDrag = NoxUI::MakeUI<NoxUI::UIDragScalar>(cam.GetPerspectiveNearClip() / nearFactor, 0.01f, [this, &cam, nearFactor](float d)
                             {
                                 cam.SetPerspectiveNearClip(std::max(0.001f, d * nearFactor));
                                 NotifyMutated(false);
                             });
                             nearDrag->WidthMode = NoxUI::UISizeMode::Fill;
                             c.AddRow(std::string("Near Clip (") + nearSuffix + ")", nearDrag);

                             const float farFactor = GetLengthUnitInfo(cam.GetPerspectiveFarClip()).Factor;
                             const char* farSuffix = GetLengthUnitInfo(cam.GetPerspectiveFarClip()).Suffix;
                             auto farDrag = NoxUI::MakeUI<NoxUI::UIDragScalar>(cam.GetPerspectiveFarClip() / farFactor, 1.0f, [this, &cam, farFactor](float d)
                             {
                                 cam.SetPerspectiveFarClip(std::max(1.0f, d * farFactor));
                                 NotifyMutated(false);
                             });
                             farDrag->WidthMode = NoxUI::UISizeMode::Fill;
                             c.AddRow(std::string("Far Clip (") + farSuffix + ")", farDrag);
                         }
                         else
                         {
                             float orthoSize = cam.GetOrthographicSize();
                             auto sizeDrag = NoxUI::MakeUI<NoxUI::UIDragScalar>(orthoSize, 0.1f, [this, &cam](float v)
                             {
                                 cam.SetOrthographicSize(std::max(0.01f, v));
                                 NotifyMutated(false);
                             });
                             sizeDrag->WidthMode = NoxUI::UISizeMode::Fill;
                             c.AddRow("Ortho Size", sizeDrag);
                             c.AddBool("Fixed Aspect Ratio", &comp.FixedAspectRatio);
                         }
                     });
        }

        // Script Component
        if (entity.HasComponent<ScriptComponent>())
        {
            makeCard("Script", true,
                     [entity]() mutable { entity.GetComponent<ScriptComponent>() = ScriptComponent{}; },
                     [entity]() mutable { entity.RemoveComponent<ScriptComponent>(); },
                     [this, entity](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<ScriptComponent>();
                         for (size_t idx = 0; idx < comp.ClassNames.size(); ++idx)
                         {
                             auto classRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                             classRow->StyleClass = "FieldRow";
                             classRow->WidthMode = NoxUI::UISizeMode::Fill;
                             auto classInput = NoxUI::MakeUI<NoxUI::UITextInput>(comp.ClassNames[idx], "Namespace.ClassName");
                             classInput->WidthMode = NoxUI::UISizeMode::Fill;
                             classInput->FlexWeight = 1.0f;
                             classInput->OnChanged = [this, &comp, idx](const std::string& v)
                             {
                                 if (idx < comp.ClassNames.size())
                                     comp.ClassNames[idx] = v;
                                 NotifyMutated(true);
                             };
                             classRow->AddChild(classInput);

                             auto removeBtn = NoxUI::Button("x", [this, &comp, idx]()
                             {
                                 if (idx < comp.ClassNames.size())
                                 {
                                     comp.EntityReferences.erase(comp.ClassNames[idx]);
                                     comp.FieldOverrides.erase(comp.ClassNames[idx]);
                                     comp.ClassNames.erase(comp.ClassNames.begin() + static_cast<ptrdiff_t>(idx));
                                 }
                                 NotifyMutated(true);
                             }).Tooltip("Remove script class");
                             removeBtn->IconReplacesText = true;
                             removeBtn->StyleClasses = { "RowIcon" }; // (a square button of the row's height)
                             classRow->AddChild(removeBtn);
                             c.AddRow("Class " + std::to_string(idx + 1), classRow);

                             const std::string& className = comp.ClassNames[idx];
                             if (!className.empty() && !ScriptEngine::EntityClassExists(className))
                             {
                                 auto errLabel = NoxUI::Label("Class not found in loaded script assembly");
                                 errLabel->StyleClass = "InspectorNote";
                                 errLabel->StyleVariant = "error";
                                 c.Body->AddChild(errLabel);
                                 continue;
                             }

                             if (ScriptEngine::EntityClassExists(className))
                             {
                                 for (const ScriptFieldInfo& field : ScriptEngine::GetExposedFields(className))
                                 {
                                     const std::string& fieldName = field.Name;
                                     if (field.Type == ScriptFieldType::Entity)
                                     {
                                         auto& ref = comp.EntityReferences[className][fieldName];
                                         Entity targetEnt;
                                         if (ref.IsModelNode())
                                             targetEnt = m_Context->GetEntityByUUID(ModelInstance::NodeUUID(ref.ModelInstance, ref.ModelNodeIndex));
                                         else if (ref.Entity != 0)
                                             targetEnt = m_Context->GetEntityByUUID(ref.Entity);

                                         std::vector<std::string> entNames = { "None" };
                                         std::vector<Entity> candidates = { Entity{} };
                                         int selectedIdx = 0;
                                         for (auto handle : m_Context->GetAllEntitiesWith<TagComponent>())
                                         {
                                             Entity cand(handle, m_Context.get());
                                             if (field.DisallowSelf && cand == entity)
                                                 continue;
                                             if (cand == targetEnt)
                                                 selectedIdx = static_cast<int>(candidates.size());
                                             entNames.push_back(cand.GetName());
                                             candidates.push_back(cand);
                                         }
                                         c.AddEnum(fieldName, std::move(entNames), selectedIdx, [&ref, candidates](int choice)
                                         {
                                             ref = {};
                                             if (choice > 0 && choice < static_cast<int>(candidates.size()))
                                             {
                                                 Entity picked = candidates[static_cast<size_t>(choice)];
                                                 if (picked.HasComponent<ModelNodeComponent>())
                                                 {
                                                     const auto& node = picked.GetComponent<ModelNodeComponent>();
                                                     ref.ModelInstance = node.Instance;
                                                     ref.ModelNodeIndex = node.NodeIndex;
                                                 }
                                                 else if (picked)
                                                 {
                                                     ref.Entity = picked.GetUUID();
                                                 }
                                             }
                                         }, field.Tooltip);
                                         continue;
                                     }

                                     auto findLiveInstance = [entityID = entity.GetUUID(), className]() -> ScriptInstanceHandle
                                     {
                                         IScriptBackend* backend = ScriptEngine::GetBackend();
                                         const auto* instances = ScriptEngine::GetInstances(entityID);
                                         if (!backend || !instances)
                                             return {};
                                         for (ScriptInstanceHandle handle : *instances)
                                             if (backend->GetInstanceClass(handle) == className)
                                                 return handle;
                                         return {};
                                     };
                                     auto pushLiveValue = [this, findLiveInstance, fieldName](const ScriptValue& val)
                                     {
                                         if (!m_Context || !m_Context->IsRunning())
                                             return;
                                         if (ScriptInstanceHandle live = findLiveInstance())
                                             ScriptEngine::GetBackend()->SetFieldValue(live, fieldName, val);
                                     };

                                     auto& overrides = comp.FieldOverrides[className];
                                     ScriptValue currentVal = overrides.contains(fieldName) ? overrides[fieldName] : field.DefaultValue;
                                     if (m_Context->IsRunning())
                                     {
                                         if (ScriptInstanceHandle live = findLiveInstance())
                                         {
                                             ScriptValue liveVal = ScriptEngine::GetBackend()->GetFieldValue(live, fieldName, field.Type);
                                             if (!std::holds_alternative<std::monostate>(liveVal))
                                                 currentVal = std::move(liveVal);
                                         }
                                     }
                                     const bool ranged = field.Max > field.Min;
                                     switch (field.Type)
                                     {
                                     case ScriptFieldType::Bool:
                                     {
                                         bool bv = std::get<bool>(currentVal);
                                         auto cb = CreateSwitch(bv, [this, &overrides, fieldName, pushLiveValue](bool next)
                                         {
                                             overrides[fieldName] = next;
                                             pushLiveValue(next);
                                             NotifyMutated(false);
                                         });
                                         cb->SetEnabled(!field.ReadOnly);
                                         c.AddRow(fieldName, cb, field.Tooltip);
                                         if (m_Context->IsRunning())
                                         {
                                             NoxUI::AppendSync(*cb, [cb = cb.get(), findLiveInstance, fieldName]()
                                             {
                                                 if (NoxUI::HasState(cb->GetState(), NoxUI::UIState::Pressed))
                                                     return;
                                                 if (ScriptInstanceHandle live = findLiveInstance())
                                                 {
                                                     ScriptValue v = ScriptEngine::GetBackend()->GetFieldValue(live, fieldName, ScriptFieldType::Bool);
                                                     if (const bool* b = std::get_if<bool>(&v))
                                                         cb->SetChecked(*b);
                                                 }
                                             });
                                         }
                                         break;
                                     }
                                     case ScriptFieldType::Int:
                                     {
                                         int32_t iv = std::get<int32_t>(currentVal);
                                         auto drag = NoxUI::MakeUI<NoxUI::UIDragScalar>(static_cast<float>(iv), 0.25f, [this, &overrides, fieldName, ranged, field, pushLiveValue](float next)
                                         {
                                             int32_t res = static_cast<int32_t>(std::round(next));
                                             if (ranged)
                                                 res = std::clamp(res, static_cast<int32_t>(field.Min), static_cast<int32_t>(field.Max));
                                             overrides[fieldName] = res;
                                             pushLiveValue(res);
                                             NotifyMutated(false);
                                         });
                                         drag->WidthMode = NoxUI::UISizeMode::Fill;
                                         drag->Format = "{:.0f}";
                                         drag->Step = 1.0f;
                                         if (ranged)
                                         {
                                             drag->Min = field.Min;
                                             drag->Max = field.Max;
                                         }
                                         drag->SetEnabled(!field.ReadOnly);
                                         c.AddRow(fieldName, drag, field.Tooltip);
                                         if (m_Context->IsRunning())
                                         {
                                             NoxUI::AppendSync(*Raw(drag), [drag = Raw(drag), findLiveInstance, fieldName]()
                                             {
                                                 if (drag->IsInteracting())
                                                     return;
                                                 if (ScriptInstanceHandle live = findLiveInstance())
                                                 {
                                                     ScriptValue v = ScriptEngine::GetBackend()->GetFieldValue(live, fieldName, ScriptFieldType::Int);
                                                     if (const int32_t* n = std::get_if<int32_t>(&v))
                                                         drag->Value = static_cast<float>(*n);
                                                 }
                                             });
                                         }
                                         break;
                                     }
                                     case ScriptFieldType::UInt:
                                     {
                                         uint32_t uv = std::get<uint32_t>(currentVal);
                                         auto drag = NoxUI::MakeUI<NoxUI::UIDragScalar>(static_cast<float>(uv), 0.25f, [this, &overrides, fieldName, ranged, field, pushLiveValue](float next)
                                         {
                                             uint32_t res = static_cast<uint32_t>(std::max(0.0f, std::round(next)));
                                             if (ranged)
                                                 res = std::clamp(res, static_cast<uint32_t>(std::max(0.0f, field.Min)), static_cast<uint32_t>(std::max(0.0f, field.Max)));
                                             overrides[fieldName] = res;
                                             pushLiveValue(res);
                                             NotifyMutated(false);
                                         });
                                         drag->WidthMode = NoxUI::UISizeMode::Fill;
                                         drag->Format = "{:.0f}";
                                         drag->Step = 1.0f;
                                         if (ranged)
                                         {
                                             drag->Min = std::max(0.0f, field.Min);
                                             drag->Max = std::max(0.0f, field.Max);
                                         }
                                         drag->SetEnabled(!field.ReadOnly);
                                         c.AddRow(fieldName, drag, field.Tooltip);
                                         if (m_Context->IsRunning())
                                         {
                                             NoxUI::AppendSync(*Raw(drag), [drag = Raw(drag), findLiveInstance, fieldName]()
                                             {
                                                 if (drag->IsInteracting())
                                                     return;
                                                 if (ScriptInstanceHandle live = findLiveInstance())
                                                 {
                                                     ScriptValue v = ScriptEngine::GetBackend()->GetFieldValue(live, fieldName, ScriptFieldType::UInt);
                                                     if (const uint32_t* n = std::get_if<uint32_t>(&v))
                                                         drag->Value = static_cast<float>(*n);
                                                 }
                                             });
                                         }
                                         break;
                                     }
                                     case ScriptFieldType::Float:
                                     {
                                         float factor = 1.0f;
                                         const bool hasUnit = !field.Unit.empty() && ScriptUnitFactor(field.Unit, factor);
                                         const float display = hasUnit ? std::get<float>(currentVal) / factor : std::get<float>(currentVal);
                                         auto drag = NoxUI::MakeUI<NoxUI::UIDragScalar>(display, 0.1f, [this, &overrides, fieldName, ranged, field, factor, hasUnit, pushLiveValue](float next)
                                         {
                                             float v = ranged ? std::clamp(next, field.Min, field.Max) : next;
                                             float raw = hasUnit ? (v * factor) : v;
                                             overrides[fieldName] = raw;
                                             pushLiveValue(raw);
                                             NotifyMutated(false);
                                         });
                                         drag->WidthMode = NoxUI::UISizeMode::Fill;
                                         if (ranged)
                                         {
                                             drag->Min = field.Min;
                                             drag->Max = field.Max;
                                         }
                                         drag->SetEnabled(!field.ReadOnly);
                                         c.AddRow(hasUnit ? (fieldName + " (" + field.Unit + ")") : fieldName, drag, field.Tooltip);
                                         if (m_Context->IsRunning())
                                         {
                                             NoxUI::AppendSync(*Raw(drag), [drag = Raw(drag), findLiveInstance, fieldName, factor, hasUnit]()
                                             {
                                                 if (drag->IsInteracting())
                                                     return;
                                                 if (ScriptInstanceHandle live = findLiveInstance())
                                                 {
                                                     ScriptValue v = ScriptEngine::GetBackend()->GetFieldValue(live, fieldName, ScriptFieldType::Float);
                                                     if (const float* f = std::get_if<float>(&v))
                                                         drag->Value = hasUnit ? (*f / factor) : *f;
                                                 }
                                             });
                                         }
                                         break;
                                     }
                                     case ScriptFieldType::String:
                                     {
                                         std::string sv = std::get<std::string>(currentVal);
                                         auto input = NoxUI::MakeUI<NoxUI::UITextInput>(sv);
                                         input->WidthMode = NoxUI::UISizeMode::Fill;
                                         input->ReadOnly = field.ReadOnly;
                                         input->OnChanged = [this, &overrides, fieldName, pushLiveValue](const std::string& next)
                                         {
                                             overrides[fieldName] = next;
                                             pushLiveValue(next);
                                             NotifyMutated(false);
                                         };
                                         c.AddRow(fieldName, input, field.Tooltip);
                                         break;
                                     }
                                     case ScriptFieldType::Vector3:
                                     {
                                         const glm::vec3 vv = std::get<glm::vec3>(currentVal);
                                         auto vec = NoxUI::MakeUI<NoxUI::UIVectorEdit>(3, glm::vec4(vv, 0.0f), 0.1f, [this, &overrides, fieldName, pushLiveValue](const glm::vec4& next)
                                         {
                                             const glm::vec3 v3(next.x, next.y, next.z);
                                             overrides[fieldName] = v3;
                                             pushLiveValue(v3);
                                             NotifyMutated(false);
                                         });
                                         vec->SetEnabled(!field.ReadOnly);
                                         c.AddRow(fieldName, vec, field.Tooltip);
                                         break;
                                     }
                                     case ScriptFieldType::Enum:
                                     {
                                         int64_t ev = 0;
                                         if (const int64_t* v64 = std::get_if<int64_t>(&currentVal)) ev = *v64;
                                         else if (const int32_t* v32 = std::get_if<int32_t>(&currentVal)) ev = static_cast<int64_t>(*v32);

                                         std::vector<std::string> names;
                                         names.reserve(field.EnumOptions.size());
                                         int selectedIdx = 0;
                                         std::string selectedName = std::to_string(ev);
                                         for (size_t optIdx = 0; optIdx < field.EnumOptions.size(); ++optIdx)
                                         {
                                             names.push_back(field.EnumOptions[optIdx].first);
                                             if (field.EnumOptions[optIdx].second == ev)
                                             {
                                                 selectedIdx = static_cast<int>(optIdx);
                                                 selectedName = field.EnumOptions[optIdx].first;
                                             }
                                         }
                                         if (field.ReadOnly || names.empty())
                                         {
                                             c.AddReadonly(fieldName, selectedName);
                                         }
                                         else
                                         {
                                             c.AddEnum(fieldName, std::move(names), selectedIdx,
                                                 [this, &overrides, fieldName, options = field.EnumOptions, pushLiveValue](int choice)
                                                 {
                                                     if (choice >= 0 && choice < static_cast<int>(options.size()))
                                                     {
                                                         const int64_t val = options[static_cast<size_t>(choice)].second;
                                                         overrides[fieldName] = val;
                                                         pushLiveValue(val);
                                                         NotifyMutated(false);
                                                     }
                                                 }, field.Tooltip);
                                         }
                                         break;
                                     }
                                     default:
                                         break;
                                     }
                                 }

                                 // Phase 5: [Expose] C# events (System.Action) with UnityEvent-style target entity + method wiring.
                                 for (const ScriptEventInfo& ev : ScriptEngine::GetExposedEvents(className))
                                 {
                                     auto& bindings = comp.EventBindings[className][ev.Name];
                                     auto addBindBtn = NoxUI::Button("Add Binding", [this, &bindings]()
                                     {
                                         bindings.emplace_back();
                                         NotifyMutated(true);
                                     });
                                     c.AddRow(ev.Name + " ()", addBindBtn, ev.Tooltip);

                                     for (size_t bIdx = 0; bIdx < bindings.size(); ++bIdx)
                                     {
                                         auto& binding = bindings[bIdx];
                                         std::vector<std::string> entNames = { "None" };
                                         std::vector<UUID> entIDs = { UUID(0) };
                                         int selectedEnt = 0;
                                         for (auto handle : m_Context->GetAllEntitiesWith<ScriptComponent>())
                                         {
                                             Entity cand(handle, m_Context.get());
                                             if (cand.GetUUID() == binding.TargetEntity)
                                                 selectedEnt = static_cast<int>(entIDs.size());
                                             entNames.push_back(cand.GetName());
                                             entIDs.push_back(cand.GetUUID());
                                         }

                                         c.AddEnum("  Target", std::move(entNames), selectedEnt,
                                             [this, &binding, entIDs](int choice)
                                             {
                                                 binding.TargetEntity = (choice > 0 && choice < static_cast<int>(entIDs.size()))
                                                     ? entIDs[static_cast<size_t>(choice)] : UUID(0);
                                                 binding.TargetClass.clear();
                                                 binding.TargetMethod.clear();
                                                 NotifyMutated(true);
                                             });

                                         if (binding.TargetEntity != 0)
                                         {
                                             Entity targetEnt = m_Context->GetEntityByUUID(binding.TargetEntity);
                                             std::vector<std::string> methodLabels = { "None" };
                                             std::vector<std::pair<std::string, std::string>> methodPairs = { { "", "" } };
                                             int selectedMethod = 0;
                                             if (targetEnt && targetEnt.HasComponent<ScriptComponent>())
                                             {
                                                 const auto& targetComp = targetEnt.GetComponent<ScriptComponent>();
                                                 for (const std::string& tClass : targetComp.ClassNames)
                                                 {
                                                     for (const std::string& mName : ScriptEngine::GetCallableMethods(tClass))
                                                     {
                                                         if (tClass == binding.TargetClass && mName == binding.TargetMethod)
                                                             selectedMethod = static_cast<int>(methodPairs.size());
                                                         methodLabels.push_back(tClass + "." + mName + "()");
                                                         methodPairs.emplace_back(tClass, mName);
                                                     }
                                                 }
                                             }
                                             c.AddEnum("  Method", std::move(methodLabels), selectedMethod,
                                                 [this, &binding, methodPairs](int choice)
                                                 {
                                                     if (choice > 0 && choice < static_cast<int>(methodPairs.size()))
                                                     {
                                                         binding.TargetClass = methodPairs[static_cast<size_t>(choice)].first;
                                                         binding.TargetMethod = methodPairs[static_cast<size_t>(choice)].second;
                                                     }
                                                     else
                                                     {
                                                         binding.TargetClass.clear();
                                                         binding.TargetMethod.clear();
                                                     }
                                                     NotifyMutated(false);
                                                 });
                                         }

                                         auto removeBindBtn = NoxUI::Button("Remove Binding", [this, &bindings, bIdx]()
                                         {
                                             if (bIdx < bindings.size())
                                             {
                                                 bindings.erase(bindings.begin() + static_cast<std::ptrdiff_t>(bIdx));
                                                 NotifyMutated(true);
                                             }
                                         });
                                         c.AddRow("", removeBindBtn);
                                     }
                                 }
                             }
                         }

                         auto addScriptBtn = NoxUI::Button("Add Script Class", [this, &comp]()
                         {
                             comp.ClassNames.emplace_back();
                             NotifyMutated(true);
                         });
                         c.AddRow("", addScriptBtn);
                     });
        }

        // Physics 3D
        auto addFitToMeshRow = [this, entity]<typename ColliderT>(CardBuilder& c) mutable
        {
            glm::vec3 lo, hi;
            auto fitBtn = NoxUI::Button("Fit to Mesh", [this, entity]() mutable
            {
                if (entity && entity.HasComponent<ColliderT>() && FitColliderToMesh(entity, entity.GetComponent<ColliderT>()))
                    NotifyMutated(true);
            });
            fitBtn->SetEnabled(ComputeLocalMeshBounds(entity, lo, hi));
            c.AddRow("Fit", fitBtn);
        };

        if (m_ReturnScene)
        {
            makeReflectedCard(TypeRegistry::Get().Find<PhysicsJoint3DComponent>(), [](CardBuilder& c) {
                c.AddReadonly("Translation", "X Free   Y Free   Z Free");
                c.AddReadonly("Rotation", "X Free   Y Free   Z Free");
            });
            makeReflectedCard(TypeRegistry::Get().Find<CollisionFilter3DComponent>(), [entity](CardBuilder& c) mutable {
                const auto& f = entity.GetComponent<CollisionFilter3DComponent>();
                c.AddReadonly("Systems", f.Systems.front());
                c.AddReadonly("Collide With", f.CollideWith.front() + ", " + f.CollideWith.back());
                c.AddReadonly("Do Not Collide With", f.NotCollideWith.front());
            });
            makeReflectedCard(TypeRegistry::Get().Find<LevelStreamingVolumeComponent>(), [](CardBuilder& c) {
                c.AddReadonly("Levels", "None");
            });
        }
        makeReflectedCard(TypeRegistry::Get().Find<RigidBody3DComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<BoxCollider3DComponent>(), [&](CardBuilder& c) { addFitToMeshRow.template operator()<BoxCollider3DComponent>(c); });
        makeReflectedCard(TypeRegistry::Get().Find<SphereCollider3DComponent>(), [&](CardBuilder& c) { addFitToMeshRow.template operator()<SphereCollider3DComponent>(c); });
        makeReflectedCard(TypeRegistry::Get().Find<CapsuleCollider3DComponent>(), [&](CardBuilder& c) { addFitToMeshRow.template operator()<CapsuleCollider3DComponent>(c); });
        makeReflectedCard(TypeRegistry::Get().Find<CylinderCollider3DComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<PlaneCollider3DComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<MeshCollider3DComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<CharacterController3DComponent>());

        // Physics 2D & Sprites
        makeReflectedCard(TypeRegistry::Get().Find<RigidBody2DComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<BoxCollider2DComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<CircleCollider2DComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<SpriteRendererComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<CircleRendererComponent>());
        for (const TypeDesc* desc : Inspector2D::Cards())
            makeReflectedCard(desc, [this, entity, desc, filterLower](CardBuilder& c)
            {
                if (filterLower.empty())
                    Inspector2D::AddRows(c, *desc, entity, m_Context.get(), m_OnOpenAsset);
            });

        // Animation & Timeline
        if (entity.HasComponent<AnimatorComponent>())
        {
            makeCard("Animator", true, {},
                     [entity]() mutable { entity.RemoveComponent<AnimatorComponent>(); },
                     [this, entity](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<AnimatorComponent>();
                         Ref<AnimationSequence> currentAnim = comp.Animator.GetCurrentAnimation();
                         if (!currentAnim && comp.Animation != 0)
                         {
                             if (Ref<AnimationSequence> loaded = AssetManager::GetAsset<AnimationSequence>(comp.Animation))
                             {
                                 loaded->Handle = comp.Animation;
                                 comp.Animator.PlayAnimation(loaded);
                                 if (!comp.Playing)
                                     comp.Animator.Pause();
                                 currentAnim = comp.Animator.GetCurrentAnimation();
                             }
                         }

                         // Media Controls
                         auto mediaRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                         mediaRow->StyleClass = "FieldRow";
                         mediaRow->WidthMode = NoxUI::UISizeMode::Fill;
                         const bool isPlaying = comp.Animator.IsPlaying();
                         auto playPauseBtn = NoxUI::Button(isPlaying ? "Pause" : "Play", [this, entity]() mutable
                         {
                             auto& ac = entity.GetComponent<AnimatorComponent>();
                             if (ac.Animator.IsPlaying())
                             {
                                 ac.Animator.Pause();
                                 ac.Playing = false;
                             }
                             else
                             {
                                 Ref<AnimationSequence> anim = ac.Animator.GetCurrentAnimation();
                                 if (!ac.Animator.IsLooping() && anim && ac.Animator.GetCurrentAnimationTime() >= anim->Duration)
                                     ac.Animator.SetCurrentTime(0.0f);
                                 ac.Animator.Resume();
                                 ac.Playing = true;
                             }
                             NotifyMutated(true);
                         });
                         playPauseBtn->WidthMode = NoxUI::UISizeMode::Fill;
                         playPauseBtn->FlexWeight = 1.0f;
                         if (isPlaying)
                             playPauseBtn->StyleVariant = "on";
                         mediaRow->AddChild(playPauseBtn);

                         auto stopBtn = NoxUI::Button("Stop", [this, entity]() mutable
                         {
                             auto& ac = entity.GetComponent<AnimatorComponent>();
                             ac.Animator.Stop();
                             ac.Playing = false;
                             NotifyMutated(true);
                         });
                         stopBtn->WidthMode = NoxUI::UISizeMode::Fill;
                         stopBtn->FlexWeight = 1.0f;
                         mediaRow->AddChild(stopBtn);
                         c.AddRow("Playback", mediaRow);

                         bool looping = comp.Animator.IsLooping();
                         c.AddRow("Looping", CreateSwitch(looping, [this, entity](bool next) mutable
                         {
                             entity.GetComponent<AnimatorComponent>().Animator.SetLooping(next);
                             NotifyMutated(false);
                         }, [entity, looping]() mutable
                         {
                             return entity && entity.HasComponent<AnimatorComponent>() ? entity.GetComponent<AnimatorComponent>().Animator.IsLooping() : looping;
                         }));

                         float speed = comp.Animator.GetPlaybackSpeed();
                         auto speedDrag = NoxUI::MakeUI<NoxUI::UIDragScalar>(speed, 0.05f, [this, entity](float v) mutable
                         {
                             entity.GetComponent<AnimatorComponent>().Animator.SetPlaybackSpeed(std::clamp(v, 0.0f, 10.0f));
                             NotifyMutated(false);
                         });
                         speedDrag->WidthMode = NoxUI::UISizeMode::Fill;
                         speedDrag->Min = 0.0f;
                         speedDrag->Max = 10.0f;
                         c.AddRow("Speed", speedDrag);
                         NoxUI::AppendSync(*Raw(speedDrag), [speedDrag = Raw(speedDrag), entity]() mutable
                         {
                             if (entity && entity.HasComponent<AnimatorComponent>() &&
                                 !speedDrag->IsInteracting())
                                 speedDrag->Value = entity.GetComponent<AnimatorComponent>().Animator.GetPlaybackSpeed();
                         });

                         // Single-Clip Animation Selector (skeleton-filtered by default)
                         auto allClipsCb = CreateSwitch(m_AllAnimClips, [this](bool next)
                         {
                             m_AllAnimClips = next;
                             m_Dirty = true;
                         }, {}, "Show clips from all skeletons");
                         if (comp.Skeleton != 0)
                             c.AddRow("Clip Filter", allClipsCb);

                         std::string clipLabel = currentAnim ? (currentAnim->Name.empty() ? AssetDisplayName(currentAnim->Handle) : currentAnim->Name)
                                                             : (comp.Animation != 0 ? AssetDisplayName(comp.Animation) : std::string());
                         // The clip in an asset field (CreateAssetField); its list holds the skeleton's clips unless "Clip Filter"
                         // is off, and its "None" row clears it.
                         auto assignClip = [this, entity](AssetHandle picked) mutable
                         {
                             auto& animComp = entity.GetComponent<AnimatorComponent>();
                             if (picked == 0)
                             {
                                 animComp.Animation = 0;
                                 animComp.Playing = false;
                                 animComp.Animator.Stop();
                                 animComp.Animator.PlayAnimation(nullptr);
                             }
                             else if (Ref<AnimationSequence> anim = AssetManager::GetAsset<AnimationSequence>(picked))
                             {
                                 anim->Handle = picked;
                                 animComp.Animation = picked;
                                 animComp.Playing = true;
                                 animComp.Animator.PlayAnimation(anim);
                             }
                             NotifyMutated(true);
                         };
                         AssetFieldDesc clipField;
                         clipField.Current = comp.Animation;
                         clipField.Types = { AssetType::AnimationSequence };
                         clipField.Name = clipLabel;
                         clipField.OnAssign = assignClip;
                         clipField.OnOpen = [this, entity, assignClip](const NoxUI::UIRect& clipBounds) mutable
                         {
                             NoxUI::UIContext* curCtx = NoxUI::UIContext::GetCurrent();
                             auto mgr = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
                             if (!curCtx || !mgr)
                                 return;
                             const auto& ac = entity.GetComponent<AnimatorComponent>();
                             const auto& registry = mgr->GetAssetRegistry();
                             const AssetMetadata* skelMeta = (ac.Skeleton != 0 && registry.contains(ac.Skeleton)) ? &registry.at(ac.Skeleton) : nullptr;
                             std::vector<AssetPickerOption> opts;
                             for (const auto& [h, meta] : registry)
                             {
                                 if (meta.Type != AssetType::AnimationSequence)
                                     continue;
                                 if (!m_AllAnimClips && skelMeta)
                                 {
                                     const bool sameSource = !skelMeta->SourceFilePath.empty() && meta.SourceFilePath == skelMeta->SourceFilePath;
                                     const bool sameDir = meta.FilePath.parent_path() == skelMeta->FilePath.parent_path();
                                     if (!sameSource && !sameDir)
                                         continue;
                                 }
                                 opts.push_back({ meta.FilePath.stem().string(), meta.FilePath.parent_path().generic_string(), h });
                             }
                             std::sort(opts.begin(), opts.end(), [](const AssetPickerOption& a, const AssetPickerOption& b)
                             {
                                 return ToLowerStr(a.Label) < ToLowerStr(b.Label);
                             });
                             ShowSearchableAssetPicker(*curCtx, clipBounds, "None", ac.Animation, std::move(opts), assignClip);
                         };
                         c.AddRow("Animation Clip", CreateAssetField(std::move(clipField)));

                         const float maxDuration = currentAnim ? std::max(0.01f, currentAnim->Duration) : 100.0f;
                         auto timeSlider = NoxUI::MakeUI<NoxUI::UISlider>(comp.Animator.GetCurrentAnimationTime(), 0.0f, maxDuration,
                             [entity](float t) mutable { entity.GetComponent<AnimatorComponent>().Animator.SetCurrentTime(t); });
                         timeSlider->WidthMode = NoxUI::UISizeMode::Fill;
                         c.AddRow("Time (Ticks)", timeSlider);
                         NoxUI::AppendSync(*Raw(timeSlider), [timeSlider = Raw(timeSlider), entity]() mutable
                         {
                             if (entity && entity.HasComponent<AnimatorComponent>() && !NoxUI::HasState(timeSlider->GetState(), NoxUI::UIState::Pressed))
                                 timeSlider->Value = entity.GetComponent<AnimatorComponent>().Animator.GetCurrentAnimationTime();
                         });

                         // Animation Graph Mode
                         c.AddSubheader("Animation Graph");
                         // The graph in an asset field (its list's "None" row clears it); Edit (or a double click on the picture)
                         // opens it.
                         AssetFieldDesc graphField;
                         graphField.Current = comp.Graph;
                         graphField.Types = { AssetType::AnimationGraph };
                         graphField.OnAssign = [this, entity](AssetHandle picked) mutable
                         {
                             entity.GetComponent<AnimatorComponent>().Graph = picked;
                             NotifyMutated(true);
                         };
                         if (comp.Graph != 0 && m_OnOpenAsset)
                             graphField.Buttons.push_back(MakeAssetFieldButton("lucide:pencil", "Open in the Animation Graph editor",
                                 [this, gh = comp.Graph]() { m_OnOpenAsset(gh); }));
                         c.AddRow("Graph", CreateAssetField(std::move(graphField)));

                         if (comp.Graph != 0)
                         {
                             c.AddBool("Root Motion", &comp.RootMotion);
                             if (comp.RootMotion)
                                 c.AddString("Root Bone", &comp.RootBone, "(first joint)");

                             AnimationGraphInstance& graphInst = comp.GraphInstance;
                             if (!graphInst.Parameters.empty())
                                 c.AddSubheader("Graph Parameters");
                             for (auto& [pName, pVal] : graphInst.Parameters)
                             {
                                 auto pRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                                 pRow->StyleClass = "FieldRow";
                                 pRow->WidthMode = NoxUI::UISizeMode::Fill;
                                 pRow->VAlign = NoxUI::UIAlignment::Center;
                                 if (float* f = std::get_if<float>(&pVal))
                                 {
                                     auto d = NoxUI::MakeUI<NoxUI::UIDragScalar>(*f, 0.01f, [this, &graphInst, pName, f](float v)
                                     {
                                         *f = v;
                                         graphInst.Overrides[pName] = *f;
                                         NotifyMutated(false);
                                     });
                                     d->WidthMode = NoxUI::UISizeMode::Fill;
                                     d->FlexWeight = 1.0f;
                                     pRow->AddChild(d);
                                 }
                                 else if (bool* b = std::get_if<bool>(&pVal))
                                 {
                                     auto cb = CreateSwitch(*b, [this, &graphInst, pName, b](bool v)
                                     {
                                         *b = v;
                                         graphInst.Overrides[pName] = *b;
                                         NotifyMutated(false);
                                     });
                                     pRow->AddChild(cb);
                                 }
                                 else if (int32_t* iv = std::get_if<int32_t>(&pVal))
                                 {
                                     auto d = NoxUI::MakeUI<NoxUI::UIDragScalar>(static_cast<float>(*iv), 0.25f, [this, &graphInst, pName, iv](float v)
                                     {
                                         *iv = static_cast<int32_t>(std::round(v));
                                         graphInst.Overrides[pName] = *iv;
                                         NotifyMutated(false);
                                     });
                                     d->Format = "{:.0f}";
                                     d->WidthMode = NoxUI::UISizeMode::Fill;
                                     d->FlexWeight = 1.0f;
                                     pRow->AddChild(d);
                                 }
                                 if (graphInst.Overrides.contains(pName))
                                 {
                                     auto rst = NoxUI::Button("Reset", [this, &graphInst, pName]()
                                     {
                                         graphInst.Overrides.erase(pName);
                                         if (const NodeGraphValue* fb = graphInst.DefaultOf(pName))
                                             graphInst.Parameters[pName] = *fb;
                                         NotifyMutated(true);
                                     });
                                     pRow->AddChild(rst);
                                 }
                                 c.AddRow(pName, pRow);
                             }
                         }
                     });
        }

        makeReflectedCard(TypeRegistry::Get().Find<BoneSocketComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<TimelinePlayerComponent>(), [this, entity](CardBuilder& c) mutable
        {
            if (entity && entity.HasComponent<TimelinePlayerComponent>())
            {
                const AssetHandle tl = entity.GetComponent<TimelinePlayerComponent>().Timeline;
                if (tl != 0 && m_OnOpenAsset)
                {
                    auto openTl = NoxUI::Button("Open Timeline", [this, tl]() { m_OnOpenAsset(tl); });
                    c.AddRow("", openTl);
                }
            }
        });

        // Audio
        if (entity.HasComponent<AudioSourceComponent>())
        {
            makeCard("Audio Source", true,
                     [entity]() mutable { entity.GetComponent<AudioSourceComponent>() = AudioSourceComponent{}; },
                     [entity]() mutable { entity.RemoveComponent<AudioSourceComponent>(); },
                     [this, entity](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<AudioSourceComponent>();
                         c.AddAssetSlot("Sound", comp.Sound, { AssetType::AudioClip, AssetType::AudioGraph },
                             [&comp](AssetHandle h) { comp.Sound = h; });
                         const bool isGraph = comp.Sound != 0 && AssetManager::GetAssetType(comp.Sound) == AssetType::AudioGraph;
                         if (isGraph && m_OnOpenAsset)
                         {
                             auto openAg = NoxUI::Button("Open Audio Graph", [this, h = comp.Sound]() { m_OnOpenAsset(h); });
                             c.AddRow("", openAg);
                         }
                         c.AddSlider("Volume", &comp.Volume, 0.0f, 2.0f);
                         c.AddFloat("Pitch", &comp.Pitch, 0.01f, 0.1f, 4.0f);
                         if (!isGraph)
                             c.AddBool("Loop", &comp.Loop);
                         c.AddBool("Play On Start", &comp.PlayOnStart);
                         c.AddBool("Spatial (3D)", &comp.Spatial);
                     });
        }

        makeReflectedCard(TypeRegistry::Get().Find<ImpactSoundComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<AudioListenerComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<AudioVolumeComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<AcousticProbeVolumeComponent>());

        // Volumes / Particles / Text / Metadata
        makeReflectedCard(TypeRegistry::Get().Find<PostProcessVolumeComponent>(), [entity](CardBuilder& c) mutable
        {
            if (entity && entity.HasComponent<PostProcessVolumeComponent>())
            {
                auto& comp = entity.GetComponent<PostProcessVolumeComponent>();
                c.AddSubheader("Effects", "What this volume applies (saved with the scene; it replaces the editor's Renderer Settings post effects while it applies).");
                NoxUI::UIPropertyRows rows(c.Body, c.Context);
                AddPostProcessSettingsRows(rows, comp.Settings, [mutate = c.OnMutate]() { if (mutate) mutate(false); });
            }
        });

        if (entity.HasComponent<ParticleEmitterComponent>())
        {
            makeCard("Particle Emitter", true,
                     [entity]() mutable { entity.GetComponent<ParticleEmitterComponent>() = ParticleEmitterComponent{}; },
                     [entity]() mutable { entity.RemoveComponent<ParticleEmitterComponent>(); },
                     [entity](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<ParticleEmitterComponent>();
                         c.AddBool("GPU Simulated", &comp.GpuSimulated, [&comp]()
                         {
                             comp.Simulation.GpuNeedsReset = true;
                             comp.Simulation.Particles.clear();
                         });
                         c.AddBool("Emitting", &comp.Emitting);
                         c.AddBool("Looping", &comp.Looping);
                         c.AddFloat("Duration (s)", &comp.Duration, 0.1f, 0.05f, 600.0f);
                         c.AddFloat("Spawn Rate", &comp.SpawnRate, 1.0f, 0.0f, 100000.0f);
                         c.AddUInt32("Burst", &comp.Burst, 0, 100000);
                         c.AddUInt32("Max Particles", &comp.MaxParticles, 64, 250000);
                         c.AddEnum("Shape", { "Point", "Sphere", "Box", "Cone", "Mesh Surface" }, static_cast<int>(comp.Shape),
                             [&comp](int i) { comp.Shape = static_cast<ParticleShape>(i); });
                         c.AddVec3("Shape Size (m)", &comp.ShapeSize, 0.05f);
                         c.AddFloat("Cone Angle", &comp.ConeAngle, 0.5f, 0.0f, 90.0f);
                         c.AddFloat("Surface Normal Speed (m/s)", &comp.MeshSurfaceNormalSpeed, 0.1f, -50.0f, 50.0f);
                         c.AddFloat("Lifetime Min", &comp.LifetimeMin, 0.05f, 0.05f, 60.0f);
                         c.AddFloat("Lifetime Max", &comp.LifetimeMax, 0.05f, 0.05f, 60.0f);
                         c.AddVec3("Velocity (m/s)", &comp.Velocity, 0.1f);
                         c.AddVec3("Velocity Random", &comp.VelocityRandom, 0.1f);
                         c.AddFloat("Gravity", &comp.Gravity, 0.05f, -10.0f, 10.0f);
                         c.AddFloat("Drag", &comp.Drag, 0.05f, 0.0f, 20.0f);
                         c.AddFloat("Size Start (m)", &comp.SizeStart, 0.01f, 0.001f, 50.0f);
                         c.AddFloat("Size End (m)", &comp.SizeEnd, 0.01f, 0.0f, 50.0f);
                         c.AddSlider("Size Random", &comp.SizeRandom, 0.0f, 1.0f, {}, "Each particle is bigger or smaller by up to this fraction.");
                         c.AddFloat("Spin Min (deg/s)", &comp.SpinMin, 1.0f, -3600.0f, 3600.0f);
                         c.AddFloat("Spin Max (deg/s)", &comp.SpinMax, 1.0f, -3600.0f, 3600.0f);
                         c.AddColor4("Color Start", &comp.ColorStart);
                         c.AddColor4("Color End", &comp.ColorEnd);
                         c.AddFloat("Intensity (HDR)", &comp.Intensity, 0.1f, 0.0f, 50.0f);
                         c.AddEnum("Blend", { "Additive", "Alpha" }, static_cast<int>(comp.Blend),
                             [&comp](int i) { comp.Blend = static_cast<ParticleBlend>(i); });
                         c.AddBool("Lit", &comp.Lit);
                         c.AddBool("Soft Particles", &comp.SoftParticles);
                         c.AddFloat("Soft Distance (m)", &comp.SoftDistance, 0.01f, 0.0f, 10.0f);
                         c.AddBool("Local Space", &comp.LocalSpace);
                         c.AddEnum("Render Mode", { "Sprite", "Mesh" }, static_cast<int>(comp.RenderMode),
                             [&comp](int i) { comp.RenderMode = static_cast<ParticleRenderMode>(i); });
                         c.AddAssetSlot("Particle Mesh", comp.ParticleMesh, { AssetType::StaticMesh, AssetType::Mesh },
                             [&comp](AssetHandle h) { comp.ParticleMesh = h; }, "Crystal Shard");
                         c.AddBool("Align To Velocity", &comp.AlignToVelocity, {}, "The sprite's up lies along the way it flies (no spin then); a mesh particle points that way.");
                         c.AddFloat("Velocity Stretch", &comp.VelocityStretch, 0.01f, 0.0f, 10.0f, "{:.2f}", {}, "Sprites along their flight get longer by this fraction per meter a second: sparks, rain.");
                         c.AddAssetSlot("Texture", comp.Texture, { AssetType::Texture2D }, [&comp](AssetHandle h) { comp.Texture = h; }, "Soft Dot");
                         c.AddUInt32("Flipbook Columns", &comp.FlipbookColumns, 1, 64, {}, "How many pictures the sheet has beside each other. 1 x 1: the whole texture.");
                         c.AddUInt32("Flipbook Rows", &comp.FlipbookRows, 1, 64, {}, "How many pictures the sheet has below each other. They play left to right, top to bottom.");
                         c.AddFloat("Flipbook Frame Rate", &comp.FlipbookFPS, 0.5f, 0.0f, 240.0f, "{:.1f}", {}, "Pictures per second, looping, each particle from a picture of its own. 0: the whole sheet once over each particle's life.");
                         c.AddBool("Blend Frames", &comp.FlipbookBlend, {}, "Fades each picture into the next, so a sheet of a few pictures looks smooth.");

                         // GPU VFX Module Stack (Step V2)
                         c.AddBool("Curl Noise", &comp.CurlNoiseEnabled);
                         c.AddFloat("Curl Strength", &comp.CurlNoiseStrength, 0.2f, 0.0f, 100.0f);
                         c.AddFloat("Curl Frequency", &comp.CurlNoiseFrequency, 0.05f, 0.05f, 20.0f);
                         c.AddFloat("Curl Scroll Speed", &comp.CurlNoiseScrollSpeed, 0.05f, 0.0f, 10.0f);

                         c.AddBool("Vortex", &comp.VortexEnabled);
                         c.AddFloat("Vortex Strength", &comp.VortexStrength, 0.2f, -100.0f, 100.0f);
                         c.AddFloat("Vortex Radial Pull", &comp.VortexRadialPull, 0.2f, -50.0f, 50.0f);
                         c.AddFloat("Vortex Radius (m)", &comp.VortexRadius, 0.1f, 0.1f, 100.0f);
                         c.AddVec3("Vortex Axis", &comp.VortexAxis, 0.05f);

                         c.AddBool("Point Attractor", &comp.AttractorEnabled);
                         c.AddVec3("Attractor Offset (m)", &comp.AttractorOffset, 0.1f);
                         c.AddFloat("Attractor Strength", &comp.AttractorStrength, 0.5f, -200.0f, 200.0f);
                         c.AddFloat("Attractor Radius (m)", &comp.AttractorRadius, 0.1f, 0.1f, 100.0f);
                         c.AddFloat("Attractor Kill Radius (m)", &comp.AttractorKillRadius, 0.05f, 0.0f, 20.0f);

                         c.AddBool("Depth Collisions", &comp.DepthCollisionEnabled);
                         c.AddFloat("Bounce (Restitution)", &comp.CollisionRestitution, 0.02f, 0.0f, 1.0f);
                         c.AddFloat("Bounce Friction", &comp.CollisionFriction, 0.02f, 0.0f, 1.0f);
                         c.AddFloat("Collision Thickness (m)", &comp.CollisionThickness, 0.02f, 0.02f, 5.0f);
                         c.AddBool("Kill On Collision", &comp.CollisionKillOnHit);
                     });
        }

        makeReflectedCard(TypeRegistry::Get().Find<TrailRendererComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<BeamRendererComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<DecalComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<DistortionComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<VolumeComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<LocalFogVolumeComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<WaterComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<SplineComponent>(), [this, entity](CardBuilder& c) mutable
        {
            auto& comp = entity.GetComponent<SplineComponent>();
            comp.SyncCurveSettings();
            const double lenUnits = comp.Curve.GetTotalLength();
            c.AddReadonly("Length", std::format("{:.2f} m ({} knots)", WorldUnits::ToMeters(static_cast<float>(lenUnits)), comp.Curve.GetKnotCount()));

            auto btnRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            btnRow->StyleClass = "FieldRow";
            auto addBtn = NoxUI::Button("+ Add Knot", [this, entity]() mutable
            {
                if (!entity.HasComponent<SplineComponent>())
                    return;
                auto& sc = entity.GetComponent<SplineComponent>();
                SplineKnot next;
                next.Mode = SplineKnotMode::AutoSmooth;
                if (sc.Curve.GetKnotCount() >= 2)
                {
                    const auto& knots = sc.Curve.GetKnots();
                    const glm::dvec3 dir = knots.back().Position - knots[knots.size() - 2].Position;
                    const double d = glm::length(dir);
                    next.Position = knots.back().Position + (d > 1e-3 ? (dir / d) * 200.0 : glm::dvec3(200.0, 0.0, 0.0));
                }
                else if (sc.Curve.GetKnotCount() == 1)
                {
                    next.Position = sc.Curve.GetKnots().back().Position + glm::dvec3(200.0, 0.0, 0.0);
                }
                sc.Curve.AddKnot(next);
                NotifyMutated(true);
            });
            btnRow->AddChild(addBtn);

            if (comp.Curve.GetKnotCount() > 2)
            {
                auto remBtn = NoxUI::Button("- Remove Last", [this, entity]() mutable
                {
                    if (!entity.HasComponent<SplineComponent>())
                        return;
                    auto& sc = entity.GetComponent<SplineComponent>();
                    if (sc.Curve.GetKnotCount() > 2)
                    {
                        sc.Curve.RemoveKnot(sc.Curve.GetKnotCount() - 1);
                        NotifyMutated(true);
                    }
                });
                btnRow->AddChild(remBtn);
            }
            auto& splineTool = SplineEditTool::Get();
            c.AddBool("Edit in Viewport", &splineTool.Enabled, [this, entity]() mutable
            {
                auto& st = SplineEditTool::Get();
                if (st.Enabled)
                {
                    VoxelBrushTool::Get().Enabled = false;
                    if (entity && entity.HasComponent<SplineComponent>())
                    {
                        const uint32_t count = entity.GetComponent<SplineComponent>().Curve.GetKnotCount();
                        if (count > 0 && (st.SelectedKnot < 0 || static_cast<uint32_t>(st.SelectedKnot) >= count))
                            st.SelectedKnot = static_cast<int32_t>(count - 1);
                    }
                }
                NotifyMutated(false);
            }, "Click ground to append knots, click a knot to snap the 3D XYZ gizmo onto it, Ctrl+Click curve to insert, Delete to remove knot.");

            if (splineTool.SelectedKnot >= 0 && static_cast<size_t>(splineTool.SelectedKnot) < comp.Curve.GetKnotCount() && comp.Curve.GetKnotCount() > 2)
            {
                auto delSelBtn = NoxUI::Button(std::format("Delete Knot {}", splineTool.SelectedKnot), [this, entity]() mutable
                {
                    auto& st = SplineEditTool::Get();
                    if (!entity.HasComponent<SplineComponent>())
                        return;
                    auto& sc = entity.GetComponent<SplineComponent>();
                    if (st.SelectedKnot >= 0 && static_cast<size_t>(st.SelectedKnot) < sc.Curve.GetKnotCount() && sc.Curve.GetKnotCount() > 2)
                    {
                        sc.Curve.RemoveKnot(static_cast<size_t>(st.SelectedKnot));
                        st.SelectedKnot = -1;
                        NotifyMutated(true);
                    }
                });
                btnRow->AddChild(delSelBtn);
            }
            c.Body->AddChild(btnRow);

            const uint32_t knotCount = comp.Curve.GetKnotCount();
            const uint32_t shown = std::min(knotCount, 16u);
            for (uint32_t i = 0; i < shown; ++i)
            {
                const SplineKnot k = comp.Curve.GetKnots()[i];
                auto pos = std::make_shared<glm::vec3>(k.Position);
                c.AddVec3(std::format("Knot {}", i), pos.get(), 1.0f, [this, entity, i, pos]() mutable
                {
                    if (!entity.HasComponent<SplineComponent>())
                        return;
                    auto& sc = entity.GetComponent<SplineComponent>();
                    if (i >= sc.Curve.GetKnotCount())
                        return;
                    SplineKnot updated = sc.Curve.GetKnots()[i];
                    updated.Position = glm::dvec3(*pos);
                    sc.Curve.SetKnot(i, updated);
                    NotifyMutated(false);
                });
            }
            if (knotCount > shown)
                c.AddStatusNote(std::format("Showing first {} of {} knots (edit full list via script or scene).", shown, knotCount));
        });
        makeReflectedCard(TypeRegistry::Get().Find<SplineGraphComponent>(), [this, entity](CardBuilder& c) mutable
        {
            auto& comp = entity.GetComponent<SplineGraphComponent>();
            comp.SyncGraphSettings();
            c.AddReadonly("Topology", std::format("{} nodes, {} edges",
                                                  comp.Graph ? comp.Graph->GetLiveNodeCount() : 0u,
                                                  comp.Graph ? comp.Graph->GetLiveEdgeCount() : 0u));
            auto& graphTool = SplineEditTool::Get();
            c.AddBool("Edit Graph in Viewport", &graphTool.Enabled, [this]()
            {
                if (SplineEditTool::Get().Enabled)
                    VoxelBrushTool::Get().Enabled = false;
                NotifyMutated(false);
            }, "Click ground to add & connect nodes, click existing node to connect/select, Ctrl+Click edge to split.");
            c.AddBool("Auto-Connect New Nodes", &graphTool.AutoConnectNewNodes, {});
            if (comp.Graph && (comp.Graph->GetLiveNodeCount() > 0 || comp.Graph->GetLiveEdgeCount() > 0))
            {
                auto clearBtn = NoxUI::Button("Clear Graph", [this, entity]() mutable
                {
                    if (!entity.HasComponent<SplineGraphComponent>())
                        return;
                    auto& sg = entity.GetComponent<SplineGraphComponent>();
                    if (sg.Graph) sg.Graph->Clear();
                    if (sg.Occupancy) sg.Occupancy->Clear();
                    NotifyMutated(true);
                });
                c.Body->AddChild(clearBtn);
            }
        });
        makeReflectedCard(TypeRegistry::Get().Find<SplineFollowerComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<SplineEdgeRefComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<SplineMeshComponent>(), [this, entity](CardBuilder& c) mutable
        {
            const auto& sm = entity.GetComponent<SplineMeshComponent>();
            if (sm.RuntimeMesh != 0)
            {
                if (const auto* tris = DynamicMeshes::GetTriangles(sm.RuntimeMesh))
                {
                    c.AddReadonly("Generated Mesh", std::format("{} verts, {} tris",
                                                                tris->Positions.size(),
                                                                tris->Indices.size() / 3));
                }
            }
            auto rebuildBtn = NoxUI::Button("Rebuild Mesh Now", [this, entity]() mutable
            {
                if (!entity.HasComponent<SplineMeshComponent>())
                    return;
                entity.GetComponent<SplineMeshComponent>().Dirty = true;
                NotifyMutated(false);
            });
            c.Body->AddChild(rebuildBtn);
        });
        makeReflectedCard(TypeRegistry::Get().Find<SplineInstancerComponent>(), [this, entity](CardBuilder& c) mutable
        {
            const auto& si = entity.GetComponent<SplineInstancerComponent>();
            c.AddReadonly("Active Instances", std::to_string(si.SpawnedEntities.size()));
            auto rebuildBtn = NoxUI::Button("Rebuild Instances", [this, entity]() mutable
            {
                if (!entity.HasComponent<SplineInstancerComponent>())
                    return;
                entity.GetComponent<SplineInstancerComponent>().Dirty = true;
                NotifyMutated(false);
            });
            c.Body->AddChild(rebuildBtn);
        });
        makeReflectedCard(TypeRegistry::Get().Find<SplineCollider2DComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<NavBoundsComponent>(), [this](CardBuilder& c) mutable
        {
            const auto nav = m_Context ? m_Context->GetNavWorld() : nullptr;
            const bool baking = m_Context && m_Context->IsNavMeshBakeInFlight();
            if (baking)
                c.AddReadonly("Status", "Baking on worker thread...");
            else if (nav && nav->IsBaked(0))
                c.AddReadonly("Status", std::format("Baked ({} tiles)", nav->GetTileCount(0)));
            else
                c.AddReadonly("Status", "Not baked");

            auto row = NoxUI::HStack(0.0f);
            row->StyleClass = "FieldRow";
            auto bakeBtn = NoxUI::Button("Bake NavMesh", [this]()
            {
                if (m_Context)
                {
                    m_Context->BakeNavMesh(true, true);
                    NotifyMutated(true);
                }
            });
            row->AddChild(bakeBtn);

            auto clearBtn = NoxUI::Button("Clear", [this]()
            {
                if (m_Context)
                {
                    m_Context->ClearNavMesh();
                    NotifyMutated(true);
                }
            });
            row->AddChild(clearBtn);
            c.Body->AddChild(row);
        });
        makeReflectedCard(TypeRegistry::Get().Find<NavModifierComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<NavLinkComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<NavObstacleComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<NavAgentComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<VoxelWorldComponent>(), [this, entity](CardBuilder& c) mutable
        {
            c.AddStatusNote("Changing a field builds the world again on a worker thread (the Output Log says when it is ready).");

            // The Voxel Brush tool (VX5 part 2): editor state, not saved; the edits it makes are (the component's Edits).
            VoxelBrushTool& tool = VoxelBrushTool::Get();
            c.AddSubheader("Voxel Brush", "Dig, build and paint the world in the viewport while editing (not in Play). Each click is an "
                                          "undo step; the edits are saved with the scene.");
            c.AddBool("Brush Tool", &tool.Enabled, [this]() { if (m_OnVoxelBrushToggled) m_OnVoxelBrushToggled(); },
                      "On: a left click in the viewport applies the brush where the pointer aims (V toggles it). Off: clicks select.");
            c.AddEnum("Operation", { "Dig", "Build", "Paint" }, std::clamp(tool.Operation, 0, 2), [](int i) { VoxelBrushTool::Get().Operation = i; },
                      "Dig: solid voxels become air. Build: air becomes the material, on the face you click. Paint: solid voxels take the "
                      "material, their shape stays.");
            c.AddEnum("Shape", { "Sphere", "Box", "Cylinder" }, std::clamp(tool.Shape, 0, 2), [](int i) { VoxelBrushTool::Get().Shape = i; },
                      "Box: axis-aligned. Cylinder: upright.");
            c.AddFloat("Size (m)", &tool.SizeMeters, 0.01f, 0.05f, 20.0f, "{:.2f}", {},
                       "Radius (sphere, cylinder) or half size (box) in metres: 0.4 makes an 80 cm wide hole.");
            c.AddFloat("Noise (m)", &tool.NoiseMeters, 0.01f, 0.0f, 5.0f, "{:.2f}", {},
                       "How far the edge moves in and out, in metres (0: an exact shape).");

            // Materials by name, from the world's table (id 0 is air); a text field while no world is built.
            std::vector<std::string> materials;
            if (m_Context)
                if (const Voxel::VoxelSceneWorld* world = m_Context->GetVoxelWorld())
                    for (size_t id = 1; id < world->MaterialTable().Size(); ++id)
                        materials.push_back(world->MaterialTable().Get(static_cast<Voxel::MaterialId>(id)).Name);
            const std::string materialTip = "What Build and Paint put down (Dig ignores it).";
            if (materials.empty())
                c.AddString("Material", &tool.Material, "Stone", {}, materialTip);
            else
            {
                auto found = std::find(materials.begin(), materials.end(), tool.Material);
                if (found == materials.end())
                {
                    tool.Material = materials.front();
                    found = materials.begin();
                }
                c.AddEnum("Material", materials, static_cast<int>(found - materials.begin()),
                          [materials](int i) { if (i >= 0 && i < static_cast<int>(materials.size())) VoxelBrushTool::Get().Material = materials[i]; },
                          materialTip);
            }

            const auto& comp = entity.GetComponent<VoxelWorldComponent>();
            if (!comp.Edits || comp.Edits->Empty())
                c.AddReadonly("Saved Edits", "None");
            else
            {
                c.AddReadonly("Saved Edits", std::to_string(comp.Edits->Edits.size()) + " brushes, " + std::to_string(comp.Edits->Chunks.size()) +
                                                 " chunk snapshots");
                auto clearBtn = NoxUI::Button("Clear Edits", [this, entity]() mutable
                {
                    if (!entity.HasComponent<VoxelWorldComponent>())
                        return;
                    entity.GetComponent<VoxelWorldComponent>().Edits.reset();
                    NotifyMutated(true);
                }).Tooltip("Removes every edit made with the brush: the world is built again from the terrain and the stamp (Ctrl+Z brings "
                           "them back).");
                c.AddRow("Actions", clearBtn);
            }

            // Block textures: per material, textures on its voxels' faces instead of the base colour (saved with the scene).
            c.AddSubheader("Block Textures", "Textures on a material's voxels instead of its colour: Top on upward faces, Bottom on downward "
                                             "ones (Side when empty), Side on the others. Each texture covers one voxel face and repeats.");
            const size_t blockCount = comp.BlockTextures.size();
            for (size_t index = 0; index < blockCount; ++index)
            {
                const Voxel::VoxelBlockTexture block = comp.BlockTextures[index];
                auto change = [this, entity, index](auto&& apply) mutable
                {
                    if (!entity.HasComponent<VoxelWorldComponent>())
                        return;
                    auto& list = entity.GetComponent<VoxelWorldComponent>().BlockTextures;
                    if (index < list.size())
                    {
                        apply(list[index]);
                        NotifyMutated(true);
                    }
                };
                const std::string number = std::to_string(index + 1);
                std::vector<std::string> names = materials;
                if (std::find(names.begin(), names.end(), block.Material) == names.end())
                    names.insert(names.begin(), block.Material.empty() ? std::string("(none)") : block.Material);
                const int selected = static_cast<int>(std::find(names.begin(), names.end(), block.Material.empty() ? std::string("(none)") : block.Material) - names.begin());
                c.AddEnum("Material " + number, names, selected,
                          [change, names](int i) mutable
                          {
                              if (i >= 0 && i < static_cast<int>(names.size()) && names[i] != "(none)")
                                  change([&](Voxel::VoxelBlockTexture& b) { b.Material = names[i]; });
                          },
                          "The voxel material these textures replace the colour of (the world's materials; a stamped model's are "
                          "\"<file name> <palette index>\").");
                c.AddAssetSlot("Top", block.Top, { AssetType::Texture2D },
                               [change](AssetHandle h) mutable { change([&](Voxel::VoxelBlockTexture& b) { b.Top = h; }); });
                c.AddAssetSlot("Side", block.Side, { AssetType::Texture2D },
                               [change](AssetHandle h) mutable { change([&](Voxel::VoxelBlockTexture& b) { b.Side = h; }); });
                c.AddAssetSlot("Bottom", block.Bottom, { AssetType::Texture2D },
                               [change](AssetHandle h) mutable { change([&](Voxel::VoxelBlockTexture& b) { b.Bottom = h; }); });
                auto removeBtn = NoxUI::Button("Remove", [this, entity, index]() mutable
                {
                    if (!entity.HasComponent<VoxelWorldComponent>())
                        return;
                    auto& list = entity.GetComponent<VoxelWorldComponent>().BlockTextures;
                    if (index < list.size())
                    {
                        list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));
                        NotifyMutated(true);
                    }
                }).Tooltip("Removes this material's block textures (it shows its colour again).");
                c.AddRow("", removeBtn);
            }
            auto addBtn = NoxUI::Button("Add Block Texture", [this, entity, materials]() mutable
            {
                if (!entity.HasComponent<VoxelWorldComponent>())
                    return;
                auto& list = entity.GetComponent<VoxelWorldComponent>().BlockTextures;
                Voxel::VoxelBlockTexture block;
                // The first material that has none yet.
                for (const std::string& name : materials)
                    if (std::none_of(list.begin(), list.end(), [&](const Voxel::VoxelBlockTexture& b) { return b.Material == name; }))
                    {
                        block.Material = name;
                        break;
                    }
                list.push_back(std::move(block));
                NotifyMutated(true);
            }).Tooltip("Adds a row: pick the material, then click Top, Side and Bottom to pick a texture for each.");
            c.AddRow("Block Textures", addBtn);
        });

        if (entity.HasComponent<VfxComponent>())
        {
            makeCard("VFX System", true,
                     [entity]() mutable { entity.GetComponent<VfxComponent>() = VfxComponent{}; },
                     [entity]() mutable { entity.RemoveComponent<VfxComponent>(); },
                     [this, entity](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<VfxComponent>();
                         c.AddAssetSlot("VFX Asset (.nvfx)", comp.Vfx, { AssetType::Vfx },
                             [this, &comp](AssetHandle h)
                             {
                                 comp.Vfx = h;
                                 comp.Runtime.NeedsRestart = true;
                                 NotifyMutated(true);
                             });
                         c.AddBool("Playing", &comp.Playing);
                         c.AddBool("Looping", &comp.Looping);
                         c.AddFloat("Playback Speed", &comp.PlaybackSpeed, 0.05f, 0.0f, 10.0f);
                         c.AddFloat("Scale", &comp.Scale, 0.05f, 0.01f, 100.0f);
                         c.AddColor4("Color Tint", &comp.ColorTint);

                         auto ctrlRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                         ctrlRow->StyleClass = "FieldRow";
                         ctrlRow->WidthMode = NoxUI::UISizeMode::Fill;
                         auto restartBtn = NoxUI::Button("Restart", [&comp]()
                         {
                             comp.Playing = true;
                             comp.Runtime.NeedsRestart = true;
                         });
                         ctrlRow->AddChild(restartBtn);

                         VfxAsset* asset = comp.Vfx != 0
                             ? const_cast<VfxAsset*>(AssetManager::FindLoadedAsset<VfxAsset>(comp.Vfx))
                             : nullptr;
                         if (asset)
                         {
                             auto openBtn = NoxUI::Button("Open VFX Editor", [this, handle = comp.Vfx]()
                             {
                                 if (m_OnOpenAsset)
                                     m_OnOpenAsset(handle);
                             });
                             ctrlRow->AddChild(openBtn);

                             auto saveBtn = NoxUI::Button("Save .nvfx", [asset, handle = comp.Vfx]()
                             {
                                 std::filesystem::path savePath = asset->FilePath;
                                 if (savePath.empty() && Project::GetActive())
                                 {
                                     if (auto mgr = Project::GetActive()->GetEditorAssetManager())
                                     {
                                         const AssetMetadata& meta = mgr->GetMetadata(handle);
                                         if (!meta.FilePath.empty())
                                             savePath = Project::GetAssetFileSystemPath(meta.FilePath);
                                     }
                                 }
                                 if (!savePath.empty())
                                     asset->Save(savePath);
                             });
                             ctrlRow->AddChild(saveBtn);
                         }
                         c.AddRow("Playback", ctrlRow);

                         if (asset)
                         {
                             auto presetRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                             presetRow->StyleClass = "FieldRow";
                             presetRow->WidthMode = NoxUI::UISizeMode::Fill;
                             for (const char* presetName : { "Teleport", "Fireball", "Lightning" })
                             {
                                 auto btn = NoxUI::Button(presetName, [this, asset, &comp, name = std::string(presetName)]()
                                 {
                                     asset->LoadPreset(name);
                                     comp.Playing = true;
                                     comp.Runtime.NeedsRestart = true;
                                     NotifyMutated(true);
                                 });
                                 btn->AutoIcon = false; // a preset name, not an action
                                 presetRow->AddChild(btn);
                             }
                             c.AddRow("Load Preset", presetRow);

                             c.AddFloat("Duration (s)", &asset->Duration, 0.1f, 0.0f, 60.0f);

                             static const char* layerTypeNames[] = {
                                 "Particles", "Trail", "Beam", "Decal", "Distortion", "Volume", "LocalFog", "PointLight"
                             };

                             auto addLayerRow1 = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                             addLayerRow1->StyleClass = "FieldRow";
                             addLayerRow1->WidthMode = NoxUI::UISizeMode::Fill;
                             auto addLayerRow2 = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                             addLayerRow2->StyleClass = "FieldRow";
                             addLayerRow2->WidthMode = NoxUI::UISizeMode::Fill;
                             for (int lt = 0; lt < 8; ++lt)
                             {
                                 auto addBtn = NoxUI::Button(std::string(layerTypeNames[lt]), [this, asset, &comp, lt]()
                                 {
                                     VfxLayer nl{};
                                     nl.Name = std::string(layerTypeNames[lt]) + " " + std::to_string(asset->Layers.size() + 1);
                                     nl.Type = static_cast<VfxLayerType>(lt);
                                     nl.Enabled = true;
                                     asset->Layers.push_back(std::move(nl));
                                     comp.Runtime.NeedsRestart = true;
                                     NotifyMutated(true);
                                 });
                                 addBtn->Icon = "lucide:plus";
                                 (lt < 4 ? addLayerRow1 : addLayerRow2)->AddChild(addBtn);
                             }
                             c.AddRow("Add Layer", addLayerRow1);
                             c.AddRow("", addLayerRow2);

                             for (size_t i = 0; i < asset->Layers.size(); ++i)
                             {
                                 VfxLayer& layer = asset->Layers[i];
                                 const int tIdx = std::clamp(static_cast<int>(layer.Type), 0, 7);
                                 auto headerRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                                 headerRow->StyleClass = "FieldRow";
                                 headerRow->WidthMode = NoxUI::UISizeMode::Fill;

                                 auto enBox = NoxUI::MakeUI<NoxUI::UICheckBox>("", layer.Enabled);
                                 enBox->OnChanged = [&layer](bool v) { layer.Enabled = v; };
                                 headerRow->AddChild(enBox);

                                 auto titleLbl = NoxUI::MakeUI<NoxUI::UILabel>(layer.Name + " [" + layerTypeNames[tIdx] + "]");
                                 titleLbl->WidthMode = NoxUI::UISizeMode::Fill;
                                 titleLbl->FlexWeight = 1.0f;
                                 headerRow->AddChild(titleLbl);

                                 auto delBtn = NoxUI::Button("x", [this, asset, &comp, i]()
                                 {
                                     if (i < asset->Layers.size())
                                         asset->Layers.erase(asset->Layers.begin() + static_cast<ptrdiff_t>(i));
                                     comp.Runtime.NeedsRestart = true;
                                     NotifyMutated(true);
                                 });
                                 delBtn->IconReplacesText = true;
                                 delBtn->StyleClasses = { "RowIcon" }; // (a square button of the row's height)
                                 headerRow->AddChild(delBtn);
                                 c.Body->AddChild(headerRow);

                                 // Compact key controls per layer type
                                 switch (layer.Type)
                                 {
                                 case VfxLayerType::Particles:
                                     c.AddFloat("  Rate", &layer.Particle.SpawnRate, 1.0f, 0.0f, 100000.0f);
                                     c.AddFloat("  Intensity", &layer.Particle.Intensity, 0.1f, 0.0f, 50.0f);
                                     c.AddColor4("  Color Start", &layer.Particle.ColorStart);
                                     break;
                                 case VfxLayerType::Trail:
                                     c.AddFloat("  Width", &layer.Trail.WidthStart, 0.02f, 0.01f, 10.0f);
                                     c.AddFloat("  Intensity", &layer.Trail.Intensity, 0.1f, 0.0f, 50.0f);
                                     break;
                                 case VfxLayerType::Beam:
                                     c.AddVec3("  Target Offset", &layer.Beam.TargetOffset, 0.1f);
                                     c.AddFloat("  Noise Amp", &layer.Beam.NoiseAmplitude, 0.02f, 0.0f, 5.0f);
                                     c.AddFloat("  Intensity", &layer.Beam.Intensity, 0.2f, 0.0f, 50.0f);
                                     break;
                                 case VfxLayerType::Decal:
                                     c.AddVec3("  Size (m)", &layer.Decal.Size, 0.1f);
                                     c.AddFloat("  Emissive", &layer.Decal.EmissiveIntensity, 0.1f, 0.0f, 50.0f);
                                     break;
                                 case VfxLayerType::Distortion:
                                     c.AddFloat("  Radius (m)", &layer.Distortion.Radius, 0.05f, 0.05f, 50.0f);
                                     c.AddFloat("  Strength", &layer.Distortion.Strength, 0.005f, 0.0f, 0.5f);
                                     break;
                                 case VfxLayerType::Volume:
                                     c.AddFloat("  Density", &layer.Volume.DensityScale, 0.1f, 0.0f, 50.0f);
                                     c.AddFloat("  Emission", &layer.Volume.EmissionScale, 0.1f, 0.0f, 50.0f);
                                     break;
                                 case VfxLayerType::LocalFog:
                                     c.AddFloat("  Density", &layer.LocalFog.Density, 0.02f, 0.0f, 10.0f);
                                     c.AddFloat("  Emissive", &layer.LocalFog.EmissiveIntensity, 0.05f, 0.0f, 50.0f);
                                     break;
                                 case VfxLayerType::PointLight:
                                     c.AddColor3("  Color", &layer.Light.Color);
                                     c.AddFloat("  Intensity", &layer.Light.Intensity, 0.5f, 0.0f, 500.0f);
                                     c.AddFloat("  Radius (m)", &layer.Light.Radius, 0.2f, 0.1f, 100.0f);
                                     break;
                                 }
                             }
                         }
                     });
        }

        makeReflectedCard(TypeRegistry::Get().Find<TextComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<UIDocumentComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<WorldPartitionComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<WorldStreamingSourceComponent>());
        makeReflectedCard(TypeRegistry::Get().Find<NetworkIdentityComponent>());

        if (entity.HasComponent<MetadataComponent>())
        {
            makeCard("Metadata", true, {},
                     [entity]() mutable { entity.RemoveComponent<MetadataComponent>(); },
                     [this, entity](CardBuilder& c) mutable
                     {
                         auto& comp = entity.GetComponent<MetadataComponent>();
                         for (size_t i = 0; i < comp.Values.size(); ++i)
                         {
                             auto kvRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
                             kvRow->StyleClass = "FieldRow";
                             kvRow->WidthMode = NoxUI::UISizeMode::Fill;
                             auto keyIn = NoxUI::MakeUI<NoxUI::UITextInput>(comp.Values[i].first, "Key");
                             keyIn->WidthMode = NoxUI::UISizeMode::Fill;
                             keyIn->FlexWeight = 0.45f;
                             keyIn->OnChanged = [this, &comp, i](const std::string& k) { comp.Values[i].first = k; NotifyMutated(false); };
                             auto valIn = NoxUI::MakeUI<NoxUI::UITextInput>(comp.Values[i].second, "Value");
                             valIn->WidthMode = NoxUI::UISizeMode::Fill;
                             valIn->FlexWeight = 0.55f;
                             valIn->OnChanged = [this, &comp, i](const std::string& v) { comp.Values[i].second = v; NotifyMutated(false); };
                             auto delBtn = NoxUI::Button("x", [this, &comp, i]()
                             {
                                 if (i < comp.Values.size())
                                     comp.Values.erase(comp.Values.begin() + static_cast<ptrdiff_t>(i));
                                 NotifyMutated(true);
                             });
                             delBtn->IconReplacesText = true;
                             delBtn->StyleClasses = { "RowIcon" }; // (a square button of the row's height)
                             kvRow->AddChild(keyIn);
                             kvRow->AddChild(valIn);
                             kvRow->AddChild(delBtn);
                             c.Body->AddChild(kvRow);
                         }
                         auto addBtn = NoxUI::Button("Add Key/Value", [this, &comp]()
                         {
                             comp.Values.emplace_back("Key", "Value");
                             NotifyMutated(true);
                         });
                         c.AddRow("", addBtn);
                     });
        }
        if (!m_Isolate.empty() && std::find(m_Components.begin(), m_Components.end(), m_Isolate) == m_Components.end())
            InspectComponent("");
        if (m_Navigator->Visible)
        {
            m_Navigator->FixedSize.y = std::min(160.f, 32.f * (1 + m_Components.size()));
            auto add = [this](std::string title) {
                auto b = NoxUI::MakeUI<NoxUI::UIButton>(title.empty() ? "All Components" : title, [this, title]() { InspectComponent(title); });
                b->WidthMode = NoxUI::UISizeMode::Fill;
                b->AlignStart = true;
                b->Icon = title.empty() ? "lucide:layers" : ComponentCardIcon(title);
                b->StyleClasses = {"InspectorNav"};
                if (m_Isolate == title) b->StyleClasses.emplace_back("InspectorChosen");
                m_Navigator->AddChild(b);
            };
            add("");
            for (const auto& title : m_Components) add(title);
        }
        if (m_ReturnScene)
        {
            // The scroll surface, search and jump list stay interactive. Skip sample fields in tab traversal.
            auto skipFocus = [](auto&& self, NoxUI::UIElement& control) -> void {
                control.Focusable = false;
                for (auto& child : control.GetChildren()) self(self, *child);
            };
            skipFocus(skipFocus, *m_Sections);
            if (filterLower.empty() && m_Isolate.empty() && !m_ModifiedOnly && !m_FavoritesOnly)
                NOX_CORE_INFO("Inspector preview: {} unique cards ({} registered types plus three instance cards)", m_Sections->GetChildren().size(), TypeRegistry::Get().AllComponents().size());
        }
        if (m_Sections->GetChildren().empty())
            m_Sections->AddChild(NoxUI::Button("Clear Filters", [this]() { InspectComponent(""); }));
    }

    void InspectorPanel::ShowAddComponentMenu(const NoxUI::UIRect& triggerBounds)
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx || !m_Primary || !m_Context || m_Context->IsEntityLocked(m_Primary))
            return;

        Entity entity = m_Primary;
        auto addEntry = [&]<typename T>(const char* label, std::function<void(T&)> onInit = {}) -> NoxUI::UIMenuItem
        {
            const bool alreadyHas = entity.HasComponent<T>();
            return {
                label, "",
                [this, entity, onInit]() mutable
                {
                    if (!entity || entity.HasComponent<T>())
                        return;
                    T& added = entity.AddComponent<T>();
                    if (onInit)
                        onInit(added);
                    NotifyMutated(true);
                },
                false, !alreadyHas, alreadyHas
            };
        };

        EnsureCoreComponentReflectionRegistered();
        auto addReflectedEntry = [&](const TypeDesc* desc) -> NoxUI::UIMenuItem
        {
            const bool alreadyHas = desc && desc->EntityOps.Has && desc->EntityOps.Has(entity);
            return {
                desc ? desc->DisplayName : std::string(), "",
                [this, entity, desc]() mutable
                {
                    if (!entity || !desc || !desc->EntityOps.Has || !desc->EntityOps.Add || desc->EntityOps.Has(entity))
                        return;
                    desc->EntityOps.Add(entity);
                    if (desc->EntityOps.OnAdded)
                        desc->EntityOps.OnAdded(entity);
                    NotifyMutated(true);
                },
                false, desc != nullptr && !alreadyHas, alreadyHas
            };
        };

        auto& reg = TypeRegistry::Get();
        std::vector<NoxUI::UIMenuItem> rendering = {
            addEntry.template operator()<MeshComponent>("Mesh"),
            addEntry.template operator()<MaterialComponent>("Material"),
            addEntry.template operator()<CameraComponent>("Camera"),
            addReflectedEntry(reg.Find<SpriteRendererComponent>()),
            addReflectedEntry(reg.Find<CircleRendererComponent>()),
            addEntry.template operator()<ParticleEmitterComponent>("Particle Emitter"),
            addReflectedEntry(reg.Find<TrailRendererComponent>()),
            addReflectedEntry(reg.Find<BeamRendererComponent>()),
            addReflectedEntry(reg.Find<DecalComponent>()),
            addReflectedEntry(reg.Find<DistortionComponent>()),
            addReflectedEntry(reg.Find<VolumeComponent>()),
            addReflectedEntry(reg.Find<LocalFogVolumeComponent>()),
            addReflectedEntry(reg.Find<WaterComponent>()),
            addReflectedEntry(reg.Find<VoxelWorldComponent>()),
            addEntry.template operator()<VfxComponent>("VFX System"),
            addReflectedEntry(reg.Find<TextComponent>()),
            addReflectedEntry(reg.Find<PostProcessVolumeComponent>())
        };

        std::vector<NoxUI::UIMenuItem> lighting;
        for (const TypeDesc* desc : reg.ComponentsInCategory("Lighting"))
            if (!desc->HasFlag(TypeFlags::CustomInspector))
                lighting.push_back(addReflectedEntry(desc));

        std::vector<NoxUI::UIMenuItem> physics3D = {
            addReflectedEntry(reg.Find<RigidBody3DComponent>()),
            addEntry.template operator()<BoxCollider3DComponent>("Box Collider 3D", [entity](BoxCollider3DComponent& c) mutable { FitColliderToMesh(entity, c); }),
            addEntry.template operator()<SphereCollider3DComponent>("Sphere Collider 3D", [entity](SphereCollider3DComponent& c) mutable { FitColliderToMesh(entity, c); }),
            addEntry.template operator()<CapsuleCollider3DComponent>("Capsule Collider 3D", [entity](CapsuleCollider3DComponent& c) mutable { FitColliderToMesh(entity, c); }),
            addReflectedEntry(reg.Find<CylinderCollider3DComponent>()),
            addReflectedEntry(reg.Find<PlaneCollider3DComponent>()),
            addEntry.template operator()<MeshCollider3DComponent>("Mesh Collider 3D", [entity](MeshCollider3DComponent& c) mutable
            {
                if (entity.HasComponent<MeshComponent>())
                {
                    const auto& mc = entity.GetComponent<MeshComponent>();
                    c.Mesh = mc.Mesh;
                    c.SubmeshIndex = mc.SubmeshIndex;
                    c.SubmeshCount = mc.SubmeshCount;
                }
            }),
            addReflectedEntry(reg.Find<CharacterController3DComponent>())
        };

        std::vector<NoxUI::UIMenuItem> twoD = { addReflectedEntry(reg.Find<SpriteRendererComponent>()) };
        for (const TypeDesc* desc : reg.ComponentsInCategory("2D"))
            if (!desc->HasFlag(TypeFlags::CustomInspector))
                twoD.push_back(addReflectedEntry(desc));

        std::vector<NoxUI::UIMenuItem> physics2D;
        for (const TypeDesc* desc : reg.ComponentsInCategory("Physics 2D"))
            if (!desc->HasFlag(TypeFlags::CustomInspector))
                physics2D.push_back(addReflectedEntry(desc));

        std::vector<NoxUI::UIMenuItem> audio = {
            addEntry.template operator()<AudioSourceComponent>("Audio Source"),
            addReflectedEntry(reg.Find<ImpactSoundComponent>()),
            addReflectedEntry(reg.Find<AudioListenerComponent>()),
            addReflectedEntry(reg.Find<AudioVolumeComponent>()),
            addReflectedEntry(reg.Find<AcousticProbeVolumeComponent>())
        };

        std::vector<NoxUI::UIMenuItem> animation = {
            addEntry.template operator()<AnimatorComponent>("Animator"),
            addReflectedEntry(reg.Find<BoneSocketComponent>()),
            addReflectedEntry(reg.Find<TimelinePlayerComponent>())
        };

        std::vector<NoxUI::UIMenuItem> uiComponents;
        for (const TypeDesc* desc : reg.ComponentsInCategory("UI"))
            if (!desc->HasFlag(TypeFlags::CustomInspector))
                uiComponents.push_back(addReflectedEntry(desc));

        std::vector<NoxUI::UIMenuItem> splines;
        for (const TypeDesc* desc : reg.ComponentsInCategory("Splines"))
            if (!desc->HasFlag(TypeFlags::CustomInspector))
                splines.push_back(addReflectedEntry(desc));

        std::vector<NoxUI::UIMenuItem> navigation;
        for (const TypeDesc* desc : reg.ComponentsInCategory("Navigation"))
            if (!desc->HasFlag(TypeFlags::CustomInspector))
                navigation.push_back(addReflectedEntry(desc));

        std::vector<NoxUI::UIMenuItem> worldAndNet;
        for (const TypeDesc* desc : reg.ComponentsInCategory("World"))
            if (!desc->HasFlag(TypeFlags::CustomInspector))
                worldAndNet.push_back(addReflectedEntry(desc));
        for (const TypeDesc* desc : reg.ComponentsInCategory("Networking"))
            if (!desc->HasFlag(TypeFlags::CustomInspector))
                worldAndNet.push_back(addReflectedEntry(desc));

        std::vector<NoxUI::UIMenuItem> rootItems = {
            addEntry.template operator()<ScriptComponent>("Script"),
            { "Rendering", "", {}, false, true, false, false, "", std::move(rendering) },
            { "2D", "", {}, false, true, false, false, "", std::move(twoD) },
            { "Lighting", "", {}, false, true, false, false, "", std::move(lighting) },
            { "UI", "", {}, false, true, false, false, "", std::move(uiComponents) },
            { "Physics 3D", "", {}, false, true, false, false, "", std::move(physics3D) },
            { "Physics 2D", "", {}, false, true, false, false, "", std::move(physics2D) },
            { "Audio", "", {}, false, true, false, false, "", std::move(audio) },
            { "Animation", "", {}, false, true, false, false, "", std::move(animation) },
            { "Splines", "", {}, false, true, false, false, "", std::move(splines) },
            { "Navigation", "", {}, false, true, false, false, "", std::move(navigation) },
            { "World & Networking", "", {}, false, true, false, false, "", std::move(worldAndNet) },
            addEntry.template operator()<MetadataComponent>("Metadata")
        };

        InspectorPicker(*ctx, triggerBounds, std::move(rootItems), "Search components");
    }
}
