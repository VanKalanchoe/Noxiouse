// Project paths that need no project to be loaded and nothing beyond SDL and the standard library: kept apart from Project.cpp
// (whose Load creates the asset managers) so NoxToolsTest links them without the engine's application object.
#include "Project.h"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

namespace Nox
{
    std::filesystem::path Project::GetPlayerDataDirectory(const ProjectConfig& config, const std::filesystem::path& projectDirectory, bool runtime)
    {
        std::filesystem::path folder;
        if (runtime)
        {
            const std::string company = config.Company.empty() ? std::string("Nox") : config.Company;
            const std::string name = config.Name.empty() ? std::string("Game") : config.Name;
            if (char* pref = SDL_GetPrefPath(company.c_str(), name.c_str())) // (makes the folder)
            {
                folder = std::filesystem::path(reinterpret_cast<const char8_t*>(pref));
                SDL_free(pref);
            }
        }
        else
            folder = projectDirectory / "Saved" / "Player";
        if (folder.empty())
            return {};
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        return error ? std::filesystem::path() : folder;
    }
}
