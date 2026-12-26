#include "VoxelBrush.h"

#include "VoxelChunk.h"
#include "VoxelWorld.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace Nox::Voxel
{
    namespace
    {
        constexpr int32_t One = VoxelBrush::FixedOne;

        int32_t ToFixed(double voxels)
        {
            return static_cast<int32_t>(std::llround(voxels * One));
        }

        // A lattice value in [-256, 255] (an integer hash: the same on every machine).
        int32_t LatticeValue(int32_t x, int32_t y, int32_t z, uint32_t seed)
        {
            uint32_t h = seed * 0x9E3779B9u;
            h ^= static_cast<uint32_t>(x) * 0x85EBCA6Bu;
            h = (h << 13) | (h >> 19);
            h ^= static_cast<uint32_t>(y) * 0xC2B2AE35u;
            h = (h << 13) | (h >> 19);
            h ^= static_cast<uint32_t>(z) * 0x27D4EB2Fu;
            h ^= h >> 15;
            h *= 0x2C1B3C6Du;
            h ^= h >> 12;
            h *= 0x297A2D39u;
            h ^= h >> 15;
            return static_cast<int32_t>(h & 511u) - 256;
        }

        int32_t Lerp(int32_t a, int32_t b, int32_t weight) // weight 0 .. 255 of 256
        {
            return a + ((b - a) * weight) / 256;
        }

        // Value noise in [-256, 255] at a voxel: trilinear between lattice points `cell` voxels apart.
        int32_t ValueNoise(const glm::ivec3& voxel, int32_t cell, uint32_t seed)
        {
            const glm::ivec3 c(FloorDiv(voxel.x, cell), FloorDiv(voxel.y, cell), FloorDiv(voxel.z, cell));
            const glm::ivec3 f = voxel - c * cell;
            const int32_t wx = f.x * 256 / cell, wy = f.y * 256 / cell, wz = f.z * 256 / cell;
            auto v = [&](int32_t dx, int32_t dy, int32_t dz) { return LatticeValue(c.x + dx, c.y + dy, c.z + dz, seed); };
            const int32_t x00 = Lerp(v(0, 0, 0), v(1, 0, 0), wx), x10 = Lerp(v(0, 1, 0), v(1, 1, 0), wx);
            const int32_t x01 = Lerp(v(0, 0, 1), v(1, 0, 1), wx), x11 = Lerp(v(0, 1, 1), v(1, 1, 1), wx);
            return Lerp(Lerp(x00, x10, wy), Lerp(x01, x11, wy), wz);
        }

        // splitmix64 of the removed voxel's ordinal (and the brush's seed): the reservoir's choices.
        uint64_t SampleHash(uint64_t n, uint32_t seed)
        {
            uint64_t z = n * 0x9E3779B97F4A7C15ull + seed;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }

        glm::ivec3 ExtentOf(const VoxelBrush& brush)
        {
            switch (brush.Shape)
            {
            case BrushShape::Sphere: return glm::ivec3(brush.HalfExtent.x);
            case BrushShape::Cylinder: return glm::ivec3(brush.HalfExtent.x, brush.HalfExtent.y, brush.HalfExtent.x);
            default: return brush.HalfExtent;
            }
        }
    }

    VoxelBrush VoxelBrush::Sphere(const glm::dvec3& centerVoxels, double radiusVoxels, BrushOperation operation, MaterialId material,
                                  double noiseVoxels, uint32_t seed)
    {
        VoxelBrush brush;
        brush.Shape = BrushShape::Sphere;
        brush.Operation = operation;
        brush.Center = glm::ivec3(ToFixed(centerVoxels.x), ToFixed(centerVoxels.y), ToFixed(centerVoxels.z));
        brush.HalfExtent = glm::ivec3(std::max(ToFixed(radiusVoxels), 0));
        brush.Material = material;
        brush.NoiseAmplitude = std::max(ToFixed(noiseVoxels), 0);
        brush.NoiseSeed = seed;
        return brush;
    }

    VoxelBrush VoxelBrush::Box(const glm::dvec3& centerVoxels, const glm::dvec3& halfExtentVoxels, BrushOperation operation, MaterialId material,
                               double noiseVoxels, uint32_t seed)
    {
        VoxelBrush brush = Sphere(centerVoxels, 0.0, operation, material, noiseVoxels, seed);
        brush.Shape = BrushShape::Box;
        brush.HalfExtent = glm::max(glm::ivec3(ToFixed(halfExtentVoxels.x), ToFixed(halfExtentVoxels.y), ToFixed(halfExtentVoxels.z)), glm::ivec3(0));
        return brush;
    }

    VoxelBrush VoxelBrush::Cylinder(const glm::dvec3& centerVoxels, double radiusVoxels, double halfHeightVoxels, BrushOperation operation,
                                    MaterialId material, double noiseVoxels, uint32_t seed)
    {
        VoxelBrush brush = Sphere(centerVoxels, 0.0, operation, material, noiseVoxels, seed);
        brush.Shape = BrushShape::Cylinder;
        brush.HalfExtent = glm::ivec3(std::max(ToFixed(radiusVoxels), 0), std::max(ToFixed(halfHeightVoxels), 0), 0);
        return brush;
    }

    glm::ivec3 VoxelBrush::MinVoxel() const
    {
        const glm::ivec3 reach = ExtentOf(*this) + glm::ivec3(NoiseAmplitude);
        const glm::ivec3 lo = Center - reach;
        return glm::ivec3(FloorDiv(lo.x, One), FloorDiv(lo.y, One), FloorDiv(lo.z, One));
    }

    glm::ivec3 VoxelBrush::MaxVoxel() const
    {
        const glm::ivec3 reach = ExtentOf(*this) + glm::ivec3(NoiseAmplitude);
        const glm::ivec3 hi = Center + reach;
        return glm::ivec3(FloorDiv(hi.x, One), FloorDiv(hi.y, One), FloorDiv(hi.z, One));
    }

    bool VoxelBrush::Contains(const glm::ivec3& voxel) const
    {
        return ContainsPoint(voxel * One + glm::ivec3(One / 2));
    }

    bool VoxelBrush::ContainsPoint(const glm::ivec3& pointFixed) const
    {
        // The point relative to the brush's centre, in fixed point; the noise of the voxel it is in.
        const glm::ivec3 voxel(FloorDiv(pointFixed.x, One), FloorDiv(pointFixed.y, One), FloorDiv(pointFixed.z, One));
        const glm::ivec3 d = pointFixed - Center;
        int32_t offset = 0;
        if (NoiseAmplitude > 0)
        {
            // Lattice cells about half the brush's size (2 to 16 voxels): a few bumps around it, like a dug hole.
            const int32_t size = std::max({ HalfExtent.x, HalfExtent.y, HalfExtent.z }) / One;
            const int32_t cell = std::clamp(size / 2, 2, 16);
            offset = static_cast<int32_t>((static_cast<int64_t>(ValueNoise(voxel, cell, NoiseSeed)) * NoiseAmplitude) / 256);
        }
        auto sq = [](int32_t v) { return static_cast<int64_t>(v) * v; };
        switch (Shape)
        {
        case BrushShape::Sphere:
        {
            const int64_t r = static_cast<int64_t>(HalfExtent.x) + offset;
            return r > 0 && sq(d.x) + sq(d.y) + sq(d.z) <= r * r;
        }
        case BrushShape::Cylinder:
        {
            const int64_t r = static_cast<int64_t>(HalfExtent.x) + offset;
            const int64_t h = static_cast<int64_t>(HalfExtent.y) + offset;
            return r > 0 && h > 0 && sq(d.x) + sq(d.z) <= r * r && std::abs(static_cast<int64_t>(d.y)) <= h;
        }
        default:
        {
            const glm::ivec3 h = HalfExtent + glm::ivec3(offset);
            return h.x > 0 && h.y > 0 && h.z > 0 && std::abs(d.x) <= h.x && std::abs(d.y) <= h.y && std::abs(d.z) <= h.z;
        }
        }
    }

    BrushResult ApplyBrush(VoxelWorld& world, const VoxelBrush& brush, const std::function<bool(const glm::ivec3& chunk)>& mayLoad,
                           const std::function<bool(const glm::ivec3& chunk)>& only)
    {
        BrushResult result;
        uint64_t removedCount = 0;
        const glm::ivec3 lo = brush.MinVoxel(), hi = brush.MaxVoxel();
        const glm::ivec3 chunkLo = ChunkOf(lo), chunkHi = ChunkOf(hi);
        std::map<MaterialId, uint32_t> removed;
        for (int32_t cz = chunkLo.z; cz <= chunkHi.z; ++cz)
            for (int32_t cy = chunkLo.y; cy <= chunkHi.y; ++cy)
                for (int32_t cx = chunkLo.x; cx <= chunkHi.x; ++cx)
                {
                    const glm::ivec3 chunkPos(cx, cy, cz);
                    if (only && !only(chunkPos))
                        continue;
                    VoxelChunk* chunk = world.Find(chunkPos);
                    if (!chunk)
                    {
                        // Not loaded: what is there is what the generator makes (nothing without one) -- loaded first, so digging finds
                        // the rock and building has a chunk to build in.
                        const bool useful = brush.Operation == BrushOperation::Add || world.Generator() != nullptr;
                        if (!useful || (mayLoad && !mayLoad(chunkPos)))
                            continue;
                        chunk = world.Load(chunkPos);
                        if (!chunk)
                            continue; // outside the vertical limits
                        result.LoadedChunks.push_back(chunkPos);
                    }
                    const glm::ivec3 base = chunkPos * ChunkSize;
                    const glm::ivec3 from = glm::max(lo, base) - base, to = glm::min(hi, base + glm::ivec3(ChunkSize - 1)) - base;
                    uint64_t changed = 0;
                    for (int32_t z = from.z; z <= to.z; ++z)
                        for (int32_t y = from.y; y <= to.y; ++y)
                            for (int32_t x = from.x; x <= to.x; ++x)
                            {
                                if (!brush.Contains(base + glm::ivec3(x, y, z)))
                                    continue;
                                const MaterialId current = chunk->Get(x, y, z);
                                switch (brush.Operation)
                                {
                                case BrushOperation::Subtract:
                                {
                                    if (current == Air)
                                        continue;
                                    ++removed[current];
                                    chunk->Set(x, y, z, Air);
                                    // Reservoir sampling: the n-th removed voxel replaces a kept one with probability capacity / n.
                                    ++removedCount;
                                    const glm::ivec3 voxel = base + glm::ivec3(x, y, z);
                                    if (result.RemovedSamples.size() < BrushResult::MaxRemovedSamples)
                                        result.RemovedSamples.emplace_back(voxel, current);
                                    else if (const uint64_t pick = SampleHash(removedCount, brush.NoiseSeed) % removedCount;
                                             pick < BrushResult::MaxRemovedSamples)
                                        result.RemovedSamples[pick] = { voxel, current };
                                    break;
                                }
                                case BrushOperation::Add:
                                    if (current != Air || brush.Material == Air)
                                        continue;
                                    chunk->Set(x, y, z, brush.Material);
                                    break;
                                case BrushOperation::Paint:
                                    if (current == Air || current == brush.Material || brush.Material == Air)
                                        continue;
                                    chunk->Set(x, y, z, brush.Material);
                                    break;
                                }
                                ++changed;
                            }
                    if (changed > 0)
                    {
                        result.ChangedVoxels += changed;
                        result.ChangedChunks.push_back(chunkPos);
                    }
                }
        std::sort(result.ChangedChunks.begin(), result.ChangedChunks.end(), [](const glm::ivec3& a, const glm::ivec3& b)
        {
            return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x);
        });
        result.Removed.assign(removed.begin(), removed.end());
        return result;
    }
}
