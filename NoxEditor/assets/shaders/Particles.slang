// Particles (docs/plans/Hybrid_Renderer_Plan_2026-10.md §6 V1 / V2): one camera-facing quad per particle of a ParticleEmitterComponent
// (simulated on the CPU, Scene/ParticleSystem.cpp), 32 particles per mesh workgroup, blended over the lit HDR scene after the
// forward pass.
//
// Lit particles are shaded once per particle, here in the mesh stage: the environment (DDGI where it runs, else the irradiance
// cubemap) and every light as if the particle were a small diffuse puff facing it, the first directional light behind a shadow
// ray (ray query) when RT shadows are on (ParticlesRaster.slang, NOX_NO_RAYS: without). Unlit particles are their color (HDR: above 1 glows).
//
// No depth attachment: each fragment compares itself with the scene depth (it is behind geometry: discarded) and, soft, fades
// out over the last softDistance before it, so a puff of smoke meets the ground without a hard line.

#include "shaderIO.h"
#include "DDGICommon.slang"
#include "HeightFog.slang"
#include "ShadowMaps.slang"
#include "LightGrid.slang"
#include "OITShared.slang"

static const uint ParticlesPerGroup = 32;

struct ParticleVertex
{
    float4 pos : SV_Position;
    float3 worldPos : WORLD_POS;
    float2 uv : TEXCOORD0;
    nointerpolation float4 color : COLOR0;
    nointerpolation uint frame : FRAME;
    nointerpolation float frameBlend : FRAME_BLEND;
    float4 currentClip : CURRENT_CLIP;   // without the jitter, for the motion vectors (fragMainMotion)
    float4 previousClip : PREVIOUS_CLIP; // the same corner last frame
};

// The sun hidden from the particle? Blended and transmissive occluders let it through (forwardShadowed in
// Material_TransparentLit_Mesh.slang decides the same way; alpha-masked ones count as solid here).
bool particleShadowed(UniformBufferObject ubo, float3 origin, float3 direction)
{
#ifdef NOX_NO_RAYS
    return false;
#else
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.01 * ubo.unitsPerMeter;
    ray.TMax = 100000.0 * ubo.unitsPerMeter;

    RaytracingAccelerationStructure tlas = LoadTlas(ubo.tlasDeviceAddress);
    RayQuery<NOX_RAY_SKIP_BOXES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(tlas, NOX_RAY_SKIP_BOXES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, ray);
    NOX_RAY_BOXES(query, ray.TMax)

    BufferRef<GpuRayTracingInstance> rtInstances = BufferRef<GpuRayTracingInstance>(ubo.sceneRayTracingInstancesReference);
    while (query.Proceed())
    {
        NOX_RAY_BOX_CANDIDATE(ubo, query)
        GpuRayTracingInstance occluder = rtInstances[query.CandidateInstanceID()];
        if (occluder.alphaMode == 2 || ray_see_through(occluder.transmissionFactor, occluder.alphaMode))
            continue;
        query.CommitNonOpaqueTriangleHit();
    }
    return NOX_RAY_HIT(query);
#endif
}

// What a particle of this color reflects towards the camera.
float3 litParticle(UniformBufferObject ubo, float3 albedo, float3 position, float3 toCamera, bool traceShadow)
{
    // The environment: probes where DDGI runs, the irradiance cubemap otherwise (seen from the camera's side and from above:
    // a puff is lit all around, not like a wall).
    float3 ambient = float3(0.0);
    if (ubo.enableDDGI != 0 && ubo.ddgiIrradianceTextureIndex != 0xFFFFFFFF && ubo.ddgiDistanceTextureIndex != 0xFFFFFFFF)
    {
        Texture2D ddgiIrradiance = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.ddgiIrradianceTextureIndex, 0));
        Texture2D ddgiDistance = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + ubo.ddgiDistanceTextureIndex, 0));
        SamplerState ddgiSampler = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
        ambient = sample_ddgi_diffuse(ubo, position, toCamera, ddgiIrradiance, ddgiDistance, ddgiSampler);
    }
    else if (ubo.irradianceMapIndex != 0xFFFFFFFF)
    {
        TextureCube irradiance = TextureCube.Handle(uint2(ubo.imageHeapIndexOffset + ubo.irradianceMapIndex, 0));
        SamplerState irradianceSampler = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_IRRADIANCE, 0));
        ambient = 0.5 * (irradiance.SampleLevel(irradianceSampler, toCamera, 0).rgb +
                         irradiance.SampleLevel(irradianceSampler, float3(0.0, 1.0, 0.0), 0).rgb) * ubo.scaleIBLAmbient;
    }

    float3 direct = float3(0.0);
    BufferRef<LightData> lights = BufferRef<LightData>(ubo.lightDataReference);
    bool sunTested = false;
    // Every light, unshadowed but for the sun (once per particle: cheap). It used to be the first 8 -- and the light buffer puts point
    // and spot lights first, so with 8 lamps the sun no longer lit any particle.
    LightCursor cursor = light_cursor(ubo, position);
    uint i;
    while (light_next(ubo, cursor, i))
    {
        LightData light = lights[i];
        const uint lightType = (uint)light.position.w;
        // The light arriving at the particle from the light's middle (shaderIO.h: falloff, cone; a rect light's solid angle, the
        // puff turned towards it).
        const float3 towards = lightType == 0 ? normalize(light.direction.xyz) : normalize(light.position.xyz - position);
        LightPointSample sample;
        float3 irradiance = light_surface_irradiance(light, position, towards, float2(0.5, 0.5), sample);
        if (lightType == 0)
            irradiance *= cloud_shadow(ubo, position, i, sample.direction);
        const float3 l = sample.direction;
        if (lightType == 0 && i == ubo.shadowMaskLightIndex && ubo.sunShadowCascadesReference != 0)
        {
            // The sun's shadow maps (Settings > Sun Shadows: Shadow Maps), looked up at the particle's middle facing the sun.
            irradiance *= sun_shadow_map(ubo, BufferRef<GpuShadowCascades>(ubo.sunShadowCascadesReference)[0], position, l, 0.5);
        }
        else if (lightType == 0 && traceShadow && !sunTested)
        {
            sunTested = true;
            if (particleShadowed(ubo, position, l))
                continue;
        }
        // A diffuse puff facing the light; a little brighter seen against it (light shining through the particle's edge).
        const float through = 0.75 + 0.25 * saturate(dot(-l, toCamera));
        direct += irradiance * through;
    }

    return albedo * (ambient + direct / 3.14159265);
}

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(32, 1, 1)]
void meshMain(
    out indices uint3 triangles[64],
    out vertices ParticleVertex vertices[128],
    uint threadID : SV_GroupIndex,
    uint3 groupID : SV_GroupID,
    uniform PushConstantParticles pushConstant
)
{
    const uint totalCount = pushConstant.countersReference != 0
        ? BufferRef<GpuVfxCounters>(pushConstant.countersReference)[0].aliveInCount
        : pushConstant.particleCount;
    const uint groupFirst = groupID.x * ParticlesPerGroup;
    const uint inGroup = totalCount > groupFirst ? min(totalCount - groupFirst, ParticlesPerGroup) : 0;
    SetMeshOutputCounts(inGroup * 4, inGroup * 2);
    if (threadID >= inGroup)
        return;

    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    BufferRef<GpuParticle> particles = BufferRef<GpuParticle>(pushConstant.particlesReference);
    const GpuParticle particle = particles[pushConstant.firstParticle + groupFirst + threadID];

    // Facing the camera's position (round from every side, also at the edges of a wide view).
    const float3 camera = ubo.cameraWorldPos.xyz;
    float3 forward = particle.position - camera;
    const float distance = length(forward);
    forward = distance > 1e-5 ? forward / distance : float3(0.0, 0.0, -1.0);
    float3 right = cross(forward, float3(0.0, 1.0, 0.0));
    right = dot(right, right) > 1e-8 ? normalize(right) : float3(1.0, 0.0, 0.0);
    float3 up = cross(right, forward);
    const float c = cos(particle.rotation);
    const float s = sin(particle.rotation);
    float3 rotatedRight = right * c + up * s;
    float3 rotatedUp = up * c - right * s;
    if (particle.stretch > 0.0)
    {
        // Along its flight: the quad turns about that axis to face the camera as well as it can.
        const float2 oct = float2(float(particle.direction & 0xFFFFu), float(particle.direction >> 16)) / 65535.0 * 2.0 - 1.0;
        float3 axis = float3(oct, 1.0 - abs(oct.x) - abs(oct.y));
        const float fold = saturate(-axis.z);
        axis.x += axis.x >= 0.0 ? -fold : fold;
        axis.y += axis.y >= 0.0 ? -fold : fold;
        axis = normalize(axis);
        const float3 side = cross(forward, axis);
        if (dot(side, side) > 1e-6) // (flying straight at the camera it stays a plain quad)
        {
            rotatedRight = normalize(side);
            rotatedUp = axis * particle.stretch;
        }
    }
    const float halfSize = 0.5 * particle.size;

    float4 color = particle.color;
    if ((pushConstant.flags & PARTICLE_LIT) != 0)
    {
        const bool shadow = (pushConstant.flags & PARTICLE_SHADOW) != 0 && ubo.enableRTShadows != 0 && ubo.tlasDeviceAddress != 0;
        color.rgb = litParticle(ubo, color.rgb, particle.position, -forward, shadow);
    }

    const float2 corners[4] = { float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0) };
    for (uint corner = 0; corner < 4; ++corner)
    {
        const float3 cornerOffset = (rotatedRight * corners[corner].x + rotatedUp * corners[corner].y) * halfSize;
        const float3 worldPos = particle.position + cornerOffset;
        ParticleVertex vertex;
        vertex.pos = mul(ubo.proj, mul(ubo.view, float4(worldPos, 1.0)));
        vertex.currentClip = mul(ubo.nonJitteredProj, mul(ubo.view, float4(worldPos, 1.0)));
        vertex.previousClip = mul(ubo.prevProj, mul(ubo.prevView, float4(particle.previousPosition + cornerOffset, 1.0)));
        vertex.worldPos = worldPos;
        vertex.uv = float2(corners[corner].x * 0.5 + 0.5, 0.5 - corners[corner].y * 0.5);
        vertex.color = color;
        vertex.frame = particle.frame;
        vertex.frameBlend = particle.frameBlend;
        vertices[threadID * 4 + corner] = vertex;
    }
    triangles[threadID * 2 + 0] = uint3(threadID * 4 + 0, threadID * 4 + 1, threadID * 4 + 2);
    triangles[threadID * 2 + 1] = uint3(threadID * 4 + 0, threadID * 4 + 2, threadID * 4 + 3);
}

#ifdef NOX_NO_RAYS // (the light is per vertex, from meshMain: the fragments trace nothing, a traced particle's come from ParticlesRaster.slang)
float4 shadeParticle(ParticleVertex input, PushConstantParticles pushConstant);

[shader("fragment")]
float4 fragMain(ParticleVertex input, uniform PushConstantParticles pushConstant) : SV_Target0
{
    return shadeParticle(input, pushConstant);
}

// Order-independent transparency (Renderer::setOITEnabled): alpha-blended particles into the weighted blended targets.
struct ParticleOITOutput
{
    float4 accum : SV_Target0;
    float4 reveal : SV_Target1;
};

[shader("fragment")]
ParticleOITOutput fragMainOIT(ParticleVertex input, uniform PushConstantParticles pushConstant)
{
    const float4 shaded = shadeParticle(input, pushConstant);
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const OITOutput oit = oit_output(ubo, shaded.rgb, float3(1.0 - saturate(shaded.a)), input.worldPos, input.pos.xy);
    ParticleOITOutput output;
    output.accum = oit.accum;
    output.reveal = oit.reveal;
    return output;
}

bool particleDepthFade(UniformBufferObject ubo, ParticleVertex input, PushConstantParticles pushConstant, float2 pixel, out float fade);
float4 particleTexel(UniformBufferObject ubo, ParticleVertex input, PushConstantParticles pushConstant);

// AVBOIT's prepasses (Renderer::addAVBOITPasses), at the transmittance volume's resolution: the alpha-blended particles' depth slices,
// then their extinction (OITShared.slang). The scene depth is tested at the middle of the fragment's column.
[shader("fragment")]
void fragMainAVBOITOccupancy(ParticleVertex input, uniform PushConstantParticles pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    float fade;
    if (particleDepthFade(ubo, input, pushConstant, avboit_full_resolution_pixel(input.pos.xy), fade))
        avboit_mark_occupied(ubo, length(input.worldPos - ubo.cameraWorldPos.xyz));
}

[shader("fragment")]
void fragMainAVBOITSplat(ParticleVertex input, uniform PushConstantParticles pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    float fade;
    if (!particleDepthFade(ubo, input, pushConstant, avboit_full_resolution_pixel(input.pos.xy), fade))
        return;
    const float alpha = saturate(input.color.a * particleTexel(ubo, input, pushConstant).a * fade);
    avboit_splat(ubo, uint2(input.pos.xy), length(input.worldPos - ubo.cameraWorldPos.xyz), float3(1.0 - alpha));
}

// The particles' motion into the velocity target (GBufferVelocity's convention: the uv offset to where the pixel was last frame),
// where they cover the pixel at least half: DLSS / TAA then move their history with the particle instead of with what is behind
// (a fast spark otherwise smears). Additive ones count by their brightness. Drawn after the particles, without lighting.
[shader("fragment")]
float2 fragMainMotion(ParticleVertex input, uniform PushConstantParticles pushConstant) : SV_Target0
{
    const float4 shaded = shadeParticle(input, pushConstant);
    const float coverage = (pushConstant.flags & PARTICLE_ADDITIVE) != 0 ? saturate(max(shaded.r, max(shaded.g, shaded.b))) : shaded.a;
    if (coverage < 0.5 || input.currentClip.w <= 0.0 || input.previousClip.w <= 0.0)
        discard;
    const float2 currentNDC = input.currentClip.xy / input.currentClip.w;
    const float2 previousNDC = input.previousClip.xy / input.previousClip.w;
    return (previousNDC - currentNDC) * float2(0.5, -0.5);
}
#endif

// Behind the scene's geometry at `pixel` (full resolution): hidden (false). Soft: `fade` over the last softDistance in front of it.
bool particleDepthFade(UniformBufferObject ubo, ParticleVertex input, PushConstantParticles pushConstant, float2 pixel, out float fade)
{
    fade = 1.0;
    if (pushConstant.depthTextureIndex == 0xFFFFFFFF)
        return true;
    Texture2D<float> depthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
    uint width, height;
    depthTex.GetDimensions(width, height);
    const int2 texel = clamp(int2(pixel), int2(0), int2(int(width) - 1, int(height) - 1));
    const float sceneDepth = depthTex.Load(int3(texel, 0));
    if (sceneDepth <= 0.0) // reverse Z: 0 is the sky
        return true;
    const float2 uv = pixel / float2(width, height);
    const float4 world = mul(ubo.invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, sceneDepth, 1.0));
    const float sceneDistance = length(world.xyz / world.w - ubo.cameraWorldPos.xyz);
    const float particleDistance = length(input.worldPos - ubo.cameraWorldPos.xyz);
    if (particleDistance > sceneDistance)
        return false;
    if ((pushConstant.flags & PARTICLE_SOFT) != 0 && pushConstant.softDistance > 0.0)
        fade = saturate((sceneDistance - particleDistance) / pushConstant.softDistance);
    return true;
}

// The particle's texel: its flipbook frame, or a soft round dot without a texture.
float4 particleTexel(UniformBufferObject ubo, ParticleVertex input, PushConstantParticles pushConstant)
{
    float4 texel = float4(1.0);
    if (pushConstant.textureIndex != 0xFFFFFFFF)
    {
        // The flipbook sheet: frames left to right, top to bottom.
        const uint columns = max(pushConstant.flipbookColumns, 1u);
        const uint rows = max(pushConstant.flipbookRows, 1u);
        const uint frame = input.frame % (columns * rows);
        const float2 cell = float2(float(frame % columns), float(frame / columns));
        const float2 uv = (cell + input.uv) / float2(columns, rows);
        Texture2D sheet = Texture2D.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.textureIndex, 0));
        SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
        texel = sheet.Sample(linearClamp, uv);
        if (input.frameBlend > 0.0)
        {
            const uint next = (frame + 1u) % (columns * rows);
            const float2 nextCell = float2(float(next % columns), float(next / columns));
            const float4 following = sheet.Sample(linearClamp, (nextCell + input.uv) / float2(columns, rows));
            // (by opacity, so what one of them does not cover brings no dark fringe)
            const float alpha = lerp(texel.a, following.a, input.frameBlend);
            texel.rgb = alpha > 1e-5 ? lerp(texel.rgb * texel.a, following.rgb * following.a, input.frameBlend) / alpha : texel.rgb;
            texel.a = alpha;
        }
    }
    else
    {
        // A soft round dot.
        const float radius = length(input.uv * 2.0 - 1.0);
        const float dot = saturate(1.0 - radius);
        texel.a = dot * dot * (3.0 - 2.0 * dot);
    }
    return texel;
}

float4 shadeParticle(ParticleVertex input, PushConstantParticles pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);

    // Behind the scene's geometry: hidden. Soft: fading over the last softDistance in front of it.
    float fade;
    if (!particleDepthFade(ubo, input, pushConstant, input.pos.xy, fade))
        discard;
    const float4 texel = particleTexel(ubo, input, pushConstant);

    const float alpha = saturate(input.color.a * texel.a * fade);
    // The fog in front of it (aerial perspective, height fog): its light dimmed, and the fog's own light where it covers what is
    // behind (already fogged) -- none for additive particles, which cover nothing.
    const float4 fog = sceneFogTerms(ubo, input.worldPos);
    const float cover = (pushConstant.flags & PARTICLE_ADDITIVE) != 0 ? 0.0 : 1.0;
    const float3 rgb = (input.color.rgb * texel.rgb * fog.a + fog.rgb * cover) * alpha; // premultiplied
    // Additive: the light is added and nothing behind is covered (the blend keeps the destination's alpha).
    return float4(rgb, (pushConstant.flags & PARTICLE_ADDITIVE) != 0 ? 0.0 : alpha);
}
