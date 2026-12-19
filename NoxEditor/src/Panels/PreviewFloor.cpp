#include "PreviewFloor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include <glm/glm.hpp>

#include "NoxCore/Core/WorldUnits.h"

namespace Nox::PreviewFloor
{
    namespace
    {
        float SrgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
        float LinearToSrgb(float c)
        {
            c = std::clamp(c, 0.0f, 1.0f);
            return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
        }

        uint32_t Hash(uint32_t x, uint32_t y, uint32_t seed)
        {
            uint32_t h = x * 0x8DA6B343u ^ y * 0xD8163841u ^ seed * 0xCB1AB31Fu;
            h ^= h >> 15;
            h *= 0x2C1B3C6Du;
            h ^= h >> 12;
            h *= 0x297A2D39u;
            h ^= h >> 15;
            return h;
        }
        float Random(uint32_t x, uint32_t y, uint32_t seed) { return static_cast<float>(Hash(x, y, seed) & 0xFFFFFFu) / 16777215.0f; }

        // Value noise on a lattice of `cells` x `cells` that wraps at the tile's edge (the texture repeats without a seam), -1..1.
        float TileNoise(float u, float v, uint32_t cells, uint32_t seed)
        {
            const float x = u * static_cast<float>(cells);
            const float y = v * static_cast<float>(cells);
            const int x0 = static_cast<int>(std::floor(x));
            const int y0 = static_cast<int>(std::floor(y));
            const float fx = x - static_cast<float>(x0);
            const float fy = y - static_cast<float>(y0);
            auto at = [&](int ix, int iy)
            {
                const uint32_t wx = static_cast<uint32_t>(((ix % static_cast<int>(cells)) + static_cast<int>(cells)) % static_cast<int>(cells));
                const uint32_t wy = static_cast<uint32_t>(((iy % static_cast<int>(cells)) + static_cast<int>(cells)) % static_cast<int>(cells));
                return Random(wx, wy, seed) * 2.0f - 1.0f;
            };
            const float sx = fx * fx * (3.0f - 2.0f * fx);
            const float sy = fy * fy * (3.0f - 2.0f * fy);
            const float top = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * sx;
            const float bottom = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * sx;
            return top + (bottom - top) * sy;
        }

        // Distance (in tiles) from `t` to the nearest multiple of `step`.
        float DistanceToLine(float t, float step)
        {
            const float m = std::fmod(t, step);
            return std::min(m, step - m);
        }

        // The tile's brightness (a factor on the concrete's colour) at one point, without filtering.
        float Pattern(float u, float v)
        {
            float shade = 1.0f;
            // Faint lines every quarter tile.
            if (std::min(DistanceToLine(u, 0.25f), DistanceToLine(v, 0.25f)) < 0.0013f)
                shade *= 0.86f;
            // Darker lines at the tile's edges.
            if (std::min(DistanceToLine(u, 1.0f), DistanceToLine(v, 1.0f)) < 0.0016f)
                shade *= 0.80f;
            // A "+" at the tile's corner: arms 0.07 tile long each way, 0.012 tile thick.
            const float du = DistanceToLine(u, 1.0f);
            const float dv = DistanceToLine(v, 1.0f);
            if ((du < 0.07f && dv < 0.006f) || (dv < 0.07f && du < 0.006f))
                shade *= 0.42f;
            return shade;
        }
    }

    TextureData BuildTexture()
    {
        const uint32_t size = TextureSize;
        // The concrete's colour: the light blue-grey of the screenshots' lit floor (sRGB 150, 158, 172), as the albedo.
        const glm::vec3 base(SrgbToLinear(150.0f / 255.0f), SrgbToLinear(158.0f / 255.0f), SrgbToLinear(172.0f / 255.0f));

        // Mip 0 in linear light, 2 x 2 samples a texel (the lines' edges smooth).
        std::vector<glm::vec3> level(static_cast<size_t>(size) * size);
        for (uint32_t y = 0; y < size; ++y)
        {
            for (uint32_t x = 0; x < size; ++x)
            {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
                const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
                float pattern = 0.0f;
                for (int sy = 0; sy < 2; ++sy)
                    for (int sx = 0; sx < 2; ++sx)
                        pattern += Pattern((static_cast<float>(x) + 0.25f + 0.5f * static_cast<float>(sx)) / static_cast<float>(size),
                                           (static_cast<float>(y) + 0.25f + 0.5f * static_cast<float>(sy)) / static_cast<float>(size));
                pattern *= 0.25f;
                // Concrete: blotches over several sizes, then fine grain and a few dark specks.
                const float blotches = 0.6f * TileNoise(u, v, 8, 1) + 0.4f * TileNoise(u, v, 32, 2);
                const float grain = 0.5f * TileNoise(u, v, 256, 3) + 0.5f * (Random(x, y, 4) * 2.0f - 1.0f);
                float shade = 1.0f + 0.06f * blotches + 0.05f * grain;
                if (Random(x, y, 5) < 0.004f)
                    shade *= 0.8f;
                level[static_cast<size_t>(y) * size + x] = base * (shade * pattern);
            }
        }

        // The mip chain: each level the average of four texels of the one above (in linear light), stored as sRGB bytes.
        uint32_t mipLevels = 1;
        for (uint32_t s = size; s > 1; s >>= 1)
            ++mipLevels;
        size_t total = 0;
        for (uint32_t mip = 0, s = size; mip < mipLevels; ++mip, s = std::max(s >> 1, 1u))
            total += static_cast<size_t>(s) * s * 4;

        TextureData data;
        data.Width = size;
        data.Height = size;
        data.MipLevels = mipLevels;
        data.Format = NRI_FORMAT_SRGBA8;
        data.Data.Allocate(total);
        size_t offset = 0;
        uint32_t s = size;
        for (uint32_t mip = 0; mip < mipLevels; ++mip)
        {
            data.MipOffsets.push_back(offset);
            uint8_t* out = data.Data.Data + offset;
            for (size_t i = 0; i < static_cast<size_t>(s) * s; ++i)
            {
                out[i * 4 + 0] = static_cast<uint8_t>(std::lround(LinearToSrgb(level[i].r) * 255.0f));
                out[i * 4 + 1] = static_cast<uint8_t>(std::lround(LinearToSrgb(level[i].g) * 255.0f));
                out[i * 4 + 2] = static_cast<uint8_t>(std::lround(LinearToSrgb(level[i].b) * 255.0f));
                out[i * 4 + 3] = 255;
            }
            offset += static_cast<size_t>(s) * s * 4;
            if (s == 1)
                break;
            const uint32_t next = s >> 1;
            std::vector<glm::vec3> smaller(static_cast<size_t>(next) * next);
            for (uint32_t y = 0; y < next; ++y)
                for (uint32_t x = 0; x < next; ++x)
                    smaller[static_cast<size_t>(y) * next + x] = 0.25f * (level[(2 * y) * s + 2 * x] + level[(2 * y) * s + 2 * x + 1] +
                                                                           level[(2 * y + 1) * s + 2 * x] + level[(2 * y + 1) * s + 2 * x + 1]);
            level = std::move(smaller);
            s = next;
        }
        return data;
    }

    void BuildSlab(uint32_t sideTiles, std::vector<shaderio::Vertex>& vertices, std::vector<uint32_t>& indices)
    {
        vertices.clear();
        indices.clear();
        const float half = 0.5f * static_cast<float>(sideTiles);
        const float bottom = -Thickness;

        // One face: four corners going round it, its outward normal, the direction U grows in; UVs from the corners' positions.
        auto face = [&](const std::array<glm::vec3, 4>& corners, const glm::vec3& normal, const glm::vec3& uAxis, const glm::vec3& vAxis)
        {
            const uint32_t first = static_cast<uint32_t>(vertices.size());
            for (const glm::vec3& corner : corners)
            {
                shaderio::Vertex vertex{};
                vertex.pos = corner;
                vertex.normal = normal;
                vertex.uv0 = glm::vec2(glm::dot(corner, uAxis), glm::dot(corner, vAxis));
                vertex.tangent = glm::vec4(uAxis, 1.0f);
                vertices.push_back(vertex);
            }
            // Front faces counter-clockwise seen from outside: the winding whose cross product points along the normal.
            const glm::vec3 turn = glm::cross(corners[1] - corners[0], corners[2] - corners[0]);
            if (glm::dot(turn, normal) > 0.0f)
                indices.insert(indices.end(), { first, first + 1, first + 2, first, first + 2, first + 3 });
            else
                indices.insert(indices.end(), { first, first + 2, first + 1, first, first + 3, first + 2 });
        };

        const glm::vec3 x(1.0f, 0.0f, 0.0f), y(0.0f, 1.0f, 0.0f), z(0.0f, 0.0f, 1.0f);
        // Top and bottom: U along X, V along Z (the corner of a tile at the centre).
        face({ glm::vec3(-half, 0.0f, -half), glm::vec3(half, 0.0f, -half), glm::vec3(half, 0.0f, half), glm::vec3(-half, 0.0f, half) }, y, x, z);
        face({ glm::vec3(-half, bottom, -half), glm::vec3(half, bottom, -half), glm::vec3(half, bottom, half), glm::vec3(-half, bottom, half) }, -y, x, z);
        // The four sides: U along the edge, V down from the top (so the tile's edge line runs along the slab's top edge).
        face({ glm::vec3(-half, 0.0f, half), glm::vec3(half, 0.0f, half), glm::vec3(half, bottom, half), glm::vec3(-half, bottom, half) }, z, x, -y);
        face({ glm::vec3(-half, 0.0f, -half), glm::vec3(half, 0.0f, -half), glm::vec3(half, bottom, -half), glm::vec3(-half, bottom, -half) }, -z, x, -y);
        face({ glm::vec3(half, 0.0f, -half), glm::vec3(half, 0.0f, half), glm::vec3(half, bottom, half), glm::vec3(half, bottom, -half) }, x, z, -y);
        face({ glm::vec3(-half, 0.0f, -half), glm::vec3(-half, 0.0f, half), glm::vec3(-half, bottom, half), glm::vec3(-half, bottom, -half) }, -x, z, -y);
    }

    float TileSize(float radius)
    {
        const float meters = WorldUnits::ToMeters(std::max(radius, 0.0f));
        const float tile = std::pow(10.0f, std::round(std::log10(std::max(meters, 1e-6f))));
        return WorldUnits::FromMeters(std::max(tile, 0.01f));
    }

    uint32_t SideTiles(float radius, float tileSize)
    {
        const float tiles = std::ceil(10.0f * radius / std::max(tileSize, 1e-6f));
        uint32_t side = static_cast<uint32_t>(std::clamp(tiles, 8.0f, 4096.0f));
        return side + (side & 1u);
    }
}
