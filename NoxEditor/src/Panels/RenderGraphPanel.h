#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "NoxCore/Core/Ref.h"
#include "Panels/RenderGraphTimeline.h"

namespace NoxUI
{
        class UIContext;
        class UIElement;
    }

namespace Nox
{
    class Renderer;

    // Window > Render Graph (concepts B and C, the user's picks): a tool strip with the graph, culling and LOD switches and the views
    // at its right -- Passes (the pass table: groups, command buffer, CPU / GPU ms, mesh invocations, flags), Timeline (the default:
    // Unreal's RDG Insights, RenderGraphTimeline.h), Grid (the default: passes as columns by resources as rows, each cell a read or a write, a bar for each resource's
    // lifetime, filters, a side pane for the picked resource or pass), Resources (kind, size, format, memory, lifetime, pooled GPU
    // object; Inspect), Validation, Inspector (the texture inspector: mip, depth curve, exposure, channels, the value under the
    // pointer). The frame's counts sit in the footer. The graph's report is made only while the window is open.
    class RenderGraphPanel
    {
    public:
        explicit RenderGraphPanel(Renderer* renderer = nullptr) : m_Renderer(renderer) {}
        void SetRenderer(Renderer* renderer) { m_Renderer = renderer; }
        const Ref<NoxUI::UIElement>& BuildUI(NoxUI::UIContext* context);
        const Ref<NoxUI::UIElement>& GetRoot() const { return m_Root; }
        // Every frame: `shown` while the window is open (closed, the report and any inspection stop).
        void Update(bool shown);

    private:
        Renderer* m_Renderer = nullptr;
        Ref<NoxUI::UIElement> m_Root;
        void SetView(int view);

        uint32_t m_SelectedPass = ~0u;
        // The grid's pick: a resource (textures 2i, buffers 2i + 1, in report order) or a pass (m_SelectedPass); ~0: none.
        uint64_t m_PickedResource = ~0ull;
        // The grid's filters: pass and resource names (lower case), texture / buffer and kind chips.
        std::string m_PassFilter;
        std::string m_ResourceFilter;
        bool m_ShowTextures = true;
        bool m_ShowBuffers = true;
        bool m_ShowTransient = true;
        bool m_ShowHistory = true;
        bool m_ShowImported = true;
        int m_View = 1; // Passes, Timeline, Grid, Resources, Validation, Inspector
        // The Timeline view's frame (the newest with GPU times) and the graph's report taken with it.
        RenderGraphTimedFrame m_Timed;
        nri::RGFrameReport m_TimedReport;
        const nri::RGFrameReport* m_TimedReportView = &m_TimedReport;
        bool m_TimelineLive = true;
        std::string m_TimelineEmptyText = "Waiting for the GPU times (they arrive a few frames after the frame).";
        std::vector<Ref<NoxUI::UIElement>> m_Pages;
        std::function<void()> m_RefreshViews;
        bool m_ShowUnusedResources = false;
        float m_ExposureStops = 0.0f;
        bool m_WasShown = false;
    };
}
