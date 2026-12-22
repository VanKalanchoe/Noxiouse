namespace Nox;

public sealed class TransformComponent : Component
{
    internal override ComponentType Type => ComponentType.Transform;

    public Transform Local
    {
        get => InternalCalls.GetLocalTransform(EntityID);
        set => InternalCalls.SetLocalTransform(EntityID, value);
    }

    public Transform World
    {
        get => InternalCalls.GetWorldTransform(EntityID);
        set => InternalCalls.SetWorldTransform(EntityID, value);
    }

    public Vector3d LocalPosition
    {
        get => Local.Position;
        set
        {
            Transform transform = Local;
            transform.Position = value;
            Local = transform;
        }
    }

    public Vector3 LocalRotation
    {
        get => Local.Rotation;
        set
        {
            Transform transform = Local;
            transform.Rotation = value;
            Local = transform;
        }
    }

    public Vector3 LocalScale
    {
        get => Local.Scale;
        set
        {
            Transform transform = Local;
            transform.Scale = value;
            Local = transform;
        }
    }

    /// <summary>The local position's x and y; setting it leaves z (what is in front) alone.</summary>
    public Vector2 LocalPosition2D
    {
        get => (Vector2)Local.Position;
        set
        {
            Transform transform = Local;
            transform.Position = new Vector3d(value.X, value.Y, transform.Position.Z);
            Local = transform;
        }
    }

    /// <summary>The world position's x and y; setting it leaves z alone.</summary>
    public Vector2 Position2D
    {
        get => (Vector2)World.Position;
        set
        {
            Transform transform = World;
            transform.Position = new Vector3d(value.X, value.Y, transform.Position.Z);
            World = transform;
        }
    }

    /// <summary>The local rotation around z in radians, counter-clockwise.</summary>
    public float LocalRotation2D
    {
        get => Local.Rotation.Z;
        set
        {
            Transform transform = Local;
            transform.Rotation = new Vector3(transform.Rotation.X, transform.Rotation.Y, value);
            Local = transform;
        }
    }

    /// <summary>The local scale in x and y.</summary>
    public Vector2 LocalScale2D
    {
        get => (Vector2)Local.Scale;
        set
        {
            Transform transform = Local;
            transform.Scale = new Vector3(value.X, value.Y, transform.Scale.Z);
            Local = transform;
        }
    }

    public Vector3d WorldPosition
    {
        get => World.Position;
        set
        {
            Transform transform = World;
            transform.Position = value;
            World = transform;
        }
    }

    public Vector3 WorldRotation
    {
        get => World.Rotation;
        set
        {
            Transform transform = World;
            transform.Rotation = value;
            World = transform;
        }
    }

    public Vector3 WorldScale
    {
        get => World.Scale;
        set
        {
            Transform transform = World;
            transform.Scale = value;
            World = transform;
        }
    }
}
