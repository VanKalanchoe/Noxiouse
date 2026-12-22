// The 2D physics world: bodies from components, the tick, contacts and triggers, queries.
#include "Physics2DInternal.h"

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Physics/Physics2D.h" // (its Nox::Utils after the renderer's)

#include <algorithm>
#include <cfloat>
#include <iterator>
#include <unordered_set>

namespace Nox
{
    using namespace Physics2DDetail;

    namespace
    {
        constexpr int kSubSteps = 4;
        // A dynamic body whose colliders weigh nothing (triggers only, or none) still falls and is pushed: 1 kg.
        constexpr float kFallbackMass = 1.0f;

        bool Differs(double a, double b) { return std::abs(a - b) > 1e-9 * (1.0 + std::abs(a)); }
        bool AngleDiffers(double a, double b) { return std::abs(AngleDelta(a, b)) > 1e-6; }

        bool SameAffine(const Affine2& a, const Affine2& b)
        {
            auto close = [](const glm::dvec2& u, const glm::dvec2& v)
            {
                const double scale = 1.0 + std::max({ std::abs(u.x), std::abs(u.y), std::abs(v.x), std::abs(v.y) });
                return std::abs(u.x - v.x) < 1e-6 * scale && std::abs(u.y - v.y) < 1e-6 * scale;
            };
            return close(a.X, b.X) && close(a.Y, b.Y) && close(a.T, b.T);
        }

        bool HostsColliders(const entt::registry& registry, entt::entity entity) { return registry.any_of<RigidBody2DComponent, CharacterBody2DComponent>(entity); }

        b2Filter FilterOf(const Physics2DWorld::ShapeInfo& info, bool moving)
        {
            b2Filter filter = b2DefaultFilter();
            filter.categoryBits = info.Layer | (moving ? Physics2DWorld::MovableBit : 0ull);
            filter.maskBits = info.Trigger ? Physics2DWorld::TriggerQueryBit
                              : info.Fill  ? Physics2DWorld::SolidQueryBit
                                           : (info.Mask | Physics2DWorld::SolidQueryBit);
            filter.groupIndex = 0;
            return filter;
        }

        b2ShapeProxy ProxyOf(const PlacedShape& shape)
        {
            b2ShapeProxy proxy{};
            proxy.count = shape.Count;
            proxy.radius = shape.Radius;
            for (int i = 0; i < shape.Count; ++i)
                proxy.points[i] = ToB2(shape.Points[i]);
            return proxy;
        }
    }

    // ------------------------------------------------------------------------------------------------------------------ the world

    Physics2DWorld::Physics2DWorld(Scene& scene, entt::registry& registry)
        : m_Scene(scene), m_Registry(registry), m_UnitsPerMeter(WorldUnits::PerMeter()), m_FixedDelta(static_cast<float>(scene.GetSimScheduler().GetFixedDelta())),
          m_Links(std::make_unique<Links>()), m_Mover(std::make_unique<Mover>())
    {
        // Box2D works in the world's units: its tolerances follow the project's units per meter.
        b2SetLengthUnitsPerMeter(m_UnitsPerMeter);
        b2WorldDef definition = b2DefaultWorldDef();
        m_RestitutionThreshold = definition.restitutionThreshold;
        definition.hitEventThreshold = 1000.0f * m_UnitsPerMeter; // (the events themselves are not read, only the impact speeds they switch on)
        definition.workerCount = 1;
        definition.userData = this;
        m_World = b2CreateWorld(&definition);
        b2World_SetPreSolveCallback(m_World, &PreSolve, &PreContinuous, this);
        UpdateGravity();

        m_Building = true;
        auto markAll = [&]<typename... T>()
        {
            (
                [&]
                {
                    for (entt::entity entity : m_Registry.view<T>())
                        MarkChanged(entity);
                }(),
                ...);
        };
        markAll.template operator()<RigidBody2DComponent, CharacterBody2DComponent, BoxCollider2DComponent, CircleCollider2DComponent, CapsuleCollider2DComponent,
                                    PolygonCollider2DComponent, SplineCollider2DComponent, Joint2DComponent>();
        Sync();
        m_Building = false;
    }

    Physics2DWorld::~Physics2DWorld()
    {
        for (entt::entity entity : m_Registry.view<RigidBody2DComponent>())
            m_Registry.get<RigidBody2DComponent>(entity).RuntimeBody = b2_nullBodyId;
        for (entt::entity entity : m_Registry.view<CharacterBody2DComponent>())
            m_Registry.get<CharacterBody2DComponent>(entity).RuntimeBody = b2_nullBodyId;
        for (entt::entity entity : m_Registry.view<TilemapComponent>())
            m_Registry.get<TilemapComponent>(entity).RuntimeBody = b2_nullBodyId;
        for (entt::entity entity : m_Registry.view<Joint2DComponent>())
            m_Registry.get<Joint2DComponent>(entity).RuntimeJoint = b2_nullJointId;
        b2DestroyWorld(m_World);
    }

    b2BodyId Physics2DWorld::GroundBody()
    {
        if (!b2Body_IsValid(m_Ground))
        {
            const b2BodyDef definition = b2DefaultBodyDef();
            m_Ground = b2CreateBody(m_World, &definition);
        }
        return m_Ground;
    }

    glm::vec2 Physics2DWorld::GetGravity() { return ToGlm(b2World_GetGravity(m_World)); }

    void Physics2DWorld::SetGravity(const glm::vec2& gravity)
    {
        bool stored = false;
        for (entt::entity entity : m_Registry.view<Environment2DComponent>(entt::exclude<InactiveInHierarchyComponent>))
        {
            m_Registry.get<Environment2DComponent>(entity).Gravity = gravity / m_UnitsPerMeter;
            stored = true;
            break;
        }
        m_HasGravityOverride = !stored;
        m_GravityOverride = gravity;
        UpdateGravity();
    }

    void Physics2DWorld::UpdateGravity()
    {
        glm::vec2 gravity(0.0f, -9.81f * m_UnitsPerMeter);
        if (m_HasGravityOverride)
            gravity = m_GravityOverride;
        else
        {
            for (entt::entity entity : m_Registry.view<Environment2DComponent>(entt::exclude<InactiveInHierarchyComponent>))
            {
                gravity = m_Registry.get<Environment2DComponent>(entity).Gravity * m_UnitsPerMeter;
                break;
            }
        }
        if (gravity == ToGlm(b2World_GetGravity(m_World)))
            return;
        b2World_SetGravity(m_World, ToB2(gravity));
        for (const auto& body : m_Bodies) // what sleeps on the floor would stay there
            if (body->Motion == b2_dynamicBody)
                b2Body_SetAwake(body->Handle, true);
    }

    // -------------------------------------------------------------------------------------------------------- bodies from components

    bool Physics2DWorld::IsActive(entt::entity entity) const { return m_Registry.valid(entity) && !m_Registry.all_of<InactiveInHierarchyComponent>(entity); }

    void Physics2DWorld::MarkChanged(entt::entity entity) { m_Pending.push_back(entity); }

    std::vector<entt::entity> Physics2DWorld::TakePending() { return std::exchange(m_Pending, {}); }

    void Physics2DWorld::AddPending(std::span<const entt::entity> entities) { m_Pending.insert(m_Pending.end(), entities.begin(), entities.end()); }

    // Whose body the entity's colliders are part of: its own Rigidbody 2D or Character Body 2D, else the nearest one above it, else
    // they are static ones of their own.
    entt::entity Physics2DWorld::OwnerOf(entt::entity entity) const
    {
        for (entt::entity up = entity; up != entt::null; up = ParentOf(m_Scene, m_Registry, up))
            if (HostsColliders(m_Registry, up))
                return up;
        return entity;
    }

    Physics2DWorld::Body* Physics2DWorld::Find(entt::entity entity)
    {
        Sync();
        const auto it = m_ByEntity.find(entity);
        return it != m_ByEntity.end() ? it->second : nullptr;
    }

    Physics2DWorld::Body* Physics2DWorld::FindBodyOf(entt::entity entity)
    {
        const auto own = m_ByEntity.find(entity);
        if (own != m_ByEntity.end())
            return own->second;
        for (entt::entity up = entity; up != entt::null; up = ParentOf(m_Scene, m_Registry, up))
        {
            const auto it = m_ByEntity.find(up);
            if (it != m_ByEntity.end() && it->second->Type != Body::Kind::Static)
                return it->second;
        }
        return nullptr;
    }

    void Physics2DWorld::Sync()
    {
        if (m_Pending.empty())
            return;
        NOX_PROFILE_SCOPE("Physics 2D sync");
        const std::vector<entt::entity> pending = std::exchange(m_Pending, {});

        // A body that comes or goes takes the colliders below it along.
        std::vector<entt::entity> work;
        std::unordered_set<entt::entity> seen;
        auto add = [&](entt::entity entity)
        {
            if (seen.insert(entity).second)
                work.push_back(entity);
        };
        for (entt::entity entity : pending)
        {
            add(entity);
            const auto body = m_ByEntity.find(entity);
            const bool valid = m_Registry.valid(entity);
            if (!valid || !(HostsColliders(m_Registry, entity) || (body != m_ByEntity.end() && body->second->Type != Body::Kind::Static)))
                continue;
            std::vector<entt::entity> below{ entity };
            while (!below.empty())
            {
                const entt::entity parent = below.back();
                below.pop_back();
                const auto* relationship = m_Registry.try_get<RelationshipComponent>(parent);
                if (!relationship)
                    continue;
                for (UUID id : relationship->Children)
                {
                    const Entity child = m_Scene.GetEntityByUUID(id);
                    if (!child)
                        continue;
                    if (HasCollider2D(m_Registry, child))
                        add(child);
                    below.push_back(child);
                }
            }
        }

        std::vector<entt::entity> rebuild;
        std::unordered_set<entt::entity> rebuilding;
        auto markShapes = [&](entt::entity entity)
        {
            if (entity != entt::null && rebuilding.insert(entity).second)
                rebuild.push_back(entity);
        };
        for (entt::entity entity : work)
        {
            const bool active = IsActive(entity);
            const bool host = active && HostsColliders(m_Registry, entity);
            const entt::entity owner = active && HasCollider2D(m_Registry, entity) ? OwnerOf(entity) : entt::entity{ entt::null };
            const auto before = m_ColliderOwners.find(entity);
            if (before != m_ColliderOwners.end())
            {
                markShapes(before->second);
                m_ColliderOwners.erase(before);
            }
            const auto existing = m_ByEntity.find(entity);
            const bool geometry = active && existing != m_ByEntity.end() && existing->second->HasGeometry && m_Registry.all_of<TilemapComponent>(entity);
            if (host || owner == entity || geometry)
            {
                EnsureBody(entity);
                markShapes(entity);
            }
            else if (existing != m_ByEntity.end())
                DestroyBody(entity);
            if (owner != entt::null)
            {
                m_ColliderOwners[entity] = owner;
                EnsureBody(owner);
                markShapes(owner);
            }
        }
        for (entt::entity entity : rebuild)
        {
            const auto it = m_ByEntity.find(entity);
            if (it == m_ByEntity.end())
                continue;
            ApplySettings(*it->second);
            RebuildShapes(*it->second);
        }
        UpdateLists();
        UpdateJoints();
    }

    Physics2DWorld::Body& Physics2DWorld::EnsureBody(entt::entity entity)
    {
        const auto kind = m_Registry.all_of<CharacterBody2DComponent>(entity) ? Body::Kind::Character
                          : m_Registry.all_of<RigidBody2DComponent>(entity)   ? Body::Kind::Rigid
                                                                              : Body::Kind::Static;
        if (const auto it = m_ByEntity.find(entity); it != m_ByEntity.end())
        {
            if (it->second->Type != kind)
            {
                it->second->Type = kind;
                it->second->SettingsHash = 0;
                it->second->MovedStatic = false;
            }
            return *it->second;
        }

        auto owned = std::make_unique<Body>();
        Body& body = *owned;
        body.Entity = entity;
        body.ID = m_Registry.get<IDComponent>(entity).ID;
        body.Type = kind;
        const Pose pose = PoseOf(entity);
        body.Current = body.Previous = body.Known = body.Shown = body.StepStart = body.Before = pose;
        if (const auto* transform = m_Registry.try_get<TransformComponent>(entity))
        {
            body.Local = { transform->Translation.x, transform->Translation.y };
            body.LocalAngle = transform->Rotation.z;
        }
        b2BodyDef definition = b2DefaultBodyDef();
        definition.type = b2_staticBody;
        definition.position = ToB2(pose.Position);
        definition.rotation = b2MakeRot(static_cast<float>(std::remainder(pose.Angle, 6.283185307179586)));
        definition.userData = &body;
        body.Handle = b2CreateBody(m_World, &definition);
        m_ByEntity[entity] = &body;
        m_Bodies.push_back(std::move(owned));
        m_ListsDirty = true;
        return body;
    }

    void Physics2DWorld::ReleaseContacts(Body& body, bool keep)
    {
        for (auto it = m_Links->Contacts.begin(); it != m_Links->Contacts.end();)
        {
            Links::Contact& contact = it->second;
            if (contact.A != &body && contact.B != &body)
            {
                ++it;
                continue;
            }
            for (uint32_t i = 0; i < contact.KeyCount; ++i)
                m_Links->Remove(contact.Keys[i], !keep, m_Events);
            it = m_Links->Contacts.erase(it);
        }
    }

    void Physics2DWorld::DestroyBody(entt::entity entity)
    {
        const auto found = m_ByEntity.find(entity);
        if (found == m_ByEntity.end())
            return;
        Body& body = *found->second;
        ReleaseContacts(body, false);

        // What it touched as a character, and characters that touched it.
        for (const Body::Touch& touch : body.Touching)
        {
            m_Links->Remove({ body.Entity, touch.Entity }, true, m_Events);
            m_Links->Remove({ touch.Entity, body.Entity }, true, m_Events);
        }
        for (const auto& other : m_Bodies)
        {
            if (other->Platform == entity)
                other->Platform = entt::null;
            std::erase_if(other->NewTouches, [&](const auto& touch) { return touch.first.Entity == entity; });
            for (size_t i = 0; i < other->Touching.size();)
            {
                if (other->Touching[i].Entity != entity)
                {
                    ++i;
                    continue;
                }
                m_Links->Remove({ other->Entity, entity }, true, m_Events);
                m_Links->Remove({ entity, other->Entity }, true, m_Events);
                other->Touching.erase(other->Touching.begin() + static_cast<ptrdiff_t>(i));
            }
        }
        // Triggers it was in, and what was in its own.
        std::erase_if(m_Links->Inside, [&](const Links::Report& report)
        {
            if (!body.Owns(report.Target) && !body.Owns(report.Other))
                return false;
            m_Events.push_back({ PhysicsScriptEvent::TriggerExit2D, report.Target, report.OtherId });
            return true;
        });

        if (m_Registry.valid(entity))
        {
            if (auto* rigid = m_Registry.try_get<RigidBody2DComponent>(entity))
                rigid->RuntimeBody = b2_nullBodyId;
            if (auto* character = m_Registry.try_get<CharacterBody2DComponent>(entity))
            {
                character->RuntimeBody = b2_nullBodyId;
                character->OnFloor = character->OnWall = character->OnCeiling = false;
            }
            if (auto* tilemap = m_Registry.try_get<TilemapComponent>(entity))
                tilemap->RuntimeBody = b2_nullBodyId;
        }
        std::erase_if(m_ColliderOwners, [&](const auto& entry) { return entry.second == entity; });
        b2DestroyBody(body.Handle); // (its joints with it: UpdateJoints finds them gone)
        std::erase(m_Movable, &body);
        m_ByEntity.erase(found);
        std::erase_if(m_Bodies, [&](const std::unique_ptr<Body>& owned) { return owned.get() == &body; });
        m_ListsDirty = true;
    }

    void Physics2DWorld::OnEntityDestroyed(entt::entity entity)
    {
        std::erase(m_Pending, entity);
        const auto owner = m_ColliderOwners.find(entity);
        if (owner != m_ColliderOwners.end() && owner->second != entity)
        {
            // One of several colliders of a body above: the body stays, without it. Triggers of its own end here.
            std::erase_if(m_Links->Inside, [&](const Links::Report& report)
            {
                if (report.Target != entity && report.Other != entity)
                    return false;
                m_Events.push_back({ PhysicsScriptEvent::TriggerExit2D, report.Target, report.OtherId });
                return true;
            });
            m_Pending.push_back(owner->second);
            m_ColliderOwners.erase(owner);
        }
        // (its children's colliders: each child is destroyed by itself, or stays and is marked by the change of its parent)
        DestroyBody(entity);
    }

    void Physics2DWorld::UpdateFilters(Body& body)
    {
        const int count = b2Body_GetShapeCount(body.Handle);
        std::vector<b2ShapeId> shapes(static_cast<size_t>(count));
        b2Body_GetShapes(body.Handle, shapes.data(), count);
        for (b2ShapeId shape : shapes)
        {
            const auto* info = static_cast<const ShapeInfo*>(b2Shape_GetUserData(shape));
            const b2Filter filter = FilterOf(*info, body.IsMoving());
            const b2Filter now = b2Shape_GetFilter(shape);
            if (now.categoryBits != filter.categoryBits || now.maskBits != filter.maskBits)
                b2Shape_SetFilter(shape, filter);
        }
    }

    void Physics2DWorld::EnsureMass(Body& body)
    {
        if (body.Motion != b2_dynamicBody || b2Body_GetMass(body.Handle) > 0.0f)
            return;
        b2MassData mass{};
        mass.mass = kFallbackMass;
        mass.rotationalInertia = 0.125f * kFallbackMass * m_UnitsPerMeter * m_UnitsPerMeter; // (a disc of half a meter)
        b2Body_SetMassData(body.Handle, mass);
    }

    void Physics2DWorld::UpdateMobility(Body& body)
    {
        b2BodyType motion = body.MovedStatic ? b2_kinematicBody : b2_staticBody;
        if (body.Type == Body::Kind::Character)
            motion = b2_kinematicBody;
        else if (body.Type == Body::Kind::Rigid)
        {
            const auto type = m_Registry.get<RigidBody2DComponent>(body.Entity).Type;
            if (type != RigidBody2DComponent::BodyType::Static)
                motion = Utils::Rigidbody2DTypeToBox2DBody(type);
        }
        if (motion == body.Motion)
            return;
        // Chains are one-sided and need a still or guided body: a dynamic one gets plain segments.
        body.ShapesDirty |= (motion == b2_dynamicBody) != (body.Motion == b2_dynamicBody);
        body.Motion = motion;
        b2Body_SetType(body.Handle, motion);
        b2Body_WakeTouching(body.Handle);
        if (motion == b2_staticBody)
            body.Current = body.Previous = body.StepStart = body.Known;
        UpdateFilters(body);
        EnsureMass(body);
        m_ListsDirty = true;
    }

    void Physics2DWorld::ApplySettings(Body& body)
    {
        uint32_t layer = 1, mask = 0xFFFFFFFFu;
        uint64_t hash = Mix(uint64_t(23), static_cast<uint64_t>(body.Type) << 1 | static_cast<uint64_t>(body.MovedStatic));
        const RigidBody2DComponent* rigid = body.Type == Body::Kind::Rigid ? &m_Registry.get<RigidBody2DComponent>(body.Entity) : nullptr;
        if (rigid)
        {
            layer = rigid->Layer;
            mask = rigid->Mask;
            hash = Mix(Mix(Mix(hash, rigid->GravityScale), rigid->LinearDamping), rigid->AngularDamping);
            hash = Mix(hash, static_cast<uint64_t>(rigid->Type) << 3 | static_cast<uint64_t>(rigid->FixedRotation) << 2 | static_cast<uint64_t>(rigid->AllowSleeping) << 1 |
                                 static_cast<uint64_t>(rigid->Continuous));
        }
        else if (body.Type == Body::Kind::Character)
        {
            const auto& character = m_Registry.get<CharacterBody2DComponent>(body.Entity);
            layer = character.Layer;
            mask = character.Mask;
        }
        hash = Mix(Mix(hash, static_cast<uint64_t>(layer)), static_cast<uint64_t>(mask)) | 1u;
        if (hash == body.SettingsHash)
            return;
        body.SettingsHash = hash;

        if (auto* component = m_Registry.try_get<RigidBody2DComponent>(body.Entity))
            component->RuntimeBody = body.Handle;
        if (auto* component = m_Registry.try_get<CharacterBody2DComponent>(body.Entity))
            component->RuntimeBody = body.Handle;
        UpdateMobility(body);
        body.Continuous = rigid && rigid->Continuous;
        b2MotionLocks locks{};
        locks.angularZ = rigid && rigid->FixedRotation;
        b2Body_SetMotionLocks(body.Handle, locks);
        b2Body_SetGravityScale(body.Handle, rigid ? rigid->GravityScale : 1.0f);
        b2Body_SetLinearDamping(body.Handle, rigid ? std::max(rigid->LinearDamping, 0.0f) : 0.0f);
        b2Body_SetAngularDamping(body.Handle, rigid ? std::max(rigid->AngularDamping, 0.0f) : 0.0f);
        b2Body_EnableSleeping(body.Handle, SleepAllowed(body) && !body.Drifts);
        b2Body_SetBullet(body.Handle, body.Continuous);
        EnsureMass(body);
        if (body.Motion == b2_dynamicBody)
            b2Body_SetAwake(body.Handle, true);
        bool filters = false;
        for (const auto& info : body.Infos)
        {
            if (info->IsGeometry || (info->Layer == layer && info->Mask == mask))
                continue;
            info->Layer = layer;
            info->Mask = mask;
            filters = true;
        }
        if (filters)
            UpdateFilters(body);
    }

    void Physics2DWorld::ApplySettings(entt::entity entity)
    {
        if (Body* body = Find(entity))
        {
            ApplySettings(*body);
            if (body->ShapesDirty)
                RebuildShapes(*body);
        }
    }

    namespace
    {
        // Where a collider is on its body, scaled like the body: the same however the body moves.
        Affine2 ColliderKey(Scene& scene, entt::registry& registry, entt::entity body, entt::entity collider)
        {
            Affine2 key;
            for (entt::entity up = collider; up != entt::null && up != body; up = ParentOf(scene, registry, up))
                if (const auto* transform = registry.try_get<TransformComponent>(up))
                    key = LocalAffine(*transform) * key;
            glm::dvec2 scale(1.0);
            for (entt::entity up = body; up != entt::null; up = ParentOf(scene, registry, up))
                if (const auto* transform = registry.try_get<TransformComponent>(up))
                    scale *= glm::dvec2(transform->Scale.x, transform->Scale.y);
            const Affine2 scaling{ { scale.x, 0.0 }, { 0.0, scale.y }, { 0.0, 0.0 } };
            return scaling * key;
        }
    }

    void Physics2DWorld::RebuildShapes(Body& body)
    {
        body.ShapesDirty = false;
        ReleaseContacts(body, true);
        for (b2ChainId chain : body.Chains)
            b2DestroyChain(chain);
        for (b2ShapeId shape : body.Shapes)
            if (b2Shape_IsValid(shape)) // (a chain's are gone with it)
                b2DestroyShape(shape, false);
        body.Chains.clear();
        body.Shapes.clear();
        body.Triggers.clear();
        body.Colliders.clear();
        std::erase_if(body.Infos, [](const std::unique_ptr<ShapeInfo>& info) { return !info->IsGeometry; });

        uint32_t layer = 1, mask = 0xFFFFFFFFu;
        if (body.Type == Body::Kind::Rigid)
        {
            const auto& rigid = m_Registry.get<RigidBody2DComponent>(body.Entity);
            layer = rigid.Layer;
            mask = rigid.Mask;
        }
        else if (body.Type == Body::Kind::Character)
        {
            const auto& character = m_Registry.get<CharacterBody2DComponent>(body.Entity);
            layer = character.Layer;
            mask = character.Mask;
        }

        // Its own colliders and those of the entities below it, as far as they have no body of their own.
        std::vector<entt::entity> entities{ body.Entity };
        if (body.Type != Body::Kind::Static)
        {
            for (size_t i = 0; i < entities.size(); ++i)
            {
                const auto* relationship = m_Registry.try_get<RelationshipComponent>(entities[i]);
                if (!relationship)
                    continue;
                for (UUID id : relationship->Children)
                {
                    const Entity child = m_Scene.GetEntityByUUID(id);
                    if (child && IsActive(child) && !HostsColliders(m_Registry, child))
                        entities.push_back(child);
                }
            }
        }

        const Pose pose = PoseOf(body.Entity);
        Affine2 toBody = Affine2::Rotation(-pose.Angle);
        const float slop = 0.005f * m_UnitsPerMeter;
        const float area = m_UnitsPerMeter * m_UnitsPerMeter;
        std::vector<ColliderShape> shapes;
        for (entt::entity entity : entities)
        {
            if (!HasCollider2D(m_Registry, entity))
                continue;
            m_ColliderOwners[entity] = body.Entity;
            body.Colliders.push_back({ entity, ColliderKey(m_Scene, m_Registry, body.Entity, entity), HashColliders(m_Scene, m_Registry, entity) });
            Affine2 placed = WorldAffine(m_Scene, m_Registry, entity);
            placed.T -= pose.Position;
            shapes.clear();
            BuildColliderShapes(m_Scene, m_Registry, entity, toBody * placed, slop, shapes);
            for (const ColliderShape& shape : shapes)
            {
                auto owned = std::make_unique<ShapeInfo>();
                ShapeInfo& info = *owned;
                info.Owner = &body;
                info.Collider = entity;
                info.ColliderId = m_Registry.get<IDComponent>(entity).ID;
                info.Layer = layer;
                info.Mask = mask;
                info.Trigger = shape.Trigger;
                info.OneWay = shape.OneWay;
                info.Up = shape.Up;
                body.Infos.push_back(std::move(owned));

                b2ShapeDef definition = b2DefaultShapeDef();
                definition.userData = &info;
                definition.density = shape.Trigger ? 0.0f : std::max(shape.Density, 0.0f) / area; // kg/m^2
                definition.material.friction = std::max(shape.Friction, 0.0f);
                definition.material.restitution = std::max(shape.Restitution, 0.0f);
                definition.material.rollingResistance = std::max(shape.RollingResistance, 0.0f);
                definition.material.tangentSpeed = shape.TangentSpeed * m_UnitsPerMeter;
                definition.filter = FilterOf(info, body.IsMoving());
                definition.enableContactEvents = !shape.Trigger;
                definition.enableHitEvents = !shape.Trigger;
                definition.enablePreSolveEvents = shape.OneWay;
                definition.invokeContactCreation = !m_Building;
                definition.updateBodyMass = false;
                if (!shape.Trigger && shape.Restitution > 0.0f && shape.RestitutionThreshold * m_UnitsPerMeter < m_RestitutionThreshold)
                {
                    // One value for the world in Box2D: the smallest of what bounces (a bouncy ball keeps bouncing).
                    m_RestitutionThreshold = std::max(shape.RestitutionThreshold, 0.0f) * m_UnitsPerMeter;
                    b2World_SetRestitutionThreshold(m_World, m_RestitutionThreshold);
                }

                auto keep = [&](b2ShapeId id)
                {
                    body.Shapes.push_back(id);
                    if (shape.Trigger)
                        body.Triggers.push_back(id);
                };
                switch (shape.Type)
                {
                    case ColliderShape::Kind::Circle:
                    {
                        const b2Circle circle{ ToB2(shape.Points[0]), shape.Radius };
                        keep(b2CreateCircleShape(body.Handle, &definition, &circle));
                        break;
                    }
                    case ColliderShape::Kind::Capsule:
                    {
                        const b2Capsule capsule{ ToB2(shape.Points[0]), ToB2(shape.Points[1]), shape.Radius };
                        keep(b2CreateCapsuleShape(body.Handle, &definition, &capsule));
                        break;
                    }
                    case ColliderShape::Kind::Polygon:
                    {
                        std::array<b2Vec2, B2_MAX_POLYGON_VERTICES> points{};
                        const int count = static_cast<int>(std::min<size_t>(shape.Points.size(), points.size()));
                        for (int i = 0; i < count; ++i)
                            points[static_cast<size_t>(i)] = ToB2(shape.Points[static_cast<size_t>(i)]);
                        const b2Hull hull = b2ComputeHull(points.data(), count);
                        if (hull.count < 3)
                            break; // (thinner than physics can tell)
                        const b2Polygon polygon = b2MakePolygon(&hull, 0.0f);
                        keep(b2CreatePolygonShape(body.Handle, &definition, &polygon));
                        break;
                    }
                    case ColliderShape::Kind::Chain:
                    {
                        std::vector<b2Vec2> points;
                        points.reserve(shape.Points.size());
                        for (const glm::vec2& point : shape.Points)
                            points.push_back(ToB2(point));
                        if (shape.Trigger || body.Motion == b2_dynamicBody)
                        {
                            const size_t count = shape.Loop ? points.size() : points.size() - 1;
                            for (size_t i = 0; i < count; ++i)
                            {
                                const b2Segment segment{ points[i], points[(i + 1) % points.size()] };
                                keep(b2CreateSegmentShape(body.Handle, &definition, &segment));
                            }
                            break;
                        }
                        b2ChainDef chain = b2DefaultChainDef();
                        chain.userData = &info;
                        chain.filter = definition.filter;
                        chain.materials = &definition.material;
                        chain.materialCount = 1;
                        chain.isLoop = shape.Loop;
                        for (int side = 0; side < (shape.TwoSided ? 2 : 1); ++side)
                        {
                            chain.points = points.data();
                            chain.pointCount = static_cast<int>(points.size());
                            chain.ghost1 = ToB2(side == 0 ? shape.Ghost1 : shape.Ghost2);
                            chain.ghost2 = ToB2(side == 0 ? shape.Ghost2 : shape.Ghost1);
                            const b2ChainId id = b2CreateChain(body.Handle, &chain);
                            body.Chains.push_back(id);
                            std::vector<b2ShapeId> segments(static_cast<size_t>(b2Chain_GetSegmentCount(id)));
                            b2Chain_GetSegments(id, segments.data(), static_cast<int>(segments.size()));
                            for (b2ShapeId segment : segments)
                            {
                                b2Shape_EnablePreSolveEvents(segment, shape.OneWay);
                                body.Shapes.push_back(segment);
                            }
                            std::reverse(points.begin(), points.end());
                        }
                        break;
                    }
                }
            }
        }
        if (body.Motion == b2_dynamicBody)
        {
            b2Body_UpdateMassFromShapes(body.Handle);
            EnsureMass(body);
            b2Body_SetAwake(body.Handle, true);
        }
    }

    void Physics2DWorld::CheckComponents()
    {
        for (size_t i = 0; i < m_Bodies.size(); ++i)
        {
            Body& body = *m_Bodies[i];
            ApplySettings(body);
            bool changed = body.ShapesDirty;
            for (const Body::ColliderState& collider : body.Colliders)
            {
                if (changed)
                    break;
                if (!m_Registry.valid(collider.Entity))
                    continue;
                changed = HashColliders(m_Scene, m_Registry, collider.Entity) != collider.Hash ||
                          !SameAffine(ColliderKey(m_Scene, m_Registry, body.Entity, collider.Entity), collider.Key);
            }
            if (changed)
                RebuildShapes(body);
        }
        // Put below another parent: the colliders may be another body's now.
        for (const auto& [entity, owner] : m_ColliderOwners)
            if (m_Registry.valid(entity) && OwnerOf(entity) != owner)
                m_Pending.push_back(entity);
        if (!m_Pending.empty())
            std::sort(m_Pending.begin(), m_Pending.end()); // (a map's order is not the same every run)
        Sync();
        UpdateJoints();
    }

    void Physics2DWorld::UpdateLists()
    {
        m_ListsDirty = false;
        m_Movable.clear();
        for (const auto& body : m_Bodies)
        {
            body->Depth = 0;
            body->Follower = false;
            for (entt::entity up = ParentOf(m_Scene, m_Registry, body->Entity); up != entt::null; up = ParentOf(m_Scene, m_Registry, up))
            {
                ++body->Depth;
                const auto it = m_ByEntity.find(up);
                body->Follower |= it != m_ByEntity.end() && it->second->IsMoving();
            }
            if (body->IsMoving() || body->Follower)
                m_Movable.push_back(body.get());
        }
        std::stable_sort(m_Movable.begin(), m_Movable.end(), [](const Body* a, const Body* b) { return a->Depth < b->Depth; });
    }

    // -------------------------------------------------------------------------------------------------------------------- geometry

    b2BodyId Physics2DWorld::CreateGeometryBody(entt::entity entity)
    {
        Sync();
        if (!IsActive(entity))
            return b2_nullBodyId;
        Body& body = EnsureBody(entity);
        body.HasGeometry = true;
        ApplySettings(body);
        return body.Handle;
    }

    b2ShapeDef Physics2DWorld::GeometryShapeDef(entt::entity entity, uint32_t layer, uint32_t mask, Geometry kind)
    {
        Body& body = EnsureBody(entity);
        const bool oneWay = kind == Geometry::OneWay, fill = kind == Geometry::Fill;
        ShapeInfo* info = nullptr;
        for (const auto& existing : body.Infos)
            if (existing->IsGeometry && existing->Layer == layer && existing->Mask == mask && existing->OneWay == oneWay && existing->Fill == fill)
                info = existing.get();
        if (!info)
        {
            body.Infos.push_back(std::make_unique<ShapeInfo>());
            info = body.Infos.back().get();
            info->Owner = &body;
            info->Collider = entity;
            info->ColliderId = body.ID;
            info->Layer = layer;
            info->Mask = mask;
            info->OneWay = oneWay;
            info->Fill = fill;
            info->IsGeometry = true;
        }
        b2ShapeDef definition = b2DefaultShapeDef();
        definition.userData = info;
        definition.density = 0.0f;
        definition.filter = FilterOf(*info, body.IsMoving());
        definition.enableContactEvents = !fill;
        definition.enableHitEvents = !fill;
        definition.enablePreSolveEvents = oneWay;
        definition.invokeContactCreation = !fill;
        definition.updateBodyMass = false;
        return definition;
    }

    b2ChainDef Physics2DWorld::GeometryChainDef(entt::entity entity, uint32_t layer, uint32_t mask, Geometry kind)
    {
        const b2ShapeDef shape = GeometryShapeDef(entity, layer, mask, kind);
        b2ChainDef definition = b2DefaultChainDef();
        definition.userData = shape.userData;
        definition.filter = shape.filter;
        if (kind == Geometry::OneWay)
            EnsureBody(entity).OneWayGeometry = true;
        return definition;
    }

    // --------------------------------------------------------------------------------------------------------- transforms and poses

    Physics2DWorld::Pose Physics2DWorld::PoseOf(entt::entity entity) const
    {
        const auto* transform = m_Registry.try_get<TransformComponent>(entity);
        if (!transform)
            return {};
        const glm::dvec2 local(transform->Translation.x, transform->Translation.y);
        const auto* relationship = m_Registry.try_get<RelationshipComponent>(entity);
        if (!relationship || relationship->Parent == 0)
            return { local, transform->Rotation.z };
        const ParentSpace above = SpaceAbove(m_Scene, m_Registry, entity);
        return { above.Affine.Point(local), above.Angle + above.Sign * static_cast<double>(transform->Rotation.z) };
    }

    // The body is there now, not on its way.
    void Physics2DWorld::Place(Body& body, const Pose& pose)
    {
        body.Current = body.Previous = body.Shown = body.StepStart = body.Before = pose;
        body.HandVelocity = glm::vec2(0.0f);
        body.HandAngular = 0.0f;
        b2Body_SetTransform(body.Handle, ToB2(pose.Position), b2MakeRot(static_cast<float>(std::remainder(pose.Angle, 6.283185307179586))));
        if (body.Motion == b2_dynamicBody)
            b2Body_SetAwake(body.Handle, true);
        else
            b2Body_WakeTouching(body.Handle);
    }

    // The transform was written by someone else (a script, a timeline, the editor): the body goes there. Per axis: a script that sets
    // only x keeps the y the physics has.
    void Physics2DWorld::PullTransform(Body& body, bool showingCurrent)
    {
        const auto* transform = m_Registry.try_get<TransformComponent>(body.Entity);
        if (!transform)
            return;
        const auto* relationship = m_Registry.try_get<RelationshipComponent>(body.Entity);
        const bool child = relationship && relationship->Parent != 0;
        const glm::dvec2 local(transform->Translation.x, transform->Translation.y);
        const double localAngle = transform->Rotation.z;
        // A dynamic body does not follow its parent; one below another body follows where that body is, not where it is drawn.
        if (child && (body.Motion == b2_dynamicBody || (body.Follower && !showingCurrent)) && local == body.Local && localAngle == body.LocalAngle)
            return;
        const Pose now = child ? PoseOf(body.Entity) : Pose{ local, localAngle };
        const bool x = Differs(body.Known.Position.x, now.Position.x), y = Differs(body.Known.Position.y, now.Position.y);
        const bool angle = AngleDiffers(body.Known.Angle, now.Angle);
        body.Local = local;
        body.LocalAngle = localAngle;
        if (!x && !y && !angle)
            return;
        body.Known = now;
        Pose pose = body.Current;
        if (x)
            pose.Position.x = now.Position.x;
        if (y)
            pose.Position.y = now.Position.y;
        if (angle)
            pose.Angle = now.Angle;

        if (body.Type != Body::Kind::Character && body.Motion == b2_staticBody)
        {
            body.MovedStatic = true;
            UpdateMobility(body);
        }
        const bool jumped = glm::length(pose.Position - body.Current.Position) > m_UnitsPerMeter || std::abs(AngleDelta(body.Current.Angle, pose.Angle)) > 0.7853981633974483;
        if (body.Motion == b2_dynamicBody || jumped)
        {
            Place(body, pose);
            return;
        }
        // A step of a motion: swept in the next tick, so it pushes and carries what it meets.
        body.Current = pose;
        if (!m_InFixedUpdate)
        {
            // Moved once a frame: drawn where it was put.
            if (x)
                body.Previous.Position.x = pose.Position.x;
            if (y)
                body.Previous.Position.y = pose.Position.y;
            if (angle)
                body.Previous.Angle = pose.Angle;
            body.Shown = pose;
        }
        b2Body_SetTransform(body.Handle, ToB2(pose.Position), b2MakeRot(static_cast<float>(std::remainder(pose.Angle, 6.283185307179586))));
        b2Body_WakeTouching(body.Handle);
    }

    bool Physics2DWorld::SleepAllowed(const Body& body) const
    {
        const auto* rigid = m_Registry.try_get<RigidBody2DComponent>(body.Entity);
        return !rigid || rigid->AllowSleeping;
    }

    void Physics2DWorld::PullTransforms(bool showingCurrent)
    {
        if (m_ListsDirty)
            UpdateLists();
        for (Body* body : m_Movable) // parents first
            PullTransform(*body, showingCurrent);
        for (size_t i = 0; i < m_Bodies.size(); ++i)
            if (!m_Bodies[i]->IsMoving())
                PullTransform(*m_Bodies[i], showingCurrent);
        if (m_ListsDirty)
            UpdateLists();
    }

    void Physics2DWorld::WritePose(Body& body, const Pose& pose, bool worldNow)
    {
        auto* transform = m_Registry.try_get<TransformComponent>(body.Entity);
        if (!transform)
            return;
        const auto* relationship = m_Registry.try_get<RelationshipComponent>(body.Entity);
        const bool child = relationship && relationship->Parent != 0;
        const Pose before = child ? PoseOf(body.Entity) : Pose{ { transform->Translation.x, transform->Translation.y }, transform->Rotation.z };
        const bool moved = Differs(before.Position.x, pose.Position.x) || Differs(before.Position.y, pose.Position.y);
        const bool turned = AngleDiffers(before.Angle, pose.Angle);
        if (moved || turned)
        {
            glm::dvec2 position = pose.Position;
            double angle = pose.Angle;
            if (child)
            {
                const ParentSpace above = SpaceAbove(m_Scene, m_Registry, body.Entity);
                position = above.Affine.InversePoint(position);
                angle = above.Sign * (angle - above.Angle);
            }
            if (moved)
            {
                transform->Translation.x = position.x;
                transform->Translation.y = position.y;
            }
            if (turned)
                transform->Rotation.z = static_cast<float>(std::remainder(angle, 6.283185307179586));
            if (auto* dirty = m_Registry.try_get<DirtyTransformComponent>(body.Entity))
                dirty->isDirty = true;
        }
        // A script that asks for the world transform now gets it (propagation comes at the end of the frame).
        if (worldNow)
        {
            if (auto* world = m_Registry.try_get<WorldTransformComponent>(body.Entity))
            {
                glm::dmat4 parentMatrix(1.0);
                if (const entt::entity parent = child ? ParentOf(m_Scene, m_Registry, body.Entity) : entt::entity{ entt::null }; parent != entt::null)
                    if (const auto* parentWorld = m_Registry.try_get<WorldTransformComponent>(parent))
                        parentMatrix = parentWorld->WorldMatrix;
                world->WorldMatrix = parentMatrix * glm::dmat4(transform->GetTransform());
            }
        }
        body.Local = { transform->Translation.x, transform->Translation.y };
        body.LocalAngle = transform->Rotation.z;
        body.Known = child ? PoseOf(body.Entity) : Pose{ body.Local, body.LocalAngle };
    }

    // A guided body below another one that only comes along gets there with its parent's transform.
    bool Physics2DWorld::WritesTransform(const Body& body)
    {
        return body.IsMoving() && (!body.Follower || body.Motion == b2_dynamicBody || body.Type == Body::Kind::Character || body.Drifts);
    }

    // ------------------------------------------------------------------------------------------------------------------- the frame

    void Physics2DWorld::BeginFrame(uint32_t ticks)
    {
        m_FrameBegun = true;
        m_TicksOwed = ticks;
        m_FixedDelta = static_cast<float>(m_Scene.GetSimScheduler().GetFixedDelta());
        Sync();
        UpdateLists(); // (parents may have changed)
        UpdateGravity();
        PullTransforms(false);
    }

    void Physics2DWorld::BeginTick()
    {
        Sync();
        if (m_ListsDirty)
            UpdateLists();
        m_InFixedUpdate = true;
        for (Body* body : m_Movable)
        {
            body->Previous = body->Current;
            if (WritesTransform(*body))
                WritePose(*body, body->Current, true);
            else
                PullTransform(*body, true);
        }
    }

    void Physics2DWorld::EndFixedUpdate()
    {
        Sync();
        PullTransforms(true);
        m_InFixedUpdate = false;
        if (m_TicksOwed > 1)
        {
            --m_TicksOwed;
            StepTick();
        }
    }

    void Physics2DWorld::ShowDrawnPoses()
    {
        for (Body* body : m_Movable)
            if (WritesTransform(*body))
                WritePose(*body, body->Shown, true);
    }

    void Physics2DWorld::FinishFrame(uint32_t ticks, float alpha)
    {
        if (!m_FrameBegun)
        {
            BeginFrame(ticks); // Simulate: no scripts between the ticks
            for (uint32_t tick = 0; tick < ticks; ++tick)
            {
                BeginTick();
                EndFixedUpdate();
            }
        }
        m_FrameBegun = false;
        PullTransforms(false);
        CheckComponents();
        UpdateGravity();
        if (m_TicksOwed > 0)
        {
            m_TicksOwed = 0;
            StepTick();
        }
        const double t = std::clamp(static_cast<double>(alpha), 0.0, 1.0);
        for (Body* body : m_Movable)
        {
            if (!WritesTransform(*body))
                continue;
            Pose pose = body->Current;
            pose.Position = glm::mix(body->Previous.Position, body->Current.Position, t);
            pose.Angle = body->Previous.Angle + AngleDelta(body->Previous.Angle, body->Current.Angle) * t;
            body->Shown = pose;
            WritePose(*body, pose, false);
        }
    }

    void Physics2DWorld::StepTick()
    {
        NOX_PROFILE_SCOPE("Physics 2D step");
        ++m_Tick;
        if (m_ListsDirty)
            UpdateLists();
        const float dt = m_FixedDelta;

        struct Guided
        {
            Body* Moved;
            glm::vec2 Velocity;
            float Angular;
        };
        std::vector<Guided> guided;
        for (Body* body : m_Movable)
        {
            body->Before = body->StepStart;
            body->HandVelocity = glm::vec2(0.0f);
            body->HandAngular = 0.0f;
            if (body->Motion != b2_kinematicBody)
                continue;
            const glm::vec2 own = ToGlm(b2Body_GetLinearVelocity(body->Handle));
            const float ownAngular = b2Body_GetAngularVelocity(body->Handle);
            body->Drifts = own != glm::vec2(0.0f) || ownAngular != 0.0f;
            // Box2D lets a slow body sleep (one without colliders counts as slow however fast it spins) and it forgets its velocity then:
            // not one that is told to move. What lies on it may have fallen asleep and comes along.
            if (body->Drifts)
            {
                if (b2Body_IsSleepingEnabled(body->Handle))
                    b2Body_EnableSleeping(body->Handle, false);
                b2Body_WakeTouching(body->Handle);
            }
            else if (!b2Body_IsSleepingEnabled(body->Handle))
                b2Body_EnableSleeping(body->Handle, SleepAllowed(*body));
            const glm::vec2 moved(body->Current.Position - body->StepStart.Position);
            const float turned = static_cast<float>(AngleDelta(body->StepStart.Angle, body->Current.Angle));
            if (moved == glm::vec2(0.0f) && turned == 0.0f)
                continue;
            // Moved by its transform or by MoveAndSlide: it goes that way within the step, so what is in it is pushed, not jumped into.
            body->HandVelocity = moved / dt;
            body->HandAngular = turned / dt;
            b2Body_SetTransform(body->Handle, ToB2(body->StepStart.Position), b2MakeRot(static_cast<float>(std::remainder(body->StepStart.Angle, 6.283185307179586))));
            b2Body_SetLinearVelocity(body->Handle, ToB2(own + body->HandVelocity));
            b2Body_SetAngularVelocity(body->Handle, ownAngular + body->HandAngular);
            guided.push_back({ body, own, ownAngular });
        }
        for (const auto& body : m_Bodies)
        {
            if (!std::exchange(body->OneWayGeometry, false))
                continue;
            std::vector<b2ShapeId> shapes(static_cast<size_t>(b2Body_GetShapeCount(body->Handle)));
            b2Body_GetShapes(body->Handle, shapes.data(), static_cast<int>(shapes.size()));
            for (b2ShapeId shape : shapes)
                if (static_cast<const ShapeInfo*>(b2Shape_GetUserData(shape))->OneWay)
                    b2Shape_EnablePreSolveEvents(shape, true);
        }

        b2World_Step(m_World, dt, kSubSteps);

        for (const Guided& entry : guided)
        {
            Body& body = *entry.Moved;
            // Exactly where it was put (velocities are floats), and its own velocity again.
            body.Current.Position += glm::dvec2(entry.Velocity * dt);
            body.Current.Angle += static_cast<double>(entry.Angular * dt);
            b2Body_SetTransform(body.Handle, ToB2(body.Current.Position), b2MakeRot(static_cast<float>(std::remainder(body.Current.Angle, 6.283185307179586))));
            b2Body_SetLinearVelocity(body.Handle, ToB2(entry.Velocity));
            b2Body_SetAngularVelocity(body.Handle, entry.Angular);
            body.StepStart = body.Current;
        }
        for (Body* body : m_Movable)
        {
            const bool wasGuided = body->HandVelocity != glm::vec2(0.0f) || body->HandAngular != 0.0f;
            if (!body->IsMoving() || wasGuided)
                continue;
            const b2WorldTransform placed = b2Body_GetTransform(body->Handle);
            // (a body that did not move keeps its exact place: Box2D's are floats)
            const b2Vec2 known = ToB2(body->Current.Position);
            if (placed.p.x != known.x || placed.p.y != known.y)
                body->Current.Position = { placed.p.x, placed.p.y };
            const double turned = AngleDelta(body->Current.Angle, b2Rot_GetAngle(placed.q));
            if (std::abs(turned) > 1e-6)
                body->Current.Angle += turned;
            body->StepStart = body->Current;
        }

        CollectContacts();
        CollectTriggers();
        CollectCharacterTouches();
        m_Links->EndTick(m_Events);
        std::erase_if(m_Links->OneWay, [&](const auto& entry) { return entry.second.Tick + 2 < m_Tick; });
    }

    // ------------------------------------------------------------------------------------------------------- contacts and triggers

    void Physics2DWorld::Links::Add(const Key& key, UUID otherId, const glm::vec2& point, const glm::vec2& normal, float speed, std::vector<Physics2DEvent>& events)
    {
        const auto [it, fresh] = Active.try_emplace(key);
        it->second.OtherId = otherId;
        ++it->second.Count;
        if (fresh)
            events.push_back({ PhysicsScriptEvent::CollisionEnter2D, key.Target, otherId, point, normal, speed });
    }

    void Physics2DWorld::Links::Remove(const Key& key, bool now, std::vector<Physics2DEvent>& events)
    {
        const auto it = Active.find(key);
        if (it == Active.end())
            return;
        it->second.Count = std::max(it->second.Count - 1, 0);
        if (it->second.Count > 0)
            return;
        if (!now)
        {
            Loose.push_back(key);
            return;
        }
        events.push_back({ PhysicsScriptEvent::CollisionExit2D, key.Target, it->second.OtherId });
        Active.erase(it);
    }

    void Physics2DWorld::Links::EndTick(std::vector<Physics2DEvent>& events)
    {
        for (const Key& key : Loose)
        {
            const auto it = Active.find(key);
            if (it == Active.end() || it->second.Count > 0)
                continue;
            events.push_back({ PhysicsScriptEvent::CollisionExit2D, key.Target, it->second.OtherId });
            Active.erase(it);
        }
        Loose.clear();
    }

    void Physics2DWorld::CollectContacts()
    {
        const b2ContactEvents contacts = b2World_GetContactEvents(m_World);
        for (int i = 0; i < contacts.endCount; ++i)
        {
            const b2ContactEndTouchEvent& event = contacts.endEvents[i];
            const auto it = m_Links->Contacts.find({ b2StoreShapeId(event.shapeIdA), b2StoreShapeId(event.shapeIdB) });
            if (it == m_Links->Contacts.end())
                continue;
            for (uint32_t key = 0; key < it->second.KeyCount; ++key)
                m_Links->Remove(it->second.Keys[key], false, m_Events);
            m_Links->Contacts.erase(it);
        }
        for (int i = 0; i < contacts.beginCount; ++i)
        {
            const b2ContactBeginTouchEvent& event = contacts.beginEvents[i];
            if (!b2Shape_IsValid(event.shapeIdA) || !b2Shape_IsValid(event.shapeIdB) || !b2Contact_IsValid(event.contactId))
                continue;
            const auto* a = static_cast<const ShapeInfo*>(b2Shape_GetUserData(event.shapeIdA));
            const auto* b = static_cast<const ShapeInfo*>(b2Shape_GetUserData(event.shapeIdB));
            const auto [it, fresh] = m_Links->Contacts.try_emplace({ b2StoreShapeId(event.shapeIdA), b2StoreShapeId(event.shapeIdB) });
            if (!fresh)
                continue;
            const b2ContactData data = b2Contact_GetData(event.contactId);
            glm::vec2 point(0.0f);
            float speed = 0.0f;
            const glm::vec2 centre = ToGlm(b2Body_GetWorldCenter(a->Owner->Handle));
            for (int p = 0; p < data.manifold.pointCount; ++p)
            {
                point += centre + ToGlm(data.manifold.points[p].anchorA);
                speed = std::max(speed, -data.manifold.points[p].normalVelocity);
            }
            if (data.manifold.pointCount > 0)
                point /= static_cast<float>(data.manifold.pointCount);
            const glm::vec2 normal = ToGlm(data.manifold.normal); // a to b
            Links::Contact& contact = it->second;
            contact.A = a->Owner;
            contact.B = b->Owner;
            auto link = [&](entt::entity target, const Body& other, const glm::vec2& towards)
            {
                const Links::Key key{ target, other.Entity };
                contact.Keys[contact.KeyCount++] = key;
                m_Links->Add(key, other.ID, point, towards, speed, m_Events);
            };
            link(a->Owner->Entity, *b->Owner, -normal);
            if (a->Collider != a->Owner->Entity)
                link(a->Collider, *b->Owner, -normal);
            link(b->Owner->Entity, *a->Owner, normal);
            if (b->Collider != b->Owner->Entity)
                link(b->Collider, *a->Owner, normal);
        }
    }

    void Physics2DWorld::CollectCharacterTouches()
    {
        for (Body* body : m_Movable)
        {
            if (body->Type != Body::Kind::Character || !std::exchange(body->Slid, false))
                continue;
            std::vector<Body::Touch> touching;
            for (const auto& [touch, slide] : body->NewTouches)
            {
                const auto same = [&](const Body::Touch& other) { return other.Entity == touch.Entity; };
                if (std::ranges::any_of(touching, same))
                    continue;
                touching.push_back(touch);
                if (std::ranges::any_of(body->Touching, same))
                    continue;
                m_Links->Add({ body->Entity, touch.Entity }, touch.ID, slide.Point, slide.Normal, slide.Speed, m_Events);
                m_Links->Add({ touch.Entity, body->Entity }, body->ID, slide.Point, -slide.Normal, slide.Speed, m_Events);
            }
            for (const Body::Touch& touch : body->Touching)
            {
                if (std::ranges::any_of(touching, [&](const Body::Touch& other) { return other.Entity == touch.Entity; }))
                    continue;
                m_Links->Remove({ body->Entity, touch.Entity }, false, m_Events);
                m_Links->Remove({ touch.Entity, body->Entity }, false, m_Events);
            }
            body->Touching = std::move(touching);
            body->NewTouches.clear();
        }
    }

    void Physics2DWorld::ReportTrigger(const ShapeInfo& trigger, const ShapeInfo& other)
    {
        auto report = [&](const ShapeInfo& target, entt::entity what, UUID id)
        {
            m_Links->NextInside.push_back({ target.Collider, what, id });
            if (target.Owner->Entity != target.Collider)
                m_Links->NextInside.push_back({ target.Owner->Entity, what, id });
        };
        if (trigger.Mask & other.Layer)
        {
            if (other.Trigger)
                report(trigger, other.Collider, other.ColliderId);
            else
            {
                report(trigger, other.Owner->Entity, other.Owner->ID);
                report(other, trigger.Collider, trigger.ColliderId);
            }
        }
        if (other.Trigger && (other.Mask & trigger.Layer))
            report(other, trigger.Collider, trigger.ColliderId);
    }

    void Physics2DWorld::CollectTriggers()
    {
        NOX_PROFILE_SCOPE("Physics 2D triggers");
        m_Links->NextInside.clear();
        std::vector<b2ShapeId> found;
        auto collect = [](b2ShapeId shape, void* context)
        {
            static_cast<std::vector<b2ShapeId>*>(context)->push_back(shape);
            return true;
        };
        // How far a fast (Continuous) body came in this tick: it is noticed all along the way.
        auto sweep = [](const Body& body) { return body.Continuous ? glm::vec2(body.Current.Position - body.Before.Position) : glm::vec2(0.0f); };
        auto test = [&](b2ShapeId shape, const Body& body, bool triggersOnly)
        {
            const auto* info = static_cast<const ShapeInfo*>(b2Shape_GetUserData(shape));
            const glm::vec2 way = sweep(body);
            b2AABB box = b2Shape_GetBounds(shape);
            box.lowerBound = b2Min(box.lowerBound, b2Sub(box.lowerBound, ToB2(way)));
            box.upperBound = b2Max(box.upperBound, b2Sub(box.upperBound, ToB2(way)));
            b2QueryFilter filter = b2DefaultQueryFilter();
            filter.categoryBits = triggersOnly ? TriggerQueryBit : (SolidQueryBit | TriggerQueryBit);
            filter.maskBits = body.IsMoving() ? 0xFFFFFFFFull : MovableBit; // two that never move do not meet
            found.clear();
            const b2Vec2 origin{ 0.0f, 0.0f };
            b2World_OverlapAABB(m_World, origin, box, filter, +collect, &found);
            if (found.empty())
                return;
            const glm::vec2 base(body.Current.Position);
            const PlacedShape mine = PlaceShape(shape, b2Body_GetTransform(body.Handle), base);
            for (b2ShapeId other : found)
            {
                const auto* otherInfo = static_cast<const ShapeInfo*>(b2Shape_GetUserData(other));
                if (otherInfo->Owner == &body)
                    continue;
                const ShapeInfo& trigger = info->Trigger ? *info : *otherInfo;
                const ShapeInfo& second = info->Trigger ? *otherInfo : *info;
                if (!(trigger.Mask & second.Layer) && !(second.Trigger && (second.Mask & trigger.Layer)))
                    continue;
                PlacedShape its = PlaceShape(other, b2Body_GetTransform(otherInfo->Owner->Handle), base);
                its.OneSided = false;
                const glm::vec2 relative = sweep(*otherInfo->Owner) - way;
                bool touches = Separation(mine, its, glm::vec2(0.0f)).Distance <= 0.0f;
                if (!touches && relative != glm::vec2(0.0f))
                {
                    b2ShapeCastPairInput input{};
                    input.proxyA = ProxyOf(mine);
                    input.proxyB = ProxyOf(its);
                    input.transform = { ToB2(-relative), b2Rot_identity };
                    input.translationB = ToB2(relative);
                    input.maxFraction = 1.0f;
                    touches = b2CastShape(&input).hit;
                }
                if (touches)
                    ReportTrigger(trigger, second);
            }
        };
        for (const auto& body : m_Bodies)
        {
            for (b2ShapeId shape : body->Triggers)
                test(shape, *body, false);
            if (!body->Continuous || sweep(*body) == glm::vec2(0.0f))
                continue;
            for (b2ShapeId shape : body->Shapes)
                if (!static_cast<const ShapeInfo*>(b2Shape_GetUserData(shape))->Trigger)
                    test(shape, *body, true);
        }

        auto& next = m_Links->NextInside;
        auto& inside = m_Links->Inside;
        std::sort(next.begin(), next.end());
        next.erase(std::unique(next.begin(), next.end()), next.end());
        std::vector<Links::Report> change;
        std::set_difference(inside.begin(), inside.end(), next.begin(), next.end(), std::back_inserter(change));
        for (const Links::Report& report : change)
            m_Events.push_back({ PhysicsScriptEvent::TriggerExit2D, report.Target, report.OtherId });
        change.clear();
        std::set_difference(next.begin(), next.end(), inside.begin(), inside.end(), std::back_inserter(change));
        for (const Links::Report& report : change)
            m_Events.push_back({ PhysicsScriptEvent::TriggerEnter2D, report.Target, report.OtherId });
        std::swap(inside, next);
    }

    std::vector<Physics2DEvent> Physics2DWorld::TakeEvents() { return std::exchange(m_Events, {}); }

    // A one-way collider holds what comes down onto it. Decided when the two meet and kept until they part: what came up through it is
    // not caught halfway.
    void Physics2DWorld::PreSolve(b2ShapeId shapeA, b2ShapeId shapeB, b2Manifold* manifold, void* context)
    {
        auto& world = *static_cast<Physics2DWorld*>(context);
        const auto* a = static_cast<const ShapeInfo*>(b2Shape_GetUserData(shapeA));
        const auto* b = static_cast<const ShapeInfo*>(b2Shape_GetUserData(shapeB));
        if (!a->OneWay && !b->OneWay)
            return;
        const ShapeInfo& platform = a->OneWay ? *a : *b;
        const ShapeInfo& other = a->OneWay ? *b : *a;
        const glm::vec2 up = ToGlm(b2Body_GetWorldVector(platform.Owner->Handle, ToB2(platform.Up)));
        const glm::vec2 normal = ToGlm(manifold->normal) * (a->OneWay ? 1.0f : -1.0f); // from the platform
        Links::OneWayState& state = world.m_Links->OneWay[{ b2StoreShapeId(shapeA), b2StoreShapeId(shapeB) }];
        const bool known = state.Tick != 0 && state.Tick + 1 >= world.m_Tick;
        state.Tick = world.m_Tick;
        const float along = glm::dot(normal, up);
        if (known)
            state.Solid = state.Solid && along > 0.5f;
        else
        {
            const glm::vec2 relative = ToGlm(b2Body_GetLinearVelocity(other.Owner->Handle)) - ToGlm(b2Body_GetLinearVelocity(platform.Owner->Handle));
            const float speed = glm::dot(relative, up);
            float deepest = 0.0f;
            for (int i = 0; i < manifold->pointCount; ++i)
                deepest = std::min(deepest, manifold->points[i].separation);
            const float upm = world.m_UnitsPerMeter;
            state.Solid = along > 0.7f && speed < 0.1f * upm && deepest > -(0.02f * upm + std::max(-speed, 0.0f) * world.m_FixedDelta * 1.5f);
        }
        if (!state.Solid)
            manifold->pointCount = 0;
    }

    bool Physics2DWorld::PreContinuous(b2ShapeId shapeA, b2ShapeId shapeB, b2Pos, b2Vec2 hitNormal, void* context)
    {
        const auto& world = *static_cast<Physics2DWorld*>(context);
        const auto* a = static_cast<const ShapeInfo*>(b2Shape_GetUserData(shapeA));
        const auto* b = static_cast<const ShapeInfo*>(b2Shape_GetUserData(shapeB));
        if (!a->OneWay && !b->OneWay)
            return true;
        const ShapeInfo& platform = a->OneWay ? *a : *b;
        const ShapeInfo& other = a->OneWay ? *b : *a;
        for (const Links::ShapePair& pair : { Links::ShapePair{ b2StoreShapeId(shapeA), b2StoreShapeId(shapeB) }, Links::ShapePair{ b2StoreShapeId(shapeB), b2StoreShapeId(shapeA) } })
            if (const auto it = world.m_Links->OneWay.find(pair); it != world.m_Links->OneWay.end() && it->second.Tick + 1 >= world.m_Tick)
                return it->second.Solid;
        const glm::vec2 up = ToGlm(b2Body_GetWorldVector(platform.Owner->Handle, ToB2(platform.Up)));
        const glm::vec2 relative = ToGlm(b2Body_GetLinearVelocity(other.Owner->Handle)) - ToGlm(b2Body_GetLinearVelocity(platform.Owner->Handle));
        return glm::dot(relative, up) < 0.0f && std::abs(glm::dot(ToGlm(hitNormal), up)) > 0.7f;
    }

    // ---------------------------------------------------------------------------------------------------------- bodies, for scripts

    bool Physics2DWorld::HasBody(entt::entity entity) { return Find(entity) != nullptr; }

    glm::vec2 Physics2DWorld::GetVelocity(entt::entity entity)
    {
        const Body* body = Find(entity);
        if (!body)
            return glm::vec2(0.0f);
        return body->Type == Body::Kind::Character ? m_Registry.get<CharacterBody2DComponent>(entity).Velocity : ToGlm(b2Body_GetLinearVelocity(body->Handle));
    }

    void Physics2DWorld::SetVelocity(entt::entity entity, const glm::vec2& velocity)
    {
        Body* body = Find(entity);
        if (!body || !std::isfinite(velocity.x) || !std::isfinite(velocity.y))
            return;
        if (body->Type == Body::Kind::Character)
            m_Registry.get<CharacterBody2DComponent>(entity).Velocity = velocity;
        else
        {
            b2Body_SetLinearVelocity(body->Handle, ToB2(velocity));
            body->Drifts |= body->Motion == b2_kinematicBody && velocity != glm::vec2(0.0f);
        }
    }

    float Physics2DWorld::GetAngularVelocity(entt::entity entity)
    {
        const Body* body = Find(entity);
        return body ? b2Body_GetAngularVelocity(body->Handle) : 0.0f;
    }

    void Physics2DWorld::SetAngularVelocity(entt::entity entity, float velocity)
    {
        Body* body = Find(entity);
        if (!body || body->Type == Body::Kind::Character || !std::isfinite(velocity))
            return;
        b2Body_SetAngularVelocity(body->Handle, velocity);
        body->Drifts |= body->Motion == b2_kinematicBody && velocity != 0.0f;
    }

    float Physics2DWorld::GetMass(entt::entity entity)
    {
        const Body* body = Find(entity);
        return body ? b2Body_GetMass(body->Handle) : 0.0f;
    }

    bool Physics2DWorld::IsAwake(entt::entity entity)
    {
        const Body* body = Find(entity);
        return body && body->IsMoving() && b2Body_IsAwake(body->Handle);
    }

    void Physics2DWorld::SetAwake(entt::entity entity, bool awake)
    {
        if (const Body* body = Find(entity); body && body->IsMoving())
            b2Body_SetAwake(body->Handle, awake);
    }

    // Box2D's mass is kg and its lengths are world units: 1 N = 1 kg m/s^2 is `units per meter` of its own.
    void Physics2DWorld::AddForce(entt::entity entity, const glm::vec2& newtons, const glm::vec2* worldPoint)
    {
        const Body* body = Find(entity);
        if (!body || body->Motion != b2_dynamicBody)
            return;
        const b2Vec2 force = ToB2(newtons * m_UnitsPerMeter);
        if (worldPoint)
            b2Body_ApplyForce(body->Handle, force, ToB2(*worldPoint), true);
        else
            b2Body_ApplyForceToCenter(body->Handle, force, true);
    }

    void Physics2DWorld::AddImpulse(entt::entity entity, const glm::vec2& newtonSeconds, const glm::vec2* worldPoint)
    {
        const Body* body = Find(entity);
        if (!body || body->Motion != b2_dynamicBody)
            return;
        const b2Vec2 impulse = ToB2(newtonSeconds * m_UnitsPerMeter);
        if (worldPoint)
            b2Body_ApplyLinearImpulse(body->Handle, impulse, ToB2(*worldPoint), true);
        else
            b2Body_ApplyLinearImpulseToCenter(body->Handle, impulse, true);
    }

    void Physics2DWorld::AddTorque(entt::entity entity, float newtonMeters)
    {
        if (const Body* body = Find(entity); body && body->Motion == b2_dynamicBody)
            b2Body_ApplyTorque(body->Handle, newtonMeters * m_UnitsPerMeter * m_UnitsPerMeter, true);
    }

    void Physics2DWorld::AddAngularImpulse(entt::entity entity, float impulse)
    {
        if (const Body* body = Find(entity); body && body->Motion == b2_dynamicBody)
            b2Body_ApplyAngularImpulse(body->Handle, impulse * m_UnitsPerMeter * m_UnitsPerMeter, true);
    }

    bool Physics2DWorld::GetPose(entt::entity entity, glm::dvec2& position, double& angle)
    {
        const Body* body = Find(entity);
        if (!body)
            return false;
        position = body->Current.Position;
        angle = body->Current.Angle;
        return true;
    }

    void Physics2DWorld::Teleport(entt::entity entity, const glm::dvec2& position, double angle)
    {
        Body* body = Find(entity);
        if (!body || !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(angle))
            return;
        if (body->Motion == b2_staticBody)
        {
            body->MovedStatic = true;
            UpdateMobility(*body);
        }
        body->Platform = entt::null;
        Place(*body, { position, angle });
        WritePose(*body, body->Current, true);
    }

    // -------------------------------------------------------------------------------------------------------------------- queries

    std::vector<Physics2DHit> Physics2DWorld::Cast(const glm::vec2& from, const glm::vec2& to, float radius, uint32_t mask, bool triggers)
    {
        Sync();
        struct Context
        {
            std::vector<Physics2DHit> Hits;
            glm::vec2 From;
            float Radius;
        } context{ {}, from, radius };
        auto hit = [](b2ShapeId shape, b2Pos point, b2Vec2 normal, float fraction, void* user) -> float
        {
            auto& context = *static_cast<Context*>(user);
            const auto* info = static_cast<const ShapeInfo*>(b2Shape_GetUserData(shape));
            Physics2DHit result{ info->Trigger ? info->ColliderId : info->Owner->ID, ToGlm(point), ToGlm(normal), fraction };
            if (normal.x == 0.0f && normal.y == 0.0f)
            {
                // It starts inside: a ray does not see that one, a circle touches it.
                if (context.Radius <= 0.0f)
                    return -1.0f;
                PlacedShape circle;
                circle.Count = 1;
                circle.Radius = context.Radius;
                const SeparationResult overlap = Separation(PlaceShape(shape, b2Body_GetTransform(info->Owner->Handle), context.From), circle, glm::vec2(0.0f));
                result.Point = overlap.Point + context.From;
                result.Normal = overlap.Normal;
                result.Fraction = 0.0f;
            }
            for (Physics2DHit& known : context.Hits)
            {
                if (known.Entity != result.Entity)
                    continue;
                if (result.Fraction < known.Fraction)
                    known = result;
                return 1.0f;
            }
            context.Hits.push_back(result);
            return 1.0f;
        };
        b2QueryFilter filter = b2DefaultQueryFilter();
        filter.categoryBits = SolidQueryBit | (triggers ? TriggerQueryBit : 0ull);
        filter.maskBits = mask;
        const b2Vec2 origin = ToB2(from), way = ToB2(to - from);
        if (radius > 0.0f)
        {
            const b2Vec2 centre{ 0.0f, 0.0f };
            const b2ShapeProxy proxy = b2MakeProxy(&centre, 1, radius);
            b2World_CastShape(m_World, origin, &proxy, way, filter, +hit, &context);
        }
        else if (from != to)
            b2World_CastRay(m_World, origin, way, filter, +hit, &context);
        std::stable_sort(context.Hits.begin(), context.Hits.end(), [](const Physics2DHit& a, const Physics2DHit& b)
                         { return a.Fraction != b.Fraction ? a.Fraction < b.Fraction : static_cast<uint64_t>(a.Entity) < static_cast<uint64_t>(b.Entity); });
        return std::move(context.Hits);
    }

    std::vector<UUID> Physics2DWorld::Overlap(OverlapShape kind, const glm::vec2& center, const glm::vec2& size, float angle, uint32_t mask, bool triggers)
    {
        Sync();
        PlacedShape shape, point;
        point.Count = 1;
        shape.Count = 1;
        if (kind == OverlapShape::Circle)
            shape.Radius = std::max(size.x, 0.0f);
        else if (kind == OverlapShape::Box)
        {
            const glm::vec2 half = glm::abs(size);
            const float c = std::cos(angle), s = std::sin(angle);
            const std::array<glm::vec2, 4> corners{ glm::vec2(-half.x, -half.y), glm::vec2(half.x, -half.y), glm::vec2(half.x, half.y), glm::vec2(-half.x, half.y) };
            shape.Count = 4;
            for (size_t i = 0; i < 4; ++i)
                shape.Points[i] = { c * corners[i].x - s * corners[i].y, s * corners[i].x + c * corners[i].y };
        }
        glm::vec2 low(FLT_MAX), high(-FLT_MAX);
        for (int i = 0; i < shape.Count; ++i)
        {
            low = glm::min(low, shape.Points[i] - shape.Radius);
            high = glm::max(high, shape.Points[i] + shape.Radius);
        }
        std::vector<b2ShapeId> found;
        auto collect = [](b2ShapeId id, void* context)
        {
            static_cast<std::vector<b2ShapeId>*>(context)->push_back(id);
            return true;
        };
        b2QueryFilter filter = b2DefaultQueryFilter();
        filter.categoryBits = SolidQueryBit | (triggers ? TriggerQueryBit : 0ull);
        filter.maskBits = mask;
        b2World_OverlapAABB(m_World, ToB2(center), { ToB2(low), ToB2(high) }, filter, +collect, &found);

        struct Result
        {
            UUID Entity;
            float Distance, Center;
        };
        std::vector<Result> results;
        for (b2ShapeId id : found)
        {
            const auto* info = static_cast<const ShapeInfo*>(b2Shape_GetUserData(id));
            PlacedShape placed = PlaceShape(id, b2Body_GetTransform(info->Owner->Handle), center);
            placed.OneSided = false;
            if (Separation(placed, shape, glm::vec2(0.0f)).Distance > 0.0f)
                continue;
            const Result result{ info->Trigger ? info->ColliderId : info->Owner->ID, std::max(Separation(placed, point, glm::vec2(0.0f)).Distance, 0.0f), glm::length(placed.Center()) };
            const auto nearer = [](const Result& a, const Result& b) { return a.Distance != b.Distance ? a.Distance < b.Distance : a.Center < b.Center; };
            const auto known = std::ranges::find_if(results, [&](const Result& other) { return other.Entity == result.Entity; });
            if (known == results.end())
                results.push_back(result);
            else if (nearer(result, *known))
                *known = result;
        }
        std::sort(results.begin(), results.end(), [](const Result& a, const Result& b)
        {
            if (a.Distance != b.Distance)
                return a.Distance < b.Distance;
            return a.Center != b.Center ? a.Center < b.Center : static_cast<uint64_t>(a.Entity) < static_cast<uint64_t>(b.Entity);
        });
        std::vector<UUID> entities;
        entities.reserve(results.size());
        for (const Result& result : results)
            entities.push_back(result.Entity);
        return entities;
    }

    void Physics2DWorld::GatherCandidates(const Body& character, const glm::vec2& base, const b2AABB& box, std::vector<Candidate>& out)
    {
        out.clear();
        const auto& settings = m_Registry.get<CharacterBody2DComponent>(character.Entity);
        std::vector<b2ShapeId> found;
        auto collect = [](b2ShapeId id, void* context)
        {
            static_cast<std::vector<b2ShapeId>*>(context)->push_back(id);
            return true;
        };
        // Both masks count, as between bodies.
        b2QueryFilter filter = b2DefaultQueryFilter();
        filter.categoryBits = settings.Layer;
        filter.maskBits = settings.Mask;
        b2World_OverlapAABB(m_World, ToB2(base), box, filter, +collect, &found);
        for (b2ShapeId id : found)
        {
            const auto* info = static_cast<const ShapeInfo*>(b2Shape_GetUserData(id));
            if (info->Owner == &character)
                continue;
            Candidate candidate;
            candidate.Shape = PlaceShape(id, b2Body_GetTransform(info->Owner->Handle), base);
            candidate.Owner = info->Owner;
            candidate.Up = ToGlm(b2Body_GetWorldVector(info->Owner->Handle, ToB2(info->Up)));
            out.push_back(candidate);
        }
    }
}
