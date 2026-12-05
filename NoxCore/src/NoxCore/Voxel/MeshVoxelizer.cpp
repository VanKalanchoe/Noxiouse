#include "MeshVoxelizer.h"

#include <ankerl/unordered_dense.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <format>
#include <limits>
#include <numeric>

namespace Nox::Voxel
{
    namespace
    {
        float SrgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
        float LinearToSrgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }

        uint32_t PackSrgb(const glm::vec3& linear)
        {
            auto channel = [](float c) { return static_cast<uint32_t>(std::lround(std::clamp(LinearToSrgb(std::clamp(c, 0.0f, 1.0f)), 0.0f, 1.0f) * 255.0f)); };
            return channel(linear.r) | (channel(linear.g) << 8) | (channel(linear.b) << 16) | 0xFF000000u;
        }

        // Bilinear, repeating (glTF's default sampler), in sRGB bytes; the result linear RGB and alpha.
        glm::vec4 SampleTexture(const VoxelizerTexture& texture, glm::vec2 uv)
        {
            if (texture.Width <= 0 || texture.Height <= 0 || texture.Rgba.size() < static_cast<size_t>(texture.Width) * texture.Height * 4)
                return glm::vec4(1.0f);
            const float x = (uv.x - std::floor(uv.x)) * texture.Width - 0.5f, y = (uv.y - std::floor(uv.y)) * texture.Height - 0.5f;
            const int32_t x0 = static_cast<int32_t>(std::floor(x)), y0 = static_cast<int32_t>(std::floor(y));
            const float fx = x - x0, fy = y - y0;
            auto texel = [&](int32_t px, int32_t py)
            {
                px = ((px % texture.Width) + texture.Width) % texture.Width;
                py = ((py % texture.Height) + texture.Height) % texture.Height;
                const uint8_t* p = texture.Rgba.data() + (static_cast<size_t>(py) * texture.Width + px) * 4;
                return glm::vec4(p[0], p[1], p[2], p[3]) / 255.0f;
            };
            const glm::vec4 c = glm::mix(glm::mix(texel(x0, y0), texel(x0 + 1, y0), fx), glm::mix(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), fx), fy);
            return { SrgbToLinear(c.r), SrgbToLinear(c.g), SrgbToLinear(c.b), c.a };
        }

        // Akenine-Moller's triangle / box overlap (separating axes): box at `center` with half size `half`.
        bool TriangleBoxOverlap(const glm::vec3& center, float half, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
        {
            const glm::vec3 v0 = a - center, v1 = b - center, v2 = c - center;
            const glm::vec3 e0 = v1 - v0, e1 = v2 - v1, e2 = v0 - v2;
            auto axisTest = [&](const glm::vec3& axis)
            {
                const float p0 = glm::dot(v0, axis), p1 = glm::dot(v1, axis), p2 = glm::dot(v2, axis);
                const float r = half * (std::abs(axis.x) + std::abs(axis.y) + std::abs(axis.z));
                return !(std::min({ p0, p1, p2 }) > r || std::max({ p0, p1, p2 }) < -r);
            };
            const glm::vec3 axes[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
            for (const glm::vec3& u : axes)
                for (const glm::vec3& e : { e0, e1, e2 })
                {
                    const glm::vec3 axis = glm::cross(u, e);
                    if (glm::dot(axis, axis) > 1e-20f && !axisTest(axis))
                        return false;
                }
            for (int i = 0; i < 3; ++i)
                if (std::min({ v0[i], v1[i], v2[i] }) > half || std::max({ v0[i], v1[i], v2[i] }) < -half)
                    return false;
            const glm::vec3 normal = glm::cross(e0, e1);
            return glm::dot(normal, normal) <= 1e-20f || axisTest(normal);
        }

        // The closest point of triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5), as barycentric weights.
        glm::vec3 ClosestBarycentric(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
        {
            const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
            const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
            if (d1 <= 0.0f && d2 <= 0.0f)
                return { 1, 0, 0 };
            const glm::vec3 bp = p - b;
            const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
            if (d3 >= 0.0f && d4 <= d3)
                return { 0, 1, 0 };
            const float vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
            {
                const float v = d1 / (d1 - d3);
                return { 1 - v, v, 0 };
            }
            const glm::vec3 cp = p - c;
            const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
            if (d6 >= 0.0f && d5 <= d6)
                return { 0, 0, 1 };
            const float vb = d5 * d2 - d1 * d6;
            if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
            {
                const float w = d2 / (d2 - d6);
                return { 1 - w, 0, w };
            }
            const float va = d3 * d6 - d5 * d4;
            if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
            {
                const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
                return { 0, 1 - w, w };
            }
            const float denom = 1.0f / (va + vb + vc);
            const float v = vb * denom, w = vc * denom;
            return { 1 - v - w, v, w };
        }

        // The top-left fill rule's edge test (as rasterizers): a point on an edge belongs to exactly one of the two triangles sharing
        // it, so a ray through a shared edge or vertex of a closed mesh is counted once.
        bool InsideEdge(double w, double ex, double ey)
        {
            if (w != 0.0)
                return w > 0.0;
            return ey > 0.0 || (ey == 0.0 && ex < 0.0);
        }
    }

    bool VoxelizeMesh(const std::vector<VoxelizerTriangle>& triangles, const std::vector<VoxelizerMaterial>& materials,
                      const std::vector<VoxelizerTexture>& textures, const VoxelizeSettings& settings, VoxelizedModel& out, std::string& error)
    {
        out = {};
        if (triangles.empty())
        {
            error = "the mesh has no triangles";
            return false;
        }
        if (!(settings.VoxelSize > 0.0f))
        {
            error = "the voxel size must be above 0";
            return false;
        }
        glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
        for (const VoxelizerTriangle& t : triangles)
            for (const glm::vec3& p : t.Positions)
            {
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
        // The bounds on voxel boundaries, a voxel of room around: a 1 m cube at 10 cm is 10 voxels wide (the voxels whose centres it
        // holds). A flat mesh (thinner than a voxel along an axis: a plane, a sign) lies through voxel centres instead, so it is one layer.
        const float size = settings.VoxelSize;
        for (int a = 0; a < 3; ++a)
            out.Origin[a] = lo[a] - (hi[a] - lo[a] < size ? 1.5f : 1.0f) * size;
        const glm::vec3 extent = (hi - out.Origin) / size;
        out.Size = glm::ivec3(glm::ceil(extent)) + glm::ivec3(1);
        if (glm::any(glm::greaterThan(out.Size, glm::ivec3(settings.MaxSide))))
        {
            error = std::format("the model is {} x {} x {} voxels at this voxel size, more than {} along a side: choose a larger voxel size", out.Size.x - 2,
                                out.Size.y - 2, out.Size.z - 2, settings.MaxSide - 2);
            out = {};
            return false;
        }
        const glm::ivec3 dims = out.Size;
        const size_t cellCount = static_cast<size_t>(dims.x) * dims.y * dims.z;
        auto cellIndex = [&dims](int32_t x, int32_t y, int32_t z) { return static_cast<size_t>(x) + static_cast<size_t>(dims.x) * (static_cast<size_t>(y) + static_cast<size_t>(dims.y) * static_cast<size_t>(z)); };

        // Triangles in voxel units.
        std::vector<std::array<glm::vec3, 3>> local(triangles.size());
        for (size_t i = 0; i < triangles.size(); ++i)
            for (int k = 0; k < 3; ++k)
                local[i][k] = (triangles[i].Positions[k] - out.Origin) / size;

        auto surfaceColor = [&](size_t triangle, const glm::vec3& bary) -> glm::vec4
        {
            const VoxelizerTriangle& t = triangles[triangle];
            glm::vec4 color = t.Colors[0] * bary.x + t.Colors[1] * bary.y + t.Colors[2] * bary.z;
            if (t.Material >= 0 && t.Material < static_cast<int32_t>(materials.size()))
            {
                const VoxelizerMaterial& m = materials[t.Material];
                color *= m.BaseColor;
                if (m.BaseColorTexture >= 0 && m.BaseColorTexture < static_cast<int32_t>(textures.size()))
                    color *= SampleTexture(textures[m.BaseColorTexture], t.UVs[0] * bary.x + t.UVs[1] * bary.y + t.UVs[2] * bary.z);
            }
            return color;
        };

        // 1. The surface: the voxels a triangle passes through are solid (a box a little smaller than the voxel: a face lying on voxel
        //    boundaries -- a box's side -- makes neither layer solid, the inside fill decides); the voxels it touches (a box a little
        //    larger) remember the triangle closest to their centre, for their colour (texture x base colour x vertex colour there).
        struct Hit
        {
            float Distance2 = std::numeric_limits<float>::max();
            uint32_t Triangle = 0;
            glm::vec3 Bary{ 0.0f };
        };
        ankerl::unordered_dense::map<size_t, Hit> nearest;
        std::vector<uint8_t> state(cellCount, 0); // 1: the surface passes through it, 2: inside
        for (size_t i = 0; i < local.size(); ++i)
        {
            const auto& [a, b, c] = local[i];
            const glm::ivec3 from = glm::clamp(glm::ivec3(glm::floor(glm::min(a, glm::min(b, c)) - 0.01f)), glm::ivec3(0), dims - 1);
            const glm::ivec3 to = glm::clamp(glm::ivec3(glm::floor(glm::max(a, glm::max(b, c)) + 0.01f)), glm::ivec3(0), dims - 1);
            for (int32_t z = from.z; z <= to.z; ++z)
                for (int32_t y = from.y; y <= to.y; ++y)
                    for (int32_t x = from.x; x <= to.x; ++x)
                    {
                        const glm::vec3 center(x + 0.5f, y + 0.5f, z + 0.5f);
                        if (!TriangleBoxOverlap(center, 0.5f + 1e-3f, a, b, c))
                            continue;
                        const size_t cell = cellIndex(x, y, z);
                        if (state[cell] == 0 && TriangleBoxOverlap(center, 0.5f - 1e-3f, a, b, c))
                            state[cell] = 1;
                        const glm::vec3 bary = ClosestBarycentric(center, a, b, c);
                        const glm::vec3 point = a * bary.x + b * bary.y + c * bary.z;
                        const float d2 = glm::dot(point - center, point - center);
                        Hit& hit = nearest[cell];
                        if (d2 < hit.Distance2)
                            hit = { d2, static_cast<uint32_t>(i), bary };
                    }
        }

        // 2. The inside: a voxel whose centre the surface encloses -- the winding number along a ray through it, counted along each axis
        //    (the top-left rule takes a ray through an edge once); two of the three axes must agree, so a small hole in the mesh lets no
        //    whole row leak in or out.
        // (Counted for a shell too: its voxels are the enclosed ones the surface touches -- a box whose sides lie on voxel boundaries
        //  has no voxel the surface passes through.)
        std::vector<uint8_t> votes(cellCount, 0);
        {
            for (int axis = 0; axis < 3; ++axis)
            {
                const int u = (axis + 1) % 3, v = (axis + 2) % 3;
                // Per column (u, v): the depths where the surface crosses it, each +1 entering (the face looks against the ray), -1 leaving.
                std::vector<std::vector<std::pair<float, int8_t>>> columns(static_cast<size_t>(dims[u]) * dims[v]);
                for (const auto& tri : local)
                {
                    const glm::dvec3 a(tri[0]), b(tri[1]), c(tri[2]);
                    // The triangle projected along the axis, wound counter-clockwise (its sign says entering or leaving).
                    double area = (b[u] - a[u]) * (c[v] - a[v]) - (b[v] - a[v]) * (c[u] - a[u]);
                    if (area == 0.0)
                        continue; // (parallel to the ray)
                    const int8_t sign = area > 0.0 ? -1 : 1; // (a normal along +axis leaves the solid)
                    glm::dvec3 p0 = a, p1 = area > 0.0 ? b : c, p2 = area > 0.0 ? c : b;
                    area = std::abs(area);
                    const int32_t u0 = std::max(0, static_cast<int32_t>(std::floor(std::min({ p0[u], p1[u], p2[u] }) - 0.5)));
                    const int32_t u1 = std::min(dims[u] - 1, static_cast<int32_t>(std::ceil(std::max({ p0[u], p1[u], p2[u] }) - 0.5)));
                    const int32_t v0 = std::max(0, static_cast<int32_t>(std::floor(std::min({ p0[v], p1[v], p2[v] }) - 0.5)));
                    const int32_t v1 = std::min(dims[v] - 1, static_cast<int32_t>(std::ceil(std::max({ p0[v], p1[v], p2[v] }) - 0.5)));
                    for (int32_t cv = v0; cv <= v1; ++cv)
                        for (int32_t cu = u0; cu <= u1; ++cu)
                        {
                            const double pu = cu + 0.5, pv = cv + 0.5;
                            auto edge = [&](const glm::dvec3& s, const glm::dvec3& e, double& ex, double& ey)
                            {
                                ex = e[u] - s[u];
                                ey = e[v] - s[v];
                                return ex * (pv - s[v]) - ey * (pu - s[u]);
                            };
                            double ex, ey;
                            const double w0 = edge(p1, p2, ex, ey);
                            if (!InsideEdge(w0, ex, ey))
                                continue;
                            const double w1 = edge(p2, p0, ex, ey);
                            if (!InsideEdge(w1, ex, ey))
                                continue;
                            const double w2 = edge(p0, p1, ex, ey);
                            if (!InsideEdge(w2, ex, ey))
                                continue;
                            const double depth = (w0 * p0[axis] + w1 * p1[axis] + w2 * p2[axis]) / area;
                            columns[static_cast<size_t>(cu) + static_cast<size_t>(dims[u]) * cv].emplace_back(static_cast<float>(depth), sign);
                        }
                }
                for (int32_t cv = 0; cv < dims[v]; ++cv)
                    for (int32_t cu = 0; cu < dims[u]; ++cu)
                    {
                        auto& hits = columns[static_cast<size_t>(cu) + static_cast<size_t>(dims[u]) * cv];
                        if (hits.empty())
                            continue;
                        std::sort(hits.begin(), hits.end());
                        int32_t winding = 0;
                        size_t next = 0;
                        for (int32_t d = 0; d < dims[axis]; ++d)
                        {
                            const float center = d + 0.5f;
                            while (next < hits.size() && hits[next].first < center)
                                winding += hits[next++].second;
                            if (winding != 0)
                            {
                                glm::ivec3 cell;
                                cell[axis] = d;
                                cell[u] = cu;
                                cell[v] = cv;
                                ++votes[cellIndex(cell.x, cell.y, cell.z)];
                            }
                        }
                    }
            }
            for (size_t cell = 0; cell < cellCount; ++cell)
                if (votes[cell] >= 2 && (settings.SolidInside || nearest.contains(cell)))
                    state[cell] = state[cell] == 1 ? 1 : 2;
        }
        // A voxel the surface only clips, its centre outside, beside the inside of a solid (26 neighbours): left out -- a solid is the
        // voxels whose centres it holds (a 0.37 m box is 4 voxels at 10 cm, not 5). Thin open surfaces (a plane, a leaf: nothing inside
        // next to them) keep their voxels.
        {
            std::vector<size_t> drop;
            for (int32_t z = 0; z < dims.z; ++z)
                for (int32_t y = 0; y < dims.y; ++y)
                    for (int32_t x = 0; x < dims.x; ++x)
                    {
                        const size_t cell = cellIndex(x, y, z);
                        if (state[cell] != 1 || votes[cell] >= 2)
                            continue;
                        bool besideInside = false;
                        for (int dz = -1; dz <= 1 && !besideInside; ++dz)
                            for (int dy = -1; dy <= 1 && !besideInside; ++dy)
                                for (int dx = -1; dx <= 1 && !besideInside; ++dx)
                                {
                                    const glm::ivec3 n(x + dx, y + dy, z + dz);
                                    besideInside = glm::all(glm::greaterThanEqual(n, glm::ivec3(0))) && glm::all(glm::lessThan(n, dims)) &&
                                                   votes[cellIndex(n.x, n.y, n.z)] >= 2;
                                }
                        if (besideInside)
                            drop.push_back(cell);
                    }
            for (size_t cell : drop)
                state[cell] = 0;
        }

        // 2b. Colours: a solid voxel the surface touches takes the nearest triangle's colour (a surface-only voxel whose colour is cut out
        //     -- a leaf texture's transparent part -- is dropped); the rest of the inside the nearest coloured voxel's (a breadth-first
        //     fill inwards).
        //     Every voxel the surface touches seeds the fill -- also those left out above (a face between voxel centres touches the
        //     outside layer, not the solid one behind it: that one takes the face's colour, not a farther surface's).
        out.Colors.assign(cellCount, 0u);
        std::deque<size_t> frontier;
        std::vector<uint8_t> uncoloured(cellCount, 0);
        for (size_t cell = 0; cell < cellCount; ++cell)
            uncoloured[cell] = state[cell] != 0 && !nearest.contains(cell);
        std::vector<size_t> seeds;
        seeds.reserve(nearest.size());
        for (const auto& [cell, hit] : nearest)
            seeds.push_back(cell);
        std::sort(seeds.begin(), seeds.end()); // (a fixed order: the same colours every time)
        for (size_t cell : seeds)
        {
            const Hit& hit = nearest[cell];
            const glm::vec4 color = surfaceColor(hit.Triangle, hit.Bary);
            if (color.a < settings.AlphaCutoff)
            {
                if (state[cell] == 1)
                    state[cell] = 0; // (a cut-out leaf's transparent part)
                else if (state[cell] == 2)
                    uncoloured[cell] = 1;
                continue;
            }
            out.Colors[cell] = PackSrgb(glm::vec3(color));
            frontier.push_back(cell);
        }
        {
            const size_t sx = 1, sy = static_cast<size_t>(dims.x), sz = static_cast<size_t>(dims.x) * dims.y;
            while (!frontier.empty())
            {
                const size_t cell = frontier.front();
                frontier.pop_front();
                const int32_t x = static_cast<int32_t>(cell % dims.x), y = static_cast<int32_t>((cell / dims.x) % dims.y),
                              z = static_cast<int32_t>(cell / (static_cast<size_t>(dims.x) * dims.y));
                const std::pair<bool, size_t> neighbours[6] = { { x > 0, cell - sx }, { x + 1 < dims.x, cell + sx }, { y > 0, cell - sy },
                                                                { y + 1 < dims.y, cell + sy }, { z > 0, cell - sz }, { z + 1 < dims.z, cell + sz } };
                for (const auto& [valid, next] : neighbours)
                    if (valid && uncoloured[next])
                    {
                        uncoloured[next] = 0;
                        out.Colors[next] = out.Colors[cell];
                        frontier.push_back(next);
                    }
            }
            for (size_t cell = 0; cell < cellCount; ++cell)
                if (uncoloured[cell]) // (enclosed, no coloured voxel connected: cannot happen for a closed surface; grey)
                    out.Colors[cell] = 0xFF808080u;
        }
        for (size_t cell = 0; cell < cellCount; ++cell)
        {
            if (state[cell] == 0)
                out.Colors[cell] = 0; // (a seed outside the solid)
            else if (out.Colors[cell] != 0)
                ++(nearest.contains(cell) ? out.SurfaceVoxels : out.InsideVoxels);
        }
        return true;
    }

    void QuantizeColors(const VoxelizedModel& model, int32_t maxColors, std::vector<uint32_t>& palette, std::vector<uint8_t>& indices)
    {
        maxColors = std::clamp(maxColors, 1, 255);
        palette.clear();
        indices.assign(model.Colors.size(), 0);
        // The distinct colours and how many voxels use each, in a fixed order.
        ankerl::unordered_dense::map<uint32_t, uint32_t> counts;
        for (uint32_t color : model.Colors)
            if (color != 0)
                ++counts[color | 0xFF000000u];
        std::vector<std::pair<uint32_t, uint32_t>> colors(counts.begin(), counts.end());
        std::sort(colors.begin(), colors.end());
        if (colors.empty())
            return;
        auto channel = [](uint32_t color, int c) { return static_cast<int32_t>((color >> (8 * c)) & 0xFFu); };

        // Median cut: the box whose widest channel spans most (ties: the larger) split at its weighted median, until there are enough.
        struct Box
        {
            size_t Begin = 0, End = 0;
        };
        std::vector<Box> boxes{ { 0, colors.size() } };
        auto span = [&](const Box& box, int& widest)
        {
            int32_t best = -1;
            for (int c = 0; c < 3; ++c)
            {
                int32_t lo = 255, hi = 0;
                for (size_t i = box.Begin; i < box.End; ++i)
                {
                    lo = std::min(lo, channel(colors[i].first, c));
                    hi = std::max(hi, channel(colors[i].first, c));
                }
                if (hi - lo > best)
                {
                    best = hi - lo;
                    widest = c;
                }
            }
            return best;
        };
        while (static_cast<int32_t>(boxes.size()) < maxColors)
        {
            int32_t bestSpan = 0;
            size_t bestBox = boxes.size();
            int bestChannel = 0;
            for (size_t b = 0; b < boxes.size(); ++b)
            {
                if (boxes[b].End - boxes[b].Begin < 2)
                    continue;
                int widest = 0;
                const int32_t s = span(boxes[b], widest);
                if (s > bestSpan)
                {
                    bestSpan = s;
                    bestBox = b;
                    bestChannel = widest;
                }
            }
            if (bestBox == boxes.size())
                break; // (every box one colour)
            Box& box = boxes[bestBox];
            std::stable_sort(colors.begin() + static_cast<std::ptrdiff_t>(box.Begin), colors.begin() + static_cast<std::ptrdiff_t>(box.End),
                             [&](const auto& a, const auto& b) { return channel(a.first, bestChannel) < channel(b.first, bestChannel); });
            uint64_t total = 0;
            for (size_t i = box.Begin; i < box.End; ++i)
                total += colors[i].second;
            uint64_t running = 0;
            size_t split = box.Begin + 1;
            for (size_t i = box.Begin; i < box.End - 1; ++i)
            {
                running += colors[i].second;
                split = i + 1;
                if (running * 2 >= total)
                    break;
            }
            const Box upper{ split, box.End };
            box.End = split;
            boxes.push_back(upper);
        }
        // Each box's weighted mean is a palette entry; its colours map to it.
        ankerl::unordered_dense::map<uint32_t, uint8_t> indexOf;
        for (size_t b = 0; b < boxes.size(); ++b)
        {
            uint64_t sum[3] = { 0, 0, 0 }, weight = 0;
            for (size_t i = boxes[b].Begin; i < boxes[b].End; ++i)
            {
                for (int c = 0; c < 3; ++c)
                    sum[c] += static_cast<uint64_t>(channel(colors[i].first, c)) * colors[i].second;
                weight += colors[i].second;
            }
            uint32_t entry = 0xFF000000u;
            for (int c = 0; c < 3; ++c)
                entry |= static_cast<uint32_t>((sum[c] + weight / 2) / std::max<uint64_t>(weight, 1)) << (8 * c);
            palette.push_back(entry);
            for (size_t i = boxes[b].Begin; i < boxes[b].End; ++i)
                indexOf[colors[i].first] = static_cast<uint8_t>(b + 1);
        }
        for (size_t cell = 0; cell < model.Colors.size(); ++cell)
            if (model.Colors[cell] != 0)
                indices[cell] = indexOf[model.Colors[cell] | 0xFF000000u];
    }
}
