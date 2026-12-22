#pragma once
// The maths of Camera 2D and Parallax 2D, apart from the scene (Tests/Sprite2DTests.inl runs it).

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Nox::Camera2DMath
{
    // The view's centre so that nothing outside min..max is seen; an area smaller than the view is centred in it. `halfView`: half of what
    // the camera shows, world units.
    inline glm::dvec2 KeepInside(const glm::dvec2& center, const glm::dvec2& halfView, const glm::dvec2& min, const glm::dvec2& max)
    {
        glm::dvec2 result = center;
        for (int axis = 0; axis < 2; ++axis)
        {
            const double low = min[axis] + halfView[axis], high = max[axis] - halfView[axis];
            result[axis] = low > high ? (min[axis] + max[axis]) * 0.5 : std::clamp(center[axis], low, high);
        }
        return result;
    }

    // Where the camera wants to be: the target may move `margin` world units from the centre before the camera follows.
    inline glm::dvec2 DragGoal(const glm::dvec2& position, const glm::dvec2& target, const glm::dvec2& margin)
    {
        glm::dvec2 goal = position;
        for (int axis = 0; axis < 2; ++axis)
        {
            const double away = target[axis] - position[axis];
            if (std::abs(away) > margin[axis])
                goal[axis] = target[axis] - std::copysign(margin[axis], away);
        }
        return goal;
    }

    // Exponential smoothing towards a goal that moved evenly from lastGoal to goal in this step (the exact solution of x' = speed * (goal - x)):
    // the same way at every frame rate, also behind a running player.
    inline glm::dvec2 Smooth(const glm::dvec2& position, const glm::dvec2& lastGoal, const glm::dvec2& goal, double speed, double seconds)
    {
        const double x = speed * seconds;
        if (x <= 0.0)
            return position;
        const double decay = std::exp(-x);
        const glm::dvec2 lag = (goal - lastGoal) / x;
        return goal - lag + (position - lastGoal + lag) * decay;
    }

    // Smooth noise -1..1 along time, another one for each lane.
    inline float ShakeNoise(float time, uint32_t lane)
    {
        const auto value = [lane](int32_t at)
        {
            uint32_t hash = static_cast<uint32_t>(at) * 0x9E3779B1u ^ lane * 0x85EBCA77u;
            hash = (hash ^ (hash >> 15)) * 0x2C1B3C6Du;
            hash = (hash ^ (hash >> 12)) * 0x297A2D39u;
            hash ^= hash >> 15;
            return static_cast<float>(hash >> 8) * (2.0f / 16777216.0f) - 1.0f;
        };
        const float cell = std::floor(time);
        const float t = time - cell;
        const float blend = t * t * (3.0f - 2.0f * t);
        const int32_t at = static_cast<int32_t>(cell);
        return value(at) + (value(at + 1) - value(at)) * blend;
    }

    // The centre moved so that the view's lower left corner is on a whole texel: every texel of a sprite covers the same screen pixels.
    inline glm::dvec2 SnapToTexels(const glm::dvec2& center, const glm::dvec2& halfView, double pixelsPerUnit)
    {
        if (pixelsPerUnit <= 0.0)
            return center;
        return glm::round((center - halfView) * pixelsPerUnit) / pixelsPerUnit + halfView;
    }

    // A parallax layer's place. `placed`: where it was put (how it looks with the camera at (0, 0)); on a repeating axis moved by whole
    // repeats to stay within half of one of the camera: with copies on both sides no jump can be seen, and nothing runs out.
    inline glm::dvec2 ParallaxPosition(const glm::dvec2& placed, const glm::dvec2& camera, const glm::dvec2& scrollScale, const glm::dvec2& offset,
                                       const glm::dvec2& repeat)
    {
        glm::dvec2 position = placed + camera * (1.0 - scrollScale) + offset;
        for (int axis = 0; axis < 2; ++axis)
            if (repeat[axis] > 0.0)
                position[axis] -= std::floor((position[axis] - camera[axis]) / repeat[axis] + 0.5) * repeat[axis];
        return position;
    }

    // Copies to each side that cover the view: the layer is within half a repeat of the camera, what is under it within one of the layer.
    inline int32_t RepeatCopies(double halfView, double repeat)
    {
        return repeat > 0.0 ? static_cast<int32_t>(std::clamp(std::ceil(halfView / repeat + 1.5), 1.0, 64.0)) : 0;
    }
}
