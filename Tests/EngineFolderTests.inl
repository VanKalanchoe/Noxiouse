// Where the editor and the runtime find the engine's own files (NoxCore/Core/EngineFolder: the folder with assets/shaders, made the
// working directory at start). Files only, in a temporary folder: the layouts a program meets -- started from its folder, a
// double-click on an installed or packaged program (another working directory), a build tree's output folder below the repository,
// --engine-folder, and nothing at all.
#include "NoxCore/Core/EngineFolder.h"

#include <fstream>
#include <system_error>

namespace EngineFolderTestsDetail
{
    inline void MakeEngineFolder(const std::filesystem::path& folder)
    {
        std::filesystem::create_directories(folder / "assets" / "shaders");
        std::ofstream(folder / "assets" / "shaders" / "Skybox.slang") << "// test\n";
    }

    inline bool Same(const std::filesystem::path& a, const std::filesystem::path& b)
    {
        std::error_code error;
        return !a.empty() && std::filesystem::equivalent(a, b, error);
    }
}

static void TestEngineFolder()
{
    using namespace Nox;
    using namespace EngineFolderTestsDetail;
    SECTION("Engine folder");

    std::error_code error;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "NoxEngineFolderTest";
    std::filesystem::remove_all(root, error);

    // The repository: NoxEditor/assets/shaders, and a build tree's output folder three levels below it (out/build/x64-Release/NoxEditor).
    const std::filesystem::path repository = root / "Repo";
    MakeEngineFolder(repository / "NoxEditor");
    const std::filesystem::path buildOutput = repository / "out" / "build" / "x64-Release" / "NoxEditor";
    std::filesystem::create_directories(buildOutput / "assets" / "Templates"); // (the build copies the templates there: not an engine folder)
    // An installed editor: the program and assets side by side.
    const std::filesystem::path installed = root / "Tools" / "NoxEditor";
    MakeEngineFolder(installed);
    // Somewhere else: a desktop, a project folder.
    const std::filesystem::path elsewhere = root / "Desktop";
    std::filesystem::create_directories(elsewhere);

    CHECK(IsEngineFolder(repository / "NoxEditor"), "a folder with assets/shaders is an engine folder");
    CHECK(!IsEngineFolder(buildOutput), "a folder with only assets/Templates is not");
    CHECK(!IsEngineFolder(std::filesystem::path()), "an empty path is not");
    // A packaged game has its shaders in a pack, and no sources.
    std::filesystem::create_directories(root / "Game");
    std::ofstream(root / "Game" / "Shaders.npak") << "pack";
    CHECK(IsEngineFolder(root / "Game"), "a packaged game's folder with Shaders.npak is one");

    // Started from the engine folder (Visual Studio's debugger: NoxEditor/): the working directory wins.
    EngineFolderSearch search = FindEngineFolder({}, repository / "NoxEditor", buildOutput);
    CHECK(Same(search.Folder, repository / "NoxEditor") && search.How == "working directory", "working directory first ({}, {})",
          search.Folder.generic_string(), search.How);

    // A double-click on the installed editor: the working directory is somewhere else, the assets sit next to the program.
    search = FindEngineFolder({}, elsewhere, installed);
    CHECK(Same(search.Folder, installed) && search.How == "next to the executable", "next to the executable ({}, {})",
          search.Folder.generic_string(), search.How);
    CHECK(search.Looked.size() == 2, "two folders looked at ({})", search.Looked.size());

    // The build tree's program started from Rider or a shortcut: up the parents to the repository's NoxEditor/.
    search = FindEngineFolder({}, elsewhere, buildOutput);
    CHECK(Same(search.Folder, repository / "NoxEditor") && search.How == "source tree", "a build tree finds the repository's NoxEditor ({}, {})",
          search.Folder.generic_string(), search.How);

    // --engine-folder: that folder, even when the working directory would do.
    search = FindEngineFolder(installed, repository / "NoxEditor", buildOutput);
    CHECK(Same(search.Folder, installed) && search.How == "--engine-folder", "--engine-folder wins ({})", search.Folder.generic_string());
    // A wrong --engine-folder is an error, never quietly another folder.
    search = FindEngineFolder(elsewhere, repository / "NoxEditor", buildOutput);
    CHECK(search.Folder.empty() && search.Looked.size() == 1, "a wrong --engine-folder finds nothing ({} looked)", search.Looked.size());

    // Nothing anywhere (a dedicated server copied on its own): empty, with every folder looked at listed for the error.
    const std::filesystem::path lonely = root / "Server" / "bin";
    std::filesystem::create_directories(lonely);
    search = FindEngineFolder({}, elsewhere, lonely);
    CHECK(search.Folder.empty(), "no engine folder found when there is none");
    CHECK(search.Looked.size() >= 4, "the folders looked at are listed ({})", search.Looked.size());

    // A relative working directory is made absolute (the log line and the error show real paths).
    const std::filesystem::path previous = std::filesystem::current_path();
    std::filesystem::current_path(repository, error);
    search = FindEngineFolder({}, "NoxEditor", lonely);
    CHECK(search.Folder.is_absolute() && Same(search.Folder, repository / "NoxEditor"), "a relative folder is made absolute ({})",
          search.Folder.generic_string());
    std::filesystem::current_path(previous, error);

    // A packaged game (File > Package Game): Game/<Name>.nproj next to the executable. The build tree's NoxRuntime has no Game/
    // (Renderer::createTextureImage skips the editor's sample texture only in the packaged one).
    const std::filesystem::path packaged = root / "Packaged";
    std::filesystem::create_directories(packaged / "Game");
    CHECK(!IsPackagedGameFolder(packaged), "a Game/ folder without a project file is no packaged game");
    std::ofstream(packaged / "Game" / "MyGame.nproj") << "Project:\n";
    CHECK(IsPackagedGameFolder(packaged), "Game/MyGame.nproj next to the executable is a packaged game");
    CHECK(!IsPackagedGameFolder(buildOutput) && !IsPackagedGameFolder({}), "a build tree's folder (or none) is no packaged game");

    std::filesystem::remove_all(root, error);
}
