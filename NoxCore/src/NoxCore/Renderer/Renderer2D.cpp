#include "Renderer2D.h"

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <numbers>

#include <glm/gtc/packing.hpp>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Project/Project.h"
#include "MSDFData.h"
#include "Renderer.h"

namespace Nox
{
    static bool m_reloadShader = false;

    namespace
    {
        constexpr uint32_t kTilesPerPage = 1u << 18;    // 4 MB
        constexpr uint32_t kTileGranularity = 64;       // batches start and end on multiples of it
        constexpr uint32_t kMaxGroupsPerDraw = 65535;   // D3D12's limit per dimension, Vulkan's guaranteed one

        // What the 2D pass blends with outside the sorted content (lines, the grid): straight alpha, the target's alpha kept.
        constexpr nri::ColorBlendEquation kStraightAlpha{ NRI_BLEND_FACTOR_SRC_ALPHA, NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, NRI_BLEND_OP_ADD,
                                                          NRI_BLEND_FACTOR_ZERO, NRI_BLEND_FACTOR_ONE, NRI_BLEND_OP_ADD };
        // Sprite2D.slang's colours are premultiplied: alpha blending, and additive with an alpha of 0.
        constexpr nri::ColorBlendEquation kPremultiplied{ NRI_BLEND_FACTOR_ONE, NRI_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, NRI_BLEND_OP_ADD,
                                                          NRI_BLEND_FACTOR_ZERO, NRI_BLEND_FACTOR_ONE, NRI_BLEND_OP_ADD };
        constexpr nri::ColorBlendEquation kMultiply{ NRI_BLEND_FACTOR_ZERO, NRI_BLEND_FACTOR_SRC_COLOR, NRI_BLEND_OP_ADD,
                                                     NRI_BLEND_FACTOR_ZERO, NRI_BLEND_FACTOR_ONE, NRI_BLEND_OP_ADD };

        // Output pixel (x right, y down, origin top left) -> clip space for the 2D pass's flipped viewport {0, h, w, -h}, where
        // NDC y = +1 is the top row. Depth is reverse-Z 1.0 (the near plane); the screen-space draws also turn depth testing off.
        glm::mat4 ScreenProjection(const glm::vec2& outputSize)
        {
            const glm::vec2 size = glm::max(outputSize, glm::vec2(1.0f));
            return glm::mat4(glm::vec4(2.0f / size.x, 0.0f, 0.0f, 0.0f),
                             glm::vec4(0.0f, -2.0f / size.y, 0.0f, 0.0f),
                             glm::vec4(0.0f, 0.0f, 0.0f, 0.0f),
                             glm::vec4(-1.0f, 1.0f, 1.0f, 1.0f));
        }

        // A float as a number that sorts the same way.
        uint32_t Sortable(float value)
        {
            const uint32_t bits = std::bit_cast<uint32_t>(value == 0.0f ? 0.0f : value); // -0 is 0
            return bits & 0x80000000u ? ~bits : bits | 0x80000000u;
        }

        void PackColor(const glm::vec4& color, uint32_t& rg, uint32_t& ba)
        {
            rg = glm::packHalf2x16(glm::vec2(color.r, color.g));
            ba = glm::packHalf2x16(glm::vec2(color.b, color.a));
        }

        // The next character of a UTF-8 text; a broken sequence is one '?'.
        uint32_t NextCharacter(const std::string& text, size_t& at)
        {
            const auto byte = [&](size_t index) { return index < text.size() ? static_cast<uint8_t>(text[index]) : uint8_t(0); };
            const uint8_t first = byte(at++);
            if (first < 0x80)
                return first;
            const uint32_t length = (first & 0xE0) == 0xC0 ? 1u : (first & 0xF0) == 0xE0 ? 2u : (first & 0xF8) == 0xF0 ? 3u : 0u;
            if (length == 0)
                return '?';
            uint32_t character = first & (0x3Fu >> length);
            for (uint32_t i = 0; i < length; ++i)
            {
                if ((byte(at) & 0xC0) != 0x80)
                    return '?';
                character = character << 6 | (byte(at++) & 0x3Fu);
            }
            return character;
        }

        float Cross(const glm::vec2& a, const glm::vec2& b)
        {
            return a.x * b.y - a.y * b.x;
        }
    }

    Renderer2D::Renderer2D(bool isEditor, RendererContext context) : m_isEditor(isEditor), m_context(context)
    {
        NOX_CORE_INFO("Renderer2D Start");

        createPipelines(false);
        createScreenUniformBuffers();

        for (const char* path : { "assets/shaders/Sprite2D.slang", "assets/shaders/Light2D.slang", "assets/shaders/Light2DShadows.slang",
                                  "assets/shaders/LineMesh.slang", "assets/shaders/GridMesh.slang" })
            m_context.fileWatcher.watch(std::filesystem::path(path), [](auto) { m_reloadShader = true; });
    }

    Renderer2D::~Renderer2D()
    {
        NOX_CORE_INFO("Renderer2D Shutdown");
    }

    void Renderer2D::createPipelines(bool forceCompile)
    {
        const auto graphics = [&](const char* path, const char* taskEntry, const char* meshEntry)
        {
            nri::PipelineDesc desc{};
            desc.forceCompile = forceCompile;
            desc.colorFormats = { NRI_FORMAT_SURFACE, NRI_FORMAT_R32_SINT };
            if (taskEntry)
                desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_TASK, .entryPoint = taskEntry, .sourcePath = path });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_MESH, .entryPoint = meshEntry, .sourcePath = path });
            desc.shaders.push_back({ .stage = NRI_SHADER_STAGE_FRAGMENT, .entryPoint = "fragMain", .sourcePath = path });
            return m_context.device.createPipeline(desc, m_context.shaderCompiler.handle());
        };
        m_SpritePipeline = graphics("assets/shaders/Sprite2D.slang", nullptr, "meshMain");
        m_TilePipeline = graphics("assets/shaders/Sprite2D.slang", nullptr, "tileMain");
        m_LineMeshPipeline = graphics("assets/shaders/LineMesh.slang", "taskMain", "meshMain");
        m_GridMeshPipeline = graphics("assets/shaders/GridMesh.slang", "taskMain", "meshMain");

        nri::PipelineDesc shadows{};
        shadows.type = NRI_PIPELINE_COMPUTE;
        shadows.forceCompile = forceCompile;
        shadows.shaders.push_back({ NRI_SHADER_STAGE_COMPUTE, "computeMain", "assets/shaders/Light2DShadows.slang" });
        m_ShadowPipeline = m_context.device.createPipeline(shadows, m_context.shaderCompiler.handle());
    }

    // needed for pipeline management you cant run this inside a commandbuffer that already started
    bool Renderer2D::BeginFrame()
    {
        if (m_reloadShader)
        {
            m_reloadShader = false;
            createPipelines(true);
        }
        return false;
    }

    // ---- Views ----

    Renderer2D::View Renderer2D::makeView(const glm::mat4& viewProjection, float wider)
    {
        const glm::mat4 rows = glm::transpose(viewProjection);
        View view;
        const glm::vec4 w = rows[3] * wider;
        view.Planes = { w + rows[0], w - rows[0], w + rows[1], w - rows[1] };

        // Where the corners of the picture meet z = 0.
        const glm::mat4 inverse = glm::inverse(viewProjection);
        view.Min = glm::vec2(FLT_MAX);
        view.Max = glm::vec2(-FLT_MAX);
        view.Bounded = true;
        for (int corner = 0; corner < 4; ++corner)
        {
            const glm::vec2 ndc((corner & 1 ? 1.0f : -1.0f) * wider, (corner & 2 ? 1.0f : -1.0f) * wider);
            glm::vec4 a = inverse * glm::vec4(ndc, 1.0f, 1.0f), b = inverse * glm::vec4(ndc, 0.5f, 1.0f); // reverse Z: near, further
            if (std::abs(a.w) < 1e-12f || std::abs(b.w) < 1e-12f)
            {
                view.Bounded = false;
                break;
            }
            a /= a.w;
            b /= b.w;
            const float along = b.z - a.z;
            const float t = std::abs(along) > 1e-12f ? -a.z / along : -1.0f;
            const bool perspective = std::abs(viewProjection[2][3]) + std::abs(viewProjection[0][3]) + std::abs(viewProjection[1][3]) > 1e-6f;
            if (std::abs(along) <= 1e-12f || (perspective && t < 0.0f))
            {
                view.Bounded = false;
                break;
            }
            const glm::vec2 point = glm::vec2(a) + (glm::vec2(b) - glm::vec2(a)) * t;
            view.Min = glm::min(view.Min, point);
            view.Max = glm::max(view.Max, point);
        }
        return view;
    }

    void Renderer2D::BeginScene(const glm::mat4& viewProjection, const glm::vec3& forward)
    {
        m_Views.clear();
        m_Views.push_back(makeView(viewProjection, 1.0f));
        m_Forward = forward;
    }

    void Renderer2D::EndScene()
    {
    }

    void Renderer2D::AddView(const glm::mat4& viewProjection)
    {
        m_NextExtraViews.push_back(makeView(viewProjection, 1.5f));
    }

    bool Renderer2D::isVisible(const glm::vec3& origin, const glm::vec3& axisX, const glm::vec3& axisY) const
    {
        if (m_Views.empty() || m_ScreenSpace)
            return true;
        const glm::vec3 center = origin + (axisX + axisY) * 0.5f;
        const auto inside = [&](const View& view)
        {
            for (const glm::vec4& plane : view.Planes)
            {
                const glm::vec3 normal(plane);
                const float reach = (std::abs(glm::dot(normal, axisX)) + std::abs(glm::dot(normal, axisY))) * 0.5f;
                if (glm::dot(normal, center) + plane.w < -reach)
                    return false;
            }
            return true;
        };
        return std::ranges::any_of(m_Views, inside) || std::ranges::any_of(m_ExtraViews, inside);
    }

    bool Renderer2D::IsVisible(const glm::mat4& transform, const glm::vec2& localMin, const glm::vec2& localMax) const
    {
        return isVisible(glm::vec3(transform * glm::vec4(localMin, 0.0f, 1.0f)), glm::vec3(transform[0]) * (localMax.x - localMin.x),
                         glm::vec3(transform[1]) * (localMax.y - localMin.y));
    }

    // ---- Pictures ----

    const Renderer2D::Picture& Renderer2D::pictureOf(const Texture2D* texture)
    {
        if (texture == m_LastTexture && m_LastPicture)
            return *m_LastPicture;
        auto [found, added] = m_Pictures.try_emplace(texture);
        if (added)
        {
            Picture& picture = found->second;
            picture.Index = Renderer::GetMaterialTextureIndex(*texture);
            picture.Size = glm::max(glm::vec2(texture->GetFullWidth(), texture->GetFullHeight()), glm::vec2(1.0f));
            if (texture->Handle != 0) // an asset (render targets and font atlases are not)
            {
                const AssetMetadata& metadata = AssetManager::GetMetadata(texture->Handle);
                const TextureSpecification& spec = metadata.TextureSpec;
                const Ref<Project> project = Project::GetActive();
                picture.Nearest = spec.filter == TextureFilter::Nearest || (project && project->GetConfig().SpriteFilter == "Nearest");
                // Stored bottom row first; a DDS is kept as it is whatever the setting says (TextureImporter::DecodeDDS).
                const std::filesystem::path& source = metadata.SourceFilePath.empty() ? metadata.FilePath : metadata.SourceFilePath;
                std::string extension = source.extension().string();
                std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                picture.Flipped = spec.flip && extension != ".dds";
            }
        }
        m_LastTexture = texture;
        m_LastPicture = &found->second; // (unordered_map: stays where it is)
        return found->second;
    }

    glm::vec4 Renderer2D::regionOf(const Picture& picture, const glm::vec4& pixels)
    {
        glm::vec4 region(0.0f, 0.0f, 1.0f, 1.0f);
        if (pixels.z > 0.0f && pixels.w > 0.0f)
            region = glm::vec4(glm::vec2(pixels) / picture.Size, (glm::vec2(pixels) + glm::vec2(pixels.z, pixels.w)) / picture.Size);
        if (picture.Flipped)
            region = glm::vec4(region.x, 1.0f - region.w, region.z, 1.0f - region.y);
        return region;
    }

    uint32_t Renderer2D::filterFlag(const Picture& picture, SpriteFilter filter)
    {
        const bool nearest = filter == SpriteFilter::ProjectDefault ? picture.Nearest : filter == SpriteFilter::Nearest;
        return nearest ? shaderio::SPRITE2D_NEAREST : 0u;
    }

    uint32_t Renderer2D::commonFlags(const Sort2D& sort, SpriteBlend blend, bool unlit)
    {
        return static_cast<uint32_t>(std::clamp(sort.Layer, -16, 15) + 16) << shaderio::SPRITE2D_LAYER_SHIFT |
               (blend == SpriteBlend::Additive ? shaderio::SPRITE2D_ADDITIVE : blend == SpriteBlend::Multiply ? shaderio::SPRITE2D_MULTIPLY : 0u) |
               (unlit ? shaderio::SPRITE2D_UNLIT : 0u);
    }

    // ---- What is drawn ----

    void Renderer2D::addItem(const Sort2D& sort, float z, uint32_t first, uint32_t count, bool tiles, bool multiply)
    {
        Item item;
        item.Major = static_cast<uint64_t>(static_cast<uint32_t>(std::clamp(sort.Layer, -16, 15) + 16)) << 32 | (static_cast<uint32_t>(sort.Order) ^ 0x80000000u);
        item.Y = sort.ByY ? std::max(~Sortable(sort.Y), 1u) : 0u; // the lower on the screen, the later
        item.Z = z;
        item.First = first;
        item.Count = count;
        item.Tiles = tiles;
        item.Multiply = multiply;
        m_Items.push_back(item);
    }

    void Renderer2D::addSprite(const shaderio::GpuSprite2D& sprite, const Sort2D& sort)
    {
        if (!m_GroupOpen)
            addItem(sort, sprite.origin.z + (sprite.axisX.z + sprite.axisY.z) * 0.5f, static_cast<uint32_t>(m_Sprites.size()), 1, false,
                    (sprite.flags & shaderio::SPRITE2D_MULTIPLY) != 0);
        m_Sprites.push_back(sprite);
    }

    void Renderer2D::BeginGroup(const Sort2D& sort, float z)
    {
        m_GroupOpen = true;
        m_GroupSort = sort;
        m_GroupZ = z;
        m_GroupFirst = static_cast<uint32_t>(m_Sprites.size());
    }

    void Renderer2D::EndGroup()
    {
        m_GroupOpen = false;
        const uint32_t end = static_cast<uint32_t>(m_Sprites.size());
        if (end > m_GroupFirst)
            addItem(m_GroupSort, m_GroupZ, m_GroupFirst, end - m_GroupFirst, false, (m_Sprites[m_GroupFirst].flags & shaderio::SPRITE2D_MULTIPLY) != 0);
    }

    void Renderer2D::DrawSprite(const SpriteDrawParams& params)
    {
        shaderio::GpuSprite2D sprite{};
        sprite.axisX = glm::vec3(params.Transform[0]) * params.Size.x;
        sprite.axisY = glm::vec3(params.Transform[1]) * params.Size.y;
        sprite.origin = glm::vec3(params.Transform[3]) - sprite.axisX * params.Pivot.x - sprite.axisY * params.Pivot.y;
        if (!isVisible(sprite.origin, sprite.axisX, sprite.axisY))
            return;
        sprite.flags = shaderio::SPRITE2D_PICTURE | commonFlags(params.Sort, params.Blend, params.Unlit);
        sprite.entityID = params.EntityID;
        sprite.repeats = glm::vec2(1.0f);
        if (params.Texture)
        {
            const Picture& picture = pictureOf(params.Texture);
            sprite.flags |= shaderio::SPRITE2D_TEXTURED | filterFlag(picture, params.Filter);
            sprite.texture = picture.Index;
            sprite.region = regionOf(picture, params.Region);
            if (params.FlipH)
                sprite.flags |= shaderio::SPRITE2D_FLIP_H;
            if (params.FlipV != picture.Flipped)
                sprite.flags |= shaderio::SPRITE2D_FLIP_V;
            if (params.Mode != SpriteDrawMode::Simple)
            {
                const glm::vec2 region = params.Region.z > 0.0f && params.Region.w > 0.0f ? glm::vec2(params.Region.z, params.Region.w) : picture.Size;
                const glm::vec2 drawn = params.DrawnPixels.x > 0.0f && params.DrawnPixels.y > 0.0f ? params.DrawnPixels : region;
                sprite.repeats = drawn / region;
                if (params.Mode == SpriteDrawMode::Tiled)
                    sprite.flags |= shaderio::SPRITE2D_REPEAT;
                else
                {
                    glm::vec4 border = glm::max(params.SliceBorder, glm::vec4(0.0f)) / glm::vec4(region, region);
                    if (picture.Flipped) // the shader's picture is upside down then
                        std::swap(border.y, border.w);
                    sprite.flags |= shaderio::SPRITE2D_SLICED;
                    PackColor(border, sprite.param0, sprite.param1);
                }
            }
        }
        PackColor(params.Color, sprite.colorRG, sprite.colorBA);
        PackColor(params.Flash, sprite.accentRG, sprite.accentBA);
        addSprite(sprite, params.Sort);
    }

    void Renderer2D::DrawQuad(const glm::mat4& transform, const glm::vec4& color, int entityID)
    {
        shaderio::GpuSprite2D sprite{};
        sprite.axisX = glm::vec3(transform[0]);
        sprite.axisY = glm::vec3(transform[1]);
        sprite.origin = glm::vec3(transform[3]) - (sprite.axisX + sprite.axisY) * 0.5f;
        sprite.flags = commonFlags({}, SpriteBlend::Alpha, true);
        sprite.entityID = entityID;
        PackColor(color, sprite.colorRG, sprite.colorBA);
        if (m_ScreenSpace)
            m_ScreenQuads.push_back(sprite);
        else if (isVisible(sprite.origin, sprite.axisX, sprite.axisY))
            addSprite(sprite, {});
    }

    void Renderer2D::DrawQuad(const glm::mat4& transform, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor, int entityID)
    {
        const Picture& picture = pictureOf(texture.get());
        shaderio::GpuSprite2D sprite{};
        sprite.axisX = glm::vec3(transform[0]);
        sprite.axisY = glm::vec3(transform[1]);
        sprite.origin = glm::vec3(transform[3]) - (sprite.axisX + sprite.axisY) * 0.5f;
        // World-space UI canvases: rendered with their first row at the top, where the pointer's rays look for it, too
        // (GameUIManager::RaycastWorldQuad). Smooth whatever the project's 2D filter is: their text needs it.
        sprite.flags = commonFlags({}, SpriteBlend::Alpha, true) | shaderio::SPRITE2D_TEXTURED | filterFlag(picture, SpriteFilter::Linear);
        sprite.texture = picture.Index;
        sprite.region = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        sprite.repeats = glm::vec2(1.0f);
        if (tilingFactor > 0.0f && tilingFactor != 1.0f)
        {
            sprite.repeats = glm::vec2(tilingFactor);
            sprite.flags |= shaderio::SPRITE2D_REPEAT;
        }
        sprite.entityID = entityID;
        PackColor(tintColor, sprite.colorRG, sprite.colorBA);
        if (m_ScreenSpace)
            m_ScreenQuads.push_back(sprite);
        else if (isVisible(sprite.origin, sprite.axisX, sprite.axisY))
            addSprite(sprite, {});
    }

    void Renderer2D::DrawCircle(const glm::mat4& transform, const glm::vec4& color, float thickness /*= 1.0f*/, float fade /*= 0.005f*/, int entityID /*= -1*/,
                                const Sort2D& sort, bool unlit)
    {
        shaderio::GpuSprite2D sprite{};
        sprite.axisX = glm::vec3(transform[0]);
        sprite.axisY = glm::vec3(transform[1]);
        sprite.origin = glm::vec3(transform[3]) - (sprite.axisX + sprite.axisY) * 0.5f;
        if (!isVisible(sprite.origin, sprite.axisX, sprite.axisY))
            return;
        sprite.flags = shaderio::SPRITE2D_CIRCLE | commonFlags(sort, SpriteBlend::Alpha, unlit);
        sprite.entityID = entityID;
        sprite.param0 = std::bit_cast<uint32_t>(thickness);
        sprite.param1 = std::bit_cast<uint32_t>(fade);
        PackColor(color, sprite.colorRG, sprite.colorBA);
        addSprite(sprite, sort);
    }

    void Renderer2D::DrawString(const std::string& string, Ref<Font> font, const glm::mat4& transform, const TextParams& textParams, int entityID)
    {
        if (!font || !font->IsValid() || string.empty())
            return;
        const auto& geometry = font->GetMSDFData()->FontGeometry;
        const auto& metrics = geometry.getMetrics();
        const Ref<Texture2D> atlas = font->GetAtlasTexture();
        const double scale = 1.0 / (metrics.ascenderY - metrics.descenderY); // em to line heights
        const double lineStep = scale * metrics.lineHeight * (textParams.LineSpacing != 0.0f ? textParams.LineSpacing : 1.0f);
        const auto glyphOf = [&](uint32_t character)
        {
            const auto* glyph = geometry.getGlyph(character);
            return glyph ? glyph : geometry.getGlyph('?');
        };
        const auto* space = geometry.getGlyph(' ');
        const double spaceAdvance = space ? space->getAdvance() : 0.25;

        // Placed characters, line by line; a line too wide breaks behind its last space, a single word that is too wide inside it.
        struct Placed
        {
            uint32_t Character;
            float X;
        };
        struct Line
        {
            uint32_t First, Count;
            float Width; // without the spaces at its end
        };
        static thread_local std::vector<uint32_t> characters;
        static thread_local std::vector<Placed> placed;
        static thread_local std::vector<Line> lines;
        characters.clear();
        placed.clear();
        lines.clear();
        for (size_t at = 0; at < string.size();)
            characters.push_back(NextCharacter(string, at));

        double x = 0.0;
        uint32_t lineFirst = 0;
        float width = 0.0f; // up to the last character that is no space
        size_t breakAt = SIZE_MAX; // the character behind the line's last space
        uint32_t breakPlaced = 0;
        float breakWidth = 0.0f;
        const auto endLine = [&](uint32_t end, float lineWidth)
        {
            lines.push_back({ lineFirst, end - lineFirst, lineWidth });
            lineFirst = end;
            x = 0.0;
            width = 0.0f;
            breakAt = SIZE_MAX;
        };
        for (size_t i = 0; i < characters.size(); ++i)
        {
            const uint32_t character = characters[i];
            if (character == '\r')
                continue;
            if (character == '\n')
            {
                endLine(static_cast<uint32_t>(placed.size()), width);
                continue;
            }
            if (character == '\t')
            {
                x += 4.0 * (scale * spaceAdvance + textParams.Kerning);
                breakAt = i + 1;
                breakPlaced = static_cast<uint32_t>(placed.size());
                breakWidth = width;
                continue;
            }

            const auto* glyph = character == ' ' ? space : glyphOf(character);
            double advance = glyph ? glyph->getAdvance() : spaceAdvance;
            if (i + 1 < characters.size() && characters[i + 1] != '\n' && characters[i + 1] != '\r')
                geometry.getAdvance(advance, character, characters[i + 1]);
            if (character == ' ')
            {
                x += scale * advance + textParams.Kerning;
                breakAt = i + 1;
                breakPlaced = static_cast<uint32_t>(placed.size());
                breakWidth = width;
                continue;
            }
            if (!glyph)
                continue;

            const float right = static_cast<float>(x + scale * glyph->getAdvance());
            if (textParams.WrapWidth > 0.0f && right > textParams.WrapWidth && placed.size() > lineFirst)
            {
                if (breakAt != SIZE_MAX && breakPlaced > lineFirst)
                {
                    i = breakAt - 1; // the word again, on the next line
                    placed.resize(breakPlaced);
                    endLine(breakPlaced, breakWidth);
                }
                else
                {
                    endLine(static_cast<uint32_t>(placed.size()), width);
                    --i;
                }
                continue;
            }
            placed.push_back({ character, static_cast<float>(x) });
            width = right;
            x += scale * advance + textParams.Kerning;
        }
        endLine(static_cast<uint32_t>(placed.size()), width);

        const float top = static_cast<float>(metrics.ascenderY * scale);
        const float bottom = static_cast<float>(metrics.descenderY * scale - lineStep * static_cast<double>(lines.size() - 1));
        float baseline = 0.0f;
        switch (textParams.VerticalAlign)
        {
        case TextComponent::VAlign::Baseline: break;
        case TextComponent::VAlign::Top: baseline = -top; break;
        case TextComponent::VAlign::Middle: baseline = -(top + bottom) * 0.5f; break;
        case TextComponent::VAlign::Bottom: baseline = -bottom; break;
        }

        shaderio::GpuSprite2D sprite{};
        sprite.flags = shaderio::SPRITE2D_GLYPH | commonFlags(textParams.Sort, SpriteBlend::Alpha, textParams.Unlit) |
                       (textParams.HardEdges ? shaderio::SPRITE2D_NEAREST : 0u);
        sprite.texture = atlas->GetDescriptorIndexSlot();
        sprite.entityID = entityID;
        sprite.param0 = std::bit_cast<uint32_t>(textParams.OutlineThickness);
        PackColor(textParams.Color, sprite.colorRG, sprite.colorBA);
        PackColor(textParams.OutlineColor, sprite.accentRG, sprite.accentBA);

        const bool background = textParams.BackgroundColor.a > 0.0f;
        std::vector<shaderio::GpuSprite2D>& glyphs = m_ScreenSpace ? m_ScreenGlyphs : m_Sprites;
        if (!m_ScreenSpace)
            BeginGroup(textParams.Sort, transform[3].z);
        const size_t backgroundAt = glyphs.size();
        if (background && !m_ScreenSpace)
            glyphs.emplace_back(); // behind the glyphs, once their bounds are known

        glm::vec2 boundsMin(FLT_MAX), boundsMax(-FLT_MAX);
        const glm::vec2 texel = 1.0f / glm::vec2(atlas->GetWidth(), atlas->GetHeight());
        const auto place = [&](shaderio::GpuSprite2D& target, const glm::vec2& low, const glm::vec2& high)
        {
            target.origin = glm::vec3(transform * glm::vec4(low, 0.0f, 1.0f));
            target.axisX = glm::vec3(transform[0]) * (high.x - low.x);
            target.axisY = glm::vec3(transform[1]) * (high.y - low.y);
        };
        for (size_t line = 0; line < lines.size(); ++line)
        {
            const float left = textParams.HorizontalAlign == TextComponent::HAlign::Left ? 0.0f
                             : textParams.HorizontalAlign == TextComponent::HAlign::Center ? -lines[line].Width * 0.5f : -lines[line].Width;
            const glm::vec2 start(left, baseline - static_cast<float>(lineStep * static_cast<double>(line)));
            for (uint32_t i = 0; i < lines[line].Count; ++i)
            {
                const Placed& character = placed[lines[line].First + i];
                const auto* glyph = glyphOf(character.Character);
                double pl, pb, pr, pt;
                glyph->getQuadPlaneBounds(pl, pb, pr, pt);
                const glm::vec2 low = glm::vec2(pl * scale, pb * scale) + start + glm::vec2(character.X, 0.0f);
                const glm::vec2 high = glm::vec2(pr * scale, pt * scale) + start + glm::vec2(character.X, 0.0f);
                if (high.x <= low.x || high.y <= low.y)
                    continue;
                boundsMin = glm::min(boundsMin, low);
                boundsMax = glm::max(boundsMax, high);
                place(sprite, low, high);
                if (!isVisible(sprite.origin, sprite.axisX, sprite.axisY))
                    continue;
                double al, ab, ar, at;
                glyph->getQuadAtlasBounds(al, ab, ar, at);
                sprite.region = glm::vec4(static_cast<float>(al) * texel.x, static_cast<float>(at) * texel.y, static_cast<float>(ar) * texel.x,
                                          static_cast<float>(ab) * texel.y); // the atlas' first row is its bottom
                glyphs.push_back(sprite);
            }
        }

        if (background)
        {
            shaderio::GpuSprite2D panel{};
            panel.flags = commonFlags(textParams.Sort, SpriteBlend::Alpha, textParams.Unlit);
            panel.entityID = entityID;
            PackColor(textParams.BackgroundColor, panel.colorRG, panel.colorBA);
            const glm::vec2 margin(std::max(textParams.BackgroundPadding, 0.0f));
            const bool any = boundsMax.x >= boundsMin.x;
            if (any)
                place(panel, boundsMin - margin, boundsMax + margin);
            if (m_ScreenSpace)
            {
                if (any)
                    m_ScreenQuads.push_back(panel);
            }
            else
                glyphs[backgroundAt] = panel; // (without glyphs: no area)
        }
        if (!m_ScreenSpace)
            EndGroup();
    }

    void Renderer2D::DrawLineStrip2D(std::span<const glm::vec2> source, const LineStripParams& params)
    {
        // Without points on top of each other: they have no direction.
        static thread_local std::vector<glm::vec2> points;
        points.clear();
        for (const glm::vec2& point : source)
        {
            if (points.empty() || glm::distance(points.back(), point) > 1e-5f)
                points.push_back(point);
        }
        bool closed = params.Closed;
        if (closed && points.size() > 1 && glm::distance(points.front(), points.back()) <= 1e-5f)
            points.pop_back();
        if (points.size() < 2)
            return;
        closed = closed && points.size() > 2;

        const size_t count = points.size();
        const size_t segments = closed ? count : count - 1;
        static thread_local std::vector<float> lengths; // of the line up to each segment's start
        lengths.assign(segments + 1, 0.0f);
        for (size_t i = 0; i < segments; ++i)
            lengths[i + 1] = lengths[i] + glm::distance(points[i], points[(i + 1) % count]);
        const float total = lengths[segments];

        shaderio::GpuSprite2D base{};
        base.flags = shaderio::SPRITE2D_LINE | commonFlags(params.Sort, params.Blend, params.Unlit);
        base.entityID = params.EntityID;
        float uPerLength = 0.0f;
        if (params.Texture)
        {
            const Picture& picture = pictureOf(params.Texture);
            base.flags |= shaderio::SPRITE2D_TEXTURED | filterFlag(picture, params.Filter) | (picture.Flipped ? shaderio::SPRITE2D_FLIP_V : 0u);
            base.texture = picture.Index;
            const float width = std::max((params.StartWidth + params.EndWidth) * 0.5f, 1e-6f);
            uPerLength = picture.Size.y / (picture.Size.x * width);
        }
        else if (params.Filter == SpriteFilter::Nearest)
            base.flags |= shaderio::SPRITE2D_NEAREST;

        const auto halfWidth = [&](float length) { return glm::mix(params.StartWidth, params.EndWidth, length / total) * 0.5f; };
        const auto color = [&](float length, uint32_t& rg, uint32_t& ba) { PackColor(glm::mix(params.StartColor, params.EndColor, length / total), rg, ba); };
        const glm::vec3 axisX(params.Transform[0]), axisY(params.Transform[1]);
        // A piece with corners a (the origin), b, c, d.
        const auto add = [&](shaderio::GpuSprite2D& piece, const glm::vec2& a, const glm::vec2& b, const glm::vec2& c, const glm::vec2& d)
        {
            const glm::vec2 x = b - a, y = d - a, z = c - a;
            const float area = Cross(x, y);
            if (std::abs(area) < 1e-12f)
                return;
            piece.repeats = glm::vec2(Cross(z, y), Cross(x, z)) / area;
            piece.origin = glm::vec3(params.Transform * glm::vec4(a, 0.0f, 1.0f));
            piece.axisX = axisX * x.x + axisY * x.y;
            piece.axisY = axisX * y.x + axisY * y.y;
            m_Sprites.push_back(piece);
        };

        BeginGroup(params.Sort, params.Transform[3].z);
        // The corners of the segment that comes next, from the joint before it.
        struct Corners
        {
            glm::vec2 Left, Right;
        };
        const auto direction = [&](size_t segment) { return glm::normalize(points[(segment + 1) % count] - points[segment % count]); };
        // The joint at the start of segment `next`: where the segment before ends and this one starts, and what fills the gap between.
        const auto joint = [&](size_t next, float length, Corners& ending, Corners& starting)
        {
            const size_t before = (next + segments - 1) % segments;
            const glm::vec2 at = points[next % count];
            const glm::vec2 d0 = direction(before), d1 = direction(next % segments);
            const glm::vec2 n0(-d0.y, d0.x), n1(-d1.y, d1.x);
            const float h = halfWidth(length);
            const float turn = Cross(d0, d1);
            const float along = glm::dot(d0, d1);
            if (along > 0.99995f)
            {
                ending = starting = { at + n1 * h, at - n1 * h };
                return;
            }
            const float outerSide = turn > 0.0f ? -1.0f : 1.0f; // in normals: a left turn's outside is on the right
            const glm::vec2 sum = n0 + n1;
            const float sumLength = glm::length(sum);
            const float miter = sumLength > 1e-3f ? 2.0f / sumLength : FLT_MAX; // the corner's distance in half widths
            const glm::vec2 miterDirection = sumLength > 1e-3f ? sum / sumLength : d0;
            const float shortest = std::min(glm::distance(at, points[before]), glm::distance(at, points[(next + 1) % count]));

            const glm::vec2 outer0 = at + n0 * (outerSide * h), outer1 = at + n1 * (outerSide * h);
            glm::vec2 inner0 = at - n0 * (outerSide * h), inner1 = at - n1 * (outerSide * h), pivot = at;
            float pivotAcross = 0.5f;
            // On the inside the two segments meet in one point, unless they are too short to reach it.
            if (miter < FLT_MAX && miter * h * miter * h <= shortest * shortest + h * h)
            {
                inner0 = inner1 = pivot = at - miterDirection * (outerSide * h * miter);
                pivotAcross = outerSide > 0.0f ? 1.0f : 0.0f;
            }
            glm::vec2 end = outer0, start = outer1;
            const bool sharp = !params.RoundJoints && miter <= 4.0f;
            if (sharp)
                end = start = at + miterDirection * (outerSide * h * miter);
            else
            {
                shaderio::GpuSprite2D piece = base;
                piece.flags |= shaderio::SPRITE2D_LINE_FAN;
                color(length, piece.colorRG, piece.colorBA);
                piece.accentRG = piece.colorRG;
                piece.accentBA = piece.colorBA;
                piece.region = glm::vec4(length * uPerLength, length * uPerLength, pivotAcross, outerSide > 0.0f ? 0.0f : 1.0f);
                if (params.RoundJoints)
                {
                    const float from = std::atan2(n0.y * outerSide, n0.x * outerSide);
                    const float angle = std::atan2(turn, along); // the way the outside turns
                    const int pieces = std::max(1, static_cast<int>(std::ceil(std::abs(angle) / 0.35f)));
                    const auto arc = [&](int step)
                    {
                        if (step == 0)
                            return outer0;
                        if (step == pieces * 2)
                            return outer1;
                        const float a = from + angle * static_cast<float>(step) / static_cast<float>(pieces * 2);
                        return at + glm::vec2(std::cos(a), std::sin(a)) * h;
                    };
                    for (int i = 0; i < pieces; ++i)
                        add(piece, pivot, arc(i * 2), arc(i * 2 + 1), arc(i * 2 + 2));
                }
                else
                    add(piece, pivot, outer0, (outer0 + outer1) * 0.5f, outer1);
            }
            ending = outerSide > 0.0f ? Corners{ end, inner0 } : Corners{ inner0, end };
            starting = outerSide > 0.0f ? Corners{ start, inner1 } : Corners{ inner1, start };
        };

        Corners start, closing;
        if (closed)
            joint(0, 0.0f, closing, start);
        else
        {
            const glm::vec2 d = direction(0), n(-d.y, d.x);
            start = { points[0] + n * halfWidth(0.0f), points[0] - n * halfWidth(0.0f) };
        }
        for (size_t i = 0; i < segments; ++i)
        {
            Corners end, next;
            if (i + 1 < segments)
                joint(i + 1, lengths[i + 1], end, next);
            else if (closed)
                end = closing;
            else
            {
                const glm::vec2 d = direction(i), n(-d.y, d.x);
                end = { points[count - 1] + n * halfWidth(total), points[count - 1] - n * halfWidth(total) };
            }
            shaderio::GpuSprite2D piece = base;
            color(lengths[i], piece.colorRG, piece.colorBA);
            color(lengths[i + 1], piece.accentRG, piece.accentBA);
            piece.region = glm::vec4(lengths[i] * uPerLength, lengths[i + 1] * uPerLength, 0.0f, 0.0f);
            add(piece, start.Right, end.Right, end.Left, start.Left);
            start = next;
        }
        EndGroup();
    }

    // ---- Tiles ----

    Tile2DBatch Renderer2D::CreateTileBatch(std::span<const Tile2DInstance> tiles)
    {
        Tile2DBatch batch = 0;
        UpdateTileBatch(batch, tiles);
        return batch;
    }

    void Renderer2D::UpdateTileBatch(Tile2DBatch& batch, std::span<const Tile2DInstance> tiles)
    {
        std::scoped_lock lock(m_TileMutex);
        if (batch == 0)
            batch = m_NextBatch++;
        TileBatchData& data = m_TileBatches[batch];
        data.Pending.assign(tiles.begin(), tiles.end());
        if (!data.Dirty)
        {
            data.Dirty = true;
            m_DirtyBatches.push_back(batch);
        }
    }

    void Renderer2D::DestroyTileBatch(Tile2DBatch batch)
    {
        std::scoped_lock lock(m_TileMutex);
        const auto found = m_TileBatches.find(batch);
        if (found == m_TileBatches.end())
            return;
        if (found->second.Place.Capacity > 0)
            m_ReleasedTiles.emplace_back(MAX_FRAMES_IN_FLIGHT + 1, found->second.Place);
        m_TileBatches.erase(found);
    }

    void Renderer2D::DrawTiles(const Tile2DDraw& draw)
    {
        if (draw.Ranges.empty() || draw.Definitions.empty())
            return;
        const auto [definitions, added] = m_DefinitionSets.try_emplace(DefinitionKey{ draw.Definitions.data(), draw.Definitions.size(), draw.Filter },
                                                                       static_cast<uint32_t>(m_TileDefinitions.size()));
        if (added)
        {
            for (const Tile2DDefinition& definition : draw.Definitions)
            {
                shaderio::GpuTileDefinition2D& gpu = m_TileDefinitions.emplace_back();
                gpu = {};
                if (!definition.Texture)
                    continue;
                const Picture& picture = pictureOf(definition.Texture);
                gpu.region = regionOf(picture, definition.Region);
                gpu.size = definition.Size;
                gpu.offset = definition.Offset;
                gpu.texture = picture.Index;
                gpu.flags = shaderio::SPRITE2D_TEXTURED | filterFlag(picture, draw.Filter) | (picture.Flipped ? shaderio::SPRITE2D_FLIP_V : 0u);
                PackColor(definition.Color, gpu.colorRG, gpu.colorBA);
            }
        }

        const Sort2D sort{ draw.SortingLayer, draw.OrderInLayer, draw.SortByY, draw.SortY };
        TileDrawData data{};
        data.Draw.origin = glm::vec3(draw.Transform[3]);
        data.Draw.axisX = glm::vec3(draw.Transform[0]);
        data.Draw.axisY = glm::vec3(draw.Transform[1]);
        data.Draw.flags = shaderio::SPRITE2D_PICTURE | commonFlags(sort, draw.Blend, draw.Unlit);
        data.Draw.entityID = draw.EntityID;
        data.Draw.firstDefinition = definitions->second;
        data.Draw.definitionCount = static_cast<uint32_t>(draw.Definitions.size());
        PackColor(draw.Color, data.Draw.colorRG, data.Draw.colorBA);
        data.FirstRange = static_cast<uint32_t>(m_TileRanges.size());
        data.RangeCount = static_cast<uint32_t>(draw.Ranges.size());
        m_TileRanges.insert(m_TileRanges.end(), draw.Ranges.begin(), draw.Ranges.end());
        addItem(sort, data.Draw.origin.z, static_cast<uint32_t>(m_TileDraws.size()), 1, true, draw.Blend == SpriteBlend::Multiply);
        m_TileDraws.push_back(data);
    }

    Renderer2D::TilePlace Renderer2D::placeTiles(uint32_t count)
    {
        const uint32_t capacity = (count + kTileGranularity - 1) / kTileGranularity * kTileGranularity;
        for (uint32_t page = 0; page < m_TilePages.size(); ++page)
        {
            for (auto range = m_TilePages[page].Free.begin(); range != m_TilePages[page].Free.end(); ++range)
            {
                if (range->second < capacity)
                    continue;
                const auto [first, size] = *range;
                m_TilePages[page].Free.erase(range);
                if (size > capacity)
                    m_TilePages[page].Free.emplace(first + capacity, size - capacity);
                return { page, first, capacity };
            }
        }

        const uint32_t tiles = std::max(capacity, kTilesPerPage);
        TilePage page;
        page.Buffer = m_context.device.createBuffer(nri::BufferDesc{ .size = tiles * sizeof(shaderio::GpuTile2D), .usage = NRI_BUFFER_USAGE_UNIFORM });
        page.Buffer.setDebugName("2D Tiles");
        page.Mapped = static_cast<shaderio::GpuTile2D*>(page.Buffer.map(0, tiles * sizeof(shaderio::GpuTile2D)));
        if (tiles > capacity)
            page.Free.emplace(capacity, tiles - capacity);
        m_TilePages.push_back(std::move(page));
        return { static_cast<uint32_t>(m_TilePages.size() - 1), 0, capacity };
    }

    void Renderer2D::freeTiles(const TilePlace& place)
    {
        std::map<uint32_t, uint32_t>& free = m_TilePages[place.Page].Free;
        auto range = free.emplace(place.First, place.Capacity).first;
        if (const auto next = std::next(range); next != free.end() && range->first + range->second == next->first)
        {
            range->second += next->second;
            free.erase(next);
        }
        if (range != free.begin())
        {
            const auto previous = std::prev(range);
            if (previous->first + previous->second == range->first)
            {
                previous->second += range->second;
                free.erase(range);
            }
        }
    }

    // New tiles always go to a new place: a frame still on the GPU may be reading the old one.
    void Renderer2D::uploadTileBatches()
    {
        std::erase_if(m_ReleasedTiles, [&](std::pair<uint32_t, TilePlace>& released)
        {
            if (--released.first > 0)
                return false;
            freeTiles(released.second);
            return true;
        });
        for (const Tile2DBatch batch : m_DirtyBatches)
        {
            const auto found = m_TileBatches.find(batch);
            if (found == m_TileBatches.end())
                continue;
            TileBatchData& data = found->second;
            if (data.Place.Capacity > 0)
                m_ReleasedTiles.emplace_back(MAX_FRAMES_IN_FLIGHT + 1, data.Place);
            data.Place = {};
            data.Count = static_cast<uint32_t>(data.Pending.size());
            if (data.Count > 0)
            {
                data.Place = placeTiles(data.Count);
                memcpy(m_TilePages[data.Place.Page].Mapped + data.Place.First, data.Pending.data(), data.Count * sizeof(Tile2DInstance));
            }
            data.Pending = {};
            data.Dirty = false;
        }
        m_DirtyBatches.clear();
    }

    // ---- 2D lights ----

    void Renderer2D::SetAmbientLight(const glm::vec3& ambient)
    {
        m_Lighting = true;
        m_Ambient = ambient;
    }

    void Renderer2D::AddLight(const Light2DParams& light)
    {
        if (light.Type != Light2DComponent::Kind::Directional)
        {
            const glm::mat4 place = glm::translate(glm::mat4(1.0f), glm::vec3(light.Position, 0.0f));
            if (light.Radius <= 0.0f || !IsVisible(place, glm::vec2(-light.Radius), glm::vec2(light.Radius)))
                return;
        }
        if (light.CastShadows && light.ShadowStrength > 0.0f)
            ++m_ShadowLights;
        m_Lights.push_back(light);
    }

    void Renderer2D::AddOccluder(const glm::mat4& transform, std::span<const glm::vec4> segments, uint32_t layerMask)
    {
        if (!NeedsOccluders())
            return;
        for (const glm::vec4& segment : segments)
        {
            const glm::vec2 a(transform * glm::vec4(segment.x, segment.y, 0.0f, 1.0f));
            const glm::vec2 b(transform * glm::vec4(segment.z, segment.w, 0.0f, 1.0f));
            m_Occluders.push_back({ glm::vec4(a, b), layerMask });
        }
    }

    void Renderer2D::buildLighting(uint32_t frame)
    {
        std::erase_if(m_ReleasedBuffers, [&](auto& released)
        {
            if (--released.first > 0)
                return false;
            m_context.releaseBufferRefs(released.second);
            return true;
        });
        m_ShadowRowCount = 0;
        m_LightingReady = m_Lighting;
        if (!m_Lighting)
            return;

        // What the cameras show of the 2D plane: the width of a directional light's shadow row.
        glm::vec2 visibleMin(FLT_MAX), visibleMax(-FLT_MAX);
        for (const std::vector<View>* views : { &m_Views, &m_ExtraViews })
        {
            for (const View& view : *views)
            {
                if (!view.Bounded)
                    continue;
                visibleMin = glm::min(visibleMin, view.Min);
                visibleMax = glm::max(visibleMax, view.Max);
            }
        }
        if (visibleMin.x > visibleMax.x)
        {
            for (const OccluderSegment& segment : m_Occluders)
            {
                visibleMin = glm::min(visibleMin, glm::min(glm::vec2(segment.Ends), glm::vec2(segment.Ends.z, segment.Ends.w)));
                visibleMax = glm::max(visibleMax, glm::max(glm::vec2(segment.Ends), glm::vec2(segment.Ends.z, segment.Ends.w)));
            }
        }

        // The lights that reach everything first.
        std::ranges::stable_partition(m_Lights, [](const Light2DParams& light) { return light.Type == Light2DComponent::Kind::Directional; });
        std::vector<shaderio::GpuLight2D> lights;
        std::vector<shaderio::GpuShadow2D> rows;
        std::vector<glm::vec4> segments;
        glm::vec2 gridMin(FLT_MAX), gridMax(-FLT_MAX);
        uint32_t globals = 0;
        for (const Light2DParams& light : m_Lights)
        {
            const bool directional = light.Type == Light2DComponent::Kind::Directional;
            shaderio::GpuLight2D gpu{};
            gpu.position = light.Position;
            gpu.radius = light.Radius;
            gpu.innerRadius = std::clamp(light.InnerRadius, 0.0f, light.Radius);
            gpu.color = light.Color;
            gpu.falloff = light.Falloff;
            const float length = glm::length(light.Direction);
            gpu.direction = length > 1e-6f ? light.Direction / length : glm::vec2(0.0f, -1.0f);
            const float outer = glm::radians(std::clamp(light.SpotAngleDegrees, 0.1f, 360.0f)) * 0.5f;
            gpu.cosOuter = std::cos(outer);
            gpu.cosInner = std::max(std::cos(outer * 0.75f), gpu.cosOuter + 1e-4f);
            gpu.kind = directional ? shaderio::LIGHT2D_DIRECTIONAL : light.Type == Light2DComponent::Kind::Spot ? shaderio::LIGHT2D_SPOT : shaderio::LIGHT2D_POINT;
            gpu.layerMask = light.LayerMask;
            gpu.shadowRow = shaderio::SHADOW2D_NONE;
            gpu.shadowStrength = std::clamp(light.ShadowStrength, 0.0f, 1.0f);
            gpu.shadowSoftness = std::clamp(light.ShadowSoftness, 0.0f, 1.0f);

            if (light.CastShadows && gpu.shadowStrength > 0.0f && !m_Occluders.empty() && (!directional || visibleMin.x < visibleMax.x))
            {
                shaderio::GpuShadow2D row{};
                row.firstSegment = static_cast<uint32_t>(segments.size());
                row.radius = light.Radius;
                if (directional)
                {
                    const glm::vec2 across(-gpu.direction.y, gpu.direction.x);
                    const glm::vec2 middle = (visibleMin + visibleMax) * 0.5f, half = (visibleMax - visibleMin) * 0.5f;
                    const float reach = std::abs(across.x) * half.x + std::abs(across.y) * half.y;
                    const float first = glm::dot(middle, across) - reach, width = std::max(reach * 2.0f, 1e-3f);
                    const float end = glm::dot(middle, gpu.direction) + std::abs(gpu.direction.x) * half.x + std::abs(gpu.direction.y) * half.y;
                    row.directional = 1;
                    row.position = glm::vec2(first, width);
                    row.direction = gpu.direction;
                    gpu.position = glm::vec2(first, 1.0f / width);
                    gpu.radius = width; // (how far behind a blocker a soft shadow reaches its full softness)
                    gpu.shadowBias = width * 0.0005f;
                    for (const OccluderSegment& segment : m_Occluders)
                    {
                        const glm::vec2 from(segment.Ends), to(segment.Ends.z, segment.Ends.w);
                        const float a = glm::dot(from, across), b = glm::dot(to, across);
                        if ((segment.LayerMask & light.LayerMask) != 0 && std::max(a, b) >= first && std::min(a, b) <= first + width &&
                            std::min(glm::dot(from, gpu.direction), glm::dot(to, gpu.direction)) <= end)
                            segments.push_back(segment.Ends);
                    }
                }
                else
                {
                    row.position = light.Position;
                    row.direction = gpu.direction;
                    gpu.shadowBias = light.Radius * 0.001f;
                    for (const OccluderSegment& segment : m_Occluders)
                    {
                        if ((segment.LayerMask & light.LayerMask) == 0)
                            continue;
                        const glm::vec2 from(segment.Ends), edge = glm::vec2(segment.Ends.z, segment.Ends.w) - from;
                        const float t = std::clamp(glm::dot(light.Position - from, edge) / std::max(glm::dot(edge, edge), 1e-12f), 0.0f, 1.0f);
                        const glm::vec2 offset = from + edge * t - light.Position;
                        if (glm::dot(offset, offset) < light.Radius * light.Radius)
                            segments.push_back(segment.Ends);
                    }
                }
                row.segmentCount = static_cast<uint32_t>(segments.size()) - row.firstSegment;
                if (row.segmentCount > 0)
                {
                    gpu.shadowRow = static_cast<uint32_t>(rows.size());
                    rows.push_back(row);
                }
            }

            if (directional)
                ++globals;
            else
            {
                gridMin = glm::min(gridMin, light.Position - light.Radius);
                gridMax = glm::max(gridMax, light.Position + light.Radius);
            }
            lights.push_back(gpu);
        }

        // Which lights reach each cell of a grid over all of them.
        shaderio::GpuLighting2D lighting{};
        lighting.ambient = m_Ambient;
        lighting.globalCount = globals;
        std::vector<uint32_t> cells, indices;
        if (lights.size() > globals)
        {
            constexpr uint32_t kMaxCells = 64;
            float smallest = FLT_MAX;
            for (size_t i = globals; i < lights.size(); ++i)
                smallest = std::min(smallest, lights[i].radius);
            const glm::vec2 extent = glm::max(gridMax - gridMin, glm::vec2(1e-3f));
            lighting.gridWidth = std::clamp(static_cast<uint32_t>(std::min(std::ceil(extent.x / (smallest * 0.5f)), 1e6f)), 1u, kMaxCells);
            lighting.gridHeight = std::clamp(static_cast<uint32_t>(std::min(std::ceil(extent.y / (smallest * 0.5f)), 1e6f)), 1u, kMaxCells);
            lighting.gridOrigin = gridMin;
            lighting.gridScale = glm::vec2(lighting.gridWidth, lighting.gridHeight) / extent;
            const glm::vec2 cellSize = extent / glm::vec2(lighting.gridWidth, lighting.gridHeight);
            const auto eachCell = [&](const shaderio::GpuLight2D& light, auto&& visit)
            {
                const glm::ivec2 limit(lighting.gridWidth - 1, lighting.gridHeight - 1);
                const glm::ivec2 low = glm::clamp(glm::ivec2((light.position - light.radius - gridMin) * lighting.gridScale), glm::ivec2(0), limit);
                const glm::ivec2 high = glm::clamp(glm::ivec2((light.position + light.radius - gridMin) * lighting.gridScale), glm::ivec2(0), limit);
                for (int y = low.y; y <= high.y; ++y)
                {
                    for (int x = low.x; x <= high.x; ++x)
                    {
                        const glm::vec2 cell = gridMin + glm::vec2(x, y) * cellSize;
                        const glm::vec2 offset = glm::clamp(light.position, cell, cell + cellSize) - light.position;
                        if (glm::dot(offset, offset) < light.radius * light.radius)
                            visit(static_cast<uint32_t>(y) * lighting.gridWidth + static_cast<uint32_t>(x));
                    }
                }
            };
            cells.assign(size_t(lighting.gridWidth) * lighting.gridHeight * 2, 0);
            for (size_t i = globals; i < lights.size(); ++i)
                eachCell(lights[i], [&](uint32_t cell) { ++cells[cell * 2 + 1]; });
            uint32_t total = 0;
            for (size_t cell = 0; cell < cells.size(); cell += 2)
            {
                cells[cell] = total;
                total += std::exchange(cells[cell + 1], 0u);
            }
            indices.resize(total);
            for (size_t i = globals; i < lights.size(); ++i)
                eachCell(lights[i], [&](uint32_t cell) { indices[cells[cell * 2] + cells[cell * 2 + 1]++] = static_cast<uint32_t>(i); });
        }

        m_ShadowRowCount = static_cast<uint32_t>(rows.size());
        if (m_ShadowRowCount > m_ShadowBufferRows)
        {
            if (m_ShadowBuffer)
                m_ReleasedBuffers.emplace_back(MAX_FRAMES_IN_FLIGHT + 1, std::move(m_ShadowBuffer));
            m_ShadowBufferRows = std::max(std::bit_ceil(m_ShadowRowCount), 16u);
            m_ShadowBuffer = m_context.device.createBuffer(nri::BufferDesc{
                .size = uint64_t(m_ShadowBufferRows) * shaderio::SHADOW2D_TEXELS * sizeof(float), .usage = NRI_BUFFER_USAGE_STORAGE });
            m_ShadowBuffer.setDebugName("2D Light Shadows");
        }
        upload(m_ShadowRowBuffer, frame, rows.data(), rows.size() * sizeof(rows[0]), "2D Shadow Rows");
        upload(m_ShadowSegmentBuffer, frame, segments.data(), segments.size() * sizeof(segments[0]), "2D Shadow Segments");
        upload(m_LightBuffer, frame, lights.data(), lights.size() * sizeof(lights[0]), "2D Lights");
        upload(m_LightCellBuffer, frame, cells.data(), cells.size() * sizeof(cells[0]), "2D Light Cells");
        upload(m_LightIndexBuffer, frame, indices.data(), indices.size() * sizeof(indices[0]), "2D Light Lists");
        lighting.lightsReference = reference(m_LightBuffer, frame);
        lighting.cellsReference = reference(m_LightCellBuffer, frame);
        lighting.indicesReference = reference(m_LightIndexBuffer, frame);
        lighting.shadowsReference = m_ShadowBuffer ? m_context.bufferReadRef(m_ShadowBuffer) : 0;
        upload(m_LightingBuffer, frame, &lighting, sizeof(lighting), "2D Lighting");
    }

    void Renderer2D::DispatchShadows(nri::CommandBuffer& commandBuffer, uint32_t frameIndex)
    {
        if (m_ShadowRowCount == 0)
            return;
        commandBuffer.bindPipeline(NRI_PIPELINE_BIND_POINT_COMPUTE, m_ShadowPipeline);
        shaderio::PushConstantShadow2D references{};
        references.rowsReference = reference(m_ShadowRowBuffer, frameIndex);
        references.segmentsReference = reference(m_ShadowSegmentBuffer, frameIndex);
        references.shadowsReference = m_context.bufferWriteRef(m_ShadowBuffer);
        commandBuffer.pushData(&references, sizeof(references));
        commandBuffer.dispatch(shaderio::SHADOW2D_TEXELS / 64, m_ShadowRowCount, 1);
    }

    // ---- The frame ----

    void* Renderer2D::reserve(FrameBuffer& buffer, uint32_t frame, uint64_t bytes, const char* name)
    {
        if (buffer.Sizes[frame] < std::max<uint64_t>(bytes, 1))
        {
            // Nothing on the GPU reads this slot's buffer any more (drawFrame waited for its last frame).
            const uint64_t size = std::max<uint64_t>(std::bit_ceil(bytes), 4096);
            if (buffer.Buffers[frame])
                m_context.releaseBufferRefs(buffer.Buffers[frame]);
            buffer.Buffers[frame] = m_context.device.createBuffer(nri::BufferDesc{ .size = size, .usage = NRI_BUFFER_USAGE_UNIFORM });
            buffer.Buffers[frame].setDebugName(name);
            buffer.Mapped[frame] = buffer.Buffers[frame].map(0, size);
            buffer.Sizes[frame] = size;
        }
        return buffer.Mapped[frame];
    }

    void Renderer2D::upload(FrameBuffer& buffer, uint32_t frame, const void* data, uint64_t bytes, const char* name)
    {
        void* mapped = reserve(buffer, frame, bytes, name);
        if (bytes > 0)
            memcpy(mapped, data, bytes);
    }

    void Renderer2D::sortItems()
    {
        // The larger z is in front for a camera that looks down -Z, as 2D cameras do; behind for one on the other side.
        const float towards = m_Forward.z <= 0.0f ? 1.0f : -1.0f;
        m_Order.resize(m_Items.size());
        uint64_t majorOr = 0, majorAnd = ~0ull, minorOr = 0, minorAnd = ~0ull;
        bool sorted = true;
        for (size_t i = 0; i < m_Items.size(); ++i)
        {
            const Item& item = m_Items[i];
            SortEntry& entry = m_Order[i];
            entry = { item.Major, static_cast<uint64_t>(item.Y) << 32 | Sortable(item.Z * towards), i };
            majorOr |= entry.Major;
            majorAnd &= entry.Major;
            minorOr |= entry.Minor;
            minorAnd &= entry.Minor;
            if (i > 0 && sorted)
                sorted = m_Order[i - 1].Major < entry.Major || (m_Order[i - 1].Major == entry.Major && m_Order[i - 1].Minor <= entry.Minor);
        }
        if (sorted)
            return;
        if (m_Order.size() < 1024)
        {
            std::ranges::stable_sort(m_Order, [](const SortEntry& a, const SortEntry& b)
            {
                return a.Major != b.Major ? a.Major < b.Major : a.Minor < b.Minor;
            });
            return;
        }

        // Radix sort over the bytes in which the keys differ (a tile world of 100,000 sprites: a few passes, not a comparison sort).
        m_OrderScratch.resize(m_Order.size());
        const auto pass = [&](uint64_t SortEntry::* key, int shift)
        {
            std::array<uint32_t, 256> starts{};
            for (const SortEntry& entry : m_Order)
                ++starts[entry.*key >> shift & 0xFF];
            uint32_t at = 0;
            for (uint32_t& start : starts)
                at += std::exchange(start, at);
            for (const SortEntry& entry : m_Order)
                m_OrderScratch[starts[entry.*key >> shift & 0xFF]++] = entry;
            m_Order.swap(m_OrderScratch);
        };
        for (int shift = 0; shift < 64; shift += 8)
        {
            if (((minorOr ^ minorAnd) >> shift & 0xFF) != 0)
                pass(&SortEntry::Minor, shift);
        }
        for (int shift = 0; shift < 64; shift += 8)
        {
            if (((majorOr ^ majorAnd) >> shift & 0xFF) != 0)
                pass(&SortEntry::Major, shift);
        }
    }

    // The sprites and tile groups in drawing order, and the draws that cover them: a new one only where sprites and tiles alternate or
    // the blending changes.
    void Renderer2D::buildRuns(uint32_t frame)
    {
        m_Runs.clear();
        m_TileGroups.clear();
        m_GpuTileDraws.clear();
        const size_t spriteCount = m_Sprites.size() + m_ScreenQuads.size() + m_ScreenGlyphs.size();
        auto* sprites = static_cast<shaderio::GpuSprite2D*>(reserve(m_SpriteBuffer, frame, spriteCount * sizeof(shaderio::GpuSprite2D), "2D Sprites"));
        uint32_t written = 0;
        std::vector<uint64_t> pages(m_TilePages.size());
        for (size_t page = 0; page < pages.size(); ++page)
            pages[page] = m_context.bufferReadRef(m_TilePages[page].Buffer);

        const auto extend = [&](bool tiles, bool multiply, uint32_t first, uint32_t count)
        {
            if (count == 0)
                return;
            if (!m_Runs.empty() && m_Runs.back().Tiles == tiles && m_Runs.back().Multiply == multiply)
                m_Runs.back().Count += count;
            else
                m_Runs.push_back({ first, count, tiles, multiply });
        };
        for (const SortEntry& entry : m_Order)
        {
            const Item& item = m_Items[entry.Item];
            if (!item.Tiles)
            {
                memcpy(sprites + written, m_Sprites.data() + item.First, item.Count * sizeof(shaderio::GpuSprite2D));
                extend(false, item.Multiply, written, item.Count);
                written += item.Count;
                continue;
            }

            const TileDrawData& draw = m_TileDraws[item.First];
            const uint32_t drawIndex = static_cast<uint32_t>(m_GpuTileDraws.size());
            const uint32_t firstGroup = static_cast<uint32_t>(m_TileGroups.size());
            for (uint32_t i = 0; i < draw.RangeCount; ++i)
            {
                const Tile2DRange& range = m_TileRanges[draw.FirstRange + i];
                const auto found = m_TileBatches.find(range.Batch);
                if (found == m_TileBatches.end() || range.First >= found->second.Count)
                    continue;
                const TileBatchData& batch = found->second;
                const uint32_t count = std::min(range.Count, batch.Count - range.First);
                for (uint32_t at = 0; at < count; at += shaderio::SPRITE2D_GROUP)
                    m_TileGroups.push_back({ pages[batch.Place.Page], batch.Place.First + range.First + at,
                                             std::min(count - at, shaderio::SPRITE2D_GROUP) | drawIndex << 8 });
            }
            m_GpuTileDraws.push_back(draw.Draw);
            extend(true, item.Multiply, firstGroup, static_cast<uint32_t>(m_TileGroups.size()) - firstGroup);
        }

        m_ScreenRun = { written, static_cast<uint32_t>(m_ScreenQuads.size() + m_ScreenGlyphs.size()), false, false };
        for (const std::vector<shaderio::GpuSprite2D>* screen : { &m_ScreenQuads, &m_ScreenGlyphs })
        {
            if (!screen->empty())
                memcpy(sprites + written, screen->data(), screen->size() * sizeof(shaderio::GpuSprite2D));
            written += static_cast<uint32_t>(screen->size());
        }
        upload(m_TileGroupBuffer, frame, m_TileGroups.data(), m_TileGroups.size() * sizeof(m_TileGroups[0]), "2D Tile Groups");
        upload(m_TileDrawBuffer, frame, m_GpuTileDraws.data(), m_GpuTileDraws.size() * sizeof(m_GpuTileDraws[0]), "2D Tile Draws");
        upload(m_TileDefinitionBuffer, frame, m_TileDefinitions.data(), m_TileDefinitions.size() * sizeof(m_TileDefinitions[0]), "2D Tile Definitions");
    }

    void Renderer2D::Update(uint32_t currentImage, const shaderio::UniformBufferObject& frameUniforms)
    {
        {
            NOX_PROFILE_SCOPE("2D Sort + Upload");
            std::scoped_lock lock(m_TileMutex);
            uploadTileBatches();
            sortItems();
            buildRuns(currentImage);
        }
        buildLighting(currentImage);

        if (m_ScreenRun.Count > 0)
        {
            // Everything else the 2D shaders read (the bindless heap offset) stays the frame's own.
            shaderio::UniformBufferObject screenUniforms = frameUniforms;
            screenUniforms.view = glm::mat4(1.0f);
            screenUniforms.proj = ScreenProjection(m_ScreenSize);
            screenUniforms.nonJitteredProj = screenUniforms.proj;
            memcpy(m_ScreenUniformBuffersMapped[currentImage], &screenUniforms, sizeof(shaderio::UniformBufferObject));
        }

        const uint64_t lineBytes = (m_Lines.size() + m_ThinLines.size() + m_XRayLines.size()) * sizeof(shaderio::LineData);
        auto* lines = static_cast<shaderio::LineData*>(reserve(m_LineBuffer, currentImage, lineBytes, "2D Lines"));
        for (const std::vector<shaderio::LineData>* data : { &m_Lines, &m_ThinLines, &m_XRayLines })
        {
            if (!data->empty())
                memcpy(lines, data->data(), data->size() * sizeof(shaderio::LineData));
            lines += data->size();
        }
        NOX_PROFILE_COUNTER("2D Sprites", m_Sprites.size());
        NOX_PROFILE_COUNTER("2D Tile Groups", m_TileGroups.size());
        NOX_PROFILE_COUNTER("2D Draws", m_Runs.size());
        NOX_PROFILE_COUNTER("2D Lights", m_Lights.size());
    }

    void Renderer2D::drawRuns(nri::CommandBuffer& commandBuffer, const shaderio::PushConstantSprite2D& references, std::span<const Run> runs)
    {
        const Run* bound = nullptr;
        for (const Run& run : runs)
        {
            if (!bound || bound->Tiles != run.Tiles)
                commandBuffer.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, run.Tiles ? m_TilePipeline : m_SpritePipeline);
            if (!bound || bound->Multiply != run.Multiply)
                commandBuffer.setColorBlendEquation(0, run.Multiply ? kMultiply : kPremultiplied);
            bound = &run;

            shaderio::PushConstantSprite2D constants = references;
            const uint32_t perGroup = run.Tiles ? 1u : shaderio::SPRITE2D_GROUP;
            for (uint32_t at = 0; at < run.Count; at += kMaxGroupsPerDraw * perGroup)
            {
                constants.first = run.First + at;
                constants.count = std::min(run.Count - at, kMaxGroupsPerDraw * perGroup);
                commandBuffer.pushData(&constants, sizeof(constants));
                nri::drawMeshTasks(commandBuffer, (constants.count + perGroup - 1) / perGroup, 1, 1);
            }
        }
        if (bound)
            commandBuffer.setColorBlendEquation(0, kStraightAlpha);
    }

    void Renderer2D::FlushWorld(nri::CommandBuffer& commandBuffer, const nri::Buffer& currentUniformBuffer, uint32_t frameIndex, const shaderio::PushConstantGrid* grid)
    {
        const uint64_t uniforms = m_context.bufferReadRef(currentUniformBuffer);
        shaderio::PushConstantSprite2D references{};
        references.matrixReference = uniforms;
        references.lightingReference = m_LightingReady ? reference(m_LightingBuffer, frameIndex) : 0;
        references.spritesReference = reference(m_SpriteBuffer, frameIndex);
        references.tileGroupsReference = reference(m_TileGroupBuffer, frameIndex);
        references.tileDrawsReference = reference(m_TileDrawBuffer, frameIndex);
        references.tileDefinitionsReference = reference(m_TileDefinitionBuffer, frameIndex);
        drawRuns(commandBuffer, references, m_Runs);
        
        // Grid (Godot's editor grid, see GridMesh.slang): real one pixel lines, one mesh shader group each
        if (grid)
        {
            commandBuffer.setLineWidth(1.0f);
            commandBuffer.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_GridMeshPipeline);

            shaderio::PushConstantGrid gridReferences = *grid;
            gridReferences.matrixReference = uniforms;
            commandBuffer.pushData(&gridReferences, sizeof(shaderio::PushConstantGrid));

            nri::drawMeshTasks(commandBuffer, 1, 1, 1);
        }

        const auto drawLines = [&](uint32_t first, size_t count, float width)
        {
            if (count == 0)
                return;
            commandBuffer.setLineWidth(width);
            commandBuffer.bindPipeline(NRI_PIPELINE_BIND_POINT_GRAPHICS, m_LineMeshPipeline);
            shaderio::PushConstantLine lineReferences{};
            lineReferences.matrixReference = uniforms;
            lineReferences.lineDataReference = reference(m_LineBuffer, frameIndex);
            // The task shader launches one mesh group per line, so many lines are several draws.
            constexpr uint32_t kLinesPerDraw = 16384;
            for (uint32_t at = 0; at < count; at += kLinesPerDraw)
            {
                lineReferences.firstElement = first + at;
                lineReferences.numOfElements = std::min(static_cast<uint32_t>(count) - at, kLinesPerDraw);
                commandBuffer.pushData(&lineReferences, sizeof(shaderio::PushConstantLine));
                nri::drawMeshTasks(commandBuffer, 1, 1, 1);
            }
        };
        const uint32_t thin = static_cast<uint32_t>(m_Lines.size()), xray = thin + static_cast<uint32_t>(m_ThinLines.size());
        drawLines(0, m_Lines.size(), 5.0f);
        drawLines(thin, m_ThinLines.size(), 1.0f);
        // X-ray lines: depth testing off for this batch only, so a collider wireframe stays visible embedded inside its mesh
        // instead of mostly hidden behind it; restored afterwards since this is not necessarily the pass's last draw.
        if (!m_XRayLines.empty())
        {
            commandBuffer.setDepthTestEnable(false);
            drawLines(xray, m_XRayLines.size(), 1.5f);
            commandBuffer.setDepthTestEnable(true);
        }
    }

    // Runs inside a Begin rendering
    void Renderer2D::Flush(nri::CommandBuffer& commandBuffer, const nri::Buffer& currentUniformBuffer, uint32_t frameIndex)
    {
        FlushWorld(commandBuffer, currentUniformBuffer, frameIndex, m_GridDraw ? &m_Grid : nullptr);

        // Screen space last, so it lands on top of the world-space 2D content too: panels before their text, same
        // pipeline, the pixel-projection uniforms instead of the camera's, depth testing off (nothing may hide it).
        if (m_ScreenRun.Count == 0)
            return;
        commandBuffer.setDepthTestEnable(false);
        shaderio::PushConstantSprite2D references{};
        references.matrixReference = m_context.bufferReadRef(m_ScreenUniformBuffers[frameIndex]);
        references.spritesReference = reference(m_SpriteBuffer, frameIndex);
        drawRuns(commandBuffer, references, std::span(&m_ScreenRun, 1));
        commandBuffer.setDepthTestEnable(true); // restored like the x-ray lines do: not necessarily the pass's last draw
    }

    void Renderer2D::EndFrame()
    {
        m_Sprites.clear();
        m_Items.clear();
        m_GroupOpen = false;
        m_TileDraws.clear();
        m_TileRanges.clear();
        m_TileDefinitions.clear();
        m_DefinitionSets.clear();
        m_Pictures.clear();
        m_LastTexture = nullptr;
        m_LastPicture = nullptr;
        m_ScreenQuads.clear();
        m_ScreenGlyphs.clear();
        m_ScreenSpace = false;
        m_Lines.clear();
        m_ThinLines.clear();
        m_XRayLines.clear();
        m_GridDraw = false;
        m_Lighting = false;
        m_Lights.clear();
        m_Occluders.clear();
        m_ShadowLights = 0;
        m_Views.clear();
        m_ExtraViews.swap(m_NextExtraViews);
        m_NextExtraViews.clear();
    }

    void Renderer2D::BeginScreenSpace(const glm::vec2& outputSize)
    {
        m_ScreenSpace = true;
        m_ScreenSize = outputSize;
    }

    void Renderer2D::EndScreenSpace()
    {
        m_ScreenSpace = false;
    }

    void Renderer2D::createScreenUniformBuffers()
    {
        const uint64_t bufferSize = sizeof(shaderio::UniformBufferObject);
        for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++)
        {
            nri::Buffer uboBuffer = m_context.device.createBuffer(nri::BufferDesc
                {
                    .size = bufferSize,
                    .usage = NRI_BUFFER_USAGE_UNIFORM
                });
            m_ScreenUniformBuffersMapped.emplace_back(uboBuffer.map(0, bufferSize));
            m_ScreenUniformBuffers.emplace_back(std::move(uboBuffer));
        }
    }

    // ---- Debug lines and the grid ----

    void Renderer2D::DrawLine(const glm::vec3& p0, const glm::vec3& p1, const glm::vec4& color, int entityID)
    {
        m_Lines.push_back({ p0, p1, color, entityID });
    }

    void Renderer2D::DrawThinLine(const glm::vec3& p0, const glm::vec3& p1, const glm::vec4& color)
    {
        m_ThinLines.push_back({ p0, p1, color, -1 });
    }

    void Renderer2D::DrawXRayLine(const glm::vec3& p0, const glm::vec3& p1, const glm::vec4& color)
    {
        m_XRayLines.push_back({ p0, p1, color, -1 });
    }

    // Godot's Node3DEditor::_init_grid with Godot's defaults (8 steps, levels 0..2, bias -0.2), the numbers it works out on the CPU.
    // `cell` is the smallest step (Godot's 1 m): the cell size stays the same while you zoom, it only steps up 8x when the camera is
    // far enough that the cells would be too small.
    void Renderer2D::DrawGrid(const glm::dvec3& focus, const glm::dvec3& renderOrigin, float cell, int planeAxis, float cameraDistance)
    {
        m_Grid = MakeGrid(focus, renderOrigin, cell, planeAxis, cameraDistance);
        m_GridDraw = true;
    }

    shaderio::PushConstantGrid Renderer2D::MakeGrid(const glm::dvec3& focus, const glm::dvec3& renderOrigin, float cell, int planeAxis,
                                                    float cameraDistance)
    {
        constexpr int steps = 10;
        constexpr int gridSize = 200;
        // UE 5.8 density: keep 1 m minor cells + 10 m major lines visible out to ~70 m before morphing up to 10 m / 100 m.
        constexpr float divisionLevelBias = -0.85f;
        constexpr float divisionLevelMin = 0.0f;
        constexpr float divisionLevelMax = 2.0f;

        const int axisA = (planeAxis + 1) % 3;
        const int axisB = (planeAxis + 2) % 3;

        const float distance = std::max(std::abs(cameraDistance), 1e-6f);
        const float divisionLevel = std::log(distance / cell) / std::log(static_cast<float>(steps)) + divisionLevelBias;
        const float clampedLevel = std::clamp(divisionLevel, divisionLevelMin, divisionLevelMax);
        const float flooredLevel = std::floor(clampedLevel);
        const float decimals = clampedLevel - flooredLevel;

        const float smallStep = cell * std::pow(static_cast<float>(steps), flooredLevel);
        const float largeStep = smallStep * steps;

        float fadeSize = cell * std::pow(static_cast<float>(steps), divisionLevel - 1.0f);
        fadeSize = std::clamp(fadeSize, cell * std::pow(static_cast<float>(steps), divisionLevelMin), cell * std::pow(static_cast<float>(steps), divisionLevelMax));

        shaderio::PushConstantGrid grid{};
        // The lines sit on multiples of the step in the world; worked out in double precision, then relative to the render origin.
        const double large = static_cast<double>(largeStep);
        grid.centerA = static_cast<float>(large * std::trunc(focus[axisA] / large) - renderOrigin[axisA]);
        grid.centerB = static_cast<float>(large * std::trunc(focus[axisB] / large) - renderOrigin[axisB]);
        grid.originA = static_cast<float>(-renderOrigin[axisA]);
        grid.originB = static_cast<float>(-renderOrigin[axisB]);
        grid.originC = static_cast<float>(-renderOrigin[planeAxis]);
        grid.smallStep = smallStep;
        grid.gridFadeSize = (gridSize - steps) * fadeSize;
        grid.decimals = decimals;
        grid.steps = steps;
        grid.gridSize = gridSize;
        grid.planeAxis = planeAxis;
        return grid;
    }

    void Renderer2D::DrawRect(const glm::vec3& position, const glm::vec2& size, const glm::vec4& color, int entityID)
    {
        glm::vec3 p0 = glm::vec3(position.x - size.x * 0.5f, position.y - size.y * 0.5f, position.z);
        glm::vec3 p1 = glm::vec3(position.x + size.x * 0.5f, position.y - size.y * 0.5f, position.z);
        glm::vec3 p2 = glm::vec3(position.x + size.x * 0.5f, position.y + size.y * 0.5f, position.z);
        glm::vec3 p3 = glm::vec3(position.x - size.x * 0.5f, position.y + size.y * 0.5f, position.z);

        DrawLine(p0, p1, color, entityID);
        DrawLine(p1, p2, color, entityID);
        DrawLine(p2, p3, color, entityID);
        DrawLine(p3, p0, color, entityID);
    }

    void Renderer2D::DrawRect(const glm::mat4& transform, const glm::vec4& color, int entityID)
    {
        glm::vec3 p0 = glm::vec3(transform * glm::vec4(-0.5f, -0.5f, 0.0f, 1.0f));
        glm::vec3 p1 = glm::vec3(transform * glm::vec4(0.5f, -0.5f, 0.0f, 1.0f));
        glm::vec3 p2 = glm::vec3(transform * glm::vec4(0.5f, 0.5f, 0.0f, 1.0f));
        glm::vec3 p3 = glm::vec3(transform * glm::vec4(-0.5f, 0.5f, 0.0f, 1.0f));

        DrawLine(p0, p1, color, entityID);
        DrawLine(p1, p2, color, entityID);
        DrawLine(p2, p3, color, entityID);
        DrawLine(p3, p0, color, entityID);
    }
}
