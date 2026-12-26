#pragma once
// A cached sun shadow cascade that moves with the camera (Passes/ShadowMapPasses.cpp, the voxel world's layer): the texels it still shows
// are copied from its old place, and only the rest is drawn -- the strips it uncovered and the rectangles whose voxels changed. (Drawn
// again whole, a cascade of 10 cm voxels took 6-9 ms of one frame, several times a second while walking.) Plain integer geometry,
// tested offline.

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace Nox
{
    // Texels [X0, X1) x [Y0, Y1) of a square map, from its top left corner.
    struct TexelRect
    {
        int32_t X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;

        bool IsEmpty() const { return X1 <= X0 || Y1 <= Y0; }
        int64_t Area() const { return IsEmpty() ? 0 : static_cast<int64_t>(X1 - X0) * (Y1 - Y0); }
        bool operator==(const TexelRect&) const = default;
    };

    inline TexelRect UnionOf(const TexelRect& a, const TexelRect& b)
    {
        return { std::min(a.X0, b.X0), std::min(a.Y0, b.Y0), std::max(a.X1, b.X1), std::max(a.Y1, b.Y1) };
    }

    // What the map shows for the first time after a move: texel p shows what texel p + (offsetX, offsetY) showed before.
    inline std::vector<TexelRect> UncoveredStrips(int32_t offsetX, int32_t offsetY, int32_t resolution)
    {
        std::vector<TexelRect> strips;
        const int32_t x = std::clamp(offsetX, -resolution, resolution), y = std::clamp(offsetY, -resolution, resolution);
        if (x != 0)
            strips.push_back(x > 0 ? TexelRect{ resolution - x, 0, resolution, resolution } : TexelRect{ 0, 0, -x, resolution });
        if (y != 0)
            strips.push_back(y > 0 ? TexelRect{ 0, resolution - y, resolution, resolution } : TexelRect{ 0, 0, resolution, -y });
        return strips;
    }

    // The rectangles clipped to the map and joined (always the two that add the least new area) until at most `most` are left.
    inline std::vector<TexelRect> JoinRects(const std::vector<TexelRect>& rects, size_t most, int32_t resolution)
    {
        std::vector<TexelRect> joined;
        for (TexelRect rect : rects)
        {
            rect = { std::max(rect.X0, 0), std::max(rect.Y0, 0), std::min(rect.X1, resolution), std::min(rect.Y1, resolution) };
            if (rect.IsEmpty())
                continue;
            joined.push_back(rect);
            while (joined.size() > std::max<size_t>(most, 1))
            {
                size_t bestA = 0, bestB = 1;
                int64_t least = std::numeric_limits<int64_t>::max();
                for (size_t a = 0; a < joined.size(); ++a)
                    for (size_t b = a + 1; b < joined.size(); ++b)
                        if (const int64_t added = UnionOf(joined[a], joined[b]).Area() - joined[a].Area() - joined[b].Area(); added < least)
                        {
                            least = added;
                            bestA = a;
                            bestB = b;
                        }
                joined[bestA] = UnionOf(joined[bestA], joined[bestB]);
                joined.erase(joined.begin() + static_cast<std::ptrdiff_t>(bestB));
            }
        }
        return joined;
    }
}
