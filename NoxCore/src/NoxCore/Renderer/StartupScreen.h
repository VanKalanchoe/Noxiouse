#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <NRI/Extensions/NRIShaderCompiler.h>
#include <NRIHPP/NRI.hpp>
#include <NRIHPP/NRIExtensions.hpp>

#include "StartupScreenLayout.h"

struct SDL_Window;

namespace Nox
{
    // The renderer's start-up drawn in the main window (Unreal's / Godot's loading screen) instead of a second window: while the
    // pipelines build on the pool, the main thread waits in the pipeline build's idle callback and draws a frame there every
    // ~16 ms, and pumps the window's events so the OS never marks the program as not responding. Made right after the swapchain
    // (the window is never left white), alive until the renderer's first real frame (layers can show steps of their own start with
    // SetStep). Main thread only; the compile reports come from the pool's threads.
    class StartupScreen
    {
    public:
        // `frameIndex`: the renderer's frame slot (the screen's frames take their turn in it, so the first real frame waits for the
        // right fence); `recreateSwapchain`: a new swapchain for the window's size (a resize during the start).
        StartupScreen(nri::Device& device, nri::Swapchain& swapchain, uint32_t& frameIndex, uint32_t framesInFlight, SDL_Window* window,
                      std::function<void()> recreateSwapchain, std::filesystem::path countFile);
        ~StartupScreen();

        StartupScreen(const StartupScreen&) = delete;
        StartupScreen& operator=(const StartupScreen&) = delete;

        // A step after the pipelines (or of a layer's start): the large line, drawn now.
        void SetStep(std::string step, std::string detail = {});
        // Stops counting pipelines: what the next start's 100 % is (written by the destructor).
        void EndPipelineCount();
        void Draw(bool force);
        // The player closes the window while the start is still drawn: `close` is called then (again at each later frame of it). The
        // close itself stays in SDL's queue for the frame loop.
        void SetOnClose(std::function<void()> close) { m_OnClose = std::move(close); }

        // Ends the process at once: for a window closed while the engine starts. No project, script or save game is open then, and the
        // pipelines in the driver's hands cannot be stopped (seconds each on a first start). Unreal's forced exit does the same; the
        // shader cache's files are whole or not there (written beside, then renamed).
        [[noreturn]] static void EndProgram(SDL_Window* window);

    private:
        bool CloseRequested() const;
        void OnCompile(const std::string& source);
        void OnPipelineCreated();
        void OnIdle();
        StartupScreenState BuildState();

        nri::Device& m_Device;
        nri::Swapchain& m_Swapchain;
        uint32_t& m_FrameIndex;
        uint32_t m_FramesInFlight;
        SDL_Window* m_Window = nullptr;
        std::function<void()> m_RecreateSwapchain;
        std::filesystem::path m_CountFile;
        std::function<void()> m_OnClose;
        std::vector<nri::CommandAllocator> m_Allocators;
        std::vector<nri::CommandBuffer> m_CommandBuffers;
        NriShaderProgressCallbacks m_Progress{};

        std::thread::id m_MainThread;
        std::atomic<uint32_t> m_Pipelines{ 0 };
        uint32_t m_Expected = 120; // until a start has been counted
        bool m_FirstStart = true;  // no start has been counted here
        bool m_Counting = true;
        std::mutex m_Mutex;         // m_Compiles, m_Current (written by the pool's threads)
        uint32_t m_Compiles = 0;
        std::string m_Current;
        std::string m_Step;         // SetStep's (empty while the pipelines build)
        std::string m_StepDetail;
        uint64_t m_LastDrawTicks = 0;
        bool m_Failed = false;      // a frame threw: the start goes on without the screen
        bool m_Drawing = false;     // (no frame inside a frame: a swapchain recreated while drawing reports progress too)
        std::vector<StartupScreenRect> m_Rects;
        std::vector<NriRect2D> m_Batch;
    };
}
