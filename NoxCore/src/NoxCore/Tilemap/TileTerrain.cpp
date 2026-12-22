#include "TileTerrain.h"

#include <algorithm>
#include <climits>

namespace Nox
{
    namespace
    {
        constexpr int8_t kIgnored = -2;  // does not matter in this mode
        // An edge drawn where the terrain goes on is worse than none drawn where it ends, by a hair: ties are decided, not random.
        constexpr int32_t kSideMissing = 100, kSideExtra = 101, kCornerMissing = 10, kCornerExtra = 11;

        uint64_t KeyOf(const TerrainNeighbors& around)
        {
            uint64_t key = 0;
            for (int8_t terrain : around)
                key = key << 8 | static_cast<uint8_t>(terrain);
            return key;
        }

        // The cells that meet at a corner besides the cell itself, as directions. False: that direction is no corner.
        bool CornerCells(TileShape shape, int corner, int (&cells)[3], int& count)
        {
            const auto set = [&](int a, int b, int c = -1)
            {
                cells[0] = a;
                cells[1] = b;
                cells[2] = c;
                count = c < 0 ? 2 : 3;
                return true;
            };
            enum { N, NE, E, SE, S, SW, W, NW };
            switch (shape)
            {
                case TileShape::Square:
                    return (corner & 1) != 0 && set(corner - 1, (corner + 1) & 7, corner);
                case TileShape::Isometric:
                    return (corner & 1) == 0 && set((corner + 7) & 7, corner + 1, corner);
                case TileShape::HexagonPointy:
                    switch (corner)
                    {
                        case N: return set(NW, NE);
                        case NE: return set(NE, E);
                        case SE: return set(E, SE);
                        case S: return set(SE, SW);
                        case SW: return set(SW, W);
                        case NW: return set(W, NW);
                        default: return false;
                    }
                case TileShape::HexagonFlat:
                    switch (corner)
                    {
                        case NE: return set(N, NE);
                        case E: return set(NE, SE);
                        case SE: return set(SE, S);
                        case SW: return set(S, SW);
                        case W: return set(SW, NW);
                        case NW: return set(NW, N);
                        default: return false;
                    }
            }
            return false;
        }
    }

    TerrainLookup::TerrainLookup(const TileSetData& tileSet)
        : m_Grid(tileSet.Shape, tileSet.Layout, glm::vec2(1.0f)), m_Terrains(tileSet.Terrains.size())
    {
        for (size_t i = 0; i < m_Terrains.size(); ++i)
            m_Terrains[i].Mode = tileSet.Terrains[i].Mode;
        for (const TileSource& source : tileSet.Sources)
        {
            std::vector<int8_t>& terrains = m_TileTerrains[source.Id];
            for (const auto& [cell, info] : source.Tiles)
            {
                if (info.Terrain < 0 || info.Terrain >= static_cast<int32_t>(m_Terrains.size()) || info.Terrain > INT8_MAX)
                    continue;
                if (terrains.size() <= cell)
                    terrains.resize(static_cast<size_t>(cell) + 1, -1);
                terrains[cell] = static_cast<int8_t>(info.Terrain);
                m_Terrains[static_cast<size_t>(info.Terrain)].Candidates.push_back(
                    { MakeTileId(source.Id, cell), Normalize(info.Terrain, info.Peering, true), std::max(info.Probability, 0.0f) });
            }
        }
        // (the tiles come from a hash map: the choice among equal ones must not depend on its order)
        for (Terrain& terrain : m_Terrains)
            std::sort(terrain.Candidates.begin(), terrain.Candidates.end(), [](const Candidate& a, const Candidate& b) { return a.Id < b.Id; });
    }

    bool TerrainLookup::HasTiles(int32_t terrain) const
    {
        return terrain >= 0 && terrain < GetTerrainCount() && !m_Terrains[static_cast<size_t>(terrain)].Candidates.empty();
    }

    int32_t TerrainLookup::GetTerrain(TileId id) const
    {
        if (id == kNoTile)
            return -1;
        const auto it = m_TileTerrains.find(id >> 16);
        const size_t cell = id & 0xFFFFu;
        return it == m_TileTerrains.end() || cell >= it->second.size() ? -1 : it->second[cell];
    }

    TerrainNeighbors TerrainLookup::Normalize(int32_t terrain, const TerrainNeighbors& around, bool authored) const
    {
        const auto own = static_cast<int8_t>(terrain);
        const TerrainMode mode = m_Terrains[static_cast<size_t>(terrain)].Mode;
        const uint8_t sides = m_Grid.GetSideMask();
        TerrainNeighbors out;
        out.fill(kIgnored);
        if (mode != TerrainMode::Corners)
            for (int d = 0; d < 8; ++d)
                if (sides >> d & 1)
                    out[d] = around[d];
        const bool hexagon = m_Grid.Shape == TileShape::HexagonPointy || m_Grid.Shape == TileShape::HexagonFlat;
        if (mode == TerrainMode::Sides || (hexagon && mode == TerrainMode::CornersAndSides))
            return out; // (a hexagon's sides say everything: only cells that share a side meet at its corners)
        for (int d = 0; d < 8; ++d)
        {
            int cells[3], count = 0;
            if (!CornerCells(m_Grid.Shape, d, cells, count))
                continue;
            if (mode == TerrainMode::CornersAndSides)
            {
                // The cell across the corner shows only when both sides beside it are joined.
                if (around[cells[0]] == own && around[cells[1]] == own)
                    out[d] = around[d];
            }
            else if (authored)
                out[d] = around[d];
            else
            {
                // Inside only when every cell at the corner has the terrain; otherwise what is there, the one across first.
                out[d] = own;
                for (int i = 0; i < count; ++i)
                    if (around[cells[i]] != own && (out[d] == own || out[d] < 0 || (i == 2 && around[cells[i]] >= 0)))
                        out[d] = around[cells[i]];
            }
        }
        return out;
    }

    const TerrainLookup::Best& TerrainLookup::Solve(int32_t terrain, const TerrainNeighbors& around) const
    {
        const Terrain& data = m_Terrains[static_cast<size_t>(terrain)];
        const TerrainNeighbors wanted = Normalize(terrain, around, false);
        auto [it, added] = data.Known.try_emplace(KeyOf(wanted));
        Best& best = it->second;
        if (!added)
            return best;
        const auto own = static_cast<int8_t>(terrain);
        const uint8_t sides = data.Mode == TerrainMode::Corners ? 0 : m_Grid.GetSideMask();
        best.Cost = INT_MAX;
        for (uint32_t i = 0; i < data.Candidates.size(); ++i)
        {
            int32_t cost = 0;
            for (int d = 0; d < 8; ++d)
            {
                const int8_t want = wanted[d], has = data.Candidates[i].Peering[d];
                if (want == has || want == kIgnored || has == kIgnored)
                    continue;
                const bool side = (sides >> d & 1) != 0;
                if (want == own)
                    cost += side ? kSideExtra : kCornerExtra;
                else if (has == own)
                    cost += side ? kSideMissing : kCornerMissing;
                else
                    cost += has < 0 ? 1 : want < 0 ? 2 : 3; // an edge either way, towards another terrain than drawn
            }
            if (cost > best.Cost)
                continue;
            if (cost < best.Cost)
            {
                best.Cost = cost;
                best.Candidates.clear();
                best.TotalProbability = 0.0f;
            }
            best.Candidates.push_back(i);
            best.TotalProbability += data.Candidates[i].Probability;
        }
        return best;
    }

    TileId TerrainLookup::Pick(int32_t terrain, const TerrainNeighbors& around, uint32_t seed, TileId current) const
    {
        if (!HasTiles(terrain))
            return kNoTile;
        const Best& best = Solve(terrain, around);
        const std::vector<Candidate>& candidates = m_Terrains[static_cast<size_t>(terrain)].Candidates;
        if (best.Candidates.size() == 1)
            return candidates[best.Candidates.front()].Id;
        for (uint32_t index : best.Candidates)
            if (candidates[index].Id == current)
                return current;
        if (best.TotalProbability <= 0.0f)
            return candidates[best.Candidates.front()].Id;
        // (a cheap mix: neighbouring cells' seeds are alike)
        uint32_t hash = seed * 0x9E3779B1u;
        hash = (hash ^ hash >> 15) * 0x85EBCA77u;
        hash = (hash ^ hash >> 13) * 0xC2B2AE3Du;
        hash ^= hash >> 16;
        float at = static_cast<float>(hash >> 8) / static_cast<float>(1u << 24) * best.TotalProbability;
        for (uint32_t index : best.Candidates)
        {
            at -= candidates[index].Probability;
            if (at < 0.0f)
                return candidates[index].Id;
        }
        return candidates[best.Candidates.back()].Id;
    }

    bool TerrainLookup::HasExact(int32_t terrain, const TerrainNeighbors& around) const
    {
        return HasTiles(terrain) && Solve(terrain, around).Cost == 0;
    }
}
