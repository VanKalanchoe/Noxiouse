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

- **Package Game makes a real release build (2026-12-27).** A game is now one `.exe` and a `Data` folder. The program is built for players (no console, no test statistics); shaders are compiled from
  their sources without a graphics card and read straight from the pack; `.wav` and `.flac` become Ogg Vorbis; what the game offers (DLSS, Steam Audio, multiplayer, DirectX 12, .NET) is a project
  setting, no longer what the packaging computer can do. New command: `NoxEditor --package <project.nproj> --output=<folder>`. After packaging, **Before You Release** lists what the licences ask,
  e.g. telling NVIDIA before a game with DLSS is sold. Each game has its own log and shader folder. A game's window closes at once while its first start
  prepares the shaders (before: only when all were ready, up to a minute). Flappy Bird: about 285 MB before, 135.9 MB now, 70 MB as a `.zip`; its sounds 9.4 MB before, 2.3 MB now.
  Tested with NoxToolsTest, NoxNetTest, NoxUITests and by playing the exported Flappy Bird. The test project Facerun (DLSS, material graphs, particles) was exported and played too, Flappy Bird also with DirectX 12 (145.8 MB) and as a server. Not tested: an AMD card, a computer without .NET, the dialog's new rows on screen.
- **Clicks in the viewport belong to the game during Play (2026-12-27).** While playing in NoxEditor, a left click or drag in the viewport no longer selects entities or draws a selection
  box, as in Unreal's Play In Editor. What was selected before stays selected, and the Scene Hierarchy still selects.
- **Reflecting glass in a voxel world no longer crashes ray tracing (2026-12-27).** With glass that reflects (a mesh with transmission) in a scene with a voxel world, Ray Traced High lost the graphics
  device a few seconds after start. The voxel ray code now picks x, y and z without branches; raster and meshes keep their code. Tested in NoxRuntime (RTX 3070, driver 610.88, Vulkan, Ray Traced High,
  1920 x 1080): four glass panes around the player crashed after 5 s before and run 60 s now, and five test versions of the shader that crashed run 40 s each. The picture is the same within its noise.
- **The Windows setup installs nlohmann-json (2026-12-27).** The MCP server needs it, but `install_windows_dependencies.bat` did not install it, so CMake stopped on a computer that never had it, such as
  GitHub's. Checked that vcpkg finds the package with the new list; not tested on a fresh computer yet.
- **Glass voxels (2026-12-26).** Colours with the **Glass** material in MagicaVoxel are see-through in a voxel world: light comes in, they are solid to walk against, can be dug and fall with
  what they stand on. A pane reflects nothing, as in Minecraft; its colour tints what is behind it. Meshes are drawn as before. Tested with pictures from NoxRuntime (a cabin's windows from
  both sides, a pane dug, a block of glass falling, a mesh scene before and after) and NoxToolsTest. Inside the cabin 145 frames a second in Raster High, 38 in Ray Traced High (RTX 3070, Vulkan,
  1920 x 1080, no upscaler in raster). Not tested: the Chunk Meshes way of drawing.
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

<!-- end of news -->
