#include "TilemapEdit.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstdlib>

namespace Nox
{
    namespace
    {
        void SetCell(TilemapData& data, glm::ivec2 cell, TileCell tile, TileEditRecorder* recorder)
        {
            if (recorder)
                recorder->Set(data, cell, tile);
            else
                data.Set(cell, tile);
        }

        uint32_t CellSeed(glm::ivec2 cell, uint32_t seed = 0)
        {
            return static_cast<uint32_t>(cell.x) * 73856093u ^ static_cast<uint32_t>(cell.y) * 19349663u ^ seed * 83492791u;
        }

        uint32_t Mix(uint32_t hash)
        {
            hash = (hash ^ hash >> 16) * 0x7FEB352Du;
            hash = (hash ^ hash >> 15) * 0x846CA68Bu;
            return hash ^ hash >> 16;
        }

        // A set of cells for whole areas at once (chunks of bits): 200 x 200 cells and their neighbours in a moment.
        class CellSet
        {
        public:
            bool Insert(glm::ivec2 cell) // true: it was not in
            {
                const glm::ivec2 key = TilemapData::ChunkOf(cell);
                if (!m_Last || key != m_LastKey)
                {
                    m_Last = &m_Chunks[key]; // (stays where it is when others are added)
                    m_LastKey = key;
                }
                const size_t bit = static_cast<size_t>((cell.y & 15) * 16 + (cell.x & 15));
                if (m_Last->test(bit))
                    return false;
                m_Last->set(bit);
                return true;
            }

        private:
            std::unordered_map<glm::ivec2, std::bitset<256>, TilemapData::CoordHash> m_Chunks;
            std::bitset<256>* m_Last = nullptr;
            glm::ivec2 m_LastKey{ 0 };
        };

        void RefreshCell(TilemapData& data, const TileGrid& grid, const TerrainLookup& lookup, glm::ivec2 cell, TileEditRecorder* recorder)
        {
            const TileCell tile = data.Get(cell);
            const int32_t terrain = lookup.GetTerrain(tile.Id);
            if (terrain < 0)
                return;
            TerrainNeighbors around;
            around.fill(-1);
            for (int d = 0; d < 8; ++d)
                if (glm::ivec2 neighbor; grid.GetNeighbor(cell, static_cast<TileDirection>(d), neighbor))
                    around[d] = static_cast<int8_t>(lookup.GetTerrain(data.Get(neighbor).Id));
            const TileId best = lookup.Pick(terrain, around, CellSeed(cell), tile.Id);
            if (best != kNoTile && best != tile.Id)
                SetCell(data, cell, { best, 0 }, recorder);
        }
    }

    void TileEditRecorder::Set(TilemapData& data, glm::ivec2 cell, TileCell tile)
    {
        const TileCell before = data.Get(cell);
        if (before == tile)
            return;
        m_Before.try_emplace(cell, before);
        data.Set(cell, tile);
    }

    std::vector<TileChange> TileEditRecorder::Finish(const TilemapData& data)
    {
        std::vector<TileChange> changes;
        changes.reserve(m_Before.size());
        for (const auto& [cell, before] : m_Before)
            if (const TileCell after = data.Get(cell); !(after == before))
                changes.push_back({ cell, before, after });
        std::sort(changes.begin(), changes.end(), [](const TileChange& a, const TileChange& b)
                  { return a.Cell.y != b.Cell.y ? a.Cell.y < b.Cell.y : a.Cell.x < b.Cell.x; });
        m_Before.clear();
        return changes;
    }

    void TileEditRecorder::Cancel(TilemapData& data)
    {
        for (const auto& [cell, before] : m_Before)
            data.Set(cell, before);
        m_Before.clear();
    }

    void ApplyTileChanges(TilemapData& data, std::span<const TileChange> changes, bool undo)
    {
        for (const TileChange& change : changes)
            data.Set(change.Cell, undo ? change.Before : change.After);
    }

    namespace TilemapEdit
    {
        void Paint(TilemapData& data, std::span<const glm::ivec2> cells, TileCell tile, TileEditRecorder* recorder)
        {
            for (const glm::ivec2& cell : cells)
                SetCell(data, cell, tile, recorder);
        }

        void PaintRect(TilemapData& data, glm::ivec2 a, glm::ivec2 b, TileCell tile, TileEditRecorder* recorder)
        {
            const glm::ivec2 low = glm::min(a, b), high = glm::max(a, b);
            for (int32_t y = low.y; y <= high.y; ++y)
                for (int32_t x = low.x; x <= high.x; ++x)
                    SetCell(data, { x, y }, tile, recorder);
        }

        void PaintRandom(TilemapData& data, const TileSetData& tileSet, std::span<const glm::ivec2> cells, std::span<const TileCell> tiles,
                         uint32_t seed, TileEditRecorder* recorder)
        {
            if (tiles.empty())
                return;
            std::vector<double> upTo;
            double total = 0.0;
            for (const TileCell& tile : tiles)
            {
                const TileInfo* info = tileSet.GetInfo(tile.Id);
                total += info ? std::max(info->Probability, 0.0f) : 1.0;
                upTo.push_back(total);
            }
            for (const glm::ivec2& cell : cells)
            {
                const double at = Mix(CellSeed(cell, seed + 1)) / 4294967296.0 * total;
                const size_t index = static_cast<size_t>(std::upper_bound(upTo.begin(), upTo.end(), at) - upTo.begin());
                SetCell(data, cell, tiles[std::min(index, tiles.size() - 1)], recorder);
            }
        }

        std::vector<glm::ivec2> BucketCells(const TilemapData& data, const TileGrid& grid, glm::ivec2 start, glm::ivec2 boundsMin,
                                            glm::ivec2 boundsMax, bool contiguous)
        {
            std::vector<glm::ivec2> out;
            const auto inside = [&](glm::ivec2 cell)
            { return cell.x >= boundsMin.x && cell.y >= boundsMin.y && cell.x <= boundsMax.x && cell.y <= boundsMax.y; };
            const TileCell target = data.Get(start);
            if (!inside(start))
                return out;
            if (!contiguous)
            {
                for (int32_t y = boundsMin.y; y <= boundsMax.y; ++y)
                    for (int32_t x = boundsMin.x; x <= boundsMax.x; ++x)
                        if (data.Get({ x, y }) == target)
                            out.emplace_back(x, y);
                return out;
            }
            CellSet seen;
            seen.Insert(start);
            out.push_back(start);
            const uint8_t sides = grid.GetSideMask();
            for (size_t i = 0; i < out.size(); ++i)
                for (int d = 0; d < 8; ++d)
                    if (glm::ivec2 next; (sides >> d & 1) && grid.GetNeighbor(out[i], static_cast<TileDirection>(d), next) && inside(next)
                        && data.Get(next) == target && seen.Insert(next))
                        out.push_back(next);
            return out;
        }

        bool SetTerrain(TilemapData& data, const TileSetData& tileSet, int32_t terrain, std::span<const glm::ivec2> cells, TileEditRecorder* recorder)
        {
            return SetTerrain(data, TileGrid(tileSet, glm::vec2(0.0f), 1.0f), TerrainLookup(tileSet), terrain, cells, recorder);
        }

        bool SetTerrain(TilemapData& data, const TileGrid& grid, const TerrainLookup& lookup, int32_t terrain, std::span<const glm::ivec2> cells,
                        TileEditRecorder* recorder)
        {
            if (terrain >= 0 && !lookup.HasTiles(terrain))
                return false;
            // First only which cells have the terrain (any of its pictures), then the pictures: those depend on the terrains alone.
            for (const glm::ivec2& cell : cells)
            {
                if (terrain < 0)
                    SetCell(data, cell, {}, recorder);
                else if (lookup.GetTerrain(data.Get(cell).Id) != terrain)
                {
                    TerrainNeighbors alone;
                    alone.fill(-1);
                    SetCell(data, cell, { lookup.Pick(terrain, alone, CellSeed(cell)), 0 }, recorder);
                }
            }
            CellSet done;
            const auto refresh = [&](glm::ivec2 cell)
            {
                if (done.Insert(cell))
                    RefreshCell(data, grid, lookup, cell, recorder);
            };
            for (const glm::ivec2& cell : cells)
            {
                refresh(cell);
                for (int d = 0; d < 8; ++d)
                    if (glm::ivec2 neighbor; grid.GetNeighbor(cell, static_cast<TileDirection>(d), neighbor))
                        refresh(neighbor);
            }
            return true;
        }

        bool SetTerrainRect(TilemapData& data, const TileGrid& grid, const TerrainLookup& lookup, int32_t terrain, glm::ivec2 a, glm::ivec2 b,
                            TileEditRecorder* recorder)
        {
            const std::vector<glm::ivec2> cells = RectCells(a, b);
            return SetTerrain(data, grid, lookup, terrain, cells, recorder);
        }

        bool SetTerrainPath(TilemapData& data, const TileSetData& tileSet, const TerrainLookup& lookup, int32_t terrain,
                            std::span<const glm::ivec2> path, TileEditRecorder* recorder)
        {
            if (!lookup.HasTiles(terrain))
                return false;
            const TileGrid grid(tileSet, glm::vec2(0.0f), 1.0f);
            // What each cell joins: what its tile joined before, and the path's cells before and after it.
            std::unordered_map<glm::ivec2, TerrainNeighbors, TilemapData::CoordHash> joined;
            const auto entry = [&](glm::ivec2 cell) -> TerrainNeighbors&
            {
                auto [it, added] = joined.try_emplace(cell);
                if (added)
                {
                    const TileInfo* info = tileSet.GetInfo(data.Get(cell).Id);
                    if (info && info->Terrain == terrain)
                        it->second = info->Peering;
                    else
                        it->second.fill(-1);
                }
                return it->second;
            };
            for (size_t i = 0; i < path.size(); ++i)
            {
                entry(path[i]);
                if (i + 1 == path.size())
                    break;
                for (int d = 0; d < 8; ++d)
                    if (glm::ivec2 next; grid.GetNeighbor(path[i], static_cast<TileDirection>(d), next) && next == path[i + 1])
                    {
                        entry(path[i])[d] = static_cast<int8_t>(terrain);
                        entry(path[i + 1])[(d + 4) & 7] = static_cast<int8_t>(terrain);
                    }
            }
            for (const auto& [cell, around] : joined)
                SetCell(data, cell, { lookup.Pick(terrain, around, CellSeed(cell), data.Get(cell).Id), 0 }, recorder);
            return true;
        }

        void RefreshTerrain(TilemapData& data, const TileGrid& grid, const TerrainLookup& lookup, std::span<const glm::ivec2> cells,
                            TileEditRecorder* recorder)
        {
            for (const glm::ivec2& cell : cells)
                RefreshCell(data, grid, lookup, cell, recorder);
        }

        std::vector<glm::ivec2> LineCells(const TileGrid& grid, glm::ivec2 from, glm::ivec2 to)
        {
            std::vector<glm::ivec2> out;
            if (grid.Shape == TileShape::Square)
            {
                // Bresenham: one cell per step of the longer axis.
                const glm::ivec2 delta = glm::abs(to - from), sign = glm::sign(to - from);
                glm::ivec2 at = from;
                for (int32_t error = delta.x - delta.y;;)
                {
                    out.push_back(at);
                    if (at == to)
                        return out;
                    const int32_t twice = 2 * error;
                    if (twice > -delta.y)
                    {
                        error -= delta.y;
                        at.x += sign.x;
                    }
                    if (twice < delta.x)
                    {
                        error += delta.x;
                        at.y += sign.y;
                    }
                }
            }
            // From neighbour to neighbour, each time the one nearest to the straight line that comes closer to the end.
            const glm::dvec2 begin = grid.CellToLocal(from), end = grid.CellToLocal(to);
            const glm::dvec2 scale = 1.0 / glm::dvec2(grid.CellSize);
            const glm::dvec2 line = (end - begin) * scale;
            const double length = std::max(glm::length(line), 1e-9);
            glm::ivec2 at = from;
            out.push_back(at);
            while (at != to)
            {
                const double left = glm::length((end - grid.CellToLocal(at)) * scale);
                glm::ivec2 best = at;
                double bestCost = 1e30;
                for (const glm::ivec2& next : grid.GetNeighbors(at))
                {
                    const double remaining = glm::length((end - grid.CellToLocal(next)) * scale);
                    if (remaining >= left - 1e-9)
                        continue;
                    const glm::dvec2 offset = (grid.CellToLocal(next) - begin) * scale;
                    const double cost = std::abs(offset.x * line.y - offset.y * line.x) / length + remaining * 0.01;
                    if (cost < bestCost)
                    {
                        bestCost = cost;
                        best = next;
                    }
                }
                if (best == at)
                    best = to;
                at = best;
                out.push_back(at);
            }
            return out;
        }

        std::vector<glm::ivec2> RectCells(glm::ivec2 a, glm::ivec2 b)
        {
            const glm::ivec2 low = glm::min(a, b), high = glm::max(a, b);
            std::vector<glm::ivec2> out;
            out.reserve(static_cast<size_t>(high.x - low.x + 1) * static_cast<size_t>(high.y - low.y + 1));
            for (int32_t y = low.y; y <= high.y; ++y)
                for (int32_t x = low.x; x <= high.x; ++x)
                    out.emplace_back(x, y);
            return out;
        }

        TilePattern Copy(const TilemapData& data, glm::ivec2 a, glm::ivec2 b)
        {
            const glm::ivec2 low = glm::min(a, b), high = glm::max(a, b);
            TilePattern pattern;
            pattern.Size = high - low + 1;
            for (const glm::ivec2& cell : RectCells(a, b))
                pattern.Cells.push_back(data.Get(cell));
            return pattern;
        }

        void Paste(TilemapData& data, const TilePattern& pattern, glm::ivec2 bottomLeft, TileEditRecorder* recorder)
        {
            for (int32_t y = 0; y < pattern.Size.y; ++y)
                for (int32_t x = 0; x < pattern.Size.x; ++x)
                    if (const TileCell tile = pattern.Get({ x, y }); !tile.IsEmpty())
                        SetCell(data, bottomLeft + glm::ivec2(x, y), tile, recorder);
        }

        TileCell FlipTile(TileCell tile, bool horizontal)
        {
            if (!tile.IsEmpty())
                tile.Flags ^= horizontal ? TileCell::kFlipH : TileCell::kFlipV;
            return tile;
        }

        TileCell RotateTile(TileCell tile, bool clockwise)
        {
            if (tile.IsEmpty())
                return tile;
            // Turning is transposing and one flip (clockwise: horizontal). Behind the flips the tile has already, those change places.
            const bool h = (tile.Flags & TileCell::kFlipH) != 0, v = (tile.Flags & TileCell::kFlipV) != 0;
            const bool newH = v != clockwise, newV = h == clockwise;
            tile.Flags = static_cast<uint8_t>((newH ? TileCell::kFlipH : 0) | (newV ? TileCell::kFlipV : 0) | (~tile.Flags & TileCell::kTranspose));
            return tile;
        }

        TilePattern FlipPattern(const TilePattern& pattern, bool horizontal)
        {
            TilePattern out = pattern;
            for (int32_t y = 0; y < pattern.Size.y; ++y)
                for (int32_t x = 0; x < pattern.Size.x; ++x)
                {
                    const glm::ivec2 from = horizontal ? glm::ivec2(pattern.Size.x - 1 - x, y) : glm::ivec2(x, pattern.Size.y - 1 - y);
                    out.Cells[static_cast<size_t>(y) * pattern.Size.x + x] = FlipTile(pattern.Get(from), horizontal);
                }
            return out;
        }

        TilePattern RotatePattern(const TilePattern& pattern, bool clockwise)
        {
            TilePattern out;
            out.Size = { pattern.Size.y, pattern.Size.x };
            for (int32_t y = 0; y < out.Size.y; ++y)
                for (int32_t x = 0; x < out.Size.x; ++x)
                {
                    // Clockwise with y up: (x, y) comes from (width - 1 - y, x).
                    const glm::ivec2 from = clockwise ? glm::ivec2(pattern.Size.x - 1 - y, x) : glm::ivec2(y, pattern.Size.y - 1 - x);
                    out.Cells.push_back(RotateTile(pattern.Get(from), clockwise));
                }
            return out;
        }
    }
}
