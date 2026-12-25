#include "shaderIO.h"
#include "IrradianceVolumeCommon.slang"

// Diffuse GI: Raster Probe Volume, the first half of its lookup. The eight light probes around a surface are blended here into one
// probe (its light, R, G and B, and its view of the sky, each as spherical harmonics); the deferred lighting reads that and turns it to
// the pixel's own normal and reflection (light_probe_lookup in LightProbeLookup.slang). Probes stand metres apart, so between
// neighbouring pixels of one surface the blend hardly moves: with Half-Resolution Effects it is made for one pixel of each 2 x 2 block,
// and every pixel still has its own normal map's detail.

struct LightProbePayload
{
    uint dummy;
};
groupshared LightProbePayload gPayload;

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
void meshMain(in payload LightProbePayload _payload, out indices uint3 triangles[1], out vertices MSOutput vertices[3], uint threadID : SV_GroupIndex)
{
    SetMeshOutputCounts(3, 1);
    if (threadID < 3)
        vertices[threadID].pos = float4(positions[threadID], 0.0, 1.0);
    if (threadID == 0)
        triangles[0] = uint3(0, 1, 2);
}

struct LightProbeOutput
{
    float4 red : SV_Target0;
    float4 green : SV_Target1;
    float4 blue : SV_Target2;
    float4 sky : SV_Target3;
    float weight : SV_Target4; // 0: no probes here
};

[shader("fragment")]
LightProbeOutput fragMain(MSOutput input, uniform PushConstantLightProbeGather pushConstant)
{
    LightProbeOutput output;
    output.red = output.green = output.blue = output.sky = float4(0.0);
    output.weight = 0.0;
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const int2 pixel = min(int2(input.pos.xy) * int(pushConstant.pixelStep), int2(pushConstant.viewportSize) - 1);
    const float depth = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0)).Load(int3(pixel, 0));
    if (depth <= 0.0)
        return output;
    const float3 normal = normalize(Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.normalTextureIndex, 0)).Load(int3(pixel, 0)).xyz +
                                    float3(0.0, 1e-6, 0.0));
    const float2 uv = (float2(pixel) + 0.5) / pushConstant.viewportSize;
    const float4 h = mul(pushConstant.invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    IrradianceVolumeSample probes;
    if (!irradiance_volume_gather(ubo, h.xyz / h.w, normal, probes))
        return output;
    output.red = probes.shR * probes.scale;
    output.green = probes.shG * probes.scale;
    output.blue = probes.shB * probes.scale;
    output.sky = probes.shSky;
    output.weight = probes.weight;
    return output;
}
