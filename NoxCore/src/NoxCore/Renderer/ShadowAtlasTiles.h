#pragma once
// The square tiles of a shadow atlas that keeps what was drawn into it: a tile stays where it is while its light wants it, new ones go
// into the free places. Tiles are 1, 2, 4, ... cells wide and lie at multiples of their own width.
#include <glm/glm.hpp>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace Nox
{
    class ShadowAtlasTiles
    {
    public:
        void Reset(uint32_t cellsPerSide)
        {
            m_Side = cellsPerSide;
            m_Used.assign(size_t(cellsPerSide) * cellsPerSide, 0);
        }
        uint32_t GetSide() const { return m_Side; }

        // A free place for a tile `width` cells wide (a power of two), taken; none when there is no such place.
        std::optional<glm::uvec2> Take(uint32_t width)
        {
            for (uint32_t y = 0; width > 0 && y + width <= m_Side; y += width)
                for (uint32_t x = 0; x + width <= m_Side; x += width)
                    if (IsFree({ x, y }, width))
                    {
                        Fill({ x, y }, width, 1);
                        return glm::uvec2(x, y);
                    }
            return std::nullopt;
        }
        void Give(const glm::uvec2& cell, uint32_t width) { Fill(cell, width, 0); }

    private:
        bool IsFree(const glm::uvec2& cell, uint32_t width) const
        {
            for (uint32_t y = cell.y; y < cell.y + width; ++y)
                if (std::any_of(m_Used.begin() + size_t(y) * m_Side + cell.x, m_Used.begin() + size_t(y) * m_Side + cell.x + width, [](uint8_t used) { return used != 0; }))
                    return false;
            return true;
        }
        void Fill(const glm::uvec2& cell, uint32_t width, uint8_t value)
        {
            for (uint32_t y = cell.y; y < cell.y + width; ++y)
                std::fill_n(m_Used.begin() + size_t(y) * m_Side + cell.x, width, value);
        }
        uint32_t m_Side = 0;
        std::vector<uint8_t> m_Used;
    };

    // The part of a perspective view's square (0..1, y down) a sphere may cover: min x, y, max x, y.
    inline glm::vec4 CoveredRect(const glm::mat4& viewProjection, const glm::vec3& center, float radius)
    {
        const glm::vec4 clip = viewProjection * glm::vec4(center, 1.0f);
        const glm::mat4 rows = glm::transpose(viewProjection);
        const float scaleX = glm::length(glm::vec3(rows[0])), scaleY = glm::length(glm::vec3(rows[1]));
        const float closest = clip.w - radius, farthest = clip.w + radius;
        if (closest <= 0.02f * radius || scaleX <= 0.0f || scaleY <= 0.0f)
            return { 0.0f, 0.0f, 1.0f, 1.0f };
        const auto edge = [&](float side) { return side / (side > 0.0f ? closest : farthest); };       // the largest of side / depth
        const auto low = [&](float side) { return side / (side > 0.0f ? farthest : closest); };        // the smallest
        const glm::vec2 lo(low(clip.x - radius * scaleX), low(clip.y - radius * scaleY)), hi(edge(clip.x + radius * scaleX), edge(clip.y + radius * scaleY));
        return glm::clamp(glm::vec4(lo.x * 0.5f + 0.5f, 0.5f - hi.y * 0.5f, hi.x * 0.5f + 0.5f, 0.5f - lo.y * 0.5f), 0.0f, 1.0f);
    }
}
