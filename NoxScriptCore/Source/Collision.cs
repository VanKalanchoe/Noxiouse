namespace Nox;

/// <summary>What a script's <c>OnCollisionEnter</c> gets: another 3D body began to touch this one.</summary>
public readonly struct Collision
{
    internal Collision(Entity other, Vector3d point, Vector3 normal, float impactSpeed)
    {
        Other = other;
        Point = point;
        Normal = normal;
        ImpactSpeed = impactSpeed;
    }

    public Entity Other { get; }
    /// <summary>Where they touch (world).</summary>
    public Vector3d Point { get; }
    /// <summary>The surface's direction at the point, toward this entity.</summary>
    public Vector3 Normal { get; }
    /// <summary>How fast they closed in along the normal when they met, in world units per second.</summary>
    public float ImpactSpeed { get; }
}

/// <summary>What a script's <c>OnCollisionEnter2D</c> gets: another 2D body began to touch this one.</summary>
public readonly struct Collision2D
{
    internal Collision2D(Entity other, Vector2 point, Vector2 normal, float impactSpeed)
    {
        Other = other;
        Point = point;
        Normal = normal;
        ImpactSpeed = impactSpeed;
    }

    public Entity Other { get; }
    /// <summary>Where they touch (world, x and y).</summary>
    public Vector2 Point { get; }
    /// <summary>The surface's direction at the point, toward this entity: Y above 0.5 is standing on it.</summary>
    public Vector2 Normal { get; }
    /// <summary>How fast they closed in along the normal when they met, in world units per second.</summary>
    public float ImpactSpeed { get; }
}
