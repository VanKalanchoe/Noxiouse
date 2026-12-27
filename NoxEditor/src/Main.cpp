#include "NoxCore/Core/Application.h"

#include <cstdint>
#include <filesystem>

#if defined(_WIN32)
// Export D3D12 Agility SDK 1.619 parameters from the executable so Windows loads AgilitySDK\D3D12Core.dll
// and d3d12SDKLayers.dll (providing ID3D12Device15 required by NVIDIA NRI/NRD).
extern "C" {
    __declspec(dllexport) extern const uint32_t D3D12SDKVersion = 620;
    __declspec(dllexport) extern const char* D3D12SDKPath = ".\\AgilitySDK\\";
}
#endif

#include "EditorButtonIcons.h"
#include "EditorLayer.h"
#include "ImportCommand.h"
#include "PackageCommand.h"
#include "ProjectManager/ProjectLibrary.h"
#include "ProjectManager/ProjectManagerLayer.h"

namespace Nox
{
    std::optional<int> RunCommand(const ApplicationCommandLineArgs& args)
    {
        if (args.HasSwitch("--import") || args.HasSwitch("--import-new"))
            return RunImportCommand(args);
        if (args.HasSwitch("--package"))
            return RunPackageCommand(args);
        return std::nullopt;
    }

    Application* CreateApplication(ApplicationCommandLineArgs args)
    {
        ApplicationSpecification spec;
        spec.Name = "NoxEditor";
        spec.WindowSpec.Width = 1920;
        spec.WindowSpec.Height = 1080;
        spec.CommandLineArgs = args;
        spec.isEditor = true;

        RegisterEditorButtonIcons(); // every editor button gets an icon chosen from its text (EditorButtonIcons.h)
        // --user-settings=<folder>: recent projects, templates and window places are read and written there instead of in the user's own
        // folder (a test of the editor leaves no trace in what the person at it opened last).
        if (const char* settings = args.Value("--user-settings"))
            ProjectLibrary::SetSettingsFolderOverride(std::filesystem::absolute(args.LaunchDirectory / settings));
        auto* application = new Application(spec);
        std::filesystem::path project;
        if (args.ProjectFile())
            project = args.ProjectPath(); // (a relative path is relative to where the editor was started)
        else if (!args.HasSwitch("--project-manager") && ProjectLibrary::GetOpenLastProjectAtStartup())
        {
            const std::vector<std::filesystem::path> recent = ProjectLibrary::LoadRecentProjects();
            std::error_code error;
            if (!recent.empty() && std::filesystem::exists(recent.front(), error))
                project = recent.front();
        }

        if (project.empty())
            application->PushLayer<ProjectManagerLayer>();
        else
            application->PushLayer<EditorLayer>(project);
        return application;
    }
}
