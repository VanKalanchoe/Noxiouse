namespace Nox;

/// <summary>How a <see cref="RigidBody2DComponent"/> moves.</summary>
public enum BodyType2D
{
    /// <summary>Does not move by itself.</summary>
    Static = 0,
    /// <summary>Moved by gravity, forces and collisions.</summary>
    Dynamic = 1,
    /// <summary>Moved only by its velocity (or its transform); pushes dynamic bodies and carries characters: moving platforms.</summary>
    Kinematic = 2
}

/// <summary>
/// The entity's Rigidbody 2D. Positions and velocities are world units (and units per second), forces SI units. In OnFixedUpdate the
/// transform is where the physics has the body; from OnUpdate on it is where it is drawn (between the last two ticks). Writing the
/// transform moves the body there too.
/// </summary>
public sealed class RigidBody2DComponent : Component
{
    internal override ComponentType Type => ComponentType.RigidBody2D;

    /// <summary>World units per second.</summary>
    public Vector2 Velocity
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.Velocity);
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.Velocity, value.X, value.Y);
    }

    /// <summary>Radians per second, counter-clockwise.</summary>
    public float AngularVelocity
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.AngularVelocity).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.AngularVelocity, value);
    }

    /// <summary>How much of the scene's gravity it feels (0: floats).</summary>
    public float GravityScale
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.GravityScale).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.GravityScale, value);
    }

    public float LinearDamping
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.LinearDamping).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.LinearDamping, value);
    }

    public float AngularDamping
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.AngularDamping).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.AngularDamping, value);
    }

    /// <summary>Kilograms, from the colliders' areas and densities (0 for static and kinematic bodies).</summary>
    public float Mass => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.Mass).X;

    /// <summary>A body at rest falls asleep until something touches it. Setting it wakes it up or puts it to sleep.</summary>
    public bool Awake
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.Awake).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.Awake, value ? 1.0f : 0.0f);
    }

    public BodyType2D BodyType
    {
        get => (BodyType2D)(int)InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.Type).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.Type, (int)value);
    }

    public bool FixedRotation
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.FixedRotation).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.FixedRotation, value ? 1.0f : 0.0f);
    }

    /// <summary>A bullet: does not pass through thin moving bodies, and triggers it crosses within one tick notice it.</summary>
    public bool Continuous
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.Continuous).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.Continuous, value ? 1.0f : 0.0f);
    }

    public bool AllowSleeping
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.AllowSleeping).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Body.AllowSleeping, value ? 1.0f : 0.0f);
    }

    /// <summary>The layers it is in (bits).</summary>
    public uint Layer
    {
        get => InternalCallsPhysics2D.GetBits(EntityID, 0, 0);
        set => InternalCallsPhysics2D.SetBits(EntityID, 0, 0, value);
    }

    /// <summary>The layers it collides with. Two bodies collide when each one's mask has the other's layer; a trigger reports what is in its mask.</summary>
    public uint Mask
    {
        get => InternalCallsPhysics2D.GetBits(EntityID, 0, 1);
        set => InternalCallsPhysics2D.SetBits(EntityID, 0, 1, value);
    }

    /// <summary>Where the physics has the body now (the transform is drawn between two ticks).</summary>
    public Vector2 Position => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.Position);

    /// <summary>The body's angle in radians, counter-clockwise.</summary>
    public float Rotation => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.Rotation).X;

    /// <summary>Newtons at the centre of mass during the next tick: call it every OnFixedUpdate for a steady push.</summary>
    public void AddForce(Vector2 newtons) => InternalCallsPhysics2D.Apply(EntityID, InternalCallsPhysics2D.BodyAction.Force, newtons);

    /// <summary>Newtons at a world point: turns the body too.</summary>
    public void AddForceAtPoint(Vector2 newtons, Vector2 worldPoint) => InternalCallsPhysics2D.Apply(EntityID, InternalCallsPhysics2D.BodyAction.ForceAtPoint, newtons, worldPoint);

    /// <summary>A kick (kg m/s, once): a 1 kg body changes its speed by <paramref name="impulse"/> meters per second.</summary>
    public void AddImpulse(Vector2 impulse) => InternalCallsPhysics2D.Apply(EntityID, InternalCallsPhysics2D.BodyAction.Impulse, impulse);

    public void AddImpulseAtPoint(Vector2 impulse, Vector2 worldPoint) => InternalCallsPhysics2D.Apply(EntityID, InternalCallsPhysics2D.BodyAction.ImpulseAtPoint, impulse, worldPoint);

    /// <summary>Newton meters during the next tick, counter-clockwise.</summary>
    public void AddTorque(float newtonMeters) => InternalCallsPhysics2D.Apply(EntityID, InternalCallsPhysics2D.BodyAction.Torque, new Vector2(newtonMeters, 0.0f));

    public void AddAngularImpulse(float impulse) => InternalCallsPhysics2D.Apply(EntityID, InternalCallsPhysics2D.BodyAction.AngularImpulse, new Vector2(impulse, 0.0f));

    /// <summary>Puts the body there at once (no sweep, no smoothing from the old place); its velocity stays.</summary>
    public void SetPosition(Vector2 position, float angleRadians = 0) => InternalCallsPhysics2D.SetPose(EntityID, position, angleRadians);
}
