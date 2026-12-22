// Sounds with a handle (C# Nox.Audio.Play -> SoundHandle): started, changed and stopped by an id. The ids are counted through the
// whole program and never used again, so a handle of a sound that ended, or of a Play before this one, finds nothing.

#include "Scene.h"

#include <algorithm>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Audio/AudioGraph.h"

namespace Nox
{
    namespace
    {
        uint64_t s_NextGameSound = 1;
    }

    uint64_t Scene::PlayGameSound(AssetHandle sound, const AudioPlayDesc& desc)
    {
        const AssetType type = sound != 0 ? AssetManager::GetAssetType(sound) : AssetType::None;
        if (!m_AudioRunning || (type != AssetType::AudioClip && type != AssetType::AudioGraph))
            return 0;
        GameSound playing;
        playing.Sound = sound;
        playing.Desc = desc;
        playing.Desc.Group = NoxAudio::AudioVoiceGroup::Game;
        playing.Desc.SoundAsset = static_cast<uint64_t>(sound);
        if (!StartGameSound(playing))
            return 0;
        const uint64_t id = s_NextGameSound++;
        m_GameSounds.emplace(id, std::move(playing));
        return id;
    }

    bool Scene::StartGameSound(GameSound& sound)
    {
        sound.Loading = false;
        if (AssetManager::GetAssetType(sound.Sound) == AssetType::AudioGraph)
        {
            std::string error;
            sound.Desc.Graph = GetAudioGraphProgram(sound.Sound, &error);
            if (!sound.Desc.Graph)
            {
                sound.Loading = error.empty();
                return sound.Loading; // (one that does not compile is in the log)
            }
        }
        else
        {
            const AssetState state = AssetManager::RequestAsset(sound.Sound);
            if (state == AssetState::Failed)
                return false;
            if (state != AssetState::Ready)
            {
                sound.Loading = true;
                return true;
            }
            sound.Desc.Clip = AssetManager::GetAsset<AudioClip>(sound.Sound);
        }
        if (sound.Desc.Spatial)
            sound.Desc.Environment = AudioEnvironmentAt(sound.Desc.Position).Target;
        sound.Voice = AudioEngine::Play(sound.Desc);
        if (sound.Voice != 0 && sound.Paused)
            AudioEngine::SetPaused(sound.Voice, true);
        sound.Desc.Clip = nullptr; // (the voice holds it)
        sound.Desc.Graph = nullptr;
        return sound.Voice != 0;
    }

    Scene::GameSound* Scene::FindGameSound(uint64_t id)
    {
        const auto found = m_GameSounds.find(id);
        if (found == m_GameSounds.end())
            return nullptr;
        GameSound& sound = found->second;
        return sound.Loading || AudioEngine::IsPlaying(sound.Voice) ? &sound : nullptr;
    }

    void Scene::StopGameSound(uint64_t id, float fadeOutSeconds)
    {
        if (const GameSound* sound = FindGameSound(id))
        {
            AudioEngine::Stop(sound->Voice, fadeOutSeconds);
            m_GameSounds.erase(id);
        }
    }

    void Scene::StopAllGameSounds(float fadeOutSeconds)
    {
        for (const auto& [id, sound] : m_GameSounds)
            AudioEngine::Stop(sound.Voice, fadeOutSeconds);
        m_GameSounds.clear();
    }

    void Scene::SetGameSoundVolume(uint64_t id, float volume, float seconds)
    {
        if (GameSound* sound = FindGameSound(id))
        {
            sound->Desc.Volume = std::max(volume, 0.0f);
            AudioEngine::FadeTo(sound->Voice, sound->Desc.Volume, seconds);
        }
    }

    float Scene::GetGameSoundVolume(uint64_t id)
    {
        const GameSound* sound = FindGameSound(id);
        return !sound ? 0.0f : sound->Loading ? sound->Desc.Volume : AudioEngine::GetVolume(sound->Voice);
    }

    void Scene::SetGameSoundPitch(uint64_t id, float pitch)
    {
        if (GameSound* sound = FindGameSound(id))
        {
            sound->Desc.Pitch = std::max(pitch, 0.0f);
            AudioEngine::SetPitch(sound->Voice, sound->Desc.Pitch);
        }
    }

    float Scene::GetGameSoundPitch(uint64_t id)
    {
        const GameSound* sound = FindGameSound(id);
        return sound ? sound->Desc.Pitch : 0.0f;
    }

    void Scene::SetGameSoundPosition(uint64_t id, const glm::dvec3& position)
    {
        if (GameSound* sound = FindGameSound(id))
        {
            sound->Desc.Position = position;
            AudioEngine::SetPosition(sound->Voice, position);
        }
    }

    void Scene::SetGameSoundPaused(uint64_t id, bool paused)
    {
        if (GameSound* sound = FindGameSound(id))
        {
            sound->Paused = paused;
            AudioEngine::SetPaused(sound->Voice, paused);
        }
    }

    float Scene::GetGameSoundTime(uint64_t id)
    {
        const GameSound* sound = FindGameSound(id);
        return sound ? AudioEngine::GetPlaybackTime(sound->Voice) : 0.0f;
    }

    void Scene::UpdateGameSounds(const std::function<void(AudioVoiceEnvironment&, const AudioEnvironment&)>& blend)
    {
        std::erase_if(m_GameSounds, [&](auto& entry)
        {
            GameSound& sound = entry.second;
            if (sound.Loading)
                return !StartGameSound(sound);
            if (!AudioEngine::IsPlaying(sound.Voice))
                return true;
            if (sound.Desc.Spatial)
            {
                blend(sound.Desc.Environment, AudioEnvironmentAt(sound.Desc.Position));
                AudioEngine::SetVoiceEnvironment(sound.Voice, sound.Desc.Environment);
            }
            return false;
        });
    }
}
