#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

namespace Nox
{
    enum class DistNodeRole : uint8_t
    {
        Relay = 0,
        Producer = 1,
        Consumer = 2,
        Storage = 3
    };

    struct DistNodeDesc
    {
        DistNodeRole Role = DistNodeRole::Relay;
        double SupplyRate = 0.0;      // units/sec produced (Producer)
        double DemandRate = 0.0;      // units/sec consumed (Consumer)
        double StorageCapacity = 0.0; // max buffer (Storage)
        double StorageStored = 0.0;   // current buffer (Storage)
        double Pressure = 0.0;        // scalar pressure for edge-capacity flow solver
        bool Enabled = true;
    };

    struct DistLinkDesc
    {
        uint32_t NodeA = 0;
        uint32_t NodeB = 0;
        double Capacity = 1e9; // max units/sec across link
        bool Active = true;    // switch / valve state
        bool Directional = false; // true: flow only from NodeA -> NodeB
    };

    struct DistIslandSummary
    {
        uint32_t IslandId = 0;
        uint32_t NodeCount = 0;
        double TotalSupply = 0.0;
        double TotalDemand = 0.0;
        double TotalStored = 0.0;
        double TotalStorageCapacity = 0.0;
        double SatisfactionRatio = 1.0; // 0..1
    };

    // Genre-agnostic distribution network solver (GS6): dynamic connected islands,
    // O(N) aggregate pool solver (power/oxygen/shared pools), and iterative edge-capacity
    // pressure/flow propagation solver (fluids/gas/heat/signals).
    class DistributionGraph
    {
    public:
        using IslandChangeCallback = std::function<void(uint32_t islandId)>;
        using SatisfactionCallback = std::function<void(uint32_t nodeId, double oldRatio, double newRatio)>;

        uint32_t AddNode(const DistNodeDesc& desc);
        bool RemoveNode(uint32_t nodeId);
        bool SetNodeDesc(uint32_t nodeId, const DistNodeDesc& desc);
        const DistNodeDesc* GetNodeDesc(uint32_t nodeId) const;

        uint32_t AddLink(const DistLinkDesc& desc);
        bool RemoveLink(uint32_t linkId);
        bool SetLinkActive(uint32_t linkId, bool active);
        bool SetLinkCapacity(uint32_t linkId, double capacity);
        double GetLinkLastFlow(uint32_t linkId) const;

        // Rebuilds dirty connected components (called automatically before solving).
        void RebuildIslandsIfDirty();

        uint32_t GetNodeIsland(uint32_t nodeId) const;
        double GetNodeSatisfaction(uint32_t nodeId) const;
        double GetNodeStored(uint32_t nodeId) const;
        double GetNodePressure(uint32_t nodeId) const;
        const DistIslandSummary* GetIslandSummary(uint32_t islandId) const;

        size_t GetNodeCount() const { return m_Nodes.size(); }
        size_t GetLinkCount() const { return m_Links.size(); }
        size_t GetIslandCount() const { return m_Islands.size(); }

        // Solver 1: O(N) per-island aggregate supply/demand + storage charge/discharge.
        void SolveAggregatePools(double dt);

        // Solver 2: Iterative pressure-gradient flow solver respecting LinkCapacity & Directional valves.
        void SolveCapacityFlow(uint32_t iterations = 8, double dt = 1.0);

        void SetOnIslandMerged(IslandChangeCallback cb) { m_OnIslandMerged = std::move(cb); }
        void SetOnIslandSplit(IslandChangeCallback cb) { m_OnIslandSplit = std::move(cb); }
        void SetOnNodeSatisfactionChanged(SatisfactionCallback cb) { m_OnSatisfactionChanged = std::move(cb); }

        void Clear();

    private:
        struct NodeState
        {
            uint32_t Id = 0;
            DistNodeDesc Desc;
            uint32_t IslandId = 0;
            double SatisfactionRatio = 1.0;
            std::vector<uint32_t> LinkIds;
        };

        struct LinkState
        {
            uint32_t Id = 0;
            DistLinkDesc Desc;
            double LastFlow = 0.0; // positive: A -> B, negative: B -> A
        };

        uint32_t m_NextNodeId = 1;
        uint32_t m_NextLinkId = 1;
        bool m_IslandsDirty = true;

        std::unordered_map<uint32_t, NodeState> m_Nodes;
        std::unordered_map<uint32_t, LinkState> m_Links;
        std::unordered_map<uint32_t, DistIslandSummary> m_Islands;
        std::unordered_map<uint32_t, std::vector<uint32_t>> m_IslandNodes;

        IslandChangeCallback m_OnIslandMerged;
        IslandChangeCallback m_OnIslandSplit;
        SatisfactionCallback m_OnSatisfactionChanged;
    };
}
