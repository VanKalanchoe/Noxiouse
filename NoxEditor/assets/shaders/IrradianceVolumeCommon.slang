// The irradiance volume's lookup (RS5a, Diffuse GI: Raster Probe Volume; GpuIrradianceVolume in shaderIO.h): the eight probes around a
// point, trilinear, each also weighted by whether it lies in front of the surface (DDGI's wrap term: less light through thin walls),
// their L1 spherical harmonics evaluated as irradiance around the normal -- divided by pi, as the other GI terms store it (diffuse
// colour x this = the diffuse light).
#pragma once

// The eight probes around a point, blended (trilinear x facing x visibility, the probes not captured yet left out): their radiance
// SH (R, G, B), their sky visibility SH, the fade towards the box's sides (weight) and the radiance scale (extents.w).
struct IrradianceVolumeSample
{
    float4 shR;
    float4 shG;
    float4 shB;
    float4 shSky;
    float weight;
    float scale;
};

// false outside the volume's box, or with no probe captured around (the caller keeps its other ambient).
bool irradiance_volume_gather(UniformBufferObject ubo, float3 worldPos, float3 n, out IrradianceVolumeSample result)
{
    result.shR = result.shG = result.shB = result.shSky = float4(0.0);
    result.weight = 0.0;
    result.scale = 1.0;
    if (ubo.irradianceVolumeReference == 0)
        return false;
    BufferRef<GpuIrradianceVolume> volume = BufferRef<GpuIrradianceVolume>(ubo.irradianceVolumeReference);
    const float4x4 worldToLocal = volume[0].worldToLocal;
    const float3 extents = volume[0].extents.xyz;
    const float3 localNormal = normalize(mul(worldToLocal, float4(n, 0.0)).xyz);
    const float3 local = mul(worldToLocal, float4(worldPos, 1.0)).xyz + localNormal * volume[0].normalBias;
    const float3 inside = extents - abs(local);
    if (any(inside <= 0.0))
        return false;
    const uint3 counts = uint3(volume[0].countX, volume[0].countY, volume[0].countZ);
    const float3 cell = 2.0 * extents / float3(max(counts, uint3(2)) - 1u);
    // Fades over the outermost cell towards the box's sides (into the other ambient).
    const float3 edge = saturate(inside / cell);
    float weight = edge.x * edge.y * edge.z;

    const float3 grid = clamp((local + extents) / cell, float3(0.0), float3(counts - 1u));
    const uint3 base = min(uint3(floor(grid)), counts - 2u);
    const float3 f = grid - float3(base);
    // The way from the lowest corner to the point; the other corners by additions instead of a matrix each.
    const float4x4 localToWorld = volume[0].localToWorld;
    const float3 fromBaseWorld = mul(localToWorld, float4(local - (float3(base) * cell - extents), 0.0)).xyz;
    const float3 stepX = mul(localToWorld, float4(cell.x, 0.0, 0.0, 0.0)).xyz;
    const float3 stepY = mul(localToWorld, float4(0.0, cell.y, 0.0, 0.0)).xyz;
    const float3 stepZ = mul(localToWorld, float4(0.0, 0.0, cell.z, 0.0)).xyz;
    const uint baseIndex = (base.z * counts.y + base.y) * counts.x + base.x;
    BufferRef<float4> sh = BufferRef<float4>(volume[0].probeSHReference);
    float4 shR = float4(0.0), shG = float4(0.0), shB = float4(0.0), shSky = float4(0.0);
    float total = 0.0;
    float coverage = 0.0;
    [unroll]
    for (uint corner = 0; corner < 8; ++corner)
    {
        const uint3 offset = uint3(corner & 1u, (corner >> 1) & 1u, (corner >> 2) & 1u);
        const float3 trilinear = lerp(1.0 - f, f, float3(offset));
        const uint index = (baseIndex + (offset.z * counts.y + offset.y) * counts.x + offset.x) * IrradianceProbeSHStride;
        const float seen = trilinear.x * trilinear.y * trilinear.z * saturate(sh[index + 3].x); // (0: not captured yet, left out)
        coverage += seen;
        // In front of the surface counts more (wrap shading, as DDGI's probe weight).
        const float3 probeToPoint = fromBaseWorld - float(offset.x) * stepX - float(offset.y) * stepY - float(offset.z) * stepZ;
        const float distance = length(probeToPoint);
        const float facing = 0.5 * (1.0 - dot(probeToPoint, n) / max(distance, 1e-4));
        // Visibility (DDGI's Chebyshev test): how far this probe sees towards the point (its distance SH, mean and square); a point
        // beyond that is likely behind a wall from it.
        float visibility = 1.0;
        if (distance > 1e-4)
        {
            const float3 d = probeToPoint / distance;
            const float4 basisD = float4(0.282095, 0.488603 * d.y, 0.488603 * d.z, 0.488603 * d.x);
            const float mean = max(dot(sh[index + 4], basisD), 0.0);
            const float excess = distance - mean;
            const float variance = max(abs(max(dot(sh[index + 5], basisD), 0.0) - mean * mean), 1e-4 * mean * mean + 1e-6);
            const float chebyshev = variance / (variance + excess * excess);
            visibility = excess > 0.0 ? max(chebyshev * chebyshev * chebyshev, 0.02) : 1.0;
        }
        const float w = seen * (facing * facing + 0.05) * visibility;
        shR += sh[index + 0] * w;
        shG += sh[index + 1] * w;
        shB += sh[index + 2] * w;
        shSky += sh[index + 6] * w;
        total += w;
    }
    // Where the probes around are not captured yet, the other ambient shows (no black while it fills).
    weight *= saturate(coverage);
    if (total <= 0.0)
        return false;
    result.shR = shR / total;
    result.shG = shG / total;
    result.shB = shB / total;
    result.shSky = shSky / total;
    result.weight = weight;
    result.scale = volume[0].extents.w;
    return true;
}

// E(d) / pi for L1: Y00 L00 + (2/3) Y1m L1m(d) (Ramamoorthi & Hanrahan's cosine lobe), a world direction's basis.
float4 irradiance_volume_cosine_basis(float3 d)
{
    return float4(0.282095, (2.0 / 3.0) * 0.488603 * d.y, (2.0 / 3.0) * 0.488603 * d.z, (2.0 / 3.0) * 0.488603 * d.x);
}

// The light around direction d (E(d) / pi): around the normal, the diffuse light; around a reflection, what the room sends back
// from about there -- the blurry reflection of the surroundings the probes saw.
float3 irradiance_volume_radiance(IrradianceVolumeSample volumeSample, float3 d)
{
    const float4 basis = irradiance_volume_cosine_basis(d);
    return max(float3(dot(volumeSample.shR, basis), dot(volumeSample.shG, basis), dot(volumeSample.shB, basis)), float3(0.0)) *
           volumeSample.scale;
}

// How much of the sky the probes see around direction d, 0..1 (the cosine-weighted share of the half of the directions around d
// that reached the sky when they were captured): the sky's reflection held back by it -- Unreal's skylight occlusion, from the
// probes' own captures. Indoors, through a window only.
float irradiance_volume_sky_visibility(IrradianceVolumeSample volumeSample, float3 d)
{
    return saturate(dot(volumeSample.shSky, irradiance_volume_cosine_basis(d)));
}

// What a lit pixel takes from the volume: the light around its normal (the diffuse light) and around its reflection, and how much of
// the sky is seen around the reflection -- irradiance_volume_gather's result evaluated in those two directions, to the same values.
struct IrradianceVolumeLight
{
    float3 diffuse;       // irradiance_volume_radiance(n)
    float3 reflected;     // irradiance_volume_radiance(reflection)
    float skyVisibility;  // irradiance_volume_sky_visibility(reflection)
    float weight;
};

// Every probe's SH is taken to the two directions before the probes are summed (the sums are linear): 7 numbers kept over the loop
// instead of 16, and the way to each corner by additions instead of a matrix each. In the deferred lighting the full gather cost 1.2 ms
// at 2560x1440 on an RTX 3070.
bool irradiance_volume_light(UniformBufferObject ubo, float3 worldPos, float3 n, float3 reflection, out IrradianceVolumeLight light)
{
    light.diffuse = light.reflected = float3(0.0);
    light.skyVisibility = 1.0;
    light.weight = 0.0;
    if (ubo.irradianceVolumeReference == 0)
        return false;
    BufferRef<GpuIrradianceVolume> volume = BufferRef<GpuIrradianceVolume>(ubo.irradianceVolumeReference);
    const float4x4 worldToLocal = volume[0].worldToLocal;
    const float3 extents = volume[0].extents.xyz;
    const float3 localNormal = normalize(mul(worldToLocal, float4(n, 0.0)).xyz);
    const float3 local = mul(worldToLocal, float4(worldPos, 1.0)).xyz + localNormal * volume[0].normalBias;
    const float3 inside = extents - abs(local);
    if (any(inside <= 0.0))
        return false;
    const uint3 counts = uint3(volume[0].countX, volume[0].countY, volume[0].countZ);
    const float3 cell = 2.0 * extents / float3(max(counts, uint3(2)) - 1u);
    const float3 edge = saturate(inside / cell);
    const float3 grid = clamp((local + extents) / cell, float3(0.0), float3(counts - 1u));
    const uint3 base = min(uint3(floor(grid)), counts - 2u);
    const float3 f = grid - float3(base);

    const float4x4 localToWorld = volume[0].localToWorld;
    const float3 fromBase = local - (float3(base) * cell - extents); // the lowest corner to the point
    const float3 fromBaseWorld = mul(localToWorld, float4(fromBase, 0.0)).xyz;
    const float3 stepX = mul(localToWorld, float4(cell.x, 0.0, 0.0, 0.0)).xyz;
    const float3 stepY = mul(localToWorld, float4(0.0, cell.y, 0.0, 0.0)).xyz;
    const float3 stepZ = mul(localToWorld, float4(0.0, 0.0, cell.z, 0.0)).xyz;
    const float4 aroundNormal = irradiance_volume_cosine_basis(n);
    const float4 aroundReflection = irradiance_volume_cosine_basis(reflection);
    const uint baseIndex = (base.z * counts.y + base.y) * counts.x + base.x;
    BufferRef<float4> sh = BufferRef<float4>(volume[0].probeSHReference);
    float3 diffuse = float3(0.0), reflected = float3(0.0);
    float sky = 0.0, total = 0.0, coverage = 0.0;
    [unroll]
    for (uint corner = 0; corner < 8; ++corner)
    {
        const uint3 offset = uint3(corner & 1u, (corner >> 1) & 1u, (corner >> 2) & 1u);
        const float3 trilinear = lerp(1.0 - f, f, float3(offset));
        const uint index = (baseIndex + (offset.z * counts.y + offset.y) * counts.x + offset.x) * IrradianceProbeSHStride;
        const float seen = trilinear.x * trilinear.y * trilinear.z * saturate(sh[index + 3].x); // (0: not captured yet)
        coverage += seen;
        const float3 probeToPoint = fromBaseWorld - float(offset.x) * stepX - float(offset.y) * stepY - float(offset.z) * stepZ;
        const float distance = length(probeToPoint);
        const float facing = 0.5 * (1.0 - dot(probeToPoint, n) / max(distance, 1e-4));
        float visibility = 1.0;
        if (distance > 1e-4)
        {
            const float3 d = probeToPoint / distance;
            const float4 basisD = float4(0.282095, 0.488603 * d.y, 0.488603 * d.z, 0.488603 * d.x);
            const float mean = max(dot(sh[index + 4], basisD), 0.0);
            const float excess = distance - mean;
            const float variance = max(abs(max(dot(sh[index + 5], basisD), 0.0) - mean * mean), 1e-4 * mean * mean + 1e-6);
            const float chebyshev = variance / (variance + excess * excess);
            visibility = excess > 0.0 ? max(chebyshev * chebyshev * chebyshev, 0.02) : 1.0;
        }
        const float w = seen * (facing * facing + 0.05) * visibility;
        const float4 shR = sh[index + 0], shG = sh[index + 1], shB = sh[index + 2];
        diffuse += float3(dot(shR, aroundNormal), dot(shG, aroundNormal), dot(shB, aroundNormal)) * w;
        reflected += float3(dot(shR, aroundReflection), dot(shG, aroundReflection), dot(shB, aroundReflection)) * w;
        sky += dot(sh[index + 6], aroundReflection) * w;
        total += w;
    }
    if (total <= 0.0)
        return false;
    const float scale = volume[0].extents.w / total;
    light.diffuse = max(diffuse, float3(0.0)) * scale;
    light.reflected = max(reflected, float3(0.0)) * scale;
    light.skyVisibility = saturate(sky / total);
    light.weight = edge.x * edge.y * edge.z * saturate(coverage);
    return true;
}

// The reflection along r, from the volume: the sky as far as it is seen around r (skyVisibility), the room's light from about r
// elsewhere (occludedRadiance), faded out towards the box's sides (skyVisibility -> 1). false outside the volume.
bool irradiance_volume_reflection(UniformBufferObject ubo, float3 worldPos, float3 n, float3 r, out float skyVisibility, out float3 occludedRadiance)
{
    skyVisibility = 1.0;
    occludedRadiance = float3(0.0);
    IrradianceVolumeSample volumeSample;
    if (!irradiance_volume_gather(ubo, worldPos, n, volumeSample))
        return false;
    skyVisibility = lerp(1.0, irradiance_volume_sky_visibility(volumeSample, r), volumeSample.weight);
    occludedRadiance = irradiance_volume_radiance(volumeSample, r);
    return true;
}

// false outside the volume's box (the caller keeps its other ambient); `irradiance` = E(n) / pi.
bool irradiance_volume_lookup(UniformBufferObject ubo, float3 worldPos, float3 n, out float3 irradiance, out float weight)
{
    IrradianceVolumeSample volumeSample;
    irradiance = float3(0.0);
    weight = 0.0;
    if (!irradiance_volume_gather(ubo, worldPos, n, volumeSample))
        return false;
    irradiance = irradiance_volume_radiance(volumeSample, n);
    weight = volumeSample.weight;
    return true;
}
