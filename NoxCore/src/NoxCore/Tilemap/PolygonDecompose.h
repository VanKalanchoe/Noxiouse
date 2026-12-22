#pragma once
#include <glm/glm.hpp>

#include <span>
#include <vector>

namespace Nox
{
    // Splits a simple polygon into convex pieces physics can use: counter-clockwise, at most 8 points each, few of them (triangles by
    // ear clipping, then merged over the edges they do not need: at most four times the fewest possible). Any winding; repeated and
    // collinear points are fine. Empty for a polygon without an area.
    std::vector<std::vector<glm::vec2>> DecomposeConvex(std::span<const glm::vec2> polygon);
}
