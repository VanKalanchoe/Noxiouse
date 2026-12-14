namespace Nox;

/// <summary>
/// Spawns and maintains evenly-spaced or fixed-count mesh instances along a SplineComponent.
/// </summary>
public sealed class SplineInstancerComponent : Component
{
    internal override ComponentType Type => ComponentType.SplineInstancer;

    public float Spacing
    {
        get => InternalCalls.SplineInstancerGetSpacing(EntityID);
        set => InternalCalls.SplineInstancerSetSpacing(EntityID, value);
    }

    public int Count
    {
        get => InternalCalls.SplineInstancerGetCount(EntityID);
        set => InternalCalls.SplineInstancerSetCount(EntityID, value);
    }

    public int ActiveInstanceCount => InternalCalls.SplineInstancerGetActiveCount(EntityID);

    public void Rebuild() => InternalCalls.SplineInstancerRebuild(EntityID);
}
