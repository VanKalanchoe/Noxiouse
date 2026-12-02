#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "NoxCore/Reflection/TypeMeta.h"

namespace Nox::ReflectionBinary
{
    // Schema-resilient binary serialization for any reflected TypeDesc.
    // Fields are tagged by stable 64-bit FNV-1a FieldId + FieldKind + ByteLength so added, removed,
    // or reordered fields never corrupt binary payloads (cooked world cells, binary scenes, net snapshots).
    bool SerializeFields(std::vector<uint8_t>& out, const TypeDesc& desc, const void* instance);

    // Reads a binary block produced by SerializeFields into `instance` (matching canonical Name and Aliases;
    // unknown fields are safely skipped; missing fields keep struct defaults).
    bool DeserializeFields(const uint8_t* data, size_t size, const TypeDesc& desc, void* instance);

    inline bool DeserializeFields(const std::vector<uint8_t>& data, const TypeDesc& desc, void* instance)
    {
        return DeserializeFields(data.data(), data.size(), desc, instance);
    }
}
