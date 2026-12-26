#include "shaderIO.h"
#include "VoxelCommon.slang" // (voxel_made)

// Temporal anti-aliasing (Renderer::setTAAEnabled; DLSS / DLAA replaces it where it runs). The camera is jittered by a sub-pixel
// R2 sequence each frame; each pixel blends its new sample into the history reprojected with the motion vectors:
//   - the motion of the nearest surface of the 3 x 3 neighbourhood (edges keep the foreground's motion, no ghost outline);
//   - the history read with a 5-tap Catmull-Rom filter (sharp under motion, unlike bilinear);
//   - clipped to the box of the neighbourhood's colors (variance clipping in YCoCg): what the history holds that the pixel
//     cannot show anymore (disocclusion, moving light) is pulled to the nearest plausible color instead of ghosting;
//   - the new sample is the neighbourhood weighted by each sample's true distance to the pixel's centre (the jitter moved them all):
//     a line one pixel thin no longer swings with the jitter;
//   - blended in a tonemapped space (1 / (1 + luma)) so a few very bright samples do not flicker.

float3 rgb_to_ycocg(float3 c)
{
    return float3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

float3 ycocg_to_rgb(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

float luma(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

// Catmull-Rom over 4 x 4 texels with 5 bilinear taps (the corners dropped: they weigh almost nothing).
float3 sample_history_catmull_rom(Texture2D<float4> history, SamplerState linearClamp, float2 uv, float2 size)
{
    const float2 position = uv * size;
    const float2 center = floor(position - 0.5) + 0.5;
    const float2 f = position - center;
    const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const float2 w3 = f * f * (-0.5 + 0.5 * f);
    const float2 w12 = w1 + w2;
    const float2 offset12 = w2 / w12;
    const float2 texel = 1.0 / size;
    const float2 uv0 = (center - 1.0) * texel;
    const float2 uv3 = (center + 2.0) * texel;
    const float2 uv12 = (center + offset12) * texel;

    float3 result = float3(0.0);
    float weight = 0.0;
    float w;
    w = w12.x * w0.y; result += history.SampleLevel(linearClamp, float2(uv12.x, uv0.y), 0).rgb * w; weight += w;
    w = w0.x * w12.y; result += history.SampleLevel(linearClamp, float2(uv0.x, uv12.y), 0).rgb * w; weight += w;
    w = w12.x * w12.y; result += history.SampleLevel(linearClamp, float2(uv12.x, uv12.y), 0).rgb * w; weight += w;
    w = w3.x * w12.y; result += history.SampleLevel(linearClamp, float2(uv3.x, uv12.y), 0).rgb * w; weight += w;
    w = w12.x * w3.y; result += history.SampleLevel(linearClamp, float2(uv12.x, uv3.y), 0).rgb * w; weight += w;
    return max(result / max(weight, 1e-5), 0.0);
}

// How far the clip box is widened by the samples' swing around the result (their mean distance).
static const float SwingWidth = 3.0;

// Voxels: hard edges a few pixels apart all over the picture, each a little flicker with twenty frames of history. While the picture
// holds still they get fifty, a wider box and a longer memory of the swing; a change of light still clips the history at once.
static const float VoxelBlend = 0.02;
static const float VoxelSwingWidth = 6.0;
static const float VoxelSwingRate = 0.03;

// Pulls a color towards the box's centre until it is inside the box.
float3 clip_to_box(float3 color, float3 boxMin, float3 boxMax)
{
    const float3 center = 0.5 * (boxMax + boxMin);
    const float3 extent = 0.5 * (boxMax - boxMin) + 1e-5;
    const float3 offset = color - center;
    const float3 units = abs(offset / extent);
    const float largest = max(units.x, max(units.y, units.z));
    return largest > 1.0 ? center + offset / largest : color;
}

// The group's 8 x 8 pixels and one around them: tone mapped colour (YCoCg) and depth, read once for all the pixels that look at them.
static const int CacheWidth = 10;
groupshared float4 cache[CacheWidth * CacheWidth];

[shader("compute")]
[numthreads(8, 8, 1)]
void computeMain(uint3 tid : SV_DispatchThreadID, uint3 local : SV_GroupThreadID, uint localIndex : SV_GroupIndex, uint3 group : SV_GroupID,
                 uniform PushConstantTAA pc)
{

    Texture2D<float4> color = Texture2D<float4>.Handle(uint2(pc.colorIndex, 0));
    Texture2D<float> depth = Texture2D<float>.Handle(uint2(pc.depthIndex, 0));
    Texture2D<float2> velocity = Texture2D<float2>.Handle(uint2(pc.velocityIndex, 0));
    RWTexture2D<float4> output = RWTexture2D<float4>.Handle(uint2(pc.outputIndex, 0));
    RWTexture2D<float2> swingOutput = RWTexture2D<float2>.Handle(uint2(pc.swingOutputIndex, 0));

    const int2 pixel = int2(tid.xy);
    const int2 last = int2(pc.width, pc.height) - 1;

    const int2 cacheOrigin = int2(group.xy) * 8 - 1;
    for (uint i = localIndex; i < uint(CacheWidth * CacheWidth); i += 64u)
    {
        const int2 p = clamp(cacheOrigin + int2(int(i) % CacheWidth, int(i) / CacheWidth), int2(0, 0), last);
        float3 c = max(color.Load(int3(p, 0)).rgb, 0.0);
        if (any(isnan(c)) || any(isinf(c)))
            c = float3(0.0);
        c = min(c, 60000.0);
        cache[i] = float4(rgb_to_ycocg(c / (1.0 + luma(c))), depth.Load(int3(p, 0)));
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(tid.xy >= uint2(pc.width, pc.height)))
        return;

    // The neighbourhood: its color moments and its nearest surface (reverse Z: the largest depth).
    float3 m1 = float3(0.0);
    float3 m2 = float3(0.0);
    float nearestDepth = -1.0;
    int2 nearestOffset = int2(0, 0);
    float3 filtered = float3(0.0);
    // The jitter moved the image: what a pixel shows belongs `jitter` pixels back. A Gaussian close to the Blackman-Harris 3.3 window, as
    // Unreal's (the product of one across and one down).
    const float3 acrossOffsets = float3(-1.0, 0.0, 1.0) - pc.jitterX, downOffsets = float3(-1.0, 0.0, 1.0) - pc.jitterY;
    const float3 across = exp(-2.29 * acrossOffsets * acrossOffsets), down = exp(-2.29 * downOffsets * downOffsets);
    const float filterWeight = dot(across, float3(1.0)) * dot(down, float3(1.0));
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const float4 neighbour = cache[(int(local.y) + 1 + y) * CacheWidth + int(local.x) + 1 + x];
            filtered += neighbour.rgb * (across[x + 1] * down[y + 1]);
            m1 += neighbour.rgb;
            m2 += neighbour.rgb * neighbour.rgb;
            if (neighbour.a > nearestDepth)
            {
                nearestDepth = neighbour.a;
                nearestOffset = int2(x, y);
            }
        }
    }
    const int2 nearestPixel = clamp(pixel + nearestOffset, int2(0, 0), last);

    const float2 size = float2(pc.width, pc.height);
    const float2 uv = (float2(pixel) + 0.5) / size;
    const float2 previousUV = uv + velocity.Load(int3(nearestPixel, 0));
    const bool offscreen = any(previousUV < 0.0) || any(previousUV > 1.0);
    if (pc.reset != 0 || pc.historyIndex == 0xFFFFFFFF || offscreen)
    {
        float3 current = max(color.Load(int3(pixel, 0)).rgb, 0.0);
        if (any(isnan(current)) || any(isinf(current)))
            current = float3(0.0);
        output[tid.xy] = float4(min(current, 60000.0), 1.0);
        swingOutput[tid.xy] = float2(0.0, 0.0);
        return;
    }
    const float3 currentMapped = ycocg_to_rgb(filtered / filterWeight);

    Texture2D<float4> history = Texture2D<float4>.Handle(uint2(pc.historyIndex, 0));
    SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
    float3 previous = sample_history_catmull_rom(history, linearClamp, previousUV, size);
    if (any(isnan(previous)) || any(isinf(previous)))
        previous = currentMapped / max(1.0 - luma(currentMapped), 1e-4);

    const float2 motionPixels = abs(previousUV - uv) * size;
    const float motion = max(motionPixels.x, motionPixels.y);
    const float3 mean = m1 / 9.0;
    const float3 sigma = sqrt(max(m2 / 9.0 - mean * mean, 0.0));
    // Samples that swing back and forth around the result (a lamp strip thinner than a pixel is in one jitter's 3 x 3 pixels and not in
    // the next) are flicker: the box is widened by that swing, or it would cut the line off the history again and again. Samples that
    // all lie on one side (a moving shadow, a light switched on) are a change: their mean offset is as large as their mean distance,
    // nothing is left to widen the box, and the history follows at once. (Unreal's TSR and AMD's FSR 2 tell the two apart by a
    // history of the brightness as well.)
    Texture2D<float2> swingHistory = Texture2D<float2>.Handle(uint2(pc.swingHistoryIndex, 0));
    const float still = 1.0 - saturate(motion * 2.0);
    bool voxels = false;
    if (pc.visibilityIndex != 0xFFFFFFFF)
    {
        const uint visibilityID = Texture2D<uint2>.Handle(uint2(pc.visibilityIndex, 0)).Load(int3(nearestPixel, 0)).x;
        voxels = visibilityID != 0u && voxel_made(loadUbo(pc.matrixReference), visibilityID);
    }
    float2 swing = swingHistory.SampleLevel(linearClamp, previousUV, 0) * still;
    if (any(isnan(swing)))
        swing = float2(0.0);
    const float3 extent = 1.25 * sigma + (voxels ? VoxelSwingWidth : SwingWidth) * max(swing.y - abs(swing.x), 0.0);
    const float3 boxMin = mean - extent;
    const float3 boxMax = mean + extent;
    float3 previousMapped = previous / (1.0 + luma(previous));
    const float offset = luma(currentMapped) - luma(previousMapped); // (from the history as it was: the clip would hide the swing)
    swingOutput[tid.xy] = lerp(swing, float2(offset, abs(offset)), voxels ? VoxelSwingRate : 0.1);
    previousMapped = ycocg_to_rgb(clip_to_box(rgb_to_ycocg(previousMapped), boxMin, boxMax));

    // More of the new sample where the pixel moved a lot (the history is resampled, softer each time).
    const float blend = lerp(lerp(voxels ? VoxelBlend : saturate(pc.blend), 0.1, saturate(motion * 2.0)), 0.25, saturate(motion / 32.0));
    // The more a sample differs from the (clipped) history, the less it counts: the rest of the flicker, as Godot's TAA does it.
    const float alike = 1.0 - saturate(abs(luma(currentMapped) - luma(previousMapped)));
    const float3 resultMapped = lerp(previousMapped, currentMapped, blend * alike * alike);
    const float3 result = resultMapped / max(1.0 - luma(resultMapped), 1e-4);
    output[tid.xy] = float4(max(result, 0.0), 1.0);
}
