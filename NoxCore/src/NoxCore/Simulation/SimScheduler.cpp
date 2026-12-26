#include "SimScheduler.h"

#include <algorithm>

namespace Nox
{
    void SimScheduler::SetTickRate(uint32_t hz)
    {
        m_TickRate = std::clamp(hz, 1u, 1000u);
        m_FixedDelta = 1.0 / static_cast<double>(m_TickRate);
    }

    void SimScheduler::SetTimeScale(float scale)
    {
        m_TimeScale = std::max(scale, 0.0f);
    }

    uint32_t SimScheduler::Advance(double frameDeltaSeconds)
    {
        uint32_t ticks = 0;
        m_LastStepFirstTick = m_CurrentTick + 1;

        if (m_PendingManualSteps > 0)
        {
            ticks = std::min(m_PendingManualSteps, m_MaxCatchupTicks);
            m_PendingManualSteps -= ticks;
            m_CurrentTick += ticks;
            m_InterpolationAlpha = 0.0f;
            return ticks;
        }

        if (m_Paused || m_TimeScale <= 0.0f)
            return 0;

        const double scaledDelta = std::max(frameDeltaSeconds, 0.0) * static_cast<double>(m_TimeScale);
        const double maxAccum = static_cast<double>(m_MaxCatchupTicks) * m_FixedDelta;
        m_Accumulator = std::min(m_Accumulator + scaledDelta, maxAccum);

        constexpr double kTickEpsilon = 1e-9;
        while (m_Accumulator + kTickEpsilon >= m_FixedDelta && ticks < m_MaxCatchupTicks)
        {
            m_Accumulator = std::max(0.0, m_Accumulator - m_FixedDelta);
            ++ticks;
        }

        m_CurrentTick += ticks;
        m_InterpolationAlpha = m_FixedDelta > 0.0
            ? static_cast<float>(std::clamp(m_Accumulator / m_FixedDelta, 0.0, 1.0))
            : 0.0f;
        return ticks;
    }

    SimTickContext SimScheduler::MakeContext(uint64_t tickIndex) const
    {
        const uint64_t idx = tickIndex > 0 ? tickIndex : m_CurrentTick;
        return SimTickContext{
            idx,
            m_FixedDelta,
            static_cast<double>(idx) * m_FixedDelta,
            m_Paused ? 0.0f : m_TimeScale,
            m_InterpolationAlpha
        };
    }

    void SimScheduler::ResetTiming()
    {
        m_CurrentTick = 0;
        m_LastStepFirstTick = 0;
        m_Accumulator = 0.0;
        m_InterpolationAlpha = 0.0f;
        m_PendingManualSteps = 0;
    }

    uint32_t SimScheduler::RegisterSystem(std::string name, SimPhase phase, int32_t order, SimSystemCallback callback)
    {
        const uint32_t handle = m_NextSystemHandle++;
        const size_t phaseIdx = static_cast<size_t>(phase);
        m_Systems.push_back(RegisteredSystem{ handle, std::move(name), phase, order, std::move(callback) });
        if (phaseIdx < kPhaseCount)
            m_PhaseDirty[phaseIdx] = true;
        return handle;
    }

    bool SimScheduler::UnregisterSystem(uint32_t handle)
    {
        for (size_t i = 0; i < m_Systems.size(); ++i)
        {
            if (m_Systems[i].Handle == handle)
            {
                const size_t phaseIdx = static_cast<size_t>(m_Systems[i].Phase);
                m_Systems.erase(m_Systems.begin() + static_cast<ptrdiff_t>(i));
                for (size_t p = 0; p < kPhaseCount; ++p)
                    m_PhaseDirty[p] = true;
                (void)phaseIdx;
                return true;
            }
        }
        return false;
    }

    void SimScheduler::ClearSystems()
    {
        m_Systems.clear();
        for (size_t p = 0; p < kPhaseCount; ++p)
        {
            m_PhaseIndices[p].clear();
            m_PhaseDirty[p] = false;
        }
    }

    void SimScheduler::SortPhase(size_t phaseIdx)
    {
        auto& bucket = m_PhaseIndices[phaseIdx];
        bucket.clear();
        const SimPhase target = static_cast<SimPhase>(phaseIdx);
        for (size_t i = 0; i < m_Systems.size(); ++i)
        {
            if (m_Systems[i].Phase == target)
                bucket.push_back(i);
        }
        std::sort(bucket.begin(), bucket.end(), [this](size_t a, size_t b)
        {
            const auto& sa = m_Systems[a];
            const auto& sb = m_Systems[b];
            if (sa.Order != sb.Order)
                return sa.Order < sb.Order;
            return sa.Handle < sb.Handle;
        });
        m_PhaseDirty[phaseIdx] = false;
    }

    void SimScheduler::RunPhase(SimPhase phase, const SimTickContext& ctx)
    {
        const size_t phaseIdx = static_cast<size_t>(phase);
        if (phaseIdx >= kPhaseCount)
            return;
        if (m_PhaseDirty[phaseIdx])
            SortPhase(phaseIdx);
        const auto& bucket = m_PhaseIndices[phaseIdx];
        for (size_t idx : bucket)
        {
            if (m_Systems[idx].Callback)
                m_Systems[idx].Callback(ctx);
        }
    }

    void SimScheduler::AddToAwakeList(uint64_t id, EntityEntry& entry)
    {
        if (entry.AwakeIndex != UINT32_MAX)
            return;
        entry.AwakeIndex = static_cast<uint32_t>(m_AwakeIds.size());
        m_AwakeIds.push_back(id);
    }

    void SimScheduler::RemoveFromAwakeList(EntityEntry& entry)
    {
        if (entry.AwakeIndex == UINT32_MAX)
            return;
        const uint32_t idx = entry.AwakeIndex;
        const uint32_t lastIdx = static_cast<uint32_t>(m_AwakeIds.size() - 1);
        if (idx != lastIdx)
        {
            const uint64_t movedId = m_AwakeIds[lastIdx];
            m_AwakeIds[idx] = movedId;
            if (auto it = m_Entities.find(movedId); it != m_Entities.end())
                it->second.AwakeIndex = idx;
        }
        m_AwakeIds.pop_back();
        entry.AwakeIndex = UINT32_MAX;
    }

    void SimScheduler::SetTickPolicy(uint64_t id, SimTickPolicy policy, uint32_t interval)
    {
        const uint32_t clampedInterval = std::max(interval, 1u);
        auto [it, inserted] = m_Entities.emplace(id, EntityEntry{});
        EntityEntry& entry = it->second;
        entry.Policy = policy;
        entry.Interval = (policy == SimTickPolicy::EveryNTicks) ? clampedInterval : 1u;

        if (policy == SimTickPolicy::EventDriven)
        {
            if (inserted)
                entry.AwakeIndex = UINT32_MAX;
            else
                RemoveFromAwakeList(entry);
        }
        else
        {
            AddToAwakeList(id, entry);
        }
    }

    void SimScheduler::RemoveEntity(uint64_t id)
    {
        auto it = m_Entities.find(id);
        if (it == m_Entities.end())
            return;
        RemoveFromAwakeList(it->second);
        m_Entities.erase(it);
    }

    void SimScheduler::Sleep(uint64_t id)
    {
        auto it = m_Entities.find(id);
        if (it == m_Entities.end())
            return;
        RemoveFromAwakeList(it->second);
    }

    void SimScheduler::Wake(uint64_t id)
    {
        auto it = m_Entities.find(id);
        if (it == m_Entities.end())
            return;
        AddToAwakeList(id, it->second);
    }

    bool SimScheduler::IsAwake(uint64_t id) const
    {
        auto it = m_Entities.find(id);
        return it != m_Entities.end() && it->second.AwakeIndex != UINT32_MAX;
    }

    SimTickPolicy SimScheduler::GetTickPolicy(uint64_t id) const
    {
        auto it = m_Entities.find(id);
        return it != m_Entities.end() ? it->second.Policy : SimTickPolicy::EveryTick;
    }

    uint32_t SimScheduler::GetTickInterval(uint64_t id) const
    {
        auto it = m_Entities.find(id);
        return it != m_Entities.end() ? it->second.Interval : 1u;
    }

    void SimScheduler::CollectDueEntities(uint64_t tickIndex, std::vector<uint64_t>& outDue)
    {
        outDue.clear();
        if (m_AwakeIds.empty())
            return;

        // Iterate backward so EventDriven entries can auto-sleep via swap-and-pop in O(1) without skipping elements.
        for (size_t i = m_AwakeIds.size(); i-- > 0;)
        {
            const uint64_t id = m_AwakeIds[i];
            auto it = m_Entities.find(id);
            if (it == m_Entities.end())
                continue;
            EntityEntry& entry = it->second;
            switch (entry.Policy)
            {
            case SimTickPolicy::EveryTick:
                outDue.push_back(id);
                break;
            case SimTickPolicy::EveryNTicks:
                if (entry.Interval <= 1u || (tickIndex % entry.Interval) == (id % entry.Interval))
                    outDue.push_back(id);
                break;
            case SimTickPolicy::EventDriven:
                outDue.push_back(id);
                RemoveFromAwakeList(entry);
                break;
            }
        }
    }

    void SimScheduler::ClearEntities()
    {
        m_Entities.clear();
        m_AwakeIds.clear();
    }
}
