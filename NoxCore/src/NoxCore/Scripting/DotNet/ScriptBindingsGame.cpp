#include "ScriptBindings.h"

#include <Coral/Assembly.hpp>
#include <Coral/String.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include <glm/gtc/quaternion.hpp>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Physics/Physics3DScene.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"

namespace Nox::ScriptBindings
{
    namespace
    {
        struct ManagedClock // (InternalCallsGame.cs GameClock)
        {
            double Elapsed, UnscaledElapsed;
            float DeltaTime, UnscaledDeltaTime;
            int64_t Frame;
        };

        struct ManagedHit // (Physics.cs RaycastHit)
        {
            uint64_t Entity;
            double Point[3];
            float Normal[3];
            float Distance;
        };

        struct ManagedLight
        {
            float Color[3];
            float Intensity;
            float Range;
            float Scattering;
        };

        Entity Find(uint64_t entityID, const char* call)
        {
            if (!GetScene() || !OnMainThread(call))
                return {};
            return GetScene()->GetEntityByUUID(UUID(entityID));
        }

        void LogWrite(int32_t level, Coral::String message)
        {
            if (level >= 2)
                NOX_CORE_ERROR("[C#] {}", std::string(message));
            else
                NOX_CORE_WARN("[C#] {}", std::string(message));
        }

        void InputSetCursorVisible(uint32_t visible) { Input::SetGameCursorVisible(visible != 0); }
        uint32_t InputIsCursorVisible() { return Input::IsGameCursorVisible() ? 1u : 0u; }

        void TimeGetClock(ManagedClock* out)
        {
            *out = {};
            if (const Scene* scene = GetScene())
            {
                const Scene::GameClock& clock = scene->GetClock();
                *out = { clock.Elapsed, clock.UnscaledElapsed, clock.DeltaTime, clock.UnscaledDeltaTime, static_cast<int64_t>(clock.Frame) };
            }
        }

        float TimeGetScale() { return GetScene() ? GetScene()->GetTimeScale() : 1.0f; }

        void TimeSetScale(float scale)
        {
            if (GetScene() && OnMainThread("Time.Scale") && std::isfinite(scale))
                GetScene()->SetTimeScale(scale);
        }

        // Nox.PhysicsLayers: the engine's layer bits, and bit 15 for triggers.
        struct Layers
        {
            uint16_t Mask;
            bool Triggers;
        };
        Layers LayersOf(int32_t layers)
        {
            const bool triggers = (layers & 0x8000) != 0;
            const uint16_t mask = static_cast<uint16_t>(layers & 0x7FFF);
            return { static_cast<uint16_t>(triggers ? mask | (1u << PhysicsLayers::TRIGGER) : mask), triggers };
        }

        // Radius 0: a ray.
        Coral::Bool32 PhysicsSphereCast(double x, double y, double z, float radius, float directionX, float directionY, float directionZ, float distance,
                                        int32_t layers, ManagedHit* out)
        {
            *out = {};
            if (!GetScene() || !OnMainThread("Physics"))
                return false;
            IPhysics3DScene* physics = GetScene()->GetPhysics3DScene();
            glm::vec3 direction(directionX, directionY, directionZ);
            if (!physics || !(glm::length(direction) > 1e-6f) || !(distance > 0.0f))
                return false;
            direction = glm::normalize(direction);
            const auto [mask, triggers] = LayersOf(layers);
            Entity entity;
            glm::dvec3 point;
            glm::vec3 normal;
            if (radius > 0.0f)
            {
                ShapeCastHit hit;
                if (!physics->SphereCast({ x, y, z }, radius, direction, distance, hit, mask, triggers))
                    return false;
                entity = hit.HitEntity, point = hit.ContactPosition, normal = hit.ContactNormal, out->Distance = hit.Distance;
            }
            else
            {
                RayCastHit hit;
                if (!physics->RayCast({ x, y, z }, direction, distance, hit, mask, triggers))
                    return false;
                entity = hit.HitEntity, point = hit.Position, normal = hit.Normal, out->Distance = hit.Distance;
            }
            out->Entity = entity ? static_cast<uint64_t>(entity.GetUUID()) : 0;
            for (int axis = 0; axis < 3; ++axis)
            {
                out->Point[axis] = point[axis];
                out->Normal[axis] = normal[axis];
            }
            return true;
        }

        // How many there are; at most `capacity` of them are written.
        int32_t WriteEntities(std::span<const Entity> entities, uint64_t* out, int32_t capacity)
        {
            const size_t written = std::min(entities.size(), static_cast<size_t>(std::max(capacity, 0)));
            for (size_t index = 0; index < written; ++index)
                out[index] = Entity(entities[index]).GetUUID();
            return static_cast<int32_t>(entities.size());
        }

        int32_t PhysicsOverlapSphere(double x, double y, double z, float radius, int32_t layers, uint64_t* out, int32_t capacity)
        {
            if (!GetScene() || !OnMainThread("Physics.OverlapSphere") || !GetScene()->GetPhysics3DScene())
                return 0;
            const auto [mask, triggers] = LayersOf(layers);
            return WriteEntities(GetScene()->GetPhysics3DScene()->OverlapSphere({ x, y, z }, radius, mask, triggers), out, capacity);
        }

        int32_t PhysicsOverlapBox(double x, double y, double z, const glm::vec3* halfExtents, const glm::vec3* eulerDegrees, int32_t layers, uint64_t* out,
                                  int32_t capacity)
        {
            if (!GetScene() || !OnMainThread("Physics.OverlapBox") || !GetScene()->GetPhysics3DScene())
                return 0;
            const auto [mask, triggers] = LayersOf(layers);
            return WriteEntities(GetScene()->GetPhysics3DScene()->OverlapBox({ x, y, z }, *halfExtents, glm::quat(glm::radians(*eulerDegrees)), mask, triggers),
                                 out, capacity);
        }

        // The entity's light, whichever kind it has (range null: a directional light).
        struct LightFields
        {
            glm::vec3* Color = nullptr;
            float* Intensity = nullptr;
            float* Range = nullptr;
            float* Scattering = nullptr; // (null: a rect or disc light, which does not light the fog)
        };
        LightFields LightOf(Entity entity)
        {
            if (!entity)
                return {};
            if (entity.HasComponent<PointLightComponent>())
            {
                auto& light = entity.GetComponent<PointLightComponent>();
                return { &light.Color, &light.Intensity, &light.Range, &light.VolumetricScattering };
            }
            if (entity.HasComponent<SpotLightComponent>())
            {
                auto& light = entity.GetComponent<SpotLightComponent>();
                return { &light.Color, &light.Intensity, &light.Range, &light.VolumetricScattering };
            }
            if (entity.HasComponent<RectLightComponent>())
            {
                auto& light = entity.GetComponent<RectLightComponent>();
                return { &light.Color, &light.Intensity, &light.Range };
            }
            if (entity.HasComponent<DiscLightComponent>())
            {
                auto& light = entity.GetComponent<DiscLightComponent>();
                return { &light.Color, &light.Intensity, &light.Range };
            }
            if (entity.HasComponent<DirectionalLightComponent>())
            {
                auto& light = entity.GetComponent<DirectionalLightComponent>();
                return { &light.Color, &light.Intensity, nullptr, &light.VolumetricScattering };
            }
            return {};
        }

        Coral::Bool32 LightGet(uint64_t entityID, ManagedLight* out)
        {
            *out = {};
            const LightFields light = LightOf(Find(entityID, "LightComponent"));
            if (!light.Color)
                return false;
            *out = { { light.Color->x, light.Color->y, light.Color->z }, *light.Intensity, light.Range ? *light.Range : 0.0f,
                     light.Scattering ? *light.Scattering : 0.0f };
            return true;
        }

        // what: 1 Enabled, 2 Blend Weight, 3 Priority, 4 Saturation, 5 Contrast, 6 Vignette, 7 Film Grain, 8 Chromatic Aberration
        float* PostProcessValue(PostProcessVolumeComponent& volume, int32_t what)
        {
            switch (what)
            {
                case 2: return &volume.BlendWeight;
                case 4: return &volume.Settings.Saturation;
                case 5: return &volume.Settings.Contrast;
                case 6: return &volume.Settings.Vignette;
                case 7: return &volume.Settings.FilmGrain;
                case 8: return &volume.Settings.ChromaticAberration;
                default: return nullptr;
            }
        }

        float PostProcessGet(uint64_t entityID, int32_t what)
        {
            Entity entity = Find(entityID, "PostProcessVolumeComponent");
            if (!entity || !entity.HasComponent<PostProcessVolumeComponent>())
                return 0.0f;
            auto& volume = entity.GetComponent<PostProcessVolumeComponent>();
            const float* value = PostProcessValue(volume, what);
            return value ? *value : what == 1 ? (volume.Enabled ? 1.0f : 0.0f) : what == 3 ? static_cast<float>(volume.Priority) : 0.0f;
        }

        void PostProcessSet(uint64_t entityID, int32_t what, float value)
        {
            Entity entity = Find(entityID, "PostProcessVolumeComponent");
            if (!entity || !entity.HasComponent<PostProcessVolumeComponent>() || !std::isfinite(value))
                return;
            auto& volume = entity.GetComponent<PostProcessVolumeComponent>();
            if (what == 1)
                volume.Enabled = value != 0.0f;
            else if (what == 3)
                volume.Priority = static_cast<int32_t>(std::clamp(value, -100.0f, 100.0f));
            else if (float* target = PostProcessValue(volume, what))
                *target = what == 2 ? std::clamp(value, 0.0f, 1.0f) : std::max(value, 0.0f);
        }

        void LightSet(uint64_t entityID, int32_t what, float x, float y, float z)
        {
            Entity entity = Find(entityID, "LightComponent");
            const LightFields light = LightOf(entity);
            if (!light.Color)
                return;
            switch (what)
            {
                case 1: *light.Color = glm::vec3(x, y, z); break;
                case 2: *light.Intensity = std::max(x, 0.0f); break;
                case 3:
                    if (light.Range)
                        *light.Range = std::max(x, 0.0f);
                    break;
                case 4:
                    if (entity.HasComponent<SpotLightComponent>())
                    {
                        auto& spot = entity.GetComponent<SpotLightComponent>();
                        spot.OuterAngle = std::clamp(y, 0.1f, 89.0f);
                        spot.InnerAngle = std::clamp(x, 0.0f, spot.OuterAngle);
                    }
                    break;
                case 5:
                    if (light.Scattering && std::isfinite(x))
                        *light.Scattering = std::max(x, 0.0f);
                    break;
                default: break;
            }
        }

        SceneCamera* PrimaryCamera()
        {
            Entity camera = GetScene() && OnMainThread("Camera.FieldOfView") ? GetScene()->GetPrimaryCameraEntity() : Entity{};
            return camera && camera.HasComponent<CameraComponent>() ? &camera.GetComponent<CameraComponent>().Camera : nullptr;
        }
        float CameraGetFieldOfView()
        {
            const SceneCamera* camera = PrimaryCamera();
            return camera ? glm::degrees(camera->GetPerspectiveVerticalFOV()) : 0.0f;
        }
        void CameraSetFieldOfView(float degrees)
        {
            if (SceneCamera* camera = PrimaryCamera(); camera && std::isfinite(degrees))
                camera->SetPerspectiveVerticalFOV(glm::radians(std::clamp(degrees, 1.0f, 170.0f)));
        }

        // (what: 0 the First Person FOV, 1 the First Person Scale)
        CameraComponent* PrimaryCameraComponent()
        {
            Entity camera = GetScene() && OnMainThread("Camera.FirstPersonFieldOfView") ? GetScene()->GetPrimaryCameraEntity() : Entity{};
            return camera && camera.HasComponent<CameraComponent>() ? &camera.GetComponent<CameraComponent>() : nullptr;
        }
        float CameraGetFirstPerson(int32_t what)
        {
            const CameraComponent* camera = PrimaryCameraComponent();
            return !camera ? 0.0f : what == 0 ? camera->FirstPersonFOV : camera->FirstPersonScale;
        }
        void CameraSetFirstPerson(int32_t what, float value)
        {
            CameraComponent* camera = PrimaryCameraComponent();
            if (!camera || !std::isfinite(value))
                return;
            (what == 0 ? camera->FirstPersonFOV : camera->FirstPersonScale) = what == 0 ? std::clamp(value, 0.0f, 170.0f) : std::clamp(value, 0.01f, 1.0f);
        }
        void CameraToFirstPerson(double* x, double* y, double* z)
        {
            if (!GetScene() || !OnMainThread("Camera.ToFirstPerson"))
                return;
            const glm::dvec4 at = GetScene()->GetFirstPersonTransform() * glm::dvec4(*x, *y, *z, 1.0);
            *x = at.x;
            *y = at.y;
            *z = at.z;
        }

        void ParticlesEmitAt(uint64_t entityID, double x, double y, double z, float directionX, float directionY, float directionZ, int32_t count)
        {
            Entity entity = Find(entityID, "ParticleEmitterComponent.EmitAt");
            if (!entity || !entity.HasComponent<ParticleEmitterComponent>() || count <= 0)
                return;
            auto& emitter = entity.GetComponent<ParticleEmitterComponent>();
            if (emitter.GpuSimulated)
            {
                NOX_CORE_ERROR("[C#] ParticleEmitterComponent.EmitAt: '{}' is simulated on the GPU, which spawns where the emitter stands: turn Simulate on GPU "
                               "off, or spawn it as an effect (Vfx.Spawn)", entity.GetName());
                return;
            }
            // (more than it can hold would only be dropped at the spawn)
            auto& bursts = emitter.Simulation.PendingBurstsAt;
            if (bursts.size() < std::max(emitter.MaxParticles, 1u))
                bursts.push_back({ { x, y, z }, { directionX, directionY, directionZ }, static_cast<uint32_t>(count) });
        }

        MaterialComponent* Materials(Entity entity, bool add)
        {
            if (!entity || !entity.HasComponent<MeshComponent>())
                return nullptr;
            if (entity.HasComponent<MaterialComponent>())
                return &entity.GetComponent<MaterialComponent>();
            return add ? &entity.AddComponent<MaterialComponent>() : nullptr;
        }

        // The mesh's material slots; for one still loading more than it is likely to have (overrides of slots it has not are not used).
        size_t SlotCount(AssetHandle mesh)
        {
            const AssetType type = AssetManager::GetAssetType(mesh);
            if (const StaticMesh* staticMesh = type == AssetType::StaticMesh ? AssetManager::FindLoadedAsset<StaticMesh>(mesh) : nullptr)
                return std::max<size_t>(staticMesh->GetMaterialAssets().size(), 1);
            if (const Mesh* skinned = type == AssetType::Mesh ? AssetManager::FindLoadedAsset<Mesh>(mesh) : nullptr)
                return std::max<size_t>(skinned->GetMaterialAssets().size(), 1);
            return 32;
        }

        Coral::Bool32 MeshSetSlotMaterial(uint64_t entityID, Coral::String pathValue, int32_t slot)
        {
            Entity entity = Find(entityID, "MeshComponent.SetMaterial");
            const std::string path(pathValue);
            AssetHandle material = 0;
            if (!path.empty())
            {
                material = AssetManager::ResolvePath(std::filesystem::path(path), AssetType::Material);
                if (material == 0)
                {
                    NOX_CORE_ERROR("[C#] MeshComponent.SetMaterial: no material '{}' in the asset registry", path);
                    return false;
                }
            }
            MaterialComponent* materials = Materials(entity, material != 0);
            if (!materials)
                return material == 0;
            if (slot >= 0)
            {
                if (static_cast<size_t>(slot) >= materials->MaterialAssets.size() && slot < 1024)
                    materials->MaterialAssets.resize(static_cast<size_t>(slot) + 1, AssetHandle(0));
                if (static_cast<size_t>(slot) < materials->MaterialAssets.size())
                    materials->MaterialAssets[static_cast<size_t>(slot)] = material;
                return true;
            }
            materials->MaterialAssets.assign(std::max(SlotCount(entity.GetComponent<MeshComponent>().Mesh), materials->MaterialAssets.size()), material);
            return true;
        }

        int32_t MeshFindMaterialSlot(uint64_t entityID, Coral::String nameValue)
        {
            Entity entity = Find(entityID, "MeshComponent.FindMaterialSlot");
            const std::string name = nameValue;
            if (!entity || !entity.HasComponent<MeshComponent>())
                return -1;
            const AssetHandle handle = entity.GetComponent<MeshComponent>().Mesh;
            const auto find = [&name](const auto& mesh)
            {
                for (uint64_t slot = 0; slot < mesh.GetSubMeshCount(); ++slot)
                    if (mesh.GetMaterial(slot).Name == name)
                        return static_cast<int32_t>(slot);
                return -1;
            };
            const AssetType type = AssetManager::GetAssetType(handle);
            if (const StaticMesh* staticMesh = type == AssetType::StaticMesh ? AssetManager::FindLoadedAsset<StaticMesh>(handle) : nullptr)
                return find(*staticMesh);
            if (const Mesh* skinned = type == AssetType::Mesh ? AssetManager::FindLoadedAsset<Mesh>(handle) : nullptr)
                return find(*skinned);
            return -1;
        }

        void MeshSetMaterialValue(uint64_t entityID, int32_t value, float x, float y, float z, int32_t slot)
        {
            Entity entity = Find(entityID, "MeshComponent.SetMaterialValue");
            MaterialComponent* materials = value >= 0 && value < static_cast<int32_t>(MaterialParameter::Count) ? Materials(entity, true) : nullptr;
            if (!materials)
                return;
            const auto name = static_cast<MaterialParameter>(value);
            const uint32_t at = slot < 0 ? UINT32_MAX : static_cast<uint32_t>(slot);
            for (MaterialComponent::Parameter& parameter : materials->Parameters)
            {
                if (parameter.Name == name && parameter.Slot == at)
                {
                    parameter.Value = glm::vec4(x, y, z, 1.0f);
                    return;
                }
            }
            materials->Parameters.push_back({ name, glm::vec4(x, y, z, 1.0f), at });
        }

        void MeshClearMaterialValue(uint64_t entityID, int32_t value, int32_t slot)
        {
            MaterialComponent* materials = Materials(Find(entityID, "MeshComponent.ClearMaterialValue"), false);
            if (!materials)
                return;
            std::erase_if(materials->Parameters, [&](const MaterialComponent::Parameter& parameter)
            {
                return static_cast<int32_t>(parameter.Name) == value && (slot < 0 || parameter.Slot == static_cast<uint32_t>(slot));
            });
        }
    }

    void RegisterGame(Coral::ManagedAssembly& assembly)
    {
        auto add = [&assembly](const char* name, auto* function) { assembly.AddInternalCall("Nox.InternalCallsGame", name, reinterpret_cast<void*>(function)); };
        add("Log_Write", &LogWrite);
        add("Input_SetCursorVisible", &InputSetCursorVisible);
        add("Input_IsCursorVisible", &InputIsCursorVisible);
        add("Time_GetClock", &TimeGetClock);
        add("Time_GetScale", &TimeGetScale);
        add("Time_SetScale", &TimeSetScale);
        add("Physics_SphereCast", &PhysicsSphereCast);
        add("Physics_OverlapSphere", &PhysicsOverlapSphere);
        add("Physics_OverlapBox", &PhysicsOverlapBox);
        add("Light_Get", &LightGet);
        add("Light_Set", &LightSet);
        add("PostProcess_Get", &PostProcessGet);
        add("PostProcess_Set", &PostProcessSet);
        add("Camera_GetFieldOfView", &CameraGetFieldOfView);
        add("Camera_SetFieldOfView", &CameraSetFieldOfView);
        add("Camera_GetFirstPerson", &CameraGetFirstPerson);
        add("Camera_SetFirstPerson", &CameraSetFirstPerson);
        add("Camera_ToFirstPerson", &CameraToFirstPerson);
        add("Particles_EmitAt", &ParticlesEmitAt);
        add("Mesh_SetSlotMaterial", &MeshSetSlotMaterial);
        add("Mesh_SetMaterialValue", &MeshSetMaterialValue);
        add("Mesh_ClearMaterialValue", &MeshClearMaterialValue);
        add("Mesh_FindMaterialSlot", &MeshFindMaterialSlot);
    }
}
