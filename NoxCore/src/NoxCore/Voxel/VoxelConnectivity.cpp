#include "VoxelConnectivity.h"
#include "VoxelGpuData.h"

#include <ankerl/unordered_dense.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <iterator>
#include <memory>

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

        // The 26 voxels around one, the faces first: leaves hold together across edges and corners too (the rim of a crown is full of
        // leaves that touch the next one there only).
        constexpr std::array<glm::ivec3, 26> AllSteps = []()
        {
            std::array<glm::ivec3, 26> steps{};
            int n = 0;
            for (const glm::ivec3& face : FaceSteps)
                steps[n++] = face;
            for (int y = -1; y <= 1; ++y)
                for (int z = -1; z <= 1; ++z)
                    for (int x = -1; x <= 1; ++x)
                        if ((x != 0) + (y != 0) + (z != 0) > 1)
                            steps[n++] = glm::ivec3(x, y, z);
            return steps;
        }();

        // A number for each voxel of the world, 0 until set: blocks of 32^3 made as they are needed. A crown and its neighbours are a
        // hundred thousand leaves with 26 voxels around each: a hash lookup for every one took most of the search.
        class VoxelMarks
        {
        public:
            uint32_t& At(const glm::ivec3& v)
            {
                const glm::ivec3 block(v.x >> 5, v.y >> 5, v.z >> 5);
                if (!m_Block || block != m_At)
                {
                    std::unique_ptr<Block>& found = m_Blocks[VoxelKey(block)];
                    if (!found)
                        found = std::make_unique<Block>();
                    m_Block = found.get();
                    m_At = block;
                }
                return (*m_Block)[static_cast<size_t>((v.x & 31) | ((v.y & 31) << 5) | ((v.z & 31) << 10))];
            }

            // The voxel's mark when all 26 around it are in the same block (else null): theirs are at Offsets from it, in the order of AllSteps.
            uint32_t* Inside(const glm::ivec3& v)
            {
                const glm::ivec3 local = v & 31;
                if (glm::any(glm::equal(local, glm::ivec3(0))) || glm::any(glm::equal(local, glm::ivec3(31))))
                    return nullptr;
                return &At(v);
            }
            static constexpr std::array<std::ptrdiff_t, 26> Offsets = []()
            {
                std::array<std::ptrdiff_t, 26> offsets{};
                for (size_t s = 0; s < offsets.size(); ++s)
                    offsets[s] = AllSteps[s].x + AllSteps[s].y * 32 + AllSteps[s].z * 1024;
                return offsets;
            }();

        private:
            using Block = std::array<uint32_t, 32 * 32 * 32>; // (never moved: a reference to a mark stays good)
            ankerl::unordered_dense::map<uint64_t, std::unique_ptr<Block>> m_Blocks;
            Block* m_Block = nullptr;
            glm::ivec3 m_At{ 0 };
        };
    }

    std::vector<LoosePiece> FindLoosePieces(const VoxelWorld& world, const glm::ivec3& editMin, const glm::ivec3& editMax, const LoosePieceLimits& limits)
    {
        std::vector<LoosePiece> pieces;
        const glm::ivec3 reachMin = editMin - glm::ivec3(limits.MaxReach), reachMax = editMax + glm::ivec3(limits.MaxReach);
        const int32_t bottom = world.MinChunkY() * ChunkSize;
        // Voxels met so far: 1 attached (a flood from them reached the ground), 2 in a loose piece, 3 in the flood running now, 4 wood held by
        // leaves alone.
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

        auto addPiece = [&pieces](std::vector<glm::ivec3> voxels, std::vector<MaterialId> materials, std::vector<std::pair<glm::ivec3, MaterialId>> left = {})
        {
            LoosePiece& piece = pieces.emplace_back();
            piece.Min = piece.Max = voxels.front();
            for (const glm::ivec3& v : voxels)
            {
                piece.Min = glm::min(piece.Min, v);
                piece.Max = glm::max(piece.Max, v);
            }
            piece.Voxels = std::move(voxels);
            piece.Materials = std::move(materials);
            piece.Left = std::move(left);
        };
        auto beyondReach = [&](const glm::ivec3& v) { return v.y <= bottom || glm::any(glm::lessThan(v, reachMin)) || glm::any(glm::greaterThan(v, reachMax)); };

        // A flood from a voxel that is no leaf, through others like it (leaves hold nothing up), until it proves attached (true) or runs
        // out: `group` is then all of it. Down first, then sideways, up last (the last pushed is walked first): what stands on the ground
        // is proved attached after about as many voxels as lie between it and the world's bottom, whatever MaxVoxels is; only a loose
        // group is walked as a whole.
        std::vector<glm::ivec3> group;
        std::vector<MaterialId> groupMaterials;
        std::vector<glm::ivec3> frontier;
        auto floodAttached = [&](const glm::ivec3& seed)
        {
            group.clear();
            groupMaterials.clear();
            frontier.assign(1, seed);
            state[VoxelKey(seed)] = 3;
            bool attached = false;
            while (!frontier.empty() && !attached)
            {
                const glm::ivec3 v = frontier.back();
                frontier.pop_back();
                bool vKnown = false;
                group.push_back(v);
                groupMaterials.push_back(sample(v, vKnown));
                if (group.size() > limits.MaxVoxels || beyondReach(v))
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
                    if (material == Air || world.IsLeaf(material))
                        continue;
                    state[key] = 3;
                    frontier.push_back(n);
                }
            }
            // Everything an attached flood met is attached: a later flood that touches it is too (without walking it again).
            for (const glm::ivec3& v : group)
                state[VoxelKey(v)] = attached ? 1 : 2;
            for (const glm::ivec3& v : frontier)
                state[VoxelKey(v)] = 1;
            return attached;
        };

        const glm::ivec3 seedMin = editMin - glm::ivec3(1), seedMax = editMax + glm::ivec3(1);
        auto forEachSeed = [&](auto&& visit)
        {
            for (int32_t y = seedMin.y; y <= seedMax.y; ++y)
                for (int32_t z = seedMin.z; z <= seedMax.z; ++z)
                    for (int32_t x = seedMin.x; x <= seedMax.x; ++x)
                    {
                        bool known = false;
                        const MaterialId material = sample({ x, y, z }, known);
                        if (known && material != Air)
                            visit(glm::ivec3(x, y, z), material);
                    }
        };
        struct Core
        {
            std::vector<glm::ivec3> Voxels;
            std::vector<MaterialId> Materials;
            std::vector<std::pair<glm::ivec3, MaterialId>> Left;
        };
        std::vector<Core> cores;
        std::vector<glm::ivec3> leafSeeds;

        // Trees the generator planted: whole. A loose group with a tree's wood takes all of that tree which is still there -- also where the
        // voxel in the world is a neighbour's, whose crown grew into it -- and the neighbours keep, or get back, all of theirs.
        constexpr uint32_t Nothing = 1, Stands = 2, FirstLeaf = 3; // (what a voxel met below is: see `marks`)
        struct StandingPlant
        {
            VoxelPlant Plant;
            bool Stands = false; // at least half of its wood is still in place, and not loose
        };
        auto givePlants = [&](std::vector<Core>& loose, const glm::ivec3& low, const glm::ivec3& high, VoxelMarks& marks, std::vector<StandingPlant>& plants)
        {
            const VoxelBiomeTerrain* terrain = world.Generator() ? world.Generator()->Biomes() : nullptr;
            auto plantsIn = [&](glm::ivec2 from, glm::ivec2 to)
            { return limits.Plants ? limits.Plants(from, to) : terrain ? terrain->PlantsIn(from, to) : std::vector<VoxelPlant>{}; };
            // Whose the loose wood is.
            glm::ivec2 from(low.x, low.z), to(high.x, high.z);
            const std::vector<VoxelPlant> near = plantsIn(from, to);
            if (near.empty())
                return;
            VoxelMarks looseIn; // the loose group a voxel is in, + 1
            std::vector<std::vector<uint32_t>> groupsOf(near.size());
            std::vector<std::vector<uint32_t>> plantsOf(loose.size());
            for (size_t c = 0; c < loose.size(); ++c)
            {
                std::vector<size_t> wood(near.size());
                for (size_t i = 0; i < loose[c].Voxels.size(); ++i)
                {
                    const glm::ivec3& v = loose[c].Voxels[i];
                    looseIn.At(v) = static_cast<uint32_t>(c) + 1;
                    marks.At(v) = Nothing;
                    for (size_t p = 0; p < near.size(); ++p)
                        if (near[p].Model->At(v - near[p].Corner) == loose[c].Materials[i])
                        {
                            ++wood[p];
                            break;
                        }
                }
                for (size_t p = 0; p < near.size(); ++p)
                    if (wood[p] > 0)
                    {
                        plantsOf[c].push_back(static_cast<uint32_t>(p));
                        groupsOf[p].push_back(static_cast<uint32_t>(c));
                        from = glm::min(from, glm::ivec2(near[p].Corner.x, near[p].Corner.z));
                        to = glm::max(to, glm::ivec2(near[p].Corner.x + near[p].Model->Size.x - 1, near[p].Corner.z + near[p].Model->Size.z - 1));
                    }
            }
            // Every plant that may share a voxel with those (one more around: their leaves touch).
            for (const VoxelPlant& plant : plantsIn(from - 1, to + 1))
            {
                size_t there = 0;
                for (const glm::ivec3& w : plant.Model->Wood)
                {
                    bool known = false;
                    const glm::ivec3 v = plant.Corner + w;
                    there += sample(v, known) == plant.Model->At(w) && looseIn.At(v) == 0;
                }
                plants.push_back({ plant, there * 2 >= plant.Model->Wood.size() });
            }

            enum Cell : uint8_t { None, Own, Source }; // Source + k: reached from the k-th source
            std::vector<uint8_t> cells;
            std::vector<glm::ivec3> open;
            for (size_t p = 0; p < near.size(); ++p)
            {
                if (groupsOf[p].empty())
                    continue;
                const VoxelStampModel& model = *near[p].Model;
                const glm::ivec3 size = model.Size;
                auto cellAt = [&](const glm::ivec3& l) -> uint8_t& { return cells[l.x + size.x * (l.y + static_cast<size_t>(size.y) * l.z)]; };
                cells.assign(model.Voxels.size(), None);
                open.clear();
                // What of it still stands (a stump, or the tree a branch was cut from) comes first, then its loose groups.
                std::vector<glm::ivec3> looseWood;
                for (const glm::ivec3& w : model.Wood)
                {
                    const glm::ivec3 v = near[p].Corner + w;
                    bool known = false;
                    if (sample(v, known) != model.At(w) || !known)
                        continue;
                    if (looseIn.At(v) == 0)
                    {
                        const auto found = state.find(VoxelKey(v));
                        if (found != state.end() ? found->second == 1 : floodAttached(v))
                        {
                            cellAt(w) = Source;
                            open.push_back(w);
                        }
                        // (else a branch's end that a neighbour's leaves cut off: it goes with the leaves around it)
                        else
                            cellAt(w) = Own;
                        continue;
                    }
                    const auto k = std::find(groupsOf[p].begin(), groupsOf[p].end(), looseIn.At(v) - 1);
                    if (k == groupsOf[p].end())
                        continue;
                    cellAt(w) = static_cast<uint8_t>(Source + 1 + std::min<size_t>(k - groupsOf[p].begin(), 200)); // (200 loose groups of one tree)
                    looseWood.push_back(w);
                }
                open.insert(open.end(), looseWood.begin(), looseWood.end());
                for (int32_t z = 0; z < size.z; ++z)
                    for (int32_t x = 0; x < size.x; ++x)
                        for (int32_t y = model.Low[x + static_cast<size_t>(z) * size.x]; y <= model.High[x + static_cast<size_t>(z) * size.x]; ++y)
                        {
                            const glm::ivec3 l(x, y, z), v = near[p].Corner + l;
                            const MaterialId mine = model.At(l);
                            if (mine == Air || cellAt(l) != None)
                                continue;
                            bool known = false;
                            const MaterialId there = sample(v, known);
                            // (dug away; or something else than a plant stands there now)
                            if (there != Air && (there == mine || std::any_of(plants.begin(), plants.end(), [&](const StandingPlant& other)
                                                                             { return other.Plant.Model->At(v - other.Plant.Corner) == there; })))
                                cellAt(l) = Own;
                        }
                for (size_t i = 0; i < open.size(); ++i)
                {
                    const glm::ivec3 l = open[i];
                    const uint8_t source = cellAt(l);
                    for (const glm::ivec3& step : AllSteps)
                    {
                        const glm::ivec3 n = l + step;
                        if (glm::any(glm::lessThan(n, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(n, size)) || cellAt(n) != Own)
                            continue;
                        cellAt(n) = source;
                        open.push_back(n);
                    }
                }
                // Nothing of it stands: what digging had cut off from the rest falls with it (its largest group).
                if (open.empty() || cellAt(open.front()) != Source)
                {
                    size_t largest = 0;
                    for (size_t k = 1; k < groupsOf[p].size(); ++k)
                        if (loose[groupsOf[p][k]].Voxels.size() > loose[groupsOf[p][largest]].Voxels.size())
                            largest = k;
                    for (int32_t z = 0; z < size.z; ++z)
                        for (int32_t y = 0; y < size.y; ++y)
                            for (int32_t x = 0; x < size.x; ++x)
                                if (uint8_t& cell = cellAt({ x, y, z }); cell == Own)
                                {
                                    cell = static_cast<uint8_t>(Source + 1 + std::min<size_t>(largest, 200));
                                    open.push_back({ x, y, z });
                                }
                }
                // Each voxel into its group; the world keeps a neighbour's there, or gets it back.
                for (const glm::ivec3& l : open)
                {
                    const uint8_t source = cellAt(l);
                    const glm::ivec3 v = near[p].Corner + l;
                    if (source <= Source)
                        continue;
                    const uint32_t c = groupsOf[p][source - Source - 1];
                    uint32_t& in = looseIn.At(v);
                    const bool isIn = in == c + 1; // (its wood; or another of its trees gave it already)
                    if (isIn && marks.At(v) == Stands)
                        continue;
                    const MaterialId mine = model.At(l);
                    bool known = false;
                    const MaterialId there = sample(v, known);
                    MaterialId left = Air;
                    for (const StandingPlant& other : plants)
                        if (other.Stands && !(other.Plant.Model == near[p].Model && other.Plant.Corner == near[p].Corner))
                            if (const MaterialId theirs = other.Plant.Model->At(v - other.Plant.Corner); theirs != Air && (left == Air || theirs == there))
                                left = theirs;
                    if (in == 0)
                        in = c + 1;
                    if (!isIn)
                    {
                        loose[c].Voxels.push_back(v);
                        loose[c].Materials.push_back(mine);
                    }
                    if (left != Air)
                        loose[c].Left.emplace_back(v, left);
                    marks.At(v) = left != Air ? Stands : Nothing;
                    state[VoxelKey(v)] = left != Air ? 1 : 2;
                }
            }
        };
        forEachSeed([&](const glm::ivec3& seed, MaterialId material)
        {
            if (world.IsLeaf(material))
                leafSeeds.push_back(seed);
            else if (!state.contains(VoxelKey(seed)) && !floodAttached(seed))
                cores.push_back({ group, groupMaterials });
        });

        // The leaves around the loose groups: each goes with the nearest thing that is no leaf, counted in steps through leaves -- with a
        // loose group, or it stays with what stands (a tie stays: what stays is then still connected). A bit of wood held by nothing but
        // leaves counts as leaves.
        struct Leaf
        {
            glm::ivec3 Voxel;
            MaterialId Material;
            int32_t Owner = -2;        // the loose group, -1: stays, -2: not reached yet
            bool Attached = false;     // touches something that stands
        };
        std::vector<Leaf> leaves;
        // What each voxel met is: nothing to follow (air, a loose group), something that stands, or a leaf (its index from FirstLeaf on).
        VoxelMarks marks;
        if (!cores.empty() && world.Leaves())
        {
            glm::ivec3 areaMin = cores.front().Voxels.front(), areaMax = areaMin;
            for (const Core& core : cores)
                for (const glm::ivec3& v : core.Voxels)
                {
                    areaMin = glm::min(areaMin, v);
                    areaMax = glm::max(areaMax, v);
                }
            std::vector<StandingPlant> plants;
            givePlants(cores, areaMin, areaMax, marks, plants);
            // (a standing plant's own leaf: it stays)
            auto standsWith = [&plants](const glm::ivec3& v, MaterialId material)
            {
                return std::any_of(plants.begin(), plants.end(), [&](const StandingPlant& plant) { return plant.Stands && plant.Plant.Model->At(v - plant.Plant.Corner) == material; });
            };
            areaMin -= glm::ivec3(limits.MaxReach);
            areaMax += glm::ivec3(limits.MaxReach);
            auto leafAt = [&](const glm::ivec3& v, MaterialId material)
            {
                uint32_t& mark = marks.At(v);
                if (mark < FirstLeaf)
                {
                    mark = FirstLeaf + static_cast<uint32_t>(leaves.size());
                    leaves.push_back({ v, material });
                }
                return mark - FirstLeaf;
            };
            // The loose groups' own leaves first (the nearest group of two: the first).
            std::vector<uint32_t> touched;
            std::vector<int32_t> touchedBy;
            for (size_t c = 0; c < cores.size(); ++c)
                for (const glm::ivec3& v : cores[c].Voxels)
                {
                    uint32_t* const inside = marks.Inside(v);
                    for (size_t s = 0; s < AllSteps.size(); ++s)
                    {
                        const glm::ivec3 n = v + AllSteps[s];
                        uint32_t& mark = inside ? inside[VoxelMarks::Offsets[s]] : marks.At(n);
                        if (mark == Nothing || mark == Stands)
                            continue;
                        bool known = false;
                        const MaterialId material = sample(n, known);
                        if (!known || !world.IsLeaf(material))
                            continue; // (looked at when a leaf beside it is)
                        if (mark < FirstLeaf && standsWith(n, material))
                        {
                            mark = Stands;
                            continue;
                        }
                        touched.push_back(leafAt(n, material));
                        touchedBy.push_back(static_cast<int32_t>(c));
                    }
                }
            // Every leaf connected with them, as far as the reach goes (`leaves` grows while it is walked).
            for (size_t i = 0; i < leaves.size(); ++i)
            {
                const glm::ivec3 v = leaves[i].Voxel;
                if (glm::any(glm::lessThan(v, areaMin)) || glm::any(glm::greaterThan(v, areaMax)))
                {
                    leaves[i].Attached = true;
                    continue;
                }
                uint32_t* const inside = marks.Inside(v);
                for (size_t s = 0; s < AllSteps.size(); ++s)
                {
                    const glm::ivec3 n = v + AllSteps[s];
                    uint32_t& markOfN = inside ? inside[VoxelMarks::Offsets[s]] : marks.At(n);
                    uint32_t mark = markOfN;
                    if (mark == 0)
                    {
                        bool known = false;
                        const MaterialId material = sample(n, known);
                        mark = Nothing;
                        if (!known || (material != Air && standsWith(n, material)))
                            mark = Stands;
                        else if (world.IsLeaf(material))
                            mark = FirstLeaf + leafAt(n, material);
                        else if (material != Air)
                        {
                            const uint64_t key = VoxelKey(n);
                            auto found = state.find(key);
                            if (found == state.end())
                            {
                                if (!floodAttached(n))
                                    for (size_t g = 0; g < group.size(); ++g)
                                    {
                                        state[VoxelKey(group[g])] = 4;
                                        leafAt(group[g], groupMaterials[g]);
                                    }
                                found = state.find(key);
                            }
                            if (found->second == 1)
                                mark = Stands;
                            else if (found->second == 4)
                                mark = FirstLeaf + leafAt(n, material);
                        }
                        markOfN = mark;
                    }
                    if (mark == Stands)
                        leaves[i].Attached = true;
                }
            }
            // Outwards from all of them at once: what stands first, then the loose groups in their order.
            std::vector<uint32_t> order;
            order.reserve(leaves.size());
            for (uint32_t i = 0; i < leaves.size(); ++i)
                if (leaves[i].Attached)
                {
                    leaves[i].Owner = -1;
                    order.push_back(i);
                }
            for (size_t t = 0; t < touched.size(); ++t)
                if (leaves[touched[t]].Owner == -2)
                {
                    leaves[touched[t]].Owner = touchedBy[t];
                    order.push_back(touched[t]);
                }
            for (size_t i = 0; i < order.size(); ++i)
            {
                const Leaf from = leaves[order[i]];
                const uint32_t* const inside = marks.Inside(from.Voxel);
                for (size_t s = 0; s < AllSteps.size(); ++s)
                    if (const uint32_t mark = inside ? inside[VoxelMarks::Offsets[s]] : marks.At(from.Voxel + AllSteps[s]); mark >= FirstLeaf && leaves[mark - FirstLeaf].Owner == -2)
                    {
                        leaves[mark - FirstLeaf].Owner = from.Owner;
                        order.push_back(mark - FirstLeaf);
                    }
            }
            for (const Leaf& leaf : leaves)
                if (leaf.Owner >= 0)
                {
                    cores[leaf.Owner].Voxels.push_back(leaf.Voxel);
                    cores[leaf.Owner].Materials.push_back(leaf.Material);
                }
        }
        for (Core& core : cores)
            if (core.Voxels.size() <= limits.MaxVoxels) // (with its leaves: one too large stays, whole)
                addPiece(std::move(core.Voxels), std::move(core.Materials), std::move(core.Left));

        // Leaves next to the dig that nothing holds any more: they touch neither wood nor ground, themselves or through other leaves.
        for (const glm::ivec3& seed : leafSeeds)
        {
            if (marks.At(seed) >= FirstLeaf || state.contains(VoxelKey(seed)))
                continue;
            std::vector<glm::ivec3> voxels, open(1, seed);
            std::vector<MaterialId> materials;
            state[VoxelKey(seed)] = 3;
            bool attached = false;
            while (!open.empty() && !attached)
            {
                const glm::ivec3 v = open.back();
                open.pop_back();
                bool vKnown = false;
                voxels.push_back(v);
                materials.push_back(sample(v, vKnown));
                if (voxels.size() > limits.MaxVoxels || beyondReach(v))
                {
                    attached = true;
                    break;
                }
                for (const glm::ivec3& step : AllSteps)
                {
                    const glm::ivec3 n = v + step;
                    const uint64_t key = VoxelKey(n);
                    if (const auto found = state.find(key); found != state.end())
                    {
                        if (found->second == 3)
                            continue; // (this flood's own)
                        attached = true;
                        break;
                    }
                    bool nKnown = false;
                    const MaterialId material = sample(n, nKnown);
                    if (nKnown && material == Air)
                        continue;
                    if (!nKnown || marks.At(n) >= FirstLeaf)
                    {
                        attached = true;
                        break;
                    }
                    if (world.IsLeaf(material))
                    {
                        state[key] = 3;
                        open.push_back(n);
                    }
                    else if (floodAttached(n))
                    {
                        attached = true;
                        break;
                    }
                    else // (a bit of wood in the leaves: it goes with them)
                        for (const glm::ivec3& w : group)
                        {
                            state[VoxelKey(w)] = 3;
                            open.push_back(w);
                        }
                }
            }
            for (const std::vector<glm::ivec3>* list : { &voxels, &open })
                for (const glm::ivec3& v : *list)
                    state[VoxelKey(v)] = attached ? 1 : 2;
            if (!attached)
                addPiece(std::move(voxels), std::move(materials));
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
        std::vector<MaterialId> materials;
        PieceVoxels(piece, voxels, &materials);
        VoxelMarks marks; // a voxel's index from 1 on; 0: air
        for (size_t i = 0; i < voxels.size(); ++i)
            marks.At(voxels[i]) = static_cast<uint32_t>(i) + 1;
        std::vector<bool> seen(voxels.size(), false);
        std::vector<std::vector<glm::ivec3>> groups;
        std::deque<uint32_t> frontier;
        for (uint32_t start = 0; start < voxels.size(); ++start)
        {
            if (seen[start])
                continue;
            seen[start] = true;
            std::vector<glm::ivec3> group;
            frontier.assign(1, start);
            while (!frontier.empty())
            {
                const uint32_t at = frontier.front();
                frontier.pop_front();
                group.push_back(voxels[at]);
                const bool leaf = piece.IsLeaf(materials[at]);
                for (size_t s = 0; s < AllSteps.size(); ++s)
                {
                    const uint32_t mark = marks.At(voxels[at] + AllSteps[s]);
                    if (mark == 0 || seen[mark - 1] || (s >= std::size(FaceSteps) && !leaf && !piece.IsLeaf(materials[mark - 1])))
                        continue; // (across an edge or a corner: leaves only)
                    seen[mark - 1] = true;
                    frontier.push_back(mark - 1);
                }
            }
            groups.push_back(std::move(group));
        }
        std::stable_sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) { return a.size() > b.size(); });
        return groups;
    }

    std::vector<VoxelBox> LeafLumps(const std::vector<glm::ivec3>& leaves, int32_t cell)
    {
        const size_t whole = static_cast<size_t>(cell) * cell * cell;
        if (cell <= 1 || leaves.size() < whole * 8)
            return MergeIntoBoxes(leaves);
        struct Lump
        {
            glm::ivec3 Cell{ 0 };
            VoxelBox Box;
            size_t Count = 0;
        };
        std::vector<Lump> lumps; // (in the order found: the same on every machine)
        ankerl::unordered_dense::map<uint64_t, uint32_t> lumpOf;
        for (const glm::ivec3& v : leaves)
        {
            const glm::ivec3 at(FloorDiv(v.x, cell), FloorDiv(v.y, cell), FloorDiv(v.z, cell));
            const auto [found, isNew] = lumpOf.try_emplace(VoxelKey(at), static_cast<uint32_t>(lumps.size()));
            if (isNew)
                lumps.push_back({ at, { v, v }, 0 });
            Lump& lump = lumps[found->second];
            lump.Box.Min = glm::min(lump.Box.Min, v);
            lump.Box.Max = glm::max(lump.Box.Max, v);
            ++lump.Count;
        }
        std::vector<glm::ivec3> full;
        std::vector<VoxelBox> boxes;
        for (const Lump& lump : lumps)
        {
            if (lump.Count * 2 < whole)
                continue;
            if (lump.Box.Max - lump.Box.Min == glm::ivec3(cell - 1))
                full.push_back(lump.Cell);
            else
                boxes.push_back(lump.Box);
        }
        for (const VoxelBox& box : MergeIntoBoxes(full))
            boxes.push_back({ box.Min * cell, box.Max * cell + glm::ivec3(cell - 1) });
        return boxes.empty() ? MergeIntoBoxes(leaves) : boxes;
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
