#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "NoxCore/Scripting/ScriptTypes.h"

namespace Nox
{
    // How frequently an opted-in entity / proxy is visited by SimScheduler (GS1).
    enum class SimTickPolicy : uint8_t
    {
        EveryTick = 0,   // Runs on every fixed simulation tick while awake.
        EveryNTicks = 1, // Runs every N ticks, staggered across ticks by (id % interval).
        EventDriven = 2  // Sleeps by default; Wake(id) schedules it for the next tick, then auto-sleeps.
    };

    using SimSystemCallback = std::function<void(const SimTickContext&)>;

    // Fixed-timestep simulation scheduler with ordered phases, time scaling, single-step debugging,
    // and zero-overhead sleep/wake staggered tick buckets (GS1: IEEE-754 + server-authoritative NoxNet).
    class SimScheduler
    {
    public:
        static constexpr uint32_t kDefaultTickRate = 60;
        static constexpr uint32_t kDefaultMaxCatchupTicks = 5;
        static constexpr size_t kPhaseCount = 6;

        SimScheduler() = default;

        // ------------------------------------------------------------------ Timing & Stepping

        void SetTickRate(uint32_t hz);
        uint32_t GetTickRate() const { return m_TickRate; }
        double GetFixedDelta() const { return m_FixedDelta; }

        void SetMaxCatchupTicks(uint32_t maxTicks) { m_MaxCatchupTicks = maxTicks > 0 ? maxTicks : 1; }
        uint32_t GetMaxCatchupTicks() const { return m_MaxCatchupTicks; }

        void SetTimeScale(float scale);
        float GetTimeScale() const { return m_TimeScale; }

        void SetPaused(bool paused) { m_Paused = paused; }
        bool IsPaused() const { return m_Paused; }

        // Queues one fixed simulation tick even while paused or TimeScale == 0.
        void StepOneTick() { ++m_PendingManualSteps; }

        // Advances the accumulator by frameDeltaSeconds and returns how many fixed ticks should run this frame.
        // Call GetLastStepFirstTick() + i (for i in 0..ticks-1) to obtain each tick's monotonically increasing TickIndex.
        uint32_t Advance(double frameDeltaSeconds);

        uint64_t GetCurrentTick() const { return m_CurrentTick; }
        uint64_t GetLastStepFirstTick() const { return m_LastStepFirstTick; }
        double GetElapsedTime() const { return static_cast<double>(m_CurrentTick) * m_FixedDelta; }
        double GetAccumulator() const { return m_Accumulator; }
        float GetInterpolationAlpha() const { return m_InterpolationAlpha; }

        // Builds a SimTickContext for a specific tick index (or current tick when tickIndex == 0).
        SimTickContext MakeContext(uint64_t tickIndex = 0) const;

        // Resets tick counter, accumulator, interpolation alpha, and manual steps (keeps registered systems & config).
        void ResetTiming();

        // ------------------------------------------------------------------ Ordered C++ Systems

        uint32_t RegisterSystem(std::string name, SimPhase phase, int32_t order, SimSystemCallback callback);
        bool UnregisterSystem(uint32_t handle);
        void ClearSystems();
        size_t GetRegisteredSystemCount() const { return m_Systems.size(); }

        // Executes all C++ systems registered in `phase` in deterministic (Order, Handle) order.
        void RunPhase(SimPhase phase, const SimTickContext& ctx);

        // ------------------------------------------------------------------ Sleep/Wake & Staggered Tick Buckets

        // Opts an entity/proxy ID into staggered / sleep-wake ticking.
        // EveryTick and EveryNTicks start awake; EventDriven starts asleep until Wake(id) is called.
        void SetTickPolicy(uint64_t id, SimTickPolicy policy, uint32_t interval = 1);
        void RemoveEntity(uint64_t id);

        // Removes an entity from the active iteration list (0 CPU cost while sleeping).
        void Sleep(uint64_t id);
        // Inserts an entity into the active iteration list.
        void Wake(uint64_t id);
        bool IsAwake(uint64_t id) const;
        bool HasEntity(uint64_t id) const { return m_Entities.find(id) != m_Entities.end(); }
        SimTickPolicy GetTickPolicy(uint64_t id) const;
        uint32_t GetTickInterval(uint64_t id) const;

        size_t GetTrackedEntityCount() const { return m_Entities.size(); }
        size_t GetAwakeEntityCount() const { return m_AwakeIds.size(); }

        // Collects all awake entities that are due on `tickIndex` (respecting EveryNTicks staggering).
        // EventDriven entities collected here are automatically put back to sleep after collection.
        void CollectDueEntities(uint64_t tickIndex, std::vector<uint64_t>& outDue);

        void ClearEntities();

    private:
        struct RegisteredSystem
        {
            uint32_t Handle = 0;
            std::string Name;
            SimPhase Phase = SimPhase::Simulation;
            int32_t Order = 0;
            SimSystemCallback Callback;
        };

        struct EntityEntry
        {
            SimTickPolicy Policy = SimTickPolicy::EveryTick;
            uint32_t Interval = 1;
            uint32_t AwakeIndex = UINT32_MAX; // index in m_AwakeIds, or UINT32_MAX when sleeping
        };

        void SortPhase(size_t phaseIdx);
        void AddToAwakeList(uint64_t id, EntityEntry& entry);
        void RemoveFromAwakeList(EntityEntry& entry);

        uint32_t m_TickRate = kDefaultTickRate;
        double m_FixedDelta = 1.0 / static_cast<double>(kDefaultTickRate);
        uint32_t m_MaxCatchupTicks = kDefaultMaxCatchupTicks;
        float m_TimeScale = 1.0f;
        bool m_Paused = false;
        uint32_t m_PendingManualSteps = 0;

        uint64_t m_CurrentTick = 0;
        uint64_t m_LastStepFirstTick = 0;
        double m_Accumulator = 0.0;
        float m_InterpolationAlpha = 0.0f;

        uint32_t m_NextSystemHandle = 1;
        std::vector<RegisteredSystem> m_Systems;
        std::vector<size_t> m_PhaseIndices[kPhaseCount];
        bool m_PhaseDirty[kPhaseCount] = {};

        std::unordered_map<uint64_t, EntityEntry> m_Entities;
        std::vector<uint64_t> m_AwakeIds; // dense active list for O(awake) iteration
    };
}
