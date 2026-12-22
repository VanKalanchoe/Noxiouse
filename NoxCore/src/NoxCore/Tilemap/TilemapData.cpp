#include "TilemapData.h"

#include "NoxCore/Core/Log.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <map>
#include <vector>

// (NoxCore links the vendored zstd statically; an installed one is on the include path too: Voxel/VoxelChunk.cpp)
#include "../../../vendors/zstd/lib/zstd.h"

namespace Nox
{
    namespace
    {
        constexpr uint32_t kMagic = 0x314D4C54; // "TLM1"
        constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        std::string ToBase64(const std::vector<uint8_t>& bytes)
        {
            std::string text;
            text.reserve((bytes.size() + 2) / 3 * 4);
            for (size_t i = 0; i < bytes.size(); i += 3)
            {
                const size_t left = bytes.size() - i;
                const uint32_t v = (bytes[i] << 16) | ((left > 1 ? bytes[i + 1] : 0) << 8) | (left > 2 ? bytes[i + 2] : 0);
                text += kBase64[v >> 18];
                text += kBase64[(v >> 12) & 63];
                text += left > 1 ? kBase64[(v >> 6) & 63] : '=';
                text += left > 2 ? kBase64[v & 63] : '=';
            }
            return text;
        }

        bool FromBase64(std::string_view text, std::vector<uint8_t>& out)
        {
            out.clear();
            uint32_t buffer = 0;
            int bits = 0;
            for (char c : text)
            {
                if (c == '=' || c == '\n' || c == '\r' || c == ' ')
                    continue;
                const char* at = std::strchr(kBase64, c);
                if (!at || c == '\0')
                    return false;
                buffer = (buffer << 6) | static_cast<uint32_t>(at - kBase64);
                bits += 6;
                if (bits >= 8)
                {
                    bits -= 8;
                    out.push_back(static_cast<uint8_t>(buffer >> bits));
                }
            }
            return true;
        }

        template <typename T>
        void Put(std::vector<uint8_t>& out, T value)
        {
            for (size_t i = 0; i < sizeof(T); ++i)
                out.push_back(static_cast<uint8_t>(static_cast<uint64_t>(value) >> (8 * i)));
        }

        template <typename T>
        bool Take(const std::vector<uint8_t>& in, size_t& at, T& value)
        {
            if (at + sizeof(T) > in.size())
                return false;
            uint64_t v = 0;
            for (size_t i = 0; i < sizeof(T); ++i)
                v |= static_cast<uint64_t>(in[at + i]) << (8 * i);
            value = static_cast<T>(v);
            at += sizeof(T);
            return true;
        }
    }

    TileCell TilemapData::Get(glm::ivec2 cell) const
    {
        const auto it = m_Chunks.find(ChunkOf(cell));
        return it == m_Chunks.end() ? TileCell{} : it->second.Cells[(cell.y & 15) * kChunkSize + (cell.x & 15)];
    }

    void TilemapData::Set(glm::ivec2 cell, TileCell tile)
    {
        if (tile.IsEmpty())
            tile.Flags = 0;
        const glm::ivec2 key = ChunkOf(cell);
        auto it = m_Chunks.find(key);
        if (it == m_Chunks.end())
        {
            if (tile.IsEmpty())
                return;
            it = m_Chunks.emplace(key, Chunk{}).first;
        }
        Chunk& chunk = it->second;
        TileCell& slot = chunk.Cells[(cell.y & 15) * kChunkSize + (cell.x & 15)];
        if (slot == tile)
            return;
        chunk.Used += static_cast<int32_t>(!tile.IsEmpty()) - static_cast<int32_t>(!slot.IsEmpty());
        slot = tile;
        chunk.Version = ++m_Version;
        if (chunk.Used == 0)
            m_Chunks.erase(it);
    }

    void TilemapData::Clear()
    {
        m_Chunks.clear();
        m_UnreadText.clear();
        ++m_Version;
    }

    void TilemapData::Assign(const TilemapData& other)
    {
        ++m_Version;
        m_Chunks = other.m_Chunks;
        for (auto& [key, chunk] : m_Chunks)
            chunk.Version = m_Version;
        m_UnreadText = other.m_UnreadText;
    }

    size_t TilemapData::Count() const
    {
        size_t count = 0;
        for (const auto& [key, chunk] : m_Chunks)
            count += static_cast<size_t>(chunk.Used);
        return count;
    }

    bool TilemapData::GetBounds(glm::ivec2& outMin, glm::ivec2& outMax) const
    {
        outMin = glm::ivec2(INT_MAX);
        outMax = glm::ivec2(INT_MIN);
        ForEach([&](glm::ivec2 cell, const TileCell&)
        {
            outMin = glm::min(outMin, cell);
            outMax = glm::max(outMax, cell);
        });
        return outMin.x <= outMax.x;
    }

    void TilemapData::ForEach(const std::function<void(glm::ivec2, const TileCell&)>& fn) const
    {
        for (const auto& [key, chunk] : m_Chunks)
            for (int32_t i = 0; i < kChunkSize * kChunkSize; ++i)
                if (!chunk.Cells[i].IsEmpty())
                    fn(key * kChunkSize + glm::ivec2(i % kChunkSize, i / kChunkSize), chunk.Cells[i]);
    }

    std::string TilemapData::Encode() const
    {
        if (m_Chunks.empty())
            return {};
        // In a fixed order: the same map is the same text (version control).
        std::map<std::pair<int32_t, int32_t>, const Chunk*> ordered;
        for (const auto& [key, chunk] : m_Chunks)
            ordered[{ key.y, key.x }] = &chunk;
        std::vector<uint8_t> raw;
        Put(raw, static_cast<uint32_t>(ordered.size()));
        for (const auto& [key, chunk] : ordered)
        {
            Put(raw, key.second);
            Put(raw, key.first);
            for (const TileCell& cell : chunk->Cells)
            {
                Put(raw, cell.Id);
                Put(raw, cell.Flags);
            }
        }
        std::vector<uint8_t> packed;
        Put(packed, kMagic);
        Put(packed, static_cast<uint32_t>(raw.size()));
        const size_t header = packed.size();
        packed.resize(header + ZSTD_compressBound(raw.size()));
        const size_t size = ZSTD_compress(packed.data() + header, packed.size() - header, raw.data(), raw.size(), 9);
        if (ZSTD_isError(size))
        {
            NOX_CORE_ERROR("Tilemap: {} cells could not be compressed ({})", Count(), ZSTD_getErrorName(size));
            return {};
        }
        packed.resize(header + size);
        return ToBase64(packed);
    }

    bool TilemapData::Decode(std::string_view text)
    {
        Clear();
        if (text.empty())
            return true;
        m_UnreadText = std::string(text);
        std::vector<uint8_t> packed;
        size_t at = 0;
        uint32_t magic = 0, rawSize = 0;
        if (!FromBase64(text, packed) || !Take(packed, at, magic) || magic != kMagic || !Take(packed, at, rawSize) || rawSize > (1u << 30))
            return false;
        std::vector<uint8_t> raw(rawSize);
        const size_t size = ZSTD_decompress(raw.data(), raw.size(), packed.data() + at, packed.size() - at);
        if (ZSTD_isError(size) || size != raw.size())
            return false;
        at = 0;
        uint32_t count = 0;
        if (!Take(raw, at, count))
            return false;
        ChunkMap chunks;
        for (uint32_t c = 0; c < count; ++c)
        {
            glm::ivec2 key(0);
            if (!Take(raw, at, key.x) || !Take(raw, at, key.y))
                return false;
            Chunk chunk;
            chunk.Version = m_Version;
            for (TileCell& cell : chunk.Cells)
            {
                if (!Take(raw, at, cell.Id) || !Take(raw, at, cell.Flags))
                    return false;
                chunk.Used += cell.IsEmpty() ? 0 : 1;
            }
            if (chunk.Used > 0)
                chunks.emplace(key, chunk);
        }
        m_Chunks = std::move(chunks);
        m_UnreadText.clear();
        ++m_Version;
        return true;
    }
}
