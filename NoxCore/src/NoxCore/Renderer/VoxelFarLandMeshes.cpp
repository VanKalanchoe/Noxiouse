#include "VoxelFarLandMeshes.h"

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Voxel/VoxelMeshState.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <limits>
#include <optional>

namespace Nox
{
    namespace
    {
        constexpr uint32_t Threads = 3;
        constexpr size_t JobsInFlight = 12;                 // (few: the most urgent tile changes while the viewer moves)
        constexpr uint64_t UploadTrianglesPerFrame = 40'000; // (at least one tile)
        constexpr size_t WritesInFlight = 16;
        constexpr double RebuildSeconds = 0.2;              // a tile whose voxel columns change is built again at most this often
        constexpr double BlasWaitSeconds = 2.0;             // a new tile waits this long for its BLAS (one out of memory: drawn without)
        constexpr double UpdateStep = 16.0;                 // voxels the viewer moves before the tiles are chosen again

        // Which chunk columns of a tile the streamed voxels draw: a bit each, row by row. Empty: none of them.
        using ColumnMask = std::vector<uint64_t>;
        bool MaskAt(const ColumnMask& mask, int32_t index) { return !mask.empty() && (mask[static_cast<size_t>(index) / 64] >> (index % 64) & 1ull) != 0; }
    }

    struct VoxelFarLandMeshes::Shared
    {
        std::atomic<bool> Stop{ false };
        struct Result
        {
            uint64_t Key = 0;
            ColumnMask Mask;
            bool RayTraced = false;
            MeshData Data;
            std::shared_ptr<const std::vector<Voxel::VoxelFarCell>> Cells;
        };
        std::mutex Mutex;
        std::vector<Result> Done;
    };

    // A tile's geometry on its way to the GPU: its room taken on the main thread, filled by a worker, published on the main thread.
    struct VoxelFarLandMeshes::Writing
    {
        Shared::Result Made;
        std::optional<MeshUpload> Upload; // none: nothing to draw
        std::atomic<bool> Done{ false };
    };

    struct VoxelFarLandMeshes::Tile
    {
        // A tile's mesh on the GPU, and its instance.
        struct Drawn
        {
            Ref<StaticMesh> Mesh; // null: nothing to draw (the voxels draw all of it)
            AssetHandle Handle = 0;
            uint64_t Triangles = 0;
            std::vector<uint32_t> Instances;
            void Remove(Renderer* renderer)
            {
                if (renderer && !Instances.empty())
                    renderer->RemoveMeshInstances(Instances); // (before the mesh: releasing it frees the ids of instances still there)
                Instances.clear();
                if (Mesh)
                    Mesh->ReleaseGeometry();
                if (Handle != 0 && Project::GetActive())
                    Project::GetActiveAssetManager().RemoveMemoryAsset(Handle);
                Mesh = nullptr;
                Handle = 0;
                Triangles = 0;
            }
        };
        Voxel::VoxelFarTile Id;
        bool Wanted = false;
        bool Building = false;  // a job makes it, or its BLAS is not built yet (NextWaits)
        bool NextWaits = false; // Next is on the GPU, but rays do not see it yet: not to be shown
        bool Shown = false;     // Current is drawn
        bool HasCurrent = false, HasNext = false;
        Drawn Current, Next;    // Next: on the GPU, for another mask, or not shown yet
        ColumnMask Mask;        // the voxels' columns in it now
        ColumnMask BuiltMask;   // ... when Next (else Current) was made
        bool BuiltRayTraced = false; // ... and whether for the rays too
        std::shared_ptr<const std::vector<Voxel::VoxelFarCell>> Cells; // kept for the tiles the voxels reach into
        std::chrono::steady_clock::time_point Began{}; // its last job
        std::chrono::steady_clock::time_point Published{};
        bool IsCurrent(bool rayTraced) const { return (HasNext || HasCurrent) && BuiltMask == Mask && BuiltRayTraced == rayTraced; }
        bool Ready() const { return HasNext || HasCurrent; }
    };

    VoxelFarLandMeshes::VoxelFarLandMeshes() : m_Shared(std::make_shared<Shared>()) {}

    VoxelFarLandMeshes::~VoxelFarLandMeshes()
    {
        Release(nullptr);
    }

    void VoxelFarLandMeshes::Release(Renderer* renderer)
    {
        if (m_Generator)
            Renderer::SetGeometryStreamingLand(false);
        m_Shared->Stop = true;
        m_Workers.reset(); // (waits: a job looks at Stop first)
        m_Shared = std::make_shared<Shared>();
        for (const std::shared_ptr<Writing>& writing : m_Writes)
            if (writing->Upload)
                Renderer::AbandonMeshUpload(*writing->Upload);
        m_Writes.clear();
        for (auto& [_, tile] : m_Tiles)
        {
            tile->Current.Remove(renderer);
            tile->Next.Remove(renderer);
        }
        m_Tiles.clear();
        m_Wanted.clear();
        m_Split.clear();
        m_WantedEye = glm::dvec2(1.0e30);
        m_WantedColumns = ~0ull;
        m_Generator.reset();
    }

    void VoxelFarLandMeshes::RemoveInstances(Renderer& renderer)
    {
        for (auto& [_, tile] : m_Tiles)
            for (Tile::Drawn* drawn : { &tile->Current, &tile->Next })
            {
                if (!drawn->Instances.empty())
                    renderer.RemoveMeshInstances(drawn->Instances);
                drawn->Instances.clear();
            }
    }

    void VoxelFarLandMeshes::UpdateWanted(const Voxel::VoxelSceneWorld& world)
    {
        const glm::dvec2 moved = m_Eye - m_WantedEye;
        const bool eyeMoved = glm::dot(moved, moved) > UpdateStep * UpdateStep;
        if (!eyeMoved && m_WantedColumns == world.ColumnsRevision())
            return;
        NOX_PROFILE_SCOPE("Voxel Far Land: Choose Tiles");
        if (eyeMoved)
        {
            m_WantedEye = m_Eye;
            Voxel::SelectFarTiles(m_Layout, m_Eye, m_Split, m_Wanted);
            for (auto& [_, tile] : m_Tiles)
                tile->Wanted = false;
            for (const Voxel::VoxelFarTile& id : m_Wanted)
            {
                std::unique_ptr<Tile>& tile = m_Tiles[id.Key()];
                if (!tile)
                {
                    tile = std::make_unique<Tile>();
                    tile->Id = id;
                }
                tile->Wanted = true;
            }
        }
        m_WantedColumns = world.ColumnsRevision();
        // The columns the voxels draw, in the tiles near enough to hold any.
        const double reach = m_Layout.Near + 4.0 * Voxel::ChunkSize;
        for (auto& [_, tile] : m_Tiles)
        {
            const int64_t size = m_Layout.TileVoxels(tile->Id.Level);
            const glm::dvec2 low(tile->Id.Low(m_Layout)), high = low + static_cast<double>(size);
            tile->Mask.clear();
            if (!world.AnyColumnDrawnWithin(low, high) && glm::length(glm::max(glm::max(low - m_Eye, m_Eye - high), glm::dvec2(0.0))) > reach)
                continue;
            const int32_t side = static_cast<int32_t>(size / Voxel::ChunkSize);
            const glm::ivec2 first(tile->Id.Low(m_Layout) / int64_t(Voxel::ChunkSize));
            for (int32_t z = 0; z < side; ++z)
                for (int32_t x = 0; x < side; ++x)
                    if (world.DrawsColumn(first + glm::ivec2(x, z)))
                    {
                        if (tile->Mask.empty())
                            tile->Mask.assign((static_cast<size_t>(side) * side + 63) / 64, 0);
                        const int32_t index = x + z * side;
                        tile->Mask[static_cast<size_t>(index) / 64] |= 1ull << (index % 64);
                    }
        }
    }

    void VoxelFarLandMeshes::StartJobs(const std::shared_ptr<const Voxel::VoxelSceneWorld>& world)
    {
        size_t running = 0;
        std::vector<std::pair<double, Tile*>> missing;
        const auto now = std::chrono::steady_clock::now();
        for (auto& [_, tile] : m_Tiles)
        {
            running += tile->Building;
            if (!tile->Wanted || tile->Building || tile->IsCurrent(m_RayTraced) || (tile->HasNext && tile->Shown) ||
                (tile->HasCurrent && std::chrono::duration<double>(now - tile->Began).count() < RebuildSeconds))
                continue;
            const glm::dvec2 low(tile->Id.Low(m_Layout)), high = low + static_cast<double>(m_Layout.TileVoxels(tile->Id.Level));
            missing.emplace_back(glm::length(glm::max(glm::max(low - m_Eye, m_Eye - high), glm::dvec2(0.0))), tile.get());
        }
        if (missing.empty() || running >= JobsInFlight)
            return;
        std::sort(missing.begin(), missing.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first < b.first : a.second->Id.Key() < b.second->Id.Key(); });
        if (!m_Workers)
            m_Workers = std::make_unique<Voxel::VoxelWorkers>(Threads);
        for (size_t i = 0; i < missing.size() && running < JobsInFlight; ++i, ++running)
        {
            Tile& tile = *missing[i].second;
            tile.Building = true;
            tile.Began = now;
            // (The world is held for its material table; its generator makes the cells.)
            m_Workers->Run([shared = m_Shared, world = std::shared_ptr<const Voxel::VoxelSceneWorld>(world), generator = m_Generator, layout = m_Layout, id = tile.Id, mask = tile.Mask, cells = tile.Cells,
                            rayTraced = m_RayTraced]() mutable
            {
                if (shared->Stop)
                    return;
                Shared::Result result;
                result.Key = id.Key();
                result.RayTraced = rayTraced;
                const int32_t cell = layout.Cell(id.Level);
                const float voxel = WorldUnits::FromMeters(world->Desc().VoxelSize);
                const int32_t side = static_cast<int32_t>(layout.TileVoxels(id.Level) / Voxel::ChunkSize);
                const bool all = !mask.empty() && [&]()
                {
                    for (int32_t c = 0; c < side * side; ++c)
                        if (!MaskAt(mask, c))
                            return false;
                    return true;
                }();
                if (!all)
                {
                    if (!cells)
                    {
                        auto made = std::make_shared<std::vector<Voxel::VoxelFarCell>>();
                        generator->FarCells(glm::ivec2(id.Low(layout)) - cell, cell, Voxel::FarTileCells + 2, *made);
                        world->ApplyFarEdits(glm::ivec2(id.Low(layout)) - cell, cell, Voxel::FarTileCells + 2, *made);
                        cells = made;
                    }
                    const int32_t perChunk = Voxel::ChunkSize / std::min(cell, Voxel::ChunkSize);
                    const std::function<bool(int32_t, int32_t)> drawn = [&](int32_t x, int32_t z) { return !MaskAt(mask, x / perChunk + z / perChunk * side); };
                    Voxel::VoxelFarMesh mesh;
                    Voxel::BuildFarMesh(*cells, cell, world->MaterialTable(), voxel, mask.empty() ? std::function<bool(int32_t, int32_t)>{} : drawn, mesh);
                    result.Data.Name = "Voxel Far Land";
                    result.Data.VertexColors = true;
                    result.Data.VertexColorOcclusion = true;
                    result.Data.Distant = true;
                    result.Data.DistantRayTraced = rayTraced;
                    result.Data.FastBuildBlas = id.Level == 0; // (made again while the viewer walks; the others stay, and are compacted)
                    result.Data.Vertices.resize(mesh.Positions.size());
                    for (size_t v = 0; v < mesh.Positions.size(); ++v)
                    {
                        shaderio::Vertex& vertex = result.Data.Vertices[v];
                        const glm::vec3& n = mesh.Normals[v];
                        vertex.pos = mesh.Positions[v];
                        vertex.normal = n;
                        vertex.tangent = std::abs(n.y) > 0.5f ? glm::vec4(1.0f, 0.0f, 0.0f, 1.0f) : glm::vec4(n.z, 0.0f, -n.x, 1.0f);
                        vertex.color = mesh.Colors[v];
                    }
                    result.Data.BoundsMin = glm::vec3(std::numeric_limits<float>::max());
                    result.Data.BoundsMax = glm::vec3(std::numeric_limits<float>::lowest());
                    for (const glm::vec3& position : mesh.Positions)
                    {
                        result.Data.BoundsMin = glm::min(result.Data.BoundsMin, position);
                        result.Data.BoundsMax = glm::max(result.Data.BoundsMax, position);
                    }
                    if (!mesh.Indices.empty())
                        MeshImporter::BuildRuntimeGeometry(result.Data, mesh.Indices, false, true);
                }
                result.Mask = std::move(mask);
                result.Cells = std::move(cells);
                world.reset();
                const std::scoped_lock lock(shared->Mutex);
                shared->Done.push_back(std::move(result));
            });
        }
    }

    void VoxelFarLandMeshes::Upload(Renderer& renderer)
    {
        // Written ones first: drawn from this frame on.
        for (size_t i = 0; i < m_Writes.size();)
        {
            if (!m_Writes[i]->Done.load(std::memory_order_acquire))
            {
                ++i;
                continue;
            }
            const std::shared_ptr<Writing> writing = std::move(m_Writes[i]);
            m_Writes.erase(m_Writes.begin() + static_cast<ptrdiff_t>(i));
            Publish(renderer, *writing);
        }
        if (m_Writes.size() >= WritesInFlight)
            return;
        std::vector<Shared::Result> taken;
        {
            const std::scoped_lock lock(m_Shared->Mutex);
            uint64_t triangles = 0;
            size_t count = 0;
            for (; count < m_Shared->Done.size() && (count == 0 || triangles < UploadTrianglesPerFrame); ++count)
                triangles += m_Shared->Done[count].Data.Vertices.size() / 2; // (four vertices, two triangles a face)
            taken.assign(std::make_move_iterator(m_Shared->Done.begin()), std::make_move_iterator(m_Shared->Done.begin() + static_cast<ptrdiff_t>(count)));
            m_Shared->Done.erase(m_Shared->Done.begin(), m_Shared->Done.begin() + static_cast<ptrdiff_t>(count));
        }
        if (taken.empty())
            return;
        NOX_PROFILE_SCOPE("Voxel Far Land: Upload");
        for (Shared::Result& result : taken)
        {
            if (!m_Tiles.contains(result.Key))
                continue; // (left meanwhile)
            auto writing = std::make_shared<Writing>();
            if (!result.Data.Draws.empty())
            {
                writing->Upload = renderer.BeginMeshUpload(result.Data, true, false);
                if (!writing->Upload)
                {
                    const std::scoped_lock lock(m_Shared->Mutex);
                    m_Shared->Done.push_back(std::move(result)); // (the staging ring is full: a later frame)
                    continue;
                }
            }
            writing->Made = std::move(result);
            if (!writing->Upload)
            {
                Publish(renderer, *writing);
                continue;
            }
            m_Writes.push_back(writing);
            m_Workers->Run([writing]
            {
                Renderer::WriteMeshUpload(writing->Made.Data, *writing->Upload);
                writing->Done.store(true, std::memory_order_release);
            });
        }
    }

    void VoxelFarLandMeshes::Publish(Renderer& renderer, Writing& writing)
    {
        const auto found = m_Tiles.find(writing.Made.Key);
        if (found == m_Tiles.end())
        {
            if (writing.Upload)
                Renderer::AbandonMeshUpload(*writing.Upload);
            return;
        }
        Tile& tile = *found->second;
        Tile::Drawn drawn;
        if (writing.Upload)
        {
            renderer.EndMeshUpload(*writing.Upload, true); // (the next frame waits for the copies: published now)
            drawn.Mesh = CreateRef<StaticMesh>();
            drawn.Mesh->m_SubMeshes.push_back(renderer.PublishMesh(*writing.Upload));
            drawn.Mesh->m_SubmeshNames.push_back("Voxel Far Land");
            MaterialData material;
            material.Name = "Voxel Far Land";
            material.BaseColorFactor = glm::vec4(1.0f); // (the colour is the vertices')
            material.RoughnessFactor = 0.95f;
            material.MetallicFactor = 0.0f;
            drawn.Mesh->m_Materials = { material };
            drawn.Mesh->m_MaterialAssets.assign(1, AssetHandle(0));
            drawn.Handle = AssetHandle();
            drawn.Triangles = writing.Made.Data.Vertices.size() / 2;
            Project::GetActiveAssetManager().AddMemoryAsset(drawn.Handle, Ref<Asset>(drawn.Mesh));
        }
        // (Rays would miss a new tile until its BLAS is built, a frame or more: the old one stays in both pictures until then.)
        tile.NextWaits = writing.Made.RayTraced && drawn.Mesh;
        tile.Building = tile.NextWaits;
        tile.Published = std::chrono::steady_clock::now();
        tile.Next.Remove(&renderer);
        tile.Next = std::move(drawn);
        tile.HasNext = !tile.NextWaits;
        tile.BuiltMask = std::move(writing.Made.Mask);
        tile.BuiltRayTraced = writing.Made.RayTraced;
        tile.Cells = tile.Id.Level == 0 ? std::move(writing.Made.Cells) : nullptr; // (made again with every column the voxels gain or lose)
    }

    void VoxelFarLandMeshes::Show(Renderer& renderer)
    {
        const auto now = std::chrono::steady_clock::now();
        for (auto& [_, tile] : m_Tiles)
            if (tile->NextWaits && (!m_RayTraced || renderer.IsMeshRayTraced(tile->Next.Mesh->GetSubMeshes().front()) ||
                                    std::chrono::duration<double>(now - tile->Published).count() > BlasWaitSeconds))
            {
                tile->NextWaits = tile->Building = false;
                tile->HasNext = true;
            }
        auto show = [&](Tile& tile)
        {
            if (tile.HasNext)
            {
                tile.Current.Remove(&renderer);
                tile.Current = std::move(tile.Next);
                tile.Next = {};
                tile.HasCurrent = true;
                tile.HasNext = false;
            }
            tile.Shown = true;
            if (tile.Current.Mesh && tile.Current.Instances.empty())
            {
                const double voxel = WorldUnits::FromMeters(m_Generator->VoxelSize());
                const glm::dvec2 low = glm::dvec2(tile.Id.Low(m_Layout)) * voxel;
                std::vector<AssetHandle> missing;
                renderer.AddMeshInstances(glm::translate(glm::dmat4(1.0), glm::dvec3(low.x, 0.0, low.y)), MeshComponent(tile.Current.Handle), nullptr, m_EntityID,
                                          tile.Current.Instances, missing, false, false, false, true);
            }
        };
        // Tiles no longer wanted go once all that takes their place is there: the wanted tiles inside them, or the one around them.
        // (Outside the circle now: nothing takes their place.)
        auto parent = [](Voxel::VoxelFarTile id) { return Voxel::VoxelFarTile{ id.Level + 1, glm::ivec2(id.At.x >> 1, id.At.y >> 1) }; };
        ankerl::unordered_dense::map<uint64_t, bool> replaced; // an old tile drawn -> whether all of its replacements are ready
        for (const auto& [key, tile] : m_Tiles)
            if (!tile->Wanted && tile->Shown)
                replaced[key] = true;
        ankerl::unordered_dense::set<uint64_t> covered; // every tile above an old one drawn
        for (const auto& [key, _] : replaced)
            for (Voxel::VoxelFarTile id = m_Tiles[key]->Id; id.Level + 1 < m_Layout.Levels;)
            {
                id = parent(id);
                covered.insert(id.Key());
            }
        std::vector<Tile*> waits; // wanted tiles whose place an old one still draws
        for (const Voxel::VoxelFarTile& id : m_Wanted)
        {
            Tile& tile = *m_Tiles[id.Key()];
            if (tile.Shown)
            {
                if (tile.HasNext)
                    show(tile); // (another mask)
                else if (tile.Current.Mesh && tile.Current.Instances.empty())
                    show(tile); // (the renderer dropped it)
                continue;
            }
            bool overlaps = covered.contains(id.Key());
            for (Voxel::VoxelFarTile up = id; up.Level + 1 < m_Layout.Levels;)
            {
                up = parent(up);
                if (const auto old = replaced.find(up.Key()); old != replaced.end())
                {
                    overlaps = true;
                    old->second = old->second && tile.Ready();
                }
            }
            if (!overlaps && tile.Ready())
                show(tile);
            else if (overlaps)
                waits.push_back(&tile);
        }
        // An old tile inside a wanted one: replaced when that is ready.
        for (auto& [key, ready] : replaced)
            for (Voxel::VoxelFarTile id = m_Tiles[key]->Id; id.Level + 1 < m_Layout.Levels;)
            {
                id = parent(id);
                if (const auto up = m_Tiles.find(id.Key()); up != m_Tiles.end() && up->second->Wanted && !up->second->Ready())
                    ready = false;
            }
        for (Tile* tile : waits)
        {
            // Shown the frame the old ones in its place go (all of them, for a tile around several).
            bool go = tile->Ready();
            for (Voxel::VoxelFarTile up = tile->Id; go && up.Level + 1 < m_Layout.Levels;)
            {
                up = parent(up);
                if (const auto old = replaced.find(up.Key()); old != replaced.end())
                    go = old->second;
            }
            if (go)
                show(*tile);
        }
        std::erase_if(m_Tiles, [&](auto& entry)
        {
            Tile& tile = *entry.second;
            if (tile.Wanted)
                return false;
            const auto old = replaced.find(entry.first);
            if (old != replaced.end() && !old->second)
                return false; // (still drawn)
            if (tile.Building)
            {
                // Its job is on its way: kept, not drawn, until the result is in.
                if (tile.Shown)
                {
                    tile.Current.Remove(&renderer);
                    tile.Shown = tile.HasCurrent = false;
                }
                return false;
            }
            tile.Current.Remove(&renderer);
            tile.Next.Remove(&renderer);
            return true;
        });
    }

    void VoxelFarLandMeshes::Sync(Renderer& renderer, const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, float farDistance, int32_t entityID, bool rebound, bool rayTraced)
    {
        if (rebound)
            for (auto& [_, tile] : m_Tiles)
            {
                tile->Current.Instances.clear(); // (the renderer dropped them)
                tile->Next.Instances.clear();
            }
        std::shared_ptr<const Voxel::VoxelGenerator> generator;
        if (world && world->IsReady() && world->Desc().Streaming && world->World() && farDistance > 0.0f)
            generator = world->World()->GeneratorShared();
        if (!generator || !Project::GetActive())
        {
            if (m_Generator)
                Release(&renderer);
            return;
        }
        NOX_PROFILE_SCOPE("Voxel Far Land");
        const double voxel = world->Desc().VoxelSize;
        const Voxel::VoxelFarLayout layout = Voxel::VoxelFarLayout::Make(static_cast<double>(world->Desc().ViewDistance) * Voxel::ChunkSize, farDistance / voxel);
        if (generator != m_Generator || layout != m_Layout)
        {
            Release(&renderer);
            m_Generator = generator;
            m_Layout = layout;
        }
        Renderer::SetGeometryStreamingLand(true);
        m_RayTraced = rayTraced;
        if (entityID != m_EntityID)
        {
            RemoveInstances(renderer);
            m_EntityID = entityID;
        }
        const glm::dvec3 eye = renderer.GetCameraWorldPosition() / static_cast<double>(WorldUnits::FromMeters(static_cast<float>(voxel)));
        m_Eye = { eye.x, eye.z };
        for (const uint64_t column : world->TakeFarEditedColumns())
        {
            // A column the voxels no longer draw was edited: the tiles over it are made again with it.
            const glm::ivec3 at = Voxel::ChunkFromKey(column);
            for (auto& [_, tile] : m_Tiles)
            {
                const glm::i64vec2 low = tile->Id.Low(m_Layout), high = low + m_Layout.TileVoxels(tile->Id.Level);
                const glm::i64vec2 voxelLow = glm::i64vec2(at.x, at.z) * int64_t(Voxel::ChunkSize);
                if (voxelLow.x + Voxel::ChunkSize <= low.x || voxelLow.x >= high.x || voxelLow.y + Voxel::ChunkSize <= low.y || voxelLow.y >= high.y)
                    continue;
                tile->Cells.reset();
                tile->BuiltMask.assign(1, ~0ull); // (never what Mask is for a tile of this place: built again)
            }
        }
        Upload(renderer);
        UpdateWanted(*world);
        StartJobs(world);
        Show(renderer);
    }

    VoxelFarLandMeshes::Stats VoxelFarLandMeshes::GetStats() const
    {
        Stats stats;
        for (const auto& [_, tile] : m_Tiles)
        {
            stats.Tiles += tile->Shown;
            stats.Waiting += tile->Wanted && !tile->Shown;
            stats.Triangles += tile->Shown ? tile->Current.Triangles : 0;
        }
        return stats;
    }
}
