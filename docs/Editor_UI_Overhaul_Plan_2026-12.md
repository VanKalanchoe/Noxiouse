# Editor UI overhaul plan (December 2026)

Status: **design agreed; U0 (font, icons, colours) U1 (button icons, shapes, sizes, key chip, category sidebar, no "..." labels) U2 (play controls and tabs above the viewport) U3 (Project Settings by category) U4 (Input page in one screen) U5 (Renderer Settings by category) and U6 (asset editor toolbars, last blue marks) built 2026-12-11; U7 (fixes after the user's first test: contrast, font weights, selection, page width, Hierarchy icons, Input page as concept F) built 2026-12-12, not yet seen in the running editor.** The
concept pictures are in `docs/ui-concepts/`; `u0-widgets.png` and `u0-new-project.png` are the built U0 state, drawn on the CPU from
NoxUI's real draw list (the tool that rasterizes it like `UIPrimitives.slang`), not screenshots of the editor.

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
| U0a | Inter font in the editor (TTF + OFL licence) and as the theme's default font | `NoxEditor/assets/fonts/inter` | **Built** 2026-12-11. Inter 4.1 (Regular, Medium, SemiBold, Bold, Italic). The user chose "Inter everywhere": `RegisterEngineUIAssets` (`NoxCore/UI/EngineUIAssets`) is called by the editor's `UILayer` and by NoxRuntime, so the editor, game UI in Play, UI Studio and packaged games all use it (game text that names its own font keeps it; the 3D world-text component still defaults to Open Sans) |
| U0b | SVG icons: NoxUI reads Lucide SVG files and draws them in any colour and size; stroke width changeable | NoxUI `UISvgIcons` + `NoxEditor/assets/Icons/lucide` (ISC licence) | **Built** 2026-12-11. All 1539 Lucide 0.460.0 icons in `assets/Icons/lucide` (the existing `Icons` folder: `icons` would be the same folder on Windows). Each icon is rasterized by NoxUI's SVG rasterizer once per pixel size (white, anti-aliased) into a texture and drawn tinted, so it stays sharp at any UI scale (`UIDrawList::GetRasterScale`); a new stroke width re-rasterizes into the same texture. Rasterizer fixes for Lucide: round / square caps, round joins (bevels otherwise), zero-length round-capped lines as dots, `<rect rx ry>`. Checked against Chromium on all 1539 icons at 32 px: mean difference 2.5 / 255, worst 6.3 / 255. Used by `UIIcon` (`Glyph="lucide:<name>"`) and `UIIconButton::FromSvg`; Package Game copies the folder |
| U0c | Theme tokens rewritten for the no-blue palette; `category_icons` setting | `DefaultDark.nstyle`, NoxUI theme | **Built** 2026-12-11. Tokens from concept F (`Background` #111318 ... `Accent` #EDEEF2 white, new `OnAccent` #111318 for the tick / knob on a white fill, `SurfaceOn` for a button that is on); every style resolved and checked for leftover blue (none). New theme map `settings:` (`UITheme::GetSetting`), with `category_icons: mono` -- read by the settings sidebar in U3 (nothing reads it yet). The `primary` button variant meant two things: an action button (now looks like every button) and "on / selected" (mode buttons, Mute / Solo, picked rows, Save while unsaved, the segmented control's pick): those use the new variant `on` |
| U1 | Shared widgets in the new style: icon button, text field (focus edge), segmented control, switch, slider + number field, checkbox, key chip, underline tabs, rounded expandable rows, category sidebar with search; remove the hard-coded small font sizes (10-14 px) and every "..." label | NoxUI widgets, `InspectorWidgets.cpp`, `UIPropertyRows.cpp`, editor panels | Built 2026-12-11: `UIButton::Icon` / `AutoIcon` / `IconReplacesText` + the editor's table (`EditorButtonIcons.cpp`); theme shapes (radius 10, no edges at rest, focus edge, 16 px text); underline tabs (`tab_indicator`); `UIKeyChip`, `UICategorySidebar`; red confirm (`ShowConfirm(..., destructive)`); 72 "..." labels and the "+ " prefixes removed; sizes below 13 px raised. Switch, slider, segmented control and checkbox kept their NoxUI widgets, drawn from the theme tokens (no blue). NoxUI tests pass; CPU drawings `ui-concepts/u1-*.png`. Not seen in the running editor |
| U2 | Editor shell: remove the document bar; scene tabs + play controls in the viewport's top row | `EditorLayer::BuildUI` | Built 2026-12-11: `m_ViewportTopRow` heads the Viewports panel (tabs left, Lucide play pill centred, net status right); the tab strip moves to `m_AssetTabRow` while an asset editor is shown; ktx2 play icons no longer loaded; Window > Toolbar renamed Play Controls. Syntax-checked; not seen in the running editor |
| U3 | Project Settings: category list + search + flat pages | `ProjectSettingsPanel.cpp` | Built 2026-12-11: `UICategorySidebar` (Project: Description, Maps, Packaged Game; Engine: Rendering, Input, Physical Surfaces) + one flat page each (`BeginPage`: title, muted line, help in its tooltip); search hides rows and categories; `UIPropertyRows` 16 px labels and theme colours. CPU drawing `ui-concepts/u3-project-settings.png`; not seen in the running editor |
| U4 | Input page in one screen (Godot-like): context tabs, type an action name + Enter, bindings as key chips, "+" listens for a key / button / stick, inline dead zone / fires / rebind / consume; the IA_ / IMC_ assets are created and saved for the user; scripts unchanged (`Input.Action("Jump")`) | `ProjectSettingsPanel.cpp`, new `InputSettingsPage.h/.cpp`, `NoxCore/Input/InputMapEditing.h/.cpp` | Built 2026-12-11: tabs per start context (+ New Context / Turn On From the Start), Priority / Open Context / Not From the Start, "New action name, then Enter" (makes `Input/IA_<Name>` and, with no start context, `IMC_Default`), one block per action with key chips (direction arrows; a chip menu sets Up / Down / Left / Right or changes the key; x removes), "+" listens for a key / gamepad button / stick (mouse buttons as buttons in the row), Value / Fires / Dead Zone / Consume Input / Players Can Rebind inline, Open Action; writes the assets at once, refuses while an asset window has unsaved edits. `Input.Action("Jump")` now finds `IA_Jump`. No delete of an action on the page (Content Browser). 17 offline checks; picture `docs/ui-concepts/u4-input.png`; not yet seen in the running editor |
| U5 | Renderer Settings in the same layout (categories, switches, slider + value field, dependent rows indented and dimmed) | `RendererSettingsPanel.cpp`, NoxUI `UISettingsView` (new), `UIPropertyRows::Style`, `UISlider` | Built 2026-12-11: NoxUI `UISettingsView` (category list + pages + search collapsing rows, `EnablePageWhen`), shared with Project Settings; 14 categories in 4 groups; `UIPropertyRows::Style` switches, slider + 84 px value field, 24 px group indent; switch-dependent details greyed out (`EnableWhen`) instead of hidden; raster pages greyed out with a reason under the path tracer; opens at 1000 x 720. NoxUITests `TestSettingsView`; picture `docs/ui-concepts/u5-renderer-settings.png`; not yet seen in the running editor |
| U6 | Asset editor headers (the tab names the file; no file name next to Save; save message as a toast), then the remaining panels | Asset editors, other panels | Built 2026-12-11: `RefreshSaveButton` (lit / greyed out, file in the tooltip) in the Material, Input, Animation Clip, Timeline, VFX and graph editors; the file-name / *unsaved* labels next to Save removed (window title names the asset, toast on save); VFX *Save .nvfx* -> Save, status label removed, Revert toast; theme tokens for the last blue selection / hover / info marks (`StatusInfo`, `InspectorSelectionBadge`, `TableRowSelected`, `TransitionHovered`, `ClipRange(Edge)`, `TimelineMuteBox`). Kind colours (axes, pins, asset / entity kinds) kept -- to decide with the user. Not yet seen in the running editor |
| U7 | Fixes after the user's first test (2026-12-12): "hard to tell what is clickable", Cancel / Create Project not visible as buttons, text ugly, light-grey selection, Rendering drop-downs stretched in a wide window, real Input page unlike the picture, Hierarchy name colours | Theme, NoxUI, Hierarchy, Content Drawer, Input page | Built 2026-12-12. Causes found: buttons used Surface1, the same grey as dialogs (MenuPopup) and cards, so on a dialog they vanished; fields were only 8 levels lighter than panels; text was Inter Regular everywhere while the concept uses SemiBold buttons and Medium tabs; the tree selection was a 28 % white wash with a white edge; settings pages had no maximum width; the U4 picture was a mock, not the real page. Fixes: see-through control greys (`Control`, `ControlHover`, `ControlPressed`, `FieldFill`, `FieldEdge`) so a control is lighter than whatever it sits on; fields with a faint edge; NoxUI style key `font` (`UIStyleBox::Font`, `UIElement::GetFontName`, builder `.Font()`) -- buttons and key chips SemiBold, tabs / sidebar / menu bar Medium, drop-downs (`Button.dropdown`) Regular; segments not picked flat (`Button.segment`); selected rows a solid grey without an edge (`RowSelected`, `RowSelectedEdge`, `TileSelectedEdge`; NoxUI tree reads them); slider fill `SliderFill`; NoxUI stacks keep a Fill child within its `MaxSize` (cross axis), `UISettingsView::MaxPageWidth` 880 px; Scene Hierarchy names in the text colour, only prefabs coloured, a Lucide icon per entity kind, rows 30 px; Input page rebuilt to concept F (tabs with Priority and a menu on one line, add bar with type picker and Add Action, ACTION / TYPE / BINDINGS columns, open row as a block with two columns). Pictures `u7-new-project.png`, `u7-hierarchy-inspector.png`, `u7-widgets.png` (CPU previews of the real widgets; the Input page itself needs NoxCore and is not in a picture). Not yet seen in the running editor |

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
