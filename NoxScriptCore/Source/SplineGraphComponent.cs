using System.Runtime.InteropServices;

namespace Nox;

public enum SplineEdgeDirection
{
    Bidirectional = 0,
    ForwardOnly = 1,
    ReverseOnly = 2
}

public readonly struct SplineNodeId : IEquatable<SplineNodeId>
{
    public ulong Handle { get; }
    public bool IsValid => (Handle >> 32) != 0;
    public SplineNodeId(ulong handle) => Handle = handle;
    public bool Equals(SplineNodeId other) => Handle == other.Handle;
    public override bool Equals(object? obj) => obj is SplineNodeId other && Equals(other);
    public override int GetHashCode() => Handle.GetHashCode();
    public static bool operator ==(SplineNodeId a, SplineNodeId b) => a.Handle == b.Handle;
    public static bool operator !=(SplineNodeId a, SplineNodeId b) => a.Handle != b.Handle;
}

public readonly struct SplineEdgeId : IEquatable<SplineEdgeId>
{
    public ulong Handle { get; }
    public bool IsValid => (Handle >> 32) != 0;
    public SplineEdgeId(ulong handle) => Handle = handle;
    public bool Equals(SplineEdgeId other) => Handle == other.Handle;
    public override bool Equals(object? obj) => obj is SplineEdgeId other && Equals(other);
    public override int GetHashCode() => Handle.GetHashCode();
    public static bool operator ==(SplineEdgeId a, SplineEdgeId b) => a.Handle == b.Handle;
    public static bool operator !=(SplineEdgeId a, SplineEdgeId b) => a.Handle != b.Handle;
}

[StructLayout(LayoutKind.Sequential)]
public struct SplineGraphCursor
{
    public ulong  EdgeHandle;
    public double Distance;
    public uint   ForwardFlag;
    private uint  _pad;

    public SplineEdgeId Edge
    {
        readonly get => new(EdgeHandle);
        set => EdgeHandle = value.Handle;
    }

    public bool Forward
    {
        readonly get => ForwardFlag != 0;
        set => ForwardFlag = value ? 1u : 0u;
    }

    public SplineGraphCursor(SplineEdgeId edge, double distance, bool forward = true)
    {
        EdgeHandle = edge.Handle;
        Distance = distance;
        ForwardFlag = forward ? 1u : 0u;
        _pad = 0;
    }
}

[StructLayout(LayoutKind.Sequential)]
public struct SplineGraphRouteStep
{
    public ulong  EdgeHandle;
    public double Length;
    public uint   ForwardFlag;
    private uint  _pad;

    public readonly SplineEdgeId Edge => new(EdgeHandle);
    public readonly bool Forward => ForwardFlag != 0;
}

[StructLayout(LayoutKind.Sequential)]
public struct SplineGraphSplitResult
{
    public uint  SuccessFlag;
    private uint _pad;
    public ulong NewNodeHandle;
    public ulong FirstEdgeHandle;
    public ulong SecondEdgeHandle;

    public readonly bool Success => SuccessFlag != 0;
    public readonly SplineNodeId NewNode => new(NewNodeHandle);
    public readonly SplineEdgeId FirstEdge => new(FirstEdgeHandle);
    public readonly SplineEdgeId SecondEdge => new(SecondEdgeHandle);
}

[StructLayout(LayoutKind.Sequential)]
public struct SplineGraphNearestPoint
{
    public uint     HitFlag;
    private uint    _pad;
    public ulong    EdgeHandle;
    public double   DistanceAlongEdge;
    public Vector3d Position;
    public double   DistanceToQuery;

    public readonly bool Hit => HitFlag != 0;
    public readonly SplineEdgeId Edge => new(EdgeHandle);
}

/// <summary>
/// Runtime-mutable spatial route network backed by SplineCurve edges: dynamic node/edge building, exact mid-edge splitting,
/// turn-constrained Edge-State A* pathfinding, continuous multi-edge cursor traversal, and policy-free occupancy/locks.
/// </summary>
public sealed class SplineGraphComponent : Component
{
    internal override ComponentType Type => ComponentType.SplineGraph;

    public int NodeCount => InternalCalls.SplineGraphGetNodeCount(EntityID);
    public int EdgeCount => InternalCalls.SplineGraphGetEdgeCount(EntityID);

    public void Clear() => InternalCalls.SplineGraphClear(EntityID);

    public SplineNodeId AddNode(Vector3d position, Vector3? axis = null, ulong tags = 0, ulong ownerEntity = 0) =>
        new(InternalCalls.SplineGraphAddNode(EntityID, position, axis ?? new Vector3(0.0f, 0.0f, 1.0f), tags, ownerEntity));

    public bool RemoveNode(SplineNodeId node, bool removeIncidentEdges = true) =>
        InternalCalls.SplineGraphRemoveNode(EntityID, node.Handle, removeIncidentEdges);

    public SplineEdgeId ConnectLine(SplineNodeId nodeA, SplineNodeId nodeB,
                                    SplineEdgeDirection direction = SplineEdgeDirection.Bidirectional,
                                    ulong tags = 0, float costMultiplier = 1.0f, ulong ownerEntity = 0) =>
        new(InternalCalls.SplineGraphConnectLine(EntityID, nodeA.Handle, nodeB.Handle, (int)direction, tags, costMultiplier, ownerEntity));

    public SplineEdgeId ConnectSmooth(SplineNodeId nodeA, Vector3 dirA, SplineNodeId nodeB, Vector3 dirB,
                                      SplineEdgeDirection direction = SplineEdgeDirection.Bidirectional,
                                      ulong tags = 0, float costMultiplier = 1.0f, ulong ownerEntity = 0) =>
        new(InternalCalls.SplineGraphConnectSmooth(EntityID, nodeA.Handle, dirA, nodeB.Handle, dirB, (int)direction, tags, costMultiplier, ownerEntity));

    public SplineGraphSplitResult SplitEdge(SplineEdgeId edge, double distanceFromNodeA) =>
        InternalCalls.SplineGraphSplitEdge(EntityID, edge.Handle, distanceFromNodeA);

    public SplineEdgeId MergePassThroughNode(SplineNodeId node) =>
        new(InternalCalls.SplineGraphMergePassThroughNode(EntityID, node.Handle));

    public bool RemoveEdge(SplineEdgeId edge, bool pruneOrphanNodes = false) =>
        InternalCalls.SplineGraphRemoveEdge(EntityID, edge.Handle, pruneOrphanNodes);

    public double GetEdgeLength(SplineEdgeId edge) => InternalCalls.SplineGraphGetEdgeLength(EntityID, edge.Handle);
    public bool SetEdgeBlocked(SplineEdgeId edge, bool blocked) => InternalCalls.SplineGraphSetEdgeBlocked(EntityID, edge.Handle, blocked);
    public bool SetEdgeCostMultiplier(SplineEdgeId edge, float costMultiplier) => InternalCalls.SplineGraphSetEdgeCost(EntityID, edge.Handle, costMultiplier);

    public bool SetTransitionAllowed(SplineNodeId node, SplineEdgeId fromEdge, SplineEdgeId toEdge, bool allowed) =>
        InternalCalls.SplineGraphSetTransitionAllowed(EntityID, node.Handle, fromEdge.Handle, toEdge.Handle, allowed);

    public bool IsTransitionAllowed(SplineNodeId node, SplineEdgeId fromEdge, SplineEdgeId toEdge) =>
        InternalCalls.SplineGraphIsTransitionAllowed(EntityID, node.Handle, fromEdge.Handle, toEdge.Handle);

    public SplineNodeId FindNearestNode(Vector3d queryPos, double maxRadius, ulong requiredTags = 0) =>
        new(InternalCalls.SplineGraphFindNearestNode(EntityID, queryPos, maxRadius, requiredTags));

    public SplineGraphNearestPoint FindNearestPoint(Vector3d queryPos, double maxRadius, ulong requiredEdgeTags = 0) =>
        InternalCalls.SplineGraphFindNearestPoint(EntityID, queryPos, maxRadius, requiredEdgeTags);

    public SplineGraphRouteStep[] FindPath(SplineEdgeId startEdge, bool startForward,
                                           SplineEdgeId goalEdge, bool goalForward,
                                           ulong requiredEdgeTags = 0, ulong forbiddenEdgeTags = 0) =>
        InternalCalls.SplineGraphFindPath(EntityID, startEdge.Handle, startForward, goalEdge.Handle, goalForward, requiredEdgeTags, forbiddenEdgeTags);

    public double AdvanceCursor(ref SplineGraphCursor cursor, double deltaDistance) =>
        InternalCalls.SplineGraphAdvanceCursor(EntityID, ref cursor, deltaDistance);

    public SplineFrame EvaluateCursorFrame(SplineGraphCursor cursor) =>
        InternalCalls.SplineGraphEvaluateCursorFrame(EntityID, cursor);

    // Policy-free occupancy & junction reservation helpers
    public void AddOccupancy(SplineEdgeId edge, double startDist, double endDist, ulong ownerId) =>
        InternalCalls.SplineGraphAddOccupancy(EntityID, edge.Handle, startDist, endDist, ownerId);

    public void RemoveOccupancyOwner(ulong ownerId) =>
        InternalCalls.SplineGraphRemoveOccupancyOwner(EntityID, ownerId);

    public bool DistanceToNextOccupant(SplineGraphCursor cursor, double maxLookahead, ulong ignoreOwnerId,
                                       out double gapDistance, out ulong occupantOwnerId) =>
        InternalCalls.SplineGraphDistanceToNextOccupant(EntityID, cursor, maxLookahead, ignoreOwnerId, out gapDistance, out occupantOwnerId);

    public bool TryReserveNode(SplineNodeId node, ulong ownerId) =>
        InternalCalls.SplineGraphTryReserveNode(EntityID, node.Handle, ownerId);

    public void ReleaseNode(SplineNodeId node, ulong ownerId) =>
        InternalCalls.SplineGraphReleaseNode(EntityID, node.Handle, ownerId);
}
