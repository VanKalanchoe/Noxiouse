#include "ComponentReflection.h"
#include "ComponentReflection2D.h"

#include <algorithm>
#include <mutex>

#include "NoxCore/Scene/Components.h"

namespace Nox
{
    namespace
    {
        void RegisterSharedEnumsAndStructs()
        {
            auto& reg = TypeRegistry::Get();

            reg.RegisterEnum("EnvironmentSource", {
                { "Texture",       "Texture",        static_cast<int64_t>(EnvironmentSource::Texture) },
                { "ProceduralSky", "Procedural Sky", static_cast<int64_t>(EnvironmentSource::ProceduralSky) }
            });

            reg.RegisterEnum("ReflectionProbeSource", {
                { "CapturedScene", "Captured Scene", static_cast<int64_t>(ReflectionProbeSource::CapturedScene) },
                { "SpecifiedCubemap", "Specified Cubemap", static_cast<int64_t>(ReflectionProbeSource::SpecifiedCubemap) }
            });
            reg.RegisterEnum("ReflectionProbeResolution", {
                { "64",  "64",  64 },
                { "128", "128", 128 },
                { "256", "256", 256 },
                { "512", "512", 512 }
            });

            reg.RegisterEnum("ParticleBlend", {
                { "Additive", "Additive", static_cast<int64_t>(ParticleBlend::Additive) },
                { "Alpha",    "Alpha",    static_cast<int64_t>(ParticleBlend::Alpha) }
            });

            reg.RegisterEnum("DistortionMode", {
                { "ShockwaveRing", "Shockwave Ring", static_cast<int64_t>(DistortionMode::ShockwaveRing) },
                { "HeatHaze",      "Heat Haze",      static_cast<int64_t>(DistortionMode::HeatHaze) },
                { "PortalSwirl",   "Portal Swirl",   static_cast<int64_t>(DistortionMode::PortalSwirl) }
            });

            reg.RegisterEnum("LocalFogShape", {
                { "Box",      "Box",      static_cast<int64_t>(LocalFogShape::Box) },
                { "Sphere",   "Sphere",   static_cast<int64_t>(LocalFogShape::Sphere) },
                { "Cylinder", "Cylinder", static_cast<int64_t>(LocalFogShape::Cylinder) }
            });

            reg.RegisterEnum("RigidBody2DBodyType", {
                { "Static",    "Static",    static_cast<int64_t>(RigidBody2DComponent::BodyType::Static) },
                { "Dynamic",   "Dynamic",   static_cast<int64_t>(RigidBody2DComponent::BodyType::Dynamic) },
                { "Kinematic", "Kinematic", static_cast<int64_t>(RigidBody2DComponent::BodyType::Kinematic) }
            });

            reg.RegisterEnum("RigidBody3DBodyType", {
                { "Static",    "Static",    static_cast<int64_t>(RigidBody3DComponent::BodyType::Static) },
                { "Dynamic",   "Dynamic",   static_cast<int64_t>(RigidBody3DComponent::BodyType::Dynamic) },
                { "Kinematic", "Kinematic", static_cast<int64_t>(RigidBody3DComponent::BodyType::Kinematic) }
            });

            reg.RegisterEnum("RigidBody3DMotionQuality", {
                { "Discrete",   "Discrete",   static_cast<int64_t>(RigidBody3DComponent::MotionQuality::Discrete) },
                { "LinearCast", "LinearCast", static_cast<int64_t>(RigidBody3DComponent::MotionQuality::LinearCast) }
            });

            reg.RegisterEnum("WorldPartitionLoadingMode", {
                { "Auto",         "Auto",          static_cast<int64_t>(WorldPartitionComponent::LoadingMode::Auto) },
                { "Spatial",      "Spatial",       static_cast<int64_t>(WorldPartitionComponent::LoadingMode::Spatial) },
                { "AlwaysLoaded", "Always Loaded", static_cast<int64_t>(WorldPartitionComponent::LoadingMode::AlwaysLoaded) }
            });

            reg.RegisterEnum("SplineDimension", {
                { "Space3D", "3D Space",    static_cast<int64_t>(SplineDimension::Space3D) },
                { "PlaneXY", "2D Plane XY", static_cast<int64_t>(SplineDimension::PlaneXY) },
                { "PlaneXZ", "2.5D Plane XZ", static_cast<int64_t>(SplineDimension::PlaneXZ) }
            });

            reg.RegisterEnum("SplineUpMode", {
                { "WorldUp",           "World Up",           static_cast<int64_t>(SplineUpMode::WorldUp) },
                { "ParallelTransport", "Parallel Transport", static_cast<int64_t>(SplineUpMode::ParallelTransport) },
                { "PlaneNormal",       "Plane Normal",       static_cast<int64_t>(SplineUpMode::PlaneNormal) }
            });

            reg.RegisterEnum("SplineFollowerLoopMode", {
                { "Once",     "Once",      static_cast<int64_t>(SplineFollowerComponent::LoopMode::Once) },
                { "Loop",     "Loop",      static_cast<int64_t>(SplineFollowerComponent::LoopMode::Loop) },
                { "PingPong", "Ping-Pong", static_cast<int64_t>(SplineFollowerComponent::LoopMode::PingPong) }
            });

            reg.RegisterEnum("SplineProfileKind", {
                { "SourceMesh", "Source Mesh", static_cast<int64_t>(SplineProfileKind::SourceMesh) },
                { "Ribbon",     "Ribbon",      static_cast<int64_t>(SplineProfileKind::Ribbon) },
                { "Tube",       "Tube",        static_cast<int64_t>(SplineProfileKind::Tube) },
                { "Box",        "Box",         static_cast<int64_t>(SplineProfileKind::Box) }
            });

            reg.RegisterEnum("SplineForwardAxis", {
                { "PosZ", "+Z", static_cast<int64_t>(SplineForwardAxis::PosZ) },
                { "NegZ", "-Z", static_cast<int64_t>(SplineForwardAxis::NegZ) },
                { "PosX", "+X", static_cast<int64_t>(SplineForwardAxis::PosX) },
                { "NegX", "-X", static_cast<int64_t>(SplineForwardAxis::NegX) },
                { "PosY", "+Y", static_cast<int64_t>(SplineForwardAxis::PosY) },
                { "NegY", "-Y", static_cast<int64_t>(SplineForwardAxis::NegY) }
            });

            reg.RegisterEnum("SplineMeshTileMode", {
                { "Stretch", "Stretch", static_cast<int64_t>(SplineMeshTileMode::Stretch) },
                { "Repeat",  "Repeat",  static_cast<int64_t>(SplineMeshTileMode::Repeat) }
            });

            reg.RegisterEnum("NavSpaceMode", {
                { "Mode3D",  "3D (Recast)",         static_cast<int64_t>(NavSpaceMode::Mode3D) },
                { "PlaneXY", "2D Plane XY (Clipper2)", static_cast<int64_t>(NavSpaceMode::PlaneXY) },
                { "PlaneXZ", "2.5D Plane XZ (Clipper2)", static_cast<int64_t>(NavSpaceMode::PlaneXZ) }
            });

            reg.RegisterEnum("NavObstacleShape", {
                { "Box",      "Box",      static_cast<int64_t>(NavObstacleComponent::ShapeKind::Box) },
                { "Cylinder", "Cylinder", static_cast<int64_t>(NavObstacleComponent::ShapeKind::Cylinder) }
            });

            reg.RegisterEnum("WorldStreamingTargetState", {
                { "Activated", "Activated", static_cast<int64_t>(WorldStreamingSourceComponent::TargetState::Activated) },
                { "Loaded",    "Loaded",    static_cast<int64_t>(WorldStreamingSourceComponent::TargetState::Loaded) }
            });

            reg.RegisterEnum("NetworkDormancyMode", {
                { "Awake",      "Awake",       static_cast<int64_t>(NetworkIdentityComponent::DormancyMode::Awake) },
                { "DormantAll", "Dormant All", static_cast<int64_t>(NetworkIdentityComponent::DormancyMode::DormantAll) },
                { "Initial",    "Initial",     static_cast<int64_t>(NetworkIdentityComponent::DormancyMode::Initial) }
            });

            const auto& attenEnum = reg.RegisterEnum("AudioAttenuation", {
                { "Inverse",       "Inverse",        static_cast<int64_t>(NoxAudio::AudioAttenuation::Inverse) },
                { "InverseSquare", "Inverse Square", static_cast<int64_t>(NoxAudio::AudioAttenuation::InverseSquare) },
                { "Linear",        "Linear",         static_cast<int64_t>(NoxAudio::AudioAttenuation::Linear) },
                { "None",          "None",           static_cast<int64_t>(NoxAudio::AudioAttenuation::None) }
            });

            const auto& spatEnum = reg.RegisterEnum("AudioSpatialization", {
                { "Default",  "Default",  static_cast<int64_t>(NoxAudio::AudioSpatialization::Default) },
                { "Panning",  "Panning",  static_cast<int64_t>(NoxAudio::AudioSpatialization::Panning) },
                { "Binaural", "Binaural", static_cast<int64_t>(NoxAudio::AudioSpatialization::Binaural) }
            });

            // Shared nested structs
            ReflectType<AudioSpatialSettings>("AudioSpatialSettings")
                .Field("MinDistance",    &AudioSpatialSettings::MinDistance).DisplayName("Min Distance (m)").Speed(0.1f).Range(0.01, 500.0)
                .Field("MaxDistance",    &AudioSpatialSettings::MaxDistance).DisplayName("Max Distance (m)").Speed(0.5f).Range(0.1, 2000.0)
                .Field("Attenuation",    &AudioSpatialSettings::Attenuation).Enum(&attenEnum)
                .Field("DopplerLevel",   &AudioSpatialSettings::DopplerLevel).DisplayName("Doppler Level").Speed(0.05f).Range(0.0, 5.0)
                .Field("Spatialization", &AudioSpatialSettings::Spatialization).Enum(&spatEnum)
                .Field("AirAbsorption",  &AudioSpatialSettings::AirAbsorption).DisplayName("Air Absorption")
                .Field("Occlusion",      &AudioSpatialSettings::Occlusion)
                .Field("SourceRadius",   &AudioSpatialSettings::SourceRadius).DisplayName("Source Radius (m)").Speed(0.05f).Range(0.0, 20.0)
                .Field("Reflections",    &AudioSpatialSettings::Reflections)
                .Field("Pathing",        &AudioSpatialSettings::Pathing);

            ReflectType<AcousticBakeSettings>("AcousticBakeSettings")
                .Field("Spacing",      &AcousticBakeSettings::Spacing).DisplayName("Probe Spacing (m)").Speed(0.25f).Range(0.5, 50.0)
                .Field("Height",       &AcousticBakeSettings::Height).DisplayName("Probe Height (m)").Speed(0.1f).Range(0.1, 10.0)
                .Field("Reverb",       &AcousticBakeSettings::Reverb)
                .Field("Pathing",      &AcousticBakeSettings::Pathing)
                .Field("Rays",         &AcousticBakeSettings::Rays).Range(256, 65536)
                .Field("Bounces",      &AcousticBakeSettings::Bounces).Range(1, 64)
                .Field("Duration",     &AcousticBakeSettings::Duration).DisplayName("Duration (s)").Speed(0.05f).Range(0.1, 10.0)
                .Field("VisSamples",   &AcousticBakeSettings::VisSamples).DisplayName("Visibility Samples").Range(1, 32)
                .Field("VisRadius",    &AcousticBakeSettings::VisRadius).DisplayName("Visibility Radius (m)").Speed(0.05f).Range(0.05, 10.0)
                .Field("VisThreshold", &AcousticBakeSettings::VisThreshold).DisplayName("Visibility Threshold").Speed(0.02f).Range(0.0, 1.0)
                .Field("VisRange",     &AcousticBakeSettings::VisRange).DisplayName("Visibility Range (m)").Speed(5.0f).Range(1.0, 10000.0)
                .Field("PathRange",    &AcousticBakeSettings::PathRange).DisplayName("Path Range (m)").Speed(5.0f).Range(1.0, 10000.0);

            ReflectType<PostProcessSettings>("PostProcessSettings")
                .Field("Bloom",                     &PostProcessSettings::Bloom)
                .Field("BloomIntensity",            &PostProcessSettings::BloomIntensity)
                .Field("BloomRadius",               &PostProcessSettings::BloomRadius)
                .Field("LensFlares",                &PostProcessSettings::LensFlares)
                .Field("DepthOfField",              &PostProcessSettings::DepthOfField)
                .Field("FocusDistanceMeters",       &PostProcessSettings::FocusDistanceMeters)
                .Field("FStop",                     &PostProcessSettings::FStop)
                .Field("MaxBlurPixels",             &PostProcessSettings::MaxBlurPixels)
                .Field("MotionBlur",                &PostProcessSettings::MotionBlur)
                .Field("MotionBlurShutter",         &PostProcessSettings::MotionBlurShutter)
                .Field("MotionBlurMaxPixels",       &PostProcessSettings::MotionBlurMaxPixels)
                .Field("Saturation",                &PostProcessSettings::Saturation)
                .Field("Contrast",                  &PostProcessSettings::Contrast)
                .Field("Vignette",                  &PostProcessSettings::Vignette)
                .Field("FilmGrain",                 &PostProcessSettings::FilmGrain)
                .Field("ChromaticAberration",       &PostProcessSettings::ChromaticAberration)
                .Field("Sharpen",                   &PostProcessSettings::Sharpen)
                .Field("LutPath",                   &PostProcessSettings::LutPath)
                .Field("LutStrength",               &PostProcessSettings::LutStrength)
                .Field("Outlines",                  &PostProcessSettings::Outlines)
                .Field("OutlineColor",              &PostProcessSettings::OutlineColor, FieldKind::Color3)
                .Field("OutlineThickness",          &PostProcessSettings::OutlineThickness)
                .Field("OutlineDepthSensitivity",   &PostProcessSettings::OutlineDepthSensitivity)
                .Field("OutlineNormalSensitivity",  &PostProcessSettings::OutlineNormalSensitivity)
                .Field("OutlineToonOnly",           &PostProcessSettings::OutlineToonOnly)
                .Field("OutlineFadeDistanceMeters", &PostProcessSettings::OutlineFadeDistanceMeters);
        }

        void RegisterLightingComponents()
        {
            auto& reg = TypeRegistry::Get();

            ReflectComponent<DirectionalLightComponent>("DirectionalLightComponent", "Directional Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",           &DirectionalLightComponent::Color, FieldKind::Color3).Animatable()
                .Field("Intensity",       &DirectionalLightComponent::Intensity).Speed(0.1f).Range(0.0, 100.0).Animatable()
                .Field("UseTemperature", &DirectionalLightComponent::UseTemperature).DisplayName("Use Temperature").RebuildsInspector()
                    .Tooltip("Multiply Color by a blackbody tint. Turning this off keeps the Kelvin value.")
                .Field("Temperature", &DirectionalLightComponent::Temperature).DisplayName("Temperature (K)").Speed(10.f).Range(1700.0, 12000.0)
                    .Format("{:.0f}").Tooltip("Color temperature in kelvin. Lower values are warmer.")
                    .VisibleIf([](const DirectionalLightComponent& light) { return light.UseTemperature; })
                .Field("AngularDiameter", &DirectionalLightComponent::AngularDiameter).DisplayName("Source Angle").Tooltip("Angular diameter in degrees. Larger angles soften ray-traced and PCSS shadows.").Speed(0.05f).Range(0.0, 20.0).Format("{:.4f}").Unit(FieldUnit::Degrees)
                .Field("CastShadows", &DirectionalLightComponent::CastShadows).DisplayName("Cast Shadows").RebuildsInspector()
                    .Tooltip("Allow this light to cast shadows when the renderer supports them.")
                .Field("ShadowSamples",   &DirectionalLightComponent::ShadowSamples).DisplayName("Shadow Samples").Tooltip("Samples for stochastic ray-traced shadows. Higher counts cost more.").Range(1.0, 16.0)
                    .VisibleIf([](const DirectionalLightComponent& light) { return light.CastShadows; })
                .Field("VolumetricScattering", &DirectionalLightComponent::VolumetricScattering).DisplayName("Volumetric Scattering Intensity").Speed(0.05f).Range(0.0, 100.0).Animatable()
                    .Tooltip("How much this light brightens volumetric fog. Zero lights surfaces only: right for a lamp close to the camera, such as a flashlight.");

            ReflectComponent<PointLightComponent>("PointLightComponent", "Point Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",         &PointLightComponent::Color, FieldKind::Color3).Animatable()
                .Field("Intensity",     &PointLightComponent::Intensity).Speed(0.5f).Range(0.0, 1000.0).Animatable()
                .Field("UseTemperature", &PointLightComponent::UseTemperature).DisplayName("Use Temperature").RebuildsInspector()
                    .Tooltip("Multiply Color by a blackbody tint. Turning this off keeps the Kelvin value.")
                .Field("Temperature", &PointLightComponent::Temperature).DisplayName("Temperature (K)").Speed(10.f).Range(1700.0, 12000.0)
                    .Format("{:.0f}").Tooltip("Color temperature in kelvin. Lower values are warmer.")
                    .VisibleIf([](const PointLightComponent& light) { return light.UseTemperature; })
                .Field("Range", &PointLightComponent::Range).DisplayName("Attenuation Radius").Unit(FieldUnit::Length).Animatable()
                    .Tooltip("Distance where the light fades out. Scales with the entity. Zero is unlimited.")
                .Field("Radius", &PointLightComponent::Radius).DisplayName("Source Radius").Unit(FieldUnit::Length)
                    .Tooltip("Emitter radius. The renderer uses at least one centimeter.")
                .Field("CastShadows", &PointLightComponent::CastShadows).DisplayName("Cast Shadows").RebuildsInspector()
                    .Tooltip("Allow the light to cast shadows when renderer shadows are enabled.")
                .Field("ShadowSamples", &PointLightComponent::ShadowSamples).DisplayName("Shadow Samples").Range(1.0, 16.0)
                    .Tooltip("Shadow rays per shaded pixel in deferred ray-traced lighting. More samples cost more.")
                    .VisibleIf([](const PointLightComponent& light) { return light.CastShadows; })
                .Field("VolumetricScattering", &PointLightComponent::VolumetricScattering).DisplayName("Volumetric Scattering Intensity").Speed(0.05f).Range(0.0, 100.0).Animatable()
                    .Tooltip("How much this light brightens volumetric fog. Zero lights surfaces only: right for a lamp close to the camera, such as a flashlight.");

            ReflectComponent<SpotLightComponent>("SpotLightComponent", "Spot Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",         &SpotLightComponent::Color, FieldKind::Color3).Animatable()
                .Field("Intensity",     &SpotLightComponent::Intensity).Speed(0.5f).Range(0.0, 1000.0).Animatable()
                .Field("UseTemperature", &SpotLightComponent::UseTemperature).DisplayName("Use Temperature").RebuildsInspector()
                    .Tooltip("Multiply Color by a blackbody tint. Turning this off keeps the Kelvin value.")
                .Field("Temperature", &SpotLightComponent::Temperature).DisplayName("Temperature (K)").Speed(10.f).Range(1700.0, 12000.0)
                    .Format("{:.0f}").Tooltip("Color temperature in kelvin. Lower values are warmer.")
                    .VisibleIf([](const SpotLightComponent& light) { return light.UseTemperature; })
                .Field("Range", &SpotLightComponent::Range).DisplayName("Attenuation Radius").Unit(FieldUnit::Length).Animatable()
                    .Tooltip("Distance where the light fades out. Scales with the entity. Zero is unlimited.")
                .Field("InnerAngle",    &SpotLightComponent::InnerAngle)
                    .DisplayName("Inner Cone Angle").Tooltip("Half-angle in degrees at full brightness. Raising it past the outer angle pushes that angle out.").Speed(0.5f).Range(0.0, 89.0).Format("{:.1f}").Unit(FieldUnit::Degrees).Animatable()
                    .OnChanged([](SpotLightComponent& c) { c.OuterAngle = std::max(c.OuterAngle, c.InnerAngle); })
                .Field("OuterAngle",    &SpotLightComponent::OuterAngle)
                    .DisplayName("Outer Cone Angle").Tooltip("Half-angle in degrees at the edge of the beam. Lowering it below the inner angle pulls that angle in.").Speed(0.5f).Range(0.0, 89.0).Format("{:.1f}").Unit(FieldUnit::Degrees).Animatable()
                    .OnChanged([](SpotLightComponent& c) { c.InnerAngle = std::min(c.InnerAngle, c.OuterAngle); })
                .Field("Radius", &SpotLightComponent::Radius).DisplayName("Source Radius").Unit(FieldUnit::Length)
                    .Tooltip("Emitter radius. The renderer uses at least one centimeter.")
                .Field("CastShadows", &SpotLightComponent::CastShadows).DisplayName("Cast Shadows").RebuildsInspector()
                    .Tooltip("Allow the light to cast shadows when renderer shadows are enabled.")
                .Field("ShadowSamples", &SpotLightComponent::ShadowSamples).DisplayName("Shadow Samples").Range(1.0, 16.0)
                    .Tooltip("Shadow rays per shaded pixel in deferred ray-traced lighting. More samples cost more.")
                    .VisibleIf([](const SpotLightComponent& light) { return light.CastShadows; })
                .Field("VolumetricScattering", &SpotLightComponent::VolumetricScattering).DisplayName("Volumetric Scattering Intensity").Speed(0.05f).Range(0.0, 100.0).Animatable()
                    .Tooltip("How much this light brightens volumetric fog. Zero lights surfaces only: right for a lamp close to the camera, such as a flashlight.");

            ReflectComponent<RectLightComponent>("RectLightComponent", "Rect Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",     &RectLightComponent::Color, FieldKind::Color3).Animatable()
                .Field("Intensity", &RectLightComponent::Intensity).Speed(0.25f).Range(0.0, 10000.0).Animatable()
                .Field("UseTemperature", &RectLightComponent::UseTemperature).DisplayName("Use Temperature").RebuildsInspector()
                    .Tooltip("Multiply Color by a blackbody tint. Turning this off keeps the Kelvin value.")
                .Field("Temperature", &RectLightComponent::Temperature).DisplayName("Temperature (K)").Speed(10.f).Range(1700.0, 12000.0)
                    .Format("{:.0f}").Tooltip("Color temperature in kelvin. Lower values are warmer.")
                    .VisibleIf([](const RectLightComponent& light) { return light.UseTemperature; })
                .Field("Width", &RectLightComponent::Width).DisplayName("Source Width").Unit(FieldUnit::Length).Animatable()
                    .Tooltip("Width along local X. Zero disables emission.")
                .Field("Height", &RectLightComponent::Height).DisplayName("Source Height").Unit(FieldUnit::Length).Animatable()
                    .Tooltip("Height along local Y. Zero disables emission.")
                .Field("Range", &RectLightComponent::Range).DisplayName("Attenuation Radius").Unit(FieldUnit::Length).Animatable()
                    .Tooltip("Distance at which the light fades out. Zero means unlimited.")
                .Field("CastShadows", &RectLightComponent::CastShadows).DisplayName("Cast Shadows").RebuildsInspector()
                    .Tooltip("Allow the light to cast shadows when renderer shadows are enabled.");

            ReflectComponent<DiscLightComponent>("DiscLightComponent", "Disc Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",     &DiscLightComponent::Color, FieldKind::Color3).Animatable()
                .Field("Intensity", &DiscLightComponent::Intensity).Speed(0.25f).Range(0.0, 10000.0).Animatable()
                .Field("UseTemperature", &DiscLightComponent::UseTemperature).DisplayName("Use Temperature").RebuildsInspector()
                    .Tooltip("Multiply Color by a blackbody tint. Turning this off keeps the Kelvin value.")
                .Field("Temperature", &DiscLightComponent::Temperature).DisplayName("Temperature (K)").Speed(10.f).Range(1700.0, 12000.0)
                    .Format("{:.0f}").Tooltip("Color temperature in kelvin. Lower values are warmer.")
                    .VisibleIf([](const DiscLightComponent& light) { return light.UseTemperature; })
                .Field("Radius", &DiscLightComponent::Radius).DisplayName("Source Radius").Unit(FieldUnit::Length).Animatable()
                    .Tooltip("Radius in the local XY plane. The larger axis scale applies. Zero disables emission.")
                .Field("Range", &DiscLightComponent::Range).DisplayName("Attenuation Radius").Unit(FieldUnit::Length).Animatable()
                    .Tooltip("Distance at which the light fades out. Zero means unlimited.")
                .Field("CastShadows", &DiscLightComponent::CastShadows).DisplayName("Cast Shadows").RebuildsInspector()
                    .Tooltip("Allow the light to cast shadows when renderer shadows are enabled.");

            auto sceneCapture = [](const ReflectionProbeComponent& c) { return c.Source == ReflectionProbeSource::CapturedScene; };
            auto suppliedCube = [](const ReflectionProbeComponent& c) { return c.Source == ReflectionProbeSource::SpecifiedCubemap; };
            ReflectComponent<ReflectionProbeComponent>("ReflectionProbeComponent", "Reflection Probe", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Extents",       &ReflectionProbeComponent::Extents).Unit(FieldUnit::Length).Tooltip("Half size on each local axis. The viewport shows the scaled box.")
                .Field("BlendDistance", &ReflectionProbeComponent::BlendDistance).DisplayName("Blend Distance").Unit(FieldUnit::Length).Tooltip("Fade inward from each box face.")
                .Field("Intensity",     &ReflectionProbeComponent::Intensity).Speed(0.02f).Range(0.0, 16.0).Animatable()
                .Field("Source", &ReflectionProbeComponent::Source).Enum(reg.FindEnum("ReflectionProbeSource")).RebuildsInspector()
                .Field("CaptureOffset", &ReflectionProbeComponent::CaptureOffset).DisplayName("Offset").Unit(FieldUnit::Length).VisibleIf(sceneCapture)
                    .Tooltip("Capture position relative to the box center, in local space.")
                .Field("Resolution", &ReflectionProbeComponent::Resolution).Enum(reg.FindEnum("ReflectionProbeResolution")).VisibleIf(sceneCapture)
                    .Tooltip("Pixels per face. Also sets the filtered output resolution when switching to a supplied map.")
                .Field("CubemapPath", &ReflectionProbeComponent::CubemapPath).DisplayName("Cubemap").VisibleIf(suppliedCube).RebuildsInspector()
                    .Tooltip("Select a DDS cubemap or an HDR panorama in the project Assets folder.")
                .Field("CubemapRotation", &ReflectionProbeComponent::CubemapRotation).DisplayName("Rotation").VisibleIf(suppliedCube)
                    .Speed(.5f).Format("{:.2f}").Tooltip("Degrees around the world Y axis.");

            ReflectComponent<IrradianceVolumeComponent>("IrradianceVolumeComponent", "Irradiance Volume", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Extents",      &IrradianceVolumeComponent::Extents).Unit(FieldUnit::Length)
                .Field("ProbeSpacing", &IrradianceVolumeComponent::ProbeSpacing).DisplayName("Probe Spacing").Unit(FieldUnit::Length)
                .Field("Intensity",    &IrradianceVolumeComponent::Intensity).Speed(0.02f).Range(0.0, 16.0).Animatable();

            auto isTex = [](const EnvironmentLightComponent& c) { return c.Source == EnvironmentSource::Texture; };
            auto isSky = [](const EnvironmentLightComponent& c) { return c.Source == EnvironmentSource::ProceduralSky; };
            auto isSkyClouds = [](const EnvironmentLightComponent& c) { return c.Source == EnvironmentSource::ProceduralSky && c.Clouds; };
            auto hasFog = [](const EnvironmentLightComponent& c) { return c.HeightFog; };

            ReflectComponent<EnvironmentLightComponent>("EnvironmentLightComponent", "Environment Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",                &EnvironmentLightComponent::Enabled)
                .Field("RadianceScale",          &EnvironmentLightComponent::RadianceScale).DisplayName("Radiance Scale").Speed(0.02f).Animatable()
                .Field("Source",                 &EnvironmentLightComponent::Source).Enum(reg.FindEnum("EnvironmentSource")).RebuildsInspector()
                .Field("TexturePath",            &EnvironmentLightComponent::TexturePath).DisplayName("Texture Path").Placeholder("assets/env.hdr").VisibleIf(isTex)
                .Field("Rotation",               &EnvironmentLightComponent::Rotation).Speed(0.02f).Animatable().VisibleIf(isTex)
                .Field("RayleighScale",          &EnvironmentLightComponent::RayleighScale).DisplayName("Rayleigh Scale").Speed(0.02f).Range(0.0, 10.0).Animatable().VisibleIf(isSky)
                .Field("MieScale",               &EnvironmentLightComponent::MieScale).DisplayName("Mie Scale").Speed(0.02f).Range(0.0, 10.0).Animatable().VisibleIf(isSky)
                .Field("OzoneScale",             &EnvironmentLightComponent::OzoneScale).DisplayName("Ozone Scale").Speed(0.02f).Range(0.0, 10.0).VisibleIf(isSky)
                .Field("MieAnisotropy",          &EnvironmentLightComponent::MieAnisotropy).DisplayName("Mie Anisotropy").Range(0.0, 0.99).Slider().VisibleIf(isSky)
                .Field("GroundAlbedo",           &EnvironmentLightComponent::GroundAlbedo, FieldKind::Color3).DisplayName("Ground Albedo").VisibleIf(isSky)
                .Field("AltitudeKm",             &EnvironmentLightComponent::AltitudeKm).Hidden()
                .Field("AerialPerspectiveScale", &EnvironmentLightComponent::AerialPerspectiveScale).Hidden()
                .Field("Clouds",                 &EnvironmentLightComponent::Clouds).DisplayName("Volumetric Clouds").RebuildsInspector().VisibleIf(isSky)
                .Field("CloudCoverage",          &EnvironmentLightComponent::CloudCoverage).DisplayName("Cloud Coverage").Range(0.0, 1.0).Slider().Animatable().VisibleIf(isSkyClouds)
                .Field("CloudDensity",           &EnvironmentLightComponent::CloudDensity).DisplayName("Cloud Density").Speed(0.02f).Range(0.0, 10.0).Animatable().VisibleIf(isSkyClouds)
                .Field("CloudBottomKm",          &EnvironmentLightComponent::CloudBottomKm).Hidden()
                .Field("CloudThicknessKm",       &EnvironmentLightComponent::CloudThicknessKm).Hidden()
                .Field("CloudScaleKm",           &EnvironmentLightComponent::CloudScaleKm).Hidden()
                .Field("CloudOffsetKm",          &EnvironmentLightComponent::CloudOffsetKm).Hidden()
                .Field("CloudWind",              &EnvironmentLightComponent::CloudWind).Hidden()
                .Field("SunThroughAtmosphere",   &EnvironmentLightComponent::SunThroughAtmosphere).Hidden()
                .Field("Moon",                   &EnvironmentLightComponent::Moon).VisibleIf(isSky)
                .Field("MoonIntensity",          &EnvironmentLightComponent::MoonIntensity).Hidden()
                .Field("MoonColor",              &EnvironmentLightComponent::MoonColor, FieldKind::Color3).Hidden()
                .Field("MoonAngularDiameter",    &EnvironmentLightComponent::MoonAngularDiameter).Hidden()
                .Field("MoonOppositeSun",        &EnvironmentLightComponent::MoonOppositeSun).Hidden()
                .Field("MoonElevation",          &EnvironmentLightComponent::MoonElevation).Hidden()
                .Field("MoonAzimuth",            &EnvironmentLightComponent::MoonAzimuth).Hidden()
                .Field("Stars",                  &EnvironmentLightComponent::Stars).VisibleIf(isSky)
                .Field("StarIntensity",          &EnvironmentLightComponent::StarIntensity).Hidden()
                .Field("HeightFog",              &EnvironmentLightComponent::HeightFog).DisplayName("Height Fog").RebuildsInspector()
                .Field("FogDensity",             &EnvironmentLightComponent::FogDensity).DisplayName("Fog Density").Speed(0.02f).Range(0.0, 1000.0).Animatable().VisibleIf(hasFog)
                .Field("FogHeightFalloff",       &EnvironmentLightComponent::FogHeightFalloff).DisplayName("Height Falloff").Speed(0.05f).Range(0.0, 1000.0).VisibleIf(hasFog)
                .Field("FogHeight",              &EnvironmentLightComponent::FogHeight).DisplayName("Fog Height").Unit(FieldUnit::Length).Animatable().VisibleIf(hasFog)
                .Field("FogStartDistance",       &EnvironmentLightComponent::FogStartDistance).DisplayName("Start Distance").Unit(FieldUnit::Length).VisibleIf(hasFog)
                .Field("FogMaxOpacity",          &EnvironmentLightComponent::FogMaxOpacity).DisplayName("Max Opacity").Range(0.0, 1.0).Slider().Animatable().VisibleIf(hasFog)
                .Field("FogFromEnvironment",     &EnvironmentLightComponent::FogFromEnvironment).DisplayName("Color From Sky").VisibleIf(hasFog)
                .Field("FogColor",               &EnvironmentLightComponent::FogColor, FieldKind::Color3).DisplayName("Fog Color").Animatable().VisibleIf(hasFog)
                .Field("FogSunScattering",       &EnvironmentLightComponent::FogSunScattering).DisplayName("Sun Glow").Speed(0.002f).Range(0.0, 10.0).VisibleIf(hasFog)
                .Field("FogSunExponent",         &EnvironmentLightComponent::FogSunExponent).Hidden()
                .OnPostDeserialize([](EnvironmentLightComponent& c, const YAML::Node&, uint32_t)
                {
                    // Scenes saved with the old default (0.03, far too bright a night) take the new one.
                    if (c.MoonIntensity == 0.03f)
                        c.MoonIntensity = EnvironmentLightComponent{}.MoonIntensity;
                });
        }

        void RegisterRenderingComponents()
        {
            auto& reg = TypeRegistry::Get();
            const EnumDesc* blendEnum = reg.FindEnum("ParticleBlend");

            ReflectComponent<SpriteRendererComponent>("SpriteRendererComponent", "Sprite Renderer", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",         &SpriteRendererComponent::Color, FieldKind::Color4).Animatable()
                .Field("TextureHandle", &SpriteRendererComponent::Texture).Alias("Texture").DisplayName("Texture").AssetTypes({ AssetType::Texture2D })
                .Field("TilingFactor",  &SpriteRendererComponent::TilingFactor).DisplayName("Tiling").Speed(0.05f).Range(0.01, 100.0)
                .Field("PixelsPerUnit", &SpriteRendererComponent::PixelsPerUnit).DisplayName("Pixels Per Unit (0: 1 x 1 quad)").Speed(0.1f).Range(0.0, 4096.0)
                .Field("RegionEnabled", &SpriteRendererComponent::RegionEnabled).DisplayName("Region").RebuildsInspector()
                .Field("RegionRect",    &SpriteRendererComponent::RegionRect).DisplayName("Region (x, y, w, h)").Speed(1.0f).VisibleIf([](const SpriteRendererComponent& c) { return c.RegionEnabled; })
                .Field("HFrames",       &SpriteRendererComponent::HFrames).DisplayName("Columns").Range(1.0, 1024.0)
                .Field("VFrames",       &SpriteRendererComponent::VFrames).DisplayName("Rows").Range(1.0, 1024.0)
                .Field("Frame",         &SpriteRendererComponent::Frame).Min(0.0).Animatable()
                .Field("FlipH",         &SpriteRendererComponent::FlipH).DisplayName("Flip Horizontal")
                .Field("FlipV",         &SpriteRendererComponent::FlipV).DisplayName("Flip Vertical")
                .Field("Pivot",         &SpriteRendererComponent::Pivot).Speed(0.01f)
                .Field("DrawMode",      &SpriteRendererComponent::DrawMode).DisplayName("Draw Mode").Enum(reg.FindEnum("SpriteDrawMode")).RebuildsInspector()
                .Field("DrawSize",      &SpriteRendererComponent::DrawSize).DisplayName("Draw Size").Speed(0.5f).VisibleIf([](const SpriteRendererComponent& c) { return c.DrawMode != SpriteDrawMode::Simple; })
                .Field("SliceBorder",   &SpriteRendererComponent::SliceBorder).DisplayName("Border (l, t, r, b)").Speed(1.0f).VisibleIf([](const SpriteRendererComponent& c) { return c.DrawMode == SpriteDrawMode::Sliced; })
                .Field("Filter",        &SpriteRendererComponent::Filter).Enum(reg.FindEnum("SpriteFilter"))
                .Field("Blend",         &SpriteRendererComponent::Blend).Enum(reg.FindEnum("SpriteBlend"))
                .Field("Unlit",         &SpriteRendererComponent::Unlit)
                .Field("SortingLayer",  &SpriteRendererComponent::SortingLayer).DisplayName("Sorting Layer").Range(-16.0, 15.0)
                .Field("OrderInLayer",  &SpriteRendererComponent::OrderInLayer).DisplayName("Order In Layer")
                .Field("YSort",         &SpriteRendererComponent::YSort).DisplayName("Sort By Y").RebuildsInspector()
                .Field("YSortOffset",   &SpriteRendererComponent::YSortOffset).DisplayName("Sort Offset Y").Speed(0.1f).VisibleIf([](const SpriteRendererComponent& c) { return c.YSort; })
                .Field("FlashColor",    &SpriteRendererComponent::FlashColor, FieldKind::Color4).DisplayName("Flash Color").Animatable();

            ReflectComponent<CircleRendererComponent>("CircleRendererComponent", "Circle Renderer", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",     &CircleRendererComponent::Color, FieldKind::Color4).Animatable()
                .Field("Thickness", &CircleRendererComponent::Thickness).Range(0.0, 1.0).Slider()
                .Field("Fade",      &CircleRendererComponent::Fade).Speed(0.001f).Range(0.0, 1.0)
                .Field("Unlit",        &CircleRendererComponent::Unlit)
                .Field("SortingLayer", &CircleRendererComponent::SortingLayer).DisplayName("Sorting Layer").Range(-16.0, 15.0)
                .Field("OrderInLayer", &CircleRendererComponent::OrderInLayer).DisplayName("Order In Layer");

            ReflectComponent<TrailRendererComponent>("TrailRendererComponent", "Trail Renderer", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Emitting",          &TrailRendererComponent::Emitting)
                .Field("Lifetime",          &TrailRendererComponent::Lifetime).DisplayName("Lifetime (s)").Speed(0.05f).Range(0.02, 30.0)
                .Field("MinVertexDistance", &TrailRendererComponent::MinVertexDistance).DisplayName("Min Vertex Distance (m)").Speed(0.01f).Range(0.005, 5.0)
                .Field("WidthStart",        &TrailRendererComponent::WidthStart).DisplayName("Width Start (m)").Speed(0.02f).Range(0.005, 20.0).Animatable()
                .Field("WidthEnd",          &TrailRendererComponent::WidthEnd).DisplayName("Width End (m)").Speed(0.02f).Range(0.0, 20.0).Animatable()
                .Field("ColorStart",        &TrailRendererComponent::ColorStart, FieldKind::Color4).DisplayName("Color Start").Animatable()
                .Field("ColorEnd",          &TrailRendererComponent::ColorEnd, FieldKind::Color4).DisplayName("Color End").Animatable()
                .Field("Intensity",         &TrailRendererComponent::Intensity).DisplayName("Intensity (HDR)").Speed(0.1f).Range(0.0, 50.0).Animatable()
                .Field("Blend",             &TrailRendererComponent::Blend).Enum(blendEnum)
                .Field("SoftEdges",         &TrailRendererComponent::SoftEdges).DisplayName("Soft Edges")
                .Field("SoftDistance",      &TrailRendererComponent::SoftDistance).DisplayName("Soft Distance (m)").Speed(0.02f).Range(0.0, 5.0)
                .Field("TextureTileU",      &TrailRendererComponent::TextureTileU).DisplayName("UV Tile U").Speed(0.1f).Range(0.05, 50.0)
                .Field("TextureScrollU",    &TrailRendererComponent::TextureScrollU).DisplayName("UV Scroll U").Speed(0.1f).Range(-50.0, 50.0)
                .Field("Texture",           &TrailRendererComponent::Texture).AssetTypes({ AssetType::Texture2D }, "Glow Core");

            ReflectComponent<BeamRendererComponent>("BeamRendererComponent", "Beam Renderer", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",        &BeamRendererComponent::Enabled)
                .Field("TargetOffset",   &BeamRendererComponent::TargetOffset).DisplayName("Target Offset (m)").Speed(0.1f).Animatable()
                .Field("TargetEntity",   &BeamRendererComponent::TargetEntity).Hidden()
                .Field("LocalTarget",    &BeamRendererComponent::LocalTarget).DisplayName("Local Target")
                .Field("Segments",       &BeamRendererComponent::Segments).Range(4.0, 128.0)
                .Field("WidthStart",     &BeamRendererComponent::WidthStart).DisplayName("Width Start (m)").Speed(0.01f).Range(0.005, 10.0).Animatable()
                .Field("WidthEnd",       &BeamRendererComponent::WidthEnd).DisplayName("Width End (m)").Speed(0.01f).Range(0.005, 10.0).Animatable()
                .Field("NoiseAmplitude", &BeamRendererComponent::NoiseAmplitude).DisplayName("Noise Amplitude (m)").Speed(0.02f).Range(0.0, 10.0).Animatable()
                .Field("NoiseFrequency", &BeamRendererComponent::NoiseFrequency).DisplayName("Noise Frequency").Speed(0.1f).Range(0.1, 20.0)
                .Field("NoiseSpeed",     &BeamRendererComponent::NoiseSpeed).DisplayName("Noise Speed").Speed(0.5f).Range(0.0, 60.0)
                .Field("ColorStart",     &BeamRendererComponent::ColorStart, FieldKind::Color4).DisplayName("Color Start").Animatable()
                .Field("ColorEnd",       &BeamRendererComponent::ColorEnd, FieldKind::Color4).DisplayName("Color End").Animatable()
                .Field("Intensity",      &BeamRendererComponent::Intensity).DisplayName("Intensity (HDR)").Speed(0.1f).Range(0.0, 50.0).Animatable()
                .Field("Blend",          &BeamRendererComponent::Blend).Enum(blendEnum)
                .Field("TextureTileU",   &BeamRendererComponent::TextureTileU).DisplayName("UV Tile U").Speed(0.1f).Range(0.05, 50.0)
                .Field("TextureScrollU", &BeamRendererComponent::TextureScrollU).DisplayName("UV Scroll U").Speed(0.1f).Range(-50.0, 50.0)
                .Field("Texture",        &BeamRendererComponent::Texture).AssetTypes({ AssetType::Texture2D }, "Electric Core");

            ReflectComponent<DecalComponent>("DecalComponent", "Projected Decal", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",           &DecalComponent::Enabled)
                .Field("Size",              &DecalComponent::Size).DisplayName("Size (m)").Speed(0.1f)
                .Field("Color",             &DecalComponent::Color, FieldKind::Color4).Animatable()
                .Field("EmissiveIntensity", &DecalComponent::EmissiveIntensity).DisplayName("Emissive Intensity").Speed(0.1f).Range(0.0, 50.0).Animatable()
                .Field("Blend",             &DecalComponent::Blend).Enum(blendEnum)
                .Field("NormalFade",        &DecalComponent::NormalFade).DisplayName("Normal Fade").Speed(0.02f).Range(0.0, 1.0)
                .Field("EdgeFade",          &DecalComponent::EdgeFade).DisplayName("Edge Fade").Speed(0.02f).Range(0.0, 0.5)
                .Field("Texture",           &DecalComponent::Texture).AssetTypes({ AssetType::Texture2D }, "Arcane Rune");

            ReflectComponent<DistortionComponent>("DistortionComponent", "Screen-Space Distortion", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",             &DistortionComponent::Enabled)
                .Field("Mode",                &DistortionComponent::Mode).Enum(reg.FindEnum("DistortionMode"))
                .Field("Radius",              &DistortionComponent::Radius).DisplayName("Radius (m)").Speed(0.1f).Range(0.05, 100.0).Animatable()
                .Field("Strength",            &DistortionComponent::Strength).Speed(0.002f).Range(0.0, 0.3).Animatable()
                .Field("RingWidth",           &DistortionComponent::RingWidth).DisplayName("Ring Width").Speed(0.02f).Range(0.04, 1.0).Animatable()
                .Field("Speed",               &DistortionComponent::Speed).Speed(0.05f).Range(0.0, 20.0)
                .Field("ChromaticAberration", &DistortionComponent::ChromaticAberration).DisplayName("Chromatic Aberration").Speed(0.02f).Range(0.0, 1.0)
                .Field("RimTint",             &DistortionComponent::RimTint, FieldKind::Color4).DisplayName("Rim Tint").Animatable()
                .Field("CameraFacing",        &DistortionComponent::CameraFacing).DisplayName("Camera Facing");

            ReflectComponent<VolumeComponent>("VolumeComponent", "Heterogeneous Volume", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",              &VolumeComponent::Enabled)
                .Field("Volume",               &VolumeComponent::Volume).DisplayName("Volume (.nvdb / .vdb)").AssetTypes({ AssetType::Volume }, "Procedural Vortex")
                    .OnChanged([](VolumeComponent& c) { c.CurrentTime = 0.0f; })
                .Field("Playing",              &VolumeComponent::Playing)
                .Field("Looping",              &VolumeComponent::Looping)
                .Field("PlaybackSpeed",        &VolumeComponent::PlaybackSpeed).DisplayName("Playback Speed").Speed(0.05f).Range(0.0, 10.0)
                .Field("BoundsScale",          &VolumeComponent::BoundsScale).DisplayName("Bounds Scale").Speed(0.1f)
                .Field("DensityScale",         &VolumeComponent::DensityScale).DisplayName("Density Scale").Speed(0.1f).Range(0.0, 50.0).Animatable()
                .Field("Albedo",               &VolumeComponent::Albedo, FieldKind::Color3).DisplayName("Smoke Albedo").Animatable()
                .Field("Anisotropy",           &VolumeComponent::Anisotropy).DisplayName("Anisotropy (g)").Speed(0.02f).Range(-0.9, 0.9)
                .Field("EmissionScale",        &VolumeComponent::EmissionScale).DisplayName("Emission Scale (HDR)").Speed(0.2f).Range(0.0, 100.0).Animatable()
                .Field("BlackbodyTemperature", &VolumeComponent::BlackbodyTemperature).DisplayName("Blackbody Temp (K)").Speed(50.0f).Range(800.0, 6500.0).Animatable()
                .Field("AmbientStrength",      &VolumeComponent::AmbientStrength).DisplayName("Ambient Strength").Speed(0.02f).Range(0.0, 5.0)
                .Field("StepCount",            &VolumeComponent::StepCount).DisplayName("Ray-March Steps").Range(16.0, 192.0)
                .Field("ShadowSteps",          &VolumeComponent::ShadowSteps).DisplayName("Shadow Steps").Range(0.0, 16.0);

            ReflectComponent<LocalFogVolumeComponent>("LocalFogVolumeComponent", "Local Fog Volume", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",           &LocalFogVolumeComponent::Enabled)
                .Field("Shape",             &LocalFogVolumeComponent::Shape).Enum(reg.FindEnum("LocalFogShape"))
                .Field("Extents",           &LocalFogVolumeComponent::Extents).DisplayName("Extents (m)").Speed(0.1f)
                .Field("Density",           &LocalFogVolumeComponent::Density).Speed(0.02f).Range(0.0, 10.0).Animatable()
                .Field("Albedo",            &LocalFogVolumeComponent::Albedo, FieldKind::Color3).Animatable()
                .Field("EmissiveColor",     &LocalFogVolumeComponent::EmissiveColor, FieldKind::Color3).DisplayName("Emissive Color").Animatable()
                .Field("EmissiveIntensity", &LocalFogVolumeComponent::EmissiveIntensity).DisplayName("Emissive Intensity").Speed(0.05f).Range(0.0, 50.0).Animatable()
                .Field("EdgeFalloff",       &LocalFogVolumeComponent::EdgeFalloff).DisplayName("Edge Falloff").Speed(0.02f).Range(0.01, 1.0)
                .Field("NoiseStrength",     &LocalFogVolumeComponent::NoiseStrength).DisplayName("Noise Strength").Speed(0.02f).Range(0.0, 1.0)
                .Field("NoiseScale",        &LocalFogVolumeComponent::NoiseScale).DisplayName("Noise Scale").Speed(0.05f).Range(0.01, 10.0)
                .Field("NoiseSpeed",        &LocalFogVolumeComponent::NoiseSpeed).DisplayName("Noise Speed").Speed(0.05f).Range(0.0, 10.0);

            ReflectComponent<WaterComponent>("WaterComponent", "Water", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",      &WaterComponent::Enabled)
                    .Tooltip("Water below this entity's height. Its surface is a mesh of your own, for example a see-through plane at the same height")
                .Field("Size",         &WaterComponent::Size)
                    .DisplayName("Size (m)").Speed(1.0f).Range(0.0, 100000.0)
                    .Tooltip("How far the water reaches in x and z, around the entity. 0: without an end")
                .Field("Depth",        &WaterComponent::Depth)
                    .DisplayName("Depth (m)").Speed(0.1f).Range(0.0, 11000.0)
                    .Tooltip("How far down the water goes. 0: without an end")
                .Field("Color",        &WaterComponent::Color, FieldKind::Color3).Animatable()
                    .Tooltip("What white light has become after Visibility metres of this water")
                .Field("Visibility",   &WaterComponent::Visibility)
                    .DisplayName("Visibility (m)").Speed(0.1f).Range(0.1, 200.0).Animatable()
                    .Tooltip("After how many metres of water white light has become Color: small for murky water, large for clear")
                .Field("ScatterColor", &WaterComponent::ScatterColor, FieldKind::Color3).DisplayName("Haze Color").Animatable()
                    .Tooltip("The light the water itself sends back: what you see where nothing else is in sight")
                .Field("Caustics",     &WaterComponent::Caustics).Speed(0.02f).Range(0.0, 2.0).Animatable()
                    .Tooltip("How strongly the waves bundle the sunlight into moving lines on what lies in the water");

            ReflectComponent<VoxelWorldComponent>("VoxelWorldComponent", "Voxel World", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",         &VoxelWorldComponent::Enabled)
                    .Tooltip("Draw this voxel world (a scene draws its first enabled one)")
                .Field("VoxelSize",       &VoxelWorldComponent::VoxelSize)
                    .DisplayName("Voxel Size (m)").Speed(0.01f).Range(0.05, 1.0).Format("{:.2f}")
                    .Tooltip("The edge of one voxel in metres: 0.1 for tiny voxels, 0.5 - 1 for block worlds")
                .Field("Seed",            &VoxelWorldComponent::Seed)
                    .Tooltip("The terrain's random seed: the same seed makes the same world")
                .Field("GenerateTerrain", &VoxelWorldComponent::GenerateTerrain)
                    .DisplayName("Generate Terrain")
                    .Tooltip("Make land from the seed; off: only the stamped model")
                .Field("Generator",       &VoxelWorldComponent::Generator)
                    .DisplayName("World Generator").AssetTypes({ AssetType::VoxelWorldGenerator }).RebuildsInspector()
                    .SerializeIf([](const VoxelWorldComponent& c) { return c.Generator != 0; })
                    .Tooltip("What the land is made of: biomes, colours, trees, landmarks, ores. None: the default terrain (grass, dirt, "
                             "stone, iron ore, caves)")
                .Field("RegionRadius",    &VoxelWorldComponent::RegionRadius)
                    .DisplayName("Region Radius (chunks)").Range(1.0, 32.0)
                    .Tooltip("Chunks of 64 voxels generated around the world origin in X and Z (4: 8 x 8 chunks)")
                .Field("StampModel",      &VoxelWorldComponent::StampModel)
                    .DisplayName("Stamp Model (.vox)").AssetTypes({ AssetType::StaticMesh, AssetType::Mesh, AssetType::MeshSource }).RebuildsInspector()
                .Field("StampPosition",   &VoxelWorldComponent::StampPosition)
                    .DisplayName("Stamp Position (voxels)")
                    .Tooltip("Where the model's bottom centre goes, in voxels from the world origin")
                .Field("StampOnTerrain",  &VoxelWorldComponent::StampOnTerrain)
                    .DisplayName("Stamp On Terrain")
                    .Tooltip("Stamp Position Y counts from the terrain's surface")
                .Field("StampFootstepSurface", &VoxelWorldComponent::StampFootstepSurface)
                    .DisplayName("Stamp Footstep Surface").Placeholder("Default")
                    .Tooltip("The footstep and impact sound surface of the stamped model's voxels: a Physical Surface name from Project "
                             "Settings (e.g. Wood, Metal). Empty: Default")
                    .SerializeIf([](const VoxelWorldComponent& c) { return !c.StampFootstepSurface.empty(); })
                .Field("CornerOcclusion", &VoxelWorldComponent::CornerOcclusion)
                    .DisplayName("Corner Occlusion").Range(0.0, 1.0).Slider()
                    .Tooltip("The block look: each voxel face darkens towards its edges and corners where solid voxels stand next to it, in "
                             "the ambient and indirect light (0: off, 1: a corner between two solid neighbours black). Brick Boxes, "
                             "Compute Rays and Chunk Meshes")
                .Field("TracedOcclusion", &VoxelWorldComponent::TracedOcclusion)
                    .DisplayName("Traced Occlusion").Range(0.0, 1.0).Slider()
                    .Tooltip("Deeper shade in gaps, under leaves and between plants, on top of Corner Occlusion: short rays through the voxels "
                             "from every block corner (0: off). It stays on the blocks when the camera moves. Brick Boxes")
                .Field("OcclusionDistance", &VoxelWorldComponent::OcclusionDistance)
                    .DisplayName("Occlusion Distance (m)").Range(0.1, 4.0)
                    .Tooltip("How far Traced Occlusion looks for voxels that take light away. Longer: wider, softer shade, and slower")
                .Field("ScreenSpaceOcclusion", &VoxelWorldComponent::ScreenSpaceOcclusion)
                    .DisplayName("Screen-Space AO")
                    .Tooltip("Classic SSAO or GTAO darkens the voxels too, on top of Corner Occlusion: deeper gaps, but the dark places shift "
                             "on the blocks as the camera moves. Off: only Corner Occlusion, which stays still. Meshes always keep it")
                .Field("FallingPieces",   &VoxelWorldComponent::FallingPieces)
                    .DisplayName("Falling Pieces")
                    .Tooltip("In Play: a dig takes out what it leaves unconnected to the ground (a pillar cut at its foot, an overhang dug "
                             "free) and drops it as a physics body that can be dug further. Multiplayer: the server's pieces, the same in "
                             "every window")
                .Field("MaxPieceVoxels",  &VoxelWorldComponent::MaxPieceVoxels)
                    .DisplayName("Max Piece Voxels").Range(1.0, 1000000.0)
                    .Tooltip("The largest group of voxels that can fall: a larger one counts as attached (cave ceilings, the terrain)")
                .Field("MaxPieceReach",   &VoxelWorldComponent::MaxPieceReach)
                    .DisplayName("Max Piece Reach (m)").Range(0.5, 200.0)
                    .Tooltip("How far from the dig a group of voxels may reach and still fall, e.g. 12 for a tree 10 m high cut at its foot. "
                             "One that reaches farther counts as attached")
                .Field("PieceLifetime",   &VoxelWorldComponent::PieceLifetime)
                    .DisplayName("Piece Lifetime (s)").Speed(0.5f).Range(0.0, 3600.0).Format("{:.0f}")
                    .Tooltip("How long a fallen piece stays before it disappears, in seconds (0: until Play stops)")
                .Field("PiecesSettle",    &VoxelWorldComponent::PiecesSettle)
                    .DisplayName("Pieces Settle")
                    .Tooltip("A fallen piece that has come to rest on the world turns back into world voxels where it lies (a tumbled piece "
                             "is filled into the grid as it lies); off: pieces stay physics bodies until Piece Lifetime")
                .Field("PieceSettleSeconds", &VoxelWorldComponent::PieceSettleSeconds)
                    .DisplayName("Settle After (s)").Speed(0.1f).Range(0.1, 600.0).Format("{:.1f}")
                    .Tooltip("How long a fallen piece must lie still on the world before it settles into voxels, in seconds")
                .Field("Endless",         &VoxelWorldComponent::Endless)
                    .Tooltip("An endless world: generated around the camera (and the players) as they move, the far parts unloaded. Region "
                             "Radius is then not used. Every Voxel Primary Visibility draws it")
                .Field("ViewDistance",    &VoxelWorldComponent::ViewDistance)
                    .DisplayName("View Distance (m)").Speed(1.0f).Range(10.0, 2000.0).Format("{:.0f}")
                    .Tooltip("Endless: how far around the camera and the players the world is generated and drawn, in metres")
                .Field("FarLandDistance", &VoxelWorldComponent::FarLandDistance)
                    .DisplayName("Far Land Distance (m)").Speed(10.0f).Range(0.0, 20000.0).Format("{:.0f}")
                    .Tooltip("Endless: how far the land goes on beyond View Distance, in metres (0: it ends there). It is drawn as coarser "
                             "blocks the further away it is, without shadows or collision. The camera's Far Clip must reach as far, and "
                             "dense fog hides it")
                .Field("CollisionDistance", &VoxelWorldComponent::CollisionDistance)
                    .DisplayName("Collision Distance (m)").Speed(0.5f).Range(4.0, 200.0).Format("{:.0f}")
                    .Tooltip("Endless: how far around the camera and the players the world is solid (characters, bodies, rays), in metres. "
                             "Bodies and characters beyond it wait in place until the ground under them is built")
                .Field("NetEditReach",    &VoxelWorldComponent::NetEditReach)
                    .DisplayName("Max Edit Reach (m)").Speed(0.1f).Range(0.0, 1000.0).Format("{:.1f}")
                    .Tooltip("Multiplayer: how far from one of a player's own entities its brushes may be, in metres (0: anywhere)")
                .Field("NetMaxEditSize",  &VoxelWorldComponent::NetMaxEditSize)
                    .DisplayName("Max Edit Size (m)").Speed(0.05f).Range(0.0, 100.0).Format("{:.2f}")
                    .Tooltip("Multiplayer: the largest brush a player may use -- its radius or half size with the noise, in metres (0: any)")
                .Field("NetEditsPerSecond", &VoxelWorldComponent::NetEditsPerSecond)
                    .DisplayName("Max Edits Per Second").Speed(0.5f).Range(0.0, 1000.0).Format("{:.1f}")
                    .Tooltip("Multiplayer: brushes a player may apply each second (twice that in a burst; 0: no limit). The server's own "
                             "scripts are not limited")
                .Field("HideUndergroundContent", &VoxelWorldComponent::HideUndergroundContent)
                    .DisplayName("Hide Underground Content")
                    .Tooltip("Multiplayer: players' games generate no ores; the server shows an ore to a player once it is exposed -- dug "
                             "open by that player, or within Reveal Distance of it. Each player sees only what was shown to it. Stops X-ray "
                             "cheats. Off: everything generated everywhere")
                .Field("NetRevealDistance", &VoxelWorldComponent::NetRevealDistance)
                    .DisplayName("Reveal Distance (m)").Speed(0.5f).Range(0.0, 1000.0).Format("{:.0f}")
                    .Tooltip("Multiplayer, with Hide Underground Content: exposed ores within this distance of a player's own entities are "
                             "shown to that player (cave walls, others' tunnels); what it digs open itself always");

            ReflectComponent<TextComponent>("TextComponent", "Text Renderer", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("TextString",        &TextComponent::TextString).DisplayName("Text").Placeholder("Hello World")
                .Field("Font",              &TextComponent::Font).AssetTypes({ AssetType::Font }).Hidden()
                .Field("Color",             &TextComponent::Color, FieldKind::Color4).Animatable()
                .Field("Kerning",           &TextComponent::Kerning).Speed(0.01f)
                .Field("LineSpacing",       &TextComponent::LineSpacing).DisplayName("Line Spacing").Speed(0.01f)
                .Field("Size",              &TextComponent::Size).Speed(0.1f).Min(0.0).Animatable()
                .Field("HorizontalAlign",   &TextComponent::HorizontalAlign).DisplayName("Align").Enum(reg.FindEnum("TextHAlign"))
                .Field("VerticalAlign",     &TextComponent::VerticalAlign).DisplayName("Vertical Align").Enum(reg.FindEnum("TextVAlign"))
                .Field("WrapWidth",         &TextComponent::WrapWidth).DisplayName("Wrap Width (0: off)").Speed(0.5f).Min(0.0)
                .Field("Filter",            &TextComponent::Filter).DisplayName("Glyph Edges").Enum(reg.FindEnum("SpriteFilter"))
                .Field("Unlit",             &TextComponent::Unlit)
                .Field("SortingLayer",      &TextComponent::SortingLayer).DisplayName("Sorting Layer").Range(-16.0, 15.0)
                .Field("OrderInLayer",      &TextComponent::OrderInLayer).DisplayName("Order In Layer")
                .Field("OutlineColor",      &TextComponent::OutlineColor, FieldKind::Color4).DisplayName("Outline Color")
                    .SerializeIf([](const TextComponent& c) { return c.OutlineThickness > 0.0f; })
                .Field("OutlineThickness",  &TextComponent::OutlineThickness).DisplayName("Outline").Range(0.0, 1.0).Slider()
                    .SerializeIf([](const TextComponent& c) { return c.OutlineThickness > 0.0f; })
                .Field("BackgroundColor",   &TextComponent::BackgroundColor, FieldKind::Color4).Hidden()
                    .SerializeIf([](const TextComponent& c) { return c.BackgroundColor.a > 0.0f; })
                .Field("BackgroundPadding", &TextComponent::BackgroundPadding).Hidden()
                    .SerializeIf([](const TextComponent& c) { return c.BackgroundColor.a > 0.0f; });

            ReflectComponent<PostProcessVolumeComponent>("PostProcessVolumeComponent", "Post Process Volume", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",     &PostProcessVolumeComponent::Enabled)
                .Field("Unbound",     &PostProcessVolumeComponent::Unbound).DisplayName("Unbound (Global)").RebuildsInspector()
                .Field("HalfExtents", &PostProcessVolumeComponent::HalfExtents).DisplayName("Half Extents").Unit(FieldUnit::Length)
                    .VisibleIf([](const PostProcessVolumeComponent& c) { return !c.Unbound; })
                .Field("Priority",    &PostProcessVolumeComponent::Priority).Range(-100.0, 100.0)
                .Field("BlendWeight", &PostProcessVolumeComponent::BlendWeight).DisplayName("Blend Weight").Speed(0.01f).Range(0.0, 1.0).Animatable()
                .Field("Settings",    &PostProcessVolumeComponent::Settings).NestedType(HashTypeName("PostProcessSettings")).Hidden();
        }

        void RegisterPhysicsComponents()
        {
            auto& reg = TypeRegistry::Get();

            ReflectComponent<RigidBody3DComponent>("RigidBody3DComponent", "Rigidbody 3D", "Physics 3D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("BodyType",        &RigidBody3DComponent::Type).DisplayName("Body Type").Enum(reg.FindEnum("RigidBody3DBodyType"))
                .Field("MotionQuality",   &RigidBody3DComponent::Quality).DisplayName("Motion Quality").Enum(reg.FindEnum("RigidBody3DMotionQuality"))
                .Field("Mass",            &RigidBody3DComponent::Mass).DisplayName("Mass (kg)").Speed(0.1f).Range(0.0, 10000.0)
                .Field("LinearDamping",   &RigidBody3DComponent::LinearDamping).DisplayName("Linear Damping").Speed(0.01f).Range(0.0, 10.0)
                .Field("AngularDamping",  &RigidBody3DComponent::AngularDamping).DisplayName("Angular Damping").Speed(0.01f).Range(0.0, 10.0)
                .Field("GravityFactor",   &RigidBody3DComponent::GravityFactor).DisplayName("Gravity Factor").Speed(0.05f).Range(-10.0, 10.0)
                .Field("AllowSleeping",   &RigidBody3DComponent::AllowSleeping).DisplayName("Allow Sleeping")
                .Field("IsSensor",        &RigidBody3DComponent::IsSensor).DisplayName("Is Sensor")
                .Field("Layer",           &RigidBody3DComponent::Layer).Hidden()
                .Field("PhysicalSurface", &RigidBody3DComponent::PhysicalSurface).Hidden()
                    .SerializeIf([](const RigidBody3DComponent& c) { return !c.PhysicalSurface.empty(); });

            ReflectComponent<BoxCollider3DComponent>("BoxCollider3DComponent", "Box Collider 3D", "Physics 3D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("HalfExtents", &BoxCollider3DComponent::HalfExtents).DisplayName("Half Extents").Unit(FieldUnit::Length)
                .Field("Offset",      &BoxCollider3DComponent::Offset).Unit(FieldUnit::Length)
                .Field("Friction",    &BoxCollider3DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution", &BoxCollider3DComponent::Restitution).Range(0.0, 1.0).Slider();

            ReflectComponent<SphereCollider3DComponent>("SphereCollider3DComponent", "Sphere Collider 3D", "Physics 3D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Radius",            &SphereCollider3DComponent::Radius).Unit(FieldUnit::Length)
                .Field("Offset",            &SphereCollider3DComponent::Offset).Unit(FieldUnit::Length)
                .Field("Friction",          &SphereCollider3DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution",       &SphereCollider3DComponent::Restitution).Range(0.0, 1.0).Slider()
                .Field("RollingResistance", &SphereCollider3DComponent::RollingResistance).DisplayName("Rolling Resist").Speed(0.005f).Range(0.0, 1.0);

            ReflectComponent<CapsuleCollider3DComponent>("CapsuleCollider3DComponent", "Capsule Collider 3D", "Physics 3D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("HalfHeight",        &CapsuleCollider3DComponent::HalfHeight).DisplayName("Half Height").Unit(FieldUnit::Length)
                .Field("Radius",            &CapsuleCollider3DComponent::Radius).Unit(FieldUnit::Length)
                .Field("BottomRadius",      &CapsuleCollider3DComponent::BottomRadius).DisplayName("Bottom Radius").Unit(FieldUnit::Length)
                    .SerializeIf([](const CapsuleCollider3DComponent& c) { return c.BottomRadius > 0.0f; })
                .Field("Offset",            &CapsuleCollider3DComponent::Offset).Unit(FieldUnit::Length)
                .Field("Friction",          &CapsuleCollider3DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution",       &CapsuleCollider3DComponent::Restitution).Range(0.0, 1.0).Slider()
                .Field("RollingResistance", &CapsuleCollider3DComponent::RollingResistance).Hidden();

            ReflectComponent<CylinderCollider3DComponent>("CylinderCollider3DComponent", "Cylinder Collider 3D", "Physics 3D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("HalfHeight",   &CylinderCollider3DComponent::HalfHeight).DisplayName("Half Height").Unit(FieldUnit::Length)
                .Field("Radius",       &CylinderCollider3DComponent::Radius).Unit(FieldUnit::Length)
                .Field("BottomRadius", &CylinderCollider3DComponent::BottomRadius).DisplayName("Bottom Radius").Unit(FieldUnit::Length)
                .Field("Offset",       &CylinderCollider3DComponent::Offset).Unit(FieldUnit::Length)
                .Field("Friction",     &CylinderCollider3DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution",  &CylinderCollider3DComponent::Restitution).Range(0.0, 1.0).Slider();

            ReflectComponent<PlaneCollider3DComponent>("PlaneCollider3DComponent", "Plane Collider 3D", "Physics 3D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("HalfSize",    &PlaneCollider3DComponent::HalfSize).DisplayName("Half Size").Unit(FieldUnit::Length)
                .Field("Offset",      &PlaneCollider3DComponent::Offset).Unit(FieldUnit::Length)
                .Field("Friction",    &PlaneCollider3DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution", &PlaneCollider3DComponent::Restitution).Range(0.0, 1.0).Slider();

            ReflectComponent<MeshCollider3DComponent>("MeshCollider3DComponent", "Mesh Collider 3D", "Physics 3D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Mesh",         &MeshCollider3DComponent::Mesh).DisplayName("Mesh Asset")
                    .AssetTypes({ AssetType::MeshSource, AssetType::StaticMesh, AssetType::Mesh })
                    .OnChanged([](MeshCollider3DComponent& c) { c.SubmeshIndex = 0; })
                .Field("Convex",       &MeshCollider3DComponent::Convex).DisplayName("Convex Hull")
                .Field("SubmeshIndex", &MeshCollider3DComponent::SubmeshIndex).DisplayName("Submesh Index")
                .Field("SubmeshCount", &MeshCollider3DComponent::SubmeshCount).DisplayName("Submesh Count")
                .Field("Friction",     &MeshCollider3DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution",  &MeshCollider3DComponent::Restitution).Range(0.0, 1.0).Slider();

            ReflectComponent<CharacterController3DComponent>("CharacterController3DComponent", "Character Controller 3D", "Physics 3D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Radius",              &CharacterController3DComponent::Radius).Unit(FieldUnit::Length)
                .Field("Height",              &CharacterController3DComponent::Height).Unit(FieldUnit::Length)
                .Field("StepHeight",          &CharacterController3DComponent::StepHeight).DisplayName("Step Height").Unit(FieldUnit::Length)
                .Field("MaxSlopeDegrees",     &CharacterController3DComponent::MaxSlopeDegrees).DisplayName("Max Slope (deg)").Speed(0.25f).Range(0.0, 89.0).Format("{:.1f}").Unit(FieldUnit::Degrees)
                .Field("GravityScale",        &CharacterController3DComponent::GravityScale).DisplayName("Gravity Scale").Speed(0.05f).Range(0.0, 10.0)
                .Field("AirControl",          &CharacterController3DComponent::AirControl).DisplayName("Air Control").Range(0.0, 1.0).Slider()
                .Field("MaxAcceleration",     &CharacterController3DComponent::MaxAcceleration).DisplayName("Max Accel").Unit(FieldUnit::MetersPerSecondSquared)
                .Field("BrakingDeceleration", &CharacterController3DComponent::BrakingDeceleration).DisplayName("Braking Decel").Unit(FieldUnit::MetersPerSecondSquared)
                .Field("IsGrounded",          &CharacterController3DComponent::IsGrounded).DisplayName("Grounded").Transient().ReadOnly();

            ReflectComponent<RigidBody2DComponent>("RigidBody2DComponent", "Rigidbody 2D", "Physics 2D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("BodyType",      &RigidBody2DComponent::Type).DisplayName("Body Type").Enum(reg.FindEnum("RigidBody2DBodyType"))
                .Field("FixedRotation", &RigidBody2DComponent::FixedRotation).DisplayName("Fixed Rotation")
                .Field("GravityScale",   &RigidBody2DComponent::GravityScale).DisplayName("Gravity Scale").Speed(0.05f).Range(-100.0, 100.0)
                .Field("LinearDamping",  &RigidBody2DComponent::LinearDamping).DisplayName("Linear Damping").Speed(0.02f).Range(0.0, 1000.0)
                .Field("AngularDamping", &RigidBody2DComponent::AngularDamping).DisplayName("Angular Damping").Speed(0.02f).Range(0.0, 1000.0)
                .Field("AllowSleeping",  &RigidBody2DComponent::AllowSleeping).DisplayName("Allow Sleeping")
                .Field("Continuous",     &RigidBody2DComponent::Continuous)
                .Field("Layer",          &RigidBody2DComponent::Layer)
                .Field("Mask",           &RigidBody2DComponent::Mask);

            ReflectComponent<BoxCollider2DComponent>("BoxCollider2DComponent", "Box Collider 2D", "Physics 2D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Offset",               &BoxCollider2DComponent::Offset).Speed(0.05f)
                .Field("Size",                 &BoxCollider2DComponent::Size).DisplayName("Half Size").Speed(0.05f)
                .Field("Density",              &BoxCollider2DComponent::Density).Speed(0.05f).Range(0.0, 100.0)
                .Field("Friction",             &BoxCollider2DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution",          &BoxCollider2DComponent::Restitution).Range(0.0, 1.0).Slider()
                .Field("RestitutionThreshold", &BoxCollider2DComponent::RestitutionThreshold).Hidden()
                .Field("RollingResistance",    &BoxCollider2DComponent::RollingResistance).Hidden()
                .Field("TangentSpeed",         &BoxCollider2DComponent::TangentSpeed).Hidden()
                .Field("IsSensor",             &BoxCollider2DComponent::IsSensor).DisplayName("Trigger")
                .Field("OneWay",               &BoxCollider2DComponent::OneWay).DisplayName("One Way");

            ReflectComponent<CircleCollider2DComponent>("CircleCollider2DComponent", "Circle Collider 2D", "Physics 2D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Offset",               &CircleCollider2DComponent::Offset).Speed(0.05f)
                .Field("Radius",               &CircleCollider2DComponent::Radius).Unit(FieldUnit::Length)
                .Field("Density",              &CircleCollider2DComponent::Density).Speed(0.05f).Range(0.0, 100.0)
                .Field("Friction",             &CircleCollider2DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution",          &CircleCollider2DComponent::Restitution).Range(0.0, 1.0).Slider()
                .Field("RestitutionThreshold", &CircleCollider2DComponent::RestitutionThreshold).Hidden()
                .Field("RollingResistance",    &CircleCollider2DComponent::RollingResistance).Hidden()
                .Field("TangentSpeed",         &CircleCollider2DComponent::TangentSpeed).Hidden()
                .Field("IsSensor",             &CircleCollider2DComponent::IsSensor).DisplayName("Trigger");
        }

        void RegisterAudioAnimationWorldComponents()
        {
            auto& reg = TypeRegistry::Get();

            ReflectComponent<BoneSocketComponent>("BoneSocketComponent", "Bone Socket", "Animation")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Socket",         &BoneSocketComponent::Socket).DisplayName("Socket Name").Placeholder("(none: the bone below)")
                    .Tooltip("A socket of the animator's skeleton (added in the Mesh window): its bone and offset, then the offsets below")
                .Field("Bone",           &BoneSocketComponent::Bone).DisplayName("Bone Name").Placeholder("hand_r")
                .Field("Offset",         &BoneSocketComponent::Offset).Unit(FieldUnit::Length)
                .Field("RotationOffset", &BoneSocketComponent::RotationOffset).DisplayName("Rotation (rad)").Speed(0.02f)
                .Field("Scale",          &BoneSocketComponent::Scale).Speed(0.02f);

            ReflectComponent<TimelinePlayerComponent>("TimelinePlayerComponent", "Timeline Player", "Animation")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Timeline",    &TimelinePlayerComponent::Timeline).AssetTypes({ AssetType::Timeline }).RebuildsInspector()
                .Field("PlayOnStart", &TimelinePlayerComponent::PlayOnStart).DisplayName("Play On Start")
                .Field("Speed",       &TimelinePlayerComponent::Speed).DisplayName("Playback Speed").Speed(0.05f).Range(-10.0, 10.0);

            ReflectComponent<AudioListenerComponent>("AudioListenerComponent", "Audio Listener", "Audio")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Listening", &AudioListenerComponent::Listening).Transient();

            ReflectComponent<AudioVolumeComponent>("AudioVolumeComponent", "Audio Volume", "Audio")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("HalfExtents",     &AudioVolumeComponent::HalfExtents).DisplayName("Half Extents").Unit(FieldUnit::Length)
                .Field("Priority",        &AudioVolumeComponent::Priority).Range(-100.0, 100.0)
                .Field("ReverbBus",       &AudioVolumeComponent::ReverbBus).Hidden()
                .Field("ReverbSend",      &AudioVolumeComponent::ReverbSend).DisplayName("Reverb Send").Range(0.0, 1.0).Slider()
                .Field("InteriorVolume",  &AudioVolumeComponent::InteriorVolume).DisplayName("Interior Volume").Range(0.0, 1.0).Slider()
                .Field("InteriorLowPass", &AudioVolumeComponent::InteriorLowPass).Hidden()
                .Field("ExteriorVolume",  &AudioVolumeComponent::ExteriorVolume).DisplayName("Exterior Volume").Range(0.0, 1.0).Slider()
                .Field("ExteriorLowPass", &AudioVolumeComponent::ExteriorLowPass).Hidden()
                .Field("FadeTime",        &AudioVolumeComponent::FadeTime).DisplayName("Fade Time (s)").Speed(0.05f).Range(0.0, 10.0);

            ReflectComponent<ImpactSoundComponent>("ImpactSoundComponent", "Impact Sound", "Audio")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Sound",          &ImpactSoundComponent::Sound).AssetTypes({ AssetType::AudioClip, AssetType::AudioGraph })
                .Field("Volume",         &ImpactSoundComponent::Volume).Range(0.0, 2.0).Slider()
                .Field("MinSpeed",       &ImpactSoundComponent::MinSpeed).DisplayName("Min Speed (m/s)").Speed(0.05f).Range(0.0, 50.0)
                .Field("MaxSpeed",       &ImpactSoundComponent::MaxSpeed).DisplayName("Max Speed (m/s)").Speed(0.1f).Range(0.1, 100.0)
                .Field("PitchVariation", &ImpactSoundComponent::PitchVariation).Hidden()
                .Field("Cooldown",       &ImpactSoundComponent::Cooldown).DisplayName("Cooldown (s)").Speed(0.01f).Range(0.0, 5.0)
                .Field("Bus",            &ImpactSoundComponent::Bus).Hidden()
                .Field("Spatialization", &ImpactSoundComponent::Spatialization).NestedType(HashTypeName("AudioSpatialSettings")).Flatten().Hidden();

            ReflectComponent<AcousticProbeVolumeComponent>("AcousticProbeVolumeComponent", "Acoustic Probe Volume", "Audio")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("HalfExtents", &AcousticProbeVolumeComponent::HalfExtents).DisplayName("Half Extents").Unit(FieldUnit::Length)
                .Field("Settings",    &AcousticProbeVolumeComponent::Settings).NestedType(HashTypeName("AcousticBakeSettings")).Flatten()
                .Field("BakedData",   &AcousticProbeVolumeComponent::BakedData).DisplayName("Baked Data").AssetTypes({ AssetType::AcousticData });

            ReflectComponent<WorldPartitionComponent>("WorldPartitionComponent", "World Partition", "World")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Mode", &WorldPartitionComponent::Mode).Enum(reg.FindEnum("WorldPartitionLoadingMode"));

            ReflectComponent<WorldStreamingSourceComponent>("WorldStreamingSourceComponent", "World Streaming Source", "World")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Enabled",           &WorldStreamingSourceComponent::Enabled)
                .Field("TargetState",       &WorldStreamingSourceComponent::Target).DisplayName("Target State").Enum(reg.FindEnum("WorldStreamingTargetState"))
                .Field("LoadingRangeScale", &WorldStreamingSourceComponent::LoadingRangeScale).DisplayName("Loading Range Scale").Speed(0.05f).Range(0.0, 10.0)
                .OnPostDeserialize([](WorldStreamingSourceComponent& c, const YAML::Node&, uint32_t)
                {
                    c.LoadingRangeScale = std::max(c.LoadingRangeScale, 0.0f);
                });

            ReflectComponent<NetworkIdentityComponent>("NetworkIdentityComponent", "Network Identity", "Networking")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("ReplicateTransform",  &NetworkIdentityComponent::ReplicateTransform).DisplayName("Replicate Transform")
                .Field("ReplicateAnimation",  &NetworkIdentityComponent::ReplicateAnimation).DisplayName("Replicate Animation")
                .Field("AlwaysRelevant",      &NetworkIdentityComponent::AlwaysRelevant).DisplayName("Always Relevant")
                .Field("OnlyRelevantToOwner", &NetworkIdentityComponent::OnlyRelevantToOwner).DisplayName("Only Relevant To Owner")
                .Field("CullDistance",        &NetworkIdentityComponent::CullDistance).DisplayName("Cull Distance (m)").Speed(1.0f).Range(0.0, 10000.0)
                .Field("Priority",            &NetworkIdentityComponent::Priority).Speed(0.1f).Range(0.0, 100.0)
                .Field("UpdateRate",          &NetworkIdentityComponent::UpdateRate).DisplayName("Update Rate (Hz)").Speed(0.5f).Range(0.0, 120.0)
                .Field("Dormancy",            &NetworkIdentityComponent::Dormancy).Enum(reg.FindEnum("NetworkDormancyMode"))
                .OnPostDeserialize([](NetworkIdentityComponent& c, const YAML::Node&, uint32_t)
                {
                    c.CullDistance = std::max(c.CullDistance, 0.0f);
                    c.Priority = std::max(c.Priority, 0.0f);
                    c.UpdateRate = std::max(c.UpdateRate, 0.0f);
                });
        }
        void RegisterComplexHybridComponents()
        {
            // Phase 3 (80/20 hybrid): Complex components keep custom Inspector UI / custom YAML serializers,
            // while exposing metadata, EntityOps, and Animatable fields through TypeRegistry for Timeline,
            // Introspection, and Tooling.
            constexpr uint32_t kHybridRemovable = TypeFlags::Removable | TypeFlags::CustomInspector | TypeFlags::CustomSerializer;

            ReflectComponent<TransformComponent>("TransformComponent", "Transform", "Core")
                .Flags(TypeFlags::CustomInspector | TypeFlags::CustomSerializer)
                .Field("Translation", &TransformComponent::Translation).Unit(FieldUnit::Length)
                .Field("Rotation",    &TransformComponent::Rotation).Unit(FieldUnit::Radians)
                .Field("Scale",       &TransformComponent::Scale);

            ReflectComponent<MeshComponent>("MeshComponent", "Mesh", "Rendering")
                .Flags(kHybridRemovable)
                .Field("MeshHandle",   &MeshComponent::Mesh).DisplayName("Mesh").AssetTypes({ AssetType::Mesh, AssetType::StaticMesh, AssetType::MeshSource })
                .Field("SubmeshIndex", &MeshComponent::SubmeshIndex).DisplayName("Submesh Index")
                .Field("SubmeshCount", &MeshComponent::SubmeshCount).DisplayName("Submesh Count")
                .Field("FirstPerson",  &MeshComponent::FirstPerson).DisplayName("First Person");

            ReflectComponent<MaterialComponent>("MaterialComponent", "Material", "Rendering")
                .Flags(kHybridRemovable);

            ReflectComponent<CameraComponent>("CameraComponent", "Camera", "Rendering")
                .Flags(kHybridRemovable)
                .Field("Primary",              &CameraComponent::Primary)
                .Field("FixedAspectRatio",     &CameraComponent::FixedAspectRatio).DisplayName("Fixed Aspect Ratio")
                .Field("AutoExposure",         &CameraComponent::AutoExposure).DisplayName("Auto Exposure")
                .Field("ManualEV100",          &CameraComponent::ManualEV100).DisplayName("Manual EV100").Speed(0.1f).Range(-10.0, 20.0).Animatable()
                .Field("ExposureCompensation", &CameraComponent::ExposureCompensation).DisplayName("Exposure Comp").Speed(0.05f).Range(-12.0, 12.0).Animatable()
                .Field("AutoExposureMinEV",    &CameraComponent::AutoExposureMinEV).DisplayName("Min EV").Speed(0.1f).Range(-16.0, 16.0)
                .Field("AutoExposureMaxEV",    &CameraComponent::AutoExposureMaxEV).DisplayName("Max EV").Speed(0.1f).Range(-16.0, 16.0)
                .Field("FirstPersonFOV",       &CameraComponent::FirstPersonFOV).DisplayName("First Person FOV").Speed(0.5f).Range(0.0, 170.0).Animatable()
                .Field("FirstPersonScale",     &CameraComponent::FirstPersonScale).DisplayName("First Person Scale").Speed(0.01f).Range(0.01, 1.0);

            ReflectComponent<ParticleEmitterComponent>("ParticleEmitterComponent", "Particle Emitter", "Rendering")
                .Flags(kHybridRemovable)
                .Field("GpuSimulated", &ParticleEmitterComponent::GpuSimulated).DisplayName("GPU Simulated")
                .Field("Emitting",     &ParticleEmitterComponent::Emitting).Animatable()
                .Field("Looping",      &ParticleEmitterComponent::Looping)
                .Field("Duration",     &ParticleEmitterComponent::Duration).Speed(0.1f).Range(0.05, 600.0)
                .Field("SpawnRate",    &ParticleEmitterComponent::SpawnRate).DisplayName("Spawn Rate").Speed(1.0f).Range(0.0, 100000.0).Animatable()
                .Field("Gravity",      &ParticleEmitterComponent::Gravity).Speed(0.05f).Range(-10.0, 10.0).Animatable()
                .Field("Drag",         &ParticleEmitterComponent::Drag).Speed(0.05f).Range(0.0, 20.0).Animatable()
                .Field("SizeStart",    &ParticleEmitterComponent::SizeStart).DisplayName("Size Start (m)").Speed(0.01f).Range(0.001, 50.0).Animatable()
                .Field("SizeEnd",      &ParticleEmitterComponent::SizeEnd).DisplayName("Size End (m)").Speed(0.01f).Range(0.0, 50.0).Animatable()
                .Field("ColorStart",   &ParticleEmitterComponent::ColorStart, FieldKind::Color4).DisplayName("Color Start").Animatable()
                .Field("ColorEnd",     &ParticleEmitterComponent::ColorEnd, FieldKind::Color4).DisplayName("Color End").Animatable()
                .Field("Intensity",    &ParticleEmitterComponent::Intensity).DisplayName("Intensity (HDR)").Speed(0.1f).Range(0.0, 50.0).Animatable()
                .Field("FlipbookColumns", &ParticleEmitterComponent::FlipbookColumns).DisplayName("Flipbook Columns").Range(1.0, 64.0)
                .Field("FlipbookRows",    &ParticleEmitterComponent::FlipbookRows).DisplayName("Flipbook Rows").Range(1.0, 64.0)
                .Field("FlipbookFPS",     &ParticleEmitterComponent::FlipbookFPS).DisplayName("Flipbook Frame Rate").Speed(0.5f).Range(0.0, 240.0).Animatable()
                .Field("FlipbookBlend",   &ParticleEmitterComponent::FlipbookBlend).DisplayName("Blend Frames")
                .Field("VelocityStretch", &ParticleEmitterComponent::VelocityStretch).DisplayName("Velocity Stretch").Speed(0.01f).Range(0.0, 10.0).Animatable();

            ReflectComponent<VfxComponent>("VfxComponent", "VFX System", "Rendering")
                .Flags(kHybridRemovable)
                .Field("Vfx",           &VfxComponent::Vfx).DisplayName("VFX Asset").AssetTypes({ AssetType::Vfx })
                .Field("Playing",       &VfxComponent::Playing).Animatable()
                .Field("Looping",       &VfxComponent::Looping)
                .Field("PlaybackSpeed", &VfxComponent::PlaybackSpeed).DisplayName("Playback Speed").Speed(0.05f).Range(0.0, 10.0).Animatable()
                .Field("Scale",         &VfxComponent::Scale).Speed(0.05f).Range(0.01, 100.0).Animatable()
                .Field("ColorTint",     &VfxComponent::ColorTint, FieldKind::Color4).DisplayName("Color Tint").Animatable();

            const auto& uiRenderSpaceEnum = TypeRegistry::Get().RegisterEnum("UIRenderSpace", {
                { "ScreenSpace", "Screen Space (HUD)", static_cast<int64_t>(UIRenderSpace::ScreenSpace) },
                { "WorldSpace",  "World Space (3D)",   static_cast<int64_t>(UIRenderSpace::WorldSpace) }
            });
            auto isUIScreen = [](const UIDocumentComponent& c) { return c.RenderSpace == UIRenderSpace::ScreenSpace; };
            auto isUIWorld  = [](const UIDocumentComponent& c) { return c.RenderSpace == UIRenderSpace::WorldSpace; };

            ReflectComponent<UIDocumentComponent>("UIDocumentComponent", "UI Document", "UI")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Document",            &UIDocumentComponent::Document).DisplayName("UI Document (.nui)").AssetTypes({ AssetType::UIDocument })
                .Field("RenderSpace",         &UIDocumentComponent::RenderSpace).DisplayName("Render Space").Enum(&uiRenderSpaceEnum).RebuildsInspector()
                .Field("Visible",             &UIDocumentComponent::Visible)
                .Field("Interactable",        &UIDocumentComponent::Interactable)
                .Field("PlayOnStart",         &UIDocumentComponent::PlayOnStart).DisplayName("Play On Start")
                .Field("SortOrder",           &UIDocumentComponent::SortOrder).DisplayName("Sort Order").Range(-1000.0, 1000.0).VisibleIf(isUIScreen)
                .Field("AutoScale",           &UIDocumentComponent::AutoScale).DisplayName("Auto Scale").VisibleIf(isUIScreen)
                .Field("ReferenceResolution", &UIDocumentComponent::ReferenceResolution).DisplayName("Reference Resolution").Range(64.0, 7680.0).VisibleIf(isUIScreen)
                .Field("WholeNumberScale",    &UIDocumentComponent::WholeNumberScale).DisplayName("Whole Number Scale").VisibleIf(isUIScreen)
                .Field("Curvature",           &UIDocumentComponent::Curvature).DisplayName("Curvature").Speed(0.01f).Range(-1.0, 1.0).Animatable().VisibleIf(isUIScreen)
                .Field("Glow",                &UIDocumentComponent::Glow).DisplayName("Glow").Speed(0.02f).Range(0.0, 4.0).Animatable().VisibleIf(isUIScreen)
                .Field("ColorSplit",          &UIDocumentComponent::ColorSplit).DisplayName("Color Split").Speed(0.05f).Range(0.0, 40.0).Animatable().VisibleIf(isUIScreen)
                .Field("Tear",                &UIDocumentComponent::Tear).DisplayName("Tear").Speed(0.01f).Range(0.0, 1.0).Animatable().VisibleIf(isUIScreen)
                .Field("Scanlines",           &UIDocumentComponent::Scanlines).DisplayName("Scanlines").Speed(0.01f).Range(0.0, 1.0).Animatable().VisibleIf(isUIScreen)
                .Field("Shade",               &UIDocumentComponent::Shade).DisplayName("Shade Behind").Speed(0.01f).Range(0.0, 1.0).Animatable().VisibleIf(isUIScreen)
                .Field("WorldSize",           &UIDocumentComponent::WorldSize).DisplayName("World Size (m)").Speed(0.05f).Range(0.05, 100.0).VisibleIf(isUIWorld)
                .Field("WorldPixelSize",      &UIDocumentComponent::WorldPixelSize).DisplayName("Texture Resolution").Range(64.0, 4096.0).VisibleIf(isUIWorld)
                .Field("DoubleSided",         &UIDocumentComponent::DoubleSided).DisplayName("Double Sided").VisibleIf(isUIWorld)
                .Field("EmissiveIntensity",   &UIDocumentComponent::EmissiveIntensity).DisplayName("Emissive Intensity").Speed(0.05f).Range(0.0, 10.0).Animatable().VisibleIf(isUIWorld);

            ReflectComponent<AnimatorComponent>("AnimatorComponent", "Animator", "Animation")
                .Flags(kHybridRemovable)
                .Field("Animation",  &AnimatorComponent::Animation).AssetTypes({ AssetType::AnimationSequence })
                .Field("Skeleton",   &AnimatorComponent::Skeleton).AssetTypes({ AssetType::Skeleton })
                .Field("Playing",    &AnimatorComponent::Playing)
                .Field("Graph",      &AnimatorComponent::Graph).AssetTypes({ AssetType::AnimationGraph })
                .Field("RootMotion", &AnimatorComponent::RootMotion).DisplayName("Root Motion")
                .Field("RootBone",   &AnimatorComponent::RootBone).DisplayName("Root Bone");

            ReflectComponent<AudioSourceComponent>("AudioSourceComponent", "Audio Source", "Audio")
                .Flags(kHybridRemovable)
                .Field("Sound",          &AudioSourceComponent::Sound).AssetTypes({ AssetType::AudioClip, AssetType::AudioGraph })
                .Field("Volume",         &AudioSourceComponent::Volume).Range(0.0, 2.0).Slider().Animatable()
                .Field("Pitch",          &AudioSourceComponent::Pitch).Speed(0.01f).Range(0.1, 4.0).Animatable()
                .Field("Loop",           &AudioSourceComponent::Loop)
                .Field("PlayOnStart",    &AudioSourceComponent::PlayOnStart).DisplayName("Play On Start")
                .Field("Bus",            &AudioSourceComponent::Bus).Hidden()
                .Field("Spatial",        &AudioSourceComponent::Spatial)
                .Field("Spatialization", &AudioSourceComponent::Spatialization).NestedType(HashTypeName("AudioSpatialSettings")).Flatten().Hidden();

            ReflectComponent<ScriptComponent>("ScriptComponent", "Script", "Scripting")
                .Flags(kHybridRemovable);

            ReflectComponent<PhysicsJoint3DComponent>("PhysicsJoint3DComponent", "Physics Joint 3D", "Physics 3D")
                .Flags(kHybridRemovable)
                .Field("ConnectedEntity", &PhysicsJoint3DComponent::ConnectedEntity).DisplayName("Connected Entity")
                .Field("EnableCollision", &PhysicsJoint3DComponent::EnableCollision).DisplayName("Enable Collision");

            ReflectComponent<CollisionFilter3DComponent>("CollisionFilter3DComponent", "Collision Filter 3D", "Physics 3D")
                .Flags(kHybridRemovable);

            ReflectComponent<LevelStreamingVolumeComponent>("LevelStreamingVolumeComponent", "Level Streaming Volume", "World")
                .Flags(kHybridRemovable)
                .Field("HalfExtents", &LevelStreamingVolumeComponent::HalfExtents).DisplayName("Half Extents").Unit(FieldUnit::Length)
                .Field("UnloadDelay", &LevelStreamingVolumeComponent::UnloadDelay).DisplayName("Unload Delay (s)").Speed(0.1f).Range(0.0, 60.0);

            ReflectComponent<MetadataComponent>("MetadataComponent", "Metadata", "Core")
                .Flags(kHybridRemovable);

            const EnumDesc* splineDimEnum  = TypeRegistry::Get().FindEnum("SplineDimension");
            const EnumDesc* splineUpEnum   = TypeRegistry::Get().FindEnum("SplineUpMode");
            const EnumDesc* splineLoopEnum = TypeRegistry::Get().FindEnum("SplineFollowerLoopMode");

            ReflectComponent<SplineComponent>("SplineComponent", "Spline", "Splines")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .OnAdded([](Entity e)
                {
                    if (e && e.HasComponent<SplineComponent>())
                        e.GetComponent<SplineComponent>().EnsureDefaultKnots();
                })
                .Field("Dimension",  &SplineComponent::Dimension).Enum(splineDimEnum)
                .Field("UpMode",     &SplineComponent::UpMode).DisplayName("Up Mode").Enum(splineUpEnum)
                .Field("ClosedLoop", &SplineComponent::ClosedLoop).DisplayName("Closed Loop")
                .Field("ShowDebug",  &SplineComponent::ShowDebug).DisplayName("Show Debug")
                .Field("DebugColor", &SplineComponent::DebugColor, FieldKind::Color4).DisplayName("Debug Color");

            ReflectComponent<SplineGraphComponent>("SplineGraphComponent", "Spline Graph", "Splines")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Dimension",                  &SplineGraphComponent::Dimension).Enum(splineDimEnum)
                .Field("SpatialCellSize",            &SplineGraphComponent::SpatialCellSize).DisplayName("Spatial Cell Size").Speed(10.0f).Range(10.0, 100000.0)
                .Field("DefaultMaxTurnAngleDegrees", &SplineGraphComponent::DefaultMaxTurnAngleDegrees).DisplayName("Max Turn Angle (deg)").Speed(1.0f).Range(5.0, 180.0)
                .Field("ShowDebug",                  &SplineGraphComponent::ShowDebug).DisplayName("Show Debug")
                .Field("DebugColor",                 &SplineGraphComponent::DebugColor, FieldKind::Color4).DisplayName("Debug Color");

            ReflectComponent<SplineEdgeRefComponent>("SplineEdgeRefComponent", "Spline Edge Ref", "Splines")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("GraphEntity",    &SplineEdgeRefComponent::GraphEntity).DisplayName("Graph Entity")
                .Field("EdgeIndex",      &SplineEdgeRefComponent::EdgeIndex).DisplayName("Edge Index")
                .Field("EdgeGeneration", &SplineEdgeRefComponent::EdgeGeneration).DisplayName("Edge Generation");

            ReflectComponent<SplineFollowerComponent>("SplineFollowerComponent", "Spline Follower", "Splines")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("SplineEntity",  &SplineFollowerComponent::SplineEntity).DisplayName("Spline Entity")
                .Field("Distance",      &SplineFollowerComponent::Distance).Speed(5.0f).Range(0.0, 1e9)
                .Field("Speed",         &SplineFollowerComponent::Speed).Speed(5.0f)
                .Field("Mode",          &SplineFollowerComponent::Mode).DisplayName("Loop Mode").Enum(splineLoopEnum)
                .Field("AlignRotation", &SplineFollowerComponent::AlignRotation).DisplayName("Align Rotation")
                .Field("Playing",       &SplineFollowerComponent::Playing)
                .Field("Reverse",       &SplineFollowerComponent::Reverse);

            const EnumDesc* splineProfileEnum = TypeRegistry::Get().FindEnum("SplineProfileKind");
            const EnumDesc* splineAxisEnum    = TypeRegistry::Get().FindEnum("SplineForwardAxis");
            const EnumDesc* splineTileEnum    = TypeRegistry::Get().FindEnum("SplineMeshTileMode");

            auto isSourceMeshProfile = [](const SplineMeshComponent& c) { return c.Profile == SplineProfileKind::SourceMesh; };
            auto isProceduralProfile = [](const SplineMeshComponent& c) { return c.Profile != SplineProfileKind::SourceMesh; };
            auto isTubeProfile       = [](const SplineMeshComponent& c) { return c.Profile == SplineProfileKind::Tube; };

            ReflectComponent<SplineMeshComponent>("SplineMeshComponent", "Spline Mesh", "Splines")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .OnAdded([](Entity e)
                {
                    if (e && e.HasComponent<SplineMeshComponent>())
                        e.GetComponent<SplineMeshComponent>().Dirty = true;
                })
                .Field("SplineEntity",      &SplineMeshComponent::SplineEntity).DisplayName("Spline Entity")
                .Field("Profile",           &SplineMeshComponent::Profile).Enum(splineProfileEnum).RebuildsInspector()
                .Field("SourceMesh",        &SplineMeshComponent::SourceMesh).DisplayName("Source Mesh").AssetTypes({ AssetType::StaticMesh, AssetType::Mesh }).VisibleIf(isSourceMeshProfile)
                .Field("Material",          &SplineMeshComponent::Material).AssetTypes({ AssetType::Material })
                .Field("ForwardAxis",       &SplineMeshComponent::ForwardAxis).DisplayName("Forward Axis").Enum(splineAxisEnum).VisibleIf(isSourceMeshProfile)
                .Field("TileMode",          &SplineMeshComponent::TileMode).DisplayName("Tile Mode").Enum(splineTileEnum).VisibleIf(isSourceMeshProfile)
                .Field("CrossSectionScale", &SplineMeshComponent::CrossSectionScale).DisplayName("Cross-Section Scale").Speed(0.05f).VisibleIf(isSourceMeshProfile)
                .Field("ProfileWidth",      &SplineMeshComponent::ProfileWidth).DisplayName("Width").Unit(FieldUnit::Length).Speed(2.0f).Range(1.0, 100000.0).VisibleIf(isProceduralProfile)
                .Field("ProfileHeight",     &SplineMeshComponent::ProfileHeight).DisplayName("Height").Unit(FieldUnit::Length).Speed(2.0f).Range(1.0, 100000.0).VisibleIf(isProceduralProfile)
                .Field("RadialSegments",    &SplineMeshComponent::RadialSegments).DisplayName("Radial Segments").Range(3.0, 64.0).VisibleIf(isTubeProfile)
                .Field("MaxError",          &SplineMeshComponent::MaxError).DisplayName("Max Chord Error").Unit(FieldUnit::Length).Speed(0.25f).Range(0.1, 1000.0).VisibleIf(isProceduralProfile)
                .Field("MaxSegmentLength",  &SplineMeshComponent::MaxSegmentLength).DisplayName("Max Segment Length").Unit(FieldUnit::Length).Speed(5.0f).Range(5.0, 100000.0).VisibleIf(isProceduralProfile)
                .Field("CapEnds",           &SplineMeshComponent::CapEnds).DisplayName("Cap Ends").VisibleIf(isProceduralProfile)
                .Field("StartDistance",     &SplineMeshComponent::StartDistance).DisplayName("Start Distance").Unit(FieldUnit::Length).Speed(5.0f).Range(0.0, 1e9)
                .Field("EndDistance",       &SplineMeshComponent::EndDistance).DisplayName("End Distance (0=Full)").Unit(FieldUnit::Length).Speed(5.0f).Range(0.0, 1e9)
                .Field("RollStartDegrees",  &SplineMeshComponent::RollStartDegrees).DisplayName("Start Roll (deg)").Speed(1.0f)
                .Field("RollEndDegrees",    &SplineMeshComponent::RollEndDegrees).DisplayName("End Roll (deg)").Speed(1.0f)
                .Field("UvScale",           &SplineMeshComponent::UvScale).DisplayName("UV Scale").Speed(0.05f)
                .Field("GenerateCollision", &SplineMeshComponent::GenerateCollision).DisplayName("Generate 3D Collision")
                .Field("AutoRebuild",       &SplineMeshComponent::AutoRebuild).DisplayName("Auto Rebuild");

            ReflectComponent<SplineInstancerComponent>("SplineInstancerComponent", "Spline Instancer", "Splines")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .OnAdded([](Entity e)
                {
                    if (e && e.HasComponent<SplineInstancerComponent>())
                        e.GetComponent<SplineInstancerComponent>().Dirty = true;
                })
                .Field("SplineEntity",         &SplineInstancerComponent::SplineEntity).DisplayName("Spline Entity")
                .Field("Mesh",                 &SplineInstancerComponent::Mesh).AssetTypes({ AssetType::StaticMesh, AssetType::Mesh })
                .Field("Material",             &SplineInstancerComponent::Material).AssetTypes({ AssetType::Material })
                .Field("Spacing",              &SplineInstancerComponent::Spacing).Unit(FieldUnit::Length).Speed(5.0f).Range(1.0, 100000.0)
                .Field("Count",                &SplineInstancerComponent::Count).DisplayName("Fixed Count (0=Spacing)").Range(0.0, 2048.0)
                .Field("StartOffset",          &SplineInstancerComponent::StartOffset).DisplayName("Start Offset").Unit(FieldUnit::Length).Speed(5.0f).Range(0.0, 1e9)
                .Field("EndOffset",            &SplineInstancerComponent::EndOffset).DisplayName("End Offset").Unit(FieldUnit::Length).Speed(5.0f).Range(0.0, 1e9)
                .Field("LocalOffset",          &SplineInstancerComponent::LocalOffset).DisplayName("Local Offset (R/U/F)").Unit(FieldUnit::Length).Speed(2.0f)
                .Field("LocalRotationDegrees", &SplineInstancerComponent::LocalRotationDegrees).DisplayName("Local Rotation (deg)").Speed(1.0f)
                .Field("InstanceScale",        &SplineInstancerComponent::InstanceScale).DisplayName("Instance Scale").Speed(0.05f)
                .Field("AlignToSpline",        &SplineInstancerComponent::AlignToSpline).DisplayName("Align To Spline")
                .Field("AutoRebuild",          &SplineInstancerComponent::AutoRebuild).DisplayName("Auto Rebuild");

            ReflectComponent<SplineCollider2DComponent>("SplineCollider2DComponent", "Spline Collider 2D", "Splines")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("SplineEntity",      &SplineCollider2DComponent::SplineEntity).DisplayName("Spline Entity")
                .Field("MaxError",          &SplineCollider2DComponent::MaxError).DisplayName("Max Chord Error").Unit(FieldUnit::Length).Speed(0.25f).Range(0.1, 1000.0)
                .Field("MaxSegmentLength",  &SplineCollider2DComponent::MaxSegmentLength).DisplayName("Max Segment Length").Unit(FieldUnit::Length).Speed(5.0f).Range(5.0, 100000.0)
                .Field("Friction",          &SplineCollider2DComponent::Friction).Speed(0.02f).Range(0.0, 10.0)
                .Field("Restitution",       &SplineCollider2DComponent::Restitution).Speed(0.02f).Range(0.0, 2.0)
                .Field("RollingResistance", &SplineCollider2DComponent::RollingResistance).DisplayName("Rolling Resistance").Speed(0.01f).Range(0.0, 10.0)
                .Field("TangentSpeed",      &SplineCollider2DComponent::TangentSpeed).DisplayName("Tangent Speed (m/s)").Speed(0.1f)
                .Field("IsLoop",            &SplineCollider2DComponent::IsLoop).DisplayName("Closed Loop");

            const EnumDesc* navSpaceEnum = TypeRegistry::Get().FindEnum("NavSpaceMode");
            const EnumDesc* navObstacleEnum = TypeRegistry::Get().FindEnum("NavObstacleShape");
            auto isBoxObstacle = [](const NavObstacleComponent& c) { return c.Shape == NavObstacleComponent::ShapeKind::Box; };
            auto isCylObstacle = [](const NavObstacleComponent& c) { return c.Shape == NavObstacleComponent::ShapeKind::Cylinder; };
            auto isCarveEnabled = [](const NavObstacleComponent& c) { return c.Carve; };
            auto isCarveStationary = [](const NavObstacleComponent& c) { return c.Carve && c.CarveOnlyStationary; };
            auto isCarveContinuous = [](const NavObstacleComponent& c) { return c.Carve && !c.CarveOnlyStationary; };

            ReflectComponent<NavBoundsComponent>("NavBoundsComponent", "NavMesh Bounds", "Navigation")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("SpaceMode",           &NavBoundsComponent::SpaceMode).DisplayName("Space Mode").Enum(navSpaceEnum)
                .Field("HalfExtents",         &NavBoundsComponent::HalfExtents).DisplayName("Half Extents").Unit(FieldUnit::Length).Speed(10.0f)
                .Field("AgentRadiusMeters",   &NavBoundsComponent::AgentRadiusMeters).DisplayName("Agent Radius (m)").Speed(0.05f).Range(0.05, 20.0)
                .Field("AgentHeightMeters",   &NavBoundsComponent::AgentHeightMeters).DisplayName("Agent Height (m)").Speed(0.05f).Range(0.2, 20.0)
                .Field("MaxClimbMeters",      &NavBoundsComponent::MaxClimbMeters).DisplayName("Max Climb (m)").Speed(0.02f).Range(0.0, 5.0)
                .Field("MaxSlopeDegrees",     &NavBoundsComponent::MaxSlopeDegrees).DisplayName("Max Slope (deg)").Speed(1.0f).Range(5.0, 85.0)
                .Field("TileSizeMeters",      &NavBoundsComponent::TileSizeMeters).DisplayName("Tile Size (m)").Speed(1.0f).Range(4.0, 128.0)
                .Field("CellSizeMeters",      &NavBoundsComponent::CellSizeMeters).DisplayName("Cell Size (m)").Speed(0.01f).Range(0.05, 2.0)
                .Field("IncludeStaticMeshes", &NavBoundsComponent::IncludeStaticMeshes).DisplayName("Include Static Meshes")
                .Field("IncludeVoxelWorld",   &NavBoundsComponent::IncludeVoxelWorld).DisplayName("Include Voxel World")
                .Field("Include2DColliders",  &NavBoundsComponent::Include2DColliders).DisplayName("Include 2D Colliders")
                .Field("AutoBakeOnPlay",      &NavBoundsComponent::AutoBakeOnPlay).DisplayName("Auto Bake On Play")
                .Field("ShowDebug",           &NavBoundsComponent::ShowDebug).DisplayName("Show Debug Overlay")
                .Field("BakedAssetPath",      &NavBoundsComponent::BakedAssetPath).DisplayName("Baked .nnav Path").Placeholder("NavMesh/Main.nnav");

            ReflectComponent<NavModifierComponent>("NavModifierComponent", "NavMesh Modifier", "Navigation")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("HalfExtents", &NavModifierComponent::HalfExtents).DisplayName("Half Extents").Unit(FieldUnit::Length).Speed(5.0f)
                .Field("AreaId",      &NavModifierComponent::AreaId).DisplayName("Area ID (0=Block, 63=Walk)").Range(0.0, 63.0)
                .Field("IncludeIn2D", &NavModifierComponent::IncludeIn2D).DisplayName("Include In 2D");

            ReflectComponent<NavLinkComponent>("NavLinkComponent", "NavMesh Link", "Navigation")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("StartOffset",   &NavLinkComponent::StartOffset).DisplayName("Start Offset").Unit(FieldUnit::Length).Speed(5.0f)
                .Field("EndOffset",     &NavLinkComponent::EndOffset).DisplayName("End Offset").Unit(FieldUnit::Length).Speed(5.0f)
                .Field("RadiusMeters",  &NavLinkComponent::RadiusMeters).DisplayName("Radius (m)").Speed(0.05f).Range(0.1, 10.0)
                .Field("Bidirectional", &NavLinkComponent::Bidirectional)
                .Field("AreaId",        &NavLinkComponent::AreaId).DisplayName("Area ID").Range(1.0, 63.0);

            ReflectComponent<NavObstacleComponent>("NavObstacleComponent", "NavMesh Obstacle", "Navigation")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Shape",                  &NavObstacleComponent::Shape).Enum(navObstacleEnum).RebuildsInspector()
                .Field("HalfExtents",            &NavObstacleComponent::HalfExtents).DisplayName("Half Extents").Unit(FieldUnit::Length).Speed(5.0f).VisibleIf(isBoxObstacle)
                .Field("Radius",                 &NavObstacleComponent::Radius).Unit(FieldUnit::Length).Speed(2.0f).Range(1.0, 10000.0).VisibleIf(isCylObstacle)
                .Field("Height",                 &NavObstacleComponent::Height).Unit(FieldUnit::Length).Speed(5.0f).Range(1.0, 10000.0).VisibleIf(isCylObstacle)
                .Field("Carve",                  &NavObstacleComponent::Carve).RebuildsInspector()
                .Field("CarveOnlyStationary",    &NavObstacleComponent::CarveOnlyStationary).DisplayName("Carve Only Stationary").VisibleIf(isCarveEnabled).RebuildsInspector()
                .Field("TimeToStationary",       &NavObstacleComponent::TimeToStationary).DisplayName("Time To Stationary (s)").Speed(0.05f).Range(0.0, 10.0).VisibleIf(isCarveStationary)
                .Field("MoveThresholdMeters",    &NavObstacleComponent::MoveThresholdMeters).DisplayName("Move Threshold (m)").Speed(0.05f).Range(0.05, 10.0).VisibleIf(isCarveEnabled)
                .Field("RecarveIntervalSeconds", &NavObstacleComponent::RecarveIntervalSeconds).DisplayName("Recarve Interval (s)").Speed(0.02f).Range(0.0, 5.0).VisibleIf(isCarveContinuous)
                .Field("AvoidanceEnabled",       &NavObstacleComponent::AvoidanceEnabled).DisplayName("Local Avoidance (RVO)")
                .Field("Enabled",                &NavObstacleComponent::Enabled);

            ReflectComponent<NavAgentComponent>("NavAgentComponent", "NavMesh Agent", "Navigation")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("ProfileIndex",      &NavAgentComponent::ProfileIndex).DisplayName("Profile Index").Range(0.0, 16.0)
                .Field("RadiusMeters",      &NavAgentComponent::RadiusMeters).DisplayName("Radius (m)").Speed(0.05f).Range(0.05, 10.0)
                .Field("HeightMeters",      &NavAgentComponent::HeightMeters).DisplayName("Height (m)").Speed(0.05f).Range(0.2, 10.0)
                .Field("Speed",             &NavAgentComponent::Speed).Unit(FieldUnit::Length).Speed(10.0f).Range(1.0, 100000.0)
                .Field("Acceleration",      &NavAgentComponent::Acceleration).Unit(FieldUnit::Length).Speed(10.0f).Range(1.0, 100000.0)
                .Field("StoppingDistance",  &NavAgentComponent::StoppingDistance).DisplayName("Stopping Distance").Unit(FieldUnit::Length).Speed(2.0f).Range(0.0, 10000.0)
                .Field("SeparationWeight",  &NavAgentComponent::SeparationWeight).DisplayName("Separation Weight").Speed(0.1f).Range(0.0, 20.0)
                .Field("AutoRotate",        &NavAgentComponent::AutoRotate).DisplayName("Auto Rotate")
                .Field("ObstacleAvoidance", &NavAgentComponent::ObstacleAvoidance).DisplayName("Obstacle Avoidance")
                .Field("Enabled",           &NavAgentComponent::Enabled);
        }
    }

    void EnsureCoreComponentReflectionRegistered()
    {
        static std::once_flag s_Once;
        std::call_once(s_Once, []()
        {
            RegisterSharedEnumsAndStructs();
            RegisterSprite2DEnums();
            RegisterLightingComponents();
            RegisterRenderingComponents();
            RegisterPhysicsComponents();
            RegisterAudioAnimationWorldComponents();
            RegisterComplexHybridComponents();
            RegisterComponents2D();
        });
    }
}
