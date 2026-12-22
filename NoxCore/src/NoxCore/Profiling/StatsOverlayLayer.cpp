#include "StatsOverlayLayer.h"

#include <SDL3/SDL_keyboard.h>

#include "NoxCore/Core/core.h"
#include "NoxCore/Renderer/Renderer.h"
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
    }

    void StatsOverlayLayer::OnEvent(Event& event)
    {
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<KeyPressedEvent>(Nox_BIND_EVENT_FN(StatsOverlayLayer::OnKeyPressed));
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
