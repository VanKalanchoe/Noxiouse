#include "EngineFolder.h"

namespace Nox
{
    bool IsEngineFolder(const std::filesystem::path& folder)
    {
        std::error_code error;
        return !folder.empty() && (std::filesystem::is_directory(folder / "assets" / "shaders", error) || std::filesystem::is_regular_file(folder / "Shaders.npak", error));
    }

    EngineFolderSearch FindEngineFolder(const std::filesystem::path& requested, const std::filesystem::path& workingDirectory,
                                        const std::filesystem::path& executableDirectory)
    {
        EngineFolderSearch search;
        auto check = [&search](const std::filesystem::path& folder, const char* how)
        {
            if (folder.empty() || !search.Folder.empty())
                return;
            std::error_code error;
            std::filesystem::path normal = std::filesystem::weakly_canonical(folder, error);
            if (error)
                normal = folder.lexically_normal();
            search.Looked.push_back(normal);
            if (IsEngineFolder(normal))
            {
                search.Folder = normal;
                search.How = how;
            }
        };
        if (!requested.empty())
        {
            // Asked for: that folder or nothing (a wrong --engine-folder is an error, not a reason to pick another).
            check(requested, "--engine-folder");
            return search;
        }
        check(workingDirectory, "working directory");
        check(executableDirectory, "next to the executable");
        std::filesystem::path parent = executableDirectory;
        for (int level = 0; level < 6 && search.Folder.empty(); ++level)
        {
            const std::filesystem::path up = parent.parent_path();
            if (up.empty() || up == parent)
                break;
            parent = up;
            check(parent, "source tree");
            check(parent / "NoxEditor", "source tree");
        }
        return search;
    }

    bool IsPackagedGameFolder(const std::filesystem::path& executableDirectory)
    {
        std::error_code error;
        const std::filesystem::path game = executableDirectory / "Game";
        if (executableDirectory.empty() || !std::filesystem::is_directory(game, error))
            return false;
        for (std::filesystem::directory_iterator it(game, error), end; !error && it != end; it.increment(error))
            if (it->path().extension() == ".nproj")
                return true;
        return false;
    }
}
