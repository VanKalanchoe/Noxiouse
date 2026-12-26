#pragma once
#include "NoxCore/Console/Console.h"
#include "NoxCore/Core/Layer.h"
#include "NoxCore/Events/InputEvents.h"
#include "StatsOverlay.h"

namespace Nox
{
    class Renderer;

    // Engine-level layer pushed by Application for every app (editor and runtime) when NOX_PROFILE_STATS is on.
    // F3 toggles the Nox Stats screen-space overlay, Shift+F3 resets the statistics window, Ctrl+F3 saves a stats report file.
    // Alt+F3 toggles the small FPS counter at the right edge.
    // The console commands stats.Show, stats.FPS, stats.Reset and stats.Save do the same; stats.Profile records
    // every frame for some seconds and names what the slow ones did (FrameRecorder) (for measurements by a script or over MCP).
    class StatsOverlayLayer final : public Layer
    {
    public:
        explicit StatsOverlayLayer(Renderer& renderer);

        void OnEvent(Event& event) override;
        void OnUpdate(Timestep ts) override;
        void OnRender() override;

        bool IsVisible() const { return m_Visible; }
        void SetVisible(bool visible) { m_Visible = visible; }
        bool IsFpsVisible() const { return m_FpsVisible; }
        void SetFpsVisible(bool visible) { m_FpsVisible = visible; }
        bool IsDetailed() const { return m_Overlay.IsDetailed(); }
        void SetDetailed(bool detailed) { m_Overlay.SetDetailed(detailed); }

    private:
        bool OnKeyPressed(KeyPressedEvent& event);

    private:
        Renderer& m_Renderer;
        StatsOverlay m_Overlay;
        bool m_Visible = false;
        bool m_FpsVisible = false;
        std::vector<Console::Registration> m_ConsoleCommands;
    };
}
