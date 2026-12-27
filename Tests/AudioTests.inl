// The game's sounds and music in the engine (Scene's sounds with handles, GameMusic) on NoxAudio's offline mixer: no device, and what
// is heard is measured. A project in the temp folder, a real scene playing, a change of scene, and what a package takes along of the
// sounds scripts name. Included by ToolsTest.cpp.
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Audio/AudioEngine.h"
#include "NoxCore/Audio/AudioMixer.h"
#include "NoxCore/Audio/GameMusic.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include <NoxAudio/AudioEngine.h>
#include <NoxAudio/AudioFile.h>
#include <NoxTasks/NoxTasks.h>

namespace AudioTest
{
    using namespace Nox;

    void Expect(bool ok, const std::string& what)
    {
        Check(ok, "{}", what);
    }

    struct Heard
    {
        float Left = 0.0f, Right = 0.0f; // RMS
        float Both() const { return std::max(Left, Right); }
    };

    // One second of a steady tone (a whole number of waves, so it loops without a seam).
    void WriteTone(const std::filesystem::path& path, float hertz, float level)
    {
        std::vector<float> samples(48000);
        for (size_t i = 0; i < samples.size(); ++i)
            samples[i] = level * std::sin(2.0f * 3.14159265f * hertz * static_cast<float>(i) / 48000.0f);
        std::string error;
        Expect(NoxAudio::WriteAudioFile(path, samples, 1, 48000, error), "audio: a test tone is written " + error);
    }

    AssetHandle Handle(const char* path) { return AssetManager::ResolvePath(path, AssetType::AudioClip); }

    // Frames of the game with their sound; the last `measured` of them are listened to.
    Heard Run(Scene& scene, int frames, int measured = 10)
    {
        constexpr uint32_t blocks = 3; // (16 ms)
        std::vector<float> out(blocks * NoxAudio::AudioEngine::BlockFrames * 2);
        double left = 0.0, right = 0.0;
        for (int frame = 0; frame < frames; ++frame)
        {
            scene.OnUpdateRuntime(Timestep(1.0f / 60.0f));
            AudioEngine::Update(1.0f / 60.0f);
            NoxAudio::AudioEngine::RenderOffline(out.data(), blocks);
            if (frame >= frames - measured)
                for (size_t i = 0; i < out.size(); i += 2)
                {
                    left += out[i] * out[i];
                    right += out[i + 1] * out[i + 1];
                }
        }
        const double count = static_cast<double>(measured) * out.size() / 2;
        return { static_cast<float>(std::sqrt(left / count)), static_cast<float>(std::sqrt(right / count)) };
    }

    void AddCamera(Scene& scene)
    {
        Entity camera = scene.CreateEntity("Camera");
        camera.AddComponent<CameraComponent>().Primary = true;
    }

    // The sounds, loaded here and now (in a game they load on the job system and EditorAssetManager::Update brings them in, which needs
    // the application).
    bool Load(std::initializer_list<const char*> paths)
    {
        bool ready = true;
        for (const char* path : paths)
            ready &= AssetManager::GetAsset<Asset>(Handle(path)) != nullptr;
        return ready;
    }

    AudioPlayDesc Loop()
    {
        AudioPlayDesc desc;
        desc.Loop = true;
        return desc;
    }

    void Sounds(Scene& scene)
    {
        const AssetHandle tone = Handle("Audio/Tone.wav");
        Expect(Run(scene, 12).Both() < 1e-5f, "audio: silence before a sound");
        const uint64_t id = scene.PlayGameSound(tone, Loop());
        const float full = Run(scene, 20).Both();
        Expect(id != 0 && scene.FindGameSound(id) && full > 0.05f, "audio: a sound with a handle is heard");
        scene.SetGameSoundVolume(id, 0.25f, 0.0f);
        const float quarter = Run(scene, 20).Both();
        Expect(std::abs(quarter / full - 0.25f) < 0.01f && std::abs(scene.GetGameSoundVolume(id) - 0.25f) < 1e-3f,
               std::format("audio: its volume at 0.25 is heard as {:.3f}", quarter / full));
        scene.SetGameSoundPitch(id, 1.5f);
        Expect(scene.GetGameSoundPitch(id) == 1.5f, "audio: its pitch reads back");
        scene.SetGameSoundPaused(id, true);
        Run(scene, 5);
        const float held = scene.GetGameSoundTime(id);
        Expect(Run(scene, 12).Both() < 1e-5f && scene.GetGameSoundTime(id) == held && scene.FindGameSound(id), "audio: paused it is silent and keeps its place");
        scene.SetGameSoundPaused(id, false);
        Expect(Run(scene, 20).Both() > 0.01f, "audio: and goes on");
        scene.StopGameSound(id, 0.0f);
        Expect(!scene.FindGameSound(id) && Run(scene, 20).Both() < 1e-5f, "audio: stopped it is gone");
        scene.StopGameSound(id, 0.0f);
        scene.SetGameSoundVolume(id, 1.0f, 0.0f);
        const uint64_t next = scene.PlayGameSound(tone, AudioPlayDesc{});
        Expect(next > id && !scene.FindGameSound(id), "audio: a new sound has a new id, the old handle finds nothing");
        Run(scene, 80);
        Expect(!scene.FindGameSound(next) && scene.GetGameSoundTime(next) == 0.0f, "audio: one that has ended finds nothing");
        Expect(scene.PlayGameSound(12345, AudioPlayDesc{}) == 0 && scene.PlayGameSound(0, AudioPlayDesc{}) == 0, "audio: no such sound, no handle");

        scene.PlayGameSound(tone, Loop());
        scene.SetPaused(true);
        Run(scene, 10);
        Expect(Run(scene, 12).Both() < 1e-5f, "audio: a paused scene is silent");
        scene.SetPaused(false);
        Expect(Run(scene, 20).Both() > 0.05f, "audio: and heard again");
        scene.StopAllGameSounds(0.0f);
        Run(scene, 10);
    }

    // The camera stands at the origin and looks along -Z: +X is right. (A 440 Hz tone goes round a head: 4 to 5 dB between the ears,
    // not more, and the measured head of the HRTF is not quite the same on both sides.)
    void Places(Scene& scene)
    {
        const double meter = WorldUnits::PerMeter();
        const auto at = [&](double x, double y, double z)
        {
            AudioPlayDesc desc = Loop();
            desc.Spatial = true;
            desc.Position = glm::dvec3(x, y, z) * meter;
            const uint64_t id = scene.PlayGameSound(Handle("Audio/Tone.wav"), desc);
            const Heard heard = Run(scene, 60);
            scene.StopGameSound(id, 0.0f);
            Run(scene, 20);
            return heard;
        };
        const Heard left = at(-4, 0, -1), right = at(4, 0, -1), ahead = at(0, 0, -4), far = at(0, 0, -20), gone = at(0, 0, -80);
        const auto text = [](const Heard& h) { return std::format("{:.4f} / {:.4f}", h.Left, h.Right); };
        Expect(left.Left > left.Right * 1.5f, "audio: 4 m to the left is louder on the left: " + text(left));
        Expect(right.Right > right.Left * 1.5f, "audio: 4 m to the right is louder on the right: " + text(right));
        Expect(std::abs(left.Left / right.Right - 1.0f) < 0.15f, "audio: and the two mirror each other");
        Expect(std::abs(ahead.Left / ahead.Right - 1.0f) < 0.05f && ahead.Left > 0.001f, "audio: ahead is in the middle: " + text(ahead));
        Expect(far.Both() < ahead.Both() * 0.35f && far.Both() > 0.0f, "audio: 20 m away is a fifth of 4 m or less: " + text(far));
        Expect(gone.Both() < 1e-5f, "audio: beyond its Max Distance (50 m) it is silent: " + text(gone));

        AudioPlayDesc desc = Loop();
        desc.Spatial = true;
        desc.Position = glm::dvec3(-4, 0, -1) * meter;
        const uint64_t moving = scene.PlayGameSound(Handle("Audio/Tone.wav"), desc);
        Run(scene, 30);
        scene.SetGameSoundPosition(moving, glm::dvec3(4, 0, -1) * meter);
        const Heard moved = Run(scene, 60);
        Expect(moved.Right > moved.Left * 1.5f, "audio: moved from the left to the right it is heard there: " + text(moved));
        scene.StopAllGameSounds(0.0f);
        Run(scene, 20);
    }

    void Music(Scene& scene)
    {
        const std::vector<GameMusic::Layer> night = GameMusic::Find("Audio/Night");
        Expect(night.size() == 3 && night[0].Name.empty() && night[1].Name == "boss" && night[2].Name == "combat", "music: a piece is found with its layers");
        Expect(GameMusic::Find("audio/night.flac").size() == 3, "music: with its extension, in any letter case");
        Expect(GameMusic::Find("Audio/Nothing").empty(), "music: no such piece");
        Expect(GameMusic::Find("Audio/Day").size() == 1, "music: a piece without layers");

        GameMusic::Play("Audio/Night", night, 0.0f, true);
        GameMusic::SetLayer("combat", 0.5f, 0.0f); // (before it has begun: kept)
        Expect(GameMusic::GetCurrent() == "Audio/Night" && GameMusic::GetLayer("combat") == 0.5f && GameMusic::GetLayer("boss") == 0.0f, "music: asked for, it counts as playing");
        const float two = Run(scene, 30).Both();
        GameMusic::SetLayer("combat", 0.0f, 0.0f);
        const float one = Run(scene, 30).Both();
        Expect(one > 0.05f && two > one * 1.05f, std::format("music: the layer is heard on top of the piece ({:.3f}, alone {:.3f})", two, one));
        const float before = GameMusic::GetTime();
        GameMusic::Play("Audio/Night", night, 0.0f, true);
        Run(scene, 5);
        Expect(GameMusic::GetTime() != 0.0f && std::fmod(GameMusic::GetTime() - before + 1.0f, 1.0f) < 0.2f, "music: played again it goes on where it is");
        GameMusic::SetVolume(0.5f, 0.0f);
        const float half = Run(scene, 30).Both();
        Expect(std::abs(half / one - 0.5f) < 0.03f, std::format("music: its volume at 0.5 is heard as {:.3f}", half / one));
        GameMusic::SetVolume(1.0f, 0.0f);
        GameMusic::Play("Audio/Day", GameMusic::Find("Audio/Day"), 0.3f, true);
        Run(scene, 40);
        Expect(GameMusic::GetCurrent() == "Audio/Day" && AudioEngine::GetStats().Voices == 1 && Run(scene, 10).Both() > 0.05f, "music: another piece takes over, the first ends");
        GameMusic::Stop(0.0f);
        Run(scene, 10);
        Expect(!GameMusic::IsPlaying() && Run(scene, 12).Both() < 1e-5f, "music: stopped");
    }

    // What NoxRuntime does when it changes scenes: the old one stops, the new one starts.
    void SceneChange(Scene& first, Scene& second)
    {
        GameMusic::Play("Audio/Day", GameMusic::Find("Audio/Day"), 0.0f, true);
        const uint64_t loop = first.PlayGameSound(Handle("Audio/Tone.wav"), Loop());
        AudioPlayDesc quiet = Loop();
        quiet.Position = { 10, 0, 0 };
        quiet.Spatial = true;
        first.PlayGameSound(Handle("Audio/Other.wav"), quiet);
        Run(first, 30);
        const uint32_t before = AudioEngine::GetStats().Voices;
        const float time = GameMusic::GetTime();
        first.OnRuntimeStop();
        second.OnRuntimeStart();
        Run(second, 6, 1);
        const float after = GameMusic::GetTime();
        const Heard heard = Run(second, 30);
        Expect(before == 3 && AudioEngine::GetStats().Voices == 1, std::format("scene change: {} sounds before, {} after: the music", before, AudioEngine::GetStats().Voices));
        Expect(GameMusic::GetCurrent() == "Audio/Day" && std::fmod(after - time + 1.0f, 1.0f) < 0.25f && heard.Both() > 0.05f, "scene change: the music goes on where it was");
        Expect(!first.FindGameSound(loop) && !second.FindGameSound(loop), "scene change: a handle of the scene before finds nothing");
        const uint64_t next = second.PlayGameSound(Handle("Audio/Tone.wav"), Loop());
        Run(second, 10);
        Expect(second.FindGameSound(next) != nullptr && AudioEngine::GetStats().Voices == 2, "scene change: the new scene plays sounds");
        for (int i = 0; i < 40; ++i) // (back and forth: nothing is left behind)
        {
            Scene& from = i % 2 ? first : second;
            Scene& to = i % 2 ? second : first;
            from.OnRuntimeStop();
            to.OnRuntimeStart();
            for (int s = 0; s < 6; ++s)
                to.PlayGameSound(Handle("Audio/Tone.wav"), Loop());
            Run(to, 4, 1);
        }
        const uint32_t playing = AudioEngine::GetStats().Voices;
        second.OnRuntimeStop();
        GameMusic::EndPlay();
        std::vector<float> rest(64 * NoxAudio::AudioEngine::BlockFrames * 2);
        NoxAudio::AudioEngine::RenderOffline(rest.data(), 64);
        AudioEngine::Update(0.1f);
        Expect(playing == 7 && AudioEngine::GetStats().Voices == 0, std::format("40 scene changes: {} sounds, {} after the end of Play", playing, AudioEngine::GetStats().Voices));
        Expect(!GameMusic::IsPlaying() && GameMusic::GetVolume() == 1.0f && !GameMusic::IsPaused(), "the end of Play: the music as a new Play begins with it");
    }

    std::string Text(const std::set<std::string>& names)
    {
        std::string text;
        for (const std::string& name : names)
            text += " " + name;
        return text;
    }

    void Packaging(const std::filesystem::path& root)
    {
        const std::filesystem::path script = root / "Script.cs";
        const auto takes = [&](const std::string& code)
        {
            std::ofstream(script, std::ios::binary | std::ios::trunc) << code;
            std::set<std::string> names;
            const auto manager = Project::GetActive()->GetEditorAssetManager();
            for (const AssetHandle handle : manager->CollectDependencies({}, { script }))
                names.insert(manager->GetMetadata(handle).FilePath.filename().string());
            return names;
        };
        using Names = std::set<std::string>;
        const Names night{ "Night.flac", "Night.combat.flac", "Night.boss.flac" };
        const Names all{ "Night.flac", "Night.combat.flac", "Night.boss.flac", "Day.flac", "Tone.wav", "Other.wav" };
        const auto expect = [&](const std::string& code, const Names& wanted, const std::string& what)
        {
            const Names taken = takes(code);
            Expect(taken == wanted, what + (taken == wanted ? "" : ": took" + Text(taken)));
        };
        expect("Music.Play(\"Audio/Night\");", night, "package: a piece of music brings its layers");
        expect("Music.Play(\"Audio/Night.flac\");", night, "package: also when named with its extension");
        expect("Audio.Play(\"Audio/Tone\");", Names{ "Tone.wav" }, "package: a sound named whole is that one");
        expect("Audio.Play($\"Audio/{name}.wav\");", all, "package: a path put together ($\"Audio/{name}\") takes the folder");
        expect("Audio.Play(\"Audio/\" + name);", all, "package: \"Audio/\" + name too");
        expect("Log.Info(\"a \\\" b\"); Audio.Play(\"Audio/Ni\" + rest);", night, "package: \"Audio/Ni\" + rest takes what begins so");
        Expect(takes("Log.Info($\"{hp}/{max} HP\"); Log.Info(\"and/or\");").empty(), "package: other text takes nothing");

        // Two meshes of one model: the one that is named brings the other along, marked as named by nothing.
        const auto manager = Project::GetActive()->GetEditorAssetManager();
        std::filesystem::create_directories(root / "Assets/Models/Crate"); // (an entry without its files is dropped when the registry is read)
        for (const char* file : { "Crate.glb", "Crate/Box.nsmesh", "Crate/Lid.nsmesh" })
            std::ofstream(root / "Assets/Models" / file) << "x";
        std::ofstream(root / "Assets/AssetRegistry.nxr", std::ios::binary | std::ios::trunc)
            << "AssetRegistry:\n"
               "  - Handle: 901\n    FilePath: Models/Crate/Box.nsmesh\n    SourceFilePath: Models/Crate.glb\n    Type: AssetType::StaticMesh\n"
               "  - Handle: 902\n    FilePath: Models/Crate/Lid.nsmesh\n    SourceFilePath: Models/Crate.glb\n    Type: AssetType::StaticMesh\n";
        Expect(manager->DeserializeAssetRegistry(), "package: a registry with two meshes of one model is read");
        std::unordered_set<AssetHandle> unnamed;
        std::ofstream(script, std::ios::binary | std::ios::trunc) << "Load(\"Models/Crate/Box.nsmesh\");";
        Expect(manager->CollectDependencies({}, { script }, &unnamed).size() == 2 && unnamed.size() == 1 && unnamed.contains(AssetHandle(902)),
               "package: a model's other mesh comes along, known as named by nothing");
        std::ofstream(script, std::ios::binary | std::ios::trunc) << "Load(\"Models/Crate/Box.nsmesh\"); Load(\"Models/Crate/Lid.nsmesh\");";
        Expect(manager->CollectDependencies({}, { script }, &unnamed).size() == 2 && unnamed.empty(), "package: both named, none is");
    }

    void All()
    {
        const NoxTasks::JobSystem jobs;
        std::error_code error;
        const std::filesystem::path root = std::filesystem::temp_directory_path(error) / "NoxAudioEngineTest";
        std::filesystem::remove_all(root, error);
        std::filesystem::create_directories(root / "Assets" / "Audio", error);
        WriteTone(root / "Assets/Audio/Tone.wav", 440.0f, 0.4f);
        WriteTone(root / "Assets/Audio/Other.wav", 330.0f, 0.4f);
        WriteTone(root / "Assets/Audio/Day.flac", 200.0f, 0.3f);
        WriteTone(root / "Assets/Audio/Night.flac", 220.0f, 0.3f);
        WriteTone(root / "Assets/Audio/Night.combat.flac", 550.0f, 0.3f);
        WriteTone(root / "Assets/Audio/Night.boss.flac", 660.0f, 0.3f);
        std::ofstream(root / "AudioTest.nproj") << "Project:\n  Name: AudioTest\n  FormatVersion: 1\n  AssetDirectory: Assets\n  AssetRegistryPath: AssetRegistry.nxr\n"
                                                   "  ScriptsDirectory: Scripts\n  ScriptModulePath: Binaries/Scripts/AudioTest.dll\n  StartScene: 0\n  WorldUnitsPerMeter: 100\n";
        const float unitsBefore = static_cast<float>(WorldUnits::PerMeter());
        Expect(Project::Load(root / "AudioTest.nproj") != nullptr, "audio: the test project loads");
        if (!Project::GetActive())
            return;
        AudioEngine::Init(false); // (the engine's hooks) ...
        AudioEngine::Shutdown();
        NoxAudio::AudioEngine::InitOffline(48000); // ... and the mixer on this thread
        AudioMixer::Init();
        {
            Scene first, second;
            AddCamera(first);
            AddCamera(second);
            first.OnRuntimeStart();
            Expect(Load({ "Audio/Tone.wav", "Audio/Other.wav", "Audio/Night.flac", "Audio/Night.combat.flac", "Audio/Night.boss.flac", "Audio/Day.flac" }),
                   "audio: the sounds load");
            Sounds(first);
            Places(first);
            Music(first);
            SceneChange(first, second);
        }
        Packaging(root);
        AudioMixer::Shutdown();
        AudioEngine::Shutdown();
        Project::CloseActive();
        WorldUnits::SetPerMeter(unitsBefore);
        std::filesystem::remove_all(root, error);
    }
}

static void TestAudio()
{
    SECTION("Game audio");
    AudioTest::All();
}
