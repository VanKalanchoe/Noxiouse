#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Nox
{
    // What the start-up screen shows (StartupScreen fills it from the pipeline builds; LayoutStartupScreen draws it).
    struct StartupScreenState
    {
        std::string Step;          // the large line ("Compiling shaders")
        std::string Detail;        // the line under it ("First start or changed shaders: ...")
        float Progress = -1.0f;    // 0..1; below 0 no bar
        std::string ProgressText;  // under the bar ("42%  pipeline 87 of ~210 ...")
        std::string Current;       // the last line ("Compiling GBufferMaterial.slang ...")
    };

    enum class StartupScreenColor : uint8_t { Background, Title, Text, Muted, BarBack, BarFill, Count };
    // The palette in sRGB, one a StartupScreenColor (the start-up screen and the splash window draw the same colours).
    inline constexpr std::array<std::array<uint8_t, 3>, static_cast<size_t>(StartupScreenColor::Count)> kStartupScreenColors = { {
        { 24, 24, 28 },    // Background (the old shader window's)
        { 236, 236, 240 }, // Title
        { 210, 210, 214 }, // Text
        { 140, 140, 150 }, // Muted
        { 50, 50, 58 },    // BarBack
        { 70, 140, 255 },  // BarFill
    } };

    struct StartupScreenRect
    {
        int32_t X = 0, Y = 0;
        uint32_t Width = 0, Height = 0;
        StartupScreenColor Color = StartupScreenColor::Text;
    };

    // The screen as rectangles of one colour each (the background first, then the bar and the text, glyph pixels merged into runs):
    // no pipeline draws it, only clears, so it shows while every pipeline is still building. `scale` is the size of a font pixel in
    // window pixels. Pure (tested in NoxToolsTest).
    std::vector<StartupScreenRect> LayoutStartupScreen(uint32_t width, uint32_t height, uint32_t scale, const StartupScreenState& state);
    // The text as runs of lit font pixels at (x, y) (the top left of the first glyph); characters outside '!'..'~' are blanks.
    void AppendStartupText(std::vector<StartupScreenRect>& rects, int32_t x, int32_t y, uint32_t scale, std::string_view text,
                           StartupScreenColor color);
    uint32_t StartupTextWidth(std::string_view text, uint32_t scale);
    // The font pixel size for a window: 2 window pixels a font pixel at 100 % display scale, more on high-DPI screens.
    uint32_t StartupScreenScale(uint32_t width, uint32_t height, float pixelDensity);
}
