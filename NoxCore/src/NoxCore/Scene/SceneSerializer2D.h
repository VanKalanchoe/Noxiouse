#pragma once

namespace YAML { class Emitter; class Node; }

namespace Nox
{
    class Entity;

    // The 2D components in a scene / prefab file (called by SceneSerializer.cpp inside an entity's map): their reflected fields, and
    // what reflection has no kind for -- point lists and a tilemap's cells -- under keys of their own.
    void SerializeComponents2D(YAML::Emitter& out, Entity entity);
    void DeserializeComponents2D(const YAML::Node& node, Entity entity);
}
