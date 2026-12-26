#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include <NRIHPP/NRI.hpp>
#include "NoxCore/Utils/PlatformUtils.h"
#include "NoxCore/Renderer/MemoryBudget.h"

// Engine instrumentation layer (docs/plans/Engine_Architecture_Plan_2026.md 5.1). Engine code only uses the
// NOX_PROFILE_* macros below; they feed the in-engine Nox Stats (NOX_PROFILE_STATS) and Tracy
// (NOX_ENABLE_TRACY). Neither Tracy nor Vulkan headers are included here.

#if !defined(NOX_PROFILE_STATS)
    #define NOX_PROFILE_STATS 0
#endif
#if !defined(NOX_ENABLE_TRACY)
    #define NOX_ENABLE_TRACY 0
#endif
#define NOX_PROFILING_ENABLED (NOX_PROFILE_STATS || NOX_ENABLE_TRACY)

namespace nri
{
    class CommandBuffer;
    class GpuProfiler;
}

namespace Nox
{
    // Static description of one instrumented call site (one per macro expansion, never destroyed).
    struct ProfileScopeInfo
    {
        const char* Name;
        const char* Function;
        const char* File;
        uint32_t Line;
        bool IsWait = false; // time blocked on the GPU or display: excluded from the CPU frame time
    };

    // Milliseconds (or counter units) over the stats window; Peak is the maximum since the last reset.
    struct ProfileTiming
    {
        double Last = 0.0;
        double Min = 0.0;
        double Max = 0.0;
        double Avg = 0.0;
        double Peak = 0.0;
    };

    struct ProfileScopeStats
    {
        const char* Name = nullptr;
        uint32_t Depth = 0;
        ProfileTiming Timing;
    };

    struct ProfileCounterStats
    {
        const char* Name = nullptr;
        double Value = 0.0;
    };

    // Pipeline statistics of a GPU scope in the newest frame that measured it.
    struct ProfilePipelineStatistics
    {
        const char* Name = nullptr;
        uint64_t Fragments = 0;
        uint64_t TaskInvocations = 0;
        uint64_t MeshInvocations = 0;
    };

    struct ProfileMemoryStats
    {
        std::vector<nri::MemoryHeapStats> Heaps;
        bool BudgetFromDriver = false; // false: the allocator estimates usage/budget itself
        Platform::ProcessMemory Process;
        std::vector<MemoryCategoryStats> Categories; // what each part of the engine holds of the device budget (§5.8.3)
    };

    // One scope of a captured frame (the editor's frame timeline, like Unreal Insights' timing view): a CPU scope on its thread's
    // lane, a GPU scope on the GPU track. Times are std::chrono::steady_clock nanoseconds; GPU scopes are on that clock when the
    // device calibrates its timestamps (TimelineFrame::GpuCalibrated).
    struct TimelineScope
    {
        uint32_t ScopeId = 0;
        uint32_t Depth = 0; // nesting in its lane (0: outermost)
        uint32_t Lane = 0;  // CPU: Profiler::GetTimelineThreadName's index; GPU: 0 the graphics queue, 1 async compute, 2 transfer
        int64_t StartNs = 0;
        int64_t EndNs = 0;
    };

    struct TimelineFrame
    {
        uint64_t Number = 0;
        int64_t StartNs = 0; // the previous frame's end
        int64_t EndNs = 0;
        double CpuMs = 0.0;  // frame time minus wait scopes
        double GpuMs = -1.0; // "GPU Frame", -1 until its timestamps are read back (a few frames later)
        // GPU scopes placed with calibrated timestamps; otherwise (no VK_KHR_calibrated_timestamps) the GPU frame is drawn from StartNs.
        bool GpuCalibrated = false;
        uint32_t DroppedScopes = 0; // beyond MaxTimelineScopesPerFrame
        // Memory at the frame's end (the newest SubmitMemoryStats sample, taken a few times a second): device-local heap usage and the
        // process' private bytes, in MB; -1 before the first sample.
        float VramMB = -1.0f;
        float RamMB = -1.0f;
        std::vector<TimelineScope> Cpu; // in completion order
        std::vector<TimelineScope> Gpu;
    };

    // A saved frame timeline (Profiler::SaveTimeline, like an Unreal Insights .utrace or a Tracy capture): the frames, the slow
    // frames kept apart, and the names their scope ids and lanes refer to.
    struct ProfileCaptureScope
    {
        std::string Name;
        std::string Function;
        std::string File;
        uint32_t Line = 0;
        bool IsWait = false;
    };

    struct ProfileCapture
    {
        std::vector<ProfileCaptureScope> Scopes; // by scope id
        std::vector<std::string> ThreadNames;    // by CPU lane
        std::vector<TimelineFrame> Frames;       // oldest first
        std::vector<TimelineFrame> Spikes;       // oldest first
        float SpikeThresholdMs = 0.0f;
    };

    // GPU scope state of one command buffer while it is recorded (Profiler::BeginGpuScope). A frame's command buffers can
    // be recorded on different threads, each with its own context; a context is used by one thread at a time and keeps
    // its capacity across frames.
    class alignas(64) GpuScopeContext
    {
    public:
        // The context records a command buffer of the async compute queue: its scopes go on the timeline's compute track, timed
        // only where that queue writes timestamps (GpuProfiler::isComputeQueueSupported), and not to Tracy (one GPU context
        // there, whose zones must nest).
        void SetAsyncCompute(bool asyncCompute) { m_AsyncCompute = asyncCompute; }

    private:
        friend class Profiler;

        struct Scope
        {
            uint32_t ScopeId;
            uint32_t ParentId;
            uint32_t BeginQuery; // the end timestamp is BeginQuery + 1
            uint32_t Depth;      // under "GPU Frame" (depth 0)
            uint32_t Queue;      // 0 graphics, 1 async compute
        };

        struct Statistics
        {
            uint32_t ScopeId;
            uint32_t Query;
        };

    private:
        std::vector<Scope> m_Scopes;
        std::vector<uint32_t> m_OpenScopes; // indices into m_Scopes
        std::vector<Statistics> m_Statistics;
        uint32_t m_OpenStatistics = ~0u; // index into m_Statistics (statistics queries do not nest)
        bool m_AsyncCompute = false;
    };

    class Profiler
    {
    public:
        static constexpr uint32_t WindowFrames = 120;
        // Fixed so per-scope tables never reallocate while other threads read them.
        static constexpr uint32_t MaxScopes = 4096;
        // Frame timeline: the frames kept, and the CPU scopes kept of one frame.
        static constexpr uint32_t TimelineFrames = 300;
        static constexpr uint32_t MaxRecordingFrames = 12000;
        static constexpr uint32_t MaxTimelineScopesPerFrame = 65536;
        // Slow frames kept apart from the ring, so a hitch stays to be looked at after it scrolled out (Unreal Insights' and
        // PIX's "find the spikes"); a frame is copied once its GPU timings are in.
        static constexpr uint32_t MaxSpikeFrames = 64;
        static constexpr uint32_t SpikeCopyDelayFrames = 16;

        static Profiler& Get();

        Profiler(const Profiler&) = delete;
        Profiler& operator=(const Profiler&) = delete;

        // Called once per call site (static initialization inside the macros).
        uint32_t RegisterScope(const ProfileScopeInfo& info);
        // Scopes known only by a runtime name (task system tasks): one id per distinct name, the name is copied.
        uint32_t RegisterNamedScope(std::string_view name);
        // Names the calling thread in Tracy (worker threads of the task system).
        void SetThreadName(const char* name);

        // CPU scopes: any thread. Aggregated per frame on the main thread in EndFrame().
        void BeginCpuScope(uint32_t scopeId);
        void EndCpuScope(uint32_t scopeId);
        void EndFrame();

        // GPU scopes over the frame's command buffers (submitted together, possibly recorded in parallel).
        void SetGpuProfiler(nri::GpuProfiler* gpuProfiler);
        // Main thread, before recording: collects the slot's previous timings and opens the root "GPU Frame" scope
        // (GetGpuFrameTime).
        void BeginGpuFrame(uint32_t frameSlot);
        // Recorded first into the first submitted command buffer (outside rendering) / last into the last one.
        void RecordGpuFrameBegin(nri::CommandBuffer& cmd);
        void RecordGpuFrameEnd(nri::CommandBuffer& cmd);
        // By the thread recording the context's command buffer; scopes nest within a context under "GPU Frame".
        void BeginGpuScope(GpuScopeContext& context, nri::CommandBuffer& cmd, uint32_t scopeId);
        void EndGpuScope(GpuScopeContext& context, nri::CommandBuffer& cmd);
        // Pipeline statistics (triangles, fragments, task/mesh shader invocations) of a pass, when enabled and supported: by
        // the recording thread, outside rendering. Off by default: the queries cost GPU time.
        void SetPipelineStatisticsEnabled(bool enabled) { m_PipelineStatisticsEnabled.store(enabled, std::memory_order_relaxed); }
        bool IsPipelineStatisticsEnabled() const { return m_PipelineStatisticsEnabled.load(std::memory_order_relaxed); }
        bool IsPipelineStatisticsSupported() const;
        void BeginGpuStatistics(GpuScopeContext& context, nri::CommandBuffer& cmd, uint32_t scopeId);
        void EndGpuStatistics(GpuScopeContext& context, nri::CommandBuffer& cmd);
        // Main thread, after recording: takes the contexts' scopes in submission order and closes the frame.
        void EndGpuFrame(std::span<GpuScopeContext> contexts);

        // Transfer queue submissions (the upload manager, main thread), on the frame timeline's transfer track while it captures and
        // the device places GPU time on the CPU clock: begin after the command buffer's begin, end before its end, complete once the
        // submission finished. Returns / takes nri::GpuProfiler::InvalidQueryId when not timed.
        uint32_t BeginTransferSubmission(nri::CommandBuffer& cmd);
        void EndTransferSubmission(nri::CommandBuffer& cmd, uint32_t query);
        void CompleteTransferSubmission(uint32_t query);

        // Main thread.
        void SetCounter(uint32_t scopeId, double value);
        void SubmitMemoryStats(std::span<const nri::MemoryHeapStats> heaps, bool budgetFromDriver, const Platform::ProcessMemory& process,
                               std::span<const MemoryCategoryStats> categories);
        void ResetStats();

        // Nox Stats readers (main thread). Scopes come in tree order: parents before their children.
        bool IsGpuTimingAvailable() const;
        ProfileTiming GetFrameTime() const;    // wall time between frames
        ProfileTiming GetCpuFrameTime() const; // frame time minus wait scopes (GPU fence, present)
        ProfileTiming GetGpuFrameTime() const; // "GPU Frame" timestamps
        void GetCpuScopes(std::vector<ProfileScopeStats>& outScopes) const;
        void GetGpuScopes(std::vector<ProfileScopeStats>& outScopes) const;
        void GetCounters(std::vector<ProfileCounterStats>& outCounters) const;
        void GetPipelineStatistics(std::vector<ProfilePipelineStatistics>& outStatistics) const;
        const ProfileMemoryStats& GetMemoryStats() const { return m_MemoryStats; }

        // Frame timeline (main thread): while capturing, every frame's scopes with their start and end times are kept for the last
        // TimelineFrames frames. Off by default (the editor's Profiler window turns it on while it records).
        void SetTimelineCapture(bool capture) { m_TimelineCapture = capture; }
        bool IsTimelineCapturing() const { return m_TimelineCapture || m_Recording; }
        // A recording (the MCP tool "profile", stats.Profile): captures from now whatever the windows ask for, with room for `frames`
        // frames (at most MaxRecordingFrames) instead of the last TimelineFrames. End gives the usual ring back.
        void BeginRecording(uint32_t frames);
        void EndRecording();
        bool IsRecording() const { return m_Recording; }
        uint32_t GetTimelineCapacity() const { return m_TimelineCapacity; }
        uint32_t GetTimelineFrameCount() const { return m_TimelineCount; }
        // The frame being recorded now (TimelineFrame::Number once it ends; GPU scopes recorded now carry it too).
        uint64_t GetFrameNumber() const { return m_FrameNumber; }
        const TimelineFrame& GetTimelineFrame(uint32_t index) const; // 0: the oldest kept
        void ClearTimeline();
        // Frames whose frame or GPU time went above the threshold, oldest first (at most MaxSpikeFrames, the oldest dropped).
        void SetSpikeThresholdMs(float milliseconds) { m_SpikeThresholdMs = milliseconds; }
        float GetSpikeThresholdMs() const { return m_SpikeThresholdMs; }
        uint32_t GetSpikeFrameCount() const { return static_cast<uint32_t>(m_SpikeFrames.size()); }
        const TimelineFrame& GetSpikeFrame(uint32_t index) const { return m_SpikeFrames[index]; }
        // The kept frames, spikes and the names they use to a binary file (.noxprof); false when it cannot be written.
        bool SaveTimeline(const std::string& path) const;
        static bool LoadCapture(const std::string& path, ProfileCapture& outCapture);
        // The CPU lanes: "Main Thread", the task system's workers by their names, other threads "Thread n".
        uint32_t GetTimelineThreadCount() const { return static_cast<uint32_t>(m_TimelineThreadNames.size()); }
        const std::string& GetTimelineThreadName(uint32_t lane) const { return m_TimelineThreadNames[lane]; }
        // Whether GPU scopes can be placed on the CPU clock (calibrated timestamps).
        bool IsGpuTimelineCalibrated() const { return m_GpuCalibrated; }
        const ProfileScopeInfo* GetScopeInfo(uint32_t scopeId) const
        {
            return scopeId < m_ScopeCount.load(std::memory_order_relaxed) ? m_Scopes[scopeId] : nullptr;
        }

    private:
        struct History;
        struct ScopeHistory;
        struct ThreadScopeBuffer;
        struct GpuFrameRecord;

        Profiler() = default;

        uint32_t RegisterScopeLocked(const ProfileScopeInfo& info);
        ThreadScopeBuffer& GetThreadBuffer();
        void ProcessGpuReadback(GpuFrameRecord& frame);
        void BuildTreeOrder(const std::vector<ScopeHistory>& histories, std::vector<ProfileScopeStats>& outScopes) const;
        TimelineFrame* FindTimelineFrame(uint64_t frameNumber);
        void AppendSubtree(const std::vector<ScopeHistory>& histories, const std::vector<std::vector<uint32_t>>& children,
                           uint32_t scopeId, uint32_t depth, std::vector<bool>& listed, std::vector<ProfileScopeStats>& outScopes) const;
        bool IsRecent(uint64_t lastSampleFrame) const;
        void CopySpikeFrame();
        int64_t CalibratedNs(uint64_t ticks) const; // GPU ticks on the steady_clock through the calibration pair

        static void PushSample(History& history, float value, uint64_t frame);
        static ProfileTiming Summarize(const History& history);

    private:
        static constexpr uint32_t InvalidScopeId = ~0u;
        static constexpr uint32_t NoGpuSlot = ~0u;
        static constexpr uint64_t NeverSampled = ~0ull;

        struct History
        {
            std::array<float, WindowFrames> Samples{};
            uint32_t Count = 0;
            uint32_t Next = 0;
            uint64_t LastSampleFrame = NeverSampled;
            float Peak = 0.0f;
        };

        struct ScopeHistory
        {
            History Timing;
            uint32_t ParentId = InvalidScopeId; // from the most recent sample
        };

        struct CompletedCpuScope
        {
            uint32_t ScopeId;
            uint32_t ParentId;
            int64_t DurationNs;
            int64_t StartNs; // steady_clock
            uint32_t Depth;
            uint32_t Lane;   // set when drained
        };

        struct ThreadScopeBuffer
        {
            std::mutex Mutex; // uncontended: the owning thread appends, EndFrame() swaps once per frame
            std::vector<CompletedCpuScope> Completed;
            std::thread::id Thread;
            std::string Name; // SetThreadName
        };

        struct GpuFrameRecord
        {
            std::vector<GpuScopeContext::Scope> Scopes; // "GPU Frame" first, then the contexts in submission order
            std::vector<GpuScopeContext::Statistics> Statistics;
            bool TracyZonesEmitted = false;              // zone begins were sent to Tracy, so their times must be too
            uint64_t FrameNumber = 0;                    // the CPU frame that recorded it (frame timeline)
        };

        struct NamedScope
        {
            std::string Name;
            ProfileScopeInfo Info;
        };

        struct CounterValue
        {
            double Value = 0.0;
            uint64_t LastSetFrame = NeverSampled;
        };

        // Registry: ids are dense and never reused; an entry is written before its id is published.
        std::mutex m_RegistryMutex;
        std::array<const ProfileScopeInfo*, MaxScopes> m_Scopes{};
        std::atomic<uint32_t> m_ScopeCount = 0;
        std::deque<NamedScope> m_NamedScopes; // deque: registered ProfileScopeInfo/name storage never moves
        std::unordered_map<std::string, uint32_t> m_NamedScopeIds;

        // CPU
        std::mutex m_ThreadBuffersMutex;
        std::vector<std::unique_ptr<ThreadScopeBuffer>> m_ThreadBuffers;
        std::vector<CompletedCpuScope> m_DrainScratch;
        std::vector<double> m_CpuFrameMs;
        std::vector<ScopeHistory> m_CpuHistories;
        History m_FrameTime;
        History m_CpuFrameTime;
        std::chrono::steady_clock::time_point m_LastFrameEnd{};
        uint64_t m_FrameNumber = 0;

        // GPU
        nri::GpuProfiler* m_GpuProfiler = nullptr;
        std::vector<GpuFrameRecord> m_GpuFrames;
        std::vector<double> m_GpuFrameMs;
        std::vector<ScopeHistory> m_GpuHistories;
        History m_GpuFrameTime;
        uint32_t m_GpuFrameScopeId = InvalidScopeId;
        uint32_t m_GpuCurrentSlot = NoGpuSlot; // written on the main thread outside recording, read by recording threads
        bool m_TracyGpuContextCreated = false;
        std::atomic<bool> m_PipelineStatisticsEnabled = false;
        struct StatisticsValue
        {
            ProfilePipelineStatistics Values;
            uint64_t LastFrame = 0;
        };
        std::vector<StatisticsValue> m_GpuStatistics; // per scope

        // Frame timeline
        bool m_TimelineCapture = false;
        bool m_Recording = false;
        uint32_t m_TimelineCapacity = TimelineFrames;
        std::vector<TimelineFrame> m_Timeline; // ring of m_TimelineCapacity
        uint32_t m_TimelineNext = 0;
        uint32_t m_TimelineCount = 0;
        std::vector<std::string> m_TimelineThreadNames; // per lane (ThreadScopeBuffer index)
        bool m_GpuCalibrated = false;
        uint64_t m_GpuCalibrationTicks = 0;
        int64_t m_GpuCalibrationHostNs = 0;
        std::chrono::steady_clock::time_point m_LastGpuCalibration{};
        std::deque<TimelineFrame> m_SpikeFrames;
        float m_SpikeThresholdMs = 1000.0f / 60.0f;
        struct PendingTransfer
        {
            uint32_t Query;
            uint64_t FrameNumber; // the frame that submitted it
        };
        std::vector<PendingTransfer> m_PendingTransfers;
        uint32_t m_TransferScopeId = InvalidScopeId;

        // Counters + memory
        std::vector<CounterValue> m_Counters;
        ProfileMemoryStats m_MemoryStats;
    };

    class CpuProfileScope
    {
    public:
        explicit CpuProfileScope(uint32_t scopeId) : m_ScopeId(scopeId) { Profiler::Get().BeginCpuScope(scopeId); }
        ~CpuProfileScope() { Profiler::Get().EndCpuScope(m_ScopeId); }

        CpuProfileScope(const CpuProfileScope&) = delete;
        CpuProfileScope& operator=(const CpuProfileScope&) = delete;

    private:
        uint32_t m_ScopeId;
    };

}

#if NOX_PROFILING_ENABLED
    #define NOX_PROFILE_DECLARE_SITE_EX(var, name, isWait) \
        static const ::Nox::ProfileScopeInfo var##Info{ name, __FUNCTION__, __FILE__, static_cast<uint32_t>(__LINE__), isWait }; \
        static const uint32_t var##Id = ::Nox::Profiler::Get().RegisterScope(var##Info)
    #define NOX_PROFILE_DECLARE_SITE(var, name) NOX_PROFILE_DECLARE_SITE_EX(var, name, false)

    #define NOX_PROFILE_SCOPE_LINE2(name, line) NOX_PROFILE_DECLARE_SITE(noxProfileSite##line, name); ::Nox::CpuProfileScope noxProfileScope##line(noxProfileSite##line##Id)
    #define NOX_PROFILE_SCOPE_LINE(name, line) NOX_PROFILE_SCOPE_LINE2(name, line)
    #define NOX_PROFILE_SCOPE(name) NOX_PROFILE_SCOPE_LINE(name, __LINE__)
    #define NOX_PROFILE_FUNCTION() NOX_PROFILE_SCOPE(__FUNCTION__)

    #define NOX_PROFILE_WAIT_SCOPE_LINE2(name, line) NOX_PROFILE_DECLARE_SITE_EX(noxProfileSite##line, name, true); ::Nox::CpuProfileScope noxProfileScope##line(noxProfileSite##line##Id)
    #define NOX_PROFILE_WAIT_SCOPE_LINE(name, line) NOX_PROFILE_WAIT_SCOPE_LINE2(name, line)
    // CPU scope for time spent blocked on the GPU or display; excluded from the CPU frame time.
    #define NOX_PROFILE_WAIT_SCOPE(name) NOX_PROFILE_WAIT_SCOPE_LINE(name, __LINE__)

    #define NOX_PROFILE_COUNTER(name, value) do { NOX_PROFILE_DECLARE_SITE(noxProfileSite, name); ::Nox::Profiler::Get().SetCounter(noxProfileSiteId, static_cast<double>(value)); } while (false)
    #define NOX_PROFILE_FRAME() ::Nox::Profiler::Get().EndFrame()
#else
    #define NOX_PROFILE_SCOPE(name)
    #define NOX_PROFILE_FUNCTION()
    #define NOX_PROFILE_WAIT_SCOPE(name)
    #define NOX_PROFILE_COUNTER(name, value)
    #define NOX_PROFILE_FRAME()
#endif
