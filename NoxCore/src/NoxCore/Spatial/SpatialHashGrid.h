#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/World/PlacementGrid.h"

namespace Nox
{
    // Lightweight, non-physics spatial hash grid for fast radius/AABB/nearest queries (GS5).
    // Const query methods are thread-safe for concurrent reads inside NoxTasks worker jobs.
    template<typename THandle = uint64_t>
    class SpatialHashGrid
    {
    public:
        struct QueryHit
        {
            THandle Handle{};
            glm::dvec3 Position{ 0.0 };
            uint32_t CategoryMask = 0;
            double DistanceSq = 0.0;
        };

        SpatialHashGrid(double cellSize = 400.0, GridPlane plane = GridPlane::PlaneXZ)
            : m_CellSize(cellSize > 1e-6 ? cellSize : 400.0), m_Plane(plane) {}

        void SetCellSize(double cellSize)
        {
            const double next = cellSize > 1e-6 ? cellSize : 400.0;
            if (std::abs(next - m_CellSize) < 1e-9)
                return;
            m_CellSize = next;
            RebuildBuckets();
        }

        double GetCellSize() const { return m_CellSize; }
        GridPlane GetPlane() const { return m_Plane; }
        size_t GetCount() const { return m_Entries.size(); }

        void Clear()
        {
            m_Entries.clear();
            m_Buckets.clear();
        }

        void InsertOrUpdate(THandle handle, const glm::dvec3& worldPos, uint32_t categoryMask = 1u)
        {
            const CellKey newCell = WorldToCell(worldPos);
            auto it = m_Entries.find(handle);
            if (it == m_Entries.end())
            {
                m_Entries.emplace(handle, Entry{ worldPos, categoryMask, newCell });
                m_Buckets[newCell].push_back(handle);
                return;
            }

            if (it->second.Cell != newCell)
            {
                RemoveFromBucket(it->second.Cell, handle);
                m_Buckets[newCell].push_back(handle);
                it->second.Cell = newCell;
            }
            it->second.Position = worldPos;
            it->second.CategoryMask = categoryMask;
        }

        bool Remove(THandle handle)
        {
            auto it = m_Entries.find(handle);
            if (it == m_Entries.end())
                return false;
            RemoveFromBucket(it->second.Cell, handle);
            m_Entries.erase(it);
            return true;
        }

        bool Contains(THandle handle) const { return m_Entries.find(handle) != m_Entries.end(); }

        void QueryRadius(const glm::dvec3& center, double radius, std::vector<QueryHit>& outHits,
                         uint32_t categoryMask = 0xFFFFFFFFu) const
        {
            outHits.clear();
            if (radius < 0.0 || m_Entries.empty())
                return;

            const double rSq = radius * radius;
            const CellKey minC = WorldToCell(center - glm::dvec3(radius));
            const CellKey maxC = WorldToCell(center + glm::dvec3(radius));

            for (int32_t z = minC.Z; z <= maxC.Z; ++z)
            {
                for (int32_t y = minC.Y; y <= maxC.Y; ++y)
                {
                    for (int32_t x = minC.X; x <= maxC.X; ++x)
                    {
                        auto bit = m_Buckets.find(CellKey{ x, y, z });
                        if (bit == m_Buckets.end())
                            continue;
                        for (const THandle& h : bit->second)
                        {
                            auto eit = m_Entries.find(h);
                            if (eit == m_Entries.end())
                                continue;
                            const Entry& e = eit->second;
                            if ((e.CategoryMask & categoryMask) == 0)
                                continue;
                            const double dSq = DistanceSqProjected(e.Position, center);
                            if (dSq <= rSq)
                                outHits.push_back(QueryHit{ h, e.Position, e.CategoryMask, dSq });
                        }
                    }
                }
            }
        }

        void QueryAABB(const glm::dvec3& minBounds, const glm::dvec3& maxBounds, std::vector<QueryHit>& outHits,
                       uint32_t categoryMask = 0xFFFFFFFFu) const
        {
            outHits.clear();
            if (m_Entries.empty())
                return;

            const CellKey minC = WorldToCell(minBounds);
            const CellKey maxC = WorldToCell(maxBounds);

            for (int32_t z = minC.Z; z <= maxC.Z; ++z)
            {
                for (int32_t y = minC.Y; y <= maxC.Y; ++y)
                {
                    for (int32_t x = minC.X; x <= maxC.X; ++x)
                    {
                        auto bit = m_Buckets.find(CellKey{ x, y, z });
                        if (bit == m_Buckets.end())
                            continue;
                        for (const THandle& h : bit->second)
                        {
                            auto eit = m_Entries.find(h);
                            if (eit == m_Entries.end())
                                continue;
                            const Entry& e = eit->second;
                            if ((e.CategoryMask & categoryMask) == 0)
                                continue;
                            const bool inX = e.Position.x >= minBounds.x && e.Position.x <= maxBounds.x;
                            const bool inY = (m_Plane == GridPlane::PlaneXZ) || (e.Position.y >= minBounds.y && e.Position.y <= maxBounds.y);
                            const bool inZ = (m_Plane == GridPlane::PlaneXY) || (e.Position.z >= minBounds.z && e.Position.z <= maxBounds.z);
                            if (inX && inY && inZ)
                                outHits.push_back(QueryHit{ h, e.Position, e.CategoryMask, 0.0 });
                        }
                    }
                }
            }
        }

        bool FindNearest(const glm::dvec3& center, double maxRadius, QueryHit& outBest,
                         uint32_t categoryMask = 0xFFFFFFFFu) const
        {
            std::vector<QueryHit> hits;
            QueryRadius(center, maxRadius, hits, categoryMask);
            if (hits.empty())
                return false;
            auto best = std::min_element(hits.begin(), hits.end(),
                                         [](const QueryHit& a, const QueryHit& b) { return a.DistanceSq < b.DistanceSq; });
            outBest = *best;
            return true;
        }

        void FindKNearest(const glm::dvec3& center, double maxRadius, size_t k, std::vector<QueryHit>& outHits,
                          uint32_t categoryMask = 0xFFFFFFFFu) const
        {
            QueryRadius(center, maxRadius, outHits, categoryMask);
            std::sort(outHits.begin(), outHits.end(),
                      [](const QueryHit& a, const QueryHit& b) { return a.DistanceSq < b.DistanceSq; });
            if (outHits.size() > k)
                outHits.resize(k);
        }

    private:
        struct CellKey
        {
            int32_t X = 0, Y = 0, Z = 0;
            bool operator==(const CellKey&) const = default;
        };

        struct CellKeyHash
        {
            size_t operator()(const CellKey& k) const noexcept
            {
                size_t h = static_cast<size_t>(k.X) * 73856093u;
                h ^= static_cast<size_t>(k.Y) * 19349663u;
                h ^= static_cast<size_t>(k.Z) * 83492791u;
                return h;
            }
        };

        struct Entry
        {
            glm::dvec3 Position{ 0.0 };
            uint32_t CategoryMask = 0;
            CellKey Cell;
        };

        CellKey WorldToCell(const glm::dvec3& p) const
        {
            return CellKey{
                static_cast<int32_t>(std::floor(p.x / m_CellSize)),
                (m_Plane == GridPlane::PlaneXZ) ? 0 : static_cast<int32_t>(std::floor(p.y / m_CellSize)),
                (m_Plane == GridPlane::PlaneXY) ? 0 : static_cast<int32_t>(std::floor(p.z / m_CellSize))
            };
        }

        double DistanceSqProjected(const glm::dvec3& a, const glm::dvec3& b) const
        {
            const double dx = a.x - b.x;
            const double dy = (m_Plane == GridPlane::PlaneXZ) ? 0.0 : (a.y - b.y);
            const double dz = (m_Plane == GridPlane::PlaneXY) ? 0.0 : (a.z - b.z);
            return dx * dx + dy * dy + dz * dz;
        }

        void RemoveFromBucket(const CellKey& cell, const THandle& handle)
        {
            auto bit = m_Buckets.find(cell);
            if (bit == m_Buckets.end())
                return;
            auto& vec = bit->second;
            for (size_t i = 0; i < vec.size(); ++i)
            {
                if (vec[i] == handle)
                {
                    vec[i] = vec.back();
                    vec.pop_back();
                    break;
                }
            }
            if (vec.empty())
                m_Buckets.erase(bit);
        }

        void RebuildBuckets()
        {
            m_Buckets.clear();
            for (auto& [handle, entry] : m_Entries)
            {
                entry.Cell = WorldToCell(entry.Position);
                m_Buckets[entry.Cell].push_back(handle);
            }
        }

        double m_CellSize = 400.0;
        GridPlane m_Plane = GridPlane::PlaneXZ;
        std::unordered_map<THandle, Entry> m_Entries;
        std::unordered_map<CellKey, std::vector<THandle>, CellKeyHash> m_Buckets;
    };
}
