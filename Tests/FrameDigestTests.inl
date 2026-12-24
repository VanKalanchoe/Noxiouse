// FrameDigest: what a recording of frames says about the slow ones (the MCP tool "profile", stats.Profile).
#include <random>
#include "NoxCore/Profiling/FrameDigest.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Core/FramePacer.h"
#include "NoxCore/Renderer/ShadowMapScroll.h"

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
