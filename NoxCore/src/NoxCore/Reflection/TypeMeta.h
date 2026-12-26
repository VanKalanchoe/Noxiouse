#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Core/UUID.h"

namespace YAML
{
    class Emitter;
    class Node;
}

namespace Nox
{
    class Entity;
    class Scene;

    using TypeId = uint64_t;

    // Stable 64-bit FNV-1a hash from canonical type/field name (identical across compilers, OSes, and builds).
    constexpr TypeId HashTypeName(std::string_view name) noexcept
    {
        uint64_t h = 0xcbf29ce484222325ull;
        for (unsigned char c : name)
        {
            h ^= c;
            h *= 0x100000001b3ull;
        }
        return h;
    }

    enum class FieldKind : uint8_t
    {
        Bool = 0,
        UInt16,
        Int32,
        UInt32,
        Int64,
        UInt64,
        Float,
        Double,
        Vec2,
        Vec3,
        Vec4,
        IVec3,
        DVec3,
        Quat,
        Color3,
        Color4,
        String,
        Enum,
        AssetHandle,
        EntityUUID,
        Struct,
        IVec2 // (last: the kinds before keep their numbers)
    };

    enum class FieldUnit : uint8_t
    {
        None = 0,
        Length,                 // World units (cm internally, displayed as cm/m via WorldUnits / CardBuilder::AddLength)
        Degrees,
        Radians,
        Percent,
        Seconds,
        MetersPerSecond,
        MetersPerSecondSquared
    };

    namespace FieldFlags
    {
        constexpr uint32_t None              = 0u;
        constexpr uint32_t Transient         = 1u << 0; // Runtime-only, never serialized
        constexpr uint32_t HiddenInInspector = 1u << 1; // Serialized, hidden from Inspector UI
        constexpr uint32_t ReadOnly          = 1u << 2; // Shown read-only in Inspector
        constexpr uint32_t Animatable        = 1u << 3; // Exposed to Timeline / Sequencer tracks
        constexpr uint32_t Replicated        = 1u << 4; // Exposed to NetReplication
        constexpr uint32_t Slider            = 1u << 5; // Render float range as slider fill bar
        constexpr uint32_t HDRColor          = 1u << 6; // Unclamped emissive / light color
        constexpr uint32_t FlattenStruct     = 1u << 7; // Flatten nested FieldKind::Struct keys into parent YAML map
        constexpr uint32_t RebuildsInspector = 1u << 8; // Editing this field triggers an Inspector card rebuild (e.g. VisibleIf toggle)
    }

    namespace TypeFlags
    {
        constexpr uint32_t None             = 0u;
        constexpr uint32_t Component        = 1u << 0; // ECS component on entt::registry
        constexpr uint32_t Removable        = 1u << 1; // Can be removed from entity in Inspector
        constexpr uint32_t McpEditable      = 1u << 2; // Exposed to MCP add/remove/patch tools
        constexpr uint32_t SkipPrefabDiff   = 1u << 3; // Structural/bookkeeping component excluded from prefab overrides
        constexpr uint32_t CustomInspector  = 1u << 4; // InspectorPanel uses a custom drawer instead of generic card
        constexpr uint32_t CustomSerializer = 1u << 5; // Uses CustomSerializeYaml/CustomDeserializeYaml hooks
    }

    struct EnumEntry
    {
        std::string Name;        // Serialized canonical name
        std::string DisplayName; // UI label (defaults to Name)
        int64_t Value = 0;
    };

    struct EnumDesc
    {
        TypeId Id = 0;
        std::string Name;
        std::vector<EnumEntry> Entries;

        const EnumEntry* FindByValue(int64_t value) const;
        const EnumEntry* FindByName(std::string_view name) const;
    };

    struct FieldDesc
    {
        std::string Name;                 // Canonical serialized YAML/JSON key ("Radius")
        std::string DisplayName;          // Inspector label ("Source Radius", defaults to Name)
        std::string Category;             // Optional sub-header inside Inspector card
        std::string Tooltip;              // Inspector hover tooltip & MCP schema description
        std::vector<std::string> Aliases; // Legacy serialized keys for non-breaking field renames

        FieldKind Kind = FieldKind::Float;
        FieldUnit Unit = FieldUnit::None;
        uint32_t Flags = FieldFlags::None;

        size_t Offset = 0;   // Direct byte offset inside owning type T (zero closure overhead)
        uint32_t Size = 0;

        float Speed = 0.1f;
        double Min = 0.0;
        double Max = 0.0;
        bool HasMin = false;
        bool HasMax = false;
        std::string Format;      // Optional printf/std::format string (e.g. "{:.1f}")
        std::string Placeholder; // Optional placeholder for String fields

        const EnumDesc* Enum = nullptr;
        std::vector<AssetType> AssetTypes;
        std::string EmptyAssetText; // Optional empty text for AssetHandle slots (defaults to "None")
        TypeId NestedTypeId = 0;

        // Optional per-field invariant / post-change hook (invoked on owning T* after edit).
        std::function<void(void* instance)> OnChanged;

        // Optional conditional visibility in Inspector & conditional YAML serialization (exact omission rules).
        std::function<bool(const void* instance)> VisibleIf;
        std::function<bool(const void* instance)> SerializeIf;

        // Optional dynamic bounds (for coupled ranges like Min/Max).
        std::function<double(const void* instance)> DynamicMin;
        std::function<double(const void* instance)> DynamicMax;

        void* Ptr(void* instance) const noexcept
        {
            return static_cast<std::byte*>(instance) + Offset;
        }

        const void* ConstPtr(const void* instance) const noexcept
        {
            return static_cast<const std::byte*>(instance) + Offset;
        }

        template <typename FieldT>
        FieldT& Ref(void* instance) const noexcept
        {
            return *reinterpret_cast<FieldT*>(Ptr(instance));
        }

        template <typename FieldT>
        const FieldT& ConstRef(const void* instance) const noexcept
        {
            return *reinterpret_cast<const FieldT*>(ConstPtr(instance));
        }

        const std::string& Label() const noexcept
        {
            return DisplayName.empty() ? Name : DisplayName;
        }

        bool HasFlag(uint32_t flag) const noexcept { return (Flags & flag) != 0u; }
    };

    // Type-erased ECS component lifecycle operations (keeps TypeMeta.h free of Scene/Entity headers).
    struct ComponentOps
    {
        bool (*Has)(Entity) = nullptr;
        void* (*Get)(Entity) = nullptr;
        const void* (*GetConst)(Entity) = nullptr;
        void* (*Add)(Entity) = nullptr;
        void (*Remove)(Entity) = nullptr;
        void (*Reset)(Entity) = nullptr;
        void (*Copy)(Entity src, Entity dst) = nullptr;
        std::function<void(Entity)> OnAdded;
        std::function<void(Scene&, Entity)> OnPostEdit;
    };

    struct TypeDesc
    {
        TypeId Id = 0;
        std::string Name;        // Canonical serialized name ("PointLightComponent")
        std::string DisplayName; // UI label ("Point Light")
        std::string Category;    // Inspector Add-Component category ("Lighting", "Physics 3D", ...)
        uint32_t Size = 0;
        uint32_t SchemaVersion = 1;
        uint32_t Flags = TypeFlags::None;

        std::vector<FieldDesc> Fields;
        ComponentOps EntityOps{};

        // Optional 80/20 escape hatches for complex components & version migrations.
        std::function<void(void* instance)> OnPostEditInstance;
        std::function<void(YAML::Emitter& out, const void* instance)> CustomSerializeYaml;
        std::function<void(const YAML::Node& node, void* instance)> CustomDeserializeYaml;
        std::function<void(void* instance, const YAML::Node& node, uint32_t version)> OnPostDeserialize;

        const FieldDesc* FindField(std::string_view nameOrAlias) const;
        bool HasFlag(uint32_t flag) const noexcept { return (Flags & flag) != 0u; }
    };

    namespace Detail
    {
        template <typename FieldT>
        constexpr FieldKind DeduceFieldKind() noexcept
        {
            using U = std::remove_cv_t<FieldT>;
            if constexpr (std::is_same_v<U, bool>)             return FieldKind::Bool;
            else if constexpr (std::is_same_v<U, uint16_t>)    return FieldKind::UInt16;
            else if constexpr (std::is_same_v<U, int32_t>)     return FieldKind::Int32;
            else if constexpr (std::is_same_v<U, uint32_t>)    return FieldKind::UInt32;
            else if constexpr (std::is_same_v<U, int64_t>)     return FieldKind::Int64;
            else if constexpr (std::is_same_v<U, uint64_t>)    return FieldKind::UInt64;
            else if constexpr (std::is_same_v<U, float>)       return FieldKind::Float;
            else if constexpr (std::is_same_v<U, double>)      return FieldKind::Double;
            else if constexpr (std::is_same_v<U, glm::vec2>)   return FieldKind::Vec2;
            else if constexpr (std::is_same_v<U, glm::vec3>)   return FieldKind::Vec3;
            else if constexpr (std::is_same_v<U, glm::vec4>)   return FieldKind::Vec4;
            else if constexpr (std::is_same_v<U, glm::ivec2>)  return FieldKind::IVec2;
            else if constexpr (std::is_same_v<U, glm::ivec3>)  return FieldKind::IVec3;
            else if constexpr (std::is_same_v<U, glm::dvec3>)  return FieldKind::DVec3;
            else if constexpr (std::is_same_v<U, glm::quat>)   return FieldKind::Quat;
            else if constexpr (std::is_same_v<U, std::string>) return FieldKind::String;
            else if constexpr (std::is_same_v<U, UUID>)        return FieldKind::EntityUUID;
            else if constexpr (std::is_enum_v<U>)              return FieldKind::Enum;
            else                                               return FieldKind::Struct;
        }

        // UB-free byte offset computation (works for non-standard-layout structs containing std::string/std::vector).
        template <typename T, typename FieldT>
        size_t MemberOffset(FieldT T::*member) noexcept
        {
            static const T s_Default{};
            const auto* base = reinterpret_cast<const std::byte*>(&s_Default);
            const auto* field = reinterpret_cast<const std::byte*>(&(s_Default.*member));
            return static_cast<size_t>(field - base);
        }
    }

    template <typename T>
    class TypeBuilder
    {
    public:
        explicit TypeBuilder(TypeDesc& desc) : m_Desc(desc) {}

        TypeBuilder& Flags(uint32_t flags)
        {
            m_Desc.Flags |= flags;
            return *this;
        }

        TypeBuilder& Category(std::string category)
        {
            m_Desc.Category = std::move(category);
            return *this;
        }

        TypeBuilder& SchemaVersion(uint32_t version)
        {
            m_Desc.SchemaVersion = version;
            return *this;
        }

        template <typename FieldT>
        TypeBuilder& Field(std::string name, FieldT T::*member)
        {
            return Field(std::move(name), member, Detail::DeduceFieldKind<FieldT>());
        }

        template <typename FieldT>
        TypeBuilder& Field(std::string name, FieldT T::*member, FieldKind kind)
        {
            FieldDesc f{};
            f.Name = std::move(name);
            f.Kind = kind;
            f.Offset = Detail::MemberOffset(member);
            f.Size = static_cast<uint32_t>(sizeof(FieldT));
            m_Desc.Fields.push_back(std::move(f));
            return *this;
        }

        TypeBuilder& DisplayName(std::string label)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().DisplayName = std::move(label);
            return *this;
        }

        TypeBuilder& FieldCategory(std::string cat)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().Category = std::move(cat);
            return *this;
        }

        TypeBuilder& Tooltip(std::string tip)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().Tooltip = std::move(tip);
            return *this;
        }

        TypeBuilder& Alias(std::string legacyName)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().Aliases.push_back(std::move(legacyName));
            return *this;
        }

        TypeBuilder& Speed(float speed)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().Speed = speed;
            return *this;
        }

        TypeBuilder& Range(double minVal, double maxVal)
        {
            if (!m_Desc.Fields.empty())
            {
                auto& f = m_Desc.Fields.back();
                f.Min = minVal;
                f.Max = maxVal;
                f.HasMin = true;
                f.HasMax = true;
            }
            return *this;
        }

        TypeBuilder& Min(double minVal)
        {
            if (!m_Desc.Fields.empty())
            {
                m_Desc.Fields.back().Min = minVal;
                m_Desc.Fields.back().HasMin = true;
            }
            return *this;
        }

        TypeBuilder& Max(double maxVal)
        {
            if (!m_Desc.Fields.empty())
            {
                m_Desc.Fields.back().Max = maxVal;
                m_Desc.Fields.back().HasMax = true;
            }
            return *this;
        }

        TypeBuilder& Format(std::string fmt)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().Format = std::move(fmt);
            return *this;
        }

        TypeBuilder& Placeholder(std::string text)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().Placeholder = std::move(text);
            return *this;
        }

        TypeBuilder& Unit(FieldUnit unit)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().Unit = unit;
            return *this;
        }

        TypeBuilder& FieldFlags(uint32_t flags)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().Flags |= flags;
            return *this;
        }

        TypeBuilder& Animatable()        { return FieldFlags(Nox::FieldFlags::Animatable); }
        TypeBuilder& Replicated()        { return FieldFlags(Nox::FieldFlags::Replicated); }
        TypeBuilder& Transient()         { return FieldFlags(Nox::FieldFlags::Transient); }
        TypeBuilder& ReadOnly()          { return FieldFlags(Nox::FieldFlags::ReadOnly); }
        TypeBuilder& Hidden()            { return FieldFlags(Nox::FieldFlags::HiddenInInspector); }
        TypeBuilder& Slider()            { return FieldFlags(Nox::FieldFlags::Slider); }
        TypeBuilder& Flatten()           { return FieldFlags(Nox::FieldFlags::FlattenStruct); }
        TypeBuilder& RebuildsInspector() { return FieldFlags(Nox::FieldFlags::RebuildsInspector); }

        TypeBuilder& Enum(const EnumDesc* enumDesc)
        {
            if (!m_Desc.Fields.empty()) m_Desc.Fields.back().Enum = enumDesc;
            return *this;
        }

        TypeBuilder& AssetTypes(std::vector<AssetType> types, std::string emptyText = {})
        {
            if (!m_Desc.Fields.empty())
            {
                m_Desc.Fields.back().Kind = FieldKind::AssetHandle;
                m_Desc.Fields.back().AssetTypes = std::move(types);
                if (!emptyText.empty())
                    m_Desc.Fields.back().EmptyAssetText = std::move(emptyText);
            }
            return *this;
        }

        TypeBuilder& NestedType(TypeId id)
        {
            if (!m_Desc.Fields.empty())
            {
                m_Desc.Fields.back().Kind = FieldKind::Struct;
                m_Desc.Fields.back().NestedTypeId = id;
            }
            return *this;
        }

        TypeBuilder& VisibleIf(std::function<bool(const T&)> fn)
        {
            if (!m_Desc.Fields.empty() && fn)
            {
                m_Desc.Fields.back().VisibleIf = [cb = std::move(fn)](const void* inst) -> bool
                {
                    return cb(*static_cast<const T*>(inst));
                };
            }
            return *this;
        }

        TypeBuilder& SerializeIf(std::function<bool(const T&)> fn)
        {
            if (!m_Desc.Fields.empty() && fn)
            {
                m_Desc.Fields.back().SerializeIf = [cb = std::move(fn)](const void* inst) -> bool
                {
                    return cb(*static_cast<const T*>(inst));
                };
            }
            return *this;
        }

        TypeBuilder& OnChanged(std::function<void(T&)> fn)
        {
            if (!m_Desc.Fields.empty() && fn)
            {
                m_Desc.Fields.back().OnChanged = [cb = std::move(fn)](void* inst)
                {
                    cb(*static_cast<T*>(inst));
                };
            }
            return *this;
        }

        TypeBuilder& OnAdded(std::function<void(Entity)> fn)
        {
            m_Desc.EntityOps.OnAdded = std::move(fn);
            return *this;
        }

        TypeBuilder& OnPostEdit(std::function<void(Scene&, Entity)> fn)
        {
            m_Desc.EntityOps.OnPostEdit = std::move(fn);
            return *this;
        }

        TypeBuilder& OnPostEditInstance(std::function<void(T&)> fn)
        {
            if (fn)
            {
                m_Desc.OnPostEditInstance = [cb = std::move(fn)](void* inst)
                {
                    cb(*static_cast<T*>(inst));
                };
            }
            return *this;
        }

        TypeBuilder& OnPostDeserialize(std::function<void(T&, const YAML::Node&, uint32_t)> fn)
        {
            if (fn)
            {
                m_Desc.OnPostDeserialize = [cb = std::move(fn)](void* inst, const YAML::Node& node, uint32_t ver)
                {
                    cb(*static_cast<T*>(inst), node, ver);
                };
            }
            return *this;
        }

        TypeDesc& Desc() noexcept { return m_Desc; }
        const TypeDesc& Desc() const noexcept { return m_Desc; }

    private:
        TypeDesc& m_Desc;
    };

    class TypeRegistry
    {
    public:
        static TypeRegistry& Get();

        template <typename T>
        TypeBuilder<T> Register(std::string canonicalName, std::string displayName = {}, std::string category = {})
        {
            const TypeId id = HashTypeName(canonicalName);
            const std::type_index typeKey(typeid(T));

            auto it = m_TypesById.find(id);
            TypeDesc* desc = nullptr;
            if (it == m_TypesById.end())
            {
                auto owned = std::make_unique<TypeDesc>();
                desc = owned.get();
                m_OrderedTypes.push_back(desc);
                m_TypesById.emplace(id, std::move(owned));
            }
            else
            {
                desc = it->second.get();
                desc->Fields.clear();
            }

            desc->Id = id;
            desc->Name = std::move(canonicalName);
            desc->DisplayName = displayName.empty() ? desc->Name : std::move(displayName);
            desc->Category = std::move(category);
            desc->Size = static_cast<uint32_t>(sizeof(T));
            desc->SchemaVersion = 1;
            desc->Flags = TypeFlags::None;

            m_TypesByIndex[typeKey] = desc;
            m_TypesByName[desc->Name] = desc;
            return TypeBuilder<T>(*desc);
        }

        EnumDesc& RegisterEnum(std::string name, std::vector<EnumEntry> entries);
        const EnumDesc* FindEnum(std::string_view name) const;

        template <typename T>
        const TypeDesc* Find() const
        {
            auto it = m_TypesByIndex.find(std::type_index(typeid(T)));
            return it != m_TypesByIndex.end() ? it->second : nullptr;
        }

        const TypeDesc* FindById(TypeId id) const;
        const TypeDesc* FindByName(std::string_view name) const;

        const std::vector<TypeDesc*>& AllTypes() const noexcept { return m_OrderedTypes; }
        std::vector<const TypeDesc*> AllComponents() const;
        std::vector<const TypeDesc*> ComponentsInCategory(std::string_view category) const;

    private:
        std::unordered_map<TypeId, std::unique_ptr<TypeDesc>> m_TypesById;
        std::unordered_map<std::type_index, TypeDesc*> m_TypesByIndex;
        std::unordered_map<std::string, TypeDesc*> m_TypesByName;
        std::vector<TypeDesc*> m_OrderedTypes;
        std::unordered_map<std::string, std::unique_ptr<EnumDesc>> m_Enums;
    };

    template <typename T>
    TypeBuilder<T> ReflectType(std::string canonicalName, std::string displayName = {}, std::string category = {})
    {
        return TypeRegistry::Get().Register<T>(std::move(canonicalName), std::move(displayName), std::move(category));
    }
}
