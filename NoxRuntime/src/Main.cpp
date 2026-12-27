#include "NoxCore/Core/Application.h"
#include "NoxCore/Project/PlayerSettings.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Project/ProjectSerializer.h"

#include "RuntimeLayer.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#if defined(_WIN32)
// Export D3D12 Agility SDK 1.619 parameters from the executable so Windows loads AgilitySDK\D3D12Core.dll
// and d3d12SDKLayers.dll (providing ID3D12Device15 required by NVIDIA NRI/NRD).
extern "C" {
    __declspec(dllexport) extern const uint32_t D3D12SDKVersion = 620;
    __declspec(dllexport) extern const char* D3D12SDKPath = ".\\AgilitySDK\\";
}
#endif

namespace Nox
{
    std::optional<int> RunCommand(const ApplicationCommandLineArgs&) { return std::nullopt; }

    // The standalone player (docs/plans/Runtime_And_Packaging_Plan_2026-10.md, R1): the engine without the editor -- no ImGui, no
    // panels, the scene rendered straight to the window. Usage: NoxRuntime [switches] [--project=]<project.nproj>
    // Networking (docs/plans/Networking_Plan_2026-11.md, NET1; RuntimeLayer::StartNetworking):
    //   --server                 a dedicated server: no window, GPU or sound, listening for clients (--port=7777)
    //   --listen                 a listen server: plays in a window and accepts clients too
    //   --connect=<address>      a client: joins the server at 192.168.1.5:7777 / myserver.lan / loopback
    //   --tickrate=N             (server) main loop updates a second (60; the simulation's tick stays Scene::TickRate)
    //   --nosplash               no splash window while the engine starts (SplashWindow; the editor's multiplayer Play passes it)
    // A value follows its switch with '=' or as the next argument ("--connect localhost:7777": Rider's argument presets);
    // ApplicationCommandLineArgs::TakesValue lists the switches that take one.
    Application* CreateApplication(ApplicationCommandLineArgs args)
    {
        ApplicationSpecification specification;
        specification.Name = "NoxRuntime";
        specification.WindowSpec.Width = 1920;
        specification.WindowSpec.Height = 1080;
        specification.CommandLineArgs = args;
        specification.isEditor = false;
        // The game's window before it exists: its title (the project's Display Name) and, when it opens Windowed, its size -- the
        // player's (Settings.yaml in the player's folder), else the project's Default Resolution -- in pixels, fitted to the screen.
        // (A window resized once the renderer runs rebuilds the swapchain and render targets mid-load.)
        if (!args.IsDedicatedServer())
        {
            if (const std::filesystem::path projectFile = FindRuntimeProjectFile(args); !projectFile.empty())
            {
                Ref<Project> project = CreateRef<Project>(); // (only read here: Project::Load in RuntimeLayer makes it the active one)
                if (ProjectSerializer(project).Deserialize(projectFile))
                {
                    const ProjectConfig& config = project->GetConfig();
                    PlayerSettingsData player;
                    specification.PlayerFolder = Project::GetPlayerDataDirectory(config, projectFile.parent_path(), true);
                    Log::OpenPlayerLog(specification.PlayerFolder);
                    PlayerSettings::LoadFrom(specification.PlayerFolder / "Settings.yaml", player);
                    const ResolvedPlayerSettings resolved = ResolvePlayerSettings(player, config.WindowMode, config.ResolutionWidth,
                                                                                  config.ResolutionHeight, config.RenderQuality);
                    specification.Name = config.GetDisplayName();
                    specification.RayTracing = config.RayTracing;
                    specification.RenderQuality = resolved.RenderQuality;
                    specification.WindowSpec.Width = resolved.Width;
                    specification.WindowSpec.Height = resolved.Height;
                    specification.WindowSpec.ScaleByDisplay = false; // (pixels, as the player picked them)
                    specification.WindowSpec.FitToDisplay = true;
                }
            }
        }
        // --window-size=w,h / --window-pos=x,y with --windowed (screen coordinates; the editor's multiplayer Play tiles its players'
        // windows this way): the window is created there at that size. (Resizing it after the renderer started rebuilt the swapchain,
        // the render targets and DLSS in the frames the scene and its voxel world were loading -- the window showed garbage until
        // the next resize.)
        if (args.HasSwitch("--windowed"))
        {
            int first = 0, second = 0;
            if (const char* size = args.Value("--window-size"); size && std::sscanf(size, "%d,%d", &first, &second) == 2 && first >= 320 && second >= 240)
            {
                specification.WindowSpec.Width = static_cast<uint32_t>(first);
                specification.WindowSpec.Height = static_cast<uint32_t>(second);
                specification.WindowSpec.ScaleByDisplay = false; // (already screen coordinates)
                specification.WindowSpec.MinWidth = std::min(specification.WindowSpec.MinWidth, first);
                specification.WindowSpec.MinHeight = std::min(specification.WindowSpec.MinHeight, second);
            }
            if (const char* position = args.Value("--window-pos"); position && std::sscanf(position, "%d,%d", &first, &second) == 2)
            {
                specification.WindowSpec.HasPosition = true;
                specification.WindowSpec.PosX = first;
                specification.WindowSpec.PosY = second;
            }
        }
        if (args.IsDedicatedServer())
        {
            specification.Name = "NoxServer";
            specification.Headless = true;
            if (const char* rate = args.Value("--tickrate"))
            {
                const int value = std::atoi(rate);
                if (value > 0 && value <= 1000)
                    specification.TickRate = static_cast<uint32_t>(value);
            }
        }

        auto application = new Application(specification);
        application->PushLayer<RuntimeLayer>();
        return application;
    }
}
