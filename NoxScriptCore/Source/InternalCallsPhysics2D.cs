namespace Nox;

// The 2D physics' engine calls (ScriptBindingsPhysics2D.cpp registers them). Properties go through one getter and one setter per
// component: the enums below are the native side's too.
internal static unsafe class InternalCallsPhysics2D
{
    internal enum Body { Velocity = 0, AngularVelocity, GravityScale, LinearDamping, AngularDamping, Mass, Awake, Type, FixedRotation, Continuous, AllowSleeping, Position, Rotation }
    internal enum BodyAction { Force = 0, ForceAtPoint, Impulse, ImpulseAtPoint, Torque, AngularImpulse }
    internal enum Character { Velocity = 0, OnFloor, OnWall, OnCeiling, FloorNormal, WallNormal, PlatformVelocity, Mode, MaxSlopeDegrees, SnapDistance, MaxSlides, PushBodies, PushForce, CollisionCount, Position }
    internal enum Collider { Offset = 0, Size, Radius, Height, Horizontal, Density, Friction, Restitution, IsTrigger, OneWay }
    internal enum Joint { Type = 0, Anchor, ConnectedAnchor, Axis, EnableLimit, Limit, EnableMotor, MotorSpeed, MaxMotorForce, EnableSpring, SpringHertz, SpringDamping, CollideConnected, AutoConnectedAnchor }

#pragma warning disable CS0649 // Assigned by Coral when the assembly is loaded.
    private static delegate*<ulong, int, Vector2*, void> Body_Get;
    private static delegate*<ulong, int, float, float, void> Body_Set;
    private static delegate*<ulong, int, float, float, float, float, void> Body_Apply;
    private static delegate*<ulong, float, float, float, void> Body_SetPose;
    private static delegate*<ulong, int, uint, uint> Body_GetBits;
    private static delegate*<ulong, int, uint, uint, void> Body_SetBits;
    private static delegate*<ulong, int, Vector2*, void> Character_Get;
    private static delegate*<ulong, int, float, float, void> Character_Set;
    private static delegate*<ulong, float, uint> Character_MoveAndSlide;
    private static delegate*<ulong, int, RaycastHit2D*, uint> Character_GetCollision;
    private static delegate*<ulong, int, int, Vector2*, void> Collider_Get;
    private static delegate*<ulong, int, int, float, float, void> Collider_Set;
    private static delegate*<ulong, Vector2*, int, uint, void> Collider_SetPoints;
    private static delegate*<ulong, int, Vector2*, void> Joint_Get;
    private static delegate*<ulong, int, float, float, void> Joint_Set;
    private static delegate*<ulong, ulong> Joint_GetConnected;
    private static delegate*<ulong, ulong, void> Joint_SetConnected;
    private static delegate*<float, float, float, float, float, uint, uint, RaycastHit2D*, int, int> World_Cast;
    private static delegate*<int, float, float, float, float, float, uint, uint, ulong*, int, int> World_Overlap;
    private static delegate*<Vector2*, void> World_GetGravity;
    private static delegate*<float, float, void> World_SetGravity;
#pragma warning restore CS0649

    internal static Vector2 Get(ulong entity, Body property) { Vector2 value = default; Body_Get(entity, (int)property, &value); return value; }
    internal static void Set(ulong entity, Body property, float x, float y = 0.0f) => Body_Set(entity, (int)property, x, y);
    internal static void Apply(ulong entity, BodyAction action, Vector2 value, Vector2 point = default) => Body_Apply(entity, (int)action, value.X, value.Y, point.X, point.Y);
    internal static void SetPose(ulong entity, Vector2 position, float angle) => Body_SetPose(entity, position.X, position.Y, angle);
    // (component: 0 Rigidbody 2D, 1 Character Body 2D; which: 0 layer, 1 mask)
    internal static uint GetBits(ulong entity, int component, uint which) => Body_GetBits(entity, component, which);
    internal static void SetBits(ulong entity, int component, uint which, uint bits) => Body_SetBits(entity, component, which, bits);

    internal static Vector2 Get(ulong entity, Character property) { Vector2 value = default; Character_Get(entity, (int)property, &value); return value; }
    internal static void Set(ulong entity, Character property, float x, float y = 0.0f) => Character_Set(entity, (int)property, x, y);
    internal static bool MoveAndSlide(ulong entity, float deltaTime) => Character_MoveAndSlide(entity, deltaTime) != 0;
    internal static bool GetCollision(ulong entity, int index, out RaycastHit2D hit)
    {
        RaycastHit2D result = default;
        bool found = Character_GetCollision(entity, index, &result) != 0;
        hit = result;
        return found;
    }

    internal static Vector2 Get(ulong entity, ComponentType component, Collider property)
    {
        Vector2 value = default;
        Collider_Get(entity, (int)component, (int)property, &value);
        return value;
    }
    internal static void Set(ulong entity, ComponentType component, Collider property, float x, float y = 0.0f) =>
        Collider_Set(entity, (int)component, (int)property, x, y);
    internal static void SetPoints(ulong entity, ReadOnlySpan<Vector2> points, bool chain)
    {
        fixed (Vector2* data = points)
            Collider_SetPoints(entity, data, points.Length, chain ? 1u : 0u);
    }

    internal static Vector2 Get(ulong entity, Joint property) { Vector2 value = default; Joint_Get(entity, (int)property, &value); return value; }
    internal static void Set(ulong entity, Joint property, float x, float y = 0.0f) => Joint_Set(entity, (int)property, x, y);
    internal static ulong GetConnected(ulong entity) => Joint_GetConnected(entity);
    internal static void SetConnected(ulong entity, ulong other) => Joint_SetConnected(entity, other);

    // A ray (radius 0) or a circle moved from one point to another: the hits, nearest first, at most hits.Length.
    internal static int Cast(Vector2 from, Vector2 to, float radius, uint mask, bool triggers, Span<RaycastHit2D> hits)
    {
        fixed (RaycastHit2D* data = hits)
            return World_Cast(from.X, from.Y, to.X, to.Y, radius, mask, triggers ? 1u : 0u, data, hits.Length);
    }

    // kind: 0 point, 1 circle (x = radius), 2 box (half size, turned by angle). Nearest first.
    internal static Entity[] Overlap(int kind, Vector2 center, float x, float y, float angle, uint mask, bool triggers)
    {
        const int First = 64;
        ulong* stack = stackalloc ulong[First];
        int count = World_Overlap(kind, center.X, center.Y, x, y, angle, mask, triggers ? 1u : 0u, stack, First);
        if (count <= 0)
            return Array.Empty<Entity>();
        var entities = new Entity[count];
        if (count <= First)
        {
            for (int i = 0; i < count; ++i)
                entities[i] = new Entity(stack[i]);
            return entities;
        }
        var ids = new ulong[count];
        fixed (ulong* data = ids)
            count = Math.Min(count, World_Overlap(kind, center.X, center.Y, x, y, angle, mask, triggers ? 1u : 0u, data, ids.Length));
        for (int i = 0; i < count; ++i)
            entities[i] = new Entity(ids[i]);
        return entities;
    }

    internal static Vector2 GetGravity() { Vector2 value = default; World_GetGravity(&value); return value; }
    internal static void SetGravity(Vector2 gravity) => World_SetGravity(gravity.X, gravity.Y);
}
