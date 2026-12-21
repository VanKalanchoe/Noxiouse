// The scene's 2D drawing and animation: sprites, animated sprites, 2D cameras, parallax, 2D particles, lines, 2D lights. Tilemaps
// are in SceneTilemap.cpp, 2D physics in ScenePhysics2D.cpp.
#include "Scene.h"

#include "Components.h"
#include "Entity.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Renderer/Font.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Renderer/Renderer2D.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"
#include "NoxCore/Tilemap/TilemapData.h"

namespace Nox
{
    void Scene::Submit2D()
    {
        std::vector<AssetHandle>& missingAssets = m_MissingAssets.Local();

        // Sprites
        {
            auto view = m_Registry.view<WorldTransformComponent, SpriteRendererComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [transform, sprite] = view.get<WorldTransformComponent, SpriteRendererComponent>(entity);
                if (sprite.Texture == 0)
                {
                    m_renderer2D->DrawQuad(m_renderer->ToRenderSpace(transform.WorldMatrix), sprite.Color, static_cast<int>(entity));
                    continue;
                }

                // Renderer2D::DrawSprite without its on-demand texture import (main thread only). Until the texture is
                // loaded the sprite draws untextured.
                Ref<Texture2D> texture(AssetManager::FindLoadedAsset<Texture2D>(sprite.Texture));
                if (!texture)
                {
                    missingAssets.push_back(sprite.Texture);
                    m_renderer2D->DrawQuad(m_renderer->ToRenderSpace(transform.WorldMatrix), sprite.Color, static_cast<int>(entity));
                    continue;
                }
                m_renderer2D->DrawQuad(m_renderer->ToRenderSpace(transform.WorldMatrix), texture, sprite.TilingFactor, sprite.Color, static_cast<int>(entity));
            }
        }

        SubmitTilemaps();

        // Circles
        {
            auto view = m_Registry.view<WorldTransformComponent, CircleRendererComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [transform, circle] = view.get<WorldTransformComponent, CircleRendererComponent>(entity);
                m_renderer2D->DrawCircle(m_renderer->ToRenderSpace(transform.WorldMatrix), circle.Color, circle.Thickness, circle.Fade, static_cast<int>(entity));
            }
        }

        // Text
        {
            auto view = m_Registry.view<WorldTransformComponent, TextComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
            for (auto entity : view)
            {
                auto [transform, text] = view.get<WorldTransformComponent, TextComponent>(entity);
                // The default font until the text's own has loaded (requested at the sync point).
                Ref<Font> font;
                if (text.Font != 0)
                {
                    if (Font* loaded = AssetManager::FindLoadedAsset<Font>(text.Font))
                        font = Ref<Font>(loaded);
                    else
                        missingAssets.push_back(text.Font);
                }
                if (!font)
                    font = Font::GetDefault();
                m_renderer2D->DrawString(text.TextString, font, m_renderer->ToRenderSpace(transform.WorldMatrix),
                                         { text.Color, text.Kerning, text.LineSpacing, text.OutlineColor, text.OutlineThickness, text.BackgroundColor,
                                           text.BackgroundPadding },
                                         static_cast<int>(entity));
            }
        }
    }

    // On workers with the other update systems (declared access: RegisterSystems).
    void Scene::UpdateSprites2D()
    {
    }

    // Main thread, after scripts' OnLateUpdate: cameras follow, then parallax layers. True when a transform changed.
    bool Scene::UpdateCameras2D(float deltaTime)
    {
        return false;
    }

    void Scene::CollectAssetReferences2D(std::unordered_set<AssetHandle>& outHandles) const
    {
        for (auto entity : m_Registry.view<SpriteRendererComponent>())
            outHandles.insert(m_Registry.get<SpriteRendererComponent>(entity).Texture);
        std::vector<AssetHandle> textures;
        for (auto entity : m_Registry.view<AnimatedSpriteComponent>())
        {
            const AssetHandle frames = m_Registry.get<AnimatedSpriteComponent>(entity).Frames;
            outHandles.insert(frames);
            if (const SpriteFramesAsset* asset = AssetManager::FindLoadedAsset<SpriteFramesAsset>(frames))
                asset->Data.CollectTextures(textures);
        }
        for (auto entity : m_Registry.view<TilemapComponent>())
        {
            const AssetHandle tileSet = m_Registry.get<TilemapComponent>(entity).TileSet;
            outHandles.insert(tileSet);
            if (const TileSetAsset* asset = AssetManager::FindLoadedAsset<TileSetAsset>(tileSet))
                asset->Data.CollectTextures(textures);
        }
        for (auto entity : m_Registry.view<LineRenderer2DComponent>())
            outHandles.insert(m_Registry.get<LineRenderer2DComponent>(entity).Texture);
        for (auto entity : m_Registry.view<Particles2DComponent>())
            outHandles.insert(m_Registry.get<Particles2DComponent>(entity).Texture);
        outHandles.insert(textures.begin(), textures.end());
    }

    void Scene::Reset2DRuntimeState(entt::registry& registry, entt::entity entity)
    {
        if (auto* body = registry.try_get<RigidBody2DComponent>(entity))
            body->RuntimeBody = b2_nullBodyId;
        if (auto* character = registry.try_get<CharacterBody2DComponent>(entity))
        {
            character->RuntimeBody = b2_nullBodyId;
            character->Velocity = glm::vec2(0.0f);
        }
        if (auto* joint = registry.try_get<Joint2DComponent>(entity))
            joint->RuntimeJoint = b2_nullJointId;
        if (auto* tilemap = registry.try_get<TilemapComponent>(entity))
        {
            // Cells of its own: Play must not edit the editor's map, a copy not the original's.
            tilemap->Data = tilemap->Data ? std::make_shared<TilemapData>(*tilemap->Data) : std::make_shared<TilemapData>();
            tilemap->RuntimeBody = b2_nullBodyId;
            tilemap->CollisionVersion = 0;
        }
        if (auto* sprite = registry.try_get<AnimatedSpriteComponent>(entity))
        {
            sprite->Playing = sprite->Started = sprite->Finished = false;
            sprite->Frame = 0;
            sprite->FrameTime = 0.0f;
            sprite->Direction = 1;
            sprite->AppliedAnimation.clear();
            sprite->FiredEvents.clear();
        }
        if (auto* camera = registry.try_get<Camera2DComponent>(entity))
        {
            camera->Initialized = false;
            camera->Trauma = 0.0f;
        }
        if (auto* parallax = registry.try_get<Parallax2DComponent>(entity))
            parallax->Initialized = false;
        if (auto* particles = registry.try_get<Particles2DComponent>(entity))
        {
            particles->Particles.clear();
            particles->EmitTime = 0.0f;
            particles->Emitted = 0;
            particles->Started = false;
        }
    }
}
