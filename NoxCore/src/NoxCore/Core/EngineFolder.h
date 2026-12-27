#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace Nox
{
    // The folder the engine's own files are read from -- assets/shaders, assets/fonts, assets/textures, assets/Templates, ... -- by
    // paths relative to the working directory ("assets/shaders/Skybox.slang"). The program makes it its working directory at start
    // (SDL_AppInit, before the log opens), so the editor and the runtime work whatever folder they were started from: Visual Studio's
    // debugger (NoxEditor/), a double-click on the installed NoxEditor.exe, a shortcut, Rider, a packaged game started from a
    // terminal elsewhere. Unreal finds its Engine/ folder from the executable the same way.
    struct EngineFolderSearch
    {
        std::filesystem::path Folder; // empty: none found
        std::string How;              // "--engine-folder", "working directory", "next to the executable", "source tree"
        std::vector<std::filesystem::path> Looked; // every folder checked, in order (for the error)
    };

    // A folder with assets/shaders in it (what every program with a window needs), or a packaged game's with its Shaders.npak.
    bool IsEngineFolder(const std::filesystem::path& folder);

    // In order: `requested` (--engine-folder=<path>), the working directory, the executable's folder, then the executable's parents
    // (up to 6) and their NoxEditor/ -- a build tree's bin folder finds the repository's NoxEditor/assets.
    EngineFolderSearch FindEngineFolder(const std::filesystem::path& requested, const std::filesystem::path& workingDirectory,
                                        const std::filesystem::path& executableDirectory);

    // A game made by File > Package Game: a Game/ folder holding a project file (*.nproj) next to the executable. A build tree's
    // NoxRuntime has none (it plays the project it is given or finds in Facerun/).
    bool IsPackagedGameFolder(const std::filesystem::path& executableDirectory);
}
