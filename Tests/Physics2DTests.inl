// 2D physics (Physics/Physics2DWorld): bodies from components, layers, triggers, one-way colliders, polygons, children, interpolation,
// characters, joints, queries, events -- a real scene run headless, tick by tick. Included by ToolsTest.cpp.
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Physics/Physics2DWorld.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include <NoxTasks/NoxTasks.h>

namespace Physics2DTest
{
    using namespace Nox;
    using BodyType = RigidBody2DComponent::BodyType;

    // A scene that plays: `Fixed` is a script's OnFixedUpdate, events are kept.
    struct Game
    {
        Scene World;
        std::function<void(float)> Fixed;
        std::vector<Physics2DEvent> Events;
        double Time = 0.0;

        Game()
        {
            World.GetSimScheduler().RegisterSystem("Fixed", SimPhase::PrePhysics, 0, [this](const SimTickContext&)
            {
                if (Fixed)
                    Fixed(1.0f / 60.0f);
            });
            World.GetSimScheduler().RegisterSystem("Events", SimPhase::PostPhysics, 0, [this](const SimTickContext&)
            {
                const auto events = World.GetPhysics2D()->TakeEvents();
                Events.insert(Events.end(), events.begin(), events.end());
            });
        }
        ~Game()
        {
            if (World.GetPhysics2D())
                World.OnRuntimeStop();
        }
        Physics2DWorld& Physics() { return *World.GetPhysics2D(); }
        void Start() { World.OnRuntimeStart(); }
        void Ticks(uint64_t count)
        {
            const uint64_t end = Physics().GetTick() + count;
            while (Physics().GetTick() < end)
                World.OnUpdateRuntime(Timestep(1.0f / 60.0f));
        }
        void Seconds(double seconds) { Ticks(static_cast<uint64_t>(seconds * 60.0 + 0.5)); }

        Entity Make(const char* name, const glm::dvec2& position, float angle = 0.0f, const glm::vec2& scale = glm::vec2(1.0f))
        {
            Entity entity = World.CreateEntity(name);
            auto& transform = entity.GetComponent<TransformComponent>();
            transform.Translation = { position, 0.0 };
            transform.Rotation.z = angle;
            transform.Scale = { scale, 1.0f };
            return entity;
        }
        Entity Box(const char* name, const glm::dvec2& position, const glm::vec2& half, float angle = 0.0f)
        {
            Entity entity = Make(name, position, angle);
            entity.AddComponent<BoxCollider2DComponent>().Size = half;
            return entity;
        }
        Entity Ball(const char* name, const glm::dvec2& position, float radius)
        {
            Entity entity = Make(name, position);
            entity.AddComponent<CircleCollider2DComponent>().Radius = radius;
            Body(entity, BodyType::Dynamic);
            return entity;
        }
        static RigidBody2DComponent& Body(Entity entity, BodyType type)
        {
            auto& body = entity.AddComponent<RigidBody2DComponent>();
            body.Type = type;
            return body;
        }
        Entity Hero(const glm::dvec2& position, float radius, float height)
        {
            Entity entity = Make("Hero", position);
            auto& capsule = entity.AddComponent<CapsuleCollider2DComponent>();
            capsule.Radius = radius;
            capsule.Height = height;
            entity.AddComponent<CharacterBody2DComponent>();
            return entity;
        }
        glm::dvec2 At(Entity entity)
        {
            glm::dvec2 position(0.0);
            double angle = 0.0;
            Physics().GetPose(entity, position, angle);
            return position;
        }
        double Angle(Entity entity)
        {
            glm::dvec2 position(0.0);
            double angle = 0.0;
            Physics().GetPose(entity, position, angle);
            return angle;
        }
        glm::dvec2 Drawn(Entity entity) { return glm::dvec2(entity.GetComponent<TransformComponent>().Translation); }
        int Count(PhysicsScriptEvent type, Entity target, Nox::UUID other = 0) const
        {
            return static_cast<int>(std::count_if(Events.begin(), Events.end(), [&](const Physics2DEvent& event)
                                                  { return event.Type == type && event.Target == static_cast<entt::entity>(target) && (other == 0 || event.Other == other); }));
        }
    };

    void SetActive(Entity entity, bool active)
    {
        if (active)
            entity.RemoveComponent<InactiveComponent>();
        else
            entity.AddComponent<InactiveComponent>();
    }

    constexpr auto kEnter = PhysicsScriptEvent::CollisionEnter2D, kExit = PhysicsScriptEvent::CollisionExit2D;
    constexpr auto kTriggerEnter = PhysicsScriptEvent::TriggerEnter2D, kTriggerExit = PhysicsScriptEvent::TriggerExit2D;

    void Units()
    {
        for (const float upm : { 1.0f, 16.0f, 100.0f })
        {
            WorldUnits::SetPerMeter(upm);
            Game game;
            game.Box("Floor", { 0.0, -0.5 * upm }, glm::vec2(20.0f, 0.5f) * upm);
            Entity free = game.Ball("Free", { 0.0, 10.0 * upm }, 0.5f * upm);
            Entity light = game.Ball("Light", { 2.0 * upm, 10.0 * upm }, 0.5f * upm);
            light.GetComponent<RigidBody2DComponent>().GravityScale = 0.0f;
            Entity heavy = game.Ball("Heavy", { 4.0 * upm, 10.0 * upm }, 0.5f * upm);
            heavy.GetComponent<RigidBody2DComponent>().GravityScale = 2.0f;
            Entity crate = game.Box("Crate", { 8.0 * upm, 0.5 * upm }, glm::vec2(0.5f) * upm);
            Game::Body(crate, BodyType::Dynamic);
            Entity pushed = game.Box("Pushed", { -8.0 * upm, 5.0 * upm }, glm::vec2(0.5f) * upm);
            Game::Body(pushed, BodyType::Dynamic).GravityScale = 0.0f;
            game.Fixed = [&](float) { game.Physics().AddForce(pushed, { 10.0f, 0.0f }); };
            game.Start();
            game.Seconds(1.0);
            const double fell = (10.0 * upm - game.At(free).y) / upm, fast = (10.0 * upm - game.At(heavy).y) / upm;
            CHECK(std::abs(fell - 4.905) < 0.12 && std::abs(fast - 9.81) < 0.5 && game.At(light).y == 10.0 * upm,
                  "{} units per meter: after 1 s a ball fell {:.3f} m (4.905), with gravity scale 2 {:.3f} m, with 0 none", upm, fell, fast);
            const float mass = game.Physics().GetMass(crate);
            const double speed = game.Physics().GetVelocity(pushed).x / upm;
            const double sunk = (0.5 * upm - game.At(crate).y) / upm;
            CHECK(std::abs(mass - 1.0f) < 1e-3f && std::abs(speed - 10.0) < 0.05 && std::abs(sunk) < 0.006,
                  "{} units per meter: 1 m^2 at density 1 is {:.4f} kg, 10 N make it {:.3f} m/s after 1 s; a crate rests {:.4f} m off its place", upm, mass, speed, sunk);
            game.Seconds(2.0);
            CHECK(!game.Physics().IsAwake(crate) && std::abs(game.At(crate).x - 8.0 * upm) < 2e-5 * upm, "{} units per meter: the resting crate sleeps where it was put (awake {}, moved {})", upm, game.Physics().IsAwake(crate), game.At(crate).x - 8.0 * upm);
        }
        WorldUnits::SetPerMeter(16.0f);
        Game game;
        Entity environment = game.Make("Environment", { 0.0, 0.0 });
        environment.AddComponent<Environment2DComponent>().Gravity = { 0.0f, -2.0f };
        Entity ball = game.Ball("Ball", { 0.0, 0.0 }, 8.0f);
        Entity damped = game.Ball("Damped", { 100.0, 0.0 }, 8.0f);
        damped.GetComponent<RigidBody2DComponent>().LinearDamping = 5.0f;
        game.Start();
        game.Seconds(1.0);
        const double fell = -game.At(ball).y / 16.0, slow = -game.At(damped).y / 16.0;
        game.Physics().SetGravity({ 0.0f, 0.0f });
        game.Physics().SetVelocity(ball, { 0.0f, 0.0f });
        const glm::dvec2 before = game.At(ball);
        game.Seconds(0.5);
        CHECK(std::abs(fell - 1.0) < 0.03 && slow < 0.4 && game.At(ball) == before && environment.GetComponent<Environment2DComponent>().Gravity.y == 0.0f,
              "Environment 2D's gravity 2 m/s^2: {:.3f} m in 1 s, damped {:.3f} m; set to 0 from a script it holds", fell, slow);
    }

    void Shapes()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        Game game;
        // A U from one concave polygon, a ball dropped into it stays between its arms.
        Entity cup = game.Make("Cup", { 0.0, 0.0 });
        cup.AddComponent<PolygonCollider2DComponent>().Points = { { -40, 0 }, { 40, 0 }, { 40, 60 }, { 24, 60 }, { 24, 16 }, { -24, 16 }, { -24, 60 }, { -40, 60 } };
        Entity ball = game.Ball("Ball", { 5.0, 100.0 }, 8.0f);
        // An open chain as ground, from above and below.
        Entity ground = game.Make("Ground", { 200.0, 0.0 });
        auto& chain = ground.AddComponent<PolygonCollider2DComponent>();
        chain.Chain = true;
        chain.Points = { { -80, 20 }, { -40, 0 }, { 40, 0 }, { 80, 20 } };
        Entity onChain = game.Ball("OnChain", { 160.0, 60.0 }, 8.0f);
        Entity below = game.Ball("Below", { 200.0, -40.0 }, 8.0f);
        below.GetComponent<RigidBody2DComponent>().GravityScale = -1.0f;
        // A box on a scaled, turned, mirrored child of a parent.
        Entity parent = game.Make("Parent", { 400.0, 0.0 }, glm::radians(90.0f), { -2.0f, 1.0f });
        Entity child = game.Box("Child", { 0.0, 0.0 }, { 8.0f, 40.0f });
        child.SetParent(parent);
        child.GetComponent<TransformComponent>().Translation = { 10.0, 0.0, 0.0 };
        child.GetComponent<TransformComponent>().Rotation = {};
        child.GetComponent<TransformComponent>().Scale = glm::vec3(1.0f);
        Entity onChild = game.Ball("OnChild", { 420.0, 60.0 }, 8.0f);
        // A dynamic body with colliders of children: a dumbbell; its weight is both.
        Entity bell = game.Make("Bell", { 600.0, 50.0 });
        Game::Body(bell, BodyType::Dynamic);
        for (const double side : { -20.0, 20.0 })
        {
            Entity end = game.Make("End", { 0.0, 0.0 });
            end.AddComponent<BoxCollider2DComponent>().Size = glm::vec2(8.0f);
            end.SetParent(bell);
            end.GetComponent<TransformComponent>().Translation = { side, 0.0, 0.0 };
        }
        Entity floor = game.Box("Floor", { 600.0, -10.0 }, { 100.0f, 10.0f });
        // A flat capsule lies, an upright one stands.
        Entity lying = game.Make("Lying", { 560.0, 60.0 });
        auto& capsule = lying.AddComponent<CapsuleCollider2DComponent>();
        capsule.Horizontal = true;
        capsule.Radius = 4.0f;
        capsule.Height = 24.0f;
        Game::Body(lying, BodyType::Dynamic);
        game.Start();
        game.Seconds(4.0);
        const glm::dvec2 inCup = game.At(ball);
        CHECK(std::abs(inCup.y - 24.0) < 0.2 && std::abs(inCup.x) < 16.1, "a ball dropped into a U made of one polygon lies on its bottom: ({:.2f}, {:.2f})", inCup.x, inCup.y);
        const glm::dvec2 rolled = game.At(onChain), hung = game.At(below);
        const double along = std::max(std::abs(rolled.x - 200.0) - 40.0, 0.0), surface = std::max(along * 0.5 + 8.0 * std::sqrt(1.25), 8.0 + along * 0.0);
        CHECK((std::abs(rolled.x - 200.0) < 40.0 ? std::abs(rolled.y - 8.0) < 0.2 : rolled.y > 7.8 && rolled.y < surface + 0.2) && std::abs(hung.y + 8.0) < 0.2, "an open chain holds from above ({:.2f}, {:.2f}) and from below ({:.2f})", rolled.x, rolled.y, hung.y);
        // Parent turned 90 degrees and mirrored along x: the child's place (10, 0) is (0, -20) from it, its half size 8 x 2 across becomes the height.
        const glm::dvec2 onBox = game.At(onChild);
        CHECK(std::abs(onBox.y - (-20.0 + 16.0 + 8.0)) < 0.2, "a collider below a scaled, turned and mirrored parent is where it is drawn: a ball lies at {:.2f} (4)", onBox.y);
        const glm::dvec2 bellAt = game.At(bell);
        const float mass = game.Physics().GetMass(bell);
        CHECK(std::abs(bellAt.y - 8.0) < 0.2 && std::abs(mass - 2.0f) < 1e-3f, "two children's boxes are one body: it lies at {:.2f} (8), {:.3f} kg (2)", bellAt.y, mass);
        CHECK(std::abs(game.At(lying).y - 4.0) < 0.2, "a capsule lying down rests on its side: {:.2f} (4)", game.At(lying).y);
        (void)floor;
    }

    void Layers()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        Game game;
        Entity floor = game.Box("Floor", { 0.0, -8.0 }, { 400.0f, 8.0f });
        Game::Body(floor, BodyType::Static).Layer = 2;
        Entity through = game.Ball("Through", { -50.0, 50.0 }, 8.0f);
        through.GetComponent<RigidBody2DComponent>().Mask = 1; // not layer 2
        Entity held = game.Ball("Held", { 50.0, 50.0 }, 8.0f);
        Entity asym = game.Ball("OtherSideOnly", { 150.0, 50.0 }, 8.0f);
        asym.GetComponent<RigidBody2DComponent>().Layer = 4;
        floor.GetComponent<RigidBody2DComponent>().Mask = ~4u; // the floor does not want it
        game.Start();
        game.Seconds(2.0);
        CHECK(game.At(through).y < -100.0 && std::abs(game.At(held).y - 8.0) < 0.2 && game.At(asym).y < -100.0,
              "layers and masks: through {:.0f}, held {:.2f}, refused by the floor's mask {:.0f}", game.At(through).y, game.At(held).y, game.At(asym).y);
        // Changed while it runs.
        held.GetComponent<RigidBody2DComponent>().Mask = 1;
        game.Seconds(1.0);
        CHECK(game.At(held).y < -50.0, "a mask changed while it runs: the floor lets go ({:.0f})", game.At(held).y);
    }

    void Triggers()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        Game game;
        Entity coin = game.Make("Coin", { 0.0, 0.0 }); // no Rigidbody 2D
        auto& area = coin.AddComponent<CircleCollider2DComponent>();
        area.Radius = 8.0f;
        area.IsSensor = true;
        Entity ball = game.Ball("Ball", { 0.0, 60.0 }, 8.0f);
        // A pipe as Flappy moves it: a kinematic root moved by its transform, its collider a trigger; a bird falls nowhere.
        Entity pipe = game.Box("Pipe", { 300.0, 200.0 }, { 8.0f, 40.0f });
        pipe.GetComponent<BoxCollider2DComponent>().IsSensor = true;
        Game::Body(pipe, BodyType::Kinematic);
        Entity bird = game.Ball("Bird", { 200.0, 200.0 }, 8.0f);
        bird.GetComponent<RigidBody2DComponent>().GravityScale = 0.0f;
        // The same without a Rigidbody 2D (a static collider a script moves).
        Entity gate = game.Box("Gate", { 340.0, 200.0 }, { 4.0f, 40.0f });
        gate.GetComponent<BoxCollider2DComponent>().IsSensor = true;
        // A trigger that reports only layer 8, a ball in layer 1.
        Entity picky = game.Box("Picky", { 200.0, 0.0 }, { 20.0f, 20.0f });
        picky.GetComponent<BoxCollider2DComponent>().IsSensor = true;
        Game::Body(picky, BodyType::Static).Mask = 8;
        Entity one = game.Ball("One", { 200.0, 0.0 }, 4.0f);
        one.GetComponent<RigidBody2DComponent>().GravityScale = 0.0f;
        game.Fixed = [&](float dt)
        {
            for (Entity moved : { pipe, gate })
            {
                moved.GetComponent<TransformComponent>().Translation.x -= 100.0 * dt;
                moved.MarkTransformDirty();
            }
        };
        game.Start();
        game.Seconds(3.0);
        CHECK(game.Count(kTriggerEnter, coin, ball.GetUUID()) == 1 && game.Count(kTriggerExit, coin, ball.GetUUID()) == 1 && game.Count(kTriggerEnter, ball, coin.GetUUID()) == 1 &&
                  game.Count(kTriggerExit, ball) == 1 && game.Count(kEnter, ball) == 0 && game.At(ball).y < -200.0,
              "a trigger without a Rigidbody 2D: both hear one enter and one exit, nothing is stopped");
        CHECK(game.Count(kTriggerEnter, bird, pipe.GetUUID()) == 1 && game.Count(kTriggerExit, bird, pipe.GetUUID()) == 1 && game.Count(kTriggerEnter, bird, gate.GetUUID()) == 1 &&
                  game.Count(kTriggerExit, bird, gate.GetUUID()) == 1 && std::abs(game.Drawn(pipe).x) < 1.8 && game.At(bird).x == 200.0,
              "triggers moved by their transform, kinematic or without a body: one enter, one exit each; they went where they were put ({:.3f})", game.Drawn(pipe).x);
        CHECK(game.Count(kTriggerEnter, picky) == 0 && game.Count(kTriggerEnter, one) == 0, "a trigger reports only the layers in its mask");
        picky.GetComponent<RigidBody2DComponent>().Mask = ~0u;
        game.Ticks(2);
        const bool entered = game.Count(kTriggerEnter, picky, one.GetUUID()) == 1;
        // Switched off inside, on again, destroyed inside.
        SetActive(one, false);
        game.Ticks(2);
        const int offExits = game.Count(kTriggerExit, picky, one.GetUUID());
        SetActive(one, true);
        game.Ticks(2);
        const int onEnters = game.Count(kTriggerEnter, picky, one.GetUUID());
        const Nox::UUID id = one.GetUUID();
        game.World.QueueDestroy(one);
        game.Ticks(2);
        CHECK(entered && offExits == 1 && onEnters == 2 && game.Count(kTriggerExit, picky, id) == 2, "in a trigger: switched off is an exit, on an enter, destroyed an exit");

        // A bullet through a thin trigger within one tick.
        Entity thin = game.Box("Thin", { 1000.0, 0.0 }, { 1.0f, 40.0f });
        thin.GetComponent<BoxCollider2DComponent>().IsSensor = true;
        Entity bullet = game.Ball("Bullet", { 900.0, 0.0 }, 2.0f);
        bullet.GetComponent<RigidBody2DComponent>().GravityScale = 0.0f;
        bullet.GetComponent<RigidBody2DComponent>().Continuous = true;
        game.Physics().SetVelocity(bullet, { 3700.0f, 0.0f });
        game.Ticks(5);
        CHECK(game.At(bullet).x > 1150.0 && game.Count(kTriggerEnter, thin, bullet.GetUUID()) == 1 && game.Count(kTriggerExit, thin, bullet.GetUUID()) == 1,
              "a Continuous body of 230 m/s does not miss a 2-unit trigger (at {:.0f})", game.At(bullet).x);
    }

    void Contacts()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        Game game;
        Entity floor = game.Box("Floor", { 0.0, -8.0 }, { 400.0f, 8.0f });
        Entity ball = game.Ball("Ball", { 0.0, 8.0 + 5.0 * m }, 8.0f);
        Entity crate = game.Box("Crate", { 100.0, 8.0 }, { 8.0f, 8.0f });
        Game::Body(crate, BodyType::Dynamic);
        game.Start();
        game.Seconds(3.0);
        const auto hit = std::find_if(game.Events.begin(), game.Events.end(), [&](const Physics2DEvent& event) { return event.Type == kEnter && event.Target == static_cast<entt::entity>(ball); });
        const bool there = hit != game.Events.end();
        CHECK(there && game.Count(kEnter, ball) == 1 && game.Count(kEnter, floor, ball.GetUUID()) == 1 && game.Count(kExit, ball) == 0 && game.Count(kEnter, crate) == 1 && game.Count(kExit, crate) == 0,
              "a landing ball and a crate that falls asleep: one enter each, no exit");
        CHECK(there && std::abs(hit->ImpactSpeed / m - 9.9f) < 0.3f && glm::length(hit->Normal - glm::vec2(0.0f, 1.0f)) < 1e-3f && glm::length(hit->Point) < 1.0f,
              "it hit with {:.2f} m/s (9.9 after 5 m), normal ({:.2f}, {:.2f}), at ({:.2f}, {:.2f})", there ? hit->ImpactSpeed / m : 0.0f, there ? hit->Normal.x : 0.0f,
              there ? hit->Normal.y : 0.0f, there ? hit->Point.x : 0.0f, there ? hit->Point.y : 0.0f);
        // The floor goes away under both.
        const Nox::UUID floorId = floor.GetUUID();
        SetActive(floor, false);
        game.Ticks(2);
        const bool exits = game.Count(kExit, ball, floorId) == 1 && game.Count(kExit, crate, floorId) == 1;
        const double fallen = 8.0 - game.At(crate).y;
        SetActive(floor, true);
        game.Seconds(1.0);
        CHECK(exits && fallen > 0.0 && game.Count(kEnter, crate, floorId) == 2 && std::abs(game.At(crate).y - 8.0) < 0.2,
              "a floor switched off: an exit each and the sleeping crate falls; on again it holds ({:.2f})", game.At(crate).y);
        // Colliders changed while it runs.
        game.Events.clear();
        crate.GetComponent<BoxCollider2DComponent>().Size = { 8.0f, 16.0f };
        game.Seconds(1.0);
        CHECK(std::abs(game.At(crate).y - 16.0) < 0.3 && game.Count(kExit, crate) == 0, "a collider made higher while it rests pushes its body up ({:.2f}) and the touch goes on", game.At(crate).y);
        // Components that come and go.
        Entity late = game.Box("Late", { -100.0, 60.0 }, { 8.0f, 8.0f });
        game.Ticks(5);
        const bool still = game.At(late).y == 60.0;
        Game::Body(late, BodyType::Dynamic);
        game.Seconds(2.0);
        const double landed = game.At(late).y;
        late.RemoveComponent<BoxCollider2DComponent>();
        game.Seconds(1.0);
        CHECK(still && std::abs(landed - 8.0) < 0.2 && game.At(late).y < -20.0, "a Rigidbody 2D added later falls to the floor ({:.2f}), its collider removed it falls through ({:.0f})", landed, game.At(late).y);
        const int before = static_cast<int>(game.Physics().GetBodyCount());
        late.RemoveComponent<RigidBody2DComponent>();
        game.Ticks(1);
        CHECK(static_cast<int>(game.Physics().GetBodyCount()) == before - 1, "a removed Rigidbody 2D leaves no body behind");
    }

    void OneWay()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        Game game;
        Entity plank = game.Box("Plank", { 0.0, 0.0 }, { 60.0f, 2.0f });
        plank.GetComponent<BoxCollider2DComponent>().OneWay = true;
        Entity up = game.Box("Up", { 0.0, -40.0 }, { 8.0f, 8.0f });
        Game::Body(up, BodyType::Dynamic);
        Entity down = game.Ball("Down", { 40.0, 60.0 }, 8.0f);
        // A lift through which things come up, going up itself.
        Entity lift = game.Box("Lift", { 200.0, 0.0 }, { 40.0f, 2.0f });
        lift.GetComponent<BoxCollider2DComponent>().OneWay = true;
        Game::Body(lift, BodyType::Kinematic);
        Entity rider = game.Box("Rider", { 200.0, 10.0 }, { 8.0f, 8.0f });
        Game::Body(rider, BodyType::Dynamic);
        game.Start();
        game.Physics().SetVelocity(up, { 0.0f, 12.0f * m });
        game.Physics().SetVelocity(lift, { 0.0f, 32.0f });
        double highest = -100.0;
        for (int tick = 0; tick < 180; ++tick)
        {
            game.Ticks(1);
            highest = std::max(highest, game.At(up).y);
        }
        const double free = -40.0 + 12.0 * 12.0 / (2.0 * 9.81) * m;
        CHECK(std::abs(highest - free) < 4.0 && std::abs(game.At(up).y - 10.0) < 0.2, "a crate shot up through a one-way collider keeps its speed (top {:.1f}, free flight {:.1f}) and comes to rest on it ({:.2f})",
              highest, free, game.At(up).y);
        CHECK(std::abs(game.At(down).y - 10.0) < 0.2, "a ball falling onto it is held ({:.2f})", game.At(down).y);
        CHECK(std::abs(game.At(rider).y - game.At(lift).y - 10.0) < 0.3 && std::abs(game.At(lift).y - 96.0) < 0.1, "a one-way lift carries a crate ({:.2f} above it)", game.At(rider).y - game.At(lift).y);
        CHECK(game.Count(kEnter, up) == 1, "going up through it is no touch: {} enter", game.Count(kEnter, up));
    }

    void Drawing()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        Game game;
        Entity glider = game.Ball("Glider", { 0.0, 0.0 }, 8.0f);
        glider.GetComponent<RigidBody2DComponent>().GravityScale = 0.0f;
        game.Start();
        game.Physics().SetVelocity(glider, { 144.0f, 0.0f });
        std::vector<double> places;
        for (int frame = 0; frame < 144; ++frame)
        {
            game.World.OnUpdateRuntime(Timestep(1.0f / 144.0f));
            places.push_back(game.Drawn(glider).x);
        }
        double smallest = 1e9, largest = -1e9;
        for (size_t i = 10; i + 1 < places.size(); ++i)
        {
            smallest = std::min(smallest, places[i + 1] - places[i]);
            largest = std::max(largest, places[i + 1] - places[i]);
        }
        CHECK(smallest > 0.99 && largest < 1.01, "60 ticks drawn at 144 frames a second: every frame moves {:.4f} to {:.4f} units (1)", smallest, largest);
        // A transform written from outside is a teleport: no frame in between.
        glider.GetComponent<TransformComponent>().Translation.x = 1000.0;
        glider.MarkTransformDirty();
        game.World.OnUpdateRuntime(Timestep(1.0f / 144.0f));
        const double after = game.Drawn(glider).x;
        const float speed = game.Physics().GetVelocity(glider).x;
        game.World.OnUpdateRuntime(Timestep(1.0f / 144.0f));
        CHECK(after >= 1000.0 && after < 1003.0 && game.Drawn(glider).x < 1005.0 && speed == 144.0f, "put to x = 1000 it is there in the same frame ({:.2f}) and flies on", after);

        // Ticks do not depend on the frames: the same pile at 30, 60 and 144 frames a second.
        std::vector<std::vector<glm::dvec2>> ends;
        std::vector<uint64_t> ticks;
        for (const float rate : { 30.0f, 60.0f, 144.0f })
        {
            Game pile;
            pile.Box("Floor", { 0.0, -8.0 }, { 400.0f, 8.0f });
            std::vector<Entity> crates;
            for (int i = 0; i < 30; ++i)
            {
                Entity crate = pile.Box("Crate", { (i % 5) * 17.0 + i * 0.3, 20.0 + i * 12.0 }, { 8.0f, 6.0f }, static_cast<float>(i) * 0.1f);
                Game::Body(crate, BodyType::Dynamic);
                crates.push_back(crate);
            }
            std::vector<glm::dvec2> places2;
            pile.Fixed = [&](float)
            {
                if (pile.Physics().GetTick() == 240 && places2.empty())
                    for (Entity crate : crates)
                        places2.push_back(pile.At(crate));
            };
            pile.Start();
            while (pile.Physics().GetTick() < 245)
                pile.World.OnUpdateRuntime(Timestep(1.0f / rate));
            ticks.push_back(places2.size());
            ends.push_back(places2);
        }
        CHECK(ends[0].size() == 30 && ends[0] == ends[1] && ends[1] == ends[2], "30 crates falling for 4 s end in exactly the same places at 30, 60 and 144 frames a second ({}, {}, {} crates; 30 = 60 {}, 60 = 144 {})", ticks[0], ticks[1], ticks[2],
              ends[0] == ends[1], ends[1] == ends[2]);
    }

    void Kinematic()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        Game game;
        // Moved by its transform every tick: a platform that carries a crate, a wall that pushes one.
        Entity platform = game.Box("Platform", { 0.0, 0.0 }, { 40.0f, 4.0f });
        Game::Body(platform, BodyType::Kinematic);
        Entity crate = game.Box("Crate", { 0.0, 12.0 }, { 8.0f, 8.0f });
        Game::Body(crate, BodyType::Dynamic);
        crate.GetComponent<BoxCollider2DComponent>().Friction = 1.0f;
        game.Box("Floor", { 500.0, -8.0 }, { 200.0f, 8.0f });
        Entity wall = game.Box("Wall", { 400.0, 20.0 }, { 4.0f, 20.0f });
        Entity pushed = game.Box("Pushed", { 430.0, 8.0 }, { 8.0f, 8.0f });
        Game::Body(pushed, BodyType::Dynamic);
        // Turned and carried below a spinning parent.
        Entity spinner = game.Make("Spinner", { 0.0, 300.0 });
        Game::Body(spinner, BodyType::Kinematic);
        Entity arm = game.Box("Arm", { 0.0, 0.0 }, { 4.0f, 4.0f });
        Game::Body(arm, BodyType::Kinematic);
        arm.SetParent(spinner);
        arm.GetComponent<TransformComponent>().Translation = { 50.0, 0.0, 0.0 };
        game.Fixed = [&](float dt)
        {
            platform.GetComponent<TransformComponent>().Translation.x += 32.0 * dt;
            wall.GetComponent<TransformComponent>().Translation.x += 32.0 * dt;
        };
        game.Start();
        game.Physics().SetAngularVelocity(spinner, glm::radians(90.0f));
        game.Seconds(1.0);
        const double slipped = game.At(crate).x - game.At(platform).x;
        game.Seconds(1.0);
        const double carriedBy = game.At(crate).x - game.At(platform).x - slipped;
        CHECK(std::abs(game.At(platform).x - 64.0) < 0.6 && std::abs(carriedBy) < 0.05 && std::abs(game.At(crate).x - game.At(platform).x) < 5.5, "a platform moved by its transform ({:.2f}) carries the crate on it ({:.2f}, it slips 4.6 until it is as fast)",
              game.At(platform).x, game.At(crate).x);
        CHECK(game.At(pushed).x > game.At(wall).x + 11.8, "a wall without a Rigidbody 2D that a script moves pushes a crate ({:.2f}, wall {:.2f})", game.At(pushed).x, game.At(wall).x);
        const glm::dvec2 armAt = game.At(arm), expected = glm::dvec2(0.0, 300.0) + 50.0 * glm::dvec2(std::cos(game.Angle(spinner)), std::sin(game.Angle(spinner)));
        CHECK(std::abs(game.Angle(spinner) - glm::pi<double>()) < 1e-3 && glm::length(armAt - expected) < 1.4 && game.Drawn(arm) == glm::dvec2(50.0, 0.0),
              "a kinematic child goes round with its spinning parent ({:.2f} off, a tick is 1.3), its own transform untouched ({:.6f}, {:.6f}); turned {:.5f}", glm::length(armAt - expected),
              game.Drawn(arm).x, game.Drawn(arm).y, game.Angle(spinner));
        Game crawl;
        Entity snail = crawl.Box("Snail", { 0.0, 0.0 }, { 40.0f, 4.0f });
        Game::Body(snail, BodyType::Kinematic);
        Entity load = crawl.Box("Load", { 0.0, 12.0 }, { 8.0f, 8.0f });
        Game::Body(load, BodyType::Dynamic);
        crawl.Start();
        crawl.Physics().SetVelocity(snail, { 0.3f, 0.0f });
        crawl.Seconds(5.0);
        CHECK(std::abs(crawl.At(snail).x - 1.5) < 0.01 && std::abs(crawl.At(load).x - 1.5) < 0.02, "a platform of 2 cm/s does not fall asleep: {:.3f} units in 5 s (1.5), the crate on it {:.3f}", crawl.At(snail).x, crawl.At(load).x);
        // One that OnUpdate moves reads back what it wrote.
        Game frames;
        Entity mover = frames.Box("Mover", { 0.0, 0.0 }, { 8.0f, 8.0f });
        Game::Body(mover, BodyType::Kinematic);
        frames.Start();
        for (int i = 0; i < 100; ++i)
        {
            mover.GetComponent<TransformComponent>().Translation.x += 1.0;
            frames.World.OnUpdateRuntime(Timestep(1.0f / 144.0f));
        }
        CHECK(std::abs(frames.Drawn(mover).x - 100.0) < 1e-6, "moved by 1 in 100 frames of any length it is at {:.4f}", frames.Drawn(mover).x);
    }

    // The character: gravity, walking and jumping as a script does it.
    struct Walker
    {
        Game& World;
        Entity Hero;
        float Walk = 0.0f;
        float Gravity = 9.81f * 16.0f * 2.0f;
        bool Jump = false;
        float JumpSpeed = 9.0f * 16.0f;
        double MaxUp = 0.0, MaxDown = 0.0; // the largest step up / down of a tick
        int OffFloor = 0;

        CharacterBody2DComponent& Body() const { return const_cast<Entity&>(Hero).GetComponent<CharacterBody2DComponent>(); }
        void Tick(float dt)
        {
            auto& body = Body();
            body.Velocity.x = Walk;
            body.Velocity.y = body.OnFloor ? 0.0f : body.Velocity.y - Gravity * dt;
            if (std::exchange(Jump, false))
                body.Velocity.y = JumpSpeed;
            const glm::dvec2 before = World.At(Hero);
            World.Physics().MoveAndSlide(Hero, dt);
            const double step = World.At(Hero).y - before.y;
            MaxUp = std::max(MaxUp, step);
            MaxDown = std::max(MaxDown, -step);
            OffFloor += !body.OnFloor;
        }
        void Reset() { MaxUp = MaxDown = 0.0, OffFloor = 0; }
    };

    void Character()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        const double skin = 0.005 * m;
        {
            Game game;
            // Flat ground of separate boxes (seams), a 30 degree ramp up and down again, a wall.
            for (int i = 0; i < 20; ++i)
                game.Box("Tile", { i * 16.0, -8.0 }, { 8.0f, 8.0f });
            Entity ramp = game.Make("Ramp", { 312.0, 0.0 });
            ramp.AddComponent<PolygonCollider2DComponent>().Points = { { 0, 0 }, { 104, 60 }, { 208, 0 } };
            game.Box("After", { 600.0, -8.0 }, { 100.0f, 8.0f });
            Entity wall = game.Box("Wall", { 640.0, 50.0 }, { 8.0f, 50.0f });
            Entity hero = game.Hero({ 0.0, 60.0 }, 6.0f, 24.0f);
            Walker walker{ game, hero };
            game.Fixed = [&](float dt) { walker.Tick(dt); };
            game.Start();
            game.Seconds(1.0);
            const double rest = game.At(hero).y;
            walker.Reset();
            game.Seconds(1.0);
            CHECK(std::abs(rest - 12.0 - skin) < 1e-3 && walker.MaxUp == 0.0 && walker.MaxDown == 0.0 && walker.Body().OnFloor, "a character lands and stands still to the last digit, {:.4f} above its floor (gap {:.4f})",
                  rest - 12.0, skin);
            walker.Walk = 6.0f * m;
            walker.Reset();
            game.Seconds(2.5);
            CHECK(std::abs(game.At(hero).x - 240.0) < 0.1 && walker.MaxUp < 1e-3 && walker.OffFloor == 0, "walking over 15 seams between boxes: {:.2f} of 240 units, never off the floor, no bump ({:.5f})", game.At(hero).x,
                  walker.MaxUp);
            // Up and down the ramp at the same speed along the ground.
            while (game.At(hero).x < 330.0)
                game.Ticks(1);
            const glm::dvec2 low = game.At(hero);
            walker.Reset();
            game.Ticks(30);
            const double climbed = glm::length(game.At(hero) - low);
            const glm::vec2 slope = walker.Body().FloorNormal;
            CHECK(std::abs(climbed - 48.0) < 0.5 && walker.OffFloor == 0 && std::abs(slope.y - std::cos(std::atan2(60.0, 104.0))) < 1e-3, "up a 30 degree slope at the same pace: {:.2f} of 48 units, floor normal ({:.2f}, {:.2f})", climbed,
                  slope.x, slope.y);
            while (game.At(hero).x < 440.0)
                game.Ticks(1);
            const glm::dvec2 high = game.At(hero);
            game.Ticks(30);
            CHECK(walker.OffFloor == 0 && std::abs(glm::length(game.At(hero) - high) - 48.0) < 0.5, "over the top and down: held to the slope, {:.2f} of 48 units, {} ticks in the air", glm::length(game.At(hero) - high), walker.OffFloor);
            // Standing on it does not slide.
            walker.Walk = 0.0f;
            const glm::dvec2 stood = game.At(hero);
            game.Seconds(1.0);
            CHECK(glm::length(game.At(hero) - stood) < 0.01, "standing on the slope for 1 s it moves {:.5f}", glm::length(game.At(hero) - stood));
            walker.Walk = 6.0f * m;
            game.Seconds(3.0);
            const double against = game.At(hero).x;
            game.Events.clear();
            walker.Reset();
            game.Seconds(1.0);
            CHECK(std::abs(against + 6.0 + skin - 632.0) < 0.01 && game.At(hero).x == against && walker.MaxUp == 0.0 && walker.MaxDown == 0.0 && walker.Body().OnWall && walker.Body().Velocity.x == 0.0f &&
                      walker.Body().WallNormal.x < -0.99f && game.Events.empty(),
                  "against a wall in a corner: still ({:.3f} from it), on wall, no velocity left, no events", 632.0 - against - 6.0);
            // Collision events.
            walker.Walk = -6.0f * m;
            game.Ticks(10);
            CHECK(game.Count(kExit, hero, wall.GetUUID()) == 1 && game.Count(kExit, wall, hero.GetUUID()) == 1, "leaving the wall is one exit for both");
            // A jump: as high as physics says, and it lands.
            walker.Walk = 0.0f;
            game.Ticks(5);
            const double ground = game.At(hero).y;
            walker.Jump = true;
            double top = 0.0;
            for (int i = 0; i < 90; ++i)
            {
                game.Ticks(1);
                top = std::max(top, game.At(hero).y - ground);
            }
            const double expected = walker.JumpSpeed * walker.JumpSpeed / (2.0 * walker.Gravity);
            CHECK(std::abs(top - expected) < 2.5 && walker.Body().OnFloor && std::abs(game.At(hero).y - ground) < 0.01, "a jump rises {:.2f} (free {:.2f}) and lands where it began", top, expected);
        }
        {
            // A slope steeper than Max Slope is a wall; a low ceiling; stairs lower than the snap.
            Game game;
            game.Box("Floor", { 0.0, -8.0 }, { 400.0f, 8.0f });
            Entity steep = game.Make("Steep", { 60.0, 0.0 });
            steep.AddComponent<PolygonCollider2DComponent>().Points = { { 0, 0 }, { 40, 80 }, { 40, 0 } };
            game.Box("Ceiling", { -100.0, 60.0 }, { 40.0f, 8.0f });
            Entity hero = game.Hero({ 0.0, 12.1 }, 6.0f, 24.0f);
            Walker walker{ game, hero };
            game.Fixed = [&](float dt) { walker.Tick(dt); };
            game.Start();
            walker.Walk = 5.0f * m;
            game.Seconds(2.0);
            const glm::dvec2 foot = game.At(hero);
            CHECK(foot.y < 13.0 && walker.Body().OnWall && walker.Body().OnFloor, "a 63 degree slope is a wall: it stays at its foot ({:.2f}, {:.2f})", foot.x, foot.y);
            // Dropped onto it, it slides down.
            walker.Walk = 0.0f;
            game.Physics().Teleport(hero, { 88.0, 100.0 }, 0.0);
            game.Seconds(2.0);
            CHECK(game.At(hero).y < 13.0 && game.At(hero).x < 62.0, "dropped onto it, it slides down to the floor ({:.2f}, {:.2f})", game.At(hero).x, game.At(hero).y);
            game.Physics().Teleport(hero, { -100.0, 12.1 }, 0.0);
            game.Ticks(10);
            walker.JumpSpeed = 20.0f * m;
            walker.Jump = true;
            game.Ticks(12);
            const bool hitCeiling = game.At(hero).y <= 40.0 && walker.Body().Velocity.y <= 0.0f;
            game.Seconds(1.0);
            CHECK(hitCeiling && std::abs(game.At(hero).y - 12.08) < 0.05, "a jump into a ceiling ends there and it falls down again");
        }
        {
            // One-way platforms and platforms that move.
            Game game;
            game.Box("Floor", { 0.0, -8.0 }, { 400.0f, 8.0f });
            Entity plank = game.Box("Plank", { 0.0, 40.0 }, { 30.0f, 2.0f });
            plank.GetComponent<BoxCollider2DComponent>().OneWay = true;
            Entity hero = game.Hero({ 0.0, 12.1 }, 6.0f, 24.0f);
            Walker walker{ game, hero };
            walker.JumpSpeed = 13.0f * m;
            std::function<void(float)> move;
            game.Fixed = [&](float dt)
            {
                if (move)
                    move(dt);
                walker.Tick(dt);
            };
            game.Start();
            game.Ticks(5);
            walker.Jump = true;
            game.Seconds(1.5);
            CHECK(std::abs(game.At(hero).y - 54.0 - skin) < 0.01, "a jump through a one-way platform lands on it ({:.3f})", game.At(hero).y);

            // (moved by its velocity, by its transform, with an up and down, and fast)
            for (int kind = 0; kind < 4; ++kind)
            {
                Entity lift = game.Box("Lift", { 150.0, 20.0 + kind * 100.0 }, { 30.0f, 4.0f });
                Game::Body(lift, BodyType::Kinematic);
                game.Ticks(1);
                walker.Walk = 0.0f;
                game.Physics().Teleport(hero, { 150.0, 40.0 + kind * 100.0 }, 0.0);
                game.Seconds(0.5);
                double time = 0.0;
                if (kind == 0)
                    game.Physics().SetVelocity(lift, { 40.0f, -4.0f });
                else if (kind == 1)
                    move = [&, lift](float dt) mutable { lift.GetComponent<TransformComponent>().Translation += glm::dvec3(40.0 * dt, 24.0 * dt, 0.0); };
                else if (kind == 2)
                    move = [&, lift, kind](float dt) mutable
                    {
                        time += dt;
                        lift.GetComponent<TransformComponent>().Translation.y = 20.0 + kind * 100.0 + std::sin(time * 4.0) * 18.0;
                    };
                else
                    game.Physics().SetVelocity(lift, { 0.0f, 400.0f });
                game.Ticks(10);
                const glm::dvec2 offset = game.At(hero) - game.At(lift);
                double drift = 0.0;
                walker.Reset();
                for (int tick = 0; tick < 90; ++tick)
                {
                    game.Ticks(1);
                    drift = std::max(drift, glm::length(game.At(hero) - game.At(lift) - offset));
                }
                move = nullptr;
                CHECK(drift < 0.02 && walker.OffFloor == 0, "a moving platform ({}) carries it: at most {:.4f} units off its place, {} ticks off the floor",
                      kind == 0 ? "its velocity" : kind == 1 ? "its transform" : kind == 2 ? "up and down" : "25 m/s up", drift, walker.OffFloor);
                if (kind == 0)
                {
                    walker.JumpSpeed = 5.0f * m;
                    walker.Jump = true;
                    const double from = game.At(hero).x;
                    game.Ticks(1);
                    CHECK(walker.Body().Velocity.x > 39.0f || game.At(hero).x - from > 0.6, "it leaves the platform with the platform's speed ({:.1f})", walker.Body().Velocity.x);
                    walker.JumpSpeed = 13.0f * m;
                }
                game.World.QueueDestroy(lift);
                game.Ticks(1);
            }
        }
        {
            // Pushing, being in triggers, other characters, top-down.
            Game game;
            game.Box("Floor", { 0.0, -8.0 }, { 800.0f, 8.0f });
            Entity crate = game.Box("Crate", { 60.0, 8.0 }, { 8.0f, 8.0f });
            Game::Body(crate, BodyType::Dynamic);
            Entity rock = game.Box("Rock", { -60.0, 8.0 }, { 8.0f, 8.0f });
            Game::Body(rock, BodyType::Dynamic);
            rock.GetComponent<BoxCollider2DComponent>().Density = 1000.0f;
            Entity zone = game.Box("Zone", { 30.0, 20.0 }, { 4.0f, 20.0f });
            zone.GetComponent<BoxCollider2DComponent>().IsSensor = true;
            Entity hero = game.Hero({ 0.0, 12.1 }, 6.0f, 24.0f);
            Walker walker{ game, hero };
            game.Fixed = [&](float dt) { walker.Tick(dt); };
            game.Start();
            walker.Walk = 3.0f * m;
            game.Seconds(3.0);
            const double pushed = game.At(crate).x;
            CHECK(pushed > 100.0 && pushed - game.At(hero).x > 13.9 && game.Count(kTriggerEnter, zone, hero.GetUUID()) == 1 && game.Count(kTriggerExit, hero, zone.GetUUID()) == 1 && game.Count(kEnter, crate, hero.GetUUID()) == 1,
                  "it pushes a 1 kg crate ({:.1f}, itself {:.1f}), went through a trigger once ({}, {}), one contact ({})", pushed, game.At(hero).x,
                  game.Count(kTriggerEnter, zone, hero.GetUUID()), game.Count(kTriggerExit, hero, zone.GetUUID()), game.Count(kEnter, crate, hero.GetUUID()));
            walker.Walk = -3.0f * m;
            game.Seconds(4.0);
            CHECK(std::abs(game.At(rock).x + 60.0) < 0.5 && game.At(hero).x > -46.5, "a rock of a ton stays ({:.2f}) and stops it ({:.2f})", game.At(rock).x, game.At(hero).x);
            Entity other = game.Hero({ 0.0, 12.1 }, 6.0f, 24.0f);
            game.Ticks(2);
            walker.Walk = 3.0f * m;
            game.Seconds(2.0);
            const double stopped = game.At(hero).x;
            other.GetComponent<CharacterBody2DComponent>().Layer = 2;
            hero.GetComponent<CharacterBody2DComponent>().Mask = 1;
            game.Seconds(1.0);
            CHECK(std::abs(stopped + 12.0 + skin) < 0.05 && game.At(hero).x > 20.0, "another character stops it ({:.2f}), in a layer outside of its mask not ({:.2f})", stopped, game.At(hero).x);
        }
        {
            Game game;
            // A room of walls, a character pressed diagonally into its corner, sliding along a wall, and a wedge.
            game.Box("Right", { 108.0, 0.0 }, { 8.0f, 108.0f });
            game.Box("Top", { 0.0, 108.0 }, { 108.0f, 8.0f });
            Entity hero = game.Make("TopDown", { 0.0, 0.0 });
            hero.AddComponent<CircleCollider2DComponent>().Radius = 8.0f;
            auto& body = hero.AddComponent<CharacterBody2DComponent>();
            body.Mode = CharacterBody2DComponent::Motion::Floating;
            glm::vec2 wish(80.0f, 40.0f);
            game.Fixed = [&](float dt)
            {
                hero.GetComponent<CharacterBody2DComponent>().Velocity = wish;
                game.Physics().MoveAndSlide(hero, dt);
            };
            game.Start();
            game.Seconds(2.0);
            const glm::dvec2 slid = game.At(hero);
            CHECK(std::abs(slid.x - 92.0 + skin) < 0.01 && std::abs(slid.y - 80.0) < 0.1, "top-down: along a wall with what is left of its speed ({:.2f}, {:.2f})", slid.x, slid.y);
            wish = { 80.0f, 80.0f };
            game.Seconds(2.0);
            const glm::dvec2 corner = game.At(hero);
            double shake = 0.0;
            for (int i = 0; i < 60; ++i)
            {
                game.Ticks(1);
                shake = std::max(shake, glm::length(game.At(hero) - corner));
            }
            CHECK(shake < 1e-3 && std::abs(corner.x - corner.y) < 0.01, "pressed into a corner for 1 s it moves {:.6f}", shake);
            // Started inside a wall it comes out.
            wish = glm::vec2(0.0f);
            game.Physics().Teleport(hero, { 97.0, 0.0 }, 0.0);
            game.Ticks(3);
            CHECK(std::abs(game.At(hero).x - 92.0 + skin) < 0.05, "put into a wall it comes out in 3 ticks ({:.2f})", game.At(hero).x);
        }
    }

    void Joints()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        Game game;
        auto body = [&](const char* name, const glm::dvec2& position, const glm::vec2& half)
        {
            Entity entity = game.Box(name, position, half);
            Game::Body(entity, BodyType::Dynamic).AllowSleeping = false;
            return entity;
        };
        using Kind = Joint2DComponent::Kind;
        // A pendulum on the world, its pin at its upper end.
        Entity pendulum = body("Pendulum", { 32.0, 0.0 }, { 32.0f, 4.0f });
        auto& pin = pendulum.AddComponent<Joint2DComponent>();
        pin.Type = Kind::Pin;
        pin.Anchor = { -32.0f, 0.0f };
        // A door with limits and a motor.
        Entity post = game.Box("Post", { 200.0, 0.0 }, { 4.0f, 4.0f });
        Entity door = body("Door", { 232.0, 0.0 }, { 28.0f, 4.0f });
        door.GetComponent<RigidBody2DComponent>().GravityScale = 0.0f;
        auto& hinge = door.AddComponent<Joint2DComponent>();
        hinge.ConnectedBody = post.GetUUID();
        hinge.Anchor = { -32.0f, 0.0f };
        hinge.EnableLimit = true;
        hinge.Limit = { -30.0f, 60.0f };
        hinge.EnableMotor = true;
        hinge.MotorSpeed = 90.0f;
        hinge.MaxMotorForce = 100.0f;
        // A rope of 40, a rod, a spring.
        Entity rope = body("Rope", { 400.0, -10.0 }, { 4.0f, 4.0f });
        auto& line = rope.AddComponent<Joint2DComponent>();
        line.Type = Kind::Distance;
        line.ConnectedAnchor = { 400.0f, 0.0f };
        line.EnableLimit = true;
        line.Limit = { 0.0f, 40.0f };
        Entity rod = body("Rod", { 500.0, -30.0 }, { 4.0f, 4.0f });
        auto& stick = rod.AddComponent<Joint2DComponent>();
        stick.Type = Kind::Distance;
        stick.ConnectedAnchor = { 500.0f, 0.0f };
        // A slider along a 45 degree axis with limits.
        Entity slider = body("Slider", { 600.0, 0.0 }, { 4.0f, 4.0f });
        auto& rail = slider.AddComponent<Joint2DComponent>();
        rail.Type = Kind::Slider;
        rail.Axis = { 1.0f, 1.0f };
        rail.EnableLimit = true;
        rail.Limit = { -50.0f, 10.0f };
        // Two bodies welded, one of them held up.
        Entity shelf = game.Box("Shelf", { 700.0, 0.0 }, { 4.0f, 4.0f });
        Entity welded = body("Welded", { 716.0, 0.0 }, { 8.0f, 4.0f });
        auto& weld = welded.AddComponent<Joint2DComponent>();
        weld.Type = Kind::Weld;
        weld.ConnectedBody = shelf.GetUUID();
        weld.Anchor = { -8.0f, 0.0f };
        // A cart with two driven, sprung wheels.
        game.Box("Road", { 1000.0, -8.0 }, { 200.0f, 8.0f });
        Entity cart = body("Cart", { 850.0, 24.0 }, { 24.0f, 6.0f });
        std::vector<Entity> wheels;
        for (const double side : { -16.0, 16.0 })
        {
            Entity wheel = game.Ball("Wheel", { 850.0 + side, 10.0 }, 8.0f);
            wheel.GetComponent<CircleCollider2DComponent>().Friction = 1.0f;
            auto& axle = wheel.AddComponent<Joint2DComponent>();
            axle.Type = Kind::Wheel;
            axle.ConnectedBody = cart.GetUUID();
            axle.Axis = { 0.0f, 1.0f };
            axle.EnableSpring = true;
            axle.EnableMotor = true;
            axle.MotorSpeed = -360.0f;
            axle.MaxMotorForce = 10.0f;
            wheels.push_back(wheel);
        }
        game.Start();
        double lowest = 0.0, stretch = 0.0, longest = 0.0;
        for (int tick = 0; tick < 180; ++tick)
        {
            game.Ticks(1);
            lowest = std::min(lowest, game.At(pendulum).y);
            stretch = std::max(stretch, std::abs(glm::length(game.At(pendulum)) - 32.0));
            longest = std::max(longest, glm::length(game.At(rope) - glm::dvec2(400.0, 0.0)));
        }
        CHECK(lowest < -31.5 && stretch < 0.2, "Pin: a pendulum swings through ({:.2f} of -32), its end stays on the pin (within {:.3f})", lowest, stretch);
        const double open = glm::degrees(game.Angle(door));
        CHECK(std::abs(open - 60.0) < 1.0 && glm::length(game.At(door) - glm::dvec2(200.0, 0.0)) > 31.8, "Pin with a motor and limits: the door opens to {:.2f} of 60 degrees", open);
        CHECK(std::abs(longest - 40.0) < 0.5 && std::abs(glm::length(game.At(rod) - glm::dvec2(500.0, 0.0)) - 30.0) < 0.1, "Distance: a rope of 40 falls to {:.2f}, a rod keeps 30 ({:.2f})", longest,
              glm::length(game.At(rod) - glm::dvec2(500.0, 0.0)));
        const glm::dvec2 slid = game.At(slider) - glm::dvec2(600.0, 0.0);
        CHECK(std::abs(slid.x - slid.y) < 0.1 && std::abs(glm::length(slid) - 50.0) < 0.3 && std::abs(game.Angle(slider)) < 0.01, "Slider: down its 45 degree axis to its limit ({:.2f}, {:.2f}), not turned", slid.x, slid.y);
        CHECK(glm::length(game.At(welded) - glm::dvec2(716.0, 0.0)) < 0.5 && std::abs(game.Angle(welded)) < 0.05, "Weld: a shelf's board hangs on it ({:.2f} off)", glm::length(game.At(welded) - glm::dvec2(716.0, 0.0)));
        const double drove = game.At(cart).x - 850.0;
        CHECK(drove > 60.0 && std::abs(game.At(wheels[0]).x - game.At(cart).x + 16.0) < 1.0 && game.At(cart).y > 15.0, "Wheel: a cart on two driven wheels drove {:.1f} units (6.3 m/s at most), sprung at {:.1f}", drove, game.At(cart).y);
        // Changed and let go while it runs.
        door.GetComponent<Joint2DComponent>().MotorSpeed = -90.0f;
        game.Seconds(2.0);
        CHECK(std::abs(glm::degrees(game.Angle(door)) + 30.0) < 1.0, "the motor's sign changed: it closes to {:.2f} (-30)", glm::degrees(game.Angle(door)));
        game.World.QueueDestroy(post);
        rod.RemoveComponent<Joint2DComponent>();
        game.Seconds(1.0);
        CHECK(game.At(rod).y < -100.0, "a removed joint lets go ({:.0f}); one whose other body is destroyed ends without harm", game.At(rod).y);
    }

    void Queries()
    {
        const float m = 16.0f;
        WorldUnits::SetPerMeter(m);
        Game game;
        Entity a = game.Box("A", { 50.0, 0.0 }, { 5.0f, 20.0f });
        Entity b = game.Box("B", { 100.0, 0.0 }, { 5.0f, 20.0f });
        Game::Body(b, BodyType::Static).Layer = 2;
        Entity trigger = game.Box("T", { 75.0, 0.0 }, { 5.0f, 20.0f });
        trigger.GetComponent<BoxCollider2DComponent>().IsSensor = true;
        Entity hero = game.Hero({ 200.0, 0.0 }, 6.0f, 24.0f);
        game.Start();
        auto& physics = game.Physics();
        const auto hits = physics.Cast({ 0.0f, 0.0f }, { 300.0f, 0.0f }, 0.0f, ~0u, false);
        CHECK(hits.size() == 3 && hits[0].Entity == a.GetUUID() && hits[1].Entity == b.GetUUID() && hits[2].Entity == hero.GetUUID() && std::abs(hits[0].Point.x - 45.0f) < 1e-3f &&
                  std::abs(hits[0].Fraction - 0.15f) < 1e-5f && hits[0].Normal == glm::vec2(-1.0f, 0.0f),
              "a ray finds what is on its way, nearest first: {} hits, the first at {:.3f}", hits.size(), hits.empty() ? 0.0f : hits[0].Point.x);
        const auto masked = physics.Cast({ 0.0f, 0.0f }, { 150.0f, 0.0f }, 0.0f, 2, false), all = physics.Cast({ 0.0f, 0.0f }, { 150.0f, 0.0f }, 0.0f, ~0u, true);
        CHECK(masked.size() == 1 && masked[0].Entity == b.GetUUID() && all.size() == 3 && all[1].Entity == trigger.GetUUID(), "by layer {} hit, with triggers {}", masked.size(), all.size());
        const auto inside = physics.Cast({ 50.0f, 0.0f }, { 150.0f, 0.0f }, 0.0f, ~0u, false), circle = physics.Cast({ 0.0f, 0.0f }, { 150.0f, 0.0f }, 5.0f, ~0u, false);
        CHECK(inside.size() == 1 && inside[0].Entity == b.GetUUID() && circle.size() == 2 && std::abs(circle[0].Fraction * 150.0f - 40.0f) < 0.1f, "from inside a box a ray does not see it; a circle of 5 stops at {:.2f} (40)",
              circle.empty() ? 0.0f : circle[0].Fraction * 150.0f);
        const auto point = physics.Overlap(Physics2DWorld::OverlapShape::Point, { 52.0f, 3.0f }, {}, 0.0f, ~0u, true), near2 = physics.Overlap(Physics2DWorld::OverlapShape::Circle, { 60.0f, 0.0f }, { 11.0f, 0.0f }, 0.0f, ~0u, true);
        CHECK(point.size() == 1 && point[0] == a.GetUUID() && near2.size() == 2 && near2[0] == a.GetUUID() && near2[1] == trigger.GetUUID(), "a point is in one, a circle of 11 touches two, nearest first");
        const auto flat = physics.Overlap(Physics2DWorld::OverlapShape::Box, { 87.5f, 0.0f }, { 7.0f, 1.0f }, 0.0f, ~0u, true), turned = physics.Overlap(Physics2DWorld::OverlapShape::Box, { 87.5f, 0.0f }, { 9.0f, 1.0f }, glm::half_pi<float>(), ~0u, true);
        const auto wide = physics.Overlap(Physics2DWorld::OverlapShape::Box, { 87.5f, 0.0f }, { 9.0f, 1.0f }, 0.0f, ~0u, true);
        CHECK(flat.empty() && turned.empty() && wide.size() == 2, "a box between two finds {} / {} turned / {} when wider", flat.size(), turned.size(), wide.size());
        // A body moved by its transform is where it is for a query of the same tick.
        size_t seen = 0;
        bool asked = false;
        Entity mover = game.Box("Mover", { 0.0, 200.0 }, { 5.0f, 5.0f });
        game.Ticks(1);
        game.Fixed = [&](float)
        {
            if (std::exchange(asked, true))
                return;
            physics.Teleport(mover, { 300.0, 200.0 }, 0.0);
            seen = physics.Overlap(Physics2DWorld::OverlapShape::Point, { 300.0f, 200.0f }, {}, 0.0f, ~0u, false).size();
        };
        game.Ticks(1);
        CHECK(seen == 1, "teleported, a query in the same tick finds it there");
        // Outlines without a running world.
        Scene plain;
        Entity box = plain.CreateEntity("Box");
        box.GetComponent<TransformComponent>().Translation = { 10.0, 0.0, 0.0 };
        box.GetComponent<TransformComponent>().Rotation.z = glm::half_pi<float>();
        box.AddComponent<BoxCollider2DComponent>().Size = { 4.0f, 2.0f };
        const auto outlines = Physics2DWorld::CollectOutlines(plain, box);
        double right = 0.0, top = 0.0;
        for (const auto& outline : outlines)
            for (const glm::dvec2& place : outline.Points)
                right = std::max(right, place.x), top = std::max(top, place.y);
        CHECK(outlines.size() == 1 && std::abs(right - 12.0) < 1e-4 && std::abs(top - 4.0) < 1e-4, "outlines for the editor: a turned box reaches ({:.2f}, {:.2f})", right, top);
    }

    void Many()
    {
        WorldUnits::SetPerMeter(16.0f);
        Game game;
        game.Box("Floor", { 0.0, -8.0 }, { 2000.0f, 8.0f });
        for (int i = 0; i < 1000; ++i)
        {
            Entity crate = game.Box("Crate", { (i % 50) * 18.0 - 450.0, 20.0 + (i / 50) * 18.0 }, { 8.0f, 8.0f });
            Game::Body(crate, BodyType::Dynamic);
        }
        for (int i = 0; i < 1000; ++i)
        {
            Entity coin = game.Make("Coin", { (i % 100) * 20.0 - 1000.0, 600.0 + (i / 100) * 20.0 });
            coin.AddComponent<CircleCollider2DComponent>().IsSensor = true;
        }
        game.Start();
        const auto start = std::chrono::steady_clock::now();
        game.Ticks(120);
        const double ms = MillisecondsSince(start) / 120.0;
        CHECK(ms < 8.0, "1000 falling crates and 1000 triggers: {:.2f} ms a frame", ms);
        while (game.Physics().GetBodyCount() > 1)
        {
            std::vector<Entity> all;
            for (entt::entity handle : game.World.GetRegistry().view<BoxCollider2DComponent>())
                all.emplace_back(handle, &game.World);
            for (entt::entity handle : game.World.GetRegistry().view<CircleCollider2DComponent>())
                all.emplace_back(handle, &game.World);
            for (Entity entity : all)
                if (entity.GetName() != "Floor")
                    game.World.QueueDestroy(entity);
            game.Ticks(1);
        }
        game.Ticks(2);
        CHECK(game.Physics().GetBodyCount() == 1, "all of them destroyed in one frame: one body left");
    }
}

static void TestPhysics2D()
{
    const float before = Nox::WorldUnits::PerMeter();
    const NoxTasks::JobSystem jobs; // (the scene's update systems run on it, as in the application)
    SECTION("2D physics: units, gravity, mass, sleep");
    Physics2DTest::Units();
    SECTION("2D physics: shapes");
    Physics2DTest::Shapes();
    SECTION("2D physics: layers, triggers, contacts");
    Physics2DTest::Layers();
    Physics2DTest::Triggers();
    Physics2DTest::Contacts();
    Physics2DTest::OneWay();
    SECTION("2D physics: ticks, drawing, bodies moved by hand");
    Physics2DTest::Drawing();
    Physics2DTest::Kinematic();
    SECTION("2D physics: characters");
    Physics2DTest::Character();
    SECTION("2D physics: joints, queries, many");
    Physics2DTest::Joints();
    Physics2DTest::Queries();
    Physics2DTest::Many();
    Nox::WorldUnits::SetPerMeter(before);
}
