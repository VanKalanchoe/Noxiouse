#include "MeshVoxelizer.h"

#include <ankerl/unordered_dense.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <format>
#include <limits>
#include <numeric>
#include <thread>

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

    VoxelKind KindOf(uint32_t color)
    {
        const uint32_t tag = color >> 24;
        return tag >= 0x80u && tag < 0xA0u ? VoxelKind::Light : tag >= 0x60u && tag < 0x80u ? VoxelKind::Metal : tag >= 0x40u && tag < 0x60u ? VoxelKind::Glass : VoxelKind::Surface;
    }
    float LightStrength(uint32_t color) { return std::exp2(static_cast<float>((color >> 24) & 31u) / 4.0f - 2.0f); }
    float GlassTransparency(uint32_t color) { return static_cast<float>((color >> 24) & 31u) / 31.0f; }
    float MetalRoughness(uint32_t color) { return static_cast<float>((color >> 24) & 31u) / 31.0f; }

    namespace
    {
        // The mesh in voxel units, its textures with smaller copies: what every box of the grid is made from.
        struct Prepared
        {
            const std::vector<VoxelizerTriangle>& Triangles;
            const std::vector<VoxelizerMaterial>& Materials;
            const VoxelizeSettings& Settings;
            glm::vec3 Origin{ 0.0f };
            glm::ivec3 Size{ 0 };
            std::vector<std::array<glm::vec3, 3>> Local;
            std::vector<std::vector<VoxelizerTexture>> Mips; // per texture: from its full size to one texel

            const VoxelizerMaterial* MaterialOf(const VoxelizerTriangle& t) const
            {
                return t.Material >= 0 && t.Material < static_cast<int32_t>(Materials.size()) ? &Materials[t.Material] : nullptr;
            }
            glm::vec4 Sample(int32_t texture, size_t level, const VoxelizerTriangle& t, const glm::vec3& bary) const
            {
                if (texture < 0 || texture >= static_cast<int32_t>(Mips.size()) || Mips[texture].empty())
                    return glm::vec4(1.0f);
                const std::vector<VoxelizerTexture>& mips = Mips[texture];
                return SampleTexture(mips[std::min(level, mips.size() - 1)], t.UVs[0] * bary.x + t.UVs[1] * bary.y + t.UVs[2] * bary.z);
            }
            // The copy of a texture whose texels are about as large as a voxel on this triangle: a voxel is the average of what it covers,
            // not one texel of it.
            size_t LevelOf(int32_t texture, size_t triangle) const
            {
                if (texture < 0 || texture >= static_cast<int32_t>(Mips.size()) || Mips[texture].empty())
                    return 0;
                const VoxelizerTriangle& t = Triangles[triangle];
                const auto& [a, b, c] = Local[triangle];
                const float area = glm::length(glm::cross(b - a, c - a));
                const glm::vec2 u = t.UVs[1] - t.UVs[0], v = t.UVs[2] - t.UVs[0];
                const float texels = std::abs(u.x * v.y - u.y * v.x) * Mips[texture][0].Width * Mips[texture][0].Height;
                if (!(area > 1e-12f) || !(texels > area))
                    return 0;
                return static_cast<size_t>(std::lround(std::min(0.5f * std::log2(texels / area), 16.0f)));
            }
            // Whether there is something at this point of the triangle (a leaf texture's transparent part: nothing).
            bool Visible(size_t triangle, const glm::vec3& bary) const
            {
                const VoxelizerTriangle& t = Triangles[triangle];
                const VoxelizerMaterial* m = MaterialOf(t);
                if (m && (m->IgnoreAlpha || m->Transparency > 0.0f))
                    return true;
                float alpha = t.Colors[0].a * bary.x + t.Colors[1].a * bary.y + t.Colors[2].a * bary.z;
                if (m)
                    alpha *= m->BaseColor.a * Sample(m->BaseColorTexture, 0, t, bary).a;
                return alpha >= (m && m->AlphaCutoff >= 0.0f ? m->AlphaCutoff : Settings.AlphaCutoff);
            }
            uint32_t ColorAt(size_t triangle, const glm::vec3& bary) const
            {
                const VoxelizerTriangle& t = Triangles[triangle];
                glm::vec4 color = t.Colors[0] * bary.x + t.Colors[1] * bary.y + t.Colors[2] * bary.z;
                const VoxelizerMaterial* m = MaterialOf(t);
                if (!m)
                    return PackSrgb(glm::vec3(color));
                if (const float most = std::max({ m->Emission.r, m->Emission.g, m->Emission.b }); most > 0.0f)
                {
                    const glm::vec3 light = m->Emission * glm::vec3(Sample(m->EmissionTexture, LevelOf(m->EmissionTexture, triangle), t, bary));
                    if (const float strength = std::max({ light.r, light.g, light.b }); strength >= 0.25f)
                    {
                        const int32_t step = std::clamp(static_cast<int32_t>(std::lround((std::log2(strength) + 2.0f) * 4.0f)), 0, 31);
                        return (PackSrgb(light / strength) & 0x00FFFFFFu) | (static_cast<uint32_t>(0x80 + step) << 24);
                    }
                }
                color *= m->BaseColor * Sample(m->BaseColorTexture, LevelOf(m->BaseColorTexture, triangle), t, bary);
                auto tagged = [](const glm::vec3& rgb, uint32_t tag, float share)
                { return (PackSrgb(rgb) & 0x00FFFFFFu) | ((tag + static_cast<uint32_t>(std::lround(std::clamp(share, 0.0f, 1.0f) * 31.0f))) << 24); };
                if (m->Transparency > 0.0f)
                    return tagged(glm::vec3(color), 0x40u, std::max(m->Transparency, 1.0f / 31.0f));
                if (m->Specular != glm::vec3(0.0f))
                {
                    const glm::vec4 texel = Sample(m->SpecularTexture, LevelOf(m->SpecularTexture, triangle), t, bary);
                    const glm::vec3 specular = m->Specular * glm::vec3(texel);
                    const float shine = std::max({ specular.r, specular.g, specular.b });
                    if (shine > 0.1f && shine > std::max({ color.r, color.g, color.b }))
                        return tagged(specular, 0x60u, 1.0f - (1.0f - m->Roughness) * texel.a);
                }
                else if (m->Metallic > 0.0f)
                {
                    // (Sample gives linear light from sRGB; these are plain numbers.)
                    const glm::vec4 texel = m->MetallicTexture >= 0 ? Sample(m->MetallicTexture, LevelOf(m->MetallicTexture, triangle), t, bary) : glm::vec4(1.0f);
                    if (m->Metallic * LinearToSrgb(texel.b) >= 0.5f)
                        return tagged(glm::vec3(color), 0x60u, m->Roughness * LinearToSrgb(texel.g));
                }
                return PackSrgb(glm::vec3(color));
            }
        };

        // Halved until one texel is left: averaged in linear light, transparent texels counting for less (a leaf's edge keeps its green).
        std::vector<VoxelizerTexture> MakeMips(const VoxelizerTexture& texture)
        {
            std::vector<VoxelizerTexture> mips;
            if (texture.Width <= 0 || texture.Height <= 0 || texture.Rgba.size() < static_cast<size_t>(texture.Width) * texture.Height * 4)
                return mips;
            static const std::array<float, 256> toLinear = []
            {
                std::array<float, 256> table{};
                for (int i = 0; i < 256; ++i)
                    table[i] = SrgbToLinear(static_cast<float>(i) / 255.0f);
                return table;
            }();
            mips.push_back(texture);
            while (mips.back().Width > 1 || mips.back().Height > 1)
            {
                const VoxelizerTexture& from = mips.back();
                VoxelizerTexture to;
                to.Width = std::max(from.Width / 2, 1);
                to.Height = std::max(from.Height / 2, 1);
                to.Rgba.resize(static_cast<size_t>(to.Width) * to.Height * 4);
                for (int32_t y = 0; y < to.Height; ++y)
                    for (int32_t x = 0; x < to.Width; ++x)
                    {
                        glm::vec3 sum(0.0f), plain(0.0f);
                        float alpha = 0.0f;
                        for (int k = 0; k < 4; ++k)
                        {
                            const int32_t fx = std::min(x * 2 + (k & 1), from.Width - 1), fy = std::min(y * 2 + (k >> 1), from.Height - 1);
                            const uint8_t* p = from.Rgba.data() + (static_cast<size_t>(fy) * from.Width + fx) * 4;
                            const glm::vec3 c(toLinear[p[0]], toLinear[p[1]], toLinear[p[2]]);
                            sum += c * static_cast<float>(p[3]);
                            plain += c;
                            alpha += p[3];
                        }
                        const uint32_t packed = PackSrgb(alpha > 0.0f ? sum / alpha : plain / 4.0f);
                        uint8_t* out = to.Rgba.data() + (static_cast<size_t>(y) * to.Width + x) * 4;
                        for (int k = 0; k < 3; ++k)
                            out[k] = static_cast<uint8_t>(packed >> (8 * k));
                        out[3] = static_cast<uint8_t>(alpha / 4.0f + 0.5f);
                    }
                mips.push_back(std::move(to));
            }
            return mips;
        }

        bool Prepare(Prepared& out, const std::vector<VoxelizerTexture>& textures, std::string& error)
        {
            if (out.Triangles.empty())
            {
                error = "the mesh has no triangles";
                return false;
            }
            const float size = out.Settings.VoxelSize;
            if (!(size > 0.0f))
            {
                error = "the voxel size must be above 0";
                return false;
            }
            glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
            for (const VoxelizerTriangle& t : out.Triangles)
                for (const glm::vec3& p : t.Positions)
                {
                    lo = glm::min(lo, p);
                    hi = glm::max(hi, p);
                }
            // The bounds on voxel boundaries, a voxel of room around: a 1 m cube at 10 cm is 10 voxels wide (the voxels whose centres it
            // holds). A flat mesh (thinner than a voxel along an axis: a plane, a sign) lies through voxel centres instead, so it is one layer.
            for (int a = 0; a < 3; ++a)
                out.Origin[a] = lo[a] - (hi[a] - lo[a] < size ? 1.5f : 1.0f) * size;
            const glm::dvec3 extent = glm::ceil(glm::dvec3(hi - out.Origin) / static_cast<double>(size));
            if (!(std::max({ extent.x, extent.y, extent.z }) + 1.0 <= out.Settings.MaxSide))
            {
                error = std::format("the model is {:.0f} x {:.0f} x {:.0f} voxels at this voxel size, more than {} along a side: choose a larger voxel size",
                                    extent.x - 1.0, extent.y - 1.0, extent.z - 1.0, out.Settings.MaxSide - 2);
                return false;
            }
            out.Size = glm::ivec3(extent) + glm::ivec3(1);
            out.Local.resize(out.Triangles.size());
            for (size_t i = 0; i < out.Triangles.size(); ++i)
                for (int k = 0; k < 3; ++k)
                    out.Local[i][k] = (out.Triangles[i].Positions[k] - out.Origin) / size;
            out.Mips.reserve(textures.size());
            for (const VoxelizerTexture& texture : textures)
                out.Mips.push_back(MakeMips(texture));
            return true;
        }

        void VoxelizeBox(const Prepared& mesh, const glm::ivec3& base, const glm::ivec3& dims, VoxelizedModel& out);
    }

    bool VoxelizeMesh(const std::vector<VoxelizerTriangle>& triangles, const std::vector<VoxelizerMaterial>& materials,
                      const std::vector<VoxelizerTexture>& textures, const VoxelizeSettings& settings, VoxelizedModel& out, std::string& error)
    {
        out = {};
        Prepared mesh{ triangles, materials, settings };
        if (!Prepare(mesh, textures, error))
            return false;
        VoxelizeBox(mesh, glm::ivec3(0), mesh.Size, out);
        return true;
    }

    namespace
    {
    // The voxels `base` .. `base + dims` of the mesh's grid.
    void VoxelizeBox(const Prepared& mesh, const glm::ivec3& base, const glm::ivec3& dims, VoxelizedModel& out)
    {
        const VoxelizeSettings& settings = mesh.Settings;
        const std::vector<std::array<glm::vec3, 3>>& local = mesh.Local;
        const size_t cellCount = static_cast<size_t>(dims.x) * dims.y * dims.z;
        out = {};
        out.Size = dims;
        out.Origin = mesh.Origin + glm::vec3(base) * settings.VoxelSize;
        auto cellIndex = [&dims](int32_t x, int32_t y, int32_t z) { return static_cast<size_t>(x) + static_cast<size_t>(dims.x) * (static_cast<size_t>(y) + static_cast<size_t>(dims.y) * static_cast<size_t>(z)); };

        // 1. The surface: the voxels a triangle passes through are solid (a box a little smaller than the voxel: a face lying on voxel
        //    boundaries -- a box's side -- makes neither layer solid, the inside fill decides); the voxels it touches (a box a little
        //    larger) remember the triangle closest to their centre, for their colour (texture x base colour x vertex colour there). Where
        //    the triangle is see-through (a leaf's texture around the leaf, a decal over a wall) it makes no voxel.
        //    Without the inside fill, a face on a voxel boundary makes the layer behind it solid.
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
            const glm::ivec3 from = glm::max(glm::ivec3(glm::floor(glm::min(a, glm::min(b, c)) - 0.01f)) - base, glm::ivec3(0));
            const glm::ivec3 to = glm::min(glm::ivec3(glm::floor(glm::max(a, glm::max(b, c)) + 0.01f)) - base, dims - 1);
            if (from.x > to.x || from.y > to.y || from.z > to.z)
                continue;
            const glm::vec3 normal = glm::cross(b - a, c - a);
            for (int32_t z = from.z; z <= to.z; ++z)
                for (int32_t y = from.y; y <= to.y; ++y)
                    for (int32_t x = from.x; x <= to.x; ++x)
                    {
                        const glm::vec3 center(base.x + x + 0.5f, base.y + y + 0.5f, base.z + z + 0.5f);
                        if (!TriangleBoxOverlap(center, 0.5f + 1e-3f, a, b, c))
                            continue;
                        const size_t cell = cellIndex(x, y, z);
                        const glm::vec3 bary = ClosestBarycentric(center, a, b, c);
                        if (!mesh.Visible(i, bary))
                            continue;
                        const glm::vec3 point = a * bary.x + b * bary.y + c * bary.z;
                        const float d2 = glm::dot(point - center, point - center);
                        if (state[cell] == 0 && (TriangleBoxOverlap(center, 0.5f - 1e-3f, a, b, c) ||
                                                 (!settings.SolidInside && d2 <= 0.501f * 0.501f && glm::dot(center - point, normal) < 0.0f)))
                            state[cell] = 1;
                        Hit& hit = nearest[cell];
                        if (d2 < hit.Distance2)
                            hit = { d2, static_cast<uint32_t>(i), bary };
                    }
        }

        // 2. The inside: a voxel whose centre the surface encloses -- the winding number along a ray through it, counted along each axis
        //    (the top-left rule takes a ray through an edge once); two of the three axes must agree, so a small hole in the mesh lets no
        //    whole row leak in or out.
        if (settings.SolidInside)
        {
            std::vector<uint8_t> votes(cellCount, 0);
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
                    const int32_t u0 = std::max(0, static_cast<int32_t>(std::floor(std::min({ p0[u], p1[u], p2[u] }) - 0.5)) - base[u]);
                    const int32_t u1 = std::min(dims[u] - 1, static_cast<int32_t>(std::ceil(std::max({ p0[u], p1[u], p2[u] }) - 0.5)) - base[u]);
                    const int32_t v0 = std::max(0, static_cast<int32_t>(std::floor(std::min({ p0[v], p1[v], p2[v] }) - 0.5)) - base[v]);
                    const int32_t v1 = std::min(dims[v] - 1, static_cast<int32_t>(std::ceil(std::max({ p0[v], p1[v], p2[v] }) - 0.5)) - base[v]);
                    for (int32_t cv = v0; cv <= v1; ++cv)
                        for (int32_t cu = u0; cu <= u1; ++cu)
                        {
                            const double pu = base[u] + cu + 0.5, pv = base[v] + cv + 0.5;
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
                            const float center = base[axis] + d + 0.5f;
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
                if (votes[cell] >= 2)
                    state[cell] = state[cell] == 1 ? 1 : 2;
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
        }

        // 2b. Colours: a solid voxel the surface touches takes the nearest triangle's colour, the rest of the inside the nearest coloured
        //     voxel's (a breadth-first fill inwards).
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
            out.Colors[cell] = mesh.ColorAt(hit.Triangle, hit.Bary);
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
    }

        // Colours (0xAABBGGRR, sorted, with how many voxels use each) brought down to at most `maxColors`: the palette (each entry of the
        // kind of its colours, a light's strength their average), and each colour's entry.
        void MakePalette(std::vector<std::pair<uint32_t, uint32_t>>& colors, int32_t maxColors, std::vector<uint32_t>& palette,
                         ankerl::unordered_dense::map<uint32_t, uint8_t>& indexOf);
    }

    bool VoxelizeScene(const std::vector<VoxelizerTriangle>& triangles, const std::vector<VoxelizerMaterial>& materials,
                       const std::vector<VoxelizerTexture>& textures, const VoxelizeSettings& settings, VoxelizedScene& out, std::string& error)
    {
        out = {};
        Prepared mesh{ triangles, materials, settings };
        if (!Prepare(mesh, textures, error))
            return false;

        // Box by box, each with a voxel around it: what a voxel is depends on its neighbours. (The grid's outermost layer is empty room; a
        // sheet lying on the scene's lower edge -- its ground -- has its voxels there when nothing is filled.)
        struct Box
        {
            glm::ivec3 Low{ 0 }, High{ 0 }; // the voxels it answers for (High: one past)
            std::vector<std::pair<uint32_t, uint32_t>> Voxels; // (place in the box, colour)
            uint64_t Surface = 0, Inside = 0;
        };
        std::vector<Box> boxes;
        const int32_t side = VoxelizedScene::PieceSide, first = settings.SolidInside ? 1 : 0;
        for (int32_t z = first; z < mesh.Size.z; z += side)
            for (int32_t y = first; y < mesh.Size.y; y += side)
                for (int32_t x = first; x < mesh.Size.x; x += side)
                    boxes.push_back({ glm::ivec3(x, y, z), glm::min(glm::ivec3(x, y, z) + side, mesh.Size) });
        std::atomic<size_t> next{ 0 };
        std::atomic<uint64_t> total{ 0 };
        auto work = [&]
        {
            for (size_t b = next++; b < boxes.size() && total <= VoxelizedScene::MaxVoxels; b = next++)
            {
                Box& box = boxes[b];
                VoxelizedModel model;
                VoxelizeBox(mesh, box.Low - 1, box.High - box.Low + 2, model);
                const glm::ivec3 size = box.High - box.Low;
                for (int32_t z = 0; z < size.z; ++z)
                    for (int32_t y = 0; y < size.y; ++y)
                        for (int32_t x = 0; x < size.x; ++x)
                            if (const uint32_t color = model.At(x + 1, y + 1, z + 1); color != 0)
                                box.Voxels.emplace_back(static_cast<uint32_t>(x) | static_cast<uint32_t>(y) << 8 | static_cast<uint32_t>(z) << 16, color);
                box.Voxels.shrink_to_fit();
                box.Surface = model.SurfaceVoxels; // (with the voxels around it: only the shares are used)
                box.Inside = model.InsideVoxels;
                total += box.Voxels.size();
            }
        };
        // (A box takes up to about 300 MB while it is made.)
        std::vector<std::thread> threads;
        for (size_t t = 1; t < std::min<size_t>(std::clamp(std::thread::hardware_concurrency() / 2u, 1u, 6u), boxes.size()); ++t)
            threads.emplace_back(work);
        work();
        for (std::thread& thread : threads)
            thread.join();
        if (total > VoxelizedScene::MaxVoxels)
        {
            error = std::format("the scene has more than {} million voxels: choose a larger voxel size{}", VoxelizedScene::MaxVoxels / 1'000'000,
                                settings.SolidInside ? " or turn Solid Inside off" : "");
            return false;
        }
        if (total == 0)
        {
            error = "the model has no voxels";
            return false;
        }

        // One palette for all: lights, glass and metal get entries of their own (a few lamps would vanish in a street's greys). A scene has millions
        // of colours: told apart to 6 bits a channel, more than 255 entries can show.
        const bool coarse = glm::any(glm::greaterThan(mesh.Size, glm::ivec3(side + 2)));
        auto key = [coarse](uint32_t color) { return coarse ? (color & 0xFFFCFCFCu) | ((color >> 6) & 0x00030303u) : color; };
        ankerl::unordered_dense::map<uint32_t, uint32_t> counts[4];
        for (const Box& box : boxes)
            for (const auto& [place, color] : box.Voxels)
                ++counts[static_cast<int>(KindOf(color))][key(color)];
        constexpr int32_t most[4] = { 255, 40, 12, 32 }; // (surfaces: what is left)
        ankerl::unordered_dense::map<uint32_t, uint8_t> entryOf;
        for (const VoxelKind kind : { VoxelKind::Light, VoxelKind::Glass, VoxelKind::Metal, VoxelKind::Surface })
        {
            std::vector<std::pair<uint32_t, uint32_t>> colors(counts[static_cast<int>(kind)].begin(), counts[static_cast<int>(kind)].end());
            std::sort(colors.begin(), colors.end());
            if (colors.empty())
                continue;
            std::vector<uint32_t> palette;
            ankerl::unordered_dense::map<uint32_t, uint8_t> indexOf;
            MakePalette(colors, std::min(most[static_cast<int>(kind)], 255 - static_cast<int32_t>(out.Colors)), palette, indexOf);
            for (const auto& [color, index] : indexOf)
                entryOf[color] = static_cast<uint8_t>(out.Colors + index);
            for (const uint32_t entry : palette)
                out.Palette[++out.Colors] = entry;
        }

        glm::ivec3 low(std::numeric_limits<int32_t>::max()), high(std::numeric_limits<int32_t>::min());
        for (Box& box : boxes)
        {
            if (box.Voxels.empty())
                continue;
            auto at = [](uint32_t place) { return glm::ivec3(place & 0xFFu, (place >> 8) & 0xFFu, place >> 16); };
            glm::ivec3 from(std::numeric_limits<int32_t>::max()), to(std::numeric_limits<int32_t>::min());
            for (const auto& [place, color] : box.Voxels)
            {
                from = glm::min(from, at(place));
                to = glm::max(to, at(place));
            }
            VoxelizedPiece& piece = out.Pieces.emplace_back();
            piece.Low = box.Low + from;
            piece.Size = to - from + 1;
            piece.Voxels = box.Voxels.size();
            piece.Indices.assign(static_cast<size_t>(piece.Size.x) * piece.Size.y * piece.Size.z, 0);
            for (const auto& [place, color] : box.Voxels)
            {
                const glm::ivec3 l = at(place) - from;
                piece.Indices[l.x + static_cast<size_t>(piece.Size.x) * (l.y + static_cast<size_t>(piece.Size.y) * l.z)] = entryOf[key(color)];
            }
            low = glm::min(low, piece.Low);
            high = glm::max(high, piece.Low + piece.Size);
            const uint64_t inside = box.Surface + box.Inside > 0 ? box.Voxels.size() * box.Inside / (box.Surface + box.Inside) : 0;
            out.InsideVoxels += inside;
            out.SurfaceVoxels += box.Voxels.size() - inside;
            out.Voxels += box.Voxels.size();
            box.Voxels = {};
        }
        out.Low = low;
        out.Size = high - low;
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
        ankerl::unordered_dense::map<uint32_t, uint8_t> indexOf;
        MakePalette(colors, maxColors, palette, indexOf);
        for (size_t cell = 0; cell < model.Colors.size(); ++cell)
            if (model.Colors[cell] != 0)
                indices[cell] = indexOf[model.Colors[cell] | 0xFF000000u];
    }

    namespace
    {
    void MakePalette(std::vector<std::pair<uint32_t, uint32_t>>& colors, int32_t maxColors, std::vector<uint32_t>& palette,
                     ankerl::unordered_dense::map<uint32_t, uint8_t>& indexOf)
    {
        auto channel = [](uint32_t color, int c) { return static_cast<int32_t>((color >> (8 * c)) & 0xFFu); };

        // Median cut: the box whose widest channel spans most (ties: the larger) split at its weighted median, until there are enough.
        struct Box
        {
            size_t Begin = 0, End = 0;
            int32_t Span = -1; // of its widest channel (-1: not looked at yet)
            int Widest = 0;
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
                if (boxes[b].Span < 0)
                    boxes[b].Span = span(boxes[b], boxes[b].Widest);
                if (boxes[b].Span > bestSpan)
                {
                    bestSpan = boxes[b].Span;
                    bestBox = b;
                    bestChannel = boxes[b].Widest;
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
            box.Span = -1;
            boxes.push_back(upper);
        }
        // Each box's weighted mean is a palette entry; its colours map to it.
        for (size_t b = 0; b < boxes.size(); ++b)
        {
            uint64_t sum[4] = { 0, 0, 0, 0 }, weight = 0; // (the fourth: a light's strength, how clear glass, how rough metal is)
            for (size_t i = boxes[b].Begin; i < boxes[b].End; ++i)
            {
                for (int c = 0; c < 4; ++c)
                    sum[c] += static_cast<uint64_t>(channel(colors[i].first, c)) * colors[i].second;
                weight += colors[i].second;
            }
            uint32_t entry = 0;
            for (int c = 0; c < 4; ++c)
                entry |= static_cast<uint32_t>((sum[c] + weight / 2) / std::max<uint64_t>(weight, 1)) << (8 * c);
            palette.push_back(entry);
            for (size_t i = boxes[b].Begin; i < boxes[b].End; ++i)
                indexOf[colors[i].first] = static_cast<uint8_t>(b + 1);
        }
    }
    }
}
