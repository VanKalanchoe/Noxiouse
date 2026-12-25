// Display-resolution passes: tonemapping/post-process, 2D overlays, selection outline.
#include "NoxCore/Renderer/Renderer.h"

#include <algorithm>
#include <NoxUI/Backends/noxui_impl_noxrhi.h>

#include "NoxCore/UI/UIScreenCoverage.h"
#include "FrameGraphResources.h"
#include "UIScreenEffectIO.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace Nox
{
    void Renderer::addPostProcessPass()
    {
        if (!m_postProcessPipeline || !m_autoExposureBuildPipeline || !m_autoExposureMeterPipeline)
            return;

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const FrameGraphState& frame = m_frame;

        RGTexture hdrSource = resources.HDRScene;
        if (frame.dlssAdded)
            hdrSource = resources.DLSSOutput;
        else if (frame.taaAdded)
            hdrSource = resources.TAAHistory[frame.taaWriteIndex];
        else if (frame.restirPTActive)
            hdrSource = frame.ptNRDAdded ? resources.PathTracerDenoised : resources.ReSTIRPTOutput;
        else if (frame.pathTracerActive)
            hdrSource = frame.ptNRDAdded ? resources.PathTracerDenoised : resources.PathTracerAccum[frame.pathTracerWriteIndex];

        if (m_autoExposure)
        for (const uint32_t mip : { 0u, 8u }) // the image's log2 luminance, then the brightness to go by (AutoExposure.slang meterMain)
        {
            m_renderGraph.AddPass(mip == 0 ? "Auto Exposure" : "Auto Exposure Meter", RGPassFlags::None,
                [&, mip, hdrSource](RGBuilder& builder)
                {
                    builder.Read(mip == 0 ? hdrSource : resources.AutoExposure);
                    builder.Write(resources.AutoExposure, RGTextureAccess::StorageWrite);
                },
                [this, res = &resources, mip, hdrSource](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE,
                                     mip == 0 ? m_autoExposureBuildPipeline : m_autoExposureMeterPipeline);

                    shaderio::PushConstantAutoExposure push{};
                    push.sourceIndex = uniformData.imageHeapIndexOffset + context.Slot(mip == 0 ? hdrSource : res->AutoExposure);
                    push.outputIndex = context.StorageSlot(res->AutoExposure, mip);
                    push.sourceMip = 0;
                    push.dimension = 256u >> mip;
                    cmd.pushData(&push, sizeof(push));
                    if (mip > 0)
                        MipChainSourceBarrier(cmd, context.Texture(res->AutoExposure), 0, true);
                    cmd.dispatch((push.dimension + 7) / 8, (push.dimension + 7) / 8, 1); // (the meter: one group)
                    if (mip > 0)
                        MipChainSourceBarrier(cmd, context.Texture(res->AutoExposure), 0, false);
                });
        }

        // The adapted average (AutoExposure.slang adaptMain): one texel kept across frames, moving towards this frame's.
        RGTexture adaptedExposure;
        if (resources.AutoExposureAdapted.IsValid())
        {
            adaptedExposure = resources.AutoExposureAdapted;
            // Eye-like speed: about 63% of the way in 1 / AdaptationSpeed seconds, whatever the frame rate.
            constexpr float AdaptationSpeed = 1.5f;
            const auto now = std::chrono::steady_clock::now();
            const float elapsed = m_autoExposureLastTime == std::chrono::steady_clock::time_point{}
                ? 0.0f : std::clamp(std::chrono::duration<float>(now - m_autoExposureLastTime).count(), 0.0f, 0.5f);
            const bool historyValid = !resources.AutoExposureAdaptedReset && m_autoExposureLastTime != std::chrono::steady_clock::time_point{} &&
                                      m_autoExposureLastFrame + 1 == m_sceneFrameCounter;
            m_autoExposureLastTime = now;
            m_autoExposureLastFrame = m_sceneFrameCounter;
            const float adaptation = 1.0f - std::exp(-elapsed * AdaptationSpeed);
            m_renderGraph.AddPass("Auto Exposure Adapt", RGPassFlags::None,
                [&, adaptedExposure](RGBuilder& builder)
                {
                    builder.Read(resources.AutoExposure);
                    builder.Write(adaptedExposure, RGTextureAccess::StorageWrite);
                },
                [this, res = &resources, adaptedExposure, adaptation, historyValid](RGPassContext& context)
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_autoExposureAdaptPipeline);
                    shaderio::PushConstantAutoExposure push{};
                    push.sourceIndex = uniformData.imageHeapIndexOffset + context.Slot(res->AutoExposure);
                    push.outputIndex = context.StorageSlot(adaptedExposure);
                    push.sourceMip = 8;
                    push.dimension = 1;
                    push.adaptation = adaptation;
                    push.historyValid = historyValid ? 1u : 0u;
                    cmd.pushData(&push, sizeof(push));
                    cmd.dispatch(1, 1, 1);
                });
        }
        const RGTexture exposureSource = adaptedExposure.IsValid() ? adaptedExposure : resources.AutoExposure;
        // Depth of field, motion blur and bloom's chain before the tonemapper (Passes/PostEffectPasses.cpp; each off by default).
        const PostEffectOutputs post = addPostEffectPasses(hdrSource);

        // HDR scene (or DLSS output / path tracer result) -> LDR scene.
        m_renderGraph.AddPass("Post Process", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                if (post.HdrChanged)
                    builder.Read(post.Hdr);
                else if (frame.dlssAdded)
                    builder.Read(resources.DLSSOutput);
                else if (frame.taaAdded)
                    builder.Read(resources.TAAHistory[frame.taaWriteIndex]);
                else
                    ReadLitScene(builder, resources, frame.restirPTActive, frame.pathTracerActive, frame.ptNRDAdded, frame.pathTracerWriteIndex);
                if (post.Bloom.IsValid())
                    builder.Read(post.Bloom);
                if (m_autoExposure)
                    builder.Read(exposureSource);
                builder.ColorTarget(resources.Scene, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 1.0f });
                builder.SetRenderArea(frame.outputExtent);
            },
            [this, res = &resources, exposureSource, post](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                const FrameGraphState& frame = m_frame;

                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_postProcessPipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A);

                shaderio::PushConstantPostProcess postPush{};
                postPush.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);

                uint32_t activeHdrSlot = 0;
                if (post.HdrChanged)
                    activeHdrSlot = context.Slot(post.Hdr);
                else if (frame.dlssAdded)
                    activeHdrSlot = context.Slot(res->DLSSOutput);
                else if (frame.taaAdded)
                    activeHdrSlot = context.Slot(res->TAAHistory[frame.taaWriteIndex]);
                else if (frame.restirPTActive)
                    activeHdrSlot = context.Slot(frame.ptNRDAdded ? res->PathTracerDenoised : res->ReSTIRPTOutput);
                else if (frame.pathTracerActive)
                    activeHdrSlot = context.Slot(frame.ptNRDAdded ? res->PathTracerDenoised : res->PathTracerAccum[frame.pathTracerWriteIndex]);
                else
                    activeHdrSlot = context.Slot(res->HDRScene);

                postPush.hdrTextureIndex = activeHdrSlot;
                postPush.autoExposureTextureIndex = m_autoExposure ? context.Slot(exposureSource) : 0xFFFFFFFF;
                postPush.debugMode = m_debugMode;
                postPush.tonemapMode = m_tonemapMode;
                postPush.autoExposureEnabled = m_autoExposure ? 1u : 0u;
                postPush.exposureCompensation = m_exposureCompensation;
                postPush.autoExposureMinEV = m_autoExposureMinEV;
                postPush.autoExposureMaxEV = m_autoExposureMaxEV;
                const PostEffectSettings& effects = activePostEffects();
                postPush.bloomTextureIndex = post.Bloom.IsValid() ? context.Slot(post.Bloom) : 0xFFFFFFFF;
                postPush.bloomIntensity = effects.BloomIntensity;
                postPush.lensFlareIntensity = effects.LensFlares;
                postPush.vignetteIntensity = effects.Vignette;
                postPush.filmGrainIntensity = effects.FilmGrain;
                postPush.chromaticAberration = effects.ChromaticAberration;
                postPush.sharpen = effects.Sharpen;
                postPush.saturation = effects.Saturation;
                postPush.contrast = effects.Contrast;
                postPush.lutTextureIndex = m_postLut ? m_postLut->GetDescriptorIndexSlot() : 0xFFFFFFFF;
                postPush.lutStrength = effects.LutStrength;
                postPush.frameIndex = static_cast<uint32_t>(m_sceneFrameCounter);
                cmd.pushData(&postPush, sizeof(shaderio::PushConstantPostProcess));

                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
    }

    void Renderer::addWorldUIPasses()
    {
        if (!m_noxUIInitialized || m_worldUISurfaces.empty())
            return;

        for (size_t i = 0; i < m_worldUISurfaces.size(); ++i)
        {
            const WorldUISurface& surf = m_worldUISurfaces[i];
            if (!surf.DrawList || !surf.Target || surf.DrawList->IsEmpty())
                continue;

            const NoxUI_NoxRHIDrawData dd = NoxUI_ImplNoxRHI_PrepareDrawData(*surf.DrawList, frameIndex, surf.ViewportSlot);
            const RGTexture targetTex = m_renderGraph.ImportTexture("WorldUI Target", surf.Target->GetHandle());
            const nri::Extent2D extent{ surf.Target->GetWidth(), surf.Target->GetHeight() };

            m_renderGraph.AddPass("WorldUI Upload", RGPassFlags::NeverCull,
                [](RGBuilder& builder) { builder.RecordExclusive("NoxUI"); },
                [dd](RGPassContext& context)
                {
                    NoxUI_ImplNoxRHI_CopyData(context.Cmd(), dd);
                });

            m_renderGraph.AddPass("WorldUI Render", RGPassFlags::Raster | RGPassFlags::NeverCull,
                [targetTex, extent](RGBuilder& builder)
                {
                    builder.ColorTarget(targetTex, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, nri::ClearColor{ 0.0f, 0.0f, 0.0f, 0.0f });
                    builder.RecordExclusive("NoxUI");
                    builder.SetRenderArea(extent, RGViewport::None);
                },
                [dd](RGPassContext& context)
                {
                    NoxUI_ImplNoxRHI_RenderDrawData(context.Cmd(), dd);
                });
        }
    }

    void Renderer::addEditorProxyPass()
    {
        if (!m_isEditor || !m_editorProxyPipeline || m_editorProxyInstanceBuffers.empty())
            return;

        const auto& proxies = m_gpuScene.GetEditorProxyInstances();
        if (proxies.empty())
            return;

        constexpr size_t kMaxProxies = 1024;
        auto* slots = static_cast<uint32_t*>(m_editorProxyInstanceBuffersMapped[frameIndex]);
        m_editorProxyTaskGroups.clear();
        for (uint32_t instanceSlot : proxies)
        {
            if (m_editorProxyTaskGroups.size() >= kMaxProxies)
                break;
            const uint32_t meshSlot = m_gpuScene.GetInstances().Get(instanceSlot).meshIndex;
            const uint32_t meshletCount = m_gpuScene.GetMeshes().Get(meshSlot).meshletCount;
            if (meshletCount == 0)
                continue;
            slots[m_editorProxyTaskGroups.size()] = instanceSlot;
            m_editorProxyTaskGroups.push_back((meshletCount + shaderio::TASK_SHADER_DISPATCH_X - 1) / shaderio::TASK_SHADER_DISPATCH_X);
        }
        if (m_editorProxyTaskGroups.empty())
            return;

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        m_renderGraph.AddPass("Editor Proxy Meshes", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.ColorTarget(resources.Scene, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.ColorTarget(resources.EntityHi, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.DepthTarget(resources.DepthHi, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.SetRenderArea(m_frame.outputExtent);
                ReadGpuScene(builder, resources);
            },
            [this](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.setCullMode(NRI_CULL_MODE_BACK);
                cmd.setDepthTestEnable(true);
                cmd.setDepthWriteEnable(true);
                cmd.setDepthCompareOp(NRI_COMPARE_GREATER_OR_EQUAL);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::All);
                cmd.setColorBlendEnable(1, false);
                cmd.setColorWriteMask(1, nri::ColorComponent::All);
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_editorProxyPipeline);

                shaderio::PushConstantMeshlets references = m_frame.meshletReferences;
                references.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                references.drawInstancesReference = bufferReadRef(m_editorProxyInstanceBuffers[frameIndex]);
                references.meshletCulling = m_meshletCulling & ~shaderio::MESHLET_COUNT_TRIANGLES;
                for (uint32_t index = 0; index < static_cast<uint32_t>(m_editorProxyTaskGroups.size()); ++index)
                {
                    references.instanceBaseIndex = index;
                    cmd.pushData(&references, sizeof(shaderio::PushConstantMeshlets));
                    nri::drawMeshTasks(cmd, m_editorProxyTaskGroups[index], 1, 1);
                }
            });
    }

    bool Renderer::drawsOnly2D() const
    {
        return m_background2D && m_debugMode == 0 && !(m_mainViewFlags & ExtraViewNoSky) && m_drawList.empty() && m_rectLightCount == 0 && !m_voxelsDrawn &&
               m_particleBatches.empty() && m_vfxRibbonBatches.empty() && m_vfxDecals.empty() && m_vfxMeshBatches.empty() && m_vfxDistortions.empty() &&
               m_vfxVolumeSubmissions.empty() && std::ranges::none_of(m_extraViews, &ExtraView::Submitted);
    }

    void Renderer::add2DBackgroundPass()
    {
        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        m_renderGraph.AddPass("2D Background", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.ColorTarget(resources.Scene, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { m_background2D->r, m_background2D->g, m_background2D->b, 1.0f });
                builder.ColorTarget(resources.EntityHi, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { -1.0f, 0.0f, 0.0f, 0.0f }); // R32SINT
                builder.DepthTarget(resources.DepthHi, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0 }); // reverse Z: far
                builder.SetRenderArea(m_frame.outputExtent);
            },
            [](RGPassContext&) {});
    }

    shaderio::PushConstantSkybox Renderer::makeBackground2DPush(uint32_t autoExposureSlot, bool unlit) const
    {
        shaderio::PushConstantSkybox push{};
        push.skyTransmittanceIndex = ~0u;
        push.horizonBandIndex = ~0u;
        push.solidColor = 1;
        push.autoExposureIndex = autoExposureSlot;
        push.sunDiscRadiance = *m_background2D;
        push.sunDirection = glm::vec3(unlit ? 0.0f : m_exposureCompensation, m_autoExposureMinEV, m_autoExposureMaxEV);
        push.moonDirection.x = static_cast<float>(m_tonemapMode);
        return push;
    }

    void Renderer::addLight2DShadowPass()
    {
        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        if (m_renderer2D->GetShadowRowCount() == 0)
            return;
        resources.Light2DShadows = m_renderGraph.ImportBuffer("2D Light Shadows", m_renderer2D->GetShadowBuffer().handle());
        m_renderGraph.AddPass("2D Light Shadows", RGPassFlags::None,
            [&](RGBuilder& builder)
            {
                builder.Write(resources.Light2DShadows);
            },
            [this](RGPassContext& context)
            {
                m_renderer2D->DispatchShadows(context.Cmd(), frameIndex);
            });
    }

    void Renderer::addOverlay2DPass()
    {
        // Sprites ask for the mips they show, as meshes do.
        if (m_renderer2D->HasPictures())
            addMipFeedbackClearPass();
        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();

        std::vector<RGTexture> worldUITargets;
        for (size_t i = 0; i < m_worldUISurfaces.size(); ++i)
        {
            if (m_worldUISurfaces[i].Target)
                worldUITargets.push_back(m_renderGraph.ImportTexture("WorldUI Target", m_worldUISurfaces[i].Target->GetHandle()));
        }

        // Quads, circles, text, gizmos, and World-Space 3D UI canvases on the LDR scene, depth-tested against the display-resolution depth.
        m_renderGraph.AddPass("2D Overlay", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                for (const RGTexture tex : worldUITargets)
                    ReadIfValid(builder, tex);
                if (resources.Light2DShadows.IsValid())
                    builder.Read(resources.Light2DShadows);
                if (m_frame.mipFeedbackCleared)
                {
                    builder.Read(resources.MipFeedback);
                    builder.Write(resources.MipFeedback);
                }
                builder.ColorTarget(resources.Scene, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.ColorTarget(resources.EntityHi, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.DepthTarget(resources.DepthHi, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.SetRenderArea(m_frame.outputExtent);
            },
            [this](RGPassContext& context)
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
                cmd.setColorWriteMask(0, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A);

                cmd.setColorBlendEnable(1, false);
                cmd.setColorWriteMask(1, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A);

                m_renderer2D->Flush(cmd, m_uniformBuffers[frameIndex], frameIndex);
            });
    }

    void Renderer::createUIScreenEffectPipelines(bool forceCompile)
    {
        nri::PipelineDesc down{};
        down.forceCompile = forceCompile;
        down.colorFormats = { NRI_FORMAT_R16G16B16A16_SFLOAT };
        down.shaders.push_back({ .stage = NRI_SHADER_STAGE_VERTEX, .entryPoint = "vertMain", .sourcePath = "assets/shaders/UIScreenEffect.slang" });
        down.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "downMain", .sourcePath = "assets/shaders/UIScreenEffect.slang" });
        m_uiEffectDownPipeline = m_device.createPipeline(down, m_shaderCompiler.handle());

        nri::PipelineDesc desc{};
        desc.forceCompile = forceCompile;
        desc.colorFormats = { NRI_FORMAT_SURFACE };
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_VERTEX, .entryPoint = "vertMain", .sourcePath = "assets/shaders/UIScreenEffect.slang" });
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = "assets/shaders/UIScreenEffect.slang" });
        m_uiEffectPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::addGameUIPass()
    {
        if (!m_noxUIInitialized || m_gameUILayers.empty())
            return;

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        const nri::Extent2D extent = m_frame.outputExtent;
        if (!resources.Scene.IsValid() || extent.width == 0 || extent.height == 0)
            return;
        const RGTexture scene = resources.Scene;

        constexpr uint32_t kGameUIScreenSlot = 1000u; // (the world's documents start at 2000)
        for (size_t i = 0; i < m_gameUILayers.size(); ++i)
        {
            const GameUILayer& layer = m_gameUILayers[i];
            if (layer.DrawList->IsEmpty())
                continue;
            const NoxUI_NoxRHIDrawData dd = NoxUI_ImplNoxRHI_PrepareDrawData(*layer.DrawList, frameIndex, kGameUIScreenSlot + static_cast<uint32_t>(i));
            m_renderGraph.AddPass("GameUI Upload", RGPassFlags::NeverCull,
                [](RGBuilder& builder) { builder.RecordExclusive("NoxUI"); },
                [dd](RGPassContext& context)
                {
                    NoxUI_ImplNoxRHI_CopyData(context.Cmd(), dd);
                });

            // Straight over the frame, or into a picture of its own that then goes over the frame through its effect.
            const bool effect = layer.Effect.Active() && m_uiEffectPipeline && m_uiEffectDownPipeline;
            RGTexture target = scene;
            if (effect)
            {
                RGTextureDesc desc;
                desc.Size = RGSize::Absolute;
                desc.Width = extent.width;
                desc.Height = extent.height;
                desc.Format = NRI_FORMAT_SURFACE;
                target = m_renderGraph.CreateTexture("GameUI Layer", desc);
            }
            m_renderGraph.AddPass("GameUI Screen Pass", RGPassFlags::Raster | RGPassFlags::NeverCull,
                [&](RGBuilder& builder)
                {
                    if (effect)
                        builder.ColorTarget(target, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, nri::ClearColor{ 0.0f, 0.0f, 0.0f, 0.0f });
                    else
                        builder.ColorTarget(target, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                    builder.RecordExclusive("NoxUI");
                    builder.SetRenderArea(extent, RGViewport::None);
                },
                [dd](RGPassContext& context)
                {
                    NoxUI_ImplNoxRHI_RenderDrawData(context.Cmd(), dd);
                });
            if (effect)
                addUIScreenEffectPasses(target, scene, layer.Effect, *layer.DrawList);
        }
    }

    void Renderer::addUIScreenEffectPasses(RGTexture layer, RGTexture scene, const UIScreenEffect& effect, const NoxUI::UIDrawList& drawn)
    {
        const nri::Extent2D extent = m_frame.outputExtent;
        shaderio::PushConstantUIScreenEffect push{};
        push.curvature = std::clamp(effect.Curvature, -1.0f, 1.0f);
        push.glow = std::max(effect.Glow, 0.0f);
        push.colorSplit = std::max(effect.ColorSplit, 0.0f);
        push.tear = std::clamp(effect.Tear, 0.0f, 1.0f);
        push.scanlines = std::clamp(effect.Scanlines, 0.0f, 1.0f);
        push.shade = std::clamp(effect.Shade, 0.0f, 1.0f);
        push.time = effect.Time;

        // Only where the document draws something, and as far around it as the glow reaches (two texels of the smallest picture).
        UIScreenCoverage coverage({ extent.width, extent.height });
        coverage.Add(drawn);
        const std::vector<UIScreenCoverage::Rect> sourceRects = coverage.Rects();
        if (sourceRects.empty())
            return;

        // The layer at 1/2, 1/4, 1/8 and 1/16 of its size (the glow reads the last three).
        std::array<RGTexture, 4> levels{};
        const bool blurred = push.glow > 0.0f || push.shade > 0.0f;
        for (uint32_t k = 0; blurred && k < levels.size(); ++k)
        {
            RGTextureDesc desc;
            desc.Size = RGSize::Absolute;
            desc.Width = std::max(extent.width >> (k + 1), 1u);
            desc.Height = std::max(extent.height >> (k + 1), 1u);
            desc.Format = NRI_FORMAT_R16G16B16A16_SFLOAT;
            levels[k] = m_renderGraph.CreateTexture("GameUI Glow", desc);
            const RGTexture source = k == 0 ? layer : levels[k - 1], output = levels[k];
            shaderio::PushConstantUIScreenEffect down{};
            down.width = static_cast<float>(desc.Width);
            down.height = static_cast<float>(desc.Height);
            m_renderGraph.AddPass("GameUI Glow", RGPassFlags::Raster,
                [&](RGBuilder& builder)
                {
                    builder.Read(source);
                    builder.ColorTarget(output, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, nri::ClearColor{ 0.0f, 0.0f, 0.0f, 0.0f });
                    builder.SetRenderArea({ desc.Width, desc.Height });
                },
                [this, down, source, sourceRects, k](RGPassContext& context) mutable
                {
                    nri::CommandBuffer& cmd = context.Cmd();
                    cmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap);
                    down.sourceIndex = uniformData.imageHeapIndexOffset + context.Slot(source);
                    cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_uiEffectDownPipeline);
                    cmd.setCullMode(NRI_CULL_MODE_NONE);
                    cmd.setDepthTestEnable(false);
                    cmd.setDepthWriteEnable(false);
                    cmd.setColorBlendEnable(0, false);
                    cmd.setColorWriteMask(0, nri::ColorComponent::All);
                    cmd.pushData(&down, sizeof(down));
                    const int32_t width = static_cast<int32_t>(down.width), height = static_cast<int32_t>(down.height), step = 2 << k;
                    for (const UIScreenCoverage::Rect& rect : sourceRects)
                    {
                        // (each halving reaches a texel further: two at most, summed over the ones before)
                        const int32_t x0 = std::max(rect.X0 / step - 2, 0), y0 = std::max(rect.Y0 / step - 2, 0);
                        const int32_t x1 = std::min((rect.X1 + step - 1) / step + 2, width), y1 = std::min((rect.Y1 + step - 1) / step + 2, height);
                        if (x1 <= x0 || y1 <= y0)
                            continue;
                        cmd.setScissorRect(x0, y0, static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0));
                        cmd.draw(3, 1, 0, 0);
                    }
                });
        }
        // What the smallest picture holds around the drawing (two texels), and its soft enlargement (two more).
        const std::vector<UIScreenCoverage::Rect> screenRects = coverage.Through(effect, blurred ? 4.0f * 16.0f : 0.0f).Rects();

        push.width = static_cast<float>(extent.width);
        push.height = static_cast<float>(extent.height);
        m_renderGraph.AddPass("GameUI Screen Effect", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.ColorTarget(scene, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.Read(layer);
                for (size_t k = 1; blurred && k < levels.size(); ++k)
                    builder.Read(levels[k]);
                builder.SetRenderArea(extent);
            },
            [this, push, layer, levels, blurred, screenRects](RGPassContext& context) mutable
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindDescriptorHeaps(&m_resourceHeap, &m_samplerHeap); // (the UI before it has its own)
                const auto slot = [&](RGTexture texture) { return uniformData.imageHeapIndexOffset + context.Slot(texture); };
                push.sourceIndex = slot(layer);
                push.glowIndex0 = blurred ? slot(levels[1]) : push.sourceIndex;
                push.glowIndex1 = blurred ? slot(levels[2]) : push.sourceIndex;
                push.glowIndex2 = blurred ? slot(levels[3]) : push.sourceIndex;
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_uiEffectPipeline);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setColorBlendEnable(0, true);
                cmd.setColorWriteMask(0, nri::ColorComponent::All);
                // The layer's colour is already times its coverage; light without coverage (the glow) is added.
                cmd.setColorBlendEquation(0, {
                    .srcColorBlendFactor = NRI_BLEND_FACTOR_ONE, .dstColorBlendFactor = NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, .colorBlendOp = NRI_BLEND_OP_ADD,
                    .srcAlphaBlendFactor = NRI_BLEND_FACTOR_ZERO, .dstAlphaBlendFactor = NRI_BLEND_FACTOR_ONE, .alphaBlendOp = NRI_BLEND_OP_ADD });
                cmd.pushData(&push, sizeof(push));
                for (const UIScreenCoverage::Rect& rect : screenRects)
                {
                    cmd.setScissorRect(rect.X0, rect.Y0, static_cast<uint32_t>(rect.X1 - rect.X0), static_cast<uint32_t>(rect.Y1 - rect.Y0));
                    cmd.draw(3, 1, 0, 0);
                }
                cmd.setColorBlendEnable(0, false);
            });
    }

    void Renderer::addSelectionMaskPass()
    {
        if (m_SelectedEntityIDs.empty() || !m_outlinePipeline || !(m_mainViewFlags & ExtraViewOutline) || !m_selectionMaskPipeline)
            return;

        // The selected entities' instances in the draw list (every bucket: the outline is about the shape, not the shading),
        // each with the task workgroups that cover its meshlets. Written into this frame slot's buffer, which the GPU is done
        // with (its fence was waited for at the frame start).
        constexpr size_t MaxSelectedInstances = 4096; // the buffer's size (createSelectedEntityIDBuffers)
        std::vector<int32_t> selected(m_SelectedEntityIDs);
        std::sort(selected.begin(), selected.end());
        auto* slots = static_cast<uint32_t*>(m_selectionInstanceBuffersMapped[frameIndex]);
        m_selectionTaskGroups.clear();
        auto appendSelectedFrom = [&](const std::vector<uint32_t>& list)
        {
            for (uint32_t instanceSlot : list)
            {
                if (m_selectionTaskGroups.size() == MaxSelectedInstances)
                    break;
                if (!std::binary_search(selected.begin(), selected.end(), m_gpuScene.GetInstanceEntity(instanceSlot)))
                    continue;
                const uint32_t meshSlot = m_gpuScene.GetInstances().Get(instanceSlot).meshIndex;
                const uint32_t meshletCount = m_gpuScene.GetMeshes().Get(meshSlot).meshletCount;
                if (meshletCount == 0)
                    continue;
                slots[m_selectionTaskGroups.size()] = instanceSlot;
                m_selectionTaskGroups.push_back((meshletCount + shaderio::TASK_SHADER_DISPATCH_X - 1) / shaderio::TASK_SHADER_DISPATCH_X);
            }
        };
        appendSelectedFrom(m_drawList);
        appendSelectedFrom(m_gpuScene.GetEditorProxyInstances());
        // The voxel world while its entity is selected (VX3: Brick Boxes / Compute Rays draw it outside the draw list; Chunk Meshes are
        // instances above).
        const bool voxelSelected = m_voxelsDrawn && m_voxelMaskPipeline && std::binary_search(selected.begin(), selected.end(), m_voxelHeader.entityID);
        const VoxelPointLists voxels = voxelSelected ? voxelCameraLists() : VoxelPointLists{};
        if (m_selectionTaskGroups.empty() && !voxels.Counts.IsValid())
            return;

        FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        RGTextureDesc maskDesc;
        maskDesc.Size = RGSize::OutputResolution;
        maskDesc.Format = NRI_FORMAT_R16_SFLOAT;
        resources.SelectionMask = m_renderGraph.CreateTexture("Selection Mask", maskDesc);

        // Display resolution and the non-jittered projection: the outline that reads it holds still with DLSS on.
        m_renderGraph.AddPass("Selection Mask", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.ColorTarget(resources.SelectionMask, NRI_LOAD_OP_CLEAR, NRI_STORE_OP_STORE, { 0.0f, 0.0f, 0.0f, 0.0f });
                builder.SetRenderArea(m_frame.outputExtent);
                ReadGpuScene(builder, resources);
                ReadIfValid(builder, resources.SkinnedVertices);
                readVoxelPointLists(builder, voxels);
            },
            [this, voxels](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();

                // Every covered pixel counts, front or back face, in front of or behind other geometry: no culling, no depth.
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setColorBlendEnable(0, false);
                cmd.setColorWriteMask(0, nri::ColorComponent::R | nri::ColorComponent::G | nri::ColorComponent::B | nri::ColorComponent::A);
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, *selectionMaskPipeline()); // (graphs' Opacity Mask included)

                // One direct draw per instance: SV_DrawIndex is 0, so instanceBaseIndex picks the slot in the selection list.
                shaderio::PushConstantMeshlets references = m_frame.meshletReferences;
                references.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                references.drawInstancesReference = bufferReadRef(m_selectionInstanceBuffers[frameIndex]);
                references.meshletCulling = m_meshletCulling & ~shaderio::MESHLET_COUNT_TRIANGLES; // not counted in the stats
                for (uint32_t index = 0; index < static_cast<uint32_t>(m_selectionTaskGroups.size()); ++index)
                {
                    references.instanceBaseIndex = index;
                    cmd.pushData(&references, sizeof(shaderio::PushConstantMeshlets));
                    nri::drawMeshTasks(cmd, m_selectionTaskGroups[index], 1, 1);
                }
                // The selected voxel world: every pixel a camera ray meets one of its voxels (near and visible bricks, one pipeline).
                drawVoxelPointBricks(context, voxels, bufferReadRef(m_uniformBuffers[frameIndex]), glm::vec3(uniformData.cameraWorldPos), 0.0f, 0.0f,
                                     m_voxelMaskPipeline, m_voxelMaskPipeline, VoxelDrawJitterFree | VoxelDrawNoDepth | VoxelDrawLodFade);
            });
    }

    void Renderer::addOutlinePass()
    {
        if (m_SelectedEntityIDs.empty() || !m_outlinePipeline || !(m_mainViewFlags & ExtraViewOutline))
            return;

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();

        // Selection outline from the selection mask (not jittered); without one, from the display-resolution entity IDs.
        const RGTexture mask = resources.SelectionMask;
        m_renderGraph.AddPass("Outline", RGPassFlags::Raster,
            [&](RGBuilder& builder)
            {
                builder.Read(resources.EntityHi);
                ReadIfValid(builder, mask);
                builder.ColorTarget(resources.Scene, NRI_LOAD_OP_LOAD, NRI_STORE_OP_STORE);
                builder.SetRenderArea(m_frame.outputExtent);
            },
            [this, mask](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();

                // Rasterization
                cmd.setRasterizerDiscardEnable(false);
                cmd.setPolygonMode(NRI_POLYGON_MODE_FILL);
                cmd.setCullMode(NRI_CULL_MODE_NONE);
                cmd.setFrontFace(NRI_FRONT_FACE_COUNTER_CLOCKWISE);
                cmd.setDepthBiasEnable(false);
                cmd.setDepthClampEnable(false);

                // Fullscreen post-process: one sample.
                cmd.setRasterizationSamples(1);
                cmd.setSampleMask(1, 0xFFFFFFFF);
                cmd.setAlphaToCoverageEnable(false);
                cmd.setAlphaToOneEnable(false);

                // No depth test/write: the outline comes entirely from the entity IDs, so reverse-Z is irrelevant here.
                cmd.setDepthTestEnable(false);
                cmd.setDepthWriteEnable(false);
                cmd.setDepthBoundsTestEnable(false);
                cmd.setStencilTestEnable(false);

                // Alpha blending for the orange outline.
                const nri::ColorBlendEquation blendEquation
                {
                    .srcColorBlendFactor = NRI_BLEND_FACTOR_SRC_ALPHA,
                    .dstColorBlendFactor = NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                    .colorBlendOp = NRI_BLEND_OP_ADD,

                    .srcAlphaBlendFactor = NRI_BLEND_FACTOR_SRC_ALPHA,
                    .dstAlphaBlendFactor = NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                    .alphaBlendOp = NRI_BLEND_OP_ADD,
                };

                const uint32_t colorWriteMask =
                    nri::ColorComponent::R |
                    nri::ColorComponent::G |
                    nri::ColorComponent::B |
                    nri::ColorComponent::A;

                cmd.setColorBlendEnable(0, true);
                cmd.setColorBlendEquation(0, blendEquation);
                cmd.setColorWriteMask(0, colorWriteMask);
                cmd.setLogicOpEnable(false);

                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_outlinePipeline);

                shaderio::PushConstantOutline references{};
                references.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
                references.selectedEntityIDsReference = bufferReadRef(m_selectedEntityIDBuffers[frameIndex]);
                references.selectedEntityCount = static_cast<uint32_t>(m_SelectedEntityIDs.size());
                references.selectionMaskTextureIndex = context.SlotOr(mask, 0xFFFFFFFF);
                references.entityTextureIndex = 0xFFFFFFFF;
                cmd.pushData(&references, sizeof(shaderio::PushConstantOutline));

                nri::drawMeshTasks(cmd, 1, 1, 1);
            });
    }
}
