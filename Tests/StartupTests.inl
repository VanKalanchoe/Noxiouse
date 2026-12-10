// The start-up screen's layout (NoxCore/Renderer/StartupScreen: the rectangles the main window is cleared with while the pipelines
// build) and the hitch log's decisions (NoxCore/Profiling/HitchMonitor). No GPU: the layout is pure, the drawing is not tested here.
#include "NoxCore/Renderer/StartupScreenLayout.h"
#include "NoxCore/Renderer/StartupScreenFont.h"
#include "NoxCore/Profiling/HitchMonitor.h"

#include <bit>

namespace StartupTestsDetail
{
    inline uint64_t Area(const std::vector<Nox::StartupScreenRect>& rects, Nox::StartupScreenColor color)
    {
        uint64_t area = 0;
        for (const Nox::StartupScreenRect& rect : rects)
            if (rect.Color == color)
                area += static_cast<uint64_t>(rect.Width) * rect.Height;
        return area;
    }

    inline bool Inside(const std::vector<Nox::StartupScreenRect>& rects, uint32_t width, uint32_t height)
    {
        for (const Nox::StartupScreenRect& rect : rects)
            if (rect.X < 0 || rect.Y < 0 || rect.Width == 0 || rect.Height == 0 || static_cast<uint32_t>(rect.X) + rect.Width > width ||
                static_cast<uint32_t>(rect.Y) + rect.Height > height)
                return false;
        return true;
    }

    // No two rectangles of text cover the same pixel (the runs of one row never overlap).
    inline bool NoOverlap(const std::vector<Nox::StartupScreenRect>& rects)
    {
        for (size_t a = 0; a < rects.size(); ++a)
            for (size_t b = a + 1; b < rects.size(); ++b)
            {
                const auto& r = rects[a];
                const auto& s = rects[b];
                if (r.X < s.X + static_cast<int32_t>(s.Width) && s.X < r.X + static_cast<int32_t>(r.Width) && r.Y < s.Y + static_cast<int32_t>(s.Height) &&
                    s.Y < r.Y + static_cast<int32_t>(r.Height))
                    return false;
            }
        return true;
    }
}

static void TestStartupScreen()
{
    using namespace Nox;
    using namespace StartupTestsDetail;
    SECTION("Start-up screen layout");

    // One glyph: as many lit pixels as its font bits, merged into runs.
    {
        uint32_t bits = 0;
        for (int row = 0; row < 8; ++row)
            bits += static_cast<uint32_t>(std::popcount(kStartupFont[('A' - kStartupFontFirst) * 8 + row]));
        std::vector<StartupScreenRect> one, scaled;
        AppendStartupText(one, 0, 0, 1, "A", StartupScreenColor::Text);
        AppendStartupText(scaled, 10, 20, 3, "A", StartupScreenColor::Text);
        CHECK(Area(one, StartupScreenColor::Text) == bits && Area(scaled, StartupScreenColor::Text) == bits * 9 && one.size() < bits && NoOverlap(scaled),
              "'A': {} font pixels as {} runs (area {}), at scale 3 area {} (9x), runs never overlap", bits, one.size(),
              Area(one, StartupScreenColor::Text), Area(scaled, StartupScreenColor::Text));
        bool placed = true;
        for (const StartupScreenRect& rect : scaled)
            placed = placed && rect.X >= 10 && rect.Y >= 20 && rect.X + static_cast<int32_t>(rect.Width) <= 10 + 24 && rect.Y + static_cast<int32_t>(rect.Height) <= 20 + 24;
        CHECK(placed, "a glyph at (10, 20), scale 3, stays in its 24 x 24 cell");
    }
    {
        std::vector<StartupScreenRect> blanks;
        AppendStartupText(blanks, 0, 0, 2, " \t\x01\xc3\xa4 ", StartupScreenColor::Text);
        std::vector<StartupScreenRect> word, spaced;
        AppendStartupText(word, 0, 0, 1, "Nox", StartupScreenColor::Text);
        AppendStartupText(spaced, 0, 0, 1, "N o x", StartupScreenColor::Text);
        CHECK(blanks.empty() && Area(word, StartupScreenColor::Text) == Area(spaced, StartupScreenColor::Text) && StartupTextWidth("Nox", 2) == 48,
              "spaces, control and non-ASCII bytes draw nothing; spacing moves glyphs without changing them; \"Nox\" is 48 px wide at scale 2");
    }

    // Scale: 2 window pixels a font pixel, more on high-DPI, less when the window is too narrow for the longest line.
    CHECK(StartupScreenScale(1920, 1080, 1.0f) == 2 && StartupScreenScale(3840, 2160, 2.0f) == 4 && StartupScreenScale(3840, 2160, 1.5f) == 3 &&
          StartupScreenScale(800, 600, 2.0f) == 1 && StartupScreenScale(100, 100, 1.0f) == 1,
          "scale 1080p@100% {}, 4K@200% {}, 4K@150% {}, 800 px@200% {}, 100 px {}", StartupScreenScale(1920, 1080, 1.0f),
          StartupScreenScale(3840, 2160, 2.0f), StartupScreenScale(3840, 2160, 1.5f), StartupScreenScale(800, 600, 2.0f), StartupScreenScale(100, 100, 1.0f));

    StartupScreenState state;
    state.Step = "Compiling shaders";
    state.Detail = "First start or changed shaders: compiled once, then read from the cache.";
    state.Progress = 0.5f;
    state.ProgressText = "50%   pipeline 105 of ~210, 12 shader files compiled";
    state.Current = "Compiling GBufferMaterial.slang (and others in parallel)";
    {
        const std::vector<StartupScreenRect> rects = LayoutStartupScreen(1920, 1080, 2, state);
        const bool background = !rects.empty() && rects.front().Color == StartupScreenColor::Background && rects.front().Width == 1920 &&
                                rects.front().Height == 1080;
        uint32_t barBack = 0, barFill = 0;
        for (const StartupScreenRect& rect : rects)
        {
            if (rect.Color == StartupScreenColor::BarBack) barBack = rect.Width;
            if (rect.Color == StartupScreenColor::BarFill) barFill = rect.Width;
        }
        const uint32_t inner = barBack - 4;
        CHECK(background && Inside(rects, 1920, 1080) && barBack == 960 && barFill == inner / 2 && Area(rects, StartupScreenColor::Title) > 0 &&
              Area(rects, StartupScreenColor::Text) > 0 && Area(rects, StartupScreenColor::Muted) > 0,
              "1920 x 1080: the background first and whole, everything inside, a bar half the window ({} px) filled to half its inside ({} of {}), "
              "title, text and muted lines drawn ({} rectangles)", barBack, barFill, inner, rects.size());
    }
    {
        StartupScreenState noBar = state;
        noBar.Progress = -1.0f;
        const std::vector<StartupScreenRect> rects = LayoutStartupScreen(1280, 720, 2, noBar);
        StartupScreenState full = state;
        full.Progress = 7.0f;
        const std::vector<StartupScreenRect> clamped = LayoutStartupScreen(1280, 720, 2, full);
        uint32_t back = 0, fill = 0;
        for (const StartupScreenRect& rect : clamped)
        {
            if (rect.Color == StartupScreenColor::BarBack) back = rect.Width;
            if (rect.Color == StartupScreenColor::BarFill) fill = rect.Width;
        }
        CHECK(Area(rects, StartupScreenColor::BarBack) == 0 && Area(rects, StartupScreenColor::BarFill) == 0 && fill == back - 4,
              "no bar below 0; a progress above 1 fills the bar exactly ({} of {})", fill, back);
    }
    {
        // A small window: long lines cut, nothing outside; empty and 1 x 1 windows do not fail.
        StartupScreenState longState = state;
        longState.Current = std::string(400, 'x');
        const std::vector<StartupScreenRect> rects = LayoutStartupScreen(320, 200, StartupScreenScale(320, 200, 1.0f), longState);
        const std::vector<StartupScreenRect> tiny = LayoutStartupScreen(1, 1, 1, longState);
        CHECK(Inside(rects, 320, 200) && Inside(tiny, 1, 1) && LayoutStartupScreen(0, 600, 2, state).empty() &&
              LayoutStartupScreen(800, 600, 0, state).empty(),
              "320 x 200 with a 400-character line: {} rectangles, all inside; 1 x 1: {} inside; a 0-wide window or scale 0: nothing",
              rects.size(), tiny.size());
    }

    SECTION("Hitch log");
    {
        HitchMonitor monitor;
        const HitchMonitor::Phase quick[] = { { "events", 2.0 }, { "renderer", 14.0 } };
        const HitchMonitor::Phase slow[] = { { "events", 0.5 }, { "layers update", 180.0 }, { "renderer", 15.0 } };
        const std::string none = monitor.EndFrame(10.0, quick, "EditorLayer", 3.0);
        const std::string first = monitor.EndFrame(11.0, slow, "EditorLayer", 175.0);
        const std::string held = monitor.EndFrame(11.5, slow, "EditorLayer", 175.0);
        const HitchMonitor::Phase worse[] = { { "events", 400.0 }, { "renderer", 10.0 } };
        const std::string held2 = monitor.EndFrame(12.0, worse, "", 0.0);
        const std::string next = monitor.EndFrame(13.5, slow, "EditorLayer", 175.0);
        CHECK(none.empty() && first.find("Hitch: the main thread took 196 ms") == 0 && first.find("layers update 180, renderer 15") != std::string::npos &&
              first.find("events") == std::string::npos && first.find("slowest layer EditorLayer 175 ms") != std::string::npos,
              "16 ms: no line; 196 ms: \"{}\" (slowest phase first, phases under 1 ms left out)", first);
        CHECK(held.empty() && held2.empty() && next.find("2 more since the last line (worst 410 ms)") != std::string::npos && monitor.GetHitchCount() == 4,
              "two hitches within 2 s of the line held back, then named in the next: \"{}\" ({} hitches counted)", next, monitor.GetHitchCount());
        HitchMonitor off;
        off.SetThresholdMs(0.0);
        HitchMonitor strict;
        strict.SetThresholdMs(10.0);
        CHECK(off.EndFrame(1.0, slow, "", 0.0).empty() && !strict.EndFrame(1.0, quick, "", 0.0).empty(),
              "core.HitchMs 0 turns it off; 10 ms reports a 16 ms frame");
    }
}
