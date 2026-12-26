// Nox.TilemapComponent's calls (NoxScriptCore/Source/InternalCallsTilemap.cs): changing and asking a tilemap's cells.
#include "ScriptBindings.h"

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Tilemap/TilemapData.h"
#include "NoxCore/Tilemap/TilemapEdit.h"

#include <Coral/Assembly.hpp>
#include <Coral/String.hpp>

#include <algorithm>
#include <cstring>

namespace Nox::ScriptBindings
{
    namespace
    {
        // Nox.TileCell
        struct ManagedTileCell
        {
            int32_t X, Y, Tile, Source, Flags;
        };
        static_assert(sizeof(ManagedTileCell) == 20, "Nox.TileCell: C# sequential layout");

        TilemapComponent* FindTilemap(uint64_t entityID, const char* call)
        {
            if (!OnMainThread(call) || !GetScene())
                return nullptr;
            Entity entity = GetScene()->GetEntityByUUID(UUID(entityID));
            if (!entity || !entity.HasComponent<TilemapComponent>())
                return nullptr;
            auto& tilemap = entity.GetComponent<TilemapComponent>();
            if (!tilemap.Data)
                tilemap.Data = std::make_shared<TilemapData>();
            return &tilemap;
        }

        // Loaded now when it is not yet: a script that builds a map in OnCreate needs its terrains there and then.
        const TileSetAsset* FindTileSet(const TilemapComponent& tilemap)
        {
            if (tilemap.TileSet == 0)
                return nullptr;
            if (const TileSetAsset* loaded = AssetManager::FindLoadedAsset<TileSetAsset>(tilemap.TileSet))
                return loaded;
            return AssetManager::GetAsset<TileSetAsset>(tilemap.TileSet).get(); // (the asset manager holds it)
        }

        TileGrid GridOf(const TilemapComponent& tilemap)
        {
            static const TileSetData kNone;
            const TileSetAsset* tileSet = FindTileSet(tilemap);
            return TileGrid(tileSet ? tileSet->Data : kNone, tilemap.CellSize, tilemap.PixelsPerUnit);
        }

        // Made from the local transforms: right in the frame the entity was made or moved too.
        glm::dmat4 WorldOf(Entity entity)
        {
            glm::dmat4 world = entity.GetComponent<TransformComponent>().GetTransform();
            while (entity.HasComponent<RelationshipComponent>())
            {
                const UUID parent = entity.GetComponent<RelationshipComponent>().Parent;
                entity = parent != 0 ? GetScene()->GetEntityByUUID(parent) : Entity{};
                if (!entity)
                    break;
                world = glm::dmat4(entity.GetComponent<TransformComponent>().GetTransform()) * world;
            }
            return world;
        }

        TileCell ToCell(int32_t tile, int32_t source, int32_t flags)
        {
            if (tile < 0 || tile > 0xFFFF || source < 0 || source > 0xFFFF || (source == 0xFFFF && tile == 0xFFFF))
                return {};
            return { MakeTileId(static_cast<uint32_t>(source), static_cast<uint32_t>(tile)), static_cast<uint8_t>(flags & 7) };
        }

        int32_t CopyText(const std::string& text, uint8_t* buffer, int32_t capacity)
        {
            if (buffer && capacity > 0)
                std::memcpy(buffer, text.data(), std::min(text.size(), static_cast<size_t>(capacity)));
            return static_cast<int32_t>(text.size());
        }

        int32_t CopyCells(const std::vector<glm::ivec2>& cells, glm::ivec2* buffer, int32_t capacity)
        {
            if (buffer && capacity > 0)
                std::copy_n(cells.begin(), std::min(cells.size(), static_cast<size_t>(capacity)), buffer);
            return static_cast<int32_t>(cells.size());
        }

        void SetCells(uint64_t entityID, const ManagedTileCell* cells, int32_t count)
        {
            if (TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.SetCells"))
                for (int32_t i = 0; i < count; ++i)
                    tilemap->Data->Set({ cells[i].X, cells[i].Y }, ToCell(cells[i].Tile, cells[i].Source, cells[i].Flags));
        }

        void GetCell(uint64_t entityID, int32_t x, int32_t y, ManagedTileCell* out)
        {
            *out = { x, y, -1, -1, 0 };
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.GetCell");
            if (!tilemap)
                return;
            if (const TileCell cell = tilemap->Data->Get({ x, y }); !cell.IsEmpty())
                *out = { x, y, static_cast<int32_t>(cell.Id & 0xFFFFu), static_cast<int32_t>(cell.Id >> 16), cell.Flags };
        }

        void Fill(uint64_t entityID, int32_t x, int32_t y, int32_t width, int32_t height, int32_t tile, int32_t source, int32_t flags)
        {
            TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.Fill");
            if (tilemap && width > 0 && height > 0)
                TilemapEdit::PaintRect(*tilemap->Data, { x, y }, { x + width - 1, y + height - 1 }, ToCell(tile, source, flags));
        }

        // tiles: width * height, the bottom row first; -1 empties a cell.
        void SetRegion(uint64_t entityID, int32_t x, int32_t y, int32_t width, int32_t height, const int32_t* tiles, int32_t source)
        {
            if (TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.SetRegion"))
                for (int32_t row = 0; row < height; ++row)
                    for (int32_t column = 0; column < width; ++column)
                        tilemap->Data->Set({ x + column, y + row }, ToCell(tiles[static_cast<size_t>(row) * width + column], source, 0));
        }

        void GetRegion(uint64_t entityID, int32_t x, int32_t y, int32_t width, int32_t height, int32_t* outTiles)
        {
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.GetRegion");
            for (int32_t row = 0; row < height; ++row)
                for (int32_t column = 0; column < width; ++column)
                {
                    const TileCell cell = tilemap ? tilemap->Data->Get({ x + column, y + row }) : TileCell{};
                    outTiles[static_cast<size_t>(row) * width + column] = cell.IsEmpty() ? -1 : static_cast<int32_t>(cell.Id & 0xFFFFu);
                }
        }

        void Clear(uint64_t entityID)
        {
            if (TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.Clear"))
                tilemap->Data->Clear();
        }

        // The terrain's number, -1 to erase; false (and why, in the log) when it cannot be painted.
        bool ResolveTerrain(const TilemapComponent& tilemap, const std::string& name, const TileSetAsset*& outTileSet, int32_t& outTerrain)
        {
            outTileSet = FindTileSet(tilemap);
            if (!outTileSet)
            {
                NOX_CORE_ERROR("[C#] TilemapComponent.SetTerrain: the tilemap has no tile set (or it could not be loaded)");
                return false;
            }
            outTerrain = name.empty() ? -1 : outTileSet->Data.FindTerrain(name);
            if (!name.empty() && !outTileSet->GetTerrainLookup().HasTiles(outTerrain))
            {
                if (outTerrain < 0)
                    NOX_CORE_ERROR("[C#] TilemapComponent.SetTerrain: the tile set has no terrain '{}'", name);
                else
                    NOX_CORE_ERROR("[C#] TilemapComponent.SetTerrain: no tile of the tile set belongs to the terrain '{}'", name);
                return false;
            }
            return true;
        }

        Coral::Bool32 SetTerrain(uint64_t entityID, Coral::String name, const glm::ivec2* cells, int32_t count, uint32_t asPath)
        {
            TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.SetTerrain");
            const TileSetAsset* tileSet = nullptr;
            int32_t terrain = -1;
            if (!tilemap || !ResolveTerrain(*tilemap, std::string(name), tileSet, terrain))
                return false;
            const std::span<const glm::ivec2> all(cells, static_cast<size_t>(std::max(count, 0)));
            if (asPath && terrain >= 0)
                return TilemapEdit::SetTerrainPath(*tilemap->Data, tileSet->Data, tileSet->GetTerrainLookup(), terrain, all);
            return TilemapEdit::SetTerrain(*tilemap->Data, GridOf(*tilemap), tileSet->GetTerrainLookup(), terrain, all);
        }

        Coral::Bool32 SetTerrainRect(uint64_t entityID, Coral::String name, int32_t x, int32_t y, int32_t width, int32_t height)
        {
            TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.SetTerrainRect");
            const TileSetAsset* tileSet = nullptr;
            int32_t terrain = -1;
            if (!tilemap || !ResolveTerrain(*tilemap, std::string(name), tileSet, terrain))
                return false;
            return width <= 0 || height <= 0
                || TilemapEdit::SetTerrainRect(*tilemap->Data, GridOf(*tilemap), tileSet->GetTerrainLookup(), terrain, { x, y },
                                               { x + width - 1, y + height - 1 });
        }

        int32_t GetTerrain(uint64_t entityID, int32_t x, int32_t y, uint8_t* buffer, int32_t capacity)
        {
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.GetTerrain");
            const TileSetAsset* tileSet = tilemap ? FindTileSet(*tilemap) : nullptr;
            const TileInfo* info = tileSet ? tileSet->Data.GetInfo(tilemap->Data->Get({ x, y }).Id) : nullptr;
            if (!info || info->Terrain < 0 || info->Terrain >= static_cast<int32_t>(tileSet->Data.Terrains.size()))
                return 0;
            return CopyText(tileSet->Data.Terrains[static_cast<size_t>(info->Terrain)].Name, buffer, capacity);
        }

        int32_t GetTileData(uint64_t entityID, int32_t x, int32_t y, Coral::String key, uint8_t* buffer, int32_t capacity)
        {
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.GetTileData");
            const TileSetAsset* tileSet = tilemap ? FindTileSet(*tilemap) : nullptr;
            const TileInfo* info = tileSet ? tileSet->Data.GetInfo(tilemap->Data->Get({ x, y }).Id) : nullptr;
            if (!info)
                return 0;
            const auto it = info->Custom.find(std::string(key));
            return it == info->Custom.end() ? 0 : CopyText(it->second, buffer, capacity);
        }

        // key "": every cell with a tile. value "": any value.
        int32_t FindCells(uint64_t entityID, Coral::String keyValue, Coral::String valueValue, glm::ivec2* buffer, int32_t capacity)
        {
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.FindCells");
            if (!tilemap)
                return 0;
            const std::string key(keyValue), value(valueValue);
            const TileSetAsset* tileSet = key.empty() ? nullptr : FindTileSet(*tilemap);
            std::vector<glm::ivec2> cells;
            tilemap->Data->ForEach([&](glm::ivec2 at, const TileCell& cell)
            {
                if (!key.empty())
                {
                    const TileInfo* info = tileSet ? tileSet->Data.GetInfo(cell.Id) : nullptr;
                    const auto it = info ? info->Custom.find(key) : std::map<std::string, std::string>::const_iterator{};
                    if (!info || it == info->Custom.end() || (!value.empty() && it->second != value))
                        return;
                }
                cells.push_back(at);
            });
            // (the chunks are in no order: rows from the bottom, so the same map gives the same list)
            std::sort(cells.begin(), cells.end(), [](glm::ivec2 a, glm::ivec2 b) { return a.y != b.y ? a.y < b.y : a.x < b.x; });
            return CopyCells(cells, buffer, capacity);
        }

        void WorldToCell(uint64_t entityID, double x, double y, glm::ivec2* out)
        {
            *out = glm::ivec2(0);
            if (const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.WorldToCell"))
            {
                const glm::dmat4 world = WorldOf(GetScene()->GetEntityByUUID(UUID(entityID)));
                const glm::dvec4 local = glm::inverse(world) * glm::dvec4(x, y, world[3].z, 1.0);
                *out = GridOf(*tilemap).LocalToCell(glm::dvec2(local));
            }
        }

        void CellToWorld(uint64_t entityID, int32_t x, int32_t y, glm::vec2* out)
        {
            *out = glm::vec2(0.0f);
            if (const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.CellToWorld"))
                *out = glm::vec2(WorldOf(GetScene()->GetEntityByUUID(UUID(entityID))) * glm::dvec4(GridOf(*tilemap).CellToLocal({ x, y }), 0.0, 1.0));
        }

        Coral::Bool32 GetUsedRect(uint64_t entityID, glm::ivec2* outMin, glm::ivec2* outMax)
        {
            *outMin = *outMax = glm::ivec2(0);
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.GetUsedRect");
            if (!tilemap || tilemap->Data->Empty())
                return false;
            return tilemap->Data->GetBounds(*outMin, *outMax);
        }

        int32_t GetNeighbors(uint64_t entityID, int32_t x, int32_t y, glm::ivec2* buffer, int32_t capacity)
        {
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.GetNeighbors");
            return tilemap ? CopyCells(GridOf(*tilemap).GetNeighbors({ x, y }), buffer, capacity) : 0;
        }

        int32_t Save(uint64_t entityID, uint8_t* buffer, int32_t capacity)
        {
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.Save");
            if (!tilemap)
                return 0;
            // (asked twice, for the length and for the text: packed once)
            static std::string s_Text;
            if (!buffer)
                s_Text = tilemap->Data->Encode();
            const int32_t size = CopyText(s_Text, buffer, capacity);
            if (buffer)
                s_Text = {};
            return size;
        }

        Coral::Bool32 Load(uint64_t entityID, const uint8_t* text, int32_t length)
        {
            TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.Load");
            if (!tilemap)
                return false;
            TilemapData loaded;
            if (!loaded.Decode(std::string_view(reinterpret_cast<const char*>(text), static_cast<size_t>(std::max(length, 0)))))
            {
                NOX_CORE_ERROR("[C#] TilemapComponent.Load: the text holds no cells this build can read; the tilemap stays as it is");
                return false;
            }
            tilemap->Data->Assign(loaded);
            return true;
        }

        Coral::Bool32 SetTileSet(uint64_t entityID, Coral::String pathValue)
        {
            TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.SetTileSet");
            if (!tilemap)
                return false;
            const std::string path(pathValue);
            const AssetHandle tileSet = path.empty() ? AssetHandle(0) : AssetManager::ResolvePath(std::filesystem::path(path), AssetType::TileSet);
            if (!path.empty() && tileSet == 0)
            {
                NOX_CORE_ERROR("[C#] TilemapComponent.SetTileSet: no tile set '{}' in the asset registry", path);
                return false;
            }
            tilemap->TileSet = tileSet;
            return true;
        }

        void GetColor(uint64_t entityID, glm::vec4* out)
        {
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.Color");
            *out = tilemap ? tilemap->Color : glm::vec4(1.0f);
        }

        void SetColor(uint64_t entityID, const glm::vec4* color)
        {
            if (TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.Color"))
                tilemap->Color = *color;
        }

        void GetCellSize(uint64_t entityID, glm::vec2* out)
        {
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.CellSize");
            *out = tilemap ? GridOf(*tilemap).CellSize : glm::vec2(0.0f);
        }

        void SetCellSize(uint64_t entityID, const glm::vec2* size)
        {
            if (TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent.CellSize"))
                tilemap->CellSize = glm::max(*size, glm::vec2(0.0f));
        }

        // Nox.TilemapComponent.Property
        enum class Property : int32_t { SortingLayer = 0, OrderInLayer, SortByY, Collision, CollisionLayer, CollisionMask };

        int64_t GetProperty(uint64_t entityID, int32_t property)
        {
            const TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent");
            if (!tilemap)
                return 0;
            switch (static_cast<Property>(property))
            {
                case Property::SortingLayer: return tilemap->SortingLayer;
                case Property::OrderInLayer: return tilemap->OrderInLayer;
                case Property::SortByY: return tilemap->YSort ? 1 : 0;
                case Property::Collision: return tilemap->Collision ? 1 : 0;
                case Property::CollisionLayer: return tilemap->CollisionLayer;
                case Property::CollisionMask: return tilemap->CollisionMask;
            }
            return 0;
        }

        void SetProperty(uint64_t entityID, int32_t property, int64_t value)
        {
            TilemapComponent* tilemap = FindTilemap(entityID, "TilemapComponent");
            if (!tilemap)
                return;
            switch (static_cast<Property>(property))
            {
                case Property::SortingLayer: tilemap->SortingLayer = static_cast<int32_t>(std::clamp<int64_t>(value, -16, 15)); break;
                case Property::OrderInLayer: tilemap->OrderInLayer = static_cast<int32_t>(value); break;
                case Property::SortByY: tilemap->YSort = value != 0; break;
                case Property::Collision: tilemap->Collision = value != 0; break;
                case Property::CollisionLayer: tilemap->CollisionLayer = static_cast<uint32_t>(value); break;
                case Property::CollisionMask: tilemap->CollisionMask = static_cast<uint32_t>(value); break;
            }
        }
    }

    void RegisterTilemaps(Coral::ManagedAssembly& assembly)
    {
        const auto add = [&](std::string_view name, auto* function)
        { assembly.AddInternalCall("Nox.InternalCallsTilemap", name, reinterpret_cast<void*>(function)); };
        add("Tilemap_SetCells", &SetCells);
        add("Tilemap_GetCell", &GetCell);
        add("Tilemap_Fill", &Fill);
        add("Tilemap_SetRegion", &SetRegion);
        add("Tilemap_GetRegion", &GetRegion);
        add("Tilemap_Clear", &Clear);
        add("Tilemap_SetTerrain", &SetTerrain);
        add("Tilemap_SetTerrainRect", &SetTerrainRect);
        add("Tilemap_GetTerrain", &GetTerrain);
        add("Tilemap_GetTileData", &GetTileData);
        add("Tilemap_FindCells", &FindCells);
        add("Tilemap_WorldToCell", &WorldToCell);
        add("Tilemap_CellToWorld", &CellToWorld);
        add("Tilemap_GetUsedRect", &GetUsedRect);
        add("Tilemap_GetNeighbors", &GetNeighbors);
        add("Tilemap_Save", &Save);
        add("Tilemap_Load", &Load);
        add("Tilemap_SetTileSet", &SetTileSet);
        add("Tilemap_GetColor", &GetColor);
        add("Tilemap_SetColor", &SetColor);
        add("Tilemap_GetCellSize", &GetCellSize);
        add("Tilemap_SetCellSize", &SetCellSize);
        add("Tilemap_GetProperty", &GetProperty);
        add("Tilemap_SetProperty", &SetProperty);
    }
}
