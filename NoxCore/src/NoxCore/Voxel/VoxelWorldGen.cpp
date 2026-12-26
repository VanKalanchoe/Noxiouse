#include "VoxelWorldGen.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace Nox::Voxel
{
    namespace
    {
        // Each type's fields named once: read and written by the same list.
        template<typename A> void Fields(A& a, VoxelGenMaterial& v)
        {
            a("Name", v.Name); a("Color", v.Color); a("Roughness", v.Roughness); a("Metallic", v.Metallic); a("Emission", v.Emission);
            a("Hardness", v.Hardness); a("FootstepSurface", v.FootstepSurface);
        }
        template<typename A> void Fields(A& a, VoxelScatterLayer& v)
        {
            a("Name", v.Name); a("Models", v.Models); a("Density", v.Density); a("Clumping", v.Clumping); a("ClumpSize", v.ClumpSize);
            a("MaxSlope", v.MaxSlope); a("MinHeight", v.MinHeight); a("MaxHeight", v.MaxHeight); a("LandmarkClearance", v.LandmarkClearance);
            a("Sink", v.Sink); a("FollowGround", v.FollowGround); a("OnWater", v.OnWater); a("Solid", v.Solid); a.NonEmpty("LeafColors", v.LeafColors);
        }
        template<typename A> void Fields(A& a, VoxelBiome& v)
        {
            a("Name", v.Name); a("Color", v.Color); a("Share", v.Share);
            a("BaseHeight", v.BaseHeight); a("Height", v.Height); a("HillSize", v.HillSize); a("Detail", v.Detail); a("DetailStrength", v.DetailStrength);
            a("Ridges", v.Ridges); a("HeightTree", v.HeightTree); a("TerraceHeight", v.TerraceHeight); a("TerraceAmount", v.TerraceAmount);
            a("Surface", v.Surface); a("PatchSize", v.PatchSize); a("Soil", v.Soil); a("SoilDepth", v.SoilDepth); a("Rock", v.Rock);
            a("RockLayer", v.RockLayer); a("CliffSlope", v.CliffSlope); a("Shore", v.Shore); a("ShoreHeight", v.ShoreHeight);
            a("Scatter", v.Scatter);
        }
        template<typename A> void Fields(A& a, VoxelLandmark& v)
        {
            a("Name", v.Name); a("Models", v.Models); a("Biome", v.Biome); a("Spacing", v.Spacing); a("Chance", v.Chance);
            a("FlatRadius", v.FlatRadius); a("BlendRadius", v.BlendRadius); a("MinAboveWater", v.MinAboveWater); a("Sink", v.Sink); a("Turn", v.Turn);
            a("AtStart", v.AtStart); a("StartX", v.StartX); a("StartZ", v.StartZ);
        }
        template<typename A> void Fields(A& a, VoxelGenOre& v)
        {
            a("Name", v.Name); a("Material", v.Material); a("Size", v.Size); a("Threshold", v.Threshold); a("MinHeight", v.MinHeight);
            a("MaxHeight", v.MaxHeight);
        }
        template<typename A> void Fields(A& a, VoxelWorldGen& v)
        {
            a("Version", v.Version); a("BiomeSize", v.BiomeSize); a("BiomeBlend", v.BiomeBlend); a("BorderWarp", v.BorderWarp); a("StartBiome", v.StartBiome);
            a("Water", v.Water); a("WaterLevel", v.WaterLevel); a("RiverSpacing", v.RiverSpacing); a("RiverWidth", v.RiverWidth);
            a("RiverDepth", v.RiverDepth); a("RiverBank", v.RiverBank); a("CaveAmount", v.CaveAmount); a("CaveTopDepth", v.CaveTopDepth);
            a("Materials", v.Materials); a("Biomes", v.Biomes); a("Landmarks", v.Landmarks); a("Ores", v.Ores);
        }

        template<typename T> struct IsList : std::false_type {};
        template<typename T> struct IsList<std::vector<T>> : std::true_type { using Item = T; };

        struct Writer
        {
            YAML::Emitter& Out;
            // (written only when set: a generator without it keeps its text, and with it the hash the saved edits of its worlds carry)
            void NonEmpty(const char* key, std::string& value)
            {
                if (!value.empty())
                    (*this)(key, value);
            }
            template<typename T> void operator()(const char* key, T& value)
            {
                Out << YAML::Key << key << YAML::Value;
                if constexpr (!IsList<T>::value)
                    Out << value;
                else if constexpr (std::is_same_v<T, std::vector<std::string>>)
                    Out << YAML::Flow << value;
                else
                {
                    Out << YAML::BeginSeq;
                    for (auto& item : value)
                    {
                        Out << YAML::BeginMap;
                        Fields(*this, item);
                        Out << YAML::EndMap;
                    }
                    Out << YAML::EndSeq;
                }
            }
        };

        // A field that is not there keeps its default; one that cannot be read is an error (never quietly the default).
        struct Reader
        {
            YAML::Node Node;
            void NonEmpty(const char* key, std::string& value) { (*this)(key, value); }
            template<typename T> void operator()(const char* key, T& value)
            {
                const YAML::Node node = std::as_const(Node)[key]; // (const: a missing key is not added)
                if (!node || node.IsNull())
                    return;
                try
                {
                    if constexpr (!IsList<T>::value || std::is_same_v<T, std::vector<std::string>>)
                        value = node.template as<T>();
                }
                catch (const YAML::Exception&)
                {
                    throw std::runtime_error(std::string("'") + key + "' (line " + std::to_string(node.Mark().line + 1) + ") cannot be read");
                }
                if constexpr (IsList<T>::value && !std::is_same_v<T, std::vector<std::string>>)
                {
                    if (!node.IsSequence())
                        throw std::runtime_error(std::string("'") + key + "' (line " + std::to_string(node.Mark().line + 1) + ") must be a list");
                    value.clear();
                    for (const YAML::Node& item : node)
                    {
                        Reader inner{ item };
                        Fields(inner, value.emplace_back());
                    }
                }
            }
        };
    }

    bool ParseColorNumbers(const std::string& text, std::array<bool, 256>& colors, std::string& error)
    {
        colors.fill(false);
        size_t at = 0;
        auto skipSpaces = [&]() { while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) ++at; };
        auto number = [&](int& value)
        {
            skipSpaces();
            const size_t first = at;
            value = 0;
            while (at < text.size() && text[at] >= '0' && text[at] <= '9' && at - first < 4)
                value = value * 10 + (text[at++] - '0');
            skipSpaces();
            return at > first && value >= 1 && value <= 255;
        };
        skipSpaces();
        while (at < text.size())
        {
            int from = 0, to = 0;
            bool good = number(from);
            to = from;
            if (good && at < text.size() && text[at] == '-')
            {
                ++at;
                good = number(to) && to >= from;
            }
            if (!good || (at < text.size() && text[at] != ','))
            {
                error = "'" + text + "' is not a list of colour numbers from 1 to 255 (like 1-4, 9)";
                colors.fill(false);
                return false;
            }
            for (int index = from; index <= to; ++index)
                colors[static_cast<size_t>(index)] = true;
            if (at < text.size())
                ++at; // (the comma)
            skipSpaces();
        }
        return true;
    }

    VoxelWorldGen VoxelWorldGen::Starter()
    {
        VoxelWorldGen gen;
        auto material = [&](const char* name, const char* color, const char* steps, float hardness = 1.0f)
        {
            gen.Materials.push_back({ .Name = name, .Color = color, .Hardness = hardness, .FootstepSurface = steps });
        };
        material("Grass", "#7f9a3e", "Grass");
        material("Light Grass", "#9bb04c", "Grass");
        material("Dry Grass", "#c2b45a", "Grass");
        material("Moss", "#5d7a3a", "Grass");
        material("Soil", "#8a5a3a", "Dirt");
        material("Dark Soil", "#744a30", "Dirt");
        material("Stone", "#8b8f96", "Stone", 3.0f);
        material("Slate", "#757982", "Stone", 3.0f);
        material("Sand", "#e6cf98", "Sand");
        gen.RiverSpacing = 260.0f;
        VoxelBiome woods;
        woods.Name = "Woods";
        woods.Color = "#5f9e46";
        woods.Share = 45.0f;
        woods.Surface = { "Grass", "Moss", "Light Grass" };
        woods.Soil = { "Soil", "Dark Soil" };
        woods.Rock = { "Stone", "Slate" };
        woods.Shore = { "Sand" };
        VoxelBiome meadow = woods;
        meadow.Name = "Meadow";
        meadow.Color = "#e0bb3f";
        meadow.Share = 35.0f;
        meadow.BaseHeight = 3.0f;
        meadow.Height = 2.5f;
        meadow.HillSize = 110.0f;
        meadow.Surface = { "Light Grass", "Dry Grass" };
        VoxelBiome hills = woods;
        hills.Name = "Hills";
        hills.Color = "#8b8f96";
        hills.Share = 20.0f;
        hills.BaseHeight = 14.0f;
        hills.Height = 13.0f;
        hills.CliffSlope = 1.2f;
        gen.Biomes = { woods, meadow, hills };
        gen.StartBiome = "Woods";
        return gen;
    }

    std::string VoxelWorldGen::Serialize() const
    {
        YAML::Emitter out;
        out.SetFloatPrecision(7);
        out << YAML::BeginMap << YAML::Key << "WorldGenerator" << YAML::Value << YAML::BeginMap;
        Writer writer{ out };
        VoxelWorldGen copy = *this; // (the field lists take their fields to change)
        Fields(writer, copy);
        out << YAML::EndMap << YAML::EndMap;
        return std::string(out.c_str()) + "\n";
    }

    bool VoxelWorldGen::Deserialize(const std::string& text, VoxelWorldGen& out, std::string& error)
    {
        try
        {
            const YAML::Node root = YAML::Load(text);
            const YAML::Node node = root.IsMap() ? root["WorldGenerator"] : YAML::Node();
            if (!node || !node.IsMap())
            {
                error = "not a world generator (no WorldGenerator in it)";
                return false;
            }
            VoxelWorldGen gen;
            Reader reader{ node };
            Fields(reader, gen);
            out = std::move(gen);
            return true;
        }
        catch (const std::exception& e)
        {
            error = e.what();
            return false;
        }
    }

    std::vector<std::string> VoxelWorldGen::ModelFiles() const
    {
        std::vector<std::string> files;
        auto add = [&files](const std::vector<std::string>& models)
        {
            for (const std::string& model : models)
                if (!model.empty() && std::find(files.begin(), files.end(), model) == files.end())
                    files.push_back(model);
        };
        for (const VoxelLandmark& landmark : Landmarks)
            add(landmark.Models);
        for (const VoxelBiome& biome : Biomes)
            for (const VoxelScatterLayer& layer : biome.Scatter)
                add(layer.Models);
        return files;
    }
}
