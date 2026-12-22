#include "StatsOverlay.h"

#include <algorithm>
#include <array>
#include <iterator>

#include <SDL3/SDL_cpuinfo.h>

#include "NoxCore/Audio/AudioEngine.h"
#include "NoxCore/Renderer/Font.h"
#include "NoxCore/Renderer/MSDFData.h"
#include "NoxCore/Renderer/Renderer.h"

#if !defined(NOX_BUILD_CONFIG)
    #define NOX_BUILD_CONFIG "Unknown"
#endif

namespace Nox
{
    namespace
    {
        // All layout sizes derive from the text height, so the overlay scales with one value.
        constexpr float TextPixelHeight = 22.0f;
        constexpr glm::vec2 Origin{ 0.6f * TextPixelHeight, 0.6f * TextPixelHeight };
        constexpr float LineStep = 1.3f * TextPixelHeight;
        constexpr float SectionGap = 0.4f * TextPixelHeight;
        constexpr float BackgroundPadding = 0.35f * TextPixelHeight;
        constexpr float DepthIndent = 0.8f * TextPixelHeight;
        constexpr float BasicNameColumnWidth = 4.0f * TextPixelHeight;
        constexpr float DetailedNameColumnWidth = 15.0f * TextPixelHeight;
        constexpr float ValueColumnWidth = 4.2f * TextPixelHeight;
        constexpr int ValueColumnCount = 4;

        // Dark enough to keep white text readable over bright scenes.
        constexpr glm::vec4 BackgroundColor{ 0.0f, 0.0f, 0.0f, 0.75f };
        constexpr glm::vec4 TextColor{ 0.95f, 0.95f, 0.95f, 1.0f };
        constexpr glm::vec4 TitleColor{ 1.0f, 0.85f, 0.35f, 1.0f };
        constexpr glm::vec4 DimColor{ 0.65f, 0.65f, 0.65f, 1.0f };
        constexpr glm::vec4 WarningColor{ 1.0f, 0.4f, 0.4f, 1.0f };
        constexpr glm::vec4 GoodColor{ 0.45f, 0.95f, 0.5f, 1.0f };
        constexpr glm::vec4 FpsBackgroundColor{ 0.03f, 0.03f, 0.04f, 0.9f };

        constexpr double BytesPerMegabyte = 1024.0 * 1024.0;

        double ToMegabytes(uint64_t bytes)
        {
            return static_cast<double>(bytes) / BytesPerMegabyte;
        }
    }

    template <typename... Args>
    const std::string& StatsOverlay::Format(std::format_string<Args...> format, Args&&... args)
    {
        // Reuses the string's capacity; the reference is valid until the next Format call.
        m_Text.clear();
        std::format_to(std::back_inserter(m_Text), format, std::forward<Args>(args)...);
        return m_Text;
    }

    bool StatsOverlay::Begin(Renderer& renderer, glm::vec2& outputSize)
    {
        const nri::Extent2D outputExtent = renderer.getOutputSize();
        if (outputExtent.width == 0 || outputExtent.height == 0)
            return false;

        if (!m_Font)
            m_Font = Font::GetDefault();
        m_Renderer2D = renderer.getRenderer2D();

        // Output pixels, not a plane in front of the camera: the overlay used to be world-space quads at NDC depth 0.5,
        // which put it inside the scene in the ortho views (their depth range is thousands of units) and let float
        // precision near a far-from-origin camera bend the glyphs.
        outputSize = glm::vec2(static_cast<float>(outputExtent.width), static_cast<float>(outputExtent.height));
        m_Renderer2D->BeginScreenSpace(outputSize);
        return true;
    }

    void StatsOverlay::Draw(Renderer& renderer)
    {
        glm::vec2 outputSize;
        if (!Begin(renderer, outputSize))
            return;
        m_Cursor = Origin;

        DrawBasic(renderer);
        if (m_Detailed)
            DrawDetailed();
        m_Renderer2D->EndScreenSpace();
    }

    void StatsOverlay::DrawFps(Renderer& renderer)
    {
        const auto now = std::chrono::steady_clock::now();
        if (now >= m_FpsNextRead)
        {
            m_FpsFrameMs = Profiler::Get().GetFrameTime().Avg;
            m_FpsNextRead = now + std::chrono::milliseconds(250);
        }
        glm::vec2 outputSize;
        if (m_FpsFrameMs <= 0.0 || !Begin(renderer, outputSize))
            return;

        const double fps = 1000.0 / m_FpsFrameMs;
        const glm::vec4 color = fps >= 59.5 ? GoodColor : fps >= 29.5 ? TitleColor : WarningColor; // (59.5: what is shown as 60)
        const std::string rate = std::format("{:.0f} FPS", fps), time = std::format("{:.1f} ms", m_FpsFrameMs);
        const float rateWidth = MeasureText(rate), timeWidth = MeasureText(time);
        // Below the top right corner, where games keep the score and their buttons.
        const float right = outputSize.x - Origin.x - BackgroundPadding, top = 0.2f * outputSize.y;
        const float width = std::max(rateWidth, timeWidth);
        DrawPanel({ right - width - BackgroundPadding, top - BackgroundPadding }, { width + 2.0f * BackgroundPadding, 2.0f * LineStep + BackgroundPadding }, FpsBackgroundColor);
        DrawLabel(rate, { right - rateWidth, top }, color);
        DrawLabel(time, { right - timeWidth, top + LineStep }, color);
        m_Renderer2D->EndScreenSpace();
    }

    void StatsOverlay::DrawBasic(Renderer& renderer)
    {
        const Profiler& profiler = Profiler::Get();

        DrawLabelLine(Format("Nox Stats | {} | VSync {}", NOX_BUILD_CONFIG, renderer.getVSync() ? "ON" : "OFF"), TextColor);
        if (std::string_view(NOX_BUILD_CONFIG) == "Debug")
            DrawLabelLine("Debug build: not for performance numbers", WarningColor);

        const ProfileTiming frame = profiler.GetFrameTime();
        DrawLabelLine(Format("FPS {:.0f}", frame.Avg > 0.0 ? 1000.0 / frame.Avg : 0.0), TextColor);

        DrawTimingHeader("ms");
        DrawTimingRow("CPU", 0, profiler.GetCpuFrameTime());
        if (profiler.IsGpuTimingAvailable())
            DrawTimingRow("GPU", 0, profiler.GetGpuFrameTime());

        // RAM: this process / installed (SDL3). VRAM: device-local heaps, usage / budget the OS grants the process.
        const ProfileMemoryStats& memory = profiler.GetMemoryStats();
        uint64_t vramUsage = 0;
        uint64_t vramBudget = 0;
        for (const nri::MemoryHeapStats& heap : memory.Heaps)
        {
            if (!heap.deviceLocal)
                continue;
            vramUsage += heap.usage;
            vramBudget += heap.budget;
        }

        m_Cursor.y += SectionGap;
        DrawLabelLine(Format("RAM   {:.0f} / {} MB", ToMegabytes(memory.Process.WorkingSetBytes), SDL_GetSystemRAM()), TextColor);
        DrawLabelLine(Format("VRAM  {:.0f} / {:.0f} MB", ToMegabytes(vramUsage), ToMegabytes(vramBudget)), TextColor);
    }

    void StatsOverlay::DrawDetailed()
    {
        Profiler& profiler = Profiler::Get();

        // Two columns so both tables fit on screen: GPU passes, heaps and counters continue below the basic view;
        // the (longer) CPU scope table starts at the top, right of the first column.
        constexpr float TableWidth = DetailedNameColumnWidth + ValueColumnCount * ValueColumnWidth;
        const glm::vec2 secondColumn(Origin.x + TableWidth + 2.0f * BackgroundPadding + 2.0f * SectionGap, Origin.y);

        m_Cursor.y += SectionGap;
        if (profiler.IsGpuTimingAvailable())
        {
            profiler.GetGpuScopes(m_GpuScopes);
            DrawTimingHeader("GPU passes (ms)");
            for (const ProfileScopeStats& scope : m_GpuScopes)
                DrawTimingRow(scope.Name, scope.Depth, scope.Timing);
        }
        else
        {
            DrawLabelLine("GPU timestamp queries are not supported on this queue", DimColor);
        }

        const ProfileMemoryStats& memory = profiler.GetMemoryStats();
        m_Cursor.y += SectionGap;
        for (size_t heapIndex = 0; heapIndex < memory.Heaps.size(); ++heapIndex)
        {
            const nri::MemoryHeapStats& heap = memory.Heaps[heapIndex];
            DrawLabelLine(Format("{} heap {}: {:.0f} / {:.0f} MB, {} allocations ({:.0f} in {:.0f} MB of blocks)",
                                 heap.deviceLocal ? "VRAM" : "Host", heapIndex, ToMegabytes(heap.usage), ToMegabytes(heap.budget),
                                 heap.allocationCount, ToMegabytes(heap.allocationBytes), ToMegabytes(heap.blockBytes)), TextColor);
        }
        if (!memory.Heaps.empty() && !memory.BudgetFromDriver)
            DrawLabelLine("VK_EXT_memory_budget unavailable: estimated", DimColor);

        // What the engine holds of that budget: committed is what the category occupies, used what is live inside it
        // (a geometry stream keeps capacity beyond its ranges). Over budget is shown, never enforced (soft budget).
        if (!memory.Categories.empty())
        {
            m_Cursor.y += SectionGap;
            DrawLabelLine("VRAM by category (committed / used / budget MB)", DimColor);
            for (const MemoryCategoryStats& category : memory.Categories)
            {
                const bool overBudget = category.Budget > 0 && category.Committed > category.Budget;
                DrawLabelLine(Format("  {:<12} {:6.0f} {:6.0f} {:6.0f}{}", category.Name, ToMegabytes(category.Committed),
                                     ToMegabytes(category.Used), ToMegabytes(category.Budget), overBudget ? "  OVER" : ""),
                              overBudget ? WarningColor : TextColor);
            }
        }

        profiler.GetCounters(m_Counters);
        if (!m_Counters.empty())
        {
            m_Cursor.y += SectionGap;
            for (const ProfileCounterStats& counter : m_Counters)
                DrawLabelLine(Format("{}   {:.0f}", counter.Name, counter.Value), TextColor);
        }

        // Audio (Unreal's stat audio): voices real / virtual against the budget, the mixer thread's block time against its deadline.
        if (AudioEngine::IsAvailable())
        {
            const AudioStats audio = AudioEngine::GetStats();
            m_Cursor.y += SectionGap;
            DrawLabelLine(Format("Audio  {} voices: {} real / {} virtual (budget {}), {} streaming", audio.Voices, audio.RealVoices,
                                 audio.VirtualVoices, audio.MaxRealVoices, audio.StreamingVoices),
                          audio.RealVoices >= audio.MaxRealVoices && audio.MaxRealVoices > 0 ? WarningColor : TextColor);
            const bool late = audio.MixBlockMaxMilliseconds > audio.BlockMilliseconds;
            DrawLabelLine(Format("Mixer  {:.2f} ms avg, {:.2f} max per {:.2f} ms block | {} underruns, {} stream starvations",
                                 audio.MixBlockMilliseconds, audio.MixBlockMaxMilliseconds, audio.BlockMilliseconds, audio.Underruns,
                                 audio.StreamStarvations), late || audio.Underruns > 0 ? WarningColor : TextColor);
            const AudioEngine::ReflectionStats reflections = AudioEngine::GetReflectionStats();
            if (reflections.Voices > 0 || reflections.PathingVoices > 0 || reflections.ListenerReverb)
                DrawLabelLine(Format("Acoustics  {} reflection voices, {} pathing, listener reverb {} | {:.1f} ms per run", reflections.Voices,
                                     reflections.PathingVoices, reflections.ListenerReverb ? "on" : "off", reflections.Milliseconds), TextColor);
        }

        m_Cursor = secondColumn;
        profiler.GetCpuScopes(m_CpuScopes);
        DrawTimingHeader("CPU scopes (ms)");
        for (const ProfileScopeStats& scope : m_CpuScopes)
            DrawTimingRow(scope.Name, scope.Depth, scope.Timing);
    }

    glm::mat4 StatsOverlay::PixelTransform(const glm::vec2& pixel, const glm::vec2& pixelScale) const
    {
        // Screen-space pixels (y down). Local x maps to screen right, local y to screen up (Renderer2D quads and glyphs are y-up).
        return glm::mat4(glm::vec4(pixelScale.x, 0.0f, 0.0f, 0.0f),
                         glm::vec4(0.0f, -pixelScale.y, 0.0f, 0.0f),
                         glm::vec4(0.0f, 0.0f, 1.0f, 0.0f),
                         glm::vec4(pixel.x, pixel.y, 0.0f, 1.0f));
    }

    float StatsOverlay::MeasureText(std::string_view text) const
    {
        // Same advance/kerning rules as Renderer2D::DrawString for single-line text.
        const auto& fontGeometry = m_Font->GetMSDFData()->FontGeometry;
        const auto& metrics = fontGeometry.getMetrics();
        const double fsScale = 1.0 / (metrics.ascenderY - metrics.descenderY);

        double width = 0.0;
        for (size_t i = 0; i < text.size(); ++i)
        {
            const char character = text[i];
            auto glyph = fontGeometry.getGlyph(character);
            if (!glyph)
                glyph = fontGeometry.getGlyph('?');
            if (!glyph)
                break;

            double advance = glyph->getAdvance();
            if (i + 1 < text.size())
                fontGeometry.getAdvance(advance, character, text[i + 1]);
            width += fsScale * advance;
        }
        return static_cast<float>(width) * TextPixelHeight;
    }

    void StatsOverlay::DrawPanel(const glm::vec2& pixel, const glm::vec2& size, const glm::vec4& color)
    {
        // Renderer2D quads are centered unit quads.
        m_Renderer2D->DrawQuad(PixelTransform(pixel + size * 0.5f, size), color);
    }

    void StatsOverlay::DrawLabel(std::string_view text, const glm::vec2& pixel, const glm::vec4& color)
    {
        // DrawString places the first baseline at the transform origin; 1 glyph unit = ascender-to-descender height.
        const auto& metrics = m_Font->GetMSDFData()->FontGeometry.getMetrics();
        const float ascent = static_cast<float>(metrics.ascenderY / (metrics.ascenderY - metrics.descenderY));
        const glm::vec2 baseline = pixel + glm::vec2(0.0f, ascent * TextPixelHeight);

        m_Renderer2D->DrawString(std::string(text), m_Font, PixelTransform(baseline, glm::vec2(TextPixelHeight)), Renderer2D::TextParams{ color });
    }

    void StatsOverlay::DrawLabelLine(std::string_view text, const glm::vec4& color)
    {
        DrawPanel(m_Cursor - glm::vec2(BackgroundPadding, 0.0f), glm::vec2(MeasureText(text) + 2.0f * BackgroundPadding, LineStep), BackgroundColor);
        DrawLabel(text, m_Cursor + glm::vec2(0.0f, (LineStep - TextPixelHeight) * 0.5f), color);
        m_Cursor.y += LineStep;
    }

    void StatsOverlay::DrawTimingHeader(std::string_view title)
    {
        constexpr std::array<std::string_view, ValueColumnCount> ColumnNames = { "last", "avg", "min", "max" };
        const float nameColumnWidth = m_Detailed ? DetailedNameColumnWidth : BasicNameColumnWidth;
        const float tableWidth = nameColumnWidth + ValueColumnCount * ValueColumnWidth;
        const float textOffsetY = (LineStep - TextPixelHeight) * 0.5f;

        DrawPanel(m_Cursor - glm::vec2(BackgroundPadding, 0.0f), glm::vec2(tableWidth + 2.0f * BackgroundPadding, LineStep), BackgroundColor);
        DrawLabel(title, m_Cursor + glm::vec2(0.0f, textOffsetY), TitleColor);
        for (int column = 0; column < ValueColumnCount; ++column)
        {
            const float columnRight = m_Cursor.x + nameColumnWidth + static_cast<float>(column + 1) * ValueColumnWidth;
            DrawLabel(ColumnNames[column], glm::vec2(columnRight - MeasureText(ColumnNames[column]), m_Cursor.y + textOffsetY), TitleColor);
        }
        m_Cursor.y += LineStep;
    }

    void StatsOverlay::DrawTimingRow(std::string_view name, uint32_t depth, const ProfileTiming& timing)
    {
        const float nameColumnWidth = m_Detailed ? DetailedNameColumnWidth : BasicNameColumnWidth;
        const float tableWidth = nameColumnWidth + ValueColumnCount * ValueColumnWidth;
        const float textOffsetY = (LineStep - TextPixelHeight) * 0.5f;

        // Rows share one background width so columns read as a table; values are right-aligned per column.
        DrawPanel(m_Cursor - glm::vec2(BackgroundPadding, 0.0f), glm::vec2(tableWidth + 2.0f * BackgroundPadding, LineStep), BackgroundColor);
        DrawLabel(name, m_Cursor + glm::vec2(static_cast<float>(depth) * DepthIndent, textOffsetY), TextColor);

        const std::array<double, ValueColumnCount> values = { timing.Last, timing.Avg, timing.Min, timing.Max };
        for (int column = 0; column < ValueColumnCount; ++column)
        {
            const std::string& text = Format("{:.2f}", values[column]);
            const float columnRight = m_Cursor.x + nameColumnWidth + static_cast<float>(column + 1) * ValueColumnWidth;
            DrawLabel(text, glm::vec2(columnRight - MeasureText(text), m_Cursor.y + textOffsetY), TextColor);
        }
        m_Cursor.y += LineStep;
    }
}
