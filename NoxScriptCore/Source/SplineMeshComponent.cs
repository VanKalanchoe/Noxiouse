namespace Nox;

public enum SplineProfileKind
{
    SourceMesh = 0,
    Ribbon = 1,
    Tube = 2,
    Box = 3
}

/// <summary>
/// Deforms a StaticMesh or procedural profile (Ribbon, Tube, Box) along a SplineComponent
/// into a meshlet DynamicMesh with optional 3D Jolt collision.
/// </summary>
public sealed class SplineMeshComponent : Component
{
    internal override ComponentType Type => ComponentType.SplineMesh;

    public SplineProfileKind Profile
    {
        get => (SplineProfileKind)InternalCalls.SplineMeshGetProfile(EntityID);
        set => InternalCalls.SplineMeshSetProfile(EntityID, (int)value);
    }

    public float Width
    {
        get => InternalCalls.SplineMeshGetWidth(EntityID);
        set => InternalCalls.SplineMeshSetWidth(EntityID, value);
    }

    public float Height
    {
        get => InternalCalls.SplineMeshGetHeight(EntityID);
        set => InternalCalls.SplineMeshSetHeight(EntityID, value);
    }

    public bool GenerateCollision
    {
        get => InternalCalls.SplineMeshGetGenerateCollision(EntityID);
        set => InternalCalls.SplineMeshSetGenerateCollision(EntityID, value);
    }

    public void Rebuild() => InternalCalls.SplineMeshRebuild(EntityID);
}
