// The irradiance volume (RS5a, docs/archive/Progress_2026.md "Raster versions of the RT features"; Diffuse GI: Raster Probe Volume): the
// diffuse GI without rays, measured against the screen-probe GI and DDGI. A grid of probes over the Irradiance Volume entity's box (or
// the whole scene's), lit at runtime the way Enlighten / Frostbite relight precomputed visibility:
//   - Capture (what a probe sees): six small faces (IrradianceProbeFaceSize) drawn as an unlit G-buffer -- diffuse albedo, emission,
//     normal, depth (Material_TransparentLit_Mesh.slang captureFragMain) -- each probe culling the draw list to the boxes within its
//     reach (four cells, at least 20 m), each face its clusters; then packed into the probe's surface cache and its distance SH (IrradianceProbeSH.slang
//     packMain). Once per probe, nearest the camera first, at most Probes per Frame a frame; again only for probes near where the
//     scene changed (instances added, removed, moved or given another material: GpuScene::TakeChangedBounds).
//   - Relight (the light it gets): every frame Relights per Frame probes in turn, each surface cache texel lit by the sun (through the
//     volume's own sun shadow map: one orthographic view over the whole box, cached like a cascade and drawn again when the sun or
//     the scene inside moves), the local lights, the sky, emission and the volume's own light (further bounces), projected onto L1
//     SH (relightMain). Time of day and moving lights cost no capture.
// The deferred lighting looks the volume up per pixel (IrradianceVolumeCommon.slang). UE's volumetric lightmap, lit at runtime.
#include "NoxCore/Renderer/Renderer.h"

#include <algorithm>
#include <numeric>

#include "FrameGraphResources.h"

namespace Nox
{
    namespace
    {
        constexpr glm::vec3 kVolumeDirections[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        constexpr glm::vec3 kVolumeUps[6] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, 1, 0 }, { 0, 1, 0 } };
        constexpr uint32_t MaxProbesPerAxis = 32;
        constexpr uint32_t SunShadowResolution = 2048;
        // Graph names must outlive the graph: a literal per captured probe.

        glm::mat4 VolumeFaceProjection(float nearPlane)
        {
            // The cameras' infinite reverse-Z perspective, 90 degrees, square (the pack shader's texel directions assume it).
            return glm::mat4(1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, nearPlane, 0.0f);
        }

        // Reverse-Z orthographic projection of a light's view box (ShadowMapPasses.cpp's): x / y within +-halfSize, view z from 0
        // (depth 1) to depthRange (depth 0).
        glm::mat4 VolumeSunProjection(float halfSize, float depthRange)
        {
            return glm::mat4(1.0f / halfSize, 0.0f, 0.0f, 0.0f,
                             0.0f, 1.0f / halfSize, 0.0f, 0.0f,
                             0.0f, 0.0f, -1.0f / depthRange, 0.0f,
                             0.0f, 0.0f, 1.0f, 1.0f);
        }
    }

    glm::uvec3 Renderer::IrradianceGridCounts(glm::vec3 extents, glm::vec3 scale, float spacing)
    {
        const auto dimensions = 2.f * glm::max(extents, glm::vec3(.001f)) * scale;
        spacing = std::max(spacing, WorldUnits::FromMeters(.1f));
        glm::uvec3 counts;
        for (int axis = 0; axis < 3; ++axis)
            counts[axis] = static_cast<uint32_t>(std::clamp(std::round(dimensions[axis] / spacing) + 1.f, 2.f, float(MaxProbesPerAxis)));
        return counts;
    }

    void Renderer::SubmitIrradianceVolume(uint64_t id, const glm::dmat4& worldTransform, const IrradianceVolumeComponent& volume)
    {
        if (m_irradianceVolumeSubmission.Valid)
            return; // one volume: the first
        m_irradianceVolumeSubmission.Valid = true;
        m_irradianceVolumeSubmission.Id = id;
        m_irradianceVolumeSubmission.World = worldTransform;
        m_irradianceVolumeSubmission.Extents = glm::max(volume.Extents, glm::vec3(1e-3f));
        m_irradianceVolumeSubmission.Spacing = std::max(volume.ProbeSpacing, WorldUnits::FromMeters(0.1f));
        m_irradianceVolumeSubmission.Intensity = std::max(volume.Intensity, 0.0f);
        m_irradianceVolumeSubmission.Revision = volume.Revision;
    }

    void Renderer::createIrradianceVolumePipelines(bool forceCompile)
    {
        nri::PipelineDesc capture{};
        capture.forceCompile = forceCompile;
        capture.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R16G16B16A16_SFLOAT };
        capture.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang" });
        capture.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/Material_PBR_Mesh.slang" });
        capture.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "captureFragMain", .sourcePath = "assets/shaders/Material_TransparentLit_MeshRaster.slang" });
        m_irradianceCapturePipeline = m_device.createPipeline(capture, m_shaderCompiler.handle());
        capture.shaders.back().entryPoint = "captureFragMainNoVT";
        m_irradianceCaptureNoVTPipeline = m_device.createPipeline(capture, m_shaderCompiler.handle());

        nri::PipelineDesc gather{};
        gather.forceCompile = forceCompile;
        gather.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R16G16B16A16_SFLOAT,
                                NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R8_UNORM };
        gather.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/LightProbeGather.slang" });
        gather.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/LightProbeGather.slang" });
        gather.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/LightProbeGather.slang" });
        m_lightProbeGatherPipeline = m_device.createPipeline(gather, m_shaderCompiler.handle());

        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "packMain", .sourcePath = "assets/shaders/IrradianceProbeSH.slang" });
        m_irradiancePackPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.back().entryPoint = "relightMain";
        m_irradianceRelightPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::addIrradianceVolumePasses()
    {
        IrradianceVolumeState& state = m_irradianceVolume;
        uniformData.irradianceVolumeReference = 0;
        m_irradianceCaptureFrame.Count = 0;
        m_irradianceSunMap = RGTexture{};
        m_irradianceSunDrawn = false;
        state.Active = false;
        state.Automatic = false;
        const bool pathTracing = isPathTracingShown();
        if (m_diffuseGIMode != 4 || pathTracing || !m_irradianceCapturePipeline || !m_irradiancePackPipeline || !m_irradianceRelightPipeline)
        {
            // Scene changes go untracked meanwhile: every probe is captured again (in turn) when the volume comes back.
            state.RequeueAll = true;
            state.SunValid = false;
            return;
        }

        // No Irradiance Volume entity: an automatic one over the scene's bounds (refreshed every second; snapped to whole meters so
        // small changes do not capture it again). Probes at least 2 m apart, at most 32 per axis.
        IrradianceVolumeSubmission automatic;
        const bool voxels = voxelShadowsActive() && m_voxelCapturePipeline && m_voxelCaptureNearPipeline;
        if (!m_irradianceVolumeSubmission.Valid)
        {
            if (!m_sceneBoundsValid || m_sceneFrameCounter - m_sceneBoundsFrame > 60)
            {
                m_sceneBoundsValid = m_gpuScene.ComputeWorldBounds(m_sceneBoundsMin, m_sceneBoundsMax);
                m_sceneBoundsFrame = m_sceneFrameCounter;
            }
            // The meshes' bounds and the voxel world's surface (VX3: Brick Boxes / Compute Rays draw it outside the GPU scene; Chunk
            // Meshes are meshes): a scene of voxels only gets its volume too.
            const bool voxelBounds = voxels && m_voxels.SurfaceBoundsValid;
            if (!m_sceneBoundsValid && !voxelBounds)
                return;
            glm::dvec3 boundsMin(std::numeric_limits<double>::max()), boundsMax(std::numeric_limits<double>::lowest());
            if (m_sceneBoundsValid)
            {
                boundsMin = m_renderOrigin + glm::dvec3(m_sceneBoundsMin);
                boundsMax = m_renderOrigin + glm::dvec3(m_sceneBoundsMax);
            }
            if (voxelBounds)
            {
                const double voxelSize = m_voxelSubmission.VoxelSizeWorldUnits;
                boundsMin = glm::min(boundsMin, glm::dvec3(m_voxels.SurfaceMinVoxel) * voxelSize);
                boundsMax = glm::max(boundsMax, glm::dvec3(m_voxels.SurfaceMaxVoxel) * voxelSize);
            }
            const double meter = static_cast<double>(WorldUnits::FromMeters(1.0f));
            const glm::dvec3 worldMin = glm::floor(boundsMin / meter) * meter;
            const glm::dvec3 worldMax = glm::ceil(boundsMax / meter) * meter;
            const glm::vec3 extents = glm::max(glm::vec3(0.5 * (worldMax - worldMin)), glm::vec3(WorldUnits::FromMeters(1.0f)));
            automatic.Valid = true;
            automatic.Id = ~0ull;
            automatic.World = glm::translate(glm::dmat4(1.0), 0.5 * (worldMin + worldMax));
            automatic.Extents = extents;
            // At least 2 m apart, at most 32 per axis and about 2048 in all.
            const glm::vec3 size = 2.0f * extents;
            const float volumeSpacing = std::cbrt(size.x * size.y * size.z / 2048.0f);
            automatic.Spacing = std::max({ WorldUnits::FromMeters(2.0f), std::max({ size.x, size.y, size.z }) / 31.0f, volumeSpacing });
            automatic.Intensity = 1.0f;
            automatic.Revision = state.Id == ~0ull ? state.Revision : 0u;
            state.Automatic = true;
        }
        state.Active = m_irradianceVolumeSubmission.Valid;
        const IrradianceVolumeSubmission& submission = m_irradianceVolumeSubmission.Valid ? m_irradianceVolumeSubmission : automatic;

        // The grid: probes spacing apart over the box (world size: the extents times the entity's scale), at most 32 per axis.
        const glm::mat4 world = ToRenderSpace(submission.World);
        const glm::vec3 scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
        const glm::vec3 cameraPosition = glm::vec3(glm::inverse(uniformData.view)[3]);
        if (state.Id != submission.Id || state.World != submission.World || state.Extents != submission.Extents ||
            state.Spacing != submission.Spacing || state.Revision != submission.Revision)
        {
            const auto counts = IrradianceGridCounts(submission.Extents, scale, submission.Spacing);
            const uint32_t probeCount = counts.x * counts.y * counts.z;
            // The surface cache: 8 x 8 texels a face (6 KiB a probe), 4 x 4 for the largest grids (L1 SH needs little).
            const uint32_t cacheFaceSize = probeCount <= 4096 ? 8u : 4u;
            if (!state.SH || state.ProbeCount != probeCount || state.CacheFaceSize != cacheFaceSize)
            {
                {
                    std::scoped_lock lock(m_deferredReleasesMutex);
                    if (state.SH)
                        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(state.SH) });
                    if (state.SurfaceCache)
                        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(state.SurfaceCache) });
                }
                state.SH = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(glm::vec4) * shaderio::IrradianceProbeSHStride * probeCount, .usage = NRI_BUFFER_USAGE_STORAGE });
                state.SurfaceCache = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(glm::uvec4) * 6ull * cacheFaceSize * cacheFaceSize * probeCount,
                                                                             .usage = NRI_BUFFER_USAGE_STORAGE });
            }
            // Moved, resized or asked to: captured again from the start (the lookup leaves each probe out until it is lit).
            state.NeedsClear = true;
            state.Id = submission.Id;
            state.World = submission.World;
            state.Extents = submission.Extents;
            state.Spacing = submission.Spacing;
            state.Revision = submission.Revision;
            state.Counts = counts;
            state.ProbeCount = probeCount;
            state.CacheFaceSize = cacheFaceSize;
            state.Cached.assign(probeCount, 0);
            state.Queued.assign(probeCount, 0);
            state.CaptureQueue.clear();
            state.QueueHead = 0;
            state.RecaptureQueue.clear();
            state.RecaptureHead = 0;
            state.CachedCount = 0;
            state.RelightCursor = 0;
            state.RequeueAll = true;
            state.SunValid = false;
        }
        const glm::vec3 cell = 2.0f * submission.Extents / glm::vec3(state.Counts - 1u);
        // A thing of less than a quarter of the probes' spacing is a hundredth of what the probe next to it sees, and what moves about would
        // have probes captured again all the time: dark ones that small are left out (from half a meter on everything counts).
        m_gpuScene.SetCaptureMinimumRadius(std::min(0.25f * std::min({ cell.x * scale.x, cell.y * scale.y, cell.z * scale.z }), WorldUnits::FromMeters(0.5f)));
        auto probeLocal = [&](uint32_t probe)
        {
            const glm::uvec3 coord(probe % state.Counts.x, (probe / state.Counts.x) % state.Counts.y, probe / (state.Counts.x * state.Counts.y));
            return glm::vec3(coord) * cell - submission.Extents;
        };
        auto enqueue = [&](uint32_t probe)
        {
            if (state.Queued[probe])
                return;
            state.Queued[probe] = 1;
            (state.Cached[probe] ? state.RecaptureQueue : state.CaptureQueue).push_back(probe);
        };

        // The voxel world the probes saw (VX3): another world, more of it uploaded, or switched on / off captures every probe again.
        const uint64_t captureVoxelRevision = voxels ? voxelShadowRevision() : 0ull;
        if (std::exchange(state.CaptureVoxelRevision, captureVoxelRevision) != captureVoxelRevision)
            state.RequeueAll = true;

        // Every probe into the capture queues, nearest the camera first (where the viewer is fills first): all of them asked for again, or
        // more changes than were tracked, which may have changed anything.
        if (state.RequeueAll || m_frameBoundsLost)
        {
            state.RequeueAll = false;
            std::vector<uint32_t> order(state.ProbeCount);
            std::iota(order.begin(), order.end(), 0u);
            std::vector<float> distances(state.ProbeCount);
            for (uint32_t probe = 0; probe < state.ProbeCount; ++probe)
            {
                const glm::vec3 offset = glm::vec3(world * glm::vec4(probeLocal(probe), 1.0f)) - cameraPosition;
                distances[probe] = glm::dot(offset, offset);
            }
            std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return distances[a] < distances[b]; });
            state.CaptureQueue.erase(state.CaptureQueue.begin(), state.CaptureQueue.begin() + static_cast<std::ptrdiff_t>(state.QueueHead));
            state.QueueHead = 0;
            state.RecaptureQueue.erase(state.RecaptureQueue.begin(), state.RecaptureQueue.begin() + static_cast<std::ptrdiff_t>(state.RecaptureHead));
            state.RecaptureHead = 0;
            for (uint32_t probe : order)
                enqueue(probe);
        }
        // What changed in the scene: the probes within reach of it captured again (a moved table, a door). A new render origin moves
        // every position but no probe's view (the cache is relative to the probe).
        const glm::mat4 worldToLocal = glm::inverse(world);
        const float minScale = std::max(std::min({ scale.x, scale.y, scale.z }), 1e-6f);
        if (!m_frameBoundsLost)
        {
            const glm::vec3 reachLocal = 2.0f * cell; // probes two cells around a change see it closely
            for (uint32_t index = 0; index < m_frameChangedBoundsStatic; ++index)
            {
                const glm::vec4& sphere = m_frameChangedBounds[index];
                const glm::vec3 local = glm::vec3(worldToLocal * glm::vec4(glm::vec3(sphere), 1.0f));
                // (a small thing only matters from close up: eight times its size away it is a two-hundredth of what a probe sees -- spent
                // cases, splinters and a magazine on the floor had hundreds of probes captured again)
                const glm::vec3 radius = glm::vec3(sphere.w / minScale) + glm::min(reachLocal, glm::vec3(8.0f * sphere.w / minScale));
                const glm::vec3 lo = glm::clamp(glm::ceil((local - radius + submission.Extents) / cell), glm::vec3(0.0f), glm::vec3(state.Counts - 1u));
                const glm::vec3 hi = glm::clamp(glm::floor((local + radius + submission.Extents) / cell), glm::vec3(-1.0f), glm::vec3(state.Counts - 1u));
                for (int z = static_cast<int>(lo.z); z <= static_cast<int>(hi.z); ++z)
                    for (int y = static_cast<int>(lo.y); y <= static_cast<int>(hi.y); ++y)
                        for (int x = static_cast<int>(lo.x); x <= static_cast<int>(hi.x); ++x)
                            enqueue((static_cast<uint32_t>(z) * state.Counts.y + static_cast<uint32_t>(y)) * state.Counts.x + static_cast<uint32_t>(x));
            }
        }

        if (!m_irradianceTableBuffers[frameIndex])
        {
            m_irradianceTableBuffers[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::GpuIrradianceVolume), .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_irradianceTableBuffersMapped[frameIndex] = m_irradianceTableBuffers[frameIndex].map(0, sizeof(shaderio::GpuIrradianceVolume));
            m_irradianceProbeListBuffers[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(uint32_t) * shaderio::MaxIrradianceProbesPerFrame, .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_irradianceProbeListBuffersMapped[frameIndex] = m_irradianceProbeListBuffers[frameIndex].map(0, sizeof(uint32_t) * shaderio::MaxIrradianceProbesPerFrame);
            m_irradianceRelightListBuffers[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(uint32_t) * shaderio::MaxIrradianceRelightsPerFrame, .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_irradianceRelightListBuffersMapped[frameIndex] = m_irradianceRelightListBuffers[frameIndex].map(0, sizeof(uint32_t) * shaderio::MaxIrradianceRelightsPerFrame);
            for (auto& cullView : m_irradianceCullViews[frameIndex])
                cullView = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::CullView), .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_irradianceSunUniforms[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::UniformBufferObject), .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_irradianceSunUniformsMapped[frameIndex] = m_irradianceSunUniforms[frameIndex].map(0, sizeof(shaderio::UniformBufferObject));
            m_irradianceSunCullViews[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::CullView), .usage = NRI_BUFFER_USAGE_UNIFORM });
        }
        shaderio::GpuIrradianceVolume& volume = m_irradianceTable;
        volume = {};
        volume.localToWorld = world;
        volume.worldToLocal = worldToLocal;
        volume.extents = glm::vec4(submission.Extents, submission.Intensity);
        volume.countX = state.Counts.x;
        volume.countY = state.Counts.y;
        volume.countZ = state.Counts.z;
        volume.probeCount = state.ProbeCount;
        volume.probeSHReference = bufferWriteRef(state.SH);
        volume.surfaceCacheReference = bufferWriteRef(state.SurfaceCache);
        volume.cacheFaceSize = state.CacheFaceSize;
        volume.sunShadowTextureIndex = 0xFFFFFFFF;
        // A quarter of a cell along the normal (in local units).
        volume.normalBias = 0.25f * std::min({ cell.x, cell.y, cell.z });
        // The table's contents are final after Compile (the sun map's slot): updateIrradianceVolumeUniforms.
        const uint64_t tableAddress = bufferReadRef(m_irradianceTableBuffers[frameIndex]);
        uniformData.irradianceVolumeReference = tableAddress;

        // A cleared volume (zero SH: nothing lit) before its first probes are.
        nri::Buffer* shBuffer = &state.SH;
        if (state.NeedsClear)
        {
            state.NeedsClear = false;
            const uint64_t bytes = sizeof(glm::vec4) * shaderio::IrradianceProbeSHStride * state.ProbeCount;
            m_renderGraph.AddPass("Irradiance Volume Clear", RGPassFlags::NeverCull,
                [](RGBuilder&) {},
                [shBuffer, bytes](RGPassContext& context)
                {
                    context.Cmd().fillBuffer(*shBuffer, 0, bytes, 0);
                    context.Cmd().executionBarrier();
                });
        }

        const uint32_t entryCount = static_cast<uint32_t>(m_drawList.size());
        const bool drawReady = (entryCount > 0 || voxels) && m_shadowDepthPipeline && m_shadowDepthMaskPipeline &&
            std::all_of(m_instanceCullingPipelines.begin(), m_instanceCullingPipelines.end(), [](const auto& pipeline) { return static_cast<bool>(pipeline); });
        if (!drawReady)
            return;
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const uint32_t blockCount = (entryCount + shaderio::CULL_BLOCK_SIZE - 1) / shaderio::CULL_BLOCK_SIZE;

        // --- The volume's sun shadow map: one orthographic view over the whole box (its bounding sphere), cached as a cascade is. ---
        if (m_shadowMaskLightIndex < m_lightBufferObjects.size())
        {
            const shaderio::LightData& sun = m_lightBufferObjects[m_shadowMaskLightIndex];
            const glm::vec3 towardsSun = glm::normalize(glm::vec3(sun.direction));
            const glm::vec3 lightForward = -towardsSun;
            const glm::vec3 lightUp = std::abs(lightForward.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
            const glm::mat4 lightRotation = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) * glm::lookAt(glm::vec3(0.0f), lightForward, lightUp);
            const glm::vec3 center(world[3]);
            const float radius = glm::length(scale * submission.Extents);
            const float casterReach = WorldUnits::FromMeters(100.0f);
            const glm::vec3 centerInLight = glm::vec3(lightRotation * glm::vec4(center, 1.0f));
            const float depthRange = 2.0f * radius + casterReach;
            const glm::mat4 view = glm::translate(glm::mat4(1.0f), glm::vec3(-centerInLight.x, -centerInLight.y, -centerInLight.z + radius + casterReach)) * lightRotation;
            const glm::mat4 projection = VolumeSunProjection(radius, depthRange);

            RGTextureDesc mapDesc;
            mapDesc.Size = RGSize::Absolute;
            mapDesc.Width = SunShadowResolution;
            mapDesc.Height = SunShadowResolution;
            mapDesc.Format = NRI_FORMAT_NONE; // the device's depth format
            mapDesc.Usage = NRI_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT;
            const RGTextureHistory history = m_renderGraph.GetHistoryTexture("Irradiance Volume Sun Shadow", mapDesc, 1);
            if (history.WasReset || m_frameOriginMoved) // (a new render origin: the old view is in the old render space)
                state.SunValid = false;
            const GeometryStreamer::Stats& streaming = m_geometryStreamer.GetStats();
            const uint64_t pageEvents = streaming.PageLoads + streaming.PageEvictions;
            if (std::exchange(state.SunPageEvents, pageEvents) != pageEvents || view != state.SunView || projection != state.SunProjection)
                state.SunDirty = true;
            // The voxel world in its sun map (VX3): another world, or more of it uploaded, draws the map again.
            const uint64_t voxelRevision = voxelShadowRevision();
            if (std::exchange(state.SunVoxelRevision, voxelRevision) != voxelRevision)
                state.SunValid = false;
            const float halfSize = 1.0f / state.SunProjection[0][0];
            for (uint32_t index = 0; index < m_frameChangedBoundsStatic && state.SunValid && !state.SunDirty; ++index)
            {
                const glm::vec4& sphere = m_frameChangedBounds[index];
                const glm::vec3 p(state.SunView * glm::vec4(glm::vec3(sphere), 1.0f));
                state.SunDirty = std::abs(p.x) - sphere.w <= halfSize && std::abs(p.y) - sphere.w <= halfSize && p.z - sphere.w <= state.SunDepthRange;
            }
            // Drawn at once when it has nothing yet; otherwise at most every fourth frame while it keeps changing (a sun crossing the
            // sky moves it every frame; the probes' light follows within a few frames).
            const uint64_t frame = m_sceneFrameCounter;
            if (!state.SunValid || (state.SunDirty && frame - state.SunDrawnFrame >= 4))
            {
                state.SunView = view;
                state.SunProjection = projection;
                state.SunTexelWorld = 2.0f * radius / static_cast<float>(SunShadowResolution);
                state.SunDepthRange = depthRange;
                state.SunDrawnFrame = frame;
                state.SunValid = true;
                state.SunDirty = false;
                m_irradianceSunDrawn = true;
                addSunDepthPasses("Irradiance Volume Sun Culling", "Irradiance Volume Sun Shadow", "Irradiance Volume Sun Voxel Culling",
                                  history.Textures[0], SunShadowResolution, projection * view, lightForward, &m_irradianceSunUniforms[frameIndex],
                                  &m_irradianceSunCullViews[frameIndex],
                                  -4.0f * state.SunTexelWorld / depthRange);
            }
            m_irradianceSunMap = history.Textures[0];
            volume.sunViewProj = state.SunProjection * state.SunView;
            volume.sunShadowResolution = SunShadowResolution;
            volume.sunTexelWorld = state.SunTexelWorld;
            volume.sunDepthRange = state.SunDepthRange;
        }
        else
        {
            state.SunValid = false;
        }

        // --- This frame's captures: the queue's next probes. ---
        // The budget is a rate, that of 60 frames a second: with two a frame at 180 Hz, land streaming in past a walking player took 2-4 ms
        // of every frame.
        uint32_t budget = m_irradianceProbesPerFrame;
        const auto captureTime = std::chrono::steady_clock::now();
        const double sinceCapture = std::chrono::duration<double>(captureTime - std::exchange(state.CaptureClock, captureTime)).count();
        state.CaptureCredit = std::min(state.CaptureCredit + sinceCapture * 60.0 * budget, static_cast<double>(budget));
        budget = static_cast<uint32_t>(state.CaptureCredit);
        uint32_t count = 0;
        uint32_t* probeList = static_cast<uint32_t*>(m_irradianceProbeListBuffersMapped[frameIndex]);
        while (count < budget)
        {
            const bool recapturesLeft = state.RecaptureHead < state.RecaptureQueue.size();
            const bool capturesLeft = state.QueueHead < state.CaptureQueue.size();
            if (!recapturesLeft && !capturesLeft)
                break;
            const bool recapture = recapturesLeft && (state.RecaptureNext || !capturesLeft);
            state.RecaptureNext = !recapture;
            const uint32_t probe = recapture ? state.RecaptureQueue[state.RecaptureHead++] : state.CaptureQueue[state.QueueHead++];
            state.Queued[probe] = 0;
            probeList[count] = probe;
            m_irradianceCaptureFrame.Centers[count] = glm::vec3(world * glm::vec4(probeLocal(probe), 1.0f));
            if (!state.Cached[probe])
            {
                state.Cached[probe] = 1;
                ++state.CachedCount;
            }
            ++count;
        }
        if (state.QueueHead == state.CaptureQueue.size())
        {
            state.CaptureQueue.clear();
            state.QueueHead = 0;
        }
        if (state.RecaptureHead == state.RecaptureQueue.size())
        {
            state.RecaptureQueue.clear();
            state.RecaptureHead = 0;
        }
        state.CaptureCredit = std::max(state.CaptureCredit - count, 0.0);
        m_irradianceCaptureFrame.Count = count;

        if (count > 0)
        {
            for (uint32_t face = 0; face < 6 * count; ++face)
            {
                if (!m_irradianceFaceUniforms[frameIndex][face])
                {
                    m_irradianceFaceUniforms[frameIndex][face] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::UniformBufferObject), .usage = NRI_BUFFER_USAGE_UNIFORM });
                    m_irradianceFaceUniformsMapped[frameIndex][face] = m_irradianceFaceUniforms[frameIndex][face].map(0, sizeof(shaderio::UniformBufferObject));
                }
            }

            // Per probe the draw list within its reach (a box around it; the culling has side planes only, in x and z): what lies
            // farther shows as sky. Each face then culls its clusters to its view (the task stage).
            // Four cells, at least 20 m: the drawn instances (most of a capture's cost) grow with its square.
            const float reach = std::max(4.0f * std::max({ cell.x * scale.x, cell.y * scale.y, cell.z * scale.z }), WorldUnits::FromMeters(20.0f));
            std::array<ViewDrawResources, shaderio::MaxIrradianceProbesPerFrame> draws{};
            std::vector<CullingJob> culling;
            for (uint32_t k = 0; k < count; ++k)
            {
                const glm::vec3 center = m_irradianceCaptureFrame.Centers[k];
                shaderio::CullView cull{};
                cull.frustum.planes[0] = glm::vec4(1.0f, 0.0f, 0.0f, reach - center.x);
                cull.frustum.planes[1] = glm::vec4(-1.0f, 0.0f, 0.0f, reach + center.x);
                cull.frustum.planes[2] = glm::vec4(0.0f, 0.0f, 1.0f, reach - center.z);
                cull.frustum.planes[3] = glm::vec4(0.0f, 0.0f, -1.0f, reach + center.z);
                std::copy(m_drawBucketStarts.begin(), m_drawBucketStarts.end(), cull.bucketStart);
                cull.entryCount = entryCount;
                cull.blockCount = blockCount;
                cull.flags = shaderio::CULL_INSTANCES | shaderio::CULL_NO_DISTANT | shaderio::CULL_CAPTURE;
                nri::Buffer* cullViewBuffer = &m_irradianceCullViews[frameIndex][k];
                memcpy(cullViewBuffer->map(0, sizeof(cull)), &cull, sizeof(cull));
                cullViewBuffer->unmap();
                if (entryCount == 0)
                    continue; // (voxels only)

                ViewDrawResources& probeDraws = draws[k];
                probeDraws.VisibleInstances = m_renderGraph.CreateBuffer("Irradiance Probe Visible Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                probeDraws.Commands = m_renderGraph.CreateBuffer("Irradiance Probe Draw Commands", { sizeof(shaderio::MeshTasksIndirectCommand) * entryCount, NRI_BUFFER_USAGE_INDIRECT });
                probeDraws.Counts = m_renderGraph.CreateBuffer("Irradiance Probe Draw Counts", { sizeof(shaderio::CullCounts), NRI_BUFFER_USAGE_INDIRECT });
                probeDraws.LateInstances = m_renderGraph.CreateBuffer("Irradiance Probe Late Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                const RGBuffer flags = m_renderGraph.CreateBuffer("Irradiance Probe Cull Flags", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                const RGBuffer blocks = m_renderGraph.CreateBuffer("Irradiance Probe Cull Blocks", { sizeof(shaderio::CullBlock) * blockCount, NRI_BUFFER_USAGE_STORAGE });
                culling.push_back({ probeDraws, flags, blocks, &m_irradianceFaceUniforms[frameIndex][k * 6], cullViewBuffer });
            }
            addCullingDispatchPass("Irradiance Probe Culling", std::move(culling), entryCount, RGTexture{});

            // The voxel world's surface bricks per probe (VX3; addVoxelPointCulling: from its centre, within the same reach box).
            VoxelPointListArray voxelLists{};
            if (voxels)
            {
                std::array<VoxelPointView, shaderio::MaxIrradianceProbesPerFrame> points{};
                for (uint32_t k = 0; k < count; ++k)
                    points[k] = { &m_irradianceFaceUniforms[frameIndex][k * 6], &m_irradianceCullViews[frameIndex][k], m_irradianceCaptureFrame.Centers[k] };
                static constexpr VoxelPointPassNames kCaptureVoxelNames{ "Irradiance Probe Voxel Clear", "Irradiance Probe Voxel Culling",
                                                                         "Irradiance Probe Voxel Counts", "Irradiance Probe Voxel Bricks",
                                                                         "Irradiance Probe Voxel Near Bricks", "Irradiance Probe Voxel Unused" };
                voxelLists = addVoxelPointCulling(kCaptureVoxelNames, std::span<const VoxelPointView>(points.data(), count));
            }

            // The faces: row k holds probe k's six (+X, -X, +Y, -Y, +Z, -Z), unlit.
            constexpr uint32_t faceSize = shaderio::IrradianceProbeFaceSize;
            RGTextureDesc atlasDesc;
            atlasDesc.Size = RGSize::Absolute;
            atlasDesc.Width = 6 * faceSize;
            atlasDesc.Height = count * faceSize;
            atlasDesc.Format = NRI_FORMAT_R16G16B16A16_SFLOAT;
            const RGTexture albedo = m_renderGraph.CreateTexture("Irradiance Probe Albedo", atlasDesc);
            const RGTexture emission = m_renderGraph.CreateTexture("Irradiance Probe Emission", atlasDesc);
            atlasDesc.Format = NRI_FORMAT_NONE;
            atlasDesc.Usage = NRI_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT;
            const RGTexture depth = m_renderGraph.CreateTexture("Irradiance Probe Depth", atlasDesc);
            const nri::Extent2D atlasExtent{ 6 * faceSize, count * faceSize };
            m_renderGraph.AddPass("Irradiance Probe Capture", RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    builder.ColorTarget(albedo, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                    builder.ColorTarget(emission, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                    builder.DepthTarget(depth, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0 }); // reverse Z: 0 is the sky
                    builder.SetRenderArea(atlasExtent);
                    ReadGpuScene(builder, resources);
                    ReadIfValid(builder, resources.SkinnedVertices);
                    for (uint32_t k = 0; k < count; ++k)
                    {
                        if (entryCount > 0)
                            ReadViewDraws(builder, draws[k]);
                        readVoxelPointLists(builder, voxelLists[k]);
                    }
                },
                [this, draws, count, atlasExtent, entryCount, voxelLists, centers = m_irradianceCaptureFrame.Centers](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.setDepthTestEnable(true);
                    cmd.setDepthWriteEnable(true);
                    cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                    for (uint32_t attachment = 0; attachment < 2; ++attachment)
                    {
                        cmd.setColorBlendEnable(attachment, false);
                        cmd.setColorWriteMask(attachment, nri::ColorComponent::All);
                    }
                    for (uint32_t k = 0; k < count; ++k)
                    {
                        MeshletDrawCursor cursor{};
                        if (entryCount > 0)
                        {
                            cursor = beginMeshletDraws(context, draws[k]);
                            cursor.references.ssaoTextureIndex = 0xFFFFFFFF;
                            cursor.taskFlags = (cursor.taskFlags & ~shaderio::MESHLET_COUNT_TRIANGLES) | shaderio::MESHLET_CULL_FRUSTUM;
                        }
                        for (uint32_t face = 0; face < 6; ++face)
                        {
                            const float x = static_cast<float>(face * faceSize);
                            const float y = static_cast<float>(k * faceSize);
                            const float size = static_cast<float>(faceSize);
                            cmd.setViewportWithCount({ x, y + size, size, -size }, 0.0f, 1.0f); // the graph's flipped viewport on the face
                            cmd.setScissorRect(static_cast<int32_t>(x), static_cast<int32_t>(y), faceSize, faceSize);
                            // The probe's voxel bricks first (walked from its centre: their albedo, emission, normal and depth).
                            drawVoxelPointBricks(context, voxelLists[k], bufferReadRef(m_irradianceFaceUniforms[frameIndex][k * 6 + face]), centers[k], 0.0f,
                                                 0.0f, m_voxelCaptureNearPipeline, m_voxelCapturePipeline);
                            if (entryCount == 0)
                                continue;
                            // The voxel draw bound its own pipelines: the meshes' is bound again. (Without this, from the second face on
                            // the cursor still thought the capture pipeline bound and drew the meshes with the voxel shaders -- reading
                            // the meshlet push data as voxel data: garbage on D3D12, a read of address 0 and a lost device on Vulkan.)
                            cursor.boundPipeline = nullptr;
                            cursor.references.matrixReference = bufferReadRef(m_irradianceFaceUniforms[frameIndex][k * 6 + face]);
                            const nri::Pipeline& capturePipe = (!m_virtualTextures.HasRegisteredTextures() && m_irradianceCaptureNoVTPipeline)
                                                                   ? m_irradianceCaptureNoVTPipeline : m_irradianceCapturePipeline;
                            drawMeshletBucket(cmd, cursor, RenderBucket::Opaque, capturePipe, NRI_CULL_MODE_BACK, true, false);
                            drawMeshletBucket(cmd, cursor, RenderBucket::OpaqueDoubleSided, capturePipe, NRI_CULL_MODE_NONE, true, false);
                            drawMeshletBucket(cmd, cursor, RenderBucket::Mask, capturePipe, NRI_CULL_MODE_BACK, true, false);
                            drawMeshletBucket(cmd, cursor, RenderBucket::MaskDoubleSided, capturePipe, NRI_CULL_MODE_NONE, true, false);
                            drawMeshletBucket(cmd, cursor, RenderBucket::Unlit, capturePipe, NRI_CULL_MODE_BACK, true, false);
                            drawMeshletBucket(cmd, cursor, RenderBucket::UnlitDoubleSided, capturePipe, NRI_CULL_MODE_NONE, true, false);
                        }
                    }
                    cmd.setViewportWithCount({ 0.0f, static_cast<float>(atlasExtent.height), static_cast<float>(atlasExtent.width), -static_cast<float>(atlasExtent.height) }, 0.0f, 1.0f);
                    cmd.setScissorWithCount(atlasExtent);
                });

            // The faces into each probe's surface cache and distance SH (the volume's buffers are outside the graph: a full barrier).
            nri::Buffer* probeListBuffer = &m_irradianceProbeListBuffers[frameIndex];
            const float maxDistance = 2.0f * glm::length(glm::vec3(world * glm::vec4(cell, 0.0f))); // two cells' diagonals (world units)
            m_renderGraph.AddPass("Irradiance Probe Pack", RGPassFlags::NeverCull,
                [&](RGBuilder& builder)
                {
                    builder.Read(albedo);
                    builder.Read(emission);
                    builder.Read(depth);
                },
                [this, albedo, emission, depth, count, tableAddress, probeListBuffer, maxDistance](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    shaderio::PushConstantIrradianceProbePack push{};
                    push.probeIndicesReference = bufferReadRef(*probeListBuffer);
                    push.volumeReference = tableAddress;
                    push.albedoTextureIndex = uniformData.imageHeapIndexOffset + context.Slot(albedo);
                    push.emissionTextureIndex = uniformData.imageHeapIndexOffset + context.Slot(emission);
                    push.depthTextureIndex = uniformData.imageHeapIndexOffset + context.Slot(depth);
                    push.probesThisFrame = count;
                    push.nearPlane = WorldUnits::FromMeters(0.05f); // the faces' projection (updateIrradianceVolumeUniforms)
                    push.maxDistance = maxDistance;
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_irradiancePackPipeline);
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch(count, 1, 1);
                    cmd.executionBarrier();
                });
        }

        // --- This frame's relights: the probes just captured, then the captured ones in turn. ---
        uint32_t* relightList = static_cast<uint32_t*>(m_irradianceRelightListBuffersMapped[frameIndex]);
        uint32_t relightCount = 0;
        for (uint32_t k = 0; k < count; ++k)
            relightList[relightCount++] = probeList[k];
        const uint32_t relightBudget = std::min(m_irradianceRelightsPerFrame, shaderio::MaxIrradianceRelightsPerFrame);
        for (uint32_t scanned = 0; scanned < state.ProbeCount && relightCount < relightBudget && state.CachedCount > 0; ++scanned)
        {
            const uint32_t probe = state.RelightCursor;
            state.RelightCursor = (state.RelightCursor + 1) % state.ProbeCount;
            if (state.Cached[probe])
                relightList[relightCount++] = probe;
        }
        if (relightCount == 0)
            return;
        nri::Buffer* relightListBuffer = &m_irradianceRelightListBuffers[frameIndex];
        const RGTexture sunMap = m_irradianceSunMap;
        m_renderGraph.AddPass("Irradiance Probe Relight", RGPassFlags::NeverCull,
            [&](RGBuilder& builder)
            {
                if (sunMap.IsValid())
                    builder.Read(sunMap);
                ReadShadowMaps(builder, resources); // the local lights' atlas (and the sun's cascades) when they run
            },
            [this, relightCount, tableAddress, relightListBuffer](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                shaderio::PushConstantIrradianceRelight push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.probeIndicesReference = bufferReadRef(*relightListBuffer);
                push.volumeReference = tableAddress;
                push.probeCount = relightCount;
                push.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_irradianceRelightPipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch(relightCount, 1, 1);
                cmd.executionBarrier();
            });
    }

    void Renderer::addLightProbeGatherPass()
    {
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (uniformData.irradianceVolumeReference == 0 || uniformData.diffuseGIMode != 4 || m_frame.runPathTracer || !m_lightProbeGatherPipeline)
            return;
        // One pixel of each 2 x 2 block; the lighting finds the blends of its own surface by their pixels' depth.
        const uint32_t pixelStep = tracedDepth().IsValid() ? 2u : 1u;
        const auto extent = TracedExtent(m_frame.renderExtent, pixelStep);
        RGTextureDesc desc;
        desc.Size = RGSize::Absolute;
        desc.Width = extent.width;
        desc.Height = extent.height;
        desc.Format = NRI_FORMAT_R16G16B16A16_SFLOAT;
        resources.LightProbes = { m_renderGraph.CreateTexture("Light Probes Red", desc), m_renderGraph.CreateTexture("Light Probes Green", desc),
                                  m_renderGraph.CreateTexture("Light Probes Blue", desc), m_renderGraph.CreateTexture("Light Probes Sky", desc), {} };
        desc.Format = NRI_FORMAT_R8_UNORM;
        resources.LightProbes[4] = m_renderGraph.CreateTexture("Light Probes Weight", desc);
        m_renderGraph.AddPass("Light Probe Gather", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.Depth);
                builder.Read(resources.GBufferNormal);
                for (const RGTexture target : resources.LightProbes)
                    builder.ColorTarget(target, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                builder.SetRenderArea(extent);
            },
            [this, res = &resources, pixelStep](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_lightProbeGatherPipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                for (uint32_t attachment = 0; attachment < static_cast<uint32_t>(res->LightProbes.size()); ++attachment)
                {
                    cmd.setColorBlendEnable(attachment, false);
                    cmd.setColorWriteMask(attachment, nri::ColorComponent::All);
                }
                shaderio::PushConstantLightProbeGather push{};
                push.invViewProj = uniformData.invViewProj;
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.viewportSize = glm::vec2(static_cast<float>(m_frame.renderExtent.width), static_cast<float>(m_frame.renderExtent.height));
                push.depthTextureIndex = context.Slot(res->Depth);
                push.normalTextureIndex = context.Slot(res->GBufferNormal);
                push.pixelStep = pixelStep;
                cmd.pushData(&push, sizeof(push));
                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
    }

    void Renderer::updateIrradianceVolumeUniforms()
    {
        if (uniformData.irradianceVolumeReference == 0)
            return;
        // The table, with the sun map's slot (graph texture: known after Compile).
        m_irradianceTable.sunShadowTextureIndex = m_irradianceSunMap.IsValid() ? m_renderGraph.GetSlotOr(m_irradianceSunMap, 0xFFFFFFFF) : 0xFFFFFFFF;
        memcpy(m_irradianceTableBuffersMapped[frameIndex], &m_irradianceTable, sizeof(shaderio::GpuIrradianceVolume));

        // The sun map's view: a copy of the frame's uniforms with it (the culling, task and mesh stages; the cluster LOD stays the
        // camera's).
        if (m_irradianceSunDrawn)
        {
            const IrradianceVolumeState& state = m_irradianceVolume;
            shaderio::UniformBufferObject uniforms = uniformData;
            uniforms.view = uniforms.prevView = state.SunView;
            uniforms.proj = uniforms.nonJitteredProj = uniforms.prevProj = state.SunProjection;
            uniforms.invViewProj = glm::inverse(state.SunProjection * state.SunView);
            uniforms.frustum = uniforms.frozenFrustum = shaderio::Frustum{ state.SunProjection * state.SunView };
            uniforms.jitterOffset = glm::vec2(0.0f);
            uniforms.prevJitterOffset = glm::vec2(0.0f);
            uniforms.clusterStatsReference = 0;
            uniforms.sunShadowCascadesReference = 0;
            memcpy(m_irradianceSunUniformsMapped[frameIndex], &uniforms, sizeof(shaderio::UniformBufferObject));
        }

        // Each capture face's copy of the frame's uniforms (its view; the cluster LOD from the probe at the face's resolution).
        const float nearPlane = WorldUnits::FromMeters(0.05f);
        const glm::mat4 projection = VolumeFaceProjection(nearPlane);
        for (uint32_t k = 0; k < m_irradianceCaptureFrame.Count; ++k)
        {
            const glm::vec3 center = m_irradianceCaptureFrame.Centers[k];
            for (uint32_t face = 0; face < 6; ++face)
            {
                const glm::mat4 view = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) *
                                       glm::lookAt(center, center + kVolumeDirections[face], kVolumeUps[face]);
                shaderio::UniformBufferObject uniforms = uniformData;
                uniforms.view = uniforms.prevView = uniforms.frozenView = view;
                uniforms.proj = uniforms.nonJitteredProj = uniforms.prevProj = uniforms.frozenProj = projection;
                uniforms.invViewProj = glm::inverse(projection * view);
                uniforms.cameraWorldPos = uniforms.frozenCameraWorldPos = glm::vec4(center, 0.0f);
                uniforms.frustum = uniforms.frozenFrustum = shaderio::Frustum{ projection * view };
                uniforms.jitterOffset = glm::vec2(0.0f);
                uniforms.prevJitterOffset = glm::vec2(0.0f);
                uniforms.lodErrorThreshold = m_lodErrorPixels / static_cast<float>(shaderio::IrradianceProbeFaceSize);
                uniforms.lodCameraNear = nearPlane;
                uniforms.clusterStatsReference = 0;
                uniforms.mipFeedbackReference = 0; // the faces report no mips
                memcpy(m_irradianceFaceUniformsMapped[frameIndex][k * 6 + face], &uniforms, sizeof(shaderio::UniformBufferObject));
            }
        }
    }
}
