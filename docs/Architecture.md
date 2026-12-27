# How the engine works

What is built today, for somebody who opens the code for the first time. Checked against the code on 2026-12-26. Why something is the way
it is stands in the plans (`docs/README.md`); every class and file is described on the documentation site (`docs-site/`).

## 1. The parts

| Folder | Kind | What it is |
|---|---|---|
| `NoxCore/` | library, C++20 | The engine: renderer, scene, assets, physics, animation, voxels, 2D, audio and network glue, scripting host |
| `NoxEditor/` | program | The editor. Its `assets/` are the engine's assets (shaders, templates, fonts), also used by the runtime |
| `NoxRuntime/` | program | Plays a project without the editor; also the dedicated server (`--server`) and what a packaged game runs |
| `NoxScriptCore/` | C# library, .NET 10 | `Nox.ScriptCore.dll`, the API game scripts use |
| `NoxMcp/` | library | The engine's part of the MCP server (assistants read and drive the editor or a game) |
| `Tests/` | programs | `NoxToolsTest`, `NoxNetTest` (Catch2) and `ScriptCoreTests` (C#): no window, no graphics card |
| `docs/`, `docs-site/` | text | Plans and backlog; the user manual and the technical pages |
| `scripts/` | scripts | Setup of a fresh clone, the documentation tool |
| `Facerun/`, `GameProjects/` | game projects | On the developer's disk only, each with a git of its own, never in this repository |

Six libraries under `NoxCore/vendors/` are our own, each with its own repository (`VanKalanchoe/<Name>`):

| Library | Job |
|---|---|
| **NoxRHI** | Graphics: Vulkan 1.4, Direct3D 12, Metal 4 and a back end without a graphics card; the render graph; Slang shader compiler; DLSS (Streamline); NRD denoisers |
| **NoxUI** | The interface of the editor and of games (`.nui` screens, `.nstyle` themes) |
| **NoxTasks** | Job system on Taskflow: `JobSystem`, `SystemGraph`, `FrameArena`, `WorkerLocal` |
| **NoxAudio** | Sound playback, audio graphs, mixer, Steam Audio, songs (NoxStudio uses it too) |
| **NoxNet** | Client / server networking on GameNetworkingSockets, with an in-memory transport for tests |
| **NoxMCP** | The Model Context Protocol server and client |

### Folders of NoxCore (`NoxCore/src/NoxCore/`)

| Folder | Content |
|---|---|
| `Core/`, `Events/`, `Utils/`, `Math/` | `Application` (the frame loop on SDL3's callbacks), window, log, `UUID`, `WorldUnits`, `VirtualFileSystem` (loose files and `.npak` packs) |
| `Renderer/` | `Renderer`, `Passes/*.cpp` (the passes by area), `GpuScene`, `GeometryArena`, `UploadManager`, `MemoryBudget`, 2D drawing, material graphs, custom lit shaders |
| `Scene/` | EnTT scene, components, hierarchy, YAML scenes, prefabs, world partition, HLOD, instance batches |
| `Asset/` | Editor and runtime asset managers, importers, `TextureStreamer` |
| `Physics/` | Jolt (3D, `Physics/Jolt/`) behind `Physics3DScene`, Box2D (2D) |
| `Animation/`, `NodeGraph/` | Skeletons, animation graphs, timelines; the node graph core that animation, material, VFX and audio graphs share |
| `Voxel/` | Voxel worlds: chunks, generators, meshing, digging, falling pieces, network sync; the `.vox` importer |
| `Tilemap/`, `Sprite2D/` | Tile sets, terrains, tile maps; sprite animation, 2D particles |
| `Navigation/`, `Spline/` | Recast nav meshes with crowds; splines, route graphs, spline meshes |
| `Simulation/`, `Spatial/`, `World/`, `Data/` | Fixed-step scheduler, command history, distribution graph; hash grid, chunk fields; placement grid, blueprint snapshots; gameplay tags, data registry |
| `Input/`, `UI/`, `Audio/`, `Network/` | Input actions and contexts; game UI documents; the engine's side of NoxAudio and NoxNet |
| `Scripting/` | `ScriptEngine` over `IScriptBackend`; `DotNet/` hosts .NET through Coral |
| `Plugin/`, `Console/`, `Reflection/`, `Profiling/`, `Project/` | Native plugins; console variables and commands; component reflection (files, Inspector and undo use one description); stats and captures; `.nproj` |

## 2. One frame

1. **Layers** update: the editor or the runtime runs the active scene.
2. **Scripts**, main thread: `OnFixedUpdate` at 60 steps a second (at most 5 a frame), then `OnUpdate`.
3. **Systems** on the job system: 2D physics, 3D physics, animation, timelines, transforms, particles. `SystemGraph` derives the order from
   what each system says it reads and writes; new or removed entities are recorded and applied afterwards.
4. **Late scripts**: animation notifies, timeline events, `OnLateUpdate`.
5. **GPU scene**: only what changed is sent (`Scene::SyncGpuScene`).
6. **`Renderer::recordFrame`** builds the render graph, in this order: GPU scene, sky, skinning, ray tracing structures -> culling, visibility
   buffer, Hi-Z, late culling, voxels -> G-buffer -> diffuse GI, ambient occlusion, shadows, reflections, fog, ReSTIR -> deferred lighting ->
   decals, transparent surfaces, VFX, volumes, outlines -> DLSS or TAA -> post process -> 2D, game UI, selection, extra views -> present.
   A feature that is off adds no pass.
7. The graph is compiled and its passes are recorded on several threads, submitted in order, presented.

There is no separate render thread: the main thread owns the window, input, submit and present.

## 3. Graphics layer and render graph (NoxRHI)

- The engine includes only NoxRHI's own types. Vulkan, Direct3D 12, Metal, Streamline and NRD headers stay inside NoxRHI.
- **Bindless.** Textures are slots in one resource heap and one sampler heap (Vulkan: `VK_EXT_descriptor_heap`), buffers are device addresses;
  both reach a shader in push constants. There are no descriptor sets in engine code.
- **No image layouts** on Vulkan (`VK_KHR_unified_image_layouts`): memory barriers only, and the render graph derives them.
- **Render graph** (`NRIRenderGraph/`): a pass declares every texture and buffer it reads or writes in its setup, on the main thread; its
  execute part only records and may run on any worker. The graph drops passes nobody needs, shares memory between textures that are never
  alive together, plans the async compute queue and places the barriers. Histories (last frame's picture) are kept by a key.
- **Shaders** are Slang (`NoxEditor/assets/shaders/`), compiled when needed, cached by a hash of source and includes, reloaded when saved. A
  packaged game carries only compiled shaders. Structs shared with C++ are in `shaderIO.h`.
- **Back ends**: Vulkan is the main one. Direct3D 12 shows the same picture and is slower (Backlog R17). Metal is built on macOS.

## 4. Renderer

- **Geometry**: meshlets through task and mesh shaders, a cluster LOD hierarchy streamed in pages, culling on the GPU in two phases (Hi-Z).
- **Opaque surfaces**: visibility buffer (`VisibilityBuffer.slang`) -> G-buffer (`GBufferMaterial.slang`) -> `DeferredLighting.slang` with the
  shared light code in `PBRLighting.slang`. Transparent and unlit surfaces are drawn forward.
- **Quality presets**: Raster Low / Medium / High (no ray tracing: shadow maps, GTAO, SSR, SSGI or a raster probe volume, reflection probes) and
  Ray Traced Low / Medium / High / Ultra (ray traced shadows, reflections and AO, DDGI, screen probes, ReSTIR). A path tracer is the reference.
- **Ray tracing is optional**: used when the project has it (`ProjectConfig::RayTracing`), the card can do it and the quality asks for it; prepared only then
  (`docs-site/renderer.md`, *Ray tracing on or off*). A shader without `...Raster` in its name may trace; never bind one on a path a card without ray tracing takes.
- **Lights**: directional, point, spot, rect, disc; a light grid picks the ones that reach a pixel; shadow maps of local lights are kept
  while nothing moves in them; Variable Rate Lighting is an optional setting.
- **Materials**: Default Lit, Unlit, Toon, Custom Lit (own `light()` in Slang) and node graphs (`.nmatgraph`) that become Slang code.
- **Upscaling**: DLSS and DLSS Ray Reconstruction, or TAA.
- **Post**: exposure, 10 tonemappers (default ACES with exposure boost), bloom, depth of field and more in Post Process Volumes, which blend by
  priority and weight.

## 5. Rules that hold everywhere

1. No Vulkan, Direct3D or SDK header outside NoxRHI.
2. Reverse depth: near is 1, infinitely far is 0; depth tests use greater.
3. New GPU work is a render graph pass that declares everything it touches.
4. A struct in `shaderIO.h` has the same layout in C++ and Slang; a `vec4` in push constants starts on 16 bytes.
5. Positions are double precision. The world unit is a project setting (`WorldUnitsPerMeter`, 100 = centimetres by default); Jolt works in
   metres and `Physics3DScene` converts.
6. A system never creates or removes entities while systems run: it records into an `EntityCommandBuffer`.
7. A component's fields are described once in `ComponentReflection`; files, Inspector, undo and MCP read that description. Preview All Components uses an isolated scene for read-only inspection.
8. The engine core takes only what other games can use too. Game rules stay in the game's scripts.

## 6. Things that have cost us days

- **Every draw sets its own state.** The render graph's command buffer sets a baseline once per chunk, not per pass
  (`applyCommandBufferBaseline`): a draw that relies on depth writes left by another one flickers.
- **`MeshletDrawCursor::boundPipeline` remembers the bound pipeline.** A draw in between that binds its own (voxel bricks, a skybox) must set
  it to `nullptr`, or the next meshes run with the wrong shaders.
- **Fine on Direct3D 12, device lost on Vulkan** usually means a buffer read past its end: Direct3D checks it, Vulkan does not.
- **A lost graphics device** prints a report in Debug builds: the pass each queue was in and the named buffer. Any build:
  `NOXRHI_VK_DIAGNOSTICS=1`; reads past the end: `NOXRHI_VK_GPU_VALIDATION=1`; prints from shaders: `NOXRHI_VK_DEBUG_PRINTF=1`;
  Direct3D 12's debug layer: `NOXRHI_D3D12_DEBUG=1`. Give buffers names with `setDebugName`.
- **Script API version**: raise `kScriptApiVersion` (`DotNetBackend.h`) and `ScriptApi.Version` (C#) together, or scripts are refused.
- **NoxRuntime is a target of its own.** Building NoxEditor does not build it.
- **Shader changes need the shader folder next to the program** to be renewed; a build of the program does that.

## 7. Ports and switches for tests

Editor MCP server 8765, NoxRuntime `--mcp` 8770; the games of multiplayer Play use the editor's port + 1 (server) and + n (player n). One token
per project in `<Project>/.nox/mcp-token`, never in git. `--background`: a program started by a tool leaves mouse and keyboard alone.
Command line of both programs: user manual, page *Command Line*.
