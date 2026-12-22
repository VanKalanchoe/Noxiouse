using P = Nox.InternalCalls2D.Property2D;

namespace Nox;

/// <summary>How a tween gets from start to end: In starts slowly, Out ends slowly, InOut both. Back overshoots, Elastic springs, Bounce bounces.</summary>
public enum Ease
{
    Linear = 0,
    InSine, OutSine, InOutSine,
    InQuad, OutQuad, InOutQuad,
    InCubic, OutCubic, InOutCubic,
    InQuart, OutQuart, InOutQuart,
    InQuint, OutQuint, InOutQuint,
    InExpo, OutExpo, InOutExpo,
    InCirc, OutCirc, InOutCirc,
    InBack, OutBack, InOutBack,
    InElastic, OutElastic, InOutElastic,
    InBounce, OutBounce, InOutBounce
}

/// <summary>
/// A value moved over time (Godot's Tween): <c>Tween.Move(door, new Vector2(0, 32), 0.4f).SetEase(Ease.OutBack);</c>
/// It starts by itself, runs before the scripts' OnUpdate, in the game's time (<see cref="Time.Scale"/>; <see cref="SetUnscaled"/> for
/// menus), and is gone when Play stops. A tween of an entity ends with the entity; for one made with <see cref="To(float,float,float,Action{float})"/>
/// say whose it is with <see cref="Bind"/>.
/// <para>
/// Several after each other: <c>Tween.Sequence().Then(a).With(b).Wait(0.5f).Call(() => ...).SetLoops(-1);</c> -- With runs beside the step
/// before it. Callbacks may start and kill tweens.
/// </para>
/// </summary>
public sealed class Tween
{
    enum Kind { Float, Vector, Tint, Move, Scale, Rotate, Fade, EntityTint, Wait, Call, Sequence }
    enum Stage : byte { Alive, Done, Killed }

    readonly Kind m_Kind;
    Stage m_Stage;
    bool m_Started;      // its first update has been
    bool m_Running;      // within a loop
    bool m_Captured;     // the start value is known
    bool m_FromGiven;
    bool m_PingPong;
    bool m_Unscaled;
    bool m_Bound;
    bool m_Paused;
    bool m_StepStart;    // in a sequence: begins a step (else beside the one before)
    Ease m_Ease = Ease.Linear;
    float m_Duration;
    float m_Delay;
    float m_DelayLeft;
    float m_Time;
    int m_Loops = 1;
    int m_LoopsDone;
    Entity m_Entity;
    Tween? m_Parent;

    // Start and end: a float in R, a vector in R and G, a colour in all; Fade keeps the start alpha of the sprite, text, circle and line.
    Color m_From, m_To;
    Func<float>? m_GetFloat;
    Func<Vector2>? m_GetVector;
    Func<Color>? m_GetColor;
    Action<float>? m_SetFloat;
    Action<Vector2>? m_SetVector;
    Action<Color>? m_SetColor;
    Action? m_Complete;
    Action? m_Call;

    List<Tween>? m_Steps;
    int m_Step;
    bool m_StepRunning;

    Tween(Kind kind, float seconds)
    {
        m_Kind = kind;
        m_Duration = MathF.Max(seconds, 0.0f);
    }

    // ---------------------------------------------------------------------------------------------------------------- making them

    /// <summary>From what <paramref name="get"/> returns when it starts.</summary>
    public static Tween To(Func<float> get, float to, float seconds, Action<float> set) =>
        Start(new Tween(Kind.Float, seconds) { m_GetFloat = get, m_To = new Color(to, 0, 0, 0), m_SetFloat = set });

    public static Tween To(float from, float to, float seconds, Action<float> set) =>
        Start(new Tween(Kind.Float, seconds) { m_From = new Color(from, 0, 0, 0), m_FromGiven = true, m_To = new Color(to, 0, 0, 0), m_SetFloat = set });

    public static Tween To(Func<Vector2> get, Vector2 to, float seconds, Action<Vector2> set) =>
        Start(new Tween(Kind.Vector, seconds) { m_GetVector = get, m_To = Pack(to), m_SetVector = set });

    public static Tween To(Vector2 from, Vector2 to, float seconds, Action<Vector2> set) =>
        Start(new Tween(Kind.Vector, seconds) { m_From = Pack(from), m_FromGiven = true, m_To = Pack(to), m_SetVector = set });

    public static Tween To(Func<Color> get, Color to, float seconds, Action<Color> set) =>
        Start(new Tween(Kind.Tint, seconds) { m_GetColor = get, m_To = to, m_SetColor = set });

    public static Tween To(Color from, Color to, float seconds, Action<Color> set) =>
        Start(new Tween(Kind.Tint, seconds) { m_From = from, m_FromGiven = true, m_To = to, m_SetColor = set });

    /// <summary>The entity's local position (under its parent) in x and y; z stays.</summary>
    public static Tween Move(Entity entity, Vector2 to, float seconds) => OnEntity(Kind.Move, entity, Pack(to), seconds);
    /// <summary>The entity's local scale in x and y.</summary>
    public static Tween Scale(Entity entity, Vector2 to, float seconds) => OnEntity(Kind.Scale, entity, Pack(to), seconds);
    /// <summary>The entity's local rotation around z in radians: 2 pi more than now is one turn.</summary>
    public static Tween Rotate(Entity entity, float toRadians, float seconds) => OnEntity(Kind.Rotate, entity, new Color(toRadians, 0, 0, 0), seconds);
    /// <summary>The alpha of what the entity shows: its sprite, text, circle and line. Not its children's.</summary>
    public static Tween Fade(Entity entity, float alpha, float seconds) => OnEntity(Kind.Fade, entity, new Color(alpha, alpha, alpha, alpha), seconds);
    /// <summary>The colour of the entity's sprite (or, without one, its text).</summary>
    public static Tween Tint(Entity entity, Color to, float seconds) => OnEntity(Kind.EntityTint, entity, to, seconds);

    /// <summary>Tweens after each other: <see cref="Then"/>, <see cref="With"/>, <see cref="Wait"/>, <see cref="Call"/>.</summary>
    public static Tween Sequence() => Start(new Tween(Kind.Sequence, 0.0f) { m_Steps = new List<Tween>() });

    static Tween OnEntity(Kind kind, Entity entity, Color to, float seconds) =>
        Start(new Tween(kind, seconds) { m_Entity = entity, m_Bound = true, m_To = to });

    static Color Pack(Vector2 value) => new(value.X, value.Y, 0.0f, 0.0f);
    static Vector2 Unpack(Color value) => new(value.R, value.G);

    // ---------------------------------------------------------------------------------------------------------------- settings

    public Tween SetEase(Ease ease) { m_Ease = ease; return this; }
    /// <summary>Seconds before it starts (once, not before every loop).</summary>
    public Tween SetDelay(float seconds) { m_Delay = MathF.Max(seconds, 0.0f); return this; }
    /// <summary>
    /// How often it runs; -1: until it is killed. A single tween starts each loop where the first one did, or goes there and back with
    /// <paramref name="pingPong"/>. A sequence runs its steps again, each from where things are then.
    /// </summary>
    public Tween SetLoops(int count, bool pingPong = false) { m_Loops = count < 0 ? -1 : Math.Max(count, 1); m_PingPong = pingPong; return this; }
    /// <summary>Runs in real time, whatever <see cref="Time.Scale"/> is. (A tween in a sequence follows the sequence.)</summary>
    public Tween SetUnscaled(bool unscaled = true) { m_Unscaled = unscaled; return this; }
    /// <summary>Ends without its OnComplete when this entity is destroyed (<c>Bind(Self)</c>).</summary>
    public Tween Bind(Entity entity) { m_Entity = m_Kind is >= Kind.Move and <= Kind.EntityTint ? m_Entity : entity; m_Bound = true; return this; }
    /// <summary>After the last loop; not when it is killed. Several are called in turn.</summary>
    public Tween OnComplete(Action action) { m_Complete += action; return this; }

    // ---------------------------------------------------------------------------------------------------------------- sequences

    /// <summary>The next step: starts when the step before has ended.</summary>
    public Tween Then(Tween tween) => Add(tween, true);
    /// <summary>Runs beside the step before; the step ends with the longest of them.</summary>
    public Tween With(Tween tween) => Add(tween, false);
    public Tween Wait(float seconds) => Add(new Tween(Kind.Wait, seconds), true);
    public Tween Call(Action action) => Add(new Tween(Kind.Call, 0.0f) { m_Call = action }, true);

    Tween Add(Tween tween, bool newStep)
    {
        if (m_Steps == null)
            throw new InvalidOperationException("Then, With, Wait and Call belong to a sequence: Tween.Sequence().Then(...)");
        if (tween == this || tween.m_Parent != null)
            throw new InvalidOperationException("This tween is part of a sequence already");
        if (tween.m_Started || tween.m_Loops < 0)
            throw new InvalidOperationException("A tween that runs already, or loops for ever, cannot be a step of a sequence (loop the sequence)");
        tween.m_Parent = this;
        tween.m_StepStart = newStep || m_Steps.Count == 0;
        m_Steps.Add(tween);
        return this;
    }

    // ---------------------------------------------------------------------------------------------------------------- while it runs

    /// <summary>Neither complete nor killed.</summary>
    public bool IsActive => m_Stage == Stage.Alive;
    public bool Paused { get => m_Paused; set => m_Paused = value; }

    /// <summary>Stops it where it is; no OnComplete. With <paramref name="complete"/> it goes to its end first and calls OnComplete.</summary>
    public void Kill(bool complete = false)
    {
        if (m_Stage != Stage.Alive)
            return;
        if (complete && (m_Steps == null || m_Loops > 0))
        {
            m_Paused = false;
            if (m_Loops < 0)
                m_Loops = m_LoopsDone + 1;
            Advance(float.MaxValue);
            if (m_Stage != Stage.Alive)
                return;
        }
        m_Stage = Stage.Killed;
    }

    // ---------------------------------------------------------------------------------------------------------------- running

    // Forward by some seconds: what is left of them when it ended, below 0 while it runs.
    float Advance(float seconds)
    {
        if (m_Paused)
            return -1.0f;
        if (m_Bound && !InternalCallsEntity.Exists(m_Entity.ID))
        {
            m_Stage = Stage.Killed;
            return seconds;
        }
        if (!m_Started)
        {
            m_Started = true;
            m_DelayLeft = m_Delay;
        }
        if (m_DelayLeft > 0.0f)
        {
            m_DelayLeft -= seconds;
            if (m_DelayLeft > 0.0f)
                return -1.0f;
            seconds = -m_DelayLeft;
            m_DelayLeft = 0.0f;
        }

        while (true)
        {
            if (!m_Running)
            {
                m_Running = true;
                m_Time = 0.0f;
                if (!m_Captured)
                {
                    Capture();
                    m_Captured = true;
                }
            }
            float left;
            if (m_Steps != null)
            {
                left = AdvanceSteps(seconds);
                if (m_Stage != Stage.Alive)
                    return 0.0f;
                if (left < 0.0f)
                    return -1.0f;
            }
            else
            {
                m_Time += seconds;
                bool ended = m_Time >= m_Duration;
                float t = ended ? 1.0f : m_Time / m_Duration;
                Apply(m_PingPong && (m_LoopsDone & 1) != 0 ? 1.0f - t : t);
                if (m_Stage != Stage.Alive)
                    return 0.0f;
                if (!ended)
                    return -1.0f;
                left = m_Time - m_Duration;
            }

            ++m_LoopsDone;
            m_Running = false;
            if (m_Loops >= 0 && m_LoopsDone >= m_Loops)
            {
                m_Stage = Stage.Done;
                if (m_Complete != null)
                    Run(m_Complete);
                return left;
            }
            if (m_Steps != null)
                m_Step = 0;
            if (left >= seconds) // a loop that takes no time: once per update
                return -1.0f;
            seconds = left;
        }
    }

    float AdvanceSteps(float seconds)
    {
        List<Tween> steps = m_Steps!;
        while (m_Step < steps.Count)
        {
            int end = m_Step + 1;
            while (end < steps.Count && !steps[end].m_StepStart)
                ++end;
            if (!m_StepRunning)
            {
                m_StepRunning = true;
                for (int i = m_Step; i < end; ++i)
                    steps[i].Rewind();
            }
            bool running = false;
            float left = seconds;
            for (int i = m_Step; i < end; ++i)
            {
                Tween step = steps[i];
                if (step.m_Stage != Stage.Alive)
                    continue;
                float stepLeft = step.Advance(seconds);
                if (m_Stage != Stage.Alive) // (a callback killed the sequence)
                    return 0.0f;
                if (stepLeft < 0.0f)
                    running = true;
                else
                    left = MathF.Min(left, stepLeft);
            }
            if (running)
                return -1.0f;
            seconds = left;
            m_Step = end;
            m_StepRunning = false;
        }
        return seconds;
    }

    // A step of a sequence about to start (again): from where things are now. One the user killed stays out.
    void Rewind()
    {
        if (m_Stage == Stage.Killed)
            return;
        m_Stage = Stage.Alive;
        m_Started = m_Running = m_Captured = m_StepRunning = false;
        m_LoopsDone = 0;
        m_Step = 0;
    }

    void Capture()
    {
        if (m_FromGiven)
            return;
        try
        {
            switch (m_Kind)
            {
                case Kind.Float: m_From.R = m_GetFloat!(); break;
                case Kind.Vector: m_From = Pack(m_GetVector!()); break;
                case Kind.Tint: m_From = m_GetColor!(); break;
                case Kind.Move:
                {
                    Vector3d position = InternalCalls.GetLocalTransform(m_Entity.ID).Position;
                    m_From = new Color((float)position.X, (float)position.Y, 0, 0);
                    break;
                }
                case Kind.Scale:
                {
                    Vector3 scale = InternalCalls.GetLocalTransform(m_Entity.ID).Scale;
                    m_From = new Color(scale.X, scale.Y, 0, 0);
                    break;
                }
                case Kind.Rotate: m_From.R = InternalCalls.GetLocalTransform(m_Entity.ID).Rotation.Z; break;
                case Kind.Fade:
                    m_From = new Color(InternalCalls2D.GetColor(m_Entity.ID, P.SpriteColor).A, InternalCalls2D.GetColor(m_Entity.ID, P.TextColor).A,
                                       InternalCalls2D.GetColor(m_Entity.ID, P.CircleColor).A, InternalCalls2D.GetColor(m_Entity.ID, P.LineColor).A);
                    break;
                case Kind.EntityTint: m_From = InternalCalls2D.GetColor(m_Entity.ID, TintProperty()); break;
            }
        }
        catch (Exception exception)
        {
            Failed(exception);
        }
    }

    P TintProperty() => InternalCalls.HasComponent(m_Entity.ID, ComponentType.SpriteRenderer) ? P.SpriteColor : P.TextColor;

    void Apply(float t)
    {
        if (m_Kind == Kind.Wait)
            return;
        if (m_Kind == Kind.Call)
        {
            Run(m_Call!);
            return;
        }
        float eased = Evaluate(m_Ease, t);
        // (not clamped: Back and Elastic go past the end; exactly the end at 1)
        Color value = t >= 1.0f ? m_To
                                : new Color(m_From.R + (m_To.R - m_From.R) * eased, m_From.G + (m_To.G - m_From.G) * eased,
                                            m_From.B + (m_To.B - m_From.B) * eased, m_From.A + (m_To.A - m_From.A) * eased);
        try
        {
            switch (m_Kind)
            {
                case Kind.Float: m_SetFloat!(value.R); break;
                case Kind.Vector: m_SetVector!(Unpack(value)); break;
                case Kind.Tint: m_SetColor!(value); break;
                case Kind.Move:
                {
                    Transform transform = InternalCalls.GetLocalTransform(m_Entity.ID);
                    transform.Position = new Vector3d(value.R, value.G, transform.Position.Z);
                    InternalCalls.SetLocalTransform(m_Entity.ID, transform);
                    break;
                }
                case Kind.Scale:
                {
                    Transform transform = InternalCalls.GetLocalTransform(m_Entity.ID);
                    transform.Scale = new Vector3(value.R, value.G, transform.Scale.Z);
                    InternalCalls.SetLocalTransform(m_Entity.ID, transform);
                    break;
                }
                case Kind.Rotate:
                {
                    Transform transform = InternalCalls.GetLocalTransform(m_Entity.ID);
                    transform.Rotation = new Vector3(transform.Rotation.X, transform.Rotation.Y, value.R);
                    InternalCalls.SetLocalTransform(m_Entity.ID, transform);
                    break;
                }
                case Kind.Fade:
                    SetAlpha(P.SpriteColor, value.R);
                    SetAlpha(P.TextColor, value.G);
                    SetAlpha(P.CircleColor, value.B);
                    SetAlpha(P.LineColor, value.A);
                    SetAlpha(P.LineEndColor, value.A);
                    break;
                case Kind.EntityTint: InternalCalls2D.Set(m_Entity.ID, TintProperty(), value); break;
            }
        }
        catch (Exception exception)
        {
            Failed(exception);
        }
    }

    // (does nothing on an entity without that component)
    void SetAlpha(P property, float alpha) =>
        InternalCalls2D.Set(m_Entity.ID, property, InternalCalls2D.GetColor(m_Entity.ID, property).WithAlpha(Math.Clamp(alpha, 0.0f, 1.0f)));

    void Run(Action action)
    {
        try
        {
            action();
        }
        catch (Exception exception)
        {
            Failed(exception);
        }
    }

    void Failed(Exception exception)
    {
        m_Stage = Stage.Killed;
        Log.Info($"[Tween] a callback threw, the tween ends: {exception}");
    }

    // ---------------------------------------------------------------------------------------------------------------- the engine's side (ScriptClock)

    static readonly List<Tween> s_Active = new();
    static bool s_Updating;

    static Tween Start(Tween tween)
    {
        s_Active.Add(tween);
        return tween;
    }

    /// <summary>Every running tween killed (their OnComplete not called).</summary>
    public static void KillAll()
    {
        foreach (Tween tween in s_Active)
            tween.m_Stage = Stage.Killed;
    }

    /// <summary>The tweens of this entity killed, also those in sequences.</summary>
    public static void KillAll(Entity entity)
    {
        foreach (Tween tween in s_Active)
            tween.KillOf(entity);
    }

    void KillOf(Entity entity)
    {
        if (m_Bound && m_Entity.ID == entity.ID)
            m_Stage = Stage.Killed;
        else if (m_Steps != null)
            foreach (Tween step in m_Steps)
                step.KillOf(entity);
    }

    internal static int ActiveCount => s_Active.Count;

    // onlyNew: after the scripts' updates, what they started shows its start value this frame.
    internal static void UpdateAll(float scaled, float unscaled, bool onlyNew)
    {
        if (s_Updating || s_Active.Count == 0)
            return;
        s_Updating = true;
        int count = s_Active.Count; // what callbacks start begins with the next update
        for (int i = 0; i < count && i < s_Active.Count; ++i)
        {
            Tween tween = s_Active[i];
            if (tween.m_Parent != null || tween.m_Stage != Stage.Alive || (onlyNew && tween.m_Started))
                continue;
            float seconds = onlyNew ? 0.0f : tween.m_Unscaled ? unscaled : scaled;
            if (seconds > 0.0f || !tween.m_Started)
                tween.Advance(seconds);
        }
        int kept = 0;
        for (int i = 0; i < s_Active.Count; ++i)
        {
            Tween tween = s_Active[i];
            if (tween.m_Parent == null && tween.m_Stage == Stage.Alive)
                s_Active[kept++] = tween;
        }
        s_Active.RemoveRange(kept, s_Active.Count - kept);
        s_Updating = false;
    }

    internal static void Clear()
    {
        KillAll();
        s_Active.Clear();
    }

    // ---------------------------------------------------------------------------------------------------------------- easing

    /// <summary>An easing's value for <paramref name="t"/> 0..1 (Penner's curves): 0 at 0, 1 at 1; Back and Elastic go outside in between.</summary>
    public static float Evaluate(Ease ease, float t)
    {
        t = Math.Clamp(t, 0.0f, 1.0f);
        if (ease == Ease.Linear || t is 0.0f or 1.0f)
            return t;
        // In, Out, InOut of each curve follow each other: Out is In turned around, InOut half of each.
        int curve = ((int)ease - 1) / 3;
        return (((int)ease - 1) % 3) switch
        {
            0 => EaseIn(curve, t),
            1 => 1.0f - EaseIn(curve, 1.0f - t),
            _ => t < 0.5f ? EaseIn(curve, t * 2.0f, true) * 0.5f : 1.0f - EaseIn(curve, 2.0f - t * 2.0f, true) * 0.5f
        };
    }

    static float EaseIn(int curve, float t, bool half = false)
    {
        switch (curve)
        {
            case 0: return 1.0f - MathF.Cos(t * MathF.PI * 0.5f);
            case 1: return t * t;
            case 2: return t * t * t;
            case 3: return t * t * t * t;
            case 4: return t * t * t * t * t;
            case 5: return t <= 0.0f ? 0.0f : MathF.Pow(2.0f, 10.0f * (t - 1.0f));
            case 6: return 1.0f - MathF.Sqrt(MathF.Max(1.0f - t * t, 0.0f));
            case 7:
            {
                float overshoot = half ? 1.70158f * 1.525f : 1.70158f; // 10 % past the end
                return t * t * ((overshoot + 1.0f) * t - overshoot);
            }
            case 8:
            {
                if (t <= 0.0f || t >= 1.0f)
                    return t;
                float period = half ? 0.45f : 0.3f;
                return -MathF.Pow(2.0f, 10.0f * (t - 1.0f)) * MathF.Sin((t - 1.0f - period * 0.25f) * MathF.Tau / period);
            }
            default:
            {
                float u = 1.0f - t;
                float bounce = u < 1.0f / 2.75f ? 7.5625f * u * u
                             : u < 2.0f / 2.75f ? 7.5625f * (u - 1.5f / 2.75f) * (u - 1.5f / 2.75f) + 0.75f
                             : u < 2.5f / 2.75f ? 7.5625f * (u - 2.25f / 2.75f) * (u - 2.25f / 2.75f) + 0.9375f
                                                : 7.5625f * (u - 2.625f / 2.75f) * (u - 2.625f / 2.75f) + 0.984375f;
                return 1.0f - bounce;
            }
        }
    }
}
