#include "shaderIO.h"
#include "SSRCommon.slang"

// Screen-space reflections (RS4, Settings > Screen-Space Reflections; vs the RT reflections, Reflection.slang). UE5's / Godot's
// approach: the mirror reflection ray marched in screen space through this frame's depth buffer (perspective-correct depth along the
// segment, McGuire & Mara 2014), refined by bisection at the first crossing within a thickness; the radiance at the hit is last
// frame's lit scene (reprojected through the previous camera) at the blur mip the roughness' cone covers there. The confidence fades
// at the screen's edges, towards the camera, with roughness and near the ray's end; the deferred lighting blends the environment /
// reflection probes in where it is low. filterMain then blurs it by roughness on its own surface (Godot's SSR filter). Only
// perspective cameras.

struct SSRPayload
{
    uint dummy;
};
groupshared SSRPayload gPayload;

[shader("task")]
[numthreads(1, 1, 1)]
void taskMain()
{
    DispatchMesh(1, 1, 1, gPayload);
}

struct MSOutput
{
    float4 pos : SV_Position;
};

static const float2 positions[3] = { float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0) };

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(3, 1, 1)]
void meshMain(in payload SSRPayload _payload, out indices uint3 triangles[1], out vertices MSOutput vertices[3], uint threadID : SV_GroupIndex)
{
    SetMeshOutputCounts(3, 1);
    if (threadID < 3)
        vertices[threadID].pos = float4(positions[threadID], 0.0, 1.0);
    if (threadID == 0)
        triangles[0] = uint3(0, 1, 2);
}

float4 traceReflection(MSOutput input, PushConstantSSR pushConstant);

[shader("fragment")]
float4 fragMain(MSOutput input, uniform PushConstantSSR pushConstant) : SV_Target0
{
    // Premultiplied: rgb = light x confidence (a), so the filter averages hits and misses correctly and the lighting blends once.
    const float4 reflection = traceReflection(input, pushConstant);
    return float4(reflection.rgb * reflection.a, reflection.a);
}

float4 traceReflection(MSOutput input, PushConstantSSR pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const int2 pixelCoord = min(int2(input.pos.xy) * int(pushConstant.traceStep), int2(pushConstant.viewportSize) - 1);
    const float2 viewportSize = pushConstant.viewportSize;
    Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
    const float depth = depthTex.Load(int3(pixelCoord, 0)).r;
    if (depth <= 0.0 || mul(ubo.proj, float4(0.0, 0.0, 2.0, 1.0)).w < 1.5) // the sky, or an orthographic camera
        return float4(0.0);

    Texture2D materialTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.materialTextureIndex, 0));
    const float materialRoughness = clamp(materialTex.Load(int3(pixelCoord, 0)).r, 0.0, 1.0);
    if (materialRoughness >= pushConstant.maxRoughness)
        return float4(0.0);

    const float2 uv = (float2(pixelCoord) + 0.5) / viewportSize;
    const float4 worldH = mul(pushConstant.invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    const float3 worldPos = worldH.xyz / worldH.w;
    Texture2D normalTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.normalTextureIndex, 0));
    const float3 rawNormal = normalTex.Load(int3(pixelCoord, 0)).rgb;
    const float lenN = length(rawNormal);
    if (lenN < 1e-6)
        return float4(0.0);
    const float3 pixelNormal = rawNormal / lenN;
    const float3 V = normalize(ubo.cameraWorldPos.xyz - worldPos);

    // Toksvig normal filtering (Toksvig 2004; UE's / Frostbite's roughness from normal variance, Godot 4's roughness limiter): the
    // reflection of a bumpy surface (a normal map's waves, cloth folds) is its average normal's, blurred by how much its normals
    // disagree. The 9 x 9 neighbours on this surface (every other pixel, view depth within 2 %): their mean normal is the ray's,
    // and its shortening (|mean| < 1) the variance added to the roughness: sigma^2 ~ 2 (1 - |mean|). The pixel's own mapped normal
    // made a mirror that swung with the slightest move of the camera on a wavy glossy awning; this one holds still and blurs as the
    // real reflection does. Flat glossy surfaces keep their mirror (their normals agree); curvature over 9 pixels adds little.
    const float nearPlaneZ = mul(ubo.proj, float4(0.0, 0.0, 1.0, 1.0)).z;
    const float viewZ = nearPlaneZ / depth;
    float3 normalSum = float3(0.0);
    float normalCount = 0.0;
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            const int2 p = clamp(pixelCoord + int2(x, y) * 2, int2(0), int2(viewportSize) - 1);
            const float d = depthTex.Load(int3(p, 0)).r;
            if (d <= 0.0 || abs(nearPlaneZ / d - viewZ) > 0.02 * viewZ)
                continue;
            const float3 n = normalTex.Load(int3(p, 0)).rgb;
            const float len = length(n);
            if (len > 1e-6)
            {
                normalSum += n / len;
                normalCount += 1.0;
            }
        }
    }
    float3 N = pixelNormal;
    float roughness = materialRoughness;
    if (normalCount > 0.0 && dot(normalSum, normalSum) > 1e-8)
    {
        const float meanLength = saturate(length(normalSum) / normalCount);
        N = normalize(normalSum);
        roughness = sqrt(min(1.0, materialRoughness * materialRoughness + 2.0 * (1.0 - meanLength)));
    }
    if (roughness >= pushConstant.maxRoughness)
        return float4(0.0);

    // The ray: the mirror direction, the same every frame (Godot's SSR): roughness is the blur of what it finds (the cone's mip of the
    // lit scene, below), not random directions. A sampled lobe (stochastic SSR, UE4 / Frostbite / FidelityFX) needs a heavy denoiser
    // and still showed as grain; this has no noise to remove.
    const float3 R = reflect(-V, N);

    // The Hi-Z trace through this frame's depth (SSRCommon.slang).
    const float3 start = worldPos + N * raster_surface_bias(ubo, worldPos, 0.01 * ubo.unitsPerMeter);
    Texture2D<float> hizTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.hizTextureIndex, 0));
    float2 hitUV;
    float hitDepth;
    float rayConfidence;
    if (!ssr_march(ubo, depthTex, hizTex, pushConstant.hizLevels, start, R, pushConstant.maxDistance, pushConstant.thickness,
                   pushConstant.maxSteps, viewportSize, hitUV, hitDepth, rayConfidence))
        return float4(0.0);
    const int2 hitPixel = int2(hitUV * viewportSize);
    const float nearPlane = mul(ubo.proj, float4(0.0, 0.0, 1.0, 1.0)).z;
    const float4 hitWorldH = mul(pushConstant.invViewProj, float4(hitUV.x * 2.0 - 1.0, 1.0 - hitUV.y * 2.0, hitDepth, 1.0));
    const float3 hitWorld = hitWorldH.xyz / hitWorldH.w;
    // The back of a surface (its front faces along the ray): not what the reflection sees.
    const float3 hitNormalRaw = normalTex.Load(int3(hitPixel, 0)).rgb;
    if (dot(hitNormalRaw, R) > 0.1 * length(hitNormalRaw))
        return float4(0.0);

    // Last frame's lit scene at the hit, through the previous camera (and its jitter: that image's pixels).
    const float4 previous = prev_frame_uv(ubo, hitWorld, viewportSize);
    if (previous.w <= 0.0)
        return float4(0.0);
    const float2 previousUV = previous.xy;
    if (any(previousUV <= 0.0) || any(previousUV >= 1.0))
        return float4(0.0);

    // The roughness' cone at the hit, in pixels: its blur mip (ColorPyramid.slang's 2x2 averages).
    const float hitDistance = length(hitWorld - start);
    const float hitZ = max(mul(ubo.view, float4(hitWorld, 1.0)).z, nearPlane);
    const float focal = mul(ubo.proj, float4(0.0, 1.0, 0.0, 0.0)).y;
    // The roughness' cone where the ray lands: the blur that stands for the glossy lobe (Godot's cone of mips).
    const float coneDiameter = 2.0 * hitDistance * roughness * roughness;
    const float conePixels = coneDiameter * focal * viewportSize.y / (2.0 * hitZ);
    const float mip = clamp(log2(max(conePixels, 1.0)), 0.0, float(max(pushConstant.historyMipCount, 1u) - 1u));
    Texture2D historyTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.historyTextureIndex, 0));
    SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
    const float3 radiance = historyTex.SampleLevel(linearClamp, previousUV, mip).rgb;

    const float roughnessFade = saturate((pushConstant.maxRoughness - roughness) / 0.15);
    const float distanceFade = 1.0 - smoothstep(0.8, 1.0, hitDistance / max(pushConstant.maxDistance, 1e-4));
    const float confidence = rayConfidence * roughnessFade * distanceFade * ssr_edge_fade(hitUV) * ssr_edge_fade(previousUV);
    return float4(max(radiance, float3(0.0)), confidence);
}

// --- filterMain ------------------------------------------------------------------------------------------------------------------
// Godot's SSR filter: the trace blurred by roughness on its own surface, this frame only. No temporal accumulation: the trace has no
// noise to average (one mirror ray, a fixed step offset), and reusing last frame's reflection, wherever it is reprojected to, makes it
// trail behind the camera.

[shader("fragment")]
float4 filterMain(MSOutput input, uniform PushConstantSSRFilter pushConstant) : SV_Target0
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const int2 pixelCoord = int2(input.pos.xy);
    const float2 viewportSize = pushConstant.viewportSize;
    Texture2D rawTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.rawTextureIndex, 0));
    // (the traced pixels: all of them, or the first of each block -- Half-Resolution Effects)
    const int step = int(pushConstant.traceStep);
    const int2 texel = pixelCoord / step;
    const int2 lastTexel = (int2(viewportSize) - 1) / step;
    const float4 raw = rawTex.Load(int3(texel, 0));
    Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
    const float depth = depthTex.Load(int3(pixelCoord, 0)).r;
    if (depth <= 0.0)
        return float4(0.0);
    Texture2D materialTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.materialTextureIndex, 0));
    const float roughness = saturate(materialTex.Load(int3(pixelCoord, 0)).r);
    if (roughness < 0.05 && step == 1)
        return raw; // a mirror: as traced
    // Rough surfaces reflect nothing here (traceReflection); just above the limit the blur fades out.
    const float fadeOut = saturate((ubo.ssrMaxRoughness + 0.1 - roughness) / 0.1);
    if (fadeOut <= 0.0)
        return float4(0.0);
    const float nearPlane = mul(ubo.proj, float4(0.0, 0.0, 1.0, 1.0)).z;
    const float viewZ = nearPlane / depth;

    // 5 x 5 neighbours on this surface (view depth within 2 %), Gaussian, wider for a rougher surface (about a pixel at roughness
    // 0.05, the whole 5 x 5 from 0.5 on); premultiplied, so hits and misses average correctly.
    const float spread = lerp(0.6, 2.5, saturate(roughness / 0.5));
    const float falloff = 1.0 / (2.0 * spread * spread);
    // Of half the pixels each way, the 4 x 4 around this one (as wide as the 5 x 5 and wider), fading to nothing where they end: as
    // smooth between two traced pixels as at one.
    const int first = step > 1 ? -1 : -2;
    Texture2D<float> tracedDepthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.tracedDepthTextureIndex, 0));
    const bool hasTracedDepth = step > 1 && pushConstant.tracedDepthTextureIndex != 0xFFFFFFFFu;
    float4 sum = float4(0.0);
    float weightSum = 0.0;
    for (int y = first; y <= 2; ++y)
    {
        for (int x = first; x <= 2; ++x)
        {
            const int2 t = clamp(texel + int2(x, y), int2(0), lastTexel);
            const int2 p = min(t * step, int2(viewportSize) - 1);
            const float d = hasTracedDepth ? tracedDepthTex.Load(int3(t, 0)).r : depthTex.Load(int3(p, 0)).r;
            if (d <= 0.0)
                continue;
            const float2 apart = float2(p - pixelCoord);
            float w = saturate(1.0 - abs(nearPlane / d - viewZ) / (0.02 * viewZ)) * exp(-dot(apart, apart) * falloff);
            if (step > 1)
            {
                const float2 fade = max(1.0 - abs(apart) / (2.0 * float(step)), 0.0);
                w *= fade.x * fade.y + 1e-4;
            }
            sum += rawTex.Load(int3(t, 0)) * w;
            weightSum += w;
        }
    }
    return (weightSum > 1e-7 ? sum / weightSum : raw) * fadeOut;
}
