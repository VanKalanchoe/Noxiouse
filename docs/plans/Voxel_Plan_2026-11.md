# Voxels -- Plan (2026-11)

Status: **VX0 built and user-tested (2026-11-27): `.vox` models import as meshes** (§4; room, cars and the knight look right); VX1
onward planned. 2026-11-28: binary greedy meshing v2 chosen for world chunks (collision; the block preset's mesh candidate).
**VX1 built (2026-11-28, offline only -- NoxToolsTest, 16 checks): the voxel world's CPU side** (§5 Built); chunk size decided: 64^3,
binary greedy meshing on 32^3 parts. **VX2 part 1 built (2026-11-28, not yet run on a GPU): the Voxel World component, the GPU layout
and both primary-visibility candidates into the visibility buffer** (§5 Built VX2); measured by the user on Vulkan and D3D12 -- a tie at this
world size, the choice moves to VX5 / VX6 worlds. **VX2 part 2 built (2026-11-28, not yet run on a GPU): Chunk Meshes from binary
greedy meshing**, the block preset's candidate (§5 Built VX2 part 2). **VX3 built and user-tested (2026-12-03): the voxel world in every pass**
(shadows, probes, picking, views, dark caves). **VX4 built and user-tested (2026-12-03: falling boxes in Simulate, the UAL1
character walking on the terrain): collision and footsteps** (VX4 status after the VX3 notes). **VX5 part 1 built (2026-12-03, user-tested the same
day): digging and building from scripts in Play; part 2 built (2026-12-03, tested offline, not yet run in the editor): the editor's
Voxel Brush and edit logs saved with the scene; part 3 built (2026-12-03, tested offline): edits in multiplayer** (VX5 status after the
VX4 status). Backlog item **VX** (`Backlog_2026.md`).
**The land itself comes from a World Generator asset since 2026-12-23** (biomes, rivers, scattered models, landmarks, ores): `Voxel_World_Generator_Plan_2026-12.md`.

Goal: tiny voxels (10 cm by default) in Noxiouse, two ways at once:

- **Voxel meshes** -- MagicaVoxel models (`.vox`) imported as ordinary meshes: props, furniture, a workbench, decorative buildings.
  Static as wholes (placed, moved, removed), drawn by everything the renderer already has (visibility buffer, meshlets, LOD, RT, GI).
  Nivalis (ION LANDS, Unity) works this way: MagicaVoxel art turned into meshes, no voxel engine.
- **The voxel world** -- a sparse **brick map** for what the player digs, builds, destroys and what is generated without end (terrain,
  caves, player-built houses): drawn by a voxel pass that steps through the voxels in the pixel shader (DDA, Teardown's way) and feeds
  the same G-buffer, depth and motion vectors as meshes, so lighting, shadows, GI, TAA / DLSS, NRD, fog, post effects and later ray
  tracing apply unchanged.

The rule for content: **should the player dig, break or build it voxel by voxel?** Yes: the brick map. No: a voxel mesh. Both write the
same depth buffer and G-buffer and mix freely (a character in voxel terrain, a meshed workbench on a voxel floor).

Order (the user's decision): **raster first, at 10 cm, starting with loading a `.vox` model**; ray tracing after the raster preset works.

**Opt-in, nothing changes for other projects:** the voxel system runs only in a scene that has a voxel world (a `VoxelWorld`
component). Without one no voxel pass is recorded, no brick pool is allocated and no generation thread starts -- a realistic project
(Cyberpunk-like: meshes, materials, RT / GI) renders exactly as today, and both kinds of project live side by side. Voxel meshes from
`.vox` are ordinary meshes and need nothing either. The renderer changes are additions (a voxel pass, its use in the shadow / probe /
view passes, later AABBs in NoxRHI's BLAS and a brick-hit function in the ray-query code) that do nothing when a scene has no voxels.

---

## 1. Decisions

| Topic | Decision | Why |
|---|---|---|
| Voxel size | **A project setting, 5 cm to 1 m; 10 cm the default** (later per-object grids at 2.5-5 cm for props and debris, VX8). At **50 cm - 1 m** (Minecraft / Hytale-style blocks) the same brick map and voxel pass apply, and a material may have **block textures** (top / side / bottom, sampled at the hit point inside the voxel face) instead of one colour; chunk size is tuned with it (§9) | 10 cm: the proven tiny-voxel size (Teardown). At 2560x1440 / 90 degrees a pixel covers ~8 mm at 10 m and ~8 cm at 100 m: smaller voxels turn sub-pixel at play distances and cost memory (4x per halving: surfaces scale with area) for nothing visible |
| World structure | Chunks of **64^3 voxels (6.4 m)**, each 8x8x8 **bricks of 8^3** | Brick = 512 voxels: 512 bytes at one palette index each in main memory; on the GPU a 64-byte occupancy mask and 0 to 4 bits (rarely 8 or 16) per solid voxel (2026-12-24); a chunk is the unit of generation, streaming, saving and collision |
| Voxel value | 1 byte: index into the chunk's palette (0 = air), up to 255 materials per chunk; a chunk needing more (edits, a colourful stamped `.vox`) first compacts its palette (unused entries dropped), then switches to 2-byte indices for that chunk only | Minecraft's sections store a palette + indices the same way (`PalettedContainer`, which also widens its indices); compresses very well |
| Vertical extent and column summaries | The world is endless horizontally and **-512 m to +512 m** vertically (project setting); per 64 x 64 voxel column a **summary**: lowest / highest surface voxel and the sky-visibility height | Chunks fully above or below the surface skip generation, sky visibility (below) is a lookup, far LOD starts from the column; cheap to keep up to date on edits |
| **Underground darkness in the raster preset** | **Sky visibility per voxel brick** (Minecraft's sky light, coarse): flood-filled from the open sky through air, updated around edits on worker threads, sampled by the voxel pass and multiplied into the ambient / irradiance-volume light of voxel and mesh pixels in voxel worlds; block lights (torches) are ordinary point lights | The irradiance volume and probes were captured before the player dug: without it a fresh cave is lit like the outdoors. In the RT preset GI darkens caves itself; sky visibility then only guards probe-lit passes |
| Rendering of the world | **Two candidates prototyped in VX2, the faster at 1440p kept:** (a) raster the boxes of the visible non-empty bricks (two-phase occlusion culling as the meshlets), DDA inside the brick in the pixel shader, conservative depth (`SV_DepthLessEqual` with reverse-Z -- the voxel lies behind the box face, so its depth is smaller; written `SV_DepthGreaterEqual` here before VX2); (b) one compute primary ray per pixel through chunk -> brick -> voxel, stopping at the first hit, depth-tested against the meshes. Both output `GBufferOutput` | Cost per pixel, not per voxel; edits only write bytes (no remesh); LOD from brick mips; the G-buffer keeps every later pass unchanged. (a) can overdraw at grazing angles (a pixel stepping through several mostly empty boxes, each discarded); (b) has no overdraw but no hardware depth rejection -- measure, do not guess |
| Rendering of `.vox` props | Meshes: visible faces merged (greedy, per palette entry) into a `StaticMesh`; colours and materials from palette textures | Static art needs no voxel pass; the mesh path already has everything |
| Collision of the world | **Binary greedy meshing (v2)** per chunk -- solid columns as 64-bit masks, face culling and merging with bit operations (cgerikj's algorithm, MIT, written here) -- made **watertight** (a vertex inserted wherever a neighbouring rectangle's corner lies on an edge: no T-junction gaps), Jolt `MeshShape`, rebuilt off the main thread after every edit | Rebuilt after each dig or build, so meshing speed is the budget: the bitwise mesher meshes a chunk in microseconds where a cell-by-cell greedy mesher takes milliseconds. T-junction gaps catch characters and leak rays. A custom Jolt voxel shape only if destruction at scale needs it (VX8) |
| **Block-style worlds (50 cm - 1 m)** | The same brick map, generator, edits and collision; for drawing, a **third candidate measured in VX2 for the block preset: chunk meshes** from the same binary greedy mesher (merged only across faces of one block type and light level; block textures tiled over a merged face from a texture array), drawn as ordinary meshes | At block size a chunk's mesh is small (Minecraft, Hytale, Vintage Story mesh their chunks), and meshes get everything the renderer has -- visibility buffer, meshlets, shadow maps, and triangle BLASes for ray tracing without VX7's AABB work. At 10 cm with per-voxel colours meshing stays out (triangle counts explode); the tiny-voxel preset keeps the DDA pass |
| Edits | **Brush operations** (shape, size, add / subtract / paint / smooth, noise on the edge), applied by the authority, sent over the network as operations; **evaluated in integer voxel coordinates** (shape tests in integers / fixed point, edge noise from strict-FP FastNoise2) so the client's prediction and the server give the same voxels; after an edit the touched bricks' hash is compared and the server sends those bricks on a mismatch; a chunk's edit log is **compacted** into its changed bricks once it grows larger than them | Fun and fast to dig (§2), small to send, the same result everywhere |
| Generator versions | A world stores the generator asset's **version and hash**; an edited generator never changes existing worlds silently (they keep generating with the version they were made with, or an explicit Regenerate migrates them) | Edits are stored relative to the generated terrain: a changed generator would leave them floating or buried |
| Chunk and brick index | **ankerl::unordered_dense** maps (chunk position packed into 64 bits -> chunk; dirty sets), from the first line of code | Millions of lookups per second in generation, edits, streaming and meshing; far faster than `std::unordered_map`; no rework later |
| World generation in multiplayer | **Every machine generates; the server sends only edits** -- FastNoise2 built with **`FASTNOISE2_STRICT_FP=ON`** (every SIMD level bit-identical, each CPU keeps its fastest level; §3a), a hash per generated chunk checked against the server's, a full chunk sent only on a mismatch or for chunks clients cannot generate | Sending every chunk costs megabytes per second per player at 10 cm (§3a); generating everywhere costs a little CPU |
| Ray tracing (later) | Bricks as **AABBs** in a BLAS per chunk; the shared ray-query code handles procedural candidates with the brick DDA; secondary rays trace coarser mips | Every RT effect (shadows, AO, reflections, GI, DDGI, ReSTIR, path tracer) then sees voxels without per-pass rewrites. NoxRHI's BLAS takes triangles only today (`NriAccelerationStructureTrianglesDesc`): it needs AABB geometry (Vulkan `VK_GEOMETRY_TYPE_AABBS_KHR`, D3D12 procedural primitive AABBs) |
| Targets | Raster preset **120 fps**, RT preset **90 fps** at 1440p on the user's GPU | Estimates from how such engines work, to be measured from VX2 on (§8) |

What is **not** planned: NanoVDB / OpenVDB as the runtime world (read-only, or CPU-heavy: kept for import and smoke), meshing the world
for rendering (triangle counts explode at 10 cm with per-voxel colours; every edit a remesh and a BLAS rebuild), a third-party voxel
engine (none fits: PolyVox unmaintained, Voxel Plugin Unreal-only, GVDB CUDA-only).

## 2. Digging and building (gameplay defaults)

Neither 1 m (it throws the detail away) nor single voxels (1 m^3 = 1,000 voxels: a chore). **Tools carve shapes; the voxel size gives
the detail of the result, the tool gives the speed** (Teardown, Enshrouded, Deep Rock Galactic, Astroneer, each their own way).

| Tool | Default | Notes |
|---|---|---|
| Hand tool (shovel / pickaxe) | Removes a lumpy blob of **30-50 cm** per hit | Edge roughened with noise: holes look dug, not like perfect spheres; per-material hardness scales the size or the hits |
| Fine tool (chisel) | **10-20 cm** | Detail work: a doorway, a window, a carved sign |
| Continuous tool (drill, terrain sculptor) | A cylinder / sphere while held | Tunnels, levelling ground |
| Explosives | **1-3 m** | Debris VFX in the removed voxels' colours |
| Building | Shapes on the **10 cm grid**: size selector 10 / 50 / 100 cm, cube / slope / cylinder / sphere, fill and paint | Snapping to the grid and to existing faces |

Removed voxels count per material; the inventory shows friendly units (1 unit = 0.1 m^3 = 100 voxels). Later (VX8): loose parts that
lost their connection fall as physics bodies (Teardown).

The engine side is the same for every tool: a **brush** = shape (sphere, box, cylinder, capsule, mesh SDF) + transform + size +
operation (subtract, add with a palette index, paint, smooth) + edge noise (seed, amplitude). Games define tools as brush presets
(script API); the editor uses the same brushes for level design.

## 3. Libraries

| Library | License | Use |
|---|---|---|
| **FastNoise2** | MIT | World generation on the CPU: SIMD node trees filled into whole 3D grids (`GenUniformGrid3D`), designed in its NoiseTool and stored as the encoded tree string in a generator asset. Built with `FASTNOISE2_STRICT_FP=ON` (§3a) |
| **zstd** (LZ4 if load speed wins) | BSD | Chunks on disk, streamed cells, saved edit deltas (palette-indexed bricks compress well) |
| ankerl **unordered_dense** | MIT | The CPU chunk / brick index and dirty sets (position packed into 64 bits -> slot), used from the start |

Added as submodules for VX1 (2026-11-28; nothing downloaded at configure time): FastNoise2 (pinned to the commit §3a measured) with its
**FastSIMD** (CPM's `CPM_FastSIMD_SOURCE` points at `NoxCore/vendors/FastSIMD`), zstd 1.5.7 (static, no programs), unordered_dense 5.3.3.

Already in the engine: **OffsetAllocator** (the GPU brick pool), **Jolt** (collision), **meshoptimizer** (simplifying collision /
prop meshes), **tinygltf** + editor **OpenVDB** (glTF -> voxels, VX9), **xxhash** (content hashes), **NoxTasks / taskflow**
(generation, meshing, compression in parallel), **Tracy**. Written here (the user's decision): the **`.vox` reader** (not ogt_vox),
the brick map, the DDA shaders, the meshers: plain greedy for `.vox` props at import (VX0, built) and **binary greedy meshing v2** for
world chunks (VX4; cgerikj/binary-greedy-meshing's algorithm, MIT, reimplemented on the chunk format).

## 3a. Determinism and what multiplayer sends (measured 2026-11-26)

**FastNoise2 across instruction sets** (FastNoise2 c35d604, GCC, a CPU with AVX-512; Simplex, SuperSimplex, Perlin, Value, Cellular,
5-6 octave FBm and Ridged, domain-warped FBm; 64^3 grids at the origin, at 640 voxels and at one million voxels out, compared bit for
bit): **SSE2 and SSE4.1 give identical output; AVX2 and AVX-512 differ from them in almost every sample** (by 1e-7 to 1e-4, fused
multiply-add rounding; Cellular differs between AVX2 and AVX-512 too). FastNoise2 picks the best level of the CPU at run time, so by
default two players' machines generate slightly different worlds: a voxel whose density lies within 1e-4 of the surface threshold can
be solid on one and air on the other (FastNoise2's FAQ says the same). Its two remedies, measured:

| One 64^3 chunk, domain-warped 5-octave simplex FBm, one core | SSE2 | SSE4.1 | AVX2 | AVX-512 | Identical across levels |
|---|---|---|---|---|---|
| Default build | 17.2 ms | 13.1 ms | 7.4 ms | 3.9 ms | No (AVX2 / AVX-512 differ) |
| Default build, every node capped at SSE4.1 | -- | 13.1 ms | (13.1) | (13.1) | Yes |
| **`FASTNOISE2_STRICT_FP=ON`** | 16.9 ms | 14.5 ms | **8.1 ms** | **5.5 ms** | **Yes: all eight trees, all three offsets** |

**Chosen: `FASTNOISE2_STRICT_FP=ON`** -- every CPU keeps its fastest level and the output is bit-identical anyway; it costs ~9 %
on AVX2 and ~40 % on AVX-512 against the default build, and is still 1.6x (AVX2) to 2.4x (AVX-512) faster than capping at SSE4.1.
About 1,000 chunks a second on 8 AVX2 threads; chunks fully above or below the surface skip most of it. Still to verify (VX1 test):
the same chunk hashes on a Windows MSVC build and a Linux GCC / Clang build (no `-ffast-math` / `/fp:fast` around the generator),
and on ARM (NEON) -- a machine whose hash differs takes chunks from the server.

**What Minecraft sends:** the server generates (single player runs an integrated server too) and sends whole chunks -- each 16^3
section as a block palette + bit-packed indices, plus heightmaps, block entities and light, zlib-compressed above a size threshold;
afterwards only block changes. Clients never generate terrain. Hytale's internals are not documented publicly; it is
server-authoritative with chunks streamed by the server in the same family. At 1 m blocks this is cheap. **At 10 cm it is not:** a
64^3 chunk is 262 KB raw, roughly 2-20 KB after palette packing and zstd; a player running at 10 m/s with a 256 m view distance meets
on the order of hundreds of new near-surface chunks a second -- megabytes per second per player before LOD.

**The plan's model:** the world is the seed + the generator asset + the edits. Every machine generates chunks itself (strict-FP
FastNoise2); the server is authoritative for edits, which travel as brush operations (§2) and are kept per chunk as an edit log / brick
deltas (also what a save game and a late joiner receive); after generating a chunk a client compares its hash (xxhash of the
generated bricks) with the server's and asks for the chunk when they differ (an ARM client, a driver or compiler surprise) -- the
server then sends it compressed. Far chunks can come at a coarser LOD when they must be sent. Late joiners get the edit logs of the
chunks around them, not the chunks.

## 3b. Cheating: a public and a secret layer

Whatever a client generates, a hacked client can draw (X-ray, ESP): with client-side generation it would know every ore, cave and
hidden room, and seed crackers recover a world's seed from terrain a player has seen, so a secret seed protects nothing. (Server-sent
chunks have the same problem: Minecraft servers answer it with anti-xray, e.g. Paper's, replacing hidden ores with stone until they
are exposed -- impossible for content clients generate themselves.) The game state itself stays safe as long as the server is
authoritative: movement is checked against the server's own world (NoxNet: server authority, prediction, reconciliation), edits are
brush operations the server validates (tool, reach, rate, cost) and resources are counted from the voxels the server removed; the
chunk hash is a consistency check, never trusted; other players behind walls are held back by NoxNet's relevancy.

**Two layers in the generator asset:**

- **Public layer** (every machine): terrain shape, surface and bulk materials (rock, dirt, sand) -- the megabytes not worth sending;
  seeing it through walls gives nothing. Its hash is the chunk hash (§3a).
- **Secret layer** (server only): ores and valuable materials, loot, hidden caves and rooms, buried structures. The client holds the
  public layer there (secret caves are solid rock to it, so no hole, light or sound gives them away); the server sends **overrides**
  (voxel index replacements, air included) for secret voxels that are **exposed** (a neighbour turned to air) and **within reach**.

| Concern | Handling |
|---|---|
| Delay on reveal (one round trip, 50-150 ms: ore popping in late) | The server reveals ahead: secret voxels within ~1-2 m of exposed surfaces near the player -- digging feels instant, and that thin shell is all an X-ray shows (Paper's anti-xray reveals a radius the same way) |
| Exposed ore across a big cave | Exposed secret voxels revealed only within ~32-64 m of the player (a small pop when coming closer) |
| Ores following public clues (depth, rock type) | Player knowledge, not a hack: only exact positions are hidden |
| Server bookkeeping | Per player, the set of secret bricks already sent (unordered_dense); edit logs and saves cover both layers |
| Single player / co-op | The local authority reveals at once: no delay, no cost |
| Server setting **Hide underground content** | On by default in multiplayer; off (a friends' server): everything generated publicly, nothing delayed |

The voxel data, rendering and physics do not change: a client brick is the public voxels plus the overrides it received.

## 4. `.vox` voxel meshes (VX0)

- **Reader** (`NoxCore/src/NoxCore/Voxel/VoxReader.*`): RIFF-style chunks -- `MAIN`, `PACK`, `SIZE` + `XYZI` (models), `RGBA`
  (palette; the default palette when absent), `MATL` (`_type` diffuse / metal / glass / emit / blend, `_rough`, `_metal`, `_ior`,
  `_emit`, `_flux`, `_trans`), scene graph `nTRN` (translation, rotation as the packed byte, frames), `nGRP`, `nSHP`, `LAYR`
  (hidden layers skipped); unknown chunks skipped; every size checked against the file (a broken file is an error, never a crash).
- **Import** (Content Browser drop / Import, like models): one `StaticMesh` per model -- visible faces only, greedy-merged per palette
  entry, scaled by the project's voxel size (default 10 cm); a multi-model scene becomes a **prefab** with the scene graph's
  transforms. Pivot: the model's centre or its bottom centre (import option).
- **Materials:** one `.nmat` per model with **palette textures** (256 x 1: base colour; a second for roughness / metallic / emission
  strength from `MATL`); each face's UVs point at its palette texel (point sampling). Glass entries (`_type glass`) a submesh with a
  transmission material. Emissive entries feed emission (and so the emissive light grid / GI).
- **LOD:** by **downsampling the voxels** (2x and 4x coarser models, each meshed the same way), not by triangle simplification, which
  melts the blocky look.
- **Done when:** the user's MagicaVoxel models import, place and render in raster and RT presets; a `.vox` with several models
  becomes a prefab with the right transforms.

**As built (VX0, 2026-11-26):**

- Reader `NoxCore/src/NoxCore/Voxel/VoxReader.*` (all chunks above plus 0.98 `MATT`; models up to 1024 per axis; an animated shape's
  frame 0; files without a scene graph place their first model -- the others are animation frames), mesher `VoxMesher.*` (greedy per
  palette entry and plane, the glass rule: a face towards an empty cell, or from an opaque voxel towards a transparent one), importer
  `NoxCore/src/NoxCore/Asset/VoxImporter.*`: a `.vox` is a `MeshSource` cooked by `MeshImporter::CookMesh` / `CookSplitMeshes`,
  which take the glTF parser's output from it -- so hashing, hot reload, cluster LOD and packaging are the glTF path's.
- **Multi-model scenes: Combine / Do Not Combine instead of a prefab** -- the glTF import's own choice (one mesh placed as in
  MagicaVoxel, or a mesh per model with its file layout); a root node moves the scene's pivot to the origin.
- **Pivot** option Bottom Center (default) / Center / File Origin; **Merge Faces** option; **Voxel Size** per import (`ImportScale` =
  world units per voxel, default 10 cm) until the project setting exists (VX1).
- **Palette textures** 256 x 1, one mip, uncompressed (Color sRGB; Surface R transparency / G roughness / B metallic; Emissive sRGB
  colour x strength / the brightest's, strength `_emit` x 2^(`_flux` + 1) x Emission Scale), rewritten only when changed; materials `_Palette` /
  `_PaletteGlass` written once (factors 1; glass Transmission 1 x the surface R, mean IOR) except Emissive / Emissive Strength (each cook). Glass, blend, media and cloud entries go to the glass submesh.
- **LOD: the engine's cluster LOD DAG, not voxel downsampling (yet)** -- it protects UV seams (= colour borders) and hard normal edges and
  has no sloppy fallback, so flat areas of one colour simplify losslessly; voxel downsampling waits until the cluster LOD is seen to
  melt the look.
- Found on the way and fixed: `ReimportAsset` deleted a `.ntex` that is its own source (palette textures, generated textures); importing
  a model again through the dialog made a second registry entry and kept the old cook (now the same asset is cooked again with the new
  settings, glTF too); importing a `.vox` from outside the project copied its whole folder (now only the file); NoxToolsTest's
  `fresnel` declared twice (did not compile).
- **After the user's first test (2026-11-26):** dragging a `.vox` onto the Content Browser did nothing -- a file dropped from the
  system (and one picked in the file dialog) arrives between frames, when no NoxUI context is current, and the import dialog returned
  silently (glTF drops too, since the NoxUI editor). It now opens in the UI layer's context, as the editor's other event dialogs.
- **Second test:** the knight's folder moved into `Models/` in Explorer kept its material and textures but lost its mesh (not listed):
  the move detection (`ScanAndRegisterNewAssets`, the Content Browser's Refresh) adopted only self-contained files. It now adopts a
  moved cooked mesh too and moves its source (`.vox` / `.gltf`) and material base path by the same step -- glTF model folders too.
- **Third test:** palette edits did not show (the user had saved over another copy, but two real gaps were behind it as well): the
  palette textures were renamed over, which the watcher reports as the `.tmp` only -- now written in place; and `ReimportAsset`
  swapped a texture without telling the renderer, whose slot cache kept the old image -- now swapped as the streamer swaps one.
  Emission was weak (room.vox lamps 4): now `_emit` x 2^(`_flux` + 1) (the Blender MagicaVoxel add-on's mapping; 8 for those lamps)
  x a new **Emission Scale** import option; the materials' Emissive / Emissive Strength follow the palette on every cook (0 without
  Emit entries, so meshes without lamps are no emissive lights). The black path tracer is not explained by the import (the emissive
  sampling is guarded against zero-power instances) -- isolation asked of the user.
- Tests: `Tests/VoxTests.inl` (NoxToolsTest, 31 checks, also compiled standalone with ASan / UBSan here); the 44 files of
  github.com/ephtracy/voxel-model and the 15 sample files of MagicaVoxel 0.99.7 read and meshed with closed surfaces. Not run here:
  the cook inside the engine, the editor dialog, rendering (no GPU in the cloud container) -- the user's test.

## 5. The brick map (VX1-VX2)

**CPU side** (`NoxCore/src/NoxCore/Voxel/`):

- `VoxelChunk`: 64^3, an array of 512 brick slots (empty / uniform with one index / full brick of 512 bytes), the chunk palette
  (index -> material entry), a revision. Encoded for disk: brick masks + palette indices bit-packed to the palette's size, then zstd.
- `VoxelWorld` (a scene component / world-level system): the chunk map (unordered_dense), generation requests, edit application,
  dirty tracking, saving; world partition cells own the chunks inside them.
- `VoxelGenerator` asset: FastNoise2 trees (encoded strings) in two layers (§3b) -- **public** (shape, surface material by height /
  slope, bulk materials) and **secret** (ores, loot, hidden caves and rooms, buried structures; server only in multiplayer) --
  evaluated per chunk on NoxTasks; deterministic from the world seed.
- Palette: a project-wide **voxel material table** (name, base colour or block textures, roughness, metallic, emission, hardness,
  footstep surface, physical material); chunk palettes index into it. Stamping a `.vox` into the world maps each of its palette
  entries to the nearest material of the table, or adds entries (an import option).

**GPU side** (`Renderer`, pass in `Passes/VoxelPasses.cpp`, shader `Voxel.slang`):

- **Brick pool:** one large buffer of 512-byte bricks + occupancy masks, sub-allocated with OffsetAllocator; an upload budget per
  frame (MB), uploads from the dirty list.
- **Chunk table:** per resident chunk its origin, LOD, 512 brick pointers (pool offset or uniform value), palette offset.
- **Brick list (candidate a):** per frame, a compute pass culls the resident non-empty bricks that have at least one exposed face
  against the frustum and the Hi-Z in two phases (last frame's visible bricks first, then the rest against the new Hi-Z, as the
  meshlets are culled: nothing pops) and writes an indirect draw of their boxes (front to back by chunk).
- **Primary rays (candidate b):** a compute pass, one ray per pixel from the camera through the chunk table, the brick pointers and the
  occupancy masks (empty bricks and chunks skipped whole), depth-tested against the meshes' depth, writing the same outputs.
- **Voxel G-buffer pass:** draws the brick boxes (back faces culled; the camera inside a brick handled by drawing that brick's box
  inside out), the pixel shader starts the ray at the box entry point (or the camera) and steps the 8^3 voxels with a DDA using the
  occupancy mask (64-bit words: whole rows skipped), at the first solid voxel writes `GBufferOutput` (base colour, roughness, metallic,
  emission from the material table; the hit face's normal; entity ID for picking: the world's entity; motion vectors from the camera
  for the static world) and conservative depth; misses `discard`. It runs with the visibility buffer's depth so meshes and voxels
  occlude each other (order: meshes' visibility buffer + resolve, then voxels depth-tested against them, or the reverse -- measured).
- **Ambient occlusion per voxel** (optional, cheap and very "voxel"): corner AO from the neighbours, as Minecraft-style games do, on top
  of the renderer's AO.

**Built (VX2 part 1, 2026-11-28; offline checks only -- the passes have not run on a GPU yet):**

- **Into the visibility buffer, not a G-buffer pass of their own** (the decision made while building): voxel pixels are written into the
  meshes' visibility buffer and depth (`.x` = `VOXEL_VISIBILITY_TAG` | chunk slot, `.y` = voxel index in the chunk | entered face << 18),
  and the G-buffer resolve shades them (`GBufferMaterial.slang` `evaluateVoxelGBuffer`: palette -> material table, the face's normal,
  position from depth, camera motion, the component's entity id). The hardware depth test orders meshes and voxels both ways, the depth
  pyramid holds the voxels (the meshes' phase 2 and next frame's phase 1 cull behind terrain), and nothing after the resolve changes --
  §9's "mesh first or voxels first" is answered by drawing both into the same targets. The resolve reads one voxel per pixel (no second
  walk).
- **Layout** (`Voxel/VoxelGpuData.*`, `shaderIO.h` `GpuVoxelWorld`): per chunk slot a record and 512 brick entries (empty / uniform with
  the material id / full with a pool offset); the pool: 16 occupancy words, a header, the brick's own palette, an entry per solid voxel; palettes; materials; a
  dense chunk grid for the compute rays; the surface list (non-empty bricks not enclosed by six solid neighbours). Chunks fill a prefix of
  every buffer in slot order (nearest the origin first), uploaded a few per frame within a budget (32 MB by default); one GPU world per
  scene, sized for it (no allocator until edits and streaming need one: VX5 / VX6).
- **Candidate (a) Brick Boxes** (`Voxel.slang`): culling in the meshes' two phases (frustum + last frame's pyramid; the occluded against
  this frame's), a near list (bricks within the near plane's reach of the camera: all six faces, exact `SV_Depth`), a task / mesh shader
  emitting only camera-facing faces, the voxel walk from the box entry with `SV_DepthLessEqual`. **Candidate (b) Compute Rays**: chunk
  grid -> bricks -> voxels per pixel, stopping at the meshes' early depth, then a full-screen composite with the depth test. Both before
  the Hi-Z build. Switch: Renderer Settings > Voxel World > Voxel Primary Visibility; GPU times in Window > Render Graph.
- **Editor / scene:** `VoxelWorldComponent` (voxel size, seed, terrain, region radius, stamp model + position, on terrain), saved with the
  scene; `Voxel/VoxelSceneWorld.*` builds it on a worker thread (rebuild on change, old world drawn meanwhile, shared with Play).
- **Tests:** NoxToolsTest "voxel GPU layout + ray walk" (5 checks; the CPU copy of the walk against a plain walk: 3000 rays, 0 wrong for
  both candidates); shaders compile for SPIR-V (validated) and DXIL with the engine's flags.
- **Not in part 1:** the block preset's chunk meshes (part 2), per-voxel AO, block textures, the 1440p measurement and the choice.

**Built (VX2 part 2, 2026-11-28; offline checks only):** the third candidate, **Chunk Meshes**.

- **Binary greedy meshing** (`Voxel/VoxelChunkMesher.*`; cgerikj's algorithm written on the chunk format, 32^3 parts): x columns
  straight from the bricks' occupancy masks plus the neighbours' border layer, y / z columns by 64 x 64 bit-matrix transposes, faces
  by two shifts and an AND per column, faces of one direction, depth and material merged row by row with bit operations. Measured
  offline on the default terrain: **~90 µs a part** (gather 45, transposes 25, faces 18, greedy 3) -- the first version's per-voxel
  gather alone took 285 µs; a chunk ~1 ms on one thread, an edit rebuilds only its parts. Quads only merge across one material (the
  block look); T-junctions stay (VX4 splits them for watertight collision).
- **Drawn as meshes** (`Renderer/VoxelChunkMeshes.*`): worker threads mesh every part; one submesh per surface class (roughness,
  metallic, emission) with the base colour as vertex colour, one cluster level (no LOD yet); 48 parts a frame become memory
  StaticMeshes registered as the Voxel World entity's instances (`Scene::SyncGpuScene`, shared with Play). They get what every mesh
  has: culling, shadow maps, ray tracing, the path tracer, picking.
- **Watertight from the start** (the user's first run: holes everywhere -- the T-junction gaps): `VoxelCornerSet` holds every quad corner
  of all parts, `BuildPartMesh` splits each edge at the corners on it (a split quad becomes a fan around its centre; +34% triangles on
  the test terrain), and all parts share one position origin (the world origin) so shared vertices are bitwise equal on the GPU. The
  collision meshes of VX4 get the same watertight triangles. (VX6's endless world will need anchors per tile: seams there.)
  The second run's larger holes were another mistake: the parts were registered with only their first submesh (MeshComponent's default
  SubmeshCount 1), so only the grass drew; now every submesh.
- **First three-way measurement (2026-11-28, Vulkan, render 1173 x 839, Measure All):**

  | Voxel size | Brick Boxes | Compute Rays | Chunk Meshes | Chunk mesh triangles |
  |---|---|---|---|---|
  | 10 cm (304 chunks) | 4.045 ms frame (0.498 voxel passes) | 4.238 ms (0.687) | 10.838 ms | 1.47 M |
  | 1 m (192 chunks, 10x wider region with whole caves) | 4.087 ms (0.332) | 4.120 ms (0.368) | 13.612 ms | 4.95 M |

  Not like for like yet: the chunk meshes' listed passes (visibility, culling, G-buffer) add only ~0.6 ms -- the rest of their 6.8 ms
  is in passes the other two do not run (they cast shadows and are in the ray tracing structures as meshes). The report now lists
  every pass whose time differs between the candidates; the next run tells where it goes before anything is changed. Also to look at
  then: 4.95 M triangles at 1 m -- the region's chunks reach 64 m down with the caves inside, and each edge split adds triangles (a
  split quad becomes a centre fan of as many triangles as its boundary points).
- **Second three-way measurement with the differences table (2026-11-29, Vulkan, camera ~46 m up):** the chunk meshes' extra GPU time
  is mostly the renderer's other features switching on because the scene now has meshes: RT Reflections + NRD Reflections instead of
  SSR (2.6 + 0.8 ms at 10 cm, 2.7 + 1.9 ms at 1 m -- a scene without meshes has no TLAS, so the hybrid renderer fell back to SSR), the
  Raster Probe Volume's captures (irradiance probe capture, culling, sun shadow: ~1.7 ms at 10 cm, ~5.9 ms at 1 m) and heavier deferred
  lighting / SSGI. The other two candidates get none of that yet (VX3 / VX7), so those passes are not the chunk meshes' drawing cost.
  Drawing alone (Visibility + Instance Culling + G-Buffer and Hi-Z over the brick boxes' own): **10 cm -- Brick Boxes 0.39 ms, Compute
  Rays 0.45 ms, Chunk Meshes ~0.75 ms; 1 m -- 0.58 / 0.74 / ~0.95 ms** (1.47 M and 4.95 M triangles; 3.2 triangles a quad at 1 m from
  the T-junction fans). Brick Boxes stay the cheapest way to find the voxels' pixels at both sizes; Chunk Meshes cost about twice that
  but bring shadows, ray tracing and probes now. All three stay switchable, Brick Boxes the default; the choice for the block preset
  waits for VX3 (the DDA candidates in shadows and probes, then like for like) and VX6 worlds.
- **Measure All** compares the three candidates by the GPU frame (the chunk meshes run in the mesh passes).
- **Tests:** NoxToolsTest "voxel binary greedy meshing": the quads of 464 parts, cut back into voxel faces, equal the plain answer (none
  missing, extra, doubled, wrong material, or facing in); 3.8x fewer quads than faces on 10 cm terrain with loose voxels; and the whole
  world mesh watertight (every directed edge matched by its reverse: 0 unmatched with the split, 47,732 without).
- **The user's first run (2026-11-28, Vulkan, default world: 304 chunks built in 224 ms):** both candidates draw the world. GPU times,
  Window > Render Graph: **Brick Boxes 0.55 ms** (culling 0.01 + bricks 0.53 + late culling 0.01 + late bricks 0.00) against **Compute
  Rays 1.01 ms** (rays 0.97 + composite 0.04) -- the brick boxes about twice as fast at this view. Still to measure before one is kept:
  2560 x 1440, a close view along the ground (the brick boxes' weak case: grazing angles, several boxes per pixel). Measuring is one click
  now: Renderer Settings > Voxel World > **Measure Both** (a report file, also on the clipboard).
- **Second measurement (2026-11-28, Measure Both, the same view on both APIs; render 1173 x 839 upscaled to 1759 x 1259, camera ~2.7 m
  up, 304 chunks, 32,889 brick boxes):**

  | API | Brick Boxes (voxel passes) | Compute Rays (voxel passes) | Faster |
  |---|---|---|---|
  | Vulkan | 0.469 ms (bricks 0.441) | 0.633 ms (rays 0.604) | Brick Boxes 1.35x |
  | D3D12 | 0.646 ms (bricks 0.598) | 0.524 ms (rays 0.495) | Compute Rays 1.23x |

  **Not decided yet, on purpose:** the winner flips with the API and both stay under 0.7 ms -- at this world size the choice does not
  matter for the frame (the 120 fps target is 8.3 ms). What tells them apart is still to come: Compute Rays pay for every empty voxel
  a ray crosses (an endless world looked at along the ground, VX6, before brick mips), Brick Boxes for every visible brick and their
  overdraw at grazing angles, and every edit has to update their surface list (VX5). Both stay switchable (Brick Boxes the default)
  and are measured again with VX5 / VX6 worlds; the one kept then is decided by those numbers. (Seen on the way, not voxel-specific:
  the whole D3D12 frame is ~44% slower than Vulkan here -- G-Buffer 0.226 vs 0.133 ms, Hi-Z Build 0.081 vs 0.032 ms.)

**Built (VX1, 2026-11-28; offline, NoxToolsTest):** `NoxCore/src/NoxCore/Voxel/` -- `VoxelTypes.h` (64^3 chunks of 8^3 bricks, 16-bit
material ids, 64-bit chunk keys, `MeshPartSize` 32), `VoxelChunk` (empty / uniform / full bricks; palette with compaction and the 2-byte
fallback; occupancy masks word z / bit y * 8 + x; XXH3 hashes over material ids per brick and chunk; encoded as brick kinds + palette +
bit-packed indices + zstd: a 10 cm terrain chunk ~15 KB, an empty one 33 bytes; `Decode` checks everything), `VoxelMaterialTable` (YAML
with fixed ids; colour, roughness, metallic, emission, hardness, footstep surface, block textures), `VoxelGenerator` (public: 2D height
tree, 3D cave tree below the surface, surface / subsurface / bulk by depth; secret: ore pockets in the bulk; metres as noise input;
settings with version + binary hash; `MakeDefaultTerrain`), `VoxelWorld` (unordered_dense chunk index, columns' heights shared,
`LoadRegion` on worker threads: 576 chunks = 51 x 51 m of 10 cm terrain in ~0.4 s, ~37 MB; vertical limits), `VoxelStamp` (a `.vox`
scene into the world, MagicaVoxel placement, materials added or nearest). Measured and fixed on the way: the default cave threshold
0.45 carved 20% of the underground (the cave noise measured over +-5 km), now 0.65 (~10%); depths in metres now round to voxels (3 m /
0.1 m is 29.99999 in floating point: a 29-voxel subsurface), heights still floor; FastSIMD builds SSE2 / SSE4.1 / AVX2 / AVX-512 on x86 --
no scalar -- and the four give bit-identical chunks (tested; §3a). A forced level the CPU lacks (AVX-512 on a Ryzen 5800X, the user's
first test run: illegal instruction) now makes the generator invalid instead of running -- FastSIMD only checks the CPU for its "Max"
level; the test skips such levels. Real files stamped exactly (every voxel its own cell): room.vox
82,536 voxels in 11 ms, monu1.vox 156,942 in 20 ms, cars, the knight. Generation runs on `std::thread` workers for now; VX6 moves it onto
the job system with streaming.

## 6. Raster preset coverage (VX3)

**Built (VX3 part 1, 2026-11-29; compiles, shaders checked for SPIR-V and DXIL, not yet run on a GPU): the sun's shadow.** Each sun cascade
culls the surface bricks (`Voxel.slang` `cullMain`, phase 2: the cascade's side planes, no occlusion, no near bricks), draws their sun-facing
faces into its map after the meshes and walks each brick along the light (`brickShadowFragMain`, `SV_DepthLessEqual`). The cascade cache
redraws when the voxel world changes or grows. While Brick Boxes / Compute Rays draw a world the sun uses the shadow maps even if set to Ray
Traced (those voxels reach the ray tracing structures in VX7); shadow maps run in a voxel-only scene too. User-tested on Vulkan and D3D12
(2026-11-29). **Part 1b, local lights' shadow atlas (built 2026-11-29, not yet run):** per shadowed light a voxel cull from its position
(`cullMain` with `useEye`, near list), the light's bricks drawn into each of its view tiles (shadow mode 2; near bricks all faces, exact
depth); local lights take shadow maps while such a world is drawn. The user's run: rect and spot light shadows flickered with Brick Boxes /
Compute Rays (not Chunk Meshes). First fix: the slope-scaled depth bias by hand in the voxel shadow shader (Slope Bias x texel x
tan(angle), at most 4 texels; the rasterizer's bias does not reach shader depth) -- kept, but the user's second video showed the flicker
unchanged. Frame analysis: the occluded patch toggled between fully shadowed and fully lit at random, i.e. the voxels were missing from
the atlas on some frames. Real cause (fixed 2026-11-29): the counts buffer was declared to the render graph as `IndirectRead` only, while
the task / mesh shaders also read it (`voxel_list_count`); the barrier gave no shader visibility (D3D12: `INDIRECT_ARGUMENT` state only),
so a stale count of 0 drew nothing. Every brick draw (camera, sun, local) now also declares a shader read; the graph merges both into
one barrier. Mesh draws never read their counts in shaders. User's run (2026-12-03): still flickers, on DX12 too, and parts of the shadow
vanish at some camera positions. Frame pairs from the video: the second frame lacks part of the legs' shadow (the ground behind lit as
if the casters were gone) -- voxel casters near the light missing from the map on some frames. Ruled out by reading: the pass culling
(the clear stays), D3D12's compute fill (its UAV barrier is emitted), transient aliasing across async compute (lifetimes extended to
the join), push-constant sizes, the indirect argument offsets, light jitter, the filter noise (per pixel). Added a self-check that logs
per light the GPU's early / near counts beside the CPU's expected ones and the atlas tile's caster coverage, so the next run shows
whether culling or drawing loses them. The user's run with it: counts steady and equal to the CPU's (early 6674, near 5), the light's
tile empty (0 of 65536 sampled texels) or full (65418) from frame to frame. Cause: the atlas pass drew the voxel bricks before any
setDepthWriteEnable -- the command buffer baseline runs once per render graph chunk, a pass recorded earlier in the chunk could leave
depth writes off, and chunk boundaries move with the passes' smoothed recording times (so it changed with the view); the mesh draws set
them through drawMeshletBucket, which is why Chunk Meshes were fine. Fixed: the pass sets depth writes first (2026-12-03, not yet
re-run). The self-check stays until the user's run shows it steady. **Part 2a, the irradiance volume (built 2026-12-03, not yet run):**
per captured probe a voxel cull from its centre within its reach box (the "bricks around a point" culling, now one helper for local lights
and probes: `addVoxelPointCulling` / `readVoxelPointLists` / `drawVoxelPointBricks`), drawn into its six capture faces by
`brickCaptureFragMain` / `brickCaptureNearFragMain` (diffuse albedo, emission, octahedral normal as `captureFragMain` writes them, the
voxel's depth); the capture runs without meshes, the automatic volume covers the surface bricks' bounds (computed once per world), and a
new voxel revision captures every probe again. **Part 2b, picking and the selection outline (built 2026-12-03, not yet run):** the
editor's Stable Entity/Depth pass (a jittered camera) draws the voxel world's IDs and depth without the jitter (`brickStableFragMain`,
`jitterFree`), the selection mask draws a selected voxel world (`brickMaskFragMain`); both from `voxelCameraLists()` (the point culling
from the camera, once a frame). **Part 2c, the forward views (built 2026-12-03, not yet run):** extra viewports and reflection probe
faces draw the voxel world lit by `voxelForwardFragMain` (the forward shading split into `shadeSurface` with the material given; the
voxel passes its material as an instance's), unlit views by `brickUnlitFragMain`; previews leave it out; probes recapture on a new voxel
revision. **Part 3, sky visibility (built 2026-12-03, not yet run; the flood fill tested offline):** `Gpu::ComputeSkyLight` -- a sky
light byte per brick (columns from the top, then a breadth-first flood through empty bricks, partial bricks take but do not pass light,
uniform ones solid), uploaded with the chunk prefixes; `voxel_sky_visibility` multiplies the ambient light of voxel and mesh pixels in the
deferred and forward lighting (off with the path tracer, and with Chunk Meshes under traced GI). Coarse by design (80 cm bricks at 10 cm
voxels); recomputed with the world (edits in VX5 update it around them). VX3 complete: next VX4 (collision).

**VX4 status (built 2026-12-03; tested offline in real Jolt; user-tested 2026-12-03 -- boxes fall onto the terrain in Simulate, the
character walks on it -- after a Vulkan device loss in the irradiance probe capture was fixed, see the backlog):** `Voxel/VoxelCollision.*` builds per chunk the
same watertight triangles as the chunk meshes (`TriangulateQuad` shared with `BuildPartMesh`), welded, a voxel material per triangle, on a
worker thread once the world is ready; `IPhysics3DScene::SetVoxelColliders` makes one static Jolt body per chunk (`CreateVoxelChunkShape`,
Physics/Jolt/JoltVoxelShape.cpp: a MeshShape, split under a StaticCompoundShape past 32 materials; shapes built on worker threads, bodies
added in one batch); `Scene::UpdateVoxelWorld` runs every frame on the main thread, headless too (the world build moved out of the render
submission); Play / Simulate start waits for the world and its collision; `GetPhysicalSurface` gives the hit voxel material's Footstep
Surface. Offline: closed mesh across chunks, rays hit the top voxel with its material, boxes never inside the terrain, a character crosses
three chunk seams, a material change and a 10 cm step without catching (separate bodies per chunk: Jolt's internal edge removal does not
cross bodies, measured harmless for the capsule). Open: async rebuild of edited chunks (VX5 -- `SetVoxelColliders` already replaces single
chunks), footstep surfaces for stamped colours, collision near the players only (VX6). Next: VX5 (brushes).

**VX5 status (part 1 built 2026-12-03, user-tested the same day; part 2 built 2026-12-03, offline tests pass, not yet run in the
editor):** brushes (`Voxel/VoxelBrush.*`: sphere / box /
cylinder, subtract / add / paint, edge noise; integer fixed point and integer value noise -- deterministic); a Play session edits its own
copy of the scene world (`CloneForEditing`; the renderer adopts its buffers); `VoxelSceneWorld::Apply` appends only changed bricks to
spare GPU capacity (a quarter more slots / pool / palettes, grid margin 2 chunks), tables uploaded whole into one of three copies (the
header switches a frame later), sky light on a worker thread, a full repack when out of room; collision rebuilt incrementally
(`VoxelCollision::Update`, equal to a full build bit for bit); C# `Nox.VoxelWorld` (Apply, LastRemoved, Raycast, GetMaterial; script API
24) and the test script `VoxelDigTest`. Measured offline (release, radius-2 world): an edit 2.4 ms, a collision update 2.6 ms (1.6
chunks), a full repack ~80-90 ms (rare: out of room or outside the grid). **Part 2:** the edit log `Voxel/VoxelEdits.*` (chunk
snapshots, then brushes; Add / Paint by material name; the generator settings' hash, seed and voxel size it was made on; zstd with a
versioned header and an XXH3 checksum; base64 under the scene key `VoxelWorldEdits`), replayed by the world's build after the stamp
(a warning when made on other terrain), compacted into chunk snapshots when smaller (tried every 256 brushes); the editor's Voxel Brush
(`VoxelBrushTool`, the Voxel World card's section, command V, `Scene::ApplyEditorVoxelBrush`: copy on the first edit, applied in place,
`SetAppliedEdits` so the description matches without a rebuild; one undo step per click); a cache of the last two worlds for undo /
redo / reopening. Saved per scene, not per cell: cells come with streaming (VX6). Limit: undo past the first edit after opening builds
the world again (seconds). **Part 3:** `Voxel/VoxelNetSync.*` -- brush operations over the network: a client predicts its brush and
sends it; the server checks it (reach from the client's own entities, size, rate per client: the Voxel World's Max Edit fields),
applies and numbers it, sends it to every client with the hashes of the chunks it can reach; clients compare the chunks no pending
brush reaches and ask for those that differ; a refused brush is answered with the server's chunks (the client re-applies its other
pending brushes on them); a joining client gets the edited chunks and every chunk's hash (generation differences on other compilers /
CPUs are repaired the same way). Chunk hashes, not brick hashes: a chunk is the unit sent, and one hash per chunk keeps the messages
small (`VoxelChunk::BrickHash` stays for finer repairs). The edited chunks replace the plan's edit logs for late joiners (exact, and
2-20 KB a chunk); NetReplication carries the messages (engine types 64-69 on NoxNet's reliable lane, NoxNet unchanged). Open (part 4+):
debris VFX in the removed voxels' colours, Chunk Meshes rebuilt after edits (edits refused there now), a server-side script hook for
game rules (tools, costs), the secret layer's reveals (§3b). User test 2026-12-03 (Vulkan, listen server + one NoxRuntime client): the client's world
matched the server's (0 of 304 chunks differed); refusals by the reach check as designed; the NoxRuntime window's garbage until a
resize was its startup resize to the tile (fixed in NoxRuntime: created at the tile's size and place; to confirm). **Part 4a (2026-12-03, tested offline):** Chunk Meshes follow edits -- `Voxel/VoxelMeshState` (the parts' rectangles and the
corner set, shared with the collision) says which parts' triangles an edit changed; `VoxelChunkMeshes` re-meshes and swaps only those
(one slot per part, parts shared copy-on-write between the editor's and a Play session's meshes). Every part equal to a full build after
80 edits; 5.2 parts and 3.8 ms an edit. User-tested 2026-12-03 (with the instance fix below): parts 2, 3 and 4a work, the
NoxRuntime picture too (NoxRHI ec92b32). **Part 4b (2026-12-03, tested offline):** debris -- `BrushResult::RemovedSamples` (96 of
the removed voxels, the same on every machine), `Voxel/VoxelDebris` (pieces in their colours: thrown, gravity, voxel collision,
rest, fade; at most 3000), spawned by Scene::OnVoxelWorldEdited while the game runs, one lit particle batch (user-tested
2026-12-04). **Part 5 (2026-12-04, tested offline):** the secret layer in multiplayer (§3b) -- clients generate the public layer
only (Hide Underground Content, default on); the server works out its secret voxels per chunk (both generations), sends hashes and
chunks of the public view, settles secrets an edit digs or paints, and reveals exposed ones (26 neighbours) after an edit and within
Reveal Distance of a client's entities (message Reveal, type 70). Deviations from §3b: a reveal goes to every client (not per player
yet), the reveal shell is one voxel (not 1-2 m ahead: an ore appears one round trip after the dig exposes it). Open: per-player reveal
sets, a reveal shell ahead of the digger, a server-side script hook for game rules (tools, costs). VX5 is complete apart from those. User-tested 2026-12-04 ("works").

**VX6 status (part 1a built 2026-12-04, tested offline):** the streaming core -- GPU space reused (free slots and ranges, quarantined
8 frames; the renderer uploads logged writes), the chunk grid rebuilt alone when a chunk lands outside it (per table copy in the
renderer), UnloadChunks, and VoxelSceneWorld::Stream: columns within the view distance generated and packed on persistent workers
(surface lists supersets: no neighbour repacks), a few a frame, the far ones unloaded, edited chunks kept encoded. 0.11 ms a frame
(worst 2.9) at view distance 3; user-tested 2026-12-04 (edits after the change). **Part 1b (2026-12-04, tested offline where it can
be):** endless worlds in scenes -- the component's Endless / View Distance / Collision Distance; Scene::UpdateVoxelStreaming streams the
scene's own copy around the camera and the players; collision near them only, built on a worker from a snapshot (near chunks and a ring)
and sent to physics by difference, edits during a build replayed; Chunk Meshes not for endless worlds yet (Brick Boxes then); the brush
log not compacted there; clients skip chunks they have not streamed. **User test 2026-12-04:** new land only every 128 m with a hitch,
nothing in between; first build 8.5 s (10779 chunks). **Fixed the same day (tested offline, not yet re-run by the user):** sources at the
exact camera (not the render origin's 128 m steps); the renderer's table copies take only what changed (TableChangesSince: slot, sky,
surface range logs on one sequence); the surface list per-slot ranges (rounded to 32, holes skipped by cullMain) instead of rebuilt;
the packed vectors reserved to capacity (a doubling pool copy took 200 ms); the sky light worker fed 2-bit brick kinds, at most 4 starts
a second; the first endless build only 4 chunks around the origin. Measured at 128 m: 0.34 ms a frame main thread, 0.17 MB of table
uploads a frame (was 3.5 ms / 2.3 MB, spikes of 25-200 ms). Open: the near-collision snapshot copies its chunks on the main thread
(2-3 ms per chunk crossed). **User test 2 (2026-12-04):** streaming and digging smooth, but 120 fps standing / 60 moving with a
"Transient over budget" warning, and Stop froze ~4 s. **Fixed the same day (offline-tested):** cull lists sized by a stable
ListEntries (the render graph pool reuses only exact sizes); queued column jobs and the sky worker cancelled when a world goes away;
Stop writes back only the Play copy's pool / palette ranges (GpuWritesOfCopy) into the kept buffers; Stop timed in the log. Open: the
Play copy takes ~1 s to make at 128 m. **User test 3:** still 180 / 60-70 fps (standing / moving), Stop ~1 s (a whole upload). **Fixed
the same day (offline-tested):** edits and streaming no longer change voxelShadowRevision; the world logs changed boxes per revision
and the renderer feeds them to m_frameChangedBounds when the copy holding them is drawn (cascades, irradiance volume, reflection
probes redraw only there); the Play copy marks written 4096-word pages for Stop's write-back (the write log is trimmed). User-tested
2026-12-05 ("ok go next step"). **Part 2 (built 2026-12-05, tested offline; not run on a GPU yet):** brick mips -- per chunk 64 LOD 1
and 8 LOD 2 bricks (cells of 2^3 / 4^3 voxels: solid when any voxel is, the most common material) after its 512 bricks in the brick
table (stride 584) and in the pool (+30%); coarse surface bricks where a child is listed; surface entries slot << 10 | brick. The
culling keeps each chunk's level by the camera's distance to its box (Renderer Settings > Voxel World > LOD Distance, default 64 m,
LOD 2 at twice it; every view uses the camera, so shadows match); the walk takes a cell size; the visibility buffer carries the level
and the resolve reads the coarse material; Show LOD tints the levels. At 128 m: 2.5x (64 m) to 8.4x (32 m) fewer brick boxes. Brick
Boxes only (Compute Rays and Chunk Meshes full detail). User-tested 2026-12-05 ("works", ~4 fps more at 64 m than off); the hard
line between levels then replaced by a dithered cross-fade in the camera's views (a band half a LOD distance wide; shadows and probes
keep one level, switching at the band's middle) -- not yet re-run. **Part 3 (built 2026-12-05, tested offline; not run on a GPU yet):**
Chunk Meshes follow an endless world -- edits and stream steps queued (VoxelMeshChanges), taken into a task with a snapshot of the
chunks it needs, meshed + applied to the meshing state + turned into part meshes on a worker (one task in flight), parts replaced 48 a
frame; the first build from a snapshot. Equal to a full build after 172 tasks with deep digs (NoxToolsTest). Fixed on the way: kept
chunks restored by an edit were not reported (collision / chunk meshes / multiplayer missed them), and a column streaming back in left
its kept chunks outside its generated heights away. VX6's rows are built; open: LOD for Chunk Meshes and Compute Rays. **User test
(2026-12-05, 1 m blocks, 512 m):** Chunk Meshes stuttered while streaming (15 M triangles: caves meshed too), digs did nothing (the test
script's 40 cm brush held no 1 m voxel centre), ghost blocks on edges (LOD Distance in metres = one chunk of 1 m blocks). **Fixed the
same day:** LOD Distance in voxels (640); stream tasks of at most 16 chunks, edits taken at once; uploads by a 200 000-triangle budget;
slow chunk-mesh frames logged; VoxelDigTest digs whole blocks. **Re-run (2026-12-05):** ghost blocks gone (confirmed); Chunk Meshes
still hitched 20-46 ms (main-thread vertex packing of ~45 parts a frame) and loaded slower than flight. **Second fixes the same day:**
part uploads packed by a job (begin / write on a worker / publish, the old part drawn until then), streamed chunks re-mesh only the
facing parts of their neighbours, profiler scopes. **Re-run (2026-12-05):** hitches fewer (frames over 25 ms 49 -> 7 of 300) but
loading ~4x slower -- one packing job per batch, one batch at a time. **Third fixes the same day:** a job per part, two batches in
flight, staging never waited for; SetPartQuads diffs border corners only (ApplyStream ~2x faster); scopes inside GPU Scene. **Re-run:**
still slow and hitching -- the new scopes showed 16-18 ms *Voxel World Upload* (bricks uploaded though Chunk Meshes draw) and the
worker's cluster build. **Fourth fixes the same day:** bricks skipped while Chunk Meshes draw (sky light kept; whole upload on a switch
back), scan clusters for voxel parts (~40% faster part meshes). **Re-run with a Brick Boxes profile to compare:** Brick Boxes stutter
at 1 m too (per-brick pool write uploads, quadratic in the upload manager: 16-20 ms a step); Chunk Meshes had empty 25-31 ms main-thread
frames (16 normal-priority meshing threads). **Fifth fixes the same day:** writes joined into one staging block, tables too; voxel
meshing threads below normal priority; scopes in the scene's streaming. Open: the chunk meshes' volume (15 M triangles at 1 m / 512 m,
caves meshed) -- hidden-cave culling or LOD for Chunk Meshes. Not yet re-run. **Part 4 (built 2026-12-05, the user: "do the planned
level and all other phases, then we test"):** LOD for Chunk Meshes -- chunks beyond LOD Distance meshed as one coarse part (2^3 / 4^3
cells, MeshCoarseChunk), the meshing state holds only the full-detail chunks (ChunkFilter), a coarse worker task, level changes
without holes (held parts / retired coarse meshes). Offline: coarse = fine mesher on the cells, watertight; the filtered state follows
a moving set exactly. Renderer side not yet run. **Part 5 (built 2026-12-05):** LOD for Compute Rays -- the world walk takes each chunk
at its brick level (the Brick Boxes' fade dither per pixel); CPU mirror equal to the Brick Boxes' hits at the levels. VX6 is complete
(not yet run on a GPU since part 3's fixes). **VX7 (built 2026-12-05):** the voxel world in the ray tracing scene as its chunk meshes,
ray traced only (GpuScene::AddInstance rayTracedOnly: TLAS, no draw bucket), built while something ray traces the scene and
Renderer Settings > Voxel World > Voxels in Ray Tracing is on; levels at 1.25 LOD Distance (never coarser than the drawn voxels);
once on the GPU the sun / local lights' forced voxel shadow maps stop and the sky visibility stops double-darkening. Chosen over
procedural AABBs: every ray query site (26) and hit shading reused unchanged, the watertight meshes and their LOD are the coarser
mips, no AABB geometry in NoxRHI. Cost: many meshes at 10 cm (LOD Distance limits them). Not yet run. VX8 / VX9 are "later".
**User test (2026-12-05):** Chunk Meshes far faster (land ahead still a little late when flying fast); bricks / rays showed ghost
blocks again (the shared LOD Distance set to 192); ray tracing dark and unsettled while moving, BLAS builds 8 ms GPU a frame.
**Fixed the same day:** Chunk Mesh LOD Distance of its own; coarse meshing 3x faster; coarse copies on a 1.5 ms budget; nearest
uploads first; generation threads below normal; fast-build BLAS for voxel parts; a replaced part's old mesh traced until the new one
is. Not yet re-run. Re-run: ghost blocks gone (confirmed); Chunk Meshes felt slower -- the run had ray tracing left on (GPU-bound
by the screen probe GI); generation threads now above the meshing threads. Re-run with ray tracing off: "decent" -- CPU frame
median 9.5 ms (17.2 before), 3 frames over 25 ms of 300 (49), coarse task 40 ms (92), BLAS builds 3.6 ms GPU (5.8). Left: the world's
streaming step (5-18 ms some frames) -- unloaded chunks now freed on a worker, slow steps logged with their parts. **Re-run (2026-12-05),
accepted by the user ("decent enough to move on"):** CPU frame median 4.7 ms, 0 frames over 25 ms of 300. Left for later: taking 4
columns (12 chunks) out of the world sometimes costs 9-20 ms on the scene's thread (UnloadChunks: slots retired, the neighbours'
surface lists grown) -- spread over frames or moved off the thread when it matters. **Limits removed the same day** (the user asked):
bodies / characters beyond Collision Distance wait in place (suspended) instead of falling; endless worlds' edits compact (streamed-out
chunks from their kept encodings); Voxel World renderer settings saved per project; only the stamp's own chunks kept (the "columns out"
hitch was every first-build chunk zstd-encoded on the scene's thread); Stamp Footstep Surface. Next (the user: build all, test at the
end): block textures + corner AO, multiplayer rules, VX9, VX8. **Block look built (2026-12-05):** per-material block textures
(Voxel World > Block Textures: Top / Side / Bottom by material name; bindless slots in the 64-byte GPU material, sampled per face in
the resolve and the forward voxel shader, chunk meshes as textured surfaces with UVs in voxels) and corner occlusion (Voxel World >
Corner Occlusion: Minecraft's smooth-lighting corner levels into the G-buffer's occlusion -- per pixel for bricks / rays, per vertex
for chunk meshes, whose greedy merge keys the levels so the interpolation is exact; collision keeps the plain merge). Offline: the
levels match the voxels across every border, chunk mesh edits / streaming / LOD still equal full builds (47 checks). Not yet run.
**Multiplayer rules built (2026-12-05):** per-player reveals (§3b tightened: a secret voxel is shown to each client on its own -- within
Reveal Distance of its entities or dug open by it; chunks, hashes and edit messages per client view) and the scripts' server-side
edit filter (C# VoxelWorld.EditFilter / EditApplied with the brush's removals; script API 25). Offline: a far late joiner holds none
of another's ores until it walks there; a filter refuses and the prediction is put back (48 checks). Not yet run in the editor.
**VX9 built (2026-12-05):** glTF to voxels at import -- Import Model > Import As: Voxel Model (.vox); the voxelizer (winding vote on
three axes for the inside instead of OpenVDB, which is not built in; triangle/box surface; nearest-triangle colours; median cut to 255)
writes a .vox that the .vox import and the stamp take. Offline: exact cube / odd box / plane counts, sphere volume, colours, .vox round
trip and stamp (49 checks); run here on Khronos' Duck, BoxTextured, Avocado (checked by picture). Editor dialog not yet run.
**VX8 part 1 built (2026-12-05): falling pieces** -- after a dig in Play, groups no longer connected to the ground (deterministic flood:
attached past Max Piece Voxels, 64 voxels of reach, unloaded chunks) leave the world in the same edit (every machine alike) and fall
as rigid bodies (a compound of boxes: the exact shape; the chunk meshes' look). Not yet: per-object voxel grids that stay diggable,
pieces turning back into voxels. Offline: 50 checks. Bodies not run here. All four of the user's list built: test them one by one.
All four tested by the user (2026-12-05).
**2026-12-25:** the reach is a setting (Max Piece Reach (m), was 64 voxels), and the flood walks down first: open ground is proved attached
after about as many voxels as lie under it, so large limits cost nothing while digging. Needed for felling trees in VoxelWorld.

**2026-12-26, leaves:** a material can be leaves (a scatter layer's Leaf Colors): leaves hold nothing up, a loose trunk takes its
whole model as the generator planted it, also where its crown has grown into the next one (the standing tree keeps all of its own; leaves of
no known plant go to the nearest trunk), and falling pieces go through leaves (collision meshed in two, their contacts rejected). The decision is still the voxels' alone, so multiplayer
stays in step.

**VX8 part 2 built (2026-12-05): diggable pieces** -- a fallen piece keeps its voxels in a grid of its own (VoxelPieceComponent::Grid);
digs reach it however it lies (voxel centres mapped through its transform, tested with the brush's fixed point), its mesh and box
compound are made again and its body keeps its velocity; dug through it splits (each group a piece), dug away it goes. Multiplayer:
each machine digs its own copies with the same brush (IVoxelNetHost::DigVoxelPieces from ApplyHere). C# VoxelWorld.Raycast hits pieces
(VoxelHit.VoxelCenter / Piece; script API 26). Offline: 52 checks (the turned bar dug exactly, split 40 / 31, rays; pieces dug alike on
server + 3 clients). Meshes and Jolt bodies of dug pieces not run here. Open: pieces turning back into voxels, block textures on pieces.
Fix after the user's report (2026-12-05): VoxelDigTest aims through the mouse cursor (C# Camera.ScreenPointToRay(Input.MousePosition)),
the view's centre only during mouse look -- it used the centre line always, so clicks off-centre dug elsewhere. Then fixed: the first
version's ray pointed backwards (view-space +Z not flipped to the camera's -Z).

**Replicated pieces (2026-12-10, after the user's multiplayer test: "they fall differently in different spots"):** the server owns the
pieces -- NetworkIdentity on its pieces, pose and motion through the NET5 physics replication, voxels as a replicated property
(Voxel::EncodePiece, re-sent when a dig changes them); clients show a predicted copy matched by Voxel::PieceKey until the server's
arrives, and dig no piece themselves. Also: a log line when a piece's lifetime ends (the "disappears after a few seconds" report was the
30 s lifetime, which split parts share), and both programs log the renderer settings in effect (the "NoxRuntime is darker" report:
editor-only Renderer Settings changes). Offline: key and contents round trip (53 checks); the replication not run here. User-tested
2026-12-10 after the relevancy fix ("works now").

**Voxel leftovers (2026-12-10, the user's choice):** a texture Filter (Nearest: pixel-sharp, everywhere the texture is drawn), block
textures on pieces (DynamicMeshes sections), pieces settling into world voxels at rest (Pieces Settle / Settle After; the server places
them in multiplayer: VoxelNetSync::PlaceVoxels), corner shading on coarse cells (voxel_occupied_lod), block textures in the irradiance
probe capture and the Unlit view. Offline: 54 checks; shaders compiled for Vulkan and D3D12. Then corner shading in the forward views
(vertex occlusion read by the forward shader; the voxel forward path through it). The cached-cascade self-shadow of moving pieces fixed
and confirmed by the user ("shadows work now"). The voxel plan's list is done.

The voxel draw (box list + DDA, depth only) in every pass that draws geometry itself: sun shadow cascades (cascade caching invalidated
by edits inside a cascade's bounds), the local-light shadow atlas, the irradiance volume and reflection probe captures, extra views
(ortho, previews), editor picking and the selection outline. Screen-space passes, deferred lighting, TAA / DLSS / NRD, fog, outlines
and post effects need nothing.

**VX-S built (2026-12-24): whole glTF scenes as voxels.** Import As: Voxel Model (.vox) takes up to 2000 voxels a side; the scene is made in
boxes of 256 on several threads and saved as one `.vox` (a model per box, one palette) with glass, lights and metal. Only the converter
changed (`Voxel/MeshVoxelizer`, `Voxel/VoxWriter`, `Asset/GltfVoxelizer`, the Content Browser's import): no shader and no renderer code.
Bistro (111 x 32 x 119 m, 4.2 million triangles) at 10 cm: 17.6 s, 1091 x 321 x 1153 voxels, 5.44 million solid, 255 colours; stamped into
VoxelWorld's flat `Bistro.nox` in 1.3 s. Raster High at 1280 x 720 (RTX 3070): 179 fps standing,
177 walking, GPU 3.7 ms. Found on the way: ground at the scene's lower edge lost, holes behind decals, metals black (the older
specular / glossiness materials) -- all fixed. The editor's import window for scenes compiled, not yet run by hand.

## 7. Phases

| Phase | What | Done when |
|---|---|---|
| **VX0** | `.vox` reader + import as meshes (Combine / Do Not Combine), palette materials (§4) -- **built, user-tested 2026-11-27** | The user's models in the editor, both presets |
| **VX1** | Brick map CPU side: chunks, bricks, palette (compaction, 2-byte fallback), voxel material table, encoding + zstd, FastNoise2 generator asset (public / secret layers, version + hash), a `.vox` model stamped into the world -- **built 2026-11-28** (§5 Built) | A generated 10 cm terrain + a stamped `.vox` in memory; offline tests |
| **VX2** | GPU brick pool + voxel G-buffer output, **both primary-visibility candidates** (brick boxes with two-phase culling; compute primary rays), raster lighting; for the block preset also the third candidate, chunk meshes from binary greedy meshing (§1) -- **part 1 built 2026-11-28** (both candidates, through the visibility buffer; §5 Built VX2), **part 2 built 2026-11-28** (chunk meshes, binary greedy meshing) | Terrain and the stamped model lit in the raster preset; both candidates measured at 1440p, one kept |
| **VX3** | Raster preset coverage (§6), sky visibility and column summaries (underground darkness) | Voxel shadows (sun + local lights), probes, extra views, picking; a cave dark in the raster preset |
| **VX4** | Collision: chunk meshes from binary greedy meshing v2 (coplanar merges only, watertight: no T-junctions, no simplification that opens gaps), Jolt `MeshShape`, async rebuild after edits; character controller on voxels; footsteps from the voxel material | Walking, jumping and physics objects on the terrain (needed before digging can be tried in Play) |
| **VX5** | Brushes (§2): integer-space edits, dirty bricks, uploads, collision rebuilds, debris VFX, C# API (`VoxelWorld.Apply(brush)`, queries: raycast to a voxel, material at a point), edit logs with compaction saved per cell, generator version in the world, brush ops over the network validated by the server with brick-hash checks; the secret layer and its reveals (§3b) | Digging and building in Play, saved and loaded, in multiplayer; an X-ray client sees only revealed ores |
| **VX6** | Streaming + LOD: chunks by distance through world partition, brick mips (2x2x2: the most common non-air index), LOD per distance, upload budget, an endless generated world | Flying across an endless world at the frame-rate target |
| **VX7** | RT preset: NoxRHI AABB BLAS (Vulkan, D3D12), a BLAS per chunk (refit on edits), procedural-candidate handling in the shared ray-query code (one brick-hit function), the path tracer; secondary rays on coarser mips -- **built 2026-12-05 differently:** the chunk meshes (with their LOD) as ray traced only instances (see §5 Built VX7) | RT shadows, AO, reflections, GI, DDGI, ReSTIR and the path tracer see voxels; RT preset frame time measured |
| VX8 | Per-object voxel grids (dynamic, 2.5-5 cm), connectivity -> falling pieces, a custom Jolt voxel shape if destruction needs it -- **part 1 built 2026-12-05:** connectivity and falling pieces as rigid bodies (compound of boxes), tested; **part 2 built 2026-12-05:** per-piece voxel grids, dug (split, removed) and hit by rays, in multiplayer too | A cut pillar falls (tested); a fallen piece is dug through and splits (tested); multiplayer pieces replicated from the server (2026-12-10) |
| VX9 | glTF -> voxels at import (OpenVDB mesh-to-volume for the inside, colours from the glTF textures matched to the palette) -- **built 2026-12-05** with a winding-number vote instead of OpenVDB (§5 status) | A glTF model stamped into a Voxel World, solid inside |
| **VX10** | Far land: beyond View Distance the generator's land as ever coarser tiles, for kilometres of view -- **built 2026-12-23**: `Voxel/VoxelFarLand.*` (which tiles, what is in one), `Renderer/VoxelFarLandMeshes.*` (workers, upload, swapping), `VoxelGenerator::FarCells`, `VoxelSceneWorld::ApplyFarEdits` (players' builds stay visible), `MeshData::Distant`; 10 checks in `NoxToolsTest [renderer]` | 4 km of autumn forest around a walking player at the frame rate of before |
| **VX11** | The bricks as boxes in the ray tracing scene (VX7 as first planned): NoxRHI AABB geometry, `Voxel/VoxelRayBoxes.*`, `Renderer/VoxelRayScene.*`, `VoxelRays.slang`, `PathTracer/PathTracerVoxel.slang`, voxel versions of the ray shaders that only voxel scenes run -- **built 2026-12-24** (option (a) of backlog VX-R) | Box test in `NoxToolsTest [voxelgpu]`; VoxelWorld: 45 to 58 MB instead of 1.6 GB, Ray Traced Ultra 46 fps; path tracing in NoxEditor; the mesh scene unchanged. Details in 7a. The far land is traced too. Not tested: D3D12, Metal, a packaged game |

Not planned now: water and other fluids, falling sand / gravity voxels (later, if the game wants them).

## 7a. VX11, the bricks as boxes in ray tracing: state of the work (built and committed 2026-12-24, not pushed)

**Decided by the user:** build it ("Build voxel boxes", option (a) of backlog VX-R) instead of tracing the chunk meshes (57.8 M triangles,
7.9 GB in VoxelWorld). It must not change the mesh renderer in any way. RTX Mega Geometry for meshes is a later topic (backlog D8). Only
features any game can use go into the engine; these work for every scene with a Voxel World component.

**How it works:** a chunk is one BLAS of boxes, one per surface brick; a ray that enters a box walks the brick's voxels in the shader. A
chunk's TLAS instance has custom index `0x800000 | entries offset / 8`. The ray shaders have voxel versions (`NOX_VOXEL_RAYS`, wrapper files
in `<exe>/shaders/Generated`), built on worker threads and swapped in only while a scene traces a voxel world; without the define the shaders
are the ones from before. Glowing voxels are also there as triangles, for the light sampling.

**Where:** NoxRHI (box geometry for Vulkan, D3D12 and Metal; Metal not compiled); `Voxel/VoxelRayBoxes.*` (boxes, and the same walk in C++
for the test), `Renderer/VoxelRayScene.*` (BLAS, memory, entries), `Passes/CustomLitPasses.cpp` (`rayTracingPassDesc`,
`updateVoxelRayVariants`), `Passes/VoxelPasses.cpp` (`updateVoxelWorld`), shaders `VoxelRays.slang` and `PathTracer/PathTracerVoxel.slang`,
`NoxEditor/src/.../GamePackager.cpp` (packages the voxel versions), tests `TestVoxelRayBoxes` in `Tests/VoxelWorldTests.inl`.

**Build and test:** build NoxToolsTest, NoxRuntime and NoxEditor (Release). `NoxToolsTest [voxelgpu]` runs the box test (about 30 s).
VoxelWorld itself uses Raster High, which traces nothing: set Project Settings > Rendering > Render Quality to a Ray Traced preset in the
project itself and back afterwards (no copies of a project in temporary folders: the user's rule). `profile {seconds, passes}` over MCP gives the times per pass.

| Checked | Result |
|---|---|
| Box test | 14 checks, 0 failed; 3 of 1000 rays started within 0.005 voxels of an inner corner or skimmed an edge: rounding, not a fault |
| VoxelWorld, Raster High | 144 fps standing, 162 walking |
| VoxelWorld, Ray Traced Ultra, 1280x720 | 46 fps standing, 41 walking (32 and 29 before the probe fix); Ray Tracing memory 45 MB (1.6 GB as triangles), 5.1 of 6.7 GB in all; the picture is right |
| Mesh scene (LightingShowcase, Ultra) | 10.9 ms before, 10.5 ms after; the same picture; no flicker with the camera still (at most 15 of 255 from picture to picture). The camera of that scene does not turn: not tested in motion |

**Solved on the way:**
- DDGI Radiance took 14.5 ms, now 5.2: probes inside the ground sent rays through the soil for 100 m. Now `voxel_ray_buried` finds those
  probes and their rays end at `ddgi_max_distance`, all the blend and the relocation use. (Not the shadow rays: four ways to trace them cost
  the same.) Voxel version only; the mesh scenes' DDGIRadiance compiles to the same bytes as before.
- Rays missing the voxels for two minutes at the very first start is no fault: the voxel versions compile once (120 s); the boxes are traced
  from the frame they are swapped in (tested with a delayed swap).
- The whitish dotted hill is there in Raster High too: the land's own colours.
- With ray tracing the riverbed is dark, in Raster High it shows. Not the boxes: rays take a blended surface of 50 % opacity or more as solid
  (the water has 72 %). A rule of the mesh renderer, left alone; for VoxelWorld a water material with Transmission instead would solve it.

**Path tracing in NoxEditor (2026-12-24, the user allowed the test):** no freeze; 36 fps, the Path Trace pass 20 ms; Ray Tracing memory 58 MB,
4.2 of 7.2 GB in all (compute mode 4.7). The picture near the player is right (house, trees, grass, shadows). The path tracer's voxel version
compiled for 150 s the first time and loaded in 0.3 s after that. All 27 voxel ray shaders compile for D3D12.

**The far land in ray tracing (2026-12-24, the user's choice "Trace the far land", backlog VX-F, done):** `VoxelFarLandMeshes::Sync` gets
`rayTraced` from `Scene::SyncGpuScene` (voxels in ray tracing on, and `Renderer::IsSceneTlasUsed`); its tiles are then made with ray tracing
indices and a BLAS (`MeshData::DistantRayTraced`; the finest ones as fast builds, the others compacted). A new tile waits in `NextWaits` until
its BLAS is built, so no hole shows in the traced picture. A change makes the tiles again: Raster High pays nothing.
Measured in VoxelWorld (4 km): Ray Tracing 58 to 453-470 MB, Geometry 1135 to 1327 MB, both back after switching off; path tracing 33 to 35 fps
(36 before), Ray Traced Ultra 46 fps standing and 40 walking (46 and 41 before). The path traced forest reaches the horizon.

**A hung GPU found on the way (fixed):** the first Ultra run ended in a driver reset (Windows event 141). `addBLASBuildPass` wrote the compacted
sizes of all builds of a frame, but kept queries only for those built to be compacted; a fast build among them shifted the sizes to the wrong
meshes, and structures were copied into buffers too small (found by reading; the crash report run did not hang). Three walks after
the fix ran without a reset. Now only the compactable ones are measured. It could hit any scene that mixes both
kinds in one frame (chunk meshes beside other meshes); without fast builds the pass does what it did.

**Open:** not tested: running on D3D12, Metal, a packaged game.

**To push:** the engine and NoxRHI together (NoxRHI's `main` first). Nothing of this is pushed yet.

## 7b. Research

The user, 2026-12-26: every piece of voxel work is checked against current papers and talks first (`CLAUDE.md`). What was read, and what follows.

**Memory (2026-12-26; read, nothing built from it yet).**

| Source | What it measured (its scenes and card, not ours) | For us |
|---|---|---|
| Arbore et al., *Hybrid Voxel Formats for Efficient Ray Tracing*, 2024 (arXiv 2410.14128) | 40 formats, 512^3 and 2048^3, RTX 2060 Super. Recommended: a grid whose cells hold small sparse voxel DAGs (a tree whose equal parts are stored once); up to 4.7 times less storage and 2.1 times the speed from its optimizations | Our chunk grid over bricks is the same idea with one level of bricks in place of the DAG |
| Fang et al., *Aokana*, 2025 (arXiv 2505.02017), open world games | DAG per 256^3 chunk, colours apart in compressed blocks, about 5 % of the world in graphics memory. San Miguel 64K: 424 MB against 2484 MB (plain DAG); at 16K it needs more than the plain DAG (293 against 243 MB). No editing, nothing see-through | Its gain comes from streaming and very large worlds. We stream too; we need digging and glass |
| Careil et al., *HashDAG*, 2020 | A DAG that can be edited, colours too | The candidate if equal bricks turn out to be common |
| Modisett and Billeter, 2025 | Occupancy stored in a DAG's memory addresses | Only for a DAG |

What we have: on the graphics card a brick of 8^3 takes 64 bytes of occupancy, a header, its own small palette and 0 to 4 bits (rarely 8 or 16) per solid
voxel; empty and one-material bricks take none (539 MB for 160 m of 10 cm voxels, 2026-12-24). In main memory it is looser: a full brick takes one or two
bytes for every voxel, air too, and a brick emptied by digging keeps its room.

Open, to be measured on our worlds before anything is built: (1) how many bricks are equal (a DAG or shared bricks pay only then: planted trees stand at any
voxel, so their bricks rarely line up); (2) giving an emptied brick's room back in main memory and packing it as on the graphics card.

**Sky light (2026-12-26, built).** The user: places the sky should reach are pitch black. Shown by switching the term off: it is the bricks' sky light, not
Ambient Occlusion. Light stopped at every partly filled brick, so one blade of grass closed 80 cm. Chosen: T. Checchi's visibility graph (*The Advanced Cave
Culling Algorithm*, Minecraft, 2014, tomcc.github.io): per brick which of its six sides its air connects, 15 bits, found on the worker threads that pack chunks.
Light goes on through a partly filled brick from side to side, one level less as through air. Nothing new on the graphics card. Not chosen: a brick's share of
filled voxels as its density (light through thin roofs).

**Ambient occlusion (2026-12-26, built).** The user: AO moves over the blocks close up. Read: O. Therrien et al., *Screen Space Indirect Lighting with Visibility
Bitmask*, 2023 (arXiv 2301.11376: horizon based AO such as GTAO handles thin things badly); J. Montoya's breakdown of *Teardown* (2022, juandiegomontoya.github.io:
10 cm voxels, two random rays a pixel through the voxel volume, denoised over time, no global illumination). No paper found that compares AO methods on small voxels.
Chosen: rays through the voxels like Teardown's, but fixed ones from the block corners, interpolated over the face and kept in a cache in world space: no noise, no
denoiser. Not chosen: GTAO (slides), ray traced AO in raster (grain without a denoiser, 70 against 180 FPS). Ours, RTX 3070, Vulkan, Raster High, 1920 x 1080, no
upscaler, share of the picture changing by more than 10 % for 2 cm of camera movement:

| Place | GTAO and corners | Corners alone | Traced, cached |
|---|---|---|---|
| Birch leaves at 1.5 m | 10.6 % | 0.5 to 1.1 % | 1.0 % |
| Oak crown at 2 m | 3.2 % | 0.2 % | 0.5 % |
| Grass at an oak's foot | 5.1 % | 0.2 to 0.3 % | 0.5 % |

The G-buffer pass took 0.47 ms with corners alone, 5.6 ms tracing every pixel, 0.67 ms with the cache.

**Glass (2026-12-26, built).** The user: real glass windows instead of yellow blocks. Read: J. Montoya's breakdown of *Teardown* (2022, as above: its G-buffer holds
one surface per pixel, so glass is a pattern of left out pixels, smoothed over time); M. Drobot, *Adaptive Voxel-Based Order-Independent Transparency*, Activision,
SIGGRAPH 2025 (Advances in Real-Time Rendering; see-through surfaces blended in any order in a pass after the solid ones; the engine has it); *Aokana* (2025, above) has
nothing see-through. No paper found on glass in brick grids. Chosen: a chunk's glass voxels as a small mesh through the see-through pass all meshes use, and air
in the bricks, so light, shade and rays pass without a new rule in any voxel shader. Not chosen: leaving out pixels (grain without DLSS, which is off in the voxel
game), and walking on through the brick behind the first hit (a second layer in every voxel pass, for few pixels).
Look, judged by the user from pictures: reflections were tried (the environment's, then rays through the voxels) and taken out, they read as a white veil and as things that
are not outside. Compared with the textures of the installed games: Minecraft's glass is fully clear with a one pixel edge and two shine marks and reflects nothing; Hytale's windows are
frames with nothing or solid colour in them. An edge of 10 cm voxels looked like a picture frame, so a pane is clear with a light tint. Ray traced, a pane with reflections lost the
graphics device about 3 s after the voxel versions of the passes were ready, three times out of three; with open windows and with panes that reflect nothing it ran on.
The cause (2026-12-27, NVIDIA Nsight Aftermath crash reports, RTX 3070, driver 610.88): "Shader Instruction Error" in the glass shader's voxel version. Every report that could be
mapped to the source ended at a choice between three values by the axis or the corner (0, 1, 2), a computed index or a chain of branches, in the hit shading or in the sun's shadow ray;
the numbers themselves were valid, and rewriting some of them moved the crash to another. Without any of them in the voxel ray code (`voxel_axis_mask`, `select`) nothing crashed any more.
Probably the driver compiles them wrongly in so large a shader; that is a conclusion, the driver cannot be looked into. Not the cause, each tested alone: how deep functions call each
other, shadow rays that end before they start (R35 in the backlog). Making the shader smaller (855 KB instead of 1.21 MB) did not help either.

## 8. Tests

- Offline (NoxToolsTest): the `.vox` reader on hand-built files (every chunk type, broken sizes, the scene graph's rotations); chunk
  encode / decode round trips; brush application against a CPU reference (integer evaluation: the same voxels from two different orders of operations on the
  same brush list); palette compaction and the 2-byte fallback; sky visibility after carving a cave; a CPU DDA reference against the shader's rules (same voxels
  hit for a grid of rays); binary greedy meshing against the plain greedy mesher on random chunks (same visible faces and area) and
  watertight (every directed edge matched by its reverse: no T-junction gaps); generator determinism (same seed, same
  chunk; the same chunk hash on Windows and Linux builds with strict FP).
- GPU (the user): each phase's "done when", frame times in UIDemo-style summaries (voxel pass, shadows, uploads), validation clean on
  Vulkan and D3D12.

## 9. Open questions

- ~~Mesh first, voxels second in the depth order, or the reverse~~ -- answered in VX2: both draw into the same visibility buffer and depth
  with the depth test (§5 Built VX2).
- ~~Chunk size~~ -- decided 2026-11-28 (the user): **64^3 chunks** (8^3 bricks of 8^3, as planned), binary greedy meshing on **32^3
  parts** (32 + 2 border = 34 bits in a 64-bit column word; 8 parts per chunk, rebuilt only where an edit lands). 62^3 was ruled out
  (it does not divide into 8^3 bricks); 32^3 chunks would mean 8x the chunks, tables and draws.
- The block preset (50 cm - 1 m): chunk meshes or the DDA pass (VX2 measures; §1 Block-style worlds).
- `.vox` props (VX0): the same T-junction removal for their merged faces, so ray-traced effects see them watertight (no visible
  problem reported on room / cars / knight).
- Primary visibility: brick boxes or compute primary rays (VX2 measures both).
- Strict-FP FastNoise2: identical chunk hashes between a Windows (MSVC) and a Linux (GCC / Clang) build, and on ARM (§3a; measured
  identical across SSE2 / SSE4.1 / AVX2 / AVX-512 on one machine).
- How far the per-voxel AO and the renderer's AO overlap (VX2 look test).
