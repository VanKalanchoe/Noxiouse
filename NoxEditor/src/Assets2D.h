#pragma once
// New 2D assets from the Content Browser: Sprite Frames (.nspriteframes) and Tile Sets (.ntileset), empty or cut from a texture.

#include <filesystem>

#include <glm/glm.hpp>

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Asset/AssetMetadata.h"

namespace NoxUI
{
    class UIDrawList;
}

namespace Nox::Assets2D
{
    // A picture's size in pixels as it was imported (0, 0: not known).
    glm::ivec2 TextureSize(AssetHandle texture);

    // Whether its rows are stored bottom first (the texture's Flip setting): v runs up then.
    bool TextureFlipped(AssetHandle texture);

    // The cell size a sheet most likely has: 16, or for a strip of one row its height; the whole picture when it is smaller.
    glm::ivec2 GuessCell(glm::ivec2 textureSize);

    // Writes a new asset. With a texture: a Sprite Frames with every cell of the sheet in the animation "default", or a Tile Set with
    // the texture as its first source. Never overwrites a file. `type`: SpriteFrames or TileSet.
    bool CreateAssetFile(const std::filesystem::path& path, AssetType type, AssetHandle texture);

    // The Content Browser's line icon (a film strip, a grid of tiles).
    void DrawIcon(NoxUI::UIDrawList& drawList, AssetType type, const glm::vec2& centre, float size, float thickness, const glm::vec4& color);
}
