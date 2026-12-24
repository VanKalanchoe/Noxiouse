#include "StatsOverlayLayer.h"

#include <algorithm>
#include <charconv>
#include <format>

#include <SDL3/SDL_keyboard.h>

#include "NoxCore/Core/core.h"
#include "NoxCore/Renderer/Renderer.h"
#include "FrameRecorder.h"
#include "StatsReport.h"

namespace Nox
{
    StatsOverlayLayer::StatsOverlayLayer(Renderer& renderer)
        : Layer("StatsOverlayLayer"), m_Renderer(renderer)
    {
        Console& console = Console::Get();
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.Show", "stats.Show", "Shows or hides Nox Stats (F3)", ConsoleAccess::Write,
            [this](const std::vector<std::string>&, ConsoleOutput&) { m_Visible = !m_Visible; } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.FPS", "stats.FPS", "Shows or hides the small FPS counter (Alt+F3)", ConsoleAccess::Write,
            [this](const std::vector<std::string>&, ConsoleOutput&) { m_FpsVisible = !m_FpsVisible; } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.Reset", "stats.Reset", "Starts the averages of Nox Stats again (Shift+F3)", ConsoleAccess::Write,
            [](const std::vector<std::string>&, ConsoleOutput&) { Profiler::Get().ResetStats(); } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.Save", "stats.Save", "Writes Nox Stats into a text file next to Nox.log (Ctrl+F3)", ConsoleAccess::Write,
            [this](const std::vector<std::string>&, ConsoleOutput& output) { output.Info(SaveStatsReport(m_Renderer).string()); } }));
        m_ConsoleCommands.push_back(console.RegisterCommand({ "stats.Profile", "stats.Profile [seconds]",
            "Records every frame (5 seconds, at most 45) and writes which frames were slow and why into Profiles, next to Nox.log", ConsoleAccess::Write,
            [this](const std::vector<std::string>& arguments, ConsoleOutput& output)
            {
                double seconds = 5.0;
                if (!arguments.empty())
                {
                    const std::string& text = arguments.front();
                    const auto [end, code] = std::from_chars(text.data(), text.data() + text.size(), seconds);
                    if (code != std::errc() || end != text.data() + text.size() || !(seconds > 0.0))
                    {
                        output.Error("stats.Profile [seconds]: a number above 0");
                        return;
                    }
                }
                std::string error;
                if (FrameRecorder::Get().Begin(m_Renderer, seconds, "Profiles", {}, error))
                    output.Info(std::format("Recording {:.1f} s; the log says where the report is.", std::min(seconds, FrameRecorder::MaxSeconds)));
                else
                    output.Error(error);
            } }));
    }

    void StatsOverlayLayer::OnEvent(Event& event)
    {
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<KeyPressedEvent>(Nox_BIND_EVENT_FN(StatsOverlayLayer::OnKeyPressed));
    }

    void StatsOverlayLayer::OnUpdate(Timestep)
    {
        FrameRecorder::Get().Update();
    }

    void StatsOverlayLayer::OnRender()
    {
        if (!m_Visible && !m_FpsVisible)
            return;

        // The overlay measures its own CPU cost with this row (GPU cost is part of the "2D Overlay" pass).
        NOX_PROFILE_SCOPE("Stats Overlay");
        if (m_FpsVisible)
            m_Overlay.DrawFps(m_Renderer);
        if (m_Visible)
            m_Overlay.Draw(m_Renderer);
    }

    bool StatsOverlayLayer::OnKeyPressed(KeyPressedEvent& event)
    {
        if (event.IsRepeat() || event.GetKey() != Key::F3)
            return false;

        const uint16_t modifiers = event.GetModifiers(); // held when F3 went down (see KeyPressedEvent::GetModifiers)
        if (modifiers & SDL_KMOD_CTRL)
            SaveStatsReport(m_Renderer);
        else if (modifiers & SDL_KMOD_SHIFT)
            Profiler::Get().ResetStats();
        else if (modifiers & SDL_KMOD_ALT)
            m_FpsVisible = !m_FpsVisible;
        else
            m_Visible = !m_Visible;

        return true;
    }
}
