#pragma once
#include "TileSetAsset.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <array>

namespace Nox
{
    // A placed tile: its id and how it is turned.
    struct TileCell
    {
        static constexpr uint8_t kFlipH = 1, kFlipV = 2, kTranspose = 4;
        TileId Id = kNoTile;
        uint8_t Flags = 0;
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
        bool Empty() const { return m_Chunks.empty(); }
        size_t Count() const;
        bool HasUnreadText() const { return !m_UnreadText.empty(); }
        // The smallest rectangle holding every tile (min, max inclusive); false when empty.
        bool GetBounds(glm::ivec2& outMin, glm::ivec2& outMax) const;
        void ForEach(const std::function<void(glm::ivec2, const TileCell&)>& fn) const;

        const ChunkMap& GetChunks() const { return m_Chunks; }
        uint64_t GetVersion() const { return m_Version; } // raised by every change

        // Text for the scene file: base64 of zstd-compressed little-endian chunks, "" when empty.
        std::string Encode() const;
        bool Decode(std::string_view text);

    private:
        ChunkMap m_Chunks;
        uint64_t m_Version = 1;
        std::string m_UnreadText; // cells Decode could not read: written back unchanged until the map is edited
    };
}
