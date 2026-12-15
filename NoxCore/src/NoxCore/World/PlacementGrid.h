#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "NoxCore/Data/GameplayTag.h"

namespace Nox
{
    enum class GridPlane : uint8_t
    {
        PlaneXZ = 0, // 3D top-down ground plane (X, Z cells; Y = 0)
        PlaneXY = 1, // 2D side/top plane (X, Y cells; Z = 0)
        Space3D = 2  // Full 3D voxel/modular grid (X, Y, Z cells)
    };

    struct PlacementCellEntry
    {
        uint64_t OccupantId = 0;
        uint32_t LayerMask = 0;
    };

    struct PlacementFootprint
    {
        glm::ivec3 Size{ 1, 1, 1 };
        int32_t YawQuarterTurns = 0; // 0, 1, 2, 3 (90-degree increments around grid up axis)
        // Optional per-cell mask (size = Size.x * Size.y * Size.z in x + y*sx + z*sx*sy order). Empty = solid box.
        std::vector<uint8_t> CellMask;

        std::vector<glm::ivec3> GetLocalOffsets(GridPlane plane) const;
    };

    // Component-owned sparse chunked 2D/3D placement occupancy grid in local space (GS3).
    // Supports multiple independent grids (e.g. static world grid + moving/rotating platforms or ships).
    class PlacementGrid
    {
    public:
        static constexpr int32_t kChunkSize = 16;

        PlacementGrid(double cellSize = 100.0, GridPlane plane = GridPlane::PlaneXZ)
            : m_CellSize(cellSize > 1e-6 ? cellSize : 100.0), m_Plane(plane) {}

        void SetCellSize(double cellSize) { m_CellSize = cellSize > 1e-6 ? cellSize : 100.0; }
        double GetCellSize() const { return m_CellSize; }

        void SetPlane(GridPlane plane) { m_Plane = plane; }
        GridPlane GetPlane() const { return m_Plane; }

        // Local-to-world transform of the grid owner (identity for a world-origin grid).
        void SetWorldTransform(const glm::dmat4& localToWorld);
        const glm::dmat4& GetWorldTransform() const { return m_LocalToWorld; }

        glm::ivec3 WorldToCell(const glm::dvec3& worldPos) const;
        glm::dvec3 CellToWorldCenter(const glm::ivec3& cell) const;

        bool CanPlace(const glm::ivec3& originCell, const PlacementFootprint& footprint, uint32_t layerMask) const;
        bool Occupy(const glm::ivec3& originCell, const PlacementFootprint& footprint, uint32_t layerMask, uint64_t occupantId);
        void Vacate(const glm::ivec3& originCell, const PlacementFootprint& footprint, uint32_t layerMask, uint64_t occupantId = 0);
        void VacateOccupant(uint64_t occupantId);

        // Returns the first occupant matching any bit in layerMask at `cell`, or {0, 0} if empty.
        PlacementCellEntry QueryCell(const glm::ivec3& cell, uint32_t layerMask = 0xFFFFFFFFu) const;
        uint32_t GetCellLayerMask(const glm::ivec3& cell) const;

        size_t GetChunkCount() const { return m_Chunks.size(); }
        void Clear() { m_Chunks.clear(); }

        // Bulk drag-placement helpers (line & rectangle cell generators).
        static std::vector<glm::ivec3> GenerateLineCells(const glm::ivec3& start, const glm::ivec3& end, GridPlane plane = GridPlane::PlaneXZ);
        static std::vector<glm::ivec3> GenerateRectCells(const glm::ivec3& a, const glm::ivec3& b, GridPlane plane = GridPlane::PlaneXZ);

    private:
        struct ChunkKey
        {
            int32_t X = 0, Y = 0, Z = 0;
            bool operator==(const ChunkKey&) const = default;
        };
        struct ChunkKeyHash
        {
            size_t operator()(const ChunkKey& k) const noexcept
            {
                size_t h = static_cast<size_t>(k.X) * 73856093u;
                h ^= static_cast<size_t>(k.Y) * 19349663u;
                h ^= static_cast<size_t>(k.Z) * 83492791u;
                return h;
            }
        };

        struct CellBucket
        {
            std::vector<PlacementCellEntry> Entries;
        };

        struct Chunk
        {
            // Sparse map within the 16x16x16 chunk (local index 0..4095) so empty cells use zero memory.
            std::unordered_map<uint16_t, CellBucket> Cells;
        };

        glm::ivec3 NormalizeCell(const glm::ivec3& cell) const;
        static void SplitCell(const glm::ivec3& cell, ChunkKey& outChunk, uint16_t& outLocalIdx);

        double m_CellSize = 100.0;
        GridPlane m_Plane = GridPlane::PlaneXZ;
        glm::dmat4 m_LocalToWorld{ 1.0 };
        glm::dmat4 m_WorldToLocal{ 1.0 };
        std::unordered_map<ChunkKey, Chunk, ChunkKeyHash> m_Chunks;
    };

    // ------------------------------------------------------------------ Typed Snap Sockets (GS3)

    enum class SocketDirection : uint8_t
    {
        Bidirectional = 0,
        In = 1,
        Out = 2
    };

    struct SocketDef
    {
        std::string Name;
        glm::dvec3 LocalPosition{ 0.0 };
        glm::dquat LocalRotation{ 1.0, 0.0, 0.0, 0.0 };
        GameplayTag SocketType;
        GameplayTag AcceptsTag;
        SocketDirection Direction = SocketDirection::Bidirectional;
    };

    struct WorldSocket
    {
        uint64_t OwnerId = 0;
        uint32_t SocketIndex = 0;
        glm::dvec3 WorldPosition{ 0.0 };
        glm::dquat WorldRotation{ 1.0, 0.0, 0.0, 0.0 };
        GameplayTag SocketType;
        GameplayTag AcceptsTag;
        SocketDirection Direction = SocketDirection::Bidirectional;
    };

    struct SnapResult
    {
        bool Found = false;
        uint32_t MovingSocketIndex = 0;
        uint64_t TargetOwnerId = 0;
        uint32_t TargetSocketIndex = 0;
        glm::dvec3 AlignedWorldPosition{ 0.0 };
        glm::dquat AlignedWorldRotation{ 1.0, 0.0, 0.0, 0.0 };
        double Distance = 0.0;
    };

    // Checks compatibility between two sockets (direction + GameplayTag hierarchy).
    bool AreSocketsCompatible(const SocketDef& moving, const WorldSocket& target,
                              const GameplayTagTable& tags = GameplayTagTable::Global());

    // Finds the closest compatible snap between a moving object's local sockets and candidate world sockets,
    // returning the aligned world transform for the moving object's origin.
    SnapResult FindBestSnap(const glm::dvec3& queryWorldPos,
                            const glm::dquat& preferredRotation,
                            const std::vector<SocketDef>& movingSockets,
                            const std::vector<WorldSocket>& candidateWorldSockets,
                            double maxSnapRadius,
                            const GameplayTagTable& tags = GameplayTagTable::Global());
}
