#pragma once
#include "TileSetAsset.h"

#include <cstdint>
#include <vector>

namespace Nox
{
    // Where the cells of a tilemap are: square, isometric and hexagonal grids in every layout. Positions are in the tilemap's local
    // space (world units, +y up); a square cell (x, y) covers [x, x + 1] * CellSize, so (0, 0) starts at the entity.
    struct TileGrid
    {
        TileShape Shape = TileShape::Square;
        TileLayout Layout = TileLayout::Stacked;
        glm::vec2 CellSize{ 16.0f }; // world units: the box around a cell

        TileGrid() = default;
        TileGrid(TileShape shape, TileLayout layout, glm::vec2 cellSize) : Shape(shape), Layout(layout), CellSize(cellSize) {}
        // A layer's grid: cellSize 0 is the tile set's tile size / pixelsPerUnit (TilemapComponent's fields).
        TileGrid(const TileSetData& tileSet, glm::vec2 cellSize, float pixelsPerUnit);

        glm::dvec2 CellToLocal(glm::ivec2 cell) const; // the cell's centre
        glm::ivec2 LocalToCell(glm::dvec2 local) const;
        // The cell's outline around its centre, counter-clockwise: 4 points, 6 of a hexagon.
        std::vector<glm::vec2> GetOutline() const;

        // The cell next to it; false when the grid has none there (a pointy hexagon's N and S, a flat one's E and W).
        bool GetNeighbor(glm::ivec2 cell, TileDirection direction, glm::ivec2& out) const;
        // Those sharing an edge: 4, or 6 of a hexagon (bucket fill).
        std::vector<glm::ivec2> GetNeighbors(glm::ivec2 cell) const;
        // Bits (1 << TileDirection) of the directions with a side / a corner in this grid.
        uint8_t GetSideMask() const;
        uint8_t GetCornerMask() const;

        // Which row on the screen the cell is in: a smaller one is lower and in front. (Isometric grids: rows half a cell apart.)
        int32_t GetRow(glm::ivec2 cell) const { return ToLattice(cell).y; }
        // A box (local) that holds the cells of a rectangle, max inclusive.
        void GetBounds(glm::ivec2 minCell, glm::ivec2 maxCell, glm::dvec2& outMin, glm::dvec2& outMax) const;

        // Half steps: every shape and layout as one lattice (square: the cell itself). x + y is even, odd in Stacked Offset.
        glm::ivec2 ToLattice(glm::ivec2 cell) const;
        glm::ivec2 FromLattice(glm::ivec2 lattice) const;
        glm::dvec2 LatticeStep() const; // world units per lattice step
    };
}
