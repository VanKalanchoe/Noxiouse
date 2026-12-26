# Nox editor style guide (Unified Slate)

Unified Slate supersedes earlier palette decisions. See [the iteration plan](plans/Editor_Workspace_Iterations.md).
The layout and spacing retain the Style F foundation. This is the binding description of how every editor panel looks. It is taken from the agreed concept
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
| Background / Surface0 | #282E38 / #282E38 | panel surface |
| WorkArea | #282E38 | viewport toolbar and active document |
| TabRow | #20252E | inactive tabs and status bar |
| TreeGuide | #373E49 | the indent guides under open folders in trees |
| Border | #3A424E | dock dividers |
| TabUnderline | #F4F5F7 | the open tab's full-width top line |
| Text | #F4F5F7 | all normal text, values, button text |
| PropertyLabel | #DCE1EA | labels in front of controls |
| TextMuted | #B5BFCE | secondary text, icons in buttons and rows |
| TextFaint | #939EAE | placeholders, column headings, hints |
| Control | #20252E | buttons and drop-downs |
| ControlOn | #373E49 | a picked segment, a button that is on |
| FieldFill | #20252E | recessed text and number fields |
| FieldInset | #20252E | fields on cards |
| FocusEdge | #ABB3C0 | the 1 px edge of the field being typed in |
| CardFill | #242832 | settings and project cards |
| RowHover / SidebarSelected / RowSelected | #333B48 / #323A47 / #323A47 | a row under the mouse, the picked sidebar item, a selected row |
| RowOpen | #242832 | an open row |
| SliderFill | #373E49 | the filled part of a slider field |
| Track | #373E49 | a switch's off track |
| AxisBadge | #353A44 | neutral fallback for axis badges |
| AxisX / AxisY / AxisZ / AxisW | #AD514F / #39724E / #336994 / #75549C | full-height axis strips with white letters. Gizmos keep separate colors |
| Success / Warning / Danger | #87D96C / #FFCC66 / #FF6666 | the Play icon, warnings, errors |
| TextSelection | #2B4768 | selected text while typing in a field |
| StatusTabHover | #292E38 | a status bar tab under the mouse |
| PickerTile | #242936 | the tile at the left of an asset field |
| CardPill | #373E49 | a pill on a card |
| Accent | #F4F5F7 | what is on: switch on, checkbox on, tab top line |
| MenuSurface | #20252E | menu and Play row |
| SectionSurface | #333B48 | flat component header bands |

### Unified Slate defaults (approved 2026-12-20)

Use existing semantic tokens in every new panel. Define palette tokens before their aliases in DefaultDark.nstyle. Reloading the theme resolves the aliases. Custom themes can change the shared token once or replace an individual alias with a hex value.

- All active tabs (documents, tools and docked panels) use a full-width 2 px line at the **top**. Unified Slate sets `tab_indicator: overline`. The legacy token name `TabUnderline` controls colour only. Inactive tabs have no line. Verify the top and bottom pixel rows in every concept and editor capture.
- Keep the document strip anchored to the scene viewport. Switching documents must preserve its origin and existing tab hit targets regardless of the panel titles or active type. Scroll only to reveal an offscreen selection.
- Chrome (#20252E) supplies MenuSurface, TabRow, Field, FieldFill, FieldEdge and FieldInset. Match the menu, inactive tabs, status bar, idle inputs, search and numeric fields.
- PanelSurface (#282E38) supplies Background, Surface0 and WorkArea. The viewport toolbar, Perspective, Lit, Show and camera speed share WorkArea.
- SectionSurface (#333B48) groups components. SelectionSurface (#323A47) keeps selected rows quiet.
- Use a 4 px dock gap. The 36 px status bar keeps Content Drawer and Output Log on the left. Warnings and errors go with the right-side tools. A future Timeline tab only exists while open.
- Show the hierarchy count once in the footer with selected or filtered counts. Keep the tab title clean.
- Inspector minimum width 356 px, 14 px horizontal header padding, 20 px between search and the first section. Use the actual UIToggleSwitch for Active. Use 36 px section headers and 34 px inputs.
- Transform has Position, Rotation and Scale. Put the current length unit and degrees in tooltips. No Size or World Size row. Keep the three labels to the left of the values. Preserve reset and numeric editing.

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
- **Color A** fills the complete 34 px field with the swatch. Retain the trailing reset column. Put hex and RGB in the tooltip and picker. Show alpha over a checkerboard.
- **Number with an axis** uses NoxUI .VectorFields and .VectorAxis. Allow 6 px between fields. Fill the height with a 21 px colored prefix and center the 13 px white letter. Align the number to the right with 9 px total padding. Trim trailing fractional zeros for display only.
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
  #272A32, selected #2C303B. Every tab is flat (white text and a top line when open). A button's menu that only picks a value is a
  small card with a control (slider, switch, segments, pictures), not a list of text; explanations go in tooltips. No Create menu
  (the Scene Hierarchy makes entities); settings that are not about the scene go to Project Settings.
- 2026-12-17 (U10 part 4, sheet `docs/ui-concepts/u10-4-ayu-mirage.png`): the Ayu Mirage palette (ayu-theme/vscode-ayu
  `ayu-mirage.json`), see-through values composited to solid on #1F2430 / #242936. Flat: no gaps between panels, 1 px soft lines
  (#2F3542, never black), no outlines or focus rings on tools, no glass. Tab rows are a darker band; the open tab is a full-height
  cell in its content's colour with a full-width top line; inactive tabs are the band's colour. White text; no coloured buttons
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
| Tab.active (metrics underline_inset, underline_height) | the active tab's top indicator |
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
| TabBar, Tab (.active) | a panel's tab row (fill TabRow, no padding) and a tab: a full-height cell, the open one in Surface0 with the full-width top line |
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


### Inspector views

Use Stack by default. Navigator adds a compact component list below the same search row. Keep lock and view options in the tab strip. Use the existing top active line. Keep 20 px below the header and 36 px component bands. Use 32 px navigator rows and 30 by 32 px icon actions. Keep the 34 px Transform axes equal in width, with reset on the colored badge. Keep the colored prefixes, right-aligned values and units in tooltips. Use 40 px square Inspector asset previews with the original open and browse actions. Review each component layout as a concept before changing it.

### Inspector assignment rows · revision 3

Keep the name and search controls aligned at both edges. Put Active above the search icon and Add above the three search actions. Omit the redundant Entity label. Keep action icons and Add transparent at rest with ControlHover feedback. Reserve Chrome for inputs, PanelSurface for the panel and SectionSurface for heading bands. Keep the 2 px active line on top.

Use a shared label column and the same value edge for Mesh, Material, Part and Look. Reserve the trailing 60 px for Open and Actions even when an enum has neither icon. Standard asset rows use 40 px thumbnails and compact rows use 32 px thumbnails with a 34 px field. Amber text identifies changed assignments. Keep asset actions in a compact menu anchored to the control. Names open a filtered picker. Thumbnails and external-link buttons open the full asset editor. Accept compatible drops on the row.

Give picker results a distinct PanelSurface row, 34 px thumbnail, narrow separating gap, hover fill and check on the current choice. Keep labels and folder details searchable. Show material assignments as rows by default. Focused Material shows one part at a time. Use imported names with numbered fallback labels. Only show Look for imported sets. Keep global rendering controls outside component cards. Edit shared materials in the Material Editor.

### Fixed inline Transform and Directional Light A

Start every property label at the same left edge. Never put a reset icon before a property label. Use a fixed trailing action column outside each editable property, including switches and color swatches. Keep inputs aligned at their full assigned width. Show the curved arrow only on a changed value and disable hit testing when hidden. Transform uses its own axis badges. Preserve Reset to Default on the modified label context menu.

Position, Rotation and Scale use a 68 px label column, a 6 px gap and three equal 34 px fields. Keep XYZ on one line. The numbers must never change field widths, split a row or shift a neighboring control. Use full-height 21 px axis badges as independent resets, zero for Position and Rotation and one for Scale. Keep values right-aligned. Allocate 29 percent of the remaining horizontal split to the Inspector on new layouts. Preserve user resizing and saved layouts.

Directional Light uses a 150 px label column and a 6 px gap. In order show Color, Intensity, Use Temperature, Temperature (K) when enabled, Source Angle and Cast Shadows. Use a direct Kelvin field from 1700 to 12000 with a default of 6500. Preserve the Kelvin value when disabled. Show the applicable shadow field only while casting. Keep the Source Angle degree unit in its tooltip and show up to four decimal places. Global settings stay in Renderer Settings.

### Point Light A and numeric editing

Use the same numeric control throughout a light component. Keep NoxUI UIDragScalar with its horizontal double-arrow cursor, horizontal drag adjustment and click-to-type entry. Preserve the existing axis badge actions and reset after the input. Avoid a separate slider beside a numeric field in these components. Interactive concepts must support dragging and typing, including the Transform fields.

Point Light uses the same columns as Directional Light. Show Color, Intensity, Use Temperature, Temperature (K) when enabled, Attenuation Radius, Source Radius and Cast Shadows. Put length units in the tooltip and preserve the project display unit. Use Shadow Samples for deferred ray-traced local shadows and the Local Shadows settings link for maps or disabled shadows. Hide shadow details when casting is off. Keep the point and sun settings independent.

### Spot Light A and numeric editing

Use the same numeric control throughout a light component. Keep NoxUI UIDragScalar with its horizontal double-arrow cursor, horizontal drag adjustment and click-to-type entry. Preserve the existing axis badge actions and reset after the input. Avoid a separate slider beside a numeric field in these components. Interactive concepts must support dragging and typing, including the Transform fields.

Spot Light uses the same columns as Directional Light. Show Color, Intensity, Use Temperature, Temperature (K) when enabled, Attenuation Radius, Inner Cone Angle, Outer Cone Angle, Source Radius and Cast Shadows. Put length units in the tooltip and preserve the project display unit. Use Shadow Samples for deferred ray-traced local shadows and the Local Shadows settings link for maps or disabled shadows. Hide shadow details when casting is off. Keep both angles in line with the numeric column. Show degrees in tooltips. Use the shared trailing reset column.

### Rect Light A

Use the same direct layout and draggable values as Point Light and Spot Light. Order the rows Color, Intensity, Use Temperature, Temperature (K) when enabled, Source Width, Source Height, Attenuation Radius, Cast Shadows and Local Shadows. Show the current local shadow method as a link only when casting is enabled. Area shadow sampling is fixed, so omit Shadow Samples. Keep length units in tooltips.

### Disc Light A

Use the Rect Light A layout with a single Source Radius row in place of width and height. Show Color, Intensity, Use Temperature, Temperature (K) when enabled, Source Radius, Attenuation Radius, Cast Shadows and the Local Shadows settings link when casting. Preserve horizontal dragging, click-to-type, the trailing reset column and length tooltips. Use Color A.

### Environment Light A

Use one continuous Inspector with flat Light, Atmosphere, Clouds, Night and Fog bands. Use the existing Advanced option beside search for additional environment controls. Source and parent switches determine which fields apply. Keep the compact core controls visible without Advanced. Search also includes applicable advanced controls. Show Intensity as one draggable number. Use degrees for texture rotation, kilometers for cloud layers and meters per second for wind, with units in tooltips. Keep the native picker for HDR and DDS assets.

### Reflection Probe A

Keep the influence box and capture marker in the viewport. Use inline Extents and Offset with colored per-axis reset badges. Follow Intensity with a read-only Full Size in world units. Keep the trailing reset column for scalar and source fields. Captured Scene shows Offset, Resolution and Recapture. Specified Cubemap shows the project file picker, Rotation and Reload. Preserve inactive values when switching sources.

### World Generator map

Picked by the user (2026-12-23, `docs/ui-concepts/world-generator-window.png` shows the layout; the shares are set on the map instead of the bar drawn there). Map in the middle, World panel left, Biome panel right. Over a border of two areas: a round grip of 18 px (text colour, 3 px WorkArea ring) with an arrow to each side, the resize cursor of the way across, and a 30 px label below with both biomes' colour chip (12 px, radius 3), name and whole per cent. Each biome is one row in a scrolling list: chip, name button, share slider. Buildings are a house icon of 16 px on a 28 px disc. Bars over the map are the viewport's (`ViewportBar`).

### Irradiance Volume A and shared Inspector controls

Use the same inline, equal-width axes as Reflection Probe. Follow Probe Spacing and Intensity with grid dimensions, total probes and a separate warm status line. Keep Recapture below the status and global budgets in Renderer Settings. Bounds and probe markers belong in the viewport. Dense grids sample the markers only.

Use Color A for reflected colors. Use right-aligned draggable numbers for reflected scalar fields, including bounded values. Keep the trailing reset position stable. Vector badges restore the corresponding component default for that axis only. Put units in the tooltip. Reuse these controls across new cards. Only new layouts or interactions need a concept decision.

Preview All Components uses a single continuous stack of unique expanded cards, without simulation. Keep sample fields read-only and preserve the original scene. Check both the full stack and narrow widths before approving new layouts.
