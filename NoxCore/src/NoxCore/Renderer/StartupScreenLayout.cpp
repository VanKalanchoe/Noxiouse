#include "StartupScreenLayout.h"
#include "StartupScreenFont.h"

#include <algorithm>
#include <cmath>

namespace Nox
{
    namespace
    {
        constexpr uint32_t kGlyphAdvance = 8; // font pixels a character (the glyphs leave their own spacing)
        constexpr uint32_t kLineGap = 4;      // font pixels between lines

        // A line cut to `maxWidth` window pixels (with "..." at the end).
        std::string FitText(std::string_view text, uint32_t scale, uint32_t maxWidth)
        {
            const uint32_t perChar = kGlyphAdvance * scale;
            const size_t fits = perChar > 0 ? maxWidth / perChar : text.size();
            if (text.size() <= fits)
                return std::string(text);
            if (fits <= 3)
                return std::string(text.substr(0, fits));
            return std::string(text.substr(0, fits - 3)) + "...";
        }
    }

    uint32_t StartupTextWidth(std::string_view text, uint32_t scale)
    {
        return static_cast<uint32_t>(text.size()) * kGlyphAdvance * scale;
    }

    void AppendStartupText(std::vector<StartupScreenRect>& rects, int32_t x, int32_t y, uint32_t scale, std::string_view text,
                           StartupScreenColor color)
    {
        if (scale == 0)
            return;
        // Row by row over the whole line, lit pixels next to each other one rectangle (also across glyphs): ~4x fewer clears than
        // one a pixel.
        for (uint32_t row = 0; row < 8; ++row)
        {
            int32_t runStart = -1;
            const uint32_t columns = static_cast<uint32_t>(text.size()) * kGlyphAdvance;
            for (uint32_t column = 0; column <= columns; ++column)
            {
                bool lit = false;
                if (column < columns)
                {
                    const unsigned char c = static_cast<unsigned char>(text[column / kGlyphAdvance]);
                    if (c >= kStartupFontFirst && c <= kStartupFontLast)
                        lit = (kStartupFont[(c - kStartupFontFirst) * 8 + row] >> (column % kGlyphAdvance)) & 1u;
                }
                if (lit && runStart < 0)
                    runStart = static_cast<int32_t>(column);
                else if (!lit && runStart >= 0)
                {
                    rects.push_back({ x + runStart * static_cast<int32_t>(scale), y + static_cast<int32_t>(row * scale),
                                      (column - static_cast<uint32_t>(runStart)) * scale, scale, color });
                    runStart = -1;
                }
            }
        }
    }

    uint32_t StartupScreenScale(uint32_t width, uint32_t height, float pixelDensity)
    {
        uint32_t scale = static_cast<uint32_t>(std::lround(2.0f * std::max(pixelDensity, 1.0f)));
        // A small window keeps the longest line (~70 characters) inside it.
        while (scale > 1 && 70u * kGlyphAdvance * scale > width)
            --scale;
        (void)height;
        return std::max(scale, 1u);
    }

    std::vector<StartupScreenRect> LayoutStartupScreen(uint32_t width, uint32_t height, uint32_t scale, const StartupScreenState& state)
    {
        std::vector<StartupScreenRect> rects;
        if (width == 0 || height == 0 || scale == 0)
            return rects;
        rects.push_back({ 0, 0, width, height, StartupScreenColor::Background });

        const uint32_t lineHeight = (8 + kLineGap) * scale;
        const uint32_t titleScale = scale * 3;
        const uint32_t margin = 8 * scale;
        const uint32_t textWidth = width > 2 * margin ? width - 2 * margin : width;
        // The block: title, step, detail, bar, progress text, current -- centred as a whole.
        const uint32_t barHeight = 6 * scale;
        const uint32_t blockHeight = (8 + kLineGap) * titleScale + lineHeight * 2 + kLineGap * scale * 2 + barHeight + kLineGap * scale * 2 +
                                     lineHeight * 2;
        int32_t y = static_cast<int32_t>(height > blockHeight ? (height - blockHeight) / 2 : 0);
        auto centredX = [&](std::string_view text, uint32_t textScale)
        {
            const uint32_t w = StartupTextWidth(text, textScale);
            return static_cast<int32_t>(w < width ? (width - w) / 2 : 0);
        };

        const std::string title = FitText("NOXIOUSE", titleScale, textWidth);
        AppendStartupText(rects, centredX(title, titleScale), y, titleScale, title, StartupScreenColor::Title);
        y += static_cast<int32_t>((8 + kLineGap) * titleScale);

        const std::string step = FitText(state.Step, scale, textWidth);
        AppendStartupText(rects, centredX(step, scale), y, scale, step, StartupScreenColor::Text);
        y += static_cast<int32_t>(lineHeight);
        const std::string detail = FitText(state.Detail, scale, textWidth);
        AppendStartupText(rects, centredX(detail, scale), y, scale, detail, StartupScreenColor::Muted);
        y += static_cast<int32_t>(lineHeight + kLineGap * scale * 2);

        if (state.Progress >= 0.0f)
        {
            // Half the window wide, at most 70 characters' width.
            const uint32_t barWidth = std::min(width / 2u, 70u * kGlyphAdvance * scale);
            const int32_t barX = static_cast<int32_t>((width - barWidth) / 2);
            rects.push_back({ barX, y, barWidth, barHeight, StartupScreenColor::BarBack });
            const float fraction = std::clamp(state.Progress, 0.0f, 1.0f);
            const uint32_t inner = barWidth > 2 * scale ? barWidth - 2 * scale : 0;
            const uint32_t fill = static_cast<uint32_t>(static_cast<float>(inner) * fraction);
            if (fill > 0 && barHeight > 2 * scale)
                rects.push_back({ barX + static_cast<int32_t>(scale), y + static_cast<int32_t>(scale), fill, barHeight - 2 * scale,
                                  StartupScreenColor::BarFill });
        }
        y += static_cast<int32_t>(barHeight + kLineGap * scale * 2);

        const std::string progress = FitText(state.ProgressText, scale, textWidth);
        AppendStartupText(rects, centredX(progress, scale), y, scale, progress, StartupScreenColor::Text);
        y += static_cast<int32_t>(lineHeight);
        const std::string current = FitText(state.Current, scale, textWidth);
        AppendStartupText(rects, centredX(current, scale), y, scale, current, StartupScreenColor::Muted);

        // Nothing outside the window (a clear rect past the target is invalid).
        std::erase_if(rects, [&](StartupScreenRect& r)
        {
            if (r.X < 0 || r.Y < 0 || static_cast<uint32_t>(r.X) >= width || static_cast<uint32_t>(r.Y) >= height || r.Width == 0 || r.Height == 0)
                return true;
            r.Width = std::min(r.Width, width - static_cast<uint32_t>(r.X));
            r.Height = std::min(r.Height, height - static_cast<uint32_t>(r.Y));
            return false;
        });
        return rects;
    }
}
