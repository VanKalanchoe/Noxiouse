#include "JoltPhysics3DScene.h"
#include <NoxNet/NetPhysicsReplication.h>
#include "NoxCore/Math/Math.h"
#include "JoltUtils.h"
#include "JoltVoxelShape.h"
#include "NoxCore/Voxel/VoxelWorld.h"
#include "NoxCore/Physics/PhysicsEngine.h"
#include "NoxCore/Physics/MeshColliderGeometry.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Project/Project.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/TaperedCapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/TaperedCylinderShape.h>
#include <Jolt/Physics/Collision/Shape/PlaneShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ShapeFilter.h>
#include <Jolt/Physics/Body/BodyFilter.h>

#include <spdlog/spdlog.h>
#include <map>
#include <tuple>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <thread>
#include <set>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtx/quaternion.hpp>

// One clock for scripts and physics (Scene::AdvanceTicks drives StepTicks): the step must be the scene's tick.
static_assert(1.0f / 60.0f == Nox::Scene::TickSeconds, "JoltPhysics3DScene::c_FixedDeltaTime must equal Scene::TickSeconds");

namespace Nox {

    // Factory method implementation
    std::unique_ptr<IPhysics3DScene> IPhysics3DScene::Create(Scene* scene)
    {
        return std::make_unique<JoltPhysics3DScene>(scene);
    }

    namespace JoltBroadPhaseLayers {
        static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
        static constexpr JPH::BroadPhaseLayer MOVING(1);
        static constexpr JPH::uint NUM_LAYERS = 2;
    }

    class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface
    {
    public:
        BPLayerInterfaceImpl()
        {
            m_ObjectToBroadPhase[PhysicsLayers::NON_MOVING] = JoltBroadPhaseLayers::NON_MOVING;
            m_ObjectToBroadPhase[PhysicsLayers::MOVING]     = JoltBroadPhaseLayers::MOVING;
            m_ObjectToBroadPhase[PhysicsLayers::TRIGGER]    = JoltBroadPhaseLayers::MOVING;
            m_ObjectToBroadPhase[PhysicsLayers::CHARACTER]  = JoltBroadPhaseLayers::MOVING;
        }

        virtual JPH::uint GetNumBroadPhaseLayers() const override
        {
            return JoltBroadPhaseLayers::NUM_LAYERS;
        }

        virtual JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override
        {
            JPH_ASSERT(inLayer < PhysicsLayers::NUM_LAYERS);
            return m_ObjectToBroadPhase[inLayer];
        }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
        virtual const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override
        {
            switch ((JPH::BroadPhaseLayer::Type)inLayer)
            {
            case (JPH::BroadPhaseLayer::Type)JoltBroadPhaseLayers::NON_MOVING: return "NON_MOVING";
            case (JPH::BroadPhaseLayer::Type)JoltBroadPhaseLayers::MOVING:     return "MOVING";
            default: return "INVALID";
            }
        }
#endif

    private:
        JPH::BroadPhaseLayer m_ObjectToBroadPhase[PhysicsLayers::NUM_LAYERS];
    };

    class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter
    {
    public:
        virtual bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override
        {
            switch (inLayer1)
            {
            case PhysicsLayers::NON_MOVING:
                return inLayer2 == JoltBroadPhaseLayers::MOVING;
            case PhysicsLayers::MOVING:
            case PhysicsLayers::TRIGGER:
            case PhysicsLayers::CHARACTER:
                return true;
            default:
                return false;
            }
        }
    };

    class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter
    {
    public:
        virtual bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::ObjectLayer inLayer2) const override
        {
            switch (inLayer1)
            {
            case PhysicsLayers::NON_MOVING:
                return inLayer2 == PhysicsLayers::MOVING || inLayer2 == PhysicsLayers::CHARACTER;
            case PhysicsLayers::MOVING:
                return true;
            case PhysicsLayers::TRIGGER:
                return inLayer2 == PhysicsLayers::MOVING || inLayer2 == PhysicsLayers::CHARACTER;
            case PhysicsLayers::CHARACTER:
                return inLayer2 != PhysicsLayers::TRIGGER; // Characters trigger sensors via trigger queries
            default:
                return false;
            }
        }
    };

    namespace
    {
        // Queries: the bodies whose layer is in a mask, and triggers only when asked for.
        class QueryLayerFilter final : public JPH::ObjectLayerFilter
        {
        public:
            explicit QueryLayerFilter(uint16_t mask) : m_Mask(mask) {}
            bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer >= 16 || ((m_Mask >> layer) & 1) != 0; }

        private:
            uint16_t m_Mask;
        };
        class QueryBodyFilter final : public JPH::BodyFilter
        {
        public:
            explicit QueryBodyFilter(bool triggers) : m_Triggers(triggers) {}
            bool ShouldCollideLocked(const JPH::Body& body) const override { return m_Triggers || !body.IsSensor(); }

        private:
            bool m_Triggers;
        };
        // What a trigger senses: bodies that move and that its collision filter lets it meet.
        class TriggerBodyFilter final : public JPH::BodyFilter
        {
        public:
            TriggerBodyFilter(JPH::BodyID trigger, const JPH::CollisionGroup& group) : m_Trigger(trigger), m_Group(group) {}
            bool ShouldCollide(const JPH::BodyID& body) const override { return body != m_Trigger; }
            bool ShouldCollideLocked(const JPH::Body& body) const override
            {
                return !body.IsStatic() && !body.IsSensor() && m_Group.CanCollide(body.GetCollisionGroup());
            }

        private:
            JPH::BodyID m_Trigger;
            const JPH::CollisionGroup& m_Group;
        };
        // The bodies hit, each once, however many of its shapes or triangles are.
        class BodyOnlyCollector final : public JPH::CollideShapeCollector
        {
        public:
            void AddHit(const JPH::CollideShapeResult& hit) override
            {
                const uint32_t body = hit.mBodyID2.GetIndexAndSequenceNumber();
                if (std::find(Bodies.begin(), Bodies.end(), body) == Bodies.end())
                    Bodies.push_back(body);
            }
            std::vector<uint32_t> Bodies;
        };
    }

    struct JoltPhysics3DScene::JoltFilterData
    {
        BPLayerInterfaceImpl BPLayerInterface;
        ObjectVsBroadPhaseLayerFilterImpl ObjectVsBroadphaseFilter;
        ObjectLayerPairFilterImpl ObjectPairFilter;
    };

    JoltPhysics3DScene::JoltPhysics3DScene(Scene* scene)
        : m_Scene(scene)
    {
    }

    JoltPhysics3DScene::~JoltPhysics3DScene()
    {
        if (m_PhysicsSystem)
        {
            JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
            for (auto& [entityId, bodyId] : m_EntityToBodyMap)
            {
                if (!bodyId.IsInvalid())
                {
                    bodyInterface.RemoveBody(bodyId);
                    bodyInterface.DestroyBody(bodyId);
                }
            }
            m_EntityToBodyMap.clear();
            for (auto& [entityId, bodyId] : m_MeshColliders)
            {
                bodyInterface.RemoveBody(bodyId);
                bodyInterface.DestroyBody(bodyId);
            }
            m_MeshColliders.clear();
            for (auto& [owner, chunks] : m_VoxelColliders)
                for (auto& [chunk, bodyId] : chunks)
                {
                    bodyInterface.RemoveBody(bodyId);
                    bodyInterface.DestroyBody(bodyId);
                }
            m_VoxelColliders.clear();
            m_BodyPoses.clear();
            m_EntityToCharacterMap.clear();
            m_BodyToEntityMap.clear();
        }
    }

    // KHR_physics_rigid_bodies' collision filters and the pairs of jointed bodies that do not collide (CollisionFilter3DComponent,
    // PhysicsJoint3DComponent::EnableCollision), as Jolt's group filter: a body's group is its filter (0: none), its sub group the body.
    class NoxCollisionGroupFilter final : public JPH::GroupFilter
    {
    public:
        struct Filter
        {
            std::vector<std::string> Systems, CollideWith, NotCollideWith;
        };
        std::vector<Filter> Filters; // group g uses Filters[g - 1]
        std::set<std::pair<uint32_t, uint32_t>> Apart; // sub groups (bodies), smaller first

        bool CanCollide(const JPH::CollisionGroup& a, const JPH::CollisionGroup& b) const override
        {
            const uint32_t first = std::min(a.GetSubGroupID(), b.GetSubGroupID()), second = std::max(a.GetSubGroupID(), b.GetSubGroupID());
            if (Apart.contains({ first, second }))
                return false;
            return Allows(a.GetGroupID(), b.GetGroupID()) && Allows(b.GetGroupID(), a.GetGroupID());
        }

        // A collides with B (the spec): A's systems are among B's CollideWith when B has that list (which then lets nothing else in, a
        // body in no system included), and not all among B's NotCollideWith (which never excludes a body in no system).
        bool Allows(uint32_t groupA, uint32_t groupB) const
        {
            if (groupB == 0 || groupB > Filters.size())
                return true;
            static const std::vector<std::string> none;
            const std::vector<std::string>& systems = groupA != 0 && groupA <= Filters.size() ? Filters[groupA - 1].Systems : none;
            const Filter& b = Filters[groupB - 1];
            auto within = [&](const std::vector<std::string>& list)
            {
                return std::all_of(systems.begin(), systems.end(), [&](const std::string& system) { return std::find(list.begin(), list.end(), system) != list.end(); });
            };
            if (!b.CollideWith.empty() && (systems.empty() || !within(b.CollideWith)))
                return false;
            if (!b.NotCollideWith.empty() && !systems.empty() && within(b.NotCollideWith))
                return false;
            return true;
        }
    };

    void JoltPhysics3DScene::Init()
    {
        // Jolt first: its objects (the group filter is a JPH::GroupFilter) allocate through JPH::Allocate, which is null until
        // PhysicsEngine::Init registers the allocator.
        PhysicsEngine::Init();
        m_GroupFilter = new NoxCollisionGroupFilter();

        m_TempAllocator = std::make_unique<JPH::TempAllocatorImpl>(10 * 1024 * 1024);
        m_JobSystem = std::make_unique<NoxJoltJobSystem>(1024, 128);
        m_FilterData = std::make_unique<JoltFilterData>();

        constexpr JPH::uint cMaxBodies = 10240;
        constexpr JPH::uint cNumBodyMutexes = 0; // default auto-detect
        constexpr JPH::uint cMaxBodyPairs = 10240;
        constexpr JPH::uint cMaxContactConstraints = 10240;

        m_PhysicsSystem = std::make_unique<JPH::PhysicsSystem>();
        m_PhysicsSystem->Init(
            cMaxBodies,
            cNumBodyMutexes,
            cMaxBodyPairs,
            cMaxContactConstraints,
            m_FilterData->BPLayerInterface,
            m_FilterData->ObjectVsBroadphaseFilter,
            m_FilterData->ObjectPairFilter
        );

        m_PhysicsSystem->SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f)); // Jolt's own native unit (meters/s^2): not a world-unit value, untouched
        m_RollingResistance = std::make_unique<JoltRollingResistance>();
        m_ContactEvents = std::make_unique<JoltContactEvents>(m_RollingResistance.get());
        m_PhysicsSystem->SetContactListener(m_ContactEvents.get());
        m_PhysicsSystem->SetSimShapeFilter(m_ContactEvents.get());

        // Create bodies for all entities currently possessing RigidBody3DComponent
        if (m_Scene)
        {
            auto view = m_Scene->GetRegistry().view<RigidBody3DComponent, TransformComponent>();
            for (auto entityID : view)
            {
                Entity entity{ entityID, m_Scene };
                CreateBody(entity);
            }

            for (auto entityID : m_Scene->GetRegistry().view<CharacterController3DComponent, TransformComponent>())
                CreateCharacter(Entity{ entityID, m_Scene });
        }

        OptimizeBroadPhase();
        SPDLOG_INFO("JoltPhysics3DScene initialized successfully.");
    }

    void JoltPhysics3DScene::OptimizeBroadPhase()
    {
        if (m_PhysicsSystem)
            m_PhysicsSystem->OptimizeBroadPhase();
    }

    namespace
    {
        // An entity's world position, rotation and scale: its WorldTransformComponent's when it has one, its own transform otherwise.
        struct WorldPose
        {
            glm::dvec3 Position;
            glm::quat Rotation;
            glm::vec3 Scale;
        };
        WorldPose WorldPoseOf(Entity entity)
        {
            const auto& transform = entity.GetComponent<TransformComponent>();
            WorldPose pose{ transform.Translation, glm::quat(transform.Rotation), transform.Scale };
            if (entity.HasComponent<WorldTransformComponent>())
            {
                const auto& world = entity.GetComponent<WorldTransformComponent>();
                pose.Position = world.GetPosition();
                pose.Scale = glm::vec3(
                    glm::length(glm::vec3(world.WorldMatrix[0])),
                    glm::length(glm::vec3(world.WorldMatrix[1])),
                    glm::length(glm::vec3(world.WorldMatrix[2]))
                );
                if (pose.Scale.x > 1e-5f && pose.Scale.y > 1e-5f && pose.Scale.z > 1e-5f)
                {
                    glm::mat3 rotMat(
                        glm::vec3(world.WorldMatrix[0]) / pose.Scale.x,
                        glm::vec3(world.WorldMatrix[1]) / pose.Scale.y,
                        glm::vec3(world.WorldMatrix[2]) / pose.Scale.z
                    );
                    pose.Rotation = glm::quat_cast(rotMat);
                }
            }
            return pose;
        }

        // What a body's collider says about its surface; RollingRadius in Jolt units (the sphere's or capsule's radius, what it rolls on).
        struct ColliderSurface
        {
            float Friction = 0.5f;
            float Restitution = 0.0f;
            float RollingResistance = 0.0f;
            float RollingRadius = 0.0f;
        };

        // The entity's collider component as a Jolt shape: its size times the entity's world scale, moved by its Offset. Collider sizes
        // are world-unit lengths (the component fields); Jolt wants its own native unit (nativePerWorld). Null without a collider.
        // `dynamic`: the body moves under forces (triangle meshes and unbounded planes have no mass: a mesh takes its hull there).
        // `meshShape`: a mesh collider's unscaled native shape (JoltPhysics3DScene::MeshColliderShape, cached per mesh).
        JPH::Ref<JPH::Shape> ColliderShapeOf(Entity entity, const glm::vec3& worldScale, float nativePerWorld, bool dynamic,
                                             const std::function<JPH::Ref<JPH::Shape>(const MeshCollider3DComponent&, bool)>& meshShape,
                                             ColliderSurface& surface)
        {
            JPH::Ref<JPH::Shape> shape;
            glm::vec3 offset(0.0f);
            if (entity.HasComponent<VoxelPieceComponent>())
            {
                // A falling voxel piece (VX8): its boxes as one compound -- its exact shape.
                const auto& piece = entity.GetComponent<VoxelPieceComponent>();
                // (Boxes of one size share one shape: a tree has thousands, most of them a few voxels.)
                JPH::StaticCompoundShapeSettings compound;
                compound.mSubShapes.reserve(piece.Boxes.size());
                std::map<std::tuple<float, float, float, bool>, JPH::RefConst<JPH::Shape>> shapes;
                for (const VoxelPieceComponent::Box& box : piece.Boxes)
                {
                    const glm::vec3 half = glm::max(box.HalfExtents * worldScale, glm::vec3(0.001f)) * nativePerWorld;
                    const float convexRadius = std::min(JPH::cDefaultConvexRadius, 0.5f * std::min({ half.x, half.y, half.z }));
                    JPH::RefConst<JPH::Shape>& boxShape = shapes[{ half.x, half.y, half.z, box.Leaves }];
                    if (!boxShape)
                        boxShape = JPH::BoxShapeSettings(JoltUtils::ToJolt(half), convexRadius, box.Leaves ? JoltContactEvents::PieceLeaves() : nullptr).Create().Get();
                    compound.AddShape(JoltUtils::ToJolt(box.Center * worldScale * nativePerWorld), JPH::Quat::sIdentity(), boxShape);
                }
                if (!piece.Boxes.empty())
                {
                    JPH::Shape::ShapeResult result = compound.Create();
                    if (!result.HasError())
                        shape = result.Get();
                }
                surface.Friction = piece.Friction;
                surface.Restitution = 0.1f;
            }
            else if (entity.HasComponent<BoxCollider3DComponent>())
            {
                const auto& box = entity.GetComponent<BoxCollider3DComponent>();
                const glm::vec3 halfExtents = glm::max(box.HalfExtents * worldScale, glm::vec3(0.001f)) * nativePerWorld;
                shape = JPH::BoxShapeSettings(JoltUtils::ToJolt(halfExtents)).Create().Get();
                offset = box.Offset;
                surface.Friction = box.Friction;
                surface.Restitution = box.Restitution;
            }
            else if (entity.HasComponent<SphereCollider3DComponent>())
            {
                const auto& sphere = entity.GetComponent<SphereCollider3DComponent>();
                const float radius = std::max(sphere.Radius * std::max(worldScale.x, std::max(worldScale.y, worldScale.z)), 0.001f) * nativePerWorld;
                shape = JPH::SphereShapeSettings(radius).Create().Get();
                offset = sphere.Offset;
                surface.Friction = sphere.Friction;
                surface.Restitution = sphere.Restitution;
                surface.RollingResistance = sphere.RollingResistance;
                surface.RollingRadius = radius;
            }
            else if (entity.HasComponent<CapsuleCollider3DComponent>())
            {
                const auto& capsule = entity.GetComponent<CapsuleCollider3DComponent>();
                const float halfHeight = std::max(capsule.HalfHeight * worldScale.y, 0.001f) * nativePerWorld;
                const float radius = std::max(capsule.Radius * std::max(worldScale.x, worldScale.z), 0.001f) * nativePerWorld;
                const float bottom = std::max(capsule.BottomRadius * std::max(worldScale.x, worldScale.z), 0.001f) * nativePerWorld;
                if (capsule.BottomRadius > 0.0f && std::abs(bottom - radius) > 1e-5f)
                    shape = JPH::TaperedCapsuleShapeSettings(halfHeight, radius, bottom).Create().Get();
                else
                    shape = JPH::CapsuleShapeSettings(halfHeight, radius).Create().Get();
                offset = capsule.Offset;
                surface.Friction = capsule.Friction;
                surface.Restitution = capsule.Restitution;
                surface.RollingResistance = capsule.RollingResistance;
                surface.RollingRadius = radius;
            }
            else if (entity.HasComponent<CylinderCollider3DComponent>())
            {
                const auto& cylinder = entity.GetComponent<CylinderCollider3DComponent>();
                const float halfHeight = std::max(cylinder.HalfHeight * worldScale.y, 0.001f) * nativePerWorld;
                const float horizontal = std::max(worldScale.x, worldScale.z) * nativePerWorld;
                const float top = std::max(cylinder.Radius * horizontal, 0.0f);
                const float bottom = cylinder.BottomRadius > 0.0f ? cylinder.BottomRadius * horizontal : top;
                // The convex radius rounds the edges: no more than the smallest dimension allows.
                const float convexRadius = std::min({ JPH::cDefaultConvexRadius, halfHeight, std::max(std::min(top, bottom), 0.0f) });
                if (std::abs(top - bottom) > 1e-5f)
                    shape = JPH::TaperedCylinderShapeSettings(halfHeight, top, bottom, convexRadius).Create().Get();
                else
                    shape = JPH::CylinderShapeSettings(halfHeight, std::max(top, 0.001f), convexRadius).Create().Get();
                offset = cylinder.Offset;
                surface.Friction = cylinder.Friction;
                surface.Restitution = cylinder.Restitution;
            }
            else if (entity.HasComponent<PlaneCollider3DComponent>())
            {
                const auto& plane = entity.GetComponent<PlaneCollider3DComponent>();
                if (plane.HalfSize.x > 0.0f && plane.HalfSize.y > 0.0f)
                {
                    // A finite plane: a slab one convex radius thick under the surface.
                    const glm::vec3 halfExtents(plane.HalfSize.x * worldScale.x * nativePerWorld, JPH::cDefaultConvexRadius,
                                                plane.HalfSize.y * worldScale.z * nativePerWorld);
                    JPH::BoxShapeSettings slab(JoltUtils::ToJolt(halfExtents), 0.5f * JPH::cDefaultConvexRadius);
                    shape = JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0.0f, -JPH::cDefaultConvexRadius, 0.0f), JPH::Quat::sIdentity(), slab.Create().Get()).Create().Get();
                }
                else if (!dynamic)
                {
                    shape = JPH::PlaneShapeSettings(JPH::Plane(JPH::Vec3::sAxisY(), 0.0f)).Create().Get();
                }
                else
                {
                    SPDLOG_WARN("Entity {}: an unbounded plane collider cannot move (give it a Half Size, or a static body)", static_cast<uint32_t>(entity));
                }
                offset = plane.Offset;
                surface.Friction = plane.Friction;
                surface.Restitution = plane.Restitution;
            }
            else if (entity.HasComponent<MeshCollider3DComponent>())
            {
                const auto& mesh = entity.GetComponent<MeshCollider3DComponent>();
                if (JPH::Ref<JPH::Shape> base = meshShape(mesh, mesh.Convex || dynamic))
                {
                    shape = worldScale == glm::vec3(1.0f) ? base : JPH::ScaledShapeSettings(base, JoltUtils::ToJolt(worldScale)).Create().Get();
                    surface.Friction = mesh.Friction;
                    surface.Restitution = mesh.Restitution;
                }
            }
            if (shape && offset != glm::vec3(0.0f))
                shape = JPH::RotatedTranslatedShapeSettings(JoltUtils::ToJolt(offset * nativePerWorld), JPH::Quat::sIdentity(), shape).Create().Get();
            return shape;
        }
    }

    void JoltPhysics3DScene::CreateBody(Entity entity)
    {
        // Switched off (the entity or one above it: InactiveComponent): no body until it is switched on (Scene::RefreshActiveTree).
        if (!m_PhysicsSystem || !entity || entity.HasComponent<InactiveInHierarchyComponent>())
            return;

        auto& rb = entity.GetComponent<RigidBody3DComponent>();
        const float nativePerWorld = PhysicsScale();
        const WorldPose pose = WorldPoseOf(entity);
        const glm::dvec3 worldPos = pose.Position;
        const glm::quat worldRot = pose.Rotation;
        const glm::vec3 worldScale = pose.Scale;

        // The entity's own collider, then the colliders of descendants without a body of their own: they are part of this body (a
        // compound, as Godot's collision shapes under a body and Unreal's attached shape components), each where it stands relative
        // to the body. KHR_physics_rigid_bodies places shapes the same way (a rotated or offset shape sits on a child node).
        const bool dynamic = rb.Type == RigidBody3DComponent::BodyType::Dynamic;
        auto meshShape = [this](const MeshCollider3DComponent& collider, bool convex) { return MeshColliderShape(collider, convex); };
        ColliderSurface surface;
        JPH::Ref<JPH::Shape> shape = ColliderShapeOf(entity, worldScale, nativePerWorld, dynamic, meshShape, surface);
        struct Part
        {
            JPH::Ref<JPH::Shape> Shape;
            glm::vec3 Position; // native units, in the body's frame
            glm::quat Rotation;
        };
        std::vector<Part> parts;
        if (m_Scene && entity.HasComponent<RelationshipComponent>())
        {
            const glm::quat toBody = glm::inverse(worldRot);
            std::vector<UUID> pending = entity.GetComponent<RelationshipComponent>().Children;
            while (!pending.empty())
            {
                Entity child = m_Scene->GetEntityByUUID(pending.back());
                pending.pop_back();
                if (!child || child.HasComponent<RigidBody3DComponent>() || child.HasComponent<InactiveInHierarchyComponent>())
                    continue; // a body of its own takes its subtree; a switched-off one is out of it
                const WorldPose childPose = WorldPoseOf(child);
                ColliderSurface childSurface;
                if (JPH::Ref<JPH::Shape> childShape = ColliderShapeOf(child, childPose.Scale, nativePerWorld, dynamic, meshShape, childSurface))
                {
                    if (!shape && parts.empty())
                        surface = childSurface; // the body's surface: its own collider's, else its first part's
                    parts.push_back({ childShape, glm::vec3(toBody * glm::vec3(childPose.Position - worldPos)) * nativePerWorld,
                                      toBody * childPose.Rotation });
                }
                if (child.HasComponent<RelationshipComponent>())
                {
                    const std::vector<UUID>& children = child.GetComponent<RelationshipComponent>().Children;
                    pending.insert(pending.end(), children.begin(), children.end());
                }
            }
        }
        if (!parts.empty())
        {
            JPH::StaticCompoundShapeSettings compound;
            if (shape)
                compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), shape);
            for (const Part& part : parts)
                compound.AddShape(JoltUtils::ToJolt(part.Position), JoltUtils::ToJolt(part.Rotation), part.Shape);
            JPH::Shape::ShapeResult result = compound.Create();
            if (result.HasError())
                SPDLOG_ERROR("Compound collider for entity {}: {}", static_cast<uint32_t>(entity), result.GetError().c_str());
            else
                shape = result.Get();
            surface.RollingRadius = 0.0f; // several shapes: no one radius it rolls on
        }
        if (!shape)
        {
            // Default fallback shape: 1x1x1 unit box
            glm::vec3 halfExtents = ToNative(glm::max(0.5f * worldScale, glm::vec3(0.001f)));
            JPH::BoxShapeSettings shapeSettings(JoltUtils::ToJolt(halfExtents));
            shape = shapeSettings.Create().Get();
        }

        // Motion type & Layer resolution
        JPH::EMotionType motionType = JPH::EMotionType::Dynamic;
        JPH::ObjectLayer objectLayer = rb.Layer;

        const float friction = surface.Friction;
        const float restitution = surface.Restitution;
        const float rollingResistance = surface.RollingResistance;
        const float rollingRadius = surface.RollingRadius;

        // A network client's copy of a server entity: a kinematic one follows the replicated transform; a dynamic one is simulated here
        // too and pulled toward the server's state (SetBodyReplicationTarget, NET5).
        if (rb.Type == RigidBody3DComponent::BodyType::Static)
        {
            motionType = JPH::EMotionType::Static;
            objectLayer = PhysicsLayers::NON_MOVING;
        }
        else if (rb.Type == RigidBody3DComponent::BodyType::Kinematic)
        {
            motionType = JPH::EMotionType::Kinematic;
            if (objectLayer == PhysicsLayers::NON_MOVING)
                objectLayer = PhysicsLayers::MOVING;
        }
        else
        {
            if (objectLayer == PhysicsLayers::NON_MOVING)
                objectLayer = PhysicsLayers::MOVING;
        }
        if (rb.IsSensor) // (however it moves: what queries find triggers by)
            objectLayer = PhysicsLayers::TRIGGER;

        JPH::BodyCreationSettings bodySettings(
            shape,
            JoltUtils::ToJoltPosition(ToNative(worldPos)),
            JoltUtils::ToJolt(worldRot),
            motionType,
            objectLayer
        );

        bodySettings.mFriction = friction;
        bodySettings.mRestitution = restitution;
        bodySettings.mLinearDamping = rb.LinearDamping;
        bodySettings.mAngularDamping = rb.AngularDamping;
        bodySettings.mGravityFactor = rb.GravityFactor;
        bodySettings.mAllowSleeping = rb.AllowSleeping;
        bodySettings.mIsSensor = rb.IsSensor;
        bodySettings.mMotionQuality = (rb.Quality == RigidBody3DComponent::MotionQuality::LinearCast)
            ? JPH::EMotionQuality::LinearCast
            : JPH::EMotionQuality::Discrete;

        bodySettings.mUserData = static_cast<uint64_t>(static_cast<uint32_t>(entity));

        // The collision group: the filter of the body (its own, else one of its colliders'), and the body itself (joints keep pairs apart).
        uint32_t filterGroup = 0;
        const CollisionFilter3DComponent* filter = entity.HasComponent<CollisionFilter3DComponent>() ? &entity.GetComponent<CollisionFilter3DComponent>() : nullptr;
        if (!filter && m_Scene && entity.HasComponent<RelationshipComponent>())
        {
            for (UUID childID : entity.GetComponent<RelationshipComponent>().Children)
            {
                Entity child = m_Scene->GetEntityByUUID(childID);
                if (child && !child.HasComponent<RigidBody3DComponent>() && child.HasComponent<CollisionFilter3DComponent>())
                {
                    filter = &child.GetComponent<CollisionFilter3DComponent>();
                    break;
                }
            }
        }
        auto* groups = static_cast<NoxCollisionGroupFilter*>(m_GroupFilter.GetPtr());
        if (filter)
        {
            groups->Filters.push_back({ filter->Systems, filter->CollideWith, filter->NotCollideWith });
            filterGroup = static_cast<uint32_t>(groups->Filters.size());
        }
        const uint32_t serial = m_NextBodySerial++;
        m_BodySerials[static_cast<uint32_t>(entity)] = serial;
        bodySettings.mCollisionGroup = JPH::CollisionGroup(m_GroupFilter, filterGroup, serial);

        // rb.Mass is the body's mass (kg), independent of the shape's native-unit volume: set it directly instead of through density
        // (mDensity x volume), so a collider's mass no longer changes when the world unit -- and so the native geometry's size --
        // changes (U6). CalculateInertia takes only the mass from here and works out the inertia tensor from the shape and it.
        // 0: from the volume instead, at Jolt's density of water (Unreal's default physical material is the same 1 g/cm^3); the
        // native unit is meters, so that is the real-world mass. What glTF physics (KHR_physics_rigid_bodies) asks when it gives none.
        if (rb.Mass > 0.0f)
        {
            bodySettings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            bodySettings.mMassPropertiesOverride.mMass = rb.Mass;
        }

        JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        JPH::Body* body = bodyInterface.CreateBody(bodySettings);
        if (!body)
        {
            SPDLOG_ERROR("Failed to create Jolt body for entity {}", static_cast<uint32_t>(entity));
            return;
        }

        bodyInterface.AddBody(body->GetID(), (motionType == JPH::EMotionType::Static) ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
        if (motionType == JPH::EMotionType::Dynamic && rollingResistance > 0.0f && rollingRadius > 0.0f)
            m_RollingResistance->Track(body->GetID(), rollingResistance, rollingRadius);

        uint32_t bodyIdVal = body->GetID().GetIndexAndSequenceNumber();
        rb.RuntimeBodyID = bodyIdVal;

        uint32_t entIdVal = static_cast<uint32_t>(entity);
        m_EntityToBodyMap[entIdVal] = body->GetID();
        m_BodyToEntityMap[bodyIdVal] = entity;
        // Kinematic: moved by its transform (a script, an animation, the network), pushing what is in its way -- Unreal's movable
        // kinematic bodies. (Its transform used to be overwritten by its unmoving body each step.)
        if (motionType == JPH::EMotionType::Kinematic)
            m_FollowTransform.insert(entIdVal);
        if (rb.IsSensor)
            m_Triggers.insert(entIdVal);
        // (a script: its OnCollisionEnter / Exit)
        if (entity.HasComponent<ImpactSoundComponent>() || entity.HasComponent<ScriptComponent>())
            m_ContactEvents->SetReporting(body->GetID(), true);
        if (entity.HasComponent<VoxelPieceComponent>())
            m_ContactEvents->SetThroughLeaves(body->GetID(), true); // (a felled tree does not hang in the next one's crown)
    }

    JPH::Ref<JPH::Shape> JoltPhysics3DScene::MeshColliderShape(const MeshCollider3DComponent& collider, bool convex)
    {
        const std::string key = std::to_string(static_cast<uint64_t>(collider.Mesh)) + ':' + std::to_string(collider.SubmeshIndex) + ':' +
                                std::to_string(collider.SubmeshCount) + (convex ? ":hull" : ":mesh");
        if (const auto found = m_MeshShapes.find(key); found != m_MeshShapes.end())
            return found->second;
        JPH::Ref<JPH::Shape>& shape = m_MeshShapes[key]; // a mesh that cannot be read is not tried again this session

        // The same triangles the editor draws (MeshColliderGeometry), in native units.
        std::vector<glm::vec3> positions;
        std::vector<uint32_t> indices;
        std::vector<uint32_t> submeshes;
        if (!ReadMeshColliderTriangles(collider, positions, indices, &submeshes))
            return shape;
        const float nativePerWorld = PhysicsScale();
        JPH::VertexList vertices;
        vertices.reserve(positions.size());
        for (const glm::vec3& position : positions)
            vertices.push_back(JPH::Float3(position.x * nativePerWorld, position.y * nativePerWorld, position.z * nativePerWorld));
        // Each triangle's material index: its submesh's place in this shape's material list (the submeshes it holds, in order).
        JPH::IndexedTriangleList triangles;
        triangles.reserve(indices.size() / 3);
        JPH::PhysicsMaterialList materials;
        std::unordered_map<uint32_t, uint32_t> materialIndex;
        for (size_t i = 0; i + 2 < indices.size(); i += 3)
        {
            const uint32_t submesh = i / 3 < submeshes.size() ? submeshes[i / 3] : 0;
            auto [found, inserted] = materialIndex.try_emplace(submesh, static_cast<uint32_t>(materials.size()));
            if (inserted)
                materials.push_back(SubmeshMaterial(submesh));
            triangles.push_back(JPH::IndexedTriangle(indices[i], indices[i + 1], indices[i + 2], found->second));
        }
        if (triangles.empty())
            return shape;

        JPH::Shape::ShapeResult result;
        if (convex)
        {
            JPH::Array<JPH::Vec3> points;
            points.reserve(vertices.size());
            for (const JPH::Float3& vertex : vertices)
                points.push_back(JPH::Vec3(vertex));
            result = JPH::ConvexHullShapeSettings(points).Create();
        }
        else
        {
            result = JPH::MeshShapeSettings(std::move(vertices), std::move(triangles), std::move(materials)).Create();
        }
        if (result.HasError())
            SPDLOG_ERROR("Mesh collider of asset {}: {}", static_cast<uint64_t>(collider.Mesh), result.GetError().c_str());
        else
            shape = result.Get();
        return shape;
    }

    const JPH::PhysicsMaterial* JoltPhysics3DScene::SubmeshMaterial(uint32_t submesh)
    {
        while (m_SubmeshMaterials.size() <= submesh)
        {
            JPH::Ref<JPH::PhysicsMaterial> material = new JPH::PhysicsMaterial();
            m_SubmeshOfMaterial[material.GetPtr()] = static_cast<uint32_t>(m_SubmeshMaterials.size());
            m_SubmeshMaterials.push_back(material);
        }
        return m_SubmeshMaterials[submesh].GetPtr();
    }

    JPH::BodyID JoltPhysics3DScene::BodyAtOrAbove(Entity entity) const
    {
        for (int depth = 0; entity && depth < 256; ++depth, entity = entity.GetParent())
        {
            if (const auto found = m_EntityToBodyMap.find(static_cast<uint32_t>(entity)); found != m_EntityToBodyMap.end())
                return found->second;
        }
        return JPH::BodyID();
    }

    void JoltPhysics3DScene::RemoveConstraints()
    {
        for (JPH::Ref<JPH::Constraint>& constraint : m_Constraints)
            m_PhysicsSystem->RemoveConstraint(constraint);
        m_Constraints.clear();
        static_cast<NoxCollisionGroupFilter*>(m_GroupFilter.GetPtr())->Apart.clear();
        m_ConstraintsDirty = true;
    }

    void JoltPhysics3DScene::RebuildConstraints()
    {
        RemoveConstraints();
        m_ConstraintsDirty = false;
        if (!m_Scene)
            return;
        auto* groups = static_cast<NoxCollisionGroupFilter*>(m_GroupFilter.GetPtr());
        JPH::BodyInterface& bodies = m_PhysicsSystem->GetBodyInterface();
        auto view = m_Scene->GetRegistry().view<PhysicsJoint3DComponent>();
        for (auto handle : view)
        {
            Entity entity{ handle, m_Scene };
            const PhysicsJoint3DComponent& joint = view.get<PhysicsJoint3DComponent>(handle);
            Entity connected = joint.ConnectedEntity != 0 ? m_Scene->GetEntityByUUID(joint.ConnectedEntity) : Entity();
            const JPH::BodyID first = BodyAtOrAbove(entity);
            const JPH::BodyID second = connected ? BodyAtOrAbove(connected) : JPH::BodyID();
            if (first.IsInvalid() || first == second)
                continue;

            // The frames: this entity's and the connected one's (the world: where this entity stands), in world space (native units).
            const WorldPose pose1 = WorldPoseOf(entity);
            const WorldPose pose2 = connected ? WorldPoseOf(connected) : pose1;
            JPH::SixDOFConstraintSettings settings;
            settings.mSpace = JPH::EConstraintSpace::WorldSpace;
            settings.mPosition1 = JoltUtils::ToJoltPosition(ToNative(pose1.Position));
            settings.mAxisX1 = JoltUtils::ToJolt(pose1.Rotation * glm::vec3(1, 0, 0));
            settings.mAxisY1 = JoltUtils::ToJolt(pose1.Rotation * glm::vec3(0, 1, 0));
            settings.mPosition2 = JoltUtils::ToJoltPosition(ToNative(pose2.Position));
            settings.mAxisX2 = JoltUtils::ToJolt(pose2.Rotation * glm::vec3(1, 0, 0));
            settings.mAxisY2 = JoltUtils::ToJolt(pose2.Rotation * glm::vec3(0, 1, 0));
            for (int axis = 0; axis < 6; ++axis)
            {
                const auto jointAxis = static_cast<JPH::SixDOFConstraintSettings::EAxis>(axis);
                const float toNative = axis < 3 ? PhysicsScale() : 1.0f; // translation in world units, rotation in radians
                switch (joint.Axes[axis])
                {
                case PhysicsJoint3DComponent::Motion::Locked: settings.MakeFixedAxis(jointAxis); break;
                case PhysicsJoint3DComponent::Motion::Limited: settings.SetLimitedAxis(jointAxis, joint.Min[axis] * toNative, joint.Max[axis] * toNative); break;
                default: settings.MakeFreeAxis(jointAxis); break;
                }
                if (axis < 3 && joint.LimitStiffness[axis] > 0.0f)
                    settings.mLimitsSpringSettings[axis] = JPH::SpringSettings(JPH::ESpringMode::StiffnessAndDamping, joint.LimitStiffness[axis], joint.LimitDamping[axis]);
                const PhysicsJoint3DComponent::Drive& drive = joint.Drives[axis];
                if (drive.Enabled)
                {
                    const float limit = drive.MaxForce > 0.0f ? drive.MaxForce : FLT_MAX;
                    settings.mMotorSettings[axis] = JPH::MotorSettings(JPH::ESpringMode::StiffnessAndDamping, drive.Stiffness, drive.Damping, limit, limit);
                }
            }

            JPH::TwoBodyConstraint* constraint = bodies.CreateConstraint(&settings, first, second);
            if (!constraint)
                continue;
            auto* sixDOF = static_cast<JPH::SixDOFConstraint*>(constraint);
            // Drives: a position target with a spring (stiffness), else the velocity.
            JPH::Vec3 position = JPH::Vec3::sZero(), velocity = JPH::Vec3::sZero(), angularVelocity = JPH::Vec3::sZero();
            glm::vec3 angles(0.0f);
            for (int axis = 0; axis < 6; ++axis)
            {
                const PhysicsJoint3DComponent::Drive& drive = joint.Drives[axis];
                if (!drive.Enabled)
                    continue;
                const auto jointAxis = static_cast<JPH::SixDOFConstraintSettings::EAxis>(axis);
                sixDOF->SetMotorState(jointAxis, drive.Stiffness > 0.0f ? JPH::EMotorState::Position : JPH::EMotorState::Velocity);
                if (axis < 3)
                {
                    position.SetComponent(axis, drive.PositionTarget * PhysicsScale());
                    velocity.SetComponent(axis, drive.VelocityTarget * PhysicsScale());
                }
                else
                {
                    angles[axis - 3] = drive.PositionTarget;
                    angularVelocity.SetComponent(axis - 3, drive.VelocityTarget);
                }
            }
            sixDOF->SetTargetPositionCS(position);
            sixDOF->SetTargetVelocityCS(velocity);
            sixDOF->SetTargetAngularVelocityCS(angularVelocity);
            sixDOF->SetTargetOrientationCS(JoltUtils::ToJolt(glm::quat(angles)));
            m_PhysicsSystem->AddConstraint(constraint);
            bodies.ActivateConstraint(constraint);
            m_Constraints.emplace_back(constraint);

            if (!joint.EnableCollision && !second.IsInvalid())
            {
                const auto serialOf = [&](JPH::BodyID body) -> uint32_t
                {
                    const auto found = m_BodyToEntityMap.find(body.GetIndexAndSequenceNumber());
                    if (found == m_BodyToEntityMap.end())
                        return 0;
                    const auto serial = m_BodySerials.find(static_cast<uint32_t>(found->second));
                    return serial != m_BodySerials.end() ? serial->second : 0;
                };
                const uint32_t a = serialOf(first), b = serialOf(second);
                if (a && b)
                    groups->Apart.insert({ std::min(a, b), std::max(a, b) });
            }
        }
    }

    void JoltPhysics3DScene::DestroyBody(Entity entity)
    {
        if (!m_PhysicsSystem || !entity)
            return;
        // Constraints keep pointers to their bodies: they go first, and are made again before the next step.
        if (m_EntityToBodyMap.contains(static_cast<uint32_t>(entity)) && !m_Constraints.empty())
            RemoveConstraints();

        uint32_t entIdVal = static_cast<uint32_t>(entity);
        m_SuspendedGravity.erase(entIdVal);
        auto it = m_EntityToBodyMap.find(entIdVal);
        if (it != m_EntityToBodyMap.end())
        {
            JPH::BodyID bodyId = it->second;
            if (!bodyId.IsInvalid())
            {
                std::vector<JPH::BodyID> touching;
                m_ContactEvents->TakeTouching(bodyId, touching);
                for (JPH::BodyID other : touching)
                    if (const auto found = m_BodyToEntityMap.find(other.GetIndexAndSequenceNumber()); found != m_BodyToEntityMap.end())
                        m_DestroyedEnds.emplace_back(entity.GetUUID(), found->second.GetUUID());

                JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
                bodyInterface.RemoveBody(bodyId);
                bodyInterface.DestroyBody(bodyId);
                m_RollingResistance->Untrack(bodyId);
                m_ContactEvents->SetReporting(bodyId, false);
                m_ContactEvents->SetThroughLeaves(bodyId, false);

                m_BodyToEntityMap.erase(bodyId.GetIndexAndSequenceNumber());
            }
            m_EntityToBodyMap.erase(it);
            m_Triggers.erase(entIdVal);
            m_BodyPoses.erase(entIdVal);
            m_FollowTransform.erase(entIdVal);
            m_ReplicationTargets.erase(entIdVal);
        }

        if (entity.HasComponent<RigidBody3DComponent>())
            entity.GetComponent<RigidBody3DComponent>().RuntimeBodyID = 0xFFFFFFFF;
    }

    void JoltPhysics3DScene::SetMeshCollider(Entity entity, std::span<const glm::vec3> positions, std::span<const uint32_t> indices,
                                             float friction, float restitution)
    {
        RemoveMeshCollider(entity);
        if (!m_PhysicsSystem || !entity || positions.empty() || indices.size() < 3)
            return;

        // The entity's rotation and scale are baked into the vertices, the body stands at its position (double precision: the vertices
        // stay small, so they keep their precision far from the world's origin). From its local transform, current even when the
        // entity was made or moved this frame (before propagation ran).
        glm::dmat4 world = entity.GetComponent<TransformComponent>().GetTransform();
        if (m_Scene && entity.HasComponent<RelationshipComponent>())
        {
            if (Entity parent = m_Scene->GetEntityByUUID(entity.GetComponent<RelationshipComponent>().Parent);
                parent && parent.HasComponent<WorldTransformComponent>())
                world = parent.GetComponent<WorldTransformComponent>().WorldMatrix * world;
        }

        const glm::dvec3 bodyPosition(world[3]);
        const glm::mat4 basis = Math::RelativeTo(world, bodyPosition);
        JPH::VertexList vertices;
        vertices.reserve(positions.size());
        for (const glm::vec3& position : positions)
        {
            const glm::vec3 placed = ToNative(glm::vec3(basis * glm::vec4(position, 1.0f)));
            vertices.push_back(JPH::Float3(placed.x, placed.y, placed.z));
        }
        JPH::IndexedTriangleList triangles;
        triangles.reserve(indices.size() / 3);
        for (size_t corner = 0; corner + 2 < indices.size(); corner += 3)
        {
            if (indices[corner] < positions.size() && indices[corner + 1] < positions.size() && indices[corner + 2] < positions.size())
                triangles.push_back(JPH::IndexedTriangle(indices[corner], indices[corner + 1], indices[corner + 2], 0));
        }

        JPH::MeshShapeSettings shapeSettings(std::move(vertices), std::move(triangles));
        JPH::Shape::ShapeResult shape = shapeSettings.Create();
        if (shape.HasError())
        {
            SPDLOG_ERROR("Mesh collider for entity {}: {}", static_cast<uint32_t>(entity), shape.GetError().c_str());
            return;
        }

        JPH::BodyCreationSettings bodySettings(shape.Get(), JoltUtils::ToJoltPosition(ToNative(bodyPosition)), JPH::Quat::sIdentity(), JPH::EMotionType::Static,
                                               PhysicsLayers::NON_MOVING);
        bodySettings.mFriction = friction;
        bodySettings.mRestitution = restitution;
        bodySettings.mUserData = static_cast<uint64_t>(static_cast<uint32_t>(entity));

        JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        JPH::Body* body = bodyInterface.CreateBody(bodySettings);
        if (!body)
        {
            SPDLOG_ERROR("Failed to create the mesh collider body for entity {} (too many bodies?)", static_cast<uint32_t>(entity));
            return;
        }
        bodyInterface.AddBody(body->GetID(), JPH::EActivation::DontActivate);
        m_MeshColliders[static_cast<uint32_t>(entity)] = body->GetID();
        m_BodyToEntityMap[body->GetID().GetIndexAndSequenceNumber()] = entity;
    }

    void JoltPhysics3DScene::RemoveMeshCollider(Entity entity)
    {
        if (!m_PhysicsSystem)
            return;
        auto found = m_MeshColliders.find(static_cast<uint32_t>(entity));
        if (found == m_MeshColliders.end())
            return;
        JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        bodyInterface.RemoveBody(found->second);
        bodyInterface.DestroyBody(found->second);
        m_BodyToEntityMap.erase(found->second.GetIndexAndSequenceNumber());
        m_MeshColliders.erase(found);
    }

    void JoltPhysics3DScene::RemoveVoxelBody(JPH::BodyID body)
    {
        JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        bodyInterface.RemoveBody(body);
        bodyInterface.DestroyBody(body);
        m_BodyToEntityMap.erase(body.GetIndexAndSequenceNumber());
    }

    IPhysics3DScene::VoxelShapeBuilder JoltPhysics3DScene::MakeVoxelShapeBuilder(uint32_t materialCount, bool quick)
    {
        // The Jolt materials are made here, on this thread, and held by the builder.
        std::vector<JPH::RefConst<JPH::PhysicsMaterial>> held;
        std::vector<const JPH::PhysicsMaterial*> materials;
        held.reserve(materialCount);
        materials.reserve(materialCount);
        for (uint32_t material = 0; material < materialCount; ++material)
        {
            materials.push_back(SubmeshMaterial(material));
            held.emplace_back(materials.back());
        }
        return [held = std::move(held), materials = std::move(materials), scale = PhysicsScale(), quick, roles = m_VoxelLeafRoles](const VoxelChunkCollider& chunk) -> std::shared_ptr<const void>
        {
            return std::make_shared<JoltVoxelChunkShape>(CreateVoxelChunkShape(chunk.Positions, chunk.Indices, chunk.Materials, materials, scale, quick, roles));
        };
    }

    void JoltPhysics3DScene::SetVoxelLeaves(Entity owner, std::span<const uint8_t> leaves)
    {
        if (!m_ContactEvents || !owner)
            return;
        m_VoxelLeafRoles.assign(leaves.begin(), leaves.end());
        JoltContactEvents::MaterialSet leaf, trunk;
        for (uint32_t material = 0; material < leaves.size(); ++material)
            if (leaves[material] != Voxel::VoxelWorld::NoLeaf)
                (leaves[material] == Voxel::VoxelWorld::Leaf ? leaf : trunk).insert(SubmeshMaterial(material));
        m_ContactEvents->SetLeaves(static_cast<uint64_t>(static_cast<uint32_t>(owner)), std::move(leaf), std::move(trunk));
    }

    void JoltPhysics3DScene::SetVoxelColliders(Entity owner, std::span<const VoxelChunkCollider> chunks, float friction)
    {
        if (!m_PhysicsSystem || !owner || chunks.empty())
            return;
        const auto start = std::chrono::steady_clock::now();
        auto keyOf = [](const glm::ivec3& c)
        {
            return (static_cast<uint64_t>(static_cast<uint32_t>(c.x) & 0x1FFFFFu) << 42) | (static_cast<uint64_t>(static_cast<uint32_t>(c.y) & 0x1FFFFFu) << 21) |
                   static_cast<uint64_t>(static_cast<uint32_t>(c.z) & 0x1FFFFFu);
        };
        std::unordered_map<uint64_t, JPH::BodyID>& bodies = m_VoxelColliders[static_cast<uint32_t>(owner)];
        const bool firstBodies = bodies.empty();

        // The Jolt material of each voxel material id the chunks use (shared with the mesh colliders' submesh materials: a hit's Submesh
        // is the id), made here on this thread; then the shapes on worker threads (building a mesh shape's tree is the slow part, and it
        // needs nothing of the physics system).
        struct Work
        {
            const VoxelChunkCollider* Source = nullptr;
            JoltVoxelChunkShape Result;
        };
        std::vector<Work> work;
        work.reserve(chunks.size());
        std::vector<const JPH::PhysicsMaterial*> joltMaterialOf;
        for (const VoxelChunkCollider& chunk : chunks)
        {
            if (const auto found = bodies.find(keyOf(chunk.Chunk)); found != bodies.end())
            {
                RemoveVoxelBody(found->second);
                bodies.erase(found);
            }
            if (chunk.Indices.empty())
                continue;
            work.push_back({ &chunk, {} });
            if (chunk.Shape)
            {
                work.back().Result = *static_cast<const JoltVoxelChunkShape*>(chunk.Shape.get());
                continue;
            }
            for (uint16_t material : chunk.Materials)
            {
                if (material >= joltMaterialOf.size())
                    joltMaterialOf.resize(material + 1u, nullptr);
                if (!joltMaterialOf[material])
                    joltMaterialOf[material] = SubmeshMaterial(material);
            }
        }
        const float nativePerWorld = PhysicsScale();
        {
            std::atomic<size_t> next{ 0 };
            auto worker = [&]()
            {
                for (size_t i = next++; i < work.size(); i = next++)
                {
                    const VoxelChunkCollider& chunk = *work[i].Source;
                    if (chunk.Shape)
                        continue; // (made beforehand)
                    work[i].Result = CreateVoxelChunkShape(chunk.Positions, chunk.Indices, chunk.Materials, joltMaterialOf, nativePerWorld, !firstBodies, m_VoxelLeafRoles);
                }
            };
            const uint32_t threads = std::clamp<uint32_t>(std::thread::hardware_concurrency(), 1u, 16u);
            std::vector<std::thread> pool;
            const size_t toMake = static_cast<size_t>(std::ranges::count_if(work, [](const Work& w) { return !w.Source->Shape; }));
            for (uint32_t t = 1; t < threads && t < toMake; ++t)
                pool.emplace_back(worker);
            worker();
            for (std::thread& thread : pool)
                thread.join();
        }

        // The bodies, added in one batch.
        JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        std::vector<JPH::BodyID> added;
        added.reserve(work.size());
        for (Work& w : work)
        {
            if (!w.Result.Shape)
            {
                SPDLOG_ERROR("Voxel World collision, chunk {} {} {}: {}", w.Source->Chunk.x, w.Source->Chunk.y, w.Source->Chunk.z, w.Result.Error);
                continue;
            }
            JPH::BodyCreationSettings bodySettings(w.Result.Shape, JoltUtils::ToJoltPosition(ToNative(w.Source->Origin)), JPH::Quat::sIdentity(),
                                                   JPH::EMotionType::Static, PhysicsLayers::NON_MOVING);
            bodySettings.mFriction = friction;
            bodySettings.mUserData = static_cast<uint64_t>(static_cast<uint32_t>(owner));
            JPH::Body* body = bodyInterface.CreateBody(bodySettings);
            if (!body)
            {
                SPDLOG_ERROR("Voxel World collision: no body for chunk {} {} {} (too many bodies?)", w.Source->Chunk.x, w.Source->Chunk.y, w.Source->Chunk.z);
                continue;
            }
            bodies[keyOf(w.Source->Chunk)] = body->GetID();
            m_BodyToEntityMap[body->GetID().GetIndexAndSequenceNumber()] = owner;
            added.push_back(body->GetID());
        }
        if (!added.empty())
        {
            JPH::BodyInterface::AddState state = bodyInterface.AddBodiesPrepare(added.data(), static_cast<int>(added.size()));
            bodyInterface.AddBodiesFinalize(added.data(), static_cast<int>(added.size()), state, JPH::EActivation::DontActivate);
        }
        if (firstBodies && added.size() > 8) // (all of it at Play start; land added while a player walks is a subtree of its own already)
            m_PhysicsSystem->OptimizeBroadPhase();
        if (firstBodies && chunks.size() > 8) // (the whole world at Play start; an edit's few chunks and streaming are not logged)
            SPDLOG_INFO("Voxel World collision: {} chunk bodies added in {:.0f} ms", added.size(),
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }

    void JoltPhysics3DScene::RemoveVoxelColliders(Entity owner)
    {
        if (!m_PhysicsSystem)
            return;
        const auto found = m_VoxelColliders.find(static_cast<uint32_t>(owner));
        if (found == m_VoxelColliders.end())
            return;
        for (auto& [chunk, body] : found->second)
            RemoveVoxelBody(body);
        m_VoxelColliders.erase(found);
    }

    // Ported from Jolt's Samples/Tests/Character/CharacterVirtualTest.cpp: the capsule shape is offset so the
    // character position is at the feet, the supporting volume is the lower sphere cap.
    void JoltPhysics3DScene::CreateCharacter(Entity entity)
    {
        if (!m_PhysicsSystem || !entity || entity.HasComponent<InactiveInHierarchyComponent>()) // switched off: no character
            return;
        // A network client's copy of another's character: the server simulates it, the replicated transform places it here. (The
        // client's own character is simulated here too: predicted, NET3.)
        if (m_Scene && m_Scene->IsNetCharacterProxy(static_cast<entt::entity>(entity)))
            return;

        const auto& controller = entity.GetComponent<CharacterController3DComponent>();
        const auto& transform = entity.GetComponent<TransformComponent>();

        glm::dvec3 worldPos = transform.Translation;
        if (entity.HasComponent<WorldTransformComponent>())
            worldPos = entity.GetComponent<WorldTransformComponent>().GetPosition();

        // controller.Radius / Height are world-unit lengths (script-facing); the shape and every native tolerance below are Jolt's own
        // unit -> ToNative once here.
        const float radius = ToNative(std::max(controller.Radius, 0.01f));
        const float halfHeight = ToNative(std::max(controller.Height, 0.0f) * 0.5f);

        JPH::RefConst<JPH::Shape> shape = JPH::RotatedTranslatedShapeSettings(
            JPH::Vec3(0.0f, halfHeight + radius, 0.0f), JPH::Quat::sIdentity(), new JPH::CapsuleShape(halfHeight, radius)).Create().Get();

        JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
        settings->mMaxSlopeAngle = glm::radians(controller.MaxSlopeDegrees);
        settings->mMaxStrength = 100.0f;
        settings->mShape = shape;
        settings->mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
        settings->mCharacterPadding = 0.02f;
        settings->mPenetrationRecoverySpeed = 1.0f;
        settings->mPredictiveContactDistance = 0.1f;
        settings->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);
        settings->mEnhancedInternalEdgeRemoval = false;

        JPH::Ref<JPH::CharacterVirtual> character = new JPH::CharacterVirtual(
            settings, JoltUtils::ToJoltPosition(ToNative(worldPos)), JPH::Quat::sIdentity(), static_cast<uint64_t>(static_cast<uint32_t>(entity)), m_PhysicsSystem.get());

        CharacterState& state = m_EntityToCharacterMap[static_cast<uint32_t>(entity)];
        state.Character = character;
        state.Previous = state.Current = worldPos;
    }

    void JoltPhysics3DScene::DestroyCharacter(Entity entity)
    {
        if (entity)
            m_EntityToCharacterMap.erase(static_cast<uint32_t>(entity));
    }

    void JoltPhysics3DScene::StepCharacters(float dt)
    {
        if (!m_Scene)
            return;
        const double ease = std::exp(-static_cast<double>(dt) / 0.1);
        for (auto& [entityId, state] : m_EntityToCharacterMap)
        {
            state.VisualOffset *= ease;
            Entity entity{ static_cast<entt::entity>(entityId), m_Scene };
            if (state.ExternallyStepped || state.Suspended || !entity.IsValid() || !entity.HasComponent<CharacterController3DComponent>())
                continue;
            StepCharacterState(entity, state, dt);
            FollowGroundRotation(entity, state, dt);
        }
    }

    void JoltPhysics3DScene::SampleCharacterGrounds()
    {
        m_GroundSamples.clear();
        m_CharacterStepsSinceSample = 0;
        if (!m_PhysicsSystem)
            return;
        const JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        auto sample = [&](JPH::BodyID body)
        {
            if (body.IsInvalid() || m_GroundSamples.contains(body.GetIndexAndSequenceNumber()) || !bodyInterface.IsAdded(body) ||
                bodyInterface.GetMotionType(body) == JPH::EMotionType::Static)
                return;
            m_GroundSamples[body.GetIndexAndSequenceNumber()] = { bodyInterface.GetLinearVelocity(body), bodyInterface.GetAngularVelocity(body),
                                                                  bodyInterface.GetCenterOfMassPosition(body) };
        };
        for (const auto& [_, state] : m_EntityToCharacterMap)
        {
            if (!state.Character)
                continue;
            sample(state.Character->GetGroundBodyID());
            for (const JPH::CharacterContact& contact : state.Character->GetActiveContacts())
                sample(contact.mBodyB);
        }
    }

    JPH::Vec3 JoltPhysics3DScene::CharacterGroundVelocity(const JPH::CharacterVirtual& character)
    {
        const JPH::BodyID ground = character.GetGroundBodyID();
        if (ground.IsInvalid() || !m_PhysicsSystem)
            return JPH::Vec3::sZero();
        auto sample = m_GroundSamples.find(ground.GetIndexAndSequenceNumber());
        if (sample == m_GroundSamples.end())
        {
            // A ground the tick's sampling did not see: read now only while no character has stepped since -- after a step it may hold
            // that step's push (zero instead: the platform's motion is picked up by the next tick's sampling).
            if (m_CharacterStepsSinceSample > 0)
                return JPH::Vec3::sZero();
            const JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
            if (!bodyInterface.IsAdded(ground) || bodyInterface.GetMotionType(ground) == JPH::EMotionType::Static)
                return JPH::Vec3::sZero();
            sample = m_GroundSamples.emplace(ground.GetIndexAndSequenceNumber(),
                                             GroundSample{ bodyInterface.GetLinearVelocity(ground), bodyInterface.GetAngularVelocity(ground),
                                                           bodyInterface.GetCenterOfMassPosition(ground) }).first;
        }
        return sample->second.Linear + sample->second.Angular.Cross(JPH::Vec3(character.GetGroundPosition() - sample->second.CenterOfMass));
    }

    void JoltPhysics3DScene::FollowGroundRotation(Entity entity, CharacterState& state, float dt)
    {
        // Standing on a turning body (a spinner, a ship), the character turns with it about the up axis -- Unreal's based movement
        // with bIgnoreBaseRotation off: the platform's yaw is added to the character's (its position already moves with the
        // ground's velocity). Only in the fixed tick: not in a network replay, nor on the server for a client's character (its
        // rotation comes with that client's inputs, which carry the turn already).
        JPH::CharacterVirtual* character = state.Character.GetPtr();
        if (!state.Grounded || !character->IsSupported())
            return;
        const JPH::BodyID ground = character->GetGroundBodyID();
        if (ground.IsInvalid())
            return;
        // (Its motion as the last physics update left it: read after this character's step, the body holds the character's own push.)
        const auto sample = m_GroundSamples.find(ground.GetIndexAndSequenceNumber());
        if (sample == m_GroundSamples.end())
            return;
        const float yawRate = sample->second.Angular.GetY(); // radians a second about up
        if (std::abs(yawRate) < 1e-5f)
            return;
        auto& transform = entity.GetComponent<TransformComponent>();
        const float delta = yawRate * dt;
        if (std::abs(transform.Rotation.x) < 1e-4f && std::abs(transform.Rotation.z) < 1e-4f)
            transform.Rotation.y = std::remainder(transform.Rotation.y + delta, glm::two_pi<float>()); // (an upright character: the yaw as it is)
        else
            transform.Rotation = glm::eulerAngles(glm::angleAxis(delta, glm::vec3(0.0f, 1.0f, 0.0f)) * glm::quat(transform.Rotation));
        entity.MarkTransformDirty();
    }

    void JoltPhysics3DScene::StepCharacter(Entity entity, float dt)
    {
        auto found = m_EntityToCharacterMap.find(static_cast<uint32_t>(entity));
        if (!m_PhysicsSystem || found == m_EntityToCharacterMap.end() || !entity.HasComponent<CharacterController3DComponent>())
            return;
        StepCharacterState(entity, found->second, dt); // (after a replay it is drawn between the last two replayed steps)
    }

    glm::dvec3 JoltPhysics3DScene::GetCharacterDrawnPosition(Entity entity) const
    {
        auto found = m_EntityToCharacterMap.find(static_cast<uint32_t>(entity));
        if (found == m_EntityToCharacterMap.end())
            return glm::dvec3(0.0);
        const CharacterState& state = found->second;
        const float alpha = glm::clamp(m_Accumulator / c_FixedDeltaTime, 0.0f, 1.0f);
        glm::dvec3 position = glm::mix(state.Previous, state.Current, static_cast<double>(alpha)) + state.VisualOffset;
        position.y += static_cast<double>(glm::mix(state.PreviousStepOffset, state.StepOffset, alpha)); // (as SyncCharactersToTransforms)
        return position;
    }

    bool JoltPhysics3DScene::GetBodyNetState(Entity entity, BodyNetState& state) const
    {
        auto found = m_EntityToBodyMap.find(static_cast<uint32_t>(entity));
        if (!m_PhysicsSystem || found == m_EntityToBodyMap.end() || found->second.IsInvalid())
            return false;
        const JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        const JPH::BodyID body = found->second;
        state.Position = ToWorld(JoltUtils::ToGLMPosition(bodyInterface.GetPosition(body)));
        state.Rotation = JoltUtils::ToGLM(bodyInterface.GetRotation(body));
        state.LinearVelocity = ToWorld(JoltUtils::ToGLM(bodyInterface.GetLinearVelocity(body)));
        state.AngularVelocity = JoltUtils::ToGLM(bodyInterface.GetAngularVelocity(body));
        state.Sleeping = !bodyInterface.IsActive(body);
        return true;
    }

    void JoltPhysics3DScene::SetBodyReplicationTarget(Entity entity, const BodyNetState& target, double extrapolateSeconds, bool snap)
    {
        auto found = m_EntityToBodyMap.find(static_cast<uint32_t>(entity));
        if (found == m_EntityToBodyMap.end() || found->second.IsInvalid())
            return;
        ReplicationTarget& replication = m_ReplicationTargets[static_cast<uint32_t>(entity)];
        replication.State = target;
        replication.Extrapolate = extrapolateSeconds;
        replication.TicksSince = 0;
        replication.Snap = replication.Snap || snap;
    }

    void JoltPhysics3DScene::ApplyReplicationTargets(float dt)
    {
        if (m_ReplicationTargets.empty())
            return;
        Net::BodyCorrectionSettings settings;
        settings.HardSnapDistance = static_cast<double>(WorldUnits::FromMeters(4.0f));
        settings.RestDistance = static_cast<double>(WorldUnits::FromMeters(0.01f));
        JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        for (auto it = m_ReplicationTargets.begin(); it != m_ReplicationTargets.end();)
        {
            auto body = m_EntityToBodyMap.find(it->first);
            if (body == m_EntityToBodyMap.end() || body->second.IsInvalid())
            {
                it = m_ReplicationTargets.erase(it);
                continue;
            }
            ReplicationTarget& replication = it->second;
            const JPH::BodyID id = body->second;
            const double age = replication.Extrapolate + static_cast<double>(replication.TicksSince++) * dt;
            const Net::BodyState serverState{ replication.State.Position, replication.State.Rotation, replication.State.LinearVelocity,
                                              replication.State.AngularVelocity, replication.State.Sleeping };
            const Net::BodyState target = Net::ExtrapolateBody(serverState, age, settings.MaxExtrapolation);
            const bool active = bodyInterface.IsActive(id);
            if (!replication.Snap && !active && target.Sleeping)
            {
                // Both at rest: left asleep while the server's is close (a box lying where it lies on every side).
                const glm::dvec3 here = ToWorld(JoltUtils::ToGLMPosition(bodyInterface.GetPosition(id)));
                if (glm::distance(here, target.Position) <= settings.RestDistance)
                {
                    ++it;
                    continue;
                }
            }
            Net::BodyState current;
            current.Position = ToWorld(JoltUtils::ToGLMPosition(bodyInterface.GetPosition(id)));
            current.Rotation = JoltUtils::ToGLM(bodyInterface.GetRotation(id));
            current.LinearVelocity = ToWorld(JoltUtils::ToGLM(bodyInterface.GetLinearVelocity(id)));
            current.AngularVelocity = JoltUtils::ToGLM(bodyInterface.GetAngularVelocity(id));
            current.Sleeping = !active;
            Net::BodyCorrection correction = Net::BodyCorrection::Snapped;
            if (replication.Snap)
                current = target;
            else
                correction = Net::CorrectBody(current, target, dt, settings);
            replication.Snap = false;
            if (correction == Net::BodyCorrection::AtRest)
            {
                bodyInterface.SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                bodyInterface.DeactivateBody(id);
            }
            else
            {
                bodyInterface.SetPositionAndRotation(id, JoltUtils::ToJoltPosition(ToNative(current.Position)), JoltUtils::ToJolt(current.Rotation),
                                                     JPH::EActivation::Activate);
                bodyInterface.SetLinearAndAngularVelocity(id, JoltUtils::ToJolt(ToNative(current.LinearVelocity)), JoltUtils::ToJolt(current.AngularVelocity));
                if (correction == Net::BodyCorrection::Snapped)
                    if (auto pose = m_BodyPoses.find(it->first); pose != m_BodyPoses.end())
                    {
                        // (placed: drawn there, not swept from where it was)
                        pose->second.Previous = pose->second.Current = current.Position;
                        pose->second.PreviousRotation = pose->second.CurrentRotation = current.Rotation;
                    }
            }
            ++it;
        }
    }

    void JoltPhysics3DScene::SetCharacterSuspended(Entity entity, bool suspended)
    {
        auto found = m_EntityToCharacterMap.find(static_cast<uint32_t>(entity));
        if (found != m_EntityToCharacterMap.end())
            found->second.Suspended = suspended;
    }

    void JoltPhysics3DScene::SetBodySuspended(Entity entity, bool suspended)
    {
        if (!m_PhysicsSystem || !entity)
            return;
        const uint32_t id = static_cast<uint32_t>(entity);
        const auto body = m_EntityToBodyMap.find(id);
        if (body == m_EntityToBodyMap.end())
            return;
        JPH::BodyInterface& bodies = m_PhysicsSystem->GetBodyInterface();
        if (bodies.GetMotionType(body->second) != JPH::EMotionType::Dynamic)
            return;
        const auto held = m_SuspendedGravity.find(id);
        if (suspended && held == m_SuspendedGravity.end())
        {
            m_SuspendedGravity[id] = bodies.GetGravityFactor(body->second);
            bodies.SetGravityFactor(body->second, 0.0f);
            bodies.SetLinearAndAngularVelocity(body->second, JPH::Vec3::sZero(), JPH::Vec3::sZero());
            bodies.DeactivateBody(body->second);
        }
        else if (!suspended && held != m_SuspendedGravity.end())
        {
            bodies.SetGravityFactor(body->second, held->second);
            bodies.ActivateBody(body->second);
            m_SuspendedGravity.erase(held);
        }
    }

    void JoltPhysics3DScene::SetCharacterExternallyStepped(Entity entity, bool external)
    {
        auto found = m_EntityToCharacterMap.find(static_cast<uint32_t>(entity));
        if (found != m_EntityToCharacterMap.end())
            found->second.ExternallyStepped = external;
    }

    void JoltPhysics3DScene::AddCharacterVisualOffset(Entity entity, const glm::dvec3& offset)
    {
        auto found = m_EntityToCharacterMap.find(static_cast<uint32_t>(entity));
        if (found == m_EntityToCharacterMap.end())
            return;
        glm::dvec3& visual = found->second.VisualOffset;
        visual += offset;
        if (glm::length(visual) > static_cast<double>(WorldUnits::FromMeters(2.0f)))
            visual = glm::dvec3(0.0); // (too far to glide: shown where it is)
    }

    bool JoltPhysics3DScene::GetCharacterNetState(Entity entity, CharacterNetState& netState) const
    {
        auto found = m_EntityToCharacterMap.find(static_cast<uint32_t>(entity));
        if (found == m_EntityToCharacterMap.end())
            return false;
        const CharacterState& state = found->second;
        netState.Position = state.Current;
        netState.Velocity = ToWorld(JoltUtils::ToGLM(state.Character->GetLinearVelocity()));
        netState.Horizontal = ToWorld(state.Horizontal);
        netState.Grounded = state.Grounded;
        netState.WasOnGround = state.WasOnGround;
        return true;
    }

    void JoltPhysics3DScene::SetCharacterNetState(Entity entity, const CharacterNetState& netState)
    {
        auto found = m_EntityToCharacterMap.find(static_cast<uint32_t>(entity));
        if (!m_PhysicsSystem || found == m_EntityToCharacterMap.end())
            return;
        CharacterState& state = found->second;
        state.Character->SetPosition(JoltUtils::ToJoltPosition(ToNative(netState.Position)));
        state.Character->SetLinearVelocity(JoltUtils::ToJolt(ToNative(netState.Velocity)));
        state.Horizontal = ToNative(netState.Horizontal);
        state.Grounded = netState.Grounded;
        state.WasOnGround = netState.WasOnGround;
        state.GroundRootMotion = glm::vec3(0.0f);
        state.Previous = state.Current = netState.Position;
        state.StepOffset = state.PreviousStepOffset = 0.0f;
        // Its contacts where it now is (what the next step's ground test and collisions start from).
        state.Character->RefreshContacts(m_PhysicsSystem->GetDefaultBroadPhaseLayerFilter(PhysicsLayers::CHARACTER),
                                         m_PhysicsSystem->GetDefaultLayerFilter(PhysicsLayers::CHARACTER), {}, {}, *m_TempAllocator);
    }

    void JoltPhysics3DScene::StepCharacterState(Entity entity, CharacterState& state, float dt)
    {
        const JPH::Vec3 gravity = m_PhysicsSystem->GetGravity();
        const JPH::Vec3 up = JPH::Vec3::sAxisY();
        {
            auto& controller = entity.GetComponent<CharacterController3DComponent>();
            JPH::CharacterVirtual* character = state.Character.GetPtr();

            state.Previous = state.Current;
            // Its ground's velocity as the last physics update left it (not Jolt's, which holds this character's own push on a light body
            // when it was stepped twice before an update -- CharacterGroundVelocity).
            const JPH::Vec3 groundVelocity = CharacterGroundVelocity(*character);
            state.GroundVelocity = JPH::Vec3::sZero(); // (set below when this step carries it)
            const JPH::Vec3 currentVelocity = character->GetLinearVelocity();
            const bool onGround = character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
            const bool movingTowardsGround = (currentVelocity.GetY() - groundVelocity.GetY()) <= 0.1f;

            // controller.JumpSpeed / MoveVelocity / StepHeight are world-unit lengths (script-facing); the velocity math below stays
            // entirely in Jolt's native unit (like groundVelocity / currentVelocity / gravity, all read from Jolt already), so each is
            // converted with ToNative at the one place it enters the math. state.Horizontal is therefore a native-unit velocity.
            // The animation's root motion, as it is (not ramped: the clip already starts and stops the way it moves).
            const glm::vec3 rootMotion = ToNative(glm::vec3(controller.RootMotionVelocity.x, 0.0f, controller.RootMotionVelocity.z));
            JPH::Vec3 velocity;
            // On the ground by the floor test (last step's, so as things are now): a stair's edge counts, for jumping and for the
            // root-motion momentum below -- the raw contact state would take every stair edge for leaving the ground.
            const bool grounded = state.Grounded;
            bool leavesGround = !grounded && state.WasOnGround; // walked off a ledge
            // Standing or walking on walkable ground: no gravity (Unreal's walking mode follows the floor instead) -- added every
            // step, the slope turned part of it into a slide (0.5 m in 4 s down a 27 degree ramp, standing still). The floor is
            // followed by the stick-to-floor step below; a jump and anything in the air fall as before.
            bool walking = false;
            if (onGround && movingTowardsGround)
            {
                velocity = groundVelocity;
                walking = true;
                state.GroundVelocity = groundVelocity; // (carried: its own velocity is what it moves besides)
            }
            else
            {
                velocity = JPH::Vec3(0.0f, currentVelocity.GetY(), 0.0f);
            }
            if (controller.JumpSpeed > 0.0f && grounded && movingTowardsGround)
            {
                velocity.SetY(groundVelocity.GetY());
                velocity += up * ToNative(controller.JumpSpeed);
                walking = false;
                leavesGround = true;
            }
            controller.JumpSpeed = 0.0f;
            // Leaving the ground under root motion: what the walk / run moved it by goes on as momentum (the jump and fall clips do
            // not travel), steered by air control from there.
            if (leavesGround)
                state.Horizontal += state.GroundRootMotion;
            state.GroundRootMotion = grounded && !leavesGround ? rootMotion : glm::vec3(0.0f);
            state.WasOnGround = grounded && !leavesGround;

            if (!walking)
                velocity += gravity * controller.GravityScale * dt;
            // Horizontal velocity ramps towards the wanted one (Unreal's MaxAcceleration / BrakingDeceleration) instead of
            // snapping to it -- most of what makes its character start and stop smoothly. Less acceleration in the air.
            {
                const glm::vec3 wanted = ToNative(glm::vec3(controller.MoveVelocity.x, 0.0f, controller.MoveVelocity.z));
                const glm::vec3 toWanted = wanted - state.Horizontal;
                const float distance = glm::length(toWanted);
                const bool wantsToMove = glm::length(wanted) > 0.001f;
                const float rate = ToNative(wantsToMove ? controller.MaxAcceleration : controller.BrakingDeceleration) *
                                   (character->IsSupported() ? 1.0f : std::max(controller.AirControl, 0.0f));
                const float step = rate * dt;
                state.Horizontal = distance <= step || distance < 1e-5f ? wanted : state.Horizontal + toWanted * (step / distance);
            }
            velocity += JPH::Vec3(state.Horizontal.x, 0.0f, state.Horizontal.z);
            velocity += JPH::Vec3(rootMotion.x, 0.0f, rootMotion.z);

            character->SetLinearVelocity(velocity);

            JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
            updateSettings.mStickToFloorStepDown = -up * 0.5f; // Jolt's own tolerance (Samples/CharacterVirtualTest.cpp): native, untouched
            updateSettings.mWalkStairsStepUp = up * ToNative(controller.StepHeight);

            const JPH::RVec3 before = character->GetPosition();
            const JPH::Vec3 groundNormalBefore = character->GetGroundNormal();
            character->ExtendedUpdate(dt, -up * gravity.Length(), updateSettings,
                m_PhysicsSystem->GetDefaultBroadPhaseLayerFilter(PhysicsLayers::CHARACTER),
                m_PhysicsSystem->GetDefaultLayerFilter(PhysicsLayers::CHARACTER),
                {}, {}, *m_TempAllocator);
            state.Current = ToWorld(JoltUtils::ToGLMPosition(character->GetPosition()));
            ++m_CharacterStepsSinceSample;

            // Grounded the way Unreal's walking mode decides it: on walkable ground, or a walkable floor within step height under the
            // capsule while not rising. A capsule resting on a stair's edge counts as steep ground: taken alone, going down a stair
            // reported "in the air" on most steps (fall and land animations on every other step).
            const float stepHeight = ToNative(std::max(controller.StepHeight, 0.0f));
            state.Grounded = character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
            if (!state.Grounded && character->GetLinearVelocity().GetY() - CharacterGroundVelocity(*character).GetY() <= 0.5f)
            {
                const JPH::RRayCast ray(character->GetPosition() + up * 0.05f, -up * (stepHeight + 0.05f));
                JPH::RayCastResult hit;
                if (m_PhysicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, QueryBodyFilter(false))) // (a trigger is no floor)
                {
                    JPH::BodyLockRead lock(m_PhysicsSystem->GetBodyLockInterface(), hit.mBodyID);
                    if (lock.Succeeded())
                    {
                        const JPH::Vec3 normal = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, ray.GetPointOnRay(hit.mFraction));
                        state.Grounded = normal.GetY() >= std::cos(glm::radians(controller.MaxSlopeDegrees));
                    }
                }
            }

            // Stair smoothing: a vertical move while walking that following the ground's slope does not explain (a step up or down,
            // 2 cm or more) is taken off the drawn position and eased back over ~0.12 s. Slopes are followed as they are.
            state.PreviousStepOffset = state.StepOffset;
            if (walking && state.Grounded && groundNormalBefore.GetY() > 0.1f)
            {
                const JPH::Vec3 moved = JPH::Vec3(character->GetPosition() - before);
                const float alongSlope = -(moved.GetX() * groundNormalBefore.GetX() + moved.GetZ() * groundNormalBefore.GetZ()) / groundNormalBefore.GetY();
                const float stepped = moved.GetY() - alongSlope;
                if (std::abs(stepped) >= 0.02f)
                    state.StepOffset -= ToWorld(stepped);
            }
            else if (!state.Grounded)
            {
                state.StepOffset = 0.0f; // jumping or falling: drawn where it is
            }
            state.StepOffset *= std::exp(-3.0f * dt / 0.12f);
        }
    }

    JPH::Vec3 JoltPhysics3DScene::OwnVelocity(const CharacterState& state)
    {
        JPH::Vec3 velocity = state.Character->GetLinearVelocity();
        if (state.Grounded && state.Character->IsSupported())
            velocity -= state.GroundVelocity;
        return velocity;
    }

    bool JoltPhysics3DScene::GetCharacterDebugState(Entity entity, CharacterDebugState& debug) const
    {
        auto found = m_EntityToCharacterMap.find(static_cast<uint32_t>(entity));
        if (!m_PhysicsSystem || found == m_EntityToCharacterMap.end() || !found->second.Character)
            return false;
        const CharacterState& state = found->second;
        debug.OwnVelocity = ToWorld(JoltUtils::ToGLM(OwnVelocity(state)));
        debug.Velocity = ToWorld(JoltUtils::ToGLM(state.Character->GetLinearVelocity()));
        debug.GroundVelocity = ToWorld(JoltUtils::ToGLM(state.GroundVelocity));
        debug.WalkVelocity = ToWorld(state.Horizontal);
        if (entity.HasComponent<CharacterController3DComponent>())
            debug.WalkVelocity += entity.GetComponent<CharacterController3DComponent>().RootMotionVelocity * glm::vec3(1.0f, 0.0f, 1.0f);
        debug.Supported = state.Character->IsSupported();
        debug.Grounded = state.Grounded;
        debug.GroundEntity = UINT32_MAX;
        debug.GroundDynamic = false;
        const JPH::BodyID ground = state.Character->GetGroundBodyID();
        const JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        if (!ground.IsInvalid() && bodyInterface.IsAdded(ground))
        {
            debug.GroundEntity = static_cast<uint32_t>(bodyInterface.GetUserData(ground));
            debug.GroundDynamic = bodyInterface.GetMotionType(ground) == JPH::EMotionType::Dynamic;
        }
        return true;
    }

    // The controller owns the entity's translation (like a dynamic body does); rotation stays with scripts.
    void JoltPhysics3DScene::SyncCharactersToTransforms()
    {
        if (!m_Scene)
            return;

        for (auto& [entityId, state] : m_EntityToCharacterMap)
        {
            Entity entity{ static_cast<entt::entity>(entityId), m_Scene };
            if (!entity.IsValid() || !entity.HasComponent<CharacterController3DComponent>())
                continue;

            auto& controller = entity.GetComponent<CharacterController3DComponent>();
            controller.IsGrounded = state.Grounded; // Unreal's floor test (StepCharacters)
            // Script-facing (world units): its own movement, relative to the ground it stands on -- Unreal's CharacterMovement Velocity,
            // which a moving or turning platform's motion is not part of (standing on the spinner is standing, not walking: the
            // animation's Speed). In the air the whole velocity (a jump off a moving platform keeps the platform's speed).
            controller.Velocity = ToWorld(JoltUtils::ToGLM(OwnVelocity(state)));

            // Drawn between the last two fixed steps by how far the accumulator is into the next one, minus what is left of a stair's
            // step (StepOffset, eased out).
            const float alpha = glm::clamp(m_Accumulator / c_FixedDeltaTime, 0.0f, 1.0f);
            glm::dvec3 position = glm::mix(state.Previous, state.Current, static_cast<double>(alpha));
            position.y += static_cast<double>(glm::mix(state.PreviousStepOffset, state.StepOffset, alpha));
            position += state.VisualOffset; // (a network correction gliding out)
            if (entity.HasComponent<RelationshipComponent>())
            {
                UUID parentUUID = entity.GetComponent<RelationshipComponent>().Parent;
                if (parentUUID != 0)
                {
                    Entity parentEntity = m_Scene->GetEntityByUUID(parentUUID);
                    if (parentEntity && parentEntity.HasComponent<WorldTransformComponent>())
                        position = glm::dvec3(glm::inverse(parentEntity.GetComponent<WorldTransformComponent>().WorldMatrix) * glm::dvec4(position, 1.0));
                }
            }

            entity.GetComponent<TransformComponent>().Translation = position;
            entity.GetComponent<DirtyTransformComponent>().isDirty = true;
        }
    }

    // Called after every fixed step: the pose before it is the one the entity is drawn from, the new one the one it moves to.
    void JoltPhysics3DScene::CaptureBodyPoses()
    {
        JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        for (const auto& [entityId, bodyId] : m_EntityToBodyMap)
        {
            if (bodyId.IsInvalid() || bodyInterface.GetMotionType(bodyId) == JPH::EMotionType::Static)
                continue;

            const glm::dvec3 position = ToWorld(JoltUtils::ToGLMPosition(bodyInterface.GetPosition(bodyId)));
            const glm::quat rotation = JoltUtils::ToGLM(bodyInterface.GetRotation(bodyId));
            auto [pose, isNew] = m_BodyPoses.try_emplace(entityId);
            if (isNew)
            {
                // Nothing to interpolate from yet: the first step is drawn as it is.
                pose->second.Previous = pose->second.Current = position;
                pose->second.PreviousRotation = pose->second.CurrentRotation = rotation;
                pose->second.NeedsSync = true;
                continue;
            }

            BodyPose& stored = pose->second;
            stored.Previous = stored.Current;
            stored.PreviousRotation = stored.CurrentRotation;
            if (position != stored.Current || rotation != stored.CurrentRotation)
                stored.NeedsSync = true;
            stored.Current = position;
            stored.CurrentRotation = rotation;
        }
    }

    void JoltPhysics3DScene::MoveFollowers(uint32_t ticks)
    {
        if (m_FollowTransform.empty() || !m_Scene || ticks == 0)
            return;
        JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
        const float teleportDistance = NativeUnitsPerMeter() * 5.0f; // a jump this long (a respawn) is placed, not swept
        for (uint32_t entityId : m_FollowTransform)
        {
            auto body = m_EntityToBodyMap.find(entityId);
            Entity entity{ static_cast<entt::entity>(entityId), m_Scene };
            if (body == m_EntityToBodyMap.end() || body->second.IsInvalid() || !entity.IsValid())
                continue;
            const WorldPose pose = WorldPoseOf(entity);
            const JPH::RVec3 target = JoltUtils::ToJoltPosition(ToNative(pose.Position));
            const JPH::Quat rotation = JoltUtils::ToJolt(pose.Rotation);
            if ((bodyInterface.GetPosition(body->second) - target).Length() > teleportDistance)
                bodyInterface.SetPositionAndRotation(body->second, target, rotation, JPH::EActivation::Activate);
            else // swept over this frame's steps: what it pushes on its way is pushed (a door, a lift)
                bodyInterface.MoveKinematic(body->second, target, rotation, static_cast<float>(ticks) * c_FixedDeltaTime);
        }
    }

    void JoltPhysics3DScene::StepTicks(uint32_t ticks, float alpha)
    {
        if (!m_PhysicsSystem)
            return;

        if (m_ConstraintsDirty)
            RebuildConstraints();

        MoveFollowers(ticks);

        // The scene owns the clock (Scene::AdvanceTicks: one accumulator for scripts and physics, at most 5 ticks a frame).
        for (uint32_t tick = 0; tick < ticks; ++tick)
        {
            SampleCharacterGrounds(); // (before any character steps this tick: the server's per-input steps come in m_BeforeTick)
            if (m_BeforeTick)
                m_BeforeTick(); // (networking: a client records its inputs, the server applies its clients' inputs)
            StepCharacters(c_FixedDeltaTime);
            ApplyReplicationTargets(c_FixedDeltaTime);
            m_PhysicsSystem->Update(c_FixedDeltaTime, 1, m_TempAllocator.get(), m_JobSystem.get());
            m_RollingResistance->Apply(*m_PhysicsSystem, c_FixedDeltaTime);
            CaptureBodyPoses();
            if (m_AfterTick)
                m_AfterTick();
        }
        m_Accumulator = glm::clamp(alpha, 0.0f, 1.0f) * c_FixedDeltaTime;

        SyncCharactersToTransforms();

        // Synchronize positions and rotations back to ECS TransformComponent
        if (m_Scene)
        {
            JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();

            for (const auto& [entityId, bodyId] : m_EntityToBodyMap)
            {
                if (bodyId.IsInvalid())
                    continue;

                Entity entity{ static_cast<entt::entity>(entityId), m_Scene };
                if (!entity.IsValid() || !entity.HasComponent<RigidBody3DComponent>())
                    continue;

                const auto& rb = entity.GetComponent<RigidBody3DComponent>();
                if (rb.Type == RigidBody3DComponent::BodyType::Static)
                    continue; // Static bodies do not move
                if (m_FollowTransform.contains(entityId))
                    continue; // (moved by its transform: MoveFollowers)

                // A body that fell asleep is synced once more after its last step, so it ends on its final pose.
                auto poseIt = m_BodyPoses.find(entityId);
                BodyPose* pose = poseIt != m_BodyPoses.end() ? &poseIt->second : nullptr;
                const bool active = bodyInterface.IsActive(bodyId);
                if (active || (pose && pose->NeedsSync))
                {
                    auto& transform = entity.GetComponent<TransformComponent>();
                    auto& dirty = entity.GetComponent<DirtyTransformComponent>();

                    glm::dvec3 worldPos;
                    glm::quat worldRot;
                    if (pose)
                    {
                        // Drawn between the last two fixed steps by how far the accumulator is into the next one.
                        const float alpha = glm::clamp(m_Accumulator / c_FixedDeltaTime, 0.0f, 1.0f);
                        worldPos = glm::mix(pose->Previous, pose->Current, static_cast<double>(alpha));
                        worldRot = glm::slerp(pose->PreviousRotation, pose->CurrentRotation, alpha);
                        if (!active && pose->Previous == pose->Current && pose->PreviousRotation == pose->CurrentRotation)
                            pose->NeedsSync = false; // settled: this frame writes the final pose
                    }
                    else
                    {
                        worldPos = ToWorld(JoltUtils::ToGLMPosition(bodyInterface.GetPosition(bodyId)));
                        worldRot = JoltUtils::ToGLM(bodyInterface.GetRotation(bodyId));
                    }

                    bool hasParent = false;
                    glm::dmat4 parentWorldInv(1.0);
                    if (entity.HasComponent<RelationshipComponent>())
                    {
                        UUID parentUUID = entity.GetComponent<RelationshipComponent>().Parent;
                        if (parentUUID != 0)
                        {
                            Entity parentEntity = m_Scene->GetEntityByUUID(parentUUID);
                            if (parentEntity && parentEntity.HasComponent<WorldTransformComponent>())
                            {
                                parentWorldInv = glm::inverse(parentEntity.GetComponent<WorldTransformComponent>().WorldMatrix);
                                hasParent = true;
                            }
                        }
                    }

                    if (hasParent)
                    {
                        const glm::dmat4 worldMat = glm::translate(glm::dmat4(1.0), worldPos) * glm::dmat4(glm::toMat4(worldRot)) *
                                                    glm::scale(glm::dmat4(1.0), glm::dvec3(transform.Scale));
                        const glm::dmat4 localMat = parentWorldInv * worldMat;

                        glm::dvec3 localScale, localSkew;
                        glm::dvec4 localPerspective;
                        glm::dquat localRot;
                        glm::dvec3 localPos;
                        glm::decompose(localMat, localScale, localRot, localPos, localSkew, localPerspective);

                        transform.Translation = localPos;
                        transform.Rotation = glm::vec3(glm::eulerAngles(glm::conjugate(localRot)));
                    }
                    else
                    {
                        transform.Translation = worldPos;
                        transform.Rotation = glm::eulerAngles(worldRot);
                    }
                    dirty.isDirty = true;
                }
            }
        }
    }

    bool JoltPhysics3DScene::RayCast(const glm::dvec3& origin, const glm::vec3& direction, float maxDistance,
                                     RayCastHit& outHit, uint16_t layerMask, bool triggers)
    {
        if (!m_PhysicsSystem)
            return false;

        // origin / maxDistance are world-unit (the caller's, e.g. a script); Jolt sees native. direction is a unit vector: not a length,
        // never scaled. outHit.Distance / Position are worked out from the world-unit inputs, so they come out in world units already.
        JPH::RRayCast ray(JoltUtils::ToJoltPosition(ToNative(origin)), JoltUtils::ToJolt(direction * ToNative(maxDistance)));
        JPH::RayCastResult hit;

        if (m_PhysicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit, {}, QueryLayerFilter(layerMask), QueryBodyFilter(triggers)))
        {
            outHit.Hit = true;
            outHit.Fraction = hit.mFraction;
            outHit.Distance = hit.mFraction * maxDistance;
            outHit.Position = origin + glm::dvec3(direction * outHit.Distance);

            auto it = m_BodyToEntityMap.find(hit.mBodyID.GetIndexAndSequenceNumber());
            if (it != m_BodyToEntityMap.end())
                outHit.HitEntity = it->second;

            JPH::BodyLockRead lock(m_PhysicsSystem->GetBodyLockInterface(), hit.mBodyID);
            if (lock.Succeeded())
            {
                const JPH::Body& body = lock.GetBody();
                outHit.Normal = JoltUtils::ToGLM(body.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, ray.GetPointOnRay(hit.mFraction)));
                if (const auto submesh = m_SubmeshOfMaterial.find(body.GetShape()->GetMaterial(hit.mSubShapeID2)); submesh != m_SubmeshOfMaterial.end())
                    outHit.Submesh = static_cast<int32_t>(submesh->second);
            }
            return true;
        }

        outHit.Hit = false;
        return false;
    }

    bool JoltPhysics3DScene::SphereCast(const glm::dvec3& origin, float radius, const glm::vec3& direction,
                                        float maxDistance, ShapeCastHit& outHit, uint16_t layerMask, bool triggers)
    {
        if (!m_PhysicsSystem)
            return false;

        JPH::SphereShape sphere(ToNative(radius));
        sphere.SetEmbedded(); // (on the stack: the query's references must not delete it)
        // The contact points come back relative to the base offset: the cast's own origin, so they keep their precision.
        const JPH::RVec3 base = JoltUtils::ToJoltPosition(ToNative(origin));
        JPH::RShapeCast shapeCast(&sphere, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(base), JoltUtils::ToJolt(direction * ToNative(maxDistance)));

        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
        m_PhysicsSystem->GetNarrowPhaseQuery().CastShape(shapeCast, JPH::ShapeCastSettings(), base, collector, {}, QueryLayerFilter(layerMask), QueryBodyFilter(triggers));

        if (collector.HadHit())
        {
            const JPH::ShapeCastResult& hit = collector.mHit;
            outHit.Hit = true;
            outHit.Fraction = hit.mFraction;
            outHit.Distance = hit.mFraction * maxDistance;
            outHit.ContactPosition = origin + glm::dvec3(ToWorld(JoltUtils::ToGLM(hit.mContactPointOn2)));
            outHit.ContactNormal = JoltUtils::ToGLM(-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero())); // (it may start inside)

            auto it = m_BodyToEntityMap.find(hit.mBodyID2.GetIndexAndSequenceNumber());
            if (it != m_BodyToEntityMap.end())
                outHit.HitEntity = it->second;

            return true;
        }

        outHit.Hit = false;
        return false;
    }

    std::vector<Entity> JoltPhysics3DScene::OverlapSphere(const glm::dvec3& center, float radius, uint16_t layerMask, bool triggers)
    {
        if (!m_PhysicsSystem || radius <= 0.0f)
            return {};
        JPH::SphereShape sphere(ToNative(radius));
        sphere.SetEmbedded();
        return OverlapShape(sphere, JPH::RMat44::sTranslation(JoltUtils::ToJoltPosition(ToNative(center))), layerMask, triggers);
    }

    std::vector<Entity> JoltPhysics3DScene::OverlapBox(const glm::dvec3& center, const glm::vec3& halfExtents, const glm::quat& rotation,
                                                       uint16_t layerMask, bool triggers)
    {
        if (!m_PhysicsSystem)
            return {};
        const glm::vec3 half = glm::max(ToNative(glm::abs(halfExtents)), glm::vec3(1e-3f));
        JPH::BoxShape box(JoltUtils::ToJolt(half), 0.0f);
        box.SetEmbedded();
        return OverlapShape(box, JPH::RMat44::sRotationTranslation(JoltUtils::ToJolt(glm::normalize(rotation)), JoltUtils::ToJoltPosition(ToNative(center))),
                            layerMask, triggers);
    }

    std::vector<Entity> JoltPhysics3DScene::OverlapShape(const JPH::Shape& shape, const JPH::RMat44& transform, uint16_t layerMask, bool triggers) const
    {
        std::vector<Entity> results;
        BodyOnlyCollector collector;
        m_PhysicsSystem->GetNarrowPhaseQuery().CollideShape(&shape, JPH::Vec3::sReplicate(1.0f), transform, JPH::CollideShapeSettings(), transform.GetTranslation(),
                                                            collector, {}, QueryLayerFilter(layerMask), QueryBodyFilter(triggers));
        results.reserve(collector.Bodies.size());
        for (uint32_t body : collector.Bodies)
            if (const auto found = m_BodyToEntityMap.find(body); found != m_BodyToEntityMap.end())
                results.push_back(found->second);
        if ((layerMask & (1u << PhysicsLayers::CHARACTER)) != 0)
            CollectCharacters(shape, transform, results);
        return results;
    }

    void JoltPhysics3DScene::CollectCharacters(const JPH::Shape& shape, const JPH::RMat44& transform, std::vector<Entity>& out) const
    {
        const JPH::Vec3 one = JPH::Vec3::sReplicate(1.0f);
        const JPH::RVec3 base = transform.GetTranslation();
        const JPH::Mat44 local = transform.PreTranslated(-base).ToMat44();
        const JPH::AABox bounds = shape.GetWorldSpaceBounds(local, one);
        for (const auto& [entityId, state] : m_EntityToCharacterMap)
        {
            const JPH::Shape* other = state.Character->GetShape();
            const JPH::Mat44 otherLocal = state.Character->GetCenterOfMassTransform().PreTranslated(-base).ToMat44();
            if (!bounds.Overlaps(other->GetWorldSpaceBounds(otherLocal, one)))
                continue;
            JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> hit;
            JPH::CollisionDispatch::sCollideShapeVsShape(&shape, other, one, one, local, otherLocal, {}, {}, JPH::CollideShapeSettings(), hit);
            if (hit.HadHit())
                out.push_back(Entity{ static_cast<entt::entity>(entityId), m_Scene });
        }
    }

    void JoltPhysics3DScene::GetTriggerOverlaps(std::vector<std::pair<Entity, Entity>>& out)
    {
        out.clear();
        if (!m_PhysicsSystem)
            return;
        std::vector<Entity> inside;
        for (uint32_t entityId : m_Triggers)
        {
            const auto body = m_EntityToBodyMap.find(entityId);
            if (body == m_EntityToBodyMap.end())
                continue;
            JPH::RefConst<JPH::Shape> shape;
            JPH::RMat44 transform;
            JPH::CollisionGroup group;
            {
                JPH::BodyLockRead lock(m_PhysicsSystem->GetBodyLockInterface(), body->second);
                if (!lock.Succeeded())
                    continue;
                shape = lock.GetBody().GetShape();
                transform = lock.GetBody().GetCenterOfMassTransform();
                group = lock.GetBody().GetCollisionGroup();
            }
            inside.clear();
            BodyOnlyCollector collector;
            // Everything that moves: which layers a trigger body is in is what queries find it by, not what it senses.
            m_PhysicsSystem->GetNarrowPhaseQuery().CollideShape(shape, JPH::Vec3::sReplicate(1.0f), transform, JPH::CollideShapeSettings(),
                                                                transform.GetTranslation(), collector, {}, {}, TriggerBodyFilter(body->second, group));
            for (uint32_t other : collector.Bodies)
                if (const auto found = m_BodyToEntityMap.find(other); found != m_BodyToEntityMap.end())
                    inside.push_back(found->second);
            CollectCharacters(*shape, transform, inside);
            const Entity trigger{ static_cast<entt::entity>(entityId), m_Scene };
            for (Entity entity : inside)
                if (entity != trigger)
                    out.emplace_back(trigger, entity);
        }
    }

    void JoltPhysics3DScene::AddForce(Entity entity, const glm::vec3& force)
    {
        if (!m_PhysicsSystem || !entity)
            return;

        uint32_t entIdVal = static_cast<uint32_t>(entity);
        auto it = m_EntityToBodyMap.find(entIdVal);
        if (it != m_EntityToBodyMap.end())
        {
            // force = mass x acceleration (length / time^2): mass is unaffected by the world unit, so only the length side scales.
            JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
            bodyInterface.AddForce(it->second, JoltUtils::ToJolt(ToNative(force)));
        }
    }

    void JoltPhysics3DScene::AddImpulse(Entity entity, const glm::vec3& impulse)
    {
        if (!m_PhysicsSystem || !entity)
            return;

        uint32_t entIdVal = static_cast<uint32_t>(entity);
        auto it = m_EntityToBodyMap.find(entIdVal);
        if (it != m_EntityToBodyMap.end())
        {
            // impulse = mass x velocity: same reasoning as AddForce.
            JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
            bodyInterface.AddImpulse(it->second, JoltUtils::ToJolt(ToNative(impulse)));
        }
    }

    void JoltPhysics3DScene::SetLinearVelocity(Entity entity, const glm::vec3& velocity)
    {
        if (!m_PhysicsSystem || !entity)
            return;

        uint32_t entIdVal = static_cast<uint32_t>(entity);
        auto it = m_EntityToBodyMap.find(entIdVal);
        if (it != m_EntityToBodyMap.end())
        {
            JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
            bodyInterface.SetLinearVelocity(it->second, JoltUtils::ToJolt(ToNative(velocity)));
        }
    }

    glm::vec3 JoltPhysics3DScene::GetLinearVelocity(Entity entity) const
    {
        if (!m_PhysicsSystem || !entity)
            return glm::vec3(0.0f);

        uint32_t entIdVal = static_cast<uint32_t>(entity);
        auto it = m_EntityToBodyMap.find(entIdVal);
        if (it != m_EntityToBodyMap.end())
        {
            const JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
            return ToWorld(JoltUtils::ToGLM(bodyInterface.GetLinearVelocity(it->second)));
        }
        return glm::vec3(0.0f);
    }

    // Angular velocity is radians / second, not a length: never scaled by the physics unit boundary.
    void JoltPhysics3DScene::SetAngularVelocity(Entity entity, const glm::vec3& velocity)
    {
        if (!m_PhysicsSystem || !entity)
            return;

        uint32_t entIdVal = static_cast<uint32_t>(entity);
        auto it = m_EntityToBodyMap.find(entIdVal);
        if (it != m_EntityToBodyMap.end())
        {
            JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
            bodyInterface.SetAngularVelocity(it->second, JoltUtils::ToJolt(velocity));
        }
    }

    glm::vec3 JoltPhysics3DScene::GetAngularVelocity(Entity entity) const
    {
        if (!m_PhysicsSystem || !entity)
            return glm::vec3(0.0f);

        uint32_t entIdVal = static_cast<uint32_t>(entity);
        auto it = m_EntityToBodyMap.find(entIdVal);
        if (it != m_EntityToBodyMap.end())
        {
            const JPH::BodyInterface& bodyInterface = m_PhysicsSystem->GetBodyInterface();
            return JoltUtils::ToGLM(bodyInterface.GetAngularVelocity(it->second));
        }
        return glm::vec3(0.0f);
    }

    void JoltPhysics3DScene::TakeContacts(std::vector<PhysicsContact3D>& out)
    {
        out.clear();
        if (!m_ContactEvents)
            return;
        m_ContactEvents->Take(m_TakenContacts);
        out.reserve(m_TakenContacts.size());
        auto entityOf = [this](JPH::BodyID body) {
            const auto found = m_BodyToEntityMap.find(body.GetIndexAndSequenceNumber());
            return found != m_BodyToEntityMap.end() ? found->second : Entity{};
        };
        for (const JoltContactEvents::Contact& contact : m_TakenContacts)
        {
            PhysicsContact3D& result = out.emplace_back();
            result.A = entityOf(contact.Body1);
            result.B = entityOf(contact.Body2);
            result.Position = ToWorld(JoltUtils::ToGLMPosition(contact.Position));
            result.Normal = JoltUtils::ToGLM(contact.Normal);
            result.ApproachSpeed = contact.ApproachSpeed / NativeUnitsPerMeter();
            result.Began = contact.Began;
        }
    }

    void JoltPhysics3DScene::TakeContactEnds(std::vector<std::pair<UUID, UUID>>& out)
    {
        out = std::move(m_DestroyedEnds);
        m_DestroyedEnds.clear();
        if (!m_ContactEvents || !m_PhysicsSystem)
            return;
        const JPH::BodyInterface& bodies = m_PhysicsSystem->GetBodyInterface();
        m_ContactEvents->TakeEnds(m_TakenEnds, [&](JPH::BodyID body1, JPH::BodyID body2)
        {
            return bodies.IsAdded(body1) && bodies.IsAdded(body2) && !bodies.IsActive(body1) && !bodies.IsActive(body2);
        });
        for (const auto& [body1, body2] : m_TakenEnds)
        {
            const auto first = m_BodyToEntityMap.find(body1.GetIndexAndSequenceNumber());
            const auto second = m_BodyToEntityMap.find(body2.GetIndexAndSequenceNumber());
            if (first != m_BodyToEntityMap.end() && second != m_BodyToEntityMap.end())
                out.emplace_back(first->second.GetUUID(), second->second.GetUUID());
        }
    }

} // namespace Nox
