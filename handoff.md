# Handoff: UI that was added and still needs the UI overhaul

Each of these works, but was built for function first. Please bring them in line with `docs/Editor_Style_Guide.md` and the newer Inspector
(Stack / Navigator, assignment rows, axis badges).

## NoxEditor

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

## NoxUI (library)

New for documents: a picture's `Region`, `Slice` (nine-slice) and `Filter="Nearest"`, `HoverFillImage`, `PressFillImage`, a whole-number scale,
and `Command` on Slider, CheckBox, ToggleSwitch, TextInput and Dropdown. UI Studio has no fields of its own for them yet.

## NoxStudio

- File menu: New Song, Open, Open Recent, Open Demo, Save, Save As, Load Sample, Export for Game, Export WAV, Export MIDI, Quit.
- The song's name in the title, `*` while it is not saved.
- Dialogs: Save changes, Write these tracks as notes, Replace the file, Save the song first, Export for Game, Bring back your changes, Could not open, Not saved.
- Graph: the light of an effect bypasses it, lines can be selected, deleted and connected again; dials turn with the hand.
