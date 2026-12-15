#include "PlacementGrid.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Nox
{
    namespace
    {
        int32_t FloorDiv(int32_t a, int32_t b)
        {
            const int32_t q = a / b;
            const int32_t r = a % b;
            return (r != 0 && ((r < 0) != (b < 0))) ? (q - 1) : q;
        }

        int32_t FloorMod(int32_t a, int32_t b)
        {
            const int32_t r = a % b;
            return r < 0 ? (r + b) : r;
        }
    }

    std::vector<glm::ivec3> PlacementFootprint::GetLocalOffsets(GridPlane plane) const
    {
        std::vector<glm::ivec3> result;
        const int32_t sx = std::max(Size.x, 1);
        const int32_t sy = (plane == GridPlane::PlaneXZ) ? 1 : std::max(Size.y, 1);
        const int32_t sz = (plane == GridPlane::PlaneXY) ? 1 : std::max(Size.z, 1);
        const int32_t turns = ((YawQuarterTurns % 4) + 4) % 4;
        const bool hasMask = CellMask.size() == static_cast<size_t>(sx * sy * sz);

        for (int32_t z = 0; z < sz; ++z)
        {
            for (int32_t y = 0; y < sy; ++y)
            {
                for (int32_t x = 0; x < sx; ++x)
                {
                    if (hasMask)
                    {
                        const size_t idx = static_cast<size_t>(x + y * sx + z * sx * sy);
                        if (CellMask[idx] == 0)
                            continue;
                    }

                    int32_t rx = x, ry = y, rz = z;
                    if (plane == GridPlane::PlaneXY)
                    {
                        switch (turns)
                        {
                        case 1: rx = -y; ry = x; break;
                        case 2: rx = -x; ry = -y; break;
                        case 3: rx = y;  ry = -x; break;
                        default: break;
                        }
                    }
                    else
                    {
                        // Rotate around Y (up) axis for PlaneXZ and Space3D
                        switch (turns)
                        {
                        case 1: rx = -z; rz = x; break;
                        case 2: rx = -x; rz = -z; break;
                        case 3: rx = z;  rz = -x; break;
                        default: break;
                        }
                    }
                    result.emplace_back(rx, ry, rz);
                }
            }
        }
        return result;
    }

    void PlacementGrid::SetWorldTransform(const glm::dmat4& localToWorld)
    {
        m_LocalToWorld = localToWorld;
        m_WorldToLocal = glm::inverse(localToWorld);
    }

    glm::ivec3 PlacementGrid::NormalizeCell(const glm::ivec3& cell) const
    {
        if (m_Plane == GridPlane::PlaneXZ)
            return { cell.x, 0, cell.z };
        if (m_Plane == GridPlane::PlaneXY)
            return { cell.x, cell.y, 0 };
        return cell;
    }

    void PlacementGrid::SplitCell(const glm::ivec3& cell, ChunkKey& outChunk, uint16_t& outLocalIdx)
    {
        outChunk.X = FloorDiv(cell.x, kChunkSize);
        outChunk.Y = FloorDiv(cell.y, kChunkSize);
        outChunk.Z = FloorDiv(cell.z, kChunkSize);
        const int32_t lx = FloorMod(cell.x, kChunkSize);
        const int32_t ly = FloorMod(cell.y, kChunkSize);
        const int32_t lz = FloorMod(cell.z, kChunkSize);
        outLocalIdx = static_cast<uint16_t>(lx + ly * kChunkSize + lz * kChunkSize * kChunkSize);
    }

    glm::ivec3 PlacementGrid::WorldToCell(const glm::dvec3& worldPos) const
    {
        const glm::dvec3 local = glm::dvec3(m_WorldToLocal * glm::dvec4(worldPos, 1.0));
        const glm::ivec3 raw(
            static_cast<int32_t>(std::floor(local.x / m_CellSize)),
            static_cast<int32_t>(std::floor(local.y / m_CellSize)),
            static_cast<int32_t>(std::floor(local.z / m_CellSize)));
        return NormalizeCell(raw);
    }

    glm::dvec3 PlacementGrid::CellToWorldCenter(const glm::ivec3& cell) const
    {
        const glm::ivec3 c = NormalizeCell(cell);
        glm::dvec3 local(
            (static_cast<double>(c.x) + 0.5) * m_CellSize,
            (m_Plane == GridPlane::PlaneXZ) ? 0.0 : (static_cast<double>(c.y) + 0.5) * m_CellSize,
            (m_Plane == GridPlane::PlaneXY) ? 0.0 : (static_cast<double>(c.z) + 0.5) * m_CellSize);
        return glm::dvec3(m_LocalToWorld * glm::dvec4(local, 1.0));
    }

    uint32_t PlacementGrid::GetCellLayerMask(const glm::ivec3& cell) const
    {
        ChunkKey ck;
        uint16_t localIdx = 0;
        SplitCell(NormalizeCell(cell), ck, localIdx);
        auto cit = m_Chunks.find(ck);
        if (cit == m_Chunks.end())
            return 0;
        auto it = cit->second.Cells.find(localIdx);
        if (it == cit->second.Cells.end())
            return 0;
        uint32_t mask = 0;
        for (const auto& e : it->second.Entries)
            mask |= e.LayerMask;
        return mask;
    }

    bool PlacementGrid::CanPlace(const glm::ivec3& originCell, const PlacementFootprint& footprint, uint32_t layerMask) const
    {
        if (layerMask == 0)
            return true;
        const glm::ivec3 origin = NormalizeCell(originCell);
        const auto offsets = footprint.GetLocalOffsets(m_Plane);
        for (const glm::ivec3& off : offsets)
        {
            if ((GetCellLayerMask(origin + off) & layerMask) != 0)
                return false;
        }
        return true;
    }

    bool PlacementGrid::Occupy(const glm::ivec3& originCell, const PlacementFootprint& footprint, uint32_t layerMask, uint64_t occupantId)
    {
        if (!CanPlace(originCell, footprint, layerMask))
            return false;

        const glm::ivec3 origin = NormalizeCell(originCell);
        const auto offsets = footprint.GetLocalOffsets(m_Plane);
        for (const glm::ivec3& off : offsets)
        {
            ChunkKey ck;
            uint16_t localIdx = 0;
            SplitCell(origin + off, ck, localIdx);
            m_Chunks[ck].Cells[localIdx].Entries.push_back(PlacementCellEntry{ occupantId, layerMask });
        }
        return true;
    }

    void PlacementGrid::Vacate(const glm::ivec3& originCell, const PlacementFootprint& footprint, uint32_t layerMask, uint64_t occupantId)
    {
        const glm::ivec3 origin = NormalizeCell(originCell);
        const auto offsets = footprint.GetLocalOffsets(m_Plane);
        for (const glm::ivec3& off : offsets)
        {
            ChunkKey ck;
            uint16_t localIdx = 0;
            SplitCell(origin + off, ck, localIdx);
            auto cit = m_Chunks.find(ck);
            if (cit == m_Chunks.end())
                continue;
            auto it = cit->second.Cells.find(localIdx);
            if (it == cit->second.Cells.end())
                continue;
            auto& entries = it->second.Entries;
            std::erase_if(entries, [&](const PlacementCellEntry& e)
            {
                const bool idMatch = (occupantId == 0) || (e.OccupantId == occupantId);
                const bool layerMatch = (layerMask == 0) || ((e.LayerMask & layerMask) != 0);
                return idMatch && layerMatch;
            });
            if (entries.empty())
                cit->second.Cells.erase(it);
            if (cit->second.Cells.empty())
                m_Chunks.erase(cit);
        }
    }

    void PlacementGrid::VacateOccupant(uint64_t occupantId)
    {
        if (occupantId == 0)
            return;
        for (auto cit = m_Chunks.begin(); cit != m_Chunks.end();)
        {
            auto& cells = cit->second.Cells;
            for (auto it = cells.begin(); it != cells.end();)
            {
                std::erase_if(it->second.Entries, [&](const PlacementCellEntry& e) { return e.OccupantId == occupantId; });
                if (it->second.Entries.empty())
                    it = cells.erase(it);
                else
                    ++it;
            }
            if (cells.empty())
                cit = m_Chunks.erase(cit);
            else
                ++cit;
        }
    }

    PlacementCellEntry PlacementGrid::QueryCell(const glm::ivec3& cell, uint32_t layerMask) const
    {
        ChunkKey ck;
        uint16_t localIdx = 0;
        SplitCell(NormalizeCell(cell), ck, localIdx);
        auto cit = m_Chunks.find(ck);
        if (cit == m_Chunks.end())
            return {};
        auto it = cit->second.Cells.find(localIdx);
        if (it == cit->second.Cells.end())
            return {};
        for (const auto& e : it->second.Entries)
        {
            if ((e.LayerMask & layerMask) != 0)
                return e;
        }
        return {};
    }

    std::vector<glm::ivec3> PlacementGrid::GenerateLineCells(const glm::ivec3& start, const glm::ivec3& end, GridPlane plane)
    {
        std::vector<glm::ivec3> out;
        glm::ivec3 a = start;
        glm::ivec3 b = end;
        if (plane == GridPlane::PlaneXZ) { a.y = 0; b.y = 0; }
        else if (plane == GridPlane::PlaneXY) { a.z = 0; b.z = 0; }

        const int32_t dx = std::abs(b.x - a.x);
        const int32_t dy = std::abs(b.y - a.y);
        const int32_t dz = std::abs(b.z - a.z);
        const int32_t steps = std::max({ dx, dy, dz });
        if (steps == 0)
        {
            out.push_back(a);
            return out;
        }
        out.reserve(static_cast<size_t>(steps + 1));
        for (int32_t i = 0; i <= steps; ++i)
        {
            const double t = static_cast<double>(i) / static_cast<double>(steps);
            glm::ivec3 p(
                static_cast<int32_t>(std::lround(a.x + (b.x - a.x) * t)),
                static_cast<int32_t>(std::lround(a.y + (b.y - a.y) * t)),
                static_cast<int32_t>(std::lround(a.z + (b.z - a.z) * t)));
            if (out.empty() || out.back() != p)
                out.push_back(p);
        }
        return out;
    }

    std::vector<glm::ivec3> PlacementGrid::GenerateRectCells(const glm::ivec3& a, const glm::ivec3& b, GridPlane plane)
    {
        std::vector<glm::ivec3> out;
        const int32_t minX = std::min(a.x, b.x), maxX = std::max(a.x, b.x);
        const int32_t minY = (plane == GridPlane::PlaneXZ) ? 0 : std::min(a.y, b.y);
        const int32_t maxY = (plane == GridPlane::PlaneXZ) ? 0 : std::max(a.y, b.y);
        const int32_t minZ = (plane == GridPlane::PlaneXY) ? 0 : std::min(a.z, b.z);
        const int32_t maxZ = (plane == GridPlane::PlaneXY) ? 0 : std::max(a.z, b.z);

        for (int32_t z = minZ; z <= maxZ; ++z)
            for (int32_t y = minY; y <= maxY; ++y)
                for (int32_t x = minX; x <= maxX; ++x)
                    out.emplace_back(x, y, z);
        return out;
    }

    bool AreSocketsCompatible(const SocketDef& moving, const WorldSocket& target, const GameplayTagTable& tags)
    {
        // Direction check: In <-> Out, or either is Bidirectional.
        if (moving.Direction == SocketDirection::In && target.Direction == SocketDirection::In)
            return false;
        if (moving.Direction == SocketDirection::Out && target.Direction == SocketDirection::Out)
            return false;

        // Tag hierarchy check (invalid AcceptsTag acts as wildcard).
        if (moving.AcceptsTag.IsValid() && !tags.MatchesHierarchy(target.SocketType, moving.AcceptsTag))
            return false;
        if (target.AcceptsTag.IsValid() && !tags.MatchesHierarchy(moving.SocketType, target.AcceptsTag))
            return false;

        return true;
    }

    SnapResult FindBestSnap(const glm::dvec3& queryWorldPos,
                            const glm::dquat& preferredRotation,
                            const std::vector<SocketDef>& movingSockets,
                            const std::vector<WorldSocket>& candidateWorldSockets,
                            double maxSnapRadius,
                            const GameplayTagTable& tags)
    {
        SnapResult best;
        double bestDistSq = maxSnapRadius * maxSnapRadius;

        const glm::dquat flipY = glm::angleAxis(glm::pi<double>(), glm::dvec3(0.0, 1.0, 0.0));

        for (uint32_t mi = 0; mi < static_cast<uint32_t>(movingSockets.size()); ++mi)
        {
            const SocketDef& ms = movingSockets[mi];
            const glm::dvec3 approxMovingSocketWorld = queryWorldPos + (preferredRotation * ms.LocalPosition);

            for (const WorldSocket& ts : candidateWorldSockets)
            {
                if (!AreSocketsCompatible(ms, ts, tags))
                    continue;

                const glm::dvec3 delta = ts.WorldPosition - approxMovingSocketWorld;
                const double distSq = glm::dot(delta, delta);
                if (distSq > bestDistSq)
                    continue;

                // Align moving socket's forward opposite to target socket's forward (facing into each other).
                const glm::dquat desiredSocketWorldRot = ts.WorldRotation * flipY;
                const glm::dquat alignedOwnerRot = glm::normalize(desiredSocketWorldRot * glm::inverse(ms.LocalRotation));
                const glm::dvec3 alignedOwnerPos = ts.WorldPosition - (alignedOwnerRot * ms.LocalPosition);

                bestDistSq = distSq;
                best.Found = true;
                best.MovingSocketIndex = mi;
                best.TargetOwnerId = ts.OwnerId;
                best.TargetSocketIndex = ts.SocketIndex;
                best.AlignedWorldPosition = alignedOwnerPos;
                best.AlignedWorldRotation = alignedOwnerRot;
                best.Distance = std::sqrt(distSq);
            }
        }
        return best;
    }
}
