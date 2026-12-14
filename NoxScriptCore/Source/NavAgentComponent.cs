namespace Nox;

/// <summary>
/// Crowd-steered navigation agent backed by DetourCrowd (drives CharacterController3D, RigidBody2D, or Transform).
/// </summary>
public sealed class NavAgentComponent : Component
{
    internal override ComponentType Type => ComponentType.NavAgent;

    public float Speed
    {
        get => InternalCalls.NavAgentGetSpeed(EntityID);
        set => InternalCalls.NavAgentSetSpeed(EntityID, value);
    }

    public float StoppingDistance
    {
        get => InternalCalls.NavAgentGetStoppingDistance(EntityID);
        set => InternalCalls.NavAgentSetStoppingDistance(EntityID, value);
    }

    public bool Enabled
    {
        get => InternalCalls.NavAgentGetEnabled(EntityID);
        set => InternalCalls.NavAgentSetEnabled(EntityID, value);
    }

    public Vector3 DesiredVelocity => InternalCalls.NavAgentGetDesiredVelocity(EntityID);
    public float RemainingDistance => InternalCalls.NavAgentGetRemainingDistance(EntityID);
    public bool Arrived => InternalCalls.NavAgentGetArrived(EntityID);
    public bool HasDestination => InternalCalls.NavAgentGetHasDestination(EntityID);

    public void SetDestination(Vector3 destination) => InternalCalls.NavAgentSetDestination(EntityID, destination);
    public void Stop() => InternalCalls.NavAgentStop(EntityID);
    public void Warp(Vector3 position) => InternalCalls.NavAgentWarp(EntityID, position);
}
