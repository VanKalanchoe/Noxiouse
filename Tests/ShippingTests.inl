// Shipping a game (2026-12-11): the game's version numbers, the player's settings file and what the game runs with (PlayerSettings),
// the project's Description fields in the .nproj, and the packaged executable's Windows resources (ExecutableResources): the version
// info compared byte for byte with what the resource compiler (windres) makes of the same VERSIONINFO, the icon's sizes, bitmaps,
// PNG and directory. Files only (a temporary folder for the .nproj); the resources are written into an executable on Windows only.
#include "NoxCore/Core/Version.h"
#include "NoxCore/Project/PlayerSettings.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Project/ProjectSerializer.h"
#include "Packaging/ExecutableResources.h"

#include <cstring>
#include <fstream>

namespace ShippingTestsDetail
{
    inline uint32_t Read16(const std::vector<uint8_t>& bytes, size_t at) { return bytes[at] | (bytes[at + 1] << 8); }
    inline uint32_t Read32(const std::vector<uint8_t>& bytes, size_t at) { return Read16(bytes, at) | (Read16(bytes, at + 2) << 16); }

    inline std::vector<uint8_t> FromHex(const std::string& hex)
    {
        std::vector<uint8_t> bytes;
        for (size_t i = 0; i + 1 < hex.size(); i += 2)
            bytes.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
        return bytes;
    }

    // The UTF-16 key of the VS_VERSIONINFO node at `at`, as ASCII.
    inline std::string NodeKey(const std::vector<uint8_t>& bytes, size_t at)
    {
        std::string key;
        for (size_t i = at + 6; i + 1 < bytes.size() && Read16(bytes, i) != 0; i += 2)
            key.push_back(static_cast<char>(Read16(bytes, i)));
        return key;
    }

    // Every String node's key=value in a VS_VERSIONINFO (walking StringFileInfo > table > strings by their lengths).
    inline std::vector<std::pair<std::string, std::u16string>> Strings(const std::vector<uint8_t>& bytes)
    {
        std::vector<std::pair<std::string, std::u16string>> strings;
        auto align = [](size_t at) { return (at + 3) & ~size_t(3); };
        auto valueStart = [&](size_t at) { return align(at + 6 + (NodeKey(bytes, at).size() + 1) * 2); };
        const size_t stringInfo = align(valueStart(0) + 52);
        if (NodeKey(bytes, stringInfo) != "StringFileInfo")
            return strings;
        const size_t table = valueStart(stringInfo);
        const size_t tableEnd = table + Read16(bytes, table);
        for (size_t at = valueStart(table); at < tableEnd; at = align(at + Read16(bytes, at)))
        {
            std::u16string value;
            for (size_t i = valueStart(at); Read16(bytes, i) != 0; i += 2)
                value.push_back(static_cast<char16_t>(Read16(bytes, i)));
            strings.emplace_back(NodeKey(bytes, at), value);
        }
        return strings;
    }
}

static void TestShipping()
{
    using namespace Nox;
    using namespace ShippingTestsDetail;
    SECTION("Shipping: version, player settings, executable resources");
    using V4 = std::array<uint16_t, 4>; // (a template's comma would split CHECK's arguments)

    // ---- Version numbers ----
    {
        std::array<uint16_t, 4> n{};
        CHECK(ParseVersionNumbers("1.2.3", n) && n == (V4{ 1, 2, 3, 0 }), "1.2.3 -> 1.2.3.0");
        CHECK(ParseVersionNumbers("0.1", n) && n == (V4{ 0, 1, 0, 0 }), "0.1 -> 0.1.0.0");
        CHECK(ParseVersionNumbers("10.20.30.40", n) && n == (V4{ 10, 20, 30, 40 }), "four parts");
        CHECK(ParseVersionNumbers("1.2.0-beta", n) && n == (V4{ 1, 2, 0, 0 }) && ParseVersionNumbers("2.0+build7", n),
              "a tag after - or + is not counted");
        CHECK(ParseVersionNumbers("65535.0", n) && n[0] == 65535, "65535 fits");
        bool refused = true;
        for (const char* bad : { "", "1", "1.", ".1", "1..2", "v1.0", "1.2.3.4.5", "65536.0", "1.a", " 1.0", "-beta" })
            refused = refused && !ParseVersionNumbers(bad, n) && n == V4{};
        CHECK(refused, "refused: empty, one part, empty parts, letters, five parts, 65536, spaces (numbers zero)");
    }

    // ---- Player settings ----
    {
        PlayerSettingsData settings;
        settings.WindowMode = "Windowed";
        settings.Width = 1600;
        settings.Height = 900;
        settings.VSync = 0;
        settings.RenderQuality = "Ray Traced Medium";
        settings.MasterVolume = 0.35f;
        settings.Values = { { "Difficulty", "2" }, { "FieldOfView", "1.50" }, { "Subtitles", "yes" }, { "Odd: key", "a \"quoted\" # value" },
                            { "Name", "Spieler \xC3\xBC" } };
        PlayerSettingsData back;
        std::string error;
        const std::string text = SerializePlayerSettings(settings);
        CHECK(DeserializePlayerSettings(text, back, &error) && back == settings, "the settings file reads back as written ({})", error);
        CHECK(text.find("\"1.50\"") != std::string::npos && back.Values["FieldOfView"] == "1.50" && back.Values["Subtitles"] == "yes",
              "the game's values stay text as written (1.50, yes)");

        PlayerSettingsData defaults;
        CHECK(DeserializePlayerSettings(SerializePlayerSettings(defaults), back, &error) && back == defaults &&
              SerializePlayerSettings(defaults).find("WindowMode") == std::string::npos, "untouched settings write only the volume and read back as the project's");
        CHECK(DeserializePlayerSettings("PlayerSettings:\n  Version: 1\n", back, &error) && back == PlayerSettingsData{}, "a file with nothing set: the defaults");
        CHECK(DeserializePlayerSettings("PlayerSettings:\n  WindowMode: Huge\n  Resolution: [100, 50]\n  MasterVolume: 7\n  VSync: false\n", back, &error) &&
              back.WindowMode.empty() && back.Width == 0 && back.MasterVolume == 1.0f && back.VSync == 0,
              "an unknown window mode and a too small resolution are dropped, the volume clamped");
        CHECK(!DeserializePlayerSettings("Scene:\n  Name: x\n", back, &error) && !error.empty(), "another file is refused ({})", error);
        CHECK(!DeserializePlayerSettings("PlayerSettings:\n  Version: 9\n", back, &error) && error.find("newer") != std::string::npos,
              "a newer settings file is refused ({})", error);
        CHECK(!DeserializePlayerSettings("PlayerSettings: [", back, &error), "broken YAML is refused");

        // What the game runs with.
        ResolvedPlayerSettings resolved = ResolvePlayerSettings(PlayerSettingsData{}, "Fullscreen", 1280, 720, "Auto");
        CHECK(resolved.WindowMode == "Fullscreen" && resolved.Width == 1280 && resolved.Height == 720 && resolved.VSync && resolved.RenderQuality == "Auto" &&
              resolved.MasterVolume == 1.0f, "no player settings: the project's window, resolution and quality; v-sync on");
        resolved = ResolvePlayerSettings(settings, "Fullscreen", 1280, 720, "Auto");
        CHECK(resolved.WindowMode == "Windowed" && resolved.Width == 1600 && resolved.Height == 900 && !resolved.VSync &&
              resolved.RenderQuality == "Ray Traced Medium" && resolved.MasterVolume == 0.35f, "the player's choices win");
        resolved = ResolvePlayerSettings(PlayerSettingsData{}, "", 0, 0, "");
        CHECK(resolved.WindowMode == "Borderless" && resolved.Width == 1920 && resolved.Height == 1080, "no project values either: Borderless, 1920 x 1080");
    }

    // ---- The project's Description in the .nproj ----
    {
        const std::filesystem::path folder = std::filesystem::temp_directory_path() / "NoxShippingTest";
        std::error_code error;
        std::filesystem::remove_all(folder, error);
        std::filesystem::create_directories(folder, error);
        Ref<Project> project = CreateRef<Project>();
        ProjectConfig& config = project->GetConfig();
        config.Name = "RailYard";
        config.DisplayName = "Rail Yard";
        config.Company = "Factory Works";
        config.Version = "1.2.0-beta";
        config.Copyright = "(c) 2026 Factory Works";
        config.Icon = "Textures/Icon.png";
        config.ResolutionWidth = 1600;
        config.ResolutionHeight = 900;
        config.AssetDirectory = "Assets";
        config.ScriptModulePath = "Scripts/Binaries/RailYard.dll";
        const std::filesystem::path file = folder / "RailYard.nproj";
        Ref<Project> read = CreateRef<Project>();
        const bool roundTrip = ProjectSerializer(project).Serialize(file) && ProjectSerializer(read).Deserialize(file);
        const ProjectConfig& back = read->GetConfig();
        CHECK(roundTrip && back.DisplayName == "Rail Yard" && back.Company == "Factory Works" && back.Version == "1.2.0-beta" &&
              back.Copyright == config.Copyright && back.Icon == std::filesystem::path("Textures/Icon.png") && back.ResolutionWidth == 1600 &&
              back.ResolutionHeight == 900 && back.GetDisplayName() == "Rail Yard", "Display Name, Company, Version, Copyright, Icon and Resolution read back");
        {
            std::ofstream(file, std::ios::trunc) << "Project:\n  Name: Old\n  StartScene: 0\n  AssetDirectory: Assets\n  ScriptModulePath: x.dll\n"
                                                    "  Resolution: [100, 100]\n";
        }
        Ref<Project> old = CreateRef<Project>();
        CHECK(ProjectSerializer(old).Deserialize(file) && old->GetConfig().Version == "1.0.0" && old->GetConfig().DisplayName.empty() &&
              old->GetConfig().GetDisplayName() == "Old" && old->GetConfig().ResolutionWidth == 1920 && old->GetConfig().Icon.empty(),
              "a project from before: version 1.0.0, the name as display name, 1920 x 1080 (a too small resolution is ignored)");
        CHECK(Project::GetPlayerDataDirectory(config, folder, false) == folder / "Saved" / "Player" && std::filesystem::is_directory(folder / "Saved" / "Player"),
              "the editor's player folder: <Project>/Saved/Player (made)");
        std::filesystem::remove_all(folder, error);
    }

    // ---- The executable's version info ----
    {
        Packaging::VersionInfoStrings strings;
        strings.FileDescription = "Game";
        strings.FileVersion = "0.1";
        strings.ProductName = "Game";
        strings.ProductVersion = "0.1";
        // windres -O res of: VERSIONINFO FILEVERSION 0,1,0,0 PRODUCTVERSION 0,1,0,0 FILEFLAGSMASK 0x3f FILEFLAGS 0 FILEOS 0x40004 FILETYPE 1
        // FILESUBTYPE 0, BLOCK "040904B0" with these four VALUEs, VarFileInfo Translation 0x409, 1200 -- its RT_VERSION data.
        const std::vector<uint8_t> expected = FromHex(
            "900134000000560053005f00560045005200530049004f004e005f0049004e0046004f0000000000bd04effe00000100010000000000000001000000"
            "000000003f000000000000000400040001000000000000000000000000000000f0000000010053007400720069006e006700460069006c0065004900"
            "6e0066006f000000cc0000000100300034003000390030003400420030000000320005000100460069006c0065004400650073006300720069007000"
            "740069006f006e0000000000470061006d00650000000000280004000100460069006c006500560065007200730069006f006e000000000030002e00"
            "310000002a0005000100500072006f0064007500630074004e0061006d00650000000000470061006d006500000000002c0004000100500072006f00"
            "6400750063007400560065007200730069006f006e00000030002e0031000000440000000100560061007200460069006c00650049006e0066006f00"
            "000000002400040000005400720061006e0073006c006100740069006f006e00000000000904b004");
        const std::vector<uint8_t> built = Packaging::BuildVersionInfo(strings, { 0, 1, 0, 0 });
        CHECK(built == expected, "the version info is byte for byte the resource compiler's ({} bytes, expected {})", built.size(), expected.size());

        strings.CompanyName = "Factory Works";
        strings.FileDescription = "Rail Yard \xC3\x9C" "ber";
        strings.FileVersion = "1.2.3-beta";
        strings.InternalName = "RailYard";
        strings.LegalCopyright = "(c) 2026 Factory Works";
        strings.OriginalFilename = "RailYard.exe";
        const std::vector<uint8_t> full = Packaging::BuildVersionInfo(strings, { 1, 2, 3, 4 });
        const auto found = Strings(full);
        bool keysInOrder = found.size() == 8 && found[0].first == "CompanyName" && found[1].first == "FileDescription" && found[7].first == "ProductVersion";
        CHECK(Read16(full, 0) == full.size() && NodeKey(full, 0) == "VS_VERSION_INFO" && Read32(full, 40) == 0xFEEF04BD &&
              Read32(full, 48) == 0x00010002 && Read32(full, 52) == 0x00030004 && keysInOrder,
              "all eight strings, the fixed info's signature and 1.2.3.4 (MS 0x{:08X}, LS 0x{:08X})", Read32(full, 48), Read32(full, 52));
        CHECK(found.size() > 1 && found[1].second == u"Rail Yard Über", "UTF-8 text becomes UTF-16 (Ü)");
    }

    // ---- The executable's icon ----
    {
        // 300 x 200, opaque orange with a transparent hole in the middle.
        std::vector<uint8_t> pixels(300 * 200 * 4);
        for (uint32_t y = 0; y < 200; ++y)
            for (uint32_t x = 0; x < 300; ++x)
            {
                uint8_t* p = &pixels[(y * 300 + x) * 4];
                p[0] = 255, p[1] = 128, p[2] = 0;
                p[3] = (x >= 120 && x < 180 && y >= 70 && y < 130) ? 0 : 255;
            }
        const Packaging::IconResources icon = Packaging::BuildIconResources(pixels.data(), 300, 200);
        CHECK((icon.Sizes == std::vector<uint32_t>{ 16, 24, 32, 48, 64, 128, 256 }) && icon.Images.size() == 7, "seven sizes, 16 to 256");
        CHECK(icon.Group.size() == 6 + 14 * 7 && Read16(icon.Group, 2) == 1 && Read16(icon.Group, 4) == 7 && icon.Group[6] == 16 && icon.Group[6 + 14 * 6] == 0 &&
              Read16(icon.Group, 6 + 4) == 1 && Read16(icon.Group, 6 + 6) == 32 && Read32(icon.Group, 6 + 8) == icon.Images[0].size() &&
              Read16(icon.Group, 6 + 12) == 1 && Read16(icon.Group, 6 + 14 * 6 + 12) == 7,
              "the group directory: type 1, 7 entries, 16 ... 0 (=256), 32 bits, sizes and ids 1..7");
        const std::vector<uint8_t>& icon16 = icon.Images[0];
        CHECK(icon16.size() == 40 + 16 * 16 * 4 + 4 * 16 && Read32(icon16, 0) == 40 && Read32(icon16, 4) == 16 && Read32(icon16, 8) == 32 && Read16(icon16, 14) == 32,
              "16 x 16: a 32-bit bitmap, height doubled for the mask ({} bytes)", icon16.size());
        CHECK(icon.Images[6].size() > 8 && std::memcmp(icon.Images[6].data(), "\x89PNG\r\n\x1a\n", 8) == 0, "256 x 256 is a PNG");

        const std::vector<uint8_t> big = Packaging::ResampleIcon(pixels.data(), 300, 200, 48);
        auto at = [&](uint32_t x, uint32_t y) { return &big[(y * 48 + x) * 4]; };
        CHECK(at(2, 24)[3] == 255 && at(2, 24)[0] == 255 && at(2, 24)[1] == 128 && at(2, 24)[2] == 0, "inside the picture: its colour, opaque");
        CHECK(at(24, 1)[3] == 0 && at(24, 46)[3] == 0, "a 3:2 picture fitted in the square: transparent bands above and below");
        CHECK(at(24, 24)[3] == 0, "the hole stays transparent");
        // At 16 the picture is 10.67 rows high from row 2.67: row 2 is a third covered -- a third of the alpha, the colour unchanged.
        const std::vector<uint8_t> tiny = Packaging::ResampleIcon(pixels.data(), 300, 200, 16);
        const uint8_t* edge = &tiny[(2 * 16 + 2) * 4];
        CHECK(edge[3] > 70 && edge[3] < 100 && edge[0] == 255 && edge[1] == 128 && edge[2] == 0,
              "an edge pixel fades in alpha, not in colour (premultiplied: alpha {}, colour {} {} {})", edge[3], edge[0], edge[1], edge[2]);
        // The 16 x 16 mask: bits set where the pixel is transparent (the top band's first row is fully transparent).
        const size_t maskStart = 40 + 16 * 16 * 4;
        CHECK(icon16[maskStart + 15 * 4] == 0xFF && icon16[maskStart + 15 * 4 + 1] == 0xFF && icon16[maskStart + 8 * 4] != 0xFF,
              "the mask is set on the transparent band (the last mask row is the top), not across the picture");

        const std::vector<uint8_t> ico = Packaging::BuildIcoFile(icon);
        CHECK(Read16(ico, 4) == 7 && Read32(ico, 6 + 12) == 6 + 16 * 7 && Read32(ico, 6 + 16 + 12) == 6 + 16 * 7 + icon.Images[0].size() &&
              ico.size() == 6 + 16 * 7 + [&] { size_t total = 0; for (const auto& image : icon.Images) total += image.size(); return total; }(),
              "the .ico file: 7 entries, each image after the last");
        CHECK(Packaging::BuildIconResources(nullptr, 0, 0).Images.empty(), "no pixels: no icon");
#ifndef _WIN32
        std::string writeError;
        CHECK(!Packaging::WriteExecutableResources("game", &icon, nullptr, writeError) && !writeError.empty(), "writing into an executable: Windows only ({})", writeError);
#endif
    }
}
