// The sun's cascaded shadow maps (RS1, docs/Backlog.md "Raster versions of the RT features"; Settings > Sun Shadows: Shadow Maps):
// the raster version of the RT shadow mask, measured against it. UE5's directional light without virtual shadow maps:
//   - Stable cascades: the camera's view up to the shadow distance split by the cascade distribution exponent, each split's bounding
//     sphere as the cascade (its size does not change as the camera turns), its position snapped to whole texels in the light's
//     space -- against the world origin, not the render origin, so the edges stand still through an origin rebase too.
//   - Orthographic, reverse Z (1 towards the sun) like the cameras; casters in front of the near plane flattened onto it (depth
//     clamp, "pancaking") so the near plane stays close and the depth precise. Slope-scaled raster bias on the casters.
//   - Per cascade the camera's GPU culling (frustum only) and the visibility pass's meshlet draws into a depth target: opaque and
//     masked surfaces (alpha tested), unlit ones too, both faces -- what the RT shadow rays hit (ray_shadow_passes skips the
//     transparent ones). The cluster LOD stays the camera's, so a surface shadows the same triangles it is drawn with.
//   - Cached (Settings > Sun Shadows > Cache Cascades; UE's cached shadow maps): each cascade's map persists with the view it was
//     drawn with. It is drawn again only when that view changes (its snapped position, its size, the sun), something drawn inside
//     it changed (an instance added, removed, moved, deformed or given another material: GpuScene::TakeChangedBounds against the
//     cascade's box, open towards the sun) or streamed geometry changed. The nearest cascade then draws at once; of the farther
//     ones at most one a frame, the one waiting longest for its interval (the second every other frame, the rest every fourth).
//     A cascade not drawn this frame is looked up through its own older view (consistent with its map); where that no longer
//     reaches, the lookup takes the next cascade (ShadowMaps.slang). A still camera and scene draw nothing.
//     With a voxel world in the maps (its bricks cost several ms a cascade) each cascade is drawn a little larger than the view
//     needs and kept until the camera leaves that margin: walking draws one now and then instead of two every frame. And its
//     voxels are kept in a map of their own (UE's cached whole scene shadows: the still world apart from what moves): a mesh that
//     moves -- a walking character -- draws the meshes over a copy of it, not the voxels again.
//   - The voxels' map scrolls: when the view leaves it, or land streams in, its texels are copied to their new place and only the
//     uncovered strips and the changed rectangles are drawn (ShadowMapScroll.h). For that the cascades keep one long depth range along
//     the sun, in the same place for kilometres (32 bit float depth: a hundredth of a millimetre).
//   - The resolve (ShadowMapResolve.slang) writes the RT shadow mask's format into RawShadowMask; the deferred lighting reads it as
//     it reads the ray traced one. The forward and particle passes look the cascades up themselves (ShadowMaps.slang).
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Voxel/VoxelSceneWorld.h"

#include <algorithm>
#include <bit>

#include "FrameGraphResources.h"

namespace Nox
{
    namespace
    {
        // Graph names must outlive the graph: a literal per cascade.
        constexpr const char* kCullNames[shaderio::MaxShadowCascades] = { "Sun Shadow Cascade 0 Culling", "Sun Shadow Cascade 1 Culling", "Sun Shadow Cascade 2 Culling", "Sun Shadow Cascade 3 Culling" };
        constexpr const char* kDepthNames[shaderio::MaxShadowCascades] = { "Sun Shadow Cascade 0", "Sun Shadow Cascade 1", "Sun Shadow Cascade 2", "Sun Shadow Cascade 3" };
        constexpr const char* kMapNames[shaderio::MaxShadowCascades] = { "Sun Shadow Map 0", "Sun Shadow Map 1", "Sun Shadow Map 2", "Sun Shadow Map 3" };
        constexpr const char* kVoxelMapNames[shaderio::MaxShadowCascades] = { "Sun Shadow Voxels 0", "Sun Shadow Voxels 1", "Sun Shadow Voxels 2",
                                                                              "Sun Shadow Voxels 3" };
        constexpr const char* kVoxelMapNames2[shaderio::MaxShadowCascades] = { "Sun Shadow Voxels 0 (2)", "Sun Shadow Voxels 1 (2)", "Sun Shadow Voxels 2 (2)",
                                                                               "Sun Shadow Voxels 3 (2)" };
        constexpr const char* kVoxelDepthNames[shaderio::MaxShadowCascades] = { "Sun Shadow Cascade 0 Voxels", "Sun Shadow Cascade 1 Voxels",
                                                                                "Sun Shadow Cascade 2 Voxels", "Sun Shadow Cascade 3 Voxels" };
        constexpr const char* kVoxelCullNames[shaderio::MaxShadowCascades] = { "Sun Shadow Cascade 0 Voxel Culling", "Sun Shadow Cascade 1 Voxel Culling",
                                                                             "Sun Shadow Cascade 2 Voxel Culling", "Sun Shadow Cascade 3 Voxel Culling" };

        // Reverse-Z orthographic projection of the light's view box: x / y within +-halfSize, view z (towards the scene) from 0 (depth 1)
        // to depthRange (depth 0) -- EditorCamera's orthographic projection.
        glm::mat4 ReverseZOrthographic(float halfSize, float depthRange)
        {
            return glm::mat4(1.0f / halfSize, 0.0f, 0.0f, 0.0f,
                             0.0f, 1.0f / halfSize, 0.0f, 0.0f,
                             0.0f, 0.0f, -1.0f / depthRange, 0.0f,
                             0.0f, 0.0f, 1.0f, 1.0f);
        }
    }

    void Renderer::createShadowMapPipelines(bool forceCompile)
    {
        // Depth only: the visibility pass's task and mesh stages (the cascade's view from its copy of the uniforms).
        nri::PipelineDesc depth{};
        depth.forceCompile = forceCompile;
        depth.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/Material_PBR_MeshTask.slang" });
        depth.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/VisibilityBuffer.slang" });
        depth.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "depthFragMain", .sourcePath = "assets/shaders/VisibilityBuffer.slang" });
        m_shadowDepthPipeline = m_device.createPipeline(depth, m_shaderCompiler.handle());
        depth.shaders.back().entryPoint = "depthMaskFragMain";
        m_shadowDepthMaskPipeline = m_device.createPipeline(depth, m_shaderCompiler.handle());

        nri::PipelineDesc resolve{};
        resolve.forceCompile = forceCompile;
        resolve.colorFormats = { NRI_FORMAT_R16G16_SFLOAT }; // RawShadowMask
        resolve.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/ShadowMapResolve.slang" });
        resolve.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/ShadowMapResolve.slang" });
        resolve.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/ShadowMapResolve.slang" });
        m_shadowMapResolvePipeline = m_device.createPipeline(resolve, m_shaderCompiler.handle());
        resolve.colorFormats = {}; // depth only
        resolve.shaders.back().entryPoint = "scrollFragMain";
        m_shadowMapScrollPipeline = m_device.createPipeline(resolve, m_shaderCompiler.handle());
        resolve.shaders.back().entryPoint = "clearFragMain";
        m_shadowTileClearPipeline = m_device.createPipeline(resolve, m_shaderCompiler.handle());

        nri::PipelineDesc lamps{};
        lamps.forceCompile = forceCompile;
        lamps.colorFormats = { NRI_FORMAT_R32G32_UINT };
        lamps.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/LampShadows.slang" });
        lamps.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/LampShadows.slang" });
        lamps.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "checkMain", .sourcePath = "assets/shaders/LampShadows.slang" });
        m_lampShadowCheckPipeline = m_device.createPipeline(lamps, m_shaderCompiler.handle());
        lamps.shaders.back().entryPoint = "fragMain";
        m_lampShadowsPipeline = m_device.createPipeline(lamps, m_shaderCompiler.handle());
    }

    void Renderer::addLampShadowPasses()
    {
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const bool contactShadowsOfSun = m_frame.shadowMapsAdded && uniformData.contactShadowLength > 0.0f;
        // (A texel holds 15 lamps; with more shadow maps the lighting looks them up itself.)
        if ((!m_frame.localShadowsAdded && !contactShadowsOfSun) || m_localShadowLightCount > 15 || uniformData.enableRTShadows != 0 ||
            m_frame.runPathTracer || !m_lampShadowCheckPipeline || !m_lampShadowsPipeline)
            return;
        const auto addPass = [&](const char* name, const nri::Pipeline& pipeline, auto extent, RGTexture check)
        {
            RGTextureDesc desc;
            desc.Size = RGSize::Absolute;
            desc.Width = extent.width;
            desc.Height = extent.height;
            desc.Format = NRI_FORMAT_R32G32_UINT;
            const RGTexture target = m_renderGraph.CreateTexture(name, desc);
            m_renderGraph.AddPass(name, RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    builder.Read(resources.Depth);
                    builder.Read(resources.GBufferNormal);
                    builder.Read(resources.GBufferMaterial);
                    if (resources.LocalShadowAtlas.IsValid())
                        builder.Read(resources.LocalShadowAtlas);
                    if (check.IsValid())
                    {
                        builder.Read(check);
                        builder.Read(resources.TracedDepth);
                    }
                    builder.ColorTarget(target, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                    builder.SetRenderArea(extent);
                },
                [this, &pipeline, check, res = &resources](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthTestEnable(false);
                    cmd.setDepthWriteEnable(false);
                    cmd.setColorBlendEnable(0, false);
                    cmd.setColorWriteMask(0, nri::ColorComponent::All);
                    shaderio::PushConstantLampShadows push{};
                    push.invViewProj = uniformData.invViewProj;
                    push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                    push.viewportSize = glm::vec2(static_cast<float>(m_frame.renderExtent.width), static_cast<float>(m_frame.renderExtent.height));
                    push.depthTextureIndex = context.Slot(res->Depth);
                    push.normalTextureIndex = context.Slot(res->GBufferNormal);
                    push.materialTextureIndex = context.Slot(res->GBufferMaterial);
                    push.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                    push.checkTextureIndex = check.IsValid() ? context.Slot(check) : 0xFFFFFFFF;
                    cmd.pushData(&push, sizeof(push));
                    nri::drawMeshTasks(cmd, 1, 1, 1);
                });
            return target;
        };
        const RGTexture check = tracedDepth().IsValid() ? addPass("Lamp Shadow Check", m_lampShadowCheckPipeline, TracedExtent(m_frame.renderExtent, 2), {}) : RGTexture{};
        resources.LampShadows = addPass("Lamp Shadows", m_lampShadowsPipeline, m_frame.renderExtent, check);
    }

    void Renderer::addShadowMapPasses()
    {
        const bool pathTracing = isPathTracingShown();
        const uint32_t entryCount = static_cast<uint32_t>(m_drawList.size());
        const bool cullingReady = std::all_of(m_instanceCullingPipelines.begin(), m_instanceCullingPipelines.end(), [](const auto& pipeline) { return static_cast<bool>(pipeline); });
        m_shadowCascadesDrawn = 0;
        // (Set to Ray Traced without ray traced shadows running: shadow maps all the same -- getSunShadowMapsActive.)
        // A voxel world drawn by Brick Boxes / Compute Rays and not in the ray tracing scene (VX7's ray traced only chunk meshes not there:
        // Voxels in Ray Tracing off, or still building): while one is on screen the sun takes the shadow maps, which hold it (the RT shadow
        // pass leaves the mask to them: RTPasses.cpp, m_frame.shadowMapsAdded). In it, Ray Traced sun shadows see the voxels.
        const bool voxelsNeedMaps = m_shadowsEnabled && voxelShadowsActive() && !m_voxelsInRayTracing;
        if (!(getSunShadowMapsActive() || voxelsNeedMaps) || pathTracing || m_shadowMaskLightIndex == ~0u ||
            m_shadowMaskLightIndex >= m_lightBufferObjects.size() || (entryCount == 0 && !voxelShadowsActive()) || !cullingReady ||
            !m_shadowDepthPipeline || !m_shadowDepthMaskPipeline || !m_shadowMapResolvePipeline)
        {
            // Changes go untracked meanwhile: the maps are drawn again when the cascades come back.
            for (SunCascadeCache& cache : m_sunCascadeCache)
                cache.Valid = false;
            return;
        }

        // Per frame slot: each cascade's uniforms and culling view, the cascade table.
        if (!m_shadowCascadeBuffers[frameIndex])
        {
            for (uint32_t cascade = 0; cascade < shaderio::MaxShadowCascades; ++cascade)
            {
                m_shadowCascadeUniforms[frameIndex][cascade] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::UniformBufferObject), .usage = NRI_BUFFER_USAGE_UNIFORM });
                m_shadowCascadeUniformsMapped[frameIndex][cascade] = m_shadowCascadeUniforms[frameIndex][cascade].map(0, sizeof(shaderio::UniformBufferObject));
                m_shadowCascadeCullViews[frameIndex][cascade] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::CullView), .usage = NRI_BUFFER_USAGE_UNIFORM });
            }
            m_shadowCascadeBuffers[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::GpuShadowCascades), .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_shadowCascadeBuffersMapped[frameIndex] = m_shadowCascadeBuffers[frameIndex].map(0, sizeof(shaderio::GpuShadowCascades));
        }

        // The camera (render space): position and axes from its view (Nox views look down +z), its projection's extents.
        const glm::mat4 invView = glm::inverse(uniformData.view);
        const glm::vec3 cameraPosition(invView[3]);
        const glm::vec3 cameraForward = glm::normalize(glm::vec3(invView[2]));
        const glm::mat4& proj = uniformData.nonJitteredProj;
        const bool orthographic = proj[3][3] != 0.0f;
        const float halfX = 1.0f / proj[0][0]; // perspective: per unit of distance
        const float halfY = 1.0f / proj[1][1];
        const float lateralSq = halfX * halfX + halfY * halfY;
        float nearDistance;
        float farDistance;
        if (orthographic)
        {
            // An orthographic view has no perspective to spend texels on: its whole depth range (EditorCamera's orthographic projection).
            const float range = -1.0f / proj[2][2];
            farDistance = proj[3][2] * range;
            nearDistance = farDistance - range;
        }
        else
        {
            nearDistance = proj[3][2]; // the infinite reverse-Z projection's near plane
            farDistance = nearDistance + WorldUnits::FromMeters(m_shadowDistanceMeters);
        }

        // The sun: from it into the scene is the light view's +z (the cameras' convention: a flipped right-handed look-at).
        const shaderio::LightData& sun = m_lightBufferObjects[m_shadowMaskLightIndex];
        const glm::vec3 towardsSun = glm::normalize(glm::vec3(sun.direction));
        const glm::vec3 lightForward = -towardsSun;
        const glm::vec3 lightUp = std::abs(lightForward.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::mat4 lightRotation = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) * glm::lookAt(glm::vec3(0.0f), lightForward, lightUp);
        const glm::dmat3 lightRotationD = glm::dmat3(glm::mat3(lightRotation));
        const glm::dvec3 originInLight = lightRotationD * m_renderOrigin;

        const uint32_t count = std::clamp(m_shadowCascadeCount, 1u, shaderio::MaxShadowCascades);
        const uint32_t resolution = m_shadowMapResolution;
        const float exponent = m_shadowCascadeExponent;
        const float exponentTotal = std::pow(exponent, static_cast<float>(count)) - 1.0f;
        // Casters this far towards the sun beyond the cascade keep their depth (farther ones flatten onto the near plane).
        const float casterReach = WorldUnits::FromMeters(100.0f);

        shaderio::GpuShadowCascades& cascades = m_shadowCascades;
        cascades = {};
        cascades.count = count;
        cascades.filter = m_shadowFilter;
        cascades.resolution = resolution;
        cascades.normalBias = m_shadowNormalBias;
        cascades.depthBias = m_shadowDepthBias;
        cascades.blendFraction = m_shadowCascadeBlend;
        cascades.filterTexels = m_shadowFilterTexels;
        cascades.maxFilterTexels = std::max(m_shadowMaxFilterTexels, m_shadowFilterTexels);
        cascades.lightDirection = glm::vec4(towardsSun, std::tan(std::max(sun.spotParams.z, 0.0f)));

        std::array<float, shaderio::MaxShadowCascades> slopeBiasClamp{};
        // The sphere the view needs of each cascade: its centre (render space) and radius; the cascade is `margin` times as large.
        std::array<glm::vec4, shaderio::MaxShadowCascades> needed{};
        const bool voxelLayers = m_shadowCascadeCaching && voxelShadowsActive();
        const float margin = voxelLayers ? 1.12f : 1.0f;
        // The voxel cascades' depth range: a kilometre to both sides of a place on the sun's axis that stays until the camera has gone most
        // of the way to its end, so a cascade that follows the camera keeps every texel's depth.
        const double anchorReach = WorldUnits::FromMeters(1000.0f);
        const double cameraAlongSun = (lightRotationD * (m_renderOrigin + glm::dvec3(cameraPosition))).z;
        if (std::abs(cameraAlongSun - m_sunCascadeAnchor) > anchorReach * 0.5)
            m_sunCascadeAnchor = cameraAlongSun;
        float splitNear = nearDistance;
        for (uint32_t cascade = 0; cascade < count; ++cascade)
        {
            // UE's cascade distribution: each cascade `exponent` times as long as the one before.
            const float t = exponent > 1.0001f ? (std::pow(exponent, static_cast<float>(cascade + 1)) - 1.0f) / exponentTotal
                                               : static_cast<float>(cascade + 1) / static_cast<float>(count);
            const float splitFar = nearDistance + (farDistance - nearDistance) * t;

            // The smallest sphere around the slice's corners: on the view axis, from the slice's depths and the view's extents alone.
            float centerDistance;
            float radius;
            if (orthographic)
            {
                centerDistance = 0.5f * (splitNear + splitFar);
                radius = std::sqrt(0.25f * (splitFar - splitNear) * (splitFar - splitNear) + lateralSq);
            }
            else
            {
                centerDistance = 0.5f * (splitNear + splitFar) * (1.0f + lateralSq);
                if (centerDistance >= splitFar)
                {
                    centerDistance = splitFar;
                    radius = splitFar * std::sqrt(lateralSq);
                }
                else
                {
                    radius = std::sqrt((splitFar - centerDistance) * (splitFar - centerDistance) + splitFar * splitFar * lateralSq);
                }
            }
            const glm::vec3 center = cameraPosition + cameraForward * centerDistance;
            needed[cascade] = glm::vec4(center, radius);
            radius *= margin;
            const float texelWorld = 2.0f * radius / static_cast<float>(resolution);

            // Whole texels in the light's space, counted from the world origin.
            glm::dvec3 centerInLight = lightRotationD * (m_renderOrigin + glm::dvec3(center));
            centerInLight.x = std::floor(centerInLight.x / texelWorld) * texelWorld;
            centerInLight.y = std::floor(centerInLight.y / texelWorld) * texelWorld;
            const glm::vec3 snapped = glm::vec3(centerInLight - originInLight);

            // The sphere from depth casterReach to casterReach + its diameter.
            const float depthRange = voxelLayers ? static_cast<float>(2.0 * anchorReach) : 2.0f * radius + casterReach;
            const float nearest = voxelLayers ? static_cast<float>(m_sunCascadeAnchor - anchorReach - originInLight.z) : snapped.z - radius - casterReach;
            const glm::mat4 view = glm::translate(glm::mat4(1.0f), glm::vec3(-snapped.x, -snapped.y, -nearest)) * lightRotation;
            const glm::mat4 projection = ReverseZOrthographic(radius, depthRange);
            m_shadowCascadeViews[cascade] = view;
            m_shadowCascadeProjections[cascade] = projection;

            cascades.splitFar[cascade] = splitFar;
            cascades.texelWorldSize[cascade] = texelWorld;
            cascades.depthRangeWorld[cascade] = depthRange;
            // A caster's slope bias stays under a few texels' depth (edge-on triangles would otherwise float away from their shadow).
            slopeBiasClamp[cascade] = -4.0f * texelWorld / depthRange;
            splitNear = splitFar;
        }

        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        m_frame.shadowMapsAdded = true;
        m_frame.shadowCascadeCount = count;

        RGTextureDesc mapDesc;
        mapDesc.Size = RGSize::Absolute;
        mapDesc.Width = resolution;
        mapDesc.Height = resolution;
        mapDesc.Format = NRI_FORMAT_NONE; // the device's depth format
        mapDesc.Usage = NRI_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT;
        const float slopeBias = m_shadowSlopeBias;

        // Which cascades draw this frame (see the top of the file). What the maps were drawn with besides their views: another value
        // draws them all again, as does a new render origin (the cached views are in the old render space).
        const uint64_t frame = ++m_sunCascadeFrame;
        const uint64_t settings = (static_cast<uint64_t>(resolution) << 32) | std::bit_cast<uint32_t>(slopeBias);
        // The voxel world the maps hold (VX3): another world, more of it uploaded, or switched on / off draws them all again.
        const uint64_t voxelRevision = voxelShadowRevision();
        const bool voxelsChanged = std::exchange(m_sunCascadeVoxelRevision, voxelRevision) != voxelRevision;
        const bool invalidateAll = std::exchange(m_sunCascadeSettings, settings) != settings || (m_frameOriginMoved && !voxelLayers) || m_frameBoundsLost || voxelsChanged;
        // A new render origin: the voxel cascades' cached views go over into the new render space (every kilometre all four were drawn again
        // in one frame).
        if (const glm::dvec3 moved = m_renderOrigin - std::exchange(m_sunCascadeOrigin, m_renderOrigin); voxelLayers && moved != glm::dvec3(0.0))
            for (SunCascadeCache& cache : m_sunCascadeCache)
            {
                cache.View[3] = glm::vec4(glm::vec3(glm::dvec3(cache.View[3]) + glm::dmat3(glm::mat3(cache.View)) * moved), 1.0f);
                for (glm::vec4& sphere : cache.ChangedVoxels)
                    sphere = glm::vec4(glm::vec3(glm::dvec3(sphere) - moved), sphere.w);
            }
        const GeometryStreamer::Stats& streaming = m_geometryStreamer.GetStats();
        const uint64_t pageEvents = streaming.PageLoads + streaming.PageEvictions;
        const bool geometryChanged = std::exchange(m_sunCascadePageEvents, pageEvents) != pageEvents;
        std::array<RGTexture, shaderio::MaxShadowCascades> maps{};
        std::array<std::array<RGTexture, 2>, shaderio::MaxShadowCascades> layers{}; // the voxels alone, and the map they scroll into
        std::array<SunVoxelLayer, shaderio::MaxShadowCascades> layerDraws{};
        const auto sameDepths = [](const glm::mat4& a, const glm::mat4& b) { return std::abs(a[3].z - b[3].z) < WorldUnits::FromMeters(0.01f); };
        std::array<bool, shaderio::MaxShadowCascades> draw{}, whole{}; // drawn; with a new view and its voxels, not only the meshes
        for (uint32_t cascade = 0; cascade < count; ++cascade)
        {
            SunCascadeCache& cache = m_sunCascadeCache[cascade];
            const RGTextureHistory history = m_renderGraph.GetHistoryTexture(kMapNames[cascade], mapDesc, 1);
            maps[cascade] = history.Textures[0];
            if (history.WasReset || invalidateAll)
                cache.Valid = false;
            if (voxelLayers)
            {
                for (uint32_t half = 0; half < 2; ++half)
                {
                    const RGTextureHistory layer = m_renderGraph.GetHistoryTexture(half == 0 ? kVoxelMapNames[cascade] : kVoxelMapNames2[cascade], mapDesc, 1);
                    layers[cascade][half] = layer.Textures[0];
                    if (layer.WasReset && half == cache.Layer)
                        cache.Valid = false;
                }
            }
            if (!m_shadowCascadeCaching || !cache.Valid)
            {
                cache.Dirty = cache.WholeDirty = true;
                draw[cascade] = whole[cascade] = true;
                continue;
            }
            const float halfSize = 1.0f / cache.Projection[0][0];
            const auto across = [&](const glm::vec4& sphere, const glm::vec3& p) { return std::abs(p.x) - sphere.w <= halfSize && std::abs(p.y) - sphere.w <= halfSize; };
            // Drawn inside its box (the box open towards the sun: casters in front of it are flattened onto it).
            const auto touches = [&](const glm::vec4& sphere)
            {
                const glm::vec3 p(cache.View * glm::vec4(glm::vec3(sphere), 1.0f));
                return across(sphere, p) && p.z - sphere.w <= cache.DepthRange;
            };
            // Where this cascade shades: its stretch of view depth. (Within the cascade itself, not anywhere towards the sun: voxel land
            // streaming in far away under a low sun drew all cascades every frame.)
            const auto shadedHere = [&](const glm::vec4& sphere)
            {
                const float depth = glm::dot(glm::vec3(sphere) - cameraPosition, cameraForward);
                if (depth + sphere.w < (cascade == 0 ? nearDistance : cascades.splitFar[cascade - 1]) || depth - sphere.w > cascades.splitFar[cascade])
                    return false;
                const glm::vec3 p(cache.View * glm::vec4(glm::vec3(sphere), 1.0f));
                const float middle = (cache.View * glm::vec4(glm::vec3(needed[cascade]), 1.0f)).z;
                return across(sphere, p) && std::abs(p.z - middle) - sphere.w <= needed[cascade].w * margin;
            };

            // Another view than the map's?
            bool viewChanged = m_shadowCascadeProjections[cascade] != cache.Projection;
            if (!voxelLayers)
                viewChanged = viewChanged || m_shadowCascadeViews[cascade] != cache.View;
            else
            {
                // Still around what the view needs, and the same sun?
                const float drawn = 1.0f / cache.Projection[0][0], room = drawn - needed[cascade].w;
                const glm::vec2 p = glm::abs(glm::vec2(cache.View * glm::vec4(glm::vec3(needed[cascade]), 1.0f)));
                viewChanged = viewChanged || glm::mat3(m_shadowCascadeViews[cascade]) != glm::mat3(cache.View) || std::max(p.x, p.y) > room ||
                              !sameDepths(m_shadowCascadeViews[cascade], cache.View);
                std::ranges::copy_if(m_voxelFrameSpheres, std::back_inserter(cache.ChangedVoxels), touches);
            }
            cache.WholeDirty = cache.WholeDirty || viewChanged || !cache.ChangedVoxels.empty();
            cache.Dirty = cache.Dirty || cache.WholeDirty || geometryChanged || std::ranges::any_of(m_frameChangedBounds, touches);

            // Something that moved (or deforms) where this cascade shades is drawn this frame: a map drawn a few frames ago holds it where it
            // was, and it would shadow itself there (a falling piece's top dark and flickering, reported 2026-12-10). Elsewhere the far
            // cascades still take turns; what moves where another cascade shades leaves this one cached. A mesh that moved: only the meshes,
            // over the voxels kept (in the view they were drawn with, though the whole cascade may wait for its turn).
            draw[cascade] = std::ranges::any_of(m_frameChangedBounds, shadedHere);
            whole[cascade] = draw[cascade] && (!voxelLayers || std::ranges::any_of(m_voxelFrameSpheres, shadedHere));
        }
        if (m_shadowCascadeCaching)
        {
            if (m_sunCascadeCache[0].Dirty)
            {
                draw[0] = true;
                whole[0] = whole[0] || !voxelLayers || m_sunCascadeCache[0].WholeDirty;
            }
            // One farther cascade a frame: the one longest past its interval (the second every other frame, the rest every fourth).
            uint32_t best = count;
            float bestScore = 0.0f;
            for (uint32_t cascade = 1; cascade < count; ++cascade)
            {
                const SunCascadeCache& cache = m_sunCascadeCache[cascade];
                if (!cache.Dirty || (draw[cascade] && (whole[cascade] || !cache.WholeDirty)))
                    continue;
                const float score = static_cast<float>(frame - cache.DrawnFrame) / (cascade == 1 ? 2.0f : 4.0f);
                if (score > bestScore)
                {
                    bestScore = score;
                    best = cascade;
                }
            }
            if (best < count)
            {
                draw[best] = true;
                whole[best] = !voxelLayers || m_sunCascadeCache[best].WholeDirty;
            }
        }
        for (uint32_t cascade = 0; cascade < count; ++cascade)
        {
            SunCascadeCache& cache = m_sunCascadeCache[cascade];
            if (draw[cascade] && !whole[cascade])
            {
                cache.Dirty = cache.WholeDirty; // (the whole cascade still waits for its turn)
                if (!cache.Dirty)
                    cache.DrawnFrame = frame;
            }
            else if (draw[cascade])
            {
                if (voxelLayers)
                {
                    // Where the old map still shows what the new one needs: moved over, the rest drawn (whole when that is most of it).
                    SunVoxelLayer& layer = layerDraws[cascade];
                    const int32_t size = static_cast<int32_t>(resolution);
                    const glm::vec2 moved = (glm::vec2(cache.View[3]) - glm::vec2(m_shadowCascadeViews[cascade][3])) / cascades.texelWorldSize[cascade];
                    if (cache.Valid && m_shadowMapScrollPipeline && m_shadowCascadeProjections[cascade] == cache.Projection &&
                        glm::mat3(m_shadowCascadeViews[cascade]) == glm::mat3(cache.View) && sameDepths(m_shadowCascadeViews[cascade], cache.View) &&
                        std::max(std::abs(moved.x), std::abs(moved.y)) < static_cast<float>(size))
                    {
                        // (Texel rows run against the light view's y.)
                        layer.Offset = glm::ivec2(static_cast<int32_t>(std::lround(moved.x)), -static_cast<int32_t>(std::lround(moved.y)));
                        std::vector<TexelRect> rects = UncoveredStrips(layer.Offset.x, layer.Offset.y, size);
                        for (const glm::vec4& sphere : cache.ChangedVoxels)
                        {
                            const glm::vec4 p = m_shadowCascadeProjections[cascade] * m_shadowCascadeViews[cascade] * glm::vec4(glm::vec3(sphere), 1.0f);
                            const float x = (p.x * 0.5f + 0.5f) * size, y = (0.5f - p.y * 0.5f) * size, reach = sphere.w / cascades.texelWorldSize[cascade] + 1.0f;
                            const auto texel = [size](float v) { return static_cast<int32_t>(std::floor(std::clamp(v, -1.0f, static_cast<float>(size)))); };
                            rects.push_back({ texel(x - reach), texel(y - reach), texel(x + reach) + 1, texel(y + reach) + 1 });
                        }
                        rects = JoinRects(rects, shaderio::MaxShadowMapRects, size);
                        int64_t area = 0;
                        for (const TexelRect& rect : rects)
                            area += rect.Area();
                        if (area * 3 < int64_t(size) * size * 2)
                        {
                            layer.Previous = layers[cascade][cache.Layer];
                            layer.Rects = std::move(rects);
                            cache.Layer ^= 1u;
                        }
                    }
                    cache.ChangedVoxels.clear();
                }
                cache.View = m_shadowCascadeViews[cascade];
                cache.Projection = m_shadowCascadeProjections[cascade];
                cache.TexelWorld = cascades.texelWorldSize[cascade];
                cache.DepthRange = cascades.depthRangeWorld[cascade];
                cache.DrawnFrame = frame;
                cache.Valid = true;
                cache.Dirty = cache.WholeDirty = false;
                ++m_shadowCascadesDrawn;
            }
            // The lookup goes through the view the map holds (this frame's split distances choose the cascade).
            cascades.viewProj[cascade] = cache.Projection * cache.View;
            cascades.texelWorldSize[cascade] = cache.TexelWorld;
            cascades.depthRangeWorld[cascade] = cache.DepthRange;
            resources.SunShadowMaps[cascade] = maps[cascade];
        }

        for (uint32_t cascade = 0; cascade < count; ++cascade)
        {
            if (!draw[cascade])
                continue;
            SunVoxelLayer& layer = layerDraws[cascade];
            layer.Map = voxelLayers ? layers[cascade][m_sunCascadeCache[cascade].Layer] : RGTexture{};
            layer.Draw = whole[cascade];
            layer.PassName = kVoxelDepthNames[cascade];
            addSunDepthPasses(kCullNames[cascade], kDepthNames[cascade], kVoxelCullNames[cascade], maps[cascade], resolution, cascades.viewProj[cascade], lightForward,
                              &m_shadowCascadeUniforms[frameIndex][cascade], &m_shadowCascadeCullViews[frameIndex][cascade],
                              slopeBiasClamp[cascade], true, true, std::move(layer));
        }

        // The cascades into the shadow mask (the RT shadow mask's format; NRD does not run on it).
        m_renderGraph.AddPass("Sun Shadow Map Resolve", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.Depth);
                builder.Read(resources.GBufferNormal);
                builder.Read(resources.GBufferMaterial);
                ReadShadowMaps(builder, resources);
                builder.ColorTarget(resources.RawShadowMask, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 65504.0f, 1.0f, 0.0f, 0.0f });
                builder.SetRenderArea(m_frame.renderExtent);
            },
            [this, res = &resources](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_shadowMapResolvePipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A);

                shaderio::PushConstantShadowMapResolve push{};
                push.invViewProj = uniformData.invViewProj;
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.cascadesReference = bufferReadRef(m_shadowCascadeBuffers[frameIndex]);
                push.depthTextureIndex = context.Slot(res->Depth);
                push.gbufferNormalIndex = context.Slot(res->GBufferNormal);
                push.gbufferMaterialIndex = context.Slot(res->GBufferMaterial);
                push.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                push.viewportSize = glm::vec2(static_cast<float>(m_frame.renderExtent.width), static_cast<float>(m_frame.renderExtent.height));
                cmd.pushData(&push, sizeof(push));
                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
    }

    void Renderer::addSunDepthPasses(const char* cullName, const char* depthName, const char* voxelCullName, RGTexture map, uint32_t resolution,
                                     const glm::mat4& viewProj, const glm::vec3& lightForward, nri::Buffer* uniformBuffer, nri::Buffer* cullViewBuffer,
                                     float slopeBiasClamp, bool drawVoxels, bool depthClamp, SunVoxelLayer layer)
    {
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const uint32_t entryCount = static_cast<uint32_t>(m_drawList.size());
        const uint32_t blockCount = (entryCount + shaderio::CULL_BLOCK_SIZE - 1) / shaderio::CULL_BLOCK_SIZE;
        const nri::Extent2D mapExtent{ resolution, resolution };
        const float slopeBias = m_shadowSlopeBias;

        // What the view sees of the draw list: its side planes only (the culling has no near or far plane), so casters between it and
        // the sun stay.
        shaderio::CullView cull{};
        cull.frustum = shaderio::Frustum{ viewProj };
        cull.viewProj = viewProj;
        cull.previousViewProj = viewProj;
        std::copy(m_drawBucketStarts.begin(), m_drawBucketStarts.end(), cull.bucketStart);
        cull.entryCount = entryCount;
        cull.blockCount = blockCount;
        cull.flags = (m_instanceCullingEnabled ? shaderio::CULL_INSTANCES : 0u) | shaderio::CULL_NO_DISTANT;
        memcpy(cullViewBuffer->map(0, sizeof(cull)), &cull, sizeof(cull));
        cullViewBuffer->unmap();

        // The meshes (a scene of voxels only has none).
        ViewDrawResources draws;
        if (entryCount > 0)
        {
            draws.VisibleInstances = m_renderGraph.CreateBuffer("Sun Shadow Visible Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
            draws.Commands = m_renderGraph.CreateBuffer("Sun Shadow Draw Commands", { sizeof(shaderio::MeshTasksIndirectCommand) * entryCount, NRI_BUFFER_USAGE_INDIRECT });
            draws.Counts = m_renderGraph.CreateBuffer("Sun Shadow Draw Counts", { sizeof(shaderio::CullCounts), NRI_BUFFER_USAGE_INDIRECT });
            draws.LateInstances = m_renderGraph.CreateBuffer("Sun Shadow Late Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
            const RGBuffer flags = m_renderGraph.CreateBuffer("Sun Shadow Cull Flags", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
            const RGBuffer blocks = m_renderGraph.CreateBuffer("Sun Shadow Cull Blocks", { sizeof(shaderio::CullBlock) * blockCount, NRI_BUFFER_USAGE_STORAGE });
            addCullingDispatchPass(cullName, draws, flags, blocks, entryCount, RGTexture{}, uniformBuffer, cullViewBuffer);
        }

        // The voxel world's surface bricks in this cascade (VX3; Voxel.slang cullMain in its shadow phase: the cascade's side planes, no
        // occlusion, no near bricks), drawn after the meshes into the same map.
        RGBuffer voxelCounts, voxelBricks;
        const bool layered = layer.Map.IsValid();
        const bool scrolled = layered && layer.Draw && layer.Previous.IsValid();
        const bool voxels = drawVoxels && voxelShadowsActive() && (!layered || (layer.Draw && !(scrolled && layer.Rects.empty())));
        std::array<glm::uvec2, shaderio::MaxShadowMapRects> packedRects{};
        const uint32_t rectCount = scrolled ? static_cast<uint32_t>(std::min<size_t>(layer.Rects.size(), packedRects.size())) : 0u;
        for (uint32_t i = 0; i < rectCount; ++i)
        {
            const TexelRect& rect = layer.Rects[i];
            packedRects[i] = { static_cast<uint32_t>(rect.X0) | (static_cast<uint32_t>(rect.Y0) << 16u), static_cast<uint32_t>(rect.X1) | (static_cast<uint32_t>(rect.Y1) << 16u) };
        }
        // The map's texel in world units (an orthographic view: its half size is 1 / the length of the projection's first row).
        const float voxelTexel = 2.0f / (glm::length(glm::vec3(viewProj[0][0], viewProj[1][0], viewProj[2][0])) * static_cast<float>(resolution));
        const uint32_t surface = m_voxels.ResidentSurface;
        if (voxels)
        {
            voxelCounts = m_renderGraph.CreateBuffer("Sun Shadow Voxel Counts", { sizeof(shaderio::VoxelCullCounts), NRI_BUFFER_USAGE_INDIRECT });
            voxelBricks = m_renderGraph.CreateBuffer("Sun Shadow Voxel Bricks", { sizeof(uint32_t) * uint64_t(m_voxels.ListEntries), NRI_BUFFER_USAGE_STORAGE });
            const RGBuffer unused = m_renderGraph.CreateBuffer("Sun Shadow Voxel Unused", { sizeof(uint32_t) * uint64_t(m_voxels.ListEntries), NRI_BUFFER_USAGE_STORAGE });
            m_renderGraph.AddPass("Sun Shadow Voxel Clear", RGPassFlags::None,
                [&](RGBuilder& builder) { builder.Write(voxelCounts, RGBufferAccess::CopyDestination); },
                [voxelCounts](RGPassContext& context)
                {
                    nriCmdFillBuffer(context.Cmd().handle(), context.Buffer(voxelCounts), 0, sizeof(shaderio::VoxelCullCounts), 0);
                });
            m_renderGraph.AddPass(voxelCullName, RGPassFlags::None,
                [&](RGBuilder& builder)
                {
                    builder.Write(voxelCounts);
                    builder.Write(voxelBricks);
                    builder.Write(unused);
                },
                [this, voxelCounts, voxelBricks, unused, surface, uniformBuffer, cullViewBuffer, packedRects, rectCount, resolution](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    shaderio::PushConstantVoxelCull push{};
                    push.matrixReference = bufferReadRef(*uniformBuffer);
                    push.viewReference = bufferReadRef(*cullViewBuffer);
                    push.countsReference = context.BufferWriteRef(voxelCounts);
                    push.earlyReference = context.BufferWriteRef(voxelBricks);
                    push.lateReference = context.BufferWriteRef(unused);
                    push.nearReference = context.BufferWriteRef(unused);
                    push.hiZTextureIndex = 0xFFFFFFFF; // (no occlusion in a shadow view)
                    push.phase = 2;
                    push.shadowRectCount = rectCount;
                    push.shadowResolution = resolution;
                    std::copy(packedRects.begin(), packedRects.end(), push.shadowRects);
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelCullPipeline);
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch((surface + 63) / 64, 1, 1);
                    const nri::BufferBarrierDesc counted{ context.Buffer(voxelCounts), { nri::AccessBits::ShaderWrite, nri::StageBits::Compute },
                                                          { nri::AccessBits::ShaderRead | nri::AccessBits::ShaderWrite, nri::StageBits::Compute } };
                    cmd.resourceBarriers({}, std::span<const nri::BufferBarrierDesc>(&counted, 1));
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelArgsPipeline);
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch(1, 1, 1);
                });
        }

        const auto drawBricks = [this, uniformBuffer, slopeBias, voxelCounts, voxelBricks, lightForward, voxelTexel](RGPassContext& context)
        {
            nri::CommandBuffer& cmd = context.Cmd();
            // The voxel bricks first (no depth bias: the shader writes their depth; the lookup's normal and depth bias apply).
            cmd.setDepthBiasEnable(false);
            cmd.setCullMode(NRI_CULL_MODE_NONE);
            shaderio::PushConstantVoxelBricks push{};
            push.matrixReference = bufferReadRef(*uniformBuffer);
            push.countsReference = context.BufferReadRef(voxelCounts);
            push.bricksReference = context.BufferReadRef(voxelBricks);
            push.list = 0;
            push.shadow = 1;
            push.lightDirectionX = lightForward.x;
            push.lightDirectionY = lightForward.y;
            push.lightDirectionZ = lightForward.z;
            push.shadowTexel = voxelTexel;
            push.shadowSlopeBias = slopeBias;
            cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_voxelShadowPipeline);
            cmd.pushData(&push, sizeof(push));
            nriCmdDrawMeshTasksIndirect(cmd.handle(), context.Buffer(voxelCounts), 0, 1, 3 * sizeof(uint32_t));
        };
        const auto readBricks = [&](RGBuilder& builder)
        {
            builder.Read(voxelCounts, RGBufferAccess::IndirectRead);
            builder.Read(voxelCounts); // (and the task / mesh shaders' list length)
            builder.Read(voxelBricks);
        };
        if (layered)
        {
            // The voxels alone into their own map when they changed, then a copy of it under the meshes.
            if (voxels || scrolled)
                m_renderGraph.AddPass(layer.PassName, RGPassFlags::Raster | RGPassFlags::NeverCull,
                    [&](RGBuilder& builder)
                    {
                        builder.DepthTarget(layer.Map, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0 }); // reverse Z
                        builder.SetRenderArea(mapExtent);
                        if (scrolled)
                            builder.Read(layer.Previous);
                        if (voxels)
                            readBricks(builder);
                    },
                    [this, drawBricks, depthClamp, voxels, scrolled, uniformBuffer, packedRects, rectCount, resolution, mapExtent, previous = layer.Previous,
                     offset = layer.Offset, rects = layer.Rects](RGPassContext& context)
                    {
                        nri::CommandBuffer& cmd = context.Cmd();
                        cmd.setDepthTestEnable(true);
                        cmd.setDepthWriteEnable(true);
                        cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                        if (!scrolled)
                        {
                            cmd.setDepthClampEnable(depthClamp);
                            drawBricks(context);
                            cmd.setDepthClampEnable(false);
                            return;
                        }
                        shaderio::PushConstantShadowMapScroll push{};
                        push.matrixReference = bufferReadRef(*uniformBuffer);
                        push.previousTextureIndex = context.Slot(previous);
                        push.resolution = resolution;
                        push.offset = offset;
                        push.rectCount = rectCount;
                        std::copy(packedRects.begin(), packedRects.end(), push.rects);
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_shadowMapScrollPipeline);
                        cmd.setCullMode(NRI_CULL_MODE_NONE);
                        cmd.setDepthBiasEnable(false);
                        cmd.pushData(&push, sizeof(push));
                        nri::drawMeshTasks(cmd, 1, 1, 1);
                        if (!voxels)
                            return;
                        cmd.setDepthClampEnable(depthClamp);
                        for (const TexelRect& rect : rects)
                        {
                            cmd.setScissorRect(rect.X0, rect.Y0, static_cast<uint32_t>(rect.X1 - rect.X0), static_cast<uint32_t>(rect.Y1 - rect.Y0));
                            drawBricks(context);
                        }
                        cmd.setScissorWithCount(mapExtent);
                        cmd.setDepthClampEnable(false);
                    });
            m_renderGraph.AddPass("Sun Shadow Voxel Copy", RGPassFlags::NeverCull,
                [&](RGBuilder& builder)
                {
                    builder.Read(layer.Map, RGTextureAccess::CopySource);
                    builder.Write(map, RGTextureAccess::CopyDestination);
                },
                [map, source = layer.Map, resolution](RGPassContext& context)
                {
                    nriCmdCopyTexture(context.Cmd().handle(), context.Texture(source), context.Texture(map), resolution, resolution);
                });
            if (entryCount == 0)
                return;
        }

        // Never culled: the callers keep the map (cached) and count it as drawn.
        m_renderGraph.AddPass(depthName, RGPassFlags::Raster | RGPassFlags::NeverCull,
            [&](RGBuilder& builder)
            {
                builder.DepthTarget(map, layered ? NRI_LOAD_OP_LOAD : NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0 }); // reverse Z
                builder.SetRenderArea(mapExtent);
                ReadGpuScene(builder, resources);
                ReadIfValid(builder, resources.SkinnedVertices);
                if (entryCount > 0)
                    ReadViewDraws(builder, draws);
                if (voxels && !layered)
                    readBricks(builder);
            },
            [this, draws, uniformBuffer, slopeBias, slopeBiasClamp, entryCount, voxels, layered, drawBricks, depthClamp](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.setDepthTestEnable(true);
                cmd.setDepthWriteEnable(true);
                cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                cmd.setDepthClampEnable(depthClamp);
                if (voxels && !layered)
                    drawBricks(context);
                if (entryCount == 0)
                {
                    cmd.setDepthClampEnable(false);
                    return;
                }
                MeshletDrawCursor cursor = beginMeshletDraws(context, draws);
                cursor.references.matrixReference = bufferReadRef(*uniformBuffer);
                // ClusterStats count the camera's clusters only.
                cursor.taskFlags &= ~shaderio::MESHLET_COUNT_TRIANGLES;

                cmd.setDepthTestEnable(true);
                cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                cmd.setDepthClampEnable(depthClamp);
                // Away from the sun is towards depth 0: a negative slope bias, clamped.
                cmd.setDepthBiasEnable(slopeBias > 0.0f);
                cmd.setDepthBias(0.0f, slopeBiasClamp, -slopeBias);

                // Both faces of everything the RT shadow rays hit (ShadowMask.slang): opaque, masked (alpha tested), unlit.
                drawMeshletBucket(cmd, cursor, RenderBucket::Opaque, m_shadowDepthPipeline, NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::OpaqueDoubleSided, m_shadowDepthPipeline, NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::Mask, *shadowDepthMaskPipeline(), NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::MaskDoubleSided, *shadowDepthMaskPipeline(), NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::Unlit, *shadowDepthMaskPipeline(), NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::UnlitDoubleSided, *shadowDepthMaskPipeline(), NRI_CULL_MODE_NONE, true, false);

                cmd.setDepthBiasEnable(false);
                cmd.setDepthClampEnable(false);
            });
    }

    RGTexture Renderer::addExtraViewShadowPasses(uint32_t index)
    {
        // An asset preview's shadow (UE's preview scene: its directional light shadows the floor): one map, square to the view's first
        // own light, around the sphere the editor gave (the asset and the floor under it) -- the sun cascades' depth pass
        // (addSunDepthPasses) with this view's uniforms, so the asset shadows with the cluster LOD it is drawn with.
        //  - The preview stage stands 10 km below the scene and 500 m from the other previews: the map's depth range is the sphere
        //    and a little beyond, without depth clamp (the sun's maps flatten casters in front onto the near plane: here the scene
        //    above would cover the whole stage), so nothing but the stage reaches the map.
        //  - No voxel world in it (the scene's, far above).
        //  - Drawn every frame the view is (a preview is small; the asset moves when it is animated).
        constexpr const char* kCullNames[MaxExtraViews] = {
            "Viewport 1 Shadow Culling", "Viewport 2 Shadow Culling", "Viewport 3 Shadow Culling", "Viewport 4 Shadow Culling",
            "Thumbnail Shadow Culling",
            "Material Preview 1 Shadow Culling", "Material Preview 2 Shadow Culling", "Material Preview 3 Shadow Culling", "Material Preview 4 Shadow Culling",
            "Animation Preview Shadow Culling",
            "Camera Preview Shadow Culling"
        };
        constexpr const char* kDepthNames[MaxExtraViews] = {
            "Viewport 1 Shadow Map", "Viewport 2 Shadow Map", "Viewport 3 Shadow Map", "Viewport 4 Shadow Map",
            "Thumbnail Shadow Map",
            "Material Preview 1 Shadow Map", "Material Preview 2 Shadow Map", "Material Preview 3 Shadow Map", "Material Preview 4 Shadow Map",
            "Animation Preview Shadow Map",
            "Camera Preview Shadow Map"
        };
        constexpr uint32_t Resolution = 2048;

        ExtraView& view = m_extraViews[index];
        const ExtraViewScene& scene = view.Scene;
        const uint32_t entryCount = static_cast<uint32_t>(m_drawList.size());
        const bool cullingReady = std::all_of(m_instanceCullingPipelines.begin(), m_instanceCullingPipelines.end(), [](const auto& pipeline) { return static_cast<bool>(pipeline); });
        if (!view.Preview || !scene.Shadows || scene.ShadowRadius <= 0.0f || view.LightCount == 0 || entryCount == 0 || !cullingReady ||
            !m_shadowDepthPipeline || !m_shadowDepthMaskPipeline || !m_shadowsEnabled)
            return RGTexture{};

        if (view.ShadowUniformBuffers.empty())
        {
            for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                nri::Buffer uniforms = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::UniformBufferObject), .usage = NRI_BUFFER_USAGE_UNIFORM });
                view.ShadowUniformBuffersMapped.push_back(uniforms.map(0, sizeof(shaderio::UniformBufferObject)));
                view.ShadowUniformBuffers.push_back(std::move(uniforms));
                view.ShadowCullViewBuffers.push_back(m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::CullView), .usage = NRI_BUFFER_USAGE_UNIFORM }));
                nri::Buffer table = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::GpuShadowCascades), .usage = NRI_BUFFER_USAGE_UNIFORM });
                view.ShadowCascadeBuffersMapped.push_back(table.map(0, sizeof(shaderio::GpuShadowCascades)));
                view.ShadowCascadeBuffers.push_back(std::move(table));
            }
        }

        // The light (towards it: the light's direction) and its view: from it into the stage is +z (the cameras' convention), the
        // sphere's centre at depth radius + reach, the map's depth range the sphere's diameter and the reach.
        const glm::vec3 towardsLight = glm::normalize(glm::vec3(view.Lights[0].direction));
        const glm::vec3 lightForward = -towardsLight;
        const glm::vec3 lightUp = std::abs(lightForward.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::mat4 lightRotation = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) * glm::lookAt(glm::vec3(0.0f), lightForward, lightUp);
        const float radius = scene.ShadowRadius;
        const float reach = radius * 0.25f; // casters a little outside the sphere towards the light (a tall asset's top)
        const float depthRange = 2.0f * radius + reach;
        const glm::vec3 center = glm::vec3(lightRotation * glm::vec4(ToRenderSpace(scene.ShadowCenter), 1.0f));
        view.ShadowView = glm::translate(glm::mat4(1.0f), glm::vec3(-center.x, -center.y, -center.z + radius + reach)) * lightRotation;
        view.ShadowProjection = ReverseZOrthographic(radius, depthRange);
        const float texelWorld = 2.0f * radius / static_cast<float>(Resolution);

        // The table the forward pass reads (ShadowMaps.slang sun_shadow_map): one cascade covering every depth of the view.
        shaderio::GpuShadowCascades& cascades = view.ShadowCascades;
        cascades = {};
        cascades.count = 1;
        cascades.filter = m_shadowFilter;
        cascades.resolution = Resolution;
        cascades.normalBias = m_shadowNormalBias;
        cascades.depthBias = m_shadowDepthBias;
        cascades.blendFraction = 0.0f;
        cascades.filterTexels = m_shadowFilterTexels;
        cascades.maxFilterTexels = std::max(m_shadowMaxFilterTexels, m_shadowFilterTexels);
        // The sun's angular radius (0.27 degrees) for a soft filter's penumbra (PCSS), as a scene's sun has by default.
        cascades.lightDirection = glm::vec4(towardsLight, std::tan(glm::radians(0.27f)));
        cascades.viewProj[0] = view.ShadowProjection * view.ShadowView;
        cascades.splitFar = glm::vec4(3.0e38f);
        cascades.texelWorldSize = glm::vec4(texelWorld);
        cascades.depthRangeWorld = glm::vec4(depthRange);

        RGTextureDesc mapDesc;
        mapDesc.Size = RGSize::Absolute;
        mapDesc.Width = Resolution;
        mapDesc.Height = Resolution;
        mapDesc.Format = NRI_FORMAT_NONE; // the device's depth format
        mapDesc.Usage = NRI_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT;
        const RGTexture map = m_renderGraph.CreateTexture(kDepthNames[index], mapDesc);
        addSunDepthPasses(kCullNames[index], kDepthNames[index], kCullNames[index], map, Resolution, cascades.viewProj[0], lightForward,
                          &view.ShadowUniformBuffers[frameIndex], &view.ShadowCullViewBuffers[frameIndex], -4.0f * texelWorld / depthRange,
                          false, false);
        return map;
    }

    void Renderer::updateShadowMapUniforms()
    {
        // Contact shadows (the lighting applies them where a shadow map shadowed).
        uniformData.contactShadowLength = m_contactShadows && m_shadowsEnabled ? WorldUnits::FromMeters(m_contactShadowLengthMeters) : 0.0f;
        uniformData.contactShadowSamples = m_contactShadowSamples;
        uniformData.sunShadowCascadesReference = 0;
        if (!m_frame.shadowMapsAdded)
            return;

        // Each cascade's copy of the frame's uniforms with its view: what the culling, task and mesh stages read. The cluster LOD keeps
        // the camera's (frozen* camera position and projection, lod*), the meshlet frustum test the cascade's.
        for (uint32_t cascade = 0; cascade < m_frame.shadowCascadeCount; ++cascade)
        {
            shaderio::UniformBufferObject uniforms = uniformData;
            const glm::mat4& view = m_shadowCascadeViews[cascade];
            const glm::mat4& projection = m_shadowCascadeProjections[cascade];
            uniforms.view = uniforms.prevView = view;
            uniforms.proj = uniforms.nonJitteredProj = uniforms.prevProj = projection;
            uniforms.invViewProj = glm::inverse(projection * view);
            uniforms.frustum = uniforms.frozenFrustum = shaderio::Frustum{ projection * view };
            uniforms.jitterOffset = glm::vec2(0.0f);
            uniforms.prevJitterOffset = glm::vec2(0.0f);
            uniforms.clusterStatsReference = 0;
            uniforms.sunShadowCascadesReference = 0;
            memcpy(m_shadowCascadeUniformsMapped[frameIndex][cascade], &uniforms, sizeof(shaderio::UniformBufferObject));
        }

        // The maps' slots (graph-owned textures: known after Compile). Culled (nothing read the mask), the cascades are not looked up.
        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        constexpr uint32_t NoTexture = 0xFFFFFFFF;
        for (uint32_t cascade = 0; cascade < m_frame.shadowCascadeCount; ++cascade)
        {
            m_shadowCascades.textureIndex[cascade] = m_renderGraph.GetSlotOr(resources.SunShadowMaps[cascade], NoTexture);
            if (m_shadowCascades.textureIndex[cascade] == NoTexture)
                return;
        }
        memcpy(m_shadowCascadeBuffersMapped[frameIndex], &m_shadowCascades, sizeof(shaderio::GpuShadowCascades));
        uniformData.sunShadowCascadesReference = bufferReadRef(m_shadowCascadeBuffers[frameIndex]);
    }
    namespace
    {
        // The cameras' infinite reverse-Z perspective (depth = near / view depth), square.
        glm::mat4 ReverseZPerspective(float tanHalfFov, float nearPlane)
        {
            const float f = 1.0f / tanHalfFov;
            return glm::mat4(f, 0.0f, 0.0f, 0.0f,
                             0.0f, f, 0.0f, 0.0f,
                             0.0f, 0.0f, 0.0f, 1.0f,
                             0.0f, 0.0f, nearPlane, 0.0f);
        }

        // A cube's faces (+X, -X, +Y, -Y, +Z, -Z, GpuShadowView order) and an up vector for each.
        constexpr glm::vec3 kCubeDirections[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        constexpr glm::vec3 kCubeUps[6] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, 1, 0 }, { 0, 1, 0 } };
        constexpr uint32_t kMinLocalTile = 128;
    }

    void Renderer::addLocalShadowPasses()
    {
        m_localShadowLightCount = 0;
        m_localShadows.viewCount = 0;
        m_localShadowViewsDrawn = 0;
        m_localShadowViewsMoving = 0;
        const bool kept = std::exchange(m_localShadowsKept, false); // (a frame that leaves early sees no changes: all is drawn again after it)
        const bool pathTracing = isPathTracingShown();
        const uint32_t entryCount = static_cast<uint32_t>(m_drawList.size());
        const bool cullingReady = std::all_of(m_instanceCullingPipelines.begin(), m_instanceCullingPipelines.end(), [](const auto& pipeline) { return static_cast<bool>(pipeline); });
        // As the sun: a voxel world drawn by Brick Boxes / Compute Rays is not in the ray tracing structures (VX7), so while one is on screen
        // the local lights take shadow maps, which hold it (a light with a map uses it; RT shadow rays stay for the others).
        const bool voxels = voxelShadowsActive();
        const bool voxelsNeedMaps = m_shadowsEnabled && voxels && !m_voxelsInRayTracing; // (as the sun's, above)
        if (!(getLocalShadowMapsActive() || voxelsNeedMaps) || pathTracing || (entryCount == 0 && !voxels) || !cullingReady ||
            !m_shadowDepthPipeline || !m_shadowDepthMaskPipeline || !m_shadowTileClearPipeline)
            return;

        // The candidates: local lights whose reach the camera sees, by how much light they could bring to it.
        struct Candidate
        {
            uint32_t LightIndex;
            float Priority;
            uint32_t Tile;
        };
        std::vector<Candidate> candidates;
        const glm::mat4 invView = glm::inverse(uniformData.view);
        const glm::vec3 cameraPosition(invView[3]);
        const float projScale = uniformData.nonJitteredProj[1][1] * 0.5f * static_cast<float>(m_frame.renderExtent.height);
        const float minDistance = WorldUnits::FromMeters(1.0f);
        const uint32_t maxTile = std::max(std::bit_floor(m_localShadowMaxResolution), kMinLocalTile);
        for (uint32_t index = 0; index < static_cast<uint32_t>(m_lightBufferObjects.size()); ++index)
        {
            const shaderio::LightData& light = m_lightBufferObjects[index];
            const uint32_t type = static_cast<uint32_t>(light.position.w);
            if (type == static_cast<uint32_t>(shaderio::LightType::Directional) || light.color.w <= 0.0f ||
                (type == static_cast<uint32_t>(shaderio::LightType::Point) && light.spotParams.x != 0.f) ||
                (type == static_cast<uint32_t>(shaderio::LightType::Spot) && light.spotParams.x < 0.f) ||
                ((type == static_cast<uint32_t>(shaderio::LightType::Rect) ||
                  type == static_cast<uint32_t>(shaderio::LightType::Disc)) && light.spotParams.w < 0.f))
                continue;
            const glm::vec3 position(light.position);
            const float range = light.direction.w; // 0: infinite
            if (range > 0.0f)
            {
                bool visible = true;
                for (uint32_t plane = 0; plane < 4 && visible; ++plane)
                    visible = glm::dot(glm::vec3(uniformData.frustum.planes[plane]), position) + uniformData.frustum.planes[plane].w >= -range;
                if (!visible)
                    continue;
            }
            const bool area = type == static_cast<uint32_t>(shaderio::LightType::Rect) || type == static_cast<uint32_t>(shaderio::LightType::Disc);
            float power = glm::dot(glm::vec3(light.color), glm::vec3(0.2126f, 0.7152f, 0.0722f)) * light.color.w;
            if (area)
                power *= 4.0f * glm::length(glm::vec3(light.spotParams)) * light.spotParams.w; // radiance x area
            const float distance = glm::length(position - cameraPosition);
            const float priority = power / std::max(distance * distance, minDistance * minDistance);
            // Texels for its reach on screen (the camera inside it, or an infinite range: the largest).
            uint32_t tile = maxTile;
            if (range > 0.0f && distance > range)
            {
                const float screenRadius = range / distance * projScale;
                tile = std::clamp(std::bit_ceil(static_cast<uint32_t>(std::max(screenRadius, 1.0f))), kMinLocalTile, maxTile);
            }
            candidates.push_back({ index, priority, tile });
        }
        if (candidates.empty())
            return;
        std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.Priority > b.Priority; });
        if (candidates.size() > m_localShadowMaxLights)
            candidates.resize(m_localShadowMaxLights);

        // Which views each light needs: a spot light its cone; the others a cube, a rect / disc light without the faces wholly behind it.
        auto faceUsed = [&](const shaderio::LightData& light, uint32_t face)
        {
            const uint32_t type = static_cast<uint32_t>(light.position.w);
            if (type != static_cast<uint32_t>(shaderio::LightType::Rect) && type != static_cast<uint32_t>(shaderio::LightType::Disc))
                return true;
            const glm::vec3 front(light.direction);
            const glm::vec3 direction = kCubeDirections[face];
            const glm::vec3 up = kCubeUps[face];
            const glm::vec3 right = glm::cross(direction, up);
            // The face's widest direction towards the front (its corner rays: direction +- right +- up).
            return glm::dot(direction, front) + std::abs(glm::dot(right, front)) + std::abs(glm::dot(up, front)) > 0.0f;
        };
        auto viewCount = [&](const Candidate& candidate)
        {
            const shaderio::LightData& light = m_lightBufferObjects[candidate.LightIndex];
            if (static_cast<uint32_t>(light.position.w) == static_cast<uint32_t>(shaderio::LightType::Spot))
                return 1u;
            uint32_t faces = 0;
            for (uint32_t face = 0; face < 6; ++face)
                faces += faceUsed(light, face) ? 1u : 0u;
            return faces;
        };

        // Fit the atlas (cells of the smallest tile): halve the largest tiles until everything fits; at the smallest, drop the least
        // important lights.
        const uint32_t atlasSize = std::bit_floor(m_localShadowAtlasSize);
        const uint32_t cellsPerSide = atlasSize / kMinLocalTile;
        auto cellsNeeded = [&]()
        {
            uint64_t cells = 0;
            for (const Candidate& candidate : candidates)
            {
                const uint64_t side = candidate.Tile / kMinLocalTile;
                cells += side * side * viewCount(candidate);
            }
            return cells;
        };
        while (!candidates.empty() && cellsNeeded() > static_cast<uint64_t>(cellsPerSide) * cellsPerSide)
        {
            auto largest = std::max_element(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.Tile < b.Tile; });
            if (largest->Tile > kMinLocalTile)
                largest->Tile /= 2;
            else
                candidates.pop_back();
        }
        if (candidates.empty())
            return;

        // Per frame slot: the GpuLocalShadows buffer, the per-light view table, the culling views (each view's uniforms on demand).
        if (!m_localShadowBuffers[frameIndex])
        {
            m_localShadowBuffers[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::GpuLocalShadows), .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_localShadowBuffersMapped[frameIndex] = m_localShadowBuffers[frameIndex].map(0, sizeof(shaderio::GpuLocalShadows));
            for (uint32_t light = 0; light < 3 * MaxLocalShadowLights; ++light)
                m_localShadowCullViews[frameIndex][light] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::CullView), .usage = NRI_BUFFER_USAGE_UNIFORM });
        }
        const uint32_t lightCount = static_cast<uint32_t>(m_lightBufferObjects.size());
        if (m_localShadowLightViewCapacity[frameIndex] < lightCount)
        {
            if (m_localShadowLightViewBuffers[frameIndex])
            {
                std::scoped_lock lock(m_deferredReleasesMutex);
                m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(m_localShadowLightViewBuffers[frameIndex]) });
            }
            const uint32_t capacity = std::max(lightCount * 2, 16u);
            m_localShadowLightViewBuffers[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(uint32_t) * capacity, .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_localShadowLightViewBuffersMapped[frameIndex] = m_localShadowLightViewBuffers[frameIndex].map(0, sizeof(uint32_t) * capacity);
            m_localShadowLightViewCapacity[frameIndex] = capacity;
        }

        // The atlas keeps what was drawn (as the sun's cascades do): which records still hold what the scene looks like. The voxel world's
        // bricks are culled for the light's whole reach and checked per frame (addLocalShadowVoxelCheck): with them all is drawn.
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        RGTextureDesc atlasDesc;
        atlasDesc.Size = RGSize::Absolute;
        atlasDesc.Width = atlasSize;
        atlasDesc.Height = atlasSize;
        atlasDesc.Format = NRI_FORMAT_NONE; // the device's depth format
        atlasDesc.Usage = NRI_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT;
        const RGTextureHistory atlasHistory = m_renderGraph.GetHistoryTexture("Local Shadow Atlas", atlasDesc, 1);
        resources.LocalShadowAtlas = atlasHistory.Textures[0];
        const uint64_t frame = ++m_localShadowFrame;
        const uint64_t settings = (static_cast<uint64_t>(atlasSize) << 32) | std::bit_cast<uint32_t>(m_shadowSlopeBias);
        const bool settingsChanged = std::exchange(m_localShadowSettings, settings) != settings;
        const GeometryStreamer::Stats& streaming = m_geometryStreamer.GetStats();
        const uint64_t pageEvents = streaming.PageLoads + streaming.PageEvictions;
        const bool geometryChanged = std::exchange(m_localShadowPageEvents, pageEvents) != pageEvents;
        const bool drawAll = !kept || !m_shadowCascadeCaching || voxels || atlasHistory.WasReset || settingsChanged || m_frameOriginMoved || m_frameBoundsLost;
        if (drawAll || m_localShadowTiles.GetSide() != cellsPerSide)
        {
            m_localShadowRecords.clear();
            m_localShadowTiles.Reset(cellsPerSide);
        }
        // What stands still, kept apart (as DOOM 2016's cached shadow maps): a second atlas with the same tiles. A person walking through a
        // lamp's light then costs a copy of the tile and that person, not the room again. Made when it is first needed.
        const RGTextureHistory stillHistory = m_localShadowStillLayer && !voxels ? m_renderGraph.GetHistoryTexture("Local Shadow Still Atlas", atlasDesc, 1)
                                                                                 : RGTextureHistory{};
        const bool stillLayer = m_localShadowStillLayer && !voxels && m_shadowMapScrollPipeline;
        if (!stillLayer || stillHistory.WasReset)
            for (LocalShadowRecord& record : m_localShadowRecords)
                record.StillValid = 0;
        const auto giveTiles = [&](const LocalShadowRecord& record)
        {
            for (uint32_t face = 0; face < record.ViewCount; ++face)
                if (record.TileMask & (1u << face))
                    m_localShadowTiles.Give(record.Cells[face], record.Tile / kMinLocalTile);
        };
        // (a light that moves leaves a record a frame: gone once nobody asked for it a second time)
        std::erase_if(m_localShadowRecords, [&](const LocalShadowRecord& record)
        {
            const bool gone = record.LastUsed + 1 < frame && record.Uses <= 1;
            if (gone)
                giveTiles(record);
            return gone;
        });
        for (LocalShadowRecord& record : m_localShadowRecords)
        {
            if (geometryChanged)
                record.DirtyViews = record.StillDirty = record.TileMask;
            if (record.StillDirty == record.TileMask)
                continue;
            const glm::vec3 center(record.Position);
            const float range = record.Direction.w;
            std::array<shaderio::Frustum, 6> frusta;
            for (uint32_t face = 0; face < record.ViewCount; ++face)
                frusta[face] = shaderio::Frustum{ record.ViewProjections[face] };
            for (size_t index = 0; index < m_frameChangedBounds.size(); ++index)
            {
                const glm::vec4& sphere = m_frameChangedBounds[index];
                const bool still = index < m_frameChangedBoundsStill;
                const uint32_t known = record.StillDirty; // (all of it is drawn again)
                const glm::vec3 changed(sphere);
                if (range > 0.0f && glm::distance(changed, center) > range + sphere.w)
                    continue;
                for (uint32_t face = 0; face < record.ViewCount; ++face)
                {
                    if (!(record.TileMask & ~known & (1u << face)))
                        continue;
                    bool seen = true;
                    for (uint32_t plane = 0; plane < 4 && seen; ++plane)
                        seen = glm::dot(glm::vec3(frusta[face].planes[plane]), changed) + frusta[face].planes[plane].w >= -sphere.w;
                    if (seen)
                    {
                        const glm::vec4 rect = CoveredRect(record.ViewProjections[face], changed, sphere.w);
                        glm::vec4& moved = record.MovedRects[face];
                        moved = (record.DirtyViews & (1u << face)) ? glm::vec4(glm::min(glm::vec2(moved), glm::vec2(rect)),
                                                                               glm::max(glm::vec2(moved.z, moved.w), glm::vec2(rect.z, rect.w))) : rect;
                        record.DirtyViews |= 1u << face;
                        record.StillDirty |= still ? 1u << face : 0u;
                    }
                }
            }
        }

        // The views: matrices, and per light the record whose tiles it uses.
        std::array<size_t, MaxLocalShadowLights> recordOf{};
        std::vector<uint32_t> placing; // light slots that need tiles
        const auto addRecord = [&](uint32_t slot, const Candidate& candidate, uint32_t tileMask, uint32_t views)
        {
            const shaderio::LightData& light = m_lightBufferObjects[candidate.LightIndex];
            LocalShadowRecord record;
            record.Position = light.position;
            record.Direction = light.direction;
            record.Spot = light.spotParams;
            record.Tile = candidate.Tile;
            record.ViewCount = views;
            record.TileMask = record.DirtyViews = record.StillDirty = tileMask;
            record.LastUsed = frame;
            record.Uses = 1;
            recordOf[slot] = m_localShadowRecords.size();
            m_localShadowRecords.push_back(record);
            placing.push_back(slot);
        };
        shaderio::GpuLocalShadows& shadows = m_localShadows;
        shadows = {};
        shadows.atlasSize = atlasSize;
        shadows.filter = m_shadowFilter;
        shadows.normalBias = m_shadowNormalBias;
        shadows.depthBias = m_shadowDepthBias;
        shadows.filterTexels = m_shadowFilterTexels;
        shadows.maxFilterTexels = std::max(m_shadowMaxFilterTexels, m_shadowFilterTexels);
        const float nearPlane = WorldUnits::FromMeters(0.02f);
        uint32_t viewIndex = 0;
        for (const Candidate& candidate : candidates)
        {
            const shaderio::LightData& light = m_lightBufferObjects[candidate.LightIndex];
            const glm::vec3 position(light.position);
            const bool spot = static_cast<uint32_t>(light.position.w) == static_cast<uint32_t>(shaderio::LightType::Spot);
            const uint32_t tile = candidate.Tile;
            // A border of texels around the face (the filter's reach) by a wider field of view.
            const uint32_t border = std::clamp(static_cast<uint32_t>(std::ceil(shadows.maxFilterTexels)) + 2u, 2u, tile / 8u);
            const float widen = static_cast<float>(tile) / static_cast<float>(tile - 2u * border);

            LocalShadowLight& entry = m_localShadowLights[m_localShadowLightCount++];
            entry.LightIndex = candidate.LightIndex;
            entry.FirstView = viewIndex;
            entry.ViewCount = spot ? 1u : 6u;
            uint32_t tileMask = 0;
            for (uint32_t face = 0; face < entry.ViewCount; ++face)
            {
                glm::vec3 direction;
                glm::vec3 up;
                float tanHalf;
                if (spot)
                {
                    // The cone's outer angle (SubmitLight: spotParams.y = -cos(outer) x spotParams.x).
                    const float cosOuter = light.spotParams.x > 0.0f ? std::clamp(-light.spotParams.y / light.spotParams.x, -1.0f, 1.0f) : 0.0f;
                    tanHalf = std::tan(std::min(std::acos(cosOuter), glm::radians(80.0f)));
                    direction = glm::normalize(glm::vec3(light.direction));
                    up = std::abs(direction.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
                }
                else
                {
                    tanHalf = 1.0f;
                    direction = kCubeDirections[face];
                    up = kCubeUps[face];
                }
                tanHalf *= widen;

                const glm::mat4 view = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) * glm::lookAt(position, position + direction, up);
                const glm::mat4 projection = ReverseZPerspective(tanHalf, nearPlane);
                m_localShadowViews[viewIndex] = view;
                m_localShadowProjections[viewIndex] = projection;
                shaderio::GpuShadowView& gpuView = shadows.views[viewIndex];
                gpuView.viewProj = projection * view;
                gpuView.nearPlane = nearPlane;
                gpuView.texelPerDepth = 2.0f * tanHalf / static_cast<float>(tile);
                gpuView.tileTexels = tile;
                gpuView.borderTexels = border;
                gpuView.atlasRect = glm::vec4(0.0f); // no tile: lit
                if (spot || faceUsed(light, face))
                    tileMask |= 1u << face;
                ++viewIndex;
            }
            const uint32_t slot = m_localShadowLightCount - 1;
            const auto found = std::ranges::find_if(m_localShadowRecords, [&](const LocalShadowRecord& record)
            {
                return record.LastUsed != frame && record.Tile == tile && record.Position == light.position && record.Direction == light.direction &&
                       record.Spot == light.spotParams && record.ViewProjections[0] == shadows.views[entry.FirstView].viewProj;
            });
            if (found == m_localShadowRecords.end())
            {
                addRecord(slot, candidate, tileMask, entry.ViewCount);
                for (uint32_t face = 0; face < entry.ViewCount; ++face)
                    m_localShadowRecords.back().ViewProjections[face] = shadows.views[entry.FirstView + face].viewProj;
                continue;
            }
            found->LastUsed = frame;
            ++found->Uses;
            recordOf[slot] = static_cast<size_t>(found - m_localShadowRecords.begin());
        }
        shadows.viewCount = viewIndex;
        // Places for the new ones, the largest first. No room: the light out of sight for the longest gives its tiles back; still none (free
        // places too small): everything is placed anew, which always fits (the candidates were cut down to the atlas above).
        std::ranges::stable_sort(placing, std::greater{}, [&](uint32_t slot) { return m_localShadowRecords[recordOf[slot]].Tile; });
        bool placed = true;
        for (size_t next = 0; next < placing.size() && placed; ++next)
        {
            const size_t index = recordOf[placing[next]];
            for (uint32_t face = 0; face < 6 && placed; ++face)
            {
                if (!(m_localShadowRecords[index].TileMask & (1u << face)))
                    continue;
                std::optional<glm::uvec2> cell;
                while (!(cell = m_localShadowTiles.Take(m_localShadowRecords[index].Tile / kMinLocalTile)))
                {
                    LocalShadowRecord* oldest = nullptr;
                    for (LocalShadowRecord& record : m_localShadowRecords)
                        if (record.LastUsed != frame && record.TileMask != 0 && (!oldest || record.LastUsed < oldest->LastUsed))
                            oldest = &record;
                    if (!oldest)
                        break;
                    giveTiles(*oldest);
                    oldest->TileMask = oldest->DirtyViews = oldest->StillDirty = oldest->StillValid = 0;
                }
                placed = cell.has_value();
                if (placed)
                    m_localShadowRecords[index].Cells[face] = *cell;
            }
        }
        if (!placed)
        {
            m_localShadowTiles.Reset(cellsPerSide);
            std::vector<LocalShadowRecord*> used;
            for (uint32_t slot = 0; slot < m_localShadowLightCount; ++slot)
                used.push_back(&m_localShadowRecords[recordOf[slot]]);
            std::ranges::stable_sort(used, std::greater{}, &LocalShadowRecord::Tile);
            for (LocalShadowRecord* record : used)
            {
                for (uint32_t face = 0; face < record->ViewCount; ++face)
                    if (record->TileMask & (1u << face))
                        record->Cells[face] = m_localShadowTiles.Take(record->Tile / kMinLocalTile).value_or(glm::uvec2(0u));
                record->DirtyViews = record->StillDirty = record->TileMask;
            }
        }
        // A light drawn from far away holds its casters' coarse clusters (the LOD follows the camera): drawn again, one light a frame,
        // when the camera has moved on by a good part of its distance to what the light reaches.
        LocalShadowRecord* refresh = nullptr;
        float refreshBy = 1.0f;
        for (uint32_t slot = 0; slot < m_localShadowLightCount; ++slot)
        {
            LocalShadowRecord& record = m_localShadowRecords[recordOf[slot]];
            if (record.StillDirty == record.TileMask)
                continue;
            const float away = record.Direction.w > 0.0f ? std::max(glm::distance(glm::vec3(record.Position), cameraPosition) - record.Direction.w, 0.0f) : 0.0f;
            const float moved = glm::distance(record.CameraPosition, cameraPosition) / (WorldUnits::FromMeters(1.0f) + 0.25f * away);
            if (moved > refreshBy)
            {
                refresh = &record;
                refreshBy = moved;
            }
        }
        if (refresh)
            refresh->DirtyViews = refresh->StillDirty = refresh->TileMask;
        for (uint32_t slot = 0; slot < m_localShadowLightCount; ++slot)
        {
            LocalShadowRecord& record = m_localShadowRecords[recordOf[slot]];
            LocalShadowLight& entry = m_localShadowLights[slot];
            if (record.StillDirty == record.TileMask)
                record.CameraPosition = cameraPosition;
            entry.DrawnViews = std::exchange(record.DirtyViews, 0u);
            // Changed only in what moves: from the still layer, drawn the first time (a view whose still part changed is drawn whole, once,
            // and gets its layer when only things on the move touch it).
            const uint32_t stillDirty = std::exchange(record.StillDirty, 0u);
            record.StillValid &= ~stillDirty;
            const uint32_t onlyMoving = entry.DrawnViews & ~stillDirty;
            entry.MovingViews = stillLayer ? onlyMoving : 0u;
            entry.MovedRects = record.MovedRects;
            entry.StillViews = entry.MovingViews & ~record.StillValid;
            record.StillValid |= entry.StillViews;
            m_localShadowStillLayer |= onlyMoving != 0 && !drawAll && !voxels;
            m_localShadowViewsMoving += static_cast<uint32_t>(std::popcount(entry.MovingViews));
            m_localShadowViewsDrawn += static_cast<uint32_t>(std::popcount(entry.DrawnViews));
            const float cell = static_cast<float>(kMinLocalTile) / static_cast<float>(atlasSize), width = static_cast<float>(record.Tile) / static_cast<float>(atlasSize);
            for (uint32_t face = 0; face < record.ViewCount; ++face)
                if (record.TileMask & (1u << face))
                    shadows.views[entry.FirstView + face].atlasRect = glm::vec4(record.Cells[face].x * cell, record.Cells[face].y * cell, width, width);
        }
        std::erase_if(m_localShadowRecords, [](const LocalShadowRecord& record) { return record.TileMask == 0 && record.Uses > 0; });
        m_localShadowsKept = true;

        m_frame.localShadowsAdded = true;
        const uint32_t blockCount = (entryCount + shaderio::CULL_BLOCK_SIZE - 1) / shaderio::CULL_BLOCK_SIZE;

        // Culling per light: a spot light's cone; a cube within its range (its side planes in x / z; an infinite range: everything).
        // Up to three lists a light: everything (its views drawn whole), what stands still, what moves.
        enum : uint32_t { LayerAll, LayerStill, LayerMoving, LayerCount };
        std::array<std::array<ViewDrawResources, LayerCount>, MaxLocalShadowLights> draws{};
        std::vector<CullingJob> culling;
        for (uint32_t lightSlot = 0; lightSlot < m_localShadowLightCount; ++lightSlot)
        {
            const LocalShadowLight& entry = m_localShadowLights[lightSlot];
            const shaderio::LightData& light = m_lightBufferObjects[entry.LightIndex];
            const glm::vec3 position(light.position);
            const float range = light.direction.w;
            shaderio::CullView cull{};
            if (entry.ViewCount == 1)
            {
                cull.frustum = shaderio::Frustum{ shadows.views[entry.FirstView].viewProj };
                cull.flags = (m_instanceCullingEnabled ? shaderio::CULL_INSTANCES : 0u) | shaderio::CULL_NO_DISTANT;
            }
            else
            {
                cull.frustum.planes[0] = glm::vec4(1.0f, 0.0f, 0.0f, range - position.x);
                cull.frustum.planes[1] = glm::vec4(-1.0f, 0.0f, 0.0f, range + position.x);
                cull.frustum.planes[2] = glm::vec4(0.0f, 0.0f, 1.0f, range - position.z);
                cull.frustum.planes[3] = glm::vec4(0.0f, 0.0f, -1.0f, range + position.z);
                cull.flags = (m_instanceCullingEnabled && range > 0.0f ? shaderio::CULL_INSTANCES : 0u) | shaderio::CULL_NO_DISTANT;
            }
            cull.viewProj = shadows.views[entry.FirstView].viewProj;
            cull.previousViewProj = cull.viewProj;
            std::copy(m_drawBucketStarts.begin(), m_drawBucketStarts.end(), cull.bucketStart);
            cull.entryCount = entryCount;
            cull.blockCount = blockCount;
            for (uint32_t layer = 0; layer < LayerCount; ++layer)
            {
                shaderio::CullView layerCull = cull;
                layerCull.flags |= layer == LayerStill ? shaderio::CULL_STILL_ONLY : layer == LayerMoving ? shaderio::CULL_MOVING_ONLY : 0u;
                nri::Buffer& cullViewBuffer = m_localShadowCullViews[frameIndex][layer * MaxLocalShadowLights + lightSlot];
                memcpy(cullViewBuffer.map(0, sizeof(layerCull)), &layerCull, sizeof(layerCull));
                cullViewBuffer.unmap();
            }

            // The culling reads the first view's uniforms (the scene tables, the same in every view's copy).
            if (!m_localShadowViewUniforms[frameIndex][entry.FirstView])
            {
                m_localShadowViewUniforms[frameIndex][entry.FirstView] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::UniformBufferObject), .usage = NRI_BUFFER_USAGE_UNIFORM });
                m_localShadowViewUniformsMapped[frameIndex][entry.FirstView] = m_localShadowViewUniforms[frameIndex][entry.FirstView].map(0, sizeof(shaderio::UniformBufferObject));
            }
            if (entryCount == 0 || entry.DrawnViews == 0)
                continue; // (voxels only; nothing to draw again)
            const std::array<uint32_t, LayerCount> layerViews{ entry.DrawnViews & ~entry.MovingViews, entry.StillViews, entry.MovingViews };
            for (uint32_t layer = 0; layer < LayerCount; ++layer)
            {
                if (layerViews[layer] == 0)
                    continue;
                ViewDrawResources& lightDraws = draws[lightSlot][layer];
                lightDraws.VisibleInstances = m_renderGraph.CreateBuffer("Local Shadow Visible Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                lightDraws.Commands = m_renderGraph.CreateBuffer("Local Shadow Draw Commands", { sizeof(shaderio::MeshTasksIndirectCommand) * entryCount, NRI_BUFFER_USAGE_INDIRECT });
                lightDraws.Counts = m_renderGraph.CreateBuffer("Local Shadow Draw Counts", { sizeof(shaderio::CullCounts), NRI_BUFFER_USAGE_INDIRECT });
                lightDraws.LateInstances = m_renderGraph.CreateBuffer("Local Shadow Late Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                const RGBuffer flags = m_renderGraph.CreateBuffer("Local Shadow Cull Flags", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                const RGBuffer blocks = m_renderGraph.CreateBuffer("Local Shadow Cull Blocks", { sizeof(shaderio::CullBlock) * blockCount, NRI_BUFFER_USAGE_STORAGE });
                culling.push_back({ lightDraws, flags, blocks, &m_localShadowViewUniforms[frameIndex][entry.FirstView], &m_localShadowCullViews[frameIndex][layer * MaxLocalShadowLights + lightSlot] });
            }
        }
        addCullingDispatchPass("Local Shadow Culling", std::move(culling), entryCount, RGTexture{});
        for (uint32_t view = 0; view < shadows.viewCount; ++view)
        {
            if (!m_localShadowViewUniforms[frameIndex][view])
            {
                m_localShadowViewUniforms[frameIndex][view] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::UniformBufferObject), .usage = NRI_BUFFER_USAGE_UNIFORM });
                m_localShadowViewUniformsMapped[frameIndex][view] = m_localShadowViewUniforms[frameIndex][view].map(0, sizeof(shaderio::UniformBufferObject));
            }
        }

        // The voxel world's surface bricks per light (VX3; addVoxelPointCulling: from the light's position, its culling planes, the bricks
        // around it in a near list), all lights in one pass; the self-check's results zeroed with their counts.
        RGBuffer voxelCheck;
        VoxelPointListArray voxelLists{};
        if (voxels)
        {
            voxelCheck = m_renderGraph.CreateBuffer("Local Shadow Voxel Check", { sizeof(uint32_t) * 4u * MaxLocalShadowLights, NRI_BUFFER_USAGE_STORAGE });
            std::array<VoxelPointView, MaxLocalShadowLights> points{};
            for (uint32_t lightSlot = 0; lightSlot < m_localShadowLightCount; ++lightSlot)
            {
                const LocalShadowLight& entry = m_localShadowLights[lightSlot];
                points[lightSlot] = { &m_localShadowViewUniforms[frameIndex][entry.FirstView], &m_localShadowCullViews[frameIndex][lightSlot],
                                      glm::vec3(m_lightBufferObjects[entry.LightIndex].position) };
            }
            static constexpr VoxelPointPassNames kLocalVoxelNames{ "Local Shadow Voxel Clear", "Local Shadow Voxel Culling", "Local Shadow Voxel Counts",
                                                                   "Local Shadow Voxel Bricks", "Local Shadow Voxel Near Bricks", "Local Shadow Voxel Unused" };
            voxelLists = addVoxelPointCulling(kLocalVoxelNames, std::span<const VoxelPointView>(points.data(), m_localShadowLightCount), voxelCheck,
                                              sizeof(uint32_t) * 4u * MaxLocalShadowLights);
        }

        // One depth pass into the atlas: per light its draws, per view its tile (viewport and scissor) and its uniforms.
        const uint32_t shadowedLights = m_localShadowLightCount;
        const float slopeBias = m_shadowSlopeBias;
        if (m_localShadowViewsDrawn == 0)
            return; // the atlas still holds everything
        // The graph's flipped viewport (RGViewport::FlippedY) on a view's tile.
        const auto setTile = [this, atlasSize](nri::CommandBuffer& cmd, uint32_t view)
        {
            const glm::vec4 rect = m_localShadows.views[view].atlasRect * static_cast<float>(atlasSize);
            cmd.setViewportWithCount({ rect.x, rect.y + rect.w, rect.z, -rect.w }, 0.0f, 1.0f);
            cmd.setScissorRect(static_cast<int32_t>(rect.x), static_cast<int32_t>(rect.y), static_cast<uint32_t>(rect.z), static_cast<uint32_t>(rect.w));
        };
        // Of a view where only things on the move changed: the texels they left and the ones they cover now.
        const auto scissorMoved = [this, atlasSize](nri::CommandBuffer& cmd, const LocalShadowLight& entry, uint32_t face)
        {
            const glm::vec4 tile = m_localShadows.views[entry.FirstView + face].atlasRect * static_cast<float>(atlasSize);
            const glm::vec4& moved = entry.MovedRects[face];
            const glm::ivec2 lo = glm::ivec2(glm::vec2(tile) + glm::max(glm::floor(glm::vec2(moved) * tile.z) - 1.0f, glm::vec2(0.0f)));
            const glm::ivec2 hi = glm::ivec2(glm::vec2(tile) + glm::min(glm::ceil(glm::vec2(moved.z, moved.w) * tile.z) + 1.0f, glm::vec2(tile.z)));
            cmd.setScissorRect(lo.x, lo.y, static_cast<uint32_t>(std::max(hi.x - lo.x, 1)), static_cast<uint32_t>(std::max(hi.y - lo.y, 1)));
        };
        // A light's culled meshes into the tiles of `views` (a bit each).
        const auto drawMeshes = [this, setTile, scissorMoved](RGPassContext& context, const LocalShadowLight& entry, const ViewDrawResources& list, uint32_t views,
                                                              bool moving = false)
        {
            if (views == 0)
                return;
            nri::CommandBuffer& cmd = context.Cmd();
            MeshletDrawCursor cursor = beginMeshletDraws(context, list);
            cursor.taskFlags &= ~shaderio::MESHLET_COUNT_TRIANGLES;
            // Each face culls its own clusters (the task stage's frustum test against its uniforms).
            cursor.taskFlags |= shaderio::MESHLET_CULL_FRUSTUM;
            for (uint32_t face = 0; face < entry.ViewCount; ++face)
            {
                if (!(views & (1u << face)))
                    continue;
                setTile(cmd, entry.FirstView + face);
                if (moving)
                    scissorMoved(cmd, entry, face);
                cursor.references.matrixReference = bufferReadRef(m_localShadowViewUniforms[frameIndex][entry.FirstView + face]);
                drawMeshletBucket(cmd, cursor, RenderBucket::Opaque, m_shadowDepthPipeline, NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::OpaqueDoubleSided, m_shadowDepthPipeline, NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::Mask, *shadowDepthMaskPipeline(), NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::MaskDoubleSided, *shadowDepthMaskPipeline(), NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::Unlit, *shadowDepthMaskPipeline(), NRI_CULL_MODE_NONE, true, false);
                drawMeshletBucket(cmd, cursor, RenderBucket::UnlitDoubleSided, *shadowDepthMaskPipeline(), NRI_CULL_MODE_NONE, true, false);
            }
        };
        const auto endTiles = [atlasSize](nri::CommandBuffer& cmd)
        {
            cmd.setDepthBiasEnable(false);
            cmd.setDepthClampEnable(false);
            cmd.setViewportWithCount({ 0.0f, static_cast<float>(atlasSize), static_cast<float>(atlasSize), -static_cast<float>(atlasSize) }, 0.0f, 1.0f);
            cmd.setScissorWithCount({ atlasSize, atlasSize });
        };
        const RGTexture stillAtlas = stillLayer ? stillHistory.Textures[0] : RGTexture{};
        uint32_t stillViews = 0;
        for (uint32_t lightSlot = 0; lightSlot < shadowedLights; ++lightSlot)
            stillViews += static_cast<uint32_t>(std::popcount(m_localShadowLights[lightSlot].StillViews));
        if (stillViews > 0)
            m_renderGraph.AddPass("Local Light Shadows Still", RGPassFlags::Raster | RGPassFlags::NeverCull,
                [&](RGBuilder& builder)
                {
                    builder.DepthTarget(stillAtlas, stillHistory.WasReset ? NRI_LOAD_OP_CLEAR : NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE, { 0.0f, 0 });
                    builder.SetRenderArea({ atlasSize, atlasSize });
                    ReadGpuScene(builder, resources);
                    for (uint32_t lightSlot = 0; lightSlot < shadowedLights; ++lightSlot)
                        if (draws[lightSlot][LayerStill].Commands.IsValid())
                            ReadViewDraws(builder, draws[lightSlot][LayerStill]);
                },
                [this, draws, shadowedLights, slopeBias, setTile, drawMeshes, endTiles](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.setDepthTestEnable(true);
                    cmd.setDepthWriteEnable(true);
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_shadowTileClearPipeline);
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthBiasEnable(false);
                    cmd.setDepthClampEnable(false);
                    cmd.setDepthCompareOp(NRI_COMPARE_ALWAYS);
                    for (uint32_t lightSlot = 0; lightSlot < shadowedLights; ++lightSlot)
                        for (uint32_t face = 0; face < m_localShadowLights[lightSlot].ViewCount; ++face)
                            if (m_localShadowLights[lightSlot].StillViews & (1u << face))
                            {
                                setTile(cmd, m_localShadowLights[lightSlot].FirstView + face);
                                nri::drawMeshTasks(cmd, 1, 1, 1);
                            }
                    cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                    cmd.setDepthClampEnable(true);
                    cmd.setDepthBiasEnable(slopeBias > 0.0f);
                    cmd.setDepthBias(0.0f, 0.0f, -slopeBias);
                    for (uint32_t lightSlot = 0; lightSlot < shadowedLights; ++lightSlot)
                        drawMeshes(context, m_localShadowLights[lightSlot], draws[lightSlot][LayerStill], m_localShadowLights[lightSlot].StillViews);
                    endTiles(cmd);
                });
        // (never culled: the records say that these tiles are drawn)
        m_renderGraph.AddPass("Local Light Shadows", RGPassFlags::Raster | RGPassFlags::NeverCull,
            [&](RGBuilder& builder)
            {
                builder.DepthTarget(resources.LocalShadowAtlas, drawAll ? NRI_LOAD_OP_CLEAR : NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE, { 0.0f, 0 }); // reverse Z
                builder.SetRenderArea({ atlasSize, atlasSize });
                ReadGpuScene(builder, resources);
                ReadIfValid(builder, resources.SkinnedVertices);
                if (m_localShadowViewsMoving > 0)
                    builder.Read(stillAtlas);
                for (uint32_t lightSlot = 0; lightSlot < shadowedLights; ++lightSlot)
                {
                    for (const uint32_t layer : { LayerAll, LayerMoving })
                        if (draws[lightSlot][layer].Commands.IsValid())
                            ReadViewDraws(builder, draws[lightSlot][layer]);
                    if (voxels)
                        readVoxelPointLists(builder, voxelLists[lightSlot]);
                }
            },
            [this, draws, shadowedLights, atlasSize, slopeBias, entryCount, voxels, voxelLists, drawAll, stillAtlas, setTile, scissorMoved, drawMeshes, endTiles](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.setDepthTestEnable(true);
                // Depth writes on: the command buffer's baseline runs once per render graph chunk, so a pass recorded before this one in
                // the same chunk may have turned them off -- the mesh draws below set them (drawMeshletBucket), the voxel bricks drawn first
                // did not, and wrote nothing on those frames (the user's flicker: the self-check saw the light's tile empty, then full,
                // with the same culled bricks; chunk boundaries move with the passes' recording times, so it changed with the view).
                cmd.setDepthWriteEnable(true);
                if (!drawAll)
                {
                    // Only the tiles drawn again are emptied.
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_shadowTileClearPipeline);
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthBiasEnable(false);
                    cmd.setDepthClampEnable(false);
                    cmd.setDepthCompareOp(NRI_COMPARE_ALWAYS);
                    for (uint32_t lightSlot = 0; lightSlot < shadowedLights; ++lightSlot)
                        for (uint32_t face = 0; face < m_localShadowLights[lightSlot].ViewCount; ++face)
                            if (m_localShadowLights[lightSlot].DrawnViews & ~m_localShadowLights[lightSlot].MovingViews & (1u << face))
                            {
                                setTile(cmd, m_localShadowLights[lightSlot].FirstView + face);
                                nri::drawMeshTasks(cmd, 1, 1, 1);
                            }
                }
                if (m_localShadowViewsMoving > 0)
                {
                    // The others start from what stands still in them: the same texels of the still atlas.
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_shadowMapScrollPipeline);
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthBiasEnable(false);
                    cmd.setDepthClampEnable(false);
                    cmd.setDepthCompareOp(NRI_COMPARE_ALWAYS);
                    shaderio::PushConstantShadowMapScroll push{};
                    push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                    push.previousTextureIndex = context.Slot(stillAtlas);
                    push.resolution = atlasSize;
                    cmd.pushData(&push, sizeof(push));
                    for (uint32_t lightSlot = 0; lightSlot < shadowedLights; ++lightSlot)
                        for (uint32_t face = 0; face < m_localShadowLights[lightSlot].ViewCount; ++face)
                            if (m_localShadowLights[lightSlot].MovingViews & (1u << face))
                            {
                                setTile(cmd, m_localShadowLights[lightSlot].FirstView + face);
                                scissorMoved(cmd, m_localShadowLights[lightSlot], face);
                                nri::drawMeshTasks(cmd, 1, 1, 1);
                            }
                }
                cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                cmd.setDepthClampEnable(true); // casters nearer than the near plane still cast (depth 1)
                cmd.setDepthBiasEnable(slopeBias > 0.0f);
                cmd.setDepthBias(0.0f, 0.0f, -slopeBias);
                for (uint32_t lightSlot = 0; lightSlot < shadowedLights; ++lightSlot)
                {
                    const LocalShadowLight& entry = m_localShadowLights[lightSlot];
                    if (entry.DrawnViews == 0)
                        continue;
                    if (voxels)
                    {
                        for (uint32_t view = entry.FirstView; view < entry.FirstView + entry.ViewCount; ++view)
                        {
                            if (!(entry.DrawnViews & (1u << (view - entry.FirstView))))
                                continue;
                            setTile(cmd, view);
                            // The light's voxel bricks into this view's tile (no depth bias: the shader writes their depth, with the
                            // slope bias applied by hand); the near ones with all faces and exact depth.
                            cmd.setDepthBiasEnable(false);
                            drawVoxelPointBricks(context, voxelLists[lightSlot], bufferReadRef(m_localShadowViewUniforms[frameIndex][view]),
                                                 glm::vec3(m_lightBufferObjects[entry.LightIndex].position), m_localShadows.views[view].texelPerDepth,
                                                 slopeBias, m_voxelShadowNearPipeline, m_voxelShadowPipeline);
                            cmd.setDepthBiasEnable(slopeBias > 0.0f);
                        }
                    }
                    if (entryCount == 0)
                        continue;
                    drawMeshes(context, entry, draws[lightSlot][LayerAll], entry.DrawnViews & ~entry.MovingViews);
                    drawMeshes(context, entry, draws[lightSlot][LayerMoving], entry.MovingViews, true);
                }
                endTiles(cmd);
            });

        if (voxels && m_voxelCoveragePipeline)
        {
            std::array<RGBuffer, MaxLocalShadowLights> counts{};
            for (uint32_t lightSlot = 0; lightSlot < m_localShadowLightCount; ++lightSlot)
                counts[lightSlot] = voxelLists[lightSlot].Counts;
            addLocalShadowVoxelCheck(voxelCheck, counts, atlasSize);
        }
    }

    void Renderer::updateLocalShadowUniforms()
    {
        uniformData.localShadowsReference = 0;
        uniformData.localShadowLightViewsReference = 0;
        if (!m_frame.localShadowsAdded)
            return;

        // Each view's copy of the frame's uniforms (the task, mesh and culling stages); the cluster LOD stays the camera's.
        for (uint32_t view = 0; view < m_localShadows.viewCount; ++view)
        {
            shaderio::UniformBufferObject uniforms = uniformData;
            const glm::mat4& viewMatrix = m_localShadowViews[view];
            const glm::mat4& projection = m_localShadowProjections[view];
            uniforms.view = uniforms.prevView = viewMatrix;
            uniforms.proj = uniforms.nonJitteredProj = uniforms.prevProj = projection;
            uniforms.invViewProj = glm::inverse(projection * viewMatrix);
            uniforms.frustum = uniforms.frozenFrustum = shaderio::Frustum{ projection * viewMatrix };
            uniforms.jitterOffset = glm::vec2(0.0f);
            uniforms.prevJitterOffset = glm::vec2(0.0f);
            uniforms.clusterStatsReference = 0;
            uniforms.sunShadowCascadesReference = 0;
            memcpy(m_localShadowViewUniformsMapped[frameIndex][view], &uniforms, sizeof(shaderio::UniformBufferObject));
        }

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        constexpr uint32_t NoTexture = 0xFFFFFFFF;
        m_localShadows.atlasTextureIndex = m_renderGraph.GetSlotOr(resources.LocalShadowAtlas, NoTexture);
        if (m_localShadows.atlasTextureIndex == NoTexture) // culled: nothing read it
            return;
        memcpy(m_localShadowBuffersMapped[frameIndex], &m_localShadows, sizeof(shaderio::GpuLocalShadows));

        // Per light (its index in the light buffer): its views, or none.
        uint32_t* lightViews = static_cast<uint32_t*>(m_localShadowLightViewBuffersMapped[frameIndex]);
        std::fill(lightViews, lightViews + m_lightBufferObjects.size(), shaderio::LOCAL_SHADOW_NONE);
        for (uint32_t lightSlot = 0; lightSlot < m_localShadowLightCount; ++lightSlot)
        {
            const LocalShadowLight& entry = m_localShadowLights[lightSlot];
            lightViews[entry.LightIndex] = entry.FirstView | (entry.ViewCount << 16) | (lightSlot < 15 ? (lightSlot + 1) << 24 : 0);
        }
        uniformData.localShadowsReference = bufferReadRef(m_localShadowBuffers[frameIndex]);
        uniformData.localShadowLightViewsReference = bufferReadRef(m_localShadowLightViewBuffers[frameIndex]);
    }
    // --- The voxel shadow self-check -------------------------------------------------------------------------------------------------

    namespace
    {
        // The CPU's version of Voxel.slang cullMain for a local light (useEye, phase 0, no occlusion): how many surface bricks go to the
        // early list and how many to the near list. Same inputs as the GPU's -- the header, the packed world, the light's culling planes
        // and its first view's inverse view-projection -- so the two agree up to float rounding on the planes.
        glm::uvec2 ExpectedLocalVoxelCounts(const shaderio::GpuVoxelWorld& header, const Voxel::Gpu::PackedWorld& packed, const glm::vec3& eyeRender,
                                            const shaderio::Frustum& frustum, bool cullPlanes, const glm::mat4& invViewProj, float nearMargin)
        {
            glm::uvec2 counts(0u);
            const float voxelSize = header.voxelSize;
            const glm::vec3 offset(header.originOffset);
            const glm::ivec3 originVoxel(header.originVoxel);
            const glm::vec3 eye = (eyeRender - offset) / voxelSize;
            const glm::vec4 nearCorner = invViewProj * glm::vec4(1.0f);
            const float nearReach = glm::length(glm::vec3(nearCorner) / nearCorner.w - eyeRender) / voxelSize;
            const float nearLimit = std::max(nearMargin, nearReach + 1.0f);
            const uint32_t entries = std::min<uint32_t>(header.surfaceCount, static_cast<uint32_t>(packed.SurfaceList.size()));
            for (uint32_t i = 0; i < entries; ++i)
            {
                const uint32_t entry = packed.SurfaceList[i];
                const uint32_t slot = Voxel::Gpu::SurfaceSlot(entry);
                const uint32_t brick = Voxel::Gpu::SurfaceBrick(entry);
                if (entry == Voxel::Gpu::SurfaceHole || slot >= packed.Chunks.size())
                    continue;
                // (the level the chunk is drawn with this frame: only that level's bricks -- VX6 brick mips)
                if (Voxel::Gpu::ChunkLod(packed.Chunks[slot].Chunk, originVoxel, glm::vec3(header.lodEye), header.lod1Distance, header.lod2Distance) !=
                    Voxel::Gpu::BrickLod(brick))
                    continue;
                const float extent = static_cast<float>(Voxel::Gpu::BrickExtent(brick));
                const glm::vec3 brickMin(packed.Chunks[slot].Chunk * 64 + Voxel::Gpu::BrickOrigin(brick) - originVoxel);
                const glm::vec3 outside = glm::max(glm::max(brickMin - eye, eye - (brickMin + extent)), glm::vec3(0.0f));
                if (glm::length(outside) <= nearLimit)
                {
                    ++counts.y;
                    continue;
                }
                if (cullPlanes)
                {
                    const glm::vec3 boxMin = brickMin * voxelSize + offset;
                    const glm::vec3 boxMax = boxMin + voxelSize * extent;
                    bool inside = true;
                    for (uint32_t p = 0; p < 4 && inside; ++p)
                    {
                        const glm::vec4& plane = frustum.planes[p];
                        const glm::vec3 positive(plane.x >= 0.0f ? boxMax.x : boxMin.x, plane.y >= 0.0f ? boxMax.y : boxMin.y,
                                                 plane.z >= 0.0f ? boxMax.z : boxMin.z);
                        inside = glm::dot(glm::vec3(plane), positive) + plane.w >= 0.0f;
                    }
                    if (!inside)
                        continue;
                }
                ++counts.x;
            }
            return counts;
        }

        // Readback layout: VoxelCullCounts per light slot, then a uint4 of coverage per light slot.
        constexpr uint64_t kVoxelCheckCoverageOffset = sizeof(shaderio::VoxelCullCounts) * Renderer::MaxLocalShadowLights;
        constexpr uint64_t kVoxelCheckBytes = kVoxelCheckCoverageOffset + sizeof(uint32_t) * 4u * Renderer::MaxLocalShadowLights;
    }

    void Renderer::addLocalShadowVoxelCheck(RGBuffer check, const std::array<RGBuffer, MaxLocalShadowLights>& counts, uint32_t atlasSize)
    {
        if (!check.IsValid() || m_localShadowLightCount == 0 || !m_voxels.World)
            return;
        if (m_localVoxelCheckReadback.size() < MAX_FRAMES_IN_FLIGHT)
        {
            m_localVoxelCheckReadback.clear();
            for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
                m_localVoxelCheckReadback.push_back(m_device.createBuffer(nri::BufferDesc{ .size = kVoxelCheckBytes, .usage = NRI_BUFFER_USAGE_READBACK }));
        }
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const uint32_t lights = m_localShadowLightCount;

        // The CPU's expected counts at the start of each light slot's log window (once per window: a walk over every surface brick).
        const Voxel::Gpu::PackedWorld& packed = m_voxels.World->Packed();
        for (uint32_t lightSlot = 0; lightSlot < lights; ++lightSlot)
        {
            const LocalShadowLight& entry = m_localShadowLights[lightSlot];
            LocalVoxelCheckWindow& window = m_localVoxelCheck[lightSlot];
            if (window.LightIndex != entry.LightIndex)
                window = LocalVoxelCheckWindow{ .LightIndex = entry.LightIndex };
            if (window.Expected)
                continue;
            const shaderio::LightData& light = m_lightBufferObjects[entry.LightIndex];
            const glm::vec3 position(light.position);
            const float range = light.direction.w;
            shaderio::Frustum frustum{};
            bool cullPlanes = false;
            if (entry.ViewCount == 1)
            {
                frustum = shaderio::Frustum{ m_localShadows.views[entry.FirstView].viewProj };
                cullPlanes = m_instanceCullingEnabled;
            }
            else
            {
                frustum.planes[0] = glm::vec4(1.0f, 0.0f, 0.0f, range - position.x);
                frustum.planes[1] = glm::vec4(-1.0f, 0.0f, 0.0f, range + position.x);
                frustum.planes[2] = glm::vec4(0.0f, 0.0f, 1.0f, range - position.z);
                frustum.planes[3] = glm::vec4(0.0f, 0.0f, -1.0f, range + position.z);
                cullPlanes = m_instanceCullingEnabled && range > 0.0f;
            }
            const glm::mat4 invViewProj = glm::inverse(m_localShadowProjections[entry.FirstView] * m_localShadowViews[entry.FirstView]);
            const glm::uvec2 expected = ExpectedLocalVoxelCounts(m_voxelHeader, packed, position, frustum, cullPlanes, invViewProj, 2.0f);
            window.ExpectedEarly = expected.x;
            window.ExpectedNear = expected.y;
            window.Expected = true;
        }

        // Coverage: of LocalVoxelCheckSamples^2 texels spread over each light's first tile, those holding a caster.
        struct CoverageTile
        {
            uint32_t X = 0, Y = 0, Size = 0;
        };
        std::array<CoverageTile, MaxLocalShadowLights> tiles{};
        for (uint32_t lightSlot = 0; lightSlot < lights; ++lightSlot)
        {
            const glm::vec4 rect = m_localShadows.views[m_localShadowLights[lightSlot].FirstView].atlasRect * static_cast<float>(atlasSize);
            if (rect.z > 0.0f)
                tiles[lightSlot] = { static_cast<uint32_t>(rect.x), static_cast<uint32_t>(rect.y), static_cast<uint32_t>(rect.z) };
        }
        m_renderGraph.AddPass("Local Shadow Voxel Check", RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.LocalShadowAtlas);
                builder.Write(check);
            },
            [this, res = &resources, check, tiles, lights](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_voxelCoveragePipeline);
                for (uint32_t lightSlot = 0; lightSlot < lights; ++lightSlot)
                {
                    if (tiles[lightSlot].Size == 0)
                        continue;
                    shaderio::PushConstantVoxelCoverage push{};
                    push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                    push.resultReference = context.BufferWriteRef(check);
                    push.atlasTextureIndex = context.Slot(res->LocalShadowAtlas);
                    push.light = lightSlot;
                    push.rectX = tiles[lightSlot].X;
                    push.rectY = tiles[lightSlot].Y;
                    push.rectSize = tiles[lightSlot].Size;
                    push.samples = LocalVoxelCheckSamples;
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch(LocalVoxelCheckSamples / 8u, LocalVoxelCheckSamples / 8u, 1);
                }
            });

        // The counts and the coverage into this frame slot's readback (read once the slot comes round again: readLocalShadowVoxelCheck).
        const RGBuffer staging = m_renderGraph.ImportBuffer("Local Shadow Voxel Check Staging", m_localVoxelCheckReadback[frameIndex]);
        LocalVoxelCheckSlot& slot = m_localVoxelCheckSlots[frameIndex];
        slot.Pending = true;
        slot.Lights = lights;
        for (uint32_t lightSlot = 0; lightSlot < lights; ++lightSlot)
            slot.LightIndex[lightSlot] = m_localShadowLights[lightSlot].LightIndex;
        m_renderGraph.AddPass("Local Shadow Voxel Check Readback", RGPassFlags::NeverCull,
            [&](RGBuilder& builder)
            {
                for (uint32_t lightSlot = 0; lightSlot < lights; ++lightSlot)
                    builder.Read(counts[lightSlot], RGBufferAccess::CopySource);
                builder.Read(check, RGBufferAccess::CopySource);
                builder.Write(staging, RGBufferAccess::CopyDestination);
            },
            [counts, check, staging, lights](RGPassContext& context)
            {
                for (uint32_t lightSlot = 0; lightSlot < lights; ++lightSlot)
                {
                    const nri::BufferCopyRegion region{ .dstOffset = sizeof(shaderio::VoxelCullCounts) * lightSlot, .size = sizeof(shaderio::VoxelCullCounts) };
                    nriCmdCopyBuffer(context.Cmd().handle(), context.Buffer(counts[lightSlot]), context.Buffer(staging), &region);
                }
                const nri::BufferCopyRegion coverage{ .dstOffset = kVoxelCheckCoverageOffset, .size = sizeof(uint32_t) * 4u * MaxLocalShadowLights };
                nriCmdCopyBuffer(context.Cmd().handle(), context.Buffer(check), context.Buffer(staging), &coverage);
            });
    }

    void Renderer::readLocalShadowVoxelCheck(uint32_t frameSlot)
    {
        if (frameSlot >= m_localVoxelCheckReadback.size() || !m_localVoxelCheckSlots[frameSlot].Pending)
            return;
        LocalVoxelCheckSlot& slot = m_localVoxelCheckSlots[frameSlot];
        slot.Pending = false;
        const uint8_t* data = static_cast<const uint8_t*>(m_localVoxelCheckReadback[frameSlot].map(0, kVoxelCheckBytes));
        if (!data)
            return;
        for (uint32_t lightSlot = 0; lightSlot < slot.Lights; ++lightSlot)
        {
            LocalVoxelCheckWindow& window = m_localVoxelCheck[lightSlot];
            if (window.LightIndex != slot.LightIndex[lightSlot])
                continue; // (the slot holds another light now: its window starts again)
            shaderio::VoxelCullCounts counts{};
            memcpy(&counts, data + sizeof(shaderio::VoxelCullCounts) * lightSlot, sizeof(counts));
            uint32_t coverage[4]{};
            memcpy(coverage, data + kVoxelCheckCoverageOffset + sizeof(coverage) * lightSlot, sizeof(coverage));
            ++window.Frames;
            window.MinEarly = std::min(window.MinEarly, counts.earlyCount);
            window.MaxEarly = std::max(window.MaxEarly, counts.earlyCount);
            window.MinNear = std::min(window.MinNear, counts.nearCount);
            window.MaxNear = std::max(window.MaxNear, counts.nearCount);
            window.MinTexels = std::min(window.MinTexels, coverage[0]);
            window.MaxTexels = std::max(window.MaxTexels, coverage[0]);
            window.MinDepthSum = std::min(window.MinDepthSum, coverage[1]);
            window.MaxDepthSum = std::max(window.MaxDepthSum, coverage[1]);
        }
        m_localVoxelCheckReadback[frameSlot].unmap();

        // A report every 2 s: each light's ranges over the window. Numbers that change from frame to frame are a warning, every time;
        // steady ones are logged when they differ from the last steady report, or every 30 s.
        const auto now = std::chrono::steady_clock::now();
        if (now - m_localVoxelCheckLogTime < std::chrono::seconds(2))
            return;
        m_localVoxelCheckLogTime = now;
        std::string report;
        bool changes = false;
        const uint32_t samples = LocalVoxelCheckSamples * LocalVoxelCheckSamples;
        for (LocalVoxelCheckWindow& window : m_localVoxelCheck)
        {
            if (window.LightIndex == ~0u || window.Frames == 0)
                continue;
            const bool varies = window.MinEarly != window.MaxEarly || window.MinNear != window.MaxNear || window.MinTexels != window.MaxTexels ||
                                window.MinDepthSum != window.MaxDepthSum;
            changes = changes || varies;
            auto range = [](uint32_t lo, uint32_t hi) { return lo == hi ? std::to_string(lo) : std::format("{}..{}", lo, hi); };
            report += std::format("\n  light {}: early bricks {} (CPU expects {}), near bricks {} (CPU expects {}), sampled atlas texels with a caster {} of {}, "
                                  "their depth sum {} -- over {} frames{}",
                                  window.LightIndex, range(window.MinEarly, window.MaxEarly), window.ExpectedEarly, range(window.MinNear, window.MaxNear),
                                  window.ExpectedNear, range(window.MinTexels, window.MaxTexels), samples, range(window.MinDepthSum, window.MaxDepthSum),
                                  window.Frames, varies ? " CHANGES FROM FRAME TO FRAME" : "");
            window = LocalVoxelCheckWindow{ .LightIndex = window.LightIndex };
        }
        if (report.empty())
            return;
        if (changes)
        {
            NOX_CORE_WARN("Voxel shadow check: the local light shadow maps changed while nothing moved (Voxel World, Local Light Shadows){}", report);
            return;
        }
        if (report == m_localVoxelCheckStableLine && now - m_localVoxelCheckStableTime < std::chrono::seconds(30))
            return;
        m_localVoxelCheckStableLine = report;
        m_localVoxelCheckStableTime = now;
        NOX_CORE_INFO("Voxel shadow check: steady{}", report);
    }
}
