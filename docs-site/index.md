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

- **Ray tracing is a choice of the project, the graphics card and the player (2026-12-27).** New: **Project Settings > Rendering > Ray Tracing**. Off: the packaged game leaves its shaders out, and ray traced
  presets run as raster ones. On: the game asks the graphics card at the start and prepares ray tracing only when the quality needs it; a player who switches it on later keeps the old picture until it is
  ready. A graphics card without ray tracing now runs the engine; before, it was refused. Scripts: `GameSettings.SupportsRayTracing`, `GameSettings.IsPreparingRayTracing`, and `QualityLevels` lists only what can run.
  Flappy Bird (Raster Low, 1280 x 720, no upscaler, RTX 3070): shaders 16.1 MB before, 7.8 MB with it off; pipelines at the start 169 before, 128 now; memory 2,480 MB before, 2,030 MB now.
  Nightfall (3D) is 438 MB exported with it, 370 MB without. Switching it on in the running game took 0.4 s on Vulkan and 3.3 s on DirectX 12 with a first compile, with one longer frame (0.15 s in Closing Time).
  Tested with NoxToolsTest, NoxNetTest, both games exported, and Nightfall on Vulkan (validation: no message) and DirectX 12, also as a card without ray tracing (`NOXRHI_NO_RAY_TRACING=1`).
  Not tested: a real card without ray tracing, an AMD card, the new row on screen.
- **Package Game makes a real release build (2026-12-27).** A game is now one `.exe` and a `Data` folder. The program is built for players (no console, no test statistics); shaders are compiled from
  their sources without a graphics card and read straight from the pack; `.wav` and `.flac` become Ogg Vorbis; what the game offers (DLSS, Steam Audio, multiplayer, DirectX 12, .NET) is a project
  setting, no longer what the packaging computer can do. New command: `NoxEditor --package <project.nproj> --output=<folder>`. After packaging, **Before You Release** lists what the licences ask,
  e.g. telling NVIDIA before a game with DLSS is sold. Each game has its own log and shader folder. A game's window closes at once while its first start
  prepares the shaders (before: only when all were ready, up to a minute). Flappy Bird: about 285 MB before, 135.9 MB now, 70 MB as a `.zip`; its sounds 9.4 MB before, 2.3 MB now.
  Tested with NoxToolsTest, NoxNetTest, NoxUITests and by playing the exported Flappy Bird. The test project Facerun (DLSS, material graphs, particles) was exported and played too, Flappy Bird also with DirectX 12 (145.8 MB) and as a server. Not tested: an AMD card, a computer without .NET, the dialog's new rows on screen.
- **Clicks in the viewport belong to the game during Play (2026-12-27).** While playing in NoxEditor, a left click or drag in the viewport no longer selects entities or draws a selection
  box, as in Unreal's Play In Editor. What was selected before stays selected, and the Scene Hierarchy still selects.
- **A muzzle flash no longer lights up what is behind it (2026-12-27).** Flames, smoke and other see-through surfaces glowed on figures, walls and floors behind them for a moment, because screen-space reflections and
  screen-space GI read them out of the last picture. Both now read the picture before anything see-through is drawn. Tested with 30 pictures each with DLSS and with TAA while firing and strafing
  in Closing Time (RTX 3070, Vulkan, Raster High, 1920 x 1080). Not compared: scenes with refracting glass or order-independent transparency, whose order of drawing is the old one.
- **See-through surfaces stay invisible until their texture is loaded (2026-12-27).** A Blend material was drawn as a solid card for the first frames. Tested with the same pictures: no card left.
- **No stutter when a game needs more video memory while it runs (2026-12-27).** Windows holds the graphics card up for 20 to 50 ms while it hands out a new block. Once everything a started scene loads is there, the renderer
  now keeps 384 MB ready for later (`Renderer::ReserveMemory`, NoxRHI's `Device::reserveMemory`). In Closing Time the game asked for no new block during 40 s of play that needed three before (RTX 3070, Vulkan). Direct3D 12 does
  not do this yet (R38). The reserve goes back when the card is full, before anything lands in the computer's slower memory, and when Windows lowers the budget: NoxRHI's `MemoryReserveTest` shows it on a
  card made small (`NOXRHI_VK_MEMORY_LIMIT_MB=2048`: 255 textures of 8 MB and 11 of 160 MB fit, with and without the reserve). How VMA, Godot and Unreal do it is in NoxRHI's README.
- **Direct3D 12 no longer ends after a minute in a moving scene (2026-12-27).** *Descriptor heap exhausted!*: lists with an entry for each drawn thing change their size almost every frame, and the render
  graph's pool only used a buffer again that had exactly the same size. So it made new ones all the time, two descriptors each, on Vulkan too (without the crash). Sizes now go up in steps, and at most
  512 unused textures and buffers are kept (NoxRHI, `ResourcePoolTest`: 12 buffers in 3000 frames on Vulkan and Direct3D 12).
- **Sound effects can use recordings (2026-12-27).** A layer in an `.nsfx` file may be a sound file: a part of it, slower or faster, with the same envelope, filters and variants as the made sounds. Tested with NoxAudioTest and Closing
  Time's 41 fight sounds.
- **Sound no longer makes the picture stutter (2026-12-27).** The scene that sound rays run through is now built on a thread of its own. While things move or appear, the game waited up to 48 ms for it before; now a frame
  spends 0.06 ms on it with 3000 meshes (longest 0.21 ms), and a wall that moved is heard after 62 ms. Nox Stats and the profiler show NoxAudio's own parts. Tested with NoxAudioTest and in Closing Time.
- **`Camera.ToFirstPerson` follows a camera moved in the same frame (2026-12-27).** A muzzle flash or tracer placed with it from a script no longer lies one frame behind the weapon while turning or strafing. Tested with pictures in Closing Time.
- **Reflecting glass in a voxel world no longer crashes ray tracing (2026-12-27).** With glass that reflects (a mesh with transmission) in a scene with a voxel world, Ray Traced High lost the graphics
  device a few seconds after start. The voxel ray code now picks x, y and z without branches; raster and meshes keep their code. Tested in NoxRuntime (RTX 3070, driver 610.88, Vulkan, Ray Traced High,
  1920 x 1080): four glass panes around the player crashed after 5 s before and run 60 s now, and five test versions of the shader that crashed run 40 s each. The picture is the same within its noise.
- **The Windows setup installs nlohmann-json (2026-12-27).** The MCP server needs it, but `install_windows_dependencies.bat` did not install it, so CMake stopped on a computer that never had it, such as
  GitHub's. Checked that vcpkg finds the package with the new list; not tested on a fresh computer yet.

<!-- end of news -->
