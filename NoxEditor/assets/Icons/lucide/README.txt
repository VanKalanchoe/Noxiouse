Lucide 0.460.0 (https://lucide.dev, npm package lucide-static 0.460.0, folder icons/): 1539 line icons, one .svg file each.
Licensed under the ISC License (LICENSE.txt); portions from Feather (MIT).

The engine's UI icons (docs/plans/Editor_UI_Overhaul_Plan_2026-12.md), the same in the editor and in games. NoxCore's
RegisterEngineUIAssets registers this folder as the NoxUI icon set "lucide": an Icon widget's Glyph or an icon button's
SvgIcon "lucide:<file name without .svg>" (e.g. "lucide:folder-open") draws the icon, rasterized at the size it is shown and
tinted in one colour. Package Game copies this folder into the game (assets/Icons/lucide).
