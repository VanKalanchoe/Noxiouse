#include "Application.h"
#include "NoxCore/Utils/Utils.h"

#define SDL_MAIN_USE_CALLBACKS 1  /* use the callbacks instead of main() */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <ranges>
#include <string_view>


#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Profiling/StatsOverlayLayer.h"
#include "NoxCore/Console/Console.h"
#include "NoxCore/Core/EngineFolder.h"
#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/SplashWindow.h"
#include "NoxCore/Input/InputSystem.h"
#include "NoxCore/Events/InputEvents.h"
#include "NoxCore/Events/WindowEvents.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/UI/Core/UILayer.h"
#include <NoxTasks/NoxTasks.h>
#include <NoxNet/NetLog.h>
#include <NoxUI/Backends/noxui_impl_sdl3.h>
#include "NoxCore/Animation/AnimationGraphNodes.h"
#include "NoxCore/Audio/AudioEngine.h"
#include "NoxCore/Audio/AudioGraph.h"
#include "NoxCore/Renderer/MaterialGraph.h"
#include "NoxCore/Audio/AudioMixer.h"
#include <NoxUI/Core/UIViewportManager.h>

#ifdef _WIN32
// Last: its macros (near, far, min, max...) must not reach the engine's headers.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif
#include <cctype>
#include <string>

namespace Nox
{
    static Application* s_Application = nullptr;

    Application::Application(ApplicationSpecification specification) : m_Specification(std::move(specification))
    {
        NOX_CORE_INFO("Application Start");

        s_Application = this;

        // The splash first (SplashWindow): the window the start shows until the main window can draw its start-up screen.
        if (!m_Specification.Headless && !m_Specification.CommandLineArgs.HasSwitch("--nosplash"))
        {
            m_Splash = std::make_unique<SplashWindow>("Starting " + (m_Specification.Name.empty() ? std::string("Nox") : m_Specification.Name),
                                                      "Tasks and audio");
            if (!m_Splash->IsShown())
                m_Splash.reset();
        }

        NoxTasks::SetLogCallback([](NoxTasks::LogLevel level, std::string_view message)
        {
            switch (level)
            {
            case NoxTasks::LogLevel::Info:  NOX_CORE_INFO("{}", message); break;
            case NoxTasks::LogLevel::Warn:  NOX_CORE_WARN("{}", message); break;
            case NoxTasks::LogLevel::Error: NOX_CORE_ERROR("{}", message); break;
            }
        });
#if NOX_PROFILING_ENABLED
        auto getTaskScopeId = [](std::string_view taskName) -> uint32_t
        {
            thread_local std::unordered_map<std::string, uint32_t> t_ScopeIds;
            const std::string name = taskName.empty() ? std::string("Unnamed Task") : std::string(taskName);
            if (auto found = t_ScopeIds.find(name); found != t_ScopeIds.end())
                return found->second;
            const uint32_t scopeId = Profiler::Get().RegisterNamedScope(name);
            t_ScopeIds.emplace(name, scopeId);
            return scopeId;
        };
        NoxTasks::SetProfilerCallbacks({
            .OnWorkerThreadStart = [](const char* threadName)
            {
                Profiler::Get().SetThreadName(threadName);
            },
            .OnTaskBegin = [getTaskScopeId](std::string_view taskName)
            {
                Profiler::Get().BeginCpuScope(getTaskScopeId(taskName));
            },
            .OnTaskEnd = [getTaskScopeId](std::string_view taskName)
            {
                Profiler::Get().EndCpuScope(getTaskScopeId(taskName));
            }
        });
#endif
        m_JobSystem = std::make_unique<NoxTasks::JobSystem>();
        {
            // The hitch log's threshold (HitchMonitor): 0 turns it off.
            TConsoleVariable<float>* hitchMs = Console::Get().RegisterVariable<float>("core.HitchMs",
                "A main-thread frame longer than this many milliseconds is written to the log with where its time went (0: off)", 100.0f, 0.0f, 10000.0f);
            hitchMs->OnChanged([this, hitchMs](ConsoleVariable&) { m_HitchMonitor.SetThresholdMs(hitchMs->Get()); });
        }
        NoxNet::SetLogCallback([](NoxNet::LogLevel level, std::string_view message)
        {
            switch (level)
            {
            case NoxNet::LogLevel::Info:  NOX_CORE_INFO("{}", message); break;
            case NoxNet::LogLevel::Warn:  NOX_CORE_WARN("{}", message); break;
            case NoxNet::LogLevel::Error: NOX_CORE_ERROR("{}", message); break;
            }
        });
        NoxNet::SetParallelForCallback([](uint32_t count, const std::function<void(uint32_t index)>& body)
        {
            NoxTasks::JobSystem::Get().Dispatch("NoxNet", count, 1, body);
        });
        // Its own mixer and stream threads, apart from the JobSystem (docs/Audio_Architecture_Plan_2026.md §8). A headless server opens
        // no output device: the engine runs as on a machine without one (sound off, every call a no-op).
        AudioEngine::Init(!m_Specification.Headless);
        AudioMixer::Init();  // the default buses, until a project's mixer is loaded

        if (!m_Specification.WorkingDirectory.empty())
            std::filesystem::current_path(m_Specification.WorkingDirectory);

        if (m_Specification.WindowSpec.Ttile.empty())
            m_Specification.WindowSpec.Ttile = m_Specification.Name;

        if (m_Specification.Headless)
        {
            // No window and no GPU: only SDL's events (the quit event on Ctrl+C / a console closed) and timers.
            if (!SDL_Init(SDL_INIT_EVENTS))
                NOX_CORE_ERROR("SDL_Init(SDL_INIT_EVENTS) failed: {}", SDL_GetError());
            NOX_CORE_INFO("Headless: no window, renderer or audio device; {} ticks a second", std::max(m_Specification.TickRate, 1u));
            return;
        }

#ifdef _WIN32
        if (m_Specification.CommandLineArgs.WantsD3D12())
            m_Specification.WindowSpec.IsVulkan = false;
#endif
        if (m_Splash)
        {
            m_Specification.WindowSpec.StartHidden = true;
#ifdef __APPLE__
            const char* graphics = "Metal";
#else
            const char* graphics = m_Specification.WindowSpec.IsVulkan ? "Vulkan" : "D3D12";
#endif
            m_Splash->SetDetail(std::string("The graphics device (") + graphics + ")");
        }
        m_Window = std::make_shared<Window>(m_Specification.WindowSpec);
        // Gamepads (Input N4): SDL reports each pad as it is plugged in, and the ones already there, as SDL_EVENT_GAMEPAD_ADDED.
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
            NOX_CORE_WARN("Input: SDL's gamepad support did not start ({}): no gamepads", SDL_GetError());

        // The renderer shows the main window right before its swapchain and the start-up screen; the splash goes then.
        renderer = std::make_unique<Renderer>(m_Window, m_Specification.isEditor, [this]() { m_Splash.reset(); });
        m_Splash.reset(); // (when the renderer never got that far)
        if (m_Window && m_Window->getHandle() && (SDL_GetWindowFlags(m_Window->getHandle()) & SDL_WINDOW_HIDDEN))
            SDL_ShowWindow(m_Window->getHandle());

        if (m_Specification.isEditor && m_Window && m_Window->getHandle())
            m_UILayer = PushLayer<UILayer>(*m_Window, *renderer);

#if NOX_PROFILE_STATS
        // Nox Stats (F3) screen-space overlay for both editor and runtime.
        PushLayer<StatsOverlayLayer>(*renderer);
#endif
    }

    Application::~Application()
    {
        NOX_CORE_INFO("Application Shutdown");

        IsEngineShuttingDown = true;

        // Tear down layers after audio shutdown in reverse push order (LIFO) below, so user layers finish while UILayer / ImGuiLayer still exist.

        AudioMixer::Shutdown();
        AudioEngine::Shutdown(); // (what the layers stop on their way out after this finds no voices: a no-op)

        // The layers end while the application still exists: a layer's shutdown stops its scene, whose scripts' OnDestroy may call
        // into the engine (Input.CursorLocked = false reaches Application::Get() for the window). They used to be destroyed with the
        // members, after s_Application was cleared -- an assert on exit. Same order as before: before the renderer and the window.
        while (!m_LayerStack.empty())
        {
            Layer* layer = m_LayerStack.back().get();
            if (layer == m_UILayer)
                m_UILayer = nullptr;
            m_LayerStack.pop_back();
        }

        s_Application = nullptr;
    }

    void Application::Shutdown()
    {
        NOX_CORE_INFO("Application Shutdown");
        s_QuitConfirmed = true;

        SDL_Event quitEvent;
        SDL_zero(quitEvent); // Zero-initialize
        quitEvent.type = SDL_EVENT_QUIT; // Set event type
        SDL_PushEvent(&quitEvent);
    }

    void Application::Run(AppState& applicationState)
    {
        {
            NOX_PROFILE_SCOPE("Frame");

            // The pipelines the start left building (made while the layers attached): waited for with the start-up screen drawn,
            // before any layer can bind one (the first frame used to wait in its binds, the window frozen).
            bool startupFrame = false;
            if (renderer && renderer->isStarting())
            {
                renderer->finishStartup();
                startupFrame = true;
            }

            const double currentTime = GetTime();
            Timestep timestep = static_cast<float>(currentTime - m_LastFrameTime);
            m_LastFrameTime = currentTime;
            // The hitch log's phases (milliseconds): what ran between the frames (the events), then each part of this one.
            const double eventsMs = m_LastFrameEndTime >= 0.0 ? (currentTime - m_LastFrameEndTime) * 1000.0 : 0.0;
            double mark = currentTime;
            auto lap = [&mark]()
            {
                const double now = GetTime();
                const double ms = (now - mark) * 1000.0;
                mark = now;
                return ms;
            };
            std::string_view slowestLayer;
            double slowestLayerMs = 0.0;
            std::vector<double> layerMs(m_LayerStack.size(), 0.0);

            Input::BeginFrame(); // this frame's key edges and mouse motion (the real devices and the game's view)
            InputSystem::Update(timestep); // the game's input actions (the active mapping contexts), before the layers run the game
            Utility::DeliverDialogResults(); // file dialogs opened without waiting: their answers, on this thread
            const double dialogsMs = lap();

            // Main layer update here
            {
                NOX_PROFILE_SCOPE("Layers OnUpdate");
                for (size_t index = 0; index < m_LayerStack.size(); ++index)
                {
                    const double before = GetTime();
                    m_LayerStack[index]->OnUpdate(timestep);
                    layerMs[index] += (GetTime() - before) * 1000.0;
                }
            }
            const double updateMs = lap();
            // After the scene set the listener and its sources' positions: the mixer's values and snapshot blend, then voices that
            // ended are released and the rest sent to the mixer thread.
            AudioMixer::Update(timestep);
            AudioEngine::Update(timestep);
            const double audioMs = lap();

            // NOTE: rendering can be done elsewhere (eg. render thread)
            {
                NOX_PROFILE_SCOPE("Layers OnRender");
                for (size_t index = 0; index < m_LayerStack.size(); ++index)
                {
                    const double before = GetTime();
                    m_LayerStack[index]->OnRender();
                    layerMs[index] += (GetTime() - before) * 1000.0;
                }
            }
            const double layerRenderMs = lap();
            for (size_t index = 0; index < m_LayerStack.size() && index < layerMs.size(); ++index)
                if (layerMs[index] > slowestLayerMs)
                {
                    slowestLayerMs = layerMs[index];
                    slowestLayer = m_LayerStack[index]->GetName();
                }

            if (renderer)
                renderer->drawFrame();
            const double rendererMs = lap();

            if (auto* vpMgr = NoxUI::UIViewportManager::GetActive())
                vpMgr->UpdateAndRender(timestep.GetSeconds());
            const double windowsMs = lap();

            // Frame sync point (§5.3): no frame graph task runs past this.
            m_JobSystem->ResetFrameArenas();

            if (!m_AfterFrame.empty())
            {
                std::vector<std::function<void()>> actions = std::move(m_AfterFrame);
                m_AfterFrame.clear();
                for (std::function<void()>& action : actions)
                    action();
            }
            const double afterFrameMs = lap();

            // (The start's own wait is logged by finishStartup; a headless server's events include its tick sleep, not counted.)
            if (!startupFrame)
            {
                const HitchMonitor::Phase phases[] = {
                    { "events", m_Specification.Headless ? 0.0 : eventsMs }, { "dialogs", dialogsMs }, { "layers update", updateMs },
                    { "audio", audioMs }, { "layers render", layerRenderMs }, { "renderer", rendererMs }, { "windows", windowsMs },
                    { "after-frame actions", afterFrameMs } };
                if (const std::string hitch = m_HitchMonitor.EndFrame(GetTime(), phases, slowestLayer, slowestLayerMs); !hitch.empty())
                    NOX_CORE_WARN("{}", hitch);
            }
        }

        NOX_PROFILE_FRAME();

        // The frame's work: from its start to here, before any sleep (a server's load against its tick budget).
        const double now = GetTime();
        m_LastFrameWorkTime = now - m_LastFrameTime;

        // Headless: nothing waits for a display, so the loop sleeps until the next tick (the frame's own time included).
        if (m_Specification.Headless)
        {
            const double tickSeconds = 1.0 / static_cast<double>(std::max(m_Specification.TickRate, 1u));
            const double next = m_LastFrameTime + tickSeconds;
            if (next > now)
                SDL_DelayPrecise(static_cast<Uint64>((next - now) * 1'000'000'000.0));
        }
        m_LastFrameEndTime = GetTime();
    }

    bool Application::IsHeadless()
    {
        return s_Application && s_Application->m_Specification.Headless;
    }

    Application& Application::Get()
    {
        assert(s_Application);
        return *s_Application;
    }

    void Application::RaiseEvent(Event& event)
    {
        for (auto& layer : std::views::reverse(m_LayerStack))
        {
            layer->OnEvent(event);
            if (event.Handled)
                break;
        }
    }

    double Application::GetTime()
    {
        // Nanosecond ticks in double seconds: SDL_GetTicks() (milliseconds) quantized the frame delta, and float
        // seconds lose sub-millisecond precision after a few hours of uptime.
        return static_cast<double>(SDL_GetTicksNS()) / 1'000'000'000.0;
    }

    std::string Application::GetExecutableRootPath()
    {
        return SDL_GetBasePath();
    }
}

static bool minimized = false;

/* This function runs once at startup. */
SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[])
{
    SDL_SetAppMetadata("Nox Engine", "1.0", "com.example.renderer-clear");

#ifdef _WIN32
    // A dedicated server (--server) of a distribution build, which is a windowed (no console) program: its log and console go to the
    // console it was started from, else a new one -- before the log opens its console output.
    for (int index = 1; index < argc; ++index)
    {
        if (std::string_view(argv[index]) == "--server" && !GetConsoleWindow())
        {
            if (!AttachConsole(ATTACH_PARENT_PROCESS))
                AllocConsole();
            FILE* stream = nullptr;
            freopen_s(&stream, "CONOUT$", "w", stdout);
            freopen_s(&stream, "CONOUT$", "w", stderr);
            freopen_s(&stream, "CONIN$", "r", stdin);
            break;
        }
    }
#endif

    Nox::ApplicationCommandLineArgs args;
    args.Count = argc;
    args.Args = argv;

    // The engine folder (assets/shaders, fonts, templates: EngineFolder.h) becomes the working directory, wherever the program was
    // started from -- before the log opens, so Nox.log is always there. The start folder is kept for relative command-line paths.
    {
        std::error_code error;
        args.LaunchDirectory = std::filesystem::current_path(error);
    }
    const char* executableFolder = SDL_GetBasePath();
    const char* requestedEngineFolder = args.Value("--engine-folder");
    const Nox::EngineFolderSearch engineFolder = Nox::FindEngineFolder(requestedEngineFolder ? std::filesystem::path(requestedEngineFolder) : std::filesystem::path(),
                                                                       args.LaunchDirectory, executableFolder ? std::filesystem::path(executableFolder) : std::filesystem::path());
    if (!engineFolder.Folder.empty())
    {
        std::error_code error;
        std::filesystem::current_path(engineFolder.Folder, error);
    }

    // Each program of a multiplayer test its own log (several NoxRuntimes in one folder wrote into one Nox.log, mixed):
    // NoxServer.log, NoxListen.log, NoxClient-<name>.log (--name; else the process id); Nox.log otherwise (the editor, a game).
    std::string logFile = "Nox.log";
    if (args.IsDedicatedServer())
        logFile = "NoxServer.log";
    else if (args.HasSwitch("--listen"))
        logFile = "NoxListen.log";
    else if (args.Value("--connect"))
    {
        std::string name;
        if (const char* playerName = args.Value("--name"))
            for (const char* c = playerName; *c && name.size() < 32; ++c)
                if (std::isalnum(static_cast<unsigned char>(*c)) || *c == '-' || *c == '_')
                    name += *c;
#ifdef _WIN32
        if (name.empty())
            name = std::to_string(GetCurrentProcessId());
#else
        if (name.empty())
            name = std::to_string(getpid());
#endif
        logFile = "NoxClient-" + name + ".log";
    }
    Nox::Log::Init(logFile); // todo: make it disalable when shipping
    if (!engineFolder.Folder.empty())
        NOX_CORE_INFO("Engine folder: {} ({})", engineFolder.Folder.generic_string(), engineFolder.How);
    else if (args.IsDedicatedServer())
        NOX_CORE_INFO("Engine folder: none found -- a dedicated server reads none (working in {})", args.LaunchDirectory.generic_string());
    else
    {
        std::string looked;
        for (const std::filesystem::path& folder : engineFolder.Looked)
            looked += "\n  " + folder.generic_string();
        NOX_CORE_ERROR("Engine folder not found: no assets/shaders in{}\nStart the program from its folder, or pass --engine-folder=<the folder "
                       "that holds assets/>.", looked);
    }

    // Node-graph domains register their node types once, here, regardless of editor vs. future standalone
    // runtime (NodeTypeRegistry has no de-duplication, so this must run exactly once).
    Nox::RegisterAnimationGraphNodeTypes();
    Nox::RegisterAudioGraphNodeTypes();
    Nox::RegisterMaterialGraphNodeTypes();

    auto applicationState = new Nox::AppState();
    applicationState->app = Nox::CreateApplication(args);
    *appstate = applicationState;

    return SDL_APP_CONTINUE; /* carry on with the program! */
}

namespace
{
    // The real devices' state (Nox::Input: keys, mouse buttons, motion, wheel, pads) follows every event, before the UI sees it:
    // it is what the devices ARE, not who the event went to. The UI takes the events over its widgets -- the editor's viewport is
    // one -- so recording only what the UI left over lost the right mouse button and WASD over the viewport (the editor camera
    // stood still). Before Input N4 the camera asked SDL (SDL_GetKeyboardState / SDL_GetMouseState), which the UI never filtered.
    void RecordInputDevices(const SDL_Event& e)
    {
        switch (e.type)
        {
        case SDL_EVENT_MOUSE_MOTION:
            Nox::Input::AddMouseMotion(e.motion.xrel, e.motion.yrel); // also in relative mode, where x / y stand still
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            Nox::Input::AddMouseWheel(e.wheel.y);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            Nox::Input::OnMouseButtonEvent(e.button.button, e.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            // The key's place (scancode = Nox::Key's HID value), not the layout's letter: KeyDisplayName gives the letter.
            // (a repeat changes nothing there)
            Nox::Input::OnKeyEvent(static_cast<Nox::Key>(static_cast<int>(e.key.scancode)), e.type == SDL_EVENT_KEY_DOWN);
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            Nox::Input::OnFocusLost(); // (SDL sends key-ups for held keys too; this also lets go of mouse buttons held off-window)
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            Nox::Input::OnGamepadAdded(static_cast<uint32_t>(e.gdevice.which));
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            Nox::Input::OnGamepadRemoved(static_cast<uint32_t>(e.gdevice.which));
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            Nox::Input::OnGamepadButtonEvent(static_cast<uint32_t>(e.gbutton.which), e.gbutton.button, e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            Nox::Input::OnGamepadAxisEvent(static_cast<uint32_t>(e.gaxis.which), e.gaxis.axis, e.gaxis.value);
            break;
        default:
            break;
        }
    }
}

// A window event of the main window (not the splash's or another SDL window's: their sizes are not the swapchain's).
static bool IsMainWindowEvent(Nox::AppState& state, const SDL_Event& event)
{
    SDL_Window* mainWindow = state.app->getWindow() ? state.app->getWindow()->getHandle() : nullptr;
    return mainWindow && event.window.windowID == SDL_GetWindowID(mainWindow);
}

/* This function runs when a new event (mouse input, keypresses, etc) occurs. */
SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* currentEvent)
{
    // SDL can call this (and SDL_AppIterate) before SDL_AppInit has returned: Windows runs a modal loop while a window is dragged
    // (the main window during the start-up screen) and SDL keeps the program iterating from inside it. Nothing exists yet then.
    auto applicationState = static_cast<Nox::AppState*>(appstate);
    if (!applicationState || !applicationState->app)
        return SDL_APP_CONTINUE;

    RecordInputDevices(*currentEvent);

    if (Nox::UILayer* uiLayer = applicationState->app->GetUILayer())
    {
        if (NoxUI_ImplSDL3_ProcessEvent(currentEvent, uiLayer->GetContext(), uiLayer->GetViewportManager()))
            return SDL_APP_CONTINUE;
    }

    switch (currentEvent->type)
    {
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        {
            SDL_Window* mainWin = applicationState->app->getWindow() ? applicationState->app->getWindow()->getHandle() : nullptr;
            if (!mainWin || currentEvent->window.windowID != SDL_GetWindowID(mainWin))
                return SDL_APP_CONTINUE;
            [[fallthrough]];
        }
    case SDL_EVENT_QUIT:
        {
            // A quit from outside the program (close button, Alt+F4): the layers may keep it running (unsaved changes to ask about).
            if (!Nox::Application::s_QuitConfirmed)
            {
                Nox::WindowClosedEvent closeEvent;
                applicationState->app->RaiseEvent(closeEvent);
                if (closeEvent.Handled)
                    return SDL_APP_CONTINUE;
            }
            return SDL_APP_SUCCESS; /* end the program, reporting success to the OS. */
        }
    case SDL_EVENT_WINDOW_RESIZED:
        {
            if (!applicationState->app->GetRenderer())
                return SDL_APP_CONTINUE;
            if (!IsMainWindowEvent(*applicationState, *currentEvent))
                return SDL_APP_CONTINUE;
            applicationState->app->GetRenderer()->resizeWindow();

            int width, height;
            applicationState->app->getWindow()->getSizeInPixels(width, height);

            Nox::WindowResizeEvent event(width, height); //maybe uint32_t in the future cast ?
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: /* framebuffer resize swapchain */
        {
            if (!applicationState->app->GetRenderer())
                return SDL_APP_CONTINUE;
            if (!IsMainWindowEvent(*applicationState, *currentEvent))
                return SDL_APP_CONTINUE;
            applicationState->app->GetRenderer()->resizeWindow();

            int width, height;
            applicationState->app->getWindow()->getSizeInPixels(width, height);

            Nox::WindowResizeEvent event(width, height); //maybe uint32_t in the future cast ?
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_WINDOW_MINIMIZED:
        {
            if (IsMainWindowEvent(*applicationState, *currentEvent))
                minimized = true;
            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_WINDOW_RESTORED:
        {
            if (IsMainWindowEvent(*applicationState, *currentEvent))
                minimized = false;
            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_MOUSE_MOTION:
        {
            SDL_MouseMotionEvent motion = currentEvent->motion;

            Nox::MouseMovedEvent event(static_cast<double>(motion.x), static_cast<double>(motion.y));
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_MOUSE_WHEEL:
        {
            Nox::MouseScrolledEvent event(currentEvent->wheel.x, currentEvent->wheel.y);
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        {
            Uint8 sdlButton = currentEvent->button.button;

            Nox::MouseButtonPressedEvent event(sdlButton);
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            Uint8 sdlButton = currentEvent->button.button;

            Nox::MouseButtonReleasedEvent event(sdlButton);
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_KEY_DOWN:
        {
            // Keys are the layers' (the editor's shortcuts skip text fields; the runtime quits on Esc): handled here, before them,
            // F froze the culling view and Esc quit the editor while a name was typed or an entity framed.
            const int scan = static_cast<int>(currentEvent->key.scancode);
            bool repeat = (currentEvent->key.repeat != 0);

            Nox::KeyPressedEvent event(scan, repeat, currentEvent->key.mod);
            applicationState->app->RaiseEvent(event);

            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_KEY_UP:
        {
            const int scan = static_cast<int>(currentEvent->key.scancode);
            Nox::KeyReleasedEvent event(scan);
            applicationState->app->RaiseEvent(event);
            return SDL_APP_CONTINUE;
        }
    // (focus and gamepads: recorded by RecordInputDevices above)
    case SDL_EVENT_TEXT_INPUT:
        {
            if (currentEvent->text.text)
            {
                Nox::TextInputEvent event(currentEvent->text.text);
                applicationState->app->RaiseEvent(event);
            }
            return SDL_APP_CONTINUE;
        }
    case SDL_EVENT_DROP_FILE:
        {
            if (currentEvent->drop.data)
            {
                Nox::ExternalFileDropEvent event(currentEvent->drop.data);
                applicationState->app->RaiseEvent(event);
            }
            return SDL_APP_CONTINUE;
        }
    }

    return SDL_APP_CONTINUE; /* carry on with the program! */
}

/* This function runs once per frame, and is the heart of the program. */
SDL_AppResult SDL_AppIterate(void* appstate)
{
    auto applicationState = static_cast<Nox::AppState*>(appstate);
    if (!applicationState || !applicationState->app)
        return SDL_APP_CONTINUE; // still in SDL_AppInit (see SDL_AppEvent)

    if (minimized)
    {
        applicationState->app->ForgetFrameGap(); // (no frames while minimized: not a hitch)
        SDL_Delay(10);
        return SDL_APP_CONTINUE;
    }

    // Not again from inside a frame: a window dragged while a frame pumps events (a file dialog, a progress window) makes SDL
    // iterate from the modal loop.
    static bool s_Iterating = false;
    if (s_Iterating)
        return SDL_APP_CONTINUE;
    s_Iterating = true;
    applicationState->app->Run(*applicationState);
    s_Iterating = false;

    return SDL_APP_CONTINUE; /* carry on with the program! */
}

/* This function runs once at shutdown. */
void SDL_AppQuit(void* appstate, SDL_AppResult result)
{
    /* SDL will clean up the window for us. */

    if (!appstate)
        return;

    auto applicationState = static_cast<Nox::AppState*>(appstate);

    if (applicationState->app)
    {
        delete applicationState->app;
        applicationState->app = nullptr; // prevents double delete ????
    }

    delete applicationState;
}
