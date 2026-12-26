#pragma once

#include <cstdint>
#include <vector>

#include "NoxCore/Asset/TextureImporter.h"
#include "NoxCore/Renderer/DataTypes.h"

namespace Nox
{
    // The preview scene's floor (AssetPreviewRenderer), made to look like Unreal Engine's asset-editor floor as the user's screenshots of
    // UE 5 show it (Epic publishes no description of that floor or its asset): a thick slab, light blue-grey concrete, faint lines
    // every quarter tile, darker lines at the tile edges and a "+" at every tile corner -- one tile a power of ten of the asset's
    // size (1 m for a person). Nothing here is Epic's content: the slab and its texture are made in code.
    namespace PreviewFloor
    {
        // The name materials use for the floor's texture (Renderer RegisterEngineTexture).
        inline constexpr const char* TextureName = "Engine/PreviewFloor";
        // One tile of the texture, in texels (mips down to 1 x 1).
        inline constexpr uint32_t TextureSize = 1024;
        // The slab's thickness, in tiles (the screenshots' edge is about a third of a tile).
        inline constexpr float Thickness = 0.3f;

        // The texture: one tile, sRGB RGBA8 with its whole mip chain (averaged in linear light), the tile's corner at texel (0, 0).
        TextureData BuildTexture();
        // The slab: `sideTiles` x `sideTiles` tiles across, its top at y = 0 and centred on the origin, Thickness tiles thick, in tile
        // units (placed scaled by the tile's size). UVs are in tiles (a tile corner, with its "+", under the centre), on the sides too.
        // Front faces counter-clockwise seen from outside, normals and tangents per face.
        void BuildSlab(uint32_t sideTiles, std::vector<shaderio::Vertex>& vertices, std::vector<uint32_t>& indices);
        // The tile's size (world units) for an asset of `radius` (world units): the power of ten nearest its radius in metres, 1 cm
        // at least -- the editor grid's rule (a person: 1 m; a coin: 1 cm).
        float TileSize(float radius);
        // How many tiles across: ten times the radius, 8 tiles at least, an even number (a tile corner under the centre).
        uint32_t SideTiles(float radius, float tileSize);
    }
}
