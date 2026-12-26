# Editor workspace iterations

Approved direction, 2026-12-20. Use this file with Editor_Style_Guide.md. The baseline below describes the editor before iteration 1. Proposed features remain open until verified.

| Order | Scope | Status and acceptance |
|---|---|---|
| 1 | Unified Slate and main editor | Approved and built. Shared surface tokens, full-height XYZ, right-aligned values, units in tooltips, no World Size. Counts live in the Hierarchy footer and log counters on the right. |
| 2 | Shared document host and layout persistence | Scene, prefab and UI documents share a stable tab row with search and restoration. Asset editors open floating, with remembered geometry. |
| 3 | Main editor refinements | Inspector passes 1 and 2 built. Mesh and Material revision 3 built. Fixed inline Transform and Directional Light A with Cast Shadows and Temperature built. Point Light A built. Spot Light A built. Inspector reset A and Rect Light A built. Disc Light A built. Color A and Environment Light A built. Reflection Probe A built. Review Irradiance Volume next. Continue component by component before revisiting Prefab and UI Studio. Leave Hierarchy and Content Drawer layouts alone unless requested. |
| 4 | Timeline and Animation Clip | Complete redesign. Scene Timeline appears below the viewport only while open. Closing removes its tab. No permanent status bar entry. Clip tracks stay in their own document. |
| 5 | Prefab and UI Studio | Peer documents beside the level, preserving scene state and save behavior. |
| 6 | Texture and Sound | Preview documents and tile audition. Preserve source files. |
| 7 | Material, Mesh and Animation | One editor at a time, beginning with the common preview and navigation patterns. |
| 8 | VFX and Mixer | Isolated effect preview and live mixing workflows. |
| 9 | Profiler, Render Graph and remaining tools | Captures, settings and transient tools. |

For each iteration capture the actual current panel, compare the installed Unreal editor and source, explain what should be kept or integrated, present a resizable concept, then implement the selected design. Check normal and narrow layouts, persistence, keyboard focus, undo and data safety. Record verification in the plan. Ask separately before committing to major simulation, rigging or cooking changes.

## Unified Slate verification

Release NoxEditor in a copy of UE5ParityTest at 1280 × 720, 1920 × 1080 and 2560 × 1421. The 1080p capture confirms Chrome #20252E on the bars and idle inputs, PanelSurface #282E38 on the toolbar and both viewport overlays, SelectionSurface #323A47 and SectionSurface #333B48. Measured 34 px axis fields, 36 px section headers and a 36 px status bar. Verified X reset, Ctrl+Z and opening Output Log from the right. The standalone NoxUI tests cover the themed prefix and shared token overrides. Review document placement first, then concept the full Inspector before redesigning individual asset editors.

## Previous Modern Slate prototype (superseded)

Release NoxEditor on a copy of UE5ParityTest. Checked 1280 × 720, 1920 × 1080, 2560 × 1421 and 3840 × 1421 client areas. The display limited height to 1421. At 1920 × 1080 all three Position fields measured 34 px high with 22 px badges. Sampled menu #282D36, tab row #111317, section #292E38, panel #1B1E25 and field #12151A. Scale X reset changed the cube width from 600 to 100 cm. Undo restored 600 cm. Chromium software-rendered concept checks covered 1080p, 1440p and 2160p. The standalone pmview harness was unavailable. Full-height 4K and high-DPI engine verification remain open.

## Baseline and proposals

## The rule for opening something

Keep an actor and its result visible together. Reserve the document strip for scenes, prefabs and UI screens. Open Material, Mesh and VFX in separate resizable windows. Give that document the same left, center, right and lower docking regions. Keep the document strip stationary when the contents change. When the task works on the current scene, open a dock inside that scene. Keep a floating option for another monitor.

## Shell and scene

| Surface | Current host | Recommended behavior and first improvements |
|---|---|---|
| Project Manager | Separate startup experience | Keep separate. Show recent projects with paths, readable age, missing-file recovery and project search. |
| Menu, Play, document strip | Global menu and scene chip | Keep positions. Share one document strip across all editors. Active file owns Save, Undo and shortcuts. Keep Play tied to the level and name the target in its tooltip. |
| Viewports | Center with internal splits | Keep center. Make the active view clear. Retain camera, shading and split arrangement per scene. Offer maximize and restore without moving adjacent docks. |
| Scene Hierarchy | Left dock | Keep left. Visibility column, reveal selection, filters, isolate, lock and folder actions. Preserve suffixes of similar names when truncating. |
| Inspector | Right dock | Keep right. Group using full-width header bands, line up values and separate field surfaces. Pin selection, show changed properties and reset individual overrides. Keep asset thumbnails and browse actions in production. |
| Levels | Floating tool | Tab next to Scene Hierarchy. Highlight current level. Keep load, visibility and lock states distinct. Offer move selection to level. |
| World Partition | Floating tool | Scene map tab next to Viewport with selection linked to Hierarchy. Offer split view. On unconverted scenes show a compact setup form and a conversion review instead of the large empty window visible in the capture. |
| Scene Timeline | Floating asset window | Bottom dock under Viewport. Show actor tracks, key selection, transport, frame snapping, range and optional curves. Selecting a track should reveal its target. Preserve preview rollback on save, close and Play. |
| Output Log | Drawer or dock | Keep both. Share bottom stack with Timeline. Search, severity counts, pause scrolling, navigate errors to source. Opening it must not discard the timeline position. |
| Content Browser | Drawer or dock | Keep current layout. Use the same bottom stack when pinned. Double-click opens or focuses the right document. Keep quick previews on tiles. |
| Voxel brush | Viewport tool | Contextual left tool tab during painting. Keep brush radius and mode close to the cursor. Restore previous selection and tool on exit. |
| Spline editing | Viewport tool | Keep handles in the scene. Put selected point properties, tangent type and snapping in Inspector. |
| Play controls and status | Global bar | Preserve placement. Compact Play options popover and persistent capture, warning and save indicators. |
| Preview Scene Settings | Floating tool and asset subpanel | Right tab in the preview that owns it. Expose environment, floor, lighting and reset there. Keep preview state distinct from level lighting. |

## Documents and asset types

| Surface | Current host | Recommended behavior and first improvements |
|---|---|---|
| Prefab | Replaces scene context and label | Peer tab with independent scene, editor camera, selection, history and dirty indicator. Save via File > Save. Close with Save, Discard or Cancel. Preserve the level and any unsaved edits. Failed save keeps the tab open. |
| UI Studio | Only asset opting into workspace tabs | Preserve the tab, align its origin with Main. Left Add Element and Navigator, center Viewport or XML Code, right Properties, Interactivity, Data and Resources. Reveal Animation below only when needed. Add device presets and safe-area preview. |
| Material | Floating with internal docks | Document with preview center, Details right and Preview Scene Settings beside it. Show overrides and a jump to the linked graph. |
| Material Graph | Floating graph | Document. Preview and Details left, graph center, Palette right, Stats below on demand. Make compile errors navigable and preserve the last valid preview. |
| Static Mesh | Floating Mesh editor | Document. Outline left, preview center, Details right. LOD comparison, UV channel and collision overlays, material-slot isolation. |
| Skeletal Mesh | Floating Mesh editor | Document. Searchable bone tree, sockets, morph targets, curves and skin influence inspection. Keep shared skeleton changes distinct from mesh-only changes. |
| Skeleton | No separate registered editor | Start with a skeleton view of the skeletal workspace. Shared changes need impact review across dependent clips and meshes. |
| Animation Clip | Floating, default 620 × 720 | Document. Large preview, bone and asset navigation left, selected details right. Place sync markers, notifies, curves and range below the preview on separate tracks. Keep transport outside scrolling tracks. |
| Animation Graph | Floating graph | Document. Parameter list, graph and preview. Add live active-state trace, transitions, blend weights and navigation to clips. Keep state machines nested in the same document. |
| VFX | Floating Layers, Parameters, Details and time bar | Document. Add an isolated effect preview, layers and parameters on the left, selected module stack on the right, time lanes and curves below. Preserve an explicit level-preview option. A Niagara-style programmable simulation graph is a separate runtime decision. |
| Texture | No dedicated Texture2D factory | Document for .ntex. Fit and 1:1, channels, alpha checkerboard, mip selector, dimensions, format, memory estimate, source and reimport. Present only settings the importer supports. |
| Sound | No dedicated AudioClip factory | Tile audition plus waveform document. Seek, loop region, source info, sample rate, channels and import settings. Preserve source files. Verify cooking and streaming separately. |
| Audio Graph | Floating graph | Document. Keep parameter and node details local, add audition transport, level meters and clear output routing. Stop preview on close. |
| Mixer | Floating tool | Bottom dock for live mixing, expandable to full workspace. Preserve meters and transport while switching to the scene. Bus selection drives effect details. Retain unsaved change prompt. |
| Input Action | Floating single form | Compact asset details tab on the right with triggers, modifiers and links to contexts. Keep scene Inspector selection intact. |
| Input Mapping Context | Floating single form | Document for binding matrix, conflicts, device filtering and live input capture. Link actions to their details tab. |

## Configuration, diagnostics and transient surfaces

| Surface | Current host | Recommended behavior and first improvements |
|---|---|---|
| Project Settings | Floating tool | Single reusable document with search across all categories, changed settings and clear save scope. Keep Description, Maps, C# Scripts, Rendering, Input, Packaged Game, Physical Surfaces and Units together. |
| Input settings | Project Settings page | Keep it there for startup bindings. Open referenced mapping contexts by name. |
| Renderer Settings | Floating tool | Live tuning dock beside Inspector to judge changes in the viewport. Keep saved rendering defaults under Project Settings. Clearly label temporary changes and explicit apply-to-project action. |
| Keyboard shortcuts | Floating list | Searchable editor preferences page with quick lookup on demand. Show conflicts and distinguish physical keys from letters. |
| Profiler | Floating tool | Quick performance summary in the status bar. Detailed capture as a document, detachable for a second monitor. Link thread spans to scope table, allow selection and comparison. |
| Render Graph | Floating tool | Analysis document with synchronized pass list, timeline, resources and texture inspection. Keep a pinned frame stable. Hide secondary commands in overflow when narrow. |
| Import, new asset, packaging, save prompts | Task-specific dialogs | Keep temporary decisions in compact dialogs. Send long jobs to status and Output Log. Reserve blocking prompts for actions that could lose work. |

## Local evidence

Nox files under E:/dev/noxiouse include NoxEditor/src/EditorLayer.cpp, EditorLayerCommands.cpp, Panels/AssetEditorManager.cpp, AssetWindowLayout.cpp, TimelineEditor.cpp, AnimationClipEditor.cpp, VfxEditor.cpp and the individual asset editor factories. NoxCore/vendors/NoxUI/tools/NoxUIEditorLib/src/UIEditorWorkspace.cpp defines the UI Studio dock. NoxEditor/assets/themes/DefaultDark.nstyle supplies the live colors.

Installed UE 5.8 under C:/Program Files/Epic Games/UE_5.8/Engine. Source/Editor/LevelEditor/Private/SLevelEditor.cpp places Sequencer, ContentBrowserTab1 and OutputLog together. Source/Editor/UnrealEd/Private/Toolkits/AssetEditorToolkit.cpp supports multiple open locations and layout persistence. Source/Editor/AnimationEditor/Private/AnimationEditor.cpp declares skeleton, preview, curves, asset browser and details tabs. Source/Editor/UMGEditor/Private/BlueprintModes/WidgetDesignerApplicationMode.cpp describes the designer workspace. The recommendations are Nox design choices, not a feature-by-feature parity certification.

## Interface added for function first (the backlog's E6)

Each of these works, but was built for function first. Please bring them in line with `docs/Editor_Style_Guide.md` and the newer Inspector
(Stack / Navigator, assignment rows, axis badges).

### NoxEditor

| Where | What was added | Code |
|---|---|---|
| Project manager | template "2D" (uses its own picture path) | `NoxEditor/src/ProjectManager/ProjectLibrary.cpp` |
| Scene Hierarchy, right-click, 2D | Sprite, Animated Sprite, Tilemap, 2D Camera, 2D Light, 2D Particles, Environment 2D | `NoxEditor/src/Entities2D.cpp` |
| Inspector | cards of all 2D and Physics 2D components; buttons Paint, Edit Tile Set, Edit Sprite Frames, Add Sprite Renderer, Turn On 2D Lighting; Lit Layers field; status notes | `NoxEditor/src/Panels/Inspector2D.cpp` |
| Inspector, UI Document | field "Whole Number Scale" | component reflection |
| Content Browser, right-click a texture | Pixel Art, Create Sprite Frames, Create Tile Set | `NoxEditor/src/Panels/ContentBrowserPanel.cpp` |
| Content Browser, Add | Sprite Frames, Tile Set (with their colours) | same |
| Window: Sprite Frames | sheet, frame strip, preview, animation list, details | `NoxEditor/src/Panels/SpriteFramesEditor.cpp` |
| Window: Tile Set | sheet with Select / Terrain / Animation, polygon shape tools, source list, details | `NoxEditor/src/Panels/TileSetEditor.cpp` |
| Window > Tile Palette | seven tools, flip and rotate, options, terrain list | `NoxEditor/src/Panels/TilePalettePanel.cpp` |
| Viewport, view menu | view "2D" with its pixel grid; outlines and handles for 2D colliders, lights and tiles | `NoxEditor/src/Editor2D.cpp`, `EditorViewport.cpp` |
| Project Settings > Rendering, card 2D | 2D Texture Filter | `NoxEditor/src/Panels/ProjectSettingsPanel.cpp` |
| Renderer Settings > Diagnostics | check box "FPS Counter (Alt+F3)" | `NoxEditor/src/Panels/RendererSettingsPanel.cpp` |

The FPS counter in the game's picture (right edge, `StatsOverlay::DrawFps`) is drawn with Renderer2D text, not with NoxUI.

### NoxUI (library)

New for documents: a picture's `Region`, `Slice` (nine-slice) and `Filter="Nearest"`, `HoverFillImage`, `PressFillImage`, a whole-number scale,
and `Command` on Slider, CheckBox, ToggleSwitch, TextInput and Dropdown. UI Studio has no fields of its own for them yet.

### NoxStudio

- File menu: New Song, Open, Open Recent, Open Demo, Save, Save As, Load Sample, Export for Game, Export WAV, Export MIDI, Quit.
- The song's name in the title, `*` while it is not saved.
- Dialogs: Save changes, Write these tracks as notes, Replace the file, Save the song first, Export for Game, Bring back your changes, Could not open, Not saved.
- Graph: the light of an effect bypasses it, lines can be selected, deleted and connected again; dials turn with the hand.
