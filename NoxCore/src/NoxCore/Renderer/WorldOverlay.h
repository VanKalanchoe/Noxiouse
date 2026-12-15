#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace Nox
{
    namespace OverlayLayerFlags
    {
        inline constexpr uint32_t None = 0;
        inline constexpr uint32_t Grid = 1u << 0;
        inline constexpr uint32_t RadiusRings = 1u << 1;
        inline constexpr uint32_t ConnectionArcs = 1u << 2;
        inline constexpr uint32_t Heatmap = 1u << 3;
        inline constexpr uint32_t FlowChevrons = 1u << 4;
        inline constexpr uint32_t All = 0xFFFFFFFFu;
    }

    struct OverlayLine
    {
        glm::dvec3 Start{ 0.0 };
        glm::dvec3 End{ 0.0 };
        glm::vec4 Color{ 1.0f };
        uint32_t Layer = OverlayLayerFlags::Grid;
    };

    // Toggleable runtime world-space overlay buffer (GS7) usable in both NoxEditor and NoxRuntime.
    class WorldOverlay
    {
    public:
        void SetEnabledLayers(uint32_t mask) { m_EnabledMask = mask; }
        uint32_t GetEnabledLayers() const { return m_EnabledMask; }
        bool IsLayerEnabled(uint32_t layer) const { return (m_EnabledMask & layer) != 0; }

        void Clear() { m_Lines.clear(); }

        void AddLine(const glm::dvec3& start, const glm::dvec3& end, const glm::vec4& color, uint32_t layer = OverlayLayerFlags::Grid);
        void AddRadiusRing(const glm::dvec3& center, double radius, const glm::vec4& color, uint32_t segments = 32);
        void AddGrid(const glm::dvec3& origin, double cellSize, int32_t halfExtentCells, const glm::vec4& color);
        void AddConnectionArc(const glm::dvec3& from, const glm::dvec3& to, double arcHeight, const glm::vec4& color, uint32_t segments = 12);
        void AddFlowChevron(const glm::dvec3& from, const glm::dvec3& to, double phase01, double size, const glm::vec4& color);

        const std::vector<OverlayLine>& GetLines() const { return m_Lines; }
        size_t GetLineCount() const { return m_Lines.size(); }

    private:
        uint32_t m_EnabledMask = OverlayLayerFlags::All;
        std::vector<OverlayLine> m_Lines;
    };
}
