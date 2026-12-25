#include "shaderIO.h"

// The picture's brightness for the exposure: buildMain takes the HDR image down to 256 x 256 log2 luminances (mip 0), meterMain
// writes the brightness to go by into the one texel of the last mip.
[shader("compute")]
[numthreads(8, 8, 1)]
void buildMain(uint3 tid : SV_DispatchThreadID, uniform PushConstantAutoExposure pc)
{
    if (any(tid.xy >= pc.dimension)) return;

    Texture2D<float4> source = Texture2D<float4>.Handle(uint2(pc.sourceIndex, 0));
    SamplerState sampler = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
    float2 uv = (float2(tid.xy) + 0.5) / float(pc.dimension);
    float3 color = max(source.SampleLevel(sampler, uv, 0.0).rgb, 0.0);
    float luminance = dot(color, float3(0.299, 0.587, 0.114));

    RWTexture2D<float> output = RWTexture2D<float>.Handle(uint2(pc.outputIndex, 0));
    output[tid.xy] = log2(max(luminance, 0.0001));
}

// The brightness the exposure goes by, as Unreal's histogram metering: the pixels sorted by brightness, the darkest and the
// brightest tenth left out, the average of the rest. Black corners do not push the picture up, lamps do not pull it down.
// One group counts the whole 256 x 256 image (groupshared, no buffer) and writes the pyramid's last mip.
static const uint MeterBins = 128;
static const float MeterMin = -14.0; // log2 luminance (buildMain's floor is -13.3)
static const float MeterMax = 18.0;
static const float MeterLowPart = 0.1;
static const float MeterHighPart = 0.9;
groupshared Atomic<uint> g_meter[MeterBins];

[shader("compute")]
[numthreads(32, 32, 1)]
void meterMain(uint3 tid : SV_DispatchThreadID, uint index : SV_GroupIndex, uniform PushConstantAutoExposure pc)
{
    if (index < MeterBins)
        g_meter[index].store(0);
    GroupMemoryBarrierWithGroupSync();

    // Each sample is shared between the two bins beside it (16 parts), so the result moves smoothly with the light.
    Texture2D<float> source = Texture2D<float>.Handle(uint2(pc.sourceIndex, 0));
    const float scale = float(MeterBins - 1) / (MeterMax - MeterMin);
    for (uint i = 0; i < 64; ++i)
    {
        const float value = source.Load(int3(tid.xy * 8 + uint2(i & 7, i >> 3), 0));
        const float position = clamp((value - MeterMin) * scale, 0.0, float(MeterBins) - 1.001);
        const uint bin = uint(position);
        const uint upper = uint((position - float(bin)) * 16.0 + 0.5);
        g_meter[bin].add(16 - upper);
        g_meter[bin + 1].add(upper);
    }
    GroupMemoryBarrierWithGroupSync();
    if (index != 0)
        return;

    const float total = 65536.0 * 16.0;
    float below = 0.0, sum = 0.0;
    for (uint bin = 0; bin < MeterBins; ++bin)
    {
        const float count = float(g_meter[bin].load());
        const float used = max(min(below + count, total * MeterHighPart) - max(below, total * MeterLowPart), 0.0);
        sum += used * (MeterMin + float(bin) / scale);
        below += count;
    }
    RWTexture2D<float> output = RWTexture2D<float>.Handle(uint2(pc.outputIndex, 0));
    output[uint2(0, 0)] = sum / (total * (MeterHighPart - MeterLowPart));
}

// The eye adapts over time, not at once: the adapted log2 average (one texel, kept across frames) moves towards this frame's
// (the pyramid's last mip) by `adaptation` (1 - exp(-dt * speed), from the frame time). Without it the exposure jumped with every
// noisy frame and every bright object entering the view.
[shader("compute")]
[numthreads(1, 1, 1)]
void adaptMain(uint3 tid : SV_DispatchThreadID, uniform PushConstantAutoExposure pc)
{
    Texture2D<float> source = Texture2D<float>.Handle(uint2(pc.sourceIndex, 0));
    const float current = source.Load(int3(0, 0, pc.sourceMip));
    RWTexture2D<float> adapted = RWTexture2D<float>.Handle(uint2(pc.outputIndex, 0));
    const float previous = adapted[uint2(0, 0)];
    const bool valid = pc.historyValid != 0 && isfinite(previous);
    adapted[uint2(0, 0)] = valid ? lerp(previous, current, saturate(pc.adaptation)) : current;
}
