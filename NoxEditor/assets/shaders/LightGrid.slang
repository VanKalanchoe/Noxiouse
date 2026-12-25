#ifndef NOX_LIGHT_GRID_SLANG
#define NOX_LIGHT_GRID_SLANG
// The lights that reach a point, from the light grid (Renderer/LightGrid.h; Unreal's light grid). Instead of
//     for (uint i = 0; i < ubo.lightCount; ++i) { ... }
// a loop over the lights reads
//     LightCursor cursor = light_cursor(ubo, worldPos);
//     uint i;
//     while (light_next(ubo, cursor, i)) { ... }
// and gets the same lights in the same order without those that give this point nothing. A point the grid does not cover (behind the
// camera, another view) and a frame without a grid get every light.

struct LightCursor
{
    uint64_t gridReference; // 0: every light
    uint bitsOffset; // the cluster's words in it, in bytes (a D3D12 reference is a descriptor: no sums on it)
    uint word;
    uint words;
    uint bits; // of `word`, those still to come
};

LightCursor light_cursor(UniformBufferObject ubo, float3 worldPos)
{
    LightCursor cursor;
    cursor.gridReference = 0;
    cursor.bitsOffset = 0;
    cursor.word = 0;
    cursor.words = 0;
    cursor.bits = 0;
    if (ubo.lightGridReference == 0)
        return cursor;
    const GpuLightGrid grid = LoadRaw<GpuLightGrid>(ubo.lightGridReference, 0u);
    const float4 clip = mul(grid.viewProj, float4(worldPos, 1.0));
    if (clip.w <= 0.0)
        return cursor;
    const float2 screen = clip.xy / clip.w;
    if (any(abs(screen) > 1.01)) // (the grid covers a little more than the view: the jitter)
        return cursor;
    const float2 size = float2(float(LIGHT_GRID_WIDTH), float(LIGHT_GRID_HEIGHT));
    const uint2 tile = uint2(clamp((screen * 0.5 + 0.5) * size, float2(0.0), size - 1.0));
    const uint slice = clip.w < grid.firstDepth ? 0u : min(uint(log2(clip.w / grid.firstDepth) * grid.sliceScale) + 1u, LIGHT_GRID_SLICES - 1u);
    const uint cluster = (slice * LIGHT_GRID_HEIGHT + tile.y) * LIGHT_GRID_WIDTH + tile.x;
    cursor.gridReference = ubo.lightGridReference;
    cursor.bitsOffset = LIGHT_GRID_HEADER_BYTES + cluster * grid.words * 4u;
    cursor.words = grid.words;
    cursor.bits = LoadRaw<uint>(cursor.gridReference, cursor.bitsOffset);
    return cursor;
}

// The next light: false when there is none left.
bool light_next(UniformBufferObject ubo, inout LightCursor cursor, out uint index)
{
    if (cursor.gridReference == 0)
    {
        index = cursor.word++;
        return index < ubo.lightCount;
    }
    index = 0;
    while (cursor.bits == 0)
    {
        if (++cursor.word >= cursor.words)
            return false;
        cursor.bits = LoadRaw<uint>(cursor.gridReference, cursor.bitsOffset + cursor.word * 4u);
    }
    index = cursor.word * 32u + firstbitlow(cursor.bits);
    cursor.bits &= cursor.bits - 1u;
    return true;
}

// The same lights 64 at a time, for a loop that does much per light: round `chunk` (0, 1 ... light_chunks(ubo) - 1) gives the bits of the
// lights chunk x 64 ... + 63, light_pop takes them one by one. No memory read and no loop within the loop while they are gone through:
// in the deferred lighting stepping through light_next's cost as much as the lamps' falloff (0.6 ms at 2560x1440 on an RTX 3070).
uint light_chunks(UniformBufferObject ubo)
{
    return (ubo.lightCount + 63u) / 64u;
}

uint2 light_bits(UniformBufferObject ubo, LightCursor cursor, uint chunk)
{
    const uint left = ubo.lightCount - chunk * 64u;
    uint2 bits = uint2(left >= 32u ? 0xFFFFFFFFu : (1u << left) - 1u, left >= 64u ? 0xFFFFFFFFu : left > 32u ? (1u << (left - 32u)) - 1u : 0u);
    if (cursor.gridReference != 0)
    {
        const uint offset = cursor.bitsOffset + chunk * 8u;
        bits.x &= LoadRaw<uint>(cursor.gridReference, offset);
        if (bits.y != 0u) // (a word of its own: the grid has only as many as the lights need)
            bits.y &= LoadRaw<uint>(cursor.gridReference, offset + 4u);
    }
    return bits;
}

// The next light of `bits` (not both 0), taken out of them.
uint light_pop(inout uint2 bits, uint chunk)
{
    uint index;
    if (bits.x != 0u)
    {
        index = firstbitlow(bits.x);
        bits.x &= bits.x - 1u;
    }
    else
    {
        index = 32u + firstbitlow(bits.y);
        bits.y &= bits.y - 1u;
    }
    return chunk * 64u + index;
}

#endif
