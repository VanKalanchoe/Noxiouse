#pragma once
#include "shaderIO.h"

// Water (the Water component; Scene::SubmitWater): one box of water, its top the surface. Light is absorbed and scattered along its way
// through it: the view from below and into it (applyHeightFog and sceneFogTerms, HeightFog.slang) and the sunlight that reaches what
// lies in it (DeferredLighting.slang). Everything has a closed form, no steps along the ray. The surface itself is whatever mesh the
// scene draws there. Lengths in world units, positions relative to the render origin as everything in the uniforms.

bool water_active(UniformBufferObject ubo) { return ubo.waterEnabled != 0; }

// How deep a point lies below the surface; 0: outside the water.
float water_depth(UniformBufferObject ubo, float3 position)
{
    if (!water_active(ubo) || any(position < ubo.waterMin) || any(position > ubo.waterMax))
        return 0.0;
    return ubo.waterMax.y - position.y;
}

// Where a ray is in the water: x where it enters, y where it leaves (x >= y: nowhere), up to `distance`.
float2 water_span(UniformBufferObject ubo, float3 origin, float3 direction, float distance)
{
    const float3 safe = select(abs(direction) < 1e-6, float3(1e-6), direction);
    const float3 a = (ubo.waterMin - origin) / safe, b = (ubo.waterMax - origin) / safe;
    const float3 low = min(a, b), high = max(a, b);
    return float2(max(max(low.x, max(low.y, low.z)), 0.0), min(min(high.x, min(high.y, high.z)), distance));
}

// The light the water sends towards the camera at its surface: the sun's and the sky's, tinted.
float3 water_light(UniformBufferObject ubo, float3 direction)
{
    float3 sky = float3(1.0);
    if (ubo.irradianceMapIndex != 0xFFFFFFFF)
    {
        TextureCube irradiance = TextureCube.Handle(uint2(ubo.imageHeapIndexOffset + ubo.irradianceMapIndex, 0));
        sky = irradiance.SampleLevel(SamplerState.Handle(uint2(SamplerIndex::SAMPLER_IRRADIANCE, 0)), float3(0.0, 1.0, 0.0), 0.0).rgb * ubo.scaleIBLAmbient;
    }
    // Water scatters mostly forwards: brighter towards the sun.
    const float towards = saturate(dot(direction, ubo.waterSunDirection));
    return ubo.waterColor * (sky + ubo.waterSunColor * (0.08 + 0.35 * pow(towards, 6.0)));
}

// The water along a view ray: the light it adds, and what it lets through of what is behind (per colour: red goes first).
struct WaterTerms
{
    float3 light;
    float3 transmittance;
};

WaterTerms water_terms(UniformBufferObject ubo, float3 origin, float3 direction, float distance)
{
    WaterTerms terms;
    terms.light = float3(0.0);
    terms.transmittance = float3(1.0);
    if (!water_active(ubo))
        return terms;
    const float2 span = water_span(ubo, origin, direction, distance);
    const float travel = span.y - span.x;
    if (travel <= 0.0)
        return terms;
    // Along the ray at s the light has come down depth + slope * s, then goes back s: the integral of
    // extinction * exp(-extinction * (depth + (slope + 1) * s)).
    const float3 extinction = ubo.waterExtinction;
    const float depth = max(ubo.waterMax.y - (origin.y + direction.y * span.x), 0.0);
    const float slope = -direction.y;
    const float3 rate = extinction * max(1.0 + slope, 0.0);
    const float3 exponent = rate * travel;
    const float3 integral = select(exponent > 1e-3, (1.0 - exp(-exponent)) / max(rate, 1e-12), float3(travel));
    terms.light = water_light(ubo, direction) * extinction * exp(-extinction * depth) * integral;
    terms.transmittance = exp(-extinction * travel);

    // Seen from below, the surface mirrors the water at a flat angle (total reflection beyond 48.6 degrees), as from inside a pool.
    if (span.x <= 0.0 && direction.y > 0.0 && origin.y + direction.y * distance > ubo.waterMax.y)
    {
        const float sine = sqrt(saturate(1.0 - direction.y * direction.y)) * 1.33;
        const float mirrored = smoothstep(0.80, 1.02, sine);
        // (The mirrored ray goes down from the surface without an end: the integral above from depth 0 is 1 / (1 + slope).)
        const float3 mirroredLight = water_light(ubo, float3(direction.x, -direction.y, direction.z)) / (1.0 + direction.y);
        terms.light += terms.transmittance * mirroredLight * mirrored;
        terms.transmittance *= 1.0 - mirrored;
    }
    return terms;
}

float3 apply_water(UniformBufferObject ubo, float3 color, float3 origin, float3 direction, float distance)
{
    const WaterTerms terms = water_terms(ubo, origin, direction, distance);
    return color * terms.transmittance + terms.light;
}

// Light bundled by the waves: thin moving lines (three layers of the same folded pattern).
float water_caustics(float2 p, float time)
{
    float2 q = frac(p) * 6.2831853 - 250.0;
    float2 i = q;
    float c = 1.0;
    for (int n = 0; n < 3; ++n)
    {
        const float t = time * (1.0 - 3.5 / float(n + 1));
        i = q + float2(cos(t - i.x) + sin(t + i.y), sin(t - i.y) + cos(t + i.x));
        c += 1.0 / length(float2(q.x / (sin(i.x + t) / 0.005), q.y / (cos(i.y + t) / 0.005)));
    }
    c = 1.17 - pow(c / 3.0, 1.4);
    return pow(abs(c), 8.0);
}

// What reaches a point in the water of a light far away (the sun, the moon) from direction l: dimmed by its slanted way down, bundled
// by the waves near the surface.
float3 water_sunlight(UniformBufferObject ubo, float3 position, float3 l)
{
    const float depth = water_depth(ubo, position);
    if (depth <= 0.0)
        return float3(1.0);
    // Bent at the surface: never flatter than 48.6 degrees.
    const float3 inside = -refract(-l, float3(0.0, 1.0, 0.0), 1.0 / 1.33);
    const float way = depth / max(inside.y, 0.6);
    float3 light = exp(-ubo.waterExtinction * way) * 0.95;
    if (ubo.waterCaustics > 0.0)
    {
        const float2 top = position.xz + inside.xz * way + ubo.waterPatternOffset;
        const float metres = depth / ubo.unitsPerMeter;
        const float strength = ubo.waterCaustics * saturate(metres * 4.0) * exp(-metres * 0.25);
        light *= max(1.0 + strength * (water_caustics(top / (2.5 * ubo.unitsPerMeter), ubo.timeSeconds * 0.5) * 1.6 - 0.45), 0.0);
    }
    return light;
}

// The sky's light at a point in the water (from above, over a wider cone than the sun's).
float3 water_skylight(UniformBufferObject ubo, float3 position)
{
    const float depth = water_depth(ubo, position);
    return depth > 0.0 ? exp(-ubo.waterExtinction * depth * 1.2) : float3(1.0);
}
