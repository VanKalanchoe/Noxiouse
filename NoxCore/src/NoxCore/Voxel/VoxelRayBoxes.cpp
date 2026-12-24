#include "VoxelRayBoxes.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace Nox::Voxel::Gpu
{
    namespace
    {
        constexpr float BoxMargin = 1e-3f;    // voxels
        constexpr float StartNudge = 1e-3f;   // voxels: VoxelRays.slang, a ray that starts on a face
        constexpr float Infinity = 3.0e38f;

        glm::vec3 Inverse(const glm::vec3& d)
        {
            return { 1.0f / (d.x != 0.0f ? d.x : 1e-30f), 1.0f / (d.y != 0.0f ? d.y : 1e-30f), 1.0f / (d.z != 0.0f ? d.z : 1e-30f) };
        }

        bool Solid(const PackedWorld& world, uint32_t entry, const glm::ivec3& cell)
        {
            if ((entry & EntryUniform) != 0u)
                return true;
            const uint32_t bit = static_cast<uint32_t>(cell.y * 8 + cell.x);
            return ((world.Pool[(entry & EntryPayload) + static_cast<uint32_t>(cell.z) * 2u + (bit >> 5)] >> (bit & 31u)) & 1u) != 0u;
        }

        // A level's cell (in that level's cells, absolute) solid: voxel_occupied_lod.
        bool Occupied(const PackedWorld& world, const glm::ivec3& cell, uint32_t lod)
        {
            const glm::ivec3 chunk = (cell << static_cast<int>(lod)) >> 6;
            const glm::ivec3 g = chunk - world.GridMin;
            if (glm::any(glm::lessThan(g, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(g, world.GridSize)))
                return false;
            const uint32_t slot = world.Grid[static_cast<size_t>(g.x) + static_cast<size_t>(world.GridSize.x) * (static_cast<size_t>(g.y) + static_cast<size_t>(world.GridSize.y) * static_cast<size_t>(g.z))];
            if (slot == NoChunk || slot >= world.Chunks.size())
                return false;
            const glm::ivec3 local = cell - chunk * (64 >> static_cast<int>(lod));
            const uint32_t entry = world.BrickTable[static_cast<size_t>(slot) * BrickTableStride + LodBrickIndex(lod, local >> 3)];
            return entry != EntryEmpty && Solid(world, entry, local & 7);
        }
    }

    uint32_t AppendRayBoxes(const PackedWorld& world, uint32_t slot, uint32_t lod, std::span<const uint16_t> surfaceBricks, std::vector<RayBox>& boxes,
                            std::vector<uint32_t>& entries)
    {
        uint32_t count = 0;
        const float cellSize = static_cast<float>(1u << lod);
        for (const uint16_t brick : surfaceBricks)
        {
            if (BrickLod(brick) != lod)
                continue;
            const uint32_t entry = world.BrickTable[static_cast<size_t>(slot) * BrickTableStride + brick];
            if (entry == EntryEmpty)
                continue;
            glm::ivec3 low(0), high(7);
            if ((entry & EntryUniform) == 0u)
            {
                const uint32_t* words = world.Pool.data() + (entry & EntryPayload);
                uint64_t rows = 0; // the slices over each other: bit y * 8 + x
                low.z = 8;
                high.z = -1;
                for (int z = 0; z < 8; ++z)
                {
                    const uint64_t slice = static_cast<uint64_t>(words[z * 2]) | (static_cast<uint64_t>(words[z * 2 + 1]) << 32);
                    if (slice == 0)
                        continue;
                    rows |= slice;
                    low.z = std::min(low.z, z);
                    high.z = z;
                }
                if (rows == 0)
                    continue;
                low.y = std::countr_zero(rows) / 8;
                high.y = 7 - std::countl_zero(rows) / 8;
                uint64_t columns = rows | (rows >> 32);
                columns |= columns >> 16;
                columns |= columns >> 8;
                const uint8_t line = static_cast<uint8_t>(columns);
                low.x = std::countr_zero(line);
                high.x = 7 - std::countl_zero(line);
            }
            const glm::vec3 base(BrickOrigin(brick));
            boxes.push_back({ base + glm::vec3(low) * cellSize - BoxMargin, base + glm::vec3(high + 1) * cellSize + BoxMargin });
            entries.push_back(SurfaceEntry(slot, brick));
            ++count;
        }
        return count;
    }

    bool RayMeetsBox(const RayBox& box, const glm::vec3& origin, const glm::vec3& direction, float minT, float maxT)
    {
        const glm::vec3 inverse = Inverse(direction);
        const glm::vec3 t0 = (box.Min - origin) * inverse, t1 = (box.Max - origin) * inverse;
        const glm::vec3 near = glm::min(t0, t1), far = glm::max(t0, t1);
        return std::max({ near.x, near.y, near.z, minT }) <= std::min({ far.x, far.y, far.z, maxT });
    }

    RayBoxHit TraceRayBox(const PackedWorld& world, uint32_t surfaceEntry, const glm::vec3& o, const glm::vec3& d, float minT, float maxT, bool sides)
    {
        const uint32_t slot = SurfaceSlot(surfaceEntry), brick = SurfaceBrick(surfaceEntry);
        const uint32_t entry = world.BrickTable[static_cast<size_t>(slot) * BrickTableStride + brick];
        if (entry == EntryEmpty)
            return {};
        const uint32_t lod = BrickLod(brick);
        const glm::ivec3 base = BrickOrigin(brick);
        const float extent = static_cast<float>(BrickExtent(brick)), size = static_cast<float>(1u << lod);
        const glm::vec3 inverse = Inverse(d);
        const glm::vec3 t0 = (glm::vec3(base) - o) * inverse, t1 = (glm::vec3(base) + extent - o) * inverse;
        const glm::vec3 near = glm::min(t0, t1), far = glm::max(t0, t1);
        const int entered = near.x >= near.y ? (near.x >= near.z ? 0 : 2) : (near.y >= near.z ? 1 : 2);
        const float enter = near[entered], exit = std::min({ far.x, far.y, far.z });
        if (enter > exit || exit < minT || enter > maxT)
            return {};
        const bool startsHere = enter < 0.0f;

        float t = startsHere ? 0.0f : enter;
        int32_t face = startsHere ? -1 : entered * 2 + (d[entered] > 0.0f ? 1 : 0);
        glm::ivec3 cell(0);
        glm::vec3 next(Infinity);
        const glm::vec3 p = startsHere ? o + glm::sign(d) * StartNudge : o + d * t; // (a rounding error behind the face it starts on: the cell it goes into)
        for (int a = 0; a < 3; ++a)
        {
            int k = static_cast<int>(std::floor((p[a] - static_cast<float>(base[a])) / size));
            if (!startsHere && a == entered)
                k = d[a] > 0.0f ? 0 : 7;
            cell[a] = std::clamp(k, 0, 7);
            if (d[a] != 0.0f)
                next[a] = (static_cast<float>(base[a]) + static_cast<float>(cell[a] + (d[a] > 0.0f ? 1 : 0)) * size - o[a]) * inverse[a];
        }
        const glm::ivec3 first = ((world.Chunks[slot].Chunk * 64 + base) >> static_cast<int>(lod));
        bool buried = false;
        if (sides && Solid(world, entry, cell))
        {
            buried = startsHere;
            if (!startsHere)
            {
                glm::ivec3 before = first + cell;
                before[face >> 1] += (face & 1) != 0 ? -1 : 1;
                buried = Occupied(world, before, lod);
            }
        }
        for (int steps = 0; steps < 24; ++steps)
        {
            if (!buried && face >= 0 && t >= minT && Solid(world, entry, cell))
                return t < maxT ? RayBoxHit{ true, false, base + cell * static_cast<int>(size), face, t } : RayBoxHit{};
            if (t >= maxT)
                return {};
            const glm::ivec3 from = cell;
            const int axis = next.x <= next.y ? (next.x <= next.z ? 0 : 2) : (next.y <= next.z ? 1 : 2);
            t = next[axis];
            cell[axis] += d[axis] > 0.0f ? 1 : -1;
            next[axis] += size * std::abs(inverse[axis]);
            face = axis * 2 + (d[axis] > 0.0f ? 1 : 0);
            const bool inBrick = cell[axis] >= 0 && cell[axis] <= 7;
            if (buried)
            {
                const bool out = inBrick ? !Solid(world, entry, cell) : !Occupied(world, first + cell, lod);
                if (out && t >= minT)
                    return t < maxT ? RayBoxHit{ true, true, base + from * static_cast<int>(size), face ^ 1, t } : RayBoxHit{};
                if (out)
                    buried = false;
            }
            if (!inBrick)
                return {};
        }
        return {};
    }
}
