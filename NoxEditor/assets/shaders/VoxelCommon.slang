#pragma once
// The voxel world's data and its ray walk (docs/Voxel_Plan_2026-11.md §5, VX2; the layout in shaderIO.h, GpuVoxelWorld). Included by
// Voxel.slang (the culling, the brick boxes, the compute rays) and GBufferMaterial.slang (the resolve reads a voxel pixel's material).
// The CPU copy of the walk is NoxCore/Voxel/VoxelGpuData.cpp -- the same steps, checked against a plain one-voxel-at-a-time walk in
// NoxToolsTest ("voxel GPU layout + ray walk"): keep the two in step.
//
// Ray positions are in voxel units relative to GpuVoxelWorld::originVoxel: render space = voxel space x voxelSize + originOffset.

GpuVoxelWorld voxel_world(UniformBufferObject ubo)
{
    return BufferRef<GpuVoxelWorld>(ubo.voxelWorldReference).Load(0);
}

int3 voxel_brick_coords(uint brick)
{
    return int3(int(brick & 7u), int((brick >> 3u) & 7u), int(brick >> 6u));
}

uint voxel_brick_entry(GpuVoxelWorld world, uint slot, uint brick)
{
    return BufferRef<uint>(world.brickTableReference)[slot * 512u + brick];
}

// A full brick's occupancy bit for brick-local voxel `local` (0..7).
bool voxel_solid(GpuVoxelWorld world, uint poolOffset, int3 local)
{
    const uint bit = uint(local.y * 8 + local.x);
    const uint word = BufferRef<uint>(world.poolReference)[poolOffset + uint(local.z) * 2u + (bit >> 5u)];
    return ((word >> (bit & 31u)) & 1u) != 0u;
}

// The material id of chunk-local voxel `local` (0..63) of chunk slot `slot`; 0 is air.
uint voxel_material_id(GpuVoxelWorld world, uint slot, int3 local)
{
    const uint entry = voxel_brick_entry(world, slot, uint((local.x >> 3) + (local.y >> 3) * 8 + (local.z >> 3) * 64));
    if (entry == 0u)
        return 0u;
    if ((entry & VOXEL_ENTRY_UNIFORM) != 0u)
        return entry & 0xffffu;
    const GpuVoxelChunk chunk = BufferRef<GpuVoxelChunk>(world.chunksReference)[slot];
    const uint voxel = uint((local.x & 7) + (local.y & 7) * 8 + (local.z & 7) * 64);
    const uint base = (entry & VOXEL_ENTRY_PAYLOAD) + VOXEL_MASK_WORDS;
    const BufferRef<uint> pool = BufferRef<uint>(world.poolReference);
    const uint index = (chunk.flags & VOXEL_CHUNK_TWO_BYTE) != 0u ? (pool[base + voxel / 2u] >> ((voxel & 1u) * 16u)) & 0xffffu
                                                                 : (pool[base + voxel / 4u] >> ((voxel & 3u) * 8u)) & 0xffu;
    return BufferRef<uint>(world.palettesReference)[chunk.paletteOffset + index];
}

GpuVoxelMaterial voxel_material(GpuVoxelWorld world, uint id)
{
    return BufferRef<GpuVoxelMaterial>(world.materialsReference)[min(id, world.materialCount - 1u)];
}

// The outward normal of a face (0..5: +X, -X, +Y, -Y, +Z, -Z).
float3 voxel_face_normal(uint face)
{
    const float sign = (face & 1u) != 0u ? -1.0 : 1.0;
    return face < 2u ? float3(sign, 0.0, 0.0) : (face < 4u ? float3(0.0, sign, 0.0) : float3(0.0, 0.0, sign));
}

// --- The walk (VoxelGpuData.cpp: InverseDirection, IntersectBox, BeginWalk, StepWalk, WalkBrick, TraceWorld) ---

float3 voxel_inverse_direction(float3 d)
{
    return float3(1.0 / (d.x != 0.0 ? d.x : 1e-30), 1.0 / (d.y != 0.0 ? d.y : 1e-30), 1.0 / (d.z != 0.0 ? d.z : 1e-30));
}

// Where the ray enters and leaves the box; axis: the slab it enters through last.
struct VoxelBoxSpan
{
    float enter;
    float exit;
    int axis;
};

VoxelBoxSpan voxel_intersect_box(float3 o, float3 invD, float3 boxMin, float3 boxMax)
{
    const float3 t0 = (boxMin - o) * invD;
    const float3 t1 = (boxMax - o) * invD;
    const float3 tn = min(t0, t1);
    const float3 tf = max(t0, t1);
    VoxelBoxSpan span;
    span.axis = tn.x >= tn.y ? (tn.x >= tn.z ? 0 : 2) : (tn.y >= tn.z ? 1 : 2);
    span.enter = tn[span.axis];
    span.exit = min(tf.x, min(tf.y, tf.z));
    return span;
}

int voxel_entered_face(int axis, float direction)
{
    return axis * 2 + (direction > 0.0 ? 1 : 0);
}

// Cells of `size` voxels; cell k covers [base + k size, base + (k + 1) size), k in [kMin, kMax].
struct VoxelWalk
{
    int3 cell;
    int3 stepDir;
    float3 tMax;
    float3 tDelta;
    float t;  // where the ray entered the current cell
    int face; // the face it entered through (-1: it started in it)
};

VoxelWalk voxel_begin_walk(float3 o, float3 d, float3 invD, float t, int enteredAxis, int3 base, float size, int3 kMin, int3 kMax)
{
    VoxelWalk walk;
    walk.t = t;
    walk.face = enteredAxis >= 0 ? voxel_entered_face(enteredAxis, d[enteredAxis]) : -1;
    const float3 p = o + d * t;
    [unroll]
    for (int a = 0; a < 3; ++a)
    {
        int k = int(floor((p[a] - float(base[a])) / size));
        if (a == enteredAxis)
            k = d[a] > 0.0 ? kMin[a] : kMax[a];
        walk.cell[a] = clamp(k, kMin[a], kMax[a]);
        walk.stepDir[a] = d[a] > 0.0 ? 1 : (d[a] < 0.0 ? -1 : 0);
        const float cellMin = float(base[a]) + float(walk.cell[a]) * size;
        walk.tMax[a] = d[a] > 0.0 ? (cellMin + size - o[a]) * invD[a] : (d[a] < 0.0 ? (cellMin - o[a]) * invD[a] : 3.0e38);
        walk.tDelta[a] = d[a] != 0.0 ? size * abs(invD[a]) : 3.0e38;
    }
    return walk;
}

// Into the next cell (ties: x, then y, then z); false once it leaves [kMin, kMax].
bool voxel_step_walk(inout VoxelWalk walk, float3 d, int3 kMin, int3 kMax)
{
    const int axis = walk.tMax.x <= walk.tMax.y ? (walk.tMax.x <= walk.tMax.z ? 0 : 2) : (walk.tMax.y <= walk.tMax.z ? 1 : 2);
    walk.t = walk.tMax[axis];
    walk.cell[axis] += walk.stepDir[axis];
    walk.tMax[axis] += walk.tDelta[axis];
    walk.face = voxel_entered_face(axis, d[axis]);
    return walk.cell[axis] >= kMin[axis] && walk.cell[axis] <= kMax[axis];
}

float voxel_walk_exit(VoxelWalk walk)
{
    return min(walk.tMax.x, min(walk.tMax.y, walk.tMax.z));
}

struct VoxelHit
{
    bool found;
    int3 cell;  // brick-local (0..7)
    int face;   // -1: the ray started in the voxel
    float t;
};

// The voxels of one brick (brick entry `entry`, its corner at `brickBase` relative to the origin voxel) from t on.
VoxelHit voxel_walk_brick(GpuVoxelWorld world, uint entry, int3 brickBase, float3 o, float3 d, float3 invD, float t, int enteredAxis, float tEnd)
{
    VoxelHit hit;
    hit.found = false;
    hit.cell = int3(0);
    hit.face = -1;
    hit.t = 0.0;
    const int3 kMin = int3(0), kMax = int3(7);
    VoxelWalk walk = voxel_begin_walk(o, d, invD, t, enteredAxis, brickBase, 1.0, kMin, kMax);
    if ((entry & VOXEL_ENTRY_UNIFORM) != 0u)
    {
        hit.found = true;
        hit.cell = walk.cell;
        hit.face = walk.face;
        hit.t = walk.t;
        return hit;
    }
    const uint poolOffset = entry & VOXEL_ENTRY_PAYLOAD;
    for (int steps = 0; steps < 24 && walk.t <= tEnd; ++steps)
    {
        if (voxel_solid(world, poolOffset, walk.cell))
        {
            hit.found = true;
            hit.cell = walk.cell;
            hit.face = walk.face;
            hit.t = walk.t;
            return hit;
        }
        if (!voxel_step_walk(walk, d, kMin, kMax))
            break;
    }
    return hit;
}

// A hit with where it is: chunk slot, the voxel's index in its chunk (x + 64 y + 4096 z), the face.
struct VoxelWorldHit
{
    bool found;
    uint slot;
    uint voxelIndex;
    int face;
    float t;
};

uint voxel_index_in_chunk(int3 local)
{
    return uint(local.x + local.y * 64 + local.z * 4096);
}

uint voxel_face_bits(int face)
{
    return face >= 0 ? uint(face) : VOXEL_FACE_INSIDE;
}

// Candidate (b): chunk grid -> bricks -> voxels, empty chunks and bricks skipped whole, stopping at maxT.
VoxelWorldHit voxel_trace_world(GpuVoxelWorld world, float3 o, float3 d, float maxT)
{
    VoxelWorldHit result;
    result.found = false;
    result.slot = 0u;
    result.voxelIndex = 0u;
    result.face = -1;
    result.t = 0.0;
    if (world.chunkCount == 0u || world.gridSize.x == 0)
        return result;
    const float3 invD = voxel_inverse_direction(d);
    const VoxelBoxSpan span = voxel_intersect_box(o, invD, float3(world.gridMin * 64 - world.originVoxel),
                                                  float3((world.gridMin + world.gridSize) * 64 - world.originVoxel));
    if (span.enter > span.exit || span.exit < 0.0 || span.enter > maxT)
        return result;
    const bool inside = span.enter < 0.0;
    const int3 gridMax = world.gridMin + world.gridSize - 1;
    VoxelWalk chunks = voxel_begin_walk(o, d, invD, inside ? 0.0 : span.enter, inside ? -1 : span.axis, -world.originVoxel, 64.0,
                                        world.gridMin, gridMax);
    const int maxChunkSteps = world.gridSize.x + world.gridSize.y + world.gridSize.z + 3;
    const BufferRef<uint> grid = BufferRef<uint>(world.gridReference);
    for (int c = 0; c < maxChunkSteps && chunks.t <= maxT; ++c)
    {
        const int3 g = chunks.cell - world.gridMin;
        const uint slot = grid[uint(g.x + world.gridSize.x * (g.y + world.gridSize.y * g.z))];
        if (slot != VOXEL_NO_CHUNK && slot < world.chunkCount) // (slots at or past the resident count are still uploading)
        {
            const int3 brickBase = chunks.cell * 64 - world.originVoxel;
            const int3 kMin = int3(0), kMax = int3(7);
            VoxelWalk bricks = voxel_begin_walk(o, d, invD, chunks.t, chunks.face >= 0 ? chunks.face / 2 : -1, brickBase, 8.0, kMin, kMax);
            for (int b = 0; b < 24 && bricks.t <= maxT; ++b)
            {
                const uint brick = uint(bricks.cell.x + bricks.cell.y * 8 + bricks.cell.z * 64);
                const uint entry = voxel_brick_entry(world, slot, brick);
                if (entry != 0u)
                {
                    const VoxelHit hit = voxel_walk_brick(world, entry, brickBase + bricks.cell * 8, o, d, invD, bricks.t,
                                                          bricks.face >= 0 ? bricks.face / 2 : -1, min(voxel_walk_exit(bricks), maxT));
                    if (hit.found)
                    {
                        if (hit.t <= maxT)
                        {
                            result.found = true;
                            result.slot = slot;
                            result.voxelIndex = voxel_index_in_chunk(bricks.cell * 8 + hit.cell);
                            result.face = hit.face;
                            result.t = hit.t;
                        }
                        return result;
                    }
                }
                if (!voxel_step_walk(bricks, d, kMin, kMax))
                    break;
            }
        }
        if (!voxel_step_walk(chunks, d, world.gridMin, gridMax))
            break;
    }
    return result;
}

// The brick of surface entry `entry` (slot << 9 | brick): its chunk slot, brick index, and its corner relative to the origin voxel.
int3 voxel_surface_brick_base(GpuVoxelWorld world, uint entry)
{
    const GpuVoxelChunk chunk = BufferRef<GpuVoxelChunk>(world.chunksReference)[entry >> 9u];
    return chunk.chunk * 64 + voxel_brick_coords(entry & 511u) * 8 - world.originVoxel;
}

// Voxel space <-> render space.
float3 voxel_to_render(GpuVoxelWorld world, float3 p)
{
    return p * world.voxelSize + world.originOffset;
}

float3 voxel_from_render(GpuVoxelWorld world, float3 p)
{
    return (p - world.originOffset) / world.voxelSize;
}

// The brick boxes' vertices (Voxel.slang brickMeshMain), shared with the fragment entries in other files (the forward lit voxels in
// Material_TransparentLit_Mesh.slang).
struct VoxelBrickVertex
{
    noperspective centroid float4 pos : SV_Position; // (centroid: DXIL wants it on SV_Position with SV_DepthLessEqual)
    float3 renderPos : TEXCOORD0;                     // the box surface point, render space
    nointerpolation uint entry : TEXCOORD1;           // slot << 9 | brick
};

// The first solid voxel of a surface brick along the ray from an eye (render space) through a point on the brick's box: its chunk slot,
// chunk-local cell, the face it was entered through (-1: the eye inside it), its render-space position and normal. false: the ray
// passes the brick.
struct VoxelSurfaceHit
{
    uint slot;
    int3 local;
    int face;
    float3 renderPos;
    float3 normal;
};

bool voxel_hit_from_eye(GpuVoxelWorld world, uint surfaceEntry, float3 eyeRender, float3 throughRender, out VoxelSurfaceHit result)
{
    result = (VoxelSurfaceHit)0;
    const float3 o = voxel_from_render(world, eyeRender);
    const float3 d = (throughRender - eyeRender) / world.voxelSize;
    const uint slot = surfaceEntry >> 9u;
    const uint brick = surfaceEntry & 511u;
    const uint entry = voxel_brick_entry(world, slot, brick);
    if (entry == 0u)
        return false;
    const int3 base = voxel_surface_brick_base(world, surfaceEntry);
    const float3 invD = voxel_inverse_direction(d);
    const VoxelBoxSpan span = voxel_intersect_box(o, invD, float3(base), float3(base + 8));
    if (span.enter > span.exit || span.exit < 0.0)
        return false;
    const VoxelHit hit = voxel_walk_brick(world, entry, base, o, d, invD, max(span.enter, 0.0), span.enter < 0.0 ? -1 : span.axis, span.exit);
    if (!hit.found)
        return false;
    result.slot = slot;
    result.local = voxel_brick_coords(brick) * 8 + hit.cell;
    result.face = hit.face;
    result.renderPos = voxel_to_render(world, o + d * hit.t);
    result.normal = hit.face >= 0 ? voxel_face_normal(uint(hit.face)) : -normalize(d); // (the eye inside the voxel: facing it)
    return true;
}

// A render-space point's depth in the view (reverse Z): with the jittered projection, or without it (jitterFree).
float voxel_view_depth(UniformBufferObject ubo, float3 renderPos, bool jitterFree)
{
    const float4 clip = mul(mul(jitterFree ? ubo.nonJitteredProj : ubo.proj, ubo.view), float4(renderPos, 1.0));
    return clip.w > 1e-6 ? clip.z / clip.w : 1.0;
}

// --- Sky visibility (VX3; Gpu::ComputeSkyLight, the plan's "underground darkness in the raster preset") ----------------------------
// A brick's sky light byte (0..15; VOXEL_SKY_SOLID for a solid brick); outside the chunk grid or in a missing chunk the open sky (15).
static const uint VOXEL_SKY_SOLID = 255u;

uint voxel_sky_brick(GpuVoxelWorld world, int3 brick) // brick: world brick coordinates (world voxel / 8)
{
    const int3 chunk = brick >> 3; // (arithmetic shift: floor for negative bricks too)
    const int3 g = chunk - world.gridMin;
    if (any(g < 0) || any(g >= world.gridSize))
        return 15u;
    const uint slot = BufferRef<uint>(world.gridReference)[uint(g.x + world.gridSize.x * (g.y + world.gridSize.y * g.z))];
    if (slot == VOXEL_NO_CHUNK || slot >= world.chunkCount)
        return 15u;
    const int3 local = brick - chunk * 8;
    const uint index = uint(local.x + local.y * 8 + local.z * 64);
    const uint word = BufferRef<uint>(world.skyLightReference)[slot * 128u + (index >> 2u)];
    return (word >> ((index & 3u) * 8u)) & 0xffu;
}

// How much of the sky's light reaches a surface point (render space, normal n): 1 in the open, 0 deep in a closed cave. The bricks'
// sky light (80 cm at 10 cm voxels) filtered trilinearly around the point half a brick out along the normal, solid bricks left out
// (a surface lies against them); squared, so the light fades in like Minecraft's light levels. 1 without sky light data or switched
// off (GpuVoxelWorld::skyVisibility).
float voxel_sky_visibility(GpuVoxelWorld world, float3 renderPos, float3 n)
{
    if (world.skyVisibility == 0u || world.skyLightReference == 0ull)
        return 1.0;
    const float3 voxel = voxel_from_render(world, renderPos) + n * 4.0 + float3(world.originVoxel);
    const float3 brickPos = voxel / 8.0 - 0.5;
    const int3 base = int3(floor(brickPos));
    const float3 f = brickPos - float3(base);
    float sum = 0.0;
    float weights = 0.0;
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const int3 offset = int3(int(corner & 1u), int((corner >> 1u) & 1u), int(corner >> 2u));
        const uint light = voxel_sky_brick(world, base + offset);
        if (light == VOXEL_SKY_SOLID)
            continue;
        const float3 w3 = lerp(1.0 - f, f, float3(offset));
        const float w = w3.x * w3.y * w3.z;
        sum += w * float(light);
        weights += w;
    }
    if (weights <= 1e-5)
        return 0.0; // (every brick around solid: inside the rock)
    const float visibility = saturate(sum / weights / 15.0);
    return visibility * visibility;
}

