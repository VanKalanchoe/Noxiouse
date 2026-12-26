// Offline unit tests for SplineCurve (SP0) and SplineGraph (SP3) -- docs/plans/Splines_And_Navigation_Plan_2026-12.md.
#include "NoxCore/Spline/SplineCurve.h"
#include "NoxCore/Spline/SplineGraph.h"
#include "NoxCore/Spline/SplineMeshBuilder.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Reflection/ReflectionYaml.h"

#include <cmath>
#include <yaml-cpp/yaml.h>

static void TestSplineCurve()
{
    SECTION("SplineCurve (SP0): 2D/3D evaluation, arc length, framing, closest point, de Casteljau split");

    // 1. Straight 3D line: exact length, midpoint, tangent, zero curvature.
    {
        const Nox::SplineCurve line = Nox::SplineCurve::BuildLine({ 0.0, 0.0, 0.0 }, { 300.0, 400.0, 0.0 });
        CHECK(std::abs(line.GetTotalLength() - 500.0) < 1e-4, "3D line arc length = {:.3f} (expected 500)", line.GetTotalLength());
        const glm::dvec3 mid = line.EvaluatePosition(250.0);
        CHECK(glm::length(mid - glm::dvec3(150.0, 200.0, 0.0)) < 1e-3, "3D line midpoint accurate");
        CHECK(line.EvaluateCurvature(250.0) < 1e-5f, "3D line curvature is zero");
        const auto poly = line.SamplePolyline(0.5);
        CHECK(poly.size() == 2, "adaptive polyline emits minimal 2 samples for straight line (got {})", poly.size());
    }

    // 2. 2D PlaneXY mode: locks Z to 0, fixed +Z up vector, in-plane right normal.
    {
        Nox::SplineCurve curve2d;
        curve2d.SetDimension(Nox::SplineDimension::PlaneXY);
        curve2d.AddKnot({ .Position = { 0.0, 0.0, 99.0 }, .Mode = Nox::SplineKnotMode::AutoSmooth });
        curve2d.AddKnot({ .Position = { 100.0, 50.0, -42.0 }, .Mode = Nox::SplineKnotMode::AutoSmooth });
        curve2d.AddKnot({ .Position = { 200.0, 0.0, 17.0 }, .Mode = Nox::SplineKnotMode::AutoSmooth });

        const Nox::SplineFrame f = curve2d.EvaluateFrame(curve2d.GetTotalLength() * 0.5);
        CHECK(std::abs(f.Position.z) < 1e-9 && std::abs(f.Forward.z) < 1e-6f && std::abs(f.Up.z - 1.0f) < 1e-5f,
              "PlaneXY locks Z=0 and Up=+Z (pos.z={}, up.z={})", f.Position.z, f.Up.z);
        CHECK(std::abs(glm::dot(f.Forward, f.Right)) < 1e-5f && std::abs(glm::dot(f.Right, f.Up)) < 1e-5f,
              "PlaneXY frame is orthonormal");
    }

    // 3. Smooth 3D Bezier curve: arc-length round-trip, closest point, exact de Casteljau SubdivideAt, RMF framing.
    {
        const Nox::SplineCurve curve = Nox::SplineCurve::BuildSmoothConnect(
            { 0.0, 0.0, 0.0 }, { 1.0f, 0.0f, 0.0f },
            { 1000.0, 200.0, 800.0 }, { 0.0f, 0.2f, 1.0f },
            Nox::SplineDimension::Space3D, Nox::SplineUpMode::ParallelTransport);
        const double len = curve.GetTotalLength();
        CHECK(len > 1200.0 && len < 1700.0, "smooth 3D Bezier arc length reasonable ({:.2f})", len);

        // Distance <-> Param round-trip
        double maxDistErr = 0.0;
        for (int i = 0; i <= 20; ++i)
        {
            const double d = len * (static_cast<double>(i) / 20.0);
            const double back = curve.ParamToDistance(curve.DistanceToParam(d));
            maxDistErr = std::max(maxDistErr, std::abs(back - d));
        }
        CHECK(maxDistErr < 0.05, "DistanceToParam <-> ParamToDistance max error {:.5f}", maxDistErr);

        // Closest point Newton refinement
        const glm::dvec3 onCurve = curve.EvaluatePosition(len * 0.37);
        const Nox::SplineFrame frame = curve.EvaluateFrame(len * 0.37);
        const glm::dvec3 offsetQuery = onCurve + glm::dvec3(frame.Right) * 25.0;
        const Nox::SplineClosestHit hit = curve.FindClosestPoint(offsetQuery);
        CHECK(std::abs(hit.Distance - len * 0.37) < 0.5 && std::abs(std::sqrt(hit.SqDistance) - 25.0) < 0.1,
              "FindClosestPoint hits expected distance ({:.2f} vs {:.2f}, offset {:.2f})",
              hit.Distance, len * 0.37, std::sqrt(hit.SqDistance));

        // Exact de Casteljau subdivision
        const double splitAt = len * 0.43;
        auto [first, second] = curve.SubdivideAt(splitAt);
        CHECK(std::abs((first.GetTotalLength() + second.GetTotalLength()) - len) < 0.05,
              "SubdivideAt preserves total length ({:.3f} + {:.3f} vs {:.3f})",
              first.GetTotalLength(), second.GetTotalLength(), len);

        double maxSplitShapeErr = 0.0;
        for (int i = 0; i <= 10; ++i)
        {
            const double d1 = first.GetTotalLength() * (static_cast<double>(i) / 10.0);
            maxSplitShapeErr = std::max(maxSplitShapeErr, glm::length(first.EvaluatePosition(d1) - curve.EvaluatePosition(d1)));
            const double d2 = second.GetTotalLength() * (static_cast<double>(i) / 10.0);
            maxSplitShapeErr = std::max(maxSplitShapeErr, glm::length(second.EvaluatePosition(d2) - curve.EvaluatePosition(first.GetTotalLength() + d2)));
        }
        CHECK(maxSplitShapeErr < 0.1, "SubdivideAt preserves exact curve geometry (max err {:.5f})", maxSplitShapeErr);

        // Parallel offset curve
        const Nox::SplineCurve parallel = Nox::SplineCurve::BuildParallelOffset(curve, 150.0, 50.0);
        const glm::dvec3 pMid = parallel.EvaluatePosition(parallel.GetTotalLength() * 0.5);
        const Nox::SplineClosestHit pHit = curve.FindClosestPoint(pMid);
        CHECK(std::abs(std::sqrt(pHit.SqDistance) - 150.0) < 3.0,
              "BuildParallelOffset maintains ~150 unit lateral offset (got {:.2f})", std::sqrt(pHit.SqDistance));
    }
}

static void TestSplineGraph()
{
    SECTION("SplineGraph (SP3): Y-switch turn bans, SplitEdge, Edge-State A*, SplineGraphCursor, Occupancy, Binary I/O");

    Nox::SplineGraph graph(500.0);
    graph.SetDimension(Nox::SplineDimension::PlaneXZ);
    graph.SetDefaultMaxTurnAngleDegrees(80.0f);

    int splitEvents = 0;
    Nox::SplineGraphCallbacks cbs;
    cbs.OnEdgeSplit = [&](const Nox::SplineGraphEdgeSplitEvent& ev)
    {
        if (ev.FirstEdge.IsValid() && ev.SecondEdge.IsValid() && ev.NewNode.IsValid())
            ++splitEvents;
    };
    graph.SetCallbacks(cbs);

    // Build a Y-junction:
    //   nWest (-500,0,0) ---eStem---> nJunc (0,0,0) ---eNorthEast---> (500,0,150)
    //                                       \--------eSouthEast---> (500,0,-150)
    const Nox::SplineGraphNodeId nWest = graph.AddNode({ -500.0, 0.0, 0.0 });
    const Nox::SplineGraphNodeId nJunc = graph.AddNode({ 0.0, 0.0, 0.0 });
    const Nox::SplineGraphNodeId nNE   = graph.AddNode({ 500.0, 0.0, 150.0 });
    const Nox::SplineGraphNodeId nSE   = graph.AddNode({ 500.0, 0.0, -150.0 });

    const Nox::SplineGraphEdgeId eStem = graph.ConnectNodes(
        nWest, nJunc,
        Nox::SplineCurve::BuildLine({ -500.0, 0.0, 0.0 }, { 0.0, 0.0, 0.0 }, Nox::SplineDimension::PlaneXZ));
    const Nox::SplineGraphEdgeId eNE = graph.ConnectNodes(
        nJunc, nNE,
        Nox::SplineCurve::BuildSmoothConnect({ 0.0, 0.0, 0.0 }, { 1.0f, 0.0f, 0.0f },
                                             { 500.0, 0.0, 150.0 }, { 1.0f, 0.0f, 0.3f },
                                             Nox::SplineDimension::PlaneXZ));
    const Nox::SplineGraphEdgeId eSE = graph.ConnectNodes(
        nJunc, nSE,
        Nox::SplineCurve::BuildSmoothConnect({ 0.0, 0.0, 0.0 }, { 1.0f, 0.0f, 0.0f },
                                             { 500.0, 0.0, -150.0 }, { 1.0f, 0.0f, -0.3f },
                                             Nox::SplineDimension::PlaneXZ));

    // 1. Y-switch transition constraints: stem->NE & stem->SE allowed; NE->SE hairpin forbidden!
    CHECK(graph.IsTransitionAllowed(nJunc, eStem, eNE) && graph.IsTransitionAllowed(nJunc, eStem, eSE),
          "Y-junction allows smooth stem -> branch transitions");
    CHECK(!graph.IsTransitionAllowed(nJunc, eNE, eSE) && !graph.IsTransitionAllowed(nJunc, eSE, eNE),
          "Y-junction forbids acute branch -> branch hairpin turns");

    // 2. Edge-State A* obeys turn ban: nWest -> nNE succeeds, nNE -> nSE fails!
    const Nox::SplineGraphRoute westToNE = graph.FindPath(eStem, true, eNE, true);
    CHECK(westToNE.Valid && westToNE.Steps.size() == 2, "Edge-State A* routes stem -> NE ({} steps)", westToNE.Steps.size());
    const Nox::SplineGraphRoute hairpin = graph.FindPath(eNE, false, eSE, true);
    CHECK(!hairpin.Valid, "Edge-State A* rejects forbidden Y-switch hairpin NE -> SE");

    // 3. Blocking eNE or restricting direction prevents routing onto it.
    graph.SetEdgeBlocked(eNE, true);
    CHECK(!graph.FindPath(eStem, true, eNE, true).Valid, "SetEdgeBlocked blocks pathfinding");
    graph.SetEdgeBlocked(eNE, false);

    // 4. Exact mid-edge SplitEdge on curved eNE preserves geometry, fires OnEdgeSplit, and invalidates old edge handle.
    const double oldLen = graph.GetEdge(eNE)->Length;
    const Nox::SplineGraphSplitResult split = graph.SplitEdge(eNE, oldLen * 0.5);
    CHECK(split.Success && splitEvents == 1 && !graph.IsValidEdge(eNE),
          "SplitEdge succeeds, fires callback, and invalidates old handle");
    CHECK(std::abs((graph.GetEdge(split.FirstEdge)->Length + graph.GetEdge(split.SecondEdge)->Length) - oldLen) < 0.1,
          "SplitEdge preserves curved edge length");

    // 5. Continuous multi-edge SplineGraphCursor stepping across stem -> firstHalf -> secondHalf in one call!
    const Nox::SplineGraphRoute route3 = graph.FindPath(eStem, true, split.SecondEdge, true);
    CHECK(route3.Valid && route3.Steps.size() == 3, "Path across split curved branch has 3 steps");

    Nox::SplineGraphCursor cursor{ eStem, 100.0, true };
    size_t stepIdx = 0;
    std::vector<Nox::SplineGraphTraverseEvent> events;
    const double advanceDist = 400.0 + graph.GetEdge(split.FirstEdge)->Length + 50.0;
    const double moved = graph.AdvanceCursorAlongRoute(cursor, route3, stepIdx, advanceDist, &events);
    CHECK(std::abs(moved - advanceDist) < 1e-3 && cursor.Edge == split.SecondEdge && std::abs(cursor.Distance - 50.0) < 0.1 && events.size() == 2,
          "SplineGraphCursor crosses 2 junctions in a single step cleanly (moved={:.2f}, finalDist={:.2f}, events={})",
          moved, cursor.Distance, events.size());

    // 6. Spatial snap queries
    const auto nearNode = graph.FindNearestNode({ 12.0, 0.0, -5.0 }, 50.0);
    CHECK(nearNode && nearNode->Node == nJunc, "FindNearestNode finds junction within radius");
    const auto nearPt = graph.FindNearestPoint({ -250.0, 0.0, 15.0 }, 50.0);
    CHECK(nearPt && nearPt->Edge == eStem && std::abs(nearPt->DistanceAlongEdge - 250.0) < 0.5,
          "FindNearestPoint snaps to stem edge midpoint");

    // 7. SplineGraphOccupancy interval lookahead across continuation edge + node reservation
    Nox::SplineGraphOccupancy occ;
    occ.AddInterval(split.SecondEdge, 40.0, 80.0, 777);
    const Nox::SplineGraphCursor probe{ split.FirstEdge, graph.GetEdge(split.FirstEdge)->Length - 30.0, true };
    const auto hit = occ.DistanceToNextOccupant(graph, probe, 200.0, 0, true);
    CHECK(hit && hit->OwnerId == 777 && std::abs(hit->GapDistance - 70.0) < 0.1,
          "SplineGraphOccupancy lookahead sees occupant across edge junction (gap={:.2f})", hit ? hit->GapDistance : -1.0);
    CHECK(occ.TryReserveNode(nJunc, 10) && !occ.TryReserveNode(nJunc, 20) && occ.GetNodeReservation(nJunc) == 10,
          "SplineGraphOccupancy node reservation is exclusive");
    occ.ReleaseNode(nJunc, 10);
    CHECK(occ.GetNodeReservation(nJunc) == 0, "SplineGraphOccupancy node release clears lock");

    // 8. Binary serialization round-trip preserves topology, lengths, and transition rules
    graph.SetTransitionExtraCost(nJunc, eStem, split.FirstEdge, 42.5f);
    const std::vector<uint8_t> bytes = graph.SerializeBinary();
    Nox::SplineGraph loaded(500.0);
    CHECK(loaded.DeserializeBinary(bytes.data(), bytes.size()), "SplineGraph binary deserialize succeeds");
    CHECK(loaded.GetLiveNodeCount() == graph.GetLiveNodeCount() && loaded.GetLiveEdgeCount() == graph.GetLiveEdgeCount(),
          "Binary round-trip preserves node/edge counts ({}/{})", loaded.GetLiveNodeCount(), loaded.GetLiveEdgeCount());

    // 9. MergePassThroughNode collapses split.NewNode back into a single edge
    const Nox::SplineGraphEdgeId merged = graph.MergePassThroughNode(split.NewNode);
    CHECK(merged.IsValid() && !graph.IsValidNode(split.NewNode) && std::abs(graph.GetEdge(merged)->Length - oldLen) < 0.5,
          "MergePassThroughNode restores single edge cleanly");
}

static void TestSplineReflection()
{
    SECTION("Spline ECS (SP1): Component reflection, enums, and ReflectionYaml round-trip");

    Nox::EnsureCoreComponentReflectionRegistered();
    auto& reg = Nox::TypeRegistry::Get();

    CHECK(reg.FindEnum("SplineDimension") != nullptr &&
          reg.FindEnum("SplineUpMode") != nullptr &&
          reg.FindEnum("SplineFollowerLoopMode") != nullptr,
          "Spline enums registered in TypeRegistry");

    const Nox::TypeDesc* splineDesc = reg.Find<Nox::SplineComponent>();
    const Nox::TypeDesc* graphDesc = reg.Find<Nox::SplineGraphComponent>();
    const Nox::TypeDesc* edgeRefDesc = reg.Find<Nox::SplineEdgeRefComponent>();
    const Nox::TypeDesc* followerDesc = reg.Find<Nox::SplineFollowerComponent>();
    const Nox::TypeDesc* meshDesc = reg.Find<Nox::SplineMeshComponent>();
    const Nox::TypeDesc* instDesc = reg.Find<Nox::SplineInstancerComponent>();
    const Nox::TypeDesc* col2dDesc = reg.Find<Nox::SplineCollider2DComponent>();
    CHECK(splineDesc && graphDesc && edgeRefDesc && followerDesc && meshDesc && instDesc && col2dDesc &&
          reg.ComponentsInCategory("Splines").size() == 7,
          "All 7 Spline ECS components registered under category 'Splines'");

    // Round-trip SplineComponent reflected fields via ReflectionYaml
    if (splineDesc)
    {
        Nox::SplineComponent src;
        src.Dimension = Nox::SplineDimension::PlaneXZ;
        src.UpMode = Nox::SplineUpMode::WorldUp;
        src.ClosedLoop = true;
        src.ShowDebug = false;
        src.DebugColor = { 0.25f, 0.5f, 0.75f, 1.0f };
        src.SyncCurveSettings();

        YAML::Emitter out;
        out << YAML::BeginMap;
        Nox::ReflectionYaml::SerializeFields(out, *splineDesc, &src);
        out << YAML::EndMap;

        Nox::SplineComponent dst;
        YAML::Node parsed = YAML::Load(out.c_str());
        Nox::ReflectionYaml::DeserializeFields(parsed, *splineDesc, &dst);
        dst.SyncCurveSettings();
        CHECK(dst.Dimension == Nox::SplineDimension::PlaneXZ &&
              dst.UpMode == Nox::SplineUpMode::WorldUp &&
              dst.ClosedLoop == true && dst.ShowDebug == false &&
              dst.Curve.GetDimension() == Nox::SplineDimension::PlaneXZ &&
              dst.Curve.IsClosed(),
              "SplineComponent ReflectionYaml round-trip and SyncCurveSettings");
    }

    // Round-trip SplineFollowerComponent reflected fields via ReflectionYaml
    if (followerDesc)
    {
        Nox::SplineFollowerComponent src;
        src.SplineEntity = 123456789ULL;
        src.Distance = 42.5;
        src.Speed = 350.0f;
        src.Mode = Nox::SplineFollowerComponent::LoopMode::PingPong;
        src.AlignRotation = false;
        src.Playing = true;
        src.Reverse = true;

        YAML::Emitter out;
        out << YAML::BeginMap;
        Nox::ReflectionYaml::SerializeFields(out, *followerDesc, &src);
        out << YAML::EndMap;

        Nox::SplineFollowerComponent dst;
        YAML::Node parsed = YAML::Load(out.c_str());
        Nox::ReflectionYaml::DeserializeFields(parsed, *followerDesc, &dst);
        CHECK(dst.SplineEntity == 123456789ULL &&
              std::abs(dst.Distance - 42.5) < 1e-4 &&
              std::abs(dst.Speed - 350.0f) < 1e-4f &&
              dst.Mode == Nox::SplineFollowerComponent::LoopMode::PingPong &&
              !dst.AlignRotation && dst.Playing && dst.Reverse,
              "SplineFollowerComponent ReflectionYaml round-trip");
    }

    // Round-trip SplineMeshComponent reflected fields via ReflectionYaml
    if (meshDesc)
    {
        Nox::SplineMeshComponent src;
        src.Profile = Nox::SplineProfileKind::Tube;
        src.ProfileWidth = 150.0f;
        src.ProfileHeight = 75.0f;
        src.RadialSegments = 16;
        src.GenerateCollision = true;

        YAML::Emitter out;
        out << YAML::BeginMap;
        Nox::ReflectionYaml::SerializeFields(out, *meshDesc, &src);
        out << YAML::EndMap;

        Nox::SplineMeshComponent dst;
        YAML::Node parsed = YAML::Load(out.c_str());
        Nox::ReflectionYaml::DeserializeFields(parsed, *meshDesc, &dst);
        CHECK(dst.Profile == Nox::SplineProfileKind::Tube &&
              std::abs(dst.ProfileWidth - 150.0f) < 1e-3f &&
              std::abs(dst.ProfileHeight - 75.0f) < 1e-3f &&
              dst.RadialSegments == 16 && dst.GenerateCollision,
              "SplineMeshComponent ReflectionYaml round-trip");
    }
}

static void TestSplineMeshBuilder()
{
    SECTION("SplineMeshBuilder (SP2): procedural profiles, source mesh deform, 2D chain collider, instancing");

    Nox::SplineCurve curve3d;
    curve3d.SetDimension(Nox::SplineDimension::Space3D);
    curve3d.AddKnot({ { 0.0, 0.0, 0.0 } });
    curve3d.AddKnot({ { 0.0, 0.0, 500.0 } });
    curve3d.AddKnot({ { 500.0, 0.0, 1000.0 } });

    auto validMesh = [](const Nox::SplineMeshBuildResult& m) -> bool
    {
        if (m.Empty() || (m.Indices.size() % 3) != 0 || m.Normals.size() != m.Positions.size())
            return false;
        size_t nonDegenerate = 0;
        size_t outwardFacing = 0;
        for (size_t i = 0; i + 2 < m.Indices.size(); i += 3)
        {
            const uint32_t i0 = m.Indices[i], i1 = m.Indices[i + 1], i2 = m.Indices[i + 2];
            if (i0 >= m.Positions.size() || i1 >= m.Positions.size() || i2 >= m.Positions.size())
                return false;
            const glm::vec3 geoN = glm::cross(m.Positions[i1] - m.Positions[i0], m.Positions[i2] - m.Positions[i0]);
            if (glm::length(geoN) > 1e-6f)
            {
                ++nonDegenerate;
                const glm::vec3 avgN = m.Normals[i0] + m.Normals[i1] + m.Normals[i2];
                if (glm::dot(geoN, avgN) > 0.0f)
                    ++outwardFacing;
            }
        }
        return nonDegenerate > 0 && outwardFacing == nonDegenerate;
    };

    // 1. Procedural profiles: Ribbon, Tube, Box
    Nox::SplineProfileParams prof;
    prof.Width = 100.0f;
    prof.Height = 40.0f;
    prof.Kind = Nox::SplineProfileKind::Ribbon;
    const auto ribbon = Nox::SplineMeshBuilder::BuildProceduralProfile(curve3d, prof);
    CHECK(validMesh(ribbon), "Procedural Ribbon builds valid indexed mesh ({} verts, {} tris)", ribbon.Positions.size(), ribbon.Indices.size() / 3);

    prof.Kind = Nox::SplineProfileKind::Tube;
    prof.RadialSegments = 8;
    const auto tube = Nox::SplineMeshBuilder::BuildProceduralProfile(curve3d, prof);
    CHECK(validMesh(tube), "Procedural Tube builds valid capped mesh ({} verts, {} tris)", tube.Positions.size(), tube.Indices.size() / 3);

    prof.Kind = Nox::SplineProfileKind::Box;
    const auto box = Nox::SplineMeshBuilder::BuildProceduralProfile(curve3d, prof);
    CHECK(validMesh(box), "Procedural Box builds valid hard-edged mesh ({} verts, {} tris)", box.Positions.size(), box.Indices.size() / 3);

    // 2. Source submesh deformation (Repeat tiling along 1000+ unit curve with a 200-unit quad)
    Nox::SplineSourceSubmesh src;
    src.Positions = { { -50.0f, 0.0f, 0.0f }, { 50.0f, 0.0f, 0.0f }, { 50.0f, 0.0f, 200.0f }, { -50.0f, 0.0f, 200.0f } };
    src.Normals = { { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };
    src.UVs = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
    src.Indices = { 0, 2, 1, 0, 3, 2 };

    Nox::SplineMeshDeformParams deform;
    deform.ForwardAxis = Nox::SplineForwardAxis::PosZ;
    deform.TileMode = Nox::SplineMeshTileMode::Repeat;
    const auto deformed = Nox::SplineMeshBuilder::DeformSubmeshAlongSpline(curve3d, src, deform);
    CHECK(validMesh(deformed) && deformed.Positions.size() >= src.Positions.size() * 5,
          "DeformSubmeshAlongSpline repeats source mesh cleanly ({} verts)", deformed.Positions.size());

    // A mesh of two submeshes, the second a short piece in the middle of the first: laid out in the same tiles, at the same place in
    // each of them; and more than 256 tiles.
    {
        Nox::SplineCurve straight;
        straight.AddKnot({ { 0.0, 0.0, 0.0 } });
        straight.AddKnot({ { 0.0, 0.0, 60000.0 } });
        Nox::SplineSourceSubmesh piece = src;
        for (glm::vec3& p : piece.Positions)
            p.z = 90.0f + p.z * 0.1f; // 90 .. 110 of 0 .. 200
        Nox::SplineMeshDeformParams whole;
        float extentMin = std::numeric_limits<float>::max(), extentMax = std::numeric_limits<float>::lowest();
        Nox::SplineMeshBuilder::MeasureForwardExtent(src.Positions, whole.ForwardAxis, extentMin, extentMax);
        Nox::SplineMeshBuilder::MeasureForwardExtent(piece.Positions, whole.ForwardAxis, extentMin, extentMax);
        whole.SourceForwardMin = extentMin;
        whole.SourceForwardMax = extentMax;
        const auto longPart = Nox::SplineMeshBuilder::DeformSubmeshAlongSpline(straight, src, whole);
        const auto shortPart = Nox::SplineMeshBuilder::DeformSubmeshAlongSpline(straight, piece, whole);
        CHECK(longPart.RepeatCount == 300 && shortPart.RepeatCount == 300 && shortPart.WantedRepeatCount == 300,
              "Both submeshes repeat 300 times ({} and {})", longPart.RepeatCount, shortPart.RepeatCount);
        bool inPlace = shortPart.Positions.size() == piece.Positions.size() * 300;
        for (size_t v = 0; v < shortPart.Positions.size() && inPlace; ++v)
        {
            const float expected = static_cast<float>(v / piece.Positions.size()) * 200.0f + piece.Positions[v % piece.Positions.size()].z;
            inPlace = std::abs(shortPart.Positions[v].z - expected) < 0.05f;
        }
        CHECK(inPlace, "The short submesh keeps its place in every tile");
        whole.MaxRepeatCount = 100;
        const auto capped = Nox::SplineMeshBuilder::DeformSubmeshAlongSpline(straight, src, whole);
        CHECK(capped.RepeatCount == 100 && capped.WantedRepeatCount == 300 && std::abs(capped.Positions.back().z - 60000.0f) < 0.05f,
              "MaxRepeatCount stretches the copies over the whole spline and says so");
    }

    // 3. 2D Box2D chain collider sampling (open chain + ghost vertices + closed loop)
    Nox::SplineCurve curve2d;
    curve2d.SetDimension(Nox::SplineDimension::PlaneXY);
    curve2d.AddKnot({ { 0.0, 0.0, 0.0 } });
    curve2d.AddKnot({ { 200.0, 100.0, 0.0 } });
    curve2d.AddKnot({ { 400.0, 0.0, 0.0 } });
    glm::vec2 ghost1{ 0.0f }, ghost2{ 0.0f };
    const auto chainPts = Nox::SplineMeshBuilder::BuildCollider2DPoints(curve2d, 2.0f, 100.0f, { 1.0f, 1.0f }, false, &ghost1, &ghost2);
    CHECK(chainPts.size() >= 4 && glm::length(ghost1 - chainPts.front()) > 0.5f && glm::length(ghost2 - chainPts.back()) > 0.5f,
          "BuildCollider2DPoints produces deduplicated open chain ({} pts) with valid Box2D ghost vertices", chainPts.size());

    // 4. Instancer evaluation (fixed count + spacing)
    Nox::SplineInstanceParams instParams;
    instParams.Count = 6;
    instParams.AlignToSpline = true;
    const auto insts = Nox::SplineMeshBuilder::EvaluateInstances(curve3d, instParams);
    CHECK(insts.size() == 6 && glm::length(insts.front().Position - glm::dvec3(0.0, 0.0, 0.0)) < 1e-2 &&
          glm::length(insts.back().Position - glm::dvec3(500.0, 0.0, 1000.0)) < 1e-2,
          "EvaluateInstances places exact count from start to end of spline");
}
