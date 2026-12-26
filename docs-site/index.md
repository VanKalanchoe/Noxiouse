# Noxiouse Engine Documentation

Welcome to the official documentation for **Noxiouse Engine** — a modern **C++20 / Vulkan 1.4 & Direct3D 12 / .NET 10** 3D game engine and custom **NoxUI** editor built around a **bindless GPU-driven visibility-buffer renderer**, a **frame-compiled Render Graph**, **decoupled hardware Ray Tracing & ReSTIR**, **Large World Coordinates (64-bit `double`)**, **World Partition & HLOD streaming**, **Jolt 3D / Box2D v3 physics**, **Skeletal Animation Graphs & Sequencer**, and **C# Atomic Hot-Reload Scripting**.

:::{tip}
Open `docs-site/index.html` in a browser: it needs nothing installed, and its search covers these pages and every file of the engine. The user manual is `docs-site/manual.html`.
:::

---

## High-Level Engine Architecture

Noxiouse is organized into four targets:

| Target / Folder | Type | Plain-English Purpose |
| :--- | :--- | :--- |
| **`NoxCore/`** | Static Library (`C++20`) | The core engine: `NoxRHI` graphics abstraction (Vulkan 1.4 + Direct3D 12), frame-compiled `RenderGraph`, hybrid visibility-buffer + RT + path-traced `Renderer`, `Scene` ECS, `Asset` cooking & streaming pipeline, `Physics` (Jolt 3D v5.7 + Box2D v3.1), `Animation` & `NodeGraph`, `Scripting` (.NET 10 / Coral `320c90d`), `Tasks` (`NoxTasks`), `Audio` (`NoxAudio`), `Network` (`NoxNet`), and `Profiling`. |
| **`NoxScriptCore/`** | Managed Class Library (`C# / net10.0`) | The `Nox` C# API (`Nox.ScriptCore.dll`) providing `EntityBehaviour`, `Entity`, `[Expose]` (fields, properties, enums, events), component wrappers, `Physics`, `Mesh` / `MeshBuilder`, `Jobs`, `Scene`, `Input`, `WorldUnits`, and `Vector3d`. |
| **`NoxEditor/`** | Executable (`C++20` / `NoxUI`) | The custom `NoxUI`-powered authoring environment with multi-viewport layout, gizmos, Undo/Redo, specialized panels (Hierarchy, Inspector with live Play-mode C# sync, Content Browser, Material Editor, Node Graph Editor, Animation Clip, Sequencer Timeline, Render Graph Inspector, Profiler, World Partition, Levels), and 1-click `.npak` Game Packager. Also houses all single-source **Slang shaders** in `NoxEditor/assets/shaders/`. |
| **`NoxRuntime/`** | Executable (`C++20`) | The lightweight shipping game player that mounts a cooked `.npak` archive, boots the startup scene in `RuntimeAssetManager` read-only mode, and runs the game loop without editor overhead. |

---

## Six Golden Architectural Rules

1. **Zero Graphics API Leak**: Vulkan headers (`vulkan.hpp`, `vk_mem_alloc.h`, NVIDIA Streamline, NRD) live strictly inside the NoxRHI library (`NoxCore/vendors/NoxRHI`). The rest of the engine talks exclusively to abstract `NRI::*` interfaces.
2. **100% Bindless (`VK_EXT_descriptor_heap`)**: No `VkDescriptorSet`s exist in engine rendering code. All textures, storage image mips, buffers, Acceleration Structures, and samplers live in a persistently mapped descriptor heap buffer indexed by `uint32_t` slot IDs, while buffers are accessed via 64-bit `BufferDeviceAddress` (BDA) pointers pushed via `vkCmdPushDataEXT`.
3. **Unified Image Layouts (`VK_KHR_unified_image_layouts`)**: Every GPU texture is transitioned to `VK_IMAGE_LAYOUT_GENERAL` once upon creation or upload and remains in `GENERAL` for its entire lifetime. Synchronization uses pure execution/memory stage+access masks (`VkMemoryBarrier2`).
4. **Reverse-Z Projection**: Near plane is mapped to `1.0` and far plane / infinity to `0.0`, paired with floating-point depth (`D32_SFLOAT`) and `CompareOp::Greater` or `GreaterOrEqual` for superior depth precision at kilometer distances.
5. **Large World Coordinates (LWC)**: Entity world translations (`TransformComponent::Translation`, `WorldTransformComponent::WorldPosition`) are stored in 64-bit `glm::dvec3` (`double`). Before uploading to the GPU, the renderer subtracts the camera's `glm::dvec3` world position on the CPU so every shader operates in high-precision **camera-relative `float` space**.
6. **Declarative Render Graph**: Every GPU pass is registered via `RenderGraph::AddPass(name, flags, setup, execute)`. The graph automatically culls unused passes, schedules Async Compute queues, aliases transient VRAM, synthesizes exact `Synchronization2` barriers, and records command buffers in parallel across worker threads.

---

## Complete Frame Lifecycle

```mermaid
flowchart TD
    A["SDL3 PollEvents & Window Resize Check"] --> B["Application::Run Frame Start"]
    B --> C["EditorLayer / RuntimeLayer::OnUpdate(ts)"]
    C --> D["AssetLoader::Update & TextureStreamer::Update (64 MB/frame budget)"]
    D --> E["Scene::OnUpdateRuntime / OnUpdateEditor"]
    E --> E1["1. TimelinePlayerComponent Evaluation"]
    E1 --> E2["2. C# OnUpdate & Fixed-Step 60Hz Loop (OnFixedUpdate + Box2D + Jolt 3D)"]
    E2 --> E3["3. Pose Interpolation + Parallel Animator / AnimationGraph Evaluation + Root Motion"]
    E3 --> E4["4. BoneSockets + C# OnLateUpdate + Parallel SceneGraph::UpdateWorldTransforms"]
    E4 --> E5["5. CPU ParticleSystem + Level Streaming + WorldPartition Cell Streaming"]
    E5 --> F["Scene::SyncGpuScene (Incremental EnTT Dirty Instance/Light Upload)"]
    F --> G["Renderer::drawFrame -> BuildFrameGraph"]
    G --> G1["Compute Skinning + BLAS/TLAS Builds + Geometry/VT Streaming Updates"]
    G1 --> G2["Phase 1 GPU Culling -> Meshlet Visibility Buffer -> Hi-Z Mip Build -> Phase 2 Late Culling & Visibility"]
    G2 --> G3["Fullscreen G-Buffer Resolve (Ray-Diff Barycentrics + Mip/VT Feedback)"]
    G3 --> G4["Decoupled RT / GI Passes (RT Shadows, RT Reflections, RTAO/SSAO, DDGI, Async Screen-Probe GI, ReSTIR DI/GI/PT, or Hardware Path Tracer)"]
    G4 --> G5["Deferred Lighting Composition + Skybox/Volumetric Clouds + Forward/OIT/Refraction + Particles"]
    G5 --> G6["DLSS Super Resolution / Ray Reconstruction or Custom TAA"]
    G6 --> G7["Auto-Exposure + Filmic Tonemapping + 2D Overlays + Selection Outlines + Extra Editor Views"]
    G7 --> H["RenderGraph::Compile() & Multi-Threaded Execute()"]
    H --> I["NoxUI / Swapchain Present & FrameArena::Reset()"]
```

---

## Documentation Contents

```{toctree}
:maxdepth: 2
:caption: Getting Started & Core

getting-started
core-tasks-profiling
```

```{toctree}
:maxdepth: 2
:caption: Graphics & Rendering

nri-vulkan
render-graph
renderer
shaders
```

```{toctree}
:maxdepth: 2
:caption: World, Assets & Gameplay

scene-ecs-world
assets-streaming
2d-systems
physics
animation-nodegraph
scripting
```

```{toctree}
:maxdepth: 2
:caption: Networking & Automation

networking
console-mcp
```

```{toctree}
:maxdepth: 2
:caption: Authoring & Tools

editor-runtime-sample
file-reference
```

---

## What's New

The newest entries of the [changelog](https://github.com/VanKalanchoe/Noxiouse/blob/main/CHANGELOG.md).

<!-- news: written by scripts/docs.py from CHANGELOG.md -->

- **Glass voxels (2026-12-26).** Colours with the **Glass** material in MagicaVoxel are see-through in a voxel world: light comes in, they are solid to walk against, can be dug and fall with
  what they stand on. A pane reflects nothing, as in Minecraft; its colour tints what is behind it. Meshes are drawn as before. Tested with pictures from NoxRuntime (a cabin's windows from
  both sides, a pane dug, a block of glass falling, a mesh scene before and after) and NoxToolsTest. Inside the cabin 145 frames a second in Raster High, 38 in Ray Traced High (RTX 3070, Vulkan,
  1920 x 1080, no upscaler in raster). Not tested: the Chunk Meshes way of drawing. Reflecting glass on meshes beside a voxel world can lose the graphics device in ray tracing (R33 in the backlog).
- **Inspector review and Irradiance Volume A (2026-12-26).** Preview All Components shows one scrollable sample entity. The Inspector shows probe counts, capture progress and inactive volumes. Prefab actions wrap at narrow widths. Checked in NoxEditor, the CPU preview and NoxToolsTest.
- **Voxels flicker far less without an upscaler (2026-12-26).** TAA holds the edges of voxels about 50 frames instead of 20 while the picture stands still, and the screen-space GI
  gives a block face only its own light from earlier frames: no ripples on faces that come into view while walking. Changing by more than 4 of 255 between pictures, standing still: leaves at 1.5 m
  0.52 to 0.03 %, grass 0.21 to under 0.01 %, trees at 25 m 0.66 to 0.06 % (RTX 3070, Vulkan, Raster High, 1920 x 1080, no upscaler; the frame rate changed by less than two runs differ, up to 8 frames a second lower).
  Meshes take the old path. Tested with pictures from NoxRuntime (standing, walking, a falling tree), a mesh scene before and after (with DLSS) and NoxToolsTest; the user has not judged it yet.
- **Voxel shade that stays on the blocks (2026-12-26).** New on the **Voxel World** card: **Traced Occlusion** and **Occlusion Distance (m)**, deep shade in gaps and under leaves from short rays
  through the voxels, remembered per block corner and traced again only where voxels change. SSAO and GTAO now leave voxels out (**Screen-Space AO** brings them back); meshes keep them.
  Picture changing by more than a tenth when the camera moves 2 cm in front of leaves: 10.6 % with GTAO, 1.0 % now. It costs 0.2 ms (RTX 3070, Vulkan, Raster High, 1920 x 1080, no upscaler).
  Tested with pictures from NoxRuntime, a check of every remembered value while digging, a mesh scene before and after (the same within two runs' difference) and NoxToolsTest; the user has not judged it yet.
- **A project can switch Variable Rate Lighting (2026-12-26).** NoxEditor, **Project Settings > Rendering > Saved on top of the preset**. Tested in NoxRuntime and with NoxToolsTest; the row was not looked at in the editor.
- **Hidden water and glass cost nothing in raster (2026-12-26).** See-through surfaces behind other things were fully lit before they were thrown away. The voxel world's water lies under the
  whole land: 2.8 ms a frame before, 0.1 ms now, 95 to 135 frames a second (RTX 3070, Vulkan, Raster High, 1920 x 1080, no upscaler). Tested with pictures of the water before and after; mesh glass was not compared.
- **A project can choose its upscaler (2026-12-26).** NoxEditor, **Project Settings > Rendering > Saved on top of the preset > Upscaler**: Off, Native, Quality, Balanced, Performance or Ultra Performance; NoxRuntime starts
  with it too. Projects that leave it at **Preset's** are unchanged. `render.Feature rayreconstruction` switches DLSS Ray Reconstruction for comparisons. Tested in NoxRuntime and with NoxToolsTest; the new row was not yet looked at in the editor.
- **Documents in one order (2026-12-26).** Open work is in `docs/Backlog.md`, finished work in `CHANGELOG.md`, how the engine works in `docs/Architecture.md`, every plan in
  `docs/plans/` with its state in the map `docs/README.md`, old papers in `docs/archive/`. The technical pages name today's files again, 190 missing ones are in the file list, and
  its links open the file on GitHub. `scripts/docs.py` writes the generated pages and finds dead links and missing files.
- **Tests with Catch2, and builds on GitHub (2026-12-26).** `ctest --test-dir build -C Release` runs every test; one topic: `NoxToolsTest [voxel]`, the list: `--list-tests`. After a push to
  `main` GitHub checks the documents, builds the engine on Windows and runs the tests. No pictures and no speed there: its computers have no graphics card.
- **Test projects out of the repository (2026-12-26).** Facerun and the games are on the developer's disk only, each with its own local git; the engine builds, tests and installs without them. A first project comes from **New Project > Basic**. `main` is the only branch, and its history no longer holds the sounds that may not be passed on.
- **The mouse stays with the game in NoxEditor (2026-12-25).** While a game holds the mouse (`Input.CursorLocked`) or the editor camera flies, the editor's panels no longer see its movement and clicks: before, the hidden cursor wandered off the viewport and the game stopped turning. **Shift+F1** gives the mouse back while playing, a click in the viewport returns it to the game.
- **Variable Rate Lighting (2026-12-25).** A setting of its own in the Renderer Settings, on with the raster presets: smooth areas light one pixel of two or four, edges, bumps, gloss and shadow borders light them all. RTX 3070, Vulkan, Raster High, 2560 x 1392, no upscaler, the lab's firing desk: lighting 0.96 to about 0.67 ms, 113 to 118 frames a second on average; the picture differs by 0.8 of 255, two pictures without it by 0.6.

<!-- end of news -->
