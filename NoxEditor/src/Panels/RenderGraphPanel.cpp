#include "RenderGraphPanel.h"
#include "NoxCore/Profiling/FrameRecorder.h"
#include "Panels/PanelSplit.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <string_view>
#include <unordered_map>

#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Widgets/UIPropertyRows.h>
#include "Panels/TableView.h"
#include "Panels/RenderGraphTimeline.h"
#include "NoxCore/Profiling/Profiler.h"
#include <NRIRenderGraph/RGFrameReport.h>
#include "NoxCore/Renderer/Font.h"
#include "NoxCore/Renderer/Renderer.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Layout/UITabPanel.h>
#include <NoxUI/Widgets/UIImage.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include <cctype>

namespace Nox
{
    namespace
    {
        const char* FormatName(nri::ImageFormat format)
        {
            switch (format)
            {
            case NRI_FORMAT_NONE: return "-";
            case NRI_FORMAT_SURFACE: return "Surface";
            case NRI_FORMAT_RGBA8: return "RGBA8";
            case NRI_FORMAT_SRGBA8: return "SRGBA8";
            case NRI_FORMAT_R16_SFLOAT: return "R16F";
            case NRI_FORMAT_R10G10B10A2_UNORM: return "RGB10A2";
            case NRI_FORMAT_R16G16: return "RG16";
            case NRI_FORMAT_R32_SINT: return "R32I";
            case NRI_FORMAT_R32G32_UINT: return "RG32U";
            case NRI_FORMAT_R32G32B32A32_UINT: return "RGBA32U";
            case NRI_FORMAT_R32G32_SFLOAT: return "RG32F";
            case NRI_FORMAT_R16G16_SFLOAT: return "RG16F";
            case NRI_FORMAT_R16G16B16A16_SFLOAT: return "RGBA16F";
            case NRI_FORMAT_R32G32B32A32_SFLOAT: return "RGBA32F";
            default: return "other";
            }
        }
        const char* KindName(RGResourceKind kind)
        {
            switch (kind)
            {
            case RGResourceKind::Imported: return "Imported";
            case RGResourceKind::Transient: return "Transient";
            case RGResourceKind::History: return "History";
            }
            return "";
        }
        std::string FormatRate(double perSecond)
        {
            if (perSecond >= 1e12) return std::format("{:.2f}T", perSecond / 1e12);
            if (perSecond >= 1e9) return std::format("{:.2f}B", perSecond / 1e9);
            if (perSecond >= 1e6) return std::format("{:.2f}M", perSecond / 1e6);
            if (perSecond >= 1e3) return std::format("{:.2f}K", perSecond / 1e3);
            return std::format("{:.0f}", perSecond);
        }
        std::string FormatBytes(uint64_t bytes)
        {
            if (bytes >= 1024 * 1024) return std::format("{:.1f} MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
            if (bytes >= 1024) return std::format("{:.1f} KB", static_cast<double>(bytes) / 1024.0);
            return std::format("{} B", bytes);
        }
        constexpr NoxUI::UIThemeToken kCulled{ "RenderGraphCulled", { 0.5f, 0.5f, 0.5f, 1.0f } };
        constexpr NoxUI::UIThemeToken kGroup{ "RenderGraphGroup", { 0.55f, 0.75f, 1.0f, 1.0f } };
        constexpr NoxUI::UIThemeToken kWarning{ "Warning", { 1.0f, 0.80f, 0.40f, 1.0f } };
    }

    void RenderGraphPanel::Update(bool shown)
    {
        if (!m_Renderer)
            return;
        m_Renderer->getRenderGraph().SetReportEnabled(shown || FrameRecorder::Get().IsRecording());
        if (!shown)
        {
            if (m_WasShown && !m_Renderer->getTextureInspection().Name.empty())
                m_Renderer->setTextureInspection({}); // (closed: what it showed stops being copied)
            m_WasShown = false;
            return;
        }
        m_WasShown = true;

        // The Timeline view: the Profiler keeps each frame's GPU scopes with their times while its timeline captures (the Profiler
        // window turns it on and off every frame before this runs; the Timeline turns it on while it is shown).
#if NOX_PROFILE_STATS
        Profiler& profiler = Profiler::Get();
        if (m_View != 1)
            return;
        profiler.SetTimelineCapture(true);
        if (!profiler.IsGpuTimingAvailable())
        {
            m_TimelineEmptyText = "This GPU gives no timestamps, so the passes cannot be placed in time (the Passes view still lists them).";
            return;
        }
        m_TimelineEmptyText = "Waiting for the GPU times (they arrive a few frames after the frame).";

        // Keep the graph's report of each frame, keyed by the Profiler frame it was built in.
        const uint64_t built = m_Renderer->getRenderGraphReportProfilerFrame();
        if (built != 0 && (m_KeptReports.empty() || m_KeptReports.back().ProfilerFrame != built))
        {
            if (m_KeptReports.size() >= kKeptReports)
            {
                KeptReport recycled = std::move(m_KeptReports.front()); // (reuses the vectors' memory)
                m_KeptReports.pop_front();
                recycled.ProfilerFrame = built;
                recycled.Report = m_Renderer->getRenderGraph().GetReport();
                m_KeptReports.push_back(std::move(recycled));
            }
            else
                m_KeptReports.push_back({ built, m_Renderer->getRenderGraph().GetReport() });
        }
        const auto keptReport = [this](uint64_t frame) -> const nri::RGFrameReport*
        {
            for (auto it = m_KeptReports.rbegin(); it != m_KeptReports.rend(); ++it)
                if (it->ProfilerFrame == frame)
                    return &it->Report;
            return nullptr;
        };

        // The Frames strip: the timed frames (GPU times read back) whose report is kept, oldest first.
        m_FrameEntries.clear();
        for (uint32_t index = 0; index < profiler.GetTimelineFrameCount(); ++index)
        {
            const TimelineFrame& frame = profiler.GetTimelineFrame(index);
            if (!frame.Gpu.empty() && frame.GpuMs >= 0.0 && keptReport(frame.Number))
                m_FrameEntries.push_back({ frame.Number, frame.GpuMs });
        }

        // Which frame to show: Live, the newest; otherwise the picked one (kept as it is once it leaves the Profiler's history).
        uint64_t wanted = m_TimelineLive ? (m_FrameEntries.empty() ? 0 : m_FrameEntries.back().Number) : m_PickedFrame;
        if (wanted == 0 || (wanted == m_Timed.Number && m_Timed.Valid()))
            return;
        for (uint32_t index = profiler.GetTimelineFrameCount(); index-- > 0;)
        {
            const TimelineFrame& frame = profiler.GetTimelineFrame(index);
            if (frame.Number != wanted)
                continue;
            const nri::RGFrameReport* report = keptReport(frame.Number);
            if (frame.Gpu.empty() || frame.GpuMs < 0.0 || !report)
                break;
            int64_t origin = frame.Gpu.front().StartNs;
            for (const TimelineScope& scope : frame.Gpu)
                origin = std::min(origin, scope.StartNs);
            m_Timed.Number = frame.Number;
            m_Timed.GpuMs = frame.GpuMs;
            m_Timed.Scopes.clear();
            for (const TimelineScope& scope : frame.Gpu)
            {
                const ProfileScopeInfo* info = profiler.GetScopeInfo(scope.ScopeId);
                m_Timed.Scopes.push_back({ info && info->Name ? info->Name : "", scope.Lane, scope.Depth,
                                           static_cast<double>(scope.StartNs - origin) / 1e6, static_cast<double>(scope.EndNs - origin) / 1e6 });
            }
            m_TimedReport = *report; // that frame's own passes and resources
            break;
        }
#else
        m_TimelineEmptyText = "This build has no profiler data (NOX_PROFILE_STATS is off), so passes cannot be timed.";
#endif
    }

    namespace
    {
        // Grid colours (theme tokens, DefaultDark.nstyle): a write, a read, the bar of a resource's lifetime, the picked column's edge.
        constexpr NoxUI::UIThemeToken kWrite{ "RenderGraphWrite", { 1.0f, 0.80f, 0.40f, 1.0f } };
        constexpr NoxUI::UIThemeToken kRead{ "RenderGraphRead", { 0.42f, 0.80f, 1.0f, 1.0f } };
        constexpr NoxUI::UIThemeToken kLifetime{ "RenderGraphLifetime", { 0.20f, 0.23f, 0.28f, 1.0f } };
        constexpr NoxUI::UIThemeToken kColumnPicked{ "RenderGraphColumnPicked", { 1.0f, 0.98f, 0.93f, 1.0f } };
        constexpr NoxUI::UIThemeToken kGridText{ "Text", { 1.0f, 0.98f, 0.93f, 1.0f } };
        constexpr NoxUI::UIThemeToken kGridMuted{ "TextMuted", { 0.44f, 0.48f, 0.55f, 1.0f } };
        constexpr NoxUI::UIThemeToken kGridLine{ "Border", { 0.18f, 0.21f, 0.26f, 1.0f } };
        constexpr NoxUI::UIThemeToken kGridHover{ "RowHover", { 0.16f, 0.18f, 0.23f, 1.0f } };
        constexpr NoxUI::UIThemeToken kGridPicked{ "RowSelected", { 0.18f, 0.21f, 0.26f, 1.0f } };

        std::string Lower(std::string_view text)
        {
            std::string out(text);
            std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return out;
        }

        // What the grid shows for this frame's report with the filters: the executed passes as columns (with their group), the
        // resources they touch as rows, and what each pass does with each resource.
        struct GridFilters
        {
            const std::string* PassFilter = nullptr;
            const std::string* ResourceFilter = nullptr;
            const bool* Textures = nullptr;
            const bool* Buffers = nullptr;
            const bool* Transient = nullptr;
            const bool* History = nullptr;
            const bool* Imported = nullptr;
        };
        struct GridModel
        {
            struct Row
            {
                uint64_t Id = 0; // textures 2i, buffers 2i + 1
                const RGFrameReport::Resource* Resource = nullptr;
                bool IsTexture = true;
                int FirstColumn = -1, LastColumn = -1; // its lifetime over the shown columns
            };
            std::vector<uint32_t> Columns;      // pass indices, in execution order
            std::vector<const char*> Groups;    // each column's group (nullptr: none)
            std::vector<Row> Rows;
            std::vector<uint8_t> Cells;         // Rows x Columns: 1 read, 2 write
            uint32_t Culled = 0;
            uint8_t Cell(size_t row, size_t column) const { return Cells[row * Columns.size() + column]; }
        };

        void BuildGridModel(const RGFrameReport& report, const GridFilters& filters, GridModel& model)
        {
            model = GridModel{};
            // Each pass's group: the group row above it, one level up (the report's rows nest groups and passes by Depth).
            std::vector<const char*> passGroup(report.Passes.size(), nullptr);
            std::vector<const char*> groupAt;
            for (const RGFrameReport::Row& row : report.Rows)
            {
                if (row.Pass == RGInvalidIndex)
                {
                    groupAt.resize(row.Depth + 1, nullptr);
                    groupAt[row.Depth] = row.Name;
                    continue;
                }
                if (row.Pass < passGroup.size() && row.Depth > 0 && row.Depth - 1 < groupAt.size())
                    passGroup[row.Pass] = groupAt[row.Depth - 1];
            }
            const std::string passFilter = Lower(*filters.PassFilter);
            for (uint32_t pass = 0; pass < report.Passes.size(); ++pass)
            {
                const RGFrameReport::Pass& info = report.Passes[pass];
                if (info.Culled)
                {
                    ++model.Culled;
                    continue;
                }
                if (!passFilter.empty() && Lower(info.Name ? info.Name : "").find(passFilter) == std::string::npos)
                    continue;
                model.Columns.push_back(pass);
                model.Groups.push_back(passGroup[pass]);
            }

            const std::string resourceFilter = Lower(*filters.ResourceFilter);
            std::unordered_map<uint64_t, size_t> rowOf;
            const auto addRows = [&](const std::vector<RGFrameReport::Resource>& resources, bool textures)
            {
                if (!(textures ? *filters.Textures : *filters.Buffers))
                    return;
                for (uint32_t index = 0; index < resources.size(); ++index)
                {
                    const RGFrameReport::Resource& resource = resources[index];
                    if (resource.FirstPass == RGInvalidIndex)
                        continue;
                    if ((resource.Kind == RGResourceKind::Transient && !*filters.Transient) || (resource.Kind == RGResourceKind::History && !*filters.History) ||
                        (resource.Kind == RGResourceKind::Imported && !*filters.Imported))
                        continue;
                    if (!resourceFilter.empty() && Lower(resource.Name ? resource.Name : "").find(resourceFilter) == std::string::npos)
                        continue;
                    GridModel::Row row;
                    row.Id = static_cast<uint64_t>(index) * 2 + (textures ? 0 : 1);
                    row.Resource = &resource;
                    row.IsTexture = textures;
                    rowOf[row.Id] = model.Rows.size();
                    model.Rows.push_back(row);
                }
            };
            addRows(report.Textures, true);
            addRows(report.Buffers, false);

            model.Cells.assign(model.Rows.size() * model.Columns.size(), 0);
            for (size_t column = 0; column < model.Columns.size(); ++column)
            {
                const RGFrameReport::Pass& pass = report.Passes[model.Columns[column]];
                for (uint32_t index = pass.FirstAccess; index < pass.FirstAccess + pass.AccessCount && index < report.Accesses.size(); ++index)
                {
                    const RGFrameReport::Access& access = report.Accesses[index];
                    const auto found = rowOf.find(static_cast<uint64_t>(access.Resource) * 2 + (access.IsTexture ? 0 : 1));
                    if (found != rowOf.end())
                        model.Cells[found->second * model.Columns.size() + column] |= access.IsWrite ? 2 : 1;
                }
            }
            // Rows no shown pass touches go (a pass filter narrows the resources too); the rest get their lifetime in columns.
            std::vector<GridModel::Row> kept;
            std::vector<uint8_t> cells;
            for (size_t row = 0; row < model.Rows.size(); ++row)
            {
                GridModel::Row line = model.Rows[row];
                for (size_t column = 0; column < model.Columns.size(); ++column)
                {
                    if (model.Cell(row, column) == 0)
                        continue;
                    if (line.FirstColumn < 0)
                        line.FirstColumn = static_cast<int>(column);
                    line.LastColumn = static_cast<int>(column);
                }
                if (line.FirstColumn < 0)
                    continue;
                // Alive between its first and last use in the frame (passes the filter hides included).
                const auto lower = std::lower_bound(model.Columns.begin(), model.Columns.end(), line.Resource->FirstPass);
                const auto upper = std::upper_bound(model.Columns.begin(), model.Columns.end(), line.Resource->LastPass);
                if (lower != model.Columns.end())
                    line.FirstColumn = std::min(line.FirstColumn, static_cast<int>(lower - model.Columns.begin()));
                if (upper != model.Columns.begin())
                    line.LastColumn = std::max(line.LastColumn, static_cast<int>(upper - model.Columns.begin()) - 1);
                kept.push_back(line);
                cells.insert(cells.end(), model.Cells.begin() + row * model.Columns.size(), model.Cells.begin() + (row + 1) * model.Columns.size());
            }
            model.Rows = std::move(kept);
            model.Cells = std::move(cells);
        }

        // Passes (columns, names turned 45 degrees, their group's bracket above) by resources (rows): a write in RenderGraphWrite, a
        // read in RenderGraphRead, both split; the bar between a resource's first and last use. Wheel: up / down; Shift + wheel:
        // sideways. Click a row: that resource; click a column's name: that pass; click a cell: both.
        class RenderGraphGrid final : public NoxUI::UIElement
        {
        public:
            RenderGraphGrid(RenderGraph* graph, GridFilters filters, uint32_t* pickedPass, uint64_t* pickedResource)
                : m_Graph(graph), m_Filters(filters), m_PickedPass(pickedPass), m_PickedResource(pickedResource)
            {
                HitTestMode = NoxUI::UIHitTestMode::Self;
                WidthMode = NoxUI::UISizeMode::Fill;
                HeightMode = NoxUI::UISizeMode::Fill;
                ClipChildren = true;
            }

            bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
            {
                const bool sideways = (e.Modifiers & NoxUI::UIMod::Shift) != 0;
                m_ScrollX = std::max(0.0f, m_ScrollX - (sideways ? e.ScrollDelta.y : e.ScrollDelta.x) * 40.0f);
                if (!sideways)
                    m_ScrollY = std::max(0.0f, m_ScrollY - e.ScrollDelta.y * 40.0f);
                return true;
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
            bool OnPointerDown(const NoxUI::UIPointerEvent& e) override { return e.Button == 1; }
            bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
            {
                if (e.Button != 1)
                    return false;
                int row = -1, column = -1;
                bool header = false;
                HitAt(e.Position, row, column, header);
                if (header && column >= 0)
                {
                    *m_PickedPass = m_Model.Columns[column];
                    *m_PickedResource = ~0ull;
                }
                else if (row >= 0)
                {
                    *m_PickedResource = m_Model.Rows[row].Id;
                    if (column >= 0 && m_Model.Cell(row, column) != 0)
                        *m_PickedPass = m_Model.Columns[column];
                }
                return true;
            }

        protected:
            NoxUI::UIVec2 ComputeDesiredSize() override { return { 0.0f, 0.0f }; }

            void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
            {
                const RGFrameReport& report = m_Graph->GetReport();
                BuildGridModel(report, m_Filters, m_Model);
                const NoxUI::UIRect b = GetBounds();
                d.PushClipRect(b.Min, b.Max);
                if (m_Model.Columns.empty() || m_Model.Rows.empty())
                {
                    d.AddText(report.Passes.empty() ? "No frame yet." : "Nothing matches the filters.", nullptr, { b.Min.x + 12.0f, b.Min.y + 12.0f }, kTextSize, kGridMuted.Get());
                    d.PopClipRect();
                    Tooltip.clear();
                    return;
                }

                // The header's height: the longest pass name turned 45 degrees, and the group brackets above.
                float longest = 0.0f;
                for (uint32_t pass : m_Model.Columns)
                    longest = std::max(longest, NoxUI::UILabel::MeasureText(report.Passes[pass].Name ? report.Passes[pass].Name : "", nullptr, kTextSize).x);
                m_Header = std::min(longest * 0.7072f + kBracket + 16.0f, 260.0f);
                ClampScroll();

                const NoxUI::UIColor text = kGridText.Get(), muted = kGridMuted.Get(), line = kGridLine.Get();
                const float left = b.Min.x + kNameWidth;
                const float top = b.Min.y + m_Header;
                const auto columnX = [&](size_t column) { return left + kColumn * (static_cast<float>(column) + 0.5f) - m_ScrollX; };
                const auto rowY = [&](size_t row) { return top + kRow * static_cast<float>(row) - m_ScrollY; };

                int hoverRow = -1, hoverColumn = -1;
                bool hoverHeader = false;
                if (m_Inside)
                    HitAt(m_Pointer, hoverRow, hoverColumn, hoverHeader);
                const int pickedColumn = PickedColumn();

                // Rows: hover / picked fill, the name and its kind, the lifetime bar, the cells.
                d.PushClipRect({ b.Min.x, top }, b.Max);
                const size_t firstRow = static_cast<size_t>(std::max(0.0f, m_ScrollY / kRow));
                for (size_t row = firstRow; row < m_Model.Rows.size(); ++row)
                {
                    const float y = rowY(row);
                    if (y > b.Max.y)
                        break;
                    const GridModel::Row& info = m_Model.Rows[row];
                    const bool picked = info.Id == *m_PickedResource;
                    if (picked || static_cast<int>(row) == hoverRow)
                        d.AddRoundedRect({ b.Min.x, y }, { b.Max.x, y + kRow }, picked ? kGridPicked.Get() : kGridHover.Get());
                    d.AddText(info.Resource->Name ? info.Resource->Name : "", nullptr, { b.Min.x + 12.0f, y + 5.0f }, kTextSize, text);
                    const char* kind = info.IsTexture ? "texture" : "buffer";
                    d.AddText(kind, nullptr, { left - 12.0f - NoxUI::UILabel::MeasureText(kind, nullptr, kSmallSize).x, y + 7.0f }, kSmallSize, muted);
                }
                d.PopClipRect();

                d.PushClipRect({ left, b.Min.y }, b.Max);
                const size_t firstColumn = static_cast<size_t>(std::max(0.0f, m_ScrollX / kColumn));
                const float bottom = std::min(b.Max.y, rowY(m_Model.Rows.size()));
                for (size_t column = firstColumn; column < m_Model.Columns.size(); ++column)
                {
                    const float x = columnX(column);
                    if (x - kColumn > b.Max.x)
                        break;
                    d.AddRoundedRect({ x - 0.5f, top }, { x + 0.5f, bottom }, line);
                }
                d.PushClipRect({ left, top }, b.Max);
                for (size_t row = firstRow; row < m_Model.Rows.size(); ++row)
                {
                    const float y = rowY(row);
                    if (y > b.Max.y)
                        break;
                    const GridModel::Row& info = m_Model.Rows[row];
                    const float middle = y + kRow * 0.5f;
                    d.AddRoundedRect({ columnX(info.FirstColumn), middle - 2.0f }, { columnX(info.LastColumn), middle + 2.0f }, kLifetime.Get(), glm::vec4(2.0f));
                    for (size_t column = firstColumn; column < m_Model.Columns.size(); ++column)
                    {
                        const float x = columnX(column);
                        if (x - kColumn > b.Max.x)
                            break;
                        const uint8_t cell = m_Model.Cell(row, column);
                        if (cell == 0)
                            continue;
                        const glm::vec2 min{ x - kCell * 0.5f, middle - kCell * 0.5f }, max{ x + kCell * 0.5f, middle + kCell * 0.5f };
                        if (cell == 3)
                        {
                            d.AddRoundedRect(min, { x, max.y }, kRead.Get(), glm::vec4(3.0f, 0.0f, 0.0f, 3.0f));
                            d.AddRoundedRect({ x, min.y }, max, kWrite.Get(), glm::vec4(0.0f, 3.0f, 3.0f, 0.0f));
                        }
                        else
                            d.AddRoundedRect(min, max, cell == 2 ? kWrite.Get() : kRead.Get(), glm::vec4(3.0f));
                    }
                }
                d.PopClipRect();
                if (pickedColumn >= 0)
                {
                    const float x = columnX(pickedColumn);
                    d.AddRoundedRect({ x - kColumn * 0.5f + 1.0f, top - 4.0f }, { x + kColumn * 0.5f - 1.0f, bottom + 4.0f }, glm::vec4(0.0f), glm::vec4(4.0f), 1.5f,
                                     kColumnPicked.Get());
                }

                // The header: group brackets, then each pass's name turned 45 degrees from the column's foot.
                d.PushClipRect({ left, b.Min.y }, { b.Max.x, top });
                for (size_t column = firstColumn; column < m_Model.Columns.size();)
                {
                    const char* group = m_Model.Groups[column];
                    size_t end = column + 1;
                    while (end < m_Model.Columns.size() && m_Model.Groups[end] == group)
                        ++end;
                    if (group && end - column > 1)
                    {
                        const float x0 = columnX(column) - kColumn * 0.4f, x1 = columnX(end - 1) + kColumn * 0.4f;
                        d.AddText(group, nullptr, { x0, b.Min.y + 4.0f }, kSmallSize, muted);
                        d.AddRoundedRect({ x0, b.Min.y + kBracket - 3.0f }, { x1, b.Min.y + kBracket - 2.0f }, muted);
                    }
                    if (columnX(column) > b.Max.x)
                        break;
                    column = end;
                }
                for (size_t column = firstColumn; column < m_Model.Columns.size(); ++column)
                {
                    const float x = columnX(column);
                    if (x > b.Max.x + m_Header)
                        break;
                    const char* name = report.Passes[m_Model.Columns[column]].Name;
                    const bool strong = static_cast<int>(column) == pickedColumn || static_cast<int>(column) == hoverColumn;
                    const size_t firstPrimitive = d.GetPrimitives().size(), firstClip = d.GetClipRects().size();
                    const glm::vec2 foot{ x - 4.0f, top - 8.0f };
                    d.PushForceMSDF(); // (sharp when turned, as NoxUI draws a rotated element's text)
                    d.AddText(name ? name : "", nullptr, { foot.x, foot.y - kTextSize * 0.6f }, kTextSize, strong ? text : muted);
                    d.PopForceMSDF();
                    d.TransformRange(firstPrimitive, firstClip, foot, glm::vec2(0.0f), glm::vec2(1.0f), 1.0f, -45.0f);
                }
                d.PopClipRect();
                d.PopClipRect();
                d.PopClipRect();

                // What is under the pointer, as the tooltip.
                std::string tip;
                if (hoverRow >= 0 && hoverColumn >= 0 && !hoverHeader)
                {
                    const uint8_t cell = m_Model.Cell(hoverRow, hoverColumn);
                    const char* pass = report.Passes[m_Model.Columns[hoverColumn]].Name;
                    const char* resource = m_Model.Rows[hoverRow].Resource->Name;
                    tip = cell == 0 ? std::string() : std::format("{} {} {}", pass ? pass : "", cell == 3 ? "reads and writes" : cell == 2 ? "writes" : "reads", resource ? resource : "");
                }
                if (Tooltip != tip)
                    Tooltip = tip;
            }

        private:
            static constexpr float kNameWidth = 240.0f;
            static constexpr float kColumn = 30.0f;
            static constexpr float kRow = 28.0f;
            static constexpr float kCell = 14.0f;
            static constexpr float kBracket = 24.0f;
            static constexpr float kTextSize = 14.0f;
            static constexpr float kSmallSize = 13.0f;

            int PickedColumn() const
            {
                for (size_t column = 0; column < m_Model.Columns.size(); ++column)
                    if (m_Model.Columns[column] == *m_PickedPass)
                        return static_cast<int>(column);
                return -1;
            }
            void ClampScroll()
            {
                const NoxUI::UIRect b = GetBounds();
                const float width = kColumn * static_cast<float>(m_Model.Columns.size()) + kColumn;
                const float height = kRow * static_cast<float>(m_Model.Rows.size()) + kRow;
                m_ScrollX = std::clamp(m_ScrollX, 0.0f, std::max(0.0f, width - (b.Width() - kNameWidth)));
                m_ScrollY = std::clamp(m_ScrollY, 0.0f, std::max(0.0f, height - (b.Height() - m_Header)));
            }
            void HitAt(NoxUI::UIVec2 point, int& row, int& column, bool& header) const
            {
                const NoxUI::UIRect b = GetBounds();
                row = column = -1;
                header = point.y < b.Min.y + m_Header;
                if (!b.Contains(point))
                    return;
                if (point.x >= b.Min.x + kNameWidth)
                {
                    // In the header a name runs up and to the right from its column's foot: follow it back down to the foot.
                    const float x = header ? point.x - (b.Min.y + m_Header - point.y) : point.x;
                    const int index = static_cast<int>(std::floor((x - b.Min.x - kNameWidth + m_ScrollX) / kColumn));
                    if (index >= 0 && index < static_cast<int>(m_Model.Columns.size()))
                        column = index;
                }
                if (!header)
                {
                    const int index = static_cast<int>(std::floor((point.y - b.Min.y - m_Header + m_ScrollY) / kRow));
                    if (index >= 0 && index < static_cast<int>(m_Model.Rows.size()))
                        row = index;
                }
            }

            RenderGraph* m_Graph = nullptr;
            GridFilters m_Filters;
            uint32_t* m_PickedPass = nullptr;
            uint64_t* m_PickedResource = nullptr;
            GridModel m_Model;
            float m_Header = 120.0f;
            float m_ScrollX = 0.0f, m_ScrollY = 0.0f;
            NoxUI::UIVec2 m_Pointer{ 0.0f, 0.0f };
            bool m_Inside = false;
        };

        // A tool strip button: icon (and text, or the icon alone), its tooltip.
        Ref<NoxUI::UIButton> ToolButton(const std::string& text, const char* icon, const std::string& tooltip, bool iconOnly, std::function<void()> onClick)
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
        // An on / off tool: "on" while `get` says so (kept in step once a frame).
        Ref<NoxUI::UIButton> ToggleButton(const std::string& text, const char* icon, const std::string& tooltip, bool iconOnly,
                                          std::function<bool()> get, std::function<void(bool)> set)
        {
            Ref<NoxUI::UIButton> button = ToolButton(text, icon, tooltip, iconOnly, [get, set]() { set(!get()); });
            NoxUI::UIButton* raw = button.get();
            NoxUI::AppendSync(*button, [raw, get]()
            {
                const char* variant = get() ? "on" : "";
                if (raw->StyleVariant != variant)
                    raw->StyleVariant = variant;
            });
            return button;
        }
        Ref<NoxUI::UIStackBox> ToolGroup(std::vector<Ref<NoxUI::UIElement>> children)
        {
            auto group = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
            for (Ref<NoxUI::UIElement>& child : children)
                group->AddChild(std::move(child));
            group->StyleClass = "ToolGroup";
            group->PaddingFromStyle = true;
            group->WidthMode = NoxUI::UISizeMode::Auto;
            group->HeightMode = NoxUI::UISizeMode::Auto;
            group->VAlign = NoxUI::UIAlignment::Center;
            return group;
        }
        Ref<NoxUI::UIElement> Filler()
        {
            auto filler = NoxUI::MakeUI<NoxUI::UIElement>();
            filler->WidthMode = NoxUI::UISizeMode::Fill;
            filler->HitTestMode = NoxUI::UIHitTestMode::None;
            return filler;
        }
        Ref<NoxUI::UILabel> MutedLabel(const std::string& text)
        {
            Ref<NoxUI::UILabel> label = NoxUI::Label(text).Get();
            label->StyleClass = "InspectorNote";
            label->VAlign = NoxUI::UIAlignment::Center;
            return label;
        }
    }

    void RenderGraphPanel::SetView(int view)
    {
        m_View = std::clamp(view, 0, static_cast<int>(m_Pages.size()) - 1);
        for (size_t page = 0; page < m_Pages.size(); ++page)
            m_Pages[page]->Visible = static_cast<int>(page) == m_View;
        if (m_RefreshViews)
            m_RefreshViews();
    }

    const Ref<NoxUI::UIElement>& RenderGraphPanel::BuildUI(NoxUI::UIContext* context)
    {
        // Theme classes: MaterialEditorRoot / MaterialEditorBody (a page with lines between its parts, as the asset windows),
        // ToolStrip / ToolGroup / ToolButton, PanelToolbar (the grid's filters), .RenderGraphSide (the side pane), PanelFooter.
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        root->StyleClass = "MaterialEditorRoot";
        root->DrawBackground = true;
        root->PaddingFromStyle = true;
        m_Root = root;
        Renderer* r = m_Renderer;
        if (!r)
            return m_Root;
        RenderGraph* graph = &r->getRenderGraph();

        // ---- The tool strip: the graph's switches, culling, LOD; the views at the right ----
        {
            auto strip = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            strip->StyleClass = "ToolStrip";
            strip->DrawBackground = true;
            strip->PaddingFromStyle = true;
            strip->WidthMode = NoxUI::UISizeMode::Fill;
            strip->HeightMode = NoxUI::UISizeMode::Auto;
            strip->VAlign = NoxUI::UIAlignment::Center;

            strip->AddChild(ToolGroup({
                ToggleButton("Validation", "lucide:shield-check", "Validation: checks every pass's reads and writes (messages in the Validation view)", true,
                             [graph]() { return graph->IsValidationEnabled(); }, [graph](bool v) { graph->SetValidationEnabled(v); }),
                ToggleButton("Parallel Recording", "lucide:split", "Parallel Recording: command buffers recorded on several threads", true,
                             [r]() { return r->isParallelCommandRecording(); }, [r](bool v) { r->setParallelCommandRecording(v); }) }));
            strip->AddChild(ToolGroup({
                ToggleButton("Blanket", nullptr, "Synchronization Blanket: one memory barrier after a pass whose writes a later pass uses", false,
                             [graph]() { return graph->GetSynchronization() == RGSynchronization::Blanket; },
                             [graph](bool) { graph->SetSynchronization(RGSynchronization::Blanket); }),
                ToggleButton("Precise", nullptr, "Synchronization Precise: per-resource barriers before the consuming pass", false,
                             [graph]() { return graph->GetSynchronization() == RGSynchronization::Precise; },
                             [graph](bool) { graph->SetSynchronization(RGSynchronization::Precise); }) }));
            Ref<NoxUI::UIButton> statistics = ToggleButton("Pipeline Statistics", "lucide:chart-column",
                "Pipeline Statistics: fragments and task / mesh shader invocations per raster pass (Passes view; queries cost GPU time)", true,
                []() { return Profiler::Get().IsPipelineStatisticsEnabled(); }, [](bool v) { Profiler::Get().SetPipelineStatisticsEnabled(v); });
            NoxUI::UIButton* statisticsRaw = statistics.get();
            NoxUI::AppendSync(*statistics, [statisticsRaw]()
            {
                const bool supported = Profiler::Get().IsPipelineStatisticsSupported();
                if (statisticsRaw->IsEnabled() != supported)
                    statisticsRaw->SetEnabled(supported);
            });
            strip->AddChild(ToolGroup({
                ToolButton(".dot", "lucide:file-down", "Export .dot: writes RenderGraph.dot next to the editor (GraphViz)", false,
                           [graph]() { WriteRenderGraphDot(graph->GetReport(), "RenderGraph.dot"); }),
                statistics }));
            strip->AddChild(ToolGroup({
                ToggleButton("Instance Culling", "lucide:boxes", "Instance Culling: instances outside the view are not drawn", true,
                             [r]() { return r->isInstanceCullingEnabled(); }, [r](bool v) { r->setInstanceCullingEnabled(v); }),
                ToggleButton("Occlusion Culling", "lucide:eye-off",
                             "Occlusion Culling (Hi-Z): instances hidden behind closer geometry, re-tested in phase 2 (off while the culling view is frozen)", true,
                             [r]() { return r->isOcclusionCullingEnabled(); }, [r](bool v) { r->setOcclusionCullingEnabled(v); }),
                ToggleButton("Meshlet Frustum", "lucide:pyramid", "Meshlet Frustum: also tests each meshlet of a visible instance against the frustum", true,
                             [r]() { return (r->getMeshletCulling() & shaderio::MESHLET_CULL_FRUSTUM) != 0; },
                             [r](bool v) { r->setMeshletCulling(v ? shaderio::MESHLET_CULL_FRUSTUM : 0u); }),
                ToggleButton("Freeze Culling View", "lucide:snowflake", "Freeze Culling View: culling keeps the camera of now while you fly around", true,
                             [r]() { return r->getFrozen(); }, [r](bool v) { r->setFrozen(v); }) }));

            Ref<NoxUI::UILabel> lodLabel = MutedLabel("LOD Error");
            Ref<NoxUI::UIDragScalar> lodError(new NoxUI::UIDragScalar(r->getLodErrorPixels(), 0.02f, [r](float v) { r->setLodErrorPixels(v); }));
            lodError->Min = 0.0f;
            lodError->Max = 8.0f;
            lodError->Format = "{:.2f}";
            lodError->Suffix = "px";
            lodError->Tooltip = "LOD Error (px): how far a simplified cluster may be from the original, in pixels on screen. Higher: simpler sooner.";
            lodLabel->Tooltip = lodError->Tooltip;
            lodError->WidthMode = NoxUI::UISizeMode::Fixed;
            lodError->MinSize = { 110.0f, 0.0f };
            lodError->MaxSize = { 110.0f, 1e6f };
            lodError->VAlign = NoxUI::UIAlignment::Center;
            NoxUI::UIDragScalar* lodRaw = lodError.get();
            NoxUI::AppendSync(*lodError, [lodRaw, r]()
            {
                if (!lodRaw->IsInteracting())
                    lodRaw->Value = r->getLodErrorPixels();
            });
            strip->AddChild(ToolGroup({ lodLabel, lodError,
                ToggleButton("Full Detail", "lucide:gem", "Full Detail: draws only the original clusters (no LOD), for comparison", true,
                             [r]() { return r->getLodFullDetail(); }, [r](bool v) { r->setLodFullDetail(v); }) }));
            strip->AddChild(Filler());

            // The views: one picked at a time.
            static constexpr const char* kViewNames[6] = { "Passes", "Timeline", "Grid", "Resources", "Validation", "Inspector" };
            static constexpr const char* kViewIcons[6] = { "lucide:list-tree", "lucide:align-left", "lucide:grid-3x3", "lucide:layers", "lucide:shield-check", "lucide:scan-search" };
            static constexpr const char* kViewTips[6] = {
                "Passes: the pass table (groups, command buffer, CPU / GPU ms, mesh invocations, flags)",
                "Timeline: the frame as the GPU ran it, as Unreal's RDG Insights -- scopes, one lane per queue with each pass as wide as its "
                "GPU time, barriers, async compute, and each resource's lifetime",
                "Grid: passes by resources -- who writes and reads what, and how long each resource lives",
                "Resources: kind, size, format, memory, lifetime and the pooled GPU object of each texture and buffer",
                "Validation: the graph's messages this frame",
                "Inspector: a texture picked with Inspect" };
            std::vector<Ref<NoxUI::UIElement>> viewButtons;
            std::vector<NoxUI::UIButton*> viewRaw;
            for (int view = 0; view < 6; ++view)
            {
                Ref<NoxUI::UIButton> button = ToolButton(kViewNames[view], kViewIcons[view], kViewTips[view], false, [this, view]() { SetView(view); });
                viewRaw.push_back(button.get());
                viewButtons.push_back(button);
            }
            strip->AddChild(ToolGroup(std::move(viewButtons)));
            m_RefreshViews = [this, viewRaw]()
            {
                for (size_t view = 0; view < viewRaw.size(); ++view)
                    viewRaw[view]->StyleVariant = static_cast<int>(view) == m_View ? "on" : "";
            };
            NoxUI::UIButton* validationButton = viewRaw[4];
            NoxUI::AppendSync(*strip, [validationButton, graph]()
            {
                const size_t count = graph->GetReport().ValidationMessages.size();
                const std::string text = count > 0 ? std::format("Validation ({})", count) : std::string("Validation");
                if (validationButton->GetText() != text)
                    validationButton->SetText(text);
            });
            root->AddChild(strip);
        }

        auto pages = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        pages->WidthMode = NoxUI::UISizeMode::Fill;
        pages->HeightMode = NoxUI::UISizeMode::Fill;
        root->AddChild(pages);
        const auto addPage = [this, pages](const Ref<NoxUI::UIElement>& page)
        {
            page->WidthMode = NoxUI::UISizeMode::Fill;
            page->HeightMode = NoxUI::UISizeMode::Fill;
            pages->AddChild(page);
            m_Pages.push_back(page);
        };
        // (The table and text pages sit 8 in from the edges; the grid runs to them.)
        const auto paddedPage = [](float gap)
        {
            auto page = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, gap);
            page->Padding = NoxUI::UIThickness::All(8.0f);
            return page;
        };

        // The side pane (Timeline and Grid): the picked resource (its Resources columns, the passes using it, Inspect) or pass (its
        // Passes columns, its queue and GPU time, reads and writes). Rebuilt only when what it says changes.
        const auto makeSide = [this, graph, r]() -> Ref<NoxUI::UIElement>
        {
            // The side pane: the picked resource (its Resources columns, the passes using it, Inspect) or pass (its Passes columns,
            // reads and writes). Rebuilt only when what it says changes.
            auto side = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            side->StyleClass = "InspectorRoot";
            side->StyleClasses = { "RenderGraphSide" };
            side->PaddingFromStyle = true;
            side->WidthMode = NoxUI::UISizeMode::Auto;
            side->HeightMode = NoxUI::UISizeMode::Fill;
            auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
            scroll->WidthMode = NoxUI::UISizeMode::Fill;
            scroll->HeightMode = NoxUI::UISizeMode::Fill;
            auto content = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
            content->Padding = NoxUI::UIThickness::All(12.0f);
            content->WidthMode = NoxUI::UISizeMode::Fill;
            content->HeightMode = NoxUI::UISizeMode::Auto;
            scroll->AddChild(content);
            side->AddChild(scroll);

            struct Line
            {
                enum Kind { Title, Property, Heading, Use, Note, Inspect } Type;
                std::string A, B;
                int Tone = 0; // a use: 1 read, 2 write, 3 both
            };
            auto lastSignature = std::make_shared<std::string>("-");
            NoxUI::UIStackBox* contentRaw = content.get();
            NoxUI::AppendSync(*side, [this, graph, r, contentRaw, lastSignature]()
            {
                const RGFrameReport& report = graph->GetReport();
                std::vector<Line> lines;
                const auto passName = [&](uint32_t pass) { return pass < report.Passes.size() && report.Passes[pass].Name ? std::string(report.Passes[pass].Name) : std::string("-"); };
                const bool isTexture = (m_PickedResource & 1) == 0;
                const std::vector<RGFrameReport::Resource>& resources = isTexture ? report.Textures : report.Buffers;
                const uint32_t index = static_cast<uint32_t>(m_PickedResource / 2);
                if (m_PickedResource != ~0ull && index < resources.size())
                {
                    const RGFrameReport::Resource& resource = resources[index];
                    lines.push_back({ Line::Title, resource.Name ? resource.Name : "" });
                    lines.push_back({ Line::Property, "Kind", std::string(KindName(resource.Kind)) + (resource.ReadOnly ? " (read only)" : "") });
                    if (isTexture)
                    {
                        lines.push_back({ Line::Property, "Size", resource.Texture.MipLevels > 1 ? std::format("{}x{} ({} mips)", resource.Texture.Width, resource.Texture.Height, resource.Texture.MipLevels)
                                                                                               : std::format("{}x{}", resource.Texture.Width, resource.Texture.Height) });
                        lines.push_back({ Line::Property, "Format", FormatName(resource.Texture.Format) });
                    }
                    else
                        lines.push_back({ Line::Property, "Size", resource.Kind == RGResourceKind::Imported ? std::string("-") : FormatBytes(resource.Buffer.Size) });
                    lines.push_back({ Line::Property, "Memory", resource.Bytes > 0 ? FormatBytes(resource.Bytes) : std::string("-") });
                    if (resource.FirstPass != RGInvalidIndex)
                        lines.push_back({ Line::Property, "Lifetime", passName(resource.FirstPass) + " .. " + passName(resource.LastPass) });
                    if (resource.PhysicalId != RGInvalidIndex)
                        lines.push_back({ Line::Property, "GPU Object", std::format("#{}", resource.PhysicalId) });
                    lines.push_back({ Line::Heading, "Used by" });
                    for (uint32_t pass = 0; pass < report.Passes.size(); ++pass)
                    {
                        const RGFrameReport::Pass& info = report.Passes[pass];
                        int tone = 0;
                        for (uint32_t access = info.FirstAccess; access < info.FirstAccess + info.AccessCount && access < report.Accesses.size(); ++access)
                            if (report.Accesses[access].Resource == index && report.Accesses[access].IsTexture == isTexture)
                                tone |= report.Accesses[access].IsWrite ? 2 : 1;
                        if (tone != 0)
                            lines.push_back({ Line::Use, tone == 3 ? "read + write" : tone == 2 ? "write" : "read", passName(pass) + (info.Culled ? " (culled)" : ""), tone });
                    }
                    if (isTexture)
                        lines.push_back({ Line::Inspect, "Inspect" });
                }
                else if (m_SelectedPass < report.Passes.size())
                {
                    const RGFrameReport::Pass& pass = report.Passes[m_SelectedPass];
                    lines.push_back({ Line::Title, pass.Name ? pass.Name : "" });
                    lines.push_back({ Line::Property, "Command Buffer", pass.Culled ? std::string("culled") : std::to_string(pass.Chunk) });
                    if (!pass.Culled)
                        lines.push_back({ Line::Property, "CPU ms", std::format("{:.3f}", pass.RecordMs) });
                    // (Its GPU time and queue from the timed frame: the Timeline view's, a few frames older than the report.)
                    if (pass.Name && !pass.Culled)
                        for (const RenderGraphTimedScope& scope : m_Timed.Scopes)
                            if (scope.Name == pass.Name)
                            {
                                lines.push_back({ Line::Property, "Queue", scope.Lane == 2 ? "Transfer" : scope.Lane == 1 ? "Async Compute" : "Graphics" });
                                lines.push_back({ Line::Property, "GPU ms", std::format("{:.3f}", scope.EndMs - scope.StartMs) });
                                break;
                            }
                    std::string flags;
                    if (pass.Raster) flags += "Raster  ";
                    if (pass.Presents) flags += "Present  ";
                    if (pass.SynchronizeAfter) flags += "Sync  ";
                    if (pass.Barriers > 0) flags += std::format("{} barrier(s)  ", pass.Barriers);
                    for (uint32_t key = 0; key < report.ExclusiveKeys.size(); ++key)
                        if ((pass.ExclusiveMask & (1u << key)) != 0)
                            flags += std::format("[{}]  ", report.ExclusiveKeys[key]);
                    if (!flags.empty())
                        lines.push_back({ Line::Property, "Flags", flags });
                    for (int writes = 0; writes < 2; ++writes)
                    {
                        lines.push_back({ Line::Heading, writes ? "Writes" : "Reads" });
                        for (uint32_t access = pass.FirstAccess; access < pass.FirstAccess + pass.AccessCount && access < report.Accesses.size(); ++access)
                        {
                            const RGFrameReport::Access& info = report.Accesses[access];
                            const std::vector<RGFrameReport::Resource>& list = info.IsTexture ? report.Textures : report.Buffers;
                            if (info.IsWrite == (writes != 0) && info.Resource < list.size())
                                lines.push_back({ Line::Use, info.IsTexture ? "texture" : "buffer", list[info.Resource].Name ? list[info.Resource].Name : "", writes ? 2 : 1 });
                        }
                    }
                }
                else
                    lines.push_back({ Line::Note, "Click a resource (a row) or a pass (its name over the grid) to see it here." });

                std::string signature;
                for (const Line& line : lines)
                    signature += std::format("{}|{}|{}|{};", static_cast<int>(line.Type), line.A, line.B, line.Tone);
                if (signature == *lastSignature)
                    return;
                *lastSignature = signature;
                contentRaw->ClearChildren();
                for (const Line& line : lines)
                {
                    switch (line.Type)
                    {
                    case Line::Title:
                    {
                        Ref<NoxUI::UILabel> title = NoxUI::Label(line.A).Get();
                        title->StyleClass = "RenderGraphSideTitle";
                        contentRaw->AddChild(title);
                        break;
                    }
                    case Line::Heading:
                    {
                        Ref<NoxUI::UILabel> heading = MutedLabel(line.A);
                        heading->Margin = NoxUI::UIThickness{ 0.0f, 10.0f, 0.0f, 0.0f };
                        contentRaw->AddChild(heading);
                        break;
                    }
                    case Line::Note:
                    {
                        Ref<NoxUI::UILabel> note = MutedLabel(line.A);
                        note->WordWrap = true;
                        note->WidthMode = NoxUI::UISizeMode::Fill;
                        contentRaw->AddChild(note);
                        break;
                    }
                    case Line::Property:
                    case Line::Use:
                    {
                        Ref<NoxUI::UILabel> name = MutedLabel(line.A);
                        if (line.Type == Line::Use)
                        {
                            name->UseColorOverride = true;
                            name->ColorOverride = line.Tone == 1 ? kRead.Get() : kWrite.Get();
                        }
                        name->WidthMode = NoxUI::UISizeMode::Fixed;
                        name->MinSize = { 110.0f, 0.0f };
                        name->MaxSize = { 110.0f, 1e6f };
                        Ref<NoxUI::UILabel> value = NoxUI::Label(line.B).Get();
                        value->WordWrap = true;
                        value->WidthMode = NoxUI::UISizeMode::Fill;
                        Ref<NoxUI::UIElement> nameRef = name, valueRef = value;
                        contentRaw->AddChild(NoxUI::HStack(8.0f, { nameRef, valueRef }).FillWidth().Get());
                        break;
                    }
                    case Line::Inspect:
                    {
                        Ref<NoxUI::UIButton> inspect = ToolButton("Inspect", "lucide:scan-search", "Show this texture in the Inspector view", false, [this, r, graph]()
                        {
                            const RGFrameReport& now = graph->GetReport();
                            const uint32_t picked = static_cast<uint32_t>(m_PickedResource / 2);
                            if ((m_PickedResource & 1) != 0 || picked >= now.Textures.size())
                                return;
                            // (Its occurrence: how many textures of the same name come before it, as the Resources view counts them.)
                            uint32_t occurrence = 0;
                            for (uint32_t other = 0; other < picked; ++other)
                                occurrence += std::string_view(now.Textures[other].Name ? now.Textures[other].Name : "") == (now.Textures[picked].Name ? now.Textures[picked].Name : "") ? 1 : 0;
                            Renderer::TextureInspection inspection = r->getTextureInspection();
                            inspection.Name = now.Textures[picked].Name ? now.Textures[picked].Name : "";
                            inspection.Occurrence = occurrence;
                            inspection.Mip = 0;
                            r->setTextureInspection(inspection);
                            SetView(5);
                        });
                        inspect->StyleClass = "Button";
                        inspect->HAlign = NoxUI::UIAlignment::Start;
                        inspect->Margin = NoxUI::UIThickness{ 0.0f, 10.0f, 0.0f, 0.0f };
                        contentRaw->AddChild(inspect);
                        break;
                    }
                    }
                }
            });
            return side;
        };

        // ---- Passes ----
        {
            auto page = paddedPage(4.0f);
            page->WidthMode = NoxUI::UISizeMode::Fill;
            page->HeightMode = NoxUI::UISizeMode::Fill;
            Ref<TableView> table(new TableView());
            table->Columns = { { "Pass", 3.0f }, { "Command Buffer", 1.0f }, { "CPU ms", 0.8f }, { "GPU ms", 0.8f }, { "Mesh inv.", 0.9f }, { "Flags", 2.5f } };
            table->Fill = [this, graph](std::vector<TableView::Row>& out)
            {
                const RGFrameReport& report = graph->GetReport();
                std::unordered_map<std::string_view, double> gpuTimes;
#if NOX_PROFILE_STATS
                std::vector<ProfileScopeStats> scopes;
                Profiler::Get().GetGpuScopes(scopes);
                for (const ProfileScopeStats& scope : scopes)
                    gpuTimes[scope.Name] = scope.Timing.Avg;
#endif
                std::vector<ProfilePipelineStatistics> statistics;
                Profiler::Get().GetPipelineStatistics(statistics);
                const auto gpuTime = [&](const char* name) { const auto found = gpuTimes.find(name); return found != gpuTimes.end() ? std::format("{:.2f}", found->second) : std::string("-"); };
                const auto mesh = [&](const char* name)
                {
                    for (const ProfilePipelineStatistics& pass : statistics)
                        if (std::string_view(pass.Name) == name)
                            return std::format("{}", pass.MeshInvocations);
                    return std::string("-");
                };
                for (const RGFrameReport::Row& row : report.Rows)
                {
                    TableView::Row line;
                    line.Indent = static_cast<float>(row.Depth) * 14.0f;
                    if (row.Pass == RGInvalidIndex)
                    {
                        line.Cells = { row.Name ? row.Name : "", "", "", gpuTime(row.Name), "", "" };
                        line.Color = kGroup;
                        line.Id = ~0ull;
                        out.push_back(std::move(line));
                        continue;
                    }
                    const RGFrameReport::Pass& pass = report.Passes[row.Pass];
                    std::string flags;
                    if (pass.Raster) flags += "Raster ";
                    if (pass.Presents) flags += "Present ";
                    if (pass.SynchronizeAfter) flags += "Sync ";
                    if (pass.Barriers > 0) flags += std::format("{} barrier(s) ", pass.Barriers);
                    for (uint32_t key = 0; key < report.ExclusiveKeys.size(); ++key)
                        if ((pass.ExclusiveMask & (1u << key)) != 0)
                            flags += std::format("[{}] ", report.ExclusiveKeys[key]);
                    line.Cells = { pass.Name, pass.Culled ? std::string("culled") : std::to_string(pass.Chunk), pass.Culled ? std::string() : std::format("{:.3f}", pass.RecordMs),
                                   pass.Culled ? std::string() : gpuTime(pass.Name), !pass.Culled && pass.Raster ? mesh(pass.Name) : std::string(), flags };
                    line.Color = pass.Culled ? kCulled : line.Color;
                    line.Id = row.Pass;
                    line.Highlight = m_SelectedPass == row.Pass;
                    line.Tooltip = "Click: what it reads and writes";
                    out.push_back(std::move(line));
                }
            };
            table->OnRowClick = [this](const TableView::Row& row, int) { if (row.Id != ~0ull) m_SelectedPass = m_SelectedPass == row.Id ? ~0u : static_cast<uint32_t>(row.Id); };
            page->AddChild(table);
            auto accesses = NoxUI::Label("", 13.0f);
            Ref<NoxUI::UILabel> accessesRef = accesses;
            accessesRef->WordWrap = true;
            accessesRef->WidthMode = NoxUI::UISizeMode::Fill;
            page->AddChild(accessesRef);
            NoxUI::AppendSync(*page, [this, graph, accessesRef]()
            {
                const RGFrameReport& report = graph->GetReport();
                if (m_SelectedPass >= report.Passes.size())
                {
                    accessesRef->Text = "Click a pass for what it reads and writes.";
                    return;
                }
                const RGFrameReport::Pass& pass = report.Passes[m_SelectedPass];
                std::string text = std::string(pass.Name) + ":";
                for (uint32_t index = pass.FirstAccess; index < pass.FirstAccess + pass.AccessCount; ++index)
                {
                    const RGFrameReport::Access& access = report.Accesses[index];
                    const std::vector<RGFrameReport::Resource>& resources = access.IsTexture ? report.Textures : report.Buffers;
                    if (access.Resource < resources.size())
                        text += std::format("\n  {}  {}  {}", access.IsWrite ? "Write" : "Read ", access.IsTexture ? "texture" : "buffer ", resources[access.Resource].Name);
                }
                accessesRef->Text = text;
            });
            addPage(page);
        }

        // ---- Timeline: Unreal's RDG Insights (Scopes, the queues' lanes, Resources), the side pane ----
        {
            auto page = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            page->StyleClass = "MaterialEditorBody";
            page->PaddingFromStyle = true;
            auto main = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            main->WidthMode = NoxUI::UISizeMode::Fill;
            main->HeightMode = NoxUI::UISizeMode::Fill;
            Ref<RenderGraphTimeline> timeline(new RenderGraphTimeline(&m_Timed, &m_TimedReportView, &m_SelectedPass, &m_PickedResource));
            RenderGraphTimeline* timelineRaw = timeline.get();

            auto bar = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
            bar->StyleClass = "PanelToolbar";
            bar->PaddingFromStyle = true;
            bar->WidthMode = NoxUI::UISizeMode::Fill;
            bar->HeightMode = NoxUI::UISizeMode::Auto;
            bar->VAlign = NoxUI::UIAlignment::Center;
            bar->AddChild(ToolGroup({
                ToggleButton("Live", "lucide:radio", "Live: the newest timed frame, every frame; off: keep the shown frame (or pick one in Frames)", false,
                             [this]() { return m_TimelineLive; }, [this](bool v) { m_TimelineLive = v; if (!v) m_PickedFrame = m_Timed.Number; }),
                ToolButton("Fit", "lucide:maximize-2", "Fit: the whole frame in the width again", false, [timelineRaw]() { timelineRaw->Fit(); }) }));
            bar->AddChild(Filler());
            Ref<NoxUI::UILabel> frameLabel = MutedLabel("");
            NoxUI::UILabel* frameRaw = frameLabel.get();
            NoxUI::AppendSync(*frameLabel, [this, frameRaw, timelineRaw]()
            {
                timelineRaw->EmptyText = m_TimelineEmptyText;
                std::string text;
                if (m_Timed.Valid())
                {
                    uint32_t passes = 0;
                    for (const RGFrameReport::Pass& pass : m_TimedReport.Passes)
                        passes += pass.Culled ? 0 : 1;
                    text = std::format("Frame {}  ·  GPU {:.2f} ms  ·  {} passes", m_Timed.Number, m_Timed.GpuMs, passes);
                }
                if (frameRaw->Text != text)
                    frameRaw->Text = text;
            });
            bar->AddChild(frameLabel);
            Ref<NoxUI::UILabel> hint = MutedLabel("Frames: click a bar  ·  Wheel: zoom  ·  Drag: pan  ·  Click a pass: its reads and writes");
            hint->Margin = NoxUI::UIThickness{ 16.0f, 0.0f, 4.0f, 0.0f };
            bar->AddChild(hint);
            main->AddChild(bar);
            main->AddChild(Ref<RenderGraphFrameStrip>(new RenderGraphFrameStrip(&m_FrameEntries, &m_Timed.Number, [this](uint64_t frame)
            {
                m_TimelineLive = false;
                m_PickedFrame = frame;
            })));
            main->AddChild(timeline);
            // The timeline | the side pane, a divider between them (dragged width kept: PanelSplit).
            page->AddChild(MakeSidePanelSplit("RenderGraph.TimelineSide", main, makeSide(), false, "RenderGraphSide", 340.0f, 220.0f));
            addPage(page);
        }

        // ---- Grid: filters, the grid, the side pane ----
        {
            auto page = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 0.0f);
            page->StyleClass = "MaterialEditorBody";
            page->PaddingFromStyle = true;
            auto main = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
            main->WidthMode = NoxUI::UISizeMode::Fill;
            main->HeightMode = NoxUI::UISizeMode::Fill;

            auto filters = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
            filters->StyleClass = "PanelToolbar";
            filters->PaddingFromStyle = true;
            filters->WidthMode = NoxUI::UISizeMode::Fill;
            filters->HeightMode = NoxUI::UISizeMode::Auto;
            filters->VAlign = NoxUI::UIAlignment::Center;
            auto passSearch = NoxUI::MakeUI<NoxUI::UISearchBar>("Filter passes");
            passSearch->OnSearchChanged = [this](const std::string& text) { m_PassFilter = text; };
            auto resourceSearch = NoxUI::MakeUI<NoxUI::UISearchBar>("Filter resources");
            resourceSearch->OnSearchChanged = [this](const std::string& text) { m_ResourceFilter = text; };
            for (auto& search : { passSearch, resourceSearch })
            {
                search->WidthMode = NoxUI::UISizeMode::Fixed;
                search->MinSize = { 200.0f, 0.0f };
                search->MaxSize = { 200.0f, 1e6f };
                filters->AddChild(search);
            }
            const auto chip = [](const char* text, const char* icon, const char* tip, bool* value)
            {
                return ToggleButton(text, icon, tip, false, [value]() { return *value; }, [value](bool v) { *value = v; });
            };
            filters->AddChild(ToolGroup({ chip("Textures", "lucide:image", "Show textures", &m_ShowTextures),
                                          chip("Buffers", "lucide:database", "Show buffers", &m_ShowBuffers) }));
            filters->AddChild(ToolGroup({ chip("Transient", nullptr, "Show transient resources (made for this frame from the pool)", &m_ShowTransient),
                                          chip("History", nullptr, "Show history resources (kept from frame to frame)", &m_ShowHistory),
                                          chip("Imported", nullptr, "Show imported resources (made outside the graph: the swap chain, scene buffers)", &m_ShowImported) }));
            filters->AddChild(Filler());
            Ref<NoxUI::UILabel> culledLabel = MutedLabel("");
            NoxUI::UILabel* culledRaw = culledLabel.get();
            NoxUI::AppendSync(*culledLabel, [culledRaw, graph]()
            {
                uint32_t culled = 0;
                for (const RGFrameReport::Pass& pass : graph->GetReport().Passes)
                    culled += pass.Culled ? 1 : 0;
                const std::string text = culled > 0 ? std::format("{} culled passes hidden", culled) : std::string();
                if (culledRaw->Text != text)
                    culledRaw->Text = text;
            });
            filters->AddChild(culledLabel);
            main->AddChild(filters);

            GridFilters bindings{ &m_PassFilter, &m_ResourceFilter, &m_ShowTextures, &m_ShowBuffers, &m_ShowTransient, &m_ShowHistory, &m_ShowImported };
            main->AddChild(Ref<NoxUI::UIElement>(new RenderGraphGrid(graph, bindings, &m_SelectedPass, &m_PickedResource)));
            page->AddChild(MakeSidePanelSplit("RenderGraph.GridSide", main, makeSide(), false, "RenderGraphSide", 340.0f, 220.0f));
            addPage(page);
        }


        // ---- Resources ----
        {
            auto page = paddedPage(4.0f);
            page->WidthMode = NoxUI::UISizeMode::Fill;
            page->HeightMode = NoxUI::UISizeMode::Fill;
            NoxUI::UIPropertyRows rows(page, context);
            rows.Check("Show resources unused this frame", [this]() { return m_ShowUnusedResources; }, [this](bool v) { m_ShowUnusedResources = v; });
            Ref<TableView> table(new TableView());
            table->Columns = { { "Resource", 3.0f }, { "Kind", 1.2f }, { "Size", 1.4f }, { "Format", 1.0f }, { "Memory", 1.0f }, { "Lifetime", 2.2f }, { "GPU Object", 0.9f }, { "", 0.9f } };
            // Ids: textures 2i, buffers 2i+1 (in report order); names with their occurrence for the inspector.
            auto names = std::make_shared<std::unordered_map<uint64_t, std::pair<std::string, uint32_t>>>();
            table->Fill = [this, graph, r, names](std::vector<TableView::Row>& out)
            {
                const RGFrameReport& report = graph->GetReport();
                const float passCount = static_cast<float>(std::max<size_t>(report.Passes.size(), 1));
                const Renderer::TextureInspection& inspection = r->getTextureInspection();
                names->clear();
                const auto rowsOf = [&](const std::vector<RGFrameReport::Resource>& resources, bool textures)
                {
                    std::unordered_map<std::string_view, uint32_t> occurrences;
                    for (uint32_t index = 0; index < resources.size(); ++index)
                    {
                        const RGFrameReport::Resource& resource = resources[index];
                        const uint32_t occurrence = occurrences[resource.Name]++;
                        const bool used = resource.FirstPass != RGInvalidIndex;
                        if (!used && !m_ShowUnusedResources)
                            continue;
                        TableView::Row row;
                        row.Id = static_cast<uint64_t>(index) * 2 + (textures ? 0 : 1);
                        const std::string name = occurrence > 0 || resource.Kind == RGResourceKind::History ? std::format("{} [{}]", resource.Name, occurrence) : std::string(resource.Name);
                        const std::string size = textures ? (resource.Texture.MipLevels > 1 ? std::format("{}x{} ({} mips)", resource.Texture.Width, resource.Texture.Height, resource.Texture.MipLevels)
                                                                                           : std::format("{}x{}", resource.Texture.Width, resource.Texture.Height))
                                                          : (resource.Kind == RGResourceKind::Imported ? std::string("-") : FormatBytes(resource.Buffer.Size));
                        const bool inspected = textures && inspection.Name == resource.Name && inspection.Occurrence == occurrence;
                        row.Cells = { name, std::string(KindName(resource.Kind)) + (resource.ReadOnly ? " (RO)" : ""), size, textures ? FormatName(resource.Texture.Format) : "buffer",
                                      resource.Bytes > 0 ? FormatBytes(resource.Bytes) : std::string("-"), "", resource.PhysicalId != RGInvalidIndex ? std::format("#{}", resource.PhysicalId) : std::string(),
                                      textures ? (inspected ? "Inspecting" : "Inspect") : "" };
                        row.Color = used ? row.Color : kCulled;
                        row.Highlight = inspected;
                        if (used)
                        {
                            row.BarColumn = 5;
                            row.BarBegin = static_cast<float>(resource.FirstPass) / passCount;
                            row.BarEnd = static_cast<float>(resource.LastPass + 1) / passCount;
                            row.BarColor = resource.Kind == RGResourceKind::Transient ? NoxUI::ThemeColor("RenderGraphTransient", { 0.43f, 0.75f, 0.35f, 1.0f }) : NoxUI::ThemeColor("RenderGraphPersistent", { 0.86f, 0.59f, 0.27f, 1.0f });
                            if (resource.FirstPass < report.Passes.size() && resource.LastPass < report.Passes.size())
                                row.Tooltip = std::format("{} -> {}", report.Passes[resource.FirstPass].Name, report.Passes[resource.LastPass].Name);
                        }
                        if (textures)
                        {
                            row.Tooltip += (row.Tooltip.empty() ? "" : "\n") + std::string("Click Inspect (last column) to see it in the Inspector tab");
                            (*names)[row.Id] = { resource.Name, occurrence };
                        }
                        out.push_back(std::move(row));
                    }
                };
                rowsOf(report.Textures, true);
                rowsOf(report.Buffers, false);
            };
            table->OnRowClick = [this, r, names](const TableView::Row& row, int column)
            {
                const auto found = names->find(row.Id);
                if (column != 7 || found == names->end())
                    return;
                Renderer::TextureInspection inspection = r->getTextureInspection();
                inspection.Name = found->second.first;
                inspection.Occurrence = found->second.second;
                inspection.Mip = 0;
                r->setTextureInspection(inspection);
                SetView(5); // (the Inspector)
            };
            page->AddChild(table);
            addPage(page);
        }

        // ---- Validation ----
        {
            auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
            scroll->WidthMode = NoxUI::UISizeMode::Fill;
            scroll->HeightMode = NoxUI::UISizeMode::Fill;
            auto label = NoxUI::Label("", 13.0f);
            Ref<NoxUI::UILabel> labelRef = label;
            labelRef->WordWrap = true;
            labelRef->WidthMode = NoxUI::UISizeMode::Fill;
            scroll->AddChild(labelRef);
            NoxUI::AppendSync(*scroll, [graph, labelRef]()
            {
                const RGFrameReport& report = graph->GetReport();
                std::string text = !graph->IsValidationEnabled() ? "Validation is off." : report.ValidationMessages.empty() ? "No issues this frame." : "";
                for (const std::string& message : report.ValidationMessages)
                    text += (text.empty() ? "" : "\n") + message;
                if (!report.UnusedWrites.empty())
                {
                    text += "\n\nWrites no later pass reads (informational):";
                    for (const RGFrameReport::UnusedWrite& unused : report.UnusedWrites)
                    {
                        const std::vector<RGFrameReport::Resource>& resources = unused.IsTexture ? report.Textures : report.Buffers;
                        if (unused.Pass < report.Passes.size() && unused.Resource < resources.size())
                            text += std::format("\n  {} -> {}", report.Passes[unused.Pass].Name, resources[unused.Resource].Name);
                    }
                }
                labelRef->Text = text;
            });
            auto page = paddedPage(0.0f);
            page->AddChild(scroll);
            addPage(page);
        }

        // ---- Inspector ----
        {
            auto page = paddedPage(4.0f);
            page->WidthMode = NoxUI::UISizeMode::Fill;
            page->HeightMode = NoxUI::UISizeMode::Fill;
            NoxUI::UIPropertyRows rows(page, context);
            rows.Text([r]()
            {
                const Renderer::TextureInspection& inspection = r->getTextureInspection();
                if (inspection.Name.empty())
                    return std::string("Pick a texture with Inspect in the Resources tab.");
                const RGTextureKey& key = r->getInspectedTextureKey();
                return std::format("{} [{}]  {}x{} {}", inspection.Name, inspection.Occurrence, key.Width, key.Height, FormatName(key.Format));
            }, NoxUI::ThemeColor("RenderGraphInspectText", { 0.86f, 0.88f, 0.92f, 1.0f }));
            const auto inspecting = [r]() { return !r->getTextureInspection().Name.empty(); };
            const auto edit = [r](auto change) { Renderer::TextureInspection inspection = r->getTextureInspection(); change(inspection); r->setTextureInspection(inspection); };
            Ref<NoxUI::UIElement> stop = rows.Button("Stop", [r]() { r->setTextureInspection({}); });
            rows.ShowWhen(stop, inspecting);
            Ref<NoxUI::UIElement> mip = rows.Int("Mip", [r]() { return static_cast<int>(r->getTextureInspection().Mip); },
                [edit](int v) { edit([v](Renderer::TextureInspection& i) { i.Mip = static_cast<uint32_t>(v); }); }, 0, 15);
            rows.ShowWhen(mip, [r, inspecting]() { return inspecting() && r->getInspectedTextureKey().MipLevels > 1; });
            const auto floatFormat = [r]()
            {
                const RGTextureKey& key = r->getInspectedTextureKey();
                return key.Format != NRI_FORMAT_R32_SINT && key.Format != NRI_FORMAT_R32G32_UINT && key.Format != NRI_FORMAT_R32G32B32A32_UINT &&
                       key.Usage != NRI_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT;
            };
            NoxUI::UIPropertyRows floats = rows.Group();
            floats.Check("Depth Curve", [r]() { return r->getTextureInspection().DepthCurve; }, [edit](bool v) { edit([v](Renderer::TextureInspection& i) { i.DepthCurve = v; }); },
                         "Reverse-Z curve: depth kept in a colour format (the Hi-Z pyramid) reads as black otherwise");
            floats.Slider("Exposure (stops)", [this]() { return m_ExposureStops; },
                          [this, edit](float v) { m_ExposureStops = v; edit([v](Renderer::TextureInspection& i) { i.Exposure = std::pow(2.0f, v); }); }, -10.0f, 10.0f, "{:.1f}");
            static constexpr const char* kChannels[4] = { "R", "G", "B", "A" };
            for (uint32_t channel = 0; channel < 4; ++channel)
                floats.Check(kChannels[channel], [r, channel]() { return (r->getTextureInspection().ChannelMask & (1u << channel)) != 0; },
                             [edit, channel](bool v) { edit([v, channel](Renderer::TextureInspection& i) { i.ChannelMask = v ? i.ChannelMask | (1u << channel) : i.ChannelMask & ~(1u << channel); }); });
            rows.ShowWhen(floats.GetBody(), [inspecting, floatFormat]() { return inspecting() && floatFormat(); });

            // The image, with the value under the pointer (the renderer reads back the probed texel).
            class InspectImage final : public NoxUI::UIImage
            {
            public:
                Renderer* Render = nullptr;
                bool OnPointerMove(const NoxUI::UIPointerEvent& e) override { m_Pointer = e.Position; m_In = true; return true; }
                bool OnPointerLeave(const NoxUI::UIPointerEvent&) override { m_In = false; return false; }
            protected:
                void OnUpdate(float) override
                {
                    if (!Render)
                        return;
                    Renderer::TextureInspection inspection = Render->getTextureInspection();
                    inspection.ProbeX = inspection.ProbeY = -1;
                    NriTexture image = Render->getInspectionImage();
                    TextureId = image ? nriGetTextureDescriptorSlot(image) : ~0u;
                    Visible = image != nullptr;
                    const RGTextureKey& key = Render->getInspectedTextureKey();
                    const uint32_t width = std::max(key.Width >> inspection.Mip, 1u), height = std::max(key.Height >> inspection.Mip, 1u);
                    const NoxUI::UIRect b = GetBounds();
                    const float scale = b.Width() / static_cast<float>(width);
                    FixedSize = { 0.0f, static_cast<float>(height) * std::max(scale, 0.01f) };
                    if (image && m_In && b.Contains(m_Pointer) && scale > 0.0f)
                    {
                        inspection.ProbeX = std::clamp(static_cast<int32_t>((m_Pointer.x - b.Min.x) / scale), 0, static_cast<int32_t>(width) - 1);
                        inspection.ProbeY = std::clamp(static_cast<int32_t>((m_Pointer.y - b.Min.y) / scale), 0, static_cast<int32_t>(height) - 1);
                        glm::vec4 value;
                        Tooltip = Render->getInspectionProbe(value) ? std::format("({}, {})\n{:.5g}  {:.5g}  {:.5g}  {:.5g}", inspection.ProbeX, inspection.ProbeY, value.r, value.g, value.b, value.a)
                                                                    : std::string();
                    }
                    if (!inspection.Name.empty())
                        Render->setTextureInspection(inspection);
                }
            private:
                NoxUI::UIVec2 m_Pointer{ 0.0f };
                bool m_In = false;
            };
            Ref<InspectImage> image(new InspectImage());
            image->Render = r;
            image->WidthMode = NoxUI::UISizeMode::Fill;
            image->HeightMode = NoxUI::UISizeMode::Fixed;
            image->HitTestMode = NoxUI::UIHitTestMode::Self;
            page->AddChild(image);
            rows.Text([r, inspecting]() { return inspecting() && !r->getInspectionImage() ? std::string("Not available this frame (culled or not produced by the current pipeline).") : std::string(); }, kWarning);
            addPage(page);
        }
        // ---- Footer: the grid's legend; the frame's counts (more in its tooltip); a history reset in Warning ----
        {
            auto footer = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 12.0f);
            footer->StyleClass = "PanelFooter";
            footer->PaddingFromStyle = true;
            footer->WidthMode = NoxUI::UISizeMode::Fill;
            footer->HeightMode = NoxUI::UISizeMode::Auto;
            footer->VAlign = NoxUI::UIAlignment::Center;

            // The legend: a swatch drawn in the token's colour and its word.
            class Swatch final : public NoxUI::UIElement
            {
            public:
                Swatch(const NoxUI::UIThemeToken* left, const NoxUI::UIThemeToken* right) : m_Left(left), m_Right(right)
                {
                    FixedSize = { 12.0f, 12.0f };
                    VAlign = NoxUI::UIAlignment::Center;
                    HitTestMode = NoxUI::UIHitTestMode::None;
                }
            protected:
                void OnPaint(NoxUI::UIDrawList& d, const NoxUI::UITheme&) override
                {
                    const NoxUI::UIRect b = GetBounds();
                    if (m_Left == m_Right)
                    {
                        d.AddRoundedRect(b.Min, b.Max, m_Left->Get(), glm::vec4(3.0f));
                        return;
                    }
                    const float middle = (b.Min.x + b.Max.x) * 0.5f;
                    d.AddRoundedRect(b.Min, { middle, b.Max.y }, m_Left->Get(), glm::vec4(3.0f, 0.0f, 0.0f, 3.0f));
                    d.AddRoundedRect({ middle, b.Min.y }, b.Max, m_Right->Get(), glm::vec4(0.0f, 3.0f, 3.0f, 0.0f));
                }
            private:
                const NoxUI::UIThemeToken* m_Left;
                const NoxUI::UIThemeToken* m_Right;
            };
            auto legend = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 6.0f);
            legend->WidthMode = NoxUI::UISizeMode::Auto;
            legend->VAlign = NoxUI::UIAlignment::Center;
            const std::pair<const char*, std::pair<const NoxUI::UIThemeToken*, const NoxUI::UIThemeToken*>> entries[4] = {
                { "write", { &kWrite, &kWrite } }, { "read", { &kRead, &kRead } }, { "read + write", { &kRead, &kWrite } }, { "alive", { &kLifetime, &kLifetime } } };
            for (const auto& [word, colours] : entries)
            {
                legend->AddChild(Ref<NoxUI::UIElement>(new Swatch(colours.first, colours.second)));
                Ref<NoxUI::UILabel> label = MutedLabel(word);
                label->Margin = NoxUI::UIThickness{ 0.0f, 0.0f, 8.0f, 0.0f };
                legend->AddChild(label);
            }
            NoxUI::UIStackBox* legendRaw = legend.get();
            NoxUI::AppendSync(*legend, [this, legendRaw]() { legendRaw->Visible = m_View == 2; });
            footer->AddChild(legend);

            Ref<NoxUI::UILabel> reset = MutedLabel("");
            reset->UseColorOverride = true;
            reset->ColorOverride = kWarning.Get();
            NoxUI::UILabel* resetRaw = reset.get();
            NoxUI::AppendSync(*reset, [resetRaw, graph]()
            {
                const RGFrameReport& report = graph->GetReport();
                std::string text;
                if (report.ResetAllHistory || !report.ResetHistoryKeys.empty())
                {
                    text = "History reset this frame: " + std::string(report.ResetAllHistory ? "all" : "");
                    for (size_t key = 0; key < report.ResetHistoryKeys.size(); ++key)
                        text += (key > 0 || report.ResetAllHistory ? ", " : "") + report.ResetHistoryKeys[key];
                }
                if (resetRaw->Text != text)
                    resetRaw->Text = text;
                resetRaw->ColorOverride = kWarning.Get();
            });
            footer->AddChild(reset);
            footer->AddChild(Filler());

            Ref<NoxUI::UILabel> counts = MutedLabel("");
            NoxUI::UILabel* countsRaw = counts.get();
            NoxUI::AppendSync(*counts, [countsRaw, r, graph]()
            {
                const RGFrameReport& report = graph->GetReport();
                uint32_t executed = 0;
                for (const RGFrameReport::Pass& pass : report.Passes)
                    executed += pass.Culled ? 0 : 1;
                const std::string text = std::format("{} of {} passes executed  ·  {} command buffer(s)  ·  pool: textures {}, buffers {}", executed, report.Passes.size(),
                                                     report.CommandBuffers, FormatBytes(report.PoolTextureBytes), FormatBytes(report.PoolBufferBytes));
                std::string tip = std::format("Frame {}\nVisible {} (+{} of {} re-tested) / {} instances\nDrawn {} clusters, {} of {} triangles", report.FrameNumber,
                                              r->getVisibleInstanceCount(), r->getLateDrawnCount(), r->getLateCandidateCount(), r->getDrawListSize(),
                                              r->getDrawnClusterCount(), r->getDrawnTriangleCount(), r->getVisibleTriangleCount());
                if (const double frameMs = Profiler::Get().GetFrameTime().Avg; frameMs > 0.0)
                {
                    const double draws = static_cast<double>(r->getVisibleInstanceCount() + r->getLateDrawnCount());
                    tip += std::format("\n{} draws/s, {} triangles/s", FormatRate(draws * 1000.0 / frameMs), FormatRate(static_cast<double>(r->getVisibleTriangleCount()) * 1000.0 / frameMs));
                }
                if (countsRaw->Text != text)
                    countsRaw->Text = text;
                countsRaw->Tooltip = tip;
            });
            counts->HitTestMode = NoxUI::UIHitTestMode::Self;
            footer->AddChild(counts);
            root->AddChild(footer);
        }
        SetView(m_View);
        return m_Root;
    }
}
