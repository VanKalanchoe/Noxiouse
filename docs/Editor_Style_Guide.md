# Nox editor style guide (Style F)

This is the binding description of how every editor panel looks. It is taken from the agreed concept
`docs/ui-concepts/style-F.png` (its CSS: `base.css` + skin F, a 1400 x 900 window at 100 % scaling).
**Every panel follows it: the Project Manager, Project Settings, Renderer Settings, the Inspector, the Hierarchy, the Content
Drawer, the Output Log, the asset editors and their dialogs.**

## 0. How work on the look is done (the user's rules)

1. Anything this guide does not cover (a new panel layout, a new kind of control, a colour) is **drawn as a concept picture first**
   (HTML with these values, rendered in Chromium) and the user picks. Never invent a look in code. The pick is then written into
   this guide, and only then built.
2. Values come from this guide, never typed into a panel's C++ code. A number that is not here is a question for the user.
3. Before a commit, the changed panels are drawn by the CPU preview (`pmview`) and **measured**: heights of the controls in one row are
   equal, colours equal the tokens, nothing overflows at the three window sizes in section 2. Say what was measured and what was not.
4. No text that explains the program like a tutorial. See section 7.

## 1. Colours (tokens in `NoxEditor/assets/themes/DefaultDark.nstyle`)

(`Line`, `SegmentOn` and `Badge` are not theme tokens yet; U9 adds them. The others exist with these values.)

All solid. The window is sRGB and the GPU blends in linear light, so see-through colours come out much lighter than in a browser;
see-through is used only for shadows.

| Token | Value | Used for |
|---|---|---|
| Background | #111318 | the page (main area of a window, dialogs) |
| Surface0 | #14161C | sidebars and docked panels |
| Line | #22252E | the line under tabs, separators |
| Text | #EDEEF2 | all normal text, values, button text |
| TextMuted | #9A9FAD | labels in front of controls, secondary text, icons in buttons and rows |
| TextFaint | #6E7381 | placeholders, column headings, hints |
| Control | #1E2129 | every button (hover #242833, pressed #2C313D) |
| FieldFill | #1C1F27 | every field, drop-down, number box, asset slot, search box, segmented box |
| FieldInset | #15171D | the same controls inside a filled block (section 5) |
| Track | #2A2E39 | slider track, switch off |
| SegmentOn | #343945 | the picked segment |
| KeyChip | #23262F | key chips and the chip-sized "+" (inside an open row #2C313D) |
| RowHover | #171A21 | a row under the mouse |
| RowOpen / SidebarSelected | #1C1F27 | an open row, the selected sidebar item |
| Accent | #EDEEF2 | what is on: slider fill, switch on, checkbox on, tab underline, the focus edge #8E94A3 |
| Danger | #C9434C | only the confirm button of an "Are you sure?" question |
| Badge | text #9A9FAD on #1E2129 | small pills ("At start", "Sample"); inside a card text #C4C8D2 on #2A2E38 |

No blue anywhere. Colours that say what something is (gizmo axes, graph pin types, asset kinds) keep their colours.
**The user, 2026-12-12: the background, sidebar and text colours are right and stay. What is wrong is that the controls (buttons,
fields, chips, the segmented box) and their hover and focus are too bright on it: they must be quieter.** The control rows of this
table (Control, FieldFill, FieldInset, KeyChip, SegmentOn, RowOpen, the focus edge) change to the set the user picks on
`docs/ui-concepts/u9b-1-controls.png`: S1 quiet fill (controls a few steps above the page, no edges) or S2 hairline (fields a touch
darker than the panel with a thin edge, buttons and chips just above it with a thin edge, hover brightens the edge, focus a light
edge and a soft ring). Badges and pills: white text (Text) on the chip grey, never their own grey.

## 2. Size, scaling and windows

- Every value here is in **design pixels at 100 % Windows scaling**. The editor follows the monitor's high-DPI scale (Windows display
  scaling) and changes with it when a window moves to another monitor or the user changes the scaling, so the editor looks the same
  on 1080p, 1440p and 4K monitors at any scaling. (Decided; nothing to ask.)
- Settings windows (Project Settings, Renderer Settings) open at **1400 x 900** and cannot get smaller than **1100 x 700**. Every
  page in one window uses the same sidebar (264 px) and the same page column (padding 28 top / 36 sides, at most 1100 wide), so
  switching pages never changes the scale.
- Docked panels have a minimum width (Inspector 320, Hierarchy 240, Content Drawer 360); below it the dock does not shrink them.

## 3. Metrics

| What | Page (settings windows, Project Manager, dialogs) | Panel (Inspector, Hierarchy, docked tools) |
|---|---|---|
| Control height: field, drop-down, button, search, segmented box | 40 | 34 |
| Segment inside a segmented box | 34 (box padding 3) | 28 |
| Icon-only button | 36 x 36 | 32 x 32 |
| Key chip and its "+" | 32 high, square chips 32 wide | 28 |
| Row (list row) | at least 58 | 30 (tree rows) |
| Property row | at least 44 | at least 40 |
| Label column | 230 (page rows), 170 (inside an open row) | 30 % of the panel, 100-150 |
| Number box | 96 (beside a slider), 120 (alone) | 72 beside a slider, 84 alone |
| Slider track | 190 | fills the space left, at least 40 |
| Gap between controls in a bar | 12 | 6-8 |
| Gap between chips | 8 | 6 |
| Radius | controls 10, chips 8, rows / cards 12, dialogs 14, pills 20 | the same |

**Controls in one row always have the same height** (a field, the segmented box next to it and the button after it are all 40;
key chips and the "+" after them are all 32). Heights are fixed values from this table, never "font height plus padding".

## 4. Text

Inter. Page title 28 SemiBold; page sub line 16 TextMuted; body and values 16 (panel 15); labels 16 Medium TextMuted (panel 15);
button text 16 SemiBold, **icon and text centred together in the button**; tabs 16 Medium; column headings and sidebar groups 13
SemiBold capitals with letter spacing; badges 12.5 SemiBold; nothing under 13. No "..." at the end of a label. Code (script names) in
JetBrains Mono 15 on FieldFill.

## 5. One look per control

- **Field / drop-down / number / asset slot / search:** FieldFill, radius 10, no border at rest; under the mouse FieldEdgeHover;
  typing: #15171D with a 1 px #8E94A3 edge. An asset slot is a field with a 24 px thumbnail, the name and a chevron.
- **Slider:** track (Track) with a white fill and a white 18 px knob, then a number box. Every ranged value is drawn this way: never a
  "fill bar inside a field" in one place and a track in another.
- **Button:** Control, an icon (Lucide) and a word. Ghost buttons (no fill) only for icon-only "..." menus and chevrons.
- **Segmented:** a FieldFill box; the picked segment SegmentOn with Text; the others TextMuted.
- **Switch** (on: white track, dark knob) for settings; **checkbox** only in lists and tables.
- **Key chip:** KeyChip, text 15 SemiBold, centred; gamepad buttons as a neutral ring with the letter.
- **Inset rule:** inside a filled block (an open row, a card, a menu) fields are FieldInset (darker) and buttons / chips one step
  lighter, so they never disappear into the block.
- A disabled group is drawn at 45 % opacity, never covered by a box.

## 6. Layout that responds

- Nothing stretches: every control has a widest size (drop-downs and sliders 320, numbers 200 on a page, text fields 480).
- When a bar does not fit, it wraps onto a second line (the add bar); when two columns do not fit, they go under each other; when a
  label column does not fit, the label goes above its control. Tables drop their least important column first (Input: TYPE).
- Indented rows line up their controls with the rows above them.
- Grids of cards (Project Manager, Content Drawer) put as many columns as fit, each at least 250 (cards) / 96 (tiles).

## 7. Words

- Each page has a title and **one** sub line. No lines that explain how to click things ("click one to open it, right-click for
  more"), no debug lines ("Executable version: 1.0.0.0" as loose text, "The renderer's settings now equal ...").
- A value that belongs to a control is shown in it (the Windows version as a hint inside the Version field), a script name as a
  code chip where it is used (the Input page's sub line: `Input.Action("Jump")`).
- Help is in tooltips: at most 320 px wide, wrapped, one or two short sentences.

## 8. Decisions

- 2026-12-12: background, sidebar, text: concept F (kept). Inspector: **every component in a card** (B2) with a component icon in the
  card title. Settings windows: one size for every page (D).
- 2026-12-12 (second answer): the style is **flat**; S2's hairlines do not fit it. Layout rule: every page and panel is a grid. A
  settings page is one column (max 960 px) centred in the window; a card is a label column and a value column, and every control
  fills the value column, so all left and right edges line up (no control hugs the left with empty space after it). A slider's dot
  stays inside its track (at 0 its left edge is the value column's edge). Labels that do not fit wrap to a second line, never "...".
  New parts accepted: taskbar preview, scenes as a list, window modes as pictures, resolution presets.
- Open (sheets `docs/ui-concepts/u9c-*.png`): the flat control tones as drawn; slider A (track + number box) or B (one field that
  fills with the value).
