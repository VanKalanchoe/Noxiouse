#pragma once
// Interactive Editor viewport Spline & SplineGraph authoring tool (SP4 -- docs/plans/Splines_And_Navigation_Plan_2026-12.md).
// Editor-only state (not serialized). Toggled from the SplineComponent / SplineGraphComponent Inspector card.
//
// Controls while enabled in Edit mode:
//   SplineComponent:
//     - Left-click knot:       Select & drag knot (plane-constrained for PlaneXY / PlaneXZ, ground/camera plane for 3D)
//     - Left-click empty/Shift: Append a new knot at clicked ground/plane point
//     - Ctrl+Click curve:      Insert knot at closest point on curve
//   SplineGraphComponent:
//     - Left-click node:       Select node (or connect from active node with BuildSmoothConnect)
//     - Left-click empty:      Add node & auto-connect from active node
//     - Ctrl+Click edge:       SplitEdge at closest point (exact de Casteljau) and select new junction

#include "NoxCore/Spline/SplineGraph.h"

#include <cstdint>
#include <glm/glm.hpp>

namespace Nox
{
    struct SplineEditTool
    {
        bool Enabled = false;
        int32_t SelectedKnot = -1;
        int32_t HoveredKnot = -1;
        bool DraggingKnot = false;

        SplineGraphNodeId SelectedGraphNode{};
        SplineGraphNodeId HoveredGraphNode{};
        bool AutoConnectNewNodes = true;

        static SplineEditTool& Get()
        {
            static SplineEditTool tool;
            return tool;
        }

        void ResetSelection()
        {
            SelectedKnot = -1;
            HoveredKnot = -1;
            DraggingKnot = false;
            SelectedGraphNode = {};
            HoveredGraphNode = {};
        }
    };
}
