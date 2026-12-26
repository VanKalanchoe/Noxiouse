#pragma once

#include <string>
#include <vector>

#include "NoxCore/Asset/Asset.h"

namespace Nox
{
    // The game's music (C# Nox.Music) over NoxAudio's MusicPlayer: pieces are found by path with their layers and loaded in the
    // background while the one before plays on. A Play session's, not a scene's: a scene change does not interrupt it; EndPlay stops it.
    class GameMusic
    {
    public:
        struct Layer
        {
            std::string Name; // "": the base
            AssetHandle Clip = 0;
        };
        // A piece by its path under the asset directory, the extension optional: "Music/Night" is Music/Night.flac (the base) and its
        // layers Music/Night.<layer>.flac. Empty: no such music.
        static std::vector<Layer> Find(const std::string& path);

        // `path` is its name (what plays already goes on: only `loop` is taken over). Layers other than the base start silent, or at the
        // volume SetLayer gave them before.
        static void Play(const std::string& path, std::vector<Layer> layers, float fadeSeconds, bool loop);
        static void Stop(float fadeSeconds);
        static bool SetLayer(const std::string& name, float volume, float seconds); // false: the music has no such layer
        static float GetLayer(const std::string& name);
        static void SetVolume(float volume, float seconds);
        static float GetVolume();
        static void SetPaused(bool paused);
        static bool IsPaused();
        static std::string GetCurrent(); // the path given to Play, "" for none
        static bool IsPlaying();
        static float GetTime();

        static void Update();   // starts what has been loaded (Scene::UpdateAudio, each frame)
        static void EndPlay();  // Play is over: silence, and volume, layers and pause as a new Play begins with
    };
}
