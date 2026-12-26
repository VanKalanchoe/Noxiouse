#include "VoxelBiomeTerrain.h"

#include "VoxReader.h"
#include "VoxelMaterialTable.h"
#include "VoxelStamp.h"

#include <FastNoise/FastNoise.h>
#include <xxhash.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <mutex>
#include <tuple>

namespace Nox::Voxel
{
    namespace
    {
        // Offsets of the seed: each thing decided by chance has its own.
        enum Salt : uint32_t
        {
            SaltWarpX = 0x3c6ef372, SaltWarpZ = 0xa54ff53a, SaltBiome = 0x510e527f, SaltHeight = 0x9b05688c, SaltTerrace = 0x1f83d9ab,
            SaltRiver = 0x5be0cd19, SaltPatch = 0x243f6a88, SaltDither = 0x85a308d3, SaltSoil = 0x13198a2e, SaltRock = 0x03707344,
            SaltScatter = 0xa4093822, SaltClump = 0x299f31d0, SaltLandmark = 0x082efa98, SaltCave = 0x1b873593, SaltOre = 0x68e31da4
        };
        constexpr int32_t Pad = 8;          // voxels around a column whose heights it knows (slopes, models that follow the ground)
        constexpr int32_t SlopeReach = 3;   // voxels to each side
        constexpr int32_t ShowDepth = 12;   // voxels below the soil whose rock is mixed (deeper: one rock, so its bricks stay uniform)
        constexpr int32_t MaxModelAxis = 256;

        uint32_t Mix(uint32_t h)
        {
            h ^= h >> 16; h *= 0x85ebca6bu; h ^= h >> 13; h *= 0xc2b2ae35u; h ^= h >> 16;
            return h;
        }
        uint32_t Hash3(uint32_t seed, int32_t x, int32_t y, int32_t z)
        {
            uint32_t h = seed;
            for (const int32_t v : { x, y, z })
                h = (Mix(h ^ static_cast<uint32_t>(v)) + 0x9e3779b9u) * 0x9e3779b1u;
            return Mix(h);
        }
        double Unit(uint32_t h) { return static_cast<double>(h >> 8) * (1.0 / 16777216.0); } // [0, 1)
        double Smooth(double t) { t = std::clamp(t, 0.0, 1.0); return t * t * (3.0 - 2.0 * t); }
        int32_t FloorToInt(double v) { return static_cast<int32_t>(std::floor(v)); }

        FastSIMD::FeatureSet FeatureSetOf(SimdLevel level)
        {
            switch (level)
            {
            case SimdLevel::Scalar: return FastSIMD::FeatureSet::SCALAR;
            case SimdLevel::SSE2: return FastSIMD::FeatureSet::SSE2;
            case SimdLevel::SSE41: return FastSIMD::FeatureSet::SSE41;
            case SimdLevel::AVX2: return FastSIMD::FeatureSet::AVX2;
            case SimdLevel::AVX512: return FastSIMD::FeatureSet::AVX512;
            case SimdLevel::Best: break;
            }
            return FastSIMD::FeatureSet::Max;
        }

        bool ParseColor(const std::string& text, glm::vec3& linear)
        {
            if (text.size() != 7 || text[0] != '#' || text.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
                return false;
            const uint32_t rgb = static_cast<uint32_t>(std::strtoul(text.c_str() + 1, nullptr, 16));
            for (int i = 0; i < 3; ++i)
            {
                const float c = static_cast<float>((rgb >> (16 - 8 * i)) & 255u) / 255.0f;
                linear[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
            }
            return true;
        }
    }

    struct VoxelBiomeTerrain::Nodes
    {
        using Node = FastNoise::SmartNode<>;
        FastSIMD::FeatureSet Level = FastSIMD::FeatureSet::Max;
        Node WarpX, WarpZ, River, Terrace, Cave;
        std::vector<Node> Height, Patch;
        std::vector<std::vector<Node>> Clump;
        std::vector<Node> Ore;

        Node Simplex(float scale) const
        {
            auto node = FastNoise::New<FastNoise::SuperSimplex>(Level);
            if (!node)
                return {};
            node->SetScale(std::max(scale, 0.01f));
            return node;
        }
        Node Fractal(float scale, int32_t octaves, float gain, bool ridged = false) const
        {
            const Node source = Simplex(scale);
            if (!source || octaves <= 1)
                return source;
            auto set = [&](auto fractal) -> Node
            {
                if (!fractal)
                    return {};
                fractal->SetSource(source);
                fractal->SetOctaveCount(std::clamp(octaves, 2, 10));
                fractal->SetGain(gain);
                fractal->SetLacunarity(2.0f);
                return fractal;
            };
            return ridged ? set(FastNoise::New<FastNoise::FractalRidged>(Level)) : set(FastNoise::New<FastNoise::FractalFBm>(Level));
        }
    };

    // The biome areas and landmarks that can touch a box of the world.
    struct VoxelBiomeTerrain::Region
    {
        struct Site
        {
            double X = 0.0, Z = 0.0; // metres
            double Reach = 0.0;      // metres
            uint8_t Biome = 0;
        };
        struct Landmark
        {
            size_t Kind = 0;
            glm::ivec2 Voxel{ 0 };
            double X = 0.0, Z = 0.0; // metres
            double Height = 0.0;     // metres, its level ground
            const VoxelStampModel* Model = nullptr;
            glm::ivec3 Corner{ 0 };  // world voxels
        };
        std::vector<Site> Sites;
        std::vector<Landmark> Landmarks;
    };

    struct VoxelBiomeTerrain::Points
    {
        std::vector<float> Height; // metres
        std::vector<uint8_t> Biome, Strongest;
    };

    // ---- The biomes' shares --------------------------------------------------------------------------------------------------------

    namespace
    {
        // A square of a world that repeats, for measuring shares: how far each of its points is from the nearest area of each biome.
        constexpr int32_t ShareCells = 40, SharePoints = 72;

        std::shared_ptr<const std::vector<float>> ShareDistances(size_t kinds)
        {
            static std::mutex mutex;
            static std::map<size_t, std::shared_ptr<const std::vector<float>>> known;
            const std::scoped_lock lock(mutex);
            std::shared_ptr<const std::vector<float>>& entry = known[kinds];
            if (entry)
                return entry;
            struct Area { double X, Z; };
            std::vector<std::vector<Area>> areas(kinds);
            // (The areas shared out evenly in a shuffled order: no biome gets more of them by chance.)
            std::vector<std::pair<uint32_t, int32_t>> order;
            for (int32_t i = 0; i < ShareCells * ShareCells; ++i)
                order.push_back({ Hash3(SaltBiome, i, 5, 0), i });
            std::sort(order.begin(), order.end());
            for (size_t i = 0; i < order.size(); ++i)
            {
                const int32_t x = order[i].second % ShareCells, z = order[i].second / ShareCells;
                areas[i % kinds].push_back({ x + (Unit(Hash3(SaltBiome, x, 6, z)) - 0.5) * 0.7, z + (Unit(Hash3(SaltBiome, x, 7, z)) - 0.5) * 0.7 });
            }
            auto distances = std::make_shared<std::vector<float>>(kinds * SharePoints * SharePoints);
            for (int32_t p = 0; p < SharePoints * SharePoints; ++p)
            {
                const double px = (p % SharePoints + 0.5) * ShareCells / SharePoints, pz = (p / SharePoints + 0.5) * ShareCells / SharePoints;
                for (size_t b = 0; b < kinds; ++b)
                {
                    double nearest = std::numeric_limits<double>::max();
                    for (const Area& area : areas[b])
                    {
                        double dx = std::abs(area.X - px), dz = std::abs(area.Z - pz);
                        dx = std::min(dx, ShareCells - dx);
                        dz = std::min(dz, ShareCells - dz);
                        nearest = std::min(nearest, dx * dx + dz * dz);
                    }
                    (*distances)[p * kinds + b] = static_cast<float>(std::sqrt(nearest));
                }
            }
            entry = distances;
            return entry;
        }
    }

    // `known`: where to start (the reaches of nearly the same shares).
    static std::vector<double> SolveReach(const std::vector<float>& shares, const std::vector<double>* known)
    {
        std::vector<double> reach(shares.size(), 0.0);
        std::vector<size_t> used;
        double total = 0.0;
        for (size_t b = 0; b < shares.size(); ++b)
            if (shares[b] > 0.0f)
            {
                used.push_back(b);
                total += shares[b];
            }
        const size_t kinds = used.size();
        if (kinds < 2 || kinds > 255)
            return reach;
        const std::shared_ptr<const std::vector<float>> distances = ShareDistances(kinds);
        constexpr int32_t Points = SharePoints * SharePoints;
        std::vector<double> own(kinds, 0.0);
        for (size_t b = 0; known && b < kinds; ++b)
            own[b] = (*known)[used[b]];
        std::vector<int32_t> count(kinds);
        // Too small a part: further out; too large: further in -- by the difference of the areas' widths, until each has its share.
        for (int32_t round = 0; round < 300; ++round)
        {
            std::fill(count.begin(), count.end(), 0);
            for (int32_t p = 0; p < Points; ++p)
            {
                const float* const point = distances->data() + p * kinds;
                size_t best = 0;
                for (size_t b = 1; b < kinds; ++b)
                    if (point[b] - own[b] < point[best] - own[best])
                        best = b;
                ++count[best];
            }
            double worst = 0.0, sum = 0.0;
            for (size_t b = 0; b < kinds; ++b)
            {
                const double wanted = shares[used[b]] / total, now = static_cast<double>(count[b]) / Points;
                worst = std::max(worst, std::abs(wanted - now));
                own[b] += (std::sqrt(wanted) - std::sqrt(now)) * (round < 100 ? 0.6 : 0.15);
                sum += own[b];
            }
            for (double& value : own)
                value -= sum / static_cast<double>(kinds);
            if (worst < 0.0008)
                break;
        }
        for (size_t b = 0; b < kinds; ++b)
            reach[used[b]] = own[b];
        return reach;
    }

    std::vector<double> VoxelBiomeTerrain::BiomeReach(const std::vector<float>& shares) { return SolveReach(shares, nullptr); }

    std::vector<float> VoxelBiomeTerrain::MoveBorder(std::vector<float> shares, size_t from, size_t to, double cells)
    {
        if (from >= shares.size() || to >= shares.size() || from == to || !(shares[from] > 0.0f) || !(shares[to] > 0.0f) || cells == 0.0)
            return shares;
        if (cells < 0.0)
            return MoveBorder(std::move(shares), to, from, -cells);
        double total = 0.0;
        for (const float share : shares)
            total += std::max(share, 0.0f);
        // A biome keeps at least 1 % of the world: it stays on the map to be made larger again.
        const float both = shares[from] + shares[to], least = std::min(static_cast<float>(total * 0.01), shares[from]);
        const std::vector<double> before = BiomeReach(shares);
        const double wanted = before[to] - before[from] + 2.0 * cells; // (both sides' distances change by the way the border goes)
        float low = 0.0f, high = shares[from] - least;
        const float start = shares[from];
        std::vector<double> reach = before;
        for (int32_t step = 0; step < 11; ++step)
        {
            const float middle = (low + high) * 0.5f;
            shares[from] = start - middle;
            shares[to] = both - shares[from];
            reach = SolveReach(shares, &reach);
            (reach[to] - reach[from] < wanted ? low : high) = middle;
        }
        shares[from] = start - high;
        shares[to] = both - shares[from];
        return shares;
    }

    // ---- Set up -------------------------------------------------------------------------------------------------------------------

    VoxelBiomeTerrain::~VoxelBiomeTerrain() = default;

    VoxelBiomeTerrain::VoxelBiomeTerrain(const VoxelWorldGen& settings, float voxelSize, int32_t seed, VoxelMaterialTable& table,
                                         const ModelReader& reader, SimdLevel simd)
        : m_Settings(settings), m_VoxelSize(voxelSize), m_Seed(seed), m_Nodes(std::make_unique<Nodes>())
    {
        auto fail = [this](const std::string& text) { if (m_Error.empty()) m_Error = text; };
        auto warn = [this](const std::string& text) { m_Warning += (m_Warning.empty() ? "" : "\n") + text; };
        const FastSIMD::FeatureSet level = FeatureSetOf(simd);
        if (level != FastSIMD::FeatureSet::Max && level > FastSIMD::DetectCpuMaxFeatureSet())
        {
            fail("the forced CPU instruction set is not supported by this CPU"); // (never run instructions it lacks)
            return;
        }
        m_Nodes->Level = level;
        if (!(voxelSize > 0.0f))
            fail("the voxel size must be above 0");
        if (m_Settings.Biomes.empty())
            fail("it has no biome");
        if (m_Settings.Biomes.size() > 255)
            fail("more than 255 biomes");
        double shares = 0.0;
        for (VoxelBiome& biome : m_Settings.Biomes)
            shares += biome.Share = std::max(biome.Share, 0.0f);
        if (!m_Settings.Biomes.empty() && !(shares > 0.0))
            fail("every biome's share of the world is 0");
        if (!m_Error.empty())
            return;
        std::vector<float> parts;
        for (size_t b = 0; b < m_Settings.Biomes.size(); ++b)
        {
            parts.push_back(m_Settings.Biomes[b].Share);
            if (parts.back() > 0.0f)
                m_Shared.push_back(static_cast<uint8_t>(b));
        }
        m_BiomeReach = BiomeReach(parts);
        for (double& reach : m_BiomeReach)
            reach *= std::max(static_cast<double>(m_Settings.BiomeSize), 1.0);

        // The ground's materials, by name.
        std::map<std::string, MaterialId> names;
        for (const VoxelGenMaterial& source : m_Settings.Materials)
        {
            VoxelMaterial material;
            material.Name = source.Name;
            glm::vec3 color(0.2f);
            if (!ParseColor(source.Color, color))
                fail("material '" + source.Name + "': the colour '" + source.Color + "' is not like #A83D1F");
            material.BaseColor = glm::vec4(color, 1.0f);
            material.Roughness = std::clamp(source.Roughness, 0.0f, 1.0f);
            material.Metallic = std::clamp(source.Metallic, 0.0f, 1.0f);
            if (source.Emission > 0.0f)
            {
                material.Emission = color;
                material.EmissionStrength = source.Emission;
            }
            material.Hardness = source.Hardness;
            material.FootstepSurface = source.FootstepSurface;
            if (source.Name.empty() || names.contains(source.Name))
                fail(source.Name.empty() ? "a material has no name" : "two materials are named '" + source.Name + "'");
            names[source.Name] = table.Add(material);
        }
        auto resolve = [&](const std::vector<std::string>& list, const std::string& where)
        {
            std::vector<MaterialId> ids;
            for (const std::string& name : list)
            {
                const auto found = names.find(name);
                if (found == names.end())
                    fail(where + ": there is no material '" + name + "'");
                else
                    ids.push_back(found->second);
            }
            return ids;
        };

        // The models: read once each; the same look in several models is one material (a chunk's palette stays short).
        const std::unique_ptr<XXH3_state_t, decltype(&XXH3_freeState)> hashState(XXH3_createState(), &XXH3_freeState);
        XXH3_state_t* const hash = hashState.get();
        XXH3_64bits_reset(hash);
        const std::string text = settings.Serialize();
        XXH3_64bits_update(hash, text.data(), text.size());
        std::map<std::string, std::unique_ptr<Vox::Scene>> scenes;
        for (const std::string& file : m_Settings.ModelFiles())
        {
            auto scene = std::make_unique<Vox::Scene>();
            std::string error;
            if (!reader || !reader(file, *scene, error))
            {
                warn(file + ": " + (error.empty() ? "cannot be read" : error));
                continue;
            }
            scenes[file] = std::move(scene);
        }
        using Look = std::tuple<float, float, float, float, float, float, float, float, bool, bool, bool, std::string>;
        std::map<Look, MaterialId> looks;
        auto build = [&](const std::vector<std::string>& files, bool solid, const std::string& what, const std::string& leafColors = {})
        {
            Layer layer;
            std::array<bool, 256> leaves{};
            std::string leafError;
            if (!ParseColorNumbers(leafColors, leaves, leafError))
                warn(what + ", Leaf Colors: " + leafError);
            const bool hasLeaves = std::find(leaves.begin(), leaves.end(), true) != leaves.end();
            for (const std::string& file : files)
            {
                const auto found = scenes.find(file);
                if (found == scenes.end())
                    continue;
                const Vox::Scene& scene = *found->second;
                std::vector<std::pair<glm::ivec3, uint8_t>> cells;
                glm::ivec3 low(std::numeric_limits<int32_t>::max()), high(std::numeric_limits<int32_t>::min());
                for (const Vox::Instance& instance : scene.Instances)
                {
                    const Vox::Model& model = scene.Models[instance.ModelIndex];
                    for (int32_t z = 0; z < model.SizeZ; ++z)
                        for (int32_t y = 0; y < model.SizeY; ++y)
                            for (int32_t x = 0; x < model.SizeX; ++x)
                                if (const uint8_t index = model.At(x, y, z))
                                {
                                    const glm::ivec3 cell = StampedCell(scene, instance, x, y, z);
                                    cells.emplace_back(cell, index);
                                    low = glm::min(low, cell);
                                    high = glm::max(high, cell);
                                }
                }
                const glm::ivec3 size = high - low + 1;
                if (cells.empty() || size.x > MaxModelAxis || size.y > MaxModelAxis || size.z > MaxModelAxis)
                {
                    warn(file + (cells.empty() ? ": it is empty" : ": it is larger than 256 voxels"));
                    continue;
                }
                std::array<MaterialId, 256> mapping{};
                VoxelStampModel base;
                base.Size = size;
                base.Voxels.assign(static_cast<size_t>(size.x) * size.y * size.z, Air);
                int64_t footX = 0, footZ = 0, foot = 0;
                for (const auto& [cell, index] : cells)
                {
                    if (mapping[index] == Air)
                    {
                        VoxelMaterial look = MaterialFromVox(scene, index, 1.0f);
                        look.Passable = !solid;
                        look.Leaves = leaves[index];
                        look.Trunk = hasLeaves && !look.Leaves;
                        const Look key{ look.BaseColor.r, look.BaseColor.g, look.BaseColor.b, look.BaseColor.a, look.IOR, look.Roughness, look.Metallic, look.EmissionStrength,
                                        look.Passable, look.Leaves, look.Trunk, what };
                        MaterialId& id = looks[key];
                        if (id == Air)
                        {
                            look.Name = what + " " + std::to_string(index);
                            look.FootstepSurface.clear();
                            id = table.Add(look);
                        }
                        mapping[index] = id;
                    }
                    const glm::ivec3 l = cell - low;
                    base.Voxels[l.x + size.x * (l.y + static_cast<size_t>(size.y) * l.z)] = mapping[index];
                    if (l.y == 0)
                    {
                        footX += l.x;
                        footZ += l.z;
                        ++foot;
                    }
                    const int32_t record[4] = { l.x, l.y, l.z, static_cast<int32_t>(scene.Palette[index]) };
                    XXH3_64bits_update(hash, record, sizeof(record));
                }
                base.Pivot = glm::ivec3(static_cast<int32_t>((2 * footX + foot) / (2 * foot)), 0, static_cast<int32_t>((2 * footZ + foot) / (2 * foot)));
                std::array<VoxelStampModel, 4>& turned = layer.Models.emplace_back();
                for (int turn = 0; turn < 4; ++turn)
                {
                    VoxelStampModel& model = turned[turn];
                    auto place = [&](int32_t x, int32_t z) -> glm::ivec2
                    {
                        switch (turn)
                        {
                        case 1: return { size.z - 1 - z, x };
                        case 2: return { size.x - 1 - x, size.z - 1 - z };
                        case 3: return { z, size.x - 1 - x };
                        default: return { x, z };
                        }
                    };
                    model.Size = turn & 1 ? glm::ivec3(size.z, size.y, size.x) : size;
                    const glm::ivec2 pivot = place(base.Pivot.x, base.Pivot.z);
                    model.Pivot = { pivot.x, 0, pivot.y };
                    model.Voxels.assign(base.Voxels.size(), Air);
                    model.Low.assign(static_cast<size_t>(model.Size.x) * model.Size.z, 1);
                    model.High.assign(model.Low.size(), 0);
                    for (int32_t z = 0; z < size.z; ++z)
                        for (int32_t x = 0; x < size.x; ++x)
                        {
                            const glm::ivec2 to = place(x, z);
                            bool any = false;
                            for (int32_t y = 0; y < size.y; ++y)
                            {
                                const MaterialId m = base.Voxels[x + size.x * (y + static_cast<size_t>(size.y) * z)];
                                if (m == Air)
                                    continue;
                                model.Voxels[to.x + model.Size.x * (y + static_cast<size_t>(size.y) * to.y)] = m;
                                const size_t column = to.x + static_cast<size_t>(model.Size.x) * to.y;
                                if (!any)
                                    model.Low[column] = static_cast<int16_t>(y);
                                model.High[column] = static_cast<int16_t>(y);
                                any = true;
                            }
                        }
                    if (hasLeaves)
                        for (int32_t z = 0; z < model.Size.z; ++z)
                            for (int32_t y = 0; y < model.Size.y; ++y)
                                for (int32_t x = 0; x < model.Size.x; ++x)
                                    if (const MaterialId m = model.At({ x, y, z }); m != Air && !table.Get(m).Leaves)
                                        model.Wood.push_back({ x, y, z });
                    layer.Radius = std::max({ layer.Radius, model.Pivot.x, model.Size.x - model.Pivot.x, model.Pivot.z, model.Size.z - model.Pivot.z });
                }
            }
            m_Reach = std::max(m_Reach, layer.Radius);
            layer.Leafy = hasLeaves;
            return layer;
        };
        for (const VoxelLandmark& landmark : m_Settings.Landmarks)
            m_Landmarks.push_back(build(landmark.Models, true, landmark.Name.empty() ? "Landmark" : landmark.Name));

        // The noises and what each biome is made of.
        auto need = [&](const Nodes::Node& node, const std::string& what)
        {
            if (!node)
                fail(what + ": its noise cannot be made (an unreadable node tree, or a CPU instruction set that is not built)");
            return node;
        };
        m_Nodes->WarpX = need(m_Nodes->Fractal(std::max(m_Settings.BiomeSize * 0.45f, 1.0f), 3, 0.5f), "borders");
        m_Nodes->WarpZ = m_Nodes->WarpX;
        m_Nodes->River = need(m_Nodes->Fractal(std::max(m_Settings.RiverSpacing, 1.0f), 3, 0.35f), "rivers");
        m_Nodes->Terrace = need(m_Nodes->Fractal(70.0f, 2, 0.5f), "terraces");
        m_Nodes->Cave = need(m_Nodes->Fractal(30.0f, 2, 0.5f), "caves");
        for (size_t b = 0; b < m_Settings.Biomes.size(); ++b)
        {
            const VoxelBiome& biome = m_Settings.Biomes[b];
            const std::string where = "biome '" + biome.Name + "'";
            BiomeData& data = m_Biomes.emplace_back();
            data.Surface = resolve(biome.Surface, where);
            data.Soil = resolve(biome.Soil, where);
            data.Rock = resolve(biome.Rock, where);
            data.Shore = resolve(biome.Shore, where);
            if (data.Surface.empty() || data.Rock.empty())
            {
                fail(where + ": it needs at least one Surface and one Rock material");
                return;
            }
            if (data.Soil.empty())
                data.Soil = data.Rock;
            data.SoilVoxels = std::max(1, static_cast<int32_t>(std::lround(biome.SoilDepth / voxelSize)));
            data.RockLayerVoxels = biome.RockLayer > 0.0f ? std::max(1, static_cast<int32_t>(std::lround(biome.RockLayer / voxelSize))) : 0;
            m_Nodes->Height.push_back(need(biome.HeightTree.empty() ? m_Nodes->Fractal(biome.HillSize, biome.Detail, biome.DetailStrength, biome.Ridges)
                                                                    : FastNoise::NewFromEncodedNodeTree(biome.HeightTree.c_str(), level), where));
            m_Nodes->Patch.push_back(need(m_Nodes->Fractal(biome.PatchSize, 2, 0.5f), where));
            glm::vec3 ground(0.0f);
            for (const MaterialId id : data.Surface)
                ground += glm::vec3(table.Get(id).BaseColor) / static_cast<float>(data.Surface.size());
            m_GroundColors.push_back(ground);
            std::vector<Nodes::Node>& clumps = m_Nodes->Clump.emplace_back();
            for (const VoxelScatterLayer& source : biome.Scatter)
            {
                Layer layer = build(source.Models, source.Solid, source.Name.empty() ? "Model" : source.Name, source.LeafColors);
                // One place is tried in each square; half the squares have one on average, so a group can hold twice the average.
                const double density = std::max(static_cast<double>(source.Density), 0.0) / 100.0; // per m2
                const double cell = density > 0.0 ? std::sqrt(0.5 / density) / voxelSize : 64.0;
                layer.Cell = static_cast<int32_t>(std::clamp(cell, 1.0, 8192.0));
                layer.Chance = static_cast<float>(density * layer.Cell * layer.Cell * voxelSize * voxelSize);
                if (source.FollowGround && layer.Radius > Pad)
                    warn(where + ", " + source.Name + ": a model that follows the ground must not reach further than " + std::to_string(Pad) + " voxels");
                // (From far away, FarCells: what it hides of the ground and the colours it does it with.)
                size_t hidden = 0;
                for (const std::array<VoxelStampModel, 4>& turned : layer.Models)
                {
                    const VoxelStampModel& model = turned[0];
                    layer.Tall = std::max(layer.Tall, model.Size.y);
                    for (int32_t z = 0; z < model.Size.z; ++z)
                        for (int32_t x = 0; x < model.Size.x; ++x)
                            if (const size_t column = x + static_cast<size_t>(z) * model.Size.x; model.Low[column] <= model.High[column])
                            {
                                if (hidden++ % 7 == 0 && layer.CoverTops.size() < 256)
                                    layer.CoverTops.push_back(model.Voxels[x + model.Size.x * (model.High[column] + static_cast<size_t>(model.Size.y) * z)]);
                            }
                }
                if (!layer.Models.empty())
                    layer.Cover = static_cast<float>(std::min(static_cast<double>(layer.Chance) * hidden / layer.Models.size() / (static_cast<double>(layer.Cell) * layer.Cell), 1.0));
                clumps.push_back(need(m_Nodes->Fractal(source.ClumpSize, 2, 0.5f), where));
                data.Layers.push_back(std::move(layer));
            }
            if (!m_Settings.StartBiome.empty() && biome.Name == m_Settings.StartBiome)
                m_StartBiome = static_cast<int32_t>(b);
        }
        for (const VoxelGenOre& ore : m_Settings.Ores)
        {
            const std::vector<MaterialId> id = resolve({ ore.Material }, "ore '" + ore.Name + "'");
            m_OreMaterials.push_back(id.empty() ? Air : id[0]);
            m_Nodes->Ore.push_back(need(m_Nodes->Simplex(ore.Size), "ore '" + ore.Name + "'"));
        }
        m_Hash = XXH3_64bits_digest(hash);
    }

    // ---- The land ------------------------------------------------------------------------------------------------------------------

    void VoxelBiomeTerrain::AddSites(Region& region, glm::ivec2 low, glm::ivec2 high) const
    {
        const double size = m_VoxelSize;
        // One site in each square of BiomeSize, moved about in it; each point belongs to the one whose distance less its reach is the
        // smallest. A point has a site in its own square: none further than that, the reaches' difference and the blend can matter.
        const double cell = std::max(static_cast<double>(m_Settings.BiomeSize), 1.0);
        const double warp = std::abs(static_cast<double>(m_Settings.BorderWarp)) * 1.5;
        double most = m_BiomeReach[m_Shared[0]], least = most;
        for (const uint8_t b : m_Shared)
        {
            most = std::max(most, m_BiomeReach[b]);
            least = std::min(least, m_BiomeReach[b]);
        }
        const double blend = std::max(static_cast<double>(m_Settings.BiomeBlend), 0.0);
        const double far = warp + 1.25 * cell + (most - least) + blend;
        const int32_t x0 = FloorToInt((low.x * size - far) / cell - 0.35), x1 = FloorToInt((high.x * size + far) / cell + 0.35) + 1;
        const int32_t z0 = FloorToInt((low.y * size - far) / cell - 0.35), z1 = FloorToInt((high.y * size + far) / cell + 0.35) + 1;
        const uint32_t seed = static_cast<uint32_t>(m_Seed) + SaltBiome;
        for (int32_t z = z0; z <= z1; ++z)
            for (int32_t x = x0; x <= x1; ++x)
            {
                Region::Site site;
                // (The one nearest the origin stands on it: the start biome holds the start.)
                const bool start = x == 0 && z == 0;
                site.X = (x + (start ? 0.0 : (Unit(Hash3(seed, x, 1, z)) - 0.5) * 0.7)) * cell;
                site.Z = (z + (start ? 0.0 : (Unit(Hash3(seed, x, 2, z)) - 0.5) * 0.7)) * cell;
                site.Biome = start && m_StartBiome >= 0 ? static_cast<uint8_t>(m_StartBiome) : m_Shared[Hash3(seed, x, 3, z) % m_Shared.size()];
                site.Reach = m_BiomeReach[site.Biome];
                if (start) // (however small its share, its neighbours do not cover the start)
                    site.Reach = std::max(site.Reach, most - 0.3 * cell);
                region.Sites.push_back(site);
            }
        // Those too far from every point of the box to have a part in it are left out (a point's answer is the same without them).
        const double mx = (low.x + high.x + 1) * 0.5 * size, mz = (low.y + high.y + 1) * 0.5 * size;
        const double hx = (high.x - low.x + 1) * 0.5 * size + warp, hz = (high.y - low.y + 1) * 0.5 * size + warp;
        const double radius = std::sqrt(hx * hx + hz * hz);
        double nearest = std::numeric_limits<double>::max();
        auto distance = [&](const Region::Site& site) { return std::sqrt((site.X - mx) * (site.X - mx) + (site.Z - mz) * (site.Z - mz)) - site.Reach; };
        for (const Region::Site& site : region.Sites)
            nearest = std::min(nearest, distance(site));
        const double reach = nearest + 2.0 * radius + blend + 1.0;
        std::erase_if(region.Sites, [&](const Region::Site& site) { return distance(site) > reach; });
    }

    VoxelBiomeTerrain::Region VoxelBiomeTerrain::MakeRegion(glm::ivec2 low, glm::ivec2 high) const
    {
        Region region;
        AddSites(region, low, high);
        // Landmarks whose levelled ground or model reaches the box; their own height is the land's there without any landmark.
        const double size = m_VoxelSize;
        const glm::dvec2 from = glm::dvec2(low) * size, to = glm::dvec2(high + 1) * size;
        for (size_t k = 0; k < m_Settings.Landmarks.size(); ++k)
        {
            const VoxelLandmark& kind = m_Settings.Landmarks[k];
            const Layer& models = m_Landmarks[k];
            if (models.Models.empty())
                continue;
            const uint32_t seed = static_cast<uint32_t>(m_Seed) + SaltLandmark + static_cast<uint32_t>(k) * 0x9e3779b9u;
            const double reach = std::max(static_cast<double>(std::max(kind.BlendRadius, kind.FlatRadius)), models.Radius * size) + size;
            auto add = [&](double x, double z, uint32_t chance, bool start)
            {
                if (x + reach < from.x || x - reach > to.x || z + reach < from.y || z - reach > to.y)
                    return;
                Region::Landmark landmark;
                landmark.Kind = k;
                landmark.Voxel = { FloorToInt(x / size), FloorToInt(z / size) };
                landmark.X = (landmark.Voxel.x + 0.5) * size;
                landmark.Z = (landmark.Voxel.y + 0.5) * size;
                Region around;
                AddSites(around, landmark.Voxel, landmark.Voxel);
                Points ground;
                Evaluate(around, { landmark.Voxel }, ground);
                if (!start && !kind.Biome.empty() && m_Settings.Biomes[ground.Biome[0]].Name != kind.Biome)
                    return;
                landmark.Height = ground.Height[0];
                if (m_Settings.Water)
                    landmark.Height = std::max(landmark.Height, static_cast<double>(m_Settings.WaterLevel) + kind.MinAboveWater);
                const uint32_t turn = kind.Turn >= 0 ? static_cast<uint32_t>(kind.Turn) : Mix(chance ^ 0x7bu);
                landmark.Model = &models.Models[Mix(chance ^ 0x51u) % models.Models.size()][turn & 3u];
                landmark.Corner = glm::ivec3(landmark.Voxel.x, FloorToInt(landmark.Height / size) + 1 - kind.Sink, landmark.Voxel.y) - landmark.Model->Pivot;
                region.Landmarks.push_back(landmark);
            };
            if (kind.AtStart)
                add(kind.StartX, kind.StartZ, Hash3(seed, 0, 7, 0), true);
            const double spacing = kind.Spacing;
            if (!(spacing > 0.0) || !(kind.Chance > 0.0f))
                continue;
            for (int32_t z = FloorToInt((from.y - reach) / spacing); z <= FloorToInt((to.y + reach) / spacing); ++z)
                for (int32_t x = FloorToInt((from.x - reach) / spacing); x <= FloorToInt((to.x + reach) / spacing); ++x)
                {
                    const uint32_t chance = Hash3(seed, x, 0, z);
                    if (Unit(chance) >= kind.Chance)
                        continue;
                    // (Kept off the square's border by its own reach: two of a kind never level the same ground.)
                    const double room = std::max(0.0, 1.0 - 2.0 * reach / spacing);
                    const double px = (x + 0.5 + (Unit(Hash3(seed, x, 1, z)) - 0.5) * room) * spacing;
                    const double pz = (z + 0.5 + (Unit(Hash3(seed, x, 2, z)) - 0.5) * room) * spacing;
                    if (kind.AtStart && std::abs(px - kind.StartX) < 2.0 * reach && std::abs(pz - kind.StartZ) < 2.0 * reach)
                        continue;
                    add(px, pz, chance, false);
                }
        }
        return region;
    }

    void VoxelBiomeTerrain::Evaluate(const Region& region, const std::vector<glm::ivec2>& voxels, Points& out) const
    {
        const size_t count = voxels.size();
        out.Height.assign(count, 0.0f);
        out.Biome.assign(count, 0);
        out.Strongest.assign(count, 0);
        if (count == 0)
            return;
        const int n = static_cast<int>(count);
        std::vector<float> xs(count), zs(count), noise(count);
        for (size_t i = 0; i < count; ++i) // voxel centres in metres
        {
            xs[i] = static_cast<float>((voxels[i].x + 0.5) * m_VoxelSize);
            zs[i] = static_cast<float>((voxels[i].y + 0.5) * m_VoxelSize);
        }
        auto sample = [&](const Nodes::Node& node, uint32_t salt)
        {
            node->GenPositionArray2D(noise.data(), n, xs.data(), zs.data(), 0.0f, 0.0f, static_cast<int32_t>(static_cast<uint32_t>(m_Seed) + salt));
        };

        // How much each biome has of each point.
        const size_t kinds = m_Biomes.size();
        std::vector<double> weights;
        std::vector<uint8_t> present(kinds, 0);
        if (kinds == 1)
            present[0] = 1;
        else
        {
            weights.assign(kinds * count, 0.0);
            std::vector<float> warpX(count);
            sample(m_Nodes->WarpX, SaltWarpX);
            warpX = noise;
            sample(m_Nodes->WarpZ, SaltWarpZ);
            const double warp = m_Settings.BorderWarp, blend = std::max(static_cast<double>(m_Settings.BiomeBlend), 0.01);
            std::vector<double> distances(region.Sites.size());
            for (size_t i = 0; i < count; ++i)
            {
                const double x = xs[i] + warp * std::clamp(static_cast<double>(warpX[i]), -1.0, 1.0);
                const double z = zs[i] + warp * std::clamp(static_cast<double>(noise[i]), -1.0, 1.0);
                double nearest = std::numeric_limits<double>::max();
                for (size_t s = 0; s < region.Sites.size(); ++s)
                {
                    const double dx = region.Sites[s].X - x, dz = region.Sites[s].Z - z;
                    distances[s] = std::sqrt(dx * dx + dz * dz) - region.Sites[s].Reach;
                    nearest = std::min(nearest, distances[s]);
                }
                double total = 0.0;
                for (size_t s = 0; s < region.Sites.size(); ++s)
                    if (const double part = 1.0 - (distances[s] - nearest) / blend; part > 0.0)
                    {
                        const double weight = Smooth(part);
                        weights[region.Sites[s].Biome * count + i] += weight;
                        present[region.Sites[s].Biome] = 1;
                        total += weight;
                    }
                // The one whose ground and plants are here: the borders mix voxel by voxel.
                double sharp = 0.0, largest = 0.0;
                for (size_t b = 0; b < kinds; ++b)
                {
                    double& weight = weights[b * count + i];
                    weight /= total;
                    if (weight > largest)
                    {
                        largest = weight;
                        out.Strongest[i] = static_cast<uint8_t>(b);
                    }
                    sharp += weight * weight * weight;
                }
                double pick = Unit(Hash3(static_cast<uint32_t>(m_Seed) + SaltDither, voxels[i].x, 0, voxels[i].y)) * sharp;
                size_t biome = kinds;
                for (size_t b = 0; b < kinds; ++b)
                {
                    const double weight = weights[b * count + i];
                    if (weight <= 0.0)
                        continue;
                    biome = b; // (rounding never leaves the pick past the last one)
                    pick -= weight * weight * weight;
                    if (pick < 0.0)
                        break;
                }
                out.Biome[i] = static_cast<uint8_t>(biome);
            }
        }

        // Each biome's land, by its part.
        std::vector<double> heights(count, 0.0);
        std::vector<float> terraces;
        for (size_t b = 0; b < kinds; ++b)
        {
            if (!present[b])
                continue;
            const VoxelBiome& biome = m_Settings.Biomes[b];
            const bool terraced = biome.TerraceHeight > 0.0f && biome.TerraceAmount > 0.0f;
            if (terraced && terraces.empty())
            {
                sample(m_Nodes->Terrace, SaltTerrace);
                terraces = noise;
            }
            sample(m_Nodes->Height[b], SaltHeight + static_cast<uint32_t>(b) * 0x9e3779b1u);
            for (size_t i = 0; i < count; ++i)
            {
                const double weight = kinds == 1 ? 1.0 : weights[b * count + i];
                if (weight <= 0.0)
                    continue;
                double height = static_cast<double>(biome.BaseHeight) + static_cast<double>(biome.Height) * noise[i];
                if (terraced)
                {
                    const double step = biome.TerraceHeight, level = std::floor(height / step), part = height / step - level;
                    const double terrace = (level + Smooth((part - 0.72) / 0.28)) * step;
                    height += (terrace - height) * Smooth((terraces[i] + 2.0 * biome.TerraceAmount - 1.0) * 3.0 + 0.5);
                }
                heights[i] += height * weight;
            }
        }

        // Rivers: along the noise's zero lines, the land falling to them over their banks.
        if (m_Settings.Water && m_Settings.RiverSpacing > 0.0f && m_Settings.RiverWidth > 0.0f)
        {
            sample(m_Nodes->River, SaltRiver);
            const double water = m_Settings.WaterLevel, half = m_Settings.RiverWidth * 0.5, bank = std::max(static_cast<double>(m_Settings.RiverBank), 0.1);
            for (size_t i = 0; i < count; ++i)
            {
                const double distance = std::abs(static_cast<double>(noise[i])) * m_Settings.RiverSpacing * 0.4; // (metres, about)
                if (distance < half)
                    heights[i] = std::min(heights[i], water - m_Settings.RiverDepth * (1.0 - (distance / half) * (distance / half)));
                else if (heights[i] > water && distance < half + bank)
                    heights[i] = water + (heights[i] - water) * Smooth((distance - half) / bank);
            }
        }

        for (const Region::Landmark& landmark : region.Landmarks)
        {
            const VoxelLandmark& kind = m_Settings.Landmarks[landmark.Kind];
            const double flat = kind.FlatRadius, blend = std::max(static_cast<double>(kind.BlendRadius), flat + 0.1);
            for (size_t i = 0; i < count; ++i)
            {
                const double dx = xs[i] - landmark.X, dz = zs[i] - landmark.Z, distance2 = dx * dx + dz * dz;
                if (distance2 < blend * blend)
                    heights[i] = landmark.Height + (heights[i] - landmark.Height) * Smooth((std::sqrt(distance2) - flat) / (blend - flat));
            }
        }
        for (size_t i = 0; i < count; ++i)
            out.Height[i] = static_cast<float>(heights[i]);
    }

    void VoxelBiomeTerrain::Sample(const std::vector<glm::ivec2>& voxels, std::vector<float>& heights, std::vector<uint8_t>& biomes, std::vector<uint8_t>* strongest) const
    {
        heights.clear();
        biomes.clear();
        if (strongest)
            strongest->clear();
        if (voxels.empty() || !m_Error.empty())
            return;
        glm::ivec2 low = voxels[0], high = voxels[0];
        for (const glm::ivec2& voxel : voxels)
        {
            low = glm::min(low, voxel);
            high = glm::max(high, voxel);
        }
        Points points;
        Evaluate(MakeRegion(low, high), voxels, points);
        heights = std::move(points.Height);
        biomes = std::move(points.Biome);
        if (strongest)
            *strongest = std::move(points.Strongest);
    }

    std::vector<VoxelBiomeTerrain::LandmarkPlace> VoxelBiomeTerrain::LandmarksIn(glm::ivec2 low, glm::ivec2 high) const
    {
        std::vector<LandmarkPlace> places;
        if (!m_Error.empty())
            return places;
        for (const Region::Landmark& landmark : MakeRegion(low, high).Landmarks)
            if (landmark.Voxel.x >= low.x && landmark.Voxel.x <= high.x && landmark.Voxel.y >= low.y && landmark.Voxel.y <= high.y)
                places.push_back({ landmark.Kind, landmark.Voxel });
        return places;
    }

    // ---- Columns -------------------------------------------------------------------------------------------------------------------

    ColumnHeights VoxelBiomeTerrain::Column(int32_t chunkX, int32_t chunkZ) const
    {
        ColumnHeights column;
        column.Heights.assign(ChunkSize * ChunkSize, 0);
        if (!m_Error.empty())
            return column;
        auto content = std::make_shared<VoxelColumnContent>();
        const glm::ivec2 low(chunkX * ChunkSize, chunkZ * ChunkSize);
        const int32_t around = std::max(Pad, m_Reach + SlopeReach);
        const Region region = MakeRegion(low - around, low + ChunkSize - 1 + around);

        constexpr int32_t wide = ChunkSize + 2 * Pad;
        std::vector<glm::ivec2> voxels(static_cast<size_t>(wide) * wide);
        for (int32_t z = 0; z < wide; ++z)
            for (int32_t x = 0; x < wide; ++x)
                voxels[x + static_cast<size_t>(z) * wide] = low + glm::ivec2(x, z) - Pad;
        Points land;
        Evaluate(region, voxels, land);

        // The ground's colours.
        content->Top.assign(ChunkSize * ChunkSize, Air);
        content->Biome.assign(ChunkSize * ChunkSize, 0);
        content->Cliff.assign(ChunkSize * ChunkSize, 0);
        std::vector<std::vector<float>> patches(m_Biomes.size());
        std::vector<float> xs, zs;
        const uint32_t seed = static_cast<uint32_t>(m_Seed);
        const double size = m_VoxelSize;
        column.MinSurface = std::numeric_limits<int32_t>::max();
        column.MaxSurface = std::numeric_limits<int32_t>::min();
        for (int32_t z = 0; z < ChunkSize; ++z)
            for (int32_t x = 0; x < ChunkSize; ++x)
            {
                const size_t i = x + static_cast<size_t>(z) * ChunkSize, p = (x + Pad) + static_cast<size_t>(z + Pad) * wide;
                const float metres = land.Height[p];
                const int32_t height = FloorToInt(metres / size);
                column.Heights[i] = height;
                column.MinSurface = std::min(column.MinSurface, height);
                column.MaxSurface = std::max(column.MaxSurface, height);
                const uint8_t b = land.Biome[p];
                content->Biome[i] = b;
                const VoxelBiome& biome = m_Settings.Biomes[b];
                const BiomeData& data = m_Biomes[b];
                const double chance = Unit(Hash3(seed + SaltPatch, low.x + x, 0, low.y + z));
                const float slope = std::max(std::abs(land.Height[p + SlopeReach] - land.Height[p - SlopeReach]),
                                             std::abs(land.Height[p + SlopeReach * wide] - land.Height[p - SlopeReach * wide]));
                content->Cliff[i] = slope / (2.0 * SlopeReach * size) > biome.CliffSlope * (0.85 + 0.3 * chance);
                if (m_Settings.Water && !data.Shore.empty() && metres < m_Settings.WaterLevel + biome.ShoreHeight * (0.6 + 0.8 * chance))
                {
                    content->Top[i] = data.Shore[std::min(static_cast<size_t>(Unit(Hash3(seed + SaltPatch, low.x + x, 1, low.y + z)) * data.Shore.size()), data.Shore.size() - 1)];
                    content->Cliff[i] = 0;
                    continue;
                }
                if (content->Cliff[i])
                {
                    content->Top[i] = RockAt(data, low.x + x, height, low.y + z, true);
                    continue;
                }
                if (patches[b].empty())
                {
                    if (xs.empty())
                        for (int32_t vz = 0; vz < ChunkSize; ++vz)
                            for (int32_t vx = 0; vx < ChunkSize; ++vx)
                            {
                                xs.push_back(static_cast<float>((low.x + vx + 0.5) * size));
                                zs.push_back(static_cast<float>((low.y + vz + 0.5) * size));
                            }
                    patches[b].resize(ChunkSize * ChunkSize);
                    m_Nodes->Patch[b]->GenPositionArray2D(patches[b].data(), ChunkSize * ChunkSize, xs.data(), zs.data(), 0.0f, 0.0f, static_cast<int32_t>(seed + SaltPatch));
                }
                const double pick = std::clamp(0.5 + patches[b][i] * 0.8 + (chance - 0.5) * 0.3, 0.0, 0.9999);
                content->Top[i] = data.Surface[static_cast<size_t>(pick * data.Surface.size())];
            }

        // What stands on it: landmarks, then each biome's layers in their order.
        column.MaxContent = column.MaxSurface;
        const glm::ivec2 high = low + ChunkSize - 1;
        for (const Region::Landmark& landmark : region.Landmarks)
        {
            const glm::ivec3 end = landmark.Corner + landmark.Model->Size - 1;
            if (landmark.Corner.x > high.x || end.x < low.x || landmark.Corner.z > high.y || end.z < low.y)
                continue;
            content->Placements.push_back({ landmark.Model, landmark.Corner, false, true });
            column.MaxContent = std::max(column.MaxContent, end.y);
        }
        for (size_t b = 0; b < m_Biomes.size(); ++b)
        {
            if (std::none_of(region.Sites.begin(), region.Sites.end(), [b](const Region::Site& site) { return site.Biome == b; }))
                continue;
            for (size_t l = 0; l < m_Biomes[b].Layers.size(); ++l)
            {
                size_t placed = content->Placements.size();
                PlaceLayer(region, b, l, low, high, content->Placements);
                for (; placed < content->Placements.size(); ++placed)
                {
                    const VoxelColumnContent::Placement& placement = content->Placements[placed];
                    const VoxelStampModel& model = *placement.Model;
                    if (!placement.FollowGround)
                    {
                        column.MaxContent = std::max(column.MaxContent, placement.Corner.y + model.Size.y - 1);
                        continue;
                    }
                    for (int32_t z = std::max(low.y, placement.Corner.z); z <= std::min(high.y, placement.Corner.z + model.Size.z - 1); ++z)
                        for (int32_t x = std::max(low.x, placement.Corner.x); x <= std::min(high.x, placement.Corner.x + model.Size.x - 1); ++x)
                            column.MaxContent = std::max(column.MaxContent, column.Heights[(x - low.x) + (z - low.y) * ChunkSize] + placement.Corner.y +
                                                                                model.High[(x - placement.Corner.x) + static_cast<size_t>(z - placement.Corner.z) * model.Size.x]);
                }
            }
        }
        column.Content = std::move(content);
        return column;
    }

    void VoxelBiomeTerrain::PlaceLayer(const Region& region, size_t biome, size_t index, glm::ivec2 low, glm::ivec2 high,
                                       std::vector<VoxelColumnContent::Placement>& out) const
    {
        const Layer& layer = m_Biomes[biome].Layers[index];
        const VoxelScatterLayer& source = m_Settings.Biomes[biome].Scatter[index];
        if (layer.Models.empty() || !(layer.Chance > 0.0f))
            return;
        const uint32_t seed = static_cast<uint32_t>(m_Seed) + SaltScatter + static_cast<uint32_t>(biome * 1021 + index) * 0x9e3779b9u;
        struct Place
        {
            glm::ivec2 Voxel;
            const VoxelStampModel* Model;
            double Chance;
        };
        std::vector<Place> places;
        std::vector<float> xs, zs;
        for (int32_t z = FloorDiv(low.y - layer.Radius, layer.Cell); z <= FloorDiv(high.y + layer.Radius, layer.Cell); ++z)
            for (int32_t x = FloorDiv(low.x - layer.Radius, layer.Cell); x <= FloorDiv(high.x + layer.Radius, layer.Cell); ++x)
            {
                const uint32_t hash = Hash3(seed, x, 0, z);
                const double chance = Unit(hash);
                if (chance >= 2.0 * layer.Chance)
                    continue; // (not even in the middle of a group)
                const uint32_t where = Hash3(seed, x, 1, z), kind = Mix(hash ^ 0x2c1b3c6du);
                const glm::ivec2 voxel(x * layer.Cell + FloorToInt((0.1 + 0.8 * (where & 0xffffu) / 65536.0) * layer.Cell),
                                       z * layer.Cell + FloorToInt((0.1 + 0.8 * (where >> 16) / 65536.0) * layer.Cell));
                const VoxelStampModel& model = layer.Models[(kind >> 2) % layer.Models.size()][kind & 3u];
                const glm::ivec2 corner = voxel - glm::ivec2(model.Pivot.x, model.Pivot.z);
                if (corner.x > high.x || corner.x + model.Size.x <= low.x || corner.y > high.y || corner.y + model.Size.z <= low.y)
                    continue;
                bool blocked = false;
                const int32_t clear = static_cast<int32_t>(std::lround(source.LandmarkClearance / m_VoxelSize)) + 1;
                for (const Region::Landmark& landmark : region.Landmarks)
                    blocked |= voxel.x >= landmark.Corner.x - clear && voxel.x < landmark.Corner.x + landmark.Model->Size.x + clear &&
                               voxel.y >= landmark.Corner.z - clear && voxel.y < landmark.Corner.z + landmark.Model->Size.z + clear;
                if (blocked)
                    continue;
                places.push_back({ voxel, &model, chance });
                xs.push_back(static_cast<float>((voxel.x + 0.5) * m_VoxelSize));
                zs.push_back(static_cast<float>((voxel.y + 0.5) * m_VoxelSize));
            }
        if (places.empty())
            return;
        if (source.Clumping > 0.0f)
        {
            std::vector<float> clumps(places.size());
            m_Nodes->Clump[biome][index]->GenPositionArray2D(clumps.data(), static_cast<int>(places.size()), xs.data(), zs.data(), 0.0f, 0.0f,
                                                             static_cast<int32_t>(static_cast<uint32_t>(m_Seed) + SaltClump + static_cast<uint32_t>(index) * 0x9e3779b1u));
            size_t kept = 0;
            for (size_t i = 0; i < places.size(); ++i)
                if (places[i].Chance < layer.Chance * std::clamp(1.0 + source.Clumping * clumps[i] * 3.0, 0.0, 2.0))
                    places[kept++] = places[i];
            places.resize(kept);
        }
        else
            std::erase_if(places, [&](const Place& place) { return place.Chance >= layer.Chance; });

        // The ground at each place and around it.
        std::vector<glm::ivec2> voxels;
        for (const Place& place : places)
            for (const glm::ivec2 step : { glm::ivec2(0), glm::ivec2(SlopeReach, 0), glm::ivec2(-SlopeReach, 0), glm::ivec2(0, SlopeReach), glm::ivec2(0, -SlopeReach) })
                voxels.push_back(place.Voxel + step);
        Points ground;
        Evaluate(region, voxels, ground);
        const double level = m_Settings.Water ? m_Settings.WaterLevel : 0.0;
        for (size_t i = 0; i < places.size(); ++i)
        {
            const float* h = &ground.Height[i * 5];
            const double above = h[0] - level;
            if (ground.Biome[i * 5] != biome || above < source.MinHeight || above > source.MaxHeight ||
                std::max(std::abs(h[1] - h[2]), std::abs(h[3] - h[4])) / (2.0 * SlopeReach * m_VoxelSize) > source.MaxSlope)
                continue;
            const VoxelStampModel& model = *places[i].Model;
            VoxelColumnContent::Placement placement;
            placement.Model = &model;
            placement.FollowGround = source.FollowGround && !source.OnWater;
            const int32_t base = source.OnWater ? static_cast<int32_t>(std::lround(level / m_VoxelSize)) : placement.FollowGround ? 1 : FloorToInt(h[0] / m_VoxelSize) + 1;
            placement.Corner = glm::ivec3(places[i].Voxel.x, base - source.Sink, places[i].Voxel.y) - model.Pivot;
            out.push_back(placement);
        }
    }

    std::vector<VoxelPlant> VoxelBiomeTerrain::PlantsIn(glm::ivec2 low, glm::ivec2 high) const
    {
        std::vector<VoxelPlant> out;
        if (!m_Error.empty())
            return out;
        const int32_t around = m_Reach + SlopeReach;
        const Region region = MakeRegion(low - around, high + around);
        std::vector<VoxelColumnContent::Placement> placements;
        for (size_t b = 0; b < m_Biomes.size(); ++b)
            for (size_t l = 0; l < m_Biomes[b].Layers.size(); ++l)
                if (m_Biomes[b].Layers[l].Leafy && !m_Settings.Biomes[b].Scatter[l].FollowGround)
                    PlaceLayer(region, b, l, low, high, placements);
        for (const VoxelColumnContent::Placement& placement : placements)
            out.push_back({ placement.Model, placement.Corner });
        return out;
    }

    // ---- From far away -------------------------------------------------------------------------------------------------------------

    void VoxelBiomeTerrain::FarCells(const glm::ivec2& low, int32_t cell, int32_t count, std::vector<VoxelFarCell>& out) const
    {
        out.assign(static_cast<size_t>(count) * count, {});
        if (!m_Error.empty())
            return;
        const glm::ivec2 high = low + cell * count - 1;
        const Region region = MakeRegion(low - m_Reach, high + m_Reach);
        const int32_t wide = count + 2; // (one around them, for the slopes)
        std::vector<glm::ivec2> voxels(static_cast<size_t>(wide) * wide);
        std::vector<float> xs(voxels.size()), zs(voxels.size());
        for (int32_t z = 0; z < wide; ++z)
            for (int32_t x = 0; x < wide; ++x)
            {
                const size_t p = x + static_cast<size_t>(z) * wide;
                voxels[p] = low + (glm::ivec2(x, z) - 1) * cell + cell / 2;
                xs[p] = static_cast<float>((voxels[p].x + 0.5) * m_VoxelSize);
                zs[p] = static_cast<float>((voxels[p].y + 0.5) * m_VoxelSize);
            }
        Points land;
        Evaluate(region, voxels, land);

        // The ground, as Column colours it -- and the small plants it is covered with: a square shows one of them as often as they hide it.
        const uint32_t seed = static_cast<uint32_t>(m_Seed);
        const double level = m_Settings.Water ? m_Settings.WaterLevel : 0.0;
        std::vector<std::vector<float>> patches(m_Biomes.size());
        for (int32_t z = 0; z < count; ++z)
            for (int32_t x = 0; x < count; ++x)
            {
                VoxelFarCell& square = out[x + static_cast<size_t>(z) * count];
                const size_t p = (x + 1) + static_cast<size_t>(z + 1) * wide;
                const glm::ivec2 voxel = voxels[p];
                const float metres = land.Height[p];
                const int32_t height = FloorToInt(metres / m_VoxelSize);
                square.Ground = height + 1;
                const uint8_t b = land.Biome[p];
                const VoxelBiome& biome = m_Settings.Biomes[b];
                const BiomeData& data = m_Biomes[b];
                const double chance = Unit(Hash3(seed + SaltPatch, voxel.x, 0, voxel.y));
                const double slope = std::max(std::abs(land.Height[p + 1] - land.Height[p - 1]), std::abs(land.Height[p + wide] - land.Height[p - wide])) /
                                     (2.0 * cell * m_VoxelSize);
                if (m_Settings.Water && !data.Shore.empty() && metres < m_Settings.WaterLevel + biome.ShoreHeight * (0.6 + 0.8 * chance))
                {
                    square.GroundMaterial = data.Shore[std::min(static_cast<size_t>(Unit(Hash3(seed + SaltPatch, voxel.x, 1, voxel.y)) * data.Shore.size()), data.Shore.size() - 1)];
                    continue;
                }
                if (slope > biome.CliffSlope * (0.85 + 0.3 * chance))
                {
                    square.GroundMaterial = RockAt(data, voxel.x, height, voxel.y, true);
                    continue;
                }
                if (patches[b].empty())
                {
                    patches[b].resize(voxels.size());
                    m_Nodes->Patch[b]->GenPositionArray2D(patches[b].data(), static_cast<int>(voxels.size()), xs.data(), zs.data(), 0.0f, 0.0f, static_cast<int32_t>(seed + SaltPatch));
                }
                const double pick = std::clamp(0.5 + patches[b][p] * 0.8 + (chance - 0.5) * 0.3, 0.0, 0.9999);
                square.GroundMaterial = data.Surface[static_cast<size_t>(pick * data.Surface.size())];
                double open = Unit(Hash3(seed + SaltScatter, voxel.x, 2, voxel.y));
                for (size_t l = 0; l < data.Layers.size(); ++l)
                {
                    const Layer& layer = data.Layers[l];
                    const VoxelScatterLayer& source = biome.Scatter[l];
                    if (layer.CoverTops.empty() || source.OnWater || (!source.FollowGround && layer.Tall >= cell) || slope > source.MaxSlope ||
                        metres - level < source.MinHeight || metres - level > source.MaxHeight)
                        continue;
                    open -= layer.Cover;
                    if (open >= 0.0)
                        continue;
                    square.GroundMaterial = layer.CoverTops[Hash3(seed + SaltScatter, voxel.x, 3, voxel.y) % layer.CoverTops.size()];
                    break;
                }
            }

        // What stands on it and is at least a square high: how much of each square it fills, its mean top and bottom, one of its colours.
        std::vector<VoxelColumnContent::Placement> placements;
        for (size_t b = 0; b < m_Biomes.size(); ++b)
        {
            if (std::none_of(region.Sites.begin(), region.Sites.end(), [b](const Region::Site& site) { return site.Biome == b; }))
                continue;
            for (size_t l = 0; l < m_Biomes[b].Layers.size(); ++l)
                if (m_Biomes[b].Layers[l].Tall >= cell && !m_Settings.Biomes[b].Scatter[l].FollowGround)
                    PlaceLayer(region, b, l, low, high, placements);
        }
        for (const Region::Landmark& landmark : region.Landmarks)
            if (landmark.Model->Size.y >= cell)
                placements.push_back({ landmark.Model, landmark.Corner, false, true });
        struct Fill
        {
            int64_t Top = 0, Low = 0;
            int32_t Columns = 0;
            uint32_t Pick = 0;
        };
        std::vector<Fill> fills(out.size());
        const int32_t step = std::clamp(cell / 8, 1, 8);
        for (const VoxelColumnContent::Placement& placement : placements)
        {
            const VoxelStampModel& model = *placement.Model;
            for (int32_t mz = step / 2; mz < model.Size.z; mz += step)
                for (int32_t mx = step / 2; mx < model.Size.x; mx += step)
                {
                    const size_t column = mx + static_cast<size_t>(mz) * model.Size.x;
                    const glm::ivec2 at(placement.Corner.x + mx - low.x, placement.Corner.z + mz - low.y);
                    if (model.Low[column] > model.High[column] || at.x < 0 || at.y < 0 || at.x >= cell * count || at.y >= cell * count)
                        continue;
                    const size_t i = at.x / cell + static_cast<size_t>(at.y / cell) * count;
                    Fill& fill = fills[i];
                    const int32_t top = placement.Corner.y + model.High[column] + 1;
                    fill.Top += top;
                    fill.Low += placement.Corner.y + model.Low[column];
                    ++fill.Columns;
                    const uint32_t pick = Hash3(seed + SaltScatter, at.x + low.x, 4, at.y + low.y) | 1u;
                    if (pick > fill.Pick)
                    {
                        fill.Pick = pick;
                        out[i].CrownMaterial = model.Voxels[mx + model.Size.x * (model.High[column] + static_cast<size_t>(model.Size.y) * mz)];
                    }
                }
        }
        const int32_t enough = std::max(1, static_cast<int32_t>(0.35 * cell * cell / (step * step)));
        for (size_t i = 0; i < out.size(); ++i)
        {
            if (fills[i].Columns < enough)
                continue;
            out[i].CrownTop = static_cast<int32_t>(fills[i].Top / fills[i].Columns);
            out[i].CrownLow = std::max(static_cast<int32_t>(fills[i].Low / fills[i].Columns), out[i].Ground);
        }
    }

    // ---- Chunks --------------------------------------------------------------------------------------------------------------------

    MaterialId VoxelBiomeTerrain::RockAt(const BiomeData& biome, int32_t x, int32_t y, int32_t z, bool showing) const
    {
        const size_t kinds = biome.Rock.size();
        if (biome.RockLayerVoxels > 0)
        {
            const int32_t layer = FloorDiv(y, biome.RockLayerVoxels), count = static_cast<int32_t>(kinds);
            return biome.Rock[static_cast<size_t>(layer - FloorDiv(layer, count) * count)];
        }
        if (!showing || kinds == 1)
            return biome.Rock[0];
        // Flat blotches of a few voxels, single voxels between them.
        const uint32_t seed = static_cast<uint32_t>(m_Seed) + SaltRock;
        double pick = Unit(Hash3(seed, FloorDiv(x, 5), FloorDiv(y, 2), FloorDiv(z, 5)));
        if (Hash3(seed + 1, x, y, z) % 5u == 0)
            pick = Unit(Hash3(seed + 2, x, y, z));
        return pick < 0.55 ? biome.Rock[0] : biome.Rock[1 + std::min(static_cast<size_t>((pick - 0.55) / 0.45 * (kinds - 1)), kinds - 2)];
    }

    void VoxelBiomeTerrain::Generate(const glm::ivec3& chunk, const ColumnHeights& column, bool secretLayer, VoxelChunk& out) const
    {
        const glm::ivec3 origin = chunk * ChunkSize, end = origin + ChunkSize - 1;
        if (!m_Error.empty() || !column.Content || origin.y > column.MaxContent)
        {
            out.Fill(Air);
            return;
        }
        const VoxelColumnContent& content = *column.Content;
        const int32_t caveTop = std::max(0, static_cast<int32_t>(std::lround(m_Settings.CaveTopDepth / m_VoxelSize)));
        const bool caves = m_Settings.CaveAmount > 0.0f && origin.y <= column.MaxSurface - caveTop;
        std::vector<size_t> ores;
        if (secretLayer)
            for (size_t i = 0; i < m_Settings.Ores.size(); ++i)
                if (m_Settings.Ores[i].MaxHeight >= origin.y * m_VoxelSize && m_Settings.Ores[i].MinHeight <= (end.y + 1) * m_VoxelSize)
                    ores.push_back(i);

        thread_local std::vector<MaterialId> voxels;
        thread_local std::vector<float> noise;
        voxels.assign(ChunkVoxels, Air);
        const uint32_t soilSeed = static_cast<uint32_t>(m_Seed) + SaltSoil;
        for (int32_t z = 0; z < ChunkSize; ++z)
            for (int32_t x = 0; x < ChunkSize; ++x)
            {
                const size_t i = x + static_cast<size_t>(z) * ChunkSize;
                const int32_t height = column.Heights[i];
                const BiomeData& biome = m_Biomes[content.Biome[i]];
                const bool cliff = content.Cliff[i] != 0;
                for (int32_t y = 0; y < ChunkSize && origin.y + y <= height; ++y)
                {
                    const glm::ivec3 at = origin + glm::ivec3(x, y, z);
                    const int32_t depth = height - at.y;
                    MaterialId& voxel = voxels[VoxelInChunk(x, y, z)];
                    if (depth == 0)
                        voxel = content.Top[i];
                    else if (depth >= biome.SoilVoxels + ShowDepth)
                        voxel = RockAt(biome, at.x, at.y, at.z, false);
                    else if (cliff || depth >= biome.SoilVoxels)
                        voxel = RockAt(biome, at.x, at.y, at.z, true);
                    else
                    {
                        const uint32_t chance = Hash3(soilSeed, at.x, at.y, at.z);
                        voxel = depth == 1 && (chance & 1u) ? content.Top[i] : biome.Soil[(chance >> 1) % biome.Soil.size()];
                    }
                }
            }

        const float x0 = static_cast<float>((origin.x + 0.5) * m_VoxelSize), y0 = static_cast<float>((origin.y + 0.5) * m_VoxelSize),
                    z0 = static_cast<float>((origin.z + 0.5) * m_VoxelSize);
        auto grid = [&](const Nodes::Node& node, uint32_t salt)
        {
            noise.resize(ChunkVoxels);
            node->GenUniformGrid3D(noise.data(), x0, y0, z0, ChunkSize, ChunkSize, ChunkSize, m_VoxelSize, m_VoxelSize, m_VoxelSize,
                                   static_cast<int32_t>(static_cast<uint32_t>(m_Seed) + salt));
        };
        // For every voxel from the chunk's bottom to `depth` below the surface.
        auto below = [&](auto depth, auto visit)
        {
            for (int32_t z = 0; z < ChunkSize; ++z)
                for (int32_t x = 0; x < ChunkSize; ++x)
                {
                    const size_t i = x + static_cast<size_t>(z) * ChunkSize;
                    const int32_t limit = std::min(column.Heights[i] - depth(i) - origin.y, ChunkSize - 1);
                    for (int32_t y = 0; y <= limit; ++y)
                        visit(y, VoxelInChunk(x, y, z));
                }
        };
        if (caves)
        {
            grid(m_Nodes->Cave, SaltCave);
            const float threshold = 1.0f - std::clamp(m_Settings.CaveAmount, 0.0f, 1.0f);
            below([&](size_t) { return caveTop; }, [&](int32_t, int32_t i) { if (noise[i] > threshold) voxels[i] = Air; });
        }
        // The secret layer: only where the public layer has rock.
        for (const size_t o : ores)
        {
            const VoxelGenOre& ore = m_Settings.Ores[o];
            grid(m_Nodes->Ore[o], SaltOre + static_cast<uint32_t>(o));
            const int32_t low = FloorToInt(ore.MinHeight / m_VoxelSize) - origin.y, high = FloorToInt(ore.MaxHeight / m_VoxelSize) - origin.y;
            below([&](size_t i) { return m_Biomes[content.Biome[i]].SoilVoxels; }, [&](int32_t y, int32_t i)
            {
                if (y >= low && y <= high && voxels[i] != Air && noise[i] > ore.Threshold)
                    voxels[i] = m_OreMaterials[o];
            });
        }

        for (const VoxelColumnContent::Placement& placement : content.Placements)
        {
            const VoxelStampModel& model = *placement.Model;
            const glm::ivec3 last = placement.Corner + model.Size - 1;
            if (!placement.FollowGround && (placement.Corner.y > end.y || last.y < origin.y))
                continue;
            for (int32_t z = std::max(origin.z, placement.Corner.z); z <= std::min(end.z, last.z); ++z)
                for (int32_t x = std::max(origin.x, placement.Corner.x); x <= std::min(end.x, last.x); ++x)
                {
                    const glm::ivec2 local(x - placement.Corner.x, z - placement.Corner.z);
                    const size_t c = local.x + static_cast<size_t>(local.y) * model.Size.x;
                    const int32_t base = placement.Corner.y + (placement.FollowGround ? column.Heights[(x - origin.x) + (z - origin.z) * ChunkSize] : 0);
                    const int32_t from = std::max<int32_t>(model.Low[c], origin.y - base), to = std::min<int32_t>(model.High[c], end.y - base);
                    for (int32_t y = from; y <= to; ++y)
                    {
                        const MaterialId material = model.Voxels[local.x + model.Size.x * (y + static_cast<size_t>(model.Size.y) * local.y)];
                        MaterialId& voxel = voxels[VoxelInChunk(x - origin.x, base + y - origin.y, z - origin.z)];
                        if (material != Air && (placement.Replace || voxel == Air))
                            voxel = material;
                    }
                }
        }
        out.Assign(voxels);
    }
}
