#pragma once
// A World Generator's land seen from above, as a picture: its biomes in their colours or its heights, with hills shaded and the water.
// What the generator's window shows. Made on worker threads; any thread may ask for one.

#include "VoxelBiomeTerrain.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace Nox::Voxel
{
    struct VoxelWorldGenMap
    {
        enum class Look : uint8_t { Biomes, Height };

        int32_t Width = 0, Height = 0;
        glm::dvec2 Corner{ 0.0 };        // metres: the world's x and z at the picture's top left
        double MetersPerPixel = 1.0;
        std::vector<uint8_t> Pixels;     // RGBA, sRGB, rows from the top (z grows downwards)
        std::vector<float> Heights;      // metres, per pixel
        std::vector<uint8_t> Biomes;     // per pixel: the strongest biome there, an index into the settings' biomes

        // `center`: metres. False when the terrain cannot be used or `cancel` became true (the map is then not complete).
        static bool Make(const VoxelBiomeTerrain& terrain, float voxelSize, glm::dvec2 center, double metersPerPixel, int32_t width, int32_t height,
                         Look look, VoxelWorldGenMap& out, const std::atomic<bool>* cancel = nullptr);
    };
}
