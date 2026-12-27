# Backlog: everything that is open

Only open work. Finished items leave this file and get a line in [CHANGELOG.md](../CHANGELOG.md). Every row was compared with the code on
2026-12-26. Pick a row by its name. "Plan" files are in `plans/`.

## 1. Bugs

| Name | What one sees | Known so far |
|---|---|---|
| R14 | A large see-through sheet (8.4 km, Alpha Mode Blend, opacity 0.72, no Water) is missing in the path tracer, with no shadow | Cause not found. Next: the same sheet opaque, and a small one |
| R15 | The graphics device is lost now and then at the start (Vulkan, VoxelWorld's `World.nox`, Raster High): once in NoxEditor on 2026-12-24, twice in NoxRuntime on 2026-12-26 | The report of 2026-12-26 (`NOXRHI_VK_DIAGNOSTICS=1`): invalid write at 0x2009fd0000 (precision 4096 bytes), right behind the buffer *Camera Draw Commands* (0x2009fceb70, 5264 bytes). `InstanceCulling.slang` stays inside that buffer by reading, so the write may belong to a buffer freed beside it; not proven. Next: a Debug build with `NOXRHI_VK_GPU_VALIDATION=1` |
| R18 | Direct3D 12 hung twice at the start (2026-12-25, an unfinished build) | Not again in 23 starts |
| R19 | Plants far away turn from green to pink or get thin | `TextureImporter` makes the smaller sizes of a texture without keeping the cut-out's coverage and without spreading the leaf colour into the empty parts |
| R20 | A lamp's housing blocks its own light in the shadow maps | Housings are set to cast no shadow in the lab, which is a workaround |
| R32 | Voxel grass, far trees and leaf edges shimmer with DLSS Super Resolution | VoxelWorld starts with DLSS off (the user, 2026-12-26: too much shimmer). The cause is the Super Resolution model on hard 10 cm edges, not raster: ray traced without Ray Reconstruction shimmers too, raster with Ray Reconstruction is calm. Pixels changing by more than 8 of 255 standing still, grass / far trees (RTX 3070, 1920 x 1080, DLSS Quality): Raster High 9.7 / 16.9 %, Ray Traced High without Ray Reconstruction 5.5 / 12.1 %, with it 0.04 / 0.03 %, Raster High with it 0.08 / 0.11 %. Raster High speed: DLSS off 133 FPS, Quality 176, Ray Reconstruction at Quality 92, at Performance 131, so it wins nothing on this card. Without DLSS the shimmer close up was GTAO sliding over the blocks (fixed 2026-12-26, Traced Occlusion) and, standing still, TAA's edges and the half resolution SSGI (calmed for voxels 2026-12-26). DLSS Quality was measured again after that shade: 3.3 % of the close leaves and 4.5 % of trees at 25 m change by more than 4 of 255 standing still, against 0.5 and 0.7 % without, for 166 against 138 and 175 against 145 FPS. Still open: the engine jitters with R2 where NVIDIA's guide (3.7.1) asks for Halton, 18 steps at Quality (model M with it: 0.85 / 0.6 %) |
| E10 | Ctrl+Z and Ctrl+Y are swapped in the graph windows on a German keyboard | `EditorLayer` turns the key's position into a shortcut, not its letter |
| E11 | Textures were missing in the editor's previews and Details | Waiting for a screenshot |
| S3 | An object's scale drifts a little each time a script sets its world position or rotation (0.9999, then 0.9998) | Seen in the voxel game's camera; the world matrix is taken apart and put together again each time |
| A1 | Facerun: 43 entries of `StylizedScout.glb` fail in `NoxEditor --import` | The entries or the file are from an older import |

## 2. Speed

Plan: `Raster_Performance_Plan_2026-12.md`. RTX 3070, 2560 x 1392, Raster High (no ray tracing), no upscaler, Vulkan.

| Name | Goal | Today |
|---|---|---|
| R21 | A steady 120 FPS at Closing Time's firing desk | 113-122 depending on the start. The same room in Godot: 2.0 ms bare, ours 5.9 |
| R22 | Bistro at street level; the desk inside the real game; a new comparison with Godot | not measured since the last changes |
| R23 | TAA: trails of fast movement | not checked |
| R13 | Memory the driver keeps for large shaders | 3.4 GB before; the path tracer's 1 GB is created only when needed now. Open: the glass shader's 1.4 GB, the look unchanged |
| R16 | Shaders compile in order of need: first the one most others wait for | One file is named by hand on Vulkan and Metal; Direct3D 12 ignores it |
| R17 | Direct3D 12 as fast as Vulkan (64 against 104-108 FPS) | **On hold** by the user until Microsoft's shader model takes SPIR-V; it only has to run and look the same |
| R24 | More passes on the async compute queue: sky tables, particles, skinning, light grid | On it today: DDGI blending, emissive light lists, shadow denoising |
| R38 | Direct3D 12 keeps video memory ready after loading, as Vulkan does (no frame of 20 to 50 ms when a game needs more) | `Device::reserveMemory` does nothing there |
| R25 | Slang's `ImmutablePtr` for buffers a shader only reads | A tip from Vulkan developers, not tried or measured |
| R26 | Even frame times with `VK_EXT_present_timing` | `FramePacer` works without it |

## 3. Renderer features

| Name | What | Today |
|---|---|---|
| GI-Multi | Support multiple active irradiance volumes with priority, overlap blending and a shared capture budget. | The first submitted volume supplies raster GI. The Inspector identifies inactive volumes. |
| M1 | Materials that add light (Additive) and Dithered ones | Opaque, Masked, Blend. Particles have an additive mode of their own |
| M2 | Post Process Volumes: a soft edge around the box; the colour table (LUT) in a packaged game | Weight, priority and the C# class are built |
| M3 | Material Shaders: parameters with names; Custom Lit together with order-independent transparency | Parameter 1-4 |
| M4 | Material graph: a choice Physical / Stylized | `Stylized_Rendering_And_Material_Graph_Plan_2026-11.md` |
| M5 | MaterialX import and OpenPBR | our own model with the glTF lobes |
| R27 | Coloured shadows through coloured glass | shadows are dark or none |
| R28 | Denoising for refraction behind ray traced glass (H5); DLSS matrix warning (R10, needs a log line) | open |
| R29 | NVIDIA Reflex | not in the code |
| R30 | A field in the editor for a texture's Virtual Texture setting | only in the asset registry |
| N3 | Landscape: sculpting, painted layers, collision, streaming; grass and foliage painted on it | voxel worlds only; `InstanceBatch` draws many copies |
| V1 | Vertex animation textures; flow maps | flipbooks are built |
| V2 | Textures and meshes made by a graph | materials only |
| V3 | Video textures decoded by the graphics card (NV12) | NoxUI decodes on the processor, fine up to 1080p60 |
| GS4 | Instance batches: own data per copy; processor cost at 200 000 copies | the rest is built |

## 4. Editor

Plans: `Editor_UI_Overhaul_Plan_2026-12.md`, `Editor_Workspace_Iterations.md`. Look: `Editor_Style_Guide.md`.

| Name | What |
|---|---|
| E1 | Review the three proposed layouts for Physics Joint 3D, Collision Filter 3D and Level Streaming Volume. Their summaries appear only in Preview All Components. Track component-specific follow-ups in the [UE 5.8 review](archive/Inspector_Component_Review_UE58.md). |
| E2 | Round 4: Timeline below the viewport, Animation Clip in its own document |
| E3 | Round 5: prefab and UI Studio as tabs beside the level |
| E4 | Round 6: a window for textures (sizes, channels, compression) and for sounds; a double-click on a texture has none today |
| E5 | Rounds 7-9: Material, Mesh, Animation; VFX, Mixer; Profiler, Render Graph |
| E6 | The look of everything added for 2D (list below) |
| E7 | Levels appear only when they are fully loaded; today their objects pop in over several frames |
| E8 | An animation graph made from a model's clips automatically |
| E9 | Dialogue graph |
| E12 | Simple modelling in the editor (Blender does it today) |

**E6, added for function first** (from the old `handoff.md`): project template 2D; Hierarchy > 2D entries; the Inspector's 2D and Physics 2D cards
(`Inspector2D.cpp`) with Paint, Edit Tile Set, Edit Sprite Frames, Turn On 2D Lighting; UI Document > Whole Number Scale; texture menu Pixel Art,
Create Sprite Frames, Create Tile Set; windows Sprite Frames and Tile Set (`Asset2DEditor.cpp`, `SpriteFramesEditor.cpp`, `TileSetEditor.cpp`);
Window > Tile Palette; the viewport's 2D view; Project Settings > Rendering > 2D Texture Filter; Renderer Settings > FPS Counter (drawn
without NoxUI). UI Studio has no fields yet for a picture's region, nine-slice, nearest filter, hover and press pictures, and `Command`.

## 5. Scripts, tools, command line

| Name | What | Today |
|---|---|---|
| C1 | A `Console.ini` per project and the `~` console in NoxRuntime | Console in the editor, `--exec`, MCP, C# `[ConsoleCommand]` |
| C3 | More work without a window: load every scene and report missing assets, run a scene for N frames and save pictures and times | Built: `--import`, `--import-new`, `--package` (builds the scripts too) |
| C4 | Script-built meshes: a colour per vertex | one colour per mesh |
| S2 | Script fields that name an asset (`[Expose] Texture`), and scripts found by an ID instead of the class name | exposed fields: numbers, text, vectors, entities, enums |
| S1 | A C# class generated per material graph, so a wrong parameter name is a compile error | by name. On hold until the material system settles |
| P2 | Profiler: a key that saves the last seconds at any time, .NET pauses and allocations | `stats.Profile`, MCP `profile`, Save / Load `.noxprof` |
| N4 | Input: split screen, chords and combos, a ready controls menu. Save games: whole entities, cloud | the rest is built |
| N2 | Behavior trees with a blackboard | nav meshes, paths and crowds are built |
| GS | Snap sockets; mods and DLC as layers of the file system; own Inspector pages and editor tools from a project's C# | `Generic_Simulation_And_World_Systems_Plan_2026-12.md`; native plugins are built |

## 6. Runtime, network, platforms

| Name | What | Today |
|---|---|---|
| N6-L | A dedicated server without renderer, also on Linux | the server is NoxRuntime without a window and links everything |
| N6-S | Steam: relay, lobbies, invites, server login | needs the Steamworks SDK (your login) and two Steam accounts |
| R12 | Scenes and prefabs as binary files in a packaged game | text, only world cells are binary. Measure first |
| R36 | A smaller packaged game. Flappy Bird is 135.9 MB, 70 MB as a .zip (2026-12-27), about 9 MB of it the game itself | .NET 78 MB: leaving out what the scripts never use needs a look at what Coral and scripts load by name. The shaders of every render path ship, also for a 2D game (R37 takes out ray tracing). `skia.dll` 5.6 MB and `ktx.dll` in games that may not need them |
| R37 | **Next after the export, the user's go (2026-12-27): ray tracing as a project setting and a player's choice.** Project: off = its shaders are neither shipped nor prepared. On = both ways ship; at start the game asks the graphics card and the player's setting, and prepares only what that needs; turned on later in the menu: prepared then, behind a loading screen, or at the next start | Every game ships and prepares all ray tracing pipelines at start, a 2D game too, and a card without ray tracing has no path. About 16 of 22 MB of Flappy Bird's compressed shaders are ray tracing. The "NoRT" entry points of `Material_TransparentLit_Mesh` still ask for ray tracing. Unreal: `r.RayTracing` (project), card and driver, `r.RayTracing.Enable` (player), decided at start (`RenderUtils.cpp`, RenderUtilsInit) |
| T1 | Tests on macOS in GitHub's builds; tests that draw pictures there | Windows only, no graphics card |
| R31 | An installer for the editor | `cmake --install` makes a folder |
| R34 | The cabin of VoxelWorld is very dark and red inside in Ray Traced High | Seen 2026-12-26 once the voxel versions of the ray tracing passes run; the same with open windows, so not from the glass. Raster High is much lighter. Not looked into |
| R35 | Shadow rays at a ray hit next to a lamp or a glowing surface can end before they start | `ray_transmittance` (`RayHitShading.slang`) and `forwardShadowed` (`Material_TransparentLit_Mesh.slang`) start at 5 mm and end at the light's distance less 2 cm (1 cm), at least 0: Vulkan does not allow an end before the start. No fault seen from it (it was not the cause of the glass crash, tested 2026-12-27). Skip such a ray; the code is shared with meshes, so compare their pictures |

## 7. Voxels, audio, animation

| Name | What |
|---|---|
| VX-T | Never run: voxels in ray tracing on Direct3D 12 and Metal; voxels in a packaged game; Import As: Voxel Model by hand |
| VX-O | Corner shading in extra views and probe captures; Traced Occlusion there, on Chunk Meshes and on the far land; own metal, roughness and glow per voxel from glTF; models over 256 voxels a side |
| MS | Music: SoundFont instruments, Step Sequencer and Drum Kit nodes (`Music_Studio_Plan_2026-12.md`); NoxStudio on the newest NoxAudio (`19a2f9d`) |
| C9 | Stair animations: needs a character with stair clips |

## 8. Built, waiting for the user's test

Say "works" or what is wrong; the row goes then. All of it passed the tests that need no window.

| Since | What | Try it in |
|---|---|---|
| 12-26 | Preview All Components, axis resets and Irradiance Volume capture status | NoxEditor |
| 12-25 | Brighter procedural sky; TAA; the lab's and Bistro's speed work | NoxRuntime / NoxEditor |
| 12-24 | Volumetric Scattering on lights; First Person fields on Mesh and Camera; screen effects of UI documents; Particle Emitter flipbooks | NoxEditor, Inspector |
| 12-24 | Instance batches in NoxEditor and on Direct3D 12 | NoxEditor |
| 12-21 | Every tool of Sprite Frames, Tile Set and Tile Palette; 2D on Direct3D 12; a gamepad in 2D games | NoxEditor / NoxRuntime |
| 12-19 | Asset windows as docked panels with Reset Layout; Mixer strips and menus; Mesh window | NoxEditor |
| 12-18 | Render Graph timeline; World Partition, Levels, Material Graph windows | NoxEditor |
| 12-18 | Polyphony, Piano Roll, mixer faders | NoxStudio |
| 12-11 | Splash window, Package Game in the background, shipping and player settings, save games, input actions, sections that remember whether they are open | NoxEditor and a packaged game |
| 12-10 | Stand-alone editor folder; new Project Manager | NoxEditor |
| 12-05 | Voxel distance levels, voxel edits in multiplayer, falling pieces on each back end | NoxEditor / NoxRuntime |
| 11-12 | Baked acoustics | NoxEditor |

Older rounds (September and October: camera flight, units, prefab variants, glTF extras) have been in daily use since and are not listed.

## 9. Not now (decided by the user)

| Name | What |
|---|---|
| B1-B3 | ReSTIR DI broken; ReSTIR PT artifact over time; light numbers when lights change |
| B4 | Culling meshlets by their cone |
| L4 | Moving and turning a whole sub-level (built, untested) |

## 10. Small things in our libraries

| Library | What |
|---|---|
| NoxUI | Curve widgets draw their paint every frame when idle (0.07 ms); a cheaper interface shader (little gain) |
| NoxRHI | Direct3D 12: a full-screen pass costs 0.15 ms more than on Vulkan; a waitable swapchain; asking how many pipeline builds are left without waiting |
