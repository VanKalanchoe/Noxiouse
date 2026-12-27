#include "Scene.h"
#include "NoxCore/UI/GameUIManager.h"
#include "NoxCore/Core/GameControl.h"
#include "NoxCore/Core/Input.h"
#include "WorldTransforms.h"

#include <atomic>
#include "ModelInstance.h"
#include "PrefabInstance.h"
#include "ParticleSystem.h"

#include <box2d/box2d.h>
#include <algorithm>
#include <chrono>
#include <future>
#include <cfloat>
#include <functional>
#include <unordered_set>
#include <thread>

#include "Entity.h"
#include "Components.h"
#include "FirstPersonView.h"
#include "SceneGraph.h"
#include "SceneLoader.h"
#include "NoxCore/Animation/AnimPose.h"
#include "NoxCore/Math/Math.h"
#include "NoxCore/Animation/Timeline.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Audio/AudioClip.h"
#include "NoxCore/Audio/AudioEngine.h"
#include "NoxCore/Audio/AudioGraph.h"
#include "NoxCore/Audio/AudioMixer.h"
#include "NoxCore/Audio/GameMusic.h"
#include "NoxCore/Audio/SpatialAudio.h"
#include "NoxCore/Asset/Material.h"
#include "NoxCore/Asset/VolumeAsset.h"
#include "NoxCore/Asset/VfxAsset.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/NodeGraph/NodeGraphAsset.h"
#include "NoxCore/Physics/Physics2D.h"
#include "NoxCore/Physics/Physics2DWorld.h"
#include "NoxCore/Tilemap/TilemapData.h"
#include "NoxCore/Physics/Physics3DScene.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Navigation/NavWorld.h"
#include "NoxCore/Navigation/SceneNavigation.h"
#include "NoxCore/Renderer/DynamicMesh.h"
#include "NoxCore/Scripting/ScriptEngine.h"
#include "NoxCore/Input/InputSystem.h"
#include "NoxCore/Project/PlayerSettings.h"
#include "NoxCore/Voxel/VoxelCollision.h"
#include "NoxCore/Voxel/VoxelEdits.h"
#include "NoxCore/Core/Hash.h"
#include "NoxCore/Voxel/VoxelWorld.h"
#include "NoxCore/Voxel/VoxelWorldGenAsset.h"
#include "NoxCore/Voxel/VoxelChunk.h"
#include "NoxCore/Voxel/VoxelDebris.h"
#include "NoxCore/Voxel/VoxelGpuData.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"
#include "NoxCore/Voxel/VoxelChunkMesher.h"
#include "NoxCore/Voxel/VoxelConnectivity.h"
#include "NoxCore/Renderer/VoxelChunkMeshes.h"
#include "NoxCore/Scene/InstanceBatches.h"
#include "NoxCore/Renderer/VoxelFarLandMeshes.h"
#include <NoxTasks/JobSystem.h>

namespace Nox
{
    // The scene's sun: its first directional light, or the procedural sky's own sun when there is none (SubmitLights
    // submits that one as the scene's light).
    struct SceneSun
    {
        glm::vec3 Direction = DefaultSkySunDirection(); // towards the sun, not normalized
        glm::vec3 Illuminance = glm::vec3(DefaultSkySunIntensity);
        float AngularRadius = 0.004675f;
    };

    static glm::vec3 LightTemperatureTint(float temperature)
    {
        // Planckian locus in CIE 1960 UCS (Krystek), then XYZ with Y=1 to linear sRGB.
        // Keep luminance, including channels above 1. Intensity remains independent of tint.
        const double t = glm::clamp(double(temperature), 1700.0, 12000.0);
        const double u = (0.860117757 + 1.54118254e-4*t + 1.28641212e-7*t*t) /
                         (1.0 + 8.42420235e-4*t + 7.08145163e-7*t*t);
        const double v = (0.317398726 + 4.22806245e-5*t + 4.20481691e-8*t*t) /
                         (1.0 - 2.89741816e-5*t + 1.61456053e-7*t*t);
        const double x = 1.5*u/v, z = (2.0 - 0.5*u - 5.0*v)/v;
        return glm::max(glm::vec3(3.2404542*x - 1.5371385 - 0.4985314*z,
                                          -0.969266*x + 1.8760108 + 0.041556*z,
                                          0.0556434*x - 0.2040259 + 1.0572252*z), glm::vec3(0.f));
    }

    glm::vec3 DirectionalLightComponent::EffectiveColor() const
    {
        return UseTemperature ? Color * LightTemperatureTint(Temperature) : Color;
    }

    glm::vec3 PointLightComponent::EffectiveColor() const
    {
        return UseTemperature ? Color * LightTemperatureTint(Temperature) : Color;
    }

    glm::vec3 SpotLightComponent::EffectiveColor() const
    {
        return UseTemperature ? Color * LightTemperatureTint(Temperature) : Color;
    }

    glm::vec3 RectLightComponent::EffectiveColor() const
    {
        return UseTemperature ? Color * LightTemperatureTint(Temperature) : Color;
    }

    glm::vec3 DiscLightComponent::EffectiveColor() const
    {
        return UseTemperature ? Color * LightTemperatureTint(Temperature) : Color;
    }

    static SceneSun FindSun(entt::registry& registry)
    {
        SceneSun sun;
        auto lights = registry.view<WorldTransformComponent, DirectionalLightComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : lights)
        {
            auto [wtc, light] = lights.get<WorldTransformComponent, DirectionalLightComponent>(entity);
            // Renderer::SubmitLight's convention: the light shines along its local -Z, the sun is the other way.
            sun.Direction = -(Math::Basis(wtc.WorldMatrix) * glm::vec3(0.0f, 0.0f, -1.0f));
            sun.Illuminance = light.EffectiveColor() * light.Intensity;
            sun.AngularRadius = glm::radians(glm::max(light.AngularDiameter, 0.0f)) * 0.5f;
            break;
        }
        return sun;
    }

    // The atmosphere a procedural sky has (the air the sun and moon shine through).
    static SkyAtmosphereSettings MakeSkyAir(const EnvironmentLightComponent& environment)
    {
        SkyAtmosphereSettings air;
        air.RayleighScale = environment.RayleighScale;
        air.MieScale = environment.MieScale;
        air.OzoneScale = environment.OzoneScale;
        air.AltitudeKm = environment.AltitudeKm;
        return air;
    }

    // The sun and the moon of a procedural sky as they light the scene. Seen through the air (SunThroughAtmosphere) the sun is
    // yellow-white at noon, red at sunset and gone below the horizon. The moon lights the scene and the sky once it counts next
    // to the sun (after sunset in practice: by day it would only cost a shadow ray per pixel). Without a procedural sky the
    // sun is the Directional Light as set and there is no moon.
    struct SkyLights
    {
        SceneSun Sun;
        glm::vec3 SunTransmittance{ 1.0f };
        bool MoonLights = false;
        glm::vec3 MoonDirection{ 0.0f, -1.0f, 0.0f };
        glm::vec3 MoonIlluminance{ 0.0f };     // above the air, its lit fraction included
        glm::vec3 MoonFull{ 0.0f };            // a full moon's (its disc); 0 = no moon
        glm::vec3 MoonTransmittance{ 0.0f };
        float MoonAngularRadius = 0.0046f;
        float StarIntensity = 0.0f;
    };

    static float Luminance(const glm::vec3& color)
    {
        return glm::dot(color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    }

    static SkyLights ResolveSkyLights(entt::registry& registry, const EnvironmentLightComponent* environment)
    {
        SkyLights lights;
        lights.Sun = FindSun(registry);
        if (!environment || environment->Source != EnvironmentSource::ProceduralSky)
            return lights;

        const SkyAtmosphereSettings air = MakeSkyAir(*environment);
        const glm::vec3 sunDirection = glm::normalize(lights.Sun.Direction);
        if (environment->SunThroughAtmosphere)
            lights.SunTransmittance = Renderer::ComputeSkyTransmittance(air, sunDirection, lights.Sun.AngularRadius);

        if (environment->Moon && environment->MoonIntensity > 0.0f)
        {
            glm::vec3 moonDirection = -sunDirection;
            if (!environment->MoonOppositeSun)
            {
                const float elevation = glm::radians(glm::clamp(environment->MoonElevation, -90.0f, 90.0f));
                const float azimuth = glm::radians(environment->MoonAzimuth);
                moonDirection = glm::vec3(std::cos(elevation) * std::sin(azimuth), std::sin(elevation), std::cos(elevation) * std::cos(azimuth));
            }
            lights.MoonDirection = moonDirection;
            lights.MoonAngularRadius = glm::radians(glm::max(environment->MoonAngularDiameter, 0.01f)) * 0.5f;
            lights.MoonFull = glm::max(environment->MoonColor, glm::vec3(0.0f)) * environment->MoonIntensity;
            // The lit fraction of its disc: all of it opposite the sun (full), none next to it (new).
            const float litFraction = 0.5f * (1.0f - glm::dot(sunDirection, moonDirection));
            lights.MoonIlluminance = lights.MoonFull * litFraction;
            lights.MoonTransmittance = environment->SunThroughAtmosphere
                ? Renderer::ComputeSkyTransmittance(air, moonDirection, lights.MoonAngularRadius)
                : glm::vec3(moonDirection.y > 0.0f ? 1.0f : 0.0f);
            const float sunAtGround = Luminance(lights.Sun.Illuminance * lights.SunTransmittance);
            const float moonAtGround = Luminance(lights.MoonIlluminance * lights.MoonTransmittance);
            lights.MoonLights = moonAtGround > 0.0f && moonAtGround > 0.01f * sunAtGround;
        }

        // The stars come out as the sky darkens: none while the sun is up, all from 12 degrees below the horizon (nautical dusk).
        if (environment->Stars)
        {
            const float sunElevation = glm::degrees(std::asin(glm::clamp(sunDirection.y, -1.0f, 1.0f)));
            lights.StarIntensity = glm::max(environment->StarIntensity, 0.0f) * glm::smoothstep(0.0f, 12.0f, -sunElevation);
        }
        return lights;
    }

    // A directional light's rotation whose -Z (the way it shines) points away from `towardLight`.
    static glm::mat4 DirectionalLightTransform(const glm::vec3& towardLight)
    {
        const glm::vec3 forward = -glm::normalize(towardLight);
        const glm::vec3 up = std::abs(forward.y) > 0.999f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
        return glm::toMat4(glm::quatLookAt(forward, up));
    }

    // The procedural sky's settings: the atmosphere from the component, the sun and moon from the scene.
    static SkyAtmosphereSettings MakeSkyAtmosphereSettings(entt::registry& registry, const EnvironmentLightComponent& environment)
    {
        SkyAtmosphereSettings settings;
        const SkyLights lights = ResolveSkyLights(registry, &environment);
        const SceneSun& sun = lights.Sun;
        settings.SunDirection = sun.Direction;
        settings.SunIlluminance = sun.Illuminance; // the same sun lights the sky and the ground
        settings.SunAngularRadius = sun.AngularRadius;
        settings.GroundAlbedo = environment.GroundAlbedo;
        settings.RayleighScale = environment.RayleighScale;
        settings.MieScale = environment.MieScale;
        settings.OzoneScale = environment.OzoneScale;
        settings.MieAnisotropy = environment.MieAnisotropy;
        settings.AltitudeKm = environment.AltitudeKm;
        settings.AerialPerspectiveScale = environment.AerialPerspectiveScale;
        settings.Clouds = environment.Clouds;
        settings.CloudCoverage = environment.CloudCoverage;
        settings.CloudDensity = environment.CloudDensity;
        settings.CloudBottomKm = environment.CloudBottomKm;
        settings.CloudThicknessKm = environment.CloudThicknessKm;
        settings.CloudScaleKm = environment.CloudScaleKm;
        settings.CloudOffsetKm = environment.CloudOffsetKm;
        settings.CloudWindKmPerSecond = environment.CloudWind / 1000.0f;
        settings.MoonDirection = lights.MoonDirection;
        settings.MoonIlluminance = lights.MoonLights ? lights.MoonIlluminance : glm::vec3(0.0f);
        settings.MoonDiscIlluminance = lights.MoonFull;
        settings.MoonAngularRadius = lights.MoonAngularRadius;
        settings.StarIntensity = lights.StarIntensity;
        return settings;
    }

    // The scene's environment: the first enabled component with something to show, or null.
    static const EnvironmentLightComponent* FindEnvironment(entt::registry& registry)
    {
        auto view = registry.view<EnvironmentLightComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : view)
        {
            const auto& environment = view.get<EnvironmentLightComponent>(entity);
            if (environment.Enabled && (environment.Source == EnvironmentSource::ProceduralSky || !environment.TexturePath.empty()))
                return &environment;
        }
        return nullptr;
    }

    void Scene::SetRenderer(Renderer* renderer)
    {
        m_renderer = renderer;
        if (!m_renderer)
            return;

        // Environment settings are scene data, not global renderer defaults. The first
        // enabled component owns the scene environment; multiple environments are not
        // physically meaningful for the current IBL pipeline.
        // Called on the main thread every frame (editor and runtime player): the one place the environment is applied,
        // since changing it waits for the GPU and rebuilds the IBL set.
        const EnvironmentLightComponent* environment = FindEnvironment(m_Registry);
        if (!environment)
            m_renderer->SetEnvironmentMap({});
        else if (environment->Source == EnvironmentSource::ProceduralSky)
            m_renderer->SetProceduralSky(MakeSkyAtmosphereSettings(m_Registry, *environment));
        else
            m_renderer->SetEnvironmentMap(Project::GetActiveAssetDirectory() / environment->TexturePath, environment->Rotation);

        HeightFogSettings fog;
        if (environment && environment->HeightFog)
        {
            fog.Enabled = true;
            fog.DensityPerKm = environment->FogDensity;
            fog.FalloffPerKm = environment->FogHeightFalloff;
            fog.BaseHeight = environment->FogHeight;
            fog.StartDistance = environment->FogStartDistance;
            fog.MaxOpacity = environment->FogMaxOpacity;
            fog.Color = environment->FogColor;
            fog.FromEnvironment = environment->FogFromEnvironment;
            // The glow towards the sun is of the light that gets through the air (none once it has set).
            const SkyLights lights = ResolveSkyLights(m_Registry, environment);
            fog.SunDirection = lights.Sun.Direction;
            fog.SunColor = lights.Sun.Illuminance * lights.SunTransmittance * environment->FogSunScattering;
            fog.SunExponent = environment->FogSunExponent;
        }
        m_renderer->SetHeightFog(fog);

        // The water the camera is in or over, else the nearest.
        WaterSettings water;
        double nearest = std::numeric_limits<double>::max();
        const glm::dvec3 eye = m_renderer->GetCameraWorldPosition();
        const double unit = WorldUnits::FromMeters(1.0f);
        const auto waters = m_Registry.view<WaterComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (const entt::entity entity : waters)
        {
            const auto [component, world] = waters.get<WaterComponent, WorldTransformComponent>(entity);
            if (!component.Enabled)
                continue;
            constexpr double Endless = 1.0e7; // metres
            const glm::dvec3 at(world.WorldMatrix[3]);
            const glm::dvec2 half = glm::dvec2(component.Size.x > 0.0f ? component.Size.x * 0.5 : Endless, component.Size.y > 0.0f ? component.Size.y * 0.5 : Endless) * unit;
            const glm::dvec2 centre(at.x, at.z);
            const double distance = glm::length(glm::max(glm::abs(glm::dvec2(eye.x, eye.z) - centre) - half, glm::dvec2(0.0)));
            if (distance >= nearest)
                continue;
            nearest = distance;
            water.Enabled = true;
            water.Min = { centre.x - half.x, at.y - (component.Depth > 0.0f ? component.Depth : Endless) * unit, centre.y - half.y };
            water.Max = { centre.x + half.x, at.y, centre.y + half.y };
            water.Extinction = -glm::log(glm::clamp(component.Color, 0.001f, 0.999f)) / std::max(component.Visibility, 0.01f);
            water.ScatterColor = glm::max(component.ScatterColor, glm::vec3(0.0f));
            water.Caustics = std::max(component.Caustics, 0.0f);
        }
        if (water.Enabled)
        {
            const SkyLights lights = ResolveSkyLights(m_Registry, environment);
            water.SunDirection = lights.Sun.Direction;
            water.SunColor = lights.Sun.Illuminance * lights.SunTransmittance * std::max(lights.Sun.Direction.y, 0.0f) / glm::pi<float>();
        }
        m_renderer->SetWater(water);
    }

    template <typename... Component>
    static void CopyComponent(entt::registry& dst, const entt::registry& src,
                              const std::unordered_map<UUID, entt::entity>& enttMap)
    {
        ([&]()
        {
            auto view = src.view<Component>();
            for (auto srcEntity : view)
            {
                entt::entity dstEntity = enttMap.at(src.get<IDComponent>(srcEntity).ID);

                auto& srcComponent = src.get<Component>(srcEntity);
                dst.emplace_or_replace<Component>(dstEntity, srcComponent);
            }
        }(), ...);
    }

    template <typename... Component>
    static void CopyComponent(ComponentGroup<Component...>, entt::registry& dst, entt::registry& src,
                              const std::unordered_map<UUID, entt::entity>& enttMap)
    {
        CopyComponent<Component...>(dst, src, enttMap);
    }

    template <typename... Component>
    static void CopyComponentIfExists(Entity dst, Entity src)
    {
        ([&]()
        {
            if (src.HasComponent<Component>())
                dst.AddOrReplaceComponent<Component>(src.GetComponent<Component>());
        }(), ...);
    }

    template <typename... Component>
    static void CopyComponentIfExists(ComponentGroup<Component...>, Entity dst, Entity src)
    {
        CopyComponentIfExists<Component...>(dst, src);
    }

    namespace
    {
        // Non-component data the systems write; named in their declared access.
        struct MovedEntities {};
        struct LightSubmission {};
        struct Renderer2DSubmission {};
        struct ParticleSubmission {};
        struct PostProcessSubmission {};
        struct VoxelWorldSubmission {};

        // Identifies the scene that owns the renderer's GPU scene (a scene address can be reused by the next scene). Atomic: scenes are
        // made on workers too (a world cell cooked on save).
        std::atomic<uint64_t> s_NextSceneID{ 1 };
    }

    template <typename... Component>
    static void CreateComponentStorages(ComponentGroup<Component...>, entt::registry& registry)
    {
        ((void)registry.storage<Component>(), ...);
    }

    struct Scene::SplineGeometryState
    {
        struct CompletedMesh
        {
            UUID EntityId = 0;
            uint64_t Signature = 0;
            AssetHandle MaterialOverride = 0;
            std::vector<DynamicMeshes::Section> Sections;
        };

        std::vector<NoxTasks::TaskFuture<CompletedMesh>> PendingMeshJobs;
        struct CompletedNavBake
        {
            std::shared_ptr<NavWorld> World;
            bool Success = false;
            bool SaveAsset = false;
            std::filesystem::path SavePath;
        };
        NoxTasks::TaskFuture<CompletedNavBake> PendingNavBake;
    };

    namespace
    {
        uint64_t HashMix(uint64_t h, uint64_t v)
        {
            h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }

        template <typename T>
        uint64_t HashValue(uint64_t h, const T& val)
        {
            uint64_t bits = 0;
            static_assert(sizeof(T) <= sizeof(uint64_t));
            std::memcpy(&bits, &val, sizeof(T));
            return HashMix(h, bits);
        }

        uint64_t HashSplineCurve(uint64_t h, const SplineCurve& curve)
        {
            h = HashValue(h, static_cast<uint8_t>(curve.GetDimension()));
            h = HashValue(h, static_cast<uint8_t>(curve.GetUpMode()));
            h = HashValue(h, static_cast<uint8_t>(curve.IsClosed() ? 1 : 0));
            const auto& knots = curve.GetKnots();
            h = HashMix(h, static_cast<uint64_t>(knots.size()));
            for (const SplineKnot& k : knots)
            {
                h = HashValue(h, k.Position.x);
                h = HashValue(h, k.Position.y);
                h = HashValue(h, k.Position.z);
                h = HashValue(h, k.TangentIn.x);
                h = HashValue(h, k.TangentIn.y);
                h = HashValue(h, k.TangentIn.z);
                h = HashValue(h, k.TangentOut.x);
                h = HashValue(h, k.TangentOut.y);
                h = HashValue(h, k.TangentOut.z);
                h = HashValue(h, k.Roll);
                h = HashValue(h, k.Scale.x);
                h = HashValue(h, k.Scale.y);
                h = HashValue(h, static_cast<uint8_t>(k.Mode));
            }
            return h;
        }

        uint64_t HashSplineMeshSignature(const SplineCurve& curve, const SplineMeshComponent& comp)
        {
            uint64_t h = 0xcbf29ce484222325ULL;
            h = HashSplineCurve(h, curve);
            h = HashValue(h, static_cast<uint64_t>(comp.SourceMesh));
            h = HashValue(h, static_cast<uint64_t>(comp.Material));
            h = HashValue(h, static_cast<uint8_t>(comp.Profile));
            h = HashValue(h, static_cast<uint8_t>(comp.ForwardAxis));
            h = HashValue(h, static_cast<uint8_t>(comp.TileMode));
            h = HashValue(h, comp.StartDistance);
            h = HashValue(h, comp.EndDistance);
            h = HashValue(h, comp.CrossSectionScale.x);
            h = HashValue(h, comp.CrossSectionScale.y);
            h = HashValue(h, comp.ProfileWidth);
            h = HashValue(h, comp.ProfileHeight);
            h = HashValue(h, comp.RadialSegments);
            h = HashValue(h, comp.MaxError);
            h = HashValue(h, comp.MaxSegmentLength);
            h = HashValue(h, comp.RollStartDegrees);
            h = HashValue(h, comp.RollEndDegrees);
            h = HashValue(h, comp.UvScale.x);
            h = HashValue(h, comp.UvScale.y);
            h = HashValue(h, static_cast<uint8_t>(comp.CapEnds ? 1 : 0));
            return h;
        }

        uint64_t HashSplineInstancerSignature(const SplineCurve& curve, const SplineInstancerComponent& comp)
        {
            uint64_t h = 0x84222325cbf29ce4ULL;
            h = HashSplineCurve(h, curve);
            h = HashValue(h, static_cast<uint64_t>(comp.Mesh));
            h = HashValue(h, static_cast<uint64_t>(comp.Material));
            h = HashValue(h, comp.Spacing);
            h = HashValue(h, comp.Count);
            h = HashValue(h, comp.StartOffset);
            h = HashValue(h, comp.EndOffset);
            h = HashValue(h, comp.LocalOffset.x);
            h = HashValue(h, comp.LocalOffset.y);
            h = HashValue(h, comp.LocalOffset.z);
            h = HashValue(h, comp.LocalRotationDegrees.x);
            h = HashValue(h, comp.LocalRotationDegrees.y);
            h = HashValue(h, comp.LocalRotationDegrees.z);
            h = HashValue(h, comp.InstanceScale.x);
            h = HashValue(h, comp.InstanceScale.y);
            h = HashValue(h, comp.InstanceScale.z);
            h = HashValue(h, static_cast<uint8_t>(comp.AlignToSpline ? 1 : 0));
            return h;
        }

        std::vector<DynamicMeshes::Section> BuildSplineMeshSectionsWorker(
            const SplineCurve& curve,
            const SplineMeshComponent& compSnapshot,
            const std::filesystem::path& assetDir,
            const AssetMetadata& sourceMeta,
            bool hasSourceMeta)
        {
            std::vector<DynamicMeshes::Section> sections;
            if (!curve.IsValid())
                return sections;

            if (compSnapshot.Profile == SplineProfileKind::SourceMesh && compSnapshot.SourceMesh != 0 && hasSourceMeta)
            {
                const std::optional<CookedMesh> cooked = MeshImporter::ReadCookedMesh(assetDir, sourceMeta);
                if (cooked)
                {
                    SplineMeshDeformParams deform;
                    deform.ForwardAxis = compSnapshot.ForwardAxis;
                    deform.TileMode = compSnapshot.TileMode;
                    deform.StartDistance = compSnapshot.StartDistance;
                    deform.EndDistance = compSnapshot.EndDistance;
                    deform.CrossSectionScale = compSnapshot.CrossSectionScale;
                    deform.RollStartDegrees = compSnapshot.RollStartDegrees;
                    deform.RollEndDegrees = compSnapshot.RollEndDegrees;
                    deform.UvScale = compSnapshot.UvScale;

                    std::vector<SplineSourceSubmesh> sources;
                    sources.reserve(cooked->Submeshes.size());
                    size_t segmentVertices = 0;
                    float forwardMin = std::numeric_limits<float>::max();
                    float forwardMax = std::numeric_limits<float>::lowest();
                    for (size_t subIdx = 0; subIdx < cooked->Submeshes.size(); ++subIdx)
                    {
                        const MeshData& meshData = cooked->Submeshes[subIdx];
                        SplineSourceSubmesh src;
                        src.MaterialIndex = static_cast<uint32_t>(subIdx);

                        // Extract LOD0 meshlet triangles into flat source vertex/index buffers.
                        for (size_t d = 0; d < meshData.Draws.size() && d < meshData.Bounds.size(); ++d)
                        {
                            if (meshData.Bounds[d].lodLevel != 0)
                                continue;
                            const shaderio::MeshletDraw& draw = meshData.Draws[d];
                            for (uint32_t t = 0; t < draw.triangleCount; ++t)
                            {
                                for (uint32_t c = 0; c < 3; ++c)
                                {
                                    const uint32_t vIdx = draw.globalVertexOffset +
                                        meshData.MeshletVertices[draw.vertexOffset + meshData.MeshletTriangles[draw.triangleOffset + t * 3 + c]];
                                    const shaderio::Vertex& v = meshData.Vertices[vIdx];
                                    src.Indices.push_back(static_cast<uint32_t>(src.Positions.size()));
                                    src.Positions.push_back(v.pos);
                                    src.Normals.push_back(v.normal);
                                    src.UVs.push_back(v.uv0);
                                    if (meshData.VertexColors)
                                        src.Colors.push_back(v.color);
                                }
                            }
                        }

                        if (src.Positions.empty() || src.Indices.empty())
                            continue;
                        segmentVertices += src.Positions.size();
                        SplineMeshBuilder::MeasureForwardExtent(src.Positions, deform.ForwardAxis, forwardMin, forwardMax);
                        sources.push_back(std::move(src));
                    }

                    // One tile length for the whole mesh: a submesh shorter than the others keeps its place in each tile. The number
                    // of tiles is bounded by memory only, the same for every submesh.
                    deform.SourceForwardMin = forwardMin;
                    deform.SourceForwardMax = forwardMax;
                    constexpr size_t maxSplineMeshVertices = 4'000'000;
                    deform.MaxRepeatCount = static_cast<uint32_t>(std::max<size_t>(1, maxSplineMeshVertices / std::max<size_t>(1, segmentVertices)));

                    for (const SplineSourceSubmesh& src : sources)
                    {
                        const size_t subIdx = src.MaterialIndex;
                        SplineMeshBuildResult built = SplineMeshBuilder::DeformSubmeshAlongSpline(curve, src, deform);
                        if (built.Empty())
                            continue;
                        if (built.RepeatCount < built.WantedRepeatCount && &src == &sources.front())
                            NOX_CORE_WARN("Spline Mesh: '{}' would repeat {} times along this spline; the limit for a mesh of this size is {}, so its "
                                          "copies are stretched. Split the spline into shorter ones.",
                                          sourceMeta.FilePath.generic_string(), built.WantedRepeatCount, built.RepeatCount);

                        DynamicMeshes::Section sec;
                        sec.Positions = std::move(built.Positions);
                        sec.Normals = std::move(built.Normals);
                        sec.UVs = std::move(built.UVs);
                        sec.Colors = std::move(built.Colors);
                        sec.Indices = std::move(built.Indices);
                        if (subIdx < cooked->Materials.size())
                            sec.Material = cooked->Materials[subIdx];
                        else
                            sec.Material.Name = "Spline Mesh";
                        sections.push_back(std::move(sec));
                    }
                }
            }
            else
            {
                SplineProfileParams prof;
                prof.Kind = (compSnapshot.Profile == SplineProfileKind::SourceMesh) ? SplineProfileKind::Ribbon : compSnapshot.Profile;
                prof.StartDistance = compSnapshot.StartDistance;
                prof.EndDistance = compSnapshot.EndDistance;
                prof.Width = compSnapshot.ProfileWidth;
                prof.Height = compSnapshot.ProfileHeight;
                prof.RadialSegments = compSnapshot.RadialSegments;
                prof.MaxError = compSnapshot.MaxError;
                prof.MaxSegmentLength = compSnapshot.MaxSegmentLength;
                prof.RollStartDegrees = compSnapshot.RollStartDegrees;
                prof.RollEndDegrees = compSnapshot.RollEndDegrees;
                prof.UvScale = compSnapshot.UvScale;
                prof.CapEnds = compSnapshot.CapEnds;

                SplineMeshBuildResult built = SplineMeshBuilder::BuildProceduralProfile(curve, prof);
                if (!built.Empty())
                {
                    DynamicMeshes::Section sec;
                    sec.Positions = std::move(built.Positions);
                    sec.Normals = std::move(built.Normals);
                    sec.UVs = std::move(built.UVs);
                    sec.Indices = std::move(built.Indices);
                    sec.Material.Name = "Spline Profile";
                    sections.push_back(std::move(sec));
                }
            }

            return sections;
        }
    }

    InstanceBatches& Scene::GetInstanceBatches()
    {
        if (!m_InstanceBatches)
            m_InstanceBatches = std::make_unique<InstanceBatches>();
        return *m_InstanceBatches;
    }

    Scene::~Scene()
    {
        if (m_SplineGeometry)
        {
            for (auto& job : m_SplineGeometry->PendingMeshJobs)
                job.Cancel();
            for (auto& job : m_SplineGeometry->PendingMeshJobs)
                job.Wait();
            if (m_SplineGeometry->PendingNavBake.IsValid())
            {
                m_SplineGeometry->PendingNavBake.Cancel();
                m_SplineGeometry->PendingNavBake.Wait();
            }
        }
    }

    Scene::Scene()
    {
        // A non-const registry creates a component's storage the first time any view/get/try_get names the type, and
        // that creation is not thread-safe. Systems access the registry from several workers at once, so every storage
        // exists before the first graph runs (e.g. a scene copied for Play has no sprite storage until something asks).
        CreateComponentStorages(AllComponents{}, m_Registry);
        CreateComponentStorages(ComponentGroup<IDComponent, TagComponent>{}, m_Registry);
        // The tags and helpers kept out of AllComponents (not copied or saved as components) are named by the systems' views
        // too -- the parallel Submit systems exclude InactiveInHierarchy / EditorHiddenInHierarchy: without these storages two
        // workers created them at once in a scene where nothing was hidden yet (a crash in SubmitParticles' trail view).
        CreateComponentStorages(ComponentGroup<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent, EditorHiddenComponent, LevelComponent,
                                               VoxelPieceComponent, Repeat2DComponent>{}, m_Registry);

        // The GPU scene follows mesh entities through their components' signals: added, replaced or patched, removed.
        m_SceneID = s_NextSceneID++;
        m_Registry.on_construct<MeshComponent>().connect<&Scene::OnMeshEntityChanged>(*this);
        m_Registry.on_update<MeshComponent>().connect<&Scene::OnMeshEntityChanged>(*this);
        m_Registry.on_destroy<MeshComponent>().connect<&Scene::OnMeshEntityChanged>(*this);
        m_Registry.on_construct<MaterialComponent>().connect<&Scene::OnMeshEntityChanged>(*this);
        m_Registry.on_update<MaterialComponent>().connect<&Scene::OnMeshEntityChanged>(*this);
        m_Registry.on_destroy<MaterialComponent>().connect<&Scene::OnMeshEntityChanged>(*this);
        m_Registry.on_construct<InactiveComponent>().connect<&Scene::OnActiveChanged>(*this);
        m_Registry.on_destroy<InactiveComponent>().connect<&Scene::OnActiveChanged>(*this);
        m_Registry.on_construct<AnimatorComponent>().connect<&Scene::OnMeshEntityChanged>(*this);
        m_Registry.on_destroy<AnimatorComponent>().connect<&Scene::OnMeshEntityChanged>(*this);
        m_Registry.on_construct<RigidBody3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<RigidBody3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<VoxelPieceComponent>().connect<&Scene::OnVoxelPieceDestroyed>(*this);
        m_Registry.on_construct<BoxCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<BoxCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_construct<SphereCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<SphereCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_construct<CapsuleCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<CapsuleCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_construct<CylinderCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<CylinderCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_construct<PlaneCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<PlaneCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_construct<MeshCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        // (a body reports its contacts when it is made with an Impact Sound on it)
        m_Registry.on_construct<ImpactSoundComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<ImpactSoundComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<MeshCollider3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_construct<PhysicsJoint3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<PhysicsJoint3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_construct<CollisionFilter3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<CollisionFilter3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_construct<CharacterController3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_destroy<CharacterController3DComponent>().connect<&Scene::OnPhysics3DComponentChanged>(*this);
        m_Registry.on_construct<RigidBody2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<RigidBody2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_construct<CharacterBody2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<CharacterBody2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_construct<BoxCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<BoxCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_construct<CircleCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<CircleCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_construct<CapsuleCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<CapsuleCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_construct<PolygonCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<PolygonCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_construct<SplineCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<SplineCollider2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_construct<Joint2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<Joint2DComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_construct<InactiveInHierarchyComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<InactiveInHierarchyComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<TilemapComponent>().connect<&Scene::OnPhysics2DComponentChanged>(*this);
        m_Registry.on_destroy<AudioSourceComponent>().connect<&Scene::OnAudioSourceDestroyed>(*this);
        m_Registry.on_destroy<SplineMeshComponent>().connect<&Scene::OnSplineMeshDestroyed>(*this);
        m_Registry.on_destroy<SplineInstancerComponent>().connect<&Scene::OnSplineInstancerDestroyed>(*this);
        m_Registry.on_destroy<NavObstacleComponent>().connect<&Scene::OnNavObstacleDestroyed>(*this);
        m_Registry.on_destroy<NavAgentComponent>().connect<&Scene::OnNavAgentDestroyed>(*this);
        m_SplineGeometry = std::make_unique<SplineGeometryState>();

        RegisterSystems();
    }

    Ref<Scene> Scene::Copy(Ref<Scene> other)
    {
        Ref<Scene> newScene = CreateRef<Scene>();

        newScene->m_ViewportWidth = other->m_ViewportWidth;
        newScene->m_ViewportHeight = other->m_ViewportHeight;

        auto& srcSceneRegistry = other->m_Registry;
        auto& dstSceneRegistry = newScene->m_Registry;
        std::unordered_map<UUID, entt::entity> enttMap;

        // Create entities in new scene
        auto idView = srcSceneRegistry.view<IDComponent>();
        for (auto e : idView)
        {
            UUID uuid = srcSceneRegistry.get<IDComponent>(e).ID;
            const auto& name = srcSceneRegistry.get<TagComponent>(e).Tag;
            Entity newEntity = newScene->CreateEntityWithUUID(uuid, name);
            enttMap[uuid] = (entt::entity)newEntity;
        }

        // Copy components (except IDComponent and TagComponent)
        CopyComponent(AllComponents{}, dstSceneRegistry, srcSceneRegistry, enttMap);
        // Deep-copy SplineGraphComponent data so Play-mode mutations (SplitEdge, ConnectNodes, etc.) never corrupt the editor scene.
        for (auto e : dstSceneRegistry.view<SplineGraphComponent>())
        {
            auto& sg = dstSceneRegistry.get<SplineGraphComponent>(e);
            auto copyGraph = std::make_shared<SplineGraph>(std::max(static_cast<double>(sg.SpatialCellSize), 1.0));
            if (sg.Graph)
            {
                const std::vector<uint8_t> bytes = sg.Graph->SerializeBinary();
                copyGraph->DeserializeBinary(bytes.data(), bytes.size());
            }
            sg.Graph = std::move(copyGraph);
            sg.Occupancy = std::make_shared<SplineGraphOccupancy>();
            sg.SyncGraphSettings();
        }
        // Strip transient instancer children and reset runtime-only spline handles so copies rebuild cleanly without aliasing.
        {
            std::vector<Entity> transientChildren;
            for (auto e : dstSceneRegistry.view<TransientSplineInstanceComponent>())
                transientChildren.emplace_back(e, newScene.get());
            for (Entity child : transientChildren)
                newScene->DestroyEntity(child);
            for (auto e : dstSceneRegistry.view<SplineMeshComponent>())
            {
                auto& sm = dstSceneRegistry.get<SplineMeshComponent>(e);
                const AssetHandle oldRuntime = sm.RuntimeMesh;
                sm.RuntimeMesh = 0;
                sm.LastBuildSignature = 0;
                sm.Dirty = true;
                sm.BuildInFlight = false;
                if (oldRuntime != 0)
                {
                    if (auto* mc = dstSceneRegistry.try_get<MeshComponent>(e); mc && mc->Mesh == oldRuntime)
                        mc->Mesh = 0;
                    if (auto* col = dstSceneRegistry.try_get<MeshCollider3DComponent>(e); col && col->Mesh == oldRuntime)
                        col->Mesh = 0;
                }
            }
            for (auto e : dstSceneRegistry.view<TransformComponent>())
                Reset2DRuntimeState(dstSceneRegistry, e);
            for (auto e : dstSceneRegistry.view<SplineInstancerComponent>())
            {
                auto& si = dstSceneRegistry.get<SplineInstancerComponent>(e);
                si.SpawnedEntities.clear();
                si.LastBuildSignature = 0;
                si.Dirty = true;
            }
            for (auto e : dstSceneRegistry.view<SplineCollider2DComponent>())
            {
                auto& sc = dstSceneRegistry.get<SplineCollider2DComponent>(e);
                sc.RuntimeChain = b2_nullChainId;
                sc.RuntimeStandaloneBody = b2_nullBodyId;
            }
            for (auto e : dstSceneRegistry.view<NavObstacleComponent>())
                dstSceneRegistry.get<NavObstacleComponent>(e).ResetRuntimeState();
            for (auto e : dstSceneRegistry.view<NavAgentComponent>())
            {
                auto& ag = dstSceneRegistry.get<NavAgentComponent>(e);
                ag.RuntimeCrowdAgent = kInvalidNavCrowdAgent;
                ag.DestinationDirty = ag.HasDestination;
            }
            // Deep-copy baked NavWorld via NOXNAV01 binary so Play-mode dynamic obstacles never mutate the Editor NavMesh.
            if (other->m_NavWorld && other->m_NavWorld->IsBaked(0))
            {
                const std::vector<uint8_t> navBytes = other->m_NavWorld->SerializeBinary();
                if (!navBytes.empty())
                {
                    auto navCopy = std::make_shared<NavWorld>();
                    if (navCopy->DeserializeBinary(navBytes.data(), navBytes.size()))
                        newScene->m_NavWorld = std::move(navCopy);
                }
            }
        }
        // The voxel world is built from the components alone: Play keeps drawing the editor's instead of building it again.
        newScene->m_VoxelWorld = other->m_VoxelWorld;
        newScene->m_VoxelModelTimes = other->m_VoxelModelTimes;
        newScene->m_VoxelChunkMeshes = other->m_VoxelChunkMeshes;
        newScene->m_VoxelGlass = other->m_VoxelGlass;
        newScene->m_VoxelFarLand = other->m_VoxelFarLand;
        newScene->m_VoxelWorldEntity = other->m_VoxelWorldEntity;
        newScene->m_VoxelCollision = other->m_VoxelCollision;
        newScene->m_Folders = other->m_Folders;
        newScene->m_CollapsedFolders = other->m_CollapsedFolders;
        // A world: its settings and index, and the cells the editor has fully loaded (their entities are in the copy; Play / Simulate
        // stream them from memory, BeginWorldStreaming).
        newScene->m_World = other->m_World;
        newScene->m_World.Overrides.clear();
        newScene->m_WorldSnapshots.clear();
        const std::vector<WorldCellCoord> loadedCells = other->GetLoadedWorldCells(false);
        newScene->m_World.EditorLoaded = std::set<WorldCellCoord>(loadedCells.begin(), loadedCells.end());

        // Sub-levels (L1), as edited: an Always Loaded one is in the copy from the start (a level already loaded), a streamed one is
        // kept aside for its volume or script to load (LoadLevel copies it in). Hidden ones come from where the editor keeps them.
        newScene->m_SubLevels = other->m_SubLevels;
        for (const SubLevel& subLevel : other->m_SubLevels)
        {
            if (!subLevel.Loaded)
                continue; // never read in the editor: loaded from its file (LoadAlwaysLoadedSubLevels, LoadLevel)
            Scene* from = nullptr;
            const std::vector<Entity> roots = other->GetSubLevelRoots(subLevel.Level, from);
            std::vector<UUID> rootIDs;
            for (Entity root : roots)
                rootIDs.push_back(root.GetUUID());
            const std::vector<UUID> order = TreeOrder(*from, roots);
            if (subLevel.AlwaysLoaded)
            {
                if (from != other.get())
                    newScene->CopyEntitiesFrom(*from, order);
                for (UUID id : rootIDs)
                    newScene->TagLevelTree(newScene->GetEntityByUUID(id), subLevel.Level);
                StreamedLevel& streamed = newScene->m_Levels.emplace_back();
                streamed.Level = subLevel.Level;
                streamed.Name = AssetManager::IsAssetHandleValid(subLevel.Level) ? AssetManager::GetMetadata(subLevel.Level).FilePath.filename().string()
                                                                                 : std::to_string(static_cast<uint64_t>(subLevel.Level));
                streamed.Loaded = true;
                streamed.Shown = true;
                continue;
            }
            SubLevelStash& snapshot = newScene->m_LevelSnapshots[subLevel.Level];
            snapshot.Entities = CreateRef<Scene>();
            snapshot.Entities->CopyEntitiesFrom(*from, order);
            snapshot.Entities->m_Folders = from->m_Folders;
            snapshot.Order = order;
            snapshot.Roots = rootIDs;
            if (from == other.get())
            {
                for (UUID id : rootIDs)
                    newScene->DestroyEntity(newScene->GetEntityByUUID(id));
            }
        }

        return newScene;
    }
    
    void Scene::AddFolder(const std::string& path)
    {
        if (!path.empty() && std::find(m_Folders.begin(), m_Folders.end(), path) == m_Folders.end())
            m_Folders.push_back(path);
    }

    void Scene::SetFolderCollapsed(const std::string& path, bool collapsed)
    {
        if (collapsed)
            m_CollapsedFolders.insert(path);
        else
            m_CollapsedFolders.erase(path);
    }

    void Scene::RemoveFolder(const std::string& path)
    {
        auto inside = [&](const std::string& other) { return other == path || other.rfind(path + "/", 0) == 0; };
        std::erase_if(m_Folders, inside);
        std::erase_if(m_CollapsedFolders, inside);
        for (auto entity : m_Registry.view<FolderComponent>())
        {
            if (inside(m_Registry.get<FolderComponent>(entity).Path))
                m_Registry.remove<FolderComponent>(entity);
        }
    }

    void Scene::RenameFolder(const std::string& from, const std::string& to)
    {
        if (from.empty() || to.empty() || from == to)
            return;
        // "a/b" -> "c" also moves "a/b/x" to "c/x".
        auto renamed = [&](const std::string& other) -> std::string
        {
            if (other == from)
                return to;
            if (other.rfind(from + "/", 0) == 0)
                return to + other.substr(from.size());
            return other;
        };
        for (std::string& folder : m_Folders)
            folder = renamed(folder);
        std::set<std::string> collapsed;
        for (const std::string& folder : m_CollapsedFolders)
            collapsed.insert(renamed(folder));
        m_CollapsedFolders = std::move(collapsed);
        for (auto entity : m_Registry.view<FolderComponent>())
        {
            std::string& path = m_Registry.get<FolderComponent>(entity).Path;
            path = renamed(path);
        }
    }

    Entity Scene::CreateEntity(const std::string& name)
    {
        return CreateEntityWithUUID(UUID(), name); // Generate a new random UUID
    }
    
    Entity Scene::CreateEntityWithUUID(UUID uuid, const std::string& name)
    {
        // 1. Create the raw EnTT ID
        entt::entity entityHandle = m_Registry.create();
        
        // 2. Wrap it in our Handle class
        Entity entity = { entityHandle, this };
        
        // 3. Add the mandatory components
        entity.AddComponent<IDComponent>(uuid);
        entity.AddComponent<TagComponent>(name.empty() ? "Entity" : name);
        entity.AddComponent<TransformComponent>(); // Most engines assume everything has a transform
        
        entity.AddComponent<WorldTransformComponent>(); // Required for scene graph
        entity.AddComponent<DirtyTransformComponent>(); // Mark initial state dirty
        
        m_EntityMap[uuid] = entityHandle;
        // Editing sub-levels (L1): a new entity goes into the current level (a child is saved with its root's level whatever it says).
        if (m_SubLevelEditing && m_CurrentLevel != 0)
            entity.AddComponent<LevelComponent>().Level = m_CurrentLevel;
        
        return entity;
    }
    
    void Scene::DestroyEntity(Entity entity)
    {
        if (!entity)
            return;

        // A spawned entity deleted on a prefab instance: the instance remembers its name (the deletion is listed under it).
        if (entity.HasComponent<PrefabNodeComponent>())
        {
            const PrefabNodeComponent& node = entity.GetComponent<PrefabNodeComponent>();
            Entity instanceRoot = GetEntityByUUID(node.Instance);
            if (instanceRoot && instanceRoot.HasComponent<PrefabInstanceComponent>())
                instanceRoot.GetComponent<PrefabInstanceComponent>().RemovedNames[node.LocalId] = entity.GetName();
        }

        // A node deleted from a model instance stays deleted when the instance spawns again (it is saved as removed).
        if (entity.HasComponent<ModelNodeComponent>())
        {
            const ModelNodeComponent& node = entity.GetComponent<ModelNodeComponent>();
            Entity root = GetEntityByUUID(node.Instance);
            if (root && root.HasComponent<ModelInstanceComponent>())
                root.GetComponent<ModelInstanceComponent>().RemovedNodes.push_back(node.NodeIndex);
        }
        
        // 1. Unlink this entity from its parent (if it has one)
        if (entity.HasComponent<RelationshipComponent>())
        {
            UUID parentUUID = entity.GetComponent<RelationshipComponent>().Parent;
            if (parentUUID != 0)
            {
                Entity parent = GetEntityByUUID(parentUUID);
                if (parent && parent.HasComponent<RelationshipComponent>())
                {
                    auto& parentChildren = parent.GetComponent<RelationshipComponent>().Children;
                    std::erase(parentChildren, entity.GetUUID());
                }
            }
        }
        
        // 2. Recursively destroy all child entities
        if (entity.HasComponent<RelationshipComponent>())
        {
            // Copy the children vector so modifying it during destruction doesn't invalidate iteration
            std::vector<UUID> children = entity.GetComponent<RelationshipComponent>().Children;
            for (UUID childUUID : children)
            {
                Entity childEntity = GetEntityByUUID(childUUID);
                if (childEntity)
                {
                    DestroyEntity(childEntity);
                }
            }
        }
        
        // Running: its physics body, character and script instances go with it.
        if (m_Physics3DScene)
        {
            if (entity.HasComponent<RigidBody3DComponent>())
                m_Physics3DScene->DestroyBody(entity);
            if (entity.HasComponent<CharacterController3DComponent>())
                m_Physics3DScene->DestroyCharacter(entity);
            m_Physics3DScene->RemoveMeshCollider(entity);
        }
        // Its 2D body, and what touched it hears of the end.
        if (m_Physics2D)
            m_Physics2D->OnEntityDestroyed(entity);
        if (m_IsRunning && entity.HasComponent<ScriptComponent>())
            ScriptEngine::OnDestroyEntity(entity);

        m_EntityMap.erase(entity.GetUUID());
        m_Registry.destroy(entity);
        m_AssetReferencesChanged = true;
    }

    void Scene::CollectAssetReferences(std::unordered_set<AssetHandle>& outHandles)
    {
        // Straight over the components (no entity lookups), and a mesh just seen is not hashed again: a world's props share a few
        // meshes, and tens of thousands of set lookups were most of the unused-asset sweep's time.
        {
            AssetHandle recent[4] = {};
            size_t next = 0;
            m_Registry.view<MeshComponent>().each([&](const MeshComponent& component)
            {
                const AssetHandle mesh = component.Mesh;
                if (mesh == recent[0] || mesh == recent[1] || mesh == recent[2] || mesh == recent[3])
                    return;
                recent[next++ & 3] = mesh;
                outHandles.insert(mesh);
            });
        }

        // Before they spawn, instances reference their model only.
        for (auto entity : m_Registry.view<ModelInstanceComponent>())
            outHandles.insert(m_Registry.get<ModelInstanceComponent>(entity).Model);

        // The prefab asset of an instance; its spawned entities are ordinary entities and are collected like any other.
        for (auto entity : m_Registry.view<PrefabInstanceComponent>())
            outHandles.insert(m_Registry.get<PrefabInstanceComponent>(entity).Prefab);

        for (auto entity : m_Registry.view<MaterialComponent>())
        {
            const auto& component = m_Registry.get<MaterialComponent>(entity);
            outHandles.insert(component.MaterialAssets.begin(), component.MaterialAssets.end());
            // A material graph texture a script set on this entity alone.
            for (const MaterialComponent::GraphParameter& parameter : component.GraphParameters)
            {
                if (parameter.IsTexture && !parameter.Texture.empty())
                    outHandles.insert(AssetManager::ResolvePath(parameter.Texture, AssetType::Texture2D));
            }
        }
        // The meshes and materials of scripts' instance batches (they were left out: the sweep unloaded them again and again while
        // they were drawn).
        if (m_InstanceBatches)
            m_InstanceBatches->CollectAssetReferences(outHandles);

        for (auto entity : m_Registry.view<AnimatorComponent>())
        {
            const auto& animator = m_Registry.get<AnimatorComponent>(entity);
            outHandles.insert(animator.Animation);
            outHandles.insert(animator.Skeleton);
            outHandles.insert(animator.Graph);
            // The clips its graph plays (blend spaces, states) and its montages': kept with it. They were left out -- the sweep after
            // any spawn or removal unloaded a running character's walk cycle and it showed its rest pose until they reloaded.
            if (const NodeGraphAsset* graph = animator.Graph != 0 ? AssetManager::FindLoadedAsset<NodeGraphAsset>(animator.Graph) : nullptr)
                AnimationGraphInstance::CollectGraphAssets(graph->Graph, outHandles);
            animator.GraphInstance.CollectMontageClips(outHandles);
        }

        for (auto entity : m_Registry.view<TimelinePlayerComponent>())
            outHandles.insert(m_Registry.get<TimelinePlayerComponent>(entity).Timeline);

        auto addSound = [&outHandles](AssetHandle sound)
        {
            if (sound == 0)
                return;
            outHandles.insert(sound);
            // An audio graph's clips are the scene's too (kept loaded with it).
            if (const NodeGraphAsset* graph = AssetManager::GetAssetType(sound) == AssetType::AudioGraph
                    ? AssetManager::FindLoadedAsset<NodeGraphAsset>(sound) : nullptr)
            {
                std::vector<AssetHandle> clips;
                CollectAudioGraphClips(graph->Graph, clips);
                outHandles.insert(clips.begin(), clips.end());
            }
        };
        for (auto entity : m_Registry.view<AudioSourceComponent>())
            addSound(m_Registry.get<AudioSourceComponent>(entity).Sound);
        for (auto entity : m_Registry.view<ImpactSoundComponent>())
            addSound(m_Registry.get<ImpactSoundComponent>(entity).Sound);

        for (auto entity : m_Registry.view<ParticleEmitterComponent>())
        {
            const auto& emitter = m_Registry.get<ParticleEmitterComponent>(entity);
            outHandles.insert(emitter.Texture);
            addSound(emitter.BurstSound);
        }

        CollectAssetReferences2D(outHandles);
        // A voxel world's block textures and stamped model (they were left out: the sweep unloaded the block textures a second after they
        // loaded, their bindless slots went to other textures -- the terrain changed its look -- and the GPU then read a freed slot).
        for (auto entity : m_Registry.view<VoxelWorldComponent>())
        {
            const auto& world = m_Registry.get<VoxelWorldComponent>(entity);
            outHandles.insert(world.StampModel);
            outHandles.insert(world.Generator);
            for (const Voxel::VoxelBlockTexture& block : world.BlockTextures)
                outHandles.insert({ block.Top, block.Side, block.Bottom });
        }
        for (auto entity : m_Registry.view<UIDocumentComponent>())
            outHandles.insert(m_Registry.get<UIDocumentComponent>(entity).Document);

        // World cells loaded and not (yet) activated: what they were loaded for stays (§5.13.3).
        for (const StreamedLevel& streamed : m_Levels)
        {
            if (streamed.Staged && !streamed.Loader) // (one still loading is its worker's: built, its assets are requested)
                streamed.Staged->CollectAssetReferences(outHandles);
        }

        outHandles.erase(AssetHandle(0));
    }

    Entity Scene::Instantiate(AssetHandle prefab, const glm::dvec3& position, UUID rootId)
    {
        std::vector<Entity> spawned;
        Entity root = PrefabInstance::Instantiate(*this, prefab, position, spawned, rootId);
        if (!root)
            return {};

        // The entities of a prefab placed while the scene runs start like the ones it began with.
        if (m_Physics3DScene)
        {
            for (Entity entity : spawned)
            {
                if (entity.HasComponent<RigidBody3DComponent>())
                    m_Physics3DScene->CreateBody(entity);
                if (entity.HasComponent<CharacterController3DComponent>())
                    m_Physics3DScene->CreateCharacter(entity);
                // Made here (a script may push it right away), not again after the update systems.
                m_PendingPhysics3D.erase(entity.GetUUID());
            }
        }
        // Their scripts start after the script loop, not here: Instantiate is called from a script (managed code), and native code
        // called from managed code must not call back into managed code (the runtime aborts).
        if (m_IsRunning)
        {
            for (Entity entity : spawned)
            {
                if (entity.HasComponent<ScriptComponent>())
                    m_PendingScriptStart.push_back(entity.GetUUID());
            }
        }
        return root;
    }

    bool Scene::LoadLevel(AssetHandle level)
    {
        if (level == 0 || AssetManager::GetAssetType(level) != AssetType::Scene)
        {
            NOX_CORE_ERROR("LoadLevel: {} is not a scene asset", static_cast<uint64_t>(level));
            return false;
        }
        for (StreamedLevel& streamed : m_Levels)
        {
            if (streamed.Level != level || streamed.IsCell)
                continue;
            if (!streamed.Failed)
            {
                streamed.UnloadQueued = false; // loaded again before its unload ran: it stays
                return true;
            }
            // Failed before: asked for again, it is tried again.
            streamed.Failed = false;
            streamed.UnloadQueued = false;
            streamed.OutsideTime = 0.0f;
            StartLevelLoad(streamed);
            return true;
        }
        StreamedLevel& streamed = m_Levels.emplace_back();
        streamed.Level = level;
        streamed.Name = AssetManager::GetMetadata(level).FilePath.filename().string();
        StartLevelLoad(streamed);
        return true;
    }

    void Scene::StartLevelLoad(StreamedLevel& streamed)
    {
        // A sub-level as the editor had it (Play / Simulate of a scene with sub-levels): copied in from memory, unsaved changes included.
        if (auto snapshot = m_LevelSnapshots.find(streamed.Level); snapshot != m_LevelSnapshots.end())
        {
            streamed.Staged = snapshot->second.Entities;
            streamed.StagedEntities = snapshot->second.Order;
            streamed.ActivateNext = 0;
            streamed.ActivatedEntities.clear();
            return;
        }
        streamed.Loader = std::make_unique<SceneLoader>(Project::GetActiveAssetDirectory() / AssetManager::GetMetadata(streamed.Level).FilePath,
                                                        *this, streamed.Level);
    }

    void Scene::LoadAlwaysLoadedSubLevels()
    {
        // Play / Simulate start (and a packaged game's): the Always Loaded sub-levels not in the scene yet (not read in the editor),
        // read from their files before anything starts, so they start with the scene's own entities.
        for (const SubLevel& subLevel : std::vector<SubLevel>(m_SubLevels))
        {
            if (!subLevel.AlwaysLoaded || GetLevelState(subLevel.Level) != LevelState::Unloaded || !LoadLevel(subLevel.Level))
                continue;
            for (StreamedLevel& streamed : m_Levels)
            {
                if (streamed.Level != subLevel.Level || streamed.IsCell)
                    continue;
                if (streamed.Loader)
                {
                    while (!streamed.Loader->Step(DBL_MAX))
                        std::this_thread::yield(); // (its file is read on a thread)
                    if (streamed.Loader->Failed())
                    {
                        DestroyLevelEntities(streamed.Level);
                        streamed.Loader.reset();
                        streamed.Failed = true;
                        break;
                    }
                    FinishLevelLoad(streamed, streamed.Loader->GetCreatedEntities(), {});
                    streamed.Loader.reset();
                }
                else if (streamed.Staged)
                {
                    ActivateWorldCellEntities(streamed, DBL_MAX);
                    FinishLevelLoad(streamed, streamed.ActivatedEntities, {});
                    streamed.ActivatedEntities.clear();
                    streamed.Staged = nullptr;
                    streamed.StagedEntities = {};
                }
                streamed.Loaded = true;
                break;
            }
        }
    }

    void Scene::UnloadLevel(AssetHandle level)
    {
        for (StreamedLevel& streamed : m_Levels)
        {
            if (streamed.Level == level && !streamed.IsCell)
                streamed.UnloadQueued = true;
        }
    }

    Scene::LevelState Scene::GetLevelState(AssetHandle level) const
    {
        for (const StreamedLevel& streamed : m_Levels)
        {
            if (streamed.Level == level && !streamed.IsCell)
                return streamed.Failed ? LevelState::Unloaded : streamed.Loaded ? LevelState::Loaded : LevelState::Loading;
        }
        return LevelState::Unloaded;
    }

    void Scene::GetStreamedLevels(std::vector<uint64_t>& outLevels, bool inOnly) const
    {
        outLevels.clear();
        for (const StreamedLevel& streamed : m_Levels)
        {
            if (streamed.Failed || (inOnly && (!streamed.Loaded || streamed.UnloadQueued)))
                continue;
            outLevels.push_back(static_cast<uint64_t>(streamed.Level));
        }
    }

    void Scene::DestroyLevelEntities(AssetHandle level)
    {
        std::vector<UUID> entities;
        for (auto handle : m_Registry.view<LevelComponent, IDComponent>())
        {
            if (m_Registry.get<LevelComponent>(handle).Level == level)
                entities.push_back(m_Registry.get<IDComponent>(handle).ID);
        }
        // DestroyEntity takes the children with their parent: the ones already gone are skipped.
        for (UUID id : entities)
        {
            if (Entity entity = GetEntityByUUID(id))
                DestroyEntity(entity);
        }
    }

    void Scene::FinishLevelLoad(StreamedLevel& streamed, const std::vector<UUID>& created, const std::vector<UUID>& heldPhysics)
    {
        // What Play / Simulate start does for the entities the scene began with (OnRuntimeStart): 3D bodies after the update systems
        // (SyncPendingPhysics3D), 2D bodies, particles, timelines, and the scripts after the script loop.
        for (UUID id : heldPhysics)
            m_PendingPhysics3D.insert(id);
        if (m_Physics2D)
            m_Physics2D->AddPending(streamed.HeldPhysics2D);
        streamed.HeldPhysics2D.clear();
        for (UUID id : created)
        {
            Entity entity = GetEntityByUUID(id);
            if (!entity)
                continue;
            if (entity.HasComponent<ParticleEmitterComponent>())
                ParticleSystem::Restart(entity.GetComponent<ParticleEmitterComponent>());
            if (entity.HasComponent<TimelinePlayerComponent>() && m_TimelinesRunning)
            {
                auto& player = entity.GetComponent<TimelinePlayerComponent>();
                player.Time = 0.0f;
                player.Playing = player.PlayOnStart;
                player.FiredEvents.clear();
            }
            if (m_AudioRunning && entity.HasComponent<AudioSourceComponent>() && entity.GetComponent<AudioSourceComponent>().PlayOnStart)
                entity.GetComponent<AudioSourceComponent>().PendingPlay = true; // (UpdateAudio: once its clip is in, if it is active)
            if (m_IsRunning && entity.HasComponent<ScriptComponent>())
                m_PendingScriptStart.push_back(id);
            // A cell's roots: where they go when unloaded by hand, saved or their bounds are unknown.
            if (streamed.IsCell && (!entity.HasComponent<RelationshipComponent>() || entity.GetComponent<RelationshipComponent>().Parent == 0))
                m_World.Origins[id] = streamed.Cell;
        }
        streamed.CompletedAt = std::chrono::steady_clock::now();
        streamed.Shown = false; // (shown once its meshes are in: UpdateStreamedLevelVisibility)
        // A sub-level read from its file (not the editor's copy, which is placed already) goes where its level transform puts it.
        if (const SubLevel* subLevel = !streamed.IsCell && streamed.Loader ? FindSubLevel(streamed.Level) : nullptr; subLevel && subLevel->HasTransform())
        {
            std::vector<Entity> roots;
            for (UUID id : created)
            {
                Entity entity = GetEntityByUUID(id);
                if (entity && (!entity.HasComponent<RelationshipComponent>() || entity.GetComponent<RelationshipComponent>().Parent == 0))
                    roots.push_back(entity);
            }
            TransformRoots(roots, subLevel->GetTransform());
        }
        // A level with a primary camera of its own (it was made to be played alone): the scene's camera stays the view.
        if (Entity primary = GetPrimaryCameraEntity(); primary && !primary.HasComponent<LevelComponent>())
        {
            for (UUID id : created)
            {
                Entity entity = GetEntityByUUID(id);
                if (entity && entity.HasComponent<CameraComponent>() && entity.GetComponent<CameraComponent>().Primary)
                {
                    NOX_CORE_INFO("Level `{}` has a primary camera ('{}'): the scene's own camera stays the view", streamed.Name, entity.GetName());
                    break;
                }
            }
        }
        if (streamed.IsCell)
        {
            // Stream sibling per-cell .nnav tiles (~0.1 ms via dtNavMesh::addTile, NAV4).
            if (Project::GetActive() && !m_World.CellDirectory.empty())
            {
                std::filesystem::path navCellPath = Project::GetActiveAssetDirectory() / m_World.CellFile(streamed.Cell);
                navCellPath.replace_extension(".nnav");
                std::vector<char> navBytes;
                if (VFS::ReadBytes(navCellPath, navBytes) && !navBytes.empty())
                {
                    if (!m_NavWorld)
                        m_NavWorld = std::make_shared<NavWorld>(NavSpaceMode::Mode3D, WorldUnits::PerMeter());
                    const uint32_t added = m_NavWorld->AddTilesFromBinary(0, reinterpret_cast<const uint8_t*>(navBytes.data()), navBytes.size());
                    if (added > 0)
                        NOX_CORE_TRACE("World cell `{}` streamed {} NavMesh tiles", streamed.Name, added);
                }
            }
            NOX_CORE_TRACE("World cell `{}` loaded ({} entities)", streamed.Name, created.size());
        }
        else
            NOX_CORE_INFO("Level `{}` loaded ({} entities)", streamed.Name, created.size());
    }

    void Scene::CopyEntitiesFrom(Scene& source, const std::vector<UUID>& ids)
    {
        for (UUID id : ids)
        {
            Entity from = source.GetEntityByUUID(id);
            if (!from)
                continue;
            Entity made = CreateEntityWithUUID(id, from.GetName());
            CopyComponentIfExists(AllComponents{}, made, from);
        }
    }

    bool Scene::ActivateWorldCellEntities(StreamedLevel& streamed, double budgetMs)
    {
        // The built cell's entities copied into this scene in file order, every component (what a load into the scene would have
        // made), a slice a frame; one already here (the editor's own copy of an entity saved into this cell) is kept as it is.
        Scene& staged = *streamed.Staged;
        if (streamed.ActivateNext == 0)
        {
            for (const std::string& folder : staged.GetFolders())
                AddFolder(folder);
        }
        const auto start = std::chrono::steady_clock::now();
        while (streamed.ActivateNext < streamed.StagedEntities.size())
        {
            const UUID id = streamed.StagedEntities[streamed.ActivateNext++];
            Entity source = staged.GetEntityByUUID(id);
            if (!source)
                continue;
            if (Entity existing = GetEntityByUUID(id))
            {
                NOX_CORE_WARN("World cell `{}`: entity '{}' ({}) is in the scene already, kept as it is", streamed.Name, existing.GetName(),
                              static_cast<uint64_t>(id));
                continue;
            }
            Entity created = CreateEntityWithUUID(id, source.GetName());
            CopyComponentIfExists(AllComponents{}, created, source);
            created.AddOrReplaceComponent<LevelComponent>().Level = streamed.Level;
            streamed.ActivatedEntities.push_back(id);
            // The clock is read every few entities (an entity takes microseconds).
            if ((streamed.ActivateNext & 15) == 0 &&
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() >= budgetMs)
                break;
        }
        return streamed.ActivateNext >= streamed.StagedEntities.size();
    }

    // The time a frame may spend creating streamed levels' entities (the rest of a level comes in the next frames).
    static constexpr double LevelStreamingBudgetMs = 3.0;

    void Scene::UpdateLevelStreaming(const glm::dvec3* source, float deltaTime)
    {
        // 0. The world partition's cells around the sources (Play / Simulate of a world).
        UpdateWorldStreaming(source);

        // 1. The volumes: a level any volume holding a streaming source names is wanted; one only volumes name, and none holds a source,
        //    goes after the shortest of their unload delays. The sources: the camera and every enabled World Streaming Source whose target
        //    is Activated (the ones the world partition streams around; a Loaded target prepares cells without putting them in the world,
        //    which a level has no stage for). Not while editing (no camera source then): the editor loads levels by hand.
        std::vector<StreamingSource> sources;
        if (source || m_IsRunning)
        {
            CollectStreamingSources(source, sources, false);
            std::erase_if(sources, [](const StreamingSource& candidate) { return !candidate.Activate; });
        }
        if (!sources.empty())
        {
            std::unordered_map<AssetHandle, float> unloadDelays; // the levels volumes name, and the shortest delay among them
            std::unordered_set<AssetHandle> wanted;
            for (auto handle : m_Registry.view<WorldTransformComponent, LevelStreamingVolumeComponent>())
            {
                const auto& volume = m_Registry.get<LevelStreamingVolumeComponent>(handle);
                const glm::dmat4 toLocal = glm::inverse(m_Registry.get<WorldTransformComponent>(handle).WorldMatrix);
                bool inside = false;
                for (const StreamingSource& streamingSource : sources)
                {
                    const glm::vec3 local = glm::vec3(toLocal * glm::dvec4(streamingSource.Position, 1.0));
                    inside |= glm::all(glm::lessThanEqual(glm::abs(local), volume.HalfExtents));
                }
                for (AssetHandle level : volume.Levels)
                {
                    const SubLevel* subLevel = FindSubLevel(level);
                    if (level == 0 || (subLevel && subLevel->AlwaysLoaded))
                        continue; // (an Always Loaded sub-level stays for the whole session)
                    auto [entry, added] = unloadDelays.try_emplace(level, volume.UnloadDelay);
                    if (!added)
                        entry->second = std::min(entry->second, volume.UnloadDelay);
                    if (inside)
                        wanted.insert(level);
                }
            }
            for (const auto& [level, unloadDelay] : unloadDelays)
            {
                if (wanted.contains(level))
                {
                    bool failed = false;
                    for (StreamedLevel& streamed : m_Levels)
                    {
                        if (streamed.Level == level && !streamed.IsCell)
                        {
                            streamed.OutsideTime = 0.0f;
                            failed = streamed.Failed;
                        }
                    }
                    if (!failed) // (not again every frame: once the source has left, the next visit tries again)
                        LoadLevel(level);
                    continue;
                }
                for (StreamedLevel& streamed : m_Levels)
                {
                    if (streamed.Level != level || streamed.IsCell || streamed.UnloadQueued)
                        continue;
                    streamed.OutsideTime += deltaTime;
                    if (streamed.OutsideTime >= unloadDelay)
                        streamed.UnloadQueued = true;
                }
            }
        }

        // 2. The unloads: a level still loading stops (its loader waits for its reading thread) and loses what it made so far; a cell
        //    also its built scene and what it had put into the world. Then the cells whose target became Loaded leave the world (§5.13.3):
        //    one being activated keeps its built scene; one that was in the world is built again from its file (what ran in it is gone,
        //    as when it is unloaded).
        for (StreamedLevel& streamed : m_Levels)
        {
            if (!streamed.UnloadQueued)
                continue;
            const bool hadEntities = streamed.Loaded || streamed.Loader;
            streamed.Loader.reset();
            if (streamed.IsCell)
            {
                RemoveWorldCellFromWorld(streamed);
                // Its built scene held the cell's assets too (a Loaded cell has nothing in the world to destroy): the sweep frees them.
                if (streamed.Staged)
                    m_AssetReferencesChanged = true;
                streamed.Staged = nullptr;
                NOX_CORE_TRACE("World cell `{}` unloaded", streamed.Name);
                continue;
            }
            DestroyLevelEntities(streamed.Level);
            if (hadEntities)
                NOX_CORE_INFO("Level `{}` unloaded", streamed.Name);
        }
        std::erase_if(m_Levels, [](const StreamedLevel& streamed) { return streamed.UnloadQueued; });
        for (StreamedLevel& streamed : m_Levels)
        {
            if (!streamed.IsCell || streamed.Activate || streamed.Failed || streamed.Empty || (!streamed.Loaded && streamed.ActivateNext == 0))
                continue;
            const bool wasActivated = streamed.Loaded;
            RemoveWorldCellFromWorld(streamed);
            if (wasActivated)
                StageWorldCell(streamed);
            NOX_CORE_TRACE("World cell `{}` deactivated", streamed.Name);
        }

        // 3. The loads, oldest first, within the frame's budget. The 3D physics bodies their components ask for (OnPhysics3DComponentChanged)
        //    are held until the level is complete: a crate made before the floor below it fell through. A world cell is built, then
        //    -- its target activated -- waits for its assets (Play / Simulate) and goes into the world (StepWorldCell).
        const auto start = std::chrono::steady_clock::now();
        auto takePending2D = [&] { return m_Physics2D ? m_Physics2D->TakePending() : std::vector<entt::entity>(); };
        auto holdPending2D = [&](StreamedLevel& level, const std::vector<entt::entity>& before)
        {
            const std::vector<entt::entity> held = takePending2D();
            level.HeldPhysics2D.insert(level.HeldPhysics2D.end(), held.begin(), held.end());
            if (m_Physics2D)
                m_Physics2D->AddPending(before);
        };
        for (size_t index = 0; index < m_Levels.size(); ++index)
        {
            StreamedLevel& streamed = m_Levels[index];
            if (streamed.Loaded || (!streamed.Loader && !(streamed.Staged && streamed.Activate)))
                continue;
            const double spent = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (spent >= LevelStreamingBudgetMs)
                break;
            if (streamed.IsCell)
            {
                std::unordered_set<UUID> pendingBefore = std::move(m_PendingPhysics3D);
                m_PendingPhysics3D.clear();
                const std::vector<entt::entity> pending2DBefore = takePending2D();
                const CellStep step = StepWorldCell(streamed, LevelStreamingBudgetMs - spent, deltaTime, m_WorldStreaming);
                streamed.HeldPhysics.insert(streamed.HeldPhysics.end(), m_PendingPhysics3D.begin(), m_PendingPhysics3D.end());
                m_PendingPhysics3D = std::move(pendingBefore);
                holdPending2D(streamed, pending2DBefore);
                if (step == CellStep::Failed)
                {
                    RemoveWorldCellFromWorld(streamed);
                    streamed.Failed = true;
                }
                else if (step == CellStep::Activated)
                {
                    FinishLevelLoad(streamed, streamed.ActivatedEntities, streamed.HeldPhysics);
                    streamed.ActivatedEntities.clear();
                    streamed.HeldPhysics.clear();
                    streamed.Loaded = true;
                }
                continue;
            }
            if (!streamed.Loader)
            {
                // A sub-level from the editor's copy (StartLevelLoad): its entities copied in, a slice a frame.
                std::unordered_set<UUID> pendingBefore = std::move(m_PendingPhysics3D);
                m_PendingPhysics3D.clear();
                const std::vector<entt::entity> pending2DBefore = takePending2D();
                const bool activated = ActivateWorldCellEntities(streamed, LevelStreamingBudgetMs - spent);
                streamed.HeldPhysics.insert(streamed.HeldPhysics.end(), m_PendingPhysics3D.begin(), m_PendingPhysics3D.end());
                m_PendingPhysics3D = std::move(pendingBefore);
                holdPending2D(streamed, pending2DBefore);
                if (!activated)
                    continue;
                FinishLevelLoad(streamed, streamed.ActivatedEntities, streamed.HeldPhysics);
                streamed.ActivatedEntities.clear();
                streamed.HeldPhysics.clear();
                streamed.Staged = nullptr;
                streamed.StagedEntities = {};
                streamed.Loaded = true;
                continue;
            }
            std::unordered_set<UUID> pendingBefore = std::move(m_PendingPhysics3D);
            m_PendingPhysics3D.clear();
            const std::vector<entt::entity> pending2DBefore = takePending2D();
            const bool done = streamed.Loader->Step(LevelStreamingBudgetMs - spent);
            streamed.HeldPhysics.insert(streamed.HeldPhysics.end(), m_PendingPhysics3D.begin(), m_PendingPhysics3D.end());
            m_PendingPhysics3D = std::move(pendingBefore);
            holdPending2D(streamed, pending2DBefore);
            if (!done)
                continue;
            if (streamed.Loader->Failed())
            {
                // (Refused or unreadable: the loader logged why. Whatever it made goes again.)
                DestroyLevelEntities(streamed.Level);
                streamed.Loader.reset();
                streamed.HeldPhysics.clear();
                streamed.Failed = true;
                continue;
            }
            FinishLevelLoad(streamed, streamed.Loader->GetCreatedEntities(), streamed.HeldPhysics);
            streamed.Loaded = true;
            streamed.Loader.reset();
            streamed.HeldPhysics.clear();
        }
    }

    void Scene::QueueDestroy(Entity entity)
    {
        if (entity)
            m_PendingDestroy.push_back(entity.GetUUID());
    }

    void Scene::StartLateEntities(const std::vector<Entity>& entities)
    {
        // As FinishLevelLoad: what OnRuntimeStart does for the entities the scene began with. Physics bodies are made by the
        // component hooks (SyncPendingPhysics3D, the 2D world's own pending list), the scripts after the script loop.
        for (Entity entity : entities)
        {
            if (entity.HasComponent<ParticleEmitterComponent>())
                ParticleSystem::Restart(entity.GetComponent<ParticleEmitterComponent>());
            if (entity.HasComponent<TimelinePlayerComponent>() && m_TimelinesRunning)
            {
                auto& player = entity.GetComponent<TimelinePlayerComponent>();
                player.Time = 0.0f;
                player.Playing = player.PlayOnStart;
                player.FiredEvents.clear();
            }
            if (m_AudioRunning && entity.HasComponent<AudioSourceComponent>() && entity.GetComponent<AudioSourceComponent>().PlayOnStart)
                entity.GetComponent<AudioSourceComponent>().PendingPlay = true;
            if (m_IsRunning && entity.HasComponent<ScriptComponent>())
                m_PendingScriptStart.push_back(entity.GetUUID());
        }
    }

    void Scene::StartPendingScripts()
    {
        std::vector<UUID> pending = std::move(m_PendingScriptStart);
        m_PendingScriptStart.clear();
        for (UUID id : pending)
        {
            // (Not twice: an instance root of a level can be here from its spawn and from the level's end of loading.)
            Entity entity = GetEntityByUUID(id);
            if (entity && entity.HasComponent<ScriptComponent>() && !ScriptEngine::HasInstances(id))
                ScriptEngine::OnCreateEntity(entity);
        }
        const std::vector<std::pair<UUID, std::string>> added = std::move(m_PendingScriptAdds);
        m_PendingScriptAdds.clear();
        for (const auto& [id, className] : added)
        {
            Entity entity = GetEntityByUUID(id);
            if (!entity)
                continue;
            if (!entity.HasComponent<ScriptComponent>())
                entity.AddComponent<ScriptComponent>();
            entity.GetComponent<ScriptComponent>().ClassNames.push_back(className);
            ScriptEngine::OnAddScript(entity, className);
        }
    }

    void Scene::AddScript(Entity entity, const std::string& className)
    {
        if (entity && m_IsRunning)
            m_PendingScriptAdds.emplace_back(entity.GetUUID(), className);
    }

    void Scene::FlushPendingDestroy()
    {
        std::vector<UUID> pending = std::move(m_PendingDestroy);
        m_PendingDestroy.clear();
        for (UUID id : pending)
        {
            if (Entity entity = GetEntityByUUID(id))
                DestroyEntity(entity);
        }
    }

    void Scene::OnRuntimeStart()
    {
        // A world: the cells around the primary camera are in before anything starts, so they start with the scene's own entities.
        if (m_World.Settings.Enabled)
        {
            Entity camera = GetPrimaryCameraEntity();
            const glm::dvec3 source = camera ? ComposedWorldPosition(camera) : glm::dvec3(0.0);
            BeginWorldStreaming(camera ? &source : nullptr);
        }
        LoadAlwaysLoadedSubLevels(); // before anything starts: they start with the scene's own entities
        // Prefabs placed in the scene that have not spawned yet (a game loads its scene and starts it at once; in the editor they stand
        // there before Play): now, so their bodies, sounds and scripts start with the scene's. Again for the prefabs inside them.
        for (std::vector<Entity> spawned; PrefabInstance::SpawnPending(*this, &spawned), !spawned.empty(); spawned.clear()) {}
        ApplyActiveChanges();        // switched-off entities make no bodies
        UpdateWorldTransformsNow();  // the bodies and characters are made where the entities are
        m_IsRunning = true;
        m_Clock = {};
        m_InsideTriggers3D.clear();
        OnPhysics2DStart();
        OnPhysics3DStart();
        StartTimelines();
        StartParticles();
        StartAudio();
        if (!m_NavWorld || !m_NavWorld->IsBaked(0))
        {
            if (!LoadSavedNavMesh())
            {
                for (auto e : m_Registry.view<NavBoundsComponent>(entt::exclude<InactiveInHierarchyComponent>))
                {
                    if (m_Registry.get<NavBoundsComponent>(e).AutoBakeOnPlay)
                    {
                        BakeNavMesh(false, false);
                        break;
                    }
                }
            }
        }
        // The player's settings (Settings.yaml in the player's folder): read once per Play; the master volume set on the new mix.
        PlayerSettings::BeginPlay();
        Renderer::ReserveMemoryAfterLoading();
        // The player's input actions: the project's default contexts and saved key bindings, before scripts start (they add
        // contexts in OnCreate). Started once per Play: a scene change keeps the contexts (EditorLayer / RuntimeLayer end it).
        InputSystem::BeginPlay();
        
        // Scripting
        {
            m_SimScheduler.ResetTiming();
            m_SimScheduler.ClearEntities();
            ScriptEngine::OnRuntimeStart(this);
            // Instantiate all script entities

            auto view = m_Registry.view<ScriptComponent>();
            for (auto e : view)
            {
                Entity entity = { e, this };
                ScriptEngine::OnCreateEntity(entity);
            }
            ScriptEngine::BindAllEvents();
        }
    }

    void Scene::OnRuntimeStop()
    {
        GameControl::Reset(); // (Esc quits again; a quit asked for in the last frame is done with)
        m_IsRunning = false;
        m_WorldStreaming = false;
        m_TimelinesRunning = false;
        
        ScriptEngine::OnRuntimeStop();
        m_SimScheduler.ClearEntities();
        if (m_GameUI)
            m_GameUI->Clear(m_renderer);
        StopAudio();
        OnPhysics2DStop();
        OnPhysics3DStop();
        // What the scripts built lives as long as the Play session.
        DynamicMeshes::DestroyAll();
    }

    void Scene::OnSimulationStart(const glm::dvec3* streamingSource)
    {
        BeginWorldStreaming(streamingSource);
        LoadAlwaysLoadedSubLevels();
        ApplyActiveChanges();
        UpdateWorldTransformsNow();
        OnPhysics2DStart();
        OnPhysics3DStart();
        StartTimelines();
        StartParticles();
        StartAudio();
        if (!m_NavWorld || !m_NavWorld->IsBaked(0))
        {
            if (!LoadSavedNavMesh())
            {
                for (auto e : m_Registry.view<NavBoundsComponent>(entt::exclude<InactiveInHierarchyComponent>))
                {
                    if (m_Registry.get<NavBoundsComponent>(e).AutoBakeOnPlay)
                    {
                        BakeNavMesh(false, false);
                        break;
                    }
                }
            }
        }
    }

    void Scene::OnSimulationStop()
    {
        m_TimelinesRunning = false;
        StopAudio();
        m_WorldStreaming = false;
        OnPhysics2DStop();
        OnPhysics3DStop();
    }

    void Scene::OnUpdateRuntime(Timestep frameTime)
    {
        // What a frame may move the world by. A long first frame is the loading before it: nobody saw the world stand there, so the game
        // begins with one tick, not with seconds of timers and tweens already gone. A later hitch moves the world a tenth of a second at most
        // (the ticks have such a limit too, SimScheduler): nothing jumps through a wall or skips its animation. The unscaled clock keeps the
        // hitch's real time. A networked game's time belongs to its session and is left alone.
        constexpr float kLongestFrame = 0.1f;
        const bool standalone = m_NetMode == NetMode::Standalone;
        const Timestep realTime = standalone && m_Clock.Frame == 0 && static_cast<float>(frameTime) > kLongestFrame ? Timestep(TickSeconds) : frameTime;
        const Timestep worldTime = standalone ? Timestep(std::min(static_cast<float>(realTime), kLongestFrame)) : realTime;
        const bool step = !m_IsPaused || m_StepFrames-- > 0;
        GetGameUI().DispatchInjectedInput(*this, m_ViewportWidth, m_ViewportHeight);
        // The world's time (Time.Scale); what a script sets now counts from the next frame, so one frame has one speed.
        const Timestep ts(static_cast<float>(worldTime) * GetTimeScale());
        if (step)
        {
            m_Clock.DeltaTime = ts;
            m_Clock.UnscaledDeltaTime = realTime;
            m_Clock.Elapsed += static_cast<double>(m_Clock.DeltaTime);
            m_Clock.UnscaledElapsed += static_cast<double>(m_Clock.UnscaledDeltaTime);
            ++m_Clock.Frame;
        }
        uint32_t frameTicks = 0;
        uint64_t frameTickBase = m_SimScheduler.GetCurrentTick();
        if (step)
        {
            // Streamed levels first, outside every script call (unloading one calls OnDestroy): where the primary camera stood last
            // frame is the streaming source.
            if (Entity camera = GetPrimaryCameraEntity(); camera && camera.HasComponent<WorldTransformComponent>())
            {
                const glm::dvec3 source = camera.GetComponent<WorldTransformComponent>().GetPosition();
                UpdateLevelStreaming(&source, static_cast<float>(ts));
            }
            else
                UpdateLevelStreaming(nullptr, static_cast<float>(ts));

            // Collected first: a script may instantiate prefabs (new entities, new script components) or destroy entities. A
            // switched-off entity's scripts are not updated (Unity's inactive GameObject).
            ApplyActiveChanges();
            std::vector<entt::entity> scriptEntities;
            {
                auto scripts = m_Registry.view<ScriptComponent>(entt::exclude<InactiveInHierarchyComponent>);
                scriptEntities.assign(scripts.begin(), scripts.end());
            }
            // The frame's fixed ticks (AdvanceTicks -> SimScheduler): OnFixedUpdate and PrePhysics for each,
            // 3D physics steps as many in RunUpdateSystems; then OnUpdate once.
            frameTicks = AdvanceTicks(static_cast<float>(worldTime)); // (the scheduler scales it)
            frameTickBase = frameTicks > 0 ? (m_SimScheduler.GetLastStepFirstTick() - 1) : m_SimScheduler.GetCurrentTick();
            const bool hasCppSim = m_SimScheduler.GetRegisteredSystemCount() > 0;
            const bool hasCsSim = ScriptEngine::GetSimulationSystemCount() > 0;
            const float fixedDeltaF = static_cast<float>(m_SimScheduler.GetFixedDelta());
            // (2D physics steps between the ticks' OnFixedUpdates, the last tick after OnUpdate: UpdatePhysics2D)
            if (m_Physics2D)
                m_Physics2D->BeginFrame(frameTicks);
            for (uint32_t tick = 0; tick < frameTicks; ++tick)
            {
                if (m_Physics2D)
                    m_Physics2D->BeginTick();
                if (hasCppSim || hasCsSim)
                {
                    const SimTickContext ctx = m_SimScheduler.MakeContext(frameTickBase + tick + 1);
                    if (hasCppSim) m_SimScheduler.RunPhase(SimPhase::PrePhysics, ctx);
                    if (hasCsSim) ScriptEngine::OnSimTick(SimPhase::PrePhysics, ctx);
                }
                for (entt::entity handle : scriptEntities)
                {
                    if (m_Registry.valid(handle) && IsActiveInHierarchy(handle))
                        ScriptEngine::OnFixedUpdateEntity(Entity(handle, this), fixedDeltaF);
                }
                if (m_Physics2D)
                    m_Physics2D->EndFixedUpdate();
            }
            if (m_Physics2D && frameTicks > 0)
                m_Physics2D->ShowDrawnPoses();
            ScriptEngine::OnScriptClock(m_Clock.DeltaTime, m_Clock.UnscaledDeltaTime); // timers and tweens
            for (entt::entity handle : scriptEntities)
            {
                if (m_Registry.valid(handle) && IsActiveInHierarchy(handle))
                    ScriptEngine::OnUpdateEntity(Entity(handle, this), static_cast<float>(ts));
            }
            // Both run here, outside every script call: they call into managed code (OnCreate / OnDestroy).
            StartPendingScripts();
            ScriptEngine::OnScriptClockShowNew(); // (a fade-in begun this frame is not seen at full strength for one)
            FlushPendingDestroy();
        }
        UpdateVoxelWorld();
        UpdateVoxelPieces(step ? static_cast<float>(ts) : 0.0f);
        if (step)
            UpdatePhysics2D();
        RunUpdateSystems(ts, step, step);
        if (step)
        {
            // Post-physics & simulation phases driven by SimScheduler (GS1).
            const bool hasCppSim = m_SimScheduler.GetRegisteredSystemCount() > 0;
            const bool hasCsSim = ScriptEngine::GetSimulationSystemCount() > 0;
            if ((hasCppSim || hasCsSim) && frameTicks > 0)
            {
                for (uint32_t tick = 0; tick < frameTicks; ++tick)
                {
                    const SimTickContext ctx = m_SimScheduler.MakeContext(frameTickBase + tick + 1);
                    if (hasCppSim)
                    {
                        m_SimScheduler.RunPhase(SimPhase::PostPhysics, ctx);
                        m_SimScheduler.RunPhase(SimPhase::Simulation, ctx);
                        m_SimScheduler.RunPhase(SimPhase::LateSimulation, ctx);
                    }
                    if (hasCsSim)
                    {
                        ScriptEngine::OnSimTick(SimPhase::PostPhysics, ctx);
                        ScriptEngine::OnSimTick(SimPhase::Simulation, ctx);
                        ScriptEngine::OnSimTick(SimPhase::LateSimulation, ctx);
                    }
                }
            }

            // Animation notifies the animators crossed this frame, and the timelines' event keys, to the entity's scripts (main
            // thread: managed code).
            std::vector<std::pair<entt::entity, std::string>> notifies;
            for (auto entity : m_Registry.view<AnimatorComponent, ScriptComponent>())
            {
                for (const AnimationNotify& notify : m_Registry.get<AnimatorComponent>(entity).FiredNotifies)
                    notifies.emplace_back(entity, notify.Name);
            }
            for (auto entity : m_Registry.view<TimelinePlayerComponent, ScriptComponent>())
            {
                for (const std::string& name : m_Registry.get<TimelinePlayerComponent>(entity).FiredEvents)
                    notifies.emplace_back(entity, name);
            }
            for (auto entity : m_Registry.view<AnimatedSpriteComponent, ScriptComponent>())
            {
                for (const std::string& name : m_Registry.get<AnimatedSpriteComponent>(entity).FiredEvents)
                    notifies.emplace_back(entity, name);
            }
            for (const auto& [entity, name] : notifies)
            {
                if (m_Registry.valid(entity) && IsActiveInHierarchy(entity))
                    ScriptEngine::OnAnimationEvent(Entity(entity, this), name);
            }

            DispatchPhysics2DEvents(); // OnCollisionEnter2D, OnTriggerEnter2D, ... of this frame's steps
            DispatchPhysics3DEvents(frameTicks);

            // OnLateUpdate: after physics, animation and the transforms of this frame. What it moves is propagated again, so
            // a following camera shows where its target is this frame, not the one before.
            bool lateUpdated = false;
            std::vector<entt::entity> lateEntities;
            {
                auto scripts = m_Registry.view<ScriptComponent>(entt::exclude<InactiveInHierarchyComponent>);
                lateEntities.assign(scripts.begin(), scripts.end());
            }
            for (entt::entity handle : lateEntities)
            {
                if (m_Registry.valid(handle) && IsActiveInHierarchy(handle))
                    lateUpdated |= ScriptEngine::OnLateUpdateEntity(Entity(handle, this), static_cast<float>(ts));
            }
            if (lateUpdated && !m_Registry.view<Camera2DComponent>().empty())
                SceneGraph::UpdateWorldTransforms(m_Registry, m_EntityMap, m_CommandBuffers, m_MovedEntities); // (where the targets are now)
            lateUpdated |= UpdateCameras2D(static_cast<float>(ts));
            if (lateUpdated)
            {
                SceneGraph::UpdateWorldTransforms(m_Registry, m_EntityMap, m_CommandBuffers, m_MovedEntities);
                ApplySyncPoint();
            }
            if (m_SimScheduler.GetRegisteredSystemCount() > 0 || ScriptEngine::GetSimulationSystemCount() > 0)
            {
                const SimTickContext ctx = m_SimScheduler.MakeContext();
                if (m_SimScheduler.GetRegisteredSystemCount() > 0)
                    m_SimScheduler.RunPhase(SimPhase::RenderSync, ctx);
                if (ScriptEngine::GetSimulationSystemCount() > 0)
                    ScriptEngine::OnSimTick(SimPhase::RenderSync, ctx);
            }
            StartPendingScripts();
            FlushPendingDestroy();
        }
        SyncGpuScene();

        // The primary camera's world transform is current once the update systems have run.
        Camera* mainCamera = nullptr;
        glm::dmat4 cameraTransform(1.0);
        if (Entity camera = GetPrimaryCameraEntity(); camera && camera.HasComponent<WorldTransformComponent>())
        {
            mainCamera = &camera.GetComponent<CameraComponent>().Camera;
            cameraTransform = camera.GetComponent<WorldTransformComponent>().WorldMatrix;
        }

        UpdateAudio(cameraTransform);

        // (Headless: nothing is drawn.)
        if (mainCamera && m_renderer)
        {
            m_renderer->BeginScene(*mainCamera, cameraTransform);
            RunSubmitSystems();
            // (real time: menus move while the world stands still)
            GetGameUI().SyncAndUpdate(*this, m_renderer, m_renderer2D, static_cast<float>(realTime), true, m_ViewportWidth, m_ViewportHeight);
            m_renderer->EndScene();
        }
    }

    void Scene::OnUpdateSimulation(Timestep ts, EditorCamera& camera)
    {
        const bool step = !m_IsPaused || m_StepFrames-- > 0;
        if (step)
        {
            // Simulate streams levels around the editor camera (Unreal's Simulate does the same with its viewport).
            const glm::dvec3 source = camera.GetPosition();
            UpdateLevelStreaming(&source, static_cast<float>(ts));
            AdvanceTicks(static_cast<float>(ts)); // the physics' ticks (no scripts run in Simulate)
        }
        UpdateVoxelWorld();
        Update2DView();
        if (step)
            UpdatePhysics2D();
        RunUpdateSystems(ts, step, step);
        SyncGpuScene();
        UpdateAudio(glm::translate(glm::dmat4(1.0), camera.GetPosition()) * glm::dmat4(glm::toMat4(camera.GetOrientation())));

        m_renderer->BeginScene(camera);
        RunSubmitSystems();
        GetGameUI().SyncAndUpdate(*this, m_renderer, m_renderer2D, static_cast<float>(ts), true, m_ViewportWidth, m_ViewportHeight);
        m_renderer->EndScene();
    }

    void Scene::OnUpdateEditor(Timestep ts, EditorCamera& camera)
    {
        // A world's cells the editor loads or unloads (by hand: no streaming source while editing), and its HLODs around the camera.
        if (m_World.Settings.Enabled)
        {
            UpdateEditorHLODs(camera.GetPosition());
            if (!m_Levels.empty())
                UpdateLevelStreaming(nullptr, static_cast<float>(ts));
        }
        UpdateVoxelWorld();
        Update2DView();
        RunUpdateSystems(ts, false, true);
        SyncGpuScene();

        m_renderer->BeginScene(camera);
        RunSubmitSystems();
        GetGameUI().SyncAndUpdate(*this, m_renderer, m_renderer2D, static_cast<float>(ts), false, m_ViewportWidth, m_ViewportHeight);
        m_renderer->EndScene();
    }

    void Scene::RegisterSystems()
    {
        using NoxTasks::ComponentAccess;
        // Game Update. (2D physics ran just before: UpdatePhysics2D.) Declared access orders them: Physics 3D and Animation write transforms, propagation reads them.
        m_UpdateSystems.AddSystem("Physics 3D",
            ComponentAccess().Read<RigidBody3DComponent>().Write<CharacterController3DComponent, TransformComponent, DirtyTransformComponent>(),
            [this]() { UpdatePhysics3D(); });
        m_UpdateSystems.AddSystem("Animation",
            ComponentAccess().Read<WorldTransformComponent, RelationshipComponent>().Write<AnimatorComponent, TransformComponent, DirtyTransformComponent, CharacterController3DComponent, BoneSocketComponent>(),
            [this]() { UpdateAnimators(); UpdateBoneSockets(); });
        m_UpdateSystems.AddSystem("Timelines",
            ComponentAccess().Read<RelationshipComponent, TagComponent>()
                .Write<TimelinePlayerComponent, TransformComponent, DirtyTransformComponent, DirectionalLightComponent, PointLightComponent, SpotLightComponent, CameraComponent>(),
            [this]() { UpdateTimelines(); });
        m_UpdateSystems.AddSystem("Splines",
            ComponentAccess().Read<WorldTransformComponent, RelationshipComponent>()
                .Write<SplineComponent, SplineGraphComponent, SplineFollowerComponent, TransformComponent, DirtyTransformComponent>(),
            [this]() { UpdateSplines(); });
        m_UpdateSystems.AddSystem("Navigation",
            ComponentAccess().Read<RelationshipComponent, WorldTransformComponent, NavBoundsComponent>()
                .Write<NavObstacleComponent, NavAgentComponent, CharacterController3DComponent, RigidBody2DComponent, TransformComponent, DirtyTransformComponent>(),
            [this]() { UpdateNavigation(); });
        m_UpdateSystems.AddSystem("Transform Propagation",
            ComponentAccess().Read<TransformComponent, RelationshipComponent, MeshComponent>().Write<WorldTransformComponent, DirtyTransformComponent, MovedEntities>(),
            [this]() { SceneGraph::UpdateWorldTransforms(m_Registry, m_EntityMap, m_CommandBuffers, m_MovedEntities); });
        // Animated sprites and 2D particles (Scene2D.cpp), where they are now.
        m_UpdateSystems.AddSystem("Sprites 2D",
            ComponentAccess().Read<WorldTransformComponent>().Write<AnimatedSpriteComponent, SpriteRendererComponent, Particles2DComponent>(),
            [this]() { UpdateSprites2D(); });
        // Particles spawn where their emitter is now: after propagation.
        m_UpdateSystems.AddSystem("Particles",
            ComponentAccess().Read<WorldTransformComponent>().Write<ParticleEmitterComponent, TrailRendererComponent, BeamRendererComponent, VolumeComponent, VfxComponent>(),
            [this]() { UpdateParticles(); });

        // Submission (after BeginScene). No conflicts: they run in parallel. Meshes are not submitted: the GPU scene keeps
        // them (SyncGpuScene).
        m_SubmitSystems.AddSystem("Submit Lights",
            ComponentAccess().Read<WorldTransformComponent, CameraComponent, DirectionalLightComponent, PointLightComponent, SpotLightComponent,
                                   RectLightComponent, DiscLightComponent, ReflectionProbeComponent, IrradianceVolumeComponent, VfxComponent>().Write<LightSubmission>(),
            [this]() { SubmitLights(); });
        m_SubmitSystems.AddSystem("Submit 2D",
            ComponentAccess().Read<WorldTransformComponent, SpriteRendererComponent, CircleRendererComponent, TextComponent, TilemapComponent, LineRenderer2DComponent, Particles2DComponent, Light2DComponent, LightOccluder2DComponent, Environment2DComponent>().Write<Renderer2DSubmission>(),
            [this]() { Submit2D(); });
        m_SubmitSystems.AddSystem("Submit Particles",
            ComponentAccess().Read<WorldTransformComponent, ParticleEmitterComponent, TrailRendererComponent, BeamRendererComponent, DecalComponent, DistortionComponent, VolumeComponent, LocalFogVolumeComponent, VfxComponent>().Write<ParticleSubmission>(),
            [this]() { SubmitParticles(); });
        m_SubmitSystems.AddSystem("Submit Post Process",
            ComponentAccess().Read<WorldTransformComponent, PostProcessVolumeComponent>().Write<PostProcessSubmission>(),
            [this]() { SubmitPostProcess(); });
        m_SubmitSystems.AddSystem("Submit Voxel World",
            ComponentAccess().Read<VoxelWorldComponent>().Write<VoxelWorldSubmission>(),
            [this]() { SubmitVoxelWorld(); });
    }

    void Scene::RunUpdateSystems(Timestep ts, bool stepPhysics, bool stepAnimation)
    {
        NOX_PROFILE_SCOPE("Scene Update Systems");
        m_FrameInput = { static_cast<float>(ts), stepPhysics, stepAnimation, stepPhysics ? m_PendingTicks : 0u,
                         std::clamp(m_FixedTimeAccumulator / TickSeconds, 0.0f, 1.0f) };
        m_PendingTicks = 0;
        m_UpdateSystems.Run();
        ApplySyncPoint();
        SyncPendingPhysics3D();
    }

    uint32_t Scene::AdvanceTicks(float ts)
    {
        // Delegates to SimScheduler (GS1): capped catchup ticks prevent spiral of death, respects TimeScale & StepOneTick.
        const uint32_t ticks = m_SimScheduler.Advance(static_cast<double>(ts));
        m_PendingTicks += ticks;
        m_Tick = m_SimScheduler.GetCurrentTick();
        m_FixedTimeAccumulator = static_cast<float>(m_SimScheduler.GetAccumulator());
        return ticks;
    }

    void Scene::RunSubmitSystems()
    {
        NOX_PROFILE_SCOPE("Scene Submit Systems");
        m_SubmitSystems.Run();
        ApplySyncPoint();
    }

    void Scene::RefreshMeshEntities(AssetHandle mesh)
    {
        // Registered again with the mesh's materials as they are now (OnMeshEntityChanged's path).
        for (auto [entity, component] : m_Registry.view<MeshComponent>().each())
        {
            if (component.Mesh == mesh)
                m_PendingMeshEntities.push_back(entity);
        }
    }

    void Scene::OnMeshEntityChanged(entt::registry&, entt::entity entity)
    {
        // Components change on the main thread only (directly or at a sync point).
        m_PendingMeshEntities.push_back(entity);
    }

    void Scene::OnActiveChanged(entt::registry&, entt::entity entity)
    {
        // Applied later (ApplyActiveChanges): on_destroy fires while the component is still there.
        m_PendingActiveChanges.push_back(entity);
    }

    void Scene::ApplyActiveChanges()
    {
        if (m_PendingActiveChanges.empty())
            return;
        std::vector<entt::entity> pending;
        pending.swap(m_PendingActiveChanges);
        for (entt::entity entity : pending)
        {
            if (m_Registry.valid(entity))
                RefreshActiveTree(entity);
        }
    }

    void Scene::SetHiddenInEditor(Entity entity, bool hidden)
    {
        if (!entity || hidden == m_Registry.all_of<EditorHiddenComponent>(entity))
            return;
        if (hidden)
            m_Registry.emplace<EditorHiddenComponent>(entity);
        else
            m_Registry.remove<EditorHiddenComponent>(entity);
        RefreshActiveTree(entity);
    }

    void Scene::RefreshActiveTree(entt::entity root)
    {
        // Inactive in the hierarchy: switched off itself, or its parent is. Every entity whose state changes is re-registered: its
        // meshes leave or rejoin the GPU scene, its body / character / collider is made again (or not, while inactive).
        // Hidden in the editor (the Hierarchy's eye) goes down the same way; it only takes the meshes out.
        bool parentInactive = false;
        bool parentHidden = false;
        if (const auto* relationship = m_Registry.try_get<RelationshipComponent>(root); relationship && relationship->Parent != 0)
        {
            if (auto parent = m_EntityMap.find(relationship->Parent); parent != m_EntityMap.end() && m_Registry.valid(parent->second))
            {
                parentInactive = m_Registry.all_of<InactiveInHierarchyComponent>(parent->second);
                parentHidden = m_Registry.all_of<EditorHiddenInHierarchyComponent>(parent->second);
            }
        }
        struct Pending { entt::entity Entity; bool AboveInactive; bool AboveHidden; };
        std::vector<Pending> pending{ { root, parentInactive, parentHidden } };
        while (!pending.empty())
        {
            const auto [entity, aboveInactive, aboveHidden] = pending.back();
            pending.pop_back();
            const bool inactive = aboveInactive || m_Registry.all_of<InactiveComponent>(entity);
            const bool hidden = aboveHidden || m_Registry.all_of<EditorHiddenComponent>(entity);
            if (hidden != m_Registry.all_of<EditorHiddenInHierarchyComponent>(entity))
            {
                if (hidden)
                    m_Registry.emplace<EditorHiddenInHierarchyComponent>(entity);
                else
                    m_Registry.remove<EditorHiddenInHierarchyComponent>(entity);
                if (m_Registry.all_of<MeshComponent>(entity))
                    m_PendingMeshEntities.push_back(entity);
            }
            if (inactive != m_Registry.all_of<InactiveInHierarchyComponent>(entity))
            {
                if (inactive)
                    m_Registry.emplace<InactiveInHierarchyComponent>(entity);
                else
                    m_Registry.remove<InactiveInHierarchyComponent>(entity);
                if (m_Registry.all_of<MeshComponent>(entity))
                    m_PendingMeshEntities.push_back(entity);
                if (m_Registry.any_of<RigidBody3DComponent, CharacterController3DComponent, BoxCollider3DComponent, SphereCollider3DComponent,
                                      CapsuleCollider3DComponent, CylinderCollider3DComponent, PlaneCollider3DComponent, MeshCollider3DComponent>(entity))
                    OnPhysics3DComponentChanged(m_Registry, entity);
                // Unity's AudioSource: switched off, it stops; switched on again in Play, a Play On Start one plays again.
                if (auto* source = m_Registry.try_get<AudioSourceComponent>(entity))
                {
                    if (inactive)
                    {
                        AudioEngine::Stop(source->Voice);
                        source->Voice = 0;
                        source->PendingPlay = false;
                    }
                    else if (m_AudioRunning && source->PlayOnStart)
                        source->PendingPlay = true;
                }
            }
            if (const auto* relationship = m_Registry.try_get<RelationshipComponent>(entity))
            {
                for (UUID child : relationship->Children)
                {
                    if (auto found = m_EntityMap.find(child); found != m_EntityMap.end() && m_Registry.valid(found->second))
                        pending.push_back({ found->second, inactive, hidden });
                }
            }
        }
    }

    glm::dmat4 Scene::GetFirstPersonTransform()
    {
        const Entity camera = GetPrimaryCameraEntity();
        if (!camera || !m_Registry.all_of<CameraComponent, WorldTransformComponent>(camera))
            return glm::dmat4(1.0);
        const CameraComponent& component = m_Registry.get<CameraComponent>(camera);
        if (component.Camera.GetProjectionType() != SceneCamera::ProjectionType::Perspective || (component.FirstPersonFOV <= 0.0f && component.FirstPersonScale == 1.0f))
            return glm::dmat4(1.0);
        // (as it is now: a script that moved the camera this frame asks where the muzzle of its weapon is drawn)
        return FirstPersonTransform(CurrentWorldMatrix(camera), component.Camera.GetPerspectiveVerticalFOV(),
                                    glm::radians(component.FirstPersonFOV), component.FirstPersonScale);
    }

    void Scene::SyncGpuScene()
    {
        NOX_PROFILE_SCOPE("Sync GPU Scene");
        PollAsyncNavMeshBake();
        SyncSplineGeometry(false);
        ApplyActiveChanges();
        std::vector<AssetHandle>& missingAssets = m_MissingAssets.Local();

        // 0. Model instances whose model finished loading get their node entities (registered below as new meshes).
        {
            NOX_PROFILE_SCOPE("Spawn Model Instances");
            ModelInstance::SpawnPending(*this);
            std::vector<Entity> spawned;
            PrefabInstance::SpawnPending(*this, &spawned);
            // While the scene runs: a level that came in, a prefab inside one a script placed.
            if (!spawned.empty() && (m_IsRunning || m_Physics3DScene))
                StartLateEntities(spawned);
        }

        // Headless (a dedicated server): the entities exist as above; nothing is registered with a GPU.
        if (!m_renderer)
            return;

        // 1. Another scene rendered last (e.g. edit <-> play): register every mesh entity again.
        const bool rebound = m_renderer->BindGpuScene(m_SceneID);
        if (rebound)
        {
            m_MeshRegistrations.clear();
            m_SkinnedMeshEntities.clear();
            m_MorphedMeshEntities.clear();
            m_ParameterizedMeshEntities.clear();
            m_FirstPersonMeshEntities.clear();
            m_PendingMeshEntities.clear();
            for (auto entity : m_Registry.view<MeshComponent>())
                m_PendingMeshEntities.push_back(entity);
        }

        // 2. Entities whose mesh was unloaded under their instances (kept for the instance batches, step 4a).
        std::vector<int32_t> invalidated;
        m_renderer->ConsumeInvalidatedMeshEntities(invalidated);
        for (int32_t entityID : invalidated)
            m_PendingMeshEntities.push_back(static_cast<entt::entity>(entityID));
        // ... and entities drawing a mesh made at run time that changed (new geometry, material, destroyed).
        {
            std::vector<AssetHandle> changed;
            DynamicMeshes::ConsumeChanged(changed);
            if (!changed.empty())
            {
                const std::unordered_set<AssetHandle> meshes(changed.begin(), changed.end());
                for (auto entity : m_Registry.view<MeshComponent>())
                {
                    if (meshes.contains(m_Registry.get<MeshComponent>(entity).Mesh))
                        m_PendingMeshEntities.push_back(entity);
                }
            }
        }

        // 2a. Streamed levels complete and ready shown in one frame; 2b. HLODs shown or hidden by their cells (§5.13.2).
        UpdateStreamedLevelVisibility();
        UpdateHLODVisibility();
        // The levels not shown yet: their meshes are registered hidden.
        std::unordered_set<uint64_t> hiddenLevels;
        for (const StreamedLevel& streamed : m_Levels)
        {
            if (!streamed.Shown)
                hiddenLevels.insert(streamed.Level);
        }

        // 2c. The voxel world as chunk meshes (Renderer Settings > Voxel World > Voxel Primary Visibility > Chunk Meshes; VX2 part 2):
        // built on worker threads, uploaded a few parts a frame, registered as the Voxel World entity's instances.
        {
            // (An endless world too, VX6 part 3: the chunk meshes follow its streaming -- UpdateVoxelStreaming hands them each step.)
            const bool voxelHidden = m_VoxelWorldEntity >= 0 && m_Registry.valid(static_cast<entt::entity>(m_VoxelWorldEntity)) &&
                                     m_Registry.all_of<EditorHiddenInHierarchyComponent>(static_cast<entt::entity>(m_VoxelWorldEntity));
            const bool chunkMeshes = m_VoxelWorld && !voxelHidden && m_renderer->GetVoxelVisibility() == Renderer::VoxelVisibility::ChunkMeshes;
            // VX11: Brick Boxes / Compute Rays draw the world and something ray traces the scene -- rays meet the bricks as boxes (the
            // renderer's own: VoxelRayScene). Only the faces of glowing voxels are meshes in the TLAS: the lights the rays sample.
            const auto glowing = [this]()
            {
                const Voxel::VoxelMaterialTable& table = m_VoxelWorld->MaterialTable();
                for (size_t id = 1; id < table.Size(); ++id)
                    if (table.Get(static_cast<Voxel::MaterialId>(id)).IsEmissive())
                        return true;
                return false;
            };
            const bool lights = m_VoxelWorld && m_VoxelWorld->IsReady() && !voxelHidden && !chunkMeshes && m_renderer->GetVoxelRayTracing() &&
                                m_renderer->IsSceneTlasUsed() && glowing();
            if ((chunkMeshes || lights) && !m_VoxelChunkMeshes)
                m_VoxelChunkMeshes = std::make_shared<VoxelChunkMeshes>();
            if (m_VoxelChunkMeshes)
            {
                m_VoxelChunkMeshes->Sync(*m_renderer, m_VoxelWorld, chunkMeshes || lights, m_VoxelWorldEntity, rebound,
                                         lights ? VoxelChunkMeshes::Faces::Glowing : VoxelChunkMeshes::Faces::All);
                const VoxelChunkMeshes::Stats stats = m_VoxelChunkMeshes->GetStats();
                m_renderer->SetVoxelChunkMeshStats({ stats.Building, stats.Parts, stats.Uploaded, stats.Quads, stats.Triangles, stats.BuildMs, stats.Drawn,
                                                     stats.CoarseChunks });
            }

            // Glass voxels: the bricks leave them out, the see-through mesh pass draws them (Chunk Meshes draw their own).
            const bool glass = m_VoxelWorld && m_VoxelWorld->IsReady() && !voxelHidden && !chunkMeshes && m_VoxelWorld->World()->Clear();
            if (glass && !m_VoxelGlass)
                m_VoxelGlass = std::make_shared<VoxelChunkMeshes>();
            if (m_VoxelGlass)
                m_VoxelGlass->Sync(*m_renderer, m_VoxelWorld, glass, m_VoxelWorldEntity, rebound, VoxelChunkMeshes::Faces::Glass);

            // The land beyond the voxels (VX10).
            const VoxelWorldComponent* voxelComponent = m_VoxelWorld && !voxelHidden && m_VoxelWorldEntity >= 0
                ? m_Registry.try_get<VoxelWorldComponent>(static_cast<entt::entity>(m_VoxelWorldEntity)) : nullptr;
            const float farLand = voxelComponent && voxelComponent->Endless ? voxelComponent->FarLandDistance : 0.0f;
            if (farLand > 0.0f && !m_VoxelFarLand)
                m_VoxelFarLand = std::make_shared<VoxelFarLandMeshes>();
            if (m_VoxelFarLand)
                m_VoxelFarLand->Sync(*m_renderer, m_VoxelWorld, farLand, m_VoxelWorldEntity, rebound,
                                     (chunkMeshes || m_renderer->GetVoxelRayTracing()) && m_renderer->IsSceneTlasUsed());
        }

        // 3. Added, changed and removed mesh entities. An entity whose assets are not loaded yet stays pending (the
        // sync point requests them).
        if (!m_PendingMeshEntities.empty())
        {
            NOX_PROFILE_SCOPE("Register Mesh Entities");
            std::vector<entt::entity> pending;
            pending.swap(m_PendingMeshEntities);
            std::sort(pending.begin(), pending.end());
            pending.erase(std::unique(pending.begin(), pending.end()), pending.end());

            // New instances are spread over frames: a model's thousands of entities arrive in one frame (Bistro: 2909,
            // 14.5 ms). Removals are never delayed.
            constexpr size_t RegistrationsPerFrame = 512;
            size_t registrationBudget = RegistrationsPerFrame;
            for (entt::entity entity : pending)
            {
                if (auto found = m_MeshRegistrations.find(entity); found != m_MeshRegistrations.end())
                {
                    m_renderer->RemoveMeshInstances(found->second.Instances);
                    if (found->second.Skinned)
                        std::erase(m_SkinnedMeshEntities, entity);
                    if (found->second.Morphed)
                        std::erase(m_MorphedMeshEntities, entity);
                    if (found->second.Parameterized)
                        std::erase(m_ParameterizedMeshEntities, entity);
                    if (found->second.FirstPerson)
                        std::erase(m_FirstPersonMeshEntities, entity);
                    m_MeshRegistrations.erase(found);
                }

                if (!m_Registry.valid(entity))
                {
                    m_AnimationWaits.erase(entity);
                    continue;
                }
                const MeshComponent* mesh = m_Registry.try_get<MeshComponent>(entity);
                if (!mesh)
                    continue;
                if (const HLODComponent* hlod = m_Registry.try_get<HLODComponent>(entity); hlod && hlod->Hidden)
                    continue; // its cell is in
                if (m_Registry.any_of<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>(entity))
                    continue; // switched off or hidden by the Hierarchy's eye: re-registered when shown (RefreshActiveTree)
                const WorldTransformComponent* world = m_Registry.try_get<WorldTransformComponent>(entity);
                if (!world)
                {
                    // Added at the sync point by transform propagation.
                    m_PendingMeshEntities.push_back(entity);
                    continue;
                }
                // An animated character is not drawn before its animation graph has posed it with all its clips loaded -- not in
                // its rest pose (a T-pose) while they load (Unreal never shows a skeletal mesh before its animation runs). At most
                // MaxAnimationWaitSeconds: a clip that never loads (a missing file) does not hide it for good.
                if (const AnimatorComponent* animator = m_Registry.try_get<AnimatorComponent>(entity);
                    animator && animator->Graph != 0 && animator->Playing && !animator->GraphInstance.IsPoseReady())
                {
                    constexpr auto MaxAnimationWaitSeconds = std::chrono::seconds(5);
                    const auto now = std::chrono::steady_clock::now();
                    const auto since = m_AnimationWaits.try_emplace(entity, now).first->second;
                    if (now - since < MaxAnimationWaitSeconds)
                    {
                        m_PendingMeshEntities.push_back(entity);
                        continue;
                    }
                }
                m_AnimationWaits.erase(entity);
                if (registrationBudget == 0)
                {
                    m_PendingMeshEntities.push_back(entity);
                    continue;
                }
                --registrationBudget;

                MeshRegistration registration;
                if (!hiddenLevels.empty())
                {
                    const LevelComponent* level = m_Registry.try_get<LevelComponent>(entity);
                    registration.Hidden = level && hiddenLevels.contains(level->Level);
                }
                if (!m_renderer->AddMeshInstances(world->WorldMatrix, *mesh, m_Registry.try_get<MaterialComponent>(entity),
                                                  static_cast<int32_t>(entity), registration.Instances, missingAssets, registration.Hidden))
                    m_PendingMeshEntities.push_back(entity);
                if (registration.Instances.empty())
                    continue;

                // Skinning applies to skeletal mesh assets only.
                registration.Skinned = m_Registry.all_of<AnimatorComponent>(entity) && AssetManager::GetAssetType(mesh->Mesh) == AssetType::Mesh;
                if (registration.Skinned)
                    m_SkinnedMeshEntities.push_back(entity);
                registration.Morphed = m_renderer->HasMorphTargets(registration.Instances);
                if (registration.Morphed)
                    m_MorphedMeshEntities.push_back(entity);
                const MaterialComponent* material = m_Registry.try_get<MaterialComponent>(entity);
                registration.Parameterized = material && material->HasParameters();
                if (registration.Parameterized)
                    m_ParameterizedMeshEntities.push_back(entity);
                registration.FirstPerson = mesh->FirstPerson && m_IsRunning;
                if (registration.FirstPerson)
                    m_FirstPersonMeshEntities.push_back(entity);
                m_MeshRegistrations.emplace(entity, std::move(registration));
            }
        }

        // 4. World transforms that changed this frame.
        m_MovedEntities.ForEach([this](std::vector<entt::entity>& entities)
        {
            for (entt::entity entity : entities)
            {
                auto found = m_MeshRegistrations.find(entity);
                if (found != m_MeshRegistrations.end())
                    m_renderer->SetMeshInstancesTransform(found->second.Instances, m_Registry.get<WorldTransformComponent>(entity).WorldMatrix);
            }
            entities.clear();
        });
        // The hands and the weapon, reshaped around where the camera is now (it moves every frame).
        if (!m_FirstPersonMeshEntities.empty())
        {
            const glm::dmat4 firstPerson = GetFirstPersonTransform();
            for (entt::entity entity : m_FirstPersonMeshEntities)
                m_renderer->SetMeshInstancesTransform(m_MeshRegistrations.at(entity).Instances, firstPerson * m_Registry.get<WorldTransformComponent>(entity).WorldMatrix);
        }

        // 4a. Scripts' instance batches (GS4 part 2): new copies within a budget, the transforms set this frame.
        if (m_InstanceBatches)
        {
            NOX_PROFILE_SCOPE("Instance Batches");
            m_InstanceBatches->Sync(*m_renderer, rebound, invalidated, missingAssets);
        }

        // 5. This frame's joint matrices: built in parallel (each skinned mesh writes its own animator's), handed to the renderer in
        //    order.
        const uint32_t skinnedCount = static_cast<uint32_t>(m_SkinnedMeshEntities.size());
        m_SkinnedBones.resize(skinnedCount);
        NoxTasks::JobSystem::Get().ParallelFor("Skin Matrices", skinnedCount, SkinnedMeshesPerTask, [this](uint32_t, uint32_t begin, uint32_t end)
        {
            for (uint32_t index = begin; index < end; ++index)
            {
                const entt::entity entity = m_SkinnedMeshEntities[index];
                m_SkinnedBones[index] = GetBoneTransforms(entity, m_Registry.get<WorldTransformComponent>(entity).WorldMatrix);
            }
        });
        for (uint32_t index = 0; index < skinnedCount; ++index)
        {
            const std::vector<glm::mat4>* bones = m_SkinnedBones[index];
            m_renderer->SetMeshInstancesBones(m_MeshRegistrations.at(m_SkinnedMeshEntities[index]).Instances,
                                              bones ? std::span<const glm::mat4>(*bones) : std::span<const glm::mat4>());
        }

        // 6. This frame's morph target weights (the entity's, the meshes' defaults for the targets it does not name).
        for (entt::entity entity : m_MorphedMeshEntities)
        {
            const MeshComponent* mesh = m_Registry.try_get<MeshComponent>(entity);
            if (!mesh)
                continue;
            if (mesh->AnimatedMorphWeights.empty() && mesh->SequencerMorphWeights.empty())
            {
                m_renderer->SetMeshInstancesMorphWeights(m_MeshRegistrations.at(entity).Instances, mesh->MorphWeights);
                continue;
            }
            // The mesh's defaults < animation < sequencer < set by hand or a script.
            std::map<std::string, float> weights = mesh->AnimatedMorphWeights;
            for (const auto& [target, weight] : mesh->SequencerMorphWeights)
                weights[target] = weight;
            for (const auto& [target, weight] : mesh->MorphWeights)
                weights[target] = weight;
            m_renderer->SetMeshInstancesMorphWeights(m_MeshRegistrations.at(entity).Instances, weights);
        }

        // 7. Material parameters: an entity that gained or lost them (a sequencer's track started or a script set one) draws with
        //    records of its own or the shared ones again (registered anew); the others' records take the values as they are now.
        for (auto entity : m_Registry.view<MaterialComponent>())
        {
            const auto found = m_MeshRegistrations.find(entity);
            if (found != m_MeshRegistrations.end() && found->second.Parameterized != m_Registry.get<MaterialComponent>(entity).HasParameters())
                m_PendingMeshEntities.push_back(entity);
        }
        for (entt::entity entity : m_ParameterizedMeshEntities)
        {
            const MeshComponent* mesh = m_Registry.try_get<MeshComponent>(entity);
            const MaterialComponent* material = m_Registry.try_get<MaterialComponent>(entity);
            if (mesh && material)
                m_renderer->RefreshEntityMaterials(*mesh, *material, static_cast<int32_t>(entity));
        }
    }

    void Scene::UpdateWorldTransformsNow()
    {
        // Every entity's world transform as its transform and parents say, now (the frame's Transform Propagation does it otherwise).
        // A scene just loaded has none yet -- each WorldTransformComponent is the identity until the first frame -- and the physics
        // makes its bodies and characters at their world transforms when it starts: NoxRuntime made every body of the scene file at
        // the origin (NetDemo's ground 10 cm higher than drawn, so a NoxRuntime server and the editor's Play disagreed by 10 cm and the
        // editor's player was corrected several times a second). The editor's Play copies a scene the editor has updated already.
        SceneGraph::UpdateWorldTransforms(m_Registry, m_EntityMap, m_CommandBuffers, m_MovedEntities);
        ApplySyncPoint();
    }

    void Scene::ApplySyncPoint()
    {
        NOX_PROFILE_SCOPE("Scene Sync Point");

        m_CommandBuffers.ForEach([this](EntityCommandBuffer& commandBuffer) { commandBuffer.Apply(*this); });

        // Requests happen on the main thread; the entities stay pending until their assets are Ready.
        m_MissingAssets.ForEach([](std::vector<AssetHandle>& handles)
        {
            for (AssetHandle handle : handles)
                AssetManager::RequestAsset(handle);
            handles.clear();
        });
    }

    void Scene::UpdatePhysics3D()
    {
        if (!m_FrameInput.StepPhysics || !m_Physics3DScene)
            return;

        m_Physics3DScene->StepTicks(m_FrameInput.FixedTicks, m_FrameInput.TickAlpha);
    }

    void Scene::StartParticles()
    {
        // Play / Simulate start every emitter over (the editor's preview ran them while editing).
        for (auto entity : m_Registry.view<ParticleEmitterComponent>())
            ParticleSystem::Restart(m_Registry.get<ParticleEmitterComponent>(entity));
    }

    namespace
    {
        glm::dmat4 ComposeVfxLayerWorld(const glm::dmat4& entityWorld, const VfxLayer& layer, float scale, float unit)
        {
            const glm::dmat4 offset = glm::translate(glm::dmat4(1.0), glm::dvec3(layer.LocalOffset * (unit * scale)));
            const glm::dmat4 rot = glm::dmat4(glm::toMat4(glm::quat(glm::radians(layer.LocalRotation))));
            return entityWorld * offset * rot;
        }

        bool IsVfxLayerActive(const VfxLayer& layer, float time)
        {
            if (!layer.Enabled)
                return false;
            if (time < layer.StartDelay)
                return false;
            if (layer.Duration > 0.0f && time > layer.StartDelay + layer.Duration)
                return false;
            return true;
        }

        float ResolveVfxIntensity(const VfxAsset& asset, const VfxComponent& vfx)
        {
            if (auto it = vfx.Runtime.FloatParams.find("Intensity"); it != vfx.Runtime.FloatParams.end())
                return std::max(it->second, 0.0f);
            for (const auto& p : asset.Parameters)
            {
                if (p.Type == VfxParamType::Float && p.Name == "Intensity")
                    return std::max(p.FloatValue, 0.0f);
            }
            return 1.0f;
        }

        glm::vec4 ResolveVfxTint(const VfxComponent& vfx)
        {
            glm::vec4 tint = vfx.ColorTint;
            if (auto it = vfx.Runtime.ColorParams.find("Color"); it != vfx.Runtime.ColorParams.end())
                tint *= it->second;
            return tint;
        }

        void UpdateTrailNodes(TrailSimulation& sim, const TrailRendererComponent& trail, const glm::dvec3& headPos, float dt, float unit, bool emitting)
        {
            const float life = std::max(trail.Lifetime, 0.02f);
            sim.Time += dt;
            for (auto& node : sim.Nodes)
                node.Age += dt;
            std::erase_if(sim.Nodes, [life](const TrailSimulation::Node& n) { return n.Age >= life; });

            if (!emitting)
                return;

            const double minDist = static_cast<double>(std::max(trail.MinVertexDistance, 0.005f) * unit);
            if (sim.Nodes.empty())
            {
                sim.Nodes.push_back({ headPos, 0.0f });
            }
            else if (sim.Nodes.size() == 1u)
            {
                if (glm::length(headPos - sim.Nodes[0].Position) >= minDist)
                    sim.Nodes.push_back({ headPos, 0.0f });
            }
            else
            {
                const double dist = glm::length(headPos - sim.Nodes[sim.Nodes.size() - 2u].Position);
                if (dist >= minDist)
                {
                    if (glm::length(headPos - sim.Nodes.back().Position) > 1e-4 * unit)
                    {
                        sim.Nodes.push_back({ headPos, 0.0f });
                        if (sim.Nodes.size() > 512u)
                            sim.Nodes.erase(sim.Nodes.begin());
                    }
                    else
                    {
                        sim.Nodes.back().Position = headPos;
                        sim.Nodes.back().Age = 0.0f;
                    }
                }
                else
                {
                    sim.Nodes.back().Position = headPos;
                    sim.Nodes.back().Age = 0.0f;
                }
            }
        }
    }

    void Scene::OnSplineMeshDestroyed(entt::registry& registry, entt::entity entity)
    {
        auto& sm = registry.get<SplineMeshComponent>(entity);
        if (sm.RuntimeMesh != 0 && DynamicMeshes::Exists(sm.RuntimeMesh))
            DynamicMeshes::Destroy(sm.RuntimeMesh);
        sm.RuntimeMesh = 0;
    }

    void Scene::OnSplineInstancerDestroyed(entt::registry& registry, entt::entity entity)
    {
        auto& si = registry.get<SplineInstancerComponent>(entity);
        std::vector<UUID> toDestroy = std::move(si.SpawnedEntities);
        si.SpawnedEntities.clear();
        for (UUID id : toDestroy)
        {
            if (Entity child = GetEntityByUUID(id))
                DestroyEntity(child);
        }
    }

    void Scene::OnNavObstacleDestroyed(entt::registry& registry, entt::entity entity)
    {
        auto& ob = registry.get<NavObstacleComponent>(entity);
        if (m_NavWorld && ob.RuntimeId != 0)
            m_NavWorld->RemoveObstacle(0, ob.RuntimeId);
        ob.ResetRuntimeState();
    }

    void Scene::OnNavAgentDestroyed(entt::registry& registry, entt::entity entity)
    {
        auto& ag = registry.get<NavAgentComponent>(entity);
        if (m_NavWorld && ag.RuntimeCrowdAgent != kInvalidNavCrowdAgent)
            m_NavWorld->RemoveCrowdAgent(ag.ProfileIndex, ag.RuntimeCrowdAgent);
        ag.RuntimeCrowdAgent = kInvalidNavCrowdAgent;
    }

    bool Scene::IsNavMeshBakeInFlight() const
    {
        return m_SplineGeometry && m_SplineGeometry->PendingNavBake.IsValid() && !m_SplineGeometry->PendingNavBake.IsReady();
    }

    void Scene::ClearNavMesh()
    {
        if (m_NavWorld)
            m_NavWorld->ClearAll();
        for (auto e : m_Registry.view<NavObstacleComponent>())
            m_Registry.get<NavObstacleComponent>(e).ResetRuntimeState();
        for (auto e : m_Registry.view<NavAgentComponent>())
            m_Registry.get<NavAgentComponent>(e).RuntimeCrowdAgent = kInvalidNavCrowdAgent;
    }

    bool Scene::LoadSavedNavMesh()
    {
        if (!Project::GetActive())
            return false;
        const std::filesystem::path assetDir = Project::GetActiveAssetDirectory();
        for (auto e : m_Registry.view<NavBoundsComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            const auto& bounds = m_Registry.get<NavBoundsComponent>(e);
            if (bounds.BakedAssetPath.empty())
                continue;
            const std::filesystem::path path = assetDir / bounds.BakedAssetPath;
            auto loaded = std::make_shared<NavWorld>(bounds.SpaceMode, WorldUnits::PerMeter());
            if (SceneNavigation::LoadFromFile(*loaded, path) && loaded->IsBaked(0))
            {
                m_NavWorld = std::move(loaded);
                NOX_CORE_INFO("NavMesh: loaded '{}' ({} tiles)", bounds.BakedAssetPath, m_NavWorld->GetTileCount(0));
                return true;
            }
        }
        return false;
    }

    void Scene::SaveWorldCellNavMeshes() const
    {
        if (!m_NavWorld || !m_NavWorld->IsBaked(0) || !m_World.Settings.Enabled || m_World.CellDirectory.empty() || !Project::GetActive())
            return;

        const std::filesystem::path assetDir = Project::GetActiveAssetDirectory();
        uint32_t savedCells = 0;
        for (const auto& [cell, info] : m_World.Cells)
        {
            const std::vector<uint8_t> bytes = m_NavWorld->ExportTilesInBounds(0, info.BoundsMin, info.BoundsMax);
            if (bytes.empty())
                continue;
            std::filesystem::path navPath = assetDir / m_World.CellFile(cell);
            navPath.replace_extension(".nnav");
            std::error_code ec;
            if (navPath.has_parent_path())
                std::filesystem::create_directories(navPath.parent_path(), ec);
            std::ofstream out(navPath, std::ios::binary | std::ios::trunc);
            if (out)
            {
                out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                ++savedCells;
            }
        }
        if (savedCells > 0)
            NOX_CORE_INFO("NavMesh: exported per-cell .nnav tiles for {} World Partition cells", savedCells);
    }

    bool Scene::BakeNavMesh(bool async, bool saveAsset)
    {
        if (!m_SplineGeometry || IsNavMeshBakeInFlight())
            return false;

        UpdateWorldTransformsNow();

        NavBoundsComponent bounds{};
        glm::dmat4 boundsWorld(1.0);
        bool foundBounds = false;
        for (auto e : m_Registry.view<NavBoundsComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            bounds = m_Registry.get<NavBoundsComponent>(e);
            boundsWorld = m_Registry.get<WorldTransformComponent>(e).WorldMatrix;
            foundBounds = true;
            break;
        }
        if (!foundBounds)
        {
            NOX_CORE_WARN("NavMesh: no active NavBoundsComponent in scene; using default 50m x 50m 3D bounds around origin");
        }

        const NavAgentProfile profile = SceneNavigation::ProfileFromBounds(bounds);
        const float upm = WorldUnits::PerMeter();
        const glm::dvec3 origin = glm::dvec3(boundsWorld[3]);
        std::filesystem::path savePath;
        if (saveAsset && !bounds.BakedAssetPath.empty() && Project::GetActive())
            savePath = Project::GetActiveAssetDirectory() / bounds.BakedAssetPath;

        if (bounds.SpaceMode == NavSpaceMode::Mode3D)
        {
            NavInputGeometry3D geo;
            SceneNavigation::CollectGeometry3D(*this, bounds, boundsWorld, geo);

            auto runBake3D = [profile, upm, origin, geo = std::move(geo), saveAsset, savePath]() -> Scene::SplineGeometryState::CompletedNavBake
            {
                Scene::SplineGeometryState::CompletedNavBake res;
                res.World = std::make_shared<NavWorld>(NavSpaceMode::Mode3D, upm);
                res.World->SetOrigin(origin);
                res.World->SetProfile(0, profile);
                res.Success = res.World->Bake3D(0, geo);
                res.SaveAsset = saveAsset;
                res.SavePath = savePath;
                return res;
            };

            if (async && NoxTasks::JobSystem::IsInitialized())
            {
                m_SplineGeometry->PendingNavBake = NoxTasks::JobSystem::Get().Async(
                    "NavMesh Bake 3D",
                    NoxTasks::JobPriority::Normal,
                    [fn = std::move(runBake3D)](const NoxTasks::CancellationToken&) { return fn(); });
                return true;
            }
            auto completed = runBake3D();
            if (completed.Success)
            {
                m_NavWorld = std::move(completed.World);
                for (auto e : m_Registry.view<NavObstacleComponent>())
                    m_Registry.get<NavObstacleComponent>(e).ResetRuntimeState();
                for (auto e : m_Registry.view<NavAgentComponent>())
                    m_Registry.get<NavAgentComponent>(e).RuntimeCrowdAgent = kInvalidNavCrowdAgent;
                if (completed.SaveAsset && !completed.SavePath.empty())
                    SceneNavigation::SaveToFile(*m_NavWorld, completed.SavePath);
                NOX_CORE_INFO("NavMesh: baked 3D navmesh ({} tiles)", m_NavWorld->GetTileCount(0));
            }
            return completed.Success;
        }
        else
        {
            NavInputGeometry2D geo;
            SceneNavigation::CollectGeometry2D(*this, bounds, boundsWorld, geo);
            const NavSpaceMode mode = bounds.SpaceMode;

            auto runBake2D = [mode, profile, upm, origin, geo = std::move(geo), saveAsset, savePath]() -> Scene::SplineGeometryState::CompletedNavBake
            {
                Scene::SplineGeometryState::CompletedNavBake res;
                res.World = std::make_shared<NavWorld>(mode, upm);
                res.World->SetOrigin(origin);
                res.World->SetProfile(0, profile);
                res.Success = res.World->Bake2D(0, geo);
                res.SaveAsset = saveAsset;
                res.SavePath = savePath;
                return res;
            };

            if (async && NoxTasks::JobSystem::IsInitialized())
            {
                m_SplineGeometry->PendingNavBake = NoxTasks::JobSystem::Get().Async(
                    "NavMesh Bake 2D",
                    NoxTasks::JobPriority::Normal,
                    [fn = std::move(runBake2D)](const NoxTasks::CancellationToken&) { return fn(); });
                return true;
            }
            auto completed = runBake2D();
            if (completed.Success)
            {
                m_NavWorld = std::move(completed.World);
                for (auto e : m_Registry.view<NavAgentComponent>())
                    m_Registry.get<NavAgentComponent>(e).RuntimeCrowdAgent = kInvalidNavCrowdAgent;
                if (completed.SaveAsset && !completed.SavePath.empty())
                    SceneNavigation::SaveToFile(*m_NavWorld, completed.SavePath);
                NOX_CORE_INFO("NavMesh: baked 2D navmesh ({} tiles)", m_NavWorld->GetTileCount(0));
            }
            return completed.Success;
        }
    }

    void Scene::PollAsyncNavMeshBake()
    {
        if (!m_SplineGeometry)
            return;

        if (m_SplineGeometry->PendingNavBake.IsValid() && m_SplineGeometry->PendingNavBake.IsReady())
        {
            auto completed = m_SplineGeometry->PendingNavBake.Get();
            m_SplineGeometry->PendingNavBake = {};
            if (completed.Success && completed.World)
            {
                m_NavWorld = std::move(completed.World);
                for (auto e : m_Registry.view<NavObstacleComponent>())
                    m_Registry.get<NavObstacleComponent>(e).ResetRuntimeState();
                for (auto e : m_Registry.view<NavAgentComponent>())
                    m_Registry.get<NavAgentComponent>(e).RuntimeCrowdAgent = kInvalidNavCrowdAgent;
                if (completed.SaveAsset && !completed.SavePath.empty())
                    SceneNavigation::SaveToFile(*m_NavWorld, completed.SavePath);
                if (completed.SaveAsset)
                    SaveWorldCellNavMeshes();
                NOX_CORE_INFO("NavMesh: async bake finished ({} tiles)", m_NavWorld->GetTileCount(0));
            }
        }

        if (m_NavDirtyFromVoxelEdit && !IsNavMeshBakeInFlight())
        {
            m_NavDirtyFromVoxelEdit = false;
            BakeNavMesh(true, false);
        }
    }

    void Scene::UpdateNavigation()
    {
        if (!m_NavWorld || !m_NavWorld->IsBaked(0) || !m_FrameInput.StepAnimation)
            return;

        const float dt = m_FrameInput.Timestep;
        if (dt <= 0.0f)
            return;

        const NavSpaceMode spaceMode = m_NavWorld->GetSpaceMode();

        // 1. Sync Tier-1 dynamic obstacles (Unity/UE/Godot two-layer model:
        //    stationary obstacles carve DetourTileCache; moving/uncarved obstacles drive local RVO avoidance).
        bool obstaclesChanged = false;
        std::vector<NavDynamicObstacle> dynamicAvoidanceObstacles;
        auto obsView = m_Registry.view<NavObstacleComponent, TransformComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entityHandle : obsView)
        {
            auto [ob, tc] = obsView.get<NavObstacleComponent, TransformComponent>(entityHandle);
            glm::dvec3 pos = tc.Translation;
            const float yaw = (spaceMode == NavSpaceMode::PlaneXY) ? tc.Rotation.z : tc.Rotation.y;
            if (const auto* wtc = m_Registry.try_get<WorldTransformComponent>(entityHandle))
                pos = glm::dvec3(wtc->WorldMatrix[3]);

            auto uncarveObstacle = [&]()
            {
                if (ob.WasCarved && ob.RuntimeId != 0)
                {
                    m_NavWorld->RemoveObstacle(0, ob.RuntimeId);
                    ob.RuntimeId = 0;
                    ob.WasCarved = false;
                    obstaclesChanged = true;
                }
            };

            auto carveObstacle = [&]()
            {
                if (ob.WasCarved && ob.RuntimeId != 0)
                    m_NavWorld->RemoveObstacle(0, ob.RuntimeId);

                if (ob.Shape == NavObstacleComponent::ShapeKind::Cylinder)
                    ob.RuntimeId = m_NavWorld->AddCylinderObstacle(0, pos, ob.Radius * std::max(tc.Scale.x, tc.Scale.z), ob.Height * tc.Scale.y);
                else
                    ob.RuntimeId = m_NavWorld->AddBoxObstacle(0, pos, glm::dvec3(ob.HalfExtents) * glm::dvec3(tc.Scale), yaw);

                ob.LastCarvedPosition = pos;
                ob.LastCarvedYaw = yaw;
                ob.TimeSinceLastCarve = 0.0f;
                ob.WasCarved = (ob.RuntimeId != 0);
                obstaclesChanged = true;
            };

            if (!ob.Enabled)
            {
                uncarveObstacle();
                ob.HasLastFrame = false;
                ob.RuntimeVelocity = glm::vec3(0.0f);
                continue;
            }

            const float moveThreshold = WorldUnits::FromMeters(std::max(ob.MoveThresholdMeters, 0.05f));
            if (!ob.HasLastFrame)
            {
                ob.LastFramePosition = pos;
                ob.LastFrameYaw = yaw;
                ob.AnchorPosition = pos;
                ob.AnchorYaw = yaw;
                ob.RuntimeVelocity = glm::vec3(0.0f);
                // Initially placed obstacles start stationary so static doors/crates carve on frame 0.
                ob.StationaryTimer = std::max(ob.TimeToStationary, 0.0f);
                ob.TimeSinceLastCarve = std::max(ob.RecarveIntervalSeconds, 0.0f);
                ob.HasLastFrame = true;
            }
            else
            {
                const glm::vec3 instVel = glm::vec3((pos - ob.LastFramePosition) / static_cast<double>(dt));
                ob.RuntimeVelocity = glm::mix(ob.RuntimeVelocity, instVel, std::min(1.0f, dt * 15.0f));
                ob.LastFramePosition = pos;
                ob.LastFrameYaw = yaw;

                const bool movedFromAnchor =
                    glm::length(pos - ob.AnchorPosition) >= static_cast<double>(moveThreshold) ||
                    std::abs(yaw - ob.AnchorYaw) >= 0.08f;
                if (movedFromAnchor)
                {
                    ob.AnchorPosition = pos;
                    ob.AnchorYaw = yaw;
                    ob.StationaryTimer = 0.0f;
                }
                else
                {
                    ob.StationaryTimer += dt;
                }
            }

            ob.TimeSinceLastCarve += dt;

            if (!ob.Carve)
            {
                uncarveObstacle();
            }
            else if (ob.CarveOnlyStationary)
            {
                const bool isStationary = (ob.StationaryTimer >= std::max(ob.TimeToStationary, 0.0f));
                if (!isStationary)
                {
                    uncarveObstacle();
                }
                else
                {
                    const bool driftedFromCarve =
                        glm::length(pos - ob.LastCarvedPosition) >= static_cast<double>(moveThreshold) ||
                        std::abs(yaw - ob.LastCarvedYaw) >= 0.08f;
                    if (!ob.WasCarved || driftedFromCarve)
                        carveObstacle();
                }
            }
            else
            {
                const bool movedEnough =
                    glm::length(pos - ob.LastCarvedPosition) >= static_cast<double>(moveThreshold) ||
                    std::abs(yaw - ob.LastCarvedYaw) >= 0.08f;
                const bool shouldCarve = !ob.WasCarved || (movedEnough && ob.TimeSinceLastCarve >= std::max(ob.RecarveIntervalSeconds, 0.0f));
                if (shouldCarve)
                    carveObstacle();
            }

            // While uncarved (moving or Carve == false), feed into DetourCrowd local RVO avoidance + smooth slide.
            if (ob.AvoidanceEnabled && !ob.WasCarved)
            {
                NavDynamicObstacle dyn;
                dyn.IsCylinder = (ob.Shape == NavObstacleComponent::ShapeKind::Cylinder);
                dyn.Center = pos;
                dyn.HalfExtentsWorld = glm::dvec3(ob.HalfExtents) * glm::dvec3(tc.Scale);
                dyn.YawRadians = yaw;
                dyn.RadiusWorld = ob.Radius * std::max(tc.Scale.x, tc.Scale.z);
                dyn.HeightWorld = ob.Height * tc.Scale.y;
                dyn.VelocityWorld = ob.RuntimeVelocity;
                dynamicAvoidanceObstacles.push_back(dyn);
            }
        }
        if (obstaclesChanged)
            m_NavWorld->UpdateObstacles(0, 64);

        // 2. Sync DetourCrowd agents
        auto agentView = m_Registry.view<NavAgentComponent, TransformComponent>(entt::exclude<InactiveInHierarchyComponent>);
        bool anyActiveAgents = false;
        for (auto entityHandle : agentView)
        {
            if (IsNetProxy(entityHandle))
                continue;
            auto [ag, tc] = agentView.get<NavAgentComponent, TransformComponent>(entityHandle);
            if (!ag.Enabled)
            {
                if (ag.RuntimeCrowdAgent != kInvalidNavCrowdAgent)
                {
                    m_NavWorld->RemoveCrowdAgent(ag.ProfileIndex, ag.RuntimeCrowdAgent);
                    ag.RuntimeCrowdAgent = kInvalidNavCrowdAgent;
                }
                continue;
            }

            NavCrowdAgentParams params;
            params.RadiusWorld = WorldUnits::FromMeters(ag.RadiusMeters);
            params.HeightWorld = WorldUnits::FromMeters(ag.HeightMeters);
            params.MaxSpeedWorld = ag.Speed;
            params.MaxAccelerationWorld = ag.Acceleration;
            params.SeparationWeight = ag.SeparationWeight;
            params.ObstacleAvoidance = ag.ObstacleAvoidance;

            if (ag.RuntimeCrowdAgent == kInvalidNavCrowdAgent)
            {
                ag.RuntimeCrowdAgent = m_NavWorld->AddCrowdAgent(ag.ProfileIndex, tc.Translation, params);
                ag.DestinationDirty = ag.HasDestination;
            }
            else
            {
                m_NavWorld->UpdateCrowdAgentParams(ag.ProfileIndex, ag.RuntimeCrowdAgent, params);
            }

            if (ag.RuntimeCrowdAgent != kInvalidNavCrowdAgent)
            {
                anyActiveAgents = true;
                // If dynamic tile carving invalidated this agent's corridor, smoothly re-issue its target so it doesn't stall.
                if (obstaclesChanged && ag.HasDestination && !ag.DestinationDirty)
                {
                    const NavCrowdAgentState pre = m_NavWorld->GetCrowdAgentState(ag.ProfileIndex, ag.RuntimeCrowdAgent);
                    if (pre.Valid && !pre.HasTarget)
                        ag.DestinationDirty = true;
                }
                if (ag.DestinationDirty)
                {
                    if (ag.HasDestination)
                    {
                        m_NavWorld->SetCrowdAgentTarget(ag.ProfileIndex, ag.RuntimeCrowdAgent, ag.Destination);
                        ag.Arrived = false;
                    }
                    else
                    {
                        m_NavWorld->StopCrowdAgent(ag.ProfileIndex, ag.RuntimeCrowdAgent);
                    }
                    ag.DestinationDirty = false;
                }
            }
        }

        if (!anyActiveAgents)
            return;

        // Step DetourCrowd simulation for active profiles
        const uint32_t profCount = m_NavWorld->GetProfileCount();
        for (uint32_t p = 0; p < profCount; ++p)
        {
            m_NavWorld->SetDynamicAvoidanceObstacles(p, dynamicAvoidanceObstacles);
            m_NavWorld->UpdateCrowd(p, dt);
        }

        for (auto entityHandle : agentView)
        {
            if (IsNetProxy(entityHandle))
                continue;
            auto [ag, tc] = agentView.get<NavAgentComponent, TransformComponent>(entityHandle);
            if (!ag.Enabled || ag.RuntimeCrowdAgent == kInvalidNavCrowdAgent)
                continue;

            const NavCrowdAgentState st = m_NavWorld->GetCrowdAgentState(ag.ProfileIndex, ag.RuntimeCrowdAgent);
            if (!st.Valid)
                continue;

            ag.DesiredVelocity = st.Velocity;
            if (ag.HasDestination)
            {
                const glm::dvec3 diff = ag.Destination - st.Position;
                const double dist = (spaceMode == NavSpaceMode::PlaneXY)
                    ? glm::length(glm::dvec2(diff.x, diff.y))
                    : glm::length(glm::dvec2(diff.x, diff.z));
                ag.RemainingDistance = static_cast<float>(dist);
                if (dist <= static_cast<double>(ag.StoppingDistance))
                {
                    ag.Arrived = true;
                    ag.HasDestination = false;
                    ag.DesiredVelocity = glm::vec3(0.0f);
                    m_NavWorld->StopCrowdAgent(ag.ProfileIndex, ag.RuntimeCrowdAgent);
                }
            }
            else
            {
                ag.RemainingDistance = 0.0f;
            }

            // Drive CharacterController3D, RigidBody2D, or TransformComponent directly.
            if (auto* cc = m_Registry.try_get<CharacterController3DComponent>(entityHandle))
            {
                cc->MoveVelocity = ag.DesiredVelocity;
            }
            else if (auto* rb2d = m_Registry.try_get<RigidBody2DComponent>(entityHandle);
                     rb2d && rb2d->Type == RigidBody2DComponent::BodyType::Dynamic && b2Body_IsValid(rb2d->RuntimeBody))
            {
                b2Body_SetLinearVelocity(rb2d->RuntimeBody, b2Vec2{ ag.DesiredVelocity.x, ag.DesiredVelocity.y });
            }
            else
            {
                tc.Translation = st.Position;
                if (ag.AutoRotate)
                {
                    if (spaceMode == NavSpaceMode::PlaneXY)
                    {
                        const float speed2d = glm::length(glm::vec2(st.Velocity.x, st.Velocity.y));
                        if (speed2d > 1e-2f)
                            tc.Rotation.z = std::atan2(st.Velocity.y, st.Velocity.x);
                    }
                    else
                    {
                        const float speedXZ = glm::length(glm::vec2(st.Velocity.x, st.Velocity.z));
                        if (speedXZ > 1e-2f)
                            tc.Rotation.y = std::atan2(st.Velocity.x, st.Velocity.z);
                    }
                }
                if (auto* dirty = m_Registry.try_get<DirtyTransformComponent>(entityHandle))
                    dirty->isDirty = true;
            }
        }
    }

    void Scene::SyncSplineGeometry(bool synchronous)
    {
        if (!m_SplineGeometry)
            return;

        auto resolveSplineEntity = [&](entt::entity entityHandle, UUID explicitTarget) -> entt::entity
        {
            if (explicitTarget != 0)
            {
                auto it = m_EntityMap.find(explicitTarget);
                if (it != m_EntityMap.end() && m_Registry.valid(it->second) && m_Registry.all_of<SplineComponent>(it->second))
                    return it->second;
                return entt::null;
            }
            if (m_Registry.all_of<SplineComponent>(entityHandle))
                return entityHandle;
            if (auto* rel = m_Registry.try_get<RelationshipComponent>(entityHandle); rel && rel->Parent != 0)
            {
                auto it = m_EntityMap.find(rel->Parent);
                if (it != m_EntityMap.end() && m_Registry.valid(it->second) && m_Registry.all_of<SplineComponent>(it->second))
                    return it->second;
            }
            return entt::null;
        };

        auto applyCompletedMesh = [&](Scene::SplineGeometryState::CompletedMesh& completed)
        {
            Entity ent = GetEntityByUUID(completed.EntityId);
            if (!ent || !ent.HasComponent<SplineMeshComponent>())
                return;

            auto& sm = ent.GetComponent<SplineMeshComponent>();
            sm.BuildInFlight = false;

            if (!m_renderer)
                return;

            if (sm.RuntimeMesh == 0 || !DynamicMeshes::Exists(sm.RuntimeMesh))
                sm.RuntimeMesh = DynamicMeshes::Create();
            if (sm.RuntimeMesh == 0)
                return;

            if (completed.Sections.empty())
            {
                DynamicMeshes::Clear(sm.RuntimeMesh);
            }
            else
            {
                DynamicMeshes::SetSections(sm.RuntimeMesh, completed.Sections);
                if (completed.MaterialOverride != 0)
                    DynamicMeshes::SetMaterial(sm.RuntimeMesh, completed.MaterialOverride);
            }

            sm.LastBuildSignature = completed.Signature;
            sm.Dirty = false;

            const bool newMeshComponent = !ent.HasComponent<MeshComponent>();
            auto& meshComp = newMeshComponent ? ent.AddComponent<MeshComponent>() : ent.GetComponent<MeshComponent>();
            if (newMeshComponent)
                meshComp.SubmeshCount = UINT32_MAX; // every material of the source mesh
            if (meshComp.Mesh != sm.RuntimeMesh)
            {
                meshComp.Mesh = sm.RuntimeMesh;
                OnMeshEntityChanged(m_Registry, static_cast<entt::entity>(ent));
            }

            if (sm.GenerateCollision)
            {
                auto& col = ent.HasComponent<MeshCollider3DComponent>() ? ent.GetComponent<MeshCollider3DComponent>() : ent.AddComponent<MeshCollider3DComponent>();
                col.Mesh = sm.RuntimeMesh;
                col.Convex = false;
                if (!ent.HasComponent<RigidBody3DComponent>())
                {
                    auto& rb = ent.AddComponent<RigidBody3DComponent>();
                    rb.Type = RigidBody3DComponent::BodyType::Static;
                }
                OnPhysics3DComponentChanged(m_Registry, static_cast<entt::entity>(ent));
            }
        };

        // 1. Drain completed async spline mesh jobs.
        auto& jobs = m_SplineGeometry->PendingMeshJobs;
        for (size_t i = 0; i < jobs.size(); )
        {
            if (synchronous || jobs[i].IsReady())
            {
                auto completed = jobs[i].Get();
                jobs.erase(jobs.begin() + static_cast<ptrdiff_t>(i));
                applyCompletedMesh(completed);
            }
            else
            {
                ++i;
            }
        }

        // 2. Kick off builds for dirty or changed SplineMeshComponent entities.
        if (m_renderer && Project::GetActive())
        {
            const std::filesystem::path assetDir = Project::GetActiveAssetDirectory();
            for (auto entityHandle : m_Registry.view<SplineMeshComponent>(entt::exclude<InactiveInHierarchyComponent>))
            {
                auto& sm = m_Registry.get<SplineMeshComponent>(entityHandle);
                if (sm.BuildInFlight)
                    continue;
                const bool runtimeMissing = (sm.RuntimeMesh == 0 || !DynamicMeshes::Exists(sm.RuntimeMesh));
                if (!sm.AutoRebuild && !sm.Dirty && !runtimeMissing)
                    continue;

                const entt::entity splineHandle = resolveSplineEntity(entityHandle, sm.SplineEntity);
                if (splineHandle == entt::null)
                    continue;

                auto& splineComp = m_Registry.get<SplineComponent>(splineHandle);
                splineComp.SyncCurveSettings();
                const uint64_t sig = HashSplineMeshSignature(splineComp.Curve, sm);
                if (!sm.Dirty && !runtimeMissing && sig == sm.LastBuildSignature)
                    continue;

                const UUID entityId = m_Registry.get<IDComponent>(entityHandle).ID;
                SplineCurve curveCopy = splineComp.Curve;
                SplineMeshComponent snapshot = sm;
                AssetMetadata sourceMeta{};
                bool hasSourceMeta = false;
                if (sm.Profile == SplineProfileKind::SourceMesh && sm.SourceMesh != 0)
                {
                    const AssetType t = AssetManager::GetAssetType(sm.SourceMesh);
                    if (t == AssetType::StaticMesh || t == AssetType::Mesh)
                    {
                        sourceMeta = AssetManager::GetMetadata(sm.SourceMesh);
                        hasSourceMeta = !sourceMeta.FilePath.empty();
                    }
                }

                sm.BuildInFlight = true;
                if (!synchronous && NoxTasks::JobSystem::IsInitialized())
                {
                    jobs.push_back(NoxTasks::JobSystem::Get().Async(
                        "SplineMesh Build",
                        NoxTasks::JobPriority::Normal,
                        [entityId, sig, curveCopy = std::move(curveCopy), snapshot, assetDir, sourceMeta, hasSourceMeta](const NoxTasks::CancellationToken& cancel) -> Scene::SplineGeometryState::CompletedMesh
                        {
                            Scene::SplineGeometryState::CompletedMesh res;
                            res.EntityId = entityId;
                            res.Signature = sig;
                            res.MaterialOverride = snapshot.Material;
                            if (!cancel.IsCancelled())
                                res.Sections = BuildSplineMeshSectionsWorker(curveCopy, snapshot, assetDir, sourceMeta, hasSourceMeta);
                            return res;
                        }));
                }
                else
                {
                    Scene::SplineGeometryState::CompletedMesh res;
                    res.EntityId = entityId;
                    res.Signature = sig;
                    res.MaterialOverride = snapshot.Material;
                    res.Sections = BuildSplineMeshSectionsWorker(curveCopy, snapshot, assetDir, sourceMeta, hasSourceMeta);
                    applyCompletedMesh(res);
                }
            }
        }

        // 3. Sync SplineInstancerComponent transient children.
        for (auto entityHandle : m_Registry.view<SplineInstancerComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            auto& si = m_Registry.get<SplineInstancerComponent>(entityHandle);
            if (!si.AutoRebuild && !si.Dirty)
                continue;

            const entt::entity splineHandle = resolveSplineEntity(entityHandle, si.SplineEntity);
            if (splineHandle == entt::null || si.Mesh == 0)
            {
                if (!si.SpawnedEntities.empty())
                {
                    std::vector<UUID> old = std::move(si.SpawnedEntities);
                    si.SpawnedEntities.clear();
                    for (UUID id : old)
                        if (Entity child = GetEntityByUUID(id))
                            DestroyEntity(child);
                }
                si.Dirty = false;
                continue;
            }

            auto& splineComp = m_Registry.get<SplineComponent>(splineHandle);
            splineComp.SyncCurveSettings();
            const uint64_t sig = HashSplineInstancerSignature(splineComp.Curve, si);
            if (!si.Dirty && sig == si.LastBuildSignature)
                continue;

            SplineInstanceParams instParams;
            instParams.Spacing = si.Spacing;
            instParams.Count = si.Count;
            instParams.StartOffset = si.StartOffset;
            instParams.EndOffset = si.EndOffset;
            instParams.LocalOffset = si.LocalOffset;
            instParams.LocalRotationDegrees = si.LocalRotationDegrees;
            instParams.InstanceScale = si.InstanceScale;
            instParams.AlignToSpline = si.AlignToSpline;

            const std::vector<SplineInstanceTransform> transforms = SplineMeshBuilder::EvaluateInstances(splineComp.Curve, instParams);

            // Prune any dead handles from SpawnedEntities first.
            std::erase_if(si.SpawnedEntities, [&](UUID id) { return !static_cast<bool>(GetEntityByUUID(id)); });

            Entity ownerEntity(entityHandle, this);
            const UUID ownerId = ownerEntity.GetUUID();
            Entity parentForInstances(splineHandle, this);

            // Destroy excess children if count shrank.
            while (si.SpawnedEntities.size() > transforms.size())
            {
                const UUID deadId = si.SpawnedEntities.back();
                si.SpawnedEntities.pop_back();
                if (Entity child = GetEntityByUUID(deadId))
                    DestroyEntity(child);
            }

            // Create missing children if count grew.
            while (si.SpawnedEntities.size() < transforms.size())
            {
                const uint32_t idx = static_cast<uint32_t>(si.SpawnedEntities.size());
                Entity child = CreateEntity("SplineInstance_" + std::to_string(idx));
                auto& marker = child.AddComponent<TransientSplineInstanceComponent>();
                marker.OwnerInstancer = ownerId;
                marker.InstanceIndex = idx;
                auto& childMesh = child.AddComponent<MeshComponent>();
                childMesh.Mesh = si.Mesh;
                childMesh.SubmeshCount = UINT32_MAX; // every material of the mesh
                child.SetParent(parentForInstances);
                si.SpawnedEntities.push_back(child.GetUUID());
            }

            // The material override covers every submesh; their number is known once the mesh is loaded (tried again until then).
            size_t overrideSlots = 1;
            bool waitForMesh = false;
            if (si.Material != 0 && m_renderer)
            {
                if (const StaticMesh* staticMesh = AssetManager::FindLoadedAsset<StaticMesh>(si.Mesh))
                    overrideSlots = std::max<size_t>(1, staticMesh->GetSubMeshCount());
                else if (const Mesh* mesh = AssetManager::FindLoadedAsset<Mesh>(si.Mesh))
                    overrideSlots = std::max<size_t>(1, mesh->GetSubMeshCount());
                else
                    waitForMesh = !transforms.empty() && AssetManager::IsAssetHandleValid(si.Mesh);
            }

            // Update transforms, meshes, and material overrides in place.
            for (size_t i = 0; i < transforms.size(); ++i)
            {
                Entity child = GetEntityByUUID(si.SpawnedEntities[i]);
                if (!child)
                    continue;
                auto& tc = child.GetComponent<TransformComponent>();
                tc.Translation = transforms[i].Position;
                tc.Rotation = transforms[i].RotationEulerRadians;
                tc.Scale = transforms[i].Scale;
                if (auto* dirty = m_Registry.try_get<DirtyTransformComponent>(static_cast<entt::entity>(child)))
                    dirty->isDirty = true;

                auto& mc = child.GetComponent<MeshComponent>();
                if (mc.Mesh != si.Mesh)
                {
                    mc.Mesh = si.Mesh;
                    OnMeshEntityChanged(m_Registry, static_cast<entt::entity>(child));
                }

                if (si.Material != 0)
                {
                    auto& mat = child.HasComponent<MaterialComponent>() ? child.GetComponent<MaterialComponent>() : child.AddComponent<MaterialComponent>();
                    if (mat.MaterialAssets.size() != overrideSlots || mat.MaterialAssets[0] != si.Material)
                    {
                        mat.MaterialAssets.assign(overrideSlots, si.Material);
                        OnMeshEntityChanged(m_Registry, static_cast<entt::entity>(child));
                    }
                }
                else if (child.HasComponent<MaterialComponent>())
                {
                    child.RemoveComponent<MaterialComponent>();
                    OnMeshEntityChanged(m_Registry, static_cast<entt::entity>(child));
                }
            }

            si.LastBuildSignature = sig;
            si.Dirty = waitForMesh;
        }
    }

    void Scene::UpdateSplines()
    {
        StepSplines(m_FrameInput.StepAnimation ? m_FrameInput.Timestep : 0.0f);
    }

    void Scene::StepSplines(float dt)
    {
        for (auto entity : m_Registry.view<SplineComponent>())
            m_Registry.get<SplineComponent>(entity).SyncCurveSettings();
        for (auto entity : m_Registry.view<SplineGraphComponent>())
            m_Registry.get<SplineGraphComponent>(entity).SyncGraphSettings();

        if (dt <= 0.0f)
            return;

        auto followers = m_Registry.view<SplineFollowerComponent, TransformComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entityHandle : followers)
        {
            if (IsNetProxy(entityHandle))
                continue;
            auto [follower, transform] = followers.get<SplineFollowerComponent, TransformComponent>(entityHandle);
            if (!follower.Playing)
                continue;

            // Resolve target SplineComponent: explicit SplineEntity, else parent entity, else self.
            entt::entity splineHandle = entt::null;
            if (follower.SplineEntity != 0)
            {
                auto it = m_EntityMap.find(follower.SplineEntity);
                if (it != m_EntityMap.end())
                    splineHandle = it->second;
            }
            else if (auto* rel = m_Registry.try_get<RelationshipComponent>(entityHandle); rel && rel->Parent != 0)
            {
                auto it = m_EntityMap.find(rel->Parent);
                if (it != m_EntityMap.end() && m_Registry.all_of<SplineComponent>(it->second))
                    splineHandle = it->second;
            }
            if (splineHandle == entt::null && m_Registry.all_of<SplineComponent>(entityHandle))
                splineHandle = entityHandle;

            if (splineHandle == entt::null || !m_Registry.all_of<SplineComponent>(splineHandle))
                continue;

            const SplineComponent& splineComp = m_Registry.get<SplineComponent>(splineHandle);
            const double totalLen = splineComp.Curve.GetTotalLength();
            if (!splineComp.Curve.IsValid() || totalLen <= 1e-6)
                continue;

            const double delta = static_cast<double>(follower.Speed) * static_cast<double>(dt) * (follower.Reverse ? -1.0 : 1.0);
            follower.Distance += delta;

            switch (follower.Mode)
            {
            case SplineFollowerComponent::LoopMode::Once:
                if (follower.Distance >= totalLen)
                {
                    follower.Distance = totalLen;
                    follower.Playing = false;
                }
                else if (follower.Distance <= 0.0)
                {
                    follower.Distance = 0.0;
                    follower.Playing = false;
                }
                break;

            case SplineFollowerComponent::LoopMode::Loop:
                follower.Distance = std::fmod(follower.Distance, totalLen);
                if (follower.Distance < 0.0)
                    follower.Distance += totalLen;
                break;

            case SplineFollowerComponent::LoopMode::PingPong:
                if (follower.Distance >= totalLen)
                {
                    follower.Distance = totalLen - (follower.Distance - totalLen);
                    follower.Reverse = true;
                }
                else if (follower.Distance <= 0.0)
                {
                    follower.Distance = -follower.Distance;
                    follower.Reverse = false;
                }
                follower.Distance = std::clamp(follower.Distance, 0.0, totalLen);
                break;
            }

            const SplineFrame localFrame = splineComp.Curve.EvaluateFrame(follower.Distance);
            const bool isChildOfSpline = [&]()
            {
                const auto* rel = m_Registry.try_get<RelationshipComponent>(entityHandle);
                const auto* splineId = m_Registry.try_get<IDComponent>(splineHandle);
                return rel && splineId && rel->Parent == splineId->ID;
            }();

            glm::dvec3 targetPos = localFrame.Position;
            glm::vec3 forward = follower.Reverse ? -localFrame.Forward : localFrame.Forward;
            glm::vec3 up = localFrame.Up;

            if (!isChildOfSpline)
            {
                const glm::dmat4 splineWorld = m_Registry.all_of<WorldTransformComponent>(splineHandle)
                    ? m_Registry.get<WorldTransformComponent>(splineHandle).WorldMatrix
                    : m_Registry.get<TransformComponent>(splineHandle).GetTransform();
                targetPos = glm::dvec3(splineWorld * glm::dvec4(localFrame.Position, 1.0));
                const glm::mat3 basis = Math::Basis(splineWorld);
                const glm::vec3 wFwd = basis * forward;
                const glm::vec3 wUp = basis * up;
                if (glm::length(wFwd) > 1e-6f) forward = glm::normalize(wFwd);
                if (glm::length(wUp) > 1e-6f) up = glm::normalize(wUp);

                // If follower has another parent, convert world position into parent-local space.
                if (const auto* rel = m_Registry.try_get<RelationshipComponent>(entityHandle); rel && rel->Parent != 0)
                {
                    auto pit = m_EntityMap.find(rel->Parent);
                    if (pit != m_EntityMap.end() && m_Registry.all_of<WorldTransformComponent>(pit->second))
                    {
                        const glm::dmat4 invParent = glm::inverse(m_Registry.get<WorldTransformComponent>(pit->second).WorldMatrix);
                        targetPos = glm::dvec3(invParent * glm::dvec4(targetPos, 1.0));
                    }
                }
            }

            transform.Translation = targetPos;
            if (follower.AlignRotation && glm::length(forward) > 1e-6f)
            {
                if (splineComp.Dimension == SplineDimension::PlaneXY)
                {
                    transform.Rotation = { 0.0f, 0.0f, std::atan2(forward.y, forward.x) };
                }
                else
                {
                    glm::vec3 right = glm::cross(forward, up);
                    if (glm::length(right) <= 1e-6f)
                        right = glm::vec3(1.0f, 0.0f, 0.0f);
                    else
                        right = glm::normalize(right);
                    const glm::vec3 orthoUp = glm::normalize(glm::cross(right, forward));
                    // Right-handed rotation matrix (det = +1) with local +Z facing forward and +Y up.
                    const glm::mat3 rotMat(-right, orthoUp, forward);
                    transform.Rotation = glm::eulerAngles(glm::quat_cast(rotMat));
                }
            }
            if (auto* dirty = m_Registry.try_get<DirtyTransformComponent>(entityHandle))
                dirty->isDirty = true;
        }
    }

    void Scene::UpdateParticles()
    {
        const float dt = std::clamp(m_FrameInput.Timestep, 0.0f, 0.1f);
        const float unit = WorldUnits::PerMeter();

        // Update TrailRendererComponent (even when paused in Editor so dragging an entity paints live trails).
        auto trailView = m_Registry.view<TrailRendererComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : trailView)
        {
            auto [trail, world] = trailView.get<TrailRendererComponent, WorldTransformComponent>(entity);
            UpdateTrailNodes(trail.Simulation, trail, glm::dvec3(world.WorldMatrix[3]), dt, unit, trail.Emitting);
        }

        auto beamView = m_Registry.view<BeamRendererComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : beamView)
            beamView.get<BeamRendererComponent>(entity).Time += dt;

        auto volumeView = m_Registry.view<VolumeComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : volumeView)
        {
            auto& vol = volumeView.get<VolumeComponent>(entity);
            if (vol.Enabled && vol.Playing)
                vol.CurrentTime += dt * vol.PlaybackSpeed;
        }

        // Step V4: Update unified multi-layer VfxComponent (live preview even in Editor viewport).
        auto vfxView = m_Registry.view<VfxComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : vfxView)
        {
            auto [vfx, world] = vfxView.get<VfxComponent, WorldTransformComponent>(entity);
            if (vfx.Vfx == 0)
                continue;
            const VfxAsset* asset = AssetManager::FindLoadedAsset<VfxAsset>(vfx.Vfx);
            if (!asset)
                continue;

            const size_t layerCount = asset->Layers.size();
            if (vfx.Runtime.ParticleSims.size() != layerCount)
            {
                vfx.Runtime.ParticleSims.resize(layerCount);
                for (auto& sim : vfx.Runtime.ParticleSims)
                    sim.GpuNeedsReset = true;
            }
            if (vfx.Runtime.TrailSims.size() != layerCount)
                vfx.Runtime.TrailSims.resize(layerCount);
            if (vfx.Runtime.LayerTimes.size() != layerCount)
                vfx.Runtime.LayerTimes.assign(layerCount, 0.0f);

            if (vfx.Runtime.NeedsRestart)
            {
                vfx.Runtime.Time = 0.0f;
                for (auto& sim : vfx.Runtime.ParticleSims)
                {
                    sim = ParticleSimulation{};
                    sim.GpuNeedsReset = true;
                }
                for (auto& tsim : vfx.Runtime.TrailSims)
                    tsim = TrailSimulation{};
                std::fill(vfx.Runtime.LayerTimes.begin(), vfx.Runtime.LayerTimes.end(), 0.0f);
                vfx.Runtime.NeedsRestart = false;
            }

            const float scaledDt = vfx.Playing ? (dt * std::max(vfx.PlaybackSpeed, 0.0f)) : 0.0f;
            if (vfx.Playing)
            {
                vfx.Runtime.Time += scaledDt;
                if (asset->Duration > 0.0f && vfx.Runtime.Time >= asset->Duration)
                {
                    if (vfx.Looping && asset->Looping)
                    {
                        vfx.Runtime.Time = std::fmod(vfx.Runtime.Time, asset->Duration);
                    }
                    else
                    {
                        vfx.Runtime.Time = asset->Duration;
                        vfx.Playing = false;
                    }
                }
            }

            const float scale = std::max(vfx.Scale, 0.01f);
            for (size_t i = 0; i < layerCount; ++i)
            {
                const VfxLayer& layer = asset->Layers[i];
                const bool active = IsVfxLayerActive(layer, vfx.Runtime.Time);
                const glm::dmat4 layerWorld = ComposeVfxLayerWorld(world.WorldMatrix, layer, scale, unit);

                if (layer.Type == VfxLayerType::Particles)
                {
                    ParticleEmitterComponent tmp = layer.Particle;
                    tmp.Simulation = std::move(vfx.Runtime.ParticleSims[i]);
                    tmp.Emitting = vfx.Playing && active && layer.Particle.Emitting;
                    if (tmp.GpuSimulated)
                        ParticleSystem::StepGpuTimeline(tmp, scaledDt);
                    else
                        ParticleSystem::Simulate(tmp, layerWorld, scaledDt);
                    vfx.Runtime.ParticleSims[i] = std::move(tmp.Simulation);
                }
                else if (layer.Type == VfxLayerType::Trail)
                {
                    UpdateTrailNodes(vfx.Runtime.TrailSims[i], layer.Trail, glm::dvec3(layerWorld[3]),
                                     dt, unit, vfx.Playing && active && layer.Trail.Emitting);
                }
                else if (layer.Type == VfxLayerType::Beam || layer.Type == VfxLayerType::Volume)
                {
                    if (vfx.Playing && active)
                        vfx.Runtime.LayerTimes[i] += scaledDt * (layer.Type == VfxLayerType::Volume ? layer.Volume.PlaybackSpeed : 1.0f);
                }
            }
        }

        if (!m_FrameInput.StepAnimation)
            return;
        auto view = m_Registry.view<ParticleEmitterComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : view)
        {
            auto [emitter, world] = view.get<ParticleEmitterComponent, WorldTransformComponent>(entity);
            if (emitter.GpuSimulated)
                ParticleSystem::StepGpuTimeline(emitter, m_FrameInput.Timestep);
            else
                ParticleSystem::Simulate(emitter, world.WorldMatrix, m_FrameInput.Timestep);
        }
    }

    // The worlds built lately, with their collision (main thread): an undo, a redo or reopening a scene finds its world here instead of
    // building it again (seconds for a large region). Two: the one shown and the one before (the state an undo goes back to).
    namespace
    {
        std::vector<Scene::VoxelWorldCacheEntry>& VoxelWorldCache()
        {
            static std::vector<Scene::VoxelWorldCacheEntry> cache;
            return cache;
        }
    }

    const Scene::VoxelWorldCacheEntry* Scene::FindCachedVoxelWorld(const Voxel::VoxelSceneWorldDesc& desc)
    {
        for (const VoxelWorldCacheEntry& entry : VoxelWorldCache())
            if (entry.World && entry.World->IsReady() && entry.World->Desc() == desc)
                return &entry;
        return nullptr;
    }

    void Scene::RememberVoxelWorld(const std::shared_ptr<Voxel::VoxelSceneWorld>& world, const std::shared_ptr<Voxel::VoxelCollision>& collision)
    {
        std::vector<VoxelWorldCacheEntry>& cache = VoxelWorldCache();
        if (!cache.empty() && cache.front().World == world)
        {
            if (collision && collision->World() == world.get())
                cache.front().Collision = collision;
            return;
        }
        std::erase_if(cache, [&world](const VoxelWorldCacheEntry& entry) { return entry.World == world; });
        cache.insert(cache.begin(), VoxelWorldCacheEntry{ world, collision && collision->World() == world.get() ? collision : nullptr });
        if (cache.size() > 2)
            cache.resize(2);
    }

    // Counts the times a generator's model files changed on disk (a tree saved in MagicaVoxel): looked at once a second in the editor
    // while nothing runs -- a running game keeps the world it started with.
    uint64_t Scene::VoxelModelRevision(const Voxel::VoxelWorldGen& generator, const std::filesystem::path& folder)
    {
        const auto now = std::chrono::steady_clock::now();
        if (m_VoxelModelTimes != 0 && (m_IsRunning || now < m_VoxelModelsNextLook))
            return m_VoxelModelTimes;
        m_VoxelModelsNextLook = now + std::chrono::seconds(1);
        uint64_t times = 0xcbf29ce484222325ull;
        for (const std::string& file : generator.ModelFiles())
        {
            std::error_code error;
            const auto written = std::filesystem::last_write_time(folder / std::filesystem::path(std::u8string(file.begin(), file.end())), error);
            times = (times ^ (error ? 0ull : static_cast<uint64_t>(written.time_since_epoch().count()))) * 0x100000001b3ull;
        }
        return m_VoxelModelTimes = times | 1ull;
    }

    void Scene::UpdateVoxelWorld(bool wait)
    {
        NOX_PROFILE_SCOPE("Voxel World");
        std::erase_if(m_VoxelWorldsRetiring, [](const std::shared_ptr<Voxel::VoxelSceneWorld>& world) { return world->IsReady(); });

        const VoxelWorldComponent* component = nullptr;
        entt::entity owner = entt::null;
        auto view = m_Registry.view<VoxelWorldComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto handle : view)
        {
            const auto& candidate = view.get<VoxelWorldComponent>(handle);
            if (candidate.Enabled)
            {
                component = &candidate;
                owner = handle;
                break;
            }
        }
        if (!component)
        {
            // Opt-in: no world, nothing kept (the renderer frees its voxel buffers when no world is submitted).
            if (m_VoxelWorldBuilding && !m_VoxelWorldBuilding->IsReady())
                m_VoxelWorldsRetiring.push_back(std::move(m_VoxelWorldBuilding));
            m_VoxelWorldBuilding.reset();
            m_VoxelWorld.reset();
            m_VoxelWorldEditable = false;
            m_VoxelWorldEntity = -1;
            m_VoxelCollision.reset();
            UpdateVoxelCollision();
            return;
        }
        m_VoxelWorldEntity = static_cast<int32_t>(owner);

        Voxel::VoxelSceneWorldDesc desc;
        desc.VoxelSize = std::clamp(component->VoxelSize, 0.05f, 1.0f);
        desc.Seed = component->Seed;
        desc.Terrain = component->GenerateTerrain;
        if (desc.Terrain && component->Generator != 0 && AssetManager::IsAssetHandleValid(component->Generator))
        {
            if (const Ref<VoxelWorldGenAsset> generator = AssetManager::GetAsset<VoxelWorldGenAsset>(component->Generator))
            {
                desc.Generator = generator->Data;
                desc.AssetFolder = Project::GetActiveAssetDirectory();
                desc.ModelRevision = VoxelModelRevision(*generator->Data, desc.AssetFolder);
            }
            else if (AssetManager::RequestAsset(component->Generator) == AssetState::Loading)
                return; // (its file is being read: the world is built once it is there, never the default terrain first)
        }
        desc.RegionRadius = std::clamp(component->RegionRadius, 1, 32);
        desc.StampPosition = component->StampPosition;
        desc.StampOnTerrain = component->StampOnTerrain;
        desc.StampSurface = component->StampFootstepSurface;
        desc.Edits = component->Edits;
        desc.BlockTextures = component->BlockTextures;
        desc.CornerOcclusion = std::clamp(component->CornerOcclusion, 0.0f, 1.0f);
        desc.ScreenSpaceOcclusion = component->ScreenSpaceOcclusion;
        desc.TracedOcclusion = std::clamp(component->TracedOcclusion, 0.0f, 1.0f);
        desc.OcclusionDistance = std::clamp(component->OcclusionDistance, 0.0f, 4.0f);
        // A multiplayer client that hides underground content generates the public layer only (the server reveals the rest, §3b).
        desc.SecretLayer = !(component->HideUndergroundContent && m_NetMode == NetMode::Client);
        // An endless world (VX6): streamed around the camera and the players; the view distance in chunks of 64 voxels.
        desc.Streaming = component->Endless;
        desc.ViewDistance = std::clamp(static_cast<int32_t>(std::ceil(component->ViewDistance / (64.0f * desc.VoxelSize))), 1, 64);
        if (component->StampModel != 0 && AssetManager::IsAssetHandleValid(component->StampModel))
        {
            // A mesh imported from a .vox (its source file is stamped; VX0's import keeps it next to the mesh), or the .vox itself (the
            // Content Browser's Model File).
            const AssetMetadata metadata = AssetManager::GetMetadata(component->StampModel);
            if (metadata.SourceFilePath.extension() == ".vox")
                desc.StampFile = Project::GetActiveAssetDirectory() / metadata.SourceFilePath;
            else if (metadata.FilePath.extension() == ".vox")
                desc.StampFile = Project::GetActiveAssetDirectory() / metadata.FilePath;
        }

        if (m_VoxelWorldBuilding && m_VoxelWorldBuilding->Desc() != desc)
        {
            if (!m_VoxelWorldBuilding->IsReady())
                m_VoxelWorldsRetiring.push_back(m_VoxelWorldBuilding);
            m_VoxelWorldBuilding.reset();
        }
        if (!m_VoxelWorldBuilding && (!m_VoxelWorld || m_VoxelWorld->Desc() != desc))
        {
            // A world built for the same description lately (an undo or redo reloads the scene from its text into a new scene, so does
            // reopening it): taken as it is, with its collision -- no build. Else a new build.
            if (const VoxelWorldCacheEntry* cached = FindCachedVoxelWorld(desc))
            {
                m_VoxelWorld = cached->World;
                m_VoxelWorldEditable = false;
                if (cached->Collision && cached->Collision->World() == m_VoxelWorld.get())
                    m_VoxelCollision = cached->Collision;
            }
            else
                m_VoxelWorldBuilding = std::make_shared<Voxel::VoxelSceneWorld>(desc);
        }
        const auto waitStart = std::chrono::steady_clock::now();
        while (wait && m_VoxelWorldBuilding && !m_VoxelWorldBuilding->IsReady())
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (m_VoxelWorldBuilding && m_VoxelWorldBuilding->IsReady())
        {
            const Voxel::VoxelSceneWorld& built = *m_VoxelWorldBuilding;
            NOX_CORE_INFO("Voxel World: {} chunks, {} materials built in {:.0f} ms{}{}", built.Packed().Chunks.size(), built.Materials().size(),
                          built.BuildMilliseconds(), built.StampedVoxels() > 0 ? ", " + std::to_string(built.StampedVoxels()) + " voxels stamped" : std::string(),
                          built.Warning().empty() ? std::string() : " -- " + built.Warning());
            m_VoxelWorld = std::move(m_VoxelWorldBuilding);
            m_VoxelWorldEditable = false; // (a new world: edits start a copy of it again)
        }

        // Collision for the world drawn (a new world's replaces the old one's in the physics scene once built).
        // (An endless world's collision covers the chunks near the players only, built from snapshots: UpdateVoxelStreaming.)
        if (m_VoxelWorld && !m_VoxelWorld->Desc().Streaming && (!m_VoxelCollision || m_VoxelCollision->World() != m_VoxelWorld.get()))
            m_VoxelCollision = std::make_shared<Voxel::VoxelCollision>(m_VoxelWorld);
        // Kept for undo, redo and reopening: worlds whose description says what they hold -- built ones, and the editor's own copy (its
        // description carries the edit log, SetAppliedEdits). A Play session's copy is not kept (its edits are in no description).
        if (m_VoxelWorld && (!m_VoxelWorldEditable || m_VoxelWorldEditsLogged))
            RememberVoxelWorld(m_VoxelWorld, m_VoxelCollision);
        while (wait && m_VoxelCollision && !m_VoxelCollision->IsReady())
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (wait && std::chrono::steady_clock::now() - waitStart > std::chrono::milliseconds(50))
            NOX_CORE_INFO("Voxel World: start waited {:.0f} ms for the world and its collision",
                          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waitStart).count());
        if (m_VoxelWorldEditable && m_VoxelWorld)
        {
            m_VoxelWorld->BeginFrame();     // (GPU space freed a few frames ago becomes reusable, VX6)
            m_VoxelWorld->UpdateSkyLight(); // (the sky light a worker computed after the last edits)
        }
        if (m_VoxelWorld && m_VoxelWorld->IsReady() && !m_VoxelWorldBuilding && m_VoxelWorld->Desc().Streaming)
            UpdateVoxelStreaming(component->CollisionDistance, wait);
        UpdateVoxelCollision();
        UpdateVoxelEditShapes();
        UpdateVoxelSuspension();
    }

    void Scene::UpdateVoxelSuspension()
    {
        // An endless world is solid only within Collision Distance of the players: a dynamic body or a character beyond it would fall
        // through the ground (the old limit). It waits in place instead until the collision under it is built, then goes on.
        const bool endless = m_IsRunning && m_Physics3DScene && m_VoxelWorld && m_VoxelWorld->IsReady() && m_VoxelWorld->Desc().Streaming;
        auto release = [this]()
        {
            for (uint32_t id : m_VoxelSuspendedBodies)
                if (m_Registry.valid(static_cast<entt::entity>(id)))
                    m_Physics3DScene->SetBodySuspended(Entity(static_cast<entt::entity>(id), this), false);
            for (uint32_t id : m_VoxelSuspendedCharacters)
                if (m_Registry.valid(static_cast<entt::entity>(id)))
                    m_Physics3DScene->SetCharacterSuspended(Entity(static_cast<entt::entity>(id), this), false);
            m_VoxelSuspendedBodies.clear();
            m_VoxelSuspendedCharacters.clear();
        };
        if (!endless)
        {
            if (m_Physics3DScene && (!m_VoxelSuspendedBodies.empty() || !m_VoxelSuspendedCharacters.empty()))
                release();
            return;
        }
        const double unitsPerVoxel = static_cast<double>(WorldUnits::FromMeters(m_VoxelWorld->Desc().VoxelSize));
        auto covered = [&](const glm::dvec3& position)
        {
            const glm::dvec3 voxel = position / unitsPerVoxel;
            const int32_t cx = Voxel::FloorDiv(static_cast<int32_t>(std::floor(voxel.x)), Voxel::ChunkSize);
            const int32_t cz = Voxel::FloorDiv(static_cast<int32_t>(std::floor(voxel.z)), Voxel::ChunkSize);
            return m_VoxelNearColumns.contains(Voxel::ChunkKey(glm::ivec3(cx, 0, cz)));
        };
        auto update = [&](ankerl::unordered_dense::set<uint32_t>& held, uint32_t id, bool hold, bool character)
        {
            if (hold == held.contains(id))
                return;
            const Entity entity(static_cast<entt::entity>(id), this);
            if (character)
                m_Physics3DScene->SetCharacterSuspended(entity, hold);
            else
                m_Physics3DScene->SetBodySuspended(entity, hold);
            if (hold)
                held.insert(id);
            else
                held.erase(id);
        };
        for (auto handle : m_Registry.view<RigidBody3DComponent, WorldTransformComponent>())
        {
            if (m_Registry.get<RigidBody3DComponent>(handle).Type != RigidBody3DComponent::BodyType::Dynamic)
                continue;
            update(m_VoxelSuspendedBodies, static_cast<uint32_t>(handle), !covered(m_Registry.get<WorldTransformComponent>(handle).GetPosition()), false);
        }
        for (auto handle : m_Registry.view<CharacterController3DComponent, WorldTransformComponent>())
            update(m_VoxelSuspendedCharacters, static_cast<uint32_t>(handle), !covered(m_Registry.get<WorldTransformComponent>(handle).GetPosition()), true);
        // (destroyed entities drop out)
        std::erase_if(m_VoxelSuspendedBodies, [this](uint32_t id) { return !m_Registry.valid(static_cast<entt::entity>(id)); });
        std::erase_if(m_VoxelSuspendedCharacters, [this](uint32_t id) { return !m_Registry.valid(static_cast<entt::entity>(id)); });
    }

    std::vector<glm::dvec3> Scene::VoxelStreamSources() const
    {
        // Where the world is wanted: the camera this scene is drawn from, and every player's own entity (a server streams around all of
        // them; a dedicated server has no camera). World voxels.
        std::vector<glm::dvec3> sources;
        const double unitsPerVoxel = static_cast<double>(WorldUnits::FromMeters(m_VoxelWorld->Desc().VoxelSize));
        if (m_renderer)
            sources.push_back(m_renderer->GetCameraWorldPosition() / unitsPerVoxel); // (not the render origin: it moves in large steps)
        for (auto handle : m_Registry.view<NetworkIdentityComponent, WorldTransformComponent>())
            if (m_Registry.get<NetworkIdentityComponent>(handle).Owner != 0)
                sources.push_back(m_Registry.get<WorldTransformComponent>(handle).GetPosition() / unitsPerVoxel);
        return sources;
    }

    // What the physics scene holds of a chunk: its triangles and their materials (steps, leaves).
    static uint64_t VoxelColliderHash(const Voxel::VoxelCollision::Chunk& chunk)
    {
        return Hash::compute(chunk.Indices.data(), chunk.Indices.size() * sizeof(uint32_t),
                             Hash::compute(chunk.Positions.data(), chunk.Positions.size() * sizeof(glm::vec3),
                                           Hash::compute(chunk.Materials.data(), chunk.Materials.size() * sizeof(Voxel::MaterialId))));
    }

    struct Scene::VoxelNearSnapshot
    {
        std::unique_ptr<Voxel::VoxelWorld> World;
        std::vector<glm::ivec3> Left, Keep; // chunks still to copy; the ones the build is for (without the ring around them)
    };

    struct Scene::VoxelNearShapes
    {
        struct Result
        {
            std::vector<IPhysics3DScene::VoxelChunkCollider> Changed;
            ankerl::unordered_dense::map<uint64_t, uint64_t> Hashes; // of every chunk of the build
        };
        std::future<Result> Job;
        const IPhysics3DScene* For = nullptr; // whose materials the shapes have
    };

    // Threads of the near collision's build beside a running game: a quarter of the CPU's. (On all of them, with the generation's and
    // the far land's, the main thread waited a whole time slice, 15 ms, for a core or for a lock one of them held.)
    struct Scene::VoxelPieceBuild
    {
        std::vector<DynamicMeshes::Section> Sections;
        std::vector<MeshData> Meshes;       // one per section
        std::vector<uint64_t> Textures;     // ... and its block texture (0: none)
        std::vector<VoxelPieceComponent::Box> Boxes;
        uint32_t Voxels = 0;
        float Mass = 1.0f;
    };

    struct Scene::VoxelEditShapes
    {
        struct Item
        {
            Voxel::VoxelCollision::Chunk Triangles;
            uint64_t Hash = 0;
            std::shared_ptr<const void> Shape;
        };
        struct Piece
        {
            UUID Id;
            uint64_t Edit = 0;                  // its body waits for this edit's shapes
            std::future<VoxelPieceBuild> Build; // its mesh and boxes, until they are in
        };
        std::vector<VoxelEditBox> Edits; // not meshed yet: in the frame after them, which has the dig's own work already
        bool Fresh = false;              // (made since the last update)
        std::vector<Item> Waiting;       // the newest triangles of each chunk edited since the job began
        std::future<std::vector<Item>> Job;
        uint64_t Queued = 0, Meshed = 0, Running = 0, Done = 0; // edits: the last one made, meshed, in the job, in the physics scene
        std::vector<Piece> Pieces;
    };

    Scene::VoxelEditShapes& Scene::VoxelEditQueue()
    {
        if (!m_VoxelEditShapes)
            m_VoxelEditShapes = std::make_unique<VoxelEditShapes>();
        return *m_VoxelEditShapes;
    }

    void Scene::UpdateVoxelEditShapes()
    {
        if (!m_VoxelEditShapes)
            return;
        if (!m_Physics3DScene || !m_VoxelWorld || !m_VoxelWorld->IsReady() || !m_VoxelCollision || !m_VoxelCollision->IsReady())
        {
            DropVoxelEditShapes();
            return;
        }
        VoxelEditShapes& edits = *m_VoxelEditShapes;
        const bool streaming = m_VoxelWorld->Desc().Streaming;
        // The shapes made since: in, by difference.
        if (edits.Job.valid() && edits.Job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            NOX_PROFILE_SCOPE("Voxel Edit Shapes");
            const std::vector<VoxelEditShapes::Item> made = edits.Job.get();
            std::vector<IPhysics3DScene::VoxelChunkCollider> colliders;
            for (const VoxelEditShapes::Item& item : made)
            {
                // (An endless world: gone since, or replaced by the collision built around the players, which has the edit too.)
                const Voxel::VoxelCollision::Chunk& chunk = item.Triangles;
                const auto held = m_VoxelPhysicsHashes.find(Voxel::ChunkKey(chunk.Coord));
                if (streaming && (held == m_VoxelPhysicsHashes.end() || held->second != item.Hash) &&
                    std::ranges::none_of(edits.Waiting, [&](const VoxelEditShapes::Item& newer) { return newer.Triangles.Coord == chunk.Coord; }))
                    continue;
                colliders.push_back({ chunk.Coord, chunk.Origin, chunk.Positions, chunk.Indices, chunk.Materials, item.Shape });
            }
            if (!colliders.empty() && m_VoxelCollisionOwner != entt::null)
                m_Physics3DScene->SetVoxelColliders(Entity(m_VoxelCollisionOwner, this), colliders);
            edits.Done = edits.Running;
        }
        // The edits meshed (from the world as it is now), one frame after the first of them.
        if (!edits.Edits.empty() && !std::exchange(edits.Fresh, false))
        {
            NOX_PROFILE_SCOPE("Voxel Edit Collision");
            for (const VoxelEditBox& edit : std::exchange(edits.Edits, {}))
                for (Voxel::VoxelCollision::Chunk& chunk : m_VoxelCollision->Update(*m_VoxelWorld->World(), edit.Min, edit.Max, edit.Changed, edit.Loaded))
                {
                    // (An endless world: the chunks near the players only -- those the physics scene has.)
                    const uint64_t hash = VoxelColliderHash(chunk);
                    if (m_VoxelCollisionInPhysics != m_VoxelCollision)
                        continue;
                    if (streaming)
                    {
                        const auto held = m_VoxelPhysicsHashes.find(Voxel::ChunkKey(chunk.Coord));
                        if (held == m_VoxelPhysicsHashes.end())
                            continue;
                        held->second = hash;
                    }
                    auto same = std::ranges::find_if(edits.Waiting, [&](const VoxelEditShapes::Item& item) { return item.Triangles.Coord == chunk.Coord; });
                    if (same == edits.Waiting.end())
                        same = edits.Waiting.insert(edits.Waiting.end(), VoxelEditShapes::Item{});
                    same->Triangles = std::move(chunk);
                    same->Hash = hash;
                }
            edits.Meshed = edits.Queued;
        }
        if (!edits.Job.valid() && edits.Waiting.empty())
            edits.Done = edits.Meshed; // (nothing of them in the physics scene)
        else if (!edits.Job.valid())
        {
            edits.Running = edits.Meshed;
            edits.Job = std::async(std::launch::async, [items = std::exchange(edits.Waiting, {}),
                                                        build = m_Physics3DScene->MakeVoxelShapeBuilder(static_cast<uint32_t>(m_VoxelWorld->MaterialTable().Size()), true)]() mutable
            {
                Voxel::VoxelParallelFor(items.size(), Voxel::VoxelBuildThreads(), [&](size_t i)
                {
                    const Voxel::VoxelCollision::Chunk& chunk = items[i].Triangles;
                    if (build && !chunk.Indices.empty())
                        items[i].Shape = build({ chunk.Coord, chunk.Origin, chunk.Positions, chunk.Indices, chunk.Materials });
                });
                return std::move(items);
            });
        }
        // The pieces: seen as soon as they are built, their bodies once the ground they came from is out of the physics scene.
        std::erase_if(edits.Pieces, [&](VoxelEditShapes::Piece& piece)
        {
            Entity entity = GetEntityByUUID(piece.Id);
            if (!entity || !entity.HasComponent<VoxelPieceComponent>())
                return true;
            if (piece.Build.valid())
            {
                if (piece.Build.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                    return false;
                ApplyVoxelPieceBuild(entity, piece.Build.get());
            }
            if (piece.Edit > edits.Done)
                return false;
            m_PendingPhysics3D.insert(piece.Id);
            return true;
        });
        if (edits.Edits.empty() && edits.Waiting.empty() && !edits.Job.valid() && edits.Pieces.empty())
            m_VoxelEditShapes.reset();
    }

    void Scene::DropVoxelEditShapes()
    {
        // (What is in flight is waited for; the pieces waiting get what they wait for.)
        const std::unique_ptr<VoxelEditShapes> edits = std::exchange(m_VoxelEditShapes, nullptr);
        if (!edits)
            return;
        for (VoxelEditShapes::Piece& piece : edits->Pieces)
            if (Entity entity = GetEntityByUUID(piece.Id); entity && entity.HasComponent<VoxelPieceComponent>())
            {
                if (piece.Build.valid())
                    ApplyVoxelPieceBuild(entity, piece.Build.get());
                m_PendingPhysics3D.insert(piece.Id);
            }
    }

    void Scene::BuildVoxelPieceLater(Entity entity)
    {
        VoxelEditShapes& edits = VoxelEditQueue();
        const auto& piece = entity.GetComponent<VoxelPieceComponent>();
        m_PendingPhysics3D.erase(entity.GetUUID());
        // (FinishVoxelPiece before its voxels change: nothing else writes them.)
        edits.Pieces.push_back({ entity.GetUUID(), edits.Queued, std::async(std::launch::async, [grid = piece.Grid, center = piece.Center, world = m_VoxelWorld]()
        {
            return BuildVoxelPiece(*grid, center, *world);
        }) });
    }

    void Scene::FinishVoxelPiece(Entity entity)
    {
        if (!m_VoxelEditShapes)
            return;
        for (VoxelEditShapes::Piece& piece : m_VoxelEditShapes->Pieces)
            if (piece.Id == entity.GetUUID() && piece.Build.valid())
                ApplyVoxelPieceBuild(entity, piece.Build.get());
    }

    static uint32_t VoxelNearThreads()
    {
        return std::clamp(std::thread::hardware_concurrency() / 4u, 1u, 4u);
    }

    void Scene::UpdateVoxelStreaming(float collisionDistanceMeters, bool wait)
    {
        // This scene's own copy streams (the editor's world, which Play started from, stays as it was; in the editor the copy's
        // description holds the same world: the world cache may keep it).
        MakeVoxelWorldEditable(!m_IsRunning);
        const std::vector<glm::dvec3> sources = VoxelStreamSources();
        // (Scopes: the user's 1 m profiles had 9-24 ms "Voxel World" frames while streaming -- which step.)
        Voxel::VoxelSceneWorld::StreamResult streamed;
        {
            NOX_PROFILE_SCOPE("Voxel Stream");
            streamed = m_VoxelWorld->Stream(sources, wait ? 64 : 4, 32);
        }
        // A slow step said in the Output Log (at most once a second): where it went.
        const double streamMs = streamed.InMs + streamed.SkyMs + streamed.OutMs + streamed.QueueMs;
        if (streamMs > 6.0 && std::chrono::steady_clock::now() - m_VoxelStreamSlowLog > std::chrono::seconds(1))
        {
            m_VoxelStreamSlowLog = std::chrono::steady_clock::now();
            NOX_CORE_INFO("Voxel World streaming: {:.1f} ms this frame -- {} columns in ({} chunks) {:.1f} ms, sky light {:.1f} ms, {} columns out ({} "
                          "chunks) {:.1f} ms, queueing {:.1f} ms", streamMs, streamed.ColumnsIn, streamed.ChunksIn, streamed.InMs, streamed.SkyMs,
                          streamed.ColumnsOut, streamed.ChunksOut, streamed.OutMs, streamed.QueueMs);
        }
        // The chunk meshes follow (VX6 part 3: the chunks put in and taken out, meshed on a worker).
        for (const std::shared_ptr<VoxelChunkMeshes>& meshes : { m_VoxelChunkMeshes, m_VoxelGlass })
            if (meshes)
                meshes->OnWorldStreamed(m_VoxelWorld, streamed.Loaded.Brush.LoadedChunks, streamed.Unloaded.Brush.ChangedChunks);

        // Collision near the sources (VX6): only where physics runs. The chunks within the collision distance (all their loaded heights)
        // and a ring of one chunk around them are copied into a world of their own, built on a worker thread, and the result goes into
        // the physics scene chunk by chunk -- only chunks whose triangles changed, empty ones for chunks that left. Edits made during a
        // build are applied to its result before it is used.
        if (!m_Physics3DScene || m_VoxelWorldEntity < 0)
            return;
        if (m_VoxelCollision && m_VoxelCollision->World() != m_VoxelWorld.get() && !m_VoxelWorldEditable)
            m_VoxelCollision.reset();
        const Voxel::VoxelWorld& voxels = *m_VoxelWorld->World();
        const float voxelSize = m_VoxelWorld->Desc().VoxelSize;
        const int32_t radius = std::clamp(static_cast<int32_t>(std::ceil(collisionDistanceMeters / (64.0f * voxelSize))), 1, 16);
        auto columnsAround = [&](int32_t r)
        {
            std::set<std::pair<int32_t, int32_t>> columns;
            for (const glm::dvec3& source : sources)
            {
                const int32_t cx = Voxel::FloorDiv(static_cast<int32_t>(std::floor(source.x)), Voxel::ChunkSize);
                const int32_t cz = Voxel::FloorDiv(static_cast<int32_t>(std::floor(source.z)), Voxel::ChunkSize);
                for (int32_t dz = -r; dz <= r; ++dz)
                    for (int32_t dx = -r; dx <= r; ++dx)
                        if (dx * dx + dz * dz <= r * r)
                            columns.insert({ cx + dx, cz + dz });
            }
            return columns;
        };
        auto chunksOf = [&](const std::set<std::pair<int32_t, int32_t>>& columns)
        {
            std::vector<glm::ivec3> chunks;
            for (const auto& [x, z] : columns)
                for (int32_t y = voxels.MinChunkY(); y <= voxels.MaxChunkY(); ++y)
                    if (voxels.Find({ x, y, z }))
                        chunks.emplace_back(x, y, z);
            return chunks;
        };
        const std::vector<glm::ivec3> nearChunks = chunksOf(columnsAround(radius));
        uint64_t key = 0x9E3779B97F4A7C15ull ^ nearChunks.size();
        for (const glm::ivec3& chunk : nearChunks)
            key = (key ^ Voxel::ChunkKey(chunk)) * 0x100000001B3ull;

        if (!m_VoxelNearBuild && !m_VoxelNearSnapshot && key != m_VoxelNearKey)
        {
            m_VoxelNearSnapshot = std::make_unique<VoxelNearSnapshot>();
            m_VoxelNearSnapshot->World = std::make_unique<Voxel::VoxelWorld>(voxels.Settings());
            m_VoxelNearSnapshot->World->SetPassable(voxels.PassableShared());
            m_VoxelNearSnapshot->World->SetLeaves(voxels.LeavesShared());
            m_VoxelNearSnapshot->Left = chunksOf(columnsAround(radius + 1));
            m_VoxelNearSnapshot->Keep = nearChunks;
            m_VoxelNearBuildKey = key;
            m_VoxelNearBuildColumns.clear();
            for (const glm::ivec3& chunk : nearChunks)
                m_VoxelNearBuildColumns.insert(Voxel::ChunkKey(glm::ivec3(chunk.x, 0, chunk.z)));
            m_VoxelNearBuildEdits.clear(); // (from here on: an edit may change a chunk already copied)
        }
        if (m_VoxelNearSnapshot)
        {
            // The copy, a few chunks a frame (all at once: 6 ms at every chunk border a player crossed).
            NOX_PROFILE_SCOPE("Voxel Near Collision Snapshot");
            const auto start = std::chrono::steady_clock::now();
            std::vector<glm::ivec3>& left = m_VoxelNearSnapshot->Left;
            while (!left.empty() && (wait || std::chrono::steady_clock::now() - start < std::chrono::microseconds(700)))
            {
                if (const Voxel::VoxelChunk* chunk = voxels.Find(left.back())) // (gone meanwhile: a player far away already)
                    m_VoxelNearSnapshot->World->Insert(left.back(), std::make_unique<Voxel::VoxelChunk>(*chunk));
                left.pop_back();
            }
            if (!left.empty())
                return;
            m_VoxelNearBuild = std::make_shared<Voxel::VoxelCollision>(m_VoxelWorld, std::move(m_VoxelNearSnapshot->World), std::move(m_VoxelNearSnapshot->Keep),
                                                                       wait ? 0u : VoxelNearThreads(), WorldUnits::FromMeters(voxelSize));
            m_VoxelNearSnapshot.reset();
        }
        if (!m_VoxelNearBuild)
            return;
        while (wait && !m_VoxelNearBuild->IsReady())
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (!m_VoxelNearBuild->IsReady())
            return;
        const entt::entity owner = static_cast<entt::entity>(m_VoxelWorldEntity);
        if (m_VoxelCollisionOwner != owner)
        {
            if (m_VoxelCollisionOwner != entt::null)
                m_Physics3DScene->RemoveVoxelColliders(Entity(m_VoxelCollisionOwner, this));
            m_VoxelPhysicsHashes.clear();
            m_VoxelCollisionOwner = owner;
        }
        const auto hashOf = [](const Voxel::VoxelCollision::Chunk& chunk)
        {
            return VoxelColliderHash(chunk);
        };
        // Meshed: which chunks are new or other than the physics scene's, and their shapes, on worker threads too (made here they took
        // 60 ms of one frame at every chunk border a player crossed). Until they are ready the bodies there stay as they are.
        if (!m_VoxelNearShapes)
        {
            for (const VoxelEditBox& edit : m_VoxelNearBuildEdits)
                m_VoxelNearBuild->Update(voxels, edit.Min, edit.Max, edit.Changed, edit.Loaded);
            m_VoxelNearBuildEdits.clear();
            m_VoxelNearShapes = std::make_unique<VoxelNearShapes>();
            m_Physics3DScene->SetVoxelLeaves(Entity(owner, this), voxels.Leaves() ? std::span<const uint8_t>(*voxels.Leaves()) : std::span<const uint8_t>());
            m_VoxelNearShapes->For = m_Physics3DScene.get();
            m_VoxelNearShapes->Job = std::async(std::launch::async, [built = m_VoxelNearBuild, before = m_VoxelPhysicsHashes, hashOf,
                                                                build = m_Physics3DScene->MakeVoxelShapeBuilder(static_cast<uint32_t>(m_VoxelWorld->MaterialTable().Size()))]()
            {
                Voxel::VoxelLowerThreadPriority(false); // (the frame goes first)
                VoxelNearShapes::Result result;
                for (const Voxel::VoxelCollision::Chunk& chunk : built->Chunks())
                {
                    const uint64_t hash = hashOf(chunk), chunkKey = Voxel::ChunkKey(chunk.Coord);
                    result.Hashes[chunkKey] = hash;
                    if (auto old = before.find(chunkKey); old == before.end() || old->second != hash)
                        result.Changed.push_back({ chunk.Coord, chunk.Origin, chunk.Positions, chunk.Indices, chunk.Materials });
                }
                std::atomic<size_t> next{ 0 };
                const auto work = [&]()
                {
                    Voxel::VoxelLowerThreadPriority(false);
                    for (size_t i = next++; build && i < result.Changed.size(); i = next++)
                        if (!result.Changed[i].Indices.empty())
                            result.Changed[i].Shape = build(result.Changed[i]);
                };
                {
                    std::vector<std::jthread> pool; // (a few: the frame goes on beside them)
                    for (size_t t = 1; t < std::min<size_t>(VoxelNearThreads(), result.Changed.size()); ++t)
                        pool.emplace_back(work);
                    work();
                }
                return result;
            });
        }
        if (!wait && m_VoxelNearShapes->Job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        NOX_PROFILE_SCOPE("Voxel Near Collision Swap");
        VoxelNearShapes::Result shapes = m_VoxelNearShapes->Job.get();
        const bool sameScene = m_VoxelNearShapes->For == m_Physics3DScene.get();
        m_VoxelNearShapes.reset();
        std::shared_ptr<Voxel::VoxelCollision> built = std::move(m_VoxelNearBuild);
        std::vector<IPhysics3DScene::VoxelChunkCollider>& changed = shapes.Changed;
        if (!sameScene) // (Play stopped and started meanwhile: that scene's materials)
            for (IPhysics3DScene::VoxelChunkCollider& chunk : changed)
                chunk.Shape.reset();
        // By difference: an edit since may have changed what the physics scene holds (its hashes say so).
        ankerl::unordered_dense::map<uint64_t, uint64_t> hashes = std::move(shapes.Hashes);
        for (const auto& [chunkKey, hash] : m_VoxelPhysicsHashes)
            if (!hashes.contains(chunkKey))
            {
                IPhysics3DScene::VoxelChunkCollider gone;
                gone.Chunk = Voxel::ChunkFromKey(chunkKey); // (no triangles: its body goes)
                changed.push_back(std::move(gone));
            }
        m_Physics3DScene->SetVoxelLeaves(Entity(owner, this), voxels.Leaves() ? std::span<const uint8_t>(*voxels.Leaves()) : std::span<const uint8_t>());
        if (!changed.empty())
            m_Physics3DScene->SetVoxelColliders(Entity(owner, this), changed);
        changed.clear();
        // Edits made while the shapes were built: into this collision too (meshed from the scene world as it is now), and their chunks,
        // few and small, into the physics scene.
        for (const VoxelEditBox& edit : m_VoxelNearBuildEdits)
        {
            const std::vector<Voxel::VoxelCollision::Chunk> rebuilt = built->Update(voxels, edit.Min, edit.Max, edit.Changed, edit.Loaded);
            std::vector<IPhysics3DScene::VoxelChunkCollider> edited;
            for (const Voxel::VoxelCollision::Chunk& chunk : rebuilt)
                if (auto found = hashes.find(Voxel::ChunkKey(chunk.Coord)); found != hashes.end())
                {
                    found->second = hashOf(chunk);
                    edited.push_back({ chunk.Coord, chunk.Origin, chunk.Positions, chunk.Indices, chunk.Materials });
                    if (m_VoxelEditShapes) // (in now, with this edit)
                        std::erase_if(m_VoxelEditShapes->Waiting, [&](const VoxelEditShapes::Item& item) { return item.Triangles.Coord == chunk.Coord; });
                }
            if (!edited.empty())
                m_Physics3DScene->SetVoxelColliders(Entity(owner, this), edited);
        }
        m_VoxelNearBuildEdits.clear();
        m_VoxelPhysicsHashes = std::move(hashes);
        // (The old one's triangles and meshing state, tens of megabytes: given back on a worker thread, 10 ms here.)
        m_VoxelCollisionInPhysics.reset();
        if (std::shared_ptr<Voxel::VoxelCollision> old = std::exchange(m_VoxelCollision, nullptr))
            m_VoxelNearRelease = std::async(std::launch::async, [old = std::move(old)]() mutable
            {
                Voxel::VoxelLowerThreadPriority(false);
                old.reset();
            });
        m_VoxelCollision = built;
        m_VoxelCollisionInPhysics = built; // (in the physics scene by difference: UpdateVoxelCollision leaves it)
        m_VoxelNearKey = m_VoxelNearBuildKey;
        m_VoxelNearColumns = std::move(m_VoxelNearBuildColumns);
        m_VoxelNearBuildColumns.clear();
    }

    void Scene::UpdateVoxelCollision()
    {
        // Into the physics scene: the newest built collision, replacing the bodies of the one before (no physics scene: nothing kept).
        if (!m_Physics3DScene)
        {
            m_VoxelCollisionInPhysics.reset();
            return;
        }
        const bool ready = m_VoxelCollision && m_VoxelCollision->IsReady();
        if (m_VoxelCollisionInPhysics == m_VoxelCollision || (m_VoxelCollision && !ready))
            return;
        if (m_VoxelCollisionInPhysics && m_VoxelCollisionOwner != entt::null)
            m_Physics3DScene->RemoveVoxelColliders(Entity(m_VoxelCollisionOwner, this));
        DropVoxelEditShapes(); // (all of it comes new)
        m_VoxelCollisionInPhysics = m_VoxelCollision;
        m_VoxelCollisionOwner = entt::null;
        if (!m_VoxelCollision || m_VoxelWorldEntity < 0)
            return;
        m_VoxelCollisionOwner = static_cast<entt::entity>(m_VoxelWorldEntity);
        std::vector<IPhysics3DScene::VoxelChunkCollider> chunks;
        chunks.reserve(m_VoxelCollision->Chunks().size());
        uint64_t bytes = 0;
        for (const Voxel::VoxelCollision::Chunk& chunk : m_VoxelCollision->Chunks())
        {
            IPhysics3DScene::VoxelChunkCollider& collider = chunks.emplace_back();
            collider.Chunk = chunk.Coord;
            collider.Origin = chunk.Origin;
            collider.Positions = chunk.Positions;
            collider.Indices = chunk.Indices;
            collider.Materials = chunk.Materials;
            bytes += chunk.Positions.size() * sizeof(glm::vec3) + chunk.Indices.size() * sizeof(uint32_t) + chunk.Materials.size() * sizeof(uint16_t);
        }
        NOX_CORE_INFO("Voxel World collision: {} chunks, {} triangles ({:.1f} MB) built in {:.0f} ms", chunks.size(), m_VoxelCollision->Triangles(),
                      static_cast<double>(bytes) / (1024.0 * 1024.0), m_VoxelCollision->BuildMilliseconds());
        const std::vector<uint8_t>* leaves = m_VoxelCollision->World()->World()->Leaves();
        m_Physics3DScene->SetVoxelLeaves(Entity(m_VoxelCollisionOwner, this), leaves ? std::span<const uint8_t>(*leaves) : std::span<const uint8_t>());
        m_Physics3DScene->SetVoxelColliders(Entity(m_VoxelCollisionOwner, this), chunks);
    }

    Voxel::VoxelSceneWorld* Scene::EditableVoxelWorld()
    {
        if (!m_VoxelWorld || !m_VoxelWorld->IsReady() || m_VoxelWorldEntity < 0 || m_VoxelWorldBuilding)
            return nullptr;
        MakeVoxelWorldEditable(false);
        return m_VoxelWorld.get();
    }

    void Scene::OnVoxelWorldEdited(const std::vector<glm::ivec3>& changedChunks, const std::vector<glm::ivec3>& loadedChunks, const glm::ivec3& lo,
                                   const glm::ivec3& hi, const Voxel::BrushResult* brush)
    {
        // Debris from the voxels a dig removed (VX5 part 4b): while the game runs, where something draws it (a dedicated server: none).
        if (brush && !brush->RemovedSamples.empty() && m_IsRunning && m_renderer && m_VoxelWorld)
        {
            if (!m_VoxelDebris)
                m_VoxelDebris = std::make_unique<Voxel::VoxelDebris>();
            uint64_t removedTotal = 0;
            for (const auto& [material, count] : brush->Removed)
                removedTotal += count;
            const glm::dvec3 center = (glm::dvec3(lo) + glm::dvec3(hi) + glm::dvec3(1.0)) * 0.5; // (the brush's bounds' centre: its centre)
            m_VoxelDebris->Spawn(brush->RemovedSamples, removedTotal, center, m_VoxelWorld->MaterialTable(), 1.0f / m_VoxelWorld->Desc().VoxelSize);
        }
        // The chunk meshes re-mesh the parts the edit changed at their next sync (VX5 part 4).
        for (const std::shared_ptr<VoxelChunkMeshes>& meshes : { m_VoxelChunkMeshes, m_VoxelGlass })
            if (meshes && m_VoxelWorld)
                meshes->OnWorldEdited(m_VoxelWorld, lo, hi, changedChunks, loadedChunks);
        if (m_VoxelNearBuild || m_VoxelNearSnapshot)
            m_VoxelNearBuildEdits.push_back({ lo, hi, changedChunks, loadedChunks }); // (the build in flight gets them when it is done)
        if (m_NavWorld && m_NavWorld->IsBaked(0) && m_NavWorld->GetSpaceMode() == NavSpaceMode::Mode3D)
            m_NavDirtyFromVoxelEdit = true;
        if (!m_VoxelCollision || !m_VoxelCollision->IsReady() || !m_VoxelWorld)
            return;
        if (m_Physics3DScene)
        {
            // While the game runs: meshed in the next frame, its shapes made on worker threads (UpdateVoxelEditShapes).
            VoxelEditShapes& edits = VoxelEditQueue();
            if (edits.Edits.empty())
                edits.Fresh = true;
            edits.Edits.push_back({ lo, hi, changedChunks, loadedChunks });
            ++edits.Queued;
            return;
        }
        m_VoxelCollision->Update(*m_VoxelWorld->World(), lo, hi, changedChunks, loadedChunks);
    }

    Scene::VoxelEditSummary Scene::ApplyVoxelBrush(const Voxel::VoxelBrush& brush)
    {
        VoxelEditSummary summary;
        if (!m_VoxelWorld || !m_VoxelWorld->IsReady() || m_VoxelWorldEntity < 0)
            return summary;
        const auto start = std::chrono::steady_clock::now();
        MakeVoxelWorldEditable(false);

        const Voxel::VoxelSceneWorld::EditResult edit = m_VoxelWorld->Apply(brush, {}, VoxelEditOptionsNow());
        summary.Applied = true;
        summary.ChangedVoxels = edit.Brush.ChangedVoxels;
        summary.Removed = edit.Brush.Removed;
        summary.ChangedVoxels += DigVoxelPieces(brush, summary.Removed); // (the fallen pieces it reaches, VX8 part 2)
        if (edit.Brush.ChangedVoxels > 0 || !edit.Brush.LoadedChunks.empty())
            OnVoxelWorldEdited(edit.Brush.ChangedChunks, edit.Brush.LoadedChunks, edit.ChangedMin, edit.ChangedMax, &edit.Brush);
        SpawnVoxelPieces(edit.Pieces);
        summary.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return summary;
    }

    Voxel::VoxelEditOptions Scene::VoxelEditOptionsNow() const
    {
        Voxel::VoxelEditOptions options;
        if (!m_IsRunning || m_VoxelWorldEntity < 0)
            return options; // (the editor's brush shapes the level: what it leaves floating stays)
        Entity owner(static_cast<entt::entity>(m_VoxelWorldEntity), const_cast<Scene*>(this));
        if (!owner || !owner.HasComponent<VoxelWorldComponent>())
            return options;
        const auto& component = owner.GetComponent<VoxelWorldComponent>();
        options.LoosePieces = component.FallingPieces;
        options.PieceLimits.MaxVoxels = static_cast<uint32_t>(std::max(component.MaxPieceVoxels, 1));
        options.PieceLimits.MaxReach = static_cast<int32_t>(std::lround(std::max(component.MaxPieceReach, 0.0f) / std::max(component.VoxelSize, 0.001f)));
        return options;
    }

    void Scene::SpawnVoxelPieces(const std::vector<Voxel::LoosePiece>& pieces)
    {
        if (pieces.empty() || !m_IsRunning || !m_VoxelWorld || !m_VoxelWorld->IsReady() || m_VoxelWorldEntity < 0)
            return;
        const double voxelUnits = static_cast<double>(WorldUnits::FromMeters(m_VoxelWorld->Desc().VoxelSize));
        for (const Voxel::LoosePiece& piece : pieces)
        {
            if (piece.Voxels.empty())
                continue;
            // A client whose copy of the server's piece came first (the snapshot before the edit's message): nothing to predict.
            if (m_NetMode == NetMode::Client)
            {
                const uint64_t key = Voxel::PieceKey(piece);
                bool arrived = false;
                for (auto handle : GetAllEntitiesWith<VoxelPieceComponent>())
                {
                    const auto& existing = m_Registry.get<VoxelPieceComponent>(handle);
                    arrived = arrived || (!existing.Predicted && existing.Key == key);
                }
                if (arrived)
                    continue;
            }
            // Its own voxels, local from its lowest corner; the entity at its middle.
            std::vector<glm::ivec3> local;
            local.reserve(piece.Voxels.size());
            for (const glm::ivec3& v : piece.Voxels)
                local.push_back(v - piece.Min);
            NOX_PROFILE_SCOPE("Voxel Piece Spawn");
            std::shared_ptr<Voxel::VoxelWorld> grid = Voxel::MakePieceWorld(local, piece.Materials, m_VoxelWorld->World()->Settings());
            const glm::dvec3 center = glm::dvec3(piece.Max - piece.Min + glm::ivec3(1)) * 0.5;
            TransformComponent transform;
            transform.Translation = (glm::dvec3(piece.Min) + center) * voxelUnits;
            if (Entity entity = SpawnVoxelPiece(std::move(grid), center, transform, Voxel::PieceKey(piece), 0, true))
            {
                NOX_CORE_INFO("Voxel World: a piece of {} voxels fell{}", piece.Voxels.size(),
                              m_NetMode == NetMode::Client ? " -- shown until the server's arrives" : m_NetMode == NetMode::Server ? " -- replicated" : "");
            }
        }
    }

    Entity Scene::SpawnVoxelPiece(std::shared_ptr<Voxel::VoxelWorld> grid, const glm::dvec3& center, const TransformComponent& transform,
                                  uint64_t key, UUID id, bool later)
    {
        Entity owner(static_cast<entt::entity>(m_VoxelWorldEntity), this);
        const VoxelWorldComponent* component = owner && owner.HasComponent<VoxelWorldComponent>() ? &owner.GetComponent<VoxelWorldComponent>() : nullptr;
        const AssetHandle mesh = DynamicMeshes::Create();
        if (mesh == 0)
            return {};
        Entity entity = id != 0 ? CreateEntityWithUUID(id, "Voxel Piece") : CreateEntity("Voxel Piece");
        entity.GetComponent<TransformComponent>() = transform;
        auto& drawn = entity.AddComponent<MeshComponent>();
        drawn.Mesh = mesh;
        drawn.SubmeshCount = UINT32_MAX; // (a section per part and look: all of them)
        auto& body = entity.AddComponent<RigidBody3DComponent>();
        body.Type = RigidBody3DComponent::BodyType::Dynamic;
        auto& piece = entity.AddComponent<VoxelPieceComponent>();
        piece.Mesh = mesh;
        piece.Grid = std::move(grid);
        piece.Grid->SetLeaves(m_VoxelWorld->World()->LeavesShared());
        piece.Grid->SetClear(m_VoxelWorld->World()->ClearShared());
        piece.Center = center;
        piece.Lifetime = component ? std::max(component->PieceLifetime, 0.0f) : 30.0f;
        piece.Key = key;
        // Multiplayer: the server's pieces are replicated (their motion through the physics replication, their voxels as a property);
        // a client's own are predictions until the server's arrive (SpawnReplicatedVoxelPiece makes those, with the server's id).
        // Always relevant: a piece is part of the voxel world, whose edits reach every player wherever it is (and a player need not
        // own a replicated entity for the cull distance to measure from -- Voxel.nox's players own none).
        if (m_NetMode == NetMode::Server)
            entity.AddComponent<NetworkIdentityComponent>().AlwaysRelevant = true;
        else if (m_NetMode == NetMode::Client && id == 0)
        {
            piece.Predicted = true;
            piece.Lifetime = PredictedPieceSeconds;
        }
        if (later)
        {
            std::vector<glm::ivec3> voxels;
            Voxel::PieceVoxels(*piece.Grid, voxels);
            piece.Voxels = static_cast<uint32_t>(voxels.size());
            ++piece.ContentVersion;
            BuildVoxelPieceLater(entity);
        }
        else if (!RebuildVoxelPiece(entity))
        {
            DestroyEntity(entity); // (its mesh goes with it: OnVoxelPieceDestroyed)
            return {};
        }
        return entity;
    }

    void Scene::UpdateVoxelPieces(float deltaTime)
    {
        if (!m_IsRunning || !m_VoxelWorld || !m_VoxelWorld->IsReady())
            return;
        Entity owner(static_cast<entt::entity>(m_VoxelWorldEntity), this);
        const VoxelWorldComponent* component = m_VoxelWorldEntity >= 0 && owner && owner.HasComponent<VoxelWorldComponent>() ? &owner.GetComponent<VoxelWorldComponent>() : nullptr;
        const bool settle = component && component->PiecesSettle && m_NetMode != NetMode::Client && m_Physics3DScene; // (a client: the server settles)
        const float settleSeconds = component ? std::max(component->PieceSettleSeconds, 0.1f) : 2.0f;
        const float step = std::clamp(deltaTime, 0.0f, 0.1f);
        std::vector<Entity> expired, resting;
        for (auto handle : GetAllEntitiesWith<VoxelPieceComponent>())
        {
            auto& piece = m_Registry.get<VoxelPieceComponent>(handle);
            piece.Age += step;
            if (settle && !piece.Predicted)
            {
                IPhysics3DScene::BodyNetState body;
                const bool asleep = m_Physics3DScene->GetBodyNetState(Entity(handle, this), body) && body.Sleeping;
                piece.RestSeconds = asleep ? piece.RestSeconds + step : 0.0f;
                if (piece.RestSeconds >= settleSeconds)
                {
                    resting.emplace_back(handle, this);
                    continue;
                }
            }
            if (piece.Lifetime > 0.0f && piece.Age > piece.Lifetime)
                expired.emplace_back(handle, this);
        }
        for (Entity entity : resting)
        {
            if (SettleVoxelPiece(entity))
                DestroyEntity(entity); // (its voxels are the world's now; its mesh goes with it)
            else
                entity.GetComponent<VoxelPieceComponent>().RestSeconds = settleSeconds * 0.5f; // (tried again in a moment: resting on another piece)
        }
        for (Entity entity : expired)
        {
            const auto& piece = entity.GetComponent<VoxelPieceComponent>();
            if (piece.Predicted)
                NOX_CORE_INFO("Voxel World: the server's copy of a fallen piece did not arrive in {:.0f} s: this client's copy is removed",
                              PredictedPieceSeconds);
            else
                NOX_CORE_INFO("Voxel World: a fallen piece's Piece Lifetime ended ({:.0f} s after it fell): removed ({} voxels)", piece.Lifetime,
                              piece.Voxels);
            DestroyEntity(entity); // (its mesh goes with it)
        }
    }

    bool Scene::SettleVoxelPiece(Entity entity)
    {
        const auto& piece = entity.GetComponent<VoxelPieceComponent>();
        if (!piece.Grid)
            return false;
        NOX_PROFILE_SCOPE("Voxel Piece Settle");
        // Where its voxels lie in the world (a turned piece filled into the grid as it lies), into air, and wood into
        // the leaves it fell through.
        const std::vector<std::pair<glm::ivec3, Voxel::MaterialId>> covered = Voxel::PieceToWorldVoxels(*piece.Grid, VoxelPieceToWorldVoxels(entity));
        const Voxel::VoxelWorld& world = *m_VoxelWorld->World();
        auto key = [](const glm::ivec3& v)
        {
            return (static_cast<uint64_t>(static_cast<uint32_t>(v.x + (1 << 20)) & 0x1FFFFF) << 42) |
                   (static_cast<uint64_t>(static_cast<uint32_t>(v.y + (1 << 20)) & 0x1FFFFF) << 21) |
                   static_cast<uint64_t>(static_cast<uint32_t>(v.z + (1 << 20)) & 0x1FFFFF);
        };
        std::unordered_set<uint64_t> own;
        std::vector<std::pair<glm::ivec3, uint16_t>> placed;
        for (const auto& [voxel, material] : covered)
            if (const Voxel::MaterialId there = world.GetVoxel(voxel); there == Voxel::Air || (world.IsLeaf(there) && !world.IsLeaf(material)))
            {
                placed.emplace_back(voxel, material);
                own.insert(key(voxel));
            }
        // It must stand on the world (a voxel of the world under one of its own, no leaf): one lying on another piece waits for that one.
        bool supported = false;
        for (const auto& [voxel, material] : placed)
        {
            const glm::ivec3 below = voxel - glm::ivec3(0, 1, 0);
            if (const Voxel::MaterialId there = world.GetVoxel(below); !own.contains(key(below)) && there != Voxel::Air && !world.IsLeaf(there))
            {
                supported = true;
                break;
            }
        }
        if (placed.empty() || !supported)
            return false;
        if (m_VoxelPlaceHandler)
            m_VoxelPlaceHandler(placed); // (a multiplayer server: placed and sent to every client)
        else
        {
            MakeVoxelWorldEditable(false);
            glm::ivec3 lo, hi;
            const Voxel::VoxelSceneWorld::EditResult result = m_VoxelWorld->SetVoxels(placed, lo, hi);
            if (!result.Brush.ChangedChunks.empty() || !result.Brush.LoadedChunks.empty())
                OnVoxelWorldEdited(result.Brush.ChangedChunks, result.Brush.LoadedChunks, lo, hi, nullptr);
        }
        NOX_CORE_INFO("Voxel World: a fallen piece settled into the world ({} voxels placed, the piece had {})", placed.size(), piece.Voxels);
        return true;
    }

    void Scene::OnVoxelPieceDestroyed(entt::registry& registry, entt::entity handle)
    {
        // However a piece goes (its lifetime, dug away, the server removed it, the scene ends): its mesh goes too.
        const VoxelPieceComponent& piece = registry.get<VoxelPieceComponent>(handle);
        if (piece.Mesh != 0)
            DynamicMeshes::Destroy(piece.Mesh);
    }

    Entity Scene::SpawnReplicatedVoxelPiece(UUID id, std::span<const uint8_t> content, const TransformComponent& transform)
    {
        if (!m_VoxelWorld || !m_VoxelWorld->IsReady())
            return {};
        std::shared_ptr<Voxel::VoxelWorld> grid;
        uint64_t key = 0;
        glm::dvec3 center(0.0);
        std::string error;
        if (!Voxel::DecodePiece(content, m_VoxelWorld->World()->Settings(), grid, key, center, error))
        {
            NOX_CORE_ERROR("Voxel World: the server's piece {} could not be read: {}", static_cast<uint64_t>(id), error);
            return {};
        }
        // The client's own copy of it (predicted from the same dig): replaced by the server's.
        std::vector<Entity> predicted;
        if (key != 0)
            for (auto handle : GetAllEntitiesWith<VoxelPieceComponent>())
            {
                const auto& piece = m_Registry.get<VoxelPieceComponent>(handle);
                if (piece.Predicted && piece.Key == key)
                    predicted.emplace_back(handle, this);
            }
        for (Entity entity : predicted)
            DestroyEntity(entity);
        Entity entity = SpawnVoxelPiece(std::move(grid), center, transform, key, id, true);
        if (!entity)
            return {};
        entity.AddComponent<NetworkIdentityComponent>().AlwaysRelevant = true;
        entity.GetComponent<VoxelPieceComponent>().Lifetime = 0.0f; // (the server removes it)
        NOX_CORE_INFO("Voxel World: the server's piece arrived ({} voxels){}", entity.GetComponent<VoxelPieceComponent>().Voxels,
                      predicted.empty() ? "" : " -- it replaces this client's copy");
        return entity;
    }

    bool Scene::SetVoxelPieceContent(Entity entity, std::span<const uint8_t> content)
    {
        if (!entity || !entity.HasComponent<VoxelPieceComponent>() || !m_VoxelWorld || !m_VoxelWorld->IsReady())
            return false;
        std::shared_ptr<Voxel::VoxelWorld> grid;
        uint64_t key = 0;
        glm::dvec3 center(0.0);
        std::string error;
        if (!Voxel::DecodePiece(content, m_VoxelWorld->World()->Settings(), grid, key, center, error))
        {
            NOX_CORE_ERROR("Voxel World: the server's piece {} could not be read: {}", static_cast<uint64_t>(entity.GetUUID()), error);
            return false;
        }
        FinishVoxelPiece(entity);
        auto& piece = entity.GetComponent<VoxelPieceComponent>();
        piece.Grid = std::move(grid);
        piece.Grid->SetLeaves(m_VoxelWorld->World()->LeavesShared());
        piece.Grid->SetClear(m_VoxelWorld->World()->ClearShared());
        piece.Center = center;
        glm::vec3 linear(0.0f), angular(0.0f);
        if (m_Physics3DScene)
        {
            linear = m_Physics3DScene->GetLinearVelocity(entity);
            angular = m_Physics3DScene->GetAngularVelocity(entity);
        }
        if (!RebuildVoxelPiece(entity))
            return false; // (empty: the server removes it)
        m_PieceMotion[entity.GetUUID()] = { linear, angular };
        return true;
    }

    bool Scene::RebuildVoxelPiece(Entity entity)
    {
        const auto& piece = entity.GetComponent<VoxelPieceComponent>();
        if (!piece.Grid || !m_VoxelWorld)
            return false;
        VoxelPieceBuild build = BuildVoxelPiece(*piece.Grid, piece.Center, *m_VoxelWorld);
        if (build.Voxels == 0)
            return false;
        ApplyVoxelPieceBuild(entity, std::move(build));
        ++entity.GetComponent<VoxelPieceComponent>().ContentVersion; // (the server sends its voxels again)
        // Its body made (again) with the next physics sync -- unless it waits for the ground it came from.
        if (!m_VoxelEditShapes || std::ranges::none_of(m_VoxelEditShapes->Pieces, [&](const VoxelEditShapes::Piece& held) { return held.Id == entity.GetUUID(); }))
            m_PendingPhysics3D.insert(entity.GetUUID());
        return true;
    }

    void Scene::ApplyVoxelPieceBuild(Entity entity, VoxelPieceBuild&& build)
    {
        NOX_PROFILE_SCOPE("Voxel Piece Mesh");
        auto& piece = entity.GetComponent<VoxelPieceComponent>();
        for (size_t i = 0; i < build.Sections.size(); ++i)
            if (build.Textures[i] != 0 && AssetManager::IsAssetHandleValid(build.Textures[i]))
                build.Sections[i].Material.BaseColorTexturePath = AssetManager::GetMetadata(build.Textures[i]).FilePath.generic_string();
        DynamicMeshes::SetSections(piece.Mesh, build.Sections, build.Meshes);
        piece.Boxes = std::move(build.Boxes);
        piece.Voxels = build.Voxels;
        entity.GetComponent<RigidBody3DComponent>().Mass = build.Mass;
    }

    Scene::VoxelPieceBuild Scene::BuildVoxelPiece(const Voxel::VoxelWorld& grid, const glm::dvec3& center, const Voxel::VoxelSceneWorld& world)
    {
        NOX_PROFILE_SCOPE("Voxel Piece Build");
        std::vector<glm::ivec3> voxels;
        std::vector<Voxel::MaterialId> materials;
        Voxel::PieceVoxels(grid, voxels, &materials);
        VoxelPieceBuild build;
        build.Voxels = static_cast<uint32_t>(voxels.size());
        if (voxels.empty())
            return build;
        const double voxelUnits = static_cast<double>(WorldUnits::FromMeters(world.Desc().VoxelSize));
        const double voxelMeters = world.Desc().VoxelSize;
        glm::ivec3 lo = voxels.front(), hi = voxels.front();
        for (const glm::ivec3& v : voxels)
        {
            lo = glm::min(lo, v);
            hi = glm::max(hi, v);
        }
        // Its look: meshed as the chunk meshes are (greedy, watertight, corner occlusion), local voxels -> the entity's space.
        std::vector<std::tuple<glm::ivec3, glm::ivec3, std::vector<Voxel::VoxelQuad>>> parts;
        Voxel::VoxelCornerSet corners;
        for (int32_t cz = Voxel::ChunkOf(lo).z; cz <= Voxel::ChunkOf(hi).z; ++cz)
            for (int32_t cy = Voxel::ChunkOf(lo).y; cy <= Voxel::ChunkOf(hi).y; ++cy)
                for (int32_t cx = Voxel::ChunkOf(lo).x; cx <= Voxel::ChunkOf(hi).x; ++cx)
                    for (int p = 0; p < 8; ++p)
                    {
                        const glm::ivec3 chunk(cx, cy, cz), part(p & 1, (p >> 1) & 1, (p >> 2) & 1);
                        const glm::ivec3 origin = Voxel::PartOrigin(chunk, part);
                        if (glm::any(glm::greaterThan(origin, hi)) || glm::any(glm::lessThan(origin + glm::ivec3(Voxel::MeshPartSize - 1), lo)))
                            continue;
                        parts.emplace_back(chunk, part, std::vector<Voxel::VoxelQuad>{});
                    }
        // (Its parts on worker threads: a large tree is a dozen of them.)
        Voxel::VoxelParallelFor(parts.size(), Voxel::VoxelBuildThreads(), [&](size_t i)
        {
            auto& [chunk, part, quads] = parts[i];
            Voxel::MeshChunkPart(grid, chunk, part, quads, true);
        });
        std::erase_if(parts, [](const auto& part) { return std::get<2>(part).empty(); });
        for (const auto& [chunk, part, quads] : parts)
            corners.Add(chunk, part, quads);
        std::vector<Voxel::VoxelPartMesh> meshes(parts.size());
        Voxel::VoxelParallelFor(parts.size(), Voxel::VoxelBuildThreads(), [&](size_t i)
        {
            const auto& [chunk, part, quads] = parts[i];
            meshes[i] = Voxel::BuildPartMesh(quads, world.MaterialTable(), static_cast<float>(voxelUnits), Voxel::PartOrigin(chunk, part),
                                             glm::ivec3(0), &corners, 1.0f, world.Desc().CornerOcclusion);
            // The world's traced occlusion too: a tree keeps its shade when it is cut and falls.
            const float traced = world.Desc().TracedOcclusion;
            const float reach = world.Desc().OcclusionDistance / world.Desc().VoxelSize;
            if (traced > 0.0f)
                for (Voxel::VoxelMeshSurface& surface : meshes[i].Surfaces)
                    for (size_t v = 0; v < surface.Positions.size(); ++v)
                    {
                        const glm::vec3& normal = surface.Normals[v];
                        const int d = std::abs(normal.x) > 0.5f ? 0 : std::abs(normal.y) > 0.5f ? 1 : 2;
                        const uint8_t face = static_cast<uint8_t>(d * 2 + (normal[d] < 0.0f ? 1 : 0));
                        const glm::vec3 point = glm::round(surface.Positions[v] / static_cast<float>(voxelUnits) * 2.0f) * 0.5f; // (half voxels: the fans' centres)
                        surface.Colors[v].a *= 1.0f - traced * (1.0f - Voxel::VoxelCornerOpenness(grid, point, face, reach));
                    }
        });
        // One section per part and look (block texture, roughness, metallic, emission) -- the chunk meshes' surfaces, so a piece has the
        // world's block textures and corner shading.
        const glm::vec3 shift = glm::vec3(-center * voxelUnits);
        for (Voxel::VoxelPartMesh& mesh : meshes)
            for (Voxel::VoxelMeshSurface& surface : mesh.Surfaces)
            {
                DynamicMeshes::Section& section = build.Sections.emplace_back();
                build.Textures.push_back(surface.Texture);
                section.Material.Name = "Voxel Piece";
                section.Material.BaseColorFactor = glm::vec4(1.0f); // (the colour is the vertices')
                section.Material.RoughnessFactor = std::clamp(surface.Roughness, 0.0f, 1.0f);
                section.Material.MetallicFactor = std::clamp(surface.Metallic, 0.0f, 1.0f);
                section.Material.EmissiveFactor = surface.Emission;
                VoxelChunkMeshes::ApplyGlass(section.Material, surface);
                section.Positions = std::move(surface.Positions);
                for (glm::vec3& position : section.Positions)
                    position += shift;
                section.Normals = std::move(surface.Normals);
                section.Colors = std::move(surface.Colors);
                section.UVs = std::move(surface.UVs);
                section.UVs.resize(section.Positions.size(), glm::vec2(0.0f));
                section.Indices = std::move(surface.Indices);
            }
        build.Meshes.resize(build.Sections.size());
        Voxel::VoxelParallelFor(build.Meshes.size(), Voxel::VoxelBuildThreads(), [&](size_t i) { build.Meshes[i] = DynamicMeshes::BuildSection(build.Sections[i], true, true); });
        // Its collider: the voxels merged into boxes (the exact shape; leaves in lumps of 40 cm); its mass from its voxels (rock: 2 t/m^3).
        std::vector<glm::ivec3> wood, leaves;
        for (size_t i = 0; i < voxels.size(); ++i)
            (grid.IsLeaf(materials[i]) ? leaves : wood).push_back(voxels[i]);
        const int32_t lump = std::max(1, static_cast<int32_t>(std::lround(0.4 / voxelMeters)));
        for (const std::vector<glm::ivec3>* part : { &wood, &leaves })
            for (const Voxel::VoxelBox& box : part == &leaves ? Voxel::LeafLumps(*part, lump) : Voxel::MergeIntoBoxes(*part))
            {
                const glm::dvec3 boxLo(box.Min), boxHi(glm::dvec3(box.Max) + glm::dvec3(1.0));
                build.Boxes.push_back({ glm::vec3(((boxLo + boxHi) * 0.5 - center) * voxelUnits), glm::vec3((boxHi - boxLo) * 0.5 * voxelUnits), part == &leaves });
            }
        build.Mass = static_cast<float>(std::clamp(voxels.size() * voxelMeters * voxelMeters * voxelMeters * 2000.0, 1.0, 1.0e7));
        return build;
    }

    glm::dmat4 Scene::VoxelPieceToWorldVoxels(Entity entity) const
    {
        // Local voxel point p -> world voxel point: (p - Center) x voxel size through the entity's transform, back into voxels.
        const auto& piece = entity.GetComponent<VoxelPieceComponent>();
        const double voxelUnits = static_cast<double>(WorldUnits::FromMeters(m_VoxelWorld->Desc().VoxelSize));
        const glm::dmat4 world = entity.GetComponent<TransformComponent>().GetTransform(); // (a piece has no parent: its own transform is its world)
        return glm::scale(glm::dmat4(1.0), glm::dvec3(1.0 / voxelUnits)) * world * glm::scale(glm::dmat4(1.0), glm::dvec3(voxelUnits)) *
               glm::translate(glm::dmat4(1.0), -piece.Center);
    }

    uint64_t Scene::DigVoxelPieces(const Voxel::VoxelBrush& brush, std::vector<std::pair<uint16_t, uint32_t>>& removed)
    {
        // (A multiplayer client digs no piece itself: the server digs its pieces and sends their new voxels to every client.)
        if (!m_IsRunning || !m_VoxelWorld || !m_VoxelWorld->IsReady() || m_NetMode == NetMode::Client)
            return 0;
        const double voxelUnits = static_cast<double>(WorldUnits::FromMeters(m_VoxelWorld->Desc().VoxelSize));
        const glm::dvec3 brushCenter = glm::dvec3(brush.Center) / static_cast<double>(Voxel::VoxelBrush::FixedOne); // world voxels
        const double brushReach = glm::length(glm::dvec3(brush.MaxVoxel() - brush.MinVoxel() + glm::ivec3(1))) * 0.5;
        std::vector<Entity> pieces;
        for (auto handle : GetAllEntitiesWith<VoxelPieceComponent>())
            pieces.emplace_back(handle, this);
        uint64_t total = 0;
        std::vector<std::pair<glm::ivec3, Voxel::MaterialId>> samples;
        for (Entity entity : pieces)
        {
            auto& piece = entity.GetComponent<VoxelPieceComponent>();
            if (!piece.Grid)
                continue;
            // (far away: not tested -- the piece's centre within the brush's reach and the piece's size)
            const glm::dvec3 position = entity.GetComponent<TransformComponent>().Translation / voxelUnits;
            if (glm::length(position - brushCenter) > brushReach + glm::length(piece.Center) * 2.0 + 2.0)
                continue;
            FinishVoxelPiece(entity);
            const Voxel::PieceDigResult dug = Voxel::DigPiece(*piece.Grid, brush, VoxelPieceToWorldVoxels(entity));
            if (dug.Removed == 0)
                continue;
            total += dug.Removed;
            for (const auto& [material, count] : dug.RemovedByMaterial)
            {
                auto found = std::find_if(removed.begin(), removed.end(), [material](const auto& r) { return r.first == material; });
                if (found == removed.end())
                    removed.emplace_back(material, count);
                else
                    found->second += count;
            }
            samples.insert(samples.end(), dug.Samples.begin(), dug.Samples.end());
            // Its motion before the body is made again.
            glm::vec3 linear(0.0f), angular(0.0f);
            if (m_Physics3DScene)
            {
                linear = m_Physics3DScene->GetLinearVelocity(entity);
                angular = m_Physics3DScene->GetAngularVelocity(entity);
            }
            // Cut in pieces: the largest stays this entity, every other group a piece of its own in the same place, moving the same.
            // (What the loop needs is copied first: a new piece's component can move this one's in the component storage.)
            const std::shared_ptr<Voxel::VoxelWorld> ownGrid = piece.Grid;
            const glm::dvec3 ownCenter = piece.Center;
            const float ownAge = piece.Age;
            const std::vector<std::vector<glm::ivec3>> groups = Voxel::ConnectedGroups(*ownGrid);
            const TransformComponent transform = entity.GetComponent<TransformComponent>();
            for (size_t g = 1; g < groups.size(); ++g)
            {
                std::vector<Voxel::MaterialId> materials;
                materials.reserve(groups[g].size());
                for (const glm::ivec3& v : groups[g])
                {
                    materials.push_back(ownGrid->GetVoxel(v));
                    ownGrid->SetVoxel(v, Voxel::Air);
                }
                std::shared_ptr<Voxel::VoxelWorld> grid = Voxel::MakePieceWorld(groups[g], materials, m_VoxelWorld->World()->Settings());
                if (Entity split = SpawnVoxelPiece(std::move(grid), ownCenter, transform))
                {
                    split.GetComponent<VoxelPieceComponent>().Age = ownAge;
                    m_PieceMotion[split.GetUUID()] = { linear, angular };
                }
            }
            if (!RebuildVoxelPiece(entity))
            {
                NOX_CORE_INFO("Voxel World: a fallen piece was dug away ({} voxels)", dug.Removed);
                DestroyEntity(entity); // (dug away; its mesh goes with it)
                continue;
            }
            m_PieceMotion[entity.GetUUID()] = { linear, angular };
            const VoxelPieceComponent& rebuilt = entity.GetComponent<VoxelPieceComponent>();
            if (groups.size() > 1)
                NOX_CORE_INFO("Voxel World: a fallen piece dug ({} voxels) split in {}: {} voxels stay, {} fall on their own", dug.Removed, groups.size(),
                              rebuilt.Voxels, groups.size() - 1);
            else
                NOX_CORE_INFO("Voxel World: a fallen piece dug: {} voxels removed, {} left ({} boxes)", dug.Removed, rebuilt.Voxels, rebuilt.Boxes.size());
        }
        // The pieces' debris, as a dig's.
        if (!samples.empty() && m_renderer)
        {
            if (!m_VoxelDebris)
                m_VoxelDebris = std::make_unique<Voxel::VoxelDebris>();
            m_VoxelDebris->Spawn(samples, total, brushCenter, m_VoxelWorld->MaterialTable(), 1.0f / m_VoxelWorld->Desc().VoxelSize);
        }
        std::sort(removed.begin(), removed.end());
        return total;
    }

    bool Scene::RaycastVoxelPieces(const glm::dvec3& origin, const glm::vec3& direction, double maxDistance, VoxelPieceHit& hit)
    {
        if (!m_VoxelWorld || !m_VoxelWorld->IsReady() || glm::length(direction) < 1e-6f)
            return false;
        const double voxelUnits = static_cast<double>(WorldUnits::FromMeters(m_VoxelWorld->Desc().VoxelSize));
        const glm::dvec3 unit = glm::normalize(glm::dvec3(direction));
        bool found = false;
        for (auto handle : GetAllEntitiesWith<VoxelPieceComponent>())
        {
            Entity entity(handle, this);
            const auto& piece = entity.GetComponent<VoxelPieceComponent>();
            if (!piece.Grid)
                continue;
            // (in world voxels: a rotation and a move, lengths stay)
            const Voxel::PieceRayHit h = Voxel::RaycastPiece(*piece.Grid, VoxelPieceToWorldVoxels(entity), origin / voxelUnits, unit,
                                                             (found ? hit.Distance : maxDistance) / voxelUnits);
            if (!h.Found)
                continue;
            found = true;
            hit.Distance = h.Distance * voxelUnits;
            hit.Point = origin + unit * hit.Distance;
            hit.Normal = glm::vec3(h.Normal);
            hit.VoxelCenter = h.VoxelCenter * voxelUnits;
            hit.Material = h.Material;
            hit.Piece = entity.GetUUID();
        }
        return found;
    }

    void Scene::MakeVoxelWorldEditable(bool editsLogged)
    {
        // A chunk-mesh build still reading the world finishes before it is edited.
        for (const std::shared_ptr<VoxelChunkMeshes>& meshes : { m_VoxelChunkMeshes, m_VoxelGlass })
            if (meshes)
                meshes->WaitForBuild();
        // The first edit: this scene's own copy (the world it was handed -- the editor's, which Play started from, or one the world cache
        // holds for other scenes -- stays as it was), and of its collision.
        if (m_VoxelWorldEditable || !m_VoxelWorld)
            return;
        if (m_VoxelCollision)
            while (!m_VoxelCollision->IsReady())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::shared_ptr<Voxel::VoxelSceneWorld> copy = m_VoxelWorld->CloneForEditing();
        if (m_VoxelCollision)
        {
            std::shared_ptr<Voxel::VoxelCollision> collisionCopy = m_VoxelCollision->CloneFor(copy);
            if (m_VoxelCollisionInPhysics == m_VoxelCollision)
                m_VoxelCollisionInPhysics = collisionCopy; // (the same triangles: the bodies stay)
            m_VoxelCollision = collisionCopy;
        }
        m_VoxelWorld = copy;
        m_VoxelWorldEditable = true;
        m_VoxelWorldEditsLogged = editsLogged;
        // The chunk meshes follow (VX5 part 4): shared with the scene Play started from, this scene takes its own copy (sharing the parts
        // it does not change); either way they are the copy's world's now -- no build.
        for (std::shared_ptr<VoxelChunkMeshes>* own : { &m_VoxelChunkMeshes, &m_VoxelGlass })
        {
            if (!*own)
                continue;
            if (own->use_count() > 1)
            {
                std::shared_ptr<VoxelChunkMeshes> meshes = (*own)->CloneForEditing(m_renderer);
                *own = meshes ? meshes : std::make_shared<VoxelChunkMeshes>();
            }
            (*own)->AdoptWorld(m_VoxelWorld);
        }
    }

    bool Scene::ApplyEditorVoxelBrush(const glm::dvec3& rayOrigin, const glm::vec3& rayDirection, int operation, int shape, float size, float noise,
                                      const std::string& material, uint32_t seed, std::string& message)
    {
        if (m_IsRunning)
        {
            message = "the Voxel Brush edits the scene being edited, not Play";
            return false;
        }
        if (!m_VoxelWorld || !m_VoxelWorld->IsReady() || m_VoxelWorldEntity < 0 || m_VoxelWorldBuilding)
        {
            message = m_VoxelWorldBuilding ? "the voxel world is still being built" : "the scene has no voxel world";
            return false;
        }
        Entity owner(static_cast<entt::entity>(m_VoxelWorldEntity), this);
        if (!owner || !owner.HasComponent<VoxelWorldComponent>())
        {
            message = "the scene has no voxel world";
            return false;
        }
        // The world's collision reads it on a worker thread while it builds: edits wait for it (MakeVoxelWorldEditable does).
        MakeVoxelWorldEditable(true);

        // Where the ray meets the voxels (walked voxel by voxel).
        const double voxelSize = WorldUnits::FromMeters(m_VoxelWorld->Desc().VoxelSize);
        const glm::dvec3 start = rayOrigin / voxelSize;
        const glm::dvec3 cell = glm::floor(start);
        const glm::vec3 direction = glm::normalize(rayDirection);
        const Voxel::Gpu::Hit hit = Voxel::Gpu::TraceReference(*m_VoxelWorld->World(), glm::ivec3(cell), glm::vec3(start - cell), direction,
                                                               static_cast<float>(WorldUnits::FromMeters(1000.0f) / voxelSize));
        if (!hit.Found)
        {
            message = "nothing under the pointer (within 1 km)";
            return false;
        }
        static constexpr glm::vec3 normals[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        const glm::dvec3 normal(hit.Face >= 0 && hit.Face < 6 ? normals[hit.Face] : -direction);
        const glm::dvec3 point = cell + glm::dvec3(start - cell) + glm::dvec3(direction) * static_cast<double>(hit.T); // voxels
        const double extent = std::max(static_cast<double>(size), 0.0) / voxelSize;
        const auto op = static_cast<Voxel::BrushOperation>(std::clamp(operation, 0, 2));
        const glm::dvec3 center = op == Voxel::BrushOperation::Add ? point + normal * extent : point;
        Voxel::MaterialId id = Voxel::Air;
        if (op != Voxel::BrushOperation::Subtract)
        {
            id = m_VoxelWorld->MaterialTable().Find(material);
            if (id == Voxel::Air)
            {
                message = "no voxel material '" + material + "'";
                return false;
            }
        }
        const double noiseVoxels = std::max(static_cast<double>(noise), 0.0) / voxelSize;
        Voxel::VoxelBrush brush;
        switch (std::clamp(shape, 0, 2))
        {
        case 1: brush = Voxel::VoxelBrush::Box(center, glm::dvec3(extent), op, id, noiseVoxels, seed); break;
        case 2: brush = Voxel::VoxelBrush::Cylinder(center, extent, extent, op, id, noiseVoxels, seed); break;
        default: brush = Voxel::VoxelBrush::Sphere(center, extent, op, id, noiseVoxels, seed); break;
        }

        // Applied in place (the editor's world is the scene's own), the collision follows, and the edit goes into the component's log
        // -- compacted into chunk snapshots when the log outgrows them -- which the world's description then says it holds (no rebuild).
        const Voxel::VoxelSceneWorld::EditResult edit = m_VoxelWorld->Apply(brush);
        if (edit.Brush.ChangedVoxels == 0 && edit.Brush.LoadedChunks.empty())
        {
            message = "the brush changed nothing there";
            return false;
        }
        OnVoxelWorldEdited(edit.Brush.ChangedChunks, edit.Brush.LoadedChunks, brush.MinVoxel(), brush.MaxVoxel());
        VoxelWorldComponent& component = owner.GetComponent<VoxelWorldComponent>();
        std::shared_ptr<const Voxel::VoxelEdits> edits = component.Edits;
        if (!edits)
            edits = std::make_shared<const Voxel::VoxelEdits>(
                Voxel::VoxelEdits{ m_VoxelWorld->GeneratorHash(), m_VoxelWorld->Desc().Seed, m_VoxelWorld->Desc().VoxelSize });
        edits = edits->With(brush, op == Voxel::BrushOperation::Subtract ? std::string() : material);
        // (Now and then: compacting encodes every edited chunk -- in an endless world also those streamed out, from their kept encodings.)
        if (edits->Edits.size() % 256 == 0)
        {
            std::vector<glm::ivec3> touched = m_VoxelWorld->EditedChunks();
            const std::vector<glm::ivec3> kept = m_VoxelWorld->RetainedChunks();
            touched.insert(touched.end(), kept.begin(), kept.end());
            const Voxel::VoxelSceneWorld& world = *m_VoxelWorld;
            std::shared_ptr<const Voxel::VoxelEdits> compacted = edits->Compacted(*m_VoxelWorld->World(), touched,
                                                                                  [&world](const glm::ivec3& chunk) { return world.RetainedEncoding(chunk); });
            if (compacted->Encode().size() < edits->Encode().size())
                edits = std::move(compacted);
        }
        component.Edits = edits;
        m_VoxelWorld->SetAppliedEdits(edits);
        message = std::to_string(edit.Brush.ChangedVoxels) + " voxels";
        return true;
    }

    void Scene::SubmitVoxelWorld()
    {
        if (!m_renderer)
            return;
        // (Every frame says which world, or none: the renderer keeps the last. None until the first build is ready.)
        Renderer::VoxelWorldSubmission submission;
        // (Hidden by the Hierarchy's eye: none -- the renderer lets its buffers go and uploads them again when it is shown.)
        const bool hidden = m_VoxelWorldEntity >= 0 && m_Registry.valid(static_cast<entt::entity>(m_VoxelWorldEntity)) &&
                            m_Registry.all_of<EditorHiddenInHierarchyComponent>(static_cast<entt::entity>(m_VoxelWorldEntity));
        if (m_VoxelWorldEntity >= 0 && !hidden)
        {
            submission.World = m_VoxelWorld;
            submission.VoxelSizeWorldUnits = m_VoxelWorld ? WorldUnits::FromMeters(m_VoxelWorld->Desc().VoxelSize) : 10.0f;
            submission.EntityID = m_VoxelWorldEntity;
            submission.Streaming = m_VoxelWorld && m_VoxelWorld->Desc().Streaming;
        }
        m_renderer->SubmitVoxelWorld(submission);
    }

    void Scene::SubmitPostProcess()
    {
        if (!m_renderer)
            return;
        // After BeginScene: this frame's camera. Unbound volumes always apply; a bounded one while the camera is inside its box (in its
        // entity's space, as the Level Streaming and Audio Volumes test). The higher Priority lies over the lower by its Blend Weight (a
        // tie: the first found on top); under all of them are the renderer's own settings.
        const glm::dvec3 camera = m_renderer->GetCameraWorldPosition();
        std::vector<const PostProcessVolumeComponent*> volumes;
        auto view = m_Registry.view<WorldTransformComponent, PostProcessVolumeComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto handle : view)
        {
            const auto& volume = view.get<PostProcessVolumeComponent>(handle);
            if (!volume.Enabled || !(volume.BlendWeight > 0.0f))
                continue;
            if (!volume.Unbound)
            {
                const glm::dmat4 toLocal = glm::inverse(view.get<WorldTransformComponent>(handle).WorldMatrix);
                const glm::vec3 local = glm::vec3(toLocal * glm::dvec4(camera, 1.0));
                if (!glm::all(glm::lessThanEqual(glm::abs(local), volume.HalfExtents)))
                    continue;
            }
            volumes.push_back(&volume);
        }
        if (volumes.empty())
        {
            m_renderer->SetScenePostProcess(nullptr);
            return;
        }
        std::stable_sort(volumes.begin(), volumes.end(), [](const auto* a, const auto* b) { return a->Priority > b->Priority; });
        PostProcessSettings settings = std::as_const(*m_renderer).getPostEffects();
        for (auto it = volumes.rbegin(); it != volumes.rend(); ++it)
            settings = BlendPostProcess(settings, (*it)->Settings, (*it)->BlendWeight);
        m_renderer->SetScenePostProcess(&settings);
    }

    void Scene::SubmitParticles()
    {
        std::vector<AssetHandle>& missingAssets = m_MissingAssets.Local();
        std::vector<shaderio::GpuParticle> particles;
        auto view = m_Registry.view<ParticleEmitterComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (auto entity : view)
        {
            auto [emitter, world] = view.get<ParticleEmitterComponent, WorldTransformComponent>(entity);
            if (!emitter.GpuSimulated && emitter.Simulation.Particles.empty())
                continue;

            Renderer::ParticleBatchSettings settings;
            if (emitter.Texture != 0)
            {
                // Soft dots until the sheet has loaded (requested at the sync point).
                if (const Texture2D* texture = AssetManager::FindLoadedAsset<Texture2D>(emitter.Texture))
                    settings.TextureSlot = texture->GetDescriptorIndexSlot();
                else
                    missingAssets.push_back(emitter.Texture);
            }
            settings.FlipbookColumns = std::max(emitter.FlipbookColumns, 1u);
            settings.FlipbookRows = std::max(emitter.FlipbookRows, 1u);
            settings.Additive = emitter.Blend == ParticleBlend::Additive;
            settings.Lit = emitter.Lit;
            settings.Soft = emitter.SoftParticles;
            settings.SoftDistance = WorldUnits::FromMeters(std::max(emitter.SoftDistance, 0.0f));

            if (emitter.GpuSimulated)
            {
                const float unit = WorldUnits::PerMeter();
                const glm::dvec3 renderOrigin = m_renderer->GetRenderOrigin();
                glm::mat3 basis(glm::mat4(world.WorldMatrix));
                for (int col = 0; col < 3; ++col)
                {
                    const float len = glm::length(basis[col]);
                    if (len > 1e-6f)
                        basis[col] /= len;
                }
                shaderio::GpuVfxEmitterParams gpuParams{};
                gpuParams.origin = glm::vec3(glm::dvec3(world.WorldMatrix[3]) - renderOrigin);
                gpuParams.dt = m_FrameInput.StepAnimation ? std::min(m_FrameInput.Timestep, 0.1f) : 0.0f;
                gpuParams.basisX = basis[0];
                gpuParams.time = emitter.Simulation.Time;
                gpuParams.basisY = basis[1];
                gpuParams.spawnCount = m_FrameInput.StepAnimation ? emitter.Simulation.PendingGpuSpawnCount : 0u;
                gpuParams.basisZ = basis[2];
                gpuParams.maxParticles = std::max(emitter.MaxParticles, 64u);
                gpuParams.shape = static_cast<uint32_t>(emitter.Shape);
                gpuParams.coneAngleRad = glm::radians(emitter.ConeAngle);
                gpuParams.localSpace = emitter.LocalSpace ? 1u : 0u;
                gpuParams.shapeSize = emitter.ShapeSize * unit;
                gpuParams.gravity = emitter.Gravity * 9.81f * unit;
                gpuParams.velocity = emitter.Velocity * unit;
                gpuParams.drag = std::max(emitter.Drag, 0.0f);
                gpuParams.velocityRandom = emitter.VelocityRandom * unit;
                gpuParams.lifetimeMin = std::max(emitter.LifetimeMin, 0.01f);
                gpuParams.lifetimeMax = std::max(emitter.LifetimeMax, gpuParams.lifetimeMin);
                gpuParams.spinMinRad = glm::radians(emitter.SpinMin);
                gpuParams.spinMaxRad = glm::radians(emitter.SpinMax);
                gpuParams.sizeStart = std::max(emitter.SizeStart, 0.0f) * unit;
                gpuParams.sizeEnd = std::max(emitter.SizeEnd, 0.0f) * unit;
                gpuParams.sizeRandom = std::clamp(emitter.SizeRandom, 0.0f, 1.0f);
                gpuParams.intensity = std::max(emitter.Intensity, 0.0f);
                gpuParams.flipbookCols = settings.FlipbookColumns;
                gpuParams.flipbookRows = settings.FlipbookRows;
                gpuParams.flipbookFPS = std::max(emitter.FlipbookFPS, 0.0f);
                gpuParams.flipbookBlend = emitter.FlipbookBlend ? 1u : 0u;
                gpuParams.velocityStretch = emitter.AlignToVelocity ? std::max(emitter.VelocityStretch, 0.0f) / unit : -1.0f;
                gpuParams.colorStart = emitter.ColorStart;
                gpuParams.colorEnd = emitter.ColorEnd;

                // Step V2 Niagara-style GPU modules.
                uint32_t modFlags = 0u;
                if (emitter.CurlNoiseEnabled)
                {
                    modFlags |= shaderio::VFX_MOD_CURL_NOISE;
                    gpuParams.curlParams = glm::vec4(emitter.CurlNoiseStrength * unit,
                                                     emitter.CurlNoiseFrequency / std::max(unit, 1e-4f),
                                                     emitter.CurlNoiseScrollSpeed, 0.0f);
                }
                if (emitter.VortexEnabled)
                {
                    modFlags |= shaderio::VFX_MOD_VORTEX;
                    glm::vec3 axis = emitter.VortexAxis;
                    const float axisLen = glm::length(axis);
                    axis = axisLen > 1e-4f ? (axis / axisLen) : glm::vec3(0.0f, 1.0f, 0.0f);
                    if (!emitter.LocalSpace)
                        axis = glm::normalize(basis * axis);
                    gpuParams.vortexAxisAndStrength = glm::vec4(axis, emitter.VortexStrength * unit);
                    gpuParams.vortexParams = glm::vec4(emitter.VortexRadialPull * unit, emitter.VortexRadius * unit, 0.0f, 0.0f);
                }
                if (emitter.AttractorEnabled)
                {
                    modFlags |= shaderio::VFX_MOD_ATTRACTOR;
                    const glm::vec3 localOffset = emitter.AttractorOffset * unit;
                    const glm::vec3 target = emitter.LocalSpace
                        ? localOffset
                        : (gpuParams.origin + basis * localOffset);
                    gpuParams.attractorTargetAndStrength = glm::vec4(target, emitter.AttractorStrength * unit);
                    gpuParams.attractorParams = glm::vec4(emitter.AttractorRadius * unit, emitter.AttractorKillRadius * unit, 0.0f, 0.0f);
                }
                if (emitter.DepthCollisionEnabled)
                {
                    modFlags |= shaderio::VFX_MOD_DEPTH_COLLISION;
                    if (emitter.CollisionKillOnHit)
                        modFlags |= shaderio::VFX_MOD_KILL_ON_COLLIDE;
                    gpuParams.collisionParams = glm::vec4(std::clamp(emitter.CollisionRestitution, 0.0f, 1.0f),
                                                          std::clamp(emitter.CollisionFriction, 0.0f, 1.0f),
                                                          std::max(emitter.CollisionThickness, 0.02f) * unit, 0.0f);
                }
                if (emitter.Shape == ParticleShape::MeshSurface)
                {
                    modFlags |= shaderio::VFX_MOD_MESH_SURFACE;
                    gpuParams.collisionParams2.y = emitter.MeshSurfaceNormalSpeed * unit;
                }
                if (emitter.ColorOverLife.size() >= 2 || emitter.SizeOverLife.size() >= 2)
                {
                    modFlags |= shaderio::VFX_MOD_CURVES;
                    for (int k = 0; k < 16; ++k)
                    {
                        const float t = static_cast<float>(k) / 15.0f;
                        gpuParams.colorCurveLut[k] = ParticleSystem::ColorOverLife(emitter, t);
                        gpuParams.sizeCurveLut[k >> 2][k & 3] = std::max(ParticleSystem::SizeOverLife(emitter, t), 0.0f) * unit;
                    }
                }
                gpuParams.moduleFlags = modFlags;

                Renderer::VfxMeshParticleOptions meshOpts{};
                if (emitter.RenderMode == ParticleRenderMode::Mesh)
                {
                    meshOpts.Enabled = true;
                    meshOpts.AlignToVelocity = emitter.AlignToVelocity;
                    if (emitter.ParticleMesh != 0)
                    {
                        const MeshHandle* sub = nullptr;
                        if (const StaticMesh* sm = AssetManager::FindLoadedAsset<StaticMesh>(emitter.ParticleMesh))
                        {
                            if (sm->GetSubMeshCount() > 0)
                                sub = &sm->GetSubMesh(0);
                        }
                        else if (const Mesh* m = AssetManager::FindLoadedAsset<Mesh>(emitter.ParticleMesh))
                        {
                            if (m->GetSubMeshCount() > 0)
                                sub = &m->GetSubMesh(0);
                        }
                        else
                        {
                            missingAssets.push_back(emitter.ParticleMesh);
                        }
                        if (sub && sub->IsValid() && sub->rtIndices.count >= 3u)
                        {
                            meshOpts.VerticesOffset = sub->vertices.offset;
                            meshOpts.IndicesOffset = sub->rtIndices.offset;
                            meshOpts.TriangleCount = sub->rtIndices.count / 3u;
                        }
                    }
                    const uint32_t triCount = meshOpts.TriangleCount > 0u ? meshOpts.TriangleCount : 8u;
                    gpuParams.meshRenderChunkCount = (triCount + 31u) / 32u;
                }

                const uint64_t entityKey = m_Registry.all_of<IDComponent>(entity)
                    ? static_cast<uint64_t>(m_Registry.get<IDComponent>(entity).ID)
                    : static_cast<uint64_t>(entt::to_integral(entity));
                const bool restart = emitter.Simulation.GpuNeedsReset;
                emitter.Simulation.GpuNeedsReset = false;
                m_renderer->SubmitGpuParticleEmitter(entityKey, settings, gpuParams, restart, static_cast<int32_t>(entt::to_integral(entity)), meshOpts);
                continue;
            }

            particles.clear();
            particles.reserve(emitter.Simulation.Particles.size());
            for (const ParticleSimulation::Particle& particle : emitter.Simulation.Particles)
            {
                const ParticleSystem::Appearance appearance = ParticleSystem::Evaluate(emitter, particle, world.WorldMatrix, m_renderer->GetRenderOrigin(),
                                                                                       m_FrameInput.Timestep);
                if (appearance.Color.a <= 0.0f || appearance.Size <= 0.0f)
                    continue;
                shaderio::GpuParticle gpu{};
                gpu.position = appearance.Position;
                gpu.size = appearance.Size;
                gpu.color = appearance.Color;
                gpu.rotation = particle.Rotation;
                gpu.frame = appearance.Frame;
                gpu.frameBlend = appearance.FrameBlend;
                gpu.direction = appearance.Direction;
                gpu.stretch = appearance.Stretch;
                gpu.previousPosition = appearance.PreviousPosition;
                particles.push_back(gpu);
            }
            m_renderer->SubmitParticles(settings, particles);
        }

        // Step V3a: Submit TrailRendererComponent ribbons.
        const float unit = WorldUnits::PerMeter();
        const glm::dvec3 renderOrigin = m_renderer->GetRenderOrigin();
        std::vector<shaderio::GpuVfxRibbonNode> ribbonNodes;

        auto trailView = m_Registry.view<TrailRendererComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (auto entity : trailView)
        {
            const auto& trail = trailView.get<TrailRendererComponent>(entity);
            const auto& nodes = trail.Simulation.Nodes;
            if (nodes.size() < 2u)
                continue;

            Renderer::VfxRibbonSettings settings;
            if (trail.Texture != 0)
            {
                if (const Texture2D* tex = AssetManager::FindLoadedAsset<Texture2D>(trail.Texture))
                    settings.TextureSlot = tex->GetDescriptorIndexSlot();
                else
                    missingAssets.push_back(trail.Texture);
            }
            settings.Additive = trail.Blend == ParticleBlend::Additive;
            settings.Soft = trail.SoftEdges;
            settings.Beam = false;
            settings.SoftDistance = std::max(trail.SoftDistance, 0.0f) * unit;
            settings.UvTileU = trail.TextureTileU;
            settings.UvScrollU = trail.TextureScrollU;

            const float life = std::max(trail.Lifetime, 0.02f);
            const float intensity = std::max(trail.Intensity, 0.0f);
            ribbonNodes.clear();
            ribbonNodes.reserve(nodes.size());
            // Nodes are stored oldest -> newest; u = 0 at head (newest), u = 1 at tail (oldest).
            for (size_t idx = nodes.size(); idx-- > 0;)
            {
                const float t = glm::clamp(nodes[idx].Age / life, 0.0f, 1.0f);
                const glm::vec4 col = glm::mix(trail.ColorStart, trail.ColorEnd, t);
                shaderio::GpuVfxRibbonNode gpu{};
                gpu.position = glm::vec3(nodes[idx].Position - renderOrigin);
                gpu.width = std::max(glm::mix(trail.WidthStart, trail.WidthEnd, t), 0.0f) * unit;
                gpu.color = glm::vec4(glm::vec3(col) * intensity, glm::clamp(col.a, 0.0f, 1.0f));
                gpu.u = t;
                ribbonNodes.push_back(gpu);
            }
            m_renderer->SubmitVfxRibbon(settings, ribbonNodes);
        }

        // Step V3a: Submit BeamRendererComponent lightning bolts / lasers.
        auto beamView = m_Registry.view<BeamRendererComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (auto entity : beamView)
        {
            const auto [beam, world] = beamView.get<BeamRendererComponent, WorldTransformComponent>(entity);
            if (!beam.Enabled)
                continue;

            const glm::dvec3 startWorld(world.WorldMatrix[3]);
            glm::dvec3 endWorld = startWorld;
            bool foundTarget = false;
            if (beam.TargetEntity != 0)
            {
                auto it = m_EntityMap.find(UUID(beam.TargetEntity));
                if (it != m_EntityMap.end() && m_Registry.valid(it->second) && m_Registry.all_of<WorldTransformComponent>(it->second))
                {
                    endWorld = glm::dvec3(m_Registry.get<WorldTransformComponent>(it->second).WorldMatrix[3]);
                    foundTarget = true;
                }
            }
            if (!foundTarget)
            {
                const glm::vec3 offsetWU = beam.TargetOffset * unit;
                if (beam.LocalTarget)
                {
                    glm::mat3 basis(glm::mat4(world.WorldMatrix));
                    for (int col = 0; col < 3; ++col)
                    {
                        const float len = glm::length(basis[col]);
                        if (len > 1e-6f)
                            basis[col] /= len;
                    }
                    endWorld = startWorld + glm::dvec3(basis * offsetWU);
                }
                else
                {
                    endWorld = startWorld + glm::dvec3(offsetWU);
                }
            }

            const glm::vec3 startRender = glm::vec3(startWorld - renderOrigin);
            const glm::vec3 endRender = glm::vec3(endWorld - renderOrigin);
            const glm::vec3 delta = endRender - startRender;
            const float beamLen = glm::length(delta);
            if (beamLen < 1e-4f)
                continue;

            const glm::vec3 dir = delta / beamLen;
            const glm::vec3 refUp = std::abs(dir.y) < 0.95f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
            const glm::vec3 perpA = glm::normalize(glm::cross(dir, refUp));
            const glm::vec3 perpB = glm::cross(dir, perpA);

            const uint32_t segments = std::clamp(beam.Segments, 4u, 128u);
            const float amp = beam.NoiseAmplitude * unit;
            const float freq = beam.NoiseFrequency;
            const float phase = beam.Time * beam.NoiseSpeed;
            const float intensity = std::max(beam.Intensity, 0.0f);

            ribbonNodes.clear();
            ribbonNodes.reserve(segments + 1u);
            for (uint32_t s = 0; s <= segments; ++s)
            {
                const float u = static_cast<float>(s) / static_cast<float>(segments);
                glm::vec3 pos = glm::mix(startRender, endRender, u);
                if (amp > 1e-5f && s > 0u && s < segments)
                {
                    const float envelope = std::sin(u * 3.14159265f);
                    const float j1 = std::sin(u * freq * 11.3f + phase) * 0.6f + std::sin(u * freq * 27.1f - phase * 1.7f) * 0.4f;
                    const float j2 = std::cos(u * freq * 13.7f - phase * 1.3f) * 0.6f + std::sin(u * freq * 31.9f + phase * 2.1f) * 0.4f;
                    pos += (perpA * j1 + perpB * j2) * (amp * envelope);
                }
                const glm::vec4 col = glm::mix(beam.ColorStart, beam.ColorEnd, u);
                shaderio::GpuVfxRibbonNode gpu{};
                gpu.position = pos;
                gpu.width = std::max(glm::mix(beam.WidthStart, beam.WidthEnd, u), 0.0f) * unit;
                gpu.color = glm::vec4(glm::vec3(col) * intensity, glm::clamp(col.a, 0.0f, 1.0f));
                gpu.u = u;
                ribbonNodes.push_back(gpu);
            }

            Renderer::VfxRibbonSettings settings;
            if (beam.Texture != 0)
            {
                if (const Texture2D* tex = AssetManager::FindLoadedAsset<Texture2D>(beam.Texture))
                    settings.TextureSlot = tex->GetDescriptorIndexSlot();
                else
                    missingAssets.push_back(beam.Texture);
            }
            settings.Additive = beam.Blend == ParticleBlend::Additive;
            settings.Soft = false;
            settings.Beam = true;
            settings.UvTileU = beam.TextureTileU;
            settings.UvScrollU = beam.TextureScrollU;
            m_renderer->SubmitVfxRibbon(settings, ribbonNodes);
        }

        // Step V3a: Submit DecalComponent projected decals.
        auto decalView = m_Registry.view<DecalComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (auto entity : decalView)
        {
            const auto [decal, world] = decalView.get<DecalComponent, WorldTransformComponent>(entity);
            if (!decal.Enabled)
                continue;

            const glm::vec3 sizeWU = glm::max(decal.Size, glm::vec3(0.01f)) * unit;
            const glm::mat4 model = Math::RelativeTo(world.WorldMatrix, renderOrigin) * glm::scale(glm::mat4(1.0f), sizeWU);
            shaderio::GpuVfxDecal gpu{};
            gpu.model = model;
            gpu.invModel = glm::inverse(model);
            gpu.color = decal.Color;
            gpu.textureIndex = 0xFFFFFFFFu;
            if (decal.Texture != 0)
            {
                if (const Texture2D* tex = AssetManager::FindLoadedAsset<Texture2D>(decal.Texture))
                    gpu.textureIndex = tex->GetDescriptorIndexSlot();
                else
                    missingAssets.push_back(decal.Texture);
            }
            gpu.emissiveIntensity = std::max(decal.EmissiveIntensity, 0.0f);
            gpu.normalFade = glm::clamp(decal.NormalFade, 0.0f, 1.0f);
            gpu.edgeFade = glm::clamp(decal.EdgeFade, 0.0f, 0.5f);
            gpu.flags = decal.Blend == ParticleBlend::Additive ? 1u : 0u;
            m_renderer->SubmitVfxDecal(gpu);
        }

        // Step V3b: Submit DistortionComponent screen-space shockwaves / heat haze / portals.
        auto distView = m_Registry.view<DistortionComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (auto entity : distView)
        {
            const auto [dist, world] = distView.get<DistortionComponent, WorldTransformComponent>(entity);
            if (!dist.Enabled)
                continue;

            glm::mat3 basis(glm::mat4(world.WorldMatrix));
            for (int col = 0; col < 3; ++col)
            {
                const float len = glm::length(basis[col]);
                if (len > 1e-6f)
                    basis[col] /= len;
            }
            shaderio::GpuVfxDistortion gpu{};
            gpu.position = glm::vec3(glm::dvec3(world.WorldMatrix[3]) - renderOrigin);
            gpu.radius = std::max(dist.Radius, 0.05f) * unit;
            gpu.right = basis[0];
            gpu.strength = dist.Strength;
            gpu.up = basis[2]; // entity XZ plane when CameraFacing == false
            gpu.ringWidth = glm::clamp(dist.RingWidth, 0.04f, 1.0f);
            gpu.rimTint = dist.RimTint;
            gpu.mode = static_cast<uint32_t>(dist.Mode);
            gpu.speed = dist.Speed;
            gpu.chromaticAberration = glm::clamp(dist.ChromaticAberration, 0.0f, 1.0f);
            gpu.cameraFacing = dist.CameraFacing ? 1u : 0u;
            m_renderer->SubmitVfxDistortion(gpu);
        }

        // Step N2: Submit VolumeComponent heterogeneous volumes (.nvdb / .vdb or procedural fallback).
        auto volView = m_Registry.view<VolumeComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (auto entity : volView)
        {
            const auto [vol, world] = volView.get<VolumeComponent, WorldTransformComponent>(entity);
            if (!vol.Enabled)
                continue;

            const VolumeAsset* asset = nullptr;
            if (vol.Volume != 0)
            {
                asset = AssetManager::FindLoadedAsset<VolumeAsset>(vol.Volume);
                if (!asset)
                    missingAssets.push_back(vol.Volume);
            }

            uint32_t frameIdx = 0u;
            glm::vec3 aabbMin(-0.5f, -0.5f, -0.5f);
            glm::vec3 aabbMax(0.5f, 0.5f, 0.5f);
            float invMaxDensity = 1.0f;
            float invMaxTemp = 1.0f;

            if (asset && asset->IsValid())
            {
                const VolumeHeader& hdr = asset->GetHeader();
                const uint32_t totalFrames = std::max(hdr.FrameCount, 1u);
                const float rawFrame = std::max(vol.CurrentTime, 0.0f) * std::max(hdr.Fps, 1.0f);
                frameIdx = vol.Looping
                    ? (static_cast<uint32_t>(rawFrame) % totalFrames)
                    : std::min(static_cast<uint32_t>(rawFrame), totalFrames - 1u);

                const VolumeFrameRecord& rec = asset->GetFrame(frameIdx);
                // Normalize sequence bounds by overall sequence longest axis so any EmberGen/Houdini/Blender VDB
                // spawns centered at the bottom pivot with predictable BoundsScale meters regardless of authored VDB scale.
                const glm::vec3 seqExtent = hdr.AabbMax - hdr.AabbMin;
                const float seqMaxDim = std::max({ seqExtent.x, seqExtent.y, seqExtent.z, 1e-3f });
                const glm::vec3 seqPivot = 0.5f * (hdr.AabbMin + hdr.AabbMax);
                aabbMin = (rec.AabbMin - seqPivot) / seqMaxDim;
                aabbMax = (rec.AabbMax - seqPivot) / seqMaxDim;
                invMaxDensity = hdr.MaxDensity > 1e-4f ? (1.0f / hdr.MaxDensity) : 1.0f;
                invMaxTemp = hdr.MaxTemperature > 1e-4f ? (1.0f / hdr.MaxTemperature) : 1.0f;
            }

            const glm::vec3 scaledMin = aabbMin * vol.BoundsScale * unit;
            const glm::vec3 scaledExtent = glm::max((aabbMax - aabbMin) * vol.BoundsScale * unit, glm::vec3(0.01f * unit));
            const glm::mat4 entityRel = Math::RelativeTo(world.WorldMatrix, renderOrigin);
            const glm::mat4 boxToWorld = entityRel * glm::translate(glm::mat4(1.0f), scaledMin) * glm::scale(glm::mat4(1.0f), scaledExtent);

            Renderer::GpuVolumeSubmission sub{};
            sub.EntityId = m_Registry.all_of<IDComponent>(entity)
                ? static_cast<uint64_t>(m_Registry.get<IDComponent>(entity).ID)
                : static_cast<uint64_t>(entt::to_integral(entity));
            sub.Asset = asset;
            sub.FrameIndex = frameIdx;
            sub.Params.model = boxToWorld;
            sub.Params.invModel = glm::inverse(boxToWorld);
            sub.Params.albedoAndDensity = glm::vec4(vol.Albedo, std::max(vol.DensityScale, 0.0f));
            sub.Params.emissionParams = glm::vec4(std::max(vol.EmissionScale, 0.0f), vol.BlackbodyTemperature,
                                                  glm::clamp(vol.Anisotropy, -0.9f, 0.9f), std::max(vol.AmbientStrength, 0.0f));
            sub.Params.marchParams = glm::vec4(static_cast<float>(std::clamp(vol.StepCount, 16u, 192u)),
                                               static_cast<float>(std::clamp(vol.ShadowSteps, 0u, 16u)),
                                               invMaxDensity, invMaxTemp);
            m_renderer->SubmitHeterogeneousVolume(sub);
        }

        // Step N3: Submit LocalFogVolumeComponent for VolumetricFog.slang froxel injection.
        auto localFogView = m_Registry.view<LocalFogVolumeComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (auto entity : localFogView)
        {
            const auto [fog, world] = localFogView.get<LocalFogVolumeComponent, WorldTransformComponent>(entity);
            if (!fog.Enabled)
                continue;

            const glm::vec3 halfExtentsWU = glm::max(fog.Extents, glm::vec3(0.05f)) * unit;
            const glm::mat4 model = Math::RelativeTo(world.WorldMatrix, renderOrigin) * glm::scale(glm::mat4(1.0f), halfExtentsWU);
            shaderio::GpuLocalFogVolume gpu{};
            gpu.invModel = glm::inverse(model);
            gpu.albedoAndDensity = glm::vec4(fog.Albedo, std::max(fog.Density, 0.0f) / std::max(unit, 1e-4f));
            gpu.emissiveAndFalloff = glm::vec4(fog.EmissiveColor * (std::max(fog.EmissiveIntensity, 0.0f) / std::max(unit, 1e-4f)),
                                               glm::clamp(fog.EdgeFalloff, 0.01f, 1.0f));
            gpu.noiseParams = glm::vec4(glm::clamp(fog.NoiseStrength, 0.0f, 1.0f),
                                        std::max(fog.NoiseScale, 0.01f) / std::max(unit, 1e-4f),
                                        fog.NoiseSpeed,
                                        static_cast<float>(fog.Shape));
            m_renderer->SubmitLocalFogVolume(gpu);
        }

        // Step V4: Submit unified multi-layer VfxComponent (.nvfx) layers.
        auto vfxView = m_Registry.view<VfxComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (auto entity : vfxView)
        {
            auto [vfx, world] = vfxView.get<VfxComponent, WorldTransformComponent>(entity);
            if (vfx.Vfx == 0)
                continue;
            const VfxAsset* asset = AssetManager::FindLoadedAsset<VfxAsset>(vfx.Vfx);
            if (!asset)
            {
                missingAssets.push_back(vfx.Vfx);
                continue;
            }

            const uint64_t entityKey = m_Registry.all_of<IDComponent>(entity)
                ? static_cast<uint64_t>(m_Registry.get<IDComponent>(entity).ID)
                : static_cast<uint64_t>(entt::to_integral(entity));
            const float scale = std::max(vfx.Scale, 0.01f);
            const float intensityMul = ResolveVfxIntensity(*asset, vfx);
            const glm::vec4 tint = ResolveVfxTint(vfx);
            const float dt = std::clamp(m_FrameInput.Timestep, 0.0f, 0.1f);
            const float scaledDt = vfx.Playing ? (dt * std::max(vfx.PlaybackSpeed, 0.0f)) : 0.0f;

            for (size_t i = 0; i < asset->Layers.size(); ++i)
            {
                const VfxLayer& layer = asset->Layers[i];
                if (!IsVfxLayerActive(layer, vfx.Runtime.Time))
                    continue;

                const glm::dmat4 layerWorld = ComposeVfxLayerWorld(world.WorldMatrix, layer, scale, unit);
                const uint64_t layerKey = entityKey ^ ((static_cast<uint64_t>(i) + 1ull) * 0x9E3779B97F4A7C15ull);

                switch (layer.Type)
                {
                case VfxLayerType::Particles:
                {
                    if (i >= vfx.Runtime.ParticleSims.size())
                        break;
                    ParticleSimulation& sim = vfx.Runtime.ParticleSims[i];
                    const ParticleEmitterComponent& em = layer.Particle;
                    if (!em.GpuSimulated && sim.Particles.empty())
                        break;

                    Renderer::ParticleBatchSettings settings;
                    if (em.Texture != 0)
                    {
                        if (const Texture2D* tex = AssetManager::FindLoadedAsset<Texture2D>(em.Texture))
                            settings.TextureSlot = tex->GetDescriptorIndexSlot();
                        else
                            missingAssets.push_back(em.Texture);
                    }
                    settings.FlipbookColumns = std::max(em.FlipbookColumns, 1u);
                    settings.FlipbookRows = std::max(em.FlipbookRows, 1u);
                    settings.Additive = em.Blend == ParticleBlend::Additive;
                    settings.Lit = em.Lit;
                    settings.Soft = em.SoftParticles;
                    settings.SoftDistance = WorldUnits::FromMeters(std::max(em.SoftDistance, 0.0f));

                    if (em.GpuSimulated)
                    {
                        const glm::mat4 layerWorldF(layerWorld);
                    glm::mat3 basis(layerWorldF);
                        for (int col = 0; col < 3; ++col)
                        {
                            const float len = glm::length(basis[col]);
                            if (len > 1e-6f)
                                basis[col] /= len;
                        }
                        shaderio::GpuVfxEmitterParams gpuParams{};
                        gpuParams.origin = glm::vec3(glm::dvec3(layerWorld[3]) - renderOrigin);
                        gpuParams.dt = scaledDt;
                        gpuParams.basisX = basis[0];
                        gpuParams.time = sim.Time;
                        gpuParams.basisY = basis[1];
                        gpuParams.spawnCount = vfx.Playing ? sim.PendingGpuSpawnCount : 0u;
                        gpuParams.basisZ = basis[2];
                        gpuParams.maxParticles = std::max(em.MaxParticles, 64u);
                        gpuParams.shape = static_cast<uint32_t>(em.Shape);
                        gpuParams.coneAngleRad = glm::radians(em.ConeAngle);
                        gpuParams.localSpace = em.LocalSpace ? 1u : 0u;
                        gpuParams.shapeSize = em.ShapeSize * (unit * scale);
                        gpuParams.gravity = em.Gravity * 9.81f * unit;
                        gpuParams.velocity = em.Velocity * (unit * scale);
                        gpuParams.drag = std::max(em.Drag, 0.0f);
                        gpuParams.velocityRandom = em.VelocityRandom * (unit * scale);
                        gpuParams.lifetimeMin = std::max(em.LifetimeMin, 0.01f);
                        gpuParams.lifetimeMax = std::max(em.LifetimeMax, gpuParams.lifetimeMin);
                        gpuParams.spinMinRad = glm::radians(em.SpinMin);
                        gpuParams.spinMaxRad = glm::radians(em.SpinMax);
                        gpuParams.sizeStart = std::max(em.SizeStart, 0.0f) * (unit * scale);
                        gpuParams.sizeEnd = std::max(em.SizeEnd, 0.0f) * (unit * scale);
                        gpuParams.sizeRandom = std::clamp(em.SizeRandom, 0.0f, 1.0f);
                        gpuParams.intensity = std::max(em.Intensity * intensityMul, 0.0f);
                        gpuParams.flipbookCols = settings.FlipbookColumns;
                        gpuParams.flipbookRows = settings.FlipbookRows;
                        gpuParams.flipbookFPS = std::max(em.FlipbookFPS, 0.0f);
                        gpuParams.flipbookBlend = em.FlipbookBlend ? 1u : 0u;
                        gpuParams.velocityStretch = em.AlignToVelocity ? std::max(em.VelocityStretch, 0.0f) / unit : -1.0f;
                        gpuParams.colorStart = em.ColorStart * tint;
                        gpuParams.colorEnd = em.ColorEnd * tint;

                        uint32_t modFlags = 0u;
                        if (em.CurlNoiseEnabled)
                        {
                            modFlags |= shaderio::VFX_MOD_CURL_NOISE;
                            gpuParams.curlParams = glm::vec4(em.CurlNoiseStrength * (unit * scale),
                                                             em.CurlNoiseFrequency / std::max(unit * scale, 1e-4f),
                                                             em.CurlNoiseScrollSpeed, 0.0f);
                        }
                        if (em.VortexEnabled)
                        {
                            modFlags |= shaderio::VFX_MOD_VORTEX;
                            glm::vec3 axis = em.VortexAxis;
                            const float axisLen = glm::length(axis);
                            axis = axisLen > 1e-4f ? (axis / axisLen) : glm::vec3(0.0f, 1.0f, 0.0f);
                            if (!em.LocalSpace)
                                axis = glm::normalize(basis * axis);
                            gpuParams.vortexAxisAndStrength = glm::vec4(axis, em.VortexStrength * (unit * scale));
                            gpuParams.vortexParams = glm::vec4(em.VortexRadialPull * (unit * scale), em.VortexRadius * (unit * scale), 0.0f, 0.0f);
                        }
                        if (em.AttractorEnabled)
                        {
                            modFlags |= shaderio::VFX_MOD_ATTRACTOR;
                            const glm::vec3 localOff = em.AttractorOffset * (unit * scale);
                            const glm::vec3 target = em.LocalSpace ? localOff : (gpuParams.origin + basis * localOff);
                            gpuParams.attractorTargetAndStrength = glm::vec4(target, em.AttractorStrength * (unit * scale));
                            gpuParams.attractorParams = glm::vec4(em.AttractorRadius * (unit * scale), em.AttractorKillRadius * (unit * scale), 0.0f, 0.0f);
                        }
                        if (em.DepthCollisionEnabled)
                        {
                            modFlags |= shaderio::VFX_MOD_DEPTH_COLLISION;
                            if (em.CollisionKillOnHit)
                                modFlags |= shaderio::VFX_MOD_KILL_ON_COLLIDE;
                            gpuParams.collisionParams = glm::vec4(std::clamp(em.CollisionRestitution, 0.0f, 1.0f),
                                                                  std::clamp(em.CollisionFriction, 0.0f, 1.0f),
                                                                  std::max(em.CollisionThickness, 0.02f) * unit, 0.0f);
                        }
                        if (em.Shape == ParticleShape::MeshSurface)
                        {
                            modFlags |= shaderio::VFX_MOD_MESH_SURFACE;
                            gpuParams.collisionParams2.y = em.MeshSurfaceNormalSpeed * unit;
                        }
                        if (em.ColorOverLife.size() >= 2 || em.SizeOverLife.size() >= 2)
                        {
                            modFlags |= shaderio::VFX_MOD_CURVES;
                            for (int k = 0; k < 16; ++k)
                            {
                                const float t = static_cast<float>(k) / 15.0f;
                                gpuParams.colorCurveLut[k] = ParticleSystem::ColorOverLife(em, t) * tint;
                                gpuParams.sizeCurveLut[k >> 2][k & 3] = std::max(ParticleSystem::SizeOverLife(em, t), 0.0f) * (unit * scale);
                            }
                        }
                        gpuParams.moduleFlags = modFlags;

                        Renderer::VfxMeshParticleOptions meshOpts{};
                        if (em.RenderMode == ParticleRenderMode::Mesh)
                        {
                            meshOpts.Enabled = true;
                            meshOpts.AlignToVelocity = em.AlignToVelocity;
                            if (em.ParticleMesh != 0)
                            {
                                const MeshHandle* sub = nullptr;
                                if (const StaticMesh* sm = AssetManager::FindLoadedAsset<StaticMesh>(em.ParticleMesh))
                                {
                                    if (sm->GetSubMeshCount() > 0) sub = &sm->GetSubMesh(0);
                                }
                                else if (const Mesh* m = AssetManager::FindLoadedAsset<Mesh>(em.ParticleMesh))
                                {
                                    if (m->GetSubMeshCount() > 0) sub = &m->GetSubMesh(0);
                                }
                                else
                                {
                                    missingAssets.push_back(em.ParticleMesh);
                                }
                                if (sub && sub->IsValid() && sub->rtIndices.count >= 3u)
                                {
                                    meshOpts.VerticesOffset = sub->vertices.offset;
                                    meshOpts.IndicesOffset = sub->rtIndices.offset;
                                    meshOpts.TriangleCount = sub->rtIndices.count / 3u;
                                }
                            }
                            const uint32_t triCount = meshOpts.TriangleCount > 0u ? meshOpts.TriangleCount : 8u;
                            gpuParams.meshRenderChunkCount = (triCount + 31u) / 32u;
                        }

                        const bool restart = sim.GpuNeedsReset;
                        sim.GpuNeedsReset = false;
                        m_renderer->SubmitGpuParticleEmitter(layerKey, settings, gpuParams, restart, static_cast<int32_t>(entt::to_integral(entity)), meshOpts);
                    }
                    else
                    {
                        particles.clear();
                        particles.reserve(sim.Particles.size());
                        for (const ParticleSimulation::Particle& p : sim.Particles)
                        {
                            const ParticleSystem::Appearance app = ParticleSystem::Evaluate(em, p, layerWorld, renderOrigin, scaledDt);
                            if (app.Color.a <= 0.0f || app.Size <= 0.0f)
                                continue;
                            shaderio::GpuParticle gpu{};
                            gpu.position = app.Position;
                            gpu.size = app.Size * scale;
                            gpu.color = app.Color * tint * glm::vec4(glm::vec3(intensityMul), 1.0f);
                            gpu.rotation = p.Rotation;
                            gpu.frame = app.Frame;
                            gpu.frameBlend = app.FrameBlend;
                            gpu.direction = app.Direction;
                            gpu.stretch = app.Stretch;
                            gpu.previousPosition = app.PreviousPosition;
                            particles.push_back(gpu);
                        }
                        m_renderer->SubmitParticles(settings, particles);
                    }
                    break;
                }
                case VfxLayerType::Trail:
                {
                    if (i >= vfx.Runtime.TrailSims.size())
                        break;
                    const auto& nodes = vfx.Runtime.TrailSims[i].Nodes;
                    if (nodes.size() < 2u)
                        break;
                    const TrailRendererComponent& tr = layer.Trail;
                    Renderer::VfxRibbonSettings settings;
                    if (tr.Texture != 0)
                    {
                        if (const Texture2D* tex = AssetManager::FindLoadedAsset<Texture2D>(tr.Texture))
                            settings.TextureSlot = tex->GetDescriptorIndexSlot();
                        else
                            missingAssets.push_back(tr.Texture);
                    }
                    settings.Additive = tr.Blend == ParticleBlend::Additive;
                    settings.Soft = tr.SoftEdges;
                    settings.Beam = false;
                    settings.SoftDistance = std::max(tr.SoftDistance, 0.0f) * unit;
                    settings.UvTileU = tr.TextureTileU;
                    settings.UvScrollU = tr.TextureScrollU;

                    const float life = std::max(tr.Lifetime, 0.02f);
                    const float intensity = std::max(tr.Intensity * intensityMul, 0.0f);
                    ribbonNodes.clear();
                    ribbonNodes.reserve(nodes.size());
                    for (size_t idx = nodes.size(); idx-- > 0;)
                    {
                        const float t = glm::clamp(nodes[idx].Age / life, 0.0f, 1.0f);
                        const glm::vec4 col = glm::mix(tr.ColorStart, tr.ColorEnd, t) * tint;
                        shaderio::GpuVfxRibbonNode gpu{};
                        gpu.position = glm::vec3(nodes[idx].Position - renderOrigin);
                        gpu.width = std::max(glm::mix(tr.WidthStart, tr.WidthEnd, t), 0.0f) * (unit * scale);
                        gpu.color = glm::vec4(glm::vec3(col) * intensity, glm::clamp(col.a, 0.0f, 1.0f));
                        gpu.u = t;
                        ribbonNodes.push_back(gpu);
                    }
                    m_renderer->SubmitVfxRibbon(settings, ribbonNodes);
                    break;
                }
                case VfxLayerType::Beam:
                {
                    const BeamRendererComponent& beam = layer.Beam;
                    if (!beam.Enabled)
                        break;
                    const glm::dvec3 startWorld(layerWorld[3]);
                    const glm::vec3 offsetWU = beam.TargetOffset * (unit * scale);
                    glm::dvec3 endWorld = startWorld + glm::dvec3(offsetWU);
                    if (beam.LocalTarget)
                    {
                        const glm::mat4 layerWorldF(layerWorld);
                    glm::mat3 basis(layerWorldF);
                        for (int col = 0; col < 3; ++col)
                        {
                            const float len = glm::length(basis[col]);
                            if (len > 1e-6f) basis[col] /= len;
                        }
                        endWorld = startWorld + glm::dvec3(basis * offsetWU);
                    }
                    const glm::vec3 startRender = glm::vec3(startWorld - renderOrigin);
                    const glm::vec3 endRender = glm::vec3(endWorld - renderOrigin);
                    const glm::vec3 delta = endRender - startRender;
                    const float beamLen = glm::length(delta);
                    if (beamLen < 1e-4f)
                        break;

                    const glm::vec3 dir = delta / beamLen;
                    const glm::vec3 refUp = std::abs(dir.y) < 0.95f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
                    const glm::vec3 perpA = glm::normalize(glm::cross(dir, refUp));
                    const glm::vec3 perpB = glm::cross(dir, perpA);

                    const uint32_t segments = std::clamp(beam.Segments, 4u, 128u);
                    const float amp = beam.NoiseAmplitude * (unit * scale);
                    const float freq = beam.NoiseFrequency;
                    const float layerTime = i < vfx.Runtime.LayerTimes.size() ? vfx.Runtime.LayerTimes[i] : vfx.Runtime.Time;
                    const float phase = layerTime * beam.NoiseSpeed;
                    const float intensity = std::max(beam.Intensity * intensityMul, 0.0f);

                    ribbonNodes.clear();
                    ribbonNodes.reserve(segments + 1u);
                    for (uint32_t s = 0; s <= segments; ++s)
                    {
                        const float u = static_cast<float>(s) / static_cast<float>(segments);
                        glm::vec3 pos = glm::mix(startRender, endRender, u);
                        if (amp > 1e-5f && s > 0u && s < segments)
                        {
                            const float envelope = std::sin(u * 3.14159265f);
                            const float j1 = std::sin(u * freq * 11.3f + phase) * 0.6f + std::sin(u * freq * 27.1f - phase * 1.7f) * 0.4f;
                            const float j2 = std::cos(u * freq * 13.7f - phase * 1.3f) * 0.6f + std::sin(u * freq * 31.9f + phase * 2.1f) * 0.4f;
                            pos += (perpA * j1 + perpB * j2) * (amp * envelope);
                        }
                        const glm::vec4 col = glm::mix(beam.ColorStart, beam.ColorEnd, u) * tint;
                        shaderio::GpuVfxRibbonNode gpu{};
                        gpu.position = pos;
                        gpu.width = std::max(glm::mix(beam.WidthStart, beam.WidthEnd, u), 0.0f) * (unit * scale);
                        gpu.color = glm::vec4(glm::vec3(col) * intensity, glm::clamp(col.a, 0.0f, 1.0f));
                        gpu.u = u;
                        ribbonNodes.push_back(gpu);
                    }

                    Renderer::VfxRibbonSettings settings;
                    if (beam.Texture != 0)
                    {
                        if (const Texture2D* tex = AssetManager::FindLoadedAsset<Texture2D>(beam.Texture))
                            settings.TextureSlot = tex->GetDescriptorIndexSlot();
                        else
                            missingAssets.push_back(beam.Texture);
                    }
                    settings.Additive = beam.Blend == ParticleBlend::Additive;
                    settings.Soft = false;
                    settings.Beam = true;
                    settings.UvTileU = beam.TextureTileU;
                    settings.UvScrollU = beam.TextureScrollU;
                    m_renderer->SubmitVfxRibbon(settings, ribbonNodes);
                    break;
                }
                case VfxLayerType::Decal:
                {
                    const DecalComponent& decal = layer.Decal;
                    if (!decal.Enabled)
                        break;
                    const glm::vec3 sizeWU = glm::max(decal.Size, glm::vec3(0.01f)) * (unit * scale);
                    const glm::mat4 model = Math::RelativeTo(layerWorld, renderOrigin) * glm::scale(glm::mat4(1.0f), sizeWU);
                    shaderio::GpuVfxDecal gpu{};
                    gpu.model = model;
                    gpu.invModel = glm::inverse(model);
                    gpu.color = decal.Color * tint;
                    gpu.textureIndex = 0xFFFFFFFFu;
                    if (decal.Texture != 0)
                    {
                        if (const Texture2D* tex = AssetManager::FindLoadedAsset<Texture2D>(decal.Texture))
                            gpu.textureIndex = tex->GetDescriptorIndexSlot();
                        else
                            missingAssets.push_back(decal.Texture);
                    }
                    gpu.emissiveIntensity = std::max(decal.EmissiveIntensity * intensityMul, 0.0f);
                    gpu.normalFade = glm::clamp(decal.NormalFade, 0.0f, 1.0f);
                    gpu.edgeFade = glm::clamp(decal.EdgeFade, 0.0f, 0.5f);
                    gpu.flags = decal.Blend == ParticleBlend::Additive ? 1u : 0u;
                    m_renderer->SubmitVfxDecal(gpu);
                    break;
                }
                case VfxLayerType::Distortion:
                {
                    const DistortionComponent& dist = layer.Distortion;
                    if (!dist.Enabled)
                        break;
                    const glm::mat4 layerWorldF(layerWorld);
                    glm::mat3 basis(layerWorldF);
                    for (int col = 0; col < 3; ++col)
                    {
                        const float len = glm::length(basis[col]);
                        if (len > 1e-6f) basis[col] /= len;
                    }
                    shaderio::GpuVfxDistortion gpu{};
                    gpu.position = glm::vec3(glm::dvec3(layerWorld[3]) - renderOrigin);
                    gpu.radius = std::max(dist.Radius, 0.05f) * (unit * scale);
                    gpu.right = basis[0];
                    gpu.strength = dist.Strength * intensityMul;
                    gpu.up = basis[2];
                    gpu.ringWidth = glm::clamp(dist.RingWidth, 0.04f, 1.0f);
                    gpu.rimTint = dist.RimTint * tint;
                    gpu.mode = static_cast<uint32_t>(dist.Mode);
                    gpu.speed = dist.Speed;
                    gpu.chromaticAberration = glm::clamp(dist.ChromaticAberration, 0.0f, 1.0f);
                    gpu.cameraFacing = dist.CameraFacing ? 1u : 0u;
                    m_renderer->SubmitVfxDistortion(gpu);
                    break;
                }
                case VfxLayerType::Volume:
                {
                    const VolumeComponent& vol = layer.Volume;
                    if (!vol.Enabled)
                        break;
                    const VolumeAsset* volAsset = nullptr;
                    if (vol.Volume != 0)
                    {
                        volAsset = AssetManager::FindLoadedAsset<VolumeAsset>(vol.Volume);
                        if (!volAsset)
                            missingAssets.push_back(vol.Volume);
                    }
                    uint32_t frameIdx = 0u;
                    glm::vec3 aabbMin(-0.5f);
                    glm::vec3 aabbMax(0.5f);
                    float invMaxDensity = 1.0f;
                    float invMaxTemp = 1.0f;
                    const float layerTime = i < vfx.Runtime.LayerTimes.size() ? vfx.Runtime.LayerTimes[i] : vfx.Runtime.Time;
                    if (volAsset && volAsset->IsValid())
                    {
                        const VolumeHeader& hdr = volAsset->GetHeader();
                        const uint32_t totalFrames = std::max(hdr.FrameCount, 1u);
                        const float rawFrame = std::max(layerTime, 0.0f) * std::max(hdr.Fps, 1.0f);
                        frameIdx = vol.Looping
                            ? (static_cast<uint32_t>(rawFrame) % totalFrames)
                            : std::min(static_cast<uint32_t>(rawFrame), totalFrames - 1u);
                        const VolumeFrameRecord& rec = volAsset->GetFrame(frameIdx);
                        const glm::vec3 seqExtent = hdr.AabbMax - hdr.AabbMin;
                        const float seqMaxDim = std::max({ seqExtent.x, seqExtent.y, seqExtent.z, 1e-3f });
                        const glm::vec3 seqPivot = 0.5f * (hdr.AabbMin + hdr.AabbMax);
                        aabbMin = (rec.AabbMin - seqPivot) / seqMaxDim;
                        aabbMax = (rec.AabbMax - seqPivot) / seqMaxDim;
                        invMaxDensity = hdr.MaxDensity > 1e-4f ? (1.0f / hdr.MaxDensity) : 1.0f;
                        invMaxTemp = hdr.MaxTemperature > 1e-4f ? (1.0f / hdr.MaxTemperature) : 1.0f;
                    }
                    const glm::vec3 scaledMin = aabbMin * (vol.BoundsScale * scale * unit);
                    const glm::vec3 scaledExtent = glm::max((aabbMax - aabbMin) * (vol.BoundsScale * scale * unit), glm::vec3(0.01f * unit));
                    const glm::mat4 entityRel = Math::RelativeTo(layerWorld, renderOrigin);
                    const glm::mat4 boxToWorld = entityRel * glm::translate(glm::mat4(1.0f), scaledMin) * glm::scale(glm::mat4(1.0f), scaledExtent);

                    Renderer::GpuVolumeSubmission sub{};
                    sub.EntityId = layerKey;
                    sub.Asset = volAsset;
                    sub.FrameIndex = frameIdx;
                    sub.Params.model = boxToWorld;
                    sub.Params.invModel = glm::inverse(boxToWorld);
                    sub.Params.albedoAndDensity = glm::vec4(vol.Albedo * glm::vec3(tint), std::max(vol.DensityScale, 0.0f));
                    sub.Params.emissionParams = glm::vec4(std::max(vol.EmissionScale * intensityMul, 0.0f), vol.BlackbodyTemperature,
                                                          glm::clamp(vol.Anisotropy, -0.9f, 0.9f), std::max(vol.AmbientStrength, 0.0f));
                    sub.Params.marchParams = glm::vec4(static_cast<float>(std::clamp(vol.StepCount, 16u, 192u)),
                                                       static_cast<float>(std::clamp(vol.ShadowSteps, 0u, 16u)),
                                                       invMaxDensity, invMaxTemp);
                    m_renderer->SubmitHeterogeneousVolume(sub);
                    break;
                }
                case VfxLayerType::LocalFog:
                {
                    const LocalFogVolumeComponent& fog = layer.LocalFog;
                    if (!fog.Enabled)
                        break;
                    const glm::vec3 halfExtentsWU = glm::max(fog.Extents, glm::vec3(0.05f)) * (unit * scale);
                    const glm::mat4 model = Math::RelativeTo(layerWorld, renderOrigin) * glm::scale(glm::mat4(1.0f), halfExtentsWU);
                    shaderio::GpuLocalFogVolume gpu{};
                    gpu.invModel = glm::inverse(model);
                    gpu.albedoAndDensity = glm::vec4(fog.Albedo * glm::vec3(tint), std::max(fog.Density, 0.0f) / std::max(unit, 1e-4f));
                    gpu.emissiveAndFalloff = glm::vec4(fog.EmissiveColor * glm::vec3(tint) * (std::max(fog.EmissiveIntensity * intensityMul, 0.0f) / std::max(unit, 1e-4f)),
                                                       glm::clamp(fog.EdgeFalloff, 0.01f, 1.0f));
                    gpu.noiseParams = glm::vec4(glm::clamp(fog.NoiseStrength, 0.0f, 1.0f),
                                                std::max(fog.NoiseScale, 0.01f) / std::max(unit, 1e-4f),
                                                fog.NoiseSpeed,
                                                static_cast<float>(fog.Shape));
                    m_renderer->SubmitLocalFogVolume(gpu);
                    break;
                }
                case VfxLayerType::PointLight:
                    // Submitted in SubmitLights() so it participates in RT shadows, GI & deferred lighting.
                    break;
                }
            }
        }

        // The voxel world's debris (VX5 part 4b): stepped here (gravity, the voxels as obstacles) and drawn lit, one batch.
        if (m_VoxelDebris && !m_VoxelDebris->Pieces().empty() && m_VoxelWorld && m_VoxelWorld->IsReady() && m_VoxelWorld->World())
        {
            const float voxelSize = m_VoxelWorld->Desc().VoxelSize;
            m_VoxelDebris->Update(std::clamp(m_FrameInput.Timestep, 0.0f, 0.1f), *m_VoxelWorld->World(), 1.0f / voxelSize);
            const double unitsPerVoxel = static_cast<double>(WorldUnits::FromMeters(voxelSize));
            const glm::dvec3 origin = m_renderer->GetRenderOrigin();
            particles.clear();
            particles.reserve(m_VoxelDebris->Pieces().size());
            for (const Voxel::VoxelDebris::Piece& piece : m_VoxelDebris->Pieces())
            {
                shaderio::GpuParticle gpu{};
                gpu.position = glm::vec3(piece.Position * unitsPerVoxel - origin);
                gpu.previousPosition = glm::vec3(piece.Previous * unitsPerVoxel - origin);
                gpu.size = static_cast<float>(m_VoxelDebris->SizeOf(piece) * unitsPerVoxel);
                gpu.color = glm::vec4(glm::vec3(piece.Color), m_VoxelDebris->OpacityOf(piece));
                if (gpu.size > 0.0f && gpu.color.a > 0.0f)
                    particles.push_back(gpu);
            }
            Renderer::ParticleBatchSettings settings;
            settings.Additive = false; // (opaque-looking bits of ground, lit as the scene)
            settings.Lit = true;
            settings.Soft = false;
            if (!particles.empty())
                m_renderer->SubmitParticles(settings, particles);
        }
    }

    void Scene::StartTimelines()
    {
        m_TimelinesRunning = true;
        for (auto entity : m_Registry.view<TimelinePlayerComponent>())
        {
            auto& player = m_Registry.get<TimelinePlayerComponent>(entity);
            player.Time = 0.0f;
            player.Playing = player.PlayOnStart;
            player.FiredEvents.clear();
            player.AudioSections.clear();
        }
    }

    void Scene::StartAudio()
    {
        m_AudioRunning = true;
        for (auto handle : m_Registry.view<AudioSourceComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            if (m_Registry.get<AudioSourceComponent>(handle).PlayOnStart)
                PlayAudioSource(Entity(handle, this));
        }
    }

    void Scene::StopAudio()
    {
        if (!m_AudioRunning)
            return;
        m_AudioRunning = false;
        // Every game voice: the sources' and the scripts' one-shots alike.
        AudioEngine::StopGroup(NoxAudio::AudioVoiceGroup::Game);
        AudioEngine::SetGroupPaused(NoxAudio::AudioVoiceGroup::Game, false);
        AudioMixer::ResetGameState(); // the snapshot and the bus volumes the game set: back to the mix
        Input::SetGameCursorVisible(true);
        SpatialAudio::ClearInstances(); // the acoustic scene goes with the running scene
        SpatialAudio::ClearProbeBatches();
        m_AcousticEntries.clear();
        m_AcousticBatches.clear();
        m_PendingOneShots.clear();
        m_OneShotVoices.clear();
        m_GameSounds.clear();
        for (auto handle : m_Registry.view<AudioSourceComponent>())
        {
            auto& source = m_Registry.get<AudioSourceComponent>(handle);
            source.Voice = 0;
            source.PendingPlay = false;
            source.RuntimeParameters.clear();
        }
    }

    namespace
    {
        // The sound asset's priority and concurrency (Content Browser > Sound Settings, in the asset registry): instances of one
        // asset are counted together by the engine.
        void ApplySoundSettings(AudioPlayDesc& desc, AssetHandle sound)
        {
            desc.SoundAsset = static_cast<uint64_t>(sound);
            desc.Sound = AssetManager::GetMetadata(sound).AudioSettings.Sound;
        }
    }

    void Scene::PlayAudioSource(Entity entity)
    {
        if (!m_AudioRunning || !entity || !entity.HasComponent<AudioSourceComponent>() || m_Registry.all_of<InactiveInHierarchyComponent>(entity))
            return;
        auto& source = entity.GetComponent<AudioSourceComponent>();
        // Unity's Play: from the start, also when it is playing.
        AudioEngine::Stop(source.Voice);
        source.Voice = 0;
        source.PendingPlay = false;
        const AssetType type = source.Sound != 0 ? AssetManager::GetAssetType(source.Sound) : AssetType::None;
        AudioPlayDesc desc;
        if (type == AssetType::AudioGraph)
        {
            std::string error;
            desc.Graph = GetAudioGraphProgram(source.Sound, &error);
            if (!desc.Graph)
            {
                source.PendingPlay = error.empty(); // loading: plays once it is in (a graph that does not compile is in the log)
                return;
            }
            desc.GraphParameters = source.GraphParameters;
            for (const auto& [name, value] : source.RuntimeParameters)
                desc.GraphParameters[name] = value;
        }
        else if (type == AssetType::AudioClip)
        {
            const AssetState state = AssetManager::RequestAsset(source.Sound);
            if (state == AssetState::Failed)
                return;
            if (state != AssetState::Ready)
            {
                source.PendingPlay = true; // (UpdateAudio plays it once it is in)
                return;
            }
            desc.Clip = AssetManager::GetAsset<AudioClip>(source.Sound);
        }
        else
            return;
        desc.Volume = source.Volume;
        desc.Pitch = source.Pitch;
        desc.Loop = source.Loop;
        desc.Bus = source.Bus;
        desc.Group = NoxAudio::AudioVoiceGroup::Game;
        desc.Spatial = source.Spatial;
        desc.Spatialization = source.Spatialization;
        if (const auto* world = m_Registry.try_get<WorldTransformComponent>(entity))
            desc.Position = world->GetPosition();
        else
            desc.Position = entity.GetComponent<TransformComponent>().Translation;
        source.Environment = desc.Spatial ? AudioEnvironmentAt(desc.Position).Target : AudioVoiceEnvironment{};
        desc.Environment = source.Environment;
        ApplySoundSettings(desc, source.Sound);
        source.Voice = AudioEngine::Play(desc);
    }

    void Scene::StopAudioSource(Entity entity, float fadeOutSeconds)
    {
        if (!entity || !entity.HasComponent<AudioSourceComponent>())
            return;
        auto& source = entity.GetComponent<AudioSourceComponent>();
        AudioEngine::Stop(source.Voice, fadeOutSeconds);
        source.Voice = 0;
        source.PendingPlay = false;
    }

    bool Scene::IsAudioSourcePlaying(Entity entity) const
    {
        if (!entity || !entity.HasComponent<AudioSourceComponent>())
            return false;
        const auto& source = entity.GetComponent<AudioSourceComponent>();
        return source.PendingPlay || AudioEngine::IsPlaying(source.Voice);
    }

    void Scene::PlayOneShot(AssetHandle sound, const glm::dvec3& position, float volume, bool spatial, uint64_t bus)
    {
        AudioPlayDesc desc;
        desc.Volume = volume;
        desc.Bus = bus;
        desc.Spatial = spatial;
        desc.Position = position;
        PlayOneShot(sound, desc);
    }

    void Scene::PlayOneShot(AssetHandle sound, const AudioPlayDesc& desc)
    {
        const AssetType type = sound != 0 ? AssetManager::GetAssetType(sound) : AssetType::None;
        if (!m_AudioRunning || (type != AssetType::AudioClip && type != AssetType::AudioGraph))
            return;
        PendingOneShot shot;
        shot.Sound = sound;
        shot.Desc = desc;
        shot.Desc.Group = NoxAudio::AudioVoiceGroup::Game;
        ApplySoundSettings(shot.Desc, sound);
        if (!StartOneShot(shot))
            m_PendingOneShots.push_back(std::move(shot));
    }

    bool Scene::StartOneShot(PendingOneShot& shot)
    {
        if (AssetManager::GetAssetType(shot.Sound) == AssetType::AudioGraph)
        {
            std::string error;
            shot.Desc.Graph = GetAudioGraphProgram(shot.Sound, &error);
            if (!shot.Desc.Graph)
                return !error.empty(); // (done with it: it does not compile)
        }
        else
        {
            const AssetState state = AssetManager::RequestAsset(shot.Sound);
            if (state == AssetState::Failed)
                return true;
            if (state != AssetState::Ready)
                return false;
            shot.Desc.Clip = AssetManager::GetAsset<AudioClip>(shot.Sound);
        }
        if (shot.Desc.Spatial)
            shot.Desc.Environment = AudioEnvironmentAt(shot.Desc.Position).Target;
        if (const NoxAudio::AudioVoiceHandle voice = AudioEngine::Play(shot.Desc); voice && shot.Desc.Spatial)
            m_OneShotVoices.push_back({ voice, shot.Desc.Position, shot.Desc.Environment });
        return true;
    }

    void Scene::SetAudioSourceParameter(Entity entity, const std::string& name, const NodeGraphValue& value)
    {
        if (!entity || !entity.HasComponent<AudioSourceComponent>())
            return;
        auto& source = entity.GetComponent<AudioSourceComponent>();
        source.RuntimeParameters[name] = value;
        if (source.Voice == 0)
            return;
        if (const std::shared_ptr<const AudioGraphProgram> program = GetAudioGraphProgram(source.Sound))
            AudioEngine::SetGraphParameter(source.Voice, program->FindParameter(name), NodeGraphValueToFloat(value));
    }

    void Scene::FireAudioSourceParameter(Entity entity, const std::string& name)
    {
        if (!entity || !entity.HasComponent<AudioSourceComponent>())
            return;
        const auto& source = entity.GetComponent<AudioSourceComponent>();
        if (source.Voice == 0)
            return;
        if (const std::shared_ptr<const AudioGraphProgram> program = GetAudioGraphProgram(source.Sound))
            AudioEngine::FireGraphParameter(source.Voice, program->FindParameter(name));
    }

    std::string Scene::GetPhysicalSurface(Entity entity, int32_t submesh)
    {
        if (!entity)
            return "Default";
        // The body's override: the entity's, or (a collider of a compound) the nearest body's above it.
        for (Entity up = entity; up; up = up.GetParent())
        {
            if (const auto* body = m_Registry.try_get<RigidBody3DComponent>(up))
            {
                if (!body->PhysicalSurface.empty())
                    return body->PhysicalSurface;
                break;
            }
        }
        // The voxel world (VX4): its chunk bodies' triangles carry their voxel material -- that material's Footstep Surface (the
        // material ids of the world those bodies were built from).
        if (m_VoxelCollisionInPhysics && static_cast<entt::entity>(entity) == m_VoxelCollisionOwner && submesh >= 0)
        {
            const Voxel::VoxelMaterialTable& table = m_VoxelCollisionInPhysics->World()->MaterialTable();
            if (static_cast<size_t>(submesh) < table.Size() && !table.Get(static_cast<Voxel::MaterialId>(submesh)).FootstepSurface.empty())
                return table.Get(static_cast<Voxel::MaterialId>(submesh)).FootstepSurface;
            return "Default";
        }
        // The material hit: a mesh collider's triangle's submesh, else the entity's first drawn submesh.
        const auto* meshComponent = m_Registry.try_get<MeshComponent>(entity);
        const auto* meshCollider = m_Registry.try_get<MeshCollider3DComponent>(entity);
        AssetHandle mesh = 0;
        uint64_t slot = 0;
        if (meshCollider && submesh >= 0)
        {
            mesh = meshCollider->Mesh;
            slot = static_cast<uint64_t>(submesh);
        }
        else if (meshComponent)
        {
            mesh = meshComponent->Mesh;
            slot = meshComponent->SubmeshIndex;
        }
        AssetHandle material = 0;
        // The entity's override of that slot (when it draws the same mesh), else the mesh's own .nmat.
        if (const auto* overrides = m_Registry.try_get<MaterialComponent>(entity);
            overrides && meshComponent && meshComponent->Mesh == mesh && slot < overrides->MaterialAssets.size())
            material = overrides->MaterialAssets[slot];
        if (material == 0 && mesh != 0)
        {
            const AssetType type = AssetManager::GetAssetType(mesh);
            const std::vector<AssetHandle>* meshMaterials = nullptr;
            if (const StaticMesh* staticMesh = type == AssetType::StaticMesh ? AssetManager::FindLoadedAsset<StaticMesh>(mesh) : nullptr)
                meshMaterials = &staticMesh->GetMaterialAssets();
            else if (const Mesh* skinned = type == AssetType::Mesh ? AssetManager::FindLoadedAsset<Mesh>(mesh) : nullptr)
                meshMaterials = &skinned->GetMaterialAssets();
            if (meshMaterials && slot < meshMaterials->size())
                material = (*meshMaterials)[slot];
        }
        if (material != 0 && AssetManager::GetAssetType(material) == AssetType::Material)
        {
            std::string surface = AssetManager::GetMetadata(material).PhysicalSurface;
            if (!surface.empty())
                return surface;
        }
        return "Default";
    }

    bool Scene::GetBoneWorldPosition(entt::entity animatorEntity, const std::string& bone, glm::dvec3& out)
    {
        const auto* animator = m_Registry.try_get<AnimatorComponent>(animatorEntity);
        const Skeleton* skeleton = animator && animator->Skeleton != 0 ? AssetManager::FindLoadedAsset<Skeleton>(animator->Skeleton) : nullptr;
        if (!skeleton)
            return false;
        int32_t index = -1;
        for (const Node* node : skeleton->AllNodes)
        {
            if (node && node->Name == bone)
            {
                index = node->Index;
                break;
            }
        }
        if (index < 0)
            return false;
        // A model's joint entity (its world transform is current after propagation), else the animator's own pose in its space.
        if (!animator->NodeEntities.empty())
        {
            if (index >= static_cast<int32_t>(animator->NodeEntities.size()))
                return false;
            const auto joint = m_EntityMap.find(animator->NodeEntities[index]);
            if (joint == m_EntityMap.end() || !m_Registry.valid(joint->second))
                return false;
            const auto* world = m_Registry.try_get<WorldTransformComponent>(joint->second);
            if (!world)
                return false;
            out = world->GetPosition();
            return true;
        }
        const std::vector<glm::mat4>& globals = animator->Graph != 0 ? animator->GraphGlobalMatrices : animator->Animator.GetGlobalBoneTransforms();
        const auto* world = m_Registry.try_get<WorldTransformComponent>(animatorEntity);
        if (index >= static_cast<int32_t>(globals.size()) || !world)
            return false;
        out = glm::dvec3(world->WorldMatrix * glm::dvec4(glm::dvec3(globals[index][3]), 1.0));
        return true;
    }

    void Scene::PlayEventSounds()
    {
        auto random = [this]() { // [-1, 1) (xorshift)
            m_EventSoundRandom ^= m_EventSoundRandom << 13;
            m_EventSoundRandom ^= m_EventSoundRandom >> 17;
            m_EventSoundRandom ^= m_EventSoundRandom << 5;
            return static_cast<float>(m_EventSoundRandom >> 8) * (2.0f / 16777216.0f) - 1.0f;
        };
        const double now = static_cast<double>(std::chrono::steady_clock::now().time_since_epoch().count()) * 1e-9;

        // Impacts: each body with an Impact Sound that began a contact at Min Speed or faster (once per Cooldown).
        if (m_Physics3DScene)
        {
            // (in Play, DispatchPhysics3DEvents has taken this frame's for the scripts already)
            std::vector<PhysicsContact3D> contacts;
            m_Physics3DScene->TakeContacts(contacts);
            m_FrameContacts3D.insert(m_FrameContacts3D.end(), contacts.begin(), contacts.end());
            for (const PhysicsContact3D& contact : m_FrameContacts3D)
            {
                for (Entity entity : { contact.A, contact.B })
                {
                    if (!entity || !m_Registry.valid(entity) || m_Registry.all_of<InactiveInHierarchyComponent>(entity))
                        continue;
                    auto* impact = m_Registry.try_get<ImpactSoundComponent>(entity);
                    if (!impact || impact->Sound == 0 || contact.ApproachSpeed < impact->MinSpeed || now - impact->LastImpact < impact->Cooldown)
                        continue;
                    impact->LastImpact = now;
                    AudioPlayDesc desc;
                    desc.Volume = impact->Volume * std::clamp(contact.ApproachSpeed / std::max(impact->MaxSpeed, 0.01f), 0.0f, 1.0f);
                    desc.Pitch = std::max(1.0f + impact->PitchVariation * random(), 0.1f);
                    desc.Bus = impact->Bus;
                    desc.Spatial = true;
                    desc.Spatialization = impact->Spatialization;
                    desc.Position = contact.Position;
                    PlayOneShot(impact->Sound, desc);
                }
            }
            m_FrameContacts3D.clear();
        }

        // Play Sound notifies the animators crossed this frame (only a frame the animations stepped: a paused one keeps last frame's).
        if (m_FrameInput.StepAnimation)
        {
            const float meter = WorldUnits::FromMeters(1.0f);
            for (auto handle : m_Registry.view<AnimatorComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>))
            {
                const AnimatorComponent& animator = m_Registry.get<AnimatorComponent>(handle);
                for (const AnimationNotify& notify : animator.FiredNotifies)
                {
                    if (!notify.HasSound())
                        continue;
                    glm::dvec3 position = m_Registry.get<WorldTransformComponent>(handle).GetPosition();
                    if (!notify.Bone.empty())
                        GetBoneWorldPosition(handle, notify.Bone, position);
                    AssetHandle sound = notify.Sound;
                    if (notify.TraceSurface && !notify.SurfaceSounds.empty() && m_Physics3DScene)
                    {
                        // Down from just above the bone (it may be at or below the ground's surface), past it by Trace Distance.
                        const double up = 0.2 * meter;
                        RayCastHit hit;
                        if (m_Physics3DScene->RayCast(position + glm::dvec3(0.0, up, 0.0), glm::vec3(0.0f, -1.0f, 0.0f),
                                                      static_cast<float>(up) + std::max(notify.TraceDistance, 0.0f) * meter, hit))
                        {
                            bool onSelf = false; // (the character's own body: as the foot placement's rays)
                            for (Entity entity = hit.HitEntity; entity && !onSelf; entity = entity.GetParent())
                                onSelf = static_cast<entt::entity>(entity) == handle;
                            if (!onSelf)
                            {
                                const std::string surface = GetPhysicalSurface(hit.HitEntity, hit.Submesh);
                                for (const AnimationNotify::SurfaceSound& candidate : notify.SurfaceSounds)
                                {
                                    if (candidate.Sound != 0 && candidate.Surface == surface)
                                    {
                                        sound = candidate.Sound;
                                        break;
                                    }
                                }
                            }
                        }
                    }
                    if (sound == 0)
                        continue;
                    AudioPlayDesc desc;
                    desc.Volume = notify.Volume;
                    desc.Pitch = std::max(1.0f + notify.PitchVariation * random(), 0.1f);
                    desc.Spatial = true;
                    desc.Position = position;
                    PlayOneShot(sound, desc);
                }
            }
        }

        // Particle bursts.
        for (auto handle : m_Registry.view<ParticleEmitterComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            ParticleEmitterComponent& emitter = m_Registry.get<ParticleEmitterComponent>(handle);
            if (emitter.BurstSound == 0 || emitter.Simulation.BurstEvents == 0)
                continue;
            emitter.Simulation.BurstEvents = 0; // (played: a frame the particles do not step does not play it again)
            AudioPlayDesc desc;
            desc.Volume = emitter.BurstSoundVolume;
            desc.Spatial = true;
            desc.Position = m_Registry.get<WorldTransformComponent>(handle).GetPosition();
            PlayOneShot(emitter.BurstSound, desc);
        }
    }

    void Scene::UpdateAudio(const glm::dmat4& cameraWorld)
    {
        if (!m_AudioRunning)
            return;
        NOX_PROFILE_SCOPE("Update Audio");
        // Paused, the game's voices hold where they are (the UI bus plays on).
        AudioEngine::SetGroupPaused(NoxAudio::AudioVoiceGroup::Game, m_IsPaused);
        AudioEngine::SetGroupPaused(NoxAudio::AudioVoiceGroup::Music, m_IsPaused);

        glm::dmat4 listener = cameraWorld;
        for (auto handle : m_Registry.view<AudioListenerComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            listener = m_Registry.get<WorldTransformComponent>(handle).WorldMatrix;
            break;
        }
        // (the rotation without the scale)
        const glm::mat3 basis(glm::normalize(glm::vec3(listener[0])), glm::normalize(glm::vec3(listener[1])), glm::normalize(glm::vec3(listener[2])));
        AudioEngine::SetListener(glm::dvec3(listener[3]), glm::quat_cast(basis));
        m_AudioListenerPosition = glm::dvec3(listener[3]);
        UpdateAcousticScene();
        const auto now = std::chrono::steady_clock::now();
        const float deltaSeconds = m_AudioLastUpdate == std::chrono::steady_clock::time_point{} ? 0.0f
            : std::min(std::chrono::duration<float>(now - m_AudioLastUpdate).count(), 0.25f);
        m_AudioLastUpdate = now;

        // Audio Volumes: each 3D voice's filtering and reverb send, blending toward where the volumes now want it.
        auto blend = [deltaSeconds](AudioVoiceEnvironment& current, const AudioEnvironment& wanted)
        {
            const float t = std::clamp(deltaSeconds / std::max(wanted.FadeTime, 1e-3f), 0.0f, 1.0f);
            current.Volume += (wanted.Target.Volume - current.Volume) * t;
            current.LowPassHz *= std::pow(std::max(wanted.Target.LowPassHz, 10.0f) / std::max(current.LowPassHz, 10.0f), t); // (in octaves)
            if (current.SendBus != wanted.Target.SendBus)
            {
                // Out of one reverb's room into another's: the old send fades out first, then the new one fades in.
                current.SendLevel -= std::min(current.SendLevel, t);
                if (current.SendLevel <= 1e-4f)
                    current.SendBus = wanted.Target.SendBus;
            }
            else
                current.SendLevel += (wanted.Target.SendLevel - current.SendLevel) * t;
        };

        PlayEventSounds();
        GameMusic::Update();
        UpdateGameSounds(blend);

        // One-shots whose sound has come in since.
        std::erase_if(m_PendingOneShots, [this](PendingOneShot& shot) { return StartOneShot(shot); });

        for (auto handle : m_Registry.view<AudioSourceComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            auto& source = m_Registry.get<AudioSourceComponent>(handle);
            if (source.PendingPlay)
                PlayAudioSource(Entity(handle, this));
            if (source.Voice == 0)
                continue;
            if (!AudioEngine::IsPlaying(source.Voice))
            {
                source.Voice = 0; // (a one-shot that ended)
                continue;
            }
            // What the Inspector or a script changed while it plays.
            if (const auto* world = m_Registry.try_get<WorldTransformComponent>(handle))
            {
                AudioEngine::SetPosition(source.Voice, world->GetPosition());
                if (source.Spatial)
                {
                    blend(source.Environment, AudioEnvironmentAt(world->GetPosition()));
                    AudioEngine::SetVoiceEnvironment(source.Voice, source.Environment);
                }
            }
            AudioEngine::SetVolume(source.Voice, source.Volume);
            AudioEngine::SetPitch(source.Voice, source.Pitch);
            AudioEngine::SetLoop(source.Voice, source.Loop);
            AudioEngine::SetSpatialization(source.Voice, source.Spatialization);
        }
        std::erase_if(m_OneShotVoices, [&](OneShotVoice& shot)
        {
            if (!AudioEngine::IsPlaying(shot.Voice))
                return true;
            blend(shot.Environment, AudioEnvironmentAt(shot.Position));
            AudioEngine::SetVoiceEnvironment(shot.Voice, shot.Environment);
            return false;
        });
    }

    bool Scene::ResolveAcousticMaterials(entt::entity entity, std::vector<NoxAudio::AcousticMaterial>& outMaterials) const
    {
        // Each submesh's material as the renderer picks it (the entity's override, else the mesh's .nmat, else the material cooked
        // into the mesh); its acoustic material from the material asset's registry entry, Auto resolved from how it looks.
        const MeshComponent& component = m_Registry.get<MeshComponent>(entity);
        const AssetType type = AssetManager::GetAssetType(component.Mesh);
        const StaticMesh* staticMesh = type == AssetType::StaticMesh ? AssetManager::FindLoadedAsset<StaticMesh>(component.Mesh) : nullptr;
        const Mesh* mesh = type == AssetType::Mesh ? AssetManager::FindLoadedAsset<Mesh>(component.Mesh) : nullptr;
        if (!staticMesh && !mesh)
            return false; // (not loaded yet: tried again next frame)
        const uint64_t total = staticMesh ? staticMesh->GetSubMeshCount() : mesh->GetSubMeshCount();
        const std::vector<AssetHandle>& meshMaterials = staticMesh ? staticMesh->GetMaterialAssets() : mesh->GetMaterialAssets();
        const MaterialComponent* overrides = m_Registry.try_get<MaterialComponent>(entity);
        const uint64_t first = std::min<uint64_t>(component.SubmeshIndex, total);
        const uint64_t count = component.SubmeshCount == UINT32_MAX ? total : std::max(component.SubmeshCount, 1u);
        const uint64_t last = std::min(first + count, total);
        outMaterials.clear();
        for (uint64_t submesh = first; submesh < last; ++submesh)
        {
            AssetHandle asset = overrides && submesh < overrides->MaterialAssets.size() ? overrides->MaterialAssets[submesh] : AssetHandle(0);
            if (asset == 0 && submesh < meshMaterials.size())
                asset = meshMaterials[submesh];
            const MaterialData* data = staticMesh ? &staticMesh->GetMaterial(submesh) : &mesh->GetMaterial(submesh);
            NoxAudio::AcousticMaterial chosen = NoxAudio::AcousticMaterial::Auto;
            if (asset != 0 && AssetManager::GetAssetType(asset) == AssetType::Material)
            {
                chosen = AssetManager::GetMetadata(asset).AudioSettings.Acoustic;
                if (const Material* material = AssetManager::FindLoadedAsset<Material>(asset))
                    data = &material->GetData();
            }
            outMaterials.push_back(ResolveAcousticMaterial(chosen, data->MetallicFactor, data->TransmissionFactor, data->Mode == AlphaMode::Blend));
        }
        return !outMaterials.empty();
    }

    void Scene::UpdateAcousticScene()
    {
        if (!SpatialAudio::IsAvailable())
            return;
        NOX_PROFILE_SCOPE("Acoustic Scene");
        const uint64_t frame = ++m_AcousticFrame;
        const bool materialsChanged = SpatialAudio::GetMaterialVersion() != m_AcousticMaterialVersion;
        m_AcousticMaterialVersion = SpatialAudio::GetMaterialVersion();
        auto underAnimator = [this](entt::entity entity)
        {
            for (int depth = 0; entity != entt::null && depth < 1024; ++depth)
            {
                if (m_Registry.all_of<AnimatorComponent>(entity))
                    return true;
                const auto* relationship = m_Registry.try_get<RelationshipComponent>(entity);
                if (!relationship || relationship->Parent == 0)
                    return false;
                const auto found = m_EntityMap.find(relationship->Parent);
                entity = found != m_EntityMap.end() ? found->second : entt::null;
            }
            return false;
        };
        // Static meshes (skinned and animated ones are left out, as Steam Audio's plugins and HLODs leave them).
        for (auto handle : m_Registry.view<MeshComponent, WorldTransformComponent, IDComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            const MeshComponent& component = m_Registry.get<MeshComponent>(handle);
            const uint64_t key = static_cast<uint64_t>(m_Registry.get<IDComponent>(handle).ID);
            const glm::dmat4& world = m_Registry.get<WorldTransformComponent>(handle).WorldMatrix;
            AcousticEntry& entry = m_AcousticEntries[key];
            const bool rebuild = entry.Seen == 0 || entry.Mesh != component.Mesh || entry.FirstSubmesh != component.SubmeshIndex ||
                                 entry.SubmeshCount != component.SubmeshCount || (materialsChanged && entry.Placed);
            entry.Seen = frame;
            if (rebuild)
            {
                const AssetType type = AssetManager::GetAssetType(component.Mesh);
                if ((type != AssetType::StaticMesh && type != AssetType::Mesh) || underAnimator(handle))
                {
                    entry.Mesh = component.Mesh; // (looked at: not acoustic geometry)
                    entry.FirstSubmesh = component.SubmeshIndex;
                    entry.SubmeshCount = component.SubmeshCount;
                    continue;
                }
                if (!ResolveAcousticMaterials(handle, entry.Materials))
                {
                    entry.Mesh = 0; // (its mesh is still loading: again next frame)
                    continue;
                }
                entry.Mesh = component.Mesh;
                entry.FirstSubmesh = component.SubmeshIndex;
                entry.SubmeshCount = component.SubmeshCount;
            }
            else if (!entry.Placed || entry.World == world)
                continue;
            entry.World = world;
            entry.Placed = true;
            SpatialAudio::Instance instance;
            instance.Mesh = component.Mesh;
            instance.FirstSubmesh = component.SubmeshIndex;
            instance.SubmeshCount = component.SubmeshCount;
            instance.Materials = entry.Materials;
            instance.World = world;
            SpatialAudio::SetInstance(key, instance);
        }
        // Gone (destroyed, switched off, its cell unloaded): out of the acoustic scene.
        for (auto it = m_AcousticEntries.begin(); it != m_AcousticEntries.end();)
        {
            if (it->second.Seen == frame)
            {
                ++it;
                continue;
            }
            if (it->second.Placed)
                SpatialAudio::RemoveInstance(it->first);
            it = m_AcousticEntries.erase(it);
        }
        // Acoustic Probe Volumes' baked data (A4c): in the simulation while their entity is (its level, its cell).
        std::unordered_map<uint64_t, AssetHandle> batches;
        for (auto handle : m_Registry.view<AcousticProbeVolumeComponent, IDComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            const AssetHandle baked = m_Registry.get<AcousticProbeVolumeComponent>(handle).BakedData;
            if (baked == 0 || AssetManager::GetAssetType(baked) != AssetType::AcousticData)
                continue;
            const uint64_t key = static_cast<uint64_t>(m_Registry.get<IDComponent>(handle).ID);
            const AssetState state = AssetManager::RequestAsset(baked);
            if (state == AssetState::Ready)
            {
                const auto found = m_AcousticBatches.find(key);
                if (found == m_AcousticBatches.end() || found->second != baked)
                    SpatialAudio::SetProbeBatch(key, AssetManager::GetAsset<AcousticData>(baked));
                batches[key] = baked;
            }
            else if (const auto found = m_AcousticBatches.find(key); found != m_AcousticBatches.end() && found->second == baked)
                batches[key] = baked; // (still in)
        }
        for (const auto& [key, baked] : m_AcousticBatches)
            if (!batches.contains(key))
                SpatialAudio::RemoveProbeBatch(key);
        m_AcousticBatches = std::move(batches);
        SpatialAudio::UpdateScene(m_AudioListenerPosition);
    }

    uint32_t Scene::GatherAcousticInstances(std::vector<AcousticInstance>& out)
    {
        // The same meshes UpdateAcousticScene places: static, not under an animator, active.
        uint32_t loading = 0;
        for (auto handle : m_Registry.view<MeshComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            const MeshComponent& component = m_Registry.get<MeshComponent>(handle);
            const AssetType type = AssetManager::GetAssetType(component.Mesh);
            if (type != AssetType::StaticMesh && type != AssetType::Mesh)
                continue;
            bool animated = false;
            entt::entity walk = handle;
            for (int depth = 0; walk != entt::null && depth < 1024 && !animated; ++depth)
            {
                animated = m_Registry.all_of<AnimatorComponent>(walk);
                const auto* relationship = m_Registry.try_get<RelationshipComponent>(walk);
                if (!relationship || relationship->Parent == 0)
                    break;
                const auto found = m_EntityMap.find(relationship->Parent);
                walk = found != m_EntityMap.end() ? found->second : entt::null;
            }
            if (animated)
                continue;
            AcousticInstance instance;
            if (!ResolveAcousticMaterials(handle, instance.Materials))
            {
                ++loading;
                continue;
            }
            instance.Mesh = component.Mesh;
            instance.FirstSubmesh = component.SubmeshIndex;
            instance.SubmeshCount = component.SubmeshCount;
            instance.World = m_Registry.get<WorldTransformComponent>(handle).WorldMatrix;
            out.push_back(std::move(instance));
        }
        return loading;
    }

    Scene::AudioEnvironment Scene::AudioEnvironmentAt(const glm::dvec3& position) const
    {
        // The highest-priority volume containing a point (the first one found among equals).
        auto volumeAt = [this](const glm::dvec3& point) -> const AudioVolumeComponent*
        {
            const AudioVolumeComponent* best = nullptr;
            for (auto handle : m_Registry.view<AudioVolumeComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>))
            {
                const auto& volume = m_Registry.get<AudioVolumeComponent>(handle);
                if (best && volume.Priority <= best->Priority)
                    continue;
                const glm::vec3 local = glm::vec3(glm::inverse(m_Registry.get<WorldTransformComponent>(handle).WorldMatrix) * glm::dvec4(point, 1.0));
                if (glm::all(glm::lessThanEqual(glm::abs(local), volume.HalfExtents)))
                    best = &volume;
            }
            return best;
        };
        const AudioVolumeComponent* sound = volumeAt(position);
        const AudioVolumeComponent* listener = volumeAt(m_AudioListenerPosition);
        AudioEnvironment environment;
        if (sound && sound->ReverbBus != 0)
        {
            environment.Target.SendBus = sound->ReverbBus;
            environment.Target.SendLevel = std::max(sound->ReverbSend, 0.0f);
        }
        if (sound != listener)
        {
            // Through the walls (Unreal's interior settings): out of the listener's room, into the sound's.
            if (listener)
            {
                environment.Target.Volume *= std::max(listener->ExteriorVolume, 0.0f);
                environment.Target.LowPassHz = std::min(environment.Target.LowPassHz, listener->ExteriorLowPass);
            }
            if (sound)
            {
                environment.Target.Volume *= std::max(sound->InteriorVolume, 0.0f);
                environment.Target.LowPassHz = std::min(environment.Target.LowPassHz, sound->InteriorLowPass);
            }
        }
        const AudioVolumeComponent* timing = listener ? listener : sound;
        environment.FadeTime = timing ? timing->FadeTime : 0.5f;
        return environment;
    }

    void Scene::OnAudioSourceDestroyed(entt::registry& registry, entt::entity entity)
    {
        // Removed or its entity destroyed: its sound goes with it (Unity's).
        AudioEngine::Stop(registry.get<AudioSourceComponent>(entity).Voice);
    }

    Entity Scene::FindTimelineTarget(Entity player, const std::string& path)
    {
        // Names separated by '/', each one a child of the one before ("" = the player).
        Entity current = player;
        size_t start = 0;
        while (current && start < path.size())
        {
            const size_t end = std::min(path.find('/', start), path.size());
            const std::string name = path.substr(start, end - start);
            start = end + 1;
            if (name.empty())
                continue;
            Entity found;
            if (current.HasComponent<RelationshipComponent>())
            {
                for (UUID childID : current.GetComponent<RelationshipComponent>().Children)
                {
                    Entity child = GetEntityByUUID(childID);
                    if (child && child.HasComponent<TagComponent>() && child.GetComponent<TagComponent>().Tag == name)
                    {
                        found = child;
                        break;
                    }
                }
            }
            current = found;
        }
        return current;
    }

    namespace
    {
        // A Sub-Timeline track's child, when it is loaded (requested otherwise).
        const Timeline* SubTimelineOf(const TimelineTrack& track, std::vector<AssetHandle>& missing)
        {
            const AssetHandle child = static_cast<AssetHandle>(std::strtoull(track.Parameter.c_str(), nullptr, 10));
            if (child == 0)
                return nullptr;
            const Timeline* timeline = AssetManager::FindLoadedAsset<Timeline>(child);
            if (!timeline)
                missing.push_back(child);
            return timeline;
        }
    }

    void Scene::CollectTimelineEvents(const Timeline& timeline, float from, float to, bool wrapped, std::vector<std::string>& out, int depth)
    {
        for (const TimelineTrack& track : timeline.Tracks)
        {
            TimelineEvaluation::CollectEvents(track, from, to, wrapped, out);
            if (track.Property != TimelineProperty::SubTimeline || track.Muted || depth >= 8)
                continue;
            const Timeline* child = SubTimelineOf(track, m_MissingAssets.Local());
            float childTo = 0.0f;
            int section = -1;
            if (!child || !TimelineEvaluation::SubTimelineAt(track, to, child->Duration, childTo, &section))
                continue;
            // From where the playhead was in the same section; entering one, from just before the section's start in the child.
            float childFrom = 0.0f;
            int previousSection = -1;
            if (wrapped || !TimelineEvaluation::SubTimelineAt(track, from, child->Duration, childFrom, &previousSection) || previousSection != section)
                childFrom = track.Keys[section].Value.y - 1e-4f;
            CollectTimelineEvents(*child, childFrom, childTo, childTo < childFrom, out, depth + 1);
        }
    }

    void Scene::ApplyTimeline(Entity player, const Timeline& timeline, float time, bool cameraCuts, int depth)
    {
        for (const TimelineTrack& track : timeline.Tracks)
        {
            if (track.Muted || track.Keys.empty() || track.Property == TimelineProperty::Event)
                continue;
            if (track.Property == TimelineProperty::SubTimeline)
            {
                // The child timeline at its own time, its targets found from this track's target (one door sequence on any door).
                const Timeline* child = depth < 8 ? SubTimelineOf(track, m_MissingAssets.Local()) : nullptr;
                float childTime = 0.0f;
                Entity root = child ? FindTimelineTarget(player, track.Target) : Entity();
                if (root && TimelineEvaluation::SubTimelineAt(track, time, child->Duration, childTime))
                    ApplyTimeline(root, *child, childTime, cameraCuts, depth + 1);
                continue;
            }
            if (track.Property == TimelineProperty::CameraCut)
            {
                // The camera the cut names becomes the primary one (the others stop being primary), only when it changes.
                const std::string* path = cameraCuts ? TimelineEvaluation::CameraCutAt(track, time) : nullptr;
                Entity camera = path ? FindTimelineTarget(player, *path) : Entity();
                if (camera && camera.HasComponent<CameraComponent>() && GetPrimaryCameraEntity() != camera)
                {
                    for (auto handle : m_Registry.view<CameraComponent>())
                        m_Registry.get<CameraComponent>(handle).Primary = false;
                    camera.GetComponent<CameraComponent>().Primary = true;
                }
                continue;
            }
            Entity target = FindTimelineTarget(player, track.Target);
            if (!target)
                continue;

            const glm::vec4 value = TimelineEvaluation::Evaluate(track, time);
            switch (track.Property)
            {
            case TimelineProperty::Translation:
            case TimelineProperty::Rotation:
            case TimelineProperty::Scale:
            {
                if (!target.HasComponent<TransformComponent>())
                    break;
                auto& transform = target.GetComponent<TransformComponent>();
                if (track.Property == TimelineProperty::Translation)
                    transform.Translation = glm::vec3(value);
                else if (track.Property == TimelineProperty::Rotation)
                    transform.Rotation = glm::radians(glm::vec3(value));
                else
                    transform.Scale = glm::vec3(value);
                // Every entity has one from its creation: no component is added from this (possibly worker) thread.
                if (auto* dirty = m_Registry.try_get<DirtyTransformComponent>(target))
                    dirty->isDirty = true;
                break;
            }
            case TimelineProperty::LightColor:
                if (target.HasComponent<DirectionalLightComponent>())
                    target.GetComponent<DirectionalLightComponent>().Color = glm::vec3(value);
                if (target.HasComponent<PointLightComponent>())
                    target.GetComponent<PointLightComponent>().Color = glm::vec3(value);
                if (target.HasComponent<SpotLightComponent>())
                    target.GetComponent<SpotLightComponent>().Color = glm::vec3(value);
                break;
            case TimelineProperty::LightIntensity:
                if (target.HasComponent<DirectionalLightComponent>())
                    target.GetComponent<DirectionalLightComponent>().Intensity = value.x;
                if (target.HasComponent<PointLightComponent>())
                    target.GetComponent<PointLightComponent>().Intensity = value.x;
                if (target.HasComponent<SpotLightComponent>())
                    target.GetComponent<SpotLightComponent>().Intensity = value.x;
                break;
            case TimelineProperty::CameraFOV:
                if (target.HasComponent<CameraComponent>())
                    target.GetComponent<CameraComponent>().Camera.SetPerspectiveVerticalFOV(glm::radians(glm::clamp(value.x, 1.0f, 179.0f)));
                break;
            case TimelineProperty::MorphWeight:
                if (target.HasComponent<MeshComponent>() && !track.Parameter.empty())
                    target.GetComponent<MeshComponent>().SequencerMorphWeights[track.Parameter] = value.x;
                break;
            case TimelineProperty::MaterialParameter:
            {
                // Every slot; the entity draws with records of its own from the next registration (Scene's step 7), refreshed each frame.
                const MaterialParameter parameter = MaterialParameters::FromName(track.Parameter);
                if (parameter == MaterialParameter::Count || !target.HasComponent<MaterialComponent>())
                    break;
                std::vector<MaterialComponent::Parameter>& values = target.GetComponent<MaterialComponent>().SequencerParameters;
                auto found = std::find_if(values.begin(), values.end(), [&](const MaterialComponent::Parameter& p) { return p.Name == parameter && p.Slot == UINT32_MAX; });
                if (found == values.end())
                    found = values.insert(values.end(), MaterialComponent::Parameter{ parameter, value, UINT32_MAX });
                found->Value = value;
                break;
            }
            case TimelineProperty::ComponentProperty:
            {
                const TypeDesc* type = nullptr;
                const FieldDesc* field = nullptr;
                if (TimelineEvaluation::ResolveComponentProperty(track.Parameter, type, field) && type->EntityOps.Get)
                {
                    if (void* comp = type->EntityOps.Get(target))
                    {
                        TimelineEvaluation::WriteComponentProperty(*field, comp, value);
                        if (type->OnPostEditInstance)
                            type->OnPostEditInstance(comp);
                        if (type->EntityOps.OnPostEdit)
                            type->EntityOps.OnPostEdit(*this, target);
                    }
                }
                break;
            }
            default:
                break;
            }
        }
    }

    void Scene::PreviewTimeline(Entity player, float time)
    {
        if (!player || !player.HasComponent<TimelinePlayerComponent>())
            return;
        if (const Timeline* timeline = AssetManager::FindLoadedAsset<Timeline>(player.GetComponent<TimelinePlayerComponent>().Timeline))
            ApplyTimeline(player, *timeline, time);
    }

    void Scene::UpdateTimelines()
    {
        if (!m_TimelinesRunning || !m_FrameInput.StepAnimation)
            return;

        const float ts = m_FrameInput.Timestep;
        std::vector<AssetHandle>& missingAssets = m_MissingAssets.Local();
        for (auto handle : m_Registry.view<TimelinePlayerComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            auto& player = m_Registry.get<TimelinePlayerComponent>(handle);
            player.FiredEvents.clear();
            if (player.Timeline == 0)
                continue;
            const Timeline* timeline = AssetManager::FindLoadedAsset<Timeline>(player.Timeline);
            if (!timeline)
            {
                missingAssets.push_back(player.Timeline);
                continue;
            }

            // Advance (looping, or stopping at either end), then pose everything the tracks drive.
            const float previous = player.Time;
            bool wrapped = false;
            if (player.Playing)
            {
                const float duration = std::max(timeline->Duration, 0.01f);
                player.Time += ts * player.Speed;
                if (player.Time > duration || player.Time < 0.0f)
                {
                    if (timeline->Loop)
                    {
                        player.Time = std::fmod(std::fmod(player.Time, duration) + duration, duration);
                        wrapped = true;
                    }
                    else
                    {
                        player.Time = std::clamp(player.Time, 0.0f, duration);
                        player.Playing = false;
                    }
                }
                CollectTimelineEvents(*timeline, previous, player.Time, wrapped, player.FiredEvents);
            }

            ApplyTimeline(Entity(handle, this), *timeline, player.Time, true);
            UpdateTimelineAudio(Entity(handle, this), player, *timeline);
        }
    }

    namespace
    {
        // A section's sound length for TimelineEvaluation::AudioSectionAt: a clip's duration once loaded; an audio graph has none (it
        // plays until its section's Length, or the next section).
        float TimelineSoundLength(AssetHandle sound)
        {
            if (AssetManager::GetAssetType(sound) != AssetType::AudioClip)
                return 0.0f;
            const AudioClip* clip = AssetManager::FindLoadedAsset<AudioClip>(sound);
            return clip ? clip->GetDuration() : 0.0f;
        }
    }

    void Scene::CollectTimelineAudio(Entity playerEntity, const Timeline& timeline, float time, std::vector<TimelineAudioSection>& out)
    {
        auto mix = [](uint64_t seed, uint64_t value) { return (seed ^ value) * 1099511628211ull; }; // FNV-1a step
        auto collect = [&](auto& self, const Timeline& current, Entity root, float at, uint64_t path, int depth) -> void
        {
            for (size_t index = 0; index < current.Tracks.size(); ++index)
            {
                const TimelineTrack& track = current.Tracks[index];
                if (track.Muted || track.Keys.empty())
                    continue;
                const uint64_t trackPath = mix(path, index + 1);
                if (track.Property == TimelineProperty::SubTimeline && depth < 8)
                {
                    const Timeline* child = SubTimelineOf(track, m_MissingAssets.Local());
                    float childTime = 0.0f;
                    if (child && TimelineEvaluation::SubTimelineAt(track, at, child->Duration, childTime))
                        if (Entity target = FindTimelineTarget(root, track.Target))
                            self(self, *child, target, childTime, trackPath, depth + 1);
                }
                else if (track.Property == TimelineProperty::Audio)
                {
                    int section = -1;
                    float soundTime = 0.0f;
                    if (TimelineEvaluation::AudioSectionAt(track, at, &TimelineSoundLength, section, soundTime))
                    {
                        Entity target = FindTimelineTarget(root, track.Target);
                        out.push_back({ mix(trackPath, static_cast<uint64_t>(section) + 1), &track.Keys[section], soundTime,
                                        target ? target.GetUUID() : UUID(0) });
                    }
                }
            }
        };
        collect(collect, timeline, playerEntity, time, 1469598103934665603ull, 0);
    }

    void Scene::SyncTimelineAudio(const std::vector<TimelineAudioSection>& wanted, std::unordered_map<uint64_t, TimelineAudioVoice>& sections,
                                  NoxAudio::AudioVoiceGroup group)
    {
        // Sections no longer wanted stop (a short fade); a wanted one whose sound time jumped (a loop, a seek) starts over.
        for (auto it = sections.begin(); it != sections.end();)
        {
            const auto found = std::find_if(wanted.begin(), wanted.end(), [&](const TimelineAudioSection& w) { return w.Id == it->first; });
            const bool jumped = found != wanted.end() && (found->SoundTime < it->second.SoundTime - 0.05f || found->SoundTime > it->second.SoundTime + 0.5f);
            if (found == wanted.end() || jumped)
            {
                AudioEngine::Stop(it->second.Voice, 0.1f);
                it = sections.erase(it);
                continue;
            }
            it->second.SoundTime = found->SoundTime;
            ++it;
        }
        for (const TimelineAudioSection& section : wanted)
        {
            const TimelineKey& key = *section.Key;
            Entity target = section.Target != 0 ? GetEntityByUUID(section.Target) : Entity();
            const bool spatial = key.Value.w > 0.5f && target;
            const glm::dvec3 position = spatial && target.HasComponent<WorldTransformComponent>()
                ? target.GetComponent<WorldTransformComponent>().GetPosition() : glm::dvec3(0.0);
            if (const auto playing = sections.find(section.Id); playing != sections.end())
            {
                if (spatial)
                    AudioEngine::SetPosition(playing->second.Voice, position); // (follows its target)
                continue;
            }
            // Started from where the section is now (a clip; an audio graph from its beginning), once its sound is in.
            AudioPlayDesc desc;
            if (AssetManager::GetAssetType(key.Asset) == AssetType::AudioGraph)
            {
                std::string error;
                desc.Graph = GetAudioGraphProgram(key.Asset, &error);
                if (!desc.Graph)
                {
                    if (!error.empty())
                        sections[section.Id] = { 0, section.SoundTime }; // (does not compile: in the log, not retried)
                    continue;
                }
            }
            else
            {
                const AssetState state = AssetManager::RequestAsset(key.Asset);
                if (state != AssetState::Ready)
                {
                    if (state == AssetState::Failed)
                        sections[section.Id] = { 0, section.SoundTime };
                    continue; // (loading: started next frame, from where the section is then)
                }
                desc.Clip = AssetManager::GetAsset<AudioClip>(key.Asset);
                desc.StartTime = section.SoundTime;
            }
            desc.Volume = key.Value.z;
            desc.Group = group;
            desc.Spatial = spatial;
            desc.Position = position;
            if (spatial)
                desc.Environment = AudioEnvironmentAt(position).Target;
            ApplySoundSettings(desc, key.Asset);
            sections[section.Id] = { AudioEngine::Play(desc), section.SoundTime };
        }
    }

    void Scene::UpdateTimelineAudio(Entity playerEntity, TimelinePlayerComponent& player, const Timeline& timeline)
    {
        if (!m_AudioRunning)
            return;
        // None while the player is paused or stopped (UE stops a sequence's audio on pause).
        std::vector<TimelineAudioSection> wanted;
        if (player.Playing)
            CollectTimelineAudio(playerEntity, timeline, player.Time, wanted);
        SyncTimelineAudio(wanted, player.AudioSections, NoxAudio::AudioVoiceGroup::Game);
    }

    void Scene::UpdateAnimators()
    {
        if (!m_FrameInput.StepAnimation)
            return;

        // Animators update in parallel (Unreal evaluates each skeletal mesh's animation as a task of its own). The ones that write into
        // the same node table -- one imported model's joints and nodes: its skinned meshes in graph mode, its node clips, root motion on
        // its nodes -- update one after another in one task, in registry order as before; any other two write different entities.
        auto view = m_Registry.view<AnimatorComponent>(entt::exclude<InactiveInHierarchyComponent>); // switched off: not animated
        m_AnimatorOrder.clear();
        for (auto entity : view)
        {
            const AnimatorComponent& animator = view.get<AnimatorComponent>(entity);
            if (animator.NodeEntities.empty())
                m_AnimatorOrder.push_back({ false, static_cast<uint64_t>(entt::to_integral(entity)), entity });
            else
                m_AnimatorOrder.push_back({ true, static_cast<uint64_t>(animator.NodeEntities.front()), entity });
        }
        if (m_AnimatorOrder.empty())
            return;
        std::stable_sort(m_AnimatorOrder.begin(), m_AnimatorOrder.end(), [](const AnimatorTask& a, const AnimatorTask& b)
        {
            return a.SharesNodeTable != b.SharesNodeTable ? a.SharesNodeTable < b.SharesNodeTable : a.Key < b.Key;
        });
        m_AnimatorGroups.clear();
        for (uint32_t index = 0; index < m_AnimatorOrder.size(); ++index)
        {
            if (index == 0 || m_AnimatorOrder[index].SharesNodeTable != m_AnimatorOrder[index - 1].SharesNodeTable ||
                m_AnimatorOrder[index].Key != m_AnimatorOrder[index - 1].Key)
                m_AnimatorGroups.push_back(index);
        }
        m_AnimatorGroups.push_back(static_cast<uint32_t>(m_AnimatorOrder.size()));

        // The pools the animators look components up in, made before the tasks: looking up a component whose pool does not exist yet
        // creates the pool, which is not thread-safe.
        m_Registry.storage<TransformComponent>();
        m_Registry.storage<DirtyTransformComponent>();
        m_Registry.storage<WorldTransformComponent>();
        m_Registry.storage<CharacterController3DComponent>();
        m_Registry.storage<MeshComponent>();

        const float ts = m_FrameInput.Timestep;
        const uint32_t groupCount = static_cast<uint32_t>(m_AnimatorGroups.size() - 1);
        NoxTasks::JobSystem::Get().ParallelFor("Animators", groupCount, AnimatorGroupsPerTask, [&](uint32_t, uint32_t begin, uint32_t end)
        {
            for (uint32_t group = begin; group < end; ++group)
            {
                for (uint32_t index = m_AnimatorGroups[group]; index < m_AnimatorGroups[group + 1]; ++index)
                {
                    const entt::entity entity = m_AnimatorOrder[index].Entity;
                    UpdateAnimator(entity, view.get<AnimatorComponent>(entity), ts);
                }
            }
        });

        // Foot Placement's rays (main thread: physics is not stepping now), answered for the next frame. Down from above each foot, in
        // world space; a hit on the character itself (its own colliders) counts as none.
        for (const AnimatorTask& task : m_AnimatorOrder)
        {
            AnimatorComponent& animator = view.get<AnimatorComponent>(task.Entity);
            AnimationGraphInstance& graph = animator.GraphInstance;
            if (graph.FootProbes.empty() && graph.FootGround.empty())
                continue;
            graph.FootGround.clear();
            if (!m_Physics3DScene || graph.FootProbes.empty())
                continue;
            const auto* world = m_Registry.try_get<WorldTransformComponent>(task.Entity);
            const glm::dmat4 toWorld = world ? world->WorldMatrix : glm::dmat4(1.0);
            const glm::dmat4 toModel = glm::inverse(toWorld);
            const glm::dmat3 normalToModel = glm::transpose(glm::dmat3(toWorld));
            const double meter = static_cast<double>(WorldUnits::FromMeters(1.0f));
            const UUID self = m_Registry.get<IDComponent>(task.Entity).ID;
            for (const AnimFootProbe& probe : graph.FootProbes)
            {
                const glm::dvec3 foot = glm::dvec3(toWorld * glm::dvec4(glm::dvec3(probe.Position), 1.0));
                const glm::dvec3 start = foot + glm::dvec3(0.0, static_cast<double>(probe.Up) * meter, 0.0);
                const float length = static_cast<float>(static_cast<double>(probe.Up + probe.Down) * meter);
                AnimFootGround& ground = graph.FootGround[probe.Bone];
                RayCastHit hit;
                if (length <= 0.0f || !m_Physics3DScene->RayCast(start, glm::vec3(0.0f, -1.0f, 0.0f), length, hit))
                    continue;
                bool onSelf = false;
                for (Entity up = hit.HitEntity; up && !onSelf; up = up.GetParent())
                    onSelf = up.GetUUID() == self;
                if (onSelf)
                    continue;
                ground.Hit = true;
                ground.Point = glm::vec3(toModel * glm::dvec4(glm::dvec3(hit.Position), 1.0));
                ground.Normal = glm::normalize(glm::vec3(normalToModel * glm::dvec3(hit.Normal)));
            }
        }
    }

    void Scene::UpdateAnimator(entt::entity entity, AnimatorComponent& animatorComp, float ts)
    {
        // The morph target weights an animation produced, to the meshes they belong to: a node animation's to the node whose mesh has
        // the target (when that node's entity draws a mesh), anything else to this entity's (a skeletal mesh with its face shapes).
        auto routeMorphWeights = [&](const std::vector<MorphWeightSample>& samples, bool byNode)
        {
            if (samples.empty())
            {
                // A clip without morph curves: this entity's mesh is no longer animated (node targets keep theirs: unknown here).
                if (!byNode)
                    if (auto* mesh = m_Registry.try_get<MeshComponent>(entity); mesh && !mesh->AnimatedMorphWeights.empty())
                        mesh->AnimatedMorphWeights.clear();
                return;
            }
            std::vector<std::pair<entt::entity, std::map<std::string, float>>> byEntity;
            for (const MorphWeightSample& sample : samples)
            {
                entt::entity target = entity;
                if (byNode && sample.TargetNodeIndex >= 0 && sample.TargetNodeIndex < static_cast<int32_t>(animatorComp.NodeEntities.size()))
                {
                    const auto found = m_EntityMap.find(animatorComp.NodeEntities[sample.TargetNodeIndex]);
                    if (found != m_EntityMap.end() && m_Registry.valid(found->second) && m_Registry.all_of<MeshComponent>(found->second))
                        target = found->second;
                }
                auto slot = std::find_if(byEntity.begin(), byEntity.end(), [&](const auto& known) { return known.first == target; });
                if (slot == byEntity.end())
                    slot = byEntity.insert(byEntity.end(), { target, {} });
                slot->second[sample.Target] = sample.Weight;
            }
            for (auto& [target, weights] : byEntity)
            {
                if (auto* mesh = m_Registry.try_get<MeshComponent>(target))
                    mesh->AnimatedMorphWeights = std::move(weights);
            }
        };

        std::vector<AssetHandle>& missingAssets = m_MissingAssets.Local();

        // 0. IK (graph mode): the scripts' targets into the skeleton's model space (this entity's own: its world matrix inverted), and
        //    its model units per meter (the IK nodes' distances are meters).
        if (animatorComp.Graph != 0)
        {
            AnimationGraphInstance& graph = animatorComp.GraphInstance;
            graph.IKTargets.clear();
            const auto* world = m_Registry.try_get<WorldTransformComponent>(entity);
            const glm::dmat4 toWorld = world ? world->WorldMatrix : glm::dmat4(1.0);
            const double scale = std::max(glm::length(glm::dvec3(toWorld[0])), 1e-9);
            graph.ModelUnitsPerMeter = static_cast<float>(static_cast<double>(WorldUnits::FromMeters(1.0f)) / scale);
            if (!animatorComp.IKTargets.empty())
            {
                const glm::dmat4 toModel = glm::inverse(toWorld);
                for (const auto& [name, target] : animatorComp.IKTargets)
                    graph.IKTargets[name] = { glm::vec3(toModel * glm::dvec4(target.Position, 1.0)), target.Weight };
            }
        }

        // 1. Sync Animation sequence from AssetHandle if assigned
        if (animatorComp.Animation != 0)
        {
            Ref<AnimationSequence> currentAnim = animatorComp.Animator.GetCurrentAnimation();
            if (!currentAnim || currentAnim->Handle != animatorComp.Animation)
            {
                // The animator keeps a Ref to the clip it plays.
                Ref<AnimationSequence> anim(AssetManager::FindLoadedAsset<AnimationSequence>(animatorComp.Animation));
                if (!anim)
                    missingAssets.push_back(animatorComp.Animation);
                if (anim)
                {
                    anim->Handle = animatorComp.Animation;
                    animatorComp.Animator.PlayAnimation(anim);
                    if (!animatorComp.Playing)
                        animatorComp.Animator.Pause();
                }
            }
        }

        // 1b. Sync the graph asset if assigned (graph mode). Animation and Graph are meant to be mutually
        // exclusive per entity; if both are set, Graph takes precedence below.
        animatorComp.FiredNotifies.clear();
        if (animatorComp.Graph != 0)
        {
            animatorComp.GraphInstance.Sync(animatorComp.Graph, missingAssets);
            animatorComp.GraphInstance.RootMotion = animatorComp.RootMotion;
            animatorComp.GraphInstance.RootBone = animatorComp.RootBone;
        }

        // Single-clip mode's playhead before this step: the notifies it crosses fire like in graph mode.
        const bool clipMode = animatorComp.Graph == 0 && animatorComp.Animation != 0;
        const float clipTimeBefore = animatorComp.Animator.GetCurrentAnimationTime();
        const Ref<AnimationSequence> clipBefore = animatorComp.Animator.GetCurrentAnimation();

        // 2. Legacy self-contained skeleton evaluation. Imports with a node table skin from the
        // joint entities instead (see GetBoneTransforms), so the skeleton isn't evaluated twice.
        if (animatorComp.Skeleton != 0 && animatorComp.NodeEntities.empty())
        {
            const Skeleton* skeleton = AssetManager::FindLoadedAsset<Skeleton>(animatorComp.Skeleton);
            if (!skeleton)
                missingAssets.push_back(animatorComp.Skeleton);
            if (skeleton && !skeleton->AllNodes.empty())
            {
                if (animatorComp.Graph != 0)
                {
                    if (const AnimPose* pose = animatorComp.GraphInstance.Evaluate(ts, animatorComp.Playing, *skeleton))
                    {
                        ApplyPoseToSkeleton(*pose, *skeleton, animatorComp.GraphFinalBoneTransforms, &animatorComp.GraphGlobalMatrices);
                        routeMorphWeights(pose->Curves, false);
                    }
                }
                else
                {
                    if (animatorComp.Playing)
                        animatorComp.Animator.Update(ts, *skeleton);
                    else
                        animatorComp.Animator.UpdateTransforms(*skeleton);
                    routeMorphWeights(animatorComp.Animator.GetMorphWeights(), false);
                }
            }
        }

        // Graph mode's node-table skinning path: the whole evaluated pose (every joint, not just one
        // clip's channels) written straight to ECS transforms -- the same joint-entity path
        // Animation/NodeEntities already drives, so GetBoneTransforms doesn't need to know which mode
        // produced them.
        if (!animatorComp.NodeEntities.empty() && animatorComp.Graph != 0 && animatorComp.Skeleton != 0)
        {
            const Skeleton* skeleton = AssetManager::FindLoadedAsset<Skeleton>(animatorComp.Skeleton);
            if (!skeleton)
                missingAssets.push_back(animatorComp.Skeleton);
            if (skeleton && !skeleton->AllNodes.empty())
            {
                if (const AnimPose* pose = animatorComp.GraphInstance.Evaluate(ts, animatorComp.Playing, *skeleton))
                {
                    routeMorphWeights(pose->Curves, true);
                    size_t nodeCount = std::min(animatorComp.NodeEntities.size(), pose->LocalTransforms.size());
                    for (size_t nodeIndex = 0; nodeIndex < nodeCount; nodeIndex++)
                    {
                        auto it = m_EntityMap.find(animatorComp.NodeEntities[nodeIndex]);
                        if (it == m_EntityMap.end() || !m_Registry.valid(it->second) ||
                            !m_Registry.all_of<TransformComponent>(it->second))
                            continue;

                        auto& transform = m_Registry.get<TransformComponent>(it->second);
                        const Animator::NodeTransform& t = pose->LocalTransforms[nodeIndex];
                        transform.Translation = t.Translation;
                        transform.Rotation = glm::eulerAngles(t.Rotation);
                        transform.Scale = t.Scale;
                        if (auto* dirty = m_Registry.try_get<DirtyTransformComponent>(it->second))
                            dirty->isDirty = true;
                    }
                }
            }
        }

        // What the graph's evaluation produced besides the pose: notifies for the scripts, and root motion moving this
        // entity (the skeleton's model space is this entity's: rotate and scale the step into its parent's space).
        // A character controller owns the entity's translation (it would overwrite the step): it gets the root motion as
        // a velocity instead and moves by it in the next physics steps, colliding like any other movement.
        auto* character = m_Registry.try_get<CharacterController3DComponent>(entity);
        if (character)
            character->RootMotionVelocity = glm::vec3(0.0f);
        if (animatorComp.Graph != 0 && animatorComp.Playing)
        {
            animatorComp.FiredNotifies = animatorComp.GraphInstance.GetFiredNotifies();
            const glm::vec3 rootMotion = animatorComp.GraphInstance.ConsumeRootMotion();
            if (rootMotion != glm::vec3(0.0f) && character && ts > 0.0f)
            {
                const auto* world = m_Registry.try_get<WorldTransformComponent>(entity);
                const glm::mat3 toWorld = world ? Math::Basis(world->WorldMatrix)
                                                : Math::Basis(m_Registry.get<TransformComponent>(entity).GetTransform());
                character->RootMotionVelocity = toWorld * rootMotion / ts;
            }
            else if (rootMotion != glm::vec3(0.0f) && m_Registry.all_of<TransformComponent>(entity))
            {
                auto& transform = m_Registry.get<TransformComponent>(entity);
                transform.Translation += glm::dvec3(Math::Basis(transform.GetTransform()) * rootMotion);
                if (auto* dirty = m_Registry.try_get<DirtyTransformComponent>(entity))
                    dirty->isDirty = true;
            }
        }

        // Node/object animations write the evaluated .nanim TRS directly to ECS transforms.
        if (!animatorComp.NodeEntities.empty() && animatorComp.Graph == 0 && animatorComp.Animation != 0)
        {
            Ref<AnimationSequence> animation(AssetManager::FindLoadedAsset<AnimationSequence>(animatorComp.Animation));
            if (!animation)
                missingAssets.push_back(animatorComp.Animation);
            if (animation)
            {
                // Only the nodes this clip's channels target. The node table covers the whole
                // import (thousands of nodes for Bistro); rewriting and dirtying all of them for
                // every animator every frame would re-propagate the entire scene graph.
                std::vector<std::pair<int32_t, entt::entity>> targets;
                targets.reserve(animation->Channels.size());
                for (const auto& channel : animation->Channels)
                {
                    int32_t nodeIndex = channel.TargetNodeIndex;
                    if (nodeIndex < 0 || nodeIndex >= static_cast<int32_t>(animatorComp.NodeEntities.size()))
                        continue;
                    auto it = m_EntityMap.find(animatorComp.NodeEntities[nodeIndex]);
                    if (it == m_EntityMap.end() || !m_Registry.valid(it->second) ||
                        !m_Registry.all_of<TransformComponent>(it->second))
                        continue;
                    targets.emplace_back(nodeIndex, it->second);
                }

                int32_t maxTarget = -1;
                for (const auto& [nodeIndex, nodeEntity] : targets)
                    maxTarget = std::max(maxTarget, nodeIndex);

                std::vector<Animator::NodeTransform> nodeTransforms(static_cast<size_t>(maxTarget + 1));
                for (const auto& [nodeIndex, nodeEntity] : targets)
                {
                    const auto& transform = m_Registry.get<TransformComponent>(nodeEntity);
                    nodeTransforms[nodeIndex].Translation = glm::vec3(transform.Translation); // (a node's local offset)
                    nodeTransforms[nodeIndex].Rotation = glm::quat(transform.Rotation);
                    nodeTransforms[nodeIndex].Scale = transform.Scale;
                }

                animatorComp.Animator.UpdateNodeAnimation(ts, animation, nodeTransforms);
                routeMorphWeights(animatorComp.Animator.GetMorphWeights(), true);
                for (const auto& [nodeIndex, nodeEntity] : targets)
                {
                    auto& transform = m_Registry.get<TransformComponent>(nodeEntity);
                    // Only a translation the clip moved: one it leaves alone keeps its double precision (a node placed far out).
                    if (nodeTransforms[nodeIndex].Translation != glm::vec3(transform.Translation))
                        transform.Translation = glm::dvec3(nodeTransforms[nodeIndex].Translation);
                    transform.Rotation = glm::eulerAngles(nodeTransforms[nodeIndex].Rotation);
                    transform.Scale = nodeTransforms[nodeIndex].Scale;
                    if (auto* dirty = m_Registry.try_get<DirtyTransformComponent>(nodeEntity))
                        dirty->isDirty = true;
                }
            }
        }

        // Single-clip mode's notifies: what the playhead crossed this step (across the end when it looped).
        if (clipMode && animatorComp.Playing && clipBefore && clipBefore == animatorComp.Animator.GetCurrentAnimation())
        {
            const float clipTimeAfter = animatorComp.Animator.GetCurrentAnimationTime();
            if (clipTimeAfter != clipTimeBefore)
            {
                const bool forward = animatorComp.Animator.GetPlaybackSpeed() >= 0.0f;
                const bool wrapped = forward ? clipTimeAfter < clipTimeBefore : clipTimeAfter > clipTimeBefore;
                CollectCrossedNotifies(*clipBefore, clipTimeBefore, clipTimeAfter, wrapped, animatorComp.FiredNotifies);
            }
        }
    }

    void Scene::UpdateBoneSockets()
    {
        auto sockets = m_Registry.view<BoneSocketComponent, TransformComponent>();
        if (sockets.begin() == sockets.end())
            return;

        auto parentOf = [&](entt::entity entity) -> entt::entity
        {
            const auto* relationship = m_Registry.try_get<RelationshipComponent>(entity);
            if (!relationship || relationship->Parent == 0)
                return entt::null;
            const auto found = m_EntityMap.find(relationship->Parent);
            return found != m_EntityMap.end() && m_Registry.valid(found->second) ? found->second : entt::null;
        };
        // An entity's transform relative to `ancestor` (the product of the local transforms on the way up), false when it is not below it.
        auto relativeTo = [&](entt::entity entity, entt::entity ancestor, glm::mat4& out) -> bool
        {
            out = glm::mat4(1.0f);
            for (int depth = 0; depth < 256 && entity != entt::null; ++depth)
            {
                if (entity == ancestor)
                    return true;
                if (const auto* transform = m_Registry.try_get<TransformComponent>(entity))
                    out = Math::ToFloat(transform->GetTransform()) * out; // (local offsets below the animator: float is enough)
                entity = parentOf(entity);
            }
            return false;
        };

        for (auto socketEntity : sockets)
        {
            auto& socket = sockets.get<BoneSocketComponent>(socketEntity);
            if (socket.Bone.empty() && socket.Socket.empty())
                continue;

            // The nearest animator above it.
            entt::entity animatorEntity = parentOf(socketEntity);
            for (int depth = 0; depth < 256 && animatorEntity != entt::null && !m_Registry.all_of<AnimatorComponent>(animatorEntity); ++depth)
                animatorEntity = parentOf(animatorEntity);
            if (animatorEntity == entt::null || !m_Registry.all_of<AnimatorComponent>(animatorEntity))
                continue;
            const AnimatorComponent& animator = m_Registry.get<AnimatorComponent>(animatorEntity);
            const Skeleton* skeleton = animator.Skeleton != 0 ? AssetManager::FindLoadedAsset<Skeleton>(animator.Skeleton) : nullptr;
            if (!skeleton)
                continue;

            // A skeleton socket (the skeleton asset's registry entry, AssetMetadata::Sockets): its bone and offset, looked up again
            // when the socket, the skeleton or any skeleton's sockets changed.
            glm::mat4 socketOffset(1.0f);
            if (!socket.Socket.empty())
            {
                const uint32_t version = SkeletonSocketsVersion();
                if (socket.CachedSocket != socket.Socket || socket.CachedSkeleton != animator.Skeleton || socket.CachedSocketsVersion != version)
                {
                    socket.CachedSocket = socket.Socket;
                    socket.CachedSocketsVersion = version;
                    socket.SocketFound = false;
                    socket.CachedIndex = -1;
                    socket.CachedSkeleton = 0; // (the bone is looked up again below)
                    const AssetMetadata skeletonMetadata = AssetManager::GetMetadata(animator.Skeleton);
                    for (const SkeletonSocket& defined : skeletonMetadata.Sockets)
                    {
                        if (defined.Name != socket.Socket)
                            continue;
                        socket.SocketBone = defined.Bone;
                        socket.SocketOffset = glm::translate(glm::mat4(1.0f), defined.Offset) * glm::toMat4(glm::quat(defined.RotationOffset)) *
                                              glm::scale(glm::mat4(1.0f), defined.Scale);
                        socket.SocketFound = true;
                        break;
                    }
                }
                if (!socket.SocketFound)
                    continue;
                socketOffset = socket.SocketOffset;
            }
            const std::string& boneName = socket.Socket.empty() ? socket.Bone : socket.SocketBone;

            if (socket.CachedSkeleton != animator.Skeleton || socket.CachedIndex < 0 || socket.CachedIndex >= static_cast<int32_t>(skeleton->AllNodes.size()) ||
                !skeleton->AllNodes[socket.CachedIndex] || skeleton->AllNodes[socket.CachedIndex]->Name != boneName)
            {
                socket.CachedIndex = -1;
                socket.CachedSkeleton = animator.Skeleton;
                for (const Node* node : skeleton->AllNodes)
                {
                    if (node && node->Name == boneName)
                    {
                        socket.CachedIndex = node->Index;
                        break;
                    }
                }
            }
            if (socket.CachedIndex < 0)
                continue;

            // The bone in the animator entity's space: from its joint entity (a model's node table), else the animator's own pose.
            glm::mat4 bone(1.0f);
            if (!animator.NodeEntities.empty())
            {
                if (socket.CachedIndex >= static_cast<int32_t>(animator.NodeEntities.size()))
                    continue;
                const auto joint = m_EntityMap.find(animator.NodeEntities[socket.CachedIndex]);
                if (joint == m_EntityMap.end() || !m_Registry.valid(joint->second) || !relativeTo(joint->second, animatorEntity, bone))
                    continue;
            }
            else
            {
                const std::vector<glm::mat4>& globals = animator.Graph != 0 ? animator.GraphGlobalMatrices : animator.Animator.GetGlobalBoneTransforms();
                if (socket.CachedIndex >= static_cast<int32_t>(globals.size()))
                    continue;
                bone = globals[socket.CachedIndex];
            }

            // Its local transform: the bone (with the offset) seen from the socket's parent.
            glm::mat4 parentToAnimator(1.0f);
            const entt::entity parent = parentOf(socketEntity);
            if (parent != animatorEntity && !relativeTo(parent, animatorEntity, parentToAnimator))
                continue;
            const glm::mat4 offset = glm::translate(glm::mat4(1.0f), socket.Offset) * glm::toMat4(glm::quat(socket.RotationOffset)) *
                                     glm::scale(glm::mat4(1.0f), socket.Scale);
            const glm::mat4 local = glm::inverse(parentToAnimator) * bone * socketOffset * offset;

            auto& transform = sockets.get<TransformComponent>(socketEntity);
            glm::vec3 translation, rotation, scale;
            if (Math::DecomposeTransform(local, translation, rotation, scale))
            {
                transform.Translation = translation;
                transform.Rotation = rotation;
                transform.Scale = scale;
                if (auto* dirty = m_Registry.try_get<DirtyTransformComponent>(socketEntity))
                    dirty->isDirty = true;
            }
        }
    }

    const std::vector<glm::mat4>* Scene::GetBoneTransforms(entt::entity entity, const glm::dmat4& meshWorld)
    {
        AnimatorComponent* animatorComp = m_Registry.try_get<AnimatorComponent>(entity);
        if (!animatorComp)
            return nullptr;

        if (animatorComp->Skeleton == 0 || animatorComp->NodeEntities.empty())
        {
            // Self-contained: either the plain Animator, or (Graph mode) the graph's pose applied directly.
            return animatorComp->Graph != 0 ? &animatorComp->GraphFinalBoneTransforms
                                            : &animatorComp->Animator.GetFinalBoneTransforms();
        }

        const Skeleton* skeleton = AssetManager::FindLoadedAsset<Skeleton>(animatorComp->Skeleton);
        if (!skeleton)
            m_MissingAssets.Local().push_back(animatorComp->Skeleton);
        if (!skeleton || skeleton->Skins.empty() || !skeleton->Skins[0])
            return nullptr;

        // glTF 2.0 skinning: jointMatrix = inverse(globalTransform(meshNode)) *
        // globalTransform(jointNode) * inverseBindMatrix. The joints are real entities, so whatever
        // animates them (the root's clip, a script, the gizmo) deforms the mesh.
        const Skin* skin = skeleton->Skins[0];
        const glm::dmat4 inverseMeshWorld = glm::inverse(meshWorld);
        animatorComp->SkinMatrices.resize(skin->Joints.size());

        for (size_t i = 0; i < skin->Joints.size(); ++i)
        {
            glm::mat4 jointMatrix(1.0f);
            const Node* joint = skin->Joints[i];
            if (joint && joint->Index >= 0 && joint->Index < static_cast<int32_t>(animatorComp->NodeEntities.size()))
            {
                auto it = m_EntityMap.find(animatorComp->NodeEntities[joint->Index]);
                if (it != m_EntityMap.end() && m_Registry.valid(it->second) &&
                    m_Registry.all_of<WorldTransformComponent>(it->second))
                {
                    const glm::mat4& inverseBind = i < skin->InverseBindMatrices.size()
                        ? skin->InverseBindMatrices[i] : glm::mat4(1.0f);
                    // The joint relative to the mesh, in double precision (both may be far from the world's origin), then float.
                    jointMatrix = Math::ToFloat(inverseMeshWorld * m_Registry.get<WorldTransformComponent>(it->second).WorldMatrix) * inverseBind;
                }
            }
            animatorComp->SkinMatrices[i] = jointMatrix;
        }

        return &animatorComp->SkinMatrices;
    }

    void Scene::OnViewportResize(uint32_t width, uint32_t height)
    {
        if (m_ViewportWidth == width && m_ViewportHeight == height)
            return;
        
        m_ViewportWidth = width;
        m_ViewportHeight = height;

        // Resize our non-FixedAspectRatio cameras
        auto view = m_Registry.view<CameraComponent>();
        for (auto entity : view)
        {
            auto& cameraComponent = view.get<CameraComponent>(entity);
            if (!cameraComponent.FixedAspectRatio)
            {
                cameraComponent.Camera.SetViewportSize(width, height);
            }
        }
    }
    
    // Strips a trailing " (N)" suffix (if present) and appends the smallest " (N)" that doesn't collide
    // with an existing entity name. Replaces the old "always append ' Copy'" scheme, which grew the tag
    // by 5 characters every time a duplicate was itself duplicated (Ctrl+D repeatedly on the new copy)
    // -- eventually overflowing the 256-byte tag buffer in SceneHierarchyPanel::DrawComponents and
    // crashing strcpy_s. Numbering here re-bases off the stripped stem, so it never grows unbounded.
    std::string Scene::MakeUniqueDuplicateName(const std::string& baseName)
    {
        std::string stem = baseName;
        if (!stem.empty() && stem.back() == ')')
        {
            size_t openParen = stem.find_last_of('(');
            if (openParen != std::string::npos)
            {
                std::string inside = stem.substr(openParen + 1, stem.size() - openParen - 2);
                if (!inside.empty() && inside.find_first_not_of("0123456789") == std::string::npos)
                {
                    stem = stem.substr(0, openParen);
                    while (!stem.empty() && stem.back() == ' ')
                        stem.pop_back();
                }
            }
        }

        int n = 1;
        std::string candidate = stem + " (" + std::to_string(n) + ")";
        while (FindEntityByName(candidate))
        {
            n++;
            candidate = stem + " (" + std::to_string(n) + ")";
        }
        return candidate;
    }

    Entity Scene::DuplicateEntity(Entity entity)
    {
        // Relationship links contain entity UUIDs and must be rebuilt. Copying
        // them directly makes duplicated glTF hierarchies share their children.
        using DuplicatableComponents = ComponentGroup<
            MeshComponent, MaterialComponent, MetadataComponent, ModelInstanceComponent, PrefabInstanceComponent, DirectionalLightComponent,
            PointLightComponent, SpotLightComponent, RectLightComponent, DiscLightComponent, ReflectionProbeComponent, IrradianceVolumeComponent, EnvironmentLightComponent, AnimatorComponent, TimelinePlayerComponent,
            AudioSourceComponent, ImpactSoundComponent, AudioListenerComponent, AudioVolumeComponent, AcousticProbeVolumeComponent, PostProcessVolumeComponent, FolderComponent, ParticleEmitterComponent, TrailRendererComponent, BeamRendererComponent, DecalComponent, DistortionComponent, VolumeComponent, LocalFogVolumeComponent, WaterComponent, VoxelWorldComponent, VfxComponent, UIDocumentComponent, SpriteRendererComponent, CircleRendererComponent, CameraComponent,
            ScriptComponent, RigidBody2DComponent, BoxCollider2DComponent,
            CircleCollider2DComponent, RigidBody3DComponent, BoxCollider3DComponent, SphereCollider3DComponent, CapsuleCollider3DComponent,
            CylinderCollider3DComponent, PlaneCollider3DComponent, MeshCollider3DComponent, PhysicsJoint3DComponent, CollisionFilter3DComponent,
            CharacterController3DComponent, TextComponent, LevelStreamingVolumeComponent, WorldPartitionComponent, WorldStreamingSourceComponent,
            NetworkIdentityComponent, SplineComponent, SplineGraphComponent, SplineEdgeRefComponent, SplineFollowerComponent,
            SplineMeshComponent, SplineInstancerComponent, SplineCollider2DComponent,
            NavBoundsComponent, NavModifierComponent, NavLinkComponent, NavObstacleComponent, NavAgentComponent, NOX_COMPONENTS_2D>;

        // Source UUID -> duplicate UUID, so a duplicated animator drives the duplicated nodes
        // instead of still pointing at the original hierarchy.
        std::unordered_map<UUID, UUID> duplicatedIDs;
        std::vector<Entity> duplicatedAnimators;

        std::function<Entity(Entity, Entity)> duplicateHierarchy =
            [&](Entity source, Entity parent) -> Entity
        {
            Entity duplicate = CreateEntity(MakeUniqueDuplicateName(source.GetName()));
            CopyComponentIfExists(DuplicatableComponents{}, duplicate, source);
            duplicatedIDs[source.GetUUID()] = duplicate.GetUUID();
            // A duplicated model instance spawns its own nodes (their UUIDs derive from its own), with the original's
            // overrides; the original's nodes are not copied.
            if (duplicate.HasComponent<ModelInstanceComponent>())
            {
                auto& instance = duplicate.GetComponent<ModelInstanceComponent>();
                instance.Overrides = ModelInstance::CollectOverrides(*this, source);
                instance.Spawned = false;
            }
            // A duplicated prefab instance spawns its own entities from the prefab.
            if (duplicate.HasComponent<SplineGraphComponent>())
            {
                auto& sg = duplicate.GetComponent<SplineGraphComponent>();
                auto copyGraph = std::make_shared<SplineGraph>(std::max(static_cast<double>(sg.SpatialCellSize), 1.0));
                if (sg.Graph)
                {
                    const std::vector<uint8_t> bytes = sg.Graph->SerializeBinary();
                    copyGraph->DeserializeBinary(bytes.data(), bytes.size());
                }
                sg.Graph = std::move(copyGraph);
                sg.Occupancy = std::make_shared<SplineGraphOccupancy>();
                sg.SyncGraphSettings();
            }
            if (duplicate.HasComponent<SplineMeshComponent>())
            {
                auto& sm = duplicate.GetComponent<SplineMeshComponent>();
                sm.RuntimeMesh = 0;
                sm.LastBuildSignature = 0;
                sm.Dirty = true;
                sm.BuildInFlight = false;
            }
            if (duplicate.HasComponent<SplineInstancerComponent>())
            {
                auto& si = duplicate.GetComponent<SplineInstancerComponent>();
                si.SpawnedEntities.clear();
                si.LastBuildSignature = 0;
                si.Dirty = true;
            }
            Reset2DRuntimeState(m_Registry, duplicate);
            if (duplicate.HasComponent<SplineCollider2DComponent>())
            {
                auto& sc = duplicate.GetComponent<SplineCollider2DComponent>();
                sc.RuntimeChain = b2_nullChainId;
                sc.RuntimeStandaloneBody = b2_nullBodyId;
            }
            if (duplicate.HasComponent<PrefabInstanceComponent>())
            {
                auto& instance = duplicate.GetComponent<PrefabInstanceComponent>();
                instance.Overrides = PrefabInstance::CollectOverrides(*this, source);
                instance.Structure = PrefabInstance::CollectStructureChanges(*this, source);
                instance.Nested = PrefabInstance::CollectNested(*this, source);
                instance.Spawned = false;
            }
            if (duplicate.HasComponent<AnimatorComponent>())
                duplicatedAnimators.push_back(duplicate);

            if (parent || source.HasComponent<RelationshipComponent>())
            {
                auto& relationship = duplicate.AddComponent<RelationshipComponent>();
                if (parent)
                {
                    relationship.Parent = parent.GetUUID();
                    parent.GetComponent<RelationshipComponent>().Children.push_back(duplicate.GetUUID());
                }
            }

            std::vector<UUID> children;
            if (source.HasComponent<RelationshipComponent>())
                children = source.GetComponent<RelationshipComponent>().Children;

            for (UUID childUUID : children)
            {
                Entity child = GetEntityByUUID(childUUID);
                if (child && !(child.HasComponent<ModelNodeComponent>() && source.HasComponent<ModelInstanceComponent>()) &&
                    !(child.HasComponent<PrefabNodeComponent>() && source.HasComponent<PrefabInstanceComponent>()) &&
                    !child.HasComponent<TransientSplineInstanceComponent>())
                    duplicateHierarchy(child, duplicate);
            }

            return duplicate;
        };

        Entity parent;
        if (entity.HasComponent<RelationshipComponent>())
            parent = GetEntityByUUID(entity.GetComponent<RelationshipComponent>().Parent);

        Entity result = duplicateHierarchy(entity, parent);

        for (Entity animatorEntity : duplicatedAnimators)
        {
            for (UUID& nodeID : animatorEntity.GetComponent<AnimatorComponent>().NodeEntities)
            {
                auto it = duplicatedIDs.find(nodeID);
                if (it != duplicatedIDs.end())
                    nodeID = it->second;
            }
        }

        return result;
    }
    
    // bad for performance dont use this often
    Entity Scene::FindEntityByName(std::string_view name)
    {
        auto view = m_Registry.view<TagComponent>();
        for (auto entity : view)
        {
            const TagComponent& tc = view.get<TagComponent>(entity);
            if (tc.Tag == name)
                return { entity, this };
        }
        return {};
    }
    
    Entity Scene::GetEntityByUUID(UUID uuid)
    {
        // Check if it exists in the map
        if (m_EntityMap.find(uuid) != m_EntityMap.end())
        {
            // Return the reconstructed Entity wrapper
            return { m_EntityMap.at(uuid), this }; 
        }

        // Return a null entity if the UUID wasn't found
        return {}; 
    }
    
    bool Scene::ScreenPointToRay(const glm::vec2& normalized, glm::dvec3& origin, glm::vec3& direction)
    {
        Entity camera = GetPrimaryCameraEntity();
        if (!camera || !camera.HasComponent<TransformComponent>())
            return false;
        // The camera's world matrix as it is now (a script may have moved it this frame, before the transforms are propagated).
        const glm::dmat4 world = CurrentWorldMatrix(camera);
        const SceneCamera& projection = camera.GetComponent<CameraComponent>().Camera;
        const float ndcX = normalized.x * 2.0f - 1.0f;
        const float ndcY = 1.0f - normalized.y * 2.0f;
        // Reverse-Z: the near plane is at z = 1 in NDC. The projection's view space looks along +Z: the renderer's view matrix is
        // scale(1, 1, -1) * inverse(camera world) (Renderer::BeginScene) -- the camera itself looks along its local -Z -- so a view-space
        // point is (x, y, -z) in the camera's own space.
        glm::vec4 nearPoint = glm::inverse(projection.GetProjection()) * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
        if (std::abs(nearPoint.w) > 1e-9f)
            nearPoint /= nearPoint.w;
        const glm::dvec3 nearLocal(nearPoint.x, nearPoint.y, -nearPoint.z);
        const glm::dmat3 rotation(world);
        if (projection.GetProjectionType() == SceneCamera::ProjectionType::Orthographic)
        {
            origin = glm::dvec3(world * glm::dvec4(nearLocal.x, nearLocal.y, 0.0, 1.0)); // (from the camera's plane, along its forward)
            direction = glm::vec3(glm::normalize(rotation * glm::dvec3(0.0, 0.0, -1.0)));
        }
        else
        {
            origin = glm::dvec3(world[3]);
            direction = glm::vec3(glm::normalize(rotation * glm::normalize(nearLocal)));
        }
        return true;
    }

    Entity Scene::GetPrimaryCameraEntity()
    {
        // The scene's own primary camera wins over one a streamed level or sub-level brought in (Unreal: the view belongs to the
        // persistent level's player; a level loaded later does not take it over). A level's camera is used only when the scene has
        // none of its own (a level played on its own, or a scene that leaves its camera to a level).
        Entity fromLevel;
        auto view = m_Registry.view<CameraComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : view)
        {
            if (!view.get<CameraComponent>(entity).Primary)
                continue;
            if (!m_Registry.all_of<LevelComponent>(entity))
                return Entity{ entity, this };
            if (!fromLevel)
                fromLevel = Entity{ entity, this };
        }
        return fromLevel;
    }
    
    void Scene::Step(int frames)
    {
        m_StepFrames = frames;
    }
    
    void Scene::OnPhysics3DStart()
    {
        // Ensure any SplineMeshComponent with GenerateCollision has its triangles ready before Jolt builds bodies.
        for (auto e : m_Registry.view<SplineMeshComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            if (m_Registry.get<SplineMeshComponent>(e).GenerateCollision)
            {
                SyncSplineGeometry(true);
                break;
            }
        }
        m_Physics3DScene = IPhysics3DScene::Create(this);
        m_Physics3DScene->Init();
        m_VoxelCollisionInPhysics.reset();
        UpdateVoxelWorld(true); // the voxel world's chunk bodies, before anything moves
    }

    void Scene::OnPhysics3DStop()
    {
        DropVoxelEditShapes();
        m_Physics3DScene.reset();
        m_VoxelCollisionInPhysics.reset();
        m_PendingPhysics3D.clear();
    }

    void Scene::OnPhysics3DComponentChanged(entt::registry& registry, entt::entity entity)
    {
        // Only while the physics scene runs (Play / Simulate start makes every body itself). The ID may already be gone when
        // the whole entity is being destroyed: DestroyEntity removes its body and character itself.
        if (!m_Physics3DScene)
            return;
        if (const IDComponent* id = registry.try_get<IDComponent>(entity))
            m_PendingPhysics3D.insert(id->ID);
    }

    void Scene::SyncPendingPhysics3D()
    {
        // Main thread, after transform propagation: a new entity's world transform is known, nothing else touches the bodies.
        if (!m_Physics3DScene || m_PendingPhysics3D.empty())
            return;
        for (UUID id : m_PendingPhysics3D)
        {
            Entity entity = GetEntityByUUID(id);
            if (!entity)
                continue;
            // A collider without a body of its own is part of the nearest body above it (a compound): that body is made again.
            if (!entity.HasComponent<RigidBody3DComponent>() && !entity.HasComponent<CharacterController3DComponent>())
            {
                for (Entity up = entity.GetParent(); up; up = up.GetParent())
                {
                    if (up.HasComponent<RigidBody3DComponent>())
                    {
                        entity = up;
                        break;
                    }
                }
            }
            // Made again from the components as they are now: a collider added or removed changes the body's shape.
            m_Physics3DScene->DestroyBody(entity);
            m_Physics3DScene->DestroyCharacter(entity);
            if (entity.HasComponent<RigidBody3DComponent>())
                m_Physics3DScene->CreateBody(entity);
            if (entity.HasComponent<CharacterController3DComponent>())
                m_Physics3DScene->CreateCharacter(entity);
            // A dug voxel piece (VX8 part 2): its motion as it was before its new shape.
            if (const auto motion = m_PieceMotion.find(id); motion != m_PieceMotion.end())
            {
                m_Physics3DScene->SetLinearVelocity(entity, motion->second.first);
                m_Physics3DScene->SetAngularVelocity(entity, motion->second.second);
                m_PieceMotion.erase(motion);
            }
        }
        m_PendingPhysics3D.clear();
        m_PieceMotion.clear(); // (a piece destroyed before its body was made)
        m_Physics3DScene->InvalidateConstraints(); // a joint added, removed, or one of its bodies made again
    }
    
    void Scene::SubmitLights()
    {
        // Presentation settings belong to the scene camera even while the editor viewport supplies
        // the view transform. This keeps imported RTXPT scenes visually consistent in both modes.
        bool foundPrimaryCamera = false;
        if (Entity primary = GetPrimaryCameraEntity())
        {
            const auto& camera = primary.GetComponent<CameraComponent>();
            m_renderer->setAutoExposure(camera.AutoExposure, camera.ExposureCompensation,
                                        camera.AutoExposureMinEV, camera.AutoExposureMaxEV, camera.ManualEV100);
            foundPrimaryCamera = true;
        }
        if (!foundPrimaryCamera)
            m_renderer->setAutoExposure(false, 0.0f, -16.0f, 16.0f, DefaultManualEV100);

        const EnvironmentLightComponent* environment = FindEnvironment(m_Registry);
        const bool proceduralSky = environment && environment->Source == EnvironmentSource::ProceduralSky;
        const SkyLights sky = ResolveSkyLights(m_Registry, environment);

        // The sun (the first Directional Light) as the air lets it through: not at all once it has set. It goes first, the
        // moon after it: the first directional light submitted gets the denoised shadow mask, which at night is the moon's.
        bool hasDirectionalLight = false;
        {
            auto view = m_Registry.view<WorldTransformComponent, DirectionalLightComponent>(entt::exclude<InactiveInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [wtc, light] = view.get<WorldTransformComponent, DirectionalLightComponent>(entity);
                const bool isSun = !hasDirectionalLight;
                hasDirectionalLight = true;
                if (isSun && proceduralSky)
                {
                    DirectionalLightComponent sun = light;
                    sun.Color *= sky.SunTransmittance;
                    if (Luminance(sun.Color) * sun.Intensity > 0.0f)
                        m_renderer->SubmitLight(wtc.WorldMatrix, sun);
                    continue;
                }
                m_renderer->SubmitLight(wtc.WorldMatrix, light);
            }
        }
        // A procedural sky without a Directional Light: the sun it draws also lights the scene (direct light, shadows).
        // A Directional Light added later is the sun from then on.
        if (!hasDirectionalLight && proceduralSky)
        {
            DirectionalLightComponent skySun;
            skySun.Intensity = DefaultSkySunIntensity;
            skySun.Color *= sky.SunTransmittance;
            if (Luminance(skySun.Color) > 0.0f)
                m_renderer->SubmitLight(glm::dmat4(glm::toMat4(DefaultSkySunRotation())), skySun);
        }
        if (proceduralSky && sky.MoonLights)
        {
            DirectionalLightComponent moon;
            moon.Color = sky.MoonIlluminance * sky.MoonTransmittance;
            moon.Intensity = 1.0f;
            moon.AngularDiameter = glm::degrees(sky.MoonAngularRadius * 2.0f);
            m_renderer->SubmitLight(glm::dmat4(DirectionalLightTransform(sky.MoonDirection)), moon);
        }
        {
            auto view = m_Registry.view<WorldTransformComponent, PointLightComponent>(entt::exclude<InactiveInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [wtc, light] = view.get<WorldTransformComponent, PointLightComponent>(entity);
                m_renderer->SubmitLight(wtc.WorldMatrix, light);
            }
        }
        {
            const float unit = WorldUnits::PerMeter();
            auto vfxView = m_Registry.view<WorldTransformComponent, VfxComponent>(entt::exclude<InactiveInHierarchyComponent>);
            for (auto entity : vfxView)
            {
                const auto [wtc, vfx] = vfxView.get<WorldTransformComponent, VfxComponent>(entity);
                if (vfx.Vfx == 0)
                    continue;
                const VfxAsset* asset = AssetManager::FindLoadedAsset<VfxAsset>(vfx.Vfx);
                if (!asset)
                    continue;
                const float scale = std::max(vfx.Scale, 0.01f);
                const float intensityMul = ResolveVfxIntensity(*asset, vfx);
                const glm::vec4 tint = ResolveVfxTint(vfx);
                for (const VfxLayer& layer : asset->Layers)
                {
                    if (layer.Type != VfxLayerType::PointLight || !IsVfxLayerActive(layer, vfx.Runtime.Time))
                        continue;
                    const float pulse = layer.Light.PulseSpeed > 0.0f
                        ? (0.8f + 0.2f * std::sin(vfx.Runtime.Time * layer.Light.PulseSpeed))
                        : 1.0f;
                    PointLightComponent pl{};
                    pl.Color = layer.Light.Color * glm::vec3(tint);
                    pl.Intensity = std::max(layer.Light.Intensity * intensityMul * pulse, 0.0f);
                    pl.Radius = std::max(layer.Light.Radius * scale, 0.05f);
                    m_renderer->SubmitLight(ComposeVfxLayerWorld(wtc.WorldMatrix, layer, scale, unit), pl);
                }
            }
        }
        {
            auto view = m_Registry.view<WorldTransformComponent, SpotLightComponent>(entt::exclude<InactiveInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [wtc, light] = view.get<WorldTransformComponent, SpotLightComponent>(entity);
                m_renderer->SubmitLight(wtc.WorldMatrix, light);
            }
        }
        {
            auto view = m_Registry.view<WorldTransformComponent, RectLightComponent>(entt::exclude<InactiveInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [wtc, light] = view.get<WorldTransformComponent, RectLightComponent>(entity);
                m_renderer->SubmitLight(wtc.WorldMatrix, light);
            }
        }
        {
            auto view = m_Registry.view<WorldTransformComponent, DiscLightComponent>(entt::exclude<InactiveInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [wtc, light] = view.get<WorldTransformComponent, DiscLightComponent>(entity);
                m_renderer->SubmitLight(wtc.WorldMatrix, light);
            }
        }
        {
            // Reflection probes (the renderer keeps each one's capture by its entity's ID).
            auto view = m_Registry.view<WorldTransformComponent, ReflectionProbeComponent, IDComponent>(entt::exclude<InactiveInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [wtc, probe, id] = view.get<WorldTransformComponent, ReflectionProbeComponent, IDComponent>(entity);
                m_renderer->SubmitReflectionProbe(static_cast<uint64_t>(id.ID), wtc.WorldMatrix, probe);
            }
        }
        {
            auto view = m_Registry.view<WorldTransformComponent, IrradianceVolumeComponent, IDComponent>(entt::exclude<InactiveInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [wtc, volume, id] = view.get<WorldTransformComponent, IrradianceVolumeComponent, IDComponent>(entity);
                m_renderer->SubmitIrradianceVolume(static_cast<uint64_t>(id.ID), wtc.WorldMatrix, volume);
            }
        }
        // The environment itself is applied by SetRenderer (main thread); this system may run on a worker.
        if (environment)
            m_renderer->setScaleIBLAmbient(environment->RadianceScale.x);
    }

    bool Scene::DumpSystemGraphs(const std::filesystem::path& directory)
    {
        const bool update = m_UpdateSystems.DumpDot(directory / "SceneUpdate.dot");
        const bool submit = m_SubmitSystems.DumpDot(directory / "SceneSubmit.dot");
        return update && submit;
    }

    template <typename T>
    void Scene::OnComponentAdded(Entity entity, T& component)
    {
        //static_assert(false);
        static_assert(sizeof(T) == 0, "Unsupported type"); // compatible with more compilers, not just MSVC
    }

    template <>
    void Scene::OnComponentAdded<IDComponent>(Entity entity, IDComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<InactiveComponent>(Entity entity, InactiveComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<InactiveInHierarchyComponent>(Entity entity, InactiveInHierarchyComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<TagComponent>(Entity entity, TagComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<TransformComponent>(Entity entity, TransformComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<WorldTransformComponent>(Entity entity, WorldTransformComponent& component)
    {
    }
    
    template <>
    void Scene::OnComponentAdded<RelationshipComponent>(Entity entity, RelationshipComponent& component)
    {
    }
    
    template <>
    void Scene::OnComponentAdded<DirtyTransformComponent>(Entity entity, DirtyTransformComponent& component)
    {
    }
    
    template <>
    void Scene::OnComponentAdded<MeshComponent>(Entity entity, MeshComponent& component)
    {
    }
    
    template <>
    void Scene::OnComponentAdded<MaterialComponent>(Entity entity, MaterialComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<ModelInstanceComponent>(Entity entity, ModelInstanceComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<ModelNodeComponent>(Entity entity, ModelNodeComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<FolderComponent>(Entity entity, FolderComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<PrefabInstanceComponent>(Entity entity, PrefabInstanceComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<PrefabNodeComponent>(Entity entity, PrefabNodeComponent& component)
    {
    }
    
    template <>
    void Scene::OnComponentAdded<DirectionalLightComponent>(Entity entity, DirectionalLightComponent& component)
    {
    }
    
    template <>
    void Scene::OnComponentAdded<PointLightComponent>(Entity entity, PointLightComponent& component)
    {
    }
    
    template <>
    void Scene::OnComponentAdded<SpotLightComponent>(Entity entity, SpotLightComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<RectLightComponent>(Entity entity, RectLightComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<DiscLightComponent>(Entity entity, DiscLightComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<ReflectionProbeComponent>(Entity entity, ReflectionProbeComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<IrradianceVolumeComponent>(Entity entity, IrradianceVolumeComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<EnvironmentLightComponent>(Entity entity, EnvironmentLightComponent& component)
    {
    }
    
    template <>
    void Scene::OnComponentAdded<AnimatorComponent>(Entity entity, AnimatorComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<TimelinePlayerComponent>(Entity entity, TimelinePlayerComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<ParticleEmitterComponent>(Entity entity, ParticleEmitterComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<TrailRendererComponent>(Entity entity, TrailRendererComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<BeamRendererComponent>(Entity entity, BeamRendererComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<DecalComponent>(Entity entity, DecalComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<DistortionComponent>(Entity entity, DistortionComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<VolumeComponent>(Entity entity, VolumeComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<LocalFogVolumeComponent>(Entity entity, LocalFogVolumeComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<WaterComponent>(Entity entity, WaterComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<VfxComponent>(Entity entity, VfxComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<UIDocumentComponent>(Entity entity, UIDocumentComponent& component)
    {
    }

    GameUIManager& Scene::GetGameUI()
    {
        if (!m_GameUI)
            m_GameUI = std::make_unique<GameUIManager>();
        return *m_GameUI;
    }

    template <>
    void Scene::OnComponentAdded<VoxelWorldComponent>(Entity entity, VoxelWorldComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<SplineComponent>(Entity entity, SplineComponent& component)
    {
        component.EnsureDefaultKnots();
    }

    template <>
    void Scene::OnComponentAdded<SplineGraphComponent>(Entity entity, SplineGraphComponent& component)
    {
        component.SyncGraphSettings();
    }

    template <>
    void Scene::OnComponentAdded<SplineEdgeRefComponent>(Entity entity, SplineEdgeRefComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<SplineFollowerComponent>(Entity entity, SplineFollowerComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<SplineMeshComponent>(Entity entity, SplineMeshComponent& component)
    {
        component.Dirty = true;
    }

    template <>
    void Scene::OnComponentAdded<SplineInstancerComponent>(Entity entity, SplineInstancerComponent& component)
    {
        component.Dirty = true;
    }

    template <>
    void Scene::OnComponentAdded<SplineCollider2DComponent>(Entity entity, SplineCollider2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<TransientSplineInstanceComponent>(Entity entity, TransientSplineInstanceComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<NavBoundsComponent>(Entity entity, NavBoundsComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<NavModifierComponent>(Entity entity, NavModifierComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<NavLinkComponent>(Entity entity, NavLinkComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<NavObstacleComponent>(Entity entity, NavObstacleComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<AnimatedSpriteComponent>(Entity entity, AnimatedSpriteComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<Camera2DComponent>(Entity entity, Camera2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<Parallax2DComponent>(Entity entity, Parallax2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<Light2DComponent>(Entity entity, Light2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<LightOccluder2DComponent>(Entity entity, LightOccluder2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<Environment2DComponent>(Entity entity, Environment2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<LineRenderer2DComponent>(Entity entity, LineRenderer2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<Particles2DComponent>(Entity entity, Particles2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<TilemapComponent>(Entity entity, TilemapComponent& component)
    {
        if (!component.Data)
            component.Data = std::make_shared<TilemapData>();
    }

    template <>
    void Scene::OnComponentAdded<CapsuleCollider2DComponent>(Entity entity, CapsuleCollider2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<PolygonCollider2DComponent>(Entity entity, PolygonCollider2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<CharacterBody2DComponent>(Entity entity, CharacterBody2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<Joint2DComponent>(Entity entity, Joint2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<NavAgentComponent>(Entity entity, NavAgentComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<AudioSourceComponent>(Entity entity, AudioSourceComponent& component)
    {
        // Added in Play (a script, the Inspector): a Play On Start source plays once it has a clip that has loaded.
        if (m_AudioRunning && component.PlayOnStart)
            component.PendingPlay = true;
    }

    template <>
    void Scene::OnComponentAdded<AudioListenerComponent>(Entity entity, AudioListenerComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<AudioVolumeComponent>(Entity entity, AudioVolumeComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<PostProcessVolumeComponent>(Entity entity, PostProcessVolumeComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<AcousticProbeVolumeComponent>(Entity entity, AcousticProbeVolumeComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<ImpactSoundComponent>(Entity entity, ImpactSoundComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<CameraComponent>(Entity entity, CameraComponent& component)
    {
        if (m_ViewportWidth > 0 && m_ViewportHeight > 0)
            component.Camera.SetViewportSize(m_ViewportWidth, m_ViewportHeight);
    }

    template <>
    void Scene::OnComponentAdded<ScriptComponent>(Entity entity, ScriptComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<SpriteRendererComponent>(Entity entity, SpriteRendererComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<CircleRendererComponent>(Entity entity, CircleRendererComponent& component)
    {
    }

    /*template <>
    void Scene::OnComponentAdded<NativeScriptComponent>(Entity entity, NativeScriptComponent& component)
    {
    }*/

    template <>
    void Scene::OnComponentAdded<RigidBody2DComponent>(Entity entity, RigidBody2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<BoxCollider2DComponent>(Entity entity, BoxCollider2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<CircleCollider2DComponent>(Entity entity, CircleCollider2DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<TextComponent>(Entity entity, TextComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<MetadataComponent>(Entity entity, MetadataComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<CylinderCollider3DComponent>(Entity entity, CylinderCollider3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<PlaneCollider3DComponent>(Entity entity, PlaneCollider3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<MeshCollider3DComponent>(Entity entity, MeshCollider3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<PhysicsJoint3DComponent>(Entity entity, PhysicsJoint3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<CollisionFilter3DComponent>(Entity entity, CollisionFilter3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<BoneSocketComponent>(Entity entity, BoneSocketComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<RigidBody3DComponent>(Entity entity, RigidBody3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<BoxCollider3DComponent>(Entity entity, BoxCollider3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<SphereCollider3DComponent>(Entity entity, SphereCollider3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<CapsuleCollider3DComponent>(Entity entity, CapsuleCollider3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<CharacterController3DComponent>(Entity entity, CharacterController3DComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<LevelComponent>(Entity entity, LevelComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<LevelStreamingVolumeComponent>(Entity entity, LevelStreamingVolumeComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<WorldPartitionComponent>(Entity entity, WorldPartitionComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<NetworkIdentityComponent>(Entity entity, NetworkIdentityComponent& component)
    {
    }

    template<>
    void Scene::OnComponentAdded<WorldStreamingSourceComponent>(Entity entity, WorldStreamingSourceComponent& component)
    {
    }

    template <>
    void Scene::OnComponentAdded<HLODComponent>(Entity entity, HLODComponent& component)
    {
    }
}
