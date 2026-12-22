#include "TilemapCollision.h"

#include "PolygonDecompose.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <unordered_map>

namespace Nox
{
    namespace
    {
        // Everything is computed in whole numbers, 1/64 pixel from the chunk's first cell: edges of neighbouring tiles are then on
        // exactly the same line or not at all. (Isometric halves and hexagon quarters of a pixel fit too.)
        constexpr double kUnitsPerPixel = 64.0;
        using Point = glm::i64vec2;

        int64_t Cross(const Point& a, const Point& b) { return a.x * b.y - a.y * b.x; }
        int64_t Dot(const Point& a, const Point& b) { return a.x * b.x + a.y * b.y; }

        struct TileShapeEntry
        {
            std::vector<std::vector<Point>> Polygons; // counter-clockwise, from the cell's centre
            uint16_t Material = 0;
            bool OneWay = false;
            bool FullSquare = false; // the whole cell of a square grid
        };

        struct Edge
        {
            Point From{ 0 }, To{ 0 };
            uint16_t Material = 0;
            bool OneWay = false;
            bool Owned = false; // of a tile of this chunk, not of one beside it
        };

        // An edge on its line: Direction is reduced and has one sign per line, From / To are along it.
        struct LineEdge
        {
            Point Direction{ 0 };
            int64_t Offset = 0;
            int64_t Begin = 0, End = 0; // along Direction, multiplied by its squared length
            bool Backward = false;
            uint32_t Index = 0;
        };

        int64_t SignedArea2(const std::vector<Point>& polygon)
        {
            int64_t area = 0;
            for (size_t i = 0; i < polygon.size(); ++i)
                area += Cross(polygon[i], polygon[(i + 1) % polygon.size()]);
            return area;
        }

        std::vector<Point> ToUnits(const std::vector<glm::vec2>& polygon)
        {
            std::vector<Point> out;
            for (const glm::vec2& point : polygon)
            {
                const Point units(std::llround(point.x * kUnitsPerPixel), std::llround(point.y * kUnitsPerPixel));
                if (out.empty() || out.back() != units)
                    out.push_back(units);
            }
            while (out.size() > 1 && out.front() == out.back())
                out.pop_back();
            if (out.size() < 3)
                return {};
            const int64_t area = SignedArea2(out);
            if (area == 0)
                return {};
            if (area < 0)
                std::reverse(out.begin(), out.end());
            return out;
        }

        bool FacesUp(const Edge& edge) // its free side, to the right of its direction, is up rather than sideways
        {
            const Point d = edge.To - edge.From;
            return d.x < 0 && -d.x > std::abs(d.y);
        }

        // The edges that are left when those shared by two tiles are taken away, cut where only a part is shared.
        std::vector<Edge> RemoveInnerEdges(const std::vector<Edge>& edges)
        {
            std::vector<LineEdge> lines;
            lines.reserve(edges.size());
            for (uint32_t i = 0; i < edges.size(); ++i)
            {
                Point d = edges[i].To - edges[i].From;
                d /= std::gcd(std::abs(d.x), std::abs(d.y));
                const bool backward = d.x < 0 || (d.x == 0 && d.y < 0);
                if (backward)
                    d = -d;
                const int64_t a = Dot(d, edges[i].From), b = Dot(d, edges[i].To);
                lines.push_back({ d, Cross(d, edges[i].From), std::min(a, b), std::max(a, b), backward, i });
            }
            std::sort(lines.begin(), lines.end(), [](const LineEdge& a, const LineEdge& b)
            {
                if (a.Direction.x != b.Direction.x) return a.Direction.x < b.Direction.x;
                if (a.Direction.y != b.Direction.y) return a.Direction.y < b.Direction.y;
                if (a.Offset != b.Offset) return a.Offset < b.Offset;
                if (a.Begin != b.Begin) return a.Begin < b.Begin;
                return a.Index < b.Index;
            });

            std::vector<Edge> out;
            std::vector<int64_t> cuts;
            std::vector<const LineEdge*> active;
            for (size_t begin = 0; begin < lines.size();)
            {
                size_t end = begin;
                while (end < lines.size() && lines[end].Direction == lines[begin].Direction && lines[end].Offset == lines[begin].Offset)
                    ++end;
                cuts.clear();
                for (size_t i = begin; i < end; ++i)
                {
                    cuts.push_back(lines[i].Begin);
                    cuts.push_back(lines[i].End);
                }
                std::sort(cuts.begin(), cuts.end());
                cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
                active.clear();
                size_t next = begin;
                for (size_t c = 0; c + 1 < cuts.size(); ++c)
                {
                    std::erase_if(active, [&](const LineEdge* line) { return line->End <= cuts[c]; });
                    for (; next < end && lines[next].Begin <= cuts[c]; ++next)
                        active.push_back(&lines[next]);
                    // The solid and the one-way side of either direction; tiles lying over each other count once.
                    const Edge* found[2][2] = {};
                    for (const LineEdge* line : active)
                    {
                        const Edge& edge = edges[line->Index];
                        const Edge*& slot = found[line->Backward][edge.OneWay];
                        if (!slot || (edge.Owned && !slot->Owned))
                            slot = &edge;
                    }
                    const Point d = lines[begin].Direction;
                    const int64_t square = Dot(d, d);
                    // d * t / |d|^2 plus the line's distance from the origin; both ends are whole points of an edge.
                    const auto at = [&](int64_t t)
                    { return Point((d.x * t - d.y * lines[begin].Offset) / square, (d.y * t + d.x * lines[begin].Offset) / square); };
                    for (int backward = 0; backward < 2; ++backward)
                        for (int oneWay = 0; oneWay < 2; ++oneWay)
                        {
                            const Edge* edge = found[backward][oneWay];
                            if (!edge)
                                continue;
                            // A solid tile on the other side hides it. A platform never hides a floor or another platform: every
                            // one of a stack of platforms can be stood on.
                            if (found[!backward][0] || (oneWay && found[backward][0]))
                                continue;
                            Edge piece = *edge;
                            piece.From = at(backward ? cuts[c + 1] : cuts[c]);
                            piece.To = at(backward ? cuts[c] : cuts[c + 1]);
                            out.push_back(piece);
                        }
                }
                begin = end;
            }
            return out;
        }

        struct Links
        {
            std::vector<int32_t> Next, Before;
        };

        struct PointHash
        {
            size_t operator()(const Point& p) const
            { return static_cast<size_t>((static_cast<uint64_t>(p.x) * 0x9E3779B97F4A7C15ull) ^ (static_cast<uint64_t>(p.y) * 0xC2B2AE3D27D4EB4Full)); }
        };

        // Which edge follows which. Where two tiles touch at a corner only, each outline stays with its own tile.
        Links LinkEdges(const std::vector<Edge>& edges, bool oneWay)
        {
            Links links{ std::vector<int32_t>(edges.size(), -1), std::vector<int32_t>(edges.size(), -1) };
            std::unordered_multimap<Point, uint32_t, PointHash> starts;
            for (uint32_t i = 0; i < edges.size(); ++i)
                if (edges[i].OneWay == oneWay)
                    starts.emplace(edges[i].From, i);
            for (uint32_t i = 0; i < edges.size(); ++i)
            {
                if (edges[i].OneWay != oneWay)
                    continue;
                const auto [first, last] = starts.equal_range(edges[i].To);
                const Point in = edges[i].To - edges[i].From;
                double bestTurn = -10.0;
                for (auto it = first; it != last; ++it)
                {
                    if (links.Before[it->second] >= 0 || it->second == i)
                        continue;
                    const Point way = edges[it->second].To - edges[it->second].From;
                    const double turn = std::atan2(static_cast<double>(Cross(in, way)), static_cast<double>(Dot(in, way)));
                    if (turn > bestTurn && turn < 3.1415)
                    {
                        bestTurn = turn;
                        links.Next[i] = static_cast<int32_t>(it->second);
                    }
                }
                if (links.Next[i] >= 0)
                    links.Before[static_cast<size_t>(links.Next[i])] = static_cast<int32_t>(i);
            }
            return links;
        }

        class Builder
        {
        public:
            Builder(const TilemapData& data, const TileSetData& tileSet, const TileGrid& grid, glm::ivec2 chunk, bool occluders)
                : m_Data(data), m_TileSet(tileSet), m_Pixels(tileSet.Shape, tileSet.Layout, glm::vec2(glm::max(tileSet.TileSize, glm::ivec2(1)))),
                  m_Scale(glm::dvec2(grid.CellSize) / glm::dvec2(m_Pixels.CellSize) / kUnitsPerPixel), m_First(chunk * TilemapData::kChunkSize),
                  m_Occluders(occluders)
            {
                m_Origin = m_Pixels.CellToLocal(m_First);
            }

            std::vector<Edge> CollectEdges()
            {
                std::vector<Edge> edges;
                const int32_t size = TilemapData::kChunkSize;
                const auto add = [&](glm::ivec2 cell, bool owned)
                {
                    const TileShapeEntry* shape = GetShape(m_Data.Get(cell));
                    if (!shape)
                        return;
                    const Point center = CenterOf(cell);
                    for (const std::vector<Point>& polygon : shape->Polygons)
                        for (size_t i = 0; i < polygon.size(); ++i)
                            edges.push_back({ center + polygon[i], center + polygon[(i + 1) % polygon.size()], shape->Material, shape->OneWay, owned });
                };
                for (int32_t y = 0; y < size; ++y)
                    for (int32_t x = 0; x < size; ++x)
                        add(m_First + glm::ivec2(x, y), true);
                if (edges.empty())
                    return edges;
                // The cells around the chunk: their sides hide the chunk's, and show how its outlines go on.
                for (const glm::ivec2& cell : GetRing())
                    add(cell, false);
                return edges;
            }

            void AddOutlines(TileCollisionMesh& mesh)
            {
                std::vector<Edge> edges = RemoveInnerEdges(CollectEdges());
                std::erase_if(edges, [](const Edge& edge) { return edge.OneWay && !FacesUp(edge); });
                Links solid = LinkEdges(edges, false);
                const Links platforms = LinkEdges(edges, true);
                for (size_t i = 0; i < edges.size(); ++i)
                    if (edges[i].OneWay)
                    {
                        solid.Next[i] = platforms.Next[i];
                        solid.Before[i] = platforms.Before[i];
                    }
                JoinPlatforms(edges, solid);
                AddRuns(edges, solid, mesh);
            }

            void AddSolids(TileCollisionMesh& mesh)
            {
                constexpr int32_t size = TilemapData::kChunkSize;
                const auto shapeAt = [&](int32_t x, int32_t y)
                {
                    const TileShapeEntry* shape = GetShape(m_Data.Get(m_First + glm::ivec2(x, y)));
                    return shape && !shape->OneWay ? shape : nullptr;
                };
                std::array<bool, size * size> done{};
                for (int32_t y = 0; y < size; ++y)
                    for (int32_t x = 0; x < size; ++x)
                    {
                        const TileShapeEntry* shape = shapeAt(x, y);
                        if (!shape || done[y * size + x])
                            continue;
                        const Point center = CenterOf(m_First + glm::ivec2(x, y));
                        if (!shape->FullSquare)
                        {
                            for (const std::vector<Point>& polygon : shape->Polygons)
                            {
                                std::vector<glm::vec2> points;
                                for (const Point& point : polygon)
                                    points.push_back(ToLocal(center + point));
                                for (std::vector<glm::vec2>& piece : DecomposeConvex(points))
                                    mesh.Solids.push_back({ std::move(piece), shape->Material });
                            }
                            continue;
                        }
                        // As wide as it goes, then as high as the whole width goes.
                        const auto same = [&](int32_t cx, int32_t cy)
                        {
                            const TileShapeEntry* other = shapeAt(cx, cy);
                            return other && other->FullSquare && other->Material == shape->Material && !done[cy * size + cx];
                        };
                        int32_t width = 1, height = 1;
                        while (x + width < size && same(x + width, y))
                            ++width;
                        for (bool whole = true; whole && y + height < size;)
                        {
                            for (int32_t i = 0; i < width && whole; ++i)
                                whole = same(x + i, y + height);
                            height += whole ? 1 : 0;
                        }
                        for (int32_t row = 0; row < height; ++row)
                            for (int32_t i = 0; i < width; ++i)
                                done[(y + row) * size + x + i] = true;
                        const Point low = center + shape->Polygons.front()[0];
                        const Point high = CenterOf(m_First + glm::ivec2(x + width - 1, y + height - 1)) + shape->Polygons.front()[2];
                        mesh.Solids.push_back({ { ToLocal(low), ToLocal({ high.x, low.y }), ToLocal(high), ToLocal({ low.x, high.y }) }, shape->Material });
                    }
            }

            glm::vec2 ToLocal(const Point& point) const
            {
                return glm::vec2((m_Origin * kUnitsPerPixel + glm::dvec2(point)) * m_Scale);
            }

            std::vector<TileCollisionMesh::Material> Materials;

        private:
            Point CenterOf(glm::ivec2 cell) const
            {
                const glm::dvec2 offset = (m_Pixels.CellToLocal(cell) - m_Origin) * kUnitsPerPixel;
                return { std::llround(offset.x), std::llround(offset.y) };
            }

            std::vector<glm::ivec2> GetRing() const
            {
                std::vector<glm::ivec2> ring;
                const int32_t size = TilemapData::kChunkSize;
                // (every layout's neighbours are at most two cell numbers away)
                const int32_t reach = m_Pixels.Shape == TileShape::Square ? 1 : 2;
                for (int32_t y = -reach; y < size + reach; ++y)
                    for (int32_t x = -reach; x < size + reach; ++x)
                        if (x < 0 || y < 0 || x >= size || y >= size)
                            ring.push_back(m_First + glm::ivec2(x, y));
                return ring;
            }

            const TileShapeEntry* GetShape(TileCell cell)
            {
                if (cell.IsEmpty())
                    return nullptr;
                const uint64_t key = static_cast<uint64_t>(cell.Id) << 8 | cell.Flags;
                auto [it, added] = m_Shapes.try_emplace(key);
                TileShapeEntry& shape = it->second;
                if (added)
                {
                    const TileInfo* info = m_TileSet.GetInfo(cell.Id);
                    const bool blocks = info && (m_Occluders ? info->Occluder : info->Collision != TileCollision::None);
                    if (blocks)
                    {
                        shape.OneWay = !m_Occluders && info->OneWay;
                        shape.FullSquare = info->Collision == TileCollision::Full && m_Pixels.Shape == TileShape::Square;
                        std::vector<std::vector<glm::vec2>> polygons = GetTilePolygons(m_TileSet, *info, cell.Flags);
                        if (m_Occluders && polygons.empty())
                            polygons.push_back(m_Pixels.GetOutline());
                        for (const std::vector<glm::vec2>& polygon : polygons)
                            if (std::vector<Point> points = ToUnits(polygon); !points.empty())
                                shape.Polygons.push_back(std::move(points));
                        const TileCollisionMesh::Material material{ info->Friction, info->Restitution };
                        auto found = std::find(Materials.begin(), Materials.end(), material);
                        if (found == Materials.end())
                            found = Materials.insert(Materials.end(), material);
                        shape.Material = static_cast<uint16_t>(found - Materials.begin());
                    }
                }
                return shape.Polygons.empty() ? nullptr : &shape;
            }

            // Where a platform (one-way) is flush with a solid floor, the floor goes on into the platform; the solid tile's side below
            // starts a little lower, or a body crossing from the platform would catch on its top end.
            void JoinPlatforms(std::vector<Edge>& edges, Links& links)
            {
                const int64_t trim = std::max<int64_t>(std::llround(m_Pixels.CellSize.y * kUnitsPerPixel / 16.0), 1);
                const auto shorten = [&](Point& moved, const Point& other)
                {
                    const glm::dvec2 way = glm::dvec2(other - moved);
                    const double length = glm::length(way);
                    if (length <= 2.0 * static_cast<double>(trim))
                        return;
                    moved += Point(glm::round(way / length * static_cast<double>(trim)));
                };
                std::unordered_multimap<Point, uint32_t, PointHash> starts, ends;
                for (uint32_t i = 0; i < edges.size(); ++i)
                    if (edges[i].OneWay)
                    {
                        if (links.Before[i] < 0)
                            starts.emplace(edges[i].From, i);
                        if (links.Next[i] < 0)
                            ends.emplace(edges[i].To, i);
                    }
                if (starts.empty() && ends.empty())
                    return;
                for (uint32_t i = 0; i < edges.size(); ++i)
                {
                    if (edges[i].OneWay || !FacesUp(edges[i]))
                        continue;
                    if (const auto it = ends.find(edges[i].From); it != ends.end()) // a platform to the right of the floor
                    {
                        if (const int32_t side = links.Before[i]; side >= 0 && !FacesUp(edges[side]))
                        {
                            m_Ghosts[side].second = edges[side].To;
                            m_HasGhost[side] |= 2;
                            shorten(edges[side].To, edges[side].From);
                            links.Next[side] = -1;
                            links.Before[i] = static_cast<int32_t>(it->second);
                            links.Next[it->second] = static_cast<int32_t>(i);
                        }
                    }
                    if (const auto it = starts.find(edges[i].To); it != starts.end()) // and to the left
                    {
                        if (const int32_t side = links.Next[i]; side >= 0 && !FacesUp(edges[side]))
                        {
                            m_Ghosts[side].first = edges[side].From;
                            m_HasGhost[side] |= 1;
                            shorten(edges[side].From, edges[side].To);
                            links.Before[side] = -1;
                            links.Next[i] = static_cast<int32_t>(it->second);
                            links.Before[it->second] = static_cast<int32_t>(i);
                        }
                    }
                }
            }

            void AddRuns(const std::vector<Edge>& edges, const Links& links, TileCollisionMesh& mesh)
            {
                std::vector<bool> used(edges.size(), false);
                const auto follows = [&](int32_t a, int32_t b) // b in one outline with a
                { return a >= 0 && b >= 0 && edges[a].Owned && edges[b].Owned && edges[a].OneWay == edges[b].OneWay; };
                for (uint32_t start = 0; start < edges.size(); ++start)
                {
                    if (used[start] || !edges[start].Owned)
                        continue;
                    // Back to where the outline begins, or once around.
                    int32_t first = static_cast<int32_t>(start);
                    bool loop = false;
                    while (follows(links.Before[first], first))
                    {
                        first = links.Before[first];
                        if (first == static_cast<int32_t>(start))
                        {
                            loop = true;
                            break;
                        }
                    }
                    std::vector<uint32_t> run;
                    for (int32_t at = first;;)
                    {
                        run.push_back(static_cast<uint32_t>(at));
                        used[at] = true;
                        const int32_t next = links.Next[at];
                        if (!follows(at, next) || next == first)
                            break;
                        at = next;
                    }

                    // One edge for all that lie on one line.
                    struct Joined
                    {
                        Point From, To;
                        uint16_t Material;
                    };
                    const auto straight = [](const Point& a, const Point& b, const Point& c)
                    { return Cross(b - a, c - b) == 0 && Dot(b - a, c - b) > 0; };
                    std::vector<Joined> joined;
                    for (uint32_t index : run)
                    {
                        const Edge& edge = edges[index];
                        if (!joined.empty() && joined.back().Material == edge.Material && straight(joined.back().From, joined.back().To, edge.To))
                            joined.back().To = edge.To;
                        else
                            joined.push_back({ edge.From, edge.To, edge.Material });
                    }
                    if (loop && joined.size() > 3 && joined.front().Material == joined.back().Material
                        && straight(joined.back().From, joined.back().To, joined.front().To))
                    {
                        joined.front().From = joined.back().From;
                        joined.pop_back();
                    }

                    TileCollisionMesh::Outline outline;
                    outline.Loop = loop;
                    outline.OneWay = edges[first].OneWay;
                    for (const Joined& edge : joined)
                    {
                        outline.Points.push_back(ToLocal(edge.From));
                        outline.Materials.push_back(edge.Material);
                    }
                    if (!loop)
                    {
                        outline.Points.push_back(ToLocal(joined.back().To));
                        outline.Before = ToLocal(Ghost(edges, links.Before[first], first, true));
                        outline.After = ToLocal(Ghost(edges, links.Next[run.back()], static_cast<int32_t>(run.back()), false));
                    }
                    mesh.Outlines.push_back(std::move(outline));
                }
            }

            // The point an open outline goes on to: along the linked edge, or around the corner when nothing is linked.
            Point Ghost(const std::vector<Edge>& edges, int32_t linked, int32_t own, bool before) const
            {
                if (linked >= 0)
                    return before ? edges[linked].From : edges[linked].To;
                if (const auto it = m_HasGhost.find(own); it != m_HasGhost.end() && (it->second & (before ? 1 : 2)))
                    return before ? m_Ghosts.at(own).first : m_Ghosts.at(own).second;
                // A platform's end: the outline turns down there, away from the free side.
                const Edge& edge = edges[own];
                const Point d = edge.To - edge.From;
                const Point inwards(-d.y, d.x);
                return (before ? edge.From : edge.To) + inwards;
            }

            const TilemapData& m_Data;
            const TileSetData& m_TileSet;
            TileGrid m_Pixels; // the grid with a pixel as its unit
            glm::dvec2 m_Scale; // local units per 1/64 pixel
            glm::ivec2 m_First;
            glm::dvec2 m_Origin{ 0.0 }; // the first cell's centre, pixels
            bool m_Occluders = false;
            std::unordered_map<uint64_t, TileShapeEntry> m_Shapes;
            std::unordered_map<int32_t, std::pair<Point, Point>> m_Ghosts;
            std::unordered_map<int32_t, int32_t> m_HasGhost;
        };
    }

    std::vector<std::vector<glm::vec2>> GetTilePolygons(const TileSetData& tileSet, const TileInfo& info, uint8_t flags)
    {
        std::vector<std::vector<glm::vec2>> polygons;
        if (info.Collision == TileCollision::Full) // (the cell stays the cell, however its picture is turned)
            return { TileGrid(tileSet.Shape, tileSet.Layout, glm::vec2(glm::max(tileSet.TileSize, glm::ivec2(1)))).GetOutline() };
        if (info.Collision != TileCollision::Polygon)
            return polygons;
        polygons = info.Polygons;
        for (std::vector<glm::vec2>& polygon : polygons)
            for (glm::vec2& point : polygon)
            {
                if (flags & TileCell::kTranspose)
                    point = { -point.y, -point.x };
                if (flags & TileCell::kFlipH)
                    point.x = -point.x;
                if (flags & TileCell::kFlipV)
                    point.y = -point.y;
            }
        return polygons;
    }

    TileCollisionMesh BuildTileCollision(const TilemapData& data, const TileSetData& tileSet, const TileGrid& grid, glm::ivec2 chunk)
    {
        TileCollisionMesh mesh;
        if (!data.GetChunks().contains(chunk))
            return mesh;
        Builder builder(data, tileSet, grid, chunk, false);
        builder.AddOutlines(mesh);
        builder.AddSolids(mesh);
        mesh.Materials = std::move(builder.Materials);
        return mesh;
    }

    std::vector<glm::vec4> BuildTileOccluders(const TilemapData& data, const TileSetData& tileSet, const TileGrid& grid, glm::ivec2 chunk)
    {
        std::vector<glm::vec4> segments;
        if (!data.GetChunks().contains(chunk))
            return segments;
        Builder builder(data, tileSet, grid, chunk, true);
        TileCollisionMesh mesh;
        builder.AddOutlines(mesh);
        for (const TileCollisionMesh::Outline& outline : mesh.Outlines)
            for (size_t i = 0; i < outline.Materials.size(); ++i)
                segments.emplace_back(outline.Points[i], outline.Points[(i + 1) % outline.Points.size()]);
        return segments;
    }
}
