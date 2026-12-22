#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "NoxCore/Project/Project.h"

// What the Project Manager and the editor share about projects on this computer: the recent list and the manager's settings (kept in
// the user's settings folder, not in any project), reading a project's name, and making a new project's files. Like Unreal's Project
// Browser / Godot's Project Manager: a project is a folder with its <Name>.nproj, its Assets/ and its own C# scripts project, so any
// number of games live side by side and each opens on its own.
namespace Nox::ProjectLibrary
{
    // Where the recent list, the manager's settings and the user's templates are kept: SDL's per-user folder (Windows
    // %APPDATA%/Nox/NoxEditor/). A test points it at a folder of its own (empty path: back to SDL's).
    void SetSettingsFolderOverride(const std::filesystem::path& folder);

    // Most recent first (at most 10), absolute paths of .nproj files.
    std::vector<std::filesystem::path> LoadRecentProjects();
    void RememberRecentProject(const std::filesystem::path& projectFile);
    void ForgetRecentProject(const std::filesystem::path& projectFile);

    // Unreal's "Always load last project on startup": the editor skips the Project Manager and opens the most recent project.
    bool GetOpenLastProjectAtStartup();
    void SetOpenLastProjectAtStartup(bool open);
    // Where New Project puts projects (last used, else Documents/Nox Projects).
    std::filesystem::path GetDefaultProjectLocation();
    void SetDefaultProjectLocation(const std::filesystem::path& location);

    // The Name in a .nproj (its file name when it cannot be read).
    std::string ReadProjectName(const std::filesystem::path& projectFile);
    // Why this editor cannot open the project (empty: it can): a project saved by a newer engine, whose project format is higher than
    // this one reads (Project.h kProjectFormatVersion), or a file that is not a project. Read before opening, so the Project Manager
    // says so instead of opening and failing.
    std::string CheckProjectCompatibility(const std::filesystem::path& projectFile);

    // The project's picture in the Project Manager (Unreal's Saved/AutoScreenshot.png): the editor's view, taken when a scene is saved
    // and once after the project opens if it has none.
    std::filesystem::path ThumbnailPath(const std::filesystem::path& projectDirectory);
    // The picture the Project Manager shows for a project, the first that exists (as Unreal's Project Browser): the project's own
    // <Name>.png beside its .nproj (a picture chosen for it, Unreal's <Project>.png), its screenshot (ThumbnailPath), the picture of the
    // template it was made from (copied into Saved/ when it was made, until it has a screenshot). Empty: none.
    std::filesystem::path FindProjectPicture(const std::filesystem::path& projectFile);

    // The sample project of the repository the editor was built in (Facerun), if the editor runs from its build folder there.
    std::filesystem::path FindSampleProject();

    // ------------------------------------------------------------------------------------------------------------------ templates
    // The engine's own templates (Unreal's Blank / Basic): Basic opens on a level with a sky, a sun, a grid floor and a camera that
    // flies in Play; Blank on nothing at all (black until something is added). The editor builds Basic's scene the first time the project
    // opens (its floor mesh, grid texture and material go through the asset pipeline, which needs the open project).
    // TwoD: a 2D game's start (an orthographic camera, a floor and a box that falls), pixels as units, opened in the 2D view.
    enum class ProjectTemplate { Basic, Blank, TwoD, User };

    // A template the New Project page offers: the engine's three, then the user's own (Unreal's custom templates, Unity's project templates):
    // a project saved with File > Save Project as Template, kept in the user's settings folder (UserTemplatesDirectory()/<Name>/) as
    // Template.yaml (name, description, the project name inside), Template.png (its picture) and Project/ (the project's files).
    struct TemplateInfo
    {
        ProjectTemplate Kind = ProjectTemplate::Basic;
        std::string Name;
        std::string Summary;      // one line under the tile
        std::string Description;  // the details pane
        std::filesystem::path Picture;
        // User templates only:
        std::filesystem::path Folder;      // UserTemplatesDirectory()/<folder>
        std::string SourceName;            // the project's Name inside (replaced by the new project's)
        float WorldUnitsPerMeter = 100.0f; // the template project's (2D and user templates keep their own units)
        std::string EngineVersion;         // the engine that saved it
    };
    std::filesystem::path UserTemplatesDirectory();
    // Basic, Blank, 2D, then the user's templates by name.
    std::vector<TemplateInfo> ListTemplates();
    // The engine template's picture (shipped with the editor, Unreal's template Media/ images): assets/Templates/<Template>.png, 16:9.
    std::filesystem::path TemplatePicturePath(ProjectTemplate projectTemplate);

    // Saves the project as a user template named `templateName` (a folder name; one that exists is replaced): its files without what
    // the editor makes again (Intermediate/, Saved/, Build/, .nox/, the scripts' bin/ obj/ Binaries/, IDE folders), its picture, and
    // Template.yaml. Returns the template's folder, or empty with `error` set.
    std::filesystem::path SaveProjectAsTemplate(const std::filesystem::path& projectFile, const std::string& templateName,
                                                const std::string& description, std::string& error);
    // Deletes a user template's folder (only inside UserTemplatesDirectory()).
    bool DeleteUserTemplate(const std::filesystem::path& folder, std::string& error);

    // ------------------------------------------------------------------------------------------------------------------ new project
    // Godot's "Version Control Metadata": Git writes a .gitignore (what the editor makes again, the machine's settings, the MCP token in
    // .nox/) and a .gitattributes (text line endings, binary files never merged as text); Git LFS also stores the binary files (pictures,
    // models, sounds, cooked assets) with Git LFS -- needs `git lfs install` on every computer that clones it.
    enum class VersionControl { None, Git, GitLfs };
    std::string GitIgnoreText();
    std::string GitAttributesText(bool lfs);

    struct NewProjectSettings
    {
        TemplateInfo Template;            // default: Basic
        std::string Name;                 // also the C# namespace and assembly (ValidateProjectName)
        std::filesystem::path Location;   // the project's folder is Location/Name
        float WorldUnitsPerMeter = 100.0f;// 100 = 1 unit is 1 cm (Unreal), 1 = 1 unit is 1 m (Godot, Unity); a user template keeps its own
        VersionControl Versioning = VersionControl::Git;
    };
    // Why a name cannot be a project's (empty: it can): it is the folder, the .nproj, the C# namespace and the scripts' assembly, so
    // letters, digits and '_', not starting with a digit, not a C# keyword, not a namespace the scripts already use (Nox, System,
    // Microsoft), not a name Windows reserves for devices (CON, NUL, COM1, ...).
    std::string ValidateProjectName(const std::string& name);
    // Why a project cannot be made with these settings (empty: it can).
    std::string ValidateNewProject(const NewProjectSettings& settings);
    // Makes Location/Name/ with <Name>.nproj, Assets/ (Scenes, Scripts with the C# project, an empty asset registry), the version
    // control files and the template's picture -- or a copy of a user template with its name replaced. On failure nothing is left behind
    // (the folder is removed again when this call made it). Returns the .nproj, or empty with `error` set.
    std::filesystem::path CreateProject(const NewProjectSettings& settings, std::string& error);

    // The engine template the editor still has to build when the project opens (Basic's scene): written into Saved/NewProject.txt by
    // CreateProject, so a project whose first opening failed builds it the next time; cleared once the scene is saved.
    bool HasPendingBasicScene(const std::filesystem::path& projectDirectory);
    bool HasPending2DScene(const std::filesystem::path& projectDirectory);
    void ClearPendingBasicScene(const std::filesystem::path& projectDirectory);

    // ------------------------------------------------------------------------------------------------------------------ scripts
    // A C# scripts project in `scriptsDirectory` (the project's Scripts/: <Name>.csproj + the example behaviours Rotator.cs and
    // FlyCamera.cs straight in it), referencing the engine through the project's Intermediate/Nox.Engine.props (WriteEngineProps), its
    // build output in Intermediate/Scripts/ and Binaries/Scripts/ (RedirectedScriptsProject).
    bool CreateScriptsProject(const std::filesystem::path& projectDirectory, const std::filesystem::path& scriptsDirectory, const std::string& name,
                              std::string& error);
    // A plain SDK .csproj (<Project Sdk="Microsoft.NET.Sdk">) with its build output moved out of its folder, Unreal's Binaries /
    // Intermediate: explicit Sdk.props / Sdk.targets imports so BaseIntermediateOutputPath (obj) can be set before the SDK reads it;
    // NoxProjectDir = the project folder relative to the .csproj; obj in Intermediate/Scripts/<csproj name>/, the dll in Binaries/Scripts/.
    // One already redirected gets its NoxProjectDir updated. nullopt: not the plain SDK form (left to the user).
    std::optional<std::string> RedirectedScriptsProject(const std::string& text, const std::filesystem::path& projectDirectory,
                                                        const std::filesystem::path& scriptsDirectory);
    // Why `relative` cannot be the scripts folder (empty: it can): a folder inside the project, not Intermediate/ Binaries/ Saved/ .nox/
    // Build/ (the editor's), not the asset folder itself.
    std::string ValidateScriptsFolder(const std::filesystem::path& projectDirectory, const std::filesystem::path& assetDirectory,
                                      const std::filesystem::path& relative);
    // Moves the scripts folder to `newRelative` (Project Settings > Scripts, and the move out of Assets/): the old build output (bin/,
    // obj/, Binaries/) removed, the folder renamed, every .csproj in it with its relative paths made right and its output redirected,
    // `config` updated (ScriptsDirectory; from the old layout also ScriptModulePath = Binaries/Scripts/<Name>.dll and the .gitignore).
    // Refused, with nothing changed, when the target exists and is not empty. The caller saves the .nproj. On success `error` can
    // still hold warnings for the user (the old folder not removed fully, a .csproj that could not be redirected).
    bool MoveScriptsFolder(const std::filesystem::path& projectDirectory, const std::filesystem::path& assetDirectory, ProjectConfig& config,
                           const std::filesystem::path& newRelative, std::string& error);
    // On opening: a project made before 2026-12-18 (no ScriptsDirectory, a .csproj in Assets/Scripts) gets its scripts moved to Scripts/
    // (`changed`: save the .nproj); a project whose scripts moved already loses an Assets/Scripts that holds only old build output. Returns
    // why the scripts could not move, the move's warnings, or C# files left in Assets/Scripts that are no longer built (empty: all fine).
    std::string MigrateScriptsLayout(const std::filesystem::path& projectDirectory, const std::filesystem::path& assetDirectory, ProjectConfig& config,
                                     bool& changed);
    // Where this computer's engine is, for the scripts project: Intermediate/Nox.Engine.props with NoxScriptCoreDll (the
    // Nox.ScriptCore.dll next to this editor) or NoxScriptCoreProject (the repository's Nox.ScriptCore.csproj). Not in version control:
    // the editor writes it whenever the project opens (as Unity regenerates its .csproj files), so the project moves between folders and
    // computers and the .csproj never holds an absolute path.
    bool WriteEngineProps(const std::filesystem::path& projectDirectory, std::string& error);
    // The scripts project of a project made before Nox.Engine.props (its engine reference an absolute path the editor wrote): that
    // reference replaced by the props import. False when the .csproj is not one the editor made that way (left as it is).
    bool UpgradeScriptsProject(const std::filesystem::path& csproj, const std::filesystem::path& projectDirectory);
    // What the scripts project's engine reference is (the text CreateScriptsProject puts in the .csproj), for the project whose .csproj is
    // in `scriptsDirectory`.
    std::string EngineReferenceText(const std::filesystem::path& projectDirectory, const std::filesystem::path& scriptsDirectory);
}
