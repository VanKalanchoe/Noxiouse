#include "NoxCore/Navigation/Backends/Clipper2DBackend.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

#include <clipper2/clipper.h>
#include <DetourAlloc.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>

namespace Nox::NavBackend
{
    namespace
    {
        // Fixed-point precision for Clipper2 64-bit integer coordinates (1 mm = 1000 units per meter).
        constexpr double kClipperScale = 1000.0;

        struct Vec2i
        {
            int64_t x = 0;
            int64_t y = 0;
            bool operator==(const Vec2i& o) const { return x == o.x && y == o.y; }
        };

        // 2D cross product (b - a) x (c - a). > 0 means CCW in standard (x, y) math coordinates.
        double Cross2D(const Vec2i& a, const Vec2i& b, const Vec2i& c)
        {
            const double abx = static_cast<double>(b.x - a.x);
            const double aby = static_cast<double>(b.y - a.y);
            const double acx = static_cast<double>(c.x - a.x);
            const double acy = static_cast<double>(c.y - a.y);
            return abx * acy - aby * acx;
        }

        double SignedArea2D(const std::vector<Vec2i>& poly)
        {
            double a = 0.0;
            const size_t n = poly.size();
            for (size_t i = 0; i < n; ++i)
            {
                const Vec2i& p = poly[i];
                const Vec2i& q = poly[(i + 1) % n];
                a += static_cast<double>(p.x) * static_cast<double>(q.y) - static_cast<double>(q.x) * static_cast<double>(p.y);
            }
            return a * 0.5;
        }

        bool PointInTriangleCCW(const Vec2i& p, const Vec2i& a, const Vec2i& b, const Vec2i& c)
        {
            const double c1 = Cross2D(a, b, p);
            const double c2 = Cross2D(b, c, p);
            const double c3 = Cross2D(c, a, p);
            return c1 >= 0.0 && c2 >= 0.0 && c3 >= 0.0;
        }

        std::vector<Vec2i> CleanRing(const Clipper2Lib::Path64& path, bool wantCCW)
        {
            std::vector<Vec2i> ring;
            ring.reserve(path.size());
            for (const Clipper2Lib::Point64& pt : path)
            {
                Vec2i v{ pt.x, pt.y };
                if (ring.empty() || !(ring.back() == v))
                    ring.push_back(v);
            }
            while (ring.size() > 1 && ring.back() == ring.front())
                ring.pop_back();
            if (ring.size() < 3)
                return {};

            // Remove strictly collinear consecutive vertices to avoid degenerate zero-area ears.
            bool changed = true;
            while (changed && ring.size() >= 3)
            {
                changed = false;
                for (size_t i = 0; i < ring.size(); ++i)
                {
                    const Vec2i& prev = ring[(i + ring.size() - 1) % ring.size()];
                    const Vec2i& curr = ring[i];
                    const Vec2i& next = ring[(i + 1) % ring.size()];
                    if (std::abs(Cross2D(prev, curr, next)) < 1e-6)
                    {
                        ring.erase(ring.begin() + static_cast<ptrdiff_t>(i));
                        changed = true;
                        break;
                    }
                }
            }
            if (ring.size() < 3)
                return {};

            const double area = SignedArea2D(ring);
            if (std::abs(area) < 1e-3)
                return {};
            if ((wantCCW && area < 0.0) || (!wantCCW && area > 0.0))
                std::reverse(ring.begin(), ring.end());
            return ring;
        }

        // Bridges a CW hole ring into a CCW outer polygon using the standard David Eberly rightmost-vertex horizontal ray bridge.
        void BridgeHoleIntoOuter(std::vector<Vec2i>& outer, const std::vector<Vec2i>& hole)
        {
            if (outer.size() < 3 || hole.size() < 3)
                return;

            // 1. Find rightmost (max x, tie-break min y) vertex M of the hole.
            size_t mIdx = 0;
            for (size_t i = 1; i < hole.size(); ++i)
            {
                if (hole[i].x > hole[mIdx].x || (hole[i].x == hole[mIdx].x && hole[i].y < hole[mIdx].y))
                    mIdx = i;
            }
            const Vec2i M = hole[mIdx];

            // 2. Shoot ray +X from M and find closest intersection I with outer edges.
            double bestX = std::numeric_limits<double>::max();
            size_t bestEdgeStart = 0;
            bool hitOuterVertex = false;
            size_t hitVertexIdx = 0;

            const size_t n = outer.size();
            for (size_t i = 0; i < n; ++i)
            {
                const Vec2i& a = outer[i];
                const Vec2i& b = outer[(i + 1) % n];

                // Outer is CCW, so interior is on the left; an edge crossing M.y upwards (a.y <= M.y < b.y) faces M from the right.
                if (a.y == M.y && a.x >= M.x)
                {
                    if (static_cast<double>(a.x) < bestX)
                    {
                        bestX = static_cast<double>(a.x);
                        hitOuterVertex = true;
                        hitVertexIdx = i;
                    }
                }

                if ((a.y <= M.y && b.y > M.y) || (b.y <= M.y && a.y > M.y))
                {
                    const double t = static_cast<double>(M.y - a.y) / static_cast<double>(b.y - a.y);
                    const double ix = static_cast<double>(a.x) + t * static_cast<double>(b.x - a.x);
                    if (ix >= static_cast<double>(M.x) - 1e-6 && ix < bestX)
                    {
                        bestX = ix;
                        hitOuterVertex = false;
                        bestEdgeStart = i;
                    }
                }
            }

            size_t bridgeOuterIdx = 0;
            if (hitOuterVertex)
            {
                bridgeOuterIdx = hitVertexIdx;
            }
            else if (bestX < std::numeric_limits<double>::max())
            {
                const Vec2i& a = outer[bestEdgeStart];
                const Vec2i& b = outer[(bestEdgeStart + 1) % n];
                size_t pIdx = (a.x >= b.x) ? bestEdgeStart : ((bestEdgeStart + 1) % n);
                const Vec2i P = outer[pIdx];
                const Vec2i I{ static_cast<int64_t>(std::llround(bestX)), M.y };

                // Check if any reflex vertex of outer lies strictly inside triangle (M, I, P).
                double bestAngle = std::numeric_limits<double>::max();
                double bestDistSq = std::numeric_limits<double>::max();
                bridgeOuterIdx = pIdx;

                const bool mipCCW = Cross2D(M, I, P) >= 0.0;
                const Vec2i tA = M;
                const Vec2i tB = mipCCW ? I : P;
                const Vec2i tC = mipCCW ? P : I;

                for (size_t i = 0; i < n; ++i)
                {
                    if (i == pIdx)
                        continue;
                    const Vec2i& prev = outer[(i + n - 1) % n];
                    const Vec2i& curr = outer[i];
                    const Vec2i& next = outer[(i + 1) % n];
                    // Reflex vertex on CCW polygon has Cross2D(prev, curr, next) < 0.
                    if (Cross2D(prev, curr, next) >= 0.0)
                        continue;
                    if (curr.x < M.x)
                        continue;
                    if (!PointInTriangleCCW(curr, tA, tB, tC))
                        continue;

                    const double dx = static_cast<double>(curr.x - M.x);
                    const double dy = static_cast<double>(curr.y - M.y);
                    const double distSq = dx * dx + dy * dy;
                    const double angle = std::abs(std::atan2(dy, dx));
                    if (angle < bestAngle - 1e-9 || (std::abs(angle - bestAngle) <= 1e-9 && distSq < bestDistSq))
                    {
                        bestAngle = angle;
                        bestDistSq = distSq;
                        bridgeOuterIdx = i;
                    }
                }
            }
            else
            {
                // Fallback: closest outer vertex to M.
                double bestDistSq = std::numeric_limits<double>::max();
                for (size_t i = 0; i < n; ++i)
                {
                    const double dx = static_cast<double>(outer[i].x - M.x);
                    const double dy = static_cast<double>(outer[i].y - M.y);
                    const double d2 = dx * dx + dy * dy;
                    if (d2 < bestDistSq)
                    {
                        bestDistSq = d2;
                        bridgeOuterIdx = i;
                    }
                }
            }

            // Splice hole into outer at bridgeOuterIdx:
            // outer[0..bridgeOuterIdx], hole[mIdx..], hole[0..mIdx], outer[bridgeOuterIdx..end]
            std::vector<Vec2i> merged;
            merged.reserve(outer.size() + hole.size() + 2);
            for (size_t i = 0; i <= bridgeOuterIdx; ++i)
                merged.push_back(outer[i]);
            for (size_t k = 0; k <= hole.size(); ++k)
                merged.push_back(hole[(mIdx + k) % hole.size()]);
            for (size_t i = bridgeOuterIdx; i < outer.size(); ++i)
                merged.push_back(outer[i]);
            outer = std::move(merged);
        }

        // Ear-clipping triangulation of a simple CCW polygon (may contain zero-width hole bridges).
        struct Tri2D
        {
            Vec2i A, B, C;
        };

        std::vector<Tri2D> TriangulateSimpleCCW(const std::vector<Vec2i>& polygon)
        {
            std::vector<Tri2D> tris;
            if (polygon.size() < 3)
                return tris;

            std::vector<Vec2i> verts = polygon;
            tris.reserve(verts.size() - 2);

            auto isEar = [&](size_t idx) -> bool
            {
                const size_t n = verts.size();
                const Vec2i& a = verts[(idx + n - 1) % n];
                const Vec2i& b = verts[idx];
                const Vec2i& c = verts[(idx + 1) % n];
                if (Cross2D(a, b, c) <= 1e-6)
                    return false;

                for (size_t j = 0; j < n; ++j)
                {
                    if (j == idx || j == (idx + n - 1) % n || j == (idx + 1) % n)
                        continue;
                    const Vec2i& p = verts[j];
                    if (p == a || p == b || p == c)
                        continue;
                    if (PointInTriangleCCW(p, a, b, c))
                        return false;
                }
                return true;
            };

            size_t guard = verts.size() * verts.size() + 16;
            while (verts.size() > 3 && guard-- > 0)
            {
                bool clipped = false;
                const size_t n = verts.size();
                // Pick the ear with the best minimum angle / shortest diagonal for healthier triangles.
                size_t bestEar = n;
                double bestDiagSq = std::numeric_limits<double>::max();
                for (size_t i = 0; i < n; ++i)
                {
                    if (!isEar(i))
                        continue;
                    const Vec2i& a = verts[(i + n - 1) % n];
                    const Vec2i& c = verts[(i + 1) % n];
                    const double dx = static_cast<double>(c.x - a.x);
                    const double dy = static_cast<double>(c.y - a.y);
                    const double d2 = dx * dx + dy * dy;
                    if (d2 < bestDiagSq)
                    {
                        bestDiagSq = d2;
                        bestEar = i;
                    }
                }

                if (bestEar < n)
                {
                    const Vec2i& a = verts[(bestEar + n - 1) % n];
                    const Vec2i& b = verts[bestEar];
                    const Vec2i& c = verts[(bestEar + 1) % n];
                    if (Cross2D(a, b, c) > 1e-6)
                        tris.push_back({ a, b, c });
                    verts.erase(verts.begin() + static_cast<ptrdiff_t>(bestEar));
                    clipped = true;
                }
                else
                {
                    // Fallback for near-degenerate bridge vertex: drop collinear / zero-area corner.
                    bool removedDegenerate = false;
                    for (size_t i = 0; i < n; ++i)
                    {
                        const Vec2i& a = verts[(i + n - 1) % n];
                        const Vec2i& b = verts[i];
                        const Vec2i& c = verts[(i + 1) % n];
                        if (std::abs(Cross2D(a, b, c)) <= 1e-3 || a == c)
                        {
                            verts.erase(verts.begin() + static_cast<ptrdiff_t>(i));
                            removedDegenerate = true;
                            break;
                        }
                    }
                    if (!removedDegenerate)
                    {
                        // Force-clip sharpest convex vertex to guarantee termination.
                        for (size_t i = 0; i < n; ++i)
                        {
                            const Vec2i& a = verts[(i + n - 1) % n];
                            const Vec2i& b = verts[i];
                            const Vec2i& c = verts[(i + 1) % n];
                            if (Cross2D(a, b, c) > 0.0)
                            {
                                tris.push_back({ a, b, c });
                                verts.erase(verts.begin() + static_cast<ptrdiff_t>(i));
                                clipped = true;
                                break;
                            }
                        }
                        if (!clipped)
                            break;
                    }
                }
            }

            if (verts.size() == 3 && Cross2D(verts[0], verts[1], verts[2]) > 1e-6)
                tris.push_back({ verts[0], verts[1], verts[2] });

            return tris;
        }

        // Recursively extracts all outer polygons + direct holes from Clipper2's PolyTree64 and triangulates them.
        void TriangulatePolyPath(const Clipper2Lib::PolyPath64& node, std::vector<Tri2D>& outTris)
        {
            for (const auto& child : node)
            {
                if (!child || child->IsHole())
                    continue;
                std::vector<Vec2i> outer = CleanRing(child->Polygon(), true);
                if (outer.size() < 3)
                    continue;

                // Collect direct hole children, sort by rightmost X descending (required by Eberly's bridge algorithm).
                struct HoleRing
                {
                    std::vector<Vec2i> Ring;
                    int64_t MaxX = std::numeric_limits<int64_t>::lowest();
                };
                std::vector<HoleRing> holes;
                for (const auto& grandChild : *child)
                {
                    if (!grandChild || !grandChild->IsHole())
                        continue;
                    std::vector<Vec2i> hole = CleanRing(grandChild->Polygon(), false);
                    if (hole.size() >= 3)
                    {
                        int64_t mx = std::numeric_limits<int64_t>::lowest();
                        for (const Vec2i& v : hole)
                            mx = std::max(mx, v.x);
                        holes.push_back({ std::move(hole), mx });
                    }
                    // Nested islands inside holes become independent outer polygons!
                    TriangulatePolyPath(*grandChild, outTris);
                }

                std::sort(holes.begin(), holes.end(), [](const HoleRing& a, const HoleRing& b) { return a.MaxX > b.MaxX; });
                for (const HoleRing& h : holes)
                    BridgeHoleIntoOuter(outer, h.Ring);

                std::vector<Tri2D> partTris = TriangulateSimpleCCW(outer);
                outTris.insert(outTris.end(), partTris.begin(), partTris.end());
            }
        }

        // Builds a single Detour dtNavMesh tile from 2D CCW triangles inside [tileMinX, tileMaxX] x [tileMinZ, tileMaxZ].
        std::vector<uint8_t> BuildDetourTileFromTriangles2D(
            const std::vector<Tri2D>& tris,
            const NavAgentProfile& profile,
            int32_t tx,
            int32_t ty,
            float tileMinX,
            float tileMinZ,
            float tileMaxX,
            float tileMaxZ,
            float planeY)
        {
            if (tris.empty())
                return {};

            // Quantize vertices on a fine local grid inside the tile (16-bit unsigned short) so adjacent tiles
            // share identical boundary coordinates for Detour's inter-tile portal linking!
            const float tileW = std::max(tileMaxX - tileMinX, 0.1f);
            const float tileD = std::max(tileMaxZ - tileMinZ, 0.1f);
            constexpr uint16_t kGridSpan = 16000; // Exact integer span fitting comfortably in uint16_t
            const float cs = std::max(tileW, tileD) / static_cast<float>(kGridSpan);
            const float ch = std::max(profile.CellHeightMeters, 0.05f);

            const float bmin[3] = { tileMinX, planeY - ch, tileMinZ };
            const float bmax[3] = { tileMaxX, planeY + std::max(profile.HeightMeters, 1.0f) + ch, tileMaxZ };

            // Weld quantized vertices.
            std::vector<uint16_t> verts; // (x, y, z) triplets
            std::unordered_map<uint64_t, uint16_t> vertLookup;

            auto addVertex = [&](const Vec2i& v) -> uint16_t
            {
                const float mx = static_cast<float>(static_cast<double>(v.x) / kClipperScale);
                const float mz = static_cast<float>(static_cast<double>(v.y) / kClipperScale);
                const uint16_t qx = static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround((mx - bmin[0]) / cs)), 0, static_cast<int>(kGridSpan)));
                const uint16_t qy = 1; // planeY sits at bmin[1] + 1 * ch
                const uint16_t qz = static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround((mz - bmin[2]) / cs)), 0, static_cast<int>(kGridSpan)));
                const uint64_t key = (static_cast<uint64_t>(qx) << 32) | static_cast<uint64_t>(qz);
                auto [it, inserted] = vertLookup.emplace(key, static_cast<uint16_t>(verts.size() / 3));
                if (inserted)
                {
                    verts.push_back(qx);
                    verts.push_back(qy);
                    verts.push_back(qz);
                }
                return it->second;
            };

            auto qCrossXZ = [&](uint16_t ia, uint16_t ib, uint16_t ic) -> int64_t
            {
                const int64_t ax = verts[ia * 3 + 0], az = verts[ia * 3 + 2];
                const int64_t bx = verts[ib * 3 + 0], bz = verts[ib * 3 + 2];
                const int64_t cx = verts[ic * 3 + 0], cz = verts[ic * 3 + 2];
                // Detour dtTriArea2D: (cx - ax)*(bz - az) - (bx - ax)*(cz - az) > 0 for valid Detour winding!
                return (cx - ax) * (bz - az) - (bx - ax) * (cz - az);
            };

            // Build initial polygon list in Detour's required winding (dtTriArea2D > 0, i.e., CW in (x, z)).
            std::vector<std::vector<uint16_t>> polygons;
            polygons.reserve(tris.size());
            for (const Tri2D& t : tris)
            {
                uint16_t i0 = addVertex(t.A);
                uint16_t i1 = addVertex(t.B);
                uint16_t i2 = addVertex(t.C);
                if (i0 == i1 || i1 == i2 || i2 == i0)
                    continue;
                int64_t area = qCrossXZ(i0, i1, i2);
                if (area == 0)
                    continue;
                if (area < 0)
                    std::swap(i1, i2); // Flip to Detour's dtTriArea2D > 0 winding
                polygons.push_back({ i0, i1, i2 });
            }
            if (polygons.empty())
                return {};

            // Hertel-Mehlhorn convex polygon merging (up to DT_VERTS_PER_POLYGON = 6 vertices per polygon).
            auto tryMerge = [&](const std::vector<uint16_t>& pA, const std::vector<uint16_t>& pB, std::vector<uint16_t>& outMerged) -> bool
            {
                if (pA.size() + pB.size() - 2 > DT_VERTS_PER_POLYGON)
                    return false;

                // Find shared directed edge: pA has (u -> v) and pB has (v -> u).
                for (size_t ea = 0; ea < pA.size(); ++ea)
                {
                    const uint16_t u = pA[ea];
                    const uint16_t v = pA[(ea + 1) % pA.size()];
                    for (size_t eb = 0; eb < pB.size(); ++eb)
                    {
                        if (pB[eb] == v && pB[(eb + 1) % pB.size()] == u)
                        {
                            // Candidate merged vertex ring
                            outMerged.clear();
                            outMerged.reserve(pA.size() + pB.size() - 2);
                            for (size_t k = 1; k < pA.size(); ++k)
                                outMerged.push_back(pA[(ea + k) % pA.size()]);
                            for (size_t k = 1; k < pB.size(); ++k)
                                outMerged.push_back(pB[(eb + k) % pB.size()]);

                            // Verify strict convexity in Detour winding (all consecutive triples have qCrossXZ > 0).
                            const size_t m = outMerged.size();
                            if (m < 3 || m > DT_VERTS_PER_POLYGON)
                                return false;
                            for (size_t i = 0; i < m; ++i)
                            {
                                if (qCrossXZ(outMerged[i], outMerged[(i + 1) % m], outMerged[(i + 2) % m]) <= 0)
                                    return false;
                            }
                            return true;
                        }
                    }
                }
                return false;
            };

            bool mergedAny = true;
            while (mergedAny)
            {
                mergedAny = false;
                std::vector<uint16_t> candidate;
                for (size_t i = 0; i < polygons.size() && !mergedAny; ++i)
                {
                    if (polygons[i].size() >= DT_VERTS_PER_POLYGON)
                        continue;
                    for (size_t j = i + 1; j < polygons.size(); ++j)
                    {
                        if (tryMerge(polygons[i], polygons[j], candidate))
                        {
                            polygons[i] = std::move(candidate);
                            polygons.erase(polygons.begin() + static_cast<ptrdiff_t>(j));
                            mergedAny = true;
                            break;
                        }
                    }
                }
            }

            const int polyCount = static_cast<int>(polygons.size());
            const int vertCount = static_cast<int>(verts.size() / 3);
            if (polyCount == 0 || vertCount < 3)
                return {};

            // Pack polys & compute neighbor links (2 * DT_VERTS_PER_POLYGON per polygon).
            constexpr int nvp = DT_VERTS_PER_POLYGON;
            constexpr uint16_t kNavMeshNullIdx = 0xffffu;
            std::vector<uint16_t> polys(static_cast<size_t>(polyCount) * nvp * 2, kNavMeshNullIdx);
            std::vector<uint8_t>  polyAreas(static_cast<size_t>(polyCount), kNavAreaWalkable);
            std::vector<uint16_t> polyFlags(static_cast<size_t>(polyCount), kNavFlagWalk);

            // Directed edge map: (u -> v) -> (polyIdx, edgeIdx)
            std::unordered_map<uint64_t, std::pair<uint16_t, uint16_t>> edgeMap;
            edgeMap.reserve(static_cast<size_t>(polyCount) * 4);

            for (int p = 0; p < polyCount; ++p)
            {
                const auto& ring = polygons[p];
                for (size_t e = 0; e < ring.size(); ++e)
                {
                    polys[p * nvp * 2 + e] = ring[e];
                    const uint16_t u = ring[e];
                    const uint16_t v = ring[(e + 1) % ring.size()];
                    const uint64_t revKey = (static_cast<uint64_t>(v) << 16) | static_cast<uint64_t>(u);
                    auto it = edgeMap.find(revKey);
                    if (it != edgeMap.end())
                    {
                        const uint16_t otherPoly = it->second.first;
                        const uint16_t otherEdge = it->second.second;
                        polys[p * nvp * 2 + nvp + e] = otherPoly;
                        polys[otherPoly * nvp * 2 + nvp + otherEdge] = static_cast<uint16_t>(p);
                    }
                    else
                    {
                        const uint64_t fwdKey = (static_cast<uint64_t>(u) << 16) | static_cast<uint64_t>(v);
                        edgeMap.emplace(fwdKey, std::make_pair(static_cast<uint16_t>(p), static_cast<uint16_t>(e)));
                    }
                }
            }

            // Mark boundary edges lying flush on tile borders with Detour's inter-tile portal flags (0x8000 | side)
            // so adjacent 2D tiles automatically link together when added to dtNavMesh.
            for (int p = 0; p < polyCount; ++p)
            {
                const auto& ring = polygons[p];
                for (size_t e = 0; e < ring.size(); ++e)
                {
                    if (polys[p * nvp * 2 + nvp + e] != kNavMeshNullIdx)
                        continue;
                    const uint16_t u = ring[e];
                    const uint16_t v = ring[(e + 1) % ring.size()];
                    const uint16_t ux = verts[u * 3 + 0], uz = verts[u * 3 + 2];
                    const uint16_t vx = verts[v * 3 + 0], vz = verts[v * 3 + 2];
                    if (ux == 0 && vx == 0)
                        polys[p * nvp * 2 + nvp + e] = 0x8000 | 0; // Portal x-
                    else if (uz == kGridSpan && vz == kGridSpan)
                        polys[p * nvp * 2 + nvp + e] = 0x8000 | 1; // Portal z+
                    else if (ux == kGridSpan && vx == kGridSpan)
                        polys[p * nvp * 2 + nvp + e] = 0x8000 | 2; // Portal x+
                    else if (uz == 0 && vz == 0)
                        polys[p * nvp * 2 + nvp + e] = 0x8000 | 3; // Portal z-
                }
            }

            dtNavMeshCreateParams params{};
            params.verts = verts.data();
            params.vertCount = vertCount;
            params.polys = polys.data();
            params.polyAreas = polyAreas.data();
            params.polyFlags = polyFlags.data();
            params.polyCount = polyCount;
            params.nvp = nvp;
            params.tileX = tx;
            params.tileY = ty;
            params.tileLayer = 0;
            std::memcpy(params.bmin, bmin, sizeof(float) * 3);
            std::memcpy(params.bmax, bmax, sizeof(float) * 3);
            params.walkableHeight = std::max(profile.HeightMeters, 0.5f);
            params.walkableRadius = std::max(profile.RadiusMeters, 0.05f);
            params.walkableClimb = std::max(profile.MaxClimbMeters, 0.1f);
            params.cs = cs;
            params.ch = ch;
            params.buildBvTree = true;

            unsigned char* navData = nullptr;
            int navDataSize = 0;
            if (!dtCreateNavMeshData(&params, &navData, &navDataSize) || !navData || navDataSize <= 0)
            {
                dtFree(navData);
                return {};
            }

            std::vector<uint8_t> bytes(navData, navData + navDataSize);
            dtFree(navData);
            return bytes;
        }
    }

    std::vector<BuiltNavTileData> BuildNavTiles2D(
        const NavInputGeometry2D& input,
        const NavAgentProfile& profile,
        NavSpaceMode mode,
        const glm::dvec3& originWorld,
        float worldUnitsPerMeter,
        float outGridOrigin[3],
        float& outTileWorldSize,
        int32_t singleTileX,
        int32_t singleTileZ)
    {
        std::vector<BuiltNavTileData> builtTiles;
        if (input.WalkablePolygons.empty())
            return builtTiles;

        const double invScale = 1.0 / std::max(static_cast<double>(worldUnitsPerMeter), 1e-6);
        const double origin2DX = originWorld.x;
        const double origin2DY = (mode == NavSpaceMode::PlaneXY) ? originWorld.y : originWorld.z;
        const double originPerp = (mode == NavSpaceMode::PlaneXY) ? originWorld.z : originWorld.y;
        const float planeY = static_cast<float>((input.PlaneHeight - originPerp) * invScale);

        auto toClipperPath = [&](const std::vector<glm::dvec2>& pts) -> Clipper2Lib::Path64
        {
            Clipper2Lib::Path64 p;
            p.reserve(pts.size());
            for (const glm::dvec2& v : pts)
            {
                const double mx = (v.x - origin2DX) * invScale;
                const double my = (v.y - origin2DY) * invScale;
                p.emplace_back(static_cast<int64_t>(std::llround(mx * kClipperScale)),
                               static_cast<int64_t>(std::llround(my * kClipperScale)));
            }
            return p;
        };

        // 1. Collect & union all walkable polygons.
        Clipper2Lib::Paths64 walkablePaths;
        walkablePaths.reserve(input.WalkablePolygons.size());
        for (const NavPolygon2D& poly : input.WalkablePolygons)
        {
            if (poly.Points.size() >= 3)
                walkablePaths.push_back(toClipperPath(poly.Points));
        }
        if (walkablePaths.empty())
            return builtTiles;

        Clipper2Lib::Paths64 unionedWalkable = Clipper2Lib::Union(walkablePaths, Clipper2Lib::FillRule::NonZero);
        if (unionedWalkable.empty())
            return builtTiles;

        // 2. Collect, inflate by agent radius, and subtract all obstacle polygons.
        Clipper2Lib::Paths64 obstaclePaths;
        obstaclePaths.reserve(input.ObstaclePolygons.size());
        for (const NavPolygon2D& obs : input.ObstaclePolygons)
        {
            if (obs.Points.size() >= 3)
                obstaclePaths.push_back(toClipperPath(obs.Points));
        }

        if (!obstaclePaths.empty())
        {
            const double radiusUnits = static_cast<double>(std::max(profile.RadiusMeters, 0.0f)) * kClipperScale;
            Clipper2Lib::Paths64 inflatedObstacles = (radiusUnits > 1.0)
                ? Clipper2Lib::InflatePaths(obstaclePaths, radiusUnits, Clipper2Lib::JoinType::Miter, Clipper2Lib::EndType::Polygon, 2.0)
                : obstaclePaths;

            unionedWalkable = Clipper2Lib::Difference(unionedWalkable, inflatedObstacles, Clipper2Lib::FillRule::NonZero);
            if (unionedWalkable.empty())
                return builtTiles;
        }

        // 3. Determine overall 2D bounds in local meters.
        Clipper2Lib::Rect64 bounds64 = Clipper2Lib::GetBounds(unionedWalkable);
        double minX = static_cast<double>(bounds64.left) / kClipperScale;
        double minZ = static_cast<double>(bounds64.top) / kClipperScale;
        double maxX = static_cast<double>(bounds64.right) / kClipperScale;
        double maxZ = static_cast<double>(bounds64.bottom) / kClipperScale;

        if (input.BoundsMax.x > input.BoundsMin.x && input.BoundsMax.y > input.BoundsMin.y)
        {
            minX = (input.BoundsMin.x - origin2DX) * invScale;
            minZ = (input.BoundsMin.y - origin2DY) * invScale;
            maxX = (input.BoundsMax.x - origin2DX) * invScale;
            maxZ = (input.BoundsMax.y - origin2DY) * invScale;
        }

        const float tileWorldSize = std::max(profile.TileSizeMeters, 1.0f);
        outTileWorldSize = tileWorldSize;

        if (singleTileX == INT32_MIN || singleTileZ == INT32_MIN)
        {
            outGridOrigin[0] = static_cast<float>(std::floor(minX / tileWorldSize) * tileWorldSize);
            outGridOrigin[1] = planeY;
            outGridOrigin[2] = static_cast<float>(std::floor(minZ / tileWorldSize) * tileWorldSize);
        }

        const int32_t txStart = (singleTileX != INT32_MIN) ? singleTileX : static_cast<int32_t>(std::floor((minX - outGridOrigin[0]) / tileWorldSize));
        const int32_t txEnd   = (singleTileX != INT32_MIN) ? singleTileX : static_cast<int32_t>(std::floor((maxX - outGridOrigin[0]) / tileWorldSize));
        const int32_t tzStart = (singleTileZ != INT32_MIN) ? singleTileZ : static_cast<int32_t>(std::floor((minZ - outGridOrigin[2]) / tileWorldSize));
        const int32_t tzEnd   = (singleTileZ != INT32_MIN) ? singleTileZ : static_cast<int32_t>(std::floor((maxZ - outGridOrigin[2]) / tileWorldSize));

        // 4. For each tile, clip exact walkable polygons to tile rect, resolve PolyTree64 (outers + holes),
        //    triangulate, merge into convex Detour polys (<= 6 verts), and emit dtNavMesh tile bytes.
        for (int32_t tz = tzStart; tz <= tzEnd; ++tz)
        {
            for (int32_t tx = txStart; tx <= txEnd; ++tx)
            {
                const float tMinX = outGridOrigin[0] + static_cast<float>(tx) * tileWorldSize;
                const float tMinZ = outGridOrigin[2] + static_cast<float>(tz) * tileWorldSize;
                const float tMaxX = tMinX + tileWorldSize;
                const float tMaxZ = tMinZ + tileWorldSize;

                Clipper2Lib::Rect64 clipRect(
                    static_cast<int64_t>(std::llround(tMinX * kClipperScale)),
                    static_cast<int64_t>(std::llround(tMinZ * kClipperScale)),
                    static_cast<int64_t>(std::llround(tMaxX * kClipperScale)),
                    static_cast<int64_t>(std::llround(tMaxZ * kClipperScale)));

                Clipper2Lib::Paths64 tileClipped = Clipper2Lib::RectClip(clipRect, unionedWalkable);
                if (tileClipped.empty())
                    continue;

                // Execute Union into a PolyTree64 to obtain clean outer-ring -> hole parent-child hierarchy.
                Clipper2Lib::Clipper64 clipper;
                clipper.AddSubject(tileClipped);
                Clipper2Lib::PolyTree64 polyTree;
                Clipper2Lib::Paths64 openPaths;
                if (!clipper.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, polyTree, openPaths))
                    continue;

                std::vector<Tri2D> tris;
                TriangulatePolyPath(polyTree, tris);
                if (tris.empty())
                    continue;

                std::vector<uint8_t> tileBytes = BuildDetourTileFromTriangles2D(
                    tris, profile, tx, tz, tMinX, tMinZ, tMaxX, tMaxZ, planeY);
                if (!tileBytes.empty())
                {
                    BuiltNavTileData built;
                    built.Data = std::move(tileBytes);
                    built.Tx = tx;
                    built.Ty = tz;
                    built.Layer = 0;
                    builtTiles.push_back(std::move(built));
                }
            }
        }

        return builtTiles;
    }
}
