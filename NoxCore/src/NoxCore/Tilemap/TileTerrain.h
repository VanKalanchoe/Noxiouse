#pragma once
#include "TileGrid.h"
#include "TilemapData.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace Nox
{
    // What is around a cell, by TileDirection: a terrain's index, -1 none.
    using TerrainNeighbors = std::array<int8_t, 8>;

    // Finds a terrain's picture for its surroundings (Godot's terrains): the exact one, or when the tile set has none the closest.
    // Missing sides weigh far more than corners, corners far more than which other terrain is beside it. Main thread.
    class TerrainLookup
    {
    public:
        explicit TerrainLookup(const TileSetData& tileSet);

        int32_t GetTerrainCount() const { return static_cast<int32_t>(m_Terrains.size()); }
        bool HasTiles(int32_t terrain) const;
        // The terrain of a placed tile, -1 none.
        int32_t GetTerrain(TileId id) const;
        // The best tile. Among equal ones: `current` when it is one of them (a picture picked by hand stays), otherwise by their
        // Probability and `seed` (the same cell always gets the same one). kNoTile: the terrain has no tiles.
        TileId Pick(int32_t terrain, const TerrainNeighbors& around, uint32_t seed, TileId current = kNoTile) const;
        // True when a tile for exactly these surroundings exists (the tile set editor's completeness check).
        bool HasExact(int32_t terrain, const TerrainNeighbors& around) const;

    private:
        struct Candidate
        {
            TileId Id = kNoTile;
            TerrainNeighbors Peering{};
            float Probability = 1.0f;
        };
        struct Best
        {
            int32_t Cost = 0;
            std::vector<uint32_t> Candidates; // indices into Terrain::Candidates
            float TotalProbability = 0.0f;
        };
        struct Terrain
        {
            TerrainMode Mode = TerrainMode::CornersAndSides;
            std::vector<Candidate> Candidates;
            mutable std::unordered_map<uint64_t, Best> Known; // surroundings solved so far
        };
        // What matters of the surroundings in the terrain's mode; the rest is kIgnored.
        TerrainNeighbors Normalize(int32_t terrain, const TerrainNeighbors& around, bool authored) const;
        const Best& Solve(int32_t terrain, const TerrainNeighbors& around) const;

        TileGrid m_Grid;
        std::vector<Terrain> m_Terrains;
        std::unordered_map<uint32_t, std::vector<int8_t>> m_TileTerrains; // by source id: each cell's terrain
    };
}
