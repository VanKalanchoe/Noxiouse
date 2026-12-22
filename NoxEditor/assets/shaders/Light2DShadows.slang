// How far each 2D light that casts shadows sees (Renderer2D::DispatchShadows): a row of SHADOW2D_TEXELS distances per light, one per
// direction around it (point, spot) or per step across it (directional: the coordinate along the light where it is blocked first).
// One dispatch, a workgroup per 64 texels of a row; the CPU has sorted out which segments can reach which light.
#include "shaderIO.h"

float cross2(float2 a, float2 b) { return a.x * b.y - a.y * b.x; }

[shader("compute")]
[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID, uniform PushConstantShadow2D pushConstant)
{
    const GpuShadow2D row = BufferRef<GpuShadow2D>(pushConstant.rowsReference)[id.y];
    BufferRef<float4> segments = BufferRef<float4>(pushConstant.segmentsReference);
    const float at = (float(id.x) + 0.5) / float(SHADOW2D_TEXELS);
    float nearest = 1e30;
    if (row.directional != 0)
    {
        const float2 across = float2(-row.direction.y, row.direction.x);
        const float s = row.position.x + at * row.position.y;
        for (uint i = 0; i < row.segmentCount; i++)
        {
            const float4 segment = segments[row.firstSegment + i];
            const float a = dot(segment.xy, across), b = dot(segment.zw, across);
            if (s < min(a, b) || s > max(a, b))
                continue;
            const float da = dot(segment.xy, row.direction), db = dot(segment.zw, row.direction);
            nearest = min(nearest, abs(b - a) > 1e-6 ? lerp(da, db, (s - a) / (b - a)) : min(da, db));
        }
    }
    else
    {
        const float angle = (at - 0.5) * 6.28318530718;
        const float2 ray = float2(cos(angle), sin(angle));
        for (uint i = 0; i < row.segmentCount; i++)
        {
            const float4 segment = segments[row.firstSegment + i];
            const float2 a = segment.xy - row.position, edge = segment.zw - segment.xy;
            const float across = cross2(ray, edge);
            if (abs(across) < 1e-9)
                continue; // along the ray: its neighbours in the outline block it
            const float t = cross2(a, edge) / across;
            const float u = cross2(a, ray) / across;
            if (t >= 0.0 && u >= -1e-4 && u <= 1.0001)
                nearest = min(nearest, t);
        }
    }
    RWBufferRef<float>(pushConstant.shadowsReference).Store(id.y * SHADOW2D_TEXELS + id.x, nearest);
}
