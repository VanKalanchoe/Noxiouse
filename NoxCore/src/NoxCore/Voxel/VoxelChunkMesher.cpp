#include "VoxelChunkMesher.h"

#include "VoxelMaterialTable.h"

#include <ankerl/unordered_dense.h>

#include <array>
#include <algorithm>
#include <bit>
#include <climits>
#include <iterator>
#include <cmath>
#include <tuple>

namespace Nox::Voxel
{
    namespace
    {
        constexpr int32_t Part = MeshPartSize;      // 32
        constexpr int32_t Padded = MeshPartSize + 2; // 34: the part and a one-voxel border

        // Bit j of row i moves to bit i of row j (64 x 64, least significant bit = column 0): the halves swapped across the diagonal, then
        // the quarters within them, down to single bits (Hacker's Delight 7-3, for this bit order).
        void TransposeBits(std::array<uint64_t, 64>& rows)
        {
            uint64_t mask = 0x00000000ffffffffull;
            for (int32_t j = 32; j != 0; j >>= 1, mask ^= mask << j)
                for (int32_t k = 0; k < 64; k = ((k | j) + 1) & ~j)
                {
                    const uint64_t t = ((rows[k] >> j) ^ rows[k | j]) & mask;
                    rows[k] ^= t << j;
                    rows[k | j] ^= t;
                }
        }

        // From the x columns of a padded 34^3 cube (index y + 34 z, bit x; the border bits what lies beyond the part) to quads: the y and z
        // columns by transposing, the faces per plane, greedy per plane. materialAt(x, y, z): the material of a solid cell of the part.
        template <typename MaterialAt>
        void MeshPaddedColumns(std::array<std::array<uint64_t, Padded * Padded>, 3>& columns, const MaterialAt& materialAt, std::vector<VoxelQuad>& out,
                               bool cornerLevels)
        {
            std::array<uint64_t, Padded * Padded>& xColumns = columns[0];
        // Transposes: for each z, rows y of bits x become rows x of bits y (the y columns, index z + 34 x); for each y, rows z of bits x
            // become rows x of bits z (the z columns, index x + 34 y).
            std::array<uint64_t, 64> matrix;
            for (int32_t z = 0; z < Padded; ++z)
            {
                matrix.fill(0);
                for (int32_t y = 0; y < Padded; ++y)
                    matrix[y] = xColumns[y + Padded * z];
                TransposeBits(matrix);
                for (int32_t x = 0; x < Padded; ++x)
                    columns[1][z + Padded * x] = matrix[x];
            }
            for (int32_t y = 0; y < Padded; ++y)
            {
                matrix.fill(0);
                for (int32_t z = 0; z < Padded; ++z)
                    matrix[z] = xColumns[y + Padded * z];
                TransposeBits(matrix);
                for (int32_t x = 0; x < Padded; ++x)
                    columns[2][x + Padded * y] = matrix[x];
            }

            // Faces: a solid bit with air after it (positive face) or before it (negative face), the border bits dropped. Each face goes
            // into the plane of its direction, depth and material: 32 rows (v) of 32 bits (u).
            ankerl::unordered_dense::map<uint32_t, std::array<uint32_t, Part>> planes;
            for (int32_t d = 0; d < 3; ++d)
            {
                const int32_t u = (d + 1) % 3, v = (d + 2) % 3;
                for (int32_t cv = 1; cv <= Part; ++cv)
                    for (int32_t cu = 1; cu <= Part; ++cu)
                    {
                        const uint64_t column = columns[d][cu + Padded * cv];
                        if (column == 0)
                            continue;
                        for (int32_t positive = 1; positive >= 0; --positive)
                        {
                            uint64_t faces = positive ? column & ~(column >> 1) : column & ~(column << 1);
                            faces = (faces >> 1) & 0xffffffffull; // padded 1..32 -> slices 0..31
                            while (faces != 0)
                            {
                                const int32_t slice = std::countr_zero(faces);
                                faces &= faces - 1;
                                glm::ivec3 p;
                                p[d] = slice + 1;
                                p[u] = cu;
                                p[v] = cv;
                                const MaterialId material = materialAt(p.x - 1, p.y - 1, p.z - 1); // (inside the part)
                                const uint32_t face = static_cast<uint32_t>(d * 2 + (positive ? 0 : 1));
                                // The corner light levels: the voxels in front of the face (the padded cube's border holds the neighbours').
                                uint32_t corners = 0xFFu;
                                if (cornerLevels)
                                {
                                glm::ivec3 q = p;
                                q[d] += positive ? 1 : -1;
                                auto solid = [&](int32_t du, int32_t dv)
                                {
                                    glm::ivec3 s = q;
                                    s[u] += du;
                                    s[v] += dv;
                                    return ((columns[0][s.y + Padded * s.z] >> s.x) & 1ull) != 0;
                                };
                                const bool u0 = solid(-1, 0), u1 = solid(1, 0), v0 = solid(0, -1), v1 = solid(0, 1);
                                auto level = [](bool s1, bool s2, bool c) { return (s1 && s2) ? 0u : 3u - uint32_t(s1) - uint32_t(s2) - uint32_t(c); };
                                corners = level(u0, v0, solid(-1, -1)) | (level(u1, v0, solid(1, -1)) << 2) |
                                          (level(u1, v1, solid(1, 1)) << 4) | (level(u0, v1, solid(-1, 1)) << 6);
                                }
                                const uint32_t key = static_cast<uint32_t>(material) | (static_cast<uint32_t>(slice) << 16) | (face << 21) | (corners << 24);
                                planes[key][cv - 1] |= 1u << (cu - 1);
                            }
                        }
                    }
            }

            // Greedy per plane: the run of set bits at the lowest one of a row is a quad's width; it grows down while the next rows hold
            // the whole run (those bits taken away as they are used).
            for (auto& [key, rows] : planes)
            {
                const MaterialId material = static_cast<MaterialId>(key & 0xffffu);
                const uint8_t slice = static_cast<uint8_t>((key >> 16) & 31u);
                const uint8_t face = static_cast<uint8_t>((key >> 21) & 7u);
                const uint8_t corners = static_cast<uint8_t>(key >> 24);
                for (int32_t b = 0; b < Part; ++b)
                {
                    while (rows[b] != 0)
                    {
                        const int32_t a = std::countr_zero(rows[b]);
                        const int32_t w = std::countr_one(rows[b] >> a);
                        const uint32_t mask = (w == 32 ? ~0u : ((1u << w) - 1u)) << a;
                        int32_t h = 1;
                        while (b + h < Part && (rows[b + h] & mask) == mask)
                        {
                            rows[b + h] &= ~mask;
                            ++h;
                        }
                        rows[b] &= ~mask;
                        out.push_back({ face, slice, static_cast<uint8_t>(a), static_cast<uint8_t>(b), static_cast<uint8_t>(w), static_cast<uint8_t>(h), material, corners });
                    }
                }
            }
        }
    }

    namespace
    {
        // A part's rectangles with the voxels of the materials marked 1 in `skipA` and `skipB` (either may be null; VoxelWorld::Leaf
        // is 1, trunks stay) counted as air.
        void MeshPartWithout(const VoxelWorld& world, const VoxelChunk& chunkData, const glm::ivec3& chunkPos, const glm::ivec3& part, std::vector<VoxelQuad>& out,
                             bool cornerLevels, const std::vector<uint8_t>* skipA, const std::vector<uint8_t>* skipB);
    }

    void MeshChunkPart(const VoxelWorld& world, const glm::ivec3& chunkPos, const glm::ivec3& part, std::vector<VoxelQuad>& out, bool cornerLevels,
                       bool collision)
    {
        const VoxelChunk* chunk = world.Find(chunkPos);
        if (!chunk)
            return;
        const std::vector<uint8_t>* passable = collision ? world.Passable() : nullptr;
        const std::vector<uint8_t>* leaves = collision ? world.Leaves() : nullptr;
        // Drawn: the glass apart, the same way -- what lies behind it needs its faces, and glass has none against what it touches.
        if (!collision && world.Clear() && std::any_of(chunk->Palette().begin(), chunk->Palette().end(), [&world](MaterialId id) { return world.IsClear(id); }))
        {
            MeshPartWithout(world, *chunk, chunkPos, part, out, cornerLevels, world.Clear(), nullptr);
            std::vector<VoxelQuad> all;
            MeshPartWithout(world, *chunk, chunkPos, part, all, cornerLevels, nullptr, nullptr);
            std::copy_if(all.begin(), all.end(), std::back_inserter(out), [&world](const VoxelQuad& quad) { return world.IsClear(quad.Material); });
            return;
        }
        if (!collision)
        {
            // (Glass in the chunk next door only: the border is air to this part's opaque faces too.)
            MeshPartWithout(world, *chunk, chunkPos, part, out, cornerLevels, world.Clear(), nullptr);
            return;
        }
        // Everything but the leaves first: a closed surface of its own, also under leaves (falling pieces go through leaves and must
        // meet the ground and the wood behind them) ...
        MeshPartWithout(world, *chunk, chunkPos, part, out, cornerLevels, passable, leaves);
        // ... then the leaves' outer faces, for everything that stands on them.
        if (leaves && std::any_of(chunk->Palette().begin(), chunk->Palette().end(), [&world](MaterialId material) { return world.IsLeaf(material); }))
        {
            std::vector<VoxelQuad> all;
            MeshPartWithout(world, *chunk, chunkPos, part, all, cornerLevels, passable, nullptr);
            std::copy_if(all.begin(), all.end(), std::back_inserter(out), [&world](const VoxelQuad& quad) { return world.IsLeaf(quad.Material); });
        }
    }

    namespace
    {
    void MeshPartWithout(const VoxelWorld& world, const VoxelChunk& chunkData, const glm::ivec3& chunkPos, const glm::ivec3& part, std::vector<VoxelQuad>& out,
                         bool cornerLevels, const std::vector<uint8_t>* skipA, const std::vector<uint8_t>* skipB)
    {
        const VoxelChunk* const chunk = &chunkData;
        auto passes = [skipA, skipB](MaterialId material)
        {
            return (skipA && material < skipA->size() && (*skipA)[material] == 1) || (skipB && material < skipB->size() && (*skipB)[material] == 1);
        };
        const bool filtered = (skipA || skipB) && std::any_of(chunk->Palette().begin(), chunk->Palette().end(), passes);

        // Column masks: per axis d, for each (u, v) of the padded square a 64-bit column whose bit i says whether the voxel at i along d
        // is solid (u = (d + 1) % 3, v = (d + 2) % 3). The x columns come straight from the bricks' occupancy masks (8 bits a row), the
        // border layer from the neighbouring chunks; the y and z columns are the x columns transposed, 64 x 64 bits at a time.
        const glm::ivec3 local0 = part * Part; // the part's first voxel in the chunk
        std::array<std::array<uint64_t, Padded * Padded>, 3> columns{};
        std::array<uint64_t, Padded * Padded>& xColumns = columns[0]; // index y + 34 z, bit x
        for (int32_t bz = 0; bz < Part / BrickSize; ++bz)
            for (int32_t by = 0; by < Part / BrickSize; ++by)
                for (int32_t bx = 0; bx < Part / BrickSize; ++bx)
                {
                    const int32_t brick = BrickInChunk(local0.x / BrickSize + bx, local0.y / BrickSize + by, local0.z / BrickSize + bz);
                    const BrickKind kind = chunk->GetBrickKind(brick);
                    if (kind == BrickKind::Empty)
                        continue;
                    std::array<uint64_t, BrickSize> mask;
                    if (kind == BrickKind::Uniform)
                        mask.fill(filtered && passes(chunk->GetBrickMaterial(brick)) ? 0ull : ~0ull);
                    else
                    {
                        mask = chunk->BrickOccupancy(brick);
                        if (filtered)
                            for (int32_t z = 0; z < BrickSize; ++z)
                                for (uint64_t bits = mask[z]; bits != 0; bits &= bits - 1)
                                {
                                    const int32_t bit = std::countr_zero(bits);
                                    if (passes(chunk->Get(local0.x + bx * BrickSize + bit % 8, local0.y + by * BrickSize + bit / 8, local0.z + bz * BrickSize + z)))
                                        mask[z] &= ~(1ull << bit);
                                }
                    }
                    for (int32_t z = 0; z < BrickSize; ++z)
                        for (int32_t y = 0; y < BrickSize; ++y)
                            xColumns[(by * BrickSize + y + 1) + Padded * (bz * BrickSize + z + 1)] |= ((mask[z] >> (y * 8)) & 0xffull) << (bx * BrickSize + 1);
                }
        {
            // The border: the six 32 x 32 squares the faces look across, and the cube's edges and corners (the corner occlusion reads
            // them).
            const glm::ivec3 world0 = chunkPos * ChunkSize + local0 - 1; // padded voxel 0 in world coordinates
            const VoxelChunk* cached = nullptr;
            glm::ivec3 cachedPos(INT32_MIN);
            auto solid = [&](int32_t x, int32_t y, int32_t z)
            {
                const glm::ivec3 voxel = world0 + glm::ivec3(x, y, z);
                const glm::ivec3 owner = ChunkOf(voxel);
                if (owner != cachedPos)
                {
                    cachedPos = owner;
                    cached = world.Find(owner);
                }
                if (!cached)
                    return false;
                const glm::ivec3 l = LocalOf(voxel);
                const MaterialId material = cached->Get(l.x, l.y, l.z);
                return material != Air && !passes(material);
            };
            for (int32_t side : { 0, Padded - 1 })
                for (int32_t b = 1; b <= Part; ++b)
                    for (int32_t a = 1; a <= Part; ++a)
                    {
                        if (solid(side, a, b)) // x = side: y = a, z = b
                            xColumns[a + Padded * b] |= 1ull << side;
                        if (solid(a, side, b)) // y = side: x = a, z = b
                            xColumns[side + Padded * b] |= 1ull << a;
                        if (solid(a, b, side)) // z = side: x = a, y = b
                            xColumns[b + Padded * side] |= 1ull << a;
                    }
            for (int32_t s1 : { 0, Padded - 1 })
                for (int32_t s2 : { 0, Padded - 1 })
                {
                    for (int32_t a = 1; a <= Part; ++a)
                    {
                        if (solid(a, s1, s2)) // the edges along x
                            xColumns[s1 + Padded * s2] |= 1ull << a;
                        if (solid(s1, a, s2)) // along y
                            xColumns[a + Padded * s2] |= 1ull << s1;
                        if (solid(s1, s2, a)) // along z
                            xColumns[s2 + Padded * a] |= 1ull << s1;
                    }
                    for (int32_t s3 : { 0, Padded - 1 }) // the corners
                        if (solid(s1, s2, s3))
                            xColumns[s2 + Padded * s3] |= 1ull << s1;
                }
        }
        MeshPaddedColumns(columns, [&](int32_t x, int32_t y, int32_t z) { return chunk->Get(local0.x + x, local0.y + y, local0.z + z); }, out,
                          cornerLevels);
    }
    }

    void MeshCoarseChunk(const VoxelChunk& chunk, int level, std::vector<VoxelQuad>& out, bool cornerLevels, const std::vector<uint8_t>* clear)
    {
        level = std::clamp(level, 1, 2);
        const int32_t cell = 1 << level;                 // voxels a cell, per axis
        const int32_t cells = ChunkSize >> level;        // cells a chunk, per axis (32 or 16)
        const int32_t cellsPerBrick = BrickSize >> level; // (4 or 2)
        std::vector<MaterialId> materials(static_cast<size_t>(cells) * cells * cells, Air);
        auto cellIndex = [cells](int32_t x, int32_t y, int32_t z) { return static_cast<size_t>(x + cells * (y + cells * z)); };
        const std::vector<MaterialId>& palette = chunk.Palette();
        const uint32_t indexBytes = chunk.IndexBytes();
        for (int32_t bz = 0; bz < ChunkSize / BrickSize; ++bz)
            for (int32_t by = 0; by < ChunkSize / BrickSize; ++by)
                for (int32_t bx = 0; bx < ChunkSize / BrickSize; ++bx)
                {
                    const int32_t brick = BrickInChunk(bx, by, bz);
                    const BrickKind kind = chunk.GetBrickKind(brick);
                    if (kind == BrickKind::Empty)
                        continue;
                    const glm::ivec3 firstCell(bx * cellsPerBrick, by * cellsPerBrick, bz * cellsPerBrick);
                    if (kind == BrickKind::Uniform)
                    {
                        const MaterialId material = chunk.GetBrickMaterial(brick);
                        for (int32_t z = 0; z < cellsPerBrick; ++z)
                            for (int32_t y = 0; y < cellsPerBrick; ++y)
                                for (int32_t x = 0; x < cellsPerBrick; ++x)
                                    materials[cellIndex(firstCell.x + x, firstCell.y + y, firstCell.z + z)] = material;
                        continue;
                    }
                    // A full brick: its palette indices read straight (no per-voxel lookup), each cell's materials counted in place (a cell
                    // holds at most 64 voxels, usually one or two materials) -- a sort per cell made this most of a coarse chunk's cost.
                    const std::span<const uint8_t> indices = chunk.BrickIndices(brick);
                    auto indexAt = [&](int32_t v) -> uint32_t
                    {
                        return indexBytes == 1 ? indices[v] : static_cast<uint32_t>(indices[2 * v]) | (static_cast<uint32_t>(indices[2 * v + 1]) << 8);
                    };
                    for (int32_t cz = 0; cz < cellsPerBrick; ++cz)
                        for (int32_t cy = 0; cy < cellsPerBrick; ++cy)
                            for (int32_t cx = 0; cx < cellsPerBrick; ++cx)
                            {
                                MaterialId values[64];
                                uint8_t counts[64];
                                int32_t distinct = 0;
                                for (int32_t z = 0; z < cell; ++z)
                                    for (int32_t y = 0; y < cell; ++y)
                                        for (int32_t x = 0; x < cell; ++x)
                                        {
                                            const uint32_t index = indexAt(VoxelInBrick(cx * cell + x, cy * cell + y, cz * cell + z));
                                            if (index == 0 || index >= palette.size())
                                                continue;
                                            const MaterialId m = palette[index];
                                            int32_t k = 0;
                                            while (k < distinct && values[k] != m)
                                                ++k;
                                            if (k == distinct)
                                            {
                                                values[distinct] = m;
                                                counts[distinct++] = 0;
                                            }
                                            ++counts[k];
                                        }
                                if (distinct == 0)
                                    continue;
                                // The most common (ties: the lower id).
                                int32_t best = 0;
                                for (int32_t k = 1; k < distinct; ++k)
                                    if (counts[k] > counts[best] || (counts[k] == counts[best] && values[k] < values[best]))
                                        best = k;
                                const glm::ivec3 c = firstCell + glm::ivec3(cx, cy, cz);
                                materials[cellIndex(c.x, c.y, c.z)] = values[best];
                            }
                }
        const auto isClear = [clear](MaterialId material) { return clear && material < clear->size() && (*clear)[material] != 0; };
        const bool glass = clear && std::any_of(materials.begin(), materials.end(), isClear);
        // The padded cube: cells at 1..cells, the border (and beyond the cells at level 2) air. With glass twice: the opaque cells, then
        // every cell for the glass's faces.
        for (int pass = 0; pass < (glass ? 2 : 1); ++pass)
        {
        std::array<std::array<uint64_t, Padded * Padded>, 3> columns{};
        for (int32_t z = 0; z < cells; ++z)
            for (int32_t y = 0; y < cells; ++y)
            {
                uint64_t row = 0;
                for (int32_t x = 0; x < cells; ++x)
                    if (const MaterialId material = materials[cellIndex(x, y, z)]; material != Air && (pass == 1 || !isClear(material)))
                        row |= 1ull << (x + 1);
                columns[0][(y + 1) + Padded * (z + 1)] = row;
            }
        std::vector<VoxelQuad> quads;
        MeshPaddedColumns(columns, [&](int32_t x, int32_t y, int32_t z) { return materials[cellIndex(x, y, z)]; }, quads, cornerLevels);
        std::copy_if(quads.begin(), quads.end(), std::back_inserter(out), [&](const VoxelQuad& quad) { return pass == 0 || isClear(quad.Material); });
        }
    }

    glm::vec3 QuadNormal(uint8_t face)
    {
        glm::vec3 n(0.0f);
        n[face / 2] = (face & 1) ? -1.0f : 1.0f;
        return n;
    }

    void QuadCorners(const VoxelQuad& quad, glm::vec3 corners[4])
    {
        const int32_t d = quad.Face / 2, u = (d + 1) % 3, v = (d + 2) % 3;
        const bool positive = (quad.Face & 1) == 0;
        glm::vec3 base(0.0f), alongU(0.0f), alongV(0.0f);
        base[d] = static_cast<float>(quad.Slice + (positive ? 1 : 0));
        base[u] = quad.A;
        base[v] = quad.B;
        alongU[u] = quad.W;
        alongV[v] = quad.H;
        // (d, u, v) cyclic: cross(U, V) = +e_d, so base, U, U + V, V is counter-clockwise seen from +d; a negative face the other way.
        corners[0] = base;
        corners[1] = base + alongU;
        corners[2] = base + alongU + alongV;
        corners[3] = base + alongV;
        if (!positive)
            std::swap(corners[1], corners[3]);
    }

    void VoxelCornerSet::Add(const glm::ivec3& chunk, const glm::ivec3& part, const std::vector<VoxelQuad>& quads)
    {
        const glm::ivec3 origin = PartOrigin(chunk, part);
        for (const VoxelQuad& quad : quads)
        {
            glm::vec3 corners[4];
            QuadCorners(quad, corners);
            for (const glm::vec3& corner : corners)
                ++m_Points[origin + glm::ivec3(corner)];
        }
    }

    void VoxelCornerSet::AddAt(const glm::ivec3& origin, const std::vector<VoxelQuad>& quads)
    {
        for (const VoxelQuad& quad : quads)
        {
            glm::vec3 corners[4];
            QuadCorners(quad, corners);
            for (const glm::vec3& corner : corners)
                ++m_Points[origin + glm::ivec3(corner)];
        }
    }

    void VoxelCornerSet::Remove(const glm::ivec3& chunk, const glm::ivec3& part, const std::vector<VoxelQuad>& quads)
    {
        const glm::ivec3 origin = PartOrigin(chunk, part);
        for (const VoxelQuad& quad : quads)
        {
            glm::vec3 corners[4];
            QuadCorners(quad, corners);
            for (const glm::vec3& corner : corners)
            {
                const auto found = m_Points.find(origin + glm::ivec3(corner));
                if (found != m_Points.end() && --found->second == 0)
                    m_Points.erase(found);
            }
        }
    }

    void VoxelCornerSet::Corners(const glm::ivec3& chunk, const glm::ivec3& part, const std::vector<VoxelQuad>& quads, std::vector<glm::ivec3>& out)
    {
        const glm::ivec3 origin = PartOrigin(chunk, part);
        for (const VoxelQuad& quad : quads)
        {
            glm::vec3 corners[4];
            QuadCorners(quad, corners);
            for (const glm::vec3& corner : corners)
                out.push_back(origin + glm::ivec3(corner));
        }
        std::sort(out.begin(), out.end(), [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }

    void TriangulateQuad(const VoxelQuad& quad, const glm::ivec3& partOriginVoxel, const VoxelCornerSet* corners, std::vector<glm::vec3>& points,
                         std::vector<uint32_t>& triangles)
    {
        points.clear();
        triangles.clear();
        glm::vec3 c[4];
        QuadCorners(quad, c);
        // The boundary, counter-clockwise: each edge with the corners of other quads that lie on it.
        for (int e = 0; e < 4; ++e)
        {
            const glm::vec3 from = c[e], to = c[(e + 1) % 4];
            points.push_back(from);
            if (!corners)
                continue;
            const glm::vec3 step = glm::sign(to - from);
            const int32_t length = static_cast<int32_t>(std::abs((to - from).x + (to - from).y + (to - from).z));
            for (int32_t k = 1; k < length; ++k)
            {
                const glm::vec3 point = from + step * static_cast<float>(k);
                if (corners->Contains(partOriginVoxel + glm::ivec3(point)))
                    points.push_back(point);
            }
        }
        if (points.size() == 4)
        {
            triangles.assign({ 0u, 1u, 2u, 0u, 2u, 3u });
            return;
        }
        // A fan around the centre: every boundary segment is the edge of exactly one triangle (none degenerate).
        const uint32_t count = static_cast<uint32_t>(points.size());
        points.insert(points.begin(), (c[0] + c[2]) * 0.5f);
        for (uint32_t k = 0; k < count; ++k)
        {
            triangles.push_back(0u);
            triangles.push_back(1u + k);
            triangles.push_back(1u + (k + 1) % count);
        }
    }

    float QuadCornerLevel(const VoxelQuad& quad, const glm::vec3& point)
    {
        const int32_t d = quad.Face / 2, u = (d + 1) % 3, v = (d + 2) % 3;
        const float tu = std::clamp((point[u] - quad.A) / std::max<float>(quad.W, 1.0f), 0.0f, 1.0f);
        const float tv = std::clamp((point[v] - quad.B) / std::max<float>(quad.H, 1.0f), 0.0f, 1.0f);
        auto corner = [&quad](int i) { return static_cast<float>((quad.Corners >> (2 * i)) & 3u); };
        return glm::mix(glm::mix(corner(0), corner(1), tu), glm::mix(corner(3), corner(2), tu), tv);
    }

    uint64_t FaceTexture(const VoxelMaterial& material, uint8_t face)
    {
        if (face == 2)
            return material.TopTexture != 0 ? material.TopTexture : material.SideTexture;
        if (face == 3)
            return material.BottomTexture != 0 ? material.BottomTexture : material.SideTexture;
        return material.SideTexture;
    }

    glm::vec2 FaceUV(uint8_t face, const glm::vec3& voxel)
    {
        switch (face)
        {
        case 0: return { -voxel.z, -voxel.y }; // +X
        case 1: return { voxel.z, -voxel.y };  // -X
        case 2: return { voxel.x, voxel.z };   // +Y
        case 3: return { voxel.x, -voxel.z };  // -Y
        case 4: return { voxel.x, -voxel.y };  // +Z
        default: return { -voxel.x, -voxel.y }; // -Z
        }
    }

    float VoxelCornerOpenness(const VoxelWorld& world, const glm::vec3& point, uint8_t face, float reach)
    {
        if (reach <= 0.75f)
            return 1.0f;
        static constexpr glm::vec2 Around[12] = { { 0.80010f, 0.33141f }, { 0.33141f, 0.80010f }, { -0.33141f, 0.80010f }, { -0.80010f, 0.33141f },
                                                  { -0.80010f, -0.33141f }, { -0.33141f, -0.80010f }, { 0.33141f, -0.80010f }, { 0.80010f, -0.33141f },
                                                  { 0.35355f, 0.35355f }, { -0.35355f, 0.35355f }, { -0.35355f, -0.35355f }, { 0.35355f, -0.35355f } };
        const int d = face >> 1;
        const float side = (face & 1) != 0 ? -1.0f : 1.0f;
        float open = 0.0f;
        for (int i = 0; i < 12; ++i)
        {
            const float up = i < 8 ? 0.5f : 0.86603f;
            glm::vec3 direction;
            direction[d] = up * side;
            direction[(d + 1) % 3] = Around[i].x;
            direction[(d + 2) % 3] = Around[i].y;
            float rayOpen = 1.0f;
            for (float t = 0.75f; t < reach; t = t * 1.25f + 0.6f)
                if (const MaterialId material = world.GetVoxel(glm::ivec3(glm::floor(point + direction * t))); material != Air && !world.IsClear(material))
                {
                    rayOpen = t / reach;
                    break;
                }
            open += rayOpen * up;
        }
        return open / (8.0f * 0.5f + 4.0f * 0.86603f);
    }

    VoxelPartMesh BuildPartMesh(const std::vector<VoxelQuad>& quads, const VoxelMaterialTable& materials, float voxelSizeWorldUnits,
                                const glm::ivec3& partOriginVoxel, const glm::ivec3& anchorVoxel, const VoxelCornerSet* corners, float cellVoxels,
                                float cornerOcclusion)
    {
        VoxelPartMesh mesh;
        mesh.Quads = static_cast<uint32_t>(quads.size());
        const glm::vec3 offset(partOriginVoxel - anchorVoxel); // whole voxels: exact in float
        // Surface classes: materials with the same roughness, metallic, emission and block texture (of the face) share a submesh (the
        // colour is per vertex; white where a texture replaces it).
        using Key = std::tuple<float, float, glm::vec3, uint64_t, float, float>;
        std::vector<Key> classes;
        ankerl::unordered_dense::map<uint32_t, uint32_t> classOf; // material * 8 + face -> class
        std::vector<glm::vec3> points;
        std::vector<uint32_t> triangles;
        for (const VoxelQuad& quad : quads)
        {
            const VoxelMaterial& m = materials.Get(quad.Material);
            const uint64_t texture = FaceTexture(m, quad.Face);
            auto [found, inserted] = classOf.try_emplace(static_cast<uint32_t>(quad.Material) * 8u + quad.Face, 0u);
            if (inserted)
            {
                const Key key(m.Roughness, m.Metallic, m.Emission * m.EmissionStrength, texture, m.IsClear() ? 1.0f - m.BaseColor.a : 0.0f, m.IsClear() ? m.IOR : 1.5f);
                const auto existing = std::find(classes.begin(), classes.end(), key);
                found->second = static_cast<uint32_t>(existing - classes.begin());
                if (existing == classes.end())
                {
                    classes.push_back(key);
                    VoxelMeshSurface surface;
                    surface.Roughness = std::get<0>(key);
                    surface.Metallic = std::get<1>(key);
                    surface.Emission = std::get<2>(key);
                    surface.Texture = texture;
                    surface.Transparency = std::get<4>(key);
                    surface.IOR = std::get<5>(key);
                    mesh.Surfaces.push_back(std::move(surface));
                }
            }
            VoxelMeshSurface& surface = mesh.Surfaces[found->second];
            const glm::vec3 normal = QuadNormal(quad.Face);
            const glm::vec3 color = texture != 0 ? glm::vec3(1.0f) : glm::vec3(m.BaseColor);
            TriangulateQuad(quad, partOriginVoxel, corners, points, triangles);
            // A plain quad split along the diagonal between its brighter corners: a single dark corner stays in its own triangle instead
            // of shading the whole quad (the other diagonal runs a dark streak across it).
            if (cornerOcclusion > 0.0f && points.size() == 4)
            {
                auto level = [&quad](int i) { return (quad.Corners >> (2 * i)) & 3u; };
                if (level(1) + level(3) > level(0) + level(2))
                    triangles.assign({ 0u, 1u, 3u, 1u, 2u, 3u });
            }
            const uint32_t first = static_cast<uint32_t>(surface.Positions.size());
            for (const glm::vec3& point : points)
            {
                surface.Positions.push_back((point + offset) * voxelSizeWorldUnits);
                surface.Normals.push_back(normal);
                // (alpha: the corner occlusion -- MeshData::VertexColorOcclusion)
                const float occlusion = cornerOcclusion > 0.0f ? 1.0f - cornerOcclusion * (3.0f - QuadCornerLevel(quad, point)) / 3.0f : 1.0f;
                surface.Colors.push_back(glm::vec4(color, occlusion));
                if (texture != 0) // (from the part's corner: a whole number of voxels off the world's, the same texture -- it repeats every voxel)
                    surface.UVs.push_back(FaceUV(quad.Face, point * cellVoxels));
            }
            for (uint32_t index : triangles)
                surface.Indices.push_back(first + index);
        }
        return mesh;
    }

    void BuildCollision(const std::vector<VoxelQuad>& quads, const glm::ivec3& partOriginVoxel, const glm::ivec3& anchorVoxel, const VoxelCornerSet* corners,
                        float voxelSizeWorldUnits, VoxelCollisionMesh& out)
    {
        const glm::vec3 offset(partOriginVoxel - anchorVoxel);
        std::vector<glm::vec3> points;
        std::vector<uint32_t> triangles;
        std::vector<uint32_t> welded;
        for (const VoxelQuad& quad : quads)
        {
            TriangulateQuad(quad, partOriginVoxel, corners, points, triangles);
            welded.resize(points.size());
            for (size_t k = 0; k < points.size(); ++k)
            {
                // Welded by position (half voxels: the fans' centres): an edge two triangles share has the same two indices in both, which
                // Jolt needs to tell the inner edges of a flat floor from real ones (a character slides over them instead of catching).
                const glm::vec3 local = points[k] + offset;
                const glm::ivec3 key(glm::round(local * 2.0f));
                auto [found, inserted] = out.VertexOf.try_emplace(key, static_cast<uint32_t>(out.Positions.size()));
                if (inserted)
                    out.Positions.push_back(local * voxelSizeWorldUnits);
                welded[k] = found->second;
            }
            for (size_t t = 0; t + 2 < triangles.size(); t += 3)
            {
                out.Indices.push_back(welded[triangles[t]]);
                out.Indices.push_back(welded[triangles[t + 1]]);
                out.Indices.push_back(welded[triangles[t + 2]]);
                out.Materials.push_back(quad.Material);
            }
        }
    }
}
