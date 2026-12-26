#pragma once
// Binary greedy meshing of the voxel world (docs/plans/Voxel_Plan_2026-11.md §1, VX2 part 2; cgerikj/binary-greedy-meshing's algorithm, MIT,
// written here on the chunk format): a chunk is meshed in 2 x 2 x 2 parts of 32^3 voxels. Each part's voxels plus a one-voxel border
// (34 per axis) become 64-bit column masks per axis; a face exists where a solid bit has an air bit next to it (two shifts and an AND
// per column), and the faces of one direction, depth and material are merged into rectangles row by row with bit operations. Only faces
// of the same material merge (the block preset's look: a material's colour or block texture per face). A neighbour in a chunk that is
// not loaded counts as air, as for the GPU brick map (the region's edge shows its cut).
//
// The quads are what the block preset's chunk meshes draw (VX2 part 2) and what VX4's collision meshes are made of; BuildPartMesh with a
// VoxelCornerSet makes them watertight (T-junctions split). Thread-safe for different outputs: only reads the world.

#include "VoxelWorld.h"

#include <ankerl/unordered_dense.h>

#include <vector>

namespace Nox::Voxel
{
    class VoxelMaterialTable;
    struct VoxelMaterial;

    // One merged rectangle of faces, part-local. Face 0..5 = +X, -X, +Y, -Y, +Z, -Z (its outward normal, as the GPU's face numbering);
    // with d = Face / 2, u = (d + 1) % 3, v = (d + 2) % 3 it covers voxels [A, A + W) along u and [B, B + H) along v of slice Slice
    // along d -- its plane at Slice + 1 (a positive face) or Slice (a negative one).
    struct VoxelQuad
    {
        uint8_t Face = 0;
        uint8_t Slice = 0;
        uint8_t A = 0;
        uint8_t B = 0;
        uint8_t W = 0;
        uint8_t H = 0;
        MaterialId Material = Air;
        // Corner ambient occlusion: each face corner's light level (0..3; 3 open), two bits each -- (u-, v-), (u+, v-), (u+, v+), (u-, v+)
        // from the low bits. Only faces with the same levels merge, so the quad's corners hold them for all of it.
        uint8_t Corners = 0xFF;
        bool operator==(const VoxelQuad& other) const = default;
    };
    // A quad's light level (0..3) at a point of it (part-local, the quad's units), bilinear over its corners.
    float QuadCornerLevel(const VoxelQuad& quad, const glm::vec3& point);

    // The quads of part `part` (each component 0 or 1) of chunk `chunk`; appended to `out`. Nothing when the chunk is not loaded.
    // `cornerLevels`: each quad's corner light levels (VoxelQuad::Corners; faces with other levels do not merge) -- the chunk meshes'
    // corner occlusion; off (collision): every face 0xFF, the fewest quads.
    // `collision`: the world's passable materials (VoxelWorld::SetPassable: grass, flowers) count as air.
    // Not for collision, glass (VoxelWorld::SetClear) keeps the opaque faces behind it, and has faces towards air only (VoxMesher's rule).
    void MeshChunkPart(const VoxelWorld& world, const glm::ivec3& chunk, const glm::ivec3& part, std::vector<VoxelQuad>& out,
                       bool cornerLevels = false, bool collision = false);

    // Level of detail for chunk meshes (VX6 part 4): the quads of a whole chunk's coarse cells -- level 1: cells of 2^3 voxels (32^3
    // cells), level 2: 4^3 voxels (16^3 cells) -- in cell units, the chunk as one part. A cell is solid where any of its voxels is (as
    // the brick mips: a coarse surface encloses the fine one, so a neighbour drawn finer never shows a gap behind it), its material the
    // most common solid one (ties: the lower id). The chunk's border counts as air: its outer faces are always there, whatever level a
    // neighbour is drawn at. `clear`: VoxelWorld::Clear (glass cells: the same rule as above).
    void MeshCoarseChunk(const VoxelChunk& chunk, int level, std::vector<VoxelQuad>& out, bool cornerLevels = false,
                         const std::vector<uint8_t>* clear = nullptr);

    // A quad's four corners (part-local voxel units, counter-clockwise seen from outside: the outward normal is
    // cross(c1 - c0, c2 - c0)) and its normal.
    void QuadCorners(const VoxelQuad& quad, glm::vec3 corners[4]);
    glm::vec3 QuadNormal(uint8_t face);

    // Every quad corner of the meshed parts in world voxel coordinates (lattice points): what makes the meshes watertight. Greedy
    // merging leaves T-junctions -- a corner of one rectangle in the middle of a neighbour's edge -- which the rasterizer leaves pixel
    // gaps along (and rays slip through); BuildPartMesh splits each edge at every corner on it. Build it from all parts first (parts
    // see across their borders), then read it from any number of threads.
    class VoxelCornerSet
    {
    public:
        void Add(const glm::ivec3& chunk, const glm::ivec3& part, const std::vector<VoxelQuad>& quads);
        // The quads of a part whose first cell is `origin` (a coarse chunk's own set, VX6 part 4: in its cells).
        void AddAt(const glm::ivec3& origin, const std::vector<VoxelQuad>& quads);
        // Takes a part's quads out again (a corner stays while another quad still has it: the points are counted). (Edits, VX5.)
        void Remove(const glm::ivec3& chunk, const glm::ivec3& part, const std::vector<VoxelQuad>& quads);
        bool Contains(const glm::ivec3& point) const { return m_Points.contains(point); }
        size_t Size() const { return m_Points.size(); }
        // A part's corner points (world voxels), each once.
        static void Corners(const glm::ivec3& chunk, const glm::ivec3& part, const std::vector<VoxelQuad>& quads, std::vector<glm::ivec3>& out);

    private:
        struct Hash
        {
            using is_avalanching = void;
            uint64_t operator()(const glm::ivec3& p) const noexcept
            {
                // splitmix64's finalizer over the three coordinates (each a whole 32 bits in).
                uint64_t h = static_cast<uint32_t>(p.x) * 0x9E3779B97F4A7C15ull ^ static_cast<uint32_t>(p.y) * 0xC2B2AE3D27D4EB4Full ^
                             static_cast<uint32_t>(p.z) * 0x165667B19E3779F9ull;
                h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
                h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
                return h ^ (h >> 31);
            }
        };
        ankerl::unordered_dense::map<glm::ivec3, uint32_t, Hash> m_Points; // point -> how many quad corners lie there
    };

    // The world voxel of part `part`'s corner (chunk * 64 + part * 32).
    inline glm::ivec3 PartOrigin(const glm::ivec3& chunk, const glm::ivec3& part) { return chunk * ChunkSize + part * MeshPartSize; }

    // Triangles ready for the renderer: per part, one submesh per surface class -- the materials that share roughness, metallic and
    // emission -- with the base colour as vertex colour (white materials, no textures). Positions in world units relative to
    // `anchorVoxel` (several parts sharing one anchor get bitwise the same positions on their common edges). With `corners`, every quad
    // edge is split at the corners lying on it and such a quad is triangulated as a fan around its centre (watertight); without, two
    // triangles a quad.
    struct VoxelMeshSurface
    {
        float Roughness = 1.0f;
        float Metallic = 0.0f;
        glm::vec3 Emission{ 0.0f }; // colour x strength
        float Transparency = 0.0f;  // glass (VoxelMaterial::IsClear): how clear, 0..1; 0: opaque
        float IOR = 1.5f;           // (glass)
        std::vector<glm::vec3> Positions;
        std::vector<glm::vec3> Normals;
        std::vector<glm::vec4> Colors; // linear base colour (white on a textured surface: the texture replaces it)
        std::vector<uint32_t> Indices;
        // Block textures (VoxelMaterial Top / Side / Bottom): the texture asset every face of this surface uses (0: none), and per vertex
        // its coordinates in voxels (the texture repeats once a voxel: a sampler that wraps).
        uint64_t Texture = 0;
        std::vector<glm::vec2> UVs;
    };
    struct VoxelPartMesh
    {
        glm::ivec3 Chunk{ 0 };
        glm::ivec3 Part{ 0 };
        uint32_t Quads = 0;
        std::vector<VoxelMeshSurface> Surfaces;
    };
    // `cellVoxels`: voxels a quad unit spans (a coarse chunk's cells: 2 or 4) -- block textures still repeat once a voxel.
    VoxelPartMesh BuildPartMesh(const std::vector<VoxelQuad>& quads, const VoxelMaterialTable& materials, float voxelSizeWorldUnits,
                                const glm::ivec3& partOriginVoxel = glm::ivec3(0), const glm::ivec3& anchorVoxel = glm::ivec3(0),
                                const VoxelCornerSet* corners = nullptr, float cellVoxels = 1.0f, float cornerOcclusion = 0.0f);
    // Voxel World > Traced Occlusion on the CPU, for voxels drawn as a mesh (falling pieces): how open (0..1) the space in front of a point of
    // a face is, the point in world voxels, the reach in voxels. The same rays as VoxelCommon.slang's voxel_corner_openness: keep them in step.
    float VoxelCornerOpenness(const VoxelWorld& world, const glm::vec3& point, uint8_t face, float reach);
    // The block texture a face of a material shows: Top on +Y faces, Bottom on -Y (Side when it has none), Side on the others (0: none).
    uint64_t FaceTexture(const VoxelMaterial& material, uint8_t face);
    // A face's texture coordinates at a point (voxels, world): the face's two axes, oriented so a side texture stands upright and is not
    // mirrored seen from outside (Voxel.slang / GBufferMaterial.slang use the same).
    glm::vec2 FaceUV(uint8_t face, const glm::vec3& voxel);

    // A quad's watertight triangles in part-local voxel units (BuildPartMesh, BuildCollision): `points` its vertices -- its 4 corners, or
    // (with corners of other quads on its edges) the centre and then the boundary counter-clockwise with those points -- and `triangles`
    // index triples into them.
    void TriangulateQuad(const VoxelQuad& quad, const glm::ivec3& partOriginVoxel, const VoxelCornerSet* corners, std::vector<glm::vec3>& points,
                         std::vector<uint32_t>& triangles);

    // Collision (VX4): the same watertight triangles as the meshes, welded (one index per position) and with each triangle's voxel material
    // (footsteps: the material's surface). Positions in world units relative to the anchor voxel; several parts append to one mesh (a chunk).
    struct VoxelCollisionMesh
    {
        struct KeyHash
        {
            using is_avalanching = void;
            uint64_t operator()(const glm::ivec3& p) const noexcept
            {
                uint64_t h = static_cast<uint32_t>(p.x) * 0x9E3779B97F4A7C15ull ^ static_cast<uint32_t>(p.y) * 0xC2B2AE3D27D4EB4Full ^
                             static_cast<uint32_t>(p.z) * 0x165667B19E3779F9ull;
                h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
                h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
                return h ^ (h >> 31);
            }
        };
        std::vector<glm::vec3> Positions;
        std::vector<uint32_t> Indices;
        std::vector<MaterialId> Materials; // one per triangle
        ankerl::unordered_dense::map<glm::ivec3, uint32_t, KeyHash> VertexOf; // (half-voxel position -> index; cleared once built)
    };
    void BuildCollision(const std::vector<VoxelQuad>& quads, const glm::ivec3& partOriginVoxel, const glm::ivec3& anchorVoxel, const VoxelCornerSet* corners,
                        float voxelSizeWorldUnits, VoxelCollisionMesh& out);
}
