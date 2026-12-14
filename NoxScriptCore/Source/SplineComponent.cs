using System.Runtime.InteropServices;

namespace Nox;

public enum SplineDimension
{
    Space3D = 0,
    PlaneXY = 1,
    PlaneXZ = 2
}

public enum SplineKnotMode
{
    Linear = 0,
    AutoSmooth = 1,
    BezierAligned = 2,
    BezierBroken = 3
}

public enum SplineUpMode
{
    WorldUp = 0,
    ParallelTransport = 1,
    PlaneNormal = 2
}

[StructLayout(LayoutKind.Sequential)]
public struct SplineFrame
{
    public Vector3d Position;
    public Vector3  Forward;
    public Vector3  Right;
    public Vector3  Up;
    public Vector2  Scale;
}

/// <summary>
/// A continuous 2D or 3D parametric spline attached to an entity (knots in local space; evaluation supports both local and world space).
/// </summary>
public sealed class SplineComponent : Component
{
    internal override ComponentType Type => ComponentType.Spline;

    public double Length => InternalCalls.SplineGetLength(EntityID);
    public int KnotCount => InternalCalls.SplineGetKnotCount(EntityID);

    public bool ClosedLoop
    {
        get => InternalCalls.SplineGetClosed(EntityID);
        set => InternalCalls.SplineSetClosed(EntityID, value);
    }

    public SplineFrame EvaluateFrame(double distance, bool worldSpace = true) =>
        InternalCalls.SplineEvaluateFrame(EntityID, distance, worldSpace);

    public Vector3d EvaluatePosition(double distance, bool worldSpace = true) =>
        EvaluateFrame(distance, worldSpace).Position;

    public Vector3 EvaluateTangent(double distance, bool worldSpace = true) =>
        EvaluateFrame(distance, worldSpace).Forward;

    public float EvaluateCurvature(double distance) =>
        InternalCalls.SplineEvaluateCurvature(EntityID, distance);

    public float EvaluateSlopeRadians(double distance) =>
        InternalCalls.SplineEvaluateSlope(EntityID, distance);

    public double FindClosestDistance(Vector3d worldPosition) =>
        InternalCalls.SplineFindClosestDistance(EntityID, worldPosition);

    public int AddKnot(Vector3d localPosition, SplineKnotMode mode = SplineKnotMode.AutoSmooth) =>
        InternalCalls.SplineAddKnot(EntityID, localPosition, (int)mode);

    public void SetKnotPosition(int index, Vector3d localPosition) =>
        InternalCalls.SplineSetKnotPosition(EntityID, index, localPosition);

    public void RemoveKnot(int index) =>
        InternalCalls.SplineRemoveKnot(EntityID, index);

    public void Clear() => InternalCalls.SplineClear(EntityID);
}
