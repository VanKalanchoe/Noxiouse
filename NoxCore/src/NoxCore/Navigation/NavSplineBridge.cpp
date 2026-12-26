#include "NoxCore/Navigation/NavSplineBridge.h"

#include <algorithm>
#include <cmath>

namespace Nox
{
    std::vector<NavAreaBoxModifier> NavSplineBridge::BuildAreaModifiers3D(
        const SplineCurve& curve,
        float halfWidthWorld,
        float halfHeightWorld,
        NavAreaId areaId,
        float maxErrorWorld,
        float maxSegmentLengthWorld)
    {
        std::vector<NavAreaBoxModifier> out;
        if (!curve.IsValid())
            return out;

        const auto samples = curve.SamplePolyline(
            std::max(1.0, static_cast<double>(maxErrorWorld)),
            std::max(5.0, static_cast<double>(maxSegmentLengthWorld)));
        if (samples.size() < 2)
            return out;

        const double hw = std::max(1.0, static_cast<double>(halfWidthWorld));
        const double hh = std::max(1.0, static_cast<double>(halfHeightWorld));
        out.reserve(samples.size() - 1);

        for (size_t i = 1; i < samples.size(); ++i)
        {
            const glm::dvec3& a = samples[i - 1].Frame.Position;
            const glm::dvec3& b = samples[i].Frame.Position;
            NavAreaBoxModifier mod;
            mod.Min = glm::min(a, b) - glm::dvec3(hw, hh, hw);
            mod.Max = glm::max(a, b) + glm::dvec3(hw, hh, hw);
            mod.AreaId = areaId;
            out.push_back(mod);
        }
        return out;
    }

    NavPolygon2D NavSplineBridge::BuildRibbonPolygon2D(
        const SplineCurve& curve,
        NavSpaceMode mode,
        float halfWidthWorld,
        NavAreaId areaId,
        float maxErrorWorld,
        float maxSegmentLengthWorld)
    {
        NavPolygon2D poly;
        poly.AreaId = areaId;
        if (!curve.IsValid())
            return poly;

        const auto samples = curve.SamplePolyline(
            std::max(0.5, static_cast<double>(maxErrorWorld)),
            std::max(5.0, static_cast<double>(maxSegmentLengthWorld)));
        if (samples.size() < 2)
            return poly;

        const bool isXY = (mode != NavSpaceMode::PlaneXZ);
        auto project = [&](const glm::dvec3& p) -> glm::dvec2
        {
            return isXY ? glm::dvec2(p.x, p.y) : glm::dvec2(p.x, p.z);
        };

        const double hw = std::max(1.0, static_cast<double>(halfWidthWorld));
        std::vector<glm::dvec2> leftPts;
        std::vector<glm::dvec2> rightPts;
        leftPts.reserve(samples.size());
        rightPts.reserve(samples.size());

        for (size_t i = 0; i < samples.size(); ++i)
        {
            const glm::dvec2 p = project(samples[i].Frame.Position);
            glm::dvec2 tangent(1.0, 0.0);
            if (i == 0)
                tangent = project(samples[1].Frame.Position) - p;
            else if (i + 1 == samples.size())
                tangent = p - project(samples[i - 1].Frame.Position);
            else
                tangent = project(samples[i + 1].Frame.Position) - project(samples[i - 1].Frame.Position);

            const double len = glm::length(tangent);
            if (len > 1e-6)
                tangent /= len;
            else
                tangent = glm::dvec2(1.0, 0.0);

            const glm::dvec2 perp(-tangent.y, tangent.x);
            leftPts.push_back(p + perp * hw);
            rightPts.push_back(p - perp * hw);
        }

        poly.Points.reserve(leftPts.size() + rightPts.size());
        for (const glm::dvec2& p : leftPts)
            poly.Points.push_back(p);
        for (auto it = rightPts.rbegin(); it != rightPts.rend(); ++it)
            poly.Points.push_back(*it);
        return poly;
    }

    std::vector<NavOffMeshLinkDesc> NavSplineBridge::BuildOffMeshLinksFromGraph(
        const SplineGraph& graph,
        uint64_t requiredTags,
        float linkRadiusMeters,
        NavAreaId areaId)
    {
        std::vector<NavOffMeshLinkDesc> out;
        graph.ForEachEdge([&](const SplineGraphEdge& edge)
        {
            if (edge.Blocked)
                return;
            if (requiredTags != 0 && (edge.Tags & requiredTags) != requiredTags)
                return;
            const SplineGraphNode* a = graph.GetNode(edge.NodeA);
            const SplineGraphNode* b = graph.GetNode(edge.NodeB);
            if (!a || !b)
                return;

            NavOffMeshLinkDesc link;
            link.Start = (edge.Direction == SplineEdgeDirection::ReverseOnly) ? b->Position : a->Position;
            link.End = (edge.Direction == SplineEdgeDirection::ReverseOnly) ? a->Position : b->Position;
            link.RadiusMeters = std::max(linkRadiusMeters, 0.1f);
            link.Bidirectional = (edge.Direction == SplineEdgeDirection::Bidirectional);
            link.AreaId = areaId;
            link.Flags = kNavFlagOffMesh | kNavFlagWalk;
            out.push_back(link);
        });
        return out;
    }
}
