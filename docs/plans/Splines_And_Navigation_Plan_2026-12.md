# Splines, Spatial Route Graphs & Navigation (NavMesh) -- Architecture Plan (2026-12)

Status: **Architecture locked in (2026-12-14)** — all 6 design decisions finalized (§9); ready for `SP0` / `NAV0` implementation. Relates to Backlog item **N2** (`docs/archive/Progress_2026.md`) and server-side navigation in `docs/plans/Networking_Plan_2026-11.md`.

---

## 1. Goals & Architectural Philosophy

Design **two generic, engine-level spatial systems** that work cleanly for **any 2D or 3D game** (action RPG, RTS, FPS, racing, city builder, platformer, simulation/logistics) while integrating naturally with Noxiouse's existing architecture (EnTT ECS, Large World Coordinates `glm::dvec3`, `WorldUnitsPerMeter`, `NoxTasks::JobSystem` + `SystemGraph`, Jolt 3D, Box2D 2D, Voxels, World Partition, Visibility-Buffer/Meshlet renderer, C# scripting via Coral, and headless `NoxRuntime --server`):

1. **Splines & Spatial Route Graphs (`NoxCore/src/NoxCore/Spline/`):**
   - **Layer 1 -- `SplineCurve` (2D & 3D):** Continuous parametric curves with exact arc-length lookup, twist-free framing, closest-point queries, curvature/slope validation, procedural mesh deformation, instancing, and collider generation.
   - **Layer 2 -- `SplineGraph` (2D & 3D):** Runtime-mutable directed/bidirectional weighted multigraph whose edges are `SplineCurve`s and whose nodes are spatial junctions with explicit turn connectivity, exact mid-edge splitting, edge-state A\* pathfinding, continuous multi-edge traversal cursors, and optional interval occupancy/reservation hooks.
2. **Navigation Mesh (`NoxCore/src/NoxCore/Navigation/`):**
   - **Layer 3 -- `NavWorld` (2D & 3D):** Tiled Recast/Detour navigation mesh with multi-agent profiles, area costs, off-mesh links, fast runtime obstacle carving (`DetourTileCache`), async background tile rebuilding (including Voxel edits & World Partition streaming), and multi-agent local avoidance (`DetourCrowd`).

### Why Two Separate Systems (With an Optional Bridge)

| Problem | Right System | Why |
|---|---|---|
| Exact artist- or player-built 1D paths, curves, connected track/road/belt/cable/pipe networks, camera rails, patrol routes | **Splines + `SplineGraph`** | Analytical continuous math, exact tangent/curvature continuity, O(1) runtime edge split/connect, zero voxelization cost |
| Free-roaming characters, enemies, NPCs, RTS units, creatures navigating arbitrary uneven 2D/3D surfaces and dynamic obstacles | **NavMesh (`NavWorld`)** | Surface discretization over meshes/voxels/colliders, smooth funnel pathing, multi-agent velocity-obstacle avoidance |
| Crossing between them (e.g. NPC prefers walking along a spline road, avoids a spline hazard corridor, or traverses a curved bridge/zip-line) | **Optional Bridge (§6)** | A spline/edge can stamp a `NavModifier` corridor or register a `NavLink`, without coupling core headers |

### Engine Contracts Respected

- **Opt-in, zero overhead:** Scenes without splines, graphs, or nav bounds allocate no spatial indices, run no update systems, and add no render passes.
- **Large World Coordinates (`double`):** All authoritative world positions use `glm::dvec3` (matching `TransformComponent`). Float-only backends (Recast/Detour, GPU uploads) operate relative to a local tile/render origin.
- **World Units (`WorldUnitsPerMeter`):** Spline math works in world units (100 units = 1 m default); `NavWorld` converts to meters at the Recast/Detour boundary, identical to `Physics3DScene` (Jolt).
- **Cross-platform & Headless Server:** Pure C++20 CPU math and queries; works identically on Windows, macOS, Linux, and `NoxRuntime --server` (no GPU required).

---

## 2. How Other Engines Do It (Industry Reference)

| Engine | Splines | Spline / Route Graphs | NavMesh (3D & 2D) | Key Strengths & Gaps |
|---|---|---|---|---|
| **Unreal Engine 5** | `USplineComponent` (cubic Hermite, arc-length LUT) + `USplineMeshComponent` (per-segment GPU mesh deformation) | **ZoneGraph** (`ZoneShape` → baked `ZoneGraphData` lanes + `ZoneGraphAnnotations` runtime tags) | `NavigationSystemV1` (Recast + Detour tiled navmesh, dynamic runtime tile rebuilds, `NavModifierVolume`, `NavLinkProxy`, `DetourCrowd` / RVO) | Best-in-class tiled NavMesh & spline mesh workflow. **Gap:** ZoneGraph topology is *baked-only* — cannot split/connect edges at runtime for player-built networks. |
| **Unity** | `com.unity.splines`: `SplineContainer` holding multiple `Spline`s (Bezier / Catmull-Rom / Linear), `KnotLinkCollection`, `SplineExtrude`, `SplineInstantiate` | No built-in graph pathfinder, junction turn rules, or routing (`KnotLinkCollection` only shares knot positions inside one container) | `AI Navigation` (`NavMeshSurface` per agent type, Recast + Detour, `NavMeshObstacle` carving, `NavMeshLink`, async runtime rebuild; 2D via rotated XY plane) | Clean multi-agent `NavMeshSurface` and `NavMeshObstacle` carving UX. **Gap:** No runtime topological spline network. |
| **Godot 4** | `Curve2D`/`Curve3D`, `Path2D`/`Path3D`, `PathFollow2D`/`PathFollow3D` | None built-in (separate `AStar2D`/`AStar3D` point graphs with no curve backing) | `NavigationServer2D` / `NavigationServer3D` (Recast + Detour, RID-based server synced per physics tick, Regions, Links, RVO2/DetourCrowd avoidance) | Clean server-client thread-safe batching and first-class 2D + 3D parity. **Gap:** No spline mesh extrusion or spline graph. |
| **Dedicated Simulation / Logistics Patterns** | Exact cubic Bezier / clothoid / circular-arc segments with strict curvature & slope validation | Flat SoA directed multigraph with de Casteljau mid-edge splitting, turn-constrained edge-state A\*, continuous distance cursors, and interval occupancy locks | Tiled navmesh with fast building-placement carving (`DetourTileCache`) | Separates **topology/simulation data** from **ECS rendering entities** so tens of thousands of segments stay cache-friendly. |

**Noxiouse's takeaway:** Adopt **Unity's** multi-agent surface & obstacle-carving ergonomics, **Godot's** batched thread-safe server synchronization and 2D/3D parity, **Unreal's** tiled Recast/Detour + World Partition streaming and spline-mesh authoring, and fill the shared gap of all three engines with a **runtime-mutable `SplineGraph`** backed by flat SoA storage.

---

## 3. Part A -- Spline System (2D & 3D Continuous Curves)

### 3.1 Unified 2D & 3D Data Model

One curve type serves both 2D and 3D games so C++, C#, serialization, and editor tools never diverge:

```cpp
enum class SplineDimension : uint8_t
{
    Space3D = 0, // Full 3D (Y-up)
    PlaneXY = 1, // 2D XY plane (Z locked to component origin; matches Box2D & Renderer2D)
    PlaneXZ = 2  // 2.5D top-down XZ plane (Y locked to component origin)
};

enum class SplineKnotMode : uint8_t
{
    Linear,          // Straight line segments (zero tangents)
    AutoSmooth,      // Centripetal Catmull-Rom (no overshoot/cusps on uneven knot spacing)
    BezierAligned,   // Mirrored direction, independent in/out handle lengths (C1/G1 smooth)
    BezierBroken     // Independent in/out handles (sharp corners allowed)
};

enum class SplineUpMode : uint8_t
{
    WorldUp,           // Keeps local +Y aligned toward world +Y (roads, tracks, upright conveyors, walking paths)
    ParallelTransport, // Rotation-Minimizing Frame (RMF / double-reflection; twist-free on loops, vertical pipes, cables)
    PlaneNormal        // Fixed plane normal (+Z for PlaneXY, +Y for PlaneXZ)
};

struct SplineKnot
{
    glm::dvec3 Position{ 0.0 };  // Local space (or world space in SplineGraph); double for LWC
    glm::vec3  TangentIn{ 0.0f };  // Relative incoming Bezier handle (or auto-computed)
    glm::vec3  TangentOut{ 0.0f }; // Relative outgoing Bezier handle
    glm::vec2  Scale{ 1.0f };      // Cross-section width/height scale (mesh extrusion / corridor width)
    float      Roll = 0.0f;        // Extra twist around tangent (radians)
    SplineKnotMode Mode = SplineKnotMode::AutoSmooth;
    uint32_t   UserFlags = 0;      // Generic game-defined bitfield
};
```

- **Canonical evaluation:** Every segment `(i -> i+1)` resolves to a **cubic Bezier** `(P0, P1, P2, P3)` (Linear sets `P1 = lerp(P0, P3, 1/3)`, `P2 = lerp(P0, P3, 2/3)`; `AutoSmooth` computes centripetal Catmull-Rom tangents converted to Bezier handles). One fast evaluation kernel handles every mode.
- **2D projection rule:** When `Dimension == PlaneXY` (or `PlaneXZ`), knot editing, tangent calculation, and closest-point queries project onto the active plane, and `EvaluateFrame` guarantees `Up = (0, 0, 1)` (or `(0, 1, 0)`) and `Right = normalize(cross(Tangent, Up))`.

### 3.2 Arc-Length LUT, Framing & Spatial Queries

Each `SplineCurve` maintains a lazy-rebuilt `SplineCache` (invalidated by a monotonic `Version` counter):

- **Arc-length LUT:** Per-segment cumulative distance table (16 samples/segment via 5-point Gauss-Legendre quadrature).
  - `GetTotalLength() -> double`
  - `DistanceToParam(double distance) -> { uint32_t segment, float t }` in $O(\log N)$ binary search + linear/Newton refinement.
  - `ParamToDistance(uint32_t segment, float t) -> double` in $O(1)$.
- **Evaluation API:**
  - `EvaluatePosition(double distance) -> glm::dvec3`
  - `EvaluateTangent(double distance) -> glm::vec3`
  - `EvaluateFrame(double distance) -> SplineFrame { Position, Forward, Right, Up, Scale }` (uses **Wang et al. Double-Reflection RMF** for `ParallelTransport` and damped world-up projection for `WorldUp`, interpolated with knot `Roll`).
  - `EvaluateCurvature(double distance) -> float` (turning radius $R = 1 / \kappa$) and `EvaluateSlopeRadians(double distance) -> float`.
- **Spatial & Placement Helpers (generic building blocks):**
  - `FindClosestPoint(glm::dvec3 queryPoint) -> SplineHit { Distance, Position, SqDistance }` (coarse LUT scan / segment AABB pruning + 4-iteration Newton-Raphson).
  - `SubdivideAt(double distance) -> pair<SplineCurve, SplineCurve>` (**exact de Casteljau split** -- zero shape drift!).
  - `SamplePolyline(float maxChordError, float maxStepLength) -> vector<SplineSample>` (adaptive subdivision: straight runs emit 2 points, tight curves emit dense points).
  - `BuildArcSegment(P0, Dir0, P1, Dir1)` / `BuildSmoothConnect(P0, Dir0, P1, Dir1)` — generic geometric constructors for smooth tangent-continuous segments (Hermite/Bezier auto-handle scaling by chord distance $d / 3$ or bi-arc/circular-arc fitting).

### 3.3 ECS Components (Rendering, Instancing, Physics & Traversal)

- **`SplineComponent`:** Owns `SplineCurve`, `bool ClosedLoop`, `SplineDimension`, `SplineUpMode`, optional `SplineData` named float/int channels interpolated along the curve.
- **`SplineMeshComponent` (3D Mesh Deformation):** (2026-12-24: all submeshes drawn, one tile length for the whole mesh, tiles bounded by 4 million vertices instead of 256)
  - References a `StaticMesh` asset (or procedural 2D cross-section profile), `StartDistance` / `EndDistance` (or full spline), `TileLength` (repeat mesh automatically along curve), `ForwardAxis` (`+X`, `+Z`, etc.), and `GenerateCollision` (`bool`).
  - **Renderer integration (Visibility Buffer + Meshlets + Ray Tracing):** Deforms vertices on a `JobSystem` worker -> runs existing meshlet/cluster build (`DynamicMesh` / `GeometryArena` path) + optional Jolt `MeshShape`. Because output is a standard meshlet asset/dynamic mesh, it automatically participates in **GPU culling, Hi-Z, shadows, GI, reflections, and ray tracing** with zero custom raster passes!
- **`SplineInstancerComponent` (2D & 3D):**
  - Instantiates a `StaticMesh`, `Sprite`, or `Prefab` at fixed distance spacing (or fixed count) along the spline with alignment (`AlignToFrame`, `KeepUpright`), local offset, and deterministic seeded jitter.
- **`SplineCollider2DComponent` / `SplineCollider3DComponent`:**
  - 2D: Generates a Box2D `b2ChainId` (or capsule segments) from `SamplePolyline`.
  - 3D: Generates a Jolt `MeshShape` (from `SplineMeshComponent`) or a `CompoundShape` of capsules along the polyline.
- **`SplineFollowerComponent`:**
  - Generic mover: `SplineEntity` (or `GraphId + GraphCursor`), `Distance`, `Speed`, `LoopMode` (`Once`, `Loop`, `PingPong`), `AlignRotation`, `Active`. Updated in parallel in `SystemGraph`.

---

## 4. Part B -- Spatial Route Graph (`SplineGraph`)

A generic, **runtime-mutable** directed/bidirectional weighted multigraph where **edges are `SplineCurve`s** and **nodes are spatial junctions**. Designed to handle anything from a 20-node patrol route to a 100,000-edge player-built transport/utility network.

### 4.1 Architecture Diagram

```mermaid
flowchart TB
    subgraph Authoring["Authoring / Gameplay (Editor or C# Runtime)"]
        E1["Editor Graph Pen & Gizmos"]
        E2["C# / C++ Builder API (Connect, SplitEdge, Snap)"]
    end

    subgraph Core["SplineGraph (Flat SoA Storage, Scene-Owned)"]
        Nodes["Nodes SlotMap (GraphNodeId -> Pos, Tangent, Tags, Transitions)"]
        Edges["Edges SlotMap (GraphEdgeId -> NodeA, NodeB, Dir, SplineCurve, Cost, Tags)"]
        Spatial["Spatial Hash / Loose AABB Grid (Double-Precision Cell Keys)"]
        Occ["GraphOccupancy (Optional Interval & Node Reservations)"]
    end

    subgraph Queries["Queries & Traversal (Thread-Safe / Async JobSystem)"]
        Snap["Snap Queries (FindNearestNode / FindNearestPointOnEdge)"]
        Path["Edge-State A* Pathfinder (Turn Constraints, Tag Masks, Cost Callbacks)"]
        Cursor["GraphCursor (Continuous Multi-Edge Distance Stepping)"]
    end

    subgraph Visuals["Optional ECS Presentation (Decoupled)"]
        Mesh["SplineMeshComponent / Instanced Meshes"]
        Phys["Jolt / Box2D Colliders"]
        NavBridge["NavModifier / NavLink Bridge"]
    end

    E1 --> Core
    E2 --> Core
    Nodes --> Spatial
    Edges --> Spatial
    Core --> Snap
    Core --> Path
    Core --> Cursor
    Core -.->|"OnEdgeAdded / OnEdgeSplit / OnEdgeRemoved"| Visuals
```

### 4.2 Data Layout (Generational SlotMap, Cache-Friendly)

```cpp
struct GraphNodeId { uint32_t Index = ~0u; uint32_t Generation = 0; };
struct GraphEdgeId { uint32_t Index = ~0u; uint32_t Generation = 0; };

enum class EdgeDirection : uint8_t
{
    Bidirectional = 0, // Traversable A->B and B->A
    ForwardOnly   = 1, // Traversable A->B only
    ReverseOnly   = 2  // Traversable B->A only
};

struct GraphTransition
{
    GraphEdgeId FromEdge;
    GraphEdgeId ToEdge;
    float       ExtraCost = 0.0f; // Turn penalty / switch delay
    bool        Allowed   = true; // Can be toggled dynamically (switches, traffic lights, locked gates)
};

struct GraphNode
{
    glm::dvec3  Position{ 0.0 };
    glm::vec3   Axis{ 0.0f, 0.0f, 1.0f }; // Optional canonical junction tangent for C1 continuity
    uint64_t    Tags = 0;                 // 64-bit game-defined category/layer bitmask
    uint32_t    UserFlags = 0;
    UUID        OwnerEntity = 0;          // Optional ECS entity link (0 = pure graph node, no entity overhead)
    SmallVec<GraphEdgeId, 4>     IncidentEdges;
    SmallVec<GraphTransition, 8> Transitions; // Explicit allowed (InEdge -> OutEdge) pairs
};

struct GraphEdge
{
    GraphNodeId   NodeA;
    GraphNodeId   NodeB;
    EdgeDirection Direction = EdgeDirection::Bidirectional;
    SplineCurve   Curve;                  // Endpoints anchored to NodeA.Position & NodeB.Position
    double        Length = 0.0;           // Cached arc length
    float         CostMultiplier = 1.0f;  // Dynamic cost (speed limit, congestion, terrain penalty)
    bool          Blocked = false;        // O(1) dynamic annotation without modifying topology
    uint64_t      Tags = 0;
    uint32_t      UserFlags = 0;
    UUID          OwnerEntity = 0;        // Optional visual/collider ECS entity (pairs with SplineEdgeRefComponent)
    GraphEdgeId   LeftAdjacentEdge{};     // Optional lateral neighbor for multi-lane roads / parallel tracks
    GraphEdgeId   RightAdjacentEdge{};    // Optional lateral neighbor for multi-lane roads / parallel tracks
};

// Optional ECS link component on placed visual/collider entities owned by a SplineGraph edge or node.
struct SplineEdgeRefComponent
{
    UUID        GraphEntity = 0;
    GraphEdgeId Edge;
};
```

### 4.3 Why Explicit Node Transitions & Edge-State A\* Matter

A naive point-to-point A\* graph breaks on real spatial networks (roads, tracks, pipes, conveyors):
- Consider a **Y-junction** where edges `E_stem`, `E_left`, and `E_right` meet at node `N`:
  - Coming from `E_stem`, you can continue onto `E_left` or `E_right` (smooth ~0°–30° tangent alignment).
  - Coming from `E_left`, you can continue onto `E_stem`, **but you CANNOT hairpin-turn 160° directly onto `E_right`**!
- **Solution:**
  1. Each `GraphNode` maintains a `Transitions` list of valid `(FromEdge -> ToEdge)` pairs, **auto-generated** from incoming/outgoing tangent alignment (`dot(inTangent, outTangent) >= cos(MaxTurnAngleDeg)`) whenever an edge connects, and **overridable** per-pair by gameplay code (switches, traffic signals, one-way merges, turn bans).
  2. **Pathfinding uses Edge-State A\***: search states are `(GraphEdgeId, bool forward)` rather than `GraphNodeId`, with Euclidean distance heuristic `length(currentEndPos - goalPos) * minCostMultiplier`.
     - Naturally handles directed edges, forbidden U-turns, per-junction turn costs, and multi-edges (parallel tracks/lanes between the same two nodes).
     - Supports `GraphQueryFilter { uint64_t RequiredTags; uint64_t ForbiddenTags; bool AllowBlocked; float (*CustomEdgeCost)(GraphEdgeId); }`.
     - Async batch query API on `NoxTasks::JobSystem` (read-locked snapshot during `SystemGraph` query phase).

### 4.4 Runtime Topology Editing & Events

Every topology change is a first-class, deterministic operation (works in editor with undo/redo, in runtime C#/C++, and over multiplayer RPCs):

- `AddNode(pos, axis, tags) -> GraphNodeId`
- `ConnectNodes(nodeA, nodeB, curve, direction, tags) -> GraphEdgeId`
- **`SplitEdge(edgeId, distance)` -> `{ GraphNodeId newNode, GraphEdgeId edgeFirst, GraphEdgeId edgeSecond }`**:
  - Uses **de Casteljau subdivision** so the curve geometry is mathematically identical before and after the split.
  - Transfers node endpoints, recomputes transitions at `newNode`, updates spatial hash in $O(1)$.
  - Fires `OnEdgeSplit(oldEdge, splitDist, newNode, edgeFirst, edgeSecond)` so gameplay systems seamlessly remap any moving entities/items on `oldEdge` onto `edgeFirst` / `edgeSecond`!
- `MergePassThroughNode(nodeId)` -> merges two collinear/adjacent edges back into one when a degree-2 junction is removed.
- `RemoveEdge(edgeId)` / `RemoveNode(nodeId)` (with `pruneOrphanNodes` option).
- `SetEdgeBlocked(edgeId, blocked)` / `SetEdgeCost(edgeId, cost)` / `SetTransitionAllowed(nodeId, from, to, allowed)` -> $O(1)$ dynamic annotations; bump `RoutingVersion` so active routes know when to re-validate.

### 4.5 Continuous Traversal Cursor (`GraphCursor`) & Occupancy

- **`GraphCursor { GraphEdgeId Edge; double Distance; bool Forward; }`**:
  - `Advance(const SplineGraph& graph, double delta, IRouteSelector& selector, GraphStepEvents& outEvents)`:
  - Advances smoothly along `Edge`; when `Distance` crosses `Edge.Length` (or `0`), queries `selector.ChooseNextEdge(node, currentEdge)` (either following a precomputed A\* `GraphRoute`, a round-robin/priority branch rule, or stopping at dead-end), carries the leftover distance cleanly onto the next edge, and loops until `delta` is consumed.
  - Works identically at any tick rate (60 Hz fixed update or variable framerate) even if an object crosses 3 tiny edges in a single frame.
- **`GraphOccupancy` (Optional Generic Reservation Primitive):**
  - Tracks sorted non-overlapping `[startDist, endDist]` occupancy intervals per edge (useful for collision spacing, headway queries `DistanceToNextOccupant(cursor, maxLookahead)`, or edge-segment reservations) and simple `TryReserveNode(nodeId, ownerId)` / `ReleaseNode(...)` locks for junctions/intersections.
  - Strictly policy-free: the engine stores intervals and answers spatial queries; games define their own rules (signals, braking distances, merge priorities).

---

## 5. Part C -- Navigation Mesh System (`NavWorld`, 3D & 2D)

### 5.1 Backends: Unified Detour Runtime + Dedicated 3D (Recast) & 2D (Clipper2) Bakers

- **3D Baker & Shared Runtime:** `recastnavigation` (zlib license; static git submodule under `NoxCore/vendors/recastnavigation`, matching Jolt/meshoptimizer/zstd — zero extra DLLs in packaged builds).
  - Modules used: `Recast` (3D voxelization & polygonization), `Detour` (shared 2D + 3D runtime queries & funnel smoothing), `DetourTileCache` (fast runtime obstacle carving), `DetourCrowd` (multi-agent local steering & avoidance).
- **2D Baker:** `Clipper2` (BSL-1.0 license; static git submodule under `NoxCore/vendors/Clipper2`) + lightweight ear-clipping / Hertel-Mehlhorn convex polygonization → emits standard `dtNavMesh` tiles directly.
- **Zero-leak wrapper:** All Recast, Detour, and Clipper2 headers stay strictly inside `NoxCore/src/NoxCore/Navigation/Backends/` (same boundary rule as Jolt in `Physics/Jolt/` and Vulkan in `NRI/Vulkan/`).

### 5.2 Unified Detour Runtime with Dedicated 3D & 2D Bakers

Because `Detour` (`dtNavMesh`, `dtNavMeshQuery`, `dtCrowd`) only consumes convex polygons (up to 6 vertices) and adjacency links, both 3D and 2D share **100% of the runtime API** (`FindPath`, `FindNearestPoint`, `Raycast`, `NavArea` costs, `NavLink`, `NavObstacle`, `DetourCrowd`, and C# bindings) while each dimension uses its ideal baker:

- **`NavSpaceMode::Mode3D` (Y-up — Recast 3D Baker):**
  - Collects input triangles inside each dirty tile's expanded bounds (converted to meters via `WorldUnitsPerMeter`):
    1. `MeshComponent` marked `NavInclude` (or static `RigidBody3D` / `Collider3D` shapes -- configurable per project/bounds).
    2. `VoxelWorldComponent` chunks via the existing watertight binary greedy mesher (`VoxelCollision`).
    3. `SplineMeshComponent` / `SplineCollider3DComponent` if marked navigable.
  - Rasterizes into Recast heightfields, filters walkable slopes/ledges/heights per `NavAgentProfile`, applies `NavModifierComponent` area IDs, and builds `DetourTileCache` compressed layers + `dtNavMesh` tile.
- **`NavSpaceMode::PlaneXY` (2D Games) & `PlaneXZ` (2.5D Games) — Exact 2D Polygon Baker (`Clipper2`):**
  - Collects 2D walkable regions and obstacle outlines (`BoxCollider2D`, `CircleCollider2D`, `SplineCollider2D`, tilemap/sprite polygons, `NavModifierComponent` polygons), offsets obstacles outward by `AgentProfile.Radius` via `Clipper2` boolean union/difference (exact vector geometry — zero voxel stair-stepping, <0.5 ms per tile), decomposes the walkable area into convex polygons (≤ 6 vertices), and writes them directly into a single-layer tiled `dtNavMesh` (`(x, y) <-> (x, 0, y)` for `PlaneXY`)!
  - Runtime queries and `DetourCrowd` automatically project between `(x, y)` and the Detour plane so 2D and 3D games use identical runtime code and C# APIs.

### 5.3 Multi-Agent Profiles, Tiling, Large World Coordinates & Streaming

- **`NavAgentProfile` (Project Settings):**
  - `Name`, `RadiusMeters`, `HeightMeters`, `MaxClimbMeters`, `MaxSlopeDegrees`, `TileSizeMeters` (default `16.0f`–`32.0f`), `CellSizeMeters` (default `Radius / 3.0f`).
  - Each profile owns an independent tiled `dtNavMesh` + `dtTileCache` inside `NavWorld`.
- **Large World Coordinates:**
  - `NavWorld` stores a `glm::dvec3 Origin` (snapped to tile grid or active region center) and converts `double` world positions <-> local `float` meters around tile/region origin before passing to Detour.
  - For endless streaming worlds (World Partition), tile coordinates `(tx, tz)` are indexed in `int32_t` grid space and rebasing shifts the float origin cleanly when the camera/simulation origin moves (matching `Renderer::RenderOriginStepMeters`).
- **World Partition & Cooked `.nnav` Assets:**
  - Baked tiles serialize into `.nnav` binary blobs (`NOXNAV01`, Zstd-compressed via `libzstd_static`).
  - For World Partition scenes, tiles are partitioned per `.noxcell` cell so streaming a cell in/out simply calls `dtNavMesh::addTile` / `removeTile` (~0.1 ms, zero rebaking!).
  - `GamePackager.cpp` ships `.nnav` files in **both client and dedicated server (`--server`) packages**!

### 5.4 Dynamic Runtime Updates (Two-Tier Speed)

1. **Tier 1 -- Fast Obstacle Carving (`DetourTileCache`, 1–3 ms):**
   - `NavObstacleComponent` (box or cylinder) calls `dtTileCache::addObstacle` / `removeObstacle` / `update` on a `JobSystem` worker.
   - Ideal for player-placed structures, doors, parked vehicles, crates, and movable machinery — zero raw-triangle re-voxelization!
   - Optional `CarveOnlyWhenStationary` (moves as a soft crowd obstacle while moving; carves into navmesh once stationary for >0.25 s, matching Unity's best practice).
2. **Tier 2 -- Structural Tile Rebuild (10–40 ms async on `JobSystem`):**
   - Triggered automatically by `VoxelWorld` edits (`MarkDirtyBounds(chunkAABB)`), terrain changes, or static mesh spawns/destroys.
   - Only affected `(tx, tz)` tiles (typically 1–4 tiles) are queued in a priority dirty set (closest to active players/agents first), voxelized on background `JobSystem` workers (capped to e.g. 2 tiles/frame budget), and swapped into `dtNavMesh` atomically at the frame sync point.

### 5.5 ECS Components

- **`NavBoundsComponent`:** Box volume defining bake extents, `NavSpaceMode`, list of enabled `AgentProfile` indices, `AutoRebuildAtRuntime` flag, optional pre-baked `.nnav` `AssetHandle`.
- **`NavModifierComponent`:** Box/Sphere/Cylinder/SplineCorridor volume assigning a `NavAreaId` (0..63, e.g. `Walkable=1`, `Road=2`, `Mud=3`, `Hazard=4`, `Blocked=0`).
- **`NavObstacleComponent`:** Shape (`Box`, `Cylinder`), `Extents`/`Radius`/`Height`, `CarveNavMesh`, `CarveOnlyWhenStationary`, `MoveThreshold`.
- **`NavLinkComponent`:** Local `StartPoint` / `EndPoint`, `Width` (point or wide edge link), `Bidirectional`, `AreaId`, `UserFlags`, `AutoTraverse` (or fire C# event `OnNavLinkReached` for custom jump/climb/teleport animations).
- **`NavAgentComponent`:**
  - `AgentProfileIndex`, `MaxSpeed`, `Acceleration`, `StoppingDistance`, `AutoBraking`, `AvoidanceQuality` (`Off`, `Low`, `Medium`, `High`), `AreaCostMask` / per-area multipliers.
  - `MovementDriver`: `TransformDirect` (pure kinematic), `CharacterController3D` (writes desired velocity to Jolt `CharacterController3DComponent`), `RigidBody2D` (writes velocity to Box2D `RigidBody2DComponent`), or `ScriptManual` (exposes `DesiredVelocity` to C#).
  - Runtime state: `TargetPosition`, `PathStatus` (`Idle`, `Pending`, `Valid`, `Partial`, `Failed`), `DesiredVelocity`, `RemainingDistance`.

---

## 6. Bridge Between Splines/Graphs & NavMesh (Opt-In)

Neither system depends on the other's core, but a thin bridge (`NoxCore/src/NoxCore/Navigation/NavSplineBridge.h/.cpp`) enables powerful cross-system behaviors:

1. **Spline Corridor as `NavModifier`:**
   - Any `SplineComponent` or `SplineGraph` edge (filtered by `TagMask`) can register a rasterized corridor of `Width` + `AreaId` into `NavWorld` tiles (e.g., stamp roads as low-cost `Area::Road` so AI naturally walks on sidewalks/roads, or stamp tracks/belts as high-cost `Area::Hazard` so AI avoids crossing them unless necessary!).
   - When a runtime `SplineGraph` edge is added/removed, it simply calls `NavWorld::MarkDirtyBounds(edgeAABB)` (or updates a `DetourTileCache` obstacle chain).
2. **Spline / Graph Edge as `NavLink`:**
   - A `NavLinkComponent` can optionally reference a `SplineEntity` (or `GraphEdgeId`) so when an agent traverses the off-mesh link, it smoothly follows the curved spline (curved bridge, jump arc, zip-line) instead of a straight line!

---

## 7. Frame Flow, `SystemGraph` & Threading

```mermaid
flowchart LR
    S1["C# OnFixedUpdate / OnUpdate\n(Graph mutations, SetDestination)"] --> S2
    S2["Spline & Graph Sync\n(Dirty LUTs, Spatial Hash,\nFlush Topology Events)"] --> S3
    S3["Parallel Update Phase (JobSystem)\n- SplineFollowerSystem\n- Async Graph A* Batch\n- NavCrowdSystem (DetourCrowd)\n- Physics 2D / 3D\n- Animation & Transforms"] --> S4
    S4["Async Background Workers\n(JobSystem Low-Priority)\n- Dirty NavTile Recast Bake\n- DetourTileCache Obstacle Carve\n- Async SplineMesh Deform/Meshlet"] --> S5
    S5["Frame Sync Point\n- Atomic Swap Ready NavTiles\n- Apply EntityCommandBuffer\n- C# Callbacks (OnArrived, OnNavLink)"]
```

- **Thread safety:**
  - `SplineGraph` mutations apply at the deterministic `Spline & Graph Sync` barrier (or immediately on main thread during scripts, with a `shared_mutex` or snapshot version for worker-thread read-only path queries).
  - `NavWorld` buffers obstacle moves and dirty AABBs during the frame, steps `DetourCrowd` in parallel, and swaps finished background-baked tiles into `dtNavMesh` at the sync point so active queries never see half-built tiles.
  - All structural ECS changes (spawning/destroying deformed spline meshes or instanced entities) go through `EntityCommandBuffer`.

---

## 8. C# Scripting API, Serialization & Editor Tooling

### 8.1 C# API (`Nox.ScriptCore`)

- **Splines:** `SplineComponent` (`Length`, `EvaluatePosition(dist)`, `EvaluateTangent(dist)`, `EvaluateFrame(dist)`, `EvaluateCurvature(dist)`, `FindClosestDistance(pos)`, `AddKnot(...)`, `SetKnot(...)`, `RemoveKnot(...)`).
- **Spline Graphs:** `SplineGraph` (`AddNode`, `Connect`, `SplitEdge`, `RemoveEdge`, `RemoveNode`, `SetEdgeBlocked`, `SetEdgeCost`, `SetTransitionAllowed`, `FindNearestNode`, `FindNearestPoint`, `FindPath`, `FindPathAsync`, `GraphCursor.Advance(...)`, `Occupancy.AddInterval / DistanceToNext / TryReserveNode`).
- **NavMesh:** `NavMesh` (`FindPath`, `FindPathAsync`, `SamplePosition`, `Raycast`, `SetAreaCost`, `MarkDirtyBounds`), `NavAgentComponent` (`SetDestination`, `Stop`, `Warp`, `DesiredVelocity`, `RemainingDistance`, `PathStatus`, `OnArrived`, `OnNavLinkReached`).

### 8.2 Serialization & Assets

- `SplineComponent`, `NavBoundsComponent`, `NavModifierComponent`, `NavObstacleComponent`, `NavLinkComponent`, `NavAgentComponent` serialize cleanly into `.nox` scenes and `.nprefab` prefabs via `SceneSerializer` & `ComponentReflection`.
- `SplineGraph` supports both scene-embedded serialization (YAML/binary block) and standalone `.nsgraph` assets + runtime binary snapshot serialization (for savegames and multiplayer join sync).
- Baked NavMeshes save as `.nnav` (`NOXNAV01`, Zstd-compressed tiles) alongside the scene or per World Partition cell, and are packed into `Content.npak` for both client and server builds.

### 8.3 Editor Tooling (`NoxEditor`)

- **Spline Edit Mode:** Viewport click-to-add knot, drag knot & Bezier handles (2D plane-constrained when `PlaneXY`/`PlaneXZ`), Alt-drag to break/align handles, Shift-click edge to insert/split knot, snap to surface (Jolt raycast) / grid / existing `SplineGraph` node.
- **Graph Debug Overlay:** Toggleable in viewport: color edges by direction (arrows), tags, cost, or blocked status; visualize node transitions (green allowed / red forbidden) and active occupancy intervals.
- **NavMesh Panel & Debug Overlay:** Configure `NavAgentProfile`s and `NavArea` names/colors/default costs in Project Settings; "Bake NavMesh" (async with progress bar), "Auto-Update in Editor" toggle, viewport visualization of navmesh polygons colored by `NavAreaId`, tile boundaries, off-mesh links, obstacles, and live agent paths/avoidance velocities.

---

## 9. Finalized Design Decisions

| # | Topic | Decision | Rationale |
|---|---|---|---|
| **1** | **`SplineGraph` storage vs. ECS entities** | **Hybrid:** ECS `SplineGraphComponent` owning flat SoA `SplineGraph` storage + optional `UUID OwnerEntity` / `SplineEdgeRefComponent` links | Matches `VoxelWorldComponent` and `ParticleEmitterComponent`. Keeps 50k+ edge networks cache-coherent for A\* and save/net sync while allowing any placed edge/node to attach a normal ECS entity for picking, rendering, and dismantling. |
| **2** | **2D vs. 3D NavMesh backend** | **Unified Detour runtime + dedicated bakers:** Recast for 3D (`Mode3D`), exact `Clipper2` 2D polygon clipping + convex decomposition for 2D (`PlaneXY` / `PlaneXZ`) feeding the same `dtNavMesh` / `DetourCrowd` | Zero runtime or C# API duplication (shared `FindPath`, `NavLink`, `NavArea`, `DetourCrowd`), while 2D games get pixel-exact corners and <0.5 ms bakes without fake 3D voxel heightfields. |
| **3** | **3D `SplineMeshComponent` rendering** | **Async CPU vertex deformation (`JobSystem`) → standard Meshlet `DynamicMesh` + Jolt `MeshShape`** | Zero per-frame GPU deform cost; automatically supports Visibility Buffer, Cluster LOD, Hi-Z culling, shadows, GI, Ray Tracing BLAS, and Jolt Physics across Vulkan, D3D12, and Metal with zero shader changes. (Live-wiggling ropes/cables can later add a compute-deform path like `ComputeSkinning.slang` if needed.) |
| **4** | **Runtime dynamic NavMesh updates** | **Two-tier:** `DetourTileCache` (1–3 ms obstacle carving) + async Recast / Clipper2 tile rebuilds on `JobSystem` (for terrain/voxel/structural edits) | Fast placement/movement carving without sacrificing full terrain/voxel walkability updates. |
| **5** | **Multi-lane roads / parallel tracks** | **Node-to-node multigraph + `BuildParallelOffsetCurve` helper + optional `Left/RightAdjacentEdge` links** | Full runtime building, splitting, merging, 3D stacking, and per-edge switches/occupancy, with optional lateral neighbor links ready for multi-lane overtaking. |
| **6** | **Third-party library packaging** | **Static git submodules** under `NoxCore/vendors/recastnavigation` and `NoxCore/vendors/Clipper2` | Pinned versions, zero extra runtime DLLs in packaged games, identical builds on Windows/macOS/Linux. |

---

## 10. Phased Implementation Plan

### Track 1 -- Splines & Spatial Route Graphs (`SP`)

| Phase | Scope | Verification |
|---|---|---|
| **SP0** | `SplineCurve` math core (2D/3D, Bezier/Catmull-Rom/Linear, arc-length LUT, RMF & WorldUp frames, curvature/slope, closest-point, de Casteljau `SubdivideAt`) | Offline unit tests in `NoxToolsTest` (accuracy, round-trip split invariance, 2D/3D frames) |
| **SP1** | `SplineComponent`, `SplineFollowerComponent`, YAML serialization, C# API, viewport debug drawing & interactive Editor Spline Pen / handle gizmos (undo/redo) | Interactive editor authoring + Play mode following |
| **SP2** | `SplineMeshComponent` (async CPU deform → meshlets + Jolt collision), `SplineInstancerComponent`, `SplineCollider2DComponent` (Box2D chain) | Visual + collision check across 3D meshes & 2D Box2D |
| **SP3** | `SplineGraph` core (SoA SlotMap, spatial hash, auto/manual node transitions, `Connect`/`SplitEdge`/`Merge`, edge-state A\*, `GraphCursor`, `GraphOccupancy`, binary/YAML serialization) + C# API | Offline `NoxToolsTest` (Y-switch turn bans, split preservation, 10k-edge A\* benchmark, multi-edge cursor stepping) |
| **SP4** | Editor `SplineGraph` authoring & debug overlay + optional `NavSplineBridge` | End-to-end runtime building, snapping, pathfinding |

### Track 2 -- Navigation Mesh (`NAV`)

| Phase | Scope | Verification |
|---|---|---|
| **NAV0** | Add `recastnavigation` and `Clipper2` static submodules, wrap behind `NoxCore/src/NoxCore/Navigation/Backends/` (zero header leak), unit-test Recast 3D tile baking + Clipper2 2D exact-polygon tile baking + Detour path/raycast queries | Offline `NoxToolsTest` (3D ramp/obstacle + 2D XY exact-corner pathfinding) |
| **NAV1** | `NavWorld`, `NavBoundsComponent`, `NavModifierComponent`, `NavLinkComponent`, `.nnav` Zstd asset serialization, Editor Bake button + viewport polygon/link overlay, `GamePackager` server inclusion | Editor bake + packaged client & server query verification |
| **NAV2** | `NavAgentComponent` + `DetourCrowd` integration in `SystemGraph` (drivers for `Transform`, Jolt `CharacterController3D`, Box2D `RigidBody2D`) + C# API | Multi-agent 3D & 2D crowd movement + avoidance |
| **NAV3** | `NavObstacleComponent` (`DetourTileCache` fast runtime carving) + async dirty-tile rebuild on `JobSystem` + `VoxelWorld` edit hook | Runtime building placement & voxel digging re-pathing |
| **NAV4** | World Partition `.noxcell` tiled `.nnav` streaming + Large World Coordinate origin rebasing + `NavSplineBridge` | Streaming world test far from origin |
