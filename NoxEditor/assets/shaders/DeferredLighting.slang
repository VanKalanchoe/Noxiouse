#include "shaderIO.h"
#include "NRDFrontEnd.slang"
#include "DDGICommon.slang"
#include "PBRLighting.slang"
#include "ToonShading.slang"
#include "SubsurfaceShading.slang"
#include "HeightFog.slang"
#include "ShadowMaps.slang"
#include "LightGrid.slang"
#include "LightProbeLookup.slang"
#include "VoxelCommon.slang" // (voxel_sky_visibility)

    import Tonemapping;
    import Math;

// The Custom Lit pass (CustomLit.slang; Renderer::addCustomLitPass): this file compiled again with NOX_CUSTOM_LIT by a generated file that
// first includes every Material Shader of the project (CustomLitShaders.slang: custom_lit_light / custom_lit_ambient by slot). That pass
// lights only the Custom Lit pixels, this one every other pixel.
#ifdef NOX_CUSTOM_LIT
    static const bool CustomLitPass = true;
#else
    static const bool CustomLitPass = false;
#endif

    // Which pixels a variant of the deferred lighting shades. A shader pays for every shading model it holds, also on pixels without them
    // (registers, code size), so without rays the frame is lit by two: the plain model first, then clear coat, sheen, skin, toon ... each
    // leaving the other's pixels (Unreal sorts its screen tiles by shading model for the same reason).
    static const uint PixelsAll = 0;
    static const uint PixelsPlain = 1;
    static const uint PixelsExtended = 2;

    struct DeferredLightingPayload
    {
        uint dummy;
    };
    groupshared DeferredLightingPayload gPayload;

    
[shader("task")]
    [numthreads(1, 1, 1)]
    void taskMain()
    {
        DispatchMesh(1, 1, 1, gPayload);
    }

    struct MSOutput
    {
        float4 pos : SV_Position;
        float2 uv : TEXCOORD0;
    };

    static const float2 positions[3] = {
        float2(-1.0, -1.0),
        float2( 3.0, -1.0),
        float2(-1.0,  3.0)
    };

    static const float2 uvs[3] = {
        float2(0.0, 0.0),
        float2(2.0, 0.0),
        float2(0.0, 2.0)
    };

    [shader("mesh")]
    [outputtopology("triangle")]
    [numthreads(3, 1, 1)]
    void meshMain(
        in payload DeferredLightingPayload _payload,
        out indices uint3 triangles[1],
        out vertices MSOutput vertices[3],
        uint threadID : SV_GroupIndex,
        uniform PushConstantDeferredLighting pushConstant
    )
    {
        SetMeshOutputCounts(3, 1);

        if (threadID < 3)
        {
            vertices[threadID].pos = float4(positions[threadID], 0.0, 1.0);
            vertices[threadID].uv = uvs[threadID];
        }

        if (threadID == 0)
        {
            triangles[0] = uint3(0, 1, 2);
        }
    }

    // PBRInfo, IBLResult, diffuse/specularReflection/geometricOcclusion/microfacetDistribution,
    // evaluateDirectLight and getIBLContribution now live in PBRLighting.slang (included above) -
    // shared with the forward transparent pass so there's one lighting implementation, not two.

    // Generates a distinct, saturated pseudo-random color for each unique entity ID
    float3 idToColor(int id)
    {
        if (id < 0) return float3(0.05, 0.05, 0.05); // Background / unassigned
        // Golden ratio hue distribution guarantees adjacent IDs have radically different hues
        float hue = frac(float(id) * 0.618033988749895);
        // Convert HSV (Hue, Saturation = 0.85, Value = 0.95) to RGB
        float3 rgb = saturate(abs(fmod(hue * 6.0 + float3(0.0, 4.0, 2.0), 6.0) - 3.0) - 1.0);
        return rgb * 0.85 + 0.1;
    }

    float2 intersection_uv(GpuRayTracingInstance lut, uint primIndex, float2 barycentrics)
    {
        BufferRef<uint32_t> indices = BufferRef<uint32_t>(lut.indexBufferAddress);
        uint i0 = indices[primIndex * 3 + 0];
        uint i1 = indices[primIndex * 3 + 1];
        uint i2 = indices[primIndex * 3 + 2];

        BufferRef<PackedVertex> vertices = BufferRef<PackedVertex>(lut.vertexBufferAddress);
        float2 uv0 = vertices[i0].uv0;
        float2 uv1 = vertices[i1].uv0;
        float2 uv2 = vertices[i2].uv0;

        float w0 = 1.0 - barycentrics.x - barycentrics.y;
        float w1 = barycentrics.x;
        float w2 = barycentrics.y;

        return ray_hit_uv(lut, w0 * uv0 + w1 * uv1 + w2 * uv2); // through the material's UV channel 0
    }

    bool trace_shadow_ray(UniformBufferObject ubo, float3 rayOrigin, float3 rayDir, float maxDist, bool allowRayQuery = true);

    // How much of a rect light a point sees: shadow rays to 4 points of the rectangle (2 x 2 cells, jittered per pixel and frame;
    // DLSS / the temporal upscale smooths the soft shadow's grain). 1 without RT shadows.
    float rect_light_visibility(UniformBufferObject ubo, LightData light, float3 position, float3 shadowOrigin, uint2 pixel, uint frameIndex, bool allowRayQuery = true)
    {
        if (!allowRayQuery || ubo.enableRTShadows == 0 || ubo.tlasDeviceAddress == 0)
            return 1.0;
        const float2 jitter = frac(float2(52.9829189 * frac(0.06711056 * float(pixel.x) + 0.00583715 * float(pixel.y)),
                                          0.7548776662 * float(frameIndex % 64u) + 0.5698402910 * float(pixel.x + pixel.y)));
        float visible = 0.0;
        for (uint i = 0; i < 4; ++i)
        {
            const float2 u = (float2(i & 1u, i >> 1u) + frac(jitter + float2(0.5 * float(i), 0.25 * float(i)))) * 0.5;
            const LightPointSample sample = sample_light_point(light, position, u);
            const float3 toSample = sample.position - shadowOrigin;
            const float distance = length(toSample);
            if (distance > 1e-5 && !trace_shadow_ray(ubo, shadowOrigin, toSample / distance, max(distance - 0.01 * ubo.unitsPerMeter, 0.0), allowRayQuery))
                visible += 1.0;
        }
        return visible * 0.25;
    }

    // The shadow-ray budget (UniformBufferObject::shadowRayLightLimit): the priority (light_shadow_priority) a light needs at this
    // point to trace its shadow rays, the N-th strongest of the lights that would trace (the shadow mask's light aside). 0: all trace.
    float shadow_ray_threshold(UniformBufferObject ubo, BufferRef<LightData> lights, float3 position)
    {
        const uint limit = min(ubo.shadowRayLightLimit, 8u);
        if (limit == 0)
            return 0.0;
        float strongest[8] = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 }; // descending
        uint candidates = 0;
        for (uint i = 0; i < ubo.lightCount; i++)
        {
            if (i == ubo.shadowMaskLightIndex || !light_casts_shadows(lights[i]))
                continue;
            float priority = light_shadow_priority(lights[i], position);
            if (priority <= 0.0)
                continue;
            ++candidates;
            for (uint k = 0; k < limit; k++) // insert, pushing the weaker ones down
            {
                if (priority > strongest[k])
                {
                    const float pushed = strongest[k];
                    strongest[k] = priority;
                    priority = pushed;
                }
            }
        }
        return candidates > limit ? strongest[limit - 1] : 0.0;
    }

    bool trace_shadow_ray(UniformBufferObject ubo, float3 rayOrigin, float3 rayDir, float maxDist, bool allowRayQuery)
    {
#ifdef NOX_NO_RAYS
        return false;
#else
        if (!allowRayQuery || ubo.enableRTShadows == 0 || ubo.tlasDeviceAddress == 0)
            return false;

        RayDesc shadowRayDesc;
        shadowRayDesc.Origin = rayOrigin;
        shadowRayDesc.Direction = rayDir;
        shadowRayDesc.TMin = 0.005 * ubo.unitsPerMeter;
        shadowRayDesc.TMax = maxDist;

        RaytracingAccelerationStructure accelerationStructure = LoadTlas(ubo.tlasDeviceAddress);

        RayQuery<NOX_RAY_SKIP_BOXES |
                 RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> sq;
        let rayFlags = NOX_RAY_SKIP_BOXES |
                       RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH;

        sq.TraceRayInline(accelerationStructure, rayFlags, 0xFF, shadowRayDesc);
        NOX_RAY_BOXES(sq, shadowRayDesc.TMax)

        BufferRef<GpuRayTracingInstance> instanceLUTBuffer = BufferRef<GpuRayTracingInstance>(ubo.sceneRayTracingInstancesReference);
        SamplerState textureSampler = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_REPEAT, 0));

        while (sq.Proceed())
        {
            NOX_RAY_BOX_CANDIDATE(ubo, sq)
            uint instanceID = sq.CandidateInstanceID();
            uint primIndex = sq.CandidatePrimitiveIndex();

            GpuRayTracingInstance lut = instanceLUTBuffer[instanceID];

            if (ray_shadow_passes(lut))
                continue;
            if (lut.alphaMode == 0 || !RayHitAlphaTested(lut))
            {
                sq.CommitNonOpaqueTriangleHit();
            }
            else
            {
                float2 uv = intersection_uv(lut, primIndex, sq.CandidateTriangleBarycentrics());
                if (RayHitAlpha(ubo, lut, textureSampler, uv, RayAlphaTestLod, primIndex, sq.CandidateTriangleBarycentrics()) >= lut.alphaCutoff)
                {
                    sq.CommitNonOpaqueTriangleHit();
                }
            }
        }

        return NOX_RAY_HIT(sq);
#endif
    }

    // What the lit pixel's neighbours need to take its light (Variable Rate Lighting).
    struct LitSurface
    {
        float3 light;        // its light without its own glow, before the haze
        float transmittance; // how much of it the haze leaves
    };

    // A pixel that is not this pass's: nothing is written (the compute variants see the negative alpha).
    float4 leave_pixel()
    {
        __stage_switch
        {
        case fragment:
            discard;
            break;
        default:
            break;
        }
        return float4(0.0, 0.0, 0.0, -1.0);
    }

    float4 evaluateDeferredLighting(
        float2 position, // of the pixel, as SV_Position
        uniform PushConstantDeferredLighting pushConstant,
        bool allowRayQuery,
        bool allowDDGI,
        bool allowLocalShadows,
        bool allowAreaLights,
        bool allowExtendedShading,
        bool allowDebugViews,
        uint pixelClass,
        bool allowShadowLookups, // false: the lamps' shadows come from LampShadows.slang
        // false: the frame has no water, clouds, sky haze, voxel world and nothing ray traced -- each is off by a value anyway, but its
        // code alone costs every pixel (registers), so it is left out.
        bool allowRareInputs,
        out LitSurface lit
    )
    {
        lit = LitSurface(float3(0.0), 0.0);
        UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
        int2 pixelCoord = int2(position.xy);
        const uint debugMode = allowDebugViews ? uint(pushConstant.debugMode) : 0u;


        // =========================================================================
            // Mode 12: Whole-Screen Depth Buffer (Hi-Z / Shadow Map View)
            // =========================================================================
            if (debugMode == 12)
            {
                Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.
  depthTextureIndex, 0));
                float rawDepth = depthTex.Load(int3(pixelCoord, 0)).r;

                // In Reverse-Z, 0.0 is the far plane / background -> pure white (1.0)
                if (rawDepth <= 0.0)
                {
                    return float4(1.0, 1.0, 1.0, 1.0);
                }

                // For geometry: reconstruct world position to get exact linear camera distance
                float2 uv = (float2(pixelCoord) + 0.5) / pushConstant.viewportSize;
                float2 ndc_xy = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
                float4 ndc = float4(ndc_xy, rawDepth, 1.0);
                float4 worldPosH = mul(pushConstant.invViewProj, ndc);
                float3 worldPos = worldPosH.xyz / worldPosH.w;

                float linearDist = length(worldPos - ubo.cameraWorldPos.xyz);

                // Near = Black/Dark Gray, Far = White (1.0), seamlessly merging into white background
                float visualDepth = saturate(linearDist / 25.0);
                return float4(visualDepth, visualDepth, visualDepth, 1.0);
            }

            // Mode 15: Motion Vectors (Velocity Buffer)
                if (debugMode == 15)
                {
                    Texture2D velocityTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.gbufferVelocityIndex, 0));
                    float2 vel = velocityTex.Load(int3(pixelCoord, 0)).rg;
                    // Amplify 100x so motion is vividly visible in the viewport
                    // Red = horizontal motion, Green = vertical motion
                    float3 visualVel = float3(abs(vel.x) * 100.0, abs(vel.y) * 100.0, 0.0);
                    return float4(visualVel, 1.0);
                }

            // Mode 16: Diffuse GI (screen probes, ReSTIR GI Diffuse or DDGI Probes)
                if (debugMode == 16)
                {
                    if (pushConstant.diffuseGIMode == 3 && pushConstant.screenProbeGITextureIndex != 0xFFFFFFFF)
                    {
                        Texture2D screenProbeTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.screenProbeGITextureIndex, 0));
                        return float4(screenProbeTex.Load(int3(pixelCoord, 0)).rgb, 1.0);
                    }
                    else if (pushConstant.diffuseGIMode == 2 && pushConstant.restirGIDiffuseTextureIndex != 0xFFFFFFFF)
                    {
                        Texture2D restirTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.restirGIDiffuseTextureIndex, 0));
                        float3 restirDiffuse = NRD_UnpackSignal(pushConstant.restirGIDenoiserMode, restirTex.Load(int3(pixelCoord, 0)));
                        return float4(restirDiffuse, 1.0);
                    }
                    else if (allowDDGI && ubo.ddgiIrradianceTextureIndex != 0xFFFFFFFF && ubo.ddgiDistanceTextureIndex != 0xFFFFFFFF)
                    {
                        Texture2D normalTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.gbufferNormalIndex, 0));
                        float4 normalSample = normalTex.Load(int3(pixelCoord, 0));
                        float lenSqN = dot(normalSample.rgb, normalSample.rgb);
                        float3 n = lenSqN > 1e-6 ? normalSample.rgb * rsqrt(lenSqN) : float3(0.0, 1.0, 0.0);

                        Texture2D ddgiIrrTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.ddgiIrradianceTextureIndex, 0));
                        Texture2D ddgiDistTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.ddgiDistanceTextureIndex, 0));
                        SamplerState ddgiSampler = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));

                        float2 uv = (float2(pixelCoord) + 0.5) / pushConstant.viewportSize;
                        float2 ndc_xy = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
                        Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
                        float depthVal = depthTex.Load(int3(pixelCoord, 0)).r;
                        float4 ndc = float4(ndc_xy, depthVal, 1.0);
                        float4 worldPosH = mul(ubo.invViewProj, ndc);
                        float3 worldPos = worldPosH.xyz / worldPosH.w;

                        const float3 geometricNormal = ddgi_geometric_normal(depthTex, int2(pixelCoord), pushConstant.viewportSize, ubo.invViewProj, worldPos, n);
                        const float3 toViewer = normalize(ubo.cameraWorldPos.xyz - worldPos);
                        float3 ddgiIrradiance = sample_ddgi_diffuse_surface(ubo, worldPos, n, geometricNormal, toViewer, ddgiIrrTex, ddgiDistTex, ddgiSampler);
                        return float4(ddgiIrradiance, 1.0);
                    }
                }

            // 1. Check Visibility Buffer and Depth to distinguish background from geometry
                Texture2D<uint4> visTex = Texture2D<uint4>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.visibilityTextureIndex, 0));
                uint4 rawVis = visTex.Load(int3(pixelCoord, 0));
                uint2 visData = rawVis.xy;

                Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
                float depth = depthTex.Load(int3(pixelCoord, 0)).r;

                // In Reverse-Z: 0.0 is background/skybox -> discard so skybox pass can render!
                if (visData.x == 0 || depth <= 0.0)
                {
                    return leave_pixel();
                }

        // 2. Fetch G-Buffer Render Targets
        Texture2D albedoTex   = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.gbufferAlbedoIndex, 0));
        Texture2D normalTex   = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.gbufferNormalIndex, 0));
        Texture2D materialTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.gbufferMaterialIndex, 0));
        Texture2D emissionTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.gbufferEmissionIndex, 0));

        float4 albedoSample   = albedoTex.Load(int3(pixelCoord, 0));
        float4 normalSample   = normalTex.Load(int3(pixelCoord, 0));
        float4 materialSample = materialTex.Load(int3(pixelCoord, 0));
        float4 emissionSample = emissionTex.Load(int3(pixelCoord, 0));

        // Custom Lit pixels belong to the Custom Lit pass, the others to this one (each leaves the other's; the debug views show every
        // pixel here, the Custom Lit pass does not run with them).
#ifdef NOX_CUSTOM_LIT
        if (!gbuffer_custom_lit(materialSample.b))
            return leave_pixel();
#else
        if (gbuffer_custom_lit(materialSample.b) && debugMode == 0)
            return leave_pixel();
#endif

        // The other half of the pixels belongs to the other variant (fragMainRasterPlain / fragMainRasterExtended).
        if (pixelClass != PixelsAll && gbuffer_extended_shading(materialSample.b) != (pixelClass == PixelsExtended))
            return leave_pixel();

        // The sun's shadow mask: ray traced (ShadowMask.slang, denoised by NRD SIGMA when it runs) or its cascaded shadow maps
        // resolved into the same format (ShadowMapResolve.slang).
        const bool sunShadowMaps = ubo.sunShadowCascadesReference != 0;
        const bool shadowMaskValid = pushConstant.shadowMaskTextureIndex != 0 && pushConstant.shadowMaskTextureIndex != 0xFFFFFFFF;
        float shadowFactor = 1.0;
        if ((ubo.enableRTShadows != 0 || sunShadowMaps) && shadowMaskValid)
        {
            Texture2D shadowMaskTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.shadowMaskTextureIndex, 0));
            float2 shadowData = shadowMaskTex.Load(int3(pixelCoord, 0)).rg;
            if ((pushConstant.nrdShadowsEnabled & 1) != 0)
            {
                float s = shadowData.r;
                shadowFactor = clamp(s * s, 0.0, 1.0);
            }
            else
            {
                shadowFactor = clamp(shadowData.g, 0.0, 1.0);
            }
        }

        // 3. Reconstruct World Position from Depth
        float2 uv = (float2(pixelCoord) + 0.5) / pushConstant.viewportSize;
        float2 ndc_xy = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);

        float4 ndc = float4(ndc_xy, depth, 1.0);
        float4 worldPosH = mul(pushConstant.invViewProj, ndc);
        float3 worldPos = worldPosH.xyz / worldPosH.w;

        // 4. Material Attributes
        float3 baseColor = albedoSample.rgb;
        // Combined with the baked occlusion map (when a material has one; most Bistro materials here don't, hence
        // the flat, un-occluded look the crevices between cobblestones had until this): SSAO/RTAO (mutually
        // exclusive producers of the same pushConstant.ssaoTextureIndex slot -- see PushConstantSSAO in shaderIO.h)
        // is screen-space/geometric contact darkening, a texture's own baked AO is per-material, and they multiply.
        float occlusion = albedoSample.a;
        float rawAmbientOcclusion = 1.0; // SSAO/RTAO alone (debug mode 22), not combined with a material's own baked AO
        // Where this pixel finds the effects that ran for one pixel of each 2 x 2 block.
        const float2 effectUV = ubo.tracedDepthTextureIndex != 0xFFFFFFFF ? half_resolution_uv(ubo, int2(pixelCoord), depth)
                                                                          : (float2(pixelCoord) + 0.5) / pushConstant.viewportSize;
        if (pushConstant.ssaoTextureIndex != 0xFFFFFFFF &&
            (!allowRareInputs || ubo.voxelWorldReference == 0 || voxel_takes_screen_occlusion(ubo, visData.x)))
        {
            Texture2D<float> ssaoTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.ssaoTextureIndex, 0));
            rawAmbientOcclusion = ssaoTex.SampleLevel(SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0)), effectUV, 0.0);
            occlusion *= rawAmbientOcclusion;
        }
        // Mode 22: SSAO/RTAO alone, bypassing all lighting -- whether the currently-active occlusion technique is
        // producing any variation at all (a bug making every ray/sample report "unoccluded" reads back as flat white).
        if (debugMode == 22)
        {
            return float4(rawAmbientOcclusion, rawAmbientOcclusion, rawAmbientOcclusion, 1.0);
        }
        float lenSqN = dot(normalSample.rgb, normalSample.rgb);
            float3 n = lenSqN > 1e-6 ? normalSample.rgb * rsqrt(lenSqN) : float3(0.0, 1.0, 0.0);
        float perceptualRoughness = clamp(materialSample.r, c_MinRoughness, 1.0);
        float metallic = clamp(materialSample.g, 0.0, 1.0);
        float alphaRoughness = perceptualRoughness * perceptualRoughness;

        // --- UNLIT MATERIAL CHECK ---
        // If material is UNLIT (workflow == 2.0), bypass all lighting and output base color directly!
        if (gbuffer_unlit(materialSample.b))
        {
            TonemapParameters tonemapParams;
            tonemapParams.exposure = ubo.exposure;
            tonemapParams.gamma = ubo.gamma;
            tonemapParams.mode = (int)TonemapMode::KhronosPbrNeutral;
            return float4(toneMap(baseColor, tonemapParams), 1.0);
        }

        // The lobes past the core model (clear coat, sheen, specular, iridescence, anisotropy: GBufferLobes, PBRLighting.slang). A
        // pixel without them shades exactly as the core model below always did.
        const GBufferLobes lobes = allowExtendedShading ? gbuffer_load_lobes(ubo, int2(pixelCoord), materialSample.b) : gbuffer_default_lobes();
        const bool hasLobes = allowExtendedShading && lobes.flags != 0u;
        // The Toon shading model (ToonShading.slang): its settings in the lobe target (a toon pixel has no lobes).
        const bool toon = allowExtendedShading && gbuffer_toon(materialSample.b) && ubo.gbufferLobesTextureIndex != 0xFFFFFFFF;
        ToonSettings toonSettings;
        if (toon)
        {
            Texture2D<uint4> toonTex = Texture2D<uint4>.Handle(uint2(ubo.imageHeapIndexOffset + ubo.gbufferLobesTextureIndex, 0));
            toonSettings = gbuffer_decode_toon(toonTex.Load(int3(int2(pixelCoord), 0)));
        }
        // The Subsurface shading model (SubsurfaceShading.slang, step R1): its settings in the lobe target.
        const bool subsurface = allowExtendedShading && gbuffer_subsurface(materialSample.b) && ubo.gbufferLobesTextureIndex != 0xFFFFFFFF;
        SubsurfaceSettings subsurfaceSettings;
        if (subsurface)
        {
            Texture2D<uint4> sssTex = Texture2D<uint4>.Handle(uint2(ubo.imageHeapIndexOffset + ubo.gbufferLobesTextureIndex, 0));
            subsurfaceSettings = gbuffer_decode_subsurface(sssTex.Load(int3(int2(pixelCoord), 0)));
        }

        float3 diffuseColor, specularColor, specularEnvironmentR90;
        lobe_base_reflectance(lobes, baseColor, metallic, diffuseColor, specularColor, specularEnvironmentR90);
        float3 specularEnvironmentR0 = specularColor;
        // (F90 without the specular lobe: max(F0) x 25, as the reference glTF shaders this follows -- Sascha Willems', Khronos'
        // glTF-WebGL-PBR -- where it once was x 50 and saturated F90 at half the reflectance it should: a "wet" look everywhere.)

        // 5. Vectors
        // "Camera position to surface" only diverges correctly for a real point (perspective) camera; the editor's orthographic
        // views fake a point camera very far back along a true parallel-ray projection matrix, and cameraWorldPos - worldPos does
        // NOT recover that projection's actual (constant, parallel) view direction -- it recovers the true per-pixel direction
        // only when the camera really is a point close enough for the difference to matter, which an ortho scene's geometry
        // (comparable in size to how far "far enough away" needs to be) usually isn't. A sphere near the focal point showed this
        // as almost the whole visible surface reading a wrong, steeply-diverging V and going black from the NdotV clamp below,
        // with a small correct patch only where the true and approximated V happened to agree.
        // Fixed the general way instead of special-casing orthographic: unproject the SAME pixel at two different depths through
        // the actual projection matrix (like Skybox.slang's ray direction) and take the direction between them. That is exactly
        // the view ray this pixel was rasterized along, for whatever projection matrix produced it -- perspective or orthographic.
        // The second point used to be unprojected at depth 0.001 (reverse-Z: practically the far/infinite plane), whose w is
        // then near zero, so dividing by it produces an enormous xyz -- subtracting the near point (a comparatively tiny, finite
        // number) from that loses almost all of the near point's precision, and how badly depends on the exact floating-point
        // bit pattern involved, which can differ pixel to pixel: on a large, uniformly-lit surface this can show as a visible
        // seam of noisy/inconsistent specular response (direct light's NdotV/half-vector both use v) between two regions with no
        // other difference at all, worse the larger the scene is. worldPos (this pixel's own depth, already reconstructed above)
        // is a point on the SAME ray as nearH, at a finite, normal-scene-scale distance from the camera instead of near-infinity,
        // so the same direction comes out of a numerically well-behaved subtraction.
        float4 nearH = mul(pushConstant.invViewProj, float4(ndc_xy, 1.0, 1.0)); // reverse-Z: 1.0 = near
        float3 v = normalize(nearH.xyz / nearH.w - worldPos);
        float NdotV = clamp(dot(n, v), 0.001, 1.0);
        float3 reflection = normalize(reflect(-v, n));

#ifdef NOX_CUSTOM_LIT
        // The Material Shader's surface (CustomLit.slang): its slot, material, UV and footprint from the lobe target (GBufferMaterial).
        uint4 customPacked = uint4(0xFFFFFFFFu, 0u, 0u, 0u);
        if (ubo.gbufferLobesTextureIndex != 0xFFFFFFFF)
        {
            Texture2D<uint4> customTex = Texture2D<uint4>.Handle(uint2(ubo.imageHeapIndexOffset + ubo.gbufferLobesTextureIndex, 0));
            customPacked = customTex.Load(int3(int2(pixelCoord), 0));
        }
        const CustomLitPixel customPixel = custom_lit_decode_pixel(customPacked);
        const CustomLitSurface customSurface = custom_lit_surface(ubo, SceneInstances(ubo).materials[customPixel.materialIndex], worldPos, n, v,
                                                                  baseColor, metallic, perceptualRoughness, occlusion, emissionSample.rgb,
                                                                  customPixel.uv, customPixel.uvFootprint, uv);
#endif

        LobeShading lobeShading;
        if (hasLobes)
        {
            const float3 anisotropicT = lobes.anisotropy > 0.0 ? lobe_anisotropy_direction(n, lobes.anisotropyAngle, n) : float3(0.0);
            lobeShading = lobe_prepare(ubo, lobes, anisotropicT, n, v, NdotV, baseColor, metallic, alphaRoughness);
        }

        // 6. Direct Analytical Lighting (Directional, Point, Spot) -- or ReSTIR DI's resampled
        // result, which shadow-rays every light regardless of count instead of only light index 0
        // (see the brute-force loop below: only `i == 0` ever gets a real shadow term).
        float3 directLighting = float3(0.0);
        // (ReSTIR DI's resampled light is physical shading: toon and subsurface pixels take the light loop below.)
        if (pushConstant.directLightingMode == 1 && pushConstant.restirDIDiffuseTextureIndex != 0xFFFFFFFF && !toon && !subsurface && !CustomLitPass)
        {
            // De-modulated diffuse and specular (ReSTIRDIFinalShading.slang): modulated back with the same factors.
            Texture2D diffuseDITex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.restirDIDiffuseTextureIndex, 0));
            Texture2D specularDITex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.restirDISpecularTextureIndex, 0));
            float3 diffFactor, specFactor;
            NRD_MaterialFactors(n, v, diffuseColor, specularColor, perceptualRoughness, diffFactor, specFactor);
            directLighting = NRD_UnpackSignal(pushConstant.restirDIDenoiserMode, diffuseDITex.Load(int3(pixelCoord, 0))) * diffFactor +
                             NRD_UnpackSignal(pushConstant.restirDIDenoiserMode, specularDITex.Load(int3(pixelCoord, 0))) * specFactor;
        }
        else
        {
            BufferRef<LightData> lights = BufferRef<LightData>(ubo.lightDataReference);
            const bool rtShadows = allowRayQuery && ubo.enableRTShadows != 0 && ubo.tlasDeviceAddress != 0;
            // Local lights' shadow map kernels turn per pixel and frame (interleaved gradient noise), averaged by the temporal upscale.
            const float2 noisePixel = float2(pixelCoord) + float(pushConstant.frameIndex % 64u) * float2(5.588238, 3.45367);
            const float shadowMapNoise = frac(52.9829189 * frac(0.06711056 * noisePixel.x + 0.00583715 * noisePixel.y));
            const float shadowThreshold = rtShadows ? shadow_ray_threshold(ubo, lights, worldPos) : 0.0;

            // The lamps' shadows here, looked up by a pass of their own (LampShadows.slang).
            uint2 lampShadows = uint2(0u);
            if (!rtShadows && pushConstant.lampShadowsIndex != 0xFFFFFFFF)
                lampShadows = Texture2D<uint2>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.lampShadowsIndex, 0)).Load(int3(pixelCoord, 0));

            const LightCursor cursor = light_cursor(ubo, worldPos);
            const uint chunks = light_chunks(ubo);
            for (uint chunk = 0; chunk < chunks; ++chunk)
            {
                uint2 lightBits = light_bits(ubo, cursor, chunk);
                [loop]
                while ((lightBits.x | lightBits.y) != 0u)
                {
                    const uint i = light_pop(lightBits, chunk);
                    LightData light = lights[i];
                    uint lightType = (uint)light.position.w;

                    // Rect / disc light: exact diffuse, representative-point specular (PBRLighting.slang), times its soft shadow. Its light is
                    // worked out here and its shadow by the same code as the other lights' below: one call each of the shadow map's and the
                    // contact shadow's code, which the driver compiles in at every call -- a second copy slows every pixel down.
                    // (A Custom Lit surface takes it as a point light at its centre: the punctual path below.)
                    const bool areaLight = allowAreaLights && is_area_light(lightType) && !CustomLitPass;
                    float3 rectLight = float3(0.0);
                    float3 l;
                    float attenuation = 1.0;
                    float maxDist = 100000.0 * ubo.unitsPerMeter; // a directional light: as far as a shadow ray needs to go

                    if (areaLight)
                    {
                        PBRInfo rectInputs = PBRInfo(1.0, NdotV, 1.0, 1.0, 1.0, perceptualRoughness, metallic, specularEnvironmentR0,
                                                     specularEnvironmentR90, alphaRoughness, diffuseColor, specularColor);
                        rectLight = hasLobes ? evaluateRectLightLobes(rectInputs, lobeShading, light, worldPos, n, v)
                                             : evaluateRectLight(rectInputs, light, worldPos, n, v);
                        if (all(rectLight <= 0.0))
                            continue;
                        const float3 lightVec = light.position.xyz - worldPos;
                        maxDist = length(lightVec);
                        l = lightVec / max(maxDist, 1e-6);
                    }
                    else if (lightType == 0) // Directional Light
                    {
                        l = normalize(light.direction.xyz);
                        attenuation = allowRareInputs ? cloud_shadow(ubo, worldPos, i, l) : 1.0; // the clouds' shadow (the sun / moon of a procedural sky)
                        if (allowRareInputs)
                            light.color.rgb *= water_sunlight(ubo, worldPos, l); // (in water: dimmed on its way down)
                    }
#ifdef NOX_CUSTOM_LIT
                    else if (is_area_light(lightType)) // a rect / disc light on a Custom Lit surface: from its centre (CustomLit.slang)
                    {
                        float distance;
                        attenuation = custom_lit_area_attenuation(light, worldPos, l, distance);
                        maxDist = distance;
                    }
#endif
                    else // Point (1) or Spot (2): inverse square held at the source radius, range window, cone (shaderIO.h)
                    {
                        float3 lightVec = light.position.xyz - worldPos;
                        float distance = length(lightVec);
                        l = distance > 0.0001 ? lightVec / distance : float3(0.0, 1.0, 0.0);
                        maxDist = distance;
                        attenuation = light_distance_attenuation(light, distance) * light_spot_attenuation(light, l);
                    }

                    if (attenuation <= 0.0)
                    {
                        continue;
                    }

                    float NdotL_raw = dot(n, l);
#ifdef NOX_CUSTOM_LIT
                    // A Custom Lit surface gets the lights it faces away from too (wrap lighting, rims), in shadow (its own side).
                    if (NdotL_raw <= 0.0)
                    {
                        directLighting += custom_lit_light(customPixel.slot, customSurface,
                                                           custom_lit_make_light(l, light.color.rgb * light.color.w * attenuation, 0.0, maxDist, min(lightType, 3u)));
                        continue;
                    }
                    const bool backLit;
#else
                    const float NdotL_signed = NdotL_raw;
                    bool isDoubleSided = gbuffer_double_sided(materialSample.a);
                    const bool backLit = isDoubleSided && !subsurface && NdotL_raw < 0.0;
                    if (backLit)
                    {
                        // Translucent thin cloth / foliage: the light behind comes through by the material's diffuse transmission
                        NdotL_raw = -NdotL_raw * gbuffer_back_light(materialSample.a);
                    }

                    if (NdotL_raw <= 0.0 && !subsurface && !areaLight)
                    {
                        continue;
                    }
#endif

                    // The side of the surface the light is on (an area light may stand behind the plane at its centre and still reach over it).
                    const float3 lightSideNormal = (!areaLight && dot(n, l) < 0.0) ? -n : n;
                    float lightShadow = 1.0;
                    bool shadowMapped; // by a shadow map: contact shadows add the detail its texels miss
                    const uint shadowPlace = lamp_shadow_place(ubo, i);
                    const uint shadowBits = shadowPlace < 16u ? lamp_shadow_bits(lampShadows, shadowPlace) : 0u;
                    if (i == ubo.shadowMaskLightIndex && shadowMaskValid && (rtShadows || sunShadowMaps))
                    {
                        shadowMapped = sunShadowMaps && shadowBits == 0u;
                        // The sun (the first directional light) uses the shadow mask -- behind a leaf too: the mask looks a double-sided
                        // surface up from the side the sun is on (ShadowMask.slang, ShadowMapResolve.slang).
                        lightShadow = shadowBits != 0u ? shadowFactor * (float(shadowBits - 1u) / 14.0) : shadowFactor; // (the bits: its contact shadow)
                    }
                    else if (shadowBits != 0u)
                        lightShadow = float(shadowBits - 1u) / 14.0;
                    else if (!allowShadowLookups)
                        lightShadow = shadowPlace < 16u ? 0.0 : 1.0; // (no bits: the pass found the surface facing away from it)
                    else if (allowShadowLookups && allowLocalShadows && lightType != 0 && local_light_shadow_map(ubo, i, light, worldPos, lightSideNormal, l, shadowMapNoise, lightShadow))
                    {
                        // A local light's shadow map (Settings > Local Light Shadows: Shadow Maps) instead of its shadow ray.
                        shadowMapped = true;
                    }
                    else if (areaLight)
                    {
                        // Its shadow rays; over the shadow-ray budget: unshadowed.
                        if (light_casts_shadows(light) && light_shadow_priority(light, worldPos) >= shadowThreshold)
                            lightShadow = rect_light_visibility(ubo, light, worldPos, worldPos + n * raster_surface_bias(ubo, worldPos, 0.02 * ubo.unitsPerMeter),
                                                                uint2(pixelCoord), pushConstant.frameIndex, allowRayQuery);
                    }
                    else if (rtShadows && light_casts_shadows(light))
                    {
                        if (backLit && i == ubo.shadowMaskLightIndex)
                        {
                            // The sun behind a leaf without the mask: its own ray from the back side, whatever the shadow-ray budget.
                            if (trace_shadow_ray(ubo, worldPos - n * (0.02 * ubo.unitsPerMeter), l, maxDist, allowRayQuery))
                                lightShadow = 0.0;
                        }
                        else if ((lightType == 0 || (attenuation * light.color.w > 0.001)) &&
                                 (shadowThreshold <= 0.0 || light_shadow_priority(light, worldPos) >= shadowThreshold))
                        {
                            // Any additional directional lights (moon, secondary suns) or any punctual light within range
                            float3 shadowNormal = (dot(n, l) < 0.0) ? -n : n;
                            float3 shadowOrigin = worldPos + shadowNormal * raster_surface_bias(ubo, worldPos, 0.02 * ubo.unitsPerMeter);
                            // Keep the single center ray for the default. Sample the source disc only on request.
                            uint count = (lightType == 1u || lightType == 2u) ? clamp(uint(light.spotParams.w), 1u, 16u) : 1u;
                            if (count > 1u)
                            {
                                float visible = 0.0;
                                [loop]
                                for (uint j = 0; j < count; ++j)
                                {
                                    const float2 uv = float2((float(j) + 0.5) / float(count), frac(shadowMapNoise + float(j) * 0.618033989));
                                    const LightPointSample sample = sample_light_point(light, shadowOrigin, uv);
                                    visible += trace_shadow_ray(ubo, shadowOrigin, sample.direction, sample.distance, allowRayQuery) ? 0.0 : 1.0;
                                }
                                lightShadow = visible / float(count);
                            }
                            else if (trace_shadow_ray(ubo, shadowOrigin, l, maxDist, allowRayQuery))
                                lightShadow = 0.0;
                        }
                    }

                    // Contact shadows (Settings > Contact Shadows) on what a shadow map lit.
                    if (allowShadowLookups && shadowMapped && lightShadow > 0.0 && ubo.contactShadowLength > 0.0)
                        lightShadow *= contact_shadow(ubo, depthTex, pushConstant.viewportSize, worldPos, lightSideNormal, l, maxDist,
                                                      frac(shadowMapNoise + 0.5));

                    if (areaLight)
                    {
                        directLighting += rectLight * lightShadow;
                        continue;
                    }

                    float3 h = normalize(l + v);

                    float NdotL = clamp(NdotL_raw, 0.001, 1.0);
                    float NdotH = clamp(dot(n, h), 0.0, 1.0);
                    float LdotH = clamp(dot(l, h), 0.0, 1.0);
                    float VdotH = clamp(dot(v, h), 0.0, 1.0);

                    PBRInfo pbrInputs = PBRInfo(
                        NdotL,
                        NdotV,
                        NdotH,
                        LdotH,
                        VdotH,
                        perceptualRoughness,
                        metallic,
                        specularEnvironmentR0,
                        specularEnvironmentR90,
                        alphaRoughness,
                        diffuseColor,
                        specularColor
                    );

                    float3 lightRadiance = light.color.rgb * light.color.w * attenuation * lightShadow;
#ifdef NOX_CUSTOM_LIT
                    directLighting += custom_lit_light(customPixel.slot, customSurface,
                                                       custom_lit_make_light(l, light.color.rgb * light.color.w * attenuation, lightShadow, maxDist, min(lightType, 3u)));
#else
                    // Light through a leaf or cloth from behind is diffuse: no specular highlight on the side it leaves.
                    if (backLit)
                        directLighting += NdotL * lightRadiance * diffuse(pbrInputs);
                    else if (toon) // the light and its shadow banded together (ToonShading.slang)
                        directLighting += toon_direct_light(ubo, toonSettings, diffuseColor, baseColor, metallic, n, v, l, NdotL, lightShadow,
                                                            light.color.rgb * light.color.w * attenuation);
                    else if (subsurface) // wrap diffuse + backlit transmission scatter (SubsurfaceShading.slang, step R1)
                        directLighting += subsurface_direct_light(subsurfaceSettings, pbrInputs, n, v, l, NdotL_signed, lightShadow,
                                                                  light.color.rgb * light.color.w * attenuation);
                    else if (hasLobes)
                        directLighting += evaluateDirectLightLobes(ubo, pbrInputs, lobeShading, n, v, l, lightRadiance);
                    else
                        directLighting += evaluateDirectLight(pbrInputs, lightRadiance);
#endif
                }
            }
        }

        // AO Light Affect (step R2, Godot's AO_LIGHT_AFFECT): how much the material's own AO darkens direct light as well as ambient.
        const float aoLightAffect = saturate(emissionSample.a);
        if (aoLightAffect > 0.0)
            directLighting *= lerp(1.0, albedoSample.a, aoLightAffect);

#ifdef NOX_CUSTOM_LIT
        // The ambient as a white matte surface (diffuse) and a perfect mirror of this roughness (F0 = F90 = 1) receive it: what the
        // Material Shader's ambient() gets (CustomLitAmbient). The occlusion is the shader's to apply (CustomLitSurface::occlusion).
        diffuseColor = float3(1.0);
        specularColor = float3(1.0);
        specularEnvironmentR0 = float3(1.0);
        specularEnvironmentR90 = float3(1.0);
#endif
        // 7. Image-Based Lighting (IBL) & Decoupled RT Reflections
        // The lobes' ambient: the film's Fresnel at this view angle as the split sum's F0 (so environment, GI and reflections all
        // see it), an anisotropic surface's environment along its bent reflection.
        float3 environmentReflection = reflection;
        if (hasLobes)
        {
            if (lobeShading.lobes.iridescence > 0.0)
            {
                specularColor = lerp(specularColor, schlick_to_f0(lobeShading.iridescenceFresnel, NdotV), lobeShading.lobes.iridescence);
                specularEnvironmentR0 = specularColor;
            }
            environmentReflection = lobe_reflection(lobeShading, n, v, perceptualRoughness);
        }
        PBRInfo iblInputs = PBRInfo(
            1.0,
            NdotV,
            1.0,
            1.0,
            1.0,
            perceptualRoughness,
            metallic,
            specularEnvironmentR0,
            specularEnvironmentR90,
            alphaRoughness,
            diffuseColor,
            specularColor
        );
        // The raster probe volume (Diffuse GI: Raster Probe Volume): the 8 surrounding probes, blended by a pass of their own, for both
        // reflections (sky visibility + occluded room bounce) and diffuse irradiance below.
        IrradianceVolumeLight volumeSample;
        const bool hasVolumeSample = pushConstant.lightProbeRedIndex != 0xFFFFFFFF &&
                                     light_probe_lookup(ubo, uint4(pushConstant.lightProbeRedIndex, pushConstant.lightProbeGreenIndex,
                                                                   pushConstant.lightProbeBlueIndex, pushConstant.lightProbeSkyIndex),
                                                        pushConstant.lightProbeWeightIndex, effectUV, n, environmentReflection, volumeSample);
        float volumeSkyVisibility = 1.0;
        float3 volumeOccludedRadiance = float3(0.0);
        if (hasVolumeSample)
        {
            volumeSkyVisibility = lerp(1.0, volumeSample.skyVisibility, volumeSample.weight);
            volumeOccludedRadiance = volumeSample.reflected;
        }
        IBLResult ibl = getIBLContributionOccluded(ubo, iblInputs, n, environmentReflection, occlusion, worldPos, volumeSkyVisibility,
                                                   volumeOccludedRadiance); // the reflection probes too
        float3 ambientDiffuse = ibl.diffuse;
        if (subsurface)
            ambientDiffuse += subsurface_ambient_scatter(subsurfaceSettings, ibl.diffuse, occlusion);
        float3 ambientSpecular = ibl.specular;

        float specularOcclusion = 1.0;
        float3 screenProbeIrradiance = float3(0.0); // the screen probes' irradiance (rough reflections take it in place of the sky)
        bool hasScreenProbeIrradiance;
        // Diffuse Global Illumination: screen probes (ScreenProbeIntegrate.slang), ReSTIR GI (Screen-Space Resampling) or DDGI Probes
        if (allowRareInputs && pushConstant.diffuseGIMode == 3 && pushConstant.screenProbeGITextureIndex != 0xFFFFFFFF)
        {
            Texture2D screenProbeTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.screenProbeGITextureIndex, 0));
            screenProbeIrradiance = screenProbeTex.Load(int3(pixelCoord, 0)).rgb;
            hasScreenProbeIrradiance = true;
            ambientDiffuse = screenProbeIrradiance * diffuseColor;

            // The sky's reflection only as far as the sky reaches this surface (indoors it does not).
            const float giLuma = dot(screenProbeIrradiance, float3(0.2126, 0.7152, 0.0722));
            specularOcclusion = saturate(giLuma / skyIrradianceLuma(ubo, n));
            ambientSpecular *= specularOcclusion;

            // A rough reflection's wide lobe sees about the light around the surface, not the sky: the GI in place of the
            // environment's reflection, more so the rougher (RT reflections, where they run, replace both for the smoother below).
            if (ubo.brdfLutIndex != 0xFFFFFFFF)
            {
                SamplerState samplerBrdf = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_BRDFLUT, 0));
                Texture2D brdfTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.brdfLutIndex, 0));
                const float2 brdf = brdfTex.SampleLevel(samplerBrdf, float2(NdotV, 1.0 - perceptualRoughness), 0).rg;
                const float3 giSpecular = screenProbeIrradiance * (specularColor * brdf.x + specularEnvironmentR90 * brdf.y);
                ambientSpecular = lerp(ambientSpecular, giSpecular, smoothstep(0.35, 0.8, perceptualRoughness));
            }
        }
        else if (allowRareInputs && (pushConstant.diffuseGIMode == 2 || debugMode == 16) && pushConstant.restirGIDiffuseTextureIndex != 0xFFFFFFFF)
        {
            Texture2D restirTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.restirGIDiffuseTextureIndex, 0));
            float3 restirDiffuse = NRD_UnpackSignal(pushConstant.restirGIDenoiserMode, restirTex.Load(int3(pixelCoord, 0)));
            ambientDiffuse = restirDiffuse * diffuseColor;

            // Prevent outdoor skybox specular from leaking onto dark indoor surfaces
            float restirLuma = dot(restirDiffuse, float3(0.2126, 0.7152, 0.0722));
            specularOcclusion = saturate(restirLuma / skyIrradianceLuma(ubo, n) + 0.15);
            ambientSpecular *= specularOcclusion;
        }
        else if (pushConstant.diffuseGIMode == 4)
        {
            // The irradiance volume (Diffuse GI: Raster Probe Volume, no rays): inside its box, over the environment's irradiance.
            if (hasVolumeSample)
            {
                const float3 volumeIrradiance = volumeSample.diffuse;
                ambientDiffuse = lerp(ambientDiffuse, volumeIrradiance * diffuseColor, volumeSample.weight);
                specularOcclusion = volumeSkyVisibility;
            }
        }
        else if (allowDDGI && (pushConstant.diffuseGIMode == 1 || ubo.enableDDGI != 0) && ubo.ddgiIrradianceTextureIndex != 0xFFFFFFFF && ubo.ddgiDistanceTextureIndex != 0xFFFFFFFF)
        {
            Texture2D ddgiIrrTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.ddgiIrradianceTextureIndex, 0));
            Texture2D ddgiDistTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.ddgiDistanceTextureIndex, 0));
            SamplerState ddgiSampler = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));

            // The probe weights follow the flat surface, not its normal map (DDGICommon.slang).
            const float3 geometricNormal = ddgi_geometric_normal(depthTex, int2(pixelCoord), pushConstant.viewportSize, pushConstant.invViewProj, worldPos, n);
            float3 ddgiIrradiance = sample_ddgi_diffuse_surface(ubo, worldPos, n, geometricNormal, normalize(ubo.cameraWorldPos.xyz - worldPos),
                                                                ddgiIrrTex, ddgiDistTex, ddgiSampler);
            ambientDiffuse = ddgiIrradiance * diffuseColor;

            // Prevent outdoor skybox specular from leaking onto dark indoor surfaces
            float ddgiLuma = dot(ddgiIrradiance, float3(0.2126, 0.7152, 0.0722));
            specularOcclusion = saturate(ddgiLuma / skyIrradianceLuma(ubo, n));
            ambientSpecular *= specularOcclusion;
        }

        // Underground in a voxel world (VX3): the ambient light so far -- the sky's, the probes' -- as much as the sky reaches the point
        // (voxel_sky_visibility: the bricks' sky light; a cave dug after the probes were captured stays dark). SSGI and the reflections
        // below are light really found on screen or by rays.
        if (allowRareInputs && ubo.voxelWorldReference != 0)
        {
            const float voxelSkyVisibility = voxel_sky_visibility(voxel_world(ubo), worldPos, n);
            ambientDiffuse *= voxelSkyVisibility;
            ambientSpecular *= voxelSkyVisibility;
            specularOcclusion *= voxelSkyVisibility;
        }

        // Screen-space GI (Settings > Screen-Space GI): the light its rays found on screen, the frame's other ambient for the share
        // that found nothing (SSGI.slang: rgb is already irradiance / pi times the hit share).
        if (pushConstant.ssgiTextureIndex != 0xFFFFFFFF)
        {
            Texture2D ssgiTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.ssgiTextureIndex, 0));
            const float4 ssgi = ssgiTex.Load(int3(pixelCoord, 0));
            ambientDiffuse = ssgi.rgb * diffuseColor + saturate(1.0 - ssgi.a) * ambientDiffuse;
            // Its rays that hit something close by did not reach the sky: the environment's reflection held back as much (indoors most
            // do -- the walls and floors no longer mirror the sky), as the RT GI modes hold it back by their irradiance. SSR, below,
            // puts back what is really reflected where it finds it.
            const float skyOcclusion = 1.0 - 0.85 * saturate(ssgi.a);
            specularOcclusion *= skyOcclusion;
            ambientSpecular *= skyOcclusion;
        }

        // Sample Decoupled RT Reflection (Denoised via NRD REBLUR/RELAX or Raw 1-SPP)
        float3 reflColor = float3(0.0);
        float3 rtRadiance = float3(0.0); // the reflection's radiance, its sky share held back as the environment's (for the coat too)
        uint reflDenoiserMode = (pushConstant.nrdShadowsEnabled >> 1) & 3;
        // As far as Reflection.slang traces (RTReflectionMaxRoughness, shaderIO.h).
        const float maxRoughness = RTReflectionMaxRoughness;
        // The reflection is traced for the reflection layer (gbuffer_reflection_layer: the clear coat's blend where there is one).
        float3 reflectionNormal = n;
        float reflectionRoughness = perceptualRoughness;
        gbuffer_reflection_layer(lobes, reflectionNormal, reflectionRoughness);
        const bool reflectionTraced = allowRareInputs && ubo.enableRTReflections != 0 && reflectionRoughness < maxRoughness && ubo.brdfLutIndex != 0xFFFFFFFF;
        bool hasRTReflection = reflectionTraced && perceptualRoughness < maxRoughness;
        if (hasRTReflection)
        {
            Texture2D reflTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.reflectionTextureIndex, 0));
            float4 reflSample = reflTex.Load(int3(pixelCoord, 0));
            reflColor = NRD_UnpackSignal(reflDenoiserMode, reflSample);

            SamplerState samplerBrdf = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_BRDFLUT, 0));
            Texture2D brdfTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.brdfLutIndex, 0));
            float3 brdf = brdfTex.SampleLevel(samplerBrdf, float2(NdotV, 1.0 - perceptualRoughness), 0.0).rgb;

            // Specular Fresnel factor: only ~0.04 (4%) for dielectrics (plants, stone), ~0.9-1.0 for metals
            float3 specularFactor = specularColor * brdf.x + specularEnvironmentR90 * brdf.y; // F90 as the IBL's (getIBLContribution)

            // Where the reflection rays went to the sky (Reflection.slang: a miss's hit distance is reflection_miss_distance), indoors or
            // in the dark the sky's light is held back like the environment's (specularOcclusion). The hit distance is in world units
            // raw and with RELAX, normalized (0..1, a miss near 1) with REBLUR; denoised it blends between hits and misses, so the weight
            // is smooth instead of an on / off step (a fixed 1000 used to switch it per pixel with RELAX in a cm project, and never with
            // REBLUR).
            const float skyShare = reflDenoiserMode == 1 ? smoothstep(0.85, 0.98, reflSample.a)
                                                         : smoothstep(0.25, 0.9, reflSample.a / reflection_miss_distance(ubo));
            rtRadiance = reflColor * lerp(1.0, specularOcclusion, skyShare);
            const float3 rtSpecular = rtRadiance * specularFactor;

            // Smooth fade out into environment IBL as roughness reaches maxRoughness
            float rtWeight = saturate((maxRoughness - perceptualRoughness) / 0.15);
            ambientSpecular = lerp(ambientSpecular, rtSpecular, rtWeight);
        }

        // Screen-space reflections (Settings > Screen-Space Reflections) where the RT ones do not run: the reflected scene where SSR
        // found it, the environment / probes where its confidence is low (SSR.slang; premultiplied: rgb is light x confidence). Its
        // radiance is the lit scene: no sky occlusion.
        float ssrConfidence = 0.0; // (debug view 24)
        if (!hasRTReflection && pushConstant.ssrTextureIndex != 0xFFFFFFFF && ubo.brdfLutIndex != 0xFFFFFFFF)
        {
            Texture2D ssrTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.ssrTextureIndex, 0));
            const float4 ssr = ssrTex.Load(int3(pixelCoord, 0));
            ssrConfidence = saturate(ssr.a);
            if (ssr.a > 0.0)
            {
                SamplerState samplerBrdf = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_BRDFLUT, 0));
                Texture2D brdfTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.brdfLutIndex, 0));
                const float3 brdf = brdfTex.SampleLevel(samplerBrdf, float2(NdotV, 1.0 - perceptualRoughness), 0.0).rgb;
                const float3 specularFactor = specularColor * brdf.x + specularEnvironmentR90 * brdf.y;
                ambientSpecular = ambientSpecular * (1.0 - saturate(ssr.a)) + ssr.rgb * specularFactor;
            }
        }

        // The coat's and the sheen's ambient over the base's (lobe_ambient): each lobe's environment at its own roughness, held back
        // as the base's is (the specular occlusion; rough ones take the screen probes' GI), the coat the traced reflection where
        // there is one.
        if (hasLobes && (lobeShading.lobes.coat > 0.0 || (lobes.flags & MaterialLobeSheen) != 0u))
        {
            float3 sheenRadiance = float3(0.0);
            if ((lobes.flags & MaterialLobeSheen) != 0u)
            {
                sheenRadiance = prefilteredRadiance(ubo, reflection, lobes.sheenRoughness) *
                                iblSpecularOcclusion(NdotV, occlusion, lobes.sheenRoughness) * specularOcclusion;
                if (hasScreenProbeIrradiance)
                    sheenRadiance = lerp(sheenRadiance, screenProbeIrradiance, smoothstep(0.35, 0.8, lobes.sheenRoughness));
            }
            float3 coatRadiance = float3(0.0);
            if (lobeShading.lobes.coat > 0.0)
            {
                const float coatRoughness = clamp(lobes.coatRoughness, c_MinRoughness, 1.0);
                coatRadiance = prefilteredRadiance(ubo, normalize(reflect(-v, lobes.coatNormal)), coatRoughness) *
                               iblSpecularOcclusion(lobeShading.coatNdotV, occlusion, coatRoughness) * specularOcclusion;
                if (hasScreenProbeIrradiance)
                    coatRadiance = lerp(coatRadiance, screenProbeIrradiance, smoothstep(0.35, 0.8, coatRoughness));
                if (reflectionTraced && coatRoughness < maxRoughness)
                {
                    if (!hasRTReflection) // the base too rough for it: read here
                    {
                        Texture2D reflTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.reflectionTextureIndex, 0));
                        const float4 reflSample = reflTex.Load(int3(pixelCoord, 0));
                        reflColor = NRD_UnpackSignal(reflDenoiserMode, reflSample);
                        const float skyShare = reflDenoiserMode == 1 ? smoothstep(0.85, 0.98, reflSample.a)
                                                                     : smoothstep(0.25, 0.9, reflSample.a / reflection_miss_distance(ubo));
                        rtRadiance = reflColor * lerp(1.0, specularOcclusion, skyShare);
                    }
                    coatRadiance = lerp(coatRadiance, rtRadiance, saturate((maxRoughness - coatRoughness) / 0.15));
                }
            }
            ambientDiffuse *= lobe_ambient(ubo, lobeShading, float3(1.0), float3(0.0), float3(0.0), NdotV);
            ambientSpecular = lobe_ambient(ubo, lobeShading, ambientSpecular, coatRadiance, sheenRadiance, NdotV);
        }

        float3 iblColor = ambientDiffuse + ambientSpecular;

        // Debug 24: where each pixel's reflection comes from -- green: the RT reflection or SSR found it, yellow: the room's light
        // from the raster probe volume (SSR missed, sky hidden), red: the sky / environment (SSR missed, the probes see sky that way
        // or there is no volume). Blended by how much of each.
        if (debugMode == 24)
        {
            const float found = hasRTReflection ? 1.0 : ssrConfidence;
            const float3 missed = lerp(float3(1.0, 0.85, 0.1), float3(1.0, 0.1, 0.1), saturate(volumeSkyVisibility));
            return float4(lerp(missed, float3(0.1, 1.0, 0.2), found) * (0.35 + 0.65 * saturate(1.0 - perceptualRoughness)), 1.0);
        }
        // Debug 25: the reflections alone (the ambient specular: RT / SSR / probes / volume / environment, as lit).
        if (debugMode == 25)
            return float4(ambientSpecular, 1.0);

        // =========================================================================
        // DEBUG OUTPUT SELECTION
        // =========================================================================
        // Mode 1: Base Color (Matching Sascha Willems Inputs -> Base color)
        if (debugMode == 1 || debugMode == 20 || debugMode == 21 || debugMode == 23) // 20/21/23: colors written by the G-buffer
        {
            return float4(albedoSample.rgb, 1.0);
        }

        // Mode 2: Normal Input Texture (Matching Sascha Willems Inputs -> Normal)
        // Renders the raw periwinkle blue/purple normal map texture with scratches!
        if (debugMode == 2)
        {
            float3 normInput = normalSample.rgb;
            // Sascha Willems material_pbr.frag:367 applies SRGBtoLINEAR(outColor)
            return float4(pow(normInput, 2.2), 1.0);
        }

        // Mode 3: Occlusion (Matching Sascha Willems Inputs -> Occlusion)
        if (debugMode == 3)
        {
            float ao = albedoSample.a;
            return float4(pow(ao, 2.2), pow(ao, 2.2), pow(ao, 2.2), 1.0);
        }

        // Mode 4: Emissive (Matching Sascha Willems Inputs -> Emissive)
        if (debugMode == 4)
        {
            return float4(emissionSample.rgb, 1.0);
        }

        // Mode 5: Metallic (Matching Sascha Willems Inputs -> Metallic)
        if (debugMode == 5)
        {
            float m = materialSample.g;
            return float4(pow(m, 2.2), pow(m, 2.2), pow(m, 2.2), 1.0);
        }

        // Mode 6: Roughness (Matching Sascha Willems Inputs -> Roughness)
        if (debugMode == 6)
        {
            float r = materialSample.r;
            return float4(pow(r, 2.2), pow(r, 2.2), pow(r, 2.2), 1.0);
        }

        // Mode 7: Perturbed World Shading Normal (3D Directional Rainbow Sphere)
        if (debugMode == 7)
        {
            float3 n = normalize(normalSample.rgb);
            return float4(n * 0.5 + 0.5, 1.0);
        }

        // Mode 8: Direct Analytical Lights Only (HDR)
        if (debugMode == 8)
        {
            return float4(directLighting, 1.0);
        }

        // Mode 9: IBL (Ambient) Only (HDR)
        if (debugMode == 9)
        {
            return float4(iblColor, 1.0);
        }

        // Mode 10: Reconstructed World Position
        if (debugMode == 10)
        {
            return float4(frac(worldPos), 1.0);
        }

        // Mode 11: Entity ID
        if (debugMode == 11)
        {
            Texture2D<int4> entityTex = Texture2D<int4>.Handle(uint2(ubo.imageHeapIndexOffset + ubo.entityGBufferTextureIndex, 0));
            int entityID = entityTex.Load(int3(pixelCoord, 0)).r;
            return float4(idToColor(entityID), 1.0);
        }

        // Mode 13: RT Shadow Mask (White = Lit, Black = Shadowed)
        if (debugMode == 13)
        {
            return float4(shadowFactor, shadowFactor, shadowFactor, 1.0);
        }

        // Mode 14: RT Reflections Debug View (Hit Radiance or Denoised Reflection)
        if (debugMode == 14)
        {
            return float4(reflColor, 1.0);
        }

        // Mode 16: Indirect Diffuse GI Only (DDGI Probes)
        if (debugMode == 16)
        {
            return float4(ambientDiffuse, 1.0);
        }

        // In water the sky's light is dimmed on its way down.
        const float3 skyThroughWater = allowRareInputs ? water_skylight(ubo, worldPos) : float3(1.0);
        ambientDiffuse *= skyThroughWater;
        ambientSpecular *= skyThroughWater;

        // =========================================================================
        // Mode 0: FULL PBR LIT SCENE (Direct + IBL + AO + Emission + Reflections)
        // =========================================================================
        // Ambient occlusion darkens the ambient diffuse only: the direct light has its shadows, the ambient specular its own
        // specular occlusion (getIBLContribution, the GI's above). Multiplying everything by it darkened lit surfaces and, with
        // half-resolution RTAO cycling through the pixels of each block, made the whole image flicker with it.
#ifdef NOX_CUSTOM_LIT
        float3 finalColor = directLighting + custom_lit_ambient(customPixel.slot, customSurface, custom_lit_make_ambient(ambientDiffuse, ambientSpecular));
#else
        float3 finalColor = directLighting + ambientDiffuse * occlusion + ambientSpecular;
#endif
        lit.light = finalColor;
        lit.transmittance = 1.0;
        finalColor += emissionSample.rgb;
        const float3 toSurface = worldPos - ubo.cameraWorldPos.xyz;
        const float surfaceDistance = length(toSurface);
        if (allowRareInputs)
        {
            const float4 aerial = aerialPerspectiveTerms(pushConstant.aerialPerspectiveTextureIndex, pushConstant.aerialPerspectiveKmPerUnit, uv, surfaceDistance);
            finalColor = finalColor * aerial.a + aerial.rgb;
            lit.transmittance = aerial.a;
        }
        float fogTransmittance;
        finalColor = applyHeightFog(ubo, finalColor, toSurface / max(surfaceDistance, 1e-6), surfaceDistance, allowRareInputs, fogTransmittance);
        lit.transmittance *= fogTransmittance;

        return float4(finalColor, 1.0);
    }

    float4 evaluateDeferredLighting(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant,
        bool allowRayQuery,
        bool allowDDGI = true,
        bool allowLocalShadows = true,
        bool allowAreaLights = true,
        bool allowExtendedShading = true,
        bool allowDebugViews = true,
        uint pixelClass = PixelsAll,
        bool allowShadowLookups = true,
        bool allowRareInputs = true
    )
    {
        LitSurface lit;
        return evaluateDeferredLighting(input.pos.xy, pushConstant, allowRayQuery, allowDDGI, allowLocalShadows, allowAreaLights, allowExtendedShading,
                                        allowDebugViews, pixelClass, allowShadowLookups, allowRareInputs, lit);
    }

    // Two files are compiled from this one: this file for the frames with rays, DeferredLightingRaster.slang (NOX_NO_RAYS) for the others.
#if !defined(NOX_NO_RAYS) || defined(NOX_CUSTOM_LIT)
    [shader("fragment")]
    float4 fragMain(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
#ifdef NOX_NO_RAYS
        return evaluateDeferredLighting(input, pushConstant, false);
#else
        return evaluateDeferredLighting(input, pushConstant, true);
#endif
    }
#endif

#if !defined(NOX_CUSTOM_LIT) && defined(NOX_NO_RAYS)
    [shader("fragment")]
    float4 fragMainNoRT(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false);
    }

    // No rays, no DDGI, no debug views: the pixels of the plain model, then the ones with more.
    [shader("fragment")]
    float4 fragMainRasterPlain(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false, false, true, true, false, false, PixelsPlain);
    }

    // The same without the rect and disc lights' shading: while the frame has none (Renderer::frameHasAreaLights). It needs fewer registers,
    // so the GPU works on more pixels at a time.
    [shader("fragment")]
    float4 fragMainRasterPlainNoArea(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false, false, true, false, false, false, PixelsPlain);
    }

    [shader("fragment")]
    float4 fragMainRasterExtended(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false, false, true, true, true, false, PixelsExtended);
    }

    // The three with the lamps' shadows from the pass before (LampShadows.slang). The lookups' code alone, also where it never ran, took a
    // sixth of the pass: its registers are every pixel's.
    [shader("fragment")]
    float4 fragMainShadowedPlain(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false, false, true, true, false, false, PixelsPlain, false);
    }

    [shader("fragment")]
    float4 fragMainShadowedPlainNoArea(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false, false, true, false, false, false, PixelsPlain, false);
    }

    // Plain pixels of a frame without water, clouds, sky haze, voxel world and ray traced inputs (allowRareInputs).
    [shader("fragment")]
    float4 fragMainShadowedIndoor(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false, false, true, true, false, false, PixelsPlain, false, false);
    }

    [shader("fragment")]
    float4 fragMainShadowedIndoorNoArea(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false, false, true, false, false, false, PixelsPlain, false, false);
    }

    [shader("fragment")]
    float4 fragMainShadowedExtended(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false, false, true, true, true, false, PixelsExtended, false);
    }

    [shader("fragment")]
    float4 fragMainRasterLean(
        MSOutput input,
        uniform PushConstantDeferredLighting pushConstant
    ) : SV_Target0
    {
        return evaluateDeferredLighting(input, pushConstant, false, false, false, false, false, false);
    }

    // Variable Rate Lighting: the same light for the pixels of LightingRate.slang's list. What shares a pixel's light differs from it in
    // colour and glow only, and takes both from its own surface.
    void light_listed_pixel(uint index, uniform PushConstantDeferredLighting pushConstant, bool allowAreaLights, bool allowShadowLookups, bool allowRareInputs)
    {
        BufferRef<uint> pixels = BufferRef<uint>(pushConstant.pixelsReference);
        if (index >= pixels[0])
            return;
        const uint entry = pixels[1u + index];
        const uint2 pixel = uint2(entry & 0x1FFFu, (entry >> 13u) & 0x1FFFu);
        const uint rate = entry >> 26u;
        LitSurface lit;
        float4 color = evaluateDeferredLighting(float2(pixel) + 0.5, pushConstant, false, false, true, allowAreaLights, false, false, PixelsPlain,
                                                allowShadowLookups, allowRareInputs, lit);
        if (color.a < 0.0)
            color = float4(0.0, 0.0, 0.0, 1.0);
        RWTexture2D<float4> output = RWTexture2D<float4>.Handle(uint2(pushConstant.outputIndex, 0));
        output[pixel] = color;
        if (rate == LIGHTING_RATE_SINGLE)
            return;

        UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
        Texture2D albedoTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.gbufferAlbedoIndex, 0));
        Texture2D emissionTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.gbufferEmissionIndex, 0));
        const float3 albedo = albedoTex.Load(int3(int2(pixel), 0)).rgb + 0.04; // (what a surface without colour still reflects)
        const float3 emission = emissionTex.Load(int3(int2(pixel), 0)).rgb;
        for (uint other = 1u; other < 4u; ++other)
        {
            if ((other & ~rate) != 0u)
                continue;
            const uint2 neighbour = pixel ^ uint2(other & 1u, other >> 1u);
            const float3 ratio = (albedoTex.Load(int3(int2(neighbour), 0)).rgb + 0.04) / albedo;
            const float3 change = lit.light * (ratio - 1.0) + emissionTex.Load(int3(int2(neighbour), 0)).rgb - emission;
            output[neighbour] = float4(max(color.rgb + change * lit.transmittance, 0.0), 1.0);
        }
    }

    [shader("compute")]
    [numthreads(LIGHTING_RATE_GROUP, 1, 1)]
    void computeRasterPlain(uint3 id : SV_DispatchThreadID, uniform PushConstantDeferredLighting pushConstant)
    {
        light_listed_pixel(id.x, pushConstant, true, true, true);
    }

    [shader("compute")]
    [numthreads(LIGHTING_RATE_GROUP, 1, 1)]
    void computeRasterPlainNoArea(uint3 id : SV_DispatchThreadID, uniform PushConstantDeferredLighting pushConstant)
    {
        light_listed_pixel(id.x, pushConstant, false, true, true);
    }

    [shader("compute")]
    [numthreads(LIGHTING_RATE_GROUP, 1, 1)]
    void computeShadowedPlain(uint3 id : SV_DispatchThreadID, uniform PushConstantDeferredLighting pushConstant)
    {
        light_listed_pixel(id.x, pushConstant, true, false, true);
    }

    [shader("compute")]
    [numthreads(LIGHTING_RATE_GROUP, 1, 1)]
    void computeShadowedPlainNoArea(uint3 id : SV_DispatchThreadID, uniform PushConstantDeferredLighting pushConstant)
    {
        light_listed_pixel(id.x, pushConstant, false, false, true);
    }

    [shader("compute")]
    [numthreads(LIGHTING_RATE_GROUP, 1, 1)]
    void computeShadowedIndoor(uint3 id : SV_DispatchThreadID, uniform PushConstantDeferredLighting pushConstant)
    {
        light_listed_pixel(id.x, pushConstant, true, false, false);
    }

    [shader("compute")]
    [numthreads(LIGHTING_RATE_GROUP, 1, 1)]
    void computeShadowedIndoorNoArea(uint3 id : SV_DispatchThreadID, uniform PushConstantDeferredLighting pushConstant)
    {
        light_listed_pixel(id.x, pushConstant, false, false, false);
    }
#endif
