// Offline unit tests for Navigation Mesh (NAV0: Recast 3D + Clipper2 2D + Detour runtime + TileCache + NOXNAV01 Zstd)
// -- docs/plans/Splines_And_Navigation_Plan_2026-12.md.
#include "NoxCore/Navigation/NavWorld.h"
#include "NoxCore/Navigation/NavSplineBridge.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Reflection/ReflectionYaml.h"

#include <cmath>
#include <yaml-cpp/yaml.h>

namespace
{
    void AddBoxMesh(Nox::NavInputGeometry3D& geo, const glm::dvec3& minB, const glm::dvec3& maxB)
    {
        const uint32_t base = static_cast<uint32_t>(geo.Positions.size());
        geo.Positions.push_back({ minB.x, minB.y, minB.z }); // 0
        geo.Positions.push_back({ maxB.x, minB.y, minB.z }); // 1
        geo.Positions.push_back({ maxB.x, minB.y, maxB.z }); // 2
        geo.Positions.push_back({ minB.x, minB.y, maxB.z }); // 3
        geo.Positions.push_back({ minB.x, maxB.y, minB.z }); // 4
        geo.Positions.push_back({ maxB.x, maxB.y, minB.z }); // 5
        geo.Positions.push_back({ maxB.x, maxB.y, maxB.z }); // 6
        geo.Positions.push_back({ minB.x, maxB.y, maxB.z }); // 7

        // CCW triangles viewed from outside (+Y top face has outward +Y normal)
        const uint32_t idx[] = {
            4, 7, 6, 4, 6, 5, // Top (+Y)
            0, 1, 2, 0, 2, 3, // Bottom (-Y)
            0, 4, 5, 0, 5, 1, // -Z
            3, 2, 6, 3, 6, 7, // +Z
            0, 3, 7, 0, 7, 4, // -X
            1, 5, 6, 1, 6, 2  // +X
        };
        for (uint32_t i : idx)
            geo.Indices.push_back(base + i);
    }
}

static void TestNavMesh3D()
{
    SECTION("NavWorld 3D (NAV0): Recast tiled bake, wall detour, ramp climb, TileCache obstacles, NOXNAV01 Zstd");

    constexpr float kUpm = 100.0f; // 100 units = 1 meter
    Nox::NavWorld nav(Nox::NavSpaceMode::Mode3D, kUpm);
    Nox::NavAgentProfile profile;
    profile.Name = "Humanoid";
    profile.RadiusMeters = 0.4f;
    profile.HeightMeters = 1.8f;
    profile.MaxClimbMeters = 0.4f;
    profile.MaxSlopeDegrees = 45.0f;
    profile.TileSizeMeters = 12.0f; // Ensures 30m floor spans multiple tiles!
    profile.CellSizeMeters = 0.2f;
    profile.CellHeightMeters = 0.2f;
    nav.SetProfile(0, profile);

    Nox::NavInputGeometry3D geo;
    // Main floor: 30m x 20m at y = 0 (3000 x 2000 world units)
    AddBoxMesh(geo, { 0.0, -50.0, 0.0 }, { 3000.0, 0.0, 2000.0 });
    // Central dividing wall at x in [1400, 1600], z in [0, 1400], height 3m (leaves a 6m doorway at z in [1400, 2000])
    AddBoxMesh(geo, { 1400.0, 0.0, 0.0 }, { 1600.0, 300.0, 1400.0 });
    // Elevated platform at x in [2400, 2900], z in [200, 1000], y = 1.5m (150 units)
    AddBoxMesh(geo, { 2400.0, 0.0, 200.0 }, { 2900.0, 150.0, 1000.0 });
    // Gentle ramp connecting floor (x=1900, y=0) to platform (x=2400, y=150) (~16.7 deg slope)
    {
        const uint32_t base = static_cast<uint32_t>(geo.Positions.size());
        geo.Positions.push_back({ 1900.0,   0.0, 300.0 }); // 0
        geo.Positions.push_back({ 2400.0, 150.0, 300.0 }); // 1
        geo.Positions.push_back({ 2400.0, 150.0, 900.0 }); // 2
        geo.Positions.push_back({ 1900.0,   0.0, 900.0 }); // 3
        geo.Indices.insert(geo.Indices.end(), { base + 0, base + 3, base + 2, base + 0, base + 2, base + 1 });
    }

    const bool baked = nav.Bake3D(0, geo);
    const uint32_t tiles = nav.GetTileCount(0);
    CHECK(baked && nav.IsBaked(0) && tiles >= 4, "3D Recast multi-tile bake succeeds ({} tiles)", tiles);

    // 1. FindNearestPoint snaps onto walkable floor
    const auto snapped = nav.FindNearestPoint(0, { 400.0, 120.0, 400.0 });
    CHECK(snapped.Valid && std::abs(snapped.Position.y) < 35.0, "3D FindNearestPoint snaps cleanly to floor (y={:.1f})", snapped.Position.y);

    // 2. FindPath routes around central dividing wall through the doorway at z > 1400
    const auto wallPath = nav.FindPath(0, { 400.0, 0.0, 400.0 }, { 2100.0, 0.0, 400.0 });
    bool passedDoorway = false;
    for (const glm::dvec3& p : wallPath.Points)
        if (p.z > 1350.0)
            passedDoorway = true;
    CHECK(wallPath.Valid && !wallPath.Partial && passedDoorway && wallPath.TotalLength > 2200.0,
          "3D FindPath detours around central wall through doorway (pts={}, len={:.1f})", wallPath.Points.size(), wallPath.TotalLength);

    // 3. FindPath climbs ramp onto elevated platform (y ~ 150)
    const auto rampPath = nav.FindPath(0, { 1800.0, 0.0, 600.0 }, { 2700.0, 150.0, 600.0 });
    CHECK(rampPath.Valid && !rampPath.Partial && !rampPath.Points.empty() && rampPath.Points.back().y > 110.0,
          "3D FindPath climbs sloped ramp onto elevated platform (endY={:.1f})",
          rampPath.Points.empty() ? -1.0 : rampPath.Points.back().y);

    // 4. Raycast detects central wall vs clear sightline
    const auto hitWall = nav.Raycast(0, { 400.0, 0.0, 400.0 }, { 2100.0, 0.0, 400.0 });
    const auto clearRay = nav.Raycast(0, { 400.0, 0.0, 1700.0 }, { 2100.0, 0.0, 1700.0 });
    CHECK(hitWall.Valid && hitWall.Hit && hitWall.HitFraction < 0.8f && clearRay.Valid && !clearRay.Hit,
          "3D Raycast hits wall (t={:.2f}) and clears open hallway", hitWall.HitFraction);

    // 5. DetourTileCache Tier-1 dynamic obstacle carving blocks the doorway, then restores it
    const Nox::NavObstacleId obsId = nav.AddBoxObstacle(0, { 1500.0, 100.0, 1700.0 }, { 150.0, 150.0, 400.0 }, 0.0f);
    const bool updatedAdd = nav.UpdateObstacles(0, 64);
    const auto blockedPath = nav.FindPath(0, { 400.0, 0.0, 400.0 }, { 2100.0, 0.0, 400.0 });
    CHECK(obsId != 0 && updatedAdd && (!blockedPath.Valid || blockedPath.Partial),
          "DetourTileCache AddBoxObstacle carves doorway (partial={})", blockedPath.Partial);

    nav.RemoveObstacle(0, obsId);
    const bool updatedRem = nav.UpdateObstacles(0, 64);
    const auto restoredPath = nav.FindPath(0, { 400.0, 0.0, 400.0 }, { 2100.0, 0.0, 400.0 });
    CHECK(updatedRem && restoredPath.Valid && !restoredPath.Partial,
          "DetourTileCache RemoveObstacle restores full path across doorway");

    // 6. Debug mesh + NOXNAV01 Zstd binary round-trip
    const auto debugMesh = nav.BuildDebugMesh(0);
    CHECK(!debugMesh.Vertices.empty() && !debugMesh.Indices.empty(),
          "3D BuildDebugMesh emits triangles ({} verts, {} tris)", debugMesh.Vertices.size(), debugMesh.Indices.size() / 3);

    const std::vector<uint8_t> bytes = nav.SerializeBinary();
    Nox::NavWorld loaded;
    CHECK(loaded.DeserializeBinary(bytes.data(), bytes.size()) && loaded.GetTileCount(0) == tiles,
          "NOXNAV01 Zstd serialize/deserialize round-trip preserves {} tiles ({} bytes)", loaded.GetTileCount(0), bytes.size());
    const auto loadedPath = loaded.FindPath(0, { 400.0, 0.0, 400.0 }, { 2100.0, 0.0, 400.0 });
    CHECK(loadedPath.Valid && !loadedPath.Partial && std::abs(loadedPath.TotalLength - restoredPath.TotalLength) < 5.0,
          "Deserialized 3D NavWorld produces identical pathfinding");
}

static void TestNavMesh2D()
{
    SECTION("NavWorld 2D (NAV0): Clipper2 exact polygon baker (PlaneXY & PlaneXZ), multi-tile linking, holes");

    constexpr float kUpm = 100.0f;
    Nox::NavWorld navXY(Nox::NavSpaceMode::PlaneXY, kUpm);
    Nox::NavAgentProfile profile;
    profile.RadiusMeters = 0.5f;
    profile.TileSizeMeters = 12.0f; // Multi-tile 2D world
    navXY.SetProfile(0, profile);

    Nox::NavInputGeometry2D geo;
    geo.PlaneHeight = 25.0; // Z = 25 in PlaneXY
    // 30m x 20m walkable arena
    geo.WalkablePolygons.push_back({ { { 0.0, 0.0 }, { 3000.0, 0.0 }, { 3000.0, 2000.0 }, { 0.0, 2000.0 } } });
    // Central obstacle pillar/wall hole: x in [1200, 1800], y in [400, 1600]
    geo.ObstaclePolygons.push_back({ { { 1200.0, 400.0 }, { 1800.0, 400.0 }, { 1800.0, 1600.0 }, { 1200.0, 1600.0 } } });

    const bool baked = navXY.Bake2D(0, geo);
    const uint32_t tiles = navXY.GetTileCount(0);
    CHECK(baked && navXY.IsBaked(0) && tiles >= 4, "2D PlaneXY Clipper2 multi-tile bake succeeds ({} tiles)", tiles);

    // Path across multiple tiles around central hole: (300, 1000) -> (2700, 1000)
    const auto pathXY = navXY.FindPath(0, { 300.0, 1000.0, 25.0 }, { 2700.0, 1000.0, 25.0 });
    bool stayedOnPlane = true;
    bool clearedHole = true;
    for (const glm::dvec3& p : pathXY.Points)
    {
        if (std::abs(p.z - 25.0) > 1e-3)
            stayedOnPlane = false;
        if (p.x > 1210.0 && p.x < 1790.0 && p.y > 410.0 && p.y < 1590.0)
            clearedHole = false;
    }
    CHECK(pathXY.Valid && !pathXY.Partial && stayedOnPlane && clearedHole && pathXY.TotalLength > 2500.0,
          "2D PlaneXY FindPath crosses tile borders & routes cleanly around exact inflated hole (pts={}, len={:.1f})",
          pathXY.Points.size(), pathXY.TotalLength);

    // Raycast directly through central hole hits obstacle
    const auto rayHit = navXY.Raycast(0, { 300.0, 1000.0, 25.0 }, { 2700.0, 1000.0, 25.0 });
    CHECK(rayHit.Valid && rayHit.Hit && rayHit.HitFraction < 0.6f,
          "2D PlaneXY Raycast detects obstacle hole boundary (t={:.2f})", rayHit.HitFraction);

    // PlaneXZ mode (2.5D top-down) with Y = 50.0
    Nox::NavWorld navXZ(Nox::NavSpaceMode::PlaneXZ, kUpm);
    navXZ.SetProfile(0, profile);
    geo.PlaneHeight = 50.0;
    CHECK(navXZ.Bake2D(0, geo), "2.5D PlaneXZ Clipper2 bake succeeds");
    const auto pathXZ = navXZ.FindPath(0, { 300.0, 50.0, 1000.0 }, { 2700.0, 50.0, 1000.0 });
    CHECK(pathXZ.Valid && !pathXZ.Partial && !pathXZ.Points.empty() && std::abs(pathXZ.Points[0].y - 50.0) < 1e-3,
          "2.5D PlaneXZ FindPath succeeds on Y=50 plane (pts={}, len={:.1f})", pathXZ.Points.size(), pathXZ.TotalLength);

    // Zstd NOXNAV01 round-trip on 2D NavWorld
    const auto bytes2d = navXY.SerializeBinary();
    Nox::NavWorld loaded2d;
    CHECK(loaded2d.DeserializeBinary(bytes2d.data(), bytes2d.size()) &&
          loaded2d.GetSpaceMode() == Nox::NavSpaceMode::PlaneXY &&
          loaded2d.GetTileCount(0) == tiles,
          "2D PlaneXY NOXNAV01 Zstd round-trip succeeds ({} bytes)", bytes2d.size());
}

static void TestNavCrowdBridgeAndReflection()
{
    SECTION("NavWorld Crowd, NavSplineBridge, and Navigation ECS Reflection (NAV1-NAV4)");

    // 1. DetourCrowd multi-agent avoidance on 2D PlaneXY corridor
    Nox::NavWorld nav(Nox::NavSpaceMode::PlaneXY, 100.0f);
    Nox::NavAgentProfile profile;
    profile.RadiusMeters = 0.4f;
    profile.TileSizeMeters = 16.0f;
    nav.SetProfile(0, profile);

    Nox::NavInputGeometry2D geo;
    geo.WalkablePolygons.push_back({ { { 0.0, 0.0 }, { 2000.0, 0.0 }, { 2000.0, 800.0 }, { 0.0, 800.0 } } });
    CHECK(nav.Bake2D(0, geo), "Crowd corridor 2D navmesh bakes cleanly");

    Nox::NavCrowdAgentParams ap;
    ap.RadiusWorld = 40.0f;
    ap.MaxSpeedWorld = 400.0f;
    ap.MaxAccelerationWorld = 800.0f;
    const auto a0 = nav.AddCrowdAgent(0, { 200.0, 400.0, 0.0 }, ap);
    const auto a1 = nav.AddCrowdAgent(0, { 1800.0, 400.0, 0.0 }, ap);
    CHECK(a0 >= 0 && a1 >= 0 &&
          nav.SetCrowdAgentTarget(0, a0, { 1800.0, 400.0, 0.0 }) &&
          nav.SetCrowdAgentTarget(0, a1, { 200.0, 400.0, 0.0 }),
          "DetourCrowd spawns 2 opposing agents and accepts move targets");

    for (int step = 0; step < 60; ++step)
        nav.UpdateCrowd(0, 0.05f);

    const auto st0 = nav.GetCrowdAgentState(0, a0);
    const auto st1 = nav.GetCrowdAgentState(0, a1);
    CHECK(st0.Valid && st1.Valid && st0.Position.x > 700.0 && st1.Position.x < 1300.0,
          "DetourCrowd steers opposing agents past each other (a0.x={:.1f}, a1.x={:.1f})", st0.Position.x, st1.Position.x);

    // 2. NavSplineBridge: ribbon obstacle carved into 2D NavMesh + SplineGraph off-mesh links
    Nox::SplineCurve barrierCurve = Nox::SplineCurve::BuildLine({ 1000.0, 150.0, 0.0 }, { 1000.0, 650.0, 0.0 });
    barrierCurve.SetDimension(Nox::SplineDimension::PlaneXY);
    const auto mods3d = Nox::NavSplineBridge::BuildAreaModifiers3D(barrierCurve, 50.0f, 100.0f, Nox::kNavAreaNull);
    const auto ribbon2d = Nox::NavSplineBridge::BuildRibbonPolygon2D(barrierCurve, Nox::NavSpaceMode::PlaneXY, 50.0f, Nox::kNavAreaNull);
    CHECK(!mods3d.empty() && ribbon2d.Points.size() >= 4,
          "NavSplineBridge emits 3D area modifiers ({}) and 2D ribbon polygon ({} pts)", mods3d.size(), ribbon2d.Points.size());

    Nox::SplineGraph graph(500.0);
    const auto gn0 = graph.AddNode({ 0.0, 0.0, 0.0 });
    const auto gn1 = graph.AddNode({ 500.0, 0.0, 0.0 });
    graph.ConnectNodes(gn0, gn1, Nox::SplineCurve::BuildLine({ 0.0, 0.0, 0.0 }, { 500.0, 0.0, 0.0 }), Nox::SplineEdgeDirection::Bidirectional, 0x4ULL);
    const auto graphLinks = Nox::NavSplineBridge::BuildOffMeshLinksFromGraph(graph, 0x4ULL);
    CHECK(graphLinks.size() == 1 && graphLinks[0].Bidirectional,
          "NavSplineBridge extracts tagged SplineGraph edges as NavOffMeshLinkDesc");

    // 3. Navigation ECS component reflection & ReflectionYaml round-trip
    Nox::EnsureCoreComponentReflectionRegistered();
    auto& reg = Nox::TypeRegistry::Get();
    CHECK(reg.FindEnum("NavSpaceMode") != nullptr && reg.FindEnum("NavObstacleShape") != nullptr &&
          reg.ComponentsInCategory("Navigation").size() == 5,
          "All 5 Navigation ECS components and enums registered under 'Navigation'");

    if (const Nox::TypeDesc* desc = reg.Find<Nox::NavBoundsComponent>())
    {
        Nox::NavBoundsComponent src;
        src.SpaceMode = Nox::NavSpaceMode::PlaneXY;
        src.AgentRadiusMeters = 0.65f;
        src.BakedAssetPath = "NavMesh/Level1.nnav";

        YAML::Emitter out;
        out << YAML::BeginMap;
        Nox::ReflectionYaml::SerializeFields(out, *desc, &src);
        out << YAML::EndMap;

        Nox::NavBoundsComponent dst;
        YAML::Node parsed = YAML::Load(out.c_str());
        Nox::ReflectionYaml::DeserializeFields(parsed, *desc, &dst);
        CHECK(dst.SpaceMode == Nox::NavSpaceMode::PlaneXY &&
              std::abs(dst.AgentRadiusMeters - 0.65f) < 1e-4f &&
              dst.BakedAssetPath == "NavMesh/Level1.nnav",
              "NavBoundsComponent ReflectionYaml round-trip");
    }

    // 4. World Partition per-cell tile streaming (NAV4): ExportTilesInBounds -> AddTilesFromBinary -> RemoveTilesInBounds
    {
        Nox::NavWorld streamed;
        const auto cellBytes = nav.ExportTilesInBounds(0, { 0.0, 0.0, 0.0 }, { 2000.0, 800.0, 0.0 });
        const uint32_t added = streamed.AddTilesFromBinary(0, cellBytes.data(), cellBytes.size());
        const auto streamedPath = streamed.FindPath(0, { 200.0, 400.0, 0.0 }, { 1800.0, 400.0, 0.0 });
        CHECK(!cellBytes.empty() && added >= 1 && streamedPath.Valid && !streamedPath.Partial,
              "NAV4 per-cell ExportTilesInBounds / AddTilesFromBinary streams {} tile(s) and routes cleanly", added);
        const uint32_t removed = streamed.RemoveTilesInBounds(0, { 0.0, 0.0, 0.0 }, { 2000.0, 800.0, 0.0 });
        CHECK(removed == added && streamed.GetTileCount(0) == 0,
              "NAV4 RemoveTilesInBounds cleanly unloads {} cell tile(s)", removed);
    }
}
