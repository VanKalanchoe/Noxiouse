#pragma once

#include "NoxCore/Reflection/TypeMeta.h"

namespace Nox
{
    class Entity;

    namespace ReflectionYaml
    {
        // Emits all non-transient reflected fields of `instance` into an already-open YAML map.
        void SerializeFields(YAML::Emitter& out, const TypeDesc& desc, const void* instance);

        // Reads reflected fields from `node` into `instance` (matching canonical Name and legacy Aliases;
        // missing keys preserve struct defaults; runs OnPostDeserialize if registered).
        void DeserializeFields(const YAML::Node& node, const TypeDesc& desc, void* instance);

        // If `entity` has component `desc`, writes `desc.Name: { ... }` to `out`. Returns true if written.
        bool SerializeComponent(YAML::Emitter& out, Entity entity, const TypeDesc& desc);

        // If `entityNode` contains `desc.Name`, adds/replaces the component on `entity` and deserializes it.
        bool DeserializeComponent(const YAML::Node& entityNode, Entity entity, const TypeDesc& desc);
    }
}
