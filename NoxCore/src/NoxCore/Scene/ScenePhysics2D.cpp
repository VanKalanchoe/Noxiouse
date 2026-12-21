// The scene's 2D physics (Box2D): bodies, colliders, characters, joints, contact events. Split from Scene.cpp.
#include "Scene.h"

#include "Components.h"
#include "Entity.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Physics/Physics2D.h"
#include "NoxCore/Spline/SplineMeshBuilder.h"

#include <algorithm>
#include <cfloat>

namespace Nox
{
    void Scene::UpdatePhysics2D()
    {
        if (!m_FrameInput.StepPhysics)
            return;

        constexpr int32_t subStepCount = 4;
        b2World_Step(m_PhysicsWorldID, m_FrameInput.Timestep, subStepCount);

        // Retrieve Transform from Box2D
        auto view = m_Registry.view<RigidBody2DComponent, TransformComponent, DirtyTransformComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : view)
        {
            auto [rigidBody, transform, dirty] = view.get<RigidBody2DComponent, TransformComponent, DirtyTransformComponent>(entity);

            b2BodyId body = rigidBody.RuntimeBody;
            if (!b2Body_IsValid(body))
                continue;
            const b2Vec2 position = b2Body_GetPosition(body);
            transform.Translation.x = position.x;
            transform.Translation.y = position.y;
            transform.Rotation.z = b2Rot_GetAngle(b2Body_GetRotation(body));
            dirty.isDirty = true;
        }
    }

    void Scene::OnPhysics2DStart()
    {
        auto view = m_Registry.view<RigidBody2DComponent>(entt::exclude<InactiveInHierarchyComponent>);
        // Box2D works in the world's units: its tolerances follow the project's units per meter, gravity and speeds are converted.
        b2SetLengthUnitsPerMeter(WorldUnits::PerMeter());
        b2WorldDef worldDef = b2DefaultWorldDef();
        worldDef.gravity = b2Vec2{ 0.0f, -WorldUnits::FromMeters(9.81f) };
        // Restitution threshold is a world setting in Box2D: the smallest of the colliders' (a bouncy ball keeps bouncing).
        float restitutionThreshold = FLT_MAX;
        for (auto e : view)
        {
            Entity entity = {e, this};
            if (entity.HasComponent<BoxCollider2DComponent>())
                restitutionThreshold = std::min(restitutionThreshold, entity.GetComponent<BoxCollider2DComponent>().RestitutionThreshold);
            if (entity.HasComponent<CircleCollider2DComponent>())
                restitutionThreshold = std::min(restitutionThreshold, entity.GetComponent<CircleCollider2DComponent>().RestitutionThreshold);
        }
        if (restitutionThreshold != FLT_MAX)
            worldDef.restitutionThreshold = WorldUnits::FromMeters(std::max(restitutionThreshold, 0.0f));
        m_PhysicsWorldID = b2CreateWorld(&worldDef);

        for (auto e : view)
            CreatePhysics2DBody(Entity(e, this));

        // Standalone SplineCollider2DComponent entities (without a RigidBody2DComponent) get an automatic static body.
        auto standaloneSplines = m_Registry.view<SplineCollider2DComponent>(entt::exclude<RigidBody2DComponent, InactiveInHierarchyComponent>);
        for (auto e : standaloneSplines)
        {
            Entity entity(e, this);
            auto& transform = entity.GetComponent<TransformComponent>();
            auto& sc2d = entity.GetComponent<SplineCollider2DComponent>();
            b2BodyDef bodyDef = b2DefaultBodyDef();
            bodyDef.type = b2_staticBody;
            bodyDef.position = b2Vec2{ static_cast<float>(transform.Translation.x), static_cast<float>(transform.Translation.y) };
            bodyDef.rotation = b2MakeRot(transform.Rotation.z);
            sc2d.RuntimeStandaloneBody = b2CreateBody(m_PhysicsWorldID, &bodyDef);
            CreateSplineCollider2DChain(entity, sc2d.RuntimeStandaloneBody);
        }
    }

    void Scene::CreateSplineCollider2DChain(Entity entity, b2BodyId body)
    {
        if (!entity.HasComponent<SplineCollider2DComponent>())
            return;
        auto& sc2d = entity.GetComponent<SplineCollider2DComponent>();
        const auto& transform = entity.GetComponent<TransformComponent>();

        entt::entity splineHandle = entt::null;
        if (sc2d.SplineEntity != 0)
        {
            auto it = m_EntityMap.find(sc2d.SplineEntity);
            if (it != m_EntityMap.end() && m_Registry.valid(it->second) && m_Registry.all_of<SplineComponent>(it->second))
                splineHandle = it->second;
        }
        else if (entity.HasComponent<SplineComponent>())
        {
            splineHandle = static_cast<entt::entity>(entity);
        }
        else if (entity.HasComponent<RelationshipComponent>())
        {
            const UUID parentId = entity.GetComponent<RelationshipComponent>().Parent;
            auto it = m_EntityMap.find(parentId);
            if (it != m_EntityMap.end() && m_Registry.valid(it->second) && m_Registry.all_of<SplineComponent>(it->second))
                splineHandle = it->second;
        }
        if (splineHandle == entt::null)
            return;

        auto& splineComp = m_Registry.get<SplineComponent>(splineHandle);
        splineComp.SyncCurveSettings();
        const bool isLoop = sc2d.IsLoop || splineComp.Curve.IsClosed();
        glm::vec2 ghost1{ 0.0f }, ghost2{ 0.0f };
        const std::vector<glm::vec2> pts = SplineMeshBuilder::BuildCollider2DPoints(
            splineComp.Curve,
            sc2d.MaxError,
            sc2d.MaxSegmentLength,
            glm::vec2(transform.Scale.x, transform.Scale.y),
            isLoop,
            &ghost1,
            &ghost2);
        if (pts.size() < (isLoop ? 3u : 2u))
            return;

        std::vector<b2Vec2> b2Pts;
        b2Pts.reserve(pts.size());
        for (const glm::vec2& p : pts)
            b2Pts.push_back(b2Vec2{ p.x, p.y });

        b2SurfaceMaterial mat = b2DefaultSurfaceMaterial();
        mat.friction = sc2d.Friction;
        mat.restitution = sc2d.Restitution;
        mat.rollingResistance = sc2d.RollingResistance;
        mat.tangentSpeed = WorldUnits::FromMeters(sc2d.TangentSpeed);

        b2ChainDef chainDef = b2DefaultChainDef();
        chainDef.points = b2Pts.data();
        chainDef.pointCount = static_cast<int>(b2Pts.size());
        chainDef.ghost1 = b2Vec2{ ghost1.x, ghost1.y };
        chainDef.ghost2 = b2Vec2{ ghost2.x, ghost2.y };
        chainDef.materials = &mat;
        chainDef.materialCount = 1;
        chainDef.isLoop = isLoop;
        sc2d.RuntimeChain = b2CreateChain(body, &chainDef);
    }

    void Scene::CreatePhysics2DBody(Entity entity)
    {
        if (!entity.HasComponent<RigidBody2DComponent>())
            return;
        auto& transform = entity.GetComponent<TransformComponent>();
        auto& r2bd = entity.GetComponent<RigidBody2DComponent>();

        b2BodyDef bodyDef = b2DefaultBodyDef();;
        bodyDef.type = Utils::Rigidbody2DTypeToBox2DBody(r2bd.Type);
        // (2D physics stays single precision: Box2D is float)
        bodyDef.position = b2Vec2{static_cast<float>(transform.Translation.x), static_cast<float>(transform.Translation.y)};
        bodyDef.rotation = b2MakeRot(transform.Rotation.z); //i could set full rotation will see bodyde.rotation
        bodyDef.motionLocks.angularZ = r2bd.FixedRotation;

        b2BodyId body = b2CreateBody(m_PhysicsWorldID, &bodyDef);
        r2bd.RuntimeBody = body;

        if (entity.HasComponent<BoxCollider2DComponent>())
        {
            auto& bc2d = entity.GetComponent<BoxCollider2DComponent>();

            /*b2Polygon boxShape = b2MakeBox(bc2d.Size.x * transform.Scale.x, bc2d.Size.y * transform.Scale.y);*/

            b2Polygon boxShape = b2MakeOffsetBox
            (
                bc2d.Size.x * transform.Scale.x,
                bc2d.Size.y * transform.Scale.y,
                b2Vec2{bc2d.Offset.x * transform.Scale.x, bc2d.Offset.y * transform.Scale.y}, // the offset scales with the entity
                b2MakeRot(0.0f)
            );

            b2ShapeDef shapeDef = b2DefaultShapeDef();
            shapeDef.density = bc2d.Density;
            shapeDef.material.friction = bc2d.Friction;
            shapeDef.material.restitution = bc2d.Restitution;
            shapeDef.material.rollingResistance = bc2d.RollingResistance;
            shapeDef.material.tangentSpeed = WorldUnits::FromMeters(bc2d.TangentSpeed);
            b2ShapeId shapeID = b2CreatePolygonShape(body, &shapeDef, &boxShape);
        }

        if (entity.HasComponent<CircleCollider2DComponent>())
        {
            auto& cc2d = entity.GetComponent<CircleCollider2DComponent>();

            // A circle stays a circle: the larger of the two scales (a non-uniform scale cannot squash it); the offset scales.
            b2Circle circleShape;
            circleShape.center = b2Vec2{cc2d.Offset.x * transform.Scale.x, cc2d.Offset.y * transform.Scale.y};
            circleShape.radius = std::max(std::abs(transform.Scale.x), std::abs(transform.Scale.y)) * cc2d.Radius;

            b2ShapeDef shapeDef = b2DefaultShapeDef();
            shapeDef.density = cc2d.Density;
            shapeDef.material.friction = cc2d.Friction;
            shapeDef.material.restitution = cc2d.Restitution;
            shapeDef.material.rollingResistance = cc2d.RollingResistance;
            shapeDef.material.tangentSpeed = WorldUnits::FromMeters(cc2d.TangentSpeed);
            b2ShapeId shapeID = b2CreateCircleShape(body, &shapeDef, &circleShape);
        }

        if (entity.HasComponent<SplineCollider2DComponent>())
        {
            if (r2bd.Type == RigidBody2DComponent::BodyType::Static)
                CreateSplineCollider2DChain(entity, body);
            else
                NOX_CORE_WARN("SplineCollider2DComponent on '{}' requires a Static RigidBody2DComponent (Box2D chains are static-only)", entity.GetName());
        }
    }

    void Scene::OnPhysics2DStop()
    {
        for (auto e : m_Registry.view<SplineCollider2DComponent>())
        {
            auto& sc2d = m_Registry.get<SplineCollider2DComponent>(e);
            sc2d.RuntimeChain = b2_nullChainId;
            sc2d.RuntimeStandaloneBody = b2_nullBodyId;
        }
        b2DestroyWorld(m_PhysicsWorldID);
        m_PhysicsWorldID = b2_nullWorldId;
    }

    void Scene::Destroy2DBodies(Entity entity)
    {
        if (!entity.HasComponent<RigidBody2DComponent>())
            return;
        b2BodyId& body = entity.GetComponent<RigidBody2DComponent>().RuntimeBody;
        if (b2World_IsValid(m_PhysicsWorldID) && b2Body_IsValid(body))
            b2DestroyBody(body);
        body = b2_nullBodyId;
    }

    void Scene::DispatchPhysics2DEvents()
    {
    }
}
