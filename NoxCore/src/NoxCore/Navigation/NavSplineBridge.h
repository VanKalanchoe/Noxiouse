#pragma once

#include "NoxCore/Navigation/NavTypes.h"
#include "NoxCore/Spline/SplineCurve.h"
#include "NoxCore/Spline/SplineGraph.h"

#include <vector>

namespace Nox
{
    // Optional bridge connecting Splines / SplineGraphs with NavWorld (SP4 / NAV4).
    // Strictly game-agnostic: stamps spline corridors as NavMesh area modifiers / 2D ribbons
    // and exposes SplineGraph edges as off-mesh navigation links (bridges, portals, crossings).
    class NavSplineBridge
    {
    public:
        // Generates 3D axis-aligned NavAreaBoxModifiers along a SplineCurve (e.g. road low-cost zone or unwalkable barrier).
        static std::vector<NavAreaBoxModifier> BuildAreaModifiers3D(
            const SplineCurve& curve,
            float halfWidthWorld,
            float halfHeightWorld,
            NavAreaId areaId,
            float maxErrorWorld = 10.0f,
            float maxSegmentLengthWorld = 200.0f);

        // Generates a single 2D corridor polygon ribbon along a 2D/2.5D SplineCurve (can be added to NavInputGeometry2D
        // as either a WalkablePolygon or an ObstaclePolygon!).
        static NavPolygon2D BuildRibbonPolygon2D(
            const SplineCurve& curve,
            NavSpaceMode mode,
            float halfWidthWorld,
            NavAreaId areaId,
            float maxErrorWorld = 5.0f,
            float maxSegmentLengthWorld = 150.0f);

        // Generates NavOffMeshLinkDesc entries from SplineGraph edges matching `requiredTags` (0 = all unblocked edges).
        static std::vector<NavOffMeshLinkDesc> BuildOffMeshLinksFromGraph(
            const SplineGraph& graph,
            uint64_t requiredTags = 0,
            float linkRadiusMeters = 0.6f,
            NavAreaId areaId = kNavAreaWalkable);
    };
}
