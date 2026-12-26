#include "shaderIO.h"
#include "VoxelCommon.slang"
#include "DDGICommon.slang" // (oct_encode: the probe capture's normals, as captureFragMain packs them)

// The voxel world's primary visibility (docs/plans/Voxel_Plan_2026-11.md §5, VX2; Renderer::addVoxelPasses in Passes/VoxelPasses.cpp). Voxel
// pixels go into the same visibility buffer and depth as meshes (VOXEL_VISIBILITY_TAG in .x), so the depth test orders meshes and voxels,
// the depth pyramid, the meshes' occlusion culling and every later pass see them, and the G-buffer resolve reads their material.
// Two candidates, measured against each other (Renderer Settings > Voxel Primary Visibility):
//   (a) Brick Boxes -- cullMain / cullLateMain / argsMain choose the surface bricks to draw (frustum, depth pyramid in two phases, the
//       near bricks apart); brickTaskMain / brickMeshMain draw their boxes; brickFragMain walks the 8^3 voxels from where the pixel's ray
//       enters the box and writes the first solid voxel with its exact depth (conservative: never nearer than the box).
//   (b) Compute Rays -- raysMain: one ray per pixel through the chunk grid, bricks and voxels, stopping at the meshes' depth;
//       compositeMain writes the hits into the visibility buffer and depth with the depth test.

// ---------------------------------------------------------------------------------------------------------------------------------
// (a) Culling
// ---------------------------------------------------------------------------------------------------------------------------------

// The box against the side planes (reverse-Z without a far plane, as InstanceCulling's IsInsideFrustum): outside when wholly behind one.
bool voxel_box_in_frustum(CullView view, float3 boxMin, float3 boxMax)
{
    for (uint i = 0; i < 4; i++)
    {
        const float4 plane = view.frustum.planes[i];
        const float3 positive = float3(plane.x >= 0.0 ? boxMax.x : boxMin.x, plane.y >= 0.0 ? boxMax.y : boxMin.y, plane.z >= 0.0 ? boxMax.z : boxMin.z);
        if (dot(plane.xyz, positive) + plane.w < 0.0)
            return false;
    }
    return true;
}

// In one of the rectangles of a shadow map that are drawn again (a cascade that scrolled; none given: anywhere).
bool voxel_box_in_shadow_rects(PushConstantVoxelCull pushConstant, float3 boxMin, float3 boxMax, float4x4 viewProj)
{
    if (pushConstant.shadowRectCount == 0u)
        return true;
    float2 ndcMin = float2(1e30), ndcMax = float2(-1e30);
    for (uint corner = 0; corner < 8; corner++)
    {
        const float3 p = float3((corner & 1) != 0 ? boxMax.x : boxMin.x, (corner & 2) != 0 ? boxMax.y : boxMin.y, (corner & 4) != 0 ? boxMax.z : boxMin.z);
        const float2 ndc = mul(viewProj, float4(p, 1.0)).xy; // (orthographic)
        ndcMin = min(ndcMin, ndc);
        ndcMax = max(ndcMax, ndc);
    }
    const float size = float(pushConstant.shadowResolution);
    const float2 first = float2(ndcMin.x * 0.5 + 0.5, 0.5 - ndcMax.y * 0.5) * size - 1.0, last = float2(ndcMax.x * 0.5 + 0.5, 0.5 - ndcMin.y * 0.5) * size + 1.0;
    for (uint i = 0; i < min(pushConstant.shadowRectCount, MaxShadowMapRects); i++)
    {
        const uint2 rect = pushConstant.shadowRects[i];
        if (last.x >= float(rect.x & 0xFFFFu) && last.y >= float(rect.x >> 16u) && first.x <= float(rect.y & 0xFFFFu) && first.y <= float(rect.y >> 16u))
            return true;
    }
    return false;
}

// Behind everything in its screen rectangle of the depth pyramid (InstanceCulling.slang IsOccluded, for a box in render space).
bool voxel_box_occluded(PushConstantVoxelCull pushConstant, float3 boxMin, float3 boxMax, float4x4 viewProj)
{
    if (pushConstant.hiZTextureIndex == 0xFFFFFFFF)
        return false;
    float3 ndcMin = float3(1e30), ndcMax = float3(-1e30);
    float nearest = 0.0;
    for (uint corner = 0; corner < 8; corner++)
    {
        const float3 p = float3((corner & 1) != 0 ? boxMax.x : boxMin.x, (corner & 2) != 0 ? boxMax.y : boxMin.y, (corner & 4) != 0 ? boxMax.z : boxMin.z);
        const float4 clip = mul(viewProj, float4(p, 1.0));
        if (clip.w <= 1e-5)
            return false; // crosses the near plane
        const float3 ndc = clip.xyz / clip.w;
        ndcMin = min(ndcMin, ndc);
        ndcMax = max(ndcMax, ndc);
        nearest = max(nearest, ndc.z);
    }
    // The flipped viewport: y negated (see IsOccluded).
    const float2 uvMin = saturate(float2(ndcMin.x, -ndcMax.y) * 0.5 + 0.5);
    const float2 uvMax = saturate(float2(ndcMax.x, -ndcMin.y) * 0.5 + 0.5);
    const int2 baseSize = int2(int(pushConstant.hiZWidth), int(pushConstant.hiZHeight));
    const int2 baseMin = clamp(int2(uvMin * float2(baseSize)), int2(0, 0), baseSize - 1);
    const int2 baseMax = clamp(int2(uvMax * float2(baseSize)), baseMin, baseSize - 1);
    const int2 span = baseMax - baseMin + 1;
    const int mip = int(clamp(ceil(log2(float(max(span.x, span.y)))), 0.0, float(pushConstant.hiZMipCount - 1)));
    const int2 levelSize = int2(max(pushConstant.hiZWidth >> uint(mip), 1u), max(pushConstant.hiZHeight >> uint(mip), 1u));
    const int2 texelMin = min(baseMin >> mip, levelSize - 1);
    const int2 texelMax = min(baseMax >> mip, levelSize - 1);
    Texture2D<float> pyramid = Texture2D<float>.Handle(uint2(pushConstant.hiZTextureIndex, 0));
    float farthest = 1.0;
    for (int y = texelMin.y; y <= texelMax.y; y++)
        for (int x = texelMin.x; x <= texelMax.x; x++)
            farthest = min(farthest, pyramid.Load(int3(x, y, mip)));
    return nearest < farthest;
}

// VoxelCullCounts word offsets.
static const uint VoxelCountEarly = 9;
static const uint VoxelCountLateCandidates = 10;
static const uint VoxelCountLate = 11;
static const uint VoxelCountNear = 12;

void voxel_brick_box(GpuVoxelWorld world, uint entry, out float3 boxMin, out float3 boxMax)
{
    const int3 base = voxel_surface_brick_base(world, entry);
    boxMin = voxel_to_render(world, float3(base));
    boxMax = boxMin + world.voxelSize * float(voxel_surface_brick_extent(entry));
}

// Phase 1: every surface brick -- near (drawn with all faces), culled, visible (drawn now) or occluded (phase 2 tests it again).
[shader("compute")]
[numthreads(64, 1, 1)]
void cullMain(uint3 id : SV_DispatchThreadID, uniform PushConstantVoxelCull pushConstant)
{
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    if (id.x >= world.surfaceCount)
        return;
    const uint entry = BufferRef<uint>(world.surfaceListReference)[id.x];
    if (entry == VOXEL_SURFACE_HOLE)
        return; // (a hole: a slot's unused room in the surface list, VX6 -- Gpu::SurfaceHole)
    // The brick mips (VX6): only the bricks of the level the chunk is drawn with this frame (from the camera, in every view); the camera's
    // views (lodFade) both levels of a chunk in a fade band (the pixels split between them: voxel_lod_fade_keep).
    const GpuVoxelChunk chunkRecord = BufferRef<GpuVoxelChunk>(world.chunksReference)[voxel_entry_slot(entry)];
    const uint brickLevel = voxel_brick_lod(voxel_entry_brick(entry));
    if (pushConstant.lodFade != 0u)
    {
        uint level;
        float fade;
        voxel_chunk_lod_fade(world, chunkRecord.chunk, level, fade);
        if (brickLevel != level && !(fade > 0.0 && brickLevel == level + 1u))
            return;
    }
    else if (brickLevel != voxel_chunk_lod(world, chunkRecord.chunk))
        return;
    const CullView view = BufferRef<CullView>(pushConstant.viewReference).Load(0);
    float3 boxMin, boxMax;
    voxel_brick_box(world, entry, boxMin, boxMax);

    const RWBufferRef<uint> counts = RWBufferRef<uint>(pushConstant.countsReference);
    // In the box or so close that the near plane can cut its faces away: all six faces, the ray from the camera, exact depth.
    // The eye: the camera's, or a local light's for its shadow views (useEye).
    const float3 eyeRender = pushConstant.useEye != 0u ? float3(pushConstant.eyeX, pushConstant.eyeY, pushConstant.eyeZ) : ubo.cameraWorldPos.xyz;
    const float3 camera = voxel_from_render(world, eyeRender);
    const float3 brickMin = voxel_from_render(world, boxMin);
    const float3 outside = max(max(brickMin - camera, camera - (brickMin + float(voxel_surface_brick_extent(entry)))), float3(0.0));
    // The near plane's farthest point from the camera (its corner, unprojected from reverse-Z depth 1), in voxels: anything closer may be cut.
    const float4 nearCorner = mul(ubo.invViewProj, float4(1.0, 1.0, 1.0, 1.0));
    const float nearReach = length(nearCorner.xyz / nearCorner.w - eyeRender) / world.voxelSize;
    if (pushConstant.phase != 2u && length(outside) <= max(pushConstant.nearMargin, nearReach + 1.0)) // (a shadow view has no near bricks)
    {
        RWBufferRef<uint>(pushConstant.nearReference).Store(AtomicAdd(counts, VoxelCountNear, 1u), entry);
        return;
    }
    if ((view.flags & CULL_INSTANCES) != 0 && !voxel_box_in_frustum(view, boxMin, boxMax))
        return;
    if (pushConstant.phase == 2u && !voxel_box_in_shadow_rects(pushConstant, boxMin, boxMax, view.viewProj))
        return;
    if ((view.flags & CULL_OCCLUSION) != 0 && voxel_box_occluded(pushConstant, boxMin, boxMax, view.previousViewProj))
    {
        RWBufferRef<uint>(pushConstant.lateReference).Store(AtomicAdd(counts, VoxelCountLateCandidates, 1u), entry);
        return;
    }
    RWBufferRef<uint>(pushConstant.earlyReference).Store(AtomicAdd(counts, VoxelCountEarly, 1u), entry);
}

// Phase 2: phase 1's occluded bricks against this frame's pyramid.
[shader("compute")]
[numthreads(64, 1, 1)]
void cullLateMain(uint3 id : SV_DispatchThreadID, uniform PushConstantVoxelCull pushConstant)
{
    const RWBufferRef<uint> counts = RWBufferRef<uint>(pushConstant.countsReference);
    if (id.x >= counts[VoxelCountLateCandidates])
        return;
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    const CullView view = BufferRef<CullView>(pushConstant.viewReference).Load(0);
    const uint entry = BufferRef<uint>(pushConstant.lateReference)[id.x];
    float3 boxMin, boxMax;
    voxel_brick_box(world, entry, boxMin, boxMax);
    if (voxel_box_occluded(pushConstant, boxMin, boxMax, view.viewProj))
        return;
    RWBufferRef<uint>(pushConstant.lateVisibleReference).Store(AtomicAdd(counts, VoxelCountLate, 1u), entry);
}

// The indirect task group counts from the counts (one invocation): phase 1 the early and near draws, phase 2 the late draw.
[shader("compute")]
[numthreads(1, 1, 1)]
void argsMain(uniform PushConstantVoxelCull pushConstant)
{
    const RWBufferRef<uint> counts = RWBufferRef<uint>(pushConstant.countsReference);
    if (pushConstant.phase != 1u) // (phase 1 and a shadow view's culling)
    {
        counts.Store(0, (counts[VoxelCountEarly] + VOXEL_BRICKS_PER_TASK - 1u) / VOXEL_BRICKS_PER_TASK);
        counts.Store(1, 1u);
        counts.Store(2, 1u);
        counts.Store(6, (counts[VoxelCountNear] + VOXEL_BRICKS_PER_TASK - 1u) / VOXEL_BRICKS_PER_TASK);
        counts.Store(7, 1u);
        counts.Store(8, 1u);
    }
    else
    {
        counts.Store(3, (counts[VoxelCountLate] + VOXEL_BRICKS_PER_TASK - 1u) / VOXEL_BRICKS_PER_TASK);
        counts.Store(4, 1u);
        counts.Store(5, 1u);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------
// (a) Brick boxes
// ---------------------------------------------------------------------------------------------------------------------------------

struct VoxelBrickPayload
{
    uint first; // index into the list of this task group's first brick
};
groupshared VoxelBrickPayload gBrickPayload;

uint voxel_list_count(PushConstantVoxelBricks pushConstant)
{
    const BufferRef<uint> counts = BufferRef<uint>(pushConstant.countsReference);
    return pushConstant.list == 0u ? counts[VoxelCountEarly] : (pushConstant.list == 1u ? counts[VoxelCountLate] : counts[VoxelCountNear]);
}

[shader("task")]
[numthreads(1, 1, 1)]
void brickTaskMain(uint3 groupId : SV_GroupID, uniform PushConstantVoxelBricks pushConstant)
{
    const uint first = groupId.x * VOXEL_BRICKS_PER_TASK;
    const uint count = voxel_list_count(pushConstant);
    const uint here = first < count ? min(VOXEL_BRICKS_PER_TASK, count - first) : 0u;
    gBrickPayload.first = first;
    DispatchMesh((here + VOXEL_BRICKS_PER_MESH - 1u) / VOXEL_BRICKS_PER_MESH, 1, 1, gBrickPayload);
}

// (VoxelBrickVertex: VoxelCommon.slang)

struct VoxelBrickPrimitive
{
    bool cull : SV_CullPrimitive;
};

// Corner c: x = bit 0, y = bit 1, z = bit 2. Two triangles per face, faces in the order +X, -X, +Y, -Y, +Z, -Z.
static const uint VoxelBoxTriangles[36] = {
    1, 3, 7, 1, 7, 5,   0, 4, 6, 0, 6, 2,
    2, 6, 7, 2, 7, 3,   0, 1, 5, 0, 5, 4,
    4, 5, 7, 4, 7, 6,   0, 2, 3, 0, 3, 1 };

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(32, 1, 1)]
void brickMeshMain(
    in payload VoxelBrickPayload sharedPayload,
    out indices uint3 triangles[VOXEL_BRICKS_PER_MESH * 12],
    out vertices VoxelBrickVertex vertices[VOXEL_BRICKS_PER_MESH * 8],
    out primitives VoxelBrickPrimitive primitives[VOXEL_BRICKS_PER_MESH * 12],
    uint3 groupId : SV_GroupID,
    uint3 gtid : SV_GroupThreadID,
    uniform PushConstantVoxelBricks pushConstant)
{
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    const uint first = sharedPayload.first + groupId.x * VOXEL_BRICKS_PER_MESH;
    const uint count = voxel_list_count(pushConstant);
    const uint bricks = first < count ? min(VOXEL_BRICKS_PER_MESH, count - first) : 0u;
    SetMeshOutputCounts(bricks * 8u, bricks * 12u);

    const float4x4 viewProj = mul(pushConstant.jitterFree != 0u ? ubo.nonJitteredProj : ubo.proj, ubo.view);
    const BufferRef<uint> list = BufferRef<uint>(pushConstant.bricksReference);
    for (uint v = gtid.x; v < bricks * 8u; v += 32u)
    {
        const uint entry = list[first + v / 8u];
        const uint corner = v & 7u;
        const float3 cornerVoxel = float3(voxel_surface_brick_base(world, entry)) +
                                   float3(float(corner & 1u), float((corner >> 1u) & 1u), float((corner >> 2u) & 1u)) * float(voxel_surface_brick_extent(entry));
        const float3 p = voxel_to_render(world, cornerVoxel);
        vertices[v].pos = mul(viewProj, float4(p, 1.0));
        vertices[v].renderPos = p;
        vertices[v].entry = entry;
    }

    // The faces towards the camera (three at most) -- a local light's shadow view: towards the light; a near brick all six (the eye may be
    // inside it).
    const float3 eyeRender = pushConstant.shadow == 2u ? float3(pushConstant.lightDirectionX, pushConstant.lightDirectionY, pushConstant.lightDirectionZ)
                                                       : ubo.cameraWorldPos.xyz;
    const float3 camera = voxel_from_render(world, eyeRender);
    for (uint t = gtid.x; t < bricks * 12u; t += 32u)
    {
        const uint brick = t / 12u;
        const uint local = t % 12u;
        const uint face = local / 2u;
        const float3 brickMin = float3(voxel_surface_brick_base(world, list[first + brick]));
        const float extent = float(voxel_surface_brick_extent(list[first + brick]));
        const uint axis = face / 2u;
        const bool positive = (face & 1u) == 0u;
        // A shadow view: the faces turned towards the sun (an orthographic view has no camera position).
        const float towardsSun = -(axis == 0u ? pushConstant.lightDirectionX : (axis == 1u ? pushConstant.lightDirectionY : pushConstant.lightDirectionZ));
        const bool facing = pushConstant.shadow == 1u ? (positive ? towardsSun > 0.0 : towardsSun < 0.0)
                                                       : (positive ? camera[axis] > brickMin[axis] + extent : camera[axis] < brickMin[axis]);
        triangles[t] = uint3(VoxelBoxTriangles[local * 3u], VoxelBoxTriangles[local * 3u + 1u], VoxelBoxTriangles[local * 3u + 2u]) + brick * 8u;
        primitives[t].cull = !(facing || pushConstant.list == 2u);
    }
}

// The pixel's ray through one brick: the visibility value and depth of its first solid voxel; false: none (the pixel is discarded).
bool voxel_brick_pixel(VoxelBrickVertex input, PushConstantVoxelBricks pushConstant, out uint2 visibility, out float depth)
{
    visibility = uint2(0u);
    depth = 0.0;
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    const float3 o = voxel_from_render(world, ubo.cameraWorldPos.xyz);
    const float3 d = (input.renderPos - ubo.cameraWorldPos.xyz) / world.voxelSize; // through this pixel (the box point it rasterized)
    if (pushConstant.lodFade != 0u && !voxel_entry_fade_keep(world, input.entry, input.pos.xy))
        return false; // (the chunk's other level draws this pixel)
    VoxelBrickRayHit hit;
    if (!voxel_brick_ray(world, input.entry, o, d, hit))
        return false;
    visibility = uint2(VOXEL_VISIBILITY_TAG | hit.slot, voxel_index_in_chunk(hit.local) | (voxel_face_bits(hit.face) << 18u) | (hit.lod << 21u));
    const float4 clip = mul(mul(ubo.proj, ubo.view), float4(voxel_to_render(world, o + d * hit.t), 1.0));
    depth = clip.w > 1e-6 ? saturate(clip.z / clip.w) : 1.0; // (the camera inside the voxel: at the near plane)
    return true;
}

struct VoxelBrickOutput
{
    uint2 visibility : SV_Target0;
    float depth : SV_DepthLessEqual; // reverse-Z: the voxel is never nearer than the box face that was rasterized
};

[shader("fragment")]
VoxelBrickOutput brickFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    VoxelBrickOutput output;
    float depth;
    if (!voxel_brick_pixel(input, pushConstant, output.visibility, depth))
        discard;
    output.depth = min(depth, input.pos.z); // (rounding at the entry face: never above what the promise allows)
    return output;
}

struct VoxelNearOutput
{
    uint2 visibility : SV_Target0;
    float depth : SV_Depth; // a near brick may be drawn from its far side (the camera inside it): any depth
};

[shader("fragment")]
VoxelNearOutput brickNearFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    VoxelNearOutput output;
    if (!voxel_brick_pixel(input, pushConstant, output.visibility, output.depth))
        discard;
    return output;
}

// The first solid voxel's depth in a shadow view: along the sun (shadow 1, orthographic) or from a local light's position (shadow 2,
// perspective); false: the ray passes the brick (light goes through).
bool voxel_brick_shadow_depth(VoxelBrickVertex input, PushConstantVoxelBricks pushConstant, out float depth)
{
    depth = 0.0;
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    const float3 light = float3(pushConstant.lightDirectionX, pushConstant.lightDirectionY, pushConstant.lightDirectionZ);
    float3 o, d;
    if (pushConstant.shadow == 1u)
    {
        d = light; // voxel units = render units in direction
        o = voxel_from_render(world, input.renderPos) - d * 16.0; // (behind the face: the slab test finds the entry)
    }
    else
    {
        o = voxel_from_render(world, light);
        d = (input.renderPos - light) / world.voxelSize;
    }
    VoxelBrickRayHit hit;
    if (!voxel_brick_ray(world, input.entry, o, d, hit))
        return false;
    // The slope-scaled bias (shaderIO.h PushConstantVoxelBricks::shadowSlopeBias): without it a lit face's stored depth is its own, and the
    // lookup's noisy filter flips between lit and shadowed from frame to frame (the user saw it flicker; meshes get the rasterizer's bias).
    float3 hitPoint = o + d * hit.t;
    if (hit.face >= 0 && pushConstant.shadowSlopeBias > 0.0)
    {
        const float3 ray = normalize(d);
        const float cosAngle = max(abs(dot(voxel_face_normal(uint(hit.face)), ray)), 0.05);
        const float tanAngle = sqrt(max(1.0 - cosAngle * cosAngle, 0.0)) / cosAngle;
        const float texel = pushConstant.shadow == 1u ? pushConstant.shadowTexel
                                                      : pushConstant.shadowTexel * length(voxel_to_render(world, hitPoint) - light);
        hitPoint += ray * (texel * min(pushConstant.shadowSlopeBias * tanAngle, 4.0) / world.voxelSize);
    }
    const float4 clip = mul(mul(ubo.proj, ubo.view), float4(voxel_to_render(world, hitPoint), 1.0));
    depth = clip.w > 1e-6 ? clip.z / clip.w : 1.0;
    return true;
}

// A shadow view (VX3; Renderer::addSunDepthPasses, addLocalShadowPasses): conservative as brickFragMain (reverse-Z, the voxel lies behind
// the face towards the light).
[shader("fragment")]
void brickShadowFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant, out float depthOut : SV_DepthLessEqual)
{
    float depth;
    if (!voxel_brick_shadow_depth(input, pushConstant, depth))
        discard;
    depthOut = min(depth, input.pos.z);
}

// A local light's near bricks (the light in them or close: all six faces, drawn from the far side too): exact depth.
[shader("fragment")]
void brickShadowNearFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant, out float depthOut : SV_Depth)
{
    float depth;
    if (!voxel_brick_shadow_depth(input, pushConstant, depth))
        discard;
    depthOut = saturate(depth);
}

// The irradiance volume's probe capture (VX3; Renderer::addIrradianceVolumePasses): each capture face's brick boxes walked from the probe's
// centre (push lightDirection = the centre; shadow 2: the faces towards it), writing what Material_TransparentLit_Mesh.slang captureFragMain
// writes for a mesh -- the diffuse albedo, the emission and the normal (octahedral, in the two alpha channels) -- and the voxel's depth.
struct VoxelCaptureSample
{
    float4 albedo;
    float4 emission;
    float depth;
};

bool voxel_brick_capture(VoxelBrickVertex input, PushConstantVoxelBricks pushConstant, out VoxelCaptureSample result)
{
    result = (VoxelCaptureSample)0;
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    const float3 eye = float3(pushConstant.lightDirectionX, pushConstant.lightDirectionY, pushConstant.lightDirectionZ);
    VoxelSurfaceHit hit;
    if (!voxel_hit_from_eye(world, input.entry, eye, input.renderPos, hit))
        return false;
    const GpuVoxelMaterial material = voxel_material(world, voxel_material_id_lod(world, hit.slot, hit.local, hit.lod));
    const float2 octahedral = oct_encode(hit.normal);
    // The block texture's colour where it has one (2026-12-10) -- its smallest mips: the face's average colour is what the bounce light
    // needs (one texel per voxel and coarser), as the meshes' captures sample theirs.
    const float3 surface = voxel_surface_color(ubo, material, hit.face >= 0 ? uint(hit.face) : 6u, voxel_from_render(world, hit.renderPos), 1.0, false);
    result.albedo = float4(saturate(surface) * (1.0 - saturate(material.metallic)), octahedral.x);
    result.emission = float4(max(material.emission.rgb, float3(0.0)), octahedral.y);
    result.depth = voxel_view_depth(ubo, hit.renderPos, false);
    return true;
}

struct VoxelCaptureOutput
{
    float4 albedo : SV_Target0;
    float4 emission : SV_Target1;
    float depth : SV_DepthLessEqual; // reverse-Z: the voxel lies behind the face towards the centre
};

[shader("fragment")]
VoxelCaptureOutput brickCaptureFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    VoxelCaptureSample sample;
    if (!voxel_brick_capture(input, pushConstant, sample))
        discard;
    VoxelCaptureOutput output;
    output.albedo = sample.albedo;
    output.emission = sample.emission;
    output.depth = min(sample.depth, input.pos.z);
    return output;
}

struct VoxelCaptureNearOutput
{
    float4 albedo : SV_Target0;
    float4 emission : SV_Target1;
    float depth : SV_Depth; // a near brick may be drawn from its far side (the centre inside it): any depth
};

[shader("fragment")]
VoxelCaptureNearOutput brickCaptureNearFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    VoxelCaptureSample sample;
    if (!voxel_brick_capture(input, pushConstant, sample))
        discard;
    VoxelCaptureNearOutput output;
    output.albedo = sample.albedo;
    output.emission = sample.emission;
    output.depth = saturate(sample.depth);
    return output;
}

// The editor's jitter-free entity IDs and depth (VX3; Renderer::addStableEntityDepthPass, the camera's bricks from addVoxelCameraLists):
// what picking, the selection outline and the 2D overlay's depth test read while the camera is jittered.
struct VoxelStableOutput
{
    int entityID : SV_Target0;
    float depth : SV_DepthLessEqual;
};

struct VoxelStableNearOutput
{
    int entityID : SV_Target0;
    float depth : SV_Depth;
};

bool voxel_brick_stable(VoxelBrickVertex input, PushConstantVoxelBricks pushConstant, out int entityID, out float depth)
{
    entityID = -1;
    depth = 0.0;
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    if (pushConstant.lodFade != 0u && !voxel_entry_fade_keep(world, input.entry, input.pos.xy))
        return false;
    VoxelSurfaceHit hit;
    if (!voxel_hit_from_eye(world, input.entry, ubo.cameraWorldPos.xyz, input.renderPos, hit))
        return false;
    entityID = world.entityID;
    depth = voxel_view_depth(ubo, hit.renderPos, pushConstant.jitterFree != 0u);
    return true;
}

[shader("fragment")]
VoxelStableOutput brickStableFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    VoxelStableOutput output;
    float depth;
    if (!voxel_brick_stable(input, pushConstant, output.entityID, depth))
        discard;
    output.depth = min(depth, input.pos.z);
    return output;
}

[shader("fragment")]
VoxelStableNearOutput brickStableNearFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    VoxelStableNearOutput output;
    float depth;
    if (!voxel_brick_stable(input, pushConstant, output.entityID, depth))
        discard;
    output.depth = saturate(depth);
    return output;
}

// An unlit extra view (VX3; Renderer::addExtraViewPasses with ExtraViewUnlit): the voxels' base colours as they are, as the meshes' unlit
// pipeline shows theirs (with the emission added, as an unlit surface's colour is what it emits).
struct VoxelUnlitOutput
{
    float4 color : SV_Target0;
    int entityID : SV_Target1;
    float depth : SV_DepthLessEqual;
};

struct VoxelUnlitNearOutput
{
    float4 color : SV_Target0;
    int entityID : SV_Target1;
    float depth : SV_Depth;
};

bool voxel_brick_unlit(VoxelBrickVertex input, PushConstantVoxelBricks pushConstant, out float4 color, out int entityID, out float depth)
{
    color = float4(0.0);
    entityID = -1;
    depth = 0.0;
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    VoxelSurfaceHit hit;
    if (!voxel_hit_from_eye(world, input.entry, ubo.cameraWorldPos.xyz, input.renderPos, hit))
        return false;
    const GpuVoxelMaterial material = voxel_material(world, voxel_material_id_lod(world, hit.slot, hit.local, hit.lod));
    // The block texture as the lit views show it (2026-12-10): its mip from the hit's footprint between neighbouring pixels.
    const float3 voxelPos = voxel_from_render(world, hit.renderPos);
    const float pixelVoxels = clamp(max(length(ddx(voxelPos)), length(ddy(voxelPos))), 1e-3, 4.0);
    const float3 surface = voxel_surface_color(ubo, material, hit.face >= 0 ? uint(hit.face) : 6u, voxelPos, pixelVoxels, false);
    color = float4(saturate(surface) + max(material.emission.rgb, float3(0.0)), 1.0);
    entityID = world.entityID;
    depth = voxel_view_depth(ubo, hit.renderPos, false);
    return true;
}

[shader("fragment")]
VoxelUnlitOutput brickUnlitFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    VoxelUnlitOutput output;
    float depth;
    if (!voxel_brick_unlit(input, pushConstant, output.color, output.entityID, depth))
        discard;
    output.depth = min(depth, input.pos.z);
    return output;
}

[shader("fragment")]
VoxelUnlitNearOutput brickUnlitNearFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant)
{
    VoxelUnlitNearOutput output;
    float depth;
    if (!voxel_brick_unlit(input, pushConstant, output.color, output.entityID, depth))
        discard;
    output.depth = saturate(depth);
    return output;
}

// The selection mask (Renderer::addSelectionMaskPass) while the voxel world's entity is selected: every pixel where a camera ray meets
// one of its voxels (no depth: as the meshes' mask, covered pixels count in front of or behind other geometry).
[shader("fragment")]
float4 brickMaskFragMain(VoxelBrickVertex input, uniform PushConstantVoxelBricks pushConstant) : SV_Target0
{
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    if (pushConstant.lodFade != 0u && !voxel_entry_fade_keep(world, input.entry, input.pos.xy))
        discard;
    VoxelSurfaceHit hit;
    if (!voxel_hit_from_eye(world, input.entry, ubo.cameraWorldPos.xyz, input.renderPos, hit))
        discard;
    return float4(1.0, 1.0, 1.0, 1.0);
}

// The self-check (Renderer::addLocalShadowPasses, logged by readLocalShadowVoxelCheck): of samples x samples texels spread over a local
// light's first atlas tile, how many hold a caster (depth > 0 -- the atlas is cleared to 0, reverse Z) and the sum of their depth bits.
// The same light and voxels give the same numbers every frame; numbers that change from frame to frame show casters going missing.
[shader("compute")]
[numthreads(8, 8, 1)]
void shadowCoverageMain(uint3 id : SV_DispatchThreadID, uniform PushConstantVoxelCoverage pushConstant)
{
    if (id.x >= pushConstant.samples || id.y >= pushConstant.samples)
        return;
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    Texture2D<float> atlas = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.atlasTextureIndex, 0));
    const uint2 texel = uint2(pushConstant.rectX, pushConstant.rectY) + (id.xy * pushConstant.rectSize + pushConstant.rectSize / 2u) / pushConstant.samples;
    const float depth = atlas.Load(int3(int2(texel), 0));
    if (depth <= 0.0)
        return;
    const RWBufferRef<uint> result = RWBufferRef<uint>(pushConstant.resultReference);
    AtomicAdd(result, pushConstant.light * 4u, 1u);
    AtomicAdd(result, pushConstant.light * 4u + 1u, asuint(depth) >> 8u);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// (b) Compute rays
// ---------------------------------------------------------------------------------------------------------------------------------

[shader("compute")]
[numthreads(8, 8, 1)]
void raysMain(uint3 id : SV_DispatchThreadID, uniform PushConstantVoxelRays pushConstant)
{
    if (id.x >= pushConstant.width || id.y >= pushConstant.height)
        return;
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const GpuVoxelWorld world = voxel_world(ubo);
    RWTexture2D<uint2> visibilityOut = RWTexture2D<uint2>.Handle(uint2(pushConstant.visibilityStorageIndex, 0));
    RWTexture2D<float> depthOut = RWTexture2D<float>.Handle(uint2(pushConstant.depthStorageIndex, 0));
    depthOut[id.xy] = 0.0;

    // This pixel's (jittered) ray, as the rasterizer sees it: its centre unprojected far away (reverse-Z) through the flipped viewport.
    const float2 uv = (float2(id.xy) + 0.5) / float2(pushConstant.width, pushConstant.height);
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float4 farH = mul(ubo.invViewProj, float4(ndc, 0.001, 1.0));
    const float3 camera = ubo.cameraWorldPos.xyz;
    const float3 direction = normalize(farH.xyz / farH.w - camera);

    // Stop at the meshes drawn so far (depth 0: none).
    Texture2D<float> meshDepth = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.depthTextureIndex, 0));
    const float sceneDepth = meshDepth.Load(int3(int2(id.xy), 0));
    float maxT = 1e30;
    if (sceneDepth > 0.0)
    {
        const float4 meshH = mul(ubo.invViewProj, float4(ndc, sceneDepth, 1.0));
        maxT = length(meshH.xyz / meshH.w - camera) / world.voxelSize;
    }

    const float3 o = voxel_from_render(world, camera);
    // (The brick mips as the Brick Boxes draw them, VX6 part 5: each chunk at its level, the fade bands dithered per pixel.)
    const VoxelWorldHit hit = voxel_trace_world(world, o, direction, maxT, true, float2(id.xy)); // direction has unit length: t in voxels
    if (!hit.found)
        return;
    const float4 clip = mul(mul(ubo.proj, ubo.view), float4(voxel_to_render(world, o + direction * hit.t), 1.0));
    visibilityOut[id.xy] = uint2(VOXEL_VISIBILITY_TAG | hit.slot, hit.voxelIndex | (voxel_face_bits(hit.face) << 18u) | (hit.lod << 21u));
    depthOut[id.xy] = clip.w > 1e-6 ? max(saturate(clip.z / clip.w), 1e-7) : 1.0;
}

// The hits into the visibility buffer and depth (depth test: a mesh drawn later in front still wins).
struct VoxelCompositePayload
{
    uint dummy;
};
groupshared VoxelCompositePayload gCompositePayload;

[shader("task")]
[numthreads(1, 1, 1)]
void compositeTaskMain()
{
    DispatchMesh(1, 1, 1, gCompositePayload);
}

struct VoxelCompositeVertex
{
    float4 pos : SV_Position;
};

static const float2 VoxelFullScreen[3] = { float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0) };

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(3, 1, 1)]
void compositeMeshMain(in payload VoxelCompositePayload sharedPayload, out indices uint3 triangles[1], out vertices VoxelCompositeVertex vertices[3],
                       uint threadID : SV_GroupIndex)
{
    SetMeshOutputCounts(3, 1);
    if (threadID < 3)
        vertices[threadID].pos = float4(VoxelFullScreen[threadID], 0.0, 1.0);
    if (threadID == 0)
        triangles[0] = uint3(0, 1, 2);
}

struct VoxelCompositeOutput
{
    uint2 visibility : SV_Target0;
    float depth : SV_Depth;
};

[shader("fragment")]
VoxelCompositeOutput compositeFragMain(VoxelCompositeVertex input, uniform PushConstantVoxelRays pushConstant)
{
    const UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    const int2 pixel = int2(input.pos.xy);
    const float depth = Texture2D<float>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.hitDepthTextureIndex, 0)).Load(int3(pixel, 0));
    if (depth <= 0.0)
        discard;
    VoxelCompositeOutput output;
    output.visibility = Texture2D<uint2>.Handle(uint2(ubo.imageHeapIndexOffset + pushConstant.visibilityTextureIndex, 0)).Load(int3(pixel, 0));
    output.depth = depth;
    return output;
}
