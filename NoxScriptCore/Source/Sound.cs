namespace Nox;

/// <summary>
/// How <see cref="Audio.Play(string, in SoundParams)"/> plays a sound. Set what differs from the defaults:
/// <c>new SoundParams { Volume = 0.8f, PitchRandom = 0.06f }</c>.
/// </summary>
public struct SoundParams
{
    private bool m_Set; // (default(SoundParams) means the defaults, not silence)

    public SoundParams() => m_Set = true;

    /// <summary>Linear volume: 1 as the file is, 0.5 is 6 dB quieter.</summary>
    public float Volume = 1.0f;
    /// <summary>Playback rate: 2 is an octave up and twice as fast, 0.5 an octave down.</summary>
    public float Pitch = 1.0f;
    /// <summary>A different pitch each time: 0.06 is up to 6 % (a semitone) up or down. Keeps a sound that repeats from tiring.</summary>
    public float PitchRandom;
    /// <summary>A different volume each time: 0.1 is up to 10 % louder or quieter.</summary>
    public float VolumeRandom;
    /// <summary>The mixer bus it plays on, by name. The default is <c>"SFX"</c>; menus use <c>"UI"</c>, which goes on while the game is paused.</summary>
    public string Bus = "SFX";
    /// <summary>Starts over at its end until it is stopped.</summary>
    public bool Loop;
    /// <summary>Where it is in the world (panned, and quieter with distance); null: heard as it is.</summary>
    public Vector3d? Position;
    /// <summary>With a Position: the distance up to which it is at full volume, in meters.</summary>
    public float MinDistance = 1.0f;
    /// <summary>With a Position: the distance at which it is silent, in meters.</summary>
    public float MaxDistance = 50.0f;
    /// <summary>Seconds it takes to reach its volume.</summary>
    public float FadeIn;
    /// <summary>Seconds until it starts, exact to the sample: three sounds with 0, 0.1 and 0.2 play as a rhythm.</summary>
    public float Delay;
    /// <summary>Seconds into the file to start at.</summary>
    public float StartTime;
    /// <summary>
    /// 0..100: when more sounds play than the mixer takes, the quieter and less important ones give way. -1: what the sound's Sound
    /// Settings say (1 unless changed).
    /// </summary>
    public float Priority = -1.0f;
    /// <summary>
    /// How many of this sound play at once; the oldest stops for a new one. 0: no limit; -1: what its Sound Settings say, and 8 when
    /// they set no limit.
    /// </summary>
    public int MaxInstances = -1;
    /// <summary>
    /// Seconds between two starts of this sound; one that comes sooner is left out (thirty hits in one frame are one hit, not one
    /// thirty times as loud). -1: what its Sound Settings say, and 0.03 when they set none.
    /// </summary>
    public float MinGap = -1.0f;

    internal readonly SoundParams OrDefaults => m_Set ? this : new SoundParams();
}

/// <summary>
/// A sound started by <see cref="Audio.Play(string, in SoundParams)"/>. Safe to keep: once the sound has ended (or Play has stopped),
/// everything here does nothing and <see cref="IsPlaying"/> is false. <c>default</c> is no sound.
/// </summary>
public readonly struct SoundHandle : System.IEquatable<SoundHandle>
{
    private readonly ulong m_Id;

    internal SoundHandle(ulong id) => m_Id = id;

    /// <summary>It plays, waits for its Delay or is being loaded; also while paused. False once stopped, during its fade out too.</summary>
    public bool IsPlaying => m_Id != 0 && InternalCallsAudio.IsSoundPlaying(m_Id);

    /// <summary>Stops it, fading out over <paramref name="fadeOut"/> seconds (a few milliseconds at least, so it never clicks).</summary>
    public void Stop(float fadeOut = 0.0f)
    {
        if (m_Id != 0)
            InternalCallsAudio.StopSound(m_Id, fadeOut);
    }

    /// <summary>Linear volume, changed without a click. During <see cref="FadeTo"/> it reads where the fade is.</summary>
    public float Volume
    {
        get => Get(0);
        set => Set(0, value);
    }

    /// <summary>Playback rate: 1 as the file is.</summary>
    public float Pitch
    {
        get => Get(1);
        set => Set(1, value);
    }

    /// <summary>Holds it where it is.</summary>
    public bool Paused
    {
        get => Get(2) != 0.0f;
        set => Set(2, value ? 1.0f : 0.0f);
    }

    /// <summary>Seconds into its file.</summary>
    public float Time => Get(3);

    /// <summary>Goes to a volume evenly over a time. It keeps playing at 0; use <see cref="Stop"/> to fade out and end.</summary>
    public void FadeTo(float volume, float seconds) => Set(0, volume, seconds);

    /// <summary>Moves a sound that was started with a <see cref="SoundParams.Position"/>.</summary>
    public void SetPosition(Vector3d position)
    {
        if (m_Id != 0)
            InternalCallsAudio.SetSoundPosition(m_Id, position);
    }

    private float Get(int what) => m_Id != 0 ? InternalCallsAudio.GetSound(m_Id, what) : 0.0f;

    private void Set(int what, float value, float seconds = 0.0f)
    {
        if (m_Id != 0)
            InternalCallsAudio.SetSound(m_Id, what, value, seconds);
    }

    public bool Equals(SoundHandle other) => m_Id == other.m_Id;
    public override bool Equals(object? obj) => obj is SoundHandle other && Equals(other);
    public override int GetHashCode() => m_Id.GetHashCode();
    public static bool operator ==(SoundHandle a, SoundHandle b) => a.m_Id == b.m_Id;
    public static bool operator !=(SoundHandle a, SoundHandle b) => a.m_Id != b.m_Id;
}

/// <summary>
/// The game's music: one piece at a time on the <c>"Music"</c> bus. A new piece cross-fades with the one that plays, the loudness
/// staying the same. The music goes on when the scene changes and ends when Play stops.
///
/// A piece can have layers that play in step with it: <c>Music/Night.flac</c> is the piece, <c>Music/Night.combat.flac</c> its layer
/// <c>"combat"</c>, a file of the same length. Layers start silent; <c>Music.SetLayer("combat", 1, 2)</c> brings one in over two seconds.
/// </summary>
public static class Music
{
    /// <summary>
    /// Plays a piece, its extension optional (<c>"Audio/Night"</c>). What plays now fades out while it fades in. When it is the piece
    /// that plays already, it goes on as it is. False when there is no such file (the console says what was looked for).
    /// </summary>
    public static bool Play(string path, float fadeSeconds = 1.0f, bool loop = true) => InternalCallsAudio.PlayMusic(path, fadeSeconds, loop);

    /// <summary><see cref="Play"/> with the time first in mind: fades from the piece that plays to another over <paramref name="seconds"/>.</summary>
    public static bool CrossfadeTo(string path, float seconds) => InternalCallsAudio.PlayMusic(path, seconds, true);

    /// <summary>Fades the music out and ends it.</summary>
    public static void Stop(float fadeSeconds = 1.0f) => InternalCallsAudio.StopMusic(fadeSeconds);

    /// <summary>Linear volume of the music as the game wants it (quieter in a menu); the player's own setting is <c>Audio.SetBusVolume("Music", ...)</c>.</summary>
    public static float Volume
    {
        get => InternalCallsAudio.GetMusic(0);
        set => InternalCallsAudio.SetMusic(0, value);
    }

    /// <summary>Goes to a <see cref="Volume"/> evenly over a time.</summary>
    public static void FadeVolume(float volume, float seconds) => InternalCallsAudio.SetMusic(0, volume, seconds);

    /// <summary>Holds the music where it is.</summary>
    public static bool Paused
    {
        get => InternalCallsAudio.GetMusic(1) != 0.0f;
        set => InternalCallsAudio.SetMusic(1, value ? 1.0f : 0.0f);
    }

    /// <summary>The path given to <see cref="Play"/> of the piece that plays, <c>""</c> when none does.</summary>
    public static string Current => InternalCallsAudio.GetCurrentMusic();

    public static bool IsPlaying => Current.Length > 0;

    /// <summary>Seconds into the piece.</summary>
    public static float Time => InternalCallsAudio.GetMusic(2);

    /// <summary>
    /// A layer's volume over a time (<c>""</c> is the piece itself). Kept while the piece is still loading; a new piece starts with
    /// its layers silent.
    /// </summary>
    public static void SetLayer(string name, float volume, float seconds = 1.0f) => InternalCallsAudio.SetMusicLayer(name, volume, seconds);

    /// <summary>The volume the layer was last given.</summary>
    public static float GetLayer(string name) => InternalCallsAudio.GetMusicLayer(name);
}
