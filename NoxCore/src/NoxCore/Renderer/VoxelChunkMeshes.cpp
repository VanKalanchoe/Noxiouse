#include "VoxelChunkMeshes.h"

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Voxel/VoxelChunkMesher.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"

#include <NoxTasks/JobSystem.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <functional>

namespace Nox
{
    namespace
    {
        // Parts begun per frame (their clusters are built already; this is the copy into the geometry streams and the BLAS queue): up
        // to this many triangles (at least one part) -- a block world's parts are heavy, a count of parts stuttered (the user's 1 m world:
        // 15 million triangles in 3825 parts) -- and for at most this long on the scene's thread (reserving ranges reads every vertex for
        // the bounds).
        constexpr uint64_t UploadTrianglesPerFrame = 200'000;
        constexpr double BeginUploadsMs = 2.0;
        // Batches in flight (begun, their vertices being packed): one a frame begun, published in order once packed. Each holds its
        // staging until published (about 25 MB for 200 000 triangles of a 128 MB ring shared with every upload): two keep the packing
        // ahead of the publishing without crowding the others out. (One batch packed by one job loaded four times slower -- the user's
        // second 1 m test.)
        constexpr size_t UploadBatchesInFlight = 2;
        // Streamed chunks a worker task takes at most (an edit takes everything queued): short tasks, so a dig waits little.
        constexpr size_t ChunksPerTask = 16;
        // Coarse chunks a coarse task meshes at most (nearest the camera first), and the levels' hysteresis and update step (voxels).
        constexpr size_t CoarseChunksPerTask = 64;
        constexpr double CoarseCopyMs = 1.5;
        constexpr double LevelHysteresis = 4.0;
        constexpr double LevelUpdateStep = 4.0;

        // A tangent for an axis-aligned face (no UVs to derive one from): the next axis around.
        glm::vec4 TangentFor(const glm::vec3& normal)
        {
            if (std::abs(normal.x) > 0.5f)
                return glm::vec4(0.0f, 0.0f, normal.x > 0.0f ? -1.0f : 1.0f, 1.0f);
            if (std::abs(normal.y) > 0.5f)
                return glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
            return glm::vec4(normal.z > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f, 1.0f);
        }
    }

    // A frame's part uploads: begun on the scene's thread (ranges, staging), the vertices packed by a job, published when it is done.
    struct VoxelChunkMeshes::UploadBatch
    {
        struct Entry
        {
            uint64_t Key = 0;
            PartGeometry Geometry;           // (its submeshes freed by the job once written)
            std::vector<MeshUpload> Uploads; // one per submesh
            bool Dropped = false;            // its part left meanwhile: discarded
        };
        std::vector<Entry> Entries;
        std::vector<NoxTasks::TaskFuture<bool>> Writes; // one job per part: they pack in parallel
        uint64_t Triangles = 0;
        bool Written() const
        {
            return std::all_of(Writes.begin(), Writes.end(), [](const NoxTasks::TaskFuture<bool>& write) { return write.IsReady(); });
        }
        void Wait() const
        {
            for (const NoxTasks::TaskFuture<bool>& write : Writes)
                write.Wait();
        }
    };

    VoxelChunkMeshes::PartMesh::~PartMesh()
    {
        // (a mesh's geometry released without the renderer removing its instances first: UnloadMesh deactivates them)
        if (Mesh)
            Mesh->ReleaseGeometry();
        if (Handle != 0 && Project::GetActive())
            Project::GetActiveAssetManager().RemoveMemoryAsset(Handle);
    }

    VoxelChunkMeshes::VoxelChunkMeshes()
    {
        m_FineFilter = [this](const glm::ivec3& chunk)
        {
            const auto found = m_Levels.find(Voxel::ChunkKey(chunk));
            return found != m_Levels.end() && found->second.Level == 0;
        };
    }

    VoxelChunkMeshes::~VoxelChunkMeshes()
    {
        m_Cancel = true;
        if (m_Thread.joinable())
            m_Thread.join();
        if (m_Task.valid())
            m_Task.wait();
        if (m_CoarseTask.valid())
            m_CoarseTask.wait();
        Release(nullptr);
    }

    void VoxelChunkMeshes::DropUploads()
    {
        for (const std::unique_ptr<UploadBatch>& batch : m_Uploads)
        {
            batch->Wait(); // (they write the staging)
            for (const UploadBatch::Entry& entry : batch->Entries)
                for (const MeshUpload& upload : entry.Uploads)
                    Renderer::AbandonMeshUpload(upload);
        }
        m_Uploads.clear();
    }

    void VoxelChunkMeshes::RemoveInstances(Renderer& renderer)
    {
        UpdateFading(renderer, true);
        std::vector<uint32_t> instances;
        for (auto& [_, slot] : m_Slots)
        {
            instances.insert(instances.end(), slot.Instances.begin(), slot.Instances.end());
            slot.Instances.clear();
        }
        if (!instances.empty())
            renderer.RemoveMeshInstances(instances);
    }

    void VoxelChunkMeshes::Release(Renderer* renderer)
    {
        if (renderer)
            RemoveInstances(*renderer);
        if (m_Task.valid())
            m_Task.wait(); // (it reads m_State)
        m_Task = {};
        DropUploads();
        m_Fading.clear(); // (with a renderer RemoveInstances above removed their instances; without, UnloadMesh deactivates them)
        m_Slots.clear(); // (each part's mesh is freed once no copy holds it)
        m_Built.clear();
        m_NextUpload = 0;
        m_Changes.Clear();
        m_Replace.clear();
        m_Remove.clear();
        m_SnapshotBuild = false;
        if (m_CoarseTask.valid())
            m_CoarseTask.wait();
        m_CoarseTask = {};
        m_Levels.clear();
        m_CoarseQueue.clear();
        m_ToCoarse.clear();
        m_Held.clear();
        m_Retire.clear();
        m_LevelsEye = glm::dvec3(1.0e30);
        m_LevelsLod = -1.0f;
        m_State.reset();
    }

    VoxelChunkMeshes::PartGeometry VoxelChunkMeshes::MeshPart(const Voxel::VoxelMeshState& state, const Voxel::VoxelSceneWorld& world,
                                                              const Voxel::VoxelPart& part, const TexturePaths* textures, Faces faces)
    {
        PartGeometry geometry;
        geometry.Part = part;
        geometry.Key = PartKey(part);
        const std::vector<Voxel::VoxelQuad>& quads = state.Quads(part);
        if (quads.empty())
            return geometry;
        // All parts share one anchor, the world origin: positions are whole voxels times the voxel size, so a vertex two parts share is
        // bitwise the same in both and the GPU moves both the same (one instance transform for all). Each edge is split at the corners
        // on it (the corner set over every part): watertight, no T-junction gaps (the user's first run showed them as holes everywhere).
        const float voxelSize = WorldUnits::FromMeters(world.Desc().VoxelSize);
        const glm::ivec3 origin = part.Origin();
        const Voxel::VoxelPartMesh mesh = Voxel::BuildPartMesh(quads, world.MaterialTable(), voxelSize, origin, glm::ivec3(0), &state.Corners(), 1.0f,
                                                               world.Desc().CornerOcclusion);
        FillGeometry(geometry, mesh, glm::dvec3(origin) * static_cast<double>(voxelSize), textures, faces);
        return geometry;
    }

    VoxelChunkMeshes::PartGeometry VoxelChunkMeshes::MeshCoarse(const Voxel::VoxelSceneWorld& world, const glm::ivec3& chunk,
                                                                const Voxel::VoxelChunk& data, int level, const TexturePaths* textures, Faces faces)
    {
        PartGeometry geometry;
        geometry.Part = { chunk, 0 };
        geometry.Key = CoarseKey(chunk);
        geometry.Level = level;
        std::vector<Voxel::VoxelQuad> quads;
        Voxel::MeshCoarseChunk(data, level, quads, true, world.World()->Clear());
        if (quads.empty())
            return geometry;
        // In cells: the chunk's first cell is chunk * 64 / cell; its own corner set makes it watertight within itself (a coarse chunk
        // meets its neighbours with whole faces on its border: it always draws them).
        const int cell = 1 << level;
        const glm::ivec3 origin = chunk * (Voxel::ChunkSize / cell);
        Voxel::VoxelCornerSet corners;
        corners.AddAt(origin, quads);
        const float cellSize = WorldUnits::FromMeters(world.Desc().VoxelSize) * static_cast<float>(cell);
        const Voxel::VoxelPartMesh mesh = Voxel::BuildPartMesh(quads, world.MaterialTable(), cellSize, origin, glm::ivec3(0), &corners,
                                                               static_cast<float>(cell), world.Desc().CornerOcclusion);
        FillGeometry(geometry, mesh, glm::dvec3(origin) * static_cast<double>(cellSize), textures, faces);
        return geometry;
    }

    bool VoxelChunkMeshes::TakesPart(const Voxel::VoxelChunk* chunk) const
    {
        if (m_Faces == Faces::All)
            return true;
        if (!chunk || !m_World)
            return false;
        const Voxel::VoxelMaterialTable& table = m_World->MaterialTable();
        return std::any_of(chunk->Palette().begin(), chunk->Palette().end(), [&table, glass = m_Faces == Faces::Glass](Voxel::MaterialId id)
        {
            return id != Voxel::Air && (glass ? table.Get(id).IsClear() : table.Get(id).IsEmissive());
        });
    }

    void VoxelChunkMeshes::ApplyGlass(MaterialData& material, const Voxel::VoxelMeshSurface& surface)
    {
        if (surface.Transparency <= 0.0f)
            return;
        // No reflection (the user, 2026-12-26: clean glass as in Minecraft): a pane shows what is behind it and nothing else.
        material.SpecularStrength = 0.0f;
        // From SeeThroughTransmission on glass that bends what is behind it, as an imported mesh's; below it that pass would take it for a
        // solid surface (thin leaves, cloth): blended by its opacity instead.
        if (surface.Transparency >= shaderio::SeeThroughTransmission)
        {
            material.TransmissionFactor = surface.Transparency;
            material.IOR = surface.IOR;
        }
        else
        {
            material.Mode = AlphaMode::Blend;
            material.BaseColorFactor.a = 1.0f - surface.Transparency;
        }
    }

    void VoxelChunkMeshes::FillGeometry(PartGeometry& geometry, const Voxel::VoxelPartMesh& mesh, const glm::dvec3& corner, const TexturePaths* textures,
                                        Faces faces)
    {
        geometry.Distance = corner.x * corner.x + corner.z * corner.z;
        geometry.Quads = faces == Faces::All ? mesh.Quads : 0u;
        for (const Voxel::VoxelMeshSurface& surface : mesh.Surfaces)
        {
            if (faces != Faces::All)
            {
                if ((surface.Transparency > 0.0f) != (faces == Faces::Glass) || (faces == Faces::Glowing && surface.Emission == glm::vec3(0.0f)))
                    continue;
                geometry.Quads += static_cast<uint32_t>(surface.Indices.size() / 6);
            }
            MeshData data;
            data.Name = "Voxel Surface";
            data.VertexColors = true;
            data.VertexColorOcclusion = true; // (alpha: the corner occlusion)
            data.FastBuildBlas = true; // (replaced often while a world streams and changes level)
            data.Vertices.resize(surface.Positions.size());
            for (size_t v = 0; v < surface.Positions.size(); ++v)
            {
                shaderio::Vertex& vertex = data.Vertices[v];
                vertex.pos = surface.Positions[v];
                vertex.normal = surface.Normals[v];
                vertex.tangent = TangentFor(surface.Normals[v]);
                vertex.color = surface.Colors[v];
                if (v < surface.UVs.size())
                    vertex.uv0 = surface.UVs[v];
            }
            geometry.Triangles += surface.Indices.size() / 3;
            MeshImporter::BuildRuntimeGeometry(data, surface.Indices, false, true); // (fast clusters: the worker's largest cost before)
            if (data.Draws.empty())
                continue;
            MaterialData material;
            material.Name = "Voxel Surface";
            material.BaseColorFactor = glm::vec4(1.0f); // (the colour is the vertices')
            material.RoughnessFactor = std::clamp(surface.Roughness, 0.0f, 1.0f);
            material.MetallicFactor = std::clamp(surface.Metallic, 0.0f, 1.0f);
            material.EmissiveFactor = surface.Emission;
            ApplyGlass(material, surface);
            if (surface.Texture != 0 && textures)
                if (const auto path = textures->find(surface.Texture); path != textures->end())
                    material.BaseColorTexturePath = path->second; // (the renderer resolves it as an imported mesh's texture)
            geometry.Submeshes.push_back(std::move(data));
            geometry.Materials.push_back(material);
        }
    }

    void VoxelChunkMeshes::Build(std::shared_ptr<const Voxel::VoxelSceneWorld> world, std::shared_ptr<const Voxel::VoxelWorld> snapshot,
                                 std::shared_ptr<const ankerl::unordered_dense::set<uint64_t>> fine, std::vector<std::pair<glm::ivec3, int>> coarse)
    {
        const auto start = std::chrono::steady_clock::now();
        // Every full-detail part's rectangles and the corner set over them (worker threads), kept for edits; then every part with faces
        // meshed, and the coarse chunks' meshes. (An endless world: from a snapshot -- the scene's thread keeps streaming the world.)
        const Voxel::VoxelWorld& voxels = snapshot ? *snapshot : *world->World();
        const Voxel::ChunkFilter filter = [fine](const glm::ivec3& chunk) { return !fine || fine->contains(Voxel::ChunkKey(chunk)); };
        auto state = std::make_unique<Voxel::VoxelMeshState>(true); // (with the corner levels: the corner occlusion)
        if (!state->Build(voxels, &m_Cancel, 0, &filter))
            return;
        std::vector<Voxel::VoxelPart> parts;
        for (const glm::ivec3& chunk : state->Chunks())
            for (int p = 0; p < 8; ++p)
                if (!state->Quads({ chunk, p }).empty())
                    parts.push_back({ chunk, p });
        std::vector<PartGeometry> built(parts.size() + coarse.size());
        Voxel::VoxelParallelFor(built.size(), Voxel::VoxelBuildThreads(), [&](size_t i)
        {
            if (m_Cancel)
                return;
            if (i < parts.size())
                built[i] = MeshPart(*state, *world, parts[i], m_TexturePaths.get(), m_Faces);
            else if (const Voxel::VoxelChunk* data = voxels.Find(coarse[i - parts.size()].first))
                built[i] = MeshCoarse(*world, coarse[i - parts.size()].first, *data, coarse[i - parts.size()].second, m_TexturePaths.get(), m_Faces);
        });
        if (m_Cancel)
            return;
        std::erase_if(built, [](const PartGeometry& part) { return part.Submeshes.empty(); });
        // Nearest the origin first (uploaded first, as the brick map's chunks).
        std::sort(built.begin(), built.end(), [](const PartGeometry& a, const PartGeometry& b) { return a.Distance < b.Distance; });
        m_State = std::move(state);
        m_Built = std::move(built);
        m_NextUpload = 0;
        m_BuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        m_Ready.store(true, std::memory_order_release);
    }

    void VoxelChunkMeshes::WaitForBuild()
    {
        if (m_Thread.joinable() && !m_SnapshotBuild)
            m_Thread.join(); // (Sync logs the build: m_Ready is set)
    }

    void VoxelChunkMeshes::AdoptWorld(const std::shared_ptr<const Voxel::VoxelSceneWorld>& world)
    {
        if (world != m_World && world && m_World && world->GpuSource() == m_World->GpuSource())
            m_World = world;
    }

    void VoxelChunkMeshes::OnWorldEdited(const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, const glm::ivec3& editMin,
                                         const glm::ivec3& editMax, const std::vector<glm::ivec3>& changedChunks,
                                         const std::vector<glm::ivec3>& loadedChunks)
    {
        AdoptWorld(world); // (the scene's editable copy, made just before the edit)
        // Not built yet (or for another world): a build reads the world as it is then, the edit included -- unless it reads a snapshot.
        if (world != m_World || (!m_Ready.load(std::memory_order_acquire) && !m_SnapshotBuild))
            return;
        // Chunks the edit loaded get their level first (the full-detail state takes those at level 0 with this edit); coarse chunks it
        // changed are meshed coarse again.
        for (const glm::ivec3& chunk : loadedChunks)
            if (!m_Levels.contains(Voxel::ChunkKey(chunk)) && TakesPart(m_World->World()->Find(chunk)))
                m_Levels[Voxel::ChunkKey(chunk)] = { chunk, DesiredLevel(chunk, -1) };
        // (The glowing or glass voxels only: a chunk with its first one takes part from now on.)
        std::vector<glm::ivec3> lit;
        if (m_Faces != Faces::All)
            for (const glm::ivec3& chunk : changedChunks)
                if (!m_Levels.contains(Voxel::ChunkKey(chunk)) && TakesPart(m_World->World()->Find(chunk)))
                {
                    m_Levels[Voxel::ChunkKey(chunk)] = { chunk, DesiredLevel(chunk, -1) };
                    lit.push_back(chunk);
                }
        for (const std::vector<glm::ivec3>* list : { &changedChunks, &loadedChunks })
            for (const glm::ivec3& chunk : *list)
                if (const auto found = m_Levels.find(Voxel::ChunkKey(chunk)); found != m_Levels.end() && found->second.Level > 0)
                    m_CoarseQueue.insert(found->first);
        if (!lit.empty())
        {
            lit.insert(lit.end(), loadedChunks.begin(), loadedChunks.end());
            m_Changes.AddEdit(editMin, editMax, changedChunks, lit);
        }
        else
            m_Changes.AddEdit(editMin, editMax, changedChunks, loadedChunks);
    }

    void VoxelChunkMeshes::OnWorldStreamed(const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, const std::vector<glm::ivec3>& loaded,
                                           const std::vector<glm::ivec3>& unloaded)
    {
        AdoptWorld(world);
        if (world != m_World || (!m_Ready.load(std::memory_order_acquire) && !m_SnapshotBuild) || (loaded.empty() && unloaded.empty()))
            return;
        for (const glm::ivec3& chunk : unloaded)
            ChunkUnloaded(chunk);
        for (const glm::ivec3& chunk : loaded)
            ChunkLoaded(chunk);
    }

    int VoxelChunkMeshes::DesiredLevel(const glm::ivec3& chunk, int current) const
    {
        if (m_LodVoxels <= 0.0f)
            return 0;
        // The camera's distance to the chunk's box, in voxels; a chunk moves to a finer level a little inside the boundary and to a coarser
        // one a little outside it (no flicker for a camera standing on it).
        const glm::dvec3 lo = glm::dvec3(chunk) * double(Voxel::ChunkSize), hi = lo + double(Voxel::ChunkSize);
        const double d = glm::length(glm::max(glm::max(lo - m_Eye, m_Eye - hi), glm::dvec3(0.0)));
        const double d1 = m_LodVoxels, d2 = 2.0 * m_LodVoxels;
        auto plain = [&](double slack1, double slack2) { return d < d1 + slack1 ? 0 : (d < d2 + slack2 ? 1 : 2); };
        if (current < 0)
            return plain(0.0, 0.0);
        const int finer = plain(-LevelHysteresis, -LevelHysteresis), coarser = plain(LevelHysteresis, LevelHysteresis);
        if (finer < current)
            return finer;
        if (coarser > current)
            return coarser;
        return current;
    }

    void VoxelChunkMeshes::ChunkLoaded(const glm::ivec3& chunk)
    {
        const uint64_t key = Voxel::ChunkKey(chunk);
        if (!TakesPart(m_World->World()->Find(chunk)))
        {
            m_Changes.AddStream({}, { chunk }); // (the neighbours that do mesh their faces against its voxels)
            return;
        }
        const int level = DesiredLevel(chunk, -1);
        m_Levels[key] = { chunk, level };
        if (level == 0)
            m_Changes.AddStream({ chunk }, {});
        else
        {
            m_CoarseQueue.insert(key);
            m_Changes.AddStream({}, { chunk }); // (not in the state: its full-detail neighbours mesh their faces against its voxels)
        }
    }

    void VoxelChunkMeshes::ChunkUnloaded(const glm::ivec3& chunk)
    {
        const uint64_t key = Voxel::ChunkKey(chunk);
        RemoveCoarse(key, chunk);
        ReleaseHeld(key);
        m_Retire.erase(key);
        m_ToCoarse.erase(key);
        m_Levels.erase(key);
        m_Changes.AddStream({}, { chunk });
    }

    void VoxelChunkMeshes::RemoveCoarse(uint64_t chunkKey, const glm::ivec3& chunk)
    {
        const uint64_t coarseKey = CoarseKey(chunk);
        m_CoarseQueue.erase(chunkKey);
        m_Replace.erase(coarseKey);
        if (m_Slots.contains(coarseKey))
            m_Remove.insert(coarseKey);
        if (m_NextUpload < m_Built.size()) // (the build's copy, not uploaded yet)
            m_Built.erase(std::remove_if(m_Built.begin() + static_cast<std::ptrdiff_t>(m_NextUpload), m_Built.end(),
                                         [coarseKey](const PartGeometry& part) { return part.Key == coarseKey; }),
                          m_Built.end());
        for (const std::unique_ptr<UploadBatch>& batch : m_Uploads)
            for (UploadBatch::Entry& entry : batch->Entries)
                entry.Dropped = entry.Dropped || entry.Key == coarseKey;
    }

    void VoxelChunkMeshes::ReleaseHeld(uint64_t chunkKey)
    {
        if (const auto held = m_Held.find(chunkKey); held != m_Held.end())
        {
            m_Remove.insert(held->second.begin(), held->second.end());
            m_Held.erase(held);
        }
    }

    void VoxelChunkMeshes::UpdateLevels()
    {
        // Again when the camera moved a few voxels or the distance changed.
        if (glm::length(m_Eye - m_LevelsEye) < LevelUpdateStep && m_LodVoxels == m_LevelsLod)
            return;
        m_LevelsEye = m_Eye;
        m_LevelsLod = m_LodVoxels;
        for (auto& [key, entry] : m_Levels)
        {
            const int level = DesiredLevel(entry.Chunk, entry.Level);
            if (level == entry.Level)
                continue;
            const int was = entry.Level;
            entry.Level = level;
            if (was == 0)
            {
                // Out of the state (its neighbours mesh against its voxels); its parts stay drawn until its coarse mesh is.
                m_Changes.AddStream({}, { entry.Chunk });
                m_ToCoarse.insert(key);
                m_Retire.erase(key);
                m_CoarseQueue.insert(key);
            }
            else if (level == 0)
            {
                // Into the state; the coarse mesh stays drawn until its parts are.
                m_Changes.AddStream({ entry.Chunk }, {});
                m_CoarseQueue.erase(key);
                m_Replace.erase(CoarseKey(entry.Chunk));
                ReleaseHeld(key);
                m_ToCoarse.erase(key);
                m_Retire[key] = { entry.Chunk, 0, false };
            }
            else
                m_CoarseQueue.insert(key); // (the other coarse level: replaced when made)
        }
        DropStaleBuilt();
    }

    void VoxelChunkMeshes::UpdateRetirements()
    {
        if (m_Retire.empty())
            return;
        ankerl::unordered_dense::set<uint64_t> inFlight;
        for (const std::unique_ptr<UploadBatch>& batch : m_Uploads)
            for (const UploadBatch::Entry& entry : batch->Entries)
                if (!entry.Dropped)
                    inFlight.insert(entry.Key);
        for (auto it = m_Retire.begin(); it != m_Retire.end();)
        {
            bool pending = !it->second.Taken;
            for (int p = 0; p < 8 && !pending; ++p)
            {
                const uint64_t key = PartKey({ it->second.Chunk, p });
                pending = m_Replace.contains(key) || inFlight.contains(key);
            }
            if (pending)
            {
                ++it;
                continue;
            }
            RemoveCoarse(it->first, it->second.Chunk);
            it = m_Retire.erase(it);
        }
    }

    void VoxelChunkMeshes::DropStaleBuilt()
    {
        if (m_NextUpload >= m_Built.size())
            return;
        m_Built.erase(std::remove_if(m_Built.begin() + static_cast<std::ptrdiff_t>(m_NextUpload), m_Built.end(),
                                     [&](const PartGeometry& part)
                                     {
                                         if (m_Remove.contains(part.Key) || m_Replace.contains(part.Key))
                                             return true;
                                         if (part.Level == 0)
                                             return false;
                                         // A coarse chunk's: only while the chunk is still drawn at that level.
                                         const auto found = m_Levels.find(Voxel::ChunkKey(part.Part.Chunk));
                                         return found == m_Levels.end() || found->second.Level != part.Level;
                                     }),
                      m_Built.end());
    }

    void VoxelChunkMeshes::LaunchCoarseTask()
    {
        if (m_CoarseTask.valid() || m_CoarseQueue.empty() || !m_World)
            return;
        // The nearest first; each chunk copied with its level (meshed on a worker below normal priority, all its helper threads too).
        struct Job
        {
            glm::ivec3 Chunk{ 0 };
            int Level = 0;
            double Distance = 0.0;
            std::unique_ptr<Voxel::VoxelChunk> Data;
        };
        std::vector<Job> jobs;
        for (uint64_t key : m_CoarseQueue)
            if (const auto found = m_Levels.find(key); found != m_Levels.end() && found->second.Level > 0)
            {
                const glm::dvec3 centre = (glm::dvec3(found->second.Chunk) + 0.5) * double(Voxel::ChunkSize);
                jobs.push_back({ found->second.Chunk, found->second.Level, glm::length(centre - m_Eye), nullptr });
            }
        m_CoarseQueue.clear();
        std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.Distance < b.Distance; });
        for (size_t i = CoarseChunksPerTask; i < jobs.size(); ++i)
            m_CoarseQueue.insert(Voxel::ChunkKey(jobs[i].Chunk)); // (the rest: next time)
        if (jobs.size() > CoarseChunksPerTask)
            jobs.resize(CoarseChunksPerTask);
        // The copies on the scene's thread within a budget (at least one): 64 chunks took several ms there (the user's profile); the rest
        // waits for the next task.
        NOX_PROFILE_SCOPE("Voxel Chunk Meshes: Coarse Snapshot");
        const Voxel::VoxelWorld& voxels = *m_World->World();
        const auto copyStart = std::chrono::steady_clock::now();
        size_t copied = 0;
        for (; copied < jobs.size(); ++copied)
        {
            if (copied > 0 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - copyStart).count() > CoarseCopyMs)
                break;
            if (const Voxel::VoxelChunk* data = voxels.Find(jobs[copied].Chunk))
                jobs[copied].Data = std::make_unique<Voxel::VoxelChunk>(*data);
        }
        for (size_t i = copied; i < jobs.size(); ++i)
            m_CoarseQueue.insert(Voxel::ChunkKey(jobs[i].Chunk));
        jobs.resize(copied);
        std::erase_if(jobs, [](const Job& job) { return !job.Data; });
        if (jobs.empty())
            return;
        auto shared = std::make_shared<std::vector<Job>>(std::move(jobs));
        m_CoarseTask = std::async(std::launch::async, [world = m_World, textures = m_TexturePaths, shared, faces = m_Faces]()
        {
            Voxel::VoxelLowerThreadPriority();
            NOX_PROFILE_SCOPE("Voxel Chunk Meshes: Coarse Chunks");
            const auto start = std::chrono::steady_clock::now();
            CoarseResult result;
            result.Geometry.resize(shared->size());
            Voxel::VoxelParallelFor(shared->size(), std::min<uint32_t>(Voxel::VoxelBuildThreads(), static_cast<uint32_t>(shared->size())), [&](size_t i)
            {
                const Job& job = (*shared)[i];
                result.Geometry[i] = MeshCoarse(*world, job.Chunk, *job.Data, job.Level, textures.get(), faces);
            });
            result.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            return result;
        });
    }

    void VoxelChunkMeshes::TakeCoarseResult()
    {
        if (!m_CoarseTask.valid())
            return;
        CoarseResult result = m_CoarseTask.get();
        m_LastCoarseMs = result.Milliseconds;
        for (PartGeometry& geometry : result.Geometry)
        {
            // Only for a chunk still drawn at that level (it may have changed level or gone meanwhile: a newer request is queued then).
            const uint64_t chunkKey = Voxel::ChunkKey(geometry.Part.Chunk);
            const auto found = m_Levels.find(chunkKey);
            if (found == m_Levels.end() || found->second.Level != geometry.Level || geometry.Level == 0)
                continue;
            if (geometry.Submeshes.empty())
            {
                RemoveCoarse(chunkKey, geometry.Part.Chunk); // (no faces at this level)
                ReleaseHeld(chunkKey);
                m_ToCoarse.erase(chunkKey);
                continue;
            }
            m_Remove.erase(geometry.Key);
            m_Replace[geometry.Key] = std::move(geometry);
        }
        DropStaleBuilt();
    }

    void VoxelChunkMeshes::TakeTaskResult()
    {
        if (!m_Task.valid())
            return;
        TaskResult result = m_Task.get();
        for (const Voxel::VoxelPart& part : result.Removed)
        {
            m_Replace.erase(PartKey(part));
            const uint64_t chunkKey = Voxel::ChunkKey(part.Chunk);
            if (m_ToCoarse.contains(chunkKey) && m_Slots.contains(PartKey(part)))
                m_Held[chunkKey].push_back(PartKey(part)); // (drawn until the chunk's coarse mesh is)
            else
                m_Remove.insert(PartKey(part));
        }
        for (auto& [_, retire] : m_Retire)
            if (retire.Task == result.Serial)
                retire.Taken = true;
        for (PartGeometry& geometry : result.Geometry)
        {
            m_Remove.erase(PartKey(geometry.Part));
            m_Replace[PartKey(geometry.Part)] = std::move(geometry); // (a later task's geometry replaces an earlier one still waiting)
        }
        // A part still waiting for its first upload is stale now: the build's copy is skipped (an upload in flight is older: the new
        // geometry is published after it).
        if (!result.Removed.empty() || !result.Geometry.empty())
            DropStaleBuilt();
        m_PartsRemeshed += result.Parts;
        m_LastEditMs = result.Milliseconds;
        m_LastMeshingMs = result.MeshingMs;
        m_LastTaskParts = result.Parts;
    }

    void VoxelChunkMeshes::LaunchTask()
    {
        if (m_Task.valid() || m_Changes.Empty() || !m_State || !m_World)
            return;
        // The candidates and the snapshot here (the world as it is now), the meshing, the state and the changed parts' meshes on a worker.
        const auto takeStart = std::chrono::steady_clock::now();
        auto task = std::make_shared<Voxel::VoxelMeshChanges::Task>(m_Changes.TakeTask(*m_World->World(), ChunksPerTask, &m_FineFilter));
        m_FrameTakeMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - takeStart).count();
        m_FrameSnapshotChunks += task->SnapshotChunks;
        const uint64_t serial = ++m_TaskSerial;
        for (const glm::ivec3& chunk : task->Loaded) // (a coarse mesh waiting for these chunks' parts: they come with this task)
            if (const auto retire = m_Retire.find(Voxel::ChunkKey(chunk)); retire != m_Retire.end() && retire->second.Task == 0)
                retire->second.Task = serial;
        m_Task = std::async(std::launch::async, [state = m_State.get(), world = m_World, textures = m_TexturePaths, task, serial, faces = m_Faces]()
        {
            Voxel::VoxelLowerThreadPriority(); // (and its helper threads: the main thread keeps its core)
            const auto start = std::chrono::steady_clock::now();
            TaskResult result;
            std::vector<Voxel::VoxelPart> dirty;
            {
                NOX_PROFILE_SCOPE("Voxel Chunk Meshes: Mesh Parts");
                dirty = Voxel::VoxelMeshChanges::Run(*state, *task, &result.Removed);
            }
            result.MeshingMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            NOX_PROFILE_SCOPE("Voxel Chunk Meshes: Part Meshes");
            result.Geometry.resize(dirty.size());
            Voxel::VoxelParallelFor(dirty.size(), std::min<uint32_t>(Voxel::VoxelBuildThreads(), static_cast<uint32_t>(std::max<size_t>(dirty.size(), 1))),
                                    [&](size_t i) { result.Geometry[i] = MeshPart(*state, *world, dirty[i], textures.get(), faces); });
            result.Parts = task->Parts.size();
            result.Serial = serial;
            result.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            return result;
        });
    }

    void VoxelChunkMeshes::ReplaceParts(Renderer& renderer)
    {
        NOX_PROFILE_SCOPE("Voxel Chunk Meshes: Replace Parts");
        const auto replaceStart = std::chrono::steady_clock::now();
        // Parts that left with their chunks: at once. The old instances go first, then the old meshes: a mesh's geometry released while
        // instances still use it frees those instances in the GPU scene itself (UnloadMeshGeometry), and removing them again afterwards
        // freed their ids twice -- new instances then took ids other parts still used, and those parts vanished (the user's holes in the
        // floor).
        if (!m_Remove.empty())
        {
            std::vector<uint32_t> instances;
            for (uint64_t key : m_Remove)
                if (auto found = m_Slots.find(key); found != m_Slots.end())
                {
                    instances.insert(instances.end(), found->second.Instances.begin(), found->second.Instances.end());
                    found->second.Instances.clear();
                }
            if (!instances.empty())
                renderer.RemoveMeshInstances(instances);
            for (uint64_t key : m_Remove)
                m_Slots.erase(key); // (its mesh freed unless a copy still shares it)
            if (!m_Fading.empty())
            {
                std::vector<uint32_t> fadingInstances;
                std::vector<Fading> gone;
                std::erase_if(m_Fading, [&](Fading& fading)
                {
                    if (!m_Remove.contains(fading.Key))
                        return false;
                    fadingInstances.insert(fadingInstances.end(), fading.Instances.begin(), fading.Instances.end());
                    gone.push_back(std::move(fading));
                    return true;
                });
                if (!fadingInstances.empty())
                    renderer.RemoveMeshInstances(fadingInstances);
                gone.clear(); // (instances first, then the meshes)
            }
            for (const std::unique_ptr<UploadBatch>& batch : m_Uploads)
                for (UploadBatch::Entry& entry : batch->Entries)
                    entry.Dropped = entry.Dropped || m_Remove.contains(entry.Key);
            m_Remove.clear();
        }
        FinishUploads(renderer, false);
        UpdateFading(renderer, !renderer.IsSceneTlasUsed());
        UpdateRetirements();
        BeginUploads(renderer);
        m_FrameReplaceMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - replaceStart).count();
    }

    void VoxelChunkMeshes::UpdateFading(Renderer& renderer, bool all)
    {
        if (m_Fading.empty())
            return;
        // The instances first, then the old meshes (a mesh's geometry released under its instances frees them in the GPU scene, and
        // removing them afterwards freed their ids twice -- see ReplaceParts).
        std::vector<uint32_t> instances;
        std::vector<Fading> done;
        std::erase_if(m_Fading, [&](Fading& fading)
        {
            bool traced = all || !fading.New;
            if (!traced)
            {
                traced = true;
                for (const MeshHandle& handle : fading.New->Mesh->m_SubMeshes)
                    traced = traced && renderer.IsMeshRayTraced(handle);
            }
            if (!traced)
                return false;
            instances.insert(instances.end(), fading.Instances.begin(), fading.Instances.end());
            done.push_back(std::move(fading));
            return true;
        });
        if (!instances.empty())
            renderer.RemoveMeshInstances(instances);
        done.clear(); // (the old meshes go now)
    }

    void VoxelChunkMeshes::BeginUploads(Renderer& renderer)
    {
        if (m_Uploads.size() >= UploadBatchesInFlight || (m_Replace.empty() && m_NextUpload >= m_Built.size()) || !Project::GetActive())
            return;
        NOX_PROFILE_SCOPE("Voxel Chunk Meshes: Begin Uploads");
        const auto start = std::chrono::steady_clock::now();
        auto batch = std::make_unique<UploadBatch>();
        // A part's ranges and staging; none taken when the staging ring is full (it is tried again next frame -- never a wait here).
        auto begin = [&](const PartGeometry& geometry) -> bool
        {
            if (!batch->Entries.empty() && (batch->Triangles + geometry.Triangles > UploadTrianglesPerFrame ||
                                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > BeginUploadsMs))
                return false;
            std::vector<MeshUpload> uploads;
            for (const MeshData& data : geometry.Submeshes)
            {
                std::optional<MeshUpload> upload = renderer.BeginMeshUpload(data, true, false);
                if (!upload)
                {
                    for (const MeshUpload& begun : uploads)
                        Renderer::AbandonMeshUpload(begun);
                    return false;
                }
                uploads.push_back(std::move(*upload));
            }
            UploadBatch::Entry& entry = batch->Entries.emplace_back();
            entry.Key = geometry.Key;
            entry.Uploads = std::move(uploads);
            batch->Triangles += geometry.Triangles;
            return true;
        };
        // The changed parts first (they replace what is drawn), then the build's.
        // Nearest the camera first (what is in front of it, not the far edge: the user saw the land under the camera before the land ahead).
        bool full = false;
        std::vector<uint64_t> taken;
        std::vector<std::pair<double, uint64_t>> order;
        order.reserve(m_Replace.size());
        for (const auto& [key, geometry] : m_Replace)
        {
            const glm::dvec3 centre = (glm::dvec3(geometry.Part.Chunk) + 0.5) * double(Voxel::ChunkSize);
            order.emplace_back(glm::length(centre - m_Eye), key);
        }
        std::sort(order.begin(), order.end());
        for (const auto& [_, key] : order)
        {
            PartGeometry& geometry = m_Replace[key];
            if (!begin(geometry))
            {
                full = true;
                break;
            }
            batch->Entries.back().Geometry = std::move(geometry);
            taken.push_back(key);
        }
        for (uint64_t key : taken)
            m_Replace.erase(key);
        while (!full && m_NextUpload < m_Built.size())
        {
            if (!begin(m_Built[m_NextUpload]))
                break;
            batch->Entries.back().Geometry = std::move(m_Built[m_NextUpload]);
            ++m_NextUpload;
        }
        if (m_NextUpload >= m_Built.size() && !m_Built.empty())
        {
            m_Built.clear(); // (all begun)
            m_NextUpload = 0;
        }
        if (batch->Entries.empty())
            return;
        // Each part's vertices packed into its staging (and its CPU copy freed) by a job of its own: the jobs own the entries until done.
        batch->Writes.reserve(batch->Entries.size());
        for (UploadBatch::Entry& entry : batch->Entries)
        {
            UploadBatch::Entry* written = &entry;
            batch->Writes.push_back(NoxTasks::JobSystem::Get().Async("Write Voxel Chunk Mesh", NoxTasks::JobPriority::Normal,
                                                                     [written](const NoxTasks::CancellationToken&)
            {
                NOX_PROFILE_SCOPE("Write Voxel Chunk Mesh");
                for (size_t s = 0; s < written->Uploads.size(); ++s)
                    Renderer::WriteMeshUpload(written->Geometry.Submeshes[s], written->Uploads[s]);
                written->Geometry.Submeshes = {};
                return true;
            }));
        }
        m_Uploads.push_back(std::move(batch));
    }

    void VoxelChunkMeshes::FinishUploads(Renderer& renderer, bool wait)
    {
        // In order (a later batch may hold newer geometry of the same part), each once all its parts are packed.
        while (!m_Uploads.empty() && (wait || m_Uploads.front()->Written()))
        {
            NOX_PROFILE_SCOPE("Voxel Chunk Meshes: Publish Uploads");
            std::unique_ptr<UploadBatch> batch = std::move(m_Uploads.front());
            m_Uploads.pop_front();
            batch->Wait();
            // The replaced parts' old instances first, then their old meshes (as for removed parts above). While the scene is ray traced
            // the old mesh stays in the ray tracing scene (no longer drawn) until the new one's BLAS is built (UpdateFading): rays never
            // miss the part meanwhile (the user's dark, unsettled lighting while flying).
            const bool keepTraced = renderer.IsSceneTlasUsed();
            ankerl::unordered_dense::map<uint64_t, size_t> fadingOf;
            std::vector<uint32_t> instances, toRayOnly;
            for (const UploadBatch::Entry& entry : batch->Entries)
                if (!entry.Dropped)
                    if (auto found = m_Slots.find(entry.Key); found != m_Slots.end())
                    {
                        if (keepTraced && found->second.Mesh && !found->second.Instances.empty())
                        {
                            if (m_Faces != Faces::Glowing)
                                toRayOnly.insert(toRayOnly.end(), found->second.Instances.begin(), found->second.Instances.end());
                            fadingOf[entry.Key] = m_Fading.size();
                            m_Fading.push_back({ entry.Key, found->second.Mesh, std::move(found->second.Instances), nullptr });
                        }
                        else
                            instances.insert(instances.end(), found->second.Instances.begin(), found->second.Instances.end());
                        found->second.Instances.clear();
                    }
            if (!instances.empty())
                renderer.RemoveMeshInstances(instances);
            if (!toRayOnly.empty())
                renderer.SetMeshInstancesRayTracedOnly(toRayOnly, true);
            for (UploadBatch::Entry& entry : batch->Entries)
            {
                if (entry.Dropped)
                {
                    for (const MeshUpload& upload : entry.Uploads)
                        Renderer::AbandonMeshUpload(upload);
                    continue;
                }
                // A memory StaticMesh (as DynamicMeshes makes them); none when the part has no faces now.
                std::shared_ptr<PartMesh> part;
                if (!entry.Uploads.empty())
                {
                    part = std::make_shared<PartMesh>();
                    part->Mesh = CreateRef<StaticMesh>();
                    for (const MeshUpload& upload : entry.Uploads)
                    {
                        renderer.EndMeshUpload(upload, true); // (the next frame waits for the copies: published now)
                        part->Mesh->m_SubMeshes.push_back(renderer.PublishMesh(upload));
                        part->Mesh->m_SubmeshNames.push_back("Voxel Surface");
                    }
                    part->Mesh->m_Materials = entry.Geometry.Materials;
                    part->Mesh->m_MaterialAssets.assign(entry.Uploads.size(), AssetHandle(0));
                    part->Handle = AssetHandle();
                    Project::GetActiveAssetManager().AddMemoryAsset(part->Handle, Ref<Asset>(part->Mesh));
                    part->Quads = entry.Geometry.Quads;
                    part->Triangles = entry.Geometry.Triangles;
                }
                m_Slots.erase(entry.Key); // (the old mesh freed unless a copy still shares it -- or kept fading)
                if (const auto fading = fadingOf.find(entry.Key); fading != fadingOf.end())
                    m_Fading[fading->second].New = part;
                if (part)
                    m_Slots[entry.Key].Mesh = std::move(part);
                if ((entry.Key & CoarseBit) != 0) // (a coarse mesh drawn: the full-detail parts kept for it go next frame)
                {
                    const uint64_t chunkKey = Voxel::ChunkKey(entry.Geometry.Part.Chunk);
                    ReleaseHeld(chunkKey);
                    m_ToCoarse.erase(chunkKey);
                }
            }
            m_FrameReplacedParts += batch->Entries.size();
            m_FrameReplacedTriangles += batch->Triangles;
        }
    }

    std::shared_ptr<VoxelChunkMeshes> VoxelChunkMeshes::CloneForEditing(Renderer* renderer)
    {
        WaitForBuild();
        if (!m_Ready.load(std::memory_order_acquire) || !m_State)
            return nullptr;
        TakeTaskResult(); // (the task in flight changes m_State: done first; its parts wait in m_Replace for both)
        TakeCoarseResult();
        // The uploads in flight: published into the shared slots (the copy then shares them too); old meshes kept for the rays: gone.
        if (renderer)
        {
            FinishUploads(*renderer, true);
            UpdateFading(*renderer, true);
        }
        else
        {
            DropUploads();
            m_Fading.clear();
        }
        auto copy = std::make_shared<VoxelChunkMeshes>();
        copy->m_World = m_World;
        copy->m_TexturePaths = m_TexturePaths;
        copy->m_State = std::make_unique<Voxel::VoxelMeshState>(*m_State);
        copy->m_Built.assign(m_Built.begin() + static_cast<std::ptrdiff_t>(m_NextUpload), m_Built.end()); // (not uploaded yet: both need them)
        copy->m_BuildMs = m_BuildMs;
        copy->m_Slots = m_Slots;         // (the parts' meshes shared)
        for (auto& [_, slot] : m_Slots)  // (the instances drawn now are the copy's: this one registers again when its scene is drawn)
            slot.Instances.clear();
        copy->m_Changes = m_Changes;
        copy->m_Replace = m_Replace;
        copy->m_Remove = m_Remove;
        copy->m_EntityID = m_EntityID;
        copy->m_Faces = m_Faces;
        copy->m_PartsRemeshed = m_PartsRemeshed;
        copy->m_Levels = m_Levels; // (its own m_FineFilter reads its own levels)
        copy->m_LodVoxels = m_LodVoxels;
        copy->m_Eye = m_Eye;
        copy->m_LevelsEye = m_LevelsEye;
        copy->m_LevelsLod = m_LevelsLod;
        copy->m_CoarseQueue = m_CoarseQueue;
        copy->m_ToCoarse = m_ToCoarse;
        copy->m_Held = m_Held;
        copy->m_Retire = m_Retire;
        for (auto& [_, retire] : copy->m_Retire) // (no task of the copy's own carries them yet: taken as soon as its first task is)
            retire.Taken = retire.Taken || retire.Task != 0;
        copy->m_TaskSerial = m_TaskSerial;
        copy->m_Ready.store(true, std::memory_order_release);
        return copy;
    }

    void VoxelChunkMeshes::Sync(Renderer& renderer, const std::shared_ptr<const Voxel::VoxelSceneWorld>& world, bool wanted, int32_t entityID,
                                bool rebound, Faces faces)
    {
        m_FrameTakeMs = m_FrameReplaceMs = 0.0; // (this frame's cost, logged at the end when high)
        m_FrameSnapshotChunks = m_FrameReplacedParts = 0;
        m_FrameReplacedTriangles = 0;
        if (rebound)
            for (auto& [_, slot] : m_Slots)
                slot.Instances.clear(); // (the renderer dropped them)
        const bool other = wanted && faces != m_Faces; // (other faces: built again)
        if (world)
        {
            // Drawn: the chunk meshes' own LOD distance. Glass: full detail everywhere (few faces).
            // The glowing faces: the levels of the boxes they lie on (VoxelRayScene::DesiredLevel:
            // a little past the bricks' fade band, its end at 1.25 LOD Distance and the hysteresis).
            const float brickLod = renderer.GetVoxelLodDistance();
            const Faces next = other ? faces : m_Faces;
            m_LodVoxels = next == Faces::Glass ? 0.0f : next == Faces::Glowing ? (brickLod > 0.0f ? brickLod * 1.25f + 2.0f * static_cast<float>(LevelHysteresis) : 0.0f)
                                        : renderer.GetVoxelMeshLodDistance();
            m_Eye = renderer.GetCameraWorldPosition() / static_cast<double>(WorldUnits::FromMeters(world->Desc().VoxelSize));
        }
        // Another world (or none): the old meshes go.
        if (world != m_World || other)
        {
            m_Cancel = true;
            if (m_Thread.joinable())
                m_Thread.join();
            m_Cancel = false;
            Release(&renderer);
            m_Ready = false;
            m_World = world;
            m_Faces = other ? faces : m_Faces;
            m_TexturePaths.reset();
        }
        if (!m_World || !m_World->IsReady())
        {
            RemoveInstances(renderer);
            return;
        }
        if (wanted && !m_Ready && !m_Thread.joinable())
        {
            // The block textures' paths, for the workers (the asset registry is the main thread's).
            auto paths = std::make_shared<ankerl::unordered_dense::map<uint64_t, std::string>>();
            const Voxel::VoxelMaterialTable& table = m_World->MaterialTable();
            for (size_t id = 1; id < table.Size(); ++id)
            {
                const Voxel::VoxelMaterial& material = table.Get(static_cast<Voxel::MaterialId>(id));
                for (const uint64_t handle : { material.TopTexture, material.SideTexture, material.BottomTexture })
                    if (handle != 0 && !paths->contains(handle) && AssetManager::IsAssetHandleValid(handle))
                        paths->emplace(handle, AssetManager::GetMetadata(handle).FilePath.generic_string());
            }
            m_TexturePaths = std::move(paths);
            // An endless world keeps changing while the build runs: it reads a copy of the chunks (made here, once), and the changes from
            // now on are queued for the first task.
            std::shared_ptr<const Voxel::VoxelWorld> snapshot;
            if (m_World->Desc().Streaming)
            {
                const auto copyStart = std::chrono::steady_clock::now();
                auto voxels = std::make_shared<Voxel::VoxelWorld>(m_World->World()->Settings());
                voxels->SetClear(m_World->World()->ClearShared());
                if (m_Faces != Faces::All) // (the chunks that take part and those around them)
                    m_World->World()->ForEachChunk([&](const glm::ivec3& position, const Voxel::VoxelChunk& chunk)
                    {
                        if (!TakesPart(&chunk))
                            return;
                        for (int i = 0; i < 27; ++i)
                        {
                            const glm::ivec3 around = position + glm::ivec3(i % 3, i / 3 % 3, i / 9) - 1;
                            if (const Voxel::VoxelChunk* source = m_World->World()->Find(around); source && !voxels->Find(around))
                                voxels->Insert(around, std::make_unique<Voxel::VoxelChunk>(*source));
                        }
                    });
                else
                    m_World->World()->ForEachChunk([&voxels](const glm::ivec3& position, const Voxel::VoxelChunk& chunk)
                    {
                        voxels->Insert(position, std::make_unique<Voxel::VoxelChunk>(chunk));
                    });
                snapshot = voxels;
                m_SnapshotBuild = true;
                m_Changes.Clear();
                NOX_CORE_INFO("Voxel World chunk meshes: an endless world's {} chunks copied for the build in {:.0f} ms", voxels->ChunkCount(),
                              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - copyStart).count());
            }
            // Every chunk's level for the camera now: the build meshes the full-detail ones into the state, the others coarse.
            m_Levels.clear();
            auto fine = std::make_shared<ankerl::unordered_dense::set<uint64_t>>();
            std::vector<std::pair<glm::ivec3, int>> coarse;
            (snapshot ? *snapshot : *m_World->World()).ForEachChunk([&](const glm::ivec3& chunk, const Voxel::VoxelChunk& data)
            {
                if (!TakesPart(&data))
                    return;
                const int level = DesiredLevel(chunk, -1);
                m_Levels[Voxel::ChunkKey(chunk)] = { chunk, level };
                if (level == 0)
                    fine->insert(Voxel::ChunkKey(chunk));
                else
                    coarse.emplace_back(chunk, level);
            });
            m_LevelsEye = m_Eye;
            m_LevelsLod = m_LodVoxels;
            m_Thread = std::thread([this, built = m_World, snapshot, fine, coarse = std::move(coarse)]() mutable
            {
                Voxel::VoxelLowerThreadPriority(); // (the editor stays responsive while it builds)
                Build(built, snapshot, fine, std::move(coarse));
            });
        }
        if (!m_Ready.load(std::memory_order_acquire))
        {
            RemoveInstances(renderer);
            return;
        }
        if (m_Thread.joinable())
            m_Thread.join();
        m_SnapshotBuild = false;
        if (m_BuildMs > 0.0)
        {
            uint64_t quads = 0, triangles = 0;
            for (const PartGeometry& part : m_Built)
            {
                quads += part.Quads;
                triangles += part.Triangles;
            }
            size_t coarse = 0;
            for (const auto& [_, entry] : m_Levels)
                coarse += entry.Level > 0;
            NOX_CORE_INFO("Voxel World {}: {} meshes ({} chunks coarse, LOD Distance {:.0f} voxels), {} quads ({} triangles) built in {:.0f} ms",
                          m_Faces == Faces::Glowing ? "glowing faces for the ray traced lights" : m_Faces == Faces::Glass ? "glass" : "chunk meshes", m_Built.size(), coarse, m_LodVoxels, quads, triangles, m_BuildMs);
            m_BuildMs = -m_BuildMs; // (logged; GetStats reports its magnitude)
        }

        // Edits and stream steps into the meshing state on a worker (also while not drawn: the meshes stay current): the task in flight
        // taken when done, the next one launched with everything queued since.
        if (m_Task.valid() && m_Task.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            TakeTaskResult();
        UpdateLevels();
        LaunchTask();
        if (m_CoarseTask.valid() && m_CoarseTask.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            TakeCoarseResult();
        LaunchCoarseTask();

        if (!wanted)
        {
            RemoveInstances(renderer);
            return;
        }
        if (entityID != m_EntityID)
        {
            RemoveInstances(renderer);
            m_EntityID = entityID;
        }

        // Changed parts and the build's parts onto the GPU, a batch a frame (each replacing its old mesh and instances); parts that left
        // with their chunks at once.
        ReplaceParts(renderer);

        // Their instances: the Voxel World entity's (picking selects it).
        std::vector<AssetHandle> missing;
        for (auto& [_, slot] : m_Slots)
        {
            if (!slot.Mesh || !slot.Instances.empty())
                continue;
            // Every submesh (each surface class): MeshComponent's default draws only the first -- which left every face but the grass out
            // on the user's first run (the dirt and stone faces showed as holes).
            MeshComponent component(slot.Mesh->Handle);
            component.SubmeshCount = UINT32_MAX;
            renderer.AddMeshInstances(glm::dmat4(1.0), component, nullptr, entityID, slot.Instances, missing, false, m_Faces == Faces::Glowing);
        }

        // A slow frame said in the Output Log (at most once a second): where the scene thread's time went.
        const double frameMs = m_FrameTakeMs + m_FrameReplaceMs;
        if (frameMs > 6.0 && std::chrono::steady_clock::now() - m_LastSlowLog > std::chrono::seconds(1))
        {
            m_LastSlowLog = std::chrono::steady_clock::now();
            NOX_CORE_INFO("Voxel World chunk meshes: {:.1f} ms this frame -- snapshot of {} chunks {:.1f} ms, {} parts ({} triangles) replaced "
                          "{:.1f} ms; the last worker task {:.0f} ms for {} parts ({:.0f} ms of it meshing, the rest their meshes); {} parts waiting",
                          frameMs, m_FrameSnapshotChunks, m_FrameTakeMs, m_FrameReplacedParts, m_FrameReplacedTriangles, m_FrameReplaceMs,
                          m_LastEditMs, m_LastTaskParts, m_LastMeshingMs, m_Replace.size());
        }
    }

    VoxelChunkMeshes::Stats VoxelChunkMeshes::GetStats() const
    {
        Stats stats;
        stats.Building = m_World && !m_Ready.load(std::memory_order_acquire) && m_Thread.joinable();
        if (!m_Ready.load(std::memory_order_acquire))
            return stats;
        bool registered = !m_Slots.empty();
        for (const auto& [_, slot] : m_Slots)
        {
            if (!slot.Mesh)
                continue;
            ++stats.Uploaded;
            stats.Quads += slot.Mesh->Quads;
            stats.Triangles += slot.Mesh->Triangles;
            registered = registered && !slot.Instances.empty();
        }
        size_t waiting = m_Built.size() - std::min(m_NextUpload, m_Built.size());
        for (const std::unique_ptr<UploadBatch>& batch : m_Uploads)
            for (const UploadBatch::Entry& entry : batch->Entries)
                if (!entry.Dropped && !entry.Uploads.empty() && !m_Slots.contains(entry.Key))
                {
                    ++waiting; // (a new part in flight)
                    stats.Quads += entry.Geometry.Quads;
                    stats.Triangles += entry.Geometry.Triangles;
                }
        stats.Parts = stats.Uploaded + static_cast<uint32_t>(waiting);
        for (size_t i = m_NextUpload; i < m_Built.size(); ++i)
        {
            stats.Quads += m_Built[i].Quads;
            stats.Triangles += m_Built[i].Triangles;
        }
        stats.BuildMs = std::abs(m_BuildMs);
        stats.Drawn = waiting == 0 && registered;
        stats.PartsRemeshed = m_PartsRemeshed;
        stats.LastEditMs = m_LastEditMs;
        for (const auto& [_, entry] : m_Levels)
            stats.CoarseChunks += entry.Level > 0 ? 1u : 0u;
        return stats;
    }
}
