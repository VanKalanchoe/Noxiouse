#pragma once
// The running scene's 2D physics: Box2D bodies made from the entities' components, kept up to date with them, stepped at the scene's
// fixed ticks, drawn between two ticks; characters (MoveAndSlide), joints, contact and trigger events, queries. Owned by the Scene
// (Play / Simulate only, Scene::GetPhysics2D). Units: world units and radians; densities, forces and masses SI. One thread at a time:
// the scene calls it from its frame, scripts from theirs.

#include "NoxCore/Core/UUID.h"
#include "NoxCore/Scripting/ScriptTypes.h"

#include "box2d/box2d.h"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Nox
{
    class Scene;

    struct Physics2DEvent
    {
        PhysicsScriptEvent Type = PhysicsScriptEvent::TriggerEnter2D;
        entt::entity Target = entt::null; // whose scripts hear of it
        UUID Other = 0;                   // may be destroyed already (an exit)
        glm::vec2 Point{ 0.0f };          // CollisionEnter2D
        glm::vec2 Normal{ 0.0f };         // towards Target
        float ImpactSpeed = 0.0f;         // world units / s
    };

    struct Physics2DHit
    {
        UUID Entity = 0; // the body's entity; for a trigger the entity with the trigger collider
        glm::vec2 Point{ 0.0f };
        glm::vec2 Normal{ 0.0f };
        float Fraction = 0.0f;
    };

    class Physics2DWorld
    {
    public:
        // Layers are the low 32 bits of a Box2D filter. The bits above say which queries see a shape (in its mask, never in anyone's
        // category, so they cause no contacts) and which shapes can move (in the category).
        static constexpr uint64_t MovableBit = 1ull << 61;
        static constexpr uint64_t SolidQueryBit = 1ull << 62;
        static constexpr uint64_t TriggerQueryBit = 1ull << 63;

        // Makes the bodies of everything the scene has now.
        Physics2DWorld(Scene& scene, entt::registry& registry);
        ~Physics2DWorld();
        Physics2DWorld(const Physics2DWorld&) = delete;
        Physics2DWorld& operator=(const Physics2DWorld&) = delete;

        b2WorldId GetWorld() const { return m_World; }

        // ---- the scene's frame ----
        // Before the frame's fixed ticks: transforms written since the last frame move their bodies, and transforms show where the
        // physics has the bodies while OnFixedUpdate runs.
        void BeginFrame(uint32_t ticks);
        void BeginTick();                 // before a tick's OnFixedUpdate
        void EndFixedUpdate();            // after it; steps the world for every tick but the last, which FinishFrame steps
        void ShowDrawnPoses();            // after the ticks: OnUpdate sees what is on the screen
        // After OnUpdate: the last tick (all `ticks` when BeginFrame was not called), then the transforms are set between the last two.
        void FinishFrame(uint32_t ticks, float alpha);

        // ---- components ----
        // A 2D physics component came, went or was replaced (the registry's signals call it; bodies are made at the next use).
        void MarkChanged(entt::entity entity);
        // Makes what is marked (main thread; before the step, which may run on a worker).
        void Sync();
        // The entity is about to be destroyed: its body goes, whoever touched it hears of it.
        void OnEntityDestroyed(entt::entity entity);
        // Streaming: what is marked while a level loads is held back until it is complete.
        std::vector<entt::entity> TakePending();
        void AddPending(std::span<const entt::entity> entities);

        // ---- geometry other systems make (tilemaps) ----
        enum class Geometry : uint8_t
        {
            Surface, // solid
            OneWay,  // solid from its upper side only
            Fill     // the inside of surfaces: queries and triggers see it, bodies do not touch it
        };
        // The entity's body for shapes the caller adds and renews. It moves with the entity (its place and angle; the caller applies the
        // scale) and is destroyed with it, its component, or while it is switched off (TilemapComponent::RuntimeBody is null then).
        b2BodyId CreateGeometryBody(entt::entity entity);
        b2ShapeDef GeometryShapeDef(entt::entity entity, uint32_t layer, uint32_t mask, Geometry kind);
        b2ChainDef GeometryChainDef(entt::entity entity, uint32_t layer, uint32_t mask, Geometry kind);

        // ---- bodies (scripts) ----
        bool HasBody(entt::entity entity);
        glm::vec2 GetVelocity(entt::entity entity);
        void SetVelocity(entt::entity entity, const glm::vec2& velocity);
        float GetAngularVelocity(entt::entity entity);
        void SetAngularVelocity(entt::entity entity, float velocity);
        float GetMass(entt::entity entity);
        bool IsAwake(entt::entity entity);
        void SetAwake(entt::entity entity, bool awake);
        void AddForce(entt::entity entity, const glm::vec2& newtons, const glm::vec2* worldPoint = nullptr);
        void AddImpulse(entt::entity entity, const glm::vec2& newtonSeconds, const glm::vec2* worldPoint = nullptr);
        void AddTorque(entt::entity entity, float newtonMeters);
        void AddAngularImpulse(entt::entity entity, float impulse);
        // The physics' place (the transform may be between two ticks). False: no body.
        bool GetPose(entt::entity entity, glm::dvec2& position, double& angle);
        void Teleport(entt::entity entity, const glm::dvec2& position, double angle);
        // Changed fields of the Rigidbody 2D / Character Body 2D reach the body now (without: before the next tick).
        void ApplySettings(entt::entity entity);

        // ---- characters ----
        struct SlideCollision
        {
            UUID Other = 0;
            glm::vec2 Point{ 0.0f };
            glm::vec2 Normal{ 0.0f };
            float Speed = 0.0f;
        };
        bool MoveAndSlide(entt::entity entity, float deltaTime);
        std::span<const SlideCollision> GetSlideCollisions(entt::entity entity);
        glm::vec2 GetPlatformVelocity(entt::entity entity);

        // ---- queries: solid colliders in the mask's layers, `triggers`: triggers too. Nearest first, one per entity. ----
        std::vector<Physics2DHit> Cast(const glm::vec2& from, const glm::vec2& to, float radius, uint32_t mask, bool triggers);
        enum class OverlapShape : uint8_t { Point, Circle, Box };
        // size: a circle's radius (x), a box's half size.
        std::vector<UUID> Overlap(OverlapShape shape, const glm::vec2& center, const glm::vec2& size, float angle, uint32_t mask, bool triggers);
        glm::vec2 GetGravity(); // world units / s^2
        void SetGravity(const glm::vec2& gravity);

        // ---- events of the ticks since the last call, in order ----
        std::vector<Physics2DEvent> TakeEvents();

        // The outlines of an entity's own 2D colliders in the world, as the physics makes them; needs no running world (the editor's
        // gizmos). Not the tilemaps'.
        struct Outline
        {
            std::vector<glm::dvec2> Points;
            bool Closed = true;
            bool Trigger = false;
            bool OneWay = false;
        };
        static std::vector<Outline> CollectOutlines(Scene& scene, entt::entity entity);

        uint64_t GetTick() const { return m_Tick; }
        uint32_t GetBodyCount() const { return static_cast<uint32_t>(m_Bodies.size()); }

        struct Body;
        struct ShapeInfo;

    private:
        struct Pose
        {
            glm::dvec2 Position{ 0.0 };
            double Angle = 0.0;
        };
        struct Joint;
        struct Links;
        struct Candidate;
        struct Mover;

        Body* Find(entt::entity entity); // up to date with pending changes
        Body* FindBodyOf(entt::entity entity); // its own or the nearest above it that its colliders belong to
        entt::entity OwnerOf(entt::entity entity) const;
        Body& EnsureBody(entt::entity entity);
        void DestroyBody(entt::entity entity);
        void RebuildShapes(Body& body);
        void ApplySettings(Body& body);
        void UpdateMobility(Body& body);
        void UpdateFilters(Body& body);
        void EnsureMass(Body& body);
        void ReleaseContacts(Body& body, bool keep); // keep: the pairs have until the end of the tick to touch again
        void CheckComponents(); // fields changed by the Inspector, scripts, scale
        void UpdateLists();
        void UpdateJoints();
        void UpdateGravity();
        bool IsActive(entt::entity entity) const;
        b2BodyId GroundBody();

        Pose PoseOf(entt::entity entity) const; // from the transforms
        void PullTransforms(bool showingCurrent);
        bool SleepAllowed(const Body& body) const;
        void PullTransform(Body& body, bool showingCurrent = true);
        void Place(Body& body, const Pose& pose); // at once
        void WritePose(Body& body, const Pose& pose, bool worldNow);
        static bool WritesTransform(const Body& body);
        void StepTick();
        void CollectContacts();
        void CollectTriggers();
        void ReportTrigger(const ShapeInfo& trigger, const ShapeInfo& other);
        void CollectCharacterTouches();
        void GatherCandidates(const Body& character, const glm::vec2& base, const b2AABB& box, std::vector<Candidate>& out);

        static void PreSolve(b2ShapeId shapeA, b2ShapeId shapeB, b2Manifold* manifold, void* context);
        static bool PreContinuous(b2ShapeId shapeA, b2ShapeId shapeB, b2Pos point, b2Vec2 normal, void* context);

        Scene& m_Scene;
        entt::registry& m_Registry;
        b2WorldId m_World = b2_nullWorldId;
        b2BodyId m_Ground = b2_nullBodyId; // what joints to the world hold on to
        float m_UnitsPerMeter = 1.0f;
        float m_FixedDelta = 1.0f / 60.0f;
        float m_RestitutionThreshold = 0.0f;
        bool m_HasGravityOverride = false;
        glm::vec2 m_GravityOverride{ 0.0f };

        std::vector<std::unique_ptr<Body>> m_Bodies; // in the order they were made
        std::vector<Body*> m_Movable;                // the ones whose transforms the physics writes, parents before children
        bool m_ListsDirty = false;
        std::unordered_map<entt::entity, Body*> m_ByEntity;
        std::unordered_map<entt::entity, entt::entity> m_ColliderOwners; // collider entity -> the entity whose body has it
        std::vector<entt::entity> m_Pending;
        bool m_Building = false; // the first bodies: nothing is there yet to collide with
        std::vector<std::unique_ptr<Joint>> m_Joints;
        std::unique_ptr<Links> m_Links;
        std::vector<Physics2DEvent> m_Events;

        uint64_t m_Tick = 0;
        uint32_t m_TicksOwed = 0;
        bool m_FrameBegun = false;
        bool m_InFixedUpdate = false;
        std::unique_ptr<Mover> m_Mover; // MoveAndSlide's working memory
    };
}
