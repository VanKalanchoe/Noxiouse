#include "ReflectionBinary.h"

#include <cstring>

namespace Nox::ReflectionBinary
{
    namespace
    {
        constexpr uint32_t kBinaryMagic = 0x3142584Eu; // "NXB1"

        template <typename T>
        void AppendPod(std::vector<uint8_t>& out, const T& value)
        {
            const size_t offset = out.size();
            out.resize(offset + sizeof(T));
            std::memcpy(out.data() + offset, &value, sizeof(T));
        }

        void AppendBytes(std::vector<uint8_t>& out, const void* src, size_t len)
        {
            if (len == 0)
                return;
            const size_t offset = out.size();
            out.resize(offset + len);
            std::memcpy(out.data() + offset, src, len);
        }

        struct Reader
        {
            const uint8_t* Data = nullptr;
            size_t Size = 0;
            size_t Pos = 0;

            bool CanRead(size_t n) const noexcept { return n <= Size && Pos <= Size - n; }

            template <typename T>
            bool ReadPod(T& out) noexcept
            {
                if (!CanRead(sizeof(T)))
                    return false;
                std::memcpy(&out, Data + Pos, sizeof(T));
                Pos += sizeof(T);
                return true;
            }

            bool Skip(size_t n) noexcept
            {
                if (!CanRead(n))
                    return false;
                Pos += n;
                return true;
            }
        };

        int64_t ReadEnumRaw(const FieldDesc& field, const void* instance)
        {
            if (field.Size == 1)      return static_cast<int64_t>(field.ConstRef<uint8_t>(instance));
            if (field.Size == 2)      return static_cast<int64_t>(field.ConstRef<uint16_t>(instance));
            if (field.Size == 4)      return static_cast<int64_t>(field.ConstRef<int32_t>(instance));
            if (field.Size == 8)      return field.ConstRef<int64_t>(instance);
            return 0;
        }

        void WriteEnumRaw(const FieldDesc& field, void* instance, int64_t val)
        {
            if (field.Size == 1)      field.Ref<uint8_t>(instance) = static_cast<uint8_t>(val);
            else if (field.Size == 2) field.Ref<uint16_t>(instance) = static_cast<uint16_t>(val);
            else if (field.Size == 4) field.Ref<int32_t>(instance) = static_cast<int32_t>(val);
            else if (field.Size == 8) field.Ref<int64_t>(instance) = val;
        }

        void CollectSerializableFields(const TypeDesc& desc, const void* instance,
                                       std::vector<std::pair<const FieldDesc*, const void*>>& out)
        {
            for (const FieldDesc& field : desc.Fields)
            {
                if (field.HasFlag(FieldFlags::Transient))
                    continue;
                if (field.Kind == FieldKind::Struct && field.HasFlag(FieldFlags::FlattenStruct))
                {
                    if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId))
                        CollectSerializableFields(*nested, field.ConstPtr(instance), out);
                    continue;
                }
                out.emplace_back(&field, instance);
            }
        }

        bool FindFieldById(const TypeDesc& desc, void* instance, uint64_t fieldId,
                           const FieldDesc*& outField, void*& outInstance)
        {
            for (const FieldDesc& field : desc.Fields)
            {
                if (field.HasFlag(FieldFlags::Transient))
                    continue;
                if (field.Kind == FieldKind::Struct && field.HasFlag(FieldFlags::FlattenStruct))
                {
                    if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId))
                    {
                        if (FindFieldById(*nested, field.Ptr(instance), fieldId, outField, outInstance))
                            return true;
                    }
                    continue;
                }
                if (HashTypeName(field.Name) == fieldId)
                {
                    outField = &field;
                    outInstance = instance;
                    return true;
                }
                for (const std::string& alias : field.Aliases)
                {
                    if (HashTypeName(alias) == fieldId)
                    {
                        outField = &field;
                        outInstance = instance;
                        return true;
                    }
                }
            }
            return false;
        }
    }

    bool SerializeFields(std::vector<uint8_t>& out, const TypeDesc& desc, const void* instance)
    {
        if (!instance)
            return false;

        std::vector<std::pair<const FieldDesc*, const void*>> entries;
        entries.reserve(desc.Fields.size());
        CollectSerializableFields(desc, instance, entries);

        AppendPod(out, kBinaryMagic);
        AppendPod(out, desc.SchemaVersion);
        AppendPod(out, desc.Id);
        AppendPod(out, static_cast<uint32_t>(entries.size()));

        std::vector<uint8_t> scratch;
        for (const auto& [field, owner] : entries)
        {
            const uint64_t fieldId = HashTypeName(field->Name);
            const uint8_t kind = static_cast<uint8_t>(field->Kind);
            AppendPod(out, fieldId);
            AppendPod(out, kind);

            if (field->Kind == FieldKind::String)
            {
                const auto& str = field->ConstRef<std::string>(owner);
                const uint32_t len = static_cast<uint32_t>(str.size());
                AppendPod(out, len);
                AppendBytes(out, str.data(), len);
            }
            else if (field->Kind == FieldKind::Enum)
            {
                const int64_t raw = ReadEnumRaw(*field, owner);
                const uint32_t len = static_cast<uint32_t>(sizeof(int64_t));
                AppendPod(out, len);
                AppendPod(out, raw);
            }
            else if (field->Kind == FieldKind::AssetHandle)
            {
                const uint64_t h = static_cast<uint64_t>(field->ConstRef<AssetHandle>(owner));
                const uint32_t len = static_cast<uint32_t>(sizeof(uint64_t));
                AppendPod(out, len);
                AppendPod(out, h);
            }
            else if (field->Kind == FieldKind::EntityUUID)
            {
                const uint64_t id = static_cast<uint64_t>(field->ConstRef<UUID>(owner));
                const uint32_t len = static_cast<uint32_t>(sizeof(uint64_t));
                AppendPod(out, len);
                AppendPod(out, id);
            }
            else if (field->Kind == FieldKind::Struct)
            {
                scratch.clear();
                if (const TypeDesc* nested = TypeRegistry::Get().FindById(field->NestedTypeId))
                    SerializeFields(scratch, *nested, field->ConstPtr(owner));
                const uint32_t len = static_cast<uint32_t>(scratch.size());
                AppendPod(out, len);
                AppendBytes(out, scratch.data(), len);
            }
            else
            {
                const uint32_t len = field->Size;
                AppendPod(out, len);
                AppendBytes(out, field->ConstPtr(owner), len);
            }
        }
        return true;
    }

    bool DeserializeFields(const uint8_t* data, size_t size, const TypeDesc& desc, void* instance)
    {
        if (!data || !instance)
            return false;

        Reader r{ data, size, 0 };
        uint32_t magic = 0;
        uint32_t schemaVersion = 0;
        uint64_t typeId = 0;
        uint32_t fieldCount = 0;
        if (!r.ReadPod(magic) || magic != kBinaryMagic)
            return false;
        if (!r.ReadPod(schemaVersion) || !r.ReadPod(typeId) || typeId != desc.Id || !r.ReadPod(fieldCount))
            return false;

        for (uint32_t i = 0; i < fieldCount; ++i)
        {
            uint64_t fieldId = 0;
            uint8_t kindRaw = 0;
            uint32_t byteLen = 0;
            if (!r.ReadPod(fieldId) || !r.ReadPod(kindRaw) || !r.ReadPod(byteLen) || !r.CanRead(byteLen))
                return false;

            const size_t payloadPos = r.Pos;
            const FieldDesc* field = nullptr;
            void* owner = nullptr;
            const FieldKind kind = static_cast<FieldKind>(kindRaw);

            if (FindFieldById(desc, instance, fieldId, field, owner) && field->Kind == kind)
            {
                if (kind == FieldKind::String)
                {
                    field->Ref<std::string>(owner).assign(reinterpret_cast<const char*>(r.Data + payloadPos), byteLen);
                }
                else if (kind == FieldKind::Enum && byteLen == sizeof(int64_t))
                {
                    int64_t val = 0;
                    std::memcpy(&val, r.Data + payloadPos, sizeof(int64_t));
                    WriteEnumRaw(*field, owner, val);
                }
                else if (kind == FieldKind::AssetHandle && byteLen == sizeof(uint64_t))
                {
                    uint64_t h = 0;
                    std::memcpy(&h, r.Data + payloadPos, sizeof(uint64_t));
                    field->Ref<AssetHandle>(owner) = AssetHandle(h);
                }
                else if (kind == FieldKind::EntityUUID && byteLen == sizeof(uint64_t))
                {
                    uint64_t id = 0;
                    std::memcpy(&id, r.Data + payloadPos, sizeof(uint64_t));
                    field->Ref<UUID>(owner) = UUID(id);
                }
                else if (kind == FieldKind::Struct)
                {
                    if (const TypeDesc* nested = TypeRegistry::Get().FindById(field->NestedTypeId))
                        DeserializeFields(r.Data + payloadPos, byteLen, *nested, field->Ptr(owner));
                }
                else if (byteLen == field->Size)
                {
                    std::memcpy(field->Ptr(owner), r.Data + payloadPos, byteLen);
                }
            }

            r.Pos = payloadPos + byteLen;
        }
        return true;
    }
}
