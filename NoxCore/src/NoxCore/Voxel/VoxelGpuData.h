#pragma once
// The voxel world as the GPU reads it (docs/plans/Voxel_Plan_2026-11.md §5 GPU side, VX2), and a CPU copy of the shaders' ray stepping
// (Voxel.slang) that the offline tests compare against a plain voxel walk. No GPU code here: the renderer (Passes/VoxelPasses.cpp)
// uploads what PackChunk returns into its brick pool.
//
// Layout (the same constants are in shaderIO.h, VOXEL_*):
//   brick table  -- per resident chunk BrickTableStride uint entries: its 512 bricks (BrickInChunk order), then its coarse bricks
//                   (VX6 brick mips: 64 of LOD 1, 8 of LOD 2 -- a coarse brick is 8^3 cells of 2^3 or 4^3 voxels, stored as a brick);
//                   0 empty; EntryUniform | material id; EntryFull | the brick's word offset in the pool.
//   pool         -- a full brick: 16 words of occupancy (8 x 64 bits: word pair z, bit y * 8 + x; VoxelChunk::BrickOccupancy), then its
//                   palette indices, 4 to a word (128 words), or 2 to a word for a chunk with 2-byte indices (256 words).
//   palettes     -- per chunk its palette: one material id per word.
//   materials    -- per voxel material id a GpuVoxelMaterial (base colour, roughness, metallic, emission).
//
// Coordinates: integer world voxels; a voxel v covers [v, v + 1) in voxel units, voxel size world units each. The shaders work
// relative to an integer origin voxel near the camera (floats stay exact where it matters).

#include "VoxelWorld.h"

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

namespace Nox::Voxel
{
    class VoxelMaterialTable;

    namespace Gpu
    {
        inline constexpr uint32_t EntryEmpty = 0u;
        inline constexpr uint32_t EntryUniform = 0x80000000u; // low 16 bits: the material id
        inline constexpr uint32_t EntryFull = 0x40000000u;    // low 30 bits: the brick's first word in the pool
        inline constexpr uint32_t EntryPayload = 0x3fffffffu;
        inline constexpr uint32_t MaskWords = 16;
        inline constexpr uint32_t ChunkFree = 2u;           // a freed slot (VX6 streaming): in no grid cell, no surface list, no sky light
        inline constexpr uint32_t NoChunk = 0xffffffffu;    // a chunk grid cell without a resident chunk
        inline constexpr uint32_t SurfaceHole = 0xffffffffu; // a surface list entry without a brick (VX6: a slot's unused room; skipped)
        inline constexpr uint32_t BricksPerChunk = static_cast<uint32_t>(BrickCount);
        // Brick mips (VX6 part 2): level L's bricks are 8^3 cells of (1 << L)^3 voxels; a cell is solid when any of its voxels is (no
        // holes from afar), its material the most common one among its solid voxels (ties: the lower palette index). A chunk holds
        // LodBricksPerAxis[L]^3 bricks of level L, from LodFirstBrick[L] in its row of the brick table (BrickTableStride entries).
        inline constexpr uint32_t LodLevels = 3;
        inline constexpr uint32_t LodBricksPerAxis[LodLevels] = { 8, 4, 2 };
        inline constexpr uint32_t LodFirstBrick[LodLevels] = { 0, 512, 576 };
        inline constexpr uint32_t BrickTableStride = 584;
        constexpr uint32_t BrickLod(uint32_t index) { return index < 512u ? 0u : (index < 576u ? 1u : 2u); }
        // A brick's corner in its chunk (voxels) and its edge (voxels: 8, 16 or 32).
        constexpr glm::ivec3 BrickOrigin(uint32_t index)
        {
            const uint32_t lod = BrickLod(index), n = LodBricksPerAxis[lod], i = index - LodFirstBrick[lod];
            return glm::ivec3(static_cast<int>(i % n), static_cast<int>((i / n) % n), static_cast<int>(i / (n * n))) * static_cast<int>(8u << lod);
        }
        constexpr int32_t BrickExtent(uint32_t index) { return static_cast<int32_t>(8u << BrickLod(index)); }
        constexpr uint32_t LodBrickIndex(uint32_t lod, const glm::ivec3& coords)
        {
            const uint32_t n = LodBricksPerAxis[lod];
            return LodFirstBrick[lod] + static_cast<uint32_t>(coords.x) + static_cast<uint32_t>(coords.y) * n + static_cast<uint32_t>(coords.z) * n * n;
        }
        // The level a chunk is drawn with (Voxel.slang voxel_chunk_lod, the same arithmetic): the distance from `eye` (voxel units
        // relative to originVoxel) to the chunk's box against the two distances (voxels).
        inline uint32_t ChunkLod(const glm::ivec3& chunk, const glm::ivec3& originVoxel, const glm::vec3& eye, float lod1Distance, float lod2Distance)
        {
            const glm::vec3 boxMin(chunk * 64 - originVoxel), boxMax = boxMin + 64.0f;
            const float distance = glm::length(glm::max(glm::max(boxMin - eye, eye - boxMax), glm::vec3(0.0f)));
            return distance >= lod2Distance ? 2u : (distance >= lod1Distance ? 1u : 0u);
        }
        // The camera's views (Voxel.slang voxel_chunk_lod_fade, the same arithmetic): the level and how far the chunk has faded towards
        // the next one (0..1) -- each fade spans half the LOD distance, centred on it, so ChunkLod switches where the fade passes 0.5.
        inline void ChunkLodFade(const glm::ivec3& chunk, const glm::ivec3& originVoxel, const glm::vec3& eye, float lod1Distance, float lod2Distance,
                                 uint32_t& level, float& fade)
        {
            const glm::vec3 boxMin(chunk * 64 - originVoxel), boxMax = boxMin + 64.0f;
            const float distance = glm::length(glm::max(glm::max(boxMin - eye, eye - boxMax), glm::vec3(0.0f)));
            const float fade1 = glm::clamp((distance - lod1Distance * 0.75f) / (lod1Distance * 0.5f), 0.0f, 1.0f);
            const float fade2 = glm::clamp((distance - lod2Distance * 0.75f) / (lod2Distance * 0.5f), 0.0f, 1.0f);
            if (fade2 >= 1.0f)
                level = 2u, fade = 0.0f;
            else if (fade2 > 0.0f)
                level = 1u, fade = fade2;
            else if (fade1 >= 1.0f)
                level = 1u, fade = 0.0f;
            else
                level = 0u, fade = fade1;
        }
        // Does a pixel with dither value `noise` (0..1) show brick level `brickLevel` of a chunk at (level, fade)? (voxel_lod_fade_keep)
        constexpr bool LodFadeKeep(uint32_t level, float fade, uint32_t brickLevel, float noise)
        {
            return fade <= 0.0f ? brickLevel == level : (brickLevel == level ? noise >= fade : (brickLevel == level + 1u && noise < fade));
        }
        // Surface list entries: slot << SurfaceShift | brick index (0 .. BrickTableStride - 1).
        inline constexpr uint32_t SurfaceShift = 10;
        constexpr uint32_t SurfaceEntry(uint32_t slot, uint32_t brick) { return slot << SurfaceShift | brick; }
        constexpr uint32_t SurfaceSlot(uint32_t entry) { return entry >> SurfaceShift; }
        constexpr uint32_t SurfaceBrick(uint32_t entry) { return entry & ((1u << SurfaceShift) - 1u); }
        // Sky light per brick (VX3, Minecraft's sky light at brick size): 15 under the open sky, one less per brick away from it through air;
        // a byte per brick, 4 to a word, SkyLightWordsPerChunk words per chunk slot; SkyLightSolid for a solid (uniform) brick.
        inline constexpr uint8_t SkyLightMax = 15;
        inline constexpr uint8_t SkyLightSolid = 255;
        inline constexpr uint32_t SkyLightWordsPerChunk = BricksPerChunk / 4u;

        // A full brick's words, only as many as it needs: the occupancy (MaskWords: bit v & 31 of word v >> 5 for voxel v = x + 8 y + 64 z),
        // a header, the brick's own palette (indices into its chunk's palette, 16 bits each) and one entry per solid voxel, in voxel order --
        // 0, 1, 2 or 4 bits into the brick's palette (1, 2, 4, 16 kinds), else 8 or 16 bits straight into the chunk's. An air voxel takes no
        // room: a voxel's entry is found by counting the solid ones before it. The header: the solid voxels before slices z = 2, 4 and 6
        // (9 bits each), so at most three words are counted, and the entries' width from bit 27 (0, or 1 + log2 of the bits). Rounded up to
        // BrickWordStep words, so freed bricks fit new ones (VoxelSceneWorld::AllocateWords). Voxel.slang reads the same.
        inline constexpr uint32_t BrickWidthShift = 27;
        inline constexpr uint32_t BrickWordStep = 4;
        // Per voxel its chunk palette index (0: air); at least one is solid. Appends the brick's words.
        void AppendBrick(std::vector<uint32_t>& words, const std::array<uint16_t, 512>& voxels);
        uint32_t BrickWords(const uint32_t* brick);                       // how many words the brick starting here takes
        uint32_t BrickPaletteIndex(const uint32_t* brick, uint32_t voxel); // the chunk palette index of voxel 0..511 (0: air)

        // How light passes a chunk's bricks: LightPathAir, LightPathSolid, or a partly filled one's BrickLightPaths (15 bits).
        inline constexpr uint16_t LightPathAir = 0xffff, LightPathSolid = 0x8000;
        using LightPaths = std::array<uint16_t, BricksPerChunk>;

        // One chunk ready for upload: its full bricks back to back (entries hold offsets into Bricks; the renderer adds the pool
        // offset it allocated), its palette, and the bricks a camera can see -- non-empty and not enclosed by six solid neighbours
        // (a neighbour in a chunk that is not loaded counts as air: the region's edge shows its cut).
        struct PackedChunk
        {
            glm::ivec3 Chunk{ 0 };
            std::array<uint32_t, BrickTableStride> Entries{}; // the 512 bricks, then the coarse ones (LodFirstBrick)
            std::vector<uint32_t> Bricks;
            std::vector<uint32_t> Palette;
            std::shared_ptr<const LightPaths> Paths; // how light passes each of the 512 bricks
            std::vector<uint16_t> SurfaceBricks; // brick indices: the surface bricks of every level (a coarse one when one of its children is)
        };

        // Null when the chunk is not loaded. Reads the six neighbouring chunks for the surface test. Glass (VoxelWorld::SetClear) is packed
        // as air: light, shade and rays pass it, its own faces are meshes.
        std::optional<PackedChunk> PackChunk(const VoxelWorld& world, const glm::ivec3& chunk);
        // The coarse bricks of a packed chunk's fine ones (PackChunk calls it; the tests check them against the voxels).
        void PackCoarseBricks(const VoxelChunk& chunk, PackedChunk& packed);

        // GpuVoxelMaterial, word for word (shaderIO.h).
        struct Material
        {
            glm::vec4 BaseColor{ 1.0f };     // linear RGB, alpha opacity
            float Roughness = 1.0f;
            float Metallic = 0.0f;
            uint32_t TopTexture = NoTexture;  // block textures (bindless slots, filled by the renderer; NoTexture: the base colour)
            uint32_t SideTexture = NoTexture;
            glm::vec4 Emission{ 0.0f };      // linear RGB x strength, w 0
            uint32_t BottomTexture = NoTexture;
            uint32_t Padding0 = 0, Padding1 = 0, Padding2 = 0;
            static constexpr uint32_t NoTexture = 0xFFFFFFFFu;
        };
        static_assert(sizeof(Material) == 64);
        std::vector<Material> PackMaterials(const VoxelMaterialTable& table);

        // GpuVoxelChunk, word for word (shaderIO.h).
        struct ChunkRecord
        {
            glm::ivec3 Chunk{ 0 };
            uint32_t PaletteOffset = 0;
            uint32_t PaletteSize = 0;
            uint32_t Flags = 0;
            uint32_t Padding0 = 0;
            uint32_t Padding1 = 0;
        };
        static_assert(sizeof(ChunkRecord) == 32);

        // Every buffer the shaders read, assembled from packed chunks (slot = position in `chunks`): the offline tests' input, and the
        // contents the renderer's incremental uploads add up to.
        struct PackedWorld
        {
            std::vector<ChunkRecord> Chunks;
            std::vector<uint32_t> BrickTable; // BrickTableStride per chunk slot
            std::vector<uint32_t> Pool;
            std::vector<uint32_t> Palettes;
            std::vector<uint32_t> SurfaceList; // SurfaceEntry(slot, brick): the brick boxes the culling pass tests (SurfaceHole: none -- skipped)
            // Per chunk slot, where its data ends in Pool / Palettes / SurfaceList: chunks [0, n) occupy a prefix of every buffer, so the
            // renderer uploads a few chunks a frame by extending the prefix (a chunk is drawn once its slot is below the resident count).
            std::vector<uint32_t> PoolEnd;
            std::vector<uint32_t> PaletteEnd;
            std::vector<uint32_t> SurfaceEnd;
            // The chunk grid (the compute rays' lookup): a slot per chunk position in [GridMin, GridMin + GridSize), x fastest.
            glm::ivec3 GridMin{ 0 };
            glm::ivec3 GridSize{ 0 };
            std::vector<uint32_t> Grid;
            // Sky light (ComputeSkyLight): SkyLightWordsPerChunk words per chunk slot, a byte per brick.
            std::vector<uint32_t> SkyLight;
            // Per chunk slot how light passes its bricks (not uploaded; shared with the world's copies and the sky light's worker).
            std::vector<std::shared_ptr<const LightPaths>> Paths;
            // The GPU buffers' sizes (ReserveCapacity; 0: exactly the data): room for edits (VX5) -- chunk slots (the brick table, chunk
            // records, sky light and surface list follow them), pool words and palette words -- so an edit appends instead of needing
            // new buffers.
            uint32_t ChunkCapacity = 0;
            uint32_t PoolCapacity = 0;
            uint32_t PaletteCapacity = 0;
        };
        // `gridMargin`: chunks of room around the chunks' bounds in the chunk grid (chunks an edit loads there need no new grid).
        PackedWorld AssembleWorld(const std::vector<PackedChunk>& chunks, int32_t gridMargin = 0);
        // The chunk grid over the chunks' bounds (grown by `margin` chunks on every side); GridSize 0 when there are none.
        void BuildChunkGrid(PackedWorld& world, int32_t margin = 0);
        // Room for edits: a quarter more chunk slots, pool and palette words (at least 16 slots, 1 M pool words, 64 K palette words).
        // `minChunks` (VX6 streaming: the chunks the view distance will hold): at least that many slots, the pool and palettes scaled
        // with them (the words per chunk so far, a quarter more).
        void ReserveCapacity(PackedWorld& world, uint32_t minChunks = 0);
        // The sky light of every brick (AssembleWorld runs it after the grid): each grid column's bricks from the top get SkyLightMax down to
        // the first that is not empty; from those it spreads one less per brick in every direction, through empty bricks and through partly
        // filled ones from side to side as far as their air reaches (LightPaths): between leaves and grass, not through a wall or a cave's
        // ceiling, however thin. Missing chunks inside the grid are empty (all air). Reads Chunks, GridMin, GridSize and LightPaths (a slot
        // without them: BrickTable, partly filled bricks closed). `cancel` set: it stops early (the result is then incomplete -- a world
        // going away).
        void ComputeSkyLight(PackedWorld& world, const std::atomic<bool>* cancel = nullptr);
        // Which of a brick's six sides (+X, -X, +Y, -Y, +Z, -Z) its air connects, from its occupancy (MaskWords words): a bit per pair of
        // sides (LightPathBit). The visibility graph of T. Checchi's "Advanced Cave Culling Algorithm" (Minecraft, 2014), for light.
        uint16_t BrickLightPaths(const uint32_t* occupancy);
        constexpr uint32_t LightPathBit(uint32_t a, uint32_t b) { return a < b ? a * (11u - a) / 2u + (b - a - 1u) : b * (11u - b) / 2u + (a - b - 1u); }
        uint8_t SkyLightAt(const PackedWorld& world, uint32_t slot, uint32_t brick);

        // The first solid voxel along a ray. Positions in voxel units relative to `originVoxel` (an integer voxel): world voxel
        // v = floor(position) + originVoxel. Face: the side of the voxel the ray entered through, 0..5 = +X, -X, +Y, -Y, +Z, -Z (its
        // outward normal); -1 when the ray started inside the solid voxel.
        struct Hit
        {
            bool Found = false;
            glm::ivec3 Voxel{ 0 };
            int32_t Face = -1;
            float T = 0.0f; // along `direction` (not normalised: in its units)
        };

        // Candidate (a), one brick box (Voxel.slang brickFragMain): the voxel walk inside brick `brick` of chunk slot `slot` only,
        // from where the ray enters the box (or its origin, inside it). A coarse brick (index >= 512) walks its cells; the hit's Voxel
        // is then the cell's lowest corner voxel.
        Hit TraceBrick(const PackedWorld& world, uint32_t slot, uint32_t brick, const glm::ivec3& originVoxel, const glm::vec3& origin,
                       const glm::vec3& direction, float maxT);
        // Candidate (b), the whole world (Voxel.slang raysMain): chunk grid -> bricks -> voxels, empty chunks and bricks skipped
        // whole, stopping at maxT. With `levels` (VX6 part 5: Voxel.slang voxel_trace_world with lod, outside the fade bands) each chunk
        // is walked at the brick level ChunkLod gives it; a coarse hit's Voxel is its cell's lowest corner.
        struct TraceLevels
        {
            glm::vec3 Eye{ 0.0f }; // voxel units relative to originVoxel
            float Lod1Distance = 3.0e38f, Lod2Distance = 3.0e38f;
        };
        Hit TraceWorld(const PackedWorld& world, const glm::ivec3& originVoxel, const glm::vec3& origin, const glm::vec3& direction,
                       float maxT, const TraceLevels* levels = nullptr);
        // The reference: one voxel at a time through VoxelWorld::GetVoxel (no bricks, no packing).
        Hit TraceReference(const VoxelWorld& world, const glm::ivec3& originVoxel, const glm::vec3& origin, const glm::vec3& direction,
                           float maxT);
    }
}
