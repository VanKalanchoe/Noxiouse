 #include "shaderIO.h"
    #include "Math.slang"
    #include "HeightFog.slang"
    #include "OITShared.slang"

    // Matches the exact vertex output from meshMain in Meshlet.slang
    struct VSOutput
    {
        float4 pos : SV_Position;
        float3 worldPos : TEXCOORD0;
        float3 normal : TEXCOORD1;
        float2 uv0 : TEXCOORD2;
        float2 uv1 : TEXCOORD3;
        float4 color : TEXCOORD4; // vertex color (Material_PBR_Mesh.slang's meshMain)
        nointerpolation uint drawID : TEXCOORD5;
        nointerpolation int entityID : TEXCOORD6;
        float4 tangent : TEXCOORD7; // Material_PBR_Mesh.slang's output, unused here
    };

    struct FSOutput
    {
        float4 color : SV_TARGET0;
        int entityID : SV_TARGET1;
    };

    struct FSOutputOIT
    {
        float4 accum : SV_TARGET0;
        float4 reveal : SV_TARGET1;
        int entityID : SV_TARGET2;
    };

    FSOutput shadeUnlit(VSOutput vertIn, PushConstantMeshlets pushConstant);

    [shader("fragment")]
    FSOutput fragMain(VSOutput vertIn, uniform PushConstantMeshlets pushConstant)
    {
        return shadeUnlit(vertIn, pushConstant);
    }

    // Order-independent transparency (Renderer::setOITEnabled): a transparent unlit surface into the weighted blended targets.
    [shader("fragment")]
    FSOutputOIT fragMainOIT(VSOutput vertIn, uniform PushConstantMeshlets pushConstant)
    {
        const FSOutput shaded = shadeUnlit(vertIn, pushConstant);
        UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
        // An unlit surface lets nothing through but its uncovered share.
        const OITOutput oit = oit_output(ubo, shaded.color.rgb, float3(1.0 - saturate(shaded.color.a)), vertIn.worldPos, vertIn.pos.xy);
        FSOutputOIT output;
        output.accum = oit.accum;
        output.reveal = oit.reveal;
        output.entityID = shaded.entityID;
        return output;
    }

    // AVBOIT's prepasses (Renderer::addAVBOITPasses), at the transmittance volume's resolution (OITShared.slang).
    [shader("fragment")]
    void fragMainAVBOITOccupancy(VSOutput vertIn, uniform PushConstantMeshlets pushConstant)
    {
        UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
        if (avboit_in_front_of_scene(ubo, vertIn.pos.xy, vertIn.pos.z))
            avboit_mark_occupied(ubo, length(vertIn.worldPos - ubo.cameraWorldPos.xyz));
    }

    [shader("fragment")]
    void fragMainAVBOITSplat(VSOutput vertIn, uniform PushConstantMeshlets pushConstant)
    {
        UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
        if (!avboit_in_front_of_scene(ubo, vertIn.pos.xy, vertIn.pos.z))
            return;
        const FSOutput shaded = shadeUnlit(vertIn, pushConstant);
        avboit_splat(ubo, uint2(vertIn.pos.xy), length(vertIn.worldPos - ubo.cameraWorldPos.xyz), float3(1.0 - saturate(shaded.color.a)));
    }

    FSOutput shadeUnlit(VSOutput vertIn, PushConstantMeshlets pushConstant)
    {
        FSOutput output;

        UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
        SceneInstances instances = SceneInstances(ubo);
        InstanceData instance = instances[vertIn.drawID];

        SamplerState sampLinearHandle = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_REPEAT, 0));

        float4 baseColor;

        // 1. Fetch Base Color (matches Sascha material_unlit.frag lines 76-80)
        if (instance.baseColorTextureIndex != 0xFFFFFFFF)
        {
            baseColor = SampleMaterialTexture(ubo, instance.baseColorTextureIndex, sampLinearHandle, instance_texture_uv(instance, instance.baseColorTextureSet, vertIn.uv0, vertIn.uv1)) * instance.baseColorFactor;
        }
        else
        {
            baseColor = instance.baseColorFactor;
        }
        // An asset preview's "Cluster LOD Level" (LOD_SHOW_LEVELS): the level's colour (meshMain passes it as the vertex colour) over the
        // base colour's brightness, as the G-buffer's debug view 21; no fog.
        if ((ubo.lodFullDetail & LOD_SHOW_LEVELS) != 0)
        {
            output.color = float4(vertIn.color.rgb * (0.35 + 0.65 * dot(baseColor.rgb, float3(0.2126, 0.7152, 0.0722))), 1.0);
            output.entityID = vertIn.entityID;
            return output;
        }
        baseColor *= vertIn.color; // glTF COLOR_0 (white without)

        // The fog in front of it (aerial perspective, height fog). Blended (alpha mode 2: the transparent pass, premultiplied):
        // its color by its alpha, and the fog's scattered light only where it covers what is behind (already fogged).
        const float4 fog = sceneFogTerms(ubo, vertIn.worldPos);
        const float cover = instance.alphaMode == 2 ? baseColor.a : 1.0;
        output.color = float4((baseColor.rgb * fog.a + fog.rgb) * cover, baseColor.a);
        output.entityID = vertIn.entityID;
        return output;
    }