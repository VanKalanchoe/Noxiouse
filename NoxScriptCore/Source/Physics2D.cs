using System.Runtime.InteropServices;

namespace Nox;

/// <summary>What a <see cref="Physics2D"/> query or a character's move hit.</summary>
[StructLayout(LayoutKind.Sequential)]
public struct RaycastHit2D
{
    private ulong m_Entity;
    /// <summary>World units.</summary>
    public Vector2 Point;
    /// <summary>Away from the surface hit.</summary>
    public Vector2 Normal;
    /// <summary>How far along the way: 0 at the start, 1 at the end.</summary>
    public float Fraction;
    private float m_Padding;

    /// <summary>The entity with the body (a trigger: the entity with the trigger collider).</summary>
    public readonly Entity Entity => new(m_Entity);
}

/// <summary>
/// The running scene's 2D physics (Play only). Queries see solid colliders in the layers of <c>mask</c>, triggers too when asked, and
/// things created in the same frame. Lists are nearest first.
/// </summary>
public static class Physics2D
{
    /// <summary>World units per second squared (Environment 2D's Gravity, else 9.81 m/s^2 down). Setting it changes it for the whole scene.</summary>
    public static Vector2 Gravity
    {
        get => InternalCallsPhysics2D.GetGravity();
        set => InternalCallsPhysics2D.SetGravity(value);
    }

    /// <summary>The first collider on the way from one point to another. One it starts inside of is not hit.</summary>
    public static bool Raycast(Vector2 from, Vector2 to, out RaycastHit2D hit, uint mask = ~0u, bool triggers = false) =>
        CircleCast(from, to, 0.0f, out hit, mask, triggers);

    /// <summary>Every entity on the way, nearest first.</summary>
    public static RaycastHit2D[] RaycastAll(Vector2 from, Vector2 to, uint mask = ~0u, bool triggers = false) => CastAll(from, to, 0.0f, mask, triggers);

    /// <summary>The first collider a circle moved from one point to another touches.</summary>
    public static bool CircleCast(Vector2 from, Vector2 to, float radius, out RaycastHit2D hit, uint mask = ~0u, bool triggers = false)
    {
        Span<RaycastHit2D> hits = stackalloc RaycastHit2D[1];
        bool found = InternalCallsPhysics2D.Cast(from, to, radius, mask, triggers, hits) > 0;
        hit = found ? hits[0] : default;
        return found;
    }

    public static RaycastHit2D[] CircleCastAll(Vector2 from, Vector2 to, float radius, uint mask = ~0u, bool triggers = false) => CastAll(from, to, radius, mask, triggers);

    public static Entity[] OverlapCircle(Vector2 center, float radius, uint mask = ~0u, bool triggers = false) =>
        InternalCallsPhysics2D.Overlap(1, center, radius, 0.0f, 0.0f, mask, triggers);

    public static Entity[] OverlapBox(Vector2 center, Vector2 halfSize, uint mask = ~0u, bool triggers = false) =>
        InternalCallsPhysics2D.Overlap(2, center, halfSize.X, halfSize.Y, 0.0f, mask, triggers);

    /// <summary>A box turned by <paramref name="angleRadians"/>.</summary>
    public static Entity[] OverlapBox(Vector2 center, Vector2 halfSize, float angleRadians, uint mask = ~0u, bool triggers = false) =>
        InternalCallsPhysics2D.Overlap(2, center, halfSize.X, halfSize.Y, angleRadians, mask, triggers);

    /// <summary>The entity whose collider contains the point (an invalid entity: none).</summary>
    public static Entity OverlapPoint(Vector2 point, uint mask = ~0u, bool triggers = false)
    {
        Entity[] found = InternalCallsPhysics2D.Overlap(0, point, 0.0f, 0.0f, 0.0f, mask, triggers);
        return found.Length > 0 ? found[0] : default;
    }

    private static RaycastHit2D[] CastAll(Vector2 from, Vector2 to, float radius, uint mask, bool triggers)
    {
        Span<RaycastHit2D> hits = stackalloc RaycastHit2D[32];
        int count = InternalCallsPhysics2D.Cast(from, to, radius, mask, triggers, hits);
        if (count <= hits.Length)
            return hits[..count].ToArray();
        var all = new RaycastHit2D[count];
        count = Math.Min(count, InternalCallsPhysics2D.Cast(from, to, radius, mask, triggers, all));
        return all.AsSpan(0, count).ToArray();
    }
}
