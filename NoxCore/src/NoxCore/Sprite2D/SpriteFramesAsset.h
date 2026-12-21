#pragma once
#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Asset/AssetMetadata.h"
#include "NoxCore/Core/Ref.h"

#include <glm/glm.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace Nox
{
    // A set of named frame animations cut from sprite sheets (.nspriteframes, YAML; Godot's SpriteFrames), played by
    // AnimatedSpriteComponent on the entity's Sprite Renderer.
    struct SpriteFrame
    {
        AssetHandle Texture = 0;      // 0: the asset's own sheet
        int32_t Cell = 0;             // of the sheet's grid, row by row from the top left; -1: Region
        glm::vec4 Region{ 0.0f };     // x, y (top left), width, height in pixels
        float Duration = 1.0f;        // in frames: 2 stays twice as long
        std::string Event;            // sent to OnAnimationEvent when the frame shows ("step", "hit")
    };

    enum class SpriteLoop : uint8_t { None = 0, Loop, PingPong };

    struct SpriteAnimation
    {
        std::string Name = "default";
        float FramesPerSecond = 8.0f;
        SpriteLoop Loop = SpriteLoop::Loop;
        std::vector<SpriteFrame> Frames;
    };

    struct SpriteFramesData
    {
        AssetHandle Texture = 0;
        glm::ivec2 CellSize{ 16, 16 };
        glm::ivec2 Margin{ 0, 0 };     // before the first cell
        glm::ivec2 Separation{ 0, 0 }; // between cells
        std::vector<SpriteAnimation> Animations;

        const SpriteAnimation* Find(std::string_view name) const;
        // The frame's texture and its rectangle in pixels (x, y from the top left). textureWidth: the sheet's, for its column count.
        glm::vec4 GetFrameRegion(const SpriteFrame& frame, int32_t textureWidth) const;
        AssetHandle GetFrameTexture(const SpriteFrame& frame) const { return frame.Texture != 0 ? frame.Texture : Texture; }
        void CollectTextures(std::vector<AssetHandle>& out) const;
    };

    std::string SerializeSpriteFrames(const SpriteFramesData& data);
    bool DeserializeSpriteFrames(std::string_view text, SpriteFramesData& out, std::string* error = nullptr);

    class SpriteFramesAsset : public Asset
    {
    public:
        SpriteFramesData Data;

        static AssetType GetStaticType() { return AssetType::SpriteFrames; }
        AssetType GetType() const override { return GetStaticType(); }

        static Ref<SpriteFramesAsset> Import(AssetHandle handle, const AssetMetadata& metadata);
        static bool Save(const std::filesystem::path& path, const SpriteFramesData& data);
    };
}
