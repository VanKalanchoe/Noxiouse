#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <NRIRenderGraph/RGFrameReport.h>
#include <NoxUI/Core/UIElement.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Widgets/UILabel.h>

namespace Nox
{
    // One GPU scope of a timed frame, in milliseconds from the frame's GPU start (the Profiler's TimelineFrame::Gpu, its names looked up).
    struct RenderGraphTimedScope
    {
        std::string Name;
        uint32_t Lane = 0;  // 0 graphics, 1 async compute, 2 transfer (TimelineScope::Lane)
        uint32_t Depth = 0; // nesting on its queue
        double StartMs = 0.0;
        double EndMs = 0.0;
    };

    // The frame the timeline draws: its timed GPU scopes and the render graph's report of that frame.
    struct RenderGraphTimedFrame
    {
        uint64_t Number = 0;
        double GpuMs = 0.0;
        std::vector<RenderGraphTimedScope> Scopes;
        bool Valid() const { return !Scopes.empty(); }
    };

    // Window > Render Graph > Timeline (concept C, the user's pick of 2026-12-18: "follow exactly Unreal"): Unreal's RDG Insights
    // track in Timing Insights (dev.epicgames.com "RDG Insights": the Scopes, Passes and Resources bands; "Render Dependency Graph",
    // Asynchronous Compute). Under a ruler in ms from the frame's GPU start:
    //   Scopes    -- the GPU scopes that are not passes (the graph's groups: DDGI, ReSTIR DI ...), nested by depth, named inside;
    //   Graphics / Async Compute / Transfer -- one lane per queue, each executed pass a block as wide as its GPU time (named inside
    //               when it fits); a pass with barriers has a Warning-coloured tick at its left edge, an async compute pass an AxisZ
    //               edge; a lilac line is each cross-queue wait the render graph submitted (RGFrameReport::QueueWaits: fork =
    //               graphics -> async compute, join = async compute -> graphics), a dot at the waiting end;
    //   Resources -- one row per texture / buffer ordered by first use, a bar from its first pass's start to its last pass's end
    //               with its name inside (RDG Insights' resource lifetimes); the picked pass's reads and writes in Read / Write colours.
    // Wheel zooms around the pointer, drag pans (both ways), a click picks a pass or a resource (the side pane shows it).
    class RenderGraphTimeline final : public NoxUI::UIElement
    {
    public:
        RenderGraphTimeline(const RenderGraphTimedFrame* frame, const nri::RGFrameReport* const* report, uint32_t* pickedPass, uint64_t* pickedResource)
            : m_Frame(frame), m_Report(report), m_PickedPass(pickedPass), m_PickedResource(pickedResource)
        {
            HitTestMode = NoxUI::UIHitTestMode::Self;
            WidthMode = NoxUI::UISizeMode::Fill;
            HeightMode = NoxUI::UISizeMode::Fill;
            ClipChildren = true;
        }

        // Fit the frame into the width again (the footer's Fit button; also until the user zooms).
        void Fit() { m_UserZoomed = false; m_ScrollY = 0.0f; }
        // Set while there is nothing to draw: why (no timestamps, waiting for them).
        std::string EmptyText = "Waiting for the GPU times (they arrive a few frames late).";

        bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
        {
            if (e.ScrollDelta.y == 0.0f || m_PxPerMs <= 0.0f)
                return false;
            const float timeLeft = GetBounds().Min.x + kLabelWidth;
            const double atMs = m_StartMs + (e.Position.x - timeLeft) / m_PxPerMs;
            m_PxPerMs = std::clamp(m_PxPerMs * (e.ScrollDelta.y > 0.0f ? 1.25f : 0.8f), 1.0f, 200000.0f);
            m_StartMs = atMs - (e.Position.x - timeLeft) / m_PxPerMs;
            m_UserZoomed = true;
            return true;
        }
        bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
        {
            if (e.Button != 1)
                return false;
            m_Pressed = true;
            m_Dragged = false;
            m_PressAt = m_Last = e.Position;
            return true;
        }
        bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
        {
            m_Pointer = e.Position;
            m_Inside = true;
            if (!m_Pressed)
                return true;
            if (std::abs(e.Position.x - m_PressAt.x) + std::abs(e.Position.y - m_PressAt.y) > 3.0f)
                m_Dragged = true;
            if (m_Dragged && m_PxPerMs > 0.0f)
            {
                m_StartMs -= (e.Position.x - m_Last.x) / m_PxPerMs;
                m_ScrollY = std::max(0.0f, m_ScrollY - (e.Position.y - m_Last.y));
                m_UserZoomed = true;
            }
            m_Last = e.Position;
            return true;
        }
        bool OnPointerLeave(const NoxUI::UIPointerEvent&) override
        {
            m_Inside = false;
            return false;
        }
        bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
        {
            if (e.Button != 1)
                return false;
            const bool click = m_Pressed && !m_Dragged;
            m_Pressed = false;
            if (!click)
                return true;
            for (const Hit& hit : m_Hits)
            {
                if (e.Position.x < hit.Min.x || e.Position.x > hit.Max.x || e.Position.y < hit.Min.y || e.Position.y > hit.Max.y)
                    continue;
                if (hit.Pass != UINT32_MAX)
                {
                    *m_PickedPass = *m_PickedPass == hit.Pass ? ~0u : hit.Pass;
                    *m_PickedResource = ~0ull;
                }
                else
                    *m_PickedResource = *m_PickedResource == hit.Resource ? ~0ull : hit.Resource;
                return true;
            }
            *m_PickedPass = ~0u;
            *m_PickedResource = ~0ull;
            return true;
        }

    protected:
        NoxUI::UIVec2 ComputeDesiredSize() override { return { 0.0f, 0.0f }; }

        void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
        {
            const NoxUI::UIRect b = GetBounds();
            m_Hits.clear();
            const nri::RGFrameReport* report = *m_Report;
            const auto token = [&](const char* name, NoxUI::UIColor fallback) { return theme.GetToken(name, fallback); };
            const NoxUI::UIColor text = token("Text", { 1.0f, 0.98f, 0.93f, 1.0f });
            const NoxUI::UIColor muted = token("TextMuted", { 0.44f, 0.48f, 0.55f, 1.0f });
            const NoxUI::UIColor line = token("Border", { 0.18f, 0.21f, 0.26f, 1.0f });
            const NoxUI::UIColor passFill = token("RenderGraphPass", { 0.20f, 0.23f, 0.28f, 1.0f });
            const NoxUI::UIColor picked = token("RenderGraphPassPicked", { 1.0f, 0.98f, 0.93f, 1.0f });
            const NoxUI::UIColor async = token("RenderGraphAsync", { 0.42f, 0.80f, 1.0f, 1.0f });
            const NoxUI::UIColor barrier = token("RenderGraphBarrier", { 1.0f, 0.80f, 0.40f, 1.0f });
            const NoxUI::UIColor fence = token("RenderGraphFence", { 0.83f, 0.75f, 1.0f, 1.0f });
            const NoxUI::UIColor scopeFill = token("RenderGraphScope", { 0.17f, 0.22f, 0.30f, 1.0f });
            const NoxUI::UIColor resourceFill = token("RenderGraphResource", { 0.42f, 0.80f, 1.0f, 0.22f });
            const NoxUI::UIColor read = token("RenderGraphRead", { 0.42f, 0.80f, 1.0f, 1.0f });
            const NoxUI::UIColor write = token("RenderGraphWrite", { 1.0f, 0.80f, 0.40f, 1.0f });
            const NoxUI::UIColor hover = token("RowHover", { 0.16f, 0.18f, 0.23f, 1.0f });

            d.PushClipRect(b.Min, b.Max);
            if (!m_Frame->Valid() || !report)
            {
                d.AddText(EmptyText, nullptr, { b.Min.x + 16.0f, b.Min.y + 16.0f }, kTextSize, muted);
                d.PopClipRect();
                Tooltip.clear();
                return;
            }

            // Passes by name (the k-th scope of a name is the k-th executed pass of that name), groups by name.
            std::unordered_map<std::string_view, std::vector<uint32_t>> passesByName;
            for (uint32_t pass = 0; pass < report->Passes.size(); ++pass)
                if (!report->Passes[pass].Culled && report->Passes[pass].Name)
                    passesByName[report->Passes[pass].Name].push_back(pass);
            std::unordered_map<std::string_view, size_t> seen;
            struct Block
            {
                uint32_t Pass;
                uint32_t Lane;
                double Start, End;
            };
            struct ScopeBar
            {
                const RenderGraphTimedScope* Scope;
                uint32_t Row;
            };
            std::vector<Block> blocks;
            std::vector<const RenderGraphTimedScope*> others;
            std::vector<double> passStart(report->Passes.size(), -1.0), passEnd(report->Passes.size(), -1.0);
            std::vector<int> passLane(report->Passes.size(), -1);
            for (const RenderGraphTimedScope& scope : m_Frame->Scopes)
            {
                const auto found = passesByName.find(scope.Name);
                size_t& index = seen[scope.Name];
                if (found != passesByName.end() && index < found->second.size())
                {
                    const uint32_t pass = found->second[index++];
                    blocks.push_back({ pass, std::min(scope.Lane, 2u), scope.StartMs, scope.EndMs });
                    passStart[pass] = scope.StartMs;
                    passEnd[pass] = scope.EndMs;
                    passLane[pass] = static_cast<int>(std::min(scope.Lane, 2u));
                }
                else
                    others.push_back(&scope);
            }
            // Scope rows: outer scopes first, each on the first row where it overlaps nothing (scopes of different queues run at the same
            // time; Unreal's Scopes band stacks them the same way).
            std::stable_sort(others.begin(), others.end(), [](const RenderGraphTimedScope* a, const RenderGraphTimedScope* b)
            {
                return a->Depth != b->Depth ? a->Depth < b->Depth : a->StartMs < b->StartMs;
            });
            std::vector<ScopeBar> scopeBars;
            std::vector<std::vector<std::pair<double, double>>> rowsTaken;
            uint32_t lowestRowOfDepth = 0, lastDepth = UINT32_MAX;
            for (const RenderGraphTimedScope* scope : others)
            {
                if (scope->Depth != lastDepth)
                {
                    lowestRowOfDepth = static_cast<uint32_t>(rowsTaken.size()); // (a deeper scope goes under every outer row)
                    lastDepth = scope->Depth;
                }
                uint32_t row = lowestRowOfDepth;
                for (;; ++row)
                {
                    if (row == rowsTaken.size())
                        rowsTaken.emplace_back();
                    const bool free = std::none_of(rowsTaken[row].begin(), rowsTaken[row].end(), [&](const std::pair<double, double>& taken)
                    {
                        return scope->StartMs < taken.second && taken.first < scope->EndMs;
                    });
                    if (free)
                        break;
                }
                rowsTaken[row].push_back({ scope->StartMs, scope->EndMs });
                scopeBars.push_back({ scope, row });
            }
            const size_t scopeRows = rowsTaken.size();

            // Resources with a known start and end, by first use.
            struct Life
            {
                uint64_t Id;
                const nri::RGFrameReport::Resource* Resource;
                double Start, End;
            };
            std::vector<Life> lives;
            const auto collect = [&](const std::vector<nri::RGFrameReport::Resource>& resources, bool textures)
            {
                for (uint32_t index = 0; index < resources.size(); ++index)
                {
                    const nri::RGFrameReport::Resource& resource = resources[index];
                    if (resource.FirstPass == nri::RGInvalidIndex)
                        continue;
                    double start = -1.0, end = -1.0;
                    for (uint32_t pass = resource.FirstPass; pass <= resource.LastPass && pass < report->Passes.size(); ++pass)
                    {
                        if (passStart[pass] < 0.0)
                            continue;
                        start = start < 0.0 ? passStart[pass] : std::min(start, passStart[pass]);
                        end = std::max(end, passEnd[pass]);
                    }
                    if (start >= 0.0)
                        lives.push_back({ static_cast<uint64_t>(index) * 2 + (textures ? 0 : 1), &resource, start, end });
                }
            };
            collect(report->Textures, true);
            collect(report->Buffers, false);
            std::stable_sort(lives.begin(), lives.end(), [](const Life& a, const Life& b) { return a.Start < b.Start; });

            // The picked pass's reads and writes (resource ids -> 1 read, 2 write, 3 both).
            std::unordered_map<uint64_t, int> touched;
            if (*m_PickedPass < report->Passes.size())
            {
                const nri::RGFrameReport::Pass& pass = report->Passes[*m_PickedPass];
                for (uint32_t access = pass.FirstAccess; access < pass.FirstAccess + pass.AccessCount && access < report->Accesses.size(); ++access)
                {
                    const nri::RGFrameReport::Access& info = report->Accesses[access];
                    touched[static_cast<uint64_t>(info.Resource) * 2 + (info.IsTexture ? 0 : 1)] |= info.IsWrite ? 2 : 1;
                }
            }

            // Time to x: fitted to the frame until the user zooms or pans.
            const float timeLeft = b.Min.x + kLabelWidth;
            const float timeWidth = std::max(b.Max.x - timeLeft - 16.0f, 50.0f);
            double frameEnd = m_Frame->GpuMs;
            for (const RenderGraphTimedScope& scope : m_Frame->Scopes)
                frameEnd = std::max(frameEnd, scope.EndMs);
            if (!m_UserZoomed || m_PxPerMs <= 0.0f)
            {
                m_PxPerMs = static_cast<float>(timeWidth / std::max(frameEnd, 0.01));
                m_StartMs = 0.0;
            }
            const auto xOf = [&](double ms) { return timeLeft + static_cast<float>((ms - m_StartMs) * m_PxPerMs); };

            // Rows (y from the top of the scrolled content): scopes, the three lanes, the resources heading, the resources.
            const float scopesHeight = std::max<float>(static_cast<float>(scopeRows), 1.0f) * kScopeRow + 8.0f;
            const float lanesTop = scopesHeight;
            const float resourcesTop = lanesTop + 3.0f * kLane + 8.0f;
            const float contentHeight = resourcesTop + kHeading + static_cast<float>(lives.size()) * kResourceRow + 12.0f;
            const float viewTop = b.Min.y + kRuler;
            m_ScrollY = std::clamp(m_ScrollY, 0.0f, std::max(0.0f, contentHeight - (b.Max.y - viewTop)));
            const auto yOf = [&](float y) { return viewTop + y - m_ScrollY; };
            std::string tip;
            const auto pointerIn = [&](NoxUI::UIVec2 min, NoxUI::UIVec2 max)
            {
                return m_Inside && m_Pointer.x >= min.x && m_Pointer.x <= max.x && m_Pointer.y >= min.y && m_Pointer.y <= max.y;
            };
            const auto drawName = [&](const std::string& name, NoxUI::UIVec2 min, NoxUI::UIVec2 max, float size, NoxUI::UIColor colour)
            {
                const float left = std::max(min.x, timeLeft) + 6.0f;
                const float room = max.x - left - 4.0f;
                if (room < 18.0f)
                    return;
                const std::string shown = NoxUI::UILabel::ElideText(name, nullptr, size, room);
                const float height = NoxUI::UILabel::MeasureText(shown, nullptr, size).y;
                d.AddText(shown, nullptr, { left, (min.y + max.y - height) * 0.5f }, size, colour);
            };

            // Grid lines every "nice" step (1 / 2 / 5 x 10^n ms, about 110 px apart).
            const double rawStep = 110.0 / m_PxPerMs;
            const double magnitude = std::pow(10.0, std::floor(std::log10(rawStep)));
            const double step = rawStep / magnitude < 2.0 ? 2.0 * magnitude : rawStep / magnitude < 5.0 ? 5.0 * magnitude : 10.0 * magnitude;
            d.PushClipRect({ timeLeft, b.Min.y }, b.Max);
            for (double ms = std::floor(m_StartMs / step) * step; xOf(ms) < b.Max.x; ms += step)
            {
                const float x = xOf(ms);
                if (x < timeLeft - 1.0f)
                    continue;
                d.AddRoundedRect({ x, b.Min.y + kRuler - 6.0f }, { x + 1.0f, b.Max.y }, line);
                const int decimals = step >= 1.0 ? 0 : step >= 0.1 ? 1 : step >= 0.01 ? 2 : 3;
                d.AddText(std::format("{:.{}f} ms", ms, decimals), nullptr, { x + 4.0f, b.Min.y + 6.0f }, kSmallSize, muted);
            }
            d.PopClipRect();
            d.AddRoundedRect({ b.Min.x, b.Min.y + kRuler - 1.0f }, { b.Max.x, b.Min.y + kRuler }, line);

            d.PushClipRect({ b.Min.x, viewTop }, b.Max);
            // Row labels and separators.
            const auto label = [&](const char* name, float y, float height, bool strong)
            {
                const float top = yOf(y);
                d.AddRoundedRect({ b.Min.x, top + height - 1.0f }, { b.Max.x, top + height }, line);
                const float textHeight = NoxUI::UILabel::MeasureText(name, nullptr, kTextSize).y;
                d.AddText(name, nullptr, { b.Min.x + 16.0f, top + (height - textHeight) * 0.5f }, kTextSize, strong ? text : muted);
            };
            label("Scopes", 0.0f, scopesHeight, false);
            static constexpr const char* kLaneNames[3] = { "Graphics", "Async Compute", "Transfer" };
            for (int lane = 0; lane < 3; ++lane)
                label(kLaneNames[lane], lanesTop + kLane * lane, kLane, true);
            label(std::format("Resources ({})", lives.size()).c_str(), resourcesTop, kHeading, false);

            d.PushClipRect({ timeLeft, viewTop }, b.Max);
            // Scopes band.
            for (const ScopeBar& bar : scopeBars)
            {
                const NoxUI::UIVec2 min{ xOf(bar.Scope->StartMs), yOf(4.0f + kScopeRow * bar.Row) };
                const NoxUI::UIVec2 max{ std::max(xOf(bar.Scope->EndMs), min.x + 1.0f), min.y + kScopeRow - 3.0f };
                d.AddRoundedRect(min, max, scopeFill, glm::vec4(2.0f));
                drawName(bar.Scope->Name, min, max, kSmallSize, text);
                if (pointerIn(min, max))
                    tip = std::format("{}  {:.3f} ms", bar.Scope->Name, bar.Scope->EndMs - bar.Scope->StartMs);
            }
            // Lanes: empty ones say so.
            int laneCount[3] = { 0, 0, 0 };
            for (const Block& block : blocks)
                ++laneCount[block.Lane];
            static constexpr const char* kEmpty[3] = { "No graphics passes this frame", "No async compute passes this frame", "No transfer passes this frame" };
            for (int lane = 0; lane < 3; ++lane)
            {
                if (laneCount[lane] > 0)
                    continue;
                const float height = NoxUI::UILabel::MeasureText(kEmpty[lane], nullptr, kSmallSize).y;
                d.AddText(kEmpty[lane], nullptr, { timeLeft + 8.0f, yOf(lanesTop + kLane * lane) + (kLane - height) * 0.5f }, kSmallSize, muted);
            }
            const auto laneBox = [&](const Block& block, NoxUI::UIVec2& min, NoxUI::UIVec2& max)
            {
                min = { xOf(block.Start), yOf(lanesTop + kLane * block.Lane + 8.0f) };
                max = { std::max(xOf(block.End), min.x + 2.0f), min.y + kLane - 16.0f };
            };
            // Cross-queue waits first (under the blocks): the timeline-semaphore waits the render graph really submitted
            // (RGFrameReport::QueueWaits). A fork runs from the end of the graphics pass whose submission signals to the start of the
            // async pass that waits; a join from the end of the async pass to the start of the graphics pass that waits. A dot marks
            // the waiting end; hovering a line names both passes.
            const auto distanceToBezier = [](glm::vec2 p, glm::vec2 a, glm::vec2 b1, glm::vec2 b2, glm::vec2 c)
            {
                float best = 1e9f;
                for (int i = 0; i <= 24; ++i)
                {
                    const float t = static_cast<float>(i) / 24.0f, u = 1.0f - t;
                    const glm::vec2 q = u * u * u * a + 3.0f * u * u * t * b1 + 3.0f * u * t * t * b2 + t * t * t * c;
                    best = std::min(best, glm::length(q - p));
                }
                return best;
            };
            for (const nri::RGFrameReport::QueueWait& wait : report->QueueWaits)
            {
                if (wait.SignalPass >= passEnd.size() || wait.WaitPass >= passStart.size() || passEnd[wait.SignalPass] < 0.0 ||
                    passStart[wait.WaitPass] < 0.0)
                    continue; // a pass without a timed scope this frame
                const float graphicsBottom = yOf(lanesTop + kLane - 8.0f), asyncTop = yOf(lanesTop + kLane + 8.0f);
                const glm::vec2 a{ xOf(passEnd[wait.SignalPass]), wait.Join ? asyncTop : graphicsBottom };
                const glm::vec2 c{ xOf(passStart[wait.WaitPass]), wait.Join ? graphicsBottom : asyncTop };
                const glm::vec2 b1{ a.x, (a.y + c.y) * 0.5f }, b2{ c.x, (a.y + c.y) * 0.5f };
                const bool hovered = m_Inside && distanceToBezier({ m_Pointer.x, m_Pointer.y }, a, b1, b2, c) < 5.0f;
                d.AddBezier(a, b1, b2, c, hovered ? 2.5f : 1.5f, fence);
                d.AddRoundedRect({ c.x - 3.0f, c.y - 3.0f }, { c.x + 3.0f, c.y + 3.0f }, fence, glm::vec4(3.0f));
                if (hovered)
                {
                    const char* signalName = report->Passes[wait.SignalPass].Name ? report->Passes[wait.SignalPass].Name : "(unnamed)";
                    const char* waitName = report->Passes[wait.WaitPass].Name ? report->Passes[wait.WaitPass].Name : "(unnamed)";
                    tip = wait.Join ? std::format("Join: {} (Graphics) waits for {} (Async Compute)", waitName, signalName)
                                    : std::format("Fork: {} (Async Compute) waits for {} (Graphics)", waitName, signalName);
                }
            }
            for (const Block& block : blocks)
            {
                NoxUI::UIVec2 min, max;
                laneBox(block, min, max);
                if (max.x < timeLeft || min.x > b.Max.x)
                    continue;
                const nri::RGFrameReport::Pass& pass = report->Passes[block.Pass];
                const bool hovered = pointerIn(min, max);
                d.AddRoundedRect(min, max, hovered ? hover : passFill, glm::vec4(3.0f));
                if (block.Lane == 1)
                    d.AddRoundedRect(min, { std::min(min.x + 3.0f, max.x), max.y }, async, glm::vec4(3.0f, 0.0f, 0.0f, 3.0f));
                if (pass.Barriers > 0)
                    d.AddRoundedRect({ min.x - 1.0f, min.y - 4.0f }, { min.x + 1.0f, max.y + 4.0f }, barrier);
                if (*m_PickedPass == block.Pass)
                {
                    d.AddRoundedRect(min, { max.x, min.y + 1.5f }, picked);
                    d.AddRoundedRect({ min.x, max.y - 1.5f }, max, picked);
                    d.AddRoundedRect(min, { min.x + 1.5f, max.y }, picked);
                    d.AddRoundedRect({ max.x - 1.5f, min.y }, max, picked);
                }
                drawName(pass.Name ? pass.Name : "", { min.x + (block.Lane == 1 ? 3.0f : 0.0f), min.y }, max, kTextSize, text);
                m_Hits.push_back({ min, max, block.Pass, ~0ull });
                if (hovered)
                    tip = std::format("{}  {:.3f} ms  ({}){}", pass.Name ? pass.Name : "", block.End - block.Start, kLaneNames[block.Lane],
                                      pass.Barriers > 0 ? std::format(", {} barrier(s) before it", pass.Barriers) : std::string());
            }
            // Resources band.
            for (size_t row = 0; row < lives.size(); ++row)
            {
                const Life& life = lives[row];
                const float top = yOf(resourcesTop + kHeading + kResourceRow * static_cast<float>(row));
                if (top + kResourceRow < viewTop || top > b.Max.y)
                    continue;
                const NoxUI::UIVec2 min{ xOf(life.Start), top + 2.0f };
                const NoxUI::UIVec2 max{ std::max(xOf(life.End), min.x + 2.0f), top + kResourceRow - 2.0f };
                const auto use = touched.find(life.Id);
                NoxUI::UIColor fill = resourceFill;
                if (use != touched.end())
                {
                    fill = use->second == 1 ? read : write;
                    fill.a = 0.45f;
                }
                const bool hovered = pointerIn(min, max);
                if (hovered)
                    fill.a = std::min(1.0f, fill.a + 0.15f);
                d.AddRoundedRect(min, max, fill, glm::vec4(2.0f));
                if (*m_PickedResource == life.Id)
                {
                    d.AddRoundedRect(min, { max.x, min.y + 1.0f }, picked);
                    d.AddRoundedRect({ min.x, max.y - 1.0f }, max, picked);
                }
                const std::string name = life.Resource->Name ? life.Resource->Name : "";
                drawName(name, min, max, kSmallSize, text);
                m_Hits.push_back({ min, max, UINT32_MAX, life.Id });
                if (hovered)
                    tip = std::format("{}  ({})  alive {:.3f} ms", name, (life.Id & 1) == 0 ? "texture" : "buffer", life.End - life.Start);
            }
            d.PopClipRect();
            d.PopClipRect();

            // A thin bar at the right when there is more below.
            const float viewHeight = b.Max.y - viewTop;
            if (contentHeight > viewHeight)
            {
                const float thumb = std::max(24.0f, viewHeight * viewHeight / contentHeight);
                const float at = viewTop + (viewHeight - thumb) * (m_ScrollY / (contentHeight - viewHeight));
                d.AddRoundedRect({ b.Max.x - 6.0f, at }, { b.Max.x - 2.0f, at + thumb }, muted, glm::vec4(2.0f));
            }
            d.PopClipRect();
            if (Tooltip != tip)
                Tooltip = tip;
        }

    private:
        struct Hit
        {
            NoxUI::UIVec2 Min, Max;
            uint32_t Pass;
            uint64_t Resource;
        };
        static constexpr float kLabelWidth = 150.0f;
        static constexpr float kRuler = 30.0f;
        static constexpr float kScopeRow = 22.0f;
        static constexpr float kLane = 48.0f;
        static constexpr float kHeading = 30.0f;
        static constexpr float kResourceRow = 22.0f;
        static constexpr float kTextSize = 14.0f;
        static constexpr float kSmallSize = 13.0f;

        const RenderGraphTimedFrame* m_Frame;
        const nri::RGFrameReport* const* m_Report;
        uint32_t* m_PickedPass;
        uint64_t* m_PickedResource;
        std::vector<Hit> m_Hits;
        double m_StartMs = 0.0;
        float m_PxPerMs = 0.0f;
        float m_ScrollY = 0.0f;
        bool m_UserZoomed = false;
        bool m_Pressed = false;
        bool m_Dragged = false;
        bool m_Inside = false;
        NoxUI::UIVec2 m_PressAt{ 0.0f, 0.0f };
        NoxUI::UIVec2 m_Last{ 0.0f, 0.0f };
        NoxUI::UIVec2 m_Pointer{ 0.0f, 0.0f };
    };

    // One frame the Timeline can show: the Profiler kept its GPU scopes and the panel kept the render graph's report of it.
    struct RenderGraphFrameEntry
    {
        uint64_t Number = 0;
        double GpuMs = 0.0;
    };

    // The Timeline's frame picker (Unreal's Timing Insights Frames track): one bar per recent frame, as tall as its GPU time, the
    // newest at the right; the shown frame is highlighted, hovering names a frame, a click shows it (and turns Live off).
    class RenderGraphFrameStrip final : public NoxUI::UIElement
    {
    public:
        RenderGraphFrameStrip(const std::vector<RenderGraphFrameEntry>* frames, const uint64_t* shown, std::function<void(uint64_t)> onPick)
            : m_Frames(frames), m_Shown(shown), m_OnPick(std::move(onPick))
        {
            HitTestMode = NoxUI::UIHitTestMode::Self;
            WidthMode = NoxUI::UISizeMode::Fill;
            HeightMode = NoxUI::UISizeMode::Fixed;
            FixedSize = { 0.0f, kHeight };
        }

        bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
        {
            m_Pointer = e.Position;
            m_Inside = true;
            return true;
        }
        bool OnPointerLeave(const NoxUI::UIPointerEvent&) override
        {
            m_Inside = false;
            return false;
        }
        bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
        {
            if (e.Button != 1)
                return false;
            const size_t index = FrameAt(e.Position.x);
            if (index < m_Frames->size() && m_OnPick)
                m_OnPick((*m_Frames)[index].Number);
            return true;
        }

    protected:
        NoxUI::UIVec2 ComputeDesiredSize() override { return { 0.0f, kHeight }; }

        void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme& theme) override
        {
            const NoxUI::UIRect b = GetBounds();
            const auto token = [&](const char* name, NoxUI::UIColor fallback) { return theme.GetToken(name, fallback); };
            const NoxUI::UIColor text = token("Text", { 1.0f, 0.98f, 0.93f, 1.0f });
            const NoxUI::UIColor muted = token("TextMuted", { 0.44f, 0.48f, 0.55f, 1.0f });
            const NoxUI::UIColor line = token("Border", { 0.18f, 0.21f, 0.26f, 1.0f });
            const NoxUI::UIColor bar = token("RenderGraphFrame", { 0.42f, 0.80f, 1.0f, 0.55f });
            const NoxUI::UIColor shownColour = token("RenderGraphPassPicked", { 1.0f, 0.98f, 0.93f, 1.0f });
            const NoxUI::UIColor hoverColour = token("RenderGraphAsync", { 0.42f, 0.80f, 1.0f, 1.0f });

            d.PushClipRect(b.Min, b.Max);
            d.AddRoundedRect({ b.Min.x, b.Max.y - 1.0f }, b.Max, line);
            const float labelHeight = NoxUI::UILabel::MeasureText("Frames", nullptr, kTextSize).y;
            d.AddText("Frames", nullptr, { b.Min.x + 16.0f, b.Min.y + 10.0f }, kTextSize, text);
            std::string tip;
            if (m_Frames->empty())
            {
                d.AddText("No timed frames yet", nullptr, { b.Min.x + kLabelWidth, b.Min.y + (kHeight - labelHeight) * 0.5f }, kSmallSize, muted);
            }
            else
            {
                double maxMs = 0.0;
                for (const RenderGraphFrameEntry& frame : *m_Frames)
                    maxMs = std::max(maxMs, frame.GpuMs);
                maxMs = std::max(maxMs, 0.001);
                d.AddText(std::format("max {:.2f} ms", maxMs), nullptr, { b.Min.x + 16.0f, b.Min.y + 12.0f + labelHeight }, kSmallSize, muted);
                const float top = b.Min.y + 8.0f, bottom = b.Max.y - 6.0f;
                const size_t hovered = m_Inside ? FrameAt(m_Pointer.x) : SIZE_MAX;
                for (size_t index = 0; index < m_Frames->size(); ++index)
                {
                    const RenderGraphFrameEntry& frame = (*m_Frames)[index];
                    const float right = BarRight(index);
                    if (right < b.Min.x + kLabelWidth)
                        break;
                    const float height = std::max(2.0f, static_cast<float>(frame.GpuMs / maxMs) * (bottom - top));
                    const bool isShown = frame.Number == *m_Shown;
                    d.AddRoundedRect({ right - kBar, bottom - height }, { right, bottom },
                                     isShown ? shownColour : index == hovered ? hoverColour : bar, glm::vec4(1.0f));
                    if (index == hovered)
                        tip = std::format("Frame {}  ·  GPU {:.2f} ms{}", frame.Number, frame.GpuMs, isShown ? "  (shown)" : "  ·  click to show it");
                }
            }
            d.PopClipRect();
            if (Tooltip != tip)
                Tooltip = tip;
        }

    private:
        static constexpr float kHeight = 56.0f;
        static constexpr float kLabelWidth = 150.0f; // the Timeline's label column
        static constexpr float kBar = 6.0f;
        static constexpr float kGap = 2.0f;
        static constexpr float kTextSize = 14.0f;
        static constexpr float kSmallSize = 13.0f;

        // Frames are listed oldest first; the newest bar ends at the right edge.
        float BarRight(size_t index) const
        {
            const size_t fromNewest = m_Frames->size() - 1 - index;
            return GetBounds().Max.x - 12.0f - static_cast<float>(fromNewest) * (kBar + kGap);
        }
        size_t FrameAt(float x) const
        {
            for (size_t index = 0; index < m_Frames->size(); ++index)
            {
                const float right = BarRight(index);
                if (right < GetBounds().Min.x + kLabelWidth)
                    continue;
                if (x >= right - kBar - kGap * 0.5f && x <= right + kGap * 0.5f)
                    return index;
            }
            return SIZE_MAX;
        }

        const std::vector<RenderGraphFrameEntry>* m_Frames;
        const uint64_t* m_Shown;
        std::function<void(uint64_t)> m_OnPick;
        bool m_Inside = false;
        NoxUI::UIVec2 m_Pointer{ 0.0f, 0.0f };
    };
}
