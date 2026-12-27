#include "EngineUIAssets.h"

#include <filesystem>
#include <string>
#include <system_error>

#include <NoxUI/Rendering/UIFont.h>
#include <NoxUI/Rendering/UISvgIcons.h>

#include "NoxCore/Core/VirtualFileSystem.h"

namespace Nox
{
    void RegisterEngineUIAssets()
    {
        NoxUI::UIFont::SetDefaultFontPath("assets/fonts/inter/Inter-Regular.ttf");
        for (const char* weight : { "Regular", "Medium", "SemiBold", "Bold", "Italic" })
            NoxUI::UIFont::RegisterFontPath(weight, std::string("assets/fonts/inter/Inter-") + weight + ".ttf");

        // A packaged game has its 1500 icons in a pack (GamePackager), the editor in a folder. (A missing folder is logged by NoxUI; icons
        // then draw nothing.)
        const std::filesystem::path folder = "assets/Icons/lucide", pack = "assets/Icons/lucide.npak";
        std::error_code error;
        if (std::filesystem::is_regular_file(pack, error) && VFS::MountPack(pack, folder))
            NoxUI::UISvgIcons::Get().AddIconSet("lucide", [folder](const std::string& file) { return VFS::ReadTextOrEmpty(folder / file); });
        else
            NoxUI::UISvgIcons::Get().AddIconSet("lucide", folder);
    }
}
