#include "ReflectionYaml.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <mutex>
#include <unordered_set>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Scene/Entity.h"

namespace Nox::ReflectionYaml
{
    namespace
    {
        const YAML::Node LookupFieldNode(const YAML::Node& mapNode, const FieldDesc& field)
        {
            if (auto direct = mapNode[field.Name])
                return direct;
            for (const auto& alias : field.Aliases)
            {
                if (auto legacy = mapNode[alias])
                    return legacy;
            }
            return YAML::Node{};
        }

        void EmitFieldValue(YAML::Emitter& out, const FieldDesc& field, const void* instance)
        {
            switch (field.Kind)
            {
            case FieldKind::Bool:
                out << field.ConstRef<bool>(instance);
                break;
            case FieldKind::UInt16:
                out << field.ConstRef<uint16_t>(instance);
                break;
            case FieldKind::Int32:
                out << field.ConstRef<int32_t>(instance);
                break;
            case FieldKind::UInt32:
                out << field.ConstRef<uint32_t>(instance);
                break;
            case FieldKind::Int64:
                out << field.ConstRef<int64_t>(instance);
                break;
            case FieldKind::UInt64:
                out << field.ConstRef<uint64_t>(instance);
                break;
            case FieldKind::Float:
                out << field.ConstRef<float>(instance);
                break;
            case FieldKind::Double:
                out << field.ConstRef<double>(instance);
                break;
            case FieldKind::Vec2:
            {
                const auto& v = field.ConstRef<glm::vec2>(instance);
                out << YAML::Flow << YAML::BeginSeq << v.x << v.y << YAML::EndSeq;
                break;
            }
            case FieldKind::Vec3:
            case FieldKind::Color3:
            {
                const auto& v = field.ConstRef<glm::vec3>(instance);
                out << YAML::Flow << YAML::BeginSeq << v.x << v.y << v.z << YAML::EndSeq;
                break;
            }
            case FieldKind::Vec4:
            case FieldKind::Color4:
            {
                const auto& v = field.ConstRef<glm::vec4>(instance);
                out << YAML::Flow << YAML::BeginSeq << v.x << v.y << v.z << v.w << YAML::EndSeq;
                break;
            }
            case FieldKind::IVec2:
            {
                const auto& v = field.ConstRef<glm::ivec2>(instance);
                out << YAML::Flow << YAML::BeginSeq << v.x << v.y << YAML::EndSeq;
                break;
            }
            case FieldKind::IVec3:
            {
                const auto& v = field.ConstRef<glm::ivec3>(instance);
                out << YAML::Flow << YAML::BeginSeq << v.x << v.y << v.z << YAML::EndSeq;
                break;
            }
            case FieldKind::DVec3:
            {
                const auto& v = field.ConstRef<glm::dvec3>(instance);
                out << YAML::Flow << YAML::BeginSeq << v.x << v.y << v.z << YAML::EndSeq;
                break;
            }
            case FieldKind::Quat:
            {
                const auto& q = field.ConstRef<glm::quat>(instance);
                out << YAML::Flow << YAML::BeginSeq << q.x << q.y << q.z << q.w << YAML::EndSeq;
                break;
            }
            case FieldKind::String:
                out << field.ConstRef<std::string>(instance);
                break;
            case FieldKind::AssetHandle:
                out << static_cast<uint64_t>(field.ConstRef<AssetHandle>(instance));
                break;
            case FieldKind::EntityUUID:
                out << static_cast<uint64_t>(field.ConstRef<UUID>(instance));
                break;
            case FieldKind::Enum:
            {
                int64_t raw = 0;
                if (field.Size == 1)      raw = static_cast<int64_t>(field.ConstRef<uint8_t>(instance));
                else if (field.Size == 2) raw = static_cast<int64_t>(field.ConstRef<uint16_t>(instance));
                else if (field.Size == 4) raw = static_cast<int64_t>(field.ConstRef<int32_t>(instance));
                else if (field.Size == 8) raw = field.ConstRef<int64_t>(instance);

                if (field.Enum)
                {
                    if (const EnumEntry* e = field.Enum->FindByValue(raw))
                    {
                        out << e->Name;
                        break;
                    }
                }
                out << raw;
                break;
            }
            case FieldKind::Struct:
            {
                out << YAML::BeginMap;
                if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId))
                    SerializeFields(out, *nested, field.ConstPtr(instance));
                out << YAML::EndMap;
                break;
            }
            }
        }

        void ReadFieldValue(const YAML::Node& val, const FieldDesc& field, void* instance)
        {
            if (!val || val.IsNull())
                return;

            try
            {
                switch (field.Kind)
                {
                case FieldKind::Bool:
                    field.Ref<bool>(instance) = val.as<bool>();
                    break;
                case FieldKind::UInt16:
                    field.Ref<uint16_t>(instance) = val.as<uint16_t>();
                    break;
                case FieldKind::Int32:
                    field.Ref<int32_t>(instance) = val.as<int32_t>();
                    break;
                case FieldKind::UInt32:
                    field.Ref<uint32_t>(instance) = val.as<uint32_t>();
                    break;
                case FieldKind::Int64:
                    field.Ref<int64_t>(instance) = val.as<int64_t>();
                    break;
                case FieldKind::UInt64:
                    field.Ref<uint64_t>(instance) = val.as<uint64_t>();
                    break;
                case FieldKind::Float:
                    field.Ref<float>(instance) = val.as<float>();
                    break;
                case FieldKind::Double:
                    field.Ref<double>(instance) = val.as<double>();
                    break;
                case FieldKind::Vec2:
                    if (val.IsSequence() && val.size() == 2)
                        field.Ref<glm::vec2>(instance) = { val[0].as<float>(), val[1].as<float>() };
                    break;
                case FieldKind::Vec3:
                case FieldKind::Color3:
                    if (val.IsSequence() && val.size() == 3)
                        field.Ref<glm::vec3>(instance) = { val[0].as<float>(), val[1].as<float>(), val[2].as<float>() };
                    break;
                case FieldKind::Vec4:
                case FieldKind::Color4:
                    if (val.IsSequence() && val.size() == 4)
                        field.Ref<glm::vec4>(instance) = { val[0].as<float>(), val[1].as<float>(), val[2].as<float>(), val[3].as<float>() };
                    break;
                case FieldKind::IVec2:
                    if (val.IsSequence() && val.size() == 2)
                        field.Ref<glm::ivec2>(instance) = { val[0].as<int32_t>(), val[1].as<int32_t>() };
                    break;
                case FieldKind::IVec3:
                    if (val.IsSequence() && val.size() == 3)
                        field.Ref<glm::ivec3>(instance) = { val[0].as<int32_t>(), val[1].as<int32_t>(), val[2].as<int32_t>() };
                    break;
                case FieldKind::DVec3:
                    if (val.IsSequence() && val.size() == 3)
                        field.Ref<glm::dvec3>(instance) = { val[0].as<double>(), val[1].as<double>(), val[2].as<double>() };
                    break;
                case FieldKind::Quat:
                    if (val.IsSequence() && val.size() == 4)
                        field.Ref<glm::quat>(instance) = glm::quat(val[3].as<float>(), val[0].as<float>(), val[1].as<float>(), val[2].as<float>());
                    break;
                case FieldKind::String:
                    field.Ref<std::string>(instance) = val.as<std::string>();
                    break;
                case FieldKind::AssetHandle:
                    field.Ref<AssetHandle>(instance) = AssetHandle(val.as<uint64_t>());
                    break;
                case FieldKind::EntityUUID:
                    field.Ref<UUID>(instance) = UUID(val.as<uint64_t>());
                    break;
                case FieldKind::Enum:
                {
                    int64_t parsed = 0;
                    bool ok = false;
                    if (field.Enum)
                    {
                        if (const EnumEntry* e = field.Enum->FindByName(val.as<std::string>()))
                        {
                            parsed = e->Value;
                            ok = true;
                        }
                    }
                    if (!ok)
                    {
                        parsed = val.as<int64_t>();
                        ok = true;
                    }
                    if (ok)
                    {
                        if (field.Size == 1)      field.Ref<uint8_t>(instance) = static_cast<uint8_t>(parsed);
                        else if (field.Size == 2) field.Ref<uint16_t>(instance) = static_cast<uint16_t>(parsed);
                        else if (field.Size == 4) field.Ref<int32_t>(instance) = static_cast<int32_t>(parsed);
                        else if (field.Size == 8) field.Ref<int64_t>(instance) = parsed;
                    }
                    break;
                }
                case FieldKind::Struct:
                    if (val.IsMap())
                    {
                        if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId))
                            DeserializeFields(val, *nested, field.Ptr(instance));
                    }
                    break;
                }
            }
            catch (...)
            {
                // Preserve default value on malformed scalar
            }
        }
    }

    void SerializeFields(YAML::Emitter& out, const TypeDesc& desc, const void* instance)
    {
        if (!instance)
            return;
        if (desc.CustomSerializeYaml)
        {
            desc.CustomSerializeYaml(out, instance);
            return;
        }
        for (const auto& field : desc.Fields)
        {
            if (field.HasFlag(FieldFlags::Transient))
                continue;
            if (field.SerializeIf && !field.SerializeIf(instance))
                continue;
            if (field.Kind == FieldKind::Struct && field.HasFlag(FieldFlags::FlattenStruct))
            {
                if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId))
                    SerializeFields(out, *nested, field.ConstPtr(instance));
                continue;
            }
            out << YAML::Key << field.Name << YAML::Value;
            EmitFieldValue(out, field, instance);
        }
    }

    void DeserializeFields(const YAML::Node& node, const TypeDesc& desc, void* instance)
    {
        if (!node || !node.IsMap() || !instance)
            return;
        if (desc.CustomDeserializeYaml)
        {
            desc.CustomDeserializeYaml(node, instance);
            return;
        }
        for (const auto& field : desc.Fields)
        {
            if (field.HasFlag(FieldFlags::Transient))
                continue;
            if (field.Kind == FieldKind::Struct && field.HasFlag(FieldFlags::FlattenStruct))
            {
                if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId))
                    DeserializeFields(node, *nested, field.Ptr(instance));
                continue;
            }
            if (const YAML::Node val = LookupFieldNode(node, field))
                ReadFieldValue(val, field, instance);
        }
        if (desc.OnPostDeserialize)
        {
            uint32_t ver = desc.SchemaVersion;
            if (auto vNode = node["_SchemaVersion"])
                ver = vNode.as<uint32_t>(ver);
            desc.OnPostDeserialize(instance, node, ver);
        }
    }

    namespace
    {
        bool KnowsKey(const TypeDesc& desc, const std::string& key)
        {
            for (const auto& field : desc.Fields)
            {
                if (field.Name == key || std::find(field.Aliases.begin(), field.Aliases.end(), key) != field.Aliases.end())
                    return true;
                if (field.Kind == FieldKind::Struct && field.HasFlag(FieldFlags::FlattenStruct))
                    if (const TypeDesc* nested = TypeRegistry::Get().FindById(field.NestedTypeId); nested && KnowsKey(*nested, key))
                        return true;
            }
            return false;
        }

        // A value under a name the component does not have was dropped without a word: a scene written by hand or by a tool with "Texture"
        // for "TextureHandle" showed white sprites and nothing said why. Once per name.
        void WarnUnknownKeys(const YAML::Node& node, const TypeDesc& desc)
        {
            if (desc.CustomDeserializeYaml || desc.OnPostDeserialize) // (these read more than their fields)
                return;
            for (const auto& entry : node)
            {
                const std::string key = entry.first.as<std::string>("");
                if (key.empty() || key.front() == '_' || KnowsKey(desc, key))
                    continue;
                static std::mutex s_Mutex;
                static std::unordered_set<std::string> s_Warned;
                const std::scoped_lock lock(s_Mutex);
                if (s_Warned.insert(desc.Name + "." + key).second)
                    NOX_CORE_WARN("{} has no field '{}': the value in the file is ignored", desc.Name, key);
            }
        }
    }

    bool SerializeComponent(YAML::Emitter& out, Entity entity, const TypeDesc& desc)
    {
        if (!desc.EntityOps.Has || !desc.EntityOps.GetConst || !desc.EntityOps.Has(entity))
            return false;
        const void* instance = desc.EntityOps.GetConst(entity);
        if (!instance)
            return false;
        out << YAML::Key << desc.Name << YAML::BeginMap;
        SerializeFields(out, desc, instance);
        out << YAML::EndMap;
        return true;
    }

    bool DeserializeComponent(const YAML::Node& entityNode, Entity entity, const TypeDesc& desc)
    {
        if (!entityNode || !desc.EntityOps.Add || !desc.EntityOps.Get)
            return false;
        const YAML::Node compNode = entityNode[desc.Name];
        if (!compNode || (!compNode.IsMap() && !compNode.IsNull()))
            return false;
        void* instance = desc.EntityOps.Has && desc.EntityOps.Has(entity)
            ? desc.EntityOps.Get(entity)
            : desc.EntityOps.Add(entity);
        if (!instance)
            return false;
        if (compNode.IsMap())
        {
            DeserializeFields(compNode, desc, instance);
            WarnUnknownKeys(compNode, desc);
        }
        return true;
    }
}
