#include "TileSetAsset.h"
#include "TileTerrain.h"

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Project/Project.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace Nox
{
    namespace
    {
        constexpr int kVersion = 1;
        constexpr const char* kShapes[] = { "Square", "Isometric", "HexagonPointy", "HexagonFlat" };
        constexpr const char* kLayouts[] = { "Stacked", "StackedOffset", "StairsRight", "StairsUp", "DiamondRight", "DiamondUp" };
        constexpr const char* kCollisions[] = { "None", "Full", "Polygon" };
        constexpr const char* kModes[] = { "CornersAndSides", "Sides", "Corners" };

        template <typename E, size_t N>
        E ParseName(const YAML::Node& node, const char* const (&names)[N], E fallback)
        {
            const std::string text = node ? node.as<std::string>("") : std::string();
            for (size_t i = 0; i < N; ++i)
                if (text == names[i])
                    return static_cast<E>(i);
            return fallback;
        }

        void EmitInts(YAML::Emitter& out, const char* key, glm::ivec2 v)
        {
            out << YAML::Key << key << YAML::Value << YAML::Flow << YAML::BeginSeq << v.x << v.y << YAML::EndSeq;
        }

        void ReadInts(const YAML::Node& node, glm::ivec2& v)
        {
            if (node && node.IsSequence() && node.size() == 2)
                v = { node[0].as<int>(v.x), node[1].as<int>(v.y) };
        }

        void ReadColor(const YAML::Node& node, glm::vec4& color)
        {
            if (node && node.IsSequence() && node.size() == 4)
                color = { node[0].as<float>(1.0f), node[1].as<float>(1.0f), node[2].as<float>(1.0f), node[3].as<float>(1.0f) };
        }

        std::vector<glm::vec2> ReadPolygon(const YAML::Node& node)
        {
            std::vector<glm::vec2> polygon;
            if (node && node.IsSequence())
                for (size_t i = 0; i + 1 < node.size(); i += 2)
                    polygon.emplace_back(node[i].as<float>(0.0f), node[i + 1].as<float>(0.0f));
            return polygon;
        }
    }

    uint8_t TileInfo::GetPeeringMask() const
    {
        uint8_t mask = 0;
        for (size_t d = 0; d < Peering.size(); ++d)
            if (Terrain >= 0 && Peering[d] == Terrain)
                mask |= static_cast<uint8_t>(1u << d);
        return mask;
    }

    void TileInfo::SetPeeringMask(uint8_t mask)
    {
        for (size_t d = 0; d < Peering.size(); ++d)
            Peering[d] = (mask >> d & 1) ? static_cast<int8_t>(Terrain) : static_cast<int8_t>(-1);
    }

    const TileSource* TileSetData::GetSource(TileId id) const
    {
        if (id == kNoTile)
            return nullptr;
        const uint32_t source = id >> 16;
        if (source < Sources.size() && Sources[source].Id == source) // (their ids are their places until one is removed)
            return &Sources[source];
        for (const TileSource& candidate : Sources)
            if (candidate.Id == source)
                return &candidate;
        return nullptr;
    }

    TileSource* TileSetData::FindSource(uint32_t sourceId)
    {
        return sourceId > 0xFFFFu ? nullptr : const_cast<TileSource*>(GetSource(MakeTileId(sourceId, 0)));
    }

    TileSource& TileSetData::AddSource(std::string name)
    {
        // Above every id in use: tiles of a removed source never turn into the new one's.
        uint32_t id = 0;
        for (const TileSource& source : Sources)
            id = std::max(id, source.Id + 1u);
        TileSource& source = Sources.emplace_back();
        source.Id = static_cast<uint16_t>(std::min(id, 0xFFFEu));
        source.Name = std::move(name);
        source.TileSize = TileSize;
        return source;
    }

    const TileInfo* TileSetData::GetInfo(TileId id) const
    {
        const TileSource* source = GetSource(id);
        if (!source)
            return nullptr;
        const auto it = source->Tiles.find(static_cast<uint16_t>(id & 0xFFFFu));
        return it == source->Tiles.end() ? nullptr : &it->second;
    }

    int32_t TileSetData::FindTerrain(std::string_view name) const
    {
        for (size_t i = 0; i < Terrains.size(); ++i)
            if (Terrains[i].Name == name)
                return static_cast<int32_t>(i);
        return -1;
    }

    int32_t TileSetData::GetColumns(const TileSource& source, int32_t textureWidth)
    {
        if (source.Columns > 0)
            return source.Columns;
        const int32_t step = std::max(source.TileSize.x + source.Separation.x, 1);
        return std::max((textureWidth - source.Margin.x + source.Separation.x) / step, 1);
    }

    glm::vec4 TileSetData::GetRegion(TileId id, int32_t textureWidth) const
    {
        const TileSource* source = GetSource(id);
        if (!source)
            return glm::vec4(0.0f);
        const glm::ivec2 size = glm::max(source->TileSize, glm::ivec2(1));
        const int32_t columns = GetColumns(*source, textureWidth);
        const int32_t cell = static_cast<int32_t>(id & 0xFFFFu);
        const glm::ivec2 at(cell % columns, cell / columns);
        const TileInfo* info = GetInfo(id);
        const glm::ivec2 cells = info ? glm::max(info->Size, glm::ivec2(1)) : glm::ivec2(1);
        return glm::vec4(glm::vec2(source->Margin + at * (size + source->Separation)),
                         glm::vec2(cells * size + (cells - 1) * source->Separation));
    }

    uint16_t TileSetData::GetAnimationCell(const TileInfo& info, uint16_t cell, double seconds, float phase)
    {
        if (info.AnimationCells.size() < 2 || info.AnimationFPS <= 0.0f)
            return info.AnimationCells.empty() ? cell : info.AnimationCells.front();
        const auto length = [&](size_t frame)
        { return frame < info.AnimationDurations.size() ? std::max(static_cast<double>(info.AnimationDurations[frame]), 0.0) : 1.0; };
        double total = 0.0;
        for (size_t i = 0; i < info.AnimationCells.size(); ++i)
            total += length(i);
        if (total <= 0.0)
            return info.AnimationCells.front();
        double at = std::fmod(seconds * info.AnimationFPS + phase * total, total);
        if (at < 0.0)
            at += total;
        for (size_t i = 0; i < info.AnimationCells.size(); ++i)
        {
            if (at < length(i))
                return info.AnimationCells[i];
            at -= length(i);
        }
        return info.AnimationCells.back();
    }

    void TileSetData::CollectTextures(std::vector<AssetHandle>& out) const
    {
        for (const TileSource& source : Sources)
            if (source.Texture != 0)
                out.push_back(source.Texture);
    }

    std::string SerializeTileSet(const TileSetData& data)
    {
        const TileInfo defaults;
        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << "TileSet" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "Version" << YAML::Value << kVersion;
        out << YAML::Key << "Shape" << YAML::Value << kShapes[static_cast<int>(data.Shape)];
        if (data.Layout != TileLayout::Stacked)
            out << YAML::Key << "Layout" << YAML::Value << kLayouts[static_cast<int>(data.Layout)];
        EmitInts(out, "TileSize", data.TileSize);
        out << YAML::Key << "Terrains" << YAML::Value << YAML::BeginSeq;
        for (const TileTerrain& terrain : data.Terrains)
        {
            out << YAML::BeginMap << YAML::Key << "Name" << YAML::Value << terrain.Name << YAML::Key << "Mode" << YAML::Value
                << kModes[static_cast<int>(terrain.Mode)] << YAML::Key << "Color" << YAML::Value << YAML::Flow << YAML::BeginSeq
                << terrain.Color.r << terrain.Color.g << terrain.Color.b << terrain.Color.a << YAML::EndSeq << YAML::EndMap;
        }
        out << YAML::EndSeq;
        out << YAML::Key << "Sources" << YAML::Value << YAML::BeginSeq;
        for (const TileSource& source : data.Sources)
        {
            out << YAML::BeginMap << YAML::Key << "Id" << YAML::Value << static_cast<int>(source.Id) << YAML::Key << "Name" << YAML::Value << source.Name << YAML::Key << "Texture" << YAML::Value
                << static_cast<uint64_t>(source.Texture);
            EmitInts(out, "TileSize", source.TileSize);
            EmitInts(out, "Margin", source.Margin);
            EmitInts(out, "Separation", source.Separation);
            out << YAML::Key << "Columns" << YAML::Value << source.Columns;
            out << YAML::Key << "Tiles" << YAML::Value << YAML::BeginSeq;
            std::vector<uint16_t> cells;
            for (const auto& [cell, info] : source.Tiles)
                cells.push_back(cell);
            std::sort(cells.begin(), cells.end());
            for (uint16_t cell : cells)
            {
                const TileInfo& info = source.Tiles.at(cell);
                out << YAML::BeginMap << YAML::Key << "Cell" << YAML::Value << static_cast<int>(cell);
                if (info.Size != defaults.Size)
                    EmitInts(out, "Size", info.Size);
                if (info.TextureOffset != defaults.TextureOffset)
                    out << YAML::Key << "TextureOffset" << YAML::Value << YAML::Flow << YAML::BeginSeq << info.TextureOffset.x
                        << info.TextureOffset.y << YAML::EndSeq;
                if (info.Collision != TileCollision::None)
                    out << YAML::Key << "Collision" << YAML::Value << kCollisions[static_cast<int>(info.Collision)];
                if (!info.Polygons.empty())
                {
                    out << YAML::Key << "Polygons" << YAML::Value << YAML::BeginSeq;
                    for (const std::vector<glm::vec2>& polygon : info.Polygons)
                    {
                        out << YAML::Flow << YAML::BeginSeq;
                        for (const glm::vec2& point : polygon)
                            out << point.x << point.y;
                        out << YAML::EndSeq;
                    }
                    out << YAML::EndSeq;
                }
                if (info.OneWay)
                    out << YAML::Key << "OneWay" << YAML::Value << true;
                if (info.Friction != defaults.Friction)
                    out << YAML::Key << "Friction" << YAML::Value << info.Friction;
                if (info.Restitution != defaults.Restitution)
                    out << YAML::Key << "Restitution" << YAML::Value << info.Restitution;
                if (info.Occluder)
                    out << YAML::Key << "Occluder" << YAML::Value << true;
                if (!info.AnimationCells.empty())
                {
                    out << YAML::Key << "Animation" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                    for (uint16_t frame : info.AnimationCells)
                        out << static_cast<int>(frame);
                    out << YAML::EndSeq << YAML::Key << "AnimationFPS" << YAML::Value << info.AnimationFPS;
                    if (!info.AnimationDurations.empty())
                    {
                        out << YAML::Key << "AnimationDurations" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                        for (float duration : info.AnimationDurations)
                            out << duration;
                        out << YAML::EndSeq;
                    }
                    if (info.AnimationRandomStart)
                        out << YAML::Key << "AnimationRandomStart" << YAML::Value << true;
                }
                if (info.Terrain >= 0)
                {
                    out << YAML::Key << "Terrain" << YAML::Value << info.Terrain << YAML::Key << "Peering" << YAML::Value << YAML::Flow
                        << YAML::BeginSeq;
                    for (int8_t terrain : info.Peering)
                        out << static_cast<int>(terrain);
                    out << YAML::EndSeq;
                }
                if (info.Probability != defaults.Probability)
                    out << YAML::Key << "Probability" << YAML::Value << info.Probability;
                if (info.YSortOrigin != defaults.YSortOrigin)
                    out << YAML::Key << "YSortOrigin" << YAML::Value << info.YSortOrigin;
                if (info.OrderOffset != defaults.OrderOffset)
                    out << YAML::Key << "OrderOffset" << YAML::Value << info.OrderOffset;
                if (info.Color != defaults.Color)
                    out << YAML::Key << "Color" << YAML::Value << YAML::Flow << YAML::BeginSeq << info.Color.r << info.Color.g << info.Color.b
                        << info.Color.a << YAML::EndSeq;
                if (!info.Custom.empty())
                {
                    out << YAML::Key << "Custom" << YAML::Value << YAML::BeginMap;
                    for (const auto& [key, value] : info.Custom)
                        out << YAML::Key << key << YAML::Value << YAML::DoubleQuoted << value;
                    out << YAML::EndMap;
                }
                out << YAML::EndMap;
            }
            out << YAML::EndSeq << YAML::EndMap;
        }
        out << YAML::EndSeq << YAML::EndMap << YAML::EndMap;
        return std::string(out.c_str()) + "\n";
    }

    bool DeserializeTileSet(std::string_view text, TileSetData& out, std::string* error)
    {
        try
        {
            const YAML::Node document = YAML::Load(std::string(text));
            const YAML::Node root = document["TileSet"];
            if (!root || !root.IsMap())
            {
                if (error)
                    *error = "not a tile set file (no 'TileSet:' at the top)";
                return false;
            }
            if (const int version = root["Version"].as<int>(kVersion); version > kVersion)
            {
                if (error)
                    *error = "version " + std::to_string(version) + " is newer than this Nox reads (" + std::to_string(kVersion) + ")";
                return false;
            }
            TileSetData data;
            data.Shape = ParseName(root["Shape"], kShapes, TileShape::Square);
            data.Layout = ParseName(root["Layout"], kLayouts, TileLayout::Stacked);
            ReadInts(root["TileSize"], data.TileSize);
            for (const YAML::Node& item : root["Terrains"])
            {
                TileTerrain terrain;
                terrain.Name = item["Name"].as<std::string>("");
                terrain.Mode = ParseName(item["Mode"], kModes, TerrainMode::CornersAndSides);
                ReadColor(item["Color"], terrain.Color);
                data.Terrains.push_back(std::move(terrain));
            }
            for (const YAML::Node& item : root["Sources"])
            {
                TileSource source;
                source.Id = static_cast<uint16_t>(item["Id"].as<int>(static_cast<int>(data.Sources.size())));
                source.TileSize = data.TileSize;
                source.Name = item["Name"].as<std::string>("");
                source.Texture = item["Texture"].as<uint64_t>(0);
                ReadInts(item["TileSize"], source.TileSize);
                ReadInts(item["Margin"], source.Margin);
                ReadInts(item["Separation"], source.Separation);
                source.Columns = item["Columns"].as<int>(0);
                for (const YAML::Node& tile : item["Tiles"])
                {
                    TileInfo info;
                    info.Collision = ParseName(tile["Collision"], kCollisions, TileCollision::None);
                    ReadInts(tile["Size"], info.Size);
                    if (const YAML::Node offset = tile["TextureOffset"]; offset && offset.IsSequence() && offset.size() == 2)
                        info.TextureOffset = { offset[0].as<float>(0.0f), offset[1].as<float>(0.0f) };
                    for (const YAML::Node& polygon : tile["Polygons"])
                        info.Polygons.push_back(ReadPolygon(polygon));
                    info.Friction = tile["Friction"].as<float>(info.Friction);
                    info.Restitution = tile["Restitution"].as<float>(info.Restitution);
                    info.OneWay = tile["OneWay"].as<bool>(false);
                    info.Occluder = tile["Occluder"].as<bool>(false);
                    for (const YAML::Node& frame : tile["Animation"])
                        info.AnimationCells.push_back(static_cast<uint16_t>(frame.as<int>(0)));
                    info.AnimationFPS = tile["AnimationFPS"].as<float>(info.AnimationFPS);
                    for (const YAML::Node& duration : tile["AnimationDurations"])
                        info.AnimationDurations.push_back(duration.as<float>(1.0f));
                    info.AnimationRandomStart = tile["AnimationRandomStart"].as<bool>(false);
                    info.Terrain = tile["Terrain"].as<int>(-1);
                    if (const YAML::Node peering = tile["Peering"]; peering && peering.IsSequence())
                    {
                        for (size_t d = 0; d < info.Peering.size() && d < peering.size(); ++d)
                            info.Peering[d] = static_cast<int8_t>(peering[d].as<int>(-1));
                    }
                    else if (peering) // bits: written by hand or by a generator script
                        info.SetPeeringMask(static_cast<uint8_t>(peering.as<int>(0)));
                    info.Probability = tile["Probability"].as<float>(1.0f);
                    info.YSortOrigin = tile["YSortOrigin"].as<float>(0.0f);
                    info.OrderOffset = tile["OrderOffset"].as<int>(0);
                    ReadColor(tile["Color"], info.Color);
                    if (const YAML::Node custom = tile["Custom"]; custom && custom.IsMap())
                        for (const auto& pair : custom)
                            info.Custom[pair.first.as<std::string>()] = pair.second.as<std::string>("");
                    source.Tiles[static_cast<uint16_t>(tile["Cell"].as<int>(0))] = std::move(info);
                }
                data.Sources.push_back(std::move(source));
            }
            out = std::move(data);
            return true;
        }
        catch (const YAML::Exception& exception)
        {
            if (error)
                *error = exception.what();
            return false;
        }
    }

    Ref<TileSetAsset> TileSetAsset::Import(AssetHandle handle, const AssetMetadata& metadata)
    {
        std::string text;
        if (!VFS::ReadText(Project::GetActiveAssetDirectory() / metadata.FilePath, text))
        {
            NOX_CORE_ERROR("Tile set {} could not be read", metadata.FilePath.generic_string());
            return {};
        }
        Ref<TileSetAsset> asset = CreateRef<TileSetAsset>();
        std::string error;
        if (!DeserializeTileSet(text, asset->Data, &error))
        {
            NOX_CORE_ERROR("Tile set {}: {}", metadata.FilePath.generic_string(), error);
            return {};
        }
        asset->Handle = handle;
        return asset;
    }

    const TerrainLookup& TileSetAsset::GetTerrainLookup() const
    {
        if (!m_TerrainLookup || m_TerrainLookupVersion != Version)
        {
            m_TerrainLookup = std::make_shared<TerrainLookup>(Data);
            m_TerrainLookupVersion = Version;
        }
        return *m_TerrainLookup;
    }

    bool TileSetAsset::Save(const std::filesystem::path& path, const TileSetData& data)
    {
        std::filesystem::path temporary = path;
        temporary += ".tmp";
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            if (!out)
                return false;
            out << SerializeTileSet(data);
            out.flush();
            if (!out)
                return false;
        }
        std::error_code error;
        std::filesystem::rename(temporary, path, error); // replaces the old one
        if (error)
        {
            NOX_CORE_ERROR("Tile set {} could not be saved: {}", path.generic_string(), error.message());
            std::filesystem::remove(temporary, error);
            return false;
        }
        return true;
    }
}
