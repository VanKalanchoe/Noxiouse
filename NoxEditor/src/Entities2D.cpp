#include "Entities2D.h"

#include <array>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"
#include "NoxCore/Tilemap/TilemapData.h"

namespace Nox::Entities2D
{
    namespace
    {
        // Pixels per world unit of what is made here: one pixel is one unit, so positions are pixels (the 2D template's convention,
        // and Godot's). Component defaults that keep older scenes unchanged (a sprite's 1 x 1 quad) are not what a new one wants.
        constexpr float kPixelsPerUnit = 1.0f;

        constexpr std::array<Entry, 7> kEntries = { {
            { Kind::Sprite, "Sprite", "A picture: a texture, or a part of a sprite sheet." },
            { Kind::AnimatedSprite, "Animated Sprite", "Plays the animations of a Sprite Frames asset." },
            { Kind::Tilemap, "Tilemap", "One layer of tiles; paint it with Window > Tile Palette." },
            { Kind::Camera, "2D Camera", "An orthographic camera with Camera 2D: follows a target, limits, shake." },
            { Kind::Light, "2D Light", "Lights sprites and tiles (Environment 2D > 2D Lighting must be on)." },
            { Kind::Particles, "2D Particles", "Particles drawn as sprites, in the 2D drawing order." },
            { Kind::Environment, "Environment 2D", "The scene's 2D settings: background, 2D lighting, gravity. One per scene." },
        } };

        template <typename T>
        bool HasAny(const Scene& scene)
        {
            auto view = const_cast<Scene&>(scene).GetAllEntitiesWith<T>();
            return view.begin() != view.end();
        }

        void Place(Entity entity, const glm::dvec3& position)
        {
            entity.GetComponent<TransformComponent>().Translation = position;
            entity.MarkTransformDirty();
        }

        std::string FirstAnimation(AssetHandle frames)
        {
            // (loads it: the new entity shows its first animation at once, not the default name that may not exist in it)
            if (const Ref<SpriteFramesAsset> asset = AssetManager::GetAsset<SpriteFramesAsset>(frames); asset && !asset->Data.Animations.empty())
                return asset->Data.Animations.front().Name;
            return "default";
        }
    }

    std::span<const Entry> List() { return kEntries; }

    NoxUI::UIMenuItem Menu(const Scene& scene, std::function<void(Kind)> create)
    {
        std::vector<NoxUI::UIMenuItem> items;
        for (const Entry& entry : kEntries)
        {
            const bool enabled = entry.Type != Kind::Environment || !HasAny<Environment2DComponent>(scene);
            items.push_back({ entry.Label, "", [create, kind = entry.Type]() { create(kind); }, false, enabled, false, false, entry.Tooltip });
        }
        return { "2D", "", {}, false, true, false, false, "", std::move(items) };
    }

    Entity Create(Scene& scene, Kind kind, const glm::dvec3& position)
    {
        Entity entity;
        switch (kind)
        {
        case Kind::Sprite:
        {
            entity = scene.CreateEntity("Sprite");
            entity.AddComponent<SpriteRendererComponent>().PixelsPerUnit = kPixelsPerUnit;
            break;
        }
        case Kind::AnimatedSprite:
        {
            entity = scene.CreateEntity("Animated Sprite");
            entity.AddComponent<SpriteRendererComponent>().PixelsPerUnit = kPixelsPerUnit;
            entity.AddComponent<AnimatedSpriteComponent>();
            break;
        }
        case Kind::Tilemap:
        {
            entity = scene.CreateEntity("Tilemap");
            auto& map = entity.AddComponent<TilemapComponent>();
            map.PixelsPerUnit = kPixelsPerUnit;
            map.Data = std::make_shared<TilemapData>();
            break;
        }
        case Kind::Camera:
        {
            entity = scene.CreateEntity("2D Camera");
            // (the main camera unless the scene has one)
            bool hasPrimary = false;
            for (auto handle : scene.GetAllEntitiesWith<CameraComponent>())
                hasPrimary |= Entity(handle, &scene).GetComponent<CameraComponent>().Primary;
            auto& camera = entity.AddComponent<CameraComponent>();
            camera.Primary = !hasPrimary;
            // 11.25 m high: 180 pixels at 16 units per metre (320 x 180, the usual pixel-art view), the same picture in any unit.
            // The planes reach far both ways, so a sprite's Z never cuts it off.
            const float depth = WorldUnits::FromMeters(100.0f);
            camera.Camera.SetOrthographic(WorldUnits::FromMeters(11.25f), -depth, depth);
            camera.Camera.SetProjectionType(SceneCamera::ProjectionType::Orthographic);
            entity.AddComponent<Camera2DComponent>().PixelsPerUnit = kPixelsPerUnit;
            break;
        }
        case Kind::Light:
        {
            entity = scene.CreateEntity("2D Light");
            entity.AddComponent<Light2DComponent>();
            break;
        }
        case Kind::Particles:
        {
            entity = scene.CreateEntity("2D Particles");
            auto& particles = entity.AddComponent<Particles2DComponent>();
            // Something to see at once: a small fountain (its component defaults stand still, as a pure data default should).
            particles.InitialSpeed = { WorldUnits::FromMeters(1.0f), WorldUnits::FromMeters(2.0f) };
            particles.Gravity = { 0.0f, -WorldUnits::FromMeters(2.0f) };
            const float size = WorldUnits::FromMeters(0.15f);
            particles.StartSize = { size * 0.6f, size };
            break;
        }
        case Kind::Environment:
        {
            entity = scene.CreateEntity("Environment 2D");
            entity.AddComponent<Environment2DComponent>();
            break;
        }
        }
        if (entity)
            Place(entity, position);
        return entity;
    }

    void BuildTemplate(Scene& scene)
    {
        Create(scene, Kind::Camera).GetComponent<TagComponent>().Tag = "Camera";
        // Without a picture a sprite is a square of its colour, one unit large: the scale is its size, for the collider too.
        auto block = [&](const char* name, const glm::vec2& meters, const glm::vec2& at, const glm::vec4& color, RigidBody2DComponent::BodyType type)
        {
            Entity entity = scene.CreateEntity(name);
            entity.AddComponent<SpriteRendererComponent>().Color = color;
            entity.AddComponent<RigidBody2DComponent>().Type = type;
            entity.AddComponent<BoxCollider2DComponent>().Size = glm::vec2(0.5f);
            entity.GetComponent<TransformComponent>().Scale = glm::vec3(WorldUnits::FromMeters(meters.x), WorldUnits::FromMeters(meters.y), 1.0f);
            Place(entity, glm::dvec3(WorldUnits::FromMeters(at.x), WorldUnits::FromMeters(at.y), 0.0));
        };
        block("Floor", { 16.0f, 1.0f }, { 0.0f, -4.0f }, { 0.36f, 0.55f, 0.42f, 1.0f }, RigidBody2DComponent::BodyType::Static);
        block("Box", { 1.0f, 1.0f }, { 0.0f, 3.0f }, { 0.93f, 0.68f, 0.32f, 1.0f }, RigidBody2DComponent::BodyType::Dynamic);
    }

    const char* Icon(Entity entity)
    {
        if (entity.HasComponent<TilemapComponent>()) return "lucide:grid-3x3";
        if (entity.HasComponent<Environment2DComponent>()) return "lucide:cloud-sun";
        if (entity.HasComponent<Light2DComponent>()) return "lucide:lightbulb";
        if (entity.HasComponent<Particles2DComponent>()) return "lucide:sparkles";
        if (entity.HasComponent<CharacterBody2DComponent>()) return "lucide:footprints";
        if (entity.HasComponent<AnimatedSpriteComponent>()) return "lucide:film";
        if (entity.HasComponent<Parallax2DComponent>()) return "lucide:layers";
        if (entity.HasComponent<LineRenderer2DComponent>()) return "lucide:spline";
        return nullptr;
    }

    bool IsScene2D(const Scene& scene)
    {
        if (HasAny<Environment2DComponent>(scene) || HasAny<TilemapComponent>(scene) || HasAny<Camera2DComponent>(scene) ||
            HasAny<AnimatedSpriteComponent>(scene))
            return true;
        Scene& editable = const_cast<Scene&>(scene);
        for (auto handle : editable.GetAllEntitiesWith<CameraComponent, WorldTransformComponent>())
        {
            Entity entity(handle, &editable);
            const auto& camera = entity.GetComponent<CameraComponent>();
            if (!camera.Primary || camera.Camera.GetProjectionType() != SceneCamera::ProjectionType::Orthographic)
                continue;
            const glm::dvec3 back(entity.GetComponent<WorldTransformComponent>().WorldMatrix[2]);
            return glm::length(back) > 0.0 && glm::normalize(back).z > 0.999;
        }
        return false;
    }

    bool CanPlace(AssetType type)
    {
        return type == AssetType::Texture2D || type == AssetType::SpriteFrames || type == AssetType::TileSet;
    }

    Entity CreateFromAsset(Scene& scene, AssetHandle asset, const glm::dvec3& position)
    {
        const AssetType type = AssetManager::GetAssetType(asset);
        if (!CanPlace(type))
            return {};
        const Kind kind = type == AssetType::Texture2D ? Kind::Sprite : type == AssetType::SpriteFrames ? Kind::AnimatedSprite : Kind::Tilemap;
        Entity entity = Create(scene, kind, position);
        if (const std::string name = AssetManager::GetMetadata(asset).FilePath.stem().string(); !name.empty())
            entity.GetComponent<TagComponent>().Tag = name;
        switch (kind)
        {
        case Kind::Sprite: entity.GetComponent<SpriteRendererComponent>().Texture = asset; break;
        case Kind::AnimatedSprite:
        {
            auto& sprite = entity.GetComponent<AnimatedSpriteComponent>();
            sprite.Frames = asset;
            sprite.Animation = FirstAnimation(asset);
            break;
        }
        default: entity.GetComponent<TilemapComponent>().TileSet = asset; break;
        }
        return entity;
    }
}
