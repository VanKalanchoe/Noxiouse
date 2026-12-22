#include "ScriptBindings.h"

#include <Coral/Assembly.hpp>
#include <Coral/String.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Renderer/Texture2D.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Scene/WorldTransforms.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"

namespace Nox::ScriptBindings
{
    namespace
    {
        // InternalCalls2D.Property2D, the same names and numbers.
        enum class Property2D : int32_t
        {
            SpriteColor = 0, SpriteFlip, SpriteFrame, SpritePivot, SpriteDrawSize, SpritePixelsPerUnit, SpriteOrder, SpriteFlashColor, SpriteRegion,
            SpriteFrames, SpriteTiling, SpriteDrawMode, SpriteFilter, SpriteBlend, SpriteUnlit, SpriteYSort, SpriteTextureSize,

            AnimatedPlaying = 100, AnimatedFrame, AnimatedSpeed, AnimatedFrameCount,

            CameraOffset = 200, CameraZoom, CameraSmoothing, CameraLimitMin, CameraLimitMax, CameraLimitEnabled, CameraTrauma, CameraEnabled,
            CameraDragMargin, CameraPixelSnap, CameraShakeSettings, CameraPosition, CameraViewSize,

            ParallaxScrollScale = 300, ParallaxAutoScroll, ParallaxRepeatSize, ParallaxScrollOffset,

            LightColor = 400, LightEnergy, LightRadius, LightEnabled, LightInnerRadius, LightFalloff, LightType, LightBlend, LightSpotAngle, LightShadows,

            EnvironmentAmbient = 500, EnvironmentAmbientEnergy, EnvironmentBackground, EnvironmentLighting, EnvironmentOverrideBackground, EnvironmentGravity,

            LineColor = 600, LineEndColor, LineWidth, LineEndWidth, LineClosed, LineOrder, LineBlend,

            ParticlesEmitting = 700, ParticlesAmount, ParticlesOneShot, ParticlesLifetime, ParticlesExplosiveness, ParticlesSpeedScale, ParticlesLocalSpace,
            ParticlesShape, ParticlesDirection, ParticlesSpeed, ParticlesGravity, ParticlesDamping, ParticlesSize, ParticlesStartColor, ParticlesEndColor,
            ParticlesOrder, ParticlesAlive, ParticlesFinished, ParticlesAngle, ParticlesSpin, ParticlesFrames, ParticlesBlend, ParticlesSeed, ParticlesUnlit,

            TextColor = 800, TextOutlineColor, TextOutlineThickness, TextAlign, TextSize, TextWrapWidth, TextOrder, TextKerning, TextLineSpacing, TextBackgroundColor,

            CircleColor = 900, CircleThickness, CircleFade, CircleOrder,

            OrthographicSize = 1000, CameraPrimary
        };

        // InternalCalls2D.Text2D
        enum class Text2D : int32_t { SpriteTexture = 0, AnimatedFrames, AnimatedAnimation, ParticlesTexture, LineTexture, TextString, TextFont };

        Entity Find(uint64_t entityID, const char* call)
        {
            if (!GetScene() || !OnMainThread(call))
                return {};
            return GetScene()->GetEntityByUUID(UUID(entityID));
        }

        template<typename T>
        T* Get(Entity entity)
        {
            return entity.HasComponent<T>() ? &entity.GetComponent<T>() : nullptr;
        }

        // Reads a field into the four floats or writes it from them: one list for both directions, so they cannot disagree.
        struct Values
        {
            float* V;
            bool Write;

            void operator()(float& field, int at = 0) const { if (Write) field = V[at]; else V[at] = field; }
            void operator()(int32_t& field, int at = 0) const
            {
                if (Write) field = static_cast<int32_t>(std::lround(V[at])); else V[at] = static_cast<float>(field);
            }
            void operator()(bool& field, int at = 0) const { if (Write) field = V[at] != 0.0f; else V[at] = field ? 1.0f : 0.0f; }
            void operator()(glm::vec2& field, int at = 0) const { (*this)(field.x, at); (*this)(field.y, at + 1); }
            void operator()(glm::vec3& field) const { (*this)(field.x, 0); (*this)(field.y, 1); (*this)(field.z, 2); if (!Write) V[3] = 1.0f; }
            void operator()(glm::vec4& field) const { for (int i = 0; i < 4; ++i) (*this)(field[i], i); }
            // A choice; a number outside of it (a cast in the script) is not taken.
            template<typename E>
            void Choice(E& field, E last, int at = 0) const
            {
                if (!Write)
                    V[at] = static_cast<float>(field);
                else if (const int value = static_cast<int>(std::lround(V[at])); value >= 0 && value <= static_cast<int>(last))
                    field = static_cast<E>(value);
            }
            void Order(int32_t& layer, int32_t& order) const
            {
                (*this)(layer, 0);
                (*this)(order, 1);
                layer = std::clamp(layer, -16, 15);
            }
            // Read only: written from C# it does nothing.
            void Show(const glm::vec2& value) const { if (!Write) { V[0] = value.x; V[1] = value.y; } }
            void Show(float value) const { if (!Write) V[0] = value; }
        };

        void StartParticlesAgain(Particles2DComponent& particles, bool clear)
        {
            if (clear)
            {
                particles.Particles.clear();
                particles.Started = false;
                particles.Burst = 0;
            }
            particles.Emitting = true;
            particles.Finished = false;
            particles.WasEmitting = false; // (the edge starts a cycle)
        }

        bool Access(Entity entity, Property2D property, const Values& value)
        {
            using P = Property2D;
            switch (static_cast<int32_t>(property) / 100)
            {
            case 0:
                if (auto* sprite = Get<SpriteRendererComponent>(entity))
                {
                    switch (property)
                    {
                    case P::SpriteColor: value(sprite->Color); break;
                    case P::SpriteFlip: value(sprite->FlipH, 0); value(sprite->FlipV, 1); break;
                    case P::SpriteFrame: value(sprite->Frame); break;
                    case P::SpritePivot: value(sprite->Pivot); break;
                    case P::SpriteDrawSize: value(sprite->DrawSize); break;
                    case P::SpritePixelsPerUnit: value(sprite->PixelsPerUnit); break;
                    case P::SpriteOrder: value.Order(sprite->SortingLayer, sprite->OrderInLayer); break;
                    case P::SpriteFlashColor: value(sprite->FlashColor); break;
                    case P::SpriteRegion:
                        value(sprite->RegionRect);
                        if (value.Write)
                            sprite->RegionEnabled = sprite->RegionRect.z > 0.0f && sprite->RegionRect.w > 0.0f;
                        break;
                    case P::SpriteFrames:
                        value(sprite->HFrames, 0);
                        value(sprite->VFrames, 1);
                        sprite->HFrames = std::max(sprite->HFrames, 1);
                        sprite->VFrames = std::max(sprite->VFrames, 1);
                        break;
                    case P::SpriteTiling: value(sprite->TilingFactor); break;
                    case P::SpriteDrawMode: value.Choice(sprite->DrawMode, SpriteDrawMode::Tiled); break;
                    case P::SpriteFilter: value.Choice(sprite->Filter, SpriteFilter::Linear); break;
                    case P::SpriteBlend: value.Choice(sprite->Blend, SpriteBlend::Multiply); break;
                    case P::SpriteUnlit: value(sprite->Unlit); break;
                    case P::SpriteYSort: value(sprite->YSort, 0); value(sprite->YSortOffset, 1); break;
                    case P::SpriteTextureSize:
                        if (const auto* texture = AssetManager::FindLoadedAsset<Texture2D>(sprite->Animated ? sprite->AnimatedTexture : sprite->Texture))
                            value.Show(glm::vec2(texture->GetWidth(), texture->GetHeight()));
                        break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 1:
                if (auto* animated = Get<AnimatedSpriteComponent>(entity))
                {
                    const auto* frames = AssetManager::FindLoadedAsset<SpriteFramesAsset>(animated->Frames);
                    const SpriteAnimation* animation = frames ? frames->Data.Find(animated->Animation) : nullptr;
                    const int32_t frameCount = animation ? static_cast<int32_t>(animation->Frames.size()) : 0;
                    switch (property)
                    {
                    case P::AnimatedPlaying: value.Show(animated->Playing ? 1.0f : 0.0f); break;
                    case P::AnimatedFrame:
                        value(animated->Frame);
                        if (value.Write)
                        {
                            animated->Frame = std::max(frameCount > 0 ? std::min(animated->Frame, frameCount - 1) : animated->Frame, 0);
                            animated->FrameTime = 0.0f;
                            animated->FrameEntered = animated->Playing;
                        }
                        break;
                    case P::AnimatedSpeed: value(animated->SpeedScale); break;
                    case P::AnimatedFrameCount: value.Show(static_cast<float>(frameCount)); break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 2:
                if (auto* camera = Get<Camera2DComponent>(entity))
                {
                    switch (property)
                    {
                    case P::CameraOffset: value(camera->Offset); break;
                    case P::CameraZoom:
                        value(camera->Zoom);
                        camera->Zoom = std::max(camera->Zoom, 0.0001f);
                        break;
                    case P::CameraSmoothing: value(camera->Smoothing, 0); value(camera->SmoothingSpeed, 1); break;
                    case P::CameraLimitMin: value(camera->LimitMin); break;
                    case P::CameraLimitMax: value(camera->LimitMax); break;
                    case P::CameraLimitEnabled: value(camera->LimitEnabled); break;
                    case P::CameraTrauma: value(camera->Trauma); camera->Trauma = std::clamp(camera->Trauma, 0.0f, 1.0f); break;
                    case P::CameraEnabled: value(camera->Enabled); break;
                    case P::CameraDragMargin: value(camera->DragMargin); break;
                    case P::CameraPixelSnap: value(camera->PixelSnap, 0); value(camera->PixelsPerUnit, 1); break;
                    case P::CameraShakeSettings:
                        value(camera->ShakeAmplitude, 0);
                        value(camera->ShakeFrequency, 1);
                        value(camera->ShakeDecay, 2);
                        break;
                    case P::CameraPosition:
                        value.Show(camera->Initialized ? glm::vec2(camera->Position) : glm::vec2(ComposeWorldMatrix(entity)[3]));
                        break;
                    case P::CameraViewSize:
                        if (const auto* view = Get<CameraComponent>(entity))
                        {
                            const float height = view->Camera.GetOrthographicSize() / std::max(camera->Enabled ? camera->Zoom : 1.0f, 0.0001f);
                            value.Show(glm::vec2(height * view->Camera.GetAspectRatio(), height));
                        }
                        break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 3:
                if (auto* parallax = Get<Parallax2DComponent>(entity))
                {
                    switch (property)
                    {
                    case P::ParallaxScrollScale: value(parallax->ScrollScale); break;
                    case P::ParallaxAutoScroll: value(parallax->AutoScroll); break;
                    case P::ParallaxRepeatSize: value(parallax->RepeatSize); break;
                    case P::ParallaxScrollOffset: value(parallax->ScrollOffset); break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 4:
                if (auto* light = Get<Light2DComponent>(entity))
                {
                    switch (property)
                    {
                    case P::LightColor: value(light->Color); break;
                    case P::LightEnergy: value(light->Energy); break;
                    case P::LightRadius: value(light->Radius); break;
                    case P::LightEnabled: value(light->Enabled); break;
                    case P::LightInnerRadius: value(light->InnerRadius); break;
                    case P::LightFalloff: value(light->Falloff); break;
                    case P::LightType: value.Choice(light->Type, Light2DComponent::Kind::Directional); break;
                    case P::LightBlend: value.Choice(light->Blend, Light2DComponent::Mode::Subtract); break;
                    case P::LightSpotAngle: value(light->SpotAngleDegrees); break;
                    case P::LightShadows: value(light->CastShadows, 0); value(light->ShadowStrength, 1); break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 5:
                if (auto* environment = Get<Environment2DComponent>(entity))
                {
                    switch (property)
                    {
                    case P::EnvironmentAmbient: value(environment->AmbientColor); break;
                    case P::EnvironmentAmbientEnergy: value(environment->AmbientEnergy); break;
                    case P::EnvironmentBackground: value(environment->BackgroundColor); break;
                    case P::EnvironmentLighting: value(environment->Lighting); break;
                    case P::EnvironmentOverrideBackground: value(environment->OverrideBackground); break;
                    case P::EnvironmentGravity: value.Show(environment->Gravity); break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 6:
                if (auto* line = Get<LineRenderer2DComponent>(entity))
                {
                    switch (property)
                    {
                    case P::LineColor: value(line->Color); break;
                    case P::LineEndColor: value(line->EndColor); break;
                    case P::LineWidth: value(line->Width); break;
                    case P::LineEndWidth: value(line->EndWidth); break;
                    case P::LineClosed: value(line->Closed); break;
                    case P::LineOrder: value.Order(line->SortingLayer, line->OrderInLayer); break;
                    case P::LineBlend: value.Choice(line->Blend, SpriteBlend::Multiply); break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 7:
                if (auto* particles = Get<Particles2DComponent>(entity))
                {
                    const bool emitting = particles->Emitting && !(particles->OneShot && particles->Finished);
                    switch (property)
                    {
                    case P::ParticlesEmitting:
                        if (!value.Write)
                            value.Show(emitting ? 1.0f : 0.0f);
                        else if (value.V[0] == 0.0f)
                            particles->Emitting = false;
                        else if (!emitting)
                            StartParticlesAgain(*particles, false);
                        break;
                    case P::ParticlesAmount: value(particles->Amount); particles->Amount = std::max(particles->Amount, 1); break;
                    case P::ParticlesOneShot: value(particles->OneShot); break;
                    case P::ParticlesLifetime: value(particles->Lifetime, 0); value(particles->LifetimeRandomness, 1); break;
                    case P::ParticlesExplosiveness: value(particles->Explosiveness); break;
                    case P::ParticlesSpeedScale: value(particles->SpeedScale); break;
                    case P::ParticlesLocalSpace: value(particles->LocalSpace); break;
                    case P::ParticlesShape:
                        value.Choice(particles->EmissionShape, Particles2DComponent::Shape::Box, 0);
                        value(particles->EmissionExtents, 1);
                        break;
                    case P::ParticlesDirection: value(particles->DirectionDegrees, 0); value(particles->SpreadDegrees, 1); break;
                    case P::ParticlesSpeed: value(particles->InitialSpeed); break;
                    case P::ParticlesGravity: value(particles->Gravity); break;
                    case P::ParticlesDamping: value(particles->Damping); break;
                    case P::ParticlesSize: value(particles->StartSize, 0); value(particles->EndSizeScale, 2); break;
                    case P::ParticlesStartColor: value(particles->StartColor); break;
                    case P::ParticlesEndColor: value(particles->EndColor); break;
                    case P::ParticlesOrder: value.Order(particles->SortingLayer, particles->OrderInLayer); break;
                    case P::ParticlesAlive: value.Show(static_cast<float>(particles->Particles.size())); break;
                    case P::ParticlesFinished: value.Show(particles->Particles.empty() && particles->Burst == 0 && !emitting ? 1.0f : 0.0f); break;
                    case P::ParticlesAngle: value(particles->AngleDegrees); break;
                    case P::ParticlesSpin: value(particles->AngularSpeed); break;
                    case P::ParticlesFrames:
                        value(particles->HFrames, 0);
                        value(particles->VFrames, 1);
                        value(particles->AnimateFrames, 2);
                        particles->HFrames = std::max(particles->HFrames, 1);
                        particles->VFrames = std::max(particles->VFrames, 1);
                        break;
                    case P::ParticlesBlend: value.Choice(particles->Blend, SpriteBlend::Multiply); break;
                    case P::ParticlesSeed:
                        if (value.Write)
                            particles->Seed = static_cast<uint32_t>(std::max(value.V[0], 0.0f));
                        else
                            value.Show(static_cast<float>(particles->Seed));
                        break;
                    case P::ParticlesUnlit: value(particles->Unlit); break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 8:
                if (auto* text = Get<TextComponent>(entity))
                {
                    switch (property)
                    {
                    case P::TextColor: value(text->Color); break;
                    case P::TextOutlineColor: value(text->OutlineColor); break;
                    case P::TextOutlineThickness: value(text->OutlineThickness); break;
                    case P::TextAlign:
                        value.Choice(text->HorizontalAlign, TextComponent::HAlign::Right, 0);
                        value.Choice(text->VerticalAlign, TextComponent::VAlign::Bottom, 1);
                        break;
                    case P::TextSize: value(text->Size); break;
                    case P::TextWrapWidth: value(text->WrapWidth); break;
                    case P::TextOrder: value.Order(text->SortingLayer, text->OrderInLayer); break;
                    case P::TextKerning: value(text->Kerning); break;
                    case P::TextLineSpacing: value(text->LineSpacing); break;
                    case P::TextBackgroundColor: value(text->BackgroundColor); break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 9:
                if (auto* circle = Get<CircleRendererComponent>(entity))
                {
                    switch (property)
                    {
                    case P::CircleColor: value(circle->Color); break;
                    case P::CircleThickness: value(circle->Thickness); break;
                    case P::CircleFade: value(circle->Fade); break;
                    case P::CircleOrder: value.Order(circle->SortingLayer, circle->OrderInLayer); break;
                    default: return false;
                    }
                    return true;
                }
                return false;

            case 10:
                if (auto* camera = Get<CameraComponent>(entity))
                {
                    if (property == P::OrthographicSize)
                    {
                        const bool orthographic = camera->Camera.GetProjectionType() == SceneCamera::ProjectionType::Orthographic;
                        if (!value.Write)
                            value.Show(orthographic ? camera->Camera.GetOrthographicSize() : 0.0f);
                        else if (value.V[0] > 0.0f)
                        {
                            if (!orthographic)
                                camera->Camera.SetProjectionType(SceneCamera::ProjectionType::Orthographic);
                            camera->Camera.SetOrthographicSize(value.V[0]);
                        }
                        return true;
                    }
                    if (property == P::CameraPrimary)
                    {
                        if (value.Write && value.V[0] != 0.0f)
                            for (auto other : GetScene()->GetAllEntitiesWith<CameraComponent>())
                                Entity(other, GetScene()).GetComponent<CameraComponent>().Primary = false;
                        value(camera->Primary);
                        return true;
                    }
                }
                return false;

            default: return false;
            }
        }

        Coral::Bool32 GetValue(uint64_t entityID, int32_t property, float* values)
        {
            Entity entity = Find(entityID, "a 2D component");
            return entity && Access(entity, static_cast<Property2D>(property), { values, false });
        }

        Coral::Bool32 SetValue(uint64_t entityID, int32_t property, float* values)
        {
            Entity entity = Find(entityID, "a 2D component");
            if (!entity)
                return false;
            for (int i = 0; i < 4; ++i)
            {
                if (!std::isfinite(values[i])) // (0 / 0 in a script would spread through the simulation and never go away)
                {
                    NOX_CORE_ERROR("[C#] '{}': a 2D component was given a value that is not a number; it keeps what it had", entity.GetName());
                    return false;
                }
            }
            return Access(entity, static_cast<Property2D>(property), { values, true });
        }

        // The asset field of an entity's component, its type and the C# call for the log.
        AssetHandle* AssetField(Entity entity, Text2D what, AssetType& type, const char*& call)
        {
            type = AssetType::Texture2D;
            switch (what)
            {
            case Text2D::SpriteTexture:
                call = "SpriteRendererComponent.SetTexture";
                if (auto* sprite = Get<SpriteRendererComponent>(entity)) return &sprite->Texture;
                break;
            case Text2D::ParticlesTexture:
                call = "Particles2DComponent.SetTexture";
                if (auto* particles = Get<Particles2DComponent>(entity)) return &particles->Texture;
                break;
            case Text2D::LineTexture:
                call = "LineRenderer2DComponent.SetTexture";
                if (auto* line = Get<LineRenderer2DComponent>(entity)) return &line->Texture;
                break;
            case Text2D::AnimatedFrames:
                type = AssetType::SpriteFrames;
                call = "AnimatedSpriteComponent.SetFrames";
                if (auto* animated = Get<AnimatedSpriteComponent>(entity)) return &animated->Frames;
                break;
            case Text2D::TextFont:
                type = AssetType::Font;
                call = "TextComponent.SetFont";
                if (auto* text = Get<TextComponent>(entity)) return &text->Font;
                break;
            default: break;
            }
            return nullptr;
        }

        Coral::Bool32 SetText(uint64_t entityID, int32_t what, Coral::String nativeText)
        {
            const std::string text(nativeText);
            Entity entity = Find(entityID, "a 2D component");
            if (!entity)
                return false;
            if (static_cast<Text2D>(what) == Text2D::TextString)
            {
                auto* component = Get<TextComponent>(entity);
                if (component)
                    component->TextString = text;
                return component != nullptr;
            }
            AssetType type;
            const char* call = "";
            AssetHandle* field = AssetField(entity, static_cast<Text2D>(what), type, call);
            if (!field)
                return false;
            const AssetHandle asset = FindAssetByPath(text, type, call);
            if (asset == 0 && !text.empty())
                return false;
            *field = asset;
            if (asset != 0)
                AssetManager::RequestAsset(asset);
            return true;
        }

        int32_t GetText(uint64_t entityID, int32_t what, char* buffer, int32_t capacity)
        {
            Entity entity = Find(entityID, "a 2D component");
            if (!entity)
                return 0;
            std::string text;
            if (static_cast<Text2D>(what) == Text2D::TextString)
            {
                if (const auto* component = Get<TextComponent>(entity))
                    text = component->TextString;
            }
            else if (static_cast<Text2D>(what) == Text2D::AnimatedAnimation)
            {
                if (const auto* animated = Get<AnimatedSpriteComponent>(entity))
                    text = animated->Animation;
            }
            else
            {
                AssetType type;
                const char* call = "";
                const AssetHandle* field = AssetField(entity, static_cast<Text2D>(what), type, call);
                if (field && *field != 0)
                    text = AssetManager::GetMetadata(*field).FilePath.generic_string();
            }
            if (buffer && capacity > 0)
                std::memcpy(buffer, text.data(), std::min(text.size(), static_cast<size_t>(capacity)));
            return static_cast<int32_t>(text.size());
        }

        Coral::Bool32 AnimatedPlay(uint64_t entityID, Coral::String nativeName, Coral::Bool32 restart)
        {
            const std::string name(nativeName);
            Entity entity = Find(entityID, "AnimatedSpriteComponent.Play");
            auto* animated = entity ? Get<AnimatedSpriteComponent>(entity) : nullptr;
            if (!animated)
                return false;
            if (animated->Playing && animated->Animation == name && !restart)
                return true;
            animated->Animation = name;
            animated->AppliedAnimation.clear(); // from its start (Scene::UpdateSprites2D, which also knows whether the name exists)
            animated->Frame = 0;
            animated->FrameTime = 0.0f;
            animated->Playing = animated->Started = true;
            animated->Finished = false;
            return true;
        }

        void AnimatedStop(uint64_t entityID)
        {
            Entity entity = Find(entityID, "AnimatedSpriteComponent.Stop");
            if (auto* animated = entity ? Get<AnimatedSpriteComponent>(entity) : nullptr)
            {
                animated->Playing = false;
                animated->Started = true; // (Play On Start does not undo it)
            }
        }

        Coral::Bool32 AnimatedHasAnimation(uint64_t entityID, Coral::String name)
        {
            Entity entity = Find(entityID, "AnimatedSpriteComponent.HasAnimation");
            const auto* animated = entity ? Get<AnimatedSpriteComponent>(entity) : nullptr;
            const auto* frames = animated ? AssetManager::FindLoadedAsset<SpriteFramesAsset>(animated->Frames) : nullptr;
            return frames && frames->Data.Find(std::string(name)) != nullptr;
        }

        std::vector<glm::vec2>* Points(Entity entity, int32_t what)
        {
            if (!entity)
                return nullptr;
            if (what == 0)
            {
                auto* line = Get<LineRenderer2DComponent>(entity);
                return line ? &line->Points : nullptr;
            }
            auto* occluder = Get<LightOccluder2DComponent>(entity);
            return occluder ? &occluder->Points : nullptr;
        }

        Coral::Bool32 SetPoints(uint64_t entityID, int32_t what, const glm::vec2* points, int32_t count)
        {
            std::vector<glm::vec2>* target = Points(Find(entityID, "SetPoints"), what);
            if (target)
                target->assign(points, points + std::max(count, 0));
            return target != nullptr;
        }

        int32_t GetPoints(uint64_t entityID, int32_t what, glm::vec2* points, int32_t capacity)
        {
            const std::vector<glm::vec2>* source = Points(Find(entityID, "GetPoints"), what);
            if (!source)
                return 0;
            if (points)
                std::copy_n(source->begin(), std::min(static_cast<size_t>(std::max(capacity, 0)), source->size()), points);
            return static_cast<int32_t>(source->size());
        }

        void ParticlesRestart(uint64_t entityID, Coral::Bool32 clear)
        {
            Entity entity = Find(entityID, "Particles2DComponent.Restart");
            if (auto* particles = entity ? Get<Particles2DComponent>(entity) : nullptr)
                StartParticlesAgain(*particles, clear);
        }

        void ParticlesEmit(uint64_t entityID, int32_t count)
        {
            Entity entity = Find(entityID, "Particles2DComponent.Emit");
            if (auto* particles = entity ? Get<Particles2DComponent>(entity) : nullptr)
                particles->Burst += std::clamp(count, 0, 10000);
        }

        uint64_t CameraGetTarget(uint64_t entityID)
        {
            Entity entity = Find(entityID, "Camera2DComponent.Target");
            const auto* camera = entity ? Get<Camera2DComponent>(entity) : nullptr;
            return camera ? static_cast<uint64_t>(camera->Target) : 0;
        }

        void CameraSetTarget(uint64_t entityID, uint64_t target)
        {
            Entity entity = Find(entityID, "Camera2DComponent.Target");
            if (auto* camera = entity ? Get<Camera2DComponent>(entity) : nullptr)
                camera->Target = UUID(target);
        }

        void CameraSnap(uint64_t entityID)
        {
            Entity entity = Find(entityID, "Camera2DComponent.Snap");
            if (auto* camera = entity ? Get<Camera2DComponent>(entity) : nullptr)
                camera->SnapNext = true;
        }

        Coral::Bool32 CameraWorldToScreen(double x, double y, double z, glm::vec2* outScreen)
        {
            *outScreen = glm::vec2(0.0f);
            Scene* scene = GetScene();
            if (!scene || !OnMainThread("Camera.WorldToScreen"))
                return false;
            Entity entity = scene->GetPrimaryCameraEntity();
            const glm::vec2 size(scene->GetViewportSize());
            if (!entity || size.x <= 0.0f || size.y <= 0.0f)
                return false;
            // (the view space looks along +Z: Renderer::BeginScene)
            const glm::dmat4 view = glm::scale(glm::dmat4(1.0), glm::dvec3(1.0, 1.0, -1.0)) * glm::inverse(CurrentWorldMatrix(entity));
            const glm::dvec4 clip = glm::dmat4(entity.GetComponent<CameraComponent>().Camera.GetProjection()) * view * glm::dvec4(x, y, z, 1.0);
            if (clip.w <= 1e-9)
                return false;
            *outScreen = glm::vec2((clip.x / clip.w * 0.5 + 0.5) * size.x, (0.5 - clip.y / clip.w * 0.5) * size.y);
            return true;
        }
    }

    void RegisterSprites2D(Coral::ManagedAssembly& assembly)
    {
        const auto add = [&](const char* name, auto* function)
        {
            assembly.AddInternalCall("Nox.InternalCalls2D", name, reinterpret_cast<void*>(function));
        };
        add("Component_GetValue", &GetValue);
        add("Component_SetValue", &SetValue);
        add("Component_SetText", &SetText);
        add("Component_GetText", &GetText);
        add("Component_SetPoints", &SetPoints);
        add("Component_GetPoints", &GetPoints);
        add("AnimatedSprite_Play", &AnimatedPlay);
        add("AnimatedSprite_Stop", &AnimatedStop);
        add("AnimatedSprite_HasAnimation", &AnimatedHasAnimation);
        add("Particles_Restart", &ParticlesRestart);
        add("Particles_Emit", &ParticlesEmit);
        add("Camera2D_GetTarget", &CameraGetTarget);
        add("Camera2D_SetTarget", &CameraSetTarget);
        add("Camera2D_Snap", &CameraSnap);
        add("Camera_WorldToScreen", &CameraWorldToScreen);
    }
}
