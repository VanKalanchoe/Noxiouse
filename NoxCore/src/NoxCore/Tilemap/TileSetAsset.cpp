#include "TileSetAsset.h"

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Project/Project.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <fstream>

namespace Nox
{
    namespace
    {
        constexpr int kVersion = 1;
        constexpr const char* kShapes[] = { "Square", "Isometric", "HexagonPointy", "HexagonFlat" };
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
    }

    const TileSource* TileSetData::GetSource(TileId id) const
    {
        const uint32_t source = id >> 16;
        return id != kNoTile && source < Sources.size() ? &Sources[source] : nullptr;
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

    glm::vec4 TileSetData::GetRegion(TileId id, int32_t textureWidth) const
    {
        const TileSource* source = GetSource(id);
        if (!source)
            return glm::vec4(0.0f);
        const glm::ivec2 size = glm::max(source->TileSize, glm::ivec2(1));
        const int32_t columns = source->Columns > 0 ? source->Columns
            : std::max((textureWidth - source->Margin.x + source->Separation.x) / (size.x + source->Separation.x), 1);
        const int32_t cell = static_cast<int32_t>(id & 0xFFFFu);
        const glm::ivec2 at(cell % columns, cell / columns);
        return glm::vec4(glm::vec2(source->Margin + at * (size + source->Separation)), glm::vec2(size));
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
            out << YAML::BeginMap << YAML::Key << "Name" << YAML::Value << source.Name << YAML::Key << "Texture" << YAML::Value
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
                if (info.Collision != TileCollision::None)
                    out << YAML::Key << "Collision" << YAML::Value << kCollisions[static_cast<int>(info.Collision)];
                if (!info.Polygon.empty())
                {
                    out << YAML::Key << "Polygon" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                    for (const glm::vec2& point : info.Polygon)
                        out << point.x << point.y;
                    out << YAML::EndSeq;
                }
                if (info.OneWay)
                    out << YAML::Key << "OneWay" << YAML::Value << true;
                if (info.Occluder)
                    out << YAML::Key << "Occluder" << YAML::Value << true;
                if (!info.AnimationCells.empty())
                {
                    out << YAML::Key << "Animation" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                    for (uint16_t frame : info.AnimationCells)
                        out << static_cast<int>(frame);
                    out << YAML::EndSeq << YAML::Key << "AnimationFPS" << YAML::Value << info.AnimationFPS;
                }
                if (info.Terrain >= 0)
                    out << YAML::Key << "Terrain" << YAML::Value << info.Terrain << YAML::Key << "Peering" << YAML::Value
                        << static_cast<int>(info.TerrainPeering);
                if (info.Probability != defaults.Probability)
                    out << YAML::Key << "Probability" << YAML::Value << info.Probability;
                if (info.YSortOrigin != defaults.YSortOrigin)
                    out << YAML::Key << "YSortOrigin" << YAML::Value << info.YSortOrigin;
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
            ReadInts(root["TileSize"], data.TileSize);
            for (const YAML::Node& item : root["Terrains"])
            {
                TileTerrain terrain;
                terrain.Name = item["Name"].as<std::string>("");
                terrain.Mode = ParseName(item["Mode"], kModes, TerrainMode::CornersAndSides);
                if (const YAML::Node color = item["Color"]; color && color.IsSequence() && color.size() == 4)
                    terrain.Color = { color[0].as<float>(1.0f), color[1].as<float>(1.0f), color[2].as<float>(1.0f), color[3].as<float>(1.0f) };
                data.Terrains.push_back(std::move(terrain));
            }
            for (const YAML::Node& item : root["Sources"])
            {
                TileSource source;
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
                    if (const YAML::Node polygon = tile["Polygon"]; polygon && polygon.IsSequence())
                        for (size_t i = 0; i + 1 < polygon.size(); i += 2)
                            info.Polygon.emplace_back(polygon[i].as<float>(0.0f), polygon[i + 1].as<float>(0.0f));
                    info.OneWay = tile["OneWay"].as<bool>(false);
                    info.Occluder = tile["Occluder"].as<bool>(false);
                    for (const YAML::Node& frame : tile["Animation"])
                        info.AnimationCells.push_back(static_cast<uint16_t>(frame.as<int>(0)));
                    info.AnimationFPS = tile["AnimationFPS"].as<float>(info.AnimationFPS);
                    info.Terrain = tile["Terrain"].as<int>(-1);
                    info.TerrainPeering = static_cast<uint8_t>(tile["Peering"].as<int>(0));
                    info.Probability = tile["Probability"].as<float>(1.0f);
                    info.YSortOrigin = tile["YSortOrigin"].as<float>(0.0f);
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

    bool TileSetAsset::Save(const std::filesystem::path& path, const TileSetData& data)
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out << SerializeTileSet(data);
        return static_cast<bool>(out);
    }
}
