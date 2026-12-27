#include "Application.h"
#include "NoxCore/Utils/Utils.h"

#include <SDL3/SDL.h>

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
#include "NoxCore/Audio/AudioEngine.h"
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

        // --background: the windows open without coming to the front, so a program started by a tool (an automated test, a build
        // machine) takes neither the keyboard nor the mouse from the person at the computer. A click on the window makes it active.
        if (m_Specification.CommandLineArgs.HasSwitch("--background"))
        {
            SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
            SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_RAISED, "0");
        }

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
        // Its own mixer and stream threads, apart from the JobSystem (docs/plans/Audio_Architecture_Plan_2026.md §8). A headless server opens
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
        if (renderer && m_Specification.isEditor)
            renderer->programLayersStart(); // (a game: RuntimeLayer, before its scripts)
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
                if (!renderer->finishStartup())
                {
                    Shutdown();
                    return;
                }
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
            {
                NOX_PROFILE_SCOPE("Audio Engine Update");
                AudioMixer::Update(timestep);
                AudioEngine::Update(timestep);
            }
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
        else if (renderer) // VSync: the next frame one refresh after this one (FramePacer.h)
        {
            NOX_PROFILE_WAIT_SCOPE("Frame Pacing");
            const double next = m_FramePacer.NextStart(now, DisplayInterval(now), renderer->getAcquireWait());
            if (next > now)
                SDL_DelayPrecise(static_cast<Uint64>((next - now) * 1'000'000'000.0));
        }
        m_LastFrameEndTime = GetTime();
    }

    double Application::DisplayInterval(double now)
    {
        if (!renderer->getVSync() || !m_Window)
            return 0.0;
        if (now >= m_DisplayIntervalLook)
        {
            m_DisplayIntervalLook = now + 1.0;
            const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(m_Window->getHandle()));
            if (!mode || mode->refresh_rate < 20.0f)
                m_DisplayInterval = 0.0;
            else if (mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0) // (exact)
                m_DisplayInterval = static_cast<double>(mode->refresh_rate_denominator) / mode->refresh_rate_numerator;
            else
                m_DisplayInterval = 1.0 / mode->refresh_rate;
        }
        return m_DisplayInterval;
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
