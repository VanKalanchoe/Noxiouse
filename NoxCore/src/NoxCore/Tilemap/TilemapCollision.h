#pragma once
#include "TileGrid.h"
#include "TilemapData.h"

#include <cstdint>
#include <vector>

namespace Nox
{
    // The colliders of one chunk of a tilemap, made from its tiles' shapes (no Box2D here: SceneTilemap.cpp turns them into shapes).
    // Sides between two solid tiles vanish, also across chunks, and what is left is joined into long outlines: a body slides over a
    // floor of a hundred tiles as over one piece. Points are in the tilemap's local space (world units).
    struct TileCollisionMesh
    {
        struct Material
        {
            float Friction = 0.5f;
            float Restitution = 0.0f;
            bool operator==(const Material&) const = default;
        };

        // Edges with the free side on their right (counter-clockwise around solid tiles). OneWay: only the edges that face up.
        struct Outline
        {
            std::vector<glm::vec2> Points;
            std::vector<uint16_t> Materials; // one per edge, into TileCollisionMesh::Materials
            bool Loop = false;
            glm::vec2 Before{ 0.0f }; // open ones: the points the outline goes on to (in the next chunk, around the corner)
            glm::vec2 After{ 0.0f };
            bool OneWay = false;
        };

        // The solid area in convex pieces, tiles joined into rectangles where they can be: for "what is at this point".
        struct Solid
        {
            std::vector<glm::vec2> Points; // counter-clockwise, 3..8
            uint16_t Material = 0;
        };

        std::vector<Material> Materials;
        std::vector<Outline> Outlines;
        std::vector<Solid> Solids;

        bool Empty() const { return Outlines.empty() && Solids.empty(); }
    };

    TileCollisionMesh BuildTileCollision(const TilemapData& data, const TileSetData& tileSet, const TileGrid& grid, glm::ivec2 chunk);

    // The tile's collision polygons as placed (turned by its flags): pixels from the cell's centre, +y up. Empty: no collision.
    std::vector<std::vector<glm::vec2>> GetTilePolygons(const TileSetData& tileSet, const TileInfo& info, uint8_t flags);

    // The edges of the chunk's light-blocking tiles, joined the same way: (x0, y0, x1, y1), local.
    std::vector<glm::vec4> BuildTileOccluders(const TilemapData& data, const TileSetData& tileSet, const TileGrid& grid, glm::ivec2 chunk);
}
