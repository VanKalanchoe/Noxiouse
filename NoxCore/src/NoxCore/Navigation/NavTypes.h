#pragma once

#include "NoxCore/Core/WorldUnits.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace Nox
{
    // Coordinate plane / dimensionality of a NavWorld (shared Detour runtime, dedicated 3D Recast & 2D Clipper2 bakers).
    enum class NavSpaceMode : uint8_t
    {
        Mode3D  = 0, // Full 3D Y-up world (Recast 3D tiled heightfield baker)
        PlaneXY = 1, // 2D XY world (Clipper2 exact polygon baker; Z is locked to PlaneHeight)
        PlaneXZ = 2  // 2.5D XZ world (Clipper2 exact polygon baker; Y is locked to PlaneHeight)
    };

    using NavAreaId = uint8_t;
    using NavObstacleId = uint32_t;

    inline constexpr NavAreaId kNavAreaNull = 0;
    inline constexpr NavAreaId kNavAreaWalkable = 63;
    inline constexpr uint32_t  kNavMaxAreas = 64;

    inline constexpr uint16_t kNavFlagWalk = 0x01;
    inline constexpr uint16_t kNavFlagOffMesh = 0x02;
    inline constexpr uint16_t kNavFlagDisabled = 0x8000;

    struct NavAgentProfile
    {
        std::string Name = "Default";
        float       RadiusMeters = 0.4f;
        float       HeightMeters = 1.8f;
        float       MaxClimbMeters = 0.4f;
        float       MaxSlopeDegrees = 45.0f;
        float       TileSizeMeters = 16.0f;
        float       CellSizeMeters = 0.15f;
        float       CellHeightMeters = 0.15f;
        uint32_t    MaxTiles = 1024;
        uint32_t    MaxPolysPerTile = 1024;
    };

    struct NavQueryFilter
    {
        uint16_t IncludeFlags = 0xFFFF;
        uint16_t ExcludeFlags = kNavFlagDisabled;
        std::array<float, kNavMaxAreas> AreaCosts = []()
        {
            std::array<float, kNavMaxAreas> costs{};
            costs.fill(1.0f);
            return costs;
        }();
    };

    struct NavOffMeshLinkDesc
    {
        glm::dvec3 Start{ 0.0 };
        glm::dvec3 End{ 0.0 };
        float      RadiusMeters = 0.5f;
        bool       Bidirectional = true;
        NavAreaId  AreaId = kNavAreaWalkable;
        uint16_t   Flags = kNavFlagOffMesh | kNavFlagWalk;
        uint32_t   UserId = 0;
    };

    struct NavAreaBoxModifier
    {
        glm::dvec3 Min{ 0.0 };
        glm::dvec3 Max{ 0.0 };
        NavAreaId  AreaId = kNavAreaWalkable;
    };

    struct NavInputGeometry3D
    {
        // Triangle positions in world units (double precision; converted to local float meters around NavWorld Origin).
        std::vector<glm::dvec3>       Positions;
        std::vector<uint32_t>         Indices;
        // Optional per-triangle area ID (empty = auto-classify walkable by slope).
        std::vector<NavAreaId>        TriangleAreas;
        std::vector<NavAreaBoxModifier> AreaModifiers;
        std::vector<NavOffMeshLinkDesc> OffMeshLinks;

        // Optional explicit bake bounds in world units (if BoundsMin >= BoundsMax, derived from Positions).
        glm::dvec3 BoundsMin{ 0.0 };
        glm::dvec3 BoundsMax{ 0.0 };
    };

    struct NavPolygon2D
    {
        // Vertices in 2D plane world units: (x, y) for PlaneXY, (x, z) for PlaneXZ.
        std::vector<glm::dvec2> Points;
        NavAreaId               AreaId = kNavAreaWalkable;
    };

    struct NavInputGeometry2D
    {
        // Walkable regions (unioned together).
        std::vector<NavPolygon2D>       WalkablePolygons;
        // Obstacles subtracted from walkable regions (automatically inflated by AgentProfile.RadiusMeters).
        std::vector<NavPolygon2D>       ObstaclePolygons;
        std::vector<NavOffMeshLinkDesc> OffMeshLinks;

        // Constant coordinate along the perpendicular axis (Z for PlaneXY, Y for PlaneXZ) in world units.
        double     PlaneHeight = 0.0;
        glm::dvec2 BoundsMin{ 0.0 };
        glm::dvec2 BoundsMax{ 0.0 };
    };

    struct NavSampleResult
    {
        bool       Valid = false;
        glm::dvec3 Position{ 0.0 };
        uint64_t   PolyRef = 0;
        NavAreaId  AreaId = kNavAreaNull;
    };

    struct NavPathResult
    {
        bool                    Valid = false;
        bool                    Partial = false;
        std::vector<glm::dvec3> Points;
        double                  TotalLength = 0.0;
    };

    struct NavRaycastResult
    {
        bool       Valid = false;
        bool       Hit = false;
        float      HitFraction = 1.0f; // 1.0 = clear line of sight along navmesh, < 1.0 = hit boundary
        glm::dvec3 HitPosition{ 0.0 };
        glm::vec3  HitNormal{ 0.0f };
    };

    struct NavDebugMesh
    {
        std::vector<glm::dvec3> Vertices;      // World-space triangle vertices
        std::vector<uint32_t>   Indices;       // 3 indices per triangle
        std::vector<NavAreaId>  TriangleAreas; // 1 area per triangle
        std::vector<glm::dvec3> BoundaryEdges; // Pairs of vertices (2 per boundary edge line segment)
    };

    using NavCrowdAgentId = int32_t;
    inline constexpr NavCrowdAgentId kInvalidNavCrowdAgent = -1;

    struct NavCrowdAgentParams
    {
        float RadiusWorld = WorldUnits::FromMeters(0.4f);
        float HeightWorld = WorldUnits::FromMeters(1.8f);
        float MaxAccelerationWorld = WorldUnits::FromMeters(8.0f);
        float MaxSpeedWorld = WorldUnits::FromMeters(4.0f);
        float SeparationWeight = 2.0f;
        bool  ObstacleAvoidance = true;
    };

    struct NavCrowdAgentState
    {
        bool       Valid = false;
        bool       Active = false;
        glm::dvec3 Position{ 0.0 };
        glm::vec3  Velocity{ 0.0f };        // World units / sec
        glm::vec3  DesiredVelocity{ 0.0f }; // World units / sec
        glm::dvec3 Target{ 0.0 };
        bool       HasTarget = false;
    };

    // Moving / uncarved obstacle fed into DetourCrowd local RVO avoidance (Unity/UE/Godot pattern:
    // stationary obstacles carve the NavMesh, moving obstacles use local velocity avoidance + smooth slide).
    struct NavDynamicObstacle
    {
        bool       IsCylinder = false;
        glm::dvec3 Center{ 0.0 };
        glm::dvec3 HalfExtentsWorld{ 0.0 }; // Box half-extents in world units
        float      YawRadians = 0.0f;       // Box yaw around +Y (3D/PlaneXZ) or +Z (PlaneXY)
        float      RadiusWorld = 0.0f;      // Cylinder radius in world units
        float      HeightWorld = 0.0f;      // Cylinder full height in world units
        glm::vec3  VelocityWorld{ 0.0f };   // World units / sec
    };
}
