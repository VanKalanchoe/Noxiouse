#include "PackageCommand.h"

#include <chrono>
#include <map>
#include <thread>

#include <NoxTasks/JobSystem.h>
#include <SDL3/SDL_filesystem.h>

#include "GamePackager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Project/Project.h"
#include "ProjectManager/ProjectLibrary.h"
#include "NoxCore/Scripting/ScriptEngine.h"
#include "ScriptBuilder.h"

namespace Nox
{
    int RunPackageCommand(const ApplicationCommandLineArgs& args)
    {
        const std::filesystem::path projectFile = args.ProjectPath().lexically_normal();
        const char* output = args.Value("--output");
        std::error_code error;
        if (projectFile.extension() != ".nproj" || !std::filesystem::is_regular_file(projectFile, error) || !output || !*output)
        {
            if (projectFile.empty())
                NOX_CORE_ERROR("Package: no project given");
            else if (projectFile.extension() != ".nproj" || !std::filesystem::is_regular_file(projectFile, error))
                NOX_CORE_ERROR("Package: '{}' is not a project file (.nproj)", projectFile.generic_string());
            else
                NOX_CORE_ERROR("Package: no output folder given");
            NOX_CORE_INFO("Usage: NoxEditor --package <project.nproj> --output=<folder> [--server] [--development] [--all-scenes] [--loose]\n"
                          "       --server       the dedicated server instead of the game\n"
                          "       --development  the program with console, statistics and log lines instead of the one players get\n"
                          "       --all-scenes   every scene of the project (when scripts load other scenes than the start scene)\n"
                          "       --loose        single files instead of Content.npak and Shaders.npak");
            return 1;
        }
        const std::unique_ptr<FileLock> lock = EditorAssetManager::LockProject(projectFile.parent_path());
        if (!lock)
        {
            NOX_CORE_ERROR("Package: '{}' is open in NoxEditor (package it there: File > Package Game), or another command runs on it. Nothing was done",
                           projectFile.filename().generic_string());
            return 1;
        }

        const NoxTasks::JobSystem jobs;
        if (!Project::Load(projectFile))
        {
            NOX_CORE_ERROR("Package: the project '{}' could not be read", projectFile.generic_string());
            return 1;
        }
        const auto assets = Project::GetActive()->GetEditorAssetManager();
        if (assets->IsRegistryUnreadable())
        {
            NOX_CORE_ERROR("Package: nothing was done, the asset registry is needed to know what the files are");
            return 1;
        }

        // What the editor does when it opens the project: its scripts built, changed models and textures imported.
        const char* base = SDL_GetBasePath();
        ScriptEngine::SetExecutableDirectory(base ? std::filesystem::path(base) : std::filesystem::current_path());
        std::string propsError;
        if (!ProjectLibrary::WriteEngineProps(Project::GetActiveProjectDirectory(), propsError))
            NOX_CORE_WARN("Scripts: {}", propsError);
        if (!ScriptBuilder::BuildNow())
        {
            NOX_CORE_ERROR("Package: stopped, the scripts do not compile");
            return 1;
        }
        const ImportChangedReport imported = assets->ImportChanged({});
        PackageSettings settings;
        std::map<std::filesystem::path, size_t> failed; // (a model is many files: one line for each source)
        for (const ImportedFile& file : imported.Files)
            if (!file.Ok)
            {
                settings.NotImported.push_back(file.File);
                ++failed[file.Source];
            }
        for (const auto& [source, count] : failed)
            NOX_CORE_WARN("Package: {} could not be imported ({} files made from it). The package goes on without them, unless the game names one of them", source.generic_string(), count);
        const std::filesystem::path folder(output);
        settings.OutputDirectory = (folder.is_absolute() || args.LaunchDirectory.empty() ? folder : args.LaunchDirectory / folder).lexically_normal();
        settings.Server = args.HasSwitch("--server");
        settings.Development = args.HasSwitch("--development");
        settings.AllScenes = args.HasSwitch("--all-scenes");
        settings.PackFiles = !args.HasSwitch("--loose");
        const std::shared_ptr<PackageJob> job = PackageJob::Start(settings);
        std::string step;
        for (auto said = std::chrono::steady_clock::now(); !job->IsDone(); std::this_thread::sleep_for(std::chrono::milliseconds(100)))
        {
            const PackageProgress progress = job->GetProgress();
            const auto now = std::chrono::steady_clock::now();
            if (progress.Step == step && now - said < std::chrono::seconds(10))
                continue;
            if (progress.FilesTotal > 0 && progress.Step == step)
                NOX_CORE_INFO("Package: {} ({} of {})", progress.Step, progress.FilesDone, progress.FilesTotal);
            else
                NOX_CORE_INFO("Package: {}", progress.Step);
            step = progress.Step;
            said = now;
        }
        job->Wait();
        const PackageReport& report = job->GetReport();
        for (const std::string& warning : report.Warnings)
            NOX_CORE_WARN("Package: {}", warning);
        if (report.Success)
            for (const ReleaseDuty& duty : report.BeforeRelease)
                NOX_CORE_WARN("Before you release{}: {}: {}{}", duty.CommercialOnly ? " commercially" : "", duty.Library, duty.Task, duty.Link.empty() ? "" : " " + duty.Link);
        if (report.Success)
            NOX_CORE_INFO("Package: done, {} ({:.1f} MB, {:.0f} s)", report.Executable.generic_string(), static_cast<double>(report.Bytes) / (1024.0 * 1024.0), report.Seconds);
        assets->Shutdown();
        return report.Success ? 0 : 1;
    }
}
