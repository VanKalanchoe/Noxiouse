#pragma once

// Strictly private backend header -- never include from public NoxCore headers.
#include "NoxCore/Navigation/NavTypes.h"

#include <cstdint>
#include <vector>

namespace Nox::NavBackend
{
    struct BuiltNavTileData
    {
        std::vector<uint8_t> Data; // Ready for dtNavMesh::addTile (must be copied into dtAlloc buffer)
        int32_t Tx = 0;
        int32_t Ty = 0;
        int32_t Layer = 0;
    };

    // Exact 2D polygon baker (PolyClipping/Clipper2 3.0.0) for NavSpaceMode::PlaneXY and PlaneXZ.
    // Performs exact 64-bit integer boolean union of walkable regions, obstacle radius inflation & subtraction,
    // per-tile rectangular clipping, hole bridging + ear-clipping triangulation + Hertel-Mehlhorn convex merging
    // (<= 6 vertices per polygon), and emits standard Detour dtNavMesh tiles (identical runtime to 3D!).
    std::vector<BuiltNavTileData> BuildNavTiles2D(
        const NavInputGeometry2D& input,
        const NavAgentProfile& profile,
        NavSpaceMode mode,
        const glm::dvec3& originWorld,
        float worldUnitsPerMeter,
        float outGridOrigin[3],
        float& outTileWorldSize,
        int32_t singleTileX = INT32_MIN,
        int32_t singleTileZ = INT32_MIN);
}
