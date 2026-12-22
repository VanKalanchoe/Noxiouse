#pragma once
#include "TileGrid.h"
#include "TilemapData.h"
#include "TileTerrain.h"

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

// Editing tilemaps: what the editor's tile painting, scripts and tools share. No scene needed. Setting cells raises
// TilemapData::GetVersion and the chunk's: drawing and colliders follow by themselves.
namespace Nox
{
    struct TileChange
    {
        glm::ivec2 Cell{ 0 };
        TileCell Before;
        TileCell After;
    };

    // Records cell changes for one undo step (a whole mouse stroke): each cell once, from before the first to after the last.
    class TileEditRecorder
    {
    public:
        void Set(TilemapData& data, glm::ivec2 cell, TileCell tile);
        bool Empty() const { return m_Before.empty(); }
        std::vector<TileChange> Finish(const TilemapData& data); // only cells that differ, in a fixed order; starts anew
        void Cancel(TilemapData& data);                          // puts everything back

    private:
        std::unordered_map<glm::ivec2, TileCell, TilemapData::CoordHash> m_Before;
    };
    void ApplyTileChanges(TilemapData& data, std::span<const TileChange> changes, bool undo);

    // A rectangle of tiles to paint with (Godot's TileMapPattern). Empty cells are not painted.
    struct TilePattern
    {
        glm::ivec2 Size{ 0 };
        std::vector<TileCell> Cells; // [y * Size.x + x], y up
        TileCell Get(glm::ivec2 at) const { return Cells[static_cast<size_t>(at.y) * Size.x + at.x]; }
    };

    namespace TilemapEdit
    {
        // Every function takes an optional recorder (undo). Rectangles may be given by any two opposite corners.
        void Paint(TilemapData& data, std::span<const glm::ivec2> cells, TileCell tile, TileEditRecorder* recorder = nullptr); // an empty tile erases
        void PaintRect(TilemapData& data, glm::ivec2 a, glm::ivec2 b, TileCell tile, TileEditRecorder* recorder = nullptr);
        // One of `tiles` in each cell, by their Probability in the tile set; the same seed gives the same picture.
        void PaintRandom(TilemapData& data, const TileSetData& tileSet, std::span<const glm::ivec2> cells, std::span<const TileCell> tiles,
                         uint32_t seed, TileEditRecorder* recorder = nullptr);
        // The connected cells with the same tile as `start`, never outside [boundsMin, boundsMax]. Contiguous off: all of them there.
        std::vector<glm::ivec2> BucketCells(const TilemapData& data, const TileGrid& grid, glm::ivec2 start, glm::ivec2 boundsMin,
                                            glm::ivec2 boundsMax, bool contiguous = true);

        // Gives the cells a terrain (-1 erases them) and picks the pictures of them and their neighbours. False: the terrain has no
        // tiles. The lookup of a TileSetAsset is GetTerrainLookup().
        bool SetTerrain(TilemapData& data, const TileSetData& tileSet, int32_t terrain, std::span<const glm::ivec2> cells,
                        TileEditRecorder* recorder = nullptr);
        bool SetTerrain(TilemapData& data, const TileGrid& grid, const TerrainLookup& lookup, int32_t terrain, std::span<const glm::ivec2> cells,
                        TileEditRecorder* recorder = nullptr);
        bool SetTerrainRect(TilemapData& data, const TileGrid& grid, const TerrainLookup& lookup, int32_t terrain, glm::ivec2 a, glm::ivec2 b,
                            TileEditRecorder* recorder = nullptr);
        // A path: each cell joins only the one before and after it (and what its tile joined already), not everything beside it.
        bool SetTerrainPath(TilemapData& data, const TileSetData& tileSet, const TerrainLookup& lookup, int32_t terrain,
                            std::span<const glm::ivec2> path, TileEditRecorder* recorder = nullptr);
        // Picks the pictures of these cells again (tiles without a terrain stay).
        void RefreshTerrain(TilemapData& data, const TileGrid& grid, const TerrainLookup& lookup, std::span<const glm::ivec2> cells,
                            TileEditRecorder* recorder = nullptr);

        // On isometric and hexagonal grids the line follows the picture, not the cell numbers.
        std::vector<glm::ivec2> LineCells(const TileGrid& grid, glm::ivec2 from, glm::ivec2 to);
        std::vector<glm::ivec2> RectCells(glm::ivec2 a, glm::ivec2 b);

        TilePattern Copy(const TilemapData& data, glm::ivec2 a, glm::ivec2 b);
        void Paste(TilemapData& data, const TilePattern& pattern, glm::ivec2 bottomLeft, TileEditRecorder* recorder = nullptr);
        // Turning tiles and patterns (a pattern's cells move too).
        TileCell FlipTile(TileCell tile, bool horizontal);
        TileCell RotateTile(TileCell tile, bool clockwise);
        TilePattern FlipPattern(const TilePattern& pattern, bool horizontal);
        TilePattern RotatePattern(const TilePattern& pattern, bool clockwise);
    }
}
