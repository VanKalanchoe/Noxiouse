#include "EngineUIAssets.h"

#include <string>

#include <NoxUI/Rendering/UIFont.h>
#include <NoxUI/Rendering/UISvgIcons.h>

namespace Nox
{
    void RegisterEngineUIAssets()
    {
        NoxUI::UIFont::SetDefaultFontPath("assets/fonts/inter/Inter-Regular.ttf");
        for (const char* weight : { "Regular", "Medium", "SemiBold", "Bold", "Italic" })
            NoxUI::UIFont::RegisterFontPath(weight, std::string("assets/fonts/inter/Inter-") + weight + ".ttf");

        // (A missing folder is logged by NoxUI; icons then draw nothing.)
        NoxUI::UISvgIcons::Get().AddIconSet("lucide", "assets/Icons/lucide");
    }
}
