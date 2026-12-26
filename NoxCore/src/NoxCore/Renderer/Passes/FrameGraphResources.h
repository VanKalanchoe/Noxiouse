#pragma once
#include <NRIRenderGraph/RenderGraph.h>

// Internal to the renderer's pass files: handles of this frame's graph resources (blackboard entry added by
// Renderer::prepareFrameGraph; features that own history or size-specific resources fill theirs in their add* function).
// A handle is invalid when its feature does not run this frame.
namespace Nox
{
    // A mip chain built in place: mip N computed from mip N - 1 of the same storage texture, which the graph keeps in its storage-write
    // state for the pass. D3D12 holds one state per mip, so the source mip goes to shader read for the dispatch (toRead) and back to
    // storage write after it (NriTextureBarrierDesc's mip range: a pass-local split); reading it while the texture stayed in
    // UNORDERED_ACCESS, or writing mip N after a whole-texture read barrier, broke D3D12's states (GPU-based validation: "Incompatible
    // texture barrier layout"). Vulkan keeps GENERAL: the barriers order mip N - 1's writes before its reads and the reads before what
    // the chain writes next.
    inline void MipChainSourceBarrier(nri::CommandBuffer& cmd, NriTexture texture, uint32_t sourceMip, bool toRead)
    {
        const nri::ResourceState write{ nri::AccessBits::ShaderWrite, nri::StageBits::Compute };
        const nri::ResourceState read{ nri::AccessBits::ShaderRead, nri::StageBits::Compute };
        const nri::TextureBarrierDesc barrier{ texture, toRead ? write : read, toRead ? read : write, sourceMip, 1 };
        cmd.resourceBarriers(std::span<const nri::TextureBarrierDesc>(&barrier, 1), {});
    }

    // Renderer::tracedDepth's levels: blocks of 2, 4, 8 and 16 pixels, as far apart as the occlusion's samples get.
    template <typename Extent>
    uint32_t TracedDepthLevels(const Extent& traced)
    {
        uint32_t levels = 1;
        while (levels < 4 && ((traced.width > traced.height ? traced.width : traced.height) >> levels) > 0)
            ++levels;
        return levels;
    }

    // The render area of a pass that shades one pixel of each step x step block.
    template <class Extent>
    Extent TracedExtent(Extent extent, uint32_t step)
    {
        extent.width = (extent.width + step - 1) / step;
        extent.height = (extent.height + step - 1) / step;
        return extent;
    }

    // What one view draws (§5.6): its visible instance slots, one indirect command per visible instance and the draw
    // count per bucket, written by that view's instance culling.
    struct ViewDrawResources
    {
        RGBuffer VisibleInstances;
        RGBuffer Commands;
        RGBuffer Counts;
        // Phase 2 (§5.6.4): instances the occlusion test rejected, re-tested against this frame's depth pyramid.
        RGBuffer LateInstances;
        RGBuffer LateCommands;
    };

    // One view of a culling pass over several (Renderer::addCullingDispatchPass): what it writes, its uniforms and its CullView.
    struct CullingJob
    {
        ViewDrawResources Draws;
        RGBuffer Flags;
        RGBuffer Blocks;
        nri::Buffer* Uniforms;
        nri::Buffer* CullView;
    };

    struct FrameGraphResources
    {
        // Raster / G-buffer
        RGTexture Visibility;
        RGTexture Depth;
        RGTexture DepthHi;
        RGTexture Entity;
        RGTexture EntityHi;
        RGTexture SelectionMask; // editor: the selection at display resolution, not jittered (addSelectionMaskPass)
        RGTexture GBufferAlbedo;
        RGTexture GBufferNormal;
        RGTexture GBufferMaterial;
        RGTexture GBufferEmission;
        RGTexture GBufferLobes;    // the lobes past the core model (gbuffer_encode_lobes): RGBA32_UINT
        RGTexture GBufferSpecular; // the specular lobe's dielectric F0 and weight (gbuffer_encode_specular): RGBA8
        RGTexture GBufferVelocity;
        RGTexture RRDiffuseAlbedo;  // DLSS-RR guides: RRGuides.slang or the path tracer's primary hit
        RGTexture RRSpecularAlbedo;
        RGTexture RRNormalRoughness; // path-traced world normal.rgb + linear roughness.a
        RGTexture RRSpecularHitDistance;
        RGTexture RRPathDepth;
        RGTexture RRPathMotionVectors;
        RGTexture RRSpecularMotionVectors;
        RGTexture RRColorBeforeTransparency; // DLSS-RR's guide: the lit scene before transparent surfaces (addForward3DPass)
        RGTexture PrevDepth;
        RGTexture PrevNormal;
        RGTexture PrevAlbedo;
        RGTexture PrevMaterial;
        RGTexture HDRScene;
        RGTexture RefractionSource; // the lit scene behind transparent surfaces with blur mips (addForward3DPass, glass in view)
        RGTexture TransparentSceneDepth; // this frame's opaque depth copy, readable while the transparent passes draw (Scene Depth / SSR)
        RGTexture TransparentReflectionDepth; // alias of TransparentSceneDepth when transparent SSR is active
        RGTexture TransparentReflectionHiZ;   // ...and its closest-depth pyramid (SSR's Hi-Z tracing)
        RGTexture OITAccum;  // order-independent transparency: weighted premultiplied color and alpha (Renderer::setOITEnabled)
        RGTexture OITReveal; // ...and the product of (1 - alpha), how much of the scene behind still shows
        RGTexture AutoExposure;
        RGTexture Scene;
        RGTexture EnvironmentCubemap;
        RGTexture SSAORaw;  // SSAO.slang's hash-dithered output, before SSAOBlur.slang denoises it
        RGTexture SSAO;

        // The sun's cascaded shadow maps (Renderer::addShadowMapPasses): depth per cascade, invalid past the cascade count or when the
        // sun is shadowed by ray tracing.
        std::array<RGTexture, shaderio::MaxShadowCascades> SunShadowMaps;
        // Local lights' shadow atlas (Renderer::addLocalShadowPasses); invalid without it.
        RGTexture LocalShadowAtlas;
        // Screen-space reflections (Renderer::addSSRPass: rgb radiance, a confidence) and the lit scene they reflect, with blur mips:
        // last frame's (read) and this frame's (written at the end of the lighting); invalid without SSR.
        RGTexture SSR;
        RGTexture SSRHistory[2];
        RGTexture ScreenTraceHiZ;             // closest-depth pyramid of the depth buffer (half its size and down): SSR's rays, SSGI's far steps
        RGTexture TracedDepth;                // Renderer::tracedDepth
        // The light probe volume's eight probes around each pixel (of each 2 x 2 block with Half-Resolution Effects), blended into one:
        // red, green, blue and sky spherical harmonics, and the weight (Renderer::addLightProbeGatherPass). Invalid without a volume.
        std::array<RGTexture, 5> LightProbes;
        RGTexture LampShadows; // the lamps' shadows, 4 bits a lamp (Renderer::addLampShadowPasses); invalid without them
        // Screen-space GI, denoised (Renderer::addSSGIPasses): this frame's result; invalid without it.
        RGTexture SSGI;
        RGTexture SSGIDepth; // its view depth per pixel (x)

        // Hybrid RT + NRD
        RGTexture RawShadowMask;
        RGTexture DenoisedShadowMask;
        RGTexture ViewZ;
        RGTexture NRDNormalRoughness;
        RGTexture RawReflection;
        RGTexture DenoisedReflection;

        // DDGI
        RGTexture DDGIRayData;
        RGTexture DDGIIrradiance[2];
        RGTexture DDGIDistance[2];
        RGTexture DDGIProbeOffsets[2]; // probe relocation, ping-ponged with the atlases (invalid while relocation is off)

        // Screen-probe GI (ScreenProbe*.slang)
        RGTexture ScreenProbePosition;     // per probe: world position (w: 1, 0 for none)
        RGTexture ScreenProbeNormal;       // per probe: the surface's flat normal
        RGTexture ScreenProbeRays;         // 8 x 8 rays per probe
        RGTexture ScreenProbeIrradiance[2]; // octahedral irradiance per probe, ping-pong of the spatial filter
        RGTexture ScreenProbeGI[2];        // the per-pixel result, ping-pong history (FrameGraphState::screenProbeGIWriteIndex)
        RGTexture ScreenProbeGIDistance[2]; // per pixel: the distance from the camera of the surface the result is for (SceneGI.slang);
                                            // ping-pongs with ScreenProbeGI (the RT reflections read last frame's)
        RGTexture AerialPerspective;       // the camera volume of the air over a procedural sky (deferred and forward fog)

        // ReSTIR GI / DI
        RGTexture ReSTIRGIRaw;
        RGTexture ReSTIRGIDenoised;
        RGTexture ReSTIRDIDiffuse;  // de-modulated direct lighting (NRDFrontEnd.slang), raw and NRD-denoised
        RGTexture ReSTIRDISpecular;
        RGTexture ReSTIRDIDiffuseDenoised;
        RGTexture ReSTIRDISpecularDenoised;
        RGTexture LightPDF;
        RGBuffer ReSTIRGIReservoirs[2];
        RGBuffer NeighborOffsets;
        RGBuffer ReSTIRDIReservoirs[3];
        RGBuffer ReSTIRDIRIS;

        // Path tracing
        RGTexture PathTracerAccum[2];
        RGTexture PathTracerDenoised;
        RGTexture PathTracerDiffuse;  // NRD signals of the path tracer (PathTracerSignals.slang), raw and denoised
        RGTexture PathTracerSpecular;
        RGTexture PathTracerDiffuseDenoised;
        RGTexture PathTracerSpecularDenoised;
        RGTexture ReSTIRPTOutput;
        RGTexture ReSTIRPTPrimaryDirect;
        RGBuffer ReSTIRPTReservoirs[3];

        // Upscaling / output / editor
        RGTexture DLSSOutput;
        RGTexture TAAHistory[2]; // the engine's TAA: last frame's result and this frame's (Renderer::addTAAPass)
        RGTexture TAASwing[2]; // how the samples swing around TAA's result: their mean offset and mean distance (TAA.slang)
        RGBuffer TLAS;
        RGBuffer PickerStaging;
        RGBuffer PickerDepthStaging; // the depth of the picked pixel (the editor's measure tool)
        RGBuffer MipFeedback;
        RGBuffer VoxelOcclusionCache; // while a voxel world with Traced Occlusion is drawn
        RGBuffer Light2DShadows; // the 2D lights' shadow rows this frame (invalid: none) // texture streaming feedback (§5.12)
        RGBuffer ClusterStats; // what the visibility passes drew after the LOD cut (§5.7)

        // GPU scene tables
        RGBuffer SceneInstances;
        RGBuffer SceneTransforms;
        RGBuffer SceneMaterials;
        RGBuffer SceneMeshes;
        RGBuffer SceneRayTracingInstances;
        RGBuffer EmissiveLightGrid; // the emissive lights' local grid (EmissiveLightGrid.slang), when the lights are sampled
        RGBuffer EmissiveTriangles; // the path tracer's emissive triangle lights and the running sum of their power
        RGBuffer EmissiveTriangleCdf;
        RGBuffer EmissiveEmitterList; // the emitting triangles (EmissiveLightGrid.slang scanMain)

        // Compute-skinned local-space positions/normals. The previous ring slot supplies true skeletal motion vectors.
        RGBuffer SkinningSourceVertices;
        RGBuffer SkinningBoneMatrices;
        RGBuffer SkinningWorkItems;
        RGBuffer SkinnedVertices;
        RGBuffer PreviousSkinnedVertices;
        RGBuffer RayTracingOffsetWorkItems; // World Position Offset in the ray tracing scene (the Ray Tracing Offset pass)
        RGBuffer RayTracingOffsetVertices;

        // SSAO
        RGBuffer SSAOKernel; // static, generated once at startup (Renderer::createSSAOKernel)

        // Views
        ViewDrawResources CameraDraws;
        RGTexture AutoExposureAdapted; // the adapted log2 average luminance (1 texel, kept across frames), with auto exposure
        bool AutoExposureAdaptedReset = false;
        RGTexture CameraHiZ; // depth pyramid of the camera view (history: phase 1 tests against the previous frame)
        // The voxel world's brick boxes (Passes/VoxelPasses.cpp): culling counts + indirect task groups, and the brick lists.
        RGBuffer VoxelCounts;
        RGBuffer VoxelEarly;
        RGBuffer VoxelLate;
        RGBuffer VoxelLateVisible;
        RGBuffer VoxelNear;
    };

    // Declares a read only when the resource exists.
    inline void ReadIfValid(RGBuilder& builder, RGTexture texture)
    {
        if (texture.IsValid())
            builder.Read(texture);
    }

    // A pass that samples the DDGI probes (through the uniforms): the atlases of `index` and the probes' relocation with them.
    inline void ReadDDGI(RGBuilder& builder, const FrameGraphResources& resources, uint32_t index)
    {
        builder.Read(resources.DDGIIrradiance[index]);
        builder.Read(resources.DDGIDistance[index]);
        if (resources.DDGIProbeOffsets[index].IsValid())
            builder.Read(resources.DDGIProbeOffsets[index]);
    }

    // A pass that looks up the shadow maps (through UniformBufferObject::sunShadowCascadesReference / localShadowsReference;
    // ShadowMaps.slang): the sun's cascades and the local lights' atlas, those that exist this frame.
    inline void ReadShadowMaps(RGBuilder& builder, const FrameGraphResources& resources)
    {
        for (const RGTexture& map : resources.SunShadowMaps)
            if (map.IsValid())
                builder.Read(map);
        if (resources.LocalShadowAtlas.IsValid())
            builder.Read(resources.LocalShadowAtlas);
    }

    inline void ReadIfValid(RGBuilder& builder, RGBuffer buffer)
    {
        if (buffer.IsValid())
            builder.Read(buffer);
    }

    inline void ReadViewDraws(RGBuilder& builder, const ViewDrawResources& draws, bool late = false)
    {
        ReadIfValid(builder, late ? draws.LateInstances : draws.VisibleInstances);
        // The indirect stage fetches the commands and the draw counts.
        const RGBuffer commands = late ? draws.LateCommands : draws.Commands;
        if (commands.IsValid())
            builder.Read(commands, RGBufferAccess::IndirectRead);
        if (draws.Counts.IsValid())
            builder.Read(draws.Counts, RGBufferAccess::IndirectRead);
    }

    // Passes that draw or trace the scene read the GPU scene tables (through the uniforms).
    inline void ReadGpuScene(RGBuilder& builder, const FrameGraphResources& resources)
    {
        ReadIfValid(builder, resources.SceneInstances);
        ReadIfValid(builder, resources.SceneTransforms);
        ReadIfValid(builder, resources.SceneMaterials);
        ReadIfValid(builder, resources.SceneMeshes);
        ReadIfValid(builder, resources.SceneRayTracingInstances);
        ReadIfValid(builder, resources.EmissiveLightGrid);
        ReadIfValid(builder, resources.EmissiveTriangles);
        ReadIfValid(builder, resources.EmissiveTriangleCdf);
        ReadIfValid(builder, resources.EmissiveEmitterList);
    }

    // The HDR image this frame's lighting produced (DLSS or post-process input): ReSTIR PT, else the plain path tracer,
    // else deferred lighting + forward. A path tracer result is read denoised when its NRD pass runs.
    inline void ReadLitScene(RGBuilder& builder, const FrameGraphResources& resources, bool restirPTActive,
                             bool pathTracerActive, bool ptNRDAdded, uint32_t pathTracerWriteIndex)
    {
        if ((restirPTActive || pathTracerActive) && ptNRDAdded)
            builder.Read(resources.PathTracerDenoised);
        else if (restirPTActive)
            builder.Read(resources.ReSTIRPTOutput);
        else if (pathTracerActive)
            builder.Read(resources.PathTracerAccum[pathTracerWriteIndex]);
        else
            builder.Read(resources.HDRScene);
    }
}
