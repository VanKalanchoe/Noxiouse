# Editor UI overhaul plan (December 2026)

Status: **design agreed, nothing built yet.** The concept pictures are in `docs/ui-concepts/`.

The editor's settings panels (Project Settings, the Input editors, Renderer Settings) looked dated next to the Content Drawer and
the Scene Hierarchy: collapsing sections inside collapsing sections, cards inside panels, long help texts, text too small to read
from a normal distance on a 27-inch monitor, and a full-width "Scene: Main + Play" bar that wastes a row above every panel. This
plan replaces that look with one flat, rounded, modern style for the whole editor.

## 1. Decisions (agreed with the user, concept rounds 3-4, picture `ui-concepts/style-F.png`)

| Topic | Decision |
|---|---|
| Overall style | "Flat + Soft": flat surfaces with no borders at rest, rounded corners on everything (buttons, fields, rows, keys) |
| Colour | **No blue** anywhere. Neutral greys, white for "on / selected / active". Red only on the confirm button of an "Are you sure?" box |
| Buttons | **Every button looks the same and stays neutral**: one dim grey fill, white text, an icon, the same height, rounding and padding; under the mouse it gets slightly lighter grey. No white "main" button, no black text, no coloured buttons (Save, Add, Open, Delete all alike) |
| Destructive actions | Delete / Remove look like every other button, also under the mouse. **Red appears only in the "Are you sure?" box**, on its confirm button (dim red fill, red text and icon) |
| Icons | **Every button has an icon** (Lucide icon set), and so do the category list, key chips and menus |
| Labels | **No "..." on any label** ("Open", not "Open..."; "Browse", not "Browse..."), including search placeholders |
| Text | Inter font; body 16-17 px, headings 28 px, nothing below 13 px (13 px only for small upper-case column titles) |
| Selected option | Lighter grey fill with white text (segmented controls such as Button / Axis 1D / Axis 2D / Axis 3D) |
| Text fields | Grey fill, no border; a light-grey edge only while typing in it |
| Switches / slider / checkbox | White when on (dark knob / dark check mark), grey when off |
| Context tabs | Flat underline (white line under the selected tab), no box |
| Collapsible rows | Rounded; an opened row becomes one rounded block with its settings inside. No box inside a box, no nested collapsing |
| Help text | Tooltips; at most one short muted line under a page title |
| Gamepad buttons | Neutral rings with the letter (A, X), not coloured |
| Play bar | Only above the viewport: the full-width document bar goes; scene tabs and Play / Pause / Step / settings move into the viewport's own top row. The existing viewport toolbar (Move / Rotate / Scale / Snap) stays as it is |

## 2. Experiment to try in the editor before deciding (do not forget)

A theme setting in the `.nstyle` file, hot-reloaded, so the user can flip it and look:

| Setting | Values | Default | Question |
|---|---|---|---|
| `category_icons` | `mono` (one-colour icons) / `color` (coloured icon tiles, like macOS System Settings) | `mono` | The user leans to one colour; try both |

Decided in round 4 (no longer an experiment): the Delete button. Options tried as pictures: red text, red under the mouse, always
red, every button tinted by meaning (green Save / Add, red Delete, amber risky) always or only under the mouse. The user chose:
all buttons neutral, red only in the "Are you sure?" box (`ui-concepts/delete-button-options.png`, `ui-concepts/tinted-buttons.png`).

## 3. Steps

| Step | What | Where | Status |
|---|---|---|---|
| U0a | Inter font in the editor (TTF + OFL licence) and as the theme's default font | `NoxEditor/assets/fonts/inter` | Not built (user approved adding it) |
| U0b | SVG icons: NoxUI reads Lucide SVG files (path, line, polyline, polygon, circle, ellipse, rect; path commands M L H V C S Q T A Z) and strokes them into the draw list; colour, size and stroke width come from the theme | NoxUI + `NoxEditor/assets/icons/lucide` (ISC licence) | Not built (user approved; SVG chosen over the icon font because stroke width stays changeable) |
| U0c | Theme tokens rewritten for the no-blue palette; `category_icons` setting | `DefaultDark.nstyle`, NoxUI theme | Not built |
| U1 | Shared widgets in the new style: icon button, text field (focus edge), segmented control, switch, slider + number field, checkbox, key chip, underline tabs, rounded expandable rows, category sidebar with search; remove the hard-coded small font sizes (10-14 px) and every "..." label | NoxUI widgets, `InspectorWidgets.cpp`, `UIPropertyRows.cpp`, editor panels | Not built |
| U2 | Editor shell: remove the document bar; scene tabs + play controls in the viewport's top row | `EditorLayer::BuildUI` | Not built |
| U3 | Project Settings: category list + search + flat pages | `ProjectSettingsPanel.cpp` | Not built |
| U4 | Input page in one screen (Godot-like): context tabs, type an action name + Enter, bindings as key chips, "+" listens for a key / button / stick, inline dead zone / fires / rebind / consume; the IA_ / IMC_ assets are created and saved for the user; scripts unchanged (`Input.Action("Jump")`) | `ProjectSettingsPanel.cpp`, `InputAssetEditors.cpp` | Not built |
| U5 | Renderer Settings in the same layout (categories, switches, slider + value field, dependent rows indented and dimmed) | Renderer Settings panel | Not built |
| U6 | Asset editor headers (the tab names the file; no file name next to Save; save message as a toast), then the remaining panels | Asset editors, other panels | Not built |

Each step: a screenshot to the user, then the docs (manual + technical page) in the same commit, per CLAUDE.md.

## 4. Concept history (for reference)

- Round 1 (`ui-concepts/concept-1-play-bar.png` ...): layouts. Accepted: play bar over the viewport only; flat settings pages.
- Round 2: three control styles. A "Crisp" (depth, keycaps, glow) rejected as "a basic template, AI-generated look"; B "Flat"
  liked; C "Soft" liked for its rounded shapes and icons.
- Round 3: D (flat + soft), E (white main button), F (no blue, one button look, icons everywhere) = the agreed style.
- Round 4: G (every button dim and tinted by meaning) vs H (tinted only under the mouse). The user preferred H, then asked what
  modern sites do (neutral buttons, red only for destroying): all buttons neutral, red only in the "Are you sure?" box.
- Note from the user on B: text and icons looked rough "from far". That was the 2x picture scaled down by the image viewer, not
  the design; check sharpness again on real editor screenshots.
