// Everything 2D that is sorted by layer and order (Renderer2D): sprites, circles, text, lines and particles (meshMain) and tilemaps
// (tileMain), one fragment shader for all of them so that any mix draws in one go. Colours leave it premultiplied: alpha blending
// and additive are the same blend state (additive writes alpha 0), only Multiply needs its own.
//
// Pictures are read texel by texel (Load), never through a sampler: a picture out of an atlas is clamped to its own texels at every
// mip, so nothing of its neighbours shows, and the smoothing mixes premultiplied texels, so transparent ones leave no dark fringe.

#include "shaderIO.h"
#include "MipFeedback.slang"
#include "Light2D.slang"

struct SpriteVertex
{
    float4 pos : SV_Position;
    float2 p : TEXCOORD0;     // across the picture: (0, 0) its top left, (1, 1) its bottom right; a line: along, across
    float2 world : TEXCOORD1; // for the 2D lights
    nointerpolation uint flags : TEXCOORD2;
    nointerpolation uint texture : TEXCOORD3;
    nointerpolation int entityID : TEXCOORD4;
    nointerpolation float4 region : TEXCOORD5;
    nointerpolation float4 color : TEXCOORD6;
    nointerpolation float4 accent : TEXCOORD7;
    nointerpolation float2 repeats : TEXCOORD8;
    nointerpolation uint2 params : TEXCOORD9;
};

static const float2 Corners[4] = { float2(0.0, 0.0), float2(1.0, 0.0), float2(1.0, 1.0), float2(0.0, 1.0) }; // from the bottom left

float4 unpackHalf4(uint rg, uint ba)
{
    return float4(f16tof32(rg & 0xFFFFu), f16tof32(rg >> 16), f16tof32(ba & 0xFFFFu), f16tof32(ba >> 16));
}

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(32, 1, 1)]
void meshMain(
    out indices uint3 triangles[64],
    out vertices SpriteVertex vertices[128],
    uint threadID : SV_GroupIndex,
    uint3 groupID : SV_GroupID,
    uniform PushConstantSprite2D pushConstant
)
{
    const uint groupFirst = groupID.x * SPRITE2D_GROUP;
    const uint inGroup = pushConstant.count > groupFirst ? min(pushConstant.count - groupFirst, SPRITE2D_GROUP) : 0;
    SetMeshOutputCounts(inGroup * 4, inGroup * 2);
    if (threadID >= inGroup)
        return;

    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuSprite2D sprite = BufferRef<GpuSprite2D>(pushConstant.spritesReference)[pushConstant.first + groupFirst + threadID];
    const float4x4 viewProjection = mul(ubo.nonJitteredProj, ubo.view);
    const bool line = (sprite.flags & SPRITE2D_KIND) == SPRITE2D_LINE;

    const uint base = threadID * 4;
    for (uint i = 0; i < 4; i++)
    {
        const float2 corner = Corners[i];
        float2 at = corner;
        float2 p = float2(corner.x, 1.0 - corner.y);
        if (line)
        {
            if (i == 2)
                at = sprite.repeats;
            if ((sprite.flags & SPRITE2D_LINE_FAN) != 0)
                p = float2(0.0, i == 0 ? sprite.region.z : sprite.region.w);
        }
        if ((sprite.flags & SPRITE2D_FLIP_H) != 0)
            p.x = 1.0 - p.x;
        if ((sprite.flags & SPRITE2D_FLIP_V) != 0)
            p.y = 1.0 - p.y;

        const float3 world = sprite.origin + sprite.axisX * at.x + sprite.axisY * at.y;
        SpriteVertex vertex;
        vertex.pos = mul(viewProjection, float4(world, 1.0));
        vertex.p = p;
        vertex.world = world.xy;
        vertex.flags = sprite.flags;
        vertex.texture = sprite.texture;
        vertex.entityID = sprite.entityID;
        vertex.region = sprite.region;
        vertex.color = unpackHalf4(sprite.colorRG, sprite.colorBA);
        vertex.accent = unpackHalf4(sprite.accentRG, sprite.accentBA);
        vertex.repeats = sprite.repeats;
        vertex.params = uint2(sprite.param0, sprite.param1);
        vertices[base + i] = vertex;
    }
    triangles[threadID * 2] = uint3(base, base + 1, base + 2);
    triangles[threadID * 2 + 1] = uint3(base, base + 2, base + 3);
}

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(32, 1, 1)]
void tileMain(
    out indices uint3 triangles[64],
    out vertices SpriteVertex vertices[128],
    uint threadID : SV_GroupIndex,
    uint3 groupID : SV_GroupID,
    uniform PushConstantSprite2D pushConstant
)
{
    const GpuTileGroup2D group = BufferRef<GpuTileGroup2D>(pushConstant.tileGroupsReference)[pushConstant.first + groupID.x];
    const uint inGroup = min(group.countAndDraw & 0xFFu, SPRITE2D_GROUP);
    SetMeshOutputCounts(inGroup * 4, inGroup * 2);
    if (threadID >= inGroup)
        return;

    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuTileDraw2D draw = BufferRef<GpuTileDraw2D>(pushConstant.tileDrawsReference)[group.countAndDraw >> 8];
    const GpuTile2D tile = BufferRef<GpuTile2D>(group.tilesReference)[group.first + threadID];
    const float4x4 viewProjection = mul(ubo.nonJitteredProj, ubo.view);

    const uint base = threadID * 4;
    triangles[threadID * 2] = uint3(base, base + 1, base + 2);
    triangles[threadID * 2 + 1] = uint3(base, base + 2, base + 3);

    // A tile without a definition or a picture (still loading): no area, nothing drawn.
    GpuTileDefinition2D definition;
    bool visible = tile.tile < draw.definitionCount;
    if (visible)
    {
        definition = BufferRef<GpuTileDefinition2D>(pushConstant.tileDefinitionsReference)[draw.firstDefinition + tile.tile];
        visible = (definition.flags & SPRITE2D_TEXTURED) != 0;
    }
    if (!visible)
    {
        for (uint i = 0; i < 4; i++)
            vertices[base + i] = (SpriteVertex)0;
        return;
    }

    const bool transpose = (tile.flags & TILE2D_TRANSPOSE) != 0;
    const float2 size = transpose ? definition.size.yx : definition.size;
    // Neighbours share their edge to the last bit, or the background would shine through between them: middle + half a size and the
    // next middle - half a size can differ by one float step, so both are rounded to the same fine grid.
    const float2 grid = max(size, float2(1e-6)) / 4096.0;
    const float2 low = round((tile.position + definition.offset - size * 0.5) / grid) * grid;
    const float2 high = round((tile.position + definition.offset + size * 0.5) / grid) * grid;
    const float4 color = unpackHalf4(draw.colorRG, draw.colorBA) * unpackHalf4(definition.colorRG, definition.colorBA);
    // The texture's own flip (how its file is stored) and the tile's.
    const bool flipH = ((tile.flags & TILE2D_FLIP_H) != 0);
    const bool flipV = ((tile.flags & TILE2D_FLIP_V) != 0);

    for (uint i = 0; i < 4; i++)
    {
        const float2 corner = Corners[i];
        float2 p = float2(corner.x, 1.0 - corner.y);
        if (flipH)
            p.x = 1.0 - p.x;
        if (flipV)
            p.y = 1.0 - p.y;
        if (transpose)
            p = p.yx;
        if ((definition.flags & SPRITE2D_FLIP_V) != 0)
            p.y = 1.0 - p.y;

        const float2 local = float2(corner.x > 0.5 ? high.x : low.x, corner.y > 0.5 ? high.y : low.y);
        const float3 world = draw.origin + draw.axisX * local.x + draw.axisY * local.y;
        SpriteVertex vertex;
        vertex.pos = mul(viewProjection, float4(world, 1.0));
        vertex.p = p;
        vertex.world = world.xy;
        vertex.flags = draw.flags | definition.flags;
        vertex.texture = definition.texture;
        vertex.entityID = draw.entityID;
        vertex.region = definition.region;
        vertex.color = color;
        vertex.accent = float4(0.0);
        vertex.repeats = float2(1.0);
        vertex.params = uint2(0);
        vertices[base + i] = vertex;
    }
}

struct FSOutput
{
    float4 color : SV_TARGET0;
    int entityID : SV_TARGET1;
};

// The texels of a mip a region owns. Where its edge falls inside a texel (coarse mips of an atlas) that texel is shared with the
// neighbour and left out; a region without a texel of its own reads the one in its middle.
void regionTexels(float2 low, float2 high, float2 size, out int2 first, out int2 last)
{
    first = int2(ceil(low - 0.01));
    last = int2(floor(high + 0.01)) - 1;
    const int2 middle = clamp(int2((low + high) * 0.5), int2(0), int2(size) - 1);
    if (last.x < first.x)
        first.x = last.x = middle.x;
    if (last.y < first.y)
        first.y = last.y = middle.y;
    first = clamp(first, int2(0), int2(size) - 1);
    last = clamp(last, int2(0), int2(size) - 1);
}

int2 inRegion(int2 texel, int2 first, int2 last, bool repeat)
{
    if (repeat)
    {
        const int2 span = last - first + 1;
        const int2 offset = (texel - first) % span;
        return first + select(offset < 0, offset + span, offset);
    }
    return clamp(texel, first, last);
}

float4 loadPremultiplied(Texture2D image, int2 texel, int mip)
{
    float4 value = image.Load(int3(texel, mip));
    value.rgb *= value.a;
    return value;
}

float4 smoothPicture(Texture2D image, float4 region, float2 p, int mip, bool repeat)
{
    uint width, height, levels;
    image.GetDimensions(uint(mip), width, height, levels);
    const float2 size = float2(width, height);
    const float2 low = region.xy * size, high = region.zw * size;
    int2 first, last;
    regionTexels(low, high, size, first, last);

    const float2 at = low + p * (high - low) - 0.5;
    const float2 corner = floor(at);
    const float2 f = at - corner;
    const int2 a = inRegion(int2(corner), first, last, repeat);
    const int2 b = inRegion(int2(corner) + 1, first, last, repeat);
    return lerp(lerp(loadPremultiplied(image, a, mip), loadPremultiplied(image, int2(b.x, a.y), mip), f.x),
                lerp(loadPremultiplied(image, int2(a.x, b.y), mip), loadPremultiplied(image, b, mip), f.x), f.y);
}

// The picture at p (sizes of the region from its top left; past 1 only when it repeats), premultiplied.
float4 samplePicture(UniformBufferObject ubo, uint texture, float4 region, float2 p, bool nearest, bool repeat, int2 pixel)
{
    const float2 extent = region.zw - region.xy;
    const float2 dx = ddx(p) * extent, dy = ddy(p) * extent;
    if (repeat)
        p = frac(p);
    const float2 uv = region.xy + p * extent;

    // Sprites ask for their mips like meshes do; without it a streamed texture would stay at the mips it loads with.
    if (isMipFeedbackPixel(pixel, ubo.mipFeedbackFrame))
        reportMipFeedback(ubo, texture, uv, dx, dy);

    if (isVirtualMaterialTexture(texture))
    {
        const SamplerState clamped = SamplerState.Handle(uint2(nearest ? SamplerIndex::SAMPLER_NEAREST_CLAMP : SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
        uint width, height;
        MaterialTextureSize(ubo, texture, width, height);
        const float2 half = 0.5 / float2(width, height);
        float4 value = SampleMaterialTextureGrad(ubo, texture, clamped, clamp(uv, region.xy + half, region.zw - half), dx, dy);
        value.rgb *= value.a;
        return value;
    }

    Texture2D image = MaterialTexture(ubo, texture);
    uint width, height, levels;
    image.GetDimensions(0, width, height, levels);
    const float2 size = float2(width, height);
    const float footprint = max(dot(dx * size, dx * size), dot(dy * size, dy * size));
    const float lod = clamp(0.5 * log2(max(footprint, 1e-12)), 0.0, float(levels - 1));

    if (nearest)
    {
        const int mip = int(lod + 0.5);
        image.GetDimensions(uint(mip), width, height, levels);
        const float2 mipSize = float2(width, height);
        const float2 low = region.xy * mipSize, high = region.zw * mipSize;
        int2 first, last;
        regionTexels(low, high, mipSize, first, last);
        // A hair to the right and down: a pixel whose middle falls exactly between two texels (an odd size on whole pixels) would
        // otherwise pick either by the rounding of the interpolation, pixel by pixel.
        return loadPremultiplied(image, inRegion(int2(floor(low + p * (high - low) + 1.0 / 512.0)), first, last, repeat), mip);
    }

    const int mip = int(lod);
    const float4 fine = smoothPicture(image, region, p, mip, repeat);
    const float between = lod - float(mip);
    return between <= 0.0 ? fine : lerp(fine, smoothPicture(image, region, p, min(mip + 1, int(levels) - 1), repeat), between);
}

// Nine-slice along one axis: where in the picture (0..1) the point at p of `drawn` picture sizes is; the borders keep their size,
// what is between them stretches. A drawing smaller than both borders shrinks them.
float slicedAxis(float p, float drawn, float low, float high)
{
    const float borders = low + high;
    const float shrink = borders > drawn ? drawn / max(borders, 1e-6) : 1.0;
    const float at = p * drawn;
    if (at < low * shrink)
        return at / shrink;
    if (at > drawn - high * shrink)
        return 1.0 - (drawn - at) / shrink;
    return low + (at - low * shrink) * (1.0 - borders) / max(drawn - borders * shrink, 1e-6);
}

// How much of a pixel a glyph covers. A distance field shown smaller than it was made has less than a pixel of distance range: one
// lookup then gives blurred, uneven stems, so the coverage is counted from 16 lookups across the pixel instead.
float glyphCoverage(Texture2D atlas, float2 uv, float2 dx, float2 dy, float grow, bool hard)
{
    uint width, height;
    atlas.GetDimensions(width, height);
    const float2 size = float2(width, height);
    const SamplerState smooth = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
    const float range = 2.0; // texels: Font.cpp's pixel range
    const float texelsPerPixel = max(sqrt(max(dot(dx * size, dx * size), dot(dy * size, dy * size))), 1e-6);
    if (hard)
    {
        const float3 msd = atlas.SampleLevel(smooth, uv, 0).rgb;
        return median3(msd.r, msd.g, msd.b) + grow >= 0.5 ? 1.0 : 0.0;
    }
    if (texelsPerPixel <= 1.0)
    {
        const float3 msd = atlas.SampleLevel(smooth, uv, 0).rgb;
        return saturate((median3(msd.r, msd.g, msd.b) + grow - 0.5) * range / texelsPerPixel + 0.5);
    }
    float covered = 0.0;
    for (uint i = 0; i < 16; i++)
    {
        const float2 at = (float2(i & 3u, i >> 2) + 0.5) / 4.0 - 0.5;
        const float3 msd = atlas.SampleLevel(smooth, uv + dx * at.x + dy * at.y, 0).rgb;
        covered += saturate((median3(msd.r, msd.g, msd.b) + grow - 0.5) * range * 4.0 / texelsPerPixel + 0.5);
    }
    return covered / 16.0;
}

[shader("fragment")]
[earlydepthstencil]
FSOutput fragMain(SpriteVertex input, uniform PushConstantSprite2D pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const uint kind = input.flags & SPRITE2D_KIND;
    const bool nearest = (input.flags & SPRITE2D_NEAREST) != 0;

    float4 color; // premultiplied from here on
    float flash = 0.0;
    if (kind == SPRITE2D_CIRCLE)
    {
        const float distance = 1.0 - length(input.p * 2.0 - 1.0);
        const float thickness = asfloat(input.params.x), fade = asfloat(input.params.y);
        float circle = smoothstep(0.0, fade, distance);
        circle *= smoothstep(thickness + fade, thickness, distance);
        const float alpha = input.color.a * circle;
        color = float4(input.color.rgb * alpha, alpha);
    }
    else if (kind == SPRITE2D_GLYPH)
    {
        Texture2D atlas = MaterialTexture(ubo, input.texture);
        const float2 uv = lerp(input.region.xy, input.region.zw, input.p);
        const float2 dx = ddx(uv), dy = ddy(uv);
        const float outlineThickness = saturate(asfloat(input.params.x));
        const float fill = glyphCoverage(atlas, uv, dx, dy, 0.0, nearest);
        color = float4(input.color.rgb, 1.0) * (input.color.a * fill);
        if (outlineThickness > 0.0)
        {
            // The same distances read further out (up to the edge of their range), under the fill.
            const float outline = glyphCoverage(atlas, uv, dx, dy, 0.5 * outlineThickness, nearest);
            color = lerp(float4(input.accent.rgb, 1.0) * (input.accent.a * outline), float4(input.color.rgb, 1.0) * input.color.a, fill);
        }
    }
    else if (kind == SPRITE2D_LINE)
    {
        const float4 along = lerp(input.color, input.accent, input.p.x);
        color = float4(along.rgb * along.a, along.a);
        if ((input.flags & SPRITE2D_TEXTURED) != 0)
            color *= samplePicture(ubo, input.texture, float4(0.0, 0.0, 1.0, 1.0),
                                   float2(lerp(input.region.x, input.region.y, input.p.x), min(input.p.y, 0.99999)), nearest, true, int2(input.pos.xy));
        else if (!nearest)
            color *= saturate((0.5 - abs(input.p.y - 0.5)) / max(fwidth(input.p.y), 1e-6) + 0.5);
    }
    else
    {
        color = float4(input.color.rgb * input.color.a, input.color.a);
        if ((input.flags & SPRITE2D_TEXTURED) != 0)
        {
            float2 p = input.p;
            const bool repeat = (input.flags & SPRITE2D_REPEAT) != 0;
            if (repeat)
                p *= input.repeats;
            else if ((input.flags & SPRITE2D_SLICED) != 0)
            {
                const float4 border = unpackHalf4(input.params.x, input.params.y);
                p = float2(slicedAxis(p.x, input.repeats.x, border.x, border.z), slicedAxis(p.y, input.repeats.y, border.y, border.w));
            }
            const float4 picture = samplePicture(ubo, input.texture, input.region, p, nearest, repeat, int2(input.pos.xy));
            color = float4(picture.rgb * input.color.rgb, picture.a) * float4(input.color.aaa, input.color.a);
        }
        flash = saturate(input.accent.a);
    }

    if (color.a <= 0.0)
        discard;

    if (pushConstant.lightingReference != 0 && (input.flags & SPRITE2D_UNLIT) == 0)
        color.rgb *= light2D(pushConstant.lightingReference, input.world, input.flags >> SPRITE2D_LAYER_SHIFT);
    // After the lights: a hit is seen in the dark, too.
    if (flash > 0.0)
        color.rgb = lerp(color.rgb, input.accent.rgb * color.a, flash);

    FSOutput output;
    if ((input.flags & SPRITE2D_MULTIPLY) != 0)
        output.color = float4(color.rgb + (1.0 - color.a), 1.0); // what is behind times this
    else
        output.color = float4(color.rgb, (input.flags & SPRITE2D_ADDITIVE) != 0 ? 0.0 : color.a);
    output.entityID = input.entityID;
    return output;
}
