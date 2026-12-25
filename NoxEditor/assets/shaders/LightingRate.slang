#include "shaderIO.h"
#include "ShadowMaps.slang"

// Variable Rate Lighting (Settings > Variable Rate Lighting): which pixels the deferred lighting works out, and for how many each stands.
// Where the pixels of a 2 x 2 block show the same smooth surface with the same shadows, one of two or of four is lit and the others take
// its light with their own colour and glow (DeferredLighting.slang, computeMain...); edges, bumps, glossy surfaces and the borders of
// shadows are lit pixel by pixel. Decided from this frame's surfaces alone: nothing of an earlier frame that could trail behind.
// (After id Software's variable rate compute shaders in DOOM: The Dark Ages: the pixels as a packed list, lit by an indirect dispatch.)

// The dispatch of the lighting and the list's length start at nothing.
[shader("compute")]
[numthreads(1, 1, 1)]
void clearMain(uniform PushConstantLightingRate pushConstant)
{
    RWBufferRef<uint> arguments = RWBufferRef<uint>(pushConstant.argumentsReference);
    arguments[0] = 0u;
    arguments[1] = 1u;
    arguments[2] = 1u;
    RWBufferRef<uint>(pushConstant.pixelsReference).Store(0u, 0u);
}

// How far two pixels may differ and still share their light.
static const float SameDepth = 0.02;      // of the depth, beside what the block's own slope explains
static const float SameRoughness = 0.04;  // roughness and metalness
static const float SameNormal = 0.05;     // radians for a rough surface; less the glossier it is (its highlight is narrower)
static const float GlossyRoughness = 0.2; // below: a mirror, pixel by pixel
static const float ColourContrast = 1.6;  // the colour itself is each pixel's own; a stronger step also changes what the light does
static const uint SameShadow = 2u;        // of 14 steps

static const uint GroupQuads = 32u; // 8 x 4 blocks = 16 x 8 pixels

groupshared uint gCount;
groupshared uint gFirst;
groupshared uint gPixels[GroupQuads * 4];

struct Quad // each value for (0,0), (1,0), (0,1), (1,1)
{
    float4 depth;
    float4 normalX, normalY, normalZ;
    float4 roughness, metallic, model, sides;
    float4 colour;
    uint4 shadowsLow, shadowsHigh;
    float4 sun;
};

bool same_shadows(uint a, uint b)
{
    uint different = a ^ b;
    [loop]
    while (different != 0u)
    {
        const uint shift = firstbitlow(different) & ~3u;
        const uint x = (a >> shift) & 0xFu, y = (b >> shift) & 0xFu;
        if (x == 0u || y == 0u || max(x, y) - min(x, y) > SameShadow)
            return false;
        different &= ~(0xFu << shift);
    }
    return true;
}

bool same_surface(Quad quad, uint a, uint b)
{
    if (quad.model[a] != quad.model[b] || quad.sides[a] != quad.sides[b])
        return false;
    if (abs(quad.depth[a] - quad.depth[b]) > SameDepth * max(quad.depth[a], quad.depth[b]))
        return false;
    const float roughness = min(quad.roughness[a], quad.roughness[b]);
    if (roughness < GlossyRoughness || abs(quad.roughness[a] - quad.roughness[b]) > SameRoughness || abs(quad.metallic[a] - quad.metallic[b]) > SameRoughness)
        return false;
    const float3 between = float3(quad.normalX[a] - quad.normalX[b], quad.normalY[a] - quad.normalY[b], quad.normalZ[a] - quad.normalZ[b]);
    const float angle = SameNormal * min(roughness * roughness * 2.0, 1.0); // (the normals have unit length)
    if (dot(between, between) > angle * angle)
        return false;
    const float darker = min(quad.colour[a], quad.colour[b]) + 0.04, brighter = max(quad.colour[a], quad.colour[b]) + 0.04;
    if (brighter > darker * ColourContrast || abs(quad.sun[a] - quad.sun[b]) > 0.1)
        return false;
    return same_shadows(quad.shadowsLow[a], quad.shadowsLow[b]) && same_shadows(quad.shadowsHigh[a], quad.shadowsHigh[b]);
}

// Gather's order is (0,1), (1,1), (1,0), (0,0).
float4 in_order(float4 gathered) { return gathered.wzxy; }
uint4 in_order(uint4 gathered) { return gathered.wzxy; }

[shader("compute")]
[numthreads(8, 4, 1)]
void sortMain(uint3 quadId : SV_DispatchThreadID, uint index : SV_GroupIndex, uniform PushConstantLightingRate pushConstant)
{
    if (index == 0u)
        gCount = 0u;
    GroupMemoryBarrierWithGroupSync();

    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const int2 corner = int2(quadId.xy) * 2;
    const int2 size = int2(pushConstant.width, pushConstant.height);
    RWTexture2D<float4> output = RWTexture2D<float4>.Handle(uint2(pushConstant.outputIndex, 0));
    uint pixels[4];
    uint count = 0u;
    if (all(corner < size))
    {
        SamplerState pointClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_NEAREST_CLAMP, 0));
        const float2 uv = float2(corner + 1) / float2(size);
        Quad quad;
        quad.depth = in_order(Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0)).GatherRed(pointClamp, uv));
        // (An odd size: the block's outer pixels do not exist.)
        const bool4 inside = bool4(true, corner.x + 1 < size.x, corner.y + 1 < size.y, all(corner + 1 < size));
        const bool4 surface = quad.depth > 0.0 && inside;
        if (any(surface))
        {
            bool shared = all(surface);
            bool top = false, bottom = false, left = false, right = false;
            if (shared)
            {
                Texture2D normalTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.normalTextureIndex, 0));
                Texture2D materialTex = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.materialTextureIndex, 0));
                quad.normalX = in_order(normalTex.GatherRed(pointClamp, uv));
                quad.normalY = in_order(normalTex.GatherGreen(pointClamp, uv));
                quad.normalZ = in_order(normalTex.GatherBlue(pointClamp, uv));
                quad.roughness = in_order(materialTex.GatherRed(pointClamp, uv));
                quad.metallic = in_order(materialTex.GatherGreen(pointClamp, uv));
                quad.model = in_order(materialTex.GatherBlue(pointClamp, uv));
                quad.sides = in_order(materialTex.GatherAlpha(pointClamp, uv));
                quad.colour = in_order(Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.albedoTextureIndex, 0)).GatherGreen(pointClamp, uv));
                quad.shadowsLow = quad.shadowsHigh = uint4(0u);
                quad.sun = float4(0.0);
                if (pushConstant.lampShadowsIndex != 0xFFFFFFFF)
                {
                    Texture2D<uint2> shadowTex = Texture2D<uint2>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.lampShadowsIndex, 0));
                    quad.shadowsLow = in_order(shadowTex.GatherRed(pointClamp, uv));
                    quad.shadowsHigh = in_order(shadowTex.GatherGreen(pointClamp, uv));
                }
                if (pushConstant.sunShadowIndex != 0xFFFFFFFF)
                    quad.sun = in_order(Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.sunShadowIndex, 0)).GatherGreen(pointClamp, uv));
                // Unlit surfaces are their colour, and clear coat, skin, toon ... belong to another pass.
                shared = !gbuffer_unlit(quad.model.x) && !gbuffer_extended_shading(quad.model.x) && !gbuffer_custom_lit(quad.model.x);
                if (shared)
                {
                    top = same_surface(quad, 0u, 1u);
                    bottom = same_surface(quad, 2u, 3u);
                    left = same_surface(quad, 0u, 2u);
                    right = same_surface(quad, 1u, 3u);
                }
            }
            // Which pixel of the ones that share is the lit one turns from frame to frame with the temporal anti-aliasing, whose average
            // then holds the light of all of them.
            const uint turn = pushConstant.turn;
            const uint base = uint(corner.x) | (uint(corner.y) << 13u);
            const uint stepX = 1u, stepY = 1u << 13u;
            if (top && bottom && left && right)
                pixels[count++] = (base + (turn & 1u) * stepX + (((turn >> 1u) ^ turn) & 1u) * stepY) | (LIGHTING_RATE_QUAD << 26u);
            else if (uint(top) + uint(bottom) >= uint(left) + uint(right))
            {
                for (uint row = 0u; row < 2u; ++row)
                {
                    const uint first = base + row * stepY;
                    if (row == 0u ? top : bottom)
                        pixels[count++] = (first + ((turn + row) & 1u) * stepX) | (LIGHTING_RATE_ROW << 26u);
                    else
                    {
                        if (surface[row * 2u])
                            pixels[count++] = first;
                        if (surface[row * 2u + 1u])
                            pixels[count++] = first + stepX;
                    }
                }
            }
            else
            {
                for (uint column = 0u; column < 2u; ++column)
                {
                    const uint first = base + column * stepX;
                    if (column == 0u ? left : right)
                        pixels[count++] = (first + ((turn + column) & 1u) * stepY) | (LIGHTING_RATE_COLUMN << 26u);
                    else
                    {
                        if (surface[column])
                            pixels[count++] = first;
                        if (surface[column + 2u])
                            pixels[count++] = first + stepY;
                    }
                }
            }
        }
        // The sky is drawn there later.
        for (uint i = 0u; i < 4u; ++i)
        {
            if (!surface[i] && inside[i])
                output[uint2(corner) + uint2(i & 1u, i >> 1u)] = float4(0.0, 0.0, 0.0, 1.0);
        }
    }

    uint place = 0u;
    if (count > 0u)
        InterlockedAdd(gCount, count, place);
    for (uint i = 0u; i < count; ++i)
        gPixels[place + i] = pixels[i];
    GroupMemoryBarrierWithGroupSync();

    // The group's pixels one after the other in the list: neighbours are lit together.
    RWBufferRef<uint> list = RWBufferRef<uint>(pushConstant.pixelsReference);
    if (index == 0u && gCount > 0u)
    {
        gFirst = AtomicAdd(list, 0u, gCount);
        AtomicMax(RWBufferRef<uint>(pushConstant.argumentsReference), 0u, (gFirst + gCount + LIGHTING_RATE_GROUP - 1u) / LIGHTING_RATE_GROUP);
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint i = index; i < gCount; i += GroupQuads)
        list[1u + gFirst + i] = gPixels[i];
}
