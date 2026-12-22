#include "GameMusic.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <memory>

#include <NoxAudio/MusicPlayer.h>

#include "AudioClip.h"
#include "AudioEngine.h"
#include "AudioMixer.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"

namespace Nox
{
    namespace
    {
        constexpr const char* kExtensions[] = { ".flac", ".ogg", ".wav", ".mp3" };

        struct MusicState
        {
            NoxAudio::MusicPlayer Player;
            std::string Path;                          // what plays or is about to
            std::vector<GameMusic::Layer> Pending;     // loading; started once every clip is in
            float PendingFade = 0.0f;
            bool PendingLoop = true;
            std::map<std::string, float> LayerVolumes; // of Path
        };

        MusicState& State()
        {
            static MusicState state;
            return state;
        }

        std::string Lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        bool IsMusicExtension(const std::string& extension)
        {
            const std::string lower = Lower(extension);
            return std::any_of(std::begin(kExtensions), std::end(kExtensions), [&](const char* known) { return lower == known; });
        }

        bool StartPending(MusicState& state)
        {
            NoxAudio::MusicPiece piece;
            piece.Name = state.Path;
            piece.Loop = state.PendingLoop;
            for (const GameMusic::Layer& layer : state.Pending)
            {
                const AssetState loaded = AssetManager::RequestAsset(layer.Clip);
                if (loaded == AssetState::Failed)
                    continue; // (in the log: the other layers play)
                if (loaded != AssetState::Ready)
                    return false;
                if (const Ref<AudioClip> clip = AssetManager::GetAsset<AudioClip>(layer.Clip))
                {
                    const auto volume = state.LayerVolumes.find(layer.Name);
                    piece.Layers.push_back({ layer.Name, clip->Inner(), volume != state.LayerVolumes.end() ? volume->second : layer.Name.empty() ? 1.0f : 0.0f });
                }
            }
            state.Pending.clear();
            const AudioMixerBus* bus = AudioMixer::FindBus("Music");
            state.Player.Play(piece, state.PendingFade, bus ? bus->Id : NoxAudio::kAudioBusMaster);
            return true;
        }
    }

    std::vector<GameMusic::Layer> GameMusic::Find(const std::string& path)
    {
        std::vector<Layer> layers;
        if (!Project::GetActive())
            return layers;
        std::filesystem::path base(path);
        if (IsMusicExtension(base.extension().string()))
        {
            if (const AssetHandle exact = AssetManager::ResolvePath(base, AssetType::AudioClip))
                layers.push_back({ "", exact });
            base.replace_extension();
        }
        const std::string stem = base.generic_string();
        for (const char* extension : kExtensions)
            if (layers.empty())
                if (const AssetHandle handle = AssetManager::ResolvePath(stem + extension, AssetType::AudioClip))
                    layers.push_back({ "", handle });

        // <name>.<layer>.<extension>: from the registry, and files in the folder that are not registered yet (they are then).
        std::map<std::string, AssetHandle> found;
        const std::string prefix = Lower(stem) + ".";
        auto layerOf = [&](const std::filesystem::path& file) -> std::string
        {
            if (!IsMusicExtension(file.extension().string()))
                return {};
            std::filesystem::path withoutExtension = file;
            withoutExtension.replace_extension();
            const std::string name = withoutExtension.generic_string();
            return name.size() > prefix.size() && Lower(name).starts_with(prefix) ? name.substr(prefix.size()) : std::string();
        };
        for (const auto& [handle, metadata] : Project::GetActive()->GetEditorAssetManager()->GetAssetRegistry())
            if (metadata.Type == AssetType::AudioClip)
                if (const std::string layer = layerOf(metadata.FilePath); !layer.empty())
                    found.emplace(layer, handle);
        std::error_code error;
        const std::filesystem::path assets = Project::GetActiveAssetDirectory();
        for (std::filesystem::directory_iterator it(assets / base.parent_path(), error), end; !error && it != end; it.increment(error))
        {
            const std::filesystem::path file = base.parent_path() / it->path().filename();
            if (const std::string layer = layerOf(file); !layer.empty() && !found.contains(layer))
                if (const AssetHandle handle = AssetManager::ResolvePath(file, AssetType::AudioClip))
                    found.emplace(layer, handle);
        }
        for (const auto& [name, handle] : found)
            layers.push_back({ name, handle });
        return layers;
    }

    void GameMusic::Play(const std::string& path, std::vector<Layer> layers, float fadeSeconds, bool loop)
    {
        MusicState& state = State();
        if (layers.empty())
            return;
        const bool playing = !state.Pending.empty() || state.Player.IsPlaying();
        if (playing && Lower(state.Path) == Lower(path))
        {
            state.PendingLoop = loop;
            state.Player.SetLoop(loop);
            return;
        }
        state.Path = path;
        state.LayerVolumes.clear();
        state.Pending = std::move(layers);
        state.PendingFade = fadeSeconds;
        state.PendingLoop = loop;
        StartPending(state); // (at once when it is loaded already)
    }

    void GameMusic::Stop(float fadeSeconds)
    {
        MusicState& state = State();
        state.Pending.clear();
        state.Path.clear();
        state.LayerVolumes.clear();
        state.Player.Stop(fadeSeconds);
    }

    bool GameMusic::SetLayer(const std::string& name, float volume, float seconds)
    {
        MusicState& state = State();
        state.LayerVolumes[name] = std::max(volume, 0.0f);
        if (!state.Pending.empty())
            return std::any_of(state.Pending.begin(), state.Pending.end(), [&](const Layer& layer) { return layer.Name == name; });
        return state.Player.SetLayer(name, volume, seconds) || !AudioEngine::IsAvailable();
    }

    float GameMusic::GetLayer(const std::string& name)
    {
        const MusicState& state = State();
        const auto volume = state.LayerVolumes.find(name);
        return volume != state.LayerVolumes.end() ? volume->second : state.Player.GetLayer(name);
    }

    void GameMusic::SetVolume(float volume, float seconds) { State().Player.SetVolume(volume, seconds); }
    float GameMusic::GetVolume() { return State().Player.GetVolume(); }
    void GameMusic::SetPaused(bool paused) { State().Player.SetPaused(paused); }
    bool GameMusic::IsPaused() { return State().Player.IsPaused(); }

    std::string GameMusic::GetCurrent()
    {
        // (without a sound device -- a server, a test -- the game still reads what it asked for)
        const MusicState& state = State();
        return !state.Pending.empty() || state.Player.IsPlaying() || !AudioEngine::IsAvailable() ? state.Path : std::string();
    }

    bool GameMusic::IsPlaying() { return !GetCurrent().empty(); }
    float GameMusic::GetTime() { return State().Player.GetTime(); }

    void GameMusic::Update()
    {
        MusicState& state = State();
        if (!state.Pending.empty())
            StartPending(state);
    }

    void GameMusic::EndPlay()
    {
        MusicState& state = State();
        Stop(0.05f);
        AudioEngine::StopGroup(NoxAudio::AudioVoiceGroup::Music, 0.05f); // (also what is still fading out)
        AudioEngine::SetGroupPaused(NoxAudio::AudioVoiceGroup::Music, false);
        state.Player.SetPaused(false);
        state.Player.SetVolume(1.0f);
    }
}
