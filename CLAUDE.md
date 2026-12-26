# Noxiouse / Nox engine -- notes for Claude

## How the user wants the work done
- Build it the Unreal Engine 5 way: data-verified, no hacks, never half-baked. Say plainly what is tested and what is not.
- **No "known limits" handed over** (the user hates it, 2026-12-18): a limitation found while building is fixed in the same work, or the
  user is told plainly that it is impossible / needs a different design decision, with the options -- never shipped as a footnote.
- Never lose the user's data: a file that cannot be read is never overwritten with defaults (keep it, log it, ask).
- Test guides: very explicit, step by step, and **every step names the program it runs in** -- NoxRuntime, NoxEditor or NoxNetTest
  (server and client are both NoxRuntime; scripts are rebuilt by opening the project in NoxEditor once).
- **Never shorthand in a guide** (the user got lost at "Texture Coordinate -> Panner -> Texture Sample"): one action per line, the
  exact menu path / button label, how to do it (e.g. graph editor: right-click the empty canvas > type in *Search nodes...* > click
  the node; inputs are pins on a node's left, outputs on its right; drag from an output pin to an input pin to connect), the exact
  field and pin names as the UI shows them, the values to type, and what the user should see after. **Check every name in the code
  before writing it** (node type names, pin names, property labels, menu items) -- and that the thing is really reachable in the UI.
  Say what each node / setting does in a few words.
- The user writes English (sometimes German); answer in English.
- **UI work is polish, not debug UI** (the user: "we are trying to polish not debug, fast ugly ui"): every window looks finished
  -- numbers formatted for people (no `6.44e-06`: fixed decimals, near-zero shown as 0, units), text never cut mid-word (ellipsis
  or room), panels with real detail (sections, icons, aligned columns), and a window modelled on another engine (Unreal first,
  when the user says so) follows that engine's layout closely, from its official screenshots. Check every render for unformatted
  text before showing it. The user likely types on a German QWERTZ keyboard: shortcuts named by a letter use the key's letter
  (SDL keycode), not its position (scancode).
- **Every new feature also goes into the docs site** in the same commit (the user asked for this always): the user manual
  `docs-site/assets/manual-pages.js` (how to use it, step by step, naming the program), the technical pages
  `docs-site/assets/docs-pages.js` with their Sphinx mirrors `docs-site/*.md` + `docs-site/index.md` (toctree, What's New), and new
  source files in `docs-site/assets/file-db.js`. Only what is built and say what is not yet. Check it renders (open the page in
  Chromium; table cells cannot contain `|`, even escaped).
- **Every game project keeps a `Design.md` and commits in its own local git** (the user, 2026-12-25; Closing Time, the voxel world, the
  factory game and every new one; all in `GameProjects/`): what was done, what works, what is broken, what comes next, updated with each finished part and
  committed together with it. Before starting or continuing work on a game, use the skill `game-project`
  (`.claude/skills/game-project/SKILL.md`); an agent without skills reads that file. Agents started for a game are told the same.
- **Checklist before every commit of a feature or fix** (the user asked for this in every session -- do not skip it):
  1. user manual page(s) in `manual-pages.js` updated (steps name the program; troubleshooting for what the user hit);
  2. technical page in `docs-pages.js` and its `docs-site/*.md` mirror updated together (same text), What's New in `index.md`;
  3. new / moved source files in `file-db.js`;
  4. the plan doc (`docs/*_Plan_*.md`) status and `docs/Backlog_2026.md` updated, with fixes after the user's tests noted;
  5. pages opened in Chromium (no script errors, no raw `|` rows), then commit, push, and a test guide naming every program.
- Branch: **`main` is the only branch** (the user, 2026-12-26). Its history was rewritten that day (sounds removed): never merge or
  push a branch or clone from before. No pull requests unless asked. No model ids in commits, code or docs.
- **NoxRHI (`NoxCore/vendors/NoxRHI`, github.com/VanKalanchoe/NoxRHI) is the user's own library, and the user has given standing
  permission to fix it and push to its `main`** (said again 2026-12-03: "its my library so you can push in it"). Attach it with the
  add_repo tool (push access), commit there, push, then point the Noxiouse submodule at the new commit in the same change. Do not
  call a bug "outside this session" because it is in NoxRHI. (NoxUI, NoxTasks, NoxNet, NoxMCP, NoxAudio are the user's libraries too.)

## Standing permissions and rules (the user said these more than once -- never lose them)
- **The user's own libraries may be changed and pushed** (the user: "its my library so you can push in it", "i gave you permission to
  noxrhi and all my other modules"): **NoxRHI, NoxUI, NoxMCP, NoxNet, NoxAudio, NoxTasks** (submodules under `NoxCore/vendors/`,
  repositories `VanKalanchoe/<Name>`). When the right fix is in one of them, fix it there -- never a workaround in the engine because
  "it is outside this repository". Attach it with `add_repo` (access `push`), commit on **`main` and push straight to `main`** (the
  user: "push to main directly" -- no side branches in the libraries; this session's proxy cannot delete remote branches), then
  commit the engine's new submodule pointer together with the engine change (stage that submodule on purpose, nothing else under
  `NoxCore/vendors`).
- **Never half-baked.** When something does not work the right way, or the right fix is unclear, **ask the user** instead of shipping a
  partial fix or a workaround.
- Do not change `Renderer::createTextureImage` / `TEXTURE_PATH_FOX` (loads `assets/models/Fox/Texture.png` at every start) unless the
  user says so.
- Never move, delete or add things in `NoxEditor/assets` (the engine's assets) unless asked; "project folder" means the game project.
- File dialogs: SDL's (`Utility::OpenFileAsync` / `SaveFileAsync`, like the importer), never `IFileOpenDialog`.

## The user's local test assets (on their machine, NOT in git -- never assume they are missing)
`Facerun/` (the user's test project for engine features: animation, IK, world partition, audio, Bistro lighting) is not in the engine's
repository since 2026-12-26: it is ignored here and has its own local git without a remote, so a fresh clone (a cloud container)
does not have it; the engine builds and tests without it. Commit changes to it in its own git. The user has, under `Facerun/Assets`:
- **Animated character UAL1_Standard** (a skinned mesh with a skeleton) and **UAL1_Standard_RM** (its root-motion variant), set up in
  the scene **`AnimationTest2.nox`** with the scripts `CharacterMovement` (WASD/Shift/Space, feeds the graph `Speed` m/s,
  `VerticalSpeed` m/s, `IsGrounded`), `IKTargetTest` and `CameraFollow`, stairs, a ramp and IK targets (`LookTarget`, `HandTarget`).
- Animation graphs **`UAL_Locomotion.nanimgraph`** (state machine Locomotion / JumpStart / JumpLoop / JumpLand, Speed blend space,
  LookAt spine_03 + Head, TwoBoneIK hand_r, FootPlacement) and **`UAL_Locomotion_RM.nanimgraph`** (the root-motion one).
- Asset handles (from AnimationTest2.nox): UAL1_Standard mesh 16531713622870338582, animation 17644891489966042489,
  skeleton 6087766411216149246, graph 8121772498988545577; the RM variant mesh 10922256994577822127, animation
  7687004529706626963, skeleton 16507523730877177931, graph 5969131657674364168.
- The Fox model under `NoxEditor/assets/models/Fox` (also ignored).
When a feature needs an animated character (animation replication, IK, root motion, montages), use these and ask the user to test
with them; reference them by handle or path, and say that the files live only on the user's machine.

- **Voxel work is checked against current research first** (the user, 2026-12-26): before building or changing how voxels are stored, drawn,
  lit or traced, look up recent papers and talks (SIGGRAPH and its Advances in Real-Time Rendering course, HPG, I3D, Eurographics) for a way
  that gives the same picture with less memory or time. Name the sources, what they measured and what was chosen in
  `docs/Voxel_Plan_2026-11.md`, section *Research*, and measure our own numbers; a paper's numbers are never given as ours.
- **Editor UI rules** (the user's, `docs/Editor_UI_Overhaul_Plan_2026-12.md`): flat + rounded, no blue, every button the same neutral
  look with an icon (red only on the confirm button of "Are you sure?"), no black text, no "..." on any label ("Open", not "Open..."), text at least 13 px (body 16-17 px), no nested
  collapsing sections or boxes inside boxes, help text in tooltips. Show concepts and ask before changing the look.
- **Editor style guide `docs/Editor_Style_Guide.md` is binding for every panel** (the user, 2026-12-12, after U8 still looked unlike
  concept F: "write that down ... so you keep staying on that path"). Its colours, sizes (control heights 40 page / 34 panel, chips
  32, labels, gaps, radii), text and layout rules come from concept F's CSS; never type a size or colour into a panel's code that is
  not in it. **Anything the guide does not cover: draw concept pictures first (HTML with the guide's values, rendered in Chromium,
  like `docs/ui-concepts/u9-*.png`), let the user pick, write the pick into the guide, then build.** Controls in one row have the
  same height; button and chip text is centred; tooltips wrap at 320 px; no tutorial or debug text in panels (one sub line per page,
  script names as code chips where they are used). Every panel must respond to its size (wrap, stack, drop a column, min widths)
  and look the same at 1080p, 1440p and 4K (the editor scales by the monitor's Windows scaling). Before committing a look change,
  draw it with the CPU preview and measure heights and colours; say what was measured.

## Engine facts worth keeping
- World unit: centimetres in Facerun (WorldUnits); positions are double precision.
- MCP plan: `docs/MCP_Plan_2026-11.md` (MCP0-MCP5 built). Shared server code is the `NoxMcp/` library (protocol, HTTP, token,
  game tools); the editor's tools are `NoxEditor/src/Mcp`; NoxRuntime's server is `NoxRuntime/src/McpRuntime` (`--mcp`,
  `--mcp-port` 8770, `--mcp-access` write by default -- `quit` needs execute). Editor MCP port 8765; multiplayer Play's games with
  "Players' MCP servers" use editor port + 1 (dedicated server) / + n (player n). One token per project in `<Project>/.nox/mcp-token`.
  When the user tests runtime features, remind them to **build NoxRuntime too** (building NoxEditor does not). Offline tests:
  `Tests/McpTests.inl` + `Tests/ToolsTest.cpp` in NoxToolsTest (235 checks).
- Stylized rendering / material graph plan: `docs/Stylized_Rendering_And_Material_Graph_Plan_2026-11.md` (step 1 Toon and step 2
  outlines + Post Process Volume built and tested; step 3 Custom Lit with hand-written Material Shaders built; step 4a material graph built (`.nmatgraph`, `Renderer/MaterialGraph.h`, `MaterialGraph.slang`; graphs in the generated `MaterialGraphs.slang`
  (Material Shaders in `CustomLitShaders.slang`; pipelines cached by source hash, not force-compiled), the G-buffer resolve's variant `GBufferMaterialGraph.slang` + the forward variant; `GpuMaterial::graphSlot` /
  `graphParameters`; `.nmat` NMA6 `SurfaceGraph` + `GraphParameters`); 4b part 1 Opacity Mask built and tested (`opacity_mask()` per graph, `VisibilityBufferMaterialGraph.slang` for Masked
  buckets + shadow mask depth, editor overlays' variants; shared `material_graph_mask_cuts`); generated variants build on high-priority
  threads (drafts and remembered compile times were tried and removed); start-up compiles `Material_TransparentLit_Mesh.slang` first (`Device::precompileShaderModules`); 4b part 2 WPO built (`world_position_offset()`, `material_graph_offset` in
  `MaterialGraph.slang`; WPO materials in the Masked buckets; generated `ForwardMeshMaterialGraph.slang`; `previousTimeSeconds` for motion vectors; bounds by
  `graphMaxDisplacement`; tested); 4c part 1 per-object graph parameters built (`MaterialComponent::GraphParameters`, C# `MeshComponent.SetScalarParameter`
  etc., script API 23; tested); 4c part 2 Opacity Mask in ray tracing built (`RayHitAlpha`/`RayHitCoverage` + `NOX_MATERIAL_GRAPH_MASK` ->
  `material_graph_ray_mask`; `MaterialGraphMasks.slang`; `<name>GraphMask.slang` variants, `Renderer::updateRayTracingGraphMasks`; tested; forward shader's secondary-ray functions `[noinline]` --
  its fragMain was 4.7 MB SPIR-V and ~30 s in the GPU driver; "GPU driver compiled ... in N ms" log; modules from `CompileModulesNow` pinned until a pipeline takes them; graph variants compiled in parallel; `CustomLitStatus::GraphsLive` -> "Built on opaque surfaces" status; RT pass pipelines: one description each in `Renderer::rayTracingPassDesc`, built by the build's threads (`buildRayTracingPassPipelines`, buildNow) and swapped in by `installRayTracingPassPipelines` -- a main-thread `createPipeline` builds on the pool and the first bind waits; `CompileMaterialGraph` generates the mask first so `MaskCode` never depends on the surface); 4c part 3 graph surface at ray hits built
  (`SurfaceCode` -> `MaterialGraphSurfaces.slang`, `RayTracingMaskVariant::Surface` on 7 variants, `NOX_MATERIAL_GRAPH_SURFACE` ->
  `material_graph_ray_surface` in shadeRayHit / PathTracerBridge / ScreenProbeTrace / DDGIRadiance / ReSTIR GI + PT; tested; shader cache files never renamed over (`writeFileAtomic` replace only when forced), unreadable binaries compiled again);
  4c part 4 WPO in the ray tracing scene built (`RayTracingOffset.slang` -> `RayTracingOffsetMaterialGraph.slang`, `updateRayTracingOffsetLayout`,
  "Ray Tracing Offset" pass, dynamic BLAS per WPO instance in `updateAnimatedBLAS`; tested); 4c part 5 graph Custom Lit output built (Material
  Output pins 9/10 Custom Light / Custom Ambient -> `MaterialGraphProgram::LightCode`, Lit Surface / Light / Ambient Light nodes, graph as a
  `CustomLitSource{Graph}` slot in the Material Shaders' dispatcher, `material_graph_lit_inputs`; not yet user-tested); a Local Position
  node open (UAL1 mannequin: all UVs one point, so UV dissolves vanish at once); surface
  code, Physical / Stylized setting open). Custom Lit: `.slang` assets (`AssetType::MaterialShader`) with `light()` / `ambient()`
  (`CustomLit.slang`), generated into `<exe>/shaders/Generated` (`Renderer/CustomLitShaders.h`), lit by the "Custom Lit" pass after the
  deferred lighting (G-buffer model bits 0xC0) and the forward variant (`forwardLitPipeline()`); push-constant vec4s sit on 16 bytes. Post effects + outlines live in `PostProcessSettings`; a scene's
  `PostProcessVolumeComponent` (saved, ships) replaces the editor's Renderer Settings copy (not saved); outlines: `SceneOutline.slang`. `MaterialData::ShadingModel` (Default Lit / Unlit / Toon) replaced `Unlit`; toon pixels use G-buffer flag 0x40 and carry
  their settings in the lobe target; lighting in `ToonShading.slang`. Material Editor labels use Unreal's names (labels only).
- Quality presets (`Renderer::RenderQuality`, Project Settings > Rendering > Render Quality): Raster Low / Medium / High (no ray
  tracing) and Ray Traced Low / Medium / High / Ultra; old names ("Low", "Raster (All)", ...) still parse.
- Render graph dynamic state: `applyCommandBufferBaseline` runs once per command buffer (render graph chunk), not per pass -- every
  draw must set the depth / blend / cull state it relies on (the voxel shadow flicker of 2026-12 was a draw relying on depth writes).
  The baseline sets input assembly (empty vertex input, triangle list, no primitive restart) since 2026-12-03: vertex-shader draws
  (Scene Outlines, OIT Composite) had none -- D3D12 "topology UNDEFINED" spam, Vulkan undefined state.
- GPU crashes: a Debug build (validation) prints a NoxRHI GPU crash report on a lost device -- Vulkan: the pass each queue was in
  (NVIDIA checkpoints), VK_EXT_device_fault addresses mapped to named buffers; D3D12: DRED. Name buffers with `setDebugName` (render
  graph buffers are named automatically). `NOXRHI_VK_DIAGNOSTICS=1` (any build), `NOXRHI_VK_GPU_VALIDATION=1` (out-of-range buffer
  reads as validation errors), `NOXRHI_VK_DEBUG_PRINTF=1` (shader printf). "Fine on DX12, device lost on Vulkan" usually means an
  out-of-range buffer-address read: D3D12 bounds-checks it, Vulkan faults.
- Script API version is 27 (Input.MousePosition, Camera.ScreenPointToRay, 2026-12-05): raise `kScriptApiVersion` (DotNetBackend.h) and `ScriptApi.Version` together.
- `MeshletDrawCursor::boundPipeline` caches the bound pipeline: any draw in between that binds its own (drawVoxelPointBricks, a
  skybox) must reset it to nullptr, or the next drawMeshletBucket runs the meshes with the wrong shaders (the Vulkan crash of
  2026-12-03 in the irradiance probe capture).
- Networking plan: `docs/Networking_Plan_2026-11.md` (NET0-NET5 built; NET6 part 1 built: editor multiplayer Play, NetSession, Package Server; Steam backend and NoxServer target open). Offline network tests: `Tests/NetTest.cpp`
  (NoxNetTest; `--offline` skips the socket tests).
