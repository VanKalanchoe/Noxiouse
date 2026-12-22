namespace Nox;

public enum JointType2D
{
    /// <summary>Turns around a point.</summary>
    Pin = 0,
    /// <summary>Keeps two points at a distance: a rod, a rope (Limit), a spring.</summary>
    Distance = 1,
    /// <summary>Slides along an axis without turning.</summary>
    Slider = 2,
    /// <summary>Holds two bodies together.</summary>
    Weld = 3,
    /// <summary>This entity is the wheel: turns freely, sprung along the axis.</summary>
    Wheel = 4
}

/// <summary>The entity's Joint 2D: ties its body (or the nearest one above it) to another one or to the world.</summary>
public sealed class Joint2DComponent : Component
{
    internal override ComponentType Type => ComponentType.Joint2D;

    /// <summary>The other body; an invalid entity: the world.</summary>
    public Entity ConnectedBody
    {
        get => new(InternalCallsPhysics2D.GetConnected(EntityID));
        set => InternalCallsPhysics2D.SetConnected(EntityID, value.ID);
    }

    /// <summary>What kind of joint.</summary>
    public JointType2D Kind
    {
        get => (JointType2D)(int)InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.Type).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.Type, (int)value);
    }

    /// <summary>In this entity's space.</summary>
    public Vector2 Anchor
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.Anchor);
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.Anchor, value.X, value.Y);
    }

    /// <summary>In the connected body's space (the world's without one). Setting it switches Auto Connected Anchor off.</summary>
    public Vector2 ConnectedAnchor
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.ConnectedAnchor);
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.ConnectedAnchor, value.X, value.Y);
    }

    /// <summary>
    /// The connected side is held where <see cref="Anchor"/> is when the joint starts (Distance: at the connected body's own place).
    /// Off: at <see cref="ConnectedAnchor"/>.
    /// </summary>
    public bool AutoConnectedAnchor
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.AutoConnectedAnchor).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.AutoConnectedAnchor, value ? 1.0f : 0.0f);
    }

    /// <summary>Slider and Wheel: the direction, in this entity's space.</summary>
    public Vector2 Axis
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.Axis);
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.Axis, value.X, value.Y);
    }

    /// <summary>Limits on.</summary>
    public bool EnableLimit
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.EnableLimit).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.EnableLimit, value ? 1.0f : 0.0f);
    }

    /// <summary>Min, max: degrees for a Pin, else world units.</summary>
    public Vector2 Limit
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.Limit);
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.Limit, value.X, value.Y);
    }

    /// <summary>Motor on.</summary>
    public bool EnableMotor
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.EnableMotor).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.EnableMotor, value ? 1.0f : 0.0f);
    }

    /// <summary>Degrees per second (Pin, Wheel) or world units per second.</summary>
    public float MotorSpeed
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.MotorSpeed).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.MotorSpeed, value);
    }

    /// <summary>Newton meters (Pin, Wheel) or newtons.</summary>
    public float MaxMotorForce
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.MaxMotorForce).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.MaxMotorForce, value);
    }

    /// <summary>Spring on.</summary>
    public bool EnableSpring
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.EnableSpring).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.EnableSpring, value ? 1.0f : 0.0f);
    }

    /// <summary>The spring's stiffness as swings per second.</summary>
    public float SpringHertz
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.SpringHertz).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.SpringHertz, value);
    }

    /// <summary>1: no swinging.</summary>
    public float SpringDamping
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.SpringDamping).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.SpringDamping, value);
    }

    /// <summary>The two bodies collide with each other.</summary>
    public bool CollideConnected
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Joint.CollideConnected).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Joint.CollideConnected, value ? 1.0f : 0.0f);
    }
}
