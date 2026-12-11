#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// A packaged game's executable details on Windows (Unreal's Project Settings > Platforms > Windows > Game Icon and the project's
// Description / Publisher fields): its icon in Explorer and the taskbar, and the "Details" tab of its properties (name, company,
// version, copyright). The packager copies NoxRuntime.exe and writes these resources into the copy (Win32 UpdateResource) -- no
// resource compiler, no rebuild. Building the resource data is plain code (tested on every platform); writing it is Windows only.
namespace Nox::Packaging
{
    // One icon in the sizes Windows asks for (16, 24, 32, 48, 64, 128, 256): RT_ICON images (32-bit bitmaps; 256 as PNG, as Windows'
    // own icons) and the RT_GROUP_ICON directory that lists them by resource id (FirstId, FirstId + 1, ...).
    struct IconResources
    {
        std::vector<uint32_t> Sizes;
        std::vector<std::vector<uint8_t>> Images;
        std::vector<uint8_t> Group;
        uint16_t FirstId = 1;
    };

    // `rgba`: width x height pixels, 4 bytes each, rows top to bottom. A picture that is not square is fitted inside the square with
    // transparent borders; each size is an area average (premultiplied, so transparent pixels do not darken the edges). Empty
    // (no images) for no pixels.
    IconResources BuildIconResources(const uint8_t* rgba, uint32_t width, uint32_t height, uint16_t firstId = 1);
    // The same images as an .ico file (ICONDIR + entries + images): what an .rc file's ICON statement reads.
    std::vector<uint8_t> BuildIcoFile(const IconResources& icon);
    // One size, RGBA rows top to bottom (BuildIconResources' resampling, exposed for the tests).
    std::vector<uint8_t> ResampleIcon(const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t size);

    struct VersionInfoStrings
    {
        std::string CompanyName;
        std::string FileDescription; // what Task Manager and the firewall show: the game's display name
        std::string FileVersion;     // as typed ("1.2.0-beta")
        std::string InternalName;
        std::string LegalCopyright;
        std::string OriginalFilename; // "MyGame.exe"
        std::string ProductName;
        std::string ProductVersion;
    };

    // The RT_VERSION resource (VS_VERSIONINFO: VS_FIXEDFILEINFO with `numbers` as the file and product version, a StringFileInfo
    // table "040904B0" -- US English, Unicode -- with the strings that are not empty, and VarFileInfo's Translation), byte for byte
    // what the resource compiler makes of the same VERSIONINFO statement.
    std::vector<uint8_t> BuildVersionInfo(const VersionInfoStrings& strings, const std::array<uint16_t, 4>& numbers);

    // Windows: writes the icon and / or the version info into `executable`, replacing the ones it has (every language). False with
    // `error` when it cannot (the file is in use, not an executable); the file is then left as it was. Elsewhere: false, "Windows only".
    bool WriteExecutableResources(const std::filesystem::path& executable, const IconResources* icon, const std::vector<uint8_t>* versionInfo,
                                  std::string& error);
}
