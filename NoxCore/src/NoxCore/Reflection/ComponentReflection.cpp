#include "ComponentReflection.h"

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
                .Field("AngularDiameter", &DirectionalLightComponent::AngularDiameter).DisplayName("Angular Diameter").Speed(0.05f).Range(0.0, 20.0).Format("{:.2f}").Unit(FieldUnit::Degrees)
                .Field("ShadowSamples",   &DirectionalLightComponent::ShadowSamples).DisplayName("Shadow Samples").Range(1.0, 16.0);

            ReflectComponent<PointLightComponent>("PointLightComponent", "Point Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",         &PointLightComponent::Color, FieldKind::Color3).Animatable()
                .Field("Intensity",     &PointLightComponent::Intensity).Speed(0.5f).Range(0.0, 1000.0).Animatable()
                .Field("Range",         &PointLightComponent::Range).Unit(FieldUnit::Length).Animatable()
                .Field("Radius",        &PointLightComponent::Radius).DisplayName("Source Radius").Unit(FieldUnit::Length)
                .Field("ShadowSamples", &PointLightComponent::ShadowSamples).DisplayName("Shadow Samples").Range(1.0, 16.0);

            ReflectComponent<SpotLightComponent>("SpotLightComponent", "Spot Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",         &SpotLightComponent::Color, FieldKind::Color3).Animatable()
                .Field("Intensity",     &SpotLightComponent::Intensity).Speed(0.5f).Range(0.0, 1000.0).Animatable()
                .Field("Range",         &SpotLightComponent::Range).Unit(FieldUnit::Length).Animatable()
                .Field("InnerAngle",    &SpotLightComponent::InnerAngle)
                    .DisplayName("Inner Angle").Speed(0.5f).Range(0.0, 89.0).Format("{:.1f}").Unit(FieldUnit::Degrees).Animatable()
                    .OnChanged([](SpotLightComponent& c) { c.OuterAngle = std::max(c.OuterAngle, c.InnerAngle); })
                .Field("OuterAngle",    &SpotLightComponent::OuterAngle)
                    .DisplayName("Outer Angle").Speed(0.5f).Range(0.0, 89.0).Format("{:.1f}").Unit(FieldUnit::Degrees).Animatable()
                    .OnChanged([](SpotLightComponent& c) { c.InnerAngle = std::min(c.InnerAngle, c.OuterAngle); })
                .Field("Radius",        &SpotLightComponent::Radius).DisplayName("Source Radius").Unit(FieldUnit::Length)
                .Field("ShadowSamples", &SpotLightComponent::ShadowSamples).DisplayName("Shadow Samples").Range(1.0, 16.0);

            ReflectComponent<RectLightComponent>("RectLightComponent", "Rect Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",     &RectLightComponent::Color, FieldKind::Color3).Animatable()
                .Field("Intensity", &RectLightComponent::Intensity).Speed(0.25f).Range(0.0, 10000.0).Animatable()
                .Field("Width",     &RectLightComponent::Width).Unit(FieldUnit::Length)
                .Field("Height",    &RectLightComponent::Height).Unit(FieldUnit::Length)
                .Field("Range",     &RectLightComponent::Range).Unit(FieldUnit::Length);

            ReflectComponent<DiscLightComponent>("DiscLightComponent", "Disc Light", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",     &DiscLightComponent::Color, FieldKind::Color3).Animatable()
                .Field("Intensity", &DiscLightComponent::Intensity).Speed(0.25f).Range(0.0, 10000.0).Animatable()
                .Field("Radius",    &DiscLightComponent::Radius).Unit(FieldUnit::Length)
                .Field("Range",     &DiscLightComponent::Range).Unit(FieldUnit::Length);

            ReflectComponent<ReflectionProbeComponent>("ReflectionProbeComponent", "Reflection Probe", "Lighting")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Extents",       &ReflectionProbeComponent::Extents).Unit(FieldUnit::Length)
                .Field("BlendDistance", &ReflectionProbeComponent::BlendDistance).DisplayName("Blend Distance").Unit(FieldUnit::Length)
                .Field("Intensity",     &ReflectionProbeComponent::Intensity).Speed(0.02f).Range(0.0, 16.0).Animatable()
                .Field("Resolution",    &ReflectionProbeComponent::Resolution).Enum(reg.FindEnum("ReflectionProbeResolution"));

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
                .Field("TextureHandle", &SpriteRendererComponent::Texture).DisplayName("Texture").AssetTypes({ AssetType::Texture2D })
                .Field("TilingFactor",  &SpriteRendererComponent::TilingFactor).DisplayName("Tiling").Speed(0.05f).Range(0.01, 100.0);

            ReflectComponent<CircleRendererComponent>("CircleRendererComponent", "Circle Renderer", "Rendering")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Color",     &CircleRendererComponent::Color, FieldKind::Color4).Animatable()
                .Field("Thickness", &CircleRendererComponent::Thickness).Range(0.0, 1.0).Slider()
                .Field("Fade",      &CircleRendererComponent::Fade).Speed(0.001f).Range(0.0, 1.0);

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
                    .Tooltip("The default terrain (grass, dirt, stone, iron ore, caves); off: only the stamped model")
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
                .Field("FallingPieces",   &VoxelWorldComponent::FallingPieces)
                    .DisplayName("Falling Pieces")
                    .Tooltip("In Play: a dig takes out what it leaves unconnected to the ground (a pillar cut at its foot, an overhang dug "
                             "free) and drops it as a physics body that can be dug further. Multiplayer: the server's pieces, the same in "
                             "every window")
                .Field("MaxPieceVoxels",  &VoxelWorldComponent::MaxPieceVoxels)
                    .DisplayName("Max Piece Voxels").Range(1.0, 1000000.0)
                    .Tooltip("The largest group of voxels that can fall: a larger one counts as attached (cave ceilings, the terrain)")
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
                .Field("FixedRotation", &RigidBody2DComponent::FixedRotation).DisplayName("Fixed Rotation");

            ReflectComponent<BoxCollider2DComponent>("BoxCollider2DComponent", "Box Collider 2D", "Physics 2D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Offset",               &BoxCollider2DComponent::Offset).Speed(0.05f)
                .Field("Size",                 &BoxCollider2DComponent::Size).DisplayName("Half Size").Speed(0.05f)
                .Field("Density",              &BoxCollider2DComponent::Density).Speed(0.05f).Range(0.0, 100.0)
                .Field("Friction",             &BoxCollider2DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution",          &BoxCollider2DComponent::Restitution).Range(0.0, 1.0).Slider()
                .Field("RestitutionThreshold", &BoxCollider2DComponent::RestitutionThreshold).Hidden()
                .Field("RollingResistance",    &BoxCollider2DComponent::RollingResistance).Hidden()
                .Field("TangentSpeed",         &BoxCollider2DComponent::TangentSpeed).Hidden();

            ReflectComponent<CircleCollider2DComponent>("CircleCollider2DComponent", "Circle Collider 2D", "Physics 2D")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
                .Field("Offset",               &CircleCollider2DComponent::Offset).Speed(0.05f)
                .Field("Radius",               &CircleCollider2DComponent::Radius).Unit(FieldUnit::Length)
                .Field("Density",              &CircleCollider2DComponent::Density).Speed(0.05f).Range(0.0, 100.0)
                .Field("Friction",             &CircleCollider2DComponent::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution",          &CircleCollider2DComponent::Restitution).Range(0.0, 1.0).Slider()
                .Field("RestitutionThreshold", &CircleCollider2DComponent::RestitutionThreshold).Hidden()
                .Field("RollingResistance",    &CircleCollider2DComponent::RollingResistance).Hidden()
                .Field("TangentSpeed",         &CircleCollider2DComponent::TangentSpeed).Hidden();
        }

        void RegisterAudioAnimationWorldComponents()
        {
            auto& reg = TypeRegistry::Get();

            ReflectComponent<BoneSocketComponent>("BoneSocketComponent", "Bone Socket", "Animation")
                .Flags(TypeFlags::Removable | TypeFlags::McpEditable)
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
                .Field("SubmeshCount", &MeshComponent::SubmeshCount).DisplayName("Submesh Count");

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
                .Field("AutoExposureMaxEV",    &CameraComponent::AutoExposureMaxEV).DisplayName("Max EV").Speed(0.1f).Range(-16.0, 16.0);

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
                .Field("Intensity",    &ParticleEmitterComponent::Intensity).DisplayName("Intensity (HDR)").Speed(0.1f).Range(0.0, 50.0).Animatable();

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
        }
    }

    void EnsureCoreComponentReflectionRegistered()
    {
        static std::once_flag s_Once;
        std::call_once(s_Once, []()
        {
            RegisterSharedEnumsAndStructs();
            RegisterLightingComponents();
            RegisterRenderingComponents();
            RegisterPhysicsComponents();
            RegisterAudioAnimationWorldComponents();
            RegisterComplexHybridComponents();
        });
    }
}
