#pragma once
// An entity's world matrix as its own and its parents' transforms are now. WorldTransformComponent is only right after the frame's Transform
// Propagation: a script that made or moved something this frame would read where it was before (a new entity: the origin).

#include "Entity.h"

namespace Nox
{
    inline glm::dmat4 ComposeWorldMatrix(Entity entity)
    {
        glm::dmat4 world(1.0);
        // (the depth bounds a hierarchy a broken file made a ring of)
        for (int depth = 0; entity && depth < 1024; ++depth, entity = entity.GetParent())
            if (entity.HasComponent<TransformComponent>())
                world = entity.GetComponent<TransformComponent>().GetTransform() * world;
        return world;
    }

    inline bool IsWorldTransformStale(Entity entity)
    {
        if (!entity.HasComponent<WorldTransformComponent>())
            return true;
        for (int depth = 0; entity && depth < 1024; ++depth, entity = entity.GetParent())
            if (entity.HasComponent<DirtyTransformComponent>() && entity.GetComponent<DirtyTransformComponent>().isDirty)
                return true;
        return false;
    }

    // Where it is shown: the propagated matrix (a Camera 2D's shake is only in there), or the composed one when something moved since.
    inline glm::dmat4 CurrentWorldMatrix(Entity entity)
    {
        return IsWorldTransformStale(entity) ? ComposeWorldMatrix(entity) : entity.GetComponent<WorldTransformComponent>().WorldMatrix;
    }

    // Before Entity::SetParent / SetWorldTransform, which work with the WorldTransformComponents. (It stays dirty: its children follow
    // in the next propagation.)
    inline void RefreshWorldMatrix(Entity entity)
    {
        if (entity && entity.HasComponent<WorldTransformComponent>())
            entity.GetComponent<WorldTransformComponent>().WorldMatrix = ComposeWorldMatrix(entity);
    }
}
