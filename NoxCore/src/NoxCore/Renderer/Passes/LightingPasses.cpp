// Lighting passes: plain path tracer (+ NRD, YCoCg decode) and deferred lighting. Exactly one lighting path runs per
// frame: ReSTIR PT (ReSTIRPasses.cpp), else the plain path tracer, else deferred lighting.
#include "NoxCore/Renderer/Renderer.h"

#include "FrameGraphResources.h"

namespace Nox
{
    // The emissive lights' local grid (EmissiveLightGrid.slang): before the passes that sample them (the path tracer, the
    // screen-probe GI), which read it with the GPU scene (ReadGpuScene).
    void Renderer::addEmissiveLightGridPass()
    {
        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (!m_emissiveGridPipeline || !m_emissiveTrianglesPipeline || !m_emissiveScanPipeline || !resources.EmissiveLightGrid.IsValid() ||
            !resources.EmissiveTriangles.IsValid() || !resources.EmissiveTriangleCdf.IsValid() || uniformData.emissiveGridReference == 0 ||
            uniformData.emissiveTriangleCount == 0)
        {
            m_emissiveGridValid = false;
            return;
        }

        // Cached when only the RT reflections sample it (Raster (All)): built again when the grid's place, the emissive lights or
        // anything in the scene changed (the triangles' records follow the transforms and materials). The path tracer and the
        // screen-probe GI take a new one every frame -- their per-frame candidates are part of how they converge.
        const bool perFrame = m_frame.runPathTracer || m_frame.restirPTActive || m_diffuseGIMode == 3 || m_diffuseGIMode == 1 || m_ddgiEnabled;
        const glm::vec4 key(uniformData.emissiveGridOrigin, uniformData.emissiveLightTotalWeight);
        const bool unchanged = m_emissiveGridValid && !perFrame && key == m_emissiveGridKey &&
                               uniformData.emissiveTriangleCount == m_emissiveGridTriangles && m_frameChangedBounds.empty() &&
                               !m_frameOriginMoved && !m_frameBoundsLost;
        m_emissiveGridKey = key;
        m_emissiveGridTriangles = uniformData.emissiveTriangleCount;
        m_emissiveGridValid = true;
        if (unchanged)
            return;

        // Each emissive triangle's record and power, then their running sum, then the cells' picks -- on the compute queue (async
        // compute: dispatches only), beside the graphics passes until a pass that samples the lights reads them.
        const uint32_t triangleCount = uniformData.emissiveTriangleCount;
        m_renderGraph.AddPass("Emissive Triangles", RGPassFlags::NeverCull | RGPassFlags::AsyncCompute,
            [&](RGBuilder& builder)
            {
                ReadIfValid(builder, resources.SceneTransforms);
                ReadIfValid(builder, resources.SceneRayTracingInstances);
                builder.Write(resources.EmissiveTriangles);
            },
            [this, res = &resources, triangleCount](RGPassContext& context)
            {
                shaderio::PushConstantEmissiveGrid push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.outputReference = context.BufferWriteRef(res->EmissiveTriangles);
                push.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_emissiveTrianglesPipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch((triangleCount + 63) / 64, 1, 1);
            });
        m_renderGraph.AddPass("Emissive Power Sum", RGPassFlags::NeverCull | RGPassFlags::AsyncCompute,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.EmissiveTriangles);
                builder.Write(resources.EmissiveTriangleCdf);
                if (resources.EmissiveEmitterList.IsValid())
                    builder.Write(resources.EmissiveEmitterList);
            },
            [this, res = &resources](RGPassContext& context)
            {
                shaderio::PushConstantEmissiveGrid push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.outputReference = context.BufferWriteRef(res->EmissiveTriangleCdf);
                push.emitterListReference = res->EmissiveEmitterList.IsValid() ? context.BufferWriteRef(res->EmissiveEmitterList) : 0;
                push.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_emissiveScanPipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch(1, 1, 1);
            });

        m_renderGraph.AddPass("Emissive Light Grid", RGPassFlags::NeverCull | RGPassFlags::AsyncCompute,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.EmissiveTriangles);
                builder.Read(resources.EmissiveTriangleCdf);
                builder.Write(resources.EmissiveLightGrid);
            },
            [this, res = &resources](RGPassContext& context)
            {
                shaderio::PushConstantEmissiveGrid push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.outputReference = context.BufferWriteRef(res->EmissiveLightGrid);
                push.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_emissiveGridPipeline);
                cmd.pushData(&push, sizeof(push));
                constexpr uint32_t cellCount = shaderio::EmissiveGridSizeX * shaderio::EmissiveGridSizeY * shaderio::EmissiveGridSizeZ;
                cmd.dispatch((cellCount + 63) / 64, 1, 1);
            });
    }

    void Renderer::addPathTracerPasses()
    {
        FrameGraphState& frame = m_frame;
        // Its ray tracing pipeline, or the same shaders as one compute shader with inline ray queries (Path Tracer Dispatch).
        const bool computePathTracer = m_pathTracerCompute;
        if (frame.restirPTActive || !frame.runPathTracer || !(computePathTracer ? m_pathTracerComputePipeline : m_pathTracerPipeline))
            return;

        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        frame.pathTracerActive = true;

        RGTextureDesc importanceDesc;
        importanceDesc.Size = RGSize::Absolute;
        importanceDesc.Width = importanceDesc.Height = 512;
        importanceDesc.Format = NRI_FORMAT_R32_SFLOAT;
        importanceDesc.Usage = NRI_TEXTURE_USAGE_STORAGE;
        importanceDesc.MipLevels = 10;
        const auto importanceHistory = m_renderGraph.GetHistoryTexture("PT Environment Importance", importanceDesc, 1);
        const RGTexture environmentImportance = importanceHistory.Textures[0];
        if (importanceHistory.WasReset && m_environmentCubemap)
        {
            for (uint32_t mip = 0; mip < 10; ++mip)
            {
                m_renderGraph.AddPass(mip == 0 ? "PT Environment Importance" : "PT Environment Reduce", RGPassFlags::None,
                    [&, mip](RGBuilder& builder)
                    {
                        if (mip > 0) builder.Read(environmentImportance);
                        builder.Write(environmentImportance, RGTextureAccess::StorageWrite);
                    },
                    [this, environmentImportance, mip](RGPassContext& context)
                    {
                        auto& cmd = context.Cmd();
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, mip == 0 ? m_ptEnvironmentBuildPipeline : m_ptEnvironmentReducePipeline);
                        shaderio::PushConstantPTEnvironment pc{};
                        pc.sourceIndex = uniformData.imageHeapIndexOffset + (mip == 0 ? m_environmentCubemap->GetDescriptorIndexSlot() : context.Slot(environmentImportance));
                        pc.outputIndex = context.StorageSlot(environmentImportance, mip);
                        pc.sourceMip = mip == 0 ? 0 : mip - 1;
                        pc.dimension = 512 >> mip;
                        cmd.pushData(&pc, sizeof(pc));
                        if (mip > 0)
                            MipChainSourceBarrier(cmd, context.Texture(environmentImportance), mip - 1, true);
                        cmd.dispatch((pc.dimension + 7) / 8, (pc.dimension + 7) / 8, 1);
                        if (mip > 0)
                            MipChainSourceBarrier(cmd, context.Texture(environmentImportance), mip - 1, false);
                    });
            }
        }

        RGTextureDesc accumulationDesc;
        accumulationDesc.Format = NRI_FORMAT_R16G16B16A16_SFLOAT;
        accumulationDesc.Usage = NRI_TEXTURE_USAGE_STORAGE;
        const RGTextureHistory accumulation = m_renderGraph.GetHistoryTexture("Path Tracer Accumulation", accumulationDesc, 2);
        resources.PathTracerAccum[0] = accumulation.Textures[0];
        resources.PathTracerAccum[1] = accumulation.Textures[1];

        const bool dlssRRActive = m_dlssEnabled && (m_dlssMode != NRI_UPSCALER_MODE_OFF) &&
            m_dlssRayReconstructionEnabled && isDLSSRayReconstructionSupported() && m_rrGuidesPipeline;
        const bool dlssActive = m_dlssEnabled && (m_dlssMode != NRI_UPSCALER_MODE_OFF) && isDLSSSupported();
        // NRD denoises the path tracer's output this frame: it is packed for it (and decoded after), plain without it.
        const bool nrdPTActive = m_nrdPTDenoiser != Nox::NRDDiffuseDenoiser::Off && isNRDInitialized();
        frame.pathTracerCameraMoved = (uniformData.view != m_pathTracerPrevView);

        // With DLSS-RR or NRD denoising 1-SPP per frame via motion vectors, our own progressive accumulation would double
        // up on temporal blending: accumulate only when neither handles it, the camera is static and the accumulation
        // textures still hold last frame's result.
        frame.pathTracerAccumulate = m_pathTracingAccumulation && (m_debugMode != 18) && !dlssRRActive && !nrdPTActive;
        if (frame.pathTracerCameraMoved || !frame.pathTracerAccumulate || accumulation.WasReset)
            m_pathTracerSampleCount = 0;
        m_pathTracerPrevView = uniformData.view;
        m_pathTracerSampleCount++;

        frame.pathTracerWriteIndex = m_pathTracerSampleCount % 2;
        frame.pathTracerReadIndex = 1 - frame.pathTracerWriteIndex;
        const uint32_t writeIndex = frame.pathTracerWriteIndex;
        const uint32_t readIndex = frame.pathTracerReadIndex;

        // The air in front of what the camera rays hit (the path tracer fogs each sample with it, as deferred lighting does).
        const RGTexture aerialPerspective = addAerialPerspectivePass();
        resources.AerialPerspective = aerialPerspective;

        m_renderGraph.PushGroup("Path Tracer");

        m_renderGraph.AddPass("Path Trace", computePathTracer ? RGPassFlags::None : RGPassFlags::RayTracing,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.PathTracerAccum[readIndex]);
                if (aerialPerspective.IsValid())
                    builder.Read(aerialPerspective);
                if (m_environmentCubemap) builder.Read(environmentImportance);
                ReadIfValid(builder, resources.TLAS);
                ReadGpuScene(builder, resources);
                if (resources.AutoExposureAdapted.IsValid() && !resources.AutoExposureAdaptedReset)
                    builder.Read(resources.AutoExposureAdapted); // last frame's (a reset texture is written only later this frame)
                // The path tracer asks for the mips it samples (texture streaming feedback, PathTracerHit.slang).
                if (resources.MipFeedback.IsValid())
                {
                    builder.Read(resources.MipFeedback);
                    builder.Write(resources.MipFeedback);
                }
                // Optional RTXDI primary-surface lighting (RTXPT-style hybrid).
                if (frame.restirGIAdded)
                    builder.Read(resources.ReSTIRGIRaw);
                if (frame.nrdGIAdded)
                    builder.Read(resources.ReSTIRGIDenoised);
                if (frame.restirDIAdded)
                {
                    builder.Read(resources.ReSTIRDIDiffuse);
                    builder.Read(resources.ReSTIRDISpecular);
                }
                if (frame.nrdDIAdded)
                {
                    builder.Read(resources.ReSTIRDIDiffuseDenoised);
                    builder.Read(resources.ReSTIRDISpecularDenoised);
                }
                // The G-buffer surface the NRD signals are de-modulated by.
                builder.Read(resources.Depth);
                builder.Read(resources.GBufferAlbedo);
                builder.Read(resources.GBufferNormal);
                builder.Read(resources.GBufferMaterial);

                builder.Write(resources.PathTracerAccum[writeIndex], RGTextureAccess::StorageWrite);
                builder.Write(resources.PathTracerDiffuse, RGTextureAccess::StorageWrite);
                builder.Write(resources.PathTracerSpecular, RGTextureAccess::StorageWrite);
                if (dlssRRActive)
                {
                    builder.Write(resources.RRDiffuseAlbedo, RGTextureAccess::StorageWrite);
                    builder.Write(resources.RRSpecularAlbedo, RGTextureAccess::StorageWrite);
                    builder.Write(resources.RRNormalRoughness, RGTextureAccess::StorageWrite);
                    builder.Write(resources.RRPathDepth, RGTextureAccess::StorageWrite);
                    builder.Write(resources.RRPathMotionVectors, RGTextureAccess::StorageWrite);
                    builder.Write(resources.RRSpecularMotionVectors, RGTextureAccess::StorageWrite);
                    builder.Write(resources.RRSpecularHitDistance, RGTextureAccess::StorageWrite);
                }
            },
            [this, res = &resources, readIndex, writeIndex, nrdPTActive, dlssRRActive, dlssActive, environmentImportance, computePathTracer](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                const float rw = static_cast<float>(m_frame.renderExtent.width);
                const float rh = static_cast<float>(m_frame.renderExtent.height);

                if (computePathTracer)
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_pathTracerComputePipeline);
                else
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_RAY_TRACING, m_pathTracerPipeline);

                    shaderio::PushConstantPathTracer ptPush{};
                ptPush.invViewProj = uniformData.invViewProj;
                ptPush.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                ptPush.viewportSize = glm::vec2(rw, rh);
                ptPush.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                // RTXPT applies its Balanced preset on startup (18 total, 2 diffuse); Max Bounces in the Renderer Settings.
                ptPush.maxBounces = std::max(m_pathTracerMaxBounces, 1u);
                ptPush.maxDiffuseBounces = 2;
                // RTXPT realtime default: 0.10 * sqrt(pre-exposed middle gray) * 1000; the shaders multiply in the square root of
                // the luminance this frame's exposure maps to middle grey (scene_exposure: last frame's adapted average).
                ptPush.fireflyFilterThreshold = 0.10f * 1000.0f;
                ptPush.autoExposureTextureIndex = res->AutoExposureAdapted.IsValid() && !res->AutoExposureAdaptedReset
                                                      ? context.Slot(res->AutoExposureAdapted) : 0xFFFFFFFF;
                ptPush.exposureCompensation = m_exposureCompensation;
                ptPush.autoExposureMinEV = m_autoExposureMinEV;
                ptPush.autoExposureMaxEV = m_autoExposureMaxEV;
                ptPush.environmentImportanceIndex = m_environmentCubemap ? context.Slot(environmentImportance) : 0xFFFFFFFF;
                ptPush.accumulationTextureIndex = context.Slot(res->PathTracerAccum[readIndex]);
                ptPush.sampleCount = m_frame.pathTracerAccumulate ? m_pathTracerSampleCount : 1;
                ptPush.debugMode = m_frame.pathTracerAccumulate ? 19 : 18;
                ptPush.skyboxTextureIndex = m_environmentCubemap ? m_environmentCubemap->GetDescriptorIndexSlot() : 0xFFFFFFFF;
                ptPush.denoiserMode = nrdPTActive ? static_cast<uint32_t>(m_nrdPTDenoiser) : 0u;
                // resolveFrameUniforms binds the denoised GI/DI results when their NRD passes run.
                ptPush.restirGIDiffuseTextureIndex = uniformData.restirGIDiffuseTextureIndex;
                ptPush.restirGIDenoiserMode = m_frame.nrdGIAdded ? static_cast<uint32_t>(m_nrdGIDenoiser) : 0u;
                ptPush.restirDIDiffuseTextureIndex = uniformData.restirDIDiffuseTextureIndex;
                ptPush.restirDISpecularTextureIndex = uniformData.restirDISpecularTextureIndex;
                ptPush.restirDIDenoiserMode = m_frame.nrdDIAdded ? static_cast<uint32_t>(m_nrdDIDenoiser) : 0u;
                ptPush.depthTextureIndex = context.Slot(res->Depth);
                ptPush.gbufferAlbedoIndex = context.Slot(res->GBufferAlbedo);
                ptPush.gbufferNormalIndex = context.Slot(res->GBufferNormal);
                ptPush.gbufferMaterialIndex = context.Slot(res->GBufferMaterial);

                ptPush.outputAccumIndex = context.StorageSlot(res->PathTracerAccum[writeIndex]);
                ptPush.outputDiffuseIndex = context.StorageSlot(res->PathTracerDiffuse);
                ptPush.outputSpecularIndex = context.StorageSlot(res->PathTracerSpecular);
                ptPush.rrDiffuseAlbedoStorageIndex = dlssRRActive ? context.StorageSlot(res->RRDiffuseAlbedo) : 0xFFFFFFFF;
                ptPush.rrSpecularAlbedoStorageIndex = dlssRRActive ? context.StorageSlot(res->RRSpecularAlbedo) : 0xFFFFFFFF;
                ptPush.rrNormalRoughnessStorageIndex = dlssRRActive ? context.StorageSlot(res->RRNormalRoughness) : 0xFFFFFFFF;
                ptPush.rrDepthStorageIndex = dlssRRActive ? context.StorageSlot(res->RRPathDepth) : 0xFFFFFFFF;
                ptPush.rrMotionStorageIndex = dlssRRActive ? context.StorageSlot(res->RRPathMotionVectors) : 0xFFFFFFFF;
                ptPush.rrSpecularMotionStorageIndex = dlssRRActive ? context.StorageSlot(res->RRSpecularMotionVectors) : 0xFFFFFFFF;
                ptPush.rrSpecularHitDistanceStorageIndex = dlssRRActive ? context.StorageSlot(res->RRSpecularHitDistance) : 0xFFFFFFFF;
                // RTXPT uses a small stochastic camera-ray offset with RR, no undisclosed offset with DLSS-SR.
                ptPush.cameraRayJitterScale = dlssRRActive ? 0.1f : (dlssActive ? 0.0f : 1.0f);
                // Light Samples: full NEE samples per vertex, each resampled from 5 candidates; 0 turns light sampling off.
                ptPush.neeCandidateSamples = m_pathTracerLightSamples > 0 ? 5u : 0u;
                ptPush.neeFullSamples = m_pathTracerLightSamples;
                ptPush.environmentDiffuseMip = 2;
                cmd.pushData(&ptPush, sizeof(shaderio::PushConstantPathTracer));

                if (computePathTracer)
                {
                    // PathTracerCompute.slang: 8 x 8 pixels per group (its threads past the render extent return at once).
                    cmd.dispatch((m_frame.renderExtent.width + 7) / 8, (m_frame.renderExtent.height + 7) / 8, 1);
                    return;
                }
                nriCmdTraceRays(
                    cmd.handle(),
                    &m_pathTracerSBTState.rayGen,
                    &m_pathTracerSBTState.miss,
                    &m_pathTracerSBTState.hitGroups,
                    &m_pathTracerSBTState.callable,
                    m_frame.renderExtent.width,
                    m_frame.renderExtent.height,
                    1
                );

            });

        // NRD path tracer denoising (fallback for hardware/preference without DLSS-RR).
        if (nrdPTActive)
        {
            frame.ptNRDAdded = true;

            m_renderGraph.AddPass("NRD PT", RGPassFlags::OwnCommandBuffer,
                [&](RGBuilder& builder)
                {
                    builder.Read(resources.PathTracerDiffuse);
                    builder.Read(resources.PathTracerSpecular);
                    builder.Read(resources.GBufferVelocity);
                    builder.Read(resources.NRDNormalRoughness);
                    builder.Read(resources.ViewZ);
                    builder.Write(resources.PathTracerDiffuseDenoised);
                    builder.Write(resources.PathTracerSpecularDenoised);
                    builder.RecordExclusive("NRD");
                },
                [this, res = &resources](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    evaluateNRDDiffuseSpecular(
                        cmd, m_nrdPTDenoiser,
                        context.Texture(res->PathTracerDiffuse),
                        context.Texture(res->PathTracerSpecular),
                        context.Texture(res->GBufferVelocity),
                        context.Texture(res->NRDNormalRoughness),
                        context.Texture(res->ViewZ),
                        context.Texture(res->PathTracerDiffuseDenoised),
                        context.Texture(res->PathTracerSpecularDenoised),
                        glm::vec2(1.0f, 1.0f),
                        static_cast<uint32_t>(m_sceneFrameCounter),
                        m_isFirstFrame || m_frame.resetNRD || m_frame.pathTracerCameraMoved);
                    cmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap);
                });

            // The pixel back from its denoised signals: primary emission + diffuse / specular modulated by the G-buffer surface.
            if (m_ptCompositePipeline)
            {
                m_renderGraph.AddPass("PT Composite", RGPassFlags::None,
                    [&](RGBuilder& builder)
                    {
                        builder.Read(resources.PathTracerAccum[writeIndex]);
                        builder.Read(resources.PathTracerDiffuseDenoised);
                        builder.Read(resources.PathTracerSpecularDenoised);
                        builder.Read(resources.Depth);
                        builder.Read(resources.GBufferAlbedo);
                        builder.Read(resources.GBufferNormal);
                        builder.Read(resources.GBufferMaterial);
                        builder.Write(resources.PathTracerDenoised, RGTextureAccess::StorageWrite);
                    },
                    [this, res = &resources, writeIndex](RGPassContext& context)
                    {
                        shaderio::PushConstantPTComposite push{};
                        push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                        push.emissionTextureIndex = context.Slot(res->PathTracerAccum[writeIndex]);
                        push.diffuseTextureIndex = context.Slot(res->PathTracerDiffuseDenoised);
                        push.specularTextureIndex = context.Slot(res->PathTracerSpecularDenoised);
                        push.depthTextureIndex = context.Slot(res->Depth);
                        push.gbufferAlbedoIndex = context.Slot(res->GBufferAlbedo);
                        push.gbufferNormalIndex = context.Slot(res->GBufferNormal);
                        push.gbufferMaterialIndex = context.Slot(res->GBufferMaterial);
                        push.outputStorageIndex = context.StorageSlot(res->PathTracerDenoised);
                        push.denoiserMode = static_cast<uint32_t>(m_nrdPTDenoiser);
                        push.width = m_frame.renderExtent.width;
                        push.height = m_frame.renderExtent.height;

                        nri::CommandBuffer& cmd = context.Cmd();
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_ptCompositePipeline);
                        cmd.pushData(&push, sizeof(push));
                        cmd.dispatch((push.width + 7) / 8, (push.height + 7) / 8, 1);
                    });
            }
        }

        m_renderGraph.PopGroup();
    }

    // Shared by SSAO and RTAO: both write their raw, noisy occlusion into resources.SSAORaw (only one of them ever
    // runs in a frame -- see the mutual-exclusion checks in addSSAOPass/addRTAOPass), and this denoises it into
    // resources.SSAO the same way regardless of which one produced it. DeferredLighting.slang only ever reads the
    // final, blurred result, so neither it nor this pass cares which occlusion technique is actually active.
    void Renderer::addOcclusionBlurPass()
    {
        if (!m_frame.occlusionRawAdded || !m_ssaoBlurPipeline)
            return;

        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const FrameGraphState& frame = m_frame;
        m_frame.ssaoAdded = true;

        // With Half-Resolution Effects the filter works on the traced pixels alone; what reads the result finds its place between them by
        // depth (ShaderHelpers.slang, half_resolution_uv).
        const RGTexture depthOfTraced = frame.occlusionStep > 1 ? tracedDepth() : RGTexture{};
        const auto filtered = TracedExtent(frame.renderExtent, frame.occlusionStep);
        RGTextureDesc desc;
        desc.Size = RGSize::Absolute;
        desc.Width = filtered.width;
        desc.Height = filtered.height;
        desc.Format = NRI_FORMAT_R16_SFLOAT;
        resources.SSAO = m_renderGraph.CreateTexture("SSAO", desc);
        m_renderGraph.AddPass("Occlusion Blur", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.SSAORaw);
                if (depthOfTraced.IsValid())
                    builder.Read(depthOfTraced);
                builder.Read(resources.Depth);
                builder.ColorTarget(resources.SSAO, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 1.0f, 0.0f, 0.0f, 0.0f });
                builder.SetRenderArea(filtered);
            },
            [this, res = &resources, depthOfTraced](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                const FrameGraphState& frame = m_frame;
                const float rw = static_cast<float>(frame.renderExtent.width);
                const float rh = static_cast<float>(frame.renderExtent.height);

                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_ssaoBlurPipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::R);

                shaderio::PushConstantSSAOBlur blurPush{};
                blurPush.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                blurPush.ssaoTextureIndex = context.Slot(res->SSAORaw);
                blurPush.depthTextureIndex = context.Slot(res->Depth);
                blurPush.viewportSize = glm::vec2(rw, rh);
                blurPush.traceStep = m_frame.occlusionStep;
                blurPush.tracedDepthTextureIndex = depthOfTraced.IsValid() ? context.Slot(depthOfTraced) : 0xFFFFFFFF;
                cmd.pushData(&blurPush, sizeof(shaderio::PushConstantSSAOBlur));

                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
    }

    // With the screen-probe GI this frame, SSAO / RTAO are only its short-range AO (Unreal's Lumen short-range AO; Lumen does not
    // apply SSAO): within the probe spacing at each pixel (shaderIO.h ambient_occlusion_radius). The probes trace the occlusion
    // past it, and the full radius on top counted every cavity twice. DDGI's probes see no detail below their meters of spacing,
    // nor the irradiance cubemap any: the whole radius stays for them.
    float Renderer::ambientOcclusionShortRangePixels() const
    {
        return m_frame.screenProbeGIAdded ? static_cast<float>(std::clamp(m_screenProbeTileSize, 4u, 64u)) : 0.0f;
    }

    void Renderer::addSSAOPass()
    {
        // Mutually exclusive with RTAO: both only ever produce resources.SSAORaw, never together (see the comment on
        // m_ssaoEnabled in Renderer.h).
        if (m_frame.runPathTracer || !m_ssaoEnabled || m_rtaoEnabled ||
            !m_ssaoPipeline || !m_ssaoBlurPipeline || !m_ssaoKernelBuffer)
            return;

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const FrameGraphState& frame = m_frame;

        // GTAO (RS3): horizon-based, into the same raw target (the blur and the lighting take it as they take SSAO's).
        if (m_ssaoMethod == SSAOMethod::GTAO && m_gtaoPipeline)
        {
            m_frame.occlusionRawAdded = true;
            m_frame.occlusionStep = m_halfResolutionEffects ? 2u : 1u;
            const RGTexture depthOfTraced = tracedDepth();
            m_renderGraph.AddPass("GTAO", RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    builder.Read(resources.GBufferNormal);
                    builder.Read(resources.Depth);
                    if (depthOfTraced.IsValid())
                        builder.Read(depthOfTraced);
                    builder.ColorTarget(resources.SSAORaw, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 1.0f, 0.0f, 0.0f, 0.0f });
                    builder.SetRenderArea(TracedExtent(frame.renderExtent, frame.occlusionStep));
                },
                [this, res = &resources, depthOfTraced](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_gtaoPipeline);
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthTestEnable(false);
                    cmd.setDepthWriteEnable(false);
                    cmd.setColorBlendEnable(0, false);
                    cmd.setColorWriteMask(0, nri::ColorComponent::R);

                    shaderio::PushConstantGTAO push{};
                    push.invViewProj = uniformData.invViewProj;
                    push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                    push.depthTextureIndex = context.Slot(res->Depth);
                    push.normalTextureIndex = context.Slot(res->GBufferNormal);
                    push.sliceCount = m_gtaoSlices;
                    push.stepsPerSide = m_gtaoSteps;
                    push.radius = getSSAORadius();
                    push.power = m_ssaoPower;
                    push.viewportSize = glm::vec2(static_cast<float>(m_frame.renderExtent.width), static_cast<float>(m_frame.renderExtent.height));
                    push.shortRangePixels = ambientOcclusionShortRangePixels();
                    push.traceStep = m_frame.occlusionStep;
                    push.tracedDepthTextureIndex = depthOfTraced.IsValid() ? context.Slot(depthOfTraced) : 0xFFFFFFFF;
                    push.tracedDepthLevels = depthOfTraced.IsValid() ? TracedDepthLevels(TracedExtent(m_frame.renderExtent, 2)) : 0;
                    push.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                    cmd.pushData(&push, sizeof(push));
                    nri::drawMeshTasks(cmd, 1, 1, 1);
                });
            return;
        }

        m_frame.occlusionRawAdded = true;
        m_renderGraph.AddPass("SSAO", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.GBufferNormal);
                builder.Read(resources.Depth);
                builder.Read(resources.SSAOKernel);
                builder.ColorTarget(resources.SSAORaw, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 1.0f, 0.0f, 0.0f, 0.0f });
                builder.SetRenderArea(frame.renderExtent);
            },
            [this, res = &resources](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                const FrameGraphState& frame = m_frame;
                const float rw = static_cast<float>(frame.renderExtent.width);
                const float rh = static_cast<float>(frame.renderExtent.height);

                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_ssaoPipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::R);

                shaderio::PushConstantSSAO ssaoPush{};
                ssaoPush.invViewProj = uniformData.invViewProj;
                ssaoPush.view = uniformData.view;
                ssaoPush.proj = uniformData.proj;
                ssaoPush.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                ssaoPush.kernelReference = bufferReadRef(context.Buffer(res->SSAOKernel));
                ssaoPush.depthTextureIndex = context.Slot(res->Depth);
                ssaoPush.normalTextureIndex = context.Slot(res->GBufferNormal);
                ssaoPush.kernelSize = static_cast<uint32_t>(m_ssaoKernelSize);
                ssaoPush.radius = getSSAORadius();
                ssaoPush.bias = WorldUnits::FromMeters(m_ssaoBiasMeters);
                ssaoPush.power = m_ssaoPower;
                ssaoPush.viewportSize = glm::vec2(rw, rh);
                ssaoPush.shortRangePixels = ambientOcclusionShortRangePixels();
                cmd.pushData(&ssaoPush, sizeof(shaderio::PushConstantSSAO));

                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
    }

    void Renderer::addRTAOPass()
    {
        // RTAO requires the hybrid RT scene and the shared blur pass. Its shader
        // handles an empty TLAS by returning unoccluded pixels.
        if (m_frame.runPathTracer || !m_rayTracingEnabled || !m_rtaoEnabled || m_ssaoEnabled ||
            !m_rtaoPipeline || !m_ssaoBlurPipeline || !m_ssaoKernelBuffer)
            return;

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const FrameGraphState& frame = m_frame;
        m_frame.occlusionRawAdded = true;

        // At a lower ray tracing resolution the rays go into a reduced target, brought back below.
        const bool reduced = uniformData.rtSubsample > 1 && m_rtUpsamplePipelines[2];
        const RGTexture traceTarget = reduced ? createReducedRTTarget("RTAO (Reduced)", NRI_FORMAT_R16_SFLOAT) : resources.SSAORaw;
        const nri::Extent2D traceExtent = reduced ? reducedRTExtent() : frame.renderExtent;

        m_renderGraph.AddPass("RTAO", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.GBufferNormal);
                builder.Read(resources.Depth);
                builder.Read(resources.SSAOKernel);
                // Ray queries read an acceleration structure, not ordinary shader
                // storage. Make the TLAS build visible to fragment traversal.
                if (resources.TLAS.IsValid())
                    builder.Read(resources.TLAS, RGBufferAccess::AccelerationStructureRead);
                ReadGpuScene(builder, resources);
                builder.ColorTarget(traceTarget, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 1.0f, 0.0f, 0.0f, 0.0f });
                builder.SetRenderArea(traceExtent);
            },
            [this, res = &resources](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                const FrameGraphState& frame = m_frame;
                const float rw = static_cast<float>(frame.renderExtent.width);
                const float rh = static_cast<float>(frame.renderExtent.height);

                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_rtaoPipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::R);

                shaderio::PushConstantRTAO rtaoPush{};
                rtaoPush.invViewProj = uniformData.invViewProj;
                rtaoPush.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                rtaoPush.kernelReference = bufferReadRef(context.Buffer(res->SSAOKernel));
                rtaoPush.depthTextureIndex = context.Slot(res->Depth);
                rtaoPush.normalTextureIndex = context.Slot(res->GBufferNormal);
                // 4 rays a pixel (the blur after it and the per-pixel rotation do the rest). It used SSAO's kernel size, 16 rays a
                // pixel: ~8 ms of a frame for ambient occlusion alone.
                rtaoPush.kernelSize = static_cast<uint32_t>(std::clamp(m_ssaoKernelSize, 1, RTAORaysPerPixel));
                rtaoPush.radius = getSSAORadius();
                rtaoPush.power = m_ssaoPower;
                rtaoPush.viewportSize = glm::vec2(rw, rh);
                rtaoPush.shortRangePixels = ambientOcclusionShortRangePixels();
                cmd.pushData(&rtaoPush, sizeof(shaderio::PushConstantRTAO));

                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
        if (reduced)
            addRTUpsamplePass("RTAO Upsample", traceTarget, resources.SSAORaw, &m_rtUpsamplePipelines[2], 0);
    }

    void Renderer::addDeferredLightingPass()
    {
        if (m_frame.restirPTActive || m_frame.pathTracerActive || !m_deferredLightingPipeline)
            return;

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const FrameGraphState& frame = m_frame;
        m_frame.deferredLightingAdded = true;
        // Over a procedural sky: the haze between the camera and the lit scene (only when deferred lighting runs); the forward
        // passes after it read it too (HeightFog.slang sceneFogTerms, through the uniforms).
        const RGTexture aerialPerspective = addAerialPerspectivePass();
        m_renderGraph.GetBlackboard().Get<FrameGraphResources>().AerialPerspective = aerialPerspective;
        const float aerialKmPerUnit = WorldUnits::ToMeters(1.0f) / 1000.0f * glm::max(m_proceduralSky.AerialPerspectiveScale, 0.0f);

        // What the deferred lighting reads and its push constants: the pass below, and the Custom Lit pass after it (the same shader
        // compiled with the project's Material Shaders, CustomLit.slang) on the pixels it leaves.
        auto declareReads = [this, &resources, &frame, aerialPerspective](RGBuilder& builder)
        {
            builder.Read(resources.Visibility);
            builder.Read(resources.GBufferAlbedo);
            builder.Read(resources.GBufferNormal);
            builder.Read(resources.GBufferMaterial);
            builder.Read(resources.GBufferEmission);
            builder.Read(resources.GBufferLobes);    // the lobes (gbuffer_load_lobes, through the uniforms)
            builder.Read(resources.GBufferSpecular);
            builder.Read(resources.Depth);
            if (frame.gbufferVelocityWritten && m_debugMode == 15)
                builder.Read(resources.GBufferVelocity);
            // Entity ID debug view (through the uniforms).
            builder.Read(resources.Entity);
            // Only the outputs of features that run this frame.
            if (frame.rtShadowsAdded || frame.shadowMapsAdded)
                builder.Read(resources.RawShadowMask);
            if (frame.ssrAdded)
                builder.Read(resources.SSR);
            if (frame.ssgiAdded)
                builder.Read(resources.SSGI);
            if (resources.LightProbes[0].IsValid())
            {
                for (const RGTexture probes : resources.LightProbes)
                    builder.Read(probes);
            }
            ReadIfValid(builder, resources.LampShadows);
            // Local lights' shadow maps (ShadowMaps.slang, through the uniforms).
            if (resources.LocalShadowAtlas.IsValid())
                builder.Read(resources.LocalShadowAtlas);
            if (frame.nrdShadowsAdded)
                builder.Read(resources.DenoisedShadowMask);
            if (frame.rtReflectionsAdded)
                builder.Read(resources.RawReflection);
            if (frame.nrdReflectionsAdded)
                builder.Read(resources.DenoisedReflection);
            if (frame.restirGIAdded)
                builder.Read(resources.ReSTIRGIRaw);
            if (frame.nrdGIAdded)
                builder.Read(resources.ReSTIRGIDenoised);
            if (frame.restirDIAdded)
            {
                builder.Read(resources.ReSTIRDIDiffuse);
                builder.Read(resources.ReSTIRDISpecular);
            }
            if (frame.nrdDIAdded)
            {
                builder.Read(resources.ReSTIRDIDiffuseDenoised);
                builder.Read(resources.ReSTIRDISpecularDenoised);
            }
            if (frame.ddgiAdded)
            {
                ReadDDGI(builder, resources, frame.ddgiWriteIndex);
            }
            if (frame.screenProbeGIAdded)
                builder.Read(resources.ScreenProbeGI[frame.screenProbeGIWriteIndex]);
            if (frame.ssaoAdded)
                builder.Read(resources.SSAO);
            ReadIfValid(builder, resources.TracedDepth); // where the half-resolution effects' results are found
            ReadIfValid(builder, resources.TLAS);
            ReadGpuScene(builder, resources);
            if (aerialPerspective.IsValid())
                builder.Read(aerialPerspective);
        };
        auto makePush = [this, res = &resources, aerialPerspective, aerialKmPerUnit](RGPassContext& context)
        {
            const FrameGraphState& frame = m_frame;
            const float rw = static_cast<float>(frame.renderExtent.width);
            const float rh = static_cast<float>(frame.renderExtent.height);
            glm::mat4 viewProj = uniformData.proj * uniformData.view;
            shaderio::PushConstantDeferredLighting lightingPush{};
            lightingPush.invViewProj = uniformData.invViewProj;
            lightingPush.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
            lightingPush.visibilityTextureIndex = context.Slot(res->Visibility);
            lightingPush.gbufferAlbedoIndex = context.Slot(res->GBufferAlbedo);
            lightingPush.gbufferNormalIndex = context.Slot(res->GBufferNormal);
            lightingPush.gbufferMaterialIndex = context.Slot(res->GBufferMaterial);
            lightingPush.gbufferEmissionIndex = context.Slot(res->GBufferEmission);
            lightingPush.depthTextureIndex = context.Slot(res->Depth);
            lightingPush.viewportSize = glm::vec2(rw, rh);
            lightingPush.debugMode = m_debugMode;
            lightingPush.gbufferVelocityIndex = frame.gbufferVelocityWritten && m_debugMode == 15
                ? context.Slot(res->GBufferVelocity)
                : 0xFFFFFFFF;
            lightingPush.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
            // The denoised shadow mask / reflection is bound only when its NRD pass ran this frame (it runs only
            // together with its RT pass, e.g. not when the master hybrid RT toggle is off); otherwise the raw result.
            // Only report REBLUR/RELAX when the denoised texture is actually bound: the raw fallback is plain linear
            // RGB, and reporting the denoiser would make the shader wrongly YCoCg-decode it.
            lightingPush.shadowMaskTextureIndex = frame.nrdShadowsAdded
                ? context.Slot(res->DenoisedShadowMask)
                : ((frame.rtShadowsAdded || frame.shadowMapsAdded) ? context.Slot(res->RawShadowMask) : 0);
            const uint32_t nrdShadowBit = frame.nrdShadowsAdded ? 1 : 0;
            const uint32_t nrdReflMode = frame.nrdReflectionsAdded ? static_cast<uint32_t>(m_nrdReflectionDenoiser) : 0;
            lightingPush.nrdShadowsEnabled = nrdShadowBit | (nrdReflMode << 1);
            lightingPush.reflectionTextureIndex = frame.nrdReflectionsAdded
                ? context.Slot(res->DenoisedReflection)
                : (frame.rtReflectionsAdded ? context.Slot(res->RawReflection) : 0);
            lightingPush.diffuseGIMode = uniformData.diffuseGIMode;
            lightingPush.restirGIDiffuseTextureIndex = uniformData.restirGIDiffuseTextureIndex;
            // The denoiser mode only when the denoised texture is bound (the raw result is plain linear color).
            lightingPush.restirGIDenoiserMode = frame.nrdGIAdded ? static_cast<uint32_t>(m_nrdGIDenoiser) : 0;
            lightingPush.directLightingMode = uniformData.directLightingMode;
            lightingPush.restirDIDiffuseTextureIndex = uniformData.restirDIDiffuseTextureIndex;
            lightingPush.restirDISpecularTextureIndex = uniformData.restirDISpecularTextureIndex;
            lightingPush.restirDIDenoiserMode = frame.nrdDIAdded ? static_cast<uint32_t>(m_nrdDIDenoiser) : 0;
            lightingPush.ssaoTextureIndex = frame.ssaoAdded ? context.Slot(res->SSAO) : 0xFFFFFFFF;
            lightingPush.aerialPerspectiveTextureIndex = aerialPerspective.IsValid() ? context.Slot(aerialPerspective) : 0xFFFFFFFF;
            lightingPush.aerialPerspectiveKmPerUnit = aerialKmPerUnit;
            lightingPush.screenProbeGITextureIndex = frame.screenProbeGIAdded ? context.Slot(res->ScreenProbeGI[frame.screenProbeGIWriteIndex])
                                                                              : 0xFFFFFFFF;
            lightingPush.ssrTextureIndex = frame.ssrAdded ? context.Slot(res->SSR) : 0xFFFFFFFF;
            lightingPush.ssgiTextureIndex = frame.ssgiAdded ? context.Slot(res->SSGI) : 0xFFFFFFFF;
            const bool lightProbes = res->LightProbes[0].IsValid();
            const auto probeSlot = [&](size_t target) { return lightProbes ? context.Slot(res->LightProbes[target]) : 0xFFFFFFFF; };
            lightingPush.lightProbeRedIndex = probeSlot(0);
            lightingPush.lightProbeGreenIndex = probeSlot(1);
            lightingPush.lightProbeBlueIndex = probeSlot(2);
            lightingPush.lightProbeSkyIndex = probeSlot(3);
            lightingPush.lightProbeWeightIndex = probeSlot(4);
            lightingPush.lampShadowsIndex = res->LampShadows.IsValid() ? context.Slot(res->LampShadows) : 0xFFFFFFFF;
            return lightingPush;
        };

        // Which shaders a frame needs: decided once for both ways below.
        const auto needsRays = [this] { return uniformData.enableRTShadows != 0 && uniformData.tlasDeviceAddress != 0; };
        const auto needsDDGI = [this] { return m_debugMode != 0 || uniformData.diffuseGIMode == 1 || uniformData.enableDDGI != 0; };
        // Nothing in the frame that only some scenes have: the shader without that code (its registers cost every pixel).
        const auto rareInputs = [this](const shaderio::PushConstantDeferredLighting& push)
        {
            return uniformData.waterEnabled != 0 || uniformData.voxelWorldReference != 0 || uniformData.cloudShadowTextureIndex != 0xFFFFFFFF ||
                   push.aerialPerspectiveTextureIndex != 0xFFFFFFFF || uniformData.enableRTReflections != 0 || push.diffuseGIMode == 2 ||
                   push.diffuseGIMode == 3;
        };

        // Variable Rate Lighting: the pixels sorted by how many neighbours can share their light, then lit from that list.
        const bool variableRate = m_variableRateLighting && !needsRays() && !needsDDGI() && m_lightingRateClearPipeline && m_lightingRateSortPipeline &&
                                  std::ranges::all_of(m_variableRateLightingPipelines, [](const nri::Pipeline& pipeline) { return static_cast<bool>(pipeline); });
        if (variableRate)
        {
            const uint32_t width = frame.renderExtent.width, height = frame.renderExtent.height;
            const RGBuffer pixels = m_renderGraph.CreateBuffer("Lighting Pixels", { sizeof(uint32_t) * (1ull + uint64_t(width) * height), NRI_BUFFER_USAGE_STORAGE });
            const RGBuffer arguments = m_renderGraph.CreateBuffer("Lighting Dispatch", { sizeof(uint32_t) * 4, NRI_BUFFER_USAGE_INDIRECT });
            const auto ratePush = [this, res = &resources, pixels, arguments, width, height](RGPassContext& context)
            {
                shaderio::PushConstantLightingRate push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.pixelsReference = context.BufferWriteRef(pixels);
                push.argumentsReference = context.BufferWriteRef(arguments);
                push.width = width;
                push.height = height;
                return push;
            };
            m_renderGraph.AddPass("Lighting Rate Clear", RGPassFlags::None,
                [&](RGBuilder& builder)
                {
                    builder.Write(pixels);
                    builder.Write(arguments);
                },
                [this, ratePush](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_lightingRateClearPipeline);
                    const shaderio::PushConstantLightingRate push = ratePush(context);
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch(1, 1, 1);
                });
            m_renderGraph.AddPass("Lighting Rate", RGPassFlags::None,
                [&](RGBuilder& builder)
                {
                    builder.Read(resources.Depth);
                    builder.Read(resources.GBufferNormal);
                    builder.Read(resources.GBufferMaterial);
                    builder.Read(resources.GBufferAlbedo);
                    ReadIfValid(builder, resources.LampShadows);
                    if (frame.shadowMapsAdded)
                        builder.Read(resources.RawShadowMask);
                    builder.Write(pixels);
                    builder.Write(arguments);
                    builder.Write(resources.HDRScene, RGTextureAccess::StorageWrite);
                },
                [this, ratePush, res = &resources, width, height](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_lightingRateSortPipeline);
                    shaderio::PushConstantLightingRate push = ratePush(context);
                    push.depthTextureIndex = context.Slot(res->Depth);
                    push.normalTextureIndex = context.Slot(res->GBufferNormal);
                    push.materialTextureIndex = context.Slot(res->GBufferMaterial);
                    push.albedoTextureIndex = context.Slot(res->GBufferAlbedo);
                    push.lampShadowsIndex = res->LampShadows.IsValid() ? context.Slot(res->LampShadows) : 0xFFFFFFFF;
                    push.sunShadowIndex = m_frame.shadowMapsAdded ? context.Slot(res->RawShadowMask) : 0xFFFFFFFF;
                    push.outputIndex = context.StorageSlot(res->HDRScene);
                    // (With a jittered camera: its frames are averaged, by the engine's anti-aliasing or the upscaler.)
                    const glm::vec2 jitter = jitterScreenOffsetUv();
                    push.turn = jitter.x != 0.0f || jitter.y != 0.0f ? static_cast<uint32_t>(m_sceneFrameCounter) : 0u;
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch((width + 15) / 16, (height + 7) / 8, 1);
                });
            m_renderGraph.AddPass("Deferred Lighting", RGPassFlags::None,
                [&](RGBuilder& builder)
                {
                    declareReads(builder);
                    builder.Read(pixels);
                    builder.Read(arguments, RGBufferAccess::IndirectRead);
                    builder.Write(resources.HDRScene, RGTextureAccess::StorageWrite);
                },
                [this, makePush, rareInputs, res = &resources, pixels, arguments](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    shaderio::PushConstantDeferredLighting push = makePush(context);
                    push.pixelsReference = context.BufferReadRef(pixels);
                    push.outputIndex = context.StorageSlot(res->HDRScene);
                    const bool shadowed = push.lampShadowsIndex != 0xFFFFFFFF;
                    const size_t variant = (!shadowed ? 0 : rareInputs(push) ? 2 : 4) + (frameHasAreaLights() ? 0 : 1);
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_variableRateLightingPipelines[variant]);
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatchIndirect(context.Buffer(arguments));
                });
        }

        // Every pixel in a pixel shader; after the passes above only the ones with clear coat, skin, toon ...
        const bool extendedOnly = variableRate;
        if (!extendedOnly || m_gpuScene.GetExtendedShadingMaterialCount() > 0)
        {
            m_renderGraph.AddPass(extendedOnly ? "Deferred Lighting Extended" : "Deferred Lighting", RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    declareReads(builder);
                    builder.ColorTarget(resources.HDRScene, extendedOnly ? NRI_LOAD_OP_LOAD : NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 1.0f });
                    builder.SetRenderArea(frame.renderExtent);
                },
                [this, makePush, needsRays, needsDDGI, rareInputs, extendedOnly](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    const shaderio::PushConstantDeferredLighting lightingPush = makePush(context);
                    const bool needsRayQuery = needsRays();
                    const bool needsLocalShadows = uniformData.localShadowsReference != 0 && uniformData.localShadowLightViewsReference != 0;
                    const bool needsAreaLights = frameHasAreaLights();
                    const bool needsExtendedShading = m_gpuScene.GetExtendedShadingMaterialCount() > 0;
                    const bool useRasterLean = !needsRayQuery && !needsDDGI() && !needsLocalShadows && !needsAreaLights && !needsExtendedShading &&
                                               lightingPush.lampShadowsIndex == 0xFFFFFFFF && m_deferredLightingRasterLeanPipeline;
                    const bool split = !useRasterLean && !needsRayQuery && !needsDDGI() && m_deferredLightingRasterPlainPipeline && m_deferredLightingRasterExtendedPipeline;
                    // With the lamps' shadows from the pass before, the shaders without the lookups' code.
                    const bool shadowed = lightingPush.lampShadowsIndex != 0xFFFFFFFF && m_deferredLightingShadowedPlainPipeline &&
                                          m_deferredLightingShadowedPlainNoAreaPipeline && m_deferredLightingShadowedExtendedPipeline;
                    const bool indoor = shadowed && !rareInputs(lightingPush) && m_deferredLightingShadowedIndoorPipeline && m_deferredLightingShadowedIndoorNoAreaPipeline;
                    const nri::Pipeline& noAreaPipe = indoor     ? m_deferredLightingShadowedIndoorNoAreaPipeline
                                                      : shadowed ? m_deferredLightingShadowedPlainNoAreaPipeline
                                                                 : m_deferredLightingRasterPlainNoAreaPipeline;
                    const nri::Pipeline& plainPipe = !needsAreaLights && noAreaPipe ? noAreaPipe
                                                     : indoor                       ? m_deferredLightingShadowedIndoorPipeline
                                                     : shadowed                     ? m_deferredLightingShadowedPlainPipeline
                                                                                    : m_deferredLightingRasterPlainPipeline;
                    const nri::Pipeline& lightingPipe = split         ? plainPipe
                                                      : useRasterLean ? m_deferredLightingRasterLeanPipeline
                                                      : (!needsRayQuery && m_deferredLightingNoRTPipeline) ? m_deferredLightingNoRTPipeline
                                                                                                            : m_deferredLightingPipeline;
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthTestEnable(false);
                    cmd.setDepthWriteEnable(false);
                    cmd.setColorBlendEnable(0, false);
                    cmd.setColorWriteMask(0, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A);
                    if (!extendedOnly)
                    {
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, lightingPipe);
                        cmd.pushData(&lightingPush, sizeof(shaderio::PushConstantDeferredLighting));
                        nri::drawMeshTasks(cmd, 1, 1, 1);
                    }
                    if ((split || extendedOnly) && needsExtendedShading)
                    {
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, shadowed ? m_deferredLightingShadowedExtendedPipeline : m_deferredLightingRasterExtendedPipeline);
                        cmd.pushData(&lightingPush, sizeof(shaderio::PushConstantDeferredLighting));
                        nri::drawMeshTasks(cmd, 1, 1, 1);
                    }
                });
        }

        // Custom Lit (CustomLit.slang): the pixels of materials lit by the project's Material Shaders, which the pass above left, lit by
        // the same shader compiled with them (one pass for every Material Shader: the pixel's material names its slot). Not with the
        // debug views (they show those pixels above, as Default Lit).
        if (m_customLitPipeline && m_gpuScene.GetCustomLitMaterialCount() > 0 && m_debugMode == 0)
        {
            m_renderGraph.AddPass("Custom Lit", RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    declareReads(builder);
                    builder.ColorTarget(resources.HDRScene, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                    builder.SetRenderArea(frame.renderExtent);
                },
                [this, makePush](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_customLitPipeline);
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthTestEnable(false);
                    cmd.setDepthWriteEnable(false);
                    cmd.setColorBlendEnable(0, false);
                    cmd.setColorWriteMask(0, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A);
                    const shaderio::PushConstantDeferredLighting lightingPush = makePush(context);
                    cmd.pushData(&lightingPush, sizeof(shaderio::PushConstantDeferredLighting));
                    nri::drawMeshTasks(cmd, 1, 1, 1);
                });
        }
    }
}
