#include "shaderIO.h"

// Analytic anti-aliased infinite editor grid (UE5 / Blender style):
// Single double-sided ground quad (4 triangles) with screen-space derivative (fwidth) anti-aliased
// nested metric grid lines. All 3 levels continuously morph (super -> major -> minor -> 0) as
// pushConstant.decimals goes 0 -> 1, guaranteeing zero popping or flickering when moving the camera.

struct GridPayLoad
{
    uint unused;
};
groupshared GridPayLoad dummyPayLoad;

[shader("task")]
[numthreads(1, 1, 1)]
void taskMain(uniform PushConstantGrid pushConstant)
{
    DispatchMesh(1, 1, 1, dummyPayLoad);
}

struct VSOutput
{
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
};

float3 planePoint(int c, float u, float v, float height)
{
    float3 pt = float3(0.0, 0.0, 0.0);
    pt[c] = height;
    pt[(c + 1) % 3] = u;
    pt[(c + 2) % 3] = v;
    return pt;
}

// GridMesh renders into NRI_FORMAT_SURFACE (sRGB hardware-encoded): convert authored sRGB colors to linear.
float3 srgbToLinear(float3 c)
{
    return pow(max(c, float3(0.0)), float3(2.2));
}

float3 axisColor(int axis)
{
    if (axis == 0)
        return srgbToLinear(float3(0.58, 0.22, 0.22)); // X: UE5 muted dark red
    if (axis == 1)
        return srgbToLinear(float3(0.22, 0.56, 0.22)); // Y: UE5 muted dark green
    return srgbToLinear(float3(0.22, 0.38, 0.62));     // Z: UE5 muted dark blue
}

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(1, 1, 1)]
void meshMain
(
    in payload GridPayLoad _payload,
    out indices uint3 tris[4], out vertices VSOutput vertices[4],
    uint3 DispatchThreadID : SV_DispatchThreadID,
    uniform PushConstantGrid pushConstant
)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const int c = pushConstant.planeAxis;
    const float extent = max(pushConstant.gridFadeSize * 2.5, pushConstant.smallStep * float(pushConstant.gridSize));

    const float u0 = pushConstant.centerA - extent;
    const float u1 = pushConstant.centerA + extent;
    const float v0 = pushConstant.centerB - extent;
    const float v1 = pushConstant.centerB + extent;

    float3 corners[4];
    corners[0] = planePoint(c, u0, v0, pushConstant.originC);
    corners[1] = planePoint(c, u1, v0, pushConstant.originC);
    corners[2] = planePoint(c, u1, v1, pushConstant.originC);
    corners[3] = planePoint(c, u0, v1, pushConstant.originC);

    SetMeshOutputCounts(4, 4);
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        vertices[i].pos = mul(ubo.nonJitteredProj, mul(ubo.view, float4(corners[i], 1.0)));
        vertices[i].world = corners[i];
    }

    // Double-sided quad so the grid renders identically from above/below and in all ortho views.
    tris[0] = uint3(0, 1, 2);
    tris[1] = uint3(0, 2, 3);
    tris[2] = uint3(0, 2, 1);
    tris[3] = uint3(0, 3, 2);
}

// Evaluates a razor-sharp, screen-space anti-aliased grid at `spacing` world units.
float evalGridLevel(float2 coord, float spacing, float lineWidthPx)
{
    const float2 p = coord / spacing;
    const float2 deriv = max(fwidth(p), float2(1e-6, 1e-6));
    const float2 distPx = abs(frac(p - 0.5) - 0.5) / deriv;
    const float d = min(distPx.x, distPx.y);
    const float halfW = lineWidthPx * 0.5;
    const float lineMask = 1.0 - smoothstep(max(halfW - 0.55, 0.0), halfW + 0.55, d);

    // Smoothly fade out before cells collapse below ~3 screen pixels (eliminates distant moire).
    const float minCellPx = 1.0 / max(deriv.x, deriv.y);
    const float moireFade = smoothstep(2.5, 6.5, minCellPx);
    return lineMask * moireFade;
}

float evalAxisLine(float distWorld, float lineWidthPx)
{
    const float deriv = max(fwidth(distWorld), 1e-6);
    const float distPx = abs(distWorld) / deriv;
    const float halfW = lineWidthPx * 0.5;
    return 1.0 - smoothstep(max(halfW - 0.55, 0.0), halfW + 0.55, distPx);
}

struct FSOutput
{
    float4 color : SV_TARGET0;
    int entityID : SV_TARGET1;
};

[shader("fragment")]
FSOutput fragMain(VSOutput vertIn, uniform PushConstantGrid pushConstant)
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const float3 camera = ubo.cameraWorldPos.xyz;
    const int c = pushConstant.planeAxis;
    const int axisA = (c + 1) % 3;
    const int axisB = (c + 2) % 3;

    // Exact world-plane coordinates relative to the true world origin.
    const float2 coord = float2(vertIn.world[axisA] - pushConstant.originA,
                                vertIn.world[axisB] - pushConstant.originB);

    const float t = saturate(pushConstant.decimals);
    const float stepMinor = pushConstant.smallStep;
    const float stepMajor = stepMinor * float(pushConstant.steps);
    const float stepSuper = stepMajor * float(pushConstant.steps);

    // Continuous LOD morph across all 3 levels (at t=1: minor->0, major->minor, super->major):
    // True 1:1 UE5 LevelGrid feel: crisp ~1px lines with delicate opacity so it reads cleanly over bright
    // blue sky at all distances and stays subtle (never popping harshly) over coplanar Y=0 floors.
    // Continuous LOD morph across all 3 levels (at t=1: minor->0, major->minor, super->major):
    // True 1:1 UE 5.8 viewport grid: clearly visible 3-level hierarchy over the blue sky at all distances
    // (minor 1m, major 10m, super 100m), crisp ~1px anti-aliased lines, zero dashes or flicker.
    const float minorWidth = 1.00;
    const float majorWidth = lerp(1.20, minorWidth, t);
    const float superWidth = lerp(1.45, 1.20, t);

    const float minorAlpha = 0.28 * (1.0 - t);
    const float majorAlpha = lerp(0.48, 0.28, t);
    const float superAlpha = lerp(0.68, 0.48, t);

    const float minorMask = evalGridLevel(coord, stepMinor, minorWidth) * minorAlpha;
    const float majorMask = evalGridLevel(coord, stepMajor, majorWidth) * majorAlpha;
    const float superMask = evalGridLevel(coord, stepSuper, superWidth) * superAlpha;

    const float3 minorRgb = srgbToLinear(float3(0.16, 0.22, 0.30));
    const float3 majorRgb = srgbToLinear(lerp(float3(0.10, 0.15, 0.22), float3(0.16, 0.22, 0.30), t));
    const float3 superRgb = srgbToLinear(lerp(float3(0.06, 0.09, 0.14), float3(0.10, 0.15, 0.22), t));

    float alpha = 0.0;
    float3 rgb = minorRgb;

    if (minorMask > alpha)
    {
        alpha = minorMask;
        rgb = minorRgb;
    }
    if (majorMask > alpha)
    {
        alpha = majorMask;
        rgb = majorRgb;
    }
    if (superMask > alpha)
    {
        alpha = superMask;
        rgb = superRgb;
    }

    // Crisp anti-aliased origin axis lines (UE 5.8 muted dark-red/green/blue, clearly visible over sky without neon glare).
    const float axisAMask = evalAxisLine(coord.y, 1.30);
    const float axisBMask = evalAxisLine(coord.x, 1.30);
    if (axisAMask > 0.001 || axisBMask > 0.001)
    {
        if (axisAMask >= axisBMask)
        {
            rgb = lerp(rgb, axisColor(axisA), axisAMask);
            alpha = max(alpha, axisAMask * 0.72);
        }
        else
        {
            rgb = lerp(rgb, axisColor(axisB), axisBMask);
            alpha = max(alpha, axisBMask * 0.72);
        }
    }

    // Smooth grazing-angle & horizon distance fade.
    const float3 viewDir = normalize(camera - vertIn.world);
    const float angleFade = smoothstep(0.02, 0.14, abs(viewDir[c]));

    float3 cameraOnPlane = camera;
    cameraOnPlane[c] = pushConstant.originC;
    const float distFade = smoothstep(0.0, 0.35, 1.0 - distance(vertIn.world, cameraOnPlane) / max(pushConstant.gridFadeSize, 1.0));

    const float finalAlpha = alpha * angleFade * distFade;
    if (finalAlpha < 0.004)
        discard;

    FSOutput output;
    output.color = float4(rgb, finalAlpha);
    output.entityID = -1;
    return output;
}
