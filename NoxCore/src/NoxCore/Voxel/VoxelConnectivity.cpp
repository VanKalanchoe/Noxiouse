#include "VoxelConnectivity.h"

#include <ankerl/unordered_dense.h>

#include <algorithm>
#include <deque>

namespace Nox::Voxel
{
    namespace
    {
        // A world voxel as one key (21 bits an axis, offset: +-1 million voxels).
        uint64_t VoxelKey(const glm::ivec3& v)
        {
            constexpr int64_t offset = 1 << 20;
            return (static_cast<uint64_t>(v.x + offset) & 0x1FFFFFu) | ((static_cast<uint64_t>(v.y + offset) & 0x1FFFFFu) << 21) |
                   ((static_cast<uint64_t>(v.z + offset) & 0x1FFFFFu) << 42);
        }

        constexpr glm::ivec3 FaceSteps[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    }

    std::vector<LoosePiece> FindLoosePieces(const VoxelWorld& world, const glm::ivec3& editMin, const glm::ivec3& editMax, const LoosePieceLimits& limits)
    {
        std::vector<LoosePiece> pieces;
        const glm::ivec3 reachMin = editMin - glm::ivec3(limits.MaxReach), reachMax = editMax + glm::ivec3(limits.MaxReach);
        const int32_t bottom = world.MinChunkY() * ChunkSize;
        // Voxels met so far: 1 attached (a flood from them reached the ground), 2 in a loose piece, 3 in the flood running now.
        ankerl::unordered_dense::map<uint64_t, uint8_t> state;
        // The voxel's material, and whether it is known (its chunk loaded); a chunk not loaded counts as solid and attached.
        const VoxelChunk* cached = nullptr;
        glm::ivec3 cachedChunk(INT32_MIN);
        auto sample = [&](const glm::ivec3& v, bool& known) -> MaterialId
        {
            const glm::ivec3 chunk = ChunkOf(v);
            if (chunk != cachedChunk)
            {
                cachedChunk = chunk;
                cached = world.Find(chunk);
            }
            known = cached != nullptr;
            if (!cached)
                return Air;
            const glm::ivec3 local = LocalOf(v);
            return cached->Get(local.x, local.y, local.z);
        };

        std::vector<glm::ivec3> group;
        std::vector<MaterialId> groupMaterials;
        std::deque<glm::ivec3> frontier;
        const glm::ivec3 seedMin = editMin - glm::ivec3(1), seedMax = editMax + glm::ivec3(1);
        for (int32_t y = seedMin.y; y <= seedMax.y; ++y)
            for (int32_t z = seedMin.z; z <= seedMax.z; ++z)
                for (int32_t x = seedMin.x; x <= seedMax.x; ++x)
                {
                    const glm::ivec3 seed(x, y, z);
                    bool known = false;
                    const MaterialId seedMaterial = sample(seed, known);
                    if (!known || seedMaterial == Air || state.contains(VoxelKey(seed)))
                        continue;
                    // A flood from it, until it proves attached or runs out.
                    group.clear();
                    groupMaterials.clear();
                    frontier.clear();
                    frontier.push_back(seed);
                    state[VoxelKey(seed)] = 3;
                    bool attached = false;
                    while (!frontier.empty())
                    {
                        const glm::ivec3 v = frontier.front();
                        frontier.pop_front();
                        bool vKnown = false;
                        group.push_back(v);
                        groupMaterials.push_back(sample(v, vKnown));
                        if (group.size() > limits.MaxVoxels || v.y <= bottom || glm::any(glm::lessThan(v, reachMin)) || glm::any(glm::greaterThan(v, reachMax)))
                        {
                            attached = true;
                            break;
                        }
                        for (const glm::ivec3& step : FaceSteps)
                        {
                            const glm::ivec3 n = v + step;
                            const uint64_t key = VoxelKey(n);
                            if (const auto found = state.find(key); found != state.end())
                            {
                                if (found->second == 1)
                                {
                                    attached = true; // (joins a group known to be attached)
                                    break;
                                }
                                continue; // (this flood's own)
                            }
                            bool nKnown = false;
                            const MaterialId material = sample(n, nKnown);
                            if (!nKnown)
                            {
                                attached = true; // (a chunk not loaded: what lies there is not known -- the ground, as far as this goes)
                                break;
                            }
                            if (material == Air)
                                continue;
                            state[key] = 3;
                            frontier.push_back(n);
                        }
                        if (attached)
                            break;
                    }
                    if (attached)
                    {
                        // Everything this flood met is attached: a later flood that touches it is too (without walking it again).
                        for (const glm::ivec3& v : group)
                            state[VoxelKey(v)] = 1;
                        for (const glm::ivec3& v : frontier)
                            state[VoxelKey(v)] = 1;
                        continue;
                    }
                    for (const glm::ivec3& v : group)
                        state[VoxelKey(v)] = 2;
                    LoosePiece piece;
                    piece.Voxels = group;
                    piece.Materials = groupMaterials;
                    piece.Min = piece.Max = group.front();
                    for (const glm::ivec3& v : group)
                    {
                        piece.Min = glm::min(piece.Min, v);
                        piece.Max = glm::max(piece.Max, v);
                    }
                    pieces.push_back(std::move(piece));
                }
        return pieces;
    }

    std::vector<VoxelBox> MergeIntoBoxes(const std::vector<glm::ivec3>& voxels)
    {
        std::vector<VoxelBox> boxes;
        if (voxels.empty())
            return boxes;
        glm::ivec3 lo = voxels.front(), hi = voxels.front();
        for (const glm::ivec3& v : voxels)
        {
            lo = glm::min(lo, v);
            hi = glm::max(hi, v);
        }
        const glm::ivec3 size = hi - lo + 1;
        std::vector<uint8_t> solid(static_cast<size_t>(size.x) * size.y * size.z, 0);
        auto at = [&](int32_t x, int32_t y, int32_t z) -> uint8_t& { return solid[static_cast<size_t>(x) + static_cast<size_t>(size.x) * (static_cast<size_t>(y) + static_cast<size_t>(size.y) * static_cast<size_t>(z))]; };
        for (const glm::ivec3& v : voxels)
            at(v.x - lo.x, v.y - lo.y, v.z - lo.z) = 1;
        for (int32_t y = 0; y < size.y; ++y)
            for (int32_t z = 0; z < size.z; ++z)
                for (int32_t x = 0; x < size.x; ++x)
                {
                    if (!at(x, y, z))
                        continue;
                    int32_t x1 = x;
                    while (x1 + 1 < size.x && at(x1 + 1, y, z))
                        ++x1;
                    auto rowFull = [&](int32_t yy, int32_t zz)
                    {
                        for (int32_t xx = x; xx <= x1; ++xx)
                            if (!at(xx, yy, zz))
                                return false;
                        return true;
                    };
                    int32_t z1 = z;
                    while (z1 + 1 < size.z && rowFull(y, z1 + 1))
                        ++z1;
                    int32_t y1 = y;
                    auto layerFull = [&](int32_t yy)
                    {
                        for (int32_t zz = z; zz <= z1; ++zz)
                            if (!rowFull(yy, zz))
                                return false;
                        return true;
                    };
                    while (y1 + 1 < size.y && layerFull(y1 + 1))
                        ++y1;
                    for (int32_t yy = y; yy <= y1; ++yy)
                        for (int32_t zz = z; zz <= z1; ++zz)
                            for (int32_t xx = x; xx <= x1; ++xx)
                                at(xx, yy, zz) = 0;
                    boxes.push_back({ lo + glm::ivec3(x, y, z), lo + glm::ivec3(x1, y1, z1) });
                }
        return boxes;
    }
}
