// The 3D gameplay parts scripts use: triggers and contacts begun / ended (OnTriggerEnter, OnCollisionEnter ...), queries by layer, a
// particle emitter's bursts at places of their own, the game's clock. Included by ToolsTest.cpp.
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Physics/Physics3DScene.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Scene/SceneSerializer.h"
#include "NoxCore/Scene/ParticleSystem.h"
#include "NoxCore/Asset/VfxAsset.h"

namespace Gameplay3DTest
{
    using namespace Nox;

    // (Play computes the world transforms before the physics makes its bodies)
    void Place(Entity entity, const glm::dvec3& position)
    {
        entity.GetComponent<TransformComponent>().Translation = position;
        entity.GetComponent<WorldTransformComponent>().WorldMatrix = glm::translate(glm::dmat4(1.0), position);
    }

    Entity Body(Scene& scene, const char* name, RigidBody3DComponent::BodyType type, const glm::dvec3& position, const glm::vec3& halfExtents, bool sensor = false)
    {
        Entity entity = scene.CreateEntity(name);
        Place(entity, position);
        auto& box = entity.AddComponent<BoxCollider3DComponent>();
        box.HalfExtents = halfExtents;
        auto& body = entity.AddComponent<RigidBody3DComponent>();
        body.Type = type;
        body.IsSensor = sensor;
        return entity;
    }

    bool Has(const std::vector<Entity>& entities, Entity entity) { return std::find(entities.begin(), entities.end(), entity) != entities.end(); }

    void Physics()
    {
        const float m = WorldUnits::FromMeters(1.0f);
        Scene scene;
        using Type = RigidBody3DComponent::BodyType;
        Entity floor = Body(scene, "Floor", Type::Static, { 0.0, -0.5 * m, 0.0 }, glm::vec3(20.0f, 0.5f, 20.0f) * m);
        Entity crate = Body(scene, "Crate", Type::Dynamic, { 0.0, 2.0 * m, 0.0 }, glm::vec3(0.5f) * m);
        crate.AddComponent<ScriptComponent>(); // (a script on it: its contacts are reported)
        Entity trigger = Body(scene, "Trigger", Type::Static, { 5.0 * m, 1.0 * m, 0.0 }, glm::vec3(1.0f) * m, true);
        Entity inside = Body(scene, "Inside", Type::Dynamic, { 5.0 * m, 0.5 * m, 0.0 }, glm::vec3(0.5f) * m);
        Entity hero = scene.CreateEntity("Hero");
        Place(hero, { 5.0 * m, 0.0, 0.5 * m });
        hero.AddComponent<CharacterController3DComponent>();

        std::unique_ptr<IPhysics3DScene> physics = IPhysics3DScene::Create(&scene);
        physics->Init();
        physics->OptimizeBroadPhase();

        std::vector<PhysicsContact3D> contacts, all;
        std::vector<std::pair<Nox::UUID, Nox::UUID>> ends, allEnds;
        auto step = [&](uint32_t ticks)
        {
            for (uint32_t tick = 0; tick < ticks; ++tick)
            {
                physics->StepTicks(1, 0.0f);
                physics->TakeContacts(contacts);
                all.insert(all.end(), contacts.begin(), contacts.end());
                physics->TakeContactEnds(ends);
                allEnds.insert(allEnds.end(), ends.begin(), ends.end());
            }
        };
        step(240); // (4 s: it lands, and falls asleep on the floor)
        const auto began = std::count_if(all.begin(), all.end(), [&](const PhysicsContact3D& contact)
        {
            return contact.Began && ((contact.A == crate && contact.B == floor) || (contact.A == floor && contact.B == crate));
        });
        const float speed = all.empty() ? 0.0f : all.front().ApproachSpeed;
        CHECK(began == 1 && allEnds.empty(), "a crate that lands and falls asleep touches the floor once: began {}, ended {}", began, allEnds.size());
        CHECK(speed > 4.5f && speed < 6.5f, "it hits at the speed of its 1.5 m fall: {:.2f} m/s", speed);

        // The trigger: the box and the character in it, not the floor it cuts into, not the crate outside.
        std::vector<std::pair<Entity, Entity>> overlaps;
        physics->GetTriggerOverlaps(overlaps);
        const auto in = [&](Entity entity) { return std::find(overlaps.begin(), overlaps.end(), std::make_pair(trigger, entity)) != overlaps.end(); };
        CHECK(overlaps.size() == 2 && in(inside) && in(hero), "a trigger senses a sleeping box and a character: {} inside", overlaps.size());

        // Queries by layer.
        const uint16_t characters = 1 << PhysicsLayers::CHARACTER, triggers = 1 << PhysicsLayers::TRIGGER;
        const glm::dvec3 centre(5.0 * m, 1.0 * m, 0.0);
        std::vector<Entity> found = physics->OverlapSphere(centre, 2.0f * m);
        CHECK(found.size() == 3 && Has(found, floor) && Has(found, inside) && Has(found, hero), "a sphere finds floor, box and character, each once: {}", found.size());
        found = physics->OverlapSphere(centre, 2.0f * m, characters);
        CHECK(found.size() == 1 && found[0] == hero, "only characters: {}", found.size());
        found = physics->OverlapSphere(centre, 2.0f * m, triggers, true);
        CHECK(found.size() == 1 && found[0] == trigger, "only triggers: {}", found.size());
        found = physics->OverlapBox(centre, glm::vec3(0.2f, 0.9f, 0.2f) * m, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), PhysicsLayers::MASK_DYNAMIC);
        CHECK(found.size() == 1 && found[0] == inside, "a box finds the moving box: {}", found.size());
        RayCastHit hit;
        CHECK(physics->RayCast({ 5.0 * m, 5.0 * m, 0.0 }, { 0.0f, -1.0f, 0.0f }, 10.0f * m, hit) && hit.HitEntity == inside, "a ray passes through the trigger to the box");
        CHECK(physics->RayCast({ 5.0 * m, 5.0 * m, 0.0 }, { 0.0f, -1.0f, 0.0f }, 10.0f * m, hit, PhysicsLayers::MASK_STATIC) && hit.HitEntity == floor,
              "and through the box when only the level is asked for");
        CHECK(physics->RayCast({ 5.0 * m, 5.0 * m, 0.0 }, { 0.0f, -1.0f, 0.0f }, 10.0f * m, hit, PhysicsLayers::MASK_ALL, true) && hit.HitEntity == trigger,
              "and hits the trigger when asked to");
        ShapeCastHit cast;
        CHECK(physics->SphereCast({ 5.3 * m, 5.0 * m, 0.0 }, 0.25f * m, { 0.0f, -1.0f, 0.0f }, 10.0f * m, cast) && cast.HitEntity == inside &&
              std::abs(cast.Distance - 3.75f * m) < 0.05f * m, "a sphere cast stops on the box after {:.2f} m", cast.Distance / m);

        // The crate destroyed: its contact ends, by its ID.
        const Nox::UUID crateId = crate.GetUUID(), floorId = floor.GetUUID();
        physics->DestroyBody(crate);
        step(2);
        CHECK(allEnds.size() == 1 && allEnds[0].first == crateId && allEnds[0].second == floorId, "a destroyed body's contact ends: {}", allEnds.size());
        // The box leaves the trigger.
        physics->SetLinearVelocity(inside, glm::vec3(0.0f, 0.0f, -8.0f) * m);
        step(60);
        physics->GetTriggerOverlaps(overlaps);
        CHECK(overlaps.size() == 1 && overlaps[0].second == hero, "what left the trigger is not in it: {} inside", overlaps.size());
    }

    void Particles()
    {
        ParticleEmitterComponent emitter;
        emitter.Emitting = false;
        emitter.MaxParticles = 100;
        emitter.Velocity = { 0.0f, 2.0f, 0.0f };
        emitter.VelocityRandom = glm::vec3(0.0f);
        emitter.LifetimeMin = emitter.LifetimeMax = 10.0f;
        const glm::dvec3 far(100000.0, 50.0, -100000.0);
        const glm::dmat4 world = glm::translate(glm::dmat4(1.0), far);
        emitter.Simulation.PendingBurstsAt = { { far + glm::dvec3(300.0, 0.0, 0.0), { 1.0f, 0.0f, 0.0f }, 5 }, { far - glm::dvec3(0.0, 0.0, 200.0), { 0.0f, 0.0f, -3.0f }, 3 } };
        ParticleSystem::Simulate(emitter, world, 0.0f);
        const auto& particles = emitter.Simulation.Particles;
        const float speed = WorldUnits::FromMeters(2.0f);
        CHECK(particles.size() == 8 && emitter.Simulation.PendingBurstsAt.empty(), "two bursts at places of their own: {} particles", particles.size());
        if (particles.size() == 8)
        {
            CHECK(glm::length(particles[0].Position - glm::vec3(300.0f, 0.0f, 0.0f)) < 0.01f && glm::length(particles[0].Velocity - glm::vec3(speed, 0.0f, 0.0f)) < 0.01f * speed,
                  "the first flies along +X from its place");
            CHECK(glm::length(particles[7].Position - glm::vec3(0.0f, 0.0f, -200.0f)) < 0.01f && glm::length(particles[7].Velocity - glm::vec3(0.0f, 0.0f, -speed)) < 0.01f * speed,
                  "the second along -Z from its own");
        }
        // Max Particles is shared.
        emitter.Simulation.PendingBurstsAt = { { far, { 0.0f, 1.0f, 0.0f }, 500 } };
        ParticleSystem::Simulate(emitter, world, 0.0f);
        CHECK(emitter.Simulation.Particles.size() == 100, "no more than Max Particles: {}", emitter.Simulation.Particles.size());
        // An emitter whose particles move with it: the place is a world place all the same.
        ParticleEmitterComponent local = emitter;
        local.LocalSpace = true;
        local.Simulation = {};
        const glm::dmat4 turned = glm::rotate(world, glm::radians(90.0), glm::dvec3(0.0, 1.0, 0.0));
        local.Simulation.PendingBurstsAt = { { far + glm::dvec3(300.0, 0.0, 0.0), { 0.0f, 1.0f, 0.0f }, 1 } };
        ParticleSystem::Simulate(local, turned, 0.0f);
        CHECK(local.Simulation.Particles.size() == 1 &&
              glm::length(glm::dvec3(turned * glm::dvec4(glm::dvec3(local.Simulation.Particles[0].Position), 1.0)) - far - glm::dvec3(300.0, 0.0, 0.0)) < 0.05,
              "a local space emitter's burst is at the world place");
    }

    // A flipbook's frame and cross-fade, sprites along their flight, and all of it in a .nvfx file.
    void Flipbooks()
    {
        ParticleEmitterComponent emitter;
        emitter.FlipbookColumns = 4;
        emitter.FlipbookRows = 2;
        ParticleSimulation::Particle particle;
        particle.Lifetime = 2.0f;
        particle.Variation = 0.5f;
        particle.Velocity = glm::vec3(0.0f, -WorldUnits::FromMeters(10.0f), 0.0f);
        const auto look = [&](float age) { particle.Age = age; return ParticleSystem::Evaluate(emitter, particle, glm::dmat4(1.0), glm::dvec3(0.0)); };
        CHECK(look(0.0f).Frame == 0 && look(1.0f).Frame == 4 && look(2.0f).Frame == 7, "the sheet over the life: {} {} {}", look(0.0f).Frame, look(1.0f).Frame, look(2.0f).Frame);
        CHECK(look(0.9f).FrameBlend == 0.0f && look(0.9f).Stretch == 0.0f, "no fade and no stretch unless asked for");
        emitter.FlipbookBlend = true;
        CHECK(look(1.0f).Frame == 3 && std::abs(look(1.0f).FrameBlend - 0.5f) < 1e-4f, "half way between two frames: {} + {}", look(1.0f).Frame, look(1.0f).FrameBlend);
        CHECK(look(2.0f).Frame == 7 && look(2.0f).FrameBlend < 1e-4f, "the last frame at the end, nothing after it");
        emitter.FlipbookFPS = 10.0f;
        CHECK(look(0.0f).Frame == 4 && look(0.45f).Frame == 0 && std::abs(look(0.45f).FrameBlend - 0.5f) < 1e-3f, "at a rate it starts at its own frame and goes round: {} {}", look(0.0f).Frame, look(0.45f).Frame);
        emitter.AlignToVelocity = true;
        emitter.VelocityStretch = 0.2f;
        const glm::vec2 oct = glm::unpackUnorm2x16(look(0.0f).Direction) * 2.0f - 1.0f;
        CHECK(std::abs(look(0.0f).Stretch - 3.0f) < 1e-3f && std::abs(oct.x) < 1e-4f && std::abs(oct.y + 1.0f) < 1e-4f, "10 m/s downwards at 0.2: three times as long, along -Y: {} ({}, {})", look(0.0f).Stretch, oct.x, oct.y);

        VfxAsset asset;
        asset.Layers.resize(1);
        emitter.Texture = 1234;
        emitter.SpinMax = 45.0f;
        emitter.Lit = true;
        emitter.SizeOverLife = { { 0.0f, 0.1f }, { 0.4f, 0.8f }, { 1.0f, 0.0f } };
        emitter.ColorOverLife = { { 0.0f, glm::vec4(1.0f, 0.5f, 0.25f, 1.0f) }, { 1.0f, glm::vec4(0.0f) } };
        asset.Layers[0].Particle = emitter;
        const std::filesystem::path file = std::filesystem::temp_directory_path() / "nox-flipbook-test.nvfx";
        VfxAsset loaded;
        CHECK(asset.Save(file) && loaded.Load(file) && loaded.Layers.size() == 1, "a .nvfx is written and read");
        if (loaded.Layers.size() == 1)
        {
            const ParticleEmitterComponent& read = loaded.Layers[0].Particle;
            CHECK(read.Texture == emitter.Texture && read.FlipbookColumns == 4 && read.FlipbookRows == 2 && read.FlipbookFPS == 10.0f && read.FlipbookBlend, "the flipbook is in the file");
            CHECK(read.AlignToVelocity && read.VelocityStretch == 0.2f && read.SpinMax == 45.0f && read.Lit, "alignment, spin and light too");
            CHECK(read.SizeOverLife.size() == 3 && read.SizeOverLife[1].Size == 0.8f && read.ColorOverLife.size() == 2 && read.ColorOverLife[0].Color.g == 0.5f, "and the curves over life");
        }
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
    }

    void Clock()
    {
        Scene scene;
        CHECK(scene.GetTimeScale() == 1.0f && scene.SetTimeScale(0.25f) && scene.GetTimeScale() == 0.25f, "the time scale is the scheduler's");
        scene.SetTimeScale(-1.0f);
        CHECK(scene.GetTimeScale() == 0.0f, "never negative: {}", scene.GetTimeScale());
    }

    // Every component the Add Component menu offers is in the scene's file and comes back (UI Document was in neither).
    void Saved()
    {
        EnsureCoreComponentReflectionRegistered();
        const Ref<Scene> scene = CreateRef<Scene>(), loaded = CreateRef<Scene>();
        std::vector<std::pair<const TypeDesc*, Nox::UUID>> added;
        for (const TypeDesc* type : TypeRegistry::Get().AllComponents())
        {
            if (!type->HasFlag(TypeFlags::Removable) || !type->EntityOps.Add || !type->EntityOps.Has)
                continue;
            Entity entity = scene->CreateEntity(type->Name);
            if (!type->EntityOps.Has(entity))
                type->EntityOps.Add(entity);
            added.emplace_back(type, entity.GetUUID());
        }
        const bool read = SceneSerializer(loaded).DeserializeText(SceneSerializer(scene).SerializeToText());
        std::string lost;
        for (const auto& [type, id] : added)
            if (const Entity entity = loaded->GetEntityByUUID(id); !entity || !type->EntityOps.Has(entity))
                lost += " " + type->Name;
        CHECK(read && added.size() > 40 && lost.empty(), "{} kinds of components are saved and loaded; lost:{}", added.size(), lost.empty() ? " none" : lost);
    }
}

static void TestGameplay3D()
{
    SECTION("3D gameplay: triggers, contacts, queries, bursts, the clock");
    const NoxTasks::JobSystem jobs; // (scenes and their physics run on it, as in the application)
    Gameplay3DTest::Physics();
    Gameplay3DTest::Particles();
    Gameplay3DTest::Flipbooks();
    Gameplay3DTest::Clock();
    Gameplay3DTest::Saved();
}
