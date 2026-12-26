// Voxel world (docs/plans/Voxel_Plan_2026-11.md §5, VX1): chunks, palettes, encoding, the material table, the generator, the world map and
// stamping a .vox. Included by ToolsTest.cpp (CHECK as there).
#include "NoxCore/Voxel/VoxelBrush.h"
#include <cstring>
#include "NoxCore/Voxel/VoxelChunk.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Voxel/VoxelChunkMesher.h"
#include "NoxCore/Voxel/VoxelDebris.h"
#include "NoxCore/Voxel/VoxelCollision.h"
#include "NoxCore/Voxel/VoxelEdits.h"
#include "NoxCore/Voxel/VoxelGpuData.h"
#include "NoxCore/Voxel/VoxelGenerator.h"
#include "NoxCore/Voxel/VoxelMaterialTable.h"
#include "NoxCore/Voxel/VoxelMeshState.h"
#include "NoxCore/Voxel/VoxelNetSync.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"
#include "NoxCore/Voxel/VoxelRayBoxes.h"
#include "NoxCore/Voxel/VoxelStamp.h"
#include "NoxCore/Voxel/VoxelWorld.h"
#include "NoxCore/Voxel/MeshVoxelizer.h"
#include "NoxCore/Voxel/VoxWriter.h"
#include "NoxCore/Voxel/VoxelConnectivity.h"
#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <deque>
#include <map>
#include <set>
#include <tuple>

#include <random>
#include <thread>

namespace VoxelWorldTest
{
    using namespace Nox::Voxel;

    // A dense reference: the voxels as a plain array, compared voxel by voxel against a chunk.
    bool SameAsDense(const VoxelChunk& chunk, const std::vector<MaterialId>& dense)
    {
        for (int32_t z = 0; z < ChunkSize; ++z)
            for (int32_t y = 0; y < ChunkSize; ++y)
                for (int32_t x = 0; x < ChunkSize; ++x)
                    if (chunk.Get(x, y, z) != dense[VoxelInChunk(x, y, z)])
                        return false;
        return true;
    }

    // Terrain-like content: solid below a wavy height, a few materials, some air pockets -- uniform, empty and full bricks.
    std::vector<MaterialId> TerrainLike(std::mt19937& rng, int materials)
    {
        std::vector<MaterialId> dense(ChunkVoxels, Air);
        std::uniform_int_distribution<int> pick(1, materials);
        const int base = 20 + static_cast<int>(rng() % 20);
        for (int32_t z = 0; z < ChunkSize; ++z)
            for (int32_t x = 0; x < ChunkSize; ++x)
            {
                const int height = base + static_cast<int>(6.0 * std::sin(x * 0.2) + 4.0 * std::cos(z * 0.15));
                for (int32_t y = 0; y < std::min(height, ChunkSize); ++y)
                    dense[VoxelInChunk(x, y, z)] = y < height - 4 ? 1 : static_cast<MaterialId>(pick(rng));
            }
        for (int i = 0; i < 2000; ++i)
            dense[rng() % ChunkVoxels] = Air;
        return dense;
    }
}

static void TestVoxelChunk()
{
    using namespace VoxelWorldTest;
    SECTION("voxel chunk");

    // Keys: chunk positions round-trip through the 64-bit key, negatives included; the floor division puts voxel -1 in chunk -1.
    {
        std::mt19937 rng(3);
        int ok = 0, rounds = 10000;
        for (int i = 0; i < rounds; ++i)
        {
            const glm::ivec3 c(static_cast<int>(rng() % (2 * ChunkCoordLimit)) - ChunkCoordLimit, static_cast<int>(rng() % 2000) - 1000,
                               static_cast<int>(rng() % (2 * ChunkCoordLimit)) - ChunkCoordLimit);
            ok += ChunkFromKey(ChunkKey(c)) == c;
        }
        CHECK(ok == rounds && ChunkOf(glm::ivec3(-1, 63, 64)) == glm::ivec3(-1, 0, 1) && LocalOf(glm::ivec3(-1, 63, 64)) == glm::ivec3(63, 63, 0),
              "chunk keys round-trip ({} of {}), voxel -1 in chunk -1 at 63", ok, rounds);
    }

    // Random edits against a dense reference; bricks start empty, become full, and Compact turns uniform ones back.
    {
        std::mt19937 rng(11);
        VoxelChunk chunk;
        std::vector<MaterialId> dense(ChunkVoxels, Air);
        for (int i = 0; i < 200000; ++i)
        {
            const int32_t x = rng() % ChunkSize, y = rng() % ChunkSize, z = rng() % 16;
            const MaterialId material = static_cast<MaterialId>(rng() % 6);
            chunk.Set(x, y, z, material);
            dense[VoxelInChunk(x, y, z)] = material;
        }
        const bool sameBefore = SameAsDense(chunk, dense);
        const uint64_t hashBefore = chunk.Hash();
        chunk.FillBrick(BrickInChunk(7, 7, 7), 4);
        for (int32_t z = 56; z < 64; ++z)
            for (int32_t y = 56; y < 64; ++y)
                for (int32_t x = 56; x < 64; ++x)
                    dense[VoxelInChunk(x, y, z)] = 4;
        chunk.Compact();
        CHECK(sameBefore && SameAsDense(chunk, dense) && chunk.GetBrickKind(BrickInChunk(0, 0, 4)) == BrickKind::Empty &&
                  chunk.GetBrickKind(BrickInChunk(7, 7, 7)) == BrickKind::Uniform && chunk.GetBrickKind(BrickInChunk(0, 0, 0)) == BrickKind::Full &&
                  chunk.Palette().size() <= 6 && chunk.IndexBytes() == 1 && hashBefore != chunk.Hash(),
              "200000 random edits match a dense reference; bricks empty / uniform / full; palette {} entries", chunk.Palette().size());
    }

    // Assign / Read round trip; the hash depends on the voxels only (not the palette's order).
    {
        std::mt19937 rng(21);
        const std::vector<MaterialId> dense = TerrainLike(rng, 5);
        VoxelChunk assigned, edited;
        assigned.Assign(dense);
        for (int32_t z = ChunkSize - 1; z >= 0; --z) // another order: another palette order
            for (int32_t y = ChunkSize - 1; y >= 0; --y)
                for (int32_t x = ChunkSize - 1; x >= 0; --x)
                    edited.Set(x, y, z, dense[VoxelInChunk(x, y, z)]);
        std::vector<MaterialId> back(ChunkVoxels);
        assigned.Read(back);
        int uniform = 0, empty = 0, full = 0;
        for (int32_t b = 0; b < BrickCount; ++b)
        {
            uniform += assigned.GetBrickKind(b) == BrickKind::Uniform;
            empty += assigned.GetBrickKind(b) == BrickKind::Empty;
            full += assigned.GetBrickKind(b) == BrickKind::Full;
        }
        CHECK(back == dense && SameAsDense(edited, dense) && assigned.Hash() == edited.Hash() && assigned.Palette() != edited.Palette() &&
                  uniform > 0 && empty > 0 && full > 0,
              "assign / read round trip; same hash from another palette order; bricks: {} uniform, {} empty, {} full", uniform, empty, full);
    }

    // Occupancy masks: word z, bit y * 8 + x, solid = not air.
    {
        std::mt19937 rng(31);
        const std::vector<MaterialId> dense = TerrainLike(rng, 3);
        VoxelChunk chunk;
        chunk.Assign(dense);
        int right = 0;
        for (int32_t b = 0; b < BrickCount; ++b)
        {
            const auto words = chunk.BrickOccupancy(b);
            const int32_t bx = b % BricksPerAxis, by = (b / BricksPerAxis) % BricksPerAxis, bz = b / (BricksPerAxis * BricksPerAxis);
            bool same = true;
            for (int32_t z = 0; z < BrickSize; ++z)
                for (int32_t y = 0; y < BrickSize; ++y)
                    for (int32_t x = 0; x < BrickSize; ++x)
                        same &= ((words[z] >> (y * 8 + x)) & 1) == (dense[VoxelInChunk(bx * 8 + x, by * 8 + y, bz * 8 + z)] != Air ? 1u : 0u);
            right += same;
        }
        CHECK(right == BrickCount, "occupancy masks of {} bricks match the voxels", right);
    }

    // More than 256 materials: unused entries dropped first; still too many -> two-byte indices; Compact goes back to one byte.
    {
        VoxelChunk chunk;
        std::vector<MaterialId> dense(ChunkVoxels, Air);
        // 200 materials placed, then overwritten: their entries unused.
        for (int i = 0; i < 200; ++i)
            chunk.Set(i % 64, 0, i / 64, static_cast<MaterialId>(1000 + i));
        for (int i = 0; i < 200; ++i)
            chunk.Set(i % 64, 0, i / 64, Air);
        // 255 live materials fit one byte after dropping the 200 dead ones.
        for (int i = 0; i < 255; ++i)
        {
            chunk.Set(i % 64, 1, i / 64, static_cast<MaterialId>(2000 + i));
            dense[VoxelInChunk(i % 64, 1, i / 64)] = static_cast<MaterialId>(2000 + i);
        }
        const bool stayedNarrow = chunk.IndexBytes() == 1 && SameAsDense(chunk, dense);
        // 300 live materials need two bytes.
        for (int i = 0; i < 300; ++i)
        {
            chunk.Set(i % 64, 2, i / 64, static_cast<MaterialId>(5000 + i));
            dense[VoxelInChunk(i % 64, 2, i / 64)] = static_cast<MaterialId>(5000 + i);
        }
        const bool widened = chunk.IndexBytes() == 2 && SameAsDense(chunk, dense);
        const uint64_t hashWide = chunk.Hash();
        for (int i = 0; i < 300; ++i)
        {
            chunk.Set(i % 64, 2, i / 64, Air);
            dense[VoxelInChunk(i % 64, 2, i / 64)] = Air;
        }
        chunk.Compact();
        CHECK(stayedNarrow && widened && chunk.IndexBytes() == 1 && chunk.Palette().size() == 256 && SameAsDense(chunk, dense) && hashWide != chunk.Hash(),
              "palette: 255 live of 455 used stays one byte, 555 live widen to two, compact back to one byte ({} entries)", chunk.Palette().size());
    }

    // Encode / decode: the same voxels, revision and hash, one- and two-byte palettes; a terrain chunk compresses well.
    {
        std::mt19937 rng(41);
        int ok = 0, rounds = 6;
        size_t terrainBytes = 0;
        for (int round = 0; round < rounds; ++round)
        {
            std::vector<MaterialId> dense = TerrainLike(rng, round < 3 ? 6 : 1);
            if (round >= 3) // a colourful chunk: 600 materials (two-byte indices)
                for (int i = 0; i < 600; ++i)
                    dense[rng() % ChunkVoxels] = static_cast<MaterialId>(100 + i);
            VoxelChunk chunk, back;
            chunk.Assign(dense);
            chunk.Set(1, 2, 3, 7);
            dense[VoxelInChunk(1, 2, 3)] = 7;
            const std::vector<uint8_t> bytes = chunk.Encode();
            std::string error;
            const bool decoded = VoxelChunk::Decode(bytes, back, error);
            ok += decoded && SameAsDense(back, dense) && back.Hash() == chunk.Hash() && back.Revision() == chunk.Revision() &&
                  back.IndexBytes() == (round >= 3 ? 2u : 1u);
            if (round == 0)
                terrainBytes = bytes.size();
        }
        VoxelChunk empty, emptyBack;
        std::string error;
        const std::vector<uint8_t> emptyBytes = empty.Encode();
        CHECK(ok == rounds && VoxelChunk::Decode(emptyBytes, emptyBack, error) && emptyBack.IsEmpty() && terrainBytes < 40000 && emptyBytes.size() < 64,
              "encode / decode {} of {} (one- and two-byte palettes); terrain chunk {} bytes (of {} voxels), empty chunk {} bytes", ok, rounds,
              terrainBytes, ChunkVoxels, emptyBytes.size());
    }

    // Damaged data is refused, never crashes: every truncation, random byte flips, and a hand-made bad palette.
    {
        std::mt19937 rng(51);
        VoxelChunk chunk;
        chunk.Assign(TerrainLike(rng, 4));
        const std::vector<uint8_t> bytes = chunk.Encode();
        int truncatedRefused = 0;
        for (size_t size = 0; size < bytes.size(); size += 7)
        {
            VoxelChunk out;
            std::string error;
            truncatedRefused += !VoxelChunk::Decode(std::span<const uint8_t>(bytes.data(), size), out, error);
        }
        int read = 0, refused = 0;
        for (int i = 0; i < 2000; ++i)
        {
            std::vector<uint8_t> damaged = bytes;
            for (int flips = 0; flips < 1 + static_cast<int>(rng() % 4); ++flips)
                damaged[rng() % damaged.size()] ^= static_cast<uint8_t>(1 + rng() % 255);
            VoxelChunk out;
            std::string error;
            (VoxelChunk::Decode(damaged, out, error) ? read : refused)++;
        }
        CHECK(truncatedRefused == static_cast<int>((bytes.size() + 6) / 7) && read + refused == 2000,
              "every truncation refused ({}); 2000 damaged copies: {} read, {} refused, none crashed", truncatedRefused, read, refused);
    }
}

static void TestVoxelGenerator()
{
    using namespace VoxelWorldTest;
    SECTION("voxel material table + generator");

    // Material table: YAML round trip (every field), ids kept, air implied; malformed files refused; nearest look.
    {
        VoxelMaterialTable table;
        const VoxelGeneratorSettings terrain = MakeDefaultTerrain(table);
        VoxelMaterial lamp;
        lamp.Name = "Lamp";
        lamp.BaseColor = glm::vec4(1.0f, 0.8f, 0.4f, 1.0f);
        lamp.Emission = glm::vec3(1.0f, 0.8f, 0.4f);
        lamp.EmissionStrength = 12.5f;
        lamp.TopTexture = 0x1234567890abcdefull;
        lamp.FootstepSurface = "Glass";
        const MaterialId lampId = table.Add(lamp);
        VoxelMaterialTable back;
        std::string error;
        const bool read = VoxelMaterialTable::Deserialize(table.Serialize(), back, error);
        bool same = read && back.Size() == table.Size();
        for (size_t id = 0; same && id < table.Size(); ++id)
            same = back.Get(static_cast<MaterialId>(id)) == table.Get(static_cast<MaterialId>(id));
        VoxelMaterialTable bad;
        const bool gapRefused = !VoxelMaterialTable::Deserialize("VoxelMaterials:\n  - {Id: 2, Name: x, BaseColor: [1,1,1,1], Emission: [0,0,0]}\n", bad, error);
        const bool shapeRefused = !VoxelMaterialTable::Deserialize("VoxelMaterials:\n  - {Id: 1, Name: x, BaseColor: [1,1], Emission: [0,0,0]}\n", bad, error);
        const bool garbageRefused = !VoxelMaterialTable::Deserialize("{{{ not yaml", bad, error);
        VoxelMaterial greyish;
        greyish.BaseColor = glm::vec4(0.31f, 0.29f, 0.30f, 1.0f);
        VoxelMaterial glowing = greyish;
        glowing.Emission = glm::vec3(1.0f);
        glowing.EmissionStrength = 3.0f;
        CHECK(same && gapRefused && shapeRefused && garbageRefused && table.Nearest(greyish) == terrain.BulkMaterial && table.Nearest(glowing) == lampId &&
                  table.Find("Dirt") == terrain.SubsurfaceMaterial && table.Get(0).Name == "Air",
              "material table: YAML round trip of {} materials, gaps / bad vectors / garbage refused, nearest: grey -> Stone, a glow -> Lamp", table.Size());
    }

    VoxelMaterialTable table;
    const VoxelGeneratorSettings settings = MakeDefaultTerrain(table);

    // Settings: YAML round trip, binary hash stable and sensitive; a tree that cannot be read is reported.
    {
        VoxelGeneratorSettings back;
        std::string error;
        const bool read = VoxelGeneratorSettings::Deserialize(settings.Serialize(), back, error);
        VoxelGeneratorSettings changed = settings;
        changed.Ores[0].Threshold += 0.01f;
        VoxelGeneratorSettings broken = settings;
        broken.CaveTree = "this is not a node tree";
        VoxelGenerator brokenGenerator(broken, 0.1f, 1);
        VoxelGenerator good(settings, 0.1f, 1);
        CHECK(read && back == settings && back.Hash() == settings.Hash() && changed.Hash() != settings.Hash() && good.IsValid() && !brokenGenerator.IsValid() &&
                  brokenGenerator.Error().find("caves") != std::string::npos,
              "generator settings: round trip and hash; an unreadable cave tree reported ('{}')", brokenGenerator.Error());
    }

    // Determinism: the same seed gives the same chunks on every SIMD level (strict floating point); another seed other chunks.
    {
        const std::vector<glm::ivec3> chunks = { { 0, 0, 0 }, { 0, -1, 0 }, { 3, -2, -5 }, { -7, -1, 2 }, { 1000, -3, -2000 } };
        auto hashes = [&](SimdLevel level, int32_t seed)
        {
            VoxelGenerator generator(settings, 0.1f, seed, level);
            std::vector<uint64_t> out;
            for (const glm::ivec3& c : chunks)
            {
                VoxelChunk chunk;
                generator.Generate(c, true, chunk);
                out.push_back(chunk.Hash());
            }
            return out;
        };
        const std::vector<uint64_t> best = hashes(SimdLevel::Best, 7);
        // Every level this build and this CPU have (x86 builds: SSE2, SSE4.1, AVX2, AVX-512 -- no scalar; AVX-512 only where the CPU has
        // it: a forced level the CPU lacks is refused, never run).
        int levelsSame = 0, levelsBuilt = 0;
        std::string levelNames, skipped;
        for (auto [level, name] : { std::pair{ SimdLevel::Scalar, "scalar" }, std::pair{ SimdLevel::SSE2, "SSE2" }, std::pair{ SimdLevel::SSE41, "SSE4.1" },
                                    std::pair{ SimdLevel::AVX2, "AVX2" }, std::pair{ SimdLevel::AVX512, "AVX-512" } })
        {
            if (!VoxelGenerator(settings, 0.1f, 7, level).IsValid())
            {
                skipped += std::string(skipped.empty() ? "" : ", ") + name;
                continue;
            }
            ++levelsBuilt;
            const bool same = hashes(level, 7) == best;
            levelsSame += same;
            levelNames += std::string(levelNames.empty() ? "" : " / ") + name + (same ? "" : " (DIFFERS)");
        }
        VoxelGenerator scalar(settings, 0.1f, 7, SimdLevel::Scalar);
        const std::vector<uint64_t> again = hashes(SimdLevel::Best, 7);
        const std::vector<uint64_t> otherSeed = hashes(SimdLevel::Best, 8);
        int differ = 0;
        for (size_t i = 0; i < best.size(); ++i)
            differ += best[i] != otherSeed[i];
        CHECK(levelsBuilt >= 2 && levelsSame == levelsBuilt && again == best && differ >= 3 &&
                  (scalar.IsValid() || scalar.Error().find("not built") != std::string::npos),
              "determinism: {} chunks bit-identical on {} ({} levels; not built / not on this CPU: {}), repeatable; another seed changes {}", chunks.size(),
              levelNames, levelsBuilt, skipped.empty() ? "none" : skipped, differ);
    }

    // Terrain rules: air above each column's surface, the surface material on it, subsurface below, bulk deeper (caves stay
    // CaveTopDepth below; ore only where bulk would be); a chunk above the column is empty, one deep below without caves / ore is bulk.
    {
        VoxelGenerator generator(settings, 0.1f, 42);
        const int32_t subsurface = 30, caveTop = 40; // 3 m / 4 m at 10 cm
        int rulesBroken = 0, carved = 0, ore = 0, checkedChunks = 0, columns = 0;
        ColumnHeights column;
        // Columns along x until caves showed up (a cave is ~30 m across: one 6.4 m column may hold none), every rule checked in each.
        for (int32_t cx = 0; cx < 24 && (carved == 0 || columns < 2); ++cx, ++columns)
        {
        column = generator.Column(cx, -3);
        for (int32_t cy = FloorDiv(column.MinSurface, ChunkSize) - 3; cy <= FloorDiv(column.MaxSurface, ChunkSize) + 1; ++cy)
        {
            VoxelChunk chunk;
            generator.Generate(glm::ivec3(cx, cy, -3), column, true, chunk);
            ++checkedChunks;
            for (int32_t z = 0; z < ChunkSize; ++z)
                for (int32_t x = 0; x < ChunkSize; ++x)
                {
                    const int32_t h = column.Heights[x + z * ChunkSize];
                    for (int32_t y = 0; y < ChunkSize; ++y)
                    {
                        const int32_t wy = cy * ChunkSize + y;
                        const MaterialId m = chunk.Get(x, y, z);
                        bool ok;
                        if (wy > h) ok = m == Air;
                        else if (wy == h) ok = m == settings.SurfaceMaterial;
                        else if (wy > h - subsurface) ok = m == settings.SubsurfaceMaterial;
                        else if (wy > h - caveTop) ok = m == settings.BulkMaterial || m == settings.Ores[0].Material;
                        else ok = m == settings.BulkMaterial || m == settings.Ores[0].Material || m == Air;
                        rulesBroken += !ok;
                        carved += wy < h && m == Air;
                        ore += m == settings.Ores[0].Material;
                    }
                }
        }
        }
        VoxelGeneratorSettings plain = settings;
        plain.CaveTree.clear();
        plain.Ores.clear();
        VoxelGenerator plainGenerator(plain, 0.1f, 42);
        VoxelChunk high, deep;
        plainGenerator.Generate(glm::ivec3(2, column.MaxSurface / ChunkSize + 3, -3), false, high);
        plainGenerator.Generate(glm::ivec3(2, column.MinSurface / ChunkSize - 4, -3), false, deep);
        bool deepBulk = true;
        for (int32_t b = 0; b < BrickCount; ++b)
            deepBulk &= deep.GetBrickKind(b) == BrickKind::Uniform && deep.GetBrickMaterial(b) == plain.BulkMaterial;
        CHECK(rulesBroken == 0 && carved > 0 && ore > 0 && high.IsEmpty() && deepBulk,
              "terrain rules hold in {} chunks of {} columns: {} cave voxels, {} ore; above empty, deep wholly bulk", checkedChunks, columns, carved, ore);
    }

    // The secret layer only adds ore where the public layer has bulk (a client without it sees bulk there).
    {
        VoxelGenerator generator(settings, 0.1f, 5);
        int mismatches = 0, revealedOre = 0;
        for (int32_t cy = -4; cy <= -1; ++cy)
        {
            VoxelChunk publicOnly, withSecret;
            generator.Generate(glm::ivec3(1, cy, 1), false, publicOnly);
            generator.Generate(glm::ivec3(1, cy, 1), true, withSecret);
            std::vector<MaterialId> a(ChunkVoxels), b(ChunkVoxels);
            publicOnly.Read(a);
            withSecret.Read(b);
            for (int32_t i = 0; i < ChunkVoxels; ++i)
            {
                if (a[i] == b[i])
                    continue;
                const bool oreInBulk = a[i] == settings.BulkMaterial && b[i] == settings.Ores[0].Material;
                mismatches += !oreInBulk;
                revealedOre += oreInBulk;
            }
        }
        CHECK(mismatches == 0 && revealedOre > 0, "secret layer: {} ore voxels, all inside public bulk ({} other differences)", revealedOre, mismatches);
    }

    // Voxel size: the same generator at 1 m blocks (Minecraft-style) gives the same hills in metres as at 10 cm.
    {
        VoxelGenerator tiny(settings, 0.1f, 9), blocks(settings, 1.0f, 9);
        const ColumnHeights tinyColumn = tiny.Column(0, 0);   // 6.4 m x 6.4 m
        const ColumnHeights blockColumn = blocks.Column(0, 0); // 64 m x 64 m
        double worst = 0.0;
        for (int32_t z = 0; z < 6; ++z)
            for (int32_t x = 0; x < 6; ++x)
            {
                // Block (x, z)'s centre is (x + 0.5) m: the 10 cm voxel 10 x + 5 starts there, 10 x + 4 ends there -- compare with both.
                const double blockTop = (blockColumn.Heights[x + z * ChunkSize] + 1) * 1.0;
                const double a = (tinyColumn.Heights[(10 * x + 4) + (10 * z + 4) * ChunkSize] + 1) * 0.1;
                const double b = (tinyColumn.Heights[(10 * x + 5) + (10 * z + 5) * ChunkSize] + 1) * 0.1;
                worst = std::max(worst, std::min(std::abs(blockTop - a), std::abs(blockTop - b)));
            }
        CHECK(worst <= 1.1, "voxel size: 1 m blocks follow the 10 cm terrain within a block ({:.2f} m at worst)", worst);
    }
}

static void TestVoxelWorld()
{
    using namespace VoxelWorldTest;
    namespace Vox = Nox::Vox;
    SECTION("voxel world + stamping");
    VoxelMaterialTable table;
    const VoxelGeneratorSettings settings = MakeDefaultTerrain(table);
    VoxelWorldSettings worldSettings;
    worldSettings.Seed = 77;
    auto generator = std::make_shared<VoxelGenerator>(settings, worldSettings.VoxelSize, worldSettings.Seed);

    // A generated 10 cm terrain in memory (VX1's "done when"): a region loaded on worker threads equals the same chunks loaded one by
    // one; vertical limits respected.
    {
        VoxelWorld parallel(worldSettings, generator), serial(worldSettings, generator);
        const glm::ivec3 low(-4, -6, -4), high(3, 2, 3);
        const auto start = std::chrono::steady_clock::now();
        const size_t added = parallel.LoadRegion(low, high);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        int same = 0;
        parallel.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& chunk) { same += serial.Load(c)->Hash() == chunk.Hash(); });
        size_t solidChunks = 0;
        parallel.ForEachChunk([&](const glm::ivec3&, const VoxelChunk& chunk) { solidChunks += !chunk.IsEmpty(); });
        VoxelWorld limits(worldSettings, generator);
        const bool limitsKept = limits.Load(glm::ivec3(0, limits.MaxChunkY() + 1, 0)) == nullptr && limits.Load(glm::ivec3(0, limits.MinChunkY() - 1, 0)) == nullptr &&
                                limits.MinChunkY() == -80 && limits.MaxChunkY() == 79 && limits.LoadRegion(glm::ivec3(0, 70, 0), glm::ivec3(0, 90, 0)) == 10;
        CHECK(added == 8 * 9 * 8 && same == static_cast<int>(added) && solidChunks > 0 && limitsKept,
              "region of {} chunks ({} with voxels, {:.1f} x {:.1f} m) generated in {:.0f} ms on worker threads, {:.1f} MB; same as one by one; -512 .. 512 m kept",
              added, solidChunks, 8 * 6.4, 8 * 6.4, ms, parallel.MemoryBytes() / (1024.0 * 1024.0));
    }

    // Voxels across chunk borders and negative coordinates; a set voxel reads back and lands in the right chunk.
    {
        VoxelWorld world(worldSettings); // no generator: empty chunks
        std::mt19937 rng(61);
        std::vector<std::pair<glm::ivec3, MaterialId>> writes;
        for (int i = 0; i < 20000; ++i)
        {
            const glm::ivec3 v(static_cast<int>(rng() % 400) - 200, static_cast<int>(rng() % 400) - 200, static_cast<int>(rng() % 400) - 200);
            const MaterialId m = static_cast<MaterialId>(1 + rng() % 9);
            world.SetVoxel(v, m);
            writes.emplace_back(v, m);
        }
        std::map<std::tuple<int, int, int>, MaterialId> last;
        for (const auto& [v, m] : writes)
            last[{ v.x, v.y, v.z }] = m;
        int right = 0;
        for (const auto& [key, m] : last)
        {
            const glm::ivec3 v(std::get<0>(key), std::get<1>(key), std::get<2>(key));
            const VoxelChunk* chunk = world.Find(ChunkOf(v));
            const glm::ivec3 local = LocalOf(v);
            right += world.GetVoxel(v) == m && chunk && chunk->Get(local.x, local.y, local.z) == m;
        }
        CHECK(right == static_cast<int>(last.size()) && world.GetVoxel(glm::ivec3(5000, 0, 0)) == Air,
              "{} voxels set across {} chunks (negative coordinates, borders) read back", right, world.ChunkCount());
    }

    // Stamping: placement by hand (identity and a 90 degree turn), every rotation keeps the voxels and their shape; materials added once,
    // reused on a second stamp, or mapped to the nearest; emission as the import computes it.
    {
        Vox::Scene scene;
        scene.Palette = Vox::DefaultPalette();
        scene.Palette[1] = 0xff0000ffu; // red
        scene.Palette[2] = 0xff00ff00u; // green
        scene.Materials[2].Type = Vox::MaterialType::Emit;
        scene.Materials[2].Emission = 0.5f;
        scene.Materials[2].Flux = 1.0f;
        Vox::Model model;
        model.SizeX = 3; model.SizeY = 2; model.SizeZ = 4;
        model.Voxels.assign(24, 0);
        model.Voxels[0] = 1;                       // (0, 0, 0)
        model.Voxels[2 + 3 * (1 + 2 * 3)] = 2;     // (2, 1, 3)
        model.Voxels[1 + 3 * (0 + 2 * 2)] = 1;     // (1, 0, 2)
        model.VoxelCount = 3;
        scene.Models.push_back(model);
        Vox::Instance instance;
        instance.Translation = { 10, 20, 30 };
        scene.Instances.push_back(instance);

        // Identity: centre (v + 0.5 - (1, 1, 2)) + t; engine (x, z, -y), floored.
        const glm::ivec3 expected0(9, 28, -20);  // v (0,0,0): centre (9.5, 19.5, 28.5) -> (9, 28, floor(-19.5) = -20)
        const glm::ivec3 expected1(11, 31, -21); // v (2,1,3): centre (11.5, 20.5, 31.5) -> (11, 31, -21)
        const bool identity = StampedCell(scene, instance, 0, 0, 0) == expected0 && StampedCell(scene, instance, 2, 1, 3) == expected1;
        // 90 degrees about MagicaVoxel's z: x' = -y, y' = x (rows: x <- -y, y <- x, z <- z).
        Vox::Instance turned = instance;
        turned.Rotate.Column = { 1, 0, 2 };
        turned.Rotate.Sign = { -1, 1, 1 };
        const bool turn = StampedCell(scene, turned, 2, 1, 3) == glm::ivec3(9, 31, -22); // local (1.5, 0.5, 1.5) -> (-0.5, 1.5, 1.5) + t

        int rotationsOk = 0, rotations = 0;
        for (int byte = 0; byte < 128; ++byte)
        {
            Vox::Rotation rotation;
            if (!Vox::Rotation::FromByte(static_cast<uint8_t>(byte), rotation))
                continue;
            ++rotations;
            Vox::Instance placed = instance;
            placed.Rotate = rotation;
            std::set<std::tuple<int, int, int>> cells;
            glm::ivec3 lo(1 << 30), hi(-(1 << 30));
            Vox::Model full = model;
            full.Voxels.assign(24, 1);
            Vox::Scene fullScene = scene;
            fullScene.Models[0] = full;
            for (int32_t z = 0; z < 4; ++z)
                for (int32_t y = 0; y < 2; ++y)
                    for (int32_t x = 0; x < 3; ++x)
                    {
                        const glm::ivec3 c = StampedCell(fullScene, placed, x, y, z);
                        cells.insert({ c.x, c.y, c.z });
                        lo = glm::min(lo, c);
                        hi = glm::max(hi, c);
                    }
            const glm::ivec3 extent = hi - lo + glm::ivec3(1);
            rotationsOk += cells.size() == 24 && extent.x * extent.y * extent.z == 24; // a solid box stays a solid box, no two voxels in one cell
        }

        VoxelWorld world(worldSettings); // empty world
        VoxelMaterialTable stampTable;
        StampOptions options;
        options.Pivot = StampPivot::FileOrigin;
        options.Origin = glm::ivec3(100, 0, -100);
        const StampResult first = StampVoxScene(world, stampTable, scene, options);
        const size_t tableAfterFirst = stampTable.Size();
        const StampResult second = StampVoxScene(world, stampTable, scene, options);
        const VoxelMaterial& green = stampTable.Get(first.Mapping[2]);
        const bool placed = world.GetVoxel(expected0 + options.Origin) == first.Mapping[1] && world.GetVoxel(expected1 + options.Origin) == first.Mapping[2];
        VoxelMaterialTable nearestTable;
        MakeDefaultTerrain(nearestTable); // grass, dirt, stone, ore -- none red
        StampOptions nearest = options;
        nearest.Materials = StampMaterials::Nearest;
        const size_t nearestBefore = nearestTable.Size();
        const StampResult mapped = StampVoxScene(world, nearestTable, scene, nearest);
        StampOptions bottom;
        const StampResult centred = StampVoxScene(world, stampTable, scene, bottom);
        CHECK(identity && turn && rotationsOk == rotations && rotations == 48 && placed && first.Voxels == 3 && tableAfterFirst == 3 &&
                  stampTable.Size() == 3 && second.Mapping == first.Mapping && std::abs(green.EmissionStrength - 0.5f * 4.0f) < 1e-6f &&
                  nearestTable.Size() == nearestBefore && mapped.Mapping[1] != Air && centred.Min.y == 0 && centred.Min.x + centred.Max.x <= 1,
              "stamp: placement by hand, {} rotations keep a box, materials added once ({} entries) and reused, nearest maps without adding, emission {}",
              rotations, stampTable.Size() - 1, green.EmissionStrength);
    }
}

// VX2: the GPU layout (VoxelGpuData.h) and the shaders' ray walk, checked on the CPU: what the brick pool holds reads back as the world's
// voxels, the surface list keeps every brick a camera can see, and both primary-visibility candidates -- one brick box at a time (the
// raster pass's fragment shader) and the whole world (the compute rays) -- hit the voxel a plain one-voxel-at-a-time walk hits.
static void TestVoxelGpuData()
{
    using namespace VoxelWorldTest;
    namespace Gpu = Nox::Voxel::Gpu;
    SECTION("voxel GPU layout + ray walk");

    VoxelMaterialTable table;
    const VoxelGeneratorSettings settings = MakeDefaultTerrain(table);
    VoxelWorldSettings worldSettings;
    worldSettings.Seed = 4242;
    auto generator = std::make_shared<VoxelGenerator>(settings, worldSettings.VoxelSize, worldSettings.Seed);
    VoxelWorld world(worldSettings, generator);
    world.LoadRegion(glm::ivec3(-2, -4, -2), glm::ivec3(1, 3, 1));
    // A chunk whose palette outgrew one byte (300 materials) floating above the terrain, and loose voxels (full bricks of every kind).
    std::mt19937 rng(9);
    for (int i = 0; i < 6000; ++i)
        world.SetVoxel(glm::ivec3(static_cast<int>(rng() % 64), 8 * 64 + static_cast<int>(rng() % 64), static_cast<int>(rng() % 64)),
                       static_cast<MaterialId>(1 + i % 300));
    for (int i = 0; i < 3000; ++i)
        world.SetVoxel(glm::ivec3(static_cast<int>(rng() % 256) - 128, static_cast<int>(rng() % 200) + 100, static_cast<int>(rng() % 256) - 128),
                       static_cast<MaterialId>(1 + rng() % 4));

    std::vector<Gpu::PackedChunk> packed;
    world.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk&) { packed.push_back(*Gpu::PackChunk(world, c)); });
    const Gpu::PackedWorld gpu = Gpu::AssembleWorld(packed);

    auto slotOf = [&](const glm::ivec3& chunk) -> uint32_t
    {
        const glm::ivec3 g = chunk - gpu.GridMin;
        if (glm::any(glm::lessThan(g, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(g, gpu.GridSize)))
            return Gpu::NoChunk;
        return gpu.Grid[g.x + gpu.GridSize.x * (g.y + gpu.GridSize.y * static_cast<size_t>(g.z))];
    };
    // A voxel read the way the G-buffer resolve reads it: brick entry, palette index, palette.
    auto packedVoxel = [&](const glm::ivec3& v) -> MaterialId
    {
        const uint32_t slot = slotOf(ChunkOf(v));
        if (slot == Gpu::NoChunk)
            return Air;
        const glm::ivec3 l = LocalOf(v);
        const uint32_t entry = gpu.BrickTable[slot * Gpu::BrickTableStride + BrickInChunk(l.x / 8, l.y / 8, l.z / 8)];
        if (entry == Gpu::EntryEmpty)
            return Air;
        if ((entry & Gpu::EntryUniform) != 0u)
            return static_cast<MaterialId>(entry & 0xffffu);
        const uint32_t voxel = static_cast<uint32_t>(VoxelInBrick(l.x % 8, l.y % 8, l.z % 8));
        const uint32_t index = Gpu::BrickPaletteIndex(gpu.Pool.data() + (entry & Gpu::EntryPayload), voxel);
        return static_cast<MaterialId>(gpu.Palettes[gpu.Chunks[slot].PaletteOffset + index]);
    };

    // 1. Every voxel of every resident chunk reads back (uniform, full one-byte and full two-byte bricks), the occupancy bits match.
    {
        uint64_t voxels = 0, wrong = 0, maskWrong = 0;
        int twoByteChunks = 0;
        world.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& chunk)
        {
            twoByteChunks += chunk.IndexBytes() == 2;
            const uint32_t slot = slotOf(c);
            for (int32_t z = 0; z < ChunkSize; ++z)
                for (int32_t y = 0; y < ChunkSize; ++y)
                    for (int32_t x = 0; x < ChunkSize; ++x)
                    {
                        const MaterialId expected = chunk.Get(x, y, z);
                        const glm::ivec3 v = c * ChunkSize + glm::ivec3(x, y, z);
                        wrong += packedVoxel(v) != expected;
                        const uint32_t entry = gpu.BrickTable[slot * Gpu::BrickTableStride + BrickInChunk(x / 8, y / 8, z / 8)];
                        if ((entry & Gpu::EntryFull) != 0u)
                        {
                            const uint32_t bit = static_cast<uint32_t>((y % 8) * 8 + x % 8);
                            const bool solid = (gpu.Pool[(entry & Gpu::EntryPayload) + (z % 8) * 2 + (bit >> 5)] >> (bit & 31u)) & 1u;
                            maskWrong += solid != (expected != Air);
                        }
                        ++voxels;
                    }
        });
        CHECK(wrong == 0 && maskWrong == 0 && twoByteChunks == 1 && slotOf(glm::ivec3(1000, 0, 0)) == Gpu::NoChunk,
              "{} chunks, {} voxels read back through brick table / pool / palettes ({} two-byte chunk); pool {:.1f} MB, palettes {} words",
              gpu.Chunks.size(), voxels, twoByteChunks, gpu.Pool.size() * 4.0 / (1024.0 * 1024.0), gpu.Palettes.size());
    }

    // 1b. A full brick alone, by how many kinds it holds and how much of it is solid: every voxel back, its size as BrickWords says, the
    //     same voxels the same words, and never larger than a byte a voxel would be while that was enough.
    {
        uint64_t wrong = 0, sizes = 0, larger = 0, different = 0, bricks = 0;
        std::array<uint64_t, 6> widths{};
        for (const uint32_t kinds : { 1u, 2u, 3u, 4u, 5u, 16u, 17u, 200u, 400u })
            for (const uint32_t percent : { 1u, 30u, 60u, 100u })
                for (int repeat = 0; repeat < 20; ++repeat)
                {
                    std::array<uint16_t, 512> voxels{};
                    for (uint32_t v = 0; v < 512u; ++v)
                        if (rng() % 100u < percent)
                            voxels[v] = static_cast<uint16_t>(1u + (kinds > 255u ? rng() % kinds : (rng() % kinds) * (255u / kinds)));
                    voxels[rng() % 512u] = 1;
                    std::vector<uint32_t> words(7, 0xffffffffu), again; // (behind others: the brick starts at 7)
                    Gpu::AppendBrick(words, voxels);
                    Gpu::AppendBrick(again, voxels);
                    const uint32_t* brick = words.data() + 7;
                    for (uint32_t v = 0; v < 512u; ++v)
                        wrong += Gpu::BrickPaletteIndex(brick, v) != voxels[v];
                    sizes += Gpu::BrickWords(brick) != words.size() - 7 || (words.size() - 7) % Gpu::BrickWordStep != 0;
                    larger += *std::max_element(voxels.begin(), voxels.end()) < 256 && words.size() - 7 > Gpu::MaskWords + 128u + Gpu::BrickWordStep;
                    different += again.size() != words.size() - 7 || !std::equal(again.begin(), again.end(), brick);
                    ++widths[brick[Gpu::MaskWords] >> Gpu::BrickWidthShift];
                    ++bricks;
                }
        // The world's own bricks: what they take against a byte (or two) for all of their 512 voxels.
        uint64_t full = 0, words = 0;
        for (uint32_t entry : gpu.BrickTable)
            if ((entry & Gpu::EntryFull) != 0u)
            {
                ++full;
                words += Gpu::BrickWords(gpu.Pool.data() + (entry & Gpu::EntryPayload));
            }
        CHECK(wrong == 0 && sizes == 0 && larger == 0 && different == 0 && words == gpu.Pool.size() &&
                  std::all_of(widths.begin(), widths.end(), [](uint64_t count) { return count > 0; }),
              "{} full bricks of 1 to 400 kinds, 1 to 100 % solid ({} / {} / {} / {} / {} / {} with 0 / 1 / 2 / 4 / 8 / 16 bits a voxel): {} voxels "
              "wrong, {} sizes wrong, {} larger than before, {} packed differently twice; the terrain's {} bricks take {:.0f} bytes each (576 with a "
              "byte for every voxel)",
              bricks, widths[0], widths[1], widths[2], widths[3], widths[4], widths[5], wrong, sizes, larger, different, full,
              4.0 * static_cast<double>(words) / static_cast<double>(std::max<uint64_t>(full, 1)));
    }

    // 2. The surface list keeps every brick holding a solid voxel next to air (or next to an unloaded chunk); it drops enclosed bricks.
    {
        std::set<std::tuple<int, int, int, int>> listed; // chunk x, y, z, brick (the full-detail bricks; the coarse ones: test 5)
        for (uint32_t entry : gpu.SurfaceList)
        {
            if (Gpu::BrickLod(Gpu::SurfaceBrick(entry)) != 0)
                continue;
            const glm::ivec3 c = gpu.Chunks[Gpu::SurfaceSlot(entry)].Chunk;
            listed.insert({ c.x, c.y, c.z, static_cast<int>(Gpu::SurfaceBrick(entry)) });
        }
        uint64_t needed = 0, missing = 0, nonEmpty = 0;
        world.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& chunk)
        {
            for (int32_t brick = 0; brick < BrickCount; ++brick)
            {
                if (chunk.GetBrickKind(brick) == BrickKind::Empty)
                    continue;
                ++nonEmpty;
                const glm::ivec3 b(brick % 8, (brick / 8) % 8, brick / 64);
                bool exposed = false;
                for (int32_t z = 0; z < 8 && !exposed; ++z)
                    for (int32_t y = 0; y < 8 && !exposed; ++y)
                        for (int32_t x = 0; x < 8 && !exposed; ++x)
                        {
                            const glm::ivec3 v = c * ChunkSize + b * 8 + glm::ivec3(x, y, z);
                            if (world.GetVoxel(v) == Air)
                                continue;
                            static constexpr int n[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
                            for (int k = 0; k < 6 && !exposed; ++k)
                                exposed = world.GetVoxel(v + glm::ivec3(n[k][0], n[k][1], n[k][2])) == Air;
                        }
                if (exposed)
                {
                    ++needed;
                    missing += !listed.contains({ c.x, c.y, c.z, brick });
                }
            }
        });
        CHECK(missing == 0 && listed.size() < nonEmpty,
              "surface list: {} brick boxes of {} non-empty bricks ({} with an exposed voxel, none missing)", listed.size(), nonEmpty, needed);
    }

    // 3. Rays from above the terrain, inside it and from the caves: the compute rays (chunk grid -> bricks -> voxels) and the nearest
    // brick-box hit (the depth test over every box the ray crosses) against the one-voxel walk. A ray exactly through an edge or corner
    // may pick either voxel there: both must be solid and as near.
    {
        const glm::ivec3 originVoxel(13, 0, -21);
        int rays = 0, worldSame = 0, worldTies = 0, worldWrong = 0, boxSame = 0, boxTies = 0, boxWrong = 0, hits = 0, boxRays = 0;
        double worldMs = 0.0;
        std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
        auto agree = [&](const Gpu::Hit& a, const Gpu::Hit& b, int& same, int& ties, int& wrongCount)
        {
            if (a.Found == b.Found && (!a.Found || (a.Voxel == b.Voxel && a.Face == b.Face)))
                ++same;
            else if (a.Found && b.Found && std::abs(a.T - b.T) < 1e-3f * std::max(1.0f, a.T) && world.GetVoxel(a.Voxel) != Air)
                ++ties;
            else
                ++wrongCount;
        };
        for (int i = 0; i < 3000; ++i)
        {
            glm::vec3 origin(unit(rng) * 120.0f, unit(rng) * 260.0f + 40.0f, unit(rng) * 120.0f);
            glm::vec3 direction(unit(rng), unit(rng) * 1.2f - 0.3f, unit(rng));
            if (glm::length(direction) < 0.05f)
                continue;
            direction = glm::normalize(direction);
            const float maxT = 1500.0f;
            ++rays;
            const Gpu::Hit reference = Gpu::TraceReference(world, originVoxel, origin, direction, maxT);
            const auto start = std::chrono::steady_clock::now();
            const Gpu::Hit traced = Gpu::TraceWorld(gpu, originVoxel, origin, direction, maxT);
            worldMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            hits += reference.Found;
            agree(traced, reference, worldSame, worldTies, worldWrong);

            // The brick boxes, from cameras in air (inside rock the raster pass draws only the boxes around it -- enclosed bricks are not
            // drawn -- where the compute rays report the rock itself): every surface brick tested, a brute force over the list.
            if (i % 2 == 0 && reference.Face != -1)
            {
                ++boxRays;
                Gpu::Hit nearest;
                for (uint32_t entry : gpu.SurfaceList)
                {
                    if (Gpu::BrickLod(Gpu::SurfaceBrick(entry)) != 0)
                        continue; // (full detail here; the coarse levels: "voxel brick mips")
                    const Gpu::Hit h = Gpu::TraceBrick(gpu, Gpu::SurfaceSlot(entry), Gpu::SurfaceBrick(entry), originVoxel, origin, direction, maxT);
                    if (h.Found && (!nearest.Found || h.T < nearest.T))
                        nearest = h;
                }
                agree(nearest, reference, boxSame, boxTies, boxWrong);
            }
        }
        CHECK(worldWrong == 0 && boxWrong == 0 && hits > rays / 4 && worldSame > rays * 99 / 100 && boxSame > boxRays * 99 / 100,
              "{} rays ({} hit): compute rays {} same, {} edge ties, {} wrong ({:.1f} us a ray on the CPU); brick boxes ({} rays) {} same, {} ties, {} wrong",
              rays, hits, worldSame, worldTies, worldWrong, worldMs * 1000.0 / rays, boxRays, boxSame, boxTies, boxWrong);
    }

    // 4. A scene's world (the Voxel World component's build on a worker thread): the region's columns from a chunk under their lowest
    // surface up, packed; a stamp file that cannot be read is a warning, the terrain still builds.
    {
        Nox::Voxel::VoxelSceneWorldDesc desc;
        desc.RegionRadius = 2;
        desc.StampFile = "no-such-model.vox";
        Nox::Voxel::VoxelSceneWorld scene(desc);
        while (!scene.IsReady())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const Gpu::PackedWorld& packedScene = scene.Packed();
        bool allInRegion = true, prefixes = packedScene.PoolEnd.size() == packedScene.Chunks.size();
        for (size_t slot = 0; slot < packedScene.Chunks.size(); ++slot)
        {
            const glm::ivec3 c = packedScene.Chunks[slot].Chunk;
            allInRegion = allInRegion && c.x >= -2 && c.x < 2 && c.z >= -2 && c.z < 2;
            // A resident prefix of slots holds every pool word and surface entry its bricks point at.
            for (uint32_t brick = 0; brick < Gpu::BrickTableStride && prefixes; ++brick)
            {
                const uint32_t entry = packedScene.BrickTable[slot * Gpu::BrickTableStride + brick];
                if ((entry & Gpu::EntryFull) != 0u)
                    prefixes = (entry & Gpu::EntryPayload) + Gpu::BrickWords(packedScene.Pool.data() + (entry & Gpu::EntryPayload)) <= packedScene.PoolEnd[slot];
            }
            prefixes = prefixes && (slot == 0 || packedScene.SurfaceEnd[slot - 1] <= packedScene.SurfaceEnd[slot]);
        }
        for (size_t i = 0; i < packedScene.SurfaceList.size() && prefixes; ++i)
        {
            const uint32_t slot = Gpu::SurfaceSlot(packedScene.SurfaceList[i]);
            prefixes = i < packedScene.SurfaceEnd[slot] && (slot == 0 || i >= packedScene.SurfaceEnd[slot - 1]);
        }
        CHECK(!packedScene.Chunks.empty() && allInRegion && prefixes && scene.Materials().size() == 5 &&
                  scene.Warning().find("no-such-model.vox") != std::string::npos,
              "scene world (radius 2): {} chunks with voxels, {} brick boxes, built in {:.0f} ms; per-chunk prefixes hold; missing stamp reported ('{}')",
              packedScene.Chunks.size(), packedScene.SurfaceList.size(), scene.BuildMilliseconds(), scene.Warning());
    }

    // 4. The materials as the resolve reads them: colour, roughness, metallic, emission x strength.
    {
        const std::vector<Gpu::Material> materials = Gpu::PackMaterials(table);
        const VoxelMaterial& grass = table.Get(settings.SurfaceMaterial);
        const Gpu::Material& packedGrass = materials[settings.SurfaceMaterial];
        CHECK(materials.size() == table.Size() && packedGrass.BaseColor == grass.BaseColor && packedGrass.Roughness == grass.Roughness &&
                  materials[0].Emission == glm::vec4(0.0f),
              "{} materials packed (48 bytes each): grass colour {:.2f} {:.2f} {:.2f}", materials.size(), packedGrass.BaseColor.r,
              packedGrass.BaseColor.g, packedGrass.BaseColor.b);
    }
}

// VX2 part 2: binary greedy meshing (VoxelChunkMesher.h) against the plain answer -- every quad, cut back into single voxel faces, must give
// exactly the faces of solid voxels next to air (or next to an unloaded chunk), each once, with the voxel's material; faces turn outward.
static void TestVoxelChunkMesher()
{
    using namespace VoxelWorldTest;
    SECTION("voxel binary greedy meshing");

    VoxelMaterialTable table;
    const VoxelGeneratorSettings settings = MakeDefaultTerrain(table);
    VoxelWorldSettings worldSettings;
    worldSettings.Seed = 99;
    VoxelWorld world(worldSettings, std::make_shared<VoxelGenerator>(settings, worldSettings.VoxelSize, worldSettings.Seed));
    world.LoadRegion(glm::ivec3(-1, -3, -1), glm::ivec3(0, 2, 0));
    // Loose voxels of many materials across chunk and part borders (including a few stuck to the region's edge).
    std::mt19937 rng(17);
    for (int i = 0; i < 4000; ++i)
        world.SetVoxel(glm::ivec3(static_cast<int>(rng() % 140) - 70, static_cast<int>(rng() % 120) + 60, static_cast<int>(rng() % 140) - 70),
                       static_cast<MaterialId>(1 + rng() % 40));

    uint64_t quads = 0, faces = 0, missing = 0, extra = 0, doubled = 0, wrongMaterial = 0, inward = 0, parts = 0;
    double ms = 0.0;
    std::vector<VoxelQuad> partQuads;
    world.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk&)
    {
        for (int p = 0; p < 8; ++p)
        {
            const glm::ivec3 part(p & 1, (p >> 1) & 1, (p >> 2) & 1);
            partQuads.clear();
            const auto start = std::chrono::steady_clock::now();
            MeshChunkPart(world, c, part, partQuads);
            ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            ++parts;
            quads += partQuads.size();

            // The quads' unit faces: (voxel index in the part, face) -> material, each at most once.
            std::vector<int32_t> covered(32 * 32 * 32 * 6, -1);
            for (const VoxelQuad& q : partQuads)
            {
                glm::vec3 corners[4];
                QuadCorners(q, corners);
                inward += glm::dot(glm::cross(corners[1] - corners[0], corners[2] - corners[0]), QuadNormal(q.Face)) <= 0.0f;
                const int32_t d = q.Face / 2, u = (d + 1) % 3, v = (d + 2) % 3;
                for (int32_t b = q.B; b < q.B + q.H; ++b)
                    for (int32_t a = q.A; a < q.A + q.W; ++a)
                    {
                        glm::ivec3 l;
                        l[d] = q.Slice;
                        l[u] = a;
                        l[v] = b;
                        int32_t& slot = covered[(l.x + 32 * (l.y + 32 * l.z)) * 6 + q.Face];
                        doubled += slot >= 0;
                        slot = q.Material;
                    }
            }
            // The plain answer.
            static constexpr int n[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
            for (int32_t z = 0; z < 32; ++z)
                for (int32_t y = 0; y < 32; ++y)
                    for (int32_t x = 0; x < 32; ++x)
                    {
                        const glm::ivec3 v = c * ChunkSize + part * 32 + glm::ivec3(x, y, z);
                        const MaterialId m = world.GetVoxel(v);
                        for (int f = 0; f < 6; ++f)
                        {
                            const int32_t got = covered[(x + 32 * (y + 32 * z)) * 6 + f];
                            const bool face = m != Air && world.GetVoxel(v + glm::ivec3(n[f][0], n[f][1], n[f][2])) == Air;
                            faces += face;
                            missing += face && got < 0;
                            extra += !face && got >= 0;
                            wrongMaterial += face && got >= 0 && got != m;
                        }
                    }
        }
    });

    // Watertight (plan §8): with every quad corner known, edges split at the corners on them -- every directed edge of the whole world
    // mesh is matched by its reverse (the surface is closed: unloaded chunks count as air), so no T-junction gap is left. Without the
    // split, the same check fails (the gaps the user saw as holes).
    auto edgeBalance = [&](bool split, uint64_t& triangles) -> uint64_t
    {
        VoxelCornerSet corners;
        std::vector<std::tuple<glm::ivec3, glm::ivec3, std::vector<VoxelQuad>>> meshed;
        world.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk&)
        {
            for (int p = 0; p < 8; ++p)
            {
                const glm::ivec3 part(p & 1, (p >> 1) & 1, (p >> 2) & 1);
                std::vector<VoxelQuad> q;
                MeshChunkPart(world, c, part, q);
                corners.Add(c, part, q);
                meshed.emplace_back(c, part, std::move(q));
            }
        });
        // Positions in half voxels (a fan's centre may sit on a half), as integer keys.
        std::map<std::tuple<int, int, int, int, int, int>, int> edges;
        triangles = 0;
        for (const auto& [c, part, q] : meshed)
        {
            const VoxelPartMesh m = BuildPartMesh(q, table, 2.0f, PartOrigin(c, part), glm::ivec3(0), split ? &corners : nullptr);
            for (const VoxelMeshSurface& surface : m.Surfaces)
                for (size_t t = 0; t < surface.Indices.size(); t += 3)
                {
                    ++triangles;
                    for (int e = 0; e < 3; ++e)
                    {
                        const glm::ivec3 a(glm::round(surface.Positions[surface.Indices[t + e]]));
                        const glm::ivec3 b(glm::round(surface.Positions[surface.Indices[t + (e + 1) % 3]]));
                        ++edges[{ a.x, a.y, a.z, b.x, b.y, b.z }];
                    }
                }
        }
        uint64_t unmatched = 0;
        for (const auto& [edge, count] : edges)
        {
            const auto [ax, ay, az, bx, by, bz] = edge;
            const auto reverse = edges.find({ bx, by, bz, ax, ay, az });
            unmatched += reverse == edges.end() || reverse->second != count;
        }
        return unmatched;
    };
    uint64_t trianglesOpen = 0, trianglesSplit = 0;
    const uint64_t openEdges = edgeBalance(false, trianglesOpen);
    const uint64_t splitEdges = edgeBalance(true, trianglesSplit);
    CHECK(splitEdges == 0 && openEdges > 0,
          "watertight: {} unmatched edges after splitting at corners ({} triangles), {} without ({} triangles: the T-junction gaps)", splitEdges,
          trianglesSplit, openEdges, trianglesOpen);

    // The renderer's form: one submesh per surface class, the colour per vertex, 6 indices per quad.
    partQuads.clear();
    MeshChunkPart(world, glm::ivec3(0, 1, 0), glm::ivec3(0, 1, 0), partQuads);
    const VoxelPartMesh mesh = BuildPartMesh(partQuads, table, 10.0f);
    size_t indices = 0;
    for (const VoxelMeshSurface& surface : mesh.Surfaces)
        indices += surface.Indices.size();

    CHECK(missing == 0 && extra == 0 && doubled == 0 && wrongMaterial == 0 && inward == 0 && quads < faces && indices == partQuads.size() * 6,
          "{} parts: {} quads for {} voxel faces ({:.1f}x fewer), none missing / extra / twice / wrong material / inward; {:.0f} us a part; "
          "a part as {} surface class submeshes",
          parts, quads, faces, quads ? double(faces) / double(quads) : 0.0, parts ? ms * 1000.0 / double(parts) : 0.0, mesh.Surfaces.size());
}

// Traced occlusion's rays (VoxelCornerOpenness; the shader's voxel_corner_openness is the same walk).
static void TestVoxelCornerOpenness()
{
    using namespace Nox::Voxel;
    VoxelWorld world(VoxelWorldSettings{});
    for (int z = 0; z < 40; ++z)
        for (int x = 0; x < 40; ++x)
            world.SetVoxel(glm::ivec3(x, 10, z), 1);
    const uint8_t up = 2; // (+Y)
    const float flat = VoxelCornerOpenness(world, glm::vec3(20.0f, 11.0f, 20.0f), up, 8.0f);
    CHECK(flat > 0.999f, "open ground is fully open ({:.3f})", flat);

    for (int y = 11; y < 24; ++y)
        for (int z = 0; z < 40; ++z)
            world.SetVoxel(glm::ivec3(25, y, z), 1); // a wall along z
    const float beside = VoxelCornerOpenness(world, glm::vec3(25.0f, 11.0f, 20.0f), up, 8.0f);
    const float close = VoxelCornerOpenness(world, glm::vec3(22.0f, 11.0f, 20.0f), up, 8.0f);
    const float away = VoxelCornerOpenness(world, glm::vec3(10.0f, 11.0f, 20.0f), up, 8.0f);
    CHECK(beside < close && close < away && away > 0.999f && beside > 0.4f && beside < 0.6f, "a wall takes about half the space at its foot, less farther away ({:.3f}, {:.3f}, {:.3f})",
          beside, close, away);
    // Mirrored: the other side of the wall sees the same.
    const float mirrored = VoxelCornerOpenness(world, glm::vec3(26.0f, 11.0f, 20.0f), up, 8.0f);
    CHECK(std::abs(mirrored - beside) < 1e-4f, "both sides of the wall alike ({:.4f}, {:.4f})", mirrored, beside);

    for (int z = 18; z < 23; ++z)
        for (int x = 18; x < 23; ++x)
            world.SetVoxel(glm::ivec3(x, 12, z), 1); // a roof one voxel above the ground
    const float under = VoxelCornerOpenness(world, glm::vec3(20.0f, 11.0f, 20.0f), up, 8.0f);
    CHECK(under < beside && under < 0.5f, "darker under a low roof than beside the wall ({:.3f})", under);
}

// The block look: corner occlusion (each quad's four corner light levels, as Minecraft's smooth lighting, from the voxels in front of its
// faces -- across part, chunk, edge and corner borders -- and only faces with the same levels merged) and block textures (a surface per
// face texture, UVs in voxels, the colour white where the texture replaces it).
static void TestVoxelBlockLook()
{
    using namespace VoxelWorldTest;
    SECTION("voxel block look: corner occlusion + block textures");

    VoxelMaterialTable table;
    const VoxelGeneratorSettings settings = MakeDefaultTerrain(table);
    VoxelWorldSettings worldSettings;
    worldSettings.Seed = 7;
    VoxelWorld world(worldSettings, std::make_shared<VoxelGenerator>(settings, worldSettings.VoxelSize, worldSettings.Seed));
    world.LoadRegion(glm::ivec3(-1, -3, -1), glm::ivec3(0, 2, 0));
    std::mt19937 rng(23);
    for (int i = 0; i < 6000; ++i) // (loose voxels on and over the terrain, many next to part and chunk borders)
        world.SetVoxel(glm::ivec3(static_cast<int>(rng() % 140) - 70, static_cast<int>(rng() % 120) + 40, static_cast<int>(rng() % 140) - 70),
                       static_cast<MaterialId>(1 + rng() % 4));
    auto solid = [&world](const glm::ivec3& v) { return world.GetVoxel(v) != Air; };
    auto level = [](bool s1, bool s2, bool c) { return (s1 && s2) ? 0u : 3u - uint32_t(s1) - uint32_t(s2) - uint32_t(c); };

    uint64_t unitFaces = 0, wrongLevels = 0, darkFaces = 0, quads = 0, wrongCornerValue = 0, plainQuads = 0, terrainQuads = 0, terrainPlain = 0;
    // (the cost: quads with and without corner levels -- on this world, and on plain generated terrain)
    {
        VoxelWorld terrain(worldSettings, std::make_shared<VoxelGenerator>(settings, worldSettings.VoxelSize, worldSettings.Seed));
        terrain.LoadRegion(glm::ivec3(-1, -3, -1), glm::ivec3(0, 2, 0));
        terrain.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk&)
        {
            for (int p = 0; p < 8; ++p)
            {
                std::vector<VoxelQuad> a, b;
                MeshChunkPart(terrain, c, VoxelPart{ c, p }.Offset(), a, true);
                MeshChunkPart(terrain, c, VoxelPart{ c, p }.Offset(), b);
                terrainQuads += a.size();
                terrainPlain += b.size();
            }
        });
    }
    world.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk&)
    {
        for (int p = 0; p < 8; ++p)
        {
            const glm::ivec3 part(p & 1, (p >> 1) & 1, (p >> 2) & 1);
            std::vector<VoxelQuad> partQuads;
            MeshChunkPart(world, c, part, partQuads, true);
            quads += partQuads.size();
            std::vector<VoxelQuad> plain;
            MeshChunkPart(world, c, part, plain);
            plainQuads += plain.size();
            for (const VoxelQuad& q : partQuads)
            {
                const int32_t d = q.Face / 2, u = (d + 1) % 3, v = (d + 2) % 3;
                glm::ivec3 n(0), eu(0), ev(0);
                n[d] = (q.Face & 1) ? -1 : 1;
                eu[u] = 1;
                ev[v] = 1;
                for (int32_t b = q.B; b < q.B + q.H; ++b)
                    for (int32_t a = q.A; a < q.A + q.W; ++a)
                    {
                        glm::ivec3 l;
                        l[d] = q.Slice;
                        l[u] = a;
                        l[v] = b;
                        const glm::ivec3 front = c * ChunkSize + part * 32 + l + n;
                        const bool u0 = solid(front - eu), u1 = solid(front + eu), v0 = solid(front - ev), v1 = solid(front + ev);
                        const uint32_t expected = level(u0, v0, solid(front - eu - ev)) | (level(u1, v0, solid(front + eu - ev)) << 2) |
                                                  (level(u1, v1, solid(front + eu + ev)) << 4) | (level(u0, v1, solid(front - eu + ev)) << 6);
                        ++unitFaces;
                        wrongLevels += expected != q.Corners;
                        darkFaces += expected != 0xFFu;
                    }
                // The interpolation at the quad's own corners gives the corner levels back.
                glm::vec3 corners[4];
                QuadCorners(q, corners);
                for (const glm::vec3& corner : corners)
                {
                    const float got = QuadCornerLevel(q, corner);
                    const float tu = (corner[u] - q.A) / q.W, tv = (corner[v] - q.B) / q.H;
                    const int index = tv < 0.5f ? (tu < 0.5f ? 0 : 1) : (tu < 0.5f ? 3 : 2);
                    wrongCornerValue += std::abs(got - static_cast<float>((q.Corners >> (2 * index)) & 3u)) > 1e-5f;
                }
            }
        }
    });
    CHECK(unitFaces > 0 && wrongLevels == 0 && darkFaces > 0 && wrongCornerValue == 0,
          "{} quads over {} voxel faces ({} with a darkened corner): every face's four corner levels match the voxels in front of it "
          "(across part, chunk, edge and corner borders), so a quad only merges faces with the same levels; {} wrong corner values; "
          "{} quads without corner levels; generated terrain: {} quads with, {} without ({:.2f}x)",
          quads, unitFaces, darkFaces, wrongCornerValue, plainQuads, terrainQuads, terrainPlain,
          terrainPlain ? double(terrainQuads) / double(terrainPlain) : 0.0);

    // A one-voxel pillar on a flat floor: the floor's faces around it darken, the alpha (the occlusion) only with Corner Occlusion on.
    VoxelWorldSettings flatSettings;
    VoxelWorld flat(flatSettings, nullptr);
    flat.LoadRegion(glm::ivec3(0), glm::ivec3(0));
    for (int z = 0; z < 32; ++z)
        for (int x = 0; x < 32; ++x)
            flat.SetVoxel(glm::ivec3(x, 0, z), 1);
    flat.SetVoxel(glm::ivec3(10, 1, 10), 2);
    std::vector<VoxelQuad> flatQuads;
    MeshChunkPart(flat, glm::ivec3(0), glm::ivec3(0), flatQuads, true);
    std::vector<VoxelQuad> flatPlain; // (collision's: no corner levels -- the fewest quads)
    MeshChunkPart(flat, glm::ivec3(0), glm::ivec3(0), flatPlain);
    auto alphaRange = [&](float strength, float& lo, float& hi)
    {
        lo = 1.0f;
        hi = 0.0f;
        const VoxelPartMesh m = BuildPartMesh(flatQuads, table, 1.0f, glm::ivec3(0), glm::ivec3(0), nullptr, 1.0f, strength);
        for (const VoxelMeshSurface& surface : m.Surfaces)
            for (const glm::vec4& color : surface.Colors)
            {
                lo = std::min(lo, color.a);
                hi = std::max(hi, color.a);
            }
    };
    float offLo, offHi, onLo, onHi;
    alphaRange(0.0f, offLo, offHi);
    alphaRange(1.0f, onLo, onHi);
    // (the pillar's sides at the floor: one solid side and the solid diagonal -- level 1, 1 - 2/3; the floor's far faces stay open: 1)
    CHECK(offLo == 1.0f && offHi == 1.0f && std::abs(onLo - 1.0f / 3.0f) < 1e-5f && onHi == 1.0f && flatPlain.size() < flatQuads.size() &&
              std::all_of(flatPlain.begin(), flatPlain.end(), [](const VoxelQuad& q) { return q.Corners == 0xFF; }),
          "pillar on a floor: occlusion alpha {:.3f}..{:.3f} with Corner Occlusion 1 (the pillar's foot 1/3), {:.3f}..{:.3f} with 0; {} quads "
          "with corner levels, {} without (collision)",
          onLo, onHi, offLo, offHi, flatQuads.size(), flatPlain.size());

    // Block textures: material 1 with Top 1001, Side 1002 (Bottom falls back to Side) -- a lone voxel's six faces in two surfaces.
    VoxelMaterialTable textured = table;
    textured.Edit(1).TopTexture = 1001;
    textured.Edit(1).SideTexture = 1002;
    std::vector<VoxelQuad> cube;
    for (uint8_t face = 0; face < 6; ++face)
        cube.push_back({ face, 5, 3, 4, 1, 1, 1 });
    const VoxelPartMesh texturedMesh = BuildPartMesh(cube, textured, 1.0f, glm::ivec3(64, 0, 0));
    bool uvsComplete = true, white = true, uvSpan = true;
    uint64_t topSurfaces = 0, sideSurfaces = 0;
    for (const VoxelMeshSurface& surface : texturedMesh.Surfaces)
    {
        topSurfaces += surface.Texture == 1001;
        sideSurfaces += surface.Texture == 1002;
        uvsComplete &= surface.UVs.size() == surface.Positions.size();
        for (const glm::vec4& color : surface.Colors)
            white &= glm::vec3(color) == glm::vec3(1.0f);
        // Each face's UVs cover exactly one voxel (a whole texture).
        for (size_t first = 0; first + 4 <= surface.UVs.size(); first += 4)
        {
            glm::vec2 lo(1e9f), hi(-1e9f);
            for (size_t k = first; k < first + 4; ++k)
            {
                lo = glm::min(lo, surface.UVs[k]);
                hi = glm::max(hi, surface.UVs[k]);
            }
            uvSpan &= std::abs(hi.x - lo.x - 1.0f) < 1e-5f && std::abs(hi.y - lo.y - 1.0f) < 1e-5f;
        }
    }
    const VoxelPartMesh plainMesh = BuildPartMesh(cube, table, 1.0f);
    const bool plainUntextured = plainMesh.Surfaces.size() == 1 && plainMesh.Surfaces[0].Texture == 0 && plainMesh.Surfaces[0].UVs.empty();
    // Side faces upright: on +X the texture's v grows downwards (-Y), u towards -Z (not mirrored seen from outside); top: (x, z).
    const glm::vec2 plusX = FaceUV(0, glm::vec3(0.0f, 1.0f, 1.0f)) - FaceUV(0, glm::vec3(0.0f));
    const glm::vec2 top = FaceUV(2, glm::vec3(1.0f, 0.0f, 1.0f)) - FaceUV(2, glm::vec3(0.0f));
    CHECK(texturedMesh.Surfaces.size() == 2 && topSurfaces == 1 && sideSurfaces == 1 && uvsComplete && white && uvSpan && plainUntextured &&
              plusX == glm::vec2(-1.0f, -1.0f) && top == glm::vec2(1.0f, 1.0f) && FaceTexture(textured.Get(1), 3) == 1002,
          "block textures: a voxel's faces in {} surfaces (top 1001: {}, side + bottom 1002: {}), UVs on every vertex: {}, one texture per face: "
          "{}, colour white: {}; untextured: one surface, no UVs: {}",
          texturedMesh.Surfaces.size(), topSurfaces, sideSurfaces, uvsComplete, uvSpan, white, plainUntextured);
}

// VX9, meshes to voxels (Voxel/MeshVoxelizer, Voxel/VoxWriter): a closed cube fills solid to exactly the voxels whose centres it holds,
// a shell keeps its outer layer, a sphere's volume is right, a flat plane is one layer, colours come from the texture at each voxel,
// many colours quantize to a palette of 255 close to them, and the written .vox reads back and stamps with the same voxels (Y up).
static void TestMeshVoxelizer()
{
    using namespace VoxelWorldTest;
    SECTION("VX9: meshes to voxels (glTF import)");

    auto quad = [](std::vector<VoxelizerTriangle>& out, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, int material = -1)
    {
        VoxelizerTriangle t;
        t.Material = material;
        t.Positions = { a, b, c };
        t.UVs = { glm::vec2(0, 0), glm::vec2(1, 0), glm::vec2(1, 1) };
        out.push_back(t);
        t.Positions = { a, c, d };
        t.UVs = { glm::vec2(0, 0), glm::vec2(1, 1), glm::vec2(0, 1) };
        out.push_back(t);
    };
    // A box, faces wound counter-clockwise seen from outside.
    auto box = [&](glm::vec3 lo, glm::vec3 hi)
    {
        std::vector<VoxelizerTriangle> t;
        const glm::vec3 p[8] = { { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, hi.y, lo.z }, { lo.x, hi.y, lo.z },
                                 { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } };
        quad(t, p[4], p[5], p[6], p[7]); // +z
        quad(t, p[1], p[0], p[3], p[2]); // -z
        quad(t, p[5], p[1], p[2], p[6]); // +x
        quad(t, p[0], p[4], p[7], p[3]); // -x
        quad(t, p[7], p[6], p[2], p[3]); // +y
        quad(t, p[0], p[1], p[5], p[4]); // -y
        return t;
    };
    auto count = [](const VoxelizedModel& m)
    {
        uint64_t n = 0;
        for (uint32_t c : m.Colors)
            n += c != 0;
        return n;
    };
    std::string error;
    VoxelizeSettings settings;
    settings.VoxelSize = 0.1f;

    // 1. A 1 m cube at 10 cm: 1000 voxels, solid; as a shell its outer layer (1000 - 8^3).
    VoxelizedModel cube, shell;
    const bool cubeOk = VoxelizeMesh(box(glm::vec3(0.0f), glm::vec3(1.0f)), {}, {}, settings, cube, error);
    VoxelizeSettings shellSettings = settings;
    shellSettings.SolidInside = false;
    const bool shellOk = VoxelizeMesh(box(glm::vec3(0.0f), glm::vec3(1.0f)), {}, {}, shellSettings, shell, error);
    // An offset, odd-sized box (no face on a voxel boundary): 0.37 x 0.52 x 0.23 m from (0.013, -0.21, 0.4) -- the voxels whose centres it holds.
    const glm::vec3 oddLo(0.013f, -0.21f, 0.4f), oddHi = oddLo + glm::vec3(0.37f, 0.52f, 0.23f);
    VoxelizedModel odd;
    VoxelizeMesh(box(oddLo, oddHi), {}, {}, settings, odd, error);
    uint64_t oddExpected = 0, oddWrong = 0;
    for (int32_t z = 0; z < odd.Size.z; ++z)
        for (int32_t y = 0; y < odd.Size.y; ++y)
            for (int32_t x = 0; x < odd.Size.x; ++x)
            {
                const glm::vec3 c = odd.Origin + (glm::vec3(x, y, z) + 0.5f) * settings.VoxelSize;
                const bool in = glm::all(glm::greaterThan(c, oddLo)) && glm::all(glm::lessThan(c, oddHi));
                oddExpected += in;
                // (a voxel the surface passes through is solid too: allowed outside the centre test, never missing inside it)
                oddWrong += in && odd.At(x, y, z) == 0;
            }

    // 2. A sphere of radius 0.5 m (a UV sphere of 48 x 24): about 4/3 pi 5^3 = 524 voxels.
    std::vector<VoxelizerTriangle> sphere;
    const int slices = 48, stacks = 24;
    auto onSphere = [](int i, int j, int sl, int st)
    {
        const float phi = 3.14159265f * j / st, theta = 2.0f * 3.14159265f * i / sl;
        return glm::vec3(std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta)) * 0.5f;
    };
    for (int j = 0; j < stacks; ++j)
        for (int i = 0; i < slices; ++i)
        {
            const glm::vec3 a = onSphere(i, j, slices, stacks), b = onSphere(i + 1, j, slices, stacks), c = onSphere(i + 1, j + 1, slices, stacks),
                            d = onSphere(i, j + 1, slices, stacks);
            VoxelizerTriangle t;
            t.Positions = { a, c, b }; // (outward: counter-clockwise from outside)
            if (j != stacks - 1) sphere.push_back(t);
            t.Positions = { a, d, c };
            if (j != 0) sphere.push_back(t);
        }
    VoxelizedModel ball;
    VoxelizeMesh(sphere, {}, {}, settings, ball, error);
    const double ballExpected = 4.0 / 3.0 * 3.14159265 * 125.0;

    // 3. A flat 1 x 1 m plane (open): one layer, 100 voxels; textured red on the left half of u, blue on the right.
    std::vector<VoxelizerTriangle> plane;
    quad(plane, glm::vec3(0, 0, 0), glm::vec3(1, 0, 0), glm::vec3(1, 0, 1), glm::vec3(0, 0, 1), 0);
    VoxelizerTexture stripes;
    stripes.Width = 4;
    stripes.Height = 1;
    stripes.Rgba = { 255, 0, 0, 255, 255, 0, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255 };
    VoxelizerMaterial planeMaterial;
    planeMaterial.BaseColorTexture = 0;
    VoxelizedModel flat;
    VoxelizeMesh(plane, { planeMaterial }, { stripes }, settings, flat, error);
    uint32_t leftColor = 0, rightColor = 0;
    int32_t layers = 0;
    for (int32_t y = 0; y < flat.Size.y; ++y)
    {
        bool any = false;
        for (int32_t z = 0; z < flat.Size.z; ++z)
            for (int32_t x = 0; x < flat.Size.x; ++x)
                any = any || flat.At(x, y, z) != 0;
        layers += any;
        for (int32_t z = 0; z < flat.Size.z && any; ++z)
            for (int32_t x = 0; x < flat.Size.x; ++x)
                if (const uint32_t c = flat.At(x, y, z); c != 0)
                {
                    const float u = (flat.Origin.x + (x + 0.5f) * settings.VoxelSize);
                    if (std::abs(u - 0.15f) < 0.01f) leftColor = c;
                    if (std::abs(u - 0.85f) < 0.01f) rightColor = c;
                }
    }

    // 4. Many colours (a 32 x 32 gradient texture on the plane at 1 cm voxels: 10 000 voxels) quantized to 255: each voxel's palette
    //    colour close to its own.
    VoxelizerTexture gradient;
    gradient.Width = 32;
    gradient.Height = 32;
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x)
            gradient.Rgba.insert(gradient.Rgba.end(), { static_cast<uint8_t>(x * 8), static_cast<uint8_t>(y * 8), static_cast<uint8_t>(255 - x * 4), 255 });
    VoxelizeSettings fine = settings;
    fine.VoxelSize = 0.01f;
    VoxelizedModel colourful;
    VoxelizeMesh(plane, { planeMaterial }, { gradient }, fine, colourful, error);
    std::vector<uint32_t> palette;
    std::vector<uint8_t> indices;
    QuantizeColors(colourful, 255, palette, indices);
    std::set<uint32_t> distinct;
    double worst = 0.0;
    for (size_t cell = 0; cell < colourful.Colors.size(); ++cell)
        if (colourful.Colors[cell] != 0)
        {
            distinct.insert(colourful.Colors[cell]);
            const uint32_t a = colourful.Colors[cell], b = indices[cell] ? palette[indices[cell] - 1] : 0;
            double d = 0.0;
            for (int c = 0; c < 3; ++c)
            {
                const double diff = double((a >> (8 * c)) & 0xFF) - double((b >> (8 * c)) & 0xFF);
                d += diff * diff;
            }
            worst = std::max(worst, std::sqrt(d));
        }

    // 5. A tall box written as a .vox: it stands on .vox's Z (up), reads back with the same voxels, and stamps upright (engine Y).
    VoxelizedScene tall;
    std::string writeError;
    const bool converted = VoxelizeScene(box(glm::vec3(0.0f), glm::vec3(0.2f, 1.0f, 0.3f)), {}, {}, settings, tall, error);
    const Nox::Vox::Scene tallScene = Nox::Vox::SceneFromVoxelized(tall);
    std::vector<uint8_t> bytes;
    const bool written = converted && Nox::Vox::WriteVoxScene(tallScene, bytes, writeError);
    Nox::Vox::Scene readBack;
    std::string readError;
    const bool read = written && Nox::Vox::ReadVox(bytes.data(), bytes.size(), readBack, readError);
    const bool sameModel = read && readBack.Models.size() == 1 && readBack.Models[0].SizeX == 2 && readBack.Models[0].SizeY == 3 &&
                           readBack.Models[0].SizeZ == 10 && readBack.Models[0].Voxels == tallScene.Models[0].Voxels && readBack.Palette[1] == tallScene.Palette[1];
    VoxelWorld stampWorld(VoxelWorldSettings{});
    VoxelMaterialTable stampTable;
    StampOptions stampOptions;
    const StampResult stamped = read ? StampVoxScene(stampWorld, stampTable, readBack, stampOptions) : StampResult{};
    const glm::ivec3 stampedExtent = stamped.Max - stamped.Min + 1;

    CHECK(cubeOk && shellOk && count(cube) == 1000 && count(shell) == 1000 - 512 && oddWrong == 0 && count(odd) >= oddExpected &&
              count(odd) <= oddExpected + oddExpected / 2 && std::abs(double(count(ball)) - ballExpected) < ballExpected * 0.08 && count(flat) == 100 &&
              layers == 1 && (leftColor & 0xFFFFFF) == 0x0000FF && (rightColor & 0xFFFFFF) == 0xFF0000 && palette.size() <= 255 && worst < 24.0 &&
              sameModel && stamped.Voxels == 2 * 3 * 10 && stampedExtent == glm::ivec3(2, 10, 3),
          "1 m cube at 10 cm: {} voxels solid, {} as a shell (488 expected); an offset odd box: {} voxels, {} centres inside it ({} of them "
          "missing); a 0.5 m sphere: {} voxels ({:.0f} by volume); a flat plane: {} voxels in {} layer(s), texture left {:08x} / right {:08x} "
          "(red / blue); {} colours quantized to {} (worst {:.1f} of 255 off); a tall box as .vox: {} x {} x {} (Z up), read back the same {}, "
          "stamped {} voxels {} x {} x {} (engine Y up){}{}",
          count(cube), count(shell), count(odd), oddExpected, oddWrong, count(ball), ballExpected, count(flat), layers, leftColor, rightColor,
          distinct.size(), palette.size(), worst, tallScene.Models[0].SizeX, tallScene.Models[0].SizeY, tallScene.Models[0].SizeZ, sameModel, stamped.Voxels, stampedExtent.x,
          stampedExtent.y, stampedExtent.z, error.empty() ? "" : "; error: ", error);
}

// Whole scenes as voxels (Voxel/MeshVoxelizer VoxelizeScene): a grid larger than one .vox model, in pieces -- the same voxels at the same
// places as in one piece, across the pieces' borders; glass, a lamp and a decal; and the .vox read back and stamped.
static void TestSceneVoxelizer()
{
    using namespace VoxelWorldTest;
    SECTION("Whole scenes as voxels (pieces, glass, lights, decals)");
    std::vector<VoxelizerTriangle> scene;
    auto quad = [&scene](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, int material)
    {
        VoxelizerTriangle t;
        t.Material = material;
        t.Positions = { a, b, c };
        t.UVs = { glm::vec2(0, 0), glm::vec2(1, 0), glm::vec2(1, 1) };
        scene.push_back(t);
        t.Positions = { a, c, d };
        t.UVs = { glm::vec2(0, 0), glm::vec2(1, 1), glm::vec2(0, 1) };
        scene.push_back(t);
    };
    // A 60 x 40 m ground (one sheet, seen from above) with a slope on it, an open wall with a window pane, a lamp and a crack decal 1 mm
    // before the wall.
    quad({ 0, 0, 40 }, { 60, 0, 40 }, { 60, 0, 0 }, { 0, 0, 0 }, 0);
    quad({ 5, 0.3f, 30 }, { 55, 6.3f, 30 }, { 55, 6.3f, 12 }, { 5, 0.3f, 12 }, 0);
    quad({ 10, 0, 5 }, { 40, 0, 5 }, { 40, 8, 5 }, { 10, 8, 5 }, 1);
    quad({ 42, 1, 5 }, { 46, 1, 5 }, { 46, 4, 5 }, { 42, 4, 5 }, 2);
    quad({ 50, 3, 5 }, { 50.5f, 3, 5 }, { 50.5f, 3.5f, 5 }, { 50, 3.5f, 5 }, 3);
    quad({ 12, 1, 5.001f }, { 20, 1, 5.001f }, { 20, 6, 5.001f }, { 12, 6, 5.001f }, 4);
    quad({ 52, 3, 5 }, { 54, 3, 5 }, { 54, 5, 5 }, { 52, 5, 5 }, 5);
    quad({ 55, 3, 5 }, { 57, 3, 5 }, { 57, 5, 5 }, { 55, 5, 5 }, 6);
    std::vector<VoxelizerMaterial> materials(7);
    materials[5].Metallic = 1.0f; // (a metal, and one of the older kind: black, with a bright reflection)
    materials[5].Roughness = 0.4f;
    materials[6].BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    materials[6].Specular = glm::vec3(0.6f, 0.5f, 0.3f);
    materials[6].Roughness = 0.2f;
    materials[0].BaseColor = glm::vec4(0.2f, 0.2f, 0.2f, 0.0f); // (an opaque material's alpha means nothing)
    materials[0].IgnoreAlpha = true;
    materials[1].BaseColor = glm::vec4(0.6f, 0.1f, 0.1f, 1.0f);
    materials[2].Transparency = 0.8f;
    materials[3].Emission = glm::vec3(8.0f, 6.0f, 2.0f);
    materials[4].BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 0.2f); // (see-through: it must leave the wall alone)
    VoxelizeSettings settings;
    settings.VoxelSize = 0.1f;
    settings.SolidInside = false;
    std::string error;
    VoxelizedModel whole;
    VoxelizedScene pieces, again;
    const bool made = VoxelizeMesh(scene, materials, {}, settings, whole, error) && VoxelizeScene(scene, materials, {}, settings, pieces, error) &&
                      VoxelizeScene(scene, materials, {}, settings, again, error);
    // The same voxels.
    uint64_t wholeCount = 0, missing = 0, different = 0;
    std::vector<uint8_t> grid(whole.Colors.size(), 0);
    auto cell = [&whole](const glm::ivec3& v) { return v.x + static_cast<size_t>(whole.Size.x) * (v.y + static_cast<size_t>(whole.Size.y) * v.z); };
    for (const VoxelizedPiece& piece : pieces.Pieces)
        for (int32_t z = 0; z < piece.Size.z; ++z)
            for (int32_t y = 0; y < piece.Size.y; ++y)
                for (int32_t x = 0; x < piece.Size.x; ++x)
                    if (const uint8_t index = piece.Indices[x + static_cast<size_t>(piece.Size.x) * (y + static_cast<size_t>(piece.Size.y) * z)])
                        grid[cell(piece.Low + glm::ivec3(x, y, z))] = index;
    for (size_t c = 0; c < whole.Colors.size(); ++c)
    {
        wholeCount += whole.Colors[c] != 0;
        missing += (whole.Colors[c] != 0) != (grid[c] != 0);
        different += whole.Colors[c] != 0 && grid[c] != 0 && KindOf(whole.Colors[c]) != KindOf(pieces.Palette[grid[c]]);
    }
    bool same = again.Palette == pieces.Palette && again.Pieces.size() == pieces.Pieces.size();
    for (size_t p = 0; same && p < pieces.Pieces.size(); ++p)
        same = again.Pieces[p].Low == pieces.Pieces[p].Low && again.Pieces[p].Indices == pieces.Pieces[p].Indices;
    // The ground without holes, one layer; the wall whole behind the decal and still red.
    uint64_t holes = 0, wallHoles = 0;
    const int32_t groundY = 1, wallZ = 51;
    for (int32_t z = 1; z <= 400; ++z)
        for (int32_t x = 1; x <= 600; ++x)
            holes += whole.At(x, groundY, z) == 0 && whole.At(x, groundY - 1, z) == 0;
    for (int32_t y = 3; y <= 78; ++y)
        for (int32_t x = 103; x <= 398; ++x)
        {
            const uint32_t a = whole.At(x, y, wallZ - 1), b = whole.At(x, y, wallZ);
            wallHoles += (a & 0xFFu) < 150u && (b & 0xFFu) < 150u;
        }
    // Written, read back, stamped: the lamp, the glass and the size.
    const Nox::Vox::Scene vox = Nox::Vox::SceneFromVoxelized(pieces);
    std::vector<uint8_t> bytes;
    Nox::Vox::Scene readBack;
    const bool read = made && Nox::Vox::WriteVoxScene(vox, bytes, error) && Nox::Vox::ReadVox(bytes.data(), bytes.size(), readBack, error);
    VoxelWorldSettings worldSettings;
    VoxelWorld world(worldSettings);
    VoxelMaterialTable table;
    const StampResult stamped = read ? StampVoxScene(world, table, readBack, StampOptions{}) : StampResult{};
    const glm::ivec3 extent = stamped.Max - stamped.Min + 1;
    uint64_t moved = 0; // (voxels not where the grid has them)
    for (int32_t z = 0; z < pieces.Size.z && read; ++z)
        for (int32_t y = 0; y < pieces.Size.y; ++y)
            for (int32_t x = 0; x < pieces.Size.x; ++x)
                moved += (world.GetVoxel(stamped.Min + glm::ivec3(x, y, z)) != Air) != (grid[cell(pieces.Low + glm::ivec3(x, y, z))] != 0);
    float lamp = 0.0f, clear = 0.0f;
    int metals = 0;
    for (size_t id = 1; id < table.Size(); ++id)
    {
        const VoxelMaterial& m = table.Get(static_cast<MaterialId>(id));
        lamp = std::max(lamp, m.EmissionStrength);
        clear = std::max(clear, 1.0f - m.BaseColor.a);
        metals += m.Metallic > 0.9f && (std::abs(m.Roughness - 0.4f) < 0.03f || (std::abs(m.Roughness - 0.2f) < 0.03f && m.BaseColor.r > 0.5f));
    }
    CHECK(made && read && pieces.Pieces.size() > 4 && wholeCount == pieces.Voxels && missing == 0 && different == 0 && same && holes == 0 && wallHoles == 0 &&
              stamped.Voxels == pieces.Voxels && extent == pieces.Size && moved == 0 && std::abs(lamp - 8.0f) < 1.0f && std::abs(clear - 0.8f) < 0.03f && metals == 2,
          "a 60 x 40 m scene at 10 cm: {} voxels in {} pieces ({} in one grid, {} elsewhere, {} of another kind), the same again {}; ground holes {}, "
          "wall holes behind a decal {}; read back and stamped {} voxels, {} x {} x {}, {} not in their place; the lamp {:.1f} strong, the glass {:.2f} clear, {} metals (2){}",
          pieces.Voxels, pieces.Pieces.size(), wholeCount, missing, different, same, holes, wallHoles, stamped.Voxels, extent.x, extent.y, extent.z, moved,
          lamp, clear, metals, error.empty() ? std::string() : " -- " + error);
}

// VX8, falling pieces (Voxel/VoxelConnectivity, VoxelSceneWorld::Apply with EditOptions::LoosePieces): a pillar on a slab cut at its foot
// is one loose piece (the pillar above the cut with the beam on it), the slab stays (it reaches an unloaded chunk); a group larger than
// MaxVoxels stays; the boxes cover a piece exactly; in a scene world (generated terrain) a pillar built and cut falls out of the world,
// the packed (GPU) data agrees with the voxels, and a second copy given the same brushes finds the same piece.
static void TestVoxelFallingPieces()
{
    using namespace VoxelWorldTest;
    SECTION("VX8: falling pieces");

    // 1. A slab of chunk (0, 0, 0) (its neighbours not loaded: the ground goes on), a 3 x 20 x 3 pillar on it, a 9 x 1 x 3 beam on top.
    VoxelWorld world(VoxelWorldSettings{});
    world.LoadRegion(glm::ivec3(0), glm::ivec3(0));
    for (int z = 0; z < 64; ++z)
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 64; ++x)
                world.SetVoxel({ x, y, z }, 1);
    uint64_t towerVoxels = 0;
    for (int y = 4; y < 24; ++y)
        for (int z = 30; z < 33; ++z)
            for (int x = 30; x < 33; ++x)
                world.SetVoxel({ x, y, z }, 2);
    for (int z = 30; z < 33; ++z)
        for (int x = 27; x < 36; ++x)
            world.SetVoxel({ x, 24, z }, 3);
    // The cut: y 5..6 of the pillar dug out (as a brush would).
    for (int y = 5; y < 7; ++y)
        for (int z = 30; z < 33; ++z)
            for (int x = 30; x < 33; ++x)
                world.SetVoxel({ x, y, z }, Air);
    towerVoxels = 3 * 3 * (24 - 7) + 9 * 3;
    const std::vector<LoosePiece> pieces = FindLoosePieces(world, glm::ivec3(30, 5, 30), glm::ivec3(32, 6, 32));
    const bool onePiece = pieces.size() == 1 && pieces[0].Voxels.size() == towerVoxels && pieces[0].Min == glm::ivec3(27, 7, 30) &&
                          pieces[0].Max == glm::ivec3(35, 24, 32);
    LoosePieceLimits tightLimits;
    tightLimits.MaxVoxels = 100;
    const bool tooBigStays = FindLoosePieces(world, glm::ivec3(30, 5, 30), glm::ivec3(32, 6, 32), tightLimits).empty();
    // How far a group may reach is a limit of its own; and the ground is proved attached without walking MaxVoxels of it (a million here).
    LoosePieceLimits shortReach, large;
    shortReach.MaxReach = 10;
    large.MaxVoxels = 1000000;
    large.MaxReach = 100000;
    const bool farStays = FindLoosePieces(world, glm::ivec3(30, 5, 30), glm::ivec3(32, 6, 32), shortReach).empty();
    const std::vector<LoosePiece> withLarge = FindLoosePieces(world, glm::ivec3(30, 5, 30), glm::ivec3(32, 6, 32), large);
    const bool limitsRight = farStays && withLarge.size() == 1 && withLarge[0].Voxels.size() == towerVoxels;
    // The same twice: the same voxels in the same order.
    const std::vector<LoosePiece> again = FindLoosePieces(world, glm::ivec3(30, 5, 30), glm::ivec3(32, 6, 32));
    const bool repeatable = again.size() == pieces.size() && (pieces.empty() || again[0].Voxels == pieces[0].Voxels);

    // 2. Boxes: each voxel in exactly one, nothing else covered.
    std::vector<VoxelBox> boxes;
    uint64_t covered = 0, outside = 0;
    if (!pieces.empty())
    {
        boxes = MergeIntoBoxes(pieces[0].Voxels);
        std::set<std::tuple<int, int, int>> inPiece;
        for (const glm::ivec3& v : pieces[0].Voxels)
            inPiece.insert({ v.x, v.y, v.z });
        std::set<std::tuple<int, int, int>> seen;
        for (const VoxelBox& box : boxes)
            for (int z = box.Min.z; z <= box.Max.z; ++z)
                for (int y = box.Min.y; y <= box.Max.y; ++y)
                    for (int x = box.Min.x; x <= box.Max.x; ++x)
                    {
                        covered += seen.insert({ x, y, z }).second;
                        outside += !inPiece.contains({ x, y, z });
                    }
    }
    const bool boxesExact = !pieces.empty() && covered == pieces[0].Voxels.size() && outside == 0 && boxes.size() <= 4;

    // 3. A scene world: a 2 x 30 x 2 pillar built on the generated terrain with a beam, cut at its foot with falling pieces on.
    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 1;
    Nox::Voxel::VoxelSceneWorld original(desc);
    while (!original.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> a = original.CloneForEditing(), b = original.CloneForEditing();
    auto surfaceAt = [](const VoxelWorld& voxels, int x, int z)
    {
        for (int y = 400; y > -400; --y)
            if (voxels.GetVoxel({ x, y, z }) != Air)
                return y;
        return 0;
    };
    const int ground = surfaceAt(*a->World(), 10, 10);
    const MaterialId stone = a->MaterialTable().Find("Stone");
    VoxelEditOptions options;
    options.LoosePieces = true;
    Nox::Voxel::VoxelSceneWorld::EditResult cutA, cutB;
    for (Nox::Voxel::VoxelSceneWorld* w : { a.get(), b.get() })
    {
        w->Apply(VoxelBrush::Box(glm::dvec3(11.0, ground + 16.0, 11.0), glm::dvec3(0.99, 15.0, 0.99), BrushOperation::Add, stone), {}, options);
        w->Apply(VoxelBrush::Box(glm::dvec3(11.0, ground + 31.5, 11.0), glm::dvec3(5.0, 0.49, 0.99), BrushOperation::Add, stone), {}, options);
        (w == a.get() ? cutA : cutB) = w->Apply(VoxelBrush::Box(glm::dvec3(11.0, ground + 3.0, 11.0), glm::dvec3(1.5, 0.99, 1.5), BrushOperation::Subtract), {}, options);
    }
    uint64_t pieceVoxelsLeft = 0, rays = 0, rayWrong = 0;
    for (const LoosePiece& piece : cutA.Pieces)
        for (const glm::ivec3& v : piece.Voxels)
            pieceVoxelsLeft += a->World()->GetVoxel(v) != Air;
    std::mt19937 rng(9);
    for (int i = 0; i < 1500; ++i)
    {
        const glm::ivec3 originVoxel(static_cast<int>(rng() % 40) - 10, ground + 45, static_cast<int>(rng() % 40) - 10);
        const glm::vec3 direction = glm::normalize(glm::vec3(static_cast<float>(rng() % 2001) / 1000.0f - 1.0f, -1.0f,
                                                             static_cast<float>(rng() % 2001) / 1000.0f - 1.0f));
        const Gpu::Hit h1 = Gpu::TraceWorld(a->Packed(), originVoxel, glm::vec3(0.37f, 0.61f, 0.23f), direction, 200.0f);
        const Gpu::Hit h2 = Gpu::TraceReference(*a->World(), originVoxel, glm::vec3(0.37f, 0.61f, 0.23f), direction, 200.0f);
        ++rays;
        rayWrong += h1.Found != h2.Found || (h1.Found && h1.Voxel != h2.Voxel);
    }
    bool sameOnB = cutA.Pieces.size() == cutB.Pieces.size();
    for (size_t i = 0; sameOnB && i < cutA.Pieces.size(); ++i)
        sameOnB = cutA.Pieces[i].Voxels == cutB.Pieces[i].Voxels;
    for (const glm::ivec3& chunk : cutA.Brush.ChangedChunks)
        sameOnB = sameOnB && a->World()->Find(chunk) && b->World()->Find(chunk) && a->World()->Find(chunk)->Hash() == b->World()->Find(chunk)->Hash();
    const uint64_t sceneExpected = 2 * 2 * (30 - 1) + 11 * 2; // (the pillar above the cut -- its top row is the beam's -- and the beam)
    const uint64_t scenePiece = cutA.Pieces.empty() ? 0 : cutA.Pieces[0].Voxels.size();

    const glm::ivec3 pieceLo = pieces.empty() ? glm::ivec3(0) : pieces[0].Min, pieceHi = pieces.empty() ? glm::ivec3(0) : pieces[0].Max;
    CHECK(onePiece && tooBigStays && limitsRight && repeatable && boxesExact && cutA.Pieces.size() == 1 && scenePiece > 100 && pieceVoxelsLeft == 0 &&
              rayWrong == 0 && sameOnB && cutA.ChangedMax.y > ground + 30,
          "a pillar cut at its foot: {} piece(s), {} voxels ({} expected) from ({}, {}, {}) to ({}, {}, {}); with Max Voxels 100 it stays {}; the same again {}; "
          "{} boxes cover it exactly {}; in a scene world: {} piece(s) of {} voxels (about {} built above the cut), {} left in the world, "
          "{} rays through the packed data, {} disagree; a second copy finds the same piece and chunks {}",
          pieces.size(), pieces.empty() ? 0 : pieces[0].Voxels.size(), towerVoxels, pieceLo.x, pieceLo.y, pieceLo.z, pieceHi.x, pieceHi.y,
          pieceHi.z, tooBigStays, repeatable, boxes.size(), boxesExact, cutA.Pieces.size(), scenePiece,
          sceneExpected, pieceVoxelsLeft, rays, rayWrong, sameOnB);
}

// Leaves (VoxelMaterial::Leaves, 2026-12-26): two trees whose crowns grow into each other, a trunk cut through -- the tree falls with the
// leaves nearest to its wood (and a branch only leaves hold), the other keeps a whole crown connected to its trunk; without the flag the
// crowns hold it. Leaves cut off from all wood fall; a bush of leaves on the ground stays.
static void TestVoxelLeaves()
{
    using namespace VoxelWorldTest;
    SECTION("falling pieces: leaves hold nothing up");
    constexpr MaterialId Ground = 1, Wood = 2, Leaf = 3;
    auto leaves = std::make_shared<std::vector<uint8_t>>(std::vector<uint8_t>{ 0, 0, 0, 1 });
    auto grow = [&](VoxelWorld& world)
    {
        world.LoadRegion(glm::ivec3(0), glm::ivec3(0));
        for (int z = 0; z < 64; ++z)
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 64; ++x)
                    world.SetVoxel({ x, y, z }, Ground);
        for (const int32_t trunk : { 24, 38 }) // (14 apart, crowns of radius 9: they overlap)
            for (int z = -9; z <= 9; ++z)
                for (int y = -9; y <= 9; ++y)
                    for (int x = -9; x <= 9; ++x)
                        if (x * x + y * y + z * z <= 81)
                            world.SetVoxel({ trunk + x, 24 + y, 32 + z }, Leaf);
        for (const int32_t trunk : { 24, 38 })
            for (int y = 4; y < 28; ++y)
                for (int z = 31; z < 33; ++z)
                    for (int x = 0; x < 2; ++x)
                        world.SetVoxel({ trunk + x, y, z }, Wood);
        world.SetVoxel({ 20, 26, 32 }, Wood); // a branch's end, held by leaves alone
        world.SetVoxel({ 14, 25, 33 }, Leaf); // the crown's rim: two leaves that touch the next one at a corner only
        world.SetVoxel({ 13, 26, 34 }, Leaf);
        for (int z = 50; z < 56; ++z) // a bush: leaves on the ground
            for (int y = 4; y < 8; ++y)
                for (int x = 6; x < 12; ++x)
                    world.SetVoxel({ x, y, z }, Leaf);
    };
    auto cut = [](VoxelWorld& world, int32_t trunk)
    {
        for (int y = 8; y < 10; ++y)
            for (int z = 31; z < 33; ++z)
                for (int x = 0; x < 2; ++x)
                    world.SetVoxel({ trunk + x, y, z }, Air);
    };
    const glm::ivec3 lo(24, 8, 31), hi(25, 9, 32);

    VoxelWorld held(VoxelWorldSettings{}); // no leaves flagged
    grow(held);
    cut(held, 24);
    const bool heldStays = FindLoosePieces(held, lo, hi).empty();

    VoxelWorld world(VoxelWorldSettings{});
    world.SetLeaves(leaves);
    grow(world);
    const bool uncutStays = FindLoosePieces(world, lo, hi).empty();
    cut(world, 24);
    const std::vector<LoosePiece> pieces = FindLoosePieces(world, lo, hi), again = FindLoosePieces(*world.Clone(), lo, hi);
    size_t wood = 0, crown = 0, tooFar = 0;
    bool branch = false;
    int rim = 0;
    if (pieces.size() == 1)
        for (size_t i = 0; i < pieces[0].Voxels.size(); ++i)
        {
            const glm::ivec3 v = pieces[0].Voxels[i];
            (pieces[0].Materials[i] == Wood ? wood : crown) += 1;
            branch = branch || v == glm::ivec3(20, 26, 32);
            rim += v == glm::ivec3(14, 25, 33) || v == glm::ivec3(13, 26, 34);
            tooFar += v.x > 32; // (nearer to the other trunk)
        }
    const bool repeatable = pieces.size() == 1 && again.size() == 1 && again[0].Voxels == pieces[0].Voxels && again[0].Materials == pieces[0].Materials;
    // What is left, the piece taken out: every leaf still reaches the other trunk or the ground.
    for (const LoosePiece& piece : pieces)
        for (const glm::ivec3& v : piece.Voxels)
            world.SetVoxel(v, Air);
    std::vector<glm::ivec3> open;
    std::set<std::tuple<int, int, int>> reached;
    size_t left = 0;
    for (int z = 0; z < 64; ++z)
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                if (const MaterialId m = world.GetVoxel({ x, y, z }); m != Air)
                {
                    ++left;
                    if (y == 0 && reached.insert({ x, y, z }).second)
                        open.push_back({ x, y, z });
                }
    while (!open.empty())
    {
        const glm::ivec3 v = open.back();
        open.pop_back();
        for (const glm::ivec3& step : { glm::ivec3(1, 0, 0), glm::ivec3(-1, 0, 0), glm::ivec3(0, 1, 0), glm::ivec3(0, -1, 0), glm::ivec3(0, 0, 1), glm::ivec3(0, 0, -1) })
            if (world.GetVoxel(v + step) != Air && reached.insert({ v.x + step.x, v.y + step.y, v.z + step.z }).second)
                open.push_back(v + step);
    }
    const size_t hanging = left - reached.size();
    // A fallen crown stays one piece across a corner; without the flag it is two.
    const std::shared_ptr<VoxelWorld> corner = MakePieceWorld({ { 0, 0, 0 }, { 1, 1, 1 }, { 2, 1, 1 } }, { Leaf, Leaf, Wood }, VoxelWorldSettings{});
    const size_t groupsApart = ConnectedGroups(*corner).size();
    corner->SetLeaves(leaves);
    const size_t groupsTogether = ConnectedGroups(*corner).size();
    // A crown as a collider: far fewer boxes than its exact shape, none reaching beyond its leaves; a small tuft exact.
    std::vector<glm::ivec3> ball;
    for (int z = -12; z <= 12; ++z)
        for (int y = -12; y <= 12; ++y)
            for (int x = -12; x <= 12; ++x)
                if (x * x + y * y + z * z <= 144 && (x * 7 + y * 13 + z * 5) % 11 != 0)
                    ball.push_back({ x + 12, y + 12, z + 12 });
    const std::vector<VoxelBox> lumps = LeafLumps(ball, 4);
    const size_t exactBoxes = MergeIntoBoxes(ball).size();
    glm::ivec3 lumpLo(1000), lumpHi(-1000);
    for (const VoxelBox& box : lumps)
    {
        lumpLo = glm::min(lumpLo, box.Min);
        lumpHi = glm::max(lumpHi, box.Max);
    }
    const bool tuftExact = LeafLumps({ { 0, 0, 0 }, { 2, 0, 0 } }, 4).size() == 2;
    CHECK(lumps.size() * 8 < exactBoxes && lumpLo.y >= 0 && lumpHi.y <= 24 && lumpHi.y - lumpLo.y > 18 && tuftExact,
          "a crown of {} leaves as a collider: {} lumps for {} exact boxes, {} to {} high (0 to 24); a small tuft exact {}", ball.size(), lumps.size(),
          exactBoxes, lumpLo.y, lumpHi.y, tuftExact);
    LoosePieceLimits tight;
    tight.MaxVoxels = 500; // (more than the wood, less than the tree)
    VoxelWorld large(VoxelWorldSettings{});
    large.SetLeaves(leaves);
    grow(large);
    cut(large, 24);
    const bool tooLargeStays = FindLoosePieces(large, lo, hi, tight).empty();

    // A tuft of leaves in the air falls once a dig touches it; the bush keeps standing on the ground.
    VoxelWorld tufts(VoxelWorldSettings{});
    tufts.SetLeaves(leaves);
    grow(tufts);
    for (int x = 50; x < 54; ++x)
        tufts.SetVoxel({ x, 40, 10 }, Leaf);
    const std::vector<LoosePiece> tuft = FindLoosePieces(tufts, { 54, 40, 10 }, { 54, 40, 10 });
    const bool bushStays = FindLoosePieces(tufts, { 12, 6, 52 }, { 12, 6, 52 }).empty();
    CHECK(heldStays && uncutStays && wood == 4 * 18 + 1 && branch && rim == 2 && groupsApart == 2 && groupsTogether == 1 && crown > 1500 && tooFar == 0 && hanging == 0 && repeatable && tooLargeStays &&
              tuft.size() == 1 && tuft[0].Voxels.size() == 4 && bushStays,
          "a trunk cut between two crowns: held without the flag {}, uncut stays {}; it falls with {} wood (73) and {} leaves, its loose branch {}, {} of 2 leaves at its rim's corners, {} of the "
          "neighbour's; {} voxels left hanging; the same again {}; larger than Max Voxels stays {}; a tuft in the air: {} piece(s); a bush on the ground stays {}; "
          "a crown touching at a corner is {} piece(s), {} without the flag",
          heldStays, uncutStays, wood, crown, branch, rim, tooFar, hanging, repeatable, tooLargeStays, tuft.size(), bushStays, groupsTogether, groupsApart);

    // Trees the generator planted, their crowns grown into each other: the one cut falls as its whole model above the cut, the other is
    // left as if it had always stood alone, whichever of them was planted first (a shared voxel is the first one's); then that one too.
    // Dug leaves come back in neither.
    VoxelStampModel tree;
    tree.Size = { 19, 31, 19 };
    tree.Pivot = { 9, 0, 9 };
    tree.Voxels.assign(19 * 31 * 19, Air);
    tree.Low.assign(19 * 19, 1);
    tree.High.assign(19 * 19, 0);
    for (int z = 0; z < 19; ++z)
        for (int x = 0; x < 19; ++x)
            for (int y = 0, any = 0; y < 31; ++y)
            {
                const int dx = x - 9, dy = y - 21, dz = z - 9;
                const bool trunk = (dx == 0 || dx == 1) && (dz == 0 || dz == 1) && y < 26, limb = dz == 0 && std::abs(dx) <= 7 && y == 19;
                if (!trunk && !limb && dx * dx + dy * dy + dz * dz > 81)
                    continue;
                tree.Voxels[x + 19 * (y + 31 * static_cast<size_t>(z))] = trunk || limb ? Wood : Leaf;
                if (trunk || limb)
                    tree.Wood.push_back({ x, y, z });
                if (!any++)
                    tree.Low[x + 19 * z] = static_cast<int16_t>(y);
                tree.High[x + 19 * z] = static_cast<int16_t>(y);
            }
    int wholeTrees = 0, asAlone = 0, both = 0, dugStays = 0;
    size_t wrongFallen = 0, wrongLeft = 0, shared = 0;
    size_t drawnWrong = 0, drawnFaces = 0;
    double drawnArea = 0.0;
    for (const bool cutFirst : { true, false })
    {
        const VoxelPlant cutTree{ &tree, { 14, 4, 20 } }, otherTree{ &tree, { 27, 4, 23 } };
        const std::vector<VoxelPlant> order = cutFirst ? std::vector<VoxelPlant>{ cutTree, otherTree } : std::vector<VoxelPlant>{ otherTree, cutTree };
        const glm::ivec3 dug(28, 25, 29);
        auto plant = [&](const std::vector<VoxelPlant>& trees)
        {
            auto out = std::make_unique<VoxelWorld>(VoxelWorldSettings{});
            out->SetLeaves(leaves);
            out->LoadRegion(glm::ivec3(0), glm::ivec3(0));
            for (int z = 0; z < 64; ++z)
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 64; ++x)
                        out->SetVoxel({ x, y, z }, Ground);
            for (const VoxelPlant& one : trees)
                for (int z = 0; z < 19; ++z)
                    for (int y = 0; y < 31; ++y)
                        for (int x = 0; x < 19; ++x)
                            if (const MaterialId m = tree.At({ x, y, z }); m != Air && out->GetVoxel(one.Corner + glm::ivec3(x, y, z)) == Air)
                                out->SetVoxel(one.Corner + glm::ivec3(x, y, z), m);
            return out;
        };
        LoosePieceLimits planted;
        planted.Plants = [&](glm::ivec2 low, glm::ivec2 high)
        {
            std::vector<VoxelPlant> in = order;
            std::erase_if(in, [&](const VoxelPlant& p) { return p.Corner.x > high.x || p.Corner.x + 18 < low.x || p.Corner.z > high.y || p.Corner.z + 18 < low.y; });
            return in;
        };
        auto fell = [&](VoxelWorld& where, const VoxelPlant& which)
        {
            const glm::ivec3 from = which.Corner + glm::ivec3(9, 4, 9), to = from + glm::ivec3(1);
            for (int z = from.z; z <= to.z; ++z)
                for (int y = from.y; y <= to.y; ++y)
                    for (int x = from.x; x <= to.x; ++x)
                        where.SetVoxel({ x, y, z }, Air);
            std::vector<LoosePiece> fallen = FindLoosePieces(where, from, to, planted);
            for (const LoosePiece& piece : fallen)
                TakeOut(piece, [&](const glm::ivec3& v, MaterialId material) { where.SetVoxel(v, material); });
            // The model above the cut, voxel by voxel.
            size_t wrong = fallen.size() == 1 ? 0 : 1, count = 0;
            if (fallen.size() == 1)
                for (size_t i = 0; i < fallen[0].Voxels.size(); ++i)
                    wrong += tree.At(fallen[0].Voxels[i] - which.Corner) != fallen[0].Materials[i];
            for (int z = 0; z < 19; ++z)
                for (int y = 6; y < 31; ++y)
                    for (int x = 0; x < 19; ++x)
                        count += tree.At({ x, y, z }) != Air && which.Corner + glm::ivec3(x, y, z) != dug;
            wrong += fallen.size() == 1 && fallen[0].Voxels.size() != count ? 1 : 0;
            shared += fallen.empty() ? 0 : fallen[0].Left.size();
            // Drawn whole: the triangles of its mesh, made as Scene::BuildVoxelPiece does, cover exactly its open faces and face outwards.
            if (fallen.size() == 1)
            {
                std::vector<glm::ivec3> local;
                for (const glm::ivec3& v : fallen[0].Voxels)
                    local.push_back(v - fallen[0].Min);
                const std::shared_ptr<VoxelWorld> grid = MakePieceWorld(local, fallen[0].Materials, where.Settings());
                grid->SetLeaves(leaves);
                VoxelMaterialTable looks;
                for (int m = 0; m < 3; ++m)
                    looks.Add(VoxelMaterial{ .Name = "Look " + std::to_string(m) });
                double area = 0.0, inwards = 0.0;
                size_t faces = 0;
                for (const glm::ivec3& v : local)
                    for (int d = 0; d < 6; ++d)
                        faces += grid->GetVoxel(v + (d < 2 ? glm::ivec3(d * 2 - 1, 0, 0) : d < 4 ? glm::ivec3(0, d * 2 - 5, 0) : glm::ivec3(0, 0, d * 2 - 9))) == Air;
                for (int c = 0; c < 8; ++c)
                    for (int p = 0; p < 8; ++p)
                    {
                        const glm::ivec3 chunk(c & 1, c >> 1 & 1, c >> 2), part(p & 1, p >> 1 & 1, p >> 2);
                        std::vector<VoxelQuad> quads;
                        MeshChunkPart(*grid, chunk, part, quads, true);
                        const VoxelPartMesh mesh = BuildPartMesh(quads, looks, 1.0f, PartOrigin(chunk, part), glm::ivec3(0), nullptr, 1.0f, 0.5f);
                        for (const VoxelMeshSurface& surface : mesh.Surfaces)
                            for (size_t i = 0; i + 2 < surface.Indices.size(); i += 3)
                            {
                                const glm::vec3 a = surface.Positions[surface.Indices[i]], b = surface.Positions[surface.Indices[i + 1]], e = surface.Positions[surface.Indices[i + 2]];
                                const float twice = glm::dot(glm::cross(b - a, e - a), surface.Normals[surface.Indices[i]]);
                                (twice > 0.0f ? area : inwards) += std::abs(twice) * 0.5;
                            }
                    }
                drawnWrong += std::abs(area - static_cast<double>(faces)) > 0.5 || inwards > 0.0;
                drawnFaces += faces;
                drawnArea += area;
            }
            return wrong;
        };
        auto differs = [&](const VoxelWorld& a, const VoxelWorld& b, const VoxelPlant* without)
        {
            size_t wrong = 0;
            for (int z = 0; z < 64; ++z)
                for (int y = 0; y < 64; ++y)
                    for (int x = 0; x < 64; ++x)
                    {
                        const glm::ivec3 v(x, y, z);
                        const bool stump = without && y < 10 && v.x >= without->Corner.x + 9 && v.x <= without->Corner.x + 10 && v.z >= without->Corner.z + 9 && v.z <= without->Corner.z + 10;
                        wrong += !stump && v != dug && a.GetVoxel(v) != b.GetVoxel(v);
                    }
            return wrong;
        };
        const auto grown = plant(order), alone = plant({ otherTree });
        grown->SetVoxel(dug, Air);
        const size_t fallenWrong = fell(*grown, cutTree), leftWrong = differs(*grown, *alone, &cutTree);
        dugStays += grown->GetVoxel(dug) == Air;
        const size_t secondWrong = fell(*grown, otherTree);
        size_t inTheAir = 0;
        for (int z = 0; z < 64; ++z)
            for (int y = 10; y < 64; ++y)
                for (int x = 0; x < 64; ++x)
                    inTheAir += grown->GetVoxel({ x, y, z }) != Air;
        wholeTrees += fallenWrong == 0;
        asAlone += leftWrong == 0;
        both += secondWrong == 0 && inTheAir == 0;
        wrongFallen += fallenWrong + secondWrong;
        wrongLeft += leftWrong + inTheAir;
    }
    CHECK(wholeTrees == 2 && asAlone == 2 && both == 2 && dugStays == 2 && shared > 100 && drawnWrong == 0,
          "planted trees grown into each other ({} voxels shared): the one cut falls as its whole model {} of 2 ({} voxels wrong), the other stands as if alone {} of 2 "
          "({} wrong), cut too it falls whole and nothing stays in the air {} of 2; a dug leaf stays dug {} of 2; {} of 4 fallen meshes wrong ({:.1f} drawn of {} faces)",
          shared, wholeTrees, wrongFallen, asAlone, wrongLeft, both, dugStays, drawnWrong, drawnArea, drawnFaces);

    // The collision: the ground and wood closed under the leaves, the leaves' outer faces beside them; after an edit the same as built anew.
    VoxelWorld faces(VoxelWorldSettings{});
    faces.SetLeaves(leaves);
    faces.SetVoxel({ 5, 5, 5 }, Wood);
    faces.SetVoxel({ 5, 6, 5 }, Leaf);
    auto count = [](const VoxelMeshState& state, MaterialId material)
    {
        size_t n = 0;
        for (const VoxelQuad& quad : state.Quads({ { 0, 0, 0 }, 0 }))
            n += quad.Material == material;
        return n;
    };
    VoxelMeshState solid(false, true), drawn;
    solid.Build(faces);
    drawn.Build(faces);
    const size_t woodSolid = count(solid, Wood), leafSolid = count(solid, Leaf), allDrawn = drawn.Quads({ { 0, 0, 0 }, 0 }).size();
    faces.SetVoxel({ 6, 5, 5 }, Leaf);
    solid.Update(faces, { 6, 5, 5 }, { 6, 5, 5 }, { { 0, 0, 0 } }, {});
    VoxelMeshState fresh(false, true);
    fresh.Build(faces);
    const bool updateSame = solid.Quads({ { 0, 0, 0 }, 0 }) == fresh.Quads({ { 0, 0, 0 }, 0 });
    std::array<bool, 256> colors{};
    std::string error;
    const bool parsed = ParseColorNumbers("1-4, 9", colors, error) && std::count(colors.begin(), colors.end(), true) == 5 && colors[1] && colors[4] && colors[9] &&
                        ParseColorNumbers("", colors, error) && std::count(colors.begin(), colors.end(), true) == 0;
    bool refused = true;
    for (const char* bad : { "0", "256", "4-1", "1-", "leaves", "1 2", "1,,2" })
        refused = refused && !ParseColorNumbers(bad, colors, error);
    CHECK(woodSolid == 6 && leafSolid == 5 && allDrawn == 10 && updateSame && parsed && refused,
          "a leaf on wood: {} wood faces to collide with (6, closed), {} leaf faces (5), {} drawn (10); after an edit as built anew {}; colour numbers read {}, wrong ones refused {}",
          woodSolid, leafSolid, allDrawn, updateSame, parsed, refused);
}

// Multiplayer pieces (2026-12-10): a piece's key from its voxels (the same on every machine, another for other voxels) and its contents
// as bytes for the replication -- read back exactly (voxels and materials, Center, key); cut short, padded or garbled bytes refused.
static void TestVoxelPieceReplication()
{
    using namespace VoxelWorldTest;
    SECTION("VX8: replicated pieces (key, contents)");

    // A 5 x 4 x 3 block of four materials, a 70-voxel tail across a chunk border (local x 60..69 -> chunk 1).
    LoosePiece piece;
    for (int z = 0; z < 3; ++z)
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 5; ++x)
            {
                piece.Voxels.emplace_back(100 + x, 40 + y, -7 + z);
                piece.Materials.push_back(MaterialId(1 + (x + y + z) % 4));
            }
    for (int x = 0; x < 70; ++x)
    {
        piece.Voxels.emplace_back(105 + x, 41, -6);
        piece.Materials.push_back(MaterialId(2));
    }
    piece.Min = glm::ivec3(100, 40, -7);
    piece.Max = glm::ivec3(174, 43, -5);
    LoosePiece same = piece, other = piece;
    other.Materials[7] = MaterialId(4) == other.Materials[7] ? MaterialId(1) : MaterialId(4);
    const uint64_t key = PieceKey(piece);
    const bool keysRight = key != 0 && PieceKey(same) == key && PieceKey(other) != key;

    std::vector<glm::ivec3> local;
    for (const glm::ivec3& v : piece.Voxels)
        local.push_back(v - piece.Min);
    std::shared_ptr<VoxelWorld> grid = MakePieceWorld(local, piece.Materials, VoxelWorldSettings{});
    const glm::dvec3 center(37.5, 2.0, 1.5);
    const std::vector<uint8_t> bytes = EncodePiece(*grid, key, center);

    std::shared_ptr<VoxelWorld> back;
    uint64_t keyBack = 0;
    glm::dvec3 centerBack(0.0);
    std::string error;
    const bool decoded = DecodePiece(bytes, VoxelWorldSettings{}, back, keyBack, centerBack, error);
    uint64_t wrong = 0;
    std::vector<glm::ivec3> voxelsBack;
    std::vector<MaterialId> materialsBack;
    if (decoded)
    {
        for (size_t i = 0; i < local.size(); ++i)
            wrong += back->GetVoxel(local[i]) != piece.Materials[i];
        PieceVoxels(*back, voxelsBack, &materialsBack);
    }
    const bool same2 = decoded && EncodePiece(*back, keyBack, centerBack) == bytes; // (encoding the same contents: the same bytes)

    // Malformed: every cut, padding, a wrong format byte, a garbled chunk.
    uint64_t cutsAccepted = 0;
    for (size_t cut = 0; cut < bytes.size(); cut += std::max<size_t>(1, bytes.size() / 97))
    {
        std::shared_ptr<VoxelWorld> scratch;
        uint64_t k = 0;
        glm::dvec3 c(0.0);
        std::string e;
        cutsAccepted += DecodePiece(std::span(bytes.data(), cut), VoxelWorldSettings{}, scratch, k, c, e);
    }
    std::vector<uint8_t> padded = bytes;
    padded.push_back(0);
    std::vector<uint8_t> format = bytes;
    format[0] = 9;
    std::vector<uint8_t> garbled = bytes;
    for (size_t i = 60; i < garbled.size() && i < 90; ++i)
        garbled[i] ^= 0x5a;
    auto refuses = [](const std::vector<uint8_t>& data)
    {
        std::shared_ptr<VoxelWorld> scratch;
        uint64_t k = 0;
        glm::dvec3 c(0.0);
        std::string e;
        return !DecodePiece(data, VoxelWorldSettings{}, scratch, k, c, e) && !e.empty();
    };
    const bool malformedRefused = cutsAccepted == 0 && refuses(padded) && refuses(format) && refuses(garbled);

    // Settling (2026-12-10): the piece's world voxels as it lies. Moved by whole voxels: voxel for voxel; turned 90 degrees about Y:
    // the same 130 voxels turned; turned 37 / 20 degrees: about as many (point sampling), each inside the turned bounds, the same twice.
    auto settleSet = [](const std::vector<std::pair<glm::ivec3, MaterialId>>& list)
    {
        std::set<std::tuple<int, int, int, int>> out;
        for (const auto& [v, m] : list)
            out.insert({ v.x, v.y, v.z, m });
        return out;
    };
    const glm::dmat4 moved = glm::translate(glm::dmat4(1.0), glm::dvec3(piece.Min));
    std::set<std::tuple<int, int, int, int>> expectMoved;
    for (size_t i = 0; i < piece.Voxels.size(); ++i)
        expectMoved.insert({ piece.Voxels[i].x, piece.Voxels[i].y, piece.Voxels[i].z, piece.Materials[i] });
    const bool settleMoved = settleSet(PieceToWorldVoxels(*grid, moved)) == expectMoved;
    // 90 degrees about Y around the box's middle (whole voxels again: the box is 75 x 4 x 3 -- odd x odd, so turned centres stay on centres).
    const glm::dvec3 middle(37.5, 2.0, 1.5);
    const glm::dmat4 turned90 = glm::translate(glm::dmat4(1.0), glm::dvec3(200.5, 10.0, 20.5)) *
                                glm::rotate(glm::dmat4(1.0), glm::radians(90.0), glm::dvec3(0, 1, 0)) * glm::translate(glm::dmat4(1.0), -middle);
    std::set<std::tuple<int, int, int, int>> expect90;
    for (size_t i = 0; i < local.size(); ++i)
    {
        const glm::dvec3 c(turned90 * glm::dvec4(glm::dvec3(local[i]) + glm::dvec3(0.5), 1.0));
        const glm::ivec3 v(glm::floor(c));
        expect90.insert({ v.x, v.y, v.z, piece.Materials[i] });
    }
    const auto settled90 = PieceToWorldVoxels(*grid, turned90);
    const bool settle90 = settleSet(settled90) == expect90 && settled90.size() == local.size();
    const glm::dmat4 turnedOdd = glm::translate(glm::dmat4(1.0), glm::dvec3(-50.3, 7.7, 3.1)) *
                                 glm::rotate(glm::dmat4(1.0), glm::radians(37.0), glm::dvec3(0, 1, 0)) *
                                 glm::rotate(glm::dmat4(1.0), glm::radians(20.0), glm::dvec3(1, 0, 0)) * glm::translate(glm::dmat4(1.0), -middle);
    const auto settledOdd = PieceToWorldVoxels(*grid, turnedOdd);
    const bool settleOddCount = settledOdd.size() >= local.size() * 7 / 10 && settledOdd.size() <= local.size() * 13 / 10;
    const bool settleRepeat = PieceToWorldVoxels(*grid, turnedOdd) == settledOdd;

    CHECK(settleMoved && settle90 && settleOddCount && settleRepeat && keysRight && decoded && wrong == 0 && voxelsBack.size() == local.size() && keyBack == key && centerBack == center && same2 && malformedRefused,
          "a 130-voxel piece of 4 materials over 2 chunks: key {:016x} (the same voxels: the same key {}, one material changed: another {}); "
          "{} bytes, read back {} ({}) with {} voxels wrong, {} of {} voxels, key {} and Center {}; encoded again the same {}; cut short "
          "accepted {} times, padded / wrong format / garbled refused {}; settled into the world: moved {} voxel for voxel, turned 90 "
          "degrees {} ({} voxels), turned 37 / 20 degrees {} voxels (of 130) the same twice {}",
          key, PieceKey(same) == key, PieceKey(other) != key, bytes.size(), decoded, error, wrong, voxelsBack.size(), local.size(),
          keyBack == key ? "kept" : "LOST", centerBack == center ? "kept" : "LOST", same2, cutsAccepted, malformedRefused, settleMoved,
          settle90 ? "exact" : "WRONG", settled90.size(), settledOdd.size(), settleRepeat);
}

// VX8 part 2, diggable pieces (Voxel/VoxelConnectivity: MakePieceWorld, DigPiece, ConnectedGroups, RaycastPiece; VoxelBrush::ContainsPoint):
// a 10 x 3 x 3 bar in its own grid, turned and moved, dug through its middle by a world brush -- exactly the voxels whose turned centres
// lie in the sphere, the bar in two groups; a build or a brush far away takes nothing; a ray finds the voxel aimed at through the turn.
static void TestVoxelDiggablePieces()
{
    using namespace VoxelWorldTest;
    SECTION("VX8 part 2: diggable pieces");

    // 1. ContainsPoint at a voxel's centre is Contains (every shape, with noise).
    uint64_t pointChecks = 0, pointWrong = 0;
    const VoxelBrush shapes[3] = { VoxelBrush::Sphere(glm::dvec3(3.3, -2.1, 5.7), 4.2, BrushOperation::Subtract, Air, 1.5, 7),
                                   VoxelBrush::Box(glm::dvec3(-1.5, 2.25, 0.5), glm::dvec3(3.0, 2.0, 4.5), BrushOperation::Subtract, Air, 1.0, 3),
                                   VoxelBrush::Cylinder(glm::dvec3(0.0, 0.0, 0.0), 3.5, 2.5, BrushOperation::Subtract) };
    for (const VoxelBrush& brush : shapes)
        for (int z = -12; z <= 12; ++z)
            for (int y = -12; y <= 12; ++y)
                for (int x = -12; x <= 12; ++x)
                {
                    const glm::ivec3 v(x, y, z);
                    ++pointChecks;
                    pointWrong += brush.Contains(v) != brush.ContainsPoint(v * VoxelBrush::FixedOne + glm::ivec3(VoxelBrush::FixedOne / 2));
                }

    // 2. The bar: local voxels (0..9, 0..2, 0..2), Stone (3); its grid's voxels read back.
    std::vector<glm::ivec3> bar;
    for (int z = 0; z < 3; ++z)
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 10; ++x)
                bar.emplace_back(x, y, z);
    const std::vector<MaterialId> materials(bar.size(), MaterialId(3));
    std::shared_ptr<VoxelWorld> piece = MakePieceWorld(bar, materials, VoxelWorldSettings{});
    std::vector<glm::ivec3> readBack;
    PieceVoxels(*piece, readBack);
    const bool madeExact = readBack.size() == bar.size();

    // 3. Turned 37 degrees about Y and 20 about X, moved; a world sphere (radius 1.6) at local voxel (5, 1, 1)'s centre: x 5's nine, the
    //    centre and four edges of x 4 and of x 6 (distances 1 and 1.41 -- the corners' 1.73 are outside) = 19; the bar falls in two.
    const glm::dvec3 center(5.0, 1.5, 1.5);
    const glm::dmat4 localToWorld = glm::translate(glm::dmat4(1.0), glm::dvec3(100.3, 50.7, -20.2)) *
                                    glm::rotate(glm::dmat4(1.0), glm::radians(37.0), glm::dvec3(0, 1, 0)) *
                                    glm::rotate(glm::dmat4(1.0), glm::radians(20.0), glm::dvec3(1, 0, 0)) * glm::translate(glm::dmat4(1.0), -center);
    const glm::dvec3 aimWorld(localToWorld * glm::dvec4(5.5, 1.5, 1.5, 1.0));
    std::shared_ptr<VoxelWorld> copy = MakePieceWorld(bar, materials, VoxelWorldSettings{});
    const VoxelBrush build = VoxelBrush::Sphere(aimWorld, 1.6, BrushOperation::Add, MaterialId(2));
    const uint64_t builtRemoved = DigPiece(*piece, build, localToWorld).Removed;
    const uint64_t farRemoved = DigPiece(*piece, VoxelBrush::Sphere(aimWorld + glm::dvec3(30.0, 0.0, 0.0), 1.6, BrushOperation::Subtract), localToWorld).Removed;
    const VoxelBrush dig = VoxelBrush::Sphere(aimWorld, 1.6, BrushOperation::Subtract);
    const PieceDigResult dug = DigPiece(*piece, dig, localToWorld);
    const PieceDigResult dugCopy = DigPiece(*copy, dig, localToWorld);
    uint64_t geometryWrong = 0;
    for (const glm::ivec3& v : bar)
    {
        const double distance = glm::length(glm::dvec3(v) + glm::dvec3(0.5) - glm::dvec3(5.5, 1.5, 1.5));
        geometryWrong += (piece->GetVoxel(v) == Air) != (distance < 1.6);
    }
    const bool countedRight = dug.Removed == 19 && dug.RemovedByMaterial.size() == 1 && dug.RemovedByMaterial[0] == std::pair<MaterialId, uint32_t>(3, 19) &&
                              !dug.Samples.empty();
    std::vector<glm::ivec3> left, leftCopy;
    PieceVoxels(*piece, left);
    PieceVoxels(*copy, leftCopy);
    const std::vector<std::vector<glm::ivec3>> groups = ConnectedGroups(*piece);
    const bool split = groups.size() == 2 && groups[0].size() == 40 && groups[1].size() == 31;

    // 4. A ray straight down the local -Y onto local voxel (2, 2, 1) from 8.5 voxels above its top face.
    const glm::dvec3 rayOrigin(localToWorld * glm::dvec4(2.5, 11.5, 1.5, 1.0));
    const glm::dvec3 rayDirection(localToWorld * glm::dvec4(0.0, -1.0, 0.0, 0.0));
    const PieceRayHit ray = RaycastPiece(*piece, localToWorld, rayOrigin, rayDirection, 40.0);
    const glm::dvec3 wantNormal(localToWorld * glm::dvec4(0.0, 1.0, 0.0, 0.0));
    const glm::dvec3 wantCenter(localToWorld * glm::dvec4(2.5, 2.5, 1.5, 1.0));
    const bool rayRight = ray.Found && ray.Voxel == glm::ivec3(2, 2, 1) && std::abs(ray.Distance - 8.5) < 1e-3 && glm::length(ray.Normal - wantNormal) < 1e-4 &&
                          glm::length(ray.VoxelCenter - wantCenter) < 1e-6 && ray.Material == 3;
    const bool missRight = !RaycastPiece(*piece, localToWorld, rayOrigin, -rayDirection, 40.0).Found &&
                           !RaycastPiece(*piece, localToWorld, rayOrigin, rayDirection, 5.0).Found; // (away, and not far enough)
    // ... and through the hole (local x 5 is gone): no hit.
    const bool holeRight = !RaycastPiece(*piece, localToWorld, glm::dvec3(localToWorld * glm::dvec4(5.5, 11.5, 1.5, 1.0)), rayDirection, 40.0).Found;

    CHECK(pointWrong == 0 && madeExact && builtRemoved == 0 && farRemoved == 0 && countedRight && geometryWrong == 0 && left == leftCopy && split &&
              rayRight && missRight && holeRight,
          "ContainsPoint = Contains at {} voxel centres ({} wrong); a 90-voxel bar turned 37/20 degrees: a build takes {}, a brush 30 voxels away {}, "
          "the dig {} (19 expected; {} by geometry wrong); the same on a copy {}; {} group(s) of {} / {} (40 / 31 expected); the ray hits ({}, {}, {}) "
          "at {:.4f} (8.5 expected) {}, misses away / short {}, through the hole {}",
          pointChecks, pointWrong, builtRemoved, farRemoved, dug.Removed, geometryWrong, left == leftCopy ? "alike" : "DIFFERENT", groups.size(),
          groups.empty() ? 0 : groups[0].size(), groups.size() > 1 ? groups[1].size() : 0, ray.Voxel.x, ray.Voxel.y, ray.Voxel.z, ray.Distance,
          rayRight ? "right" : "WRONG", missRight ? "right" : "WRONG", holeRight ? "misses" : "HITS");
}

// Sky light per brick (VX3, Gpu::ComputeSkyLight): a hand-made world of two stacked chunks -- the lower one solid rock (uniform bricks)
// with a cave of empty bricks inside, the upper one all air -- then a shaft from the cave to the sky, then a partial brick on the shaft.
static void TestVoxelSkyLight()
{
    namespace Gpu = Nox::Voxel::Gpu;
    SECTION("voxel sky light (cave darkness)");
    auto brickOf = [](int x, int y, int z) { return static_cast<uint32_t>(x + y * 8 + z * 64); };
    auto makeWorld = [&](bool shaft, bool partialCap)
    {
        Gpu::PackedWorld world;
        world.Chunks.resize(2);
        world.Chunks[0].Chunk = glm::ivec3(0, 0, 0); // rock
        world.Chunks[1].Chunk = glm::ivec3(0, 1, 0); // air above
        world.BrickTable.assign(2 * Gpu::BrickTableStride, Gpu::EntryEmpty);
        for (uint32_t brick = 0; brick < Gpu::BricksPerChunk; ++brick)
            world.BrickTable[brick] = Gpu::EntryUniform | 1u;
        for (int z = 3; z <= 4; ++z) // the cave: 2 x 2 x 2 bricks in the middle of the rock
            for (int y = 2; y <= 3; ++y)
                for (int x = 3; x <= 4; ++x)
                    world.BrickTable[brickOf(x, y, z)] = Gpu::EntryEmpty;
        if (shaft)
            for (int y = 4; y <= 7; ++y)
                world.BrickTable[brickOf(3, y, 3)] = (partialCap && y == 7) ? (Gpu::EntryFull | 0u) : Gpu::EntryEmpty;
        Gpu::BuildChunkGrid(world);
        Gpu::ComputeSkyLight(world);
        return world;
    };

    const Gpu::PackedWorld closed = makeWorld(false, false);
    const bool airLit = Gpu::SkyLightAt(closed, 1, brickOf(0, 0, 0)) == Gpu::SkyLightMax && Gpu::SkyLightAt(closed, 1, brickOf(5, 7, 2)) == Gpu::SkyLightMax;
    const bool rockSolid = Gpu::SkyLightAt(closed, 0, brickOf(0, 7, 0)) == Gpu::SkyLightSolid;
    const bool caveDark = Gpu::SkyLightAt(closed, 0, brickOf(3, 2, 3)) == 0 && Gpu::SkyLightAt(closed, 0, brickOf(4, 3, 4)) == 0;

    const Gpu::PackedWorld open = makeWorld(true, false);
    const uint8_t shaftBottom = Gpu::SkyLightAt(open, 0, brickOf(3, 3, 3)); // under the open column: the sky straight down
    const uint8_t caveSide = Gpu::SkyLightAt(open, 0, brickOf(4, 3, 3));    // one brick sideways
    const uint8_t caveFar = Gpu::SkyLightAt(open, 0, brickOf(4, 2, 4));     // two bricks from the lit column (x, z; the column reaches the floor)

    const Gpu::PackedWorld capped = makeWorld(true, true);
    const uint8_t cap = Gpu::SkyLightAt(capped, 0, brickOf(3, 7, 3));
    const uint8_t underCap = Gpu::SkyLightAt(capped, 0, brickOf(3, 6, 3));

    CHECK(airLit && rockSolid && caveDark && shaftBottom == 15 && caveSide == 14 && caveFar == 13 && cap == 15 && underCap == 0,
          "sky light: open air {}, rock marked solid {}, a closed cave dark {}; with a shaft the cave under it {} (15), beside it {} (14), "
          "two bricks from the lit column {} (13); a partial brick on the shaft takes {} (15) and passes none on ({} below)",
          airLit, rockSolid, caveDark, shaftBottom, caveSide, caveFar, cap, underCap);

    // Taken out voxel by voxel (a felled tree's crown): its bricks keep their storage in the chunk, but are air for the light and drawing.
    Nox::Voxel::VoxelWorld grove(Nox::Voxel::VoxelWorldSettings{});
    grove.LoadRegion(glm::ivec3(0), glm::ivec3(0));
    auto fill = [&grove](int from, int to, Nox::Voxel::MaterialId material)
    {
        for (int z = 0; z < 64; ++z)
            for (int y = from; y < to; ++y)
                for (int x = 0; x < 64; ++x)
                    grove.SetVoxel(glm::ivec3(x, y, z), material);
    };
    auto underCrown = [&]()
    {
        std::vector<Gpu::PackedChunk> chunks;
        chunks.push_back(*Gpu::PackChunk(grove, glm::ivec3(0)));
        const size_t surface = chunks[0].SurfaceBricks.size();
        return std::make_pair(Gpu::SkyLightAt(Gpu::AssembleWorld(chunks, 0), 0, brickOf(4, 1, 4)), surface);
    };
    fill(0, 4, 1);
    fill(17, 31, 2);
    const auto [covered, crownBricks] = underCrown();
    fill(17, 31, Nox::Voxel::Air);
    const auto [cleared, groundBricks] = underCrown();
    CHECK(covered == 0 && cleared == Gpu::SkyLightMax && crownBricks == 228 && groundBricks == 84, // (three levels: 192 + 32 + 4, 64 + 16 + 4)
          "sky light where a crown was taken out voxel by voxel: {} under it (0), {} after (15); {} bricks drawn (228), {} after (84)", covered,
          cleared, crownBricks, groundBricks);

    // Which sides of a brick its air connects, against a plain flood voxel by voxel: random bricks from nearly empty to nearly full.
    std::mt19937 random(7);
    size_t wrongPaths = 0, connected = 0, closedPairs = 0;
    for (int run = 0; run < 2000; ++run)
    {
        std::array<uint32_t, Gpu::MaskWords> solid{};
        for (int v = 0; v < 512; ++v)
            if (static_cast<int>(random() % 100) < run % 100)
                solid[v >> 5] |= 1u << (v & 31);
        uint16_t expected = 0;
        std::array<bool, 512> seen{};
        for (int start = 0; start < 512; ++start)
        {
            if (seen[start] || (solid[start >> 5] >> (start & 31) & 1u) != 0u)
                continue;
            std::vector<int> pocket{ start };
            seen[start] = true;
            std::array<bool, 6> touches{};
            for (size_t head = 0; head < pocket.size(); ++head)
            {
                const glm::ivec3 at(pocket[head] & 7, pocket[head] >> 3 & 7, pocket[head] >> 6);
                for (int side = 0; side < 6; ++side)
                {
                    glm::ivec3 next = at;
                    next[side / 2] += side % 2 == 0 ? 1 : -1;
                    if (next[side / 2] < 0 || next[side / 2] > 7)
                    {
                        touches[side] = true;
                        continue;
                    }
                    const int v = next.x + next.y * 8 + next.z * 64;
                    if (!seen[v] && (solid[v >> 5] >> (v & 31) & 1u) == 0u)
                    {
                        seen[v] = true;
                        pocket.push_back(v);
                    }
                }
            }
            for (uint32_t x = 0; x < 6; ++x)
                for (uint32_t y = x + 1; y < 6; ++y)
                    if (touches[x] && touches[y])
                        expected |= static_cast<uint16_t>(1u << Gpu::LightPathBit(x, y));
        }
        wrongPaths += Gpu::BrickLightPaths(solid.data()) != expected;
        connected += std::popcount(expected);
        closedPairs += 15 - std::popcount(expected);
    }
    CHECK(wrongPaths == 0 && connected > 1000 && closedPairs > 1000,
          "light paths of 2000 random bricks: {} differ from a flood voxel by voxel ({} pairs of sides connected, {} closed)", wrongPaths, connected, closedPairs);

    // A meadow (every other voxel of the ground's lowest air layer) under a loose crown, then under a roof one voxel thick with the same
    // crown on it: light between the leaves, none through the roof.
    fill(4, 40, Nox::Voxel::Air);
    for (int z = 0; z < 64; ++z)
        for (int x = 0; x < 64; ++x)
        {
            if ((x + z) % 2 == 0)
                grove.SetVoxel(glm::ivec3(x, 4, z), 2);
            for (int y = 24; y < 32; ++y)
                if (random() % 100 < 40)
                    grove.SetVoxel(glm::ivec3(x, y, z), 2);
        }
    const uint8_t underLeaves = underCrown().first;
    fill(23, 24, 1);
    const uint8_t underRoof = underCrown().first;
    CHECK(underLeaves == 13 && underRoof == 0, "sky light below a loose crown: {} two bricks under it (13), {} with a closed roof one voxel thick (0)",
          underLeaves, underRoof);
}


// Collision (VX4, VoxelCollision::Build): a scene world's chunks as static triangle meshes. Every triangle has a real voxel material --
// the voxel just behind it (its footstep surface); the meshes are welded (an edge two triangles share has the same indices: what Jolt
// needs to slide over a floor's inner edges); and the world's mesh is closed -- every directed edge, across chunks too, is matched by its
// reverse (no T-junction gap for a foot or a ray to fall through).
static void TestVoxelCollision()
{
    using namespace VoxelWorldTest;
    SECTION("voxel collision (VX4)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 2;
    Nox::Voxel::VoxelSceneWorld scene(desc);
    while (!scene.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto start = std::chrono::steady_clock::now();
    const std::vector<Nox::Voxel::VoxelCollision::Chunk> chunks = Nox::Voxel::VoxelCollision::Build(scene);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    const VoxelWorld& world = *scene.World();
    const double voxelSize = Nox::WorldUnits::FromMeters(desc.VoxelSize);

    uint64_t triangles = 0, vertices = 0, badIndex = 0, badMaterial = 0, notFlat = 0, unwelded = 0, degenerate = 0;
    std::map<std::tuple<int, int, int, int, int, int>, int> edges; // directed, in half voxels, world space
    for (const auto& chunk : chunks)
    {
        vertices += chunk.Positions.size();
        badIndex += chunk.Materials.size() * 3 != chunk.Indices.size();
        // Welded: no two vertices at one position.
        std::set<std::tuple<int, int, int>> seen;
        for (const glm::vec3& p : chunk.Positions)
        {
            const glm::ivec3 h(glm::round(glm::dvec3(p) / voxelSize * 2.0));
            unwelded += !seen.insert({ h.x, h.y, h.z }).second;
        }
        for (size_t t = 0; t + 2 < chunk.Indices.size(); t += 3)
        {
            ++triangles;
            glm::dvec3 v[3];
            bool ok = true;
            for (int e = 0; e < 3; ++e)
            {
                ok = ok && chunk.Indices[t + e] < chunk.Positions.size();
                v[e] = ok ? chunk.Origin + glm::dvec3(chunk.Positions[chunk.Indices[t + e]]) : glm::dvec3(0.0);
            }
            if (!ok)
            {
                ++badIndex;
                continue;
            }
            for (int e = 0; e < 3; ++e)
            {
                const glm::ivec3 a(glm::round(v[e] / voxelSize * 2.0)), b(glm::round(v[(e + 1) % 3] / voxelSize * 2.0));
                ++edges[{ a.x, a.y, a.z, b.x, b.y, b.z }];
            }
            // An axis-aligned face (the voxels' sides), counter-clockwise from outside: the voxel half a voxel behind its centre is solid
            // and is the triangle's material, the one in front is air.
            const glm::dvec3 cross = glm::cross(v[1] - v[0], v[2] - v[0]);
            const double length = glm::length(cross);
            if (length <= 1e-9)
            {
                ++degenerate;
                continue;
            }
            const glm::dvec3 normal = cross / length;
            notFlat += std::abs(std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z) - 1.0) > 1e-6;
            const glm::dvec3 centre = (v[0] + v[1] + v[2]) / 3.0 / voxelSize;
            const MaterialId behind = world.GetVoxel(glm::ivec3(glm::floor(centre - normal * 0.5)));
            const MaterialId front = world.GetVoxel(glm::ivec3(glm::floor(centre + normal * 0.5)));
            const MaterialId material = chunk.Materials[t / 3];
            badMaterial += material == Air || material != behind || front != Air || material >= scene.MaterialTable().Size();
        }
    }
    uint64_t unmatched = 0;
    for (const auto& [edge, count] : edges)
    {
        const auto [ax, ay, az, bx, by, bz] = edge;
        const auto reverse = edges.find({ bx, by, bz, ax, ay, az });
        unmatched += reverse == edges.end() || reverse->second != count;
    }
    CHECK(!chunks.empty() && triangles > 0 && badIndex == 0 && badMaterial == 0 && notFlat == 0 && degenerate == 0 && unwelded == 0 &&
              unmatched == 0 && vertices < triangles,
          "{} chunk bodies, {} triangles, {} vertices (welded: {} duplicates), built in {:.0f} ms; bad indices {}, wrong material / not facing air {}, "
          "not axis-aligned {}, degenerate {}; closed: {} unmatched edges",
          chunks.size(), triangles, vertices, unwelded, ms, badIndex, badMaterial, notFlat, degenerate, unmatched);
}

// Brushes (VX5, VoxelBrush.h): integer fixed-point shapes against a plain floating-point count; subtract / add / paint; the removed voxels
// counted per material; edge noise deterministic and inside the brush's bounds; a brush over a chunk corner reaches all 8 chunks; digging
// below the loaded region loads (generates) the chunk first, unless forbidden.
static void TestVoxelBrush()
{
    using namespace VoxelWorldTest;
    SECTION("voxel brushes (VX5)");

    // One block (VoxelDigTest in a block world: a brush smaller than a voxel takes none, so it digs, paints and builds a block -- a sphere
    // or box 0.45 voxels across its centre at the voxel's centre): exactly that voxel.
    {
        VoxelWorld blocks(VoxelWorldSettings{});
        VoxelChunk* chunk = blocks.Load(glm::ivec3(0));
        if (chunk)
            chunk->Fill(1);
        const glm::dvec3 centre(10.5, 20.5, 30.5);
        const BrushResult dig = ApplyBrush(blocks, VoxelBrush::Sphere(centre, 0.45, BrushOperation::Subtract));
        const bool dugOne = dig.ChangedVoxels == 1 && blocks.GetVoxel({ 10, 20, 30 }) == Air;
        const BrushResult build = ApplyBrush(blocks, VoxelBrush::Box(centre, glm::dvec3(0.45), BrushOperation::Add, 2));
        const bool builtOne = build.ChangedVoxels == 1 && blocks.GetVoxel({ 10, 20, 30 }) == 2;
        CHECK(chunk && dugOne && builtOne, "a block-sized dig changes {} voxel(s) (1: the aimed one), a block-sized build {}", dig.ChangedVoxels,
              build.ChangedVoxels);
    }

    // The plain answer: voxel centres within the shape (centre and radius exact in 1/256 voxels, so both agree to the last voxel).
    auto sphereCount = [](const glm::dvec3& c, double r)
    {
        uint64_t n = 0;
        for (int z = int(std::floor(c.z - r)) - 1; z <= int(std::ceil(c.z + r)) + 1; ++z)
            for (int y = int(std::floor(c.y - r)) - 1; y <= int(std::ceil(c.y + r)) + 1; ++y)
                for (int x = int(std::floor(c.x - r)) - 1; x <= int(std::ceil(c.x + r)) + 1; ++x)
                {
                    const glm::dvec3 d = glm::dvec3(x + 0.5, y + 0.5, z + 0.5) - c;
                    n += glm::dot(d, d) <= r * r;
                }
        return n;
    };

    VoxelWorldSettings settings;
    VoxelWorld world(settings); // no generator: unloaded chunks are air
    const glm::dvec3 centre(10.25, 20.5, -3.75);
    const BrushResult added = ApplyBrush(world, VoxelBrush::Sphere(centre, 6.5, BrushOperation::Add, 3));
    const uint64_t expectedAdd = sphereCount(centre, 6.5);
    uint64_t counted = 0;
    world.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& data)
    {
        for (int z = 0; z < ChunkSize; ++z)
            for (int y = 0; y < ChunkSize; ++y)
                for (int x = 0; x < ChunkSize; ++x)
                    counted += data.Get(x, y, z) == 3;
    });
    // Subtract a smaller sphere inside; paint a box over what is left (only solid voxels change colour).
    const BrushResult dug = ApplyBrush(world, VoxelBrush::Sphere(centre, 3.0, BrushOperation::Subtract));
    const uint64_t expectedDug = sphereCount(centre, 3.0);
    const BrushResult painted = ApplyBrush(world, VoxelBrush::Box(centre + glm::dvec3(0.0, 4.0, 0.0), glm::dvec3(10.0, 2.0, 10.0), BrushOperation::Paint, 5));
    uint64_t paintedOk = 0, paintedWrong = 0;
    for (int z = -20; z <= 20; ++z)
        for (int y = 0; y <= 40; ++y)
            for (int x = -10; x <= 30; ++x)
            {
                const glm::ivec3 v(x, y, z);
                const MaterialId m = world.GetVoxel(v);
                const glm::dvec3 d = glm::dvec3(v) + 0.5 - centre;
                const bool inSphere = glm::dot(d, d) <= 6.5 * 6.5 && glm::dot(d, d) > 9.0;
                const bool inBox = std::abs(d.x) <= 10.0 && std::abs(d.y - 4.0) <= 2.0 && std::abs(d.z) <= 10.0;
                const MaterialId expected = inSphere ? (inBox ? MaterialId(5) : MaterialId(3)) : Air;
                (m == expected ? paintedOk : paintedWrong)++;
            }
    const bool removedRight = dug.Removed.size() == 1 && dug.Removed[0].first == 3 && dug.Removed[0].second == expectedDug;

    // Edge noise: two worlds, the same brush, the same voxels (hashes); a different shape from the exact one; nothing outside its bounds.
    VoxelWorld a(settings), b(settings);
    const VoxelBrush noisy = VoxelBrush::Sphere(glm::dvec3(0.0, 0.0, 0.0), 4.0, BrushOperation::Add, 7, 1.5, 1234);
    const BrushResult na = ApplyBrush(a, noisy);
    const BrushResult nb = ApplyBrush(b, noisy);
    bool sameHashes = na.ChangedChunks == nb.ChangedChunks;
    for (const glm::ivec3& c : na.ChangedChunks)
        sameHashes = sameHashes && a.Find(c) && b.Find(c) && a.Find(c)->Hash() == b.Find(c)->Hash();
    uint64_t outside = 0;
    const glm::ivec3 lo = noisy.MinVoxel(), hi = noisy.MaxVoxel();
    a.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& data)
    {
        for (int z = 0; z < ChunkSize; ++z)
            for (int y = 0; y < ChunkSize; ++y)
                for (int x = 0; x < ChunkSize; ++x)
                {
                    const glm::ivec3 v = c * ChunkSize + glm::ivec3(x, y, z);
                    outside += data.Get(x, y, z) != Air && (glm::any(glm::lessThan(v, lo)) || glm::any(glm::greaterThan(v, hi)));
                }
    });
    const bool noiseShapes = na.ChangedVoxels != sphereCount(glm::dvec3(0.0), 4.0) && na.ChangedChunks.size() == 8; // (a corner of 8 chunks)

    // Digging below the loaded region: the chunk is generated first (rock there), unless mayLoad says no.
    VoxelMaterialTable table;
    const VoxelGeneratorSettings terrain = MakeDefaultTerrain(table);
    VoxelWorld generated(settings, std::make_shared<VoxelGenerator>(terrain, settings.VoxelSize, settings.Seed));
    const BrushResult refused = ApplyBrush(generated, VoxelBrush::Sphere(glm::dvec3(0.0, -300.0, 0.0), 5.0, BrushOperation::Subtract),
                                           [](const glm::ivec3&) { return false; });
    const BrushResult deep = ApplyBrush(generated, VoxelBrush::Sphere(glm::dvec3(0.0, -300.0, 0.0), 5.0, BrushOperation::Subtract));
    const bool loadsFirst = refused.ChangedVoxels == 0 && refused.LoadedChunks.empty() && !deep.LoadedChunks.empty() && deep.ChangedVoxels > 0;

    // Speed: a 1.5 m hand-tool blob (radius 15 voxels, noise 4) into the generated ground.
    const auto start = std::chrono::steady_clock::now();
    const BrushResult blob = ApplyBrush(generated, VoxelBrush::Sphere(glm::dvec3(0.0, -300.0, 0.0), 15.0, BrushOperation::Subtract, Air, 4.0, 9));
    const double blobMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    CHECK(added.ChangedVoxels == expectedAdd && counted == expectedAdd && dug.ChangedVoxels == expectedDug && removedRight && paintedWrong == 0 &&
              painted.ChangedVoxels > 0 && sameHashes && outside == 0 && noiseShapes && loadsFirst,
          "sphere r 6.5: {} voxels (plain count {}); dug {} (plain {}), removed counted per material {}; paint: {} voxels right, {} wrong; "
          "noisy brush: same voxels in two worlds {}, {} voxels in {} chunks, none outside its bounds ({}); digging below the region loads "
          "the chunk first {} ({} loaded); a 1.5 m noisy blob: {} voxels in {:.2f} ms",
          added.ChangedVoxels, expectedAdd, dug.ChangedVoxels, expectedDug, removedRight, paintedOk, paintedWrong, sameHashes, na.ChangedVoxels,
          na.ChangedChunks.size(), outside, loadsFirst, deep.LoadedChunks.size(), blob.ChangedVoxels, blobMs);
}

// Editing a scene's world (VX5, VoxelSceneWorld::Apply): a Play copy is edited, the editor's world stays as it was; after many digs and
// builds every voxel read through the packed GPU layout (brick table -> pool -> palette) is the world's voxel, every exposed brick is in
// the surface list, and the GPU walk hits what a plain voxel walk hits; edits append to the spare room until it runs out, then
// everything is repacked (a new generation) -- still exact.
static void TestVoxelEditing()
{
    using namespace VoxelWorldTest;
    namespace Gpu = Nox::Voxel::Gpu;
    SECTION("voxel world editing (VX5)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 2;
    Nox::Voxel::VoxelSceneWorld original(desc);
    while (!original.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto cloneStart = std::chrono::steady_clock::now();
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> edited = original.CloneForEditing();
    const double cloneMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cloneStart).count();
    const bool adopts = edited->GpuSource() == &original && edited->Packed().Pool == original.Packed().Pool;

    // The packed world's view of a voxel (the G-buffer resolve's read).
    auto packedVoxel = [](const Gpu::PackedWorld& gpu, const glm::ivec3& v) -> MaterialId
    {
        const glm::ivec3 g = ChunkOf(v) - gpu.GridMin;
        if (glm::any(glm::lessThan(g, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(g, gpu.GridSize)))
            return Air;
        const uint32_t slot = gpu.Grid[g.x + gpu.GridSize.x * (g.y + gpu.GridSize.y * static_cast<size_t>(g.z))];
        if (slot == Gpu::NoChunk)
            return Air;
        const glm::ivec3 l = LocalOf(v);
        const uint32_t entry = gpu.BrickTable[slot * Gpu::BrickTableStride + BrickInChunk(l.x / 8, l.y / 8, l.z / 8)];
        if (entry == Gpu::EntryEmpty)
            return Air;
        if ((entry & Gpu::EntryUniform) != 0u)
            return static_cast<MaterialId>(entry & 0xffffu);
        const uint32_t voxel = static_cast<uint32_t>(VoxelInBrick(l.x % 8, l.y % 8, l.z % 8));
        const uint32_t index = Gpu::BrickPaletteIndex(gpu.Pool.data() + (entry & Gpu::EntryPayload), voxel);
        return static_cast<MaterialId>(gpu.Palettes[gpu.Chunks[slot].PaletteOffset + index]);
    };
    // Every voxel of every loaded chunk, and every exposed brick listed.
    auto verify = [&](const Nox::Voxel::VoxelSceneWorld& scene, uint64_t& wrong, uint64_t& missingSurface)
    {
        const Gpu::PackedWorld& gpu = scene.Packed();
        const VoxelWorld& world = *scene.World();
        std::set<std::tuple<int, int, int, int>> listed;
        for (uint32_t entry : gpu.SurfaceList)
        {
            if (entry == Gpu::SurfaceHole)
                continue; // (a slot's unused room, VX6)
            if (Gpu::BrickLod(Gpu::SurfaceBrick(entry)) != 0)
                continue;
            const glm::ivec3 c = gpu.Chunks[Gpu::SurfaceSlot(entry)].Chunk;
            listed.insert({ c.x, c.y, c.z, static_cast<int>(Gpu::SurfaceBrick(entry)) });
        }
        wrong = missingSurface = 0;
        world.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& chunk)
        {
            for (int32_t z = 0; z < ChunkSize; ++z)
                for (int32_t y = 0; y < ChunkSize; ++y)
                    for (int32_t x = 0; x < ChunkSize; ++x)
                        wrong += packedVoxel(gpu, c * ChunkSize + glm::ivec3(x, y, z)) != chunk.Get(x, y, z);
            for (int32_t brick = 0; brick < BrickCount; ++brick)
            {
                if (chunk.GetBrickKind(brick) == BrickKind::Empty)
                    continue;
                const glm::ivec3 b(brick % 8, (brick / 8) % 8, brick / 64);
                bool exposed = false;
                for (int32_t i = 0; i < 512 && !exposed; ++i)
                {
                    const glm::ivec3 v = c * ChunkSize + b * 8 + glm::ivec3(i % 8, (i / 8) % 8, i / 64);
                    if (world.GetVoxel(v) == Air)
                        continue;
                    static constexpr int n[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
                    for (int k = 0; k < 6 && !exposed; ++k)
                        exposed = world.GetVoxel(v + glm::ivec3(n[k][0], n[k][1], n[k][2])) == Air;
                }
                missingSurface += exposed && !listed.contains({ c.x, c.y, c.z, brick });
            }
        });
    };
    // The surface height at a column (the first solid voxel from above).
    auto surfaceAt = [](const VoxelWorld& world, int x, int z)
    {
        int y = 400;
        while (y > -400 && world.GetVoxel(glm::ivec3(x, y, z)) == Air)
            --y;
        return y;
    };

    // 1. Many edits: hand-tool digs (1.5 m noisy blobs) along the ground, a tunnel down below the loaded chunks, builds of stone boxes.
    std::mt19937 rng(77);
    double editMs = 0.0, worstMs = 0.0;
    int edits = 0, repacks = 0;
    uint64_t removed = 0;
    const int surfaceBefore = surfaceAt(*original.World(), 5, 5);
    for (int i = 0; i < 120; ++i)
    {
        const int x = static_cast<int>(rng() % 200) - 100, z = static_cast<int>(rng() % 200) - 100;
        const int y = surfaceAt(*edited->World(), x, z);
        Nox::Voxel::VoxelBrush brush;
        if (i % 3 == 2)
            brush = VoxelBrush::Box(glm::dvec3(x, y + 6, z), glm::dvec3(4.0, 4.0, 4.0), BrushOperation::Add, 3);
        else
            brush = VoxelBrush::Sphere(glm::dvec3(x, y, z), 7.5, BrushOperation::Subtract, Air, 2.0, static_cast<uint32_t>(i));
        const Nox::Voxel::VoxelSceneWorld::EditResult r = edited->Apply(brush);
        editMs += r.Milliseconds;
        worstMs = std::max(worstMs, r.Milliseconds);
        repacks += r.Repacked;
        for (const auto& [material, count] : r.Brush.Removed)
            removed += count;
        ++edits;
    }
    // A shaft straight down from the surface at (5, 5), 40 m: below the loaded chunks (they load as it goes).
    size_t loadedByShaft = 0;
    for (int depth = 0; depth < 400; depth += 10)
    {
        const Nox::Voxel::VoxelSceneWorld::EditResult r =
            edited->Apply(VoxelBrush::Cylinder(glm::dvec3(5.5, surfaceBefore - depth, 5.5), 6.0, 6.0, BrushOperation::Subtract));
        loadedByShaft += r.Brush.LoadedChunks.size();
        repacks += r.Repacked;
        editMs += r.Milliseconds;
        worstMs = std::max(worstMs, r.Milliseconds);
        ++edits;
    }
    uint64_t wrong = 0, missing = 0;
    verify(*edited, wrong, missing);
    // The sky light the worker thread computed after the edits equals a full computation now.
    edited->FinishSkyLight();
    Gpu::PackedWorld fresh = edited->Packed();
    Gpu::ComputeSkyLight(fresh);
    const bool skyCurrent = fresh.SkyLight == edited->Packed().SkyLight;
    const bool originalIntact = surfaceAt(*original.World(), 5, 5) == surfaceBefore && original.EditRevision() == 0 &&
                                edited->World()->GetVoxel(glm::ivec3(5, surfaceBefore - 100, 5)) == Air;

    // 2. Rays: the packed world's walk hits what the plain walk hits (cameras above the dug ground, looking down and around).
    uint64_t rays = 0, rayWrong = 0;
    for (int i = 0; i < 2000; ++i)
    {
        const int x = static_cast<int>(rng() % 200) - 100, z = static_cast<int>(rng() % 200) - 100;
        const glm::ivec3 originVoxel(x, surfaceAt(*edited->World(), x, z) + 30, z);
        const glm::vec3 direction = glm::normalize(glm::vec3(static_cast<float>(rng() % 2001) / 1000.0f - 1.0f, -1.0f,
                                                             static_cast<float>(rng() % 2001) / 1000.0f - 1.0f));
        const glm::vec3 origin(0.37f, 0.61f, 0.23f);
        const Gpu::Hit a = Gpu::TraceWorld(edited->Packed(), originVoxel, origin, direction, 400.0f);
        const Gpu::Hit b = Gpu::TraceReference(*edited->World(), originVoxel, origin, direction, 400.0f);
        ++rays;
        rayWrong += a.Found != b.Found || (a.Found && (a.Voxel != b.Voxel || std::abs(a.T - b.T) > 1e-3f * std::max(1.0f, b.T)));
    }

    // 3. Out of room: building a tower far above the grid's margin repacks everything (a new generation) -- still exact.
    const uint64_t generationBefore = edited->Generation();
    const Nox::Voxel::VoxelSceneWorld::EditResult tower = edited->Apply(VoxelBrush::Box(glm::dvec3(0.0, 800.0, 0.0), glm::dvec3(3.0, 40.0, 3.0), BrushOperation::Add, 3));
    uint64_t wrongAfterRepack = 0, missingAfterRepack = 0;
    verify(*edited, wrongAfterRepack, missingAfterRepack);

    CHECK(adopts && wrong == 0 && missing == 0 && skyCurrent && originalIntact && rayWrong == 0 && tower.Repacked && edited->Generation() == generationBefore + 1 &&
              wrongAfterRepack == 0 && missingAfterRepack == 0 && loadedByShaft > 0 && edited->PrefixLayoutValid(),
          "clone for Play in {:.1f} ms (keeps the GPU layout {}); {} edits ({} voxels removed, {} chunks loaded by a 40 m shaft): {:.2f} ms an "
          "edit on average, worst {:.2f} ms, {} repacks; every voxel reads back ({} wrong), surface list complete ({} missing), sky light "
          "(worker thread) current {}; the editor's "
          "world untouched {}; {} rays, {} disagree; a tower above the grid repacks (generation {}) and stays exact ({} wrong, {} missing)",
          cloneMs, adopts, edits, removed, loadedByShaft, editMs / edits, worstMs, repacks, wrong, missing, skyCurrent, originalIntact, rays, rayWrong,
          edited->Generation(), wrongAfterRepack, missingAfterRepack);
}

// Collision after edits (VX5, VoxelCollision::Update): only the parts near an edit meshed again and the chunks whose triangles that
// changes rebuilt -- and the result is the full build's, chunk for chunk, bit for bit (positions, indices, materials).
static void TestVoxelCollisionEdits()
{
    using namespace VoxelWorldTest;
    SECTION("voxel collision after edits (VX5)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 2;
    auto scene = std::make_shared<Nox::Voxel::VoxelSceneWorld>(desc);
    while (!scene->IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    Nox::Voxel::VoxelCollision collision(scene);
    while (!collision.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> edited = scene->CloneForEditing();
    std::shared_ptr<Nox::Voxel::VoxelCollision> live = collision.CloneFor(edited);

    auto surfaceAt = [](const VoxelWorld& world, int x, int z)
    {
        int y = 400;
        while (y > -400 && world.GetVoxel(glm::ivec3(x, y, z)) == Air)
            --y;
        return y;
    };
    std::mt19937 rng(5);
    double updateMs = 0.0, worstMs = 0.0;
    size_t rebuiltChunks = 0;
    int edits = 0;
    auto edit = [&](const VoxelBrush& brush)
    {
        const Nox::Voxel::VoxelSceneWorld::EditResult r = edited->Apply(brush);
        const auto start = std::chrono::steady_clock::now();
        const std::vector<Nox::Voxel::VoxelCollision::Chunk> rebuilt =
            live->Update(*edited->World(), brush.MinVoxel(), brush.MaxVoxel(), r.Brush.ChangedChunks, r.Brush.LoadedChunks);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        updateMs += ms;
        worstMs = std::max(worstMs, ms);
        rebuiltChunks += rebuilt.size();
        ++edits;
    };
    for (int i = 0; i < 60; ++i)
    {
        const int x = static_cast<int>(rng() % 220) - 110, z = static_cast<int>(rng() % 220) - 110;
        const int y = surfaceAt(*edited->World(), x, z);
        if (i % 4 == 3)
            edit(VoxelBrush::Box(glm::dvec3(x, y + 5, z), glm::dvec3(3.0, 3.0, 3.0), BrushOperation::Add, 2));
        else
            edit(VoxelBrush::Sphere(glm::dvec3(x, y, z), 7.5, BrushOperation::Subtract, Air, 2.0, static_cast<uint32_t>(i)));
    }
    // Over chunk corners and down below the loaded chunks (new chunks).
    edit(VoxelBrush::Sphere(glm::dvec3(0.0, surfaceAt(*edited->World(), 0, 0), 0.0), 12.0, BrushOperation::Subtract));
    const int deepY = surfaceAt(*edited->World(), 20, 20);
    for (int depth = 0; depth < 300; depth += 10)
        edit(VoxelBrush::Cylinder(glm::dvec3(20.5, deepY - depth, 20.5), 5.0, 6.0, BrushOperation::Subtract));

    // The full build of the edited world, compared chunk by chunk.
    const std::vector<Nox::Voxel::VoxelCollision::Chunk> full = Nox::Voxel::VoxelCollision::Build(*edited);
    std::map<std::tuple<int, int, int>, const Nox::Voxel::VoxelCollision::Chunk*> fullOf, liveOf;
    for (const auto& chunk : full)
        fullOf[{ chunk.Coord.x, chunk.Coord.y, chunk.Coord.z }] = &chunk;
    for (const auto& chunk : live->Chunks())
        if (!chunk.Indices.empty())
            liveOf[{ chunk.Coord.x, chunk.Coord.y, chunk.Coord.z }] = &chunk;
    uint64_t differing = 0;
    for (const auto& [coord, chunk] : fullOf)
    {
        const auto found = liveOf.find(coord);
        differing += found == liveOf.end() || found->second->Positions != chunk->Positions || found->second->Indices != chunk->Indices ||
                     found->second->Materials != chunk->Materials;
    }
    differing += liveOf.size() > fullOf.size() ? liveOf.size() - fullOf.size() : 0;
    uint64_t fullTriangles = 0;
    for (const auto& chunk : full)
        fullTriangles += chunk.Indices.size() / 3;

    CHECK(differing == 0 && live->Triangles() == fullTriangles && rebuiltChunks < static_cast<size_t>(edits) * 4,
          "{} edits: {:.2f} ms an update on average, worst {:.2f} ms, {:.1f} chunks rebuilt per edit; the result against a full build: {} of {} "
          "chunks differ, {} triangles (full build {})",
          edits, updateMs / edits, worstMs, static_cast<double>(rebuiltChunks) / edits, differing, full.size(), live->Triangles(), fullTriangles);
}

// Saved edits (VX5 part 2, VoxelEdits): the log round-trips through its binary and text forms and refuses damage; a world built from
// the scene's description with the log equals the world the edits were made in, chunk for chunk -- and so does one built from the
// log compacted into chunk snapshots; edits made on other terrain are applied with a warning.
static void TestVoxelSavedEdits()
{
    using namespace VoxelWorldTest;
    SECTION("voxel saved edits (VX5)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 2;
    auto edited = std::make_shared<Nox::Voxel::VoxelSceneWorld>(desc);
    while (!edited->IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));

    auto surfaceAt = [](const VoxelWorld& world, int x, int z)
    {
        int y = 400;
        while (y > -400 && world.GetVoxel(glm::ivec3(x, y, z)) == Air)
            --y;
        return y;
    };
    // The editor's way: each brush applied to the world in place, and appended to the log.
    auto log = std::make_shared<const VoxelEdits>(VoxelEdits{ edited->GeneratorHash(), desc.Seed, desc.VoxelSize });
    std::mt19937 rng(31);
    for (int i = 0; i < 40; ++i)
    {
        const int x = static_cast<int>(rng() % 220) - 110, z = static_cast<int>(rng() % 220) - 110;
        const int y = surfaceAt(*edited->World(), x, z);
        VoxelBrush brush;
        std::string material;
        if (i % 5 == 4)
        {
            material = "Stone";
            brush = VoxelBrush::Box(glm::dvec3(x, y + 4, z), glm::dvec3(3.0, 3.0, 3.0), BrushOperation::Add, edited->MaterialTable().Find(material));
        }
        else if (i % 5 == 3)
        {
            material = "Iron Ore";
            brush = VoxelBrush::Sphere(glm::dvec3(x, y, z), 5.0, BrushOperation::Paint, edited->MaterialTable().Find(material));
        }
        else
            brush = VoxelBrush::Sphere(glm::dvec3(x, y, z), 7.5, BrushOperation::Subtract, Air, 2.0, static_cast<uint32_t>(i));
        edited->Apply(brush);
        log = log->With(brush, material);
    }
    // A shaft below the loaded chunks (chunks the edits load).
    const int deepY = surfaceAt(*edited->World(), 30, 30);
    for (int depth = 0; depth < 200; depth += 10)
    {
        const VoxelBrush brush = VoxelBrush::Cylinder(glm::dvec3(30.5, deepY - depth, 30.5), 5.0, 6.0, BrushOperation::Subtract);
        edited->Apply(brush);
        log = log->With(brush, std::string());
    }
    edited->SetAppliedEdits(log);

    // Binary and text round trips; damage refused.
    VoxelEdits decoded, fromText, damaged;
    std::string error;
    const std::vector<uint8_t> bytes = log->Encode();
    const bool binary = VoxelEdits::Decode(bytes, decoded, error) && decoded.Hash() == log->Hash();
    const std::string text = log->EncodeText();
    const bool textual = VoxelEdits::DecodeText(text, fromText, error) && fromText.Hash() == log->Hash();
    std::vector<uint8_t> broken = bytes;
    broken[broken.size() / 2] ^= 0x5a;
    const bool refused = !VoxelEdits::Decode(broken, damaged, error) && !VoxelEdits::Decode(std::vector<uint8_t>(bytes.begin(), bytes.begin() + 12), damaged, error);

    // Chunk-for-chunk equality of two worlds (every chunk either has; air chunks equal missing ones).
    auto sameWorld = [](const VoxelWorld& a, const VoxelWorld& b, uint64_t& differing)
    {
        differing = 0;
        auto check = [&](const VoxelWorld& one, const VoxelWorld& other)
        {
            one.ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& chunk)
            {
                const VoxelChunk* twin = other.Find(c);
                if (twin ? twin->Hash() != chunk.Hash() : !chunk.IsEmpty())
                    ++differing;
            });
        };
        check(a, b);
        check(b, a);
        return differing == 0;
    };

    // 1. The description with the log: the world built from it equals the edited one.
    Nox::Voxel::VoxelSceneWorldDesc withLog = desc;
    withLog.Edits = std::make_shared<const VoxelEdits>(fromText);
    auto replayed = std::make_shared<Nox::Voxel::VoxelSceneWorld>(withLog);
    while (!replayed->IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    uint64_t differingReplay = 0;
    const bool replayEqual = sameWorld(*edited->World(), *replayed->World(), differingReplay) && replayed->Warning().empty() &&
                             edited->Desc() == replayed->Desc();

    // 2. Compacted into chunk snapshots: the same world again.
    const std::shared_ptr<const VoxelEdits> compacted = log->Compacted(*edited->World(), edited->EditedChunks());
    Nox::Voxel::VoxelSceneWorldDesc withSnapshots = desc;
    withSnapshots.Edits = compacted;
    auto fromSnapshots = std::make_shared<Nox::Voxel::VoxelSceneWorld>(withSnapshots);
    while (!fromSnapshots->IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    uint64_t differingSnapshots = 0;
    const bool snapshotsEqual = sameWorld(*edited->World(), *fromSnapshots->World(), differingSnapshots) && compacted->Edits.empty();

    // 3. Another seed: applied, with a warning.
    Nox::Voxel::VoxelSceneWorldDesc otherSeed = withLog;
    otherSeed.Seed = desc.Seed + 1;
    Nox::Voxel::VoxelSceneWorld warned(otherSeed);
    while (!warned.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const bool warns = warned.Warning().find("other terrain") != std::string::npos;

    CHECK(binary && textual && refused && replayEqual && snapshotsEqual && warns,
          "{} edits ({} chunks touched): {} bytes encoded, {} as text; round trips binary {} text {}, damage refused {}; the world rebuilt "
          "from the log equals the edited one ({} chunks differ); compacted into {} chunk snapshots ({} bytes) equal too ({} differ); "
          "edits on another seed applied with a warning {}",
          log->Edits.size(), edited->EditedChunks().size(), bytes.size(), text.size(), binary, textual, refused, differingReplay,
          compacted->Chunks.size(), compacted->Encode().size(), differingSnapshots, warns);
}

namespace VoxelNetTest
{
    using namespace Nox::Voxel;

    // A machine: its copy of the scene's world (cloned from the one every machine built: the same seed and saved edits).
    struct Host : IVoxelNetHost
    {
        std::shared_ptr<VoxelSceneWorld> Base;
        std::shared_ptr<VoxelSceneWorld> World;
        bool Ready = true;
        std::map<uint32_t, std::vector<glm::dvec3>> Positions; // server: each client's entities (world units)
        uint64_t Edited = 0;
        VoxelSceneWorld* EditableVoxelWorld() override
        {
            if (!Ready)
                return nullptr;
            if (!World)
                World = Base->CloneForEditing();
            return World.get();
        }
        void VoxelWorldEdited(const VoxelSceneWorld::EditResult&, const glm::ivec3&, const glm::ivec3&) override { ++Edited; }
        // This machine's fallen piece (VX8 part 2), its voxels where they lie (world voxels), dug by every brush the sync applies here.
        std::set<std::tuple<int, int, int>> Piece;
        uint64_t DigVoxelPieces(const VoxelBrush& brush, std::vector<std::pair<MaterialId, uint32_t>>& removed) override
        {
            if (brush.Operation != BrushOperation::Subtract)
                return 0;
            uint32_t count = 0;
            for (auto it = Piece.begin(); it != Piece.end();)
            {
                if (brush.Contains({ std::get<0>(*it), std::get<1>(*it), std::get<2>(*it) }))
                {
                    it = Piece.erase(it);
                    ++count;
                }
                else
                    ++it;
            }
            if (count > 0)
                removed.emplace_back(MaterialId(3), count);
            return count;
        }
        void ClientPositions(uint32_t client, std::vector<glm::dvec3>& out) override { out = Positions[client]; }
        double UnitsPerMeter() const override { return 100.0; }
        void Report(Level, const std::string&) override {}
    };

    // Reliable, ordered links with a latency in ticks (what NoxNet's reliable lane gives).
    struct Message
    {
        int DeliverAt = 0;
        std::vector<uint8_t> Bytes;
    };
}

static void TestVoxelNetEdits()
{
    using namespace VoxelWorldTest;
    using namespace VoxelNetTest;
    SECTION("voxel network edits (VX5)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 2;
    auto base = std::make_shared<Nox::Voxel::VoxelSceneWorld>(desc);
    while (!base->IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const double unitsPerVoxel = desc.VoxelSize * 100.0;
    const MaterialId stone = base->MaterialTable().Find("Stone");

    constexpr int Latency = 3; // ticks each way
    int tick = 0;
    Host serverHost;
    serverHost.Base = base;
    std::map<uint32_t, Host> clientHosts;
    std::map<uint32_t, std::deque<Message>> toServer, toClient;
    std::map<uint32_t, std::unique_ptr<VoxelNetSync>> clients;
    VoxelNetSync server(VoxelNetSync::Role::Server, serverHost, [&](uint32_t to, std::span<const uint8_t> message)
    {
        toClient[to].push_back({ tick + Latency, std::vector<uint8_t>(message.begin(), message.end()) });
    });
    uint64_t malformed = 0;
    auto addClient = [&](uint32_t id, bool ready)
    {
        Host& host = clientHosts[id];
        host.Base = base;
        host.Ready = ready;
        clients[id] = std::make_unique<VoxelNetSync>(VoxelNetSync::Role::Client, host, [&, id](uint32_t, std::span<const uint8_t> message)
        {
            toServer[id].push_back({ tick + Latency, std::vector<uint8_t>(message.begin(), message.end()) });
        });
        clients[id]->SetLocalClient(id);
    };
    auto step = [&]()
    {
        ++tick;
        for (auto& [id, queue] : toServer)
            while (!queue.empty() && queue.front().DeliverAt <= tick)
            {
                Message message = std::move(queue.front());
                queue.pop_front();
                NoxNet::NetReader reader(message.Bytes);
                const uint8_t type = reader.ReadU8();
                malformed += !server.OnMessage(id, type, reader);
            }
        for (auto& [id, queue] : toClient)
            while (!queue.empty() && queue.front().DeliverAt <= tick)
            {
                Message message = std::move(queue.front());
                queue.pop_front();
                NoxNet::NetReader reader(message.Bytes);
                const uint8_t type = reader.ReadU8();
                malformed += !clients[id]->OnMessage(0, type, reader);
            }
        server.Update();
        for (auto& [id, client] : clients)
            client->Update();
    };
    auto settle = [&]()
    {
        for (int i = 0; i < 200; ++i)
        {
            step();
            bool quiet = true;
            for (auto& [id, queue] : toServer)
                quiet = quiet && queue.empty();
            for (auto& [id, queue] : toClient)
                quiet = quiet && queue.empty();
            if (quiet)
                return;
        }
    };
    // Chunks of the client that differ from the server's (or that only one of them has).
    auto differences = [&](uint32_t id)
    {
        size_t differ = 0;
        const VoxelWorld& s = *serverHost.EditableVoxelWorld()->World();
        const VoxelWorld& c = *clientHosts[id].EditableVoxelWorld()->World();
        s.ForEachChunk([&](const glm::ivec3& chunk, const VoxelChunk& data)
        {
            const VoxelChunk* other = c.Find(chunk);
            differ += !other || other->Hash() != data.Hash();
        });
        c.ForEachChunk([&](const glm::ivec3& chunk, const VoxelChunk&) { differ += s.Find(chunk) == nullptr; });
        return differ;
    };
    auto surfaceAt = [](const VoxelWorld& world, int x, int z)
    {
        for (int y = 400; y > -400; --y)
            if (world.GetVoxel({ x, y, z }) != Air)
                return y;
        return 0;
    };
    // A brush near a column's surface (voxels), in the brush's fixed point.
    std::mt19937 random(7);
    auto dig = [&](int x, int z, double radius)
    {
        const int y = surfaceAt(*base->World(), x, z);
        return VoxelBrush::Sphere(glm::dvec3(x, y, z), radius, BrushOperation::Subtract, Air, 1.0, random());
    };
    auto build = [&](int x, int z)
    {
        const int y = surfaceAt(*base->World(), x, z);
        return VoxelBrush::Box(glm::dvec3(x, y + 4, z), glm::dvec3(3.0), BrushOperation::Add, stone);
    };
    auto positionAt = [&](int x, int z) { return glm::dvec3(x, surfaceAt(*base->World(), x, z) + 18, z) * unitsPerVoxel; };

    // 1. Client 1 joins; the server edits on its own (a script: no limits).
    addClient(1, true);
    server.OnClientJoined(1);
    serverHost.Positions[1] = { positionAt(20, 20) };
    settle();
    const bool firstSynchronized = clients[1]->IsSynchronized();
    for (int i = 0; i < 10; ++i)
        server.Apply(dig(-40 + i * 9, -30, 6.0), "");
    settle();
    const size_t afterServerEdits = differences(1);

    // 2. Both clients dig and build where they stand, overlapping, while the server edits too; client 2 joins half-way.
    addClient(2, true);
    serverHost.Positions[2] = { positionAt(28, 24) };
    const auto start = std::chrono::steady_clock::now();
    uint64_t predictedRefused = 0;
    for (int i = 0; i < 30; ++i)
    {
        std::string refused;
        const int jx = static_cast<int>(random() % 30) - 15, jz = static_cast<int>(random() % 30) - 15;
        clients[1]->Apply(i % 5 == 4 ? build(20 + jx, 20 + jz) : dig(20 + jx, 20 + jz, 4.0), i % 5 == 4 ? "Stone" : "", &refused);
        predictedRefused += !refused.empty();
        if (i == 12)
            server.OnClientJoined(2);
        if (i > 15)
        {
            refused.clear();
            clients[2]->Apply(i % 3 == 0 ? build(26 + jz, 22 + jx) : dig(26 + jz, 22 + jx, 4.0), i % 3 == 0 ? "Stone" : "", &refused);
            predictedRefused += !refused.empty();
        }
        if (i % 7 == 0)
            server.Apply(dig(22 + jx, 18 + jz, 5.0), "");
        step();
    }
    settle();
    const double concurrentMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    const size_t differ1 = differences(1), differ2 = differences(2);
    const size_t pendingLeft = clients[1]->PendingCount() + clients[2]->PendingCount();

    // 3. Refused brushes: out of reach (put back from the server's chunks), too big (refused before sending), too fast (a burst).
    VoxelNetLimits limits;
    limits.EditsPerSecond = 5.0f;
    server.SetLimits(limits);
    clients[1]->SetLimits(limits);
    const uint64_t rejectedBefore = server.GetStats().Rejected;
    clients[1]->Apply(dig(-60, -60, 4.0), "");           // ~110 m from its entity
    std::string tooBig;
    const VoxelSceneWorld::EditResult big = clients[1]->Apply(dig(20, 20, 40.0), "", &tooBig); // 4 m
    settle();
    const uint64_t reachRejected = server.GetStats().Rejected - rejectedBefore;
    for (int i = 0; i < 20; ++i)
        clients[1]->Apply(dig(18 + i % 5, 21, 3.0), "");
    settle();
    const uint64_t burstRejected = server.GetStats().Rejected - rejectedBefore - reachRejected;
    const size_t differAfterRejects = differences(1);

    // 4. A client whose chunk differs (a bug, a lost update): found by the next server edit there and replaced.
    Host& host2 = clientHosts[2];
    host2.EditableVoxelWorld()->Apply(VoxelBrush::Box(glm::dvec3(30, surfaceAt(*base->World(), 30, 30), 30), glm::dvec3(5.0), BrushOperation::Paint,
                                                      stone));
    const size_t corrupted = differences(2);
    server.Apply(dig(31, 31, 3.0), "");
    settle();
    const size_t differAfterRepair = differences(2);
    const uint64_t mismatches2 = clients[2]->GetStats().HashMismatches;

    // 5. A late joiner whose generated terrain differs in one place (another compiler or CPU), its world still being built when the
    // server's messages arrive.
    addClient(3, false);
    serverHost.Positions[3] = { positionAt(0, 0) };
    clientHosts[3].Base = base->CloneForEditing();
    clientHosts[3].Base->Apply(VoxelBrush::Sphere(glm::dvec3(-20, surfaceAt(*base->World(), -20, 10) - 20, 10), 8.0, BrushOperation::Subtract));
    server.OnClientJoined(3);
    for (int i = 0; i < 10; ++i)
        step(); // (messages wait: its world is not ready)
    const bool waited = !clients[3]->IsSynchronized();
    clientHosts[3].Ready = true;
    settle();
    const bool joined3 = clients[3]->IsSynchronized();
    const size_t differ3 = differences(3);
    const uint64_t received3 = clients[3]->GetStats().ChunksReceived, mismatches3 = clients[3]->GetStats().HashMismatches;

    // 6. Malformed messages are refused (the caller drops the connection).
    const uint64_t malformedBefore = malformed;
    {
        const uint8_t truncated[] = { 7, 0, 0 }; // an edit request cut short
        NoxNet::NetReader reader(truncated);
        malformed += !server.OnMessage(1, static_cast<uint8_t>(VoxelNetMessage::EditRequest), reader);
        const uint8_t oversized[] = { 0xff, 0x01 }; // a chunk request for 255 chunks
        NoxNet::NetReader reader2(oversized);
        malformed += !server.OnMessage(1, static_cast<uint8_t>(VoxelNetMessage::ChunkRequest), reader2);
        const uint8_t garbage[] = { 1, 2, 3 };
        NoxNet::NetReader reader3(garbage);
        malformed += !clients[1]->OnMessage(0, static_cast<uint8_t>(VoxelNetMessage::Edit), reader3);
    }
    const uint64_t refusedMalformed = malformed - malformedBefore;

    // Every client's packed (GPU) copy reads back its voxels, also in the chunks the server's copies replaced.
    uint64_t packedWrong = 0;
    for (auto& [id, host] : clientHosts)
    {
        namespace Gpu = Nox::Voxel::Gpu;
        const Gpu::PackedWorld& gpu = host.EditableVoxelWorld()->Packed();
        auto packedVoxel = [&gpu](const glm::ivec3& v) -> MaterialId
        {
            const glm::ivec3 g = ChunkOf(v) - gpu.GridMin;
            if (glm::any(glm::lessThan(g, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(g, gpu.GridSize)))
                return Air;
            const uint32_t slot = gpu.Grid[g.x + gpu.GridSize.x * (g.y + gpu.GridSize.y * static_cast<size_t>(g.z))];
            if (slot == Gpu::NoChunk)
                return Air;
            const glm::ivec3 l = LocalOf(v);
            const uint32_t entry = gpu.BrickTable[slot * Gpu::BrickTableStride + BrickInChunk(l.x / 8, l.y / 8, l.z / 8)];
            if (entry == Gpu::EntryEmpty)
                return Air;
            if ((entry & Gpu::EntryUniform) != 0u)
                return static_cast<MaterialId>(entry & 0xffffu);
            const uint32_t voxel = static_cast<uint32_t>(VoxelInBrick(l.x % 8, l.y % 8, l.z % 8));
            const uint32_t index = Gpu::BrickPaletteIndex(gpu.Pool.data() + (entry & Gpu::EntryPayload), voxel);
            return static_cast<MaterialId>(gpu.Palettes[gpu.Chunks[slot].PaletteOffset + index]);
        };
        host.EditableVoxelWorld()->World()->ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& chunk)
        {
            for (int32_t z = 0; z < ChunkSize; ++z)
                for (int32_t y = 0; y < ChunkSize; ++y)
                    for (int32_t x = 0; x < ChunkSize; ++x)
                        packedWrong += packedVoxel(c * ChunkSize + glm::ivec3(x, y, z)) != chunk.Get(x, y, z);
        });
    }

    const VoxelNetSync::Stats& stats = server.GetStats();
    CHECK(packedWrong == 0 && firstSynchronized && afterServerEdits == 0 && differ1 == 0 && differ2 == 0 && pendingLeft == 0 && predictedRefused == 0 &&
          reachRejected == 1 && !tooBig.empty() && big.Brush.ChangedVoxels == 0 && burstRejected >= 10 && burstRejected <= 19 &&
          differAfterRejects == 0 && corrupted > 0 && differAfterRepair == 0 && mismatches2 > 0 && waited && joined3 && differ3 == 0 &&
          mismatches3 > 0 && refusedMalformed == 3 && malformedBefore == 0,
          "server + 3 clients, {}-tick latency: server edits reach client 1 ({} chunks differ); 30 concurrent overlapping digs and builds of "
          "two clients and the server, client 2 joining half-way ({:.0f} ms): client 1 {} / client 2 {} chunks differ, {} pending left; "
          "out of reach refused {} and put back, too big refused before sending ({}), a burst of 20 at 5 a second (at most 10 at once, "
          "fewer after the 30 before): {} refused, then {} differ; a damaged chunk ({} differ) found by the next edit there ({} hash mismatches) and replaced: {} differ; a late joiner "
          "with other terrain, its world built late (waited {}): synchronized {}, {} chunks received, {} mismatches, {} differ; malformed "
          "refused {} of 3; the clients' packed copies read back ({} voxels wrong); server sent {} edits, {} chunks, {} KB",
          Latency, afterServerEdits, concurrentMs, differ1, differ2, pendingLeft, reachRejected, tooBig, burstRejected, differAfterRejects,
          corrupted, mismatches2, differAfterRepair, waited, joined3, received3, mismatches3, differ3, refusedMalformed, packedWrong, stats.Sequence,
          stats.ChunksSent, stats.BytesSent / 1024);

    // 7. Fallen pieces (VX8 part 2): every machine has its own copy of a 5 x 5 x 5 piece in the air above client 1; a dig of client 1
    //    that reaches only the piece (the world there is air) and then one of the server's: every machine's piece loses the same voxels.
    const int pieceY = surfaceAt(*base->World(), 20, 20) + 24;
    std::set<std::tuple<int, int, int>> pieceVoxels;
    for (int z = 18; z < 23; ++z)
        for (int y = pieceY; y < pieceY + 5; ++y)
            for (int x = 18; x < 23; ++x)
                pieceVoxels.insert({ x, y, z });
    serverHost.Piece = pieceVoxels;
    for (auto& [id, host] : clientHosts)
        host.Piece = pieceVoxels;
    const uint64_t worldVoxelsBefore = serverHost.Edited;
    std::string pieceRefused;
    const VoxelSceneWorld::EditResult clientPiece =
        clients[1]->Apply(VoxelBrush::Sphere(glm::dvec3(18.5, pieceY + 2.5, 20.5), 1.6, BrushOperation::Subtract), "", &pieceRefused);
    settle();
    const size_t afterClientDig = serverHost.Piece.size();
    const VoxelSceneWorld::EditResult serverPiece = server.Apply(VoxelBrush::Sphere(glm::dvec3(22.5, pieceY + 2.5, 20.5), 1.6, BrushOperation::Subtract), "");
    settle();
    bool piecesAlike = true;
    for (auto& [id, host] : clientHosts)
        piecesAlike = piecesAlike && host.Piece == serverHost.Piece;
    const uint64_t pieceRemoved = pieceVoxels.size() - serverHost.Piece.size();
    size_t differAfterPieces = 0;
    for (auto& [id, host] : clientHosts)
        differAfterPieces += differences(id);
    CHECK(pieceRefused.empty() && clientPiece.PieceVoxelsRemoved > 0 && clientPiece.Brush.ChangedVoxels == 0 && afterClientDig == pieceVoxels.size() - clientPiece.PieceVoxelsRemoved &&
              serverPiece.PieceVoxelsRemoved > 0 && pieceRemoved == clientPiece.PieceVoxelsRemoved + serverPiece.PieceVoxelsRemoved && piecesAlike &&
              serverHost.Edited == worldVoxelsBefore && differAfterPieces == 0 && !clientPiece.Brush.Removed.empty(),
          "fallen pieces in multiplayer: client 1's dig took {} voxels of its piece{} (the world: {} changed), the server's own {}; every "
          "machine's piece the same {} ({} of 125 voxels left); the worlds untouched ({} edits on the server's world, {} chunks differ)",
          clientPiece.PieceVoxelsRemoved, pieceRefused.empty() ? "" : " -- refused: " + pieceRefused, clientPiece.Brush.ChangedVoxels,
          serverPiece.PieceVoxelsRemoved, piecesAlike ? "alike" : "DIFFERENT", serverHost.Piece.size(), serverHost.Edited - worldVoxelsBefore,
          differAfterPieces);

    // 8. A piece settling (2026-12-10): the server places its voxels (an L of stone in the air) -- every client gets the same chunks.
    std::vector<std::pair<glm::ivec3, MaterialId>> settled;
    for (int y = 0; y < 6; ++y)
        settled.emplace_back(glm::ivec3(-12, pieceY + y, -12), stone);
    for (int x = 1; x < 4; ++x)
        settled.emplace_back(glm::ivec3(-12 + x, pieceY + 5, -12), stone);
    const VoxelSceneWorld::EditResult placedHere = server.PlaceVoxels(settled);
    const VoxelSceneWorld::EditResult placedOnClient = clients[1]->PlaceVoxels(settled); // (a client places nothing)
    settle();
    uint64_t placedWrong = 0;
    for (const auto& [voxel, material] : settled)
    {
        placedWrong += serverHost.EditableVoxelWorld()->World()->GetVoxel(voxel) != material;
        for (auto& [id, host] : clientHosts)
            placedWrong += host.EditableVoxelWorld()->World()->GetVoxel(voxel) != material;
    }
    size_t differAfterPlace = 0;
    for (auto& [id, host] : clientHosts)
        differAfterPlace += differences(id);
    CHECK(!placedHere.Brush.ChangedChunks.empty() && placedOnClient.Brush.ChangedChunks.empty() && placedWrong == 0 && differAfterPlace == 0,
          "a settled piece's 9 voxels placed by the server ({} chunk(s) changed; a client's call places nothing: {}): on the server and every "
          "client {} wrong, {} chunks differ", placedHere.Brush.ChangedChunks.size(), placedOnClient.Brush.ChangedChunks.empty(), placedWrong,
          differAfterPlace);
}

// Chunk meshes after edits (VX5 part 4): only the parts VoxelMeshState::Update names are meshed again, and every part's mesh then equals
// a full build of the edited world (what Renderer/VoxelChunkMeshes does per part).
static void TestVoxelChunkMeshEdits()
{
    using namespace VoxelWorldTest;
    SECTION("voxel chunk meshes after edits (VX5)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 2;
    Nox::Voxel::VoxelSceneWorld original(desc);
    while (!original.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> world = original.CloneForEditing();
    const float voxelSize = 10.0f; // world units (0.1 m at 100 a metre)
    const MaterialId stone = world->MaterialTable().Find("Stone");

    auto partKey = [](const VoxelPart& part) { return ChunkKey(part.Chunk) * 8u + static_cast<uint64_t>(part.Index); };
    auto meshOf = [&](const VoxelMeshState& state, const VoxelPart& part)
    {
        return BuildPartMesh(state.Quads(part), world->MaterialTable(), voxelSize, part.Origin(), glm::ivec3(0), &state.Corners());
    };
    auto sameMesh = [](const VoxelPartMesh& a, const VoxelPartMesh& b)
    {
        if (a.Surfaces.size() != b.Surfaces.size() || a.Quads != b.Quads)
            return false;
        for (size_t i = 0; i < a.Surfaces.size(); ++i)
        {
            const VoxelMeshSurface& x = a.Surfaces[i];
            const VoxelMeshSurface& y = b.Surfaces[i];
            if (x.Positions != y.Positions || x.Normals != y.Normals || x.Colors != y.Colors || x.Indices != y.Indices || x.Roughness != y.Roughness ||
                x.Metallic != y.Metallic || x.Emission != y.Emission)
                return false;
        }
        return true;
    };

    VoxelMeshState state(true);
    state.Build(*world->World());
    std::map<uint64_t, VoxelPartMesh> meshes;
    for (const glm::ivec3& chunk : state.Chunks())
        for (int p = 0; p < 8; ++p)
            if (!state.Quads({ chunk, p }).empty())
                meshes[partKey({ chunk, p })] = meshOf(state, { chunk, p });
    const size_t partsBefore = meshes.size();

    auto surfaceAt = [](const VoxelWorld& voxels, int x, int z)
    {
        for (int y = 400; y > -400; --y)
            if (voxels.GetVoxel({ x, y, z }) != Air)
                return y;
        return 0;
    };
    std::mt19937 random(11);
    size_t dirtyTotal = 0, edits = 0;
    double updateMs = 0.0, worstMs = 0.0;
    for (int i = 0; i < 80; ++i)
    {
        // Digs and builds over chunk and part borders (x, z near multiples of 32), and a shaft down through several chunks.
        const int x = static_cast<int>(random() % 5) * 32 - 64 + static_cast<int>(random() % 7) - 3;
        const int z = static_cast<int>(random() % 5) * 32 - 64 + static_cast<int>(random() % 7) - 3;
        const int y = surfaceAt(*world->World(), x, z);
        VoxelBrush brush = i % 4 == 3 ? VoxelBrush::Box(glm::dvec3(x, y + 4, z), glm::dvec3(3.0), BrushOperation::Add, stone)
                                      : VoxelBrush::Sphere(glm::dvec3(x, y - (i == 40 ? 60 : 0), z), i == 40 ? 12.0 : 5.0, BrushOperation::Subtract, Air,
                                                           1.0, static_cast<uint32_t>(i));
        if (i == 40)
            brush = VoxelBrush::Cylinder(glm::dvec3(x, y - 60, z), 4.0, 64.0, BrushOperation::Subtract);
        const Nox::Voxel::VoxelSceneWorld::EditResult result = world->Apply(brush);
        if (result.Brush.ChangedVoxels == 0 && result.Brush.LoadedChunks.empty())
            continue;
        ++edits;
        const auto start = std::chrono::steady_clock::now();
        const std::vector<VoxelPart> dirty = state.Update(*world->World(), brush.MinVoxel(), brush.MaxVoxel(), result.Brush.ChangedChunks,
                                                          result.Brush.LoadedChunks);
        for (const VoxelPart& part : dirty)
        {
            if (state.Quads(part).empty())
                meshes.erase(partKey(part));
            else
                meshes[partKey(part)] = meshOf(state, part);
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        updateMs += ms;
        worstMs = std::max(worstMs, ms);
        dirtyTotal += dirty.size();
    }

    // A full build of the edited world: every part's mesh the same, none missing, none left over.
    VoxelMeshState full(true);
    full.Build(*world->World());
    size_t differ = 0, missing = 0, extra = 0, compared = 0;
    std::set<uint64_t> fullParts;
    for (const glm::ivec3& chunk : full.Chunks())
        for (int p = 0; p < 8; ++p)
        {
            const VoxelPart part{ chunk, p };
            if (full.Quads(part).empty())
                continue;
            fullParts.insert(partKey(part));
            const auto found = meshes.find(partKey(part));
            if (found == meshes.end())
            {
                ++missing;
                continue;
            }
            ++compared;
            differ += !sameMesh(found->second, meshOf(full, part));
        }
    for (const auto& [key, _] : meshes)
        extra += !fullParts.contains(key);
    CHECK(edits >= 60 && compared > 0 && differ == 0 && missing == 0 && extra == 0,
          "{} edits over part and chunk borders (and a shaft through chunks): {:.1f} parts re-meshed per edit, the state's update + their "
          "meshes {:.2f} ms an edit (worst {:.2f}); against a full build of the edited world: {} parts compared ({} before), {} differ, "
          "{} missing, {} left over",
          edits, edits ? static_cast<double>(dirtyTotal) / edits : 0.0, edits ? updateMs / edits : 0.0, worstMs, compared, partsBefore, differ,
          missing, extra);
}

// Chunk meshes in an endless world (VX6 part 3): the meshing state follows streaming and digs as VoxelChunkMeshes runs it -- changes
// queued (VoxelMeshChanges), taken into a task with a snapshot, the task run (as on a worker) one step later while the world has moved on.
// Every part's mesh then equals a full build of the world as it is.
static void TestVoxelChunkMeshStreaming()
{
    using namespace VoxelWorldTest;
    SECTION("voxel chunk meshes in an endless world (VX6)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.Streaming = true;
    desc.ViewDistance = 3;
    Nox::Voxel::VoxelSceneWorld original(desc);
    while (!original.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> world = original.CloneForEditing();
    const float voxelSize = 10.0f;
    auto partKey = [](const VoxelPart& part) { return ChunkKey(part.Chunk) * 8u + static_cast<uint64_t>(part.Index); };
    auto meshOf = [&](const VoxelMeshState& state, const VoxelPart& part)
    {
        return BuildPartMesh(state.Quads(part), world->MaterialTable(), voxelSize, part.Origin(), glm::ivec3(0), &state.Corners());
    };
    auto sameMesh = [](const VoxelPartMesh& a, const VoxelPartMesh& b)
    {
        if (a.Surfaces.size() != b.Surfaces.size() || a.Quads != b.Quads)
            return false;
        for (size_t i = 0; i < a.Surfaces.size(); ++i)
            if (a.Surfaces[i].Positions != b.Surfaces[i].Positions || a.Surfaces[i].Indices != b.Surfaces[i].Indices ||
                a.Surfaces[i].Colors != b.Surfaces[i].Colors || a.Surfaces[i].Normals != b.Surfaces[i].Normals)
                return false;
        return true;
    };

    VoxelMeshState state(true);
    state.Build(*world->World());
    std::map<uint64_t, VoxelPartMesh> meshes;
    for (const glm::ivec3& chunk : state.Chunks())
        for (int p = 0; p < 8; ++p)
            if (!state.Quads({ chunk, p }).empty())
                meshes[partKey({ chunk, p })] = meshOf(state, { chunk, p });

    VoxelMeshChanges changes;
    std::optional<VoxelMeshChanges::Task> inFlight;
    uint64_t tasks = 0, partsMeshed = 0, dirtyTotal = 0, removedTotal = 0, snapshotChunks = 0;
    double takeMs = 0.0, worstTakeMs = 0.0, runMs = 0.0;
    auto finishTask = [&]()
    {
        if (!inFlight)
            return;
        const auto start = std::chrono::steady_clock::now();
        std::vector<VoxelPart> removed;
        const std::vector<VoxelPart> dirty = VoxelMeshChanges::Run(state, *inFlight, &removed);
        runMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        for (const VoxelPart& part : removed)
            meshes.erase(partKey(part));
        for (const VoxelPart& part : dirty)
        {
            if (state.Quads(part).empty())
                meshes.erase(partKey(part));
            else
                meshes[partKey(part)] = meshOf(state, part);
        }
        partsMeshed += inFlight->Parts.size();
        dirtyTotal += dirty.size();
        removedTotal += removed.size();
        inFlight.reset();
    };
    auto takeTask = [&]()
    {
        if (changes.Empty() || inFlight)
            return;
        const auto start = std::chrono::steady_clock::now();
        inFlight = changes.TakeTask(*world->World(), 4); // (at most 4 streamed chunks a task, as the engine's 16: the rest wait)
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        takeMs += ms;
        worstTakeMs = std::max(worstTakeMs, ms);
        snapshotChunks += inFlight->SnapshotChunks;
        ++tasks;
    };

    int surface = 0;
    for (int y = 400; y > -400; --y)
        if (world->World()->GetVoxel({ 5, y, 5 }) != Air)
        {
            surface = y;
            break;
        }
    uint64_t digs = 0;
    for (int i = 0; i < 200; ++i)
    {
        world->BeginFrame();
        // Out 1200 voxels and back, a dig every 25 steps (some deep enough to load the chunk below, and kept while away).
        const glm::dvec3 at(i < 100 ? 5.0 + i * 12.0 : 5.0 + (200 - i) * 12.0, surface, 5.0);
        const Nox::Voxel::VoxelSceneWorld::StreamResult result = world->Stream({ at }, 2, 32);
        changes.AddStream(result.Loaded.Brush.LoadedChunks, result.Unloaded.Brush.ChangedChunks);
        if (i % 25 == 10)
        {
            const VoxelBrush brush = VoxelBrush::Cylinder(at - glm::dvec3(0.0, 70.0, 0.0), 6.0, 72.0, BrushOperation::Subtract);
            const Nox::Voxel::VoxelSceneWorld::EditResult edit = world->Apply(brush);
            changes.AddEdit(brush.MinVoxel(), brush.MaxVoxel(), edit.Brush.ChangedChunks, edit.Brush.LoadedChunks);
            ++digs;
        }
        // The worker's task of the last step done, the next one taken (one in flight, as the engine).
        finishTask();
        takeTask();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    world->FinishStreaming();
    for (int i = 0; i < 40; ++i)
    {
        world->BeginFrame();
        const Nox::Voxel::VoxelSceneWorld::StreamResult result = world->Stream({ glm::dvec3(5.0, surface, 5.0) }, 64, 32);
        changes.AddStream(result.Loaded.Brush.LoadedChunks, result.Unloaded.Brush.ChangedChunks);
        finishTask();
        takeTask();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    while (!changes.Empty() || inFlight)
    {
        finishTask();
        takeTask();
    }

    VoxelMeshState full(true);
    full.Build(*world->World());
    size_t differ = 0, missing = 0, extra = 0, compared = 0;
    std::set<uint64_t> fullParts;
    for (const glm::ivec3& chunk : full.Chunks())
        for (int p = 0; p < 8; ++p)
        {
            const VoxelPart part{ chunk, p };
            if (full.Quads(part).empty())
                continue;
            fullParts.insert(partKey(part));
            const auto found = meshes.find(partKey(part));
            if (found == meshes.end())
            {
                ++missing;
                continue;
            }
            ++compared;
            differ += !sameMesh(found->second, meshOf(full, part));
        }
    for (const auto& [key, _] : meshes)
        extra += !fullParts.contains(key);
    size_t stateDiffer = 0;
    for (const glm::ivec3& chunk : full.Chunks())
        for (int p = 0; p < 8; ++p)
            stateDiffer += full.Quads({ chunk, p }).size() != state.Quads({ chunk, p }).size();
    CHECK(tasks > 0 && digs > 0 && compared > 0 && differ == 0 && missing == 0 && extra == 0 && stateDiffer == 0 && removedTotal > 0,
          "{} tasks run a step late ({} parts meshed from snapshots of {} chunks in all; the scene's thread {:.2f} ms a task to take it, worst "
          "{:.2f}; the worker {:.1f} ms a task), {} deep digs among them; {} parts' triangles changed, {} parts left with their chunks; against "
          "a full build of the world at the end: {} parts compared, {} differ, {} missing, {} left over, {} parts with other rectangles",
          tasks, partsMeshed, snapshotChunks, takeMs / std::max<uint64_t>(tasks, 1), worstTakeMs, runMs / std::max<uint64_t>(tasks, 1), digs,
          dirtyTotal, removedTotal, compared, differ, missing, extra, stateDiffer);
}

// The level of detail's other half (VX6 part 4): a meshing state holding only the chunks near a point (the rest are drawn coarse) follows
// the point as it moves -- chunks entering and leaving the set queued like streaming -- and ends equal to a build of that set.
static void TestVoxelChunkMeshFineSet()
{
    using namespace VoxelWorldTest;
    SECTION("voxel chunk meshes: the full-detail set follows the camera (VX6)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 3;
    Nox::Voxel::VoxelSceneWorld scene(desc);
    while (!scene.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const VoxelWorld& world = *scene.World();
    const float voxelSize = 10.0f;
    auto meshOf = [&](const VoxelMeshState& state, const VoxelPart& part)
    {
        return BuildPartMesh(state.Quads(part), scene.MaterialTable(), voxelSize, part.Origin(), glm::ivec3(0), &state.Corners());
    };
    auto sameMesh = [](const VoxelPartMesh& a, const VoxelPartMesh& b)
    {
        if (a.Surfaces.size() != b.Surfaces.size() || a.Quads != b.Quads)
            return false;
        for (size_t i = 0; i < a.Surfaces.size(); ++i)
            if (a.Surfaces[i].Positions != b.Surfaces[i].Positions || a.Surfaces[i].Indices != b.Surfaces[i].Indices)
                return false;
        return true;
    };

    // The set: chunks whose centre lies within 1.6 chunks of the point horizontally.
    glm::dvec2 point(-2.5 * ChunkSize, 0.0);
    std::set<uint64_t> fine;
    auto inSet = [&](const glm::ivec3& chunk)
    {
        const glm::dvec2 centre = (glm::dvec2(chunk.x, chunk.z) + 0.5) * double(ChunkSize);
        return glm::length(centre - point) < 1.6 * ChunkSize;
    };
    const ChunkFilter filter = [&fine](const glm::ivec3& chunk) { return fine.contains(ChunkKey(chunk)); };
    std::vector<glm::ivec3> all;
    world.ForEachChunk([&all](const glm::ivec3& chunk, const VoxelChunk&) { all.push_back(chunk); });
    for (const glm::ivec3& chunk : all)
        if (inSet(chunk))
            fine.insert(ChunkKey(chunk));

    VoxelMeshState state(true);
    state.Build(world, nullptr, 0, &filter);
    VoxelMeshChanges changes;
    size_t entered = 0, left = 0, tasks = 0, dirtyTotal = 0, removedTotal = 0;
    for (int step = 0; step < 40; ++step)
    {
        point.x += ChunkSize * 0.125;
        std::vector<glm::ivec3> in, out;
        for (const glm::ivec3& chunk : all)
        {
            const bool now = inSet(chunk), was = fine.contains(ChunkKey(chunk));
            if (now && !was)
                in.push_back(chunk);
            if (!now && was)
                out.push_back(chunk);
        }
        for (const glm::ivec3& chunk : in)
            fine.insert(ChunkKey(chunk));
        for (const glm::ivec3& chunk : out)
            fine.erase(ChunkKey(chunk));
        entered += in.size();
        left += out.size();
        changes.AddStream(in, out);
        if (step % 3 == 2 || step == 39) // (a task every few steps: several moves netted in one)
        {
            VoxelMeshChanges::Task task = changes.TakeTask(world, 0, &filter);
            std::vector<VoxelPart> removed;
            dirtyTotal += VoxelMeshChanges::Run(state, task, &removed).size();
            removedTotal += removed.size();
            ++tasks;
        }
    }

    VoxelMeshState expected(true);
    expected.Build(world, nullptr, 0, &filter);
    size_t compared = 0, differ = 0, wrongChunks = 0;
    for (const glm::ivec3& chunk : all)
    {
        // (Held wrongly: faces kept for a chunk outside the set, or a chunk of the set missing. An empty chunk may have an entry either way.)
        bool faces = false;
        for (int p = 0; p < 8; ++p)
            faces = faces || !state.Quads({ chunk, p }).empty();
        wrongChunks += (faces && !filter(chunk)) || (expected.HasChunk(chunk) && !state.HasChunk(chunk));
        if (!expected.HasChunk(chunk))
            continue;
        for (int p = 0; p < 8; ++p)
        {
            const VoxelPart part{ chunk, p };
            if (expected.Quads(part).empty() && state.Quads(part).empty())
                continue;
            ++compared;
            differ += !sameMesh(meshOf(state, part), meshOf(expected, part));
        }
    }
    CHECK(entered > 0 && left > 0 && compared > 0 && differ == 0 && wrongChunks == 0,
          "the point moved 5 chunks: {} chunks entered the set, {} left it, {} tasks ({} parts' triangles changed, {} parts left); against a "
          "build of the final set: {} parts compared, {} differ, {} chunks held wrongly", entered, left, tasks, dirtyTotal, removedTotal, compared,
          differ, wrongChunks);
}

// Chunk meshes' level of detail (VX6 part 4): a chunk's coarse cells meshed as one part, against the plain answer -- the same cells
// written as voxels of a chunk with nothing around it, meshed by the fine mesher.
static void TestVoxelCoarseChunkMesh()
{
    using namespace VoxelWorldTest;
    SECTION("voxel chunk meshes: coarse chunks for the level of detail (VX6)");

    // A chunk with every brick kind: a solid lower part (uniform bricks), hills of two materials, scattered single voxels, empty sky.
    VoxelWorld source(VoxelWorldSettings{});
    VoxelChunk* chunk = source.Load(glm::ivec3(0));
    uint32_t seed = 12345u;
    auto random = [&seed]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    for (int z = 0; z < ChunkSize; ++z)
        for (int x = 0; x < ChunkSize; ++x)
        {
            const int height = 20 + int(8.0 * std::sin(x * 0.21) + 6.0 * std::cos(z * 0.17));
            for (int y = 0; y < ChunkSize; ++y)
            {
                MaterialId m = Air;
                if (y < 16)
                    m = 3;
                else if (y < height)
                    m = (x / 7 + z / 5) % 2 == 0 ? 1 : 2;
                else if (y < 50 && random() % 97 == 0)
                    m = static_cast<MaterialId>(4 + random() % 3);
                if (m != Air)
                    chunk->Set(x, y, z, m);
            }
        }

    std::vector<VoxelQuad> fine;
    for (int p = 0; p < 8; ++p)
        MeshChunkPart(source, glm::ivec3(0), VoxelPart{ glm::ivec3(0), p }.Offset(), fine);

    auto order = [](const VoxelQuad& a, const VoxelQuad& b)
    {
        return std::tie(a.Face, a.Slice, a.A, a.B, a.W, a.H, a.Material) < std::tie(b.Face, b.Slice, b.A, b.B, b.W, b.H, b.Material);
    };
    for (int level : { 1, 2 })
    {
        const int cell = 1 << level, cells = ChunkSize >> level;
        // The plain answer: each cell's most common solid material (ties: the lower id), as voxels of a lone chunk.
        VoxelWorld reference(VoxelWorldSettings{});
        VoxelChunk* coarse = reference.Load(glm::ivec3(0));
        uint64_t solidVoxels = 0, coveredVoxels = 0;
        for (int cz = 0; cz < cells; ++cz)
            for (int cy = 0; cy < cells; ++cy)
                for (int cx = 0; cx < cells; ++cx)
                {
                    std::map<MaterialId, int> counts;
                    for (int z = 0; z < cell; ++z)
                        for (int y = 0; y < cell; ++y)
                            for (int x = 0; x < cell; ++x)
                            {
                                const MaterialId m = chunk->Get(cx * cell + x, cy * cell + y, cz * cell + z);
                                if (m != Air)
                                    ++counts[m];
                            }
                    MaterialId best = Air;
                    int bestCount = 0;
                    for (const auto& [m, n] : counts) // (ascending ids: a tie keeps the lower)
                        if (n > bestCount)
                        {
                            best = m;
                            bestCount = n;
                        }
                    if (best != Air)
                        coarse->Set(cx, cy, cz, best);
                    for (const auto& [m, n] : counts)
                    {
                        solidVoxels += n;
                        coveredVoxels += best != Air ? n : 0;
                    }
                }
        std::vector<VoxelQuad> expected, got;
        MeshChunkPart(reference, glm::ivec3(0), glm::ivec3(0), expected);
        MeshCoarseChunk(*chunk, level, got);
        std::sort(expected.begin(), expected.end(), order);
        std::sort(got.begin(), got.end(), order);
        const bool same = expected.size() == got.size() &&
                          std::equal(expected.begin(), expected.end(), got.begin(), [](const VoxelQuad& a, const VoxelQuad& b)
                          { return a.Face == b.Face && a.Slice == b.Slice && a.A == b.A && a.B == b.B && a.W == b.W && a.H == b.H && a.Material == b.Material; });
        // Watertight within itself: its own corner set splits every T-junction (every directed edge has its reverse).
        VoxelCornerSet corners;
        corners.AddAt(glm::ivec3(0), got);
        const VoxelPartMesh mesh = BuildPartMesh(got, VoxelMaterialTable{}, 1.0f, glm::ivec3(0), glm::ivec3(0), &corners);
        std::map<std::tuple<float, float, float, float, float, float>, int> edges;
        size_t triangles = 0;
        for (const VoxelMeshSurface& surface : mesh.Surfaces)
            for (size_t t = 0; t + 2 < surface.Indices.size(); t += 3)
            {
                ++triangles;
                for (int e = 0; e < 3; ++e)
                {
                    const glm::vec3 a = surface.Positions[surface.Indices[t + e]], b = surface.Positions[surface.Indices[t + (e + 1) % 3]];
                    ++edges[{ a.x, a.y, a.z, b.x, b.y, b.z }];
                    --edges[{ b.x, b.y, b.z, a.x, a.y, a.z }];
                }
            }
        size_t open = 0;
        for (const auto& [_, n] : edges)
            open += n != 0;
        CHECK(same && open == 0 && coveredVoxels == solidVoxels,
              "level {} ({}^3 voxels a cell): {} quads equal the fine mesher's on the cells ({} expected), every solid voxel in a solid cell "
              "({} of {}), watertight ({} unmatched edges of {} triangles); {} quads at full detail", level, cell, got.size(), expected.size(),
              coveredVoxels, solidVoxels, open, triangles, fine.size());
    }
}

// An endless world's saved edits compact too (2026-12-05; before, never: a chunk streamed out would have been snapshot empty) -- the
// streamed-out edited chunks from the encodings the world keeps of them.
// Glass voxels: air to what the bricks hold, faces of their own in the meshes, solid to everything else.
static void TestVoxelGlass()
{
    using namespace VoxelWorldTest;
    namespace Gpu = Nox::Voxel::Gpu;
    SECTION("voxel glass");
    VoxelMaterialTable table;
    VoxelMaterial wall, pane;
    wall.Name = "wall";
    pane.Name = "pane";
    pane.BaseColor = glm::vec4(0.6f, 0.8f, 0.9f, 0.25f);
    pane.IOR = 1.3f;
    const MaterialId stone = table.Add(wall), glass = table.Add(pane);
    CHECK(!table.Get(stone).IsClear() && table.Get(glass).IsClear(), "only the pane is glass");
    VoxelMaterialTable read;
    std::string error;
    CHECK(VoxelMaterialTable::Deserialize(table.Serialize(), read, error) && read.Get(glass) == table.Get(glass), "a glass material is saved and read back whole");

    auto clear = std::make_shared<std::vector<uint8_t>>(std::vector<uint8_t>{ 0, 0, 1 });
    const auto fill = [&](VoxelWorld& world, MaterialId window)
    {
        world.SetClear(clear);
        for (int y = 0; y < 16; ++y) // (a wall across the border of two chunks, one voxel thick, a window in it)
            for (int x = 56; x < 72; ++x)
                world.SetVoxel(glm::ivec3(x, y, 20), x >= 60 && x < 68 && y >= 4 && y < 12 ? window : stone);
    };
    VoxelWorld world{ VoxelWorldSettings{} }, hole{ VoxelWorldSettings{} };
    fill(world, glass);
    fill(hole, Air);
    CHECK(world.GetVoxel({ 63, 5, 20 }) == glass && world.Clone()->IsClear(glass), "the world keeps the glass voxel, a copy knows it is glass");
    bool sameBricks = true;
    for (int c = 0; c < 2; ++c)
    {
        const auto a = Gpu::PackChunk(world, { c, 0, 0 }), b = Gpu::PackChunk(hole, { c, 0, 0 });
        sameBricks = sameBricks && a && b && *a->Paths == *b->Paths && a->SurfaceBricks == b->SurfaceBricks;
        for (uint32_t brick = 0; sameBricks && brick < Gpu::BrickTableStride; ++brick)
        {
            const uint32_t ea = a->Entries[brick], eb = b->Entries[brick];
            sameBricks = (ea & ~Gpu::EntryPayload) == (eb & ~Gpu::EntryPayload);
            if (sameBricks && (ea & Gpu::EntryFull) != 0u)
                for (uint32_t w = 0; w < Gpu::MaskWords; ++w)
                    sameBricks = sameBricks && a->Bricks[(ea & Gpu::EntryPayload) + w] == b->Bricks[(eb & Gpu::EntryPayload) + w];
        }
    }
    CHECK(sameBricks, "the bricks hold a window as a hole, at every level (light and rays pass it)");
    // Solid through and through but for a pane: what it covers is still drawn.
    VoxelWorld block{ VoxelWorldSettings{} };
    block.SetClear(clear);
    block.Load({ 0, 0, 0 })->Fill(stone);
    const size_t closed = Gpu::PackChunk(block, { 0, 0, 0 })->SurfaceBricks.size();
    block.SetVoxel({ 28, 28, 28 }, glass);
    CHECK(Gpu::PackChunk(block, { 0, 0, 0 })->SurfaceBricks.size() > closed, "the bricks around an enclosed glass voxel are drawn");

    const auto area = [&](const VoxelWorld& of, MaterialId material, bool collision, int level)
    {
        size_t faces = 0;
        for (int c = 0; c < 2; ++c)
        {
            std::vector<VoxelQuad> quads;
            if (level > 0)
                MeshCoarseChunk(*of.Find({ c, 0, 0 }), level, quads, true, of.Clear());
            else
                for (int p = 0; p < 8; ++p)
                    MeshChunkPart(of, { c, 0, 0 }, { p & 1, (p >> 1) & 1, p >> 2 }, quads, !collision, collision);
            for (const VoxelQuad& quad : quads)
                faces += quad.Material == material ? size_t(quad.W) * quad.H : 0;
        }
        return faces;
    };
    CHECK(area(world, glass, false, 0) == 2 * 64, "a pane has its two sides, nothing against the frame or between its voxels");
    CHECK(area(world, stone, false, 0) == area(hole, stone, false, 0), "the frame behind the glass keeps every face");
    CHECK(area(world, glass, true, 0) == 2 * 64 && area(world, stone, true, 0) + 32 == area(hole, stone, true, 0), "collision: the pane closes the wall");
    CHECK(area(world, stone, false, 1) == area(hole, stone, false, 1) && area(world, glass, false, 1) > 0, "coarse chunks: the same rule");
    std::vector<VoxelQuad> quads;
    MeshChunkPart(world, { 0, 0, 0 }, { 1, 0, 0 }, quads, true);
    const VoxelPartMesh mesh = BuildPartMesh(quads, table, 1.0f, glm::ivec3(0), glm::ivec3(0), nullptr);
    CHECK(mesh.Surfaces.size() == 2 && std::count_if(mesh.Surfaces.begin(), mesh.Surfaces.end(), [](const VoxelMeshSurface& s)
          { return std::abs(s.Transparency - 0.75f) < 1e-5f && s.IOR == 1.3f; }) == 1, "the glass is a surface of its own with its transparency and IOR");
    CHECK(VoxelCornerOpenness(world, glm::vec3(64, 8, 19), 4, 4.0f) == VoxelCornerOpenness(hole, glm::vec3(64, 8, 19), 4, 4.0f), "glass does not shade");
}

static void TestVoxelEndlessCompaction()
{
    using namespace VoxelWorldTest;
    SECTION("voxel edits compact in an endless world");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.Streaming = true;
    desc.ViewDistance = 2;
    Nox::Voxel::VoxelSceneWorld original(desc);
    while (!original.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> world = original.CloneForEditing();

    // A dig at the origin's surface.
    int surface = 600;
    while (surface > -600 && world->World()->GetVoxel({ 3, surface, 3 }) == Air)
        --surface;
    const VoxelBrush brush = VoxelBrush::Sphere(glm::dvec3(3.5, surface + 0.5, 3.5), 12.0, BrushOperation::Subtract);
    const auto edit = world->Apply(brush);
    std::map<uint64_t, uint64_t> hashes; // chunk -> its voxels after the dig
    for (const glm::ivec3& chunk : edit.Brush.ChangedChunks)
        if (const VoxelChunk* data = world->World()->Find(chunk))
            hashes[ChunkKey(chunk)] = data->Hash();
    auto edits = std::make_shared<const VoxelEdits>(VoxelEdits{ world->GeneratorHash(), desc.Seed, desc.VoxelSize })->With(brush, std::string());

    // Away until those chunks stream out (kept encoded), then compacted.
    for (int i = 0; i < 2000; ++i)
    {
        world->Stream({ glm::dvec3(4000.0, surface, 0.0) }, 8, 32);
        bool gone = true;
        for (const auto& [key, _] : hashes)
            gone = gone && !world->World()->Find(ChunkFromKey(key));
        if (gone)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::vector<glm::ivec3> touched = world->EditedChunks();
    const std::vector<glm::ivec3> kept = world->RetainedChunks();
    touched.insert(touched.end(), kept.begin(), kept.end());
    const auto compacted = edits->Compacted(*world->World(), touched, [&](const glm::ivec3& chunk) { return world->RetainedEncoding(chunk); });
    size_t matched = 0, streamedOut = 0;
    for (const auto& [key, hash] : hashes)
    {
        streamedOut += world->World()->Find(ChunkFromKey(key)) == nullptr;
        for (const VoxelEdits::ChunkSnapshot& snapshot : compacted->Chunks)
            if (ChunkKey(snapshot.Chunk) == key)
            {
                VoxelChunk decoded;
                std::string error;
                matched += VoxelChunk::Decode(snapshot.Encoded, decoded, error) && decoded.Hash() == hash;
            }
    }
    world->FinishStreaming();
    CHECK(!hashes.empty() && streamedOut == hashes.size() && matched == hashes.size() && compacted->Edits.empty(),
          "a dig changed {} chunk(s), all streamed out ({}); the compacted edits hold {} snapshot(s) and no brushes, {} of the dug chunks equal "
          "to them as they were dug", hashes.size(), streamedOut, compacted->Chunks.size(), matched);
}

// Debris (VX5 part 4b): the removed voxels a dig samples are real (solid with that material before, air after) and the same on every
// machine; the pieces thrown from them fall, rest on the voxels, never end up inside one, stay within the budget and fade out.
static void TestVoxelDebris()
{
    using namespace VoxelWorldTest;
    SECTION("voxel debris (VX5)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 2;
    Nox::Voxel::VoxelSceneWorld original(desc);
    while (!original.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> world = original.CloneForEditing();
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> twin = original.CloneForEditing();
    auto surfaceAt = [](const VoxelWorld& voxels, int x, int z)
    {
        for (int y = 400; y > -400; --y)
            if (voxels.GetVoxel({ x, y, z }) != Air)
                return y;
        return 0;
    };

    // The samples of a dig.
    const int y0 = surfaceAt(*original.World(), 10, 12);
    const VoxelBrush dig = VoxelBrush::Sphere(glm::dvec3(10, y0, 12), 7.0, BrushOperation::Subtract, Air, 1.0, 5);
    const Nox::Voxel::VoxelSceneWorld::EditResult a = world->Apply(dig);
    const Nox::Voxel::VoxelSceneWorld::EditResult b = twin->Apply(dig);
    uint64_t removedTotal = 0;
    for (const auto& [material, count] : a.Brush.Removed)
        removedTotal += count;
    size_t wrong = 0;
    for (const auto& [voxel, material] : a.Brush.RemovedSamples)
        wrong += original.World()->GetVoxel(voxel) != material || material == Air || world->World()->GetVoxel(voxel) != Air;
    const bool sameOnTwin = a.Brush.RemovedSamples == b.Brush.RemovedSamples;
    const bool sampleCount = a.Brush.RemovedSamples.size() == std::min<uint64_t>(removedTotal, BrushResult::MaxRemovedSamples);

    // The pieces: 5 s at 60 steps a second, three more digs in the first 1.5 s (the longest life is 2.6 s).
    VoxelDebris debris;
    VoxelDebris::Settings settings;
    settings.MaxPieces = 120;
    debris.SetSettings(settings);
    const float voxelsPerMeter = 1.0f / desc.VoxelSize;
    debris.Spawn(a.Brush.RemovedSamples, removedTotal, glm::dvec3(dig.Center) / 256.0, world->MaterialTable(), voxelsPerMeter);
    const size_t firstSpawn = debris.Pieces().size();
    double startHeight = 0.0;
    for (const VoxelDebris::Piece& piece : debris.Pieces())
        startHeight += piece.Position.y;
    startHeight /= std::max<size_t>(firstSpawn, 1);
    size_t inside = 0, maxAlive = 0, restedEver = 0;
    double lowestEnd = 1e9;
    for (int step = 0; step < 300; ++step)
    {
        if (step == 30 || step == 60 || step == 90)
        {
            const int x = 10 + step / 10, z = 12 - step / 15;
            const VoxelBrush more = VoxelBrush::Sphere(glm::dvec3(x, surfaceAt(*world->World(), x, z), z), 6.0, BrushOperation::Subtract, Air, 1.0,
                                                       static_cast<uint32_t>(step));
            const Nox::Voxel::VoxelSceneWorld::EditResult result = world->Apply(more);
            uint64_t total = 0;
            for (const auto& [material, count] : result.Brush.Removed)
                total += count;
            debris.Spawn(result.Brush.RemovedSamples, total, glm::dvec3(more.Center) / 256.0, world->MaterialTable(), voxelsPerMeter);
        }
        debris.Update(1.0f / 60.0f, *world->World(), voxelsPerMeter);
        maxAlive = std::max(maxAlive, debris.Pieces().size());
        size_t resting = 0;
        for (const VoxelDebris::Piece& piece : debris.Pieces())
        {
            inside += world->World()->GetVoxel(glm::ivec3(glm::floor(piece.Position))) != Air;
            resting += piece.Resting;
            if (step == 100)
                lowestEnd = std::min(lowestEnd, piece.Position.y);
        }
        restedEver = std::max(restedEver, resting);
    }
    const size_t leftAtEnd = debris.Pieces().size();
    CHECK(wrong == 0 && sameOnTwin && sampleCount && firstSpawn >= 4 && firstSpawn <= settings.MaxPiecesPerEdit && inside == 0 &&
          maxAlive <= settings.MaxPieces && restedEver > 0 && leftAtEnd == 0,
          "a dig removed {} voxels: {} sampled ({} wrong -- solid with that material before, air after), the same on a second world {}; "
          "{} pieces thrown (at most {} an edit), 5 s with three more digs: {} ever inside a voxel, at most {} alive (budget {}), up to "
          "{} resting on the ground at once, all faded after their life ({} left)",
          removedTotal, a.Brush.RemovedSamples.size(), wrong, sameOnTwin, firstSpawn, settings.MaxPiecesPerEdit, inside, maxAlive,
          settings.MaxPieces, restedEver, leftAtEnd);
    (void)startHeight;
    (void)lowestEnd;
}

// The secret layer in multiplayer (VX5 part 5, §3b): clients generate the public layer only; the server's hashes and chunks hide its
// ores, and it reveals one to a client once exposed within the reveal distance of that client's entities, or dug open by its own brush --
// each client its own (2026-12-05): a player far away does not learn the ores of another's tunnels. A client never holds an ore the server
// has not revealed to it (what an X-ray client could draw), and holds every one revealed to it. Then the game's own rules for a client's
// brushes (VoxelNetSync::SetEditFilter / SetEditApplied: the scripts' VoxelWorld.EditFilter / EditApplied).
// With `generator`: on a World Generator's land (its ore named "Iron") instead of the default terrain.
static void TestVoxelNetSecrets(const std::shared_ptr<const Nox::Voxel::VoxelWorldGen>& generator = nullptr)
{
    using namespace VoxelWorldTest;
    using namespace VoxelNetTest;
    SECTION(generator ? "voxel secret layer in multiplayer, a World Generator's land" : "voxel secret layer in multiplayer (VX5)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 2;
    desc.Generator = generator;
    auto serverBase = std::make_shared<Nox::Voxel::VoxelSceneWorld>(desc);
    Nox::Voxel::VoxelSceneWorldDesc publicDesc = desc;
    publicDesc.SecretLayer = false;
    auto clientBase = std::make_shared<Nox::Voxel::VoxelSceneWorld>(publicDesc);
    while (!serverBase->IsReady() || !clientBase->IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const MaterialId ore = serverBase->MaterialTable().Find(generator ? "Iron" : "Iron Ore");
    if (generator)
        CHECK(serverBase->GeneratorHash() == clientBase->GeneratorHash() && serverBase->GeneratorHash() != 0 && ore != Air, "server and client: the same generator ({:016x})", serverBase->GeneratorHash());
    const double unitsPerVoxel = desc.VoxelSize * 100.0;

    int tick = 0;
    Host serverHost;
    serverHost.Base = serverBase;
    std::map<uint32_t, Host> clientHosts;
    std::map<uint32_t, std::deque<Message>> toServer, toClient;
    std::map<uint32_t, std::unique_ptr<VoxelNetSync>> clients;
    VoxelNetSync server(VoxelNetSync::Role::Server, serverHost, [&](uint32_t to, std::span<const uint8_t> message)
    {
        toClient[to].push_back({ tick + 2, std::vector<uint8_t>(message.begin(), message.end()) });
    });
    VoxelNetLimits limits;
    limits.ReachMeters = 0.0f;
    limits.HideSecretLayer = true;
    limits.RevealDistanceMeters = 6.0f;
    server.SetLimits(limits);
    uint64_t malformed = 0;
    auto addClient = [&](uint32_t id)
    {
        Host& host = clientHosts[id];
        host.Base = clientBase;
        clients[id] = std::make_unique<VoxelNetSync>(VoxelNetSync::Role::Client, host, [&, id](uint32_t, std::span<const uint8_t> message)
        {
            toServer[id].push_back({ tick + 2, std::vector<uint8_t>(message.begin(), message.end()) });
        });
        clients[id]->SetLocalClient(id);
        clients[id]->SetLimits(limits);
    };
    auto settle = [&]()
    {
        for (int i = 0; i < 200; ++i)
        {
            ++tick;
            for (auto& [id, queue] : toServer)
                while (!queue.empty() && queue.front().DeliverAt <= tick)
                {
                    Message message = std::move(queue.front());
                    queue.pop_front();
                    NoxNet::NetReader reader(message.Bytes);
                    const uint8_t type = reader.ReadU8();
                    malformed += !server.OnMessage(id, type, reader);
                }
            for (auto& [id, queue] : toClient)
                while (!queue.empty() && queue.front().DeliverAt <= tick)
                {
                    Message message = std::move(queue.front());
                    queue.pop_front();
                    NoxNet::NetReader reader(message.Bytes);
                    const uint8_t type = reader.ReadU8();
                    malformed += !clients[id]->OnMessage(0, type, reader);
                }
            server.Update();
            for (auto& [id, client] : clients)
                client->Update();
            bool quiet = true;
            for (auto& [id, queue] : toServer)
                quiet = quiet && queue.empty();
            for (auto& [id, queue] : toClient)
                quiet = quiet && queue.empty();
            if (quiet && i > 2)
                return;
        }
    };
    // Every voxel where the client differs from the server: each must be an ore the server has and the client does not (unrevealed);
    // `leaked`: ores the client has that the server has not revealed (the server's own count tells how many it still hides).
    struct Diff
    {
        size_t Differ = 0, NotSecret = 0, ClientOre = 0;
    };
    auto diff = [&](uint32_t id)
    {
        Diff result;
        const VoxelWorld& s = *serverHost.EditableVoxelWorld()->World();
        const VoxelWorld& c = *clientHosts[id].EditableVoxelWorld()->World();
        s.ForEachChunk([&](const glm::ivec3& chunk, const VoxelChunk& data)
        {
            const VoxelChunk* other = c.Find(chunk);
            for (int32_t z = 0; z < ChunkSize; ++z)
                for (int32_t y = 0; y < ChunkSize; ++y)
                    for (int32_t x = 0; x < ChunkSize; ++x)
                    {
                        const MaterialId mine = other ? other->Get(x, y, z) : Air, theirs = data.Get(x, y, z);
                        result.ClientOre += mine == ore;
                        if (mine == theirs)
                            continue;
                        ++result.Differ;
                        result.NotSecret += theirs != ore || mine == ore;
                    }
        });
        return result;
    };

    // 0. The server works out its secret voxels (generating each chunk's public and secret layers on worker threads).
    const auto prepareStart = std::chrono::steady_clock::now();
    server.PrepareSecrets();
    const double prepareMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prepareStart).count();

    // 1. A client joins far from everything: it holds no ore at all, and nothing but the server's secrets differs.
    addClient(1);
    serverHost.Positions[1] = { glm::dvec3(-120.0, 200.0, -120.0) * unitsPerVoxel }; // (high above a corner: nothing within 6 m)
    server.OnClientJoined(1);
    settle();
    const Diff joined = diff(1);
    const uint64_t secretsAtStart = server.GetStats().SecretVoxels;
    const uint64_t revealedAtJoin = server.RevealedCount(1);

    // 2. A buried ore (every neighbour solid on the server, the client has the public layer's material there): the client digs next to
    //    it, the server reveals it.
    const VoxelWorld& sw = *serverHost.EditableVoxelWorld()->World();
    const VoxelWorld& cw = *clientHosts[1].EditableVoxelWorld()->World();
    glm::ivec3 buried(0);
    bool foundBuried = false;
    sw.ForEachChunk([&](const glm::ivec3& chunk, const VoxelChunk& data)
    {
        if (foundBuried || chunk.x < -1 || chunk.x > 0 || chunk.z < -1 || chunk.z > 0)
            return;
        for (int32_t z = 4; z < ChunkSize - 4 && !foundBuried; ++z)
            for (int32_t y = 4; y < ChunkSize - 4 && !foundBuried; ++y)
                for (int32_t x = 4; x < ChunkSize - 4 && !foundBuried; ++x)
                {
                    if (data.Get(x, y, z) != ore)
                        continue;
                    const glm::ivec3 v = chunk * ChunkSize + glm::ivec3(x, y, z);
                    bool solid = true;
                    for (int d = -3; d <= 3 && solid; ++d)
                        solid = sw.GetVoxel(v + glm::ivec3(d, 0, 0)) != Air && sw.GetVoxel(v + glm::ivec3(0, d, 0)) != Air && sw.GetVoxel(v + glm::ivec3(0, 0, d)) != Air;
                    if (solid && cw.GetVoxel(v) != ore)
                    {
                        buried = v;
                        foundBuried = true;
                    }
                }
    });
    const bool hiddenBeforeDig = foundBuried && cw.GetVoxel(buried) != ore;
    clients[1]->Apply(VoxelBrush::Sphere(glm::dvec3(buried) + glm::dvec3(0.5, 3.5, 0.5), 2.6, BrushOperation::Subtract), "");
    settle();
    const bool revealedByDig = foundBuried && cw.GetVoxel(buried) == ore;

    // 3. An ore exposed where nobody is (a cave wall, or the dig's neighbourhood far away): revealed only once a player comes near.
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // (the server's reveal scan runs four times a second)
    settle();
    glm::ivec3 exposed(0);
    bool foundExposed = false;
    sw.ForEachChunk([&](const glm::ivec3& chunk, const VoxelChunk& data)
    {
        for (int32_t z = 1; z < ChunkSize - 1 && !foundExposed; ++z)
            for (int32_t y = 1; y < ChunkSize - 1 && !foundExposed; ++y)
                for (int32_t x = 1; x < ChunkSize - 1 && !foundExposed; ++x)
                {
                    const glm::ivec3 v = chunk * ChunkSize + glm::ivec3(x, y, z);
                    if (data.Get(x, y, z) != ore || cw.GetVoxel(v) == ore || glm::distance(glm::dvec3(v), glm::dvec3(buried)) < 20.0)
                        continue;
                    bool air = false;
                    for (int d = 0; d < 6 && !air; ++d)
                    {
                        static constexpr int n[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
                        air = sw.GetVoxel(v + glm::ivec3(n[d][0], n[d][1], n[d][2])) == Air;
                    }
                    if (air)
                    {
                        exposed = v;
                        foundExposed = true;
                    }
                }
    });
    const bool hiddenWhileFar = !foundExposed || cw.GetVoxel(exposed) != ore;
    if (foundExposed)
        serverHost.Positions[1] = { (glm::dvec3(exposed) + glm::dvec3(0.5, 10.5, 0.5)) * unitsPerVoxel }; // 1 m above it
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    settle();
    const bool revealedWhenNear = !foundExposed || cw.GetVoxel(exposed) == ore;

    // The server's cost of an edit with the secret bookkeeping (settle, exposure, reveals): 20 digs of its own.
    const auto editStart = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i)
        server.Apply(VoxelBrush::Sphere(glm::dvec3(buried) + glm::dvec3(i * 3 - 30, -2, 8), 4.0, BrushOperation::Subtract, Air, 1.0, i), "");
    const double editMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - editStart).count() / 20.0;
    settle();

    // 4. The end state, and a late joiner far away: it holds none of client 1's ores -- each client only what was revealed to it.
    const Diff end1 = diff(1);
    addClient(2);
    serverHost.Positions[2] = { glm::dvec3(120.0, 200.0, 120.0) * unitsPerVoxel };
    server.OnClientJoined(2);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    settle();
    const Diff end2 = diff(2);
    const VoxelWorld& cw2 = *clientHosts[2].EditableVoxelWorld()->World();
    const bool farJoinerBlind = foundBuried && cw2.GetVoxel(buried) != ore;
    // ... until it walks to client 1's dig: then it is shown there too.
    serverHost.Positions[2] = { (glm::dvec3(buried) + glm::dvec3(0.5, 6.5, 0.5)) * unitsPerVoxel };
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    settle();
    const bool nearJoinerSees = foundBuried && cw2.GetVoxel(buried) == ore;
    const Diff near2 = diff(2);
    const VoxelNetSync::Stats& stats = server.GetStats();
    const size_t shown1 = server.RevealedCount(1), shown2 = server.RevealedCount(2);
    CHECK(secretsAtStart > 0 && joined.ClientOre == 0 && joined.NotSecret == 0 && joined.Differ == secretsAtStart - revealedAtJoin &&
          hiddenBeforeDig && revealedByDig && hiddenWhileFar && revealedWhenNear && end1.NotSecret == 0 &&
          end1.Differ == stats.SecretVoxels - shown1 && end1.ClientOre == shown1 && end2.NotSecret == 0 && end2.ClientOre < end1.ClientOre &&
          farJoinerBlind && nearJoinerSees && near2.NotSecret == 0 && near2.Differ == stats.SecretVoxels - shown2 && near2.ClientOre == shown2 &&
          malformed == 0,
          "server {} secret ore voxels; client 1 joins: {} ores, {} voxels differ ({} revealed by then; {} not secret); a buried ore hidden {}, revealed "
          "by a dig beside it {}; a naturally exposed ore {} hidden while the player is far {}, revealed when near {}; end: client 1 shown {}, "
          "holds {} ores, differs in {} voxels ({} not secret); a late joiner far away holds {} ores (not client 1's dig: {}), walking there it "
          "is shown it {} (shown {}, holds {}, {} not secret); the server worked its secrets out in {:.0f} ms, an edit with them {:.2f} ms",
          secretsAtStart, joined.ClientOre, joined.Differ, revealedAtJoin, joined.NotSecret, hiddenBeforeDig, revealedByDig,
          foundExposed ? "found:" : "(none found)", hiddenWhileFar, revealedWhenNear, shown1, end1.ClientOre, end1.Differ, end1.NotSecret,
          end2.ClientOre, farJoinerBlind, nearJoinerSees, shown2, near2.ClientOre, near2.NotSecret, prepareMs, editMs);

    // 5. The game's rules: digs inside a protected box refused by the filter (the client's prediction put back), the others applied and
    //    reported with what they removed (an inventory's count).
    const glm::ivec3 protectedLo(buried.x - 40, -1000, buried.z - 40), protectedHi(buried.x - 25, 1000, buried.z - 25); // (whole columns)
    uint32_t filterCalls = 0, appliedCalls = 0, appliedClient = 0;
    uint64_t appliedRemoved = 0;
    server.SetEditFilter([&](uint32_t client, const VoxelBrush& brush, const std::string&) -> std::string
    {
        ++filterCalls;
        const glm::ivec3 c = glm::ivec3(glm::floor(glm::dvec3(brush.Center) / 256.0));
        if (client == 2 && glm::all(glm::greaterThanEqual(c, protectedLo)) && glm::all(glm::lessThanEqual(c, protectedHi)))
            return "this land is protected";
        return {};
    });
    server.SetEditApplied([&](uint32_t client, const VoxelBrush&, const std::string&, const BrushResult& result)
    {
        ++appliedCalls;
        appliedClient = client;
        for (const auto& [material, count] : result.Removed)
            appliedRemoved += count;
    });
    auto surfaceAt = [](const VoxelWorld& voxels, int x, int z)
    {
        for (int y = 400; y > -400; --y)
            if (voxels.GetVoxel({ x, y, z }) != Air)
                return y;
        return 0;
    };
    const glm::ivec3 inside = (protectedLo + protectedHi) / 2;
    const int insideY = surfaceAt(*serverHost.EditableVoxelWorld()->World(), inside.x, inside.z);
    const glm::ivec3 target(inside.x, insideY, inside.z);
    const MaterialId before = cw2.GetVoxel(target);
    clients[2]->Apply(VoxelBrush::Sphere(glm::dvec3(target) + glm::dvec3(0.5), 3.0, BrushOperation::Subtract), "");
    const bool predicted = cw2.GetVoxel(target) == Air;
    settle();
    const bool putBack = cw2.GetVoxel(target) == before && serverHost.EditableVoxelWorld()->World()->GetVoxel(target) == before;
    const bool reasonSaid = clients[2]->GetStats().LastRejection.find("protected") != std::string::npos;
    const glm::ivec3 outside(protectedHi.x + 20, 0, protectedHi.z + 20);
    const glm::ivec3 outsideTarget(outside.x, surfaceAt(*serverHost.EditableVoxelWorld()->World(), outside.x, outside.z), outside.z);
    clients[2]->Apply(VoxelBrush::Sphere(glm::dvec3(outsideTarget) + glm::dvec3(0.5), 3.0, BrushOperation::Subtract), "");
    settle();
    const bool dugOutside = serverHost.EditableVoxelWorld()->World()->GetVoxel(outsideTarget) == Air && cw2.GetVoxel(outsideTarget) == Air;
    CHECK(before != Air && predicted && putBack && reasonSaid && dugOutside && filterCalls == 2 && appliedCalls == 1 && appliedClient == 2 &&
              appliedRemoved > 0 && malformed == 0,
          "edit filter: a dig in the protected land predicted {}, refused and put back {} (reason '{}'), a dig outside applied {}; the filter "
          "asked {} times, applied reported {} time(s) for client {} with {} voxels removed",
          predicted, putBack, clients[2]->GetStats().LastRejection, dugOutside, filterCalls, appliedCalls, appliedClient, appliedRemoved);
}

// Streaming (VX6 part 1): a source flies 30 chunks away and back over an endless world. The columns within the view distance load, those
// beyond it go; freed GPU slots and words are reused after their quarantine, the chunk grid follows; every loaded chunk reads back through
// the packed (GPU) data at every checkpoint, no full repack happens, and an edit made before leaving is there on the way back.
static void TestVoxelStreaming()
{
    using namespace VoxelWorldTest;
    namespace Gpu = Nox::Voxel::Gpu;
    SECTION("voxel streaming (VX6)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.Streaming = true;
    desc.ViewDistance = 3;
    Nox::Voxel::VoxelSceneWorld original(desc);
    while (!original.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> world = original.CloneForEditing();

    auto packedVoxel = [](const Gpu::PackedWorld& gpu, const glm::ivec3& v) -> MaterialId
    {
        const glm::ivec3 g = ChunkOf(v) - gpu.GridMin;
        if (glm::any(glm::lessThan(g, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(g, gpu.GridSize)))
            return Air;
        const uint32_t slot = gpu.Grid[g.x + gpu.GridSize.x * (g.y + gpu.GridSize.y * static_cast<size_t>(g.z))];
        if (slot == Gpu::NoChunk)
            return Air;
        const glm::ivec3 l = LocalOf(v);
        const uint32_t entry = gpu.BrickTable[slot * Gpu::BrickTableStride + BrickInChunk(l.x / 8, l.y / 8, l.z / 8)];
        if (entry == Gpu::EntryEmpty)
            return Air;
        if ((entry & Gpu::EntryUniform) != 0u)
            return static_cast<MaterialId>(entry & 0xffffu);
        const uint32_t voxel = static_cast<uint32_t>(VoxelInBrick(l.x % 8, l.y % 8, l.z % 8));
        const uint32_t index = Gpu::BrickPaletteIndex(gpu.Pool.data() + (entry & Gpu::EntryPayload), voxel);
        return static_cast<MaterialId>(gpu.Palettes[gpu.Chunks[slot].PaletteOffset + index]);
    };
    uint64_t wrong = 0, checkedChunks = 0, badSurface = 0, missingSurface = 0;
    auto verify = [&]()
    {
        const Gpu::PackedWorld& gpu = world->Packed();
        // The surface list (VX6: each slot's range, holes after its bricks): no entry of a freed slot, none twice; every brick with an
        // exposed voxel (next to air or to an unloaded chunk) listed.
        std::set<uint32_t> listed;
        for (uint32_t entry : gpu.SurfaceList)
            if (entry != Gpu::SurfaceHole)
                badSurface += Gpu::SurfaceSlot(entry) >= gpu.Chunks.size() || (gpu.Chunks[Gpu::SurfaceSlot(entry)].Flags & Gpu::ChunkFree) != 0u ||
                              !listed.insert(entry).second;
        const VoxelWorld& voxels = *world->World();
        world->World()->ForEachChunk([&](const glm::ivec3& c, const VoxelChunk& chunk)
        {
            const uint32_t slot = [&]()
            {
                const glm::ivec3 g = c - gpu.GridMin;
                if (glm::any(glm::lessThan(g, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(g, gpu.GridSize)))
                    return Gpu::NoChunk;
                return gpu.Grid[g.x + gpu.GridSize.x * (g.y + gpu.GridSize.y * static_cast<size_t>(g.z))];
            }();
            for (uint32_t brick = 0; brick < Gpu::BricksPerChunk && slot != Gpu::NoChunk; ++brick)
            {
                const glm::ivec3 b(static_cast<int>(brick & 7u), static_cast<int>((brick >> 3u) & 7u), static_cast<int>(brick >> 6u));
                bool exposed = false;
                for (int32_t z = 0; z < 8 && !exposed; ++z)
                    for (int32_t y = 0; y < 8 && !exposed; ++y)
                        for (int32_t x = 0; x < 8 && !exposed; ++x)
                        {
                            const glm::ivec3 local = b * 8 + glm::ivec3(x, y, z);
                            if (chunk.Get(local.x, local.y, local.z) == Air)
                                continue;
                            static constexpr glm::ivec3 steps[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
                            for (const glm::ivec3& step : steps)
                            {
                                const glm::ivec3 n = c * ChunkSize + local + step;
                                if (!voxels.Find(ChunkOf(n)) || voxels.GetVoxel(n) == Air)
                                {
                                    exposed = true;
                                    break;
                                }
                            }
                        }
                missingSurface += exposed && !listed.contains(Gpu::SurfaceEntry(slot, brick));
            }
            ++checkedChunks;
            for (int32_t z = 0; z < ChunkSize; z += 3)
                for (int32_t y = 0; y < ChunkSize; ++y)
                    for (int32_t x = 0; x < ChunkSize; ++x)
                        wrong += packedVoxel(gpu, c * ChunkSize + glm::ivec3(x, y, z)) != chunk.Get(x, y, z);
        });
    };

    // A hole at the origin before leaving.
    int surface = 0;
    for (int y = 400; y > -400; --y)
        if (world->World()->GetVoxel({ 5, y, 5 }) != Air)
        {
            surface = y;
            break;
        }
    world->Apply(VoxelBrush::Sphere(glm::dvec3(5, surface, 5), 4.0, BrushOperation::Subtract));
    const bool dugBefore = world->World()->GetVoxel({ 5, surface, 5 }) == Air;

    const uint64_t generationBefore = world->Generation(), gridBefore = world->GridRevision();
    double totalMs = 0.0, worstMs = 0.0;
    size_t calls = 0, maxRetained = 0, maxSlots = 0;
    // The renderer's three copies of the small tables, each brought up to date in turn from the world's change log
    // (TableChangesSince -- what Renderer::uploadVoxelWorld writes): after each write the copy must equal the packed tables.
    struct TableCopyCpu
    {
        Nox::Voxel::VoxelSceneWorld::TableCopy State;
        std::vector<Gpu::ChunkRecord> Chunks;
        std::vector<uint32_t> BrickTable, SkyLight, Grid, SurfaceList;
    };
    std::array<TableCopyCpu, 3> copies;
    uint64_t copyWrites = 0, copyWrong = 0, copyWords = 0, wholeWords = 0;
    auto refreshCopy = [&](TableCopyCpu& copy)
    {
        using Table = Nox::Voxel::VoxelSceneWorld::Table;
        const Gpu::PackedWorld& gpu = world->Packed();
        copy.Chunks.resize(gpu.Chunks.size());
        copy.BrickTable.resize(gpu.BrickTable.size());
        copy.SkyLight.resize(gpu.SkyLight.size());
        copy.Grid.resize(gpu.Grid.size());
        copy.SurfaceList.resize(gpu.SurfaceList.size());
        for (const Nox::Voxel::VoxelSceneWorld::TableRange& range : world->TableChangesSince(copy.State))
        {
            switch (range.Which)
            {
            case Table::Chunks: std::copy_n(gpu.Chunks.begin() + range.First, range.Count, copy.Chunks.begin() + range.First); break;
            case Table::BrickTable: std::copy_n(gpu.BrickTable.begin() + range.First, range.Count, copy.BrickTable.begin() + range.First); break;
            case Table::SkyLight: std::copy_n(gpu.SkyLight.begin() + range.First, range.Count, copy.SkyLight.begin() + range.First); break;
            case Table::Grid: std::copy_n(gpu.Grid.begin() + range.First, range.Count, copy.Grid.begin() + range.First); break;
            case Table::SurfaceList: std::copy_n(gpu.SurfaceList.begin() + range.First, range.Count, copy.SurfaceList.begin() + range.First); break;
            }
            copyWords += range.Which == Table::Chunks ? range.Count * (sizeof(Gpu::ChunkRecord) / 4) : range.Count;
        }
        copy.State = world->TablesState();
        wholeWords += gpu.Chunks.size() * (sizeof(Gpu::ChunkRecord) / 4) + gpu.BrickTable.size() + gpu.SkyLight.size() + gpu.Grid.size() + gpu.SurfaceList.size();
        ++copyWrites;
        copyWrong += std::memcmp(copy.Chunks.data(), gpu.Chunks.data(), sizeof(Gpu::ChunkRecord) * gpu.Chunks.size()) != 0;
        copyWrong += copy.BrickTable != gpu.BrickTable || copy.SkyLight != gpu.SkyLight || copy.Grid != gpu.Grid || copy.SurfaceList != gpu.SurfaceList;
    };
    // Every chunk put in or taken out lies in a changed box of a revision after the last step's (what the renderer redraws there).
    uint64_t uncovered = 0, changedChunks = 0, boxesSeen = 0;
    std::set<uint64_t> chunksBefore;
    world->World()->ForEachChunk([&](const glm::ivec3& c, const VoxelChunk&) { chunksBefore.insert(Nox::Voxel::ChunkKey(c)); });
    auto checkBoxes = [&](uint64_t revisionBefore)
    {
        std::set<uint64_t> chunksNow;
        world->World()->ForEachChunk([&](const glm::ivec3& c, const VoxelChunk&) { chunksNow.insert(Nox::Voxel::ChunkKey(c)); });
        std::vector<glm::ivec3> diff;
        for (uint64_t key : chunksNow)
            if (!chunksBefore.contains(key))
                diff.push_back(Nox::Voxel::ChunkFromKey(key));
        for (uint64_t key : chunksBefore)
            if (!chunksNow.contains(key))
                diff.push_back(Nox::Voxel::ChunkFromKey(key));
        for (const glm::ivec3& chunk : diff)
        {
            ++changedChunks;
            const glm::ivec3 lo = chunk * ChunkSize, hi = lo + glm::ivec3(ChunkSize);
            bool covered = false;
            for (const auto& box : world->ChangedBoxes())
                covered = covered || (box.Revision > revisionBefore && glm::all(glm::lessThanEqual(box.Min, lo)) && glm::all(glm::greaterThanEqual(box.Max, hi)));
            uncovered += !covered;
        }
        for (const auto& box : world->ChangedBoxes())
            boxesSeen += box.Revision > revisionBefore;
        chunksBefore = std::move(chunksNow);
    };
    auto step = [&](const glm::dvec3& source)
    {
        world->BeginFrame();
        const uint64_t revisionBefore = world->EditRevision();
        const auto start = std::chrono::steady_clock::now();
        world->Stream({ source }, 2, 32);
        world->UpdateSkyLight();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        checkBoxes(revisionBefore);
        refreshCopy(copies[calls % 3]);
        totalMs += ms;
        worstMs = std::max(worstMs, ms);
        ++calls;
        maxRetained = std::max(maxRetained, world->GetStreamStats().Retained);
        maxSlots = std::max(maxSlots, world->Packed().Chunks.size());
        std::this_thread::sleep_for(std::chrono::milliseconds(2)); // (the workers generate meanwhile, as between frames)
    };
    for (int i = 0; i <= 120; ++i)
    {
        step(glm::dvec3(5.0 + i * 16.0, surface, 5.0));
        if (i % 30 == 0)
            verify();
    }
    const Nox::Voxel::VoxelSceneWorld::StreamStats away = world->GetStreamStats();
    for (int i = 120; i >= 0; --i)
    {
        step(glm::dvec3(5.0 + i * 16.0, surface, 5.0));
        if (i % 30 == 0)
            verify();
    }
    // Settle at the origin: everything in flight finished and put in.
    for (int i = 0; i < 400 && (world->GetStreamStats().InFlight > 0 || i < 20); ++i)
        step(glm::dvec3(5.0, surface, 5.0));
    verify();

    // The loaded columns: every one within the view distance, none beyond it and its slack.
    size_t missing = 0, extra = 0;
    std::set<std::pair<int, int>> columns;
    world->World()->ForEachChunk([&](const glm::ivec3& c, const VoxelChunk&) { columns.insert({ c.x, c.z }); });
    for (int dz = -3; dz <= 3; ++dz)
        for (int dx = -3; dx <= 3; ++dx)
            missing += dx * dx + dz * dz <= 9 && !columns.contains({ dx, dz });
    for (const auto& [x, z] : columns)
        extra += x * x + z * z > 25;
    const bool dugAfter = world->World()->GetVoxel({ 5, surface, 5 }) == Air;
    const Nox::Voxel::VoxelSceneWorld::StreamStats end = world->GetStreamStats();
    CHECK(dugBefore && dugAfter && wrong == 0 && badSurface == 0 && missingSurface == 0 && copyWrong == 0 && copyWords * 4 < wholeWords && uncovered == 0 && changedChunks > 0 && checkedChunks > 0 && missing == 0 && extra == 0 && world->Generation() == generationBefore &&
          world->GridRevision() > gridBefore && away.ColumnsUnloaded > 0 && maxRetained > 0,
          "view distance 3: 30 chunks out and back, {} calls ({:.2f} ms a call, worst {:.1f}); {} columns loaded and {} unloaded on the way, "
          "at most {} chunks kept encoded while away, at most {} GPU slots (capacity {}); every loaded chunk through the packed data at 10 "
          "checkpoints ({} chunks, {} voxels wrong; surface list: {} bad entries, {} exposed bricks missing); at the origin again: {} columns missing within the view distance, {} beyond it, the "
          "hole dug before leaving there {}; repacks {} (none expected), the grid built again {} times; time: putting columns in {:.0f} ms, taking "
          "them out {:.0f} ms, the sky light {:.0f} ms in total; the renderer's three table copies written {} times from the change log: {} "
          "differ from the packed tables, {:.1f}% of the words a whole upload would write; changed boxes: {} chunks put in or taken out, "
          "{} outside every box of their step ({} boxes)",
          calls, totalMs / std::max<size_t>(calls, 1), worstMs, end.ColumnsLoaded, end.ColumnsUnloaded, maxRetained, maxSlots,
          world->Packed().ChunkCapacity, checkedChunks, wrong, badSurface, missingSurface, missing, extra, dugAfter, world->Generation() - generationBefore,
          world->GridRevision() - gridBefore, end.LoadMs, end.UnloadMs, end.SkyMs, copyWrites, copyWrong, 100.0 * double(copyWords) / double(std::max<uint64_t>(wholeWords, 1)),
          changedChunks, uncovered, boxesSeen);
}

// Compute Rays at the brick levels (VX6 part 5): the world walk taking each chunk at its level (Gpu::TraceWorld with levels, the shader's
// voxel_trace_world outside the fade bands) finds what the Brick Boxes draw at those levels -- every surface brick of each chunk's level
// tested, the nearest hit.
static void TestVoxelRaysLod()
{
    using namespace VoxelWorldTest;
    namespace Gpu = Nox::Voxel::Gpu;
    SECTION("voxel compute rays at the brick levels (VX6)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 3;
    Nox::Voxel::VoxelSceneWorld scene(desc);
    while (!scene.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const Gpu::PackedWorld& gpu = scene.Packed();
    const VoxelWorld& world = *scene.World();
    const glm::ivec3 originVoxel(0);
    Gpu::TraceLevels levels;
    levels.Lod1Distance = 64.0f; // (one chunk: all three levels within the region)
    levels.Lod2Distance = 128.0f;
    std::mt19937 rng(77);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    int rays = 0, hits = 0, same = 0, ties = 0, wrong = 0;
    std::array<int, 3> hitLevels{};
    for (int i = 0; i < 1500; ++i)
    {
        // Cameras in the air above the terrain, looking about.
        glm::vec3 origin(unit(rng) * 60.0f, 0.0f, unit(rng) * 60.0f);
        int top = 600;
        while (top > -600 && world.GetVoxel(glm::ivec3(glm::floor(origin)) + glm::ivec3(0, top, 0)) == Air)
            --top;
        origin.y = float(top) + 20.0f + (unit(rng) + 1.0f) * 30.0f;
        glm::vec3 direction(unit(rng), unit(rng) * 0.8f - 0.4f, unit(rng));
        if (glm::length(direction) < 0.05f)
            continue;
        direction = glm::normalize(direction);
        levels.Eye = origin;
        const float maxT = 600.0f;
        ++rays;
        const Gpu::Hit traced = Gpu::TraceWorld(gpu, originVoxel, origin, direction, maxT, &levels);
        Gpu::Hit nearest;
        uint32_t nearestLevel = 0;
        for (uint32_t entry : gpu.SurfaceList)
        {
            if (entry == Gpu::SurfaceHole)
                continue;
            const uint32_t slot = Gpu::SurfaceSlot(entry), brick = Gpu::SurfaceBrick(entry);
            const uint32_t level = Gpu::ChunkLod(gpu.Chunks[slot].Chunk, originVoxel, origin, levels.Lod1Distance, levels.Lod2Distance);
            if (Gpu::BrickLod(brick) != level)
                continue; // (the Brick Boxes draw only the chunk's level)
            const Gpu::Hit h = Gpu::TraceBrick(gpu, slot, brick, originVoxel, origin, direction, maxT);
            if (h.Found && (!nearest.Found || h.T < nearest.T))
            {
                nearest = h;
                nearestLevel = level;
            }
        }
        hits += nearest.Found;
        if (nearest.Found)
            ++hitLevels[nearestLevel];
        if (traced.Found == nearest.Found && (!traced.Found || (traced.Voxel == nearest.Voxel && traced.Face == nearest.Face)))
            ++same;
        else if (traced.Found && nearest.Found && std::abs(traced.T - nearest.T) < 1e-3f * std::max(1.0f, traced.T))
            ++ties; // (a ray along an edge: both cells touch it at the same t)
        else
            ++wrong;
    }
    CHECK(wrong == 0 && hits > rays / 4 && same > rays * 98 / 100 && hitLevels[1] > 0 && hitLevels[2] > 0,
          "{} rays ({} hit: {} at full detail, {} at 2^3 cells, {} at 4^3 cells): the world walk at the chunks' levels finds the Brick Boxes' hit "
          "{} times, {} edge ties, {} wrong", rays, hits, hitLevels[0], hitLevels[1], hitLevels[2], same, ties, wrong);
}

// The voxel world in the ray tracing scene (VX11): each chunk's surface bricks of its level as boxes (Gpu::AppendRayBoxes), and the walk the
// shaders do in a box a ray enters (Gpu::TraceRayBox, VoxelRays.slang) -- the nearest box hit against the world walk, for rays from the
// air, rays leaving a voxel's face (shadow and bounce rays: never hitting the face they leave), and rays from inside the ground (`sides`:
// the first face they come out of, from behind).
static void TestVoxelRayBoxes()
{
    using namespace VoxelWorldTest;
    namespace Gpu = Nox::Voxel::Gpu;
    SECTION("voxel boxes for ray tracing (VX11)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 3;
    Nox::Voxel::VoxelSceneWorld scene(desc);
    while (!scene.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const Gpu::PackedWorld& gpu = scene.Packed();
    const VoxelWorld& world = *scene.World();
    const glm::vec3 eye(0.0f, 20.0f, 0.0f);

    struct ChunkBoxes
    {
        glm::ivec3 Chunk{ 0 };
        std::vector<Gpu::RayBox> Boxes;
        std::vector<uint32_t> Entries;
    };
    // `lod1` > 0: each chunk at its level for the eye.
    const auto build = [&](float lod1)
    {
        std::vector<ChunkBoxes> chunks;
        for (uint32_t slot = 0; slot < gpu.Chunks.size(); ++slot)
        {
            ChunkBoxes chunk;
            chunk.Chunk = gpu.Chunks[slot].Chunk;
            const uint32_t level = lod1 > 0.0f ? Gpu::ChunkLod(chunk.Chunk, glm::ivec3(0), eye, lod1, 2.0f * lod1) : 0u;
            if (Gpu::AppendRayBoxes(gpu, slot, level, scene.SurfaceBricks(slot), chunk.Boxes, chunk.Entries) > 0)
                chunks.push_back(std::move(chunk));
        }
        return chunks;
    };
    struct Nearest
    {
        Gpu::RayBoxHit Hit;
        glm::ivec3 Voxel{ 0 };
        uint32_t Lod = 0;
    };
    const auto trace = [&](const std::vector<ChunkBoxes>& chunks, const glm::vec3& origin, const glm::vec3& direction, float maxT, bool sides)
    {
        Nearest nearest;
        float end = maxT;
        for (const ChunkBoxes& chunk : chunks)
        {
            const glm::vec3 local = origin - glm::vec3(chunk.Chunk * 64);
            for (size_t b = 0; b < chunk.Boxes.size(); ++b)
            {
                if (!Gpu::RayMeetsBox(chunk.Boxes[b], local, direction, 0.0f, end))
                    continue;
                const Gpu::RayBoxHit hit = Gpu::TraceRayBox(gpu, chunk.Entries[b], local, direction, 0.0f, end, sides);
                if (!hit.Found)
                    continue;
                nearest = { hit, chunk.Chunk * 64 + hit.Voxel, Gpu::BrickLod(Gpu::SurfaceBrick(chunk.Entries[b])) };
                end = hit.T;
            }
        }
        return nearest;
    };

    // The boxes: tight around the solid cells, none outside the chunk.
    const std::vector<ChunkBoxes> full = build(0.0f), levels = build(64.0f);
    size_t boxes = 0, outside = 0, loose = 0;
    for (const ChunkBoxes& chunk : full)
        for (size_t b = 0; b < chunk.Boxes.size(); ++b)
        {
            ++boxes;
            const Gpu::RayBox& box = chunk.Boxes[b];
            outside += glm::any(glm::lessThan(box.Min, glm::vec3(-0.01f))) || glm::any(glm::greaterThan(box.Max, glm::vec3(64.01f)));
            const glm::ivec3 lo = glm::ivec3(glm::round(box.Min)), hi = glm::ivec3(glm::round(box.Max));
            for (int axis = 0; axis < 3; ++axis)
                for (const int plane : { lo[axis], hi[axis] - 1 })
                {
                    bool any = false;
                    glm::ivec3 v = lo;
                    const int u = (axis + 1) % 3, w = (axis + 2) % 3;
                    v[axis] = plane;
                    for (v[u] = lo[u]; v[u] < hi[u] && !any; ++v[u])
                        for (v[w] = lo[w]; v[w] < hi[w] && !any; ++v[w])
                            any = world.GetVoxel(chunk.Chunk * 64 + v) != Air;
                    loose += !any;
                }
        }
    CHECK(boxes > 0 && outside == 0 && loose == 0, "{} boxes in {} chunks at full detail: {} reach out of their chunk, {} sides without a solid voxel", boxes,
          full.size(), outside, loose);

    std::mt19937 rng(1177);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    const auto airOrigin = [&]()
    {
        glm::vec3 origin(unit(rng) * 60.0f, 0.0f, unit(rng) * 60.0f);
        int top = 600;
        while (top > -600 && world.GetVoxel(glm::ivec3(glm::floor(origin)) + glm::ivec3(0, top, 0)) == Air)
            --top;
        origin.y = float(top) + 3.0f + (unit(rng) + 1.0f) * 30.0f;
        return origin;
    };
    const auto someDirection = [&]()
    {
        glm::vec3 d;
        do
            d = { unit(rng), unit(rng), unit(rng) };
        while (glm::length(d) < 0.05f);
        return glm::normalize(d);
    };
    // (the directions as the instance's transform gives them: 1 / voxel size long)
    int rays = 0, hits = 0, ties = 0, wrong = 0, leaving = 0, leavingWrong = 0, itself = 0;
    for (const bool lod : { false, true })
    {
        const std::vector<ChunkBoxes>& chunks = lod ? levels : full;
        Gpu::TraceLevels traceLevels;
        traceLevels.Lod1Distance = 64.0f;
        traceLevels.Lod2Distance = 128.0f;
        traceLevels.Eye = eye;
        for (int i = 0; i < 400; ++i)
        {
            const glm::vec3 origin = airOrigin(), direction = someDirection();
            const Gpu::Hit expected = Gpu::TraceWorld(gpu, glm::ivec3(0), origin, direction, 600.0f, lod ? &traceLevels : nullptr);
            const Nearest found = trace(chunks, origin, direction, 600.0f, false);
            ++rays;
            hits += expected.Found;
            if (found.Hit.Found != expected.Found)
                ++wrong;
            else if (found.Hit.Found && std::abs(found.Hit.T - expected.T) > 1e-3f * std::max(1.0f, expected.T))
                ++wrong;
            else if (found.Hit.Found && (found.Voxel != expected.Voxel || found.Hit.Face != expected.Face))
                ++ties; // (along an edge: both voxels at the same distance)
            if (!found.Hit.Found || lod)
                continue;
            // From that face on: every direction away from it, from the point as a float gives it. A reference that starts a hair outside.
            const glm::vec3 point = origin + direction * found.Hit.T;
            glm::vec3 normal(0.0f);
            normal[found.Hit.Face >> 1] = (found.Hit.Face & 1) != 0 ? -1.0f : 1.0f;
            for (int k = 0; k < 4; ++k)
            {
                glm::vec3 away = someDirection();
                if (glm::dot(away, normal) < 0.05f)
                    away = glm::normalize(away - 2.0f * glm::dot(away, normal) * normal + normal * 0.1f);
                const Nearest next = trace(chunks, point, away, 300.0f, false);
                const Gpu::Hit reference = Gpu::TraceWorld(gpu, glm::ivec3(0), point + normal * 2e-3f, away, 300.0f);
                ++leaving;
                if (next.Hit.Found && next.Voxel == found.Voxel)
                    ++itself;
                else if (next.Hit.Found != reference.Found || (next.Hit.Found && std::abs(next.Hit.T - reference.T) > 0.1f + 0.05f * reference.T))
                    ++leavingWrong;
            }
        }
    }
    CHECK(wrong == 0 && hits > rays / 3 && ties < rays / 50, "{} rays from the air ({} hit), half of them at the brick levels: the nearest box hit is the world "
          "walk's, {} along an edge, {} wrong", rays, hits, ties, wrong);
    // (Within a thousandth of a voxel of an inner corner a ray may start in the wall beside it: the next voxel stops it.)
    CHECK(itself == 0 && leavingWrong <= leaving / 200, "{} rays leaving the faces they found: {} hit the voxel they left, {} something else than the world walk",
          leaving, itself, leavingWrong);

    // From inside the ground: the first air along the ray (a plain walk in small steps finds which voxel is left).
    int inside = 0, back = 0, backWrong = 0;
    for (int i = 0; i < 400; ++i)
    {
        glm::vec3 origin = airOrigin();
        glm::ivec3 v = glm::ivec3(glm::floor(origin));
        while (v.y > -200 && world.GetVoxel(v) == Air)
            --v.y;
        v.y -= int((unit(rng) + 1.0f) * 6.0f);
        if (world.GetVoxel(v) == Air)
            continue;
        origin = glm::vec3(v) + glm::vec3(0.5f) + 0.3f * glm::vec3(unit(rng), unit(rng), unit(rng));
        const glm::vec3 direction = someDirection();
        float out = -1.0f;
        for (float t = 0.0f; t < 60.0f && out < 0.0f; t += 0.01f)
            if (world.GetVoxel(glm::ivec3(glm::floor(origin + direction * t))) == Air)
                out = t;
        if (out < 0.0f)
            continue;
        ++inside;
        const Nearest found = trace(full, origin, direction, 100.0f, true);
        back += found.Hit.Found && found.Hit.Back;
        if (!found.Hit.Found || !found.Hit.Back || std::abs(found.Hit.T - out) > 0.05f)
            ++backWrong;
    }
    CHECK(inside > 100 && backWrong <= inside / 50, "{} rays from inside the ground: {} come out through the back of a face, {} not where the voxels end", inside,
          back, backWrong);
}

// Brick mips (VX6 part 2): every coarse cell of levels 1 and 2 against the voxels it covers -- solid when any of them is, the most common
// material of the solid ones (ties: the lower palette index); the coarse surface bricks (one per listed child); the coarse ray walk (the
// shaders' walk with a cell size) against a fine sampling of the cells along the ray.
static void TestVoxelBrickMips()
{
    using namespace VoxelWorldTest;
    namespace Gpu = Nox::Voxel::Gpu;
    SECTION("voxel brick mips (VX6)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 2;
    Nox::Voxel::VoxelSceneWorld scene(desc);
    while (!scene.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const Gpu::PackedWorld& gpu = scene.Packed();
    const VoxelWorld& world = *scene.World();

    // A coarse cell's material id as the GPU reads it (0: air).
    auto coarseCell = [&](uint32_t slot, uint32_t lod, const glm::ivec3& cell) -> uint32_t
    {
        const uint32_t entry = gpu.BrickTable[slot * Gpu::BrickTableStride + Gpu::LodBrickIndex(lod, cell / 8)];
        if (entry == Gpu::EntryEmpty)
            return 0;
        if ((entry & Gpu::EntryUniform) != 0u)
            return entry & 0xffffu;
        const glm::ivec3 l = cell % 8;
        const uint32_t base = entry & Gpu::EntryPayload;
        const uint32_t bit = static_cast<uint32_t>(l.y * 8 + l.x);
        if (((gpu.Pool[base + static_cast<uint32_t>(l.z) * 2u + (bit >> 5)] >> (bit & 31u)) & 1u) == 0u)
            return 0;
        const uint32_t voxel = static_cast<uint32_t>(VoxelInBrick(l.x, l.y, l.z));
        const uint32_t index = Gpu::BrickPaletteIndex(gpu.Pool.data() + base, voxel);
        return gpu.Palettes[gpu.Chunks[slot].PaletteOffset + index];
    };
    uint64_t cells = 0, wrongSolid = 0, wrongMaterial = 0, solidCells = 0;
    std::array<uint64_t, 3> surface{};
    uint64_t surfaceWrong = 0;
    for (uint32_t slot = 0; slot < gpu.Chunks.size(); ++slot)
    {
        const VoxelChunk* chunk = world.Find(gpu.Chunks[slot].Chunk);
        const std::vector<MaterialId>& palette = chunk->Palette();
        auto paletteIndex = [&](MaterialId m) { return static_cast<size_t>(std::find(palette.begin() + 1, palette.end(), m) - palette.begin()); };
        for (uint32_t lod = 1; lod < Gpu::LodLevels; ++lod)
        {
            const int size = 1 << lod, n = ChunkSize / size;
            for (int z = 0; z < n; ++z)
                for (int y = 0; y < n; ++y)
                    for (int x = 0; x < n; ++x)
                    {
                        std::map<size_t, uint32_t> counts; // palette index -> voxels
                        for (int k = 0; k < size * size * size; ++k)
                        {
                            const MaterialId m = chunk->Get(x * size + k % size, y * size + (k / size) % size, z * size + k / (size * size));
                            if (m != Air)
                                ++counts[paletteIndex(m)];
                        }
                        size_t best = 0;
                        uint32_t bestCount = 0;
                        for (const auto& [index, count] : counts)
                            if (count > bestCount)
                            {
                                best = index;
                                bestCount = count;
                            }
                        const uint32_t expected = counts.empty() ? 0u : palette[best];
                        const uint32_t got = coarseCell(slot, lod, glm::ivec3(x, y, z));
                        ++cells;
                        solidCells += expected != 0;
                        wrongSolid += (expected != 0) != (got != 0);
                        wrongMaterial += expected != 0 && got != 0 && expected != got;
                    }
        }
    }
    // The surface: per level how many; a coarse brick listed exactly when it is not empty and one of its 8 children is listed.
    std::set<uint32_t> listed;
    for (uint32_t entry : gpu.SurfaceList)
    {
        listed.insert(entry);
        ++surface[Gpu::BrickLod(Gpu::SurfaceBrick(entry))];
    }
    for (uint32_t slot = 0; slot < gpu.Chunks.size(); ++slot)
        for (uint32_t lod = 1; lod < Gpu::LodLevels; ++lod)
        {
            const int n = static_cast<int>(Gpu::LodBricksPerAxis[lod]);
            for (int i = 0; i < n * n * n; ++i)
            {
                const glm::ivec3 b(i % n, (i / n) % n, i / (n * n));
                const uint32_t index = Gpu::LodBrickIndex(lod, b);
                bool child = false;
                for (int c = 0; c < 8; ++c)
                    child = child || listed.contains(Gpu::SurfaceEntry(slot, Gpu::LodBrickIndex(lod - 1, b * 2 + glm::ivec3(c & 1, (c >> 1) & 1, c >> 2))));
                const bool expected = child && gpu.BrickTable[slot * Gpu::BrickTableStride + index] != Gpu::EntryEmpty;
                surfaceWrong += expected != listed.contains(Gpu::SurfaceEntry(slot, index));
            }
        }

    // The coarse walk: rays into coarse surface bricks; the hit cell solid and the first solid cell a fine sampling of the ray meets in
    // that brick (a sample within 0.02 voxels of a cell border may fall either side: those rays are counted as ties).
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    uint64_t rays = 0, hits = 0, same = 0, ties = 0, wrongWalk = 0;
    std::vector<uint32_t> coarseEntries;
    for (uint32_t entry : gpu.SurfaceList)
        if (Gpu::BrickLod(Gpu::SurfaceBrick(entry)) != 0)
            coarseEntries.push_back(entry);
    const glm::ivec3 originVoxel(0, 0, 0);
    for (int i = 0; i < 3000 && !coarseEntries.empty(); ++i)
    {
        const uint32_t entry = coarseEntries[static_cast<size_t>(i) % coarseEntries.size()];
        const uint32_t slot = Gpu::SurfaceSlot(entry), brick = Gpu::SurfaceBrick(entry), lod = Gpu::BrickLod(brick);
        const int extent = Gpu::BrickExtent(brick), size = 1 << lod;
        const glm::vec3 boxMin(gpu.Chunks[slot].Chunk * ChunkSize + Gpu::BrickOrigin(brick) - originVoxel);
        const glm::vec3 center = boxMin + glm::vec3(static_cast<float>(extent) * 0.5f);
        glm::vec3 direction(unit(rng), unit(rng), unit(rng));
        if (glm::length(direction) < 0.1f)
            continue;
        direction = glm::normalize(direction);
        const glm::vec3 origin = center - direction * static_cast<float>(extent) * 1.5f + glm::vec3(unit(rng), unit(rng), unit(rng)) * static_cast<float>(extent) * 0.3f;
        ++rays;
        const Gpu::Hit hit = Gpu::TraceBrick(gpu, slot, brick, originVoxel, origin, direction, 1.0e9f);
        // The reference: samples every 0.01 voxels through the box.
        float firstT = -1.0f;
        bool nearBorder = false;
        for (float t = 0.0f; t < static_cast<float>(extent) * 4.0f; t += 0.01f)
        {
            const glm::vec3 p = origin + direction * t - boxMin;
            if (glm::any(glm::lessThan(p, glm::vec3(0.0f))) || glm::any(glm::greaterThanEqual(p, glm::vec3(static_cast<float>(extent)))))
                continue;
            const glm::ivec3 cell = glm::ivec3(glm::floor(p / static_cast<float>(size)));
            const glm::ivec3 chunkCell = (Gpu::BrickOrigin(brick) / size) + cell;
            if (coarseCell(slot, lod, chunkCell) != 0)
            {
                firstT = t;
                const glm::vec3 f = p / static_cast<float>(size) - glm::floor(p / static_cast<float>(size));
                nearBorder = glm::any(glm::lessThan(f, glm::vec3(0.02f))) || glm::any(glm::greaterThan(f, glm::vec3(0.98f)));
                break;
            }
        }
        if (firstT < 0.0f)
        {
            wrongWalk += hit.Found;
            same += !hit.Found;
            continue;
        }
        ++hits;
        if (!hit.Found)
        {
            (nearBorder ? ties : wrongWalk) += 1;
            continue;
        }
        const glm::ivec3 local = hit.Voxel - gpu.Chunks[slot].Chunk * ChunkSize;
        const bool solid = coarseCell(slot, lod, local / size) != 0 && local % size == glm::ivec3(0);
        if (solid && std::abs(hit.T - firstT) <= 0.02f)
            ++same;
        else if (solid && nearBorder)
            ++ties;
        else
            ++wrongWalk;
    }
    // The camera's cross-fade (Gpu::ChunkLodFade / LodFadeKeep, the shaders' voxel_chunk_lod_fade / voxel_lod_fade_keep): for chunks out to
    // three LOD-2 distances and dither values across [0, 1), every pixel shows exactly one level; the single-level views (ChunkLod) switch
    // where the fade passes one half; the fade moves at most 64 / (half the LOD distance) between neighbouring chunks.
    uint64_t fadeChecks = 0, notOne = 0, mismatch = 0, jumps = 0, fading = 0;
    {
        const float lod1 = 640.0f, lod2 = 1280.0f; // (64 m and 128 m at 10 cm)
        float previous = -1.0f;
        uint32_t previousLevel = 0;
        for (int cx = 0; cx < 64; ++cx)
        {
            uint32_t level = 0;
            float fade = 0.0f;
            Gpu::ChunkLodFade(glm::ivec3(cx, 0, 0), glm::ivec3(0), glm::vec3(0.0f), lod1, lod2, level, fade);
            fading += fade > 0.0f;
            mismatch += Gpu::ChunkLod(glm::ivec3(cx, 0, 0), glm::ivec3(0), glm::vec3(0.0f), lod1, lod2) != level + (fade >= 0.5f ? 1u : 0u);
            const float position = static_cast<float>(level) + fade;
            jumps += previous >= 0.0f && (position - previous > 64.0f / (lod1 * 0.5f) + 1e-4f || level < previousLevel);
            previous = position;
            previousLevel = level;
            for (int n = 0; n < 100; ++n)
            {
                const float noise = static_cast<float>(n) / 100.0f;
                int shown = 0;
                for (uint32_t brickLevel = 0; brickLevel < Gpu::LodLevels; ++brickLevel)
                    shown += Gpu::LodFadeKeep(level, fade, brickLevel, noise) ? 1 : 0;
                notOne += shown != 1;
                ++fadeChecks;
            }
        }
    }
    // What the coarse bricks cost: their pool words (full ones) against the fine bricks'.
    uint64_t fineWords = 0, coarseWords = 0;
    for (uint32_t slot = 0; slot < gpu.Chunks.size(); ++slot)
        for (uint32_t brick = 0; brick < Gpu::BrickTableStride; ++brick)
            if ((gpu.BrickTable[slot * Gpu::BrickTableStride + brick] & Gpu::EntryFull) != 0u)
                (brick < Gpu::BricksPerChunk ? fineWords : coarseWords) += Gpu::BrickWords(gpu.Pool.data() + (gpu.BrickTable[slot * Gpu::BrickTableStride + brick] & Gpu::EntryPayload));
    CHECK(cells > 0 && wrongSolid == 0 && wrongMaterial == 0 && surfaceWrong == 0 && wrongWalk == 0 && surface[1] > 0 && surface[2] > 0 &&
              notOne == 0 && mismatch == 0 && jumps == 0 && fading > 0,
          "{} coarse cells of {} chunks ({} solid): {} solid where the voxels are not or the reverse, {} with another material than the most "
          "common one; surface brick boxes: {} full detail, {} at LOD 1, {} at LOD 2 ({} wrong); coarse walk: {} rays ({} hit), {} same, {} "
          "ties at a cell border, {} wrong; pool {:.1f} MB, of it the coarse bricks {:.1f} MB ({:.0f}% more than the full-detail bricks); "
          "cross-fade: {} pixel cases, {} not showing exactly one level, {} chunks whose single level is not the fade's half way, {} jumps, "
          "{} of 64 chunks fading",
          cells, gpu.Chunks.size(), solidCells, wrongSolid, wrongMaterial, surface[0], surface[1], surface[2], surfaceWrong, rays, hits, same, ties,
          wrongWalk, gpu.Pool.size() * 4.0 / (1024.0 * 1024.0), coarseWords * 4.0 / (1024.0 * 1024.0), 100.0 * double(coarseWords) / double(std::max<uint64_t>(fineWords, 1)),
          fadeChecks, notOne, mismatch, jumps, fading);
}

// Stop after a Play session in an endless world (VX6 part 1b): the Play copy streams and digs into the GPU pool and palettes it shares
// with the editor's world; at Stop only the ranges it wrote are written back from the editor's world -- after that the GPU words equal
// the editor's. Destroying a world with column jobs queued skips them.
static void TestVoxelStopWriteBack()
{
    using namespace VoxelWorldTest;
    namespace Gpu = Nox::Voxel::Gpu;
    SECTION("voxel Play copy written back at Stop (VX6)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.Streaming = true;
    desc.ViewDistance = 3;
    Nox::Voxel::VoxelSceneWorld original(desc);
    while (!original.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> editor = original.CloneForEditing();
    for (int i = 0; i < 60; ++i)
    {
        editor->BeginFrame();
        editor->Stream({ glm::dvec3(5.0 + i * 4.0, 0.0, 5.0) }, 4, 32);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    // The GPU as the renderer holds it: the editor's words (buffers of the world's capacity).
    const Gpu::PackedWorld& base = editor->Packed();
    std::vector<uint32_t> pool(base.PoolCapacity, 0u), palettes(base.PaletteCapacity, 0u);
    std::copy(base.Pool.begin(), base.Pool.end(), pool.begin());
    std::copy(base.Palettes.begin(), base.Palettes.end(), palettes.begin());

    // Play: the copy streams far away and digs; its writes go into the same buffers (the tail, then the logged ranges).
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> play = editor->CloneForEditing();
    uint64_t uploaded = play->WriteSequence();
    size_t poolEnd = play->Packed().Pool.size(), paletteEnd = play->Packed().Palettes.size();
    const uint64_t playGeneration = play->Generation();
    bool repacked = false;
    auto mirror = [&]()
    {
        const Gpu::PackedWorld& gpu = play->Packed();
        if (play->Generation() != playGeneration || gpu.Pool.size() > pool.size() || gpu.Palettes.size() > palettes.size())
        {
            repacked = true; // (new buffers: the renderer would upload everything at Stop -- not this test's case)
            return;
        }
        std::copy(gpu.Pool.begin() + static_cast<std::ptrdiff_t>(poolEnd), gpu.Pool.end(), pool.begin() + static_cast<std::ptrdiff_t>(poolEnd));
        std::copy(gpu.Palettes.begin() + static_cast<std::ptrdiff_t>(paletteEnd), gpu.Palettes.end(), palettes.begin() + static_cast<std::ptrdiff_t>(paletteEnd));
        for (const auto& write : play->PoolWrites())
            if (write.Sequence > uploaded)
                std::copy_n(gpu.Pool.begin() + write.Offset, write.Count, pool.begin() + write.Offset);
        for (const auto& write : play->PaletteWrites())
            if (write.Sequence > uploaded)
                std::copy_n(gpu.Palettes.begin() + write.Offset, write.Count, palettes.begin() + write.Offset);
        uploaded = play->WriteSequence();
        poolEnd = gpu.Pool.size();
        paletteEnd = gpu.Palettes.size();
    };
    int surface = 0;
    for (int y = 400; y > -400; --y)
        if (play->World()->GetVoxel({ 5, y, 5 }) != Air)
        {
            surface = y;
            break;
        }
    // (Far enough that the copy's write log -- 65536 entries -- no longer reaches back to Play's start: the write-back must not need it.)
    const uint64_t baseSequence = play->WriteSequence();
    // (Each step waits for its columns: every column on the way is generated and written, as at a walking pace.)
    for (int i = 0; i < 480; ++i)
    {
        const glm::dvec3 at(5.0 + i * 32.0, surface, 5.0);
        for (int frame = 0; frame < 2000; ++frame)
        {
            play->BeginFrame();
            play->Stream({ at }, 8, 32);
            mirror();
            if (frame > 0 && play->GetStreamStats().InFlight == 0)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (i % 80 == 0)
        {
            play->Apply(VoxelBrush::Sphere(at, 5.0, BrushOperation::Subtract));
            mirror();
        }
    }
    auto differing = [&]()
    {
        uint64_t wrong = 0;
        for (size_t i = 0; i < base.Pool.size(); ++i)
            wrong += pool[i] != base.Pool[i];
        for (size_t i = 0; i < base.Palettes.size(); ++i)
            wrong += palettes[i] != base.Palettes[i];
        return wrong;
    };
    const uint64_t before = differing();
    const bool logPruned = play->OldestWriteSequence() > baseSequence + 1;

    // Stop: the copy's writes back from the editor's words.
    std::vector<Nox::Voxel::VoxelSceneWorld::GpuWrite> poolBack, paletteBack;
    const bool known = editor->GpuWritesOfCopy(*play, poolBack, paletteBack);
    uint64_t words = 0;
    for (const auto& write : poolBack)
    {
        std::copy_n(base.Pool.begin() + write.Offset, write.Count, pool.begin() + write.Offset);
        words += write.Count;
    }
    for (const auto& write : paletteBack)
    {
        std::copy_n(base.Palettes.begin() + write.Offset, write.Count, palettes.begin() + write.Offset);
        words += write.Count;
    }
    const uint64_t after = differing();
    // Not knowable: a world it is not a copy of; the editor's world changed since.
    std::vector<Nox::Voxel::VoxelSceneWorld::GpuWrite> unused, unused2;
    const bool notOriginal = !original.GpuWritesOfCopy(*play, unused, unused2);

    // Destroyed with columns queued (far from anything loaded): the queued ones are skipped.
    play->Stream({ glm::dvec3(1.0e5, surface, 0.0) }, 4, 32);
    const size_t queued = play->GetStreamStats().InFlight;
    const uint64_t playWrites = play->WriteSequence() - baseSequence;
    const auto start = std::chrono::steady_clock::now();
    play.reset();
    const double destroyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    editor->Stream({ glm::dvec3(1.0e5, 0.0, 0.0) }, 4, 32);
    CHECK(!repacked && known && before > 0 && after == 0 && notOriginal && logPruned,
          "a Play copy streamed 15360 voxels away and dug 6 times ({} writes; its write log no longer reaches back to Play's start: {}): {} GPU "
          "words differed from the editor's world; written back: {} ranges ({:.1f} MB of {:.1f} MB), then {} differ; a world it is not a copy "
          "of refuses true ({}); the copy destroyed with {} columns queued in {:.0f} ms; repacked during Play {}",
          playWrites, logPruned, before, poolBack.size() + paletteBack.size(), words * 4.0 / (1024.0 * 1024.0), (base.Pool.size() + base.Palettes.size()) * 4.0 / (1024.0 * 1024.0),
          after, notOriginal, queued, destroyMs, repacked);
}

// An endless world's collision near the players (VX6 part 1b): built on a worker from a snapshot of the near chunks and a ring around
// them, its chunks equal a full build's; edits made after the snapshot, applied to it, give a full build's too.
static void TestVoxelNearCollision()
{
    using namespace VoxelWorldTest;
    SECTION("voxel collision near the players (VX6)");

    Nox::Voxel::VoxelSceneWorldDesc desc;
    desc.RegionRadius = 3;
    auto world = std::make_shared<Nox::Voxel::VoxelSceneWorld>(desc);
    while (!world->IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::shared_ptr<Nox::Voxel::VoxelSceneWorld> edited = world->CloneForEditing();
    const float size = 10.0f;
    const VoxelWorld& voxels = *edited->World();
    auto chunksIn = [&](int radius)
    {
        std::vector<glm::ivec3> chunks;
        for (int z = -radius; z <= radius; ++z)
            for (int x = -radius; x <= radius; ++x)
                if (x * x + z * z <= radius * radius)
                    for (int y = voxels.MinChunkY(); y <= voxels.MaxChunkY(); ++y)
                        if (voxels.Find({ x, y, z }))
                            chunks.emplace_back(x, y, z);
        return chunks;
    };
    const std::vector<glm::ivec3> nearChunks = chunksIn(1);
    auto snapshot = std::make_unique<VoxelWorld>(voxels.Settings());
    for (const glm::ivec3& chunk : chunksIn(2))
        snapshot->Insert(chunk, std::make_unique<VoxelChunk>(*voxels.Find(chunk)));
    const auto start = std::chrono::steady_clock::now();
    Nox::Voxel::VoxelCollision nearBuild(edited, std::move(snapshot), nearChunks, 4u, size);
    // An edit after the snapshot, while it builds.
    int surface = 0;
    for (int y = 400; y > -400; --y)
        if (voxels.GetVoxel({ 30, y, 30 }) != Air)
        {
            surface = y;
            break;
        }
    const VoxelBrush dig = VoxelBrush::Sphere(glm::dvec3(30, surface, 30), 9.0, BrushOperation::Subtract, Air, 1.0, 3);
    const Nox::Voxel::VoxelSceneWorld::EditResult result = edited->Apply(dig);
    while (!nearBuild.IsReady())
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const double buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    nearBuild.Update(voxels, dig.MinVoxel(), dig.MaxVoxel(), result.Brush.ChangedChunks, result.Brush.LoadedChunks);

    // A full build of the edited world: the near chunks the same, bit for bit; nothing beyond them.
    const std::vector<Nox::Voxel::VoxelCollision::Chunk> full = Nox::Voxel::VoxelCollision::Build(voxels, size);
    std::map<uint64_t, const Nox::Voxel::VoxelCollision::Chunk*> fullOf;
    for (const auto& chunk : full)
        fullOf[ChunkKey(chunk.Coord)] = &chunk;
    std::set<uint64_t> nearKeys;
    for (const glm::ivec3& chunk : nearChunks)
        nearKeys.insert(ChunkKey(chunk));
    size_t differ = 0, compared = 0, outside = 0, missing = 0;
    std::set<uint64_t> built;
    for (const auto& chunk : nearBuild.Chunks())
    {
        built.insert(ChunkKey(chunk.Coord));
        if (!nearKeys.contains(ChunkKey(chunk.Coord)))
        {
            ++outside; // (an edit's rebuild may add ring chunks: the scene keeps the near ones only)
            continue;
        }
        ++compared;
        const auto found = fullOf.find(ChunkKey(chunk.Coord));
        differ += found == fullOf.end() || found->second->Positions != chunk.Positions || found->second->Indices != chunk.Indices ||
                  found->second->Materials != chunk.Materials;
    }
    for (uint64_t key : nearKeys)
        missing += fullOf.contains(key) && !built.contains(key);
    CHECK(compared > 0 && differ == 0 && missing == 0,
          "{} near chunks (and a ring) built from a snapshot in {:.0f} ms while a dig changed the world, the dig applied after: {} compared "
          "with a full build, {} differ, {} missing ({} ring chunks rebuilt by the edit, left out by the scene)",
          nearChunks.size(), buildMs, compared, differ, missing, outside);
}
