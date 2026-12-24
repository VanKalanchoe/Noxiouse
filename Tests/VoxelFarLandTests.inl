// The land beyond an endless voxel world's View Distance (Voxel/VoxelFarLand.h): which tiles a view needs, and what is in one.
#include "NoxCore/Voxel/VoxelFarLand.h"
#include "NoxCore/Voxel/VoxelMaterialTable.h"

static void TestVoxelFarLand()
{
    using namespace Nox::Voxel;
    const VoxelFarLayout layout = VoxelFarLayout::Make(1600.0, 40000.0); // 160 m and 4 km of 10 cm voxels
    Check(layout.BaseCell == 8 && layout.TileVoxels(0) == 512, "far land: cells of 0.8 m next to 160 m of voxels");
    Check(layout.LevelEnd(layout.Levels - 1) >= layout.Far, "far land: enough tile sizes for the distance");

    // Every place in the circle in exactly one tile, near places in fine ones.
    ankerl::unordered_dense::set<uint64_t> split;
    std::vector<VoxelFarTile> tiles;
    const glm::dvec2 eye(-12345.0, 6789.0);
    SelectFarTiles(layout, eye, split, tiles);
    bool once = true, sized = true;
    for (int32_t i = 0; i < 4000; ++i)
    {
        const double angle = i * 2.399963, radius = layout.Far * 0.999 * std::sqrt((i + 0.5) / 4000.0);
        const glm::dvec2 at = eye + glm::dvec2(std::cos(angle), std::sin(angle)) * radius;
        int32_t in = 0;
        for (const VoxelFarTile& tile : tiles)
        {
            const glm::dvec2 low(tile.Low(layout)), high = low + static_cast<double>(layout.TileVoxels(tile.Level));
            if (at.x >= low.x && at.x < high.x && at.y >= low.y && at.y < high.y)
            {
                ++in;
                sized = sized && layout.Cell(tile.Level) <= std::max(radius, layout.Near) / 100.0;
            }
        }
        once = once && in == 1;
    }
    Check(once, "far land: every place lies in one tile");
    Check(sized, "far land: a cell is never wider than a hundredth of its distance");
    Check(tiles.size() < 900, "far land: {} tiles for 4 km", tiles.size());
    // A step to and fro on a border swaps nothing.
    std::vector<VoxelFarTile> again;
    SelectFarTiles(layout, eye + glm::dvec2(20.0, 0.0), split, again);
    SelectFarTiles(layout, eye, split, again);
    const size_t settled = again.size();
    SelectFarTiles(layout, eye + glm::dvec2(20.0, 0.0), split, again);
    SelectFarTiles(layout, eye, split, tiles);
    Check(tiles.size() == settled, "far land: walking to and fro keeps the tiles");

    // The cells are the generator's land.
    VoxelMaterialTable table;
    const VoxelGeneratorSettings terrain = MakeDefaultTerrain(table);
    const VoxelGenerator generator(terrain, 0.1f, 1337);
    std::vector<VoxelFarCell> cells;
    generator.FarCells({ 64 * 5, 64 * -3 }, 8, FarTileCells + 2, cells);
    const ColumnHeights column = generator.Column(5, -3);
    bool same = cells.size() == 66u * 66u;
    for (int32_t z = 0; z < 8 && same; ++z)
        for (int32_t x = 0; x < 8; ++x)
            same = same && cells[x + z * 66].Ground == column.Heights[(x * 8 + 4) + (z * 8 + 4) * 64] + 1 && cells[x + z * 66].GroundMaterial == terrain.SurfaceMaterial;
    Check(same, "far land: a cell's ground is the voxels' ground at its middle");

    // A tile's mesh: closed towards its neighbours, faces turned outwards, the voxels' columns left out.
    std::vector<VoxelFarCell> flat(66 * 66);
    for (VoxelFarCell& cell : flat)
        cell = { .Ground = 80, .GroundMaterial = terrain.SurfaceMaterial };
    flat[(10 + 1) + (20 + 1) * 66].CrownLow = 100;
    flat[(10 + 1) + (20 + 1) * 66].CrownTop = 160;
    flat[(10 + 1) + (20 + 1) * 66].CrownMaterial = terrain.BulkMaterial;
    VoxelFarMesh mesh;
    BuildFarMesh(flat, 8, table, 10.0f, {}, mesh);
    // 4096 tops, four outer walls of 64, a crown of five faces.
    Check(mesh.Indices.size() == (4096 + 4 * 64 + 5) * 6u, "far land: a flat tile with one tree is {} faces", mesh.Indices.size() / 6);
    bool outwards = true;
    for (size_t t = 0; t < mesh.Indices.size(); t += 3)
    {
        const glm::vec3 a = mesh.Positions[mesh.Indices[t]], b = mesh.Positions[mesh.Indices[t + 1]], c = mesh.Positions[mesh.Indices[t + 2]];
        outwards = outwards && glm::dot(glm::normalize(glm::cross(b - a, c - a)), mesh.Normals[mesh.Indices[t]]) > 0.99f;
    }
    Check(outwards, "far land: every face is turned outwards");
    VoxelFarMesh half;
    BuildFarMesh(flat, 8, table, 10.0f, [](int32_t x, int32_t) { return x >= 32; }, half);
    float left = 1.0e9f;
    for (const glm::vec3& p : half.Positions)
        left = std::min(left, p.x);
    Check(left == 32.0f * 80.0f && half.Indices.size() == (2048 + 64 + 64 + 32 + 32) * 6u, "far land: the voxels' half is left out and walled off");
}
