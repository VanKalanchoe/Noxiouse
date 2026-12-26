namespace Nox;

/// <summary>The engine's clock as scripts see it.</summary>
public static class Time
{
    /// <summary>Seconds between two OnFixedUpdate calls (60 per second).</summary>
    public const float FixedDeltaTime = 1.0f / 60.0f;

    /// <summary>
    /// How fast the world runs: 1 normal, 0.2 slow motion, 0 stands still (physics, animations, particles and every script's deltaTime).
    /// OnUpdate is still called at 0, and the UI documents go on in real time: a pause menu or a frozen moment on a heavy hit. Counts from the
    /// next frame; at most 100. 1 again when Play starts. A networked game always runs at 1: setting it does nothing there.
    /// </summary>
    public static float Scale
    {
        get => InternalCallsGame.GetTimeScale();
        set => InternalCallsGame.SetTimeScale(value);
    }

    /// <summary>
    /// This frame's seconds of the world (what OnUpdate gets). A frame that took long (a hitch) counts a tenth of a second at most, and the first
    /// frame of Play one tick: loading is not the game's time. (Not in a networked game: its time is the session's.)
    /// </summary>
    public static float DeltaTime => InternalCallsGame.GetClock().DeltaTime;
    /// <summary>This frame's real seconds, whatever <see cref="Scale"/> is: for menus, and for what must end a time stop.</summary>
    public static float UnscaledDeltaTime => InternalCallsGame.GetClock().UnscaledDeltaTime;
    /// <summary>Seconds of the world since Play began.</summary>
    public static double Elapsed => InternalCallsGame.GetClock().Elapsed;
    /// <summary>Real seconds since Play began (not counting while the editor had it paused).</summary>
    public static double UnscaledElapsed => InternalCallsGame.GetClock().UnscaledElapsed;
    /// <summary>Frames since Play began.</summary>
    public static long FrameCount => InternalCallsGame.GetClock().Frame;
}
