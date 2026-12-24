#include "VoxelFarLand.h"

#include "VoxelMaterialTable.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace Nox::Voxel
{
    VoxelFarLayout VoxelFarLayout::Make(double nearVoxels, double farVoxels)
    {
        VoxelFarLayout layout;
        layout.Near = std::max(nearVoxels, 1.0);
        layout.Far = std::max(farVoxels, 0.0);
        // About five thousandths of the distance: five or six pixels of a 1440p picture.
        layout.BaseCell = static_cast<int32_t>(std::bit_floor(static_cast<uint32_t>(std::clamp(layout.Near / 160.0, 1.0, static_cast<double>(ChunkSize)))));
        layout.Levels = 1;
        while (layout.LevelEnd(layout.Levels - 1) < layout.Far && layout.Levels < 12)
            ++layout.Levels;
        return layout;
    }

    void SelectFarTiles(const VoxelFarLayout& layout, const glm::dvec2& eye, ankerl::unordered_dense::set<uint64_t>& split, std::vector<VoxelFarTile>& out)
    {
        out.clear();
        if (layout.Far <= layout.Near)
        {
            split.clear();
            return;
        }
        ankerl::unordered_dense::set<uint64_t> now;
        auto distance = [&](const VoxelFarTile& tile)
        {
            const glm::dvec2 low(tile.Low(layout)), high = low + static_cast<double>(layout.TileVoxels(tile.Level));
            return glm::length(glm::max(glm::max(low - eye, eye - high), glm::dvec2(0.0)));
        };
        auto visit = [&](auto&& self, const VoxelFarTile& tile) -> void
        {
            const double d = distance(tile);
            if (d >= layout.Far)
                return;
            if (tile.Level > 0 && d < layout.LevelEnd(tile.Level - 1) * (split.contains(tile.Key()) ? 1.04 : 1.0))
            {
                now.insert(tile.Key());
                for (int32_t i = 0; i < 4; ++i)
                    self(self, { tile.Level - 1, tile.At * 2 + glm::ivec2(i & 1, i >> 1) });
                return;
            }
            out.push_back(tile);
        };
        const int32_t top = layout.Levels - 1;
        const double size = static_cast<double>(layout.TileVoxels(top));
        const glm::ivec2 low(glm::floor((eye - layout.Far) / size)), high(glm::floor((eye + layout.Far) / size));
        for (int32_t z = low.y; z <= high.y; ++z)
            for (int32_t x = low.x; x <= high.x; ++x)
                visit(visit, { top, { x, z } });
        split = std::move(now);
    }

    void BuildFarMesh(const std::vector<VoxelFarCell>& cells, int32_t cell, const VoxelMaterialTable& materials, float voxelSizeWorldUnits,
                      const std::function<bool(int32_t x, int32_t z)>& drawn, VoxelFarMesh& out)
    {
        constexpr int32_t N = FarTileCells, Wide = N + 2;
        out = {};
        // Heights in steps of half a cell: blocks, as the voxels near by.
        const int32_t step = std::max(cell / 2, 1);
        auto snap = [step](int32_t y) { return static_cast<int32_t>(std::floor((y + step * 0.5) / step)) * step; };
        struct Square
        {
            int32_t Ground = 0, Low = 0, Top = 0; // Low < Top: a crown
            bool Drawn = false;
        };
        std::vector<Square> squares(static_cast<size_t>(Wide) * Wide);
        for (int32_t z = -1; z <= N; ++z)
            for (int32_t x = -1; x <= N; ++x)
            {
                const size_t i = (x + 1) + static_cast<size_t>(z + 1) * Wide;
                Square& square = squares[i];
                square.Ground = snap(cells[i].Ground);
                if (cells[i].CrownLow < cells[i].CrownTop)
                {
                    square.Top = std::max(snap(cells[i].CrownTop), square.Ground + step);
                    square.Low = std::clamp(snap(cells[i].CrownLow), square.Ground, square.Top - step);
                }
                square.Drawn = x >= 0 && z >= 0 && x < N && z < N && (!drawn || drawn(x, z));
            }

        const float size = static_cast<float>(cell) * voxelSizeWorldUnits;
        auto color = [&](MaterialId material, float shade) { return glm::vec4(glm::vec3(materials.Get(material).BaseColor) * shade, 1.0f); };
        auto quad = [&](const glm::vec3 (&corners)[4], const glm::vec3& normal, const glm::vec4& base, const float (&open)[4])
        {
            const uint32_t first = static_cast<uint32_t>(out.Positions.size());
            for (int32_t i = 0; i < 4; ++i)
            {
                out.Positions.push_back(corners[i]);
                out.Normals.push_back(normal);
                out.Colors.push_back(glm::vec4(glm::vec3(base), open[i]));
            }
            // (Along the diagonal that joins the more alike corners: the shade in a corner stays round.)
            if (std::abs(open[0] - open[2]) <= std::abs(open[1] - open[3]))
                out.Indices.insert(out.Indices.end(), { first, first + 1, first + 2, first, first + 2, first + 3 });
            else
                out.Indices.insert(out.Indices.end(), { first + 1, first + 2, first + 3, first + 1, first + 3, first });
        };
        auto y = [&](int32_t voxel) { return static_cast<float>(voxel) * voxelSizeWorldUnits; };

        for (int32_t z = 0; z < N; ++z)
            for (int32_t x = 0; x < N; ++x)
            {
                const size_t i = (x + 1) + static_cast<size_t>(z + 1) * Wide;
                const Square& square = squares[i];
                if (!square.Drawn)
                    continue;
                const bool crown = square.Low < square.Top;
                // A level face at `height`: each corner darker for each of the three squares around it that rise above.
                auto level = [&](int32_t height, const glm::vec4& base, float most)
                {
                    float open[4];
                    static constexpr int32_t Corner[4][2] = { { -1, -1 }, { -1, 1 }, { 1, 1 }, { 1, -1 } };
                    for (int32_t c = 0; c < 4; ++c)
                    {
                        const int32_t dx = Corner[c][0], dz = Corner[c][1];
                        int32_t higher = 0;
                        for (const size_t n : { i + dx, i + static_cast<ptrdiff_t>(dz) * Wide, i + dx + static_cast<ptrdiff_t>(dz) * Wide })
                            higher += std::max(squares[n].Ground, squares[n].Low < squares[n].Top ? squares[n].Top : squares[n].Ground) > height;
                        open[c] = most * (1.0f - 0.2f * static_cast<float>(higher));
                    }
                    const float x0 = x * size, x1 = (x + 1) * size, z0 = z * size, z1 = (z + 1) * size, h = y(height);
                    quad({ { x0, h, z0 }, { x0, h, z1 }, { x1, h, z1 }, { x1, h, z0 } }, glm::vec3(0.0f, 1.0f, 0.0f), base, open);
                };
                // (Under a crown: in its shade.)
                level(square.Ground, color(cells[i].GroundMaterial, crown ? 0.55f : 1.0f), crown ? 0.5f : 1.0f);
                if (crown)
                    level(square.Top, color(cells[i].CrownMaterial, 1.0f), 1.0f);

                static constexpr int32_t Side[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
                for (const auto& side : Side)
                {
                    const Square& next = squares[i + side[0] + static_cast<ptrdiff_t>(side[1]) * Wide];
                    auto wall = [&](int32_t from, int32_t to, const glm::vec4& base, float below)
                    {
                        if (from >= to)
                            return;
                        const float x0 = x * size, x1 = (x + 1) * size, z0 = z * size, z1 = (z + 1) * size, a = y(from), b = y(to);
                        const float open[4] = { below, below, 1.0f, 1.0f };
                        const glm::vec3 normal(side[0], 0.0f, side[1]);
                        if (side[0] > 0)
                            quad({ { x1, a, z1 }, { x1, a, z0 }, { x1, b, z0 }, { x1, b, z1 } }, normal, base, open);
                        else if (side[0] < 0)
                            quad({ { x0, a, z0 }, { x0, a, z1 }, { x0, b, z1 }, { x0, b, z0 } }, normal, base, open);
                        else if (side[1] > 0)
                            quad({ { x0, a, z1 }, { x1, a, z1 }, { x1, b, z1 }, { x0, b, z1 } }, normal, base, open);
                        else
                            quad({ { x1, a, z0 }, { x0, a, z0 }, { x0, b, z0 }, { x1, b, z0 } }, normal, base, open);
                    };
                    const glm::vec4 ground = color(cells[i].GroundMaterial, crown ? 0.55f : 1.0f);
                    wall(next.Drawn ? next.Ground : std::min(next.Ground, square.Ground) - cell, square.Ground, ground, 0.7f);
                    if (!crown)
                        continue;
                    const glm::vec4 leaves = color(cells[i].CrownMaterial, 1.0f);
                    const int32_t low = next.Drawn ? std::max(square.Low, std::min(next.Ground, square.Top)) : square.Low;
                    if (!next.Drawn || next.Low >= next.Top || next.Low >= square.Top || next.Top <= low)
                        wall(low, square.Top, leaves, 0.6f);
                    else
                    {
                        wall(low, next.Low, leaves, 0.6f);
                        wall(next.Top, square.Top, leaves, 0.75f);
                    }
                }
            }
    }
}
