#pragma once
// What the files of the 2D physics share (Physics2DWorld.cpp, Physics2DColliders.cpp, Physics2DCharacter.cpp).

#include "Physics2DWorld.h"

#include "NoxCore/Scene/Components.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace Nox::Physics2DDetail
{
    inline b2Vec2 ToB2(const glm::vec2& v) { return { v.x, v.y }; }
    inline b2Vec2 ToB2(const glm::dvec2& v) { return { static_cast<float>(v.x), static_cast<float>(v.y) }; }
    inline glm::vec2 ToGlm(const b2Vec2& v) { return { v.x, v.y }; }

    // The difference of two angles, -pi .. pi.
    inline double AngleDelta(double from, double to) { return std::remainder(to - from, 6.283185307179586476925); }

    // A 2D affine transform: the xy part of an entity's transform.
    struct Affine2
    {
        glm::dvec2 X{ 1.0, 0.0 }, Y{ 0.0, 1.0 }, T{ 0.0 };

        glm::dvec2 Vector(const glm::dvec2& v) const { return X * v.x + Y * v.y; }
        glm::dvec2 Point(const glm::dvec2& p) const { return Vector(p) + T; }
        Affine2 operator*(const Affine2& b) const { return { Vector(b.X), Vector(b.Y), Point(b.T) }; }
        double Determinant() const { return X.x * Y.y - X.y * Y.x; }
        glm::dvec2 InversePoint(const glm::dvec2& p) const
        {
            const double det = Determinant();
            const glm::dvec2 d = p - T;
            return std::abs(det) < 1e-12 ? glm::dvec2(0.0) : glm::dvec2(Y.y * d.x - Y.x * d.y, X.x * d.y - X.y * d.x) / det;
        }
        // The rotation in it (a mirrored one is taken as mirrored along X).
        double Angle() const { return Determinant() >= 0.0 ? std::atan2(X.y, X.x) : std::atan2(-Y.x, Y.y); }
        static Affine2 Rotation(double angle)
        {
            const double c = std::cos(angle), s = std::sin(angle);
            return { { c, s }, { -s, c }, { 0.0, 0.0 } };
        }
    };

    Affine2 LocalAffine(const TransformComponent& transform);
    // The entity's place in the world from the transforms up its parents, as they are now (WorldTransformComponent is last frame's).
    Affine2 WorldAffine(Scene& scene, entt::registry& registry, entt::entity entity);
    entt::entity ParentOf(Scene& scene, entt::registry& registry, entt::entity entity);
    // Everything above the entity: its affine, its angle, and -1 when it mirrors (a child's turn goes the other way round then).
    struct ParentSpace
    {
        Affine2 Affine;
        double Angle = 0.0;
        double Sign = 1.0;
        int32_t Depth = 0;
    };
    ParentSpace SpaceAbove(Scene& scene, entt::registry& registry, entt::entity entity);

    // A collider as shapes in its body's space.
    struct ColliderShape
    {
        enum class Kind : uint8_t { Circle, Capsule, Polygon, Chain };
        Kind Type = Kind::Polygon;
        std::vector<glm::vec2> Points; // Circle 1, Capsule 2, Polygon convex counter-clockwise, Chain any
        float Radius = 0.0f;
        bool Loop = false;             // Chain
        bool TwoSided = true;          // Chain
        glm::vec2 Ghost1{ 0.0f }, Ghost2{ 0.0f };
        bool Trigger = false;
        bool OneWay = false;
        glm::vec2 Up{ 0.0f, 1.0f };    // OneWay: the solid side
        float Density = 1.0f, Friction = 0.5f, Restitution = 0.0f, RestitutionThreshold = 0.5f, RollingResistance = 0.0f, TangentSpeed = 0.0f;
    };

    bool HasCollider2D(const entt::registry& registry, entt::entity entity);
    uint64_t HashColliders(Scene& scene, entt::registry& registry, entt::entity entity);
    void BuildColliderShapes(Scene& scene, entt::registry& registry, entt::entity entity, const Affine2& toBody, float slop, std::vector<ColliderShape>& out);

    inline uint64_t Mix(uint64_t hash, uint64_t value)
    {
        hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
        return hash * 0xff51afd7ed558ccdull;
    }
    inline uint64_t Mix(uint64_t hash, float value)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        return Mix(hash, static_cast<uint64_t>(bits));
    }
    inline uint64_t Mix(uint64_t hash, const glm::vec2& value) { return Mix(Mix(hash, value.x), value.y); }

    // A Box2D shape as points with a radius around them, in a frame of the caller's (the world minus a base point: exact far out).
    struct PlacedShape
    {
        std::array<glm::vec2, B2_MAX_POLYGON_VERTICES> Points{};
        int Count = 0;
        float Radius = 0.0f;
        bool OneSided = false;       // a chain's segment: solid from Front only
        glm::vec2 Front{ 0.0f };
        Physics2DWorld::ShapeInfo* Info = nullptr;

        float Support(const glm::vec2& direction) const // the furthest along it
        {
            float best = -FLT_MAX;
            for (int i = 0; i < Count; ++i)
                best = std::max(best, glm::dot(direction, Points[i]));
            return best + Radius;
        }
        glm::vec2 Center() const
        {
            glm::vec2 sum(0.0f);
            for (int i = 0; i < Count; ++i)
                sum += Points[i];
            return sum / static_cast<float>(std::max(Count, 1));
        }
    };
    PlacedShape PlaceShape(b2ShapeId shape, const b2WorldTransform& transform, const glm::vec2& base);

    struct SeparationResult
    {
        float Distance = FLT_MAX;     // between the surfaces; negative: how deep
        glm::vec2 Normal{ 0.0f, 1.0f }; // from a to b
        glm::vec2 Point{ 0.0f };      // on a's surface
    };
    SeparationResult Separation(const PlacedShape& a, const PlacedShape& b, const glm::vec2& offsetB);
}

namespace Nox
{
    struct Physics2DWorld::ShapeInfo
    {
        Body* Owner = nullptr;
        entt::entity Collider = entt::null;
        UUID ColliderId = 0;
        uint32_t Layer = 1;
        uint32_t Mask = 0xFFFFFFFFu;
        bool Trigger = false;
        bool OneWay = false;
        bool Fill = false;
        bool IsGeometry = false;
        glm::vec2 Up{ 0.0f, 1.0f }; // OneWay, in the body's space
    };

    struct Physics2DWorld::Body
    {
        enum class Kind : uint8_t { Static, Rigid, Character }; // Static: colliders (or geometry) without a Rigidbody 2D
        entt::entity Entity = entt::null;
        UUID ID = 0;
        Kind Type = Kind::Static;
        b2BodyId Handle = b2_nullBodyId;
        b2BodyType Motion = b2_staticBody;
        bool MovedStatic = false; // a static one its transform moved: a kinematic body from then on
        bool HasGeometry = false;
        bool Continuous = false;
        bool Follower = false;  // below another moving body
        bool Drifts = false;    // kinematic with a velocity of its own
        bool Slid = false;      // MoveAndSlide was called since the last tick
        bool OneWayGeometry = false; // chains made with GeometryChainDef(OneWay) since the last step
        bool ShapesDirty = false;
        int32_t Depth = 0;
        uint64_t SettingsHash = 0;

        Pose Current;   // the physics' (the last tick's end, or where it was put since)
        Pose Previous;  // the tick's start
        Pose Known;     // what the transform says
        Pose Shown;     // what was drawn last
        Pose Before;    // before the last step
        Pose StepStart; // where the world has it at the start of the next step: not Current, it was moved by hand
        glm::dvec2 Local{ 0.0 }; // the transform's own values last written (dynamic bodies under a parent)
        double LocalAngle = 0.0;
        glm::vec2 HandVelocity{ 0.0f }; // of the last tick, from being moved by hand
        float HandAngular = 0.0f;

        std::vector<std::unique_ptr<ShapeInfo>> Infos;
        std::vector<b2ShapeId> Shapes;  // made here (not the geometry's)
        std::vector<b2ChainId> Chains;
        std::vector<b2ShapeId> Triggers;
        struct ColliderState
        {
            entt::entity Entity = entt::null;
            Physics2DDetail::Affine2 Key; // its place on the body, scaled
            uint64_t Hash = 0;
        };
        std::vector<ColliderState> Colliders;

        // Characters
        std::vector<SlideCollision> Slides;
        struct Touch
        {
            entt::entity Entity = entt::null;
            UUID ID = 0;
        };
        std::vector<Touch> Touching;
        std::vector<std::pair<Touch, SlideCollision>> NewTouches; // MoveAndSlide's since the last tick
        entt::entity Platform = entt::null;
        glm::dvec2 PlatformAnchor{ 0.0 }; // the character's place in the platform's space
        glm::dvec2 PlatformPlace{ 0.0 };  // and in the world, when it was measured
        glm::vec2 PlatformVelocity{ 0.0f };

        bool IsMoving() const { return Motion != b2_staticBody; }
        bool Owns(entt::entity entity) const
        {
            if (entity == Entity)
                return true;
            for (const ColliderState& collider : Colliders)
                if (collider.Entity == entity)
                    return true;
            return false;
        }
    };

    struct Physics2DWorld::Candidate
    {
        Physics2DDetail::PlacedShape Shape;
        Body* Owner = nullptr;
        glm::vec2 Up{ 0.0f, 1.0f };   // OneWay, in the world
        float OneWayTolerance = 0.0f; // how deep one may be in it and still stand on it
    };

    struct Physics2DWorld::Mover
    {
        struct Hit
        {
            const Candidate* Other = nullptr;
            float Fraction = 1.0f;
            float Closing = 0.0f;
            glm::vec2 Normal{ 0.0f };
            glm::vec2 Point{ 0.0f };
            explicit operator bool() const { return Other != nullptr; }
        };
        std::vector<Physics2DDetail::PlacedShape> Shapes; // the character's, around Offset
        std::vector<Candidate> Candidates;
        glm::vec2 Center{ 0.0f }; // of the shapes
        glm::vec2 Offset{ 0.0f }; // from where the move began
        float Skin = 0.0f;        // the gap it keeps

        Hit Cast(const glm::vec2& motion, const Body* exclude = nullptr) const;
        void Recover();
        bool IsBehind(const Candidate& candidate) const;
    };

    // Who touches whom, by entity: several shapes and contacts of a pair count as one.
    struct Physics2DWorld::Links
    {
        struct Key
        {
            entt::entity Target = entt::null, Other = entt::null;
            bool operator==(const Key&) const = default;
        };
        struct KeyHash
        {
            size_t operator()(const Key& key) const { return static_cast<size_t>(Physics2DDetail::Mix(static_cast<uint64_t>(key.Target), static_cast<uint64_t>(key.Other))); }
        };
        struct Link
        {
            int32_t Count = 0;
            UUID OtherId = 0;
        };
        std::unordered_map<Key, Link, KeyHash> Active;
        std::vector<Key> Loose; // lost their last contact: over unless one is back at the end of the tick

        struct ShapePair
        {
            uint64_t A = 0, B = 0;
            bool operator==(const ShapePair&) const = default;
        };
        struct ShapePairHash
        {
            size_t operator()(const ShapePair& pair) const { return static_cast<size_t>(Physics2DDetail::Mix(pair.A, pair.B)); }
        };
        struct Contact
        {
            Body* A = nullptr;
            Body* B = nullptr;
            std::array<Key, 4> Keys{};
            uint32_t KeyCount = 0;
        };
        std::unordered_map<ShapePair, Contact, ShapePairHash> Contacts;

        struct OneWayState
        {
            uint64_t Tick = 0;
            bool Solid = false;
        };
        std::unordered_map<ShapePair, OneWayState, ShapePairHash> OneWay;

        // What each trigger holds (and is told to what is inside), sorted.
        struct Report
        {
            entt::entity Target = entt::null, Other = entt::null;
            UUID OtherId = 0;
            bool operator<(const Report& b) const { return Target != b.Target ? Target < b.Target : Other < b.Other; }
            bool operator==(const Report& b) const { return Target == b.Target && Other == b.Other; }
        };
        std::vector<Report> Inside, NextInside;

        void Add(const Key& key, UUID otherId, const glm::vec2& point, const glm::vec2& normal, float speed, std::vector<Physics2DEvent>& events);
        void Remove(const Key& key, bool now, std::vector<Physics2DEvent>& events);
        void EndTick(std::vector<Physics2DEvent>& events);
    };

    struct Physics2DWorld::Joint
    {
        entt::entity Entity = entt::null;
        b2JointId Handle = b2_nullJointId;
        uint64_t Hash = 0;   // what it is made with
        uint64_t Tuning = 0; // what can change while it runs
        bool Placed = false; // the frames below are the first pose's: kept when a body is made again
        entt::entity A = entt::null, B = entt::null;
        b2Transform FrameA = b2Transform_identity, FrameB = b2Transform_identity;
        float Length = 0.0f;
        bool Warned = false;
    };
}
