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

All solid. The window is sRGB and the GPU blends in linear light, so see-through colours come out much lighter than in a browser;
see-through is used only for shadows. The look is **flat** (decided 2026-12-12, sheet `docs/ui-concepts/u9c-1-controls.png`): no
edges at rest, one tone step for hover and one for pressed; only the field being typed in shows an edge.

| Token | Value | Used for |
|---|---|---|
| Background / Surface0 | #1F2430 | the page and the docked panels (one colour; Ayu `sideBar.background`) |
| WorkArea | #242936 | the tool strip, the open document tab, fields (Ayu `editor.background`) |
| TabRow | #181C26 | the menu row and the tab rows (panel tabs, document tabs), inactive tabs (Ayu `titleBar.activeBackground`) |
| TreeGuide | #2F3542 | the indent guides under open folders in trees (Scene Hierarchy, Content Browser folders) |
| Border | #2F3542 | the 1 px lines between panels and above the status bar (Ayu `input.border` on the panel) |
| TabUnderline | #CAC8C1 | the open tab's full-width underline |
| Text | #FEFAEC | all normal text, values, button text |
| PropertyLabel | #CAC8C1 | labels in front of controls |
| TextMuted | #707A8C | secondary text, icons in buttons and rows (Ayu `descriptionForeground`) |
| TextFaint | #484F5E | placeholders, column headings, hints |
| Control | #242936 | every button and drop-down on a panel: the fields' colour (hover ControlHover #2C323F, pressed ControlPressed #2F3542); in a card FieldInset #1F2430 (`Button.inset`, `Button.pagecard`) |
| ControlOn | #484F5E | a picked segment, a button that is on (hover #515868) |
| FieldFill | #242936 | every field, number box, search box, segmented well (hover FieldHover #2C323F) |
| FieldInset | #1F2430 | the same controls inside a card or an open row (hover #232835) |
| FocusEdge | #707A8C | the 1 px edge of the field being typed in |
| CardFill | #242936 | a card (settings group, Inspector component, project) |
| RowHover / SidebarSelected / RowSelected | #282E3B / #2F3542 / #2F3542 | a row under the mouse, the picked sidebar item, a selected row |
| RowOpen | #242936 | an open row (Input page) |
| SliderFill | #343A48 | the filled part of a slider field (hover #3F4655) |
| Track | #2F3542 | a switch's off track |
| AxisBadge | #2F3542, text #707A8C | the X / Y / Z square's base; with `prefix_badge_tint` 0.8 it takes the axis colour |
| AxisX / AxisY / AxisZ / AxisW | #F28273 / #87D96C / #6ACDFF / #D4BFFF, letter AxisBadgeTextOn #1F2430 | the vector fields' badges, the same as the gizmo (Ayu terminal colours) |
| Success / Warning / Danger | #87D96C / #FFCC66 / #FF6666 | the Play icon, warnings, errors |
| TextSelection | #2B4768 | selected text while typing in a field |
| StatusTabHover | #282E3B | a status bar tab under the mouse (the open one: text + underline, no fill) |
| PickerTile | #22252C | the tile at the left of an asset field |
| CardPill | #22252C | a pill on a card ("Sample"), white text |
| Accent | #EDEEF2 | what is on: switch on, checkbox on, tab underline |
| Success / Warning / Danger | #3CAD7B / #D99D39 / #C9434C | status lines; Danger also the confirm button of an "Are you sure?" question |

No blue anywhere. Colours that say what something is (gizmo axes, graph pin types, asset kinds) keep their colours. Badges and
pills: white text (Text) on the chip grey, never their own grey.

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
| Number field | fills the value column (at most 200 on a page) | fills the value column |
| Slider field | fills the value column (at most 320 on a page) | fills the value column |
| Gap between controls in a bar | 12 | 6-8 |
| Gap between chips | 8 | 6 |
| Radius | controls, chips, rows 4 (Godot's editor default); check boxes 3; cards, popups, viewport bars 6; dialogs 8; pills 20 | the same |

**Controls in one row always have the same height** (a field, the segmented box next to it and the button after it are all 40;
key chips and the "+" after them are all 32). Heights are fixed values from this table, never "font height plus padding".

## 4. Text

Inter. Page title 28 SemiBold; page sub line 16 TextMuted; body and values 16 (panel 15); labels 16 Medium TextMuted (panel 15);
button text 16 SemiBold, **icon and text centred together in the button**; tabs 16 Medium; column headings and sidebar groups 13
SemiBold capitals with letter spacing; badges 12.5 SemiBold; nothing under 13. No "..." at the end of a label. Code (script names) in
JetBrains Mono 15 on FieldFill.

## 5. One look per control

- **Field / drop-down / number / search:** FieldFill, radius 4, no border at rest; under the mouse FieldHover; typing: a 1 px
  FocusEdge edge.
- **Asset field** (`UIPickerField`): a field with a 20 px tile at its left (the asset type's Lucide icon on PickerTile, or the
  colour), the name (a long one loses its middle) and a chevron at the right; a click opens the searchable list, whose first row
  "None" clears it. No separate "x" button.
- **Colour:** an asset-field look with the colour on the tile and its hex value (`B8B2A6`, `  50%` when see-through); a click opens
  the colour picker.
- **Number with an axis** (X / Y / Z): the letter in an 18 px square inside the field, 8 px from its left edge, in the gizmo's axis colour (X red, Y green, Z blue).
- **Slider: one field that fills with the value** (slider B, decided 2026-12-12): SliderFill from the left up to the value, the
  number in it; drag across it to change, click to type. Every ranged value is drawn this way.
- **Button:** Control, an icon (Lucide) and a word, centred together. Ghost buttons (no fill) only for icon-only "..." menus and
  chevrons. A square icon button in a row of controls is as high as the row (`.RowIcon`, 34 x 34 in panels).
- **Segmented:** a FieldFill well; the picked segment ControlOn with Text; the others TextMuted.
- **Switch** (on: white track, dark knob) for every on / off value in settings and the Inspector; **checkbox** only in lists and
  tables (and an "override" tick in front of a value).
- **Key chip:** KeyChip, text 15 SemiBold, centred; gamepad buttons as a neutral ring with the letter.
- **Inset rule:** inside a filled block (an open row, a card, a menu) fields are FieldInset (darker), so they never disappear into
  the block.
- A disabled group is drawn at 45 % opacity, never covered by a box.

### 5a. Cards (Inspector components, settings groups)

- Card: CardFill, radius 6, no edge. Title row 40 high: the chevron (8 px), the component's 16 px icon (`ComponentCardIcon`, the
  same icons the Scene Hierarchy shows), the title in 16 SemiBold, the "..." button (28 x 28) at the right. Rows 12 px in from the
  sides, 10 below the last.
- Rows in a card: the label column a third of the panel (96 to 150), the editor filling the rest. **An editor that would lose
  content beside its label goes under it at the full width** (three X / Y / Z fields in a 340 px Inspector, a material slot with
  its Edit button); editors that shrink without losing anything (drop-downs, text fields, segmented controls) stay beside it.
- Inspector header: the Active switch, the name field and Add (primary) in one 34 px row, 8 apart; the size line (14 TextMuted,
  "Inactive" in Warning); the filter field. 8 around the panel and between the cards.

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
- 2026-12-12 (third answer, sheets `docs/ui-concepts/u9c-*.png`): the flat control tones as drawn ("flat new looks ok"); slider
  **B**, one field that fills with the value.
- 2026-12-17: asset fields as in Unreal's Details panel (a 64 px picture, the name with a searchable list, small buttons Use
  Selected / Find in Content Drawer; assets can also be dragged on); the Scene Hierarchy's eye as in Unity (hides in the editor's
  view only, the Active switch is in the Inspector); the eye shows under the mouse and on hidden rows.
- 2026-12-17 (after the test): X / Y / Z in the gizmo's colours; selected text in Dear ImGui's blue (`TextSelection`), the one
  blue in the theme; no see-through fills anywhere (status tabs, log rows); thumbnails on a dark backdrop. Pending: Material Editor
  layout, toolbar / scene tabs, panel contrast (sheets `docs/ui-concepts/u10-*.png`).
- 2026-12-17 (toolbar, sheet `3-toolbar-v2`, layout 1): the play pill in the menu row (not the tab row: many open tabs would run
  into it); one tool strip under the tabs with only what every viewport shares, groups split by a thin line; what belongs to one
  viewport (view, view mode, Show, camera speed, resolution) in a bar on that viewport. Icons for tools with one meaning, text plus
  a chevron for buttons that open a menu. The Material Editor stays as it is for now. Panel contrast: option 2 (lifted panels with
  gaps), next.
- 2026-12-17 (after the toolbar test): one palette, option 2 -- page #0B0C0F (menu row, status bar, gaps), panels #17191F lifted
  with 4 px gaps and rounded corners, cards / groups / popups #1E2128, fields on a panel #22252B, fields in a card #14161B, buttons
  #272A32, selected #2C303B. Every tab is flat (white text and an underline when open). A button's menu that only picks a value is a
  small card with a control (slider, switch, segments, pictures), not a list of text; explanations go in tooltips. No Create menu
  (the Scene Hierarchy makes entities); settings that are not about the scene go to Project Settings.
- 2026-12-17 (U10 part 4, sheet `docs/ui-concepts/u10-4-ayu-mirage.png`): the Ayu Mirage palette (ayu-theme/vscode-ayu
  `ayu-mirage.json`), see-through values composited to solid on #1F2430 / #242936. Flat: no gaps between panels, 1 px soft lines
  (#2F3542, never black), no outlines or focus rings on tools, no glass. Tab rows are a darker band; the open tab is a full-height
  cell in its content's colour with a full-width underline; inactive tabs are the band's colour. White text; no coloured buttons
  (only the Play icon is green). This replaces option 2's lifted panels and gaps.
- 2026-12-17 (U10 part 4 B, after the user's test): the menu row takes the tab rows' dark colour (one dark frame); the status bar
  stays in the panel colour for now. The Inspector has flat sections with full-width lines, not cards. A docked panel's tab can carry
  a muted count (Scene Hierarchy). Trees draw indent guides. No component chips under the Inspector's name (tried, removed: no
  other engine has them, they crowd the header). Nothing is rounded where panels meet: a clip only rounds where a background is drawn.
- 2026-12-17 (U10 part 5, after the user's test): buttons and drop-downs take the fields' colour (#242936), never a brighter grey of
  their own; small corners, 4 px on controls (Godot's editor default `interface/theme/corner_radius` 4), 6 on cards and popups, 8 on
  dialogs. The Material window: toolbar, a large preview with a viewport-style bar (shape, Reset View), details in the Inspector's
  flat sections with a filter (sheet `u10-5-material-editor.png`).

## 9. Theme classes the panels use

Panels name a class, never a size or a colour. The ones added for U9 (all in `DefaultDark.nstyle`):

| Class | What |
|---|---|
| Card, CardHeaderRow, CardHeader, CardBody, `.CardMore` | a collapsible card: its fill, title row (40 high), title (icon_size / chevron_size metrics), rows' padding, the "..." button |
| PropertyRow (metric stack_cramped) | a label and its editor; stack_cramped 1: the label above an editor whose least width (`UIElement::MinimumWidth`) does not fit beside it |
| DragScalar (metrics prefix_badge, prefix_inset) | number fields; the axis letter as a badge of that size |
| Dropdown (metrics tile_size, tile_gap, tile_radius, min_text) | drop-downs and asset fields (`UIPickerField`) |
| FieldRow | controls side by side in one editor: 6 apart |
| `.RowIcon` | a square icon button as high as the row's controls |
| InspectorRoot, InspectorHeader, InspectorNameRow | the Inspector's padding and gaps |
| InspectorMeta (.inactive), InspectorSelection, InspectorEmpty, InspectorEmptyTitle, InspectorEmptyHint | the Inspector's text lines |
| InspectorNote (.good, .warning, .error, .prefab), InspectorReadonly | a line of text in a card; a read-only value |
| Input* (InputTableLine, InputAction, InputKeys, InputAddRow, ...) | Project Settings > Input (its table columns are InputTableLine metrics) |
| Tab.active (metrics underline_inset, underline_height) | the open tab's underline |
| AssetField, AssetFieldColumn, AssetFieldButtons, `.AssetFieldButton`, Thumbnail (.inset) | an asset field: picture beside the picker, the small buttons under it (28 x 24), the 64 px picture |
| PanelRoot, PanelToolbar, PanelBody, PanelColumn, PanelFooter, PanelStatus, PanelLabel | a docked panel's padding and gaps, its bars of controls, a status / footer line, a muted label |
| `.HierarchyPanel`, `.ContentPanel` (and InspectorRoot) `min_width` | the least width a docked panel keeps (the dock stops its divider there) |
| PathBar, `.ContentFolderTree`, `.ContentFilter` | the Content Drawer's folder path, folder tree width, type filter width |
| LogChip, LogSuggestions | the Output Log's level chips and the command suggestions line |
| EditorRoot, EditorSplit, `.EditorSidebar`, EditorSection, ToolbarGroupLabel, TimeReadout, CardList, FieldWrap | an asset editor: page colour, padding and gaps, a side column, a list's title, a toolbar group's label, a time readout, cards one under another, buttons that wrap |
| `.FieldNarrow` / `.FieldMedium` / `.FieldWide` / `.FieldCheck`, TableHeader | short fields' widths (110 / 160 / 200 / 44); a table's column titles use the same width classes |
| PopupForm, `.ClipPreview`, `.MaterialPreview`, ClipTimeline, `.VfxColorPicker`, `.VfxCurve` | a form in a pop-up; previews' and tall editors' sizes |
| ToolStrip, ToolGroup, ToolButton (.on), ToolSeparator | the tool strip under the tabs: its padding, a rounded group of tools, a tool (`.on` = in use / switched on), the thin line between groups |
| ViewportBarRow, ViewportBar, ViewportBarButton | the bar on each viewport: its row's padding, a rounded group, a button (text and chevron, or an icon) |
| DockSpace (gap), Workspace, StatusBar, DocTab, DocTabLine | the gap between docked panels, the room around them, the status bar on the page, a document tab and its open line |
| TabBar, Tab (.active) | a panel's tab row (fill TabRow, no padding) and a tab: a full-height cell, the open one in Surface0 with the full-width underline |
| DocTabRow, DocTab (.on, .onpanel), DocTabContent | the document tab row above the viewport, a document tab (`.on` = the open viewport tab, `.onpanel` = an open asset editor tab), its icon / name / close chip |
| EditorShell, `.NoDividerBefore` | the editor's root column: 1 px lines between menu row, workspace and status bar; a child that skips the line above it |
| PlayControls | the Play / Pause / Stop group in the menu row (flat tool buttons, Play's icon in Success) |
| InspectorSections, InspectorSection | the Inspector's components: one under the other with a full-width line between (divider), each flat (no fill, no rounding) |
| DetailsSections (code) | a Details panel's sections -- the Material window, the Inspector's material slot, the mesh editors next: `InspectorSection` cards in an `InspectorSections` stack, the same look as the Inspector's components |
| MaterialEditorRoot, MaterialEditorBody, MaterialPreview, .MaterialDetails | the Material window: the page with a line under the toolbar; preview and details side by side with a line between (a horizontal stack's divider); the preview's backdrop; the details column's width (440) |
| .MeshOutline, ViewportBarText; tokens PreviewBone, PreviewBoneSelected, PreviewSocket | the Mesh window (same page classes as the Material window): the outline column's width (300); a muted readout in a viewport bar (camera distance); the bones, the picked bone / socket and the sockets drawn over its preview |
| .RenderGraphSide, RenderGraphSideTitle; tokens RenderGraphWrite / Read / Lifetime / ColumnPicked | Window > Render Graph: the grid's side pane (340) and its title; a write, a read, a resource's lifetime bar, the picked pass's edge |
| ProfilerGraphs, .ProfilerTable, ProfilerValue; tokens Profiler* (lanes, frame graph, ProfilerScope1..6, ProfilerWait) | Window > Profiler: the graphs' padding, the scope table's width (620), the picked frame's numbers; scope colours are the theme's colours at 40 % on the work area |
| WorldPartitionBody, .WorldPartitionDetails, WorldPartitionConvert; tokens WorldMap* / WorldCell* | Window > World Partition: the map and details (stacked under 760 px), the details width (400), the convert page; the map, its grid, box, camera and the cell states |
| LevelsHeader, LevelsHeading, LevelsRow (narrow_below), LevelsName / LevelsNameCurrent, .LevelsToggleColumn / .LevelsLoadingColumn / .LevelsPlacementColumn / .LevelsPlacementIconColumn; tokens LevelCurrent, LevelHidden | Window > Levels: the heading row, a level row (the placement button icon-only under 700 px), the column widths |
| MixerStrips, MixerStrip (.on, .picked; strip_width, strip_gap), MixerStripName / Route, MixerSlotHeading, .MixerDetails, MixerPane*, MixerValueLabel; ToolButton.danger; tokens MixerSlot*, MixerSendFill, MixerDuck, MixerGainReduction, Fader*, Meter* | Window > Mixer: strips, slots, the details column; Mute while on |
| .GraphParameters, .GraphDetails, .GraphPalette, GraphPaneHeader / Title / Subject / Body, GraphParameterRow / Name / Type / Value, GraphPreview (height), GraphPreviewCard, GraphMinimap (width, height), GraphBreadcrumbCurrent, PaletteCategoryRow / PaletteCategory / PaletteItemRow / PaletteItem, GraphStats / Row / Label / Value, .GraphStatsLabelColumn | graph windows: side panel widths, headings, parameter rows, the material graph preview height, the minimap size, the Palette and the Stats pane |
| tokens NodeCategory<Name>, NodeHeaderOutput / Error, NodeTitle, NodeBody, NodeBorder(Hovered), NodeSelected, Pin<Type>, Wire*, StateHeader(Entry), Transition*, GraphBoxFill / Border, GraphMinimap | the graph canvas: header colour per category (others NodeCategoryOther), pins and wires by type, the state machine, the box select, the minimap |
| ViewportBarButton.on, ToolButton:disabled | the picked button of a viewport-style bar (the preview's shape); a tool that cannot be used now (Save with nothing to save) |
| StatusIconButton, StatusSaveState (.unsaved) | the status bar's Profiler / Render Graph icons; "All saved" / "Unsaved" at its right end |
| Popover, PopoverRow, PopoverLabel, PopoverValue, `.PopoverSlider`, `.PopoverSegments` | a small card under a bar button: rows of a label and a control |
