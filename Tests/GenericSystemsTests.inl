// Comprehensive unit tests for Generic Simulation & World Systems GS2-GS8.
#include "NoxCore/Data/GameplayTag.h"
#include "NoxCore/Data/DataRegistry.h"
#include "NoxCore/World/PlacementGrid.h"
#include "NoxCore/Renderer/InstancedMeshPool.h"
#include "NoxCore/Spatial/SpatialHashGrid.h"
#include "NoxCore/Spatial/ChunkField.h"
#include "NoxCore/Simulation/DistributionGraph.h"
#include "NoxCore/Simulation/CommandHistory.h"
#include "NoxCore/World/BlueprintSnapshot.h"
#include "NoxCore/Renderer/WorldOverlay.h"
#include "NoxCore/Plugin/PluginManager.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>

static void TestGenericSystemsGS2ToGS8()
{
    using namespace Nox;

    // ------------------------------------------------------------------ GS2: GameplayTag & DataRegistry (Layered VFS)
    SECTION("GS2: GameplayTag & DataRegistry (Base -> DLC -> Mods)");
    {
        GameplayTagTable tags;
        const GameplayTag tIron = tags.RegisterTag("Item.Resource.Ore.Iron");
        const GameplayTag tCopper = tags.RegisterTag("Item.Resource.Ore.Copper");
        const GameplayTag tOre = tags.FindTag("Item.Resource.Ore");
        const GameplayTag tItem = tags.FindTag("Item");
        const GameplayTag tWeapon = tags.RegisterTag("Item.Weapon");

        CHECK(tIron.IsValid() && tOre.IsValid() && tItem.IsValid(), "ancestors auto-registered");
        CHECK(tags.MatchesHierarchy(tIron, tOre) && tags.MatchesHierarchy(tIron, tItem), "Iron matches Ore and Item");
        CHECK(!tags.MatchesHierarchy(tIron, tCopper) && !tags.MatchesHierarchy(tIron, tWeapon), "Iron does not match Copper or Weapon");
        CHECK(!tags.MatchesHierarchy(tOre, tIron), "parent does not match child");

        GameplayTagContainer bag;
        bag.Add(tIron);
        CHECK(bag.HasTagExact(tIron) && bag.HasTag(tOre, tags) && !bag.HasTagExact(tOre), "container exact vs hierarchical lookup");

        std::error_code ec;
        const std::filesystem::path root = std::filesystem::temp_directory_path(ec) / "NoxGS2Tests";
        std::filesystem::remove_all(root, ec);
        std::filesystem::create_directories(root / "Base", ec);
        std::filesystem::create_directories(root / "Mod", ec);

        {
            std::ofstream f(root / "Base/items.ndata");
            f << "Assets:\n"
                 "  - Id: iron_ore\n"
                 "    Type: ItemData\n"
                 "    Tags: [Item.Resource.Ore.Iron, Raw]\n"
                 "    Fields:\n"
                 "      DisplayName: Iron Ore\n"
                 "      StackSize: 100\n"
                 "      MassKg: 2.5\n"
                 "  - Id: copper_ore\n"
                 "    Type: ItemData\n"
                 "    Tags: [Item.Resource.Ore.Copper]\n"
                 "    Fields:\n"
                 "      StackSize: 50\n";
        }
        {
            std::ofstream f(root / "Mod/patch.ndata");
            f << "Id: iron_ore\n"
                 "OverrideMode: Patch\n"
                 "Tags: [Modded]\n"
                 "RemoveTags: [Raw]\n"
                 "Fields:\n"
                 "  StackSize: 250\n";
        }

        DataRegistry reg(tags);
        reg.MountLayer("Mod", 200, root / "Mod");
        reg.MountLayer("Base", 0, root / "Base"); // mounted out of order; priority must sort Base(0) -> Mod(200)
        CHECK(reg.Rebuild() == 2, "Rebuild resolves 2 records across Base -> Mod");

        const DataAssetRecord* iron = reg.FindById("iron_ore");
        CHECK(iron != nullptr && iron->GetInt("StackSize") == 250 && iron->GetString("DisplayName") == "Iron Ore" &&
              std::abs(iron->GetDouble("MassKg") - 2.5) < 1e-6,
              "Patch overrides StackSize while preserving DisplayName and MassKg");
        CHECK(iron && iron->Tags.HasTag(tags.FindTag("Modded"), tags) && !iron->Tags.HasTagExact(tags.FindTag("Raw")),
              "Patch merges Tags and removes RemoveTags");
        CHECK(reg.FindByTag(tOre, true).size() == 2, "hierarchical tag query finds both ores");

        const std::filesystem::path binPath = root / "cooked.ndatabin";
        CHECK(reg.SaveBinary(binPath), "DataRegistry SaveBinary succeeds");
        DataRegistry cooked(tags);
        CHECK(cooked.LoadBinary(binPath) && cooked.GetRecordCount() == 2, "DataRegistry LoadBinary round-trips");
        const DataAssetRecord* cookedIron = cooked.FindById("iron_ore");
        CHECK(cookedIron && cookedIron->GetInt("StackSize") == 250 && cookedIron->GetString("DisplayName") == "Iron Ore",
              "cooked binary record matches patched fields");

        std::filesystem::remove_all(root, ec);
    }

    // ------------------------------------------------------------------ GS3: PlacementGrid & SnapSocket
    SECTION("GS3: PlacementGrid & SnapSocket");
    {
        PlacementGrid grid(100.0, GridPlane::PlaneXZ);
        // Moving/rotated platform transform (translated by +500 X)
        grid.SetWorldTransform(glm::translate(glm::dmat4(1.0), glm::dvec3(500.0, 0.0, 0.0)));
        CHECK(grid.WorldToCell(glm::dvec3(550.0, 0.0, 50.0)) == glm::ivec3(0, 0, 0), "local-space WorldToCell on offset platform");

        PlacementFootprint fp;
        fp.Size = { 2, 1, 1 };
        fp.YawQuarterTurns = 1; // rotated 90 deg -> occupies (0,0,0) and (0,0,1)
        CHECK(grid.CanPlace({ 0, 0, 0 }, fp, 1u), "footprint fits on empty grid");
        CHECK(grid.Occupy({ 0, 0, 0 }, fp, 1u, 42u), "Occupy succeeds");
        CHECK(!grid.CanPlace({ 0, 0, 1 }, PlacementFootprint{}, 1u), "rotated footprint cell (0,0,1) is occupied on layer 1");
        CHECK(grid.CanPlace({ 0, 0, 1 }, PlacementFootprint{}, 2u), "layer 2 is independent of layer 1");
        CHECK(grid.QueryCell({ 0, 0, 1 }, 1u).OccupantId == 42u, "QueryCell returns occupant 42");
        grid.VacateOccupant(42u);
        CHECK(grid.CanPlace({ 0, 0, 1 }, PlacementFootprint{}, 1u) && grid.GetChunkCount() == 0, "VacateOccupant frees cells and prunes chunks");

        const auto line = PlacementGrid::GenerateLineCells({ 0, 0, 0 }, { 4, 0, 0 }, GridPlane::PlaneXZ);
        const auto rect = PlacementGrid::GenerateRectCells({ 0, 0, 0 }, { 2, 0, 1 }, GridPlane::PlaneXZ);
        CHECK(line.size() == 5 && rect.size() == 6, "GenerateLineCells (5) and GenerateRectCells (6)");

        GameplayTagTable stags;
        const GameplayTag tPipe = stags.RegisterTag("Socket.Pipe");
        const GameplayTag tPipeFluid = stags.RegisterTag("Socket.Pipe.Fluid");

        SocketDef movingSock;
        movingSock.Name = "In";
        movingSock.LocalPosition = { 0.0, 0.0, -50.0 };
        movingSock.SocketType = tPipeFluid;
        movingSock.AcceptsTag = tPipe;
        movingSock.Direction = SocketDirection::In;

        WorldSocket targetSock;
        targetSock.OwnerId = 99;
        targetSock.WorldPosition = { 200.0, 0.0, 0.0 };
        targetSock.SocketType = tPipeFluid;
        targetSock.AcceptsTag = tPipe;
        targetSock.Direction = SocketDirection::Out;

        const SnapResult snap = FindBestSnap({ 200.0, 0.0, 60.0 }, glm::dquat(1.0, 0.0, 0.0, 0.0),
                                             { movingSock }, { targetSock }, 150.0, stags);
        CHECK(snap.Found && snap.TargetOwnerId == 99, "FindBestSnap matches compatible In<->Out hierarchical socket");
    }

    // ------------------------------------------------------------------ GS4: InstancedMeshPool
    SECTION("GS4: InstancedMeshPool");
    {
        InstancedMeshPool pool;
        const InstanceBatchHandle batch = pool.CreateBatch(AssetHandle(1), AssetHandle(2), 16);
        const InstanceHandle h1 = pool.AddInstance(batch, InstanceData{ { 1000000.0, 0.0, 0.0 }, {}, { 1, 1, 1 }, { 1, 0, 0, 1 }, InstanceFlags::Default });
        const InstanceHandle h2 = pool.AddInstance(batch, InstanceData{ { 1000010.0, 0.0, 0.0 }, {}, { 1, 1, 1 }, { 0, 1, 0, 1 }, InstanceFlags::Default });
        CHECK(pool.GetInstanceCount(batch) == 2, "2 instances added");
        CHECK(pool.RemoveInstance(batch, h1) && pool.GetInstanceCount(batch) == 1, "swap-and-pop removes h1 cleanly");

        std::vector<GpuInstancePacket> pkts;
        const size_t count = pool.BuildGpuPackets(batch, glm::dvec3(1000000.0, 0.0, 0.0), pkts);
        CHECK(count == 1 && std::abs(pkts[0].Row0.w - 10.0f) < 1e-4f && pkts[0].CustomData.g == 1.0f,
              "camera-relative double rebasing preserves precision at 1e6 world units");
        (void)h2;

        std::vector<InstanceData> bulk(1000);
        CHECK(pool.UploadBulk(batch, bulk) && pool.GetInstanceCount(batch) == 1000, "UploadBulk uploads 1000 instances");
    }

    // ------------------------------------------------------------------ GS5: SpatialHashGrid & ChunkField
    SECTION("GS5: SpatialHashGrid & ChunkField");
    {
        SpatialHashGrid<uint64_t> grid(200.0, GridPlane::PlaneXZ);
        grid.InsertOrUpdate(1, { 0.0, 0.0, 0.0 }, 1u);
        grid.InsertOrUpdate(2, { 50.0, 0.0, 0.0 }, 1u);
        grid.InsertOrUpdate(3, { 500.0, 0.0, 0.0 }, 2u);

        std::vector<SpatialHashGrid<uint64_t>::QueryHit> hits;
        grid.QueryRadius({ 0.0, 0.0, 0.0 }, 100.0, hits, 1u);
        CHECK(hits.size() == 2, "QueryRadius finds 2 hits within 100 units on mask 1");

        SpatialHashGrid<uint64_t>::QueryHit nearest;
        CHECK(grid.FindNearest({ 40.0, 0.0, 0.0 }, 100.0, nearest, 1u) && nearest.Handle == 2, "FindNearest returns handle 2");

        ChunkField2D field2d(100.0, 0.0f);
        field2d.StampCircle(50.0, 50.0, 250.0, 10.0f);
        const float peakBefore = field2d.Sample(50.0, 50.0);
        CHECK(peakBefore > 5.0f && field2d.GetChunkCount() >= 1, "ChunkField2D stamps and samples");
        field2d.StepDiffusionDecay(0.5f, 0.1f, 0.2f);
        CHECK(field2d.Sample(50.0, 50.0) < peakBefore, "StepDiffusionDecay diffuses and decays peak");

        ChunkField3D field3d(100.0, 0.0f);
        field3d.StampSphere({ 50.0, 50.0, 50.0 }, 200.0, 8.0f);
        CHECK(field3d.Sample({ 50.0, 50.0, 50.0 }) > 4.0f, "ChunkField3D stamps and trilinear-samples");
    }

    // ------------------------------------------------------------------ GS6: DistributionGraph
    SECTION("GS6: DistributionGraph");
    {
        DistributionGraph graph;
        const uint32_t gen = graph.AddNode({ DistNodeRole::Producer, 100.0, 0.0 });
        const uint32_t bat = graph.AddNode({ DistNodeRole::Storage, 0.0, 0.0, 500.0, 0.0 });
        const uint32_t con = graph.AddNode({ DistNodeRole::Consumer, 0.0, 60.0 });
        const uint32_t l1 = graph.AddLink({ gen, bat, 1000.0, true, false });
        const uint32_t l2 = graph.AddLink({ bat, con, 1000.0, true, false });

        graph.SolveAggregatePools(1.0); // +40 surplus -> battery charges to 40
        CHECK(graph.GetIslandCount() == 1 && std::abs(graph.GetNodeSatisfaction(con) - 1.0) < 1e-6 &&
              std::abs(graph.GetNodeStored(bat) - 40.0) < 1e-6,
              "surplus charges storage and satisfies demand 100%");

        // Split island by opening switch l1 -> consumer now draws from battery (40 / 60 = 0.6667)
        graph.SetLinkActive(l1, false);
        graph.SolveAggregatePools(1.0);
        CHECK(graph.GetIslandCount() == 2 && std::abs(graph.GetNodeStored(bat)) < 1e-6 &&
              std::abs(graph.GetNodeSatisfaction(con) - (40.0 / 60.0)) < 1e-4,
              "opening switch splits islands and drains storage for partial satisfaction");
        (void)l2;

        // Pressure / capacity flow solver with directional valve
        DistributionGraph pipe;
        const uint32_t pA = pipe.AddNode({ DistNodeRole::Relay, 0, 0, 0, 0, 100.0 });
        const uint32_t pB = pipe.AddNode({ DistNodeRole::Relay, 0, 0, 0, 0, 0.0 });
        const uint32_t valve = pipe.AddLink({ pA, pB, 20.0, true, true });
        pipe.SolveCapacityFlow(4, 1.0);
        CHECK(pipe.GetNodePressure(pB) > 0.0 && pipe.GetNodePressure(pB) <= 20.01 && pipe.GetLinkLastFlow(valve) > 0.0,
              "capacity flow respects link capacity cap (<= 20/s)");
    }

    // ------------------------------------------------------------------ GS7: CommandHistory, BlueprintSnapshot & WorldOverlay
    SECTION("GS7: CommandHistory, BlueprintSnapshot & WorldOverlay");
    {
        RuntimeCommandHistory history;
        int value = 0;
        history.BeginTransaction("PlaceTwo");
        history.Execute("Add1", [&] { value += 1; }, [&] { value -= 1; });
        history.Execute("Add2", [&] { value += 2; }, [&] { value -= 2; });
        history.EndTransaction();
        CHECK(value == 3 && history.GetUndoCount() == 1, "transaction groups two commands into 1 undo entry");
        CHECK(history.Undo() && value == 0, "Undo reverts entire transaction");
        CHECK(history.Redo() && value == 3, "Redo reapplies entire transaction");

        BlueprintSnapshot bp;
        bp.Name = "SmelterRow";
        bp.Nodes.push_back({ 1, "smelter", { 0.0, 0.0, 0.0 } });
        bp.Nodes.push_back({ 2, "pole", { 100.0, 0.0, 0.0 } });
        bp.Edges.push_back({ 1, 2, "power", 0, 0 });

        const std::string encoded = bp.EncodeBase64();
        CHECK(encoded.rfind("NOXBP1:", 0) == 0, "BlueprintSnapshot encodes zstd Base64 string");
        BlueprintSnapshot decoded;
        CHECK(decoded.DecodeBase64(encoded) && decoded.Nodes.size() == 2 && decoded.Edges.size() == 1,
              "BlueprintSnapshot decodes cleanly");

        uint64_t nextId = 1000;
        std::vector<StampedBlueprintNode> stampedNodes;
        std::vector<StampedBlueprintEdge> stampedEdges;
        decoded.StampAt({ 500.0, 0.0, 0.0 }, glm::half_pi<double>(), [&] { return nextId++; }, stampedNodes, stampedEdges);
        CHECK(stampedNodes.size() == 2 && stampedEdges.size() == 1 &&
              stampedEdges[0].FromWorldId == 1000 && stampedEdges[0].ToWorldId == 1001,
              "StampAt remaps internal IDs and rotates positions");

        WorldOverlay overlay;
        overlay.SetEnabledLayers(OverlayLayerFlags::Grid | OverlayLayerFlags::RadiusRings);
        overlay.AddGrid({ 0.0, 0.0, 0.0 }, 100.0, 2, { 1, 1, 1, 0.5f });
        overlay.AddRadiusRing({ 0.0, 0.0, 0.0 }, 200.0, { 0, 1, 0, 1 }, 12);
        overlay.AddConnectionArc({ 0, 0, 0 }, { 100, 0, 0 }, 50.0, { 1, 1, 0, 1 }); // filtered out
        CHECK(overlay.GetLineCount() == (10 + 12), "WorldOverlay filters disabled layers and generates lines");
    }

    // ------------------------------------------------------------------ GS8: PluginManager
    SECTION("GS8: PluginManager");
    {
        const std::filesystem::path resolved = PluginManager::ResolvePluginPath("E:/FakeProj", "FastSim");
        CHECK(resolved.filename().string().rfind("FastSim.", 0) == 0, "ResolvePluginPath appends platform shared-lib extension");
        PluginManager pm;
        std::string err;
        CHECK(!pm.LoadPlugin(resolved, &err) && !err.empty(), "missing plugin returns false with diagnostic");
    }
}
