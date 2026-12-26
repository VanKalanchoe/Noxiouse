#include "ScriptBindings.h"

#include <Coral/Assembly.hpp>
#include <Coral/String.hpp>

#include <algorithm>
#include <cstring>
#include <string>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Scene/WorldTransforms.h"

namespace Nox::ScriptBindings
{
    namespace
    {
        Entity Find(uint64_t entityID, const char* call)
        {
            if (!GetScene() || !OnMainThread(call))
                return {};
            return GetScene()->GetEntityByUUID(UUID(entityID));
        }

        int32_t CopyText(const std::string& text, char* buffer, int32_t capacity)
        {
            if (buffer && capacity > 0)
                std::memcpy(buffer, text.data(), std::min(text.size(), static_cast<size_t>(capacity)));
            return static_cast<int32_t>(text.size());
        }

        // Calls `action` with the component's type: the numbers are ComponentType's (Component.cs), as in HasComponent. False: no such
        // component, or one an entity always has.
        template<typename Action>
        bool WithComponentType(int32_t componentType, Action&& action)
        {
            switch (componentType)
            {
#define NOX_COMPONENT(number, type) case number: action(static_cast<type*>(nullptr)); return true
                NOX_COMPONENT(2, AnimatorComponent);
                NOX_COMPONENT(3, CharacterController3DComponent);
                NOX_COMPONENT(4, RigidBody3DComponent);
                NOX_COMPONENT(5, TimelinePlayerComponent);
                NOX_COMPONENT(6, ParticleEmitterComponent);
                NOX_COMPONENT(7, MeshComponent);
                NOX_COMPONENT(8, AudioSourceComponent);
                NOX_COMPONENT(9, VfxComponent);
                NOX_COMPONENT(10, UIDocumentComponent);
                NOX_COMPONENT(11, SplineComponent);
                NOX_COMPONENT(12, SplineGraphComponent);
                NOX_COMPONENT(13, SplineFollowerComponent);
                NOX_COMPONENT(14, SplineMeshComponent);
                NOX_COMPONENT(15, SplineInstancerComponent);
                NOX_COMPONENT(16, SplineCollider2DComponent);
                NOX_COMPONENT(17, NavAgentComponent);
                NOX_COMPONENT(18, NavObstacleComponent);
                NOX_COMPONENT(19, AnimatedSpriteComponent);
                NOX_COMPONENT(20, Camera2DComponent);
                NOX_COMPONENT(21, Parallax2DComponent);
                NOX_COMPONENT(22, Light2DComponent);
                NOX_COMPONENT(23, LightOccluder2DComponent);
                NOX_COMPONENT(24, Environment2DComponent);
                NOX_COMPONENT(25, LineRenderer2DComponent);
                NOX_COMPONENT(26, Particles2DComponent);
                NOX_COMPONENT(27, TilemapComponent);
                NOX_COMPONENT(28, CapsuleCollider2DComponent);
                NOX_COMPONENT(29, PolygonCollider2DComponent);
                NOX_COMPONENT(30, CharacterBody2DComponent);
                NOX_COMPONENT(31, Joint2DComponent);
                NOX_COMPONENT(32, SpriteRendererComponent);
                NOX_COMPONENT(33, RigidBody2DComponent);
                NOX_COMPONENT(34, TextComponent);
                NOX_COMPONENT(35, CircleRendererComponent);
                NOX_COMPONENT(36, CameraComponent);
                NOX_COMPONENT(37, BoxCollider2DComponent);
                NOX_COMPONENT(38, CircleCollider2DComponent);
                NOX_COMPONENT(39, PointLightComponent);
                NOX_COMPONENT(40, PostProcessVolumeComponent);
#undef NOX_COMPONENT
                default: return false;
            }
        }

        bool AddTo(Entity entity, int32_t componentType)
        {
            // (a Light of another kind is one already)
            if (componentType == 39 && (entity.HasComponent<SpotLightComponent>() || entity.HasComponent<DirectionalLightComponent>() ||
                                        entity.HasComponent<RectLightComponent>() || entity.HasComponent<DiscLightComponent>()))
                return true;
            return WithComponentType(componentType, [&](auto* type)
            {
                using T = std::remove_pointer_t<decltype(type)>;
                if (entity.HasComponent<T>())
                    return;
                [[maybe_unused]] const bool hadPrimary = std::is_same_v<T, CameraComponent> && GetScene()->GetPrimaryCameraEntity();
                [[maybe_unused]] T& component = entity.AddOrReplaceComponent<T>();
                if constexpr (std::is_same_v<T, CameraComponent>)
                    component.Primary = !hadPrimary; // the view stays where it is until the script says CameraComponent.Primary
            });
        }

        Coral::Bool32 EntityAddComponent(uint64_t entityID, int32_t componentType)
        {
            Entity entity = Find(entityID, "Entity.AddComponent");
            return entity && (componentType == 1 || AddTo(entity, componentType));
        }

        Coral::Bool32 EntityRemoveComponent(uint64_t entityID, int32_t componentType)
        {
            Entity entity = Find(entityID, "Entity.RemoveComponent");
            if (!entity)
                return false;
            bool removed = false;
            WithComponentType(componentType, [&](auto* type)
            {
                using T = std::remove_pointer_t<decltype(type)>;
                removed = entity.HasComponent<T>();
                if (removed)
                    entity.RemoveComponent<T>();
            });
            return removed;
        }

        Coral::Bool32 EntityExists(uint64_t entityID)
        {
            return static_cast<bool>(Find(entityID, "Entity.Exists"));
        }

        int32_t EntityGetName(uint64_t entityID, char* buffer, int32_t capacity)
        {
            Entity entity = Find(entityID, "Entity.Name");
            return entity ? CopyText(entity.GetName(), buffer, capacity) : 0;
        }

        void EntitySetName(uint64_t entityID, Coral::String name)
        {
            if (Entity entity = Find(entityID, "Entity.Name"))
                entity.GetComponent<TagComponent>().Tag = std::string(name);
        }

        uint64_t EntityGetParent(uint64_t entityID)
        {
            Entity entity = Find(entityID, "Entity.Parent");
            Entity parent = entity ? entity.GetParent() : Entity{};
            return parent ? static_cast<uint64_t>(parent.GetUUID()) : 0;
        }

        Coral::Bool32 EntitySetParent(uint64_t entityID, uint64_t parentID, Coral::Bool32 keepWorldTransform)
        {
            Entity entity = Find(entityID, "Entity.SetParent");
            if (!entity)
                return false;
            Entity parent = parentID != 0 ? Find(parentID, "Entity.SetParent") : Entity{};
            if (parentID != 0 && !parent)
            {
                NOX_CORE_ERROR("[C#] Entity.SetParent: the new parent of '{}' does not exist (any more)", entity.GetName());
                return false;
            }
            for (Entity up = parent; up; up = up.GetParent())
            {
                if (up == entity)
                {
                    NOX_CORE_ERROR("[C#] Entity.SetParent: '{}' cannot go under itself or its own child '{}'", entity.GetName(), parent.GetName());
                    return false;
                }
            }
            RefreshWorldMatrix(entity);
            RefreshWorldMatrix(parent);
            const TransformComponent local = entity.HasComponent<TransformComponent>() ? entity.GetComponent<TransformComponent>() : TransformComponent{};
            entity.SetParent(parent);
            if (!keepWorldTransform && entity.HasComponent<TransformComponent>())
            {
                entity.GetComponent<TransformComponent>() = local;
                entity.MarkTransformDirty();
            }
            return true;
        }

        int32_t EntityGetChildCount(uint64_t entityID)
        {
            Entity entity = Find(entityID, "Entity.ChildCount");
            return entity && entity.HasComponent<RelationshipComponent>()
                       ? static_cast<int32_t>(entity.GetComponent<RelationshipComponent>().Children.size()) : 0;
        }

        uint64_t EntityGetChild(uint64_t entityID, int32_t index)
        {
            Entity entity = Find(entityID, "Entity.GetChild");
            if (!entity || !entity.HasComponent<RelationshipComponent>())
                return 0;
            const std::vector<UUID>& children = entity.GetComponent<RelationshipComponent>().Children;
            return index >= 0 && index < static_cast<int32_t>(children.size()) ? static_cast<uint64_t>(children[index]) : 0;
        }

        Coral::Bool32 EntityAddScript(uint64_t entityID, Coral::String className)
        {
            Entity entity = Find(entityID, "Entity.AddScript");
            if (!entity)
                return false;
            GetScene()->AddScript(entity, std::string(className));
            return true;
        }

        uint64_t SceneFindEntity(Coral::String nativeName)
        {
            if (!GetScene() || !OnMainThread("Scene.FindEntity"))
                return 0;
            const std::string name(nativeName);
            for (auto handle : GetScene()->GetAllEntitiesWith<TagComponent, IDComponent>())
            {
                Entity entity(handle, GetScene());
                if (entity.GetName() == name)
                    return static_cast<uint64_t>(entity.GetUUID());
            }
            return 0;
        }

        uint64_t SceneCreateSprite(Coral::String name, Coral::String texturePath, double x, double y, double z)
        {
            if (!GetScene() || !OnMainThread("Scene.CreateSprite"))
                return 0;
            Entity entity = GetScene()->CreateEntity(std::string(name));
            entity.GetComponent<TransformComponent>().Translation = { x, y, z };
            auto& sprite = entity.AddOrReplaceComponent<SpriteRendererComponent>();
            if (const std::string path(texturePath); !path.empty())
            {
                sprite.Texture = FindAssetByPath(path, AssetType::Texture2D, "Scene.CreateSprite");
                sprite.PixelsPerUnit = 1.0f;
                if (sprite.Texture != 0)
                    AssetManager::RequestAsset(sprite.Texture);
            }
            return static_cast<uint64_t>(entity.GetUUID());
        }
    }

    AssetHandle FindAssetByPath(const std::string& path, AssetType type, const char* call)
    {
        if (path.empty())
            return 0;
        const AssetHandle asset = AssetManager::ResolvePath(std::filesystem::path(path), type);
        if (asset == 0)
            NOX_CORE_ERROR("[C#] {}: the project has no {} '{}' (paths start at the asset folder: \"Sprites/Player.png\")", call,
                           type == AssetType::Texture2D ? "texture" : type == AssetType::SpriteFrames ? "Sprite Frames"
                           : type == AssetType::Font ? "font" : "asset", path);
        return asset;
    }

    void RegisterEntityExtras(Coral::ManagedAssembly& assembly)
    {
        const auto add = [&](const char* name, auto* function)
        {
            assembly.AddInternalCall("Nox.InternalCallsEntity", name, reinterpret_cast<void*>(function));
        };
        add("Entity_AddComponent", &EntityAddComponent);
        add("Entity_RemoveComponent", &EntityRemoveComponent);
        add("Entity_Exists", &EntityExists);
        add("Entity_GetName", &EntityGetName);
        add("Entity_SetName", &EntitySetName);
        add("Entity_GetParent", &EntityGetParent);
        add("Entity_SetParent", &EntitySetParent);
        add("Entity_GetChildCount", &EntityGetChildCount);
        add("Entity_GetChild", &EntityGetChild);
        add("Entity_AddScript", &EntityAddScript);
        add("Scene_CreateSprite", &SceneCreateSprite);
        add("Scene_FindEntity", &SceneFindEntity);
    }
}
