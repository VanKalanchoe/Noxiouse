#include "HitchMonitor.h"

#include <algorithm>
#include <format>
#include <vector>

namespace Nox
{
    std::string HitchMonitor::EndFrame(double nowSeconds, std::span<const Phase> phases, std::string_view slowestLayer, double slowestLayerMs)
    {
        double total = 0.0;
        for (const Phase& phase : phases)
            total += std::max(phase.Milliseconds, 0.0);
        if (m_ThresholdMs <= 0.0 || total < m_ThresholdMs)
            return {};
        ++m_Hitches;
        if (nowSeconds - m_LastLogSeconds < 2.0)
        {
            ++m_Suppressed;
            m_SuppressedWorstMs = std::max(m_SuppressedWorstMs, total);
            return {};
        }
        m_LastLogSeconds = nowSeconds;

        // The phases from the slowest, those under 1 ms left out.
        std::vector<Phase> sorted(phases.begin(), phases.end());
        std::stable_sort(sorted.begin(), sorted.end(), [](const Phase& a, const Phase& b) { return a.Milliseconds > b.Milliseconds; });
        std::string parts;
        for (const Phase& phase : sorted)
        {
            if (phase.Milliseconds < 1.0)
                continue;
            if (!parts.empty())
                parts += ", ";
            parts += std::format("{} {:.0f}", phase.Name, phase.Milliseconds);
        }
        std::string line = std::format("Hitch: the main thread took {:.0f} ms for a frame ({} ms)", total, parts);
        if (!slowestLayer.empty() && slowestLayerMs >= 1.0)
            line += std::format("; slowest layer {} {:.0f} ms", slowestLayer, slowestLayerMs);
        if (m_Suppressed > 0)
        {
            line += std::format("; {} more since the last line (worst {:.0f} ms)", m_Suppressed, m_SuppressedWorstMs);
            m_Suppressed = 0;
            m_SuppressedWorstMs = 0.0;
        }
        return line;
    }
}
