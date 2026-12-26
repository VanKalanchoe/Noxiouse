#include "DistributionGraph.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <unordered_set>

namespace Nox
{
    uint32_t DistributionGraph::AddNode(const DistNodeDesc& desc)
    {
        const uint32_t id = m_NextNodeId++;
        NodeState state;
        state.Id = id;
        state.Desc = desc;
        state.Desc.StorageStored = std::clamp(state.Desc.StorageStored, 0.0, std::max(state.Desc.StorageCapacity, 0.0));
        m_Nodes.emplace(id, std::move(state));
        m_IslandsDirty = true;
        return id;
    }

    bool DistributionGraph::RemoveNode(uint32_t nodeId)
    {
        auto it = m_Nodes.find(nodeId);
        if (it == m_Nodes.end())
            return false;

        const std::vector<uint32_t> links = it->second.LinkIds;
        for (uint32_t lid : links)
            RemoveLink(lid);

        m_Nodes.erase(nodeId);
        m_IslandsDirty = true;
        return true;
    }

    bool DistributionGraph::SetNodeDesc(uint32_t nodeId, const DistNodeDesc& desc)
    {
        auto it = m_Nodes.find(nodeId);
        if (it == m_Nodes.end())
            return false;
        it->second.Desc = desc;
        it->second.Desc.StorageStored = std::clamp(it->second.Desc.StorageStored, 0.0, std::max(it->second.Desc.StorageCapacity, 0.0));
        return true;
    }

    const DistNodeDesc* DistributionGraph::GetNodeDesc(uint32_t nodeId) const
    {
        auto it = m_Nodes.find(nodeId);
        return it != m_Nodes.end() ? &it->second.Desc : nullptr;
    }

    uint32_t DistributionGraph::AddLink(const DistLinkDesc& desc)
    {
        if (desc.NodeA == desc.NodeB)
            return 0;
        auto itA = m_Nodes.find(desc.NodeA);
        auto itB = m_Nodes.find(desc.NodeB);
        if (itA == m_Nodes.end() || itB == m_Nodes.end())
            return 0;

        const uint32_t id = m_NextLinkId++;
        m_Links.emplace(id, LinkState{ id, desc, 0.0 });
        itA->second.LinkIds.push_back(id);
        itB->second.LinkIds.push_back(id);
        m_IslandsDirty = true;
        return id;
    }

    bool DistributionGraph::RemoveLink(uint32_t linkId)
    {
        auto it = m_Links.find(linkId);
        if (it == m_Links.end())
            return false;

        const uint32_t a = it->second.Desc.NodeA;
        const uint32_t b = it->second.Desc.NodeB;
        if (auto itA = m_Nodes.find(a); itA != m_Nodes.end())
            std::erase(itA->second.LinkIds, linkId);
        if (auto itB = m_Nodes.find(b); itB != m_Nodes.end())
            std::erase(itB->second.LinkIds, linkId);

        m_Links.erase(it);
        m_IslandsDirty = true;
        return true;
    }

    bool DistributionGraph::SetLinkActive(uint32_t linkId, bool active)
    {
        auto it = m_Links.find(linkId);
        if (it == m_Links.end())
            return false;
        if (it->second.Desc.Active != active)
        {
            it->second.Desc.Active = active;
            if (!active)
                it->second.LastFlow = 0.0;
            m_IslandsDirty = true;
        }
        return true;
    }

    bool DistributionGraph::SetLinkCapacity(uint32_t linkId, double capacity)
    {
        auto it = m_Links.find(linkId);
        if (it == m_Links.end())
            return false;
        it->second.Desc.Capacity = std::max(capacity, 0.0);
        return true;
    }

    double DistributionGraph::GetLinkLastFlow(uint32_t linkId) const
    {
        auto it = m_Links.find(linkId);
        return it != m_Links.end() ? it->second.LastFlow : 0.0;
    }

    void DistributionGraph::RebuildIslandsIfDirty()
    {
        if (!m_IslandsDirty)
            return;

        // Snapshot previous island assignments for merge/split detection.
        const size_t prevIslandCount = m_Islands.size();
        std::unordered_map<uint32_t, uint32_t> prevNodeIsland;
        prevNodeIsland.reserve(m_Nodes.size());
        for (const auto& [nid, n] : m_Nodes)
            prevNodeIsland[nid] = n.IslandId;

        m_Islands.clear();
        m_IslandNodes.clear();

        // Deterministic BFS over sorted node IDs so IslandIds are stable.
        std::vector<uint32_t> nodeIds;
        nodeIds.reserve(m_Nodes.size());
        for (const auto& [nid, _] : m_Nodes)
            nodeIds.push_back(nid);
        std::sort(nodeIds.begin(), nodeIds.end());

        std::unordered_set<uint32_t> visited;
        visited.reserve(m_Nodes.size());
        uint32_t nextIslandId = 1;

        std::queue<uint32_t> q;
        for (uint32_t startId : nodeIds)
        {
            if (visited.count(startId))
                continue;

            const uint32_t islandId = nextIslandId++;
            auto& members = m_IslandNodes[islandId];
            visited.insert(startId);
            q.push(startId);

            std::unordered_set<uint32_t> sourcePrevIslands;
            while (!q.empty())
            {
                const uint32_t curr = q.front();
                q.pop();
                NodeState& ns = m_Nodes[curr];
                ns.IslandId = islandId;
                members.push_back(curr);
                if (uint32_t prev = prevNodeIsland[curr]; prev != 0)
                    sourcePrevIslands.insert(prev);

                for (uint32_t lid : ns.LinkIds)
                {
                    const auto lit = m_Links.find(lid);
                    if (lit == m_Links.end() || !lit->second.Desc.Active)
                        continue;
                    const uint32_t neighbor = (lit->second.Desc.NodeA == curr) ? lit->second.Desc.NodeB : lit->second.Desc.NodeA;
                    if (!visited.count(neighbor))
                    {
                        visited.insert(neighbor);
                        q.push(neighbor);
                    }
                }
            }

            DistIslandSummary summary;
            summary.IslandId = islandId;
            summary.NodeCount = static_cast<uint32_t>(members.size());
            m_Islands.emplace(islandId, summary);

            if (sourcePrevIslands.size() > 1 && m_OnIslandMerged)
                m_OnIslandMerged(islandId);
        }

        if (prevIslandCount > 0 && m_Islands.size() > prevIslandCount && m_OnIslandSplit)
        {
            for (const auto& [iid, _] : m_Islands)
                m_OnIslandSplit(iid);
        }

        m_IslandsDirty = false;
    }

    uint32_t DistributionGraph::GetNodeIsland(uint32_t nodeId) const
    {
        auto it = m_Nodes.find(nodeId);
        return it != m_Nodes.end() ? it->second.IslandId : 0;
    }

    double DistributionGraph::GetNodeSatisfaction(uint32_t nodeId) const
    {
        auto it = m_Nodes.find(nodeId);
        return it != m_Nodes.end() ? it->second.SatisfactionRatio : 0.0;
    }

    double DistributionGraph::GetNodeStored(uint32_t nodeId) const
    {
        auto it = m_Nodes.find(nodeId);
        return it != m_Nodes.end() ? it->second.Desc.StorageStored : 0.0;
    }

    double DistributionGraph::GetNodePressure(uint32_t nodeId) const
    {
        auto it = m_Nodes.find(nodeId);
        return it != m_Nodes.end() ? it->second.Desc.Pressure : 0.0;
    }

    const DistIslandSummary* DistributionGraph::GetIslandSummary(uint32_t islandId) const
    {
        auto it = m_Islands.find(islandId);
        return it != m_Islands.end() ? &it->second : nullptr;
    }

    void DistributionGraph::SolveAggregatePools(double dt)
    {
        RebuildIslandsIfDirty();
        const double stepDt = std::max(dt, 0.0);

        for (auto& [islandId, members] : m_IslandNodes)
        {
            double totalSupply = 0.0;
            double totalDemand = 0.0;
            double totalStored = 0.0;
            double totalCap = 0.0;

            for (uint32_t nid : members)
            {
                const NodeState& n = m_Nodes[nid];
                if (!n.Desc.Enabled)
                    continue;
                if (n.Desc.Role == DistNodeRole::Producer)
                    totalSupply += std::max(n.Desc.SupplyRate, 0.0);
                else if (n.Desc.Role == DistNodeRole::Consumer)
                    totalDemand += std::max(n.Desc.DemandRate, 0.0);
                else if (n.Desc.Role == DistNodeRole::Storage)
                {
                    totalStored += std::max(n.Desc.StorageStored, 0.0);
                    totalCap += std::max(n.Desc.StorageCapacity, 0.0);
                }
            }

            double satisfaction = 1.0;
            const double netRate = totalSupply - totalDemand;

            if (netRate >= 0.0)
            {
                // Surplus: charge storage buffers proportionally to remaining headroom.
                const double surplus = netRate * stepDt;
                const double headroom = std::max(totalCap - totalStored, 0.0);
                if (surplus > 0.0 && headroom > 0.0)
                {
                    const double ratio = std::min(1.0, surplus / headroom);
                    totalStored = 0.0;
                    for (uint32_t nid : members)
                    {
                        NodeState& n = m_Nodes[nid];
                        if (!n.Desc.Enabled || n.Desc.Role != DistNodeRole::Storage)
                            continue;
                        const double space = std::max(n.Desc.StorageCapacity - n.Desc.StorageStored, 0.0);
                        n.Desc.StorageStored += space * ratio;
                        totalStored += n.Desc.StorageStored;
                    }
                }
            }
            else
            {
                // Deficit: discharge storage buffers to meet remaining demand.
                const double deficitEnergy = (-netRate) * stepDt;
                const double drawn = std::min(deficitEnergy, totalStored);
                if (drawn > 0.0 && totalStored > 0.0)
                {
                    const double drawRatio = drawn / totalStored;
                    totalStored = 0.0;
                    for (uint32_t nid : members)
                    {
                        NodeState& n = m_Nodes[nid];
                        if (!n.Desc.Enabled || n.Desc.Role != DistNodeRole::Storage)
                            continue;
                        n.Desc.StorageStored = std::max(0.0, n.Desc.StorageStored * (1.0 - drawRatio));
                        totalStored += n.Desc.StorageStored;
                    }
                }
                const double effectiveSupply = totalSupply + (stepDt > 1e-9 ? (drawn / stepDt) : 0.0);
                satisfaction = totalDemand > 1e-9 ? std::clamp(effectiveSupply / totalDemand, 0.0, 1.0) : 1.0;
            }

            DistIslandSummary& summary = m_Islands[islandId];
            summary.NodeCount = static_cast<uint32_t>(members.size());
            summary.TotalSupply = totalSupply;
            summary.TotalDemand = totalDemand;
            summary.TotalStored = totalStored;
            summary.TotalStorageCapacity = totalCap;
            summary.SatisfactionRatio = satisfaction;

            for (uint32_t nid : members)
            {
                NodeState& n = m_Nodes[nid];
                const double prev = n.SatisfactionRatio;
                const double next = n.Desc.Enabled ? satisfaction : 0.0;
                n.SatisfactionRatio = next;
                if (m_OnSatisfactionChanged && std::abs(next - prev) > 1e-6)
                    m_OnSatisfactionChanged(nid, prev, next);
            }
        }
    }

    void DistributionGraph::SolveCapacityFlow(uint32_t iterations, double dt)
    {
        RebuildIslandsIfDirty();
        const uint32_t iters = std::max(iterations, 1u);
        const double subDt = std::max(dt, 0.0) / static_cast<double>(iters);

        for (auto& [_, l] : m_Links)
            l.LastFlow = 0.0;

        for (uint32_t iter = 0; iter < iters; ++iter)
        {
            for (auto& [_, link] : m_Links)
            {
                if (!link.Desc.Active || link.Desc.Capacity <= 0.0)
                    continue;
                auto itA = m_Nodes.find(link.Desc.NodeA);
                auto itB = m_Nodes.find(link.Desc.NodeB);
                if (itA == m_Nodes.end() || itB == m_Nodes.end())
                    continue;
                NodeState& a = itA->second;
                NodeState& b = itB->second;
                if (!a.Desc.Enabled || !b.Desc.Enabled)
                    continue;

                const double diff = a.Desc.Pressure - b.Desc.Pressure;
                if (link.Desc.Directional && diff <= 0.0)
                    continue;

                // Equalize up to half the pressure difference, clamped by link capacity * subDt.
                const double maxTransfer = link.Desc.Capacity * subDt;
                const double transfer = std::clamp(diff * 0.5, -maxTransfer, maxTransfer);
                a.Desc.Pressure -= transfer;
                b.Desc.Pressure += transfer;
                link.LastFlow += transfer;
            }
        }

        if (dt > 1e-9)
        {
            for (auto& [_, l] : m_Links)
                l.LastFlow /= dt; // convert back to units/sec
        }
    }

    void DistributionGraph::Clear()
    {
        m_Nodes.clear();
        m_Links.clear();
        m_Islands.clear();
        m_IslandNodes.clear();
        m_IslandsDirty = false;
    }
}
