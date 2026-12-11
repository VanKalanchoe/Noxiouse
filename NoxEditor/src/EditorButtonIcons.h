#pragma once

#include <string>
#include <string_view>

namespace Nox
{
    // The editor's button icons: every NoxUI button of the "Button" style class shows a Lucide icon left of its text, chosen
    // from the text ("Save" -> save, "Add Mapping" -> plus). A button with its own Icon keeps it; one that shows a value (an
    // asset picker) turns AutoIcon off. Installed once at start-up (Main.cpp), only in the editor -- a game's buttons get no
    // icons they did not ask for.
    void RegisterEditorButtonIcons();

    // The icon for a button text ("lucide:<name>"), empty for none. Exact texts first, then the first word.
    std::string EditorButtonIconFor(std::string_view text);
}
