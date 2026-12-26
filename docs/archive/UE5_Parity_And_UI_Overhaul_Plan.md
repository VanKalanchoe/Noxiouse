# UE5 Parity & Flat UI Overhaul Master Plan

Tracks every confirmed user requirement so nothing is dropped across turns.

## 1. Strict Verification Rules
- **NEVER guess or lie** about Unreal Engine 5 or Noxiouse rendering/UI.
- Always verify against actual UE5 source/shaders/project assets (when installed) and **real rendered `NoxEditor.exe` screenshots**.

## 2. UE5 First Person Template 1:1 Visual Parity
- **Floor**: Placed at exact `(0, 0, 0)` (never lowered).
- **Tonemapper**: Verify UE5's ACES Filmic tonemapper vs Noxiouse's `Tonemapping.slang` (default Hable UC2) and match UE5's crisp daylight color response.
- **Visible Sun + Midday Lighting**: Ensure the sun disc, Mie solar halo, and directional lighting are visibly present and naturally positioned (not hidden/dimmed, no black cloud-shadow blotches on floor).
- **Procedural Sky & Volumetric Clouds**: Match UE5 First Person Template (`DirectionalLight` + `SkyAtmosphere` + `SkyLight` + `VolumetricCloud` + `ExponentialHeightFog`): bright azure zenith, luminous horizon haze, crisp white puffy cumulus clouds, clean sky-blue lower hemisphere.
- **WorldGrid & WorldGridMaterial**: True 1:1 match with UE5 at close, medium, and far distances — exact line weights, opacity, subtle dark axis lines (never neon, never overly harsh/popping over the floor).

## 3. UI Theme & Complete Panel Overhaul
- **Strict Flat Design Rules (MANDATORY — never violate):**
  1. **Toolbar buttons blend seamlessly into the bar at rest (`background: transparent`, ZERO gray box fills, ZERO borders at rest)** — subtle flat tonal fill ONLY on `:hover` or `.on`/active.
  2. **Zero 1px borders around controls** (buttons, inputs, sliders, channel rows, toolbar groups). Use `1px` hairlines ONLY where docked panels meet.
  3. **Clean, un-cramped typography & icons** — never pack tiny text strings (`Auto User Break Linear Const Abs Norm Stack`) into a narrow header, and never stretch SVGs with `preserveAspectRatio="none"` (circles/diamonds must stay geometrically crisp).
  4. **Iterate 1 panel at a time** with: (a) Panel purpose + Keep vs Merge analysis, (b) Real `NoxEditor.exe` Before screenshot, (c) Real `UE 5.8` (or Godot 4) reference screenshot, (d) Full-viewport (`100vw × 100vh`) resizable After concept.
- **Base Theme**: Modern Flat Dark Slate (`#14161B` chrome/tab rows, `#1B1E25` panels, `#16181E` recessed work canvas, `#232730` hover/inputs, crisp `1px` `#262B35` panel dividers only) with **crisp white (`#F4F5F7`) active tab/selection underlines** instead of blue lines.
- **Style**: Modern flat design with **subtle `4px` rounded corners** (never extreme pills, no muddy blending).
- **Do NOT touch Content Drawer's layout/design** (keep it as-is; it inherits clean theme tokens).
- **Overhaul every other panel & window**:
  - Main Editor Shell (MenuBar, TabRow, Viewport TopBar & ToolStrip, StatusBar)
  - Scene Hierarchy
  - Inspector
  - Project Manager (clean flat cards, live disk auto-refresh, clean error handling)
  - Timeline / Animation Editor
  - Material / Node Graph Editor
  - Output Log, Profiler, Render Graph, Settings windows
- **Layout & Scaling Robustness**:
  - **NoxUI Standalone Library (`NoxCore/vendors/NoxUI`)**: Full permission to fix bugs, refine rendering, and extend `NoxUI` cleanly.
  - **Flexible, Scalable, No Hardcoding**: All visual styling, spacing, borders, and typography must remain data-driven via `.nstyle` tokens/classes and `NoxUI` layout rules — no hardcoded pixel/color hacks unless genuinely justified (like UE/other engines).
  - **Improve without relocating**: Preserve existing button placements (MenuBar, centered Play pill, Scene Tab Row next to Hierarchy, Content Drawer untouched) while visually upgrading every panel, border, card, input, splitter, and window across the whole editor.
  - Floating panels clamped below MenuBar (never hardstuck; fixed in `UIWindow.cpp` & `UIDockSpace.cpp`).
  - Multi-panel splitters individually resizable by default.
  - Readable typography & clean proportions across `100% / 150% / 200%` Windows DPI scaling and `1080p / 1440p / 4K` (`24"` / `27"` — user's primary: `1440p 100% 27"`).
