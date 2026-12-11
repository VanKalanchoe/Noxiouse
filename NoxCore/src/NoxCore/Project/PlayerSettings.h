#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

namespace Nox
{
    // A player's own settings (Unreal's GameUserSettings): the window, v-sync, the render quality and the master volume a game's options
    // menu changes, plus the game's own values (C# GameSettings.SetInt / SetFloat / SetBool / SetString: a difficulty, a field of view,
    // subtitles on). Saved as Settings.yaml in the player's folder (Project::GetPlayerDataDirectory), never in the game's folder.
    // An empty / zero / -1 field means "the project's": a game updated later with other defaults reaches players who never changed it.
    struct PlayerSettingsData
    {
        std::string WindowMode;   // "Windowed", "Borderless" or "Fullscreen"; empty: the project's (Project Settings > Packaged Game)
        uint32_t Width = 0;       // the window's size in pixels when Windowed; 0: the project's Default Resolution
        uint32_t Height = 0;
        int VSync = -1;           // 1 on, 0 off; -1: on
        std::string RenderQuality; // a quality preset's name or "Auto" (Renderer::ApplyQualitySetting); empty: the project's
        float MasterVolume = 1.0f; // 0..1, the Master bus's game volume
        std::map<std::string, std::string> Values; // the game's own (text: numbers with '.' whatever the player's locale)

        bool operator==(const PlayerSettingsData&) const = default;
    };

    std::string SerializePlayerSettings(const PlayerSettingsData& settings);
    // False (and `error`) for text that is not a settings file or a newer one; fields that do not read keep their defaults.
    bool DeserializePlayerSettings(const std::string& text, PlayerSettingsData& settings, std::string* error = nullptr);

    // What the game runs with: the player's choice where there is one, else the project's.
    struct ResolvedPlayerSettings
    {
        std::string WindowMode;
        uint32_t Width = 1920;
        uint32_t Height = 1080;
        bool VSync = true;
        std::string RenderQuality;
        float MasterVolume = 1.0f;
    };
    // `projectWindowMode` etc.: ProjectConfig's WindowMode, ResolutionWidth / Height and RenderQuality.
    ResolvedPlayerSettings ResolvePlayerSettings(const PlayerSettingsData& player, const std::string& projectWindowMode, uint32_t projectWidth,
                                                 uint32_t projectHeight, const std::string& projectQuality);

    // The running game's settings (PlayerSettingsRuntime.cpp; the functions above are PlayerSettings.cpp, plain data): loaded once
    // (BeginPlay, or NoxRuntime before its window), changed by scripts, saved on request.
    class PlayerSettings
    {
    public:
        // <player folder>/Settings.yaml (editor Play: <Project>/Saved/Player/Settings.yaml); empty without a project.
        static std::filesystem::path GetPath();
        static PlayerSettingsData& Get() { return s_Settings; }
        // Reads the file (none: the defaults); false when it exists but does not read (the defaults are used, the file is kept).
        static bool Load();
        static bool LoadFrom(const std::filesystem::path& file, PlayerSettingsData& settings);
        // Writes it (a temporary file renamed over the old one, so a crash never leaves half a file). A headless server saves nothing.
        static bool Save();
        // Back to the project's for every field (the game's own values stay unless `values`).
        static void ResetToDefaults(bool values);
        // Puts the settings into effect: the master volume always; the window, v-sync and quality in NoxRuntime only (the editor's
        // Play keeps the editor's window and renderer settings, as Unreal's PIE).
        static void Apply();
        // A scene starts playing (Scene::OnRuntimeStart): loads the file the first time and applies the master volume (the mixer's game
        // volumes go back to the mix when the last scene stopped).
        static void BeginPlay();
        static void EndPlay() { s_Loaded = false; }

    private:
        static inline PlayerSettingsData s_Settings;
        static inline bool s_Loaded = false;
    };
}
