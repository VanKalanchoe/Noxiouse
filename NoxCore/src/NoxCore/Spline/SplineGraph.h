#pragma once

#include "SplineCurve.h"
#include "NoxCore/Core/UUID.h"

#include <ankerl/unordered_dense.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Nox
{
    struct SplineGraphNodeId
    {
        uint32_t Index = ~0u;
        uint32_t Generation = 0;

        bool IsValid() const { return Index != ~0u; }
        bool operator==(const SplineGraphNodeId& o) const = default;
        bool operator!=(const SplineGraphNodeId& o) const = default;
    };

    struct SplineGraphEdgeId
    {
        uint32_t Index = ~0u;
        uint32_t Generation = 0;

        bool IsValid() const { return Index != ~0u; }
        bool operator==(const SplineGraphEdgeId& o) const = default;
        bool operator!=(const SplineGraphEdgeId& o) const = default;
    };

    enum class SplineEdgeDirection : uint8_t
    {
        Bidirectional = 0, // Traversable NodeA -> NodeB and NodeB -> NodeA
        ForwardOnly   = 1, // Traversable NodeA -> NodeB only
        ReverseOnly   = 2  // Traversable NodeB -> NodeA only
    };

    struct SplineGraphTransition
    {
        SplineGraphEdgeId FromEdge;
        SplineGraphEdgeId ToEdge;
        float             ExtraCost = 0.0f;
        bool              Allowed = true;
    };

    struct SplineGraphNode
    {
        SplineGraphNodeId                  Id;
        glm::dvec3                         Position{ 0.0 };
        glm::vec3                          Axis{ 0.0f, 0.0f, 1.0f }; // Optional canonical junction tangent
        uint64_t                           Tags = 0;
        uint32_t                           UserFlags = 0;
        UUID                               OwnerEntity = 0; // Optional ECS entity link (0 = pure graph node)
        std::vector<SplineGraphEdgeId>     IncidentEdges;
        std::vector<SplineGraphTransition> Transitions;
    };

    struct SplineGraphEdge
    {
        SplineGraphEdgeId   Id;
        SplineGraphNodeId   NodeA;
        SplineGraphNodeId   NodeB;
        SplineEdgeDirection Direction = SplineEdgeDirection::Bidirectional;
        SplineCurve         Curve;
        double              Length = 0.0;
        float               CostMultiplier = 1.0f;
        bool                Blocked = false;
        uint64_t            Tags = 0;
        uint32_t            UserFlags = 0;
        UUID                OwnerEntity = 0;      // Optional visual/collider ECS entity
        SplineGraphEdgeId   LeftAdjacentEdge{};   // Optional lateral neighbor (multi-lane roads / parallel tracks)
        SplineGraphEdgeId   RightAdjacentEdge{};  // Optional lateral neighbor
    };

    struct SplineGraphSplitResult
    {
        bool              Success = false;
        SplineGraphNodeId NewNode;
        SplineGraphEdgeId FirstEdge;
        SplineGraphEdgeId SecondEdge;
    };

    struct SplineGraphNearestNodeHit
    {
        SplineGraphNodeId Node;
        glm::dvec3        Position{ 0.0 };
        double            Distance = 0.0;
    };

    struct SplineGraphNearestPointHit
    {
        SplineGraphEdgeId Edge;
        double            DistanceAlongEdge = 0.0;
        glm::dvec3        Position{ 0.0 };
        double            DistanceToQuery = 0.0;
    };

    struct SplineGraphQueryFilter
    {
        uint64_t RequiredEdgeTags = 0;
        uint64_t ForbiddenEdgeTags = 0;
        uint64_t RequiredNodeTags = 0;
        uint64_t ForbiddenNodeTags = 0;
        bool     AllowBlocked = false;
        uint32_t MaxExpandedStates = 65536;
        // Optional per-edge dynamic cost multiplier override (return < 0 to treat edge as impassable).
        std::function<float(const SplineGraphEdge&)> CustomEdgeCost;
    };

    struct SplineGraphRouteStep
    {
        SplineGraphEdgeId Edge;
        bool              Forward = true; // true = NodeA -> NodeB, false = NodeB -> NodeA
        double            Length = 0.0;
    };

    struct SplineGraphRoute
    {
        bool                              Valid = false;
        std::vector<SplineGraphRouteStep> Steps;
        double                            TotalCost = 0.0;
        double                            TotalLength = 0.0;
        uint64_t                          RoutingVersion = 0;
    };

    // Continuous traversal position along a SplineGraph edge.
    struct SplineGraphCursor
    {
        SplineGraphEdgeId Edge;
        double            Distance = 0.0; // Always in [0, Edge.Length] measured from NodeA toward NodeB
        bool              Forward = true; // Travel direction: true increases Distance toward NodeB, false decreases toward NodeA
    };

    struct SplineGraphTraverseEvent
    {
        SplineGraphNodeId CrossedNode;
        SplineGraphEdgeId FromEdge;
        SplineGraphEdgeId ToEdge;
        bool              ReachedDeadEnd = false;
    };

    struct SplineGraphEdgeSplitEvent
    {
        SplineGraphEdgeId OldEdge;
        double            SplitDistance = 0.0;
        SplineGraphNodeId NewNode;
        SplineGraphEdgeId FirstEdge;
        SplineGraphEdgeId SecondEdge;
    };

    // Optional observer hooks so ECS visuals, colliders, NavSplineBridge, or gameplay systems react to topology mutations.
    struct SplineGraphCallbacks
    {
        std::function<void(SplineGraphNodeId)>                OnNodeAdded;
        std::function<void(SplineGraphNodeId)>                OnNodeRemoved;
        std::function<void(SplineGraphEdgeId)>                OnEdgeAdded;
        std::function<void(SplineGraphEdgeId)>                OnEdgeRemoved;
        std::function<void(const SplineGraphEdgeSplitEvent&)> OnEdgeSplit;
    };

    // Policy-free interval occupancy and junction lock primitive (usable for spacing/headway queries,
    // intersections, block signals, narrow corridors, etc.).
    class SplineGraphOccupancy
    {
    public:
        struct Interval
        {
            double   Start = 0.0; // Measured from NodeA
            double   End = 0.0;
            uint64_t OwnerId = 0;
        };

        struct OccupantHit
        {
            double            GapDistance = 0.0; // Free distance ahead before hitting the occupant
            uint64_t          OwnerId = 0;
            SplineGraphEdgeId Edge;
        };

        void Clear();
        void ClearEdge(SplineGraphEdgeId edge);
        void AddInterval(SplineGraphEdgeId edge, double startDist, double endDist, uint64_t ownerId);
        void RemoveOwner(uint64_t ownerId);
        void RemoveOwnerOnEdge(SplineGraphEdgeId edge, uint64_t ownerId);

        const std::vector<Interval>* GetEdgeIntervals(SplineGraphEdgeId edge) const;

        // Scans forward along `cursor` (and optionally into unambiguous single-outgoing continuation edges)
        // up to `maxLookahead` world units, returning the closest interval not owned by `ignoreOwnerId`.
        std::optional<OccupantHit> DistanceToNextOccupant(const class SplineGraph& graph,
                                                          const SplineGraphCursor& cursor,
                                                          double maxLookahead,
                                                          uint64_t ignoreOwnerId = 0,
                                                          bool followSingleContinuation = true) const;

        // Exclusive junction locks.
        bool     TryReserveNode(SplineGraphNodeId node, uint64_t ownerId);
        void     ReleaseNode(SplineGraphNodeId node, uint64_t ownerId);
        uint64_t GetNodeReservation(SplineGraphNodeId node) const;

    private:
        static uint64_t PackHandle(uint32_t index, uint32_t gen)
        {
            return (static_cast<uint64_t>(gen) << 32) | static_cast<uint64_t>(index);
        }

        ankerl::unordered_dense::map<uint64_t, std::vector<Interval>> m_EdgeIntervals;
        ankerl::unordered_dense::map<uint64_t, uint64_t>              m_NodeLocks;
    };

    // Runtime-mutable directed/bidirectional weighted spatial multigraph whose edges are SplineCurves.
    // Flat generational SlotMap storage + loose spatial hash grid for fast snapping, splitting, and edge-state A*.
    class SplineGraph
    {
    public:
        explicit SplineGraph(double spatialCellSize = 1000.0); // Default 10 m when WorldUnitsPerMeter = 100

        void Clear();
        void SetDimension(SplineDimension dim) { m_Dimension = dim; }
        SplineDimension GetDimension() const { return m_Dimension; }

        void SetDefaultMaxTurnAngleDegrees(float degrees) { m_DefaultMaxTurnAngleDeg = degrees; }
        float GetDefaultMaxTurnAngleDegrees() const { return m_DefaultMaxTurnAngleDeg; }

        void SetCallbacks(SplineGraphCallbacks callbacks) { m_Callbacks = std::move(callbacks); }

        uint64_t GetTopologyVersion() const { return m_TopologyVersion; }
        uint64_t GetRoutingVersion() const { return m_RoutingVersion; }

        // Node & Edge lookup
        bool IsValidNode(SplineGraphNodeId id) const;
        bool IsValidEdge(SplineGraphEdgeId id) const;
        const SplineGraphNode* GetNode(SplineGraphNodeId id) const;
        const SplineGraphEdge* GetEdge(SplineGraphEdgeId id) const;

        uint32_t GetLiveNodeCount() const { return m_LiveNodeCount; }
        uint32_t GetLiveEdgeCount() const { return m_LiveEdgeCount; }

        void ForEachNode(const std::function<void(const SplineGraphNode&)>& fn) const;
        void ForEachEdge(const std::function<void(const SplineGraphEdge&)>& fn) const;

        // Topology mutations
        SplineGraphNodeId AddNode(const glm::dvec3& position,
                                  const glm::vec3& axis = glm::vec3(0.0f, 0.0f, 1.0f),
                                  uint64_t tags = 0,
                                  UUID ownerEntity = 0,
                                  uint32_t userFlags = 0);

        bool RemoveNode(SplineGraphNodeId id, bool removeIncidentEdges = true);
        bool MoveNode(SplineGraphNodeId id, const glm::dvec3& newPosition);

        SplineGraphEdgeId ConnectNodes(SplineGraphNodeId nodeA,
                                       SplineGraphNodeId nodeB,
                                       SplineCurve curve,
                                       SplineEdgeDirection direction = SplineEdgeDirection::Bidirectional,
                                       uint64_t tags = 0,
                                       float costMultiplier = 1.0f,
                                       UUID ownerEntity = 0,
                                       uint32_t userFlags = 0);

        bool RemoveEdge(SplineGraphEdgeId id, bool pruneOrphanNodes = false);

        // Exact de Casteljau mid-edge split: inserts a new junction node at `distanceFromNodeA` and rewires the two sub-edges.
        SplineGraphSplitResult SplitEdge(SplineGraphEdgeId edgeId, double distanceFromNodeA);

        // Collapses a degree-2 pass-through node into a single continuous spline edge (if directions & tags match).
        SplineGraphEdgeId MergePassThroughNode(SplineGraphNodeId nodeId);

        // Node transition rules (auto-populated by tangent angle on Connect/Split, overridable per pair)
        void RebuildNodeTransitions(SplineGraphNodeId nodeId, float maxTurnAngleDegrees = -1.0f);
        bool SetTransitionAllowed(SplineGraphNodeId nodeId, SplineGraphEdgeId fromEdge, SplineGraphEdgeId toEdge, bool allowed);
        bool SetTransitionExtraCost(SplineGraphNodeId nodeId, SplineGraphEdgeId fromEdge, SplineGraphEdgeId toEdge, float extraCost);
        bool IsTransitionAllowed(SplineGraphNodeId nodeId, SplineGraphEdgeId fromEdge, SplineGraphEdgeId toEdge, float* outExtraCost = nullptr) const;

        // O(1) dynamic routing annotations (bump RoutingVersion without touching topology)
        bool SetEdgeBlocked(SplineGraphEdgeId edgeId, bool blocked);
        bool SetEdgeCostMultiplier(SplineGraphEdgeId edgeId, float costMultiplier);
        bool SetEdgeDirection(SplineGraphEdgeId edgeId, SplineEdgeDirection direction);
        bool SetEdgeTags(SplineGraphEdgeId edgeId, uint64_t tags);
        bool SetEdgeOwnerEntity(SplineGraphEdgeId edgeId, UUID ownerEntity);
        bool SetNodeOwnerEntity(SplineGraphNodeId nodeId, UUID ownerEntity);
        bool SetAdjacentEdges(SplineGraphEdgeId edgeId, SplineGraphEdgeId leftEdge, SplineGraphEdgeId rightEdge);

        // Direction helpers
        static bool CanTraverseEdge(const SplineGraphEdge& edge, bool forward);
        static SplineGraphNodeId GetEdgeEndNode(const SplineGraphEdge& edge, bool forward) { return forward ? edge.NodeB : edge.NodeA; }
        static SplineGraphNodeId GetEdgeStartNode(const SplineGraphEdge& edge, bool forward) { return forward ? edge.NodeA : edge.NodeB; }
        glm::vec3 GetEdgeEndTangent(const SplineGraphEdge& edge, bool enteringNodeB) const;

        // Spatial queries (accelerated by double-precision spatial hash)
        std::optional<SplineGraphNearestNodeHit>  FindNearestNode(const glm::dvec3& queryPos, double maxRadius, uint64_t requiredTags = 0) const;
        std::optional<SplineGraphNearestPointHit> FindNearestPoint(const glm::dvec3& queryPos, double maxRadius, uint64_t requiredEdgeTags = 0) const;

        // Edge-State A* Pathfinding (respects SplineEdgeDirection, Node Transitions, Turn Costs, Blocked flags, and Tag Filters)
        SplineGraphRoute FindPath(SplineGraphEdgeId startEdge, bool startForward,
                                  SplineGraphEdgeId goalEdge, bool goalForward,
                                  const SplineGraphQueryFilter& filter = {}) const;

        SplineGraphRoute FindPathBetweenNodes(SplineGraphNodeId startNode, SplineGraphNodeId goalNode,
                                              const SplineGraphQueryFilter& filter = {}) const;

        SplineGraphRoute FindPathBetweenPoints(const glm::dvec3& startPos, const glm::dvec3& goalPos,
                                               double snapRadius, const SplineGraphQueryFilter& filter = {}) const;

        // Continuous multi-edge cursor stepping
        using BranchChooser = std::function<SplineGraphEdgeId(SplineGraphNodeId node, SplineGraphEdgeId incomingEdge)>;

        // Advances `cursor` by `deltaDistance` (>= 0), crossing junctions via `chooser` (if null, picks the sole valid outgoing edge).
        // Returns total distance actually moved (may be less than `deltaDistance` if a dead end is hit).
        double AdvanceCursor(SplineGraphCursor& cursor,
                             double deltaDistance,
                             const BranchChooser& chooser = {},
                             std::vector<SplineGraphTraverseEvent>* outEvents = nullptr) const;

        // Advances `cursor` along a precomputed `SplineGraphRoute`, updating `routeStepIndex`.
        double AdvanceCursorAlongRoute(SplineGraphCursor& cursor,
                                       const SplineGraphRoute& route,
                                       size_t& routeStepIndex,
                                       double deltaDistance,
                                       std::vector<SplineGraphTraverseEvent>* outEvents = nullptr) const;

        // Evaluates world frame at `cursor` (Forward flipped when cursor.Forward == false).
        SplineFrame EvaluateCursorFrame(const SplineGraphCursor& cursor) const;

        // Binary snapshot serialization (NOXSG01) for savegames & multiplayer join sync
        std::vector<uint8_t> SerializeBinary() const;
        bool DeserializeBinary(const uint8_t* data, size_t size);

    private:
        struct NodeSlot
        {
            SplineGraphNode Data;
            uint32_t        Generation = 1;
            bool            Alive = false;
        };

        struct EdgeSlot
        {
            SplineGraphEdge Data;
            uint32_t        Generation = 1;
            bool            Alive = false;
            int64_t         CellMinX = 0, CellMinY = 0, CellMinZ = 0;
            int64_t         CellMaxX = 0, CellMaxY = 0, CellMaxZ = 0;
        };

        uint64_t HashCell(int64_t cx, int64_t cy, int64_t cz) const;
        void     WorldToCell(const glm::dvec3& pos, int64_t& cx, int64_t& cy, int64_t& cz) const;
        void     IndexNode(uint32_t index);
        void     UnindexNode(uint32_t index);
        void     IndexEdge(uint32_t index);
        void     UnindexEdge(uint32_t index);
        bool     EdgePassesFilter(const SplineGraphEdge& edge, const SplineGraphQueryFilter& filter, float& outCostMult) const;
        bool     NodePassesFilter(const SplineGraphNode& node, const SplineGraphQueryFilter& filter) const;

        double m_CellSize = 1000.0;
        SplineDimension m_Dimension = SplineDimension::Space3D;
        float  m_DefaultMaxTurnAngleDeg = 95.0f; // Allows 90-degree road turns while forbidding acute Y-switch hairpins

        std::vector<NodeSlot> m_Nodes;
        std::vector<uint32_t> m_FreeNodes;
        uint32_t              m_LiveNodeCount = 0;

        std::vector<EdgeSlot> m_Edges;
        std::vector<uint32_t> m_FreeEdges;
        uint32_t              m_LiveEdgeCount = 0;

        ankerl::unordered_dense::map<uint64_t, std::vector<uint32_t>> m_NodeGrid;
        ankerl::unordered_dense::map<uint64_t, std::vector<uint32_t>> m_EdgeGrid;

        uint64_t m_TopologyVersion = 1;
        uint64_t m_RoutingVersion = 1;
        SplineGraphCallbacks m_Callbacks;
    };
}

namespace std
{
    template<>
    struct hash<Nox::SplineGraphNodeId>
    {
        size_t operator()(const Nox::SplineGraphNodeId& id) const noexcept
        {
            return hash<uint64_t>{}((static_cast<uint64_t>(id.Generation) << 32) | id.Index);
        }
    };

    template<>
    struct hash<Nox::SplineGraphEdgeId>
    {
        size_t operator()(const Nox::SplineGraphEdgeId& id) const noexcept
        {
            return hash<uint64_t>{}((static_cast<uint64_t>(id.Generation) << 32) | id.Index);
        }
    };
}
