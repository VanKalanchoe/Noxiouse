using System.Runtime.InteropServices;
using NativeString = Nox.InternalCalls.NativeString;

namespace Nox;

// ScriptBindingsAudio.cpp.
internal static unsafe class InternalCallsAudio
{
    // SoundParams as the engine reads it (NativeSoundParams in ScriptBindingsAudio.cpp: the same fields in the same order).
    [StructLayout(LayoutKind.Sequential)]
    internal struct NativeSoundParams
    {
        internal double X, Y, Z;
        internal float Volume, Pitch, VolumeRandom, PitchRandom;
        internal float FadeIn, Delay, StartTime, Priority;
        internal float MinDistance, MaxDistance, MinGap;
        internal int MaxInstances;
        internal uint Spatial, Loop;
    }

#pragma warning disable CS0649 // Assigned by Coral when the assembly is loaded.
    private static delegate*<NativeString, NativeString, NativeSoundParams*, ulong> Sound_Play;
    private static delegate*<NativeString, void> Sound_Preload;
    private static delegate*<float, void> Sound_StopAll;
    private static delegate*<ulong, float, void> Sound_Stop;
    private static delegate*<ulong, uint> Sound_IsPlaying;
    private static delegate*<ulong, int, float> Sound_Get;
    private static delegate*<ulong, int, float, float, void> Sound_Set;
    private static delegate*<ulong, double, double, double, void> Sound_SetPosition;
    private static delegate*<NativeString, float, uint, uint> Music_Play;
    private static delegate*<float, void> Music_Stop;
    private static delegate*<NativeString, float, float, void> Music_SetLayer;
    private static delegate*<NativeString, float> Music_GetLayer;
    private static delegate*<int, float> Music_Get;
    private static delegate*<int, float, float, void> Music_Set;
    private static delegate*<byte*, int, int> Music_GetCurrent;
#pragma warning restore CS0649

    internal static ulong PlaySound(string path, string bus, in NativeSoundParams parameters)
    {
        using NativeString nativePath = new(path);
        using NativeString nativeBus = new(bus);
        fixed (NativeSoundParams* native = &parameters)
            return Sound_Play(nativePath, nativeBus, native);
    }

    internal static void PreloadSound(string path)
    {
        using NativeString nativePath = new(path);
        Sound_Preload(nativePath);
    }

    internal static void StopAllSounds(float fadeOut) => Sound_StopAll(fadeOut);
    internal static void StopSound(ulong sound, float fadeOut) => Sound_Stop(sound, fadeOut);
    internal static bool IsSoundPlaying(ulong sound) => Sound_IsPlaying(sound) != 0;

    // what: 0 volume, 1 pitch, 2 paused, 3 time (read only)
    internal static float GetSound(ulong sound, int what) => Sound_Get(sound, what);
    internal static void SetSound(ulong sound, int what, float value, float seconds = 0.0f) => Sound_Set(sound, what, value, seconds);
    internal static void SetSoundPosition(ulong sound, Vector3d position) => Sound_SetPosition(sound, position.X, position.Y, position.Z);

    internal static bool PlayMusic(string path, float fadeSeconds, bool loop)
    {
        using NativeString nativePath = new(path);
        return Music_Play(nativePath, fadeSeconds, loop ? 1u : 0u) != 0;
    }

    internal static void StopMusic(float fadeSeconds) => Music_Stop(fadeSeconds);

    internal static void SetMusicLayer(string name, float volume, float seconds)
    {
        using NativeString nativeName = new(name);
        Music_SetLayer(nativeName, volume, seconds);
    }

    internal static float GetMusicLayer(string name)
    {
        using NativeString nativeName = new(name);
        return Music_GetLayer(nativeName);
    }

    // what: 0 volume, 1 paused, 2 time (read only)
    internal static float GetMusic(int what) => Music_Get(what);
    internal static void SetMusic(int what, float value, float seconds = 0.0f) => Music_Set(what, value, seconds);

    internal static string GetCurrentMusic()
    {
        byte[] buffer = new byte[260];
        fixed (byte* bytes = buffer)
        {
            int length = Music_GetCurrent(bytes, buffer.Length);
            return System.Text.Encoding.UTF8.GetString(buffer, 0, System.Math.Min(length, buffer.Length));
        }
    }
}
