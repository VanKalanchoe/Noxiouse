// The 2D renderer's data (docs/2D_Systems_Plan_2026-12.md, R1-R5): pixel art cooking, the project's 2D filter, the sprite, text and
// circle fields in a scene file, and the structs the shaders share.
#include "NoxCore/Asset/TextureImporter.h"
#include "NoxCore/Project/ProjectSerializer.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Reflection/ReflectionYaml.h"
#include "NoxCore/Renderer/Renderer2D.h"

#include <yaml-cpp/yaml.h>

#include <cstring>
#include <fstream>

namespace
{
    // A 24-bit BMP (stb reads it) of width x height, its pixels from color(x, y) with y = 0 the top row.
    template <typename Function>
    void WriteTestPicture(const std::filesystem::path& path, uint32_t width, uint32_t height, Function&& color)
    {
        const uint32_t stride = (width * 3 + 3) & ~3u, size = 54 + stride * height;
        std::vector<uint8_t> file(size, 0);
        const auto put = [&](size_t at, uint32_t value) { memcpy(file.data() + at, &value, 4); };
        file[0] = 'B';
        file[1] = 'M';
        put(2, size);
        put(10, 54);
        put(14, 40);
        put(18, width);
        put(22, height);
        put(26, 1u | 24u << 16);
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                const glm::u8vec3 pixel = color(x, y);
                uint8_t* out = file.data() + 54 + size_t(height - 1 - y) * stride + x * 3;
                out[0] = pixel.b;
                out[1] = pixel.g;
                out[2] = pixel.r;
            }
        }
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
}

static void TestRendering2D()
{
    SECTION("2D rendering data");
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "NoxRendering2DTest";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root / "Assets", error);

    // Pixel art: every pixel as drawn, one level. The same picture as an ordinary texture: compressed, with mips.
    {
        const auto color = [](uint32_t x, uint32_t y) { return glm::u8vec3(x * 7 + y, 255 - x * 3, (x * y * 5) & 0xFF); };
        WriteTestPicture(root / "Assets/Art.bmp", 32, 16, color);
        Nox::AssetMetadata metadata;
        metadata.Type = Nox::AssetType::Texture2D;
        metadata.FilePath = metadata.SourceFilePath = "Art.bmp";
        metadata.TextureSpec.pixelArt = true;
        metadata.TextureSpec.generateMips = true; // pixel art has none whatever this says
        CHECK(Nox::TextureImporter::CookTexture(root / "Assets", metadata), "a pixel art picture cooks");
        const auto header = Nox::TextureImporter::ReadCookedTextureHeader(root / "Assets", metadata);
        CHECK(header && header->Texture.Width == 32 && header->Texture.Height == 16 && header->Texture.MipLevels == 1 && !header->Virtual &&
                  header->DataSize == 32 * 16 * 4,
              "pixel art: uncompressed, one level ({} bytes, {} levels)", header ? header->DataSize : 0, header ? header->Texture.MipLevels : 0);
        if (header && header->DataSize == 32 * 16 * 4)
        {
            std::vector<uint8_t> pixels(header->DataSize);
            CHECK(Nox::TextureImporter::ReadCookedTextureMips(*header, 0, 1, pixels.data()), "its pixels are read back");
            int wrong = 0;
            for (uint32_t y = 0; y < 16; ++y)
                for (uint32_t x = 0; x < 32; ++x)
                {
                    const uint8_t* pixel = pixels.data() + (y * 32 + x) * 4;
                    wrong += glm::u8vec3(pixel[0], pixel[1], pixel[2]) != color(x, y) || pixel[3] != 255;
                }
            CHECK(wrong == 0, "every pixel is the drawn one: {} of 512 differ", wrong);
        }

        metadata.TextureSpec.pixelArt = false;
        const auto stale = Nox::TextureImporter::ReadCookedTextureHeader(root / "Assets", metadata);
        CHECK(!stale, "turning Pixel Art off makes the cooked file out of date");
        CHECK(Nox::TextureImporter::CookTexture(root / "Assets", metadata), "cooks as an ordinary texture");
        const auto smooth = Nox::TextureImporter::ReadCookedTextureHeader(root / "Assets", metadata);
        CHECK(smooth && smooth->Texture.MipLevels > 1 && smooth->DataSize < 32 * 16 * 4, "an ordinary texture: compressed, with mips ({} levels)",
              smooth ? smooth->Texture.MipLevels : 0);

        Nox::TextureSpecification spec;
        CHECK(spec.DefaultFilter() == Nox::TextureFilter::Linear && !spec.pixelArt, "textures are smooth unless told otherwise");
        spec.pixelArt = true;
        CHECK(spec.DefaultFilter() == Nox::TextureFilter::Nearest && !spec.CooksMips(), "pixel art has hard pixels and no mips");
    }

    // The project's 2D filter; a project from before it.
    {
        Nox::Ref<Nox::Project> project = Nox::CreateRef<Nox::Project>();
        project->GetConfig().Name = "Pixels";
        project->GetConfig().AssetDirectory = "Assets";
        project->GetConfig().SpriteFilter = "Nearest";
        CHECK(Nox::ProjectSerializer(project).Serialize(root / "Pixels.nproj"), "a project is saved");
        Nox::Ref<Nox::Project> loaded = Nox::CreateRef<Nox::Project>();
        CHECK(Nox::ProjectSerializer(loaded).Deserialize(root / "Pixels.nproj") && loaded->GetConfig().SpriteFilter == "Nearest", "its 2D filter is kept");

        std::ifstream in(root / "Pixels.nproj");
        std::string text((std::istreambuf_iterator<char>(in)), {}), old;
        for (size_t at = 0; at < text.size();)
        {
            const size_t end = std::min(text.find('\n', at), text.size() - 1) + 1;
            const std::string line = text.substr(at, end - at);
            if (line.find("SpriteFilter") == std::string::npos)
                old += line;
            at = end;
        }
        std::ofstream(root / "Old.nproj") << old;
        Nox::Ref<Nox::Project> before = Nox::CreateRef<Nox::Project>();
        CHECK(Nox::ProjectSerializer(before).Deserialize(root / "Old.nproj") && before->GetConfig().SpriteFilter == "Linear",
              "a project without the setting reads as smooth");
    }
    fs::remove_all(root, error);

    // The components in a scene file.
    Nox::EnsureCoreComponentReflectionRegistered();
    const Nox::TypeRegistry& registry = Nox::TypeRegistry::Get();
    if (const Nox::TypeDesc* desc = registry.Find<Nox::SpriteRendererComponent>())
    {
        Nox::SpriteRendererComponent sprite;
        Nox::ReflectionYaml::DeserializeFields(YAML::Load("{Color: [1, 0, 0, 1], Texture: 42, TilingFactor: 2}"), *desc, &sprite);
        CHECK(static_cast<uint64_t>(sprite.Texture) == 42, "'Texture' in a file is the sprite's texture");
        CHECK(sprite.PixelsPerUnit == 0.0f && sprite.DrawMode == Nox::SpriteDrawMode::Simple && sprite.HFrames == 1 && sprite.SortingLayer == 0 && !sprite.YSort,
              "a scene from before the new fields draws as before");

        sprite.PixelsPerUnit = 16.0f;
        sprite.DrawMode = Nox::SpriteDrawMode::Sliced;
        sprite.DrawSize = { 3.0f, 2.0f };
        sprite.SliceBorder = { 1.0f, 2.0f, 3.0f, 4.0f };
        sprite.Filter = Nox::SpriteFilter::Nearest;
        sprite.Blend = Nox::SpriteBlend::Additive;
        sprite.SortingLayer = -3;
        sprite.OrderInLayer = 12;
        sprite.YSort = true;
        sprite.FlashColor = { 1.0f, 1.0f, 1.0f, 0.5f };
        YAML::Emitter out;
        out << YAML::BeginMap;
        Nox::ReflectionYaml::SerializeFields(out, *desc, &sprite);
        out << YAML::EndMap;
        Nox::SpriteRendererComponent copy;
        Nox::ReflectionYaml::DeserializeFields(YAML::Load(out.c_str()), *desc, &copy);
        CHECK(copy.PixelsPerUnit == 16.0f && copy.DrawMode == sprite.DrawMode && copy.DrawSize == sprite.DrawSize && copy.SliceBorder == sprite.SliceBorder &&
                  copy.Filter == sprite.Filter && copy.Blend == sprite.Blend && copy.SortingLayer == -3 && copy.OrderInLayer == 12 && copy.YSort &&
                  copy.FlashColor == sprite.FlashColor && copy.Texture == sprite.Texture,
              "a sprite's fields come back from the file");
    }
    if (const Nox::TypeDesc* desc = registry.Find<Nox::TextComponent>())
    {
        Nox::TextComponent text;
        Nox::ReflectionYaml::DeserializeFields(YAML::Load("{TextString: Hello, LineSpacing: 0}"), *desc, &text);
        CHECK(text.Size == 1.0f && text.HorizontalAlign == Nox::TextComponent::HAlign::Left && text.VerticalAlign == Nox::TextComponent::VAlign::Baseline &&
                  text.WrapWidth == 0.0f,
              "an old text: from its left end, on its baseline, one unit high");
        Nox::ReflectionYaml::DeserializeFields(YAML::Load("{HorizontalAlign: Center, VerticalAlign: Top, Size: 8, WrapWidth: 90, OrderInLayer: 5}"), *desc, &text);
        CHECK(text.Size == 8.0f && text.HorizontalAlign == Nox::TextComponent::HAlign::Center && text.VerticalAlign == Nox::TextComponent::VAlign::Top &&
                  text.WrapWidth == 90.0f && text.OrderInLayer == 5,
              "alignment, size, wrapping and order are read");
    }

    // The bytes the shaders read.
    CHECK(sizeof(shaderio::GpuSprite2D) == 96 && sizeof(shaderio::GpuTile2D) == sizeof(Nox::Tile2DInstance) && sizeof(shaderio::GpuTileDefinition2D) == 48 &&
              sizeof(shaderio::GpuTileDraw2D) == 64,
          "sprite {} B, tile {} / {} B, definition {} B, tile draw {} B", sizeof(shaderio::GpuSprite2D), sizeof(shaderio::GpuTile2D), sizeof(Nox::Tile2DInstance),
          sizeof(shaderio::GpuTileDefinition2D), sizeof(shaderio::GpuTileDraw2D));
}
