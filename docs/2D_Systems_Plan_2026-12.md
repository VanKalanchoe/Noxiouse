# 2D systems and the games made with them -- plan (2026-12-21)

Goal: make 2D games in Nox the way Godot 4.7 does, and prove it with games in `GameProjects/` (on the disk, not in this repository): **FlappyBird**, **Farmstead** (a farming
game with RPG parts) and **Nightfall** (a 3D top-down wave shooter). Compared with Godot 4.7.1's own class reference (`--doctool`).

## 1. Compared with Godot

| Godot 4.7 | Nox before | Nox now (this plan) | Phase |
|---|---|---|---|
| Sprite2D (region, h/vframes, flip, offset), AtlasTexture | a texture on a 1 x 1 quad | `SpriteRendererComponent`: Pixels Per Unit, region, columns / rows / frame, flip, pivot | S1 |
| CanvasItem z_index, y_sort, texture_filter, CanvasItemMaterial blend | drawn in submit order, linear filter | sorting layer / order / sort by y over sprites, tiles, lines, particles, circles and text; filter; blend | S1 |
| NinePatchRect, TextureRect tile | - | Draw Mode Sliced / Tiled | S1 |
| AnimatedSprite2D, SpriteFrames | - | `AnimatedSpriteComponent`, `.nspriteframes` | S2 |
| Camera2D (smoothing, limits, drag margins, zoom) | - | `Camera2DComponent` (+ shake, pixel snap) | S2 |
| Parallax2D | - | `Parallax2DComponent` | S2 |
| Line2D, CPUParticles2D | debug lines; 3D particles only | `LineRenderer2DComponent`, `Particles2DComponent` | S3 |
| PointLight2D, DirectionalLight2D, LightOccluder2D, CanvasModulate | - | `Light2DComponent`, `LightOccluder2DComponent`, `Environment2DComponent` | S3 |
| TileSet, TileMapLayer (atlas, collision, terrains, animated tiles, iso / hex, custom data) | - | `.ntileset`, `TilemapComponent` | T1-T3 |
| RigidBody2D, Area2D, layers / masks, one-way, capsule, polygon | box / circle, no events, no scripts | body settings, triggers, layers, capsule, polygon, one-way, events, script API | P1 |
| CharacterBody2D.move_and_slide | - | `CharacterBody2DComponent` | P2 |
| Joints, ray / shape queries | - | `Joint2DComponent`, `Physics2D` queries | P2 |
| Tween, Timer | - | `Tween`, `Timer` in scripts | S2 |
| Pixel-art import (no mipmaps, lossless) | BC7 + mipmaps always | texture setting + project default filter | S1 |

Not planned here: Skeleton2D / Polygon2D meshes, 2D multiplayer replication of the new components.

## 2. Rules

- XY plane, +Y up; an orthographic camera looks down -Z. Angles around Z, counter-clockwise. World units; the games use 1 unit = 1 pixel
  of their art and `WorldUnitsPerMeter: 16`.
- Drawing order: sorting layer (-16..15), order in layer, then (Sort By Y) lower on the screen in front, then z, then submission
  (sprites / tiles, circles, text). 2D is drawn after tone mapping: a sprite's colours reach the screen unchanged.
- Scenes from before stay as they were: `PixelsPerUnit` 0 is the old 1 x 1 quad.
- A file that cannot be read is never overwritten.

## 3. C# API (Nox.ScriptCore, script API 32)

```csharp
// --- Sprites (S1/S2) ---
public sealed class SpriteRendererComponent : Component {
    Color Color; bool FlipH, FlipV; int Frame; Vector2 Pivot, DrawSize; float PixelsPerUnit;
    int SortingLayer, OrderInLayer; Color FlashColor;
    bool SetTexture(string assetPath);                    // "Sprites/Tree.png"
    void SetRegion(float x, float y, float w, float h);   // pixels from the top left; w = 0 switches the region off
    void SetFrames(int columns, int rows);
}
public sealed class AnimatedSpriteComponent : Component {
    void Play(string animation, bool restart = false);    // the same one playing goes on unless restart
    void Stop(); bool IsPlaying; string Animation; int Frame; float SpeedScale;
    bool SetFrames(string assetPath);                     // .nspriteframes
}   // a frame's event and "finished:<animation>" arrive in OnAnimationEvent(string name)
public sealed class Camera2DComponent : Component {
    Entity Target; Vector2 Offset; float Zoom; bool Smoothing; float SmoothingSpeed;
    void SetLimits(Vector2 min, Vector2 max); void ClearLimits();
    void Shake(float trauma);                             // 0..1, adds up
    void Snap();                                          // to the target now, no smoothing
}
public static partial class Camera { static Vector2 ScreenToWorld2D(Vector2 screenPosition); static Vector2 MouseWorld2D { get; } static Vector2 WorldToScreen(Vector3d world); }
public sealed class Light2DComponent : Component { Color Color; float Energy, Radius; bool Enabled; }
public sealed class Environment2DComponent : Component { Color AmbientColor; float AmbientEnergy; Color BackgroundColor; bool Lighting; }
public sealed class LineRenderer2DComponent : Component { void SetPoints(ReadOnlySpan<Vector2> points); void Clear(); Color Color, EndColor; float Width, EndWidth; }
public sealed class Particles2DComponent : Component { bool Emitting; void Restart(); void Emit(int count); int Amount; }
public sealed class TextComponent : Component { string Text; Color Color; }
public struct Color { float R, G, B, A; Color(float r, float g, float b, float a = 1); static White, Black, Clear, Red, Green, Blue, Yellow; static Color FromHex(string); static Color Lerp(Color a, Color b, float t); Color WithAlpha(float a); }
public static class Scene { + static Entity CreateSprite(string name, string texturePath, Vector3d position); static T AddComponent<T>(Entity); }
public readonly struct Entity { + T AddComponent<T>(); string Name; Entity Parent {get;} void SetParent(Entity); }

// Tween (Godot's create_tween): steps run one after another; With() runs beside the step before.
Tween.To(Func<float> get / float from, float to, float seconds, Action<float> set).SetEase(Ease.OutBack).SetDelay(0.1f).OnComplete(() => ...);
Tween.Move(Entity, Vector2 to, float seconds); Tween.Scale(Entity, Vector2 to, float seconds); Tween.Fade(Entity, float alpha, float seconds);
Tween.Sequence().Then(tween).With(tween).Wait(0.5f).Call(() => ...).SetLoops(-1); tween.Kill();
Timer.After(float seconds, Action action); Timer.Every(float seconds, Action action); handle.Cancel();
// (all bound to the scene: gone when Play stops; tweens on a destroyed entity end by themselves)
Random2 / Noise: Rng.Range(float, float), Rng.Range(int minInclusive, int maxExclusive), Rng.Chance(float), Rng.Pick(list), new Rng(seed)

// --- Tilemaps (T1-T3) ---
public sealed class TilemapComponent : Component {
    void SetCell(int x, int y, int tile, int source = 0, TileFlags flags = TileFlags.None);  // tile: the cell of the source's grid
    int GetCell(int x, int y);                 // the source-local tile, -1: empty
    int GetCellSource(int x, int y); void EraseCell(int x, int y); void Clear();
    void Fill(int x, int y, int width, int height, int tile, int source = 0);
    void SetTerrain(int x, int y, string terrain);        // picks the picture from the neighbours, and theirs again; "" erases
    void SetTerrainRect(int x, int y, int w, int h, string terrain); string GetTerrain(int x, int y);
    string GetTileData(int x, int y, string key);         // the tile's custom data, "" when none
    Vector2Int WorldToCell(Vector2 world); Vector2 CellToWorld(int x, int y);  // the cell's centre
    bool GetUsedRect(out Vector2Int min, out Vector2Int max); Color Color; string Save(); bool Load(string cells);
}

// --- 2D physics (P1/P2) ---
public sealed class RigidBody2DComponent : Component { Vector2 Velocity; float AngularVelocity; float GravityScale; float Mass {get;} bool Awake;
    void AddForce(Vector2 newtons); void AddImpulse(Vector2 impulse); void AddTorque(float); void SetPosition(Vector2 position, float angleRadians = 0); }
public sealed class CharacterBody2DComponent : Component { Vector2 Velocity; bool IsOnFloor, IsOnWall, IsOnCeiling; Vector2 FloorNormal, WallNormal;
    bool MoveAndSlide(float deltaTime);  // moves by Velocity, sets it to what is left; true when it touched something
    void Teleport(Vector2 position); int CollisionCount; Entity GetCollision(int index); }
public static class Physics2D { static Vector2 Gravity;
    static bool Raycast(Vector2 from, Vector2 to, out RaycastHit2D hit, uint mask = ~0u, bool triggers = false);   // hit.Entity, Point, Normal, Fraction
    static Entity[] OverlapCircle(Vector2 center, float radius, uint mask = ~0u, bool triggers = false); static Entity[] OverlapBox(Vector2 center, Vector2 halfSize, uint mask = ~0u, bool triggers = false);
    static Entity OverlapPoint(Vector2 point, uint mask = ~0u, bool triggers = false); }
// EntityBehaviour: protected virtual void OnCollisionEnter2D(Collision2D c) / OnCollisionExit2D(Entity other) / OnTriggerEnter2D(Entity other) / OnTriggerExit2D(Entity other)
//   Collision2D: Entity Other, Vector2 Point, Normal, float ImpactSpeed. A character body counts as a body for triggers.

// --- Audio (A) ---
Audio.PlayOneShot2D(path, volume, bus)  // as before
SoundHandle Audio.Play(string path, in SoundParams p);  // Volume, Pitch, PitchRandom, VolumeRandom, Bus, Loop, Position (null: 2D), FadeIn, Delay, Priority
handle.Stop(fadeOut); handle.Volume; handle.Pitch; handle.IsPlaying; handle.FadeTo(volume, seconds);
Music.Play(path, fadeSeconds = 1f, loop = true); Music.Stop(fadeSeconds); Music.CrossfadeTo(path, seconds); Music.Volume; Music.Current; Music.SetLayer(name, volume, seconds)
```

Positions and velocities are world units (and units / s); forces are SI, converted by World Units Per Meter.

## 4. Status

| Phase | What | Status |
|---|---|---|
| F0 | components, assets, saving, hooks | built |
| S1-S3 | sprites, frames, camera, parallax, lines, particles, lights | built; offline tests, seen in the games |
| T1-T3 | tile sets, tilemaps, terrains, isometric and hexagonal grids | built; offline tests |
| P1-P2 | bodies, triggers, layers, characters, joints, queries | built; offline tests |
| E1-E3 | editor: template, 2D view, cards, Sprite Frames, Tile Set, Tile Palette | built; open: every tool by hand in the windows |
| A | Audio.Play, Music, songs and effects as text | built; offline tests |

Open: 2D on Direct3D 12 and a gamepad in the 2D games are not tested.

