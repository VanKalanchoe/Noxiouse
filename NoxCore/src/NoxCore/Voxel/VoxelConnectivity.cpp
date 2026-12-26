#include "VoxelConnectivity.h"
#include "VoxelGpuData.h"

#include <ankerl/unordered_dense.h>

#include <algorithm>
#include <cstring>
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

        constexpr glm::ivec3 FaceSteps[6] = { { 0, 1, 0 }, { 1, 0, 0 }, { -1, 0, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, -1, 0 } };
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
        // Down first, then sideways, up last (the last pushed is walked first): what stands on the ground is proved attached after about as
        // many voxels as lie between it and the world's bottom, whatever MaxVoxels is; only a loose group is walked as a whole.
        std::vector<glm::ivec3> frontier;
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
                        const glm::ivec3 v = frontier.back();
                        frontier.pop_back();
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

    std::shared_ptr<VoxelWorld> MakePieceWorld(const std::vector<glm::ivec3>& voxels, const std::vector<MaterialId>& materials,
                                               const VoxelWorldSettings& settings)
    {
        auto piece = std::make_shared<VoxelWorld>(settings);
        if (voxels.empty())
            return piece;
        glm::ivec3 hi(0);
        for (const glm::ivec3& v : voxels)
            hi = glm::max(hi, v);
        piece->LoadRegion(glm::ivec3(0), ChunkOf(hi));
        for (size_t i = 0; i < voxels.size(); ++i)
            piece->SetVoxel(voxels[i], i < materials.size() ? materials[i] : MaterialId(1));
        return piece;
    }

    void PieceVoxels(const VoxelWorld& piece, std::vector<glm::ivec3>& voxels, std::vector<MaterialId>* materials)
    {
        voxels.clear();
        if (materials)
            materials->clear();
        std::vector<glm::ivec3> chunks;
        piece.ForEachChunk([&chunks](const glm::ivec3& chunk, const VoxelChunk& data) { if (!data.IsEmpty()) chunks.push_back(chunk); });
        std::sort(chunks.begin(), chunks.end(), [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x); });
        for (const glm::ivec3& chunk : chunks)
        {
            const VoxelChunk* data = piece.Find(chunk);
            for (int32_t z = 0; z < ChunkSize; ++z)
                for (int32_t y = 0; y < ChunkSize; ++y)
                    for (int32_t x = 0; x < ChunkSize; ++x)
                        if (const MaterialId m = data->Get(x, y, z); m != Air)
                        {
                            voxels.push_back(chunk * ChunkSize + glm::ivec3(x, y, z));
                            if (materials)
                                materials->push_back(m);
                        }
        }
    }

    PieceDigResult DigPiece(VoxelWorld& piece, const VoxelBrush& brush, const glm::dmat4& localToWorld)
    {
        PieceDigResult result;
        if (brush.Operation != BrushOperation::Subtract)
            return result; // (pieces are dug, not built on or painted)
        // The brush's box in local voxels (its corners mapped back): only the voxels there are tested.
        const glm::dmat4 worldToLocal = glm::inverse(localToWorld);
        const glm::dvec3 lo(brush.MinVoxel()), hi(glm::dvec3(brush.MaxVoxel()) + glm::dvec3(1.0));
        glm::dvec3 localLo(1e18), localHi(-1e18);
        for (int corner = 0; corner < 8; ++corner)
        {
            const glm::dvec3 p((corner & 1) ? hi.x : lo.x, (corner & 2) ? hi.y : lo.y, (corner & 4) ? hi.z : lo.z);
            const glm::dvec3 l(worldToLocal * glm::dvec4(p, 1.0));
            localLo = glm::min(localLo, l);
            localHi = glm::max(localHi, l);
        }
        const glm::ivec3 from = glm::max(glm::ivec3(glm::floor(localLo)), glm::ivec3(0));
        const glm::ivec3 to(glm::floor(localHi));
        std::vector<std::pair<MaterialId, uint32_t>> counts;
        for (int32_t z = from.z; z <= to.z; ++z)
            for (int32_t y = from.y; y <= to.y; ++y)
                for (int32_t x = from.x; x <= to.x; ++x)
                {
                    const glm::ivec3 local(x, y, z);
                    if (!piece.Find(ChunkOf(local)))
                        continue;
                    const MaterialId material = piece.GetVoxel(local);
                    if (material == Air)
                        continue;
                    const glm::dvec3 world(localToWorld * glm::dvec4(glm::dvec3(local) + glm::dvec3(0.5), 1.0));
                    const glm::ivec3 fixed(glm::round(world * static_cast<double>(VoxelBrush::FixedOne)));
                    if (!brush.ContainsPoint(fixed))
                        continue;
                    piece.SetVoxel(local, Air);
                    ++result.Removed;
                    auto found = std::find_if(counts.begin(), counts.end(), [material](const auto& c) { return c.first == material; });
                    if (found == counts.end())
                        counts.emplace_back(material, 1u);
                    else
                        ++found->second;
                    if (result.Samples.size() < BrushResult::MaxRemovedSamples)
                        result.Samples.emplace_back(glm::ivec3(glm::floor(world)), material);
                }
        std::sort(counts.begin(), counts.end());
        result.RemovedByMaterial = std::move(counts);
        return result;
    }

    std::vector<std::vector<glm::ivec3>> ConnectedGroups(const VoxelWorld& piece)
    {
        std::vector<glm::ivec3> voxels;
        PieceVoxels(piece, voxels);
        ankerl::unordered_dense::set<uint64_t> seen;
        std::vector<std::vector<glm::ivec3>> groups;
        std::deque<glm::ivec3> frontier;
        for (const glm::ivec3& start : voxels)
        {
            if (!seen.insert(VoxelKey(start)).second)
                continue;
            std::vector<glm::ivec3> group;
            frontier.assign(1, start);
            while (!frontier.empty())
            {
                const glm::ivec3 v = frontier.front();
                frontier.pop_front();
                group.push_back(v);
                for (const glm::ivec3& step : FaceSteps)
                {
                    const glm::ivec3 n = v + step;
                    if (glm::any(glm::lessThan(n, glm::ivec3(0))) || !piece.Find(ChunkOf(n)) || piece.GetVoxel(n) == Air)
                        continue;
                    if (seen.insert(VoxelKey(n)).second)
                        frontier.push_back(n);
                }
            }
            groups.push_back(std::move(group));
        }
        std::stable_sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) { return a.size() > b.size(); });
        return groups;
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

    PieceRayHit RaycastPiece(const VoxelWorld& piece, const glm::dmat4& localToWorld, const glm::dvec3& origin, const glm::dvec3& direction,
                             double maxDistance)
    {
        PieceRayHit result;
        if (glm::length(direction) < 1e-9 || maxDistance <= 0.0)
            return result;
        // The ray in the piece's voxels (lengths stay: no scale), walked voxel by voxel as the world's is.
        const glm::dmat4 worldToLocal = glm::inverse(localToWorld);
        const glm::dvec3 unit = glm::normalize(direction);
        const glm::dvec3 start(worldToLocal * glm::dvec4(origin, 1.0));
        const glm::dvec3 localDirection = glm::normalize(glm::dvec3(worldToLocal * glm::dvec4(unit, 0.0)));
        const glm::dvec3 cell = glm::floor(start);
        const Gpu::Hit hit = Gpu::TraceReference(piece, glm::ivec3(cell), glm::vec3(start - cell), glm::vec3(localDirection), static_cast<float>(maxDistance));
        if (!hit.Found)
            return result;
        static constexpr glm::dvec3 normals[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        const glm::dvec3 localNormal = hit.Face >= 0 && hit.Face < 6 ? normals[hit.Face] : -localDirection;
        result.Found = true;
        result.Distance = static_cast<double>(hit.T);
        result.Normal = glm::normalize(glm::dvec3(localToWorld * glm::dvec4(localNormal, 0.0)));
        result.VoxelCenter = glm::dvec3(localToWorld * glm::dvec4(glm::dvec3(hit.Voxel) + glm::dvec3(0.5), 1.0));
        result.Voxel = hit.Voxel;
        result.Material = piece.GetVoxel(hit.Voxel);
        return result;
    }

    uint64_t PieceKey(const LoosePiece& piece)
    {
        uint64_t hash = 14695981039346656037ull; // FNV-1a over each voxel and its material
        auto mix = [&hash](uint32_t value)
        {
            for (int b = 0; b < 4; ++b)
            {
                hash ^= (value >> (b * 8)) & 0xffu;
                hash *= 1099511628211ull;
            }
        };
        for (size_t i = 0; i < piece.Voxels.size(); ++i)
        {
            mix(static_cast<uint32_t>(piece.Voxels[i].x));
            mix(static_cast<uint32_t>(piece.Voxels[i].y));
            mix(static_cast<uint32_t>(piece.Voxels[i].z));
            mix(i < piece.Materials.size() ? piece.Materials[i] : 0u);
        }
        return hash == 0 ? 1 : hash; // (0: no key)
    }

    namespace
    {
        constexpr uint8_t PieceFormat = 1;
        constexpr uint32_t MaxPieceChunks = 4096;

        template <typename T> void Put(std::vector<uint8_t>& out, const T& value)
        {
            const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
            out.insert(out.end(), bytes, bytes + sizeof(T)); // (little-endian machines only, as the rest of the voxel formats)
        }
        template <typename T> bool Get(std::span<const uint8_t> data, size_t& at, T& value)
        {
            if (at + sizeof(T) > data.size())
                return false;
            std::memcpy(&value, data.data() + at, sizeof(T));
            at += sizeof(T);
            return true;
        }
    }

    std::vector<uint8_t> EncodePiece(const VoxelWorld& piece, uint64_t key, const glm::dvec3& center)
    {
        std::vector<std::pair<glm::ivec3, const VoxelChunk*>> chunks;
        piece.ForEachChunk([&chunks](const glm::ivec3& chunk, const VoxelChunk& data) { if (!data.IsEmpty()) chunks.emplace_back(chunk, &data); });
        std::sort(chunks.begin(), chunks.end(), [](const auto& a, const auto& b) { return std::tie(a.first.y, a.first.z, a.first.x) < std::tie(b.first.y, b.first.z, b.first.x); });
        std::vector<uint8_t> out;
        Put(out, PieceFormat);
        Put(out, key);
        Put(out, center.x);
        Put(out, center.y);
        Put(out, center.z);
        Put(out, static_cast<uint32_t>(chunks.size()));
        for (const auto& [chunk, data] : chunks)
        {
            const std::vector<uint8_t> encoded = data->Encode();
            Put(out, chunk.x);
            Put(out, chunk.y);
            Put(out, chunk.z);
            Put(out, static_cast<uint32_t>(encoded.size()));
            out.insert(out.end(), encoded.begin(), encoded.end());
        }
        return out;
    }

    bool DecodePiece(std::span<const uint8_t> data, const VoxelWorldSettings& settings, std::shared_ptr<VoxelWorld>& piece, uint64_t& key,
                     glm::dvec3& center, std::string& error)
    {
        size_t at = 0;
        uint8_t format = 0;
        uint32_t count = 0;
        if (!Get(data, at, format) || format != PieceFormat || !Get(data, at, key) || !Get(data, at, center.x) || !Get(data, at, center.y) ||
            !Get(data, at, center.z) || !Get(data, at, count) || count > MaxPieceChunks)
        {
            error = "not a voxel piece (format or header)";
            return false;
        }
        auto grid = std::make_shared<VoxelWorld>(settings);
        for (uint32_t i = 0; i < count; ++i)
        {
            glm::ivec3 chunk;
            uint32_t size = 0;
            if (!Get(data, at, chunk.x) || !Get(data, at, chunk.y) || !Get(data, at, chunk.z) || !Get(data, at, size) || at + size > data.size())
            {
                error = "a chunk cut short";
                return false;
            }
            auto decoded = std::make_unique<VoxelChunk>();
            if (!VoxelChunk::Decode(data.subspan(at, size), *decoded, error) || !grid->Insert(chunk, std::move(decoded)))
            {
                if (error.empty())
                    error = "a chunk outside the vertical limits";
                return false;
            }
            at += size;
        }
        if (at != data.size())
        {
            error = "bytes after the last chunk";
            return false;
        }
        piece = std::move(grid);
        return true;
    }

    std::vector<std::pair<glm::ivec3, MaterialId>> PieceToWorldVoxels(const VoxelWorld& piece, const glm::dmat4& localToWorld)
    {
        std::vector<std::pair<glm::ivec3, MaterialId>> out;
        std::vector<glm::ivec3> voxels;
        PieceVoxels(piece, voxels);
        if (voxels.empty())
            return out;
        glm::ivec3 lo = voxels.front(), hi = voxels.front();
        for (const glm::ivec3& v : voxels)
        {
            lo = glm::min(lo, v);
            hi = glm::max(hi, v);
        }
        // The piece's box turned into the world: the world voxels to test.
        glm::dvec3 worldLo(1e18), worldHi(-1e18);
        for (int corner = 0; corner < 8; ++corner)
        {
            const glm::dvec3 p((corner & 1) ? hi.x + 1 : lo.x, (corner & 2) ? hi.y + 1 : lo.y, (corner & 4) ? hi.z + 1 : lo.z);
            const glm::dvec3 w(localToWorld * glm::dvec4(p, 1.0));
            worldLo = glm::min(worldLo, w);
            worldHi = glm::max(worldHi, w);
        }
        const glm::dmat4 worldToLocal = glm::inverse(localToWorld);
        const glm::ivec3 from(glm::floor(worldLo)), to(glm::floor(worldHi));
        for (int32_t y = from.y; y <= to.y; ++y)
            for (int32_t z = from.z; z <= to.z; ++z)
                for (int32_t x = from.x; x <= to.x; ++x)
                {
                    const glm::dvec3 local(worldToLocal * glm::dvec4(glm::dvec3(x, y, z) + glm::dvec3(0.5), 1.0));
                    const glm::ivec3 cell(glm::floor(local + glm::dvec3(1e-9))); // (a centre exactly on a face: the cell above it, every time)
                    if (glm::any(glm::lessThan(cell, lo)) || glm::any(glm::greaterThan(cell, hi)))
                        continue;
                    const MaterialId material = piece.GetVoxel(cell);
                    if (material != Air)
                        out.emplace_back(glm::ivec3(x, y, z), material);
                }
        return out;
    }
}
