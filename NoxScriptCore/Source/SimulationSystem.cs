using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.Loader;

namespace Nox;

/// <summary>Ordered simulation phases executed by the engine's fixed-timestep loop (GS0 / GS1).</summary>
public enum SimPhase : int
{
    PrePhysics = 0,
    Physics = 1,
    PostPhysics = 2,
    Simulation = 3,
    LateSimulation = 4,
    RenderSync = 5
}

/// <summary>Immutable per-tick timing data passed to <see cref="ISimulationSystem.OnSimTick"/>.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly struct SimTickContext
{
    public readonly ulong TickIndex;
    public readonly double FixedDelta;
    public readonly double ElapsedTime;
    public readonly float TimeScale;
    public readonly float InterpolationAlpha;

    public SimTickContext(ulong tickIndex, double fixedDelta, double elapsedTime, float timeScale, float interpolationAlpha)
    {
        TickIndex = tickIndex;
        FixedDelta = fixedDelta;
        ElapsedTime = elapsedTime;
        TimeScale = timeScale;
        InterpolationAlpha = interpolationAlpha;
    }
}

/// <summary>
/// Project-level simulation system hook (GS0). Any non-abstract class in a project's gameplay assembly
/// implementing <see cref="ISimulationSystem"/> with a public parameterless constructor is automatically
/// discovered on assembly load and ticked during Play / runtime without editing NoxCore.
/// </summary>
public interface ISimulationSystem
{
    /// <summary>Which simulation phase this system runs in.</summary>
    SimPhase Phase => SimPhase.Simulation;

    /// <summary>Deterministic sort order within <see cref="Phase"/> (lower runs first).</summary>
    int Order => 0;

    /// <summary>Called once when Play / runtime starts (or after a script hot-reload during Play).</summary>
    void OnSimStart() { }

    /// <summary>Called on every fixed simulation tick in <see cref="Phase"/>.</summary>
    void OnSimTick(in SimTickContext ctx);

    /// <summary>Called once when Play / runtime stops (or before a script hot-reload).</summary>
    void OnSimStop() { }
}

/// <summary>Tick frequency / sleep-wake policy for opted-in entities (GS1).</summary>
public enum SimTickPolicy : byte
{
    EveryTick = 0,
    EveryNTicks = 1,
    EventDriven = 2
}

/// <summary>Public C# API for the active scene's fixed-timestep <c>SimScheduler</c> (GS1).</summary>
public static class Sim
{
    public static ulong CurrentTick => InternalCalls.SimGetCurrentTick();
    public static double FixedDelta => InternalCalls.SimGetFixedDelta();
    public static double ElapsedTime => InternalCalls.SimGetElapsedTime();
    public static float InterpolationAlpha => InternalCalls.SimGetInterpolationAlpha();

    public static uint TickRate
    {
        get => InternalCalls.SimGetTickRate();
        set => InternalCalls.SimSetTickRate(value);
    }

    public static float TimeScale
    {
        get => InternalCalls.SimGetTimeScale();
        set => InternalCalls.SimSetTimeScale(value);
    }

    public static bool IsPaused
    {
        get => InternalCalls.SimGetPaused();
        set => InternalCalls.SimSetPaused(value);
    }

    /// <summary>Advances the simulation by one fixed tick even when paused or TimeScale is 0.</summary>
    public static void StepOneTick() => InternalCalls.SimStepOneTick();

    public static void SetTickPolicy(Entity entity, SimTickPolicy policy, uint interval = 1) =>
        InternalCalls.SimSetTickPolicy(entity.ID, (byte)policy, interval);

    public static void RemoveEntity(Entity entity) => InternalCalls.SimRemoveEntity(entity.ID);
    public static void Sleep(Entity entity) => InternalCalls.SimSleep(entity.ID);
    public static void Wake(Entity entity) => InternalCalls.SimWake(entity.ID);
    public static bool IsAwake(Entity entity) => InternalCalls.SimIsAwake(entity.ID);
}

/// <summary>Native host bridge that discovers and drives project <see cref="ISimulationSystem"/> implementations.</summary>
internal static class SimulationSystemHost
{
    private static readonly List<Type> s_DiscoveredTypes = new();
    private static readonly List<ISimulationSystem> s_ActiveSystems = new();
    private static readonly List<ISimulationSystem>[] s_PhaseBuckets = new List<ISimulationSystem>[6];

    static SimulationSystemHost()
    {
        for (int i = 0; i < s_PhaseBuckets.Length; ++i)
            s_PhaseBuckets[i] = new List<ISimulationSystem>();
    }

    internal static int DiscoverSystems()
    {
        s_DiscoveredTypes.Clear();
        var coreAssembly = typeof(ISimulationSystem).Assembly;
        var alc = AssemblyLoadContext.GetLoadContext(coreAssembly);
        if (alc == null)
            return 0;

        var iface = typeof(ISimulationSystem);
        foreach (var asm in alc.Assemblies)
        {
            if (asm == coreAssembly)
                continue;
            Type[] types;
            try
            {
                types = asm.GetTypes();
            }
            catch (ReflectionTypeLoadException ex)
            {
                types = Array.FindAll(ex.Types, static t => t != null)!;
            }
            catch
            {
                continue;
            }

            foreach (var type in types)
            {
                if (type.IsAbstract || type.IsInterface || type.ContainsGenericParameters)
                    continue;
                if (!iface.IsAssignableFrom(type))
                    continue;
                if (type.GetConstructor(BindingFlags.Public | BindingFlags.Instance, null, Type.EmptyTypes, null) == null)
                    continue;
                s_DiscoveredTypes.Add(type);
            }
        }

        s_DiscoveredTypes.Sort(static (a, b) => string.CompareOrdinal(a.FullName, b.FullName));
        return s_DiscoveredTypes.Count;
    }

    internal static int GetSystemCount() => s_DiscoveredTypes.Count;

    internal static void StartAll()
    {
        StopAll();
        if (s_DiscoveredTypes.Count == 0)
            return;

        foreach (var type in s_DiscoveredTypes)
        {
            try
            {
                if (Activator.CreateInstance(type) is ISimulationSystem system)
                    s_ActiveSystems.Add(system);
            }
            catch (Exception ex)
            {
                Log.Info($"[SimulationSystem] Failed to instantiate '{type.FullName}': {ex.Message}");
            }
        }

        s_ActiveSystems.Sort(static (a, b) =>
        {
            int cmp = ((int)a.Phase).CompareTo((int)b.Phase);
            if (cmp != 0) return cmp;
            cmp = a.Order.CompareTo(b.Order);
            if (cmp != 0) return cmp;
            return string.CompareOrdinal(a.GetType().FullName, b.GetType().FullName);
        });

        foreach (var bucket in s_PhaseBuckets)
            bucket.Clear();

        foreach (var system in s_ActiveSystems)
        {
            int idx = (int)system.Phase;
            if (idx >= 0 && idx < s_PhaseBuckets.Length)
                s_PhaseBuckets[idx].Add(system);

            try
            {
                system.OnSimStart();
            }
            catch (Exception ex)
            {
                Log.Info($"[SimulationSystem] Exception in '{system.GetType().FullName}.OnSimStart': {ex}");
            }
        }
    }

    internal static void TickPhase(int phase, ulong tickIndex, double fixedDelta, double elapsedTime, float timeScale, float interpolationAlpha)
    {
        if (phase < 0 || phase >= s_PhaseBuckets.Length)
            return;

        var bucket = s_PhaseBuckets[phase];
        if (bucket.Count == 0)
            return;

        var ctx = new SimTickContext(tickIndex, fixedDelta, elapsedTime, timeScale, interpolationAlpha);
        for (int i = 0; i < bucket.Count; ++i)
        {
            var system = bucket[i];
            try
            {
                system.OnSimTick(in ctx);
            }
            catch (Exception ex)
            {
                Log.Info($"[SimulationSystem] Exception in '{system.GetType().FullName}.OnSimTick': {ex}");
            }
        }
    }

    internal static void StopAll()
    {
        for (int i = s_ActiveSystems.Count - 1; i >= 0; --i)
        {
            var system = s_ActiveSystems[i];
            try
            {
                system.OnSimStop();
            }
            catch (Exception ex)
            {
                Log.Info($"[SimulationSystem] Exception in '{system.GetType().FullName}.OnSimStop': {ex}");
            }
        }
        s_ActiveSystems.Clear();
        foreach (var bucket in s_PhaseBuckets)
            bucket.Clear();
    }
}
