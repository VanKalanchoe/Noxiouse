#include "shaderIO.h"

// AVBOIT's two compute steps (OITShared.slang has the whole method; Renderer::addAVBOITPasses runs them).

// Every second bit of x, packed into the low half.
uint avboit_even_bits(uint x)
{
    x &= 0x55555555u;
    x = (x | (x >> 1u)) & 0x33333333u;
    x = (x | (x >> 2u)) & 0x0F0F0F0Fu;
    x = (x | (x >> 4u)) & 0x00FF00FFu;
    return (x | (x >> 8u)) & 0x0000FFFFu;
}

// 2. the depth warp: the finest virtual resolution whose occupied slices fit the physical ones (halved until they do), each occupied
// virtual slice one physical slice in order, an empty one pointing at where the next occupied one starts. A thread per slice, each
// from the occupancy bits alone (one thread for all 1024 kept the whole GPU waiting for it).
[shader("compute")]
[numthreads(64, 1, 1)]
void lutMain(uint3 id : SV_DispatchThreadID, uniform PushConstantAVBOIT pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    BufferRef<uint> occupancy = BufferRef<uint>(ubo.avboitOccupancyReference);
    RWBufferRef<uint> warp = RWBufferRef<uint>(ubo.avboitLutReference);

    static const uint WordCount = AVBOIT_VIRTUAL_SLICES / 32u;
    uint words[WordCount];
    uint count = 0;
    for (uint w = 0; w < WordCount; ++w)
    {
        words[w] = occupancy[w];
        count += countbits(words[w]);
    }

    const uint budget = max(ubo.avboitSlices, 1u);
    uint shift = 0;
    while (shift < 10u && count > budget)
    {
        // Half the resolution: a slice is occupied where one of its two was.
        ++shift;
        count = 0;
        for (uint w = 0; w < WordCount / 2u; ++w)
        {
            const uint low = words[w * 2u], high = words[w * 2u + 1u];
            words[w] = avboit_even_bits(low | (low >> 1u)) | (avboit_even_bits(high | (high >> 1u)) << 16u);
            count += countbits(words[w]);
        }
        for (uint w = WordCount / 2u; w < WordCount; ++w)
            words[w] = 0u;
    }

    const uint virtualCount = AVBOIT_VIRTUAL_SLICES >> shift;
    const uint v = id.x;
    if (v < virtualCount)
    {
        uint physical = 0;
        for (uint w = 0; w < v / 32u; ++w)
            physical += countbits(words[w]);
        const uint bit = 1u << (v & 31u);
        physical += countbits(words[v / 32u] & (bit - 1u));
        warp.Store(4u + v, (words[v / 32u] & bit) != 0u ? physical | 0x80000000u : physical);
    }
    if (v == 0u)
    {
        warp.Store(0u, shift);
        warp.Store(1u, virtualCount);
        warp.Store(2u, count);
    }
}

// 4. integration: per column, the extinction summed front to back; layer p of the volume is the transmittance in front of slice p
// (layer usedSlices: behind everything). A channel that overflowed in a slice has nothing left from there on.
[shader("compute")]
[numthreads(8, 8, 1)]
void integrateMain(uint3 id : SV_DispatchThreadID, uniform PushConstantAVBOIT pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const uint width = ubo.avboitGridWidth;
    const uint height = ubo.avboitGridHeight;
    if (id.x >= width || id.y >= height)
        return;
    BufferRef<uint> warp = BufferRef<uint>(ubo.avboitLutReference);
    BufferRef<uint> extinction = BufferRef<uint>(ubo.avboitExtinctionReference);
    BufferRef<uint> overflow = BufferRef<uint>(ubo.avboitOverflowReference);
    RWTexture2DArray<float4> volume = RWTexture2DArray<float4>.Handle(uint2(pushConstant.transmittanceStorageIndex, 0));

    const uint columnIndex = (id.y * width + id.x) * 3u;
    const uint3 firstOverflow = uint3(overflow[columnIndex], overflow[columnIndex + 1u], overflow[columnIndex + 2u]);
    const uint used = min(warp.Load(2u), ubo.avboitSlices);
    // 255 units of extinction = transmittance 1/255: optical depth ln(255).
    const float unit = log(255.0) / 255.0;
    float3 opticalDepth = float3(0.0);
    for (uint p = 0; p <= used; ++p)
    {
        const float3 transmittance = exp(-opticalDepth * unit);
        volume[uint3(id.xy, p)] = float4(transmittance, dot(transmittance, float3(1.0 / 3.0)));
        if (p == used)
            break;
        const uint packed = extinction[(p * height + id.y) * width + id.x];
        [unroll]
        for (uint c = 0; c < 3u; ++c)
            opticalDepth[c] = p >= firstOverflow[c] ? 1e4 : opticalDepth[c] + float((packed >> (10u * c)) & 0x3FFu);
    }
}
