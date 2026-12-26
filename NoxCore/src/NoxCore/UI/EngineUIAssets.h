#pragma once

namespace Nox
{
    // The engine's UI font and icons for NoxUI, the same in the editor, the game UI during the editor's Play, the UI Studio preview and
    // a packaged game (docs/plans/Editor_UI_Overhaul_Plan_2026-12.md). Call before the first NoxUI text is measured.
    //  - Font: Inter, from the engine folder's assets/fonts/inter. Inter-Regular becomes the default font; the weights "Regular",
    //    "Medium", "SemiBold", "Bold" and "Italic" are registered by name, for a widget's FontName. Text that names its own font file
    //    is not affected.
    //  - Icons: Lucide (assets/Icons/lucide, one .svg per icon) as the NoxUI icon set "lucide": an Icon widget's Glyph or an icon
    //    button's SvgIcon "lucide:<file name>" (e.g. "lucide:folder-open") draws it (NoxUI UISvgIcons).
    void RegisterEngineUIAssets();
}
