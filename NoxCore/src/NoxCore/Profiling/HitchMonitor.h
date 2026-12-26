#pragma once
#include <span>
#include <string>
#include <string_view>

namespace Nox
{
    // The hitch log: a frame of the main thread longer than the threshold (100 ms by default, console variable core.HitchMs) is
    // written to the log with where its time went -- the events handled before it, each phase of the frame, the slowest layer --
    // so a freeze the user saw can be found in Nox.log afterwards (Unreal's "hitch detected" lines). At most one line every
    // two seconds: hitches in between are counted and named in the next line (a game running at 5 fps is one line, not five a
    // second). Pure: the frame loop measures, this decides and words (tested in NoxToolsTest).
    class HitchMonitor
    {
    public:
        struct Phase
        {
            std::string_view Name;
            double Milliseconds = 0.0;
        };

        void SetThresholdMs(double milliseconds) { m_ThresholdMs = milliseconds; }
        double GetThresholdMs() const { return m_ThresholdMs; }

        // One frame: `nowSeconds` a steady clock, `phases` its parts (the events before it included), `slowestLayer` the layer
        // whose OnUpdate + OnRender took longest. Returns the line to log, or empty.
        std::string EndFrame(double nowSeconds, std::span<const Phase> phases, std::string_view slowestLayer, double slowestLayerMs);

        int GetHitchCount() const { return m_Hitches; }

    private:
        double m_ThresholdMs = 100.0;
        double m_LastLogSeconds = -1.0e9;
        int m_Suppressed = 0;
        double m_SuppressedWorstMs = 0.0;
        int m_Hitches = 0;
    };
}
