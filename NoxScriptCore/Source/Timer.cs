namespace Nox;

/// <summary>
/// Calls something later: <c>Timer.After(2.0f, Explode);</c> or again and again: <c>var spawn = Timer.Every(0.5f, SpawnEnemy); ... spawn.Cancel();</c>
/// In the game's time (<see cref="Time.Scale"/>), before the scripts' OnUpdate; gone when Play stops. (A C# project with implicit usings
/// also sees System.Threading.Timer: its .csproj has <c>&lt;Using Include="Nox.Timer" Alias="Timer" /&gt;</c>.)
/// </summary>
public static class Timer
{
    static readonly List<TimerHandle> s_Active = new();
    static bool s_Updating;

    /// <summary>Once, after this many seconds.</summary>
    public static TimerHandle After(float seconds, Action action) => Start(new TimerHandle(seconds, action, false));

    /// <summary>Every so many seconds, the first time after one of them, until it is cancelled. Below the frame's time: several times a frame.</summary>
    public static TimerHandle Every(float seconds, Action action) => Start(new TimerHandle(seconds, action, true));

    static TimerHandle Start(TimerHandle timer)
    {
        s_Active.Add(timer);
        return timer;
    }

    internal static int ActiveCount => s_Active.Count;

    internal static void UpdateAll(float scaled, float unscaled)
    {
        if (s_Updating || s_Active.Count == 0)
            return;
        s_Updating = true;
        int count = s_Active.Count; // what an action starts counts from the next update
        for (int i = 0; i < count && i < s_Active.Count; ++i)
            s_Active[i].Advance(scaled, unscaled);
        int kept = 0;
        for (int i = 0; i < s_Active.Count; ++i)
            if (s_Active[i].IsActive)
                s_Active[kept++] = s_Active[i];
        s_Active.RemoveRange(kept, s_Active.Count - kept);
        s_Updating = false;
    }

    internal static void Clear()
    {
        foreach (TimerHandle timer in s_Active)
            timer.Cancel();
        s_Active.Clear();
    }
}

/// <summary>A timer of <see cref="Timer"/>.</summary>
public sealed class TimerHandle
{
    readonly Action m_Action;
    readonly bool m_Repeats;
    readonly float m_Interval;
    float m_Left;
    bool m_Unscaled;
    bool m_Bound;
    Entity m_Entity;

    internal TimerHandle(float seconds, Action action, bool repeats)
    {
        m_Interval = MathF.Max(seconds, 0.0f);
        m_Left = m_Interval;
        m_Action = action;
        m_Repeats = repeats;
        IsActive = true;
    }

    /// <summary>Still going to call.</summary>
    public bool IsActive { get; private set; }
    public bool Paused { get; set; }
    /// <summary>Seconds until the next call.</summary>
    public float Remaining => IsActive ? MathF.Max(m_Left, 0.0f) : 0.0f;

    public void Cancel() => IsActive = false;
    /// <summary>In real time, whatever <see cref="Time.Scale"/> is.</summary>
    public TimerHandle SetUnscaled(bool unscaled = true) { m_Unscaled = unscaled; return this; }
    /// <summary>Cancelled when this entity is destroyed (<c>Bind(Self)</c>).</summary>
    public TimerHandle Bind(Entity entity) { m_Entity = entity; m_Bound = true; return this; }

    internal void Advance(float scaled, float unscaled)
    {
        float seconds = m_Unscaled ? unscaled : scaled;
        if (!IsActive || Paused || seconds <= 0.0f)
            return;
        m_Left -= seconds;
        while (IsActive && m_Left <= 0.0f)
        {
            if (m_Bound && !InternalCallsEntity.Exists(m_Entity.ID))
            {
                IsActive = false;
                return;
            }
            if (!m_Repeats)
                IsActive = false;
            else
                m_Left += m_Interval;
            try
            {
                m_Action();
            }
            catch (Exception exception)
            {
                IsActive = false;
                Log.Info($"[Timer] its action threw, the timer ends: {exception}");
            }
            if (m_Interval <= 0.0f) // Every(0): once a frame
                break;
        }
    }
}

/// <summary>The engine's side of <see cref="Timer"/> and <see cref="Tween"/> (DotNetBackend::TickScriptTime).</summary>
internal static class ScriptClock
{
    // Before the scripts' OnUpdate.
    internal static void Tick(float scaled, float unscaled)
    {
        Timer.UpdateAll(scaled, unscaled);
        Tween.UpdateAll(scaled, unscaled, false);
    }

    // After it.
    internal static void ShowNew() => Tween.UpdateAll(0.0f, 0.0f, true);

    // Play starts and stops.
    internal static void Clear()
    {
        Tween.Clear();
        Timer.Clear();
    }
}
