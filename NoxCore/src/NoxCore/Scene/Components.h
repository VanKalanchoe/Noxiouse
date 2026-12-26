#pragma once
#include "WorldPartition.h"
#include "NoxCore/Renderer/PostProcessSettings.h"
#include <entt/entt.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include "string"
#include <unordered_map>

#include "SceneCamera.h"

#include "NoxCore/Core/UUID.h"
#include "NoxCore/Core/WorldUnits.h"

#include "box2d/box2d.h"
#include "NoxCore/Animation/Animator.h"
#include "NoxCore/Animation/Timeline.h"
#include "NoxCore/Animation/AnimationGraphInstance.h"

#include "NoxCore/Renderer/Font.h"

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Audio/AudioEngine.h"
#include "NoxCore/Audio/AcousticData.h"
#include "NoxCore/Scripting/ScriptTypes.h"
#include "NoxCore/Renderer/DataTypes.h"
#include "NoxCore/Voxel/VoxelTypes.h"
#include "NoxCore/Spline/SplineCurve.h"
#include "NoxCore/Spline/SplineGraph.h"
#include "NoxCore/Spline/SplineMeshBuilder.h"
#include "NoxCore/Navigation/NavTypes.h"
#include "Components2D.h"

namespace Nox::Voxel { struct VoxelEdits; class VoxelWorld; }

namespace Nox
{
    struct IDComponent
    {
        UUID ID;
        IDComponent() = default;
        IDComponent(const IDComponent&) = default;
        IDComponent(const UUID& uuid) : ID(uuid) {}
    };

    struct TagComponent
    {
        std::string Tag;
        TagComponent() = default;
        TagComponent(const TagComponent&) = default;
        TagComponent(const std::string& tag) : Tag(tag) {}
    };
    
    // Large world coordinates (Engine_Architecture_Plan_2026.md §5.14a, Unreal's LWC): the translation is double precision, so a
    // position keeps sub-millimetre precision anywhere a world reaches (float loses it a few kilometres out). Rotation and scale
    // need no more than float.
    struct TransformComponent
    {
        glm::dvec3 Translation = {0.0, 0.0, 0.0};
        glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f };
        glm::vec3 Scale = {1.0f, 1.0f, 1.0f};

        TransformComponent() = default;
        TransformComponent(const TransformComponent&) = default;
        TransformComponent(const glm::dvec3& translation) : Translation(translation) {}

        glm::dmat4 GetTransform() const
        {
            const glm::mat4 rotation = glm::toMat4(glm::quat(Rotation));

            return glm::translate(glm::dmat4(1.0), Translation)
                * glm::dmat4(rotation)
                * glm::scale(glm::dmat4(1.0), glm::dvec3(Scale));
        }
    };
    
    // Cached World Matrix for Scene Graph (double precision: large world coordinates, see TransformComponent). The renderer
    // takes it relative to its origin (Math::RelativeTo).
    struct WorldTransformComponent
    {
        glm::dmat4 WorldMatrix{ 1.0 };

        WorldTransformComponent() = default;
        WorldTransformComponent(const WorldTransformComponent&) = default;
        WorldTransformComponent(const glm::dmat4& world) : WorldMatrix(world) {}

        glm::dvec3 GetPosition() const { return glm::dvec3(WorldMatrix[3]); }
        operator const glm::dmat4&() const { return WorldMatrix; }
    };

    // Scene Graph Hierarchy Links (UUID-based for safety)
    struct RelationshipComponent
    {
        UUID Parent = 0;
        std::vector<UUID> Children;

        RelationshipComponent() = default;
        RelationshipComponent(const RelationshipComponent&) = default;
    };

    // The outliner folder an entity is filed under, like Unreal's: a path ("Bistro/Props") that only groups rows in the
    // hierarchy panel. Not an entity, no transform, no parenting. Empty / absent = the top level.
    struct FolderComponent
    {
        std::string Path;

        FolderComponent() = default;
        FolderComponent(const FolderComponent&) = default;
        FolderComponent(const std::string& path) : Path(path) {}
    };

    // Dirty Transform Tracking
    // Present on every entity (added at creation). Set instead of added/removed, so marking and clearing are plain
    // writes that tasks can do without structural registry changes.
    struct DirtyTransformComponent
    {
        bool isDirty = true;
    };
    
    struct MeshComponent
    {
        AssetHandle Mesh = 0;
        uint32_t SubmeshIndex = 0;
        uint32_t SubmeshCount = 1;
        // Morph target weights by target name (Unreal's SetMorphTarget): set by hand or by a script, they win over animation; a target
        // named in neither keeps the mesh's default weight.
        std::map<std::string, float> MorphWeights;
        // The hands or the weapon of the one who plays: drawn with the primary camera's First Person FOV and Scale (FirstPersonView.h).
        bool FirstPerson = false;
        // Runtime only: this frame's weights from animation (its own animator, or a node animation targeting its node), and the ones a
        // sequencer's Morph Weight tracks set (over the animation's).
        std::map<std::string, float> AnimatedMorphWeights;
        std::map<std::string, float> SequencerMorphWeights;
        
        MeshComponent() = default;
        MeshComponent(const MeshComponent&) = default;
        MeshComponent(AssetHandle mesh) : Mesh(mesh) {};
    };
    
    struct MaterialComponent
    {
        // Per-slot overrides of the mesh's materials (indexed by submesh, UE's OverrideMaterials). A zero handle, or no
        // entry, uses the mesh primitive's own .nmat; without overrides the list is empty and nothing is serialized.
        std::vector<AssetHandle> MaterialAssets;

        // Values this entity sets on its materials (Unreal's dynamic material instance parameters): over the slot's material, on this
        // entity only, without a material asset of its own. Slot UINT32_MAX: every slot. Later entries win over earlier ones.
        struct Parameter
        {
            MaterialParameter Name = MaterialParameter::BaseColor;
            glm::vec4 Value{ 1.0f };
            uint32_t Slot = UINT32_MAX;
        };
        std::vector<Parameter> Parameters;
        // Runtime only: what a sequencer's Material Parameter tracks set (over Parameters), kept after the timeline as it left them.
        std::vector<Parameter> SequencerParameters;

        // A material graph's parameter this entity sets (Unreal's SetScalarParameterValue / SetVectorParameterValue /
        // SetTextureParameterValue on a dynamic material instance): by its name in the graph -- a Scalar / Vector Parameter node's Name, a
        // Texture Sample's Parameter Name --, over the slot's material's value (its .nmat override, else the graph's default). A slot whose
        // material has no graph, or a graph without that name, is unchanged. Slot UINT32_MAX: every slot; later entries win.
        struct GraphParameter
        {
            std::string Name;
            bool IsTexture = false;
            glm::vec4 Value{ 0.0f }; // a scalar's in x
            std::string Texture;     // a texture's path in the project's Assets (generic separators); empty: none (white / flat)
            uint32_t Slot = UINT32_MAX;
        };
        std::vector<GraphParameter> GraphParameters;

        bool HasParameters() const { return !Parameters.empty() || !SequencerParameters.empty() || !GraphParameters.empty(); }
        // The slot's material with this entity's parameters applied.
        void ApplyParameters(MaterialData& material, uint32_t slot) const
        {
            for (const std::vector<Parameter>* list : { &Parameters, &SequencerParameters })
                for (const Parameter& parameter : *list)
                    if (parameter.Slot == UINT32_MAX || parameter.Slot == slot)
                        MaterialParameters::Apply(material, parameter.Name, parameter.Value);
            for (const GraphParameter& parameter : GraphParameters)
            {
                if (parameter.Slot != UINT32_MAX && parameter.Slot != slot)
                    continue;
                // (the material's own override of the name, if any, is replaced: the renderer packs the first match by name and kind)
                auto found = std::find_if(material.GraphParameters.begin(), material.GraphParameters.end(),
                                          [&](const MaterialGraphParameterValue& value) { return value.Name == parameter.Name && value.IsTexture == parameter.IsTexture; });
                if (found == material.GraphParameters.end())
                    found = material.GraphParameters.insert(material.GraphParameters.end(), MaterialGraphParameterValue{ parameter.Name, parameter.IsTexture });
                found->Value = parameter.Value;
                found->Texture = parameter.Texture;
            }
        }
        // This entity's value for a graph parameter (null: it sets none; slot UINT32_MAX: the every-slot one).
        GraphParameter* FindGraphParameter(const std::string& name, bool isTexture, uint32_t slot)
        {
            for (GraphParameter& parameter : GraphParameters)
                if (parameter.Name == name && parameter.IsTexture == isTexture && parameter.Slot == slot)
                    return &parameter;
            return nullptr;
        }

        MaterialComponent() = default;
        MaterialComponent(const MaterialComponent&) = default;
    };
    
    // Named values on an entity (Godot's node metadata, Unreal's actor tags and user-defined attributes): from an imported model's glTF
    // extras (Blender's custom properties) or set by hand, read by scripts (Entity.GetMetadata). Values are text: strings as they
    // are, numbers and the rest as their JSON. In the order they were given.
    struct MetadataComponent
    {
        std::vector<std::pair<std::string, std::string>> Values;

        const std::string* Find(std::string_view key) const
        {
            for (const auto& [name, value] : Values)
                if (name == key)
                    return &value;
            return nullptr;
        }

        MetadataComponent() = default;
        MetadataComponent(const MetadataComponent&) = default;
    };

    // What a model instance changed on one of its nodes; everything else comes from the model's cooked node data.
    struct ModelNodeOverride
    {
        uint32_t NodeIndex = 0;
        std::optional<TransformComponent> Transform;
        std::optional<std::string> Name;
        std::vector<AssetHandle> MaterialAssets; // MaterialComponent overrides, empty for none
    };

    // Root of an imported model placed in a scene (UE's Packed Level Actor / Unity's model prefab instance): its node
    // entities are spawned from the model's cooked node data once the model is loaded, and only this component is saved
    // for them -- removed nodes and per-node overrides (§5.11.5).
    struct ModelInstanceComponent
    {
        AssetHandle Model = 0;
        std::vector<uint32_t> RemovedNodes;       // glTF node indices deleted from this instance
        std::vector<ModelNodeOverride> Overrides; // to apply at spawn; the node entities hold them once spawned
        bool AtFileLayout = false;                // a per-mesh asset: spawn the file's instances of it, each where the file had it
        bool Spawned = false;                     // runtime only

        ModelInstanceComponent() = default;
        ModelInstanceComponent(const ModelInstanceComponent&) = default;
    };

    // A node entity spawned from a model instance (never saved: it is spawned again on load).
    struct ModelNodeComponent
    {
        UUID Instance = 0; // the instance root
        uint32_t NodeIndex = 0;

        ModelNodeComponent() = default;
        ModelNodeComponent(const ModelNodeComponent&) = default;
    };

    // One field of one component of one entity of a prefab instance that differs from the prefab (docs/plans/Prefab_Architecture_Plan_2026.md
    // P5). Found by comparing the entity's serialized components with the prefab's, so it works for every component; applied by
    // patching the prefab's text before the entities are built.
    struct PrefabPropertyOverride
    {
        uint64_t Entity = 0;   // the entity's id in the prefab file
        std::string Component; // the component's YAML key, e.g. "RigidBody3DComponent"
        std::string Field;     // a field of it, e.g. "AngularDamping"
        std::string Value;     // its value as YAML text, e.g. "0.9" or "[1, 0, 0]"

        bool SameField(const PrefabPropertyOverride& other) const
        {
            return Entity == other.Entity && Component == other.Component && Field == other.Field;
        }
    };

    // A change to the STRUCTURE of a prefab instance (P6a): an entity of the prefab that was deleted on this instance, a component of
    // one of its entities that was removed, or one that was added. (Added entities are ordinary scene entities below the spawned
    // ones and save with the scene.) Found by comparing the entity's serialized component keys with the prefab's.
    struct PrefabStructureChange
    {
        enum class ChangeKind : uint8_t { RemovedEntity, RemovedComponent, AddedComponent };

        ChangeKind Kind = ChangeKind::RemovedEntity;
        uint64_t Entity = 0;   // the entity's id in the prefab file
        std::string Component; // the component's YAML key (unused for a removed entity)
        std::string Value;     // an added component: its fields as YAML text

        bool SameChange(const PrefabStructureChange& other) const
        {
            return Kind == other.Kind && Entity == other.Entity && Component == other.Component;
        }
    };

    // The differences of a prefab instance that sits INSIDE another prefab's instance (nested prefabs, P6b). The inner instance's own
    // entities are spawned, not saved, so the outer instance saves what differs from what the prefab file says about the inner one.
    struct PrefabNestedChange
    {
        uint64_t Entity = 0; // the inner instance's root: its id in the outer prefab's file
        std::vector<PrefabPropertyOverride> Overrides;
        std::vector<PrefabStructureChange> Structure;
        std::vector<PrefabNestedChange> Nested; // instances inside the inner one
    };

    // Root of a prefab instance placed in a scene (Stage C, docs/plans/Prefab_Architecture_Plan_2026.md): the entities of the
    // prefab (.nprefab) are spawned from the asset once it is loaded (PrefabInstance::SpawnPending), and only this component,
    // the root's own name/transform/parent/folder are saved for them.
    struct PrefabInstanceComponent
    {
        AssetHandle Prefab = 0;
        bool Spawned = false; // runtime only
        // A freshly placed instance takes the rotation and scale of the prefab's root when it spawns (its position is where it
        // was placed); saved instances keep their own. Runtime only, cleared by the spawn.
        bool InitTransform = false;
        // What differs from the prefab: applied when the instance spawns. Once it is spawned the entities hold the values and this
        // is only what was captured last (PrefabInstance::CollectOverrides works it out from the entities).
        std::vector<PrefabPropertyOverride> Overrides;
        std::vector<PrefabStructureChange> Structure; // deleted entities, removed and added components (same rule as Overrides)
        // The name a spawned entity had when it was deleted on this instance (prefab file id -> name): shown for the deletion, since the
        // entity itself is gone. Filled by Scene::DestroyEntity and from `Structure` when the instance spawns.
        std::unordered_map<uint64_t, std::string> RemovedNames;
        std::vector<PrefabNestedChange> Nested; // prefab instances inside this one that differ from the prefab's own text of them

        PrefabInstanceComponent() = default;
        PrefabInstanceComponent(const PrefabInstanceComponent&) = default;
    };

    // An entity spawned from a prefab instance (never saved: it is spawned again on load).
    struct PrefabNodeComponent
    {
        UUID Instance = 0;    // the instance root
        uint64_t LocalId = 0; // the entity's id in the prefab file

        PrefabNodeComponent() = default;
        PrefabNodeComponent(const PrefabNodeComponent&) = default;
    };

    // Following KHR_Punctual
    struct DirectionalLightComponent
    {
        glm::vec3 Color{ 1.0f, 1.0f, 1.0f };
        float Intensity = 1.0f;
        float AngularDiameter = 0.5357f; // In degrees (UE5 default: 0.5357 deg = astronomical Sun diameter)
        uint32_t ShadowSamples = 1;      // 1 for fast stochastic + DLSS/NRD, 2-8 for high quality

        bool CastShadows = true;
        bool UseTemperature = false;
        float Temperature = 6500.f; // kelvin
        float VolumetricScattering = 1.0f; // how much it lights volumetric fog and local fog volumes (0: surfaces only)

        glm::vec3 EffectiveColor() const;
        DirectionalLightComponent() = default;
        DirectionalLightComponent(const DirectionalLightComponent&) = default;
    };

    struct PointLightComponent
    {
        glm::vec3 Color{ 1.0f, 1.0f, 1.0f };
        float Intensity = 5.0f;
        float Range = WorldUnits::FromMeters(10.0f);
        float Radius = WorldUnits::FromMeters(0.05f); // light source radius (UE5 default: 0.05 m = 5 cm bulb)
        uint32_t ShadowSamples = 1;

        bool CastShadows = true;
        bool UseTemperature = false;
        float Temperature = 6500.f; // kelvin
        float VolumetricScattering = 1.0f; // how much it lights volumetric fog and local fog volumes (0: surfaces only)

        glm::vec3 EffectiveColor() const;
        PointLightComponent() = default;
        PointLightComponent(const PointLightComponent&) = default;
    };

    struct SpotLightComponent
    {
        glm::vec3 Color{ 1.0f, 1.0f, 1.0f };
        float Intensity = 10.0f;
        float Range = WorldUnits::FromMeters(15.0f);
        float InnerAngle = 20.0f; // degrees
        float OuterAngle = 35.0f; // degrees
        float Radius = WorldUnits::FromMeters(0.05f); // light source radius (UE5 default: 0.05 m = 5 cm bulb)
        uint32_t ShadowSamples = 1;

        bool CastShadows = true;
        bool UseTemperature = false;
        float Temperature = 6500.f; // kelvin
        float VolumetricScattering = 1.0f; // how much it lights volumetric fog and local fog volumes (0: surfaces only)

        glm::vec3 EffectiveColor() const;
        SpotLightComponent() = default;
        SpotLightComponent(const SpotLightComponent&) = default;
    };

    // A rectangle that emits light from its front (the entity's -Z, like a spot light's direction): soft area light and soft ray traced
    // shadows, a light panel, a window, a TV. Width / Height are world units along the entity's X / Y (scaled with it); Intensity is the
    // brightness of its surface (radiance): a 1 x 0.5 m panel of Intensity 10 lights a wall 2 m away about as a default point light.
    struct RectLightComponent
    {
        glm::vec3 Color{ 1.0f, 1.0f, 1.0f };
        float Intensity = 10.0f;
        float Width = WorldUnits::FromMeters(1.0f);
        float Height = WorldUnits::FromMeters(0.5f);
        float Range = 0.0f; // world units; 0 = unlimited

        bool CastShadows = true;
        bool UseTemperature = false;
        float Temperature = 6500.f;

        glm::vec3 EffectiveColor() const;
        RectLightComponent() = default;
        RectLightComponent(const RectLightComponent&) = default;
    };

    // A disc that emits light from its front (the entity's -Z): a round area light -- a ceiling downlight, a porthole, a lamp
    // shade's opening. Radius in world units in the entity's X / Y plane (scaled with it); Intensity is its surface's radiance,
    // like the rect light's.
    struct DiscLightComponent
    {
        glm::vec3 Color{ 1.0f, 1.0f, 1.0f };
        float Intensity = 10.0f;
        float Radius = WorldUnits::FromMeters(0.15f);
        float Range = 0.0f; // world units; 0 = unlimited

        bool CastShadows = true;
        bool UseTemperature = false;
        float Temperature = 6500.f;

        glm::vec3 EffectiveColor() const;
        DiscLightComponent() = default;
        DiscLightComponent(const DiscLightComponent&) = default;
    };

    // A reflection probe (RS4b; UE5's box reflection capture, Godot's ReflectionProbe): the scene captured from the entity's position into a
    // cubemap; inside its box (Extents: half size along the entity's axes, scaled with it) the specular environment comes from it,
    // box-projected, fading in over BlendDistance from the box's sides. Captured when added, moved or changed, or with Recapture (one
    // probe a frame); Resolution texels per cube face.
    enum class ReflectionProbeSource : uint32_t { CapturedScene, SpecifiedCubemap };

    struct ReflectionProbeComponent
    {
        glm::vec3 Extents{ WorldUnits::FromMeters(5.0f), WorldUnits::FromMeters(3.0f), WorldUnits::FromMeters(5.0f) };
        float BlendDistance = WorldUnits::FromMeters(1.0f);
        float Intensity = 1.0f;
        uint32_t Resolution = 128;
        uint32_t Revision = 0; // not saved: Recapture bumps it

        ReflectionProbeSource Source = ReflectionProbeSource::CapturedScene;
        glm::vec3 CaptureOffset{ 0.0f }; // local coordinates, does not move the influence box
        std::string CubemapPath;         // relative to the project asset directory
        float CubemapRotation = 0.f;    // degrees around Y

        ReflectionProbeComponent() = default;
        ReflectionProbeComponent(const ReflectionProbeComponent&) = default;
    };

    // An irradiance volume (RS5a; Diffuse GI: Raster Probe Volume): probes on a grid over the entity's box (Extents: half size along its
    // axes, scaled with it), ProbeSpacing apart, each the scene around it rasterized and reduced to spherical harmonics, a few probes a
    // frame -- diffuse light from around without ray tracing (UE's volumetric lightmap, updated at runtime). Revision: Recapture.
    struct IrradianceVolumeComponent
    {
        glm::vec3 Extents{ WorldUnits::FromMeters(10.0f), WorldUnits::FromMeters(4.0f), WorldUnits::FromMeters(10.0f) };
        float ProbeSpacing = WorldUnits::FromMeters(2.0f);
        float Intensity = 1.0f;
        uint32_t Revision = 0; // not saved

        IrradianceVolumeComponent() = default;
        IrradianceVolumeComponent(const IrradianceVolumeComponent&) = default;
    };

    // Image-based environment lighting. The renderer will preprocess TexturePath into its
    // diffuse irradiance/specular IBL maps; this is deliberately separate from punctual
    // directional/point/spot lights.
    enum class EnvironmentSource : uint8_t
    {
        Texture = 0,   // an HDR panorama or DDS cubemap (TexturePath)
        ProceduralSky, // Earth's atmosphere lit by the scene's first directional light (the sun)
    };

    // The procedural sky's own sun while the scene has no Directional Light: ~36 degrees up and in front of the
    // default camera (-Z) so the glowing sun disc, Mie halo, and backlit cumulus silver lining are immediately visible.
    inline glm::vec3 DefaultSkySunDirection() { return glm::normalize(glm::vec3(-0.6388f, 0.7606f, 0.1162f)); }
    inline constexpr float DefaultSkySunIntensity = 16.0f;
    // Manual exposure (EV100) calibrated with ACES Filmic (ACES_Hill_ExposureBoost) to match UE 5.8's crisp midday contrast.
    inline constexpr float DefaultManualEV100 = 2.0f;
    // A light's rotation whose -Z (the way it shines) points down from that sun.
    inline glm::quat DefaultSkySunRotation() { return glm::quatLookAt(-DefaultSkySunDirection(), glm::vec3(0.0f, 1.0f, 0.0f)); }

    struct EnvironmentLightComponent
    {
        EnvironmentSource Source = EnvironmentSource::Texture;
        std::string TexturePath;
        glm::vec3 RadianceScale{ 1.0f, 1.0f, 1.0f };
        float Rotation = 0.0f; // radians around the world Y axis
        bool Enabled = true;

        // Procedural sky (Source == ProceduralSky); scales multiply Earth's atmosphere.
        float RayleighScale = 1.0f;
        float MieScale = 1.0f;
        float OzoneScale = 1.0f;
        float MieAnisotropy = 0.8f;
        glm::vec3 GroundAlbedo{ 0.34f, 0.42f, 0.54f };
        float AltitudeKm = 0.0f;
        float AerialPerspectiveScale = 1.0f; // haze on the scene: multiplies view distances (UE's "distance scale")
        // Volumetric clouds (procedural sky): a cumulus layer + high-altitude cirrus, raymarched into the sky.
        bool Clouds = true;
        float CloudCoverage = 0.42f;      // 0 = clear, 1 = overcast
        float CloudDensity = 1.0f;
        float CloudBottomKm = 1.5f;
        float CloudThicknessKm = 2.4f;
        float CloudScaleKm = 7.0f;        // larger = bigger clouds
        glm::vec2 CloudOffsetKm{ 0.0f, 0.0f }; // moves the clouds
        glm::vec2 CloudWind{ 18.0f, 6.0f };    // m/s along x and z: gentle UE5-style cloud drift

        // The sun (and moon) light the scene as seen through the air: yellow-white at noon, red at sunset, gone below the horizon.
        bool SunThroughAtmosphere = true;
        // Night (procedural sky): a moon lights the scene and the sky once the sun is down, and the stars come out.
        bool Moon = true;
        float MoonIntensity = 0.004f;           // a full moon's light, in the sun's units (sun 10 = daylight); the real moon is ~1/400000
                                                // of the sun: this is ~100x that so moonlit scenes read with auto exposure, yet stay a
                                                // night (lamps outshine it). Was 0.03: a grey day once auto exposure made it up.
        glm::vec3 MoonColor{ 0.75f, 0.85f, 1.0f };
        float MoonAngularDiameter = 0.53f;      // degrees (the real moon's)
        bool MoonOppositeSun = true;            // always opposite the sun: a full moon; else at MoonElevation / MoonAzimuth (degrees,
        float MoonElevation = 40.0f;            // azimuth from +Z towards +X), its phase from where the sun is
        float MoonAzimuth = 200.0f;
        bool Stars = true;
        float StarIntensity = 1.0f;

        // Exponential height fog (UE's Exponential Height Fog), with either source: thick low down and at the horizon.
        bool HeightFog = false;
        float FogDensity = 0.02f;         // extinction per km at FogHeight (UE5 Basic default: gentle distant haze, never dulls foreground)
        float FogHeightFalloff = 3.5f;    // per km: density halves every ln(2) / falloff km upwards (~200 m)
        float FogHeight = 0.0f;           // world units
        float FogStartDistance = 0.0f;    // world units
        float FogMaxOpacity = 0.75f;
        glm::vec3 FogColor{ 1.0f, 1.0f, 1.0f }; // tint of the environment's light (FogFromEnvironment) or the fog's radiance
        bool FogFromEnvironment = true;
        float FogSunScattering = 0.08f;   // glow towards the sun: the sun's illuminance times this
        float FogSunExponent = 8.0f;      // how tight that glow is

        EnvironmentLightComponent() = default;
        EnvironmentLightComponent(const EnvironmentLightComponent&) = default;
    };
    
    // Holds runtime animation state (tracks current time, playing animation, bone matrices)
    struct AnimatorComponent
    {
        Animator Animator;
        AssetHandle Animation = 0;
        AssetHandle Skeleton = 0;
        // Entity for every source glTF node, indexed by glTF node index. Stored as UUIDs, not entt
        // handles, so the mapping survives scene save/load and the Play-mode scene copy.
        //   Animation set -> the clip drives these node entities' transforms (glTF node animation).
        //   Skeleton set  -> this entity's skin reads its joints' world transforms from these
        //                    entities (glTF skinning: inverse(meshWorld) * jointWorld * inverseBind).
        // Empty means the legacy self-contained skeleton evaluation.
        std::vector<UUID> NodeEntities;
        bool Playing = true;

        // Drives the skeleton through a compiled NodeGraph (.nanimgraph) instead of Animator's single clip --
        // see docs/plans/Animation_Graph_Architecture_Plan_2026.md. A mode on this component rather than a separate
        // component type (matching UE5's AnimationSingleNode/AnimationBlueprint split on USkeletalMeshComponent):
        // it needs the exact same Skeleton/NodeEntities/Playing/SkinMatrices machinery Animator already has,
        // including the joint-entity-driven skinning path real imported skeletal meshes use, so duplicating all
        // of that into a second component both bloats the ECS and silently drops that path. 0 = single-clip mode.
        AssetHandle Graph = 0;
        AnimationGraphInstance GraphInstance; // runtime only: node playheads, parameter overrides, last evaluated pose

        // Graph mode: the root bone's horizontal movement moves this entity instead of the skeleton (walk / run clips that
        // move forward). RootBone empty = the skin's first joint.
        bool RootMotion = false;
        std::string RootBone;
        // Runtime only, set by scripts (Animator.SetIKTarget): IK targets by name in world space, read by the graph's Two Bone IK and
        // Look At nodes (converted to the skeleton's space each frame). Weight 0..1. They stay until cleared.
        struct IKTarget
        {
            glm::dvec3 Position{ 0.0 };
            float Weight = 1.0f;
        };
        std::unordered_map<std::string, IKTarget> IKTargets;
        // Runtime only: the notifies the last animation update crossed, handed to the scripts as OnAnimationEvent(name).
        std::vector<AnimationNotify> FiredNotifies;

        // Runtime only: skinning matrices rebuilt from the joint entities each frame.
        std::vector<glm::mat4> SkinMatrices;
        // Runtime only: final bone matrices for Graph mode's self-contained path (Skeleton set, NodeEntities
        // empty) -- Animator's own GetFinalBoneTransforms() serves the equivalent single-clip case.
        std::vector<glm::mat4> GraphFinalBoneTransforms;
        // Runtime only: Graph mode's self-contained path, every node's model-space matrix by node index (bone sockets read it).
        std::vector<glm::mat4> GraphGlobalMatrices;

        AnimatorComponent() = default;
        AnimatorComponent(const AnimatorComponent&) = default;
        AnimatorComponent(const Ref<AnimationSequence>& animation)
            : Animator(animation) {}
    };

    // A bone socket (UE's sockets, Unity's attaching to a bone): every frame this entity is placed on a bone of the nearest animator
    // above it -- a sword in a hand, a hat on a head -- with an offset in the bone's space. Works for every animator mode (single
    // clip, graph, a model's joint entities).
    // Or on a socket of the skeleton (Socket: a name from the skeleton asset's sockets, added in the Mesh window -- Unreal's skeleton
    // sockets): the socket's bone and offset, then Offset / RotationOffset / Scale in the socket's space. A Socket the skeleton does
    // not have leaves the entity where it is.
    struct BoneSocketComponent
    {
        std::string Socket;                      // a skeleton socket's name (empty: Bone)
        std::string Bone;                        // the skeleton node's name
        glm::vec3 Offset{ 0.0f };                // in the bone's (or socket's) space (world units)
        glm::vec3 RotationOffset{ 0.0f };        // radians
        glm::vec3 Scale{ 1.0f };

        // Runtime only: the node index the name was found at, for the skeleton it was looked up in; the socket as last looked up
        // (its bone and offset; SkeletonSocketsVersion() when it was).
        int32_t CachedIndex = -1;
        AssetHandle CachedSkeleton = 0;
        std::string CachedSocket;
        std::string SocketBone;
        glm::mat4 SocketOffset{ 1.0f };
        bool SocketFound = false;
        uint32_t CachedSocketsVersion = 0;
    };

    // Plays a sequencer timeline (Animation/Timeline.h) on this entity and the entities below it: its tracks name their targets
    // by path from here. Plays in Play and Simulate (PlayOnStart, or scripts: Play / Stop); the Timeline window previews it while
    // editing.
    struct TimelinePlayerComponent
    {
        AssetHandle Timeline = 0;
        bool PlayOnStart = true;
        float Speed = 1.0f;

        // Runtime only.
        float Time = 0.0f;
        bool Playing = false;
        std::vector<std::string> FiredEvents; // the event keys the last update passed, handed to the scripts as OnAnimationEvent(name)
        // The Audio tracks' playing sections (by track path and key).
        std::unordered_map<uint64_t, TimelineAudioVoice> AudioSections;

        TimelinePlayerComponent() = default;
        TimelinePlayerComponent(const TimelinePlayerComponent& other)
            : Timeline(other.Timeline), PlayOnStart(other.PlayOnStart), Speed(other.Speed) {} // (not the playing state)
        TimelinePlayerComponent& operator=(const TimelinePlayerComponent& other)
        {
            Timeline = other.Timeline; PlayOnStart = other.PlayOnStart; Speed = other.Speed;
            return *this;
        }
    };

    // A sound on an entity (docs/plans/Audio_Architecture_Plan_2026.md §4; Unity's AudioSource, Unreal's Audio Component): plays its Sound --
    // an Audio Clip, or an Audio Graph -- in Play and Simulate, from the start (Play On Start) or when a script calls Play, at the entity's
    // position, panned and attenuated around the listener (3D) or as it is (2D: music, UI). Distances are in meters, whatever the
    // world unit. An audio graph's parameters are its defaults unless overridden here (saved, like the Animator's) or set by scripts.
    struct AudioSourceComponent
    {
        AssetHandle Sound = 0; // an AudioClip or an AudioGraph
        float Volume = 1.0f;   // linear
        float Pitch = 1.0f;    // playback rate (an audio graph's Wave Players and oscillators follow it)
        bool Loop = false;     // (clips; a graph loops by itself)
        bool PlayOnStart = true;
        uint64_t Bus = NoxAudio::kAudioBusSFX; // the mixer bus it plays into, by id (AudioMixer.h)
        bool Spatial = true;
        AudioSpatialSettings Spatialization; // Min / Max Distance, attenuation curve, Doppler
        std::unordered_map<std::string, NodeGraphValue> GraphParameters; // overrides of the graph's defaults (saved)

        // Runtime only.
        NoxAudio::AudioVoiceHandle Voice = 0;
        bool PendingPlay = false; // asked to play while its sound was still loading: plays once it is in
        AudioVoiceEnvironment Environment; // where Audio Volumes put it now (blending toward where they want it)
        std::unordered_map<std::string, NodeGraphValue> RuntimeParameters; // what scripts set (over the overrides), for this Play session

        AudioSourceComponent() = default;
        AudioSourceComponent(const AudioSourceComponent& other)
            : Sound(other.Sound), Volume(other.Volume), Pitch(other.Pitch), Loop(other.Loop), PlayOnStart(other.PlayOnStart), Bus(other.Bus),
              Spatial(other.Spatial), Spatialization(other.Spatialization), GraphParameters(other.GraphParameters) {} // (not the playing voice)
        AudioSourceComponent& operator=(const AudioSourceComponent& other)
        {
            Sound = other.Sound; Volume = other.Volume; Pitch = other.Pitch; Loop = other.Loop; PlayOnStart = other.PlayOnStart; Bus = other.Bus;
            Spatial = other.Spatial; Spatialization = other.Spatialization; GraphParameters = other.GraphParameters;
            return *this;
        }
    };

    // A sound when the body hits something (Unreal's hit events driving an impact sound, Unity's OnCollisionEnter + PlayOneShot): on
    // an entity with a 3D rigid body, every contact it begins at Min Speed or faster plays Sound there, louder the harder the hit --
    // its volume follows the speed the two closed in at (sound pressure grows with the impact velocity), full at Max Speed. Resting
    // and rolling contacts are not new contacts and are silent. The sound's own Sound Settings (Max Count, Retrigger Time) keep a
    // pile-up from playing a hundred at once.
    struct ImpactSoundComponent
    {
        AssetHandle Sound = 0;     // an AudioClip or an AudioGraph
        float Volume = 1.0f;       // at Max Speed and above
        float MinSpeed = 0.5f;     // m/s: slower contacts are silent
        float MaxSpeed = 8.0f;     // m/s: full volume
        float PitchVariation = 0.05f; // +/- random pitch per hit (no two hits alike)
        float Cooldown = 0.08f;    // seconds: this body plays no new impact sooner (a bounce's several contacts are one hit)
        uint64_t Bus = NoxAudio::kAudioBusSFX;
        AudioSpatialSettings Spatialization; // Min / Max Distance, curve, occlusion...

        // Runtime only.
        double LastImpact = -1e9;  // scene time of its last impact sound

        ImpactSoundComponent() = default;
        ImpactSoundComponent(const ImpactSoundComponent& other)
            : Sound(other.Sound), Volume(other.Volume), MinSpeed(other.MinSpeed), MaxSpeed(other.MaxSpeed), PitchVariation(other.PitchVariation),
              Cooldown(other.Cooldown), Bus(other.Bus), Spatialization(other.Spatialization) {}
        ImpactSoundComponent& operator=(const ImpactSoundComponent& other)
        {
            Sound = other.Sound; Volume = other.Volume; MinSpeed = other.MinSpeed; MaxSpeed = other.MaxSpeed; PitchVariation = other.PitchVariation;
            Cooldown = other.Cooldown; Bus = other.Bus; Spatialization = other.Spatialization;
            return *this;
        }
    };

    // The ears (Unity's AudioListener): usually on the player's camera. Without one, the primary camera listens (Play) or the editor
    // camera (Simulate). With several, the first active one is used (split screen is later).
    struct AudioListenerComponent
    {
        bool Listening = true; // (a member: entt keeps no instances of empty types)
    };

    // A box where sound changes (docs/plans/Audio_Architecture_Plan_2026.md §4; Unreal's Audio Volume, Godot's Area3D reverb bus): 3D sounds
    // inside it send to its Reverb Bus, and between inside and outside sounds are turned down and muffled -- a room's walls. A sound
    // inside heard from outside gets the Interior volume and low pass; a sound outside heard from inside gets the Exterior ones.
    // Overlapping volumes: the highest Priority counts. The box is HalfExtents in the entity's space (it moves, turns and scales with
    // it). Changes blend in over Fade Time.
    struct AudioVolumeComponent
    {
        glm::vec3 HalfExtents{ WorldUnits::FromMeters(5.0f), WorldUnits::FromMeters(2.5f), WorldUnits::FromMeters(5.0f) };
        int32_t Priority = 0;
        uint64_t ReverbBus = NoxAudio::kAudioBusReverb; // the mixer bus 3D sounds inside send to (0: none)
        float ReverbSend = 0.5f;              // linear
        float InteriorVolume = 0.5f;          // linear
        float InteriorLowPass = 2000.0f;      // Hz (20000: none)
        float ExteriorVolume = 0.5f;
        float ExteriorLowPass = 2000.0f;
        float FadeTime = 0.5f;                // seconds
    };

    // Unreal's Post Process Volume: the post effects and outlines (PostProcessSettings) for the whole scene (Unbound) or while the camera
    // is inside the box (HalfExtents in the entity's space). Of the volumes that apply, the highest Priority comes last, over the others by its Blend Weight; none:
    // the editor's Renderer Settings. Saved with the scene, so they ship with the game (Scene::SubmitPostProcess each frame).
    struct PostProcessVolumeComponent
    {
        bool Enabled = true;
        bool Unbound = true;
        glm::vec3 HalfExtents{ WorldUnits::FromMeters(5.0f), WorldUnits::FromMeters(5.0f), WorldUnits::FromMeters(5.0f) };
        int32_t Priority = 0;
        float BlendWeight = 1.0f; // how much of it there is over the volumes with a lower priority (Unreal's Blend Weight)
        PostProcessSettings Settings;
    };

    // A box whose acoustics are baked (docs/plans/Audio_Architecture_Plan_2026.md §11 "A4c as built"; Steam Audio's Probe Batch, as its
    // Unity and Unreal plugins have it): sound probes over the floors inside it, the reverb heard at each (the Acoustic Reverb effect
    // applies the one where the listener is) and the paths between them (sounds with Pathing find their way around corners). The
    // Inspector's Bake writes BakedData (.nacoustics); the box is HalfExtents in the entity's space, and the bake keeps the box it
    // was made for -- moved, resized or the level changed, bake it again. Each volume's data comes and goes with its entity (its
    // level or world cell).
    struct AcousticProbeVolumeComponent
    {
        glm::vec3 HalfExtents{ WorldUnits::FromMeters(5.0f), WorldUnits::FromMeters(2.5f), WorldUnits::FromMeters(5.0f) };
        AcousticBakeSettings Settings;
        AssetHandle BakedData = 0; // AcousticData
    };

    // A particle emitter (docs/plans/Hybrid_Renderer_Plan_2026-10.md §6, V1 / V2): particles spawned around the entity and simulated on
    // the CPU (Scene/ParticleSystem.h: gravity, drag, spin), drawn as camera-facing quads -- a texture (a flipbook sheet of
    // columns x rows frames) or soft round dots -- added (fire, sparks) or alpha blended (smoke, dust), optionally lit by the
    // scene's lights and environment, faded where they meet geometry. Runs in Edit, Simulate and Play.
    // Lengths are in meters (scaled by the project's world unit), angles in degrees.
    enum class ParticleShape : uint8_t
    {
        Point,
        Sphere,      // inside a sphere of ShapeSize.x radius
        Box,         // inside a box of ShapeSize half extents
        Cone,        // from a disc of ShapeSize.x radius, directions within ConeAngle of the emitter's +Y
        MeshSurface  // GPU VFX (step V2): emit directly from the entity's static or animated skinned mesh vertices
    };

    enum class ParticleBlend : uint8_t
    {
        Additive, // light added (fire, sparks, magic): order-free
        Alpha     // covering (smoke, dust): sorted back to front
    };

    enum class ParticleRenderMode : uint8_t
    {
        Sprite = 0, // camera-facing billboard quads (Particles.slang)
        Mesh   = 1  // GPU-instanced 3D mesh particles (VfxMeshParticle.slang, step V3b)
    };

    // What an emitter is doing (runtime only, never saved).
    struct ParticleSimulation
    {
        struct Particle
        {
            glm::vec3 Position{ 0.0f }; // world units: world space, or the emitter's space (LocalSpace)
            float Age = 0.0f;
            glm::vec3 Velocity{ 0.0f }; // world units per second
            float Lifetime = 1.0f;
            float Rotation = 0.0f;      // radians
            float Spin = 0.0f;          // radians per second
            float SizeScale = 1.0f;     // random per particle (SizeRandom)
            float Variation = 0.0f;     // random per particle in [0, 1): the flipbook's start frame, the color pick
        };
        std::vector<Particle> Particles;
        float Time = 0.0f;              // into the current loop / the one shot
        float SpawnCarry = 0.0f;        // a fraction of a particle owed by the spawn rate
        uint32_t Random = 0x9E3779B9u;
        bool BurstDone = false;
        uint32_t PendingBurst = 0;      // Emit(count) from scripts, spawned on the next update
        // EmitAt from scripts: bursts at places of their own (world space, the emitter's +Y turned to Direction), so one emitter serves
        // every spark of its kind. Spawned on the next update.
        struct BurstAt
        {
            glm::dvec3 Position{ 0.0 };
            glm::vec3 Direction{ 0.0f, 1.0f, 0.0f };
            uint32_t Count = 0;
        };
        std::vector<BurstAt> PendingBurstsAt;
        uint32_t BurstEvents = 0;       // bursts spawned by the last Simulate (a loop's Burst, an Emit): the burst sound plays
        bool Started = false;
        // GPU Compute VFX (VFX_And_Volumes_Plan_2026-11.md step V1): per-frame spawn count computed by StepGpuTimeline.
        uint32_t PendingGpuSpawnCount = 0;
        bool GpuNeedsReset = true;
        // Large world coordinates (Niagara's LWC tile): world-space particles are relative to this point in float. It follows the
        // emitter (ParticleSystem::Simulate), so their precision is that of a position near the emitter wherever it is.
        glm::dvec3 Origin{ 0.0 };
    };

    // A key of a particle's color / size over its life (Time 0 at birth, 1 at death), linearly interpolated between keys.
    struct ParticleColorKey
    {
        float Time = 0.0f;
        glm::vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f }; // linear color and opacity
    };
    struct ParticleSizeKey
    {
        float Time = 0.0f;
        float Size = 0.2f; // meters
    };

    struct ParticleEmitterComponent
    {
        bool GpuSimulated = false;      // step V1: simulate up to 250k particles on the GPU via VfxSimulate.slang + DrawMeshTasksIndirect
        bool Emitting = true;           // spawning (particles already out live on either way)
        bool Looping = true;            // spawn on after Duration, a new burst each loop; else a one-shot of Duration seconds
        float Duration = 5.0f;          // seconds
        float SpawnRate = 30.0f;        // particles per second
        uint32_t Burst = 0;             // spawned at once when a loop starts
        uint32_t MaxParticles = 1000;

        ParticleShape Shape = ParticleShape::Point;
        glm::vec3 ShapeSize{ 0.25f, 0.25f, 0.25f };
        float ConeAngle = 25.0f;

        float LifetimeMin = 1.0f;       // seconds
        float LifetimeMax = 2.0f;
        glm::vec3 Velocity{ 0.0f, 1.0f, 0.0f };        // m/s in the emitter's space (a cone shoots along its directions at this length)
        glm::vec3 VelocityRandom{ 0.3f, 0.3f, 0.3f };  // +/- per axis
        float Gravity = 0.0f;           // multiples of Earth's (1 falls, -0.2 rises like hot smoke)
        float Drag = 0.0f;              // per second
        float SpinMin = 0.0f;           // degrees per second
        float SpinMax = 0.0f;

        float SizeStart = 0.2f;         // meters, over each particle's life
        float SizeEnd = 0.4f;
        float SizeRandom = 0.0f;        // 0..1: each particle's size varies by up to this fraction
        glm::vec4 ColorStart{ 1.0f, 1.0f, 1.0f, 1.0f }; // linear color and opacity over life
        glm::vec4 ColorEnd{ 1.0f, 1.0f, 1.0f, 0.0f };
        float Intensity = 1.0f;         // brightness multiplier (HDR: above 1 glows with bloom)
        // Curves over each particle's life: with two keys or more they replace Color Start / End and Size Start / End (sorted by
        // time when evaluated).
        std::vector<ParticleColorKey> ColorOverLife;
        std::vector<ParticleSizeKey> SizeOverLife;

        AssetHandle Texture = 0;        // none: soft round dots
        uint32_t FlipbookColumns = 1;
        uint32_t FlipbookRows = 1;
        float FlipbookFPS = 0.0f;       // 0: the sheet's frames spread over each particle's life; else each particle starts at a frame of its own
        bool FlipbookBlend = false;     // cross-fade from each frame to the next (Niagara's Sub UV Blending): smooth with few frames
        ParticleBlend Blend = ParticleBlend::Additive;
        bool Lit = false;               // shaded by the scene's lights (the sun's shadow too) and environment, else emissive
        bool SoftParticles = true;      // fade out where they meet geometry instead of cutting into it
        float SoftDistance = 0.3f;      // meters
        bool LocalSpace = false;        // particles move with the entity
        // A sound with every burst (Niagara's Play Audio on spawn burst): a loop's Burst and a script's Emit, at the emitter.
        AssetHandle BurstSound = 0;     // an AudioClip or an AudioGraph
        float BurstSoundVolume = 1.0f;

        // GPU VFX Module Stack (docs/plans/VFX_And_Volumes_Plan_2026-11.md step V2, active when GpuSimulated = true).
        bool CurlNoiseEnabled = false;
        float CurlNoiseStrength = 4.0f;      // m/s^2
        float CurlNoiseFrequency = 1.5f;     // cycles per meter
        float CurlNoiseScrollSpeed = 0.5f;   // cycles per second

        bool VortexEnabled = false;
        float VortexStrength = 8.0f;         // m/s^2 tangential swirl
        float VortexRadialPull = 2.0f;       // m/s^2 inward pull
        float VortexRadius = 4.0f;           // meters
        glm::vec3 VortexAxis{ 0.0f, 1.0f, 0.0f };

        bool AttractorEnabled = false;
        glm::vec3 AttractorOffset{ 0.0f, 2.0f, 0.0f }; // meters relative to emitter
        float AttractorStrength = 12.0f;     // m/s^2
        float AttractorRadius = 6.0f;        // meters
        float AttractorKillRadius = 0.0f;    // meters (0 = off)

        bool DepthCollisionEnabled = false;
        float CollisionRestitution = 0.55f;  // 0..1 bounciness
        float CollisionFriction = 0.25f;     // 0..1 tangential damping on bounce
        float CollisionThickness = 0.25f;    // meters behind surface that counts as a hit
        bool CollisionKillOnHit = false;

        float MeshSurfaceNormalSpeed = 0.5f; // m/s initial push along vertex normal when Shape == MeshSurface

        // GPU Mesh Particles (docs/plans/VFX_And_Volumes_Plan_2026-11.md step V3b, active when GpuSimulated = true).
        ParticleRenderMode RenderMode = ParticleRenderMode::Sprite;
        AssetHandle ParticleMesh = 0;        // optional Mesh asset (0: procedural 3D crystal shard)
        bool AlignToVelocity = false;        // orient along the flight direction (a sprite: its picture's up; no spin then)
        float VelocityStretch = 0.0f;        // aligned sprites get longer by this fraction per m/s (sparks, rain)

        ParticleSimulation Simulation;

        ParticleEmitterComponent() = default;
        ParticleEmitterComponent(const ParticleEmitterComponent&) = default;
    };

    // Runtime-only ring buffer for TrailRendererComponent (never saved).
    struct TrailSimulation
    {
        struct Node
        {
            glm::dvec3 Position{ 0.0 };
            float Age = 0.0f;
        };
        std::vector<Node> Nodes;
        float Time = 0.0f;
    };

    // Camera-facing Ribbon / Trail VFX (docs/plans/VFX_And_Volumes_Plan_2026-11.md step V3a): sword slashes, projectile trails, magic ribbons.
    struct TrailRendererComponent
    {
        bool Emitting = true;
        float Lifetime = 0.5f;          // seconds each trail point stays alive
        float MinVertexDistance = 0.05f;// meters before emitting a new ribbon node
        float WidthStart = 0.25f;       // meters at head
        float WidthEnd = 0.02f;         // meters at tail
        glm::vec4 ColorStart{ 0.3f, 0.75f, 1.0f, 1.0f };
        glm::vec4 ColorEnd{ 0.1f, 0.25f, 1.0f, 0.0f };
        float Intensity = 3.0f;         // HDR brightness multiplier
        ParticleBlend Blend = ParticleBlend::Additive;
        AssetHandle Texture = 0;        // 0: procedural glowing ribbon
        float TextureTileU = 1.0f;
        float TextureScrollU = 0.0f;
        bool SoftEdges = true;
        float SoftDistance = 0.2f;      // meters

        TrailSimulation Simulation;

        TrailRendererComponent() = default;
        TrailRendererComponent(const TrailRendererComponent&) = default;
    };

    // A -> B Lightning Bolt / Laser Beam VFX (docs/plans/VFX_And_Volumes_Plan_2026-11.md step V3a).
    struct BeamRendererComponent
    {
        bool Enabled = true;
        glm::vec3 TargetOffset{ 0.0f, 0.0f, 5.0f }; // meters relative to emitter (local or world)
        uint64_t TargetEntity = 0;                  // optional UUID of target entity (overrides TargetOffset when valid)
        bool LocalTarget = true;
        uint32_t Segments = 24;                     // 4..128 beam subdivisions
        float WidthStart = 0.12f;                   // meters
        float WidthEnd = 0.12f;                     // meters
        float NoiseAmplitude = 0.25f;               // meters of jagged lightning jitter (0 = straight laser)
        float NoiseFrequency = 2.0f;
        float NoiseSpeed = 12.0f;
        glm::vec4 ColorStart{ 0.45f, 0.85f, 1.0f, 1.0f };
        glm::vec4 ColorEnd{ 0.85f, 0.95f, 1.0f, 1.0f };
        float Intensity = 5.0f;                     // HDR brightness multiplier
        ParticleBlend Blend = ParticleBlend::Additive;
        AssetHandle Texture = 0;                    // 0: procedural electric core
        float TextureTileU = 1.0f;
        float TextureScrollU = -2.0f;
        float Time = 0.0f;                          // runtime animation clock

        BeamRendererComponent() = default;
        BeamRendererComponent(const BeamRendererComponent&) = default;
    };

    // Projected Decal VFX (docs/plans/VFX_And_Volumes_Plan_2026-11.md step V3a): ground runes, scorch marks, magic circles.
    // Projects along the entity's local -Y axis onto any solid surface inside its Size box.
    struct DecalComponent
    {
        bool Enabled = true;
        glm::vec3 Size{ 2.0f, 1.0f, 2.0f };         // meters (box full extents)
        glm::vec4 Color{ 1.0f, 0.55f, 0.15f, 1.0f };
        float EmissiveIntensity = 3.0f;             // HDR glow multiplier (0 = non-emissive)
        ParticleBlend Blend = ParticleBlend::Additive;
        AssetHandle Texture = 0;                    // 0: procedural glowing magic rune circle
        float NormalFade = 0.35f;                   // 0..1 angle threshold to prevent stretching on steep walls
        float EdgeFade = 0.15f;                     // 0..0.5 fade near box top/bottom

        DecalComponent() = default;
        DecalComponent(const DecalComponent&) = default;
    };

    enum class DistortionMode : uint8_t
    {
        ShockwaveRing = 0, // expanding radial shockwave ripple
        HeatHaze      = 1, // rising turbulent curl heat distortion
        PortalSwirl   = 2  // swirling lens vortex distortion
    };

    // Screen-Space Distortion VFX (docs/plans/VFX_And_Volumes_Plan_2026-11.md step V3b): shockwaves, heat haze, portal warping.
    struct DistortionComponent
    {
        bool Enabled = true;
        DistortionMode Mode = DistortionMode::ShockwaveRing;
        float Radius = 2.5f;              // meters
        float Strength = 0.04f;           // screen UV warp magnitude
        float RingWidth = 0.25f;          // 0.05..1.0 radial ring thickness (Shockwave)
        float Speed = 1.5f;               // animation rate
        float ChromaticAberration = 0.25f;// 0..1 RGB prism split
        glm::vec4 RimTint{ 0.4f, 0.8f, 1.0f, 0.35f };
        bool CameraFacing = true;         // true: billboarded; false: lies in entity XZ plane

        DistortionComponent() = default;
        DistortionComponent(const DistortionComponent&) = default;
    };

    // Heterogeneous Volume Renderer (docs/plans/VFX_And_Volumes_Plan_2026-11.md step N2):
    // Ray-marches cooked .nvdb / OpenVDB .vdb volumes (or a built-in procedural fire/smoke vortex when empty)
    // with Beer-Lambert transmittance, blackbody fire emission, Henyey-Greenstein scattering & Reverse-Z occlusion.
    struct VolumeComponent
    {
        bool Enabled = true;
        AssetHandle Volume = 0;               // AssetType::Volume (.nvdb or .vdb); 0: procedural fire/smoke vortex
        bool Playing = true;
        bool Looping = true;
        float PlaybackSpeed = 1.0f;
        float CurrentTime = 0.0f;             // runtime clock (seconds)

        float DensityScale = 4.0f;            // extinction multiplier
        glm::vec3 Albedo{ 0.82f, 0.84f, 0.88f }; // smoke scattering color
        float Anisotropy = 0.35f;             // Henyey-Greenstein g in [-0.9, 0.9]
        float EmissionScale = 8.0f;           // HDR blackbody fire/flame intensity
        float BlackbodyTemperature = 2600.0f; // Kelvin peak temperature
        float AmbientStrength = 0.35f;        // sky/IBL ambient inside smoke
        uint32_t StepCount = 64u;             // primary ray-march steps (16..192)
        uint32_t ShadowSteps = 8u;            // light-march self-shadowing steps (0..16)
        glm::vec3 BoundsScale{ 2.0f, 3.0f, 2.0f }; // meters (used as size for procedural fallback, or multiplier when Volume != 0)

        VolumeComponent() = default;
        VolumeComponent(const VolumeComponent&) = default;
    };

    enum class LocalFogShape : uint8_t
    {
        Box      = 0,
        Sphere   = 1,
        Cylinder = 2
    };

    // Local Volumetric Fog Volume (docs/plans/VFX_And_Volumes_Plan_2026-11.md step N3):
    // Injected directly into VolumetricFog.slang froxels (catches real sun shafts, point/spot lights & sky IBL)
    // for glowing magic mist, portal auras, and dungeon fog.
    struct LocalFogVolumeComponent
    {
        bool Enabled = true;
        LocalFogShape Shape = LocalFogShape::Sphere;
        glm::vec3 Extents{ 3.0f, 2.0f, 3.0f };     // meters (half-extents / radius)
        float Density = 0.25f;                      // extinction per meter
        glm::vec3 Albedo{ 0.75f, 0.85f, 1.0f };     // scattering tint
        glm::vec3 EmissiveColor{ 0.15f, 0.55f, 1.0f }; // self-lit magic mist / portal glow
        float EmissiveIntensity = 0.0f;             // HDR glow (0 = purely lit by scene lights)
        float EdgeFalloff = 0.45f;                  // 0..1 smooth edge feathering
        float NoiseStrength = 0.5f;                 // 0..1 animated 3D mist turbulence
        float NoiseScale = 0.5f;                    // cycles per meter
        float NoiseSpeed = 0.4f;                    // animation speed

        LocalFogVolumeComponent() = default;
        LocalFogVolumeComponent(const LocalFogVolumeComponent&) = default;
    };

    // Water (Water.slang): a body of water whose surface is at the entity's height -- light is absorbed and scattered on its way through
    // it, for the view from below, the view into it from above, and the sunlight on what lies in it. The surface itself is a mesh of the
    // scene's own (usually a see-through plane at the same height). A scene has one at a time: the one the camera is in or over, else the
    // nearest.
    struct WaterComponent
    {
        bool Enabled = true;
        glm::vec2 Size{ 0.0f, 0.0f };                 // metres in x and z around the entity; 0: without an end
        float Depth = 0.0f;                           // metres below the surface; 0: down without an end
        glm::vec3 Color{ 0.12f, 0.46f, 0.50f };       // what white light has become after Visibility metres
        float Visibility = 7.0f;                      // metres
        glm::vec3 ScatterColor{ 0.10f, 0.30f, 0.34f }; // the light the water itself sends back (its haze)
        float Caustics = 0.6f;                        // 0..: how strongly the waves bundle the sunlight on the bed

        WaterComponent() = default;
        WaterComponent(const WaterComponent&) = default;
    };

    // Voxel World (docs/plans/Voxel_Plan_2026-11.md, VX2): the scene's voxel world -- terrain generated in a region around the world origin and
    // a MagicaVoxel model stamped into it, drawn by the voxel passes into the same visibility buffer and G-buffer as meshes. Opt-in: a
    // scene without one records no voxel pass and allocates nothing. The world sits on the world's own grid (voxel 0 at the origin): the
    // entity's transform does not move it. One per scene for now (the first enabled one is drawn). Built on a worker thread when the
    // scene starts and whenever a field below changes (Voxel/VoxelSceneWorld.h).
    struct VoxelWorldComponent
    {
        bool Enabled = true;
        float VoxelSize = 0.1f;          // metres, 0.05 .. 1 (10 cm: tiny voxels; 0.5 - 1 m: block worlds)
        int32_t Seed = 1337;
        bool GenerateTerrain = true;     // the Generator's terrain; off: only the stamped model
        AssetHandle Generator = 0;       // a World Generator asset (.nvoxgen); 0: the default terrain (grass, dirt, stone, iron ore, caves)
        int32_t RegionRadius = 4;        // chunks (64 voxels each) around the origin in x and z: 2r x 2r columns
        AssetHandle StampModel = 0;      // a mesh imported from a .vox (its source file is stamped); 0: none
        glm::ivec3 StampPosition{ 0 };   // voxels: where the model's bottom centre goes
        bool StampOnTerrain = true;      // StampPosition.y counts from the terrain's surface
        std::string StampFootstepSurface; // the stamped model's voxels' footstep / impact surface (a Physical Surface name); empty: Default
        // An endless world (VX6): generated around the camera and the players as they move (RegionRadius unused), the far columns
        // unloaded; collision only within CollisionDistance of them.
        bool Endless = false;
        float ViewDistance = 128.0f;     // metres
        // Endless: beyond ViewDistance the land goes on up to here as coarser and coarser blocks made straight from the generator, without
        // voxels, collision or shadows (kilometres; 0: it ends at ViewDistance). The camera's Far Clip must reach as far.
        float FarLandDistance = 0.0f;    // metres
        float CollisionDistance = 16.0f; // metres
        // Multiplayer (VX5 part 3): what the server allows a client's brushes (0: no limit). Brushes the server's own scripts apply are
        // not limited.
        float NetEditReach = 8.0f;       // metres from one of the client's own entities to the brush's centre
        float NetMaxEditSize = 3.0f;     // metres: the brush's reach from its centre (radius or half size, noise included)
        float NetEditsPerSecond = 15.0f; // sustained (twice that in a burst)
        // The secret layer (ores; §3b): clients generate the public layer only, the server reveals a secret voxel once it is exposed --
        // by a dig, or within NetRevealDistance of a player's own entity. Off: every machine generates everything (a friends' server).
        bool HideUndergroundContent = true;
        float NetRevealDistance = 32.0f; // metres
        // Block textures: per material (by name), textures on the voxels' top, side and bottom faces instead of the base colour; saved as
        // "VoxelBlockTextures".
        std::vector<Voxel::VoxelBlockTexture> BlockTextures;
        // Corner ambient occlusion (the block look): a face darkens towards its edges and corners where solid voxels stand next to it, in
        // the ambient and indirect light. 0: none; 1: a corner between two solid neighbours black.
        float CornerOcclusion = 0.5f;
        // SSAO / GTAO on the voxels on top of it: darker gaps, but it only sees the screen, so it shifts on the blocks as the camera moves.
        bool ScreenSpaceOcclusion = false;
        // Deeper shade in gaps and between plants: short rays through the voxels from every block corner. It stays on the blocks.
        float TracedOcclusion = 0.0f;
        float OcclusionDistance = 0.8f;
        // Falling pieces (VX8): in Play, a dig takes out what it leaves unconnected to the ground (up to MaxPieceVoxels voxels; a larger
        // group counts as attached) and drops it as a physics body that lasts PieceLifetime seconds (0: until Play stops).
        bool FallingPieces = true;
        int32_t MaxPieceVoxels = 20000;
        float MaxPieceReach = 6.4f; // metres: a group that reaches farther from the dig counts as attached too
        float PieceLifetime = 30.0f;
        // A piece that has rested (its body asleep) PieceSettleSeconds on the world's voxels turns back into world voxels where it lies
        // (2026-12-10; the server decides in multiplayer). Off: pieces stay bodies until PieceLifetime.
        bool PiecesSettle = true;
        float PieceSettleSeconds = 2.0f;
        // The edits made in the editor (VX5 part 2: the Voxel Brush tool), saved with the scene ("VoxelWorldEdits"), replayed when the
        // world is built. Immutable: each edit makes a new one (null: none).
        std::shared_ptr<const Voxel::VoxelEdits> Edits;

        VoxelWorldComponent() = default;
        VoxelWorldComponent(const VoxelWorldComponent&) = default;
    };

    // A falling piece of a voxel world (VX8; made in Play by Scene::SpawnVoxelPieces, never saved): its voxels merged into boxes -- its
    // exact shape as the body's collider (a compound of boxes) -- and its mesh (DynamicMeshes) and lifetime.
    struct VoxelPieceComponent
    {
        struct Box
        {
            glm::vec3 Center{ 0.0f };      // world units, in the entity's space
            glm::vec3 HalfExtents{ 0.0f };
            bool Leaves = false;           // (give way to other plants' trunks)
        };
        std::vector<Box> Boxes;
        float Friction = 0.7f;
        AssetHandle Mesh = 0;  // the DynamicMeshes mesh, destroyed with the entity
        float Age = 0.0f;      // seconds
        float Lifetime = 30.0f; // 0: until Play stops
        uint32_t Voxels = 0;
        // Its voxels (VX8 part 2: brushes dig it, rays hit it), in local voxel coordinates from 0; Center: the local point the entity's
        // origin is (voxel units) -- a local point p is (p - Center) x voxel size in the entity's space.
        std::shared_ptr<Voxel::VoxelWorld> Grid;
        glm::dvec3 Center{ 0.0 };
        // Multiplayer (2026-12-10: the server's pieces are replicated -- every machine sees them fall alike). Key: Voxel::PieceKey of
        // the voxels it fell as (0: a part split off); ContentVersion: raised whenever its voxels change (the server sends them again);
        // Predicted: a client's own copy, shown until the server's piece with the same Key arrives (or gone after a few seconds).
        uint64_t Key = 0;
        uint32_t ContentVersion = 0;
        bool Predicted = false;
        float RestSeconds = 0.0f; // how long its body has been asleep (settling)
    };

    // Runtime state for a VfxComponent instance (not serialized).
    struct VfxRuntimeState
    {
        float Time = 0.0f;
        bool NeedsRestart = false;
        std::vector<ParticleSimulation> ParticleSims;
        std::vector<TrailSimulation> TrailSims;
        std::vector<float> LayerTimes;
        std::unordered_map<std::string, float> FloatParams;
        std::unordered_map<std::string, glm::vec3> Vec3Params;
        std::unordered_map<std::string, glm::vec4> ColorParams;
    };

    // Unified Multi-Layer VFX Component (.nvfx, docs/plans/VFX_And_Volumes_Plan_2026-11.md step V4).
    // Plays a reusable VfxAsset containing any combination of GPU particles, ribbons/trails,
    // lightning beams, projected decals, screen-space distortion, heterogeneous volumes,
    // local volumetric fog, and dynamic point lights.
    struct VfxComponent
    {
        AssetHandle Vfx = 0;
        bool Playing = true;
        bool Looping = true;
        float PlaybackSpeed = 1.0f;
        float Scale = 1.0f;
        glm::vec4 ColorTint{ 1.0f, 1.0f, 1.0f, 1.0f };
        VfxRuntimeState Runtime;

        VfxComponent() = default;
        VfxComponent(const VfxComponent&) = default;
    };

    // Where a UIDocumentComponent renders: Screen-Space (HUD / menus over the viewport) or World-Space (3D diegetic quad in the scene).
    enum class UIRenderSpace : uint8_t
    {
        ScreenSpace = 0,
        WorldSpace  = 1
    };

    // Attaches a NoxUI declarative screen (.nui / cooked .nuib v2) to an entity.
    // Supports Screen-Space HUD/menus (SortOrder, auto-scaling, isolated from Editor chrome) and
    // World-Space 3D diegetic UI (rendered to an offscreen GPU texture on a 3D quad with raycast pointer interaction).
    struct UIDocumentComponent
    {
        AssetHandle Document = 0;
        UIRenderSpace RenderSpace = UIRenderSpace::ScreenSpace;
        int32_t SortOrder = 0;
        bool Visible = true;
        bool Interactable = true;
        bool PlayOnStart = true;
        bool AutoScale = true;
        glm::vec2 ReferenceResolution{ 1920.0f, 1080.0f };
        bool WholeNumberScale = false;                // Auto Scale only by 1, 2, 3 ... (pixel-art UI: every texel the same size)
        glm::vec2 WorldSize{ 2.0f, 1.125f };          // Meters (WorldSpace only)
        glm::ivec2 WorldPixelSize{ 1024, 576 };       // Offscreen render resolution (WorldSpace only)
        bool DoubleSided = true;                      // WorldSpace only
        float EmissiveIntensity = 1.0f;               // WorldSpace brightness multiplier
        // Screen Effect (ScreenSpace only; UIScreenEffect.h says what each does): all zero, the document is drawn straight over the game.
        float Curvature = 0.0f;
        float Glow = 0.0f;
        float ColorSplit = 0.0f;
        float Tear = 0.0f;
        float Scanlines = 0.0f;
        float Shade = 0.0f;

        UIDocumentComponent() = default;
        UIDocumentComponent(const UIDocumentComponent&) = default;
    };

    struct SpriteRendererComponent
    {
        glm::vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f };
        /*std::string TextureName;*/
        //Ref<Texture2D> Texture;
        AssetHandle Texture = 0;
        float TilingFactor = 1.0f;

        // 0: the picture fills a 1 x 1 quad the transform scales (scenes from before 2026-12). Else its pixels / PixelsPerUnit are its
        // size in world units, whatever the frame's shape.
        float PixelsPerUnit = 0.0f;
        // Which part of the texture: the whole, or RegionRect (x, y from the top left, width, height in pixels), cut into HFrames x
        // VFrames pictures, Frame of them shown (row by row).
        bool RegionEnabled = false;
        glm::vec4 RegionRect{ 0.0f };
        int32_t HFrames = 1;
        int32_t VFrames = 1;
        int32_t Frame = 0;
        bool FlipH = false;
        bool FlipV = false;
        glm::vec2 Pivot{ 0.5f, 0.5f }; // the point of the picture at the entity's position: 0,0 bottom left .. 1,1 top right
        SpriteDrawMode DrawMode = SpriteDrawMode::Simple;
        glm::vec2 DrawSize{ 0.0f };    // Sliced / Tiled: the size drawn, in world units
        glm::vec4 SliceBorder{ 0.0f }; // Sliced: left, top, right, bottom in pixels
        SpriteFilter Filter = SpriteFilter::ProjectDefault;
        SpriteBlend Blend = SpriteBlend::Alpha;
        bool Unlit = false;            // not touched by 2D lights
        // Drawing order: the sorting layer (-16..15), then the order in it, then (YSort) the lower on the screen in front.
        int32_t SortingLayer = 0;
        int32_t OrderInLayer = 0;
        bool YSort = false;
        float YSortOffset = 0.0f;      // world units: where its feet are, from the entity's position
        // Flashes the picture towards a colour (hits); 0: not at all.
        glm::vec4 FlashColor{ 1.0f, 1.0f, 1.0f, 0.0f };

        // Runtime (Scene::UpdateSprites2D), not saved: what the Animated Sprite of the entity shows now, drawn instead of Texture and its
        // region / frame. Apart from them, so an animation never changes what the scene file says.
        bool Animated = false;
        AssetHandle AnimatedTexture = 0;   // 0 while Animated: still loading, nothing is drawn
        glm::vec4 AnimatedRegion{ 0.0f };  // x, y from the top left, width, height in pixels

        SpriteRendererComponent() = default;
        SpriteRendererComponent(const SpriteRendererComponent&) = default;
        SpriteRendererComponent(const glm::vec4& color) : Color(color) {}
    };
    
    struct CircleRendererComponent
    {
        glm::vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f };
        float Thickness = 0.5f;
        float Fade = 0.005f;
        bool Unlit = false; // not touched by 2D lights
        // Drawing order among the sprites (SpriteRendererComponent).
        int32_t SortingLayer = 0;
        int32_t OrderInLayer = 0;

        CircleRendererComponent() = default;
        CircleRendererComponent(const CircleRendererComponent&) = default;
    };
    
    struct CameraComponent
    {
        SceneCamera Camera;
        bool Primary = true; // todo think about moving to scene
        bool FixedAspectRatio = false;
        bool AutoExposure = false;
        // Without auto exposure: the exposure as EV100 (Unreal's Manual metering: 1 / (1.2 x 2^EV100)). 2 suits the default sun
        // (Nox's light units: the procedural sky's sun is 10); a moonlit night is about -6.
        float ManualEV100 = DefaultManualEV100;
        float ExposureCompensation = 0.0f;
        float AutoExposureMinEV = -16.0f;
        float AutoExposureMaxEV = 16.0f;
        // For the meshes marked First Person, while the game runs: their own vertical field of view in degrees (0: the camera's) and how
        // near they are pulled to the camera (1: where they are; smaller: they look the same and do not reach into walls).
        float FirstPersonFOV = 0.0f;
        float FirstPersonScale = 1.0f;

        CameraComponent() = default;
        CameraComponent(const CameraComponent&) = default;
    };
    
    struct ScriptComponent
    {
        struct EntityReference
        {
            UUID Entity = 0;
            UUID ModelInstance = 0;
            uint32_t ModelNodeIndex = 0;

            bool IsModelNode() const { return ModelInstance != 0; }
        };

        struct EventBinding
        {
            UUID TargetEntity = 0;
            std::string TargetClass;
            std::string TargetMethod;
        };

        std::vector<std::string> ClassNames;
        std::unordered_map<std::string, std::unordered_map<std::string, EntityReference>> EntityReferences;
        std::unordered_map<std::string, std::unordered_map<std::string, ScriptValue>> FieldOverrides;
        // className -> eventName -> list of target (entity, class, method) bindings wired in the Inspector.
        std::unordered_map<std::string, std::unordered_map<std::string, std::vector<EventBinding>>> EventBindings;
        
        ScriptComponent() = default;
        ScriptComponent(const ScriptComponent&) = default;
    };
    
    /*// Forward declaration
    class ScriptableEntity;
    struct NativeScriptComponent
    {
        ScriptableEntity* Instance = nullptr;
        
        ScriptableEntity*(*InstantiateScript)();
        void(*DestroyScript)(NativeScriptComponent*);

        template<typename T>
        void Bind()
        {
            InstantiateScript = []() { return static_cast<ScriptableEntity*>(new T()); };
            DestroyScript = [](NativeScriptComponent* nsc) { delete nsc->Instance; nsc->Instance = nullptr; };
        }
    };*/
    
    // Physics

    struct RigidBody2DComponent
    {
        enum class BodyType { Static = 0, Dynamic, Kinematic };
        BodyType Type = BodyType::Static;
        bool FixedRotation = false;
        float GravityScale = 1.0f;
        float LinearDamping = 0.0f;
        float AngularDamping = 0.0f;
        bool AllowSleeping = true;
        bool Continuous = false;             // a bullet: never passes through thin moving bodies
        uint32_t Layer = 1;                  // collision layers it is in (bits)
        uint32_t Mask = 0xFFFFFFFFu;         // layers it collides with

        // Storage for runtime
        b2BodyId RuntimeBody = b2_nullBodyId;

        RigidBody2DComponent() = default;
        RigidBody2DComponent(const RigidBody2DComponent&) = default;
    };

    struct BoxCollider2DComponent
    {
        glm::vec2 Offset = { 0.0f, 0.0f };
        glm::vec2 Size{ WorldUnits::FromMeters(0.5f), WorldUnits::FromMeters(0.5f) }; // half size (world units): a 1 x 1 m sprite
        
        // The surface material (Box2D's b2SurfaceMaterial; Inspector presets: Default, Ice, Rubber, Wood, Metal, Bouncy, Conveyor).
        float Density = 1.0f;              // kg per square meter
        float Friction = 0.5f;             // Coulomb friction, usually 0..1
        float Restitution = 0.0f;          // bounce, 0..1
        float RestitutionThreshold = 0.5f; // m/s: slower impacts do not bounce (one value for the world: the smallest collider's)
        float RollingResistance = 0.0f;    // slows rolling circles, 0..1
        float TangentSpeed = 0.0f;         // m/s along the surface: a conveyor belt
        
        // Storage for runtime
        void* RuntimeFixture = nullptr;

        bool IsSensor = false;               // no contact, only OnTriggerEnter2D / Exit
        bool OneWay = false;                 // solid from above (local +Y) only: a platform to jump up through

        BoxCollider2DComponent() = default;
        BoxCollider2DComponent(const BoxCollider2DComponent&) = default;
    };

    struct CircleCollider2DComponent
    {
        glm::vec2 Offset = { 0.0f, 0.0f };
        float Radius = WorldUnits::FromMeters(0.5f); // world units: a 1 m circle
        
        // The surface material (Box2D's b2SurfaceMaterial; Inspector presets: Default, Ice, Rubber, Wood, Metal, Bouncy, Conveyor).
        float Density = 1.0f;              // kg per square meter
        float Friction = 0.5f;             // Coulomb friction, usually 0..1
        float Restitution = 0.0f;          // bounce, 0..1
        float RestitutionThreshold = 0.5f; // m/s: slower impacts do not bounce (one value for the world: the smallest collider's)
        float RollingResistance = 0.0f;    // slows rolling circles, 0..1
        float TangentSpeed = 0.0f;         // m/s along the surface: a conveyor belt
        
        // Storage for runtime
        void* RuntimeFixture = nullptr;

        bool IsSensor = false;               // no contact, only OnTriggerEnter2D / Exit

        CircleCollider2DComponent() = default;
        CircleCollider2DComponent(const CircleCollider2DComponent&) = default;
    };

    // 3D Physics

    struct RigidBody3DComponent
    {
        enum class BodyType { Static = 0, Dynamic, Kinematic };
        // The physical surface of the whole body, over its materials' (Unreal's Phys Material Override): a name from the project's
        // Physical Surfaces; empty = from the material hit.
        std::string PhysicalSurface;
        enum class MotionQuality { Discrete = 0, LinearCast };

        BodyType Type = BodyType::Dynamic;
        MotionQuality Quality = MotionQuality::Discrete;

        float Mass = 1.0f;
        float LinearDamping = 0.05f;
        float AngularDamping = 0.05f;
        float GravityFactor = 1.0f;

        bool AllowSleeping = true;
        bool IsSensor = false;
        uint16_t Layer = 1; // Default to MOVING

        // Storage for runtime (invalid in editor mode)
        uint32_t RuntimeBodyID = 0xFFFFFFFF; // JPH::BodyID::cInvalidBodyID

        RigidBody3DComponent() = default;
        RigidBody3DComponent(const RigidBody3DComponent&) = default;
    };

    struct BoxCollider3DComponent
    {
        // World units, like every length (WorldUnits: cm in a cm project); the defaults fit the 1 m shapes. Added in the editor to an
        // entity with a mesh, it is fitted to the mesh (Unity's collider fit; Inspector > Fit to Mesh).
        glm::vec3 HalfExtents{ WorldUnits::FromMeters(0.5f), WorldUnits::FromMeters(0.5f), WorldUnits::FromMeters(0.5f) };
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };

        float Friction = 0.5f;
        float Restitution = 0.0f;

        BoxCollider3DComponent() = default;
        BoxCollider3DComponent(const BoxCollider3DComponent&) = default;
    };

    struct SphereCollider3DComponent
    {
        float Radius = WorldUnits::FromMeters(0.5f); // world units: the 1 m Sphere shape
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };

        float Friction = 0.5f;
        float Restitution = 0.0f;
        // Slows a rolling body down until it stops (torque = coefficient x radius x its weight on what it rolls on), as Box2D's
        // rolling resistance does in 2D. ~0.01 a hard floor, ~0.05 grass or carpet, 0 rolls on for minutes (damping alone).
        float RollingResistance = 0.05f;

        SphereCollider3DComponent() = default;
        SphereCollider3DComponent(const SphereCollider3DComponent&) = default;
    };

    struct CapsuleCollider3DComponent
    {
        float HalfHeight = WorldUnits::FromMeters(0.5f); // the straight part's (world units): the 2 m Capsule shape
        float Radius = WorldUnits::FromMeters(0.5f);
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };

        float Friction = 0.5f;
        float Restitution = 0.0f;
        float RollingResistance = 0.05f; // as SphereCollider3DComponent's (rolling on its side)
        // 0: Radius (a straight capsule). Otherwise the bottom cap's radius and Radius the top's (Jolt TaperedCapsuleShape).
        float BottomRadius = 0.0f;

        CapsuleCollider3DComponent() = default;
        CapsuleCollider3DComponent(const CapsuleCollider3DComponent&) = default;
    };

    // A cylinder along the entity's Y (Jolt CylinderShape); with BottomRadius a cone or a frustum (Jolt TaperedCylinderShape).
    struct CylinderCollider3DComponent
    {
        float HalfHeight = WorldUnits::FromMeters(0.5f); // world units: the 1 m Cylinder shape
        float Radius = WorldUnits::FromMeters(0.5f);     // the top's, and the bottom's when BottomRadius is 0
        float BottomRadius = 0.0f; // 0: Radius (a straight cylinder)
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };

        float Friction = 0.5f;
        float Restitution = 0.0f;

        CylinderCollider3DComponent() = default;
        CylinderCollider3DComponent(const CylinderCollider3DComponent&) = default;
    };

    // A plane through the entity with the entity's +Y as its normal (Jolt PlaneShape: everything below it is solid, Godot's
    // WorldBoundaryShape) -- a ground that never ends; with a HalfSize, a flat slab of that size instead. Static and kinematic bodies.
    struct PlaneCollider3DComponent
    {
        glm::vec2 HalfSize = { 0.0f, 0.0f }; // along X and Z; 0: unbounded
        glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };

        float Friction = 0.5f;
        float Restitution = 0.0f;

        PlaneCollider3DComponent() = default;
        PlaneCollider3DComponent(const PlaneCollider3DComponent&) = default;
    };

    // A mesh asset's triangles as the collider (Unreal's complex collision, Godot's trimesh shape), or with Convex their convex hull
    // (Unreal's simple collision from a hull). Triangles collide on static and kinematic bodies only: a dynamic body takes the hull
    // (Jolt gives a triangle soup no mass). The original triangles of the cooked mesh, in the entity's space, scaled with it.
    struct MeshCollider3DComponent
    {
        AssetHandle Mesh = 0;
        uint32_t SubmeshIndex = 0;
        uint32_t SubmeshCount = UINT32_MAX; // UINT32_MAX: every submesh from SubmeshIndex on
        bool Convex = false;

        float Friction = 0.5f;
        float Restitution = 0.0f;

        MeshCollider3DComponent() = default;
        MeshCollider3DComponent(const MeshCollider3DComponent&) = default;
    };

    // A joint between two bodies (Unreal's physics constraint, Godot's Generic6DOFJoint, glTF KHR_physics_rigid_bodies joints; Jolt
    // SixDOFConstraint): the nearest body at or above this entity and the nearest one at or above ConnectedEntity (none: the world).
    // The joint's frame is this entity's transform on one side and ConnectedEntity's on the other, as they stand when the simulation
    // starts. Per axis of that frame (translation X, Y, Z, then rotation X, Y, Z) the relative motion is free, locked, or limited,
    // and a drive can push it towards a position or velocity.
    struct PhysicsJoint3DComponent
    {
        enum class Motion : uint8_t { Free = 0, Locked, Limited };
        struct Drive
        {
            bool Enabled = false;
            float PositionTarget = 0.0f; // world units / radians
            float VelocityTarget = 0.0f; // world units / radians per second
            float Stiffness = 0.0f;      // N/m, N*m/rad: 0 drives the velocity only
            float Damping = 0.0f;
            float MaxForce = 0.0f;       // N or N*m; 0: unlimited
        };

        UUID ConnectedEntity = 0;
        bool EnableCollision = false; // the two bodies still collide with each other
        std::array<Motion, 6> Axes = { Motion::Free, Motion::Free, Motion::Free, Motion::Free, Motion::Free, Motion::Free };
        std::array<float, 6> Min = {}; // Limited: world units for translation, radians for rotation
        std::array<float, 6> Max = {};
        std::array<float, 3> LimitStiffness = {}; // translation limits: 0 hard, else a spring (N/m) past the limit
        std::array<float, 3> LimitDamping = {};
        std::array<Drive, 6> Drives = {};

        PhysicsJoint3DComponent() = default;
        PhysicsJoint3DComponent(const PhysicsJoint3DComponent&) = default;
    };

    // Which bodies a body collides with, by named systems (glTF KHR_physics_rigid_bodies collision filters, Unreal's object channels
    // by name): it is in Systems; it collides only with bodies in CollideWith (when given), and not with bodies all of whose systems
    // are in NotCollideWith. Both sides must agree. On the body's entity, or on one of its colliders.
    struct CollisionFilter3DComponent
    {
        std::vector<std::string> Systems;
        std::vector<std::string> CollideWith;
        std::vector<std::string> NotCollideWith;

        CollisionFilter3DComponent() = default;
        CollisionFilter3DComponent(const CollisionFilter3DComponent&) = default;
    };

    // A kinematic capsule character (Jolt CharacterVirtual): slides along walls, climbs steps and slopes, sticks to
    // the floor, rides moving platforms. It owns the entity translation (entity origin = feet); rotation is left to
    // scripts. Scripts drive it through the input fields, the physics step fills the runtime state.
    struct CharacterController3DComponent
    {
        // Defaults follow Unreal's third-person character (its centimeters as meters): capsule 34 cm x 176 cm, 45 cm steps,
        // 44.8 degree slopes, gravity x1.75, air control 0.35, 20.5 m/s^2 acceleration (2048 cm/s^2) and 20 m/s^2 braking.
        // Lengths go through WorldUnits so this stays the same real-world size whatever the project's world unit is (docs/plans/Units_And_World_Tools_Plan_2026.md, U6).
        float Radius = WorldUnits::FromMeters(0.34f);
        float Height = WorldUnits::FromMeters(1.08f); // length of the straight part between the two caps; total height = Height + 2 * Radius
        float StepHeight = WorldUnits::FromMeters(0.45f);
        float MaxSlopeDegrees = 44.8f;
        float GravityScale = 1.75f;
        float AirControl = 0.35f;          // fraction of the ground acceleration available in the air
        float MaxAcceleration = WorldUnits::FromMeters(20.48f); // m/s^2 towards the wanted horizontal velocity: movement ramps up instead of snapping
        float BrakingDeceleration = WorldUnits::FromMeters(20.0f); // m/s^2 when no movement is wanted

        // Input, set by scripts each frame
        glm::vec3 MoveVelocity = { 0.0f, 0.0f, 0.0f }; // desired horizontal world velocity (world units per second)
        float JumpSpeed = 0.0f;                        // upward speed to apply on the next fixed step, then cleared
        // Written by the entity's animator: the root motion of what it plays, as a world velocity. Moves the character on top
        // of MoveVelocity, horizontally (gravity and the floor keep the height), through the same collision as any movement.
        glm::vec3 RootMotionVelocity = { 0.0f, 0.0f, 0.0f };

        // Runtime state, written by the physics step
        bool IsGrounded = false;
        glm::vec3 Velocity = { 0.0f, 0.0f, 0.0f }; // its own movement relative to the ground it stands on (a platform's not in it); world units/s

        CharacterController3DComponent() = default;
        CharacterController3DComponent(const CharacterController3DComponent&) = default;
    };

    struct TextComponent
    {
        // Which part of each line, and of the whole text, is at the entity's position (Baseline: the first line's).
        enum class HAlign : uint8_t { Left = 0, Center, Right };
        enum class VAlign : uint8_t { Baseline = 0, Top, Middle, Bottom };

        std::string TextString;
        AssetHandle Font = 0; // a Font asset (.ttf / .otf); 0 = the default font, which also stands in until it has loaded
        glm::vec4 Color{ 1.0f };
        float Kerning = 0.0f;
        float LineSpacing = 0.0f;
        // An outline around the glyphs (thickness 0..1 of the font's distance range; 0 = none) and a rectangle behind the text
        // (alpha 0 = none), its margin in em.
        glm::vec4 OutlineColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        float OutlineThickness = 0.0f;
        glm::vec4 BackgroundColor{ 0.0f };
        float BackgroundPadding = 0.1f;
        HAlign HorizontalAlign = HAlign::Left;
        VAlign VerticalAlign = VAlign::Baseline;
        float Size = 1.0f;      // world units a line is high, times the transform's scale
        float WrapWidth = 0.0f; // world units, 0: no wrapping
        SpriteFilter Filter = SpriteFilter::ProjectDefault; // Nearest: hard glyph edges (pixel fonts)
        bool Unlit = false;     // not touched by 2D lights
        // Drawing order among the sprites (SpriteRendererComponent).
        int32_t SortingLayer = 0;
        int32_t OrderInLayer = 0;
    };
    
    // The level (a scene asset) a streamed-in entity belongs to (Scene::LoadLevel): what Scene::UnloadLevel removes. Runtime only:
    // never saved, never copied.
    struct LevelComponent
    {
        AssetHandle Level = 0;
    };

    // A Level Streaming Volume (Unreal's): while a streaming source -- the primary camera in Play, the editor camera in Simulate, and
    // every enabled WorldStreamingSourceComponent whose target is Activated -- is inside this box, its levels (scene assets) are loaded into the running scene (Scene::LoadLevel); once it has been outside
    // every volume naming a level for UnloadDelay seconds, that level is unloaded. The box is HalfExtents in the entity's space,
    // scaled by its transform (as BoxCollider3DComponent). A level a volume names is left to its volumes.
    struct LevelStreamingVolumeComponent
    {
        std::vector<AssetHandle> Levels;
        glm::vec3 HalfExtents{ WorldUnits::FromMeters(0.5f), WorldUnits::FromMeters(0.5f), WorldUnits::FromMeters(0.5f) };
        float UnloadDelay = 2.0f; // seconds outside before unloading: walking along the edge does not load and unload every frame
    };

    // How a root entity is kept in a world-partitioned scene (WorldPartition.h). Without it the engine decides (Auto): an entity tree
    // with something in the world (a mesh, a local light, a body ...) goes into a grid cell and streams with it; sky, sun, cameras,
    // the player and logic stay in the scene file, always loaded. Only a root's choice counts: children go with their root.
    struct WorldPartitionComponent
    {
        enum class LoadingMode : uint8_t
        {
            Auto,
            Spatial,      // in a cell, streamed by distance (Unreal's "Is Spatially Loaded")
            AlwaysLoaded  // in the scene file
        };
        LoadingMode Mode = LoadingMode::AlwaysLoaded;
    };

    // A streaming source besides the camera (Unreal's World Partition Streaming Source component): while Enabled, the world's cells
    // within the loading range of this entity are loaded in Play and Simulate (a vehicle, a remote player, a cutscene target).
    struct WorldStreamingSourceComponent
    {
        // Unreal's EStreamingSourceTargetState (§5.13.3). Activated: the cells in its range are in the world (drawn, simulated).
        // Loaded: only loaded -- built and their assets streamed in, not in the world, ready to activate without a hitch (ahead of
        // a fast vehicle, at a teleport target).
        enum class TargetState : uint8_t { Activated = 0, Loaded };
        bool Enabled = true;
        TargetState Target = TargetState::Activated;
        float LoadingRangeScale = 1.0f; // times the grid's loading range (Unreal's FStreamingSourceShape::LoadingRangeScale)
    };

    // Replication (docs/plans/Networking_Plan_2026-11.md, NET2; Unreal's bReplicates): the entity exists on the server and on its clients,
    // and the server's copy is the authority. The server sends its transform and its scripts' [Replicated] fields in snapshots; on a
    // client it is a proxy -- its physics body follows the replicated transform (kinematic) and a character controller is not
    // simulated there. Level entities are matched by their UUID (the same scene on both sides); entities spawned while the game runs
    // reach the clients through the prefab they were made from.
    //
    // Interest management (NET4; Unreal's relevancy): a client gets it only while it is relevant to that client -- always relevant, its
    // own, or within CullDistance of something the client owns (its character); one that leaves the range goes after 5 s. On a client a
    // level entity that is not relevant is switched off (InactiveComponent) and back on when it is again; a spawned one is removed and
    // spawned again. Priority shares each client's bandwidth (a busy scene sends the important ones first and the others less often);
    // UpdateRate reads it less often than every snapshot; a dormant entity is not read at all until a script flushes it (Unreal's
    // NetDormancy: things that rarely change -- a door, a chest).
    struct NetworkIdentityComponent
    {
        enum class DormancyMode : uint8_t
        {
            Awake = 0,  // read every snapshot (or UpdateRate)
            DormantAll, // not read again until flushed (Unreal's DORM_DormantAll): a script calls FlushNetDormancy after a change
            Initial     // its first state (the level's) until flushed (Unreal's DORM_Initial): a level's chest until it is opened
        };
        bool ReplicateTransform = true;   // also a dynamic body's motion (NET5: clients simulate it and follow the server's)
        bool ReplicateAnimation = true;   // an animator graph's parameters and montages (NET5; the owning client sets its own)
        bool AlwaysRelevant = false;      // every client gets it wherever it is (a game's state, a scoreboard)
        bool OnlyRelevantToOwner = false; // only its owner gets it (a player's inventory)
        float CullDistance = 150.0f;      // metres from a client's own entities within which that client gets it (Unreal: 150 m)
        float Priority = 1.0f;            // its share of a busy client's bandwidth (Unreal's NetPriority; players: 3)
        float UpdateRate = 0.0f;          // reads a second at most (Unreal's NetUpdateFrequency); 0: every snapshot
        DormancyMode Dormancy = DormancyMode::Awake;

        uint32_t Owner = 0;               // runtime only (not saved): the client that owns it (Net::ClientId; 0: the server)
        bool DormancyFlush = false;       // runtime: read once more at the next snapshot (FlushNetDormancy)
    };

    // An HLOD (§5.13.2): the merged, simplified, baked stand-in of one world cell, drawn while that cell is not loaded and drawn. Made by
    // Build HLODs and kept in the HLOD grid's cells; never saved into the scene or a world cell, never edited.
    struct HLODComponent
    {
        WorldCellCoord Source;  // the world cell it stands for
        bool Hidden = false;    // runtime: its cell is in (not drawn, not traced)
    };

    template<typename... Component>
    struct ComponentGroup
    {
    };

    // The entity is switched off (Unity's GameObject.SetActive(false), the Inspector's Active box): it and everything under it are
    // out of the game -- not drawn or traced, no physics body or character, no animation, scripts not updated, lights, particles,
    // sprites, text and timelines off, cameras not used. Saved with the scene; switching it back on brings all of it back.
    struct InactiveComponent
    {
        bool Inactive = true; // (a member: entt keeps no instances of empty types)
    };

    // On every entity that is inactive itself or below an inactive one (Scene::RefreshActiveTree keeps it, after adding or removing
    // InactiveComponent and after a parent change). The systems leave these out. Not saved.
    struct InactiveInHierarchyComponent
    {
        bool Inactive = true;
    };

    // Hidden in the editor's view by the Scene Hierarchy's eye (Unity's scene visibility): what it draws -- meshes, particles,
    // VFX, trails, beams, decals, volumes, sprites, text, a voxel world -- and its icons and gizmos are left out of the editor's
    // viewport; it stays active (lights still light, physics and scripts run). Editor state only: not saved, not copied for Play
    // (the game shows everything). Scene::SetHiddenInEditor adds and removes it.
    struct EditorHiddenComponent
    {
        bool Hidden = true;
    };

    // On every entity that is hidden itself or below a hidden one (Scene::RefreshActiveTree keeps it, with
    // InactiveInHierarchyComponent). Not saved.
    struct EditorHiddenInHierarchyComponent
    {
        bool Hidden = true;
    };

    // -------------------------------------------------------------------------
    // Splines & Spatial Route Graphs (docs/plans/Splines_And_Navigation_Plan_2026-12.md)
    // -------------------------------------------------------------------------

    // A 2D or 3D continuous parametric spline owned by an entity (knots in local space, transformed by WorldTransformComponent).
    struct SplineComponent
    {
        SplineCurve     Curve;
        SplineDimension Dimension = SplineDimension::Space3D;
        SplineUpMode    UpMode = SplineUpMode::WorldUp;
        bool            ClosedLoop = false;
        bool            ShowDebug = true;
        glm::vec4       DebugColor{ 0.25f, 0.85f, 1.0f, 1.0f };

        void SyncCurveSettings()
        {
            Curve.SetDimension(Dimension);
            Curve.SetUpMode(UpMode);
            Curve.SetClosed(ClosedLoop);
        }

        void EnsureDefaultKnots()
        {
            SyncCurveSettings();
            if (Curve.GetKnotCount() == 0)
            {
                const double y = (Dimension == SplineDimension::PlaneXY) ? 0.0 : 50.0;
                const double zMid = (Dimension == SplineDimension::PlaneXY) ? 0.0 : 120.0;
                const double yMid = (Dimension == SplineDimension::PlaneXY) ? 120.0 : y;
                Curve.AddKnot({ .Position = {   0.0, y,    0.0 }, .Mode = SplineKnotMode::AutoSmooth });
                Curve.AddKnot({ .Position = { 300.0, yMid, zMid }, .Mode = SplineKnotMode::AutoSmooth });
                Curve.AddKnot({ .Position = { 600.0, y,    0.0 }, .Mode = SplineKnotMode::AutoSmooth });
            }
        }
    };

    // Scene-owned runtime-mutable spatial route network (Hybrid SoA SplineGraph + optional ECS entity links).
    struct SplineGraphComponent
    {
        std::shared_ptr<SplineGraph>          Graph = std::make_shared<SplineGraph>(1000.0);
        std::shared_ptr<SplineGraphOccupancy> Occupancy = std::make_shared<SplineGraphOccupancy>();
        SplineDimension Dimension = SplineDimension::Space3D;
        float           SpatialCellSize = 1000.0f;
        float           DefaultMaxTurnAngleDegrees = 95.0f;
        bool            ShowDebug = true;
        glm::vec4       DebugColor{ 1.0f, 0.72f, 0.2f, 1.0f };

        void SyncGraphSettings()
        {
            if (!Graph)
                Graph = std::make_shared<SplineGraph>(std::max(static_cast<double>(SpatialCellSize), 1.0));
            if (!Occupancy)
                Occupancy = std::make_shared<SplineGraphOccupancy>();
            Graph->SetDimension(Dimension);
            Graph->SetDefaultMaxTurnAngleDegrees(DefaultMaxTurnAngleDegrees);
        }
    };

    // Optional ECS back-reference on a placed visual/collider entity representing an edge inside a SplineGraphComponent.
    struct SplineEdgeRefComponent
    {
        UUID     GraphEntity = 0;
        uint32_t EdgeIndex = ~0u;
        uint32_t EdgeGeneration = 0;

        SplineGraphEdgeId GetEdgeId() const { return { EdgeIndex, EdgeGeneration }; }
        void SetEdgeId(SplineGraphEdgeId id) { EdgeIndex = id.Index; EdgeGeneration = id.Generation; }
    };

    // Moves an entity continuously along a SplineComponent (updated in parallel in Scene's SystemGraph).
    struct SplineFollowerComponent
    {
        enum class LoopMode : uint8_t
        {
            Once = 0,
            Loop = 1,
            PingPong = 2
        };

        UUID     SplineEntity = 0;
        double   Distance = 0.0;
        float    Speed = 200.0f; // world units / second (2 m/s at 100 units/m)
        LoopMode Mode = LoopMode::Loop;
        bool     AlignRotation = true;
        bool     Playing = true;
        bool     Reverse = false; // runtime direction flag for PingPong or backward travel
    };

    // Marker on runtime-generated child entities owned by SplineInstancerComponent (excluded from scene/prefab saving).
    struct TransientSplineInstanceComponent
    {
        UUID OwnerInstancer = 0;
        uint32_t InstanceIndex = 0;
    };

    // Deforms a StaticMesh (or procedural Ribbon/Tube/Box profile) along a SplineComponent into a GPU meshlet DynamicMesh
    // + optional Jolt MeshCollider3DComponent. Rebuilt asynchronously on JobSystem when spline or settings change.
    struct SplineMeshComponent
    {
        UUID               SplineEntity = 0; // 0 = same entity or parent
        AssetHandle        SourceMesh = 0;   // StaticMesh asset (when Profile == SourceMesh)
        AssetHandle        Material = 0;     // Optional .nmat override for procedural profiles or single-material meshes
        SplineProfileKind  Profile = SplineProfileKind::Ribbon;
        SplineForwardAxis  ForwardAxis = SplineForwardAxis::PosZ;
        SplineMeshTileMode TileMode = SplineMeshTileMode::Repeat;
        float              StartDistance = 0.0f;
        float              EndDistance = 0.0f; // <= 0 means full curve length
        glm::vec2          CrossSectionScale{ 1.0f, 1.0f };
        float              ProfileWidth = WorldUnits::FromMeters(1.0f);
        float              ProfileHeight = WorldUnits::FromMeters(0.25f);
        uint32_t           RadialSegments = 12;
        float              MaxError = WorldUnits::FromMeters(0.02f);
        float              MaxSegmentLength = WorldUnits::FromMeters(1.0f);
        float              RollStartDegrees = 0.0f;
        float              RollEndDegrees = 0.0f;
        glm::vec2          UvScale{ 1.0f, 1.0f };
        bool               CapEnds = true;
        bool               GenerateCollision = false;
        bool               AutoRebuild = true;

        // Runtime-only (not serialized)
        AssetHandle RuntimeMesh = 0;
        uint64_t    LastBuildSignature = 0;
        bool        Dirty = true;
        bool        BuildInFlight = false;
    };

    // Places repeated StaticMesh instances along a SplineComponent (managed transient child entities).
    struct SplineInstancerComponent
    {
        UUID      SplineEntity = 0; // 0 = same entity or parent
        AssetHandle Mesh = 0;
        AssetHandle Material = 0;
        float     Spacing = WorldUnits::FromMeters(2.0f);
        uint32_t  Count = 0; // 0 = use Spacing, > 0 = fixed count
        float     StartOffset = 0.0f;
        float     EndOffset = 0.0f;
        glm::vec3 LocalOffset{ 0.0f };
        glm::vec3 LocalRotationDegrees{ 0.0f };
        glm::vec3 InstanceScale{ 1.0f };
        bool      AlignToSpline = true;
        bool      AutoRebuild = true;

        // Runtime-only (not serialized)
        std::vector<UUID> SpawnedEntities;
        uint64_t          LastBuildSignature = 0;
        bool              Dirty = true;
    };

    // Generates a Box2D v3 chain collider (b2ChainId) along a 2D SplineComponent (PlaneXY / PlaneXZ).
    struct SplineCollider2DComponent
    {
        UUID  SplineEntity = 0; // 0 = same entity or parent
        float MaxError = WorldUnits::FromMeters(0.02f);
        float MaxSegmentLength = WorldUnits::FromMeters(1.0f);
        float Friction = 0.5f;
        float Restitution = 0.0f;
        float RollingResistance = 0.0f;
        float TangentSpeed = 0.0f; // m/s (e.g. conveyor surface speed)
        bool  IsLoop = false;

        // Runtime-only (not serialized)
        b2ChainId RuntimeChain = b2_nullChainId;
        b2BodyId  RuntimeStandaloneBody = b2_nullBodyId;
    };

    // Defines a navigable region, agent baking settings, and optional baked .nnav file path (3D Recast or 2D Clipper2).
    struct NavBoundsComponent
    {
        NavSpaceMode SpaceMode = NavSpaceMode::Mode3D;
        glm::vec3    HalfExtents{ WorldUnits::FromMeters(25.0f), WorldUnits::FromMeters(10.0f), WorldUnits::FromMeters(25.0f) };
        float        AgentRadiusMeters = 0.4f;
        float        AgentHeightMeters = 1.8f;
        float        MaxClimbMeters = 0.4f;
        float        MaxSlopeDegrees = 45.0f;
        float        TileSizeMeters = 16.0f;
        float        CellSizeMeters = 0.15f;
        bool         IncludeStaticMeshes = true;
        bool         IncludeVoxelWorld = true;
        bool         Include2DColliders = true;
        bool         AutoBakeOnPlay = false;
        bool         ShowDebug = true;
        std::string  BakedAssetPath; // Optional path relative to project assets, e.g. "NavMesh/Main.nnav"
    };

    // Overrides navigation area cost or carves an unwalkable zone (AreaId == 0) inside its oriented/axis-aligned box.
    struct NavModifierComponent
    {
        glm::vec3 HalfExtents{ WorldUnits::FromMeters(2.0f), WorldUnits::FromMeters(2.0f), WorldUnits::FromMeters(2.0f) };
        uint32_t  AreaId = kNavAreaNull; // 0 = Unwalkable cutout, 1..62 = custom cost area, 63 = Default walkable
        bool      IncludeIn2D = true;
    };

    // Off-mesh navigation jump / ladder / portal / drop link between StartOffset and EndOffset (in local entity space).
    struct NavLinkComponent
    {
        glm::vec3 StartOffset{ -WorldUnits::FromMeters(1.0f), 0.0f, 0.0f };
        glm::vec3 EndOffset{ WorldUnits::FromMeters(1.0f), 0.0f, 0.0f };
        float     RadiusMeters = 0.5f;
        bool      Bidirectional = true;
        uint32_t  AreaId = kNavAreaWalkable;
    };

    // Fast runtime dynamic obstacle carved via DetourTileCache (1-3 ms) without full tile re-voxelization.
    struct NavObstacleComponent
    {
        enum class ShapeKind : uint8_t
        {
            Box = 0,
            Cylinder = 1
        };

        ShapeKind Shape = ShapeKind::Box;
        glm::vec3 HalfExtents{ WorldUnits::FromMeters(0.5f), WorldUnits::FromMeters(0.5f), WorldUnits::FromMeters(0.5f) };
        float     Radius = WorldUnits::FromMeters(0.75f);
        float     Height = WorldUnits::FromMeters(2.0f);
        bool      Carve = true;
        bool      CarveOnlyStationary = true;
        float     TimeToStationary = 0.4f;
        float     MoveThresholdMeters = 0.2f;
        float     RecarveIntervalSeconds = 0.25f;
        bool      AvoidanceEnabled = true;
        bool      Enabled = true;

        // Runtime-only (not serialized)
        NavObstacleId RuntimeId = 0;
        glm::dvec3    LastCarvedPosition{ 0.0 };
        float         LastCarvedYaw = 0.0f;
        glm::dvec3    LastFramePosition{ 0.0 };
        float         LastFrameYaw = 0.0f;
        glm::dvec3    AnchorPosition{ 0.0 };
        float         AnchorYaw = 0.0f;
        glm::vec3     RuntimeVelocity{ 0.0f };
        float         StationaryTimer = 0.0f;
        float         TimeSinceLastCarve = 0.0f;
        bool          HasLastFrame = false;
        bool          WasCarved = false;

        void ResetRuntimeState()
        {
            RuntimeId = 0;
            LastCarvedPosition = glm::dvec3(0.0);
            LastCarvedYaw = 0.0f;
            LastFramePosition = glm::dvec3(0.0);
            LastFrameYaw = 0.0f;
            AnchorPosition = glm::dvec3(0.0);
            AnchorYaw = 0.0f;
            RuntimeVelocity = glm::vec3(0.0f);
            StationaryTimer = 0.0f;
            TimeSinceLastCarve = 0.0f;
            HasLastFrame = false;
            WasCarved = false;
        }
    };

    // Crowd-steered navigation agent (DetourCrowd) that drives CharacterController3D, RigidBody2D, or TransformComponent.
    struct NavAgentComponent
    {
        uint32_t ProfileIndex = 0;
        float    RadiusMeters = 0.4f;
        float    HeightMeters = 1.8f;
        float    Speed = WorldUnits::FromMeters(4.0f);         // World units / sec
        float    Acceleration = WorldUnits::FromMeters(8.0f);  // World units / sec^2
        float    StoppingDistance = WorldUnits::FromMeters(0.25f);
        float    SeparationWeight = 2.0f;
        bool     AutoRotate = true;
        bool     ObstacleAvoidance = true;
        bool     Enabled = true;

        // Runtime-only (not serialized)
        NavCrowdAgentId RuntimeCrowdAgent = kInvalidNavCrowdAgent;
        glm::dvec3      Destination{ 0.0 };
        bool            HasDestination = false;
        bool            DestinationDirty = false;
        glm::vec3       DesiredVelocity{ 0.0f };
        float           RemainingDistance = 0.0f;
        bool            Arrived = false;
    };

    using AllComponents = 
        ComponentGroup<TransformComponent, WorldTransformComponent, RelationshipComponent, DirtyTransformComponent, FolderComponent,
        MeshComponent, MaterialComponent, MetadataComponent, ModelInstanceComponent, ModelNodeComponent, PrefabInstanceComponent, PrefabNodeComponent, DirectionalLightComponent, PointLightComponent, SpotLightComponent, RectLightComponent, DiscLightComponent, ReflectionProbeComponent, IrradianceVolumeComponent, EnvironmentLightComponent, AnimatorComponent,
        TimelinePlayerComponent, AudioSourceComponent, ImpactSoundComponent, AudioListenerComponent, AudioVolumeComponent, AcousticProbeVolumeComponent, PostProcessVolumeComponent, ParticleEmitterComponent, TrailRendererComponent, BeamRendererComponent, DecalComponent, DistortionComponent, VolumeComponent, LocalFogVolumeComponent, WaterComponent, VoxelWorldComponent, VfxComponent, UIDocumentComponent, SpriteRendererComponent,
            CircleRendererComponent, CameraComponent, ScriptComponent,
            /*NativeScriptComponent,*/ RigidBody2DComponent, BoxCollider2DComponent,
            CircleCollider2DComponent, RigidBody3DComponent, BoxCollider3DComponent,
            SphereCollider3DComponent, CapsuleCollider3DComponent, CylinderCollider3DComponent, PlaneCollider3DComponent, MeshCollider3DComponent,
            PhysicsJoint3DComponent, CollisionFilter3DComponent, CharacterController3DComponent, TextComponent, BoneSocketComponent, LevelStreamingVolumeComponent,
            WorldPartitionComponent, WorldStreamingSourceComponent, HLODComponent, NetworkIdentityComponent,
            SplineComponent, SplineGraphComponent, SplineEdgeRefComponent, SplineFollowerComponent,
            SplineMeshComponent, SplineInstancerComponent, SplineCollider2DComponent, TransientSplineInstanceComponent,
            NavBoundsComponent, NavModifierComponent, NavLinkComponent, NavObstacleComponent, NavAgentComponent, NOX_COMPONENTS_2D, InactiveComponent>;
}
