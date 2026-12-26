// The scene's 2D drawing and animation: sprites, animated sprites, 2D cameras, parallax, 2D particles, lines, 2D lights. Tilemaps
// are in SceneTilemap.cpp, 2D physics in ScenePhysics2D.cpp.
#include "Scene.h"

#include "Components.h"
#include "Entity.h"
#include "SceneGraph.h"
#include "WorldTransforms.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Renderer/Font.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Renderer/Renderer2D.h"
#include "NoxCore/Renderer/Texture2D.h"
#include "NoxCore/Sprite2D/CameraMotion2D.h"
#include "NoxCore/Sprite2D/ParticleSimulation2D.h"
#include "NoxCore/Sprite2D/SpriteAnimator.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"
#include "NoxCore/Tilemap/TilemapData.h"

namespace Nox
{
    namespace
    {
        // A texture asset if it is loaded; asks for it (at the sync point: this runs on a worker) if not.
        const Texture2D* LoadedTexture(AssetHandle handle, std::vector<AssetHandle>& missing)
        {
            const Texture2D* texture = AssetManager::FindLoadedAsset<Texture2D>(handle);
            if (!texture)
                missing.push_back(handle);
            return texture;
        }

        // Once at the entity's place, or for every copy of a repeating Parallax 2D it is under (Repeat2DComponent).
        template <typename Function>
        void ForEachCopy(const entt::registry& registry, entt::entity entity, const glm::dmat4& world, Function&& draw)
        {
            const Repeat2DComponent* repeat = registry.try_get<Repeat2DComponent>(entity);
            if (!repeat)
            {
                draw(world);
                return;
            }
            for (int y = repeat->First.y; y <= repeat->Last.y; ++y)
            {
                for (int x = repeat->First.x; x <= repeat->Last.x; ++x)
                {
                    glm::dmat4 copy = world;
                    copy[3].x += repeat->Step.x * x;
                    copy[3].y += repeat->Step.y * y;
                    draw(copy);
                }
            }
        }

        // Frame `index` of a sheet, cut out of a region in pixels.
        glm::vec4 FrameRegion(const glm::vec4& region, int32_t columns, int32_t rows, int32_t index)
        {
            columns = std::max(columns, 1);
            rows = std::max(rows, 1);
            index = std::clamp(index, 0, columns * rows - 1);
            const glm::vec2 size(region.z / static_cast<float>(columns), region.w / static_cast<float>(rows));
            return glm::vec4(region.x + size.x * static_cast<float>(index % columns), region.y + size.y * static_cast<float>(index / columns), size.x, size.y);
        }
    }

    void Scene::Submit2D()
    {
        std::vector<AssetHandle>& missingAssets = m_MissingAssets.Local();
        const auto excluded = entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>;

        SubmitLights2D(); // before what blocks them (tilemaps bring their own occluders)

        // Sprites
        {
            auto view = m_Registry.view<WorldTransformComponent, SpriteRendererComponent>(excluded);
            for (auto entity : view)
            {
                auto [transform, sprite] = view.get<WorldTransformComponent, SpriteRendererComponent>(entity);
                const AssetHandle handle = sprite.Animated ? sprite.AnimatedTexture : sprite.Texture;
                if (sprite.Animated && handle == 0)
                    continue; // its frames are still loading

                SpriteDrawParams params;
                params.Pivot = sprite.Pivot;
                params.Color = sprite.Color;
                params.Flash = sprite.FlashColor;
                params.Filter = sprite.Filter;
                params.Blend = sprite.Blend;
                params.Unlit = sprite.Unlit;
                params.EntityID = static_cast<int>(entity);
                params.Sort = { sprite.SortingLayer, sprite.OrderInLayer, sprite.YSort, 0.0f };

                const bool sized = sprite.DrawMode != SpriteDrawMode::Simple && sprite.DrawSize.x > 0.0f && sprite.DrawSize.y > 0.0f;
                if (handle != 0)
                {
                    // Nothing until the picture is there: a white rectangle flashing up is worse than a sprite that comes a moment later.
                    params.Texture = LoadedTexture(handle, missingAssets);
                    if (!params.Texture)
                        continue;
                    const glm::vec4 whole(0.0f, 0.0f, params.Texture->GetFullWidth(), params.Texture->GetFullHeight());
                    if (sprite.Animated)
                        params.Region = sprite.AnimatedRegion;
                    else
                    {
                        const bool cut = sprite.RegionEnabled && sprite.RegionRect.z > 0.0f && sprite.RegionRect.w > 0.0f;
                        params.Region = FrameRegion(cut ? sprite.RegionRect : whole, sprite.HFrames, sprite.VFrames, sprite.Frame);
                    }
                    if (params.Region.z <= 0.0f || params.Region.w <= 0.0f)
                        params.Region = whole;

                    const glm::vec2 pixels(params.Region.z, params.Region.w);
                    params.FlipH = sprite.FlipH;
                    params.FlipV = sprite.FlipV;
                    // World units per pixel; without Pixels Per Unit the picture is 1 x 1 whatever its shape.
                    const glm::vec2 perPixel = sprite.PixelsPerUnit > 0.0f ? glm::vec2(1.0f / sprite.PixelsPerUnit) : 1.0f / pixels;
                    params.Size = sized ? sprite.DrawSize : pixels * perPixel;
                    params.Mode = sprite.DrawMode;
                    params.DrawnPixels = params.Size / perPixel;
                    params.SliceBorder = sprite.SliceBorder;
                    // (A 1 x 1 quad never repeated its picture, whatever its Tiling said: scenes from then look the same.)
                    if (sprite.PixelsPerUnit > 0.0f && sprite.DrawMode == SpriteDrawMode::Simple && sprite.TilingFactor > 0.0f && sprite.TilingFactor != 1.0f)
                    {
                        params.Mode = SpriteDrawMode::Tiled;
                        params.DrawnPixels = pixels * sprite.TilingFactor;
                    }
                }
                else if (sized)
                    params.Size = sprite.DrawSize;

                ForEachCopy(m_Registry, entity, transform.WorldMatrix, [&](const glm::dmat4& world)
                {
                    params.Transform = m_renderer->ToRenderSpace(world);
                    params.Sort.Y = params.Transform[3].y + sprite.YSortOffset;
                    m_renderer2D->DrawSprite(params);
                });
            }
        }

        SubmitTilemaps();

        // Lines
        {
            auto view = m_Registry.view<WorldTransformComponent, LineRenderer2DComponent>(excluded);
            for (auto entity : view)
            {
                auto [transform, line] = view.get<WorldTransformComponent, LineRenderer2DComponent>(entity);
                if (line.Points.size() < 2)
                    continue;
                LineStripParams params;
                params.StartWidth = line.Width;
                params.EndWidth = line.EndWidth < 0.0f ? line.Width : line.EndWidth;
                params.StartColor = line.Color;
                params.EndColor = line.EndColor;
                params.Closed = line.Closed;
                params.RoundJoints = line.RoundJoints;
                params.Filter = line.Filter;
                params.Blend = line.Blend;
                params.Unlit = line.Unlit;
                params.EntityID = static_cast<int>(entity);
                params.Sort = { line.SortingLayer, line.OrderInLayer };
                if (line.Texture != 0)
                {
                    params.Texture = LoadedTexture(line.Texture, missingAssets);
                    if (!params.Texture)
                        continue;
                }
                ForEachCopy(m_Registry, entity, transform.WorldMatrix, [&](const glm::dmat4& world)
                {
                    params.Transform = m_renderer->ToRenderSpace(world);
                    m_renderer2D->DrawLineStrip2D(line.Points, params);
                });
            }
        }

        // Particles: each emitter is one thing in the drawing order.
        {
            auto view = m_Registry.view<WorldTransformComponent, Particles2DComponent>(excluded);
            for (auto entity : view)
            {
                auto [transform, particles] = view.get<WorldTransformComponent, Particles2DComponent>(entity);
                if (particles.Particles.empty())
                    continue;
                SpriteDrawParams params;
                glm::vec4 whole(0.0f);
                if (particles.Texture != 0)
                {
                    params.Texture = LoadedTexture(particles.Texture, missingAssets);
                    if (!params.Texture)
                        continue;
                    whole = glm::vec4(0.0f, 0.0f, params.Texture->GetFullWidth(), params.Texture->GetFullHeight());
                }
                const int32_t frames = std::max(particles.HFrames, 1) * std::max(particles.VFrames, 1);
                params.Filter = particles.Filter;
                params.Blend = particles.Blend;
                params.Unlit = particles.Unlit;
                params.EntityID = static_cast<int>(entity);
                params.Sort = { particles.SortingLayer, particles.OrderInLayer };
                ForEachCopy(m_Registry, entity, transform.WorldMatrix, [&](const glm::dmat4& world)
                {
                    const glm::mat4 emitter = m_renderer->ToRenderSpace(world);
                    // World-space particles stay where they were born; a copy's are moved as far as the copy is.
                    const glm::dvec2 shift = glm::dvec2(world[3]) - glm::dvec2(transform.WorldMatrix[3]);
                    m_renderer2D->BeginGroup(params.Sort, emitter[3].z);
                    for (const Particles2DComponent::Particle& particle : particles.Particles)
                    {
                        const float age = particle.Lifetime > 0.0f ? glm::clamp(particle.Age / particle.Lifetime, 0.0f, 1.0f) : 0.0f;
                        const float size = particle.Size * glm::mix(1.0f, particles.EndSizeScale, age);
                        const float cosine = std::cos(particle.Angle), sine = std::sin(particle.Angle);
                        glm::mat4 place(1.0f);
                        place[0] = glm::vec4(cosine, sine, 0.0f, 0.0f);
                        place[1] = glm::vec4(-sine, cosine, 0.0f, 0.0f);
                        if (particles.LocalSpace)
                        {
                            place[3] = glm::vec4(glm::vec2(particle.Position), 0.0f, 1.0f);
                            params.Transform = emitter * place;
                        }
                        else
                        {
                            place[3] = glm::vec4(m_renderer->ToRenderSpace(glm::dvec3(particle.Position + shift, world[3].z)), 1.0f);
                            params.Transform = place;
                        }
                        params.Size = glm::vec2(size);
                        if (params.Texture)
                        {
                            const int32_t frame = particles.AnimateFrames ? std::min(static_cast<int32_t>(age * static_cast<float>(frames)), frames - 1) : particle.Frame;
                            params.Region = FrameRegion(whole, particles.HFrames, particles.VFrames, frame);
                            params.Size.y = size * params.Region.w / std::max(params.Region.z, 1e-6f);
                        }
                        params.Color = glm::mix(particles.StartColor, particles.EndColor, age);
                        m_renderer2D->DrawSprite(params);
                    }
                    m_renderer2D->EndGroup();
                });
            }
        }

        // Circles
        {
            auto view = m_Registry.view<WorldTransformComponent, CircleRendererComponent>(excluded);
            for (auto entity : view)
            {
                auto [transform, circle] = view.get<WorldTransformComponent, CircleRendererComponent>(entity);
                ForEachCopy(m_Registry, entity, transform.WorldMatrix, [&](const glm::dmat4& world)
                {
                    m_renderer2D->DrawCircle(m_renderer->ToRenderSpace(world), circle.Color, circle.Thickness, circle.Fade, static_cast<int>(entity),
                                             { circle.SortingLayer, circle.OrderInLayer }, circle.Unlit);
                });
            }
        }

        // Text
        {
            auto view = m_Registry.view<WorldTransformComponent, TextComponent>(excluded);
            for (auto entity : view)
            {
                auto [transform, text] = view.get<WorldTransformComponent, TextComponent>(entity);
                if (text.TextString.empty() || text.Size <= 0.0f)
                    continue;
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
                Renderer2D::TextParams params{ text.Color, text.Kerning, text.LineSpacing, text.OutlineColor, text.OutlineThickness, text.BackgroundColor,
                                               text.BackgroundPadding };
                params.HorizontalAlign = text.HorizontalAlign;
                params.VerticalAlign = text.VerticalAlign;
                params.WrapWidth = text.WrapWidth / text.Size;
                params.HardEdges = text.Filter == SpriteFilter::Nearest;
                params.Unlit = text.Unlit;
                params.Sort = { text.SortingLayer, text.OrderInLayer };
                ForEachCopy(m_Registry, entity, transform.WorldMatrix, [&](const glm::dmat4& world)
                {
                    const glm::mat4 place = glm::scale(m_renderer->ToRenderSpace(world), glm::vec3(text.Size, text.Size, 1.0f));
                    m_renderer2D->DrawString(text.TextString, font, place, params, static_cast<int>(entity));
                });
            }
        }
    }

    // The Environment 2D's light (none in the scene, or its Lighting off: 2D is drawn as it is), the 2D lights and what blocks them.
    void Scene::SubmitLights2D()
    {
        const auto excluded = entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>;
        const Environment2DComponent* environment = nullptr;
        for (auto entity : m_Registry.view<Environment2DComponent>(excluded))
        {
            environment = &m_Registry.get<Environment2DComponent>(entity);
            break;
        }
        if (environment && environment->OverrideBackground)
            m_renderer->SetBackground2D(glm::max(glm::vec3(environment->BackgroundColor), glm::vec3(0.0f)));
        if (!environment || !environment->Lighting)
            return;
        m_renderer2D->SetAmbientLight(environment->AmbientColor * std::max(environment->AmbientEnergy, 0.0f));

        auto lights = m_Registry.view<WorldTransformComponent, Light2DComponent>(excluded);
        for (auto entity : lights)
        {
            auto [transform, light] = lights.get<WorldTransformComponent, Light2DComponent>(entity);
            if (!light.Enabled || light.Energy <= 0.0f)
                continue;
            const glm::mat4 world = m_renderer->ToRenderSpace(transform.WorldMatrix);
            const float scale = std::max(glm::length(glm::vec2(world[0])), glm::length(glm::vec2(world[1])));
            Light2DParams params;
            params.Type = light.Type;
            params.Position = glm::vec2(world[3]);
            params.Direction = glm::vec2(world[0]); // unrotated it shines to the right, as angles are counted from there
            if (light.Type == Light2DComponent::Kind::Directional)
                params.Direction = -glm::vec2(world[1]); // and a sun down
            params.Color = light.Color * (light.Blend == Light2DComponent::Mode::Subtract ? -light.Energy : light.Energy);
            params.Radius = light.Radius * scale;
            params.InnerRadius = light.InnerRadius * scale;
            params.Falloff = light.Falloff;
            params.SpotAngleDegrees = light.SpotAngleDegrees;
            params.LayerMask = light.LayerMask;
            params.CastShadows = light.CastShadows;
            params.ShadowStrength = light.ShadowStrength;
            params.ShadowSoftness = light.ShadowSoftness;
            m_renderer2D->AddLight(params);
        }

        if (!m_renderer2D->NeedsOccluders())
            return;
        auto occluders = m_Registry.view<WorldTransformComponent, LightOccluder2DComponent>(excluded);
        std::vector<glm::vec2> outline;
        std::vector<glm::vec4> segments;
        for (auto entity : occluders)
        {
            auto [transform, occluder] = occluders.get<WorldTransformComponent, LightOccluder2DComponent>(entity);
            segments.clear();
            const auto addOutline = [&](std::span<const glm::vec2> points, bool closed)
            {
                for (size_t i = 0; i + 1 < points.size(); ++i)
                    segments.emplace_back(points[i], points[i + 1]);
                if (closed && points.size() > 2)
                    segments.emplace_back(points.back(), points.front());
            };
            const auto addArc = [&](const glm::vec2& center, float radius, float from, float to)
            {
                constexpr int kSteps = 12;
                for (int i = 0; i <= kSteps; ++i)
                {
                    const float angle = glm::mix(from, to, static_cast<float>(i) / kSteps);
                    outline.push_back(center + glm::vec2(std::cos(angle), std::sin(angle)) * radius);
                }
            };
            if (occluder.Points.size() >= 2)
                addOutline(occluder.Points, occluder.Closed);
            else
            {
                // The shapes of its colliders.
                if (const auto* box = m_Registry.try_get<BoxCollider2DComponent>(entity))
                {
                    const glm::vec2 a = box->Offset - box->Size, b = box->Offset + box->Size; // Size: half of each side
                    addOutline(std::array{ a, glm::vec2(b.x, a.y), b, glm::vec2(a.x, b.y) }, true);
                }
                if (const auto* circle = m_Registry.try_get<CircleCollider2DComponent>(entity))
                {
                    outline.clear();
                    addArc(circle->Offset, circle->Radius, 0.0f, glm::pi<float>());
                    addArc(circle->Offset, circle->Radius, glm::pi<float>(), glm::two_pi<float>());
                    addOutline(outline, true);
                }
                if (const auto* capsule = m_Registry.try_get<CapsuleCollider2DComponent>(entity))
                {
                    const float reach = std::max(capsule->Height * 0.5f - capsule->Radius, 0.0f);
                    const float quarter = glm::half_pi<float>();
                    outline.clear();
                    if (capsule->Horizontal)
                    {
                        addArc(capsule->Offset + glm::vec2(reach, 0.0f), capsule->Radius, -quarter, quarter);
                        addArc(capsule->Offset - glm::vec2(reach, 0.0f), capsule->Radius, quarter, quarter * 3.0f);
                    }
                    else
                    {
                        addArc(capsule->Offset + glm::vec2(0.0f, reach), capsule->Radius, 0.0f, quarter * 2.0f);
                        addArc(capsule->Offset - glm::vec2(0.0f, reach), capsule->Radius, quarter * 2.0f, quarter * 4.0f);
                    }
                    addOutline(outline, true);
                }
                if (const auto* polygon = m_Registry.try_get<PolygonCollider2DComponent>(entity))
                    addOutline(polygon->Points, !polygon->Chain);
            }
            if (!segments.empty())
                m_renderer2D->AddOccluder(m_renderer->ToRenderSpace(transform.WorldMatrix), segments);
        }
    }

    // On workers with the other update systems (declared access: RegisterSystems).
    void Scene::UpdateSprites2D()
    {
        const bool running = m_TimelinesRunning; // Play or Simulate; while editing, the first frame of each Animated Sprite is shown
        const bool step = m_FrameInput.StepAnimation;
        const float deltaTime = step ? static_cast<float>(m_FrameInput.Timestep) : 0.0f;
        std::vector<AssetHandle>& missingAssets = m_MissingAssets.Local();

        // What an animation shows goes into the Sprite Renderer's runtime fields; its own picture (the scene file's) shows without one.
        for (auto entity : m_Registry.view<SpriteRendererComponent>(entt::exclude<AnimatedSpriteComponent>))
            m_Registry.get<SpriteRendererComponent>(entity).Animated = false;
        for (auto entity : m_Registry.view<AnimatedSpriteComponent>())
        {
            auto& animated = m_Registry.get<AnimatedSpriteComponent>(entity);
            animated.FiredEvents.clear();
            auto* sprite = m_Registry.try_get<SpriteRendererComponent>(entity);
            if (sprite)
                sprite->Animated = animated.Frames != 0;
            if (animated.Frames == 0 || m_Registry.all_of<InactiveInHierarchyComponent>(entity))
                continue;
            const auto* frames = AssetManager::FindLoadedAsset<SpriteFramesAsset>(animated.Frames);
            if (sprite)
                sprite->AnimatedTexture = 0;
            if (!frames)
            {
                missingAssets.push_back(animated.Frames);
                continue;
            }

            const SpriteAnimation* animation = nullptr;
            int32_t frameIndex = 0;
            if (running)
            {
                const bool begins = animated.AppliedAnimation != animated.Animation;
                if (step)
                    animation = AdvanceAnimatedSprite(animated, frames->Data, deltaTime);
                else
                    animation = frames->Data.Find(animated.Animation);
                frameIndex = animated.Frame;
                if (step && begins && !animation)
                    NOX_CORE_WARN("Animated Sprite of '{}': its Sprite Frames have no animation '{}' with frames", m_Registry.get<TagComponent>(entity).Tag,
                                  animated.Animation);
            }
            else
                animation = frames->Data.Find(animated.Animation);
            if (!sprite || !animation || animation->Frames.empty())
                continue;

            const SpriteFrame& frame = animation->Frames[std::clamp(frameIndex, 0, static_cast<int32_t>(animation->Frames.size()) - 1)];
            const AssetHandle textureHandle = frames->Data.GetFrameTexture(frame);
            if (textureHandle == 0)
                continue;
            if (const auto* texture = AssetManager::FindLoadedAsset<Texture2D>(textureHandle))
            {
                sprite->AnimatedTexture = textureHandle;
                sprite->AnimatedRegion = frames->Data.GetFrameRegion(frame, static_cast<int32_t>(texture->GetWidth()));
            }
            else
                missingAssets.push_back(textureHandle);
        }

        if (!step)
            return;
        for (auto entity : m_Registry.view<Particles2DComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            auto& particles = m_Registry.get<Particles2DComponent>(entity);
            const glm::dmat4& world = m_Registry.get<WorldTransformComponent>(entity).WorldMatrix;
            Emitter2D emitter;
            emitter.Origin = glm::dvec2(world[3]);
            emitter.Basis = glm::mat2(glm::vec2(world[0]), glm::vec2(world[1]));
            // While editing, a One Shot plays again and again, to be seen.
            if (!running && particles.OneShot && particles.Finished && particles.Particles.empty())
                particles.Started = false;
            uint32_t entropy = 0;
            if (!particles.Started && particles.Seed == 0)
            {
                const uint64_t id = static_cast<uint64_t>(m_Registry.get<IDComponent>(entity).ID);
                const uint64_t now = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
                entropy = static_cast<uint32_t>(id ^ (id >> 32) ^ now ^ (now >> 32));
            }
            AdvanceParticles2D(particles, emitter, deltaTime, entropy);
        }
    }

    void Scene::ApplyCamera2DZoom()
    {
        for (auto entity : m_Registry.view<CameraComponent>())
        {
            const auto* camera2D = m_Registry.try_get<Camera2DComponent>(entity);
            m_Registry.get<CameraComponent>(entity).Camera.SetZoom(camera2D && camera2D->Enabled ? camera2D->Zoom : 1.0f);
        }
    }

    void Scene::ShowWorldMatrix(entt::entity entity, const glm::dmat4& world)
    {
        m_Registry.get<WorldTransformComponent>(entity).WorldMatrix = world;
        if (m_Registry.all_of<MeshComponent>(entity))
            m_MovedEntities.Local().push_back(entity);
        if (const auto* relationship = m_Registry.try_get<RelationshipComponent>(entity))
        {
            for (UUID childID : relationship->Children)
            {
                const auto child = m_EntityMap.find(childID);
                if (child != m_EntityMap.end() && m_Registry.all_of<TransformComponent, WorldTransformComponent>(child->second))
                    ShowWorldMatrix(child->second, world * m_Registry.get<TransformComponent>(child->second).GetTransform());
            }
        }
    }

    namespace
    {
        // Half of what a camera shows, in world units (a perspective one: at the 2D plane).
        glm::dvec2 HalfView2D(const SceneCamera& camera, double cameraZ)
        {
            const double zoom = std::max(camera.GetZoom(), 1e-4f);
            const double halfHeight = camera.GetProjectionType() == SceneCamera::ProjectionType::Orthographic
                                          ? camera.GetOrthographicSize() * 0.5 / zoom
                                          : std::tan(camera.GetPerspectiveVerticalFOV() * 0.5) * std::abs(cameraZ) / zoom;
            return { halfHeight * camera.GetAspectRatio(), halfHeight };
        }
    }

    // Main thread, after scripts' OnLateUpdate: cameras follow, then parallax layers. True when a transform changed.
    bool Scene::UpdateCameras2D(float deltaTime)
    {
        ApplyCamera2DZoom();

        const auto cameras = m_Registry.view<Camera2DComponent, CameraComponent, TransformComponent, WorldTransformComponent>(entt::exclude<InactiveInHierarchyComponent>);
        bool moved = false;
        for (auto handle : cameras)
        {
            auto& camera = cameras.get<Camera2DComponent>(handle);
            if (!camera.Enabled)
            {
                camera.Initialized = false;
                continue;
            }
            Entity entity(handle, this);
            auto& transform = cameras.get<TransformComponent>(handle);
            Entity parent = entity.GetParent();
            const glm::dmat4 parentWorld = parent ? ComposeWorldMatrix(parent) : glm::dmat4(1.0);
            const glm::dvec2 halfView = HalfView2D(cameras.get<CameraComponent>(handle).Camera, (parentWorld * glm::dvec4(transform.Translation, 1.0)).z);
            const auto keepInside = [&](const glm::dvec2& center)
            {
                return camera.LimitEnabled ? Camera2DMath::KeepInside(center, halfView, glm::dvec2(glm::min(camera.LimitMin, camera.LimitMax)),
                                                                      glm::dvec2(glm::max(camera.LimitMin, camera.LimitMax))) : center;
            };

            // Without a target it is where its transform is; `Rest` is where the scene or a script put it, since the transform itself is
            // written below (limits, gliding behind a parent).
            const glm::dvec2 local(transform.Translation);
            if (!camera.Initialized || local != camera.Applied)
                camera.Rest = local;
            const Entity target = camera.Target != 0 ? GetEntityByUUID(camera.Target) : Entity{};
            const bool follows = target && target != entity && m_Registry.all_of<WorldTransformComponent>(target);
            const glm::dvec2 wanted = (follows ? glm::dvec2(m_Registry.get<WorldTransformComponent>(target).WorldMatrix[3])
                                               : glm::dvec2(parentWorld * glm::dvec4(camera.Rest, transform.Translation.z, 1.0))) + glm::dvec2(camera.Offset);
            if (!camera.Initialized || camera.SnapNext || !(follows || parent)) // (a camera on its own is moved by scripts: no lag behind them)
            {
                camera.Position = keepInside(wanted);
                camera.LastGoal = camera.Position;
            }
            else
            {
                // (the goal inside the limits: at a level's edge the camera does not have to come back from beyond it)
                const glm::dvec2 goal = keepInside(Camera2DMath::DragGoal(camera.Position, wanted, glm::dvec2(glm::clamp(camera.DragMargin, 0.0f, 1.0f)) * halfView));
                camera.Position = keepInside(camera.Smoothing && camera.SmoothingSpeed > 0.0f
                                                 ? Camera2DMath::Smooth(camera.Position, camera.LastGoal, goal, camera.SmoothingSpeed, deltaTime)
                                                 : goal);
                camera.LastGoal = goal;
            }
            camera.Initialized = true;
            camera.SnapNext = false;

            // The transform: where the camera is (without a target without the offset, which would add up).
            const glm::dvec2 place = follows ? camera.Position : camera.Position - glm::dvec2(camera.Offset);
            glm::dvec2 newLocal = place;
            if (parent)
            {
                const double worldZ = (parentWorld * glm::dvec4(transform.Translation, 1.0)).z;
                newLocal = glm::dvec2(glm::inverse(parentWorld) * glm::dvec4(place, worldZ, 1.0));
            }
            if (newLocal != local)
            {
                transform.Translation.x = newLocal.x;
                transform.Translation.y = newLocal.y;
                entity.MarkTransformDirty();
                moved = true;
            }
            camera.Applied = newLocal;
            if (follows)
                camera.Rest = newLocal; // the target gone: it stays
        }
        if (moved)
        {
            SceneGraph::UpdateWorldTransforms(m_Registry, m_EntityMap, m_CommandBuffers, m_MovedEntities);
            ApplySyncPoint();
        }

        // Shake, offset and pixel snap are only in what is shown, never in the transform: they would add up, and scripts would read them.
        for (auto handle : cameras)
        {
            auto& camera = cameras.get<Camera2DComponent>(handle);
            glm::dmat4 shown = ComposeWorldMatrix(Entity(handle, this));
            if (camera.Enabled)
            {
                glm::dvec2 center = camera.Position;
                if (camera.Trauma > 0.0f)
                {
                    const float strength = camera.Trauma * camera.Trauma * camera.ShakeAmplitude;
                    const float time = camera.ShakeTime * camera.ShakeFrequency;
                    center += glm::dvec2(Camera2DMath::ShakeNoise(time, 1), Camera2DMath::ShakeNoise(time, 2)) * static_cast<double>(strength);
                    // Real time: a heavy hit stops the world for a moment and still shakes.
                    camera.ShakeTime += m_Clock.UnscaledDeltaTime;
                    camera.Trauma = std::max(camera.Trauma - camera.ShakeDecay * m_Clock.UnscaledDeltaTime, 0.0f);
                }
                if (camera.PixelSnap)
                    center = Camera2DMath::SnapToTexels(center, HalfView2D(cameras.get<CameraComponent>(handle).Camera, shown[3].z), camera.PixelsPerUnit);
                shown[3].x = center.x;
                shown[3].y = center.y;
            }
            if (shown != cameras.get<WorldTransformComponent>(handle).WorldMatrix)
                ShowWorldMatrix(handle, shown);
        }

        Entity primary = GetPrimaryCameraEntity();
        if (!primary || !primary.HasComponent<WorldTransformComponent>())
            return UpdateParallax2D(deltaTime, nullptr, glm::vec2(0.0f));
        const glm::dvec3 position(primary.GetComponent<WorldTransformComponent>().WorldMatrix[3]);
        const glm::dvec2 center(position);
        return UpdateParallax2D(deltaTime, &center, glm::vec2(HalfView2D(primary.GetComponent<CameraComponent>().Camera, position.z) * 2.0));
    }

    bool Scene::UpdateParallax2D(float deltaTime, const glm::dvec2* cameraPosition, const glm::vec2& viewSize)
    {
        const auto layers = m_Registry.view<Parallax2DComponent, TransformComponent>(entt::exclude<InactiveInHierarchyComponent>);
        bool moved = false;
        ++m_Repeat2DUpdate;
        std::vector<entt::entity> open;
        for (auto handle : layers)
        {
            auto& layer = layers.get<Parallax2DComponent>(handle);
            const glm::dvec2 repeat = glm::max(glm::dvec2(layer.RepeatSize), glm::dvec2(0.0));
            if (cameraPosition)
            {
                Entity entity(handle, this);
                auto& transform = layers.get<TransformComponent>(handle);
                const glm::dvec2 local(transform.Translation);
                if (!layer.Initialized)
                {
                    layer.Origin = local;
                    layer.AutoOffset = glm::dvec2(0.0);
                }
                else if (local != layer.Applied) // a script moved it
                    layer.Origin += local - layer.Applied;
                layer.Initialized = true;
                layer.AutoOffset += glm::dvec2(layer.AutoScroll) * static_cast<double>(deltaTime);
                for (int axis = 0; axis < 2; ++axis)
                    if (repeat[axis] > 0.0)
                        layer.AutoOffset[axis] = std::fmod(layer.AutoOffset[axis], repeat[axis]); // (exact also after hours)

                Entity parent = entity.GetParent();
                const glm::dmat4 parentWorld = parent ? ComposeWorldMatrix(parent) : glm::dmat4(1.0);
                const glm::dvec4 placed = parentWorld * glm::dvec4(layer.Origin, transform.Translation.z, 1.0);
                const glm::dvec2 position = Camera2DMath::ParallaxPosition(glm::dvec2(placed), *cameraPosition, glm::dvec2(layer.ScrollScale),
                                                                           layer.AutoOffset + glm::dvec2(layer.ScrollOffset), repeat);
                const glm::dvec2 newLocal = parent ? glm::dvec2(glm::inverse(parentWorld) * glm::dvec4(position, placed.z, 1.0)) : position;
                if (newLocal != local)
                {
                    transform.Translation.x = newLocal.x;
                    transform.Translation.y = newLocal.y;
                    entity.MarkTransformDirty();
                    moved = true;
                }
                layer.Applied = newLocal;
            }

            const glm::ivec2 copies(Camera2DMath::RepeatCopies(viewSize.x * 0.5, repeat.x), Camera2DMath::RepeatCopies(viewSize.y * 0.5, repeat.y));
            if (copies == glm::ivec2(0))
                continue;
            open.assign(1, handle);
            while (!open.empty())
            {
                const entt::entity entity = open.back();
                open.pop_back();
                if (m_Registry.any_of<SpriteRendererComponent, CircleRendererComponent, TextComponent, LineRenderer2DComponent, TilemapComponent, Particles2DComponent>(entity))
                {
                    auto& tag = m_Registry.get_or_emplace<Repeat2DComponent>(entity);
                    tag.Step = repeat;
                    tag.First = -copies;
                    tag.Last = copies;
                    tag.Seen = m_Repeat2DUpdate;
                }
                if (const auto* relationship = m_Registry.try_get<RelationshipComponent>(entity))
                    for (UUID childID : relationship->Children)
                        if (const auto child = m_EntityMap.find(childID); child != m_EntityMap.end() && m_Registry.valid(child->second))
                            open.push_back(child->second);
            }
        }
        for (auto entity : m_Registry.view<Repeat2DComponent>())
            if (m_Registry.get<Repeat2DComponent>(entity).Seen != m_Repeat2DUpdate)
                open.push_back(entity);
        m_Registry.remove<Repeat2DComponent>(open.begin(), open.end());
        return moved;
    }

    void Scene::Update2DView()
    {
        ApplyCamera2DZoom();
        glm::vec2 viewSize(0.0f);
        if (Entity primary = GetPrimaryCameraEntity(); primary && primary.HasComponent<TransformComponent>())
            viewSize = glm::vec2(HalfView2D(primary.GetComponent<CameraComponent>().Camera, primary.GetComponent<TransformComponent>().Translation.z) * 2.0);
        UpdateParallax2D(0.0f, nullptr, viewSize);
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
            sprite->FrameEntered = false;
            sprite->AppliedAnimation.clear();
            sprite->FiredEvents.clear();
        }
        if (auto* camera = registry.try_get<Camera2DComponent>(entity))
        {
            camera->Initialized = false;
            camera->SnapNext = false;
            camera->Trauma = 0.0f;
            camera->ShakeTime = 0.0f;
        }
        if (auto* parallax = registry.try_get<Parallax2DComponent>(entity))
            parallax->Initialized = false;
        if (auto* particles = registry.try_get<Particles2DComponent>(entity))
        {
            particles->Particles.clear();
            particles->EmitTime = 0.0f;
            particles->Emitted = 0;
            particles->Started = false;
            particles->Finished = false;
            particles->WasEmitting = false;
            particles->Burst = 0;
        }
    }
}
