// The 2D physics' joints (Joint 2D). Body A is the connected one or the world, body B this entity's (or the nearest above it).
#include "Physics2DInternal.h"

#include "NoxCore/Core/Log.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"

#include <algorithm>
#include <unordered_map>

namespace Nox
{
    using namespace Physics2DDetail;

    namespace
    {
        using Kind = Joint2DComponent::Kind;

        b2Transform FrameOn(const glm::dvec2& bodyPosition, double bodyAngle, const glm::dvec2& worldPoint, double worldAngle)
        {
            b2Transform frame;
            frame.p = ToB2(Affine2::Rotation(-bodyAngle).Vector(worldPoint - bodyPosition));
            frame.q = b2MakeRot(static_cast<float>(std::remainder(worldAngle - bodyAngle, 6.283185307179586)));
            return frame;
        }

        // What can change while the joint runs (a motor's speed, a limit): no new joint for it.
        void Tune(b2JointId joint, const Joint2DComponent& settings, float upm)
        {
            const bool spring = settings.EnableSpring, limit = settings.EnableLimit, motor = settings.EnableMotor;
            const float hertz = std::max(settings.SpringHertz, 0.0f), damping = std::max(settings.SpringDamping, 0.0f);
            const float low = std::min(settings.Limit.x, settings.Limit.y), high = std::max(settings.Limit.x, settings.Limit.y);
            const float force = std::max(settings.MaxMotorForce, 0.0f) * upm, torque = force * upm;
            const float turn = glm::radians(settings.MotorSpeed);
            switch (settings.Type)
            {
                case Kind::Pin:
                {
                    const float most = 0.99f * B2_PI;
                    b2RevoluteJoint_SetLimits(joint, std::clamp(glm::radians(low), -most, most), std::clamp(glm::radians(high), -most, most));
                    b2RevoluteJoint_EnableLimit(joint, limit);
                    b2RevoluteJoint_SetTargetMotorSpeed(joint, turn);
                    b2RevoluteJoint_SetMaxMotorTorque(joint, torque);
                    b2RevoluteJoint_EnableMotor(joint, motor);
                    b2RevoluteJoint_SetSpringHertz(joint, hertz);
                    b2RevoluteJoint_SetSpringDampingRatio(joint, damping);
                    b2RevoluteJoint_EnableSpring(joint, spring);
                    break;
                }
                case Kind::Distance:
                    // Without a spring Box2D's distance is a rod and ignores limit and motor: a rope is a spring without strength.
                    b2DistanceJoint_SetSpringHertz(joint, spring ? hertz : 0.0f);
                    b2DistanceJoint_SetSpringDampingRatio(joint, spring ? damping : 0.0f);
                    b2DistanceJoint_EnableSpring(joint, spring || limit || motor);
                    b2DistanceJoint_SetLimits(joint, std::max(low, 0.0f), std::max(high, 0.0f));
                    b2DistanceJoint_EnableLimit(joint, limit);
                    b2DistanceJoint_SetTargetMotorSpeed(joint, settings.MotorSpeed);
                    b2DistanceJoint_SetMaxMotorForce(joint, force);
                    b2DistanceJoint_EnableMotor(joint, motor);
                    break;
                case Kind::Slider:
                    b2PrismaticJoint_SetLimits(joint, low, high);
                    b2PrismaticJoint_EnableLimit(joint, limit);
                    b2PrismaticJoint_SetTargetMotorSpeed(joint, settings.MotorSpeed);
                    b2PrismaticJoint_SetMaxMotorForce(joint, force);
                    b2PrismaticJoint_EnableMotor(joint, motor);
                    b2PrismaticJoint_SetSpringHertz(joint, hertz);
                    b2PrismaticJoint_SetSpringDampingRatio(joint, damping);
                    b2PrismaticJoint_EnableSpring(joint, spring);
                    break;
                case Kind::Weld:
                    b2WeldJoint_SetLinearHertz(joint, spring ? hertz : 0.0f);
                    b2WeldJoint_SetAngularHertz(joint, spring ? hertz : 0.0f);
                    b2WeldJoint_SetLinearDampingRatio(joint, spring ? damping : 1.0f);
                    b2WeldJoint_SetAngularDampingRatio(joint, spring ? damping : 1.0f);
                    break;
                case Kind::Wheel:
                    b2WheelJoint_SetLimits(joint, low, high);
                    b2WheelJoint_EnableLimit(joint, limit);
                    b2WheelJoint_SetTargetMotorSpeed(joint, turn);
                    b2WheelJoint_SetMaxMotorTorque(joint, torque);
                    b2WheelJoint_EnableMotor(joint, motor);
                    b2WheelJoint_SetSpringHertz(joint, hertz);
                    b2WheelJoint_SetSpringDampingRatio(joint, damping);
                    b2WheelJoint_EnableSpring(joint, spring);
                    break;
            }
        }
    }

    void Physics2DWorld::UpdateJoints()
    {
        auto drop = [&](Joint& joint)
        {
            if (b2Joint_IsValid(joint.Handle))
            {
                b2Joint_WakeBodies(joint.Handle);
                b2DestroyJoint(joint.Handle);
            }
            joint.Handle = b2_nullJointId;
            if (m_Registry.valid(joint.Entity))
                if (auto* component = m_Registry.try_get<Joint2DComponent>(joint.Entity))
                    component->RuntimeJoint = b2_nullJointId;
        };
        std::erase_if(m_Joints, [&](const std::unique_ptr<Joint>& joint)
        {
            if (m_Registry.valid(joint->Entity) && m_Registry.all_of<Joint2DComponent>(joint->Entity))
                return false;
            drop(*joint);
            return true;
        });

        std::unordered_map<entt::entity, Joint*> known;
        for (const auto& joint : m_Joints)
            known[joint->Entity] = joint.get();
        for (entt::entity entity : m_Registry.view<Joint2DComponent>())
        {
            Joint*& found = known[entity];
            if (!found)
            {
                m_Joints.push_back(std::make_unique<Joint>());
                found = m_Joints.back().get();
                found->Entity = entity;
            }
            Joint& joint = *found;
            auto& settings = m_Registry.get<Joint2DComponent>(entity);

            const Body* b = IsActive(entity) ? FindBodyOf(entity) : nullptr;
            const Body* a = nullptr;
            entt::entity connected = entt::null;
            if (settings.ConnectedBody != 0)
            {
                if (const Entity other = m_Scene.GetEntityByUUID(settings.ConnectedBody); other)
                {
                    connected = other;
                    a = FindBodyOf(connected);
                }
            }
            if (!b || a == b || (settings.ConnectedBody != 0 && !a) || (b->Motion != b2_dynamicBody && (!a || a->Motion != b2_dynamicBody)))
            {
                // Nothing to hold: a body is missing, switched off, or neither of them moves by itself.
                drop(joint);
                if (IsActive(entity) && !std::exchange(joint.Warned, true))
                    NOX_CORE_WARN("Joint 2D on '{}' does nothing: it needs a dynamic Rigidbody 2D on this entity or on the connected one",
                                  m_Registry.all_of<TagComponent>(entity) ? m_Registry.get<TagComponent>(entity).Tag : std::string());
                continue;
            }

            uint64_t place = Mix(Mix(uint64_t(31), static_cast<uint64_t>(settings.Type)), static_cast<uint64_t>(settings.ConnectedBody));
            place = Mix(Mix(Mix(place, settings.Anchor), settings.ConnectedAnchor), settings.Axis);
            place = Mix(place, static_cast<uint64_t>(settings.CollideConnected) | static_cast<uint64_t>(settings.AutoConnectedAnchor) << 1);
            uint64_t tuning = Mix(uint64_t(37), static_cast<uint64_t>(settings.EnableLimit) | static_cast<uint64_t>(settings.EnableMotor) << 1 | static_cast<uint64_t>(settings.EnableSpring) << 2);
            tuning = Mix(Mix(Mix(tuning, settings.Limit), settings.MotorSpeed), settings.MaxMotorForce);
            tuning = Mix(Mix(tuning, settings.SpringHertz), settings.SpringDamping);

            const entt::entity entityA = a ? a->Entity : entt::entity{ entt::null };
            const bool placed = joint.Placed && joint.Hash == place && joint.A == entityA && joint.B == b->Entity;
            if (placed && b2Joint_IsValid(joint.Handle))
            {
                if (joint.Tuning != tuning)
                {
                    joint.Tuning = tuning;
                    Tune(joint.Handle, settings, m_UnitsPerMeter);
                    b2Joint_WakeBodies(joint.Handle);
                }
                continue;
            }
            drop(joint);
            joint.Warned = false;

            if (!placed)
            {
                // As the bodies are now is the joint's zero: angle, way and length. (The transforms may be drawn between two ticks: what
                // is measured on them is brought to where the bodies are.)
                auto toPhysics = [&](const Body& body, const glm::dvec2& point)
                {
                    const Pose drawn = PoseOf(body.Entity);
                    return body.Current.Position + Affine2::Rotation(body.Current.Angle - drawn.Angle).Vector(point - drawn.Position);
                };
                const ParentSpace above = SpaceAbove(m_Scene, m_Registry, entity);
                const Affine2 own = WorldAffine(m_Scene, m_Registry, entity);
                const glm::dvec2 anchorB = toPhysics(*b, own.Point(glm::dvec2(settings.Anchor)));
                glm::dvec2 anchorA = anchorB;
                if (!settings.AutoConnectedAnchor)
                {
                    const glm::dvec2 given(settings.ConnectedAnchor);
                    anchorA = a ? toPhysics(*a, WorldAffine(m_Scene, m_Registry, connected).Point(given)) : given;
                }
                else if (settings.Type == Kind::Distance)
                    anchorA = a ? a->Current.Position : glm::dvec2(settings.ConnectedAnchor); // (a rod between one point and itself is none)
                const double turned = b->Current.Angle - PoseOf(b->Entity).Angle;
                const glm::dvec2 axis = settings.Axis == glm::vec2(0.0f) ? glm::dvec2(1.0, 0.0) : glm::dvec2(settings.Axis);
                const double entityAngle = above.Angle + above.Sign * static_cast<double>(m_Registry.get<TransformComponent>(entity).Rotation.z) + turned;
                const bool slides = settings.Type == Kind::Slider || settings.Type == Kind::Wheel;
                const double angle = slides ? entityAngle + std::atan2(axis.y, axis.x) : 0.0;
                const Pose poseA = a ? a->Current : Pose{};
                joint.FrameA = FrameOn(poseA.Position, poseA.Angle, anchorA, angle);
                joint.FrameB = FrameOn(b->Current.Position, b->Current.Angle, anchorB, angle);
                joint.Length = static_cast<float>(glm::length(anchorB - anchorA));
                joint.Placed = true;
                joint.Hash = place;
                joint.A = entityA;
                joint.B = b->Entity;
            }

            auto base = [&](b2JointDef& definition)
            {
                definition.bodyIdA = a ? a->Handle : GroundBody();
                definition.bodyIdB = b->Handle;
                definition.localFrameA = joint.FrameA;
                definition.localFrameB = joint.FrameB;
                definition.collideConnected = settings.CollideConnected;
            };
            switch (settings.Type)
            {
                case Kind::Pin:
                {
                    b2RevoluteJointDef definition = b2DefaultRevoluteJointDef();
                    base(definition.base);
                    joint.Handle = b2CreateRevoluteJoint(m_World, &definition);
                    break;
                }
                case Kind::Distance:
                {
                    b2DistanceJointDef definition = b2DefaultDistanceJointDef();
                    base(definition.base);
                    definition.length = std::max(joint.Length, 0.005f * m_UnitsPerMeter);
                    joint.Handle = b2CreateDistanceJoint(m_World, &definition);
                    break;
                }
                case Kind::Slider:
                {
                    b2PrismaticJointDef definition = b2DefaultPrismaticJointDef();
                    base(definition.base);
                    joint.Handle = b2CreatePrismaticJoint(m_World, &definition);
                    break;
                }
                case Kind::Weld:
                {
                    b2WeldJointDef definition = b2DefaultWeldJointDef();
                    base(definition.base);
                    joint.Handle = b2CreateWeldJoint(m_World, &definition);
                    break;
                }
                case Kind::Wheel:
                {
                    b2WheelJointDef definition = b2DefaultWheelJointDef();
                    base(definition.base);
                    joint.Handle = b2CreateWheelJoint(m_World, &definition);
                    break;
                }
            }
            joint.Tuning = tuning;
            Tune(joint.Handle, settings, m_UnitsPerMeter);
            b2Joint_WakeBodies(joint.Handle);
            settings.RuntimeJoint = joint.Handle;
        }
    }
}
