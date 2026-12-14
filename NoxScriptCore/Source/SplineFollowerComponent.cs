namespace Nox;

public enum SplineFollowerLoopMode
{
    Once = 0,
    Loop = 1,
    PingPong = 2
}

/// <summary>Moves an entity continuously along a <see cref="SplineComponent"/>.</summary>
public sealed class SplineFollowerComponent : Component
{
    internal override ComponentType Type => ComponentType.SplineFollower;

    public Entity SplineEntity
    {
        get => new(InternalCalls.SplineFollowerGetSplineEntity(EntityID));
        set => InternalCalls.SplineFollowerSetSplineEntity(EntityID, value.ID);
    }

    public double Distance
    {
        get => InternalCalls.SplineFollowerGetDistance(EntityID);
        set => InternalCalls.SplineFollowerSetDistance(EntityID, value);
    }

    public float Speed
    {
        get => InternalCalls.SplineFollowerGetSpeed(EntityID);
        set => InternalCalls.SplineFollowerSetSpeed(EntityID, value);
    }

    public bool Playing
    {
        get => InternalCalls.SplineFollowerGetPlaying(EntityID);
        set => InternalCalls.SplineFollowerSetPlaying(EntityID, value);
    }

    public SplineFollowerLoopMode Mode
    {
        get => (SplineFollowerLoopMode)InternalCalls.SplineFollowerGetMode(EntityID);
        set => InternalCalls.SplineFollowerSetMode(EntityID, (int)value);
    }
}
