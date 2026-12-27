#pragma once
// Rays through the voxel world's bricks (docs/plans/Voxel_Plan_2026-11.md, VX11): in the ray tracing scene a chunk is one structure of boxes, a box
// per surface brick (Renderer/VoxelRayScene.h), and a ray that enters a box walks the brick's voxels here -- no triangles.
//
// Included by every shader that traces the scene (through ShaderHelpers.slang). Without NOX_VOXEL_RAYS the macros below are the plain ray
// query calls and nothing of the voxel world is compiled in: a scene of meshes runs exactly the code it ran before. With it (the passes'
// voxel variants, CustomLitShaders::VoxelRayVariant: built and used only while a scene has voxel boxes) a query also takes the boxes:
//
//     RayQuery<NOX_RAY_SKIP_BOXES | ...> query;
//     query.TraceRayInline(tlas, NOX_RAY_SKIP_BOXES | ..., 0xFF, ray);
//     NOX_RAY_BOXES(query, ray.TMax)
//     while (query.Proceed())
//     {
//         NOX_RAY_BOX_CANDIDATE(ubo, query)       // a box: walked, its voxel hit committed; on to the next candidate
//                                                 // (_SIDES with true: a ray that starts inside the ground -- voxel_ray_buried -- finds
//                                                 // the back of its surface, as in a closed mesh; long ones are slow, so keep them short)
//         ... the triangle candidates ...
//     }
//     if (NOX_RAY_HIT(query)) { NOX_RAY_HIT_PRIMITIVE(query), NOX_RAY_HIT_BARYCENTRICS(query), query.CommittedInstanceID() ... }
//
// A voxel hit is described as a triangle hit is, so the hit shading does not change: the instance ID has VoxelRayInstance set, the
// primitive number names the box, the voxel in it and the voxel's face, and the barycentrics are the point on that face.
// NOX_RAY_INSTANCE makes the hit's instance record from the voxel's material, LoadRayTracingVertex the face's corners.

#ifndef NOX_VOXEL_RAYS

#define NOX_RAY_SKIP_BOXES RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES
#define NOX_RAY_BOXES(query, tMax)
#define NOX_RAY_BOX_CANDIDATE(ubo, query)
#define NOX_RAY_BOX_CANDIDATE_SIDES(ubo, query, sides)
#define NOX_RAY_PROCEED_OPAQUE(ubo, query) query.Proceed();
#define NOX_RAY_HIT(query) (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
#define NOX_RAY_HIT_PRIMITIVE(query) query.CommittedPrimitiveIndex()
#define NOX_RAY_HIT_BARYCENTRICS(query) query.CommittedTriangleBarycentrics()
#define NOX_RAY_HIT_FRONT_FACE(query) query.CommittedTriangleFrontFace()
#define NOX_RAY_INSTANCE(ubo, instances, instanceID, primitive) instances[instanceID]
#define NOX_RAY_MATERIAL(ubo, instance) BufferRef<GpuMaterial>(ubo.sceneMaterialsReference)[instance.materialIndex]
#define NOX_RAY_WORLD(ubo, instanceSlot) BufferRef<GpuTransform>(ubo.sceneTransformsReference)[instanceSlot].world

#else

#include "VoxelCommon.slang"

#define NOX_RAY_SKIP_BOXES RAY_FLAG_NONE
#define NOX_RAY_BOXES(query, tMax) VoxelRayBox query##Box = voxel_ray_box(tMax);
#define NOX_RAY_BOX_CANDIDATE_WALK(ubo, query, sides)                                                                                  \
    if (query.CandidateType() == CANDIDATE_PROCEDURAL_PRIMITIVE)                                                                       \
    {                                                                                                                                  \
        if (query.CommittedStatus() != COMMITTED_NOTHING)                                                                              \
            query##Box.tMax = query.CommittedRayT();                                                                                   \
        if (voxel_ray_candidate(ubo.voxelWorldReference, query.CandidateInstanceID(), query.CandidatePrimitiveIndex(),                 \
                                query.CandidateObjectRayOrigin(), query.CandidateObjectRayDirection(), query.RayTMin(), sides,         \
                                query##Box))                                                                                           \
            query.CommitProceduralPrimitiveHit(query##Box.t);                                                                          \
        continue;                                                                                                                      \
    }
#define NOX_RAY_BOX_CANDIDATE(ubo, query) NOX_RAY_BOX_CANDIDATE_WALK(ubo, query, false)
#define NOX_RAY_BOX_CANDIDATE_SIDES(ubo, query, sides) NOX_RAY_BOX_CANDIDATE_WALK(ubo, query, sides)
// (a query that asked for the opaque surfaces only: every box is one)
#define NOX_RAY_PROCEED_OPAQUE(ubo, query)                                                                                             \
    while (query.Proceed())                                                                                                            \
    {                                                                                                                                  \
        NOX_RAY_BOX_CANDIDATE(ubo, query)                                                                                              \
    }
#define NOX_RAY_HIT(query) (query.CommittedStatus() != COMMITTED_NOTHING)
#define NOX_RAY_HIT_PRIMITIVE(query)                                                                                                   \
    (query.CommittedStatus() == COMMITTED_PROCEDURAL_PRIMITIVE_HIT ? (query.CommittedPrimitiveIndex() | query##Box.cellAndFace)        \
                                                                   : query.CommittedPrimitiveIndex())
#define NOX_RAY_HIT_BARYCENTRICS(query)                                                                                                \
    (query.CommittedStatus() == COMMITTED_PROCEDURAL_PRIMITIVE_HIT ? query##Box.onFace : query.CommittedTriangleBarycentrics())
#define NOX_RAY_HIT_FRONT_FACE(query)                                                                                                  \
    (query.CommittedStatus() == COMMITTED_PROCEDURAL_PRIMITIVE_HIT ? true : query.CommittedTriangleFrontFace())
#define NOX_RAY_INSTANCE(ubo, instances, instanceID, primitive) voxel_ray_instance(ubo.voxelWorldReference, instances, instanceID, primitive)
#define NOX_RAY_MATERIAL(ubo, instance) voxel_ray_material(ubo, instance)
#define NOX_RAY_WORLD(ubo, instanceSlot) voxel_ray_world(ubo, instanceSlot)

// The TLAS instance ID of a chunk's boxes: this bit, and where its entries begin in GpuVoxelWorld::rayEntriesReference (in blocks of 8: one
// entry per box, slot << VOXEL_SURFACE_SHIFT | brick -- VoxelRayBoxes.cpp writes both).
static const uint VoxelRayInstance = 0x800000u;
static const uint VoxelRayEntryBlock = 8u;
// A voxel hit's primitive number: the box (a chunk has at most 512), the voxel in its brick and the face.
static const uint VoxelRayCellShift = 10u;
static const uint VoxelRayFaceShift = 19u;
// How far behind the face a hit is reported, in voxels (0.2 mm of a 10 cm voxel): glowing voxels are in the scene as triangles too (the
// light sampling needs them), and those must win.
static const float VoxelRayDepth = 0.002;

// One query's box hit: the last one committed is the nearest.
struct VoxelRayBox
{
    float tMax;       // nothing farther counts (the ray's end, or the hit committed so far)
    float t;
    uint cellAndFace; // cell << VoxelRayCellShift | face << VoxelRayFaceShift
    float2 onFace;    // 0..1 along the face's axes (axis + 1, axis + 2): the hit's barycentrics
};

VoxelRayBox voxel_ray_box(float tMax)
{
    VoxelRayBox box = (VoxelRayBox)0;
    box.tMax = tMax;
    return box;
}

uint voxel_ray_entry(GpuVoxelWorld world, uint instanceID, uint box)
{
    return BufferRef<uint>(world.rayEntriesReference)[(instanceID & (VoxelRayInstance - 1u)) * VoxelRayEntryBlock + box];
}

// Whether a point (render space) is inside the ground: in a solid cell of the level its chunk's boxes are made at.
bool voxel_ray_buried(uint64_t worldReference, float3 position)
{
    if (worldReference == 0)
        return false;
    const GpuVoxelWorld world = BufferRef<GpuVoxelWorld>(worldReference).Load(0);
    const int3 voxel = int3(floor((position - world.originOffset) / world.voxelSize)) + world.originVoxel;
    const uint lod = voxel_chunk_lod(world, voxel >> 6);
    return voxel_occupied_lod(world, voxel >> int(lod), lod);
}

// The first solid voxel of a box's brick along the ray (o, d: the chunk's own space, in voxels -- the TLAS instance scales and places it,
// so t is the ray's own), between tMin and box.tMax. The voxel the ray starts in is not hit: a ray leaves the surface it starts on.
// `sides`: a ray that is inside the ground goes on to where it comes out and finds that voxel's face from behind (a light probe tells by
// it that it is buried).
// (NoxCore/Voxel/VoxelRayBoxes.cpp TraceRayBox: the same steps, checked in NoxToolsTest -- keep the two in step.)
bool voxel_ray_candidate(uint64_t worldReference, uint instanceID, uint primitive, float3 o, float3 d, float tMin, bool sides,
                         inout VoxelRayBox box)
{
    const GpuVoxelWorld world = BufferRef<GpuVoxelWorld>(worldReference).Load(0);
    const uint surface = voxel_ray_entry(world, instanceID, primitive);
    const uint slot = voxel_entry_slot(surface);
    const uint brick = voxel_entry_brick(surface);
    const uint entry = voxel_brick_entry(world, slot, brick);
    if (entry == 0u)
        return false; // (just dug away)
    const uint lod = voxel_brick_lod(brick);
    const int3 base = voxel_brick_origin(brick);
    const int extent = int(8u << lod);
    const float cellSize = float(1u << lod);
    const float3 invD = voxel_inverse_direction(d);
    const VoxelBoxSpan span = voxel_intersect_box(o, invD, float3(base), float3(base + extent));
    if (span.enter > span.exit || span.exit < tMin || span.enter > box.tMax)
        return false;
    const bool startsHere = span.enter < 0.0;
    const bool uniform = (entry & VOXEL_ENTRY_UNIFORM) != 0u;
    const uint poolOffset = entry & VOXEL_ENTRY_PAYLOAD;
    VoxelWalk walk = voxel_begin_walk(o, d, invD, startsHere ? 0.0 : span.enter, startsHere ? -1 : span.axis, base, cellSize, int3(0), int3(7));
    if (startsHere)
    {
        // A ray that starts on a face (a path's next ray) may begin a rounding error behind it: its first cell is the one it goes into.
        walk.cell = clamp(int3(floor((o + sign(d) * 1e-3 - float3(base)) / cellSize)), int3(0), int3(7));
        const float3 cellMin = float3(base) + float3(walk.cell) * cellSize;
        [unroll]
        for (int a = 0; a < 3; ++a)
            walk.tMax[a] = d[a] == 0.0 ? walk.tMax[a] : (cellMin[a] + (d[a] > 0.0 ? cellSize : 0.0) - o[a]) * invD[a];
    }
    bool buried = false; // (sides) the ray is inside the ground
    if (sides && (uniform || voxel_solid(world, poolOffset, walk.cell)))
    {
        buried = startsHere;
        if (!startsHere)
        {
            const int3 chunk = BufferRef<GpuVoxelChunk>(world.chunksReference)[slot].chunk;
            int3 before = ((chunk * 64 + base) >> int(lod)) + walk.cell;
            before = select(voxel_axis_mask(walk.face >> 1), before + ((walk.face & 1) != 0 ? -1 : 1), before);
            buried = voxel_occupied_lod(world, before, lod);
        }
    }
    const float depth = VoxelRayDepth / length(d);
    for (int steps = 0; steps < 24; ++steps)
    {
        const bool solid = uniform || voxel_solid(world, poolOffset, walk.cell);
        if (!buried && solid && walk.face >= 0 && walk.t + depth >= tMin)
            return voxel_ray_box_hit(o, d, float3(base), cellSize, walk.cell, walk.face, walk.t, walk.t + depth, box);
        if (walk.t >= box.tMax)
            return false;
        const int3 from = walk.cell;
        const bool inBrick = voxel_step_walk(walk, d, int3(0), int3(7));
        if (buried)
        {
            bool out = false; // the ray comes out of the ground here
            if (inBrick)
                out = !uniform && !voxel_solid(world, poolOffset, walk.cell);
            else
            {
                const int3 chunk = BufferRef<GpuVoxelChunk>(world.chunksReference)[slot].chunk;
                out = !voxel_occupied_lod(world, ((chunk * 64 + base) >> int(lod)) + walk.cell, lod);
            }
            if (out && walk.t >= tMin)
                return voxel_ray_box_hit(o, d, float3(base), cellSize, from, walk.face ^ 1, walk.t, walk.t, box); // (its outward normal)
            if (out)
                buried = false;
        }
        if (!inBrick)
            return false;
    }
    return false;
}

bool voxel_ray_box_hit(float3 o, float3 d, float3 base, float cellSize, int3 cell, int face, float tFace, float t, inout VoxelRayBox box)
{
    if (t >= box.tMax)
        return false;
    const float3 inCell = saturate((o + d * tFace - base) / cellSize - float3(cell));
    const int axis = face >> 1;
    box.t = t;
    box.cellAndFace = (uint(cell.x + cell.y * 8 + cell.z * 64) << VoxelRayCellShift) | (uint(face) << VoxelRayFaceShift);
    box.onFace = select(axis == 0, inCell.yz, select(axis == 1, inCell.zx, inCell.xy)); // (axis + 1, axis + 2)
    return true;
}

// What a voxel hit's instance record is made from.
struct VoxelRaySurface
{
    float3 baseColor;
    float roughness;
    float3 emission;
    float metallic;
    uint texture; // it replaces the base colour (0xFFFFFFFF: none)
    uint corner;  // the face, for voxel_ray_vertex: its voxel's corner (7 bits an axis), the cell's size and the face
};

NOX_NOINLINE
VoxelRaySurface voxel_ray_surface(uint64_t worldReference, uint instanceID, uint primitive)
{
    const GpuVoxelWorld world = BufferRef<GpuVoxelWorld>(worldReference).Load(0);
    const uint surface = voxel_ray_entry(world, instanceID, primitive & ((1u << VoxelRayCellShift) - 1u));
    const uint brick = voxel_entry_brick(surface);
    const uint cell = (primitive >> VoxelRayCellShift) & 511u;
    const uint face = (primitive >> VoxelRayFaceShift) & 7u;
    const uint lod = voxel_brick_lod(brick);
    const int3 local = voxel_brick_origin(brick) + (int3(int(cell & 7u), int((cell >> 3u) & 7u), int(cell >> 6u)) << int(lod));
    const GpuVoxelMaterial material = voxel_material(world, voxel_material_id_lod(world, voxel_entry_slot(surface), local, lod));

    VoxelRaySurface result;
    result.texture = voxel_face_texture(material, face);
    result.baseColor = result.texture != 0xFFFFFFFFu ? float3(1.0) : material.baseColor.rgb;
    result.roughness = material.roughness;
    result.emission = material.emission.rgb;
    result.metallic = material.metallic;
    result.corner = uint(local.x) | (uint(local.y) << 7u) | (uint(local.z) << 14u) | (lod << 21u) | (face << 23u);
    return result;
}

// The instance record of a hit: the GPU scene's, or for a voxel one made from its material. Its vertices are the voxel's face
// (voxel_ray_vertex), in the chunk's own space: the TLAS instance's transform places them.
// (Inlined on purpose, with only the small VoxelRaySurface going through a call: the record is about 300 bytes.)
GpuRayTracingInstance voxel_ray_instance(uint64_t worldReference, BufferRef<GpuRayTracingInstance> instances, uint instanceID, uint primitive)
{
    if ((instanceID & VoxelRayInstance) == 0u)
        return instances[instanceID];
    const VoxelRaySurface surface = voxel_ray_surface(worldReference, instanceID, primitive);

    GpuRayTracingInstance instance = (GpuRayTracingInstance)0;
    instance.vertexBufferAddress = 1; // (never read: LoadRayTracingVertex makes the corners; "no geometry" is 0)
    instance.skinnedVertexBufferAddress = uint64_t(surface.corner);
    instance.normalMatrix = float4x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    instance.baseColorFactor = float4(surface.baseColor, 1.0);
    instance.diffuseFactor = instance.baseColorFactor;
    instance.emissiveFactor = float4(surface.emission, 1.0);
    instance.baseColorTextureIndex = surface.texture;
    instance.emissiveTextureIndex = 0xFFFFFFFFu;
    instance.metallicRoughnessTextureIndex = 0xFFFFFFFFu;
    instance.normalTextureIndex = 0xFFFFFFFFu;
    instance.transmissionTextureIndex = 0xFFFFFFFFu;
    instance.roughnessFactor = surface.roughness;
    instance.metallicFactor = surface.metallic;
    instance.ior = 1.5;
    instance.normalScale = 1.0;
    instance.uvRow0 = float3(1.0, 0.0, 0.0);
    instance.uvRow1 = float3(0.0, 1.0, 0.0);
    instance.materialIndex = 0xFFFFFFFFu; // (voxel_ray_material: none of the scene's)
    instance.pathTracerFlags = PathTracerVoxel;
    instance.instanceSlot = instanceID;
    return instance;
}

bool voxel_ray_is_voxel(GpuRayTracingInstance instance)
{
    return (instance.pathTracerFlags & PathTracerVoxel) != 0u;
}

// Corner `vertexIndex` % 3 of a voxel hit's face: its low corner, then one edge along each of the face's axes -- a triangle whose
// barycentrics are the point on the face (0..1 both ways: they may add up to more than 1, the interpolation is the same).
Vertex voxel_ray_vertex(GpuRayTracingInstance instance, uint vertexIndex)
{
    const uint packed = uint(instance.skinnedVertexBufferAddress);
    const uint face = (packed >> 23u) & 7u;
    const float size = float(1u << ((packed >> 21u) & 3u));
    const int axis = int(face >> 1u);
    const uint corner = vertexIndex % 3u;
    float3 p = float3(float(packed & 127u), float((packed >> 7u) & 127u), float((packed >> 14u) & 127u));
    const float3 along = select(voxel_axis_mask(axis), float3(1.0), float3(0.0));
    const float3 tangent = along.zxy; // axis + 1
    p += (along * select((face & 1u) == 0u, 1.0, 0.0) + tangent * select(corner == 1u, 1.0, 0.0) + along.yzx * select(corner == 2u, 1.0, 0.0)) * size; // axis + 2
    Vertex vertex = (Vertex)0;
    vertex.pos = p;
    vertex.normal = voxel_face_normal(face);
    vertex.uv0 = voxel_face_uv(face, p); // (one texture per voxel face: whole voxels, so it lines up with the drawn voxels)
    vertex.uv1 = vertex.uv0;
    vertex.tangent = float4(tangent, 1.0);
    vertex.color = float4(1.0);
    return vertex;
}

// The material table's record of a hit (its UV channels, lobes and graph): for a voxel plain mesh UVs and nothing else.
GpuMaterial voxel_ray_material(UniformBufferObject ubo, GpuRayTracingInstance instance)
{
    if (!voxel_ray_is_voxel(instance))
        return BufferRef<GpuMaterial>(ubo.sceneMaterialsReference)[instance.materialIndex];
    GpuMaterial material = (GpuMaterial)0;
    for (uint channel = 0; channel < MaterialUVChannels; ++channel)
    {
        material.uvRow0[channel] = float3(1.0, 0.0, 0.0);
        material.uvRow1[channel] = float3(0.0, 1.0, 0.0);
    }
    material.graphSlot = 0xFFFFFFFFu;
    material.customLitSlot = 0xFFFFFFFFu;
    return material;
}

// A hit instance's transform: the GPU scene's; a voxel chunk's axes are the world's (only directions are taken through it).
float4x4 voxel_ray_world(UniformBufferObject ubo, uint instanceSlot)
{
    if ((instanceSlot & VoxelRayInstance) != 0u)
        return float4x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    return BufferRef<GpuTransform>(ubo.sceneTransformsReference)[instanceSlot].world;
}

#endif
