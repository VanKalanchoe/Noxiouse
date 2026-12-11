# Noxiouse Engine Documentation

Welcome to the official documentation for **Noxiouse Engine** — a modern **C++20 / Vulkan 1.4 & Direct3D 12 / .NET 10** 3D game engine and custom **NoxUI** editor built around a **bindless GPU-driven visibility-buffer renderer**, a **frame-compiled Render Graph**, **decoupled hardware Ray Tracing & ReSTIR**, **Large World Coordinates (64-bit `double`)**, **World Partition & HLOD streaming**, **Jolt 3D / Box2D v3 physics**, **Skeletal Animation Graphs & Sequencer**, and **C# Atomic Hot-Reload Scripting**.

:::{tip}
**Want to browse right now without installing Python or Sphinx?**
Open `docs-site/index.html` directly in any web browser! It includes the complete Godot-style Read the Docs interface, instant search across all **470+ engine files** and features, dark/light mode, and collapsible navigation.
:::

---

## High-Level Engine Architecture

Noxiouse is organized into four targets plus a sample game project:

| Target / Folder | Type | Plain-English Purpose |
| :--- | :--- | :--- |
| **`NoxCore/`** | Static Library (`C++20`) | The core engine: `NoxRHI` graphics abstraction (Vulkan 1.4 + Direct3D 12), frame-compiled `RenderGraph`, hybrid visibility-buffer + RT + path-traced `Renderer`, `Scene` ECS, `Asset` cooking & streaming pipeline, `Physics` (Jolt 3D v5.7 + Box2D v3.1), `Animation` & `NodeGraph`, `Scripting` (.NET 10 / Coral `320c90d`), `Tasks` (`NoxTasks`), `Audio` (`NoxAudio`), `Network` (`NoxNet`), and `Profiling`. |
| **`NoxScriptCore/`** | Managed Class Library (`C# / net10.0`) | The `Nox` C# API (`Nox.ScriptCore.dll`) providing `EntityBehaviour`, `Entity`, `[Expose]` (fields, properties, enums, events), component wrappers, `Physics`, `Mesh` / `MeshBuilder`, `Jobs`, `Scene`, `Input`, `WorldUnits`, and `Vector3d`. |
| **`NoxEditor/`** | Executable (`C++20` / `NoxUI`) | The custom `NoxUI`-powered authoring environment (zero Dear ImGui) with multi-viewport layout, gizmos, Undo/Redo, specialized panels (Hierarchy, Inspector with live Play-mode C# sync, Content Browser, Material Editor, Node Graph Editor, Animation Clip, Sequencer Timeline, Render Graph Inspector, Profiler, World Partition, Levels), and 1-click `.npak` Game Packager. Also houses all single-source **Slang shaders** in `NoxEditor/assets/shaders/`. |
| **`NoxRuntime/`** | Executable (`C++20`) | The lightweight shipping game player that mounts a cooked `.npak` archive, boots the startup scene in `RuntimeAssetManager` read-only mode, and runs the game loop without editor overhead. |
| **`Facerun/`** | Sample Project (`.nproj` + `C#`) | A playable testbed project showcasing character controllers, weapons/projectiles, multithreaded voxel terrain generation, additive level streaming, and World Partition streaming. |

---

## Six Golden Architectural Rules

1. **Zero Graphics API Leak**: Vulkan headers (`vulkan.hpp`, `vk_mem_alloc.h`, NVIDIA Streamline, NRD) live strictly inside `NoxCore/src/NRI/Vulkan/`. The rest of the engine talks exclusively to abstract `NRI::*` interfaces.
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

## What's New (November 2026)

- **New editor look, part 6: Renderer Settings by category (2026-12-11):** Window > Renderer Settings opens wide with a searchable category list (View, Post Effects, Anti-Aliasing, Upscaling, Shadows, ... Diagnostics) beside one page per category, like Project Settings; on / off settings are white switches, sliders show their value in a field beside them, and a setting's details stay visible but greyed out while it is off. Pages the path tracer replaces are greyed out with a note instead of disappearing. Project Settings and the Input page use the same switches. NoxUI gained `UISettingsView`.
- **New editor look, part 5: actions and keys on the Input page (2026-12-11):** Project Settings > Input shows each start context's actions with their keys as chips; type a name and press Enter to make an action, click **+** and press a key, gamepad button or stick to bind it (W / A / S / D get their direction by themselves, a stick is bound whole with a dead zone), click a chip to change its direction; Value, Fires, Dead Zone, Consume Input and Players Can Rebind sit in the action's block. Every change writes the asset at once. Scripts may leave out the prefix: `Input.Action("Jump")` finds `IA_Jump`.
- **New editor look, part 4: Project Settings by category (2026-12-11):** Window > Project Settings is a searchable category list (Description, Maps, Packaged Game, Rendering, Input, Physical Surfaces) beside one flat page per category, with the help in tooltips; search hides the rows and categories that do not match. Property rows use 16 px labels and the theme's colours.
- **New editor look, part 3: play controls above the viewport (2026-12-11):** the full-width bar under the menu is gone; the scene and asset editor tabs and a centred pill with Play / Simulate / Pause / Step / Play Settings (Lucide icons) sit in a row at the top of the viewports, so Scene Hierarchy and Inspector reach the menu bar. Window > Toolbar is now Window > Play Controls.
- **New editor look, part 2: icons on every button, round shapes, bigger text (2026-12-11):** every editor button shows a Lucide icon picked from its text (NoxUI `UIButton::Icon` + a resolver table), symbol buttons (x, +, <, >) are icons, no label ends in `...` or starts with `+`, corners are rounded with no edges at rest, body text is 16 px and nothing is under 13 px, tabs are underlined, and the confirm button of a delete question is the editor's only red button. New NoxUI widgets for the settings windows: `UIKeyChip` and `UICategorySidebar`.
- **New editor look, part 1: Inter font, Lucide icons, no blue (2026-12-11):** the editor, game UI in Play and packaged games use the Inter font; NoxUI draws SVG line icons (all 1539 Lucide icons ship in `assets/Icons/lucide`; `<Icon Glyph="lucide:heart"/>`), sharp at any UI scale; the editor theme is neutral grey with white for what is on, every button alike, and a new `on` button look for picked choices. Theme files gained a `settings:` section. Layout changes follow (plan `docs/Editor_UI_Overhaul_Plan_2026-12.md`).
- **Splash window, Project Manager in the same editor, mixer packed (2026-12-11):** NoxEditor and NoxRuntime show a small splash window the moment they start (the graphics device took ~3.6 s with nothing on screen); **File > Project Manager** goes back to the manager in the same window instead of starting a second editor (the .NET runtime stays loaded, the project's scripts are unloaded); the project's audio mixer file is registered as an asset, so Package Game packs it (the *not in the asset registry* warning); a packaged game no longer tries to load the editor's Fox test texture. See Core, Multithreading, Project & Profiling.
- **Sections remember whether they are open (2026-12-11):** the collapsible sections of Renderer Settings, Project Settings, World Partition, the Inspector's component cards and the input asset editors are saved per project (`Saved/Layout/ExpandedSections.txt`), so they open as you left them. See NoxEditor, NoxRuntime & Sample.
- **Faster start-up, milliseconds in the log (2026-12-11):** Streamline no longer writes about 1,000 verbose NGX lines at start-up, and the build deletes the Streamline / NGX binaries Nox never loads (frame generation, Reflex, NIS, DeepDVC, DirectSR), which Streamline and NGX loaded and checked when the device was created. Log lines carry milliseconds, and opening a project logs how long each part took and when the editor's first frame came. See Core, Multithreading, Project & Profiling.
- **Package Game no longer freezes the editor (2026-12-11):** File > Package Game cooks, copies and packs on a worker thread with a progress bar, the current step, **Cancel**, and a notification when it is done; the window shows the result in one coloured line with **Executable**, the size, **Show in Folder** and the warnings, and the project's window settings under *From Project Settings* with a **Project Settings** button. MCP `package_game` answers with the progress after its timeout; `get_package_result` reads a running package. See NoxEditor, NoxRuntime & Sample.
- **Packaged game no longer crashes on a missing shader binary (2026-12-11):** Package Game ships RTXDI's shader headers, so the packaged game finds the ReSTIR shaders' binaries the editor compiled (it computed other cache keys before). A pipeline that does not build no longer ends the game on any backend (NoxRHI: it is created as a failed pipeline whose work is skipped, `hasFailed()` / `error()`); the renderer takes the pass's fallback (IBL ambient, the light loop, the hybrid renderer instead of the path tracer). A shader hot reload with an error no longer ends the editor on D3D12. See Core, Multithreading, Project & Profiling.
- **Project Manager with a New Project window, editor camera fix, FlyCamera template (2026-12-11):** the Project Manager is one page of project cards that fill the window's width (a click opens, right-click or **...** for Show in Folder / Remove from List) under a top bar with Reopen last project; **New Project** opens a window: templates on the left, the template's picture and description with Project Name, Location, World Units and Version Control on the right, Create Project at the bottom right. Fixed: the editor's viewport camera no longer moved (keys and mouse buttons over the viewport were taken by the UI before the input system saw them). The Basic template's camera script is now **FlyCamera** (Facerun's, flies like the editor camera) instead of FreeCamera. Coral's *Added ALC* / *Loading assembly* lines are normal log lines, not red errors. See NoxEditor, NoxRuntime & Sample.
- **Project Manager redesign and New Project crash fix (2026-12-11):** the Project Manager has a sidebar (Projects, New Project, Open Project), project cards in a grid (click selects, double-click opens, a bar at the bottom with Show in Folder / Remove from List / Open), template cards with a details panel whose World Units and Version Control are button rows with a line explaining the choice, and a Project Name / Location / Create Project bar. Fixed: creating a **Basic** project closed the editor (*Entity already has component!*: the floor's grid material was added a second time when its plane model loaded).
- **Shipping settings, player settings and save games (2026-12-11):** Window > Project Settings > Description (Display Name, Company, Version, Copyright, icon) is written into the packaged Windows executable (its icon and Properties > Details) and the game window; a default window size. The player's options in `Settings.yaml` (C# `GameSettings`: window mode, resolution, v-sync, quality, volume and the game's own values) and save slots (C# `SaveGame.Save` / `TryLoad` / `SaveAsync`: JSON with a backup), script API 29. NoxEditor and NoxRuntime carry their own version details. See Core, Multithreading, Project & Profiling.
- **Input actions, mapping contexts and gamepads (2026-12-11):** Unreal-style Enhanced Input -- Input Action and Input Mapping Context assets (Content Browser > Add), keys / mouse / gamepad with dead zones, negate, swizzle, scale and Down / Pressed / Released / Hold / Tap triggers, contexts with priorities, rebinding saved per player, Window > Project Settings > Input for the default contexts; the engine uses its own key codes (keyboard by position, names from the player's layout). C# `Input.Action("IA_Move")`, `WasKeyPressed`, `GetAxis2D`, `Rebind` (script API 28). New Basic projects get `Input/IMC_Default` and a FreeCamera that flies with a gamepad too. See Core, Multithreading, Project & Profiling.
- **Stand-alone editor (2026-12-10):** NoxEditor and NoxRuntime find the engine folder (`assets/shaders`, fonts, templates) themselves -- the folder they were started in, their own folder, or the repository above a build tree -- and work in it, so a double-click, a shortcut or Rider all work; the Output Log's first line names it, `--engine-folder=<path>` picks one. `cmake --install <build> --config Release --component NoxEditor` makes a folder with the editor, NoxRuntime, the C# engine API and the engine's assets that runs on its own (like a Godot download). See Core, Multithreading, Project & Profiling.
- **Start-up screen and hitch log (2026-12-10):** the separate *compiling shaders* window is gone -- the main window shows the start itself (NOXIOUSE, the step, a progress bar, the shader being compiled), drawn with clear rectangles only so it works while every pipeline is still building, and keeps answering the OS; the editor's project opening and NoxRuntime's game loading show their steps on it, and the last pipelines are finished with the screen up instead of freezing the first frame. A frame of the main thread over 100 ms writes a `Hitch:` line with where its time went (`core.HitchMs`). See Core, Multithreading, Project & Profiling.
- **Project creation for a real game (2026-12-10):** a redesigned Project Manager (Recent Projects / New Project pages, template tiles with a Details card), the Basic template with a world grid floor (1 m squares, 10 cm lines), a perspective camera and a FreeCamera fly script, name checks, nothing left behind when creating fails, `.gitignore` + `.gitattributes` (optionally Git LFS), the engine and format version in the `.nproj` (a newer project is refused), a scripts project without absolute paths (`Intermediate/Nox.Engine.props`), and your own templates (File > Save Project as Template). Render Quality and the C# checkbox left the dialog (Auto per GPU; scripts always made). New cameras start perspective. See NoxEditor, NoxRuntime & Sample.
- **Voxel finish (2026-12-10):** pixel-sharp textures (Content Browser > Texture Filter > Pixel (Nearest)), block textures on fallen pieces, pieces settling back into world blocks when they come to rest (multiplayer: placed by the server), corner shading on far coarse cells, block textures in the bounce-light probes and the Unlit view. See Assets & Streaming section 5.
- **Falling pieces in step across players (2026-12-10):** in multiplayer the server owns fallen voxel pieces -- their position, motion and voxels are replicated, so every window shows them land and get dug the same way; NoxEditor's Play and NoxRuntime log the renderer settings in effect for comparing their look. See Assets & Streaming section 5.
- **Click where the cursor is (2026-12-05):** C# `Input.MousePosition`, `Input.IsMouseInView` and `Camera.ScreenPointToRay` (script API 27) -- the ray through a pixel of the game's view; VoxelDigTest digs where the cursor points (the view's centre only during mouse look). See the C# API reference.
- **Diggable falling pieces (Voxel plan VX8 part 2, 2026-12-05):** a fallen voxel piece can be dug like the world -- the hole cuts its look and collision, a piece dug through splits in two, one dug away goes; in multiplayer every machine digs its own copy. C# `VoxelHit.VoxelCenter` / `Piece` (script API 26). See Assets & Streaming section 5.
- **Falling voxel pieces (Voxel plan VX8, 2026-12-05):** in Play, what a dig leaves unconnected to the ground drops as a physics body with the voxels' look (Voxel World > Falling Pieces); the same voxels on every multiplayer machine. See Assets & Streaming section 5.
- **glTF to voxels (Voxel plan VX9, 2026-12-05):** Import Model > Import As: Voxel Model (.vox) fills a glTF model with voxels (solid inside, colours from its textures, a 255-colour palette) and saves it as a .vox -- imported as a voxel mesh or stamped into a Voxel World. See Assets & Streaming section 5.
- **Multiplayer voxel rules (2026-12-05):** each player sees only the ores revealed to it (no more learning others' finds), and server scripts accept or refuse players' digs and builds (`VoxelWorld.EditFilter`, `EditApplied` with what a brush removed). See Assets & Streaming section 5.
- **The block look for voxel worlds (2026-12-05):** per-material block textures (Top / Side / Bottom, on the Voxel World card) and corner occlusion (faces darken towards solid neighbours, Voxel World > Corner Occlusion) for Brick Boxes, Compute Rays and Chunk Meshes. See Assets & Streaming section 5.
- **Voxel limits removed (2026-12-05):** bodies far from the players wait instead of falling through, endless worlds' edits compact, Voxel World renderer settings are saved, stamped worlds stream without hitches, a stamped model's footstep surface. See Assets & Streaming section 5.
- **Voxel fixes after the LOD / ray tracing test (2026-12-05):** Chunk Meshes get their own LOD distance (no ghost blocks for bricks), coarse meshing 3x faster, nearest parts uploaded first, fast-build BLAS for voxel parts, no holes in the ray tracing scene while parts are replaced. See Assets & Streaming section 5.
- **Voxels in ray tracing (Voxel plan VX7, 2026-12-05):** a voxel world drawn by Brick Boxes or Compute Rays is in the ray tracing scene as its chunk meshes (ray traced only): RT shadows, reflections, AO, GI and the path tracer see it (Renderer Settings > Voxel World > Voxels in Ray Tracing). See Assets & Streaming section 5.
- **Level of detail for Compute Rays (Voxel plan VX6, part 5, 2026-12-05):** the compute primary rays walk far chunks on the coarse bricks with the Brick Boxes' fade, so all three Voxel Primary Visibility choices have LOD. See Assets & Streaming section 5.
- **Level of detail for Chunk Meshes (Voxel plan VX6, part 4, 2026-12-05):** chunks beyond LOD Distance are one coarse mesh each (2^3 / 4^3 cells), meshed on their own worker task; level changes without holes. See Assets & Streaming section 5.
- **Endless voxel worlds without upload hitches (Voxel plan VX6, part 3 fifth fixes, 2026-12-05):** brick writes uploaded joined in one block (16-20 ms per streaming step gone, Brick Boxes too), voxel meshing threads below normal priority (no more main-thread stalls). See Assets & Streaming section 5.
- **Chunk Meshes skip the brick uploads, faster part meshes (Voxel plan VX6, part 3 fourth fixes, 2026-12-05):** no brick uploads while Chunk Meshes draw (16-18 ms hitches gone from each streaming step), clusters cut along the triangle order (~40% faster part meshes). See Assets & Streaming section 5.
- **Chunk Meshes load at full speed again (Voxel plan VX6, part 3 third fixes, 2026-12-05):** parts packed by parallel jobs with two batches in flight (the second fix's single job had slowed loading), the streaming worker twice as fast (border corners only), profiler scopes inside GPU Scene. See Assets & Streaming section 5.
- **Chunk Meshes stream without main-thread hitches (Voxel plan VX6, part 3 second fixes, 2026-12-05):** part uploads packed on a worker job (the old part drawn until the new one is there), streamed chunks re-mesh only their neighbours' facing parts, new profiler scopes. See Assets & Streaming section 5.
- **Voxel fixes (Voxel plan VX6, part 3 fixes, 2026-12-05):** LOD Distance in voxels (no ghost blocks in 1 m worlds), Chunk Meshes stream with smaller worker tasks and a triangle upload budget, the dig test script digs whole blocks in block worlds. See Assets & Streaming section 5.
- **Chunk Meshes in endless worlds (Voxel plan VX6, part 3, 2026-12-05):** streamed columns are meshed on worker threads (the same triangles as a full build); kept chunks under a dig now come back with collision. See Assets & Streaming section 5.
- **Voxel LOD levels fade into each other (Voxel plan VX6, part 2 fix, 2026-12-05):** no hard line where the detail changes -- a dithered cross-fade over half a LOD distance, blended by the temporal anti-aliasing. See Assets & Streaming section 5.
- **Voxel level of detail (Voxel plan VX6, part 2, 2026-12-05):** far chunks are drawn with 2x and 4x coarser bricks (Renderer Settings > Voxel World > LOD Distance, Show LOD): a 128 m world keeps 2.5x to 8x fewer brick boxes. See Assets & Streaming section 5.
- **Voxel edits and streaming redraw shadows and probes only where they change (Voxel plan VX6, part 1b fix 3, 2026-12-04):** moving through an endless world no longer redraws every shadow cascade and probe each frame; Stop writes back only the pages Play changed, however far you went. See Assets & Streaming section 5.
- **Endless voxel worlds: full frame rate while moving, quick Stop (Voxel plan VX6, part 1b fix 2, 2026-12-04):** the voxel cull lists keep their size (no new GPU buffers every frame); Stop writes back only what the Play session changed. See Assets & Streaming section 5.
- **Endless voxel worlds stream continuously (Voxel plan VX6, part 1b fix, 2026-12-04):** new land appears at the edge every frame instead of a 128 m block at once; only changed chunks go to the GPU; the first build is under a second. See Assets & Streaming section 5.
- **Endless voxel worlds (Voxel plan VX6, part 1b, 2026-12-04):** tick Endless on the Voxel World card: the world is generated around the camera and the players as they move and unloaded behind them, edits kept; solid within Collision Distance of them. See Assets & Streaming section 5.
- **Voxel edits reuse GPU space (Voxel plan VX6, part 1a, 2026-12-04):** the space an edit frees is reused a few frames later, so long digging sessions no longer end in a full repack (a one-frame blink); the groundwork for an endless streamed world (generated around the camera on worker threads; scenes use it next). See Assets & Streaming section 5.
- **Hidden ores in multiplayer (Voxel plan VX5, part 5, 2026-12-04):** with Hide Underground Content (on by default) players' games generate no ores; the server reveals one once it is exposed -- by a dig, or near a player -- so X-ray cheats see nothing nobody has reached. See Assets & Streaming section 5.
- **Debris when digging (Voxel plan VX5, part 4b, 2026-12-03):** every dig throws small pieces in the removed voxels' colours that fall, bounce on the voxels and fade -- on every player's screen, nothing sent over the network. See Assets & Streaming section 5.
- **Chunk Meshes follow voxel edits (Voxel plan VX5, part 4a, 2026-12-03):** digging and building work with Voxel Primary Visibility = Chunk Meshes: only the parts an edit changed are meshed again (a few milliseconds), the same triangles as a full build; Play shares the editor's meshes and Stop needs no rebuild. See Assets & Streaming section 5.
- **Dig and build together in multiplayer (Voxel plan VX5, part 3, 2026-12-03):** `VoxelWorld.Apply` in a networked game: a client's edit shows at once and goes to the server, which checks it (reach, size, rate: new fields on the Voxel World card), applies it and sends it to every player; refused edits are put back, late joiners get the edited world, and chunks that differ between machines are sent. See Assets & Streaming section 5.
- **Voxel Brush in the editor, edits saved with the scene (Voxel plan VX5, part 2, 2026-12-03):** dig, build and paint the voxel world while editing the level (V, settings on the Voxel World card), one undo step per click; the edits are saved in the `.nox` and replayed when the world is built (editor, Play, NoxRuntime). See Assets & Streaming section 5.
- **Dig and build in voxel worlds (Voxel plan VX5, part 1, 2026-12-03):** C# `VoxelWorld.Apply(brush)` digs holes, tunnels and craters and builds walls in Play -- deterministic brushes with rough edges; the picture, the collision and the sky light follow each edit, Stop puts the editor's world back. Test script `VoxelDigTest`. See Assets & Streaming section 5.
- **Walk on voxel worlds (Voxel plan VX4, 2026-12-03):** the voxel world is solid in Play and Simulate -- characters walk and climb its voxel steps, bodies fall onto it, rays hit it -- with watertight per-chunk collision built on worker threads (also on a dedicated server), and footsteps pick their sound from the voxel's material (Grass, Dirt, Stone). See Assets & Streaming section 5.
- **Dark caves in voxel worlds (Voxel plan VX3, part 3, 2026-12-03):** every brick carries a sky light (Minecraft-style light levels), and the ambient light underground fades with it -- caves stay dark even where the probes saw the outdoors. VX3 is complete. See Assets & Streaming section 5.
- **Voxel world in every view (Voxel plan VX3, parts 2b-2c, 2026-12-03):** pickable with a selection outline also with TAA / DLSS, drawn in the other viewports and the reflection probe captures, lit as meshes are. See Assets & Streaming section 5.
- **Voxel world in the irradiance volume (Voxel plan VX3, part 2a, 2026-12-03):** the Raster presets' probes capture the voxel world (Brick Boxes, Compute Rays), so it bounces light and is lit by its surroundings; a scene of voxels only gets its automatic volume. See Assets & Streaming section 5.
- **Quality presets in two families (2026-12-03):** **Raster Low / Medium / High** trace no rays at all, **Ray Traced Low / Medium / High / Ultra** are the hybrid renderer's rungs (Window > Project Settings > Rendering > Render Quality). Before, Low / Medium / High were all ray traced; old project names map to the new presets. See Renderer, Quality presets.
- **Voxel world casts the sun's shadow (Voxel plan VX3, part 1):** the brick boxes are drawn into every sun shadow cascade (depth only, walked along the light), with Brick Boxes and Compute Rays; the sun switches to shadow maps while such a world is drawn (ray tracing does not see those voxels before VX7). Point, spot, rect and disc lights with shadow maps cast voxel shadows too (part 1b); their flicker was the voxel draw relying on depth writes a previous pass could turn off (found with a self-check in Nox.log, *Voxel shadow check*), fixed. See Assets & Streaming section 5.
- **Voxel world, Chunk Meshes (Voxel plan VX2, part 2):** a third way to draw the voxel world -- **binary greedy meshing** (64-bit column masks, bitwise face culling, greedy merging per material; ~90 µs per 32^3 part) turns it into ordinary meshes on worker threads, drawn with shadows, ray tracing and picking like any mesh; meant for 0.5 - 1 m blocks. Renderer Settings > Voxel World > Voxel Primary Visibility > **Chunk Meshes**; **Measure All** compares all three ways in one click (report file + clipboard). See Assets & Streaming section 5.
- **Voxel world on screen (Voxel plan VX2, part 1):** a **Voxel World** component (Inspector > Add > Rendering) generates terrain around the origin on a worker thread, stamps a `.vox` model into it and draws it lit in the raster renderer. Voxel pixels go into the meshes' visibility buffer and depth, so meshes and voxels hide each other both ways and the G-buffer resolve shades them like any mesh. Two primary-visibility candidates to measure: **Brick Boxes** (surface bricks culled in the meshes' two phases, boxes drawn, voxels walked in the pixel shader) and **Compute Rays** (one ray per pixel through chunks, bricks and voxels) -- Renderer Settings > Voxel World. Not yet: voxel shadows (VX3), ray tracing (VX7), the block preset's chunk meshes. See Assets & Streaming section 5 and the manual page *Voxel World*.
- **Voxel world, CPU side (Voxel plan VX1):** chunks of 64^3 voxels in 8^3 bricks with palettes (2-byte fallback past 256 materials) and zstd encoding, the project's voxel material table (block textures for 1 m blocks too), a FastNoise2 terrain generator (heights, caves, surface materials; ore pockets in a secret layer) that generates the same chunks on every CPU (strict floating point, tested on SSE2 / SSE4.1 / AVX2 / AVX-512), a chunk index generating regions on worker threads, and `.vox` scenes stamped into the world. Offline only so far (NoxToolsTest, 16 checks); VX2 draws it. Libraries added as submodules: FastNoise2 + FastSIMD, zstd, unordered_dense. See Assets & Streaming section 4.

- **Emissive meshes in ReSTIR DI (steady lamp light in the hybrid renderer):** with **Direct Lighting: ReSTIR DI** every emissive triangle is an RTXDI light (`RTXDI/RTXDILights.slang`, one light module for all ReSTIR passes), so lamps and lit windows light their surroundings per pixel with a shadow ray instead of through the screen probes' samples. Also fixed: the light PDF texture was a half float that light powers in centimetre units overflowed (ReSTIR DI picked its local lights wrongly). User-tested on Vulkan: steadier light; about 3 ms more in the test room.

- **Async compute blocks split at the first graphics consumer:** the render graph splits a run of async-compute passes where a graphics pass needs only its first part, so the RT reflections (and the passes after them) run beside the screen-probe GI on Vulkan instead of waiting for it. Compiled; waiting for the user's Vulkan profile.

- **RT reflections no longer wait for the screen probes:** their hits read last frame's screen-probe GI (reprojected with last frame's camera), so with async compute the reflections and the passes after them run while the screen probes trace (before, the graphics queue sat idle 4-8 ms a frame in the hybrid profiles). A frame's delay in the indirect light seen in reflections. Compiled for both APIs; waiting for the user's profile.

- **DDGI: only the probes that update cost anything:** with **Probe Updates** at a half or a quarter, the probes that skip a frame no longer each run a fragment per ray and a blend workgroup (at a quarter over 3 cascades about 85 % of the 14,400 probes); the atlases are copied whole and only the updated probes are traced and blended. The same light as before. Compiled for both APIs; waiting for the user's profile.

- **Screen-probe GI / DDGI fix -- emissive textures at ray hits:** DDGI, ReSTIR GI and ReSTIR PT now read a hit's emissive texture (`RayHitEmission`, `ShaderHelpers.slang`), as the path tracer, reflections and the screen probes do. A `.vox` model's single palette material made DDGI see the whole room glowing, which turned Screen Probes (Lumen-style) white. Compiled for both APIs; waiting for the user's test.

- **Path Tracer Dispatch -- the path tracer as a compute shader:** **Renderer Settings > Path Tracing > Path Tracer Dispatch** picks the ray tracing pipeline or the same shaders as one compute shader with inline ray queries (`PathTracer/PathTracerCompute.slang`); both give the same image. Compute is the default on DX12, where the ray tracing pipeline hangs the GPU as soon as the path tracer is turned on (cause still open; Vulkan unaffected). User-tested on DX12: compute renders there.

- **MagicaVoxel `.vox` models (Voxel plan VX0):** drop a `.vox` into the Content Browser (NoxEditor): the **Import Voxel Model** window (Voxel Size, Pivot, Merge Faces, Combine Models) cooks it into static meshes with greedy-merged faces, exact palette colours (three 256 x 1 palette textures) and MagicaVoxel's metal, glass and emissive materials; scenes with several models, rotations and mirrors are placed as in MagicaVoxel; saving in MagicaVoxel updates the editor. Re-importing a model through the dialog now cooks the same asset again with the new settings (glTF too). See the manual page *Voxel Models (MagicaVoxel .vox)* and Asset Pipeline section 3.
- **Stylized Rendering & Full Material Graph Complete (Steps 4e–6, R1, R2):**
  - **Vertex & Pixel Graph Stages (4e–4h):** Added `Object Position`, `Object Bounds` (Center/Extent/Radius), `Transform` (Local/World/View/Clip), `Matrix` (Model/View/Projection + inverses), `Vertex Interpolator` (up to 4 float4 Customized UV slots with screen derivatives), per-vertex `Vertex Normal` / `Vertex Color` overrides, all **18 PBR lobe output pins** (Clear Coat, Sheen, Specular, Iridescence, Anisotropy, Transmission, IOR, Thickness, Attenuation, Diffuse Transmission, Dispersion), and pixel-stage inputs `Pixel Normal` (post-Normal pin), `Scene Depth`, `Pixel Depth`, and `Depth Fade`.
  - **Subsurface Shading Model & `Subsurface Color` Pin (R1):** Added `MaterialShadingModel::Subsurface` (`.nmat` `NMA7`, `SubsurfaceShading.slang`: GGX specular + wrap diffuse terminator tint + backlit transmission scatter + soft ambient scatter) and Material Output Pin 31 (`Subsurface Color`).
  - **`AO Light Affect` & `Pixel Depth Offset` (R2):** Added `AO Light Affect` (Pin 32, G-buffer `emission.a`, darkens direct light by material AO) and `Pixel Depth Offset` (Pin 33, conservative Reverse-Z `SV_DepthLessEqual` in the visibility buffer and shadow maps with ray-plane barycentric recovery).
  - **Hand-Written `surface()` in Material Shaders (Step 5):** `.slang` Material Shaders can define `void surface(MaterialGraphInputs i, inout MaterialGraphOutputs o)` standalone on any shading model (via **Surface Graph / Shader**) or alongside `light()` / `ambient()` on Custom Lit, with live hot-reload.
  - **Rendering Style Project Setting & Audit (Step 6):** `Project Settings > Rendering > Rendering Style` (`Physical` / `Stylized`, saved in `.nproj`) with an async **Non-physical materials** audit list and live Material Editor advisory.
- **Direct3D 12 Backend Parity (`--dx12` / `--vk`):** full Direct3D 12 parity across `NoxEditor` and `NoxRuntime` via `NoxRHI` with DirectX 12 Agility SDK `1.620.2`, `D3D12MemoryAllocator v3.3.0`, async compute, parallel command recording, and single-source Slang shaders (`NoxGpu.slang`) alongside Vulkan 1.4.
- **Native `NoxUI` Editor (ImGui Removed):** promoted the custom `NoxUI` editor to `NoxEditor` and completely removed Dear ImGui, ImGuizmo, and `imgui-node-editor` from the engine.
- **.NET 10 & Coral `320c90d` Modern C# Scripting:** upgraded `NoxScriptCore` and game scripts to `net10.0` with **atomic hot-reload** (old scripts stay alive if a reload fails), **`[Expose]` C# `enum` dropdowns**, **`[Expose]` C# properties** (`get`/`set` validation, auto `ReadOnly`, and live Play-mode sync/editing in the Inspector), and **`[Expose]` C# `event` (`System.Action`) UnityEvent-style Inspector wiring** (see `Facerun/Assets/Scenes/CoralFeatureTest.nox`).
- **Updated Vendor Stack:** Slang `2026.22.1`, Streamline `2.14.16`, NRD `v4.18.0`, JoltPhysics `v5.7.0`, Box2D `v3.1`, VulkanMemoryAllocator-Hpp `v3.5.0+1`, tinygltf `v3.1.0`, Tracy `v0.15.0`, meshoptimizer `v1.3`, and taskflow `v4.1.0`.
- **Faster translucent shader:** the forward shader's secondary-ray code is no longer inlined several times over (4.7 MB -> 1.2 MB of SPIR-V for its main entry point): graph saves and the editor's first start compile it much faster (measured: start-up 35 s -> 13 s, a graph save 45 s -> 21 s); a graph's shaders compile in parallel and the graph shows on opaque surfaces after a few seconds while the rest finishes; the ray tracing passes' mask variants are built in the background and swapped in without stopping the editor, and only when the Opacity Mask itself changed; slow GPU driver compiles are logged.
- **Material graph Local Position, Vertex Tangent / Bitangent, stage tooltips:** dissolves and patterns that stay on an animated character (Local Position, before skinning), the mesh's tangent frame, and every Material Output pin and input says whether it runs per vertex, per pixel or per light.
- **Material graph lighting (Custom Light / Custom Ambient):** a Custom Lit material can be lit by its graph instead of a hand-written Material Shader -- the new Lit Surface, Light and Ambient Light nodes feed the Material Output's Custom Light and Custom Ambient pins (toon bands, rims, hatching from nodes).
- **Material graph World Position Offset in ray tracing:** a mesh moved by its graph's World Position Offset (a wave, wind) is moved for ray tracing too, every frame: ray-traced shadows, reflections, GI and the path tracer follow it.
- **Material graph surface at ray hits:** the path tracer, ray-traced reflections and the GI bounces (screen-probe GI, DDGI, ReSTIR GI / PT) now show a graph's Base Color, Metallic, Roughness, Normal, Emissive Color and Ambient Occlusion (a tint, a texture, a glow) instead of the material's own values; only the passes that shade their hits rebuild on a surface edit.
- **Material graph Opacity Mask in ray tracing:** ray-traced shadows, reflections, GI, AO and the path tracer now cut a graph's Opacity Mask (dissolves, leaves) like the view and the shadow maps; the ray tracing shaders recompile in the background only when a mask changes.
- **Per-object material graph parameters:** give one object its own value of a graph parameter -- one enemy dissolving, one lamp glowing -- in the Properties panel (Material > Parameters) or from C# (`MeshComponent.SetScalarParameter("Dissolve", t)`, `SetVectorParameter`, `SetTextureParameter`), Unreal's dynamic material instance; the material asset stays shared.
- **Material graph World Position Offset:** a graph can move its surface's vertices -- wind, waves, breathing -- in the view, the shadow maps, the motion vectors and the editor's outline and picking; a Max World Position Offset Displacement keeps the moving surface from being culled (ray-traced use comes with step 4c).
- **Faster shader builds:** saving a material graph or Material Shader builds on high-priority threads (the editor's rendering no longer starves them); the editor's first start always begins with the slowest shader, the forward shader most pipelines share; every compiled shader file logs its time.
- **Material graph Opacity Mask:** a graph's Opacity Mask cuts a Masked material away per pixel -- leaves, fences, dissolves -- in the view, the shadow maps and translucent drawing (ray-traced use comes with step 4c).
- **Material graph:** Unreal's material graph -- a `.nmatgraph` (Content Browser > Add > Material Graph) with 45 nodes (textures, maths, parameters, Panner, Fresnel, Noise) into a Material Output; a material picks it in the Material Editor's Material Graph section and sets its parameters (one graph, many materials). Opaque and translucent surfaces, Opacity Mask and World Position Offset; ray-traced use comes later (see Material Authoring in the user manual and the Renderer page).
- **Custom Lit materials:** write a material's lighting yourself -- a Material Shader (Content Browser > Add > Material Shader) is a small Slang file with `light()` per light and `ambient()`, like Godot's `light()`; materials use it with Shading Model > Custom Lit, four parameters and two textures. Shadows, GI, reflections, outlines and TAA / DLSS keep working; saving the file rebuilds it live (see Material Authoring in the user manual and the Renderer page).
- **Post Process Volume and outlines:** post effects and outlines saved with the scene (Unreal's Post Process Volume: unbound or a box, priority), and outlines -- silhouettes and creases drawn before TAA / DLSS, optionally on toon surfaces only (see the Renderer page).
- **Shading models:** each material picks **Default Lit**, **Unlit** or **Toon** (bands or a ramp texture, a sharp highlight, a rim light) in the Material Editor, whose labels now use Unreal's names (Blend Mode, Opacity Mask Clip Value, Two Sided); plan for outlines and a material graph in `docs/Stylized_Rendering_And_Material_Graph_Plan_2026-11.md` (see the Renderer page).
- **Multiplayer:** server-authoritative sessions, replication with RPCs, client prediction and interpolation, relevancy and bandwidth budgets, physics and animation replication, lag compensation, multiplayer Play in the editor and Package Server (see Networking).
- **Engine console and Output Log:** commands and variables with access levels, the Output Log tab with a Cmd line, the dedicated server's terminal, `--exec` (see Console, Output Log & MCP Server).
- **MCP server:** AI assistants (Claude Code and other MCP clients) read, edit (undoable) and play the open scene, take screenshots and drive the game with input, build scripts, edit materials and graphs, run tests and package; a running game has the same server for itself (NoxRuntime `--mcp`), and multiplayer Play can give every other player one, reached through the editor (`runtime_call`) (see Console, Output Log & MCP Server).
- **Raster versions of the ray-traced effects** -- cascaded shadow maps (cached), a local-light shadow atlas, contact shadows,
  GTAO, SSR + reflection probes, relightable irradiance probe volumes + SSGI, froxel volumetric fog -- and the **Raster (All)**
  preset (see the Renderer page).
- **Post effects:** bloom, depth of field, motion blur, color grading LUT, vignette / grain / chromatic aberration / lens flares, CAS.
- **More async compute:** NRD denoisers, DDGI blends and the emissive light grid on the compute queue.
- **Levels:** streamed levels drawn once complete, volumes that follow every streaming source, and **sub-levels** edited together
  in the **Levels** window, each saved into its own file (see Scene, ECS & World).
- **Profiler:** save / load captures, spike frames, a memory graph and a GPU Transfer track.
