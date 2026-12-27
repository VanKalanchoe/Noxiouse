// Shipping a game (2026-12-11): the game's version numbers, the player's settings file and what the game runs with (PlayerSettings),
// the project's Description fields in the .nproj, and the packaged executable's Windows resources (ExecutableResources): the version
// info compared byte for byte with what the resource compiler (windres) makes of the same VERSIONINFO, the icon's sizes, bitmaps,
// PNG and directory. Files only (a temporary folder for the .nproj); the resources are written into an executable on Windows only.
#include "NoxCore/Core/Version.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Project/PlayerSettings.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Project/ProjectSerializer.h"
#include "Packaging/AudioCook.h"
#include "Packaging/ExecutableResources.h"
#include "Packaging/ReleaseDuties.h"

#include <NoxAudio/AudioClip.h>

#include <cmath>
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

// Packs (VirtualFileSystem): files read in pieces while the game runs are compressed in blocks of 64 KB, so a piece is read without the rest.
void TestPackBlocks()
{
    std::printf("Pack blocks\n");
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "NoxPackBlocksTest";
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder / "source/Textures");
    std::vector<char> texture(5 * 64 * 1024 + 1234), noise(3 * 64 * 1024);
    for (size_t i = 0; i < texture.size(); ++i)
        texture[i] = static_cast<char>((i / 97) & 0x3f); // (compresses; every block is another)
    uint32_t random = 1;
    for (char& byte : noise)
        byte = static_cast<char>((random = random * 1664525u + 1013904223u) >> 24);
    std::vector<char> mixed = texture; // blocks that compress beside some that do not
    std::copy(noise.begin(), noise.begin() + 64 * 1024, mixed.begin() + 64 * 1024);
    const auto write = [&](const char* name, const std::vector<char>& bytes) { std::ofstream(folder / "source" / name, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size())); };
    write("Textures/A.ntex", texture);
    write("Textures/Noise.ntex", noise);
    write("Mixed.nsmesh", mixed);
    write("Small.ntex", std::vector<char>(texture.begin(), texture.begin() + 500));
    write("Empty.txt", {});
    write("Scene.nscene", texture);
    const std::vector<fs::path> files = { "Empty.txt", "Mixed.nsmesh", "Scene.nscene", "Small.ntex", "Textures/A.ntex", "Textures/Noise.ntex" };
    std::string problem;
    uint64_t bytes = 0;
    const fs::path pack = folder / "Content.npak";
    Check(Nox::VFS::WritePack(pack, folder / "source", files, problem, &bytes) && bytes == fs::file_size(pack), "the pack is written, its size told");
    Check(bytes < noise.size() + 64 * 1024 + 60000, "textures and meshes are compressed in it");
    const auto read = [](const fs::path& file) { std::ifstream in(file, std::ios::binary); return std::vector<char>(std::istreambuf_iterator<char>(in), {}); };
    const std::vector<char> first = read(pack);
    Check(Nox::VFS::WritePack(pack, folder / "source", files, problem) && read(pack) == first, "the same files give the same pack");

    const fs::path root = folder / "mounted";
    Check(Nox::VFS::MountPack(pack, root), "it mounts");
    std::vector<char> all;
    Check(Nox::VFS::ReadBytes(root / "Mixed.nsmesh", all) && all == mixed && Nox::VFS::ReadBytes(root / "Textures/Noise.ntex", all) && all == noise &&
              Nox::VFS::ReadBytes(root / "Scene.nscene", all) && all == texture && Nox::VFS::ReadBytes(root / "Empty.txt", all) && all.empty(),
          "whole files come back as they were");
    bool same = true;
    const uint64_t block = 64 * 1024, size = mixed.size();
    const std::pair<uint64_t, uint64_t> ranges[] = { { 0, 1 }, { 0, block }, { block - 1, 2 }, { block, block }, { block + 5, 3 * block }, { size - 1, 1 }, { size - 1234, 1234 }, { 0, size }, { 7, 0 } };
    for (const auto& [offset, count] : ranges)
    {
        std::vector<char> piece(static_cast<size_t>(count) + 1, 'x');
        same = same && Nox::VFS::ReadRange(root / "Mixed.nsmesh", offset, count, piece.data()) &&
               std::equal(piece.begin(), piece.end() - 1, mixed.begin() + static_cast<std::ptrdiff_t>(offset)) && piece.back() == 'x';
    }
    Check(same, "pieces inside, across and at the ends of blocks are right, and nothing is written behind them");
    char byte = 0;
    Check(!Nox::VFS::ReadRange(root / "Mixed.nsmesh", size, 1, &byte), "a piece behind the end is refused");
    Nox::VFS::UnmountAll();
    Check(Nox::VFS::ExtractPack(pack, folder / "extracted", problem) && read(folder / "extracted/Mixed.nsmesh") == mixed && read(folder / "extracted/Scene.nscene") == texture,
          "unpacking to a folder gives the files");
    fs::remove_all(folder, error);
}

// What a packaged game offers is saved in the project (never what the computer that packages it can do).
void TestPackagingSettings()
{
    std::printf("Packaging settings\n");
    namespace fs = std::filesystem;
    const fs::path file = fs::temp_directory_path() / "NoxPackagingSettingsTest.nproj";
    Nox::Ref<Nox::Project> project = Nox::CreateRef<Nox::Project>();
    project->GetConfig().Name = "Test";
    Nox::ProjectSerializer(project).Serialize(file);
    Nox::Ref<Nox::Project> loaded = Nox::CreateRef<Nox::Project>();
    Check(Nox::ProjectSerializer(loaded).Deserialize(file) && loaded->GetConfig().Packaging == Nox::ProjectPackagingSettings{} && loaded->GetConfig().Packaging.DLSS,
          "a project without the setting offers everything, DLSS included");
    Check(loaded->GetConfig().RayTracing, "a project without the setting has ray tracing");
    project->GetConfig().RayTracing = false;
    project->GetConfig().Packaging.DLSS = false;
    project->GetConfig().Packaging.DirectX12 = true;
    Nox::ProjectSerializer(project).Serialize(file);
    loaded = Nox::CreateRef<Nox::Project>();
    Check(Nox::ProjectSerializer(loaded).Deserialize(file) && loaded->GetConfig().Packaging == project->GetConfig().Packaging && !loaded->GetConfig().RayTracing,
          "what was switched is read back");
    std::error_code error;
    fs::remove(file, error);
}

// A packaged game's sounds: Ogg Vorbis under the names the project gave them, with exactly as many frames, so loops stay loops.
void TestAudioCook()
{
    std::printf("Audio cook\n");
#ifndef NOX_HAS_VORBIS
    std::printf("  (built without libvorbis: skipped)\n");
#else
    namespace fs = std::filesystem;
    using NoxAudio::AudioClip;
    using NoxAudio::AudioLoadType;
    const fs::path folder = fs::temp_directory_path() / "NoxAudioCookTest";
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder / "cache", error);
    const auto writeWav = [](const fs::path& path, const std::vector<float>& samples, uint32_t channels, uint32_t rate)
    {
        std::ofstream out(path, std::ios::binary);
        const auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
        const auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
        const uint32_t bytes = static_cast<uint32_t>(samples.size() * 2);
        out.write("RIFF", 4); u32(36 + bytes); out.write("WAVEfmt ", 8); u32(16); u16(1); u16(static_cast<uint16_t>(channels)); u32(rate);
        u32(rate * channels * 2); u16(static_cast<uint16_t>(channels * 2)); u16(16); out.write("data", 4); u32(bytes);
        for (float s : samples)
            u16(static_cast<uint16_t>(static_cast<int16_t>(std::lround(s * 32767.0f))));
    };
    const auto tone = [](size_t frames, uint32_t channels, uint32_t rate, double hertz)
    {
        std::vector<float> samples(frames * channels);
        for (size_t i = 0; i < frames; ++i)
            for (uint32_t c = 0; c < channels; ++c)
                samples[i * channels + c] = 0.5f * static_cast<float>(std::sin(6.283185307179586 * hertz * static_cast<double>(i) / rate));
        return samples;
    };

    bool lengths = true, close = true;
    float worst = 0.0f;
    for (const uint32_t rate : { 22050u, 44100u, 48000u })
        for (const uint32_t channels : { 1u, 2u })
            for (const size_t frames : { size_t(1), size_t(500), size_t(1024), size_t(2048), size_t(30011), size_t(rate) })
            {
                const std::vector<float> samples = tone(frames, channels, rate, 441.0);
                std::vector<char> bytes;
                const fs::path file = folder / "tone.wav"; // (Ogg bytes under a .wav name, as in the package)
                lengths &= Nox::EncodeVorbis(samples, channels, rate, Nox::kPackageAudioQuality, bytes);
                std::ofstream(file, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                const auto clip = AudioClip::Load(file, AudioLoadType::DecompressOnLoad);
                const bool same = clip && clip->GetChannels() == channels && clip->GetSampleRate() == rate && clip->GetFrameCount() == frames && clip->GetSamples().size() == samples.size();
                if (!same)
                    std::printf("  %u Hz, %u channels, %zu frames: got %llu\n", rate, channels, frames, clip ? static_cast<unsigned long long>(clip->GetFrameCount()) : 0ull);
                lengths &= same;
                if (same && frames == rate)
                    for (size_t i = 0; i < samples.size(); ++i)
                        worst = std::max(worst, std::abs(samples[i] - clip->GetSamples()[i]));
            }
    close = worst < 0.03f;
    std::printf("  largest difference of a sample: %.4f\n", worst);
    Check(lengths, "as many frames as went in, at 22, 44.1 and 48 kHz, mono and stereo, from 1 frame to a second");
    Check(close, "a tone comes back at the same place and level (a sample is off by less than 0.03)");

    // 44100 frames of 441 Hz end where they begin: the step from the last frame to the first is no larger than the steps inside.
    {
        std::vector<char> bytes;
        Nox::EncodeVorbis(tone(44100, 1, 44100, 441.0), 1, 44100, Nox::kPackageAudioQuality, bytes);
        std::ofstream(folder / "loop.flac", std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        const auto clip = AudioClip::Load(folder / "loop.flac", AudioLoadType::DecompressOnLoad);
        float inside = 0.0f;
        for (size_t i = 1; clip && i < clip->GetSamples().size(); ++i)
            inside = std::max(inside, std::abs(clip->GetSamples()[i] - clip->GetSamples()[i - 1]));
        const float seam = clip ? std::abs(clip->GetSamples().front() - clip->GetSamples().back()) : 1.0f;
        std::printf("  step at the loop's seam %.4f, largest step inside %.4f\n", seam, inside);
        Check(clip && seam <= inside * 1.25f, "a loop has no click at its seam");
        const auto stream = AudioClip::Load(folder / "loop.flac", AudioLoadType::Streaming);
        NoxAudio::AudioClipDecoder decoder;
        std::vector<float> read(2000);
        Check(stream && stream->GetFrameCount() == 44100 && decoder.Open(stream) && decoder.Seek(43100) && decoder.Read(read.data(), 2000) == 1000,
              "played from the file it has the same length and jumps to the right frame");
    }

    writeWav(folder / "Music.wav", tone(48000 * 3, 2, 48000, 330.0), 2, 48000);
    std::ofstream(folder / "Broken.wav", std::ios::binary) << "not a sound";
    std::ofstream(folder / "Voice.mp3", std::ios::binary) << "stays";
    const std::vector<fs::path> sources{ folder / "Music.wav", folder / "Broken.wav", folder / "Voice.mp3" };
    const Nox::AudioCookResult first = Nox::CookAudio(sources, folder / "cache");
    Check(first.Files.size() == 1 && first.Files.contains(folder / "Music.wav") && first.CookedBytes * 3 < first.SourceBytes, "a .wav becomes a smaller file");
    Check(first.Problems.size() == 1 && first.Problems[0].find("Broken.wav") != std::string::npos, "a file that is no sound ships as it is, and is named");
    Check(fs::file_size(folder / "Music.wav") == 44 + 48000 * 3 * 4, "the project's file is untouched");
    const auto written = fs::last_write_time(first.Files.at(folder / "Music.wav"));
    const Nox::AudioCookResult second = Nox::CookAudio(sources, folder / "cache");
    Check(second.Files == first.Files && fs::last_write_time(second.Files.at(folder / "Music.wav")) == written, "a second time it comes from the cache");
    fs::remove_all(folder, error);
#endif
}

void TestReleaseDuties()
{
    std::printf("Release duties\n");
    Nox::ProjectPackagingSettings offers;
    const auto names = [](const std::vector<Nox::ReleaseDuty>& duties, const char* library)
    {
        return std::any_of(duties.begin(), duties.end(), [&](const Nox::ReleaseDuty& duty) { return duty.Library.find(library) != std::string::npos; });
    };
    const std::vector<Nox::ReleaseDuty> all = Nox::ReleaseDuties(offers, true);
    Check(names(all, "DLSS") && names(all, "Reflex") && names(all, "RTXDI") && names(all, "FreeType"), "a game with everything lists DLSS, Reflex, RTXDI and FreeType");
    Check(std::count_if(all.begin(), all.end(), [](const Nox::ReleaseDuty& duty) { return duty.CommercialOnly && !duty.Link.empty(); }) == 1, "one of them is to tell NVIDIA before it is sold, with the page");
    Check(names(all, ".NET"), "the .NET runtime in the package asks for terms of use");
    offers.DLSS = false;
    offers.SelfContainedDotNet = false;
    const std::vector<Nox::ReleaseDuty> lean = Nox::ReleaseDuties(offers, true);
    Check(!names(lean, "DLSS") && !names(lean, "Reflex") && !names(lean, ".NET") && names(lean, "RTXDI"), "without DLSS and .NET nothing about them");
    Check(!names(Nox::ReleaseDuties(offers, false), "RTXDI"), "nor about RTXDI in a game without ray tracing");
    const std::string text = Nox::ReleaseDutiesText(all, "Test Game");
    Check(text.find("Test Game") != std::string::npos && text.find("https://developer.nvidia.com/sw-notification") != std::string::npos, "the list beside the game names the game and the page");
}
