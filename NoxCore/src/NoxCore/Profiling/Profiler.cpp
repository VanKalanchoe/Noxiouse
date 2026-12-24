#include "Profiler.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>

#include <NRIHPP/NRIExtensions.hpp>
#include "NoxCore/Core/Log.h"
#include "TracyBackend.h"

namespace Nox
{
    namespace
    {
        using Clock = std::chrono::steady_clock;

        constexpr double NanosecondsPerMillisecond = 1'000'000.0;
        constexpr double BytesPerMegabyte = 1024.0 * 1024.0;
        constexpr uint32_t MaxTreeDepth = 64;

        struct OpenCpuScope
        {
            uint32_t ScopeId;
            Clock::time_point Start;
        };

        thread_local std::vector<OpenCpuScope> t_OpenCpuScopes;

        int64_t ToNanoseconds(Clock::time_point time)
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count();
        }
    }

    Profiler& Profiler::Get()
    {
        static Profiler s_Profiler;
        return s_Profiler;
    }

    uint32_t Profiler::RegisterScope(const ProfileScopeInfo& info)
    {
        std::scoped_lock lock(m_RegistryMutex);
        return RegisterScopeLocked(info);
    }

    uint32_t Profiler::RegisterNamedScope(std::string_view name)
    {
        std::scoped_lock lock(m_RegistryMutex);

        std::string key(name);
        if (auto found = m_NamedScopeIds.find(key); found != m_NamedScopeIds.end())
            return found->second;

        NamedScope& scope = m_NamedScopes.emplace_back();
        scope.Name = std::move(key);
        scope.Info = { scope.Name.c_str(), "Task", "", 0 };

        const uint32_t scopeId = RegisterScopeLocked(scope.Info);
        m_NamedScopeIds.emplace(scope.Name, scopeId);
        return scopeId;
    }

    void Profiler::SetThreadName(const char* name)
    {
        TracyBackend::SetThreadName(name);
#if NOX_PROFILE_STATS
        ThreadScopeBuffer& buffer = GetThreadBuffer();
        std::scoped_lock lock(buffer.Mutex);
        buffer.Name = name;
#endif
    }

    uint32_t Profiler::RegisterScopeLocked(const ProfileScopeInfo& info)
    {
        const uint32_t scopeId = m_ScopeCount.load(std::memory_order_relaxed);
        if (scopeId >= MaxScopes)
        {
            NOX_CORE_ERROR("[Profiler] More than {} profile scopes; '{}' is not recorded", MaxScopes, info.Name);
            return InvalidScopeId;
        }

        m_Scopes[scopeId] = &info;
        TracyBackend::RegisterScope(scopeId, info);
        m_ScopeCount.store(scopeId + 1, std::memory_order_relaxed);
        return scopeId;
    }

    void Profiler::BeginCpuScope(uint32_t scopeId)
    {
        if (scopeId == InvalidScopeId)
            return;

        TracyBackend::BeginZone(scopeId);
#if NOX_PROFILE_STATS
        t_OpenCpuScopes.push_back({ scopeId, Clock::now() });
#endif
    }

    void Profiler::EndCpuScope(uint32_t scopeId)
    {
        if (scopeId == InvalidScopeId)
            return;

        TracyBackend::EndZone();
#if NOX_PROFILE_STATS
        if (t_OpenCpuScopes.empty())
            return;

        const Clock::time_point end = Clock::now();
        const OpenCpuScope open = t_OpenCpuScopes.back();
        t_OpenCpuScopes.pop_back();
        const uint32_t parentId = t_OpenCpuScopes.empty() ? InvalidScopeId : t_OpenCpuScopes.back().ScopeId;
        const uint32_t depth = static_cast<uint32_t>(t_OpenCpuScopes.size());

        ThreadScopeBuffer& buffer = GetThreadBuffer();
        std::scoped_lock lock(buffer.Mutex);
        buffer.Completed.push_back({ open.ScopeId, parentId, std::chrono::duration_cast<std::chrono::nanoseconds>(end - open.Start).count(),
                                     ToNanoseconds(open.Start), depth, 0 });
#endif
    }

    void Profiler::EndFrame()
    {
#if NOX_PROFILE_STATS
        const Clock::time_point now = Clock::now();
        const Clock::time_point frameStart = m_LastFrameEnd;
        const bool hasPreviousFrame = m_LastFrameEnd != Clock::time_point{};
        const double frameMs = hasPreviousFrame ? std::chrono::duration<double, std::milli>(now - m_LastFrameEnd).count() : 0.0;
        m_LastFrameEnd = now;

        {
            std::scoped_lock lock(m_ThreadBuffersMutex);
            if (IsTimelineCapturing())
                m_TimelineThreadNames.resize(m_ThreadBuffers.size());
            for (uint32_t lane = 0; lane < m_ThreadBuffers.size(); ++lane)
            {
                ThreadScopeBuffer& buffer = *m_ThreadBuffers[lane];
                std::scoped_lock bufferLock(buffer.Mutex);
                const size_t first = m_DrainScratch.size();
                m_DrainScratch.insert(m_DrainScratch.end(), buffer.Completed.begin(), buffer.Completed.end());
                for (size_t index = first; index < m_DrainScratch.size(); ++index)
                    m_DrainScratch[index].Lane = lane;
                buffer.Completed.clear();

                // (EndFrame runs on the main thread.)
                if (IsTimelineCapturing())
                    m_TimelineThreadNames[lane] = !buffer.Name.empty() ? buffer.Name
                                                : buffer.Thread == std::this_thread::get_id() ? std::string("Main Thread")
                                                : std::format("Thread {}", lane);
            }
        }

        const uint32_t scopeCount = m_ScopeCount.load(std::memory_order_relaxed);
        if (m_CpuHistories.size() < scopeCount)
        {
            m_CpuHistories.resize(scopeCount);
            m_CpuFrameMs.resize(scopeCount, -1.0);
        }

        // A scope entered several times in one frame contributes one summed sample.
        double waitMs = 0.0;
        for (const CompletedCpuScope& scope : m_DrainScratch)
        {
            const double scopeMs = static_cast<double>(scope.DurationNs) / NanosecondsPerMillisecond;
            double& scopeFrameMs = m_CpuFrameMs[scope.ScopeId];
            scopeFrameMs = std::max(scopeFrameMs, 0.0) + scopeMs;
            m_CpuHistories[scope.ScopeId].ParentId = scope.ParentId;
            if (m_Scopes[scope.ScopeId]->IsWait)
                waitMs += scopeMs;
        }
        for (const CompletedCpuScope& scope : m_DrainScratch)
        {
            double& scopeFrameMs = m_CpuFrameMs[scope.ScopeId];
            if (scopeFrameMs < 0.0)
                continue;
            PushSample(m_CpuHistories[scope.ScopeId].Timing, static_cast<float>(scopeFrameMs), m_FrameNumber);
            scopeFrameMs = -1.0;
        }
        if (IsTimelineCapturing() && hasPreviousFrame)
        {
            if (m_Timeline.empty())
                m_Timeline.resize(m_TimelineCapacity);
            TimelineFrame& frame = m_Timeline[m_TimelineNext];
            m_TimelineNext = (m_TimelineNext + 1) % m_TimelineCapacity;
            m_TimelineCount = std::min(m_TimelineCount + 1, m_TimelineCapacity);

            frame.Number = m_FrameNumber;
            frame.StartNs = ToNanoseconds(frameStart);
            frame.EndNs = ToNanoseconds(now);
            frame.CpuMs = std::max(frameMs - waitMs, 0.0);
            frame.GpuMs = -1.0;
            frame.GpuCalibrated = false;
            frame.Cpu.clear();
            frame.Gpu.clear();
            const size_t kept = std::min<size_t>(m_DrainScratch.size(), MaxTimelineScopesPerFrame);
            frame.DroppedScopes = static_cast<uint32_t>(m_DrainScratch.size() - kept);
            for (size_t index = 0; index < kept; ++index)
            {
                const CompletedCpuScope& scope = m_DrainScratch[index];
                frame.Cpu.push_back({ scope.ScopeId, scope.Depth, scope.Lane, scope.StartNs, scope.StartNs + scope.DurationNs });
            }

            frame.VramMB = -1.0f;
            frame.RamMB = -1.0f;
            if (!m_MemoryStats.Heaps.empty())
            {
                uint64_t deviceLocalUsage = 0;
                for (const nri::MemoryHeapStats& heap : m_MemoryStats.Heaps)
                {
                    if (heap.deviceLocal)
                        deviceLocalUsage += heap.usage;
                }
                frame.VramMB = static_cast<float>(static_cast<double>(deviceLocalUsage) / BytesPerMegabyte);
                frame.RamMB = static_cast<float>(static_cast<double>(m_MemoryStats.Process.PrivateBytes) / BytesPerMegabyte);
            }

            CopySpikeFrame();
        }
        m_DrainScratch.clear();

        if (hasPreviousFrame)
        {
            PushSample(m_FrameTime, static_cast<float>(frameMs), m_FrameNumber);
            PushSample(m_CpuFrameTime, static_cast<float>(std::max(frameMs - waitMs, 0.0)), m_FrameNumber);
        }
#endif

        TracyBackend::MarkFrame();
        ++m_FrameNumber;
    }

    void Profiler::SetGpuProfiler(nri::GpuProfiler* gpuProfiler)
    {
        m_GpuProfiler = gpuProfiler;
        m_GpuFrames.clear();
        m_GpuCurrentSlot = NoGpuSlot;
        m_GpuCalibrated = false;
        m_LastGpuCalibration = {};
        m_PendingTransfers.clear();
    }

    void Profiler::BeginGpuFrame(uint32_t frameSlot)
    {
        m_GpuCurrentSlot = NoGpuSlot;
        if (!m_GpuProfiler || !m_GpuProfiler->isSupported())
            return;

        if (frameSlot >= m_GpuFrames.size())
            m_GpuFrames.resize(frameSlot + 1);

        m_GpuProfiler->beginFrame(frameSlot);

#if NOX_PROFILE_STATS
        // The GPU / CPU clock pair the frame timeline places GPU scopes with, sampled again every second (the clocks drift apart
        // slowly).
        if (IsTimelineCapturing())
        {
            const Clock::time_point now = Clock::now();
            if (m_LastGpuCalibration == Clock::time_point{} || now - m_LastGpuCalibration > std::chrono::seconds(1))
            {
                m_LastGpuCalibration = now;
                m_GpuCalibrated = m_GpuProfiler->calibrate(m_GpuCalibrationTicks, m_GpuCalibrationHostNs);
            }
        }
#endif

        GpuFrameRecord& frame = m_GpuFrames[frameSlot];
        ProcessGpuReadback(frame);

        frame.Scopes.clear();
        frame.Statistics.clear();
        frame.FrameNumber = m_FrameNumber;
        // Tracy's manual: read the connection state once and use the same value for a zone's begin and end
        // (and, for GPU zones, for its times).
        frame.TracyZonesEmitted = m_TracyGpuContextCreated && TracyBackend::IsConnected();

        static const ProfileScopeInfo s_GpuFrameScope{ "GPU Frame", __FUNCTION__, __FILE__, static_cast<uint32_t>(__LINE__) };
        if (m_GpuFrameScopeId == InvalidScopeId)
            m_GpuFrameScopeId = RegisterScope(s_GpuFrameScope);

        // The frame scope spans every command buffer: its timestamps go into the first and the last one, its Tracy zone
        // is opened and closed here on the main thread.
        const uint32_t query = m_GpuProfiler->allocateQueryPair();
        frame.Scopes.push_back({ m_GpuFrameScopeId, InvalidScopeId, query, 0, 0 });
        if (frame.TracyZonesEmitted && query != nri::GpuProfiler::InvalidQueryId)
            TracyBackend::BeginGpuZone(m_GpuFrameScopeId, query);

        m_GpuCurrentSlot = frameSlot;
    }

    void Profiler::RecordGpuFrameBegin(nri::CommandBuffer& cmd)
    {
        if (m_GpuCurrentSlot == NoGpuSlot)
            return;

        m_GpuProfiler->resetQueries(cmd);
        m_GpuProfiler->writeTimestamp(cmd, m_GpuFrames[m_GpuCurrentSlot].Scopes.front().BeginQuery);
    }

    void Profiler::RecordGpuFrameEnd(nri::CommandBuffer& cmd)
    {
        if (m_GpuCurrentSlot == NoGpuSlot)
            return;

        const uint32_t beginQuery = m_GpuFrames[m_GpuCurrentSlot].Scopes.front().BeginQuery;
        if (beginQuery != nri::GpuProfiler::InvalidQueryId)
            m_GpuProfiler->writeTimestamp(cmd, beginQuery + 1);
    }

    void Profiler::BeginGpuScope(GpuScopeContext& context, nri::CommandBuffer& cmd, uint32_t scopeId)
    {
        if (m_GpuCurrentSlot == NoGpuSlot)
            return;

        const uint32_t parentId = context.m_OpenScopes.empty() ? m_GpuFrameScopeId : context.m_Scopes[context.m_OpenScopes.back()].ScopeId;

        // Unregistered scopes (and async compute scopes on a queue without timestamps) still get a record so the matching
        // EndGpuScope stays balanced.
        uint32_t beginQuery = nri::GpuProfiler::InvalidQueryId;
        if (scopeId != InvalidScopeId && (!context.m_AsyncCompute || m_GpuProfiler->isComputeQueueSupported()))
        {
            beginQuery = m_GpuProfiler->allocateQueryPair();
            m_GpuProfiler->writeTimestamp(cmd, beginQuery);
        }

        const uint32_t depth = static_cast<uint32_t>(context.m_OpenScopes.size()) + 1;
        context.m_OpenScopes.push_back(static_cast<uint32_t>(context.m_Scopes.size()));
        context.m_Scopes.push_back({ scopeId, parentId, beginQuery, depth, context.m_AsyncCompute ? 1u : 0u });

        if (m_GpuFrames[m_GpuCurrentSlot].TracyZonesEmitted && !context.m_AsyncCompute && beginQuery != nri::GpuProfiler::InvalidQueryId)
            TracyBackend::BeginGpuZone(scopeId, beginQuery);
    }

    void Profiler::EndGpuScope(GpuScopeContext& context, nri::CommandBuffer& cmd)
    {
        if (m_GpuCurrentSlot == NoGpuSlot || context.m_OpenScopes.empty())
            return;

        const GpuScopeContext::Scope scope = context.m_Scopes[context.m_OpenScopes.back()];
        context.m_OpenScopes.pop_back();
        if (scope.ScopeId == InvalidScopeId)
            return;

        if (scope.BeginQuery != nri::GpuProfiler::InvalidQueryId)
        {
            m_GpuProfiler->writeTimestamp(cmd, scope.BeginQuery + 1);
            if (m_GpuFrames[m_GpuCurrentSlot].TracyZonesEmitted && !context.m_AsyncCompute)
                TracyBackend::EndGpuZone(scope.BeginQuery + 1);
        }
    }

    bool Profiler::IsPipelineStatisticsSupported() const
    {
        return m_GpuProfiler && m_GpuProfiler->isPipelineStatisticsSupported();
    }

    void Profiler::BeginGpuStatistics(GpuScopeContext& context, nri::CommandBuffer& cmd, uint32_t scopeId)
    {
        if (m_GpuCurrentSlot == NoGpuSlot || scopeId == InvalidScopeId || context.m_OpenStatistics != ~0u || !IsPipelineStatisticsEnabled())
            return;

        const uint32_t query = m_GpuProfiler->allocateStatisticsQuery();
        if (query == nri::GpuProfiler::InvalidQueryId)
            return;

        m_GpuProfiler->beginStatistics(cmd, query);
        context.m_OpenStatistics = static_cast<uint32_t>(context.m_Statistics.size());
        context.m_Statistics.push_back({ scopeId, query });
    }

    void Profiler::EndGpuStatistics(GpuScopeContext& context, nri::CommandBuffer& cmd)
    {
        if (context.m_OpenStatistics == ~0u)
            return;

        m_GpuProfiler->endStatistics(cmd, context.m_Statistics[context.m_OpenStatistics].Query);
        context.m_OpenStatistics = ~0u;
    }

    void Profiler::GetPipelineStatistics(std::vector<ProfilePipelineStatistics>& outStatistics) const
    {
        outStatistics.clear();
        for (uint32_t scopeId = 0; scopeId < m_GpuStatistics.size(); ++scopeId)
        {
            if (m_GpuStatistics[scopeId].LastFrame != 0 && IsRecent(m_GpuStatistics[scopeId].LastFrame))
                outStatistics.push_back(m_GpuStatistics[scopeId].Values);
        }
    }

    void Profiler::EndGpuFrame(std::span<GpuScopeContext> contexts)
    {
        if (m_GpuCurrentSlot != NoGpuSlot)
        {
            GpuFrameRecord& frame = m_GpuFrames[m_GpuCurrentSlot];
            for (const GpuScopeContext& context : contexts)
            {
                if (!context.m_OpenScopes.empty())
                    NOX_CORE_ERROR("[Profiler] Unbalanced GPU scopes at the end of a command buffer: {} open", context.m_OpenScopes.size());
                frame.Scopes.insert(frame.Scopes.end(), context.m_Scopes.begin(), context.m_Scopes.end());
                frame.Statistics.insert(frame.Statistics.end(), context.m_Statistics.begin(), context.m_Statistics.end());
            }

            const uint32_t frameQuery = frame.Scopes.front().BeginQuery;
            if (frame.TracyZonesEmitted && frameQuery != nri::GpuProfiler::InvalidQueryId)
                TracyBackend::EndGpuZone(frameQuery + 1);
        }

        for (GpuScopeContext& context : contexts)
        {
            context.m_Scopes.clear();
            context.m_OpenScopes.clear();
            context.m_Statistics.clear();
            context.m_OpenStatistics = ~0u;
        }
        m_GpuCurrentSlot = NoGpuSlot;
    }

    void Profiler::SetCounter(uint32_t scopeId, double value)
    {
        if (scopeId == InvalidScopeId)
            return;

        TracyBackend::Plot(m_Scopes[scopeId]->Name, value);
#if NOX_PROFILE_STATS
        if (m_Counters.size() <= scopeId)
            m_Counters.resize(scopeId + 1);
        m_Counters[scopeId] = { value, m_FrameNumber };
#endif
    }

    void Profiler::SubmitMemoryStats(std::span<const nri::MemoryHeapStats> heaps, bool budgetFromDriver, const Platform::ProcessMemory& process,
                                     std::span<const MemoryCategoryStats> categories)
    {
        uint64_t deviceLocalUsage = 0;
        for (const nri::MemoryHeapStats& heap : heaps)
        {
            if (heap.deviceLocal)
                deviceLocalUsage += heap.usage;
        }
        TracyBackend::Plot("VRAM Usage (MB)", static_cast<double>(deviceLocalUsage) / BytesPerMegabyte);
        TracyBackend::Plot("Process Private Bytes (MB)", static_cast<double>(process.PrivateBytes) / BytesPerMegabyte);

#if NOX_PROFILE_STATS
        m_MemoryStats.Heaps.assign(heaps.begin(), heaps.end());
        m_MemoryStats.BudgetFromDriver = budgetFromDriver;
        m_MemoryStats.Process = process;
        m_MemoryStats.Categories.assign(categories.begin(), categories.end());
#endif
    }

    void Profiler::ResetStats()
    {
        m_FrameTime = History{};
        m_CpuFrameTime = History{};
        m_GpuFrameTime = History{};
        for (ScopeHistory& history : m_CpuHistories)
            history.Timing = History{};
        for (ScopeHistory& history : m_GpuHistories)
            history.Timing = History{};
    }

    bool Profiler::IsGpuTimingAvailable() const
    {
        return m_GpuProfiler && m_GpuProfiler->isSupported();
    }

    ProfileTiming Profiler::GetFrameTime() const
    {
        return Summarize(m_FrameTime);
    }

    ProfileTiming Profiler::GetCpuFrameTime() const
    {
        return Summarize(m_CpuFrameTime);
    }

    ProfileTiming Profiler::GetGpuFrameTime() const
    {
        return Summarize(m_GpuFrameTime);
    }

    void Profiler::GetCpuScopes(std::vector<ProfileScopeStats>& outScopes) const
    {
        BuildTreeOrder(m_CpuHistories, outScopes);
    }

    void Profiler::GetGpuScopes(std::vector<ProfileScopeStats>& outScopes) const
    {
        BuildTreeOrder(m_GpuHistories, outScopes);
    }

    void Profiler::GetCounters(std::vector<ProfileCounterStats>& outCounters) const
    {
        outCounters.clear();
        for (uint32_t scopeId = 0; scopeId < m_Counters.size(); ++scopeId)
        {
            if (IsRecent(m_Counters[scopeId].LastSetFrame))
                outCounters.push_back({ m_Scopes[scopeId]->Name, m_Counters[scopeId].Value });
        }
    }

    Profiler::ThreadScopeBuffer& Profiler::GetThreadBuffer()
    {
        thread_local ThreadScopeBuffer* t_Buffer = nullptr;
        if (!t_Buffer)
        {
            std::unique_ptr<ThreadScopeBuffer> buffer = std::make_unique<ThreadScopeBuffer>();
            buffer->Thread = std::this_thread::get_id();
            t_Buffer = buffer.get();
            std::scoped_lock lock(m_ThreadBuffersMutex);
            m_ThreadBuffers.push_back(std::move(buffer));
        }
        return *t_Buffer;
    }

    void Profiler::ProcessGpuReadback(GpuFrameRecord& frame)
    {
        const std::span<const nri::GpuTimestamp> timestamps = m_GpuProfiler->getReadbackTimestamps();

        if (frame.TracyZonesEmitted)
        {
            // The graphics queue's scopes only: async compute scopes opened no Tracy zone.
            for (const GpuScopeContext::Scope& record : frame.Scopes)
            {
                if (record.Queue != 0 || record.BeginQuery == nri::GpuProfiler::InvalidQueryId)
                    continue;
                for (const uint32_t query : { record.BeginQuery, record.BeginQuery + 1 })
                {
                    const auto it = std::lower_bound(timestamps.begin(), timestamps.end(), query,
                                                     [](const nri::GpuTimestamp& timestamp, uint32_t id) { return timestamp.queryId < id; });
                    if (it != timestamps.end() && it->queryId == query)
                        TracyBackend::SetGpuTime(query, static_cast<int64_t>(it->ticks));
                }
            }
        }

        // A Tracy GPU context needs an initial GPU time, so it is created from the first read-back timestamp;
        // zones are emitted from the next recorded frame on.
        if (!m_TracyGpuContextCreated && !timestamps.empty() && TracyBackend::IsConnected())
        {
            TracyBackend::CreateGpuContext(static_cast<int64_t>(timestamps.front().ticks), m_GpuProfiler->getTimestampPeriod());
            m_TracyGpuContextCreated = true;
        }

#if NOX_PROFILE_STATS
        // Pipeline statistics: a scope measured several times in the frame sums its queries.
        const std::span<const nri::GpuPipelineStatistics> statistics = m_GpuProfiler->getReadbackStatistics();
        if (!frame.Statistics.empty() && !statistics.empty())
        {
            const uint32_t scopeCount = m_ScopeCount.load(std::memory_order_relaxed);
            if (m_GpuStatistics.size() < scopeCount)
                m_GpuStatistics.resize(scopeCount);
            for (const GpuScopeContext::Statistics& record : frame.Statistics)
                m_GpuStatistics[record.ScopeId].Values = { m_Scopes[record.ScopeId]->Name };
            for (const GpuScopeContext::Statistics& record : frame.Statistics)
            {
                const auto it = std::find_if(statistics.begin(), statistics.end(),
                                             [&record](const nri::GpuPipelineStatistics& result) { return result.queryId == record.Query; });
                if (it == statistics.end())
                    continue;
                ProfilePipelineStatistics& values = m_GpuStatistics[record.ScopeId].Values;
                values.Fragments += it->fragments;
                values.TaskInvocations += it->taskInvocations;
                values.MeshInvocations += it->meshInvocations;
                m_GpuStatistics[record.ScopeId].LastFrame = m_FrameNumber;
            }
        }

        if (frame.Scopes.empty() || timestamps.empty())
            return;

        const uint32_t scopeCount = m_ScopeCount.load(std::memory_order_relaxed);
        if (m_GpuHistories.size() < scopeCount)
        {
            m_GpuHistories.resize(scopeCount);
            m_GpuFrameMs.resize(scopeCount, -1.0);
        }

        // Timestamps arrive sorted by query id.
        auto findTicks = [&timestamps](uint32_t queryId, uint64_t& outTicks)
        {
            const auto it = std::lower_bound(timestamps.begin(), timestamps.end(), queryId,
                                             [](const nri::GpuTimestamp& timestamp, uint32_t id) { return timestamp.queryId < id; });
            if (it == timestamps.end() || it->queryId != queryId)
                return false;
            outTicks = it->ticks;
            return true;
        };

        const uint32_t validBits = m_GpuProfiler->getTimestampValidBits();
        const uint64_t tickMask = validBits >= 64 ? std::numeric_limits<uint64_t>::max() : (uint64_t{1} << validBits) - 1;
        const double millisecondsPerTick = static_cast<double>(m_GpuProfiler->getTimestampPeriod()) / NanosecondsPerMillisecond;

        // The frame timeline's copy: on the CPU clock through the calibration pair, else from the CPU frame's start.
        TimelineFrame* timelineFrame = FindTimelineFrame(frame.FrameNumber);
        uint64_t frameBeginTicks = 0;
        const GpuScopeContext::Scope& frameScope = frame.Scopes.front();
        if (timelineFrame && !m_GpuCalibrated &&
            (frameScope.BeginQuery == nri::GpuProfiler::InvalidQueryId || !findTicks(frameScope.BeginQuery, frameBeginTicks)))
            timelineFrame = nullptr;
        if (timelineFrame)
        {
            // Transfer submissions (lane 2) complete on their own and may already be in.
            std::erase_if(timelineFrame->Gpu, [](const TimelineScope& scope) { return scope.Lane < 2; });
            timelineFrame->GpuCalibrated = m_GpuCalibrated;
        }
        const double nanosecondsPerTick = static_cast<double>(m_GpuProfiler->getTimestampPeriod());
        auto toTimelineNs = [&](uint64_t ticks) -> int64_t
        {
            if (!m_GpuCalibrated)
                return timelineFrame->StartNs + std::llround(static_cast<double>((ticks - frameBeginTicks) & tickMask) * nanosecondsPerTick);
            return CalibratedNs(ticks);
        };

        for (const GpuScopeContext::Scope& record : frame.Scopes)
        {
            uint64_t beginTicks = 0;
            uint64_t endTicks = 0;
            if (record.ScopeId == InvalidScopeId || record.BeginQuery == nri::GpuProfiler::InvalidQueryId ||
                !findTicks(record.BeginQuery, beginTicks) || !findTicks(record.BeginQuery + 1, endTicks))
                continue;

            const double scopeMs = static_cast<double>((endTicks - beginTicks) & tickMask) * millisecondsPerTick;
            if (timelineFrame)
            {
                timelineFrame->Gpu.push_back({ record.ScopeId, record.Depth, record.Queue, toTimelineNs(beginTicks), toTimelineNs(endTicks) });
                if (record.ScopeId == m_GpuFrameScopeId)
                    timelineFrame->GpuMs = scopeMs;
            }
            double& frameMs = m_GpuFrameMs[record.ScopeId];
            frameMs = std::max(frameMs, 0.0) + scopeMs;
            m_GpuHistories[record.ScopeId].ParentId = record.ParentId;
            if (record.ScopeId == m_GpuFrameScopeId)
                PushSample(m_GpuFrameTime, static_cast<float>(scopeMs), m_FrameNumber);
        }
        for (const GpuScopeContext::Scope& record : frame.Scopes)
        {
            if (record.ScopeId == InvalidScopeId)
                continue;
            double& frameMs = m_GpuFrameMs[record.ScopeId];
            if (frameMs < 0.0)
                continue;
            PushSample(m_GpuHistories[record.ScopeId].Timing, static_cast<float>(frameMs), m_FrameNumber);
            frameMs = -1.0;
        }
#endif
    }

    int64_t Profiler::CalibratedNs(uint64_t ticks) const
    {
        const uint32_t validBits = m_GpuProfiler->getTimestampValidBits();
        const uint64_t tickMask = validBits >= 64 ? std::numeric_limits<uint64_t>::max() : (uint64_t{1} << validBits) - 1;
        // Ticks before the calibration sample are a negative difference (modulo the valid bits).
        const uint64_t difference = (ticks - m_GpuCalibrationTicks) & tickMask;
        const int64_t signedDifference = difference > tickMask / 2 ? -static_cast<int64_t>(tickMask - difference) - 1
                                                                   : static_cast<int64_t>(difference);
        return m_GpuCalibrationHostNs + std::llround(static_cast<double>(signedDifference) * static_cast<double>(m_GpuProfiler->getTimestampPeriod()));
    }

    uint32_t Profiler::BeginTransferSubmission(nri::CommandBuffer& cmd)
    {
#if NOX_PROFILE_STATS
        // Placed only on the CPU clock: a transfer submission belongs to no GPU frame to be drawn from.
        if (IsTimelineCapturing() && m_GpuCalibrated && m_GpuProfiler && m_GpuProfiler->isTransferQueueSupported())
            return m_GpuProfiler->beginTransferQuery(cmd);
#endif
        (void)cmd;
        return nri::GpuProfiler::InvalidQueryId;
    }

    void Profiler::EndTransferSubmission(nri::CommandBuffer& cmd, uint32_t query)
    {
        if (query == nri::GpuProfiler::InvalidQueryId || !m_GpuProfiler)
            return;
        m_GpuProfiler->endTransferQuery(cmd, query);
        m_PendingTransfers.push_back({ query, m_FrameNumber });
    }

    void Profiler::CompleteTransferSubmission(uint32_t query)
    {
        if (query == nri::GpuProfiler::InvalidQueryId || !m_GpuProfiler)
            return;
        const auto pending = std::find_if(m_PendingTransfers.begin(), m_PendingTransfers.end(),
                                          [query](const PendingTransfer& entry) { return entry.Query == query; });
        if (pending == m_PendingTransfers.end())
            return;
        const uint64_t frameNumber = pending->FrameNumber;
        m_PendingTransfers.erase(pending);

        // Read even when the timeline no longer captures: reading frees the pair.
        uint64_t beginTicks = 0;
        uint64_t endTicks = 0;
        if (!m_GpuProfiler->readTransferQuery(query, beginTicks, endTicks) || !m_GpuCalibrated)
            return;
#if NOX_PROFILE_STATS
        TimelineFrame* frame = FindTimelineFrame(frameNumber);
        if (!frame)
            return;
        static const ProfileScopeInfo s_TransferScope{ "Transfer Submission", __FUNCTION__, __FILE__, static_cast<uint32_t>(__LINE__) };
        if (m_TransferScopeId == InvalidScopeId)
            m_TransferScopeId = RegisterScope(s_TransferScope);
        frame->Gpu.push_back({ m_TransferScopeId, 0, 2, CalibratedNs(beginTicks), CalibratedNs(endTicks) });
#else
        (void)frameNumber;
#endif
    }

    const TimelineFrame& Profiler::GetTimelineFrame(uint32_t index) const
    {
        return m_Timeline[(m_TimelineNext + m_TimelineCapacity - m_TimelineCount + index) % m_TimelineCapacity];
    }

    void Profiler::ClearTimeline()
    {
        m_TimelineCount = 0;
        m_SpikeFrames.clear();
    }

    void Profiler::BeginRecording(uint32_t frames)
    {
        m_TimelineCapacity = std::clamp(frames, TimelineFrames, MaxRecordingFrames);
        m_Timeline.clear(); // (made anew by the next frame)
        m_TimelineNext = 0;
        ClearTimeline();
        m_Recording = true;
    }

    void Profiler::EndRecording()
    {
        m_TimelineCapacity = TimelineFrames;
        m_Timeline.clear();
        m_Timeline.shrink_to_fit();
        m_TimelineNext = 0;
        ClearTimeline();
        m_Recording = false;
    }

    void Profiler::CopySpikeFrame()
    {
        // Each new frame checks the one SpikeCopyDelayFrames older, whose GPU timings have come back by now.
        if (m_TimelineCount <= SpikeCopyDelayFrames)
            return;
        const TimelineFrame& frame = GetTimelineFrame(m_TimelineCount - 1 - SpikeCopyDelayFrames);
        const double frameMs = static_cast<double>(frame.EndNs - frame.StartNs) / NanosecondsPerMillisecond;
        if (frameMs <= m_SpikeThresholdMs && frame.GpuMs <= m_SpikeThresholdMs)
            return;
        if (!m_SpikeFrames.empty() && m_SpikeFrames.back().Number >= frame.Number)
            return;
        m_SpikeFrames.push_back(frame);
        if (m_SpikeFrames.size() > MaxSpikeFrames)
            m_SpikeFrames.pop_front();
    }

    namespace
    {
        constexpr char CaptureMagic[8] = { 'N', 'O', 'X', 'P', 'R', 'O', 'F', '\0' };
        constexpr uint32_t CaptureVersion = 1;
        // Sanity limits for reading: a damaged file fails instead of allocating without bound.
        constexpr uint32_t MaxCaptureCount = 1u << 24;
        constexpr uint32_t MaxCaptureString = 1u << 16;

        class CaptureWriter
        {
        public:
            explicit CaptureWriter(std::ofstream& stream) : m_Stream(stream) {}

            template<typename T>
            void Value(const T& value) { m_Stream.write(reinterpret_cast<const char*>(&value), sizeof(T)); }
            void String(std::string_view text)
            {
                const uint32_t size = static_cast<uint32_t>(std::min<size_t>(text.size(), MaxCaptureString));
                Value(size);
                m_Stream.write(text.data(), size);
            }
            void Frame(const TimelineFrame& frame)
            {
                Value(frame.Number);
                Value(frame.StartNs);
                Value(frame.EndNs);
                Value(frame.CpuMs);
                Value(frame.GpuMs);
                Value(static_cast<uint8_t>(frame.GpuCalibrated ? 1 : 0));
                Value(frame.DroppedScopes);
                Value(frame.VramMB);
                Value(frame.RamMB);
                for (const std::vector<TimelineScope>* scopes : { &frame.Cpu, &frame.Gpu })
                {
                    Value(static_cast<uint32_t>(scopes->size()));
                    for (const TimelineScope& scope : *scopes)
                    {
                        Value(scope.ScopeId);
                        Value(scope.Depth);
                        Value(scope.Lane);
                        Value(scope.StartNs);
                        Value(scope.EndNs);
                    }
                }
            }

        private:
            std::ofstream& m_Stream;
        };

        class CaptureReader
        {
        public:
            explicit CaptureReader(std::ifstream& stream) : m_Stream(stream) {}

            template<typename T>
            bool Value(T& value) { return static_cast<bool>(m_Stream.read(reinterpret_cast<char*>(&value), sizeof(T))); }
            bool Count(uint32_t& count) { return Value(count) && count <= MaxCaptureCount; }
            bool String(std::string& text)
            {
                uint32_t size = 0;
                if (!Value(size) || size > MaxCaptureString)
                    return false;
                text.resize(size);
                return size == 0 || static_cast<bool>(m_Stream.read(text.data(), size));
            }
            bool Frame(TimelineFrame& frame)
            {
                uint8_t calibrated = 0;
                if (!Value(frame.Number) || !Value(frame.StartNs) || !Value(frame.EndNs) || !Value(frame.CpuMs) || !Value(frame.GpuMs) ||
                    !Value(calibrated) || !Value(frame.DroppedScopes) || !Value(frame.VramMB) || !Value(frame.RamMB))
                    return false;
                frame.GpuCalibrated = calibrated != 0;
                for (std::vector<TimelineScope>* scopes : { &frame.Cpu, &frame.Gpu })
                {
                    uint32_t count = 0;
                    if (!Count(count))
                        return false;
                    scopes->resize(count);
                    for (TimelineScope& scope : *scopes)
                    {
                        if (!Value(scope.ScopeId) || !Value(scope.Depth) || !Value(scope.Lane) || !Value(scope.StartNs) || !Value(scope.EndNs))
                            return false;
                    }
                }
                return true;
            }
            bool Frames(std::vector<TimelineFrame>& frames)
            {
                uint32_t count = 0;
                if (!Count(count))
                    return false;
                frames.resize(count);
                for (TimelineFrame& frame : frames)
                {
                    if (!Frame(frame))
                        return false;
                }
                return true;
            }

        private:
            std::ifstream& m_Stream;
        };
    }

    bool Profiler::SaveTimeline(const std::string& path) const
    {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        if (!stream)
            return false;

        CaptureWriter writer(stream);
        stream.write(CaptureMagic, sizeof(CaptureMagic));
        writer.Value(CaptureVersion);
        writer.Value(m_SpikeThresholdMs);

        const uint32_t scopeCount = m_ScopeCount.load(std::memory_order_relaxed);
        writer.Value(scopeCount);
        for (uint32_t scopeId = 0; scopeId < scopeCount; ++scopeId)
        {
            const ProfileScopeInfo& info = *m_Scopes[scopeId];
            writer.String(info.Name ? info.Name : "");
            writer.String(info.Function ? info.Function : "");
            writer.String(info.File ? info.File : "");
            writer.Value(info.Line);
            writer.Value(static_cast<uint8_t>(info.IsWait ? 1 : 0));
        }

        writer.Value(static_cast<uint32_t>(m_TimelineThreadNames.size()));
        for (const std::string& name : m_TimelineThreadNames)
            writer.String(name);

        writer.Value(m_TimelineCount);
        for (uint32_t index = 0; index < m_TimelineCount; ++index)
            writer.Frame(GetTimelineFrame(index));
        writer.Value(static_cast<uint32_t>(m_SpikeFrames.size()));
        for (const TimelineFrame& frame : m_SpikeFrames)
            writer.Frame(frame);

        stream.flush();
        return static_cast<bool>(stream);
    }

    bool Profiler::LoadCapture(const std::string& path, ProfileCapture& outCapture)
    {
        outCapture = {};
        std::ifstream stream(path, std::ios::binary);
        if (!stream)
            return false;

        CaptureReader reader(stream);
        char magic[sizeof(CaptureMagic)] = {};
        uint32_t version = 0;
        if (!stream.read(magic, sizeof(magic)) || !std::equal(std::begin(magic), std::end(magic), std::begin(CaptureMagic)) ||
            !reader.Value(version) || version != CaptureVersion || !reader.Value(outCapture.SpikeThresholdMs))
            return false;

        uint32_t scopeCount = 0;
        if (!reader.Count(scopeCount))
            return false;
        outCapture.Scopes.resize(scopeCount);
        for (ProfileCaptureScope& scope : outCapture.Scopes)
        {
            uint8_t isWait = 0;
            if (!reader.String(scope.Name) || !reader.String(scope.Function) || !reader.String(scope.File) || !reader.Value(scope.Line) ||
                !reader.Value(isWait))
                return false;
            scope.IsWait = isWait != 0;
        }

        uint32_t threadCount = 0;
        if (!reader.Count(threadCount))
            return false;
        outCapture.ThreadNames.resize(threadCount);
        for (std::string& name : outCapture.ThreadNames)
        {
            if (!reader.String(name))
                return false;
        }

        if (!reader.Frames(outCapture.Frames) || !reader.Frames(outCapture.Spikes))
        {
            outCapture = {};
            return false;
        }
        return true;
    }

    TimelineFrame* Profiler::FindTimelineFrame(uint64_t frameNumber)
    {
        for (uint32_t back = 0; back < m_TimelineCount; ++back)
        {
            TimelineFrame& frame = m_Timeline[(m_TimelineNext + m_TimelineCapacity - 1 - back) % m_TimelineCapacity];
            if (frame.Number == frameNumber)
                return &frame;
            if (frame.Number < frameNumber)
                break;
        }
        return nullptr;
    }

    void Profiler::BuildTreeOrder(const std::vector<ScopeHistory>& histories, std::vector<ProfileScopeStats>& outScopes) const
    {
        outScopes.clear();

        const uint32_t count = static_cast<uint32_t>(histories.size());
        std::vector<std::vector<uint32_t>> children(count);
        std::vector<uint32_t> roots;
        for (uint32_t scopeId = 0; scopeId < count; ++scopeId)
        {
            if (!IsRecent(histories[scopeId].Timing.LastSampleFrame))
                continue;

            const uint32_t parentId = histories[scopeId].ParentId;
            if (parentId < count && parentId != scopeId && IsRecent(histories[parentId].Timing.LastSampleFrame))
                children[parentId].push_back(scopeId);
            else
                roots.push_back(scopeId);
        }

        std::vector<bool> listed(count, false);
        for (uint32_t rootId : roots)
            AppendSubtree(histories, children, rootId, 0, listed, outScopes);

        // Scopes whose most recent parents form a cycle (nesting changed between frames) have no root.
        for (uint32_t scopeId = 0; scopeId < count; ++scopeId)
        {
            if (!listed[scopeId] && IsRecent(histories[scopeId].Timing.LastSampleFrame))
                AppendSubtree(histories, children, scopeId, 0, listed, outScopes);
        }
    }

    void Profiler::AppendSubtree(const std::vector<ScopeHistory>& histories, const std::vector<std::vector<uint32_t>>& children,
                                 uint32_t scopeId, uint32_t depth, std::vector<bool>& listed, std::vector<ProfileScopeStats>& outScopes) const
    {
        if (listed[scopeId] || depth > MaxTreeDepth)
            return;

        listed[scopeId] = true;
        outScopes.push_back({ m_Scopes[scopeId]->Name, depth, Summarize(histories[scopeId].Timing) });
        for (uint32_t childId : children[scopeId])
            AppendSubtree(histories, children, childId, depth + 1, listed, outScopes);
    }

    bool Profiler::IsRecent(uint64_t lastSampleFrame) const
    {
        return lastSampleFrame != NeverSampled && m_FrameNumber - lastSampleFrame <= WindowFrames;
    }

    void Profiler::PushSample(History& history, float value, uint64_t frame)
    {
        history.Samples[history.Next] = value;
        history.Next = (history.Next + 1) % WindowFrames;
        history.Count = std::min(history.Count + 1, WindowFrames);
        history.Peak = std::max(history.Peak, value);
        history.LastSampleFrame = frame;
    }

    ProfileTiming Profiler::Summarize(const History& history)
    {
        ProfileTiming timing;
        if (history.Count == 0)
            return timing;

        // Until the window is full, the valid samples are [0, Count).
        float minValue = std::numeric_limits<float>::max();
        float maxValue = std::numeric_limits<float>::lowest();
        double sum = 0.0;
        for (uint32_t index = 0; index < history.Count; ++index)
        {
            const float value = history.Samples[index];
            minValue = std::min(minValue, value);
            maxValue = std::max(maxValue, value);
            sum += value;
        }

        timing.Last = history.Samples[(history.Next + WindowFrames - 1) % WindowFrames];
        timing.Min = minValue;
        timing.Max = maxValue;
        timing.Avg = sum / history.Count;
        timing.Peak = history.Peak;
        return timing;
    }
}
