#include "RuntimeLayer.h"
#include "NoxCore/Audio/AudioMixer.h"
#include "NoxCore/Audio/GameMusic.h"
#include "NoxCore/Input/InputSystem.h"
#include "NoxCore/Project/PlayerSettings.h"
#include <stb_image.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <iostream>
#include <sstream>
#include <thread>
#include <unordered_set>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_loadso.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_video.h>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/EngineFolder.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Window.h"
#include "NoxCore/Events/InputEvents.h"
#include <NoxNet/NetClient.h>
#include "NoxCore/Network/NetProject.h"
#include "NoxCore/Network/NetReplication.h"
#include <NoxNet/NetServer.h>
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Font.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Scripting/ScriptEngine.h"
#include "NoxCore/Core/GameControl.h"
#include "NoxCore/UI/GameUIManager.h"
#include "NoxCore/UI/EngineUIAssets.h"

#if NOX_RUNTIME_MCP
#include "McpInputAutomation.h"
#include "McpRuntime.h"
#endif

namespace Nox
{
    namespace
    {
        std::filesystem::path FirstProjectIn(const std::filesystem::path& directory)
        {
            std::error_code error;
            for (const auto& entry : std::filesystem::directory_iterator(directory, error))
            {
                if (entry.is_regular_file(error) && entry.path().extension() == ".nproj")
                    return entry.path();
            }
            return {};
        }

        void Quit()
        {
            SDL_Event event{};
            event.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&event);
        }

        // The network emulation from the command line: a preset (--net-emulation=average), then single values over it
        // (--net-lag=50 --net-jitter=10 --net-loss=2: milliseconds, milliseconds, percent; each direction).
        Net::NetEmulation ParseEmulation(const ApplicationCommandLineArgs& args)
        {
            Net::NetEmulation emulation;
            if (const char* preset = args.Value("--net-emulation"); preset && !Net::NetEmulation::FromPreset(preset, emulation))
                NOX_CORE_WARN("NoxRuntime: unknown --net-emulation '{}' (off, average, bad)", preset);
            if (const char* lag = args.Value("--net-lag"))
                emulation.LagMs = static_cast<float>(std::atof(lag));
            if (const char* jitter = args.Value("--net-jitter"))
                emulation.JitterMs = static_cast<float>(std::atof(jitter));
            if (const char* loss = args.Value("--net-loss"))
                emulation.LossPercent = static_cast<float>(std::atof(loss));
            return emulation;
        }

        // A connection quality (0..1) as a percentage; the transport reports -1 until it has measured it.
        std::string Quality(float quality)
        {
            return quality < 0.0f ? std::string("unknown") : std::format("{:.0f} %", quality * 100.0f);
        }

    }

    RuntimeLayer::RuntimeLayer()
        : Layer("RuntimeLayer")
    {
        m_Renderer = Application::Get().GetRenderer();
        m_Headless = Application::IsHeadless();

        const std::filesystem::path projectFile = FindProjectFile();
        if (projectFile.empty() || !Project::Load(projectFile, true))
        {
            NOX_CORE_ERROR("NoxRuntime: no project to play ({}). Usage: NoxRuntime [--server | --listen | --connect=<address>] [--project=]<project.nproj>",
                           projectFile.empty() ? std::string("none found") : projectFile.generic_string());
            Quit();
            return;
        }
        NOX_CORE_INFO("NoxRuntime: {} '{}'", m_Headless ? "serving" : "playing", projectFile.generic_string());
        m_ProjectName = Project::GetActive()->GetConfig().GetDisplayName();
        // The player's settings (Settings.yaml in the player's folder) over the project's: the window mode and size, v-sync and the
        // quality preset ("Auto": the one this GPU should run, the fallback on smaller RT cards; the project's own renderer settings on
        // top). A dedicated server has none.
        PlayerSettings::Load();
        PlayerSettings::Apply();
        if (m_Renderer)
        {
            // Its Material Shaders (Custom Lit): compiled from the project's files in a development run, the shipped ones in a package.
            m_Renderer->InitializeCustomLitShaders(true); // (built before the first frame: the game starts lit as it should be)
            // Initialize NoxUI runtime renderer & media backends (SVG/Lottie/FFmpeg) for in-game HUDs & World-Space 3D UI.
            RegisterEngineUIAssets(); // Inter + Lucide icons, as in the editor (EngineUIAssets.h)
            m_Renderer->InitNoxUI(nullptr);
        }
        AudioMixer::LoadProjectMixer(false); // its buses, effects and snapshots

        // (The window mode: PlayerSettings::Apply above -- the player's, else the project's; "--windowed" on the command line keeps a
        // window for testing, --window-size / --window-pos made it there in Main.cpp.)
        if (!m_Headless)
            SetWindowIcon();

        if (m_Renderer)
            m_Renderer->programLayersStart(); // (a window closed from here on ends the game with its scripts' OnDestroy)
        // The RuntimeAssetManager (Project::Load(path, true)): the cooked assets as they are, nothing on disk is ever written.
        if (!ScriptEngine::Initialize(SDL_GetBasePath()))
        {
            NOX_CORE_ERROR("NoxRuntime: failed to initialize the .NET scripting backend (scripts will not run)");
            const char* base = SDL_GetBasePath();
            const std::filesystem::path exeDir = base ? std::filesystem::path(base) : std::filesystem::current_path();
            if (!m_Headless && IsPackagedGameFolder(exeDir))
            {
                // Only warn the player when this packaged game actually ships project script assemblies.
                std::error_code ec;
                bool hasProjectScripts = false;
                const std::filesystem::path scriptsDir = exeDir / "Scripts";
                for (const auto& entry : std::filesystem::directory_iterator(scriptsDir, ec))
                {
                    if (entry.is_directory(ec) && entry.path().filename() != "Core")
                    {
                        hasProjectScripts = true;
                        break;
                    }
                }
                if (hasProjectScripts)
                {
                    SDL_Window* win = Application::Get().getWindow() ? Application::Get().getWindow()->getHandle() : nullptr;
                    SDL_ShowSimpleMessageBox(
                        SDL_MESSAGEBOX_WARNING,
                        m_ProjectName.empty() ? "Missing .NET Runtime" : m_ProjectName.c_str(),
                        "The .NET 10 Runtime was not found on this PC, so game scripts cannot run.\n\n"
                        "Please install the .NET 10 Desktop Runtime from:\nhttps://dotnet.microsoft.com/download/dotnet/10.0",
                        win);
                }
            }
        }

        // --scene=Scenes/NetDemo.nox: another scene than the project's start scene (by its path under the asset directory).
        AssetHandle startScene = Project::GetActive()->GetConfig().StartScene;
        if (const char* scenePath = Application::Get().GetSpecification().CommandLineArgs.Value("--scene"))
        {
            const AssetHandle chosen = AssetManager::ResolvePath(std::filesystem::path(scenePath), AssetType::Scene);
            if (chosen != 0)
                startScene = chosen;
            else
                NOX_CORE_ERROR("NoxRuntime: --scene '{}' is not a scene under the asset directory; playing the start scene", scenePath);
        }
        if (startScene == 0)
        {
            NOX_CORE_ERROR("NoxRuntime: the project has no start scene (ProjectConfig StartScene)");
            Quit();
            return;
        }
        m_StartSceneHandle = startScene;
        DetermineNetRole();
        StartNetworking(); // (a server's replication exists before its scene's scripts start)
        if (m_Renderer)
            m_Renderer->showStartupStep("Loading the game", "The start scene and its scripts.");
        StartScene(startScene);

        if (m_Headless)
        {
            // The console: lines typed into the server's terminal, handed to the main loop (UpdateServerConsole). The thread blocks
            // in the read; it is detached and ends with the process.
            m_Console = std::make_shared<ConsoleInput>();
            std::thread([console = m_Console]()
            {
                std::string line;
                while (std::getline(std::cin, line))
                {
                    std::lock_guard lock(console->Mutex);
                    console->Lines.push_back(line);
                }
            }).detach();
            NOX_CORE_INFO("Server console: the engine console's commands -- status, clients, kick <id> [reason], net.Emulation (netemu), "
                          "net.LagCompensation (lagcomp), net.DebugTrace (netdebug), quit (or Ctrl+C); 'help' lists every command");
        }
        Net::RegisterConsoleVariables(); // (also without a session: set before one starts)
        RegisterConsoleCommands();
        // --exec="cmd; cmd": console commands once the game is up (Unreal's -ExecCmds), e.g. --exec="net.DebugTrace 1".
        if (const char* exec = Application::Get().GetSpecification().CommandLineArgs.Value("--exec"))
            Console::Get().Execute(exec);
        StartMcp();
    }

    void RuntimeLayer::StartMcp()
    {
        const ApplicationCommandLineArgs& args = Application::Get().GetSpecification().CommandLineArgs;
#if NOX_RUNTIME_MCP
        // What the shared game tools may ask of the runtime (McpHost.h); the editor's Play passes --mcp to the players it starts.
        Mcp::HostContext context;
        context.ActiveScene = [this]() { return m_Scene; };
        context.Mode = []() { return std::string("play"); };
        context.PlayRunning = [this]() { return m_Scene != nullptr; };
        context.HasLocalPlayer = !m_Headless; // (a dedicated server: no inject_input, and no screenshot without a renderer)
        if (m_Renderer)
            context.CaptureViewport = [this](std::function<void(std::vector<uint8_t>, uint32_t, uint32_t, bool)> done)
            {
                // The game's view: the scene image the window shows (before the 2D overlay and the stats text).
                Ref<Texture2D> image = m_Renderer ? m_Renderer->GetSceneResourceRef() : nullptr;
                if (!image)
                {
                    done({}, 0, 0, false);
                    return;
                }
                const bool bgra = m_Renderer->IsSurfaceFormatBGRA();
                m_Renderer->ReadbackTexture(std::move(image), [done, bgra](std::vector<uint8_t> pixels, uint32_t width, uint32_t height)
                {
                    done(std::move(pixels), width, height, bgra);
                });
            };
        context.Pause = [this](bool paused, int stepFrames, std::string& error)
        {
            // Only a game on its own: a server's clients and a client's server keep running (pausing one side would only break the
            // session).
            if (m_NetRole != NetRole::Standalone)
            {
                error = "a networked game cannot be paused (its server or clients keep running); pause works in a standalone game";
                return false;
            }
            if (!m_Scene)
            {
                error = "no scene is running";
                return false;
            }
            m_Scene->SetPaused(paused);
            if (paused && stepFrames > 0)
                m_Scene->Step(stepFrames);
            return true;
        };
        context.Paused = [this]() { return m_Scene && m_Scene->IsPaused(); };
        auto status = [this]()
        {
            Mcp::McpRuntime::Status status;
            status.Role = m_NetRole == NetRole::DedicatedServer ? "dedicated server"
                        : m_NetRole == NetRole::ListenServer   ? "listen server"
                        : m_NetRole == NetRole::Client         ? "client"
                                                               : "standalone";
            status.Session = m_Session ? m_Session->Describe() : std::string();
            auto assets = Project::GetActive() ? Project::GetActive()->GetEditorAssetManager() : nullptr;
            if (assets && m_SceneHandle != 0 && assets->IsAssetHandleValid(m_SceneHandle))
                status.ScenePath = assets->GetMetadata(m_SceneHandle).FilePath.generic_string();
            if (const char* name = Application::Get().GetSpecification().CommandLineArgs.Value("--name"))
                status.PlayerName = name;
            status.FramesPerSecond = m_FramesPerSecond;
            return status;
        };
        m_Mcp = Mcp::McpRuntime::FromCommandLine(args, std::move(context), std::move(status), []() { Quit(); });
#else
        if (args.HasSwitch("--mcp"))
            NOX_CORE_WARN("NoxRuntime: --mcp -- this build has no MCP server (shipping builds and NOX_WITH_MCP=OFF leave it out)");
#endif
    }

    void RuntimeLayer::RegisterConsoleCommands()
    {
        Console& console = Console::Get();
        m_ConsoleCommands.push_back(console.RegisterCommand({ "quit", "quit", "Ends the game (a server tells its clients)", ConsoleAccess::Execute,
            [](const std::vector<std::string>&, ConsoleOutput& output)
            {
                output.Info("Quitting");
                Quit();
            } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "exit", "exit", "Same as quit", ConsoleAccess::Execute,
            [](const std::vector<std::string>&, ConsoleOutput&) { Quit(); } }));
#if NOX_RUNTIME_MCP
        // input.mouse, input.click, input.key ... (--exec "input.wait 2; input.key W 1"); they start once the scene runs.
        if (!m_Headless)
            for (Console::Registration& command : Mcp::RegisterInputCommands([]() { return true; }, [this]()
                 { return m_Scene ? glm::vec2(m_Scene->GetViewportSize()) : glm::vec2(0.0f); }))
                m_ConsoleCommands.push_back(std::move(command));
#endif
        if (m_NetRole != NetRole::DedicatedServer && m_NetRole != NetRole::ListenServer)
            return;
        m_ConsoleCommands.push_back(console.RegisterCommand({ "status", "status", "The server's tick rate, load, entities, clients and bandwidth",
            ConsoleAccess::Read, [this](const std::vector<std::string>&, ConsoleOutput& output)
            {
                const std::string line = ServerStatusLine();
                output.Info(line.empty() ? std::string("Server status: no scene running") : line);
            } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "clients", "clients", "The joined clients: id, name, address, ping",
            ConsoleAccess::Read, [this](const std::vector<std::string>&, ConsoleOutput& output)
            {
                const std::vector<std::string> lines = ClientLines();
                if (lines.empty())
                    output.Info("Server: not running");
                for (const std::string& line : lines)
                    output.Info(line);
            } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "kick", "kick <client id> [reason]", "Disconnects a client", ConsoleAccess::Execute,
            [this](const std::vector<std::string>& arguments, ConsoleOutput& output)
            {
                if (arguments.empty() || !Server())
                {
                    output.Error("kick <client id> [reason]");
                    return;
                }
                const Net::ClientId client = static_cast<Net::ClientId>(std::strtoul(arguments[0].c_str(), nullptr, 10));
                std::string reason;
                for (size_t index = 1; index < arguments.size(); ++index)
                    reason += (index > 1 ? " " : "") + arguments[index];
                if (!Server()->Kick(client, reason.empty() ? "kicked by the server" : reason))
                    output.Error(std::format("No client {} (see 'clients')", arguments[0]));
            } }));
        // The server console's old names, kept: they run the engine's commands.
        m_ConsoleCommands.push_back(console.RegisterAlias("netemu", "net.Emulation", "netemu off|average|bad|<lag> <jitter> <loss>"));
        m_ConsoleCommands.push_back(console.RegisterAlias("lagcomp", "net.LagCompensation", "lagcomp on|off"));
        m_ConsoleCommands.push_back(console.RegisterAlias("netdebug", "net.DebugTrace", "netdebug on|off"));
    }

    RuntimeLayer::~RuntimeLayer()
    {
        NOX_CORE_INFO("RuntimeLayer Shutdown");

#if NOX_RUNTIME_MCP
        // The MCP server first: its tools refer to the scene and the session.
        m_Mcp.reset();
#endif

        // The sessions first: the clients hear "server shut down" / the server hears "left", while the game still exists.
        m_Session.reset();

        if (m_Scene)
            m_Scene->OnRuntimeStop();
        m_Scene = nullptr;
        InputSystem::EndPlay();
        GameMusic::EndPlay();
        ScriptEngine::Shutdown();

        Font::ReleaseDefault(); // the stats overlay's font, before the renderer goes (same as the editor)

        if (Project::GetActive() && Project::GetActive()->GetEditorAssetManager())
            Project::GetActive()->GetEditorAssetManager()->Shutdown();
    }

    void RuntimeLayer::OnUpdate(Timestep ts)
    {
        // The MCP server's calls (--mcp) run first, between frames, like the editor's: what they change is in this frame.
        if (static_cast<float>(ts) > 0.0f)
            m_FramesPerSecond = m_FramesPerSecond <= 0.0f ? 1.0f / static_cast<float>(ts)
                                                          : m_FramesPerSecond + (1.0f / static_cast<float>(ts) - m_FramesPerSecond) * 0.05f;
#if NOX_RUNTIME_MCP
        if (m_Mcp)
        {
            NOX_PROFILE_SCOPE("MCP Calls"); // (a tool's work, not the game's)
            m_Mcp->Update();
        }
#endif
        // Receive first (Unreal's TickDispatch): joins, leaves and the game's messages land before the simulation; a client that
        // joined switches to the server's scene here.
        UpdateNetworking(static_cast<float>(ts));
        if (!m_Scene || !Project::GetActive())
            return;

        // Same unused-asset sweep as the editor: a script destroying entities can leave meshes and textures unreferenced.
        auto assetManager = Project::GetActive()->GetEditorAssetManager();
        if (m_Scene->ConsumeAssetReferencesChanged() || assetManager->ConsumeLoadsSettledAfterSweep())
            m_UnloadUnusedAssetsRequested = true;
        // At most once a second (the editor's rule): a streamed world asks for it with nearly every cell and every load.
        if (m_UnloadUnusedAssetsRequested && std::chrono::steady_clock::now() - m_LastUnloadSweep >= std::chrono::seconds(1))
        {
            NOX_PROFILE_SCOPE("Unload Unused Assets");
            m_UnloadUnusedAssetsRequested = false;
            m_LastUnloadSweep = std::chrono::steady_clock::now();
            UnloadUnusedAssets();
        }

        if (m_Renderer)
        {
            // The window is the viewport: the renderer's output is the swapchain, the scene's cameras take its aspect.
            const nri::Extent2D outputSize = m_Renderer->getOutputSize();
            if (outputSize.width > 0 && outputSize.height > 0)
            {
                m_Renderer->onViewportSizeChange(outputSize); // no-op while the size is unchanged
                m_Scene->OnViewportResize(outputSize.width, outputSize.height);
            }
            m_Scene->SetRenderer(m_Renderer);
            m_Scene->SetRenderer2D(m_Renderer->getRenderer2D());
            // Where the cursor is over the game's view (C# Input.MousePosition): the window is the view.
            if (SDL_Window* window = Application::Get().getWindow() ? Application::Get().getWindow()->getHandle() : nullptr)
            {
                float mouseX = 0.0f, mouseY = 0.0f;
                int width = 0, height = 0;
                SDL_GetMouseState(&mouseX, &mouseY);
                SDL_GetWindowSize(window, &width, &height);
                if (width > 0 && height > 0)
                {
                    const glm::vec2 normalized(mouseX / static_cast<float>(width), mouseY / static_cast<float>(height));
                    const bool inside = normalized.x >= 0.0f && normalized.y >= 0.0f && normalized.x <= 1.0f && normalized.y <= 1.0f &&
                                        (SDL_GetMouseFocus() == window);
                    if (!Input::IsRelativeMouseMode()) // (locked: it stays where it was locked)
                        Input::SetGameCursor(normalized, inside);
                }
                if (Input::IsGameCursorVisible() != SDL_CursorVisible()) // (C# Input.CursorVisible)
                {
                    if (Input::IsGameCursorVisible())
                        SDL_ShowCursor();
                    else
                        SDL_HideCursor();
                }
            }
        }
        {
            NOX_PROFILE_SCOPE("Scene Update");
#if NOX_RUNTIME_MCP
            Mcp::InputAutomation::Get().Update(!m_Headless); // (inject_input and the console's input.* commands)
#endif
            m_Scene->OnUpdateRuntime(ts);
            if (GameControl::TakeQuitRequest()) // (Game.Quit in a script)
                Quit();
        }

        {
            NOX_PROFILE_SCOPE("Asset Manager Update");
            assetManager->Update(); // publishes the background loads that finished
        }

        // The server's snapshots of this frame's results; the client's state that waited for scripts.
        if (m_Session)
            m_Session->AfterScene(static_cast<float>(ts));
        if (m_Headless)
            UpdateServerConsole(static_cast<float>(ts));
        // Send last (TickFlush): what this frame queued leaves now, not a few ms later.
        FlushNetworking();
    }

    void RuntimeLayer::UpdateServerConsole(float ts)
    {
        // The previous frame's work (this one is still running): the server's load, not the tick interval it sleeps out.
        const double work = Application::Get().GetLastFrameWorkTime();
        ++m_FramesSinceStatus;
        m_WorkSinceStatus += work;
        m_WorstWorkSinceStatus = std::max(m_WorstWorkSinceStatus, work);
        m_StatusTimer += ts;
        if (m_StatusTimer >= 10.0f)
            if (const std::string line = ServerStatusLine(); !line.empty())
                NOX_CORE_INFO("{}", line);

        std::deque<std::string> lines;
        if (m_Console)
        {
            std::lock_guard lock(m_Console->Mutex);
            lines.swap(m_Console->Lines);
        }
        for (const std::string& line : lines)
            RunConsoleCommand(line);
    }

    void RuntimeLayer::RunConsoleCommand(const std::string& line)
    {
        // The engine console (its commands log what they print).
        Console::Get().Execute(line);
    }

    std::vector<std::string> RuntimeLayer::ClientLines() const
    {
        std::vector<std::string> lines;
        if (!Server())
            return lines;
        const auto& clients = Server()->GetClients();
        lines.push_back(std::format("Server: {}/{} clients", clients.size(), Server()->GetConfig().MaxClients));
        const double now = Net::NetNow();
        const std::vector<Net::NetReplication::ClientNetStats> replication =
            Replication() ? Replication()->GetClientStats() : std::vector<Net::NetReplication::ClientNetStats>{};
        for (const Net::NetClientInfo& client : clients)
        {
            const Net::ConnectionStats stats = Server()->GetStats(client.Id);
            auto relevancy = std::find_if(replication.begin(), replication.end(), [&](const auto& r) { return r.Client == client.Id; });
            lines.push_back(std::format("  {} '{}' {}  ping {} ms, quality {} / {}, out {:.1f} KB/s, in {:.1f} KB/s, joined {:.0f} s ago", client.Id,
                                        client.Name, client.Address, stats.PingMs, Quality(stats.QualityLocal), Quality(stats.QualityRemote),
                                        stats.OutBytesPerSecond / 1024.0f, stats.InBytesPerSecond / 1024.0f, now - client.JoinedAt));
            if (relevancy != replication.end() && Replication())
                lines.push_back(std::format("      relevant: {} of {} replicated entities, snapshots {:.1f} KB/s of {:.0f}, {} changes waited (last "
                                            "second), {} streamed levels loaded", relevancy->Relevant, Replication()->GetReplicatedCount(),
                                            relevancy->BytesPerSecond / 1024.0f, Replication()->GetClientRate() / 1024.0f, relevancy->Deferred,
                                            relevancy->Levels));
        }
        return lines;
    }

    std::string RuntimeLayer::ServerStatusLine()
    {
        if (!m_Scene)
            return {};
        const uint64_t tick = m_Scene->GetTick();
        const float seconds = std::max(m_StatusTimer, 1e-3f);
        size_t entities = 0;
        for ([[maybe_unused]] auto entity : m_Scene->GetAllEntitiesWith<IDComponent>())
            ++entities;
        // Work per update against the tick's budget (16.7 ms at 60 Hz): the average is the server's load, the worst its spikes
        // (an update longer than the budget makes the next ones catch up with several ticks).
        const double budget = 1.0 / static_cast<double>(Application::Get().GetTickRate());
        const double averageWork = m_FramesSinceStatus > 0 ? m_WorkSinceStatus / m_FramesSinceStatus : 0.0;
        std::string line = std::format("Server status: tick {} ({:.1f} ticks/s), {:.1f} updates/s, work {:.2f} ms average ({:.0f} % of the "
                                       "{:.1f} ms tick), {:.2f} ms worst, {} entities, {}/{} clients, snapshots {:.1f} KB/s",
                      tick, static_cast<double>(tick - m_TickAtStatus) / seconds, static_cast<double>(m_FramesSinceStatus) / seconds,
                      averageWork * 1000.0, averageWork / budget * 100.0, budget * 1000.0, m_WorstWorkSinceStatus * 1000.0, entities,
                      Server() ? Server()->GetClients().size() : 0, Server() ? Server()->GetConfig().MaxClients : 0,
                      Replication() ? static_cast<double>(Replication()->GetLastSnapshotBytes()) * Replication()->GetSnapshotRate() / 1024.0 : 0.0);
        m_TickAtStatus = tick;
        m_StatusTimer = 0.0f;
        m_FramesSinceStatus = 0;
        m_WorkSinceStatus = 0.0;
        m_WorstWorkSinceStatus = 0.0;
        return line;
    }

    void RuntimeLayer::OnEvent(Event& event)
    {
        auto computeCameraRay = [this](float px, float py, glm::dvec3& outOrigin, glm::vec3& outDir) -> bool
        {
            if (!m_Scene || !m_Renderer)
                return false;
            const nri::Extent2D extent = m_Renderer->getOutputSize();
            if (extent.width == 0 || extent.height == 0)
                return false;
            return m_Scene->ScreenPointToRay({ px / static_cast<float>(extent.width), py / static_cast<float>(extent.height) }, outOrigin, outDir);
        };

        EventDispatcher dispatcher(event);

        // Route pointer, scroll, keyboard & text events to in-game NoxUI (Screen-Space HUD + World-Space 3D raycast).
        if (m_Scene && !m_Headless)
        {
            GameUIManager& gameUI = m_Scene->GetGameUI();
            // (a held mouse -- Input.CursorLocked -- has no cursor: it neither moves over nor presses the game's UI)
            dispatcher.Dispatch<MouseMovedEvent>([&](MouseMovedEvent& e)
            {
                if (Input::IsRelativeMouseMode())
                    return false;
                m_LastMouseX = static_cast<float>(e.GetX());
                m_LastMouseY = static_cast<float>(e.GetY());
                glm::dvec3 ro{};
                glm::vec3 rd{};
                const bool hasRay = computeCameraRay(m_LastMouseX, m_LastMouseY, ro, rd);
                return gameUI.DispatchPointerMove(m_LastMouseX, m_LastMouseY, hasRay ? &ro : nullptr, hasRay ? &rd : nullptr);
            });
            dispatcher.Dispatch<MouseButtonPressedEvent>([&](MouseButtonPressedEvent& e)
            {
                if (Input::IsRelativeMouseMode())
                    return false;
                glm::dvec3 ro{};
                glm::vec3 rd{};
                const bool hasRay = computeCameraRay(m_LastMouseX, m_LastMouseY, ro, rd);
                return gameUI.DispatchPointerDown(m_LastMouseX, m_LastMouseY, e.GetMouseButton(), hasRay ? &ro : nullptr, hasRay ? &rd : nullptr);
            });
            dispatcher.Dispatch<MouseButtonReleasedEvent>([&](MouseButtonReleasedEvent& e)
            {
                glm::dvec3 ro{};
                glm::vec3 rd{};
                const bool hasRay = computeCameraRay(m_LastMouseX, m_LastMouseY, ro, rd);
                return gameUI.DispatchPointerUp(m_LastMouseX, m_LastMouseY, e.GetMouseButton(), hasRay ? &ro : nullptr, hasRay ? &rd : nullptr);
            });
            dispatcher.Dispatch<MouseScrolledEvent>([&](MouseScrolledEvent& e)
            {
                if (Input::IsRelativeMouseMode())
                    return false;
                glm::dvec3 ro{};
                glm::vec3 rd{};
                const bool hasRay = computeCameraRay(m_LastMouseX, m_LastMouseY, ro, rd);
                return gameUI.DispatchScroll(m_LastMouseX, m_LastMouseY, static_cast<float>(e.GetXOffset()), static_cast<float>(e.GetYOffset()),
                                             hasRay ? &ro : nullptr, hasRay ? &rd : nullptr);
            });
            dispatcher.Dispatch<TextInputEvent>([&](TextInputEvent& e)
            {
                return gameUI.DispatchTextInput(e.GetText());
            });
        }

        // Alt+Enter: windowed <-> full screen. Esc: quit.
        dispatcher.Dispatch<KeyPressedEvent>([this](KeyPressedEvent& pressed)
        {
            if (m_Scene && !m_Headless && m_Scene->GetGameUI().WantsCaptureKeyboard())
            {
                // Let focused text inputs consume keys before Esc/shortcuts
                if (m_Scene->GetGameUI().DispatchKeyDown(static_cast<NoxUI::UIKey>(pressed.GetKeyCode()), pressed.GetModifiers(), pressed.IsRepeat()))
                    return true;
            }
            if (pressed.GetKey() == Key::Return && (pressed.GetModifiers() & SDL_KMOD_ALT) != 0 && !pressed.IsRepeat())
            {
                Application::Get().getWindow()->ToggleFullscreen();
                return true;
            }
            if (pressed.GetKey() == Key::Escape && !pressed.IsRepeat() && GameControl::QuitsOnEscape())
            {
                Quit();
                return true;
            }
            return false;
        });
    }

    std::filesystem::path RuntimeLayer::FindProjectFile() const
    {
        return FindRuntimeProjectFile(Application::Get().GetSpecification().CommandLineArgs);
    }

    void RuntimeLayer::SetWindowIcon()
    {
        const ProjectConfig& config = Project::GetActive()->GetConfig();
        const auto window = Application::Get().getWindow();
        if (config.Icon.empty() || !window || !window->getHandle())
            return;
        const std::filesystem::path file = Project::GetProjectDirectory() / config.Icon;
        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load(file.string().c_str(), &width, &height, &channels, 4);
        if (!pixels)
        {
            NOX_CORE_WARN("NoxRuntime: the project's icon {} could not be read ({})", file.generic_string(), stbi_failure_reason());
            return;
        }
        if (SDL_Surface* surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, pixels, width * 4))
        {
            SDL_SetWindowIcon(window->getHandle(), surface); // (SDL copies the pixels)
            SDL_DestroySurface(surface);
        }
        stbi_image_free(pixels);
    }

    std::filesystem::path FindRuntimeProjectFile(const ApplicationCommandLineArgs& args)
    {
        if (args.ProjectFile())
            return args.ProjectPath(); // (a relative path is relative to where the game was started)

        // A packaged game keeps its project in Game/ next to the executable (File > Package Game in the editor).
        // The folder the game was started in first (the working directory is the engine folder by now: EngineFolder.h).
        const std::filesystem::path launchDirectory = args.LaunchDirectory;
        const std::filesystem::path workingDirectory = std::filesystem::current_path();
        const std::filesystem::path executableDirectory(SDL_GetBasePath());
        for (const std::filesystem::path& directory : { launchDirectory, workingDirectory, executableDirectory, executableDirectory / "Game", workingDirectory / ".." / "Facerun" })
        {
            const std::filesystem::path project = FirstProjectIn(directory);
            if (!project.empty())
                return project;
        }
        return {};
    }

    void RuntimeLayer::StartScene(AssetHandle sceneHandle)
    {
        // A copy, like the editor's Play: the scene asset itself stays as it was loaded.
        Ref<Scene> sceneAsset = AssetManager::GetAsset<Scene>(sceneHandle);
        if (!sceneAsset)
        {
            NOX_CORE_ERROR("NoxRuntime: the start scene {} could not be loaded", static_cast<uint64_t>(sceneHandle));
            Quit();
            return;
        }

        if (m_Scene)
            m_Scene->OnRuntimeStop(); // (a client changing scenes: the one it played ends first)
        m_Scene = Scene::Copy(sceneAsset);
        m_SceneHandle = sceneHandle;
        // Its part in the game, before it starts (physics makes a client's replicated entities proxies).
        if (m_NetRole == NetRole::DedicatedServer || m_NetRole == NetRole::ListenServer)
            m_Scene->SetNetMode(Scene::NetMode::Server);
        else if (m_NetRole == NetRole::Client && Replication())
            m_Scene->SetNetMode(Scene::NetMode::Client);
        if (m_Renderer)
        {
            m_Scene->SetRenderer(m_Renderer);
            m_Scene->SetRenderer2D(m_Renderer->getRenderer2D());
            const nri::Extent2D outputSize = m_Renderer->getOutputSize();
            m_Scene->OnViewportResize(outputSize.width, outputSize.height);
        }
        if (Replication())
            Replication()->SetScene(m_Scene.get());
        m_Scene->OnRuntimeStart();
        if (m_Renderer)
            m_Renderer->RequestSettingsLog("NoxRuntime"); // (to compare with the editor's Play line)
        m_UnloadUnusedAssetsRequested = true;
#if NOX_PROFILE_STATS
        Profiler::Get().ResetStats();
#endif
    }

    void RuntimeLayer::UnloadUnusedAssets()
    {
        std::unordered_set<AssetHandle> referencedAssets;
        m_Scene->CollectAssetReferences(referencedAssets);
        if (m_Renderer)
            m_Renderer->CollectAssetReferences(referencedAssets); // a voxel world's block textures (also while loading)
        Project::GetActive()->GetEditorAssetManager()->UnloadUnusedAssets(referencedAssets);
    }

    void RuntimeLayer::DetermineNetRole()
    {
        const ApplicationCommandLineArgs& args = Application::Get().GetSpecification().CommandLineArgs;
        const char* connect = args.Value("--connect");
        if (m_Headless)
            m_NetRole = NetRole::DedicatedServer;
        else if (connect)
            m_NetRole = NetRole::Client;
        else if (args.HasSwitch("--listen"))
            m_NetRole = NetRole::ListenServer;
        if (connect && m_NetRole != NetRole::Client)
            NOX_CORE_WARN("NoxRuntime: --connect is ignored by a server");
    }

    void RuntimeLayer::StartNetworking()
    {
        const ApplicationCommandLineArgs& args = Application::Get().GetSpecification().CommandLineArgs;
        if (m_NetRole == NetRole::Standalone)
        {
            NOX_CORE_INFO("NoxRuntime: standalone (no networking: --server, --listen or --connect <address> make a server or a client)");
            return;
        }
#ifdef _WIN32
        {
            const char* base = SDL_GetBasePath();
            const std::filesystem::path exeDir = base ? std::filesystem::path(base) : std::filesystem::current_path();
            bool hasGns = std::filesystem::exists(exeDir / "GameNetworkingSockets.dll");
            if (!hasGns)
            {
                if (SDL_SharedObject* handle = SDL_LoadObject("GameNetworkingSockets.dll"))
                {
                    SDL_UnloadObject(handle);
                    hasGns = true;
                }
            }
            if (!hasGns)
            {
                NOX_CORE_ERROR("NoxRuntime: networking is not included in this packaged build (GameNetworkingSockets.dll is missing); "
                               "repackage with Include Networking enabled");
                if (m_NetRole == NetRole::DedicatedServer)
                    Quit();
                return;
            }
        }
#endif
        NOX_CORE_INFO("NoxRuntime: {}", m_NetRole == NetRole::DedicatedServer ? "dedicated server"
                                        : m_NetRole == NetRole::ListenServer  ? "listen server"
                                                                              : "client");

        Net::NetSessionConfig config;
        config.Role = m_NetRole == NetRole::DedicatedServer ? Net::SessionRole::DedicatedServer
                    : m_NetRole == NetRole::ListenServer   ? Net::SessionRole::ListenServer
                                                           : Net::SessionRole::Client;
        config.Emulation = ParseEmulation(args);
        if (const char* value = args.Value("--port"))
        {
            const long number = std::strtol(value, nullptr, 10);
            if (number > 0 && number <= 65535)
                config.Port = static_cast<uint16_t>(number);
            else
                NOX_CORE_WARN("NoxRuntime: --port={} is not a port; using {}", value, config.Port);
        }
        if (const char* connect = args.Value("--connect"))
            config.Address = connect;
        if (const char* name = args.Value("--name"))
            config.PlayerName = name;
        if (const char* serverName = args.Value("--server-name"))
            config.ServerName = serverName;
        if (const char* maxClients = args.Value("--max-clients"))
            config.MaxClients = static_cast<uint32_t>((std::max)(1l, std::strtol(maxClients, nullptr, 10)));
        if (const char* rate = args.Value("--net-rate"))
            config.SnapshotRate = static_cast<float>(std::atof(rate));
        if (const char* rate = args.Value("--net-client-rate"))
            config.ClientRate = static_cast<float>(std::atof(rate));
        // --connect-retry=<seconds>: keep trying while the server is still starting (the editor's multiplayer Play launches both).
        if (const char* retry = args.Value("--connect-retry"))
            config.ConnectRetrySeconds = std::max(std::atof(retry), 0.0);
        // --net-debug: the network debug trace in the log (NetReplication::SetDebugTrace; the server console's `netdebug on|off`).
        config.DebugTrace = args.HasSwitch("--net-debug");

        m_Session = std::make_unique<Net::NetSession>(std::move(config));
        m_Session->FillWelcome = [this](Net::NetWelcome& welcome)
        {
            welcome.ServerTick = m_Scene ? m_Scene->GetTick() : 0;
            welcome.TickRate = static_cast<uint16_t>(Scene::TickRate);
            welcome.SceneHandle = static_cast<uint64_t>(m_SceneHandle);
        };
        m_Session->OnJoined = [this](AssetHandle scene) { return OnJoinedServer(scene); };
        m_Session->OnLeft = [this](Net::DisconnectReason reason, const std::string& text, bool wasJoined) { OnLeftServer(reason, text, wasJoined); };
        if (!m_Session->Start())
        {
            if (m_Session->IsServer())
            {
                NOX_CORE_ERROR("NoxRuntime: the server cannot accept clients (port {}); choose another one with --port=<number>",
                               m_Session->GetConfig().Port);
                m_Session.reset();
                if (m_NetRole == NetRole::DedicatedServer)
                    Quit(); // a dedicated server without its port has nothing to do
            }
            // (A client that cannot even start connecting -- a bad address -- stays on its start scene, saying why.)
        }
        UpdateWindowTitle();
    }

    void RuntimeLayer::UpdateNetworking(float ts)
    {
        if (m_Session)
            m_Session->Receive(ts);
        // The title once a second (the ping changes).
        m_TitleTimer += ts;
        if (m_TitleTimer >= 1.0f)
        {
            m_TitleTimer = 0.0f;
            UpdateWindowTitle();
        }
    }

    void RuntimeLayer::FlushNetworking()
    {
        if (m_Session)
            m_Session->Send();
    }

    bool RuntimeLayer::OnJoinedServer(AssetHandle scene)
    {
        // The server's scene (Unreal's travel to the server's map on join): a fresh copy, even when it is the one already playing,
        // so the client starts from the level as it was saved, like the server did. (The session's replication exists already.)
        if (!AssetManager::IsAssetHandleValid(scene))
            return false;
        StartScene(scene);
        UpdateWindowTitle();
        return true;
    }

    void RuntimeLayer::OnLeftServer(Net::DisconnectReason reason, const std::string& text, bool wasJoined)
    {
        // Back to the start scene (Unreal returns to the default map), standalone; nothing changes when the client never joined.
        if (wasJoined && m_StartSceneHandle != 0)
            StartScene(m_StartSceneHandle);
        UpdateWindowTitle();
    }

    void RuntimeLayer::UpdateWindowTitle()
    {
        if (m_Headless || m_NetRole == NetRole::Standalone)
            return;
        const std::string state = m_Session ? m_Session->Describe() : std::string("server not running (see the log)");
        if (const auto window = Application::Get().getWindow())
            SDL_SetWindowTitle(window->getHandle(), std::format("{} - {}", m_ProjectName, state).c_str());
    }
}
