#include "VoxelWorldGenMap.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <thread>

namespace Nox::Voxel
{
    namespace
    {
        glm::vec3 ReadColor(const std::string& text)
        {
            if (text.size() != 7 || text[0] != '#')
                return glm::vec3(0.5f);
            const uint32_t rgb = static_cast<uint32_t>(std::strtoul(text.c_str() + 1, nullptr, 16));
            return glm::vec3(static_cast<float>((rgb >> 16) & 255u), static_cast<float>((rgb >> 8) & 255u), static_cast<float>(rgb & 255u)) / 255.0f;
        }
    }

    bool VoxelWorldGenMap::Make(const VoxelBiomeTerrain& terrain, float voxelSize, glm::dvec2 center, double metersPerPixel, int32_t width, int32_t height,
                                Look look, VoxelWorldGenMap& out, const std::atomic<bool>* cancel)
    {
        if (!terrain.Error().empty() || width < 1 || height < 1 || !(metersPerPixel > 0.0) || !(voxelSize > 0.0f))
            return false;
        const size_t count = static_cast<size_t>(width) * height;
        out.Width = width;
        out.Height = height;
        out.MetersPerPixel = metersPerPixel;
        out.Corner = center - glm::dvec2(width, height) * 0.5 * metersPerPixel;
        out.Pixels.assign(count * 4, 255);
        out.Heights.assign(count, 0.0f);
        out.Biomes.assign(count, 0);

        // In squares: few biome areas reach into each, so a point has few distances to compare.
        constexpr int32_t Tile = 64;
        const int32_t tilesX = (width + Tile - 1) / Tile, tiles = tilesX * ((height + Tile - 1) / Tile);
        std::atomic<int32_t> next{ 0 };
        auto stopped = [&]() { return cancel && cancel->load(std::memory_order_relaxed); };
        auto work = [&]()
        {
            std::vector<glm::ivec2> voxels;
            std::vector<float> heights;
            std::vector<uint8_t> ground, biomes;
            for (int32_t t = next.fetch_add(1); t < tiles && !stopped(); t = next.fetch_add(1))
            {
                const glm::ivec2 low(t % tilesX * Tile, t / tilesX * Tile), high = glm::min(low + Tile, glm::ivec2(width, height));
                voxels.clear();
                for (int32_t y = low.y; y < high.y; ++y)
                    for (int32_t x = low.x; x < high.x; ++x)
                        voxels.push_back(glm::ivec2(glm::floor((out.Corner + glm::dvec2(x + 0.5, y + 0.5) * metersPerPixel) / static_cast<double>(voxelSize))));
                terrain.Sample(voxels, heights, ground, &biomes);
                size_t i = 0;
                for (int32_t y = low.y; y < high.y; ++y)
                    for (int32_t x = low.x; x < high.x; ++x, ++i)
                    {
                        out.Heights[x + static_cast<size_t>(y) * width] = heights[i];
                        out.Biomes[x + static_cast<size_t>(y) * width] = biomes[i];
                    }
            }
        };
        std::vector<std::thread> threads;
        for (uint32_t i = 1; i < std::clamp(std::thread::hardware_concurrency() / 2u, 1u, 8u); ++i)
            threads.emplace_back(work);
        work();
        for (std::thread& thread : threads)
            thread.join();
        if (stopped())
            return false;

        const VoxelWorldGen& settings = terrain.Settings();
        std::vector<glm::vec3> colors;
        for (const VoxelBiome& biome : settings.Biomes)
            colors.push_back(ReadColor(biome.Color));
        const auto [lowest, highest] = std::minmax_element(out.Heights.begin(), out.Heights.end());
        const float bottom = settings.Water ? std::max(*lowest, settings.WaterLevel) : *lowest, range = std::max(*highest - bottom, 1.0f);
        for (int32_t y = 0; y < height; ++y)
            for (int32_t x = 0; x < width; ++x)
            {
                const size_t i = x + static_cast<size_t>(y) * width;
                const float h = out.Heights[i];
                glm::vec3 color;
                if (settings.Water && h < settings.WaterLevel)
                    color = glm::mix(glm::vec3(0.27f, 0.60f, 0.70f), glm::vec3(0.13f, 0.37f, 0.52f), std::clamp((settings.WaterLevel - h) / 2.0f, 0.0f, 1.0f));
                else
                {
                    // The light from the top left, as on printed maps.
                    const float right = out.Heights[std::min(x + 1, width - 1) + static_cast<size_t>(y) * width], left = out.Heights[std::max(x - 1, 0) + static_cast<size_t>(y) * width];
                    const float down = out.Heights[x + static_cast<size_t>(std::min(y + 1, height - 1)) * width], up = out.Heights[x + static_cast<size_t>(std::max(y - 1, 0)) * width];
                    const float slope = ((left - right) * -0.8f + (up - down) * -0.6f) / static_cast<float>(2.0 * metersPerPixel);
                    const float light = std::clamp(0.88f + slope * 0.9f, 0.55f, 1.25f);
                    const float part = std::clamp((h - bottom) / range, 0.0f, 1.0f);
                    color = (look == Look::Height ? glm::vec3(0.22f + 0.70f * part) : colors[out.Biomes[i]] * (0.86f + 0.2f * part)) * light;
                }
                for (int c = 0; c < 3; ++c)
                    out.Pixels[i * 4 + c] = static_cast<uint8_t>(std::lround(std::clamp(color[c], 0.0f, 1.0f) * 255.0f));
            }
        return true;
    }
}
