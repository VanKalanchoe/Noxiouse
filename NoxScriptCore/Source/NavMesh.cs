using System;

namespace Nox;

/// <summary>
/// Unified 3D (Recast) and 2D (Clipper2) Navigation Mesh query and runtime obstacle API.
/// Works identically across Mode3D, PlaneXY, and PlaneXZ worlds.
/// </summary>
public static class NavMesh
{
    public static bool IsBaked => InternalCalls.NavMeshIsBaked(0);
    public static int TileCount => InternalCalls.NavMeshGetTileCount(0);

    public static bool Bake(bool async = false) => InternalCalls.NavMeshBake(async);
    public static void Clear() => InternalCalls.NavMeshClear();

    public static bool SamplePosition(Vector3 position, out Vector3 nearestPosition, float searchRadius = 500.0f, uint profileIndex = 0) =>
        InternalCalls.NavMeshSamplePosition(profileIndex, position, searchRadius, out nearestPosition);

    public static Vector3[] FindPath(Vector3 start, Vector3 end, uint profileIndex = 0) =>
        InternalCalls.NavMeshFindPath(profileIndex, start, end);

    public static bool Raycast(Vector3 start, Vector3 end, out Vector3 hitPosition, out Vector3 hitNormal, out float hitFraction, uint profileIndex = 0) =>
        InternalCalls.NavMeshRaycast(profileIndex, start, end, out hitPosition, out hitNormal, out hitFraction);

    public static uint AddBoxObstacle(Vector3 center, Vector3 halfExtents, float yawRadians = 0.0f, uint profileIndex = 0) =>
        InternalCalls.NavMeshAddBoxObstacle(profileIndex, center, halfExtents, yawRadians);

    public static uint AddCylinderObstacle(Vector3 position, float radius, float height, uint profileIndex = 0) =>
        InternalCalls.NavMeshAddCylinderObstacle(profileIndex, position, radius, height);

    public static void RemoveObstacle(uint obstacleId, uint profileIndex = 0) =>
        InternalCalls.NavMeshRemoveObstacle(profileIndex, obstacleId);

    public static bool UpdateObstacles(uint profileIndex = 0) =>
        InternalCalls.NavMeshUpdateObstacles(profileIndex);
}
