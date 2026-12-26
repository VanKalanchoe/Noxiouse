#pragma once
// Meshes to voxels (docs/plans/Voxel_Plan_2026-11.md VX9): a triangle soup with its materials and textures turned into a voxel model -- the
// surface's voxels coloured from the textures, the inside filled solid (a statue dug into shows stone inside, not a hollow shell),
// the colours brought down to a palette of at most 255. No engine types and no file formats: Asset/GltfVoxelizer reads glTF into
// this, Voxel/VoxWriter writes the result as a MagicaVoxel .vox (which the .vox import and the Voxel World's stamp take as they are).
// VoxelizeScene takes whole scenes (a street, thousands of voxels a side): box by box, several at once, one palette for all of them.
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
        bool IgnoreAlpha = false;      // an opaque material: whatever its colour's alpha says, it is there
        float AlphaCutoff = -1.0f;     // below 0: the settings'
        float Transparency = 0.0f;     // above 0: glass (0 .. 1: how clear)
        glm::vec3 Emission{ 0.0f };    // linear, its own light (0: none)
        int32_t EmissionTexture = -1;  // sRGB, times Emission
        float Metallic = 0.0f, Roughness = 1.0f;
        int32_t MetallicTexture = -1;  // glTF's: green times Roughness, blue times Metallic
        // The older specular / glossiness materials: a metal is one whose reflection colour outshines its diffuse colour.
        glm::vec3 Specular{ 0.0f };
        int32_t SpecularTexture = -1;  // rgb (sRGB) times Specular; alpha: how glossy, times (1 - Roughness)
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
        // Fill what the surface encloses. Off: only the voxels the surface passes through -- for a whole scene, whose walls and ground are
        // open sheets that enclose nothing (what is "inside" them cannot be told, and their rooms must stay empty).
        bool SolidInside = true;
        int32_t MaxSide = 1024;   // refuse grids larger than this along any axis
        float AlphaCutoff = 0.5f; // surface points whose colour is more transparent than this make no voxel
    };

    // A voxel's colour is 0xAABBGGRR (sRGB), 0 = empty. AA says what it is: 0xFF a surface; 0x80 + k a light of strength 2^(k / 4 - 2);
    // 0x40 + k glass, k / 31 clear; 0x60 + k metal, k / 31 rough (k 0 .. 31).
    enum class VoxelKind : uint8_t
    {
        Surface,
        Light,
        Glass,
        Metal
    };
    VoxelKind KindOf(uint32_t color);
    float LightStrength(uint32_t color);
    float GlassTransparency(uint32_t color);
    float MetalRoughness(uint32_t color);

    // A dense grid of voxels: x fastest, then y, then z; a colour per voxel. Origin: the world position of voxel (0, 0, 0)'s lowest
    // corner, in the mesh's units.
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

    // A scene of any size: boxes of at most 256 voxels a side (a .vox model's limit), each cropped to its voxels, empty ones left out.
    struct VoxelizedPiece
    {
        glm::ivec3 Low{ 0 };          // of the whole scene's voxels
        glm::ivec3 Size{ 0 };
        std::vector<uint8_t> Indices; // x fastest, then y, then z: palette index (0 = empty)
        uint64_t Voxels = 0;
    };
    struct VoxelizedScene
    {
        static constexpr int32_t PieceSide = 256;
        static constexpr uint64_t MaxVoxels = 100'000'000; // (a .vox takes 4 bytes for each)

        glm::ivec3 Low{ 0 }, Size{ 0 }; // the bounds of its voxels
        std::vector<VoxelizedPiece> Pieces;
        std::array<uint32_t, 256> Palette{}; // colour index -> a colour with its kind (index 0 unused)
        uint32_t Colors = 0;                 // palette entries used: 1 .. Colors
        uint64_t Voxels = 0, SurfaceVoxels = 0, InsideVoxels = 0;
    };
    // The same voxels VoxelizeMesh makes, in pieces, with at most 255 colours for all of them (lights, glass and metal keep their own entries).
    // Runs on a few threads; the result is the same every time.
    bool VoxelizeScene(const std::vector<VoxelizerTriangle>& triangles, const std::vector<VoxelizerMaterial>& materials,
                       const std::vector<VoxelizerTexture>& textures, const VoxelizeSettings& settings, VoxelizedScene& out, std::string& error);
}
