#pragma once

#include <array>
#include <cstdint>
#include <string_view>

// The engine's version (Unreal's FEngineVersion / Godot's VERSION_FULL_CONFIG): written into every project the editor saves (the .nproj's
// EngineVersion, "last saved with"), shown by the Project Manager, and the packaged game's file version.
namespace Nox
{
    inline constexpr int kEngineVersionMajor = 0;
    inline constexpr int kEngineVersionMinor = 1;
    inline constexpr int kEngineVersionPatch = 0;
    inline constexpr const char* kEngineVersion = "0.1.0";

    // The .nproj's layout (Unreal's FileVersionUE / Godot's config_version): raised when a change needs an upgrade step. A project with a
    // higher number was saved by a newer engine and is not opened (its settings could be lost on the next save); a lower one is read
    // and saved in the current layout. 0: a project from before the number existed.
    inline constexpr int kProjectFormatVersion = 1;

    // A game's version as numbers (ProjectConfig::Version: "1.2.3", the executable's FILEVERSION): major.minor[.patch[.build]], each
    // 0..65535; what follows '-' or '+' (a pre-release tag: "1.2.0-beta") is shown but not counted. False for anything else ("", "1.",
    // "v1", "1.2.3.4.5", "70000"), `numbers` then zero.
    inline bool ParseVersionNumbers(std::string_view text, std::array<uint16_t, 4>& numbers)
    {
        numbers = {};
        if (const size_t tag = text.find_first_of("-+"); tag != std::string_view::npos)
            text = text.substr(0, tag);
        size_t part = 0;
        uint32_t value = 0;
        bool digits = false;
        for (size_t i = 0; i <= text.size(); ++i)
        {
            if (i == text.size() || text[i] == '.')
            {
                if (!digits || part >= numbers.size())
                {
                    numbers = {};
                    return false;
                }
                numbers[part++] = static_cast<uint16_t>(value);
                value = 0;
                digits = false;
                continue;
            }
            if (text[i] < '0' || text[i] > '9' || (value = value * 10 + static_cast<uint32_t>(text[i] - '0')) > 65535)
            {
                numbers = {};
                return false;
            }
            digits = true;
        }
        if (part < 2)
        {
            numbers = {};
            return false;
        }
        return true;
    }
}
