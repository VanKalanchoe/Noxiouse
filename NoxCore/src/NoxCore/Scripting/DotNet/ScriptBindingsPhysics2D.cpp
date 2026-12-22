// The 2D physics' calls (NoxScriptCore/Source/InternalCallsPhysics2D.cs): bodies, characters, colliders, joints, queries.
#include "ScriptBindings.h"

#include "NoxCore/Physics/Physics2DWorld.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"

#include <Coral/Assembly.hpp>

#include <algorithm>
#include <cmath>

namespace Nox::ScriptBindings
{
    namespace
    {
        // InternalCallsPhysics2D's enums, the same names and numbers.
        enum class BodyProperty : int32_t { Velocity = 0, AngularVelocity, GravityScale, LinearDamping, AngularDamping, Mass, Awake, Type, FixedRotation, Continuous, AllowSleeping, Position, Rotation };
        enum class BodyAction : int32_t { Force = 0, ForceAtPoint, Impulse, ImpulseAtPoint, Torque, AngularImpulse };
        enum class CharacterProperty : int32_t { Velocity = 0, OnFloor, OnWall, OnCeiling, FloorNormal, WallNormal, PlatformVelocity, Mode, MaxSlopeDegrees, SnapDistance, MaxSlides, PushBodies, PushForce, CollisionCount, Position };
        enum class ColliderProperty : int32_t { Offset = 0, Size, Radius, Height, Horizontal, Density, Friction, Restitution, IsTrigger, OneWay };
        enum class JointProperty : int32_t { Type = 0, Anchor, ConnectedAnchor, Axis, EnableLimit, Limit, EnableMotor, MotorSpeed, MaxMotorForce, EnableSpring, SpringHertz, SpringDamping, CollideConnected, AutoConnectedAnchor };
        // Nox.ComponentType
        enum class ColliderType : int32_t { Capsule = 28, Polygon = 29, Box = 37, Circle = 38 };

        // Nox.RaycastHit2D
        struct ManagedHit
        {
            uint64_t Entity;
            glm::vec2 Point;
            glm::vec2 Normal;
            float Fraction;
            float Padding;
        };
        static_assert(sizeof(ManagedHit) == 32, "Nox.RaycastHit2D: C# sequential layout");

        Entity Find(uint64_t entityID, const char* call)
        {
            if (!OnMainThread(call) || !GetScene())
                return {};
            return GetScene()->GetEntityByUUID(UUID(entityID));
        }

        Physics2DWorld* World(const char* call) { return OnMainThread(call) && GetScene() ? GetScene()->GetPhysics2D() : nullptr; }

        template<typename T>
        T* FindComponent(uint64_t entityID, const char* call)
        {
            Entity entity = Find(entityID, call);
            return entity && entity.HasComponent<T>() ? &entity.GetComponent<T>() : nullptr;
        }

        glm::vec2 One(float value) { return { value, 0.0f }; }
        glm::vec2 One(bool value) { return { value ? 1.0f : 0.0f, 0.0f }; }

        // ---- Rigidbody 2D (Position, Rotation and Velocity also of a character) ----

        void Body_Get(uint64_t entityID, int32_t property, glm::vec2* out)
        {
            *out = glm::vec2(0.0f);
            Entity entity = Find(entityID, "RigidBody2DComponent");
            Physics2DWorld* world = World("RigidBody2DComponent");
            if (!entity)
                return;
            const auto kind = static_cast<BodyProperty>(property);
            glm::dvec2 position(0.0);
            double angle = 0.0;
            switch (kind)
            {
                case BodyProperty::Velocity: *out = world ? world->GetVelocity(entity) : glm::vec2(0.0f); return;
                case BodyProperty::AngularVelocity: *out = One(world ? world->GetAngularVelocity(entity) : 0.0f); return;
                case BodyProperty::Mass: *out = One(world ? world->GetMass(entity) : 0.0f); return;
                case BodyProperty::Awake: *out = One(world && world->IsAwake(entity)); return;
                case BodyProperty::Position:
                    if (world && world->GetPose(entity, position, angle))
                        *out = glm::vec2(position);
                    return;
                case BodyProperty::Rotation:
                    if (world && world->GetPose(entity, position, angle))
                        *out = One(static_cast<float>(angle));
                    return;
                default: break;
            }
            if (!entity.HasComponent<RigidBody2DComponent>())
                return;
            const auto& body = entity.GetComponent<RigidBody2DComponent>();
            switch (kind)
            {
                case BodyProperty::GravityScale: *out = One(body.GravityScale); break;
                case BodyProperty::LinearDamping: *out = One(body.LinearDamping); break;
                case BodyProperty::AngularDamping: *out = One(body.AngularDamping); break;
                case BodyProperty::Type: *out = One(static_cast<float>(body.Type)); break;
                case BodyProperty::FixedRotation: *out = One(body.FixedRotation); break;
                case BodyProperty::Continuous: *out = One(body.Continuous); break;
                case BodyProperty::AllowSleeping: *out = One(body.AllowSleeping); break;
                default: break;
            }
        }

        void Body_Set(uint64_t entityID, int32_t property, float x, float y)
        {
            Entity entity = Find(entityID, "RigidBody2DComponent");
            Physics2DWorld* world = World("RigidBody2DComponent");
            if (!entity)
                return;
            const auto kind = static_cast<BodyProperty>(property);
            if (world)
            {
                switch (kind)
                {
                    case BodyProperty::Velocity: world->SetVelocity(entity, { x, y }); return;
                    case BodyProperty::AngularVelocity: world->SetAngularVelocity(entity, x); return;
                    case BodyProperty::Awake: world->SetAwake(entity, x != 0.0f); return;
                    default: break;
                }
            }
            if (!entity.HasComponent<RigidBody2DComponent>())
                return;
            auto& body = entity.GetComponent<RigidBody2DComponent>();
            switch (kind)
            {
                case BodyProperty::GravityScale: body.GravityScale = x; break;
                case BodyProperty::LinearDamping: body.LinearDamping = x; break;
                case BodyProperty::AngularDamping: body.AngularDamping = x; break;
                case BodyProperty::Type: body.Type = static_cast<RigidBody2DComponent::BodyType>(std::clamp(static_cast<int>(x), 0, 2)); break;
                case BodyProperty::FixedRotation: body.FixedRotation = x != 0.0f; break;
                case BodyProperty::Continuous: body.Continuous = x != 0.0f; break;
                case BodyProperty::AllowSleeping: body.AllowSleeping = x != 0.0f; break;
                default: return;
            }
            if (world)
                world->ApplySettings(entity);
        }

        void Body_Apply(uint64_t entityID, int32_t kind, float x, float y, float pointX, float pointY)
        {
            Entity entity = Find(entityID, "RigidBody2DComponent");
            Physics2DWorld* world = World("RigidBody2DComponent");
            if (!entity || !world || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(pointX) || !std::isfinite(pointY))
                return;
            const glm::vec2 value(x, y), point(pointX, pointY);
            switch (static_cast<BodyAction>(kind))
            {
                case BodyAction::Force: world->AddForce(entity, value); break;
                case BodyAction::ForceAtPoint: world->AddForce(entity, value, &point); break;
                case BodyAction::Impulse: world->AddImpulse(entity, value); break;
                case BodyAction::ImpulseAtPoint: world->AddImpulse(entity, value, &point); break;
                case BodyAction::Torque: world->AddTorque(entity, x); break;
                case BodyAction::AngularImpulse: world->AddAngularImpulse(entity, x); break;
            }
        }

        void Body_SetPose(uint64_t entityID, float x, float y, float angle)
        {
            Entity entity = Find(entityID, "Teleport");
            if (Physics2DWorld* world = World("Teleport"); entity && world)
                world->Teleport(entity, { x, y }, angle);
        }

        uint32_t Body_GetBits(uint64_t entityID, int32_t component, uint32_t which)
        {
            if (component == 1)
            {
                const auto* character = FindComponent<CharacterBody2DComponent>(entityID, "CharacterBody2DComponent");
                return !character ? 0u : which == 0 ? character->Layer : character->Mask;
            }
            const auto* body = FindComponent<RigidBody2DComponent>(entityID, "RigidBody2DComponent");
            return !body ? 0u : which == 0 ? body->Layer : body->Mask;
        }

        void Body_SetBits(uint64_t entityID, int32_t component, uint32_t which, uint32_t bits)
        {
            auto set = [&](auto* target)
            {
                if (!target)
                    return;
                (which == 0 ? target->Layer : target->Mask) = bits;
                if (Physics2DWorld* world = World("Physics 2D layers"))
                    world->ApplySettings(Find(entityID, "Physics 2D layers"));
            };
            if (component == 1)
                set(FindComponent<CharacterBody2DComponent>(entityID, "CharacterBody2DComponent"));
            else
                set(FindComponent<RigidBody2DComponent>(entityID, "RigidBody2DComponent"));
        }

        // ---- Character Body 2D ----

        void Character_Get(uint64_t entityID, int32_t property, glm::vec2* out)
        {
            *out = glm::vec2(0.0f);
            const auto* character = FindComponent<CharacterBody2DComponent>(entityID, "CharacterBody2DComponent");
            if (!character)
                return;
            Physics2DWorld* world = World("CharacterBody2DComponent");
            Entity entity = Find(entityID, "CharacterBody2DComponent");
            switch (static_cast<CharacterProperty>(property))
            {
                case CharacterProperty::Velocity: *out = character->Velocity; break;
                case CharacterProperty::OnFloor: *out = One(character->OnFloor); break;
                case CharacterProperty::OnWall: *out = One(character->OnWall); break;
                case CharacterProperty::OnCeiling: *out = One(character->OnCeiling); break;
                case CharacterProperty::FloorNormal: *out = character->FloorNormal; break;
                case CharacterProperty::WallNormal: *out = character->WallNormal; break;
                case CharacterProperty::PlatformVelocity: *out = world ? world->GetPlatformVelocity(entity) : glm::vec2(0.0f); break;
                case CharacterProperty::Mode: *out = One(static_cast<float>(character->Mode)); break;
                case CharacterProperty::MaxSlopeDegrees: *out = One(character->MaxSlopeDegrees); break;
                case CharacterProperty::SnapDistance: *out = One(character->SnapDistance); break;
                case CharacterProperty::MaxSlides: *out = One(static_cast<float>(character->MaxSlides)); break;
                case CharacterProperty::PushBodies: *out = One(character->PushBodies); break;
                case CharacterProperty::PushForce: *out = One(character->PushForce); break;
                case CharacterProperty::CollisionCount: *out = One(world ? static_cast<float>(world->GetSlideCollisions(entity).size()) : 0.0f); break;
                case CharacterProperty::Position:
                {
                    glm::dvec2 position(0.0);
                    double angle = 0.0;
                    if (world && world->GetPose(entity, position, angle))
                        *out = glm::vec2(position);
                    break;
                }
            }
        }

        void Character_Set(uint64_t entityID, int32_t property, float x, float y)
        {
            auto* character = FindComponent<CharacterBody2DComponent>(entityID, "CharacterBody2DComponent");
            if (!character || !std::isfinite(x) || !std::isfinite(y))
                return;
            switch (static_cast<CharacterProperty>(property))
            {
                case CharacterProperty::Velocity: character->Velocity = { x, y }; break;
                case CharacterProperty::Mode: character->Mode = x != 0.0f ? CharacterBody2DComponent::Motion::Floating : CharacterBody2DComponent::Motion::Grounded; break;
                case CharacterProperty::MaxSlopeDegrees: character->MaxSlopeDegrees = x; break;
                case CharacterProperty::SnapDistance: character->SnapDistance = x; break;
                case CharacterProperty::MaxSlides: character->MaxSlides = static_cast<int32_t>(x); break;
                case CharacterProperty::PushBodies: character->PushBodies = x != 0.0f; break;
                case CharacterProperty::PushForce: character->PushForce = x; break;
                default: break;
            }
        }

        uint32_t Character_MoveAndSlide(uint64_t entityID, float deltaTime)
        {
            Entity entity = Find(entityID, "MoveAndSlide");
            Physics2DWorld* world = World("MoveAndSlide");
            return entity && world && world->MoveAndSlide(entity, deltaTime) ? 1u : 0u;
        }

        uint32_t Character_GetCollision(uint64_t entityID, int32_t index, ManagedHit* out)
        {
            *out = {};
            Entity entity = Find(entityID, "GetCollision");
            Physics2DWorld* world = World("GetCollision");
            if (!entity || !world)
                return 0;
            const auto slides = world->GetSlideCollisions(entity);
            if (index < 0 || static_cast<size_t>(index) >= slides.size())
                return 0;
            const auto& slide = slides[static_cast<size_t>(index)];
            *out = { slide.Other, slide.Point, slide.Normal, 0.0f, 0.0f };
            return 1;
        }

        // ---- colliders ----

        // One field of a collider, read or written: which fields a kind has is asked of its type.
        template<typename T, typename Visit>
        void VisitCollider(T& collider, ColliderProperty property, Visit&& visit)
        {
            switch (property)
            {
                case ColliderProperty::Offset:
                    if constexpr (requires { collider.Offset; })
                        visit(collider.Offset);
                    break;
                case ColliderProperty::Size:
                    if constexpr (requires { collider.Size; })
                        visit(collider.Size);
                    break;
                case ColliderProperty::Radius:
                    if constexpr (requires { collider.Radius; })
                        visit(collider.Radius);
                    break;
                case ColliderProperty::Height:
                    if constexpr (requires { collider.Height; })
                        visit(collider.Height);
                    break;
                case ColliderProperty::Horizontal:
                    if constexpr (requires { collider.Horizontal; })
                        visit(collider.Horizontal);
                    break;
                case ColliderProperty::Density: visit(collider.Density); break;
                case ColliderProperty::Friction: visit(collider.Friction); break;
                case ColliderProperty::Restitution: visit(collider.Restitution); break;
                case ColliderProperty::IsTrigger: visit(collider.IsSensor); break;
                case ColliderProperty::OneWay:
                    if constexpr (requires { collider.OneWay; })
                        visit(collider.OneWay);
                    break;
            }
        }

        template<typename Visit>
        void VisitCollider(uint64_t entityID, int32_t type, int32_t property, Visit&& visit)
        {
            const auto field = static_cast<ColliderProperty>(property);
            auto on = [&](auto* collider)
            {
                if (collider)
                    VisitCollider(*collider, field, visit);
            };
            switch (static_cast<ColliderType>(type))
            {
                case ColliderType::Capsule: on(FindComponent<CapsuleCollider2DComponent>(entityID, "CapsuleCollider2DComponent")); break;
                case ColliderType::Polygon: on(FindComponent<PolygonCollider2DComponent>(entityID, "PolygonCollider2DComponent")); break;
                case ColliderType::Box: on(FindComponent<BoxCollider2DComponent>(entityID, "BoxCollider2DComponent")); break;
                case ColliderType::Circle: on(FindComponent<CircleCollider2DComponent>(entityID, "CircleCollider2DComponent")); break;
            }
        }

        void Collider_Get(uint64_t entityID, int32_t type, int32_t property, glm::vec2* out)
        {
            *out = glm::vec2(0.0f);
            VisitCollider(entityID, type, property, [&](const auto& field)
            {
                if constexpr (requires { field.x; })
                    *out = field;
                else
                    *out = One(field);
            });
        }

        void Changed(uint64_t entityID, const char* call)
        {
            Physics2DWorld* world = World(call);
            if (Entity entity = Find(entityID, call); world && entity)
                world->MarkChanged(entity);
        }

        void Collider_Set(uint64_t entityID, int32_t type, int32_t property, float x, float y)
        {
            if (!std::isfinite(x) || !std::isfinite(y))
                return;
            bool changed = false;
            VisitCollider(entityID, type, property, [&](auto& field)
            {
                const auto before = field;
                if constexpr (requires { field.x; })
                    field = { x, y };
                else if constexpr (std::is_same_v<std::decay_t<decltype(field)>, bool>)
                    field = x != 0.0f;
                else
                    field = x;
                changed = field != before;
            });
            if (changed)
                Changed(entityID, "Collider2D");
        }

        void Collider_SetPoints(uint64_t entityID, const glm::vec2* points, int32_t count, uint32_t chain)
        {
            auto* polygon = FindComponent<PolygonCollider2DComponent>(entityID, "PolygonCollider2DComponent.SetPoints");
            if (!polygon)
                return;
            polygon->Points.assign(points, points + std::max(count, 0));
            polygon->Chain = chain != 0;
            Changed(entityID, "PolygonCollider2DComponent.SetPoints");
        }

        // ---- Joint 2D ----

        template<typename Visit>
        void VisitJoint(Joint2DComponent& joint, int32_t property, Visit&& visit)
        {
            switch (static_cast<JointProperty>(property))
            {
                case JointProperty::Type: break; // (an enum: below)
                case JointProperty::Anchor: visit(joint.Anchor); break;
                case JointProperty::ConnectedAnchor: visit(joint.ConnectedAnchor); break;
                case JointProperty::Axis: visit(joint.Axis); break;
                case JointProperty::EnableLimit: visit(joint.EnableLimit); break;
                case JointProperty::Limit: visit(joint.Limit); break;
                case JointProperty::EnableMotor: visit(joint.EnableMotor); break;
                case JointProperty::MotorSpeed: visit(joint.MotorSpeed); break;
                case JointProperty::MaxMotorForce: visit(joint.MaxMotorForce); break;
                case JointProperty::EnableSpring: visit(joint.EnableSpring); break;
                case JointProperty::SpringHertz: visit(joint.SpringHertz); break;
                case JointProperty::SpringDamping: visit(joint.SpringDamping); break;
                case JointProperty::CollideConnected: visit(joint.CollideConnected); break;
                case JointProperty::AutoConnectedAnchor: visit(joint.AutoConnectedAnchor); break;
            }
        }

        void Joint_Get(uint64_t entityID, int32_t property, glm::vec2* out)
        {
            *out = glm::vec2(0.0f);
            auto* joint = FindComponent<Joint2DComponent>(entityID, "Joint2DComponent");
            if (!joint)
                return;
            if (static_cast<JointProperty>(property) == JointProperty::Type)
                *out = One(static_cast<float>(joint->Type));
            VisitJoint(*joint, property, [&](const auto& field)
            {
                if constexpr (requires { field.x; })
                    *out = field;
                else
                    *out = One(field);
            });
        }

        void Joint_Set(uint64_t entityID, int32_t property, float x, float y)
        {
            auto* joint = FindComponent<Joint2DComponent>(entityID, "Joint2DComponent");
            if (!joint || !std::isfinite(x) || !std::isfinite(y))
                return;
            const auto kind = static_cast<JointProperty>(property);
            if (kind == JointProperty::Type)
                joint->Type = static_cast<Joint2DComponent::Kind>(std::clamp(static_cast<int>(x), 0, 4));
            if (kind == JointProperty::ConnectedAnchor)
                joint->AutoConnectedAnchor = false;
            VisitJoint(*joint, property, [&](auto& field)
            {
                if constexpr (requires { field.x; })
                    field = { x, y };
                else if constexpr (std::is_same_v<std::decay_t<decltype(field)>, bool>)
                    field = x != 0.0f;
                else
                    field = x;
            });
            Changed(entityID, "Joint2DComponent");
        }

        uint64_t Joint_GetConnected(uint64_t entityID)
        {
            const auto* joint = FindComponent<Joint2DComponent>(entityID, "Joint2DComponent.ConnectedBody");
            return joint ? static_cast<uint64_t>(joint->ConnectedBody) : 0u;
        }

        void Joint_SetConnected(uint64_t entityID, uint64_t otherID)
        {
            if (auto* joint = FindComponent<Joint2DComponent>(entityID, "Joint2DComponent.ConnectedBody"))
            {
                joint->ConnectedBody = UUID(otherID);
                Changed(entityID, "Joint2DComponent.ConnectedBody");
            }
        }

        // ---- the world ----

        int32_t World_Cast(float fromX, float fromY, float toX, float toY, float radius, uint32_t mask, uint32_t triggers, ManagedHit* out, int32_t capacity)
        {
            Physics2DWorld* world = World("Physics2D");
            if (!world || !std::isfinite(fromX) || !std::isfinite(fromY) || !std::isfinite(toX) || !std::isfinite(toY))
                return 0;
            const auto hits = world->Cast({ fromX, fromY }, { toX, toY }, radius, mask, triggers != 0);
            const size_t count = std::min(hits.size(), static_cast<size_t>(std::max(capacity, 0)));
            for (size_t i = 0; i < count; ++i)
                out[i] = { hits[i].Entity, hits[i].Point, hits[i].Normal, hits[i].Fraction, 0.0f };
            return static_cast<int32_t>(hits.size());
        }

        int32_t World_Overlap(int32_t kind, float centerX, float centerY, float x, float y, float angle, uint32_t mask, uint32_t triggers, uint64_t* out, int32_t capacity)
        {
            Physics2DWorld* world = World("Physics2D");
            if (!world || !std::isfinite(centerX) || !std::isfinite(centerY) || !std::isfinite(x) || !std::isfinite(y))
                return 0;
            const auto entities = world->Overlap(static_cast<Physics2DWorld::OverlapShape>(std::clamp(kind, 0, 2)), { centerX, centerY }, { x, y }, angle, mask, triggers != 0);
            const size_t count = std::min(entities.size(), static_cast<size_t>(std::max(capacity, 0)));
            for (size_t i = 0; i < count; ++i)
                out[i] = entities[i];
            return static_cast<int32_t>(entities.size());
        }

        void World_GetGravity(glm::vec2* out)
        {
            Physics2DWorld* world = World("Physics2D.Gravity");
            *out = world ? world->GetGravity() : glm::vec2(0.0f);
        }

        void World_SetGravity(float x, float y)
        {
            if (Physics2DWorld* world = World("Physics2D.Gravity"); world && std::isfinite(x) && std::isfinite(y))
                world->SetGravity({ x, y });
        }
    }

    void RegisterPhysics2D(Coral::ManagedAssembly& assembly)
    {
        auto add = [&](const char* name, auto function) { assembly.AddInternalCall("Nox.InternalCallsPhysics2D", name, reinterpret_cast<void*>(function)); };
        add("Body_Get", &Body_Get);
        add("Body_Set", &Body_Set);
        add("Body_Apply", &Body_Apply);
        add("Body_SetPose", &Body_SetPose);
        add("Body_GetBits", &Body_GetBits);
        add("Body_SetBits", &Body_SetBits);
        add("Character_Get", &Character_Get);
        add("Character_Set", &Character_Set);
        add("Character_MoveAndSlide", &Character_MoveAndSlide);
        add("Character_GetCollision", &Character_GetCollision);
        add("Collider_Get", &Collider_Get);
        add("Collider_Set", &Collider_Set);
        add("Collider_SetPoints", &Collider_SetPoints);
        add("Joint_Get", &Joint_Get);
        add("Joint_Set", &Joint_Set);
        add("Joint_GetConnected", &Joint_GetConnected);
        add("Joint_SetConnected", &Joint_SetConnected);
        add("World_Cast", &World_Cast);
        add("World_Overlap", &World_Overlap);
        add("World_GetGravity", &World_GetGravity);
        add("World_SetGravity", &World_SetGravity);
    }
}
