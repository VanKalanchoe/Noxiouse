#include "WorldOverlay.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>

namespace Nox
{
    void WorldOverlay::AddLine(const glm::dvec3& start, const glm::dvec3& end, const glm::vec4& color, uint32_t layer)
    {
        if (!IsLayerEnabled(layer))
            return;
        m_Lines.push_back(OverlayLine{ start, end, color, layer });
    }

    void WorldOverlay::AddRadiusRing(const glm::dvec3& center, double radius, const glm::vec4& color, uint32_t segments)
    {
        if (!IsLayerEnabled(OverlayLayerFlags::RadiusRings) || radius <= 0.0)
            return;
        const uint32_t segs = std::max(segments, 6u);
        const double step = glm::two_pi<double>() / static_cast<double>(segs);
        for (uint32_t i = 0; i < segs; ++i)
        {
            const double a0 = step * static_cast<double>(i);
            const double a1 = step * static_cast<double>(i + 1);
            const glm::dvec3 p0 = center + glm::dvec3(std::cos(a0) * radius, 0.0, std::sin(a0) * radius);
            const glm::dvec3 p1 = center + glm::dvec3(std::cos(a1) * radius, 0.0, std::sin(a1) * radius);
            m_Lines.push_back(OverlayLine{ p0, p1, color, OverlayLayerFlags::RadiusRings });
        }
    }

    void WorldOverlay::AddGrid(const glm::dvec3& origin, double cellSize, int32_t halfExtentCells, const glm::vec4& color)
    {
        if (!IsLayerEnabled(OverlayLayerFlags::Grid) || cellSize <= 0.0 || halfExtentCells <= 0)
            return;
        const double extent = static_cast<double>(halfExtentCells) * cellSize;
        for (int32_t i = -halfExtentCells; i <= halfExtentCells; ++i)
        {
            const double off = static_cast<double>(i) * cellSize;
            m_Lines.push_back(OverlayLine{
                origin + glm::dvec3(off, 0.0, -extent),
                origin + glm::dvec3(off, 0.0, extent),
                color, OverlayLayerFlags::Grid });
            m_Lines.push_back(OverlayLine{
                origin + glm::dvec3(-extent, 0.0, off),
                origin + glm::dvec3(extent, 0.0, off),
                color, OverlayLayerFlags::Grid });
        }
    }

    void WorldOverlay::AddConnectionArc(const glm::dvec3& from, const glm::dvec3& to, double arcHeight, const glm::vec4& color, uint32_t segments)
    {
        if (!IsLayerEnabled(OverlayLayerFlags::ConnectionArcs))
            return;
        const uint32_t segs = std::max(segments, 2u);
        glm::dvec3 prev = from;
        for (uint32_t i = 1; i <= segs; ++i)
        {
            const double t = static_cast<double>(i) / static_cast<double>(segs);
            glm::dvec3 cur = glm::mix(from, to, t);
            cur.y += 4.0 * arcHeight * t * (1.0 - t);
            m_Lines.push_back(OverlayLine{ prev, cur, color, OverlayLayerFlags::ConnectionArcs });
            prev = cur;
        }
    }

    void WorldOverlay::AddFlowChevron(const glm::dvec3& from, const glm::dvec3& to, double phase01, double size, const glm::vec4& color)
    {
        if (!IsLayerEnabled(OverlayLayerFlags::FlowChevrons) || size <= 0.0)
            return;
        const glm::dvec3 delta = to - from;
        const double len = glm::length(delta);
        if (len <= 1e-6)
            return;
        const glm::dvec3 dir = delta / len;
        const glm::dvec3 side = glm::normalize(glm::cross(glm::dvec3(0.0, 1.0, 0.0), dir));
        const double t = std::clamp(phase01, 0.0, 1.0);
        const glm::dvec3 tip = glm::mix(from, to, t);
        const glm::dvec3 base = tip - dir * size;
        m_Lines.push_back(OverlayLine{ tip, base + side * (size * 0.6), color, OverlayLayerFlags::FlowChevrons });
        m_Lines.push_back(OverlayLine{ tip, base - side * (size * 0.6), color, OverlayLayerFlags::FlowChevrons });
    }
}
