#pragma once
#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Asset/AssetMetadata.h"
#include "NoxCore/Core/Ref.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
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
    enum class TileCollision : uint8_t { None = 0, Full, Polygon };

    struct TileInfo
    {
        TileCollision Collision = TileCollision::None;
        std::vector<glm::vec2> Polygon; // pixels from the tile's centre, +y up
        bool OneWay = false;
        bool Occluder = false;          // blocks 2D lights (its collision shape, the whole tile without one)
        std::vector<uint16_t> AnimationCells; // cells of the same source, this tile's own first; empty: does not move
        float AnimationFPS = 5.0f;
        int32_t Terrain = -1;           // index into TileSetData::Terrains
        uint8_t TerrainPeering = 0;     // the neighbours of the same terrain this picture is for: N 1, NE 2, E 4, SE 8, S 16, SW 32, W 64, NW 128
        float Probability = 1.0f;       // among tiles that fit equally
        float YSortOrigin = 0.0f;       // pixels, +y up from the tile's centre
        std::map<std::string, std::string> Custom;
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
        std::string Name;
        AssetHandle Texture = 0;
        glm::ivec2 TileSize{ 16, 16 };
        glm::ivec2 Margin{ 0, 0 };
        glm::ivec2 Separation{ 0, 0 };
        int32_t Columns = 0; // 0: from the texture's width
        std::unordered_map<uint16_t, TileInfo> Tiles; // those with anything set
    };

    struct TileSetData
    {
        TileShape Shape = TileShape::Square;
        glm::ivec2 TileSize{ 16, 16 }; // the grid's cell in pixels (a source's pictures may be larger: trees)
        std::vector<TileSource> Sources;
        std::vector<TileTerrain> Terrains;

        const TileSource* GetSource(TileId id) const;
        const TileInfo* GetInfo(TileId id) const; // null: a plain tile
        int32_t FindTerrain(std::string_view name) const;
        // The tile's rectangle in its source's texture, pixels from the top left.
        glm::vec4 GetRegion(TileId id, int32_t textureWidth) const;
        void CollectTextures(std::vector<AssetHandle>& out) const;
    };

    std::string SerializeTileSet(const TileSetData& data);
    bool DeserializeTileSet(std::string_view text, TileSetData& out, std::string* error = nullptr);

    class TileSetAsset : public Asset
    {
    public:
        TileSetData Data;
        uint64_t Version = 1; // raised by every edit: tilemaps rebuild what they cached

        static AssetType GetStaticType() { return AssetType::TileSet; }
        AssetType GetType() const override { return GetStaticType(); }

        static Ref<TileSetAsset> Import(AssetHandle handle, const AssetMetadata& metadata);
        static bool Save(const std::filesystem::path& path, const TileSetData& data);
    };
}
