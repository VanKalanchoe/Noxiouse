#include "ReleaseDuties.h"

namespace Nox
{
    std::vector<ReleaseDuty> ReleaseDuties(const ProjectPackagingSettings& offers, bool rayTracingShaders)
    {
        std::vector<ReleaseDuty> duties;
        if (offers.DLSS)
        {
            duties.push_back({ "NVIDIA DLSS and Reflex",
                               "Tell NVIDIA before you sell the game: company, publisher and developer name, the SDK used (DLSS, Reflex), the game's name, platform, release date and a link.",
                               "nvngx_dlss.license.txt, supplement 4", "https://developer.nvidia.com/sw-notification", true });
            duties.push_back({ "NVIDIA DLSS",
                               "Name DLSS and show NVIDIA's logo on the splash screen, in the credits, and in the game's About page if it has one.",
                               "nvngx_dlss.license.txt, supplement 7.1 (b)", {}, false });
            duties.push_back({ "NVIDIA Reflex", "Call the option NVIDIA Reflex in the game's settings, as NVIDIA's guidelines show it.", "reflex.license.txt, supplement 3.1", {}, false });
        }
        if (rayTracingShaders)
            duties.push_back({ "NVIDIA RTXDI (the engine's ReSTIR lighting)",
                               "Name RTXDI and show NVIDIA's logo in the credits, or in the game's documentation if it has no credits.",
                               "RTXDI.license.txt, supplement 7.1 (c)", {}, false });
        if (offers.SelfContainedDotNet)
            duties.push_back({ "Microsoft .NET runtime",
                               "Give the game your copyright line (Project Settings > Description > Copyright) and terms of use that players accept (an EULA; shops have a field for it), which protect the .NET runtime as its own licence does.",
                               "dotnet/LICENSE.txt, Distribution Requirements", {}, false });
        if (offers.DLSS || rayTracingShaders)
            duties.push_back({ "NVIDIA SDKs", "The same terms of use must protect NVIDIA's parts as their licence does.",
                               offers.DLSS ? "nvngx_dlss.license.txt, 2 (c)" : "RTXDI.license.txt, 2 (c)", {}, false });
        duties.push_back({ "FreeType (text)", "Name the FreeType Project in the credits or the documentation: \"Portions of this software are copyright The FreeType Project (www.freetype.org).\"",
                           "THIRD_PARTY_NOTICES.md, FreeType", {}, false });
        return duties;
    }

    std::string ReleaseDutiesText(const std::vector<ReleaseDuty>& duties, const std::string& game)
    {
        std::string text = "Before you release " + game + "\n\n"
                           "Some libraries in this game ask for more than their licence text in the Data folder. This list is for you, not for your players: do not\n"
                           "give this file away with the game. It is a summary and no legal advice; the licences named here are what counts.\n";
        for (const ReleaseDuty& duty : duties)
        {
            text += "\n[ ] " + duty.Library + (duty.CommercialOnly ? "  (only for a commercial release)" : "") + "\n    " + duty.Task + "\n";
            if (!duty.Link.empty())
                text += "    Where: " + duty.Link + "\n";
            text += "    Licence: Data/" + duty.Licence + "\n";
        }
        return text;
    }
}
