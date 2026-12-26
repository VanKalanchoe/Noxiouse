#pragma once
#include "TileSetAsset.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Nox
{
    // A placed tile: its id and how it is turned.
    struct TileCell
    {
        static constexpr uint8_t kFlipH = 1, kFlipV = 2, kTranspose = 4;
        TileId Id = kNoTile;
        uint8_t Flags = 0; // the picture is transposed first (mirrored at the diagonal from its top left), then flipped
        bool IsEmpty() const { return Id == kNoTile; }
        bool operator==(const TileCell&) const = default;
    };

    // The cells of one tilemap layer: sparse 16 x 16 chunks, unbounded in every direction (negative too; +y is up).
    class TilemapData
    {
    public:
        static constexpr int32_t kChunkSize = 16;
        struct Chunk
        {
            std::array<TileCell, kChunkSize * kChunkSize> Cells; // [y * kChunkSize + x]
            int32_t Used = 0;
            uint64_t Version = 0; // raised by every change of a cell in it
        };
        struct CoordHash
        {
            size_t operator()(const glm::ivec2& c) const
            {
                return static_cast<size_t>((static_cast<uint64_t>(static_cast<uint32_t>(c.x)) << 32 | static_cast<uint32_t>(c.y)) * 0x9E3779B97F4A7C15ull);
            }
        };
        using ChunkMap = std::unordered_map<glm::ivec2, Chunk, CoordHash>;

        static glm::ivec2 ChunkOf(glm::ivec2 cell) { return { cell.x >> 4, cell.y >> 4 }; }

        TileCell Get(glm::ivec2 cell) const;
        void Set(glm::ivec2 cell, TileCell tile); // an empty one removes it
        void Clear();
        void Assign(const TilemapData& other); // the other's cells; versions go on, so whoever follows this map sees the change
        bool Empty() const { return m_Chunks.empty(); }
        size_t Count() const;
        // Cells Decode could not read, as they were in the file. Kept through edits (the scene saves them beside the new cells).
        const std::string& GetUnreadText() const { return m_UnreadText; }
        void SetUnreadText(std::string text) { m_UnreadText = std::move(text); }
        bool HasUnreadText() const { return !m_UnreadText.empty(); }
        // The smallest rectangle holding every tile (min, max inclusive); false when empty.
        bool GetBounds(glm::ivec2& outMin, glm::ivec2& outMax) const;
        void ForEach(const std::function<void(glm::ivec2, const TileCell&)>& fn) const;

        const ChunkMap& GetChunks() const { return m_Chunks; }
        uint64_t GetVersion() const { return m_Version; } // raised by every change

        // Text for the scene file: base64 of zstd-compressed little-endian chunks, "" when empty.
        std::string Encode() const;
        // False: not readable; the map is empty then and GetUnreadText holds the text.
        bool Decode(std::string_view text);

        // What the scene made from the cells (GPU instances, colliders). Belongs to this map alone: a copy starts without.
        struct RuntimeCache
        {
            virtual ~RuntimeCache() = default;
        };
        struct RuntimeSlot
        {
            std::unique_ptr<RuntimeCache> Cache;
            RuntimeSlot() = default;
            RuntimeSlot(const RuntimeSlot&) {}
            RuntimeSlot& operator=(const RuntimeSlot&) { Cache.reset(); return *this; }
            RuntimeSlot(RuntimeSlot&&) = default;
            RuntimeSlot& operator=(RuntimeSlot&&) = default;
        };
        RuntimeSlot Drawing;
        RuntimeSlot Colliders;

    private:
        ChunkMap m_Chunks;
        uint64_t m_Version = 1;
        std::string m_UnreadText;
    };
}
