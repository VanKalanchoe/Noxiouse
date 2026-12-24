// FrameDigest: what a recording of frames says about the slow ones (the MCP tool "profile", stats.Profile).
#include <random>
#include "NoxCore/Profiling/FrameDigest.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Core/FramePacer.h"
#include "NoxCore/Renderer/ShadowMapScroll.h"
#include "NoxCore/Renderer/LightGrid.h"
#include "NoxCore/Renderer/ShadowAtlasTiles.h"
#include "NoxCore/Renderer/SkinBounds.h"
#include "NoxCore/Core/WorldUnits.h"
#include <glm/gtc/matrix_transform.hpp>

static void TestFrameDigest()
{
    SECTION("frame digest: which frames stutter and why");
    using namespace Nox;
    constexpr int64_t Ms = 1'000'000;
    ProfileCapture capture;
    capture.Scopes = { { "GPU Frame" }, { "Lighting" }, { "Shadow" }, { "Update" }, { "Wait", {}, {}, 0, true }, { "Outer" } };
    capture.ThreadNames = { "Main Thread" };
    int64_t now = 1000 * Ms;
    for (uint64_t number = 0; number < 40; ++number)
    {
        const bool shadow = number % 8 == 3;     // every 8th frame draws a 7 ms shadow map
        const bool hitch = number == 20;         // one frame builds something for 30 ms, inside "Outer"
        const int64_t gpu = (4 + (shadow ? 7 : 0)) * Ms, length = std::max<int64_t>(gpu + 1 * Ms, hitch ? 32 * Ms : 0);
        TimelineFrame frame;
        frame.Number = number;
        frame.StartNs = now;
        frame.EndNs = now + length;
        frame.GpuMs = static_cast<double>(gpu) / Ms;
        frame.CpuMs = hitch ? 31.0 : 1.0;
        frame.Gpu.push_back({ 0, 0, 0, now, now + gpu });
        frame.Gpu.push_back({ 1, 1, 0, now, now + 4 * Ms });
        if (shadow)
            frame.Gpu.push_back({ 2, 1, 0, now + 4 * Ms, now + gpu });
        const int64_t work = hitch ? 30 * Ms : Ms / 2;
        frame.Cpu.push_back({ 3, 1, 0, now + Ms / 10, now + Ms / 10 + work }); // (completion order: the inner one first)
        frame.Cpu.push_back({ 5, 0, 0, now, now + Ms / 5 + work });
        frame.Cpu.push_back({ 4, 0, 0, now + Ms / 5 + work, now + length });
        now += length;
        capture.Frames.push_back(frame);
    }
    const FrameDigest digest = DigestFrames(capture);
    CHECK(digest.Frames == 40 && std::abs(digest.MedianMs - 5.0) < 1e-6 && std::abs(digest.MaxMs - 32.0) < 1e-6, "40 frames, median {} ms, longest {} ms", digest.MedianMs, digest.MaxMs);
    CHECK(digest.Stutters == 6, "the shadow's 5 frames and the hitch are the stutters: {}", digest.Stutters);
    CHECK(!digest.Slowest.empty() && digest.Slowest[0].Number == 20 && !digest.Slowest[0].Extras.empty() && digest.Slowest[0].Extras[0].Name == "Update" &&
              !digest.Slowest[0].Extras[0].Gpu && std::abs(digest.Slowest[0].Extras[0].Ms - 30.0) < 0.01,
          "the hitch's cause is the scope that worked, not the one around it");
    CHECK(digest.Slowest.size() > 1 && digest.Slowest[1].Extras[0].Name == "Shadow" && digest.Slowest[1].Extras[0].Gpu && digest.Slowest[1].Extras[0].UsualMs == 0.0,
          "the next ones ran the shadow pass, which an ordinary frame does not");
    const auto shadow = std::find_if(digest.Scopes.begin(), digest.Scopes.end(), [](const FrameDigest::Scope& scope) { return scope.Name == "Shadow"; });
    CHECK(shadow != digest.Scopes.end() && shadow->Frames == 5 && std::abs(shadow->AverageMs - 7.0) < 1e-3, "a pass is averaged over the frames it ran in");
    CHECK(std::none_of(digest.Scopes.begin(), digest.Scopes.end(), [](const FrameDigest::Scope& scope) { return scope.Name == "Wait"; }), "waiting is not listed as work");
    CHECK(DigestFrames({}).Frames == 0 && FormatFrameDigest(digest).find("Shadow") != std::string::npos, "an empty recording and the text");
}

static void TestFramePacer()
{
    SECTION("frame pacer: frames one refresh apart, whatever the swapchain does");
    using namespace Nox;
    // A display that gives images back in pairs (as the user's does): a frame may start its work, but blocks once three are queued.
    const double refresh = 1.0 / 180.0, work = 0.001;
    auto run = [&](bool paced, double frameWork, double& longest, double& shortest, double& average)
    {
        FramePacer pacer;
        double now = 0.0, last = 0.0;
        longest = 0.0, shortest = 1.0;
        int presented = 0;
        double from = 0.0;
        for (int frame = 0; frame < 2000; ++frame)
        {
            // Images on screen or waiting: presented minus those the display has let go, two at every second refresh.
            auto shown = [&](double t) { return 2 * static_cast<int>(std::floor(t / (2.0 * refresh))); };
            const double asked = now;
            presented = std::max(presented, shown(now)); // (an empty queue)
            while (presented - shown(now) >= 3)
                now = (std::floor(now / (2.0 * refresh) + 1e-9) + 1.0) * 2.0 * refresh + 1e-9;
            const double wait = now - asked;
            now += frameWork;
            ++presented;
            if (paced)
                now = pacer.NextStart(now, refresh, wait);
            if (frame > 600)
            {
                longest = std::max(longest, now - last);
                shortest = std::min(shortest, now - last);
            }
            if (frame == 600)
                from = now;
            last = now;
        }
        average = (now - from) / 1399.0;
    };
    double longest, shortest, average;
    run(false, work, longest, shortest, average);
    CHECK(longest > 1.5 * refresh && shortest < 0.5 * refresh, "without it: {:.1f} to {:.1f} ms apart", shortest * 1e3, longest * 1e3);
    run(true, work, longest, shortest, average);
    CHECK(longest < 1.3 * refresh && shortest > 0.95 * refresh && average < 1.03 * refresh, "paced: {:.2f} to {:.2f} ms apart, {:.2f} on average", shortest * 1e3, longest * 1e3, average * 1e3);
    FramePacer pacer;
    double now = 0.0;
    for (int frame = 0; frame < 10; ++frame)
        now = pacer.NextStart(now + 0.012, refresh, 0.0);
    CHECK(std::abs(now - 0.12) < 1e-9, "frames slower than the display are not held back");
    CHECK(pacer.NextStart(5.0, 0.0, 0.0) == 5.0, "without VSync nothing waits");
}

static void TestShadowMapScroll()
{
    SECTION("shadow map scroll: what a moved cascade draws again");
    using namespace Nox;
    constexpr int32_t Size = 64;
    std::mt19937 random(7);
    std::uniform_int_distribution<int32_t> move(-80, 80), at(-20, 80), extent(0, 12);
    bool covered = true, few = true;
    for (int round = 0; round < 400; ++round)
    {
        const int32_t x = move(random), y = move(random);
        std::vector<TexelRect> rects = UncoveredStrips(x, y, Size), changed;
        for (int i = 0; i < round % 9; ++i)
        {
            const int32_t left = at(random), top = at(random);
            changed.push_back({ left, top, left + extent(random), top + extent(random) });
        }
        rects.insert(rects.end(), changed.begin(), changed.end());
        const std::vector<TexelRect> joined = JoinRects(rects, 4, Size);
        few = few && joined.size() <= 4;
        const auto in = [](const std::vector<TexelRect>& list, int32_t px, int32_t py)
        { return std::ranges::any_of(list, [&](const TexelRect& r) { return px >= r.X0 && px < r.X1 && py >= r.Y0 && py < r.Y1; }); };
        for (int32_t py = 0; py < Size; ++py)
            for (int32_t px = 0; px < Size; ++px)
            {
                const bool hadIt = px + x >= 0 && px + x < Size && py + y >= 0 && py + y < Size;
                covered = covered && ((hadIt && !in(changed, px, py)) || in(joined, px, py));
            }
    }
    CHECK(covered, "every texel the old map did not show, or that changed, is drawn again (400 moves)");
    CHECK(few, "at most four rectangles");
    CHECK(UncoveredStrips(3, 0, Size) == std::vector<TexelRect>({ { 61, 0, 64, 64 } }) && UncoveredStrips(0, 0, Size).empty(), "a move of three texels: one strip of three");
}

// The light grid must never leave out a light that gives a point anything, and should leave out most of the others.
static void TestLightGrid()
{
    SECTION("light grid: the lights of a point");
    using namespace Nox;
    std::mt19937 random(11);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const auto between = [&](float a, float b) { return a + (b - a) * unit(random); };
    const auto direction = [&]() { return glm::normalize(glm::vec3(between(-1, 1), between(-1, 1), between(-1, 1)) + glm::vec3(1e-4f)); };
    const float meter = WorldUnits::PerMeter();
    size_t missed = 0, outside = 0, points = 0, listed = 0, reaching = 0, all = 0;
    for (int round = 0; round < 40; ++round)
    {
        std::vector<shaderio::LightData> lights(1 + round * 5 % 120);
        for (shaderio::LightData& light : lights)
        {
            light = {};
            const int type = static_cast<int>(unit(random) * 4.99f);
            light.position = glm::vec4(between(-30, 30) * meter, between(-4, 8) * meter, between(-30, 30) * meter, static_cast<float>(type));
            light.direction = glm::vec4(direction(), unit(random) < 0.05f ? 0.0f : between(0.5f, 12.0f) * meter);
            if (type == 2)
            {
                const float outer = glm::radians(between(5, 85)), inner = outer * between(0.2f, 0.95f);
                const float scale = 1.0f / (std::cos(inner) - std::cos(outer));
                light.spotParams = glm::vec4(scale, -std::cos(outer) * scale, 0.02f * meter, 0.0f);
            }
            else if (type >= 3)
                light.spotParams = glm::vec4(direction() * between(0.1f, 1.0f) * meter, between(0.1f, 1.0f) * meter);
        }
        const glm::vec3 eye(between(-20, 20) * meter, between(0, 4) * meter, between(-20, 20) * meter);
        const glm::mat4 view = (round % 2 ? glm::scale(glm::mat4(1.0f), glm::vec3(1, 1, -1)) : glm::mat4(1.0f)) * glm::lookAt(eye, eye + direction(), glm::vec3(0, 1, 0));
        const float forward = round % 2 ? 1.0f : -1.0f, tangent = std::tan(glm::radians(between(20, 55)));
        glm::mat4 projection(0.0f);
        projection[0][0] = 1.0f / (tangent * 16.0f / 9.0f);
        projection[1][1] = (round % 3 ? 1.0f : -1.0f) / tangent;
        projection[2][3] = forward;
        projection[3][2] = 0.05f * meter;
        LightGrid grid;
        const std::vector<uint32_t>& data = grid.Build(lights, view, projection);
        const glm::mat4 inverseView = glm::inverse(view);
        std::vector<uint32_t> found;
        for (int i = 0; i < 400; ++i)
        {
            const float depth = std::exp2(between(-5.0f, 6.0f)) * meter;
            const glm::vec3 seen(between(-1, 1) / projection[0][0] * depth, between(-1, 1) / projection[1][1] * depth, forward * depth);
            const glm::vec3 point(inverseView * glm::vec4(seen, 1.0f));
            ++points;
            if (!LightGrid::Lookup(data, point, found))
            {
                ++outside;
                continue;
            }
            listed += found.size();
            all += lights.size();
            for (uint32_t index = 0; index < lights.size(); ++index)
            {
                const shaderio::LightData& light = lights[index];
                const int type = static_cast<int>(light.position.w);
                bool lit = type == 0 || light.direction.w <= 0.0f;
                if (!lit)
                {
                    const glm::vec3 away = point - glm::vec3(light.position);
                    lit = glm::length(away) < light.direction.w;
                    if (lit && type == 2)
                        lit = glm::dot(glm::normalize(glm::vec3(light.direction)), glm::normalize(away)) * light.spotParams.x + light.spotParams.y > 0.0f;
                }
                reaching += lit ? 1 : 0;
                missed += lit && std::ranges::find(found, index) == found.end() ? 1 : 0;
            }
        }
    }
    CHECK(missed == 0, "no light that reaches a point is missing from its cluster");
    CHECK(outside == 0, "every point the camera sees is in the grid");
    std::printf("  %zu points: %.1f lights reach one, %.1f are asked, %.1f are in the level\n", points, double(reaching) / points, double(listed) / points, double(all) / points);
    CHECK(listed * 3 < all, "most of the others are left out");

    LightGrid none;
    std::vector<uint32_t> found;
    CHECK(none.Build({}, glm::mat4(1.0f), glm::mat4(1.0f)).empty(), "no light, no grid");
    std::vector<shaderio::LightData> one(1);
    CHECK(none.Build(one, glm::mat4(1.0f), glm::ortho(-1.0f, 1.0f, -1.0f, 1.0f)).empty(), "an orthographic view asks every light");
    CHECK(!LightGrid::Lookup({}, glm::vec3(0.0f), found), "without a grid every light is asked");
}

static void TestShadowAtlasTiles()
{
    SECTION("shadow atlas: tiles that stay where they are");
    using namespace Nox;
    std::mt19937 random(5);
    struct Tile
    {
        glm::uvec2 Cell;
        uint32_t Width;
    };
    std::vector<Tile> tiles;
    ShadowAtlasTiles atlas;
    atlas.Reset(16);
    bool apart = true, aligned = true;
    for (int round = 0; round < 3000; ++round)
    {
        if (!tiles.empty() && random() % 3 == 0)
        {
            const size_t gone = random() % tiles.size();
            atlas.Give(tiles[gone].Cell, tiles[gone].Width);
            tiles.erase(tiles.begin() + static_cast<std::ptrdiff_t>(gone));
            continue;
        }
        const uint32_t width = 1u << (random() % 4);
        const auto cell = atlas.Take(width);
        if (!cell)
            continue;
        aligned = aligned && cell->x % width == 0 && cell->y % width == 0 && cell->x + width <= 16 && cell->y + width <= 16;
        for (const Tile& other : tiles)
            apart = apart && (cell->x + width <= other.Cell.x || other.Cell.x + other.Width <= cell->x || cell->y + width <= other.Cell.y ||
                              other.Cell.y + other.Width <= cell->y);
        tiles.push_back({ *cell, width });
    }
    CHECK(apart, "no two tiles share a cell");
    CHECK(aligned, "a tile lies at a multiple of its width, inside the atlas");
    atlas.Reset(16);
    bool fits = atlas.Take(8) && atlas.Take(8) && atlas.Take(8);
    for (int i = 0; i < 4; ++i)
        fits = fits && atlas.Take(4).has_value();
    CHECK(fits && !atlas.Take(1), "placed from the largest, tiles fill the whole atlas");

    // CoveredRect: every point of a sphere the view sees lies inside, and it is not much larger than it has to be.
    const glm::mat4 lens(1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.1f, 0.0f); // 90 degrees, reverse-Z
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    bool inside = true, tight = true;
    for (int round = 0; round < 500; ++round)
    {
        const glm::mat4 view = lens * glm::lookAt(glm::vec3(unit(random), unit(random), unit(random)) * 5.0f, glm::vec3(unit(random), unit(random), unit(random)) * 5.0f + glm::vec3(0.0f, 0.0f, 9.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::vec3 center = glm::vec3(unit(random), unit(random), unit(random)) * 12.0f;
        const float radius = 0.2f + std::abs(unit(random)) * 2.0f;
        const glm::vec4 rect = CoveredRect(view, center, radius);
        glm::vec2 lo(1e9f), hi(-1e9f);
        bool whole = true; // all of it in front of the view and on the square
        for (int i = 0; i < 400; ++i)
        {
            const glm::vec3 direction(unit(random), unit(random), unit(random));
            if (glm::length(direction) < 0.01f)
                continue;
            const glm::vec4 clip = view * glm::vec4(center + glm::normalize(direction) * radius, 1.0f);
            const glm::vec2 at(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f);
            if (clip.w <= 0.0f || at.x < 0.0f || at.y < 0.0f || at.x > 1.0f || at.y > 1.0f)
            {
                whole = false;
                continue;
            }
            inside = inside && at.x >= rect.x - 1e-4f && at.y >= rect.y - 1e-4f && at.x <= rect.z + 1e-4f && at.y <= rect.w + 1e-4f;
            lo = glm::min(lo, at);
            hi = glm::max(hi, at);
        }
        const glm::vec4 middle = view * glm::vec4(center, 1.0f);
        if (whole && middle.w > 3.0f * radius)
            tight = tight && rect.z - rect.x < (hi.x - lo.x) * 2.5f && rect.w - rect.y < (hi.y - lo.y) * 2.5f;
    }
    CHECK(inside, "shadow map part drawn again: holds everything a moving sphere covers");
    CHECK(tight, "shadow map part drawn again: not much more than that");
}

// The box around a skinned mesh's pose (SkinBounds.h): every vertex as compute skinning moves it lies inside, and it is no bigger than needed.
static void TestSkinBounds()
{
    using namespace Nox;
    std::mt19937 random(7);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    std::vector<shaderio::Vertex> vertices(600);
    MorphTarget morph;
    for (size_t index = 0; index < vertices.size(); ++index)
    {
        shaderio::Vertex& vertex = vertices[index];
        const uint32_t bone = static_cast<uint32_t>(index % 12);
        vertex.pos = glm::vec3(unit(random) * 5.0f, static_cast<float>(bone) * 15.0f + unit(random) * 8.0f, unit(random) * 5.0f);
        vertex.boneIDs = glm::uvec4(bone, (bone + 1) % 12, 0, 0);
        const float share = 0.5f + 0.5f * std::abs(unit(random));
        vertex.boneWeights = glm::vec4(share, 1.0f - share, 0.0f, 0.0f);
        morph.Positions.push_back(glm::vec3(unit(random), unit(random), unit(random)));
    }
    const SkinBounds bounds = SkinBounds::Build(vertices, std::span<const MorphTarget>(&morph, 1));
    CHECK(bounds.Bones.size() == 12, "skin bounds: a sphere per bone that moves vertices");
    bool inside = true, tight = true;
    for (int pose = 0; pose < 50; ++pose)
    {
        std::vector<glm::mat4> bones(12);
        for (glm::mat4& bone : bones)
            bone = glm::translate(glm::mat4(1.0f), 40.0f * glm::vec3(unit(random), unit(random), unit(random))) *
                   glm::rotate(glm::mat4(1.0f), 3.0f * unit(random), glm::normalize(glm::vec3(unit(random), unit(random), 1.1f))) *
                   glm::scale(glm::mat4(1.0f), glm::vec3(1.0f + 0.3f * unit(random), 1.0f, 1.0f + 0.3f * unit(random)));
        const float weight = unit(random);
        const SkinBounds::Box box = bounds.Pose(bones, std::span<const float>(&weight, 1));
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (size_t index = 0; index < vertices.size(); ++index)
        {
            const shaderio::Vertex& vertex = vertices[index];
            const glm::mat4 skin = bones[vertex.boneIDs.x] * vertex.boneWeights.x + bones[vertex.boneIDs.y] * vertex.boneWeights.y;
            const glm::vec3 moved(skin * glm::vec4(vertex.pos + morph.Positions[index] * weight, 1.0f));
            lo = glm::min(lo, moved);
            hi = glm::max(hi, moved);
        }
        inside = inside && glm::all(glm::greaterThanEqual(lo, box.Min)) && glm::all(glm::lessThanEqual(hi, box.Max));
        tight = tight && glm::length(box.Max - box.Min) < 1.6f * glm::length(hi - lo);
    }
    CHECK(inside, "skin bounds: every posed vertex is inside");
    CHECK(tight, "skin bounds: the box is close around the pose");
    CHECK(!bounds.Pose(std::vector<glm::mat4>(5, glm::mat4(1.0f)), {}).IsValid(), "skin bounds: none for a pose with bones missing");
}
