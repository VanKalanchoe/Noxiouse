// Volumetric fog (RS6, docs/archive/Progress_2026.md "Raster versions of the RT features"; Settings > Volumetric Fog): UE5's volumetric fog on
// the exponential height fog (VolumetricFog.slang). A froxel grid (16 x 16 pixels a cell by default, `slices` along the view ray out to its
// distance) lit per froxel -- the sun with its shadow maps (or a ray with RT shadows), point / spot lights with their atlas shadow maps,
// the sky around -- at a depth that moves every frame, blended with last frame's, then integrated along each column. HeightFog.slang
// applies it in front of the height fog (which then starts where the volume ends) for the lit scene, the sky and the forward passes.
// The textures are the renderer's own (2D arrays: the graph has no array textures): a full barrier after each step.
#include "NoxCore/Renderer/Renderer.h"

#include "FrameGraphResources.h"

namespace Nox
{
    void Renderer::createVolumetricFogPipelines(bool forceCompile)
    {
        nri::PipelineDesc desc{};
        desc.type = NRI_PIPELINE_COMPUTE;
        desc.forceCompile = forceCompile;
        desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_COMPUTE, .entryPoint = "lightMain", .sourcePath = "assets/shaders/VolumetricFogRaster.slang" });
        m_volumetricFogLightPipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
        createRayTracingPass(RayTracingPass::VolumetricFogLight, forceCompile);
        desc.shaders.back().entryPoint = "integrateMain";
        m_volumetricFogIntegratePipeline = m_device.createPipeline(desc, m_shaderCompiler.handle());
    }

    void Renderer::SubmitLocalFogVolume(const shaderio::GpuLocalFogVolume& volume)
    {
        m_localFogVolumes.push_back(volume);
    }

    void Renderer::addVolumetricFogPass()
    {
        uniformData.volumetricFogTextureIndex = 0xFFFFFFFF;
        uniformData.volumetricFogSlices = 0;
        uniformData.volumetricFogDistance = 0.0f;
        const bool pathTracing = isPathTracingShown();
        const bool hasLocalFog = !m_localFogVolumes.empty();
        if ((!m_volumetricFog && !hasLocalFog) || pathTracing || (uniformData.heightFogDensity <= 0.0f && !hasLocalFog) ||
            !m_volumetricFogLightPipeline || !m_volumetricFogIntegratePipeline)
        {
            m_fogHistoryValid = false;
            return;
        }

        // The grid for this render size; new textures when it changes (the history starts over).
        const uint32_t cell = m_volumetricFogCellPixels;
        const glm::uvec3 grid((m_frame.renderExtent.width + cell - 1) / cell, (m_frame.renderExtent.height + cell - 1) / cell,
                              m_volumetricFogSlices);
        if (grid != m_fogGrid || !m_fogIntegrated)
        {
            auto release = [this](Ref<Texture2D>& texture, uint32_t& storage)
            {
                if (storage != ~0u)
                    m_resourceHeap.unregisterTexture(storage);
                storage = ~0u;
                if (texture)
                    deferAssetRelease(texture);
                texture = nullptr;
            };
            auto create = [this, grid](Ref<Texture2D>& texture, uint32_t& storage)
            {
                texture = CreateRef<Texture2D>(m_device.createTexture(nri::TextureDesc{
                    .width = grid.x,
                    .height = grid.y,
                    .arrayLayers = grid.z,
                    .isCubeMap = false,
                    .mipLevels = 1,
                    .sampleCount = 1,
                    .usage = NRI_TEXTURE_USAGE_STORAGE,
                    .format = NRI_FORMAT_R16G16B16A16_SFLOAT
                }));
                m_resourceHeap.registerTexture(*texture, NRI_TEXTURE_USAGE_SHADER_RESOURCE);
                storage = m_resourceHeap.registerStorageTextureMip(*texture, 0);
            };
            for (uint32_t i = 0; i < 2; ++i)
            {
                release(m_fogLighting[i], m_fogLightingStorage[i]);
                create(m_fogLighting[i], m_fogLightingStorage[i]);
            }
            release(m_fogIntegrated, m_fogIntegratedStorage);
            create(m_fogIntegrated, m_fogIntegratedStorage);
            m_fogGrid = grid;
            m_fogHistoryValid = false;
        }

        const uint32_t writeIndex = 1 - m_fogHistoryIndex;
        shaderio::PushConstantVolumetricFog push{};
        push.invViewProj = uniformData.invViewProj;
        push.matrixReference = bufferReadRef(m_uniformBuffers[frameIndex]);
        push.lightingStorageIndex = m_fogLightingStorage[writeIndex];
        push.historyTextureIndex = m_fogHistoryValid ? uniformData.imageHeapIndexOffset + m_fogLighting[m_fogHistoryIndex]->GetDescriptorIndexSlot() : 0xFFFFFFFF;
        push.integratedStorageIndex = m_fogIntegratedStorage;
        push.gridWidth = grid.x;
        push.gridHeight = grid.y;
        push.slices = grid.z;
        push.maxDistance = WorldUnits::FromMeters(m_volumetricFogDistanceMeters);
        push.anisotropy = m_volumetricFogAnisotropy;
        push.extinctionScale = m_volumetricFogExtinctionScale;
        push.historyWeight = 0.9f;
        push.previousCameraPos = glm::vec3(glm::inverse(uniformData.prevView)[3]);
        // A golden-ratio sequence of depths inside the froxels.
        push.jitter = static_cast<float>(std::fmod(static_cast<double>(m_sceneFrameCounter) * 0.6180339887498949, 1.0));
        // Across the froxel another sequence (R2): the history then holds the light of the whole cell and not of its middle.
        push.jitterX = static_cast<float>(std::fmod(static_cast<double>(m_sceneFrameCounter) * 0.7548776662466927, 1.0));
        push.jitterY = static_cast<float>(std::fmod(static_cast<double>(m_sceneFrameCounter) * 0.5698402909980532, 1.0));
        push.albedo = m_volumetricFogAlbedo;
        push.localLights = m_volumetricFogLocalLights ? 1u : 0u;
        push.localFogVolumesReference = 0ull;
        push.localFogVolumeCount = 0u;
        {
            // The volumes and, after them, each light's scattering share one buffer.
            const uint64_t volumeBytes = sizeof(shaderio::GpuLocalFogVolume) * m_localFogVolumes.size();
            const uint64_t required = std::max<uint64_t>(volumeBytes + sizeof(float) * m_lightVolumetricScattering.size(), 1);
            if (required > m_localFogVolumeBufferCapacity || m_localFogVolumeBuffers.size() != MAX_FRAMES_IN_FLIGHT)
            {
                for (auto& old : m_localFogVolumeBuffers)
                {
                    if (old)
                    {
                        releaseBufferRefs(old.handle());
                        std::scoped_lock lock(m_deferredReleasesMutex);
                        m_deferredReleases.push_back({ MAX_FRAMES_IN_FLIGHT, std::move(old) });
                    }
                }
                m_localFogVolumeBuffers.clear();
                m_localFogVolumeBuffersMapped.clear();
                m_localFogVolumeBufferCapacity = std::max<uint64_t>(required * 2, sizeof(shaderio::GpuLocalFogVolume) * 32);
                for (uint32_t slot = 0; slot < MAX_FRAMES_IN_FLIGHT; ++slot)
                {
                    nri::Buffer buf = m_device.createBuffer(nri::BufferDesc{
                        .size = m_localFogVolumeBufferCapacity,
                        .usage = NRI_BUFFER_USAGE_UNIFORM
                    });
                    m_localFogVolumeBuffersMapped.push_back(buf.map(0, m_localFogVolumeBufferCapacity));
                    m_localFogVolumeBuffers.push_back(std::move(buf));
                }
            }
            auto* mapped = static_cast<std::byte*>(m_localFogVolumeBuffersMapped[frameIndex]);
            if (volumeBytes > 0)
                std::memcpy(mapped, m_localFogVolumes.data(), volumeBytes);
            if (!m_lightVolumetricScattering.empty())
                std::memcpy(mapped + volumeBytes, m_lightVolumetricScattering.data(), sizeof(float) * m_lightVolumetricScattering.size());
            push.localFogVolumesReference = bufferReadRef(m_localFogVolumeBuffers[frameIndex]);
            push.lightScatteringOffset = static_cast<uint32_t>(volumeBytes / sizeof(float));
            push.localFogVolumeCount = static_cast<uint32_t>(m_localFogVolumes.size());
        }
        m_fogHistoryIndex = writeIndex;
        m_fogHistoryValid = true;

        const FrameGraphResources& resources = m_renderGraph.GetBlackboard().Get<FrameGraphResources>();
        m_renderGraph.AddPass("Volumetric Fog", RGPassFlags::NeverCull,
            [&](RGBuilder& builder)
            {
                ReadShadowMaps(builder, resources); // the sun's cascades and the local lights' atlas, when they run
                if (resources.TLAS.IsValid())
                    builder.Read(resources.TLAS, RGBufferAccess::AccelerationStructureRead);
            },
            [this, push, grid](RGPassContext& context)
            {
                nri::CommandBuffer& cmd = context.Cmd();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, tracedOr(shadowsTraceRays(), m_volumetricFogLightTracedPipeline, m_volumetricFogLightPipeline));
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch((grid.x + 7) / 8, (grid.y + 7) / 8, grid.z);
                cmd.executionBarrier();
                cmd.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_volumetricFogIntegratePipeline);
                cmd.pushData(&push, sizeof(push));
                cmd.dispatch((grid.x + 7) / 8, (grid.y + 7) / 8, 1);
                // Read through the uniforms by the lighting, the sky and the forward passes later this frame.
                cmd.executionBarrier();
            });

        uniformData.volumetricFogTextureIndex = m_fogIntegrated->GetDescriptorIndexSlot();
        uniformData.volumetricFogSlices = grid.z;
        uniformData.volumetricFogDistance = push.maxDistance;
    }
}
