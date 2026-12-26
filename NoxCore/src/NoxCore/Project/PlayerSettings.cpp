#include "PlayerSettings.h"

#include <algorithm>

#include <yaml-cpp/yaml.h>

// The plain-data half of the player's settings: the file and what the game runs with (PlayerSettingsRuntime.cpp puts them into effect).
namespace Nox
{
    namespace
    {
        constexpr int kVersion = 1;

        bool IsWindowMode(const std::string& name)
        {
            return name == "Windowed" || name == "Borderless" || name == "Fullscreen";
        }

        bool IsResolution(uint32_t width, uint32_t height)
        {
            return width >= 320 && height >= 240 && width <= 16384 && height <= 16384;
        }
    }

    std::string SerializePlayerSettings(const PlayerSettingsData& settings)
    {
        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << "PlayerSettings" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "Version" << YAML::Value << kVersion;
        if (!settings.WindowMode.empty())
            out << YAML::Key << "WindowMode" << YAML::Value << settings.WindowMode;
        if (settings.Width > 0 && settings.Height > 0)
            out << YAML::Key << "Resolution" << YAML::Value << YAML::Flow << YAML::BeginSeq << settings.Width << settings.Height << YAML::EndSeq;
        if (settings.VSync >= 0)
            out << YAML::Key << "VSync" << YAML::Value << (settings.VSync != 0);
        if (!settings.RenderQuality.empty())
            out << YAML::Key << "RenderQuality" << YAML::Value << settings.RenderQuality;
        out << YAML::Key << "MasterVolume" << YAML::Value << settings.MasterVolume;
        if (!settings.Values.empty())
        {
            // Every value quoted: "1.50" stays text the game reads back as it wrote it, "yes" stays "yes".
            out << YAML::Key << "Values" << YAML::Value << YAML::BeginMap;
            for (const auto& [key, value] : settings.Values)
                out << YAML::Key << key << YAML::Value << YAML::DoubleQuoted << value;
            out << YAML::EndMap;
        }
        out << YAML::EndMap << YAML::EndMap;
        return std::string(out.c_str()) + "\n";
    }

    bool DeserializePlayerSettings(const std::string& text, PlayerSettingsData& settings, std::string* error)
    {
        settings = {};
        YAML::Node root;
        try
        {
            root = YAML::Load(text);
        }
        catch (const YAML::Exception& exception)
        {
            if (error)
                *error = exception.what();
            return false;
        }
        const YAML::Node node = root.IsMap() ? root["PlayerSettings"] : YAML::Node();
        if (!node || !node.IsMap())
        {
            if (error)
                *error = "not a player settings file (no PlayerSettings: map)";
            return false;
        }
        try
        {
            if (const int version = node["Version"].as<int>(0); version > kVersion)
            {
                if (error)
                    *error = "made by a newer version of the game (settings version " + std::to_string(version) + ")";
                return false;
            }
            if (const std::string mode = node["WindowMode"].as<std::string>(""); IsWindowMode(mode))
                settings.WindowMode = mode;
            if (const YAML::Node resolution = node["Resolution"]; resolution && resolution.IsSequence() && resolution.size() == 2)
            {
                const uint32_t width = resolution[0].as<uint32_t>(0), height = resolution[1].as<uint32_t>(0);
                if (IsResolution(width, height))
                {
                    settings.Width = width;
                    settings.Height = height;
                }
            }
            if (const YAML::Node vsync = node["VSync"])
                settings.VSync = vsync.as<bool>(true) ? 1 : 0;
            settings.RenderQuality = node["RenderQuality"].as<std::string>("");
            settings.MasterVolume = std::clamp(node["MasterVolume"].as<float>(1.0f), 0.0f, 1.0f);
            if (const YAML::Node values = node["Values"]; values && values.IsMap())
                for (const auto& entry : values)
                    if (entry.second.IsScalar())
                        settings.Values[entry.first.as<std::string>()] = entry.second.as<std::string>();
        }
        catch (const YAML::Exception& exception)
        {
            if (error)
                *error = exception.what();
            settings = {};
            return false;
        }
        return true;
    }

    ResolvedPlayerSettings ResolvePlayerSettings(const PlayerSettingsData& player, const std::string& projectWindowMode, uint32_t projectWidth,
                                                 uint32_t projectHeight, const std::string& projectQuality)
    {
        ResolvedPlayerSettings resolved;
        resolved.WindowMode = IsWindowMode(player.WindowMode) ? player.WindowMode : (IsWindowMode(projectWindowMode) ? projectWindowMode : std::string("Borderless"));
        if (IsResolution(player.Width, player.Height))
        {
            resolved.Width = player.Width;
            resolved.Height = player.Height;
        }
        else if (IsResolution(projectWidth, projectHeight))
        {
            resolved.Width = projectWidth;
            resolved.Height = projectHeight;
        }
        resolved.VSync = player.VSync != 0;
        resolved.RenderQuality = player.RenderQuality.empty() ? projectQuality : player.RenderQuality;
        resolved.MasterVolume = std::clamp(player.MasterVolume, 0.0f, 1.0f);
        return resolved;
    }
}
