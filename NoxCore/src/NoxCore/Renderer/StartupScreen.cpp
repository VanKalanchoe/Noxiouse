#include "StartupScreen.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

#include <SDL3/SDL.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "NoxCore/Core/Log.h"

namespace Nox
{
    namespace
    {
        // The palette (StartupScreenLayout.h) is sRGB; the swapchain is sRGB too, so it is cleared with the linear values.
        constexpr const auto& kColors = kStartupScreenColors;

        float SrgbToLinear(uint8_t value)
        {
            const float c = static_cast<float>(value) / 255.0f;
            return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
    }

    StartupScreen::StartupScreen(nri::Device& device, nri::Swapchain& swapchain, uint32_t& frameIndex, uint32_t framesInFlight,
                                 SDL_Window* window, std::function<void()> recreateSwapchain, std::filesystem::path countFile)
        : m_Device(device), m_Swapchain(swapchain), m_FrameIndex(frameIndex), m_FramesInFlight(std::max(framesInFlight, 1u)),
          m_Window(window), m_RecreateSwapchain(std::move(recreateSwapchain)), m_CountFile(std::move(countFile))
    {
        if (std::ifstream file(m_CountFile); file)
        {
            uint32_t expected = 0;
            if (file >> expected && expected > 0)
            {
                m_Expected = expected;
                m_FirstStart = false;
            }
        }
        for (uint32_t i = 0; i < m_FramesInFlight; ++i)
        {
            m_Allocators.push_back(m_Device.createCommandAllocator(NRI_COMMAND_BUFFER_RESET_WITH_ALLOCATOR, NRI_QUEUE_GRAPHICS));
            m_CommandBuffers.push_back(m_Allocators.back().allocateCommandBuffer(1));
        }

        m_Progress.onCompile = [](const char* source, void* userData)
        {
            if (userData && source)
                static_cast<StartupScreen*>(userData)->OnCompile(source);
        };
        m_Progress.onPipelineCreated = [](void* userData)
        {
            if (userData)
                static_cast<StartupScreen*>(userData)->OnPipelineCreated();
        };
        m_Progress.onIdle = [](void* userData)
        {
            if (userData)
                static_cast<StartupScreen*>(userData)->OnIdle();
        };
        m_Progress.userData = this;
        m_MainThread = std::this_thread::get_id();
        nriSetShaderProgressCallbacks(&m_Progress);
    }

    StartupScreen::~StartupScreen()
    {
        nriSetShaderProgressCallbacks(nullptr);
        if (m_Counting)
            EndPipelineCount();
        // The screen's last frames may still be on the GPU: their command buffers go only after.
        m_Device.waitIdle();
        m_CommandBuffers.clear();
        m_Allocators.clear();
    }

    void StartupScreen::EndPipelineCount()
    {
        if (!m_Counting)
            return;
        m_Counting = false;
        // How many pipelines this start created: the next start's 100 %.
        if (const uint32_t pipelines = m_Pipelines.load(); pipelines > 0)
        {
            std::error_code error;
            std::filesystem::create_directories(m_CountFile.parent_path(), error);
            std::ofstream(m_CountFile, std::ios::trunc) << pipelines << "\n";
        }
    }

    void StartupScreen::SetStep(std::string step, std::string detail)
    {
        m_Step = std::move(step);
        m_StepDetail = std::move(detail);
        Draw(true);
    }

    void StartupScreen::OnCompile(const std::string& source)
    {
        {
            std::lock_guard lock(m_Mutex);
            ++m_Compiles;
            m_Current = std::filesystem::path(source).filename().string();
        }
        // On the pool: the main thread draws it while it waits (OnIdle). On the main thread (D3D12 builds here): before the
        // compile starts, so the name shown is the one it is busy with.
        if (std::this_thread::get_id() == m_MainThread)
            Draw(true);
    }

    void StartupScreen::OnPipelineCreated()
    {
        if (m_Counting)
            ++m_Pipelines;
        if (std::this_thread::get_id() == m_MainThread)
            Draw(false);
    }

    void StartupScreen::OnIdle()
    {
        if (std::this_thread::get_id() == m_MainThread)
            Draw(false);
    }

    StartupScreenState StartupScreen::BuildState()
    {
        uint32_t compiles = 0;
        std::string current;
        {
            std::lock_guard lock(m_Mutex);
            compiles = m_Compiles;
            current = m_Current;
        }
        StartupScreenState state;
        const uint32_t pipelines = m_Pipelines.load();
        if (!m_Step.empty())
        {
            state.Step = m_Step;
            state.Detail = m_StepDetail;
            state.Progress = 1.0f;
            state.ProgressText = std::to_string(pipelines) + " pipelines ready";
            if (compiles > 0)
                state.ProgressText += ", " + std::to_string(compiles) + " shader files compiled";
            return state;
        }
        // The bar: pipelines created against the last start's count (it may overshoot a little after new pipelines were added).
        const float fraction = std::clamp(static_cast<float>(pipelines) / static_cast<float>(std::max(m_Expected, 1u)), 0.0f, 0.99f);
        state.Progress = fraction;
        char line[160];
        if (compiles > 0)
        {
            state.Step = "Compiling shaders";
            state.Detail = "First start or changed shaders: compiled once, then read from the cache.";
            std::snprintf(line, sizeof(line), "%u%%   pipeline %u of ~%u, %u shader files compiled", static_cast<uint32_t>(fraction * 100.0f),
                          pipelines, m_Expected, compiles);
            state.ProgressText = line;
            state.Current = "Compiling " + current + " (and others in parallel)";
        }
        else
        {
            state.Step = "Starting the renderer";
            state.Detail = m_FirstStart ? "First start: the graphics driver prepares the shaders. Later starts are faster." : "Loading the shaders from the cache.";
            std::snprintf(line, sizeof(line), "%u%%   pipeline %u of ~%u", static_cast<uint32_t>(fraction * 100.0f), pipelines, m_Expected);
            state.ProgressText = line;
        }
        return state;
    }

    void StartupScreen::EndProgram(SDL_Window* window)
    {
        NOX_CORE_INFO("The window was closed while the engine starts: the program ends");
        if (Log::GetCoreLogger())
            Log::GetCoreLogger()->flush();
        if (window)
            SDL_HideWindow(window);
#ifdef _WIN32
        TerminateProcess(GetCurrentProcess(), 0);
#endif
        std::_Exit(0);
    }

    bool StartupScreen::CloseRequested() const
    {
        if (SDL_HasEvent(SDL_EVENT_QUIT))
            return true;
        SDL_Event events[8];
        const int count = SDL_PeepEvents(events, 8, SDL_PEEKEVENT, SDL_EVENT_WINDOW_CLOSE_REQUESTED, SDL_EVENT_WINDOW_CLOSE_REQUESTED);
        for (int i = 0; i < count; ++i)
            if (m_Window && events[i].window.windowID == SDL_GetWindowID(m_Window))
                return true;
        return false;
    }

    void StartupScreen::Draw(bool force)
    {
        if (std::this_thread::get_id() != m_MainThread || m_Drawing)
            return;
        // The OS sees the program answer even when no frame is drawn (the events wait in SDL's queue for the frame loop).
        SDL_PumpEvents();
        if (m_OnClose && CloseRequested())
            m_OnClose();
        if (m_Failed)
            return;
        const uint64_t now = SDL_GetTicks();
        if (!force && now - m_LastDrawTicks < 16)
            return;
        m_LastDrawTicks = now;
        m_Drawing = true;
        struct Reset { bool& flag; ~Reset() { flag = false; } } reset{ m_Drawing };

        try
        {
            if (m_Window && (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MINIMIZED))
                return;
            nri::Extent2D extent = m_Swapchain.getExtent();
            int windowWidth = 0, windowHeight = 0;
            if (m_Window && SDL_GetWindowSizeInPixels(m_Window, &windowWidth, &windowHeight) && windowWidth > 0 && windowHeight > 0 &&
                (static_cast<uint32_t>(windowWidth) != extent.width || static_cast<uint32_t>(windowHeight) != extent.height))
            {
                // Resized during the start: a swapchain of the new size (no scene resources exist yet to follow it).
                m_RecreateSwapchain();
                extent = m_Swapchain.getExtent();
            }
            if (extent.width == 0 || extent.height == 0)
                return;

            const uint32_t slot = m_FrameIndex % m_FramesInFlight;
            uint32_t imageIndex = 0;
            if (m_Swapchain.acquireNextImage(slot, imageIndex) == NRI_FRAME_RESULT_RESIZE_REQUIRED)
            {
                m_RecreateSwapchain();
                return;
            }

            const float density = m_Window ? SDL_GetWindowPixelDensity(m_Window) : 1.0f;
            const uint32_t scale = StartupScreenScale(extent.width, extent.height, density);
            m_Rects = LayoutStartupScreen(extent.width, extent.height, scale, BuildState());

            // acquireNextImage waited for this slot's last frame: its commands can be reset.
            m_Allocators[slot].resetPool();
            nri::CommandBuffer& cmd = m_CommandBuffers[slot];
            cmd.begin(0, true);
            cmd.transitionSwapchainLayout(m_Swapchain.handle(), imageIndex, NRI_TEXTURE_LAYOUT_UNDEFINED, NRI_TEXTURE_LAYOUT_COLOR_ATTACHMENT);
            nri::RenderDesc renderDesc{};
            renderDesc.renderArea = extent;
            renderDesc.isSwapchainPass = true;
            const auto& background = kColors[static_cast<size_t>(StartupScreenColor::Background)];
            renderDesc.colorAttachments.push_back(nri::RenderAttachDesc{
                .attachmentSwapchain = m_Swapchain.handle(),
                .resolveImageIndex = imageIndex,
                .loadOp = NRI_LOAD_OP_CLEAR,
                .storeOp = NRI_STORE_OP_STORE,
                .clearColor = { SrgbToLinear(background[0]), SrgbToLinear(background[1]), SrgbToLinear(background[2]), 1.0f } });
            cmd.beginRendering(renderDesc);
            // One clear call a colour (the background is the load's clear).
            for (size_t color = 1; color < static_cast<size_t>(StartupScreenColor::Count); ++color)
            {
                m_Batch.clear();
                for (const StartupScreenRect& rect : m_Rects)
                    if (static_cast<size_t>(rect.Color) == color)
                        m_Batch.push_back(NriRect2D{ rect.X, rect.Y, rect.Width, rect.Height });
                if (m_Batch.empty())
                    continue;
                const auto& rgb = kColors[color];
                cmd.clearColorRects(0, { SrgbToLinear(rgb[0]), SrgbToLinear(rgb[1]), SrgbToLinear(rgb[2]), 1.0f }, m_Batch);
            }
            cmd.endRendering();
            cmd.transitionSwapchainLayout(m_Swapchain.handle(), imageIndex, NRI_TEXTURE_LAYOUT_COLOR_ATTACHMENT, NRI_TEXTURE_LAYOUT_PRESENT);
            cmd.end(0);

            const NriCommandBuffer commands[] = { cmd.handle() };
            m_Device.submitCommandBuffers(commands, m_Swapchain.handle(), slot, imageIndex);
            const nri::FrameResult presented = m_Swapchain.present(slot, imageIndex);
            m_FrameIndex = (m_FrameIndex + 1) % m_FramesInFlight;
            if (presented == NRI_FRAME_RESULT_RESIZE_REQUIRED)
                m_RecreateSwapchain();
        }
        catch (const std::exception& error)
        {
            // The start goes on without its screen (the old way: a window that waits).
            NOX_CORE_WARN("Start-up screen: {} -- not drawn any more", error.what());
            m_Failed = true;
        }
    }
}
