#pragma once
#include <chrono>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/Core/Ref.h"
#include "Profiler.h"

namespace Nox
{
    class Font;
    class Renderer;
    class Renderer2D;

    // Nox Stats overlay (NOX_PROFILE_STATS), Minecraft F3 style: FPS, CPU and GPU frame time (last/avg/min/max) and
    // RAM/VRAM used / total. Per-scope tables, heaps and counters are the "detailed" mode (off by default; Tracy
    // covers per-pass analysis for now).
    // Drawn with Renderer2D's screen-space batch (DrawQuad/DrawString in output pixels), so it covers the top-left corner
    // of the output image (editor viewport or game) the same way for every camera, perspective or ortho.
    class StatsOverlay
    {
    public:
        void Draw(Renderer& renderer);
        // The small counter by itself (Unreal's "stat fps"): frames a second and the frame's milliseconds at the right edge,
        // green at 60 or more, yellow at 30 or more, red below.
        void DrawFps(Renderer& renderer);
        bool IsDetailed() const { return m_Detailed; }
        void SetDetailed(bool detailed) { m_Detailed = detailed; }

    private:
        bool Begin(Renderer& renderer, glm::vec2& outputSize);
        glm::mat4 PixelTransform(const glm::vec2& pixel, const glm::vec2& pixelScale) const;
        float MeasureText(std::string_view text) const;
        void DrawPanel(const glm::vec2& pixel, const glm::vec2& size, const glm::vec4& color);
        void DrawLabel(std::string_view text, const glm::vec2& pixel, const glm::vec4& color);
        void DrawLabelLine(std::string_view text, const glm::vec4& color);

        void DrawTimingHeader(std::string_view title);
        void DrawTimingRow(std::string_view name, uint32_t depth, const ProfileTiming& timing);

        void DrawBasic(Renderer& renderer);
        void DrawDetailed();

        template <typename... Args>
        const std::string& Format(std::format_string<Args...> format, Args&&... args);

    private:
        Renderer2D* m_Renderer2D = nullptr;
        Ref<Font> m_Font;
        bool m_Detailed = false;

        glm::vec2 m_Cursor{ 0.0f }; // next line's top-left, output pixels

        // The counter's number changes four times a second: one that changes every frame cannot be read.
        double m_FpsFrameMs = 0.0;
        std::chrono::steady_clock::time_point m_FpsNextRead{};

        // Reused every frame: formatted text and the rows read from Profiler.
        std::string m_Text;
        std::vector<ProfileScopeStats> m_CpuScopes;
        std::vector<ProfileScopeStats> m_GpuScopes;
        std::vector<ProfileCounterStats> m_Counters;
    };
}
