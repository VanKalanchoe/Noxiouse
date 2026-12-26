#pragma once

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

namespace Nox
{
    // The hands and the weapon of a first-person camera with a field of view of their own (Unreal's First Person Rendering: First Person
    // Field Of View / First Person Scale): the meshes marked First Person are reshaped around the camera before they are drawn, so every
    // pass (depth, motion vectors, ray tracing) sees the same thing. A narrower field of view makes them bigger and less stretched than
    // the wide world; a scale below 1 brings them closer to the eye without changing how big they look, so they do not reach into walls.
    // `camera` is the camera's world matrix without a scale; both fields of view are vertical, in radians.
    inline glm::dmat4 FirstPersonTransform(const glm::dmat4& camera, double worldFieldOfView, double fieldOfView, double scale)
    {
        const double depth = std::clamp(scale, 0.01, 1.0);
        const double wide = fieldOfView > 0.0 ? std::tan(worldFieldOfView * 0.5) / std::tan(fieldOfView * 0.5) : 1.0;
        glm::dmat4 shape(1.0);
        shape[0][0] = shape[1][1] = wide * depth;
        shape[2][2] = depth;
        glm::dmat4 rigid = camera; // (a camera's own scale is not a view's)
        for (int axis = 0; axis < 3; ++axis)
        {
            const double length = glm::length(glm::dvec3(rigid[axis]));
            if (length > 0.0)
                rigid[axis] /= length;
        }
        return rigid * shape * glm::inverse(rigid);
    }
}
