#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Nox
{
    // Compact handle for a dot-separated hierarchical tag (e.g. "Item.Resource.Ore.Iron").
    // 0 represents an invalid / empty tag. Zero string comparisons at runtime (GS2).
    struct GameplayTag
    {
        uint32_t Id = 0;

        constexpr GameplayTag() = default;
        constexpr explicit GameplayTag(uint32_t id) : Id(id) {}

        constexpr bool IsValid() const { return Id != 0; }
        constexpr explicit operator bool() const { return Id != 0; }
        constexpr bool operator==(const GameplayTag&) const = default;
        constexpr auto operator<=>(const GameplayTag&) const = default;
    };

    // Project-wide hierarchical tag table. Registers dot-separated segments and supports
    // O(depth) integer-only hierarchy matching (e.g. "Item.Ore.Iron" matches "Item.Ore").
    class GameplayTagTable
    {
    public:
        GameplayTagTable() = default;

        // Registers a tag and all its dot-separated ancestors (e.g. "A.B.C" -> "A", "A.B", "A.B.C").
        GameplayTag RegisterTag(std::string_view fullName);
        // Looks up an already-registered tag without mutating the table (returns invalid tag if missing).
        GameplayTag FindTag(std::string_view fullName) const;

        std::string_view GetTagName(GameplayTag tag) const;
        GameplayTag GetParent(GameplayTag tag) const;
        uint8_t GetDepth(GameplayTag tag) const;

        // Exact match (both valid and identical ID).
        bool MatchesExact(GameplayTag tag, GameplayTag other) const
        {
            return tag.IsValid() && tag.Id == other.Id;
        }

        // Hierarchical match: true if `tag == parentTag` or `parentTag` is an ancestor of `tag`.
        bool MatchesHierarchy(GameplayTag tag, GameplayTag parentTag) const;

        size_t GetTagCount() const { return m_Entries.size(); }
        void Clear();

        // Global default table used by DataRegistry and C# GameplayTag API.
        static GameplayTagTable& Global();

    private:
        struct Entry
        {
            std::string Name;
            uint32_t ParentId = 0;
            uint8_t Depth = 0;
        };

        std::vector<Entry> m_Entries; // 1-based indexing via Id - 1
        std::unordered_map<std::string, uint32_t> m_NameToId;
    };

    // Sorted compact container of GameplayTags supporting fast exact and hierarchical queries.
    class GameplayTagContainer
    {
    public:
        GameplayTagContainer() = default;

        void Add(GameplayTag tag);
        void Remove(GameplayTag tag);
        void Clear() { m_Tags.clear(); }
        void Merge(const GameplayTagContainer& other);

        bool IsEmpty() const { return m_Tags.empty(); }
        size_t Size() const { return m_Tags.size(); }
        const std::vector<GameplayTag>& GetTags() const { return m_Tags; }

        bool HasTagExact(GameplayTag tag) const;
        bool HasTag(GameplayTag parentTag, const GameplayTagTable& table = GameplayTagTable::Global()) const;
        bool HasAll(const GameplayTagContainer& required, const GameplayTagTable& table = GameplayTagTable::Global()) const;
        bool HasAny(const GameplayTagContainer& candidates, const GameplayTagTable& table = GameplayTagTable::Global()) const;

        bool operator==(const GameplayTagContainer&) const = default;

    private:
        std::vector<GameplayTag> m_Tags;
    };
}
