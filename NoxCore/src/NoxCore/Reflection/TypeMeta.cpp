#include "TypeMeta.h"

#include <algorithm>
#include <cctype>

namespace Nox
{
    namespace
    {
        bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept
        {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                    return false;
            }
            return true;
        }
    }

    const EnumEntry* EnumDesc::FindByValue(int64_t value) const
    {
        for (const auto& entry : Entries)
        {
            if (entry.Value == value)
                return &entry;
        }
        return nullptr;
    }

    const EnumEntry* EnumDesc::FindByName(std::string_view name) const
    {
        for (const auto& entry : Entries)
        {
            if (entry.Name == name || EqualsIgnoreCase(entry.Name, name))
                return &entry;
        }
        return nullptr;
    }

    const FieldDesc* TypeDesc::FindField(std::string_view nameOrAlias) const
    {
        for (const auto& field : Fields)
        {
            if (field.Name == nameOrAlias)
                return &field;
            for (const auto& alias : field.Aliases)
            {
                if (alias == nameOrAlias)
                    return &field;
            }
        }
        return nullptr;
    }

    TypeRegistry& TypeRegistry::Get()
    {
        static TypeRegistry s_Instance;
        return s_Instance;
    }

    EnumDesc& TypeRegistry::RegisterEnum(std::string name, std::vector<EnumEntry> entries)
    {
        auto owned = std::make_unique<EnumDesc>();
        owned->Id = HashTypeName(name);
        owned->Name = name;
        for (auto& e : entries)
        {
            if (e.DisplayName.empty())
                e.DisplayName = e.Name;
        }
        owned->Entries = std::move(entries);
        EnumDesc* ptr = owned.get();
        m_Enums[std::move(name)] = std::move(owned);
        return *ptr;
    }

    const EnumDesc* TypeRegistry::FindEnum(std::string_view name) const
    {
        auto it = m_Enums.find(std::string(name));
        return it != m_Enums.end() ? it->second.get() : nullptr;
    }

    const TypeDesc* TypeRegistry::FindById(TypeId id) const
    {
        auto it = m_TypesById.find(id);
        return it != m_TypesById.end() ? it->second.get() : nullptr;
    }

    const TypeDesc* TypeRegistry::FindByName(std::string_view name) const
    {
        if (auto it = m_TypesByName.find(std::string(name)); it != m_TypesByName.end())
            return it->second;
        for (const TypeDesc* desc : m_OrderedTypes)
        {
            if (EqualsIgnoreCase(desc->Name, name))
                return desc;
        }
        return nullptr;
    }

    std::vector<const TypeDesc*> TypeRegistry::AllComponents() const
    {
        std::vector<const TypeDesc*> out;
        out.reserve(m_OrderedTypes.size());
        for (const TypeDesc* desc : m_OrderedTypes)
        {
            if (desc->HasFlag(TypeFlags::Component))
                out.push_back(desc);
        }
        return out;
    }

    std::vector<const TypeDesc*> TypeRegistry::ComponentsInCategory(std::string_view category) const
    {
        std::vector<const TypeDesc*> out;
        for (const TypeDesc* desc : m_OrderedTypes)
        {
            if (desc->HasFlag(TypeFlags::Component) && desc->Category == category)
                out.push_back(desc);
        }
        return out;
    }
}
