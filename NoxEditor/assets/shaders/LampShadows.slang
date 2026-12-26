#include "shaderIO.h"
#include "ShadowMaps.slang"
#include "LightGrid.slang"

// The lamps' shadows on the raster path: the shadow map and the contact shadow of every lamp that has a map, 4 bits a lamp and pixel
// (ShadowMaps.slang, lamp_shadow_bits), for the deferred lighting. A pass of its own because the lookups' code makes every pixel of the
// lighting slower that holds it, used or not. With Half-Resolution Effects checkMain looks one pixel of each 2 x 2 block up first; where
// the four around a pixel nearly agree (lit and dark places, the slow run of a soft shadow) fragMain takes their mean, and only at the
// edges does it look the shadow up itself.

struct LampShadowPayload
{
    uint dummy;
};
groupshared LampShadowPayload gPayload;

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
void meshMain(in payload LampShadowPayload _payload, out indices uint3 triangles[1], out vertices MSOutput vertices[3], uint threadID : SV_GroupIndex)
{
    SetMeshOutputCounts(3, 1);
    if (threadID < 3)
        vertices[threadID].pos = float4(positions[threadID], 0.0, 1.0);
    if (threadID == 0)
        triangles[0] = uint3(0, 1, 2);
}

static const uint AgreeWithin = 4u; // of 14: the four pixels' lightest and darkest at most so far apart

struct ShadowSurface
{
    float3 position;
    float3 normal;
    bool bothSides; // light from behind counts too: leaves, cloth, skin
    float noise;    // the kernels' turn at this pixel and frame
};

ShadowSurface shadow_surface(UniformBufferObject ubo, PushConstantLampShadows pushConstant, int2 pixel, float depth)
{
    ShadowSurface surface;
    surface.normal = normalize(Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.normalTextureIndex, 0)).Load(int3(pixel, 0)).xyz + float3(0.0, 1e-6, 0.0));
    const float2 uv = (float2(pixel) + 0.5) / pushConstant.viewportSize;
    const float4 h = mul(pushConstant.invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    surface.position = h.xyz / h.w;
    const float4 material = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.materialTextureIndex, 0)).Load(int3(pixel, 0));
    surface.bothSides = gbuffer_double_sided(material.a) || gbuffer_subsurface(material.b);
    const float2 noisePixel = float2(pixel) + float(pushConstant.frameIndex % 64u) * float2(5.588238, 3.45367);
    surface.noise = frac(52.9829189 * frac(0.06711056 * noisePixel.x + 0.00583715 * noisePixel.y));
    return surface;
}

// The shadows of the lamps whose place is in `places`, as bits of the texel.
uint2 look_up(UniformBufferObject ubo, PushConstantLampShadows pushConstant, Texture2D<float> depthTex, ShadowSurface surface, uint places)
{
    uint2 shadows = uint2(0u);
    BufferRef<LightData> lights = BufferRef<LightData>(ubo.lightDataReference);
    const LightCursor cursor = light_cursor(ubo, surface.position);
    const uint chunks = light_chunks(ubo);
    for (uint chunk = 0; chunk < chunks; ++chunk)
    {
        uint2 lightBits = light_bits(ubo, cursor, chunk);
        [loop]
        while ((lightBits.x | lightBits.y) != 0u)
        {
            const uint i = light_pop(lightBits, chunk);
            const uint place = lamp_shadow_place(ubo, i);
            if (place >= 16u || (places & (1u << place)) == 0u)
                continue;
            const LightData light = lights[i];
            const uint lightType = (uint)light.position.w;
            float3 l = normalize(light.direction.xyz);
            float maxDist = 100000.0 * ubo.unitsPerMeter;
            if (lightType != 0u)
            {
                const float3 toLight = light.position.xyz - surface.position;
                maxDist = length(toLight);
                l = toLight / max(maxDist, 1e-6);
                if (!is_area_light(lightType) && light_distance_attenuation(light, maxDist) * light_spot_attenuation(light, l) <= 0.0)
                    continue;
            }
            const float facing = dot(surface.normal, l);
            const bool bothSides = surface.bothSides || is_area_light(lightType);
            // (a little past the edge of light too: a pixel beside this one may just face the lamp)
            if (facing <= -0.25 && !bothSides)
                continue;
            const float3 side = facing < 0.0 && bothSides ? -surface.normal : surface.normal;
            float visibility = 1.0;
            if (lightType != 0u && !local_light_shadow_map(ubo, i, light, surface.position, side, l, surface.noise, visibility))
                continue;
            if (visibility > 0.0 && ubo.contactShadowLength > 0.0)
                visibility *= contact_shadow(ubo, depthTex, pushConstant.viewportSize, surface.position, side, l, maxDist, frac(surface.noise + 0.5));
            // Rounded up or down by the noise: 15 steps would show as bands in a wide soft shadow.
            const uint bits = (1u + min(uint(visibility * 14.0 + frac(surface.noise * 7.0)), 14u)) << (4u * (place & 7u));
            if (place < 8u)
                shadows.x |= bits;
            else
                shadows.y |= bits;
        }
    }
    return shadows;
}

[shader("fragment")]
uint2 checkMain(MSOutput input, uniform PushConstantLampShadows pushConstant) : SV_Target0
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const int2 pixel = min(int2(input.pos.xy) * 2, int2(pushConstant.viewportSize) - 1);
    Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
    const float depth = depthTex.Load(int3(pixel, 0));
    if (depth <= 0.0)
        return uint2(0u);
    return look_up(ubo, pushConstant, depthTex, shadow_surface(ubo, pushConstant, pixel, depth), 0xFFFFu);
}

[shader("fragment")]
uint2 fragMain(MSOutput input, uniform PushConstantLampShadows pushConstant) : SV_Target0
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const int2 pixel = int2(input.pos.xy);
    Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
    const float depth = depthTex.Load(int3(pixel, 0));
    if (depth <= 0.0)
        return uint2(0u);

    uint2 shadows = uint2(0u);
    uint places = 0xFFFFu; // the lamps to look up here
    if (pushConstant.checkTextureIndex != 0xFFFFFFFF && ubo.tracedDepthTextureIndex != 0xFFFFFFFF)
    {
        Texture2D<float> tracedDepth = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + ubo.tracedDepthTextureIndex, 0));
        SamplerState pointClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_NEAREST_CLAMP, 0));
        uint width, height, levels;
        tracedDepth.GetDimensions(0, width, height, levels);
        const float2 uv = (float2(pixel / 2) + 1.0) / float2(width, height);
        // The corners on this pixel's surface; one on another surface does not count. Two of the four are enough.
        const bool4 same = abs(tracedDepth.GatherRed(pointClamp, uv) - depth) <= 0.05 * depth;
        if (dot(float4(same), float4(1.0)) >= 2.0)
        {
            Texture2D<uint2> checks = Texture2D<uint2>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.checkTextureIndex, 0));
            const uint4 low = select(same, checks.GatherRed(pointClamp, uv), uint4(0u));
            const uint4 high = select(same, checks.GatherGreen(pointClamp, uv), uint4(0u));
            if (all(same) && all(low == low.xxxx) && all(high == high.xxxx))
                return uint2(low.x, high.x);
            places = 0u;
            const uint turn = uint(frac(52.9829189 * frac(0.06711056 * float(pixel.x) + 0.00583715 * float(pixel.y + int(pushConstant.frameIndex % 64u) * 5))) * 4.0);
            // (up to the last lamp any of the four has)
            const uint anyLow = low.x | low.y | low.z | low.w, anyHigh = high.x | high.y | high.z | high.w;
            const uint count = anyHigh != 0u ? 9u + firstbithigh(anyHigh) / 4u : anyLow != 0u ? 1u + firstbithigh(anyLow) / 4u : 0u;
            for (uint place = 0; place < count; ++place)
            {
                const uint shift = 4u * (place & 7u);
                const uint4 around = ((place < 8u ? low : high) >> shift) & 0xFu;
                const uint lightest = max(max(around.x, around.y), max(around.z, around.w));
                if (lightest == 0u)
                    continue;
                // (0: the corner is on another surface, faces away from the lamp or is out of its reach -- it says nothing about this pixel)
                const uint4 told = select(around != 0u, around, uint4(lightest));
                const uint darkest = min(min(told.x, told.y), min(told.z, told.w));
                if (lightest - darkest > AgreeWithin)
                {
                    places |= 1u << place;
                    continue;
                }
                const uint bits = ((told.x + told.y + told.z + told.w + turn) >> 2u) << shift;
                if (place < 8u)
                    shadows.x |= bits;
                else
                    shadows.y |= bits;
            }
        }
    }
    if (places != 0u)
        shadows |= look_up(ubo, pushConstant, depthTex, shadow_surface(ubo, pushConstant, pixel, depth), places);
    return shadows;
}
