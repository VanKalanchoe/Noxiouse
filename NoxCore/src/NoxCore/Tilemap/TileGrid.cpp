#include "TileGrid.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace Nox
{
    namespace
    {
        constexpr glm::ivec2 kSquareSteps[8] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 1, -1 }, { 0, -1 }, { -1, -1 }, { -1, 0 }, { -1, 1 } };
        // In half steps. Isometric: all eight. Pointy hexagons have no N / S, flat ones no E / W.
        constexpr glm::ivec2 kHalfSteps[8] = { { 0, 2 }, { 1, 1 }, { 2, 0 }, { 1, -1 }, { 0, -2 }, { -1, -1 }, { -2, 0 }, { -1, 1 } };
    }

    TileGrid::TileGrid(const TileSetData& tileSet, glm::vec2 cellSize, float pixelsPerUnit)
        : Shape(tileSet.Shape), Layout(tileSet.Layout)
    {
        const glm::vec2 size = glm::vec2(glm::max(tileSet.TileSize, glm::ivec2(1))) / (pixelsPerUnit > 0.0f ? pixelsPerUnit : 1.0f);
        CellSize = { cellSize.x > 0.0f ? cellSize.x : size.x, cellSize.y > 0.0f ? cellSize.y : size.y };
    }

    glm::ivec2 TileGrid::ToLattice(glm::ivec2 c) const
    {
        if (Shape == TileShape::Square)
            return c;
        const bool columns = Shape == TileShape::HexagonFlat; // stacked in zigzag columns instead of rows
        switch (Layout)
        {
            case TileLayout::Stacked:
                return columns ? glm::ivec2(c.x, 2 * c.y + (c.x & 1)) : glm::ivec2(2 * c.x + (c.y & 1), c.y);
            case TileLayout::StackedOffset:
                return columns ? glm::ivec2(c.x, 2 * c.y + 1 - (c.x & 1)) : glm::ivec2(2 * c.x + 1 - (c.y & 1), c.y);
            case TileLayout::StairsRight: return { 2 * c.x + c.y, c.y };
            case TileLayout::StairsUp: return { c.x, 2 * c.y + c.x };
            case TileLayout::DiamondRight: return { c.x + c.y, c.y - c.x };
            case TileLayout::DiamondUp: return { c.x - c.y, c.x + c.y };
        }
        return c;
    }

    glm::ivec2 TileGrid::FromLattice(glm::ivec2 h) const
    {
        if (Shape == TileShape::Square)
            return h;
        const bool columns = Shape == TileShape::HexagonFlat;
        switch (Layout) // (>> 1 rounds down for negative ones too)
        {
            case TileLayout::Stacked:
                return columns ? glm::ivec2(h.x, (h.y - (h.x & 1)) >> 1) : glm::ivec2((h.x - (h.y & 1)) >> 1, h.y);
            case TileLayout::StackedOffset:
                return columns ? glm::ivec2(h.x, (h.y - 1 + (h.x & 1)) >> 1) : glm::ivec2((h.x - 1 + (h.y & 1)) >> 1, h.y);
            case TileLayout::StairsRight: return { (h.x - h.y) >> 1, h.y };
            case TileLayout::StairsUp: return { h.x, (h.y - h.x) >> 1 };
            case TileLayout::DiamondRight: return { (h.x - h.y) >> 1, (h.x + h.y) >> 1 };
            case TileLayout::DiamondUp: return { (h.x + h.y) >> 1, (h.y - h.x) >> 1 };
        }
        return h;
    }

    glm::dvec2 TileGrid::LatticeStep() const
    {
        const glm::dvec2 size(CellSize);
        switch (Shape)
        {
            case TileShape::Square: return size;
            case TileShape::Isometric: return size * 0.5;
            case TileShape::HexagonPointy: return { size.x * 0.5, size.y * 0.75 };
            case TileShape::HexagonFlat: return { size.x * 0.75, size.y * 0.5 };
        }
        return size;
    }

    glm::dvec2 TileGrid::CellToLocal(glm::ivec2 cell) const
    {
        return glm::dvec2(ToLattice(cell)) * LatticeStep() + glm::dvec2(CellSize) * 0.5;
    }

    glm::ivec2 TileGrid::LocalToCell(glm::dvec2 local) const
    {
        const glm::dvec2 step = LatticeStep();
        if (Shape == TileShape::Square)
            return glm::ivec2(glm::floor(local / step));
        // The nearest centre, measured with the cell's own shape (1 on its outline): those distances meet exactly on the outlines.
        const glm::dvec2 half = glm::dvec2(CellSize) * 0.5;
        const glm::dvec2 at = local - half;
        const glm::ivec2 base(glm::floor(at / step));
        const int32_t parity = Layout == TileLayout::StackedOffset ? 1 : 0;
        glm::ivec2 best = base;
        double bestDistance = DBL_MAX;
        for (int32_t y = -1; y <= 2; ++y)
            for (int32_t x = -1; x <= 2; ++x)
            {
                const glm::ivec2 candidate = base + glm::ivec2(x, y);
                if (((candidate.x + candidate.y) & 1) != parity)
                    continue;
                const glm::dvec2 d = glm::abs(at - glm::dvec2(candidate) * step) / half;
                const double distance = Shape == TileShape::Isometric ? d.x + d.y
                    : Shape == TileShape::HexagonPointy ? std::max(d.x, d.y + 0.5 * d.x) : std::max(d.y, d.x + 0.5 * d.y);
                if (distance < bestDistance)
                {
                    bestDistance = distance;
                    best = candidate;
                }
            }
        return FromLattice(best);
    }

    std::vector<glm::vec2> TileGrid::GetOutline() const
    {
        const glm::vec2 h = CellSize * 0.5f;
        switch (Shape)
        {
            case TileShape::Square: return { { -h.x, -h.y }, { h.x, -h.y }, { h.x, h.y }, { -h.x, h.y } };
            case TileShape::Isometric: return { { 0.0f, -h.y }, { h.x, 0.0f }, { 0.0f, h.y }, { -h.x, 0.0f } };
            case TileShape::HexagonPointy:
                return { { 0.0f, -h.y }, { h.x, -h.y * 0.5f }, { h.x, h.y * 0.5f }, { 0.0f, h.y }, { -h.x, h.y * 0.5f }, { -h.x, -h.y * 0.5f } };
            case TileShape::HexagonFlat:
                return { { -h.x * 0.5f, -h.y }, { h.x * 0.5f, -h.y }, { h.x, 0.0f }, { h.x * 0.5f, h.y }, { -h.x * 0.5f, h.y }, { -h.x, 0.0f } };
        }
        return {};
    }

    bool TileGrid::GetNeighbor(glm::ivec2 cell, TileDirection direction, glm::ivec2& out) const
    {
        const auto d = static_cast<size_t>(direction);
        if (Shape == TileShape::Square)
        {
            out = cell + kSquareSteps[d];
            return true;
        }
        if ((Shape == TileShape::HexagonPointy && (direction == TileDirection::N || direction == TileDirection::S))
            || (Shape == TileShape::HexagonFlat && (direction == TileDirection::E || direction == TileDirection::W)))
            return false;
        out = FromLattice(ToLattice(cell) + kHalfSteps[d]);
        return true;
    }

    uint8_t TileGrid::GetSideMask() const
    {
        switch (Shape)
        {
            case TileShape::Square: return 0x55;        // N E S W
            case TileShape::Isometric: return 0xAA;     // NE SE SW NW
            case TileShape::HexagonPointy: return 0xEE; // all but N S
            case TileShape::HexagonFlat: return 0xBB;   // all but E W
        }
        return 0;
    }

    uint8_t TileGrid::GetCornerMask() const
    {
        switch (Shape)
        {
            case TileShape::Square: return 0xAA;
            case TileShape::Isometric: return 0x55;
            case TileShape::HexagonPointy: return 0xBB; // N, S and the four beside them (the corner NE is right above the side E)
            case TileShape::HexagonFlat: return 0xEE;
        }
        return 0;
    }

    std::vector<glm::ivec2> TileGrid::GetNeighbors(glm::ivec2 cell) const
    {
        std::vector<glm::ivec2> out;
        const uint8_t sides = GetSideMask();
        for (int d = 0; d < 8; ++d)
            if (glm::ivec2 neighbor; (sides >> d & 1) && GetNeighbor(cell, static_cast<TileDirection>(d), neighbor))
                out.push_back(neighbor);
        return out;
    }

    void TileGrid::GetBounds(glm::ivec2 minCell, glm::ivec2 maxCell, glm::dvec2& outMin, glm::dvec2& outMax) const
    {
        // Every layout is linear but for the zigzag, which moves a cell by half a one: the corners' cells and one step around them.
        outMin = glm::dvec2(DBL_MAX);
        outMax = glm::dvec2(-DBL_MAX);
        for (const glm::ivec2 corner : { minCell, maxCell, glm::ivec2(minCell.x, maxCell.y), glm::ivec2(maxCell.x, minCell.y) })
        {
            const glm::dvec2 center = CellToLocal(corner);
            outMin = glm::min(outMin, center);
            outMax = glm::max(outMax, center);
        }
        glm::dvec2 margin = glm::dvec2(CellSize) * 0.5;
        if (Shape != TileShape::Square && (Layout == TileLayout::Stacked || Layout == TileLayout::StackedOffset))
            margin += LatticeStep();
        outMin -= margin;
        outMax += margin;
    }
}
