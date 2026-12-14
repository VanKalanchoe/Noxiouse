#include "shaderIO.h"

// Post-tonemap editor proxy mesh shader (UE5-style constant studio look for Camera proxies, etc.):
// Drawn AFTER PostProcess directly onto the LDR Scene target with DepthHi Reverse-Z depth testing
// and EntityHi picking. Completely immune to scene sun/sky, auto-exposure, height fog, and bloom,
// and excluded from TLAS / shadow rays / Camera PiP previews.

struct VSOutput
{
    float4 pos : SV_Position;
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    nointerpolation uint drawID : TEXCOORD2;
    nointerpolation int entityID : TEXCOORD3;
};

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(MESH_SHADER_DISPATCH_X, 1, 1)]
void meshMain
(
    in payload MeshletPayload sharedPayload,
    out indices uint3 triangles[MAX_PRIMITIVES],
    out vertices VSOutput vertices[MAX_VERTICES],
    uint3 groupId : SV_GroupID,
    uint3 gtid : SV_GroupThreadID,
    uniform PushConstantMeshlets pushConstant
)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    SceneInstances instances = SceneInstances(ubo);
    InstanceData instance = instances[sharedPayload.drawID];

    float4x4 modelMatrix = instance.modelMatrix;
    float3x3 normalMatrix = (float3x3)instance.normalMatrix;
    float4x4 viewProj = mul(ubo.nonJitteredProj, ubo.view);

    BufferRef<MeshletDraw> meshletDrawStream = BufferRef<MeshletDraw>(ubo.geometryMeshletDrawsReference);
    BufferRef<uint32_t> meshletVertexStream = BufferRef<uint32_t>(ubo.geometryMeshletVerticesReference);
    BufferRef<uint> meshletTriangleStream = BufferRef<uint>(ubo.geometryMeshletTrianglesReference);

    uint localMeshletOffset = payload_meshlet_index(sharedPayload, groupId.x);
    uint globalMeshletIdx = sharedPayload.groupMeshletOffset + localMeshletOffset;
    MeshletDraw meshlet = meshletDrawStream[globalMeshletIdx];

    SetMeshOutputCounts(meshlet.vertexCount, meshlet.triangleCount);

    for (uint i = gtid.x; i < meshlet.vertexCount; i += MESH_SHADER_DISPATCH_X)
    {
        uint localVertexIndex = meshletVertexStream[meshlet.vertexOffset + i];
        Vertex vert = loadMeshVertex(ubo, meshlet.globalVertexOffset + localVertexIndex, false);

        float4 worldPos = mul(modelMatrix, float4(vert.pos, 1.0));
        vertices[i].pos = mul(viewProj, worldPos);
        vertices[i].worldPos = worldPos.xyz;
        vertices[i].worldNormal = normalize(mul(normalMatrix, vert.normal));
        vertices[i].drawID = sharedPayload.drawID;
        vertices[i].entityID = instance.entityID;
    }

    GroupMemoryBarrierWithGroupSync();

    for (uint i = gtid.x; i < meshlet.triangleCount; i += MESH_SHADER_DISPATCH_X)
    {
        uint triBase = meshlet.triangleOffset + (i * 3);
        triangles[i] = uint3(
            LoadByte(meshletTriangleStream, triBase),
            LoadByte(meshletTriangleStream, triBase + 1),
            LoadByte(meshletTriangleStream, triBase + 2)
        );
    }
}

struct FSOutput
{
    float4 color : SV_TARGET0;
    int entityID : SV_TARGET1;
};

[shader("fragment")]
FSOutput fragMain(VSOutput vertIn, uniform PushConstantMeshlets pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    SceneInstances instances = SceneInstances(ubo);
    InstanceData instance = instances[vertIn.drawID];

    float3 N = normalize(vertIn.worldNormal);
    float3 V = normalize(ubo.cameraWorldPos.xyz - vertIn.worldPos);

    // Constant camera-relative UE5-style studio 3-point lighting (high contrast, deep charcoal shadows, crisp speculars).
    float3 worldUp = abs(V.y) > 0.96 ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);
    float3 camRight = normalize(cross(worldUp, V));
    float3 camUp = normalize(cross(V, camRight));

    float3 keyDir  = normalize(V * 0.58 + camUp * 0.64 + camRight * 0.50);
    float3 fillDir = normalize(V * 0.30 - camRight * 0.80 - camUp * 0.25);
    float3 rimDir  = normalize(-V * 0.55 + camUp * 0.72 - camRight * 0.42);

    float3 baseColor = instance.baseColorFactor.rgb;
    float metallic   = saturate(instance.metallicFactor);
    float roughness  = clamp(instance.roughnessFactor, 0.05, 0.95);
    float specPower  = lerp(140.0, 10.0, roughness * roughness);

    float ndlKey  = saturate(dot(N, keyDir));
    float ndlFill = saturate(dot(N, fillDir));
    float ndv     = saturate(dot(N, V));
    float hemi    = N.y * 0.35 + 0.65;

    float3 Hkey = normalize(keyDir + V);
    float3 Hrim = normalize(rimDir + V);
    float specKey = pow(saturate(dot(N, Hkey)), specPower) * lerp(1.4, 0.10, roughness);
    float specRim = pow(saturate(dot(N, Hrim)), 24.0) * 0.18;
    float fresnel = pow(1.0 - ndv, 4.0);

    float3 diffuseColor = baseColor * (1.0 - metallic * 0.82);
    float3 specColor    = lerp(float3(0.035, 0.04, 0.045), baseColor * 1.45, metallic);

    float3 studioLight =
        diffuseColor * (float3(0.14, 0.145, 0.155) * hemi + float3(1.0, 0.99, 0.98) * ndlKey * 1.05 + float3(0.26, 0.27, 0.29) * ndlFill * 0.26) +
        specColor * (specKey * 1.10 + specRim + fresnel * lerp(0.30, 0.06, roughness)) +
        instance.emissiveFactor;

    // Soft studio compression in linear space — NRI_FORMAT_SURFACE applies hardware sRGB encoding on write.
    float3 ldr = saturate(studioLight / (1.0 + studioLight * 0.25));

    FSOutput output;
    output.color = float4(ldr, 1.0);
    output.entityID = vertIn.entityID;
    return output;
}
