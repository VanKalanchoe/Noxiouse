#include "GameplayTag.h"

#include <algorithm>

namespace Nox
{
    namespace
    {
        std::string_view TrimTag(std::string_view s)
        {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '.'))
                s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '.'))
                s.remove_suffix(1);
            return s;
        }
    }

    GameplayTagTable& GameplayTagTable::Global()
    {
        static GameplayTagTable s_Global;
        return s_Global;
    }

    GameplayTag GameplayTagTable::RegisterTag(std::string_view fullName)
    {
        fullName = TrimTag(fullName);
        if (fullName.empty())
            return {};

        if (auto it = m_NameToId.find(std::string(fullName)); it != m_NameToId.end())
            return GameplayTag(it->second);

        uint32_t parentId = 0;
        uint8_t depth = 0;
        size_t pos = 0;
        while (pos < fullName.size())
        {
            const size_t dot = fullName.find('.', pos);
            const size_t end = (dot == std::string_view::npos) ? fullName.size() : dot;
            const std::string_view prefix = fullName.substr(0, end);
            if (!prefix.empty())
            {
                std::string key(prefix);
                auto it = m_NameToId.find(key);
                if (it != m_NameToId.end())
                {
                    parentId = it->second;
                }
                else
                {
                    const uint32_t newId = static_cast<uint32_t>(m_Entries.size() + 1);
                    m_Entries.push_back(Entry{ key, parentId, depth });
                    m_NameToId.emplace(std::move(key), newId);
                    parentId = newId;
                }
                ++depth;
            }
            if (dot == std::string_view::npos)
                break;
            pos = dot + 1;
        }
        return GameplayTag(parentId);
    }

    GameplayTag GameplayTagTable::FindTag(std::string_view fullName) const
    {
        fullName = TrimTag(fullName);
        if (fullName.empty())
            return {};
        auto it = m_NameToId.find(std::string(fullName));
        return it != m_NameToId.end() ? GameplayTag(it->second) : GameplayTag{};
    }

    std::string_view GameplayTagTable::GetTagName(GameplayTag tag) const
    {
        if (!tag.IsValid() || tag.Id > m_Entries.size())
            return {};
        return m_Entries[tag.Id - 1].Name;
    }

    GameplayTag GameplayTagTable::GetParent(GameplayTag tag) const
    {
        if (!tag.IsValid() || tag.Id > m_Entries.size())
            return {};
        return GameplayTag(m_Entries[tag.Id - 1].ParentId);
    }

    uint8_t GameplayTagTable::GetDepth(GameplayTag tag) const
    {
        if (!tag.IsValid() || tag.Id > m_Entries.size())
            return 0;
        return m_Entries[tag.Id - 1].Depth;
    }

    bool GameplayTagTable::MatchesHierarchy(GameplayTag tag, GameplayTag parentTag) const
    {
        if (!tag.IsValid() || !parentTag.IsValid())
            return false;
        if (tag.Id == parentTag.Id)
            return true;
        if (tag.Id > m_Entries.size() || parentTag.Id > m_Entries.size())
            return false;

        const uint8_t parentDepth = m_Entries[parentTag.Id - 1].Depth;
        uint32_t current = tag.Id;
        while (current != 0 && current <= m_Entries.size())
        {
            const Entry& e = m_Entries[current - 1];
            if (e.Depth < parentDepth)
                return false;
            if (current == parentTag.Id)
                return true;
            current = e.ParentId;
        }
        return false;
    }

    void GameplayTagTable::Clear()
    {
        m_Entries.clear();
        m_NameToId.clear();
    }

    void GameplayTagContainer::Add(GameplayTag tag)
    {
        if (!tag.IsValid())
            return;
        auto it = std::lower_bound(m_Tags.begin(), m_Tags.end(), tag);
        if (it == m_Tags.end() || *it != tag)
            m_Tags.insert(it, tag);
    }

    void GameplayTagContainer::Remove(GameplayTag tag)
    {
        if (!tag.IsValid())
            return;
        auto it = std::lower_bound(m_Tags.begin(), m_Tags.end(), tag);
        if (it != m_Tags.end() && *it == tag)
            m_Tags.erase(it);
    }

    void GameplayTagContainer::Merge(const GameplayTagContainer& other)
    {
        for (GameplayTag t : other.m_Tags)
            Add(t);
    }

    bool GameplayTagContainer::HasTagExact(GameplayTag tag) const
    {
        return tag.IsValid() && std::binary_search(m_Tags.begin(), m_Tags.end(), tag);
    }

    bool GameplayTagContainer::HasTag(GameplayTag parentTag, const GameplayTagTable& table) const
    {
        if (!parentTag.IsValid())
            return false;
        for (GameplayTag t : m_Tags)
        {
            if (table.MatchesHierarchy(t, parentTag))
                return true;
        }
        return false;
    }

    bool GameplayTagContainer::HasAll(const GameplayTagContainer& required, const GameplayTagTable& table) const
    {
        for (GameplayTag req : required.m_Tags)
        {
            if (!HasTag(req, table))
                return false;
        }
        return true;
    }

    bool GameplayTagContainer::HasAny(const GameplayTagContainer& candidates, const GameplayTagTable& table) const
    {
        for (GameplayTag cand : candidates.m_Tags)
        {
            if (HasTag(cand, table))
                return true;
        }
        return false;
    }
}
