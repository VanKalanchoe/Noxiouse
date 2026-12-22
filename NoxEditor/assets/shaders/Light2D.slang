#pragma once
#include "shaderIO.h"

// The 2D lights (Light2DComponent) at a point of the 2D plane: what a sprite's colour is multiplied with (Sprite2D.slang).

// How much of the light arrives: the row holds, per direction, how far the light sees; the point compares its own distance with the
// directions around it. Hard: the two nearest texels, mixed. Soft: wider the further the point is behind what blocks the light.
float shadow2D(BufferRef<float> shadows, GpuLight2D light, float texel, float distance, bool wraps)
{
    const uint row = light.shadowRow * SHADOW2D_TEXELS;
    const int texels = int(SHADOW2D_TEXELS);
    float width = 0.5; // texels to each side
    if (light.shadowSoftness > 0.0)
    {
        // The blockers in the widest cone that can matter.
        const float search = light.shadowSoftness * (wraps ? 0.03 : 0.01) * float(texels);
        float sum = 0.0, count = 0.0;
        for (int i = 0; i < 9; i++)
        {
            int at = int(floor(texel + (float(i) / 4.0 - 1.0) * search));
            at = wraps ? ((at % texels) + texels) % texels : clamp(at, 0, texels - 1);
            const float blocker = shadows[row + uint(at)];
            if (blocker + light.shadowBias < distance)
            {
                sum += blocker;
                count += 1.0;
            }
        }
        if (count == 0.0)
            return 1.0;
        const float blocker = sum / count;
        const float behind = wraps ? saturate((distance - blocker) / max(distance, 1e-4)) : saturate((distance - blocker) / max(light.radius, 1e-4));
        width = max(search * behind, 0.5);
    }

    const int taps = light.shadowSoftness > 0.0 ? 16 : 2;
    float lit = 0.0;
    for (int i = 0; i < taps; i++)
    {
        const float at = texel - 0.5 + (taps == 2 ? 0.0 : ((float(i) + 0.5) / float(taps) * 2.0 - 1.0) * width);
        const float low = floor(at);
        const float mix = at - low;
        int a = int(low), b = a + 1;
        a = wraps ? ((a % texels) + texels) % texels : clamp(a, 0, texels - 1);
        b = wraps ? ((b % texels) + texels) % texels : clamp(b, 0, texels - 1);
        const float litA = distance <= shadows[row + uint(a)] + light.shadowBias ? 1.0 : 0.0;
        const float litB = distance <= shadows[row + uint(b)] + light.shadowBias ? 1.0 : 0.0;
        lit += lerp(litA, litB, mix);
    }
    return lit / float(taps);
}

float3 lightContribution2D(GpuLighting2D lighting, GpuLight2D light, float2 world, uint layer)
{
    if ((light.layerMask & (1u << (layer & 31u))) == 0)
        return float3(0.0);

    float strength = 1.0;
    float texel, distance;
    bool wraps;
    if (light.kind == LIGHT2D_DIRECTIONAL)
    {
        distance = dot(world, light.direction);
        texel = (dot(world, float2(-light.direction.y, light.direction.x)) - light.position.x) * light.position.y * float(SHADOW2D_TEXELS);
        wraps = false;
    }
    else
    {
        const float2 offset = world - light.position;
        distance = length(offset);
        if (distance >= light.radius)
            return float3(0.0);
        const float fade = saturate((distance - light.innerRadius) / max(light.radius - light.innerRadius, 1e-4));
        strength = pow(1.0 - fade, max(light.falloff, 0.01));
        if (light.kind == LIGHT2D_SPOT)
            strength *= smoothstep(light.cosOuter, light.cosInner, distance > 1e-4 ? dot(offset / distance, light.direction) : 1.0);
        texel = (atan2(offset.y, offset.x) / 6.28318530718 + 0.5) * float(SHADOW2D_TEXELS);
        wraps = true;
    }
    if (strength <= 0.0)
        return float3(0.0);
    if (light.shadowRow != SHADOW2D_NONE)
        strength *= lerp(1.0, shadow2D(BufferRef<float>(lighting.shadowsReference), light, texel, distance, wraps), light.shadowStrength);
    return light.color * strength;
}

float3 light2D(uint64_t reference, float2 world, uint layer)
{
    const GpuLighting2D lighting = BufferRef<GpuLighting2D>(reference)[0];
    BufferRef<GpuLight2D> lights = BufferRef<GpuLight2D>(lighting.lightsReference);
    float3 sum = lighting.ambient;
    for (uint i = 0; i < lighting.globalCount; i++)
        sum += lightContribution2D(lighting, lights[i], world, layer);

    const float2 cell = floor((world - lighting.gridOrigin) * lighting.gridScale);
    if (all(cell >= 0.0) && cell.x < float(lighting.gridWidth) && cell.y < float(lighting.gridHeight))
    {
        const uint index = uint(cell.y) * lighting.gridWidth + uint(cell.x);
        BufferRef<uint> cells = BufferRef<uint>(lighting.cellsReference);
        const uint first = cells[index * 2], count = cells[index * 2 + 1];
        BufferRef<uint> indices = BufferRef<uint>(lighting.indicesReference);
        for (uint i = 0; i < count; i++)
            sum += lightContribution2D(lighting, lights[indices[first + i]], world, layer);
    }
    return max(sum, float3(0.0));
}
