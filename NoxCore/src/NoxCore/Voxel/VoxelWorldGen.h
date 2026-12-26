#pragma once
// A world generator as people write it (docs/plans/Voxel_World_Generator_Plan_2026-12.md): the data of a World Generator asset (.nvoxgen,
// YAML) -- the land's colours, its biomes with their share of the world, what grows in them (MagicaVoxel models scattered by the seed),
// rivers and water, landmarks (a house), caves and hidden ores. Everything is in metres and names; VoxelBiomeTerrain turns it into voxels.
//
// The whole of it except the ores is the public layer (every machine generates it alike); the ores are the secret layer (Voxel_Plan §3b).

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Nox::Voxel
{
    struct VoxelGenMaterial
    {
        std::string Name;
        std::string Color = "#808080"; // sRGB, as a colour picker shows it
        float Roughness = 0.9f;
        float Metallic = 0.0f;
        float Emission = 0.0f;         // the colour's own light (0: none)
        float Hardness = 1.0f;
        std::string FootstepSurface;
        bool operator==(const VoxelGenMaterial&) const = default;
    };

    // Palette colours written as numbers and ranges ("1-4, 9"): a flag for each index 0 .. 255. False on anything else than numbers
    // 1 .. 255 (`error` says what).
    bool ParseColorNumbers(const std::string& text, std::array<bool, 256>& colors, std::string& error);

    // Models spread over a biome's ground: trees, flowers, stones.
    struct VoxelScatterLayer
    {
        std::string Name;
        std::vector<std::string> Models; // .vox files, relative to the project's asset folder; one is picked for each place
        float Density = 1.0f;            // how many on 100 m2
        float Clumping = 0.0f;           // 0: even; 1: in groups with bare ground between them (the average stays Density)
        float ClumpSize = 20.0f;         // metres: how far apart the groups are
        float MaxSlope = 1.0f;           // the steepest ground it grows on (rise / run: 1 is 45 degrees)
        float MinHeight = 0.2f;          // metres above the water (above 0 without water) of the ground it grows on
        float MaxHeight = 1000.0f;
        float LandmarkClearance = 0.0f;  // metres kept free around a landmark
        int32_t Sink = 0;                // voxels the model goes into the ground
        bool FollowGround = false;       // every voxel column of the model stands on the ground below it (grass on a slope)
        bool OnWater = false;            // lies on the water instead of the ground (water lilies)
        bool Solid = true;               // off: characters and bodies pass through it (grass, flowers)
        // The models' palette colours that are leaves ("1-4, 9": MagicaVoxel's numbers, 1 .. 255; empty: none). Leaves hold nothing up: a
        // tree cut through falls although its crown touches the next one, and falling pieces go through leaves.
        std::string LeafColors;
        bool operator==(const VoxelScatterLayer&) const = default;
    };

    struct VoxelBiome
    {
        std::string Name;
        std::string Color = "#808080";    // on the generator's map
        float Share = 1.0f;               // of the world, against the other biomes' shares

        // The land: BaseHeight + Height x noise (-1 .. 1).
        float BaseHeight = 4.0f;          // metres
        float Height = 6.0f;              // metres
        float HillSize = 80.0f;           // metres from one hill to the next
        int32_t Detail = 4;               // octaves: finer bumps on the hills
        float DetailStrength = 0.4f;      // how much each finer octave keeps
        bool Ridges = false;              // sharp mountain ridges instead of round hills
        std::string HeightTree;           // a FastNoise2 node tree instead (its Node Editor's encoded text)
        float TerraceHeight = 0.0f;       // metres of one step (0: no terraces)
        float TerraceAmount = 0.0f;       // 0 .. 1: how much of the land is terraced (in patches)

        // The ground: names of the generator's materials.
        std::vector<std::string> Surface; // colours in soft patches, from low to high noise
        float PatchSize = 5.0f;           // metres
        std::vector<std::string> Soil;    // mixed voxel by voxel
        float SoilDepth = 1.0f;           // metres
        std::vector<std::string> Rock;    // the first below everything; the others mixed in where it shows
        float RockLayer = 0.0f;           // metres: the rocks as flat layers this thick instead (a canyon's bands)
        float CliffSlope = 1.6f;          // ground steeper than this shows its rock
        std::vector<std::string> Shore;   // along the water; empty: the surface goes down to it
        float ShoreHeight = 0.3f;         // metres above the water

        std::vector<VoxelScatterLayer> Scatter;
        bool operator==(const VoxelBiome&) const = default;
    };

    // One model on ground levelled for it: a house, a ruin.
    struct VoxelLandmark
    {
        std::string Name;
        std::vector<std::string> Models;
        std::string Biome;                // only in this one; empty: anywhere
        float Spacing = 200.0f;           // metres: at most one in each square of this size
        float Chance = 0.5f;              // that a square has one
        float FlatRadius = 6.0f;          // metres of level ground around its middle
        float BlendRadius = 14.0f;        // metres: from here on the land is as it was
        float MinAboveWater = 1.0f;       // metres: the level ground is raised to this
        int32_t Sink = 0;                 // voxels the model goes into the ground
        int32_t Turn = -1;                // quarter turns; -1: by the seed
        bool AtStart = false;             // one stands at (StartX, StartZ), whatever the seed
        float StartX = 0.0f, StartZ = 0.0f; // metres from the world's origin
        bool operator==(const VoxelLandmark&) const = default;
    };

    struct VoxelGenOre
    {
        std::string Name;
        std::string Material;
        float Size = 4.0f;        // metres: a pocket's scale
        float Threshold = 0.75f;  // rarer towards 1
        float MinHeight = -512.0f;
        float MaxHeight = 0.0f;
        bool operator==(const VoxelGenOre&) const = default;
    };

    struct VoxelWorldGen
    {
        // Raised whenever the rules of the generation change.
        uint32_t Version = 1;
        std::vector<VoxelGenMaterial> Materials;

        float BiomeSize = 220.0f;  // metres: about how wide one biome's area is
        float BiomeBlend = 45.0f;  // metres: how wide the land changes from one to the next
        float BorderWarp = 40.0f;  // metres: how much the borders wind
        std::string StartBiome;    // the biome at the world's origin; empty: by the seed

        bool Water = true;
        float WaterLevel = 0.0f;   // metres
        float RiverSpacing = 0.0f; // metres from one river to the next (0: no rivers)
        float RiverWidth = 6.0f;   // metres
        float RiverDepth = 1.5f;   // metres
        float RiverBank = 14.0f;   // metres from the river's edge to where the land is as it was

        float CaveAmount = 0.35f;  // 0: no caves .. 1: many
        float CaveTopDepth = 4.0f; // metres: caves stay at least this far below the surface

        std::vector<VoxelBiome> Biomes;
        std::vector<VoxelLandmark> Landmarks;
        std::vector<VoxelGenOre> Ores; // the secret layer

        // What a new asset starts with: woods, meadows and rocky hills in plain colours, with rivers; models are added by hand.
        static VoxelWorldGen Starter();

        std::string Serialize() const;
        static bool Deserialize(const std::string& text, VoxelWorldGen& out, std::string& error);
        // Every model file it names, each once, in the order they are named (what a packaged game takes along).
        std::vector<std::string> ModelFiles() const;
        bool operator==(const VoxelWorldGen&) const = default;
    };
}
