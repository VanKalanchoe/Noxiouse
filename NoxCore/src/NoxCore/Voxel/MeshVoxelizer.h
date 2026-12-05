#pragma once
// Meshes to voxels (docs/Voxel_Plan_2026-11.md VX9): a triangle soup with its materials and textures turned into a voxel model -- the
// surface's voxels coloured from the textures, the inside filled solid (a statue dug into shows stone inside, not a hollow shell),
// the colours brought down to a palette of at most 255. No engine types and no file formats: Asset/GltfVoxelizer reads glTF into
// this, Voxel/VoxWriter writes the result as a MagicaVoxel .vox (which the .vox import and the Voxel World's stamp take as they are).
//
// Units are the mesh's own (glTF: metres); VoxelSize says how big one voxel is in them. Axes are the mesh's (Y up).

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Nox::Voxel
{
    // An RGBA8 image, rows top to bottom (as glTF's images and stb_image give them); sRGB colours.
    struct VoxelizerTexture
    {
        int32_t Width = 0, Height = 0;
        std::vector<uint8_t> Rgba;
    };

    struct VoxelizerMaterial
    {
        glm::vec4 BaseColor{ 1.0f };   // linear (glTF baseColorFactor)
        int32_t BaseColorTexture = -1; // into the textures (sRGB); -1: none
    };

    struct VoxelizerTriangle
    {
        std::array<glm::vec3, 3> Positions{};
        std::array<glm::vec2, 3> UVs{};
        std::array<glm::vec4, 3> Colors{ glm::vec4(1.0f), glm::vec4(1.0f), glm::vec4(1.0f) }; // linear vertex colours (COLOR_0)
        int32_t Material = -1;          // -1: white
    };

    struct VoxelizeSettings
    {
        float VoxelSize = 0.1f;   // the mesh's units per voxel
        bool SolidInside = true;  // fill what the surface encloses; off: only the surface's voxels (a shell)
        int32_t MaxSide = 1024;   // refuse grids larger than this along any axis
        float AlphaCutoff = 0.5f; // surface points whose colour is more transparent than this make no voxel
    };

    // A dense grid of voxels: x fastest, then y, then z; a colour 0xAABBGGRR (sRGB) per voxel, 0 = empty. Origin: the world position of
    // voxel (0, 0, 0)'s lowest corner, in the mesh's units.
    struct VoxelizedModel
    {
        glm::ivec3 Size{ 0 };
        glm::vec3 Origin{ 0.0f };
        std::vector<uint32_t> Colors;
        uint64_t SurfaceVoxels = 0, InsideVoxels = 0;

        uint32_t At(int32_t x, int32_t y, int32_t z) const
        {
            if (x < 0 || y < 0 || z < 0 || x >= Size.x || y >= Size.y || z >= Size.z)
                return 0;
            return Colors[static_cast<size_t>(x) + static_cast<size_t>(Size.x) * (static_cast<size_t>(y) + static_cast<size_t>(Size.y) * static_cast<size_t>(z))];
        }
    };

    // False with `error` set (no triangles, a grid too large).
    bool VoxelizeMesh(const std::vector<VoxelizerTriangle>& triangles, const std::vector<VoxelizerMaterial>& materials,
                      const std::vector<VoxelizerTexture>& textures, const VoxelizeSettings& settings, VoxelizedModel& out, std::string& error);

    // The model's colours brought down to at most `maxColors` (<= 255; median cut over the voxels' colours, weighted by how many use
    // each -- the same every time): the palette (0xAABBGGRR) and per voxel its palette index + 1 (0 = empty).
    void QuantizeColors(const VoxelizedModel& model, int32_t maxColors, std::vector<uint32_t>& palette, std::vector<uint8_t>& indices);
}
