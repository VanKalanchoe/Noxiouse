#include "shaderIO.h"
#include "VoxelCommon.slang" // (voxel_made)

// Screen-space global illumination (RS5b, Settings > Screen-Space GI; UE5's SSGI): per pixel `rayCount` rays, cosine-distributed
// around the normal (turned per pixel and frame), marched through this frame's depth buffer as SSR.slang marches its mirror ray; a ray
// that hits takes last frame's lit scene there (reprojected; the SSR history). Monte Carlo: with cosine-distributed rays the mean
// radiance is the irradiance / pi, so traceMain writes the sum of the hits' radiance / rayCount (rgb) and the share of rays that hit
// (a) -- the deferred lighting adds the frame's other ambient for the rest. A ray reads the lit scene at the mip its cone covers where
// it lands, each hit held below a firefly limit. denoiseMain averages 5x5 neighbours of the same surface (brightness-weighted) and
// accumulates over frames where last frame saw the same surface. At half resolution (the default, as Unreal's) one pixel of each 2 x 2
// block traces, another one every frame, and denoiseMain's 5x5 are those: every pixel takes its neighbours' rays by its own depth and
// normal. Perspective cameras only.

struct SSGIPayload
{
    uint dummy;
};
groupshared SSGIPayload gPayload;

[shader("task")]
[numthreads(1, 1, 1)]
void taskMain()
{
    DispatchMesh(1, 1, 1, gPayload);
}

// The pixel a ray texel stands for this frame.
int2 ssgi_traced_pixel(int2 texel, uint traceStep, uint traceOffset, float2 viewportSize)
{
    return min(texel * int(traceStep) + int2(int(traceOffset & 0xFFFFu), int(traceOffset >> 16)), int2(viewportSize) - 1);
}

struct MSOutput
{
    float4 pos : SV_Position;
};

static const float2 positions[3] = { float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0) };

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(3, 1, 1)]
void meshMain(in payload SSGIPayload _payload, out indices uint3 triangles[1], out vertices MSOutput vertices[3], uint threadID : SV_GroupIndex)
{
    SetMeshOutputCounts(3, 1);
    if (threadID < 3)
        vertices[threadID].pos = float4(positions[threadID], 0.0, 1.0);
    if (threadID == 0)
        triangles[0] = uint3(0, 1, 2);
}

float2 ssgi_clip_to_uv(float4 clip)
{
    return float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5);
}

float3 ssgi_world_position(float4x4 invViewProj, float2 uv, float depth)
{
    const float4 h = mul(invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    return h.xyz / h.w;
}

struct SSGITraceOutput
{
    float4 light : SV_Target0;
    float4 surface : SV_Target1; // the traced pixel's normal and depth (0: nothing there), beside each other for the two filters
};

float4 trace_light(MSOutput input, PushConstantSSGI pushConstant, out float4 surface);

[shader("fragment")]
SSGITraceOutput traceMain(MSOutput input, uniform PushConstantSSGI pushConstant)
{
    SSGITraceOutput output;
    output.light = trace_light(input, pushConstant, output.surface);
    return output;
}

float4 trace_light(MSOutput input, PushConstantSSGI pushConstant, out float4 surface)
{
    surface = float4(0.0);
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const float2 viewportSize = pushConstant.viewportSize;
    const int2 pixelCoord = ssgi_traced_pixel(int2(input.pos.xy), pushConstant.traceStep, pushConstant.traceOffset, viewportSize);
    Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
    Texture2D<float> hizTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.hizTextureIndex, 0));
    const float depth = depthTex.Load(int3(pixelCoord, 0)).r;
    if (depth <= 0.0 || mul(ubo.proj, float4(0.0, 0.0, 2.0, 1.0)).w < 1.5)
        return float4(0.0);

    const float2 uv = (float2(pixelCoord) + 0.5) / viewportSize;
    const float3 worldPos = ssgi_world_position(pushConstant.invViewProj, uv, depth);
    Texture2D normalTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.normalTextureIndex, 0));
    const float3 rawNormal = normalTex.Load(int3(pixelCoord, 0)).rgb;
    if (dot(rawNormal, rawNormal) < 1e-8)
        return float4(0.0);
    const float3 N = normalize(rawNormal);
    surface = float4(N, depth);
    float3 tangent = normalize(cross(abs(N.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0), N));
    const float3 bitangent = cross(N, tangent);

    const float nearPlane = mul(ubo.proj, float4(0.0, 0.0, 1.0, 1.0)).z;
    const float4x4 viewProj = mul(ubo.proj, ubo.view);
    const float3 start = worldPos + N * raster_surface_bias(ubo, worldPos, 0.01 * ubo.unitsPerMeter);
    Texture2D historyTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.historyTextureIndex, 0));
    SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));

    // Per pixel and frame: interleaved gradient noise and an R2 sequence for the rays' directions and the steps' offset.
    const float2 noisePixel = float2(pixelCoord) + float(pushConstant.frameIndex % 64u) * float2(5.588238, 3.45367);
    const float ign = frac(52.9829189 * frac(0.06711056 * noisePixel.x + 0.00583715 * noisePixel.y));
    const uint rays = clamp(pushConstant.rayCount, 1u, 8u);
    const uint steps = clamp(pushConstant.steps, 4u, 64u);
    // Fireflies: a hit's radiance at most SSGIMaxMiddleGreys x middle grey at this frame's exposure (luminance; the color kept).
    const float exposure = scene_exposure(ubo, pushConstant.autoExposureTextureIndex, pushConstant.exposureCompensation,
                                          pushConstant.autoExposureMinEV, pushConstant.autoExposureMaxEV);
    const float maxLuminance = SSGIMaxMiddleGreys * 0.18 / exposure;
    // The share of the hemisphere one ray stands for, as a cone: what it sees of the scene is that wide where it lands (UE's SSGI
    // reads its color pyramid the same way). A small bright lamp is then its surroundings' average, not a speck.
    const float coneTan = 0.75 / sqrt(float(rays));
    const float maxMip = max(float(pushConstant.historyMipCount) - 1.0, 0.0);
    float3 radianceSum = float3(0.0);
    float hits = 0.0;
    for (uint ray = 0; ray < rays; ++ray)
    {
        const float2 xi = frac(float2(ign, frac(ign * 1.6180339887 + 0.5)) + float(ray) * float2(0.7548776662, 0.5698402910));
        // Cosine-distributed around the normal.
        const float r = sqrt(xi.x);
        const float phi = 6.283185307 * xi.y;
        const float3 direction = normalize(tangent * (r * cos(phi)) + bitangent * (r * sin(phi)) + N * sqrt(max(1.0 - xi.x, 0.0)));

        float rayLength = pushConstant.maxDistance;
        const float3 viewDirection = mul(ubo.view, float4(direction, 0.0)).xyz;
        const float startZ = mul(ubo.view, float4(start, 1.0)).z;
        if (viewDirection.z < 0.0)
            rayLength = min(rayLength, max(startZ - 2.0 * nearPlane, 0.0) / -viewDirection.z);
        if (rayLength <= 0.0)
            continue;
        const float4 clip0 = mul(viewProj, float4(start, 1.0));
        const float4 clip1 = mul(viewProj, float4(start + direction * rayLength, 1.0));
        const float2 uv0 = ssgi_clip_to_uv(clip0);
        const float2 uv1 = ssgi_clip_to_uv(clip1);
        const float stepLength = length((uv1 - uv0) * viewportSize) / float(steps); // pixels (an average step's)
        const float invW0 = 1.0 / clip0.w;
        const float invW1 = 1.0 / clip1.w;
        float previousT = 0.0;
        float2 hitUV = float2(0.0);
        float hitDepth = 0.0;
        for (uint i = 0; i < steps; ++i)
        {
            // Steps denser near the pixel (the light close by matters most).
            const float s = (float(i) + frac(ign + float(ray) * 0.618)) / float(steps);
            const float t = s * s;
            const float2 sampleUV = lerp(uv0, uv1, t);
            if (any(sampleUV <= 0.0) || any(sampleUV >= 1.0))
                break;
            const float rayZ = 1.0 / lerp(invW0, invW1, t);
            const int2 samplePixel = int2(sampleUV * viewportSize);
            // Steps far apart land all over the picture, each in another part of the graphics card's memory: they read the closest-depth
            // pyramid, a level smaller than the step is long (a third of the pass's time; the picture differs by its own noise).
            const float stepPixels = 2.0 * s * stepLength;
            float sceneDepth;
            if (stepPixels > 4.0 && pushConstant.hizTextureIndex != 0xFFFFFFFFu)
            {
                const int mip = clamp(int(log2(stepPixels)) - 2, 0, min(int(pushConstant.hizLevels) - 1, 3));
                const int2 levelSize = max(int2(viewportSize) >> (mip + 1), int2(1));
                sceneDepth = hizTex.Load(int3(min(samplePixel >> (mip + 1), levelSize - 1), mip)).r;
            }
            else
                sceneDepth = depthTex.Load(int3(samplePixel, 0)).r;
            if (sceneDepth > 0.0)
            {
                const float behind = rayZ - nearPlane / sceneDepth;
                const float stepZ = abs(rayZ - 1.0 / lerp(invW0, invW1, previousT));
                if (behind > 0.0 && behind < max(pushConstant.thickness, 1.5 * stepZ))
                {
                    hitUV = sampleUV;
                    hitDepth = sceneDepth;
                    break;
                }
            }
            previousT = t;
        }
        // (what the ray found is read after the loop: within it, the rays beside this one would wait for every hit)
        if (hitDepth > 0.0)
        {
            const int2 hitPixel = int2(hitUV * viewportSize);
            // The back of a surface lights nothing towards the ray.
            const float3 hitNormal = normalTex.Load(int3(hitPixel, 0)).rgb;
            if (dot(hitNormal, direction) < 0.0)
            {
                const float3 hitWorld = ssgi_world_position(pushConstant.invViewProj, hitUV, hitDepth);
                const float4 previous = prev_frame_uv(ubo, hitWorld, viewportSize);
                const float2 previousUV = previous.xy;
                if (previous.w > 0.0 && all(previousUV > 0.0) && all(previousUV < 1.0))
                {
                    // The cone's width where it lands, in pixels: the mip of the lit scene to read.
                    const float travelPixels = length((hitUV - uv0) * viewportSize);
                    const float mip = clamp(log2(max(travelPixels * coneTan, 1.0)), min(1.0, maxMip), maxMip);
                    float3 radiance = max(historyTex.SampleLevel(linearClamp, previousUV, mip).rgb, float3(0.0));
                    const float luminance = dot(radiance, float3(0.2126, 0.7152, 0.0722));
                    if (luminance > maxLuminance)
                        radiance *= maxLuminance / luminance;
                    radianceSum += radiance;
                    hits += 1.0;
                }
            }
        }
    }
    return float4(radianceSum / float(rays), hits / float(rays));
}

// Voxels: small faces that hide each other all the time as the camera moves. The history keeps which way each texel's face looked beside
// its frame count (frames + 64 x this; a mesh: 0), and a voxel face takes the history of its own kind of face only.
float ssgi_face_code(float3 normal)
{
    const float3 a = abs(normal);
    const int axis = a.x > a.y && a.x > a.z ? 0 : (a.y > a.z ? 1 : 2);
    return float(1 + axis * 2 + (normal[axis] < 0.0 ? 1 : 0));
}

struct SSGIDenoiseOutput
{
    float4 accumulated : SV_Target0;
    float2 depthHistory : SV_Target1; // view depth, frames accumulated (next frame's validation)
};

[shader("fragment")]
SSGIDenoiseOutput denoiseMain(MSOutput input, uniform PushConstantSSGIDenoise pushConstant)
{
    SSGIDenoiseOutput output;
    output.accumulated = float4(0.0);
    output.depthHistory = float2(0.0);
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const float2 viewportSize = pushConstant.viewportSize;
    // (every pixel, or only those that sent rays this frame: Half-Resolution Effects)
    const int2 pixelCoord = pushConstant.denoiseStep > 1 ? ssgi_traced_pixel(int2(input.pos.xy), pushConstant.traceStep, pushConstant.traceOffset, viewportSize)
                                                         : int2(input.pos.xy);
    Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
    const float depth = depthTex.Load(int3(pixelCoord, 0)).r;
    if (depth <= 0.0)
        return output;
    Texture2D rawTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.rawTextureIndex, 0));
    Texture2D surfaceTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.surfaceTextureIndex, 0));
    Texture2D normalTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.normalTextureIndex, 0));
    const float3 normal = normalize(normalTex.Load(int3(pixelCoord, 0)).rgb + float3(0.0, 1e-6, 0.0));
    const float nearPlane = mul(ubo.proj, float4(0.0, 0.0, 1.0, 1.0)).z;
    const float viewZ = nearPlane / depth;
    bool voxels = false;
    if (pushConstant.visibilityTextureIndex != 0xFFFFFFFF)
    {
        const uint visibilityID = Texture2D<uint2>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.visibilityTextureIndex, 0)).Load(int3(pixelCoord, 0)).x;
        voxels = visibilityID != 0u && voxel_made(ubo, visibilityID);
    }
    const float faceCode = voxels ? ssgi_face_code(normal) : 0.0;

    // 5x5 neighbours on the same surface (view depth within 2%, normals alike), Gaussian falloff -- each also by its brightness on
    // screen, 1 / (1 + luminance x exposure) (Karis' average): one bright outlier among them counts as little as it deserves.
    const float exposure = scene_exposure(ubo, pushConstant.autoExposureTextureIndex, pushConstant.exposureCompensation,
                                          pushConstant.autoExposureMinEV, pushConstant.autoExposureMaxEV);
    float4 sum = float4(0.0);
    float weightSum = 0.0;
    const int2 texel = pixelCoord / int(pushConstant.traceStep);
    const int2 lastTexel = (int2(viewportSize) - 1) / int(pushConstant.traceStep);
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            const int2 rayTexel = clamp(texel + int2(x, y), int2(0), lastTexel);
            const int2 p = ssgi_traced_pixel(rayTexel, pushConstant.traceStep, pushConstant.traceOffset, viewportSize);
            const float2 apart = float2(p - pixelCoord) / float(pushConstant.traceStep);
            const float4 surface = surfaceTex.Load(int3(rayTexel, 0));
            if (surface.a <= 0.0)
                continue;
            const float zWeight = saturate(1.0 - abs(nearPlane / surface.a - viewZ) / (0.02 * viewZ));
            const float alike = saturate(dot(surface.rgb, normal));
            const float alike2 = alike * alike;
            const float nWeight = alike2 * alike2 * alike2 * alike2;
            const float4 sample = rawTex.Load(int3(rayTexel, 0));
            const float w = zWeight * nWeight * exp(-0.25 * dot(apart, apart)) /
                            (1.0 + dot(sample.rgb, float3(0.2126, 0.7152, 0.0722)) * exposure);
            sum += sample * w;
            weightSum += w;
        }
    }
    float4 current = weightSum > 0.0 ? sum / weightSum : rawTex.Load(int3(texel, 0));

    // Where this surface was last frame (the previous camera), kept only where last frame saw the same depth there (no history from
    // what was in front or behind: disocclusions start over).
    float frames = 1.0;
    float4 result = current;
    float4 voxelHistory = float4(0.0); // (counts from the second frame)
    if (pushConstant.historyTextureIndex != 0xFFFFFFFF && pushConstant.historyDepthTextureIndex != 0xFFFFFFFF)
    {
        const float2 uv = (float2(pixelCoord) + 0.5) / viewportSize;
        const float4 worldH = mul(pushConstant.invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
        const float3 worldPos = worldH.xyz / worldH.w;
        const float4 previousFrame = prev_frame_uv(ubo, worldPos, viewportSize);
        const float2 previousUV = previousFrame.xy;
        if (previousFrame.w > 0.0 && all(previousUV > 0.0) && all(previousUV < 1.0))
        {
            Texture2D<float2> historyDepth = Texture2D<float2>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.historyDepthTextureIndex, 0));
            const float2 previous = historyDepth.Load(int3(int2(previousUV * viewportSize / float(pushConstant.denoiseStep)), 0));
            const float expectedZ = mul(ubo.prevView, float4(worldPos, 1.0)).z;
            if (voxels)
            {
                // The four texels around the place, each by where its pixel was, the same face's only.
                const float2 place = (previousUV * viewportSize - 0.5 - float2(float(pushConstant.historyOffset & 0xFFFFu), float(pushConstant.historyOffset >> 16))) /
                                     float(pushConstant.denoiseStep);
                const int2 base = int2(floor(place));
                const float2 f = place - float2(base);
                const int2 lastHistory = (int2(viewportSize) - 1) / int(pushConstant.denoiseStep);
                Texture2D historyTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.historyTextureIndex, 0));
                float4 historySum = float4(0.0);
                float framesSum = 0.0;
                float historyWeight = 0.0;
                for (int i = 0; i < 4; ++i)
                {
                    const int2 corner = int2(i & 1, i >> 1);
                    const int2 historyTexel = clamp(base + corner, int2(0), lastHistory);
                    const float2 kept = historyDepth.Load(int3(historyTexel, 0));
                    const float code = floor(kept.y / 64.0);
                    if (kept.x <= 0.0 || code != faceCode || abs(kept.x - expectedZ) >= 0.03 * expectedZ)
                        continue;
                    const float2 near = lerp(1.0 - f, f, float2(corner));
                    const float w = near.x * near.y + 0.001;
                    historySum += historyTex.Load(int3(historyTexel, 0)) * w;
                    framesSum += (kept.y - 64.0 * code) * w;
                    historyWeight += w;
                }
                if (historyWeight > 0.0)
                    frames = min(framesSum / historyWeight + 1.0, max(pushConstant.maxHistory, 1.0));
                if (historyWeight > 0.0)
                    voxelHistory = historySum / historyWeight;
            }
            else if (previous.x > 0.0 && abs(previous.x - expectedZ) < 0.05 * expectedZ)
            {
                Texture2D historyTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.historyTextureIndex, 0));
                SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
                // (the history's own size: rounded up, so not exactly half the picture)
                uint historyWidth, historyHeight;
                historyTex.GetDimensions(historyWidth, historyHeight);
                const float2 historyUV = pushConstant.denoiseStep > 1 ? previousUV * viewportSize / (float(pushConstant.denoiseStep) * float2(historyWidth, historyHeight))
                                                                      : previousUV;
                frames = min(fmod(previous.y, 64.0) + 1.0, max(pushConstant.maxHistory, 1.0));
                result = lerp(historyTex.SampleLevel(linearClamp, historyUV, 0.0), current, 1.0 / frames);
            }
        }
    }
    // A face that has just come into view: more rays from farther away on the same plane, until it has frames of its own.
    if (voxels && frames < 8.0)
    {
        const float3 worldPos = ssgi_world_position(pushConstant.invViewProj, (float2(pixelCoord) + 0.5) / viewportSize, depth);
        float4 wideSum = current;
        float wideWeight = 1.0;
        const float planeRoom = 0.004 * viewZ;
        for (int i = 0; i < 16; ++i)
        {
            const float angle = 2.39996323 * float(i);
            const int2 rayTexel = clamp(texel + int2(round(float2(cos(angle), sin(angle)) * (3.0 + 0.75 * float(i)))), int2(0), lastTexel);
            const float4 surface = surfaceTex.Load(int3(rayTexel, 0));
            if (surface.a <= 0.0 || dot(surface.rgb, normal) < 0.95)
                continue;
            const int2 p = ssgi_traced_pixel(rayTexel, pushConstant.traceStep, pushConstant.traceOffset, viewportSize);
            const float3 there = ssgi_world_position(pushConstant.invViewProj, (float2(p) + 0.5) / viewportSize, surface.a);
            if (abs(dot(there - worldPos, normal)) > planeRoom)
                continue;
            const float4 sample = rawTex.Load(int3(rayTexel, 0));
            const float w = 0.25 / (1.0 + dot(sample.rgb, float3(0.2126, 0.7152, 0.0722)) * exposure);
            wideSum += sample * w;
            wideWeight += w;
        }
        current = lerp(wideSum / wideWeight, current, saturate((frames - 1.0) / 7.0));
    }
    if (voxels)
        result = frames > 1.0 ? lerp(voxelHistory, current, 1.0 / frames) : current;
    output.accumulated = result;
    output.depthHistory = float2(viewZ, frames + 64.0 * faceCode);
    return output;
}

struct SSGIUpsampleOutput
{
    float4 accumulated : SV_Target0;
    float depth : SV_Target1; // view depth (what glass and decals find their surface by)
};

// The denoised light of the pixels that sent rays, at every pixel: the four around it, by distance, view depth and normal.
[shader("fragment")]
SSGIUpsampleOutput upsampleMain(MSOutput input, uniform PushConstantSSGIDenoise pushConstant)
{
    SSGIUpsampleOutput output;
    output.accumulated = float4(0.0);
    output.depth = 0.0;
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const float2 viewportSize = pushConstant.viewportSize;
    const int2 pixelCoord = int2(input.pos.xy);
    Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
    const float depth = depthTex.Load(int3(pixelCoord, 0)).r;
    if (depth <= 0.0)
        return output;
    Texture2D halfTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.rawTextureIndex, 0));
    Texture2D surfaceTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.surfaceTextureIndex, 0));
    Texture2D normalTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.normalTextureIndex, 0));
    const float3 normal = normalize(normalTex.Load(int3(pixelCoord, 0)).rgb + float3(0.0, 1e-6, 0.0));
    const float nearPlane = mul(ubo.proj, float4(0.0, 0.0, 1.0, 1.0)).z;
    const float viewZ = nearPlane / depth;
    const int step = int(pushConstant.traceStep);
    const int2 lastTexel = (int2(viewportSize) - 1) / step;
    const int2 offset = int2(int(pushConstant.traceOffset & 0xFFFFu), int(pushConstant.traceOffset >> 16));
    const float2 place = float2(pixelCoord - offset) / float(step);
    const int2 base = int2(floor(place));
    const float2 f = place - float2(base);
    float4 sum = float4(0.0);
    float weightSum = 0.0;
    float4 closest = float4(0.0);
    float closestApart = 1e30;
    for (int i = 0; i < 4; ++i)
    {
        const int2 corner = int2(i & 1, i >> 1);
        const int2 texel = clamp(base + corner, int2(0), lastTexel);
        const float4 surface = surfaceTex.Load(int3(texel, 0));
        if (surface.a <= 0.0)
            continue;
        const float4 value = halfTex.Load(int3(texel, 0));
        const float apart = abs(nearPlane / surface.a - viewZ);
        if (apart < closestApart)
        {
            closestApart = apart;
            closest = value;
        }
        const float2 near = lerp(1.0 - f, f, float2(corner));
        const float alike = saturate(dot(surface.rgb, normal));
        const float w = (near.x * near.y + 0.01) * saturate(1.0 - apart / (0.03 * viewZ)) * alike * alike * alike * alike;
        sum += value * w;
        weightSum += w;
    }
    output.accumulated = weightSum > 1e-4 ? sum / weightSum : closest;
    output.depth = viewZ;
    return output;
}
