#pragma once

#include "NoxCore/Navigation/NavTypes.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace Nox
{
    // Generic 3D + 2D Navigation Mesh world.
    // Unified Detour runtime (dtNavMesh + dtNavMeshQuery + dtTileCache) with dedicated bakers:
    //   - Mode3D:  Recast 3D tiled heightfield baker + DetourTileCache fast obstacle carving
    //   - PlaneXY / PlaneXZ: Clipper2 exact 2D polygon union/difference + Delaunay/convex decomposition
    // All third-party headers remain strictly encapsulated inside Navigation/Backends/.
    class NavWorld
    {
    public:
        explicit NavWorld(NavSpaceMode mode = NavSpaceMode::Mode3D, float worldUnitsPerMeter = WorldUnits::PerMeter());
        ~NavWorld();

        NavWorld(NavWorld&&) noexcept;
        NavWorld& operator=(NavWorld&&) noexcept;
        NavWorld(const NavWorld&) = delete;
        NavWorld& operator=(const NavWorld&) = delete;

        // Configuration
        NavSpaceMode GetSpaceMode() const;
        void SetSpaceMode(NavSpaceMode mode);

        float GetWorldUnitsPerMeter() const;
        void SetWorldUnitsPerMeter(float unitsPerMeter);

        // Large World Coordinate origin (world units). Navmesh tiles store local float meters relative to Origin.
        const glm::dvec3& GetOrigin() const;
        void SetOrigin(const glm::dvec3& origin);

        // Multi-agent profiles (e.g. Humanoid, Large Vehicle, Small Drone)
        uint32_t AddProfile(const NavAgentProfile& profile);
        uint32_t GetProfileCount() const;
        const NavAgentProfile* GetProfile(uint32_t profileIndex) const;
        void SetProfile(uint32_t profileIndex, const NavAgentProfile& profile);

        // Baking (3D Recast tiled + TileCache, or 2D Clipper2 exact polygons)
        bool Bake3D(uint32_t profileIndex, const NavInputGeometry3D& input);
        bool BakeTile3D(uint32_t profileIndex, int32_t tx, int32_t tz, const NavInputGeometry3D& input);

        bool Bake2D(uint32_t profileIndex, const NavInputGeometry2D& input);
        bool BakeTile2D(uint32_t profileIndex, int32_t tx, int32_t tz, const NavInputGeometry2D& input);

        void ClearProfile(uint32_t profileIndex);
        void ClearAll();

        bool IsBaked(uint32_t profileIndex = 0) const;
        uint32_t GetTileCount(uint32_t profileIndex = 0) const;

        // Unified thread-safe runtime queries (work identically for Mode3D, PlaneXY, and PlaneXZ)
        NavSampleResult FindNearestPoint(
            uint32_t profileIndex,
            const glm::dvec3& position,
            const glm::dvec3& searchExtents = glm::dvec3(500.0),
            const NavQueryFilter& filter = {}) const;

        NavPathResult FindPath(
            uint32_t profileIndex,
            const glm::dvec3& start,
            const glm::dvec3& end,
            const NavQueryFilter& filter = {},
            uint32_t maxPoints = 512) const;

        NavRaycastResult Raycast(
            uint32_t profileIndex,
            const glm::dvec3& start,
            const glm::dvec3& end,
            const NavQueryFilter& filter = {}) const;

        // Tier-1 fast runtime obstacle carving (DetourTileCache)
        NavObstacleId AddCylinderObstacle(
            uint32_t profileIndex,
            const glm::dvec3& position,
            float radiusWorld,
            float heightWorld);

        NavObstacleId AddBoxObstacle(
            uint32_t profileIndex,
            const glm::dvec3& center,
            const glm::dvec3& halfExtentsWorld,
            float yawRadians = 0.0f);

        void RemoveObstacle(uint32_t profileIndex, NavObstacleId obstacleId);
        // Processes pending TileCache obstacle updates. Returns true when all tiles are up to date.
        bool UpdateObstacles(uint32_t profileIndex, uint32_t maxUpdates = 64);

        // Multi-agent local steering & avoidance (DetourCrowd, unified 3D + 2D)
        NavCrowdAgentId AddCrowdAgent(uint32_t profileIndex, const glm::dvec3& position, const NavCrowdAgentParams& params);
        void RemoveCrowdAgent(uint32_t profileIndex, NavCrowdAgentId agentId);
        void UpdateCrowdAgentParams(uint32_t profileIndex, NavCrowdAgentId agentId, const NavCrowdAgentParams& params);
        bool SetCrowdAgentTarget(uint32_t profileIndex, NavCrowdAgentId agentId, const glm::dvec3& target);
        void StopCrowdAgent(uint32_t profileIndex, NavCrowdAgentId agentId);
        bool TeleportCrowdAgent(uint32_t profileIndex, NavCrowdAgentId agentId, const glm::dvec3& position, const NavCrowdAgentParams& params);
        // Replaces the moving-obstacle list avoided locally (RVO + smooth slide) during UpdateCrowd without carving tiles.
        void SetDynamicAvoidanceObstacles(uint32_t profileIndex, const std::vector<NavDynamicObstacle>& obstacles);
        void UpdateCrowd(uint32_t profileIndex, float deltaTimeSeconds);
        NavCrowdAgentState GetCrowdAgentState(uint32_t profileIndex, NavCrowdAgentId agentId) const;

        // Monotonic revision counter bumped whenever tiles or obstacles change (for Editor debug mesh caching).
        uint64_t GetRevision() const;

        // Debug visualization mesh for Editor overlay
        NavDebugMesh BuildDebugMesh(uint32_t profileIndex = 0) const;

        // Zstd-compressed binary serialization (NOXNAV01 -- for .nnav files & packaged builds)
        std::vector<uint8_t> SerializeBinary() const;
        bool DeserializeBinary(const uint8_t* data, size_t size);

        // World Partition per-cell tile streaming (NAV4): export / stream-in / unload tiles for a spatial region
        // in ~0.1 ms via dtNavMesh::addTile / removeTile without rebaking.
        std::vector<uint8_t> ExportTilesInBounds(uint32_t profileIndex, const glm::dvec3& boundsMin, const glm::dvec3& boundsMax) const;
        uint32_t AddTilesFromBinary(uint32_t profileIndex, const uint8_t* data, size_t size);
        uint32_t RemoveTilesInBounds(uint32_t profileIndex, const glm::dvec3& boundsMin, const glm::dvec3& boundsMax);

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };
}
