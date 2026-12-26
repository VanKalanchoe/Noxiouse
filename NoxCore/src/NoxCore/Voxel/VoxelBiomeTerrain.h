#pragma once
// A World Generator's data (VoxelWorldGen) as terrain: which biome lies where, the land's height, the ground's colours, and the models
// that stand on it. VoxelGenerator hands its columns and chunks to one of these when it was made from a World Generator asset.
//
// Every answer depends on the settings, the seed and the position alone -- never on which chunk asked or in what order -- so every machine
// makes the same world, a tree across a chunk border is whole, and chunks can be made on any thread. Sources of chance: FastNoise2 (strict
// floating point: every SIMD level alike) and integer hashes; the arithmetic between them is + - * / and square roots only.

#include "VoxelGenerator.h"
#include "VoxelWorldGen.h"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Nox::Vox
{
    struct Scene;
}

namespace Nox::Voxel
{
    // A model turned one of four ways, its palette mapped to voxel materials.
    struct VoxelStampModel
    {
        glm::ivec3 Size{ 0 };
        glm::ivec3 Pivot{ 0 };             // the middle of its lowest voxels: a tree's trunk
        std::vector<MaterialId> Voxels;    // x fastest, then y, then z
        std::vector<int16_t> Low, High;    // per (x, z): the lowest and highest voxel (Low > High: none)
        std::vector<glm::ivec3> Wood;      // of a plant with leaves: its voxels that are none (its trunk and branches)
        MaterialId At(const glm::ivec3& v) const
        {
            return glm::any(glm::lessThan(v, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(v, Size))
                       ? Air : Voxels[v.x + Size.x * (v.y + static_cast<size_t>(Size.y) * v.z)];
        }
    };

    // A plant standing in the world as the generator put it there.
    struct VoxelPlant
    {
        const VoxelStampModel* Model = nullptr;
        glm::ivec3 Corner{ 0 }; // world voxels
    };

    // What the terrain adds to a column's heights.
    struct VoxelColumnContent
    {
        struct Placement
        {
            const VoxelStampModel* Model = nullptr;
            glm::ivec3 Corner{ 0 };        // world voxels: the model's corner (FollowGround: y counts from the ground of each column)
            bool FollowGround = false;
            bool Replace = false;          // a landmark's: over the terrain; others only fill air
        };
        std::vector<MaterialId> Top;       // per (x, z): the topmost voxel's material
        std::vector<uint8_t> Biome;
        std::vector<uint8_t> Cliff;        // 1: steep, its rock shows
        std::vector<Placement> Placements; // in the order they are put in
    };

    class VoxelBiomeTerrain
    {
    public:
        // Reads a model file named by the settings; false with `error` when it cannot.
        using ModelReader = std::function<bool(const std::string& file, Vox::Scene& out, std::string& error)>;

        // Adds the settings' and the models' materials to `table` (in a fixed order: the same ids on every machine).
        VoxelBiomeTerrain(const VoxelWorldGen& settings, float voxelSize, int32_t seed, VoxelMaterialTable& table, const ModelReader& reader,
                          SimdLevel simd = SimdLevel::Best);
        ~VoxelBiomeTerrain();

        const VoxelWorldGen& Settings() const { return m_Settings; }
        // What makes it unusable (no biome, a name that is no material); empty when nothing does.
        const std::string& Error() const { return m_Error; }
        // What was left out (a model that could not be read), one a line.
        const std::string& Warning() const { return m_Warning; }
        // Over the settings and the models' contents.
        uint64_t Hash() const { return m_Hash; }

        ColumnHeights Column(int32_t chunkX, int32_t chunkZ) const;
        void Generate(const glm::ivec3& chunk, const ColumnHeights& column, bool secretLayer, VoxelChunk& out) const;
        void FarCells(const glm::ivec2& low, int32_t cell, int32_t count, std::vector<VoxelFarCell>& out) const; // VoxelGenerator::FarCells

        // Places of the land (world voxels), for the generator's map: heights (metres) and the biome of each (an index into Settings().Biomes).
        // `strongest`: the biome with the largest part there (the borders as lines); `biomes`: whose ground it is (mixed voxel by voxel).
        void Sample(const std::vector<glm::ivec2>& voxels, std::vector<float>& heights, std::vector<uint8_t>& biomes, std::vector<uint8_t>* strongest = nullptr) const;
        // The landmarks that stand in a box of the world (world voxels, both corners included), for the map.
        struct LandmarkPlace
        {
            size_t Kind = 0; // an index into Settings().Landmarks
            glm::ivec2 Voxel{ 0 };
        };
        std::vector<LandmarkPlace> LandmarksIn(glm::ivec2 low, glm::ivec2 high) const;
        // The plants with leaves (Leaf Colors) whose models reach into a box of the world (world voxels, both corners included), in the order
        // they were put in: where two overlap, the first one's voxel is in the world.
        std::vector<VoxelPlant> PlantsIn(glm::ivec2 low, glm::ivec2 high) const;
        // A biome's ground colour (linear) (its surface colours' average), for the map.
        glm::vec3 GroundColor(size_t biome) const { return m_GroundColors[biome]; }

        // How far each biome pushes its borders out, in biome sizes, so that it covers its share of the world. Every biome with a share has
        // as many areas as the others; a larger share makes them larger. So another share moves borders and never swaps whole areas.
        static std::vector<double> BiomeReach(const std::vector<float>& shares);
        // The shares after the borders between `from` and `to` moved `cells` biome sizes into `from`; the others keep theirs.
        static std::vector<float> MoveBorder(std::vector<float> shares, size_t from, size_t to, double cells);

    private:
        struct Nodes;
        struct Region;
        struct Points;
        struct Layer
        {
            std::vector<std::array<VoxelStampModel, 4>> Models;
            int32_t Radius = 0; // voxels: how far a model reaches from its place
            int32_t Cell = 8;   // voxels: one place is tried in each square of this size
            float Chance = 0.0f;
            // From far away: how much of the ground it hides, some of the colours seen from above, and how tall it is (voxels).
            float Cover = 0.0f;
            std::vector<MaterialId> CoverTops;
            int32_t Tall = 0;
            bool Leafy = false; // some of its colours are leaves
        };
        struct BiomeData
        {
            std::vector<MaterialId> Surface, Soil, Rock, Shore;
            int32_t SoilVoxels = 1;
            int32_t RockLayerVoxels = 0;
            std::vector<Layer> Layers;
        };

        void AddSites(Region& region, glm::ivec2 low, glm::ivec2 high) const; // world voxels, both included
        Region MakeRegion(glm::ivec2 low, glm::ivec2 high) const;
        // The land at each of the places (any order, any number: each answer is its own).
        void Evaluate(const Region& region, const std::vector<glm::ivec2>& voxels, Points& out) const;
        // A biome's layer of models that reach into a box of the world (world voxels, both corners included), appended to `out`.
        void PlaceLayer(const Region& region, size_t biome, size_t layer, glm::ivec2 low, glm::ivec2 high, std::vector<VoxelColumnContent::Placement>& out) const;
        MaterialId RockAt(const BiomeData& biome, int32_t x, int32_t y, int32_t z, bool showing) const;

        VoxelWorldGen m_Settings;
        float m_VoxelSize = 0.1f;
        int32_t m_Seed = 0;
        std::unique_ptr<Nodes> m_Nodes;
        std::vector<BiomeData> m_Biomes;
        std::vector<Layer> m_Landmarks;
        std::vector<MaterialId> m_OreMaterials;
        std::vector<glm::vec3> m_GroundColors;
        int32_t m_StartBiome = -1;
        std::vector<uint8_t> m_Shared; // the biomes with a share
        std::vector<double> m_BiomeReach; // metres, per biome
        int32_t m_Reach = 0;       // voxels: the farthest any model reaches
        std::string m_Error, m_Warning;
        uint64_t m_Hash = 0;
    };
}
