// Screen-space reflections (RS4, docs/archive/Progress_2026.md "Raster versions of the RT features"; Settings > Screen-Space Reflections): the
// raster version of the RT reflections, measured against them. UE5's / Godot's SSR: the mirror ray marched through this frame's depth
// buffer (SSR.slang), the radiance at the hit from last frame's lit scene -- kept here as a history with a blur mip chain
// (ColorPyramid.slang), written after the forward passes for the next frame -- at the mip the roughness' cone covers. The deferred
// lighting blends the environment in where the trace found nothing. The RT reflections take precedence when they run.
#include "NoxCore/Renderer/Renderer.h"

#include "FrameGraphResources.h"
#include "NoxCore/Asset/TextureImporter.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace Nox
{
    void Renderer::createSSRPipeline(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT };
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = "taskMain", .sourcePath = "assets/shaders/SSR.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = "meshMain", .sourcePath = "assets/shaders/SSR.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/SSR.slang" });
        m_ssrPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.back().entryPoint = "filterMain";
        m_ssrFilterPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());

        // Screen-space GI (RS5b): its rays, then its denoiser.
        for (nri::ShaderStageDesc& stage : desc.shaders)
            stage.sourcePath = "assets/shaders/SSGI.slang";
        desc.shaders.back().entryPoint = "traceMain";
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R16G16B16A16_SFLOAT }; // the light, the traced pixels' surface
        m_ssgiTracePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.back().entryPoint = "denoiseMain";
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R32G32_SFLOAT }; // the result, (view depth, frames)
        m_ssgiDenoisePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.back().entryPoint = "upsampleMain"; // the result and the view depth at every pixel
        desc.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT, NRI_FORMAT_R32_SFLOAT };
        m_ssgiUpsamplePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::addSSRPass()
    {
        // The lit scene history serves SSR and the screen-space GI (addSSGIPasses).
        const bool pathTracing = isPathTracingShown();
        const bool ssgiWanted = m_ssgiEnabled && (m_diffuseGIMode == 0 || m_diffuseGIMode == 4);
        // (SSR stands in for the RT reflections: with them running, no history for it -- unless the screen-space GI wants one.)
        const bool ssrWanted = m_ssrEnabled && !m_frame.rtReflectionsAdded;
        if ((!ssrWanted && !ssgiWanted) || pathTracing || !m_ssrPipeline || !m_colorPyramidCopyPipeline || !m_colorPyramidDownsamplePipeline)
        {
            m_ssrHistoryValid = false;
            return;
        }

        // The lit scene history (two slots: last frame's read here, this frame's written by addSSRHistoryPass), full mip chain.
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        RGTextureDesc historyDesc;
        historyDesc.Format = NRI_FORMAT_B10G11R11_UFLOAT; // (light, blurred by what reads it: half the memory of 16-bit floats)
        historyDesc.Usage = NRI_TEXTURE_USAGE_STORAGE;
        historyDesc.MipLevels = 1;
        for (uint32_t size = std::max(m_frame.renderExtent.width, m_frame.renderExtent.height); size > 1; size >>= 1)
            ++historyDesc.MipLevels;
        const RGTextureHistory history = m_renderGraph.GetHistoryTexture("SSR Scene Color", historyDesc, 2);
        resources.SSRHistory[0] = history.Textures[0];
        resources.SSRHistory[1] = history.Textures[1];
        m_frame.ssrHistoryMips = historyDesc.MipLevels;
        if (history.WasReset)
            m_ssrHistoryValid = false;

        // Nothing to reflect yet (the first frame, a new size), or the RT reflections run: only the history is written this frame.
        if (!m_ssrHistoryValid || m_frame.rtReflectionsAdded || !m_ssrEnabled || !m_ssrFilterPipeline || !m_hiZBuildPipeline)
            return;

        RGTextureDesc ssrDesc;
        ssrDesc.Format = NRI_FORMAT_R16G16B16A16_SFLOAT;
        const RGTexture rawSSR = m_renderGraph.CreateTexture("SSR Raw", ssrDesc);
        resources.SSR = m_renderGraph.CreateTexture("SSR", ssrDesc);
        m_frame.ssrAdded = true;
        const RGTexture historyRead = resources.SSRHistory[m_ssrHistoryIndex];
        const RGTexture hiZ = screenTraceHiZ();
        const uint32_t hizLevels = m_frame.screenTraceHiZLevels;
        const uint32_t reflectionStep = m_halfResolutionEffects ? 2u : 1u;
        m_renderGraph.AddPass("SSR", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.Depth);
                builder.Read(hiZ);
                builder.Read(resources.GBufferNormal);
                builder.Read(resources.GBufferMaterial);
                builder.Read(historyRead);
                builder.ColorTarget(rawSSR, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                builder.SetRenderArea(TracedExtent(m_frame.renderExtent, reflectionStep));
            },
            [this, res = &resources, historyRead, hiZ, hizLevels, reflectionStep, mips = historyDesc.MipLevels](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_ssrPipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::All);

                shaderio::PushConstantSSR push{};
                push.invViewProj = uniformData.invViewProj;
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.depthTextureIndex = context.Slot(res->Depth);
                push.normalTextureIndex = context.Slot(res->GBufferNormal);
                push.materialTextureIndex = context.Slot(res->GBufferMaterial);
                push.historyTextureIndex = context.Slot(historyRead);
                push.historyMipCount = mips;
                push.maxSteps = m_ssrMaxSteps;
                push.viewportSize = glm::vec2(static_cast<float>(m_frame.renderExtent.width), static_cast<float>(m_frame.renderExtent.height));
                push.maxDistance = WorldUnits::FromMeters(m_ssrMaxDistanceMeters);
                push.thickness = WorldUnits::FromMeters(m_ssrThicknessMeters);
                push.maxRoughness = m_ssrMaxRoughness;
                push.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                push.hizTextureIndex = context.Slot(hiZ);
                push.hizLevels = hizLevels;
                push.traceStep = reflectionStep;
                cmd.pushData(&push, sizeof(push));
                nri::drawMeshTasks(cmd, 1, 1, 1);
            });

        // The roughness filter (SSR.slang filterMain): what the deferred lighting reads.
        const RGTexture depthOfTraced = tracedDepth();
        m_renderGraph.AddPass("SSR Filter", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(rawSSR);
                if (depthOfTraced.IsValid())
                    builder.Read(depthOfTraced);
                builder.Read(resources.Depth);
                builder.Read(resources.GBufferMaterial);
                builder.ColorTarget(resources.SSR, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                builder.SetRenderArea(m_frame.renderExtent);
            },
            [this, res = &resources, rawSSR, depthOfTraced, reflectionStep](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_ssrFilterPipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::All);
                shaderio::PushConstantSSRFilter push{};
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.rawTextureIndex = context.Slot(rawSSR);
                push.tracedDepthTextureIndex = depthOfTraced.IsValid() ? context.Slot(depthOfTraced) : 0xFFFFFFFF;
                push.depthTextureIndex = context.Slot(res->Depth);
                push.materialTextureIndex = context.Slot(res->GBufferMaterial);
                push.traceStep = reflectionStep;
                push.viewportSize = glm::vec2(static_cast<float>(m_frame.renderExtent.width), static_cast<float>(m_frame.renderExtent.height));
                cmd.pushData(&push, sizeof(push));
                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
    }

    RGTexture Renderer::addSSRHiZPass(RGTexture depth, const char* name, uint32_t& mipLevels)
    {
        RGTextureDesc desc;
        desc.Size = RGSize::Absolute;
        desc.Width = std::max(m_frame.renderExtent.width / 2, 1u);
        desc.Height = std::max(m_frame.renderExtent.height / 2, 1u);
        desc.Format = NRI_FORMAT_R32_SFLOAT;
        desc.Usage = NRI_TEXTURE_USAGE_STORAGE;
        desc.MipLevels = 1;
        for (uint32_t size = std::max(desc.Width, desc.Height); size > 1; size >>= 1)
            ++desc.MipLevels;
        mipLevels = desc.MipLevels;
        const RGTexture pyramid = m_renderGraph.CreateTexture(name, desc);
        m_renderGraph.AddPass(name, RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                builder.Read(depth);
                builder.Write(pyramid, RGTextureAccess::StorageWrite);
            },
            [this, depth, pyramid, desc](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_hiZBuildPipeline);
                // Mip 0 reduces the depth buffer, every next mip the one before it (as the culling pyramid, addHiZBuildPass).
                for (uint32_t mip = 0; mip < desc.MipLevels; ++mip)
                {
                    if (mip > 0)
                        MipChainSourceBarrier(cmd, context.Texture(pyramid), mip - 1, true);
                    shaderio::PushConstantHiZBuild push{};
                    push.sourceTextureIndex = mip == 0 ? context.Slot(depth) : context.Slot(pyramid);
                    push.outputStorageIndex = context.StorageSlot(pyramid, mip);
                    push.width = std::max(desc.Width >> mip, 1u);
                    push.height = std::max(desc.Height >> mip, 1u);
                    push.sourceMip = mip == 0 ? 0 : mip - 1;
                    push.sourceIsDepth = mip == 0 ? 1 : 0;
                    push.keepClosest = 1;
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch((push.width + 7) / 8, (push.height + 7) / 8, 1);
                    if (mip > 0)
                        MipChainSourceBarrier(cmd, context.Texture(pyramid), mip - 1, false);
                }
            });
        return pyramid;
    }

    RGTexture Renderer::screenTraceHiZ()
    {
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (!resources.ScreenTraceHiZ.IsValid() && m_hiZBuildPipeline)
            resources.ScreenTraceHiZ = addSSRHiZPass(resources.Depth, "SSR Hi-Z", m_frame.screenTraceHiZLevels);
        return resources.ScreenTraceHiZ;
    }

    RGTexture Renderer::tracedDepth()
    {
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (!m_halfResolutionEffects || !m_hiZBuildPipeline || resources.TracedDepth.IsValid())
            return resources.TracedDepth;
        const auto traced = TracedExtent(m_frame.renderExtent, 2);
        RGTextureDesc desc;
        desc.Size = RGSize::Absolute;
        desc.Width = traced.width;
        desc.Height = traced.height;
        desc.Format = NRI_FORMAT_R32_SFLOAT;
        desc.Usage = NRI_TEXTURE_USAGE_STORAGE;
        desc.MipLevels = TracedDepthLevels(traced);
        resources.TracedDepth = m_renderGraph.CreateTexture("Traced Depth", desc);
        m_renderGraph.AddPass("Traced Depth", RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.Depth);
                builder.Write(resources.TracedDepth, RGTextureAccess::StorageWrite);
            },
            [this, res = &resources, desc](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_hiZBuildPipeline);
                for (uint32_t mip = 0; mip < desc.MipLevels; ++mip) // (each from the depth buffer: none waits for another)
                {
                    shaderio::PushConstantHiZBuild push{};
                    push.sourceTextureIndex = context.Slot(res->Depth);
                    push.outputStorageIndex = context.StorageSlot(res->TracedDepth, mip);
                    push.width = std::max(desc.Width >> mip, 1u);
                    push.height = std::max(desc.Height >> mip, 1u);
                    push.sourceMip = mip;
                    push.sourceIsDepth = 1;
                    push.keepClosest = 2;
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch((push.width + 7) / 8, (push.height + 7) / 8, 1);
                }
            });
        return resources.TracedDepth;
    }

    void Renderer::addSSGIPasses()
    {
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const bool run = m_ssgiEnabled && (m_diffuseGIMode == 0 || m_diffuseGIMode == 4) && m_ssrHistoryValid && resources.SSRHistory[0].IsValid() &&
                         m_ssgiTracePipeline && m_ssgiDenoisePipeline;
        if (!run)
        {
            m_ssgiRanLastFrame = false;
            return;
        }

        // The rays (raw, noisy), then the denoised result accumulated over frames (two history slots: last frame's read, this one's
        // written -- what the deferred lighting reads).
        RGTextureDesc desc;
        desc.Format = NRI_FORMAT_R16G16B16A16_SFLOAT;
        RGTextureDesc rawDesc = desc;
        if (m_ssgiHalfResolution) // a pixel of them for each ray sent, not for each on screen
        {
            const auto rayExtent = TracedExtent(m_frame.renderExtent, 2);
            rawDesc.Size = RGSize::Absolute;
            rawDesc.Width = rayExtent.width;
            rawDesc.Height = rayExtent.height;
        }
        const RGTexture raw = m_renderGraph.CreateTexture("SSGI Raw", rawDesc);
        const RGTexture surface = m_renderGraph.CreateTexture("SSGI Surface", rawDesc); // the traced pixels' normal and depth, for its two filters
        // The denoiser on the pixels that sent rays only (Half-Resolution Effects), its result then brought to every pixel.
        const bool halfDenoise = m_halfResolutionEffects && m_ssgiHalfResolution && m_ssgiUpsamplePipeline;
        const uint32_t denoiseStep = halfDenoise ? 2u : 1u;
        const auto denoised = TracedExtent(m_frame.renderExtent, denoiseStep);
        const RGTextureDesc fullDesc = desc;
        if (halfDenoise)
        {
            desc.Size = RGSize::Absolute;
            desc.Width = denoised.width;
            desc.Height = denoised.height;
        }
        const RGTextureHistory history = m_renderGraph.GetHistoryTexture("SSGI Accumulation", desc, 2);
        RGTextureDesc depthDesc;
        depthDesc.Format = NRI_FORMAT_R32G32_SFLOAT;
        RGTextureDesc fullDepthDesc;
        fullDepthDesc.Format = NRI_FORMAT_R32_SFLOAT; // (no frame count: nothing accumulates in it)
        depthDesc.Size = desc.Size;
        depthDesc.Width = desc.Width;
        depthDesc.Height = desc.Height;
        const RGTextureHistory depthHistory = m_renderGraph.GetHistoryTexture("SSGI Depth History", depthDesc, 2);
        const uint32_t readIndex = m_ssgiHistoryIndex;
        const uint32_t writeIndex = 1 - readIndex;
        m_ssgiHistoryIndex = writeIndex;
        const bool historyValid = m_ssgiRanLastFrame && !history.WasReset && !depthHistory.WasReset;
        m_ssgiRanLastFrame = true;
        const RGTexture historyRead = history.Textures[readIndex];
        const RGTexture historyWrite = history.Textures[writeIndex];
        const RGTexture depthRead = depthHistory.Textures[readIndex];
        const RGTexture depthWrite = depthHistory.Textures[writeIndex];
        const RGTexture sceneHistory = resources.SSRHistory[m_ssrHistoryIndex];
        // The exposure the post process applies (last frame's adapted luminance, as the path tracer's firefly filter reads it).
        const RGTexture exposureTexture = m_autoExposure && resources.AutoExposureAdapted.IsValid() && !resources.AutoExposureAdaptedReset
                                              ? resources.AutoExposureAdapted : RGTexture{};
        const uint32_t traceStep = m_ssgiHalfResolution ? 2u : 1u;
        constexpr std::array<uint32_t, 4> kBlock{ 0u, 1u | 1u << 16, 1u, 1u << 16 };
        const uint32_t traceOffset = m_ssgiHalfResolution ? kBlock[m_sceneFrameCounter % 4] : 0u;
        const uint32_t historyOffset = halfDenoise ? kBlock[(m_sceneFrameCounter + 3) % 4] : 0u; // (last frame's)
        const auto traced = TracedExtent(m_frame.renderExtent, traceStep);
        resources.SSGI = halfDenoise ? m_renderGraph.CreateTexture("SSGI", fullDesc) : historyWrite;
        resources.SSGIDepth = halfDenoise ? m_renderGraph.CreateTexture("SSGI Depth", fullDepthDesc) : depthWrite;
        m_frame.ssgiAdded = true;
        screenTraceHiZ(); // the rays' far steps read SSR's smaller depth

        m_renderGraph.AddPass("SSGI", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.Depth);
                builder.Read(resources.GBufferNormal);
                builder.Read(sceneHistory);
                if (resources.ScreenTraceHiZ.IsValid())
                    builder.Read(resources.ScreenTraceHiZ);
                if (exposureTexture.IsValid())
                    builder.Read(exposureTexture);
                builder.ColorTarget(raw, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                builder.ColorTarget(surface, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                builder.SetRenderArea(traced);
            },
            [this, res = &resources, raw, sceneHistory, exposureTexture, traceStep, traceOffset, mips = m_frame.ssrHistoryMips](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_ssgiTracePipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                for (uint32_t attachment = 0; attachment < 2; ++attachment)
                {
                    cmd.setColorBlendEnable(attachment, false);
                    cmd.setColorWriteMask(attachment, nri::ColorComponent::All);
                }
                shaderio::PushConstantSSGI push{};
                push.invViewProj = uniformData.invViewProj;
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.depthTextureIndex = context.Slot(res->Depth);
                push.normalTextureIndex = context.Slot(res->GBufferNormal);
                push.historyTextureIndex = context.Slot(sceneHistory);
                push.historyMipCount = mips;
                push.rayCount = m_ssgiRays;
                push.steps = m_ssgiSteps;
                push.traceStep = traceStep;
                push.traceOffset = traceOffset;
                push.hizTextureIndex = res->ScreenTraceHiZ.IsValid() ? context.Slot(res->ScreenTraceHiZ) : 0xFFFFFFFF;
                push.hizLevels = m_frame.screenTraceHiZLevels;
                push.viewportSize = glm::vec2(static_cast<float>(m_frame.renderExtent.width), static_cast<float>(m_frame.renderExtent.height));
                push.maxDistance = WorldUnits::FromMeters(m_ssgiDistanceMeters);
                push.thickness = WorldUnits::FromMeters(m_ssrThicknessMeters);
                push.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                push.autoExposureTextureIndex = exposureTexture.IsValid() ? context.Slot(exposureTexture) : 0xFFFFFFFF;
                push.exposureCompensation = m_exposureCompensation;
                push.autoExposureMinEV = m_autoExposureMinEV;
                push.autoExposureMaxEV = m_autoExposureMaxEV;
                cmd.pushData(&push, sizeof(push));
                nri::drawMeshTasks(cmd, 1, 1, 1);
            });

        m_renderGraph.AddPass("SSGI Denoise", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(raw);
                builder.Read(surface);
                builder.Read(resources.Depth);
                builder.Read(resources.GBufferNormal);
                if (historyValid)
                {
                    builder.Read(historyRead);
                    builder.Read(depthRead);
                }
                if (uniformData.voxelWorldReference != 0) // (voxel faces keep a history of their own: SSGI.slang)
                    builder.Read(resources.Visibility);
                if (exposureTexture.IsValid())
                    builder.Read(exposureTexture);
                builder.ColorTarget(historyWrite, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                builder.ColorTarget(depthWrite, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                builder.SetRenderArea(denoised);
            },
            [this, res = &resources, raw, surface, historyRead, depthRead, historyValid, exposureTexture, traceStep, traceOffset, historyOffset, denoiseStep](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_ssgiDenoisePipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                for (uint32_t attachment = 0; attachment < 2; ++attachment)
                {
                    cmd.setColorBlendEnable(attachment, false);
                    cmd.setColorWriteMask(attachment, nri::ColorComponent::All);
                }
                shaderio::PushConstantSSGIDenoise push{};
                push.invViewProj = uniformData.invViewProj;
                push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                push.rawTextureIndex = context.Slot(raw);
                push.surfaceTextureIndex = context.Slot(surface);
                push.depthTextureIndex = context.Slot(res->Depth);
                push.normalTextureIndex = context.Slot(res->GBufferNormal);
                push.historyTextureIndex = historyValid ? context.Slot(historyRead) : 0xFFFFFFFF;
                push.historyDepthTextureIndex = historyValid ? context.Slot(depthRead) : 0xFFFFFFFF;
                push.maxHistory = 32.0f;
                push.traceStep = traceStep;
                push.traceOffset = traceOffset;
                push.denoiseStep = denoiseStep;
                push.visibilityTextureIndex = uniformData.voxelWorldReference != 0 ? context.Slot(res->Visibility) : 0xFFFFFFFF;
                push.historyOffset = historyOffset;
                push.autoExposureTextureIndex = exposureTexture.IsValid() ? context.Slot(exposureTexture) : 0xFFFFFFFF;
                push.exposureCompensation = m_exposureCompensation;
                push.autoExposureMinEV = m_autoExposureMinEV;
                push.autoExposureMaxEV = m_autoExposureMaxEV;
                push.viewportSize = glm::vec2(static_cast<float>(m_frame.renderExtent.width), static_cast<float>(m_frame.renderExtent.height));
                cmd.pushData(&push, sizeof(push));
                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
        if (halfDenoise)
            m_renderGraph.AddPass("SSGI Upsample", RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    builder.Read(historyWrite);
                    builder.Read(surface);
                    builder.Read(resources.Depth);
                    builder.Read(resources.GBufferNormal);
                    builder.ColorTarget(resources.SSGI, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                    builder.ColorTarget(resources.SSGIDepth, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                    builder.SetRenderArea(m_frame.renderExtent);
                },
                [this, res = &resources, historyWrite, surface, traceStep, traceOffset](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_ssgiUpsamplePipeline);
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthTestEnable(false);
                    cmd.setDepthWriteEnable(false);
                    for (uint32_t attachment = 0; attachment < 2; ++attachment)
                    {
                        cmd.setColorBlendEnable(attachment, false);
                        cmd.setColorWriteMask(attachment, nri::ColorComponent::All);
                    }
                    shaderio::PushConstantSSGIDenoise push{};
                    push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                    push.rawTextureIndex = context.Slot(historyWrite);
                    push.surfaceTextureIndex = context.Slot(surface);
                    push.depthTextureIndex = context.Slot(res->Depth);
                    push.normalTextureIndex = context.Slot(res->GBufferNormal);
                    push.traceStep = traceStep;
                    push.traceOffset = traceOffset;
                    push.viewportSize = glm::vec2(static_cast<float>(m_frame.renderExtent.width), static_cast<float>(m_frame.renderExtent.height));
                    cmd.pushData(&push, sizeof(push));
                    nri::drawMeshTasks(cmd, 1, 1, 1);
                });
    }

    void Renderer::addSSRHistoryPass()
    {
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (!resources.SSRHistory[0].IsValid() || m_frame.restirPTActive || m_frame.pathTracerActive || !resources.HDRScene.IsValid())
            return;

        // This frame's lit scene (opaque, unlit, sky) and its 2x2-average mips into the other slot, for next frame. Without transparent
        // surfaces and particles: a reflection's or a bounce's ray hits the solid surface in the depth buffer, and what floats before that
        // pixel is not its light -- a muzzle flash made the walls and figures behind it glow, and the floor under them. (The ray traced
        // reflections pass blended surfaces too.)
        const uint32_t writeIndex = 1 - m_ssrHistoryIndex;
        const RGTexture target = resources.SSRHistory[writeIndex];
        const RGTexture source = resources.HDRScene;
        const nri::Extent2D extent = m_frame.renderExtent;
        for (uint32_t mip = 0; mip < m_frame.ssrHistoryMips; ++mip)
        {
            m_renderGraph.AddPass(mip == 0 ? "SSR History" : "SSR History Mip", RGPassFlags::NeverCull,
                [&, mip](RGBuilder& builder)
                {
                    builder.Read(mip == 0 ? source : target);
                    builder.Write(target, RGTextureAccess::StorageWrite);
                },
                [this, mip, source, target, extent](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, mip == 0 ? m_colorPyramidCopyPipeline : m_colorPyramidDownsamplePipeline);
                    shaderio::PushConstantColorPyramid push{};
                    push.sourceIndex = uniformData.imageHeapIndexOffset + context.Slot(mip == 0 ? source : target);
                    push.outputIndex = context.StorageSlot(target, mip);
                    push.sourceMip = mip == 0 ? 0 : mip - 1;
                    push.width = std::max(extent.width >> mip, 1u);
                    push.height = std::max(extent.height >> mip, 1u);
                    cmd.pushData(&push, sizeof(push));
                    if (mip > 0)
                        MipChainSourceBarrier(cmd, context.Texture(target), mip - 1, true);
                    cmd.dispatch((push.width + 7) / 8, (push.height + 7) / 8, 1);
                    if (mip > 0)
                        MipChainSourceBarrier(cmd, context.Texture(target), mip - 1, false);
                });
        }
        m_ssrHistoryIndex = writeIndex;
        m_ssrHistoryValid = true;
    }
    // --- Reflection probes (RS4b) ----------------------------------------------------------------------------------------------
    // UE5's box reflection captures / Godot's ReflectionProbe: each probe's surroundings rendered into a cubemap from its position (the
    // editor's extra-view forward pass: opaque surfaces lit in the fragment shader, unlit ones, the sky), assembled, mipped and
    // prefiltered like the sky's map (PrefilterEnv.slang). Captured when new, moved, resized or asked to (Recapture), one probe a frame;
    // the lighting (reflection_probe_radiance) box-projects into them inside their boxes, the smaller boxes first.

    namespace
    {
        constexpr const char* kProbeCullNames[6] = { "Probe Capture +X Culling", "Probe Capture -X Culling", "Probe Capture +Y Culling",
                                                     "Probe Capture -Y Culling", "Probe Capture +Z Culling", "Probe Capture -Z Culling" };
        constexpr const char* kProbeFaceNames[6] = { "Probe Capture +X", "Probe Capture -X", "Probe Capture +Y", "Probe Capture -Y",
                                                     "Probe Capture +Z", "Probe Capture -Z" };
        constexpr const char* kProbeHdrNames[6] = { "Probe Face +X", "Probe Face -X", "Probe Face +Y", "Probe Face -Y", "Probe Face +Z", "Probe Face -Z" };
        constexpr glm::vec3 kProbeDirections[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        constexpr glm::vec3 kProbeUps[6] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, 1, 0 }, { 0, 1, 0 } };
        constexpr uint64_t ProbeKeepFrames = 120; // a capture not submitted for this long is released

        uint32_t CubeMips(uint32_t size)
        {
            return static_cast<uint32_t>(std::floor(std::log2(static_cast<float>(size)))) + 1;
        }
    }

    void Renderer::SubmitReflectionProbe(uint64_t id, const glm::dmat4& worldTransform, const ReflectionProbeComponent& probe)
    {
        ReflectionProbeSubmission submission;
        submission.Id = id;
        submission.World = worldTransform;
        submission.Extents = glm::max(probe.Extents, glm::vec3(1e-4f));
        submission.BlendDistance = std::max(probe.BlendDistance, 0.0f);
        submission.Intensity = std::max(probe.Intensity, 0.0f);
        submission.Resolution = std::clamp(std::bit_floor(std::max(probe.Resolution, 16u)), 16u, 1024u);
        submission.Revision = probe.Revision;
        submission.Center = glm::dvec3(worldTransform[3]);
        if (probe.Source == ReflectionProbeSource::SpecifiedCubemap)
        {
            const auto path = std::filesystem::path(probe.CubemapPath).lexically_normal();
            if (path.empty() || path.has_root_path() || *path.begin() == ".." || !Project::GetActive())
                return;
            submission.Map = Project::GetActiveAssetDirectory() / path;
            submission.Rotation = glm::radians(probe.CubemapRotation);
        }
        else
            submission.Center = glm::dvec3(worldTransform * glm::dvec4(probe.CaptureOffset, 1.0));
        m_probeSubmissions.push_back(std::move(submission));
    }

    void Renderer::createReflectionProbePipelines(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "assembleMain", .sourcePath = "assets/shaders/ReflectionProbe.slang" });
        m_probeAssemblePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.back().entryPoint = "downsampleMain";
        m_probeDownsamplePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        desc.shaders.back() = { .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "compMain", .sourcePath = "assets/shaders/PrefilterEnv.slang" };
        m_probePrefilterPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::addReflectionProbePasses()
    {
        uniformData.reflectionProbesReference = 0;
        uniformData.reflectionProbeCount = 0;
        m_probeCaptureFrame.Active = false;

        // Captures no longer submitted (their probe removed, its level unloaded) are released after a while.
        const uint64_t frame = m_sceneFrameCounter;
        for (const ReflectionProbeSubmission& submission : m_probeSubmissions)
            m_probeCaptures[submission.Id].LastSubmittedFrame = frame;
        for (auto it = m_probeCaptures.begin(); it != m_probeCaptures.end();)
        {
            if (frame - it->second.LastSubmittedFrame > ProbeKeepFrames)
            {
                for (uint32_t slot : it->second.RawStorage)
                    m_resourceHeap.unregisterTexture(slot);
                for (uint32_t slot : it->second.PrefilteredStorage)
                    m_resourceHeap.unregisterTexture(slot);
                if (it->second.Raw)
                    deferAssetRelease(it->second.Raw);
                if (it->second.Prefiltered)
                    deferAssetRelease(it->second.Prefiltered);
                it = m_probeCaptures.erase(it);
            }
            else
            {
                ++it;
            }
        }

        const bool pathTracing = isPathTracingShown();
        if (!m_reflectionProbesEnabled || pathTracing || m_probeSubmissions.empty() || !m_probeAssemblePipeline || !m_probeDownsamplePipeline ||
            !m_probePrefilterPipeline)
            return;

        if (!m_probeTableBuffers[frameIndex])
        {
            m_probeTableBuffers[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::GpuReflectionProbe) * shaderio::MaxReflectionProbes, .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_probeTableBuffersMapped[frameIndex] = m_probeTableBuffers[frameIndex].map(0, sizeof(shaderio::GpuReflectionProbe) * shaderio::MaxReflectionProbes);
            m_probeFaceBuffers[frameIndex] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(glm::mat4) * 6 + sizeof(glm::vec4), .usage = NRI_BUFFER_USAGE_UNIFORM });
            m_probeFaceBuffersMapped[frameIndex] = m_probeFaceBuffers[frameIndex].map(0, sizeof(glm::mat4) * 6 + sizeof(glm::vec4));
            for (uint32_t face = 0; face < 6; ++face)
            {
                m_probeFaceUniforms[frameIndex][face] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::UniformBufferObject), .usage = NRI_BUFFER_USAGE_UNIFORM });
                m_probeFaceUniformsMapped[frameIndex][face] = m_probeFaceUniforms[frameIndex][face].map(0, sizeof(shaderio::UniformBufferObject));
                m_probeFaceCullViews[frameIndex][face] = m_device.createBuffer(nri::BufferDesc{ .size = sizeof(shaderio::CullView), .usage = NRI_BUFFER_USAGE_UNIFORM });
            }
        }

        // Which probe to capture this frame: the first one that is new, moved, resized or asked to.
        const uint32_t entryCount = static_cast<uint32_t>(m_drawList.size());
        const bool meshes = entryCount > 0 &&
            std::all_of(m_instanceCullingPipelines.begin(), m_instanceCullingPipelines.end(), [](const auto& pipeline) { return static_cast<bool>(pipeline); });
        // The voxel world (VX3: Brick Boxes / Compute Rays draw it outside the draw list), lit as the meshes are (voxelForwardFragMain).
        const bool voxels = m_voxelsDrawn && m_voxelForwardPipeline && m_voxelForwardNearPipeline;
        const uint64_t voxelRevision = voxels ? voxelShadowRevision() : 0ull;
        const bool cullingReady = (meshes || voxels) && m_transparentLitPipeline && m_unlitPipeline;
        const ReflectionProbeSubmission* toCapture = nullptr;
        // Voxel edits and streamed columns within a probe's box (VX6): that probe captured again (changes far away are not).
        for (const ReflectionProbeSubmission& submission : m_probeSubmissions)
            if (!m_voxelFrameSpheres.empty())
            {
                ReflectionProbeCapture& capture = m_probeCaptures[submission.Id];
                const glm::vec3 center = ToRenderSpace(glm::dvec3(submission.World[3]));
                const glm::vec3 scale(glm::length(glm::dvec3(submission.World[0])), glm::length(glm::dvec3(submission.World[1])), glm::length(glm::dvec3(submission.World[2])));
                const float reach = glm::length(submission.Extents * scale) + submission.BlendDistance;
                for (const glm::vec4& sphere : m_voxelFrameSpheres)
                    if (glm::length(glm::vec3(sphere) - center) <= reach + sphere.w)
                    {
                        capture.VoxelsChanged = true;
                        break;
                    }
            }
        Ref<Texture2D> sourceMap;
        nri::Pipeline* conversion = nullptr;
        for (const ReflectionProbeSubmission& submission : m_probeSubmissions)
        {
            ReflectionProbeCapture& capture = m_probeCaptures[submission.Id];
            const bool sameSource = capture.Map == submission.Map && capture.CapturedRevision == submission.Revision;
            if (!submission.Map.empty())
            {
                // A supplied map is independent of the scene, transform and voxel revisions.
                // Rotation is applied at lookup, without regenerating the roughness chain.
                if (sameSource && (capture.MapFailed || (capture.Captured && capture.Resolution == submission.Resolution)))
                    continue;
                sourceMap = TextureImporter::LoadProbeMap(submission.Map, *this);
                if (sourceMap)
                {
                    const bool cube = sourceMap->getArrayLayers() == 6;
                    conversion = cube ? &m_previewCubeResamplePipeline : &m_previewEquirectPipeline;
                    if (!*conversion)
                    {
                        nri::PipelineDesc desc{};
                        desc.type = NRI_PIPELINE_COMPUTE;
                        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "compMain",
                            .sourcePath = cube ? "assets/shaders/CubemapResample.slang" : "assets/shaders/EquirectToCubemap.slang" });
                        *conversion = m_device.createPipeline(desc, m_shaderCompiler.handle());
                    }
                }
                if (!conversion || !*conversion)
                {
                    NOX_CORE_WARN("Reflection Probe: cannot use {}. Choose a six-face DDS cube or HDR panorama, then reload.", submission.Map.generic_string());
                    if (sourceMap) deferTextureRelease(sourceMap);
                    sourceMap = nullptr;
                    conversion = nullptr;
                    capture.Captured = false;
                    capture.MapFailed = true;
                    capture.Map = submission.Map;
                    capture.CapturedRevision = submission.Revision;
                    continue;
                }
                toCapture = &submission;
                break;
            }
            if (cullingReady && (!sameSource || !capture.Captured || capture.VoxelsChanged ||
                capture.Resolution != submission.Resolution || capture.CapturedWorld != submission.World ||
                capture.CapturedCenter != submission.Center || capture.CapturedExtents != submission.Extents ||
                capture.CapturedVoxelRevision != voxelRevision))
            {
                toCapture = &submission;
                break;
            }
        }
        if (toCapture)
        {
            ReflectionProbeCapture& capture = m_probeCaptures[toCapture->Id];
            capture.Map = toCapture->Map;
            capture.MapFailed = false;
            capture.CapturedCenter = toCapture->Center;
            if (capture.Resolution != toCapture->Resolution || !capture.Raw)
            {
                for (uint32_t slot : capture.RawStorage)
                    m_resourceHeap.unregisterTexture(slot);
                for (uint32_t slot : capture.PrefilteredStorage)
                    m_resourceHeap.unregisterTexture(slot);
                if (capture.Raw)
                    deferAssetRelease(capture.Raw);
                if (capture.Prefiltered)
                    deferAssetRelease(capture.Prefiltered);
                capture.Resolution = toCapture->Resolution;
                capture.Raw = createEnvironmentCube(capture.Resolution, NRI_FORMAT_R16G16B16A16_SFLOAT);
                m_resourceHeap.registerTexture(*capture.Raw, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
                capture.Prefiltered = createEnvironmentCube(capture.Resolution, NRI_FORMAT_R16G16B16A16_SFLOAT);
                m_resourceHeap.registerTexture(*capture.Prefiltered, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
                capture.RawStorage.clear();
                capture.PrefilteredStorage.clear();
                for (uint32_t mip = 0; mip < capture.Raw->getMipLevels(); ++mip)
                    capture.RawStorage.push_back(m_resourceHeap.registerStorageTextureMip(*capture.Raw, mip));
                for (uint32_t mip = 0; mip < capture.Prefiltered->getMipLevels(); ++mip)
                    capture.PrefilteredStorage.push_back(m_resourceHeap.registerStorageTextureMip(*capture.Prefiltered, mip));
            }
            capture.Captured = true; // the passes below fill it before the lighting reads it
            capture.CapturedWorld = toCapture->World;
            capture.CapturedExtents = toCapture->Extents;
            capture.CapturedRevision = toCapture->Revision;
            capture.CapturedVoxelRevision = voxelRevision;
            capture.VoxelsChanged = false;

            std::array<RGTexture, 6> faceHdr{};
            if (!conversion)
            {
                // The six faces: 90-degree views along the axes from the transformed capture offset.
                const glm::vec3 center = ToRenderSpace(toCapture->Center);
                const float nearPlane = WorldUnits::FromMeters(0.05f);
                m_probeCaptureFrame.Active = true;
                m_probeCaptureFrame.Center = center;
                m_probeCaptureFrame.Resolution = capture.Resolution;
                glm::mat4* faceMatrices = static_cast<glm::mat4*>(m_probeFaceBuffersMapped[frameIndex]);
                for (uint32_t face = 0; face < 6; ++face)
                {
                    const glm::mat4 view = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) *
                                           glm::lookAt(center, center + kProbeDirections[face], kProbeUps[face]);
                    // The cameras' infinite reverse-Z perspective, 90 degrees, square.
                    const glm::mat4 projection(1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, nearPlane, 0.0f);
                    m_probeCaptureFrame.Views[face] = view;
                    m_probeCaptureFrame.Projections[face] = projection;
                    faceMatrices[face] = projection * view;
                }
                *reinterpret_cast<glm::vec4*>(faceMatrices + 6) = glm::vec4(center, 1.0f);

                const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
                const uint32_t blockCount = (entryCount + shaderio::CULL_BLOCK_SIZE - 1) / shaderio::CULL_BLOCK_SIZE;
                const nri::Extent2D faceExtent{ capture.Resolution, capture.Resolution };
                const shaderio::PushConstantSkybox skyboxSun = makeSkyboxSunPush();
                const bool ddgi = m_frame.ddgiAdded;
                const uint32_t ddgiIndex = m_frame.ddgiWriteIndex;
                // The voxel world's surface bricks per face (addVoxelPointCulling: from the probe's centre, the face's frustum).
                VoxelPointListArray voxelLists{};
                if (voxels)
                {
                    std::array<VoxelPointView, 6> points{};
                    for (uint32_t face = 0; face < 6; ++face)
                        points[face] = { &m_probeFaceUniforms[frameIndex][face], &m_probeFaceCullViews[frameIndex][face], center };
                    static constexpr VoxelPointPassNames kProbeVoxelNames{ "Probe Capture Voxel Clear", "Probe Capture Voxel Culling", "Probe Capture Voxel Counts",
                                                                           "Probe Capture Voxel Bricks", "Probe Capture Voxel Near Bricks", "Probe Capture Voxel Unused" };
                    voxelLists = addVoxelPointCulling(kProbeVoxelNames, points);
                }
                for (uint32_t face = 0; face < 6; ++face)
                {
                    nri::Buffer* uniformBuffer = &m_probeFaceUniforms[frameIndex][face];
                    nri::Buffer* cullViewBuffer = &m_probeFaceCullViews[frameIndex][face];
                    shaderio::CullView cull{};
                    cull.frustum = shaderio::Frustum{ faceMatrices[face] };
                    cull.viewProj = faceMatrices[face];
                    cull.previousViewProj = faceMatrices[face];
                    std::copy(m_drawBucketStarts.begin(), m_drawBucketStarts.end(), cull.bucketStart);
                    cull.entryCount = entryCount;
                    cull.blockCount = blockCount;
                    cull.flags = m_instanceCullingEnabled ? shaderio::CULL_INSTANCES : 0u;
                    memcpy(cullViewBuffer->map(0, sizeof(cull)), &cull, sizeof(cull));
                    cullViewBuffer->unmap();

                    ViewDrawResources draws;
                    if (meshes)
                    {
                        draws.VisibleInstances = m_renderGraph.CreateBuffer("Probe Visible Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                        draws.Commands = m_renderGraph.CreateBuffer("Probe Draw Commands", { sizeof(shaderio::MeshTasksIndirectCommand) * entryCount, NRI_BUFFER_USAGE_INDIRECT });
                        draws.Counts = m_renderGraph.CreateBuffer("Probe Draw Counts", { sizeof(shaderio::CullCounts), NRI_BUFFER_USAGE_INDIRECT });
                        draws.LateInstances = m_renderGraph.CreateBuffer("Probe Late Instances", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                        const RGBuffer flags = m_renderGraph.CreateBuffer("Probe Cull Flags", { sizeof(uint32_t) * entryCount, NRI_BUFFER_USAGE_STORAGE });
                        const RGBuffer blocks = m_renderGraph.CreateBuffer("Probe Cull Blocks", { sizeof(shaderio::CullBlock) * blockCount, NRI_BUFFER_USAGE_STORAGE });
                        addCullingDispatchPass(kProbeCullNames[face], draws, flags, blocks, entryCount, RGTexture{}, uniformBuffer, cullViewBuffer);
                    }
                    const VoxelPointLists faceVoxels = voxelLists[face];

                    RGTextureDesc targetDesc;
                    targetDesc.Size = RGSize::Absolute;
                    targetDesc.Width = capture.Resolution;
                    targetDesc.Height = capture.Resolution;
                    targetDesc.Format = NRI_FORMAT_R16G16B16A16_SFLOAT;
                    const RGTexture hdr = m_renderGraph.CreateTexture(kProbeHdrNames[face], targetDesc);
                    faceHdr[face] = hdr;
                    targetDesc.Format = NRI_FORMAT_R32_SINT;
                    const RGTexture entity = m_renderGraph.CreateTexture("Probe Face Entity IDs", targetDesc);
                    targetDesc.Format = NRI_FORMAT_NONE;
                    targetDesc.Usage = NRI_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT;
                    const RGTexture depth = m_renderGraph.CreateTexture("Probe Face Depth", targetDesc);

                    // As the editor's extra views draw a camera: opaque and masked surfaces lit in the fragment shader, unlit ones, the sky.
                    m_renderGraph.AddPass(kProbeFaceNames[face], RGPassFlags::Raster,
                        [&](RGBuilder& builder)
                        {
                            builder.ColorTarget(hdr, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 1.0f });
                            builder.ColorTarget(entity, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { -1.0f, 0.0f, 0.0f, 0.0f });
                            builder.DepthTarget(depth, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0 });
                            if (ddgi)
                                ReadDDGI(builder, resources, ddgiIndex);
                            if (resources.TLAS.IsValid())
                                builder.Read(resources.TLAS, RGBufferAccess::AccelerationStructureRead);
                            ReadShadowMaps(builder, resources); // the lit faces use the shadow maps the frame has
                            builder.SetRenderArea(faceExtent);
                            ReadGpuScene(builder, resources);
                            if (meshes)
                                ReadViewDraws(builder, draws);
                            readVoxelPointLists(builder, faceVoxels);
                            if (resources.MipFeedback.IsValid())
                            {
                                builder.Read(resources.MipFeedback);
                                builder.Write(resources.MipFeedback);
                            }
                        },
                        [this, draws, uniformBuffer, skyboxSun, meshes, faceVoxels, center](RGPassContext& context)
                        {
                            nri::CommandBuffer& cmd = context.Cmd();
                            const uint64_t uniforms = bufferReadRef(*uniformBuffer);
                            // The voxel world first, lit as meshes are (its own pipelines set the state they need).
                            cmd.setColorBlendEnable(0, false);
                            cmd.setColorWriteMask(0, nri::ColorComponent::All);
                            cmd.setColorBlendEnable(1, false);
                            cmd.setColorWriteMask(1, nri::ColorComponent::All);
                            drawVoxelPointBricks(context, faceVoxels, uniforms, center, 0.0f, 0.0f, voxelForwardPipeline(true), voxelForwardPipeline(false));
                            MeshletDrawCursor cursor = meshes ? beginMeshletDraws(context, draws) : MeshletDrawCursor{};
                            cursor.references.matrixReference = uniforms;
                            cursor.references.ssaoTextureIndex = 0xFFFFFFFF;
                            cursor.taskFlags &= ~shaderio::MESHLET_COUNT_TRIANGLES;
                            const uint32_t taskFlags = cursor.taskFlags;
                            cmd.setDepthTestEnable(true);
                            cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                            cmd.setColorBlendEnable(0, false);
                            cmd.setColorWriteMask(0, nri::ColorComponent::All);
                            cmd.setColorBlendEnable(1, false);
                            cmd.setColorWriteMask(1, nri::ColorComponent::All);

                            if (meshes)
                            {
                                cursor.taskFlags = taskFlags | shaderio::MESHLET_SHADE_OPAQUE;
                                // The forward shader with the project's Material Shaders and material graphs (their surface and Opacity Mask) once
                                // built, as the editor's other viewports draw: a probe used to capture a dissolved graph surface whole.
                                const nri::Pipeline& lit = *forwardLitPipeline();
                                drawMeshletBucket(cmd, cursor, RenderBucket::Opaque, lit, NRI_CULL_MODE_BACK, true, false);
                                drawMeshletBucket(cmd, cursor, RenderBucket::OpaqueDoubleSided, lit, NRI_CULL_MODE_NONE, true, false);
                                drawMeshletBucket(cmd, cursor, RenderBucket::Mask, lit, NRI_CULL_MODE_BACK, true, false);
                                drawMeshletBucket(cmd, cursor, RenderBucket::MaskDoubleSided, lit, NRI_CULL_MODE_NONE, true, false);
                                cursor.taskFlags = taskFlags;
                                drawMeshletBucket(cmd, cursor, RenderBucket::Unlit, m_unlitPipeline, NRI_CULL_MODE_BACK, true, false);
                                drawMeshletBucket(cmd, cursor, RenderBucket::UnlitDoubleSided, m_unlitPipeline, NRI_CULL_MODE_NONE, true, false);
                            }

                            if (m_skyboxPipeline && m_environmentCubemap)
                            {
                                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_skyboxPipeline);
                                cmd.setCullMode(NRI_CULL_MODE_NONE);
                                cmd.setDepthWriteEnable(false);
                                cmd.setColorBlendEnable(0, false);
                                shaderio::PushConstantSkybox skyboxPush = skyboxSun;
                                skyboxPush.matrixReference = uniforms;
                                skyboxPush.cubemapIndex = m_environmentCubemap->GetDescriptorIndexSlot();
                                cmd.pushData(&skyboxPush, sizeof(shaderio::PushConstantSkybox));
                                nri::drawMeshTasks(cmd, 1, 1, 1);
                                cmd.setDepthWriteEnable(true);
                            }
                        });
                }

            }

            // The faces into the cubemap, its mips, then the prefiltered cubemap (roughness by mip) -- textures outside the graph: a
            // full barrier after each step and at the end (the lighting reads them later this frame).
            ReflectionProbeCapture* target = &capture;
            m_renderGraph.AddPass("Probe Capture Filter", RGPassFlags::NeverCull,
                [&](RGBuilder& builder)
                {
                    if (conversion) return;
                    for (const RGTexture& hdr : faceHdr)
                        builder.Read(hdr);
                },
                [this, faceHdr, target, conversion, sourceMap](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    const uint32_t size = target->Resolution;
                    shaderio::PushConstantProbeAssemble push{};
                    if (conversion)
                    {
                        shaderio::PushConstantEquirect convert{};
                        convert.hdrTextureIndex = sourceMap->GetDescriptorIndexSlot();
                        convert.cubemapStorageIndex = target->RawStorage[0];
                        convert.cubemapSize = size;
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, *conversion);
                        cmd.pushData(&convert, sizeof(convert));
                    }
                    else
                    {
                        push.facesReference = bufferReadRef(m_probeFaceBuffers[frameIndex]);
                        push.faceTextureIndex0 = uniformData.imageHeapIndexOffset + context.Slot(faceHdr[0]);
                        push.faceTextureIndex1 = uniformData.imageHeapIndexOffset + context.Slot(faceHdr[1]);
                        push.faceTextureIndex2 = uniformData.imageHeapIndexOffset + context.Slot(faceHdr[2]);
                        push.faceTextureIndex3 = uniformData.imageHeapIndexOffset + context.Slot(faceHdr[3]);
                        push.faceTextureIndex4 = uniformData.imageHeapIndexOffset + context.Slot(faceHdr[4]);
                        push.faceTextureIndex5 = uniformData.imageHeapIndexOffset + context.Slot(faceHdr[5]);
                        push.outputStorageIndex = target->RawStorage[0];
                        push.outputSize = size;
                        cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_probeAssemblePipeline);
                        cmd.pushData(&push, sizeof(push));
                    }
                    cmd.dispatch((size + 15) / 16, (size + 15) / 16, 6);
                    cmd.executionBarrier();

                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_probeDownsamplePipeline);
                    for (uint32_t mip = 1; mip < static_cast<uint32_t>(target->RawStorage.size()); ++mip)
                    {
                        push.outputStorageIndex = target->RawStorage[mip];
                        push.outputSize = std::max(size >> mip, 1u);
                        push.sourceTextureIndex = uniformData.imageHeapIndexOffset + target->Raw->GetDescriptorIndexSlot();
                        push.outputMip = mip;
                        cmd.pushData(&push, sizeof(push));
                        cmd.dispatch((push.outputSize + 15) / 16, (push.outputSize + 15) / 16, 6);
                        cmd.executionBarrier();
                    }

                    struct PrefilterPushConstants // PrefilterEnv.slang
                    {
                        uint32_t envTextureIndex;
                        uint32_t cubemapStorageIndex;
                        uint32_t cubemapSize;
                        float roughness;
                    };
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_probePrefilterPipeline);
                    const uint32_t mips = static_cast<uint32_t>(target->PrefilteredStorage.size());
                    for (uint32_t mip = 0; mip < mips; ++mip)
                    {
                        PrefilterPushConstants filter{};
                        filter.envTextureIndex = uniformData.imageHeapIndexOffset + target->Raw->GetDescriptorIndexSlot();
                        filter.cubemapStorageIndex = target->PrefilteredStorage[mip];
                        filter.cubemapSize = std::max(size >> mip, 1u);
                        filter.roughness = mips > 1 ? static_cast<float>(mip) / static_cast<float>(mips - 1) : 0.0f;
                        cmd.pushData(&filter, sizeof(filter));
                        cmd.dispatch((filter.cubemapSize + 15) / 16, (filter.cubemapSize + 15) / 16, 6);
                    }
                    cmd.executionBarrier();
                });
            if (sourceMap) deferTextureRelease(sourceMap);
        }

        // The table: every captured probe, the smallest boxes first (the more specific one wins where boxes overlap).
        struct TableEntry
        {
            float Volume;
            shaderio::GpuReflectionProbe Probe;
        };
        std::vector<TableEntry> entries;
        for (const ReflectionProbeSubmission& submission : m_probeSubmissions)
        {
            const ReflectionProbeCapture& capture = m_probeCaptures[submission.Id];
            if (!capture.Captured || !capture.Prefiltered || capture.Map != submission.Map)
                continue;
            const glm::mat4 world = ToRenderSpace(submission.World);
            const glm::vec3 scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
            TableEntry entry{};
            entry.Volume = submission.Extents.x * submission.Extents.y * submission.Extents.z * scale.x * scale.y * scale.z;
            entry.Probe.localToWorld = world;
            entry.Probe.worldToLocal = glm::inverse(world);
            entry.Probe.extents = glm::vec4(submission.Extents, submission.Intensity);
            entry.Probe.blend = glm::vec4(submission.BlendDistance / glm::max(scale, glm::vec3(1e-6f)), static_cast<float>(CubeMips(capture.Resolution)));
            const auto origin = submission.Map.empty() ? capture.CapturedCenter : submission.Center;
            entry.Probe.center = glm::vec4(ToRenderSpace(origin), submission.Rotation);
            entry.Probe.cubeTextureIndex = capture.Prefiltered->GetDescriptorIndexSlot();
            entries.push_back(entry);
        }
        std::stable_sort(entries.begin(), entries.end(), [](const TableEntry& a, const TableEntry& b) { return a.Volume < b.Volume; });
        const uint32_t count = std::min(static_cast<uint32_t>(entries.size()), shaderio::MaxReflectionProbes);
        shaderio::GpuReflectionProbe* table = static_cast<shaderio::GpuReflectionProbe*>(m_probeTableBuffersMapped[frameIndex]);
        for (uint32_t i = 0; i < count; ++i)
            table[i] = entries[i].Probe;
        if (count > 0)
        {
            uniformData.reflectionProbesReference = bufferReadRef(m_probeTableBuffers[frameIndex]);
            uniformData.reflectionProbeCount = count;
        }
    }

    void Renderer::updateReflectionProbeUniforms()
    {
        if (!m_probeCaptureFrame.Active)
            return;
        // Each capture face's copy of the frame's uniforms, as an extra view's: its camera, no jitter or history, nothing that is the
        // main camera's pixels (screen-probe GI, the air's volume), no probes inside the capture; the shadow maps stay (declared).
        for (uint32_t face = 0; face < 6; ++face)
        {
            shaderio::UniformBufferObject uniforms = uniformData;
            const glm::mat4& view = m_probeCaptureFrame.Views[face];
            const glm::mat4& projection = m_probeCaptureFrame.Projections[face];
            uniforms.view = uniforms.prevView = uniforms.frozenView = view;
            uniforms.proj = uniforms.nonJitteredProj = uniforms.prevProj = uniforms.frozenProj = projection;
            uniforms.invViewProj = glm::inverse(projection * view);
            uniforms.cameraWorldPos = uniforms.frozenCameraWorldPos = glm::vec4(m_probeCaptureFrame.Center, 0.0f);
            uniforms.frustum = uniforms.frozenFrustum = shaderio::Frustum{ projection * view };
            uniforms.jitterOffset = glm::vec2(0.0f);
            uniforms.prevJitterOffset = glm::vec2(0.0f);
            uniforms.lodErrorThreshold = m_lodErrorPixels / static_cast<float>(std::max(m_probeCaptureFrame.Resolution, 1u));
            uniforms.lodCameraNear = WorldUnits::FromMeters(0.05f);
            uniforms.clusterStatsReference = 0;
            if (!m_frame.ddgiAdded)
                uniforms.enableDDGI = 0;
            uniforms.screenGITextureIndex = 0xFFFFFFFF;
            uniforms.screenGIDistanceTextureIndex = 0xFFFFFFFF;
            uniforms.screenGIPreviousTextureIndex = 0xFFFFFFFF;
            uniforms.screenGIPreviousDistanceTextureIndex = 0xFFFFFFFF;
            uniforms.ssgiTextureIndex = 0xFFFFFFFF;
            uniforms.ssgiDepthTextureIndex = 0xFFFFFFFF;
            uniforms.aerialPerspectiveTextureIndex = 0xFFFFFFFF;
            uniforms.reflectionProbesReference = 0;
            uniforms.reflectionProbeCount = 0;
            uniforms.irradianceVolumeReference = 0;
            uniforms.volumetricFogTextureIndex = 0xFFFFFFFF; // the main camera's froxels
            memcpy(m_probeFaceUniformsMapped[frameIndex][face], &uniforms, sizeof(shaderio::UniformBufferObject));
        }
    }
}
