// Project creation (2026-12-10, NoxEditor/src/ProjectManager/ProjectLibrary): what New Project writes and refuses, its version control
// files, the scripts project without absolute paths (Intermediate/Nox.Engine.props), the project format check, user templates (saved
// from a project, a new project made from one with its name replaced), the upgrade of an old scripts project, and that a failed create
// leaves nothing behind. Files only: in a temporary folder, with the settings folder (recent list, templates) pointed there too.
#include "ProjectManager/ProjectLibrary.h"
#include "NoxCore/Core/Version.h"
#include "NoxCore/Project/ProjectSerializer.h"

namespace ProjectTestsDetail
{
    inline std::string ReadAll(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    inline void WriteAll(const std::filesystem::path& path, const std::string& text)
    {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    }

    inline bool Contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
}

static void TestProjectLibrary()
{
    using namespace Nox;
    using namespace ProjectTestsDetail;
    SECTION("Project creation");

    std::error_code error;
    const std::filesystem::path root = std::filesystem::temp_directory_path(error) / "NoxProjectTests";
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root / "Settings", error);
    ProjectLibrary::SetSettingsFolderOverride(root / "Settings");

    // Names: the folder, the .nproj, the C# namespace and assembly.
    CHECK(ProjectLibrary::ValidateProjectName("MyGame").empty(), "the name MyGame is accepted");
    CHECK(ProjectLibrary::ValidateProjectName("Factory_2").empty(), "the name Factory_2 is accepted");
    for (const char* bad : { "", "1Game", "My Game", "My-Game", "class", "namespace", "Nox", "System", "Microsoft", "CON", "nul", "com1", "LPT9" })
        CHECK(!ProjectLibrary::ValidateProjectName(bad).empty(), "the name '{}' is refused ({})", bad, ProjectLibrary::ValidateProjectName(bad));
    CHECK(!ProjectLibrary::ValidateProjectName(std::string(65, 'a')).empty(), "a 65-character name is refused");
    CHECK(!ProjectLibrary::ValidateProjectName("Caf\xC3\xA9").empty(), "a name with a non-ASCII letter is refused");

    // A Basic project with Git.
    std::vector<ProjectLibrary::TemplateInfo> templates = ProjectLibrary::ListTemplates();
    CHECK(templates.size() >= 3 && templates[0].Kind == ProjectLibrary::ProjectTemplate::Basic && templates[1].Kind == ProjectLibrary::ProjectTemplate::Blank &&
              templates[2].Kind == ProjectLibrary::ProjectTemplate::TwoD,
          "the templates start with Basic, Blank and 2D ({} listed)", templates.size());
    ProjectLibrary::NewProjectSettings settings;
    settings.Template = templates[0];
    settings.Name = "MyGame";
    settings.Location = root / "Projects";
    settings.Versioning = ProjectLibrary::VersionControl::Git;
    std::string createError;
    const std::filesystem::path projectFile = ProjectLibrary::CreateProject(settings, createError);
    CHECK(!projectFile.empty(), "a Basic project is made ({})", createError);
    const std::filesystem::path directory = root / "Projects" / "MyGame";
    const std::string nproj = ReadAll(directory / "MyGame.nproj");
    CHECK(Contains(nproj, "Name: MyGame") && Contains(nproj, "FormatVersion: " + std::to_string(kProjectFormatVersion)) &&
          Contains(nproj, std::string("EngineVersion: ") + kEngineVersion) && Contains(nproj, "RenderQuality: Auto"),
          "the .nproj has the name, the format and engine version, Render Quality Auto");
    const std::string csproj = ReadAll(directory / "Scripts/MyGame.csproj");
    CHECK(Contains(nproj, "ScriptsDirectory: \"Scripts\"") && Contains(nproj, "Binaries/Scripts/MyGame.dll") && !std::filesystem::exists(directory / "Assets/Scripts", error),
          "the C# scripts live in Scripts/ beside Assets (the .nproj says so), the dll in Binaries/Scripts/; Assets holds content only");
    CHECK(Contains(csproj, "<AssemblyName>MyGame</AssemblyName>") && Contains(csproj, "<RootNamespace>MyGame</RootNamespace>") &&
          Contains(csproj, "<Compile Remove=\"Editor/**\" />"),
          "the scripts project is always made, named after the project, and excludes Editor/**");
    CHECK(Contains(csproj, "<OutputPath>$(NoxProjectDir)Binaries/Scripts/</OutputPath>") &&
          Contains(csproj, "<BaseIntermediateOutputPath>$(NoxProjectDir)Intermediate/Scripts/$(MSBuildProjectName)/</BaseIntermediateOutputPath>") &&
          Contains(csproj, "<Import Project=\"Sdk.props\" Sdk=\"Microsoft.NET.Sdk\" />") && Contains(csproj, "<Import Project=\"Sdk.targets\" Sdk=\"Microsoft.NET.Sdk\" />"),
          "the scripts project builds into Intermediate/Scripts/ and Binaries/Scripts/, not beside the sources");
    {
        bool clean = true; // (an XML comment cannot hold "--": MSBuild refuses the project)
        for (size_t at = csproj.find("<!--"); at != std::string::npos; at = csproj.find("<!--", at + 4))
        {
            const size_t end = csproj.find("-->", at + 4);
            clean = clean && end != std::string::npos && csproj.substr(at + 4, end - at - 4).find("--") == std::string::npos;
        }
        CHECK(clean, "the scripts project's comments hold no --");
    }
    CHECK(Contains(csproj, "$(MSBuildThisFileDirectory)../Intermediate/Nox.Engine.props") && Contains(csproj, "$(NoxScriptCoreDll)") &&
          Contains(csproj, "$(NoxScriptCoreProject)"), "the scripts project finds the engine through Intermediate/Nox.Engine.props");
    CHECK(!Contains(csproj, ":/") && !Contains(csproj, "<HintPath>/") && !Contains(csproj, "Include=\"/"), "the scripts project holds no absolute path");
    const std::string props = ReadAll(directory / "Intermediate/Nox.Engine.props");
    CHECK(Contains(props, "<NoxScriptCoreDll>") && Contains(props, "<NoxScriptCoreProject>") && Contains(props, kEngineVersion),
          "Intermediate/Nox.Engine.props is written with this computer's engine");
    const std::string flyCamera = ReadAll(directory / "Scripts/FlyCamera.cs");
    CHECK(Contains(ReadAll(directory / "Scripts/Rotator.cs"), "namespace MyGame;") &&
          Contains(flyCamera, "namespace MyGame;") && Contains(flyCamera, "public sealed class FlyCamera : EntityBehaviour") &&
          !std::filesystem::exists(directory / "Scripts/FreeCamera.cs") && !std::filesystem::exists(directory / "Scripts/Source"),
          "the example behaviours Rotator and FlyCamera are written in the project's namespace");
#ifdef NOX_TESTS_SOURCE_DIR
    {
        // The template's FlyCamera is the checked-in one, word for word (the user's camera: the editor's feel).
        std::string sample = ReadAll(std::filesystem::path(NOX_TESTS_SOURCE_DIR) / "Tests/Data/FlyCamera.cs");
        sample.erase(std::remove(sample.begin(), sample.end(), '\r'), sample.end());
        std::string generated = flyCamera;
        generated.erase(std::remove(generated.begin(), generated.end(), '\r'), generated.end());
        CHECK(!sample.empty() && generated == sample, "the template's FlyCamera.cs is Tests/Data/FlyCamera.cs");
    }
#endif
    const std::string gitignore = ReadAll(directory / ".gitignore");
    CHECK(Contains(gitignore, ".nox/") && Contains(gitignore, "Intermediate/") && Contains(gitignore, "Saved/") && Contains(gitignore, "Binaries/"),
          "the .gitignore leaves out .nox/ (the MCP token), Intermediate/, Saved/ and Binaries/ (the scripts' build output)");
    const std::string attributes = ReadAll(directory / ".gitattributes");
    CHECK(Contains(attributes, "* text=auto") && Contains(attributes, "*.png binary") && Contains(attributes, "*.nsmesh binary") && !Contains(attributes, "lfs"),
          "the .gitattributes normalises text and marks pictures and cooked assets binary (no LFS)");
    CHECK(ProjectLibrary::HasPendingBasicScene(directory), "the Basic scene is pending until the editor builds it");
    ProjectLibrary::ClearPendingBasicScene(directory);
    CHECK(!ProjectLibrary::HasPendingBasicScene(directory), "the pending Basic scene is cleared");
    CHECK(ProjectLibrary::CheckProjectCompatibility(projectFile).empty(), "this editor can open the new project");

    // The same name again: refused, the project untouched.
    const std::string again = ProjectLibrary::ValidateNewProject(settings);
    CHECK(!again.empty() && Contains(again, "already exists"), "making it again in the same folder is refused ({})", again);
    CHECK(ProjectLibrary::CreateProject(settings, createError).empty() && std::filesystem::exists(projectFile, error), "and the project is still there");

    // Git LFS / no version control.
    settings.Name = "LfsGame";
    settings.Template = templates[1];
    settings.Versioning = ProjectLibrary::VersionControl::GitLfs;
    CHECK(!ProjectLibrary::CreateProject(settings, createError).empty(), "a Blank project with Git LFS is made ({})", createError);
    CHECK(Contains(ReadAll(root / "Projects/LfsGame/.gitattributes"), "*.png filter=lfs diff=lfs merge=lfs -text"), "its binary files go to Git LFS");
    CHECK(!ProjectLibrary::HasPendingBasicScene(root / "Projects/LfsGame"), "a Blank project has no pending Basic scene");
    settings.Name = "PlainGame";
    settings.Versioning = ProjectLibrary::VersionControl::None;
    CHECK(!ProjectLibrary::CreateProject(settings, createError).empty(), "a project without version control is made ({})", createError);
    CHECK(!std::filesystem::exists(root / "Projects/PlainGame/.gitignore", error) && !std::filesystem::exists(root / "Projects/PlainGame/.gitattributes", error),
          "and it has no .gitignore / .gitattributes");

    // Projects from newer engines are not opened.
    WriteAll(root / "Newer/Newer.nproj", "Project:\n  Name: Newer\n  FormatVersion: 99\n  EngineVersion: 9.0.0\n  StartScene: 0\n  AssetDirectory: Assets\n  ScriptModulePath: x\n");
    const std::string newer = ProjectLibrary::CheckProjectCompatibility(root / "Newer/Newer.nproj");
    CHECK(Contains(newer, "9.0.0") && Contains(newer, "format 99"), "a project of format 99 is refused ({})", newer);
    WriteAll(root / "Old/Old.nproj", "Project:\n  Name: Old\n  StartScene: 0\n  AssetDirectory: Assets\n  ScriptModulePath: x\n");
    CHECK(ProjectLibrary::CheckProjectCompatibility(root / "Old/Old.nproj").empty(), "a project from before the format number opens");
    WriteAll(root / "Broken/Broken.nproj", "this: [is not\n");
    CHECK(!ProjectLibrary::CheckProjectCompatibility(root / "Broken/Broken.nproj").empty(), "a file that is not a project is refused");

    // A user template: saved from a project (without what the editor makes again), a project made from it with the name replaced.
    settings.Name = "TplSource";
    settings.Versioning = ProjectLibrary::VersionControl::Git;
    const std::filesystem::path sourceFile = ProjectLibrary::CreateProject(settings, createError);
    CHECK(!sourceFile.empty(), "the template's source project is made ({})", createError);
    const std::filesystem::path source = sourceFile.parent_path();
    WriteAll(source / "Assets/Scenes/Main.nox", "Scene: Main\nEntities:\n  - Entity: 1\n    ScriptComponent:\n      Classes:\n        - TplSource.FreeCamera\n        - Other.Thing\n");
    WriteAll(source / "Scripts/Helper.cs", "namespace TplSource;\nclass TplSourceHelper { string s = \"TplSource.Rotator\"; }\n");
    WriteAll(source / ".nox/mcp-token", "secret");
    WriteAll(source / "Binaries/Scripts/TplSource.dll", "x");
    WriteAll(source / "Intermediate/Scripts/TplSource/x.json", "x");
    WriteAll(source / "Scripts/bin/Release/TplSource.dll", "x"); // (an older build's output beside the sources)
    WriteAll(source / "Saved/Thumbnail.png", "png");
    std::string templateError;
    const std::filesystem::path templateFolder = ProjectLibrary::SaveProjectAsTemplate(sourceFile, "My Base", "A base for my games\nsecond line", templateError);
    CHECK(!templateFolder.empty(), "the project is saved as the template My Base ({})", templateError);
    CHECK(std::filesystem::exists(templateFolder / "Template.yaml", error) && std::filesystem::exists(templateFolder / "Project/TplSource.nproj", error) &&
          std::filesystem::exists(templateFolder / "Template.png", error), "the template has Template.yaml, Template.png and the project's files");
    CHECK(!std::filesystem::exists(templateFolder / "Project/.nox", error) && !std::filesystem::exists(templateFolder / "Project/Intermediate", error) &&
          !std::filesystem::exists(templateFolder / "Project/Saved", error) && !std::filesystem::exists(templateFolder / "Project/Binaries", error) &&
          !std::filesystem::exists(templateFolder / "Project/Scripts/bin", error) && std::filesystem::exists(templateFolder / "Project/Scripts/Helper.cs", error),
          "the template keeps Scripts/ and leaves out .nox/ (the token), Intermediate/, Saved/, Binaries/ and an old bin/");
    CHECK(ProjectLibrary::SaveProjectAsTemplate(sourceFile, "bad/name", "", templateError).empty(), "a template name with / is refused");

    templates = ProjectLibrary::ListTemplates();
    const auto mine = std::find_if(templates.begin(), templates.end(), [](const auto& t) { return t.Kind == ProjectLibrary::ProjectTemplate::User; });
    CHECK(mine != templates.end() && mine->Name == "My Base" && mine->SourceName == "TplSource" && mine->Summary == "A base for my games",
          "New Project lists the template My Base (its summary the description's first line)");
    if (mine != templates.end())
    {
        settings.Template = *mine;
        settings.Name = "Factory";
        const std::filesystem::path factoryFile = ProjectLibrary::CreateProject(settings, createError);
        CHECK(!factoryFile.empty(), "a project is made from My Base ({})", createError);
        const std::filesystem::path factory = root / "Projects/Factory";
        const std::string factoryProject = ReadAll(factory / "Factory.nproj");
        CHECK(Contains(factoryProject, "Name: Factory") && Contains(factoryProject, "Factory.dll") && !Contains(factoryProject, "TplSource"),
              "its .nproj is Factory.nproj, Name and script module renamed");
        CHECK(!std::filesystem::exists(factory / "TplSource.nproj", error) && !std::filesystem::exists(factory / "Scripts/TplSource.csproj", error),
              "the template's names are gone");
        const std::string factoryCsproj = ReadAll(factory / "Scripts/Factory.csproj");
        CHECK(Contains(factoryCsproj, "<AssemblyName>Factory</AssemblyName>") && Contains(factoryCsproj, "<RootNamespace>Factory</RootNamespace>"),
              "its scripts project is Factory.csproj");
        const std::string helper = ReadAll(factory / "Scripts/Helper.cs");
        CHECK(Contains(helper, "namespace Factory;") && Contains(helper, "TplSourceHelper") && Contains(helper, "\"Factory.Rotator\""),
              "C# sources: namespace and qualified names renamed, other identifiers kept ({})", helper);
        const std::string scene = ReadAll(factory / "Assets/Scenes/Main.nox");
        CHECK(Contains(scene, "- Factory.FreeCamera") && Contains(scene, "- Other.Thing") && !Contains(scene, "TplSource"),
              "scenes name the scripts by the new namespace");
        CHECK(std::filesystem::exists(factory / "Intermediate/Nox.Engine.props", error) && std::filesystem::exists(factory / "Saved/TemplateThumbnail.png", error),
              "the copy gets its engine props and the template's picture");
        CHECK(!std::filesystem::exists(factory / ".nox", error), "the copy has no MCP token");
    }

    // A failed create leaves nothing behind: a template whose project file is missing.
    std::filesystem::remove(templateFolder / "Project/TplSource.nproj", error);
    settings.Name = "Broken";
    CHECK(ProjectLibrary::CreateProject(settings, createError).empty() && Contains(createError, "TplSource.nproj"), "a damaged template fails ({})", createError);
    CHECK(!std::filesystem::exists(root / "Projects/Broken", error), "and the half-made folder is removed");

    std::string deleteError;
    CHECK(!ProjectLibrary::DeleteUserTemplate(root / "Projects", deleteError), "deleting a folder that is not a template is refused");
    CHECK(ProjectLibrary::DeleteUserTemplate(templateFolder, deleteError) && !std::filesystem::exists(templateFolder, error), "the template is deleted");

    // An old scripts project (an absolute engine path) is upgraded; one with a relative reference (the sample's) is left as it is.
    const std::filesystem::path old = root / "OldGame/Assets/Scripts/OldGame.csproj";
    WriteAll(old, "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <PropertyGroup>\n    <AssemblyName>OldGame</AssemblyName>\n  </PropertyGroup>\n\n"
                  "  <ItemGroup>\n    <Reference Include=\"Nox.ScriptCore\">\n      <HintPath>C:/Engine/NoxEditor/Scripts/Core/Nox.ScriptCore.dll</HintPath>\n"
                  "      <Private>false</Private>\n    </Reference>\n  </ItemGroup>\n</Project>\n");
    CHECK(ProjectLibrary::UpgradeScriptsProject(old, root / "OldGame"), "an old scripts project with an absolute engine path is upgraded");
    const std::string upgraded = ReadAll(old);
    CHECK(Contains(upgraded, "Nox.Engine.props") && !Contains(upgraded, "C:/Engine") && Contains(upgraded, "<AssemblyName>OldGame</AssemblyName>"),
          "it now imports Nox.Engine.props and keeps the rest");
    CHECK(!ProjectLibrary::UpgradeScriptsProject(old, root / "OldGame"), "upgrading it again changes nothing");
    const std::filesystem::path relative = root / "Sample/Assets/Scripts/Sample.csproj";
    const std::string relativeText = "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <ItemGroup>\n    <ProjectReference Include=\"../../../NoxScriptCore/Nox.ScriptCore.csproj\" />\n  </ItemGroup>\n</Project>\n";
    WriteAll(relative, relativeText);
    CHECK(!ProjectLibrary::UpgradeScriptsProject(relative, root / "Sample") && ReadAll(relative) == relativeText, "a relative engine reference is left as it is");

    // A project made before 2026-12-18 (scripts in Assets/Scripts, bin/ obj/ beside them) has its scripts moved to Scripts/ when it opens.
    {
        const std::filesystem::path O = root / "Layout/OldGame";
        WriteAll(O / "Assets/Scripts/OldGame.csproj",
                 "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <PropertyGroup>\n    <AssemblyName>OldGame</AssemblyName>\n  </PropertyGroup>\n"
                 "  <Import Project=\"$(MSBuildThisFileDirectory)../../Intermediate/Nox.Engine.props\" />\n"
                 "  <ItemGroup>\n    <ProjectReference Include=\"..\\..\\..\\Shared\\Shared.csproj\" />\n  </ItemGroup>\n</Project>\n");
        WriteAll(O / "Assets/Scripts/Source/Mover.cs", "namespace OldGame; public class Mover {}\n");
        WriteAll(O / "Assets/Scripts/bin/Release/OldGame.dll", "old");
        WriteAll(O / "Assets/Scripts/obj/OldGame.AssemblyInfo.cs", "dup");
        WriteAll(O / "Assets/Scenes/Main.nox", "Scene: x");
        WriteAll(O / ".gitignore", "Intermediate/\nSaved/\n");
        ProjectConfig config;
        config.Name = "OldGame";
        config.AssetDirectory = "Assets";
        config.ScriptModulePath = "Scripts/Binaries/OldGame.dll";
        config.EditorScriptModulePath = "Scripts/Editor/bin/Debug/OldGame.Editor.dll";
        WriteAll(O / "Scripts/notes.txt", "mine");
        bool changed = true;
        std::string why = ProjectLibrary::MigrateScriptsLayout(O, O / "Assets", config, changed);
        CHECK(!changed && !why.empty() && std::filesystem::exists(O / "Assets/Scripts/OldGame.csproj", error) && ReadAll(O / "Scripts/notes.txt") == "mine" &&
              config.ScriptsDirectory.empty(), "layout: a Scripts/ that holds files blocks the move and nothing changes ({})", why);
        std::filesystem::remove_all(O / "Scripts", error);
        why = ProjectLibrary::MigrateScriptsLayout(O, O / "Assets", config, changed);
        CHECK(changed && why.empty() && !std::filesystem::exists(O / "Assets/Scripts", error) && std::filesystem::exists(O / "Scripts/Source/Mover.cs", error) &&
              std::filesystem::exists(O / "Assets/Scenes/Main.nox", error), "layout: Assets/Scripts moved to Scripts/, the assets untouched ({})", why);
        CHECK(!std::filesystem::exists(O / "Scripts/bin", error) && !std::filesystem::exists(O / "Scripts/obj", error), "layout: the old bin/ and obj/ are gone");
        CHECK(config.ScriptsDirectory == "Scripts" && config.ScriptModulePath == std::filesystem::path("Binaries/Scripts/OldGame.dll") &&
              config.EditorScriptModulePath.empty(), "layout: the .nproj fields say Scripts and Binaries/Scripts/OldGame.dll");
        const std::string moved = ReadAll(O / "Scripts/OldGame.csproj");
        CHECK(Contains(moved, "$(MSBuildThisFileDirectory)../Intermediate/Nox.Engine.props") && Contains(moved, "../../Shared/Shared.csproj") &&
              Contains(moved, "<NoxProjectDir>") && Contains(moved, "Sdk.targets"), "layout: relative paths follow the move, the output is redirected");
        CHECK(Contains(ReadAll(O / ".gitignore"), "Binaries/"), "layout: the .gitignore gets Binaries/");
        CHECK(ProjectLibrary::MigrateScriptsLayout(O, O / "Assets", config, changed).empty() && !changed, "layout: opening again changes nothing");
        WriteAll(O / "Assets/Scripts/obj/x.json", "x");
        ProjectLibrary::MigrateScriptsLayout(O, O / "Assets", config, changed);
        CHECK(!std::filesystem::exists(O / "Assets/Scripts", error), "layout: an Assets/Scripts that git left with only build output is removed");
        WriteAll(O / "Assets/Scripts/Keep.cs", "// mine");
        why = ProjectLibrary::MigrateScriptsLayout(O, O / "Assets", config, changed);
        CHECK(std::filesystem::exists(O / "Assets/Scripts/Keep.cs", error) && Contains(why, "Keep.cs"),
              "layout: a C# file left in Assets/Scripts stays, and the user is told it is not built ({})", why);
        std::filesystem::remove_all(O / "Assets/Scripts", error);
        std::string moveError;
        CHECK(!ProjectLibrary::MoveScriptsFolder(O, O / "Assets", config, "../Outside", moveError), "layout: a scripts folder outside the project is refused");
        CHECK(!ProjectLibrary::MoveScriptsFolder(O, O / "Assets", config, "Binaries/Scripts", moveError), "layout: Binaries/ is refused");
        CHECK(!ProjectLibrary::MoveScriptsFolder(O, O / "Assets", config, "Assets", moveError), "layout: the Assets folder is refused");
        moveError.clear();
        CHECK(ProjectLibrary::MoveScriptsFolder(O, O / "Assets", config, "Code/Game", moveError) && moveError.empty(), "layout: moved to Code/Game ({})", moveError);
        const std::string deeper = ReadAll(O / "Code/Game/OldGame.csproj");
        CHECK(config.ScriptsDirectory == "Code/Game" && Contains(deeper, "'../..'") && Contains(deeper, "$(MSBuildThisFileDirectory)../../Intermediate/Nox.Engine.props") &&
              Contains(deeper, "../../../Shared/Shared.csproj"), "layout: its paths and NoxProjectDir follow");
        const std::string plain = "<Project Sdk=\"Microsoft.NET.Sdk\">\n</Project>\n";
        const auto redirected = ProjectLibrary::RedirectedScriptsProject(plain, O, O / "Scripts");
        const auto deeperProject = redirected ? ProjectLibrary::RedirectedScriptsProject(*redirected, O, O / "Code/Game") : std::nullopt;
        CHECK(redirected && Contains(*redirected, "'..'))</NoxProjectDir>") && deeperProject && Contains(*deeperProject, "'../..'))</NoxProjectDir>") &&
              deeperProject->find("<NoxProjectDir>") == deeperProject->rfind("<NoxProjectDir>") &&
              !ProjectLibrary::RedirectedScriptsProject("<Project Sdk=\"Godot.NET.Sdk/4.3.0\">\n</Project>\n", O, O / "Scripts"),
              "layout: a plain SDK project is redirected (again only NoxProjectDir changes); another SDK is left alone");
    }

    // GS0: .nproj Modules, Plugins, and EditorScriptModulePath round-trip + IsModuleEnabled semantics.
    {
        Ref<Project> proj = CreateRef<Project>();
        auto& cfg = proj->GetConfig();
        cfg.Name = "SimTest";
        cfg.AssetDirectory = "Assets";
        cfg.ScriptModulePath = "Scripts/Binaries/SimTest.dll";
        CHECK(cfg.IsModuleEnabled("Navigation") && cfg.IsModuleEnabled("PlacementGrid"),
              "empty Modules list keeps all optional modules enabled by default");

        cfg.Modules = { "Navigation", "Spline", "PlacementGrid" };
        cfg.Plugins = { "FastBeltSim" };
        cfg.EditorScriptModulePath = "Scripts/Editor/bin/Debug/SimTest.Editor.dll";
        CHECK(cfg.IsModuleEnabled("Navigation") && cfg.IsModuleEnabled("PlacementGrid") && !cfg.IsModuleEnabled("Voxel"),
              "explicit Modules list filters enabled modules");

        const std::filesystem::path gs0File = root / "GS0/SimTest.nproj";
        std::filesystem::create_directories(gs0File.parent_path(), error);
        cfg.Renderer.VariableRateLighting = 0;
        cfg.Renderer.Upscaler = 0; // (0 is a choice, not "as the preset")
        ProjectSerializer writer(proj);
        CHECK(writer.Serialize(gs0File), "GS0 .nproj serializes cleanly");

        Ref<Project> reloaded = CreateRef<Project>();
        ProjectSerializer reader(reloaded);
        CHECK(reader.Deserialize(gs0File), "GS0 .nproj deserializes cleanly");
        const auto& rcfg = reloaded->GetConfig();
        CHECK(rcfg.Modules.size() == 3 && rcfg.Modules[0] == "Navigation" && rcfg.Modules[2] == "PlacementGrid",
              "Modules round-trip through .nproj");
        CHECK(rcfg.Plugins.size() == 1 && rcfg.Plugins[0] == "FastBeltSim",
              "Plugins round-trip through .nproj");
        CHECK(rcfg.EditorScriptModulePath == std::filesystem::path("Scripts/Editor/bin/Debug/SimTest.Editor.dll"),
              "EditorScriptModulePath round-trips through .nproj");
        CHECK(rcfg.Renderer.Upscaler == 0 && rcfg.Renderer.VariableRateLighting == 0 && rcfg.Renderer.TAA == -1, "a project's upscaler and lighting rate choices are kept, the rest stays with the preset");
    }

    ProjectLibrary::SetSettingsFolderOverride({});
    std::filesystem::remove_all(root, error);
}
