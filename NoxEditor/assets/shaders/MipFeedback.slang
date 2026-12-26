#pragma once
#include "shaderIO.h"

// Texture streaming feedback (§5.12): which mip the visible pixels want of each texture. One pixel per 8x8 tile reports,
// a different one each frame (37 is coprime with 64, so 64 frames visit every pixel of the tile).
uint2 mipFeedbackPixelOffset(uint frame)
{
    const uint pick = (frame * 37u) & 63u;
    return uint2(pick & 7u, pick >> 3u);
}
bool isMipFeedbackPixel(int2 pixel, uint frame)
{
    return all((uint2(pixel) & 7u) == mipFeedbackPixelOffset(frame));
}

// The mip the UV derivatives ask of the texture, relative to the image it samples (the texture's resident mips): below 0
// asks for more than the image holds. As the anisotropic sampler (16x) picks it: the long axis of the footprint over the probes
// along it, not the long axis alone (that asked up to 4 mips too coarse on streets and walls seen at an angle, which then never
// got their sharp mips), and with this frame's LOD bias (UniformBufferObject::mipFeedbackLodBias).
float relativeMipLod(UniformBufferObject ubo, uint textureIndex, float2 ddxUV, float2 ddyUV)
{
    uint width, height;
    MaterialTextureSize(ubo, textureIndex, width, height);
    const float2 size = float2(width, height);
    const float2 dx = ddxUV * size;
    const float2 dy = ddyUV * size;
    const float lengthX = dot(dx, dx);
    const float lengthY = dot(dy, dy);
    const float major = max(max(lengthX, lengthY), 1e-12);
    const float minor = max(min(lengthX, lengthY), 1e-12);
    const float anisotropy = min(ceil(sqrt(major / minor)), 16.0);
    return 0.5 * log2(major) - log2(anisotropy) + ubo.mipFeedbackLodBias;
}

// Debug view "Texture Streaming Mips": red wants mips the image does not hold yet, green holds what it needs, blue holds
// more than it needs (kept while the pool has room). Shaded by the surface's brightness so the scene stays readable.
float3 mipStreamingDebugColor(float relativeLod, float3 baseColor)
{
    const float3 color = relativeLod < -0.5 ? float3(1.0, 0.15, 0.1) : (relativeLod < 1.5 ? float3(0.2, 0.9, 0.2) : float3(0.2, 0.4, 1.0));
    return color * (0.35 + 0.65 * dot(baseColor, float3(0.2126, 0.7152, 0.0722)));
}

// The mip a texture is asked for (relative to its resident image, bias included), min-ed into its slot (the CPU adds the image's
// first mip back). The path tracer reports this way, with its ray cone LOD (PathTracerHit.slang).
void reportMipFeedbackLod(UniformBufferObject ubo, uint textureIndex, float lod)
{
    if (textureIndex == 0xFFFFFFFF || textureIndex >= MipFeedbackSlots || ubo.mipFeedbackReference == 0)
        return;

    // Most reports repeat what another pixel already wrote: a plain read first skips the atomic (and its contention on
    // the few addresses a screen full of the same textures hits). A stale read only costs the atomic.
    RWBufferRef<uint> feedback = RWBufferRef<uint>(ubo.mipFeedbackReference);
    const uint value = uint(clamp(floor(lod) + float(MipFeedbackBias), 0.0, 31.0));
    if (feedback.Load(textureIndex) <= value)
        return;
    AtomicMin(feedback, textureIndex, value);
}

// Streaming virtual textures (§5.12.2): the tile a sample at this LOD reads (the finer of the two mips it blends; the streamer loads
// its ancestors with it), requested once per frame. A missing tile asks every frame; a resident one once per VirtualTileTouchInterval
// frames, which keeps it from being evicted. Nothing when the tail covers the LOD.
void reportVirtualTextureFeedback(UniformBufferObject ubo, uint textureIndex, float2 uv, float lod)
{
    if (ubo.virtualFeedbackReference == 0 || ubo.virtualTexturesReference == 0)
        return;
    GpuVirtualTexture vt = virtualTextureOf(ubo, textureIndex);
    if (lod >= float(vt.tiledMips))
        return;
    const uint mip = uint(max(lod, 0.0));
    const uint tile = virtualTileIndex(vt, uv, mip);

    // One report per tile and frame (the stamp is the frame + 1, 0 never).
    const uint stamp = ubo.mipFeedbackFrame + 1;
    RWBufferRef<uint> stamps = RWBufferRef<uint>(ubo.virtualTileStampsReference);
    if (stamps.Load(tile) == stamp)
        return;
    uint previous = AtomicExchange(stamps, tile, stamp);
    if (previous == stamp)
        return;
    const uint entry = BufferRef<uint>(ubo.virtualPageTableReference)[tile];
    const bool resident = entry != VirtualPageUnmapped && (entry >> VirtualPageMipShift) == mip;
    if (resident && previous != 0 && (previous - 1) / VirtualTileTouchInterval == (stamp - 1) / VirtualTileTouchInterval)
        return; // reported in use this interval already

    // VirtualTextureFeedback lives at MipFeedbackSlots * 4 bytes inside the shared mipFeedback buffer.
    const uint kVirtualFeedbackBase = MipFeedbackSlots * 4u;
    uint request = AtomicAddRaw(ubo.virtualFeedbackReference, kVirtualFeedbackBase, 1u);
    if (request < VirtualTextureRequestCapacity)
        StoreRWRaw<uint>(ubo.virtualFeedbackReference, kVirtualFeedbackBase + (1u + request) * 4u, tile | (resident ? VirtualRequestResident : 0u));
}

// What a sample at this LOD (mip 0's texels, bias included) asks of the texture: its mip (mip streaming) or its tile (a virtual texture).
// The path tracer reports this way, with its ray cone LOD (PathTracerHit.slang).
void reportMaterialTextureLod(UniformBufferObject ubo, uint textureIndex, float2 uv, float lod)
{
    if (textureIndex == 0xFFFFFFFF)
        return;
    if (isVirtualMaterialTexture(textureIndex))
        reportVirtualTextureFeedback(ubo, textureIndex, uv, lod);
    else if ((textureIndex & ~MaterialTextureNearest) < MipFeedbackSlots) // (the slot: a filter flag is not part of it)
        reportMipFeedbackLod(ubo, textureIndex & ~MaterialTextureNearest, lod);
}

// The mip (or virtual texture tile) the texture is asked for by these UV derivatives (raster passes).
void reportMipFeedback(UniformBufferObject ubo, uint textureIndex, float2 uv, float2 ddxUV, float2 ddyUV)
{
    if (textureIndex == 0xFFFFFFFF)
        return;
    if (isVirtualMaterialTexture(textureIndex))
        reportVirtualTextureFeedback(ubo, textureIndex, uv, virtualTextureLod(virtualTextureOf(ubo, textureIndex), ddxUV, ddyUV) + ubo.mipFeedbackLodBias);
    else if ((textureIndex & ~MaterialTextureNearest) < MipFeedbackSlots)
        reportMipFeedbackLod(ubo, textureIndex & ~MaterialTextureNearest, relativeMipLod(ubo, textureIndex, ddxUV, ddyUV));
}
