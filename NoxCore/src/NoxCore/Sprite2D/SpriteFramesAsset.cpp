#include "SpriteFramesAsset.h"

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Project/Project.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <fstream>

namespace Nox
{
    namespace
    {
        constexpr int kVersion = 1;
        constexpr const char* kLoopNames[] = { "None", "Loop", "PingPong" };

        YAML::Emitter& EmitInts(YAML::Emitter& out, const char* key, glm::ivec2 v)
        {
            return out << YAML::Key << key << YAML::Value << YAML::Flow << YAML::BeginSeq << v.x << v.y << YAML::EndSeq;
        }

        void ReadInts(const YAML::Node& node, glm::ivec2& v)
        {
            if (node && node.IsSequence() && node.size() == 2)
                v = { node[0].as<int>(v.x), node[1].as<int>(v.y) };
        }
    }

    const SpriteAnimation* SpriteFramesData::Find(std::string_view name) const
    {
        for (const SpriteAnimation& animation : Animations)
            if (animation.Name == name)
                return &animation;
        return nullptr;
    }

    glm::vec4 SpriteFramesData::GetFrameRegion(const SpriteFrame& frame, int32_t textureWidth) const
    {
        if (frame.Cell < 0)
            return frame.Region;
        const glm::ivec2 cell = glm::max(CellSize, glm::ivec2(1));
        const int32_t columns = std::max((textureWidth - Margin.x + Separation.x) / (cell.x + Separation.x), 1);
        const glm::ivec2 at(frame.Cell % columns, frame.Cell / columns);
        return glm::vec4(glm::vec2(Margin + at * (cell + Separation)), glm::vec2(cell));
    }

    void SpriteFramesData::CollectTextures(std::vector<AssetHandle>& out) const
    {
        if (Texture != 0)
            out.push_back(Texture);
        for (const SpriteAnimation& animation : Animations)
            for (const SpriteFrame& frame : animation.Frames)
                if (frame.Texture != 0)
                    out.push_back(frame.Texture);
    }

    std::string SerializeSpriteFrames(const SpriteFramesData& data)
    {
        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << "SpriteFrames" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "Version" << YAML::Value << kVersion;
        out << YAML::Key << "Texture" << YAML::Value << static_cast<uint64_t>(data.Texture);
        EmitInts(out, "CellSize", data.CellSize);
        EmitInts(out, "Margin", data.Margin);
        EmitInts(out, "Separation", data.Separation);
        out << YAML::Key << "Animations" << YAML::Value << YAML::BeginSeq;
        for (const SpriteAnimation& animation : data.Animations)
        {
            out << YAML::BeginMap << YAML::Key << "Name" << YAML::Value << animation.Name << YAML::Key << "FPS" << YAML::Value
                << animation.FramesPerSecond << YAML::Key << "Loop" << YAML::Value << kLoopNames[static_cast<int>(animation.Loop)];
            out << YAML::Key << "Frames" << YAML::Value << YAML::BeginSeq;
            for (const SpriteFrame& frame : animation.Frames)
            {
                out << YAML::Flow << YAML::BeginMap;
                if (frame.Cell >= 0)
                    out << YAML::Key << "Cell" << YAML::Value << frame.Cell;
                else
                    out << YAML::Key << "Region" << YAML::Value << YAML::Flow << YAML::BeginSeq << frame.Region.x << frame.Region.y
                        << frame.Region.z << frame.Region.w << YAML::EndSeq;
                if (frame.Duration != 1.0f)
                    out << YAML::Key << "Duration" << YAML::Value << frame.Duration;
                if (frame.Texture != 0)
                    out << YAML::Key << "Texture" << YAML::Value << static_cast<uint64_t>(frame.Texture);
                if (!frame.Event.empty())
                    out << YAML::Key << "Event" << YAML::Value << frame.Event;
                out << YAML::EndMap;
            }
            out << YAML::EndSeq << YAML::EndMap;
        }
        out << YAML::EndSeq << YAML::EndMap << YAML::EndMap;
        return std::string(out.c_str()) + "\n";
    }

    bool DeserializeSpriteFrames(std::string_view text, SpriteFramesData& out, std::string* error)
    {
        try
        {
            const YAML::Node document = YAML::Load(std::string(text));
            const YAML::Node root = document["SpriteFrames"];
            if (!root || !root.IsMap())
            {
                if (error)
                    *error = "not a sprite frames file (no 'SpriteFrames:' at the top)";
                return false;
            }
            if (const int version = root["Version"].as<int>(kVersion); version > kVersion)
            {
                if (error)
                    *error = "version " + std::to_string(version) + " is newer than this Nox reads (" + std::to_string(kVersion) + ")";
                return false;
            }
            SpriteFramesData data;
            data.Texture = root["Texture"].as<uint64_t>(0);
            ReadInts(root["CellSize"], data.CellSize);
            ReadInts(root["Margin"], data.Margin);
            ReadInts(root["Separation"], data.Separation);
            for (const YAML::Node& item : root["Animations"])
            {
                SpriteAnimation animation;
                animation.Name = item["Name"].as<std::string>("default");
                animation.FramesPerSecond = std::max(item["FPS"].as<float>(8.0f), 0.0f);
                const std::string loop = item["Loop"].as<std::string>("Loop");
                animation.Loop = loop == "None" ? SpriteLoop::None : loop == "PingPong" ? SpriteLoop::PingPong : SpriteLoop::Loop;
                for (const YAML::Node& frameNode : item["Frames"])
                {
                    SpriteFrame frame;
                    if (frameNode.IsScalar()) // written by hand: Frames: [0, 1, 2]
                    {
                        frame.Cell = frameNode.as<int>(0);
                        animation.Frames.push_back(frame);
                        continue;
                    }
                    frame.Cell = frameNode["Cell"].as<int>(-1);
                    if (const YAML::Node region = frameNode["Region"]; region && region.IsSequence() && region.size() == 4)
                        frame.Region = { region[0].as<float>(0.0f), region[1].as<float>(0.0f), region[2].as<float>(0.0f), region[3].as<float>(0.0f) };
                    frame.Duration = std::max(frameNode["Duration"].as<float>(1.0f), 0.0f);
                    frame.Texture = frameNode["Texture"].as<uint64_t>(0);
                    frame.Event = frameNode["Event"].as<std::string>("");
                    animation.Frames.push_back(std::move(frame));
                }
                data.Animations.push_back(std::move(animation));
            }
            out = std::move(data);
            return true;
        }
        catch (const YAML::Exception& exception)
        {
            if (error)
                *error = exception.what();
            return false;
        }
    }

    Ref<SpriteFramesAsset> SpriteFramesAsset::Import(AssetHandle handle, const AssetMetadata& metadata)
    {
        std::string text;
        if (!VFS::ReadText(Project::GetActiveAssetDirectory() / metadata.FilePath, text))
        {
            NOX_CORE_ERROR("Sprite frames {} could not be read", metadata.FilePath.generic_string());
            return {};
        }
        Ref<SpriteFramesAsset> asset = CreateRef<SpriteFramesAsset>();
        std::string error;
        if (!DeserializeSpriteFrames(text, asset->Data, &error))
        {
            NOX_CORE_ERROR("Sprite frames {}: {}", metadata.FilePath.generic_string(), error);
            return {};
        }
        asset->Handle = handle;
        return asset;
    }

    bool SpriteFramesAsset::Save(const std::filesystem::path& path, const SpriteFramesData& data)
    {
        // A file that does not read (a merge conflict, a newer version) may hold work: it is not written over.
        std::error_code status;
        if (std::filesystem::exists(path, status))
        {
            std::ifstream in(path, std::ios::binary);
            const std::string text{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
            SpriteFramesData existing;
            std::string error = "it could not be opened";
            if (!in || (!text.empty() && !DeserializeSpriteFrames(text, existing, &error)))
            {
                NOX_CORE_ERROR("Sprite frames {} not saved: the file there does not read ({}) and is kept. Repair or move it, then save again.",
                               path.generic_string(), error);
                return false;
            }
        }
        // Into a file beside it first: a crash or a full disk leaves the old one whole.
        std::filesystem::path temporary = path;
        temporary += ".tmp";
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            out << SerializeSpriteFrames(data);
            out.flush();
            if (!out)
                return false;
        }
        std::filesystem::rename(temporary, path, status);
        if (status)
        {
            NOX_CORE_ERROR("Sprite frames {} could not be saved: {}", path.generic_string(), status.message());
            std::filesystem::remove(temporary, status);
            return false;
        }
        return true;
    }
}
