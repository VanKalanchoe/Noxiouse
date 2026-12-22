#include "PolygonDecompose.h"

#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <numeric>

namespace Nox
{
    namespace
    {
        constexpr size_t kMaxPoints = 8; // Box2D's B2_MAX_POLYGON_VERTICES

        double Cross(const glm::dvec2& a, const glm::dvec2& b, const glm::dvec2& c)
        {
            return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        }

        // Without repeated points and points on a straight line, counter-clockwise.
        std::vector<glm::dvec2> Clean(std::span<const glm::vec2> polygon, double& epsilon)
        {
            std::vector<glm::dvec2> points(polygon.begin(), polygon.end());
            glm::dvec2 low(DBL_MAX), high(-DBL_MAX);
            for (const glm::dvec2& p : points)
            {
                low = glm::min(low, p);
                high = glm::max(high, p);
            }
            if (points.size() < 3)
                return {};
            const double size = std::max(high.x - low.x, high.y - low.y);
            epsilon = size * size * 1e-7; // twice the area of a triangle that counts as flat
            const double same = size * 1e-6;
            for (bool changed = true; changed && points.size() >= 3;)
            {
                changed = false;
                for (size_t i = 0; i < points.size() && points.size() >= 3; ++i)
                {
                    const glm::dvec2& before = points[(i + points.size() - 1) % points.size()];
                    const glm::dvec2& after = points[(i + 1) % points.size()];
                    if (glm::length(points[i] - after) <= same || std::abs(Cross(before, points[i], after)) <= epsilon)
                    {
                        points.erase(points.begin() + static_cast<std::ptrdiff_t>(i));
                        changed = true;
                        --i;
                    }
                }
            }
            if (points.size() < 3)
                return {};
            double area = 0.0;
            for (size_t i = 0; i < points.size(); ++i)
            {
                const glm::dvec2& a = points[i];
                const glm::dvec2& b = points[(i + 1) % points.size()];
                area += a.x * b.y - a.y * b.x;
            }
            if (std::abs(area) <= epsilon)
                return {};
            if (area < 0.0)
                std::reverse(points.begin(), points.end());
            return points;
        }

        using Piece = std::vector<uint32_t>;

        std::vector<Piece> Triangulate(const std::vector<glm::dvec2>& points, double epsilon)
        {
            std::vector<uint32_t> left(points.size());
            std::iota(left.begin(), left.end(), 0u);
            std::vector<Piece> triangles;
            while (left.size() > 3)
            {
                size_t best = left.size();
                double bestQuality = -DBL_MAX;
                for (size_t i = 0; i < left.size(); ++i)
                {
                    const uint32_t a = left[(i + left.size() - 1) % left.size()], b = left[i], c = left[(i + 1) % left.size()];
                    const double area = Cross(points[a], points[b], points[c]);
                    if (area <= epsilon)
                        continue;
                    const bool holdsOther = std::any_of(left.begin(), left.end(), [&](uint32_t p)
                    {
                        // (points at the same place as a corner do not count: an outline touching itself)
                        if (p == a || p == b || p == c || points[p] == points[a] || points[p] == points[b] || points[p] == points[c])
                            return false;
                        return Cross(points[a], points[b], points[p]) >= -epsilon && Cross(points[b], points[c], points[p]) >= -epsilon
                            && Cross(points[c], points[a], points[p]) >= -epsilon;
                    });
                    if (holdsOther)
                        continue;
                    // The fattest ear: no slivers.
                    const double longest = std::max({ glm::length(points[a] - points[b]), glm::length(points[b] - points[c]),
                                                      glm::length(points[c] - points[a]) });
                    const double quality = area / (longest * longest);
                    if (quality > bestQuality)
                    {
                        bestQuality = quality;
                        best = i;
                    }
                }
                if (best == left.size())
                {
                    // No ear: flat corners left over, or an outline crossing itself. Drop the flattest corner and go on.
                    double flattest = DBL_MAX;
                    for (size_t i = 0; i < left.size(); ++i)
                    {
                        const double area = std::abs(Cross(points[left[(i + left.size() - 1) % left.size()]], points[left[i]],
                                                           points[left[(i + 1) % left.size()]]));
                        if (area < flattest)
                        {
                            flattest = area;
                            best = i;
                        }
                    }
                    left.erase(left.begin() + static_cast<std::ptrdiff_t>(best));
                    continue;
                }
                triangles.push_back({ left[(best + left.size() - 1) % left.size()], left[best], left[(best + 1) % left.size()] });
                left.erase(left.begin() + static_cast<std::ptrdiff_t>(best));
            }
            if (left.size() == 3 && Cross(points[left[0]], points[left[1]], points[left[2]]) > epsilon)
                triangles.push_back({ left[0], left[1], left[2] });
            return triangles;
        }

        bool IsConvex(const std::vector<glm::dvec2>& points, const Piece& piece, double epsilon)
        {
            for (size_t i = 0; i < piece.size(); ++i)
                if (Cross(points[piece[i]], points[piece[(i + 1) % piece.size()]], points[piece[(i + 2) % piece.size()]]) < -epsilon)
                    return false;
            return true;
        }

        Piece WithoutFlatPoints(const std::vector<glm::dvec2>& points, Piece piece, double epsilon)
        {
            for (size_t i = 0; i < piece.size() && piece.size() > 3;)
            {
                const double turn = Cross(points[piece[(i + piece.size() - 1) % piece.size()]], points[piece[i]], points[piece[(i + 1) % piece.size()]]);
                if (std::abs(turn) <= epsilon)
                    piece.erase(piece.begin() + static_cast<std::ptrdiff_t>(i));
                else
                    ++i;
            }
            return piece;
        }

        // The two joined over their common edge, empty when they have none.
        Piece Join(const Piece& a, const Piece& b)
        {
            for (size_t i = 0; i < a.size(); ++i)
                for (size_t j = 0; j < b.size(); ++j)
                    if (a[i] == b[(j + 1) % b.size()] && a[(i + 1) % a.size()] == b[j])
                    {
                        Piece joined;
                        for (size_t k = 1; k <= a.size(); ++k)
                            joined.push_back(a[(i + k) % a.size()]);
                        for (size_t k = 2; k < b.size(); ++k)
                            joined.push_back(b[(j + k) % b.size()]);
                        return joined;
                    }
            return {};
        }
    }

    std::vector<std::vector<glm::vec2>> DecomposeConvex(std::span<const glm::vec2> polygon)
    {
        double epsilon = 0.0;
        const std::vector<glm::dvec2> points = Clean(polygon, epsilon);
        if (points.empty())
            return {};

        Piece whole(points.size());
        std::iota(whole.begin(), whole.end(), 0u);
        std::vector<Piece> pieces;
        if (points.size() <= kMaxPoints && IsConvex(points, whole, epsilon))
            pieces.push_back(std::move(whole));
        else
        {
            // Join pieces while the result stays convex and small enough (Hertel-Mehlhorn). The merged outline keeps flat points while
            // merging: a neighbour's edge may end there.
            pieces = Triangulate(points, epsilon);
            for (bool merged = true; merged;)
            {
                merged = false;
                for (size_t i = 0; i < pieces.size(); ++i)
                    for (size_t j = i + 1; j < pieces.size(); ++j)
                    {
                        Piece joined = Join(pieces[i], pieces[j]);
                        if (joined.empty() || !IsConvex(points, joined, epsilon) || WithoutFlatPoints(points, joined, epsilon).size() > kMaxPoints)
                            continue;
                        pieces[i] = std::move(joined);
                        pieces.erase(pieces.begin() + static_cast<std::ptrdiff_t>(j));
                        --j;
                        merged = true;
                    }
            }
        }

        std::vector<std::vector<glm::vec2>> out;
        out.reserve(pieces.size());
        for (const Piece& piece : pieces)
        {
            std::vector<glm::vec2>& target = out.emplace_back();
            for (uint32_t index : WithoutFlatPoints(points, piece, epsilon))
                target.emplace_back(points[index]);
        }
        return out;
    }
}
