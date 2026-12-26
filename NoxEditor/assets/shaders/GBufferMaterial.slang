#include "shaderIO.h"
#include "MipFeedback.slang"
#include "MaterialLobes.slang"
#include "ToonShading.slang"
#include "VoxelCommon.slang"

    struct GBufferPayload
    {
        uint dummy;
    };
    groupshared GBufferPayload gPayload;

    [shader("task")]
    [numthreads(1, 1, 1)]
    void taskMain()
    {
        DispatchMesh(1, 1, 1, gPayload);
    }

    struct MSOutput
    {
        float4 pos : SV_Position;
        float2 uv : TEXCOORD0;
    };

    static const float2 positions[3] = {
        float2(-1.0, -1.0),
        float2( 3.0, -1.0),
        float2(-1.0,  3.0)
    };

    static const float2 uvs[3] = {
        float2(0.0, 0.0),
        float2(2.0, 0.0),
        float2(0.0, 2.0)
    };

    [shader("mesh")]
    [outputtopology("triangle")]
    [numthreads(3, 1, 1)]
    void meshMain(
        in payload GBufferPayload _payload,
        out indices uint3 triangles[1],
        out vertices MSOutput vertices[3],
        uint threadID : SV_GroupIndex,
        uniform PushConstantVisibilityDebug pushConstant
    )
    {
        SetMeshOutputCounts(3, 1);

        if (threadID < 3)
        {
            vertices[threadID].pos = float4(positions[threadID], 0.0, 1.0);
            vertices[threadID].uv = uvs[threadID];
        }

        if (threadID == 0)
        {
            triangles[0] = uint3(0, 1, 2);
        }
    }

    // Slang assigns the output locations in member order (the pipeline's color formats and the pass's targets follow it).
    struct GBufferOutput
    {
        float4 albedo   : SV_Target0; // RGB: BaseColor, A: Occlusion
        float4 normal   : SV_Target1; // RGB: World Normal, A: Roughness
        float4 material : SV_Target2; // R: Roughness, G: Metallic, B: lobe and unlit bits (gbuffer_encode_flags), A: double sided
        float4 emission : SV_Target3; // RGB: Emissive, A: 1.0
        int    entityID : SV_Target4; // Editor Entity Picking ID
        uint4  lobes    : SV_Target5; // the lobes (gbuffer_encode_lobes; RGBA32_UINT)
        float4 specular : SV_Target6; // the dielectric F0 and specular weight (gbuffer_encode_specular; RGBA8)
        float2 velocity : SV_Target7; // Screen-Space Motion Vectors (RG16F)
    };

    struct GBufferOutputNoVelocity
    {
        float4 albedo   : SV_Target0;
        float4 normal   : SV_Target1;
        float4 material : SV_Target2;
        float4 emission : SV_Target3;
        int    entityID : SV_Target4;
        uint4  lobes    : SV_Target5;
        float4 specular : SV_Target6;
    };

    // Ray/triangle-plane intersection, for the derivative samples (below) only: they need a barycentric solve for a
    // NEARBY screen pixel, which the main hit position (found from ITS OWN depth) doesn't give directly.
    float4 computeBarycentric3D(float3 rayOrigin, float3 rayDir, float3 v0, float3 e1, float3 e2, float3 triNorm, float d00, float d01, float d11, float invDenom)
    {
        float normDotRay = dot(triNorm, rayDir);
        float t = (abs(normDotRay) > 1e-12) ? (dot(v0 - rayOrigin, triNorm) / normDotRay) : 0.0;
        float3 p = rayOrigin + t * rayDir;
        float3 dp = p - v0;
        float d20 = dot(dp, e1);
        float d21 = dot(dp, e2);
        float bw1 = (d11 * d20 - d01 * d21) * invDenom;
        float bw2 = (d00 * d21 - d01 * d20) * invDenom;
        float bw0 = 1.0 - bw1 - bw2;
        return float4(bw0, bw1, bw2, t);
    }

    // Barycentric solve for a point ALREADY known to be on the triangle's plane --
    // no ray/plane intersection (no division by dot(triNorm, rayDir), which is the part that goes numerically unstable
    // for a triangle seen at a grazing angle to the view ray).
    float3 barycentricOfPoint(float3 point, float3 v0, float3 e1, float3 e2, float d00, float d01, float d11, float invDenom)
    {
        float3 dp = point - v0;
        float d20 = dot(dp, e1);
        float d21 = dot(dp, e2);
        float bw1 = (d11 * d20 - d01 * d21) * invDenom;
        float bw2 = (d00 * d21 - d01 * d20) * invDenom;
        return float3(1.0 - bw1 - bw2, bw1, bw2);
    }

    static const float c_MinRoughness = 0.04;
    static const float PBR_WORKFLOW_METALLIC_ROUGHNESS = 0.0;
    static const float PBR_WORKFLOW_SPECULAR_GLOSSINESS = 1.0;

    // Gets metallic factor from specular glossiness workflow inputs (Khronos / Sascha Willems PBR formula)
    float convertMetallic(float3 diffuse, float3 specular, float maxSpecular)
    {
        float perceivedDiffuse = sqrt(0.299 * diffuse.r * diffuse.r + 0.587 * diffuse.g * diffuse.g + 0.114 * diffuse.b * diffuse.b);
        float perceivedSpecular = sqrt(0.299 * specular.r * specular.r + 0.587 * specular.g * specular.g + 0.114 * specular.b * specular.b);
        if (perceivedSpecular < c_MinRoughness)
        {
            return 0.0;
        }
        float a = c_MinRoughness;
        float b = perceivedDiffuse * (1.0 - maxSpecular) / (1.0 - c_MinRoughness) + perceivedSpecular - 2.0 * c_MinRoughness;
        float c = c_MinRoughness - perceivedSpecular;
        float D = max(b * b - 4.0 * a * c, 0.0);
        return clamp((-b + sqrt(D)) / (2.0 * a), 0.0, 1.0);
    }

    // A voxel pixel (VX2; Voxel.slang wrote it into the visibility buffer: VOXEL_VISIBILITY_TAG | chunk slot, the voxel's index in its chunk
    // and the face its ray entered): the material from the voxel world's palette and material table, the face's normal, the position
    // from this pixel's depth (as the mesh path below). Default Lit, no lobes; the world does not move (its motion is the camera's).
    GBufferOutput evaluateVoxelGBuffer(MSOutput input, uniform PushConstantVisibilityDebug pushConstant, UniformBufferObject ubo, uint2 visData,
                                       int2 pixelCoord, bool writeVelocity, bool allowVirtualTextures = true)
    {
        GBufferOutput output;
        const GpuVoxelWorld world = voxel_world(ubo);
        const uint slot = visData.x & ~VOXEL_VISIBILITY_TAG;
        const uint voxelIndex = visData.y & 0x3ffffu;
        const uint face = (visData.y >> 18u) & 7u;
        const uint lod = (visData.y >> 21u) & 3u; // (VX6 brick mips: a coarse cell, its lowest corner voxel above)
        const int3 local = int3(int(voxelIndex & 63u), int((voxelIndex >> 6u) & 63u), int(voxelIndex >> 12u));
        const GpuVoxelMaterial material = voxel_material(world, voxel_material_id_lod(world, slot, local, lod));
        // Renderer Settings > Voxel World > Show LOD: the coarse levels tinted (green: cells of 2^3 voxels, red: 4^3).
        const float3 lodTint = world.lodTint == 0u || lod == 0u ? float3(1.0) : (lod == 1u ? float3(0.45, 1.0, 0.45) : float3(1.0, 0.4, 0.4));

        const float2 invViewport = 1.0 / pushConstant.viewportSize;
        const float2 uvScreen = (float2(pixelCoord) + 0.5) * invViewport;
        const float2 ndc = float2(uvScreen.x * 2.0 - 1.0, 1.0 - uvScreen.y * 2.0);
        const float pixelDepth = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0)).Load(int3(pixelCoord, 0)).r;
        const float4 worldPosH = mul(ubo.invViewProj, float4(ndc, max(pixelDepth, 1e-7), 1.0));
        const float3 worldPos = worldPosH.xyz / worldPosH.w;
        const float3 viewDir = normalize(worldPos - ubo.cameraWorldPos.xyz);
        const float3 normal = face < 6u ? voxel_face_normal(face) : -viewDir; // (the camera inside the voxel: facing it)

        const float roughness = clamp(material.roughness, c_MinRoughness, 1.0);
        const GBufferLobes lobes = gbuffer_default_lobes();
        const float3 voxelPos = voxel_from_render(world, worldPos);
        const float3 surface = voxel_surface_color(ubo, material, face, voxelPos,
                                                   voxel_pixel_voxels(ubo, world, worldPos, normal, pushConstant.viewportSize.y),
                                                   allowVirtualTextures);
        // Corner ambient occlusion -- at full detail per voxel; on a coarse level per cell, its neighbours read at that level (as the coarse
        // chunk meshes bake it).
        float occlusion = 1.0;
        if (face < 6u)
        {
            const int3 voxel = BufferRef<GpuVoxelChunk>(world.chunksReference)[slot].chunk * 64 + local;
            if (lod == 0u)
                occlusion = voxel_corner_occlusion(world, voxel, face, voxel_in_face(world, voxel, face, voxelPos));
            else
            {
                const int3 cell = voxel >> int(lod); // (local: the cell's lowest corner voxel)
                occlusion = voxel_corner_occlusion(world, cell, face, voxel_in_cell_face(world, cell, lod, face, voxelPos), lod);
            }
        }
        output.albedo = float4(saturate(surface * lodTint), occlusion);
        output.normal = (pushConstant.debugMode == 2) ? float4(normal * 0.5 + 0.5, roughness) : float4(normal, roughness);
        output.material = float4(roughness, saturate(material.metallic), gbuffer_encode_flags(lobes.flags, ShadingModelDefaultLit),
                                 gbuffer_encode_back_light(false, 0.0));
        output.emission = float4(max(material.emission.rgb, float3(0.0)), 0.0);
        output.entityID = world.entityID;
        output.lobes = gbuffer_encode_lobes(lobes);
        output.specular = gbuffer_encode_specular(lobes);
        output.velocity = float2(0.0, 0.0);
        if (writeVelocity)
        {
            // Jitter-free, as the mesh path's: the same point through this and last frame's clean matrices.
            const float4 currClip = mul(ubo.nonJitteredProj, mul(ubo.view, float4(worldPos, 1.0)));
            const float4 prevClip = mul(ubo.prevProj, mul(ubo.prevView, float4(worldPos, 1.0)));
            output.velocity = (prevClip.xy / prevClip.w - currClip.xy / currClip.w) * float2(0.5, -0.5);
        }
        return output;
    }

    // Which pixels a draw resolves (Renderer::addGBufferPass draws twice): the plain ones with everything else compiled out, then the rest.
    // Code a pixel never runs still costs it (registers, instruction cache): the whole resolve took twice the plain one's time.
    static const uint ResolveAll = 0;
    static const uint ResolvePlain = 1;
    static const uint ResolveRest = 2;

    // A plain pixel: a rigid mesh (nothing skinned or morphed, no voxel) with a material of the core model (no lobes, toon, subsurface,
    // Custom Lit or material graph). Its draw writes neither lobe target. Renderer::addGBufferPass skips the second draw while a scene has nothing else: keep its test in step.
    bool resolve_plain(UniformBufferObject ubo, uint visibilityID)
    {
        if ((visibilityID & VOXEL_VISIBILITY_TAG) != 0u)
            return false;
        const GpuInstance instance = BufferRef<GpuInstance>(ubo.sceneInstancesReference)[visibilityID - 1u];
        if (instance.boneMatrixOffset != 0xFFFFFFFFu || instance.skinnedVertexOffset != NoSkinnedVertices)
            return false;
        const GpuMaterial material = BufferRef<GpuMaterial>(ubo.sceneMaterialsReference)[instance.materialIndex];
        return material.lobes == 0u && material.graphSlot == 0xFFFFFFFFu && material.shadingModel != ShadingModelToon &&
               material.shadingModel != ShadingModelSubsurface && material.shadingModel != ShadingModelCustomLit;
    }

    // The normal map as a pixel read it, for the specular anti-aliasing (resolve_pixels): the UV, how far one pixel steps on this very
    // surface, and the normal in tangent space. All 0 without a normal map.
    struct MappedNormal
    {
        float2 uv;
        float2 uvDx;
        float2 uvDy;
        float3 normal;
    };

    // `reportMips`: for the texture streaming feedback alone (mipFeedbackMain).
    GBufferOutput evaluateGBuffer(
        MSOutput input,
        uniform PushConstantVisibilityDebug pushConstant,
        bool writeVelocity,
        bool allowVirtualTextures,
        uint pixels,
        out MappedNormal mapped,
        bool reportMips = false
    )
    {
        mapped = (MappedNormal)0;
        const bool allowSkinning = pixels != ResolvePlain;
        const bool allowVoxels = pixels != ResolvePlain;
        const bool allowExtendedShading = pixels != ResolvePlain;
        GBufferOutput output;

        UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
        Texture2D<uint4> visTex = Texture2D<uint4>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.visibilityTextureIndex, 0));

        int2 pixelCoord = int2(input.pos.xy);
        uint4 rawData = visTex.Load(int3(pixelCoord, 0));
        uint2 visData = rawData.xy;

        // Unrendered background pixel
        if (visData.x == 0)
        {
            output.albedo = float4(0.0, 0.0, 0.0, 0.0);
            output.normal = float4(0.0, 0.0, 0.0, 0.0);
            output.material = float4(0.0, 0.0, 0.0, 0.0);
            output.emission = float4(0.0, 0.0, 0.0, 0.0);
            output.entityID = -1;
            output.lobes = uint4(0u);
            output.specular = float4(0.0);
            output.velocity = float2(0.0, 0.0);

            // Compute camera background motion vector (rotation-only, jitter-free like the geometry path below)
            if (writeVelocity)
            {
                float2 uv = (input.pos.xy / pushConstant.viewportSize) * 2.0 - 1.0;
                float4 currClipJittered = float4(uv, 0.001, 1.0); // far along the ray: a precise direction (see Skybox.slang)
                // Reconstruct the actual world-space point along this (jittered) pixel's view ray.
                // ubo.invViewProj is jittered on purpose here: it must match the matrix the pixel was rasterized with.
                float4 worldPos4 = mul(ubo.invViewProj, currClipJittered);
                float3 worldPos = worldPos4.xyz / worldPos4.w;

                // Re-project that same world point with the CLEAN (non-jittered) matrices for both frames,
                // exactly like the geometry path does, so background pixels use the same jitter-free convention.
                // The background is at infinity: only the ray DIRECTION (w = 0) moves it, not the eye. Reprojecting the
                // unprojected near-plane point instead (w = 1, as this did) treated every sky pixel as 0.01 units from
                // the eye, so any camera translation -- an orbiting editor camera moves its eye all the time -- gave
                // it large false motion and DLSS / temporal filters smeared and shimmered the image.
                float3 rayDirection = worldPos - ubo.cameraWorldPos.xyz;
                float4 currClip = mul(ubo.nonJitteredProj, mul(ubo.view, float4(rayDirection, 0.0)));
                float4 prevClip = mul(ubo.prevProj, mul(ubo.prevView, float4(rayDirection, 0.0)));
                float2 currNDC = currClip.xy / currClip.w;
                float2 prevNDC = prevClip.xy / prevClip.w;

                output.velocity = (prevNDC - currNDC) * float2(0.5, -0.5);
            }
            return output;
        }

        if (allowVoxels && (visData.x & VOXEL_VISIBILITY_TAG) != 0u)
            return evaluateVoxelGBuffer(input, pushConstant, ubo, visData, pixelCoord, writeVelocity, allowVirtualTextures);

        // Decode Visibility Buffer IDs
        uint instanceSlot = visData.x - 1;
        uint meshletID = visData.y >> 8;
        uint primitiveID = visData.y & 0xFF;

        // Pull Instance
        SceneInstances instances = SceneInstances(ubo);
        InstanceData instance = instances[instanceSlot];

        // Pull the geometry streams
        BufferRef<MeshletDraw> meshletDrawStream = BufferRef<MeshletDraw>(ubo.geometryMeshletDrawsReference);
        BufferRef<uint32_t> meshletVertexStream = BufferRef<uint32_t>(ubo.geometryMeshletVerticesReference);
        BufferRef<uint> meshletTriangleStream = BufferRef<uint>(ubo.geometryMeshletTrianglesReference);

        MeshletDraw meshlet = meshletDrawStream[meshletID];

        // Fetch Triangle Indices
        uint triBase = meshlet.triangleOffset + (primitiveID * 3);
        uint i0 = LoadByte(meshletTriangleStream, triBase);
        uint i1 = LoadByte(meshletTriangleStream, triBase + 1);
        uint i2 = LoadByte(meshletTriangleStream, triBase + 2);

        // Fetch Local Vertex Indices
        uint vIdx0 = meshletVertexStream[meshlet.vertexOffset + i0];
        uint vIdx1 = meshletVertexStream[meshlet.vertexOffset + i1];
        uint vIdx2 = meshletVertexStream[meshlet.vertexOffset + i2];

        // Fetch the 3 Vertices via BDA
        const bool loadSkinWeights = allowSkinning && instance.boneMatrixOffset != 0xFFFFFFFF;
        Vertex v0 = loadMeshVertex(ubo, meshlet.globalVertexOffset + vIdx0, loadSkinWeights);
        Vertex v1 = loadMeshVertex(ubo, meshlet.globalVertexOffset + vIdx1, loadSkinWeights);
        Vertex v2 = loadMeshVertex(ubo, meshlet.globalVertexOffset + vIdx2, loadSkinWeights);

        // Skinning
        float4 localPos0 = float4(v0.pos, 1.0);
        float4 localPos1 = float4(v1.pos, 1.0);
        float4 localPos2 = float4(v2.pos, 1.0);
        float3 localNorm0 = v0.normal;
        float3 localNorm1 = v1.normal;
        float3 localNorm2 = v2.normal;
        float4 localTangent0 = v0.tangent;
        float4 localTangent1 = v1.tangent;
        float4 localTangent2 = v2.tangent;
        float4 previousLocalPos0 = localPos0;
        float4 previousLocalPos1 = localPos1;
        float4 previousLocalPos2 = localPos2;

        if (allowSkinning && instance.skinnedVertexOffset != NoSkinnedVertices && pushConstant.skinnedVertexReference != 0)
        {
            BufferRef<SkinnedVertex> skinnedVertices = BufferRef<SkinnedVertex>(pushConstant.skinnedVertexReference);
            const uint skinnedBase = instance.skinnedVertexOffset;
            SkinnedVertex skinned0 = skinnedVertices[skinnedBase + vIdx0];
            SkinnedVertex skinned1 = skinnedVertices[skinnedBase + vIdx1];
            SkinnedVertex skinned2 = skinnedVertices[skinnedBase + vIdx2];
            localPos0 = skinned0.position;
            localPos1 = skinned1.position;
            localPos2 = skinned2.position;
            localNorm0 = skinned0.normal.xyz;
            localNorm1 = skinned1.normal.xyz;
            localNorm2 = skinned2.normal.xyz;
            localTangent0 = skinned0.tangent;
            localTangent1 = skinned1.tangent;
            localTangent2 = skinned2.tangent;

            previousLocalPos0 = localPos0;
            previousLocalPos1 = localPos1;
            previousLocalPos2 = localPos2;
            if (pushConstant.skinnedHistoryValid != 0 && pushConstant.previousSkinnedVertexReference != 0)
            {
                BufferRef<SkinnedVertex> previousSkinnedVertices = BufferRef<SkinnedVertex>(pushConstant.previousSkinnedVertexReference);
                previousLocalPos0 = previousSkinnedVertices[skinnedBase + vIdx0].position;
                previousLocalPos1 = previousSkinnedVertices[skinnedBase + vIdx1].position;
                previousLocalPos2 = previousSkinnedVertices[skinnedBase + vIdx2].position;
            }
        }
        else if (allowSkinning && instance.boneMatrixOffset != 0xFFFFFFFF && pushConstant.boneMatrixReference != 0)
        {
            BufferRef<float4x4> boneMatrices = BufferRef<float4x4>(pushConstant.boneMatrixReference);
            uint baseOffset = instance.boneMatrixOffset;

            float4x4 skin0 = boneMatrices[baseOffset + v0.boneIDs.x] * v0.boneWeights.x +
                             boneMatrices[baseOffset + v0.boneIDs.y] * v0.boneWeights.y +
                             boneMatrices[baseOffset + v0.boneIDs.z] * v0.boneWeights.z +
                             boneMatrices[baseOffset + v0.boneIDs.w] * v0.boneWeights.w;
            localPos0 = mul(skin0, localPos0);
            localNorm0 = mul((float3x3)skin0, localNorm0);
            localTangent0 = float4(mul((float3x3)skin0, localTangent0.xyz), localTangent0.w);

            float4x4 skin1 = boneMatrices[baseOffset + v1.boneIDs.x] * v1.boneWeights.x +
                             boneMatrices[baseOffset + v1.boneIDs.y] * v1.boneWeights.y +
                             boneMatrices[baseOffset + v1.boneIDs.z] * v1.boneWeights.z +
                             boneMatrices[baseOffset + v1.boneIDs.w] * v1.boneWeights.w;
            localPos1 = mul(skin1, localPos1);
            localNorm1 = mul((float3x3)skin1, localNorm1);
            localTangent1 = float4(mul((float3x3)skin1, localTangent1.xyz), localTangent1.w);

            float4x4 skin2 = boneMatrices[baseOffset + v2.boneIDs.x] * v2.boneWeights.x +
                             boneMatrices[baseOffset + v2.boneIDs.y] * v2.boneWeights.y +
                             boneMatrices[baseOffset + v2.boneIDs.z] * v2.boneWeights.z +
                             boneMatrices[baseOffset + v2.boneIDs.w] * v2.boneWeights.w;
            localPos2 = mul(skin2, localPos2);
            localNorm2 = mul((float3x3)skin2, localNorm2);
            localTangent2 = float4(mul((float3x3)skin2, localTangent2.xyz), localTangent2.w);

            // The direct fallback has no earlier pose cache; avoid inventing skeletal velocity for that one frame.
            previousLocalPos0 = localPos0;
            previousLocalPos1 = localPos1;
            previousLocalPos2 = localPos2;
        }

        // World & Screen Clip Space
        // World Space Vertices
            float4 worldPos0 = mul(instance.modelMatrix, localPos0);
            float4 worldPos1 = mul(instance.modelMatrix, localPos1);
            float4 worldPos2 = mul(instance.modelMatrix, localPos2);
            float3 previousOffset0 = float3(0.0);
            float3 previousOffset1 = float3(0.0);
            float3 previousOffset2 = float3(0.0);
#ifdef NOX_MATERIAL_GRAPH
            // A graph's World Position Offset: the triangle the visibility pass rasterized had its corners moved by it (the same function,
            // MaterialGraph.slang, with the same inputs: the vertex normal as the mesh stage reads it, the UVs, the vertex colour, this
            // frame's time), so it is rebuilt moved; and where it was last frame, for the motion vectors: last frame's transform and pose
            // with the offset at last frame's time (Unreal's previous-frame World Position Offset).
            GpuMaterial offsetMaterial = instances.material(instanceSlot);
            if (material_graph_has_offset(offsetMaterial))
            {
                const uint vertexBase = meshlet.globalVertexOffset;
                const float3 offsetNormal0 = mul((float3x3)instance.normalMatrix, localNorm0);
                const float3 offsetNormal1 = mul((float3x3)instance.normalMatrix, localNorm1);
                const float3 offsetNormal2 = mul((float3x3)instance.normalMatrix, localNorm2);
                const float4 offsetColor0 = loadMeshVertexColor(ubo, vertexBase + vIdx0, instance.vertexColors);
                const float4 offsetColor1 = loadMeshVertexColor(ubo, vertexBase + vIdx1, instance.vertexColors);
                const float4 offsetColor2 = loadMeshVertexColor(ubo, vertexBase + vIdx2, instance.vertexColors);
                // Local Position (before skinning and morphs) and the vertex tangent, as the mesh stage gives them (last frame's corners
                // reuse this frame's tangent: the pose's tangent is not kept a frame).
                const float4 offsetTangent0 = float4(mul((float3x3)instance.modelMatrix, localTangent0.xyz), localTangent0.w);
                const float4 offsetTangent1 = float4(mul((float3x3)instance.modelMatrix, localTangent1.xyz), localTangent1.w);
                const float4 offsetTangent2 = float4(mul((float3x3)instance.modelMatrix, localTangent2.xyz), localTangent2.w);
                const float3 previousCorner0 = mul(instance.previousModelMatrix, previousLocalPos0).xyz;
                const float3 previousCorner1 = mul(instance.previousModelMatrix, previousLocalPos1).xyz;
                const float3 previousCorner2 = mul(instance.previousModelMatrix, previousLocalPos2).xyz;
                previousOffset0 = material_graph_offset(offsetMaterial, previousCorner0, offsetNormal0, v0.uv0, v0.uv1, offsetColor0, ubo.previousTimeSeconds, ubo,
                                                       v0.pos, offsetTangent0, instance.previousModelMatrix, instance.normalMatrix, instance.boundsMin, instance.boundsMax);
                previousOffset1 = material_graph_offset(offsetMaterial, previousCorner1, offsetNormal1, v1.uv0, v1.uv1, offsetColor1, ubo.previousTimeSeconds, ubo,
                                                       v1.pos, offsetTangent1, instance.previousModelMatrix, instance.normalMatrix, instance.boundsMin, instance.boundsMax);
                previousOffset2 = material_graph_offset(offsetMaterial, previousCorner2, offsetNormal2, v2.uv0, v2.uv1, offsetColor2, ubo.previousTimeSeconds, ubo,
                                                       v2.pos, offsetTangent2, instance.previousModelMatrix, instance.normalMatrix, instance.boundsMin, instance.boundsMax);
                worldPos0.xyz += material_graph_offset(offsetMaterial, worldPos0.xyz, offsetNormal0, v0.uv0, v0.uv1, offsetColor0, ubo.timeSeconds, ubo,
                                                       v0.pos, offsetTangent0, instance.modelMatrix, instance.normalMatrix, instance.boundsMin, instance.boundsMax);
                worldPos1.xyz += material_graph_offset(offsetMaterial, worldPos1.xyz, offsetNormal1, v1.uv0, v1.uv1, offsetColor1, ubo.timeSeconds, ubo,
                                                       v1.pos, offsetTangent1, instance.modelMatrix, instance.normalMatrix, instance.boundsMin, instance.boundsMax);
                worldPos2.xyz += material_graph_offset(offsetMaterial, worldPos2.xyz, offsetNormal2, v2.uv0, v2.uv1, offsetColor2, ubo.timeSeconds, ubo,
                                                       v2.pos, offsetTangent2, instance.modelMatrix, instance.normalMatrix, instance.boundsMin, instance.boundsMax);
            }
#endif

            // 3D World-Space Barycentric Reconstruction
            float2 invViewport = 1.0 / pushConstant.viewportSize;
            float2 uvScreen = (float2(pixelCoord) + 0.5) * invViewport;
            float2 ndc = float2(uvScreen.x * 2.0 - 1.0, 1.0 - uvScreen.y * 2.0);

            float3 e1 = worldPos1.xyz - worldPos0.xyz;
            float3 e2 = worldPos2.xyz - worldPos0.xyz;
            float3 triNorm = cross(e1, e2);

            float d00 = dot(e1, e1);
            float d01 = dot(e1, e2);
            float d11 = dot(e2, e2);
            float denom = d00 * d11 - d01 * d01;
            float invDenom = (abs(denom) > 1e-12) ? (1.0 / denom) : 0.0;

            // The main barycentric weights: from THIS pixel's own depth, already resolved exactly by hardware rasterization
            // in the Visibility pass, unprojected the same reliable way DeferredLighting.slang gets a world position from
            // depth. Not from a world-space ray/triangle-plane intersection (what this used to do, and what the derivative
            // samples below still do): that intersection divides by dot(triNorm, rayDir), which loses precision fast wherever
            // the triangle is seen at a grazing angle to the view ray -- everywhere on a curved surface, nowhere on a flat
            // one, which is exactly the "fine on a cube, speckled on a sphere, in every view including the path tracer's
            // separate (unaffected) hardware ray intersection" pattern this turned out to cause.
            Texture2D<float> gbufferDepthTex = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
            float pixelDepth = gbufferDepthTex.Load(int3(pixelCoord, 0)).r;
            if (pixelDepth <= 0.0)
            {
                output.albedo = float4(0.0, 0.0, 0.0, 0.0);
                output.normal = float4(0.0, 0.0, 0.0, 0.0);
                output.material = float4(0.0, 0.0, 0.0, 0.0);
                output.emission = float4(0.0, 0.0, 0.0, 0.0);
                output.entityID = -1;
                output.lobes = uint4(0u);
                output.specular = float4(0.0);
                return output;
            }
            float4 hitPosH = mul(ubo.invViewProj, float4(ndc, pixelDepth, 1.0));
            float3 hitPos = hitPosH.xyz / hitPosH.w;
            // Camera-to-surface direction (double-sided normal flip, below), from the same accurate hit position.
            float3 viewDir = normalize(hitPos - ubo.cameraWorldPos.xyz);
            float3 bary = barycentricOfPoint(hitPos, worldPos0.xyz, e1, e2, d00, d01, d11, invDenom);
#ifdef NOX_MATERIAL_GRAPH
            // When Pixel Depth Offset (step R2) pushed the depth behind the triangle plane, recover barycentrics by intersecting the
            // view ray with the triangle so UVs and shading do not slide across the surface.
            if ((instances.material(instanceSlot).graphOutputs2 & MaterialGraphOutput2PixelDepthOffset) != 0u)
                bary = computeBarycentric3D(ubo.cameraWorldPos.xyz, viewDir, worldPos0.xyz, e1, e2, triNorm, d00, d01, d11, invDenom).xyz;
#endif

            // Derivatives (texture LOD only, not the normal/position above): an analytic ray/triangle-plane solve
            // against THIS pixel's own triangle, like the main bary above used to be -- not a hardware ddx/ddy of the
            // per-pixel-independently-computed bary. A visibility buffer's neighbouring screen pixel can belong to a
            // completely different triangle (a different mesh, even); a hardware quad derivative doesn't know that and
            // differences two unrelated barycentric spaces, which showed up as a visible seam anywhere a mip picked on
            // one side of a mesh/UV boundary didn't match the other (a balcony floor looking like two different
            // textures meeting in the middle, sharp and continuous in the path tracer's own, separate intersection).
            // The neighbour ray unprojects at THIS pixel's own depth, not the near plane (what the version before this
            // one did, and the one before ddx/ddy did too): unprojecting at the near plane forces the point to within
            // about 0.1 units of the camera regardless of what is actually being rendered, so subtracting the camera's
            // position from it recovers a tiny delta from two large, nearly-equal floats -- precision loss growing
            // directly with distance from the world origin, which was the original "blurry far from the origin" bug.
            // Unprojecting at this pixel's own depth instead recovers a delta on the same scale as the real distance to
            // the surface (the same reason hitPos above is precise), at any distance from the origin.
            float4 targetH_dx = mul(ubo.invViewProj, float4(ndc + float2(2.0 * invViewport.x, 0.0), pixelDepth, 1.0));
            float4 targetH_dy = mul(ubo.invViewProj, float4(ndc - float2(0.0, 2.0 * invViewport.y), pixelDepth, 1.0));
            float3 pAtDepth_dx = targetH_dx.xyz / targetH_dx.w;
            float3 pAtDepth_dy = targetH_dy.xyz / targetH_dy.w;
            float3 rayOrigin = ubo.cameraWorldPos.xyz;
            float3 rayDir_dx = normalize(pAtDepth_dx - rayOrigin);
            float3 rayDir_dy = normalize(pAtDepth_dy - rayOrigin);
            float3 bary_dx = computeBarycentric3D(rayOrigin, rayDir_dx, worldPos0.xyz, e1, e2, triNorm, d00, d01, d11, invDenom).xyz;
            float3 bary_dy = computeBarycentric3D(rayOrigin, rayDir_dy, worldPos0.xyz, e1, e2, triNorm, d00, d01, d11, invDenom).xyz;

            float w0 = clamp(bary.x, 0.0, 1.0);
            float w1 = clamp(bary.y, 0.0, 1.0);
            float w2 = clamp(bary.z, 0.0, 1.0);
            float sumW = w0 + w1 + w2;
            if (sumW > 1e-7)
            {
                w0 /= sumW;
                w1 /= sumW;
                w2 /= sumW;
            }
            else
            {
                w0 = 1.0; w1 = 0.0; w2 = 0.0;
            }

            float3 dbary_dx = bary_dx - bary;
            float3 dbary_dy = bary_dy - bary;

            float w0_dx = w0 + dbary_dx.x;
            float w1_dx = w1 + dbary_dx.y;
            float w2_dx = w2 + dbary_dx.z;

            float w0_dy = w0 + dbary_dy.x;
            float w1_dy = w1 + dbary_dy.y;
            float w2_dy = w2 + dbary_dy.z;

            float2 uv0 = v0.uv0 * w0 + v1.uv0 * w1 + v2.uv0 * w2;
            float2 ddx_uv0 = v0.uv0 * dbary_dx.x + v1.uv0 * dbary_dx.y + v2.uv0 * dbary_dx.z;
            float2 ddy_uv0 = v0.uv0 * dbary_dy.x + v1.uv0 * dbary_dy.y + v2.uv0 * dbary_dy.z;

            float2 uv1 = v0.uv1 * w0 + v1.uv1 * w1 + v2.uv1 * w2;
            float2 ddx_uv1 = v0.uv1 * dbary_dx.x + v1.uv1 * dbary_dx.y + v2.uv1 * dbary_dx.z;
            float2 ddy_uv1 = v0.uv1 * dbary_dy.x + v1.uv1 * dbary_dy.y + v2.uv1 * dbary_dy.z;


            float3 worldNorm0 = mul((float3x3)instance.normalMatrix, localNorm0);
            float3 worldNorm1 = mul((float3x3)instance.normalMatrix, localNorm1);
            float3 worldNorm2 = mul((float3x3)instance.normalMatrix, localNorm2);
            float3 rawGeomNorm = worldNorm0 * w0 + worldNorm1 * w1 + worldNorm2 * w2;
            float lenNorm = length(rawGeomNorm);
            float3 geomNormal = (lenNorm > 1e-6) ? (rawGeomNorm / lenNorm) : normalize(triNorm);

            // Tangent, like position, transforms with the model matrix directly (not the inverse-transpose normal
            // matrix -- it is a direction ALONG the surface, not perpendicular to it, so an inverse-transpose would be
            // wrong under non-uniform scale). Handedness (w) is a fixed sign, the same for all three corners of a
            // triangle by construction (MeshImporter::GenerateMissingTangents keeps every triangle's corners on one
            // side of any duplicate split), so any one of the three is as good as any other -- not something to blend.
            float3 worldTangent0 = mul((float3x3)instance.modelMatrix, localTangent0.xyz);
            float3 worldTangent1 = mul((float3x3)instance.modelMatrix, localTangent1.xyz);
            float3 worldTangent2 = mul((float3x3)instance.modelMatrix, localTangent2.xyz);
            float3 rawGeomTangent = worldTangent0 * w0 + worldTangent1 * w1 + worldTangent2 * w2;
            float tangentHandedness = localTangent0.w;

        float3 worldPos = worldPos0.xyz * w0 + worldPos1.xyz * w1 + worldPos2.xyz * w2;
        // Where this surface point was last frame, including the previous skeletal pose when its cache is valid.
        // (a graph's World Position Offset: last frame's, previousOffset*)
        float3 previousWorldPos = (mul(instance.previousModelMatrix, previousLocalPos0).xyz + previousOffset0) * w0 +
                                  (mul(instance.previousModelMatrix, previousLocalPos1).xyz + previousOffset1) * w1 +
                                  (mul(instance.previousModelMatrix, previousLocalPos2).xyz + previousOffset2) * w2;
        float3 worldPos_dx = worldPos0.xyz * w0_dx + worldPos1.xyz * w1_dx + worldPos2.xyz * w2_dx;
        float3 worldPos_dy = worldPos0.xyz * w0_dy + worldPos1.xyz * w1_dy + worldPos2.xyz * w2_dy;
        float3 ddx_pos = worldPos_dx - worldPos;
        float3 ddy_pos = worldPos_dy - worldPos;

        SamplerState samp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_REPEAT, 0));

        // 1. TEXTURE COORDINATE SETS & DERIVATIVES: each texture's set names a material UV channel (KHR_texture_transform:
        // instance_texture_uv), its gradients through the same channel.
        float2 baseColorUV = instance_texture_uv(instance, instance.baseColorTextureSet, uv0, uv1);
        float2 ddx_bc = instance_texture_uv_delta(instance, instance.baseColorTextureSet, ddx_uv0, ddx_uv1);
        float2 ddy_bc = instance_texture_uv_delta(instance, instance.baseColorTextureSet, ddy_uv0, ddy_uv1);

        float2 mrUV = instance_texture_uv(instance, instance.physicalDescriptorTextureSet, uv0, uv1);
        float2 ddx_mr = instance_texture_uv_delta(instance, instance.physicalDescriptorTextureSet, ddx_uv0, ddx_uv1);
        float2 ddy_mr = instance_texture_uv_delta(instance, instance.physicalDescriptorTextureSet, ddy_uv0, ddy_uv1);

        // Texture streaming: the mips this surface's textures need, from the same derivatives the samples use.
        if (reportMips)
        {
            reportMipFeedback(ubo, instance.baseColorTextureIndex, baseColorUV, ddx_bc, ddy_bc);
            reportMipFeedback(ubo, instance.metallicRoughnessTextureIndex, mrUV, ddx_mr, ddy_mr);
            reportMipFeedback(ubo, instance.normalTextureIndex, instance_texture_uv(instance, instance.normalTextureSet, uv0, uv1), instance_texture_uv_delta(instance, instance.normalTextureSet, ddx_uv0, ddx_uv1), instance_texture_uv_delta(instance, instance.normalTextureSet, ddy_uv0, ddy_uv1));
            reportMipFeedback(ubo, instance.occlusionTextureIndex, instance_texture_uv(instance, instance.occlusionTextureSet, uv0, uv1), instance_texture_uv_delta(instance, instance.occlusionTextureSet, ddx_uv0, ddx_uv1), instance_texture_uv_delta(instance, instance.occlusionTextureSet, ddy_uv0, ddy_uv1));
            reportMipFeedback(ubo, instance.emissiveTextureIndex, instance_texture_uv(instance, instance.emissiveTextureSet, uv0, uv1), instance_texture_uv_delta(instance, instance.emissiveTextureSet, ddx_uv0, ddx_uv1), instance_texture_uv_delta(instance, instance.emissiveTextureSet, ddy_uv0, ddy_uv1));
            reportMipFeedback(ubo, instance.transmissionTextureIndex, instance_texture_uv(instance, instance.transmissionTextureSet, uv0, uv1), instance_texture_uv_delta(instance, instance.transmissionTextureSet, ddx_uv0, ddx_uv1), instance_texture_uv_delta(instance, instance.transmissionTextureSet, ddy_uv0, ddy_uv1));
        }

        // Sampled as for the shown resolution, not the (upscaled) render resolution: the gradients scaled by the LOD bias.
        {
            const float lodScale = exp2(ubo.textureLodBias);
            ddx_uv0 *= lodScale; ddy_uv0 *= lodScale;
            ddx_uv1 *= lodScale; ddy_uv1 *= lodScale;
            ddx_bc *= lodScale; ddy_bc *= lodScale;
            ddx_mr *= lodScale; ddy_mr *= lodScale;
        }

        // 2. PBR MATERIAL EVALUATION (Metallic-Roughness vs Specular-Glossiness)
        float4 baseColor;
        float roughness;
        float metallic;

        if (instance.workflow == PBR_WORKFLOW_SPECULAR_GLOSSINESS)
        {
            // Diffuse Color (baseColorTextureIndex holds diffuseTexture)
            float4 diffuse = instance.diffuseFactor;
            if (instance.baseColorTextureIndex != 0xFFFFFFFF)
            {
                // BaseColor/Diffuse texture is loaded as SRGBA8, hardware sampler automatically decodes to linear RGB
                diffuse = SampleMaterialTextureGrad(ubo, instance.baseColorTextureIndex, samp, baseColorUV, ddx_bc, ddy_bc, allowVirtualTextures) * instance.diffuseFactor;
            }

            // Specular Color & Glossiness (metallicRoughnessTextureIndex holds specularGlossinessTexture)
            float3 specular = instance.specularFactor.rgb;
            float glossiness = instance.specularFactor.a;
            if (instance.metallicRoughnessTextureIndex != 0xFFFFFFFF)
            {
                float4 specGlossSample = SampleMaterialTextureGrad(ubo, instance.metallicRoughnessTextureIndex, samp, mrUV, ddx_mr, ddy_mr, allowVirtualTextures);
                // The specular-glossiness texture is imported as SRGBA8 (EditorAssetManager::ImportMeshTextures), which
                // hardware-decodes the RGB (specular color, authored sRGB) through the sRGB curve on every sample while
                // always leaving alpha (glossiness, authored linear) untouched -- exactly this extension's mixed encoding.
                // Decoding RGB a second time here (this used to call srgbToLinear on it, on top of that) compounded the
                // gamma curve, darkening/skewing specular color -- and therefore the metallic/base-color reconstruction
                // below -- for every specular-glossiness material (Bistro; never DamagedHelmet's plain metallic-roughness).
                specular = specGlossSample.rgb * instance.specularFactor.rgb;
                glossiness = specGlossSample.a * instance.specularFactor.a;
            }

            // Perceptual Roughness is the inverse of glossiness
            roughness = clamp(1.0 - glossiness, 0.0, 1.0);

            // Convert Specular-Glossiness inputs to Metallic & Base Color (Khronos / Sascha Willems formula)
            float maxSpecular = max(max(specular.r, specular.g), specular.b);
            metallic = convertMetallic(diffuse.rgb, specular, maxSpecular);

            const float epsilon = 1e-6;
            float3 baseColorDiffusePart = diffuse.rgb * ((1.0 - maxSpecular) / (1.0 - c_MinRoughness) / max(1.0 - metallic, epsilon));
            float3 baseColorSpecularPart = specular - (float3(c_MinRoughness) * (1.0 - metallic) * (1.0 / max(metallic, epsilon)));
            baseColor = float4(clamp(lerp(baseColorDiffusePart, baseColorSpecularPart, metallic * metallic), float3(0.0), float3(1.0)), diffuse.a);

        }
        else
        {
            // Standard Metallic-Roughness Workflow
            baseColor = instance.baseColorFactor;
            if (instance.baseColorTextureIndex != 0xFFFFFFFF)
            {
                baseColor = SampleMaterialTextureGrad(ubo, instance.baseColorTextureIndex, samp, baseColorUV, ddx_bc, ddy_bc, allowVirtualTextures) * instance.baseColorFactor;
            }

            roughness = instance.roughnessFactor;
            metallic = instance.metallicFactor;
            if (instance.metallicRoughnessTextureIndex != 0xFFFFFFFF)
            {
                float4 mrSample = SampleMaterialTextureGrad(ubo, instance.metallicRoughnessTextureIndex, samp, mrUV, ddx_mr, ddy_mr, allowVirtualTextures);
                roughness *= mrSample.g;
                metallic  *= mrSample.b;
            }
            roughness = clamp(roughness, 0.0, 1.0);
            metallic  = clamp(metallic, 0.0, 1.0);
        }

        // Vertex colors (glTF COLOR_0) multiply the base color, in either workflow. GpuMeshVertexOcclusion: their alpha is ambient
        // occlusion instead (the voxel chunk meshes' corner AO), multiplied into the occlusion below.
        float vertexOcclusion = 1.0;
        if (instance.vertexColors != 0)
        {
            float4 vertexColor = loadMeshVertexColor(ubo, meshlet.globalVertexOffset + vIdx0, 1u) * w0 +
                                 loadMeshVertexColor(ubo, meshlet.globalVertexOffset + vIdx1, 1u) * w1 +
                                 loadMeshVertexColor(ubo, meshlet.globalVertexOffset + vIdx2, 1u) * w2;
            if ((instance.vertexColors & GpuMeshVertexOcclusion) != 0u)
            {
                vertexOcclusion = saturate(vertexColor.a);
                vertexColor.a = 1.0;
            }
            baseColor *= vertexColor;
        }

        // 3. NORMAL MAPPING (stored per-vertex tangent, not a per-pixel analytic reconstruction)
        float3 finalNormal = geomNormal;
        float3 rawNormalTex = geomNormal * 0.5 + 0.5; // fallback matching Sascha's normalize(inNormal)
        if (instance.normalTextureIndex != 0xFFFFFFFF)
        {
            float2 normalUV = instance_texture_uv(instance, instance.normalTextureSet, uv0, uv1);
            float2 ddx_normal = instance_texture_uv_delta(instance, instance.normalTextureSet, ddx_uv0, ddx_uv1);
            float2 ddy_normal = instance_texture_uv_delta(instance, instance.normalTextureSet, ddy_uv0, ddy_uv1);
            rawNormalTex = SampleMaterialTextureGrad(ubo, instance.normalTextureIndex, samp, normalUV, ddx_normal, ddy_normal, allowVirtualTextures).xyz;
            float3 tangentNormal;
            tangentNormal.xy = rawNormalTex.xy * 2.0 - 1.0;
            tangentNormal.z = rawNormalTex.z <= 0.0
                ? sqrt(saturate(1.0 - dot(tangentNormal.xy, tangentNormal.xy)))
                : abs(rawNormalTex.z * 2.0 - 1.0);
            tangentNormal.xy *= instance.normalScale; // glTF's normal strength: X and Y scaled, then normalized
            tangentNormal = dot(tangentNormal, tangentNormal) > 1e-12 ? normalize(tangentNormal) : float3(0.0, 0.0, 1.0);

            // Gram-Schmidt re-orthonormalize the stored tangent against the (interpolated, possibly non-uniformly
            // scaled) geometric normal -- it does not have to stay exactly perpendicular through that -- then derive
            // the bitangent as cross(N, T) * handedness, the standard glTF/MikkTSpace convention the stored w means.
            // This used to be reconstructed per pixel from the triangle's own world-space/UV derivatives instead (no
            // stored tangent existed): correct in principle, but numerically ambiguous on a UV-mirrored seam without
            // the handedness a stored tangent carries -- right on one side, flipped on the other, a visible seam in
            // specular response on an otherwise perfectly continuous surface (never in diffuse, which is why it only
            // showed up under lighting, never in the raw albedo or normal-map-texture debug views).
            float3 N = geomNormal;
            float lenGeomTangent = length(rawGeomTangent);
            if (lenGeomTangent > 1e-12)
            {
                float3 T = normalize(rawGeomTangent - N * dot(N, rawGeomTangent));
                float3 B = cross(N, T) * tangentHandedness;
                float3x3 TBN = float3x3(T, B, N);
                finalNormal = normalize(mul(tangentNormal, TBN));

                const float pixelStep = exp2(-ubo.textureLodBias); // one render pixel (the gradients are scaled by the LOD bias)
                mapped.uv = normalUV;
                mapped.uvDx = ddx_normal * pixelStep;
                mapped.uvDy = ddy_normal * pixelStep;
                mapped.normal = tangentNormal;
            }
        }
        else
        {
            // Visual Diagnostic: Bright red if normal texture is not bound
            finalNormal = geomNormal;
        }

        // Only flip normal if the material is explicitly DOUBLE-SIDED (e.g. foliage/cloth). The side seen is the surface's own,
        // not the normal-mapped normal's: on leaf cards seen at an angle the normal map tipped pixels over the view plane, they
        // took the other side's normal and a leaf lit from behind read as lit from the front (sunlit speckles, flickering with
        // the jitter). Flipping the mapped normal is flipping all three tangent axes.
        const bool backFace = instance.doubleSided != 0 && dot(geomNormal, viewDir) > 0.0;
        if (backFace)
        {
            finalNormal = -finalNormal;
        }

        // 3b. THE LOBES past the core model (MaterialLobes.slang): clear coat, sheen, specular, iridescence, anisotropy.
        GpuMaterial gpuMaterial = instances.material(instanceSlot);
        float diffuseTransmission = instance.diffuseTransmission;
        GBufferLobes lobes = gbuffer_default_lobes();
        float3 anisotropicT = float3(0.0);
        if (allowExtendedShading && gpuMaterial.lobes != 0u && instance.shadingModel == ShadingModelDefaultLit) // (the lobes are Default Lit's)
        {
            MaterialSampleCoords coords;
            coords.material = gpuMaterial;
            coords.uv[0] = uv0; coords.ddx[0] = ddx_uv0; coords.ddy[0] = ddy_uv0;
            coords.uv[1] = uv1; coords.ddx[1] = ddx_uv1; coords.ddy[1] = ddy_uv1;
            coords.lod = -1.0;
            coords.footprint = 0.0;
            coords.lodBias = 0.0;
            lobes = evaluate_material_lobes(ubo, gpuMaterial, coords, samp, geomNormal, rawGeomTangent, tangentHandedness, backFace, anisotropicT, allowVirtualTextures);
            lobes.coatNormal = lobe_facing_normal(lobes.coatNormal, -viewDir); // a coat normal map tipped away from the camera
            // Texture streaming: the lobe textures' mips, as the base textures' above.
            if (reportMips)
            {
                const uint lobeTextures[10] = { gpuMaterial.clearcoatTextureIndex, gpuMaterial.clearcoatRoughnessTextureIndex, gpuMaterial.clearcoatNormalTextureIndex,
                                                gpuMaterial.sheenColorTextureIndex, gpuMaterial.sheenRoughnessTextureIndex, gpuMaterial.specularColorTextureIndex,
                                                gpuMaterial.specularStrengthTextureIndex, gpuMaterial.iridescenceTextureIndex,
                                                gpuMaterial.iridescenceThicknessTextureIndex, gpuMaterial.anisotropyTextureIndex };
                const int lobeSets[10] = { gpuMaterial.clearcoatTextureSet, gpuMaterial.clearcoatRoughnessTextureSet, gpuMaterial.clearcoatNormalTextureSet,
                                           gpuMaterial.sheenColorTextureSet, gpuMaterial.sheenRoughnessTextureSet, gpuMaterial.specularColorTextureSet,
                                           gpuMaterial.specularStrengthTextureSet, gpuMaterial.iridescenceTextureSet,
                                           gpuMaterial.iridescenceThicknessTextureSet, gpuMaterial.anisotropyTextureSet };
                const float lodScale = exp2(-ubo.textureLodBias); // the gradients before the LOD bias (as the base textures report)
                for (uint t = 0; t < 10; ++t)
                {
                    reportMipFeedback(ubo, lobeTextures[t], material_texture_uv(gpuMaterial, lobeSets[t], coords.uv[0], coords.uv[1]),
                                      material_texture_uv_delta(gpuMaterial, lobeSets[t], coords.ddx[0], coords.ddx[1]) * lodScale,
                                      material_texture_uv_delta(gpuMaterial, lobeSets[t], coords.ddy[0], coords.ddy[1]) * lodScale);
                }
            }
        }

        // 4. OCCLUSION
        float occlusion = 1.0;
        if (instance.occlusionTextureIndex != 0xFFFFFFFF)
        {
            float2 occUV = instance_texture_uv(instance, instance.occlusionTextureSet, uv0, uv1);
            float2 ddx_occ = instance_texture_uv_delta(instance, instance.occlusionTextureSet, ddx_uv0, ddx_uv1);
            float2 ddy_occ = instance_texture_uv_delta(instance, instance.occlusionTextureSet, ddy_uv0, ddy_uv1);
            occlusion = 1.0 + instance.occlusionStrength *
                        (SampleMaterialTextureGrad(ubo, instance.occlusionTextureIndex, samp, occUV, ddx_occ, ddy_occ, allowVirtualTextures).r - 1.0);
        }
        occlusion *= vertexOcclusion;

        // 5. EMISSION
        float3 emission = instance.emissiveFactor * instance.emissiveStrength;
        if (instance.emissiveTextureIndex != 0xFFFFFFFF)
        {
            float2 emUV = instance_texture_uv(instance, instance.emissiveTextureSet, uv0, uv1);
            float2 ddx_em = instance_texture_uv_delta(instance, instance.emissiveTextureSet, ddx_uv0, ddx_uv1);
            float2 ddy_em = instance_texture_uv_delta(instance, instance.emissiveTextureSet, ddy_uv0, ddy_uv1);
            emission *= SampleMaterialTextureGrad(ubo, instance.emissiveTextureIndex, samp, emUV, ddx_em, ddy_em, allowVirtualTextures).rgb;
        }

        // 5b. SUBSURFACE COLOR (step R1) & AO LIGHT AFFECT (step R2): overridable by the material graph.
        float aoLightAffect = 0.0;
        float3 subsurfaceColor = gpuMaterial.subsurfaceColor;
        if (allowExtendedShading && instance.shadingModel == ShadingModelSubsurface && gpuMaterial.subsurfaceColorTextureIndex != 0xFFFFFFFF)
        {
            float2 sssUV = material_texture_uv(gpuMaterial, gpuMaterial.subsurfaceColorTextureSet, uv0, uv1);
            float2 ddx_sss = material_texture_uv_delta(gpuMaterial, gpuMaterial.subsurfaceColorTextureSet, ddx_uv0, ddx_uv1);
            float2 ddy_sss = material_texture_uv_delta(gpuMaterial, gpuMaterial.subsurfaceColorTextureSet, ddy_uv0, ddy_uv1);
            subsurfaceColor *= SampleMaterialTextureGrad(ubo, gpuMaterial.subsurfaceColorTextureIndex, samp, sssUV, ddx_sss, ddy_sss, allowVirtualTextures).rgb;
        }

#ifdef NOX_MATERIAL_GRAPH
        // 6. THE MATERIAL GRAPH (MaterialGraph.slang; this file compiled with the project's graphs, Renderer::createMaterialGraphPipelines):
        // the Material Output pins the graph connects replace the values above, the others stay the material's own.
        if (gpuMaterial.graphSlot != 0xFFFFFFFFu)
        {
            const float unbiased = exp2(-ubo.textureLodBias); // (the graph's Texture Samples apply the LOD bias themselves)
            MaterialGraphInputs graphIn = (MaterialGraphInputs)0;
            graphIn.uv0 = uv0;
            graphIn.uv0Dx = ddx_uv0 * unbiased;
            graphIn.uv0Dy = ddy_uv0 * unbiased;
            graphIn.uv1 = uv1;
            graphIn.uv1Dx = ddx_uv1 * unbiased;
            graphIn.uv1Dy = ddy_uv1 * unbiased;
            graphIn.position = worldPos + ubo.renderOrigin;
            graphIn.positionDx = ddx_pos;
            graphIn.positionDy = ddy_pos;
            graphIn.normal = backFace ? -geomNormal : geomNormal;
            graphIn.localPosition = v0.pos * w0 + v1.pos * w1 + v2.pos * w2; // (before skinning and morphs: the mesh's own vertices)
            graphIn.localPositionDx = v0.pos * dbary_dx.x + v1.pos * dbary_dx.y + v2.pos * dbary_dx.z;
            graphIn.localPositionDy = v0.pos * dbary_dy.x + v1.pos * dbary_dy.y + v2.pos * dbary_dy.z;
            graphIn.tangent = float4(rawGeomTangent, tangentHandedness);
            graphIn.objectToWorld = instance.modelMatrix;
            graphIn.objectNormalMatrix = instance.normalMatrix;
            graphIn.objectBoundsMin = instance.boundsMin;
            graphIn.objectBoundsMax = instance.boundsMax;
            graphIn.vertexColor = float4(1.0);
            const float4 vc0 = loadMeshVertexColor(ubo, meshlet.globalVertexOffset + vIdx0, instance.vertexColors);
            const float4 vc1 = loadMeshVertexColor(ubo, meshlet.globalVertexOffset + vIdx1, instance.vertexColors);
            const float4 vc2 = loadMeshVertexColor(ubo, meshlet.globalVertexOffset + vIdx2, instance.vertexColors);
            if (instance.vertexColors != 0)
                graphIn.vertexColor = vc0 * w0 + vc1 * w1 + vc2 * w2;
            if (material_graph_has_vertex_outputs(gpuMaterial))
            {
                const float3 wn0 = mul((float3x3)instance.normalMatrix, localNorm0);
                const float3 wn1 = mul((float3x3)instance.normalMatrix, localNorm1);
                const float3 wn2 = mul((float3x3)instance.normalMatrix, localNorm2);
                const float4 wt0 = float4(mul((float3x3)instance.modelMatrix, localTangent0.xyz), localTangent0.w);
                const float4 wt1 = float4(mul((float3x3)instance.modelMatrix, localTangent1.xyz), localTangent1.w);
                const float4 wt2 = float4(mul((float3x3)instance.modelMatrix, localTangent2.xyz), localTangent2.w);
                const MaterialGraphVertexOutputs vo0 = material_graph_eval_vertex(gpuMaterial, worldPos0.xyz, wn0, v0.uv0, v0.uv1, vc0, ubo.timeSeconds, ubo, v0.pos, wt0, instance.modelMatrix, instance.normalMatrix, instance.boundsMin, instance.boundsMax);
                const MaterialGraphVertexOutputs vo1 = material_graph_eval_vertex(gpuMaterial, worldPos1.xyz, wn1, v1.uv0, v1.uv1, vc1, ubo.timeSeconds, ubo, v1.pos, wt1, instance.modelMatrix, instance.normalMatrix, instance.boundsMin, instance.boundsMax);
                const MaterialGraphVertexOutputs vo2 = material_graph_eval_vertex(gpuMaterial, worldPos2.xyz, wn2, v2.uv0, v2.uv1, vc2, ubo.timeSeconds, ubo, v2.pos, wt2, instance.modelMatrix, instance.normalMatrix, instance.boundsMin, instance.boundsMax);
                if ((gpuMaterial.graphOutputs & MaterialGraphOutputVertexNormal) != 0u)
                {
                    const float3 vn = vo0.normal * w0 + vo1.normal * w1 + vo2.normal * w2;
                    if (dot(vn, vn) > 1e-12)
                    {
                        geomNormal = normalize(vn);
                        graphIn.normal = backFace ? -geomNormal : geomNormal;
                        finalNormal = graphIn.normal;
                    }
                }
                if ((gpuMaterial.graphOutputs & MaterialGraphOutputVertexColor) != 0u)
                {
                    graphIn.vertexColor = vo0.color * w0 + vo1.color * w1 + vo2.color * w2;
                    if ((gpuMaterial.graphOutputs & MaterialGraphOutputBaseColor) == 0u)
                        baseColor.rgb = saturate(baseColor.rgb * graphIn.vertexColor.rgb);
                }
                if ((gpuMaterial.graphOutputs & MaterialGraphOutputVertexInterpolators) != 0u)
                {
                    [unroll]
                    for (uint k = 0u; k < 4u; ++k)
                    {
                        graphIn.vertexInterp[k] = vo0.interp[k] * w0 + vo1.interp[k] * w1 + vo2.interp[k] * w2;
                        graphIn.vertexInterpDx[k] = (vo0.interp[k] * dbary_dx.x + vo1.interp[k] * dbary_dx.y + vo2.interp[k] * dbary_dx.z) * unbiased;
                        graphIn.vertexInterpDy[k] = (vo0.interp[k] * dbary_dy.x + vo1.interp[k] * dbary_dy.y + vo2.interp[k] * dbary_dy.z) * unbiased;
                    }
                }
            }
            graphIn.view = -viewDir;
            graphIn.pixelNormal = finalNormal;
            graphIn.pixelDepth = abs(mul(ubo.view, float4(worldPos, 1.0)).z);
            graphIn.sceneDepth = graphIn.pixelDepth;
            graphIn.screenUV = uvScreen;
            graphIn.screenUVDx = float2(invViewport.x, 0.0);
            graphIn.screenUVDy = float2(0.0, invViewport.y);
            graphIn.time = ubo.timeSeconds;
            graphIn.cameraPosition = ubo.cameraWorldPos.xyz + ubo.renderOrigin;
            graphIn.material = gpuMaterial;
            graphIn.mipFeedback = reportMips;
            graphIn.ubo = ubo;
            MaterialGraphOutputs graphOut = (MaterialGraphOutputs)0;
            graphOut.baseColor = baseColor.rgb;
            graphOut.metallic = metallic;
            graphOut.roughness = roughness;
            graphOut.normal = float3(0.0, 0.0, 1.0);
            graphOut.emissive = emission;
            graphOut.occlusion = occlusion;
            graphOut.opacity = baseColor.a;
            graphOut.specular = 1.0;
            graphOut.specularColor = float3(1.0);
            graphOut.clearCoatNormal = float3(0.0, 0.0, 1.0);
            graphOut.anisotropyDirection = float2(1.0, 0.0);
            graphOut.ior = gpuMaterial.ior > 0.0 ? gpuMaterial.ior : 1.5;
            graphOut.attenuationColor = float3(1.0);
            graphOut.subsurfaceColor = subsurfaceColor;
            material_graph_surface(gpuMaterial.graphSlot, graphIn, graphOut);
            const uint outputs = gpuMaterial.graphOutputs;
            const uint outputs2 = gpuMaterial.graphOutputs2;
            if ((outputs & MaterialGraphOutputBaseColor) != 0u)
                baseColor.rgb = saturate(graphOut.baseColor);
            if ((outputs & MaterialGraphOutputMetallic) != 0u)
                metallic = saturate(graphOut.metallic);
            if ((outputs & MaterialGraphOutputRoughness) != 0u)
            {
                roughness = saturate(graphOut.roughness);
                mapped = (MappedNormal)0; // (the graph's own word)
            }
            if ((outputs & MaterialGraphOutputNormal) != 0u)
            {
                // The graph's normal on the side seen (as the normal map's: flipping all three tangent axes for a back face).
                finalNormal = material_graph_world_normal(graphOut.normal, geomNormal, rawGeomTangent, tangentHandedness);
                rawNormalTex = graphOut.normal * 0.5 + 0.5;
                if (backFace)
                    finalNormal = -finalNormal;
            }
            if ((outputs & MaterialGraphOutputEmissive) != 0u)
                emission = max(graphOut.emissive, float3(0.0));
            if ((outputs & MaterialGraphOutputOcclusion) != 0u)
                occlusion = saturate(graphOut.occlusion);
            if ((outputs2 & MaterialGraphOutput2SubsurfaceColor) != 0u)
                subsurfaceColor = saturate(graphOut.subsurfaceColor);
            if ((outputs2 & MaterialGraphOutput2AOLightAffect) != 0u)
                aoLightAffect = saturate(graphOut.aoLightAffect);
            if (allowExtendedShading && instance.shadingModel == ShadingModelDefaultLit)
                material_graph_apply_lobes(outputs, graphOut, gpuMaterial, geomNormal, rawGeomTangent, tangentHandedness, backFace, -viewDir,
                                           lobes, anisotropicT, diffuseTransmission);
        }
#endif

        // Output to MRT
        output.albedo   = float4(baseColor.rgb, occlusion);
        // Debug view 20: the base color texture's mip residency against what this pixel needs.
        if (pushConstant.debugMode == 20)
        {
            output.albedo.rgb = instance.baseColorTextureIndex != 0xFFFFFFFF
                ? mipStreamingDebugColor(relativeMipLod(ubo, instance.baseColorTextureIndex, ddx_bc, ddy_bc), baseColor.rgb)
                : float3(0.3, 0.3, 0.3);
        }
        // Debug view 21: the cluster's LOD level (original geometry green, then yellow, orange, red, magenta, blue).
        if (pushConstant.debugMode == 21)
        {
            MeshletBounds bounds = BufferRef<MeshletBounds>(ubo.geometryMeshletBoundsReference)[instance.boundsOffset + (meshletID - instance.drawsOffset)];
            const float3 levelColors[6] = { float3(0.2, 0.85, 0.2), float3(0.95, 0.9, 0.2), float3(1.0, 0.55, 0.1),
                                            float3(0.95, 0.15, 0.1), float3(0.85, 0.2, 0.85), float3(0.25, 0.35, 1.0) };
            output.albedo.rgb = levelColors[min(bounds.lodLevel, 5u)] * (0.35 + 0.65 * dot(baseColor.rgb, float3(0.2126, 0.7152, 0.0722)));
        }
        // Debug view 23: geometry streaming (§5.7.2) -- the page the drawn cluster comes from: gray a mesh that does not stream, blue a
        // root page (always resident), green a streamed page, brighter the finer its clusters (cyan: the original geometry).
        if (pushConstant.debugMode == 23)
        {
            const float luminance = 0.35 + 0.65 * dot(baseColor.rgb, float3(0.2126, 0.7152, 0.0722));
            float3 color = float3(0.45, 0.45, 0.45);
            if (instance.pageOffset != NoGeometryRange)
            {
                MeshletBounds bounds = BufferRef<MeshletBounds>(ubo.geometryMeshletBoundsReference)[instance.boundsOffset + (meshletID - instance.drawsOffset)];
                GpuGeometryPage page = RWBufferRef<GpuGeometryPage>(ubo.geometryPagesReference)[instance.pageOffset + bounds.page];
                if (page.lodError >= ClusterTerminalError)
                    color = float3(0.2, 0.35, 1.0);
                else
                    color = bounds.lodLevel == 0 ? float3(0.1, 0.95, 0.85) : float3(0.15, 0.4, 0.1) + float3(0.0, 0.5, 0.0) / float(bounds.lodLevel);
            }
            output.albedo.rgb = color * luminance;
        }
        output.normal   = (pushConstant.debugMode == 2) ? float4(rawNormalTex, roughness) : float4(finalNormal, roughness);

        // The lobe bits and the shading model (gbuffer_unlit / gbuffer_toon): which lobe targets hold data for this pixel.
        output.material = float4(roughness, metallic, gbuffer_encode_flags(lobes.flags, instance.shadingModel),
                                 gbuffer_encode_back_light(instance.doubleSided != 0, diffuseTransmission));

        // The coat is over the emission too: what it reflects of the view does not come from below (the spec's coated_emission).
        if (allowExtendedShading && lobes.coat > 0.0)
            emission *= 1.0 - lobes.coat * (0.04 + 0.96 * pow(1.0 - saturate(dot(lobes.coatNormal, -viewDir)), 5.0));
        output.emission = float4(emission, aoLightAffect);
        output.entityID = instance.entityID;

        // The anisotropy direction as an angle against the stored normal's basis (the reader rebuilds the same basis from it).
        if (allowExtendedShading && lobes.anisotropy > 0.0)
        {
            const float3 storedNormal = gbuffer_stored_normal(finalNormal);
            float3 t0, b0;
            gbuffer_normal_basis(storedNormal, t0, b0);
            const float3 t = anisotropicT - storedNormal * dot(storedNormal, anisotropicT);
            lobes.anisotropyAngle = atan2(dot(t, b0), dot(t, t0));
        }
        // A toon pixel's lobe target carries its toon settings instead (it has no lobes; DeferredLighting reads them by the toon bit), a
        // Custom Lit pixel which Material Shader lights it, its material and its UV (the Custom Lit pass reads them: CustomLit.slang).
        if (allowExtendedShading && instance.shadingModel == ShadingModelToon)
            output.lobes = gbuffer_encode_toon(toon_settings(gpuMaterial));
        else if (instance.shadingModel == ShadingModelCustomLit)
            output.lobes = gbuffer_encode_custom_lit(gpuMaterial.customLitSlot, instances.instances[instanceSlot].materialIndex, uv0,
                                                     max(length(ddx_uv0), length(ddy_uv0)));
        else if (allowExtendedShading && instance.shadingModel == ShadingModelSubsurface)
        {
            SubsurfaceSettings sss;
            sss.color = saturate(subsurfaceColor);
            sss.opacity = saturate(gpuMaterial.subsurfaceOpacity);
            sss.radius = clamp(gpuMaterial.subsurfaceRadius, 0.0, 2.0);
            output.lobes = gbuffer_encode_subsurface(sss);
        }
        else
            output.lobes = gbuffer_encode_lobes(lobes);
        output.specular = gbuffer_encode_specular(lobes);

        output.velocity = float2(0.0, 0.0);
        if (writeVelocity)
        {
            // --- Screen-Space Motion Vector (Jitter-Free) ---
            float4 currClip = mul(ubo.nonJitteredProj, mul(ubo.view, float4(worldPos, 1.0)));
            float4 prevClip = mul(ubo.prevProj, mul(ubo.prevView, float4(previousWorldPos, 1.0)));

            float2 currNDC = currClip.xy / currClip.w;
            float2 prevNDC = prevClip.xy / prevClip.w;

            // NVIDIA Streamline / DLSS standard: delta in UV space [0, 1]
            output.velocity = (prevNDC - currNDC) * float2(0.5, -0.5);
        }

        return output;
    }

    // One draw's pixels, the other's left alone (the background is the plain draw's: its motion vectors). Here and not in evaluateGBuffer:
    // the compute entry point cannot have a discard in its code.
    GBufferOutput resolve_pixels(MSOutput input, PushConstantVisibilityDebug pushConstant, bool writeVelocity, bool allowVirtualTextures, uint pixels)
    {
        UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
        Texture2D<uint4> visTex = Texture2D<uint4>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.visibilityTextureIndex, 0));
        const uint visibilityID = visTex.Load(int3(int2(input.pos.xy), 0)).x;
        // (not evaluated for the other draw's pixels: a voxel's ID read as an instance's lies far outside the buffer -- a lost device)
        const bool mine = (visibilityID == 0u || resolve_plain(ubo, visibilityID)) == (pixels == ResolvePlain);
        GBufferOutput output = {};
        MappedNormal mapped = (MappedNormal)0;
        if (mine)
            output = evaluateGBuffer(input, pushConstant, writeVelocity, allowVirtualTextures, pixels, mapped);

        // Specular anti-aliasing (specular_aa_roughness): how much the mapped normal turns from this pixel to the next one -- grooves finer
        // than a pixel make a highlight no pixel can hold (AnisotropyRotationTest's groove map sparkled under TAA and DLSS). The next pixel
        // of the 2 x 2 has read the map already (Unreal takes its normal's derivatives the same way); it counts only where its UV lies
        // one of this surface's own steps away: not across a silhouette or a seam. Before the discard: derivatives need the whole 2 x 2.
        const float2 quadDx = ddx_fine(mapped.uv) - mapped.uvDx;
        const float2 quadDy = ddy_fine(mapped.uv) - mapped.uvDy;
        float3 normalDx = ddx_fine(mapped.normal);
        float3 normalDy = ddy_fine(mapped.normal);
        if (dot(quadDx, quadDx) > 0.25 * dot(mapped.uvDx, mapped.uvDx))
            normalDx = float3(0.0);
        if (dot(quadDy, quadDy) > 0.25 * dot(mapped.uvDy, mapped.uvDy))
            normalDy = float3(0.0);
        if (!mine)
            discard;
        if (any(mapped.normal != 0.0))
            output.normal.a = output.material.r = specular_aa_roughness(output.material.r, normalDx, normalDy);
        return output;
    }

    GBufferOutputNoVelocity without_velocity(GBufferOutput full)
    {
        GBufferOutputNoVelocity output;
        output.albedo = full.albedo;
        output.normal = full.normal;
        output.material = full.material;
        output.emission = full.emission;
        output.entityID = full.entityID;
        output.lobes = full.lobes;
        output.specular = full.specular;
        return output;
    }

    // The entry points (Renderer::gbufferPipelineDesc): plain or rest, with or without motion vectors, with or without virtual textures.
#ifndef NOX_MATERIAL_GRAPH // (a graph's pixels are never plain)
    [shader("fragment")]
    GBufferOutput fragMainPlain(MSOutput input, uniform PushConstantVisibilityDebug pushConstant)
    {
        return resolve_pixels(input, pushConstant, true, true, ResolvePlain);
    }

    [shader("fragment")]
    GBufferOutput fragMainPlainNoVT(MSOutput input, uniform PushConstantVisibilityDebug pushConstant)
    {
        return resolve_pixels(input, pushConstant, true, false, ResolvePlain);
    }

    [shader("fragment")]
    GBufferOutputNoVelocity fragMainPlainNoVelocity(MSOutput input, uniform PushConstantVisibilityDebug pushConstant)
    {
        return without_velocity(resolve_pixels(input, pushConstant, false, true, ResolvePlain));
    }

    [shader("fragment")]
    GBufferOutputNoVelocity fragMainPlainNoVelocityNoVT(MSOutput input, uniform PushConstantVisibilityDebug pushConstant)
    {
        return without_velocity(resolve_pixels(input, pushConstant, false, false, ResolvePlain));
    }
#endif

    [shader("fragment")]
    GBufferOutput fragMainRest(MSOutput input, uniform PushConstantVisibilityDebug pushConstant)
    {
        return resolve_pixels(input, pushConstant, true, true, ResolveRest);
    }

    [shader("fragment")]
    GBufferOutput fragMainRestNoVT(MSOutput input, uniform PushConstantVisibilityDebug pushConstant)
    {
        return resolve_pixels(input, pushConstant, true, false, ResolveRest);
    }

    [shader("fragment")]
    GBufferOutputNoVelocity fragMainRestNoVelocity(MSOutput input, uniform PushConstantVisibilityDebug pushConstant)
    {
        return without_velocity(resolve_pixels(input, pushConstant, false, true, ResolveRest));
    }

    [shader("fragment")]
    GBufferOutputNoVelocity fragMainRestNoVelocityNoVT(MSOutput input, uniform PushConstantVisibilityDebug pushConstant)
    {
        return without_velocity(resolve_pixels(input, pushConstant, false, false, ResolveRest));
    }

    // Texture streaming (MipFeedback.slang): one thread for each 8x8 block of the screen, at the pixel of it whose turn it is.
    [shader("compute")]
    [numthreads(8, 8, 1)]
    void mipFeedbackMain(uint3 threadID : SV_DispatchThreadID, uniform PushConstantVisibilityDebug pushConstant)
    {
        UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
        const uint2 pixel = threadID.xy * 8u + mipFeedbackPixelOffset(ubo.mipFeedbackFrame);
        if (ubo.mipFeedbackReference == 0 || any(float2(pixel) >= pushConstant.viewportSize))
            return;
        Texture2D<uint4> visTex = Texture2D<uint4>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.visibilityTextureIndex, 0));
        if (visTex.Load(int3(int2(pixel), 0)).x == 0u) // (background)
            return;
        MSOutput input;
        input.pos = float4(float2(pixel) + 0.5, 0.0, 1.0);
        input.uv = input.pos.xy / pushConstant.viewportSize;
        MappedNormal mapped;
        evaluateGBuffer(input, pushConstant, false, true, ResolveAll, mapped, true);
    }
