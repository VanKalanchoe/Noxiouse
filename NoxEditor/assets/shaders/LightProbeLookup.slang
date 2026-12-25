// The second half of the light probe volume's lookup in the deferred lighting: the probes around the pixel, already blended into one
// (LightProbeGather.slang), turned to the pixel's own normal and reflection.
#pragma once
#include "IrradianceVolumeCommon.slang"

// `uv`: where the pixel reads it (half_resolution_uv when it was made for one pixel of each 2 x 2 block).
bool light_probe_lookup(UniformBufferObject ubo, uint4 textures, uint weightTextureIndex, float2 uv, float3 n, float3 reflection,
                        out IrradianceVolumeLight light)
{
    light.diffuse = light.reflected = float3(0.0);
    light.skyVisibility = 1.0;
    light.weight = 0.0;
    SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
    const float weight = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + weightTextureIndex, 0)).SampleLevel(linearClamp, uv, 0.0);
    if (weight <= 0.0)
        return false;
    const float4 red = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + textures.x, 0)).SampleLevel(linearClamp, uv, 0.0);
    const float4 green = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + textures.y, 0)).SampleLevel(linearClamp, uv, 0.0);
    const float4 blue = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + textures.z, 0)).SampleLevel(linearClamp, uv, 0.0);
    const float4 sky = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + textures.w, 0)).SampleLevel(linearClamp, uv, 0.0);
    const float4 aroundNormal = irradiance_volume_cosine_basis(n);
    const float4 aroundReflection = irradiance_volume_cosine_basis(reflection);
    light.diffuse = max(float3(dot(red, aroundNormal), dot(green, aroundNormal), dot(blue, aroundNormal)), float3(0.0));
    light.reflected = max(float3(dot(red, aroundReflection), dot(green, aroundReflection), dot(blue, aroundReflection)), float3(0.0));
    light.skyVisibility = saturate(dot(sky, aroundReflection));
    light.weight = weight;
    return true;
}
