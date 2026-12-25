#include "ImportCommand.h"

#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Project/Project.h"

#include <NoxTasks/JobSystem.h>

namespace Nox
{
    int RunImportCommand(const ApplicationCommandLineArgs& args)
    {
        const std::filesystem::path projectFile = args.ProjectPath().lexically_normal();
        std::error_code error;
        if (projectFile.empty() || projectFile.extension() != ".nproj" || !std::filesystem::is_regular_file(projectFile, error))
        {
            if (projectFile.empty())
                NOX_CORE_ERROR("Import: no project given");
            else
                NOX_CORE_ERROR("Import: '{}' is not a project file (.nproj)", projectFile.generic_string());
            NOX_CORE_INFO("Usage: NoxEditor --import <project.nproj>      every changed model and texture\n"
                          "       NoxEditor --import-new <project.nproj>  also models that were never imported");
            return 1;
        }
        const std::unique_ptr<FileLock> lock = EditorAssetManager::LockProject(projectFile.parent_path());
        if (!lock)
        {
            NOX_CORE_ERROR("Import: '{}' is open in NoxEditor (which imports what changes by itself), or another import runs on it. Nothing was done",
                           projectFile.filename().generic_string());
            return 1;
        }

        const NoxTasks::JobSystem jobs;
        if (!Project::Load(projectFile))
        {
            NOX_CORE_ERROR("Import: the project '{}' could not be read", projectFile.generic_string());
            return 1;
        }
        const auto assets = Project::GetActive()->GetEditorAssetManager();
        if (assets->IsRegistryUnreadable())
        {
            NOX_CORE_ERROR("Import: nothing was done, the asset registry is needed to know what the files are");
            return 1;
        }

        ImportChangedOptions options;
        options.NewModels = args.HasSwitch("--import-new");
        options.Progress = [](const ImportedFile& file)
        {
            if (file.Ok)
                NOX_CORE_INFO("Import: {} -> {} ({:.1f} s)", file.Source.generic_string(), file.File.generic_string(), file.Seconds);
            else
                NOX_CORE_ERROR("Import: {} FAILED (the reason is above)", file.Source.generic_string());
        };
        const ImportChangedReport report = assets->ImportChanged(options);

        for (const std::filesystem::path& model : report.NewModels)
            NOX_CORE_INFO("Import: {} was never imported (--import-new does it)", model.generic_string());
        for (const ImportedFile& file : report.Files) // (again, together at the end: the log between may be long)
            if (!file.Ok)
                NOX_CORE_ERROR("Import: failed: {}", file.Source.generic_string());
        NOX_CORE_INFO("Import: {} imported, {} failed, {} unchanged, {:.1f} s", report.Files.size() - report.Failed, report.Failed, report.UpToDate,
                      report.Seconds);
        assets->Shutdown();
        return report.Failed == 0 ? 0 : 1;
    }
}
