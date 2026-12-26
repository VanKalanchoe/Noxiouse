#include "VoxelGpuData.h"

#include "VoxelMaterialTable.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace Nox::Voxel::Gpu
{
    namespace
    {
        bool HasClear(const VoxelWorld& world, const VoxelChunk& chunk)
        {
            return world.Clear() && std::any_of(chunk.Palette().begin(), chunk.Palette().end(), [&world](MaterialId id) { return world.IsClear(id); });
        }

        // The chunk without its glass: what the bricks hold (glass is drawn as meshes: VoxelChunkMeshes).
        std::unique_ptr<VoxelChunk> WithoutClear(const VoxelWorld& world, const VoxelChunk& chunk)
        {
            std::vector<MaterialId> voxels(static_cast<size_t>(ChunkSize) * ChunkSize * ChunkSize);
            chunk.Read(voxels);
            for (MaterialId& voxel : voxels)
                if (world.IsClear(voxel))
                    voxel = Air;
            auto opaque = std::make_unique<VoxelChunk>();
            opaque->Assign(voxels);
            return opaque;
        }

        bool IsSolidBrick(const VoxelWorld& world, const VoxelChunk& chunk, int32_t brick)
        {
            const BrickKind kind = chunk.GetBrickKind(brick);
            if (kind == BrickKind::Uniform)
                return !world.IsClear(chunk.GetBrickMaterial(brick));
            if (kind == BrickKind::Empty)
                return false;
            for (uint64_t word : chunk.BrickOccupancy(brick))
                if (word != ~0ull)
                    return false;
            if (HasClear(world, chunk)) // (a full brick with a pane in it is seen through)
            {
                const std::span<const uint8_t> indices = chunk.BrickIndices(brick);
                const bool twoByte = chunk.IndexBytes() == 2;
                for (size_t v = 0; v < static_cast<size_t>(BrickVoxels); ++v)
                    if (world.IsClear(chunk.Palette()[twoByte ? indices[v * 2] | (indices[v * 2 + 1] << 8) : indices[v]]))
                        return false;
            }
            return true;
        }

        // The brick at chunk-local brick coordinates that may lie in a neighbouring chunk: solid through and through?
        bool IsSolidNeighbour(const VoxelWorld& world, const glm::ivec3& chunkPos, const VoxelChunk& chunk, glm::ivec3 brick)
        {
            glm::ivec3 offset(0);
            for (int axis = 0; axis < 3; ++axis)
            {
                if (brick[axis] < 0)
                {
                    offset[axis] = -1;
                    brick[axis] += BricksPerAxis;
                }
                else if (brick[axis] >= BricksPerAxis)
                {
                    offset[axis] = 1;
                    brick[axis] -= BricksPerAxis;
                }
            }
            const VoxelChunk* owner = offset == glm::ivec3(0) ? &chunk : world.Find(chunkPos + offset);
            return owner && IsSolidBrick(world, *owner, BrickInChunk(brick.x, brick.y, brick.z));
        }

        // --- The ray walk, written as Voxel.slang writes it (VoxelWalk there) ---

        constexpr float Infinity = std::numeric_limits<float>::infinity();

        glm::vec3 InverseDirection(const glm::vec3& d)
        {
            glm::vec3 inv;
            for (int a = 0; a < 3; ++a)
                inv[a] = 1.0f / (d[a] != 0.0f ? d[a] : 1e-30f); // (a zero component: an enormous step, never chosen)
            return inv;
        }

        // Where the ray enters and leaves the box [boxMin, boxMax]; axis: the slab it enters through last (-1 when it does not hit).
        struct BoxSpan
        {
            float Enter = 0.0f;
            float Exit = -1.0f;
            int32_t Axis = -1;
        };

        BoxSpan IntersectBox(const glm::vec3& o, const glm::vec3& invD, const glm::vec3& boxMin, const glm::vec3& boxMax)
        {
            const glm::vec3 t0 = (boxMin - o) * invD;
            const glm::vec3 t1 = (boxMax - o) * invD;
            const glm::vec3 tn = glm::min(t0, t1);
            const glm::vec3 tf = glm::max(t0, t1);
            BoxSpan span;
            span.Axis = tn.x >= tn.y ? (tn.x >= tn.z ? 0 : 2) : (tn.y >= tn.z ? 1 : 2);
            span.Enter = tn[span.Axis];
            span.Exit = std::min(tf.x, std::min(tf.y, tf.z));
            return span;
        }

        // The face a ray moving along `axis` enters a cell through (its outward normal points against the motion).
        int32_t EnteredFace(int32_t axis, float direction) { return axis * 2 + (direction > 0.0f ? 1 : 0); }

        // Cells of `size` voxels; cell k covers [base + k size, base + (k + 1) size) on each axis, k in [kMin, kMax].
        struct Walk
        {
            glm::ivec3 Cell{ 0 };
            glm::ivec3 Step{ 0 };
            glm::vec3 TMax{ 0.0f };
            glm::vec3 TDelta{ 0.0f };
            float T = 0.0f;     // where the ray entered the current cell
            int32_t Face = -1;  // the face it entered through (-1: the ray started in it)
        };

        Walk BeginWalk(const glm::vec3& o, const glm::vec3& d, const glm::vec3& invD, float t, int32_t enteredAxis, const glm::ivec3& base,
                       float size, const glm::ivec3& kMin, const glm::ivec3& kMax)
        {
            Walk walk;
            walk.T = t;
            walk.Face = enteredAxis >= 0 ? EnteredFace(enteredAxis, d[enteredAxis]) : -1;
            const glm::vec3 p = o + d * t;
            for (int a = 0; a < 3; ++a)
            {
                int32_t k = static_cast<int32_t>(std::floor((p[a] - static_cast<float>(base[a])) / size));
                if (a == enteredAxis)
                    k = d[a] > 0.0f ? kMin[a] : kMax[a];
                walk.Cell[a] = std::clamp(k, kMin[a], kMax[a]);
                walk.Step[a] = d[a] > 0.0f ? 1 : (d[a] < 0.0f ? -1 : 0);
                const float cellMin = static_cast<float>(base[a]) + static_cast<float>(walk.Cell[a]) * size;
                walk.TMax[a] = d[a] > 0.0f ? (cellMin + size - o[a]) * invD[a] : (d[a] < 0.0f ? (cellMin - o[a]) * invD[a] : Infinity);
                walk.TDelta[a] = d[a] != 0.0f ? size * std::abs(invD[a]) : Infinity;
            }
            return walk;
        }

        // Into the next cell (ties: x, then y, then z); false once it leaves [kMin, kMax].
        bool StepWalk(Walk& walk, const glm::vec3& d, const glm::ivec3& kMin, const glm::ivec3& kMax)
        {
            const int32_t axis = walk.TMax.x <= walk.TMax.y ? (walk.TMax.x <= walk.TMax.z ? 0 : 2) : (walk.TMax.y <= walk.TMax.z ? 1 : 2);
            walk.T = walk.TMax[axis];
            walk.Cell[axis] += walk.Step[axis];
            walk.TMax[axis] += walk.TDelta[axis];
            walk.Face = EnteredFace(axis, d[axis]);
            return walk.Cell[axis] >= kMin[axis] && walk.Cell[axis] <= kMax[axis];
        }

        float ExitT(const Walk& walk) { return std::min(walk.TMax.x, std::min(walk.TMax.y, walk.TMax.z)); }

        bool VoxelSolid(const PackedWorld& world, uint32_t poolOffset, const glm::ivec3& local)
        {
            const uint32_t bit = static_cast<uint32_t>(local.y * 8 + local.x);
            const uint32_t word = world.Pool[poolOffset + static_cast<uint32_t>(local.z) * 2u + (bit >> 5)];
            return ((word >> (bit & 31u)) & 1u) != 0u;
        }

        // The voxels of one brick from t on (the brick's entry, the ray's origin inside it, or where the brick walk entered it).
        Hit WalkBrick(const PackedWorld& world, uint32_t entry, const glm::ivec3& brickBase, const glm::ivec3& originVoxel,
                      const glm::vec3& o, const glm::vec3& d, const glm::vec3& invD, float t, int32_t enteredAxis, float tEnd, int32_t cellSize = 1)
        {
            Hit hit;
            const glm::ivec3 kMin(0), kMax(BrickSize - 1);
            Walk walk = BeginWalk(o, d, invD, t, enteredAxis, brickBase, static_cast<float>(cellSize), kMin, kMax);
            if ((entry & EntryUniform) != 0u)
            {
                hit = { true, brickBase + walk.Cell * cellSize + originVoxel, walk.Face, walk.T };
                return hit;
            }
            const uint32_t poolOffset = entry & EntryPayload;
            for (int32_t steps = 0; steps < 3 * BrickSize && walk.T <= tEnd; ++steps)
            {
                if (VoxelSolid(world, poolOffset, walk.Cell))
                    return { true, brickBase + walk.Cell * cellSize + originVoxel, walk.Face, walk.T };
                if (!StepWalk(walk, d, kMin, kMax))
                    break;
            }
            return hit;
        }
    }

    namespace
    {
        // The most common non-zero value of `values` (ties: the lowest); 0 when all are 0.
        template<size_t N>
        uint16_t MostCommon(const std::array<uint16_t, N>& values)
        {
            std::array<uint16_t, N> sorted = values;
            std::sort(sorted.begin(), sorted.end());
            uint16_t best = 0;
            size_t bestCount = 0;
            for (size_t i = 0; i < N;)
            {
                size_t j = i;
                while (j < N && sorted[j] == sorted[i])
                    ++j;
                if (sorted[i] != 0 && j - i > bestCount)
                {
                    best = sorted[i];
                    bestCount = j - i;
                }
                i = j;
            }
            return best;
        }
    }

    namespace
    {
        // By the header's width: bits per solid voxel, and the words of the brick's palette.
        constexpr std::array<uint32_t, 6> WidthBits{ 0, 1, 2, 4, 8, 16 };
        constexpr std::array<uint32_t, 6> WidthPaletteWords{ 1, 1, 2, 8, 0, 0 };
        constexpr uint32_t PackedWords(uint32_t width, uint32_t solid)
        {
            const uint32_t words = MaskWords + 1u + WidthPaletteWords[width] + (solid * WidthBits[width] + 31u) / 32u;
            return (words + BrickWordStep - 1u) / BrickWordStep * BrickWordStep;
        }
    }

    void AppendBrick(std::vector<uint32_t>& words, const std::array<uint16_t, 512>& voxels)
    {
        std::array<uint32_t, MaskWords> mask{};
        std::array<uint16_t, 16> kinds{};
        uint32_t kindCount = 0, solid = 0, header = 0; // (kindCount 17: more than the brick's palette holds)
        uint16_t highest = 0, last = 0;
        for (uint32_t v = 0; v < 512u; ++v)
        {
            if ((v & 127u) == 0u && v != 0u)
                header |= solid << (9u * ((v >> 7u) - 1u));
            const uint16_t value = voxels[v];
            if (value == 0)
                continue;
            mask[v >> 5u] |= 1u << (v & 31u);
            ++solid;
            if (value == last)
                continue;
            last = value;
            highest = std::max(highest, value);
            if (kindCount <= 16u && std::find(kinds.begin(), kinds.begin() + kindCount, value) == kinds.begin() + kindCount)
            {
                if (kindCount < 16u)
                    kinds[kindCount] = value;
                ++kindCount;
            }
        }
        // (In order, so the same voxels always make the same words.)
        std::sort(kinds.begin(), kinds.begin() + std::min(kindCount, 16u));
        const uint32_t width = kindCount <= 1u ? 0u : kindCount <= 2u ? 1u : kindCount <= 4u ? 2u : kindCount <= 16u ? 3u : highest < 256u ? 4u : 5u;
        const size_t base = words.size();
        words.resize(base + PackedWords(width, solid), 0u);
        uint32_t* brick = words.data() + base;
        std::copy(mask.begin(), mask.end(), brick);
        brick[MaskWords] = header | width << BrickWidthShift;
        const uint32_t bits = WidthBits[width];
        if (width <= 3u)
            for (uint32_t i = 0; i < kindCount; ++i)
                brick[MaskWords + 1u + i / 2u] |= static_cast<uint32_t>(kinds[i]) << ((i % 2u) * 16u);
        if (bits == 0u)
            return;
        uint32_t* entries = brick + MaskWords + 1u + WidthPaletteWords[width];
        uint32_t at = 0;
        for (const uint16_t value : voxels)
        {
            if (value == 0)
                continue;
            const uint32_t entry = width <= 3u ? static_cast<uint32_t>(std::lower_bound(kinds.begin(), kinds.begin() + kindCount, value) - kinds.begin()) : value;
            entries[at / 32u] |= entry << (at % 32u);
            at += bits;
        }
    }

    uint32_t BrickWords(const uint32_t* brick)
    {
        uint32_t solid = 0;
        for (uint32_t word = 0; word < MaskWords; ++word)
            solid += static_cast<uint32_t>(std::popcount(brick[word]));
        return PackedWords(brick[MaskWords] >> BrickWidthShift, solid);
    }

    uint32_t BrickPaletteIndex(const uint32_t* brick, uint32_t voxel)
    {
        const uint32_t word = voxel >> 5u, bit = voxel & 31u, pair = voxel >> 7u;
        if (((brick[word] >> bit) & 1u) == 0u)
            return 0u;
        const uint32_t header = brick[MaskWords], width = header >> BrickWidthShift;
        const uint32_t* palette = brick + MaskWords + 1u;
        if (width == 0u)
            return palette[0] & 0xffffu;
        uint32_t rank = pair == 0u ? 0u : (header >> (9u * (pair - 1u))) & 0x1ffu;
        for (uint32_t i = pair * 4u; i < word; ++i)
            rank += static_cast<uint32_t>(std::popcount(brick[i]));
        rank += static_cast<uint32_t>(std::popcount(brick[word] & ((1u << bit) - 1u)));
        const uint32_t bits = WidthBits[width], at = rank * bits;
        const uint32_t entry = (palette[WidthPaletteWords[width] + at / 32u] >> (at % 32u)) & ((1u << bits) - 1u);
        return width >= 4u ? entry : (palette[entry / 2u] >> ((entry % 2u) * 16u)) & 0xffffu;
    }

    // The brick mips (VX6 part 2). Every cell of levels 1 and 2 lies inside one fine brick (2 and 4 divide 8): per fine brick, its cells'
    // palette indices (an empty brick: none; a uniform one: its material's index everywhere; a full one: the most common non-air index of
    // the cell's voxels), then each coarse brick packed as a brick of 8^3 cells -- empty, uniform, or full (the mask and the indices in
    // the chunk's own palette and index width).
    void PackCoarseBricks(const VoxelChunk& chunk, PackedChunk& packed)
    {
        constexpr int32_t N1 = ChunkSize / 2, N2 = ChunkSize / 4; // cells per axis: 32, 16
        std::vector<uint16_t> level1(static_cast<size_t>(N1) * N1 * N1, 0), level2(static_cast<size_t>(N2) * N2 * N2, 0);
        auto at1 = [&](int x, int y, int z) -> uint16_t& { return level1[static_cast<size_t>(x) + N1 * (y + static_cast<size_t>(N1) * z)]; };
        auto at2 = [&](int x, int y, int z) -> uint16_t& { return level2[static_cast<size_t>(x) + N2 * (y + static_cast<size_t>(N2) * z)]; };
        const std::vector<MaterialId>& palette = chunk.Palette();
        auto indexOf = [&palette](MaterialId material) -> uint16_t
        {
            for (size_t i = 1; i < palette.size(); ++i)
                if (palette[i] == material)
                    return static_cast<uint16_t>(i);
            return 0;
        };
        const bool twoByte = chunk.IndexBytes() == 2;
        for (int32_t bz = 0; bz < BricksPerAxis; ++bz)
            for (int32_t by = 0; by < BricksPerAxis; ++by)
                for (int32_t bx = 0; bx < BricksPerAxis; ++bx)
                {
                    const int32_t brick = BrickInChunk(bx, by, bz);
                    const BrickKind kind = chunk.GetBrickKind(brick);
                    if (kind == BrickKind::Empty)
                        continue;
                    if (kind == BrickKind::Uniform)
                    {
                        const uint16_t index = indexOf(chunk.GetBrickMaterial(brick));
                        for (int z = 0; z < 4; ++z)
                            for (int y = 0; y < 4; ++y)
                                for (int x = 0; x < 4; ++x)
                                    at1(bx * 4 + x, by * 4 + y, bz * 4 + z) = index;
                        for (int z = 0; z < 2; ++z)
                            for (int y = 0; y < 2; ++y)
                                for (int x = 0; x < 2; ++x)
                                    at2(bx * 2 + x, by * 2 + y, bz * 2 + z) = index;
                        continue;
                    }
                    const std::span<const uint8_t> bytes = chunk.BrickIndices(brick);
                    auto voxel = [&](int x, int y, int z) -> uint16_t
                    {
                        const size_t i = static_cast<size_t>(VoxelInBrick(x, y, z));
                        return twoByte ? static_cast<uint16_t>(bytes[i * 2] | (bytes[i * 2 + 1] << 8)) : bytes[i];
                    };
                    for (int cz = 0; cz < 4; ++cz)
                        for (int cy = 0; cy < 4; ++cy)
                            for (int cx = 0; cx < 4; ++cx)
                            {
                                std::array<uint16_t, 8> values{};
                                for (int i = 0; i < 8; ++i)
                                    values[i] = voxel(cx * 2 + (i & 1), cy * 2 + ((i >> 1) & 1), cz * 2 + (i >> 2));
                                at1(bx * 4 + cx, by * 4 + cy, bz * 4 + cz) = MostCommon(values);
                            }
                    for (int cz = 0; cz < 2; ++cz)
                        for (int cy = 0; cy < 2; ++cy)
                            for (int cx = 0; cx < 2; ++cx)
                            {
                                std::array<uint16_t, 64> values{};
                                for (int i = 0; i < 64; ++i)
                                    values[i] = voxel(cx * 4 + (i & 3), cy * 4 + ((i >> 2) & 3), cz * 4 + (i >> 4));
                                at2(bx * 2 + cx, by * 2 + cy, bz * 2 + cz) = MostCommon(values);
                            }
                }

        std::array<bool, BrickTableStride> surface{};
        for (uint16_t brick : packed.SurfaceBricks)
            surface[brick] = true;
        for (uint32_t lod = 1; lod < LodLevels; ++lod)
        {
            const int32_t n = static_cast<int32_t>(LodBricksPerAxis[lod]);
            for (int32_t bz = 0; bz < n; ++bz)
                for (int32_t by = 0; by < n; ++by)
                    for (int32_t bx = 0; bx < n; ++bx)
                    {
                        std::array<uint16_t, BrickVoxels> cells{};
                        bool any = false, uniform = true;
                        for (int z = 0; z < BrickSize; ++z)
                            for (int y = 0; y < BrickSize; ++y)
                                for (int x = 0; x < BrickSize; ++x)
                                {
                                    const uint16_t value = lod == 1 ? at1(bx * 8 + x, by * 8 + y, bz * 8 + z) : at2(bx * 8 + x, by * 8 + y, bz * 8 + z);
                                    cells[VoxelInBrick(x, y, z)] = value;
                                    any = any || value != 0;
                                    uniform = uniform && value == cells[0];
                                }
                        const uint32_t index = LodBrickIndex(lod, glm::ivec3(bx, by, bz));
                        if (!any)
                            continue;
                        if (uniform)
                            packed.Entries[index] = EntryUniform | palette[cells[0]];
                        else
                        {
                            packed.Entries[index] = EntryFull | static_cast<uint32_t>(packed.Bricks.size());
                            AppendBrick(packed.Bricks, cells);
                        }
                        // Seen when one of its 8 children (the level below, same corner) is.
                        bool seen = false;
                        for (int i = 0; i < 8 && !seen; ++i)
                            seen = surface[LodBrickIndex(lod - 1, glm::ivec3(bx * 2 + (i & 1), by * 2 + ((i >> 1) & 1), bz * 2 + (i >> 2)))];
                        if (seen)
                        {
                            surface[index] = true;
                            packed.SurfaceBricks.push_back(static_cast<uint16_t>(index));
                        }
                    }
        }
    }

    std::optional<PackedChunk> PackChunk(const VoxelWorld& world, const glm::ivec3& chunkPos)
    {
        const VoxelChunk* chunk = world.Find(chunkPos);
        if (!chunk)
            return std::nullopt;
        std::unique_ptr<VoxelChunk> opaque;
        if (HasClear(world, *chunk))
        {
            opaque = WithoutClear(world, *chunk);
            chunk = opaque.get();
        }

        PackedChunk packed;
        packed.Chunk = chunkPos;
        auto paths = std::make_shared<LightPaths>();
        paths->fill(LightPathAir);
        const bool twoByte = chunk->IndexBytes() == 2;
        packed.Palette.assign(chunk->Palette().begin(), chunk->Palette().end());

        for (int32_t bz = 0; bz < BricksPerAxis; ++bz)
            for (int32_t by = 0; by < BricksPerAxis; ++by)
                for (int32_t bx = 0; bx < BricksPerAxis; ++bx)
                {
                    const int32_t brick = BrickInChunk(bx, by, bz);
                    const BrickKind kind = chunk->GetBrickKind(brick);
                    if (kind == BrickKind::Empty)
                        continue;
                    if (kind == BrickKind::Uniform)
                    {
                        packed.Entries[brick] = EntryUniform | chunk->GetBrickMaterial(brick);
                        (*paths)[brick] = LightPathSolid;
                    }
                    else
                    {
                        const std::span<const uint8_t> indices = chunk->BrickIndices(brick);
                        // Emptied voxel by voxel (the chunk keeps its storage): air to everything here -- as a brick with something in it,
                        // it stopped the sky light, and the place a felled tree had stood in stayed black.
                        if (std::all_of(indices.begin(), indices.end(), [](uint8_t byte) { return byte == 0; }))
                            continue;
                        packed.Entries[brick] = EntryFull | static_cast<uint32_t>(packed.Bricks.size());
                        std::array<uint16_t, BrickVoxels> voxels;
                        for (size_t v = 0; v < voxels.size(); ++v)
                            voxels[v] = twoByte ? static_cast<uint16_t>(indices[v * 2] | (indices[v * 2 + 1] << 8)) : indices[v];
                        AppendBrick(packed.Bricks, voxels);
                        (*paths)[brick] = BrickLightPaths(packed.Bricks.data() + (packed.Entries[brick] & EntryPayload));
                    }

                    // Seen from somewhere? Not when it and its six neighbours are solid through and through.
                    bool enclosed = IsSolidBrick(world, *chunk, brick);
                    static constexpr int32_t Neighbours[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
                    for (int n = 0; n < 6 && enclosed; ++n)
                        enclosed = IsSolidNeighbour(world, chunkPos, *chunk, glm::ivec3(bx + Neighbours[n][0], by + Neighbours[n][1], bz + Neighbours[n][2]));
                    if (!enclosed)
                        packed.SurfaceBricks.push_back(static_cast<uint16_t>(brick));
                }
        packed.Paths = std::move(paths);
        PackCoarseBricks(*chunk, packed);
        return packed;
    }

    std::vector<Material> PackMaterials(const VoxelMaterialTable& table)
    {
        std::vector<Material> materials(table.Size());
        for (size_t id = 0; id < table.Size(); ++id)
        {
            const VoxelMaterial& source = table.Get(static_cast<MaterialId>(id));
            Material& m = materials[id];
            m.BaseColor = source.BaseColor;
            m.Roughness = source.Roughness;
            m.Metallic = source.Metallic;
            m.Emission = glm::vec4(source.Emission * source.EmissionStrength, 0.0f);
            // (block textures: the renderer resolves the assets into slots -- Renderer::updateVoxelWorld)
        }
        return materials;
    }

    PackedWorld AssembleWorld(const std::vector<PackedChunk>& chunks, int32_t gridMargin)
    {
        PackedWorld world;
        world.Chunks.resize(chunks.size());
        world.BrickTable.assign(chunks.size() * BrickTableStride, EntryEmpty);
        for (size_t slot = 0; slot < chunks.size(); ++slot)
        {
            const PackedChunk& chunk = chunks[slot];
            const uint32_t poolBase = static_cast<uint32_t>(world.Pool.size());
            world.Pool.insert(world.Pool.end(), chunk.Bricks.begin(), chunk.Bricks.end());
            ChunkRecord& record = world.Chunks[slot];
            record.Chunk = chunk.Chunk;
            record.PaletteOffset = static_cast<uint32_t>(world.Palettes.size());
            record.PaletteSize = static_cast<uint32_t>(chunk.Palette.size());
            world.Palettes.insert(world.Palettes.end(), chunk.Palette.begin(), chunk.Palette.end());
            for (uint32_t brick = 0; brick < BrickTableStride; ++brick)
            {
                uint32_t entry = chunk.Entries[brick];
                if ((entry & EntryFull) != 0u)
                    entry = EntryFull | ((entry & EntryPayload) + poolBase);
                world.BrickTable[slot * BrickTableStride + brick] = entry;
            }
            for (uint16_t brick : chunk.SurfaceBricks)
                world.SurfaceList.push_back(SurfaceEntry(static_cast<uint32_t>(slot), brick));
            world.Paths.push_back(chunk.Paths);
            world.PoolEnd.push_back(static_cast<uint32_t>(world.Pool.size()));
            world.PaletteEnd.push_back(static_cast<uint32_t>(world.Palettes.size()));
            world.SurfaceEnd.push_back(static_cast<uint32_t>(world.SurfaceList.size()));
        }
        BuildChunkGrid(world, gridMargin);
        ComputeSkyLight(world);
        return world;
    }

    void ReserveCapacity(PackedWorld& world, uint32_t minChunks)
    {
        const uint32_t chunks = static_cast<uint32_t>(world.Chunks.size());
        const uint32_t pool = static_cast<uint32_t>(world.Pool.size());
        const uint32_t palettes = static_cast<uint32_t>(world.Palettes.size());
        world.ChunkCapacity = std::max(chunks + std::max(chunks / 4u, 16u), minChunks);
        world.PoolCapacity = pool + std::max(pool / 4u, 1u << 20);
        world.PaletteCapacity = palettes + std::max(palettes / 4u, 1u << 16);
        if (minChunks > chunks && chunks > 0)
        {
            // (64-bit: a large view distance; the pool's offsets have 30 bits)
            const uint64_t scaledPool = uint64_t(pool) * minChunks / chunks * 5 / 4, scaledPalettes = uint64_t(palettes) * minChunks / chunks * 5 / 4;
            world.PoolCapacity = static_cast<uint32_t>(std::clamp<uint64_t>(scaledPool, world.PoolCapacity, EntryPayload));
            world.PaletteCapacity = static_cast<uint32_t>(std::clamp<uint64_t>(scaledPalettes, world.PaletteCapacity, 0x7fffffffull));
        }
    }

    uint16_t BrickLightPaths(const uint32_t* occupancy)
    {
        // Slices of 8 x 8 (bit x + 8 y), flooded 64 voxels at a time.
        constexpr uint64_t lowX = 0x0101010101010101ull, highX = 0x8080808080808080ull;
        std::array<uint64_t, 8> air;
        for (int z = 0; z < 8; ++z)
            air[z] = ~(uint64_t(occupancy[z * 2]) | uint64_t(occupancy[z * 2 + 1]) << 32);
        constexpr uint64_t rim = lowX | highX | 0xffull | 0xffull << 56;
        uint16_t paths = 0;
        for (int start = 0; start < 8; ++start)
            for (uint64_t seeds = air[start] & (start == 0 || start == 7 ? ~0ull : rim); seeds != 0; seeds = air[start] & (start == 0 || start == 7 ? ~0ull : rim))
            {
                // One pocket of air that touches a side, taken out of `air`.
                std::array<uint64_t, 8> pocket{};
                pocket[start] = seeds & (0ull - seeds);
                for (bool grown = true; grown;)
                {
                    grown = false;
                    auto grow = [&](int z)
                    {
                        uint64_t m = pocket[z];
                        const uint64_t before = m;
                        m |= (z > 0 ? pocket[z - 1] : 0ull) | (z < 7 ? pocket[z + 1] : 0ull);
                        m &= air[z];
                        for (uint64_t last = 0; last != m;)
                        {
                            last = m;
                            m |= ((m & ~highX) << 1 | (m & ~lowX) >> 1 | m << 8 | m >> 8) & air[z];
                        }
                        pocket[z] = m;
                        grown = grown || m != before;
                    };
                    for (int z = 0; z < 8; ++z)
                        grow(z);
                    for (int z = 7; z >= 0; --z)
                        grow(z);
                }
                uint64_t all = 0;
                for (int z = 0; z < 8; ++z)
                {
                    all |= pocket[z];
                    air[z] &= ~pocket[z];
                }
                const bool touches[6] = { (all & highX) != 0, (all & lowX) != 0, (all >> 56) != 0, (all & 0xffull) != 0, pocket[7] != 0, pocket[0] != 0 };
                for (uint32_t a = 0; a < 6; ++a)
                    for (uint32_t b = a + 1; b < 6; ++b)
                        if (touches[a] && touches[b])
                            paths |= static_cast<uint16_t>(1u << LightPathBit(a, b));
            }
        return paths;
    }

    void ComputeSkyLight(PackedWorld& world, const std::atomic<bool>* cancel)
    {
        auto cancelled = [cancel]() { return cancel && cancel->load(std::memory_order_relaxed); };
        world.SkyLight.assign(world.Chunks.size() * SkyLightWordsPerChunk, 0u);
        if (world.Grid.empty())
            return;
        const glm::ivec3 dims = world.GridSize * BricksPerAxis;
        const size_t count = static_cast<size_t>(dims.x) * dims.y * dims.z;
        std::vector<uint16_t> paths(count, LightPathAir);
        std::vector<uint8_t> level(count, 0);
        std::vector<uint8_t> left(count, 0); // a partly filled brick: the sides light went out through already
        auto indexOf = [&dims](const glm::ivec3& b) { return b.x + static_cast<size_t>(dims.x) * (b.y + static_cast<size_t>(dims.y) * b.z); };
        auto brickCoords = [](uint32_t brick) { return glm::ivec3(static_cast<int>(brick & 7u), static_cast<int>((brick >> 3u) & 7u), static_cast<int>(brick >> 6u)); };
        for (uint32_t slot = 0; slot < world.Chunks.size(); ++slot)
        {
            if ((world.Chunks[slot].Flags & ChunkFree) != 0u)
                continue; // (a freed slot: its position may be another slot's now)
            const glm::ivec3 base = (world.Chunks[slot].Chunk - world.GridMin) * BricksPerAxis;
            const LightPaths* known = slot < world.Paths.size() ? world.Paths[slot].get() : nullptr;
            for (uint32_t brick = 0; brick < BricksPerChunk; ++brick)
            {
                uint16_t path = LightPathAir;
                if (known)
                    path = (*known)[brick];
                else if (const size_t at = size_t(slot) * BrickTableStride + brick; at < world.BrickTable.size() && world.BrickTable[at] != EntryEmpty)
                    path = (world.BrickTable[at] & EntryUniform) != 0u ? LightPathSolid : uint16_t(0);
                paths[indexOf(base + brickCoords(brick))] = path;
            }
        }

        // A brick light goes on from: at `Light`, through the sides `Out`.
        struct Step
        {
            uint32_t Brick;
            uint8_t Light, Out;
        };
        std::vector<Step> queue;
        queue.reserve(static_cast<size_t>(dims.x) * dims.z * 4);
        // Light reaches brick i through its side `in`.
        auto reach = [&](size_t i, uint32_t in, uint8_t light)
        {
            const uint16_t path = paths[i];
            if (path == LightPathSolid)
                return;
            const bool brighter = light > level[i];
            if (brighter)
                level[i] = light;
            uint8_t out = 0;
            if (path == LightPathAir)
                out = brighter ? uint8_t(0x3f) : uint8_t(0);
            else
            {
                for (uint32_t side = 0; side < 6; ++side)
                    if (side != in && (path >> LightPathBit(in, side) & 1u) != 0u)
                        out |= static_cast<uint8_t>(1u << side);
                out &= static_cast<uint8_t>(~left[i]);
                left[i] |= out;
            }
            if (out != 0 && light > 1)
                queue.push_back({ static_cast<uint32_t>(i), light, out });
        };
        // The open sky: each column from the top down to its first brick that is not empty (which takes the light too).
        for (int z = 0; z < dims.z; ++z)
            for (int x = 0; x < dims.x; ++x)
                for (int y = dims.y - 1; y >= 0; --y)
                {
                    const size_t i = indexOf(glm::ivec3(x, y, z));
                    reach(i, 2u, SkyLightMax);
                    if (paths[i] != LightPathAir)
                        break;
                }
        // On from there, one less per brick (breadth first: a brick, and each side of a partly filled one, is reached at its highest light).
        constexpr glm::ivec3 kSteps[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        for (size_t head = 0; head < queue.size(); ++head)
        {
            if ((head & 65535u) == 0 && cancelled())
                return;
            const Step step = queue[head];
            const size_t i = step.Brick;
            const glm::ivec3 b(static_cast<int>(i % dims.x), static_cast<int>((i / dims.x) % dims.y), static_cast<int>(i / (static_cast<size_t>(dims.x) * dims.y)));
            for (uint32_t side = 0; side < 6; ++side)
            {
                const glm::ivec3 n = b + kSteps[side];
                if ((step.Out >> side & 1u) == 0u || n.x < 0 || n.y < 0 || n.z < 0 || n.x >= dims.x || n.y >= dims.y || n.z >= dims.z)
                    continue;
                reach(indexOf(n), side ^ 1u, static_cast<uint8_t>(step.Light - 1));
            }
        }

        for (uint32_t slot = 0; slot < world.Chunks.size(); ++slot)
        {
            if ((world.Chunks[slot].Flags & ChunkFree) != 0u)
                continue; // (a freed slot: its position may be another slot's now)
            const glm::ivec3 base = (world.Chunks[slot].Chunk - world.GridMin) * BricksPerAxis;
            for (uint32_t brick = 0; brick < BricksPerChunk; ++brick)
            {
                const size_t i = indexOf(base + brickCoords(brick));
                const uint32_t value = paths[i] == LightPathSolid ? SkyLightSolid : level[i];
                world.SkyLight[slot * SkyLightWordsPerChunk + brick / 4u] |= value << ((brick % 4u) * 8u);
            }
        }
    }

    uint8_t SkyLightAt(const PackedWorld& world, uint32_t slot, uint32_t brick)
    {
        const size_t word = static_cast<size_t>(slot) * SkyLightWordsPerChunk + brick / 4u;
        return word < world.SkyLight.size() ? static_cast<uint8_t>((world.SkyLight[word] >> ((brick % 4u) * 8u)) & 0xffu) : SkyLightMax;
    }

    void BuildChunkGrid(PackedWorld& world, int32_t margin)
    {
        world.Grid.clear();
        world.GridMin = world.GridSize = glm::ivec3(0);
        glm::ivec3 lo(std::numeric_limits<int32_t>::max()), hi(std::numeric_limits<int32_t>::min());
        for (const ChunkRecord& c : world.Chunks)
            if ((c.Flags & ChunkFree) == 0u)
            {
                lo = glm::min(lo, c.Chunk);
                hi = glm::max(hi, c.Chunk);
            }
        if (lo.x > hi.x)
            return; // (no live slots)
        lo -= glm::ivec3(margin);
        hi += glm::ivec3(margin);
        world.GridMin = lo;
        world.GridSize = hi - lo + 1;
        world.Grid.assign(static_cast<size_t>(world.GridSize.x) * world.GridSize.y * world.GridSize.z, NoChunk);
        for (uint32_t slot = 0; slot < world.Chunks.size(); ++slot)
        {
            if ((world.Chunks[slot].Flags & ChunkFree) != 0u)
                continue;
            const glm::ivec3 g = world.Chunks[slot].Chunk - lo;
            world.Grid[g.x + world.GridSize.x * (g.y + world.GridSize.y * static_cast<size_t>(g.z))] = slot;
        }
    }

    Hit TraceBrick(const PackedWorld& world, uint32_t slot, uint32_t brick, const glm::ivec3& originVoxel, const glm::vec3& origin,
                   const glm::vec3& direction, float maxT)
    {
        const uint32_t entry = world.BrickTable[slot * BrickTableStride + brick];
        if (entry == EntryEmpty)
            return {};
        const glm::ivec3 base = world.Chunks[slot].Chunk * ChunkSize + BrickOrigin(brick) - originVoxel;
        const int32_t extent = BrickExtent(brick);
        const glm::vec3 invD = InverseDirection(direction);
        const BoxSpan span = IntersectBox(origin, invD, glm::vec3(base), glm::vec3(base + extent));
        if (span.Enter > span.Exit || span.Exit < 0.0f || span.Enter > maxT)
            return {};
        const bool inside = span.Enter < 0.0f;
        return WalkBrick(world, entry, base, originVoxel, origin, direction, invD, inside ? 0.0f : span.Enter, inside ? -1 : span.Axis,
                         std::min(span.Exit, maxT), extent / BrickSize);
    }

    Hit TraceWorld(const PackedWorld& world, const glm::ivec3& originVoxel, const glm::vec3& origin, const glm::vec3& direction, float maxT,
                   const TraceLevels* levels)
    {
        if (world.Grid.empty())
            return {};
        const glm::vec3 invD = InverseDirection(direction);
        const glm::ivec3 chunkBase = -originVoxel;
        const BoxSpan span = IntersectBox(origin, invD, glm::vec3(world.GridMin * ChunkSize - originVoxel),
                                          glm::vec3((world.GridMin + world.GridSize) * ChunkSize - originVoxel));
        if (span.Enter > span.Exit || span.Exit < 0.0f || span.Enter > maxT)
            return {};
        const bool inside = span.Enter < 0.0f;
        const glm::ivec3 gridMax = world.GridMin + world.GridSize - 1;
        Walk chunks = BeginWalk(origin, direction, invD, inside ? 0.0f : span.Enter, inside ? -1 : span.Axis, chunkBase,
                                static_cast<float>(ChunkSize), world.GridMin, gridMax);
        const int32_t maxChunkSteps = world.GridSize.x + world.GridSize.y + world.GridSize.z + 3;
        for (int32_t c = 0; c < maxChunkSteps && chunks.T <= maxT; ++c)
        {
            const glm::ivec3 g = chunks.Cell - world.GridMin;
            const uint32_t slot = world.Grid[g.x + world.GridSize.x * (g.y + world.GridSize.y * static_cast<size_t>(g.z))];
            if (slot != NoChunk)
            {
                const glm::ivec3 chunkBase = chunks.Cell * ChunkSize - originVoxel;
                const uint32_t lod = levels ? ChunkLod(chunks.Cell, originVoxel, levels->Eye, levels->Lod1Distance, levels->Lod2Distance) : 0u;
                const int32_t perAxis = static_cast<int32_t>(LodBricksPerAxis[lod]), brickSize = BrickSize << lod, cellSize = 1 << lod;
                const glm::ivec3 kMin(0), kMax(perAxis - 1);
                Walk bricks = BeginWalk(origin, direction, invD, chunks.T, chunks.Face >= 0 ? chunks.Face / 2 : -1, chunkBase,
                                        static_cast<float>(brickSize), kMin, kMax);
                for (int32_t b = 0; b < 3 * perAxis && bricks.T <= maxT; ++b)
                {
                    const uint32_t entry = world.BrickTable[slot * BrickTableStride + LodBrickIndex(lod, bricks.Cell)];
                    if (entry != EntryEmpty)
                    {
                        const Hit hit = WalkBrick(world, entry, chunkBase + bricks.Cell * brickSize, originVoxel, origin, direction, invD,
                                                  bricks.T, bricks.Face >= 0 ? bricks.Face / 2 : -1, std::min(ExitT(bricks), maxT), cellSize);
                        if (hit.Found)
                            return hit.T <= maxT ? hit : Hit{};
                    }
                    if (!StepWalk(bricks, direction, kMin, kMax))
                        break;
                }
            }
            if (!StepWalk(chunks, direction, world.GridMin, gridMax))
                break;
        }
        return {};
    }

    Hit TraceReference(const VoxelWorld& world, const glm::ivec3& originVoxel, const glm::vec3& origin, const glm::vec3& direction, float maxT)
    {
        const glm::vec3 invD = InverseDirection(direction);
        const glm::ivec3 lo(std::numeric_limits<int32_t>::min() / 2), hi(std::numeric_limits<int32_t>::max() / 2);
        Walk walk = BeginWalk(origin, direction, invD, 0.0f, -1, glm::ivec3(0), 1.0f, lo, hi);
        const int32_t maxSteps = static_cast<int32_t>(maxT * (std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z))) + 4;
        for (int32_t s = 0; s < maxSteps && walk.T <= maxT; ++s)
        {
            if (world.GetVoxel(walk.Cell + originVoxel) != Air)
                return { true, walk.Cell + originVoxel, walk.Face, walk.T };
            StepWalk(walk, direction, lo, hi);
        }
        return {};
    }
}
