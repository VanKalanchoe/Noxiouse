namespace Nox;

public enum CharacterMotion2D
{
    /// <summary>A platformer: floors, walls and ceilings are told apart, slopes are walked, floors carry.</summary>
    Grounded = 0,
    /// <summary>A top-down game or flying: every surface is a wall to slide along.</summary>
    Floating = 1
}

/// <summary>
/// The entity's Character Body 2D (Godot's CharacterBody2D): set <see cref="Velocity"/>, call <see cref="MoveAndSlide"/> once per
/// OnFixedUpdate (or OnUpdate), read what it touched. Its shape are the entity's 2D colliders. Gravity is yours to add:
/// <c>velocity.Y += Physics2D.Gravity.Y * dt</c>.
/// </summary>
public sealed class CharacterBody2DComponent : Component
{
    internal override ComponentType Type => ComponentType.CharacterBody2D;

    /// <summary>World units per second. After <see cref="MoveAndSlide"/>: what walls, floors and ceilings left of it.</summary>
    public Vector2 Velocity
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.Velocity);
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Character.Velocity, value.X, value.Y);
    }

    /// <summary>These three are the last <see cref="MoveAndSlide"/>'s.</summary>
    public bool IsOnFloor => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.OnFloor).X != 0.0f;
    public bool IsOnWall => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.OnWall).X != 0.0f;
    public bool IsOnCeiling => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.OnCeiling).X != 0.0f;

    /// <summary>The floor's normal (up when not on a floor).</summary>
    public Vector2 FloorNormal => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.FloorNormal);
    /// <summary>The wall's normal, away from the wall (0, 0 when not on a wall).</summary>
    public Vector2 WallNormal => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.WallNormal);
    /// <summary>The speed of the floor it stands on (a moving platform), world units per second. Not part of <see cref="Velocity"/>.</summary>
    public Vector2 PlatformVelocity => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.PlatformVelocity);

    public CharacterMotion2D Mode
    {
        get => (CharacterMotion2D)(int)InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.Mode).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Character.Mode, (int)value);
    }

    public float MaxSlopeDegrees
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.MaxSlopeDegrees).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Character.MaxSlopeDegrees, value);
    }

    /// <summary>How far below its feet a floor still holds it when walking downhill or over an edge (world units).</summary>
    public float SnapDistance
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.SnapDistance).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Character.SnapDistance, value);
    }

    public int MaxSlides
    {
        get => (int)InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.MaxSlides).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Character.MaxSlides, value);
    }

    /// <summary>Pushes the dynamic bodies it walks into with <see cref="PushForce"/> newtons.</summary>
    public bool PushBodies
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.PushBodies).X != 0.0f;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Character.PushBodies, value ? 1.0f : 0.0f);
    }

    public float PushForce
    {
        get => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.PushForce).X;
        set => InternalCallsPhysics2D.Set(EntityID, InternalCallsPhysics2D.Character.PushForce, value);
    }

    /// <summary>The layers it is in (bits).</summary>
    public uint Layer
    {
        get => InternalCallsPhysics2D.GetBits(EntityID, 1, 0);
        set => InternalCallsPhysics2D.SetBits(EntityID, 1, 0, value);
    }

    /// <summary>The layers that stop it (and the other's mask must have its layer).</summary>
    public uint Mask
    {
        get => InternalCallsPhysics2D.GetBits(EntityID, 1, 1);
        set => InternalCallsPhysics2D.SetBits(EntityID, 1, 1, value);
    }

    /// <summary>Where the physics has it now (the transform is drawn between two ticks when it moves in OnFixedUpdate).</summary>
    public Vector2 Position => InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.Position);

    /// <summary>
    /// Moves by <see cref="Velocity"/> * <paramref name="deltaTime"/>, sliding along what is in the way, and sets Velocity to what is
    /// left. True when it touched something.
    /// </summary>
    public bool MoveAndSlide(float deltaTime) => InternalCallsPhysics2D.MoveAndSlide(EntityID, deltaTime);

    /// <summary>Puts it there at once (no sweep, no smoothing from the old place).</summary>
    public void Teleport(Vector2 position) => InternalCallsPhysics2D.SetPose(EntityID, position, InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Body.Rotation).X);

    /// <summary>How many things the last <see cref="MoveAndSlide"/> touched.</summary>
    public int CollisionCount => (int)InternalCallsPhysics2D.Get(EntityID, InternalCallsPhysics2D.Character.CollisionCount).X;

    public Entity GetCollision(int index) => InternalCallsPhysics2D.GetCollision(EntityID, index, out RaycastHit2D hit) ? hit.Entity : default;

    /// <summary>The same with where and how: the point, and the normal away from the other one.</summary>
    public bool GetCollision(int index, out RaycastHit2D hit) => InternalCallsPhysics2D.GetCollision(EntityID, index, out hit);
}
