#pragma once
// The 2D components (docs/plans/2D_Systems_Plan_2026-12.md). Included by Components.h, which declares SpriteRendererComponent and the
// 2D bodies and box / circle colliders. Conventions: the 2D plane is XY with +Y up, an orthographic camera looks down -Z, angles are
// around Z; sizes and positions are world units (a sprite's pixels become world units by its PixelsPerUnit).

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Core/UUID.h"
#include "NoxCore/Core/WorldUnits.h"

#include "box2d/box2d.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Nox
{
    class TilemapData; // Tilemap/TilemapData.h

    // How a texture is read: the project's setting (Project > Rendering), hard pixels, or smoothed.
    enum class SpriteFilter : uint8_t { ProjectDefault = 0, Nearest, Linear };
    // Simple: the picture once. Sliced: corners keep their size, edges and centre stretch (nine-slice). Tiled: repeated over DrawSize.
    enum class SpriteDrawMode : uint8_t { Simple = 0, Sliced, Tiled };
    enum class SpriteBlend : uint8_t { Alpha = 0, Additive, Multiply };

    // Plays a Sprite Frames asset's animations on the Sprite Renderer of the same entity (Godot's AnimatedSprite2D).
    struct AnimatedSpriteComponent
    {
        AssetHandle Frames = 0;             // AssetType::SpriteFrames
        std::string Animation = "default";  // the one shown / played
        bool PlayOnStart = true;
        float SpeedScale = 1.0f;            // negative plays backwards

        // Runtime
        bool Playing = false;
        bool Started = false;
        bool Finished = false;
        int32_t Frame = 0;
        float FrameTime = 0.0f; // into the frame, in frames (SpriteFrame::Duration's unit)
        int32_t Direction = 1;  // ping-pong
        bool FrameEntered = false; // the frame came up and its event was not sent yet
        std::string AppliedAnimation; // the one Frame belongs to: another name in Animation starts that one
        std::vector<std::string> FiredEvents; // this frame's: frame events and "finished:<animation>"
    };

    // Moves the Camera of the same entity (Godot's Camera2D): follows a target after scripts and physics.
    struct Camera2DComponent
    {
        bool Enabled = true;
        UUID Target = 0;                    // 0: stays where its transform is
        glm::vec2 Offset{ 0.0f };           // world units, added to the target
        float Zoom = 1.0f;                  // 2 shows half as much
        bool Smoothing = true;
        float SmoothingSpeed = 5.0f;        // 1/s, frame-rate independent
        glm::vec2 DragMargin{ 0.0f };       // 0..1 of the half view: the target moves this far before the camera follows
        bool LimitEnabled = false;
        glm::vec2 LimitMin{ -1000.0f };     // the view never shows anything outside
        glm::vec2 LimitMax{ 1000.0f };
        bool PixelSnap = false;             // positions land on whole texels of PixelsPerUnit
        float PixelsPerUnit = 1.0f;
        float ShakeAmplitude = 8.0f;        // world units at trauma 1
        float ShakeFrequency = 22.0f;       // Hz
        float ShakeDecay = 1.6f;            // trauma per second

        // Runtime
        float Trauma = 0.0f;
        float ShakeTime = 0.0f;
        glm::dvec2 Position{ 0.0 };         // the view's centre in the world, without shake and snapping
        glm::dvec2 Rest{ 0.0 };             // without a target: where scripts or the scene put it (its own space)
        glm::dvec2 Applied{ 0.0 };          // what was last written to the transform (a different value there: a script moved it)
        glm::dvec2 LastGoal{ 0.0 };         // where it was gliding to in the last update
        bool Initialized = false;
        bool SnapNext = false;              // Camera2DComponent.Snap: no smoothing in the next update
    };

    // Scrolls with the camera at its own speed and repeats (Godot's Parallax2D). Children move with it.
    struct Parallax2DComponent
    {
        glm::vec2 ScrollScale{ 0.5f, 1.0f }; // 1: moves with the world, 0: stays on the screen
        glm::vec2 AutoScroll{ 0.0f };        // world units per second
        glm::vec2 RepeatSize{ 0.0f };        // world units, 0: does not repeat on that axis
        glm::vec2 ScrollOffset{ 0.0f };

        // Runtime
        glm::dvec2 Origin{ 0.0 };     // where it was placed: how it looks with the camera at (0, 0)
        glm::dvec2 AutoOffset{ 0.0 };
        glm::dvec2 Applied{ 0.0 };    // what was last written to the transform (a different value there: a script moved it)
        bool Initialized = false;
    };

    // On everything drawn under a Parallax 2D that repeats (Scene::UpdateParallax2D adds and removes it): drawn once per copy, at its
    // place + Step * (x, y) for x in First.x..Last.x and y in First.y..Last.y; (0, 0) is the entity itself. Not saved, not copied.
    struct Repeat2DComponent
    {
        glm::dvec2 Step{ 0.0 };
        glm::ivec2 First{ 0 };
        glm::ivec2 Last{ 0 };
        uint32_t Seen = 0; // the update that set it last
    };

    // A 2D light on sprites, tiles and text (Godot's PointLight2D). Only does something in a scene with an Environment 2D.
    struct Light2DComponent
    {
        enum class Kind : uint8_t { Point = 0, Spot, Directional };
        enum class Mode : uint8_t { Add = 0, Subtract };
        bool Enabled = true;
        Kind Type = Kind::Point;
        Mode Blend = Mode::Add;
        glm::vec3 Color{ 1.0f };
        float Energy = 1.0f;
        float Radius = WorldUnits::FromMeters(5.0f);
        float InnerRadius = 0.0f;       // full strength up to here
        float Falloff = 1.5f;           // exponent of the fade towards Radius
        float SpotAngleDegrees = 60.0f; // Spot: the whole cone
        uint32_t LayerMask = 0xFFFFFFFFu; // which sorting layers it lights (bit = sorting layer + 16)
        bool CastShadows = false;
        float ShadowStrength = 1.0f;
        float ShadowSoftness = 0.0f;    // 0 hard .. 1 soft
    };

    // Blocks 2D lights (Godot's LightOccluder2D): a polygon, or the entity's box / circle / polygon collider when it has no points.
    struct LightOccluder2DComponent
    {
        std::vector<glm::vec2> Points;
        bool Closed = true;
    };

    // The scene's 2D settings: what unlit 2D is multiplied with (Godot's CanvasModulate), the colour behind everything, gravity.
    struct Environment2DComponent
    {
        bool Lighting = false;                 // off: 2D is drawn at full brightness, lights do nothing
        glm::vec3 AmbientColor{ 1.0f };
        float AmbientEnergy = 1.0f;
        bool OverrideBackground = true;
        glm::vec4 BackgroundColor{ 0.30f, 0.30f, 0.30f, 1.0f }; // drawn instead of the 3D world's sky
        glm::vec2 Gravity{ 0.0f, -9.81f };     // m/s^2
    };

    // A thick line through points (Godot's Line2D): trails, ropes, lasers, paths.
    struct LineRenderer2DComponent
    {
        std::vector<glm::vec2> Points;     // local space
        float Width = WorldUnits::FromMeters(0.1f);
        float EndWidth = -1.0f;            // < 0: the same as Width
        glm::vec4 Color{ 1.0f };
        glm::vec4 EndColor{ 1.0f };
        bool Closed = false;
        bool RoundJoints = true;
        AssetHandle Texture = 0;           // repeated along the line
        SpriteFilter Filter = SpriteFilter::ProjectDefault;
        SpriteBlend Blend = SpriteBlend::Alpha;
        bool Unlit = false;                // not touched by 2D lights
        int32_t SortingLayer = 0;
        int32_t OrderInLayer = 0;
    };

    // Particles drawn as sprites in the 2D order (Godot's CPUParticles2D). The 3D Particle Emitter draws in the 3D scene instead.
    struct Particles2DComponent
    {
        enum class Shape : uint8_t { Point = 0, Circle, Ring, Box };
        bool Emitting = true;
        bool OneShot = false;
        int32_t Amount = 16;                // alive at once
        float Lifetime = 1.0f;
        float LifetimeRandomness = 0.0f;
        float Explosiveness = 0.0f;         // 1: all at once
        float SpeedScale = 1.0f;
        float Preprocess = 0.0f;            // seconds simulated before the first frame
        bool LocalSpace = false;
        Shape EmissionShape = Shape::Point;
        glm::vec2 EmissionExtents{ 0.0f };  // Circle / Ring: x = radius; Box: half size
        float DirectionDegrees = 90.0f;
        float SpreadDegrees = 45.0f;
        glm::vec2 InitialSpeed{ 0.0f };     // min, max (world units / s)
        glm::vec2 Gravity{ 0.0f };          // world units / s^2
        float Damping = 0.0f;               // 1/s
        glm::vec2 AngleDegrees{ 0.0f };     // min, max at birth
        glm::vec2 AngularSpeed{ 0.0f };     // min, max degrees / s
        glm::vec2 StartSize{ 4.0f };        // min, max (world units)
        float EndSizeScale = 1.0f;          // of the start size
        glm::vec4 StartColor{ 1.0f };
        glm::vec4 EndColor{ 1.0f, 1.0f, 1.0f, 0.0f };
        AssetHandle Texture = 0;
        int32_t HFrames = 1;
        int32_t VFrames = 1;
        bool AnimateFrames = false;         // through its frames over the lifetime; off: a random one each
        SpriteFilter Filter = SpriteFilter::ProjectDefault;
        SpriteBlend Blend = SpriteBlend::Alpha;
        bool Unlit = false;                 // not touched by 2D lights
        int32_t SortingLayer = 0;
        int32_t OrderInLayer = 0;

        // Runtime
        struct Particle
        {
            glm::dvec2 Position{ 0.0 };
            glm::vec2 Velocity{ 0.0f };
            float Angle = 0.0f, AngularSpeed = 0.0f, Size = 0.0f, Age = 0.0f, Lifetime = 0.0f;
            int32_t Frame = 0;
        };
        std::vector<Particle> Particles;
        float EmitTime = 0.0f;
        int32_t Emitted = 0; // of the current cycle
        bool Started = false;
        uint32_t Seed = 0;   // 0: another run every time; else always the same particles
        uint32_t Random = 0; // the generator's state
        int32_t Burst = 0;   // Emit(count): born in the next update
        bool Finished = false;          // One Shot: its cycle is over (Emitting stays as saved)
        bool WasEmitting = false;       // switched on again: a new cycle
        glm::dvec2 LastOrigin{ 0.0 };   // where the emitter was in the last update (particles are born along the way)
    };

    // One layer of tiles (Godot's TileMapLayer). Several layers are several entities, usually under one parent.
    struct TilemapComponent
    {
        AssetHandle TileSet = 0;                // AssetType::TileSet
        glm::vec2 CellSize{ 0.0f };             // world units; 0: the tile set's tile size / PixelsPerUnit
        float PixelsPerUnit = 1.0f;
        glm::vec4 Color{ 1.0f };
        SpriteFilter Filter = SpriteFilter::ProjectDefault;
        bool Collision = true;                  // static colliders from the tiles' shapes
        uint32_t CollisionLayer = 1;
        uint32_t CollisionMask = 0xFFFFFFFFu;
        bool Unlit = false;                     // not touched by 2D lights
        bool YSort = false;                     // each row sorts by its y with the sprites of the layer
        int32_t SortingLayer = 0;
        int32_t OrderInLayer = 0;

        std::shared_ptr<TilemapData> Data;      // the cells; saved in the scene ("Cells"), deep-copied when an entity is copied

        // Runtime
        b2BodyId RuntimeBody = b2_nullBodyId;
        uint64_t CollisionVersion = 0;
    };

    struct CapsuleCollider2DComponent
    {
        glm::vec2 Offset{ 0.0f };
        float Radius = WorldUnits::FromMeters(0.25f);
        float Height = WorldUnits::FromMeters(1.0f); // the whole capsule, along Y (along X when Horizontal)
        bool Horizontal = false;
        float Density = 1.0f;
        float Friction = 0.5f;
        float Restitution = 0.0f;
        bool IsSensor = false;
    };

    struct PolygonCollider2DComponent
    {
        std::vector<glm::vec2> Points; // any simple polygon (split into convex pieces); an open Chain for ground
        bool Chain = false;
        float Density = 1.0f;
        float Friction = 0.5f;
        float Restitution = 0.0f;
        bool IsSensor = false;
        bool OneWay = false;
    };

    // Moved by scripts, slides along what it meets (Godot's CharacterBody2D). Uses the entity's 2D colliders; no Rigidbody 2D needed.
    struct CharacterBody2DComponent
    {
        enum class Motion : uint8_t { Grounded = 0, Floating }; // a platformer, or a top-down game
        Motion Mode = Motion::Grounded;
        float MaxSlopeDegrees = 45.0f;
        float SnapDistance = WorldUnits::FromMeters(0.1f);
        int32_t MaxSlides = 4;
        uint32_t Layer = 1;
        uint32_t Mask = 0xFFFFFFFFu;
        bool PushBodies = true;
        float PushForce = 20.0f; // N

        // Runtime
        glm::vec2 Velocity{ 0.0f }; // world units / s
        bool OnFloor = false, OnWall = false, OnCeiling = false;
        glm::vec2 FloorNormal{ 0.0f, 1.0f };
        glm::vec2 WallNormal{ 0.0f };
        b2BodyId RuntimeBody = b2_nullBodyId;
    };

    struct Joint2DComponent
    {
        enum class Kind : uint8_t { Pin = 0, Distance, Slider, Weld, Wheel };
        Kind Type = Kind::Pin;
        UUID ConnectedBody = 0; // 0: the world
        glm::vec2 Anchor{ 0.0f };
        glm::vec2 ConnectedAnchor{ 0.0f };
        // The connected side is held where the anchor is when the joint starts (Distance: at the connected body's own place; the world:
        // at Connected Anchor). Off: at Connected Anchor, in the connected body's space.
        bool AutoConnectedAnchor = true;
        glm::vec2 Axis{ 1.0f, 0.0f }; // Slider, Wheel
        bool EnableLimit = false;
        glm::vec2 Limit{ 0.0f };      // Pin: degrees; Distance / Slider / Wheel: world units
        bool EnableMotor = false;
        float MotorSpeed = 0.0f;      // degrees / s, or world units / s
        float MaxMotorForce = 0.0f;   // N m / N
        bool EnableSpring = false;
        float SpringHertz = 4.0f;
        float SpringDamping = 0.7f;
        bool CollideConnected = false;

        // Runtime
        b2JointId RuntimeJoint = b2_nullJointId;
    };

#define NOX_COMPONENTS_2D                                                                                                                  \
    AnimatedSpriteComponent, Camera2DComponent, Parallax2DComponent, Light2DComponent, LightOccluder2DComponent, Environment2DComponent,   \
        LineRenderer2DComponent, Particles2DComponent, TilemapComponent, CapsuleCollider2DComponent, PolygonCollider2DComponent,           \
        CharacterBody2DComponent, Joint2DComponent
}
