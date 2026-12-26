using System.Runtime.InteropServices;

namespace Nox;

/// <summary>What <see cref="Physics.Raycast(Vector3d, Vector3, float, out RaycastHit)"/> hit.</summary>
[StructLayout(LayoutKind.Sequential)]
public struct RaycastHit
{
    private ulong m_Entity;
    public Vector3d Point; // world (double precision)
    public Vector3 Normal;
    public float Distance;

    public Entity Entity => new(m_Entity);
}

/// <summary>Which bodies a query of <see cref="Physics"/> looks for (combine with |).</summary>
[Flags]
public enum PhysicsLayers
{
    /// <summary>Bodies that never move: the level.</summary>
    Static = 1 << 0,
    /// <summary>Dynamic and kinematic bodies.</summary>
    Moving = 1 << 1,
    /// <summary>Entities with a Character Controller 3D (overlaps only: a ray or sphere cast passes through them).</summary>
    Characters = 1 << 3,
    /// <summary>Bodies with Is Sensor, however they move: a query passes through them without this.</summary>
    Triggers = 1 << 15,
    All = Static | Moving | Characters
}

/// <summary>Queries against the running scene's 3D physics (Play only).</summary>
public static class Physics
{
    /// <summary>
    /// The first collider along the ray within <paramref name="maxDistance"/>: rigid bodies' colliders and mesh colliders
    /// (<see cref="Entity.SetMeshCollider"/>), not triggers. Picking a block: cast from the camera, step half a block back along the
    /// normal to place one, half a block in to break one.
    /// </summary>
    public static bool Raycast(Vector3d origin, Vector3 direction, float maxDistance, out RaycastHit hit) =>
        Raycast(origin, direction, maxDistance, PhysicsLayers.All, out hit);
    /// <summary>The same against some layers only: <c>PhysicsLayers.Static</c> for what a bullet's wall is.</summary>
    public static bool Raycast(Vector3d origin, Vector3 direction, float maxDistance, PhysicsLayers layers, out RaycastHit hit) =>
        InternalCallsGame.SphereCast(origin, 0.0f, direction, maxDistance, layers, out hit);

    /// <summary>
    /// A sphere moved along the direction: the first collider it touches (a thick ray -- a rocket, a melee swing, room for a dash).
    /// <see cref="RaycastHit.Distance"/> is how far its centre got.
    /// </summary>
    public static bool SphereCast(Vector3d origin, float radius, Vector3 direction, float maxDistance, out RaycastHit hit,
                                  PhysicsLayers layers = PhysicsLayers.All) =>
        InternalCallsGame.SphereCast(origin, radius, direction, maxDistance, layers, out hit);

    /// <summary>Every entity whose colliders (or character) touch the sphere, each once: an explosion's victims, what is in reach.</summary>
    public static Entity[] OverlapSphere(Vector3d center, float radius, PhysicsLayers layers = PhysicsLayers.All) =>
        InternalCallsGame.OverlapSphere(center, radius, layers);

    /// <summary>The same for a box (half extents along its own axes, turned by <paramref name="eulerDegrees"/>).</summary>
    public static Entity[] OverlapBox(Vector3d center, Vector3 halfExtents, Vector3 eulerDegrees = default, PhysicsLayers layers = PhysicsLayers.All) =>
        InternalCallsGame.OverlapBox(center, halfExtents, eulerDegrees, layers);
}
