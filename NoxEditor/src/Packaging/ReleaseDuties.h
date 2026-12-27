#pragma once

#include <string>
#include <vector>

#include "NoxCore/Project/Project.h"

// What the licences of the libraries in a packaged game ask of whoever releases it, beyond their texts lying in the package (GamePackager puts those there).
// Read from the licences the engine ships with; the wording says what to do and names the licence, the licence itself is what counts.
namespace Nox
{
    struct ReleaseDuty
    {
        std::string Library;
        std::string Task;
        std::string Licence; // the file in the package, and the place in it
        std::string Link;    // where it is done; empty: nowhere in particular
        bool CommercialOnly = false;
    };
    // `rayTracingShaders`: the package has the engine's ReSTIR shaders (RTXDI).
    std::vector<ReleaseDuty> ReleaseDuties(const ProjectPackagingSettings& offers, bool rayTracingShaders);
    // As the text file beside the game.
    std::string ReleaseDutiesText(const std::vector<ReleaseDuty>& duties, const std::string& game);
}
