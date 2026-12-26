#pragma once
// Brush edits of the voxel world (docs/plans/Voxel_Plan_2026-11.md §2, §1 Edits; VX5): a shape (sphere, box, cylinder) at a position and size,
// an operation (subtract, add a material, paint a material) and edge noise -- the hand tool's lumpy 30-50 cm blob, the chisel's 10-20 cm,
// the drill, an explosion, a builder's cube are all brushes. Evaluated in integer fixed-point voxel coordinates (1/256 voxel), the noise
// an integer hash: the same brush gives the same voxels on every machine and compiler (what multiplayer's prediction and the server's
// check need: §1 Edits), with no floating point in the result.

#include "VoxelTypes.h"

#include <functional>
#include <vector>

namespace Nox::Voxel
{
    class VoxelWorld;

    enum class BrushShape : uint8_t
    {
        Sphere = 0,   // radius: HalfExtent.x
        Box = 1,      // half extents per axis (axis-aligned)
        Cylinder = 2  // vertical: radius HalfExtent.x, half height HalfExtent.y
    };

    enum class BrushOperation : uint8_t
    {
        Subtract = 0, // solid voxels inside become air (digging)
        Add = 1,      // air voxels inside become Material (building; solid voxels stay)
        Paint = 2     // solid voxels inside become Material (their shape stays)
    };

    struct VoxelBrush
    {
        static constexpr int32_t FixedOne = 256; // fixed-point units per voxel

        BrushShape Shape = BrushShape::Sphere;
        BrushOperation Operation = BrushOperation::Subtract;
        glm::ivec3 Center{ 0 };     // fixed point: world voxel coordinates x FixedOne (voxel v's centre is v * 256 + 128)
        glm::ivec3 HalfExtent{ 0 }; // fixed point (see BrushShape)
        MaterialId Material = Air;  // Add / Paint
        int32_t NoiseAmplitude = 0; // fixed point: how far the surface moves in or out (0: an exact shape)
        uint32_t NoiseSeed = 0;

        // From positions and sizes in voxels (rounded to the fixed-point grid once, here: the brush itself is integers from then on).
        static VoxelBrush Sphere(const glm::dvec3& centerVoxels, double radiusVoxels, BrushOperation operation, MaterialId material = Air,
                                 double noiseVoxels = 0.0, uint32_t seed = 0);
        static VoxelBrush Box(const glm::dvec3& centerVoxels, const glm::dvec3& halfExtentVoxels, BrushOperation operation,
                              MaterialId material = Air, double noiseVoxels = 0.0, uint32_t seed = 0);
        static VoxelBrush Cylinder(const glm::dvec3& centerVoxels, double radiusVoxels, double halfHeightVoxels, BrushOperation operation,
                                   MaterialId material = Air, double noiseVoxels = 0.0, uint32_t seed = 0);

        // The world voxels it can touch: [Min, Max] inclusive (its bounds grown by the noise).
        glm::ivec3 MinVoxel() const;
        glm::ivec3 MaxVoxel() const;
        // Whether world voxel `voxel` lies inside (noise included).
        bool Contains(const glm::ivec3& voxel) const;
        // Whether a point lies inside, in the same fixed point (world voxels x FixedOne) -- a moving piece's voxel centre, which is not on
        // the world's grid (VX8). The noise is that of the voxel the point is in, so a voxel centre gives Contains' answer.
        bool ContainsPoint(const glm::ivec3& pointFixed) const;
    };

    struct BrushResult
    {
        std::vector<glm::ivec3> ChangedChunks;          // chunks with at least one changed voxel (sorted y, z, x)
        std::vector<glm::ivec3> LoadedChunks;           // chunks the edit had to load (generate) first: new to the world
        uint64_t ChangedVoxels = 0;
        std::vector<std::pair<MaterialId, uint32_t>> Removed; // Subtract: voxels removed per material (sorted by material)
        // Subtract: a sample of the removed voxels (world voxel, its material before), at most MaxRemovedSamples, each removed voxel as
        // likely as any other (reservoir sampling with an integer hash: the same on every machine) -- where debris comes from (VX5).
        static constexpr size_t MaxRemovedSamples = 96;
        std::vector<std::pair<glm::ivec3, MaterialId>> RemovedSamples;
    };

    // Applies the brush. Chunks it reaches that are not loaded are loaded (generated) first when `mayLoad` allows it (digging into the
    // ground below the loaded region must find rock there, not air); otherwise they are skipped. Subtract and Paint load only where a
    // generator could put solid voxels; Add loads (an empty chunk without a generator) wherever it builds. `only`, when given, limits the
    // brush to the chunks it accepts (loaded or not): a client re-applying its predicted brushes to chunks the server just sent.
    BrushResult ApplyBrush(VoxelWorld& world, const VoxelBrush& brush, const std::function<bool(const glm::ivec3& chunk)>& mayLoad = {},
                           const std::function<bool(const glm::ivec3& chunk)>& only = {});
}
