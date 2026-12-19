#pragma once

#include <string>

#include "NoxCore/Core/Ref.h"
#include <NoxUI/Layout/UISplitter.h>

namespace Nox
{
    // A tool panel's side column beside its main view, with a divider the user drags to resize it (Unreal's panels: the
    // Content Browser's Sources, the Insights tables). The side keeps its width in pixels when the panel grows; the width the user
    // dragged is kept per `key` in <Project>/Saved/Layout/PanelWidths.txt (read when the panel is built, written when a drag ends).
    // The first width is the theme's `widthClass` width (e.g. .MixerDetails), so the theme still sets the default.
    //
    // `first` | `second` side by side; `sideIsFirst`: the side column is `first` (a folder tree at the left), else `second`.
    Ref<NoxUI::UISplitter> MakeSidePanelSplit(const std::string& key, const Ref<NoxUI::UIElement>& first, const Ref<NoxUI::UIElement>& second,
                                              bool sideIsFirst, const char* widthClass, float fallbackWidth, float minWidth = 160.0f);
}
