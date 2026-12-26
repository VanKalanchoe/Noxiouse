// The 2D sprites' logic without a GPU: Sprite Frames files, animated sprites (timing, loops, events), Camera 2D and Parallax 2D
// maths, the 2D particles' simulation, and a scene that plays with a camera and a repeating layer. Included by ToolsTest.cpp.
#include "NoxCore/Sprite2D/CameraMotion2D.h"
#include "NoxCore/Sprite2D/ParticleSimulation2D.h"
#include "NoxCore/Sprite2D/SpriteAnimator.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"
#include <NoxTasks/NoxTasks.h>

namespace Sprite2DTest
{
    using namespace Nox;

    void Expect(bool ok, const std::string& what)
    {
        Check(ok, "{}", what);
    }

    SpriteFramesData MakeFrames()
    {
        SpriteFramesData data;
        data.Texture = 77;
        data.CellSize = { 16, 24 };
        data.Margin = { 2, 3 };
        data.Separation = { 1, 1 };
        const auto add = [&](const char* name, float fps, SpriteLoop loop, std::initializer_list<int> cells)
        {
            SpriteAnimation animation{ name, fps, loop, {} };
            for (int cell : cells)
            {
                SpriteFrame frame;
                frame.Cell = cell;
                animation.Frames.push_back(frame);
            }
            data.Animations.push_back(std::move(animation));
        };
        add("walk", 10.0f, SpriteLoop::Loop, { 0, 1, 2, 3 });
        add("hit", 10.0f, SpriteLoop::None, { 4, 5, 6 });
        add("idle", 10.0f, SpriteLoop::PingPong, { 0, 1, 2 });
        data.Animations[0].Frames[1].Event = "step";
        data.Animations[0].Frames[2].Duration = 2.0f;
        data.Animations[1].Frames[0].Event = "swing";
        data.Animations[1].Frames[2].Event = "hit";
        return data;
    }

    // Runs `seconds` in steps and counts the events of a name.
    int CountEvents(AnimatedSpriteComponent& sprite, const SpriteFramesData& data, float seconds, float step, const std::string& name)
    {
        int count = 0;
        const int steps = static_cast<int>(std::lround(seconds / step));
        for (int i = 0; i < steps; ++i)
        {
            AdvanceAnimatedSprite(sprite, data, step);
            count += static_cast<int>(std::count(sprite.FiredEvents.begin(), sprite.FiredEvents.end(), name));
        }
        return count;
    }

    void Files()
    {
        SpriteFramesData data = MakeFrames();
        SpriteFrame region;
        region.Cell = -1;
        region.Region = { 1.5f, 2.0f, 30.0f, 40.0f };
        region.Texture = 0xFFFFFFFFFFFFFFF1ull; // (a handle of the full 64 bits)
        data.Animations[2].Frames.push_back(region);
        const std::string text = SerializeSpriteFrames(data);
        SpriteFramesData back;
        std::string error;
        Expect(DeserializeSpriteFrames(text, back, &error), "sprite frames: what was written reads back");
        Expect(SerializeSpriteFrames(back) == text, "sprite frames: written again it is the same text");
        Expect(back.Animations.size() == 3 && back.Animations[0].Frames[1].Event == "step" && back.Animations[0].Frames[2].Duration == 2.0f &&
                  back.Animations[1].Loop == SpriteLoop::None && back.Animations[2].Loop == SpriteLoop::PingPong && back.Margin == glm::ivec2(2, 3) &&
                  back.Animations[2].Frames[3].Cell == -1 && back.Animations[2].Frames[3].Region == region.Region &&
                  back.Animations[2].Frames[3].Texture == region.Texture,
              "sprite frames: every value came back");

        SpriteFramesData kept = back;
        Expect(!DeserializeSpriteFrames("SpriteFrames: [1, 2", kept, &error) && !error.empty() && kept.Animations.size() == 3,
              "sprite frames: broken YAML is refused, the data stays");
        Expect(!DeserializeSpriteFrames("Scene: x", kept, &error), "sprite frames: another file is refused");
        Expect(!DeserializeSpriteFrames("SpriteFrames:\n  Version: 99", kept, &error) && error.find("99") != std::string::npos,
              "sprite frames: a newer version is refused and named");
        SpriteFramesData byHand;
        Expect(DeserializeSpriteFrames("SpriteFrames:\n  Texture: 5\n  Animations:\n    - Name: run\n      Frames: [3, 4, 5]", byHand, &error) &&
                  byHand.Animations[0].Frames.size() == 3 && byHand.Animations[0].Frames[2].Cell == 5, "sprite frames: a list of cells written by hand reads");

        // 100 pixels wide: (100 - 2 + 1) / 17 = 5 columns.
        SpriteFrame seventh;
        seventh.Cell = 7;
        Expect(data.GetFrameRegion(seventh, 100) == glm::vec4(2 + 2 * 17, 3 + 25, 16, 24), "sprite frames: a cell's rectangle with margin and separation");

        // Saving: a file that does not read is never written over.
        const std::filesystem::path folder = std::filesystem::temp_directory_path() / "NoxSpriteFramesTest";
        std::filesystem::create_directories(folder);
        const std::filesystem::path path = folder / "Broken.nspriteframes";
        { std::ofstream(path, std::ios::binary) << "SpriteFrames: [1, 2"; }
        const auto read = [&]() { std::ifstream in(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
        Expect(!SpriteFramesAsset::Save(path, data) && read() == "SpriteFrames: [1, 2", "sprite frames: saving over an unreadable file is refused, it stays");
        { std::ofstream(path, std::ios::binary) << SerializeSpriteFrames(byHand); }
        Expect(SpriteFramesAsset::Save(path, data) && read() == SerializeSpriteFrames(data), "sprite frames: saving over a good file");
        std::filesystem::remove(path);
        Expect(SpriteFramesAsset::Save(path, data) && read() == SerializeSpriteFrames(data) && std::distance(std::filesystem::directory_iterator(folder), {}) == 1,
              "sprite frames: saving a new file, nothing left beside it");
        std::filesystem::remove(path);
        std::filesystem::remove(folder);
    }

    void Animations()
    {
        const SpriteFramesData data = MakeFrames();
        {
            AnimatedSpriteComponent sprite;
            sprite.Animation = "walk";
            AdvanceAnimatedSprite(sprite, data, 0.05f);
            Expect(sprite.Playing && sprite.Frame == 0, "animated sprite: Play On Start plays, the first frame first");
            AdvanceAnimatedSprite(sprite, data, 0.09f);
            Expect(sprite.Frame == 0, "animated sprite: the first frame stays its whole tenth of a second");
            AdvanceAnimatedSprite(sprite, data, 0.02f);
            Expect(sprite.Frame == 1 && sprite.FiredEvents == std::vector<std::string>{ "step" }, "animated sprite: the second frame and its event");
            AdvanceAnimatedSprite(sprite, data, 0.02f);
            Expect(sprite.FiredEvents.empty(), "animated sprite: the event once");
            AdvanceAnimatedSprite(sprite, data, 0.08f); // 0.21
            AdvanceAnimatedSprite(sprite, data, 0.15f); // 0.36
            Expect(sprite.Frame == 2, "animated sprite: a frame of Duration 2 stays twice as long");
            AdvanceAnimatedSprite(sprite, data, 0.06f); // 0.42
            Expect(sprite.Frame == 3, "animated sprite: the frame after it");
        }
        for (float step : { 1.0f / 30.0f, 1.0f / 60.0f, 1.0f / 144.0f, 1.0f / 7.0f })
        {
            AnimatedSpriteComponent sprite;
            sprite.Animation = "walk"; // 5 frame times a round: 0.5 s
            const int steps = CountEvents(sprite, data, 10.05f, step, "step");
            Expect(steps == 20, "animated sprite: 20 step events in 20 rounds, step " + std::to_string(step) + ": " + std::to_string(steps));
        }
        {
            AnimatedSpriteComponent sprite;
            sprite.Animation = "hit";
            sprite.PlayOnStart = false;
            AdvanceAnimatedSprite(sprite, data, 0.5f);
            Expect(!sprite.Playing && sprite.Frame == 0 && sprite.FiredEvents.empty(), "animated sprite: without Play On Start it stands");
            sprite.Playing = true;
            sprite.AppliedAnimation.clear(); // Play("hit")
            std::vector<std::string> all;
            for (int i = 0; i < 60; ++i)
            {
                AdvanceAnimatedSprite(sprite, data, 1.0f / 60.0f);
                all.insert(all.end(), sprite.FiredEvents.begin(), sprite.FiredEvents.end());
            }
            Expect(all == std::vector<std::string>{ "swing", "hit", "finished:hit" }, "animated sprite: one that ends fires each event once, then finished");
            Expect(!sprite.Playing && sprite.Finished && sprite.Frame == 2, "animated sprite: it stays on its last frame");
            sprite.Playing = true;
            sprite.AppliedAnimation.clear();
            sprite.Frame = 0;
            AdvanceAnimatedSprite(sprite, data, 0.0f);
            AdvanceAnimatedSprite(sprite, data, 5.0f);
            Expect(sprite.FiredEvents == std::vector<std::string>{ "hit", "finished:hit" }, "animated sprite: a hitch skips no event");
        }
        {
            AnimatedSpriteComponent sprite;
            sprite.Animation = "idle";
            AdvanceAnimatedSprite(sprite, data, 0.0f);
            std::string order = "0";
            for (int i = 0; i < 9; ++i)
            {
                AdvanceAnimatedSprite(sprite, data, 0.1001f);
                order += std::to_string(sprite.Frame);
            }
            Expect(order == "0121012101", "animated sprite: ping-pong shows its ends once (" + order + ")");
        }
        {
            AnimatedSpriteComponent sprite;
            sprite.Animation = "hit";
            sprite.SpeedScale = -2.0f;
            AdvanceAnimatedSprite(sprite, data, 0.0f);
            Expect(sprite.Frame == 2, "animated sprite: backwards starts at the last frame");
            AdvanceAnimatedSprite(sprite, data, 0.06f);
            Expect(sprite.Frame == 1, "animated sprite: backwards at twice the speed");
            AdvanceAnimatedSprite(sprite, data, 0.06f);
            AdvanceAnimatedSprite(sprite, data, 0.06f);
            Expect(sprite.Frame == 0 && sprite.Finished, "animated sprite: backwards ends at the first");
        }
        {
            AnimatedSpriteComponent sprite;
            sprite.Animation = "none";
            Expect(AdvanceAnimatedSprite(sprite, data, 0.1f) == nullptr, "animated sprite: a name that is not there shows nothing");
            sprite.Animation = "walk";
            AdvanceAnimatedSprite(sprite, data, 0.0f);
            AdvanceAnimatedSprite(sprite, data, 0.25f);
            sprite.Animation = "idle"; // set in the Inspector or by a timeline
            Expect(AdvanceAnimatedSprite(sprite, data, 0.0f)->Name == "idle" && sprite.Frame == 0, "animated sprite: another name begins that one");
            SpriteFramesData still = data;
            for (SpriteFrame& frame : still.Animations[0].Frames)
                frame.Duration = 0.0f;
            sprite.Animation = "walk";
            AdvanceAnimatedSprite(sprite, still, 0.0f);
            AdvanceAnimatedSprite(sprite, still, 1.0f);
            Expect(sprite.Frame == 0, "animated sprite: frames without a duration do not hang it");
        }
    }

    void Cameras()
    {
        using namespace Camera2DMath;
        const glm::dvec2 half(160.0, 90.0);
        Expect(KeepInside({ 0.0, 0.0 }, half, { 0.0, 0.0 }, { 1000.0, 500.0 }) == glm::dvec2(160.0, 90.0), "camera 2D: the view stops at the lower left limit");
        Expect(KeepInside({ 990.0, 499.0 }, half, { 0.0, 0.0 }, { 1000.0, 500.0 }) == glm::dvec2(840.0, 410.0), "camera 2D: and at the upper right one");
        Expect(KeepInside({ 77.0, 99.0 }, half, { 0.0, 0.0 }, { 200.0, 180.0 }) == glm::dvec2(100.0, 90.0),
              "camera 2D: an area smaller than the view is centred, one exactly as large holds it");
        Expect(DragGoal({ 0.0, 0.0 }, { 30.0, -50.0 }, { 40.0, 20.0 }) == glm::dvec2(0.0, -30.0), "camera 2D: the drag margin");

        // The same way at 30 and 144 frames a second, behind a target that runs (speed 5, 200 units a second) and after a jump.
        const auto run = [](int rate)
        {
            glm::dvec2 position(0.0), last(0.0);
            for (int i = 1; i <= rate * 2; ++i)
            {
                const glm::dvec2 goal(200.0 * i / rate, 0.0);
                position = Smooth(position, last, goal, 5.0, 1.0 / rate);
                last = goal;
            }
            for (int i = 0; i < rate / 2; ++i)
                position = Smooth(position, last, last, 5.0, 1.0 / rate);
            return position.x;
        };
        const double slow = run(30), fast = run(144);
        Expect(std::abs(slow - fast) < 1e-6, "camera 2D: smoothing at 30 and 144 Hz ends at the same place (" + std::to_string(slow) + ", " + std::to_string(fast) + ")");
        Expect(Smooth({ 0, 0 }, { 0, 0 }, { 0, 0 }, 5.0, 0.0) == glm::dvec2(0.0) && Smooth({ 1, 0 }, { 0, 0 }, { 0, 0 }, 5.0, 0.0).x == 1.0, "camera 2D: no time, no move");

        float peak = 0.0f, change = 0.0f;
        for (int i = 0; i < 4000; ++i)
        {
            const float at = static_cast<float>(i) * 0.05f;
            peak = std::max(peak, std::abs(ShakeNoise(at, 1)));
            change = std::max(change, std::abs(ShakeNoise(at + 0.05f, 1) - ShakeNoise(at, 1)));
        }
        Expect(peak > 0.8f && peak <= 1.0f && change < 0.16f && ShakeNoise(3.4f, 1) != ShakeNoise(3.4f, 2), "camera 2D: the shake is smooth, within its amplitude, other on x and y");
        const glm::dvec2 snapped = SnapToTexels({ 10.3, 5.8 }, { 160.5, 90.0 }, 2.0);
        const glm::dvec2 corner = (snapped - glm::dvec2(160.5, 90.0)) * 2.0;
        Expect(corner == glm::round(corner) && std::abs(snapped.x - 10.3) <= 0.25 && std::abs(snapped.y - 5.8) <= 0.25, "camera 2D: pixel snap puts the view's corner on a texel");

        // Parallax: the picture a repeating layer makes moves evenly -- its place modulo the repeat never jumps -- and it stays by the camera.
        const glm::dvec2 repeat(384.0, 0.0);
        glm::dvec2 before = ParallaxPosition({ 10.0, 4.0 }, { 0.0, 0.0 }, { 0.5, 1.0 }, { 0.0, 0.0 }, repeat);
        bool even = true, near = true;
        for (int i = 1; i < 20000; ++i)
        {
            const glm::dvec2 camera(i * 1.7, 0.0);
            const glm::dvec2 now = ParallaxPosition({ 10.0, 4.0 }, camera, { 0.5, 1.0 }, { i * -0.3, 0.0 }, repeat);
            const double step = now.x - before.x - (1.7 * 0.5 - 0.3);
            even = even && std::abs(step - std::round(step / 384.0) * 384.0) < 1e-6 && now.y == 4.0;
            near = near && std::abs(now.x - camera.x) <= 192.0 + 1e-9;
            before = now;
        }
        Expect(even, "parallax 2D: a repeating layer never jumps by anything but whole repeats");
        Expect(near, "parallax 2D: it stays within half a repeat of the camera");
        Expect(ParallaxPosition({ -100.0, 50.0 }, { 5000.0, 12.0 }, { 0.0, 0.0 }, {}, {}) == glm::dvec2(4900.0, 62.0), "parallax 2D: scroll scale 0 stays on the screen");
        Expect(ParallaxPosition({ -100.0, 50.0 }, { 5000.0, 12.0 }, { 1.0, 1.0 }, {}, {}) == glm::dvec2(-100.0, 50.0), "parallax 2D: scroll scale 1 stays in the world");
        // The copies cover the view for every place of the layer, of a picture one repeat wide wherever its pivot is.
        bool covered = true;
        for (double halfView : { 10.0, 192.0, 500.0 })
        {
            const int copies = RepeatCopies(halfView, 384.0);
            covered = covered && 192.0 + 384.0 - copies * 384.0 <= -halfView + 384.0 && -192.0 - 384.0 + copies * 384.0 >= halfView - 384.0;
        }
        Expect(covered && RepeatCopies(100.0, 0.0) == 0, "parallax 2D: enough copies for the view");
    }

    void Particles()
    {
        const auto make = []()
        {
            Particles2DComponent p;
            p.Amount = 20;
            p.Lifetime = 1.0f;
            p.InitialSpeed = { 50.0f, 100.0f };
            p.Gravity = { 0.0f, -200.0f };
            p.Damping = 0.8f;
            p.Seed = 42;
            return p;
        };
        const auto run = [](Particles2DComponent p, int rate, float seconds)
        {
            for (int i = 0; i < static_cast<int>(std::lround(seconds * rate)); ++i)
                AdvanceParticles2D(p, {}, 1.0f / rate, 1);
            return p;
        };
        {
            const Particles2DComponent slow = run(make(), 30, 2.51f), fast = run(make(), 240, 2.5f);
            Expect(std::abs(static_cast<int>(slow.Particles.size()) - 20) <= 1 && std::abs(static_cast<int>(fast.Particles.size()) - 20) <= 1, "particles 2D: Amount are alive");
        }
        {
            // One particle's way: the same whatever the frame rate.
            Particles2DComponent p = make();
            p.OneShot = true;
            p.Explosiveness = 1.0f;
            const Particles2DComponent a = run(p, 10, 0.5f), b = run(p, 200, 0.5f);
            bool same = a.Particles.size() == 20 && b.Particles.size() == 20;
            for (size_t i = 0; same && i < 20; ++i)
                same = glm::length(a.Particles[i].Position - b.Particles[i].Position) < 0.05 && a.Particles[i].Size == b.Particles[i].Size;
            Expect(same, "particles 2D: a seed gives the same particles on the same way at 10 and 200 Hz");
            const Particles2DComponent after = run(p, 60, 1.5f);
            Expect(after.Particles.empty() && after.Finished && after.Emitting, "particles 2D: One Shot ends, its Emitting setting stays");
            Particles2DComponent again = after;
            again.WasEmitting = false; // (Restart from a script)
            AdvanceParticles2D(again, {}, 0.01f, 1);
            Expect(again.Particles.size() == 20 && !again.Finished, "particles 2D: and starts again");
        }
        {
            Particles2DComponent p = make();
            p.Explosiveness = 0.0f;
            p.Preprocess = 1.0f;
            AdvanceParticles2D(p, {}, 0.001f, 1);
            Expect(p.Particles.size() >= 18, "particles 2D: Preprocess fills it before the first frame (" + std::to_string(p.Particles.size()) + ")");
        }
        {
            Particles2DComponent p = make();
            p.Emitting = false;
            p.Burst = 7;
            AdvanceParticles2D(p, {}, 0.01f, 1);
            Expect(p.Particles.size() == 7, "particles 2D: Emit(7) while not emitting");
            AdvanceParticles2D(p, {}, 2.0f, 1);
            Expect(p.Particles.empty(), "particles 2D: they are gone after their lifetime");
        }
        {
            // World space: born along the emitter's way, in its direction and scale; Local Space: in its own.
            Particles2DComponent p = make();
            p.InitialSpeed = { 10.0f, 10.0f };
            p.SpreadDegrees = 0.0f;
            p.DirectionDegrees = 0.0f;
            p.Gravity = {};
            p.Damping = 0.0f;
            p.StartSize = { 4.0f, 4.0f };
            p.Amount = 100;
            Particles2DComponent local = p;
            local.LocalSpace = true;
            Emitter2D emitter;
            emitter.Basis = glm::mat2(glm::vec2(0.0f, 2.0f), glm::vec2(-2.0f, 0.0f)); // a quarter turn, twice as large
            AdvanceParticles2D(p, emitter, 0.0f, 1);
            AdvanceParticles2D(local, emitter, 0.0f, 1);
            emitter.Origin = { 100.0, 0.0 };
            AdvanceParticles2D(p, emitter, 0.1f, 1);
            AdvanceParticles2D(local, emitter, 0.1f, 1);
            double low = 1e9, high = -1e9;
            for (const auto& particle : p.Particles)
            {
                low = std::min(low, particle.Position.x);
                high = std::max(high, particle.Position.x);
            }
            Expect(low < 5.0 && high > 90.0, "particles 2D: a fast emitter leaves an even trail, not clumps");
            Expect(glm::length(p.Particles[0].Velocity - glm::vec2(0.0f, 20.0f)) < 1e-3f && std::abs(p.Particles[0].Size - 8.0f) < 1e-3f, "particles 2D: the emitter's rotation and scale");
            Expect(std::abs(local.Particles[0].Position.x - 1.0) < 1e-3 && local.Particles[0].Size == 4.0f, "particles 2D: Local Space stays in the emitter's");
        }
        {
            Particles2DComponent p = make();
            p.EmissionShape = Particles2DComponent::Shape::Ring;
            p.EmissionExtents = { 30.0f, 0.0f };
            p.InitialSpeed = {};
            p.Gravity = {};
            Particles2DComponent circle = p;
            circle.EmissionShape = Particles2DComponent::Shape::Circle;
            circle.Amount = 2000;
            AdvanceParticles2D(p, {}, 0.5f, 1);
            AdvanceParticles2D(circle, {}, 0.5f, 1);
            bool ring = !p.Particles.empty();
            for (const auto& particle : p.Particles)
                ring = ring && std::abs(glm::length(particle.Position) - 30.0) < 1e-3;
            int inner = 0;
            for (const auto& particle : circle.Particles)
                inner += glm::length(particle.Position) < 15.0 ? 1 : 0;
            Expect(ring, "particles 2D: born on the ring");
            Expect(std::abs(inner / static_cast<double>(circle.Particles.size()) - 0.25) < 0.05, "particles 2D: evenly spread over the circle");
        }
    }

    // The same through a scene that plays: its clock, a camera that follows and is limited, a layer that repeats.
    void Playing()
    {
        const NoxTasks::JobSystem jobs; // (the scene's update systems run on it, as in the application)
        Scene scene;
        Entity target = scene.CreateEntity("Target");
        Entity eye = scene.CreateEntity("Camera");
        eye.GetComponent<TransformComponent>().Translation = { 0.0, 0.0, 100.0 };
        auto& camera = eye.AddComponent<CameraComponent>();
        camera.Primary = true;
        camera.Camera.SetOrthographic(100.0f, -1000.0f, 1000.0f);
        auto& follow = eye.AddComponent<Camera2DComponent>();
        follow.Target = target.GetUUID();
        follow.Smoothing = false;
        follow.LimitEnabled = true;
        follow.LimitMin = { -200.0f, -50.0f };
        follow.LimitMax = { 1000.0f, 50.0f };
        Entity layer = scene.CreateEntity("Layer");
        auto& parallax = layer.AddComponent<Parallax2DComponent>();
        parallax.ScrollScale = { 0.5f, 1.0f };
        parallax.RepeatSize = { 64.0f, 0.0f };
        scene.OnViewportResize(200, 100);
        scene.OnRuntimeStart();
        const auto shown = [](Entity entity) { return glm::dvec2(entity.GetComponent<WorldTransformComponent>().WorldMatrix[3]); };

        scene.OnUpdateRuntime(Timestep(6.0f)); // (the loading before Play's first frame)
        Expect(scene.GetClock().Elapsed < 0.02 && scene.GetClock().UnscaledElapsed < 0.02, "playing: the loading before the first frame is not the game's time");
        scene.OnUpdateRuntime(Timestep(2.0f));
        Expect(std::abs(scene.GetClock().DeltaTime - 0.1f) < 1e-5f && scene.GetClock().UnscaledDeltaTime == 2.0f, "playing: a hitch moves the world a tenth of a second at most, the unscaled clock says all of it");

        bool follows = true, steady = true;
        double lastX = 0.0, lastLayer = 0.0;
        for (int frame = 0; frame < 600; ++frame)
        {
            const double x = frame * 1.5;
            target.GetComponent<TransformComponent>().Translation = { x, 0.0, 0.0 };
            target.MarkTransformDirty();
            scene.OnUpdateRuntime(Timestep(1.0f / 60.0f));
            const glm::dvec2 view = shown(eye), picture = shown(layer);
            follows = follows && std::abs(view.x - std::min(x, 900.0)) < 1e-3 && std::abs(view.y) < 1e-3;
            // On the screen the layer moves by half of the camera's way, or by that and whole repeats: which looks the same.
            const double moved = (picture.x - view.x) - lastLayer + 0.5 * (view.x - lastX);
            steady = steady && (frame == 0 || std::abs(std::remainder(moved, 64.0)) < 1e-3) && std::abs(picture.x - view.x) <= 64.0 + 1e-3;
            lastX = view.x;
            lastLayer = picture.x - view.x;
        }
        Expect(follows, "playing: the camera is on its target to the limit, never a frame behind");
        Expect(steady && lastX > 890.0, "playing: a repeating layer never jumps and stays near the view");
        target.GetComponent<TransformComponent>().Translation = { -5000.0, 0.0, 0.0 };
        target.MarkTransformDirty();
        scene.OnUpdateRuntime(Timestep(1.0f / 60.0f));
        Expect(std::abs(shown(eye).x + 100.0) < 1e-3, "playing: the left limit holds the view's edge");
        scene.DestroyEntity(target);
        scene.OnUpdateRuntime(Timestep(1.0f / 60.0f));
        Expect(std::abs(shown(eye).x + 100.0) < 1e-3, "playing: its target destroyed, the camera stays");
        Expect(std::abs(eye.GetComponent<CameraComponent>().Camera.GetOrthographicSize() - 100.0f) < 1e-4f, "playing: the camera's size is as it was");
        scene.OnRuntimeStop();
    }
}

static void TestSprites2D()
{
    Sprite2DTest::Files();
    Sprite2DTest::Animations();
    Sprite2DTest::Cameras();
    Sprite2DTest::Particles();
    Sprite2DTest::Playing();
}
