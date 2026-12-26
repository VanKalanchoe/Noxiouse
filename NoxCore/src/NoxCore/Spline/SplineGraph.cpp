#include "SplineGraph.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <queue>

namespace Nox
{
    namespace
    {
        constexpr double kPi = 3.14159265358979323846;
        constexpr char   kBinaryMagic[8] = { 'N', 'O', 'X', 'S', 'G', '0', '1', '\0' };

        void EraseValue(std::vector<uint32_t>& vec, uint32_t val)
        {
            auto it = std::find(vec.begin(), vec.end(), val);
            if (it != vec.end())
            {
                *it = vec.back();
                vec.pop_back();
            }
        }

        template<typename T>
        void WritePod(std::vector<uint8_t>& buf, const T& val)
        {
            const size_t offset = buf.size();
            buf.resize(offset + sizeof(T));
            std::memcpy(buf.data() + offset, &val, sizeof(T));
        }

        template<typename T>
        bool ReadPod(const uint8_t* data, size_t size, size_t& cursor, T& out)
        {
            if (cursor + sizeof(T) > size)
                return false;
            std::memcpy(&out, data + cursor, sizeof(T));
            cursor += sizeof(T);
            return true;
        }
    }

    // =========================================================================
    // SplineGraphOccupancy
    // =========================================================================

    void SplineGraphOccupancy::Clear()
    {
        m_EdgeIntervals.clear();
        m_NodeLocks.clear();
    }

    void SplineGraphOccupancy::ClearEdge(SplineGraphEdgeId edge)
    {
        if (!edge.IsValid())
            return;
        m_EdgeIntervals.erase(PackHandle(edge.Index, edge.Generation));
    }

    void SplineGraphOccupancy::AddInterval(SplineGraphEdgeId edge, double startDist, double endDist, uint64_t ownerId)
    {
        if (!edge.IsValid())
            return;
        if (startDist > endDist)
            std::swap(startDist, endDist);
        auto& list = m_EdgeIntervals[PackHandle(edge.Index, edge.Generation)];
        list.push_back({ startDist, endDist, ownerId });
        std::sort(list.begin(), list.end(), [](const Interval& a, const Interval& b) { return a.Start < b.Start; });
    }

    void SplineGraphOccupancy::RemoveOwner(uint64_t ownerId)
    {
        for (auto it = m_EdgeIntervals.begin(); it != m_EdgeIntervals.end(); )
        {
            auto& list = it->second;
            std::erase_if(list, [ownerId](const Interval& i) { return i.OwnerId == ownerId; });
            if (list.empty())
                it = m_EdgeIntervals.erase(it);
            else
                ++it;
        }
        for (auto it = m_NodeLocks.begin(); it != m_NodeLocks.end(); )
        {
            if (it->second == ownerId)
                it = m_NodeLocks.erase(it);
            else
                ++it;
        }
    }

    void SplineGraphOccupancy::RemoveOwnerOnEdge(SplineGraphEdgeId edge, uint64_t ownerId)
    {
        if (!edge.IsValid())
            return;
        auto it = m_EdgeIntervals.find(PackHandle(edge.Index, edge.Generation));
        if (it == m_EdgeIntervals.end())
            return;
        std::erase_if(it->second, [ownerId](const Interval& i) { return i.OwnerId == ownerId; });
        if (it->second.empty())
            m_EdgeIntervals.erase(it);
    }

    const std::vector<SplineGraphOccupancy::Interval>* SplineGraphOccupancy::GetEdgeIntervals(SplineGraphEdgeId edge) const
    {
        if (!edge.IsValid())
            return nullptr;
        auto it = m_EdgeIntervals.find(PackHandle(edge.Index, edge.Generation));
        return it != m_EdgeIntervals.end() ? &it->second : nullptr;
    }

    std::optional<SplineGraphOccupancy::OccupantHit> SplineGraphOccupancy::DistanceToNextOccupant(
        const SplineGraph& graph,
        const SplineGraphCursor& cursor,
        double maxLookahead,
        uint64_t ignoreOwnerId,
        bool followSingleContinuation) const
    {
        if (maxLookahead <= 0.0 || !graph.IsValidEdge(cursor.Edge))
            return std::nullopt;

        SplineGraphEdgeId curEdgeId = cursor.Edge;
        bool forward = cursor.Forward;
        double curPos = cursor.Distance;
        double scanned = 0.0;

        for (int hops = 0; hops < 64 && scanned < maxLookahead; ++hops)
        {
            const SplineGraphEdge* edge = graph.GetEdge(curEdgeId);
            if (!edge)
                break;

            if (const auto* intervals = GetEdgeIntervals(curEdgeId))
            {
                double bestGap = std::numeric_limits<double>::max();
                uint64_t bestOwner = 0;
                for (const Interval& iv : *intervals)
                {
                    if (ignoreOwnerId != 0 && iv.OwnerId == ignoreOwnerId)
                        continue;

                    if (forward)
                    {
                        if (iv.End < curPos)
                            continue;
                        const double gap = std::max(0.0, iv.Start - curPos);
                        if (gap < bestGap)
                        {
                            bestGap = gap;
                            bestOwner = iv.OwnerId;
                        }
                    }
                    else
                    {
                        if (iv.Start > curPos)
                            continue;
                        const double gap = std::max(0.0, curPos - iv.End);
                        if (gap < bestGap)
                        {
                            bestGap = gap;
                            bestOwner = iv.OwnerId;
                        }
                    }
                }

                if (bestGap < std::numeric_limits<double>::max())
                {
                    const double totalGap = scanned + bestGap;
                    if (totalGap <= maxLookahead)
                        return OccupantHit{ totalGap, bestOwner, curEdgeId };
                    return std::nullopt;
                }
            }

            const double remainingOnEdge = forward ? std::max(0.0, edge->Length - curPos) : std::max(0.0, curPos);
            scanned += remainingOnEdge;
            if (!followSingleContinuation || scanned >= maxLookahead)
                break;

            // Follow unambiguous single valid continuation edge.
            const SplineGraphNodeId endNodeId = SplineGraph::GetEdgeEndNode(*edge, forward);
            const SplineGraphNode* endNode = graph.GetNode(endNodeId);
            if (!endNode)
                break;

            SplineGraphEdgeId nextEdgeId;
            bool nextForward = true;
            uint32_t validCount = 0;
            for (const SplineGraphEdgeId candId : endNode->IncidentEdges)
            {
                if (candId == curEdgeId)
                    continue;
                if (!graph.IsTransitionAllowed(endNodeId, curEdgeId, candId))
                    continue;
                const SplineGraphEdge* cand = graph.GetEdge(candId);
                if (!cand)
                    continue;
                const bool candForward = (cand->NodeA == endNodeId);
                if (!SplineGraph::CanTraverseEdge(*cand, candForward))
                    continue;
                nextEdgeId = candId;
                nextForward = candForward;
                ++validCount;
                if (validCount > 1)
                    break;
            }

            if (validCount != 1)
                break;

            const SplineGraphEdge* nextEdge = graph.GetEdge(nextEdgeId);
            curEdgeId = nextEdgeId;
            forward = nextForward;
            curPos = nextForward ? 0.0 : nextEdge->Length;
        }

        return std::nullopt;
    }

    bool SplineGraphOccupancy::TryReserveNode(SplineGraphNodeId node, uint64_t ownerId)
    {
        if (!node.IsValid() || ownerId == 0)
            return false;
        const uint64_t key = PackHandle(node.Index, node.Generation);
        auto it = m_NodeLocks.find(key);
        if (it != m_NodeLocks.end())
            return it->second == ownerId;
        m_NodeLocks.emplace(key, ownerId);
        return true;
    }

    void SplineGraphOccupancy::ReleaseNode(SplineGraphNodeId node, uint64_t ownerId)
    {
        if (!node.IsValid())
            return;
        const uint64_t key = PackHandle(node.Index, node.Generation);
        auto it = m_NodeLocks.find(key);
        if (it != m_NodeLocks.end() && (ownerId == 0 || it->second == ownerId))
            m_NodeLocks.erase(it);
    }

    uint64_t SplineGraphOccupancy::GetNodeReservation(SplineGraphNodeId node) const
    {
        if (!node.IsValid())
            return 0;
        auto it = m_NodeLocks.find(PackHandle(node.Index, node.Generation));
        return it != m_NodeLocks.end() ? it->second : 0;
    }

    // =========================================================================
    // SplineGraph
    // =========================================================================

    SplineGraph::SplineGraph(double spatialCellSize)
        : m_CellSize(std::max(spatialCellSize, 1.0))
    {
    }

    void SplineGraph::Clear()
    {
        m_Nodes.clear();
        m_FreeNodes.clear();
        m_LiveNodeCount = 0;
        m_Edges.clear();
        m_FreeEdges.clear();
        m_LiveEdgeCount = 0;
        m_NodeGrid.clear();
        m_EdgeGrid.clear();
        ++m_TopologyVersion;
        ++m_RoutingVersion;
    }

    uint64_t SplineGraph::HashCell(int64_t cx, int64_t cy, int64_t cz) const
    {
        // SplitMix64 combine on signed cell coordinates.
        uint64_t h = static_cast<uint64_t>(cx) * 0x9E3779B97F4A7C15ull;
        h ^= static_cast<uint64_t>(cy) * 0xBF58476D1CE4E5B9ull + (h << 6) + (h >> 2);
        h ^= static_cast<uint64_t>(cz) * 0x94D049BB133111EBull + (h << 6) + (h >> 2);
        return h;
    }

    void SplineGraph::WorldToCell(const glm::dvec3& pos, int64_t& cx, int64_t& cy, int64_t& cz) const
    {
        cx = static_cast<int64_t>(std::floor(pos.x / m_CellSize));
        cy = (m_Dimension == SplineDimension::PlaneXZ) ? 0 : static_cast<int64_t>(std::floor(pos.y / m_CellSize));
        cz = (m_Dimension == SplineDimension::PlaneXY) ? 0 : static_cast<int64_t>(std::floor(pos.z / m_CellSize));
    }

    void SplineGraph::IndexNode(uint32_t index)
    {
        int64_t cx = 0, cy = 0, cz = 0;
        WorldToCell(m_Nodes[index].Data.Position, cx, cy, cz);
        m_NodeGrid[HashCell(cx, cy, cz)].push_back(index);
    }

    void SplineGraph::UnindexNode(uint32_t index)
    {
        int64_t cx = 0, cy = 0, cz = 0;
        WorldToCell(m_Nodes[index].Data.Position, cx, cy, cz);
        auto it = m_NodeGrid.find(HashCell(cx, cy, cz));
        if (it != m_NodeGrid.end())
        {
            EraseValue(it->second, index);
            if (it->second.empty())
                m_NodeGrid.erase(it);
        }
    }

    void SplineGraph::IndexEdge(uint32_t index)
    {
        EdgeSlot& slot = m_Edges[index];
        const SplineBounds b = slot.Data.Curve.GetBounds();
        if (!b.Valid)
            return;
        WorldToCell(b.Min, slot.CellMinX, slot.CellMinY, slot.CellMinZ);
        WorldToCell(b.Max, slot.CellMaxX, slot.CellMaxY, slot.CellMaxZ);
        for (int64_t x = slot.CellMinX; x <= slot.CellMaxX; ++x)
            for (int64_t y = slot.CellMinY; y <= slot.CellMaxY; ++y)
                for (int64_t z = slot.CellMinZ; z <= slot.CellMaxZ; ++z)
                    m_EdgeGrid[HashCell(x, y, z)].push_back(index);
    }

    void SplineGraph::UnindexEdge(uint32_t index)
    {
        const EdgeSlot& slot = m_Edges[index];
        for (int64_t x = slot.CellMinX; x <= slot.CellMaxX; ++x)
            for (int64_t y = slot.CellMinY; y <= slot.CellMaxY; ++y)
                for (int64_t z = slot.CellMinZ; z <= slot.CellMaxZ; ++z)
                {
                    auto it = m_EdgeGrid.find(HashCell(x, y, z));
                    if (it != m_EdgeGrid.end())
                    {
                        EraseValue(it->second, index);
                        if (it->second.empty())
                            m_EdgeGrid.erase(it);
                    }
                }
    }

    bool SplineGraph::IsValidNode(SplineGraphNodeId id) const
    {
        return id.Index < m_Nodes.size() && m_Nodes[id.Index].Alive && m_Nodes[id.Index].Generation == id.Generation;
    }

    bool SplineGraph::IsValidEdge(SplineGraphEdgeId id) const
    {
        return id.Index < m_Edges.size() && m_Edges[id.Index].Alive && m_Edges[id.Index].Generation == id.Generation;
    }

    const SplineGraphNode* SplineGraph::GetNode(SplineGraphNodeId id) const
    {
        return IsValidNode(id) ? &m_Nodes[id.Index].Data : nullptr;
    }

    const SplineGraphEdge* SplineGraph::GetEdge(SplineGraphEdgeId id) const
    {
        return IsValidEdge(id) ? &m_Edges[id.Index].Data : nullptr;
    }

    void SplineGraph::ForEachNode(const std::function<void(const SplineGraphNode&)>& fn) const
    {
        for (const NodeSlot& slot : m_Nodes)
            if (slot.Alive)
                fn(slot.Data);
    }

    void SplineGraph::ForEachEdge(const std::function<void(const SplineGraphEdge&)>& fn) const
    {
        for (const EdgeSlot& slot : m_Edges)
            if (slot.Alive)
                fn(slot.Data);
    }

    SplineGraphNodeId SplineGraph::AddNode(const glm::dvec3& position, const glm::vec3& axis,
                                     uint64_t tags, UUID ownerEntity, uint32_t userFlags)
    {
        uint32_t index = 0;
        if (!m_FreeNodes.empty())
        {
            index = m_FreeNodes.back();
            m_FreeNodes.pop_back();
        }
        else
        {
            index = static_cast<uint32_t>(m_Nodes.size());
            m_Nodes.emplace_back();
        }

        NodeSlot& slot = m_Nodes[index];
        slot.Alive = true;
        slot.Data = SplineGraphNode{};
        slot.Data.Id = { index, slot.Generation };
        slot.Data.Position = position;
        if (m_Dimension == SplineDimension::PlaneXY)
            slot.Data.Position.z = 0.0;
        else if (m_Dimension == SplineDimension::PlaneXZ)
            slot.Data.Position.y = 0.0;
        const float axisLen = glm::length(axis);
        slot.Data.Axis = axisLen > 1e-6f ? (axis / axisLen) : glm::vec3(0.0f, 0.0f, 1.0f);
        slot.Data.Tags = tags;
        slot.Data.UserFlags = userFlags;
        slot.Data.OwnerEntity = ownerEntity;

        ++m_LiveNodeCount;
        IndexNode(index);
        ++m_TopologyVersion;

        if (m_Callbacks.OnNodeAdded)
            m_Callbacks.OnNodeAdded(slot.Data.Id);
        return slot.Data.Id;
    }

    bool SplineGraph::RemoveNode(SplineGraphNodeId id, bool removeIncidentEdges)
    {
        if (!IsValidNode(id))
            return false;

        NodeSlot& slot = m_Nodes[id.Index];
        if (!slot.Data.IncidentEdges.empty())
        {
            if (!removeIncidentEdges)
                return false;
            const std::vector<SplineGraphEdgeId> copy = slot.Data.IncidentEdges;
            for (const SplineGraphEdgeId e : copy)
                RemoveEdge(e, false);
        }

        if (m_Callbacks.OnNodeRemoved)
            m_Callbacks.OnNodeRemoved(id);

        UnindexNode(id.Index);
        slot.Alive = false;
        slot.Data = SplineGraphNode{};
        ++slot.Generation;
        m_FreeNodes.push_back(id.Index);
        --m_LiveNodeCount;
        ++m_TopologyVersion;
        ++m_RoutingVersion;
        return true;
    }

    bool SplineGraph::MoveNode(SplineGraphNodeId id, const glm::dvec3& newPosition)
    {
        if (!IsValidNode(id))
            return false;

        NodeSlot& slot = m_Nodes[id.Index];
        UnindexNode(id.Index);
        glm::dvec3 pos = newPosition;
        if (m_Dimension == SplineDimension::PlaneXY) pos.z = 0.0;
        else if (m_Dimension == SplineDimension::PlaneXZ) pos.y = 0.0;
        slot.Data.Position = pos;
        IndexNode(id.Index);

        for (const SplineGraphEdgeId eid : slot.Data.IncidentEdges)
        {
            if (!IsValidEdge(eid))
                continue;
            EdgeSlot& es = m_Edges[eid.Index];
            UnindexEdge(eid.Index);
            if (es.Data.Curve.GetKnotCount() >= 2)
            {
                if (es.Data.NodeA == id)
                {
                    SplineKnot k0 = es.Data.Curve.GetKnots().front();
                    k0.Position = pos;
                    es.Data.Curve.SetKnot(0, k0);
                }
                if (es.Data.NodeB == id)
                {
                    const uint32_t last = es.Data.Curve.GetKnotCount() - 1;
                    SplineKnot kLast = es.Data.Curve.GetKnots().back();
                    kLast.Position = pos;
                    es.Data.Curve.SetKnot(last, kLast);
                }
                es.Data.Length = es.Data.Curve.GetTotalLength();
            }
            IndexEdge(eid.Index);
        }

        RebuildNodeTransitions(id);
        ++m_TopologyVersion;
        ++m_RoutingVersion;
        return true;
    }

    SplineGraphEdgeId SplineGraph::ConnectNodes(SplineGraphNodeId nodeA, SplineGraphNodeId nodeB, SplineCurve curve,
                                          SplineEdgeDirection direction, uint64_t tags, float costMultiplier,
                                          UUID ownerEntity, uint32_t userFlags)
    {
        if (!IsValidNode(nodeA) || !IsValidNode(nodeB))
            return {};

        const glm::dvec3 posA = m_Nodes[nodeA.Index].Data.Position;
        const glm::dvec3 posB = m_Nodes[nodeB.Index].Data.Position;

        // Ensure curve endpoints are anchored strictly to NodeA & NodeB positions.
        if (!curve.IsValid())
        {
            curve = SplineCurve::BuildLine(posA, posB, m_Dimension);
        }
        else
        {
            SplineKnot k0 = curve.GetKnots().front();
            k0.Position = posA;
            curve.SetKnot(0, k0);
            const uint32_t lastIdx = curve.GetKnotCount() - 1;
            SplineKnot kLast = curve.GetKnots().back();
            kLast.Position = posB;
            curve.SetKnot(lastIdx, kLast);
        }

        uint32_t index = 0;
        if (!m_FreeEdges.empty())
        {
            index = m_FreeEdges.back();
            m_FreeEdges.pop_back();
        }
        else
        {
            index = static_cast<uint32_t>(m_Edges.size());
            m_Edges.emplace_back();
        }

        EdgeSlot& slot = m_Edges[index];
        slot.Alive = true;
        slot.Data = SplineGraphEdge{};
        slot.Data.Id = { index, slot.Generation };
        slot.Data.NodeA = nodeA;
        slot.Data.NodeB = nodeB;
        slot.Data.Direction = direction;
        slot.Data.Curve = std::move(curve);
        slot.Data.Length = slot.Data.Curve.GetTotalLength();
        slot.Data.CostMultiplier = std::max(costMultiplier, 1e-4f);
        slot.Data.Blocked = false;
        slot.Data.Tags = tags;
        slot.Data.UserFlags = userFlags;
        slot.Data.OwnerEntity = ownerEntity;

        m_Nodes[nodeA.Index].Data.IncidentEdges.push_back(slot.Data.Id);
        if (nodeB != nodeA)
            m_Nodes[nodeB.Index].Data.IncidentEdges.push_back(slot.Data.Id);

        ++m_LiveEdgeCount;
        IndexEdge(index);

        RebuildNodeTransitions(nodeA);
        if (nodeB != nodeA)
            RebuildNodeTransitions(nodeB);

        ++m_TopologyVersion;
        ++m_RoutingVersion;

        if (m_Callbacks.OnEdgeAdded)
            m_Callbacks.OnEdgeAdded(slot.Data.Id);
        return slot.Data.Id;
    }

    bool SplineGraph::RemoveEdge(SplineGraphEdgeId id, bool pruneOrphanNodes)
    {
        if (!IsValidEdge(id))
            return false;

        EdgeSlot& slot = m_Edges[id.Index];
        const SplineGraphNodeId nodeA = slot.Data.NodeA;
        const SplineGraphNodeId nodeB = slot.Data.NodeB;

        if (m_Callbacks.OnEdgeRemoved)
            m_Callbacks.OnEdgeRemoved(id);

        // Clear any adjacent-edge back-links pointing at `id`.
        if (IsValidEdge(slot.Data.LeftAdjacentEdge) && m_Edges[slot.Data.LeftAdjacentEdge.Index].Data.RightAdjacentEdge == id)
            m_Edges[slot.Data.LeftAdjacentEdge.Index].Data.RightAdjacentEdge = {};
        if (IsValidEdge(slot.Data.RightAdjacentEdge) && m_Edges[slot.Data.RightAdjacentEdge.Index].Data.LeftAdjacentEdge == id)
            m_Edges[slot.Data.RightAdjacentEdge.Index].Data.LeftAdjacentEdge = {};

        auto detachFromNode = [&](SplineGraphNodeId nid)
        {
            if (!IsValidNode(nid))
                return;
            SplineGraphNode& n = m_Nodes[nid.Index].Data;
            std::erase(n.IncidentEdges, id);
            std::erase_if(n.Transitions, [id](const SplineGraphTransition& t) { return t.FromEdge == id || t.ToEdge == id; });
        };

        detachFromNode(nodeA);
        if (nodeB != nodeA)
            detachFromNode(nodeB);

        UnindexEdge(id.Index);
        slot.Alive = false;
        slot.Data = SplineGraphEdge{};
        ++slot.Generation;
        m_FreeEdges.push_back(id.Index);
        --m_LiveEdgeCount;

        ++m_TopologyVersion;
        ++m_RoutingVersion;

        if (pruneOrphanNodes)
        {
            if (IsValidNode(nodeA) && m_Nodes[nodeA.Index].Data.IncidentEdges.empty())
                RemoveNode(nodeA, false);
            if (nodeB != nodeA && IsValidNode(nodeB) && m_Nodes[nodeB.Index].Data.IncidentEdges.empty())
                RemoveNode(nodeB, false);
        }
        return true;
    }

    SplineGraphSplitResult SplineGraph::SplitEdge(SplineGraphEdgeId edgeId, double distanceFromNodeA)
    {
        SplineGraphSplitResult result;
        if (!IsValidEdge(edgeId))
            return result;

        // Copy needed metadata before mutating slots (vector reallocation safety).
        const SplineGraphEdge oldEdge = m_Edges[edgeId.Index].Data;
        if (distanceFromNodeA <= 1e-4 || distanceFromNodeA >= oldEdge.Length - 1e-4)
            return result;

        auto [firstCurve, secondCurve] = oldEdge.Curve.SubdivideAt(distanceFromNodeA);
        const glm::dvec3 splitPos = oldEdge.Curve.EvaluatePosition(distanceFromNodeA);
        const glm::vec3 splitTangent = oldEdge.Curve.EvaluateTangent(distanceFromNodeA);

        const SplineGraphNodeId midNode = AddNode(splitPos, splitTangent, 0);
        const SplineGraphEdgeId firstId = ConnectNodes(oldEdge.NodeA, midNode, std::move(firstCurve),
                                                 oldEdge.Direction, oldEdge.Tags, oldEdge.CostMultiplier, 0, oldEdge.UserFlags);
        const SplineGraphEdgeId secondId = ConnectNodes(midNode, oldEdge.NodeB, std::move(secondCurve),
                                                  oldEdge.Direction, oldEdge.Tags, oldEdge.CostMultiplier, 0, oldEdge.UserFlags);

        if (oldEdge.Blocked)
        {
            SetEdgeBlocked(firstId, true);
            SetEdgeBlocked(secondId, true);
        }

        // Preserve any custom transition permissions at NodeA / NodeB by copying overrides from `oldEdge` -> `firstId`/`secondId`.
        auto remapTransitions = [&](SplineGraphNodeId nid, SplineGraphEdgeId replacement)
        {
            if (!IsValidNode(nid))
                return;
            SplineGraphNode& n = m_Nodes[nid.Index].Data;
            for (const SplineGraphTransition& oldT : n.Transitions)
            {
                if (oldT.FromEdge == edgeId && oldT.ToEdge != edgeId)
                {
                    SetTransitionAllowed(nid, replacement, oldT.ToEdge, oldT.Allowed);
                    SetTransitionExtraCost(nid, replacement, oldT.ToEdge, oldT.ExtraCost);
                }
                else if (oldT.ToEdge == edgeId && oldT.FromEdge != edgeId)
                {
                    SetTransitionAllowed(nid, oldT.FromEdge, replacement, oldT.Allowed);
                    SetTransitionExtraCost(nid, oldT.FromEdge, replacement, oldT.ExtraCost);
                }
            }
        };
        remapTransitions(oldEdge.NodeA, firstId);
        remapTransitions(oldEdge.NodeB, secondId);

        RemoveEdge(edgeId, false);

        result.Success = true;
        result.NewNode = midNode;
        result.FirstEdge = firstId;
        result.SecondEdge = secondId;

        if (m_Callbacks.OnEdgeSplit)
        {
            m_Callbacks.OnEdgeSplit(SplineGraphEdgeSplitEvent{
                edgeId, distanceFromNodeA, midNode, firstId, secondId
            });
        }
        return result;
    }

    SplineGraphEdgeId SplineGraph::MergePassThroughNode(SplineGraphNodeId nodeId)
    {
        if (!IsValidNode(nodeId))
            return {};

        const SplineGraphNode nodeCopy = m_Nodes[nodeId.Index].Data;
        if (nodeCopy.IncidentEdges.size() != 2)
            return {};

        const SplineGraphEdge* e0Ptr = GetEdge(nodeCopy.IncidentEdges[0]);
        const SplineGraphEdge* e1Ptr = GetEdge(nodeCopy.IncidentEdges[1]);
        if (!e0Ptr || !e1Ptr)
            return {};

        const SplineGraphEdge e0 = *e0Ptr;
        const SplineGraphEdge e1 = *e1Ptr;
        if (e0.Tags != e1.Tags || e0.Blocked != e1.Blocked)
            return {};

        // Orient so merged runs from outerA -> nodeId -> outerB.
        const bool e0EndsAtMid = (e0.NodeB == nodeId);
        const bool e1StartsAtMid = (e1.NodeA == nodeId);
        const SplineGraphNodeId outerA = e0EndsAtMid ? e0.NodeA : e0.NodeB;
        const SplineGraphNodeId outerB = e1StartsAtMid ? e1.NodeB : e1.NodeA;
        if (outerA == outerB)
            return {};

        // Verify direction compatibility.
        auto effectiveDir = [](SplineEdgeDirection d, bool reversed) -> SplineEdgeDirection
        {
            if (!reversed || d == SplineEdgeDirection::Bidirectional)
                return d;
            return d == SplineEdgeDirection::ForwardOnly ? SplineEdgeDirection::ReverseOnly : SplineEdgeDirection::ForwardOnly;
        };
        const SplineEdgeDirection dir0 = effectiveDir(e0.Direction, !e0EndsAtMid);
        const SplineEdgeDirection dir1 = effectiveDir(e1.Direction, !e1StartsAtMid);
        if (dir0 != dir1)
            return {};

        auto orientedKnots = [](const SplineCurve& curve, bool reverse) -> std::vector<SplineKnot>
        {
            std::vector<SplineKnot> knots = curve.GetKnots();
            if (reverse)
            {
                std::reverse(knots.begin(), knots.end());
                for (SplineKnot& k : knots)
                {
                    std::swap(k.TangentIn, k.TangentOut);
                    k.Roll = -k.Roll;
                }
            }
            return knots;
        };

        std::vector<SplineKnot> k0 = orientedKnots(e0.Curve, !e0EndsAtMid);
        std::vector<SplineKnot> k1 = orientedKnots(e1.Curve, !e1StartsAtMid);
        if (k0.size() < 2 || k1.size() < 2)
            return {};

        // Combine knots, merging the shared middle knot's incoming & outgoing handles.
        SplineKnot midKnot = k0.back();
        midKnot.TangentOut = k1.front().TangentOut;
        midKnot.Mode = SplineKnotMode::BezierBroken;
        k0.back() = midKnot;
        for (size_t i = 1; i < k1.size(); ++i)
            k0.push_back(k1[i]);

        SplineCurve merged;
        merged.SetDimension(m_Dimension);
        merged.SetUpMode(e0.Curve.GetUpMode());
        merged.SetKnots(std::move(k0));

        const float avgCost = 0.5f * (e0.CostMultiplier + e1.CostMultiplier);
        const SplineGraphEdgeId mergedId = ConnectNodes(outerA, outerB, std::move(merged), dir0, e0.Tags, avgCost, 0, e0.UserFlags);
        if (e0.Blocked)
            SetEdgeBlocked(mergedId, true);

        RemoveEdge(e0.Id, false);
        RemoveEdge(e1.Id, false);
        RemoveNode(nodeId, false);
        return mergedId;
    }

    glm::vec3 SplineGraph::GetEdgeEndTangent(const SplineGraphEdge& edge, bool enteringNodeB) const
    {
        if (enteringNodeB)
            return edge.Curve.EvaluateTangent(edge.Length);
        return -edge.Curve.EvaluateTangent(0.0);
    }

    void SplineGraph::RebuildNodeTransitions(SplineGraphNodeId nodeId, float maxTurnAngleDegrees)
    {
        if (!IsValidNode(nodeId))
            return;
        const float limitDeg = maxTurnAngleDegrees >= 0.0f ? maxTurnAngleDegrees : m_DefaultMaxTurnAngleDeg;
        const float minCos = static_cast<float>(std::cos(static_cast<double>(limitDeg) * kPi / 180.0));

        SplineGraphNode& node = m_Nodes[nodeId.Index].Data;
        node.Transitions.clear();

        for (const SplineGraphEdgeId inId : node.IncidentEdges)
        {
            const SplineGraphEdge* inEdge = GetEdge(inId);
            if (!inEdge)
                continue;
            const bool inForward = (inEdge->NodeB == nodeId);
            // Direction of travel arriving at `nodeId` along `inEdge`:
            const glm::vec3 arriveDir = inForward ? inEdge->Curve.EvaluateTangent(inEdge->Length)
                                                  : -inEdge->Curve.EvaluateTangent(0.0);

            for (const SplineGraphEdgeId outId : node.IncidentEdges)
            {
                if (outId == inId)
                    continue; // No automatic instant U-turns onto the same edge
                const SplineGraphEdge* outEdge = GetEdge(outId);
                if (!outEdge)
                    continue;
                const bool outForward = (outEdge->NodeA == nodeId);
                // Direction of travel leaving `nodeId` along `outEdge`:
                const glm::vec3 leaveDir = outForward ? outEdge->Curve.EvaluateTangent(0.0)
                                                      : -outEdge->Curve.EvaluateTangent(outEdge->Length);

                const float alignment = glm::dot(arriveDir, leaveDir);
                const bool allowed = alignment >= minCos - 1e-4f;
                node.Transitions.push_back(SplineGraphTransition{ inId, outId, 0.0f, allowed });
            }
        }
        ++m_RoutingVersion;
    }

    bool SplineGraph::SetTransitionAllowed(SplineGraphNodeId nodeId, SplineGraphEdgeId fromEdge, SplineGraphEdgeId toEdge, bool allowed)
    {
        if (!IsValidNode(nodeId))
            return false;
        SplineGraphNode& node = m_Nodes[nodeId.Index].Data;
        for (SplineGraphTransition& t : node.Transitions)
        {
            if (t.FromEdge == fromEdge && t.ToEdge == toEdge)
            {
                t.Allowed = allowed;
                ++m_RoutingVersion;
                return true;
            }
        }
        node.Transitions.push_back(SplineGraphTransition{ fromEdge, toEdge, 0.0f, allowed });
        ++m_RoutingVersion;
        return true;
    }

    bool SplineGraph::SetTransitionExtraCost(SplineGraphNodeId nodeId, SplineGraphEdgeId fromEdge, SplineGraphEdgeId toEdge, float extraCost)
    {
        if (!IsValidNode(nodeId))
            return false;
        SplineGraphNode& node = m_Nodes[nodeId.Index].Data;
        for (SplineGraphTransition& t : node.Transitions)
        {
            if (t.FromEdge == fromEdge && t.ToEdge == toEdge)
            {
                t.ExtraCost = std::max(extraCost, 0.0f);
                ++m_RoutingVersion;
                return true;
            }
        }
        node.Transitions.push_back(SplineGraphTransition{ fromEdge, toEdge, std::max(extraCost, 0.0f), true });
        ++m_RoutingVersion;
        return true;
    }

    bool SplineGraph::IsTransitionAllowed(SplineGraphNodeId nodeId, SplineGraphEdgeId fromEdge, SplineGraphEdgeId toEdge, float* outExtraCost) const
    {
        const SplineGraphNode* node = GetNode(nodeId);
        if (!node)
            return false;
        for (const SplineGraphTransition& t : node->Transitions)
        {
            if (t.FromEdge == fromEdge && t.ToEdge == toEdge)
            {
                if (outExtraCost)
                    *outExtraCost = t.ExtraCost;
                return t.Allowed;
            }
        }
        return false;
    }

    bool SplineGraph::SetEdgeBlocked(SplineGraphEdgeId edgeId, bool blocked)
    {
        if (!IsValidEdge(edgeId))
            return false;
        m_Edges[edgeId.Index].Data.Blocked = blocked;
        ++m_RoutingVersion;
        return true;
    }

    bool SplineGraph::SetEdgeCostMultiplier(SplineGraphEdgeId edgeId, float costMultiplier)
    {
        if (!IsValidEdge(edgeId))
            return false;
        m_Edges[edgeId.Index].Data.CostMultiplier = std::max(costMultiplier, 1e-4f);
        ++m_RoutingVersion;
        return true;
    }

    bool SplineGraph::SetEdgeDirection(SplineGraphEdgeId edgeId, SplineEdgeDirection direction)
    {
        if (!IsValidEdge(edgeId))
            return false;
        m_Edges[edgeId.Index].Data.Direction = direction;
        ++m_RoutingVersion;
        return true;
    }

    bool SplineGraph::SetEdgeTags(SplineGraphEdgeId edgeId, uint64_t tags)
    {
        if (!IsValidEdge(edgeId))
            return false;
        m_Edges[edgeId.Index].Data.Tags = tags;
        ++m_RoutingVersion;
        return true;
    }

    bool SplineGraph::SetEdgeOwnerEntity(SplineGraphEdgeId edgeId, UUID ownerEntity)
    {
        if (!IsValidEdge(edgeId))
            return false;
        m_Edges[edgeId.Index].Data.OwnerEntity = ownerEntity;
        return true;
    }

    bool SplineGraph::SetNodeOwnerEntity(SplineGraphNodeId nodeId, UUID ownerEntity)
    {
        if (!IsValidNode(nodeId))
            return false;
        m_Nodes[nodeId.Index].Data.OwnerEntity = ownerEntity;
        return true;
    }

    bool SplineGraph::SetAdjacentEdges(SplineGraphEdgeId edgeId, SplineGraphEdgeId leftEdge, SplineGraphEdgeId rightEdge)
    {
        if (!IsValidEdge(edgeId))
            return false;
        m_Edges[edgeId.Index].Data.LeftAdjacentEdge = leftEdge;
        m_Edges[edgeId.Index].Data.RightAdjacentEdge = rightEdge;
        return true;
    }

    bool SplineGraph::CanTraverseEdge(const SplineGraphEdge& edge, bool forward)
    {
        if (edge.Direction == SplineEdgeDirection::Bidirectional)
            return true;
        return forward ? (edge.Direction == SplineEdgeDirection::ForwardOnly)
                       : (edge.Direction == SplineEdgeDirection::ReverseOnly);
    }

    std::optional<SplineGraphNearestNodeHit> SplineGraph::FindNearestNode(const glm::dvec3& queryPos, double maxRadius, uint64_t requiredTags) const
    {
        if (m_LiveNodeCount == 0 || maxRadius < 0.0)
            return std::nullopt;

        glm::dvec3 q = queryPos;
        if (m_Dimension == SplineDimension::PlaneXY) q.z = 0.0;
        else if (m_Dimension == SplineDimension::PlaneXZ) q.y = 0.0;

        int64_t minX, minY, minZ, maxX, maxY, maxZ;
        WorldToCell(q - glm::dvec3(maxRadius), minX, minY, minZ);
        WorldToCell(q + glm::dvec3(maxRadius), maxX, maxY, maxZ);

        double bestSq = maxRadius * maxRadius;
        std::optional<SplineGraphNearestNodeHit> best;

        for (int64_t x = minX; x <= maxX; ++x)
            for (int64_t y = minY; y <= maxY; ++y)
                for (int64_t z = minZ; z <= maxZ; ++z)
                {
                    auto it = m_NodeGrid.find(HashCell(x, y, z));
                    if (it == m_NodeGrid.end())
                        continue;
                    for (uint32_t idx : it->second)
                    {
                        const SplineGraphNode& n = m_Nodes[idx].Data;
                        if ((n.Tags & requiredTags) != requiredTags)
                            continue;
                        const glm::dvec3 diff = n.Position - q;
                        const double sq = glm::dot(diff, diff);
                        if (sq <= bestSq)
                        {
                            bestSq = sq;
                            best = SplineGraphNearestNodeHit{ n.Id, n.Position, std::sqrt(sq) };
                        }
                    }
                }
        return best;
    }

    std::optional<SplineGraphNearestPointHit> SplineGraph::FindNearestPoint(const glm::dvec3& queryPos, double maxRadius, uint64_t requiredEdgeTags) const
    {
        if (m_LiveEdgeCount == 0 || maxRadius < 0.0)
            return std::nullopt;

        glm::dvec3 q = queryPos;
        if (m_Dimension == SplineDimension::PlaneXY) q.z = 0.0;
        else if (m_Dimension == SplineDimension::PlaneXZ) q.y = 0.0;

        int64_t minX, minY, minZ, maxX, maxY, maxZ;
        WorldToCell(q - glm::dvec3(maxRadius), minX, minY, minZ);
        WorldToCell(q + glm::dvec3(maxRadius), maxX, maxY, maxZ);

        double bestSq = maxRadius * maxRadius;
        std::optional<SplineGraphNearestPointHit> best;
        ankerl::unordered_dense::set<uint32_t> visited;

        for (int64_t x = minX; x <= maxX; ++x)
            for (int64_t y = minY; y <= maxY; ++y)
                for (int64_t z = minZ; z <= maxZ; ++z)
                {
                    auto it = m_EdgeGrid.find(HashCell(x, y, z));
                    if (it == m_EdgeGrid.end())
                        continue;
                    for (uint32_t idx : it->second)
                    {
                        if (!visited.insert(idx).second)
                            continue;
                        const SplineGraphEdge& e = m_Edges[idx].Data;
                        if ((e.Tags & requiredEdgeTags) != requiredEdgeTags)
                            continue;
                        const SplineClosestHit hit = e.Curve.FindClosestPoint(q);
                        if (hit.SqDistance <= bestSq)
                        {
                            bestSq = hit.SqDistance;
                            best = SplineGraphNearestPointHit{ e.Id, hit.Distance, hit.Position, std::sqrt(hit.SqDistance) };
                        }
                    }
                }
        return best;
    }

    bool SplineGraph::EdgePassesFilter(const SplineGraphEdge& edge, const SplineGraphQueryFilter& filter, float& outCostMult) const
    {
        if (edge.Blocked && !filter.AllowBlocked)
            return false;
        if ((edge.Tags & filter.RequiredEdgeTags) != filter.RequiredEdgeTags)
            return false;
        if ((edge.Tags & filter.ForbiddenEdgeTags) != 0)
            return false;
        outCostMult = edge.CostMultiplier;
        if (filter.CustomEdgeCost)
        {
            const float custom = filter.CustomEdgeCost(edge);
            if (custom < 0.0f)
                return false;
            outCostMult *= custom;
        }
        return true;
    }

    bool SplineGraph::NodePassesFilter(const SplineGraphNode& node, const SplineGraphQueryFilter& filter) const
    {
        if ((node.Tags & filter.RequiredNodeTags) != filter.RequiredNodeTags)
            return false;
        if ((node.Tags & filter.ForbiddenNodeTags) != 0)
            return false;
        return true;
    }

    SplineGraphRoute SplineGraph::FindPath(SplineGraphEdgeId startEdgeId, bool startForward,
                                     SplineGraphEdgeId goalEdgeId, bool goalForward,
                                     const SplineGraphQueryFilter& filter) const
    {
        SplineGraphRoute route;
        route.RoutingVersion = m_RoutingVersion;

        const SplineGraphEdge* startEdge = GetEdge(startEdgeId);
        const SplineGraphEdge* goalEdge = GetEdge(goalEdgeId);
        if (!startEdge || !goalEdge)
            return route;

        float startCostMult = 1.0f;
        float goalCostMult = 1.0f;
        if (!CanTraverseEdge(*startEdge, startForward) || !EdgePassesFilter(*startEdge, filter, startCostMult))
            return route;
        if (!CanTraverseEdge(*goalEdge, goalForward) || !EdgePassesFilter(*goalEdge, filter, goalCostMult))
            return route;

        if (startEdgeId == goalEdgeId && startForward == goalForward)
        {
            route.Valid = true;
            route.Steps.push_back({ startEdgeId, startForward, startEdge->Length });
            route.TotalLength = startEdge->Length;
            route.TotalCost = startEdge->Length * startCostMult;
            return route;
        }

        // State key = (edgeIndex << 1) | (forward ? 1 : 0)
        auto packState = [](uint32_t edgeIdx, bool fwd) -> uint64_t
        {
            return (static_cast<uint64_t>(edgeIdx) << 1) | (fwd ? 1ull : 0ull);
        };

        const SplineGraphNodeId goalEndNodeId = GetEdgeEndNode(*goalEdge, goalForward);
        const glm::dvec3 goalPos = m_Nodes[goalEndNodeId.Index].Data.Position;
        const uint64_t goalState = packState(goalEdgeId.Index, goalForward);
        const uint64_t startState = packState(startEdgeId.Index, startForward);

        struct OpenEntry
        {
            double   F = 0.0;
            double   G = 0.0;
            uint64_t State = 0;
            bool operator>(const OpenEntry& o) const { return F > o.F; }
        };

        std::priority_queue<OpenEntry, std::vector<OpenEntry>, std::greater<OpenEntry>> open;
        ankerl::unordered_dense::map<uint64_t, double>   gScore;
        ankerl::unordered_dense::map<uint64_t, uint64_t> cameFrom;

        const double startG = startEdge->Length * startCostMult;
        const SplineGraphNodeId startEndId = GetEdgeEndNode(*startEdge, startForward);
        const double startH = glm::length(m_Nodes[startEndId.Index].Data.Position - goalPos);

        gScore[startState] = startG;
        open.push({ startG + startH, startG, startState });

        uint32_t expanded = 0;
        bool found = false;

        while (!open.empty() && expanded < filter.MaxExpandedStates)
        {
            const OpenEntry cur = open.top();
            open.pop();

            auto bestIt = gScore.find(cur.State);
            if (bestIt != gScore.end() && cur.G > bestIt->second + 1e-9)
                continue;

            if (cur.State == goalState)
            {
                found = true;
                break;
            }
            ++expanded;

            const uint32_t curEdgeIdx = static_cast<uint32_t>(cur.State >> 1);
            const bool curForward = (cur.State & 1ull) != 0;
            const SplineGraphEdge& curEdge = m_Edges[curEdgeIdx].Data;
            const SplineGraphNodeId junctionId = GetEdgeEndNode(curEdge, curForward);
            const SplineGraphNode* junction = GetNode(junctionId);
            if (!junction || !NodePassesFilter(*junction, filter))
                continue;

            for (const SplineGraphEdgeId nextId : junction->IncidentEdges)
            {
                float extraTurnCost = 0.0f;
                if (!IsTransitionAllowed(junctionId, curEdge.Id, nextId, &extraTurnCost))
                    continue;
                const SplineGraphEdge* nextEdge = GetEdge(nextId);
                if (!nextEdge)
                    continue;

                const bool nextForward = (nextEdge->NodeA == junctionId);
                if (!CanTraverseEdge(*nextEdge, nextForward))
                    continue;

                float nextCostMult = 1.0f;
                if (!EdgePassesFilter(*nextEdge, filter, nextCostMult))
                    continue;

                const uint64_t nextState = packState(nextId.Index, nextForward);
                const double tentativeG = cur.G + extraTurnCost + nextEdge->Length * nextCostMult;

                auto it = gScore.find(nextState);
                if (it == gScore.end() || tentativeG < it->second)
                {
                    gScore[nextState] = tentativeG;
                    cameFrom[nextState] = cur.State;
                    const SplineGraphNodeId nextEndId = GetEdgeEndNode(*nextEdge, nextForward);
                    const double h = glm::length(m_Nodes[nextEndId.Index].Data.Position - goalPos);
                    open.push({ tentativeG + h, tentativeG, nextState });
                }
            }
        }

        if (!found)
            return route;

        // Reconstruct path from goalState back to startState.
        uint64_t s = goalState;
        while (true)
        {
            const uint32_t edgeIdx = static_cast<uint32_t>(s >> 1);
            const bool fwd = (s & 1ull) != 0;
            const SplineGraphEdge& e = m_Edges[edgeIdx].Data;
            route.Steps.push_back({ e.Id, fwd, e.Length });
            route.TotalLength += e.Length;
            if (s == startState)
                break;
            s = cameFrom[s];
        }
        std::reverse(route.Steps.begin(), route.Steps.end());
        route.TotalCost = gScore[goalState];
        route.Valid = true;
        return route;
    }

    SplineGraphRoute SplineGraph::FindPathBetweenNodes(SplineGraphNodeId startNodeId, SplineGraphNodeId goalNodeId,
                                                 const SplineGraphQueryFilter& filter) const
    {
        SplineGraphRoute best;
        const SplineGraphNode* startNode = GetNode(startNodeId);
        const SplineGraphNode* goalNode = GetNode(goalNodeId);
        if (!startNode || !goalNode || startNodeId == goalNodeId)
            return best;

        for (const SplineGraphEdgeId sEdgeId : startNode->IncidentEdges)
        {
            const SplineGraphEdge* sEdge = GetEdge(sEdgeId);
            if (!sEdge)
                continue;
            const bool sFwd = (sEdge->NodeA == startNodeId);
            for (const SplineGraphEdgeId gEdgeId : goalNode->IncidentEdges)
            {
                const SplineGraphEdge* gEdge = GetEdge(gEdgeId);
                if (!gEdge)
                    continue;
                const bool gFwd = (gEdge->NodeB == goalNodeId);
                SplineGraphRoute candidate = FindPath(sEdgeId, sFwd, gEdgeId, gFwd, filter);
                if (candidate.Valid && (!best.Valid || candidate.TotalCost < best.TotalCost))
                    best = std::move(candidate);
            }
        }
        return best;
    }

    SplineGraphRoute SplineGraph::FindPathBetweenPoints(const glm::dvec3& startPos, const glm::dvec3& goalPos,
                                                  double snapRadius, const SplineGraphQueryFilter& filter) const
    {
        const auto startHit = FindNearestPoint(startPos, snapRadius, filter.RequiredEdgeTags);
        const auto goalHit = FindNearestPoint(goalPos, snapRadius, filter.RequiredEdgeTags);
        if (!startHit || !goalHit)
            return {};

        SplineGraphRoute best;
        for (bool sFwd : { true, false })
        {
            for (bool gFwd : { true, false })
            {
                SplineGraphRoute cand = FindPath(startHit->Edge, sFwd, goalHit->Edge, gFwd, filter);
                if (cand.Valid && (!best.Valid || cand.TotalCost < best.TotalCost))
                    best = std::move(cand);
            }
        }
        return best;
    }

    double SplineGraph::AdvanceCursor(SplineGraphCursor& cursor, double deltaDistance,
                                      const BranchChooser& chooser,
                                      std::vector<SplineGraphTraverseEvent>* outEvents) const
    {
        if (deltaDistance <= 0.0 || !IsValidEdge(cursor.Edge))
            return 0.0;

        double moved = 0.0;
        double remaining = deltaDistance;

        for (int hops = 0; hops < 256 && remaining > 1e-9; ++hops)
        {
            const SplineGraphEdge* edge = GetEdge(cursor.Edge);
            if (!edge)
                break;

            const double distToEnd = cursor.Forward ? std::max(0.0, edge->Length - cursor.Distance)
                                                    : std::max(0.0, cursor.Distance);
            if (remaining < distToEnd)
            {
                cursor.Distance += cursor.Forward ? remaining : -remaining;
                moved += remaining;
                remaining = 0.0;
                break;
            }

            // Reach the end node of this edge.
            cursor.Distance = cursor.Forward ? edge->Length : 0.0;
            moved += distToEnd;
            remaining -= distToEnd;

            const SplineGraphNodeId endNodeId = GetEdgeEndNode(*edge, cursor.Forward);
            const SplineGraphNode* endNode = GetNode(endNodeId);
            SplineGraphEdgeId nextEdgeId;

            if (endNode)
            {
                if (chooser)
                {
                    nextEdgeId = chooser(endNodeId, cursor.Edge);
                    if (nextEdgeId.IsValid() && !IsTransitionAllowed(endNodeId, cursor.Edge, nextEdgeId))
                        nextEdgeId = {};
                }
                else
                {
                    // Auto-continue only when there is a single valid outgoing transition.
                    uint32_t count = 0;
                    for (const SplineGraphEdgeId candId : endNode->IncidentEdges)
                    {
                        if (candId == cursor.Edge || !IsTransitionAllowed(endNodeId, cursor.Edge, candId))
                            continue;
                        const SplineGraphEdge* cand = GetEdge(candId);
                        if (!cand || cand->Blocked)
                            continue;
                        const bool candFwd = (cand->NodeA == endNodeId);
                        if (!CanTraverseEdge(*cand, candFwd))
                            continue;
                        nextEdgeId = candId;
                        ++count;
                    }
                    if (count != 1)
                        nextEdgeId = {};
                }
            }

            const SplineGraphEdge* nextEdge = GetEdge(nextEdgeId);
            if (!nextEdge)
            {
                if (outEvents)
                    outEvents->push_back({ endNodeId, cursor.Edge, {}, true });
                break;
            }

            const bool nextForward = (nextEdge->NodeA == endNodeId);
            if (!CanTraverseEdge(*nextEdge, nextForward))
            {
                if (outEvents)
                    outEvents->push_back({ endNodeId, cursor.Edge, {}, true });
                break;
            }

            if (outEvents)
                outEvents->push_back({ endNodeId, cursor.Edge, nextEdgeId, false });

            cursor.Edge = nextEdgeId;
            cursor.Forward = nextForward;
            cursor.Distance = nextForward ? 0.0 : nextEdge->Length;
        }

        return moved;
    }

    double SplineGraph::AdvanceCursorAlongRoute(SplineGraphCursor& cursor, const SplineGraphRoute& route,
                                                size_t& routeStepIndex, double deltaDistance,
                                                std::vector<SplineGraphTraverseEvent>* outEvents) const
    {
        if (!route.Valid || routeStepIndex >= route.Steps.size())
            return 0.0;

        auto chooser = [&](SplineGraphNodeId, SplineGraphEdgeId) -> SplineGraphEdgeId
        {
            if (routeStepIndex + 1 < route.Steps.size())
            {
                ++routeStepIndex;
                return route.Steps[routeStepIndex].Edge;
            }
            return {};
        };
        return AdvanceCursor(cursor, deltaDistance, chooser, outEvents);
    }

    SplineFrame SplineGraph::EvaluateCursorFrame(const SplineGraphCursor& cursor) const
    {
        const SplineGraphEdge* edge = GetEdge(cursor.Edge);
        if (!edge)
            return {};
        SplineFrame frame = edge->Curve.EvaluateFrame(cursor.Distance);
        if (!cursor.Forward)
        {
            frame.Forward = -frame.Forward;
            frame.Right = -frame.Right;
        }
        return frame;
    }

    // =========================================================================
    // Binary Snapshot Serialization (NOXSG01)
    // =========================================================================

    std::vector<uint8_t> SplineGraph::SerializeBinary() const
    {
        std::vector<uint8_t> buf;
        buf.reserve(64 + m_LiveNodeCount * 64 + m_LiveEdgeCount * 160);
        buf.insert(buf.end(), kBinaryMagic, kBinaryMagic + 8);

        WritePod(buf, m_CellSize);
        WritePod(buf, static_cast<uint8_t>(m_Dimension));
        WritePod(buf, m_DefaultMaxTurnAngleDeg);

        // Compact live nodes & edges with stable serialization indices.
        ankerl::unordered_dense::map<uint32_t, uint32_t> nodeSlotToCompact;
        std::vector<uint32_t> liveNodes;
        liveNodes.reserve(m_LiveNodeCount);
        for (uint32_t i = 0; i < m_Nodes.size(); ++i)
        {
            if (m_Nodes[i].Alive)
            {
                nodeSlotToCompact[i] = static_cast<uint32_t>(liveNodes.size());
                liveNodes.push_back(i);
            }
        }

        ankerl::unordered_dense::map<uint32_t, uint32_t> edgeSlotToCompact;
        std::vector<uint32_t> liveEdges;
        liveEdges.reserve(m_LiveEdgeCount);
        for (uint32_t i = 0; i < m_Edges.size(); ++i)
        {
            if (m_Edges[i].Alive)
            {
                edgeSlotToCompact[i] = static_cast<uint32_t>(liveEdges.size());
                liveEdges.push_back(i);
            }
        }

        WritePod(buf, static_cast<uint32_t>(liveNodes.size()));
        for (uint32_t slotIdx : liveNodes)
        {
            const SplineGraphNode& n = m_Nodes[slotIdx].Data;
            WritePod(buf, n.Position);
            WritePod(buf, n.Axis);
            WritePod(buf, n.Tags);
            WritePod(buf, n.UserFlags);
            const uint64_t owner = static_cast<uint64_t>(n.OwnerEntity);
            WritePod(buf, owner);
        }

        WritePod(buf, static_cast<uint32_t>(liveEdges.size()));
        for (uint32_t slotIdx : liveEdges)
        {
            const SplineGraphEdge& e = m_Edges[slotIdx].Data;
            WritePod(buf, nodeSlotToCompact[e.NodeA.Index]);
            WritePod(buf, nodeSlotToCompact[e.NodeB.Index]);
            WritePod(buf, static_cast<uint8_t>(e.Direction));
            WritePod(buf, e.CostMultiplier);
            WritePod(buf, static_cast<uint8_t>(e.Blocked ? 1 : 0));
            WritePod(buf, e.Tags);
            WritePod(buf, e.UserFlags);
            const uint64_t owner = static_cast<uint64_t>(e.OwnerEntity);
            WritePod(buf, owner);
            const uint32_t leftCompact = IsValidEdge(e.LeftAdjacentEdge) ? edgeSlotToCompact[e.LeftAdjacentEdge.Index] : ~0u;
            const uint32_t rightCompact = IsValidEdge(e.RightAdjacentEdge) ? edgeSlotToCompact[e.RightAdjacentEdge.Index] : ~0u;
            WritePod(buf, leftCompact);
            WritePod(buf, rightCompact);

            WritePod(buf, static_cast<uint8_t>(e.Curve.GetUpMode()));
            const auto& knots = e.Curve.GetKnots();
            WritePod(buf, static_cast<uint32_t>(knots.size()));
            for (const SplineKnot& k : knots)
            {
                WritePod(buf, k.Position);
                WritePod(buf, k.TangentIn);
                WritePod(buf, k.TangentOut);
                WritePod(buf, k.Scale);
                WritePod(buf, k.Roll);
                WritePod(buf, static_cast<uint8_t>(k.Mode));
                WritePod(buf, k.UserFlags);
            }
        }

        // Write explicit node transition tables so custom overrides survive serialization.
        for (uint32_t slotIdx : liveNodes)
        {
            const SplineGraphNode& n = m_Nodes[slotIdx].Data;
            WritePod(buf, static_cast<uint32_t>(n.Transitions.size()));
            for (const SplineGraphTransition& t : n.Transitions)
            {
                WritePod(buf, edgeSlotToCompact[t.FromEdge.Index]);
                WritePod(buf, edgeSlotToCompact[t.ToEdge.Index]);
                WritePod(buf, t.ExtraCost);
                WritePod(buf, static_cast<uint8_t>(t.Allowed ? 1 : 0));
            }
        }

        return buf;
    }

    bool SplineGraph::DeserializeBinary(const uint8_t* data, size_t size)
    {
        if (!data || size < 8 || std::memcmp(data, kBinaryMagic, 8) != 0)
            return false;

        Clear();
        size_t cursor = 8;

        double cellSize = 1000.0;
        uint8_t dimByte = 0;
        float maxTurn = 95.0f;
        if (!ReadPod(data, size, cursor, cellSize) ||
            !ReadPod(data, size, cursor, dimByte) ||
            !ReadPod(data, size, cursor, maxTurn))
            return false;

        m_CellSize = std::max(cellSize, 1.0);
        m_Dimension = static_cast<SplineDimension>(dimByte);
        m_DefaultMaxTurnAngleDeg = maxTurn;

        uint32_t nodeCount = 0;
        if (!ReadPod(data, size, cursor, nodeCount))
            return false;

        std::vector<SplineGraphNodeId> nodeIds;
        nodeIds.reserve(nodeCount);
        for (uint32_t i = 0; i < nodeCount; ++i)
        {
            glm::dvec3 pos{};
            glm::vec3 axis{};
            uint64_t tags = 0;
            uint32_t flags = 0;
            uint64_t owner = 0;
            if (!ReadPod(data, size, cursor, pos) ||
                !ReadPod(data, size, cursor, axis) ||
                !ReadPod(data, size, cursor, tags) ||
                !ReadPod(data, size, cursor, flags) ||
                !ReadPod(data, size, cursor, owner))
                return false;
            nodeIds.push_back(AddNode(pos, axis, tags, UUID(owner), flags));
        }

        uint32_t edgeCount = 0;
        if (!ReadPod(data, size, cursor, edgeCount))
            return false;

        std::vector<SplineGraphEdgeId> edgeIds;
        edgeIds.reserve(edgeCount);
        std::vector<std::pair<uint32_t, uint32_t>> adjPairs;
        adjPairs.reserve(edgeCount);

        for (uint32_t i = 0; i < edgeCount; ++i)
        {
            uint32_t idxA = 0, idxB = 0;
            uint8_t dirByte = 0, blockedByte = 0, upByte = 0;
            float costMult = 1.0f;
            uint64_t tags = 0, owner = 0;
            uint32_t flags = 0, leftAdj = ~0u, rightAdj = ~0u, knotCount = 0;
            if (!ReadPod(data, size, cursor, idxA) || !ReadPod(data, size, cursor, idxB) ||
                !ReadPod(data, size, cursor, dirByte) || !ReadPod(data, size, cursor, costMult) ||
                !ReadPod(data, size, cursor, blockedByte) || !ReadPod(data, size, cursor, tags) ||
                !ReadPod(data, size, cursor, flags) || !ReadPod(data, size, cursor, owner) ||
                !ReadPod(data, size, cursor, leftAdj) || !ReadPod(data, size, cursor, rightAdj) ||
                !ReadPod(data, size, cursor, upByte) || !ReadPod(data, size, cursor, knotCount))
                return false;
            if (idxA >= nodeCount || idxB >= nodeCount)
                return false;

            SplineCurve curve;
            curve.SetDimension(m_Dimension);
            curve.SetUpMode(static_cast<SplineUpMode>(upByte));
            curve.Reserve(knotCount);
            for (uint32_t k = 0; k < knotCount; ++k)
            {
                SplineKnot knot;
                uint8_t modeByte = 0;
                if (!ReadPod(data, size, cursor, knot.Position) ||
                    !ReadPod(data, size, cursor, knot.TangentIn) ||
                    !ReadPod(data, size, cursor, knot.TangentOut) ||
                    !ReadPod(data, size, cursor, knot.Scale) ||
                    !ReadPod(data, size, cursor, knot.Roll) ||
                    !ReadPod(data, size, cursor, modeByte) ||
                    !ReadPod(data, size, cursor, knot.UserFlags))
                    return false;
                knot.Mode = static_cast<SplineKnotMode>(modeByte);
                curve.AddKnot(knot);
            }

            const SplineGraphEdgeId eid = ConnectNodes(nodeIds[idxA], nodeIds[idxB], std::move(curve),
                                                 static_cast<SplineEdgeDirection>(dirByte), tags, costMult, UUID(owner), flags);
            if (blockedByte != 0)
                SetEdgeBlocked(eid, true);
            edgeIds.push_back(eid);
            adjPairs.emplace_back(leftAdj, rightAdj);
        }

        for (uint32_t i = 0; i < edgeCount; ++i)
        {
            const SplineGraphEdgeId left = adjPairs[i].first < edgeCount ? edgeIds[adjPairs[i].first] : SplineGraphEdgeId{};
            const SplineGraphEdgeId right = adjPairs[i].second < edgeCount ? edgeIds[adjPairs[i].second] : SplineGraphEdgeId{};
            if (left.IsValid() || right.IsValid())
                SetAdjacentEdges(edgeIds[i], left, right);
        }

        for (uint32_t i = 0; i < nodeCount; ++i)
        {
            uint32_t tCount = 0;
            if (!ReadPod(data, size, cursor, tCount))
                return false;
            m_Nodes[nodeIds[i].Index].Data.Transitions.clear();
            for (uint32_t t = 0; t < tCount; ++t)
            {
                uint32_t fromIdx = 0, toIdx = 0;
                float extraCost = 0.0f;
                uint8_t allowedByte = 0;
                if (!ReadPod(data, size, cursor, fromIdx) || !ReadPod(data, size, cursor, toIdx) ||
                    !ReadPod(data, size, cursor, extraCost) || !ReadPod(data, size, cursor, allowedByte))
                    return false;
                if (fromIdx >= edgeCount || toIdx >= edgeCount)
                    return false;
                SetTransitionAllowed(nodeIds[i], edgeIds[fromIdx], edgeIds[toIdx], allowedByte != 0);
                SetTransitionExtraCost(nodeIds[i], edgeIds[fromIdx], edgeIds[toIdx], extraCost);
            }
        }

        return true;
    }
}
