#include "PlayerSettings.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "NoxCore/Audio/AudioMixer.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Window.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Renderer.h"

// The running game's player settings: the file in the player's folder, and putting the settings into effect.
namespace Nox
{
    namespace
    {
        std::string s_AppliedQuality; // the quality last applied here (a preset is applied again only when it changes)
        // The window size last applied: the first Apply (NoxRuntime's start) only records it -- Main.cpp made the window that size --
        // and later ones resize only when the player picked another.
        bool s_SizeApplied = false;
        uint32_t s_AppliedWidth = 0, s_AppliedHeight = 0;
    }

    std::filesystem::path PlayerSettings::GetPath()
    {
        const std::filesystem::path folder = Project::GetPlayerDataDirectory();
        return folder.empty() ? folder : folder / "Settings.yaml";
    }

    bool PlayerSettings::LoadFrom(const std::filesystem::path& file, PlayerSettingsData& settings)
    {
        settings = {};
        std::error_code error;
        if (file.empty() || !std::filesystem::exists(file, error))
            return true; // (nothing changed yet: the project's)
        std::ifstream in(file, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        std::string message;
        if (!DeserializePlayerSettings(text.str(), settings, &message))
        {
            NOX_CORE_WARN("Player settings {} not read ({}): the project's are used", file.generic_string(), message);
            return false;
        }
        return true;
    }

    bool PlayerSettings::Load()
    {
        s_Loaded = true;
        if (Application::IsHeadless())
        {
            s_Settings = {};
            return true; // (a dedicated server has no player)
        }
        const std::filesystem::path path = GetPath();
        const bool read = LoadFrom(path, s_Settings);
        if (read && std::filesystem::exists(path))
            NOX_CORE_INFO("Player settings: {}", path.generic_string());
        return read;
    }

    bool PlayerSettings::Save()
    {
        if (Application::IsHeadless())
            return true;
        const std::filesystem::path path = GetPath();
        if (path.empty())
            return false;
        const std::filesystem::path temporary = std::filesystem::path(path).concat(".tmp");
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            if (!out)
            {
                NOX_CORE_ERROR("Player settings could not be written to {}", path.generic_string());
                return false;
            }
            out << SerializePlayerSettings(s_Settings);
            if (!out)
                return false;
        }
        std::error_code error;
        std::filesystem::rename(temporary, path, error); // (a crash mid-write keeps the old file)
        if (error)
        {
            NOX_CORE_ERROR("Player settings could not be saved to {}: {}", path.generic_string(), error.message());
            return false;
        }
        return true;
    }

    void PlayerSettings::ResetToDefaults(bool values)
    {
        std::map<std::string, std::string> kept = std::move(s_Settings.Values);
        s_Settings = {};
        if (!values)
            s_Settings.Values = std::move(kept);
    }

    void PlayerSettings::Apply()
    {
        if (Application::IsHeadless() || !Project::GetActive())
            return;
        const ProjectConfig& config = Project::GetActive()->GetConfig();
        const ResolvedPlayerSettings resolved = ResolvePlayerSettings(s_Settings, config.WindowMode, config.ResolutionWidth, config.ResolutionHeight,
                                                                      config.RenderQuality);
        AudioMixer::SetGameVolume(NoxAudio::kAudioBusMaster, resolved.MasterVolume);
        if (!Project::GetActive()->IsRuntime())
            return; // (the editor's Play: its window and renderer settings stay the editor's)

        // --windowed (a test run, the editor's multiplayer Play tiling its players): the window stays as the command line made it.
        if (!Application::Get().GetSpecification().CommandLineArgs.HasSwitch("--windowed"))
            if (const auto window = Application::Get().getWindow())
            {
                const WindowMode mode = ParseWindowMode(resolved.WindowMode);
                if (window->GetMode() != mode)
                    window->SetMode(mode);
                if (!s_SizeApplied)
                    s_SizeApplied = true;
                else if (mode == WindowMode::Windowed && (resolved.Width != s_AppliedWidth || resolved.Height != s_AppliedHeight))
                    window->SetSize(static_cast<int>(resolved.Width), static_cast<int>(resolved.Height));
                s_AppliedWidth = resolved.Width;
                s_AppliedHeight = resolved.Height;
            }
        if (Renderer* renderer = Application::Get().GetRenderer())
        {
            if (renderer->getVSync() != resolved.VSync)
                renderer->setVSync(resolved.VSync);
            renderer->setRayTracingAllowed(config.RayTracing);
            if (resolved.RenderQuality != s_AppliedQuality)
            {
                s_AppliedQuality = resolved.RenderQuality;
                renderer->ApplyQualitySetting(resolved.RenderQuality);
                renderer->ApplyProjectRendererSettings(config.Renderer); // (the project's own settings stay on top of the preset)
            }
        }
    }

    void PlayerSettings::BeginPlay()
    {
        if (Application::IsHeadless())
            return;
        if (!s_Loaded)
            Load();
        AudioMixer::SetGameVolume(NoxAudio::kAudioBusMaster, std::clamp(s_Settings.MasterVolume, 0.0f, 1.0f));
    }
}
