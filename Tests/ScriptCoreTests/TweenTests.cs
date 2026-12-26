// Tween, Timer, Rng, Noise, Color and Vector2 as the engine runs them (ScriptClock), without the engine.
namespace Nox.Tests;

public static partial class Program
{
    static void Frame(float seconds, float unscaled = -1.0f)
    {
        ScriptClock.Tick(seconds, unscaled < 0.0f ? seconds : unscaled);
        ScriptClock.ShowNew();
    }

    static bool Near(float a, float b, float tolerance = 1e-4f) => MathF.Abs(a - b) <= tolerance;

    static void RunTweens()
    {
        // One value.
        float value = -1;
        int done = 0;
        Tween tween = Tween.To(10.0f, 20.0f, 1.0f, v => value = v).OnComplete(() => ++done);
        ScriptClock.ShowNew();
        Check(value == 10.0f, "a new tween shows its start value in the same frame");
        Frame(0.25f);
        Check(Near(value, 12.5f), "a quarter of the way");
        Frame(0.5f);
        Check(Near(value, 17.5f) && done == 0 && tween.IsActive, "three quarters");
        Frame(0.5f);
        Check(value == 20.0f && done == 1 && !tween.IsActive, "it ends exactly at its end and completes once");
        Frame(0.5f);
        Check(done == 1 && Tween.ActiveCount == 0, "and is gone");

        // Easing.
        bool ends = true, symmetric = true;
        foreach (Ease ease in Enum.GetValues<Ease>())
        {
            ends &= Tween.Evaluate(ease, 0) == 0 && Tween.Evaluate(ease, 1) == 1 && Near(Tween.Evaluate(ease, 1e-5f), 0, 2e-2f) && Near(Tween.Evaluate(ease, 0.99999f), 1, 2e-2f);
            if (ease.ToString().StartsWith("InOut"))
                symmetric &= Near(Tween.Evaluate(ease, 0.5f), 0.5f) && Near(Tween.Evaluate(ease, 0.2f) + Tween.Evaluate(ease, 0.8f), 1);
        }
        Check(ends, "every easing goes from 0 to 1 without a jump at its ends");
        Check(symmetric, "every InOut easing is symmetric");
        Check(Near(Tween.Evaluate(Ease.InQuad, 0.5f), 0.25f) && Near(Tween.Evaluate(Ease.OutQuad, 0.5f), 0.75f) && Near(Tween.Evaluate(Ease.OutCubic, 0.5f), 0.875f) &&
              Near(Tween.Evaluate(Ease.InSine, 0.5f), 0.29289f), "the curves' known values");
        float highest = 0;
        for (int i = 0; i <= 100; ++i)
            highest = MathF.Max(highest, Tween.Evaluate(Ease.OutBack, i / 100.0f));
        Check(Near(highest, 1.1f, 0.001f), "OutBack goes 10 % past the end");

        // Loops, ping-pong, delay.
        var seen = new List<float>();
        Tween pingPong = Tween.To(0.0f, 1.0f, 1.0f, v => value = v).SetLoops(-1, true);
        for (int i = 0; i < 8; ++i) { Frame(0.5f); seen.Add(value); }
        Check(string.Join(" ", seen) == "0,5 1 0,5 0 0,5 1 0,5 0".Replace(',', System.Globalization.CultureInfo.CurrentCulture.NumberFormat.NumberDecimalSeparator[0]),
              "ping-pong: " + string.Join(" ", seen));
        pingPong.Kill();
        Frame(0.5f);
        Check(!pingPong.IsActive && value == 0 && Tween.ActiveCount == 0, "killed: it stays where it is");
        done = 0;
        Tween.To(0.0f, 1.0f, 0.1f, v => value = v).SetLoops(3).SetDelay(0.5f).OnComplete(() => ++done);
        Frame(0.49f);
        Check(value == 0 && done == 0, "the delay");
        Frame(0.30f);
        Check(done == 0, "two and a half loops after it");
        Frame(0.02f);
        Check(done == 1 && value == 1, "three loops, then complete");

        // Entities.
        var door = new Entity(5);
        InternalCallsEntity.Alive.Add(5);
        InternalCalls.Transforms[5] = new Transform { Position = new Vector3d(1, 2, 7), Scale = new Vector3(1, 1, 3) };
        InternalCalls2D.Set(5, InternalCalls2D.Property2D.SpriteColor, new Color(1, 0.5f, 0.25f, 0.8f));
        done = 0;
        Tween.Move(door, new Vector2(11, 2), 1).OnComplete(() => ++done);
        Tween.Scale(door, new Vector2(2, 4), 1);
        Tween.Rotate(door, MathF.PI, 1);
        Tween.Fade(door, 0, 1);
        Frame(0.5f);
        Transform transform = InternalCalls.Transforms[5];
        Color color = InternalCalls2D.GetColor(5, InternalCalls2D.Property2D.SpriteColor);
        Check(transform.Position.X == 6 && transform.Position.Z == 7 && Near(transform.Scale.Y, 2.5f) && transform.Scale.Z == 3 && Near(transform.Rotation.Z, MathF.PI / 2),
              "Move, Scale and Rotate of one entity together, z left alone");
        Check(Near(color.A, 0.4f) && color.G == 0.5f, "Fade from the alpha it had, the colour stays");
        InternalCallsEntity.Alive.Remove(5);
        InternalCalls.Transforms.Remove(5);
        Frame(0.5f);
        Check(done == 0 && Tween.ActiveCount == 0 && !InternalCalls.Transforms.ContainsKey(5), "a destroyed entity's tweens end and touch nothing");

        // Sequences.
        var log = new List<string>();
        float a = 0, b = 0;
        Tween sequence = Tween.Sequence()
            .Then(Tween.To(() => a, 1.0f, 0.2f, v => a = v)).With(Tween.To(() => b, 5.0f, 0.4f, v => b = v))
            .Call(() => log.Add("first"))
            .Wait(0.3f)
            .Call(() => log.Add("second"))
            .Then(Tween.To(() => a, 0.0f, 0.1f, v => a = v))
            .OnComplete(() => log.Add("end"));
        Frame(0.1f);
        Check(Near(a, 0.5f) && Near(b, 1.25f), "sequence: the tweens of a step run beside each other");
        Frame(0.2f);
        Check(a == 1 && Near(b, 3.75f) && log.Count == 0, "sequence: the step lasts as long as its longest");
        Frame(0.2f);
        Check(b == 5 && string.Join(",", log) == "first", "sequence: then the call");
        Frame(0.25f);
        Check(string.Join(",", log) == "first,second" && Near(a, 0.5f), "sequence: the time left over carries into the next step");
        Frame(0.1f);
        Check(string.Join(",", log) == "first,second,end" && a == 0 && !sequence.IsActive, "sequence: complete");
        log.Clear();
        float climbed = 0;
        sequence = Tween.Sequence().Then(Tween.To(() => climbed, 1.0f, 0.1f, v => climbed = v)).Then(Tween.To(() => climbed, 0.0f, 0.1f, v => climbed = v)).Call(() => log.Add("x")).SetLoops(-1);
        for (int i = 0; i < 100; ++i) Frame(0.02f);
        Check(log.Count is 9 or 10 && sequence.IsActive, $"sequence: loops ({log.Count} in 2 s of 0.2 s)");
        sequence.Kill();
        Tween endless = Tween.Sequence().Call(() => log.Add("y")).SetLoops(-1);
        log.Clear();
        Frame(0.1f);
        Frame(0.1f);
        Check(log.Count <= 3, "a sequence that takes no time and loops for ever does not hang the game");
        endless.Kill();
        Frame(0.1f);
        bool refused = false;
        try { Tween.To(0.0f, 1.0f, 1.0f, _ => { }).Then(Tween.Sequence()); } catch (InvalidOperationException) { refused = true; }
        Check(refused, "Then on something that is no sequence says so");
        Tween.KillAll();
        Frame(0.0f);

        // Callbacks that make, kill and throw.
        Tween? other = null;
        int made = 0;
        Tween.To(0.0f, 1.0f, 0.1f, v => { if (v > 0.5f) { other!.Kill(); Tween.To(0.0f, 1.0f, 0.1f, _ => ++made); } });
        other = Tween.To(0.0f, 1.0f, 9.0f, v => value = v);
        value = -5;
        Frame(0.06f);
        Check(!other.IsActive, "a callback kills another tween");
        Check(made == 1, "and makes one, which shows in the same frame");
        Tween.KillAll();
        Frame(0.1f);
        Log.Messages.Clear();
        Tween self = null!;
        self = Tween.To(0.0f, 1.0f, 1.0f, _ => self.Kill()).OnComplete(() => made = -100);
        Tween thrower = Tween.To(0.0f, 1.0f, 1.0f, _ => throw new Exception("oops"));
        Frame(2.0f);
        Check(!self.IsActive && made != -100, "a tween killed by its own setter does not complete");
        Check(!thrower.IsActive && Log.Messages.Count == 1 && Log.Messages[0].Contains("oops"), "one that throws ends, and it is logged");
        value = 0;
        done = 0;
        Tween finish = Tween.To(0.0f, 8.0f, 3.0f, v => value = v).OnComplete(() => ++done);
        finish.Kill(true);
        Check(value == 8 && done == 1, "Kill(complete) goes to the end");
        Frame(0.1f);

        // Slow motion.
        float slow = 0, real = 0;
        Tween.To(0.0f, 1.0f, 1.0f, v => slow = v);
        Tween.To(0.0f, 1.0f, 1.0f, v => real = v).SetUnscaled();
        Frame(0.0f, 0.5f);
        Check(slow == 0 && Near(real, 0.5f), "at Time.Scale 0 only the unscaled one runs");
        ScriptClock.Clear();
        Check(Tween.ActiveCount == 0, "Play stopped: nothing is left");

        // No garbage while they run.
        for (int i = 0; i < 100; ++i)
            Tween.To(0.0f, 1.0f, 1000.0f, v => value = v).SetEase(Ease.InOutElastic);
        Timer.Every(0.001f, static () => { });
        Frame(0.01f);
        Frame(0.01f);
        long before = GC.GetAllocatedBytesForCurrentThread();
        for (int i = 0; i < 100; ++i) Frame(0.01f);
        long allocated = GC.GetAllocatedBytesForCurrentThread() - before;
        Check(allocated == 0, $"100 tweens and a timer allocate nothing in 100 frames ({allocated} bytes)");
        ScriptClock.Clear();
    }

    static void RunTimers()
    {
        int once = 0, often = 0;
        Timer.After(0.5f, () => ++once);
        TimerHandle every = Timer.Every(0.1f, () => ++often);
        for (int i = 0; i < 49; ++i) Frame(0.01f);
        Check(once == 0 && often == 4, "timers: not before their time");
        for (int i = 0; i < 53; ++i) Frame(0.01f);
        Check(once == 1 && often == 10, $"timers: After once, Every ten times in a second ({often})");
        Frame(0.35f);
        Check(often is 13 or 14, "timers: a long frame catches up");
        every.Cancel();
        often = 0;
        Frame(1.0f);
        Check(often == 0 && !every.IsActive && Timer.ActiveCount == 0, "timers: cancelled");
        TimerHandle self = null!;
        self = Timer.Every(0.01f, () => { if (++often == 3) self.Cancel(); });
        Frame(1.0f);
        Check(often == 3, "timers: one that cancels itself stops at once");
        InternalCallsEntity.Alive.Add(9);
        often = 0;
        Timer.Every(0.1f, () => ++often).Bind(new Entity(9));
        Frame(0.15f);
        InternalCallsEntity.Alive.Remove(9);
        Frame(0.15f);
        Check(often == 1 && Timer.ActiveCount == 0, "timers: one bound to a destroyed entity ends");
        often = 0;
        Timer.Every(0.0f, () => ++often);
        Frame(0.1f);
        Frame(0.1f);
        Check(often == 2, "timers: Every(0) is once a frame");
        Timer.After(0.1f, () => ++once).SetUnscaled();
        Frame(0.0f, 0.2f);
        Check(once == 2 && often == 2, "timers: unscaled at Time.Scale 0");
        ScriptClock.Clear();
    }

    static void RunMaths()
    {
        var a = new Rng(1234);
        var b = new Rng(1234);
        bool same = true;
        for (int i = 0; i < 1000; ++i) same &= a.NextUInt() == b.NextUInt();
        Check(same && new Rng(1).NextUInt() != new Rng(2).NextUInt(), "Rng: a seed gives the same numbers, another one others");
        var counts = new int[6];
        double sum = 0;
        bool inside = true;
        for (int i = 0; i < 60000; ++i)
        {
            ++counts[a.NextRange(0, 6)];
            float f = a.NextRange(-2.0f, 4.0f);
            inside &= f >= -2.0f && f < 4.0f;
            sum += f;
        }
        Check(counts.All(c => c is > 9500 and < 10500) && inside && Math.Abs(sum / 60000 - 1) < 0.05, "Rng: Range is even and inside, " + string.Join(" ", counts));
        Check(a.NextRange(5, 5) == 5 && a.NextRange(int.MinValue, int.MaxValue) != a.NextRange(int.MinValue, int.MaxValue), "Rng: an empty and the full range");
        var weights = new int[3];
        for (int i = 0; i < 30000; ++i) ++weights[a.NextWeighted(new float[] { 1, 0, 3 })];
        Check(weights[1] == 0 && Math.Abs(weights[2] / (double)weights[0] - 3) < 0.25, "Rng: weights");
        var deck = Enumerable.Range(0, 52).ToArray();
        a.NextShuffle(deck);
        Check(deck.Order().SequenceEqual(Enumerable.Range(0, 52)) && !deck.SequenceEqual(Enumerable.Range(0, 52)), "Rng: a shuffled deck has every card");

        float peak = 0, step = 0;
        for (int i = 0; i < 20000; ++i)
        {
            float n = Noise.Perlin(i * 0.01f, i * 0.0037f, 3);
            peak = MathF.Max(peak, MathF.Abs(n));
            step = MathF.Max(step, MathF.Abs(Noise.Perlin((i + 1) * 0.01f, (i + 1) * 0.0037f, 3) - n));
        }
        Check(peak is > 0.6f and <= 1.0f && step < 0.05f && Noise.Perlin(3, 4) == 0, $"Noise: smooth, within -1..1 (up to {peak:0.00})");

        Vector2 v = new(3, 4);
        Check(v.Length() == 5 && v.Normalized() == new Vector2(0.6f, 0.8f) && Vector2.Zero.Normalized() == Vector2.Zero && Vector2.Dot(v, v.Perpendicular()) == 0,
              "Vector2: length, direction, perpendicular");
        Check(Vector2.MoveTowards(Vector2.Zero, v, 2.5f) == new Vector2(1.5f, 2) && Vector2.MoveTowards(Vector2.Zero, v, 9) == v, "Vector2: MoveTowards never goes past");
        Vector2 turned = new Vector2(1, 0).Rotated(MathF.PI / 2);
        Check(Near(turned.X, 0) && Near(turned.Y, 1) && Near(Vector2.FromAngle(0.7f, 3).Angle(), 0.7f), "Vector2: Rotated is counter-clockwise");
        Vector2 slow = Vector2.Zero, fast = Vector2.Zero;
        for (int i = 0; i < 30; ++i) slow = Vector2.Damp(slow, v, 5, 1 / 30.0f);
        for (int i = 0; i < 144; ++i) fast = Vector2.Damp(fast, v, 5, 1 / 144.0f);
        Check(Vector2.Distance(slow, fast) < 1e-4f, "Vector2: Damp is the same at 30 and 144 Hz");
        Color hex = Color.FromHex("#FF8000");
        Check(hex.R == 1 && Near(hex.G, 0.2159f, 0.001f) && hex.B == 0 && hex.A == 1, "Color.FromHex: sRGB in, linear out");
    }
}
