// The editor's extra views (docs/archive/Future.md item 5): the viewports besides the active one. Each is a camera of its own drawn
// raster only after the main view -- frustum culling, one forward pass (opaque and masked surfaces lit by
// Material_TransparentLit_Mesh, with its ray-query shadows of the strongest lights, unlit, the sky, transparent surfaces),
// tonemapping into the view's texture, then the 2D overlay's world-space batch with the view's own grid. No G-buffer, RT
// reflections / GI passes, upscaling or history of its own.
#include "NoxCore/Renderer/Renderer.h"

#include <algorithm>
#include <optional>

#include "FrameGraphResources.h"

namespace Nox
{
    namespace
    {
        // Graph names must outlive the graph: a literal per view.
        constexpr const char* kCullNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Culling", "Viewport 2 Culling", "Viewport 3 Culling", "Viewport 4 Culling",
            "Thumbnail Culling",
            "Material Preview 1 Culling", "Material Preview 2 Culling", "Material Preview 3 Culling", "Material Preview 4 Culling",
            "Animation Preview Culling",
            "Camera Preview Culling"
        };
        constexpr const char* kParticleNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Particles", "Viewport 2 Particles", "Viewport 3 Particles", "Viewport 4 Particles",
            "Thumbnail Particles",
            "Material Preview 1 Particles", "Material Preview 2 Particles", "Material Preview 3 Particles", "Material Preview 4 Particles",
            "Animation Preview Particles",
            "Camera Preview Particles"
        };
        constexpr const char* kForwardNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Forward", "Viewport 2 Forward", "Viewport 3 Forward", "Viewport 4 Forward",
            "Thumbnail Forward",
            "Material Preview 1 Forward", "Material Preview 2 Forward", "Material Preview 3 Forward", "Material Preview 4 Forward",
            "Animation Preview Forward",
            "Camera Preview Forward"
        };
        constexpr const char* kPostNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Post Process", "Viewport 2 Post Process", "Viewport 3 Post Process", "Viewport 4 Post Process",
            "Thumbnail Post Process",
            "Material Preview 1 Post Process", "Material Preview 2 Post Process", "Material Preview 3 Post Process", "Material Preview 4 Post Process",
            "Animation Preview Post Process",
            "Camera Preview Post Process"
        };
        constexpr const char* kOverlayNames[Renderer::MaxExtraViews] = {
            "Viewport 1 2D Overlay", "Viewport 2 2D Overlay", "Viewport 3 2D Overlay", "Viewport 4 2D Overlay",
            "Thumbnail 2D Overlay",
            "Material Preview 1 2D Overlay", "Material Preview 2 2D Overlay", "Material Preview 3 2D Overlay", "Material Preview 4 2D Overlay",
            "Animation Preview 2D Overlay",
            "Camera Preview 2D Overlay"
        };
        constexpr const char* kOutputNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Image", "Viewport 2 Image", "Viewport 3 Image", "Viewport 4 Image",
            "Thumbnail Image",
            "Material Preview 1 Image", "Material Preview 2 Image", "Material Preview 3 Image", "Material Preview 4 Image",
            "Animation Preview Image",
            "Camera Preview Image"
        };
        constexpr const char* kResolveNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Resolve", "Viewport 2 Resolve", "Viewport 3 Resolve", "Viewport 4 Resolve",
            "Thumbnail Resolve",
            "Material Preview 1 Resolve", "Material Preview 2 Resolve", "Material Preview 3 Resolve", "Material Preview 4 Resolve",
            "Animation Preview Resolve",
            "Camera Preview Resolve"
        };
        constexpr const char* kSupersampledNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Supersampled", "Viewport 2 Supersampled", "Viewport 3 Supersampled", "Viewport 4 Supersampled",
            "Thumbnail Supersampled",
            "Material Preview 1 Supersampled", "Material Preview 2 Supersampled", "Material Preview 3 Supersampled", "Material Preview 4 Supersampled",
            "Animation Preview Supersampled",
            "Camera Preview Supersampled"
        };
        constexpr const char* kHdrNames[Renderer::MaxExtraViews] = {
            "Viewport 1 HDR", "Viewport 2 HDR", "Viewport 3 HDR", "Viewport 4 HDR",
            "Thumbnail HDR",
            "Material Preview 1 HDR", "Material Preview 2 HDR", "Material Preview 3 HDR", "Material Preview 4 HDR",
            "Animation Preview HDR",
            "Camera Preview HDR"
        };
        constexpr const char* kEntityNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Entity IDs", "Viewport 2 Entity IDs", "Viewport 3 Entity IDs", "Viewport 4 Entity IDs",
            "Thumbnail Entity IDs",
            "Material Preview 1 Entity IDs", "Material Preview 2 Entity IDs", "Material Preview 3 Entity IDs", "Material Preview 4 Entity IDs",
            "Animation Preview Entity IDs",
            "Camera Preview Entity IDs"
        };
        constexpr const char* kOutlineNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Outline", "Viewport 2 Outline", "Viewport 3 Outline", "Viewport 4 Outline",
            "Thumbnail Outline",
            "Material Preview 1 Outline", "Material Preview 2 Outline", "Material Preview 3 Outline", "Material Preview 4 Outline",
            "Animation Preview Outline",
            "Camera Preview Outline"
        };
        constexpr const char* kDepthNames[Renderer::MaxExtraViews] = {
            "Viewport 1 Depth", "Viewport 2 Depth", "Viewport 3 Depth", "Viewport 4 Depth",
            "Thumbnail Depth",
            "Material Preview 1 Depth", "Material Preview 2 Depth", "Material Preview 3 Depth", "Material Preview 4 Depth",
            "Animation Preview Depth",
            "Camera Preview Depth"
        };
    }

    void Renderer::addExtraViewPasses()
    {
        for (ExtraView& view : m_extraViews)
        {
            view.Recorded = false;
            view.ShadowMap = RGTexture{};
        }
        if (!m_isEditor)
            return;

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const uint32_t entryCount = static_cast<uint32_t>(m_drawList.size());
        const bool cullingReady = entryCount > 0 &&
            std::all_of(m_instanceCullingPipelines.begin(), m_instanceCullingPipelines.end(), [](const auto& pipeline) { return static_cast<bool>(pipeline); });
        const uint32_t blockCount = (entryCount + shaderio::CULL_BLOCK_SIZE - 1) / shaderio::CULL_BLOCK_SIZE;
        // The camera's exposure is shared (auto exposure measured the main view; addPostProcessPass wrote it earlier).
        const bool postReady = m_postProcessPipeline && m_autoExposureBuildPipeline && m_autoExposureMeterPipeline;
        const bool cameraAutoExposure = postReady && m_autoExposure;
        const shaderio::PushConstantSkybox skyboxSun = makeSkyboxSunPush();
        const bool ddgi = m_frame.ddgiAdded;
        const uint32_t ddgiIndex = m_frame.ddgiWriteIndex;
        // The voxel world (VX3: Brick Boxes / Compute Rays draw it outside the draw list): per view its bricks from the view's camera,
        // drawn lit as meshes are (voxelForwardFragMain) or, in an unlit view, in its base colours.
        const bool voxels = m_voxelsDrawn && m_voxelForwardPipeline && m_voxelForwardNearPipeline && m_voxelUnlitPipeline && m_voxelUnlitNearPipeline;

        for (uint32_t index = 0; index < MaxExtraViews; ++index)
        {
            ExtraView& view = m_extraViews[index];
            if (!view.Submitted || !view.Output || view.Size.width == 0 || view.Size.height == 0 || frameIndex >= view.UniformBuffers.size() || !postReady)
                continue;
            view.Recorded = true;

            nri::Buffer* uniformBuffer = &view.UniformBuffers[frameIndex];
            nri::Buffer* cullViewBuffer = &view.CullViewBuffers[frameIndex];
            const glm::mat4 viewProjection = view.Projection * view.View;
            // An asset preview keeps its own brightness whatever the scene's exposure is doing; an unlit view shows base colors as
            // they are (no exposure).
            const uint32_t flags = view.Flags;
            // (the cluster LOD colours are drawn by the unlit pipeline: Material_Unlit_Mesh.slang, LOD_SHOW_LEVELS)
            const bool unlit = (flags & (ExtraViewUnlit | ExtraViewClusterLod)) != 0;
            const bool autoExposure = cameraAutoExposure && !view.Preview && !unlit;
            const bool background2D = m_background2D && !view.Preview && !(view.Flags & ExtraViewNoSky);

            // What this camera sees of the draw list: the frustum test only (no depth pyramid of its own).
            ViewDrawResources draws;
            if (cullingReady || (voxels && !view.Preview))
            {
                shaderio::CullView cull{};
                cull.frustum = shaderio::Frustum{ viewProjection };
                cull.viewProj = viewProjection;
                cull.previousViewProj = viewProjection;
                std::copy(m_drawBucketStarts.begin(), m_drawBucketStarts.end(), cull.bucketStart);
                cull.entryCount = entryCount;
                cull.blockCount = blockCount;
                cull.flags = m_instanceCullingEnabled ? shaderio::CULL_INSTANCES : 0u;
                memcpy(cullViewBuffer->map(0, sizeof(cull)), &cull, sizeof(cull));
                cullViewBuffer->unmap();
            }
            VoxelPointLists viewVoxels;
            if (voxels && !view.Preview) // (an asset preview shows its asset, not the scene's world)
            {
                const VoxelPointView point{ uniformBuffer, cullViewBuffer, view.Position };
                static constexpr VoxelPointPassNames kViewVoxelNames{ "Extra View Voxel Clear", "Extra View Voxel Culling", "Extra View Voxel Counts",
                                                                      "Extra View Voxel Bricks", "Extra View Voxel Near Bricks", "Extra View Voxel Unused" };
                viewVoxels = addVoxelPointCulling(kViewVoxelNames, std::span<const VoxelPointView>(&point, 1))[0];
            }
            if (cullingReady)
            {

                draws.VisibleInstances = m_renderGraph.CreateBuffer("Extra View Visible Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                draws.Commands = m_renderGraph.CreateBuffer("Extra View Draw Commands", { sizeof(shaderio::MeshTasksIndirectCommand) * entryCount, NRI_BUFFER_USAGE_INDIRECT });
                draws.Counts = m_renderGraph.CreateBuffer("Extra View Draw Counts", { sizeof(shaderio::CullCounts), NRI_BUFFER_USAGE_INDIRECT });
                // Where the shader puts entries the occlusion test rejected: never written without that test.
                draws.LateInstances = m_renderGraph.CreateBuffer("Extra View Late Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                const RGBuffer flags = m_renderGraph.CreateBuffer("Extra View Cull Flags", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                const RGBuffer blocks = m_renderGraph.CreateBuffer("Extra View Cull Blocks", { sizeof(shaderio::CullBlock) * blockCount, NRI_BUFFER_USAGE_STORAGE });
                addCullingDispatchPass(kCullNames[index], draws, flags, blocks, entryCount, RGTexture{}, uniformBuffer, cullViewBuffer);
            }

            // Supersampled (ExtraViewSupersample): everything is drawn at twice the size into an image of the view's format, which
            // the resolve averages into the view's image at the end.
            const bool supersample = (flags & ExtraViewSupersample) != 0 && m_previewResolvePipeline;
            const uint32_t scale = supersample ? 2u : 1u;
            RGTextureDesc targetDesc;
            targetDesc.Size = RGSize::Absolute;
            targetDesc.Width = view.Size.width * scale;
            targetDesc.Height = view.Size.height * scale;
            targetDesc.Format = NRI_FORMAT_R16G16B16A16_SFLOAT;
            const RGTexture hdr = m_renderGraph.CreateTexture(kHdrNames[index], targetDesc);
            targetDesc.Format = NRI_FORMAT_R32_SINT;
            const RGTexture entity = m_renderGraph.CreateTexture(kEntityNames[index], targetDesc);
            targetDesc.Format = NRI_FORMAT_NONE;
            targetDesc.Usage = NRI_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT;
            const RGTexture depth = m_renderGraph.CreateTexture(kDepthNames[index], targetDesc);
            const RGTexture viewImage = m_renderGraph.ImportTexture(kOutputNames[index], view.Output->GetHandle());
            RGTexture output = viewImage; // what the passes below draw into
            if (supersample)
            {
                RGTextureDesc supersampledDesc = targetDesc;
                supersampledDesc.Format = NRI_FORMAT_SURFACE;
                supersampledDesc.Usage = NRI_TEXTURE_USAGE_COLOR_ATTACHMENT;
                output = m_renderGraph.CreateTexture(kSupersampledNames[index], supersampledDesc);
            }
            const nri::Extent2D extent{ view.Size.width * scale, view.Size.height * scale };

            // An asset preview's scene (SetExtraViewScene): its shadow map, and the environment drawn behind it (the preview scene's
            // environment cube: an HDR file's or the procedural sky's, without sun disc, moon or stars -- UE's Show Environment).
            view.ShadowMap = addExtraViewShadowPasses(index);
            const RGTexture shadowMap = view.ShadowMap;
            const PreviewEnvironment& previewEnvironment = view.Scene.SceneEnvironment ? m_previewSceneEnvironment : m_previewEnvironment;
            const uint32_t backdropCube = view.Preview && view.Scene.ShowEnvironment && previewEnvironment.Ready && view.LightCount > 0
                ? previewEnvironment.Environment->GetDescriptorIndexSlot() : ~0u;
            // (scaled by Sky Light Intensity, whether or not Use Sky Lighting lights the asset)
            const float backdropScale = view.Scene.SkyLightIntensity;

            m_renderGraph.AddPass(kForwardNames[index], RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    // An asset preview (thumbnails, the Material Editor) stands on a dark neutral backdrop instead of the scene's
                    // sky, so a thumbnail looks the same by day and by night (the sky is not drawn for it below). Dark like the
                    // editor's panels (about #1F2024 on screen), as Unreal's and Unity's thumbnails: a light grey drowned light
                    // materials and stood out of the dark Content Drawer.
                    const float backdrop = view.Preview ? 0.014f : 0.0f;
                    builder.ColorTarget(hdr, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { backdrop, backdrop, backdrop * 1.12f, 1.0f });
                    builder.ColorTarget(entity, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { -1.0f, 0.0f, 0.0f, 0.0f }); // R32SINT
                    builder.DepthTarget(depth, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0 });                    // reverse Z
                    // Forward shading samples the DDGI atlases (through the uniforms) when DDGI ran this frame.
                    if (ddgi)
                    {
                        ReadDDGI(builder, resources, ddgiIndex);
                    }
                    // The forward shading's shadow rays (ray query).
                    if (resources.TLAS.IsValid())
                        builder.Read(resources.TLAS, RGBufferAccess::AccelerationStructureRead);
                    // An asset preview's own shadow map (read through its uniforms' cascade table).
                    if (shadowMap.IsValid())
                        builder.Read(shadowMap);
                    builder.SetRenderArea(extent);
                    ReadGpuScene(builder, resources);
                    ReadViewDraws(builder, draws);
                    readVoxelPointLists(builder, viewVoxels);
                    // Texture streaming feedback (the lit shader's): read and written, between the frame's clear and its readback.
                    if (resources.MipFeedback.IsValid())
                    {
                        builder.Read(resources.MipFeedback);
                        builder.Write(resources.MipFeedback);
                    }
                    if (background2D && autoExposure)
                        builder.Read(resources.AutoExposure);
                },
                [this, background2D, autoExposure, exposureTexture = resources.AutoExposure, draws, uniformBuffer, skyboxSun, preview = view.Preview, flags, unlit, viewVoxels, eye = view.Position, backdropCube, backdropScale](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    const uint64_t uniforms = bufferReadRef(*uniformBuffer);
                    // The voxel world first: lit as meshes are, or in its base colours in an unlit view (its pipelines set their state).
                    cmd.setColorBlendEnable(0, false);
                    cmd.setColorWriteMask(0, nri::ColorComponent::All);
                    cmd.setColorBlendEnable(1, false);
                    cmd.setColorWriteMask(1, nri::ColorComponent::All);
                    drawVoxelPointBricks(context, viewVoxels, uniforms, eye, 0.0f, 0.0f, unlit ? m_voxelUnlitNearPipeline : voxelForwardPipeline(true),
                                         unlit ? m_voxelUnlitPipeline : voxelForwardPipeline(false));
                    const bool hasDraws = draws.Commands.IsValid();
                    MeshletDrawCursor cursor = hasDraws ? beginMeshletDraws(context, draws) : MeshletDrawCursor{};
                    cursor.references.matrixReference = uniforms;
                    cursor.references.ssaoTextureIndex = 0xFFFFFFFF;
                    // ClusterStats count the camera's clusters only.
                    cursor.taskFlags &= ~shaderio::MESHLET_COUNT_TRIANGLES;
                    const uint32_t taskFlags = cursor.taskFlags;

                    cmd.setDepthTestEnable(true);
                    cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                    cmd.setColorBlendEnable(0, false);
                    cmd.setColorWriteMask(0, nri::ColorComponent::All);
                    cmd.setColorBlendEnable(1, false);
                    cmd.setColorWriteMask(1, nri::ColorComponent::All);

                    // A. Opaque and masked surfaces, lit in the fragment shader (no G-buffer here); an unlit view draws their base colors.
                    if (hasDraws && unlit && m_unlitPipeline)
                    {
                        drawMeshletBucket(cmd, cursor, RenderBucket::Opaque, m_unlitPipeline, NRI_CULL_MODE_BACK, true, false);
                        drawMeshletBucket(cmd, cursor, RenderBucket::OpaqueDoubleSided, m_unlitPipeline, NRI_CULL_MODE_NONE, true, false);
                        drawMeshletBucket(cmd, cursor, RenderBucket::Mask, m_unlitPipeline, NRI_CULL_MODE_BACK, true, false);
                        drawMeshletBucket(cmd, cursor, RenderBucket::MaskDoubleSided, m_unlitPipeline, NRI_CULL_MODE_NONE, true, false);
                    }
                    else if (hasDraws && forwardLitPipeline())
                    {
                        cursor.taskFlags = taskFlags | shaderio::MESHLET_SHADE_OPAQUE;
                        drawMeshletBucket(cmd, cursor, RenderBucket::Opaque, *forwardLitPipeline(), NRI_CULL_MODE_BACK, true, false);
                        drawMeshletBucket(cmd, cursor, RenderBucket::OpaqueDoubleSided, *forwardLitPipeline(), NRI_CULL_MODE_NONE, true, false);
                        drawMeshletBucket(cmd, cursor, RenderBucket::Mask, *forwardLitPipeline(), NRI_CULL_MODE_BACK, true, false);
                        drawMeshletBucket(cmd, cursor, RenderBucket::MaskDoubleSided, *forwardLitPipeline(), NRI_CULL_MODE_NONE, true, false);
                        cursor.taskFlags = taskFlags;
                    }

                    // B. Unlit surfaces.
                    if (hasDraws && m_unlitPipeline)
                    {
                        drawMeshletBucket(cmd, cursor, RenderBucket::Unlit, m_unlitPipeline, NRI_CULL_MODE_BACK, true, false);
                        drawMeshletBucket(cmd, cursor, RenderBucket::UnlitDoubleSided, m_unlitPipeline, NRI_CULL_MODE_NONE, true, false);
                    }

                    // C. The sky where nothing was drawn (depth 0).
                    if (m_skyboxPipeline && m_environmentCubemap && !preview && !(flags & ExtraViewNoSky))
                    {
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_skyboxPipeline);
                        cursor.boundPipeline = &m_skyboxPipeline;
                        cmd.setCullMode(NRI_CULL_MODE_NONE);
                        cmd.setDepthWriteEnable(false);
                        cmd.setColorBlendEnable(0, false);

                        shaderio::PushConstantSkybox skyboxPush = background2D ? makeBackground2DPush(autoExposure ? context.Slot(exposureTexture) : ~0u, unlit)
                                                                               : skyboxSun;
                        skyboxPush.matrixReference = uniforms;
                        skyboxPush.cubemapIndex = m_environmentCubemap->GetDescriptorIndexSlot();
                        cmd.pushData(&skyboxPush, sizeof(shaderio::PushConstantSkybox));
                        nri::drawMeshTasks(cmd, 1, 1, 1);
                    }
                    // An asset preview's environment behind it (Show Environment): its own cube, no discs, no stars, no horizon band.
                    else if (m_skyboxPipeline && preview && backdropCube != ~0u && !(flags & ExtraViewNoSky))
                    {
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_skyboxPipeline);
                        cursor.boundPipeline = &m_skyboxPipeline;
                        cmd.setCullMode(NRI_CULL_MODE_NONE);
                        cmd.setDepthWriteEnable(false);
                        cmd.setColorBlendEnable(0, false);

                        shaderio::PushConstantSkybox skyboxPush{};
                        skyboxPush.matrixReference = uniforms;
                        skyboxPush.cubemapIndex = backdropCube;
                        skyboxPush.skyTransmittanceIndex = ~0u;
                        skyboxPush.horizonBandIndex = ~0u;
                        skyboxPush.environmentScale = backdropScale; // (0: black, as the uniforms' scale is then 0 too)
                        cmd.pushData(&skyboxPush, sizeof(shaderio::PushConstantSkybox));
                        nri::drawMeshTasks(cmd, 1, 1, 1);
                    }

                    // D. Transparent surfaces, blended (sorted back to front for the main camera, which is close enough here).
                    if (hasDraws && m_unlitPipeline && forwardLitPipeline())
                    {
                        const nri::ColorBlendEquation blendEquation
                        {
                            .srcColorBlendFactor = NRI_BLEND_FACTOR_ONE,
                            .dstColorBlendFactor = NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                            .colorBlendOp = NRI_BLEND_OP_ADD,
                            .srcAlphaBlendFactor = NRI_BLEND_FACTOR_ONE,
                            .dstAlphaBlendFactor = NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                            .alphaBlendOp = NRI_BLEND_OP_ADD,
                        };
                        cmd.setColorBlendEquation(0, blendEquation);
                        drawMeshletBucket(cmd, cursor, RenderBucket::Transparent, *forwardLitPipeline(), NRI_CULL_MODE_BACK, false, true);
                        drawMeshletBucket(cmd, cursor, RenderBucket::TransparentDoubleSided, *forwardLitPipeline(), NRI_CULL_MODE_NONE, false, true);
                        drawMeshletBucket(cmd, cursor, RenderBucket::TransparentUnlit, m_unlitPipeline, NRI_CULL_MODE_BACK, false, true);
                        drawMeshletBucket(cmd, cursor, RenderBucket::TransparentUnlitDoubleSided, m_unlitPipeline, NRI_CULL_MODE_NONE, false, true);
                        cmd.setColorBlendEnable(0, false);
                        cmd.setDepthWriteEnable(true);
                    }

                    // E. Wireframe: every bucket's triangles as lines multiplied into the image, depth tested against it (as the camera's).
                    if (hasDraws && (flags & ExtraViewWireframe) && m_wireframePipeline)
                    {
                        cmd.setPolygonMode(NRI_POLYGON_MODE_LINE);
                        cmd.setLineWidth(1.0f);
                        cmd.setDepthTestEnable(true);
                        cmd.setDepthWriteEnable(false);
                        cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                        cmd.setColorBlendEnable(0, true);
                        cmd.setColorWriteMask(0, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B);
                        cmd.setColorWriteMask(1, 0u);
                        const nri::ColorBlendEquation multiply{ NRI_BLEND_FACTOR_ZERO, NRI_BLEND_FACTOR_SRC_COLOR, NRI_BLEND_OP_ADD,
                                                                NRI_BLEND_FACTOR_ZERO, NRI_BLEND_FACTOR_ONE, NRI_BLEND_OP_ADD };
                        cmd.setColorBlendEquation(0, multiply);
                        constexpr RenderBucket kWireBuckets[] = { RenderBucket::Opaque, RenderBucket::OpaqueDoubleSided, RenderBucket::Mask, RenderBucket::MaskDoubleSided,
                                                                  RenderBucket::Unlit, RenderBucket::UnlitDoubleSided, RenderBucket::Transparent,
                                                                  RenderBucket::TransparentDoubleSided, RenderBucket::TransparentUnlit,
                                                                  RenderBucket::TransparentUnlitDoubleSided };
                        for (RenderBucket bucket : kWireBuckets)
                            drawMeshletBucket(cmd, cursor, bucket, m_wireframePipeline, NRI_CULL_MODE_NONE, false, true);
                        cmd.setColorBlendEnable(0, false);
                        cmd.setPolygonMode(NRI_POLYGON_MODE_FILL);
                        cmd.setColorWriteMask(0, nri::ColorComponent::All);
                        cmd.setColorWriteMask(1, nri::ColorComponent::All);
                        cmd.setDepthWriteEnable(true);
                    }
                });

            // The scene's particles, from this camera (asset previews have none): blended like the camera's, without OIT.
            const bool hasExtraCpuBuffer = m_particleBuffers.size() > frameIndex && m_particleBuffers[frameIndex];
            const bool hasExtraParticles = std::any_of(m_particleBatches.begin(), m_particleBatches.end(),
                [hasExtraCpuBuffer](const ParticleBatch& b) { return b.GpuIndirectBuffer != nullptr || hasExtraCpuBuffer; });
            if (!view.Preview && !(flags & ExtraViewNoParticles) && hasExtraParticles && m_particlePipeline)
            {
                const bool particleShadows = getRayTracedShadowsActive() && resources.TLAS.IsValid();
                const uint64_t cpuParticlesRef = hasExtraCpuBuffer ? bufferReadRef(m_particleBuffers[frameIndex]) : 0ull;
                m_renderGraph.AddPass(kParticleNames[index], RGPassFlags::Raster,
                    [&](RGBuilder& builder)
                    {
                        builder.ColorTarget(hdr, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                        builder.Read(depth);
                        if (ddgi)
                            ReadDDGI(builder, resources, ddgiIndex);
                        if (particleShadows)
                        {
                            builder.Read(resources.TLAS, RGBufferAccess::AccelerationStructureRead);
                            ReadGpuScene(builder, resources);
                        }
                        builder.SetRenderArea(extent);
                    },
                    [this, uniformBuffer, depth, particleShadows, cpuParticlesRef](RGPassContext& context)
                    {
                        nri::CommandBuffer& cmd = context.Cmd();
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, particlePipeline());
                        cmd.setCullMode(NRI_CULL_MODE_NONE);
                        cmd.setDepthTestEnable(false);
                        cmd.setDepthWriteEnable(false);
                        cmd.setColorBlendEnable(0, true);
                        cmd.setColorWriteMask(0, nri::ColorComponent::All);
                        const nri::ColorBlendEquation additive{ NRI_BLEND_FACTOR_ONE, NRI_BLEND_FACTOR_ONE, NRI_BLEND_OP_ADD,
                                                                NRI_BLEND_FACTOR_ZERO, NRI_BLEND_FACTOR_ONE, NRI_BLEND_OP_ADD };
                        const nri::ColorBlendEquation covering{ NRI_BLEND_FACTOR_ONE, NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, NRI_BLEND_OP_ADD,
                                                                NRI_BLEND_FACTOR_ONE, NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, NRI_BLEND_OP_ADD };
                        std::vector<ParticleBatch> batches = m_particleBatches;
                        std::stable_sort(batches.begin(), batches.end(), [](const ParticleBatch& a, const ParticleBatch& b) { return a.Distance > b.Distance; });
                        for (const ParticleBatch& batch : batches)
                        {
                            if (!batch.GpuIndirectBuffer && cpuParticlesRef == 0ull)
                                continue;
                            cmd.setColorBlendEquation(0, batch.Settings.Additive ? additive : covering);
                            shaderio::PushConstantParticles push{};
                            push.matrixReference = bufferReadRef(*uniformBuffer);
                            push.particlesReference = batch.GpuIndirectBuffer ? batch.GpuRenderParticlesRef : cpuParticlesRef;
                            push.countersReference = batch.GpuIndirectBuffer ? batch.GpuCountersRef : 0ull;
                            push.firstParticle = batch.First;
                            push.particleCount = batch.Count;
                            push.textureIndex = batch.Settings.TextureSlot;
                            push.flipbookColumns = std::max(batch.Settings.FlipbookColumns, 1u);
                            push.flipbookRows = std::max(batch.Settings.FlipbookRows, 1u);
                            push.flags = (batch.Settings.Lit ? shaderio::PARTICLE_LIT : 0u) | (batch.Settings.Soft ? shaderio::PARTICLE_SOFT : 0u) |
                                         (batch.Settings.Additive ? shaderio::PARTICLE_ADDITIVE : 0u) |
                                         (batch.Settings.Lit && particleShadows ? shaderio::PARTICLE_SHADOW : 0u);
                            push.depthTextureIndex = context.Slot(depth);
                            push.softDistance = batch.Settings.SoftDistance;
                            cmd.pushData(&push, sizeof(push));
                            if (batch.GpuIndirectBuffer)
                                nri::drawMeshTasksIndirect(cmd, *batch.GpuIndirectBuffer, 0, 1, 12u);
                            else
                                nri::drawMeshTasks(cmd, (batch.Count + 31) / 32, 1, 1);
                        }
                        cmd.setColorBlendEnable(0, false);
                    });
            }

            // HDR -> the view's image, with the camera's exposure and tonemapper.
            m_renderGraph.AddPass(kPostNames[index], RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    builder.Read(hdr);
                    if (autoExposure)
                        builder.Read(resources.AutoExposure);
                    builder.ColorTarget(output, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 1.0f });
                    builder.SetRenderArea(extent);
                },
                [this, hdr, autoExposure, unlit, exposureTexture = resources.AutoExposure, uniformBuffer](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_postProcessPipeline);
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthTestEnable(false);
                    cmd.setDepthWriteEnable(false);
                    cmd.setColorBlendEnable(0, false);
                    cmd.setColorWriteMask(0, nri::ColorComponent::All);

                    shaderio::PushConstantPostProcess postPush{};
                    postPush.matrixReference = bufferReadRef(*uniformBuffer);
                    postPush.hdrTextureIndex = context.Slot(hdr);
                    postPush.autoExposureTextureIndex = autoExposure ? context.Slot(exposureTexture) : 0xFFFFFFFF;
                    postPush.debugMode = 0;
                    postPush.tonemapMode = m_tonemapMode;
                    postPush.autoExposureEnabled = autoExposure ? 1u : 0u;
                    postPush.exposureCompensation = unlit ? 0.0f : m_exposureCompensation;
                    postPush.autoExposureMinEV = m_autoExposureMinEV;
                    postPush.autoExposureMaxEV = m_autoExposureMaxEV;
                    // No post effects in the extra views (neutral grading).
                    postPush.bloomTextureIndex = 0xFFFFFFFF;
                    postPush.lutTextureIndex = 0xFFFFFFFF;
                    postPush.saturation = 1.0f;
                    postPush.contrast = 1.0f;
                    cmd.pushData(&postPush, sizeof(shaderio::PushConstantPostProcess));
                    nri::drawMeshTasks(cmd, 1, 1, 1);
                });

            // The selection's outline from this view's entity IDs (the camera's outline shader, pointed at them).
            if ((flags & ExtraViewOutline) && !m_SelectedEntityIDs.empty() && m_outlinePipeline && frameIndex < m_selectedEntityIDBuffers.size())
            {
                m_renderGraph.AddPass(kOutlineNames[index], RGPassFlags::Raster,
                    [&](RGBuilder& builder)
                    {
                        builder.Read(entity);
                        builder.ColorTarget(output, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                        builder.SetRenderArea(extent);
                    },
                    [this, entity, uniformBuffer](RGPassContext& context)
                    {
                        nri::CommandBuffer& cmd = context.Cmd();
                        cmd.setPolygonMode(NRI_POLYGON_MODE_FILL);
                        cmd.setCullMode(NRI_CULL_MODE_NONE);
                        cmd.setDepthTestEnable(false);
                        cmd.setDepthWriteEnable(false);
                        const nri::ColorBlendEquation blendEquation{ NRI_BLEND_FACTOR_SRC_ALPHA, NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, NRI_BLEND_OP_ADD,
                                                                     NRI_BLEND_FACTOR_SRC_ALPHA, NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, NRI_BLEND_OP_ADD };
                        cmd.setColorBlendEnable(0, true);
                        cmd.setColorBlendEquation(0, blendEquation);
                        cmd.setColorWriteMask(0, nri::ColorComponent::All);
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_outlinePipeline);

                        shaderio::PushConstantOutline references{};
                        references.matrixReference = bufferReadRef(*uniformBuffer);
                        references.selectedEntityIDsReference = bufferReadRef(m_selectedEntityIDBuffers[frameIndex]);
                        references.selectedEntityCount = static_cast<uint32_t>(m_SelectedEntityIDs.size());
                        references.selectionMaskTextureIndex = 0xFFFFFFFF;
                        references.entityTextureIndex = context.Slot(entity);
                        cmd.pushData(&references, sizeof(shaderio::PushConstantOutline));
                        nri::drawMeshTasks(cmd, 1, 1, 1);
                        cmd.setColorBlendEnable(0, false);
                    });
            }

            // The 2D overlay's world-space content (lines, sprites, text) and this view's grid, depth tested against its depth.
            // Skipped when ExtraViewNoOverlay is set (e.g. selected Camera PiP preview shows pure scene without gizmos).
            if ((view.Flags & ExtraViewNoOverlay) == 0)
            {
            const std::optional<shaderio::PushConstantGrid> grid = view.HasGrid ? std::optional<shaderio::PushConstantGrid>(view.Grid) : std::nullopt;
            m_renderGraph.AddPass(kOverlayNames[index], RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    if (resources.Light2DShadows.IsValid())
                        builder.Read(resources.Light2DShadows);
                    if (m_frame.mipFeedbackCleared)
                    {
                        builder.Read(resources.MipFeedback);
                        builder.Write(resources.MipFeedback);
                    }
                    builder.ColorTarget(output, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                    builder.ColorTarget(entity, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                    builder.DepthTarget(depth, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                    builder.SetRenderArea(extent);
                },
                [this, uniformBuffer, grid](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    const nri::ColorBlendEquation blendEquation{
                        .srcColorBlendFactor = NRI_BLEND_FACTOR_SRC_ALPHA,
                        .dstColorBlendFactor = NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                        .colorBlendOp = NRI_BLEND_OP_ADD,
                        .srcAlphaBlendFactor = NRI_BLEND_FACTOR_ZERO,
                        .dstAlphaBlendFactor = NRI_BLEND_FACTOR_ONE,
                        .alphaBlendOp = NRI_BLEND_OP_ADD,
                    };
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthTestEnable(true);
                    cmd.setDepthWriteEnable(false);
                    cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                    cmd.setColorBlendEnable(0, true);
                    cmd.setColorBlendEquation(0, blendEquation);
                    cmd.setColorWriteMask(0, nri::ColorComponent::All);
                    cmd.setColorBlendEnable(1, false);
                    cmd.setColorWriteMask(1, nri::ColorComponent::All);

                    m_renderer2D->FlushWorld(cmd, *uniformBuffer, frameIndex, grid ? &*grid : nullptr);
                });
            }

            // Supersampled: each 2 x 2 block of what was drawn averaged into one pixel of the view's image.
            if (supersample)
            {
                const nri::Extent2D viewExtent = view.Size;
                m_renderGraph.AddPass(kResolveNames[index], RGPassFlags::Raster,
                    [&](RGBuilder& builder)
                    {
                        builder.Read(output);
                        builder.ColorTarget(viewImage, NRI_LOAD_OP_DONT_CARE, NRI_STORE_OP_STORE);
                        builder.SetRenderArea(viewExtent);
                    },
                    [this, output, uniformBuffer](RGPassContext& context)
                    {
                        nri::CommandBuffer& cmd = context.Cmd();
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_previewResolvePipeline);
                        cmd.setCullMode(NRI_CULL_MODE_NONE);
                        cmd.setDepthTestEnable(false);
                        cmd.setDepthWriteEnable(false);
                        cmd.setColorBlendEnable(0, false);
                        cmd.setColorWriteMask(0, nri::ColorComponent::All);
                        shaderio::PushConstantPostProcess push{};
                        push.matrixReference = bufferReadRef(*uniformBuffer);
                        push.hdrTextureIndex = context.Slot(output); // (the supersampled image)
                        cmd.pushData(&push, sizeof(shaderio::PushConstantPostProcess));
                        nri::drawMeshTasks(cmd, 1, 1, 1);
                    });
            }
        }
    }
}
