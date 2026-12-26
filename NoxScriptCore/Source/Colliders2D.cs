namespace Nox;

// The 2D colliders. Changing a value while playing makes the shape again; the body keeps its velocity.

/// <summary>The entity's Box Collider 2D. A collider without a Rigidbody 2D of its own belongs to the nearest one above it, else it is static.</summary>
public sealed class BoxCollider2DComponent : Component
{
    internal override ComponentType Type => ComponentType.BoxCollider2D;

    /// <summary>Its centre in the entity's space.</summary>
    public Vector2 Offset
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Offset);
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Offset, value.X, value.Y);
    }

    /// <summary>Half the box's width and height.</summary>
    public Vector2 Size
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Size);
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Size, value.X, value.Y);
    }

    /// <summary>Solid from above (its own up) only: a platform to jump up through.</summary>
    public bool OneWay
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.OneWay).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.OneWay, value ? 1.0f : 0.0f);
    }

    /// <summary>Kilograms per square meter.</summary>
    public float Density
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Density).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Density, value);
    }

    /// <summary>Usually 0 (ice) to 1.</summary>
    public float Friction
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Friction).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Friction, value);
    }

    /// <summary>Bounce: 0 none, 1 all of it.</summary>
    public float Restitution
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Restitution).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Restitution, value);
    }

    /// <summary>Touches nothing, only reports what is inside (OnTriggerEnter2D / OnTriggerExit2D).</summary>
    public bool IsTrigger
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.IsTrigger).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.IsTrigger, value ? 1.0f : 0.0f);
    }
}

/// <summary>The entity's Circle Collider 2D.</summary>
public sealed class CircleCollider2DComponent : Component
{
    internal override ComponentType Type => ComponentType.CircleCollider2D;

    /// <summary>Its centre in the entity's space.</summary>
    public Vector2 Offset
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Offset);
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Offset, value.X, value.Y);
    }

    /// <summary>World units.</summary>
    public float Radius
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Radius).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Radius, value);
    }

    /// <summary>Kilograms per square meter.</summary>
    public float Density
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Density).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Density, value);
    }

    /// <summary>Usually 0 (ice) to 1.</summary>
    public float Friction
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Friction).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Friction, value);
    }

    /// <summary>Bounce: 0 none, 1 all of it.</summary>
    public float Restitution
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Restitution).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Restitution, value);
    }

    /// <summary>Touches nothing, only reports what is inside (OnTriggerEnter2D / OnTriggerExit2D).</summary>
    public bool IsTrigger
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.IsTrigger).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.IsTrigger, value ? 1.0f : 0.0f);
    }
}

/// <summary>The entity's Capsule Collider 2D: a character's usual shape.</summary>
public sealed class CapsuleCollider2DComponent : Component
{
    internal override ComponentType Type => ComponentType.CapsuleCollider2D;

    /// <summary>Its centre in the entity's space.</summary>
    public Vector2 Offset
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Offset);
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Offset, value.X, value.Y);
    }

    /// <summary>World units.</summary>
    public float Radius
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Radius).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Radius, value);
    }

    /// <summary>The whole capsule, end to end.</summary>
    public float Height
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Height).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Height, value);
    }

    /// <summary>Along X instead of Y.</summary>
    public bool Horizontal
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Horizontal).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Horizontal, value ? 1.0f : 0.0f);
    }

    /// <summary>Kilograms per square meter.</summary>
    public float Density
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Density).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Density, value);
    }

    /// <summary>Usually 0 (ice) to 1.</summary>
    public float Friction
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Friction).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Friction, value);
    }

    /// <summary>Bounce: 0 none, 1 all of it.</summary>
    public float Restitution
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Restitution).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Restitution, value);
    }

    /// <summary>Touches nothing, only reports what is inside (OnTriggerEnter2D / OnTriggerExit2D).</summary>
    public bool IsTrigger
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.IsTrigger).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.IsTrigger, value ? 1.0f : 0.0f);
    }
}

/// <summary>The entity's Polygon Collider 2D: any outline that does not cross itself, or an open chain.</summary>
public sealed class PolygonCollider2DComponent : Component
{
    internal override ComponentType Type => ComponentType.PolygonCollider2D;

    /// <summary>The corners in the entity's space, either way round. <paramref name="chain"/>: an open line (ground) instead of a filled shape.</summary>
    public void SetPoints(ReadOnlySpan<Vector2> points, bool chain = false) => InternalCallsPhysics2D.SetPoints(EntityID, points, chain);

    /// <summary>Solid from above (its own up) only.</summary>
    public bool OneWay
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.OneWay).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.OneWay, value ? 1.0f : 0.0f);
    }

    /// <summary>Kilograms per square meter.</summary>
    public float Density
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Density).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Density, value);
    }

    /// <summary>Usually 0 (ice) to 1.</summary>
    public float Friction
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Friction).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Friction, value);
    }

    /// <summary>Bounce: 0 none, 1 all of it.</summary>
    public float Restitution
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.Restitution).X;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.Restitution, value);
    }

    /// <summary>Touches nothing, only reports what is inside (OnTriggerEnter2D / OnTriggerExit2D).</summary>
    public bool IsTrigger
    {
        get => InternalCallsPhysics2D.Get(EntityID, Type, InternalCallsPhysics2D.Collider.IsTrigger).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, Type, InternalCallsPhysics2D.Collider.IsTrigger, value ? 1.0f : 0.0f);
    }
}
