#pragma once
// The land of an endless voxel world beyond its View Distance, kilometres far (docs/plans/Voxel_Plan_2026-11.md, VX10): square tiles of
// 64 x 64 cells, made straight from the generator (VoxelGenerator::FarCells) -- no voxels in between -- whose cells are twice as large at
// each doubling of the distance, so a cell covers about the same few pixels everywhere and a view of kilometres costs a few hundred
// tiles. Next to the streamed voxels the finest tiles leave out the chunk columns the voxels draw.
//
// This part has no renderer in it: which tiles a view needs, and a tile's triangles. Renderer/VoxelFarLandMeshes.h draws them.

#include "VoxelGenerator.h"

#include <ankerl/unordered_dense.h>

#include <functional>
#include <vector>

namespace Nox::Voxel
{
    class VoxelMaterialTable;

    inline constexpr int32_t FarTileCells = 64;

    // How the land beyond `Near` is cut into tiles (world voxels).
    struct VoxelFarLayout
    {
        int32_t BaseCell = 8;  // voxels a cell of the finest tiles is wide (a power of two, at most a chunk)
        double Near = 1600.0;  // the streamed voxels' view distance
        double Far = 40000.0;  // how far the land is drawn
        int32_t Levels = 1;    // tile sizes: a tile of level L is 64 cells of BaseCell << L voxels wide

        static VoxelFarLayout Make(double nearVoxels, double farVoxels);
        int32_t Cell(int32_t level) const { return BaseCell << level; }
        int64_t TileVoxels(int32_t level) const { return int64_t(FarTileCells) * Cell(level); }
        // Tiles of a level are drawn up to here (the next level from here on).
        double LevelEnd(int32_t level) const { return 2.0 * Near * static_cast<double>(1ll << level); }
        bool operator==(const VoxelFarLayout&) const = default;
    };

    struct VoxelFarTile
    {
        int32_t Level = 0;
        glm::ivec2 At{ 0 }; // in tiles of its level
        uint64_t Key() const { return (static_cast<uint64_t>(Level) << 58) | (static_cast<uint64_t>(At.x & 0x1fffffff) << 29) | static_cast<uint64_t>(At.y & 0x1fffffff); }
        glm::i64vec2 Low(const VoxelFarLayout& layout) const { return glm::i64vec2(At) * layout.TileVoxels(Level); }
        bool operator==(const VoxelFarTile&) const = default;
    };

    // The tiles a viewer at `eye` (world voxels, x and z) needs: they cover the circle of radius Far once, none overlaps another. `split`
    // keeps, from call to call, which tiles were drawn as their four children: a viewer walking along a border does not swap them each step.
    void SelectFarTiles(const VoxelFarLayout& layout, const glm::dvec2& eye, ankerl::unordered_dense::set<uint64_t>& split, std::vector<VoxelFarTile>& out);

    // A tile's triangles, in world units from its low corner at height 0; the colours are the vertices' (their alpha: how open to the sky).
    struct VoxelFarMesh
    {
        std::vector<glm::vec3> Positions;
        std::vector<glm::vec3> Normals;
        std::vector<glm::vec4> Colors;
        std::vector<uint32_t> Indices;
    };
    // `cells`: 66 x 66, the tile's and one row around it (FarCells from Low - Cell on). `drawn`: whether a cell (0 .. 63) is this tile's to
    // draw; empty: all are. A tile's outer walls reach a cell further down than its neighbours' ground, so no gap opens to a tile of
    // another size or to the voxels.
    void BuildFarMesh(const std::vector<VoxelFarCell>& cells, int32_t cell, const VoxelMaterialTable& materials, float voxelSizeWorldUnits,
                      const std::function<bool(int32_t x, int32_t z)>& drawn, VoxelFarMesh& out);
}
