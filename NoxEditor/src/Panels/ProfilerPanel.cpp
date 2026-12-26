#include "ProfilerPanel.h"
#include "Panels/PanelSplit.h"
#include <NoxUI/Rendering/UIFont.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <string_view>
#include <tuple>
#include <unordered_map>

#include <SDL3/SDL_keyboard.h>

#include "NoxCore/Renderer/Font.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UISvgIcons.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UICheckBox.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UIDropdown.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include "NoxCore/Utils/Utils.h"

namespace Nox
{
    using State = ProfilerPanel::State;

    namespace
    {
        constexpr double kNsPerMs = 1'000'000.0;
        constexpr double kMinViewNs = 10'000.0;
        constexpr double kMaxViewNs = 2'000'000'000.0;
        constexpr int64_t kGpuSpillNs = 200'000'000; // a frame's GPU work is looked for this far past its end
        constexpr float kLaneLabelWidth = 170.0f;
        constexpr float kRow = 20.0f;
        constexpr float kText = 13.0f;
        constexpr float kTableRow = 24.0f;

        glm::vec4 Token(const NoxUI::UITheme& theme, const char* name, const NoxUI::UIColor& fallback)
        {
            const NoxUI::UIColor c = theme.GetToken(name, fallback);
            return { c.r, c.g, c.b, c.a };
        }

        // A stable colour per scope (Tracy and Insights colour by name the same way), one of six of the theme's (ProfilerScope1..6:
        // Success, Warning, Danger, AxisX, AxisZ, AxisW at 40 % on the work area); waits are ProfilerWait.
        glm::vec4 ScopeColor(uint32_t scopeId, bool isWait)
        {
            if (isWait)
                return NoxUI::ThemeColor("ProfilerWait", { 0.25f, 0.27f, 0.33f, 1.0f });
            static constexpr NoxUI::UIThemeToken kScopes[6] = {
                { "ProfilerScope1", { 0.36f, 0.51f, 0.34f, 1.0f } }, { "ProfilerScope2", { 0.54f, 0.48f, 0.34f, 1.0f } },
                { "ProfilerScope3", { 0.54f, 0.30f, 0.33f, 1.0f } }, { "ProfilerScope4", { 0.54f, 0.35f, 0.36f, 1.0f } },
                { "ProfilerScope5", { 0.30f, 0.46f, 0.55f, 1.0f } }, { "ProfilerScope6", { 0.43f, 0.42f, 0.55f, 1.0f } } };
            const uint32_t hash = (scopeId + 1u) * 2654435761u;
            return kScopes[(hash >> 7) % 6u].Get();
        }

        double NiceStep(double minimum)
        {
            const double power = std::pow(10.0, std::floor(std::log10(minimum)));
            for (double factor : { 1.0, 2.0, 5.0, 10.0 })
                if (factor * power >= minimum)
                    return factor * power;
            return 10.0 * power;
        }

        std::string FormatDuration(double ns)
        {
            const double magnitude = std::abs(ns);
            if (magnitude >= 1'000'000.0)
                return std::format("{:.2f} ms", ns / kNsPerMs);
            if (magnitude >= 1'000.0)
                return std::format("{:.1f} us", ns / 1'000.0);
            return std::format("{:.0f} ns", ns);
        }

        bool ContainsCaseInsensitive(std::string_view text, std::string_view pattern)
        {
            if (pattern.empty())
                return true;
            const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
            return std::search(text.begin(), text.end(), pattern.begin(), pattern.end(), [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
        }

        void FrameSpan(const TimelineFrame& frame, int64_t& start, int64_t& end)
        {
            start = frame.StartNs;
            end = frame.EndNs;
            for (const TimelineScope& scope : frame.Gpu)
            {
                start = std::min(start, scope.StartNs);
                end = std::max(end, scope.EndNs);
            }
        }

        const char* GpuQueueName(uint32_t lane)
        {
            return lane == 2 ? "GPU, transfer queue" : lane == 1 ? "GPU, async compute queue" : "GPU, graphics queue";
        }

        // The frame-time graph (fixed slots, newest on the right) or the memory graph under it.
        class FrameGraph final : public NoxUI::UIElement
        {
        public:
            FrameGraph(std::shared_ptr<State> state, bool memory) : m_State(std::move(state)), m_Memory(memory)
            {
                HitTestMode = NoxUI::UIHitTestMode::Self;
                WidthMode = NoxUI::UISizeMode::Fill;
                HeightMode = NoxUI::UISizeMode::Fixed;
                FixedSize = { 0.0f, memory ? 46.0f : 80.0f };
            }
            bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
            {
                const int32_t index = IndexAt(e.Position.x);
                if (index < 0)
                {
                    Tooltip.clear();
                    return true;
                }
                const TimelineFrame& f = m_State->Frame(static_cast<uint32_t>(index));
                if (m_Memory)
                    Tooltip = f.VramMB >= 0.0f ? std::format("Frame {}\nVRAM: {:.0f} MB\nRAM: {:.0f} MB", f.Number, f.VramMB, f.RamMB) : std::string();
                else
                {
                    Tooltip = std::format("Frame {}\nFrame: {:.2f} ms\nCPU: {:.2f} ms", f.Number, static_cast<double>(f.EndNs - f.StartNs) / kNsPerMs, f.CpuMs);
                    if (f.GpuMs >= 0.0)
                        Tooltip += std::format("\nGPU: {:.2f} ms", f.GpuMs);
                    if (f.VramMB >= 0.0f)
                        Tooltip += std::format("\nVRAM {:.0f} MB, RAM {:.0f} MB", f.VramMB, f.RamMB);
                    Tooltip += "\nClick: show this frame";
                }
                return true;
            }
            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1 || m_Memory)
                    return false;
                if (const int32_t index = IndexAt(e.Position.x); index >= 0)
                {
                    m_State->Follow = false;
                    m_State->SelectFrame(static_cast<uint32_t>(index));
                }
                return true;
            }

        protected:
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect b = GetBounds();
                d.AddRoundedRect({ b.Min.x, b.Min.y }, { b.Max.x, b.Max.y }, Token(theme, "ProfilerBackground", { 0.12f, 0.14f, 0.19f, 1.0f }));
                const uint32_t count = m_State->FrameCount();
                const float slot = b.Width() / static_cast<float>(m_State->FrameSlots());
                d.PushClipRect({ b.Min.x, b.Min.y }, { b.Max.x, b.Max.y });
                if (m_Memory)
                    PaintMemory(d, theme, b, count, slot);
                else
                    PaintFrames(d, theme, b, count, slot);
                d.PopClipRect();
            }

        private:
            int32_t IndexAt(float x) const
            {
                const NoxUI::UIRect b = GetBounds();
                const uint32_t count = m_State->FrameCount();
                if (count == 0)
                    return -1;
                const float slot = b.Width() / static_cast<float>(m_State->FrameSlots());
                const int32_t index = static_cast<int32_t>(count) - 1 - static_cast<int32_t>((b.Max.x - x) / slot);
                return index >= 0 && index < static_cast<int32_t>(count) ? index : -1;
            }

            void PaintFrames(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme, const NoxUI::UIRect& b, uint32_t count, float slot)
            {
                double maxMs = 1000.0 / 30.0;
                for (uint32_t i = 0; i < count; ++i)
                {
                    const TimelineFrame& f = m_State->Frame(i);
                    maxMs = std::max({ maxMs, static_cast<double>(f.EndNs - f.StartNs) / kNsPerMs, f.GpuMs });
                }
                maxMs *= 1.05;
                const auto toY = [&](double ms) { return b.Max.y - static_cast<float>(std::min(ms / maxMs, 1.0)) * b.Height(); };
                for (double reference : { 1000.0 / 60.0, 1000.0 / 30.0 })
                {
                    const float y = toY(reference);
                    d.AddRoundedRect({ b.Min.x, y }, { b.Max.x, y + 1.0f }, NoxUI::ThemeColor("ProfilerFrameLine", { 0.18f, 0.21f, 0.26f, 1.0f }));
                    d.AddText(reference < 20.0 ? "60 fps" : "30 fps", nullptr, { b.Min.x + 4.0f, y - 15.0f }, kText, NoxUI::ThemeColor("ProfilerFrameLineText", { 0.44f, 0.48f, 0.55f, 1.0f }));
                }
                const glm::vec4 good = Token(theme, "ProfilerFrameGood", { 0.53f, 0.85f, 0.42f, 1.0f });
                const glm::vec4 slow = Token(theme, "ProfilerFrameSlow", { 1.0f, 0.80f, 0.40f, 1.0f });
                const glm::vec4 bad = Token(theme, "ProfilerFrameBad", { 1.0f, 0.40f, 0.40f, 1.0f });
                const glm::vec4 gpu = Token(theme, "ProfilerGpu", { 0.42f, 0.80f, 1.0f, 1.0f });
                const int32_t selected = m_State->HasSelection ? m_State->FindFrame(m_State->SelectedFrame) : -1;
                for (uint32_t i = 0; i < count; ++i)
                {
                    const TimelineFrame& f = m_State->Frame(i);
                    const double ms = static_cast<double>(f.EndNs - f.StartNs) / kNsPerMs;
                    const float x0 = b.Max.x - static_cast<float>(count - i) * slot;
                    const float x1 = x0 + std::max(slot - 1.0f, 1.0f);
                    d.AddRoundedRect({ x0, toY(ms) }, { x1, b.Max.y }, ms <= 1000.0 / 60.0 + 0.1 ? good : ms <= 1000.0 / 30.0 + 0.1 ? slow : bad);
                    if (f.GpuMs >= 0.0)
                    {
                        const float y = toY(f.GpuMs);
                        d.AddRoundedRect({ x0, y - 1.0f }, { x1 + 1.0f, y + 1.0f }, gpu);
                    }
                    if (static_cast<int32_t>(i) == selected)
                        d.AddRoundedRect({ x0 - 1.0f, b.Min.y }, { x1 + 1.0f, b.Max.y }, glm::vec4(0.0f), glm::vec4(0.0f), 1.0f, NoxUI::ThemeColor("ProfilerFrameSelection", { 1.0f, 0.98f, 0.93f, 1.0f }));
                }
            }

            void PaintMemory(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme, const NoxUI::UIRect& b, uint32_t count, float slot)
            {
                float maxMB = 0.0f;
                for (uint32_t i = 0; i < count; ++i)
                    maxMB = std::max({ maxMB, m_State->Frame(i).VramMB, m_State->Frame(i).RamMB });
                if (maxMB <= 0.0f)
                {
                    d.AddText("No memory figures yet", nullptr, { b.Min.x + 4.0f, b.Min.y + 4.0f }, kText, NoxUI::ThemeColor("ProfilerEmptyText", { 0.44f, 0.48f, 0.55f, 1.0f }));
                    return;
                }
                maxMB *= 1.1f;
                const glm::vec4 colors[2] = { Token(theme, "ProfilerVram", { 0.42f, 0.80f, 1.0f, 1.0f }), Token(theme, "ProfilerRam", { 0.83f, 0.75f, 1.0f, 1.0f }) };
                for (int series = 0; series < 2; ++series)
                    for (uint32_t i = 0; i < count; ++i)
                    {
                        const float mb = series == 0 ? m_State->Frame(i).VramMB : m_State->Frame(i).RamMB;
                        if (mb < 0.0f)
                            continue;
                        const float x = b.Max.x - (static_cast<float>(count - i) - 0.5f) * slot;
                        const float y = b.Max.y - std::min(mb / maxMB, 1.0f) * (b.Height() - 2.0f);
                        d.AddRoundedRect({ x - std::max(slot * 0.5f, 0.75f), y - 1.0f }, { x + std::max(slot * 0.5f, 0.75f), y + 1.0f }, colors[series]);
                    }
                d.AddText(std::format("{:.0f} MB", maxMB), nullptr, { b.Min.x + 4.0f, b.Min.y + 1.0f }, kText, NoxUI::ThemeColor("ProfilerFrameLineText", { 0.44f, 0.48f, 0.55f, 1.0f }));
                const float ramWidth = NoxUI::UILabel::MeasureText("RAM", nullptr, kText).x;
                d.AddText("RAM", nullptr, { b.Max.x - 6.0f - ramWidth, b.Min.y + 1.0f }, kText, colors[1]);
                d.AddText("VRAM", nullptr, { b.Max.x - 14.0f - ramWidth - NoxUI::UILabel::MeasureText("VRAM", nullptr, kText).x, b.Min.y + 1.0f }, kText, colors[0]);
            }

            std::shared_ptr<State> m_State;
            bool m_Memory = false;
        };

        // The picked frame's timeline: GPU tracks, then the main thread, then the other threads; one row per scope depth.
        class Timeline final : public NoxUI::UIElement
        {
        public:
            explicit Timeline(std::shared_ptr<State> state) : m_State(std::move(state))
            {
                HitTestMode = NoxUI::UIHitTestMode::Self;
                WidthMode = NoxUI::UISizeMode::Fill;
                HeightMode = NoxUI::UISizeMode::Fill;
                ClipChildren = true;
            }

            bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Modifiers & NoxUI::UIMod::Shift)
                {
                    m_ScrollY = std::max(0.0f, m_ScrollY - e.ScrollDelta.y * 40.0f); // Shift+wheel: up / down through the lanes
                    return true;
                }
                State& s = *m_State;
                if (s.ViewDurationNs <= 0.0)
                    return true;
                const double anchor = ToNs(e.Position.x);
                const double duration = std::clamp(s.ViewDurationNs * std::pow(1.25, -static_cast<double>(e.ScrollDelta.y)), kMinViewNs, kMaxViewNs);
                s.ViewStartNs = anchor - (anchor - s.ViewStartNs) * (duration / s.ViewDurationNs);
                s.ViewDurationNs = duration;
                s.Follow = false;
                return true;
            }
            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
            {
                m_Dragging = true;
                m_Moved = false;
                m_Last = e.Position;
                m_PressButton = e.Button;
                return true;
            }
            bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
            {
                if (m_Dragging)
                {
                    const float dx = e.Position.x - m_Last.x;
                    if (std::abs(e.Position.x - m_Last.x) + std::abs(e.Position.y - m_Last.y) > 0.0f)
                        m_Moved = m_Moved || std::abs(dx) > 1.0f;
                    if (m_Moved && m_State->ViewDurationNs > 0.0)
                    {
                        m_State->ViewStartNs -= static_cast<double>(dx / TrackWidth()) * m_State->ViewDurationNs;
                        m_State->Follow = false;
                    }
                    m_ScrollY = std::max(0.0f, m_ScrollY - (e.Position.y - m_Last.y));
                    m_Last = e.Position;
                }
                m_Pointer = e.Position;
                UpdateHover();
                return true;
            }
            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                const bool click = m_Dragging && !m_Moved && e.Button == 1 && m_PressButton == 1;
                m_Dragging = false;
                if (click)
                {
                    // A group's header row: fold or open the group.
                    for (const auto& [y0, y1, group] : m_HeaderRows)
                        if (e.Position.y >= y0 && e.Position.y < y1)
                        {
                            bool& folded = m_State->FoldedGroups[group];
                            folded = !folded;
                            return true;
                        }
                }
                if (!click || !m_Hovered.Valid)
                    return true;
                const auto now = std::chrono::steady_clock::now();
                if (now - m_LastClick < std::chrono::milliseconds(350))
                {
                    const double duration = std::max(static_cast<double>(m_Hovered.EndNs - m_Hovered.StartNs), kMinViewNs);
                    m_State->ViewStartNs = static_cast<double>(m_Hovered.StartNs) - duration * 0.1;
                    m_State->ViewDurationNs = duration * 1.2;
                    m_State->Follow = false;
                }
                else
                    m_State->HighlightScope = m_Hovered.ScopeId;
                m_LastClick = now;
                return true;
            }

        protected:
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override;

        private:
            float TrackX() const { return GetBounds().Min.x + kLaneLabelWidth; }
            float TrackWidth() const { return std::max(GetBounds().Width() - kLaneLabelWidth, 1.0f); }
            double ToNs(float x) const { return m_State->ViewStartNs + static_cast<double>((x - TrackX()) / TrackWidth()) * m_State->ViewDurationNs; }
            float ToX(double ns) const { return TrackX() + static_cast<float>((ns - m_State->ViewStartNs) / m_State->ViewDurationNs) * TrackWidth(); }
            void UpdateHover()
            {
                Tooltip.clear();
                if (!m_Hovered.Valid)
                    return;
                const State::ScopeDetails details = m_State->Scope(m_Hovered.ScopeId);
                Tooltip = std::string(details.Name) + "\nDuration: " + FormatDuration(static_cast<double>(m_Hovered.EndNs - m_Hovered.StartNs)) +
                          "\nStart: " + FormatDuration(static_cast<double>(m_Hovered.StartNs - m_Hovered.FrameStartNs)) + " after frame " +
                          std::to_string(m_Hovered.FrameNumber) + " began\n" + m_Hovered.Where + ", depth " + std::to_string(m_Hovered.Depth);
                if (details.File[0] != '\0')
                {
                    std::string_view file(details.File);
                    if (const size_t slash = file.find_last_of("/\\"); slash != std::string_view::npos)
                        file.remove_prefix(slash + 1);
                    Tooltip += "\n" + std::string(details.Function) + "  " + std::string(file) + ":" + std::to_string(details.Line);
                }
                Tooltip += "\nClick: mark it; double-click: zoom to it";
            }

            struct Hovered
            {
                bool Valid = false;
                uint32_t ScopeId = 0, Depth = 0;
                int64_t StartNs = 0, EndNs = 0, FrameStartNs = 0;
                uint64_t FrameNumber = 0;
                std::string Where;
            };
            std::shared_ptr<State> m_State;
            bool m_Dragging = false, m_Moved = false;
            int m_PressButton = 0;
            NoxUI::UIVec2 m_Last{ 0.0f }, m_Pointer{ -1.0f };
            float m_ScrollY = 0.0f;
            Hovered m_Hovered;
            std::vector<std::tuple<float, float, std::string>> m_HeaderRows; // (top, bottom, group) of last paint's group headers
            std::chrono::steady_clock::time_point m_LastClick{};
        };

        // A thread's group: its name without the " <n>" the job system numbers its workers with ("Nox Worker 3" -> "Nox Worker").
        std::string ThreadGroup(const std::string& name)
        {
            const size_t space = name.find_last_of(' ');
            if (space == std::string::npos || space + 1 >= name.size())
                return std::string();
            for (size_t i = space + 1; i < name.size(); ++i)
                if (!std::isdigit(static_cast<unsigned char>(name[i])))
                    return std::string();
            return name.substr(0, space);
        }

        void Timeline::OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme)
        {
            const NoxUI::UIRect b = GetBounds();
            State& s = *m_State;
            d.AddRoundedRect({ b.Min.x, b.Min.y }, { b.Max.x, b.Max.y }, Token(theme, "ProfilerBackground", { 0.12f, 0.14f, 0.19f, 1.0f }));
            const glm::vec4 text = NoxUI::ThemeColor("ProfilerText", { 1.0f, 0.98f, 0.93f, 1.0f });
            const glm::vec4 dim = NoxUI::ThemeColor("TextMuted", { 0.44f, 0.48f, 0.55f, 1.0f });
            const glm::vec4 faint = NoxUI::ThemeColor("TextFaint", { 0.28f, 0.31f, 0.37f, 1.0f });
            const glm::vec4 line = NoxUI::ThemeColor("Border", { 0.18f, 0.21f, 0.26f, 1.0f });
            const uint32_t frameCount = s.FrameCount();
            const int32_t selected = s.HasSelection ? s.FindFrame(s.SelectedFrame) : -1;
            m_Hovered.Valid = false;
            m_HeaderRows.clear();
            if (frameCount == 0 || selected < 0 || s.ViewDurationNs <= 0.0)
            {
                d.AddText(s.Capture ? "The capture has no frames here." : s.Source == ProfilerPanel::FrameSource::Spikes ? "No frame above the spike threshold yet."
                          : s.Paused ? "Paused with no frame kept." : "Waiting for frames", nullptr, { b.Min.x + 12.0f, b.Min.y + 12.0f }, 13.0f, dim);
                return;
            }
            const TimelineFrame& selectedFrame = s.Frame(static_cast<uint32_t>(selected));
            const double viewEnd = s.ViewStartNs + s.ViewDurationNs;
            std::vector<const TimelineFrame*> frames;
            for (uint32_t i = 0; i < frameCount; ++i)
            {
                const TimelineFrame& f = s.Frame(i);
                if (static_cast<double>(f.EndNs + kGpuSpillNs) >= s.ViewStartNs && static_cast<double>(f.StartNs - kGpuSpillNs) <= viewEnd)
                    frames.push_back(&f);
            }

            const uint32_t threadCount = s.ThreadCount();
            std::vector<uint32_t> laneDepth(threadCount, 0);
            constexpr uint32_t kGpuTracks = 3;
            static constexpr const char* kGpuTrackNames[kGpuTracks] = { "GPU", "GPU Async Compute", "GPU Transfer" };
            uint32_t gpuDepth[kGpuTracks] = {};
            bool hasGpu[kGpuTracks] = {};
            const auto gpuTrack = [](const TimelineScope& scope) { return std::min(scope.Lane, kGpuTracks - 1); };
            const auto gpuRow = [&](const TimelineScope& scope) { return gpuTrack(scope) == 1 && scope.Depth > 0 ? scope.Depth - 1 : scope.Depth; };
            for (const TimelineFrame* f : frames)
            {
                for (const TimelineScope& scope : f->Cpu)
                    if (scope.Lane < threadCount)
                        laneDepth[scope.Lane] = std::max(laneDepth[scope.Lane], scope.Depth);
                for (const TimelineScope& scope : f->Gpu)
                {
                    gpuDepth[gpuTrack(scope)] = std::max(gpuDepth[gpuTrack(scope)], gpuRow(scope));
                    hasGpu[gpuTrack(scope)] = true;
                }
            }

            // The tracks top to bottom: the GPU queues, the main thread, threads of no group, then each group (Unity's CPU Timeline
            // groups its job threads the same way): its header, then its threads -- or, folded, one row with their outer scopes.
            struct Track
            {
                std::string Name;
                int Gpu = -1;                 // a GPU queue
                std::vector<uint32_t> Lanes;  // the thread (or a folded group's threads)
                uint32_t Rows = 1;
                bool Header = false, Folded = false, Indented = false;
                std::string Group;
                float Top = 0.0f;
            };
            std::vector<Track> tracks;
            for (uint32_t track = 0; track < kGpuTracks; ++track)
                if (hasGpu[track])
                    tracks.push_back({ kGpuTrackNames[track], static_cast<int>(track), {}, gpuDepth[track] + 1 });
            std::vector<uint32_t> loose;
            std::vector<std::pair<std::string, std::vector<uint32_t>>> groups;
            for (uint32_t lane = 0; lane < threadCount; ++lane)
            {
                const std::string& name = s.ThreadName(lane);
                if (name == "Main Thread")
                {
                    tracks.push_back({ name, -1, { lane }, laneDepth[lane] + 1 });
                    continue;
                }
                const std::string group = ThreadGroup(name);
                auto found = std::find_if(groups.begin(), groups.end(), [&](const auto& entry) { return entry.first == group; });
                if (group.empty())
                    loose.push_back(lane);
                else if (found == groups.end())
                    groups.push_back({ group, { lane } });
                else
                    found->second.push_back(lane);
            }
            for (auto it = groups.begin(); it != groups.end();)
            {
                if (it->second.size() < 2) // (one thread of its name is not a group)
                {
                    loose.push_back(it->second.front());
                    it = groups.erase(it);
                }
                else
                    ++it;
            }
            for (uint32_t lane : loose)
                tracks.push_back({ s.ThreadName(lane), -1, { lane }, laneDepth[lane] + 1 });
            for (const auto& [group, lanes] : groups)
            {
                const bool folded = s.FoldedGroups[group];
                Track header{ group, -1, lanes, 1, true, folded };
                header.Group = group;
                tracks.push_back(header);
                if (!folded)
                    for (uint32_t lane : lanes)
                    {
                        Track thread{ s.ThreadName(lane), -1, { lane }, laneDepth[lane] + 1 };
                        thread.Indented = true;
                        tracks.push_back(thread);
                    }
            }

            constexpr float kPad = 4.0f;
            float y = kRow + kPad; // (under the ruler)
            for (Track& track : tracks)
            {
                track.Top = y;
                y += static_cast<float>(track.Rows) * kRow + kPad * 2.0f;
            }
            m_ScrollY = std::clamp(m_ScrollY, 0.0f, std::max(0.0f, y - b.Height()));
            const float top = b.Min.y - m_ScrollY;
            const float trackX = TrackX(), trackWidth = TrackWidth();

            d.PushClipRect({ b.Min.x, b.Min.y }, { b.Max.x, b.Max.y });
            const glm::vec4 laneFill = Token(theme, "ProfilerCpuLane", { 0.14f, 0.16f, 0.21f, 1.0f });
            const glm::vec4 gpuFills[kGpuTracks] = { Token(theme, "ProfilerGpuLane", { 0.14f, 0.16f, 0.21f, 1.0f }),
                                                     Token(theme, "ProfilerComputeLane", { 0.14f, 0.16f, 0.21f, 1.0f }),
                                                     Token(theme, "ProfilerTransferLane", { 0.14f, 0.16f, 0.21f, 1.0f }) };
            // The lanes: flat fills with a line between tracks; the names in the column at the left (a group's with its chevron and count).
            d.PushClipRect({ b.Min.x, b.Min.y + kRow }, { b.Max.x, b.Max.y });
            for (const Track& track : tracks)
            {
                const float y0 = top + track.Top - kPad, y1 = y0 + static_cast<float>(track.Rows) * kRow + kPad * 2.0f;
                if (y1 < b.Min.y || y0 > b.Max.y)
                    continue;
                d.AddRoundedRect({ trackX, y0 }, { b.Max.x, y1 }, track.Gpu >= 0 ? gpuFills[track.Gpu] : laneFill);
                d.AddRoundedRect({ b.Min.x, y1 - 1.0f }, { b.Max.x, y1 }, line);
                d.PushClipRect({ b.Min.x, y0 }, { trackX - 4.0f, y1 });
                const float textY = y0 + kPad + 3.0f;
                if (track.Header)
                {
                    NoxUI::UISvgIcons::Get().Draw(d, track.Folded ? "lucide:chevron-right" : "lucide:chevron-down", { b.Min.x + 8.0f, textY }, { b.Min.x + 22.0f, textY + 14.0f }, dim);
                    d.AddText(track.Name, nullptr, { b.Min.x + 26.0f, textY }, kText, text);
                    d.AddText(std::to_string(track.Lanes.size()), nullptr, { b.Min.x + 32.0f + NoxUI::UILabel::MeasureText(track.Name, nullptr, kText).x, textY }, kText, dim);
                    m_HeaderRows.emplace_back(y0, y1, track.Group);
                }
                else
                    d.AddText(track.Name, nullptr, { b.Min.x + (track.Indented ? 26.0f : 12.0f), textY }, kText, dim);
                d.PopClipRect();
            }
            d.PopClipRect();
            d.AddRoundedRect({ trackX - 1.0f, b.Min.y }, { trackX, b.Max.y }, line);

            d.PushClipRect({ trackX, b.Min.y }, { trackX + trackWidth, b.Max.y });
            // Ruler: time from the picked frame's start; each kept frame's start as a line with its number.
            const double step = NiceStep(s.ViewDurationNs * 90.0 / std::max(trackWidth, 1.0f));
            const double origin = static_cast<double>(selectedFrame.StartNs);
            for (double tick = std::ceil((s.ViewStartNs - origin) / step) * step; origin + tick <= viewEnd; tick += step)
            {
                const float x = ToX(origin + tick);
                d.AddRoundedRect({ x, b.Min.y + kRow - 5.0f }, { x + 1.0f, b.Min.y + kRow }, faint);
                d.AddText(FormatDuration(tick), nullptr, { x + 3.0f, b.Min.y + 2.0f }, kText, dim);
            }
            d.AddRoundedRect({ trackX, b.Min.y + kRow - 1.0f }, { trackX + trackWidth, b.Min.y + kRow }, line);
            d.PushClipRect({ trackX, b.Min.y + kRow }, { trackX + trackWidth, b.Max.y });
            for (const TimelineFrame* f : frames)
            {
                const float x = ToX(static_cast<double>(f->StartNs));
                const bool isSelected = f == &selectedFrame;
                d.AddRoundedRect({ x, b.Min.y + kRow }, { x + 1.0f, b.Max.y }, isSelected ? dim : line);
                d.AddText(std::format("Frame {}", f->Number), nullptr, { x + 4.0f, b.Min.y + kRow + 1.0f }, kText, isSelected ? text : dim);
            }

            const bool pointerIn = b.Contains(m_Pointer);
            const glm::vec4 scopeText = NoxUI::ThemeColor("ProfilerScopeText", { 1.0f, 0.98f, 0.93f, 1.0f });
            const glm::vec4 waitText = dim;
            const auto drawScope = [&](const TimelineScope& scope, const TimelineFrame& frame, float laneY, uint32_t row, bool gpu)
            {
                if (static_cast<double>(scope.EndNs) < s.ViewStartNs || static_cast<double>(scope.StartNs) > viewEnd)
                    return;
                float x0 = ToX(static_cast<double>(scope.StartNs));
                float x1 = std::max(ToX(static_cast<double>(scope.EndNs)), x0 + 1.0f);
                const float y0 = top + laneY + static_cast<float>(row) * kRow;
                const float y1 = y0 + kRow - 2.0f;
                if (y1 < b.Min.y + kRow || y0 > b.Max.y)
                    return;
                const State::ScopeDetails details = s.Scope(scope.ScopeId);
                const bool wait = !gpu && details.IsWait;
                d.AddRoundedRect({ x0, y0 }, { x1 - 1.0f, y1 }, ScopeColor(scope.ScopeId, wait), glm::vec4(std::min(3.0f, (x1 - x0) * 0.5f)));
                if (scope.ScopeId == s.HighlightScope)
                    d.AddRoundedRect({ x0, y0 }, { x1 - 1.0f, y1 }, glm::vec4(0.0f), glm::vec4(3.0f), 1.5f, NoxUI::ThemeColor("ProfilerScopeSelected", { 1.0f, 0.98f, 0.93f, 1.0f }));
                x0 = std::max(x0, trackX);
                x1 = std::min(x1, trackX + trackWidth);
                if (x1 - x0 > 24.0f)
                {
                    d.PushClipRect({ x0, y0 }, { x1 - 2.0f, y1 });
                    d.AddText(std::string(details.Name) + " " + FormatDuration(static_cast<double>(scope.EndNs - scope.StartNs)), nullptr, { x0 + 5.0f, y0 + 2.0f },
                              kText, wait ? waitText : scopeText);
                    d.PopClipRect();
                }
                if (pointerIn && m_Pointer.x >= x0 && m_Pointer.x < x1 && m_Pointer.y >= y0 && m_Pointer.y < y1)
                {
                    m_Hovered = { true, scope.ScopeId, scope.Depth, scope.StartNs, scope.EndNs, frame.StartNs, frame.Number,
                                  gpu ? std::string(GpuQueueName(scope.Lane)) : (scope.Lane < threadCount ? s.ThreadName(scope.Lane) : std::string("?")) };
                }
            };
            // Where each thread's scopes go: its own track, or its folded group's single row (outer scopes only).
            std::vector<int> laneTrack(threadCount, -1);
            for (size_t index = 0; index < tracks.size(); ++index)
                if (tracks[index].Gpu < 0 && (!tracks[index].Header || tracks[index].Folded))
                    for (uint32_t lane : tracks[index].Lanes)
                        if (lane < threadCount && (tracks[index].Header || laneTrack[lane] < 0))
                            laneTrack[lane] = static_cast<int>(index);
            int gpuTrackIndex[kGpuTracks] = { -1, -1, -1 };
            for (size_t index = 0; index < tracks.size(); ++index)
                if (tracks[index].Gpu >= 0)
                    gpuTrackIndex[tracks[index].Gpu] = static_cast<int>(index);
            for (const TimelineFrame* f : frames)
            {
                for (const TimelineScope& scope : f->Gpu)
                    if (const int index = gpuTrackIndex[gpuTrack(scope)]; index >= 0)
                        drawScope(scope, *f, tracks[index].Top, gpuRow(scope), true);
                for (const TimelineScope& scope : f->Cpu)
                {
                    if (scope.Lane >= threadCount || laneTrack[scope.Lane] < 0)
                        continue;
                    const Track& track = tracks[laneTrack[scope.Lane]];
                    if (track.Header && scope.Depth > 0)
                        continue;
                    drawScope(scope, *f, track.Top, track.Header ? 0u : scope.Depth, false);
                }
            }
            d.PopClipRect();
            d.PopClipRect();
            d.PopClipRect();
            UpdateHover();
        }

        // The picked frame's scopes, summed per scope and track: click a header to sort by it, a row to mark the scope.
        class ScopeTable final : public NoxUI::UIElement
        {
        public:
            explicit ScopeTable(std::shared_ptr<State> state) : m_State(std::move(state))
            {
                HitTestMode = NoxUI::UIHitTestMode::Self;
                WidthMode = NoxUI::UISizeMode::Fill;
                HeightMode = NoxUI::UISizeMode::Fill;
            }
            bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
            {
                m_Scroll = std::max(0.0f, m_Scroll - e.ScrollDelta.y * 3.0f * kTableRow);
                return true;
            }
            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1)
                    return false;
                const NoxUI::UIRect b = GetBounds();
                if (e.Position.y < b.Min.y + kTableRow)
                {
                    const int column = ColumnAt(e.Position.x);
                    if (column == m_SortColumn)
                        m_Descending = !m_Descending;
                    else
                    {
                        m_SortColumn = column;
                        m_Descending = column >= 2; // numbers: biggest first
                    }
                    return true;
                }
                const int row = static_cast<int>((e.Position.y - b.Min.y - kTableRow + m_Scroll) / kTableRow);
                if (row >= 0 && row < static_cast<int>(m_Rows.size()))
                    m_State->HighlightScope = m_Rows[static_cast<size_t>(row)].ScopeId == m_State->HighlightScope ? ~0u : m_Rows[static_cast<size_t>(row)].ScopeId;
                return true;
            }

        protected:
            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
            {
                const NoxUI::UIRect b = GetBounds();
                State& s = *m_State;
                d.AddRoundedRect({ b.Min.x, b.Min.y }, { b.Max.x, b.Max.y }, Token(theme, "ProfilerBackground", { 0.12f, 0.14f, 0.19f, 1.0f }));
                const int32_t selected = s.HasSelection ? s.FindFrame(s.SelectedFrame) : -1;
                m_Rows.clear();
                if (selected < 0)
                    return;
                const TimelineFrame& frame = s.Frame(static_cast<uint32_t>(selected));
                std::unordered_map<uint64_t, size_t> index;
                const auto add = [&](const TimelineScope& scope, uint32_t track)
                {
                    const uint64_t key = (static_cast<uint64_t>(scope.ScopeId) << 2) | track;
                    auto [entry, added] = index.try_emplace(key, m_Rows.size());
                    if (added)
                        m_Rows.push_back({ scope.ScopeId, track });
                    Row& row = m_Rows[entry->second];
                    const double ms = static_cast<double>(scope.EndNs - scope.StartNs) / kNsPerMs;
                    row.Calls++;
                    row.TotalMs += ms;
                    row.MaxMs = std::max(row.MaxMs, ms);
                };
                for (const TimelineScope& scope : frame.Cpu)
                    add(scope, 0);
                for (const TimelineScope& scope : frame.Gpu)
                    add(scope, std::min(scope.Lane, 2u) + 1u);
                std::erase_if(m_Rows, [&](const Row& row) { return !ContainsCaseInsensitive(s.Scope(row.ScopeId).Name, s.Filter); });
                std::stable_sort(m_Rows.begin(), m_Rows.end(), [&](const Row& a, const Row& c)
                {
                    const auto less = [&](const Row& l, const Row& r)
                    {
                        switch (m_SortColumn)
                        {
                        case 0: return std::string_view(s.Scope(l.ScopeId).Name) < std::string_view(s.Scope(r.ScopeId).Name);
                        case 1: return l.Track < r.Track;
                        case 2: return l.Calls < r.Calls;
                        case 4: return l.MaxMs < r.MaxMs;
                        default: return l.TotalMs < r.TotalMs;
                        }
                    };
                    return m_Descending ? less(c, a) : less(a, c);
                });
                const double frameMs = static_cast<double>(frame.EndNs - frame.StartNs) / kNsPerMs;
                m_Scroll = std::clamp(m_Scroll, 0.0f, std::max(0.0f, static_cast<float>(m_Rows.size()) * kTableRow - (b.Height() - kTableRow)));

                static constexpr const char* kHeaders[6] = { "SCOPE", "TRACK", "CALLS", "TOTAL (MS)", "MAX (MS)", "% OF FRAME" };
                const glm::vec4 text = NoxUI::ThemeColor("ProfilerTableText", { 1.0f, 0.98f, 0.93f, 1.0f });
                const glm::vec4 dim = NoxUI::ThemeColor("TextMuted", { 0.44f, 0.48f, 0.55f, 1.0f });
                d.PushClipRect({ b.Min.x, b.Min.y }, { b.Max.x, b.Max.y });
                d.AddRoundedRect({ b.Min.x, b.Min.y + kTableRow - 1.0f }, { b.Max.x, b.Min.y + kTableRow }, NoxUI::ThemeColor("Border", { 0.18f, 0.21f, 0.26f, 1.0f }));
                for (int column = 0; column < 6; ++column)
                {
                    // (The sorted column in the text colour with its arrow; numbers right-aligned under their heading.)
                    std::string header = kHeaders[column];
                    if (column == m_SortColumn)
                        header += m_Descending ? " \xE2\x86\x93" : " \xE2\x86\x91";
                    d.AddText(header, nullptr, { CellX(column, header), b.Min.y + 4.0f }, 12.0f, column == m_SortColumn ? text : dim);
                }
                d.PushClipRect({ b.Min.x, b.Min.y + kTableRow }, { b.Max.x, b.Max.y });
                float y = b.Min.y + kTableRow - m_Scroll;
                for (size_t i = 0; i < m_Rows.size(); ++i, y += kTableRow)
                {
                    if (y + kTableRow < b.Min.y + kTableRow || y > b.Max.y)
                        continue;
                    const Row& row = m_Rows[i];
                    if (row.ScopeId == s.HighlightScope)
                        d.AddRoundedRect({ b.Min.x, y }, { b.Max.x, y + kTableRow }, NoxUI::ThemeColor("RowSelected", { 0.18f, 0.21f, 0.26f, 1.0f }));
                    // The scope's colour in the timeline, as a small square before its name.
                    d.AddRoundedRect({ b.Min.x + 10.0f, y + kTableRow * 0.5f - 4.0f }, { b.Min.x + 18.0f, y + kTableRow * 0.5f + 4.0f },
                                     ScopeColor(row.ScopeId, row.Track == 0 && s.Scope(row.ScopeId).IsWait), glm::vec4(2.0f));
                    const double reference = row.Track != 0 ? frame.GpuMs : frameMs;
                    const std::string cells[6] = {
                        s.Scope(row.ScopeId).Name,
                        row.Track == 3 ? "GPU (transfer)" : row.Track == 2 ? "GPU (async compute)" : row.Track == 1 ? "GPU" : (s.Scope(row.ScopeId).IsWait ? "CPU (wait)" : "CPU"),
                        std::to_string(row.Calls), std::format("{:.3f}", row.TotalMs), std::format("{:.3f}", row.MaxMs),
                        reference > 0.0 ? std::format("{:.1f} %", row.TotalMs / reference * 100.0) : std::string("-") };
                    for (int column = 0; column < 6; ++column)
                    {
                        d.PushClipRect({ ColumnX(column), y }, { ColumnX(column + 1) - 4.0f, y + kTableRow });
                        d.AddText(cells[column], nullptr, { column == 0 ? ColumnX(0) + 26.0f : CellX(column, cells[column]), y + 4.0f }, kText,
                                  column == 1 ? dim : text);
                        d.PopClipRect();
                    }
                }
                d.PopClipRect();
                d.PopClipRect();
            }

        private:
            struct Row { uint32_t ScopeId; uint32_t Track; uint32_t Calls = 0; double TotalMs = 0.0; double MaxMs = 0.0; };
            float ColumnX(int column) const
            {
                static constexpr float kWeights[7] = { 0.0f, 0.36f, 0.54f, 0.63f, 0.76f, 0.88f, 1.0f };
                const NoxUI::UIRect b = GetBounds();
                return b.Min.x + b.Width() * kWeights[std::clamp(column, 0, 6)];
            }
            // Where a cell's text starts: names from the left (the scope after its colour square), numbers right-aligned.
            float CellX(int column, const std::string& cell) const
            {
                if (column <= 1)
                    return ColumnX(column) + (column == 0 ? 26.0f : 4.0f);
                return ColumnX(column + 1) - 10.0f - NoxUI::UILabel::MeasureText(cell, nullptr, kText).x;
            }
            int ColumnAt(float x) const
            {
                for (int column = 0; column < 6; ++column)
                    if (x < ColumnX(column + 1))
                        return column;
                return 5;
            }
            std::shared_ptr<State> m_State;
            std::vector<Row> m_Rows;
            int m_SortColumn = 3;
            bool m_Descending = true;
            float m_Scroll = 0.0f;
        };
    }

    // ---- State ----

    uint32_t State::FrameCount() const
    {
        if (Capture)
            return static_cast<uint32_t>(Source == FrameSource::Spikes ? Capture->Spikes.size() : Capture->Frames.size());
        const Profiler& profiler = Profiler::Get();
        return Source == FrameSource::Spikes ? profiler.GetSpikeFrameCount() : profiler.GetTimelineFrameCount();
    }
    const TimelineFrame& State::Frame(uint32_t index) const
    {
        if (Capture)
            return Source == FrameSource::Spikes ? Capture->Spikes[index] : Capture->Frames[index];
        const Profiler& profiler = Profiler::Get();
        return Source == FrameSource::Spikes ? profiler.GetSpikeFrame(index) : profiler.GetTimelineFrame(index);
    }
    uint32_t State::FrameSlots() const
    {
        const uint32_t capacity = Source == FrameSource::Spikes ? Profiler::MaxSpikeFrames : Profiler::Get().GetTimelineCapacity();
        return std::max({ capacity, FrameCount(), 1u });
    }
    uint32_t State::ThreadCount() const
    {
        return Capture ? static_cast<uint32_t>(Capture->ThreadNames.size()) : Profiler::Get().GetTimelineThreadCount();
    }
    const std::string& State::ThreadName(uint32_t lane) const
    {
        return Capture ? Capture->ThreadNames[lane] : Profiler::Get().GetTimelineThreadName(lane);
    }
    State::ScopeDetails State::Scope(uint32_t scopeId) const
    {
        ScopeDetails details;
        if (Capture)
        {
            if (scopeId < Capture->Scopes.size())
            {
                const ProfileCaptureScope& scope = Capture->Scopes[scopeId];
                details = { scope.Name.c_str(), scope.Function.c_str(), scope.File.c_str(), scope.Line, scope.IsWait };
            }
        }
        else if (const ProfileScopeInfo* info = Profiler::Get().GetScopeInfo(scopeId))
            details = { info->Name ? info->Name : "?", info->Function ? info->Function : "", info->File ? info->File : "", info->Line, info->IsWait };
        return details;
    }
    int32_t State::FindFrame(uint64_t number) const
    {
        for (int32_t index = static_cast<int32_t>(FrameCount()) - 1; index >= 0; --index)
        {
            const uint64_t frameNumber = Frame(static_cast<uint32_t>(index)).Number;
            if (frameNumber == number)
                return index;
            if (frameNumber < number)
                break;
        }
        return -1;
    }
    void State::SelectFrame(uint32_t index)
    {
        const TimelineFrame& frame = Frame(index);
        SelectedFrame = frame.Number;
        HasSelection = true;
        int64_t start = 0, end = 0;
        FrameSpan(frame, start, end);
        const double duration = std::max(static_cast<double>(end - start), kMinViewNs);
        ViewStartNs = static_cast<double>(start) - duration * 0.03;
        ViewDurationNs = duration * 1.06;
    }
    void State::FollowNewest()
    {
        // The newest frame whose GPU timings came back (they arrive a few frames late).
        const uint32_t count = FrameCount();
        const bool gpu = Profiler::Get().IsGpuTimingAvailable();
        for (int32_t index = static_cast<int32_t>(count) - 1; index >= 0 && index >= static_cast<int32_t>(count) - 8; --index)
            if (!gpu || Frame(static_cast<uint32_t>(index)).GpuMs >= 0.0)
            {
                SelectFrame(static_cast<uint32_t>(index));
                return;
            }
        if (count > 0)
            SelectFrame(count - 1);
    }

    // ---- Panel ----

    namespace
    {
        // A tool strip button: icon (and text, or the icon alone) and its tooltip.
        Ref<NoxUI::UIButton> StripButton(const std::string& text, const char* icon, const std::string& tooltip, bool iconOnly, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> button(new NoxUI::UIButton(text, std::move(onClick)));
            button->StyleClass = "ToolButton";
            button->Icon = icon ? icon : "";
            button->AutoIcon = false;
            button->IconReplacesText = iconOnly;
            button->Tooltip = tooltip;
            button->WidthMode = NoxUI::UISizeMode::Auto;
            button->HeightMode = NoxUI::UISizeMode::Auto;
            button->VAlign = NoxUI::UIAlignment::Center;
            return button;
        }
        Ref<NoxUI::UIStackBox> StripGroup(std::vector<Ref<NoxUI::UIElement>> children, float gap = 2.0f)
        {
            auto group = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, gap);
            for (Ref<NoxUI::UIElement>& child : children)
                group->AddChild(std::move(child));
            group->StyleClass = "ToolGroup";
            group->PaddingFromStyle = true;
            group->WidthMode = NoxUI::UISizeMode::Auto;
            group->HeightMode = NoxUI::UISizeMode::Auto;
            group->VAlign = NoxUI::UIAlignment::Center;
            return group;
        }
        Ref<NoxUI::UILabel> StripLabel(const std::string& text, bool value)
        {
            Ref<NoxUI::UILabel> label = NoxUI::Label(text).Get();
            label->StyleClass = value ? "ProfilerValue" : "InspectorNote";
            label->VAlign = NoxUI::UIAlignment::Center;
            return label;
        }
    }

    const Ref<NoxUI::UIElement>& ProfilerPanel::BuildUI(NoxUI::UIContext* context)
    {
        m_Context = context;
        // Theme classes: MaterialEditorRoot / MaterialEditorBody (a page with lines between its parts), ToolStrip / ToolGroup /
        // ToolButton, ProfilerGraphs (the graphs' padding), PanelToolbar (the table's filter row), .ProfilerTable (its width),
        // ProfilerValue (the picked frame's numbers).
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "MaterialEditorRoot";
        root->DrawBackground = true;
        root->PaddingFromStyle = true;
        m_Root = root;
        std::shared_ptr<State> s = m_State;

#if NOX_PROFILE_STATS
        // ---- The tool strip ----
        auto strip = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        strip->StyleClass = "ToolStrip";
        strip->DrawBackground = true;
        strip->PaddingFromStyle = true;
        strip->WidthMode = NoxUI::UISizeMode::Fill;
        strip->HeightMode = NoxUI::UISizeMode::Auto;
        strip->VAlign = NoxUI::UIAlignment::Center;

        Ref<NoxUI::UIButton> closeCapture = StripButton("Close Capture", "lucide:x", "Back to the live frames", false,
            [s]() { s->Capture.reset(); s->HasSelection = false; s->Follow = true; });
        Ref<NoxUI::UIButton> pause = StripButton("Pause", "lucide:pause", "Pause: stop keeping frames, to look at the ones kept", true, [s]() { s->Paused = !s->Paused; });
        Ref<NoxUI::UIButton> follow = StripButton("Follow", "lucide:locate-fixed",
            "Follow: shows the newest frame (zooming, panning or picking a frame turns this off)", false, [s]() { s->Follow = !s->Follow; });
        Ref<NoxUI::UIButton> clear = StripButton("Clear", "lucide:trash-2", "Clear: drops the kept frames and spikes", true,
            [s]() { Profiler::Get().ClearTimeline(); s->HasSelection = false; });
        strip->AddChild(StripGroup({ closeCapture, pause, follow, clear }));
        Ref<NoxUI::UIButton> save = StripButton("Save", "lucide:save", "Save: writes the kept frames and spikes to a .noxprof file", true, [this]() { SaveCapture(); });
        Ref<NoxUI::UIButton> load = StripButton("Load", "lucide:folder-open", "Load: opens a .noxprof file (shown instead of the live frames until Close Capture)", true,
            [this]() { LoadCapture(); });
        strip->AddChild(StripGroup({ save, load }));
        Ref<NoxUI::UIButton> recent = StripButton("Recent Frames", nullptr, "Recent Frames: the last frames kept", false, [s]()
        {
            s->Source = FrameSource::Recent;
            s->HasSelection = false;
        });
        Ref<NoxUI::UIButton> spikes = StripButton("Spikes", nullptr, "Spikes: the last " + std::to_string(Profiler::MaxSpikeFrames) +
            " frames whose frame or GPU time went above the threshold, kept after they scrolled out of the recent frames", false, [s]()
        {
            s->Source = FrameSource::Spikes;
            s->HasSelection = false;
        });
        Ref<NoxUI::UILabel> spikeLabel = StripLabel("Spike >", false);
        auto threshold = NoxUI::MakeUI<NoxUI::UIDragScalar>(Profiler::Get().GetSpikeThresholdMs(), 0.1f, [](float v) { Profiler::Get().SetSpikeThresholdMs(std::clamp(v, 1.0f, 1000.0f)); });
        threshold->Min = 1.0f;
        threshold->Max = 1000.0f;
        threshold->Format = "{:.1f}";
        threshold->Suffix = "ms";
        threshold->WidthMode = NoxUI::UISizeMode::Fixed;
        threshold->MinSize = { 100.0f, 0.0f };
        threshold->MaxSize = { 100.0f, 1e6f };
        threshold->VAlign = NoxUI::UIAlignment::Center;
        threshold->Tooltip = "A frame slower than this (frame or GPU time) is kept as a spike";
        spikeLabel->Tooltip = threshold->Tooltip;
        strip->AddChild(StripGroup({ recent, spikes }));
        strip->AddChild(StripGroup({ spikeLabel, threshold }, 6.0f));
        Ref<NoxUI::UIButton> memory = StripButton("Memory", "lucide:memory-stick", "Memory: VRAM (device-local heaps) and process RAM under the frame graph", true,
            [s]() { s->ShowMemory = !s->ShowMemory; });
        strip->AddChild(StripGroup({ memory }));
        auto filler = NoxUI::MakeUI<NoxUI::UIElement>();
        filler->WidthMode = NoxUI::UISizeMode::Fill;
        filler->HitTestMode = NoxUI::UIHitTestMode::None;
        strip->AddChild(filler);
        Ref<NoxUI::UILabel> messageRef = StripLabel("", false);
        strip->AddChild(messageRef);
        // The picked frame's line as name / value pairs (its notes -- scopes not kept, GPU not on the CPU clock -- in its tooltip and
        // in Warning when there are any).
        static constexpr const char* kInfoNames[6] = { "Frame", "", "CPU", "GPU", "VRAM", "RAM" };
        std::vector<Ref<NoxUI::UIElement>> infoItems;
        std::vector<NoxUI::UILabel*> infoNames, infoValues;
        for (int item = 0; item < 6; ++item)
        {
            Ref<NoxUI::UILabel> name = StripLabel(kInfoNames[item], false);
            Ref<NoxUI::UILabel> value = StripLabel("", true);
            infoNames.push_back(name.get());
            infoValues.push_back(value.get());
            infoItems.push_back(name);
            infoItems.push_back(value);
        }
        auto info = StripGroup(std::move(infoItems), 6.0f);
        info->HitTestMode = NoxUI::UIHitTestMode::Self;
        info->Tooltip = "Graph: click a frame to show it. Timeline: wheel zooms, drag pans, Shift+wheel scrolls the lanes, click a scope to mark it in the "
                        "timeline and the table, double-click zooms to it, click a group's name to fold it. On the GPU tracks a pass sits where the GPU ran "
                        "it: usually after the CPU frame that recorded it.";
        strip->AddChild(info);
        root->AddChild(strip);

        // ---- The graphs ----
        auto graphs = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 4.0f);
        graphs->StyleClass = "ProfilerGraphs";
        graphs->PaddingFromStyle = true;
        graphs->WidthMode = NoxUI::UISizeMode::Fill;
        graphs->HeightMode = NoxUI::UISizeMode::Auto;
        Ref<FrameGraph> graph(new FrameGraph(s, false));
        Ref<FrameGraph> memoryGraph(new FrameGraph(s, true));
        graphs->AddChild(graph);
        graphs->AddChild(memoryGraph);
        root->AddChild(graphs);

        // ---- The timeline, and the scope table at its right (Unreal's Timing and Timers panels side by side) ----
        auto body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
        body->StyleClass = "MaterialEditorBody";
        body->PaddingFromStyle = true;
        body->WidthMode = NoxUI::UISizeMode::Fill;
        body->HeightMode = NoxUI::UISizeMode::Fill;
        Ref<NoxUI::UIElement> timeline(new Timeline(s));
        auto tableColumn = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        tableColumn->StyleClasses = { "ProfilerTable" };
        tableColumn->WidthMode = NoxUI::UISizeMode::Auto;
        tableColumn->HeightMode = NoxUI::UISizeMode::Fill;
        auto tableBar = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
        tableBar->StyleClass = "PanelToolbar";
        tableBar->PaddingFromStyle = true;
        tableBar->WidthMode = NoxUI::UISizeMode::Fill;
        tableBar->HeightMode = NoxUI::UISizeMode::Auto;
        tableBar->VAlign = NoxUI::UIAlignment::Center;
        auto filter = NoxUI::MakeUI<NoxUI::UISearchBar>("Filter scopes");
        filter->WidthMode = NoxUI::UISizeMode::Fill;
        filter->OnSearchChanged = [s](const std::string& text) { s->Filter = text; };
        tableBar->AddChild(filter);
        // The marked scope as one chip; its x unmarks it.
        Ref<NoxUI::UIButton> marked = StripButton("", "lucide:x", "Unmark", false, [s]() { s->HighlightScope = ~0u; });
        marked->StyleVariant = "on";
        tableBar->AddChild(marked);
        tableColumn->AddChild(tableBar);
        tableColumn->AddChild(Ref<ScopeTable>(new ScopeTable(s)));
        // The timeline | the scope table, a divider between them (dragged width kept: PanelSplit).
        body->AddChild(MakeSidePanelSplit("Profiler.ScopeTable", timeline, tableColumn, false, "ProfilerTable", 620.0f, 320.0f));
        root->AddChild(body);

        NoxUI::AppendSync(*root, [this, s, closeCapture, pause, follow, clear, save, threshold, recent, spikes, memory, memoryGraph, messageRef, info,
                                  infoNames, infoValues, marked]()
        {
            const bool capture = s->Capture != nullptr;
            closeCapture->Visible = capture;
            pause->Visible = clear->Visible = save->Visible = follow->Visible = !capture;
            pause->Icon = s->Paused ? "lucide:circle-dot" : "lucide:pause";
            pause->Tooltip = s->Paused ? "Record: keep the frames again" : "Pause: stop keeping frames, to look at the ones kept";
            const auto on = [](NoxUI::UIButton& button, bool state)
            {
                const char* variant = state ? "on" : "";
                if (button.StyleVariant != variant)
                    button.StyleVariant = variant;
            };
            on(*follow, s->Follow);
            on(*memory, s->ShowMemory);
            on(*recent, s->Source == FrameSource::Recent);
            on(*spikes, s->Source == FrameSource::Spikes);
            threshold->SetEnabled(!capture);
            if (!threshold->IsInteracting())
                threshold->Value = capture ? s->Capture->SpikeThresholdMs : Profiler::Get().GetSpikeThresholdMs();
            const uint32_t spikeCount = capture ? static_cast<uint32_t>(s->Capture->Spikes.size()) : Profiler::Get().GetSpikeFrameCount();
            const std::string spikesText = spikeCount > 0 ? "Spikes (" + std::to_string(spikeCount) + ")" : std::string("Spikes");
            if (spikes->GetText() != spikesText)
                spikes->SetText(spikesText);
            memoryGraph->Visible = s->ShowMemory;
            messageRef->Text = capture ? "Capture: " + s->CaptureName + (m_Message.empty() ? "" : "  ·  " + m_Message) : m_Message;

            const int32_t selected = s->HasSelection ? s->FindFrame(s->SelectedFrame) : -1;
            std::string values[6];
            std::string notes;
            if (selected >= 0)
            {
                const TimelineFrame& f = s->Frame(static_cast<uint32_t>(selected));
                values[0] = std::to_string(f.Number);
                values[1] = std::format("{:.2f} ms", static_cast<double>(f.EndNs - f.StartNs) / kNsPerMs);
                values[2] = std::format("{:.2f}", f.CpuMs);
                values[3] = f.GpuMs >= 0.0 ? std::format("{:.2f}", f.GpuMs) : std::string();
                values[4] = f.VramMB >= 0.0f ? std::format("{:.0f} MB", f.VramMB) : std::string();
                values[5] = f.VramMB >= 0.0f ? std::format("{:.0f} MB", f.RamMB) : std::string();
                if (f.DroppedScopes > 0)
                    notes += std::format("\n{} scopes not kept", f.DroppedScopes);
                if (!f.Gpu.empty() && !f.GpuCalibrated)
                    notes += "\nGPU not on the CPU clock (no calibrated timestamps: the GPU track is drawn from the frame's start)";
            }
            else
                values[0] = "none picked";
            const NoxUI::UIColor warning = NoxUI::ThemeColor("Warning", { 1.0f, 0.80f, 0.40f, 1.0f });
            for (size_t item = 0; item < 6; ++item)
            {
                const bool shown = !values[item].empty();
                infoNames[item]->Visible = shown && kInfoNames[item][0] != '\0';
                infoValues[item]->Visible = shown;
                if (infoValues[item]->Text != values[item])
                    infoValues[item]->Text = values[item];
                infoValues[item]->UseColorOverride = !notes.empty() && item == 0;
                infoValues[item]->ColorOverride = warning;
            }
            const std::string help = "Graph: click a frame to show it. Timeline: wheel zooms, drag pans, Shift+wheel scrolls the lanes, click a scope to mark it in the "
                                     "timeline and the table, double-click zooms to it, click a group's name to fold it. On the GPU tracks a pass sits where the GPU "
                                     "ran it: usually after the CPU frame that recorded it.";
            info->Tooltip = notes.empty() ? help : notes.substr(1) + "\n\n" + help;
            const bool hasMark = s->HighlightScope != ~0u;
            marked->Visible = hasMark;
            const std::string markText = hasMark ? std::string("Marked: ") + s->Scope(s->HighlightScope).Name : std::string();
            if (marked->GetText() != markText)
                marked->SetText(markText);
        });
#else
        root->AddChild(NoxUI::Label("This build has no profiler data (NOX_PROFILE_STATS is off).", 14.0f));
#endif
        return m_Root;
    }

    void ProfilerPanel::Update(bool shown)
    {
        Profiler& profiler = Profiler::Get();
        // Frames are copied only while someone looks (the copies cost a little every frame).
        profiler.SetTimelineCapture(shown && !m_State->Paused && !m_State->Capture);
        if (!shown || !m_Root)
            return;
#if NOX_PROFILE_STATS
        if (m_State->Follow && (!m_State->Paused || m_State->Source == FrameSource::Spikes) && !m_State->Capture)
            m_State->FollowNewest();
#endif
    }

    void ProfilerPanel::SaveCapture()
    {
        Utility::SaveFileAsync("Nox Profiler Capture\0noxprof\0", [this](std::string chosen)
        {
            if (chosen.empty())
                return;
            std::filesystem::path path(chosen);
            if (path.extension() != ".noxprof")
                path += ".noxprof";
            m_Message = Profiler::Get().SaveTimeline(path.string()) ? std::format("Saved {}", path.filename().string()) : std::format("Could not write {}", path.string());
        });
    }

    void ProfilerPanel::LoadCapture()
    {
        Utility::OpenFileAsync("Nox Profiler Capture\0noxprof\0", [this](std::string path) { LoadCaptureFrom(path); });
    }

    void ProfilerPanel::LoadCaptureFrom(const std::string& path)
    {
        if (path.empty())
            return;
        auto capture = std::make_unique<ProfileCapture>();
        if (!Profiler::LoadCapture(path, *capture))
        {
            m_Message = std::format("Not a Nox profiler capture: {}", path);
            return;
        }
        State& s = *m_State;
        s.Capture = std::move(capture);
        s.CaptureName = std::filesystem::path(path).filename().string();
        m_Message.clear();
        s.HasSelection = false;
        s.Follow = false;
        s.HighlightScope = ~0u;
        if (const uint32_t count = s.FrameCount(); count > 0)
            s.SelectFrame(count - 1);
    }
}
