// Headless unit tests for NoxCore's Metadata Reflection System (TypeRegistry, ComponentReflection, ReflectionYaml).
// Runs in NoxToolsTest without pulling in Scene/Application/GPU.
#include <cmath>
#include <yaml-cpp/yaml.h>

#include "NoxCore/Animation/Timeline.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Reflection/ReflectionBinary.h"
#include "NoxCore/Reflection/ReflectionYaml.h"
#include "NoxCore/Scene/FirstPersonView.h"

static void TestReflection()
{
    using namespace Nox;
    SECTION("reflection");

    EnsureCoreComponentReflectionRegistered();
    EnsureCoreComponentReflectionRegistered(); // idempotent

    auto& reg = TypeRegistry::Get();
    const TypeDesc* pointDesc = reg.Find<PointLightComponent>();
    const TypeDesc* spotDesc = reg.Find<SpotLightComponent>();
    CHECK(pointDesc != nullptr && spotDesc != nullptr, "PointLightComponent and SpotLightComponent registered in TypeRegistry");
    CHECK(reg.FindByName("PointLightComponent") == pointDesc && reg.FindByName("pointlightcomponent") == pointDesc,
          "FindByName matches exact and case-insensitive names");
    CHECK(reg.FindById(HashTypeName("SpotLightComponent")) == spotDesc, "FindById matches stable 64-bit FNV-1a TypeId");
    CHECK(pointDesc && pointDesc->Fields.size() == 9 && spotDesc && spotDesc->Fields.size() == 11,
          "idempotent registration keeps exact field counts (Point={}, Spot={})",
          pointDesc ? pointDesc->Fields.size() : 0, spotDesc ? spotDesc->Fields.size() : 0);
    CHECK(pointDesc && pointDesc->HasFlag(TypeFlags::Component) && pointDesc->HasFlag(TypeFlags::Removable) && pointDesc->HasFlag(TypeFlags::McpEditable),
          "PointLightComponent carries Component | Removable | McpEditable flags");
    CHECK(pointDesc && pointDesc->EntityOps.Has && pointDesc->EntityOps.Add && pointDesc->EntityOps.Get &&
          pointDesc->EntityOps.Remove && pointDesc->EntityOps.Reset && pointDesc->EntityOps.Copy,
          "ReflectComponent auto-wires all EntityOps function pointers");

    // Phase 2 + Phase 3 registry coverage check (39 reflected + 13 hybrid complex = 52 components)
    const auto allComps = reg.AllComponents();
    CHECK(allComps.size() >= 52, "Phase 3 registers all 52 user-facing components ({})", allComps.size());
    CHECK(reg.ComponentsInCategory("Lighting").size() == 8 &&
          reg.ComponentsInCategory("Rendering").size() >= 16 &&
          reg.ComponentsInCategory("Physics 3D").size() == 10 &&
          reg.ComponentsInCategory("Physics 2D").size() == 7 &&
          reg.ComponentsInCategory("Audio").size() == 5 &&
          reg.ComponentsInCategory("Animation").size() == 3 &&
          reg.ComponentsInCategory("World").size() == 3 &&
          reg.ComponentsInCategory("Networking").size() == 1 &&
          reg.Find<TransformComponent>() != nullptr && reg.Find<TransformComponent>()->HasFlag(TypeFlags::CustomInspector),
          "all component categories and Phase 3 hybrid components are populated in TypeRegistry");

    // Direct offset-based field access on PointLightComponent
    PointLightComponent plc{};
    const FieldDesc* colorField = pointDesc->FindField("Color");
    const FieldDesc* intensityField = pointDesc->FindField("Intensity");
    const FieldDesc* rangeField = pointDesc->FindField("Range");
    const FieldDesc* radiusField = pointDesc->FindField("Radius");
    const FieldDesc* samplesField = pointDesc->FindField("ShadowSamples");
    CHECK(colorField && colorField->Kind == FieldKind::Color3 && intensityField && rangeField &&
          rangeField->Unit == FieldUnit::Length && radiusField && radiusField->Label() == "Source Radius" && samplesField,
          "FieldDesc metadata (Kind, DisplayName, Unit) matches registration");

    colorField->Ref<glm::vec3>(&plc) = { 0.25f, 0.5f, 0.75f };
    intensityField->Ref<float>(&plc) = 42.5f;
    rangeField->Ref<float>(&plc) = 1800.0f;
    radiusField->Ref<float>(&plc) = 18.0f;
    samplesField->Ref<uint32_t>(&plc) = 8u;

    CHECK(std::abs(plc.Color.r - 0.25f) < 1e-5f && std::abs(plc.Color.g - 0.5f) < 1e-5f && std::abs(plc.Color.b - 0.75f) < 1e-5f &&
          std::abs(plc.Intensity - 42.5f) < 1e-5f && std::abs(plc.Range - 1800.0f) < 1e-4f &&
          std::abs(plc.Radius - 18.0f) < 1e-5f && plc.ShadowSamples == 8u,
          "offset-based field writes mutate exact PointLightComponent members");

    // SpotLightComponent OnChanged angle clamping invariants
    SpotLightComponent slc{};
    const FieldDesc* innerField = spotDesc->FindField("InnerAngle");
    const FieldDesc* outerField = spotDesc->FindField("OuterAngle");
    CHECK(innerField && innerField->OnChanged && outerField && outerField->OnChanged, "SpotLight angles have OnChanged hooks");
    innerField->Ref<float>(&slc) = 65.0f;
    innerField->OnChanged(&slc);
    CHECK(std::abs(slc.OuterAngle - 65.0f) < 1e-5f, "InnerAngle OnChanged clamps OuterAngle upward");
    outerField->Ref<float>(&slc) = 20.0f;
    outerField->OnChanged(&slc);
    CHECK(std::abs(slc.InnerAngle - 20.0f) < 1e-5f, "OuterAngle OnChanged clamps InnerAngle downward");

    auto emitToYaml = [](const TypeDesc& desc, const void* inst) -> std::string
    {
        YAML::Emitter out;
        out << YAML::BeginMap;
        ReflectionYaml::SerializeFields(out, desc, inst);
        out << YAML::EndMap;
        return out.c_str();
    };

    // ReflectionYaml round-trip for PointLightComponent & SpotLightComponent
    slc.Color = { 1.0f, 0.8f, 0.2f };
    slc.Intensity = 120.0f;
    slc.Range = 2500.0f;
    slc.InnerAngle = 15.0f;
    slc.OuterAngle = 35.0f;
    slc.Radius = 12.5f;
    slc.ShadowSamples = 6u;
    CHECK(plc.VolumetricScattering == 1.0f && slc.VolumetricScattering == 1.0f, "a light brightens the volumetric fog as usual by default");
    slc.VolumetricScattering = 0.25f;

    const std::string ptYaml = emitToYaml(*pointDesc, &plc);
    CHECK(ptYaml.find("Color: [0.25, 0.5, 0.75]") != std::string::npos &&
          ptYaml.find("Intensity: 42.5") != std::string::npos &&
          ptYaml.find("Range: 1800") != std::string::npos &&
          ptYaml.find("Radius: 18") != std::string::npos &&
          ptYaml.find("ShadowSamples: 8") != std::string::npos,
          "PointLightComponent emits exact flow-sequence SceneSerializer YAML");

    PointLightComponent plcLoaded{};
    ReflectionYaml::DeserializeFields(YAML::Load(ptYaml), *pointDesc, &plcLoaded);
    CHECK(std::abs(plcLoaded.Color.r - 0.25f) < 1e-5f && std::abs(plcLoaded.Color.g - 0.5f) < 1e-5f && std::abs(plcLoaded.Color.b - 0.75f) < 1e-5f &&
          std::abs(plcLoaded.Intensity - 42.5f) < 1e-5f && std::abs(plcLoaded.Range - 1800.0f) < 1e-4f &&
          std::abs(plcLoaded.Radius - 18.0f) < 1e-5f && plcLoaded.ShadowSamples == 8u,
          "PointLightComponent round-trips losslessly through ReflectionYaml");

    // Partial YAML preserves C++ defaults and ignores malformed scalars
    PointLightComponent plcPartial{};
    ReflectionYaml::DeserializeFields(YAML::Load("Intensity: 9.5\nShadowSamples: not_a_number\n"), *pointDesc, &plcPartial);
    CHECK(std::abs(plcPartial.Intensity - 9.5f) < 1e-5f &&
          std::abs(plcPartial.Range - PointLightComponent{}.Range) < 1e-5f &&
          plcPartial.ShadowSamples == PointLightComponent{}.ShadowSamples,
          "partial/malformed YAML preserves struct defaults safely");

    SpotLightComponent slcLoaded{};
    ReflectionYaml::DeserializeFields(YAML::Load(emitToYaml(*spotDesc, &slc)), *spotDesc, &slcLoaded);
    CHECK(std::abs(slcLoaded.Color.g - 0.8f) < 1e-5f && std::abs(slcLoaded.Intensity - 120.0f) < 1e-5f &&
          std::abs(slcLoaded.Range - 2500.0f) < 1e-4f && std::abs(slcLoaded.InnerAngle - 15.0f) < 1e-5f &&
          std::abs(slcLoaded.OuterAngle - 35.0f) < 1e-5f && std::abs(slcLoaded.Radius - 12.5f) < 1e-5f &&
          slcLoaded.ShadowSamples == 6u && std::abs(slcLoaded.VolumetricScattering - 0.25f) < 1e-5f,
          "SpotLightComponent round-trips losslessly through ReflectionYaml");

    // EnvironmentLightComponent: VisibleIf, enum, and legacy MoonIntensity==0.03 migration
    const TypeDesc* envDesc = reg.Find<EnvironmentLightComponent>();
    CHECK(envDesc != nullptr, "EnvironmentLightComponent registered");
    {
        EnvironmentLightComponent env{};
        env.Source = EnvironmentSource::ProceduralSky;
        env.HeightFog = true;
        env.FogDensity = 1.25f;
        env.CloudCoverage = 0.65f;
        const FieldDesc* texField = envDesc->FindField("TexturePath");
        const FieldDesc* rayField = envDesc->FindField("RayleighScale");
        CHECK(texField && texField->VisibleIf && !texField->VisibleIf(&env) &&
              rayField && rayField->VisibleIf && rayField->VisibleIf(&env),
              "EnvironmentLightComponent VisibleIf toggles Texture vs ProceduralSky fields");

        const std::string envYaml = emitToYaml(*envDesc, &env);
        CHECK(envYaml.find("Source: ProceduralSky") != std::string::npos, "EnvironmentSource serializes as ProceduralSky");
        EnvironmentLightComponent envLoaded{};
        ReflectionYaml::DeserializeFields(YAML::Load(envYaml), *envDesc, &envLoaded);
        CHECK(envLoaded.Source == EnvironmentSource::ProceduralSky && envLoaded.HeightFog &&
              std::abs(envLoaded.FogDensity - 1.25f) < 1e-5f && std::abs(envLoaded.CloudCoverage - 0.65f) < 1e-5f,
              "EnvironmentLightComponent round-trips losslessly");

        EnvironmentLightComponent envLegacy{};
        ReflectionYaml::DeserializeFields(YAML::Load("MoonIntensity: 0.03\n"), *envDesc, &envLegacy);
        CHECK(std::abs(envLegacy.MoonIntensity - EnvironmentLightComponent{}.MoonIntensity) < 1e-5f,
              "EnvironmentLightComponent OnPostDeserialize upgrades legacy 0.03 MoonIntensity");
    }

    // PostProcessVolumeComponent nested Settings struct map round-trip
    const TypeDesc* ppDesc = reg.Find<PostProcessVolumeComponent>();
    CHECK(ppDesc != nullptr, "PostProcessVolumeComponent registered");
    {
        PostProcessVolumeComponent pp{};
        pp.Unbound = false;
        pp.Priority = 7;
        pp.Settings.Bloom = true;
        pp.Settings.BloomIntensity = 0.25f;
        pp.Settings.Outlines = true;
        pp.Settings.OutlineColor = { 0.1f, 0.2f, 0.3f };
        pp.Settings.LutPath = "LUTs/Filmic.png";
        const std::string ppYaml = emitToYaml(*ppDesc, &pp);
        CHECK(ppYaml.find("Settings:") != std::string::npos && ppYaml.find("Bloom: true") != std::string::npos &&
              ppYaml.find("LutPath: LUTs/Filmic.png") != std::string::npos,
              "PostProcessVolumeComponent emits nested Settings map");
        PostProcessVolumeComponent ppLoaded{};
        ReflectionYaml::DeserializeFields(YAML::Load(ppYaml), *ppDesc, &ppLoaded);
        CHECK(!ppLoaded.Unbound && ppLoaded.Priority == 7 && ppLoaded.Settings.Bloom &&
              std::abs(ppLoaded.Settings.BloomIntensity - 0.25f) < 1e-5f &&
              ppLoaded.Settings.Outlines && std::abs(ppLoaded.Settings.OutlineColor.b - 0.3f) < 1e-5f &&
              ppLoaded.Settings.LutPath == "LUTs/Filmic.png",
              "PostProcessVolumeComponent + nested PostProcessSettings round-trip losslessly");
    }

    // Volumes over each other (Blend Weight): values in between, an effect only one of them has by its strength, one colour table at a time.
    {
        PostProcessSettings under, over;
        under.Bloom = true;
        under.BloomIntensity = 0.2f;
        under.LutPath = "A.png";
        over.Saturation = 0.0f;
        over.DepthOfField = true;
        over.FocusDistanceMeters = 3.0f;
        over.LutPath = "B.png";
        CHECK(BlendPostProcess(under, over, 0.0f) == under && BlendPostProcess(under, over, 1.0f) == over, "post process: weights 0 and 1 are the volumes themselves");
        {
            // The hands' own field of view: a point on the picture's edge at 45 degrees lands on the edge at 60; the scale moves it along
            // its line of sight only.
            const glm::dmat4 camera = glm::translate(glm::dmat4(1.0), glm::dvec3(100000.0, 50.0, -7.0)) * glm::rotate(glm::dmat4(1.0), 0.7, glm::dvec3(0.0, 1.0, 0.0));
            const double wide = glm::radians(60.0), narrow = glm::radians(45.0);
            const auto seen = [&](double scale) {
                return glm::dvec3(glm::inverse(camera) * FirstPersonTransform(camera, wide, narrow, scale) * camera * glm::dvec4(0.0, 40.0 * std::tan(narrow * 0.5), -40.0, 1.0));
            };
            CHECK(std::abs(seen(1.0).y / -seen(1.0).z - std::tan(wide * 0.5)) < 1e-6 && std::abs(seen(1.0).z + 40.0) < 1e-6, "first person: the edge of its view is the edge of the picture");
            CHECK(std::abs(seen(0.25).y / -seen(0.25).z - std::tan(wide * 0.5)) < 1e-6 && std::abs(seen(0.25).z + 10.0) < 1e-6, "first person: nearer, looks the same");
        }
        const PostProcessSettings part = BlendPostProcess(under, over, 0.25f);
        CHECK(std::abs(part.Saturation - 0.75f) < 1e-5f && part.Bloom && std::abs(part.BloomIntensity - 0.15f) < 1e-5f, "post process: a quarter of the way");
        CHECK(part.DepthOfField && std::abs(part.MaxBlurPixels - 4.0f) < 1e-4f && std::abs(part.FocusDistanceMeters - 3.0f) < 1e-5f, "post process: a blur comes by its strength, focused where it should be");
        CHECK(part.LutPath == "A.png" && std::abs(part.LutStrength - 0.5f) < 1e-5f && BlendPostProcess(under, over, 0.75f).LutPath == "B.png", "post process: one colour table at a time");
    }

    // Flattened struct round-trip: ImpactSoundComponent (AudioSpatialSettings) & AcousticProbeVolumeComponent (AcousticBakeSettings)
    const TypeDesc* impactDesc = reg.Find<ImpactSoundComponent>();
    const TypeDesc* acousticDesc = reg.Find<AcousticProbeVolumeComponent>();
    CHECK(impactDesc != nullptr && acousticDesc != nullptr, "ImpactSoundComponent and AcousticProbeVolumeComponent registered");
    {
        ImpactSoundComponent imp{};
        imp.Volume = 0.75f;
        imp.Spatialization.MinDistance = 2.5f;
        imp.Spatialization.Attenuation = NoxAudio::AudioAttenuation::Linear;
        imp.Spatialization.Spatialization = NoxAudio::AudioSpatialization::Binaural;
        imp.Spatialization.Pathing = true;
        const std::string impYaml = emitToYaml(*impactDesc, &imp);
        CHECK(impYaml.find("MinDistance: 2.5") != std::string::npos &&
              impYaml.find("Attenuation: Linear") != std::string::npos &&
              impYaml.find("Spatialization: Binaural") != std::string::npos,
              "ImpactSoundComponent flattens AudioSpatialSettings keys at top level");
        ImpactSoundComponent impLoaded{};
        ReflectionYaml::DeserializeFields(YAML::Load(impYaml), *impactDesc, &impLoaded);
        CHECK(std::abs(impLoaded.Volume - 0.75f) < 1e-5f && std::abs(impLoaded.Spatialization.MinDistance - 2.5f) < 1e-5f &&
              impLoaded.Spatialization.Attenuation == NoxAudio::AudioAttenuation::Linear &&
              impLoaded.Spatialization.Spatialization == NoxAudio::AudioSpatialization::Binaural &&
              impLoaded.Spatialization.Pathing,
              "ImpactSoundComponent flattened AudioSpatialSettings round-trips losslessly");

        AcousticProbeVolumeComponent ac{};
        ac.Settings.Rays = 8192;
        ac.Settings.PathRange = 250.0f;
        ac.BakedData = AssetHandle(123456789ull);
        const std::string acYaml = emitToYaml(*acousticDesc, &ac);
        CHECK(acYaml.find("Rays: 8192") != std::string::npos && acYaml.find("Settings:") == std::string::npos,
              "AcousticProbeVolumeComponent flattens AcousticBakeSettings keys at top level");
        AcousticProbeVolumeComponent acLoaded{};
        ReflectionYaml::DeserializeFields(YAML::Load(acYaml), *acousticDesc, &acLoaded);
        CHECK(acLoaded.Settings.Rays == 8192 && std::abs(acLoaded.Settings.PathRange - 250.0f) < 1e-4f &&
              static_cast<uint64_t>(acLoaded.BakedData) == 123456789ull,
              "AcousticProbeVolumeComponent round-trips losslessly");
    }

    // Conditional SerializeIf omission (RigidBody3D, CapsuleCollider3D, TextComponent) + UInt16 Layer
    const TypeDesc* rb3dDesc = reg.Find<RigidBody3DComponent>();
    const TypeDesc* capDesc = reg.Find<CapsuleCollider3DComponent>();
    const TypeDesc* textDesc = reg.Find<TextComponent>();
    {
        RigidBody3DComponent rbDefault{};
        CHECK(emitToYaml(*rb3dDesc, &rbDefault).find("PhysicalSurface") == std::string::npos,
              "RigidBody3DComponent omits empty PhysicalSurface");
        rbDefault.PhysicalSurface = "Metal";
        rbDefault.Layer = 4;
        rbDefault.Type = RigidBody3DComponent::BodyType::Kinematic;
        rbDefault.Quality = RigidBody3DComponent::MotionQuality::LinearCast;
        const std::string rbYaml = emitToYaml(*rb3dDesc, &rbDefault);
        CHECK(rbYaml.find("PhysicalSurface: Metal") != std::string::npos && rbYaml.find("BodyType: Kinematic") != std::string::npos &&
              rbYaml.find("MotionQuality: LinearCast") != std::string::npos && rbYaml.find("Layer: 4") != std::string::npos,
              "RigidBody3DComponent emits PhysicalSurface, enums, and uint16 Layer");
        RigidBody3DComponent rbLoaded{};
        ReflectionYaml::DeserializeFields(YAML::Load(rbYaml), *rb3dDesc, &rbLoaded);
        CHECK(rbLoaded.PhysicalSurface == "Metal" && rbLoaded.Layer == 4 &&
              rbLoaded.Type == RigidBody3DComponent::BodyType::Kinematic &&
              rbLoaded.Quality == RigidBody3DComponent::MotionQuality::LinearCast,
              "RigidBody3DComponent round-trips losslessly");

        CapsuleCollider3DComponent cap{};
        CHECK(emitToYaml(*capDesc, &cap).find("BottomRadius") == std::string::npos,
              "CapsuleCollider3DComponent omits BottomRadius when 0");
        cap.BottomRadius = 25.0f;
        CHECK(emitToYaml(*capDesc, &cap).find("BottomRadius: 25") != std::string::npos,
              "CapsuleCollider3DComponent emits BottomRadius when > 0");

        TextComponent txt{};
        txt.TextString = "Hello Nox";
        const std::string txtDefaultYaml = emitToYaml(*textDesc, &txt);
        CHECK(txtDefaultYaml.find("OutlineThickness") == std::string::npos && txtDefaultYaml.find("BackgroundColor") == std::string::npos,
              "TextComponent omits optional Outline and Background keys when inactive");
        txt.OutlineThickness = 0.25f;
        txt.BackgroundColor = { 0.0f, 0.0f, 0.0f, 0.8f };
        const std::string txtFullYaml = emitToYaml(*textDesc, &txt);
        CHECK(txtFullYaml.find("OutlineThickness: 0.25") != std::string::npos && txtFullYaml.find("BackgroundPadding") != std::string::npos,
              "TextComponent emits Outline and Background keys when active");
    }

    // AudioListener empty map, VoxelWorld IVec3, WorldStreaming & NetworkIdentity clamping
    const TypeDesc* listenerDesc = reg.Find<AudioListenerComponent>();
    const TypeDesc* voxelDesc = reg.Find<VoxelWorldComponent>();
    const TypeDesc* streamDesc = reg.Find<WorldStreamingSourceComponent>();
    const TypeDesc* netDesc = reg.Find<NetworkIdentityComponent>();
    {
        AudioListenerComponent al{};
        CHECK(emitToYaml(*listenerDesc, &al) == "{}", "AudioListenerComponent emits empty map {{}}");

        VoxelWorldComponent vw{};
        vw.StampPosition = { 12, -4, 30 };
        const std::string vwYaml = emitToYaml(*voxelDesc, &vw);
        CHECK(vwYaml.find("StampPosition: [12, -4, 30]") != std::string::npos, "VoxelWorldComponent IVec3 emits flow sequence");
        VoxelWorldComponent vwLoaded{};
        ReflectionYaml::DeserializeFields(YAML::Load(vwYaml), *voxelDesc, &vwLoaded);
        CHECK(vwLoaded.StampPosition == glm::ivec3(12, -4, 30), "VoxelWorldComponent IVec3 round-trips");

        WorldStreamingSourceComponent ws{};
        ReflectionYaml::DeserializeFields(YAML::Load("TargetState: Loaded\nLoadingRangeScale: -5.0\n"), *streamDesc, &ws);
        CHECK(ws.Target == WorldStreamingSourceComponent::TargetState::Loaded && ws.LoadingRangeScale == 0.0f,
              "WorldStreamingSourceComponent reads TargetState enum and clamps LoadingRangeScale >= 0");

        NetworkIdentityComponent ni{};
        ReflectionYaml::DeserializeFields(YAML::Load("Dormancy: DormantAll\nCullDistance: -10\nPriority: -1\nUpdateRate: -3\n"), *netDesc, &ni);
        CHECK(ni.Dormancy == NetworkIdentityComponent::DormancyMode::DormantAll &&
              ni.CullDistance == 0.0f && ni.Priority == 0.0f && ni.UpdateRate == 0.0f,
              "NetworkIdentityComponent reads Dormancy enum and clamps negative floats");
    }

    // Legacy alias, Enum, Transient, and OnPostDeserialize on custom test type
    enum class TestMode : uint8_t { Low = 0, Medium = 1, High = 2 };
    struct TestReflectedData
    {
        float Strength = 1.0f;
        TestMode Mode = TestMode::Low;
        int32_t RuntimeCache = 99;
        bool PostHookRan = false;
    };

    const EnumDesc& modeEnum = reg.RegisterEnum("ReflectionTestMode", {
        { "Low",    "Low",    0 },
        { "Medium", "Medium", 1 },
        { "High",   "High",   2 }
    });
    auto& testDesc = ReflectType<TestReflectedData>("ReflectionTestData")
        .SchemaVersion(2)
        .Field("Strength", &TestReflectedData::Strength).Alias("LegacyPower")
        .Field("Mode", &TestReflectedData::Mode).Enum(&modeEnum)
        .Field("RuntimeCache", &TestReflectedData::RuntimeCache).Transient()
        .OnPostDeserialize([](TestReflectedData& d, const YAML::Node&, uint32_t) { d.PostHookRan = true; })
        .Desc();

    TestReflectedData srcData{ 7.5f, TestMode::High, 1234, false };
    const std::string dataYaml = emitToYaml(testDesc, &srcData);
    CHECK(dataYaml.find("Mode: High") != std::string::npos && dataYaml.find("RuntimeCache") == std::string::npos,
          "Enum serializes by canonical name and Transient fields are omitted");

    const YAML::Node legacyNode = YAML::Load("LegacyPower: 3.25\nMode: Medium\n");
    TestReflectedData dstData{};
    ReflectionYaml::DeserializeFields(legacyNode, testDesc, &dstData);
    CHECK(std::abs(dstData.Strength - 3.25f) < 1e-5f && dstData.Mode == TestMode::Medium &&
          dstData.RuntimeCache == 99 && dstData.PostHookRan,
          "Alias lookup, Enum deserialization, Transient preservation, and OnPostDeserialize work");

    // Phase 3: Reflection-driven generic Timeline ComponentProperty tracks
    {
        const TypeDesc* resolvedType = nullptr;
        const FieldDesc* resolvedField = nullptr;
        CHECK(TimelineEvaluation::ResolveComponentProperty("SpotLightComponent.InnerAngle", resolvedType, resolvedField) &&
              resolvedType == spotDesc && resolvedField && resolvedField->Name == "InnerAngle",
              "Timeline ResolveComponentProperty resolves SpotLightComponent.InnerAngle");

        TimelineTrack angleTrack{};
        angleTrack.Property = TimelineProperty::ComponentProperty;
        angleTrack.Parameter = "SpotLightComponent.InnerAngle";
        angleTrack.Keys = {
            { 0.0f, glm::vec4(10.0f, 0.0f, 0.0f, 0.0f), TimelineInterpolation::Linear, {}, 0 },
            { 1.0f, glm::vec4(70.0f, 0.0f, 0.0f, 0.0f), TimelineInterpolation::Linear, {}, 0 }
        };
        CHECK(TimelineEvaluation::GetComponentCount(angleTrack) == 1, "Float ComponentProperty track has 1 channel");
        const glm::vec4 evalMid = TimelineEvaluation::Evaluate(angleTrack, 0.5f);
        SpotLightComponent animSpot{};
        animSpot.OuterAngle = 30.0f;
        CHECK(TimelineEvaluation::WriteComponentProperty(*resolvedField, &animSpot, evalMid) &&
              std::abs(animSpot.InnerAngle - 40.0f) < 1e-4f && std::abs(animSpot.OuterAngle - 40.0f) < 1e-4f,
              "Timeline WriteComponentProperty updates field via byte offset and enforces OnChanged clamp");

        glm::vec4 readBack{ 0.0f };
        CHECK(TimelineEvaluation::ReadComponentProperty(*resolvedField, &animSpot, readBack) &&
              std::abs(readBack.x - 40.0f) < 1e-4f,
              "Timeline ReadComponentProperty reads live component field value");

        TimelineTrack colorTrack{};
        colorTrack.Property = TimelineProperty::ComponentProperty;
        colorTrack.Parameter = "VfxComponent.ColorTint";
        CHECK(TimelineEvaluation::GetComponentCount(colorTrack) == 4, "Color4 ComponentProperty track on hybrid VfxComponent has 4 channels");
    }

    // Phase 3: ReflectionBinary codec (nested struct, flattened struct, IVec3, String, Enum, corruption guards)
    {
        PostProcessVolumeComponent ppSrc{};
        ppSrc.Enabled = true;
        ppSrc.Unbound = false;
        ppSrc.Priority = 12;
        ppSrc.Settings.Bloom = true;
        ppSrc.Settings.BloomIntensity = 0.42f;
        ppSrc.Settings.LutPath = "LUTs/Noir.png";
        ppSrc.Settings.OutlineColor = { 0.2f, 0.4f, 0.6f };
        std::vector<uint8_t> ppBytes;
        CHECK(ReflectionBinary::SerializeFields(ppBytes, *ppDesc, &ppSrc) && !ppBytes.empty(),
              "ReflectionBinary serializes PostProcessVolumeComponent + nested Settings ({} bytes)", ppBytes.size());

        PostProcessVolumeComponent ppDst{};
        CHECK(ReflectionBinary::DeserializeFields(ppBytes, *ppDesc, &ppDst) &&
              !ppDst.Unbound && ppDst.Priority == 12 && ppDst.Settings.Bloom &&
              std::abs(ppDst.Settings.BloomIntensity - 0.42f) < 1e-5f &&
              ppDst.Settings.LutPath == "LUTs/Noir.png" &&
              std::abs(ppDst.Settings.OutlineColor.b - 0.6f) < 1e-5f,
              "ReflectionBinary round-trips nested struct and string fields losslessly");

        ImpactSoundComponent impSrc{};
        impSrc.Volume = 0.85f;
        impSrc.Spatialization.Attenuation = NoxAudio::AudioAttenuation::InverseSquare;
        impSrc.Spatialization.Spatialization = NoxAudio::AudioSpatialization::Binaural;
        impSrc.Spatialization.MinDistance = 3.5f;
        std::vector<uint8_t> impBytes;
        CHECK(ReflectionBinary::SerializeFields(impBytes, *impactDesc, &impSrc), "ReflectionBinary serializes flattened AudioSpatialSettings");
        ImpactSoundComponent impDst{};
        CHECK(ReflectionBinary::DeserializeFields(impBytes, *impactDesc, &impDst) &&
              std::abs(impDst.Volume - 0.85f) < 1e-5f &&
              impDst.Spatialization.Attenuation == NoxAudio::AudioAttenuation::InverseSquare &&
              impDst.Spatialization.Spatialization == NoxAudio::AudioSpatialization::Binaural &&
              std::abs(impDst.Spatialization.MinDistance - 3.5f) < 1e-5f,
              "ReflectionBinary round-trips flattened struct + enum fields losslessly");

        VoxelWorldComponent vwSrc{};
        vwSrc.Seed = 9999;
        vwSrc.StampPosition = { -7, 15, 22 };
        vwSrc.StampModel = AssetHandle(777888999ull);
        std::vector<uint8_t> vwBytes;
        ReflectionBinary::SerializeFields(vwBytes, *voxelDesc, &vwSrc);
        VoxelWorldComponent vwDst{};
        CHECK(ReflectionBinary::DeserializeFields(vwBytes, *voxelDesc, &vwDst) &&
              vwDst.Seed == 9999 && vwDst.StampPosition == glm::ivec3(-7, 15, 22) &&
              static_cast<uint64_t>(vwDst.StampModel) == 777888999ull,
              "ReflectionBinary round-trips IVec3 and AssetHandle fields");

        // Corruption / wrong-type guards
        CHECK(!ReflectionBinary::DeserializeFields(vwBytes.data(), 4, *voxelDesc, &vwDst),
              "ReflectionBinary rejects truncated buffer");
        CHECK(!ReflectionBinary::DeserializeFields(vwBytes, *pointDesc, &plc),
              "ReflectionBinary rejects mismatched TypeId");

        // UIDocumentComponent reflection (YAML + Binary + ScreenSpace/WorldSpace VisibleIf)
        const TypeDesc* uiDocDesc = reg.Find<UIDocumentComponent>();
        CHECK(uiDocDesc != nullptr, "UIDocumentComponent is registered in TypeRegistry");
        if (uiDocDesc)
        {
            UIDocumentComponent uiSrc{};
            uiSrc.Document = AssetHandle(424242ull);
            uiSrc.RenderSpace = UIRenderSpace::WorldSpace;
            uiSrc.SortOrder = 15;
            uiSrc.WorldSize = { 3.2f, 1.8f };
            uiSrc.WorldPixelSize = { 1920, 1080 };
            uiSrc.EmissiveIntensity = 1.75f;
            const std::string uiYaml = emitToYaml(*uiDocDesc, &uiSrc);
            UIDocumentComponent uiYamlDst{};
            ReflectionYaml::DeserializeFields(YAML::Load(uiYaml), *uiDocDesc, &uiYamlDst);
            CHECK(uiYamlDst.Document == AssetHandle(424242ull) &&
                  uiYamlDst.RenderSpace == UIRenderSpace::WorldSpace &&
                  uiYamlDst.WorldPixelSize == glm::ivec2(1920, 1080) &&
                  std::abs(uiYamlDst.EmissiveIntensity - 1.75f) < 1e-4f,
                  "UIDocumentComponent YAML round-trips cleanly");
            UIDocumentComponent uiGlass{}, uiGlassDst{};
            uiGlass.Curvature = -0.4f;
            uiGlass.Tear = 0.25f;
            uiGlass.Shade = 0.6f;
            ReflectionYaml::DeserializeFields(YAML::Load(emitToYaml(*uiDocDesc, &uiGlass)), *uiDocDesc, &uiGlassDst);
            CHECK(uiGlassDst.Curvature == -0.4f && uiGlassDst.Tear == 0.25f && uiGlassDst.Shade == 0.6f && uiGlassDst.Glow == 0.0f,
                  "UIDocumentComponent's screen effect round-trips");

            std::vector<uint8_t> uiBytes;
            CHECK(ReflectionBinary::SerializeFields(uiBytes, *uiDocDesc, &uiSrc), "UIDocumentComponent binary serializes");
            UIDocumentComponent uiBinDst{};
            CHECK(ReflectionBinary::DeserializeFields(uiBytes, *uiDocDesc, &uiBinDst) &&
                  uiBinDst.Document == AssetHandle(424242ull) &&
                  uiBinDst.RenderSpace == UIRenderSpace::WorldSpace &&
                  uiBinDst.SortOrder == 15 &&
                  uiBinDst.WorldPixelSize == glm::ivec2(1920, 1080),
                  "UIDocumentComponent binary round-trips cleanly");

            const FieldDesc* sortField = uiDocDesc->FindField("SortOrder");
            const FieldDesc* worldSizeField = uiDocDesc->FindField("WorldSize");
            UIDocumentComponent screenSample{};
            screenSample.RenderSpace = UIRenderSpace::ScreenSpace;
            CHECK(sortField && sortField->VisibleIf && sortField->VisibleIf(&screenSample) && !sortField->VisibleIf(&uiSrc),
                  "UIDocumentComponent SortOrder VisibleIf toggles for ScreenSpace vs WorldSpace");
            CHECK(worldSizeField && worldSizeField->VisibleIf && !worldSizeField->VisibleIf(&screenSample) && worldSizeField->VisibleIf(&uiSrc),
                  "UIDocumentComponent WorldSize VisibleIf toggles for WorldSpace vs ScreenSpace");
        }
    }
}
