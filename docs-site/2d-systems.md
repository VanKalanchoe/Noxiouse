# 2D Systems (sprites, tilemaps, lights, physics)

2D content lives in the same scene as 3D: entities on the X / Y plane, seen by an orthographic camera that looks down -Z. The components are in `Scene/Components2D.h`; the plan with the comparison to Godot 4.7 is `docs/plans/2D_Systems_Plan_2026-12.md`.

---

## 1. Drawing (`Renderer2D`)

- One order over everything: sorting layer (-16 to 15), order in layer, sort by y, z, then submission. Sprites, tiles, circles, line strips, particles and text share it.
- Mesh shaders write the quads (`Sprite2D.slang`); there is no limit on their number. Tilemaps keep their chunks of 16 x 16 cells on the GPU and write only the ones that changed.
- 2D is drawn after tone mapping, so a sprite's colours reach the screen unchanged.
- A frame that shows only 2D (Environment 2D with a flat background and nothing 3D) leaves all 3D passes out.
- Lights are added per pixel (`Light2D.slang`). `Light2DShadows.slang` finds how far each light sees in each direction; the shadows are soft.
- `TextureSpecification::pixelArt` cooks a texture without compression and mips.

---

## 2. Scene and assets

| Part | What it does |
| :--- | :--- |
| `SpriteFramesAsset` (`.nspriteframes`) | named animations cut from sheets: frames, times, loop, events |
| `SpriteAnimator` | which frame an animated sprite shows, each event once at every frame rate |
| `CameraMotion2D.h` | Camera 2D (target, smoothing, limits, shake, pixel snap) and Parallax 2D |
| `ParticleSimulation2D` | 2D particles on the CPU, moved exactly at every frame rate |
| `TileSetAsset` (`.ntileset`) | sources, tiles, collision, terrains, animation, custom data |
| `TilemapData`, `TilemapEdit`, `TileTerrain` | the cells, editing them, and the terrain brush |
| `TileGrid` | square, isometric and hexagonal grids |
| `TilemapCollision` | static colliders per chunk, joined where tiles touch |

A `.nspriteframes`, `.ntileset` or tilemap text that cannot be read is kept as it is and never written over.

---

## 3. Physics (`Physics2DWorld`)

- Box2D v3, stepped at the scene's fixed tick and drawn between two ticks.
- Positions and velocities are world units, forces are newtons, gravity is m/s2; World Units Per Meter converts.
- Shapes: box, circle, capsule, polygon, open chain and spline; one-way boxes and polygons.
- `CharacterBody2DComponent::MoveAndSlide` tells floor, wall and ceiling apart, walks slopes, snaps to the floor and rides platforms.
- Triggers and contacts reach the scripts once, after the frame's physics and before `OnLateUpdate`. Scripts may create and destroy entities in them.

---

## 4. Editor

- `Entities2D` makes the ready-made entities of the menu **2D**; `Editor2D` paints tiles and drags polygon points in the viewport.
- `SpriteFramesEditor`, `TileSetEditor` and `TilePalettePanel` share the sheet view of `Asset2DEditor`.
- `Inspector2D` adds the buttons and notes of the 2D cards.

---

## 5. Tests

The sections of NoxToolsTest: `Sprite2DTests.inl`, `TilemapTests.inl`, `Physics2DTests.inl`, `Rendering2DTests.inl` and `Editor2DTests.inl`. `Tests/ScriptCoreTests` runs tweens, timers and random numbers without the engine. Not planned yet: skeletons and meshes for 2D, and replication of the 2D components in multiplayer.
