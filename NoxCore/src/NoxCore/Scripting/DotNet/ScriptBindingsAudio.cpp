#include "ScriptBindings.h"

#include <Coral/Assembly.hpp>
#include <Coral/String.hpp>

#include <algorithm>
#include <cstring>
#include <random>
#include <string>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Audio/AudioMixer.h"
#include "NoxCore/Audio/GameMusic.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Scene/Scene.h"

namespace Nox::ScriptBindings
{
    namespace
    {
        // C# InternalCallsAudio.NativeSoundParams.
        struct NativeSoundParams
        {
            double X, Y, Z;
            float Volume, Pitch, VolumeRandom, PitchRandom;
            float FadeIn, Delay, StartTime, Priority;
            float MinDistance, MaxDistance, MinGap;
            int32_t MaxInstances;
            uint32_t Spatial, Loop;
        };

        // What a sound without a limit of its own gets from Audio.Play: enough for a burst, never a wall of the same hit.
        constexpr uint32_t kDefaultMaxInstances = 8;
        constexpr float kDefaultMinGap = 0.03f;

        // 1 +- up to `amount`. (Its own generator: how a hit sounds never changes a seeded game's numbers.)
        float Vary(float amount)
        {
            static std::minstd_rand generator{ std::random_device{}() };
            const float limit = std::clamp(amount, 0.0f, 1.0f);
            return limit > 0.0f ? 1.0f + std::uniform_real_distribution<float>(-limit, limit)(generator) : 1.0f;
        }

        uint64_t SoundPlay(Coral::String path, Coral::String busName, const NativeSoundParams* params)
        {
            Scene* scene = GetScene();
            uint64_t bus = 0;
            if (!scene || !OnMainThread("Audio.Play") || !FindAudioBus(std::string(busName), bus, "Audio.Play"))
                return 0;
            const AssetHandle sound = FindSound(std::string(path), "Audio.Play");
            if (sound == 0)
                return 0;
            AudioPlayDesc desc;
            desc.Volume = std::max(params->Volume, 0.0f) * Vary(params->VolumeRandom);
            desc.Pitch = std::max(params->Pitch, 0.0f) * Vary(params->PitchRandom);
            desc.Loop = params->Loop != 0;
            desc.Bus = bus;
            desc.Spatial = params->Spatial != 0;
            desc.Position = { params->X, params->Y, params->Z };
            desc.Spatialization.MinDistance = std::max(params->MinDistance, 0.01f);
            desc.Spatialization.MaxDistance = std::max(params->MaxDistance, desc.Spatialization.MinDistance);
            desc.FadeIn = std::max(params->FadeIn, 0.0f);
            desc.Delay = std::max(params->Delay, 0.0f);
            desc.StartTime = std::max(params->StartTime, 0.0f);

            // The sound asset's own rules (Content Browser > Sound Settings) unless the call says otherwise.
            desc.Sound = AssetManager::GetMetadata(sound).AudioSettings.Sound;
            if (params->Priority >= 0.0f)
                desc.Sound.Priority = params->Priority;
            if (params->MaxInstances >= 0 || desc.Sound.MaxCount == 0)
            {
                desc.Sound.MaxCount = params->MaxInstances >= 0 ? static_cast<uint32_t>(params->MaxInstances) : kDefaultMaxInstances;
                desc.Sound.Rule = NoxAudio::AudioConcurrencyRule::StopOldest;
            }
            if (params->MinGap >= 0.0f)
                desc.Sound.RetriggerTime = params->MinGap;
            else if (desc.Sound.RetriggerTime <= 0.0f)
                desc.Sound.RetriggerTime = kDefaultMinGap;
            return scene->PlayGameSound(sound, desc);
        }

        void SoundPreload(Coral::String path)
        {
            if (!OnMainThread("Audio.Preload"))
                return;
            if (const AssetHandle sound = FindSound(std::string(path), "Audio.Preload"))
                AssetManager::RequestAsset(sound);
        }

        void SoundStopAll(float fadeOut)
        {
            if (GetScene() && OnMainThread("Audio.StopAll"))
                GetScene()->StopAllGameSounds(fadeOut);
        }

        void SoundStop(uint64_t sound, float fadeOut)
        {
            if (GetScene() && OnMainThread("SoundHandle.Stop"))
                GetScene()->StopGameSound(sound, fadeOut);
        }

        Coral::Bool32 SoundIsPlaying(uint64_t sound)
        {
            return GetScene() && OnMainThread("SoundHandle.IsPlaying") && GetScene()->FindGameSound(sound) != nullptr;
        }

        float SoundGet(uint64_t sound, int32_t what)
        {
            Scene* scene = GetScene();
            if (!scene || !OnMainThread("SoundHandle"))
                return 0.0f;
            switch (what)
            {
            case 0: return scene->GetGameSoundVolume(sound);
            case 1: return scene->GetGameSoundPitch(sound);
            case 2:
            {
                const Scene::GameSound* playing = scene->FindGameSound(sound);
                return playing && playing->Paused ? 1.0f : 0.0f;
            }
            case 3: return scene->GetGameSoundTime(sound);
            default: return 0.0f;
            }
        }

        void SoundSet(uint64_t sound, int32_t what, float value, float seconds)
        {
            Scene* scene = GetScene();
            if (!scene || !OnMainThread("SoundHandle"))
                return;
            switch (what)
            {
            case 0: scene->SetGameSoundVolume(sound, value, seconds); break;
            case 1: scene->SetGameSoundPitch(sound, value); break;
            case 2: scene->SetGameSoundPaused(sound, value != 0.0f); break;
            default: break;
            }
        }

        void SoundSetPosition(uint64_t sound, double x, double y, double z)
        {
            if (GetScene() && OnMainThread("SoundHandle.SetPosition"))
                GetScene()->SetGameSoundPosition(sound, { x, y, z });
        }

        Coral::Bool32 MusicPlay(Coral::String path, float fadeSeconds, Coral::Bool32 loop)
        {
            if (!GetScene() || !OnMainThread("Music.Play"))
                return false;
            const std::string name = path;
            std::vector<GameMusic::Layer> layers = GameMusic::Find(name);
            if (layers.empty())
            {
                FindSound(name, "Music.Play"); // (says what is not there, and where a file of that name is)
                return false;
            }
            GameMusic::Play(name, std::move(layers), std::max(fadeSeconds, 0.0f), loop != 0);
            return true;
        }

        void MusicStop(float fadeSeconds)
        {
            if (OnMainThread("Music.Stop"))
                GameMusic::Stop(std::max(fadeSeconds, 0.0f));
        }

        void MusicSetLayer(Coral::String name, float volume, float seconds)
        {
            if (!OnMainThread("Music.SetLayer"))
                return;
            const std::string layer = name;
            if (!GameMusic::SetLayer(layer, volume, seconds))
                NOX_CORE_WARN("[C#] Music.SetLayer: '{}' has no layer '{}' (a file <music>.{}.flac beside it)", GameMusic::GetCurrent(), layer, layer);
        }

        float MusicGetLayer(Coral::String name)
        {
            return OnMainThread("Music.GetLayer") ? GameMusic::GetLayer(std::string(name)) : 0.0f;
        }

        float MusicGet(int32_t what)
        {
            if (!OnMainThread("Music"))
                return 0.0f;
            return what == 0 ? GameMusic::GetVolume() : what == 1 ? (GameMusic::IsPaused() ? 1.0f : 0.0f) : GameMusic::GetTime();
        }

        void MusicSet(int32_t what, float value, float seconds)
        {
            if (!OnMainThread("Music"))
                return;
            if (what == 0)
                GameMusic::SetVolume(value, seconds);
            else if (what == 1)
                GameMusic::SetPaused(value != 0.0f);
        }

        // The path's length in bytes; at most `capacity` of them are written.
        int32_t MusicGetCurrent(char* buffer, int32_t capacity)
        {
            if (!OnMainThread("Music.Current"))
                return 0;
            const std::string current = GameMusic::GetCurrent();
            if (buffer && capacity > 0)
                std::memcpy(buffer, current.data(), std::min(current.size(), static_cast<size_t>(capacity)));
            return static_cast<int32_t>(current.size());
        }
    }

    void RegisterAudioExtras(Coral::ManagedAssembly& assembly)
    {
        constexpr const char* type = "Nox.InternalCallsAudio";
        assembly.AddInternalCall(type, "Sound_Play", reinterpret_cast<void*>(&SoundPlay));
        assembly.AddInternalCall(type, "Sound_Preload", reinterpret_cast<void*>(&SoundPreload));
        assembly.AddInternalCall(type, "Sound_StopAll", reinterpret_cast<void*>(&SoundStopAll));
        assembly.AddInternalCall(type, "Sound_Stop", reinterpret_cast<void*>(&SoundStop));
        assembly.AddInternalCall(type, "Sound_IsPlaying", reinterpret_cast<void*>(&SoundIsPlaying));
        assembly.AddInternalCall(type, "Sound_Get", reinterpret_cast<void*>(&SoundGet));
        assembly.AddInternalCall(type, "Sound_Set", reinterpret_cast<void*>(&SoundSet));
        assembly.AddInternalCall(type, "Sound_SetPosition", reinterpret_cast<void*>(&SoundSetPosition));
        assembly.AddInternalCall(type, "Music_Play", reinterpret_cast<void*>(&MusicPlay));
        assembly.AddInternalCall(type, "Music_Stop", reinterpret_cast<void*>(&MusicStop));
        assembly.AddInternalCall(type, "Music_SetLayer", reinterpret_cast<void*>(&MusicSetLayer));
        assembly.AddInternalCall(type, "Music_GetLayer", reinterpret_cast<void*>(&MusicGetLayer));
        assembly.AddInternalCall(type, "Music_Get", reinterpret_cast<void*>(&MusicGet));
        assembly.AddInternalCall(type, "Music_Set", reinterpret_cast<void*>(&MusicSet));
        assembly.AddInternalCall(type, "Music_GetCurrent", reinterpret_cast<void*>(&MusicGetCurrent));
    }
}
