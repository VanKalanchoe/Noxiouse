#include "Assets2D.h"

#include <algorithm>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Renderer/Texture2D.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"
#include "NoxCore/Tilemap/TileSetAsset.h"
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UIIcons.h>

namespace Nox::Assets2D
{
    glm::ivec2 TextureSize(AssetHandle texture)
    {
        if (texture == 0)
            return { 0, 0 };
        const Ref<Texture2D> asset = AssetManager::GetAsset<Texture2D>(texture);
        return asset ? glm::ivec2(asset->GetFullWidth(), asset->GetFullHeight()) : glm::ivec2(0);
    }

    bool TextureFlipped(AssetHandle texture)
    {
        const AssetMetadata& metadata = AssetManager::GetMetadata(texture);
        std::string extension = (metadata.SourceFilePath.empty() ? metadata.FilePath : metadata.SourceFilePath).extension().string();
        std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return metadata.TextureSpec.flip && extension != ".dds"; // (TextureImporter::DecodeDDS keeps a DDS as it is)
    }

    glm::ivec2 GuessCell(glm::ivec2 size)
    {
        if (size.x <= 0 || size.y <= 0)
            return { 16, 16 };
        if (size.x >= size.y * 3 && size.x % size.y == 0)
            return { size.y, size.y }; // one row of square frames (a sheet twice as wide as high is more often a grid)
        return { std::min(size.x, 16), std::min(size.y, 16) };
    }

    bool CreateAssetFile(const std::filesystem::path& path, AssetType type, AssetHandle texture)
    {
        std::error_code error;
        if (std::filesystem::exists(path, error))
        {
            NOX_CORE_ERROR("{} exists already: not overwritten", path.generic_string());
            return false;
        }
        const glm::ivec2 size = TextureSize(texture), cell = GuessCell(size);
        if (type == AssetType::TileSet)
        {
            TileSetData data;
            if (texture != 0)
            {
                TileSource& source = data.AddSource(AssetManager::GetMetadata(texture).FilePath.stem().string());
                source.Texture = texture;
                source.Columns = TileSetData::GetColumns(source, size.x);
            }
            return TileSetAsset::Save(path, data);
        }
        SpriteFramesData data;
        data.Texture = texture;
        data.CellSize = cell;
        SpriteAnimation& animation = data.Animations.emplace_back();
        if (texture != 0 && size.x > 0)
            for (int32_t i = 0, count = (size.x / cell.x) * (size.y / cell.y); i < count && i < 1024; ++i)
                animation.Frames.emplace_back().Cell = i;
        return SpriteFramesAsset::Save(path, data);
    }

    void DrawIcon(NoxUI::UIDrawList& d, AssetType type, const glm::vec2& c, float s, float t, const glm::vec4& color)
    {
        auto line = [&](const glm::vec2& a, const glm::vec2& b) { NoxUI::Icons::DrawSegment(d, a, b, t, color); };
        const glm::vec2 half(s * 0.44f, type == AssetType::TileSet ? s * 0.44f : s * 0.36f);
        d.AddRoundedRect(c - half, c + half, { 0.0f, 0.0f, 0.0f, 0.0f }, glm::vec4(s * 0.08f), t, color);
        if (type == AssetType::TileSet)
        {
            const float third = s * 0.147f;
            for (const float at : { -third, third })
            {
                line({ c.x + at, c.y - half.y }, { c.x + at, c.y + half.y });
                line({ c.x - half.x, c.y + at }, { c.x + half.x, c.y + at });
            }
            d.AddRoundedRect(c - third * 0.75f, c + third * 0.75f, color, glm::vec4(s * 0.02f));
            return;
        }
        for (const float x : { -s * 0.26f, s * 0.26f })
            line({ c.x + x, c.y - half.y }, { c.x + x, c.y + half.y });
        for (const float y : { -s * 0.12f, s * 0.12f })
            for (const float side : { -1.0f, 1.0f })
                line({ c.x + side * s * 0.26f, c.y + y }, { c.x + side * half.x, c.y + y });
    }
}
