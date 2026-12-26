#include "FrameRecorder.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <utility>

#include <SDL3/SDL_time.h>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Renderer/Renderer.h"
#include "Profiler.h"
#include "StatsReport.h"

namespace Nox
{
    namespace
    {
        constexpr int FramesUntilGpuTimes = 8;

        double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

        // The frame's passes in the order they run, with what they write: the Render Graph window's list as text.
        std::string DescribeGraph(const nri::RGFrameReport& report)
        {
            std::string text = std::format("\nRender graph of the last frame: {} passes in {} command buffers, {:.0f} MB textures and {:.0f} MB buffers in the pool\n",
                                           report.Passes.size(), report.CommandBuffers, static_cast<double>(report.PoolTextureBytes) / (1024.0 * 1024.0),
                                           static_cast<double>(report.PoolBufferBytes) / (1024.0 * 1024.0));
            for (const nri::RGFrameReport::Pass& pass : report.Passes)
            {
                std::format_to(std::back_inserter(text), "  {}{}{}", pass.Name, pass.Culled ? " [culled]" : "", pass.AsyncCompute ? " [async compute]" : "");
                std::string writes;
                for (uint32_t index = pass.FirstAccess; index < pass.FirstAccess + pass.AccessCount && index < report.Accesses.size(); ++index)
                {
                    const nri::RGFrameReport::Access& access = report.Accesses[index];
                    const std::vector<nri::RGFrameReport::Resource>& resources = access.IsTexture ? report.Textures : report.Buffers;
                    if (access.IsWrite && access.Resource < resources.size() && resources[access.Resource].Name)
                        writes += std::format("{}{}", writes.empty() ? "" : ", ", resources[access.Resource].Name);
                }
                text += writes.empty() ? std::string("\n") : std::format(" -> {}\n", writes);
            }
            return text;
        }
    }

    FrameRecorder& FrameRecorder::Get()
    {
        static FrameRecorder s_Recorder;
        return s_Recorder;
    }

    bool FrameRecorder::Begin(Renderer& renderer, double seconds, const std::filesystem::path& folder, std::function<void(const Result&)> done, std::string& error)
    {
#if NOX_PROFILE_STATS
        if (IsRecording())
        {
            error = "a recording already runs";
            return false;
        }
        std::error_code failed;
        std::filesystem::create_directories(folder, failed);
        if (failed)
        {
            error = std::format("{}: {}", folder.generic_string(), failed.message());
            return false;
        }
        m_Renderer = &renderer;
        m_Seconds = std::clamp(seconds, 0.1, MaxSeconds);
        m_Folder = folder;
        m_Done = std::move(done);
        m_FramesAfter = -1;
        Profiler::Get().BeginRecording(Profiler::MaxRecordingFrames);
        m_Start = Now();
        return true;
#else
        (void)renderer; (void)seconds; (void)folder; (void)done;
        error = "this build has no profiler data (NOX_PROFILE_STATS is off)";
        return false;
#endif
    }

    void FrameRecorder::Update()
    {
        if (!IsRecording())
            return;
        if (m_FramesAfter < 0)
        {
            if (Now() - m_Start < m_Seconds)
                return;
            m_FramesAfter = 0;
            // (Only now: building the report costs time in the frames measured.)
            m_Renderer->getRenderGraph().SetReportEnabled(true); // (the Render Graph window sets it every frame, open or not)
        }
        if (++m_FramesAfter > FramesUntilGpuTimes)
            Finish();
    }

    void FrameRecorder::Finish()
    {
        Result result;
        SDL_DateTime now{};
        SDL_Time ticks = 0;
        if (SDL_GetCurrentTime(&ticks))
            SDL_TimeToDateTime(ticks, &now, true);
        const std::string name = std::format("profile-{:04}{:02}{:02}-{:02}{:02}{:02}", now.year, now.month, now.day, now.hour, now.minute, now.second);
        result.Capture = m_Folder / (name + ".noxprof");
        result.Report = m_Folder / (name + ".txt");
        result.Graph = m_Folder / (name + ".dot");

        ProfileCapture capture;
        const bool saved = Profiler::Get().SaveTimeline(result.Capture.string());
        Profiler::Get().EndRecording();
        if (!saved || !Profiler::LoadCapture(result.Capture.string(), capture))
            result.Error = std::format("{} could not be written", result.Capture.generic_string());
        else
        {
            // The frames after the asked time only waited for their GPU times (and built the render graph's report).
            const int64_t end = capture.Frames.empty() ? 0 : capture.Frames.front().StartNs + static_cast<int64_t>(m_Seconds * 1.0e9);
            std::erase_if(capture.Frames, [end](const TimelineFrame& frame) { return frame.EndNs > end; });
            result.Digest = DigestFrames(capture);
            const nri::RGFrameReport& report = m_Renderer->getRenderGraph().GetReport();
            result.Text = FormatFrameDigest(result.Digest) + DescribeMemory() + m_Renderer->DescribeVoxelMemory() + DescribeGraph(report);
            std::ofstream file(result.Report, std::ios::binary | std::ios::trunc);
            file << result.Text;
            if (!file.flush() || !WriteRenderGraphDot(report, result.Graph))
                result.Error = std::format("{} could not be written", result.Report.generic_string());
        }
        m_Renderer->getRenderGraph().SetReportEnabled(false);
        m_Renderer = nullptr;
        if (result.Error.empty())
            NOX_CORE_INFO("Profile saved: {}", result.Report.string());
        else
            NOX_CORE_ERROR("Profile: {}", result.Error);
        if (const std::function<void(const Result&)> done = std::exchange(m_Done, {}))
            done(result);
    }
}
