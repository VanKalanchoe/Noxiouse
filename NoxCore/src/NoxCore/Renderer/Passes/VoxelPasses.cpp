// The voxel world's passes (docs/plans/Voxel_Plan_2026-11.md §5 GPU side, VX2; shaders Voxel.slang + VoxelCommon.slang): uploads of the scene's
// voxel world (Voxel/VoxelSceneWorld.h packs it on a worker thread), and its primary visibility into the visibility buffer and depth --
// candidate (a) brick boxes in the meshes' two culling phases, or candidate (b) compute rays -- which the G-buffer resolve turns into
// G-buffer pixels like any mesh's. Nothing is recorded or allocated while the scene has no Voxel World component.
#include "NoxCore/Renderer/Renderer.h"

#include "FrameGraphResources.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_time.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <map>

namespace Nox
{
    namespace
    {
        namespace Gpu = Voxel::Gpu;

        // The CPU packing (VoxelGpuData.h) and the shaders read the same words.
        static_assert(shaderio::VOXEL_ENTRY_UNIFORM == Gpu::EntryUniform && shaderio::VOXEL_ENTRY_FULL == Gpu::EntryFull &&
                      shaderio::VOXEL_ENTRY_PAYLOAD == Gpu::EntryPayload && shaderio::VOXEL_MASK_WORDS == Gpu::MaskWords &&
                      shaderio::VOXEL_BRICK_WIDTH_SHIFT == Gpu::BrickWidthShift && shaderio::VOXEL_NO_CHUNK == Gpu::NoChunk);
        static_assert(sizeof(shaderio::GpuVoxelChunk) == sizeof(Gpu::ChunkRecord) && sizeof(shaderio::GpuVoxelMaterial) == sizeof(Gpu::Material));
        static_assert(sizeof(shaderio::VoxelCullCounts) == 16 * sizeof(uint32_t));

        // A brick's diagonal and the near plane's distance: a brick closer than this to the camera may lose faces to the near plane,
        // so it is drawn with all six (the near list).
        constexpr float NearMarginVoxels = 2.0f;

        void fillVoxelHiZ(const RenderGraph& graph, const RGPassContext& context, RGTexture hiZ, shaderio::PushConstantVoxelCull& push)
        {
            push.hiZTextureIndex = 0xFFFFFFFF;
            if (!hiZ.IsValid())
                return;
            push.hiZTextureIndex = context.Slot(hiZ);
            const nri::RGTextureKey& key = graph.GetTextureKey(hiZ);
            push.hiZWidth = key.Width;
            push.hiZHeight = key.Height;
            push.hiZMipCount = key.MipLevels;
        }
    }

    void Renderer::createVoxelPipelines(bool forceCompile)
    {
        auto compute = [&](const char* entry)
        {
            nri::PipelineDesc desc{};
            desc.type = NRI_PIPELINE_COMPUTE;
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = entry, .sourcePath = "assets/shaders/Voxel.slang" });
            return m_device.createPipeline(desc, m_shaderCompiler.handle());
        };
        auto graphics = [&](const char* task, const char* mesh, const char* fragment)
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = { NRI_FORMAT_R32G32_UINT }; // the visibility buffer
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = task, .sourcePath = "assets/shaders/Voxel.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = mesh, .sourcePath = "assets/shaders/Voxel.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = fragment, .sourcePath = "assets/shaders/Voxel.slang" });
            return m_device.createPipeline(desc, m_shaderCompiler.handle());
        };
        m_voxelCullPipeline = compute("cullMain");
        m_voxelCullLatePipeline = compute("cullLateMain");
        m_voxelArgsPipeline = compute("argsMain");
        m_voxelCoveragePipeline = compute("shadowCoverageMain");
        m_voxelRaysPipeline = compute("raysMain");
        m_voxelBrickPipeline = graphics("brickTaskMain", "brickMeshMain", "brickFragMain");
        m_voxelBrickNearPipeline = graphics("brickTaskMain", "brickMeshMain", "brickNearFragMain");
        m_voxelCompositePipeline = graphics("compositeTaskMain", "compositeMeshMain", "compositeFragMain");
        {
            nri::PipelineDesc desc{}; // depth only, as the meshes' shadow pipelines
            desc.forceCompile = forceCompile;
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "brickTaskMain", .sourcePath = "assets/shaders/Voxel.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "brickMeshMain", .sourcePath = "assets/shaders/Voxel.slang" });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "brickShadowFragMain", .sourcePath = "assets/shaders/Voxel.slang" });
            m_voxelShadowPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
            desc.shaders.back().entryPoint = "brickShadowNearFragMain";
            m_voxelShadowNearPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
            // The irradiance volume's probe faces: the capture atlases' formats (Renderer::createIrradianceVolumePipelines).
            desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R16G16B16A16_SFLOAT };
            desc.shaders.back().entryPoint = "brickCaptureFragMain";
            m_voxelCapturePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
            desc.shaders.back().entryPoint = "brickCaptureNearFragMain";
            m_voxelCaptureNearPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
            // The editor's jitter-free entity IDs (R32_SINT, with the display depth) and the selection mask (R16_SFLOAT).
            desc.colorFormats = { NRI_FORMAT_R32_SINT };
            desc.shaders.back().entryPoint = "brickStableFragMain";
            m_voxelStablePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
            desc.shaders.back().entryPoint = "brickStableNearFragMain";
            m_voxelStableNearPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
            desc.colorFormats = { NRI_FORMAT_R16_SFLOAT };
            desc.shaders.back().entryPoint = "brickMaskFragMain";
            m_voxelMaskPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
            // The forward views' targets (HDR colour, entity IDs): unlit from Voxel.slang, lit by the forward shader's lighting
            // (Material_TransparentLit_Mesh.slang voxelForwardFragMain: shadeSurface with the voxel's material).
            desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R32_SINT };
            desc.shaders.back().entryPoint = "brickUnlitFragMain";
            m_voxelUnlitPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
            desc.shaders.back().entryPoint = "brickUnlitNearFragMain";
            m_voxelUnlitNearPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
            m_voxelForwardPipeline = m_device.createPipeline(rasterPassDesc(RayTracingPass::VoxelForward, forceCompile), m_shaderCompiler.handle());
            m_voxelForwardNearPipeline = m_device.createPipeline(rasterPassDesc(RayTracingPass::VoxelForwardNear, forceCompile), m_shaderCompiler.handle());
            createRayTracingPass(RayTracingPass::VoxelForward, forceCompile);
            createRayTracingPass(RayTracingPass::VoxelForwardNear, forceCompile);
        }
        m_voxelPipelinesCreated = true;
    }

    void Renderer::addVoxelRayBuildPass()
    {
        if (!m_voxelRayScene.HasBuilds())
            return;
        m_renderGraph.AddPass("Voxel Boxes BLAS", RGPassFlags::NeverCull, [](RGBuilder&) {},
                              [this](RGPassContext& context) { m_voxelRayScene.RecordBuilds(context.Cmd()); });
    }

    void Renderer::releaseVoxelWorld()
    {
        if (m_voxelBenchmark.Step != 0 && !m_voxels.BricksSkipped) // (bricks skipped: the world stays, uploaded again whole)
        {
            m_voxelVisibility = m_voxelBenchmark.Before;
            m_voxelBenchmark.Step = 0;
            m_voxelBenchmark.Status = "Stopped: the voxel world went away.";
        }
        {
            std::scoped_lock lock(m_deferredReleasesMutex);
            for (nri::Buffer* buffer : { &m_voxels.Pool, &m_voxels.Palettes, &m_voxels.Materials })
                if (*buffer)
                    m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(*buffer) });
            for (std::array<nri::Buffer, 3>* tables : { &m_voxels.Chunks, &m_voxels.BrickTable, &m_voxels.Grid, &m_voxels.SurfaceList, &m_voxels.SkyLight })
                for (nri::Buffer& buffer : *tables)
                    if (buffer)
                        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(buffer) });
        }
        m_voxelRayScene.Release(true);
        m_voxels = VoxelGpuState{};
        m_voxelCounts = {};
        m_voxelHeader = {};
        m_localVoxelCheck = {};
        for (LocalVoxelCheckSlot& slot : m_localVoxelCheckSlots)
            slot.Pending = false;
    }

    void Renderer::raiseVoxelOcclusionVersions(float reachVoxels)
    {
        if (m_voxelOcclusionVersions.empty())
            return;
        // A corner's rays reach that far, a coarse cell's corner lies up to four voxels from the voxel its region is taken from.
        const glm::ivec3 around(static_cast<int32_t>(std::ceil(reachVoxels)) + 5);
        const glm::ivec3 regions(shaderio::VOXEL_OCCLUSION_REGIONS_XZ, shaderio::VOXEL_OCCLUSION_REGIONS_Y, shaderio::VOXEL_OCCLUSION_REGIONS_XZ);
        ++m_voxelOcclusionChange;
        for (const auto& [min, max] : m_voxels.PendingBoxes)
        {
            const glm::ivec3 low = (min - around) >> static_cast<int32_t>(shaderio::VOXEL_OCCLUSION_REGION_SHIFT);
            // (the regions repeat: more of them than there are along an axis are all of them)
            const glm::ivec3 high = glm::min((max + around) >> static_cast<int32_t>(shaderio::VOXEL_OCCLUSION_REGION_SHIFT), low + regions - 1);
            for (int32_t y = low.y; y <= high.y; ++y)
                for (int32_t z = low.z; z <= high.z; ++z)
                    for (int32_t x = low.x; x <= high.x; ++x)
                    {
                        const glm::ivec3 at = glm::ivec3(x, y, z) & (regions - 1);
                        m_voxelOcclusionVersions[at.x + regions.x * (at.z + regions.z * at.y)] = static_cast<uint32_t>(m_voxelOcclusionChange);
                    }
        }
    }

    void Renderer::useVoxelOcclusionCache(shaderio::GpuVoxelWorld& header, uint32_t frameSlot)
    {
        constexpr uint64_t regionCount = uint64_t(shaderio::VOXEL_OCCLUSION_REGIONS_XZ) * shaderio::VOXEL_OCCLUSION_REGIONS_XZ * shaderio::VOXEL_OCCLUSION_REGIONS_Y;
        if (!m_voxelOcclusionCache)
        {
            m_voxelOcclusionCache = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(uint32_t) * 4ull * shaderio::VOXEL_OCCLUSION_BUCKETS,
                                                                           .usage = NRI_BUFFER_USAGE_STORAGE_STATIC });
            m_voxelOcclusionCache.setDebugName("Voxel Occlusion Cache");
            m_voxelOcclusionVersions.assign(regionCount, 0u);
            for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                m_voxelOcclusionVersionBuffers.push_back(m_device.createBuffer(nri::BufferDesc{ .size = sizeof(uint32_t) * regionCount, .usage = NRI_BUFFER_USAGE_UNIFORM }));
                m_voxelOcclusionVersionBuffers.back().setDebugName("Voxel Occlusion Versions");
                m_voxelOcclusionVersionMapped.push_back(m_voxelOcclusionVersionBuffers.back().map(0, sizeof(uint32_t) * regionCount));
            }
        }
        if (m_voxelOcclusionCopied[frameSlot] != m_voxelOcclusionChange)
        {
            memcpy(m_voxelOcclusionVersionMapped[frameSlot], m_voxelOcclusionVersions.data(), sizeof(uint32_t) * regionCount);
            m_voxelOcclusionCopied[frameSlot] = m_voxelOcclusionChange;
        }
        // Another world or a whole upload, the chunks still arriving at the start (no boxes tell of them), another distance: all of it anew.
        uint64_t epoch = m_voxelContentEpoch * 0x9E3779B97F4A7C15ull;
        epoch = (epoch ^ (m_voxels.Filled ? 0ull : m_sceneFrameCounter + 1)) * 0xC2B2AE3D27D4EB4Full;
        epoch = (epoch ^ std::bit_cast<uint32_t>(header.tracedOcclusionDistance)) * 0x9E3779B97F4A7C15ull;
        header.occlusionEpoch = static_cast<uint32_t>(epoch >> 32);
        header.occlusionCacheReference = bufferWriteRef(m_voxelOcclusionCache);
        header.occlusionVersionsReference = bufferReadRef(m_voxelOcclusionVersionBuffers[frameSlot]);
    }

    void Renderer::updateVoxelWorld(uint32_t currentImage)
    {
        m_voxelsDrawn = false;
        m_voxelsInRayTracing = false;
        // (The boxes leave the TLAS in a frame without the voxel tables -- a whole upload: a ray would walk what is not there.)
        const bool boxesBefore = std::exchange(m_voxelBoxesTraced, false);
        struct BoxesChanged
        {
            Renderer& Owner;
            bool Before;
            ~BoxesChanged() { Owner.m_tlasNeedBuild |= Before != Owner.m_voxelBoxesTraced; }
        } const boxesChanged{ *this, boxesBefore };
        m_voxelFrameSpheres.clear();
        m_voxelDrawMode = m_voxelVisibility; // (an endless world with Chunk Meshes too, VX6 part 3)
        uniformData.voxelWorldReference = 0;
        // The scene submits every frame it updates (its world, or none); a frame drawn without a scene update keeps the last one.
        const VoxelWorldSubmission submission = m_voxelSubmission;
        if (!submission.World || !submission.World->IsReady())
        {
            if (m_voxels.World)
                releaseVoxelWorld();
            return;
        }
        if (!m_voxelPipelinesCreated)
            createVoxelPipelines(false);
        readVoxelCounts(currentImage);
        readLocalShadowVoxelCheck(currentImage);

        const Gpu::PackedWorld& packed = submission.World->Packed();
        const uint32_t chunkCount = static_cast<uint32_t>(packed.Chunks.size());
        if (chunkCount == 0)
        {
            if (m_voxels.World)
                releaseVoxelWorld();
            return;
        }

        // Chunk Meshes: the bricks are not uploaded (VoxelGpuState::BricksSkipped); back to a voxel pass, the world is uploaded again whole.
        const bool skipBricks = m_voxelDrawMode == VoxelVisibility::ChunkMeshes;
        if (!skipBricks && m_voxels.BricksSkipped && m_voxels.World)
        {
            NOX_CORE_INFO("Voxel World: drawn by a voxel pass again -- the bricks skipped while Chunk Meshes drew it are uploaded now");
            releaseVoxelWorld(); // (the "new world" path below uploads everything)
        }
        if (skipBricks && m_voxels.World)
            m_voxels.BricksSkipped = true;

        m_voxels.UploadedBytes = 0;
        auto upload = [this](nri::Buffer& destination, const void* data, uint64_t bytes, uint64_t destinationOffset)
        {
            if (bytes == 0)
                return;
            m_voxels.UploadedBytes += bytes;
            const StagingSpan staging = m_uploads.ReserveStaging(bytes);
            memcpy(staging.data, data, bytes);
            m_uploads.CopyToBuffer(staging, 0, bytes, destination, destinationOffset);
            m_uploads.Commit(staging, true); // the next frame reads them (it waits for the copies)
        };

        // The Play copy of the world this one was cloned from, with nothing changed yet: the same contents -- the buffers stay (VX5).
        if (m_voxels.World && submission.World != m_voxels.World && submission.World->GpuSource() == m_voxels.World->GpuSource() &&
            submission.World->Generation() == m_voxels.Generation && submission.World->EditRevision() == m_voxels.EditRevision)
            m_voxels.World = submission.World;

        // The world's GPU writes since `after` (in sequence order) into `buffer` from `source`: sorted, joined where they touch or lie a
        // few words apart (the words between hold what the GPU holds already -- any word changed since is in the log), and uploaded from
        // one staging block with one copy region each and one commit. (An endless world records its pool brick by brick: thousands of
        // writes a streaming step, each uploaded on its own -- a staging block, a copy and a commit each, every one searching the upload
        // manager's live allocations -- took 16-20 ms a step in the user's 1 m world.)
        auto uploadWrites = [this](nri::Buffer& destination, const uint32_t* source, const std::vector<Voxel::VoxelSceneWorld::GpuWrite>& writes,
                                   uint64_t after, uint32_t limit)
        {
            std::vector<std::pair<uint32_t, uint32_t>> ranges; // [first, end) words
            for (auto write = std::lower_bound(writes.begin(), writes.end(), after + 1,
                                               [](const Voxel::VoxelSceneWorld::GpuWrite& w, uint64_t sequence) { return w.Sequence < sequence; });
                 write != writes.end(); ++write)
                if (write->Offset < limit)
                    ranges.emplace_back(write->Offset, write->Offset + std::min(write->Count, limit - write->Offset));
            if (ranges.empty())
                return;
            std::sort(ranges.begin(), ranges.end());
            constexpr uint32_t JoinGap = 64; // words
            std::vector<std::pair<uint32_t, uint32_t>> joined;
            for (const auto& [first, end] : ranges)
                if (!joined.empty() && first <= joined.back().second + JoinGap)
                    joined.back().second = std::max(joined.back().second, end);
                else
                    joined.emplace_back(first, end);
            uint64_t words = 0;
            for (const auto& [first, end] : joined)
                words += end - first;
            const StagingSpan staging = m_uploads.ReserveStaging(words * sizeof(uint32_t));
            uint64_t at = 0;
            for (const auto& [first, end] : joined)
            {
                const uint64_t bytes = uint64_t(end - first) * sizeof(uint32_t);
                memcpy(staging.data + at, source + first, bytes);
                m_uploads.CopyToBuffer(staging, at, bytes, destination, uint64_t(first) * sizeof(uint32_t));
                at += bytes;
            }
            m_uploads.Commit(staging, true);
            m_voxels.UploadedBytes += words * sizeof(uint32_t);
        };

        auto make = [this](uint64_t bytes, const char* name)
        {
            m_voxels.Bytes += std::max<uint64_t>(bytes, 16);
            // (written on the transfer queue while graphics reads the parts already there)
            nri::Buffer buffer = m_device.createBuffer(nri::BufferDesc{ .size = std::max<uint64_t>(bytes, 16), .usage = NRI_BUFFER_USAGE_STORAGE, .sharedAcrossQueues = true });
            buffer.setDebugName(name); // (validation messages and the GPU crash report name it; free without diagnostics)
            return buffer;
        };
        const uint32_t chunkCapacity = std::max<uint32_t>(packed.ChunkCapacity, chunkCount);
        // Copy `table` of the tables (sized for the world's chunk capacity), made when first needed.
        auto ensureTables = [&](uint32_t table)
        {
            static constexpr const char* kNames[3][5] = { { "Voxel Chunks", "Voxel Brick Table", "Voxel Chunk Grid", "Voxel Surface List", "Voxel Sky Light" },
                                                         { "Voxel Chunks (2)", "Voxel Brick Table (2)", "Voxel Chunk Grid (2)", "Voxel Surface List (2)", "Voxel Sky Light (2)" },
                                                         { "Voxel Chunks (3)", "Voxel Brick Table (3)", "Voxel Chunk Grid (3)", "Voxel Surface List (3)", "Voxel Sky Light (3)" } };
            // (The grid grows and moves with streaming, VX6: this copy's grid buffer is made again when the grid outgrows it -- the copy
            // is not read by this frame or the one in flight; the old buffer is released after them.)
            if (m_voxels.Grid[table] && packed.Grid.size() > m_voxels.GridCapacity[table])
            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(m_voxels.Grid[table]) });
                m_voxels.Grid[table] = {};
            }
            if (!m_voxels.Grid[table])
            {
                m_voxels.GridCapacity[table] = std::max<uint64_t>(packed.Grid.size() + packed.Grid.size() / 2, 16);
                m_voxels.Grid[table] = make(sizeof(uint32_t) * m_voxels.GridCapacity[table], kNames[table][2]);
            }
            if (!m_voxels.Chunks[table])
            {
                m_voxels.Chunks[table] = make(sizeof(Gpu::ChunkRecord) * uint64_t(chunkCapacity), kNames[table][0]);
                m_voxels.BrickTable[table] = make(sizeof(uint32_t) * uint64_t(chunkCapacity) * Gpu::BrickTableStride, kNames[table][1]);
                m_voxels.SurfaceList[table] = make(sizeof(uint32_t) * uint64_t(chunkCapacity) * Gpu::BrickTableStride, kNames[table][3]);
                m_voxels.SkyLight[table] = make(sizeof(uint32_t) * uint64_t(chunkCapacity) * Gpu::SkyLightWordsPerChunk, kNames[table][4]);
            }
        };
        // Every table of the world whole into copy `table` (an edit's upload, or a world that was edited before it was uploaded).
        auto uploadTables = [&](uint32_t table)
        {
            ensureTables(table);
            upload(m_voxels.Chunks[table], packed.Chunks.data(), sizeof(Gpu::ChunkRecord) * packed.Chunks.size(), 0);
            if (!skipBricks)
                upload(m_voxels.BrickTable[table], packed.BrickTable.data(), sizeof(uint32_t) * packed.BrickTable.size(), 0);
            upload(m_voxels.Grid[table], packed.Grid.data(), sizeof(uint32_t) * packed.Grid.size(), 0);
            if (!skipBricks)
                upload(m_voxels.SurfaceList[table], packed.SurfaceList.data(), sizeof(uint32_t) * packed.SurfaceList.size(), 0);
            upload(m_voxels.SkyLight[table], packed.SkyLight.data(), sizeof(uint32_t) * packed.SkyLight.size(), 0);
            m_voxels.CopyChunks[table] = chunkCount;
            m_voxels.CopySurface[table] = static_cast<uint32_t>(packed.SurfaceList.size());
            m_voxels.CopyGridMin[table] = packed.GridMin;
            m_voxels.CopyGridSize[table] = packed.GridSize;
            m_voxels.CopyValid[table] = true;
            m_voxels.CopySlotSequence[table] = submission.World->SlotSequence();
            m_voxels.CopyGridSequence[table] = submission.World->GridSequence();
            m_voxels.CopySurfaceSequence[table] = submission.World->SurfaceSequence();
        };
        // What changed since copy `table` was last written (VX6, VoxelSceneWorld::TableChangesSince): the changed slots' records, brick
        // tables and sky light words, the surface list's written ranges, the grid whole if it changed -- or everything for a copy never
        // written or older than the world's log.
        auto uploadChangedTables = [&](uint32_t table)
        {
            const Voxel::VoxelSceneWorld& world = *submission.World;
            const bool gridRemade = !m_voxels.Grid[table] || packed.Grid.size() > m_voxels.GridCapacity[table];
            if (!m_voxels.Chunks[table])
                m_voxels.CopyValid[table] = false;
            ensureTables(table);
            using Table = Voxel::VoxelSceneWorld::Table;
            // Every range of the frame from one staging block, one commit (as uploadWrites: a streaming step changes many slots).
            struct Piece { nri::Buffer* Destination; const void* Source; uint64_t Bytes, Offset; };
            std::vector<Piece> pieces;
            auto upload = [&pieces](nri::Buffer& destination, const void* data, uint64_t bytes, uint64_t destinationOffset)
            {
                if (bytes > 0)
                    pieces.push_back({ &destination, data, bytes, destinationOffset });
            };
            const Voxel::VoxelSceneWorld::TableCopy copy{ m_voxels.CopyValid[table], m_voxels.CopySlotSequence[table], gridRemade ? ~0ull : m_voxels.CopyGridSequence[table],
                                                          m_voxels.CopySurfaceSequence[table] };
            for (const Voxel::VoxelSceneWorld::TableRange& range : world.TableChangesSince(copy))
                switch (range.Which)
                {
                case Table::Chunks:
                    upload(m_voxels.Chunks[table], packed.Chunks.data() + range.First, sizeof(Gpu::ChunkRecord) * range.Count, sizeof(Gpu::ChunkRecord) * range.First);
                    break;
                case Table::BrickTable:
                    if (!skipBricks)
                        upload(m_voxels.BrickTable[table], packed.BrickTable.data() + range.First, sizeof(uint32_t) * range.Count, sizeof(uint32_t) * range.First);
                    break;
                case Table::SkyLight:
                    upload(m_voxels.SkyLight[table], packed.SkyLight.data() + range.First, sizeof(uint32_t) * range.Count, sizeof(uint32_t) * range.First);
                    break;
                case Table::Grid:
                    upload(m_voxels.Grid[table], packed.Grid.data() + range.First, sizeof(uint32_t) * range.Count, sizeof(uint32_t) * range.First);
                    break;
                case Table::SurfaceList:
                    if (!skipBricks)
                        upload(m_voxels.SurfaceList[table], packed.SurfaceList.data() + range.First, sizeof(uint32_t) * range.Count, sizeof(uint32_t) * range.First);
                    break;
                }
            uint64_t total = 0;
            for (const Piece& piece : pieces)
                total += piece.Bytes;
            if (total > 0)
            {
                const StagingSpan staging = m_uploads.ReserveStaging(total);
                uint64_t at = 0;
                for (const Piece& piece : pieces)
                {
                    memcpy(staging.data + at, piece.Source, piece.Bytes);
                    m_uploads.CopyToBuffer(staging, at, piece.Bytes, *piece.Destination, piece.Offset);
                    at += piece.Bytes;
                }
                m_uploads.Commit(staging, true);
                m_voxels.UploadedBytes += total;
            }
            const Voxel::VoxelSceneWorld::TableCopy now = world.TablesState();
            m_voxels.CopyValid[table] = true;
            m_voxels.CopySlotSequence[table] = now.SlotSequence;
            m_voxels.CopyGridSequence[table] = now.GridSequence;
            m_voxels.CopySurfaceSequence[table] = now.SurfaceSequence;
            m_voxels.CopyChunks[table] = chunkCount;
            m_voxels.CopySurface[table] = static_cast<uint32_t>(packed.SurfaceList.size());
            m_voxels.CopyGridMin[table] = packed.GridMin;
            m_voxels.CopyGridSize[table] = packed.GridSize;
        };
        // The pool and palettes' words not on the GPU yet: what grew at their end, and the ranges written in their middle since the
        // last upload (VX6: freed ranges reused -- none a frame in flight reads, the world quarantines them first). A renderer that fell
        // further behind than the world's write log uploads both whole.
        auto uploadAppended = [&]()
        {
            const uint32_t pool = static_cast<uint32_t>(packed.Pool.size()), palettes = static_cast<uint32_t>(packed.Palettes.size());
            const uint32_t poolBefore = m_voxels.PoolUploaded, paletteBefore = m_voxels.PaletteUploaded;
            const Voxel::VoxelSceneWorld& world = *submission.World;
            if (skipBricks)
                ; // (the bricks: not uploaded while Chunk Meshes draw)
            else if (m_voxels.WriteSequence + 1 < world.OldestWriteSequence())
            {
                upload(m_voxels.Pool, packed.Pool.data(), sizeof(uint32_t) * uint64_t(pool), 0);
                upload(m_voxels.Palettes, packed.Palettes.data(), sizeof(uint32_t) * uint64_t(palettes), 0);
            }
            else
            {
                if (pool > poolBefore)
                    upload(m_voxels.Pool, packed.Pool.data() + poolBefore, sizeof(uint32_t) * uint64_t(pool - poolBefore), sizeof(uint32_t) * uint64_t(poolBefore));
                if (palettes > paletteBefore)
                    upload(m_voxels.Palettes, packed.Palettes.data() + paletteBefore, sizeof(uint32_t) * uint64_t(palettes - paletteBefore),
                           sizeof(uint32_t) * uint64_t(paletteBefore));
                uploadWrites(m_voxels.Pool, packed.Pool.data(), world.PoolWrites(), m_voxels.WriteSequence, poolBefore);
                uploadWrites(m_voxels.Palettes, packed.Palettes.data(), world.PaletteWrites(), m_voxels.WriteSequence, paletteBefore);
            }
            m_voxels.PoolUploaded = pool;
            m_voxels.PaletteUploaded = palettes;
            m_voxels.WriteSequence = world.WriteSequence();
        };

        // Back from a Play copy to the world it was made from (Stop, VX6): the buffers stay. The copy's pool and palette writes are written
        // again from this world's words and the tables whole into the drawn copy (the others are taken whole when next used). The GPU
        // waits idle first: the pool is shared, and the last Play frame may still read the ranges written back. (Before, everything was
        // uploaded again -- about 250 MB for a 128 m endless world.)
        if (m_voxels.World && submission.World != m_voxels.World && submission.World->GpuSource() == m_voxels.World->GpuSource() &&
            submission.World->Generation() == m_voxels.Generation && m_voxels.ResidentChunks >= m_voxels.World->Packed().Chunks.size())
        {
            std::vector<Voxel::VoxelSceneWorld::GpuWrite> poolBack, paletteBack;
            if (submission.World->GpuWritesOfCopy(*m_voxels.World, poolBack, paletteBack))
            {
                const auto start = std::chrono::steady_clock::now();
                m_device.waitIdle();
                m_voxels.World = submission.World; // (the copy goes away here)
                ++m_voxelContentEpoch;
                m_voxels.PendingBoxes.clear();
                m_voxels.PendingLost = false;
                m_voxels.EditRevision = submission.World->EditRevision();
                uint64_t words = 0;
                if (skipBricks)
                    poolBack.clear(), paletteBack.clear(); // (the bricks are not on the GPU while Chunk Meshes draw)
                for (const Voxel::VoxelSceneWorld::GpuWrite& write : poolBack)
                {
                    upload(m_voxels.Pool, packed.Pool.data() + write.Offset, sizeof(uint32_t) * uint64_t(write.Count), sizeof(uint32_t) * uint64_t(write.Offset));
                    words += write.Count;
                }
                for (const Voxel::VoxelSceneWorld::GpuWrite& write : paletteBack)
                {
                    upload(m_voxels.Palettes, packed.Palettes.data() + write.Offset, sizeof(uint32_t) * uint64_t(write.Count), sizeof(uint32_t) * uint64_t(write.Offset));
                    words += write.Count;
                }
                m_voxels.PoolUploaded = static_cast<uint32_t>(packed.Pool.size());
                m_voxels.PaletteUploaded = static_cast<uint32_t>(packed.Palettes.size());
                m_voxels.WriteSequence = submission.World->WriteSequence();
                m_voxels.Pending = -1;
                for (uint32_t copy = 0; copy < 3; ++copy)
                    m_voxels.CopyValid[copy] = false;
                uploadTables(m_voxels.Table);
                m_voxels.ResidentChunks = chunkCount;
                NOX_CORE_INFO("Voxel World: back to the editor's world -- {} ranges ({:.1f} MB) of the Play session's written back, the tables {:.1f} MB, in {:.0f} ms",
                              poolBack.size() + paletteBack.size(), words * 4.0 / (1024.0 * 1024.0),
                              (sizeof(Gpu::ChunkRecord) * packed.Chunks.size() + 4.0 * (packed.BrickTable.size() + packed.SkyLight.size() + packed.Grid.size() +
                                                                                       packed.SurfaceList.size())) / (1024.0 * 1024.0),
                              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            }
        }

        // A new world, or the world repacked: buffers of its capacity (room for edits), the materials and the chunk grid at once, the
        // chunks below a few a frame -- or, for a world already edited or repacked (its slots no longer a prefix of every buffer, or a
        // world on screen), everything now.
        if (m_voxels.World != submission.World || m_voxels.Generation != submission.World->Generation())
        {
            const auto wholeStart = std::chrono::steady_clock::now();
            const bool wasShown = m_voxels.World != nullptr;
            releaseVoxelWorld();
            ++m_voxelContentEpoch;
            m_voxels.World = submission.World;
            m_voxels.BricksSkipped = skipBricks;
            m_voxels.Generation = submission.World->Generation();
            m_voxels.EditRevision = submission.World->EditRevision();
            m_voxels.WriteSequence = submission.World->WriteSequence(); // (everything is uploaded from the packed data itself)
            m_voxels.MaterialData = resolveVoxelBlockTextures(*submission.World, m_voxels.TexturesPending, m_voxels.BlockTextures, m_voxels.WantedTextures);
            const std::vector<Gpu::Material>& materials = m_voxels.MaterialData;
            m_voxels.Pool = make(sizeof(uint32_t) * uint64_t(std::max<size_t>(packed.PoolCapacity, packed.Pool.size())), "Voxel Brick Pool");
            m_voxels.Palettes = make(sizeof(uint32_t) * uint64_t(std::max<size_t>(packed.PaletteCapacity, packed.Palettes.size())), "Voxel Palettes");
            m_voxels.Materials = make(sizeof(Gpu::Material) * uint64_t(materials.size()), "Voxel Materials");
            upload(m_voxels.Materials, materials.data(), sizeof(Gpu::Material) * materials.size(), 0);
            // (A repacked world -- an edit ran out of room -- is shown already: everything now, no chunks missing for a few frames.)
            if (!submission.World->PrefixLayoutValid() || submission.World->Generation() > 0)
            {
                uploadTables(0);
                uploadAppended();
                m_voxels.ResidentChunks = chunkCount;
                m_voxels.Filled = true;
                if (wasShown)
                    NOX_CORE_INFO("Voxel World: another world shown -- everything uploaded ({:.1f} MB) in {:.0f} ms", m_voxels.UploadedBytes / (1024.0 * 1024.0),
                                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - wholeStart).count());
                return; // (drawn from the next frame on, when the copies are done)
            }
            ensureTables(0);
            m_voxels.CopyValid[0] = false; // (filled chunk by chunk: taken whole when an edit writes it next)
            m_voxelFillSequence = submission.World->SlotSequence();
            upload(m_voxels.Grid[0], packed.Grid.data(), sizeof(uint32_t) * packed.Grid.size(), 0); // (the rest as chunks become resident)
            m_voxels.CopyGridMin[0] = packed.GridMin;
            m_voxels.CopyGridSize[0] = packed.GridSize;
            m_voxels.ResidentChunks = 0;
            // The surface bricks' bounds (world voxels): what the automatic irradiance volume covers in a scene of voxels.
            glm::ivec3 lo(std::numeric_limits<int>::max()), hi(std::numeric_limits<int>::min());
            for (const uint32_t entry : packed.SurfaceList)
            {
                const uint32_t slot = Gpu::SurfaceSlot(entry);
                const uint32_t brick = Gpu::SurfaceBrick(entry);
                if (entry == Gpu::SurfaceHole || slot >= packed.Chunks.size())
                    continue;
                const glm::ivec3 base = packed.Chunks[slot].Chunk * 64 + Gpu::BrickOrigin(brick);
                lo = glm::min(lo, base);
                hi = glm::max(hi, base + Gpu::BrickExtent(brick));
            }
            m_voxels.SurfaceBoundsValid = !packed.SurfaceList.empty();
            m_voxels.SurfaceMinVoxel = lo;
            m_voxels.SurfaceMaxVoxel = hi;
            if (!submission.World->Warning().empty())
                NOX_CORE_WARN("Voxel World: {}", submission.World->Warning());
        }
        else
        {
            // Block textures that finished loading since: their slots into the materials.
            if (m_voxels.TexturesPending)
            {
                std::vector<Ref<Asset>> held;
                std::vector<Gpu::Material> materials = resolveVoxelBlockTextures(*submission.World, m_voxels.TexturesPending, held, m_voxels.WantedTextures);
                if (materials.size() == m_voxels.MaterialData.size() &&
                    std::memcmp(materials.data(), m_voxels.MaterialData.data(), sizeof(Gpu::Material) * materials.size()) != 0)
                {
                    m_voxels.MaterialData = std::move(materials);
                    m_voxels.BlockTextures = std::move(held);
                    upload(m_voxels.Materials, m_voxels.MaterialData.data(), sizeof(Gpu::Material) * m_voxels.MaterialData.size(), 0);
                    ++m_voxelContentEpoch; // (the probes and captures see the new look)
                }
            }
            // A copy an edit uploaded in an earlier frame: its copies are done -- drawn from now on.
            const uint64_t frame = m_sceneFrameCounter;
            if (m_voxels.Pending >= 0 && m_voxels.PendingFrame < frame)
            {
                m_voxels.Table = static_cast<uint32_t>(m_voxels.Pending);
                m_voxels.Pending = -1;
                // What it changed, from this frame on: the cascades, the irradiance volume and the reflection probes redraw there.
                if (m_voxels.PendingLost)
                    ++m_voxelContentEpoch;
                else
                {
                    const double voxelSize = submission.VoxelSizeWorldUnits;
                    const glm::dvec3 origin = GetRenderOrigin();
                    std::vector<glm::vec4> spheres;
                    spheres.reserve(m_voxels.PendingBoxes.size());
                    raiseVoxelOcclusionVersions(submission.World->Desc().OcclusionDistance / std::max(submission.World->Desc().VoxelSize, 1e-6f));
                    for (const auto& [min, max] : m_voxels.PendingBoxes)
                    {
                        // (A tall column in pieces as high as it is wide: one sphere around it would reach far to its sides, and land
                        // streaming in anywhere near would draw every sun cascade again.)
                        const int32_t width = std::max({ max.x - min.x, max.z - min.z, 64 });
                        const int32_t pieces = std::max((max.y - min.y + width - 1) / width, 1);
                        for (int32_t piece = 0; piece < pieces; ++piece)
                        {
                            const glm::dvec3 lo = glm::dvec3(min.x, min.y + piece * width, min.z) * voxelSize;
                            const glm::dvec3 hi = glm::dvec3(max.x, std::min(min.y + (piece + 1) * width, max.y), max.z) * voxelSize;
                            spheres.emplace_back(glm::vec3((lo + hi) * 0.5 - origin), static_cast<float>(glm::length(hi - lo) * 0.5));
                        }
                    }
                    // (static changes come first in m_frameChangedBounds, deformed instances after them)
                    m_frameChangedBounds.insert(m_frameChangedBounds.begin() + m_frameChangedBoundsStatic, spheres.begin(), spheres.end());
                    m_frameChangedBoundsStatic += static_cast<uint32_t>(spheres.size());
                    m_frameChangedBoundsStill += static_cast<uint32_t>(spheres.size());
                    m_voxelFrameSpheres = std::move(spheres);
                }
                m_voxels.PendingBoxes.clear();
                m_voxels.PendingLost = false;
            }
            // Edited (VX5): the appended pool and palette words, and the tables whole into a copy neither this frame nor the one in
            // flight reads; this frame still draws the current copy (it holds what it says: the old tables, the old counts).
            // (Still uploading the first time: everything now -- the copy's remaining chunks too.)
            if (submission.World->EditRevision() != m_voxels.EditRevision && m_voxels.Pending < 0)
            {
                int32_t free = -1;
                for (uint32_t copy = 0; copy < 3 && free < 0; ++copy)
                    if (copy != m_voxels.Table && m_voxels.ReadFrame[copy] + 1 < frame) // (not drawn by this frame or the one in flight)
                        free = static_cast<int32_t>(copy);
                if (free >= 0) // (none: the edit waits a frame)
                {
                    // The boxes the revisions since the last upload changed (all of the world when still filling or the log is behind).
                    // (Filling, not merely more chunks than before: streaming adds some nearly every frame, and taking that for a world
                    // still filling drew every sun cascade and probe again each time, 2026-12-23.)
                    const uint64_t uploadedRevision = m_voxels.EditRevision;
                    m_voxels.PendingLost = !m_voxels.Filled || uploadedRevision < submission.World->OldestChangedRevision();
                    m_voxels.PendingBoxes.clear();
                    if (!m_voxels.PendingLost)
                        for (const Voxel::VoxelSceneWorld::ChangedBox& box : submission.World->ChangedBoxes())
                            if (box.Revision > uploadedRevision)
                                m_voxels.PendingBoxes.emplace_back(box.Min, box.Max);
                    m_voxels.EditRevision = submission.World->EditRevision();
                    // (still filling chunk by chunk: everything now)
                    if (!m_voxels.Filled)
                        uploadTables(static_cast<uint32_t>(free));
                    else
                        uploadChangedTables(static_cast<uint32_t>(free));
                    uploadAppended();
                    m_voxels.ResidentChunks = chunkCount;
                    m_voxels.Filled = true;
                    m_voxels.Pending = free;
                    m_voxels.PendingFrame = frame;
                }
            }
        }

        // The next chunks within this frame's budget (at least one): every buffer's prefix grows by their data.
        const uint32_t first = m_voxels.Filled ? chunkCount : m_voxels.ResidentChunks;
        if (first < chunkCount)
        {
            const uint64_t budget = static_cast<uint64_t>(m_voxelUploadBudgetMB * 1024.0f * 1024.0f);
            auto poolStart = [&](uint32_t slot) { return slot == 0 ? 0u : packed.PoolEnd[slot - 1]; };
            auto paletteStart = [&](uint32_t slot) { return slot == 0 ? 0u : packed.PaletteEnd[slot - 1]; };
            auto surfaceStart = [&](uint32_t slot) { return slot == 0 ? 0u : packed.SurfaceEnd[slot - 1]; };
            uint32_t last = first;
            uint64_t bytes = 0;
            while (last < chunkCount)
            {
                const uint64_t cost = sizeof(Gpu::ChunkRecord) + sizeof(uint32_t) * (Gpu::BrickTableStride + Gpu::SkyLightWordsPerChunk + (packed.PoolEnd[last] - poolStart(last)) +
                                                                                      (packed.PaletteEnd[last] - paletteStart(last)) +
                                                                                      (packed.SurfaceEnd[last] - surfaceStart(last)));
                if (last > first && bytes + cost > budget)
                    break;
                bytes += cost;
                ++last;
            }
            const uint32_t t = m_voxels.Table;
            upload(m_voxels.Chunks[t], packed.Chunks.data() + first, sizeof(Gpu::ChunkRecord) * (last - first), sizeof(Gpu::ChunkRecord) * uint64_t(first));
            if (!skipBricks)
            {
                upload(m_voxels.BrickTable[t], packed.BrickTable.data() + uint64_t(first) * Gpu::BrickTableStride,
                       sizeof(uint32_t) * uint64_t(last - first) * Gpu::BrickTableStride, sizeof(uint32_t) * uint64_t(first) * Gpu::BrickTableStride);
                upload(m_voxels.Pool, packed.Pool.data() + poolStart(first), sizeof(uint32_t) * uint64_t(packed.PoolEnd[last - 1] - poolStart(first)),
                       sizeof(uint32_t) * uint64_t(poolStart(first)));
                upload(m_voxels.Palettes, packed.Palettes.data() + paletteStart(first), sizeof(uint32_t) * uint64_t(packed.PaletteEnd[last - 1] - paletteStart(first)),
                       sizeof(uint32_t) * uint64_t(paletteStart(first)));
                upload(m_voxels.SurfaceList[t], packed.SurfaceList.data() + surfaceStart(first), sizeof(uint32_t) * uint64_t(packed.SurfaceEnd[last - 1] - surfaceStart(first)),
                       sizeof(uint32_t) * uint64_t(surfaceStart(first)));
            }
            if (!packed.SkyLight.empty())
                upload(m_voxels.SkyLight[t], packed.SkyLight.data() + uint64_t(first) * Gpu::SkyLightWordsPerChunk,
                       sizeof(uint32_t) * uint64_t(last - first) * Gpu::SkyLightWordsPerChunk, sizeof(uint32_t) * uint64_t(first) * Gpu::SkyLightWordsPerChunk);
            m_voxels.PoolUploaded = packed.PoolEnd[last - 1];
            m_voxels.PaletteUploaded = packed.PaletteEnd[last - 1];
            m_voxels.CopyChunks[t] = last; // (drawn from the next frame on)
            m_voxels.CopySurface[t] = packed.SurfaceEnd[last - 1];
            // Drawn from the next frame on: this frame's copies complete before it (Commit with nextFrameReads), not before this one.
            m_voxels.ResidentChunks = last;
            m_voxels.Filled = last == chunkCount;
            if (first == 0)
                return;
        }
        // What the GPU holds after last frame's copies (the copy drawn: its own counts -- an edit's new copy is drawn from the next frame).
        const uint32_t resident = first < chunkCount ? first : m_voxels.CopyChunks[m_voxels.Table];
        if (resident == 0)
            return;
        m_voxels.ReadFrame[m_voxels.Table] = m_sceneFrameCounter;

        if (m_voxelHeaderBuffers.empty())
        {
            for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                m_voxelHeaderBuffers.push_back(m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::GpuVoxelWorld), .usage = NRI_BUFFER_USAGE_UNIFORM }));
                m_voxelHeaderBuffers.back().setDebugName("Voxel World Header");
                m_voxelHeaderMapped.push_back(m_voxelHeaderBuffers.back().map(0, sizeof(shaderio::GpuVoxelWorld)));
                m_voxelCountsReadback.push_back(m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::VoxelCullCounts), .usage = NRI_BUFFER_USAGE_READBACK }));
            }
        }

        // The origin voxel: the render origin's voxel (double precision here, so voxel positions near the camera are exact floats there).
        const double voxelSize = submission.VoxelSizeWorldUnits;
        const glm::dvec3 origin = glm::floor(GetRenderOrigin() / voxelSize);
        shaderio::GpuVoxelWorld header{};
        const uint32_t table = m_voxels.Table;
        // Its boxes in the ray tracing scene (VX11), once the passes' voxel versions are there to trace them.
        if (wantVoxelRays() && !skipBricks)
        {
            m_tlasNeedBuild |= m_voxelRayScene.Update(m_device, m_uploads,
                { .World = submission.World.get(), .FrameSlot = currentImage, .ResidentChunks = resident,
                  .DrawnSequence = m_voxels.CopyValid[table] ? m_voxels.CopySlotSequence[table] : m_voxelFillSequence, .VoxelSize = voxelSize,
                  .RenderOrigin = GetRenderOrigin(), .Camera = GetCameraWorldPosition(), .LodDistance = m_voxelLodDistanceVoxels });
            m_voxelBoxesTraced = m_rayTracingVoxels && m_voxelRayScene.InstanceCount() > 0;
            header.rayEntriesReference = m_voxelRayScene.Entries() ? bufferReadRef(*m_voxelRayScene.Entries()) : 0ull;
            m_voxelsInRayTracing = m_voxelBoxesTraced && m_voxelRayScene.IsComplete();
        }
        else if (m_voxelRayScene.InstanceCount() > 0)
            m_voxelRayScene.Release(true);
        else
            m_voxelRayScene.Collect();
        header.chunksReference = bufferReadRef(m_voxels.Chunks[table]);
        header.brickTableReference = bufferReadRef(m_voxels.BrickTable[table]);
        header.poolReference = bufferReadRef(m_voxels.Pool);
        header.palettesReference = bufferReadRef(m_voxels.Palettes);
        header.materialsReference = bufferReadRef(m_voxels.Materials);
        header.gridReference = bufferReadRef(m_voxels.Grid[table]);
        header.surfaceListReference = bufferReadRef(m_voxels.SurfaceList[table]);
        header.skyLightReference = packed.SkyLight.empty() ? 0ull : bufferReadRef(m_voxels.SkyLight[table]);
        // Sky visibility darkens the ambient light underground (VX3) wherever the GI cannot see the voxels to do it itself: IBL only and
        // the raster probe volume always (its probes were captured before a cave was dug); the ray traced GI (DDGI, screen probes, ReSTIR
        // GI) while Brick Boxes / Compute Rays draw the world (not in the ray tracing scene before VX7). Chunk Meshes are traced as meshes:
        // there the traced GI darkens a cave itself, and both would darken it twice. The path tracer needs none.
        const bool tracedGI = m_diffuseGIMode == 1 || m_diffuseGIMode == 2 || m_diffuseGIMode == 3;
        const bool voxelsTraced = m_voxelDrawMode == VoxelVisibility::ChunkMeshes || m_voxelsInRayTracing; // (VX11: the boxes too)
        header.skyVisibility = (!isPathTracingShown() && !(tracedGI && voxelsTraced)) ? 1u : 0u;
        header.gridMin = m_voxels.CopyGridMin[table]; // (the drawn copy's grid: a newer one may be pending in another copy)
        header.gridSize = m_voxels.CopyGridSize[table];
        header.chunkCount = resident;
        header.surfaceCount = first < chunkCount ? packed.SurfaceEnd[resident - 1] : m_voxels.CopySurface[m_voxels.Table];
        header.originVoxel = glm::ivec3(origin);
        header.voxelSize = static_cast<float>(voxelSize);
        header.originOffset = glm::vec3(origin * voxelSize - GetRenderOrigin());
        header.entityID = submission.EntityID;
        header.materialCount = static_cast<uint32_t>(std::max<size_t>(submission.World->Materials().size(), 1));
        // Brick mips (VX6): the camera's point (every view of the frame chooses the levels from it) and the two distances in voxels.
        header.lod1Distance = m_voxelLodDistanceVoxels > 0.0f ? m_voxelLodDistanceVoxels : 3.0e38f;
        header.lod2Distance = m_voxelLodDistanceVoxels > 0.0f ? 2.0f * m_voxelLodDistanceVoxels : 3.0e38f;
        header.lodEye = glm::vec3(GetCameraWorldPosition() / voxelSize - origin);
        header.lodTint = m_voxelShowLod ? 1u : 0u;
        header.cornerOcclusion = std::clamp(submission.World->Desc().CornerOcclusion, 0.0f, 1.0f);
        header.screenOcclusion = submission.World->Desc().ScreenSpaceOcclusion || m_rtaoEnabled ? 1u : 0u; // (traced AO sees the voxels themselves)
        header.tracedOcclusion = submission.World->Desc().TracedOcclusion;
        header.tracedOcclusionDistance = submission.World->Desc().OcclusionDistance / std::max(submission.World->Desc().VoxelSize, 1e-6f); // (both metres)
        header.lodFrame = static_cast<uint32_t>(m_sceneFrameCounter);
        if (header.tracedOcclusion > 0.0f)
            useVoxelOcclusionCache(header, currentImage);
        memcpy(m_voxelHeaderMapped[currentImage], &header, sizeof(header));
        m_voxelHeader = header;
        uniformData.voxelWorldReference = bufferReadRef(m_voxelHeaderBuffers[currentImage]);
        m_voxels.ResidentSurface = header.surfaceCount;
        if (header.surfaceCount > m_voxels.ListEntries || header.surfaceCount < m_voxels.ListEntries / 2)
        {
            // (a quarter more, rounded up to 64 K entries: a few sizes over a session, not one a frame)
            const uint64_t wanted = uint64_t(header.surfaceCount) + header.surfaceCount / 4 + 1;
            m_voxels.ListEntries = static_cast<uint32_t>((wanted + 65535) / 65536 * 65536);
        }
        // (Chunk Meshes: the scene draws the world as meshes -- VoxelChunkMeshes.h -- no voxel pass; the buffers stay for a switch back)
        m_voxelsDrawn = header.surfaceCount > 0 && m_voxelDrawMode != VoxelVisibility::ChunkMeshes;
        advanceVoxelBenchmark();
    }

    // --- The benchmark (Renderer Settings > Voxel World > Measure Both) ---

    void Renderer::StartVoxelBenchmark()
    {
        if (IsVoxelBenchmarkRunning())
            return;
        if (!Profiler::Get().IsGpuTimingAvailable())
        {
            m_voxelBenchmark.Status = "Not available: GPU timestamps are off in this build or on this GPU.";
            return;
        }
        if (!m_voxels.World || m_voxels.ResidentSurface == 0)
        {
            m_voxelBenchmark.Status = "Not started: no voxel world on screen (add a Voxel World component and wait until it shows).";
            return;
        }
        m_voxelBenchmark.Before = m_voxelVisibility;
        m_voxelBenchmark.Step = 1;
        m_voxelBenchmark.Frames = 0;
        m_voxelVisibility = VoxelVisibility::BrickBoxes;
        m_voxelBenchmark.Status = "Measuring Brick Boxes...";
    }

    void Renderer::advanceVoxelBenchmark()
    {
        VoxelBenchmark& bench = m_voxelBenchmark;
        if (bench.Step == 0)
            return;
        // Warm-up: the switch settles and the GPU times already read back belong to this candidate (the chunk meshes first wait until
        // the scene has drawn them all); then a full profiler window of it.
        constexpr uint32_t WarmUpFrames = 30;
        constexpr uint32_t MeshWaitFrames = 3000; // ~ a minute at 60 fps: more and something is wrong
        constexpr uint32_t SampleFrames = Profiler::WindowFrames + 8; // (+ the frames GPU timings arrive late)
        static constexpr const char* Names[3] = { "Brick Boxes", "Compute Rays", "Chunk Meshes" };
        static constexpr VoxelVisibility Modes[3] = { VoxelVisibility::BrickBoxes, VoxelVisibility::ComputeRays, VoxelVisibility::ChunkMeshes };
        const uint32_t candidate = (bench.Step - 1) / 2;
        ++bench.Frames;
        if (bench.Step % 2 == 1)
        {
            if (Modes[candidate] == VoxelVisibility::ChunkMeshes && !m_voxelChunkMeshStats.Drawn)
            {
                bench.Status = std::format("Chunk Meshes: building and uploading ({} of {} parts)...", m_voxelChunkMeshStats.Uploaded,
                                           m_voxelChunkMeshStats.Parts);
                if (bench.Frames > MeshWaitFrames)
                {
                    m_voxelVisibility = bench.Before;
                    bench.Step = 0;
                    bench.Status = "Stopped: the chunk meshes did not finish (see the Output Log).";
                }
                else
                    bench.Frames = std::min(bench.Frames, 1u); // the warm-up starts once they are drawn
                return;
            }
            if (bench.Frames >= WarmUpFrames)
            {
                Profiler::Get().ResetStats();
                ++bench.Step;
                bench.Frames = 0;
            }
            return;
        }
        bench.Status = std::format("Measuring {} ({} / {} frames)...", Names[candidate], bench.Frames, SampleFrames);
        if (bench.Frames < SampleFrames)
            return;

        // This candidate's passes and the GPU frame, averaged over the window.
        std::vector<ProfileScopeStats> scopes;
        Profiler::Get().GetGpuScopes(scopes);
        std::string rows;
        double voxelPasses = 0.0;
        for (const ProfileScopeStats& scope : scopes)
        {
            const std::string_view scopeName = scope.Name ? scope.Name : "";
            if (scopeName.starts_with("Voxel ") || scopeName == "G-Buffer" || scopeName == "Hi-Z Build" || scopeName == "Visibility" ||
                scopeName == "Visibility Late" || scopeName == "Instance Culling" || scopeName == "Instance Culling Late")
            {
                std::format_to(std::back_inserter(rows), "  {:<28} {:7.3f} avg {:7.3f} min {:7.3f} max\n", scopeName, scope.Timing.Avg, scope.Timing.Min,
                               scope.Timing.Max);
                if (scopeName.starts_with("Voxel "))
                    voxelPasses += scope.Timing.Avg;
            }
        }
        // Every pass, for the table of differences (a candidate does work the others leave out: the chunk meshes cast shadows and are
        // in the ray tracing structures -- their cost is in those passes, not the visibility ones).
        bench.Passes[candidate].clear();
        for (const ProfileScopeStats& scope : scopes)
            if (scope.Name && std::string_view(scope.Name) != "GPU Frame")
                bench.Passes[candidate].emplace_back(std::string(scope.Depth * 2, ' ') + scope.Name, scope.Timing.Avg); // (indented by nesting)
        const double gpuFrame = Profiler::Get().GetGpuFrameTime().Avg;
        bench.Totals[candidate] = gpuFrame;
        bench.VoxelPasses[candidate] = voxelPasses;
        bench.Results[candidate] = candidate == 2
            ? std::format("{}: GPU frame {:.3f} ms (drawn in the mesh passes: {} parts, {} quads, {} triangles)\n{}", Names[candidate], gpuFrame,
                          m_voxelChunkMeshStats.Parts, m_voxelChunkMeshStats.Quads, m_voxelChunkMeshStats.Triangles, rows)
            : std::format("{}: GPU frame {:.3f} ms ({:.3f} ms in the voxel passes)\n{}", Names[candidate], gpuFrame, voxelPasses, rows);
        if (candidate < 2)
        {
            bench.Step += 1;
            bench.Frames = 0;
            m_voxelVisibility = Modes[candidate + 1];
            return;
        }

        // Done: the report, next to Nox.log and on the clipboard; the candidate chosen before comes back.
        bench.Step = 0;
        m_voxelVisibility = bench.Before;
        SDL_DateTime now{};
        SDL_Time ticks = 0;
        if (!SDL_GetCurrentTime(&ticks) || !SDL_TimeToDateTime(ticks, &now, true))
            now = SDL_DateTime{};
        const nri::Extent2D output = getOutputSize(), render = getRenderSize();
        const glm::dvec3 camera = GetCameraWorldPosition();
        const VoxelStats stats = GetVoxelStats();
        uint32_t best = 0;
        for (uint32_t c = 1; c < 3; ++c)
            best = bench.Totals[c] < bench.Totals[best] ? c : best;
        std::string report = std::format("Voxel visibility benchmark {:04}-{:02}-{:02} {:02}:{:02}:{:02}\n", now.year, now.month, now.day, now.hour, now.minute,
                                         now.second);
        std::format_to(std::back_inserter(report), "{} | build {} | output {}x{} | render {}x{} | VSync {} | voxel size {:.2f} world units\n",
                       m_device.getAPI() == NRI_GRAPHICS_API_D3D12 ? "D3D12" : (m_device.getAPI() == NRI_GRAPHICS_API_METAL ? "Metal" : "Vulkan"), NOX_BUILD_CONFIG, output.width, output.height, render.width,
                       render.height, getVSync() ? "on" : "off", m_voxelSubmission.VoxelSizeWorldUnits);
        std::format_to(std::back_inserter(report), "Camera {:.1f} {:.1f} {:.1f} (world units) | {} of {} chunks | {} brick boxes | {:.1f} MB\n",
                       camera.x, camera.y, camera.z, stats.ResidentChunks, stats.TotalChunks, stats.SurfaceBricks, stats.GpuBytes / (1024.0 * 1024.0));
        std::format_to(std::back_inserter(report), "GPU ms averaged over {} frames per candidate; the GPU frame compares all three (chunk meshes are "
                       "drawn by the mesh passes, not voxel passes)\n\n{}\n{}\n{}\n", Profiler::WindowFrames, bench.Results[0], bench.Results[1], bench.Results[2]);
        for (uint32_t c = 0; c < 3; ++c)
            std::format_to(std::back_inserter(report), "{:<13} GPU frame {:7.3f} ms{}\n", Names[c], bench.Totals[c], c == best ? "  <- fastest here" : "");

        // Where the GPU frames differ: every pass whose time differs by more than 0.02 ms between the candidates, largest first.
        {
            std::vector<std::string> names;
            std::map<std::string, std::array<double, 3>> table;
            for (uint32_t c = 0; c < 3; ++c)
                for (const auto& [name, ms] : bench.Passes[c])
                {
                    auto [entry, inserted] = table.try_emplace(name, std::array<double, 3>{ 0.0, 0.0, 0.0 });
                    if (inserted)
                        names.push_back(name);
                    entry->second[c] += ms;
                }
            std::vector<std::pair<double, std::string>> rows;
            for (const std::string& name : names)
            {
                const std::array<double, 3>& t = table[name];
                const double spread = std::max({ t[0], t[1], t[2] }) - std::min({ t[0], t[1], t[2] });
                if (spread > 0.02)
                    rows.emplace_back(spread, name);
            }
            std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            std::format_to(std::back_inserter(report), "\nPasses whose time differs (ms; a pass a candidate does not run is 0)\n  {:<34} {:>11} {:>12} {:>12}\n",
                           "Pass", "Brick Boxes", "Compute Rays", "Chunk Meshes");
            for (const auto& [spread, name] : rows)
            {
                const std::array<double, 3>& t = table[name];
                std::format_to(std::back_inserter(report), "  {:<34} {:11.3f} {:12.3f} {:12.3f}\n", name.substr(0, 34), t[0], t[1], t[2]);
            }
        }

        std::error_code ec;
        const std::filesystem::path path = std::filesystem::absolute(
            std::format("VoxelBenchmark_{:04}-{:02}-{:02}_{:02}-{:02}-{:02}.txt", now.year, now.month, now.day, now.hour, now.minute, now.second), ec);
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(report.data(), static_cast<std::streamsize>(report.size()));
        const bool written = !ec && static_cast<bool>(file);
        const bool copied = SDL_SetClipboardText(report.c_str());
        bench.Status = std::format("GPU frame: Brick Boxes {:.3f}, Compute Rays {:.3f}, Chunk Meshes {:.3f} ms -- {}{}", bench.Totals[0], bench.Totals[1],
                                   bench.Totals[2], written ? "saved to " + path.filename().string() : std::string("could not write the report"),
                                   copied ? ", copied to the clipboard" : "");
        NOX_CORE_INFO("Voxel benchmark: {}{}\n{}", written ? path.string() : std::string("(not written)"), copied ? " (copied to the clipboard)" : "", report);
    }

    void Renderer::readVoxelCounts(uint32_t frameSlot)
    {
        if (frameSlot >= m_voxelCountsReadback.size() || !m_voxelCountsPending[frameSlot])
            return;
        m_voxelCountsPending[frameSlot] = false;
        memcpy(&m_voxelCounts, m_voxelCountsReadback[frameSlot].map(0, sizeof(shaderio::VoxelCullCounts)), sizeof(shaderio::VoxelCullCounts));
        m_voxelCountsReadback[frameSlot].unmap();
    }

    std::string Renderer::DescribeVoxelMemory() const
    {
        if (!m_voxels.World || !m_voxels.World->World())
            return {};
        const auto mb = [](uint64_t bytes) { return bytes / (1024.0 * 1024.0); };
        uint64_t chunks = 0, data = 0;
        m_voxels.World->World()->ForEachChunk([&](const glm::ivec3&, const Voxel::VoxelChunk& chunk) { ++chunks; data += chunk.MemoryBytes(); });
        const Voxel::Gpu::PackedWorld& packed = m_voxels.World->Packed();
        const VoxelStats stats = GetVoxelStats();
        return std::format("\nVoxel world: {} chunks in {} columns ({} being made), view distance {:.0f} m\n"
                           "  Main memory: {:.0f} MB voxels, {:.0f} of {:.0f} MB brick pool, {:.0f} MB tables; graphics memory {:.0f} MB; {} surface bricks, {} drawn\n",
                           chunks, stats.Columns, stats.InFlight, m_voxels.World->Desc().ViewDistance * 64.0 * m_voxels.World->Desc().VoxelSize, mb(data),
                           mb(packed.Pool.size() * 4ull), mb(packed.PoolCapacity * 4ull),
                           mb(4ull * (packed.BrickTable.size() + packed.SkyLight.size() + packed.SurfaceList.size() + packed.Palettes.size() + packed.Grid.size())),
                           mb(stats.GpuBytes), stats.SurfaceBricks, stats.DrawnBricks);
    }

    Renderer::VoxelStats Renderer::GetVoxelStats() const
    {
        VoxelStats stats;
        stats.Active = m_voxels.World != nullptr;
        if (!stats.Active)
            return stats;
        stats.ResidentChunks = m_voxels.ResidentChunks;
        stats.TotalChunks = static_cast<uint32_t>(m_voxels.World->Packed().Chunks.size());
        stats.SurfaceBricks = m_voxels.ResidentSurface;
        stats.GpuBytes = m_voxels.Bytes;
        stats.DrawnBricks = m_voxelDrawMode == VoxelVisibility::BrickBoxes ? m_voxelCounts.earlyCount + m_voxelCounts.lateCount + m_voxelCounts.nearCount : 0;
        stats.NearBricks = m_voxelDrawMode == VoxelVisibility::BrickBoxes ? m_voxelCounts.nearCount : 0;
        stats.UploadedBytes = m_voxels.UploadedBytes;
        if (m_voxels.World->Desc().Streaming)
        {
            const Voxel::VoxelSceneWorld::StreamStats stream = m_voxels.World->GetStreamStats();
            stats.Streaming = true;
            stats.Columns = stream.Columns;
            stats.InFlight = stream.InFlight;
            stats.ColumnsLoaded = stream.ColumnsLoaded;
            stats.ColumnsUnloaded = stream.ColumnsUnloaded;
            stats.LoadMs = stream.LoadMs;
            stats.UnloadMs = stream.UnloadMs;
        }
        return stats;
    }

    bool Renderer::voxelShadowsActive() const
    {
        return m_voxels.World && m_voxels.ResidentSurface > 0 && m_voxelDrawMode != VoxelVisibility::ChunkMeshes && m_voxelShadowPipeline &&
               m_voxelShadowNearPipeline &&
               m_voxelCullPipeline && m_voxelArgsPipeline && uniformData.voxelWorldReference != 0;
    }

    uint64_t Renderer::voxelShadowRevision() const
    {
        // (Another world, more of it uploaded while it first fills, a repack or anything else that may change it everywhere. Not edits
        // and streaming, VX6: they redraw only where they changed -- their boxes are in m_frameChangedBounds the frame they are drawn.)
        if (!voxelShadowsActive()) // (also: no voxel world at all -- m_voxels.World is null then)
            return 0ull;
        const bool filling = !m_voxels.Filled;
        return (reinterpret_cast<uintptr_t>(m_voxels.World->GpuSource()) * 0x9E3779B97F4A7C15ull) ^ ((filling ? uint64_t(m_voxels.ResidentChunks) : ~0ull) << 1) ^
               (m_voxels.Generation * 0xC2B2AE3D27D4EB4Full) ^ (m_voxelContentEpoch * 0x165667B19E3779F9ull) ^ 1ull;
    }

    // --- The surface bricks seen from points (VX3: local lights, probes) ---

    Renderer::VoxelPointListArray Renderer::addVoxelPointCulling(const VoxelPointPassNames& names, std::span<const VoxelPointView> views,
                                                                 RGBuffer alsoClear, uint64_t alsoClearBytes)
    {
        VoxelPointListArray lists{};
        const uint32_t count = static_cast<uint32_t>(std::min<size_t>(views.size(), MaxVoxelPointViews));
        const uint32_t surface = m_voxels.ResidentSurface;
        if (count == 0 || surface == 0 || !m_voxelCullPipeline || !m_voxelArgsPipeline)
            return lists;
        for (uint32_t view = 0; view < count; ++view)
        {
            lists[view].Counts = m_renderGraph.CreateBuffer(names.Counts, { sizeof(shaderio::VoxelCullCounts), NRI_BUFFER_USAGE_INDIRECT });
            lists[view].Early = m_renderGraph.CreateBuffer(names.Early, { sizeof(uint32_t) * uint64_t(m_voxels.ListEntries), NRI_BUFFER_USAGE_STORAGE });
            lists[view].Near = m_renderGraph.CreateBuffer(names.Near, { sizeof(uint32_t) * uint64_t(m_voxels.ListEntries), NRI_BUFFER_USAGE_STORAGE });
            lists[view].Late = m_renderGraph.CreateBuffer(names.Late, { sizeof(uint32_t) * uint64_t(m_voxels.ListEntries), NRI_BUFFER_USAGE_STORAGE });
        }
        m_renderGraph.AddPass(names.Clear, RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                for (uint32_t view = 0; view < count; ++view)
                    builder.Write(lists[view].Counts, RGBufferAccess::CopyDestination);
                if (alsoClear.IsValid())
                    builder.Write(alsoClear, RGBufferAccess::CopyDestination);
            },
            [lists, count, alsoClear, alsoClearBytes](RGPassContext& context)
            {
                for (uint32_t view = 0; view < count; ++view)
                    nriCmdFillBuffer(context.Cmd().handle(), context.Buffer(lists[view].Counts), 0, sizeof(shaderio::VoxelCullCounts), 0);
                if (alsoClear.IsValid())
                    nriCmdFillBuffer(context.Cmd().handle(), context.Buffer(alsoClear), 0, alsoClearBytes, 0);
            });

        std::array<VoxelPointView, MaxVoxelPointViews> points{};
        std::copy_n(views.begin(), count, points.begin());
        m_renderGraph.AddPass(names.Culling, RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                for (uint32_t view = 0; view < count; ++view)
                {
                    builder.Write(lists[view].Counts);
                    builder.Write(lists[view].Early);
                    builder.Write(lists[view].Near);
                    builder.Write(lists[view].Late);
                }
            },
            [this, lists, points, count, surface](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                std::array<shaderio::PushConstantVoxelCull, MaxVoxelPointViews> pushes{};
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelCullPipeline);
                for (uint32_t view = 0; view < count; ++view)
                {
                    shaderio::PushConstantVoxelCull& push = pushes[view];
                    push.matrixReference = bufferReadRef(*points[view].Uniforms);
                    push.viewReference = bufferReadRef(*points[view].CullView);
                    push.countsReference = context.BufferWriteRef(lists[view].Counts);
                    push.earlyReference = context.BufferWriteRef(lists[view].Early);
                    push.nearReference = context.BufferWriteRef(lists[view].Near);
                    push.lateReference = context.BufferWriteRef(lists[view].Late);
                    push.hiZTextureIndex = 0xFFFFFFFF; // (no occlusion from a point)
                    push.nearMargin = 2.0f;
                    push.phase = 0; // with the near list
                    push.eyeX = points[view].Eye.x;
                    push.eyeY = points[view].Eye.y;
                    push.eyeZ = points[view].Eye.z;
                    push.useEye = 1;
                    push.lodFade = points[view].LodFade ? 1u : 0u;
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch((surface + 63) / 64, 1, 1);
                }
                std::array<nri::BufferBarrierDesc, MaxVoxelPointViews> barriers{};
                for (uint32_t view = 0; view < count; ++view)
                    barriers[view] = { context.Buffer(lists[view].Counts), { nri::AccessBits::ShaderWrite, nri::StageBits::Compute },
                                       { nri::AccessBits::ShaderRead | nri::AccessBits::ShaderWrite, nri::StageBits::Compute } };
                cmd.resourceBarriers({}, std::span<const nri::BufferBarrierDesc>(barriers.data(), count));
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelArgsPipeline);
                for (uint32_t view = 0; view < count; ++view)
                {
                    cmd.pushData(&pushes[view], sizeof(shaderio::PushConstantVoxelCull));
                    cmd.dispatch(1, 1, 1);
                }
            });
        return lists;
    }

    Renderer::VoxelPointLists Renderer::voxelCameraLists()
    {
        if (m_voxelCameraListsFrame == m_sceneFrameCounter)
            return m_voxelCameraLists;
        m_voxelCameraListsFrame = m_sceneFrameCounter;
        m_voxelCameraLists = {};
        if (!m_voxelsDrawn)
            return m_voxelCameraLists;
        if (!m_voxelCameraCullViews[frameIndex])
            m_voxelCameraCullViews[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::CullView), .usage = NRI_BUFFER_USAGE_UNIFORM });
        shaderio::CullView cull{};
        cull.frustum = uniformData.frustum;
        cull.flags = shaderio::CULL_INSTANCES;
        memcpy(m_voxelCameraCullViews[frameIndex].map(0, sizeof(cull)), &cull, sizeof(cull));
        m_voxelCameraCullViews[frameIndex].unmap();
        const VoxelPointView camera{ &m_uniformBuffers[frameIndex], &m_voxelCameraCullViews[frameIndex], glm::vec3(uniformData.cameraWorldPos), true };
        static constexpr VoxelPointPassNames kCameraNames{ "Voxel Camera Point Clear", "Voxel Camera Point Culling", "Voxel Camera Point Counts",
                                                           "Voxel Camera Point Bricks", "Voxel Camera Point Near Bricks", "Voxel Camera Point Unused" };
        m_voxelCameraLists = addVoxelPointCulling(kCameraNames, std::span<const VoxelPointView>(&camera, 1))[0];
        return m_voxelCameraLists;
    }

    void Renderer::readVoxelPointLists(RGBuilder& builder, const VoxelPointLists& lists)
    {
        if (!lists.Counts.IsValid())
            return;
        // The counts twice: the indirect draw's arguments and the task / mesh shaders' list lengths (voxel_list_count).
        builder.Read(lists.Counts, RGBufferAccess::IndirectRead);
        builder.Read(lists.Counts);
        builder.Read(lists.Early);
        builder.Read(lists.Near);
    }

    void Renderer::drawVoxelPointBricks(RGPassContext& context, const VoxelPointLists& lists, uint64_t matrixReference, const glm::vec3& eye,
                                        float shadowTexel, float slopeBias, const nri::Pipeline& nearPipeline, const nri::Pipeline& pipeline,
                                        uint32_t options)
    {
        if (!lists.Counts.IsValid())
            return;
        nri::CommandBuffer& cmd = context.Cmd();
        // The state these draws rely on (the command buffer's baseline runs once per chunk, not per pass).
        const bool depth = (options & VoxelDrawNoDepth) == 0;
        cmd.setCullMode(NRI_CULL_MODE_NONE);
        cmd.setDepthTestEnable(depth);
        cmd.setDepthWriteEnable(depth);
        cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
        shaderio::PushConstantVoxelBricks push{};
        push.jitterFree = (options & VoxelDrawJitterFree) != 0 ? 1u : 0u;
        push.lodFade = (options & VoxelDrawLodFade) != 0 ? 1u : 0u;
        push.matrixReference = matrixReference;
        push.countsReference = context.BufferReadRef(lists.Counts);
        push.shadow = 2; // faces towards the point (Voxel.slang brickMeshMain)
        push.lightDirectionX = eye.x;
        push.lightDirectionY = eye.y;
        push.lightDirectionZ = eye.z;
        push.shadowTexel = shadowTexel;
        push.shadowSlopeBias = slopeBias;
        const NriBuffer counts = context.Buffer(lists.Counts);
        push.bricksReference = context.BufferReadRef(lists.Near);
        push.list = 2;
        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, nearPipeline);
        cmd.pushData(&push, sizeof(push));
        nriCmdDrawMeshTasksIndirect(cmd.handle(), counts, sizeof(uint32_t) * 6u, 1, 3 * sizeof(uint32_t)); // nearGroups
        push.bricksReference = context.BufferReadRef(lists.Early);
        push.list = 0;
        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        cmd.pushData(&push, sizeof(push));
        nriCmdDrawMeshTasksIndirect(cmd.handle(), counts, 0, 1, 3 * sizeof(uint32_t)); // earlyGroups
    }

    // --- (a) Brick boxes ---

    void Renderer::addVoxelCullingPass()
    {
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (!m_voxelsDrawn || m_voxelDrawMode != VoxelVisibility::BrickBoxes || !m_voxelCullPipeline || !m_voxelArgsPipeline)
            return;

        const uint32_t surface = m_voxels.ResidentSurface;
        resources.VoxelCounts = m_renderGraph.CreateBuffer("Voxel Cull Counts", { sizeof(shaderio::VoxelCullCounts), NRI_BUFFER_USAGE_INDIRECT });
        resources.VoxelEarly = m_renderGraph.CreateBuffer("Voxel Early Bricks", { sizeof(uint32_t) * uint64_t(m_voxels.ListEntries), NRI_BUFFER_USAGE_STORAGE });
        resources.VoxelLate = m_renderGraph.CreateBuffer("Voxel Late Candidates", { sizeof(uint32_t) * uint64_t(m_voxels.ListEntries), NRI_BUFFER_USAGE_STORAGE });
        resources.VoxelLateVisible = m_renderGraph.CreateBuffer("Voxel Late Bricks", { sizeof(uint32_t) * uint64_t(m_voxels.ListEntries), NRI_BUFFER_USAGE_STORAGE });
        resources.VoxelNear = m_renderGraph.CreateBuffer("Voxel Near Bricks", { sizeof(uint32_t) * uint64_t(m_voxels.ListEntries), NRI_BUFFER_USAGE_STORAGE });

        m_renderGraph.AddPass("Voxel Cull Clear", RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                builder.Write(resources.VoxelCounts, RGBufferAccess::CopyDestination);
            },
            [counts = resources.VoxelCounts](RGPassContext& context)
            {
                nriCmdFillBuffer(context.Cmd().handle(), context.Buffer(counts), 0, sizeof(shaderio::VoxelCullCounts), 0);
            });

        // Phase 1 against last frame's pyramid (CameraHiZ before this frame's Hi-Z Build writes it), then the indirect arguments.
        m_renderGraph.AddPass("Voxel Brick Culling", RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                ReadIfValid(builder, resources.CameraHiZ);
                builder.Write(resources.VoxelCounts);
                builder.Write(resources.VoxelEarly);
                builder.Write(resources.VoxelLate);
                builder.Write(resources.VoxelNear);
            },
            [this, res = &resources, surface](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                shaderio::PushConstantVoxelCull push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.viewReference = bufferReadRef(m_cullViewBuffers[frameIndex]);
                push.countsReference = context.BufferWriteRef(res->VoxelCounts);
                push.earlyReference = context.BufferWriteRef(res->VoxelEarly);
                push.lateReference = context.BufferWriteRef(res->VoxelLate);
                push.nearReference = context.BufferWriteRef(res->VoxelNear);
                push.nearMargin = NearMarginVoxels;
                push.phase = 0;
                push.lodFade = 1; // (the camera: the brick mips' levels cross-fade, VX6)
                fillVoxelHiZ(m_renderGraph, context, res->CameraHiZ, push);
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelCullPipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch((surface + 63) / 64, 1, 1);

                const nri::BufferBarrierDesc countsBarrier{ context.Buffer(res->VoxelCounts), { nri::AccessBits::ShaderWrite, nri::StageBits::Compute },
                                                            { nri::AccessBits::ShaderRead | nri::AccessBits::ShaderWrite, nri::StageBits::Compute } };
                cmd.resourceBarriers({}, std::span<const nri::BufferBarrierDesc>(&countsBarrier, 1));
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelArgsPipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch(1, 1, 1);
            });
    }

    void Renderer::addVoxelBrickPass(bool late)
    {
        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (!resources.VoxelCounts.IsValid() || !m_voxelBrickPipeline || !m_voxelBrickNearPipeline)
            return;
        if (late && !resources.VoxelLateVisible.IsValid())
            return;

        // Into the meshes' visibility buffer and depth (loaded), depth-tested both ways: whichever is nearer stays.
        m_renderGraph.AddPass(late ? "Voxel Bricks Late" : "Voxel Bricks", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.ColorTarget(resources.Visibility, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.DepthTarget(resources.Depth, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.SetRenderArea(m_frame.renderExtent);
                // The counts twice: the indirect draw's arguments and the task / mesh shaders' list lengths (voxel_list_count) -- declared
                // as IndirectRead alone, the barrier made them visible to the indirect stage only, and a shadow view drew its bricks with
                // a stale count of 0 on random frames (the user's flickering local-light shadows).
                builder.Read(resources.VoxelCounts, RGBufferAccess::IndirectRead);
                builder.Read(resources.VoxelCounts);
                builder.Read(late ? resources.VoxelLateVisible : resources.VoxelEarly);
                if (!late)
                    builder.Read(resources.VoxelNear);
            },
            [this, res = &resources, late](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.setCullMode(NRI_CULL_MODE_NONE); // the mesh shader keeps only the faces towards the camera
                cmd.setDepthTestEnable(true);
                cmd.setDepthWriteEnable(true);
                cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL); // as the Visibility pass (reverse-Z)
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A);

                shaderio::PushConstantVoxelBricks push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.countsReference = context.BufferReadRef(res->VoxelCounts);
                push.lodFade = 1;
                const NriBuffer counts = context.Buffer(res->VoxelCounts);
                auto draw = [&](nri::Pipeline& pipeline, RGBuffer list, uint32_t which)
                {
                    push.bricksReference = context.BufferReadRef(list);
                    push.list = which;
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                    cmd.pushData(&push, sizeof(push));
                    // VoxelCullCounts: earlyGroups at word 0, lateGroups at 3, nearGroups at 6 (task groups x, y, z).
                    nriCmdDrawMeshTasksIndirect(cmd.handle(), counts, sizeof(uint32_t) * 3u * which, 1, 3 * sizeof(uint32_t));
                };
                if (late)
                    draw(m_voxelBrickPipeline, res->VoxelLateVisible, 1);
                else
                {
                    draw(m_voxelBrickNearPipeline, res->VoxelNear, 2);
                    draw(m_voxelBrickPipeline, res->VoxelEarly, 0);
                }
            });
    }

    void Renderer::addVoxelCullingLatePass()
    {
        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (!resources.VoxelCounts.IsValid() || !m_voxelCullLatePipeline)
            return;

        // Phase 2: the occluded candidates against this frame's pyramid (built from the meshes' and the voxels' early depth).
        const uint32_t surface = m_voxels.ResidentSurface;
        m_renderGraph.AddPass("Voxel Brick Culling Late", RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                ReadIfValid(builder, resources.CameraHiZ);
                builder.Read(resources.VoxelLate);
                builder.Write(resources.VoxelCounts);
                builder.Write(resources.VoxelLateVisible);
            },
            [this, res = &resources, surface](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                shaderio::PushConstantVoxelCull push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.viewReference = bufferReadRef(m_cullViewBuffers[frameIndex]);
                push.countsReference = context.BufferWriteRef(res->VoxelCounts);
                push.lateReference = context.BufferReadRef(res->VoxelLate);
                push.lateVisibleReference = context.BufferWriteRef(res->VoxelLateVisible);
                push.nearMargin = NearMarginVoxels;
                push.phase = 1;
                fillVoxelHiZ(m_renderGraph, context, res->CameraHiZ, push);
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelCullLatePipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch((surface + 63) / 64, 1, 1); // (each invocation past the candidate count returns)

                const nri::BufferBarrierDesc countsBarrier{ context.Buffer(res->VoxelCounts), { nri::AccessBits::ShaderWrite, nri::StageBits::Compute },
                                                            { nri::AccessBits::ShaderRead | nri::AccessBits::ShaderWrite, nri::StageBits::Compute } };
                cmd.resourceBarriers({}, std::span<const nri::BufferBarrierDesc>(&countsBarrier, 1));
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelArgsPipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch(1, 1, 1);
            });

        // The drawn counts for Nox Stats, read once this frame slot finished (readVoxelCounts).
        if (frameIndex < m_voxelCountsReadback.size())
        {
            const RGBuffer staging = m_renderGraph.ImportBuffer("Voxel Counts Staging", m_voxelCountsReadback[frameIndex]);
            m_voxelCountsPending[frameIndex] = true;
            m_renderGraph.AddPass("Voxel Counts Readback", RGPassFlags::NeverCull,
                [&](RGBuilder& builder)
                {
                    builder.Read(resources.VoxelCounts, RGBufferAccess::CopySource);
                    builder.Write(staging, RGBufferAccess::CopyDestination);
                },
                [counts = resources.VoxelCounts, staging](RGPassContext& context)
                {
                    const nri::BufferCopyRegion region{ .size = sizeof(shaderio::VoxelCullCounts) };
                    nriCmdCopyBuffer(context.Cmd().handle(), context.Buffer(counts), context.Buffer(staging), &region);
                });
        }
    }

    // --- (b) Compute rays ---

    void Renderer::addVoxelRayPasses()
    {
        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (!m_voxelsDrawn || m_voxelDrawMode != VoxelVisibility::ComputeRays || !m_voxelRaysPipeline || !m_voxelCompositePipeline)
            return;

        RGTextureDesc storage;
        storage.Format = NRI_FORMAT_R32G32_UINT;
        storage.Usage = NRI_TEXTURE_USAGE_STORAGE;
        const RGTexture hitVisibility = m_renderGraph.CreateTexture("Voxel Ray Visibility", storage);
        storage.Format = NRI_FORMAT_R32_SFLOAT;
        const RGTexture hitDepth = m_renderGraph.CreateTexture("Voxel Ray Depth", storage);
        const uint32_t width = m_frame.renderExtent.width, height = m_frame.renderExtent.height;

        // One ray per pixel, stopping at the meshes drawn so far (the early visibility pass's depth).
        m_renderGraph.AddPass("Voxel Rays", RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.Depth);
                builder.Write(hitVisibility, RGTextureAccess::StorageWrite);
                builder.Write(hitDepth, RGTextureAccess::StorageWrite);
            },
            [this, depth = resources.Depth, hitVisibility, hitDepth, width, height](RGPassContext& context)
            {
                shaderio::PushConstantVoxelRays push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.depthTextureIndex = context.Slot(depth);
                push.visibilityStorageIndex = context.StorageSlot(hitVisibility);
                push.depthStorageIndex = context.StorageSlot(hitDepth);
                push.width = width;
                push.height = height;
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelRaysPipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch((width + 7) / 8, (height + 7) / 8, 1);
            });

        // The hits into the visibility buffer and depth, with the depth test.
        m_renderGraph.AddPass("Voxel Ray Composite", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(hitVisibility);
                builder.Read(hitDepth);
                builder.ColorTarget(resources.Visibility, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.DepthTarget(resources.Depth, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.SetRenderArea(m_frame.renderExtent);
            },
            [this, hitVisibility, hitDepth, width, height](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(true);
                cmd.setDepthWriteEnable(true);
                cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A);
                shaderio::PushConstantVoxelRays push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.visibilityTextureIndex = context.Slot(hitVisibility);
                push.hitDepthTextureIndex = context.Slot(hitDepth);
                push.width = width;
                push.height = height;
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_voxelCompositePipeline);
                cmd.pushData(&push, sizeof(push));
                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
    }
}
