#pragma once
#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Asset/AssetMetadata.h"
#include "NoxCore/Core/Ref.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Nox
{
    // A tile set (.ntileset, YAML; Godot's TileSet with atlas sources): pictures cut into tiles, each tile with its collision,
    // animation, terrain and custom data. A cell of a tilemap names a tile by its id: source * 65536 + cell of that source's grid.
    using TileId = uint32_t;
    inline constexpr TileId kNoTile = 0xFFFFFFFFu;
    inline constexpr TileId MakeTileId(uint32_t source, uint32_t cell) { return (source << 16) | (cell & 0xFFFFu); }

    enum class TileShape : uint8_t { Square = 0, Isometric, HexagonPointy, HexagonFlat };
    // How the cells of an isometric / hexagonal grid are counted (Godot's TileSet.tile_layout). Stacked: x to the right, y in zigzag
    // columns; Stairs / Diamond: x and y follow the slanted sides. Diamond Up is the usual isometric one (x up-right, y up-left).
    enum class TileLayout : uint8_t { Stacked = 0, StackedOffset, StairsRight, StairsUp, DiamondRight, DiamondUp };
    enum class TileCollision : uint8_t { None = 0, Full, Polygon };

    // The eight directions around a cell, clockwise from the top. Square grids have sides N E S W and corners between them;
    // isometric ones sides NE SE SW NW and corners N E S W; hexagons six sides (pointy: NE E SE SW W NW, flat: N NE SE S SW NW).
    enum class TileDirection : uint8_t { N = 0, NE, E, SE, S, SW, W, NW };

    struct TileInfo
    {
        glm::ivec2 Size{ 1, 1 };                 // how many of the source's cells the picture covers, to the right and down
        glm::vec2 TextureOffset{ 0.0f };         // pixels, +y up: the picture's centre from the cell's centre (a tree on its foot)
        TileCollision Collision = TileCollision::None;
        std::vector<std::vector<glm::vec2>> Polygons; // Collision Polygon: simple polygons, pixels from the cell's centre, +y up
        bool OneWay = false;                     // bodies pass from below
        float Friction = 0.5f;
        float Restitution = 0.0f;
        bool Occluder = false;                   // blocks 2D lights (its collision shape, the whole cell without one)
        std::vector<uint16_t> AnimationCells;    // cells of the same source, this tile's own first; empty: does not move
        float AnimationFPS = 5.0f;
        std::vector<float> AnimationDurations;   // each frame's length in frames; missing ones are 1
        bool AnimationRandomStart = false;       // every placed tile starts somewhere else
        int32_t Terrain = -1;                    // index into TileSetData::Terrains
        // By TileDirection, what this picture expects there: its own terrain (joined), another one (a transition), -1 nothing (an edge).
        std::array<int8_t, 8> Peering{ -1, -1, -1, -1, -1, -1, -1, -1 };
        float Probability = 1.0f;                // among tiles that fit equally, and in scattered painting
        float YSortOrigin = 0.0f;                // pixels, +y up from the cell's centre
        int32_t OrderOffset = 0;                 // added to the tilemap's order in layer (Godot's z_index): roofs, tree tops
        glm::vec4 Color{ 1.0f };
        std::map<std::string, std::string> Custom;

        // The directions with its own terrain as bits (N 1, NE 2, E 4, SE 8, S 16, SW 32, W 64, NW 128).
        uint8_t GetPeeringMask() const;
        void SetPeeringMask(uint8_t mask);       // those: its own terrain, the others: nothing
        bool operator==(const TileInfo&) const = default;
    };

    // How a terrain's tiles are matched: by all eight neighbours (47 tiles), the four sides (16), or the four corners (16).
    enum class TerrainMode : uint8_t { CornersAndSides = 0, Sides, Corners };
    struct TileTerrain
    {
        std::string Name;
        glm::vec4 Color{ 1.0f };
        TerrainMode Mode = TerrainMode::CornersAndSides;
    };

    struct TileSource
    {
        uint16_t Id = 0; // the upper half of its tiles' ids; stays when other sources are removed (TileSetData::AddSource)
        std::string Name;
        AssetHandle Texture = 0;
        glm::ivec2 TileSize{ 16, 16 };
        glm::ivec2 Margin{ 0, 0 };
        glm::ivec2 Separation{ 0, 0 };
        int32_t Columns = 0; // of the grid; 0: from the texture's width (set it: a texture made wider would renumber the tiles)
        std::unordered_map<uint16_t, TileInfo> Tiles; // those with anything set
    };

    struct TileSetData
    {
        TileShape Shape = TileShape::Square;
        TileLayout Layout = TileLayout::Stacked; // (square grids have only one)
        glm::ivec2 TileSize{ 16, 16 }; // the grid's cell in pixels (a source's pictures may be larger: trees)
        std::vector<TileSource> Sources;
        std::vector<TileTerrain> Terrains;

        const TileSource* GetSource(TileId id) const;
        TileSource* FindSource(uint32_t sourceId);
        TileSource& AddSource(std::string name = {}); // with an id no other source has
        const TileInfo* GetInfo(TileId id) const;     // null: a plain tile
        int32_t FindTerrain(std::string_view name) const;
        // The columns of a source's grid; textureWidth is only used when the source does not say.
        static int32_t GetColumns(const TileSource& source, int32_t textureWidth);
        // The tile's rectangle in its source's texture, pixels from the top left (all its cells of a larger tile).
        glm::vec4 GetRegion(TileId id, int32_t textureWidth) const;
        // The cell of the source an animated tile shows at that time. phase 0..1: where in the animation it starts.
        static uint16_t GetAnimationCell(const TileInfo& info, uint16_t cell, double seconds, float phase = 0.0f);
        void CollectTextures(std::vector<AssetHandle>& out) const;
    };

    std::string SerializeTileSet(const TileSetData& data);
    bool DeserializeTileSet(std::string_view text, TileSetData& out, std::string* error = nullptr);

    class TerrainLookup; // TileTerrain.h

    class TileSetAsset : public Asset
    {
    public:
        TileSetData Data;
        uint64_t Version = 1; // raised by every edit: tilemaps rebuild what they cached

        // The terrains' pictures by what surrounds them, made again after Version changed. Main thread.
        const TerrainLookup& GetTerrainLookup() const;

        static AssetType GetStaticType() { return AssetType::TileSet; }
        AssetType GetType() const override { return GetStaticType(); }

        static Ref<TileSetAsset> Import(AssetHandle handle, const AssetMetadata& metadata);
        // Written beside the file first: a failed save leaves the old one.
        static bool Save(const std::filesystem::path& path, const TileSetData& data);

    private:
        mutable std::shared_ptr<const TerrainLookup> m_TerrainLookup;
        mutable uint64_t m_TerrainLookupVersion = 0;
    };
}
