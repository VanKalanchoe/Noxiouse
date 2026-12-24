#pragma once
// Where a UI document draws, in cells of the screen: its glow and its effect run there and nowhere else (most of a HUD is empty).
#include "NoxCore/UI/UIScreenEffect.h"

#include <NoxUI/Rendering/UIDrawList.h>

#include <glm/glm.hpp>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace Nox
{
    class UIScreenCoverage
    {
    public:
        static constexpr uint32_t CellPixels = 32;

        struct Rect
        {
            int32_t X0 = 0, Y0 = 0, X1 = 0, Y1 = 0; // pixels; the end is not part of it
        };

        explicit UIScreenCoverage(const glm::uvec2& size)
            : m_Size(size), m_Columns((size.x + CellPixels - 1) / CellPixels), m_Rows((size.y + CellPixels - 1) / CellPixels), m_Cells(size_t(m_Columns) * m_Rows, 0)
        {
        }

        void Add(const glm::vec2& min, const glm::vec2& max)
        {
            const glm::vec2 lo = glm::max(min, glm::vec2(0.0f)), hi = glm::min(max, glm::vec2(m_Size));
            if (!(lo.x < hi.x && lo.y < hi.y))
                return;
            const glm::uvec2 first = glm::uvec2(lo) / CellPixels, last = (glm::uvec2(glm::ceil(hi)) - 1u) / CellPixels;
            for (uint32_t y = first.y; y <= last.y; ++y)
                std::fill_n(m_Cells.begin() + size_t(y) * m_Columns + first.x, last.x - first.x + 1, uint8_t(1));
        }

        void Add(const NoxUI::UIDrawList& list)
        {
            const auto& clips = list.GetClipRects();
            for (const NoxUI::UIPrimitive& primitive : list.GetPrimitives())
            {
                if (primitive.clipIndex >= clips.size())
                {
                    Add(glm::vec2(0.0f), glm::vec2(m_Size));
                    return;
                }
                const NoxUI::UIRect extent = NoxUI::UIDrawList::PrimitiveExtent(primitive, clips[primitive.clipIndex]);
                Add({ extent.Min.x, extent.Min.y }, { extent.Max.x, extent.Max.y });
            }
        }

        // The cells as rectangles that do not overlap: runs of a row, joined with the same run in the rows below.
        std::vector<Rect> Rects() const
        {
            std::vector<Rect> rects;
            std::vector<uint8_t> open = m_Cells;
            for (uint32_t y = 0; y < m_Rows; ++y)
                for (uint32_t x = 0; x < m_Columns; ++x)
                {
                    if (!open[size_t(y) * m_Columns + x])
                        continue;
                    uint32_t end = x;
                    while (end < m_Columns && open[size_t(y) * m_Columns + end])
                        ++end;
                    uint32_t bottom = y;
                    const auto whole = [&](uint32_t row) { return std::all_of(open.begin() + size_t(row) * m_Columns + x, open.begin() + size_t(row) * m_Columns + end, [](uint8_t c) { return c != 0; }); };
                    while (bottom < m_Rows && whole(bottom))
                    {
                        std::fill_n(open.begin() + size_t(bottom) * m_Columns + x, end - x, uint8_t(0));
                        ++bottom;
                    }
                    rects.push_back({ int32_t(x * CellPixels), int32_t(y * CellPixels), int32_t(std::min(end * CellPixels, m_Size.x)), int32_t(std::min(bottom * CellPixels, m_Size.y)) });
                }
            return rects;
        }

        // Where on the screen these pixels of the document show through the effect, `reach` further on every side (its glow).
        UIScreenCoverage Through(const UIScreenEffect& effect, float reach) const
        {
            UIScreenCoverage screen(m_Size);
            const glm::vec2 size(m_Size);
            // (strips torn sideways, red and blue apart: UIScreenEffect.slang fragMain)
            const glm::vec2 more(reach + 4.0f + 0.02f * std::clamp(effect.Tear, 0.0f, 1.0f) * size.x + std::max(effect.ColorSplit, 0.0f) * size.y / 1080.0f, reach + 4.0f +
                                 std::max(effect.ColorSplit, 0.0f) * size.y / 1080.0f);
            for (const Rect& rect : Rects())
            {
                const glm::vec2 lo = glm::vec2(rect.X0, rect.Y0) - more, hi = glm::vec2(rect.X1, rect.Y1) + more;
                if (effect.Curvature == 0.0f)
                {
                    screen.Add(lo, hi);
                    continue;
                }
                // A bent edge reaches furthest somewhere along it: points all around, and what may lie between two of them.
                glm::vec2 min(1e9f), max(-1e9f);
                constexpr int Points = 8;
                for (int i = 0; i <= Points; ++i)
                {
                    const glm::vec2 at = glm::mix(lo, hi, float(i) / Points);
                    for (const glm::vec2& source : { glm::vec2(at.x, lo.y), glm::vec2(at.x, hi.y), glm::vec2(lo.x, at.y), glm::vec2(hi.x, at.y) })
                    {
                        const glm::vec2 seen = effect.ScreenAt(source, size);
                        min = glm::min(min, seen);
                        max = glm::max(max, seen);
                    }
                }
                const glm::vec2 between = (hi - lo) * 0.01f + 2.0f;
                screen.Add(min - between, max + between);
            }
            return screen;
        }

        bool Covers(const glm::uvec2& pixel) const { return pixel.x < m_Size.x && pixel.y < m_Size.y && m_Cells[size_t(pixel.y / CellPixels) * m_Columns + pixel.x / CellPixels] != 0; }

    private:
        glm::uvec2 m_Size;
        uint32_t m_Columns, m_Rows;
        std::vector<uint8_t> m_Cells;
    };
}
