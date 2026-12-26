> History: the working list and progress log of September to December 2026, unchanged. Open work is in `docs/Backlog.md`, what was finished in `CHANGELOG.md`.

# Backlog -- one list of everything that is open (kept up to date; started 2026-09-26)

> How to use: pick an item, say its number/name, and it is built the way the plans say (phase gates: the user builds and tests, nothing is
> built by me). When an item is done, move it to "Closed" with the date. Details live in the plan doc named in each line -- this file is
> only the index. Newest decisions win over older notes.

## Open

Checked against the code on 2026-11-26 (`feature/custom-ui` at 5e91ce8): every item below is missing in the code. What was built and
tested since 2026-11-15 moved to "Closed" (the 2026-11-26 entry).

### Open -- can be built

- 2D (`docs/plans/2D_Systems_Plan_2026-12.md`): use every tool of Sprite Frames, Tile Set and Tile Palette by hand; test 2D on Direct3D 12; the look of its panels (`handoff.md`).

| # | Item | What the code has today |
|---|---|---|
| C1 | **Console leftovers** (`MCP_Plan_2026-11.md` §4): a per-project `Console.ini` run at start-up, the `~` console in NoxRuntime's game window (Unreal's), `[ConsoleCommand]` / `ConsoleVariable<T>` for C# scripts | The registry, the editor's input line, `--exec` and MCP's `run_command` (built and tested 2026-11-13). `Console.ini` is only named in a comment (`NetSession.h`); no console overlay in NoxRuntime; nothing console-related in NoxScriptCore |
| C3 | **Command line: work without a window** (the user, 2026-12-25). **Built:** import changed models and textures (`NoxEditor --import`, `--import-new`; 2026-12-25). The others need a pick of which. **Have:** NoxRuntime `--project --scene --windowed --window-size --d3d12 --vulkan --profile --exec --server --connect --mcp`; changed models are cooked again when a game loads them. **Godot 4.8** (`--help`): `--headless`, `--import`, `--export-release / --export-debug / --export-pack / --export-patch <preset> <path>`, `--script <file>` with `--check-only`, `--build-solutions`, `--quit-after <frames>`, `--write-movie <file>` with `--fixed-fps`, `--print-fps`, `--clear-shader-cache`, `--log-file`. **Unreal 5.9** (`UnrealEditor-Cmd <project> -run=<name>`): `Cook`, `ImportAssets`, `ResavePackages`, `CompileAllBlueprints`, `DerivedDataCache`, `DiffAssets`, `AssetSizeQuery`, `WorldPartitionBuilder`, `GatherText`, `pythonscript`; `-ExecCmds="Automation RunTests ..."`, RunUAT `BuildCookRun` for a finished game. **Suggested order for ours:** 1 import all changed assets, 2 package a game, 3 build scripts, 4 load every scene and report missing assets, 5 run a scene N frames, save pictures and times, quit |
| N6-L | **NoxServer target / Linux server** (`Networking_Plan_2026-11.md`, NET6): a dedicated-server build without the renderer, Vulkan / D3D12, DLSS / NRD, Slang -- NoxCore split into a core and a renderer library -- that also builds and runs on Linux | The dedicated server is NoxRuntime started headless (`Main.cpp` names it NoxServer); it links the whole engine |
| R12 | **Cook text assets at packaging** (saved 2026-11-14): scenes and prefabs cooked to binary the way world partition cells are (measure the start scene's YAML parse in a packaged build first) | Only world partition cells are cooked (`.noxcell.cooked`); scenes, prefabs, graphs, timelines and the mixer ship as YAML |
| M1 | **Material blend modes Additive and Dithered** (`Stylized_Rendering_And_Material_Graph_Plan_2026-11.md` §7: Opaque / Masked / Dithered / Translucent / Additive) | `AlphaMode` is Opaque / Mask / Blend; VFX renderers have their own additive mode, a mesh material cannot be additive |
| M2 | **Post Process Volume extras** (plan §9b): blending between overlapping volumes (weight, blend radius, priority), a C# API for the volume, the LUT file packaged with the game | One volume replaces the editor's settings; no blending, no script API |
| VX | **Voxels** (`Voxel_Plan_2026-11.md`, planned 2026-11-26): MagicaVoxel `.vox` models as meshes (props) and a 10 cm brick map for the world you dig, build and generate (voxel pass into the G-buffer: raster first, ray tracing later). Phases VX0 `.vox` import -> VX1 brick map CPU -> VX2 voxel pass (both visibility candidates) -> VX3 raster preset coverage -> VX4 collision -> VX5 brushes / network -> VX6 streaming + LOD -> VX7 RT preset | **VX0 built 2026-11-26, user-tested 2026-11-27** (`Voxel/VoxReader`, `VoxMesher`, `Asset/VoxImporter`; Import Voxel Model dialog; 31 offline checks; room / cars / knight look right). 2026-11-28: binary greedy meshing v2 chosen for world chunks -- VX4 collision, and the block preset's (50 cm - 1 m, Minecraft-style) chunk-mesh candidate in VX2 next to the DDA pass. **VX1 built 2026-11-28** (offline: chunks / palettes / zstd encoding, voxel material table, strict-FP FastNoise2 generator with public / secret layers, chunk index with parallel region loading, `.vox` stamping; NoxToolsTest 16 checks; chunk size 64^3 with 32^3 meshing parts, the user's decision). **VX2 part 1 built 2026-11-28** (Voxel World component; voxels through the visibility buffer; Brick Boxes and Compute Rays; user-tested on Vulkan + D3D12, a tie). **VX2 part 2 built 2026-11-28** (Chunk Meshes from binary greedy meshing; not yet run on a GPU). Open: the user's part 2 test, the choice with VX5 / VX6 worlds, VX3 onward |
| UI1 | **Editor UI overhaul** (`Editor_UI_Overhaul_Plan_2026-12.md`, agreed 2026-12-11): flat + rounded style, no blue, one look for every button, icons everywhere (Lucide SVG), Inter font, nothing below 13 px, no "..." labels; play bar only above the viewport; Project Settings / Input / Renderer Settings as flat category pages; Input edited in one screen (Godot-like). Buttons all neutral, red only in "Are you sure?". To try in the editor: category icons `mono` vs `color` | U0 built 2026-12-11 (Inter font in editor and games, Lucide SVG icons in NoxUI, no-blue theme colours, theme `settings:`); U1 built 2026-12-11 (icons on buttons, round shapes without edges, 16 px text, nothing under 13 px, no "..." / "+ " labels, underline tabs, red delete confirm, `UIKeyChip`, `UICategorySidebar`); U2 built 2026-12-11 (play controls and tabs in the viewports' top row, no document bar); U3 built 2026-12-11 (Project Settings: category list with search, flat pages); U4 built 2026-12-11 (Input page: actions and key chips per start context, "+" listens for a key, inline Value / Fires / Dead Zone / rebind / consume, assets written at once; `Input.Action("Jump")` finds `IA_Jump`); U5 built 2026-12-11 (Renderer Settings by category with NoxUI `UISettingsView`, switches, sliders with a value field, details greyed out instead of hidden); U6 built 2026-12-11 (asset editor Save buttons alike, no file name / unsaved text next to them, toast on save; the last blue selection / hover / info marks grey or white); user's first test 2026-12-12: controls hard to see, text ugly, selection, stretched drop-downs, Input page unlike the picture -> U7 built 2026-12-12 (see-through control greys, field edges, SemiBold / Medium text via the NoxUI style key `font`, solid grey selection, page max width 880 px, Hierarchy icons with only prefabs coloured, Input page as concept F); user's second test 2026-12-12: everything grey (see-through colours blend lighter on the sRGB window), Input page breaks when narrow, panels stretch, yellow folder icon -> U8 built 2026-12-12 (concept F's solid colours, inset look in cards and open rows, controls with a widest size and indented rows lined up, Input page wraps / hides TYPE / stacks when narrow, faded disabled groups, one-colour folder icon); user's third test 2026-12-12: uneven control heights, chip text not centred, endless tooltips, grey hard on the eyes, Inspector in three greys, tutorial text, pages at different scales -> binding `docs/Editor_Style_Guide.md`, concept sheets `u9-*.png` (darkness, Inspector, Project Manager, settings pages); the user picked flat controls, slider B and Inspector cards (`u9c-*.png`) -> U9a-U9c and U9d part 1 built 2026-12-12, not yet tested (theme layout keys, display scale, flat tones, slider field, settings windows 1400 x 900 on one centred grid with cards, Project Manager, Input page on theme classes, the Inspector in cards with component icons, X / Y / Z badges, asset fields, hex colours, switches, labels above editors that do not fit); user's questions 2026-12-17 (thumbnails, the eye) -> U9d part 2 built 2026-12-17, not yet tested (asset fields with a 64 px picture, list, Use Selected / Find, drag and drop; the Hierarchy's eye hides in the editor only; Hierarchy, Content Drawer, Output Log and asset editors on theme classes; docked panels' least widths); user's test 2026-12-17 -> U10 part 1 built 2026-12-17, not yet tested (Project Manager full width, X / Y / Z in the gizmo's colours, blue text selection, status tab underline, dark supersampled thumbnails); U10 part 2 picks: toolbar layout 1 with the play pill in the menu row, Material Editor left as is, panel contrast option 2 -> toolbar built 2026-12-17, not yet tested (play pill in the menu row, one tool strip under the tabs, a bar on every viewport with view / mode / Show / camera speed / resolution, World / Local gizmo axes); user's test of the toolbar 2026-12-17 (colours uneven, bright tab, text-heavy menus, Display Units in Edit, Create menu) -> U10 part 3 built 2026-12-17, not yet tested (one palette = option 2 with lifted panels and gaps, flat tabs, cards for camera speed / viewport options / layout, no Create menu, Display Units in Project Settings > Units, UTF-8 text measuring); U10 part 4 built 2026-12-17, not yet tested (Ayu Mirage flat: no gaps, soft 1 px lines, darker tab rows, full-height open tabs with a full-width underline, flat tool strip; pixels checked against the tokens); user's test: "almost perfect", menu row should be the dark band -> part 4 B built 2026-12-17, not yet tested (dark menu row, Hierarchy count on its tab and indent guides, Inspector flat sections, status bar icons / counts / Profiler + Render Graph / save state); fixed after the user's test: rounded open-tab corners (NoxUI clip radius only with a background), line under the menu row, component chips removed; user's test: buttons too bright, corners too round, Material concept approved -> U10 part 5 built 2026-12-17, not yet tested (controls in the fields' colour, 4 px corners like Godot, the Material window: toolbar, large draggable preview with shapes and Reset View, property filter, flat sections; after the user's test the sideways drag follows the mouse; preview lights built: key + fill of its own, L + drag, Preview Lights switch, thumbnails lit the same way; after the user's test the previews' own sky (ambient, reflections) and the Inspector's material in sections (`DetailsSections`); previews supersampled -- not yet tested); concepts picked 2026-12-17 -> U11 part 1 built 2026-12-17, not yet tested (Mesh window concept B with the preview's own LOD settings and Cluster LOD Level view, material slots on the mesh asset, skeleton sockets + Bone Socket Socket Name); U11 part 2 built 2026-12-17, not yet tested (Render Graph B grid, Profiler A lanes and table); U11 part 3 built 2026-12-18, not yet tested (World Partition A, Levels A, Mixer B, Graph A with minimap and zoom bar, Material Graph B with preview, Palette, Stats); user's test 2026-12-18: Mixer double-click said *No editor* (fixed 2026-12-18), Mesh window unpolished and unlike concept B -> U11 part 4 built 2026-12-18, not yet tested (Mesh window to concept B: tabs, menus, stats, formatted read-only transforms, tree ellipsis); user: Render Graph should follow Unreal -> U11 part 5 built 2026-12-18, not yet tested (Render Graph Timeline as RDG Insights; graph windows' undo keys on QWERTZ); U11 part 6 built 2026-12-18, not yet tested (Mesh window Save / Revert, animation bar, Morph Targets tab, Bounds / Collision; Timeline frame picker and real queue waits); user's test 2026-12-18 (Mixer effects invisible / clicks failing / Acoustics see-through, Mesh window known limits) -> fixed 2026-12-18, not yet tested (Mixer strips measured, slot menus, flat Add menu, scroll bar; unreadable mixer files kept; Mesh preview at node world matrices; shared skeleton holds counted) **2026-12-18, after the user's test (3):** C# scripts out of Assets (Option A: `Scripts/` beside `Assets/`, build in `Intermediate/Scripts/` + `Binaries/Scripts/`, old projects moved on opening, Facerun moved in the repo, Content Browser Scripts root, Project Settings > C# Scripts > Choose Folder; 88 project checks + real dotnet builds pass, editor not run here); the Mixer asks Save / Don't Save / Cancel on close (asset windows already did); opening another project shows the start's splash window with its steps. Old scenes' entities switched off by the pre-2026-12-17 eye: explained in the manual (switch them on in the Inspector), no code change. **2026-12-19, after the user showed Unreal's preview scenes:** the preview scene (Unreal's Preview Scene Settings) in the Material, Mesh, Animation Clip and graph windows -- floor with grid, one world-fixed directional light with a raster shadow map per preview view, an `.hdr` / `.dds` or procedural environment behind and as sky lighting, profiles local / shared (`Saved/Config` / `Config` PreviewSceneProfiles.yaml), the tab in the Material and Mesh windows and Window > Preview Scene Settings; not built: Environment Color / Intensity, Post Processing, `.exr`; syntax-checked, Skybox.slang compiled, not run on a GPU. Next in the agreed order: UI pass (splitters, one palette), Skeletal Mesh sockets / Curves, Montage editor, Physics Asset editor, skin binding and weight painting. **2026-12-19:** NoxToolsTest duplicate `main` link error fixed (`ModelInstance::NodeWorldTransforms` moved to `Scene/ModelNodeTransforms.cpp`, free of Scene / Application). **2026-12-19, second pass after the user's test (floor "garbage", "make it like Unreal"):** the floor is an Unreal-like tiled concrete slab made in code (`PreviewFloor`, look copied from the user's UE 5 screenshots; `RegisterEngineTexture` in the renderer for textures without a file), the default environment is `assets/EnvironmentMaps/modern_buildings_2_4k.hdr` (the user's file), Show Grid off by default; profiles confirmed by Epic's Skeletal Mesh Editor screenshot. Texture checked as an image on Linux; not run on a GPU. Open: the user saw textures missing in the editor previews / Details -- waiting for a screenshot. **Fix after the user's test:** black tops with the HDRI = HDR values above 65504 became infinity in 16-bit floats, NaN after the sky-light filters; clamped at load (counted in the log) and in EquirectToCubemap; Details texture slots use the renderer's texture lookup. Waiting for: the user's log line and a material with textures to confirm the Details issue. **2026-12-19, U12 (the UI pass, user: *Build this concept*):** Built 2026-12-19, not yet run in the editor: asset windows as docked panels in a dock space of their own (Material, Static / Skeletal Mesh, material / animation / audio graphs, Animation Clip, VFX; UI Studio's existing dock made closable with Reset Layout), toolbar **Window** button (panels with check marks, Reset Layout), tabs closed by X / middle click / right-click Hide Tab and reopened where they were, layout per kind in `Saved/Layout/<id>.nlayout`; tool panels' side columns (Content Browser folder tree, Mixer, World Partition, Profiler, Render Graph) with a draggable divider, width kept in `Saved/Layout/PanelWidths.txt`. NoxUITests pass (closable dock, fixed-pane splitter); editor files syntax-checked; layouts rendered in the CPU harness. The Mesh window's left panel is named Outline (it holds Skeleton / Nodes / Materials), not Skeleton Tree as in concept u12-3. Timeline and input windows have one body (nothing to dock). **Fixes after the user's test 2026-12-19:** first click after switching programs (SDL focus click-through), tooltips starting with ? (dangling string_view in NoxUI), Project Manager *Edited* line contrast, crash in SubmitParticles (component storages created on two workers at once; all pre-created). 2026-12-19 second test: stale thumbnails fixed; panel sizes, Animation / VFX overhaul, .ntex / sound opening, prefab as a tab, UI Studio layout open. 2026-12-20 — Modern Slate, brighter menu, axis badges and single live World Size after user review. [Workspace iterations](../plans/Editor_Workspace_Iterations.md) tracks the next steps. Timeline remains on demand in the proposed design. Unified Slate replaces the prototype after review. Shared surface tokens, full-height vector prefixes, units on hover, no World Size, one hierarchy count and right-side log counts.  Document workspace pass after feedback: shared scene, prefab and UI tabs, search and restore, floating geometry, stable strip origin and top indicators.  Switch between Stack and Navigator, lock the Inspector, favorite properties, search components and edit mixed Transform axes. Mesh and material previews stay visible at 40 px.  Pick or drop assets on aligned rows, open the full editors from thumbnails, and switch between Material Rows and Focused Material. Add is flat and asset search results use separated thumbnail rows. After testing, removed value-dependent widths, wrapping and label resets. Built inline XYZ badge resets and integrated field actions. Directional Light A has per-light Cast Shadows, Use Temperature and Temperature (K). Point Light A built with draggable numeric controls, attenuation, temperature, per-light casting and local shadow modes. Spot Light A built with linked cone angles, temperature and per-light shadows. Rect Light A built with temperature and shadow casting. Inspector reset A built. Disc Light A built with Source Radius, temperature and shadow casting. Color A and Environment Light A built with full swatches, Advanced and scalar Intensity. Reflection Probe A built with local offset and rotated HDR or DDS. Irradiance Volume concept only. |
| M3 | **Material Shader extras** (plan §9c): parameters by name in a hand-written Material Shader (only Parameter 1-4 today; graphs have named parameters), Custom Lit together with OIT | Not in the code |
| MS | **Music studio (Nox Studio)** (`Music_Studio_Plan_2026-12.md`): S2 SoundFont instruments, S3 Note Clip / Step Sequencer / Drum Kit / Mixer dB faders, S4 more STK instruments, S5 the studio program | S1 built (Flute node, instruments, songs, MIDI; NoxSongRender removed, NoxStudio replaces it); S3 Mixer dB faders, Note Clip and polyphony (Notes wire, Instrument node with Voices / Mode) built 2026-12-18; S5 part 1 built in VanKalanchoe/NoxStudio (first window: open / play / mix / export a song); builds on Windows (SDL3 configure error fixed, NoxStudio `6889866`); fix after the user's look: the window was not concept D -- rebuilt as concept D (graph with dials, docked node panel, Instruments, Mixer / Export; NoxStudio `b54e961`), the user confirmed it works on Windows; step 2a built: Piano Roll note editing, undo / redo, New Song, Add / Delete Track (NoxStudio `6f428be`); fix after the user's test: undo / redo keys swapped on QWERTZ (shortcuts read from the scancode; NoxUI `8d1165b` `TranslateSDLKey`, NoxStudio `22d36a7`); step 2b built: NoxAudio's Mixer node Volume (dB) / Mute / Solo per input with node type versions so old graphs keep their wires (NoxAudio `2004bc7`, `62d919e`; NoxStudio faders -80 dB = silent, `2807992`), waiting for the user's test; 2c (Note Clip, Step Sequencer, Drum Kit) waits for the user's answer on polyphony. Open: NoxEditor's graph windows and other panels take their keys (Ctrl+Z in a graph window) from the scancode too (`EditorLayer::OnKeyPressed` -> `ui.OnKeyDown(TranslateSDLScancode(...))`), so on QWERTZ a graph window's Ctrl+Z / Ctrl+Y are swapped (the editor's commands are not: `ChordOf` maps letters by the layout) |
| R13 | **Graphics memory the driver keeps for large shaders** (measured 2026-12-24, RTX 3070, Vulkan, every project): 3.4 GB held from the first GPU submit on, 70 MB of it the engine's. By leaving shaders out at start-up: the path tracer's about 1 GB (held even when path tracing is never switched on), the glass shader (`Material_TransparentLit_Mesh.slang`) about 1.4 GB, all others together 0.9 GB. Likely the driver's scratch memory, sized by the largest shader created | Path tracer: done 2026-12-24 (created when path tracing is first switched on, asked for by the user). Open: what makes the glass shader need so much, the look unchanged (2026-12-25: wait until the renderer work of the other session, TAA, glass and lamps, has landed: it changes the same shader; measure again then; same pictures before and after) |
| R14 | **A large blended sheet is missing in the path tracer** (seen 2026-12-24, a flat 8.4 km sheet, Alpha Mode Blend, opacity 0.72, without a Water component): the path traced image shows the sky colour in its place and no shadow on it, with both Path Tracer Dispatch settings; the normal renderer draws it | Open: cause not found. The winding is right and the instance passes the ray tracing scene's rules on paper; next: the same sheet with Alpha Mode Opaque, and a small one |
| R15 | **NoxEditor lost the graphics device once at start** (seen 2026-12-24 20:27, RTX 3070, Vulkan, VoxelWorld's `World.nox`, Raster High, 2 s after start, just after the first voxel world was built; Windows event nvlddmkm 153) | Open, cause not found: seven more starts ran clean, `NOXRHI_VK_DIAGNOSTICS=1` was on in them. That build also held unfinished light grid and shadow map work. Six starts of NoxRuntime with the finished light grid and shadow map work (2026-12-24 21:35) ran clean too; validating buffer reads needs a Debug build (`NOXRHI_VK_GPU_VALIDATION=1`), not done. If it returns: start with `NOXRHI_VK_DIAGNOSTICS=1` and keep the log. **It returned (2026-12-26, NoxRuntime, RTX 3070, Vulkan, VoxelWorld's `World.nox`, Raster High):** once at a normal start and at the first of twelve starts with diagnostics, whose report says: device fault, invalid write at 0x2009fd0000 (precision 4096 bytes), 0 bytes past the end of the buffer *Camera Draw Commands* (0x2009fceb70, 5264 bytes). `InstanceCulling.slang` stays inside that buffer by reading, so the write may belong to a buffer freed beside it; not proven |
| R16 | **Shaders compile in order of need** (the user, 2026-12-25): a shader many others wait for goes first, the material shader before all, so the rest does not wait for it | Vulkan and Metal: `Renderer` names one module to compile first (`Device::precompileShaderModules`: `Material_TransparentLit_Mesh.slang`), NoxRHI's pool takes jobs by priority, everything else in the order it was made. Direct3D 12 does nothing with the list. **Wanted:** the priority from the number of pipelines waiting for a module (counted, not typed in), what the first picture needs before what it does not, the same on Direct3D 12, and after a change of a shared file the shaders on screen first |
| R17 | **Direct3D 12 is slower than Vulkan** (64 against 104-108 FPS at the lab's firing desk, 2026-12-25). **On hold** (the user, 2026-12-25): no speed work on it until Microsoft's next shader model takes SPIR-V; until then it only has to run and show the same picture. Vulkan stays the main back end | Vulkan reads settings and instance data through addresses, Direct3D 12 copies them as blocks; not measured whether that is the whole cause |
| VX-T | **Voxel work not tested yet** (2026-12-25) | Voxel boxes and far land in ray tracing: never run on Direct3D 12 (the shaders compile), on Metal, or in a packaged game. A whole scene through the Import Model window (Import As: Voxel Model (.vox)): never clicked through by hand, the same converter ran from `NoxToolsTest --voxelize` |

### Open -- waiting for something from the user

| # | Item | Needs |
|---|---|---|
| N6-S | **Steam backend** (NET6): Steam Datagram Relay, lobbies, invites, `SteamGameServer` login for the dedicated server | The Steamworks SDK (downloaded with the user's Steamworks login), AppID 480 for tests, two Steam accounts |
| C9 | **Stair animations**: stairs up / down walks chosen when the floor under the feet is a stair (an `OnStairs` parameter and a stair state) | A character with stair clips (UAL's walk is made for flat ground: its feet land on every second step) |

### Proposed, not started (2026-11-12)

| # | Item |
|---|---|
| N1 | **Game UI (UMG-like):** a widget asset with a visual designer (canvas / horizontal / vertical / grid boxes, anchors and DPI scaling, text, image, button, slider, progress bar, list), bindings to script values, HUD and menus in the game, gamepad / keyboard focus navigation, animations of widget properties on the timeline. NoxUI (now the editor's UI) is the natural base |
| N2 | **AI navigation:** Recast navmesh baked from the level's static geometry (Nav Mesh Bounds volume, agent radius / height / slope / step), Detour path queries and path following, crowd avoidance (DetourCrowd), nav links for jumps / ladders, then Behavior Trees + Blackboard as a third node-graph domain |
| N3 | **Landscape:** heightfield terrain with sculpt (raise, smooth, flatten, noise) and paint tools, material layers blended by weight maps and tied to physical surfaces (footsteps, Jolt heightfield collider), LOD + streaming with world partition, foliage / grass scattering painted per layer |
| S1 | **Generated C# bindings for material parameters** (saved 2026-12-10 after comparing s&box's Borealis: each shader gets a generated C# class, so a wrong or renamed parameter is a compile error instead of a value that silently does nothing). Today a script sets parameters by name -- `MeshComponent.SetScalarParameter("Dissolve", t)` / `SetVectorParameter` -- and a typo only shows when the game runs. Would mean: per material graph / Material Shader a generated C# type with its parameters (names, types, ranges), regenerated when the graph changes, used through typed setters. On hold: the material / shader system may still change -- build it once that settles. |
| P2 | **Profiler capture on demand** (saved 2026-12-10, same comparison: s&box's F11 captures a lag spike at once, with CPU scopes, GPU timings, GC pauses and allocations, readable by AI agents). Today: **Window > Profiler** keeps frames only while its window is open (frame graph, timeline of the GPU queues and threads, scope table, slow frames kept apart, Save / Load `.noxprof`). Missing: a hotkey that saves the last few seconds as a capture at any time (also in NoxRuntime, without the window), .NET GC pauses and managed allocations in it, and an MCP tool to record and read captures. Not now. **Partly built 2026-12-23**: `stats.Profile [seconds]` and the MCP tool `profile` record every frame and name the slow ones; a key for the last seconds, GC pauses and allocations are open. |
| N4 | **Input actions + save games:** Enhanced-Input-like Input Action and Mapping Context assets (keys, gamepad, modifiers and triggers such as hold / double tap, rebinding in the game, saved per user) -- **input part built 2026-12-11** (engine `Key` codes, gamepads, actions / contexts / modifiers / triggers, rebinding saved per player, editors, C# API 28; not built: split-screen, chorded / combo triggers, a controls menu widget); **save games built 2026-12-11**: C# `SaveGame` slots (JSON of the object a script fills, backup, async save / load) and the player's settings `GameSettings` / `Settings.yaml`, script API 29; not built: saving entity state automatically, cloud saves |
| GS | **Generic Simulation, World-Building & Extensibility Systems** (`Generic_Simulation_And_World_Systems_Plan_2026-12.md`, architecture locked in 2026-12-15): genre-agnostic engine primitives + per-project extension boundary checked against UE5, Unity, Godot 4, and Bevy. Phases: **GS0** project extensibility hooks (`.nproj` modules, `ISimulationSystem`, `Editor/` scripts), **GS1** IEEE-754 fixed-timestep `SimScheduler` + sleep/wake ticking (server-authoritative `NoxNet`), **GS2** `GameplayTag` + `DataAsset` / `DataRegistry` + Layered VFS (`Base -> DLC -> Mods`), **GS3** component-owned 2D/3D `PlacementGridComponent` (+ world grid helper) & typed `SnapSocket`, **GS4** no-entity `InstancedMeshPool` GPU batches (**built 2026-12-24** as `InstanceBatches` / C# `InstanceBatch`; open: per-copy custom data and flags, CPU transform cost at 200k copies), **GS5** non-physics `SpatialHashGrid` + `ChunkField` scalar/diffusion maps, **GS6** `DistributionGraph` island/flow solver, **GS7** runtime `CommandHistory` / blueprint sub-graph snapshots / `OverlayPass`, **GS8** C# `NoxUI` `[CustomInspector]` / `[EditorTool]` & optional native `INoxPlugin` ABI |

### Ignore for now

| # | Item |
|---|---|
| B1 | ReSTIR DI broken, cause unknown (on hold: not needed now) |
| B2 | ReSTIR PT temporal artifact |
| B3 | ReSTIR light indices across light changes |
| B4 | Meshlet cone culling |
| PP1 | **Post effects** (bloom, DOF, motion blur, grading / LUT, vignette / grain / CA / lens flares, CAS): built 2026-11-05, untested; not wanted for now (`Hybrid_Renderer_Plan_2026-10.md` §10) |
| L4 | **Level transforms** (a sub-level's Offset / Yaw in the Levels panel): built 2026-11-06, untested; later |

### Outside this repository (NoxUI / NoxRHI)

| Item | State |
|---|---|
| NoxUI idle frames with callback-drawn widgets | The channel curves / curve editor fingerprint their paint every frame (0.07 ms idle on the gallery's Editor Widgets tab) |
| NoxUI cheaper UI shader | Low gain measured; low priority |
| NoxRHI D3D12 composite | A full-screen pass costs ~0.15 ms more than on Vulkan (fixed per frame; a PIX capture would show where) -- optional |
| NoxRHI D3D12 waitable swapchain | Lower latency while a window is held to the monitor's rate -- optional |
| NoxRHI non-blocking pipeline-build query | A call that says how many pool builds are left without waiting (today only `finishPipelineBuilds`, which waits): the engine's start could then run in the frame loop instead of drawing its start-up screen from the wait's callbacks (2026-12-10) |

## Closed (checked against the code 2026-10-30)

Built items many of which the user has not tested yet (marked "untested"); the plan docs hold the details.

- **2026-12-25 (fixed; tried by the user):** in NoxEditor a held mouse left the viewport and the game lost it: the guard of 2026-10-24 sat in the old UI's code and was lost with NoxUI. New: Shift+F1 takes the mouse from a playing game.
- **2026-12-25 (built; `NoxToolsTest` 1307 checks; measured in NoxRuntime; untested by the user):** the user saw flicker and a too bright / too dark
  lab beside Unreal and Godot. TAA without its flicker on thin bright lines (1.24 % of a still picture's pixels to 0.04 %), quality presets no longer
  force Auto Exposure on, Auto Exposure leaves out the darkest and brightest tenth as Unreal's histogram does (one pass instead of eight), the shader cache deletes binaries unused for two weeks. SSGI's long steps read a smaller depth (0.81 to 0.55 ms). Contact shadows at half the cost (lighting 2.95 to 2.57 ms).
- **2026-12-24 (built; `NoxToolsTest` 1295 checks; measured in NoxRuntime; untested by the user):** raster speed indoors. RTX 3070, Raster High,
  2560 x 1392 with DLSS Quality, a lab with 65 lights: 44 -> 74 FPS at the slowest place, 94 -> 121 from above. Light grid, kept local
  shadow maps, light probes that leave out characters / small dark things / what keeps moving, characters culled by their pose, half
  resolution SSGI, no ray queries in raster glass, DDGI cascades no longer indexed in the uniforms' copy (a quarter of the deferred
  lighting). Console: `render.Quality`, `render.Upscaler`; Nox Stats: *Last scene change*. Fixed on the way: glass drawn in two passes added
  what is behind it twice without ray tracing. The goal is 120 FPS (`docs/plans/Raster_Performance_Plan_2026-12.md`): about 6 ms of that place's 13.5 do not depend on the resolution. Next:
  local shadow maps in a still and a moving layer (1.1 ms: a character in a light's cone has the whole view drawn again), the interface's
  glow drawn only when it changes (0.5), the lighting shader (2.8). Without DLSS that place runs at 46 FPS.
- **2026-12-25 (built; `NoxToolsTest`; looked at in NoxRuntime on Vulkan and DirectX 12; untested by the user):** materials, lamps and glass
  faster with the same picture: the lab with all effects 13.4 -> 10.3 ms, Bistro (Raster High, no upscaler) 59 -> 81 FPS. Fixed: light probes captured
  glowing materials before their glow texture was loaded (much too bright until all probes were done); DirectX 12 with ray tracing ended the
  program (NoxRHI: a compute list asked for a graphics-only state).
- **2026-12-25 (built; `NoxToolsTest` 1329 checks; measured in NoxRuntime; untested by the user):** the firing desk 10.5 to about 9.4 ms (104-108 FPS, raster, no
  upscaler), the picture the same; Godot with the same effects taken turns: 6.0-6.3 against 8.5-8.7 ms. 120 FPS there is **still open**
  (`docs/plans/Raster_Performance_Plan_2026-12.md`, Fourth round; **Fifth round, the same evening: 8.5-8.8 ms, 113-118 FPS**; **Sixth round, Variable Rate Lighting: 118 and 122 FPS on average in two starts, DLSS Quality 150-175**). DirectX 12: 15.5 ms. Not checked yet: Bistro, trails of fast movement with TAA.
- **2026-12-25, open:** the same room in Godot takes 2.0 ms bare, ours 5.9 (`docs/plans/Raster_Performance_Plan_2026-12.md`, Compared with Godot); DirectX 12
  takes about twice as long as Vulkan there; a lamp's housing blocks its own light in our shadow maps (next, without making the lab brighter);
  a texture's Virtual Texture setting (Auto / On / Off, `TextureSpec.virtualTexture`) is in the asset registry only, the editor has no field for it;
  DirectX 12 hung twice at the start with an unfinished build of that day, not again in 23 starts since.
- **2026-12-25 (built; the look untested, the user checks it):** the sky takes the sun's full Intensity (it took 62 %, `Scene.cpp`
  `MakeSkyAtmosphereSettings`): sky, sky light and sun disc brighter in every scene with the procedural sky.
- **2026-12-24, later (built; `NoxToolsTest`; looked at in NoxRuntime on Vulkan and DirectX 12; untested by the user):** the raster performance
  plan's steps 1, 2 and 4, half resolution GTAO and SSR, fog cells by pixels, contact shadow steps by their length on screen, a faster DLSS
  model as a setting (**Model**: Best / Fast). The same place: 74 -> about 90 FPS with DLSS Quality (about 100 with the fast model), 46 -> about 62 without.
  Step 5 (work beside each other) was measured and brings nothing. The goal of 120 FPS is not reached at that place. Fixed with DirectX 12: the
  start (NVIDIA's driver ends the program at 64 rectangles in one clear), virtual texture tiles copied with the wrong row length (stripes, a hung
  card), the light grid's words read through a sum on a descriptor (no lamp light, a hung card in the fog). NoxRHI: `NOXRHI_D3D12_DEBUG=1`
  switches the debug layer on in any build.
- **2026-12-24 (built; `NoxToolsTest`; looked at in NoxRuntime; the editor's field untested by the user):** Volumetric Scattering
  Intensity per light (Light card, C# `LightComponent.VolumetricScattering`, script API 35) and a cleaner volumetric fog. Fixed: a project
  did not play ("script API version") when it was opened while the engine was being built: the program now takes the script library that came with
  it. Tested with a library of version 32 put in on purpose.
- **2026-12-24 (built; untested by the user):** first person view: **First Person** on the Mesh card, **First Person FOV** / **First Person
  Scale** on the Camera card, C# `Camera.FirstPersonFieldOfView` / `FirstPersonScale` / `ToFirstPerson`. Fixed: meshlets of skinned meshes were
  culled with their bind pose's bounds. `--background`: a program started by a tool takes neither mouse nor keyboard until clicked. Fixed (NoxUI): the interface's shader file next to the
  program was never renewed, so radial gradients, sharp pixel pictures and blurs of newer versions did not show. Fixed: a character
  whose animation graph names a clip that is missing stayed invisible for 5 seconds each time it was made.
- **2026-12-24 (built; `NoxToolsTest --gameui`; the editor's fields untested by the user):** screen effect of UI documents (Curvature,
  Glow, Color Split, Tear, Scanlines, Shade Behind), Post Process Volumes blend by Blend Weight, both from C# (script API 34: scripts
  build again when a project is opened). Fixed: tinted pictures in a UI were paler than text of the same colour (NoxUI). Manual:
  *Game UI: Screens, Glass & Glow*.
- **2026-12-24 (built; `NoxToolsTest --gameplay3d` 128 checks; the editor's fields untested by the user):** particle flipbooks with
  frame blending, sprites along their flight with Velocity Stretch, all of it in the Particle Emitter, the VFX editor and `.nvfx`
  (`VfxAsset::Save` used to drop texture, spin, lit, soft and curves). Manual: *Particles & Flipbooks*.
- **2026-11-26 (built and tested by the user; checked against the code on `feature/custom-ui`, 99 commits since 574dfe2):**
  - **R13 material graph and stylized rendering, complete** (`Stylized_Rendering_And_Material_Graph_Plan_2026-11.md`): 4e part 2
    (Object Position / Bounds, Transform, matrices), 4f (Vertex Interpolators, Vertex Normal / Color), 4g (the 18 lobe pins), 4h
    (Pixel Normal, Scene / Pixel Depth, Depth Fade), R1 Subsurface shading model, R2 Pixel Depth Offset and AO Light Affect, step 5
    hand-written `surface()` in Material Shaders, step 6 Rendering Style (Physical / Stylized) with the non-physical materials list
    (506a814, 2bc372f); the Custom Lit output (4c part 5), stage tooltips (4d) and 4e part 1 tested.
  - **VFX and volumes, complete** (`VFX_And_Volumes_Plan_2026-11.md`): GPU compute particles with Niagara-style modules (V1 / V2),
    trails, beams, decals, mesh particles, screen-space distortion, the graph's VFX nodes (V3), the unified `.nvfx` system, C# API and
    `Vfx.Spawn`, the Niagara-style VFX editor, MCP `create_vfx` (V4); OpenVDB `.nvdb` cooker, heterogeneous volume ray-marcher,
    local volumetric fog, half-resolution VRAM volumes, hardware Texture3D volumes and async prefetch (N1-N3) (180b55d -- 5e91ce8).
  - **The editor on NoxUI, ImGui removed** (`Custom_GUI_System_Plan_2026-11.md`): NoxEditorV2's panels, graph editor (G1-G4),
    Material / Animation Clip / Timeline editors, Prefab Mode and variants, Levels and World Partition, Mixer, Profiler and Render Graph,
    Renderer / Project Settings, Content Browser, Output Log, command system and rebindable keys, MCP server, packaging dialogs, then
    promoted to the editor (fbdf25f); every colour a theme token.
  - **Standalone libraries** (`Standalone_Libraries_Integration_Plan_2026-11.md`): NoxTasks, NoxMCP, NoxNet, NoxAudio, NoxUI and NoxRHI
    integrated and the in-tree copies removed (4aeb74b); the full Direct3D 12 backend across the editor and runtime (9e944fd); Coral /
    .NET 10 (enums, properties, events, live sync).
  - Earlier items now tested: **R10** AVBOIT, **E1** Output Log, **N5** template pictures, **R11** start-up time (parallel pipeline
    builds), **C4 / A5b** audio (physical surfaces, footsteps by surface, sequencer Audio track, graphs inside graphs, Curve node),
    **N7** MCP0-MCP5, **N6** networking NET0-NET5 and NET6 part 1 (N6-S and N6-L stay open), **C1** console core (its leftovers stay
    open).

- **2026-11-06 (tested by the user with the Quaternius UAL character):** C1 Jump / Fall states (At End of State transitions,
  VerticalSpeed; falling = not grounded and not rising), C6 IK Look At and Foot Placement (Two Bone IK still to try: C11), root
  motion (per-clip root travel blended like the pose; no teleport on Shift), blend space Smoothing Time and a constant turn rate.
  Fixed on the way: skinned import scale (inverse bind matrices), Animator parameters follow the graph's defaults unless overridden,
  parameters inside states, transition rule ID clash, Content Browser Duplicate and files moved outside the editor, Look At yaw / pitch
  limits with a fade behind, the character controller (no gravity while walking: no sliding down slopes; Unreal's floor test for
  IsGrounded: stairs down; stair smoothing; one jump per press), CameraFollow in OnLateUpdate. New editor features: state machine
  wires routed with right angles between pins, bone picker for bone-name properties, Active (Inspector box + Hierarchy eye, Unity's
  SetActive), physics collider overlay for every collider (inactive ones red, character capsules, mesh colliders, foot IK rays).
  C5 (Fox sizes) dropped: moot with the 1.8 m character. C11 Two Bone IK tested too (the hand reaches its target).
  P1 profiler extras tested (a capture saved and read back); the capture showed a ~26 ms "ImGui Build" spike every 2 s: the Content
  Browser walked the whole asset folder tree on the main thread every 2 s to see new folders -- now on an IO worker.
  C10 built: `Entity.Active` / `SetActive` / `ActiveInHierarchy` for scripts (script API 15).

- **2026-11-06 (tested by the user):** L1 sub-levels (Levels window: current level, visible, locked, Always Loaded / streamed, Move
  to Level, each level saved into its own file, Play copies them as edited; the scene's own primary camera stays the view; hierarchy
  Shift-click in display order). R11 more async compute (NRD shadows / reflections, DDGI blends, emissive light grid on the compute
  queue; Raster (All) 8.64 -> 8.16 ms GPU, 115 -> 121 fps); RS1-RS6 raster versions (shadow maps + cascade caching + local-light atlas,
  contact shadows, GTAO, SSR + reflection probes, relightable probe volume + SSGI, froxel fog); L2 a streamed level drawn once complete,
  L3 volumes use every streaming source (with the Play / Simulate crash fix: Jolt initialized before the collision group filter).
  H5 (denoising the transparent signals) dropped by the user.
  R10 (DLSS "WorldToScreenMatrix not invertible") dropped: reopened if it comes back. Raster colored translucent shadows: not wanted.
- **I2** `KHR_texture_transform`, normal / occlusion strength (2026-10-31); **M1** the missing material lobes (2026-10-31). Materials
  policy (decided 2026-10-31): Nox keeps its own glTF PBR model with OpenPBR as the reference for each lobe, no run-time material graphs

- **N4 World units and world tools:** U1-U6 built (cm world unit, grid, snap, ortho views, Measure tool, reference figure, import
  units, physics unit boundary) plus per-field unit display. U2 confirmed by the user; the rest untested. `Units_And_World_Tools_Plan_2026.md`
- **E1 Model size at import:** the import dialog shows Size W x H x D, a Source Unit combo, a wrong-unit warning and Fit to height (U4, untested)
- **E2 Rename more asset types:** built 2026-10-20 (textures, materials, meshes with companions, Reimport, Replace References)
- **F1-F14 (Future.md):** all built or answered. F2 content browser + material window, F3 animation player / sequencer, F5 four
  viewports, F7 runtime player + `RuntimeAssetManager`, F8 packaging (`.npak`, precompiled shaders), F10 basic shapes, F11 script
  mesh / jobs APIs, F13 particles + clouds, F14 stale registry cleanup: untested. F4 hybrid renderer: built except H5 (open above).
  F6 procedural sky: built, including night (moon, stars) and haze on forward passes. F9 stats overlay and F12 undo / redo: confirmed by the user.
- **Prefabs P1-P7:** built 2026-10-20 (P1, P5, P7 untested); P4 decided (Unity's rule), P6 closed by R2. `Prefab_Architecture_Plan_2026.md`
- **C2** script late / fixed update, **C7** sync markers, notifies, sockets, graph preview and the rest: built 2026-10-20 (untested)
- **C6** rename `.nmesh` -> SkeletalMesh: not done, by decision
- **I1 glTF features:** all handled (2026-10-31): `EXT_mesh_gpu_instancing`, `KHR_node_visibility`, vertex colors, morph targets
  (M1, M2), material variants, the default scene only, node extras -> Metadata, and `KHR_physics_rigid_bodies` complete: bodies,
  box / sphere / capsule (tapered) / cylinder (cone) / plane / mesh / convex colliders, materials, triggers, collision filters,
  joints (new Cylinder / Plane / Mesh Collider 3D, Physics Joint 3D, Collision Filter 3D components; compound bodies from child
  colliders). Tested by the user: vertex colors, morph targets, material variants; the rest untested. Mesh / material extras not
  imported by decision. `Engine_Architecture_Plan_2026.md` §5.8.2
- **C8** built 2026-10-31, untested:
  - **Per-entity material parameters** (Unreal's dynamic material instance parameters):
    - MaterialComponent `Parameters`: Base Color, Emissive Color / Strength, Metallic, Roughness, per slot or on all.
    - Such an entity draws with GPU material records of its own, refreshed every frame.
    - Edited in the Material section; saved with the scene.
  - **Material Parameter timeline tracks:** they write `SequencerParameters`, over the authored ones, kept after the timeline;
    previews restore them.
  - **Sub-Timeline tracks** (Unreal's Subsequence track): sections of another timeline (length, start offset, rate, loop), played on
    the track's target, nested up to depth 8, with the child's events.
  - **Variable node input pins** (Unreal's Add Pin): `NodeTypeDesc::VariableInput`, with + Pin / - Pin in the graph editor, and a new
    **Blend Poses by Int** node.
  - Offline tests in scratchpad `gstest/`: `subtimelinetest`, `varpintest` (the real compiler and evaluator), `matparamtest`.
  - **Not carried:** material parameters on a model instance's spawned nodes (not node overrides), and parameters in HLOD bakes.
- **I4** Import Into Level / static meshes of a file that also has a character: clips are now split by what they move (2026-10-31,
  untested). A clip that moves only the skins' joints and the armature above them stays with the skeletal asset; one that moves
  other nodes (a door, a fan) also goes to the static meshes and the level, which animate only those nodes. Before, any skeleton
  in the file kept every clip from the level. Offline test: scratchpad `gstest/clipsplittest`.
- **C3** Characters with several skins, or meshes under a joint, are one character entity (2026-10-31, untested). The cook merges
  the file's skins into one (Unreal's one skeleton per skeletal mesh): a joint shared with the same inverse bind matrix is one entry,
  and every skinned vertex's joint indices move into the merged list. An unskinned mesh under a joint (a sword in the hand) is bound
  to it rigidly (Unreal's Import Meshes in Bone Hierarchy): a model-space copy with weight 1 on that joint. `MeshImporter::UnifySkins`;
  offline test scratchpad `gstest/unifytest` (merged skinning equals each skin's, at rest and posed; the sword follows the hand).
- **I2** combining static meshes drops the node structure, lights, cameras and node animations: by design (Import Into Level keeps them)
- **I3** Import Into Level with skeletal models: built, untested (no glTF with two skinned meshes at hand)
- **R1** own TAA (2026-10-20), **R2** geometry streaming (2026-10-29, tested on Bistro), **R4** -> F9, **R5** camera-following DDGI
  cascades (2026-10-19)
- **R6 Streaming Virtual Texturing:** all phases built and measured 2026-10-30 (Bistro texture VRAM 680 -> 381 MB, same image,
  frame time unchanged). `Engine_Architecture_Plan_2026.md` §5.12.2
- **R7 Geometry compression:** 88 -> 36 bytes per vertex, cooked format v4, Bistro geometry 319 -> 161 MB; vertex indexing before
  clustering, Bistro re-imported (folder 4.21 -> 4.03 GB). §5.8.2
- **R8 Sparse geometry buffers:** Bistro 621 -> 319 MB committed (302 MB of VRAM back). §5.8.2
- **Tried and reverted:** R3 RT fallback LOD (holes in the path tracer); R9 Preserve Area for foliage (2026-10-30, no gain in the
  Bistro test, §5.7.2)
- **Rigid body interpolation:** tested by the user, works
- **E3 Balls roll for minutes (2026-10-30, untested in the editor):** not a damping problem. The 0.05 defaults are Jolt's own, in
  line with Unreal (0.01 / 0), Unity (0 / 0.05) and Godot (0.1 / 0.1); raising them slows bodies in the air too. What stops a real
  ball is rolling resistance, which Jolt lacks. Added the 3D one (as the 2D colliders have it from Box2D):
  - Sphere and capsule colliders have **Rolling Resistance** (default 0.05).
  - `JoltRollingResistance`, the physics system's contact listener, applies a torque of coefficient x radius x weight along the
    supporting contact normal against the rolling part of the angular velocity, never past zero.

  Offline with real Jolt (scratchpad `jolt/rolltest`), a ball at 5 m/s:
  - Before: still rolling after 180 s, 104 m away.
  - Default 0.05: stops in 10.7 s after 24.5 m; 0.01: 29.8 s, 57 m.
  - Matches theory (a = Crr g / 1.4) within 2% without damping.

  Other checks:
  - Spin in the air is unchanged.
  - On a 5 degree slope a ball rolls with 0.05 and holds with 0.1 (tan 5 degrees = 0.087).
  - A ball on a dynamic box settles.

## Done (recent)

- 2026-12-24: **Instance batches (GS4)**: `Scene/InstanceBatches` + C# `Nox.InstanceBatch` (many copies of one mesh without an entity each; `FromPrefab` leaves no entity -- the first version left one template entity per batch in the Hierarchy, fixed after the user's test); only moved copies sent; TLAS storage sized for capacity (8-10 ms stall per spawn, found in the user's belt test); GPU scene uploads join nearby records (200k copies: 23 -> 35 FPS). Measured in NoxRuntime with `--mcp` and `profile`; NoxEditor and D3D12 not tested.
- 2026-12-24: **Found in the user's factory game**: white flashes on belts = the unused-asset sweep unloaded material graph textures and instance batches' meshes while they were drawn (both counted now, also script-set graph textures and the subsurface texture); prefabs placed in a scene start in NoxRuntime (`Scene::OnRuntimeStart` spawns them first, `StartLateEntities` for later ones); abstract script classes are bases, not scripts.
- 2026-12-23: **Smooth and far voxel worlds**: `stats.Profile` / MCP `profile` (records every frame, says which were slow and why); the freezes while walking (near collision built on workers, shadow cascades scrolled, probe captures at a fixed rate, frame pacing, NoxRHI's texture pool kept for passes that run now and then); far land for kilometres (`FarLandDistance`, Voxel plan VX10).
- 2026-12-24: **Voxel graphics memory**: bricks packed with 0 / 1 / 2 / 4 / 8 / 16 bits a solid voxel (`VoxelGpuData` `AppendBrick`; 118 bytes a brick in the test terrain, 576 before), the geometry arena keeps idle pages while far land streams, `stats` and `profile` name graphics memory that is nearly full, the near collision builds on a quarter of the CPU's threads while the game runs.
- 2026-12-24: **Voxel boxes in ray tracing (VX11, was VX-R)**: the bricks are boxes in the ray tracing scene and the shaders walk their voxels -- 45 to 58 MB instead of 1.6 GB in VoxelWorld, path tracing and Ray Traced Ultra (46 fps) fit 8 GB; voxel versions of the ray shaders, mesh scenes run the old ones. Not tested: D3D12, Metal, a packaged game (Voxel plan 7a).
- 2026-12-24: **Whole glTF scenes as voxels (was VX-S)**: up to 2000 voxels a side in pieces, one palette, glass, lights and metal kept, made in the background; Bistro at 10 cm stands on a flat world in VoxelWorld (`Voxel_Plan_2026-11.md`, before section 7).
- 2026-12-24: **A voxel world's far land in ray tracing (was VX-F)**: path traced pictures and reflections reach the horizon (4 km: about 600 MB, only while something traces the scene); fixed on the way: compacted BLAS sizes went to the wrong meshes when fast builds were in the same frame (a hung GPU). Voxel plan 7a.
- 2026-12-23: **Water** (`WaterComponent`, `Water.slang`): underwater view, sunlight dimmed with depth, caustics.
- 2026-12-23: **World Generator for voxel worlds** (`Voxel_World_Generator_Plan_2026-12.md`): `.nvoxgen` asset with biomes by share, rivers,
  scattered `.vox` models, landmarks, caves and ores (secret layer kept); NoxEditor window with a live map whose biome borders are dragged.
  On the way: endless voxel worlds drew every sun cascade and probe again while streaming (`VoxelGpuState::Filled`): walking 30 -> 131 fps. Moving meshes draw over kept
  voxel shadow maps (`SunVoxelLayer`): 62 -> 95 fps with a character in view.
- 2026-12-23: 3D sound with hundreds of moving meshes: Embree ray tracing, narrow meshes only while they stand still (`Audio_Architecture_Plan_2026.md`, A4a); `Audio Engine Update` in Nox Stats.
- 2026-12-23: 2D systems (sprites, tilemaps, lights, camera, particles, physics), Tween / Timer / Rng, game audio with handles and music layers, 3D events for scripts, FPS counter; merged with the Inspector overhaul. Games made with the engine live in `GameProjects/`, ignored by git.
- 2026-12-26: **Voxel sky light through partly filled bricks** (pitch-black places under trees; `Gpu::BrickLightPaths`).
- 2026-12-26: **Cut trees fall in voxel worlds**: leaves (a generator's Leaf Colors) hold nothing up, and falling pieces go through
  them (`Voxel_Plan_2026-11.md`).
- 2026-12-25: **Taller things fall in voxel worlds**: Voxel World > Max Piece Reach (m) instead of the fixed 6.4 m; the search for
  loose parts walks down first, so what stands on the ground is settled early (`Voxel_Plan_2026-11.md`).
- 2026-12-26: **Repository cleaned**: Facerun, the games and unused old models are on the disk only; the engine builds and tests
  without them (`NoxEditor/CMakeLists.txt`, `Tests/Data/FlyCamera.cs`); `main` is the only branch.

- 2026-12-18 (waiting for the user's test): **Music step 2c, polyphony (option A)** -- a Notes wire from the Note Clip to the new
  Instrument node: one voice per sounding note, Voices (8, 1 .. 32), Mode Poly / Mono / Legato, oldest-note stealing with a 5 ms fade
  (JUCE's order, released notes first), release tails kept; songs without steals render bit-identical (NoxAudio `be09025`, `f94fadf`,
  `2d13b68`). NoxStudio plays chords, Voices / Mode on the instrument node (`7dec108`, `a78a179`, `40ca9dc`). NoxEditor: orange Notes
  pin, Music header colour, Voices clamped 1 .. 32 in Details. Fix during the work: an instrument graph playing itself made voices
  without end (now silent, one warning). NoxAudioTest and NoxStudioTests pass on Linux; not run in NoxEditor yet. Open: Step Sequencer /
  Drum Kit nodes; Legato does not return to a still-held note.
- 2026-12-18 (waiting for the user's test): **NoxStudio step 2b + undo keys** -- fix after the user's test: in NoxStudio Ctrl+Z redid and
  Ctrl+Y undid on a German (QWERTZ) keyboard (shortcuts came from the key's place; NoxUI `8d1165b` `TranslateSDLKey`, NoxStudio
  `22d36a7`). NoxAudio's Mixer / Stereo Mixer: Volume (dB), Mute, Solo per input; node type versions (`NodeTypeDesc::Version`,
  `GraphNode::TypeVersion`, `UpgradeGraphNodes`, `NodeGraphSerializer` writes / reads `Version`) so old graphs keep their wires
  (NoxAudio `2004bc7`, `62d919e`); NoxStudio's faders -80 .. +12 dB with a silent bottom (`2807992`). NoxAudioTest, NoxUITests,
  NoxStudioTests and a serializer harness pass on Linux; not run in NoxEditor yet.
- 2026-12-18 (fix after the user's test, waiting for their re-test): **Mixer double-click** -- double-clicking `Mixer.nmixer` in the
  Content Drawer said "No editor for Mixer yet"; it opens the Mixer window now (another `.nmixer`: a note naming the project's mixer).
- 2026-12-18 (waiting for the user's test): **NoxStudio step 2a** -- Piano Roll note editing (move, resize, draw, delete, box select,
  velocity lane, grid, scroll / zoom, keys), undo / redo for every change, File > New Song, Song > Add / Delete Track (NoxStudio
  `6f428be`). NoxStudioTests and headless renders with simulated input pass on Linux.
- 2026-12-18 (tested by the user on Windows: works): **NoxStudio window as concept D** -- the user found the first window was a track list, not
  the concept they picked; rebuilt: the song's graph (Note Clip, instrument node with dials, Mixer node with dB sliders / M / S, Output),
  the clicked node's panel docked under it (read-only piano roll, big dials), Instruments, Mixer / Export tabs (NoxStudio `b54e961`,
  NoxUI `cd7e829`). NoxStudioTests and headless renders pass on Linux.

- 2026-12-18 (waiting for the user's test): **Music step S1** -- the Flute audio-graph node (STK port, tuned within 3.5 cents), sample-exact
  `FireParameter`, built-in chip instruments and drums, `RenderSong`, MIDI import / export, the NoxSongRender tool (removed the same day: NoxStudio replaces it) and the music
  tests (pass on Linux). See `Music_Studio_Plan_2026-12.md`.

- 2026-11-26 (waiting for the user's test): **Path tracer black on Vulkan since the D3D12 backend commit (9e944fdd)** -- that commit
  moved the push constants of the path tracer's ray tracing stages (ray generation, miss, closest hit, any hit) from a global
  `[[vk::push_constant]] ConstantBuffer` to a `uniform` entry-point parameter, as it did for every compute / mesh / fragment shader;
  for ray tracing entry points Slang puts those in the shader record (`ShaderRecordBufferKHR`, checked in the SPIR-V), which the shader
  binding table does not hold: every stage read zeros, the ray generation returned at once (viewport 0 x 0), the image stayed black (and
  DLSS-RR, fed guides nothing wrote, showed reused memory). Now a global again (`PathTracer/PathTracerPushConstants.slang`: Vulkan push
  data, D3D12 root constants b0); the four stages compiled with Slang 2026.22.1 here: push constants, no shader record. User-tested
  on Vulkan 2026-11-27: the path tracer renders again. **D3D12 (NoxRHI 86b2b47, waiting for the user's test):** ray tracing pipelines
  were a stub there (a state object with no DXIL libraries, hit groups or shader config, bound with SetPipelineState -- the path tracer
  had never run on D3D12, nor in the in-tree NRI before NoxRHI); now real state objects (DXIL libraries, hit groups, shader / pipeline
  config, identifiers from ID3D12StateObjectProperties, SetPipelineState1), `maxPayloadSize` / `maxAttributeSize` (the path tracer:
  128 / 8, checked in its DXIL), and NoxRHI's `RayTracingPipeline` example (run by its CI on D3D12 WARP; it fails when its image is not
  written). The path tracer's four stages compile to DXIL libraries (lib_6_6, push data at cb0) with Slang + DXC here.
  User test 2026-11-27: NoxRHI's RayTracingPipeline example works on D3D12; Noxiouse's path tracer hangs the GPU on D3D12 (DEVICE_HUNG,
  DRED: DispatchRays of "Path Trace") -- cause not found yet (push data 228 bytes fits the 252 of root constants, one geometry per BLAS so
  the hit group index is the instance's 0 / 1, no TraceRay outside the ray generation, payload / attributes match the DXIL). The ray
  generation's two path loops now have a ray budget (4 x (maxBounces + 2)): a path its shaders never end can no longer hang the GPU, it
  shows as a wrong image instead (the next test tells which). User test: still an immediate hang (so not an endless path; no page fault
  recorded) -- next: a run with NOXRHI_D3D12_GBV=1 (GPU-based validation) in a scene with one cube.
  User test: a scene with one cube and no environment hangs too (DRED: DispatchRays; the other lists' "op46" is BEGIN_COMMAND_LIST,
  queued behind it; NoxUI's "Buffer Map" failure is the removed device). Checked without a GPU, all as the working NoxRHI
  RayTracingPipeline example: no unguarded 0xFFFFFFFF sky / importance index (miss, NEE, skybox), the SBT (upload heap, group
  indices = identifier order, 64-byte records), DispatchRays' regions, SetPipelineState1 + the global root signature and heaps
  (fillBuffer restores them), the push constants' DXIL offsets (0..228 = C++), one 128-byte payload in all four stages, no TraceRay
  outside the ray generation, every ray generation loop bounded, the TLAS instance fields (VK = D3D12 layout), one geometry per BLAS.
  Still waiting for the GBV run -- not feasible (start-up takes minutes with it); the user's runs did catch three D3D12 state bugs:
  mip chains built in place (Hi-Z, SSR Hi-Z, SSR history, refraction source, auto exposure, light PDF, environment importance,
  bloom down / up) read mip N - 1 while D3D12 held the whole texture in one state; and the SSR pass sampled the depth in
  DEPTH_WRITE -- in parallel recording a chunk learnt each resource's state from its first barrier, and a read the render graph
  needed no barrier for (already visible) left the chunk to learn the depth from Forward 3D's depth target, which the submission's
  fixup then applied before SSR. Fixed in NoxRHI 59dfbfb (mip-range barriers, read states combining on D3D12 textures, the render
  graph stating each chunk's first touches; informational debug messages logged once -- CheckFeatureSupport's came 773 times) and
  here (MipChainSourceBarrier around every in-place mip chain).
  Also checked for the hang, all clean: no implicit-derivative Sample in any path tracer stage; DXIL optimised (no debug flags);
  pipelines built synchronously on D3D12 and the table baked again after every swap (installRayTracingPassPipelines); no raw
  device address where D3D12 expects a descriptor-index BufferRef. Noted: none of the closest hit's 710 descriptor handles is marked
  NonUniformResourceIndex (undefined on other vendors; NVIDIA copes). Added the plain path tracer's Max Bounces (1-32, default 18)
  and Light Samples (0-4, default 1; 0: no NEE, the MIS weights 1, the sun's disc and rect lights added by every path) to the
  Renderer Settings, so the user can bisect the DX12 hang (1 / 0 leaves the camera rays and their first surface) without GBV.
  User test 2026-11-27: the hang comes at once whatever Max Bounces / Light Samples are. Checked again from the DXIL (Slang + DXC
  with the engine's options): payload 128 / attributes 8, push data 228 bytes at b0 (63 root constants), only the ray generation
  traces, every heap handle of the right kind, the D3D12 state object / shader table / DispatchRays as in NoxRHI's working
  RayTracingPipeline example -- cause not found. Built (waiting for the user's test): **Path Tracer Dispatch** (Renderer Settings),
  the same path tracer as one compute shader with inline ray queries (PathTracer/PathTracerCompute.slang, RayTracingPass::
  PathTracerCompute; the stages' work moved into shared functions pathTracePixel / pathTracerClosestHit / pathTracerMiss /
  pathTracerAlphaAccepts, the stages thin wrappers -- their DXIL unchanged in size; the compute shader 3.2 MB of DXIL text after
  tracePixelPath got one call site: two had inlined the closest hit twice), the default on D3D12. If compute runs on D3D12 the bug
  is in the ray tracing pipeline path (NoxRHI or the driver); if it hangs too, in the path tracer's shaders.
  Screen probes (Lumen-style) white over room.vox on both APIs, never right (user 2026-11-27, docs/hybrid.png vs docs/pathtracer.png):
  DDGIRadiance gave every hit the emissive factor x strength without the emissive texture -- room.vox is one mesh, one palette
  material, 3 of 256 entries emissive -- so DDGI saw the whole room glowing, and the screen probes read DDGI for their second bounce
  and their edge fallback. ReSTIRGIInitial and ReSTIRPTInitial / Temporal had the same omission. Fixed with RayHitEmission
  (ShaderHelpers.slang: factor x strength x the texture at its own UV channel, lod 0 as their albedo); compiled for both APIs,
  waiting for the user's test.
  Hybrid performance (user profiles 2026-11-27, docs/hybrid.noxprof 23.2 ms -> docs/hybrid-optimized.noxprof 13.6 ms after DLSS
  Performance and Ray Reconstruction off): DDGI under the screen probes was then the largest cost (3.8 ms). Probe Updates already
  traced a quarter / an eighth / a sixteenth of the cascades' probes, but every probe still cost a fragment per ray (1.84 M, ~70
  uniform loads each before returning) and a blend workgroup (copying its own texels). Now compact ray rows on frames no probe comes
  in (compactRays, ddgi_probe_of_row / ddgi_ray_row, the atlases copied whole first: "DDGI Keep Irradiance / Distance"); the same
  probes and light. Compiled for both APIs; the saving not measured yet (the async compute timings overlap the graphics queue's).
  User profile docs/hybrid-ddgi.noxprof: DDGI 3.8 -> 1.8 ms (radiance 2.16 -> 0.62); Screen Probe Trace 1.7 -> 5.4 ms (not this
  change: it runs alone on the GPU in both captures; G-Buffer +22 % and Emissive Power Sum x3 say another view / resolution -- the
  user moved the camera a little). Both captures: the graphics queue idle while the screen probes trace (3.8 / 7.6 ms) -- RT
  Reflections read this frame's screen-probe GI. Now they read last frame's (screenGIPrevious*, ScreenProbeGIDistance a history);
  compiled for both APIs, waiting for the user's profile from the same camera spot.
  User profile docs/hybrid-async.noxprof (Vulkan): 13.1 ms, but RT Reflections still started when the async queue's block ended --
  the DDGI blends and the screen-probe passes are one run of async passes, one block, one join. NoxRHI's PlanQueues now splits a
  run where a graphics pass needs only its first part (firstConflict); on D3D12 the TLAS rule keeps the screen probes joined before
  RTAO, so nothing changes there. Waiting for the user's Vulkan profile.
  The moving light in the room (user video 2026-11-28, still camera): 3-12 % slow waves where the red panel's light reaches the
  slats / floor only through the screen probes' emissive samples (64 per probe, RIS of 4), tile-sized and jittered, accumulated over
  24 frames. Advised: real lights (a Rect Light on the panel, lower Emission Scale) and Temporal Frames 48-64; per-pixel emissive
  direct light declined for now (its cost).
  User (2026-11-28, docs/20261128-0135-23.8770123.mp4: the green slits' light moving on thin pipes): build the emissive fix with
  RTXDI, check the existing ReSTIR DI against the SDK (the user gave up on it before). Built (waiting for the user's test):
  RTXDI/RTXDILights.slang -- one light module for every ReSTIR pass (index space: analytic locals, emissive triangles, infinite;
  triangles through EmissiveLights::sampleTrianglePoint; RAB_TranslateLightIndex -1 when the index space changes); emissive
  triangles as local lights with Direct Lighting: ReSTIR DI (UniformBufferObject::rtxdi*); screen probes / ReSTIR GI hits drop their
  emissive part then, reflection hits on the screen-probe GI sample an emissive triangle themselves. Audit findings: the light PDF
  texture was R16_SFLOAT -- light powers in centimetre units overflow 65504 to infinity and RTXDI's mip descent then picks lights
  wrongly (now R32_SFLOAT, sized to the light count); the temporal / spatial / final shading passes each had their own copy of the
  light bridge (now the shared module); the DI denoiser defaults to Off (raw 1 spp). Open: forward decals / transparent surfaces lose
  the emissive direct light while ReSTIR DI owns it; the screen-probe edge fallback (DDGI) still holds emissive light (a little double
  at edges).
  User test 2026-11-28 (Vulkan, docs/hybridrestirdi.noxprof): "looks more stable with ReSTIR DI". 11.7 -> 14.6 ms: ReSTIR DI 4.0 ms on
  the graphics queue (NRD DI 2.5 of it, spatial 0.45, final shading 0.5, temporal 0.34, presampling 0.4 with Light PDF Write 0.25).
  room.vox's one emissive material makes every triangle of the room an emissive triangle (most of zero power: never sampled, but
  in the PDF texture and its passes). Done (waiting for the user's profile): only the emitting triangles are RTXDI lights (the scan
  pass writes them with their count, emissiveEmitterListReference); NRD Reflections on the graphics queue while ReSTIR DI runs (the
  compute queue is the long path then; NRD DI there would have made it longer -- not done). Fixed with it: the emissive passes
  (trianglesMain / scanMain / buildMain) wrote through the uniforms' read references, invalid on D3D12 (SRV slots): now write
  references in PushConstantEmissiveGrid. docs/hybrid-ddgi-differentsettings.noxprof (other settings): 19.4 ms (screen-probe trace 10 ms, ReSTIR DI 7.7).
  User test 2026-11-27: compute renders on D3D12 (the same shading functions): the path tracer's own code is fine there; the hang is
  in the D3D12 ray tracing pipeline path -- the stages as DXIL libraries (Slang + DXC lib_6_6), NoxRHI's state object / shader
  table / DispatchRays, or the driver's ray tracing compiler. Not proven which. Open: reproduce in NoxRHI's RayTracingPipeline
  example (add an inline RayQuery and a large closest hit) or capture with Nsight Aftermath / PIX; until then compute on D3D12.
  White specks on edges with the screen-probe GI (Lumen-style): gone with room.vox's emission at 0, so the probes' emissive light
  samples -- a tiny, bright lamp's estimate is mostly zeros and rare huge samples, and an edge pixel takes one probe's. Each sample is
  now held to ScreenProbeEmissiveMaxMiddleGreys (8) x middle grey at the frame's exposure, as SSGI holds its hits
  (PushConstantScreenProbe's padding became the exposure fields). User test: D3D12 validation spam "SetComputeRoot32BitConstants ...
  Num32BitValuesToSet of 64" -- the fields were 252 bytes but the struct's sizeof rounds up to its 8-byte alignment (mat4, uint64):
  256, so every screen-probe pass lost its push data on D3D12 (the clamp never ran there). Fixed: the min / max EV share one uint as
  two half floats (248 bytes; every PushConstant struct measured, all <= 252; a static_assert guards this one). Specks still seen --
  retest on Vulkan, where the clamp did run.
  User test: specks on both APIs. The per-sample clamp was not the mechanism: an edge pixel with none of its four probes on its
  surface searched the 4 x 4 around and normalised what it found, so one far probe of weight 0.01 (a probe by the lamp) gave the
  pixel its whole light; with the camera jitter moving the edge every frame its history was rejected and only the loose "3x the
  DDGI fallback" cap applied (hence worse with fewer frames and with DLSS). Fixed: that search blends in the world-space GI by
  confidence ((sum + fallback x 0.05) / (weight + 0.05), ScreenProbeSearchFallbackWeight); pixels with real matches unchanged.
  NRD SIGMA shadow trails while the camera moves (Vulkan and D3D12, any DLSS setting, raw RT Shadow Mask clean; gone with SIGMA
  off). Cause: since the move to NoxRHI, Noxiouse never set NRD's denoising range, so NoxRHI's fallback 5000 applied -- 50 m in a
  centimetre project. SIGMA's blur and temporal stabilization return without writing any pixel beyond it, and the Denoised Shadow
  Mask is a transient render graph texture: every surface farther than 50 m kept an earlier frame's value (shadows stuck to the
  screen). The old engine code set NRDDenoisingRangeMeters (100 km) in world units. Fixed: Renderer::beginNRDFrame fills NRD's
  common settings once for all four evaluate functions, with that range (REBLUR / RELAX for reflections, GI and the path tracer had
  the same 50 m limit). Inputs also re-checked: velocity, matrices, view Z sign, normal encoding, penumbra packing, frame index.

- 2026-11-28 (offline only, nothing to see in the editor yet): **VX1 the voxel world's CPU side** (`Voxel_Plan_2026-11.md` §5 Built):
  `Voxel/VoxelTypes.h`, `VoxelChunk`, `VoxelMaterialTable`, `VoxelGenerator`, `VoxelWorld`, `VoxelStamp`; submodules FastNoise2 + FastSIMD
  (strict FP), zstd, unordered_dense; `Tests/VoxelWorldTests.inl` (16 checks in NoxToolsTest). Measured on the way: the default cave
  threshold 0.45 carved 20% of the underground (now 0.65, ~10%); depths in metres rounded to voxels (flooring made a 3 m layer 29 voxels);
  x86 builds of FastSIMD have no scalar level -- SSE2 / SSE4.1 / AVX2 / AVX-512 bit-identical. Real `.vox` scenes stamp exactly. Also:
  `*.log` ignored, `NoxEditor/NoxDx12.log` out of the repository.
  User build: NoxToolsTest did not compile (`McpTests.inl`: 'McpProtocol.h' file not found) -- the tests had not followed the MCP and
  networking code into their libraries. Fixed: `McpTests.inl` includes `<NoxMcp/...>` and uses the library's namespace `NoxMcp` (protocol
  types, `ToolAccess`, `McpServer`) next to the engine's `Nox::Mcp`; `NetTest.cpp` includes `<NoxNet/...>`. Both compile with the
  engine's flags (checked here; not run).
  User build: NoxToolsTest failed to link ("ZSTD_compress ... is not an import library"): vcpkg's zstd (a DLL build, KTX's dependency)
  is on the include path, and its header declares every function dllimport; NoxCore compiled against it but links the vendored static
  zstd. Fixed: `VoxelChunk.cpp` includes `NoxCore/vendors/zstd/lib/zstd.h` by a relative path (nothing on the include path can replace
  it), with an #error if `ZSTD_DLL_IMPORT` is ever defined.
  NoxToolsTest's results now also go to NoxToolsTest.log (the user's request: a file to send): the checks and section headers through a
  TEST logger on the engine log's sinks (console + file, in order with the engine's own messages, flushed every line); the last line
  names the file.
  User's first NoxToolsTest.log (Ryzen 7 5800X): the run stopped with 0xC000001D (illegal instruction) in the voxel determinism test --
  it forced each SIMD level, and FastSIMD only checks the CPU for "Max"; a forced AVX-512 ran on a CPU without it (Zen 3). Fixed:
  `VoxelGenerator` is invalid (Error() names both levels) when the forced level is above `FastSIMD::DetectCpuMaxFeatureSet()`; the test
  lists such levels as "not built / not on this CPU". Four older checks also failed: the Opacity Mask clip lost its `saturate` in
  506a8142 (restored in `MaterialGraph.cpp`; the ray tracing passes read it as a coverage), and three checks had not followed the code
  (13 ray tracing mask variants / 8 with surfaces since the compute path tracer, 34 Material Output pins since R1 / R2's pins).

- 2026-11-28 (not yet run on a GPU -- the user's test): **VX2 part 1, the voxel world on screen** (`Voxel_Plan_2026-11.md` §5 Built VX2):
  `VoxelWorldComponent` (Inspector > + Add > Rendering > Voxel World; saved with the scene), `Voxel/VoxelSceneWorld.*` (built on a worker
  thread: terrain region, stamped `.vox`, packing), `Voxel/VoxelGpuData.*` (GPU layout, surface bricks, per-chunk prefixes, the CPU copy of
  the ray walk), `Passes/VoxelPasses.cpp` + `Voxel.slang` / `VoxelCommon.slang`. Voxel pixels go into the meshes' visibility buffer and
  depth (`VOXEL_VISIBILITY_TAG`) and the G-buffer resolve shades them (`evaluateVoxelGBuffer`); the resolve now also runs for a scene
  of voxels only. Two candidates (Renderer Settings > Voxel World > Voxel Primary Visibility): Brick Boxes (two-phase culling, near list,
  conservative depth -- `SV_DepthLessEqual`, the plan had GreaterEqual) and Compute Rays (+ composite). UBO `voxelWorldReference`.
  NoxToolsTest +5 checks (21 voxel world checks). Open: the user's run and 1440p measurement, part 2 (block preset chunk meshes), VX3.
  User's first run (Vulkan): the world draws; Brick Boxes 0.55 ms against Compute Rays 1.01 ms (Window > Render Graph). Still to
  measure: 1440p and a grazing view along the ground.
  User's DX12 run: crash at the first frame ("RGPassContext::BufferWriteRef: buffer has no D3D12 UAV slot", the Emissive Triangles pass)
  -- not VX2: since 168017f7 the emissive light passes run in the hybrid renderer too (ReSTIR DI's emissive lights), and they write
  imported buffers through BufferWriteRef, which on D3D12 needs a descriptor slot the import never named (Vulkan uses addresses). Fixed:
  the four emissive buffers are imported with their read / write slots on D3D12 (`importStorage` in Renderer.cpp); no other imported
  buffer is written that way (the reservoirs are graph history buffers with pool slots).
  DX12 runs after the fix (user). The user asked for an export instead of copying numbers by hand: **Measure Both** (Renderer Settings >
  Voxel World; `Renderer::StartVoxelBenchmark`) runs both candidates, averages their GPU passes over 120 frames each and writes
  `VoxelBenchmark_<date>.txt` next to Nox.log, copied to the clipboard.
  First Measure Both reports (same view, render 1173 x 839): Vulkan Brick Boxes 0.469 / Compute Rays 0.633 ms, D3D12 0.646 / 0.524 ms --
  the winner flips with the API, both cheap; the choice waits for VX5 / VX6 worlds (plan §5). New item to look at: the D3D12 frame is
  ~44% slower than Vulkan in the same scene (G-Buffer 0.226 vs 0.133 ms, Hi-Z Build 0.081 vs 0.032 ms) -- not voxel-specific.
- 2026-11-28 (not yet run on a GPU): **VX2 part 2, Chunk Meshes** -- binary greedy meshing (`Voxel/VoxelChunkMesher.*`, ~90 µs a 32^3
  part offline after replacing the per-voxel gather with brick occupancy masks + bit transposes) and the world drawn as ordinary meshes
  (`Renderer/VoxelChunkMeshes.*`: worker-thread build, memory StaticMeshes per part, vertex colours, registered from SyncGpuScene).
  Renderer Settings > Voxel Primary Visibility > Chunk Meshes; Measure All (three candidates, compared by GPU frame). NoxToolsTest +1.
  User's first run: 1398 parts, 495,639 quads built in 73 ms -- but holes everywhere: the T-junctions greedy merging leaves (the
  rasterizer leaves pixel gaps along an edge with a neighbour's corner in its middle). Fixed: every quad corner of all parts in a
  `VoxelCornerSet`, each edge split at the corners on it (fan around the centre), all parts on one position origin. NoxToolsTest checks
  the whole world mesh is watertight (0 unmatched directed edges; 47,732 before). +34% triangles.
  User's second run (screenshots): still holes -- every face but the grass missing, in the pattern of the dirt faces brick boxes show.
  Cause: each part was registered with `MeshComponent`'s default SubmeshCount 1, so only its first surface class (the grass) drew.
  Fixed: registered with SubmeshCount = UINT32_MAX (every submesh).
  Works now (user). Measure All, Vulkan: 10 cm -- Brick Boxes 4.045, Compute Rays 4.238, Chunk Meshes 10.838 ms GPU frame (1.47 M
  triangles); 1 m -- 4.087 / 4.120 / 13.612 ms (4.95 M triangles). The chunk meshes' listed passes explain ~0.6 ms of their extra
  6.8 ms: the rest is in passes the others do not run (shadows, ray tracing as meshes). The report now has a "Passes whose time differs"
  table (every GPU pass, all three candidates side by side) so the next run shows where.
  The table (2026-11-29): the extra time is RT Reflections + NRD (instead of SSR: a scene without meshes has no TLAS), the Raster Probe
  Volume's captures and heavier lighting -- features the meshes switch on, not their drawing. Drawing alone: Chunk Meshes ~0.75 ms
  (10 cm) / ~0.95 ms (1 m) against Brick Boxes 0.39 / 0.58 ms. All three kept switchable (plan §5).
- 2026-11-29 (not yet run on a GPU): **VX3 part 1, voxel sun shadows** -- per cascade a voxel cull (cullMain phase 2) and the brick boxes'
  sun-facing faces drawn depth-only with a walk along the light (`brickShadowFragMain`); cascade cache invalidated by voxel world
  changes; the sun uses shadow maps while Brick Boxes / Compute Rays draw a world (RT cannot see them before VX7); shadow maps also in a
  voxel-only scene. Next: local lights, probes, extra views, outline, sky visibility.
  User build: IrradianceVolumePasses.cpp did not compile (addSunDepthPasses has a second caller, the Raster Probe Volume's sun map, which
  the syntax check had not covered). Fixed: the light direction is passed in (not read from the camera cascades, which may not have run
  that frame), the volume's map draws the voxels too and redraws when the voxel world changes; every Renderer/*.cpp checked since.
  User: works on both APIs. Then **VX3 part 1b, local lights' voxel shadows** (not yet run): a voxel cull per shadowed light from its
  position (cullMain useEye, near list) in one pass, its bricks drawn into each of its atlas tiles (shadow mode 2, near bricks all
  faces); local lights take shadow maps while Brick Boxes / Compute Rays draw a world.
  User's video: rect / spot light voxel shadows flicker (Brick Boxes, Compute Rays; Chunk Meshes fine). First fix: the slope bias by
  hand in voxel_brick_shadow_depth (Slope Bias x texel x tan, at most 4 texels) -- kept, but video 2 showed no change. Real cause: the
  voxel counts buffer was declared IndirectRead only while the task / mesh shaders read it too (voxel_list_count), so on random frames
  they read a stale count of 0 and the light's voxels were missing from the atlas. Fixed: every brick draw (camera, sun, local) also
  declares a shader read of the counts. User's run 2026-12-03: still flickers (DX12 too); parts vanish at some camera positions.
  Video frames: voxel casters near the light missing from the map on some frames. A self-check now logs per light the GPU's
  early / near counts, the CPU's expected counts and the atlas tile's caster coverage ("Voxel shadow check" in Nox.log). The user's
  run: counts steady and right, the tile empty or full from frame to frame -> the voxel draw relied on depth writes a previous pass in
  the same render graph chunk could turn off. Fixed 2026-12-03 (setDepthWriteEnable in the atlas pass); not yet re-run.
- 2026-12-03: **Low preset crashes on DX12** (CommandList Close E_INVALIDARG; debug layer: ResourceBarrier invalid flags 0x80 for a
  compute command list). Not voxel code (the crash came before the world was built). Low turns on RT shadows -> NRD Shadows on the
  async compute queue; NoxRHI's D3D12 fixup list for a compute chunk transitions from a state with PIXEL_SHADER_RESOURCE. Found: the
  DDGI Keep Irradiance / Distance passes copy last frame's atlases (CopySource) on async compute while the lighting reads them in pixel
  shaders; the pre-fork release gave them the shader read state only. Fixed in NoxRHI ff8a596 (release into every read state the block
  needs, read states widen a chunk's first-use state, the fixup leaves an already-readable resource alone on both queues); Noxiouse
  points to it. Not yet run on DX12.
- 2026-12-03: **Quality presets in two families** (the user: "why is Low ray traced"): Raster Low / Medium / High (no ray tracing),
  Ray Traced Low / Medium / High / Ultra (the old Low / Medium / High / Ray Traced (All)). Raster High = the old Raster (All) without
  RT reflections (SSR). Old names in .nproj files map to the new presets (Renderer::ParseQualityName). Not yet run.
- 2026-12-03: DX12 world grid: lines stayed after turning the grid off and piled up when it came back on; gone after a restart and not
  seen again (the user will report it if it comes back). Ruled out by reading: the Post Process clear + full redraw of Scene, the present
  clear, Renderer2D's per-frame data, the RTV heaps (per command buffer). If it returns: a Debug build's D3D12 validation lines + screenshot.
- 2026-12-03: **VX3 part 2a, voxels in the irradiance volume's probe captures** (Raster presets): addVoxelPointCulling shared by local
  lights and probes, brickCaptureFragMain / brickCaptureNearFragMain, voxel-only scenes, automatic bounds over the surface bricks,
  recapture on a new voxel revision. Not yet run.
- 2026-12-03: **VX3 part 2b, voxel picking and selection outline** with a jittered editor camera (Stable Entity/Depth + selection mask);
  voxelCameraLists() shared. Not yet run.
- 2026-12-03: **VX3 part 2c, voxels in extra viewports and reflection probe captures** (voxelForwardFragMain through the split
  shadeSurface; brickUnlitFragMain for unlit views). Not yet run.
- 2026-12-03: **VX3 part 3, sky visibility (dark caves)**: Gpu::ComputeSkyLight + voxel_sky_visibility in the deferred and forward
  ambient; NoxToolsTest check (closed cave 0, shaft 15/14/13, partial cap blocks). VX3 complete; the user tested VX3 (parts 2a-3)
  on 2026-12-03: works.
- 2026-12-03: **VX4, voxel collision + footsteps** (VoxelCollision, JoltVoxelShape, IPhysics3DScene::SetVoxelColliders,
  Scene::UpdateVoxelWorld headless, Play waits for the collision, GetPhysicalSurface by voxel material); NoxToolsTest "voxel collision"
  + "voxel collision in Jolt" (rays, dropped boxes, a character over chunk seams and a step, 40 materials). Not yet run in the editor.
- 2026-12-03 (user report): **Vulkan device lost after Create > Shapes > Cube in Voxel.nox** (Debug, Raster High); DX12 the same steps
  run fine, Chunk Meshes too. The DX12 run showed a D3D12 validation spam *DrawInstanced: primitive topology UNDEFINED* (start-up
  scene): Scene Outlines and OIT Composite draw with a vertex shader and nothing set input assembly in their chunk (Vulkan validation
  had reported the same as *vkCmdSetPrimitiveTopology / vkCmdSetVertexInputEXT never called*). Fixed: applyCommandBufferBaseline
  sets vertex input, topology and primitive restart. Whether that was the Vulkan device loss is not yet known -- waits for a Vulkan
  retest. Retest: DX12 spam gone, **Vulkan still crashes**. Likely an out-of-range buffer-address read (D3D12 reads through bounds-checked
  descriptors and gets 0, Vulkan faults -- NoxRHI README) in a path that first runs with a mesh in a voxel scene. NoxRHI fe8b3d1 adds
  GPU crash diagnostics (checkpoints per pass on NVIDIA, VK_EXT_device_fault addresses mapped to named buffers, buffer debug names,
  NOXRHI_VK_GPU_VALIDATION / NOXRHI_VK_DEBUG_PRINTF); the engine names its voxel buffers. The user's Debug run printed the report:
  an invalid read at address 0. Cause found: the irradiance probe capture (VX3 part 2a) reused one MeshletDrawCursor for a probe's
  six faces; drawVoxelPointBricks bound the voxel capture pipelines, and from face 2 on drawMeshletBucket skipped the bind
  (cursor.boundPipeline still the capture pipeline) -- the meshes ran the voxel shaders on meshlet push data. Fixed (boundPipeline
  reset after the voxel draw; the local light shadows' six point-light views had the same bug); drawMeshletBucket now binds before it
  pushes. NoxRHI 9e8a697: the report's markers name passes and shaders (driver automatic checkpoints off). User-tested 2026-12-03:
  Vulkan works; VX4 user-tested the same day (falling boxes in Simulate, the character walking on the voxels).
- 2026-12-03: **VX5 part 1, digging and building from scripts** (VoxelBrush, VoxelSceneWorld::CloneForEditing / Apply with spare GPU
  capacity and a triple-buffered table upload, sky light on a worker thread, VoxelCollision::Update incremental and exact,
  Scene::ApplyVoxelBrush, C# Nox.VoxelWorld, script API 24, VoxelDigTest.cs); NoxToolsTest "voxel brushes", "voxel world editing",
  "voxel collision after edits". Not yet run in the editor (C# not compiled offline: no .NET SDK in the build container).
  User-tested 2026-12-03: digging works. Asked: (1) a dig removes a whole 40 cm blob -- intended (the hand tool, DigRadius);
  (2) it digs at the view's centre, not under the cursor -- C# has no cursor position or screen-to-ray API yet: add
  Input.MousePosition (game-view pixels; the editor maps the UI mouse minus the viewport's top-left, NoxRuntime the window) and
  CameraComponent.ScreenPointToRay, then VoxelDigTest aims at the cursor (deferred by the user until the phases are done).
- 2026-12-03: **VX5 part 2, the editor's Voxel Brush and saved edits** (Voxel/VoxelEdits: edit log with chunk snapshots, terrain
  hash / seed / voxel size, zstd + checksum, scene key VoxelWorldEdits, replay in the world's build, compaction; VoxelBrushTool, the Voxel
  World card's Voxel Brush section, command V, Scene::ApplyEditorVoxelBrush with copy-on-first-edit and SetAppliedEdits; a two-world
  cache for undo / redo / reopening); NoxToolsTest "voxel saved edits". Not yet run in the editor. Limit: undo past the first edit
  after opening rebuilds the world (seconds).
- 2026-12-03: **VX5 part 3, voxel edits in multiplayer** (Voxel/VoxelNetSync: client prediction, the server's checks -- reach, size,
  rate; the Voxel World's Max Edit fields --, numbered edits with chunk hashes, refusals answered with the server's chunks, late joiners
  get the edited chunks and every hash; VoxelSceneWorld::ReplaceChunks, ApplyBrush chunk filter; NetReplication message types 64-69,
  early messages kept until the client's scene is set; Scene::EditableVoxelWorld / OnVoxelWorldEdited; C# VoxelWorld.Apply routed
  through it; the content checksum covers the engine's message layers). NoxToolsTest "voxel network edits". Not yet run between
  NoxEditor and NoxRuntime. Open: a server-side C# hook to check edits against game rules.
  User test 2026-12-03 (Vulkan): the client got the server's world (0 chunks differed: generation identical across the two
  processes); its digs were refused by the reach check (Max Edit Reach not 0, the DigCamera is not a networked player -- as
  designed). The NoxRuntime window showed garbage until resized: it was created at 1920x1080 and then shrunk to its tile
  (--window-size) while the renderer, the scene and the voxel world started -- a swapchain / render target / DLSS rebuild in
  those frames. Fixed: NoxRuntime creates the window at its tile size and position (Main.cpp); not yet confirmed. If it
  persists, the next suspect is a render-resolution change during the voxel world's first upload.
- 2026-12-03: **VX5 part 4a, Chunk Meshes after edits** (Voxel/VoxelMeshState shared by the collision and the chunk meshes;
  VoxelChunkMeshes per-part slots, edited parts re-meshed and swapped, copy-on-write sharing with Play, edits wait for a build reading
  the world; refusals with Chunk Meshes removed). NoxToolsTest "voxel chunk meshes after edits" (every part equal to a full build).
  Not yet run in the editor.
  User test 2026-12-03: building made other parts vanish (holes in the floor) -- an edited part's old mesh was freed while its
  instances were registered (UnloadMeshGeometry frees them in the GPU scene) and then removed again: instance ids freed twice, reused
  by other parts. Fixed: instances removed before the mesh is freed. NoxRuntime window after the window fix: no longer garbage, but
  the sky shows zoomed in / without clouds until a resize, and some voxels smear (motion vectors) until a second resize -- the runtime
  renderer starts at its default 640x480 render size and changes size ~2 s later; something follows one size change late.
  Found 2026-12-03 (the user: NoxRuntime alone, fullscreen, any scene, showed the motion vectors -- green toward the camera, red
  away): applyRenderResolution unregisters the final image's bindless slot by hand and registers the new image, which takes the same
  slot; the old image's TextureVK, destroyed later (nriDestroyTexture defers), unregistered the slot again -- free while in use -- and
  the next render-graph target overwrote the final image's descriptor. Fixed in NoxRHI ec92b32 (the Vulkan heap tells a texture when
  its slot is unregistered; D3D12 textures never unregister themselves). Confirmed by the user 2026-12-03 ("everything runs"),
  together with the Chunk Meshes instance fix and multiplayer digging.
- 2026-12-03: **VX5 part 4b, debris** (BrushResult::RemovedSamples, Voxel/VoxelDebris, spawned on every edit path while the game
  runs, one lit particle batch). NoxToolsTest "voxel debris". User-tested 2026-12-04 ("works").
- 2026-12-04: **VX5 part 5, the secret layer in multiplayer** (clients generate the public layer only; the server's public view in
  hashes and chunks; settle on dig / paint; reveals of exposed secret voxels after edits and near clients' entities; message Reveal;
  VoxelSceneWorld::SetVoxels; component Hide Underground Content / Reveal Distance). NoxToolsTest "voxel secret layer in
  multiplayer". User-tested 2026-12-04 ("works"). Open: per-player reveals, a reveal shell ahead of the digger.
- 2026-12-04: **VX6 part 1a, streaming core** (GPU free lists with quarantine and logged writes, grid rebuilt alone and per table
  copy in the renderer, UnloadChunks, VoxelSceneWorld::Stream with persistent workers and kept edited chunks). NoxToolsTest "voxel
  streaming". Edits now reuse freed GPU space (visible in Play and with the Voxel Brush). User-tested 2026-12-04 ("works").
- 2026-12-04: **VX6 part 1b, endless worlds in scenes** (Endless / View Distance / Collision Distance; streaming around the camera
  and players; near-player collision from snapshots on a worker, physics by difference; Chunk Meshes fall back to Brick Boxes).
  NoxToolsTest "voxel collision near the players". User test 2026-12-04: land came only every 128 m with a hitch, first build
  8.5 s -- fixed the same day (exact camera as the source; only changed table ranges uploaded per copy; surface list in per-slot
  ranges; buffers reserved to capacity; sky light from brick kinds; small first build; Renderer Settings shows streaming stats).
  NoxToolsTest "voxel streaming" replays the renderer's copies from the log. Not yet re-run by the user. Open: near-collision
  snapshot on the main thread (2-3 ms per chunk crossed). User test 2: half the frame rate while moving ("Transient over
  budget") and a ~4 s Stop -- fixed the same day (stable cull list sizes; cancelled column jobs; Stop writes back only the Play
  copy's ranges; Stop timed in the log). NoxToolsTest "voxel Play copy written back at Stop". Open: ~1 s to make the Play copy.
  User test 3: still 60-70 fps moving, Stop ~1 s -- fixed the same day (changed boxes into m_frameChangedBounds instead of a
  revision that redrew all cascades and probes; dirty pages for Stop's write-back). Not yet re-run by the user. That build
  crashed in voxelShadowRevision without a voxel world (null World read before the active check) -- fixed the same day.
  User-tested 2026-12-05 ("ok go next step").
- 2026-12-05: **VX6 part 2, brick mips and LOD by distance** (coarse bricks of 2^3 / 4^3-voxel cells per chunk, culling picks each
  chunk's level by its distance to the camera, resolve reads the coarse material; Renderer Settings > Voxel World > LOD Distance /
  Show LOD; Brick Boxes only). NoxToolsTest "voxel brick mips". User-tested 2026-12-05 ("works", ~4 fps more); the hard line
  between levels replaced the same day by a dithered cross-fade (camera views; TAA blends it). Not yet re-run.
- 2026-12-05: **VX6 part 3, Chunk Meshes in endless worlds** (VoxelMeshChanges: edits + stream steps into worker tasks from snapshots;
  the first build from a snapshot; the Brick Boxes fallback gone). Fixed on the way: kept chunks restored by edits now reported as
  loaded (collision, chunk meshes, multiplayer), a returning column restores its kept chunks outside its generated heights.
  NoxToolsTest "voxel chunk meshes in an endless world". User test 2026-12-05 (1 m, 512 m): stutter, no digs, ghost blocks -- fixed
  the same day (LOD Distance in voxels; 16-chunk stream tasks, edits at once; triangle upload budget; slow frames logged; VoxelDigTest
  digs whole blocks). Re-run: ghost blocks gone; Chunk Meshes still hitched (main-thread upload packing) and loaded slowly -- second
  fixes the same day (uploads packed by a job, face-only neighbour parts, profiler scopes). Re-run: fewer hitches but loading ~4x
  slower (one job, one batch) -- third fixes the same day (a job per part, two batches in flight, no staging waits; border-corner
  diffs make the streaming worker ~2x faster; GPU Scene scopes). Re-run: still slow -- fourth fixes the same day (no brick uploads
  while Chunk Meshes draw: 16-18 ms per streaming step gone; scan clusters for voxel parts). Re-run with Brick Boxes to compare: both
  stuttered -- fifth fixes the same day (per-brick write uploads joined into one block; meshing threads below normal priority). Open:
  Chunk Meshes' triangle volume at 1 m / 512 m (hidden caves, LOD). Not yet re-run.
- 2026-12-05: **VX6 part 4, LOD for Chunk Meshes** (coarse chunk meshes beyond LOD Distance, ChunkFilter state, coarse worker task,
  no holes on level changes). NoxToolsTest "coarse chunks for the level of detail", "the full-detail set follows the camera". Not yet
  run in the editor (the user asked to build the remaining phases first and test them together).
- 2026-12-05: **VX6 part 5, LOD for Compute Rays** (coarse bricks in the world walk, the same fade). NoxToolsTest "voxel compute rays
  at the brick levels". Not yet run on a GPU.
- 2026-12-05: **VX7, voxels in ray tracing** (chunk meshes as ray traced only instances: GpuScene rayTracedOnly; Voxels in Ray
  Tracing setting; RT shadows replace the forced voxel shadow maps once built). Chosen over procedural AABBs (no shader changes at the
  26 ray query sites). Not yet run (needs ray tracing hardware). User test the same day: Chunk Meshes far faster; ghost blocks for
  bricks (shared LOD Distance), RT dark while moving -- fixed: own Chunk Mesh LOD Distance, faster coarse meshing, nearest uploads,
  low-priority generation, fast-build BLAS, old parts traced until the new ones are. Re-run: ghost blocks gone; Chunk Meshes run had
  ray tracing left on (GPU-bound); generation threads moved above the meshing threads. Re-run with RT off: decent (CPU median 9.5 ms,
  3 frames > 25 ms in 300); the streaming step's unloads freed on a worker, slow steps logged. Accepted 2026-12-05 (CPU median 4.7 ms,
  0 frames > 25 ms). The slow UnloadChunks was the stamp: every first-build chunk kept and encoded -- fixed (only stamped chunks).
- 2026-12-05: **Voxel limits removed:** suspended bodies / characters beyond Collision Distance, endless edit compaction, Voxel World
  renderer settings saved, Stamp Footstep Surface. Not yet run in the editor.
- 2026-12-05: **Voxel block look:** block textures per material (Top / Side / Bottom; Voxel World > Block Textures) and Corner
  Occlusion (smooth-lighting corner levels; per pixel for bricks / rays, per vertex for chunk meshes) in all three ways of drawing.
  NoxToolsTest "voxel block look" (47 voxel checks pass). Not yet run in the editor. Open: pixel-sharp filtering, corner shading on
  the bricks' coarse cells, textures in the bounce-light probe capture.
- 2026-12-05: **Voxel multiplayer rules:** per-player ore reveals (each client its own view: chunks, hashes, edits) and the scripts'
  server-side edit filter (VoxelWorld.EditFilter / EditApplied; script API 25; VoxelRulesTest.cs). NoxToolsTest "voxel secret layer
  in multiplayer" extended (48 checks pass). Not yet run in the editor / NoxRuntime.
- 2026-12-05: **VX9 glTF to voxels:** Import Model > Import As: Voxel Model (.vox) (Voxel/MeshVoxelizer, Voxel/VoxWriter,
  Asset/GltfVoxelizer). NoxToolsTest "VX9: meshes to voxels" (49 checks pass); Duck / BoxTextured / Avocado voxelized here. Fixed on the
  way: solids one voxel too large (clipped surface voxels beside the inside dropped), streaks of a farther surface's colour behind a face
  (every touched voxel seeds the colour fill). Open: per-voxel metal / roughness / emission, KTX2 / WebP, models over 256 a side.
- 2026-12-05: **VX8 part 1 falling pieces:** loose groups after a dig leave the world (deterministic, multiplayer-safe) and fall as rigid
  bodies (Voxel/VoxelConnectivity, VoxelPieceComponent, Jolt box compound, DynamicMeshes vertex colours). NoxToolsTest "VX8: falling
  pieces" (50 checks pass). Tested by the user (2026-12-05). Open: pieces back into voxels, block textures on pieces.
- 2026-12-05: **VX8 part 2 diggable pieces:** a fallen piece keeps its voxels (VoxelPieceComponent::Grid); digs carve it (new mesh and
  box compound, velocity kept), split it when dug through, remove it when dug away; multiplayer: each machine digs its own copies
  (IVoxelNetHost::DigVoxelPieces); C# Raycast hits pieces (VoxelHit.VoxelCenter / Piece, script API 26). NoxToolsTest "VX8 part 2:
  diggable pieces" + "voxel network edits" part 7 (52 checks pass). Not yet run in the editor.
- 2026-12-05 (user report): **VoxelDigTest dug off to the side of the clicked block** -- it always dug along the camera's centre line,
  whatever the free cursor pointed at. Fixed: C# Input.MousePosition / IsMouseInView and Camera.ScreenPointToRay (Input::SetGameCursor
  from EditorLayer / RuntimeLayer, Scene::ScreenPointToRay, also used by the game UI's world-space rays; script API 27); the script aims
  through the cursor, through the view's centre only while the cursor is locked for mouse look. Not yet run in the editor.
- 2026-12-05 (user test of the above): **clicks did nothing ("no voxel within reach")** -- the ray pointed backwards: the projection's
  view space looks along +Z (the renderer's view is scale(1, 1, -1) * inverse(camera)), and the ray from the inverse projection was not
  flipped back into the camera's -Z. The game UI's world-space pointer rays had the same error (they used the same maths). Fixed in
  Scene::ScreenPointToRay; checked numerically (the centre ray along the camera's forward, points on rays project back to their pixel).
- 2026-12-10 (user test of diggable pieces): **pieces fall in different places in each multiplayer window** -- each machine simulated its
  own copy. Fixed: the server's pieces are replicated (NetworkIdentity, NET5 physics replication, voxels as NetReplication's
  VoxelPieceProperty via Voxel::EncodePiece); clients show a predicted copy (Voxel::PieceKey) until the server's arrives and dig no piece
  themselves. **"Pieces disappear after ~5 s"**: the 30 s Piece Lifetime from the fall, shared by split parts -- now logged when it ends;
  the manual steps were rewritten for Voxel.nox's 1 m blocks. **"NoxRuntime darker than NoxEditor"**: editor-only Renderer Settings;
  both now log "Renderer settings in effect" at Play for comparison (not yet compared). NoxToolsTest "VX8: replicated pieces" (53 checks).
- 2026-12-10 (user test of replicated pieces): **the player's piece vanished after ~3 s while the editor's kept rolling** -- relevancy:
  Voxel.nox's players own no replicated entity, so the server's piece (Cull Distance 150 m) never reached them and the predicted copy
  expired. Fixed: pieces AlwaysRelevant. **The player's log stopped early** -- info lines flushed only on warnings and Stop killed the
  process: spdlog::flush_every(1 s), and EndMultiplayerPlay ends the session before closing the players. Brightness: the two "Renderer
  settings in effect" lines were equal except the resolution -- auto exposure metering each window's own view. User: "works now".
- 2026-12-10: **voxel leftovers:** texture Filter (Pixel / Nearest; Content Browser > Texture Filter), block textures on fallen pieces,
  pieces settle back into world voxels at rest (Pieces Settle, Settle After (s); multiplayer: VoxelNetSync::PlaceVoxels), corner shading
  on coarse cells, block textures in the irradiance probe capture and the Unlit view. NoxToolsTest 54 voxel checks; shaders compiled.
  Not yet run in the editor. Open: corner shading in the forward views (extra viewports, reflection probe captures).
- 2026-12-10 (user test): **a falling piece's sun-lit top was shadowed and flickered** (its ground shadow right) -- cached sun cascades:
  the far ones redraw in turns, so a moving caster was looked up where it was a few frames before and shadowed itself. Fixed in
  ShadowMapPasses: a far cascade with a changed bound inside its view-depth range (and its box) is drawn that frame. User: "shadows
  work now". Then the last leftover: corner shading in the forward views (Material_TransparentLit_Mesh reads GpuMeshVertexOcclusion as
  the G-buffer does; the voxel forward path passes its corner shading through it). Shaders compiled; not yet run.
- 2026-12-10 (user report): **importing a .glb copied its whole source folder** (2043 files into Models/blendtest) -- the Content Browser's
  model import copied every file beside the model recursively (since the September browser; not a voxel change). Fixed: only the model
  and the files it references (Asset/GltfFiles GltfReferencedFiles: buffer and image URIs, a same-name .dds), missing ones reported.
  NoxToolsTest "import: the files a glTF references". Not yet re-run by the user. Then (user's Windows build): NoxToolsTest failed to
  link -- duplicate main: the test pulled MeshImporter.obj (tinygltf's implementation lived there), and through it Application.obj (SDL's
  callback main). tinygltf's implementation moved to Asset/TinyGltf.cpp; ToolsTest's getenv replaced (_dupenv_s on Windows).
  User: the import works now. Then: **a model exported over from Blender changed in the scene, its thumbnail stayed old** -- the watcher's
  reimport never told the thumbnails, and the disk cache compared only with the cooked file. Fixed: SetSourcesChangedCallback ->
  AssetPreviewRenderer::Invalidate for every asset of the changed source; LoadCached also checks the source file's date. Not yet re-run.
- 2026-12-05 (user test of block textures): **Content Browser > Import of a PNG did nothing** -- ImportFile only scanned for cooked .ntex
  files. Fixed: a picture is registered as a Texture2D (cooked file Textures/<name>.ntex) and requested, so it cooks at once.
- 2026-12-05 (user test, multiplayer rules step 4): **block textures changed to other pictures, then ErrorDeviceLost** -- the
  unused-asset sweep unloaded them (Scene::CollectAssetReferences did not list a Voxel World's BlockTextures / StampModel) and their
  bindless slots were reused while the voxel materials still pointed at them. Fixed: they are collected, and Renderer keeps a Ref to
  every texture whose slot the voxel materials hold (VoxelGpuState::BlockTextures). The refusals themselves worked (log).
  Re-test: no crash, but NoxRuntime (player 2) still lost the textures after a dig -- its sweep still unloaded grass_top / grass_side
  the moment they finished loading (before the renderer took them). Fixed: Renderer::CollectAssetReferences reports every block texture
  it asked for, loaded or still loading; EditorLayer and RuntimeLayer add it to the sweep. The sweep's log line names what it unloads.
- 2026-12-05 (user test, VX9 step 2): **the Import Model window vanished when its Import As dropdown was clicked** -- a NoxUI bug:
  UIDropdown (and UIPopup, UISearchPicker, context / popup menus) replaced the whole overlay stack when opening and cleared it when
  closing, so any dropdown inside a modal dialog closed the dialog. Fixed in NoxUI (f353f2e: push onto the stack, close only
  themselves; NoxUITests TestDropdownInsideModalKeepsModal, which fails on the old code); the engine's NoxUI submodule moved there.
- 2026-12-05 (asked by the user): Import's file dialog picks several files (Utility::OpenFilesAsync, SDL allow_many) and opens in the
  folder of the last import (LastImportFolder in Saved/Layout/EditorViewports.txt); models picked together open their dialogs in turn.

- 2026-11-26 (user-tested 2026-11-27): **VX0 MagicaVoxel `.vox` models** (`Voxel_Plan_2026-11.md` §4): the Content Browser imports
  `.vox` with the **Import Voxel Model** window (Voxel Size, Pivot, Merge Faces, Combine Models) into static meshes with exact palette
  textures and metal / glass / emissive materials; scene graph placement, hot reload from MagicaVoxel, MCP `import_asset` with
  `voxel_size_cm`. Fixed on the way: re-importing a model through the dialog now cooks the same asset again (was a second entry with
  the old cook, glTF too); `ReimportAsset` no longer deletes a `.ntex` that is its own source; NoxToolsTest compiles again (`fresnel`
  declared twice). Offline: `Tests/VoxTests.inl` 31 checks; 59 real `.vox` files read and meshed closed. After the user's first test:
  dropping a file from the system onto the editor opened no import dialog (no UI context current between frames; glTF too) -- fixed.
  Second test: a model folder moved in Explorer lost its mesh from the Content Browser (move detection adopted only self-contained
  files) -- moved cooked meshes are adopted now, their source and material base move with them (glTF too).
  Third test: reloaded textures now reach the renderer (slot invalidated; palette written in place); emission `_emit` x 2^(`_flux` + 1) x
  Emission Scale, only meshes with Emit entries are lights. Open: the user's path tracer renders black (not caused by the import as far as
  the code shows; isolation asked).

- 2026-12-11 (waiting for the user's test): **splash window, Project Manager in the same process, mixer packed, no Fox texture in
  packaged games** (the user: "yes splash window, switch in same process, skip fox in packaged ... packaged game shows a warning the
  projects audio mixer (Audio/Mixer.nmixer) is not in the asset registry"). `Core/SplashWindow` (CPU-drawn borderless SDL window,
  the start-up screen's layout and colours) from `Application`'s start until `Renderer::initRenderer` shows the hidden main window
  before the swapchain (`onWindowShown`); `--nosplash` (multiplayer Play's players). `EditorLayer::OpenProjectManager`: wait for the GPU,
  pop the editor (its destructor unloads the project's assembly only -- `ScriptEngine::UnloadProjectAssembly` / `IScriptBackend::
  UnloadModule`, the .NET runtime stays -- and `Project::CloseActive`), `UILayer::ResetDockSpace` (panels, torn-out panel windows),
  push the Project Manager. The mixer file NoxAudio makes is registered in `OpenProject` and by `PackageJob`. `IsPackagedGameFolder`
  skips `createTextureImage` in a packaged game (the user allowed this one change). Tested here: `IsPackagedGameFolder` (3 checks), the
  splash drawn under Xvfb. Not run here: the hand-over on Windows, going back and opening a project again with scripts, packaging.
  Still open: no Streamline for the Project Manager. Fix after the user's build: `Renderer::WaitDeviceIdle` was declared but never
  defined (lld-link undefined symbol) -- defined now. The user asked how keys are added to a mapping context ("i only see adding more
  context"): Project Settings > Input rows have **Edit Keys...** (opens the context's editor: Mappings > Add Mapping).

- 2026-12-11 (waiting for the user's test): **Project Settings > Input explained** (the user: "i dont understand your input system and
  the input section in project settings"). The Input card's notes now say in three steps what actions, mapping contexts and the
  default list are, how a script reads an action, and what Priority / Consume Input do; the manual's input page has *What Project
  Settings > Input is for*. Text only.

- 2026-12-11 (waiting for the user's test): **sections remember whether they are open** (the user: "collapse tabs should always start
  collapsed or remember the last thing done in that panels ... is that a noxui problem or editor"). The editor's: NoxUI keeps the
  state in a map the panel owns, the editor never saved it. `EditorUIState` / `EditorSectionState` save Renderer Settings, Project
  Settings, World Partition, the input asset editors and the Inspector's component cards in `Saved/Layout/ExpandedSections.txt`
  (written within a second of a change and at close). Test: `TestEditorUIState` 8 checks (run here standalone); not run in the editor.

- 2026-12-11 (waiting for the user's test): **start-up time** (the user: "the start up screen comes late ... project load ... 3-5
  seconds ... going from project editor back to project manager ... takes a long time"). Their log: device creation 3645 ms, of it the
  first NGX query 1.7 s (NVIDIA's DLSS set-up), NGX checking each `nvngx_*.dll` next to the program (~160 ms each, frame generation's
  and DeepDVC's included), five unrequested `sl.*` plugins, 1,050 verbose Streamline lines. **NoxRHI 54b4dc7 (main):**
  `streamlineVerboseLog` (off: warnings and errors), `NOXRHI_STREAMLINE_UNUSED_DLLS`; NoxEditor's build deletes those DLLs. The log has
  milliseconds; `Project open:` lines time the open by part and the editor's first frame (the log showed 188 ms for the open itself, so
  the rest is measured first). File > Project Manager started a new process (full start-up again); the splash and the same-process
  switch followed the same day (entry above).

- 2026-12-11 (waiting for the user's test): **Package Game on a worker thread, a cleaner Package Game window** (the user: "package
  game freezes program until its done ... the text which appears under the package game button looks really bad"; their log: 17.9 s on
  the main thread). `PackageJob` (`GamePackager.h/.cpp`): the scan (checks, dependencies, metadata, registry and `.nproj` as text via
  `AssetRegistryText` / `SerializeToString`) on the main thread, then cooking, copying, the exe details, UI documents and the pack on a
  `std::thread` with progress (step, files, bytes) and Cancel between files; the job is cancelled and joined when the editor closes.
  The dialog: a *From Project Settings* line + **Project Settings...** button, **Package Game** / **Cancel**, a progress bar and step
  line, then one coloured result line, **Executable**, size, **Show in Folder**, warnings; a notification when it ends. MCP
  `package_game` answers when done or after `timeout` with the progress; `get_package_result` reads the running job. Resolution stays in
  Project Settings (Unreal and Godot keep it there; Play uses it). A log line lists the largest folders copied from the editor's build
  folder (to explain the 2.6 GB). Compiled (Linux + Windows-mode checks); not yet run in the editor.

- 2026-12-11 (waiting for the user's test): **the packaged game crashed at start** (the user's `NoxPackaged.log`: 13 ReSTIR
  pipelines *No precompiled binary ... and slang.dll is not available*, then *Unhandled exception: nriCreatePipeline* on
  `ReSTIRDIFinalShadingGraphMask.slang`). Cause 1: a shader's cache key hashes the files it includes; the game did not find RTXDI's
  headers (the editor reads them from `NoxCore/vendors/RTXDI/Include`), so it looked for other keys than the editor compiled.
  `GamePackager` copies them into `assets/shaders/ThirdParty/RTXDI/Include`, the install step too, `Renderer::createCompiler` searches
  there last (the editor's keys unchanged). Cause 2: a failed create threw out of the renderer. **NoxRHI 8497ddf, e187c42, 4c2ae10
  (main):** a pipeline that does not build is created as a failed pipeline on every backend (D3D12 included), its work skipped at bind,
  `hasFailed()` (never waits) / `error()` / `requireBuilt()`; a hot reload still fails the create. Engine: ReSTIR GI / DI /
  presampling / PT run only with pipelines that built, a failed path tracer leaves the frame to the hybrid renderer, Custom Lit and the
  graph variants keep their fallbacks through `createBuiltPipeline`, the hot reload loop catches errors (ended the editor on D3D12).
  Offline: NoxRHI `PipelineFailureTest` 18 checks (Linux; Windows CI). Not run here: the engine on a GPU, a packaged game.
  Still open from the same report: Package Game copies the whole binary folder (2.6 GB; the freeze is fixed, entry above); the game logs *file not found* for `assets/models/Fox/Texture.png` (`Renderer::createTextureImage`, left as it is).

- 2026-12-11 (waiting for the user's test): **shipping settings, player settings, save games** (the user: "a clean base I can
  use to make a shippable game. settings and so on"). Project Settings > Description (Display Name, Company, Version, Copyright,
  Choose Icon... / Clear Icon; an icon from outside is copied to `<Project>/Icon.png`) and Packaged Game > Default Resolution
  Width / Height in the `.nproj`; packaging writes the icon (16-256 px) and `VS_VERSIONINFO` into `<Project>.exe` on Windows
  (`Packaging/ExecutableResources`, UpdateResourceW) and copies the PNG for the window; NoxRuntime opens at the player's or
  project's size with the display name and icon. `PlayerSettings` (`Settings.yaml` in the player's folder: window mode, size,
  v-sync, quality, master volume, the game's values) loaded before the window exists and applied at start; C# script API 29:
  `Game`, `GameSettings`, `SaveGame` (JSON slots, `.bak`, `SaveAsync` / `LoadAsync`). NoxEditor / NoxRuntime get version
  resources from `cmake/NoxVersionInfo.cmake`. Offline: `Tests/ShippingTests.inl` (35 checks; version info byte-identical to
  windres, icon images identical to windres from our .ico), `Tests/ScriptCoreTests` (34 checks, dotnet run), Win32 path compiled
  with MinGW. Not run here: the resource write on a real Windows .exe, the window at start, GameSettings in a running game.
  Fixed after the user's build (same day): NoxToolsTest did not compile on Windows -- `InputTests.inl` and `ShippingTests.inl`
  named a variable `small`, a macro in Windows' `rpcndr.h` (`#define small char`); renamed, and the Linux check now also runs
  with windows.h's lowercase macros forced in. Then NoxToolsTest did not link (`duplicate symbol: main` from NoxCore's
  Application.obj): the tests called `Project::GetPlayerDataDirectory(config, ...)` in `Project.cpp`, whose `Load` creates the
  asset managers, and the icon code needed stb_image_write from `HLODBuilder.cpp` -- both pulled in the engine and its `main`.
  Moved the function to `Project/ProjectPaths.cpp` and stb's implementations to `Utils/StbImage.cpp`; the five December test
  groups now link on Linux against only the files they use (172 checks pass).

- 2026-12-11 (waiting for the user's test): **Input N4, input part** (the user: "input needs a complete rework or is the current
  system correct? I'm using SDL scancodes, should it be behind my own?"). The engine's own `Key` codes (`Input/Key.h`: keyboard by
  HID position as Unreal's FKey and SDL's scancodes, mouse buttons and axes, gamepad), display names from the player's layout;
  `InputDeviceState` with frame edges, gamepads opened through SDL, the game's view merged with MCP's injected keys; Enhanced-Input
  `.ninputaction` / `.ninputcontext` assets (value types, Sum / Highest Absolute, Consume Input, Dead Zone / Negate / Swizzle / Scalar,
  Down / Pressed / Released / Hold / Hold And Release / Tap, Unreal's states and events, contexts by priority) evaluated by
  `PlayerInput` once a frame; `InputSystem` (default contexts from Project Settings > Input, rebinding saved to
  `InputBindings.yaml` in the player's folder); Input Action / Input Mapping Context editors with *Press a Key...* and WASD / look
  presets; the editor camera and shortcuts on `Key`; MCP's keys on `Key`; packager roots and scripts' quoted names as references;
  C# script API 28 (`Input.Action`, `WasKeyPressed`, `GetAxis2D`, gamepads, rebinding). New Basic projects get `Input/IMC_Default`
  and a FreeCamera on actions (gamepad too). Offline: `Tests/InputTests.inl` (53 checks); ScriptCore and the template script built
  with dotnet. Not run here: the editor windows, a real gamepad, InputSystem inside a project. Existing projects keep their
  FreeCamera.cs and get no Input/ assets by themselves.

- 2026-12-10 (waiting for the user's test): **stand-alone editor** (the user: "should the noxeditor be shippable like godot exe?").
  `Core/EngineFolder` finds the folder with `assets/shaders` (`--engine-folder`, the start folder, the executable's folder, up to six
  parents and their `NoxEditor/`) and `SDL_AppInit` makes it the working directory before the log opens; relative `.nproj` paths on
  the command line are relative to the start folder (`ApplicationCommandLineArgs::ProjectPath`). `cmake --install <build> --config
  Release --component NoxEditor` installs the editor's output folder and `NoxEditor/assets` (without `modelsold`; nothing in
  `NoxEditor/assets` is moved or deleted). Tested here: `Tests/EngineFolderTests.inl` (12 checks), the install rules in a small CMake
  project; not run here: the real install and a GPU start from the installed folder.
- 2026-12-10 (waiting for the user's test): **start-up screen + hitch log** (the user: "remove the slang compile window, the SDL
  window should always be fluid"). `Renderer/StartupScreen` draws the start in the main window with clear rectangles only (no
  pipeline; public domain 8x8 font), from the pipeline builds' idle / created / compile callbacks, pumping events; steps from the
  editor's OpenProject and NoxRuntime; `Renderer::finishStartup` waits for the pipelines made after the start's wait before the
  first frame's layers (they froze the first frame). `ShaderCompileSplash` removed. Hitch log: `Profiling/HitchMonitor`, frames over
  `core.HitchMs` (100 ms) logged with their phases and slowest layer, one line every 2 s. Offline: `Tests/StartupTests.inl` (10
  checks); the layout rendered to a picture and looked at. Not run on a GPU here. Still waiting on the main thread (drawing while it
  waits): a start fully in the frame loop needs a non-blocking pipeline-build query in NoxRHI (Outside this repository).

- 2026-12-10 (waiting for the user's test): **project creation for a real game** (the user's list: a clean base to ship a game
  from). Project Manager redesigned (Recent Projects / New Project pages, template tiles + Details card, Location / Name / Create bar);
  Render Quality (Auto per player's GPU) and the C# checkbox removed -- the scripts project is always made; name checks (C# keywords,
  Nox / System / Microsoft, device names, 64 chars); a failed create deletes what it made; `.gitignore` (with `.nox/`) + `.gitattributes`
  (Git / Git LFS / None); `FormatVersion` + `EngineVersion` in the `.nproj` (`Core/Version.h`; a newer format refused); the `.csproj`
  references ScriptCore through `Intermediate/Nox.Engine.props` (no absolute paths; old generated references upgraded on open); user
  templates (File > Save Project as Template..., renames on create); Basic: world grid floor material, perspective camera, FreeCamera
  script; `SceneCamera` defaults to perspective 60 degrees. Offline: `Tests/ProjectTests.inl` (62 checks) and a generated project's
  scripts built with dotnet (both reference variants). Not tested in the editor yet. Next in the same request: start-up inside the
  frame loop (no splash window) + hitch log, the shippable editor layout, Input N4, shipping settings / player settings / save games.
  - Fixed after the user's test 2026-12-11: **New Project > Basic > Create closed the editor** (`Nox.log` ended with *Entity already
    has component!*). The Basic floor has a Plane model instance plus the WorldGrid `MaterialComponent`; when the Plane streamed in,
    `ModelInstance::spawn`'s single-mesh path called `AddComponent<MaterialComponent>()` again. Spawn now keeps the root's own material
    (and animator), `MeshComponent` via `AddOrReplaceComponent`. No offline test (needs a loaded mesh asset); not run here.
  - Redesigned again after the user's test 2026-12-11 ("looks bad, make it modern and intuitive"): sidebar (Projects with a count,
    New Project, Open Project..., Reopen last project, version), project cards in a grid (click selects, double-click opens within
    450 ms, selection bar with Show in Folder / Remove from List / Open, empty state), template cards + details panel with World Units
    / Version Control as segmented buttons and a line explaining the choice, Project Name (Enter creates) / Location / Create Project
    bar; new theme styles (PMSidebar, NavItem, ProjectCard, ProjectThumb, PMDetails, PMFooter). Syntax-checked (also with the Windows
    macros); not seen here: the container's Vulkan (lavapipe) lacks the device extensions NoxRHI needs, so the window cannot be drawn.
  - Fixed after the user's test 2026-12-11 ("you broke the editor camera, nothing moves"): since Input N4 the editor camera reads
    `Input::IsKeyDown`, but `SDL_AppEvent` gave each event to NoxUI first and returned when the UI consumed it -- the viewport is a UI
    widget, so right mouse and W A S D over it never reached `Input`. `RecordInputDevices` (`Core/Application.cpp`) now records every
    event into the device state before the UI filter (the game's view is still separate). Not run here (needs the editor).
  - Fixed after the user's test 2026-12-11 ("that FreeCamera sucks, use the FlyCamera my scenes use"): the template writes Facerun's
    `FlyCamera.cs` word for word with the project's namespace, and the Basic camera gets `<Name>.FlyCamera`; `ProjectTests.inl`
    compares it with Facerun's file (`NOX_TESTS_SOURCE_DIR`; 173 checks). The input assets are still made (starting set). Projects
    made earlier keep FreeCamera.cs. Not run in Play here.
  - Fixed after the user's test 2026-12-11: Coral's *Added ALC* / *Loading assembly* lines were logged as errors (red); the message
    callback in `DotNetBackend.cpp` now maps Coral's levels (Trace / Info to info, Warning, Error). Not run here.
  - Redesigned a third time after the user's test 2026-12-11 ("still looks bad, New Project as a tab, the name at the bottom is hard to
    reach"): `ProjectManagerView` (NoxUI only, no engine) + `ProjectManagerLayer` (data, actions). One Projects page under a top bar,
    cards in a grid that follows the window width (click opens, right-click / ... for Show in Folder / Remove from List), and New
    Project as a window (templates left; picture, description, Project Name, Location, World Units, Version Control right; Create
    Project bottom right). Theme: PMTopBar, ProjectCard, ProjectThumb, TemplateCard replace the sidebar styles (nothing else in
    `NoxEditor/assets` touched). Seen here: the view drawn on the CPU (NoxUI's draw list rasterized like UIPrimitives.slang) at 1440
    and 1100 px, empty, and with the window open; not yet on a GPU or with the editor's data.

- 2026-12-10 (waiting for the user's test): Project Manager **Location > Browse...** opens SDL's file save window
  (`Utility::SaveFileAsync(filter, defaultLocation, done)`, the same kind of window as the importer and File > New Project) instead of
  SDL's folder picker, which on Windows is the old tree dialog: pick the folder, type the name, Save; Location and Project Name fill in.

- 2026-11-12 (waiting for the user's test): **Project Manager** (`NoxEditor/src/ProjectManager/`): the editor opens with it when no
  project is given -- recent projects (+ the Facerun sample), New Project (name, location, world units, render quality, C# scripts
  project with an example Rotator referencing the editor's Nox.ScriptCore.dll, .gitignore), Browse, Show in Folder, Remove from List,
  "Always open the last project at startup"; hands over to the editor in the same process; File > Project Manager... relaunches the
  editor into it (one project per editor process, as Unreal / Godot); scripts never built are built when a project opens. Offline test:
  project files made and read back, the generated C# project builds against Nox.ScriptCore. **Graph undo / redo** (Ctrl+Z / Ctrl+Y per
  graph window, Edit menu, drags as one step).

- 2026-11-12 (waiting for the user's test): node graph wires in every graph (audio, animation, a state's graph) routed orthogonally
  around the nodes like the state view's transitions (`NoxEditor/src/Panels/NodeGraph/WireRouter.*`: shortest path with corner cost over
  the lines along the node edges, then shared lines spread into lanes; offline test 58 wires / 42 nodes in 8.6 ms, all clear of nodes),
  wires selectable (Delete, right-click Break Link / Add Reroute Node / Reset Route), legs draggable (route saved per link as `Route`),
  output pins flush with the node's right edge and the header band across the whole node, Unreal's wire dropped on empty canvas ->
  filtered create menu with auto-connect, Alt+click to break links, moving nodes marks the graph unsaved.

- 2026-10-20 (all untested unless noted): the second audit's bugs (above), scripting (fixed / late update, per-project assembly, build on
  save, `[Expose]` metadata, API version, Wait for Debugger), packaging (`.npak` + VFS, precompiled shaders, texture cook, self-contained
  .NET, NOX_DIST, window modes, project renderer settings), renderer (OIT, TAA, DDGI relocation, shadow-ray rung, particle curves and
  motion vectors, path tracer glass and shadow-ray transmittance), editor (prefab P1 / P5 / P7, asset rename / move / reimport / replace
  references, prefab and model thumbnails, viewport show flags / resolution / realtime, outline and gizmo axes in extra views, reference
  figure at the cursor, GPU raycasts, wireframe, To Grid, streaming feedback from previews), animation (C7), text outline / background,
  Box2D surface materials and units, glTF instancing / visibility. Details: `Status_Audit_2026-10.md` §0.

- 2026-09-26: Hierarchy Create Prefab menu and clearing script references that point outside a new prefab (N3) -- tested by the user

- 2026-09-26: Apply to Outer for nested instances (N2) -- tested by the user

- 2026-09-26: Prefab Mode save prompt (N1): `*` in the toolbar when unsaved, Exit / opening a scene ask Save / Don't Save / Cancel -- tested by the user

- 2026-09-26: Prefabs P1-P6c (asset, spawn, create by dragging, inline rename, Prefab Mode, `Scene.Instantiate` + glowing ball test, property / structure overrides, nested prefabs, variants), rigid body interpolation, Import Into Level node animations, viewport input gate for game scripts, glowing-ball script API (mouse buttons, rigid body velocity/force, Destroy)
- 2026-09-25: outliner folders, hierarchy asset drops, one entity per dragged asset, Content Browser multi-select, Import Into Level (flat import, combine modes, per-mesh assets), jitter fix (camera precision), texture / geometry streaming performance fixes, Stage A/B of the animation restructure
- Earlier: animation graph Steps 1-7 (graph core, canvas editor, parameters, character controller, state machine)

- Ortho views: spheres (curved shaded surfaces) look broken while flat floors look fine (reported 2026-09-27, cause not looked at: suspects are the specular / reflection view vector, IBL or mesh LOD in the ortho path). Sky is flat in ortho too.
- 2026-09-27: Editor camera fly navigation (Godot/UE5-style RMB+WASD, wheel = fly speed), gizmo mode moved from Q/W/E/R to toolbar buttons, 3D physics collider wireframe visualization (Box/Sphere/Capsule; extensible for a future terrain/heightfield collider) -- all built, untested.
- 2026-09-27: Camera FOV slider switched to horizontal (Unreal's convention -- EditorCamera itself still works in vertical FOV internally, only the Settings slider converts through the aspect ratio); world grid LOD now keys off the editor camera's orbit distance instead of its raw height above the ground, so it no longer collapses to coarse cells just from tilting to look straight down/up. Both untested.
- 2026-09-27: Cursor locked/hidden while the editor camera is flying (SDL relative mouse mode via new Input::SetRelativeMouseMode/ConsumeMouseDelta), an FPS-style look instead of the cursor visibly drifting across the screen. Untested.
- 2026-09-27: The fly-camera cursor lock replaced: SDL relative mouse mode lost against ImGui re-showing/freeing the cursor every frame in ImGui_ImplSDL3_NewFrame, so the cursor kept drifting during flight and could reappear off screen on release. Now a manual hide + warp-to-window-centre every frame while flying (Input::SetCursorVisible/WarpMouseInWindow/GetWindowCentre), which doesn't depend on ImGui cooperating. Untested.
- 2026-09-27: Reverted the per-frame cursor warp-to-centre (it broke rotation entirely, likely by warping the OS cursor onto another docked panel outside the 3D viewport each frame, off the window's actual centre). Replaced with the simpler thing originally asked for: cursor hidden while flying, restored to the exact position it was hidden from on release (one warp, not continuous); the hide is re-asserted every frame from EditorLayer::OnImGuiRender (after ImGui's own NewFrame, which otherwise re-shows it every frame and wins). Untested.
- 2026-09-27: Found and fixed the actual cause of the flicker: Input::IsMouseButtonPressed checked the WHOLE mouse button bitmask for exact equality to one button's mask, so it read as "not held" the instant any other bit was also set that frame -- true for right-click generally, not just flying. Switched to a bitwise AND test. Untested.
- 2026-09-27: The cursor-hide during fly mode switched from a raw SDL call to ImGui's own mechanism (ImGui::SetMouseCursor(ImGuiMouseCursor_None), set every frame from EditorLayer::OnImGuiRender) -- our SDL_ShowCursor/HideCursor calls were racing ImGui_ImplSDL3_NewFrame's own per-frame cursor update no matter which side of it they ran on, which is what caused the flicker. Untested.
- 2026-09-27: Fixed the actual fly-camera bug (confirmed against UE5's own viewport-controls docs: RMB alone rotates the camera in place, WASD moves, scroll while held changes speed -- the scheme built was right, the rotation math wasn't): MouseFly changed Yaw/Pitch but left FocalPoint/Distance untouched, and since Position is derived from FocalPoint - Forward * Distance, that swung Position around FocalPoint on an arc -- an orbit, not an in-place look, seen as "rotating moves the scene". Now the pre-look position is captured, and FocalPoint is put back after the look (with the new forward direction) so Position only moves by the frame's WASD offset, never by the look itself. Also: the cursor now only hides once the mouse has actually moved after right-clicking (EditorCamera::ShouldHideCursor), matching UE5 -- clicking alone (e.g. about to open a context menu) no longer hides it. Untested.
- 2026-09-27: Physics collider wireframes now draw depth-test-off (new Renderer2D::DrawXRayLine, a third thin-line batch alongside the depth-tested one, restoring depth test after) -- they were depth tested before, so a collider roughly the mesh's own size was mostly hidden behind the opaque surface, which is why it was "hard to see". The 3-great-circles sphere shape itself is the standard technique (Godot's editor uses the same one); only the occlusion was the bug. Untested.
- 2026-09-27: Double-clicking an entity in the Hierarchy frames the editor camera on it (its world bounds, sized to fit in view with padding), like UE5's Outliner; F also frames the current selection (UE5's "Frame Selected"). New EditorCamera::Focus(centre, radius), works in both perspective (sets Distance from FOV) and ortho (sets the visible half-height). Tested by the user: works.
- 2026-09-27: Found and fixed the ortho sphere bug (screenshots showed a sphere almost entirely black except a small lit spot, while a flat cube nearby looked fine): DeferredLighting.slang computed the view vector as `normalize(cameraWorldPos - worldPos)`, which only reproduces a real per-pixel view direction for a genuine point (perspective) camera -- the editor's ortho views fake a point camera far back along a true parallel-ray projection, and that difference diverged enough across a sphere's curved surface to push NdotV negative (clamped near-zero, i.e. black) over most of the visible hemisphere; a flat surface facing the camera barely showed it. Fixed generally, not by special-casing ortho: the view vector is now the direction between the same pixel unprojected at two depths through the real projection matrix (like Skybox.slang's ray direction already does), which is correct for perspective and orthographic alike. Sky still flat in ortho (a separate, already-noted issue, not touched). Untested.
- 2026-09-27: Found the real cause of the broken raster PBR (the user's own diagnostic: path tracer looks correct, raster is wrong -- pointed straight at the G-Buffer resolve, the one piece raster has and the path tracer doesn't). GBufferMaterial.slang's visibility-buffer resolve reconstructed each pixel's world position (and so its interpolated normal) via a world-space ray/triangle-plane intersection (dividing by dot(triNorm, rayDir)), deliberately chosen over the usual 2D screen-space approach to avoid near-plane clipping singularities -- but that division loses precision fast for a triangle seen at a grazing angle to the view ray, which is everywhere on a curved surface (a sphere) and nowhere on a flat one (a cube), and affects perspective and ortho alike (the earlier ortho-only view-vector fix was real but not this bug). Fixed: the pixel's own depth -- already resolved exactly by hardware rasterization in the Visibility pass -- is now read back (PushConstantVisibilityDebug gained depthTextureIndex; Renderer::addGBufferPass reads and binds resources.Depth) and unprojected the same reliable way DeferredLighting.slang gets a world position from depth, then barycentric weights are solved for that known-correct point directly (new barycentricOfPoint, no ray/plane division at all). The old ray-based computeBarycentric3D is kept only for the texture-derivative (mip level) samples, where a little imprecision barely shows. Compiles with slangc. Untested.
- 2026-09-27: Found the "everything looks wet/shiny" raster-only bug (Bistro screenshot: cobblestones, fabric awnings, painted walls all showing a strong glossy sheen; path tracer unaffected): DeferredLighting.slang's Fresnel grazing-angle reflectance (F90) used `reflectance * 50.0`, saturating F90 to full white at half the reflectance value it should. Verified against the actual reference this formula is based on (Sascha Willems' glTF PBR shader, web-searched) and against this codebase's own other two copies of the same formula (Material_PBR_Mesh.slang, Material_TransparentLit_Mesh.slang), both of which correctly use `* 25.0` -- DeferredLighting.slang was the one outlier. Fixed to `* 25.0`, matching every other copy and the reference. This is why ordinary (non-metal, low-reflectance) surfaces everywhere in the raster pipeline showed an exaggerated Fresnel rim/edge highlight; the path tracer's separate, simpler Schlick Fresnel (no F90 term, PathTracer.slang) was never affected, which is what made the comparison possible. Confirmed pre-existing, unrelated to today's other two shader fixes (the black-half ortho sphere and the grazing-angle barycentric speckling). Compiles with slangc. Untested.
- 2026-09-27: Found the real "everything is shiny/disco" bug (the user's own test -- forcing Roughness to 1.0 and Metallic to 0.0 fixed it completely -- proved the BRDF math itself was fine and pointed straight at the material DATA, not the shader): MeshImporter.cpp only reads a glTF primitive's material inside `if (primitive.material >= 0 && ...)`; a primitive with none assigned (easy to miss in Blender, e.g. a quick test sphere with no material slot) is left at MaterialData's plain struct defaults in DataTypes.h, which had RoughnessFactor = 0.0 -- a perfect mirror. Any such primitive rendered as a mirror reflecting the environment (including Bistro's many small string lights) instead of a plain matte surface, which is exactly the "disco ball" look, everywhere it happened (both the test sphere and, presumably, whichever Bistro primitives have no material). Fixed the default to 1.0 (glTF's own spec default for roughnessFactor, and the sane fallback regardless). MetallicFactor's default (0.0, non-metal) was left alone -- already correct/sensible. This only affects future imports; already-cooked materials (the sphere, Bistro) keep their old 0.0 value baked in and need re-importing (delete the cooked .nmat + registry entry) to pick up the fix, or a manual Roughness fix in the Inspector like the user already found. This closes the "everything looks shiny" investigation -- three real, separate raster bugs found and fixed today (ortho black-half normals, grazing-angle barycentric speckling, this missing-material roughness default); the earlier Fresnel R90=50->25 fix was real but a no-op for ordinary materials, noted for correctness only. Untested.
