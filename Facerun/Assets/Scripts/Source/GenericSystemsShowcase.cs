using System;
using Nox;

namespace Facerun;

/// <summary>
/// GS0/GS1 live showcase: auto-discovered project-level ISimulationSystem.
/// Runs only when a <see cref="GenericSystemsShowcase"/> controller is active in the scene.
/// </summary>
public sealed class GenericSimHeartbeatSystem : ISimulationSystem
{
    public SimPhase Phase => SimPhase.Simulation;
    public int Order => 0;

    internal static GenericSystemsShowcase? ActiveController;
    private ulong _ticksExecuted;

    public void OnSimStart()
    {
        _ticksExecuted = 0;
    }

    public void OnSimTick(in SimTickContext ctx)
    {
        var controller = ActiveController;
        if (controller == null)
            return;

        _ticksExecuted++;
        controller.OnSimulationTick(ctx, _ticksExecuted);
    }

    public void OnSimStop()
    {
        ActiveController = null;
    }
}

/// <summary>
/// Interactive controller for GenericSystemsShowcase.nox:
///   P       - Toggle Sim.IsPaused
///   N       - Sim.StepOneTick() while paused
///   1/2/3   - Set Sim.TimeScale to 1x / 2x / 4x
///   K       - Toggle Sim.Sleep / Sim.Wake on this entity
/// </summary>
public sealed class GenericSystemsShowcase : EntityBehaviour
{
    [Expose(Tooltip = "Log simulation status every N fixed ticks")]
    public int LogIntervalTicks = 60;

    [Expose(Tooltip = "Orbit radius of the simulated cube in world units (cm)")]
    public float OrbitRadius = 350.0f;

    [Expose(Tooltip = "Entity moved by GenericSimHeartbeatSystem on each fixed tick")]
    public Entity AnimatedTarget;

    private bool _pWasDown;
    private bool _nWasDown;
    private bool _kWasDown;
    private bool _1WasDown;
    private bool _2WasDown;
    private bool _3WasDown;

    protected override void OnCreate()
    {
        GenericSimHeartbeatSystem.ActiveController = this;
        Sim.SetTickPolicy(Self, SimTickPolicy.EveryTick);
        Log.Info("[GS Showcase] Active! Controls: [P] Pause/Resume | [N] Step 1 Tick | [1/2/3] 1x/2x/4x TimeScale | [K] Sleep/Wake");
    }

    protected override void OnDestroy()
    {
        if (GenericSimHeartbeatSystem.ActiveController == this)
            GenericSimHeartbeatSystem.ActiveController = null;
        Sim.IsPaused = false;
        Sim.TimeScale = 1.0f;
    }

    internal void OnSimulationTick(in SimTickContext ctx, ulong executedCount)
    {
        if (AnimatedTarget.ID != 0)
        {
            double angle = ctx.ElapsedTime * 1.5;
            var tc = AnimatedTarget.GetComponent<TransformComponent>();
            tc.LocalPosition = new Vector3d(
                Math.Cos(angle) * OrbitRadius,
                120.0 + Math.Sin(angle * 2.0) * 40.0,
                Math.Sin(angle) * OrbitRadius);
            tc.LocalRotation = new Vector3(0.0f, (float)angle, 0.0f);
        }

        if (LogIntervalTicks > 0 && (executedCount % (ulong)LogIntervalTicks) == 0)
        {
            Log.Info($"[GS Showcase] Tick={ctx.TickIndex} Elapsed={ctx.ElapsedTime:F2}s FixedDt={ctx.FixedDelta:F4}s TimeScale={ctx.TimeScale:F1}x Awake={Sim.IsAwake(Self)}");
        }
    }

    protected override void OnUpdate(float dt)
    {
        if (Edge(KeyCode.P, ref _pWasDown))
        {
            Sim.IsPaused = !Sim.IsPaused;
            Log.Info($"[GS Showcase] Sim.IsPaused = {Sim.IsPaused} (CurrentTick={Sim.CurrentTick})");
        }
        if (Edge(KeyCode.N, ref _nWasDown))
        {
            Sim.StepOneTick();
            Log.Info($"[GS Showcase] Sim.StepOneTick() queued (CurrentTick={Sim.CurrentTick})");
        }
        if (Edge(KeyCode.Alpha1, ref _1WasDown))
        {
            Sim.TimeScale = 1.0f;
            Log.Info("[GS Showcase] Sim.TimeScale = 1.0x");
        }
        if (Edge(KeyCode.Alpha2, ref _2WasDown))
        {
            Sim.TimeScale = 2.0f;
            Log.Info("[GS Showcase] Sim.TimeScale = 2.0x");
        }
        if (Edge(KeyCode.Alpha3, ref _3WasDown))
        {
            Sim.TimeScale = 4.0f;
            Log.Info("[GS Showcase] Sim.TimeScale = 4.0x");
        }
        if (Edge(KeyCode.K, ref _kWasDown))
        {
            if (Sim.IsAwake(Self))
                Sim.Sleep(Self);
            else
                Sim.Wake(Self);
            Log.Info($"[GS Showcase] Entity Awake = {Sim.IsAwake(Self)}");
        }
    }

    private static bool Edge(KeyCode key, ref bool prev)
    {
        bool down = Input.IsKeyDown(key);
        bool pressed = down && !prev;
        prev = down;
        return pressed;
    }
}
