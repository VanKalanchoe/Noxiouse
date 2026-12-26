// Fragment stage for lit, alpha-blended (AlphaMode::Blend, non-Unlit) transparent objects.
// Mesh/Task stages are shared with the opaque forward-unlit pipeline (Material_PBR_MeshTask.slang
// / Material_PBR_Mesh.slang's meshMain, unchanged) - only this fragment stage is new.
//
// Deferred rendering (vis-buffer + G-buffer + DeferredLighting.slang, the real lighting path this
// engine uses) can't light transparent objects - a G-buffer only holds one surface per pixel, and
// blended layers need to draw after the opaque scene is already lit. That's not specific to this
// engine, every deferred renderer needs a forward pass for transparency. This shader IS that
// forward pass, but it does NOT reimplement lighting - it #includes PBRLighting.slang, the exact
// same BRDF/IBL functions DeferredLighting.slang itself uses, so there is one lighting
// implementation shared between the deferred opaque path and this forward one, not two. Without
// this, Blend objects fell back to Material_Unlit_Mesh.slang's flat baseColor pass-through (zero
// lighting math), which made them look like they were glowing/self-lit next to properly shaded
// Opaque/Mask geometry.
//
// Shadows: no G-buffer for the RT shadow pass to run against, so this shader traces its own (forwardShadowed below): the
// strongest few lights of each pixel get one hard shadow ray through a ray query, while RT shadows are on.
//
// Refraction: what is behind glass comes from the lit scene's color pyramid (screen space, any roughness), and for smooth glass
// on the high rung from a traced ray (tracedRefraction below: through the mesh's own volume, then the scene).

#include "shaderIO.h"
#include "DDGICommon.slang"
#include "PBRLighting.slang"
#include "MaterialLobes.slang"
#include "ToonShading.slang"
#include "SubsurfaceShading.slang"
#include "CustomLit.slang"
// The Custom Lit build (CustomLit.slang; Renderer: the forward pipelines' Custom Lit variants) is this file compiled with NOX_CUSTOM_LIT by a
// generated file that first includes every Material Shader of the project (custom_lit_light / custom_lit_ambient by slot): a Custom Lit
// material's lights and ambient come from its shader there, every other material is shaded as always.
#include "MipFeedback.slang"
#include "RayHitShading.slang"
#include "HeightFog.slang"
#include "ShadowMaps.slang"
#include "LightGrid.slang"
#include "IrradianceVolumeCommon.slang"
#include "SSRCommon.slang"
#include "OITShared.slang"
#include "VoxelCommon.slang" // (the voxel world in the forward views: voxelForwardFragMain)

import Math;

// Matches the vertex output produced by Material_PBR_Mesh.slang's meshMain.
struct VSOutput
{
    float4 pos : SV_Position;
    float3 worldPos : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv0 : TEXCOORD2;
    float2 uv1 : TEXCOORD3;
    float4 color : TEXCOORD4; // vertex color (glTF COLOR_0)
    nointerpolation uint drawID : TEXCOORD5;
    nointerpolation int entityID : TEXCOORD6;
    float4 tangent : TEXCOORD7; // world tangent, w the bitangent handedness (Material_PBR_Mesh.slang)
#ifdef NOX_MATERIAL_GRAPH
    float3 localPos : TEXCOORD8; // the vertex before skinning and morphs (a graph's Local Position; Material_PBR_Mesh.slang writes it last)
    float4 vertexInterp0 : TEXCOORD9;
    float4 vertexInterp1 : TEXCOORD10;
    float4 vertexInterp2 : TEXCOORD11;
    float4 vertexInterp3 : TEXCOORD12;
#endif
};

static const float PBR_WORKFLOW_METALLIC_ROUGHNESS = 0.0;
static const float PBR_WORKFLOW_SPECULAR_GLOSSINESS = 1.0;

// The lights of a pixel that get a shadow ray: the strongest ones (every light would be a ray per light per pixel, and scenes
// have hundreds); the rest stay unshadowed.
static const uint ShadowedLightCount = 4;

// One shadow ray against the TLAS (ray query). Alpha-masked occluders are cut out like ShadowMask.slang does; blended and
// transmissive ones let the light through, so glass neither throws a black shadow nor shadows itself. Every candidate is
// decided here (glass and blended / masked surfaces are non-opaque instances in the TLAS; opaque ones the hardware accepts).
// NOX_NOINLINE: one copy of this secondary-ray code, called where it is needed, instead of being inlined into every caller -- the forward
// shader inlined it several times over (refraction -> hit shading -> lights -> shadow rays): a single 276,000-line function, 4.7 MB of
// SPIR-V for fragMain, 20 s in Slang and about 30 s in the GPU driver. With these six: 1.2 MB, 3 s (the main lighting stays inlined).
NOX_NOINLINE
bool forwardShadowed(UniformBufferObject ubo, float3 origin, float3 direction, float maxDistance)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.005 * ubo.unitsPerMeter;
    ray.TMax = maxDistance;

    RaytracingAccelerationStructure tlas = LoadTlas(ubo.tlasDeviceAddress);
    RayQuery<NOX_RAY_SKIP_BOXES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(tlas, NOX_RAY_SKIP_BOXES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, ray);
    NOX_RAY_BOXES(query, ray.TMax)

    BufferRef<GpuRayTracingInstance> rtInstances = BufferRef<GpuRayTracingInstance>(ubo.sceneRayTracingInstancesReference);
    SamplerState samp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_REPEAT, 0));
    while (query.Proceed())
    {
        NOX_RAY_BOX_CANDIDATE(ubo, query)
        GpuRayTracingInstance occluder = rtInstances[query.CandidateInstanceID()];
        if (occluder.alphaMode == 2 || ray_see_through(occluder.transmissionFactor, occluder.alphaMode))
            continue;
        if (occluder.alphaMode == 1 && RayHitAlphaTested(occluder))
        {
            uint primitive = query.CandidatePrimitiveIndex();
            float2 barycentrics = query.CandidateTriangleBarycentrics();
            const float2 uv = intersection_uv(occluder, primitive, barycentrics);
            if (RayHitCoverage(ubo, occluder, samp, uv, RayAlphaTestLod, primitive, barycentrics) < occluder.alphaCutoff)
                continue;
        }
        query.CommitNonOpaqueTriangleHit();
    }
    return NOX_RAY_HIT(query);
}

// Ray traced refraction (Hybrid_Renderer_Plan_2026-10.md §4 H3) for glass up to this roughness, fading into the screen-space one
// over the band below it: a single sharp ray stands for a rough lobe badly, the blurred pyramid does that better.
static const float RTRefractionFullRoughness = 0.08;
static const float RTRefractionMaxRoughness = 0.2;
// Total internal reflections a traced refraction follows inside a glass volume before it goes on as it is.
static const uint TracedRefractionMaxInternalBounces = 6;

// The closest hit along the ray: surfaces that let light through are passed (blended, transmissive) and alpha-masked ones cut out,
// as the shadow rays do. With `self` >= 0 (a ray inside that glass instance) its own surface counts too: its far side.
NOX_NOINLINE
bool traceRefractionRay(UniformBufferObject ubo, float3 origin, float3 direction, float maxDistance, int self, out uint instanceSlot,
                        out uint primitive, out float2 barycentrics, out float hitT)
{
    instanceSlot = 0;
    primitive = 0;
    barycentrics = float2(0.0);
    hitT = 0.0;

    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = maxDistance;

    RaytracingAccelerationStructure tlas = LoadTlas(ubo.tlasDeviceAddress);
    RayQuery<NOX_RAY_SKIP_BOXES> query;
    query.TraceRayInline(tlas, NOX_RAY_SKIP_BOXES, 0xFF, ray);
    NOX_RAY_BOXES(query, ray.TMax)

    BufferRef<GpuRayTracingInstance> rtInstances = BufferRef<GpuRayTracingInstance>(ubo.sceneRayTracingInstancesReference);
    SamplerState samp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_REPEAT, 0));
    while (query.Proceed())
    {
        NOX_RAY_BOX_CANDIDATE(ubo, query)
        const uint candidate = query.CandidateInstanceID();
        // Inside a glass volume: its own surface (where the ray leaves it), or anything solid inside it (a lamp's filament in its
        // bulb) -- not other glass, as everywhere else.
        if (self >= 0 && candidate == uint(self))
        {
            query.CommitNonOpaqueTriangleHit();
            continue;
        }
        GpuRayTracingInstance surface = rtInstances[candidate];
        if (surface.alphaMode == 2 || ray_see_through(surface.transmissionFactor, surface.alphaMode))
            continue;
        if (surface.alphaMode == 1 && RayHitAlphaTested(surface))
        {
            const float2 uv = intersection_uv(surface, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics());
            if (RayHitCoverage(ubo, surface, samp, uv, RayAlphaTestLod, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()) <
                surface.alphaCutoff)
                continue;
        }
        query.CommitNonOpaqueTriangleHit();
    }
    if (!NOX_RAY_HIT(query))
        return false;
    instanceSlot = query.CommittedInstanceID();
    primitive = NOX_RAY_HIT_PRIMITIVE(query);
    barycentrics = NOX_RAY_HIT_BARYCENTRICS(query);
    hitT = query.CommittedRayT();
    return true;
}

// The world-space normal of a hit, interpolated from its vertices.
float3 rayHitNormal(GpuRayTracingInstance surface, uint primitive, float2 barycentrics)
{
    uint i0 = primitive * 3 + 0, i1 = primitive * 3 + 1, i2 = primitive * 3 + 2;
    if (surface.indexBufferAddress != 0)
    {
        BufferRef<uint> indices = BufferRef<uint>(surface.indexBufferAddress);
        i0 = indices[i0];
        i1 = indices[i1];
        i2 = indices[i2];
    }
    const float3 local = LoadRayTracingVertex(surface, i0).normal * (1.0 - barycentrics.x - barycentrics.y) +
                         LoadRayTracingVertex(surface, i1).normal * barycentrics.x + LoadRayTracingVertex(surface, i2).normal * barycentrics.y;
    return normalize(mul((float3x3)surface.normalMatrix, local));
}

// What is seen through the glass at `position`, like the path tracer sees it for a smooth surface. A thin-walled material
// (thickness 0) passes the view ray on unbent. A volume (KHR_materials_volume) bends it in here and out where it leaves the
// mesh -- the glass's own far side, found with a second ray that only sees this instance (total internal reflection mirrors it
// back instead); a mesh that is not closed falls back to a slab of the given thickness (out parallel to the way in). The ray
// then goes on through the scene, past other see-through surfaces; a miss is the environment.
NOX_NOINLINE
float3 tracedRefraction<I : IInstance>(UniformBufferObject ubo, I instance, uint selfSlot, float3 position, float3 n, float3 v, float ior,
                        float modelScale, bool isReflection = false)
{
    const float bias = 0.002 * ubo.unitsPerMeter;
    const float maxDistance = 1000.0 * ubo.unitsPerMeter;
    const float3 entry = position - n * bias;
    float3 inside = -v;
    if (!isReflection && instance.thickness > 0.0)
    {
        inside = refract(-v, n, 1.0 / ior);
        inside = dot(inside, inside) > 1e-6 ? normalize(inside) : -v;
    }

    bool inVolume = !isReflection && instance.thickness > 0.0;
    float3 currPos = isReflection ? (position + n * bias) : (inVolume ? entry : (position - v * bias));
    float3 travel = isReflection ? normalize(reflect(-v, n)) : inside;
    float insideDistance = 0.0;

    uint slot = 0, primitive = 0;
    float2 barycentrics = float2(0.0);
    float hitT = 0.0;
    bool hitScene = false;
    BufferRef<GpuRayTracingInstance> rtInstances = BufferRef<GpuRayTracingInstance>(ubo.sceneRayTracingInstancesReference);

    // Through the volume (when inVolume) and then one final trace through the scene outside it (inVolume == false), with a single
    // traceRefractionRay call site so inlining on D3D12 emits only one copy of the ray-query loop.
    [loop]
    for (uint bounce = 0; bounce <= TracedRefractionMaxInternalBounces; ++bounce)
    {
        const bool hit = traceRefractionRay(ubo, currPos, travel, maxDistance, inVolume ? int(selfSlot) : -1, slot, primitive, barycentrics, hitT);
        if (!inVolume)
        {
            hitScene = hit;
            break;
        }
        if (!hit)
        {
            if (bounce == 0)
            {
                // No far side at all (an open mesh): a slab of the given thickness.
                const float slab = instance.thickness * modelScale / max(dot(inside, -n), 0.1);
                currPos = entry + inside * slab - v * bias;
                insideDistance = slab;
                travel = -v;
            }
            inVolume = false;
            continue;
        }
        insideDistance += hitT;
        // Something solid inside the volume before its far side (a filament in a bulb): that is what is seen, through the
        // front surface and what the volume absorbs on the way.
        if (slot != selfSlot)
        {
            hitScene = true;
            break;
        }
        float3 outward = rayHitNormal(rtInstances[slot], primitive, barycentrics);
        if (dot(outward, travel) < 0.0)
            outward = -outward;
        const float3 exitPoint = currPos + travel * hitT;
        const float3 outside = refract(travel, -outward, ior);
        if (dot(outside, outside) > 1e-6)
        {
            travel = normalize(outside);
            currPos = exitPoint + travel * bias;
            inVolume = false;
        }
        else
        {
            travel = reflect(travel, outward); // total internal reflection: back into the volume
            currPos = exitPoint + travel * bias;
            if (bounce + 1 == TracedRefractionMaxInternalBounces)
                inVolume = false; // Still inside after the last reflection followed: it goes on from there
        }
    }

    const float3 absorbed = (!isReflection && instance.thickness > 0.0)
                                ? volume_transmittance(instance.attenuationColor, instance.attenuationDistance * modelScale, insideDistance)
                                : float3(1.0);
    if (hitScene)
        return shadeRayHit(ubo, slot, primitive, barycentrics, currPos, travel, hitT) * absorbed;

    if (ubo.prefilteredMapIndex == 0xFFFFFFFF)
        return float3(0.0);
    TextureCube environment = TextureCube.Handle(uint2(ubo.imageHeapIndexOffset + ubo.prefilteredMapIndex, 0));
    SamplerState samplerPrefiltered = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_PREFILTER, 0));
    return environment.SampleLevel(samplerPrefiltered, travel, 0.0).rgb * ubo.scaleIBLAmbient * absorbed;
}

float3 getNormal<I : IInstance>(UniformBufferObject ubo, I instance, VSOutput vertIn, SamplerState samplerState, bool allowVirtualTextures = true)
{
    // The G-buffer's decoding and tangent frame (normal_from_map): the per-pixel derivative frame and a blue channel taken as stored
    // flattened two-channel maps (the Bistro's headlight and spotlight lenses) into clear glass.
    return normal_from_map(SampleMaterialTextureBias(ubo, instance.normalTextureIndex, samplerState, instance_texture_uv(instance, instance.normalTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures).xyz,
                           vertIn.normal, vertIn.tangent, instance.normalScale);
}

float convertMetallic(float3 diffuseCol, float3 specularCol, float maxSpecular)
{
    float perceivedDiffuse = sqrt(0.299 * diffuseCol.r * diffuseCol.r + 0.587 * diffuseCol.g * diffuseCol.g + 0.114 * diffuseCol.b * diffuseCol.b);
    float perceivedSpecular = sqrt(0.299 * specularCol.r * specularCol.r + 0.587 * specularCol.g * specularCol.g + 0.114 * specularCol.b * specularCol.b);
    if (perceivedSpecular < c_MinRoughness)
    {
        return 0.0;
    }
    float a = c_MinRoughness;
    float b = perceivedDiffuse * (1.0 - maxSpecular) / (1.0 - c_MinRoughness) + perceivedSpecular - 2.0 * c_MinRoughness;
    float c = c_MinRoughness - perceivedSpecular;
    float D = max(b * b - 4.0 * a * c, 0.0);
    return clamp((-b + sqrt(D)) / (2.0 * a), 0.0, 1.0);
}

struct FSOutput
{
    float4 color : SV_TARGET0;
    int entityID : SV_TARGET1;
};

struct FSOutputOIT
{
    float4 accum : SV_TARGET0;
    float4 reveal : SV_TARGET1; // rgb: per channel (tinted glass), a: mono (OITShared.slang)
    int entityID : SV_TARGET2;
};

// `transmittance`: what the surface lets through of what is behind it, per color channel (OITShared.slang: the OIT targets, AVBOIT's
// extinction) -- its uncovered share plus, for glass, the transmission tinted by its base color, its volume's absorption and less its
// Fresnel reflection, as the refraction path tints what it shows.
FSOutput shadeTransparent(VSOutput vertIn, bool isFrontFace, PushConstantMeshlets pushConstant, out float3 transmittance, bool transmittanceOnly = false,
                          bool allowRayQuery = true, bool allowVirtualTextures = true, bool allowSceneGI = true, bool allowLocalShadows = true,
                          bool allowAreaLights = true, bool allowExtendedShading = true);
// The same with the surface's material given (shadeTransparent reads the instance's): what a voxel's forward shading passes in (VX3).
FSOutput shadeSurface<I : IInstance>(VSOutput vertIn, bool isFrontFace, PushConstantMeshlets pushConstant, I instance, GpuMaterial gpuMaterial,
                      out float3 transmittance, bool transmittanceOnly, bool allowRayQuery = true, bool allowVirtualTextures = true,
                      bool allowSceneGI = true, bool allowLocalShadows = true, bool allowAreaLights = true, bool allowExtendedShading = true);

[shader("fragment")]
FSOutput fragMain(VSOutput vertIn, bool isFrontFace : SV_IsFrontFace, uniform PushConstantMeshlets pushConstant)
{
    float3 transmittance;
    return shadeTransparent(vertIn, isFrontFace, pushConstant, transmittance, false, true, true);
}

[shader("fragment")]
FSOutput fragMainNoRT(VSOutput vertIn, bool isFrontFace : SV_IsFrontFace, uniform PushConstantMeshlets pushConstant)
{
    float3 transmittance;
    return shadeTransparent(vertIn, isFrontFace, pushConstant, transmittance, false, false, false);
}

[shader("fragment")]
FSOutput fragMainRasterLean(VSOutput vertIn, bool isFrontFace : SV_IsFrontFace, uniform PushConstantMeshlets pushConstant)
{
    float3 transmittance;
    return shadeTransparent(vertIn, isFrontFace, pushConstant, transmittance, false, false, false, false, false, false, false);
}

// The other entry points are not in the Custom Lit build (its pipeline uses fragMain only): each one's code generation is time a
// Material Shader edit would wait for.
#ifndef NOX_CUSTOM_LIT
// Order-independent transparency (Renderer::setOITEnabled): the same surface into the OIT targets (OITShared.slang). Both draw without
// writing depth, so the depth test comes first: the shader writes to buffers, and without this the graphics card shaded what is hidden
// too (a sheet of water under a whole landscape: 2.8 ms, now 0.1).
[shader("fragment")]
[earlydepthstencil]
FSOutputOIT fragMainOIT(VSOutput vertIn, bool isFrontFace : SV_IsFrontFace, uniform PushConstantMeshlets pushConstant)
{
    return shadeOIT(vertIn, isFrontFace, pushConstant, true);
}

// The same without a ray query in it: what raster frames draw with (Renderer::forwardOITPipeline).
[shader("fragment")]
[earlydepthstencil]
FSOutputOIT fragMainOITNoRT(VSOutput vertIn, bool isFrontFace : SV_IsFrontFace, uniform PushConstantMeshlets pushConstant)
{
    return shadeOIT(vertIn, isFrontFace, pushConstant, false);
}

FSOutputOIT shadeOIT(VSOutput vertIn, bool isFrontFace, PushConstantMeshlets pushConstant, bool allowRayQuery)
{
    float3 transmittance;
    const FSOutput shaded = shadeTransparent(vertIn, isFrontFace, pushConstant, transmittance, false, allowRayQuery);
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const OITOutput oit = oit_output(ubo, shaded.color.rgb, transmittance, vertIn.worldPos, vertIn.pos.xy);
    FSOutputOIT output;
    output.accum = oit.accum;
    output.reveal = oit.reveal;
    output.entityID = shaded.entityID;
    return output;
}

// AVBOIT's prepasses (Renderer::addAVBOITPasses), drawn at the transmittance volume's resolution: the depth slices the surface is in,
// then its extinction (OITShared.slang).
[shader("fragment")]
void fragMainAVBOITOccupancy(VSOutput vertIn, uniform PushConstantMeshlets pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    if (avboit_in_front_of_scene(ubo, vertIn.pos.xy, vertIn.pos.z))
        avboit_mark_occupied(ubo, length(vertIn.worldPos - ubo.cameraWorldPos.xyz));
}

[shader("fragment")]
void fragMainAVBOITSplat(VSOutput vertIn, bool isFrontFace : SV_IsFrontFace, uniform PushConstantMeshlets pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    if (!avboit_in_front_of_scene(ubo, vertIn.pos.xy, vertIn.pos.z))
        return;
    // The surface's transmittance (alpha, transmission textures, Fresnel): at 1/64 of the pixels, a small share of the
    // transparent pass.
    float3 transmittance;
    shadeTransparent(vertIn, isFrontFace, pushConstant, transmittance, true);
    avboit_splat(ubo, uint2(vertIn.pos.xy), length(vertIn.worldPos - ubo.cameraWorldPos.xyz), transmittance);
}
#endif

FSOutput shadeTransparent(VSOutput vertIn, bool isFrontFace, PushConstantMeshlets pushConstant, out float3 transmittance, bool transmittanceOnly,
                          bool allowRayQuery, bool allowVirtualTextures, bool allowSceneGI, bool allowLocalShadows, bool allowAreaLights,
                          bool allowExtendedShading)
{
    SceneInstances instances = SceneInstances(loadUbo(pushConstant.matrixReference));
    return shadeSurface(vertIn, isFrontFace, pushConstant, instances[vertIn.drawID], instances.material(vertIn.drawID), transmittance, transmittanceOnly,
                        allowRayQuery, allowVirtualTextures, allowSceneGI, allowLocalShadows, allowAreaLights, allowExtendedShading);
}

FSOutput shadeSurface<I : IInstance>(VSOutput vertIn, bool isFrontFace, PushConstantMeshlets pushConstant, I instance, GpuMaterial gpuMaterial,
                      out float3 transmittance, bool transmittanceOnly, bool allowRayQuery, bool allowVirtualTextures, bool allowSceneGI,
                      bool allowLocalShadows, bool allowAreaLights, bool allowExtendedShading)
{
    FSOutput output;
    transmittance = float3(1.0);
    // GpuMeshVertexOcclusion: the vertex colour's alpha is ambient occlusion, not opacity (the voxel chunk meshes' and pieces' corner
    // shading; the voxel forward path's too) -- as the G-buffer reads it (GBufferMaterial.slang), multiplied into the occlusion below.
    const bool colorIsOcclusion = (instance.vertexColors & GpuMeshVertexOcclusion) != 0u;
    const float vertexOcclusion = colorIsOcclusion ? saturate(vertIn.color.a) : 1.0;
    const float4 vertexColor = colorIsOcclusion ? float4(vertIn.color.rgb, 1.0) : vertIn.color;

    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);

    SamplerState sampLinearHandle = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_REPEAT, 0));
#ifdef NOX_CUSTOM_LIT
    // A Custom Lit surface's UV footprint (CustomLitSurface::uvFootprint), here while every pixel of the quad is still running.
    const float customUVFootprint = max(length(ddx(vertIn.uv0)), length(ddy(vertIn.uv0)));
#endif
    const float3 materialNormalRaw = (instance.normalTextureIndex != 0xFFFFFFFF) ? getNormal(ubo, instance, vertIn, sampLinearHandle, allowVirtualTextures) : normalize(vertIn.normal);
#ifdef NOX_MATERIAL_GRAPH
    // A material graph's inputs (MaterialGraph.slang) with their screen derivatives, here while every pixel of the quad is still running.
    MaterialGraphInputs graphIn = (MaterialGraphInputs)0;
    {
        graphIn.uv0 = vertIn.uv0;
        graphIn.uv0Dx = ddx(vertIn.uv0);
        graphIn.uv0Dy = ddy(vertIn.uv0);
        graphIn.uv1 = vertIn.uv1;
        graphIn.uv1Dx = ddx(vertIn.uv1);
        graphIn.uv1Dy = ddy(vertIn.uv1);
        graphIn.position = vertIn.worldPos + ubo.renderOrigin;
        graphIn.positionDx = ddx(vertIn.worldPos);
        graphIn.positionDy = ddy(vertIn.worldPos);
        const float3 vertexNormal = normalize(vertIn.normal);
        graphIn.normal = instance.doubleSided != 0 && !isFrontFace ? -vertexNormal : vertexNormal;
        graphIn.pixelNormal = instance.doubleSided != 0 && !isFrontFace ? -materialNormalRaw : materialNormalRaw;
        graphIn.localPosition = vertIn.localPos;
        graphIn.localPositionDx = ddx(vertIn.localPos);
        graphIn.localPositionDy = ddy(vertIn.localPos);
        graphIn.tangent = vertIn.tangent;
        graphIn.objectToWorld = instance.modelMatrix;
        graphIn.objectNormalMatrix = instance.normalMatrix;
        graphIn.objectBoundsMin = instance.boundsMin;
        graphIn.objectBoundsMax = instance.boundsMax;
        graphIn.vertexInterp[0] = vertIn.vertexInterp0;
        graphIn.vertexInterp[1] = vertIn.vertexInterp1;
        graphIn.vertexInterp[2] = vertIn.vertexInterp2;
        graphIn.vertexInterp[3] = vertIn.vertexInterp3;
        graphIn.vertexInterpDx[0] = ddx(vertIn.vertexInterp0);
        graphIn.vertexInterpDx[1] = ddx(vertIn.vertexInterp1);
        graphIn.vertexInterpDx[2] = ddx(vertIn.vertexInterp2);
        graphIn.vertexInterpDx[3] = ddx(vertIn.vertexInterp3);
        graphIn.vertexInterpDy[0] = ddy(vertIn.vertexInterp0);
        graphIn.vertexInterpDy[1] = ddy(vertIn.vertexInterp1);
        graphIn.vertexInterpDy[2] = ddy(vertIn.vertexInterp2);
        graphIn.vertexInterpDy[3] = ddy(vertIn.vertexInterp3);
        graphIn.vertexColor = vertexColor;
        graphIn.view = normalize(ubo.cameraWorldPos.xyz - vertIn.worldPos);
        const float4 graphClip = mul(ubo.proj, mul(ubo.view, float4(vertIn.worldPos, 1.0)));
        graphIn.screenUV = graphClip.w > 1e-6 ? float2(graphClip.x / graphClip.w * 0.5 + 0.5, 0.5 - graphClip.y / graphClip.w * 0.5) : float2(0.5);
        graphIn.screenUVDx = ddx(graphIn.screenUV);
        graphIn.screenUVDy = ddy(graphIn.screenUV);
        graphIn.pixelDepth = abs(mul(ubo.view, float4(vertIn.worldPos, 1.0)).z);
        if (ubo.transparentSceneDepthTextureIndex != 0xFFFFFFFF)
        {
            Texture2D<float> sceneDepthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + ubo.transparentSceneDepthTextureIndex, 0));
            uint depthW = 1u, depthH = 1u;
            sceneDepthTex.GetDimensions(depthW, depthH);
            const int2 depthCoord = clamp(int2(graphIn.screenUV * float2(depthW, depthH)), int2(0, 0), int2(int(depthW) - 1, int(depthH) - 1));
            const float rawSceneDepth = sceneDepthTex.Load(int3(depthCoord, 0)).r;
            graphIn.sceneDepth = material_graph_linear_depth(ubo, graphIn.screenUV, rawSceneDepth);
        }
        else
        {
            graphIn.sceneDepth = 1e6 * ubo.unitsPerMeter;
        }
        graphIn.time = ubo.timeSeconds;
        graphIn.cameraPosition = ubo.cameraWorldPos.xyz + ubo.renderOrigin;
        graphIn.material = gpuMaterial;
        graphIn.mipFeedback = ubo.mipFeedbackReference != 0 && isMipFeedbackPixel(int2(vertIn.pos.xy), ubo.mipFeedbackFrame);
        graphIn.ubo = ubo;
    }
#endif

    // Texture streaming: transparent surfaces never reach the G-buffer, so they report here (hardware derivatives).
    if (ubo.mipFeedbackReference != 0 && isMipFeedbackPixel(int2(vertIn.pos.xy), ubo.mipFeedbackFrame))
    {
        const float2 ddxUV0 = ddx(vertIn.uv0), ddyUV0 = ddy(vertIn.uv0);
        const float2 ddxUV1 = ddx(vertIn.uv1), ddyUV1 = ddy(vertIn.uv1);
        // (A loop, not 6 calls: the driver compiles each call in, and they were more than half of this shader.)
        const uint feedbackTextures[6] = { instance.baseColorTextureIndex, instance.metallicRoughnessTextureIndex, instance.normalTextureIndex, instance.occlusionTextureIndex, instance.emissiveTextureIndex, instance.transmissionTextureIndex };
        const int feedbackSets[6] = { instance.baseColorTextureSet, instance.physicalDescriptorTextureSet, instance.normalTextureSet, instance.occlusionTextureSet, instance.emissiveTextureSet, instance.transmissionTextureSet };
        [loop]
        for (uint slot = 0; slot < 6; ++slot)
            reportMipFeedback(ubo, feedbackTextures[slot], instance_texture_uv(instance, feedbackSets[slot], vertIn.uv0, vertIn.uv1),
                              instance_texture_uv_delta(instance, feedbackSets[slot], ddxUV0, ddxUV1),
                              instance_texture_uv_delta(instance, feedbackSets[slot], ddyUV0, ddyUV1));
    }

    float perceptualRoughness = 1.0;
    float metallic = 0.0;
    float4 baseColor = float4(1.0);
    // The dielectric reflectance from the material's IoR (KHR_materials_ior; the path tracer's dielectricF0, PathTracerBridge.slang):
    // 0.04 at the default 1.5. Held at 0.04 it left the Bistro's IoR 2.5 headlight lens (F0 0.18) reflecting a quarter of what the
    // path tracer shows: its ridges faded and the lamp read as flat clear glass.
    const float iorF0 = (max(instance.ior, 1.0) - 1.0) / (max(instance.ior, 1.0) + 1.0);
    float3 f0 = float3(iorF0 * iorF0);

#ifdef NOX_MATERIAL_GRAPH
    // A Masked material whose graph connects Opacity Mask: that is its alpha test (as in the visibility buffer).
    const bool graphMask = instance.alphaMode == 1 && graphIn.material.graphSlot != 0xFFFFFFFFu &&
                           (graphIn.material.graphOutputs & MaterialGraphOutputOpacityMask) != 0u;
    if (graphMask && material_graph_opacity_mask(graphIn.material.graphSlot, graphIn) < instance.alphaMaskCutoff)
        discard;
    if (instance.alphaMode == 1 && !graphMask) // Mask
#else
    if (instance.alphaMode == 1) // Mask
#endif
    {
        float4 maskBaseColor = instance.baseColorFactor;
        if (instance.baseColorTextureIndex != 0xFFFFFFFF)
        {
            maskBaseColor = SampleMaterialTextureBias(ubo, instance.baseColorTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.baseColorTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures) * instance.baseColorFactor;
        }
        if (maskBaseColor.a * vertexColor.a < instance.alphaMaskCutoff)
        {
            discard;
        }
    }

    if (instance.workflow == PBR_WORKFLOW_METALLIC_ROUGHNESS)
    {
        perceptualRoughness = instance.roughnessFactor;
        metallic = instance.metallicFactor;
        if (instance.metallicRoughnessTextureIndex != 0xFFFFFFFF)
        {
            float4 mrSample = SampleMaterialTextureBias(ubo, instance.metallicRoughnessTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.physicalDescriptorTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures);
            perceptualRoughness *= mrSample.g;
            metallic *= mrSample.b;
        }
        perceptualRoughness = clamp(perceptualRoughness, c_MinRoughness, 1.0);
        metallic = clamp(metallic, 0.0, 1.0);

        if (instance.baseColorTextureIndex != 0xFFFFFFFF)
        {
            baseColor = SampleMaterialTextureBias(ubo, instance.baseColorTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.baseColorTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures) * instance.baseColorFactor;
        }
        else
        {
            baseColor = instance.baseColorFactor;
        }
    }
    else // PBR_WORKFLOW_SPECULAR_GLOSSINESS
    {
        // The factor is the baseline (a material with no specular-glossiness texture at all -- e.g. Bistro's flat-color
        // decals -- authors its roughness through glossinessFactor alone); a texture, where present, modulates it. This
        // used to default perceptualRoughness to a hardcoded 0.0 (mirror-smooth) and only ever replace it, never
        // combine it with the factor, so any material without a texture (glossinessFactor 0.0 = fully rough, matte)
        // rendered as a perfect mirror regardless of what it actually authored -- Bistro's dirt/decal walls reflecting
        // the environment instead of looking like flat dirty concrete, the one thing every one of them has in common.
        float glossiness = instance.specularFactor.a;
        float3 specular = instance.specularFactor.rgb;
        if (instance.metallicRoughnessTextureIndex != 0xFFFFFFFF)
        {
            // Imported as SRGBA8 (EditorAssetManager::ImportMeshTextures): RGB (specular color) is hardware sRGB-decoded
            // on sample, alpha (glossiness) is always left linear by that format -- decoding either manually here on top
            // would be a double decode.
            float4 specGlossSample = SampleMaterialTextureBias(ubo, instance.metallicRoughnessTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.physicalDescriptorTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures);
            glossiness *= specGlossSample.a;
            specular *= specGlossSample.rgb;
        }
        perceptualRoughness = clamp(1.0 - glossiness, 0.0, 1.0);

        const float epsilon = 1e-6;
        float4 diffuseSample = instance.diffuseFactor;
        if (instance.baseColorTextureIndex != 0xFFFFFFFF)
        {
            // Imported as SRGBA8 (EditorAssetManager::ImportMeshTextures: importTexture(BaseColorTexturePath, true)),
            // already hardware sRGB-decoded on sample -- decoding it again here was a double decode.
            diffuseSample = SampleMaterialTextureBias(ubo, instance.baseColorTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.baseColorTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures) * instance.diffuseFactor;
        }

        float maxSpecular = max(max(specular.r, specular.g), specular.b);
        metallic = convertMetallic(diffuseSample.rgb, specular, maxSpecular);

        float3 baseColorDiffusePart = diffuseSample.rgb * ((1.0 - maxSpecular) / (1.0 - c_MinRoughness) / max(1.0 - metallic, epsilon));
        float3 baseColorSpecularPart = specular - (float3(c_MinRoughness) * (1.0 - metallic) * (1.0 / max(metallic, epsilon)));
        baseColor = float4(lerp(baseColorDiffusePart, baseColorSpecularPart, metallic * metallic), diffuseSample.a);
    }
    baseColor *= vertexColor; // glTF COLOR_0 (Material_PBR_Mesh.slang's meshMain; white without)

#ifdef NOX_MATERIAL_GRAPH
    // A material graph: the Material Output pins it connects replace the material's values (normal, emissive and occlusion below,
    // where this shader reads them); Opacity is a blended surface's alpha.
    const uint graphOutputs = graphIn.material.graphSlot != 0xFFFFFFFFu ? graphIn.material.graphOutputs : 0u;
    MaterialGraphOutputs graphOut = (MaterialGraphOutputs)0;
    graphOut.baseColor = baseColor.rgb;
    graphOut.metallic = metallic;
    graphOut.roughness = perceptualRoughness;
    graphOut.normal = float3(0.0, 0.0, 1.0);
    graphOut.emissive = float3(0.0);
    graphOut.occlusion = 1.0;
    graphOut.opacity = baseColor.a;
    graphOut.specular = 1.0;
    graphOut.specularColor = float3(1.0);
    graphOut.clearCoatNormal = float3(0.0, 0.0, 1.0);
    graphOut.anisotropyDirection = float2(1.0, 0.0);
    graphOut.ior = graphIn.material.ior > 0.0 ? graphIn.material.ior : 1.5;
    graphOut.attenuationColor = float3(1.0);
    graphOut.subsurfaceColor = graphIn.material.subsurfaceColor;
    if (graphOutputs != 0u || graphIn.material.graphOutputs2 != 0u)
    {
        material_graph_surface(graphIn.material.graphSlot, graphIn, graphOut);
        if ((graphOutputs & MaterialGraphOutputBaseColor) != 0u)
            baseColor.rgb = saturate(graphOut.baseColor);
        if ((graphOutputs & MaterialGraphOutputMetallic) != 0u)
            metallic = saturate(graphOut.metallic);
        if ((graphOutputs & MaterialGraphOutputRoughness) != 0u)
            perceptualRoughness = clamp(graphOut.roughness, c_MinRoughness, 1.0);
        if ((graphOutputs & MaterialGraphOutputOpacity) != 0u)
            baseColor.a = saturate(graphOut.opacity);
    }
#endif

    float transmission = instance.transmissionFactor;
    if (instance.transmissionTextureIndex != 0xFFFFFFFF)
    {
        transmission *= SampleMaterialTextureBias(ubo, instance.transmissionTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.transmissionTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures).r;
    }
#ifdef NOX_MATERIAL_GRAPH
    if ((graphOutputs & MaterialGraphOutputTransmission) != 0u)
        transmission = saturate(graphOut.transmission);
#endif
    // Opaque and masked surfaces drawn with this shader (the editor's extra views have no G-buffer, Renderer::addExtraViewPasses):
    // nothing shows through, whatever the base color's alpha or the transmission says.
    if ((pushConstant.meshletCulling & MESHLET_SHADE_OPAQUE) != 0)
    {
        transmission = 0.0;
        baseColor.a = 1.0;
    }
    // Refraction (Hybrid_Renderer_Plan_2026-10.md §4 H3b) when the pass has the lit scene behind it: the transmitted part comes from
    // there, bent and blurred (below), and the surface covers what is behind it by its alpha alone. Without it, transmission only
    // lets the background through unbent (lower alpha).
    const bool refraction = transmission > 0.0 && pushConstant.refractionTextureIndex != 0xFFFFFFFF;
    // A blended surface is there by its alpha (coverage), all of it -- its reflection too, as the path tracer takes alpha (a decal's
    // clear parts reflect nothing; they used to add the sky's reflection over the wall, a pale veil). Applied once to the result
    // (premultiplied output). What transmission leaves is the surface's diffuse share.
    const float coverage = instance.alphaMode == 2 ? baseColor.a : 1.0;
    const float diffuseAlpha = 1.0 - transmission;

    // The lobes past the core model (MaterialLobes.slang), as the G-buffer evaluates them for opaque surfaces.
    GBufferLobes lobes = gbuffer_default_lobes();
    float3 anisotropicT = float3(0.0);
    if (allowExtendedShading && gpuMaterial.lobes != 0u && instance.shadingModel == ShadingModelDefaultLit && instance.workflow == PBR_WORKFLOW_METALLIC_ROUGHNESS)
    {
        const float lodScale = exp2(ubo.textureLodBias); // as SampleMaterialTextureBias reads the base textures
        MaterialSampleCoords coords;
        coords.material = gpuMaterial;
        coords.uv[0] = vertIn.uv0; coords.ddx[0] = ddx(vertIn.uv0) * lodScale; coords.ddy[0] = ddy(vertIn.uv0) * lodScale;
        coords.uv[1] = vertIn.uv1; coords.ddx[1] = ddx(vertIn.uv1) * lodScale; coords.ddy[1] = ddy(vertIn.uv1) * lodScale;
        coords.lod = -1.0;
        coords.footprint = 0.0;
        coords.lodBias = 0.0;
        lobes = evaluate_material_lobes(ubo, gpuMaterial, coords, sampLinearHandle, normalize(vertIn.normal), vertIn.tangent.xyz, vertIn.tangent.w,
                                        instance.doubleSided != 0 && !isFrontFace, anisotropicT, allowVirtualTextures);
    }
#ifdef NOX_MATERIAL_GRAPH
    float graphDiffuseTransmission = instance.diffuseTransmission;
    if (allowExtendedShading && graphOutputs != 0u && instance.shadingModel == ShadingModelDefaultLit && instance.workflow == PBR_WORKFLOW_METALLIC_ROUGHNESS)
    {
        const float3 graphViewDir = normalize(ubo.cameraWorldPos.xyz - vertIn.worldPos);
        material_graph_apply_lobes(graphOutputs, graphOut, gpuMaterial, normalize(vertIn.normal), vertIn.tangent.xyz, vertIn.tangent.w,
                                   instance.doubleSided != 0 && !isFrontFace, graphViewDir, lobes, anisotropicT, graphDiffuseTransmission);
    }
#endif
    const bool hasLobes = allowExtendedShading && lobes.flags != 0u;
    // KHR_materials_specular: the dielectric F0 tinted (the IOR's already in it) and weighted, F90 the weight.
    if ((lobes.flags & MaterialLobeSpecular) != 0u)
        f0 = lobes.dielectricF0 * lobes.specularWeight;

    float3 diffuseColor = baseColor.rgb * (1.0 - metallic) * diffuseAlpha;
    float3 specularColor = lerp(f0, baseColor.rgb, metallic);
    float alphaRoughness = perceptualRoughness * perceptualRoughness;
    float reflectance = max(max(specularColor.r, specularColor.g), specularColor.b);
    float3 specularEnvironmentR0 = specularColor;
    float3 specularEnvironmentR90 = (lobes.flags & MaterialLobeSpecular) != 0u ? float3(lerp(lobes.specularWeight, 1.0, metallic))
                                                                                : clamp(float3(reflectance * 25.0), 0.0, 1.0);

    float3 n = materialNormalRaw;
#ifdef NOX_MATERIAL_GRAPH
    if ((graphOutputs & MaterialGraphOutputNormal) != 0u)
        n = material_graph_world_normal(graphOut.normal, normalize(vertIn.normal), vertIn.tangent.xyz, vertIn.tangent.w);
#endif
    if (instance.doubleSided != 0 && !isFrontFace)
    {
        n = -n;
    }
    float3 v = normalize(ubo.cameraWorldPos.xyz - vertIn.worldPos);
    // Glass has no back: seen through from either side, its normal faces the viewer (as the path tracer turns a hit's normal to
    // the ray). A pane modeled facing away -- the Bistro's picture cover glass faces the picture -- was shaded as seen edge-on:
    // Fresnel 1, a perfect mirror of the room, the picture behind it gone.
    if (transmission > 0.0 && dot(instance.doubleSided != 0 && !isFrontFace ? -vertIn.normal : vertIn.normal, v) < 0.0)
    {
        n = -n;
        lobes.coatNormal = -lobes.coatNormal;
    }
    float3 reflection = normalize(reflect(-v, n));
    float NdotV = clamp(dot(n, v), 0.001, 1.0);
    if (allowExtendedShading && lobes.coat > 0.0)
        lobes.coatNormal = lobe_facing_normal(lobes.coatNormal, v); // a coat normal map tipped away from the camera
    LobeShading lobeShading = (LobeShading)0;
    if (hasLobes)
        lobeShading = lobe_prepare(ubo, lobes, anisotropicT, n, v, NdotV, baseColor.rgb, metallic, alphaRoughness);

#ifdef NOX_CUSTOM_LIT
    // A Custom Lit material (CustomLit.slang): its Material Shader lights it below. Its occlusion is filled in before ambient() (here
    // the ambient occlusion is read after the lights).
    const bool customLit = instance.shadingModel == ShadingModelCustomLit;
    CustomLitSurface customSurface;
    if (customLit)
    {
        float3 customEmissive = instance.emissiveFactor.rgb * instance.emissiveStrength;
        if (instance.emissiveTextureIndex != 0xFFFFFFFF)
            customEmissive *= SampleMaterialTextureBias(ubo, instance.emissiveTextureIndex, sampLinearHandle,
                                                        instance_texture_uv(instance, instance.emissiveTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures).rgb;
#ifdef NOX_MATERIAL_GRAPH
        if ((graphOutputs & MaterialGraphOutputEmissive) != 0u)
            customEmissive = max(graphOut.emissive, float3(0.0));
#endif
        const float4 clip = mul(ubo.proj, mul(ubo.view, float4(vertIn.worldPos, 1.0)));
        const float2 screenUV = clip.w > 1e-6 ? float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5) : float2(0.5);
        customSurface = custom_lit_surface(ubo, gpuMaterial, vertIn.worldPos, n, v, baseColor.rgb, metallic, perceptualRoughness, 1.0,
                                           customEmissive, vertIn.uv0, customUVFootprint, screenUV);
    }
#else
    const bool customLit = false;
#endif

    // The glass's first pass (MESHLET_GLASS_MULTIPLY): what the pane lets through of the scene behind it, multiplied into it -- the
    // transmission past the Fresnel reflection, through the base color, where it covers the pixel. Glass that bends or blurs the view
    // (a volume, roughness: the color pyramid) lets nothing through here; its second pass adds what it shows. Smooth: up to the
    // minimum roughness the metallic-roughness path clamps to (c_MinRoughness, 0.04) and a little -- below 0.02 no glass ever was,
    // and every pane took the one-tint path.
    const bool stackedGlass = refraction && instance.thickness <= 0.0 && perceptualRoughness <= c_MinRoughness + 0.01;
    if ((pushConstant.meshletCulling & MESHLET_GLASS_MULTIPLY) != 0)
    {
        const float3 fresnel = specularEnvironmentR0 + (1.0 - specularEnvironmentR0) * pow(1.0 - NdotV, 5.0);
        const float3 throughput = stackedGlass ? saturate(baseColor.rgb * (transmission * (1.0 - metallic)) * (1.0 - fresnel)) : float3(0.0);
        output.color = float4(lerp(float3(1.0), throughput, coverage), 1.0);
        output.entityID = vertIn.entityID;
        transmittance = output.color.rgb;
        return output;
    }

    if (transmittanceOnly)
    {
        output.color = float4(0.0, 0.0, 0.0, coverage * diffuseAlpha);
        output.entityID = vertIn.entityID;
        if (refraction)
            transmittance = float3(1.0 - coverage);
        else if (transmission > 0.0)
        {
            float3 transR0 = specularEnvironmentR0;
            if (hasLobes && lobeShading.lobes.iridescence > 0.0)
                transR0 = lerp(transR0, schlick_to_f0(lobeShading.iridescenceFresnel, NdotV), lobeShading.lobes.iridescence);
            float3 lobeBelow = float3(1.0);
            if (hasLobes && (lobeShading.lobes.coat > 0.0 || (lobes.flags & MaterialLobeSheen) != 0u))
                lobeBelow = lobe_ambient(ubo, lobeShading, float3(1.0), float3(0.0), float3(0.0), NdotV);
            const float4x4 model = instance.modelMatrix;
            const float modelScale = (length(float3(model[0][0], model[1][0], model[2][0])) + length(float3(model[0][1], model[1][1], model[2][1])) +
                                      length(float3(model[0][2], model[1][2], model[2][2]))) / 3.0;
            const float3 absorbed = volume_transmittance(instance.attenuationColor, instance.attenuationDistance * modelScale,
                                                         instance.thickness * modelScale);
            const float3 fresnel = transR0 + (1.0 - transR0) * pow(1.0 - NdotV, 5.0);
            const float3 throughGlass = saturate(baseColor.rgb * (transmission * (1.0 - metallic)) * (1.0 - fresnel) * absorbed * lobeBelow);
            transmittance = (1.0 - coverage) + coverage * throughGlass;
        }
        else
            transmittance = float3(1.0 - output.color.a);
        return output;
    }

    // Direct analytic lights, the same evaluateDirectLight the deferred opaque path uses. The strongest ShadowedLightCount of them
    // get a shadow ray once all are summed (see file header).
    float3 directLighting = float3(0.0);
    BufferRef<LightData> lights = BufferRef<LightData>(ubo.lightDataReference);
    const bool traceShadows = allowRayQuery && ubo.enableRTShadows != 0 && ubo.tlasDeviceAddress != 0;
    float3 shadowedContribution[ShadowedLightCount];
    float3 shadowedDirection[ShadowedLightCount];
    float shadowedDistance[ShadowedLightCount];
    float shadowedWeight[ShadowedLightCount];
    for (uint slot = 0; slot < ShadowedLightCount; ++slot)
    {
        shadowedContribution[slot] = float3(0.0);
        shadowedDirection[slot] = float3(0.0, 1.0, 0.0);
        shadowedDistance[slot] = 0.0;
        shadowedWeight[slot] = 0.0;
    }

    // The sun's shadow maps (Settings > Sun Shadows: Shadow Maps) instead of its shadow ray: looked up here, per pixel, with the
    // noise the resolve uses (ShadowMapResolve.slang) for the kernel's rotation.
    const bool hasSunCascades = ubo.sunShadowCascadesReference != 0;
    const float2 noisePixel = floor(vertIn.pos.xy) + float(ubo.frameIndex % 64u) * float2(5.588238, 3.45367);
    const float shadowNoise = frac(52.9829189 * frac(0.06711056 * noisePixel.x + 0.00583715 * noisePixel.y));

    const LightCursor cursor = light_cursor(ubo, vertIn.worldPos);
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

            float3 l;
            float attenuation = 1.0;
            bool shadowMapped = false;
            float lightDistance = 100000.0 * ubo.unitsPerMeter; // a directional light: as far as a shadow ray needs to go
            float3 contribution;

            // (A Custom Lit surface takes a rect / disc light as a point light at its centre: the punctual path below.)
            if (allowAreaLights && is_area_light(lightType) && !customLit)
            {
                // Rect: exact diffuse, representative-point specular (PBRLighting.slang); its shadow ray to a point of it that moves
                // with the pixel and the frame (a soft shadow's grain the temporal upscale smooths).
                PBRInfo rectInputs = PBRInfo(1.0, NdotV, 1.0, 1.0, 1.0, perceptualRoughness, metallic, specularEnvironmentR0,
                                             specularEnvironmentR90, alphaRoughness, diffuseColor, specularColor);
                contribution = hasLobes ? evaluateRectLightLobes(rectInputs, lobeShading, light, vertIn.worldPos, n, v)
                                        : evaluateRectLight(rectInputs, light, vertIn.worldPos, n, v);
                if (!any(contribution > 0.0))
                    continue;
                const float2 u = frac(float2(52.9829189 * frac(0.06711056 * vertIn.pos.x + 0.00583715 * vertIn.pos.y),
                                             0.7548776662 * float(ubo.mipFeedbackFrame % 64u) + 0.5698402910 * (vertIn.pos.x + vertIn.pos.y)));
                const LightPointSample sample = sample_light_point(light, vertIn.worldPos, u);
                l = sample.direction;
                lightDistance = sample.distance;
                float rectMapVisibility;
                if (allowLocalShadows && local_light_shadow_map(ubo, i, light, vertIn.worldPos, n, normalize(light.position.xyz - vertIn.worldPos), shadowNoise, rectMapVisibility))
                {
                    contribution *= rectMapVisibility; // its shadow map (Settings > Local Light Shadows) instead of the shadow ray
                    shadowMapped = true;
                }
            }
            else
            {
                // The light's shadow map / cloud shadow (`shadow`), apart from its falloff (`attenuation`): a Custom Lit shader gets them
                // apart (CustomLitLight), the others take their product.
                float shadow = 1.0;
                if (lightType == 0)
                {
                    l = normalize(light.direction.xyz);
                    shadow = cloud_shadow(ubo, vertIn.worldPos, i, l);
                    if (i == ubo.shadowMaskLightIndex && hasSunCascades && dot(n, l) > 0.0)
                    {
                        shadow *= sun_shadow_map(ubo, BufferRef<GpuShadowCascades>(ubo.sunShadowCascadesReference)[0], vertIn.worldPos, n, shadowNoise);
                        shadowMapped = true;
                    }
                }
                else
                {
                    if (is_area_light(lightType)) // (a Custom Lit surface only: CustomLit.slang)
                        attenuation = custom_lit_area_attenuation(light, vertIn.worldPos, l, lightDistance);
                    else
                    {
                        // Inverse square held at the source radius, range window, cone (shaderIO.h).
                        float3 lightVec = light.position.xyz - vertIn.worldPos;
                        float distance = length(lightVec);
                        lightDistance = distance;
                        l = distance > 0.0001 ? lightVec / distance : float3(0.0, 1.0, 0.0);
                        attenuation = light_distance_attenuation(light, distance) * light_spot_attenuation(light, l);
                    }
                    float mapVisibility;
                    if (allowLocalShadows && attenuation > 0.0 && dot(n, l) > 0.0 && local_light_shadow_map(ubo, i, light, vertIn.worldPos, n, l, shadowNoise, mapVisibility))
                    {
                        shadow = mapVisibility; // its shadow map (Settings > Local Light Shadows) instead of the shadow ray
                        shadowMapped = true;
                    }
                }

                if (attenuation * shadow <= 0.0 && !customLit)
                {
                    continue;
                }

#ifdef NOX_CUSTOM_LIT
                // A Custom Lit surface: its Material Shader's light() -- every light in reach, the ones it faces away from in shadow (its own
                // side); a traced shadow ray below takes a shadowed light's share back out, as for the others.
                if (customLit)
                {
                    if (attenuation <= 0.0)
                        continue;
                    const bool facing = dot(n, l) > 0.0;
                    contribution = custom_lit_light(gpuMaterial.customLitSlot, customSurface,
                                                    custom_lit_make_light(l, light.color.rgb * light.color.w * attenuation, facing ? shadow : 0.0,
                                                                          lightDistance, min(lightType, 3u)));
                    directLighting += contribution;
                    if (!facing)
                        continue;
                    if (traceShadows && !shadowMapped && light_casts_shadows(light))
                    {
                        float weight = dot(contribution, float3(0.2126, 0.7152, 0.0722));
                        uint weakest = 0;
                        for (uint slot = 1; slot < ShadowedLightCount; ++slot)
                        {
                            if (shadowedWeight[slot] < shadowedWeight[weakest])
                                weakest = slot;
                        }
                        if (weight > shadowedWeight[weakest])
                        {
                            shadowedContribution[weakest] = contribution;
                            shadowedDirection[weakest] = l;
                            shadowedDistance[weakest] = lightDistance;
                            shadowedWeight[weakest] = weight;
                        }
                    }
                    continue;
                }
#endif
                attenuation *= shadow;

                const float NdotL_signed = dot(n, l);
                const bool isSubsurface = allowExtendedShading && instance.shadingModel == ShadingModelSubsurface;
                float NdotL = clamp(NdotL_signed, 0.001, 1.0);
                if (NdotL_signed <= 0.0 && !isSubsurface)
                {
                    continue;
                }

                float3 h = normalize(l + v);
                PBRInfo pbrInputs = PBRInfo(
                    NdotL, NdotV, clamp(dot(n, h), 0.0, 1.0), clamp(dot(l, h), 0.0, 1.0), clamp(dot(v, h), 0.0, 1.0),
                    perceptualRoughness, metallic,
                    specularEnvironmentR0, specularEnvironmentR90, alphaRoughness,
                    diffuseColor, specularColor
                );

                float3 lightRadiance = light.color.rgb * light.color.w * attenuation;
                // A toon surface (ToonShading.slang). Here the light's shadow map is in its attenuation and its shadow ray comes after the
                // sum (below), so on a transparent toon surface a soft shadow-map edge dims the light instead of being banded with it.
                if (allowExtendedShading && instance.shadingModel == ShadingModelToon)
                    contribution = toon_direct_light(ubo, toon_settings(gpuMaterial), diffuseColor, baseColor.rgb, metallic, n, v, l, NdotL, 1.0,
                                                     lightRadiance);
                else if (isSubsurface)
                {
                    float3 sssColor = gpuMaterial.subsurfaceColor;
                    if (gpuMaterial.subsurfaceColorTextureIndex != 0xFFFFFFFF)
                        sssColor *= SampleMaterialTextureBias(ubo, gpuMaterial.subsurfaceColorTextureIndex, sampLinearHandle,
                                                              material_texture_uv(gpuMaterial, gpuMaterial.subsurfaceColorTextureSet, vertIn.uv0, vertIn.uv1),
                                                              ubo.textureLodBias, allowVirtualTextures).rgb;
#ifdef NOX_MATERIAL_GRAPH
                    if ((graphIn.material.graphOutputs2 & MaterialGraphOutput2SubsurfaceColor) != 0u)
                        sssColor = saturate(graphOut.subsurfaceColor);
#endif
                    contribution = subsurface_direct_light(subsurface_settings(gpuMaterial, sssColor), pbrInputs, n, v, l, NdotL_signed, 1.0,
                                                           lightRadiance);
                }
                else
                    contribution = hasLobes ? evaluateDirectLightLobes(ubo, pbrInputs, lobeShading, n, v, l, lightRadiance)
                                            : evaluateDirectLight(pbrInputs, lightRadiance);
            }
            directLighting += contribution;

            if (traceShadows && !shadowMapped && light_casts_shadows(light))
            {
                float weight = dot(contribution, float3(0.2126, 0.7152, 0.0722));
                uint weakest = 0;
                for (uint slot = 1; slot < ShadowedLightCount; ++slot)
                {
                    if (shadowedWeight[slot] < shadowedWeight[weakest])
                        weakest = slot;
                }
                if (weight > shadowedWeight[weakest])
                {
                    shadowedContribution[weakest] = contribution;
                    shadowedDirection[weakest] = l;
                    shadowedDistance[weakest] = lightDistance;
                    shadowedWeight[weakest] = weight;
                }
            }
        }
    }

    // A light hidden from this point takes its share back out. The ray leaves a little above the surface (the normal faces every
    // light that was summed: the loop skips the others).
    if (traceShadows)
    {
        float3 shadowOrigin = vertIn.worldPos + n * raster_surface_bias(ubo, vertIn.worldPos, 0.01 * ubo.unitsPerMeter);
        [loop]
        for (uint slot = 0; slot < ShadowedLightCount; ++slot)
        {
            if (shadowedWeight[slot] > 0.0 &&
                forwardShadowed(ubo, shadowOrigin, shadowedDirection[slot], max(shadowedDistance[slot] - 0.01 * ubo.unitsPerMeter, 0.0)))
                directLighting -= shadowedContribution[slot];
        }
        directLighting = max(directLighting, float3(0.0));
    }

#ifdef NOX_CUSTOM_LIT
    // The ambient as a white matte surface (diffuse) and a perfect mirror of this roughness (F0 = F90 = 1) receive it: what the Material
    // Shader's ambient() gets (CustomLitAmbient, as the deferred Custom Lit pass gives it).
    if (customLit)
    {
        diffuseColor = float3(1.0);
        specularColor = float3(1.0);
        specularEnvironmentR0 = float3(1.0);
        specularEnvironmentR90 = float3(1.0);
    }
#endif
    // The lobes' ambient (as DeferredLighting.slang): the film's Fresnel as the split sum's F0, an anisotropic surface's environment
    // along its bent reflection.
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
        1.0, NdotV, 1.0, 1.0, 1.0,
        perceptualRoughness, metallic,
        specularEnvironmentR0, specularEnvironmentR90, alphaRoughness,
        diffuseColor, specularColor
    );
    // Read ahead of getIBLContribution: it needs this for the specular occlusion approximation (see
    // iblSpecularOcclusion in PBRLighting.slang), not just to darken the final color the way it used to be used below.
    // Combined with SSAO/RTAO (whichever ran this frame -- set by Renderer::addForward3DPass, after the opaque
    // G-buffer path's own occlusion pass; this shader has no G-buffer to read it from the way DeferredLighting.slang
    // does): a material's own baked AO map is per-material detail no screen-space pass will ever pick up (grout
    // lines in a tile texture); SSAO/RTAO is contact/geometric occlusion no baked texture accounts for either.
    float ao = 1.0;
    if (instance.occlusionTextureIndex != 0xFFFFFFFF)
    {
        ao = 1.0 + instance.occlusionStrength *
                   (SampleMaterialTextureBias(ubo, instance.occlusionTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.occlusionTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures).r - 1.0);
    }
    ao *= vertexOcclusion;
#ifdef NOX_MATERIAL_GRAPH
    if ((graphOutputs & MaterialGraphOutputOcclusion) != 0u)
        ao = saturate(graphOut.occlusion);
    if ((graphIn.material.graphOutputs2 & MaterialGraphOutput2AOLightAffect) != 0u)
        directLighting *= lerp(1.0, ao, saturate(graphOut.aoLightAffect));
#endif
    // The screen-space AO at this pixel is the opaque surface's behind it: right for a decal lying on that surface, wrong for glass
    // or anything standing in front of it (the background's occlusion, noisy and sliding as the camera moves). Only where this
    // surface is the one the pixel sees (the screen-probe GI's distance says so; without it, only what lets no light through).
    if (pushConstant.ssaoTextureIndex != 0xFFFFFFFF && transmission <= 0.0)
    {
        float3 unusedIrradiance;
        const bool onSurfaceBehind = ubo.screenGIDistanceTextureIndex == 0xFFFFFFFF || sample_screen_gi(ubo, vertIn.worldPos, unusedIrradiance);
        if (onSurfaceBehind)
        {
            ao *= ambient_occlusion_at(ubo, pushConstant.ssaoTextureIndex, int2(vertIn.pos.xy), vertIn.pos.z);
        }
    }

    // The raster probe volume (no screen-probe GI or DDGI this frame): gather the 8 surrounding probes once and reuse for both
    // reflections (sky visibility + occluded room bounce) and diffuse irradiance below.
    IrradianceVolumeLight volumeSample;
    const bool hasVolumeSample = (!allowSceneGI || (ubo.screenGITextureIndex == 0xFFFFFFFF && ubo.enableDDGI == 0)) &&
                                 irradiance_volume_light(ubo, vertIn.worldPos, n, environmentReflection, volumeSample);
    float volumeSkyVisibility = 1.0;
    float3 volumeOccludedRadiance = float3(0.0);
    if (hasVolumeSample)
    {
        volumeSkyVisibility = lerp(1.0, volumeSample.skyVisibility, volumeSample.weight);
        volumeOccludedRadiance = volumeSample.reflected;
    }
    IBLResult ibl = getIBLContributionOccluded(ubo, iblInputs, n, environmentReflection, ao, vertIn.worldPos, volumeSkyVisibility,
                                               volumeOccludedRadiance); // the reflection probes too
    float3 ambientDiffuse = ibl.diffuse;
    float3 ambientSpecular = ibl.specular;

    // With a GI technique running: the scene's diffuse light here (SceneGI.slang -- a decal gets exactly its wall's screen-probe
    // GI, glass the DDGI cascades), and the sky's reflection only as far as the sky reaches, as the deferred lighting does.
    float3 sceneIrradiance;
    float sceneSpecularOcclusion = 1.0;
    if (allowSceneGI && (ubo.screenGITextureIndex != 0xFFFFFFFF || ubo.enableDDGI != 0) && sample_scene_gi(ubo, vertIn.worldPos, n, normalize(vertIn.normal), v, sceneIrradiance))
    {
        ambientDiffuse = sceneIrradiance * diffuseColor;
        sceneSpecularOcclusion = scene_gi_specular_occlusion(ubo, sceneIrradiance, n);
        ambientSpecular *= sceneSpecularOcclusion;
    }
    else if (hasVolumeSample)
    {
        const float3 volumeIrradiance = volumeSample.diffuse;
        ambientDiffuse = lerp(ambientDiffuse, volumeIrradiance * diffuseColor, volumeSample.weight);
        sceneSpecularOcclusion = volumeSkyVisibility;
    }
    // Underground in a voxel world (VX3): the ambient light so far as much as the sky reaches the point, as the deferred lighting
    // applies it (voxel_sky_visibility).
    if (ubo.voxelWorldReference != 0)
    {
        const float voxelSkyVisibility = voxel_sky_visibility(voxel_world(ubo), vertIn.worldPos, n);
        ambientDiffuse *= voxelSkyVisibility;
        ambientSpecular *= voxelSkyVisibility;
        sceneSpecularOcclusion *= voxelSkyVisibility;
    }
    // Screen-space GI: what its rays found for the opaque surface right behind -- a decal's wall (the same point along the pixel's
    // ray: 1 %, at least 3 cm), as the deferred lighting applies it there; glass and what stands in front keeps the above.
    if (ubo.ssgiTextureIndex != 0xFFFFFFFF && ubo.ssgiDepthTextureIndex != 0xFFFFFFFF && transmission <= 0.0)
    {
        const int2 pixel = int2(vertIn.pos.xy);
        Texture2D<float2> ssgiDepthTex = Texture2D<float2>.Handle(uint2(ubo.imageHeapIndexOffset + ubo.ssgiDepthTextureIndex, 0));
        const float surfaceViewZ = ssgiDepthTex.Load(int3(pixel, 0)).x;
        const float viewZ = mul(ubo.proj, mul(ubo.view, float4(vertIn.worldPos, 1.0))).w;
        if (surfaceViewZ > 0.0 && abs(viewZ - surfaceViewZ) <= max(0.01 * viewZ, 0.03 * ubo.unitsPerMeter))
        {
            Texture2D ssgiTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.ssgiTextureIndex, 0));
            const float4 ssgi = ssgiTex.Load(int3(pixel, 0));
            ambientDiffuse = ssgi.rgb * diffuseColor + saturate(1.0 - ssgi.a) * ambientDiffuse;
            const float skyOcclusion = 1.0 - 0.85 * saturate(ssgi.a);
            sceneSpecularOcclusion *= skyOcclusion;
            ambientSpecular *= skyOcclusion;
        }
    }

    // Smooth glass with ray traced glass on: its reflection traced like its refraction (the room around a jar on a counter, not
    // the sky the environment map holds), fading into the occluded environment reflection with roughness. Evaluated in one loop
    // together with traced refraction so D3D12 inlines only one copy of tracedRefraction / shadeRayHit per entry point.
    float tracedReflectionWeight = 0.0;
    if (allowRayQuery && (pushConstant.meshletCulling & MESHLET_RT_REFRACTION) != 0 && ubo.tlasDeviceAddress != 0 && transmission > 0.0)
        tracedReflectionWeight = saturate((RTRefractionMaxRoughness - perceptualRoughness) / (RTRefractionMaxRoughness - RTRefractionFullRoughness));
    float tracedWeight = 0.0;
    if (allowRayQuery && refraction)
    {
        if ((pushConstant.meshletCulling & MESHLET_RT_REFRACTION) != 0 && ubo.tlasDeviceAddress != 0 && instance.thickness > 0.0)
            tracedWeight = saturate((RTRefractionMaxRoughness - perceptualRoughness) / (RTRefractionMaxRoughness - RTRefractionFullRoughness));
    }
    // (A pane's own light only: what is behind it, traced or not, the pass before let through -- MESHLET_GLASS_ADD.)
    if (refraction && stackedGlass && (pushConstant.meshletCulling & MESHLET_GLASS_ADD) != 0)
        tracedWeight = 1.0;
    // (Not for a surface that reflects nothing, Specular Strength 0: glass voxels.)
    const bool doTracedReflection = allowRayQuery && tracedReflectionWeight > 0.0 && ubo.brdfLutIndex != 0xFFFFFFFF &&
                                    any(specularColor + specularEnvironmentR90 > 0.0);
    const bool doTracedRefraction = allowRayQuery && refraction && !(stackedGlass && (pushConstant.meshletCulling & MESHLET_GLASS_ADD) != 0) && tracedWeight > 0.0;
    float3 tracedBehind = float3(0.0);
    if (doTracedReflection || doTracedRefraction)
    {
        const float ior = max(instance.ior, 1.0);
        const float4x4 model = instance.modelMatrix;
        const float modelScale = (length(float3(model[0][0], model[1][0], model[2][0])) + length(float3(model[0][1], model[1][1], model[2][1])) +
                                  length(float3(model[0][2], model[1][2], model[2][2]))) / 3.0;
        const bool dispersive = (gpuMaterial.lobes & MaterialLobeDispersion) != 0u;
        const float3 iors = dispersive ? dispersion_iors(ior, gpuMaterial.dispersion) : float3(ior);
        const uint firstRay = doTracedReflection ? 0u : 1u;
        const uint endRay = doTracedRefraction ? (dispersive ? 4u : 2u) : 1u;
        [loop]
        for (uint rayIndex = firstRay; rayIndex < endRay; ++rayIndex)
        {
            const bool isRefl = (rayIndex == 0u);
            const uint channel = rayIndex - 1u;
            const float3 rayRadiance = tracedRefraction(ubo, instance, vertIn.drawID, vertIn.worldPos, n, v,
                                                        isRefl ? 1.0 : iors[channel], modelScale, isRefl);
            if (isRefl)
            {
                Texture2D brdfTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.brdfLutIndex, 0));
                const float2 brdf = brdfTex.SampleLevel(SamplerState.Handle(uint2(SamplerIndex::SAMPLER_BRDFLUT, 0)),
                                                        float2(NdotV, 1.0 - perceptualRoughness), 0).rg;
                ambientSpecular = lerp(ambientSpecular, rayRadiance * (specularColor * brdf.x + specularEnvironmentR90 * brdf.y),
                                       tracedReflectionWeight);
            }
            else if (!dispersive)
            {
                tracedBehind = rayRadiance * tracedWeight;
            }
            else
            {
                tracedBehind[channel] = rayRadiance[channel] * tracedWeight;
            }
        }
    }

    // Raster (no traced reflection): screen-space reflection, as the opaque surfaces get from SSR.slang -- the mirror ray marched
    // through this frame's opaque depth (SSRCommon.slang), what it hits read from the refraction source (the opaque scene lit this
    // frame, its blur mips for the roughness), over the environment / probes / volume above where it finds something on screen. The
    // glass showed only those (the sky, indoors) where the opaque surfaces around it reflected the room.
    if (tracedReflectionWeight < 1.0 && ubo.transparentSSRDepthTextureIndex != 0xFFFFFFFF && pushConstant.refractionTextureIndex != 0xFFFFFFFF &&
        ubo.transparentSSRNormalTextureIndex != 0xFFFFFFFF && ubo.transparentSSRHiZTextureIndex != 0xFFFFFFFF && perceptualRoughness < ubo.ssrMaxRoughness && ubo.brdfLutIndex != 0xFFFFFFFF)
    {
        Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + ubo.transparentSSRDepthTextureIndex, 0));
        uint depthWidth, depthHeight;
        depthTex.GetDimensions(depthWidth, depthHeight);
        const float2 viewportSize = float2(float(depthWidth), float(depthHeight));
        const float3 reflected = normalize(reflect(-v, n));
        const float3 start = vertIn.worldPos + n * raster_surface_bias(ubo, vertIn.worldPos, 0.01 * ubo.unitsPerMeter);
        Texture2D<float> hizTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + ubo.transparentSSRHiZTextureIndex, 0));
        float2 hitUV;
        float hitDepth;
        float rayConfidence;
        if (ssr_march(ubo, depthTex, hizTex, ubo.transparentSSRHiZLevels, start, reflected, ubo.ssrMaxDistance, ubo.ssrThickness,
                      ubo.ssrMaxSteps, viewportSize, hitUV, hitDepth, rayConfidence))
        {
            const int2 hitPixel = int2(hitUV * viewportSize);
            Texture2D normalTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.transparentSSRNormalTextureIndex, 0));
            const float3 hitNormalRaw = normalTex.Load(int3(hitPixel, 0)).rgb;
            // The back of a surface (its front faces along the ray) is not what the reflection sees.
            if (dot(hitNormalRaw, reflected) <= 0.1 * length(hitNormalRaw))
            {
                const float4 hitWorldH = mul(ubo.invViewProj, float4(hitUV.x * 2.0 - 1.0, 1.0 - hitUV.y * 2.0, hitDepth, 1.0));
                const float3 hitWorld = hitWorldH.xyz / hitWorldH.w;
                Texture2D refractionSource = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.refractionTextureIndex, 0));
                uint sourceWidth, sourceHeight, sourceLevels;
                refractionSource.GetDimensions(0, sourceWidth, sourceHeight, sourceLevels);
                // The roughness' cone where the ray lands: its blur mip (SSR.slang's).
                const float nearPlane = mul(ubo.proj, float4(0.0, 0.0, 1.0, 1.0)).z;
                const float hitDistance = length(hitWorld - start);
                const float hitZ = max(mul(ubo.view, float4(hitWorld, 1.0)).z, nearPlane);
                const float focal = mul(ubo.proj, float4(0.0, 1.0, 0.0, 0.0)).y;
                const float coneDiameter = 2.0 * hitDistance * perceptualRoughness * perceptualRoughness;
                const float conePixels = coneDiameter * focal * float(sourceHeight) / (2.0 * hitZ);
                const float mip = clamp(log2(max(conePixels, 1.0)), 0.0, float(max(sourceLevels, 1u) - 1u));
                SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
                const float3 radiance = max(refractionSource.SampleLevel(linearClamp, hitUV, mip).rgb, float3(0.0));

                const float roughnessFade = saturate((ubo.ssrMaxRoughness - perceptualRoughness) / 0.15);
                const float distanceFade = 1.0 - smoothstep(0.8, 1.0, hitDistance / max(ubo.ssrMaxDistance, 1e-4));
                const float confidence = rayConfidence * roughnessFade * distanceFade * ssr_edge_fade(hitUV) * (1.0 - tracedReflectionWeight);
                Texture2D brdfTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.brdfLutIndex, 0));
                const float2 brdf = brdfTex.SampleLevel(SamplerState.Handle(uint2(SamplerIndex::SAMPLER_BRDFLUT, 0)), float2(NdotV, 1.0 - perceptualRoughness), 0).rg;
                ambientSpecular = lerp(ambientSpecular, radiance * (specularColor * brdf.x + specularEnvironmentR90 * brdf.y), confidence);
            }
        }
    }

    // The coat's and the sheen's ambient over the base's (lobe_ambient), each at its own roughness, occluded as the base's.
    float3 lobeBelow = float3(1.0); // what the sheen and the coat let through of what is below them (refraction too)
    if (hasLobes && (lobeShading.lobes.coat > 0.0 || (lobes.flags & MaterialLobeSheen) != 0u))
    {
        const float coatRoughness = clamp(lobes.coatRoughness, c_MinRoughness, 1.0);
        const float3 sheenRadiance = prefilteredRadiance(ubo, reflection, lobes.sheenRoughness) *
                                     iblSpecularOcclusion(NdotV, ao, lobes.sheenRoughness) * sceneSpecularOcclusion;
        const float3 coatRadiance = prefilteredRadiance(ubo, normalize(reflect(-v, lobes.coatNormal)), coatRoughness) *
                                    iblSpecularOcclusion(lobeShading.coatNdotV, ao, coatRoughness) * sceneSpecularOcclusion;
        lobeBelow = lobe_ambient(ubo, lobeShading, float3(1.0), float3(0.0), float3(0.0), NdotV);
        ambientDiffuse *= lobeBelow;
        ambientSpecular = lobe_ambient(ubo, lobeShading, ambientSpecular, coatRadiance, sheenRadiance, NdotV);
    }

    float3 color = (directLighting + ambientDiffuse + ambientSpecular) * ao;
#ifdef NOX_CUSTOM_LIT
    if (customLit)
    {
        // (The diffuse ambient above is a white surface's: ambient() applies the occlusion and its colour.) A blended Custom Lit
        // surface's transmission share is not taken out of its light here: ambient() gets the full light.
        customSurface.occlusion = ao;
        color = directLighting + custom_lit_ambient(gpuMaterial.customLitSlot, customSurface, custom_lit_make_ambient(ambientDiffuse, ambientSpecular));
    }
#endif

    float3 emissive = instance.emissiveFactor.rgb * instance.emissiveStrength;
    if (instance.emissiveTextureIndex != 0xFFFFFFFF)
    {
        emissive *= SampleMaterialTextureBias(ubo, instance.emissiveTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.emissiveTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures).rgb;
    }
#ifdef NOX_MATERIAL_GRAPH
    if ((graphOutputs & MaterialGraphOutputEmissive) != 0u)
        emissive = max(graphOut.emissive, float3(0.0));
#endif
    if (hasLobes)
        emissive *= 1.0 - lobeShading.coatWeight; // the coat over the emission (the spec's coated_emission)
    color += emissive;

    // The fog in front of the surface (aerial perspective, height fog) on its own light, and its scattered light where the surface
    // covers what is behind it. The background it lets through (refracted below, or blended) is already fogged at its distance.
    const float4 fog = sceneFogTerms(ubo, vertIn.worldPos);
    color = color * fog.a + fog.rgb * diffuseAlpha;

    if (refraction)
    {
        // What is behind the surface, seen along the refracted ray: through the volume's thickness (KHR_materials_volume, in model
        // units, so scaled with the model; 0 = thin-walled, no bending), blurred by the roughness the IOR leaves (as the Khronos
        // glTF viewer does), tinted by the base color, less what the surface reflects (Fresnel). Rough or thick glass reads a
        // blurrier mip; what is outside the screen is clamped to its edge.
        const float ior = max(instance.ior, 1.0);
        const float4x4 model = instance.modelMatrix;
        const float modelScale = (length(float3(model[0][0], model[1][0], model[2][0])) + length(float3(model[0][1], model[1][1], model[2][1])) +
                                  length(float3(model[0][2], model[1][2], model[2][2]))) / 3.0;

        // Smooth glass on the high rung: traced (H3, evaluated above into tracedBehind); rougher glass, or the lower rungs: the color
        // pyramid (H3b), both in between. Thin-walled glass (no volume) does not bend the view ray: what it shows is the lit scene
        // right behind it, which the color pyramid already holds with everything the deferred lighting gives it (GI, reflections,
        // shadows) -- tracing it again would only shade it more simply.
        float3 behind = tracedBehind;
        if (tracedWeight < 1.0)
        {
            Texture2D refractionSource = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.refractionTextureIndex, 0));
            uint sourceWidth, sourceHeight, sourceLevels;
            refractionSource.GetDimensions(0, sourceWidth, sourceHeight, sourceLevels);

            // The exit point's offset on screen from the surface's own pixel (the same projection the HDR image was drawn with), per
            // color channel with dispersion (each at its own IOR, dispersion_iors).
            const bool dispersive = (gpuMaterial.lobes & MaterialLobeDispersion) != 0u;
            const float3 iors = dispersive ? dispersion_iors(ior, gpuMaterial.dispersion) : float3(ior);
            const float4x4 viewProjection = mul(ubo.proj, ubo.view);
            const float4 surfaceClip = mul(viewProjection, float4(vertIn.worldPos, 1.0));
            float2 channelUV[3];
            float3 refracted = float3(0.0);
            for (uint channel = 0; channel < (dispersive ? 3u : 1u); ++channel)
            {
                refracted = refract(-v, n, 1.0 / iors[dispersive ? channel : 1u]);
                if (dot(refracted, refracted) < 1e-6)
                    refracted = -v;
                const float3 exitPoint = vertIn.worldPos + normalize(refracted) * instance.thickness * modelScale;
                const float4 exitClip = mul(viewProjection, float4(exitPoint, 1.0));
                float2 offset = float2(0.0);
                if (surfaceClip.w > 1e-5 && exitClip.w > 1e-5)
                    offset = (exitClip.xy / exitClip.w - surfaceClip.xy / surfaceClip.w) * float2(0.5, -0.5);
                channelUV[channel] = saturate(vertIn.pos.xy / float2(sourceWidth, sourceHeight) + offset);
            }
            const float2 uv = dispersive ? channelUV[1] : channelUV[0];

            float lod = log2(float(max(sourceWidth, sourceHeight))) * perceptualRoughness * saturate(ior * 2.0 - 2.0);
            // Under DLSS Ray Reconstruction the scene behind is its raw ray traced lighting (NRD is off), and RR's guides at a glass
            // pixel describe what is seen through it (RTXPT's convention for transmission). A blur mip of that raw image is noise
            // grown into blotches RR takes for detail -- the glass that stayed noisy. A sharp read leaves the noise where the guides
            // are, for RR to remove; rough glass is a little less blurred.
            if (ubo.rayReconstructionActive != 0)
                lod = min(lod, 1.0);
            SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
            // Through the volume's thickness: what it absorbs on the way (KHR_materials_volume attenuation).
            const float3 absorbed = volume_transmittance(instance.attenuationColor, instance.attenuationDistance * modelScale,
                                                         instance.thickness * modelScale / max(dot(normalize(refracted), -n), 0.1));
            const float sourceLod = min(lod, float(sourceLevels - 1));
            const float3 seen = dispersive ? float3(refractionSource.SampleLevel(linearClamp, channelUV[0], sourceLod).r,
                                                    refractionSource.SampleLevel(linearClamp, channelUV[1], sourceLod).g,
                                                    refractionSource.SampleLevel(linearClamp, channelUV[2], sourceLod).b)
                                           : refractionSource.SampleLevel(linearClamp, uv, sourceLod).rgb;
            behind += seen * absorbed * (1.0 - tracedWeight);
        }

        const float3 fresnel = specularEnvironmentR0 + (1.0 - specularEnvironmentR0) * pow(1.0 - NdotV, 5.0);
        color += behind * baseColor.rgb * (transmission * (1.0 - metallic)) * (1.0 - fresnel) * lobeBelow;
        output.color = float4(color * coverage, coverage); // added in the glass's second pass (the alpha unused)
        output.entityID = vertIn.entityID;
        transmittance = float3(1.0 - coverage); // what is behind is in its color already
        return output;
    }

    // Linear HDR, not tonemapped - this pipeline writes into the same m_hdrSceneResource as
    // everything else in the forward pass, which is only tonemapped once at the end of the frame.
    // Without the refraction source, the transmitted part lets the background through unbent.
    output.color = float4(color * coverage, coverage * diffuseAlpha);
    output.entityID = vertIn.entityID;

    // What it lets through, per channel (the OIT targets; AVBOIT's extinction): the uncovered share, and through the glass the
    // transmission tinted like the refraction path's -- its base color, its volume straight through, less its Fresnel reflection.
    if (transmission > 0.0)
    {
        const float4x4 model = instance.modelMatrix;
        const float modelScale = (length(float3(model[0][0], model[1][0], model[2][0])) + length(float3(model[0][1], model[1][1], model[2][1])) +
                                  length(float3(model[0][2], model[1][2], model[2][2]))) / 3.0;
        const float3 absorbed = volume_transmittance(instance.attenuationColor, instance.attenuationDistance * modelScale,
                                                     instance.thickness * modelScale);
        const float3 fresnel = specularEnvironmentR0 + (1.0 - specularEnvironmentR0) * pow(1.0 - NdotV, 5.0);
        const float3 throughGlass = saturate(baseColor.rgb * (transmission * (1.0 - metallic)) * (1.0 - fresnel) * absorbed * lobeBelow);
        transmittance = (1.0 - coverage) + coverage * throughGlass;
    }
    else
        transmittance = float3(1.0 - output.color.a);

    return output;
}

#ifndef NOX_CUSTOM_LIT // (not in the Custom Lit build: above)
// --- The irradiance volume's probe capture (Renderer::addIrradianceVolumePasses) -------------------------------------------------
// What each texel of a capture face sees, unlit: the surface's diffuse albedo, its emission and its normal. IrradianceProbeSH.slang
// keeps them per probe (packMain) and lights them again every frame (relightMain), so the light can change without drawing the
// scene again. Opaque, masked and unlit surfaces (an unlit one is its color, emitted).
struct FSOutputProbeCapture
{
    float4 albedo : SV_TARGET0;   // rgb: diffuse albedo, a: the normal's octahedral x
    float4 emission : SV_TARGET1; // rgb: emitted radiance, a: the normal's octahedral y
};

FSOutputProbeCapture evaluateProbeCapture(VSOutput vertIn, bool isFrontFace, PushConstantMeshlets pushConstant, bool allowVirtualTextures)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    SceneInstances instances = SceneInstances(ubo);
    InstanceData instance = instances[vertIn.drawID];
    SamplerState sampLinearHandle = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_REPEAT, 0));

    float4 baseColor = instance.workflow == PBR_WORKFLOW_METALLIC_ROUGHNESS ? instance.baseColorFactor : instance.diffuseFactor;
    if (instance.baseColorTextureIndex != 0xFFFFFFFF)
        baseColor *= SampleMaterialTextureBias(ubo, instance.baseColorTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.baseColorTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures);
    baseColor *= (instance.vertexColors & GpuMeshVertexOcclusion) != 0u ? float4(vertIn.color.rgb, 1.0) : vertIn.color; // (alpha: occlusion, not opacity)
    if (instance.alphaMode == 1 && baseColor.a < instance.alphaMaskCutoff)
        discard;

    float metallic = 0.0;
    if (instance.workflow == PBR_WORKFLOW_METALLIC_ROUGHNESS)
    {
        metallic = instance.metallicFactor;
        if (instance.metallicRoughnessTextureIndex != 0xFFFFFFFF)
            metallic *= SampleMaterialTextureBias(ubo, instance.metallicRoughnessTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.physicalDescriptorTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures).b;
        metallic = saturate(metallic);
    }
    else
    {
        // Specular-glossiness: the diffuse color is the albedo (what the specular color takes is not diffuse).
        float3 specular = instance.specularFactor.rgb;
        if (instance.metallicRoughnessTextureIndex != 0xFFFFFFFF)
            specular *= SampleMaterialTextureBias(ubo, instance.metallicRoughnessTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.physicalDescriptorTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures).rgb;
        baseColor.rgb *= 1.0 - max(max(specular.r, specular.g), specular.b);
    }

    float3 n = (instance.normalTextureIndex != 0xFFFFFFFF) ? getNormal(ubo, instance, vertIn, sampLinearHandle, allowVirtualTextures) : normalize(vertIn.normal);
    if (instance.doubleSided != 0 && !isFrontFace)
        n = -n;

    float3 emission = instance.emissiveFactor.rgb * instance.emissiveStrength;
    if (instance.emissiveTextureIndex != 0xFFFFFFFF)
        emission *= SampleMaterialTextureBias(ubo, instance.emissiveTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.emissiveTextureSet, vertIn.uv0, vertIn.uv1), ubo.textureLodBias, allowVirtualTextures).rgb;
    float3 albedo = baseColor.rgb * (1.0 - metallic);
    if (instance.shadingModel == ShadingModelUnlit)
    {
        emission = baseColor.rgb;
        albedo = float3(0.0);
    }

    const float2 octahedral = oct_encode(n);
    FSOutputProbeCapture output;
    output.albedo = float4(albedo, octahedral.x);
    output.emission = float4(emission, octahedral.y);
    return output;
}

[shader("fragment")]
FSOutputProbeCapture captureFragMain(VSOutput vertIn, bool isFrontFace : SV_IsFrontFace, uniform PushConstantMeshlets pushConstant)
{
    return evaluateProbeCapture(vertIn, isFrontFace, pushConstant, true);
}

[shader("fragment")]
FSOutputProbeCapture captureFragMainNoVT(VSOutput vertIn, bool isFrontFace : SV_IsFrontFace, uniform PushConstantMeshlets pushConstant)
{
    return evaluateProbeCapture(vertIn, isFrontFace, pushConstant, false);
}
#endif

#if !defined(NOX_CUSTOM_LIT) && !defined(NOX_MATERIAL_GRAPH)
// --- The voxel world in the forward views (VX3; Renderer::addExtraViewPasses, addReflectionProbePasses) ----------------------------
// The brick boxes (Voxel.slang brickTaskMain / brickMeshMain) walked from the view's camera; the voxel hit shaded by shadeSurface with its
// material as an instance's (its base color, roughness, metallic, emission; no textures): the light meshes get in these views -- the
// sun and the local lights with their shadows, GI, the sky.
struct VoxelForwardOutput
{
    float4 color : SV_TARGET0;
    int entityID : SV_TARGET1;
    float depth : SV_DepthLessEqual; // reverse-Z: the voxel lies behind the box face that was rasterized
};

struct VoxelForwardNearOutput
{
    float4 color : SV_TARGET0;
    int entityID : SV_TARGET1;
    float depth : SV_Depth; // a near brick may be drawn from its far side (the camera inside it): any depth
};

bool voxel_forward(VoxelBrickVertex input, PushConstantVoxelBricks pushConstant, out FSOutput shaded, out float depth)
{
    shaded = (FSOutput)0;
    depth = 0.0;
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    if (pushConstant.lodFade != 0u && !voxel_entry_fade_keep(world, input.entry, input.pos.xy))
        return false; // (VX6: the chunk's other level draws this pixel)
    VoxelSurfaceHit hit;
    if (!voxel_hit_from_eye(world, input.entry, ubo.cameraWorldPos.xyz, input.renderPos, hit))
        return false;
    const GpuVoxelMaterial material = voxel_material(world, voxel_material_id_lod(world, hit.slot, hit.local, hit.lod));

    InstanceValues instance = (InstanceValues)0;
    instance.modelMatrix = float4x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    instance.normalMatrix = instance.modelMatrix;
    instance.previousModelMatrix = instance.modelMatrix;
    instance.workflow = PBR_WORKFLOW_METALLIC_ROUGHNESS;
    // (the pixel's footprint from the screen derivatives of the hit point: a fragment shader)
    const float3 hitVoxel = voxel_from_render(world, hit.renderPos);
    const float pixelVoxels = max(length(ddx(hitVoxel)), length(ddy(hitVoxel)));
    instance.baseColorFactor = float4(saturate(voxel_surface_color(ubo, material, uint(hit.face), hitVoxel, pixelVoxels)), 1.0);
    instance.diffuseFactor = instance.baseColorFactor;
    instance.metallicFactor = saturate(material.metallic);
    instance.roughnessFactor = saturate(material.roughness);
    instance.emissiveFactor = max(material.emission.rgb, float3(0.0));
    instance.emissiveStrength = 1.0;
    instance.baseColorTextureIndex = 0xFFFFFFFF;
    instance.metallicRoughnessTextureIndex = 0xFFFFFFFF;
    instance.normalTextureIndex = 0xFFFFFFFF;
    instance.occlusionTextureIndex = 0xFFFFFFFF;
    instance.emissiveTextureIndex = 0xFFFFFFFF;
    instance.transmissionTextureIndex = 0xFFFFFFFF;
    instance.ior = 1.5;
    instance.shadingModel = ShadingModelDefaultLit;
    instance.normalScale = 1.0;
    instance.occlusionStrength = 1.0;
    for (uint channel = 0; channel < MaterialUVChannels; ++channel)
    {
        instance.uvRow0[channel] = float3(1.0, 0.0, 0.0);
        instance.uvRow1[channel] = float3(0.0, 1.0, 0.0);
    }
    instance.entityID = world.entityID;
    GpuMaterial gpuMaterial = (GpuMaterial)0;
    gpuMaterial.graphSlot = 0xFFFFFFFFu;

    // The hit as the mesh stage would hand it over (a tangent along the face, for the parts that read one).
    VSOutput vertIn = (VSOutput)0;
    vertIn.pos = input.pos;
    vertIn.worldPos = hit.renderPos;
    vertIn.normal = hit.normal;
    // The corner shading (as the G-buffer resolve: per voxel, or per cell on a coarse level) through the vertex occlusion.
    float cornerOcclusion = 1.0;
    if (hit.face >= 0 && hit.face < 6)
    {
        const int3 voxel = BufferRef<GpuVoxelChunk>(world.chunksReference)[hit.slot].chunk * 64 + hit.local;
        if (hit.lod == 0u)
            cornerOcclusion = voxel_corner_occlusion(world, voxel, uint(hit.face), voxel_in_face(world, voxel, uint(hit.face), hitVoxel));
        else
        {
            const int3 cell = voxel >> int(hit.lod);
            cornerOcclusion = voxel_corner_occlusion(world, cell, uint(hit.face), voxel_in_cell_face(world, cell, hit.lod, uint(hit.face), hitVoxel), hit.lod);
        }
    }
    instance.vertexColors = GpuMeshVertexColors | GpuMeshVertexOcclusion;
    vertIn.color = float4(1.0, 1.0, 1.0, cornerOcclusion);
    vertIn.entityID = world.entityID;
    vertIn.tangent = float4(abs(hit.normal.x) > 0.5 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0), 1.0);

    PushConstantMeshlets meshlets = (PushConstantMeshlets)0;
    meshlets.matrixReference = pushConstant.matrixReference;
    meshlets.ssaoTextureIndex = 0xFFFFFFFF;
    meshlets.refractionTextureIndex = 0xFFFFFFFF;
    meshlets.meshletCulling = MESHLET_SHADE_OPAQUE;
    float3 transmittance;
    shaded = shadeSurface(vertIn, true, meshlets, instance, gpuMaterial, transmittance, false);
    shaded.entityID = world.entityID;
    depth = voxel_view_depth(ubo, hit.renderPos, false);
    return true;
}

[shader("fragment")]
VoxelForwardOutput voxelForwardFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    FSOutput shaded;
    float depth;
    if (!voxel_forward(input, pushConstant, shaded, depth))
        discard;
    VoxelForwardOutput output;
    output.color = shaded.color;
    output.entityID = shaded.entityID;
    output.depth = min(depth, input.pos.z);
    return output;
}

[shader("fragment")]
VoxelForwardNearOutput voxelForwardNearFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    FSOutput shaded;
    float depth;
    if (!voxel_forward(input, pushConstant, shaded, depth))
        discard;
    VoxelForwardNearOutput output;
    output.color = shaded.color;
    output.entityID = shaded.entityID;
    output.depth = saturate(depth);
    return output;
}
#endif
