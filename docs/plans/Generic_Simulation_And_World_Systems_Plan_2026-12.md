# Generic Simulation, World-Building & Extensibility Systems -- Architecture Plan (2026-12)

Status: **Architecture locked in (2026-12-15)** — all 4 design decisions finalized (§5); ready for phased `GS0`–`GS8` implementation. Checked against Unreal Engine 5, Unity, Godot 4, and Bevy. Designed to stay 100% genre-agnostic in `NoxCore` while giving individual game projects clean extension points for game-specific logic and custom editor/runtime interfaces. Relates to `docs/archive/Progress_2026.md` (**GS**) and builds on `docs/plans/Splines_And_Navigation_Plan_2026-12.md`.

---

## 1. Goals & Architectural Philosophy

Provide a set of **reusable, genre-agnostic engine primitives** that serve simulation, factory, city-builder, RTS, survival, RPG, and sandbox games equally well — without ever putting game-specific concepts (belts, recipes, power poles, quests, weapons) into `NoxCore`.

### Engine Contracts Respected

- **Opt-in, zero overhead:** A scene or project that does not use a system allocates no spatial structures, runs no ticks, and adds no render passes.
- **2D & 3D Parity:** Spatial systems (`PlacementGrid`, `SnapSocket`, `SpatialIndex`, `ChunkField`) support `PlaneXY`, `PlaneXZ`, and `Space3D` (matching `SplineDimension`).
- **Large World Coordinates (`double`):** Authoritative world positions use `glm::dvec3` and `WorldUnitsPerMeter` (`100 units = 1 m` default); GPU/render buffers rebase to camera-relative float space.
- **Cross-Platform & Headless Server:** Pure C++20 CPU logic works identically on Windows, macOS, Linux, and `NoxRuntime --server` (no GPU required for simulation queries).
- **C# First-Class API:** Every generic system exposes a clean `NoxScriptCore` binding so game projects build their domain-specific mechanics in C# without editing `NoxCore`.

---

## 2. How Major Engines Handle Project-Specific Systems & Custom Interfaces

A key engine-design rule: **the engine provides generic primitives and stable extension hooks; individual projects provide domain-specific systems and UI.**

| Engine | Core vs. Optional Modules | Project-Specific Gameplay Code | Custom Project Editor / Inspector UI | Native High-Perf Escape Hatch |
|---|---|---|---|---|
| **Unreal Engine 5** | Core Engine → **Engine Plugins** (toggled per `.uproject`, e.g. `MassEntity`, `ZoneGraph`, `PCG`) | Game C++ Module (`MyGame`) + Blueprints + Project Plugins (`Plugins/`) | Separate `MyGameEditor` module: `IDetailCustomization`, `FComponentVisualizer`, `FEdMode` | Native C++ game module / plugin DLL |
| **Unity** | Core C++ Engine → **UPM Packages** (installed per project) | Project C# Assemblies (`.asmdef`) in `Assets/` | `Editor/` assembly: `[CustomEditor]`, `EditorWindow`, `Gizmos`, `UIElements` | Burst + Jobs C# or Native C++ DLL plugin |
| **Godot 4** | Core Engine → **Addons** (`addons/`) | GDScript / C# scripts in project | `@tool` scripts + `EditorPlugin` + `EditorInspectorPlugin` | **GDExtension** (per-project C++/Rust shared library) |
| **Bevy** | Minimal ECS Core → **Crates / Plugins** (`app.add_plugins(...)`) | Project Rust crates implementing `Plugin` | Custom editor/inspector plugins registering reflected types | Everything is native Rust plugins |

### Noxiouse's 3-Layer Boundary

1. **Layer 1 — `NoxCore` (Core Generic Engine):**
   - Strictly genre-agnostic primitives (`Scene`, `Renderer`, `Physics`, `Spline`, `Navigation`, `SimScheduler`, `DataAsset`, `GameplayTag`, `PlacementGrid`, `InstancedMeshPool`, `SpatialIndex`, `DistributionGraph`).
   - Optional larger subsystems can be enabled/disabled per `.nproj` (`Modules:` list) and are always lazy-initialized per `Scene` (0 cost if unused).
2. **Layer 2 — Project C# Assembly (`MyGame.csproj` + `NoxScriptCore`):**
   - **95% of project-specific systems live here.** Project A builds `ConveyorBeltSystem`, `RecipeAsset : DataAsset`, `PowerGridBridge`. Project B builds `DialogueSystem`, `QuestAsset : DataAsset`, `CombatStats`.
   - Neither project pollutes `NoxCore` or `NoxEditor`.
   - Project-specific editor tools live in `Assets/Scripts/Editor/` inside the project (compiled into an editor-only assembly loaded by `NoxEditor`, and automatically stripped by `GamePackager` for shipped builds).
3. **Layer 3 — Optional Native Project Plugin (`INoxPlugin`, opt-in escape hatch):**
   - If a single project ever needs raw C++ SIMD throughput (e.g. simulating 500k belt items per tick), it compiles a per-project shared library (`.dll` / `.dylib` / `.so`) declared in `.nproj` and loaded at startup via a small C ABI (`NoxPluginInit` / `NoxPluginShutdown`) — identical in spirit to Godot's **GDExtension** and Unreal's **Project Plugin**.

---

## 3. System Designs (Aligned 1:1 with Phases `GS0`–`GS8`)

### GS0 — Project Extensibility Hooks (Boundary Foundation)

**Goal:** Establish the clean engine/project separation before adding any simulation or game-specific code.

**Generic Design (`NoxCore/src/NoxCore/Project/` + `NoxCore/src/NoxCore/Scripting/`):**
- **Per-Project Module Manifest (`.nproj`):**
  - Optional `Modules:` list (e.g. `[Navigation, Spline, PlacementGrid, DistributionGraph, Voxel]`) and optional `Plugins:` list. Unlisted optional subsystems stay unloaded / uninitialized.
- **Runtime Simulation Hook (`ISimulationSystem` in `NoxScriptCore`):**
  - Lightweight interface (`SimPhase Phase { get; }`, `void OnSimStart()`, `void OnSimTick(in SimTickContext ctx)`, `void OnSimStop()`) discovered on project assembly load and registered cleanly into the scene lifecycle.
- **Editor vs. Runtime Script Assembly Split:**
  - `Assets/Scripts/Editor/` is compiled separately from gameplay scripts so `NoxEditor` loads project-specific editor tools while `NoxRuntime` and `GamePackager` never include them.

---

### GS1 — Fixed-Timestep Simulation Scheduler & Sleep/LOD Ticking

**Industry Reference:**
- **Unreal Engine 5:** Tick Groups (`TG_PrePhysics`, `TG_DuringPhysics`, `TG_PostPhysics`), per-actor `TickInterval`, and `MassEntity` processor phases.
- **Unity:** `FixedUpdate` (global fixed timestep) + DOTS `SystemGroup` with explicit ordering.
- **Godot 4:** `_physics_process(delta)` fixed tick + `Engine.physics_ticks_per_second` + `Engine.time_scale`.
- **Satisfactory / Simulation Best Practice:** Standard IEEE-754 fixed-timestep with integer `TickIndex` (`uint64_t`), render interpolation `alpha`, server-authoritative networking, and **entity sleep/wake** (idle entities cost 0 CPU until woken).

**Generic Design (`NoxCore/src/NoxCore/Simulation/SimScheduler.{h,cpp}`):**
- **Decoupled Fixed Tick Loop (Standard IEEE-754 + Server-Authoritative `NoxNet`):**
  - Configurable `FixedTickRate` (default `60 Hz`, overridable per project), `uint64_t CurrentTick`, `double FixedDelta`, accumulator with max-catchup clamp (prevents spiral of death), and `float InterpolationAlpha` passed to render/camera interpolation.
  - Engine-level `TimeScale` (`0.0` pause, `1.0`, `2.0`, `4.0`, single-step `StepOneTick()`).
  - Server-authoritative alignment: `NoxRuntime --server` runs `SimScheduler` headless; clients sync snapshots/RPCs over `NoxNet` without requiring fixed-point cross-platform lockstep.
- **Ordered Simulation Phases:**
  - `PrePhysics` → `Physics` → `PostPhysics` → `Simulation` → `LateSimulation` → `RenderSync`.
  - Both C++ systems and C# `ISimulationSystem` classes register into a phase with explicit dependencies (backed by `NoxTasks::SystemGraph`).
- **Staggered Tick Buckets & Sleep/Wake:**
  - Generic `TickPolicy` (`EveryTick`, `EveryNTicks(n)` staggered by `entityId % n`, `EventDriven / Sleeping`).
  - Sleeping entities are removed from the active iteration list until `Wake(entity)` is called.

---

### GS2 — Data-Driven Asset Registry, Hierarchical Gameplay Tags & Layered VFS (`Base → DLC → Mods`)

**Industry Reference:**
- **Unreal Engine 5:** `UDataAsset` + `UDataTable` + `FGameplayTag` (`"Item.Resource.Ore.Iron"`, hierarchical `MatchesTag()` in O(1)) + pak mount priority.
- **Unity:** `ScriptableObject` assets + Addressables / AssetRegistry.
- **Godot 4:** Custom `Resource` classes (`.tres` / `.res`) edited directly in the Inspector + `.pck` overlay loading.

**Generic Design (`NoxCore/src/NoxCore/Data/`):**
- **Hierarchical `GameplayTag` (`uint32_t` ID):**
  - Dot-separated hierarchy (`Category.SubCategory.Leaf`) registered in a project-wide `GameplayTagTable`.
  - Fast `MatchesExact(tag)` and `MatchesHierarchy(parentTag)` (e.g., `Item.Ore.Iron` matches `Item.Ore`) plus `GameplayTagContainer` bitset/sorted-vector queries (`HasAll`, `HasAny`).
  - Zero string comparisons at runtime.
- **Typed `DataAsset` & `DataTable` (`.ndata`):**
  - Base `DataAsset` class in C++ and C# (`public abstract class DataAsset`) using Nox's existing reflection & YAML/binary serializer.
  - Projects define arbitrary subclasses (items, recipes, units, spells, biomes) and author them as assets in the Content Browser, automatically editable in the Inspector and hot-reloadable.
- **Layered VFS & `DataRegistry` (`Base → DLC → Mods`):**
  - Ordered mount stack (`Priority`: `0 = Base`, `100+ = DLC`, `200+ = Mods`) backed by directories in editor/dev or `.npak` archives in packaged builds.
  - Higher-priority packs can **add** new `DataAsset`s, **replace** an existing asset by stable string ID, or **patch** specific YAML/JSON fields (merge overlay) without modifying base files.
  - `DataRegistry` resolves the final merged view, indexes all `DataAsset`s by `AssetHandle`, string ID, type, and `GameplayTag`, and cooks them into compact binary inside `.npak` at packaging time.

---

### GS3 — Grid, Spatial Occupancy & Snap-Socket Placement

**Industry Reference:**
- **Unity:** `Grid` + `Tilemap` (2D/hex/iso), no built-in 3D occupancy or socket snapping.
- **Godot 4:** `TileMapLayer` (2D) + `GridMap` (3D), no built-in port/socket typing.
- **Unreal Engine 5:** `StaticMeshSocket` (named transform sockets on meshes) + modular snapping in editor; runtime placement grids are built per-game.

**Generic Design (`NoxCore/src/NoxCore/World/PlacementGrid.{h,cpp}`):**
- **Component-Owned `PlacementGridComponent` + Default World Grid Helper:**
  - Each `PlacementGridComponent` owns its own sparse chunked 2D or 3D cell map (`ChunkCoord -> fixed cell array`, e.g. `16×16` in 2D or `16×16×16` in 3D) in the owning entity's **local space** (supporting multiple independent grids in one scene, including moving/rotating platforms, ships, or vehicles).
  - `Scene::GetOrCreateDefaultPlacementGrid()` provides a convenient world-origin singleton helper for games that only need one static world grid.
  - Configurable `CellSize`, `GridPlane` (`PlaneXY`, `PlaneXZ`, `Space3D`), and bitmask **Occupancy Layers** (`uint32_t LayerMask` — game defines meaning, e.g. ground, aerial, underground, utility).
  - Multi-cell footprints (`ivec3 Size`, 90° yaw rotation, optional custom cell bitmask for L/T shapes), atomic `CanPlace`, `Occupy`, `Vacate`, `QueryCell`, and `WorldToCell` / `CellToWorld` transforms using `glm::dvec3`.
- **Typed Snap Sockets (`SnapSocketComponent` / `SocketDef`):**
  - Named local-space transforms `(Name, LocalPos, LocalRot, GameplayTag SocketType, GameplayTag AcceptsMask, SocketDirection In/Out/Bidirectional)` authored on prefabs/meshes or entities.
  - Generic `FindBestSnap(rayOrWorldPos, candidateSockets, maxRadius)` returns aligned world transform + matched socket pair so **any** modular system (buildings, pipes, roads, tracks, furniture, spaceship modules) gets magnetic snapping for free.
- **Bulk / Drag-Placement Helper:**
  - Generic line/rect/path cell generator (`GenerateLineCells`, `GenerateRectCells`) with per-cell validity results for ghost previews.

---

### GS4 — Lightweight Dynamic Instancing & Render-Only Batches

**Industry Reference:**
- **Unreal Engine 5:** `UInstancedStaticMeshComponent` (ISM) / `UHierarchicalInstancedStaticMeshComponent` (HISM) — one component renders tens of thousands of transforms with `PerInstanceCustomData`.
- **Unity:** `Graphics.RenderMeshInstanced` / `BatchRendererGroup` — bypasses `GameObject` overhead completely.
- **Godot 4:** `MultiMeshInstance3D` / `MultiMeshInstance2D` — flat transform + custom-data buffer uploaded to GPU.

**Status (2026-12-24): built as Instance Batches** -- `NoxCore/src/NoxCore/Scene/InstanceBatches.{h,cpp}` (owned by the `Scene`, synced in `SyncGpuScene`) and C# `Nox.InstanceBatch` (`FromPrefab`, `new InstanceBatch(template)`, `SetTransforms(positions, rotations)` -- one span call a frame, `Count`, `Dispose`). Copies are GPU scene instances (culling, shadows, ray tracing, picking -> owner). Only changed copies reach the renderer; new copies at most 16,384 a frame. Engine fixes found while measuring: TLAS storage sized for capacity (no 8-10 ms stall per spawn), GPU scene uploads join nearby records. Measured in NoxRuntime on an RTX 3070 (Ray Traced Medium, 1280 x 720): 50k copies 59 FPS, 100k 47, 200k 35 (half of them standing still) -- the 60 FPS at 200k target is not reached yet: at 200k the CPU transform updates (14 ms) are the limit, up to 100k the GPU (ray tracing). Not built yet: per-copy `CustomData` and flags, swap-and-pop slot updates (a script hands the whole list). First user: the factory game's belts (M2).

**Generic Design (planned; built as above):**
- **No-Entity Render Batches:**
  - `InstanceBatchHandle CreateBatch(MeshAsset, MaterialAsset, uint32_t initialCapacity)`
  - Dense handle-indexed SoA arrays: `Transform` (float3x4 camera-relative or double world), `CustomData` (`vec4` for tint/UV-offset/animation phase), `Flags` (visible, cast shadow).
  - Supports **slot updates** (`UpdateInstance`, `RemoveInstance` via swap-and-pop) and **bulk span upload** (`UploadTransforms(ReadOnlySpan<InstanceData>)` from C# or C++) so 50,000+ moving objects require **zero** ECS entities, **zero** Jolt bodies, and **zero** per-object C# interop calls.
- **Renderer Integration:**
  - Feeds directly into Noxiouse's existing GPU-driven visibility-buffer / meshlet culling pipeline (`GpuScene` + `InstanceCulling.slang`), inheriting frustum culling, Hi-Z occlusion culling, and automatic meshlet LOD for free.
  - Optional shader-driven animation via `CustomData` (UV scroll, phase offset, or vertex animation texture index).

---

### GS5 — Non-Physics Spatial Index & Chunked 2D/3D Scalar Fields

**Industry Reference:**
- **Unreal / Unity / Godot:** Games often abuse Physics overlap queries (PhysX/Jolt triggers) for non-physical lookups (auras, radar, AI perception, power coverage), wasting broadphase memory and solver time. Dedicated engines keep a lightweight **non-physics spatial index**.

**Generic Design (`NoxCore/src/NoxCore/Spatial/`):**
- **`SpatialHashGrid<T>` (2D & 3D):**
  - Generic, allocation-light spatial hash / loose grid for arbitrary handles (`EntityId`, `uint32_t` proxy) with configurable cell size and category bitmask.
  - Fast queries: `QueryRadius`, `QueryAABB`, `FindNearest`, `FindKNearest` — thread-safe for concurrent read queries inside `NoxTasks` worker jobs.
- **`ChunkField2D` / `ChunkField3D` (Scalar & Bitmask Maps):**
  - Sparse chunked float/uint8 grids (e.g. `32×32` cells per chunk) with bilinear sampling, brush stamping, optional **diffusion/decay step** (ping-pong compute or CPU job), and procedural seeding via `FastNoise2` (already in `NoxCore/vendors/FastNoise2`).
  - Generic uses: resource density maps, biome weights, fog-of-war, scent/sound/heat/pollution fields, AI influence maps.

---

### GS6 — Generic Distribution / Island Graph Solver

**Industry Reference:**
- Most general engines (UE5, Unity, Godot) do **not** ship a built-in utility/distribution graph solver — every city builder, factory game, and survival game ends up writing the same error-prone connected-components & flow graph from scratch.

**Generic Design (`NoxCore/src/NoxCore/Simulation/DistributionGraph.{h,cpp}`):**
- **Purely Topological (No Domain Assumptions):**
  - Flat SoA graph of `NodeId` and `LinkId` (with optional `LinkCapacity`, `LinkActive` switch state, and `NodeRole`: `Producer`, `Consumer`, `Storage`, `Relay`).
  - **Automatic Island Maintenance:** When nodes/links are added, removed, or toggled, connected components (`IslandId`) split and merge incrementally (dirty-island rebuild only on changed components, never the whole graph).
- **Two Built-In Generic Solvers (Opt-In per Graph):**
  1. **Aggregate Pool Solver (O(N) per island):** Sums total supply, demand, and storage buffer across each connected island and computes a `SatisfactionRatio` (`0..1`) + buffer charge/discharge delta. Ideal for power grids, oxygen/life-support, shared resource pools.
  2. **Edge-Capacity / Pressure Propagation Solver (Iterative / Min-Cut Flow):** Propagates scalar pressure/flow across links respecting `LinkCapacity` and directional valves. Ideal for fluid/gas networks, heat transfer, or signal propagation.
- **Events:** `OnIslandMerged`, `OnIslandSplit`, `OnNodeSatisfactionChanged` exposed to C++ and C#.

---

### GS7 — Runtime Undo/Redo Transactions, Sub-Graph Blueprints & World Overlays

**What Noxiouse Already Has:**
- Editor Undo/Redo (`F12`), Prefabs (`Prefab_Architecture_Plan_2026.md`), `SaveGame` JSON slots (`N4`), and `DebugDraw` lines/shapes.

**Generic Runtime Extensions Needed:**
- **Runtime `CommandHistory` / `Transaction`:**
  - Lightweight, script-accessible command stack (`ICommand { Execute(); Undo(); }`) with grouping (`BeginTransaction` / `EndTransaction`) so **shipped games** can support in-game Ctrl+Z / Ctrl+Y, ghost build queues, and networked command dispatch.
- **Runtime Sub-Graph / Blueprint Snapshots:**
  - Serialize an arbitrary set of entities + their relative transforms + internal ID remapping (e.g. socket links, spline graph edges) into a compact zstd-compressed binary/base64 payload that can be stamped back at any world transform + rotation.
- **Runtime World-Space Overlay Layer (`OverlayPass`):**
  - Toggleable runtime visualization layers (grid lines, radius rings, connection arcs, chunk-field heatmaps, directional flow chevrons, and orthographic map-view camera render) that work in **both** `NoxEditor` and `NoxRuntime` (unlike editor-only gizmos).

---

### GS8 — Custom Project Editor UI (`NoxUI` C# Bindings) & Optional Native `INoxPlugin` ABI

How a project builds **its own** editor inspectors, tools, and high-throughput native kernels without touching `NoxCore` or `NoxEditor`:

1. **C# `NoxUI` Editor Extensions (`Assets/Scripts/Editor/` — Primary Path):**
   - `[CustomInspector(typeof(MyComponent))]` — lets a project override or augment how a specific component or `DataAsset` is drawn in `NoxEditor`'s Inspector using `NoxUI` C# bindings (matching Unity's `CustomEditor` / Godot's `EditorInspectorPlugin`, with zero C++ rebuilds).
   - `[EditorTool("My Tool")]` — lets a project add a custom viewport tool, gizmo drawer, or dockable panel (e.g. a factory throughput calculator or RPG dialogue editor) that only appears when that project is open, and is excluded from `GamePackager` builds.
   - `OverlayProvider` — lets a project draw custom world-space overlays (lines, icons, heatmaps) in game or editor viewports.
2. **Native Project Plugin ABI (`INoxPlugin` — Optional Escape Hatch):**
   - A minimal C-ABI entry point (`NoxPluginRegister(const NoxEngineAPI*)` / `NoxPluginShutdown()`) loaded from `<Project>/Plugins/` for projects that later need custom native C++ SIMD simulation kernels without forking `NoxCore`.

---

## 4. Phased Rollout

Each phase is independent and opt-in; build only what you need when you need it:

| Phase | System | Dependencies | Value Unlocked |
|---|---|---|---|
| **GS0** | **Project Extensibility Hooks** (`.nproj` module list, `ISimulationSystem` hook, `Editor/` script split) | Existing `Scripting` + `Project` | Clean boundary before adding any game-specific code |
| **GS1** | **`SimScheduler`** (IEEE-754 fixed timestep, `TickIndex`, `TimeScale`, sleep/wake buckets) | `NoxTasks`, `GS0` | Deterministic-rate simulation & scalable ticking for all genres |
| **GS2** | **`GameplayTag` + `DataAsset` / `DataRegistry` + Layered VFS (`Base → DLC → Mods`)** | `Reflection`, `Asset` | Data-driven items, recipes, units, abilities, moddable registries |
| **GS3** | **`PlacementGridComponent` + `SnapSocket`** (2D/3D occupancy, default world grid, typed sockets, drag-placement) | `GS2` (tags) | Snapping & modular building on static terrain or moving platforms |
| **GS4** | **`InstancedMeshPool`** (no-entity GPU transform/custom-data batches) -- **built 2026-12-24 as `InstanceBatches` / C# `InstanceBatch`** (no custom data yet) | `GpuScene`, `Renderer` | 50k–200k+ dynamic objects at 60 FPS (measured: 200k at 35 FPS with ray tracing) |
| **GS5** | **`SpatialHashGrid` + `ChunkField`** (non-physics queries + scalar/diffusion maps) | `FastNoise2` (optional) | Coverage zones, influence/resource/heat maps, fast AI/logistics queries |
| **GS6** | **`DistributionGraph`** (dynamic islands, supply/demand pool + capacity flow solver) | `GS1` (optional) | Power, fluids, heat, oxygen, and signal networks in one generic solver |
| **GS7** | **Runtime `CommandHistory`, Blueprint Snapshots & `OverlayPass`** | `GS3` (optional), `zstd` | In-game Undo/Redo, copy/paste blueprints, tactical overlays & map view |
| **GS8** | **Custom Project Editor UI (C# `NoxUI` `[CustomInspector]`, `[EditorTool]`) & `INoxPlugin` C ABI** | `GS0`, `NoxUI` | Per-project custom inspectors, viewport tools, and optional native C++ plugins |

---

## 5. Locked Design Decisions (2026-12-15)

1. **`PlacementGrid` Ownership (`GS3`):** **Component-owned `PlacementGridComponent`** with a default world grid helper (`Scene::GetOrCreateDefaultPlacementGrid()`). Grids live in entity local space so a scene can host both a static world grid and independent grids on moving/rotating platforms, ships, or vehicles.
2. **Determinism Level for `SimScheduler` (`GS1`):** **Standard IEEE-754 fixed-timestep + server-authoritative `NoxNet`** (matching Unreal/Satisfactory and staying consistent with Jolt Physics and .NET/C#). Avoids fixed-point lockstep complexity while keeping exact tick-based throughput math independent of render FPS.
3. **Custom Editor UI Language (`GS8`):** **C# `NoxUI` bindings first** (`[CustomInspector]`, `[EditorTool]` inside `Assets/Scripts/Editor/`, zero C++ rebuilds for game projects, auto-stripped by `GamePackager`), with a native C++ **`INoxPlugin` C ABI** later as an opt-in high-throughput escape hatch.
4. **Modding / Layered VFS (`GS2`):** **Folded into `GS2`** as a load-order mount stack (`Base → DLC → Mods`) inside `DataRegistry`, supporting asset additions, ID replacements, and partial field patch overlays from day one.
