using System.Runtime.InteropServices;
using NativeString = Nox.InternalCalls.NativeString;

namespace Nox;

[StructLayout(LayoutKind.Sequential)]
internal struct GameClock // (Scene::GameClock)
{
    public double Elapsed;
    public double UnscaledElapsed;
    public float DeltaTime;
    public float UnscaledDeltaTime;
    public long Frame;
}

[StructLayout(LayoutKind.Sequential)]
internal struct LightValues
{
    public Vector3 Color;
    public float Intensity;
    public float Range;
    public float Scattering;
}

// ScriptBindingsGame.cpp's calls.
internal static unsafe class InternalCallsGame
{
#pragma warning disable CS0649 // Assigned by Coral when the assembly is loaded.
    private static delegate*<int, NativeString, void> Log_Write;
    private static delegate*<uint, void> Input_SetCursorVisible;
    private static delegate*<uint> Input_IsCursorVisible;
    private static delegate*<GameClock*, void> Time_GetClock;
    private static delegate*<float> Time_GetScale;
    private static delegate*<float, void> Time_SetScale;
    private static delegate*<double, double, double, float, float, float, float, float, int, RaycastHit*, uint> Physics_SphereCast;
    private static delegate*<double, double, double, float, int, ulong*, int, int> Physics_OverlapSphere;
    private static delegate*<double, double, double, Vector3*, Vector3*, int, ulong*, int, int> Physics_OverlapBox;
    private static delegate*<ulong, LightValues*, uint> Light_Get;
    private static delegate*<ulong, int, float, float, float, void> Light_Set;
    private static delegate*<ulong, int, float> PostProcess_Get;
    private static delegate*<ulong, int, float, void> PostProcess_Set;
    private static delegate*<float> Camera_GetFieldOfView;
    private static delegate*<float, void> Camera_SetFieldOfView;
    private static delegate*<int, float> Camera_GetFirstPerson;
    private static delegate*<int, float, void> Camera_SetFirstPerson;
    private static delegate*<double*, double*, double*, void> Camera_ToFirstPerson;
    private static delegate*<ulong, double, double, double, float, float, float, int, void> Particles_EmitAt;
    private static delegate*<ulong, NativeString, int, uint> Mesh_SetSlotMaterial;
    private static delegate*<ulong, int, float, float, float, int, void> Mesh_SetMaterialValue;
    private static delegate*<ulong, int, int, void> Mesh_ClearMaterialValue;
    private static delegate*<ulong, NativeString, int> Mesh_FindMaterialSlot;
#pragma warning restore CS0649

    internal static void Log(int level, string message)
    {
        using NativeString native = new(message);
        Log_Write(level, native);
    }

    internal static float GetPostProcess(ulong entityID, int what) => PostProcess_Get(entityID, what);
    internal static void SetPostProcess(ulong entityID, int what, float value) => PostProcess_Set(entityID, what, value);

    internal static bool IsCursorVisible() => Input_IsCursorVisible() != 0;
    internal static void SetCursorVisible(bool visible) => Input_SetCursorVisible(visible ? 1u : 0u);

    internal static GameClock GetClock()
    {
        GameClock clock = default;
        Time_GetClock(&clock);
        return clock;
    }

    internal static float GetTimeScale() => Time_GetScale();
    internal static void SetTimeScale(float scale) => Time_SetScale(scale);

    internal static bool SphereCast(Vector3d origin, float radius, Vector3 direction, float maxDistance, PhysicsLayers layers, out RaycastHit hit)
    {
        RaycastHit result = default;
        bool found = Physics_SphereCast(origin.X, origin.Y, origin.Z, radius, direction.X, direction.Y, direction.Z, maxDistance, (int)layers, &result) != 0;
        hit = result;
        return found;
    }

    internal static Entity[] OverlapSphere(Vector3d center, float radius, PhysicsLayers layers)
    {
        const int small = 64;
        ulong* first = stackalloc ulong[small];
        int count = Physics_OverlapSphere(center.X, center.Y, center.Z, radius, (int)layers, first, small);
        if (count <= small)
            return Entities(first, count);
        fixed (ulong* all = new ulong[count])
            return Entities(all, Math.Min(count, Physics_OverlapSphere(center.X, center.Y, center.Z, radius, (int)layers, all, count)));
    }

    internal static Entity[] OverlapBox(Vector3d center, Vector3 halfExtents, Vector3 eulerDegrees, PhysicsLayers layers)
    {
        const int small = 64;
        ulong* first = stackalloc ulong[small];
        int count = Physics_OverlapBox(center.X, center.Y, center.Z, &halfExtents, &eulerDegrees, (int)layers, first, small);
        if (count <= small)
            return Entities(first, count);
        fixed (ulong* all = new ulong[count])
            return Entities(all, Math.Min(count, Physics_OverlapBox(center.X, center.Y, center.Z, &halfExtents, &eulerDegrees, (int)layers, all, count)));
    }

    private static Entity[] Entities(ulong* ids, int count)
    {
        if (count <= 0)
            return Array.Empty<Entity>();
        var entities = new Entity[count];
        for (int index = 0; index < count; ++index)
            entities[index] = new Entity(ids[index]);
        return entities;
    }

    internal static LightValues GetLight(ulong entityID)
    {
        LightValues values = default;
        Light_Get(entityID, &values);
        return values;
    }

    internal static void SetLight(ulong entityID, int what, float x, float y, float z) => Light_Set(entityID, what, x, y, z);

    internal static float GetFirstPerson(int what) => Camera_GetFirstPerson(what);
    internal static void SetFirstPerson(int what, float value) => Camera_SetFirstPerson(what, value);
    internal static Vector3d ToFirstPerson(Vector3d at)
    {
        (double x, double y, double z) = (at.X, at.Y, at.Z);
        Camera_ToFirstPerson(&x, &y, &z);
        return new Vector3d(x, y, z);
    }
    internal static float GetFieldOfView() => Camera_GetFieldOfView();
    internal static void SetFieldOfView(float degrees) => Camera_SetFieldOfView(degrees);

    internal static void EmitParticlesAt(ulong entityID, Vector3d position, Vector3 direction, int count) =>
        Particles_EmitAt(entityID, position.X, position.Y, position.Z, direction.X, direction.Y, direction.Z, count);

    internal static bool SetMaterial(ulong entityID, string path, int slot)
    {
        using NativeString native = new(path);
        return Mesh_SetSlotMaterial(entityID, native, slot) != 0;
    }

    internal static void SetMaterialValue(ulong entityID, int value, float x, float y, float z, int slot) =>
        Mesh_SetMaterialValue(entityID, value, x, y, z, slot);
    internal static int FindMaterialSlot(ulong entityID, string name)
    {
        using NativeString native = new(name);
        return Mesh_FindMaterialSlot(entityID, native);
    }
    internal static void ClearMaterialValue(ulong entityID, int value, int slot) => Mesh_ClearMaterialValue(entityID, value, slot);
}
