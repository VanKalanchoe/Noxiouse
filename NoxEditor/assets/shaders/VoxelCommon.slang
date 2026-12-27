#pragma once
// The voxel world's data and its ray walk (docs/plans/Voxel_Plan_2026-11.md §5, VX2; the layout in shaderIO.h, GpuVoxelWorld). Included by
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
    return BufferRef<uint>(world.brickTableReference)[slot * VOXEL_BRICK_TABLE_STRIDE + brick];
}

// --- Brick mips (VX6 part 2; VoxelGpuData.h BrickLod / BrickOrigin / BrickExtent / ChunkLod -- the same arithmetic) ---
// Brick index 0..511: the chunk's bricks; 512..575: its LOD 1 bricks (4^3, cells of 2^3 voxels); 576..583: its LOD 2 bricks (2^3, cells
// of 4^3 voxels). Every brick is 8^3 cells.
uint voxel_brick_lod(uint index)
{
    return index < 512u ? 0u : (index < 576u ? 1u : 2u);
}

// A brick's corner in its chunk, in voxels.
int3 voxel_brick_origin(uint index)
{
    const uint lod = voxel_brick_lod(index);
    const uint n = 8u >> lod;
    const uint i = index - (lod == 0u ? 0u : (lod == 1u ? 512u : 576u));
    return int3(int(i % n), int((i / n) % n), int(i / (n * n))) * int(8u << lod);
}

// A brick's edge in voxels (8, 16, 32).
int voxel_brick_extent(uint index)
{
    return int(8u << voxel_brick_lod(index));
}

uint voxel_lod_brick_index(uint lod, int3 coords)
{
    const uint n = 8u >> lod;
    return (lod == 0u ? 0u : (lod == 1u ? 512u : 576u)) + uint(coords.x) + uint(coords.y) * n + uint(coords.z) * n * n;
}

float voxel_chunk_lod_distance(GpuVoxelWorld world, int3 chunk)
{
    const float3 boxMin = float3(chunk * 64 - world.originVoxel);
    const float3 boxMax = boxMin + 64.0;
    return length(max(max(boxMin - world.lodEye, world.lodEye - boxMax), float3(0.0)));
}

// The level chunk `chunk` (chunk coordinates) is drawn with in a view that takes one level: the distance from the camera's point to its
// box against the two LOD distances (Gpu::ChunkLod).
uint voxel_chunk_lod(GpuVoxelWorld world, int3 chunk)
{
    const float distance = voxel_chunk_lod_distance(world, chunk);
    return distance >= world.lod2Distance ? 2u : (distance >= world.lod1Distance ? 1u : 0u);
}

// The camera's views: `level` and how far the chunk has faded towards level + 1 (0..1). Each fade spans half the LOD distance, centred on
// it (Gpu::ChunkLodFade) -- so where `fade` passes 0.5 is where voxel_chunk_lod switches.
void voxel_chunk_lod_fade(GpuVoxelWorld world, int3 chunk, out uint level, out float fade)
{
    const float distance = voxel_chunk_lod_distance(world, chunk);
    const float fade1 = saturate((distance - world.lod1Distance * 0.75) / (world.lod1Distance * 0.5));
    const float fade2 = saturate((distance - world.lod2Distance * 0.75) / (world.lod2Distance * 0.5));
    if (fade2 >= 1.0)
    {
        level = 2u;
        fade = 0.0;
    }
    else if (fade2 > 0.0)
    {
        level = 1u;
        fade = fade2;
    }
    else if (fade1 >= 1.0)
    {
        level = 1u;
        fade = 0.0;
    }
    else
    {
        level = 0u;
        fade = fade1;
    }
}

// Does brick level `brickLevel` of chunk `chunk` draw this pixel? Its chunk's two levels split the pixels by a dither (interleaved gradient
// noise, moved every frame): the finer level where the noise is at least the fade, the coarser one where it is below -- every pixel exactly
// one of them. A chunk not fading: its one level everywhere.
bool voxel_lod_fade_keep(GpuVoxelWorld world, int3 chunk, uint brickLevel, float2 pixel)
{
    uint level;
    float fade;
    voxel_chunk_lod_fade(world, chunk, level, fade);
    if (fade <= 0.0)
        return true;
    const float2 p = floor(pixel) + 5.588238 * float(world.lodFrame & 63u);
    const float noise = frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
    return brickLevel == level ? noise >= fade : noise < fade;
}

bool voxel_entry_fade_keep(GpuVoxelWorld world, uint surfaceEntry, float2 pixel)
{
    const int3 chunk = BufferRef<GpuVoxelChunk>(world.chunksReference)[surfaceEntry >> VOXEL_SURFACE_SHIFT].chunk;
    return voxel_lod_fade_keep(world, chunk, voxel_brick_lod(surfaceEntry & ((1u << VOXEL_SURFACE_SHIFT) - 1u)), pixel);
}

// Surface list entries: slot << VOXEL_SURFACE_SHIFT | brick index.
uint voxel_entry_slot(uint surfaceEntry)
{
    return surfaceEntry >> VOXEL_SURFACE_SHIFT;
}

uint voxel_entry_brick(uint surfaceEntry)
{
    return surfaceEntry & ((1u << VOXEL_SURFACE_SHIFT) - 1u);
}

// A full brick's occupancy bit for brick-local voxel `local` (0..7).
bool voxel_solid(GpuVoxelWorld world, uint poolOffset, int3 local)
{
    const uint bit = uint(local.y * 8 + local.x);
    const uint word = BufferRef<uint>(world.poolReference)[poolOffset + uint(local.z) * 2u + (bit >> 5u)];
    return ((word >> (bit & 31u)) & 1u) != 0u;
}

// The chunk palette index of voxel `voxel` (0..511) of the full brick at `brick` in the pool (VoxelGpuData.h BrickPaletteIndex, the same
// arithmetic): the solid voxels before it are counted, their entries lie back to back behind the brick's palette. 0: air.
uint voxel_brick_palette_index(GpuVoxelWorld world, uint brick, uint voxel)
{
    const BufferRef<uint> pool = BufferRef<uint>(world.poolReference);
    const uint word = voxel >> 5u, bit = voxel & 31u, pair = voxel >> 7u;
    const uint solid = pool[brick + word];
    if (((solid >> bit) & 1u) == 0u)
        return 0u;
    const uint header = pool[brick + VOXEL_MASK_WORDS], width = header >> VOXEL_BRICK_WIDTH_SHIFT;
    const uint palette = brick + VOXEL_MASK_WORDS + 1u;
    if (width == 0u)
        return pool[palette] & 0xffffu;
    uint rank = pair == 0u ? 0u : (header >> (9u * (pair - 1u))) & 0x1ffu;
    for (uint i = pair * 4u; i < word; ++i)
        rank += countbits(pool[brick + i]);
    rank += countbits(solid & ((1u << bit) - 1u));
    const uint bits = 1u << (width - 1u), at = rank * bits;
    const uint paletteWords = width == 3u ? 8u : (width >= 4u ? 0u : width); // (1 word for 2 kinds, 2 for 4)
    const uint entry = (pool[palette + paletteWords + at / 32u] >> (at & 31u)) & ((1u << bits) - 1u);
    return width >= 4u ? entry : (pool[palette + entry / 2u] >> ((entry & 1u) * 16u)) & 0xffffu;
}

// The material id of chunk-local voxel `local` (0..63) of chunk slot `slot` -- at level `lod` (VX6 brick mips) the cell holding it; 0 is
// air.
uint voxel_material_id_lod(GpuVoxelWorld world, uint slot, int3 local, uint lod)
{
    const int3 cell = local >> int(lod); // (in the level's cells: 0..63, 0..31 or 0..15)
    const uint entry = voxel_brick_entry(world, slot, voxel_lod_brick_index(lod, cell >> 3));
    if (entry == 0u)
        return 0u;
    if ((entry & VOXEL_ENTRY_UNIFORM) != 0u)
        return entry & 0xffffu;
    const GpuVoxelChunk chunk = BufferRef<GpuVoxelChunk>(world.chunksReference)[slot];
    const uint voxel = uint((cell.x & 7) + (cell.y & 7) * 8 + (cell.z & 7) * 64);
    return BufferRef<uint>(world.palettesReference)[chunk.paletteOffset + voxel_brick_palette_index(world, entry & VOXEL_ENTRY_PAYLOAD, voxel)];
}

uint voxel_material_id(GpuVoxelWorld world, uint slot, int3 local)
{
    return voxel_material_id_lod(world, slot, local, 0u);
}

GpuVoxelMaterial voxel_material(GpuVoxelWorld world, uint id)
{
    return BufferRef<GpuVoxelMaterial>(world.materialsReference)[min(id, world.materialCount - 1u)];
}

#ifdef NOX_VOXEL_RAYS
// Axis 0, 1 or 2 as a mask: components are picked and written through it, with select() and never by a computed index (v[axis]) or a chain
// of branches (axis == 0 ? ... : axis == 1 ? ...). In the ray traced glass (Material_TransparentLit_Mesh's voxel version) such three-way
// choices lost the graphics device on NVIDIA (driver 610.88): every crash report ("Shader Instruction Error") that could be mapped to the
// source ended at one, and rewriting only some of them moved the crash to another. Keep the ray code free of them.
bool3 voxel_axis_mask(int axis)
{
    return bool3(axis == 0, axis == 1, axis == 2);
}

float voxel_axis_value(float3 v, int axis)
{
    return select(axis == 0, v.x, select(axis == 1, v.y, v.z));
}
#endif

// The outward normal of a face (0..5: +X, -X, +Y, -Y, +Z, -Z).
float3 voxel_face_normal(uint face)
{
    const float sign = (face & 1u) != 0u ? -1.0 : 1.0;
#ifdef NOX_VOXEL_RAYS
    return sign * select(voxel_axis_mask(int(face >> 1u)), float3(1.0), float3(0.0));
#else
    return face < 2u ? float3(sign, 0.0, 0.0) : (face < 4u ? float3(0.0, sign, 0.0) : float3(0.0, 0.0, sign));
#endif
}

// --- Block textures (VoxelMaterial Top / Side / Bottom; the chunk meshes' UVs: VoxelChunkMesher.cpp FaceTexture / FaceUV) ---

// A face's texture slot: Top on +Y, Bottom on -Y, Side on the others (the renderer filled Top and Bottom with Side where they have none;
// 0xFFFFFFFF: none -- the base colour).
uint voxel_face_texture(GpuVoxelMaterial material, uint face)
{
#ifdef NOX_VOXEL_RAYS
    return select(face == 2u, material.topTexture, select(face == 3u, material.bottomTexture, material.sideTexture));
#else
    return face == 2u ? material.topTexture : (face == 3u ? material.bottomTexture : material.sideTexture);
#endif
}

// A face's texture coordinates at a point (voxel units): the face's two axes, a side texture upright and not mirrored seen from outside;
// one texture per voxel face (the sampler repeats).
float2 voxel_face_uv(uint face, float3 p)
{
    switch (face)
    {
    case 0u: return float2(-p.z, -p.y);
    case 1u: return float2(p.z, -p.y);
    case 2u: return float2(p.x, p.z);
    case 3u: return float2(p.x, -p.z);
    case 4u: return float2(p.x, -p.y);
    default: return float2(-p.x, -p.y);
    }
}

// The surface colour at a voxel face point: the face's block texture where the material has one (it replaces the base colour), else the
// base colour. voxelPos: voxel units (relative to originVoxel -- whole voxels, so the texture lines up as in absolute coordinates);
// pixelVoxels: how many voxels one pixel covers there (the mip level: texels per pixel).
float3 voxel_surface_color(UniformBufferObject ubo, GpuVoxelMaterial material, uint face, float3 voxelPos, float pixelVoxels,
                           bool allowVirtualTextures = true)
{
    const uint texture = face < 6u ? voxel_face_texture(material, face) : 0xFFFFFFFFu;
    if (texture == 0xFFFFFFFFu)
        return material.baseColor.rgb;
    uint width, height;
    MaterialTextureSize(ubo, texture, width, height, allowVirtualTextures);
    const float lod = log2(max(pixelVoxels * float(max(width, height)), 1e-6));
    const SamplerState samp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_REPEAT, 0));
    return SampleMaterialTextureLevel(ubo, texture, samp, frac(voxel_face_uv(face, voxelPos)), max(lod, 0.0), allowVirtualTextures).rgb;
}

// --- Corner ambient occlusion (the block look; the chunk meshes bake the same per vertex: VoxelChunkMesher.cpp CornerLevels) ---

// World voxel `voxel` (absolute) solid at full detail; outside the grid or in a missing chunk: air.
bool voxel_occupied(GpuVoxelWorld world, int3 voxel)
{
    const int3 chunk = voxel >> 6; // (arithmetic shift: floor for negative voxels too)
    const int3 g = chunk - world.gridMin;
    if (any(g < 0) || any(g >= world.gridSize))
        return false;
    const uint slot = BufferRef<uint>(world.gridReference)[uint(g.x + world.gridSize.x * (g.y + world.gridSize.y * g.z))];
    if (slot == VOXEL_NO_CHUNK || slot >= world.chunkCount)
        return false;
    const int3 local = voxel - chunk * 64;
    const uint entry = voxel_brick_entry(world, slot, voxel_lod_brick_index(0u, local >> 3));
    if (entry == 0u)
        return false;
    if ((entry & VOXEL_ENTRY_UNIFORM) != 0u)
        return true;
    return voxel_solid(world, entry & VOXEL_ENTRY_PAYLOAD, local & 7);
}

// A coarse level's cell (VX6 brick mips: lod 1 cells of 2^3 voxels, lod 2 of 4^3; `cell` in that level's cells, absolute) solid -- read
// from its chunk's coarse bricks, as the coarse walk sees it; lod 0: voxel_occupied. Outside the grid or in a missing chunk: air.
bool voxel_occupied_lod(GpuVoxelWorld world, int3 cell, uint lod)
{
    if (lod == 0u)
        return voxel_occupied(world, cell);
    const int perChunk = 64 >> int(lod);                 // cells along a chunk
    const int3 chunk = (cell << int(lod)) >> 6;           // (arithmetic shifts: floor for negative cells too)
    const int3 g = chunk - world.gridMin;
    if (any(g < 0) || any(g >= world.gridSize))
        return false;
    const uint slot = BufferRef<uint>(world.gridReference)[uint(g.x + world.gridSize.x * (g.y + world.gridSize.y * g.z))];
    if (slot == VOXEL_NO_CHUNK || slot >= world.chunkCount)
        return false;
    const int3 local = cell - chunk * perChunk;
    const uint entry = voxel_brick_entry(world, slot, voxel_lod_brick_index(lod, local >> 3));
    if (entry == 0u)
        return false;
    if ((entry & VOXEL_ENTRY_UNIFORM) != 0u)
        return true;
    return voxel_solid(world, entry & VOXEL_ENTRY_PAYLOAD, local & 7);
}

// A face corner's light level (0..3, as Minecraft's smooth lighting): two solid sides close it (0), else 3 less each solid side and the
// solid diagonal.
float voxel_corner_level(bool side1, bool side2, bool corner)
{
    return (side1 && side2) ? 0.0 : 3.0 - float(side1) - float(side2) - float(corner);
}

// The occlusion at a point of face `face` of world voxel `voxel` (absolute): the four corner levels from the voxels in front of the face
// (the face's plane moved one voxel out), bilinear over the face at `inFace` (0..1 along the face's u and v axes), 1 - strength x the
// darkness. 1 when switched off.
float voxel_corner_occlusion(GpuVoxelWorld world, int3 voxel, uint face, float2 inFace, uint lod = 0u)
{
    // (lod > 0: `voxel` is a coarse level's cell, its neighbours read at that level -- far away the cells' corners darken as the voxels'
    // do near; inFace on the cell's face)
    if (world.cornerOcclusion <= 0.0 || face >= 6u)
        return 1.0;
    const int d = int(face >> 1u), u = (d + 1) % 3, v = (d + 2) % 3;
    int3 n = int3(0, 0, 0), eu = int3(0, 0, 0), ev = int3(0, 0, 0);
    n[d] = (face & 1u) != 0u ? -1 : 1;
    eu[u] = 1;
    ev[v] = 1;
    const int3 q = voxel + n;
    const bool u0 = voxel_occupied_lod(world, q - eu, lod), u1 = voxel_occupied_lod(world, q + eu, lod);
    const bool v0 = voxel_occupied_lod(world, q - ev, lod), v1 = voxel_occupied_lod(world, q + ev, lod);
    const float a00 = voxel_corner_level(u0, v0, voxel_occupied_lod(world, q - eu - ev, lod));
    const float a10 = voxel_corner_level(u1, v0, voxel_occupied_lod(world, q + eu - ev, lod));
    const float a11 = voxel_corner_level(u1, v1, voxel_occupied_lod(world, q + eu + ev, lod));
    const float a01 = voxel_corner_level(u0, v1, voxel_occupied_lod(world, q - eu + ev, lod));
    const float2 t = saturate(inFace);
    const float level = lerp(lerp(a00, a10, t.x), lerp(a01, a11, t.x), t.y);
    return 1.0 - world.cornerOcclusion * (3.0 - level) / 3.0;
}

// Occupancy of a level's cells for many tests close together: the last brick's entry is kept, most tests need no other one.
struct VoxelCellReader
{
    int3 brick;
    uint entry;
};
bool voxel_cell_solid(GpuVoxelWorld world, int3 cell, uint lod, inout VoxelCellReader reader)
{
    const int3 brick = cell >> 3; // (a brick is 8^3 cells at every level)
    if (any(brick != reader.brick))
    {
        reader.brick = brick;
        reader.entry = 0u;
        const int3 chunk = brick >> (3 - int(lod));
        const int3 g = chunk - world.gridMin;
        if (all(g >= 0) && all(g < world.gridSize))
        {
            const uint slot = BufferRef<uint>(world.gridReference)[uint(g.x + world.gridSize.x * (g.y + world.gridSize.y * g.z))];
            if (slot != VOXEL_NO_CHUNK && slot < world.chunkCount)
                reader.entry = voxel_brick_entry(world, slot, voxel_lod_brick_index(lod, brick - chunk * (8 >> int(lod))));
        }
    }
    if (reader.entry == 0u)
        return false;
    return (reader.entry & VOXEL_ENTRY_UNIFORM) != 0u || voxel_solid(world, reader.entry & VOXEL_ENTRY_PAYLOAD, cell & 7);
}

// How open the space in front of a face's corner is (0..1): twelve fixed rays from the corner over the half-space, each as open as it gets
// far before a solid cell. The rays depend on the corner alone, so the faces sharing it agree, and nothing changes with the camera.
float voxel_corner_openness(GpuVoxelWorld world, float3 corner, int d, float side, uint lod, float reach, inout VoxelCellReader reader)
{
    // Around the normal: eight low rays (30 degrees up) and four high ones (60), none along the cells' borders. Cosine weights.
    static const float2 around[12] = { float2(0.80010, 0.33141), float2(0.33141, 0.80010), float2(-0.33141, 0.80010), float2(-0.80010, 0.33141),
                                       float2(-0.80010, -0.33141), float2(-0.33141, -0.80010), float2(0.33141, -0.80010), float2(0.80010, -0.33141),
                                       float2(0.35355, 0.35355), float2(-0.35355, 0.35355), float2(-0.35355, -0.35355), float2(0.35355, -0.35355) };
    float open = 0.0;
    for (int i = 0; i < 12; ++i)
    {
        const float up = i < 8 ? 0.5 : 0.86603;
        float3 direction;
        direction[d] = up * side;
        direction[(d + 1) % 3] = around[i].x;
        direction[(d + 2) % 3] = around[i].y;
        float rayOpen = 1.0;
        for (float t = 0.75; t < reach; t = t * 1.25 + 0.6) // (steps grow: a far cell matters less)
        {
            if (voxel_cell_solid(world, int3(floor(corner + direction * t)), lod, reader))
            {
                rayOpen = t / reach;
                break;
            }
        }
        open += rayOpen * up;
    }
    return open / (8.0 * 0.5 + 4.0 * 0.86603);
}

uint voxel_occlusion_hash(uint seed, int3 corner, uint what, uint version)
{
    uint h = seed;
    const uint words[5] = { uint(corner.x), uint(corner.y), uint(corner.z), what, version };
    for (int i = 0; i < 5; ++i)
    {
        h = (h ^ words[i]) * 0x9E3779B1u;
        h ^= h >> 15u;
        h *= 0x85EBCA77u;
        h ^= h >> 13u;
    }
    return h;
}

// voxel_corner_openness through the cache (GpuVoxelWorld::occlusionCacheReference). An entry is one word, so pixels writing the same corner
// at once write the same value; a corner that finds no entry traces its rays, whatever the cache holds: the picture never depends on it.
float voxel_corner_openness_cached(GpuVoxelWorld world, int3 corner, uint face, uint lod, float reach, uint version, inout VoxelCellReader reader)
{
    const int d = int(face >> 1u);
    const float side = (face & 1u) != 0u ? -1.0 : 1.0;
    if (world.occlusionCacheReference == 0)
        return voxel_corner_openness(world, float3(corner), d, side, lod, reach, reader);
    RWBufferRef<uint> cache = RWBufferRef<uint>(world.occlusionCacheReference);
    const uint what = face | (lod << 3u);
    const uint bucket = (voxel_occlusion_hash(0x27D4EB2Fu, corner, what, version) & (VOXEL_OCCLUSION_BUCKETS - 1u)) * 4u;
    const uint print = (voxel_occlusion_hash(0x165667B1u, corner, what, version) | 1u) << 7u; // (never 0: an empty entry)
    for (uint i = 0u; i < 4u; ++i)
    {
        const uint entry = cache.Load(bucket + i);
        if ((entry & ~0x7Fu) == print)
            return float(entry & 0x7Fu) / 127.0;
    }
    const uint value = uint(voxel_corner_openness(world, float3(corner), d, side, lod, reach, reader) * 127.0 + 0.5);
    // (any of the four, another one every frame: corners no longer seen make room for those that are)
    cache.Store(bucket + ((world.lodFrame + (print >> 8u)) & 3u), print | value);
    return float(value) / 127.0; // (as it will be read)
}

// The traced occlusion at a point of a face: its four corners' openness, bilinear over the face (as voxel_corner_occlusion).
float voxel_traced_occlusion(GpuVoxelWorld world, int3 voxel, uint face, float2 inFace, uint lod = 0u)
{
    const float reach = world.tracedOcclusionDistance / float(1u << lod);
    if (world.tracedOcclusion <= 0.0 || face >= 6u || reach <= 0.75)
        return 1.0;
    const int d = int(face >> 1u), u = (d + 1) % 3, v = (d + 2) % 3;
    uint version = 0u;
    if (world.occlusionVersionsReference != 0)
    {
        const int3 region = (voxel << int(lod)) >> int(VOXEL_OCCLUSION_REGION_SHIFT);
        const uint3 at = uint3(region) & uint3(VOXEL_OCCLUSION_REGIONS_XZ - 1u, VOXEL_OCCLUSION_REGIONS_Y - 1u, VOXEL_OCCLUSION_REGIONS_XZ - 1u);
        version = BufferRef<uint>(world.occlusionVersionsReference)[at.x + VOXEL_OCCLUSION_REGIONS_XZ * (at.z + VOXEL_OCCLUSION_REGIONS_XZ * at.y)] ^
                  world.occlusionEpoch;
    }
    VoxelCellReader reader;
    reader.brick = int3(0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF);
    reader.entry = 0u;
    float openness[4];
    for (int i = 0; i < 4; ++i)
    {
        int3 corner = voxel;
        corner[d] += (face & 1u) != 0u ? 0 : 1;
        corner[u] += i & 1;
        corner[v] += i >> 1;
        openness[i] = voxel_corner_openness_cached(world, corner, face, lod, reach, version, reader);
    }
    const float2 t = saturate(inFace);
    const float open = lerp(lerp(openness[0], openness[1], t.x), lerp(openness[2], openness[3], t.x), t.y);
    return 1.0 - world.tracedOcclusion * (1.0 - open);
}

// The point's place on its face (0..1 along the face's u and v axes; u = (d + 1) % 3, v = (d + 2) % 3): voxelPos in voxel units relative
// to originVoxel, voxel the absolute voxel.
float2 voxel_in_face(GpuVoxelWorld world, int3 voxel, uint face, float3 voxelPos)
{
    const float3 inVoxel = voxelPos - float3(voxel - world.originVoxel);
    const int d = int(min(face, 5u) >> 1u);
    return float2(inVoxel[(d + 1) % 3], inVoxel[(d + 2) % 3]);
}
// The same on a coarse level's cell (`cell` in that level's cells: its edge is 2^lod voxels).
float2 voxel_in_cell_face(GpuVoxelWorld world, int3 cell, uint lod, uint face, float3 voxelPos)
{
    const float size = float(1u << lod);
    const float3 inCell = (voxelPos - float3((cell << int(lod)) - world.originVoxel)) / size;
    const int d = int(min(face, 5u) >> 1u);
    return float2(inCell[(d + 1) % 3], inCell[(d + 2) % 3]);
}

// How many voxels a camera pixel covers at renderPos on a face with normal n (the slant stretches it, up to 4x).
float voxel_pixel_voxels(UniformBufferObject ubo, GpuVoxelWorld world, float3 renderPos, float3 n, float viewportHeight)
{
    const float yScale = max(abs(ubo.nonJitteredProj[1][1]), 1e-6);
    const bool orthographic = ubo.nonJitteredProj[3][3] > 0.5;
    const float3 toEye = ubo.cameraWorldPos.xyz - renderPos;
    const float distance = length(toEye);
    const float height = orthographic ? 2.0 / yScale : 2.0 * distance / yScale;
    const float slant = max(abs(dot(n, toEye / max(distance, 1e-6))), 0.25);
    return height / max(viewportHeight, 1.0) / max(world.voxelSize, 1e-6) / slant;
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
#ifdef NOX_VOXEL_RAYS
    span.axis = select(tn.x >= tn.y, select(tn.x >= tn.z, 0, 2), select(tn.y >= tn.z, 1, 2));
    span.enter = voxel_axis_value(tn, span.axis);
#else
    span.axis = tn.x >= tn.y ? (tn.x >= tn.z ? 0 : 2) : (tn.y >= tn.z ? 1 : 2);
    span.enter = tn[span.axis];
#endif
    span.exit = min(tf.x, min(tf.y, tf.z));
    return span;
}

int voxel_entered_face(int axis, float direction)
{
#ifdef NOX_VOXEL_RAYS
    return axis * 2 + select(direction > 0.0, 1, 0);
#else
    return axis * 2 + (direction > 0.0 ? 1 : 0);
#endif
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
#ifdef NOX_VOXEL_RAYS
    walk.face = enteredAxis >= 0 ? voxel_entered_face(enteredAxis, voxel_axis_value(d, enteredAxis)) : -1;
#else
    walk.face = enteredAxis >= 0 ? voxel_entered_face(enteredAxis, d[enteredAxis]) : -1;
#endif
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
#ifdef NOX_VOXEL_RAYS
    const int axis = select(walk.tMax.x <= walk.tMax.y, select(walk.tMax.x <= walk.tMax.z, 0, 2), select(walk.tMax.y <= walk.tMax.z, 1, 2));
    const bool3 along = voxel_axis_mask(axis);
    walk.t = voxel_axis_value(walk.tMax, axis);
    walk.cell = select(along, walk.cell + walk.stepDir, walk.cell);
    walk.tMax = select(along, walk.tMax + walk.tDelta, walk.tMax);
    walk.face = voxel_entered_face(axis, voxel_axis_value(d, axis));
    return all(select(along, walk.cell >= kMin && walk.cell <= kMax, bool3(true)));
#else
    const int axis = walk.tMax.x <= walk.tMax.y ? (walk.tMax.x <= walk.tMax.z ? 0 : 2) : (walk.tMax.y <= walk.tMax.z ? 1 : 2);
    walk.t = walk.tMax[axis];
    walk.cell[axis] += walk.stepDir[axis];
    walk.tMax[axis] += walk.tDelta[axis];
    walk.face = voxel_entered_face(axis, d[axis]);
    return walk.cell[axis] >= kMin[axis] && walk.cell[axis] <= kMax[axis];
#endif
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

// The cells of one brick (brick entry `entry`, its corner at `brickBase` relative to the origin voxel, cells of `cellSize` voxels: 1, or 2
// and 4 for the brick mips) from t on; hit.cell in cells.
VoxelHit voxel_walk_brick(GpuVoxelWorld world, uint entry, int3 brickBase, float3 o, float3 d, float3 invD, float t, int enteredAxis, float tEnd,
                          float cellSize = 1.0)
{
    VoxelHit hit;
    hit.found = false;
    hit.cell = int3(0);
    hit.face = -1;
    hit.t = 0.0;
    const int3 kMin = int3(0), kMax = int3(7);
    VoxelWalk walk = voxel_begin_walk(o, d, invD, t, enteredAxis, brickBase, cellSize, kMin, kMax);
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

// A hit with where it is: chunk slot, the voxel's index in its chunk (x + 64 y + 4096 z; a coarse cell: its lowest corner), the face, the
// brick level it was found at (VX6: 0 full detail, 1 and 2 the brick mips).
struct VoxelWorldHit
{
    bool found;
    uint slot;
    uint voxelIndex;
    int face;
    float t;
    uint lod;
};

// The level a chunk is traced at for a camera pixel (Compute Rays, VX6 part 5): as the Brick Boxes draw it -- voxel_chunk_lod, and in a
// fade band the pixels split between the two levels by the same dither (voxel_lod_fade_keep), so both candidates look alike.
uint voxel_chunk_pixel_lod(GpuVoxelWorld world, int3 chunk, float2 pixel)
{
    uint level;
    float fade;
    voxel_chunk_lod_fade(world, chunk, level, fade);
    if (fade <= 0.0)
        return level;
    return voxel_lod_fade_keep(world, chunk, level, pixel) ? level : level + 1u;
}

uint voxel_index_in_chunk(int3 local)
{
    return uint(local.x + local.y * 64 + local.z * 4096);
}

uint voxel_face_bits(int face)
{
    return face >= 0 ? uint(face) : VOXEL_FACE_INSIDE;
}

// Candidate (b): chunk grid -> bricks -> voxels, empty chunks and bricks skipped whole, stopping at maxT. With `lod` (a camera pixel at
// `pixel`) each chunk is walked at the brick level it is drawn at (VX6 part 5: 8^3 bricks of 8^3 voxels, 4^3 of 16^3 voxels in cells of
// 2^3, or 2^3 of 32^3 in cells of 4^3 -- far fewer steps far away); without, at full detail.
VoxelWorldHit voxel_trace_world(GpuVoxelWorld world, float3 o, float3 d, float maxT, bool lod = false, float2 pixel = float2(0.0, 0.0))
{
    VoxelWorldHit result;
    result.found = false;
    result.slot = 0u;
    result.voxelIndex = 0u;
    result.face = -1;
    result.t = 0.0;
    result.lod = 0u;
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
            const int3 chunkBase = chunks.cell * 64 - world.originVoxel;
            const uint level = lod ? min(voxel_chunk_pixel_lod(world, chunks.cell, pixel), 2u) : 0u;
            const int bricksPerAxis = 8 >> int(level), brickSize = 8 << int(level), cellSize = 1 << int(level);
            const int3 kMin = int3(0), kMax = int3(bricksPerAxis - 1);
            VoxelWalk bricks = voxel_begin_walk(o, d, invD, chunks.t, chunks.face >= 0 ? chunks.face / 2 : -1, chunkBase, float(brickSize), kMin, kMax);
            for (int b = 0; b < 24 && bricks.t <= maxT; ++b)
            {
                const uint entry = voxel_brick_entry(world, slot, voxel_lod_brick_index(level, bricks.cell));
                if (entry != 0u)
                {
                    const VoxelHit hit = voxel_walk_brick(world, entry, chunkBase + bricks.cell * brickSize, o, d, invD, bricks.t,
                                                          bricks.face >= 0 ? bricks.face / 2 : -1, min(voxel_walk_exit(bricks), maxT), float(cellSize));
                    if (hit.found)
                    {
                        if (hit.t <= maxT)
                        {
                            result.found = true;
                            result.slot = slot;
                            result.voxelIndex = voxel_index_in_chunk(bricks.cell * brickSize + hit.cell * cellSize);
                            result.face = hit.face;
                            result.t = hit.t;
                            result.lod = level;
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

// The brick of surface entry `entry` (voxel_entry_slot / voxel_entry_brick): its corner relative to the origin voxel; its edge in voxels.
int3 voxel_surface_brick_base(GpuVoxelWorld world, uint entry)
{
    const GpuVoxelChunk chunk = BufferRef<GpuVoxelChunk>(world.chunksReference)[voxel_entry_slot(entry)];
    return chunk.chunk * 64 + voxel_brick_origin(voxel_entry_brick(entry)) - world.originVoxel;
}

int voxel_surface_brick_extent(uint entry)
{
    return voxel_brick_extent(voxel_entry_brick(entry));
}

// The first solid cell of a surface brick along the ray o + d t (voxel units relative to the origin voxel): its chunk slot, the chunk-local
// voxel of the cell's lowest corner, the level, the face it was entered through (-1: the ray started in it) and t. false: the ray passes it.
struct VoxelBrickRayHit
{
    uint slot;
    int3 local;
    uint lod;
    int face;
    float t;
};

bool voxel_brick_ray(GpuVoxelWorld world, uint surfaceEntry, float3 o, float3 d, out VoxelBrickRayHit result)
{
    result = (VoxelBrickRayHit)0;
    const uint slot = voxel_entry_slot(surfaceEntry);
    const uint brick = voxel_entry_brick(surfaceEntry);
    const uint entry = voxel_brick_entry(world, slot, brick);
    if (entry == 0u)
        return false;
    const int3 base = voxel_surface_brick_base(world, surfaceEntry);
    const int extent = voxel_brick_extent(brick);
    const float3 invD = voxel_inverse_direction(d);
    const VoxelBoxSpan span = voxel_intersect_box(o, invD, float3(base), float3(base + extent));
    if (span.enter > span.exit || span.exit < 0.0)
        return false;
    const bool inside = span.enter < 0.0;
    const int cellSize = extent / 8;
    const VoxelHit hit = voxel_walk_brick(world, entry, base, o, d, invD, inside ? 0.0 : span.enter, inside ? -1 : span.axis, span.exit, float(cellSize));
    if (!hit.found)
        return false;
    result.slot = slot;
    result.local = voxel_brick_origin(brick) + hit.cell * cellSize;
    result.lod = voxel_brick_lod(brick);
    result.face = hit.face;
    result.t = hit.t;
    return true;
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
    nointerpolation uint entry : TEXCOORD1;           // a surface list entry (voxel_entry_slot / voxel_entry_brick)
};

// The first solid voxel of a surface brick along the ray from an eye (render space) through a point on the brick's box: its chunk slot,
// chunk-local cell, the face it was entered through (-1: the eye inside it), its render-space position and normal. false: the ray
// passes the brick.
struct VoxelSurfaceHit
{
    uint slot;
    int3 local; // a coarse level's hit: its cell's lowest corner voxel
    uint lod;   // the brick mip level of the brick hit (voxel_material_id_lod)
    int face;
    float3 renderPos;
    float3 normal;
};

bool voxel_hit_from_eye(GpuVoxelWorld world, uint surfaceEntry, float3 eyeRender, float3 throughRender, out VoxelSurfaceHit result)
{
    result = (VoxelSurfaceHit)0;
    const float3 o = voxel_from_render(world, eyeRender);
    const float3 d = (throughRender - eyeRender) / world.voxelSize;
    VoxelBrickRayHit hit;
    if (!voxel_brick_ray(world, surfaceEntry, o, d, hit))
        return false;
    result.slot = hit.slot;
    result.local = hit.local;
    result.lod = hit.lod;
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

// Whether a pixel (`visibilityID`: the visibility buffer's x, not 0) shows voxels or a mesh made of them (chunk meshes, the far land,
// falling pieces).
bool voxel_made(UniformBufferObject ubo, uint visibilityID)
{
    if ((visibilityID & VOXEL_VISIBILITY_TAG) != 0u)
        return true;
    const uint mesh = BufferRef<GpuInstance>(ubo.sceneInstancesReference)[visibilityID - 1u].meshIndex;
    return (BufferRef<GpuMesh>(ubo.sceneMeshesReference)[mesh].flags & GpuMeshVertexOcclusion) != 0u;
}

// Whether the screen's ambient occlusion darkens what this pixel shows (`visibilityID`: the visibility buffer's x). Without Voxel World >
// Screen-Space AO it leaves out the voxels and the meshes made of them (chunk meshes, the far land, falling pieces: their vertices
// carry the corner occlusion); every other mesh keeps it.
bool voxel_takes_screen_occlusion(UniformBufferObject ubo, uint visibilityID)
{
    return voxel_world(ubo).screenOcclusion != 0u || !voxel_made(ubo, visibilityID);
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

