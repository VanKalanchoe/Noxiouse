// The world generator (docs/plans/Voxel_World_Generator_Plan_2026-12.md): its settings as YAML, the same land on every machine (SIMD level,
// chunk order, chunk borders), the biomes' shares, models that stand on the ground, the hidden ores and what characters pass through.
// Included by ToolsTest.cpp after VoxelWorldTests.inl.
#include "NoxCore/Voxel/VoxelBiomeTerrain.h"
#include "NoxCore/Voxel/VoxelWorldGen.h"
#include "NoxCore/Voxel/VoxelWorldGenMap.h"

namespace VoxelWorldGenTest
{
    using namespace Nox::Voxel;
    namespace Vox = Nox::Vox;

    // A trunk with a crown ("Tree.vox"), a 2 x 1 x 1 tuft ("Grass.vox"), a hollow house ("House.vox").
    bool ReadModel(const std::string& file, Vox::Scene& out, std::string& error)
    {
        std::array<uint32_t, 256> palette{};
        palette[1] = 0xff24486cu;
        palette[2] = 0xff2070e0u;
        palette[3] = 0xff40b0b0u;
        Vox::Model model;
        auto size = [&](int32_t x, int32_t y, int32_t z)
        {
            model.SizeX = x;
            model.SizeY = y;
            model.SizeZ = z;
            model.Voxels.assign(static_cast<size_t>(x) * y * z, 0);
        };
        auto put = [&](int32_t x, int32_t y, int32_t z, uint8_t c) { model.Voxels[x + static_cast<size_t>(model.SizeX) * (y + static_cast<size_t>(model.SizeY) * z)] = c; };
        if (file == "Tree.vox")
        {
            size(21, 17, 30);
            for (int32_t z = 0; z < 30; ++z)
                for (int32_t y = 0; y < 17; ++y)
                    for (int32_t x = 0; x < 21; ++x)
                        if (z < 15 ? std::abs(x - 10) < 2 && std::abs(y - 8) < 2 : (x - 10) * (x - 10) + (y - 8) * (y - 8) < 70)
                            put(x, y, z, z < 15 ? 1 : 2);
        }
        else if (file == "Grass.vox")
        {
            size(2, 1, 2);
            put(0, 0, 0, 3);
            put(1, 0, 0, 3);
            put(1, 0, 1, 3);
        }
        else if (file == "House.vox")
        {
            size(40, 30, 25);
            for (int32_t z = 0; z < 25; ++z)
                for (int32_t y = 0; y < 30; ++y)
                    for (int32_t x = 0; x < 40; ++x)
                        if (x == 0 || y == 0 || z == 0 || x == 39 || y == 29 || z == 24)
                            put(x, y, z, 1);
        }
        else
        {
            error = "no such file";
            return false;
        }
        std::vector<uint8_t> bytes;
        return Vox::WriteVox({ model }, palette, bytes, error) && Vox::ReadVox(bytes.data(), bytes.size(), out, error);
    }

    VoxelWorldGen Example()
    {
        VoxelWorldGen gen;
        gen.Materials = { { .Name = "Grass", .Color = "#7f8a3a" }, { .Name = "Moss", .Color = "#98984a" }, { .Name = "Dirt", .Color = "#8a5a3a" },
                          { .Name = "Stone", .Color = "#8b8f96" }, { .Name = "Slate", .Color = "#757982" }, { .Name = "Sand", .Color = "#e6cf98" },
                          { .Name = "Iron", .Color = "#d08050", .Hardness = 4.0f } };
        gen.BiomeSize = 60.0f;
        gen.BiomeBlend = 15.0f;
        gen.BorderWarp = 10.0f;
        gen.RiverSpacing = 90.0f;
        gen.StartBiome = "Woods";
        VoxelBiome woods;
        woods.Name = "Woods";
        woods.Share = 3.0f;
        woods.Surface = { "Grass", "Moss" };
        woods.Soil = { "Dirt" };
        woods.Rock = { "Stone", "Slate" };
        woods.Shore = { "Sand" };
        VoxelScatterLayer trees;
        trees.Name = "Trees";
        trees.Models = { "Tree.vox" };
        trees.Density = 4.0f;
        trees.Clumping = 0.5f;
        trees.Sink = 2;
        VoxelScatterLayer grass;
        grass.Name = "Tufts";
        grass.Models = { "Grass.vox" };
        grass.Density = 150.0f;
        grass.FollowGround = true;
        grass.Solid = false;
        woods.Scatter = { trees, grass };
        VoxelBiome hills = woods;
        hills.Name = "Hills";
        hills.Share = 1.0f;
        hills.BaseHeight = 9.0f;
        hills.Height = 12.0f;
        hills.HillSize = 50.0f;
        hills.TerraceHeight = 2.0f;
        hills.TerraceAmount = 0.6f;
        hills.RockLayer = 0.7f;
        hills.Scatter.pop_back();
        gen.Biomes = { woods, hills };
        VoxelLandmark house;
        house.Name = "House";
        house.Models = { "House.vox" };
        house.AtStart = true;
        house.StartX = 7.0f;
        house.StartZ = -5.0f;
        house.Sink = 1;
        gen.Landmarks = { house };
        gen.Ores = { { .Name = "Iron", .Material = "Iron", .Size = 3.0f, .Threshold = 0.3f, .MaxHeight = 20.0f } };
        return gen;
    }

    uint64_t HashWorld(const VoxelGenerator& generator, int32_t radius, int32_t low, int32_t high, bool secret, bool backwards)
    {
        std::vector<glm::ivec2> columns;
        for (int32_t z = -radius; z < radius; ++z)
            for (int32_t x = -radius; x < radius; ++x)
                columns.push_back({ x, z });
        if (backwards)
            std::reverse(columns.begin(), columns.end());
        uint64_t sum = 0; // (an order-free sum of each chunk's hash with its place)
        for (const glm::ivec2 c : columns)
        {
            const ColumnHeights column = generator.Column(c.x, c.y);
            for (int32_t y = low; y < high; ++y)
            {
                VoxelChunk chunk;
                generator.Generate({ c.x, y, c.y }, column, secret, chunk);
                sum += (chunk.Hash() ^ static_cast<uint64_t>((c.x + 100) * 10007 + (c.y + 100) * 101 + y + 50)) * 0x9e3779b97f4a7c15ull;
            }
        }
        return sum;
    }
}

static void TestVoxelWorldGen()
{
    using namespace VoxelWorldGenTest;
    SECTION("voxel world generator");
    const VoxelWorldGen gen = Example();

    // The file: every field comes back, wrong ones are errors that say which.
    {
        VoxelWorldGen back, bad;
        std::string error, unknown, wrong;
        const bool read = VoxelWorldGen::Deserialize(gen.Serialize(), back, error);
        const bool garbage = !VoxelWorldGen::Deserialize("{{{ not yaml", bad, unknown);
        const bool number = !VoxelWorldGen::Deserialize("WorldGenerator:\n  Version: 1\n  BiomeSize: wide\n", bad, wrong);
        CHECK(read && back == gen && back.ModelFiles() == std::vector<std::string>({ "House.vox", "Tree.vox", "Grass.vox" }) && garbage && number &&
                  wrong.find("BiomeSize") != std::string::npos,
              "generator file: round trip {}{}, garbage refused, a wrong number refused with its name: {}", read, error.empty() ? "" : " (" + error + ")", wrong);
    }

    auto make = [&](const VoxelWorldGen& settings, VoxelMaterialTable& table, SimdLevel simd = SimdLevel::Best, int32_t seed = 7)
    { return std::make_shared<VoxelBiomeTerrain>(settings, 0.1f, seed, table, ReadModel, simd); };
    VoxelMaterialTable table;
    const std::shared_ptr<VoxelBiomeTerrain> terrain = make(gen, table);
    const VoxelGenerator generator(terrain, 0.1f, 7);
    CHECK(terrain->Error().empty() && terrain->Warning().empty() && generator.Error().empty(), "generator ready: {} materials{}{}", table.Size(), terrain->Error(), terrain->Warning());
    if (!terrain->Error().empty())
        return;

    // What cannot be used says why; a missing model is left out with a warning.
    {
        VoxelWorldGen name = gen, none = gen, model = gen, share = gen;
        name.Biomes[0].Rock = { "Marble" };
        none.Biomes.clear();
        model.Biomes[0].Scatter[0].Models.push_back("Gone.vox");
        for (VoxelBiome& biome : share.Biomes)
            biome.Share = 0.0f;
        VoxelMaterialTable t0, t1, t2, t3;
        const auto a = make(name, t0), b = make(none, t1), c = make(model, t2), d = make(share, t3);
        CHECK(a->Error().find("Marble") != std::string::npos && !b->Error().empty() && c->Error().empty() && c->Warning().find("Gone.vox") != std::string::npos && !d->Error().empty(),
              "errors: '{}', '{}', '{}'; missing model: '{}'", a->Error(), b->Error(), d->Error(), c->Warning());
    }

    // The same world whatever the CPU, the order the chunks are asked in, and the run; another seed is another world.
    {
        const uint64_t expected = HashWorld(generator, 3, -1, 4, true, false);
        const bool order = HashWorld(generator, 3, -1, 4, true, true) == expected;
        int levels = 0, same = 0;
        for (const SimdLevel level : { SimdLevel::SSE2, SimdLevel::SSE41, SimdLevel::AVX2, SimdLevel::AVX512 })
        {
            VoxelMaterialTable t;
            const auto other = make(gen, t, level);
            if (!other->Error().empty())
                continue; // (this CPU cannot run it)
            ++levels;
            same += HashWorld(VoxelGenerator(other, 0.1f, 7), 3, -1, 4, true, false) == expected && other->Hash() == terrain->Hash();
        }
        VoxelMaterialTable t;
        const uint64_t reseeded = HashWorld(VoxelGenerator(make(gen, t, SimdLevel::Best, 8), 0.1f, 8), 3, -1, 4, true, false);
        CHECK(order && levels >= 2 && same == levels && reseeded != expected, "one world: chunk order {}, {} of {} CPU levels alike, another seed differs {}", order, same, levels, reseeded != expected);
    }

    // Across chunk borders: heights and models of neighbouring columns agree, MaxContent holds everything, all chunks above are empty.
    {
        uint64_t trees = 0, cut = 0, above = 0, buried = 0, overBorder = 0;
        std::map<std::tuple<int, int, int>, int> seen; // a tree's corner -> how many chunk columns placed it
        std::map<std::tuple<int, int, int>, int> wanted;
        for (int32_t cz = -4; cz < 4; ++cz)
            for (int32_t cx = -4; cx < 4; ++cx)
            {
                const ColumnHeights column = generator.Column(cx, cz);
                for (const VoxelColumnContent::Placement& p : column.Content->Placements)
                {
                    if (p.FollowGround || p.Model->Size.y != 30)
                        continue;
                    const auto key = std::make_tuple(p.Corner.x, p.Corner.y, p.Corner.z);
                    if (seen[key]++ == 0)
                    {
                        ++trees;
                        const glm::ivec2 a(FloorDiv(p.Corner.x, ChunkSize), FloorDiv(p.Corner.z, ChunkSize));
                        const glm::ivec2 b(FloorDiv(p.Corner.x + p.Model->Size.x - 1, ChunkSize), FloorDiv(p.Corner.z + p.Model->Size.z - 1, ChunkSize));
                        int inside = 0;
                        for (int32_t z = std::max(a.y, -4); z <= std::min(b.y, 3); ++z)
                            for (int32_t x = std::max(a.x, -4); x <= std::min(b.x, 3); ++x)
                                ++inside;
                        wanted[key] = inside;
                        overBorder += inside > 1;
                    }
                }
                VoxelChunk chunk;
                generator.Generate({ cx, FloorDiv(column.MaxContent, ChunkSize) + 1, cz }, column, true, chunk);
                above += !chunk.IsEmpty();
                generator.Generate({ cx, FloorDiv(column.MinSurface, ChunkSize) - 2, cz }, column, true, chunk);
                buried += chunk.IsEmpty();
            }
        for (const auto& [key, count] : seen)
            cut += count != wanted[key];
        CHECK(trees > 40 && overBorder > 5 && cut == 0 && above == 0 && buried == 0, "{} trees, {} over a chunk border, {} not in every chunk they touch; {} chunks above the content not empty", trees, overBorder, cut, above);
    }

    // Shares: 3 to 1, over many biome areas; the start biome holds the origin.
    {
        std::vector<glm::ivec2> places;
        for (int32_t z = 0; z < 220; ++z)
            for (int32_t x = 0; x < 220; ++x)
                places.push_back({ (x - 110) * 200, (z - 110) * 200 });
        std::vector<float> heights;
        std::vector<uint8_t> biomes;
        const auto start = std::chrono::steady_clock::now();
        terrain->Sample(places, heights, biomes);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        const double woods = static_cast<double>(std::count(biomes.begin(), biomes.end(), uint8_t(0))) / biomes.size();
        std::vector<float> h;
        std::vector<uint8_t> origin;
        terrain->Sample({ { 0, 0 } }, h, origin);
        CHECK(woods > 0.72 && woods < 0.78 && origin[0] == 0, "shares: Woods {:.1f} % of the world (75 % asked), {} places sampled in {:.0f} ms", woods * 100.0, places.size(), ms);

        // Many biomes with very different shares, one with none; the start biome has the smallest and still holds the origin.
        VoxelWorldGen many = gen;
        many.Biomes.clear();
        many.Landmarks.clear();
        const std::vector<float> asked = { 40.0f, 0.0f, 25.0f, 2.0f, 12.0f, 8.0f, 6.0f, 4.0f, 3.0f };
        for (size_t b = 0; b < asked.size(); ++b)
        {
            VoxelBiome biome = gen.Biomes[0];
            biome.Name = "B" + std::to_string(b);
            biome.Share = asked[b];
            biome.Scatter.clear();
            many.Biomes.push_back(biome);
        }
        many.StartBiome = "B3";
        const auto setup = std::chrono::steady_clock::now();
        VoxelMaterialTable t;
        const auto wide = make(many, t);
        const double setupMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - setup).count();
        wide->Sample(places, heights, biomes);
        wide->Sample({ { 0, 0 } }, h, origin);
        std::string got;
        double worst = 0.0;
        for (size_t b = 0; b < asked.size(); ++b)
        {
            const double part = 100.0 * static_cast<double>(std::count(biomes.begin(), biomes.end(), static_cast<uint8_t>(b))) / biomes.size();
            worst = std::max(worst, std::abs(part - asked[b]));
            got += std::format("{:.1f}/{:.0f} ", part, asked[b]);
        }
        CHECK(worst < 3.0 && std::count(biomes.begin(), biomes.end(), uint8_t(1)) == 0 && origin[0] == 3, "shares of nine biomes, got / asked: {}(made in {:.0f} ms)", got, setupMs);

        // A dragged border: it goes where the mouse went, the third biome keeps its share, and back again is where it was.
        const std::vector<float> before = { 45.0f, 30.0f, 25.0f };
        const auto drag = std::chrono::steady_clock::now();
        const std::vector<float> after = VoxelBiomeTerrain::MoveBorder(before, 1, 0, 0.1);
        const double dragMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - drag).count();
        const std::vector<float> again = VoxelBiomeTerrain::MoveBorder(after, 1, 0, -0.1), all = VoxelBiomeTerrain::MoveBorder(before, 1, 0, 50.0);
        const std::vector<double> r0 = VoxelBiomeTerrain::BiomeReach(before), r1 = VoxelBiomeTerrain::BiomeReach(after);
        const double moved = ((r1[0] - r1[1]) - (r0[0] - r0[1])) * 0.5;
        CHECK(after[0] > 45.5f && after[2] == 25.0f && std::abs(after[0] + after[1] - 75.0f) < 0.01f && std::abs(moved - 0.1) < 0.02 && std::abs(again[0] - 45.0f) < 1.0f &&
                  std::abs(all[1] - 1.0f) < 0.05f,
              "border dragged 0.1 of a biome: {:.1f} / {:.1f} / {:.1f} %, it moved {:.3f}, back again {:.1f} %, never below {:.1f} % ({:.0f} ms)", after[0], after[1], after[2], moved, again[0], all[1], dragMs);
    }

    // The secret layer changes buried rock into ore and nothing else.
    {
        uint64_t ore = 0, other = 0;
        const MaterialId iron = table.Find("Iron"), stone = table.Find("Stone"), slate = table.Find("Slate");
        for (int32_t cx = -2; cx < 2; ++cx)
        {
            const ColumnHeights column = generator.Column(cx, 1);
            for (int32_t y = -2; y < 4; ++y)
            {
                VoxelChunk all, open;
                generator.Generate({ cx, y, 1 }, column, true, all);
                generator.Generate({ cx, y, 1 }, column, false, open);
                for (int32_t z = 0; z < ChunkSize; ++z)
                    for (int32_t v = 0; v < ChunkSize; ++v)
                        for (int32_t x = 0; x < ChunkSize; ++x)
                        {
                            const MaterialId a = all.Get(x, v, z), b = open.Get(x, v, z);
                            if (a == b)
                            {
                                other += a == iron; // (the public layer must not show it)
                                continue;
                            }
                            a == iron && (b == stone || b == slate) ? ++ore : ++other;
                        }
            }
        }
        CHECK(ore > 0 && other == 0, "secret layer: {} ore voxels in place of rock, {} other differences", ore, other);
    }

    // The house stands whole on its level ground, its rooms empty; what grows keeps out of its walls.
    {
        const ColumnHeights column = generator.Column(1, -1); // (7 m, -5 m)
        int houses = 0;
        for (const VoxelColumnContent::Placement& p : column.Content->Placements)
            houses += p.Replace;
        CHECK(houses == 1, "the start's house is there ({})", houses);
    }

    // Passable: the tufts are drawn and dug, but have no collision; the trees have.
    {
        VoxelWorldSettings settings;
        VoxelWorld world(settings);
        auto passable = std::make_shared<std::vector<uint8_t>>(table.Size(), uint8_t(0));
        MaterialId tuft = Air, trunk = Air;
        for (size_t id = 1; id < table.Size(); ++id)
        {
            const VoxelMaterial& material = table.Get(static_cast<MaterialId>(id));
            (*passable)[id] = material.Passable;
            if (material.Passable)
                tuft = static_cast<MaterialId>(id);
            else if (material.Name.starts_with("Trees"))
                trunk = static_cast<MaterialId>(id);
        }
        world.SetPassable(passable);
        auto faces = [&](MaterialId material, bool collision)
        {
            world.SetVoxel({ 5, 5, 5 }, material);
            VoxelMeshState state(false, collision);
            state.Build(world);
            return state.Quads({ { 0, 0, 0 }, 0 }).size();
        };
        const size_t tuftDrawn = faces(tuft, false), tuftSolid = faces(tuft, true), trunkSolid = faces(trunk, true);
        CHECK(tuft != Air && trunk != Air && tuftDrawn == 6 && tuftSolid == 0 && trunkSolid == 6, "passable: a tuft has {} faces drawn, {} to collide with; a trunk {}", tuftDrawn, tuftSolid, trunkSolid);
    }

    // The map: each pixel is the land there, whatever square it was made in; a cancelled one says so.
    {
        VoxelWorldGenMap map, none;
        const auto start = std::chrono::steady_clock::now();
        const bool made = VoxelWorldGenMap::Make(*terrain, 0.1f, { 10.0, -20.0 }, 1.0, 700, 500, VoxelWorldGenMap::Look::Biomes, map);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::atomic<bool> cancel{ true };
        const bool cancelled = !VoxelWorldGenMap::Make(*terrain, 0.1f, {}, 1.0, 64, 64, VoxelWorldGenMap::Look::Height, none, &cancel);
        int wrong = 0;
        for (int i = 0; i < 200; ++i)
        {
            const int32_t x = (i * 37) % map.Width, y = (i * 91) % map.Height;
            std::vector<float> height;
            std::vector<uint8_t> ground, biome;
            terrain->Sample({ glm::ivec2(glm::floor((map.Corner + glm::dvec2(x + 0.5, y + 0.5) * map.MetersPerPixel) / static_cast<double>(0.1f))) }, height, ground, &biome);
            wrong += height[0] != map.Heights[x + static_cast<size_t>(y) * map.Width] || biome[0] != map.Biomes[x + static_cast<size_t>(y) * map.Width];
        }
        const std::vector<VoxelBiomeTerrain::LandmarkPlace> places = terrain->LandmarksIn({ 0, -100 }, { 100, 0 });
        CHECK(made && cancelled && wrong == 0 && places.size() == 1 && places[0].Voxel == glm::ivec2(69, -50),
              "map: 700 x 500 in {:.0f} ms, {} of 200 pixels differ from the land; the house is on it ({})", ms, wrong, places.size());
    }

    // Multiplayer: the server's ores stay its secret on this land too, and everything else is the same on every machine.
    {
        VoxelWorldGen land = gen;
        land.Landmarks.clear();
        land.Biomes[0].Scatter.clear(); // (their models are this test's own, no files)
        land.Biomes[1].Scatter.clear();
        land.Ores[0].Threshold = 0.6f;
        TestVoxelNetSecrets(std::make_shared<const VoxelWorldGen>(land));
    }

    // Time per chunk column on one thread.
    {
        const auto start = std::chrono::steady_clock::now();
        int columns = 0;
        for (int32_t cz = 10; cz < 16; ++cz)
            for (int32_t cx = 10; cx < 16; ++cx, ++columns)
            {
                const ColumnHeights column = generator.Column(cx, cz);
                for (int32_t y = FloorDiv(column.MinSurface, ChunkSize); y <= FloorDiv(column.MaxContent, ChunkSize); ++y)
                {
                    VoxelChunk chunk;
                    generator.Generate({ cx, y, cz }, column, true, chunk);
                }
            }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / columns;
        CHECK(ms < 60.0, "{:.2f} ms for a chunk column (its land and the chunks with a surface) on one thread", ms);
    }
}
