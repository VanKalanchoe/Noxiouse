#include "VoxelEdits.h"

#include "VoxelChunk.h"
#include "VoxelMaterialTable.h"
#include "VoxelWorld.h"

#include <xxhash.h>
#if defined(ZSTD_DLL_IMPORT) && (ZSTD_DLL_IMPORT == 1)
#error "ZSTD_DLL_IMPORT is defined: NoxCore links zstd statically (NoxCore/vendors/zstd)"
#endif
#include "../../../vendors/zstd/lib/zstd.h"

#include <algorithm>
#include <cstring>
#include <tuple>

namespace Nox::Voxel
{
    namespace
    {
        constexpr uint32_t Magic = 0x3145564Eu; // "NVE1"
        constexpr uint32_t FormatVersion = 1;

        struct Writer
        {
            std::vector<uint8_t> Bytes;
            template <typename T> void Put(const T& value)
            {
                const auto* p = reinterpret_cast<const uint8_t*>(&value);
                Bytes.insert(Bytes.end(), p, p + sizeof(T));
            }
            void PutBytes(const uint8_t* data, size_t size) { Bytes.insert(Bytes.end(), data, data + size); }
        };

        struct Reader
        {
            const uint8_t* Data = nullptr;
            size_t Size = 0, At = 0;
            bool Ok = true;
            template <typename T> T Get()
            {
                T value{};
                if (At + sizeof(T) > Size)
                {
                    Ok = false;
                    return value;
                }
                std::memcpy(&value, Data + At, sizeof(T));
                At += sizeof(T);
                return value;
            }
            const uint8_t* Take(size_t size)
            {
                if (At + size > Size)
                {
                    Ok = false;
                    return nullptr;
                }
                const uint8_t* p = Data + At;
                At += size;
                return p;
            }
        };

        // The uncompressed payload (what Encode compresses and Hash hashes).
        std::vector<uint8_t> Payload(const VoxelEdits& edits)
        {
            Writer w;
            w.Put(edits.GeneratorHash);
            w.Put(edits.Seed);
            w.Put(edits.VoxelSize);
            w.Put(static_cast<uint32_t>(edits.Chunks.size()));
            for (const VoxelEdits::ChunkSnapshot& chunk : edits.Chunks)
            {
                w.Put(chunk.Chunk.x);
                w.Put(chunk.Chunk.y);
                w.Put(chunk.Chunk.z);
                w.Put(static_cast<uint32_t>(chunk.Encoded.size()));
                w.PutBytes(chunk.Encoded.data(), chunk.Encoded.size());
            }
            w.Put(static_cast<uint32_t>(edits.Edits.size()));
            for (const VoxelEdits::Edit& edit : edits.Edits)
            {
                const VoxelBrush& b = edit.Brush;
                w.Put(static_cast<uint8_t>(b.Shape));
                w.Put(static_cast<uint8_t>(b.Operation));
                w.Put(b.Center.x);
                w.Put(b.Center.y);
                w.Put(b.Center.z);
                w.Put(b.HalfExtent.x);
                w.Put(b.HalfExtent.y);
                w.Put(b.HalfExtent.z);
                w.Put(b.NoiseAmplitude);
                w.Put(b.NoiseSeed);
                w.Put(static_cast<uint16_t>(std::min<size_t>(edit.MaterialName.size(), 0xffff)));
                w.PutBytes(reinterpret_cast<const uint8_t*>(edit.MaterialName.data()), std::min<size_t>(edit.MaterialName.size(), 0xffff));
            }
            return std::move(w.Bytes);
        }

        constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    }

    uint64_t VoxelEdits::Hash() const
    {
        if (!HashCached)
        {
            const std::vector<uint8_t> payload = Payload(*this);
            CachedHash = XXH3_64bits(payload.data(), payload.size());
            HashCached = true;
        }
        return CachedHash;
    }

    size_t VoxelEdits::BrushBytes() const
    {
        size_t bytes = 0;
        for (const Edit& edit : Edits)
            bytes += 2 + 4 * 8 + 2 + edit.MaterialName.size();
        return bytes;
    }

    std::vector<uint8_t> VoxelEdits::Encode() const
    {
        // Header: magic, version, the payload's size and its checksum (damage that still decompresses is caught too).
        const std::vector<uint8_t> payload = Payload(*this);
        std::vector<uint8_t> out(24 + ZSTD_compressBound(payload.size()));
        std::memcpy(out.data(), &Magic, 4);
        std::memcpy(out.data() + 4, &FormatVersion, 4);
        const uint64_t rawSize = payload.size();
        std::memcpy(out.data() + 8, &rawSize, 8);
        const uint64_t checksum = XXH3_64bits(payload.data(), payload.size());
        std::memcpy(out.data() + 16, &checksum, 8);
        const size_t compressed = ZSTD_compress(out.data() + 24, out.size() - 24, payload.data(), payload.size(), 3);
        out.resize(ZSTD_isError(compressed) ? 24 : 24 + compressed);
        return out;
    }

    bool VoxelEdits::Decode(const std::vector<uint8_t>& data, VoxelEdits& out, std::string& error)
    {
        out = VoxelEdits{};
        if (data.size() < 24)
        {
            error = "too short";
            return false;
        }
        uint32_t magic = 0, version = 0;
        uint64_t rawSize = 0;
        std::memcpy(&magic, data.data(), 4);
        std::memcpy(&version, data.data() + 4, 4);
        std::memcpy(&rawSize, data.data() + 8, 8);
        if (magic != Magic)
        {
            error = "not voxel edits";
            return false;
        }
        if (version != FormatVersion)
        {
            error = "voxel edits version " + std::to_string(version) + " (this engine reads " + std::to_string(FormatVersion) + ")";
            return false;
        }
        if (rawSize > (1ull << 31))
        {
            error = "implausible size";
            return false;
        }
        uint64_t checksum = 0;
        std::memcpy(&checksum, data.data() + 16, 8);
        std::vector<uint8_t> payload(rawSize);
        const size_t got = ZSTD_decompress(payload.data(), payload.size(), data.data() + 24, data.size() - 24);
        if (ZSTD_isError(got) || got != rawSize)
        {
            error = "damaged (decompression failed)";
            return false;
        }
        if (XXH3_64bits(payload.data(), payload.size()) != checksum)
        {
            error = "damaged (checksum)";
            return false;
        }
        Reader r{ payload.data(), payload.size() };
        out.GeneratorHash = r.Get<uint64_t>();
        out.Seed = r.Get<int32_t>();
        out.VoxelSize = r.Get<float>();
        const uint32_t chunks = r.Get<uint32_t>();
        for (uint32_t i = 0; i < chunks && r.Ok; ++i)
        {
            ChunkSnapshot snapshot;
            snapshot.Chunk.x = r.Get<int32_t>();
            snapshot.Chunk.y = r.Get<int32_t>();
            snapshot.Chunk.z = r.Get<int32_t>();
            const uint32_t size = r.Get<uint32_t>();
            const uint8_t* bytes = r.Take(size);
            if (!bytes)
                break;
            snapshot.Encoded.assign(bytes, bytes + size);
            out.Chunks.push_back(std::move(snapshot));
        }
        const uint32_t edits = r.Get<uint32_t>();
        for (uint32_t i = 0; i < edits && r.Ok; ++i)
        {
            Edit edit;
            VoxelBrush& b = edit.Brush;
            const uint8_t shape = r.Get<uint8_t>(), operation = r.Get<uint8_t>();
            b.Center.x = r.Get<int32_t>();
            b.Center.y = r.Get<int32_t>();
            b.Center.z = r.Get<int32_t>();
            b.HalfExtent.x = r.Get<int32_t>();
            b.HalfExtent.y = r.Get<int32_t>();
            b.HalfExtent.z = r.Get<int32_t>();
            b.NoiseAmplitude = r.Get<int32_t>();
            b.NoiseSeed = r.Get<uint32_t>();
            const uint16_t length = r.Get<uint16_t>();
            const uint8_t* name = r.Take(length);
            if (!r.Ok || shape > 2 || operation > 2)
            {
                r.Ok = false;
                break;
            }
            b.Shape = static_cast<BrushShape>(shape);
            b.Operation = static_cast<BrushOperation>(operation);
            edit.MaterialName.assign(reinterpret_cast<const char*>(name), length);
            out.Edits.push_back(std::move(edit));
        }
        if (!r.Ok || r.At != r.Size)
        {
            error = "damaged (truncated or malformed records)";
            out = VoxelEdits{};
            return false;
        }
        return true;
    }

    std::string VoxelEdits::EncodeText() const
    {
        const std::vector<uint8_t> bytes = Encode();
        std::string text;
        text.reserve((bytes.size() + 2) / 3 * 4);
        for (size_t i = 0; i < bytes.size(); i += 3)
        {
            const uint32_t n = (uint32_t(bytes[i]) << 16) | (i + 1 < bytes.size() ? uint32_t(bytes[i + 1]) << 8 : 0u) |
                               (i + 2 < bytes.size() ? uint32_t(bytes[i + 2]) : 0u);
            text += kBase64[(n >> 18) & 63];
            text += kBase64[(n >> 12) & 63];
            text += i + 1 < bytes.size() ? kBase64[(n >> 6) & 63] : '=';
            text += i + 2 < bytes.size() ? kBase64[n & 63] : '=';
        }
        return text;
    }

    bool VoxelEdits::DecodeText(const std::string& text, VoxelEdits& out, std::string& error)
    {
        auto value = [](char c) -> int
        {
            if (c >= 'A' && c <= 'Z') return c - 'A';
            if (c >= 'a' && c <= 'z') return c - 'a' + 26;
            if (c >= '0' && c <= '9') return c - '0' + 52;
            if (c == '+') return 62;
            if (c == '/') return 63;
            return -1;
        };
        std::vector<uint8_t> bytes;
        bytes.reserve(text.size() / 4 * 3);
        uint32_t buffer = 0;
        int bits = 0;
        for (char c : text)
        {
            if (c == '=' || c == '\n' || c == '\r' || c == ' ')
                continue;
            const int v = value(c);
            if (v < 0)
            {
                error = "not base64";
                return false;
            }
            buffer = (buffer << 6) | static_cast<uint32_t>(v);
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                bytes.push_back(static_cast<uint8_t>((buffer >> bits) & 0xffu));
            }
        }
        return Decode(bytes, out, error);
    }

    std::shared_ptr<const VoxelEdits> VoxelEdits::With(const VoxelBrush& brush, const std::string& materialName) const
    {
        auto next = std::make_shared<VoxelEdits>(*this);
        next->HashCached = false;
        Edit edit;
        edit.Brush = brush;
        edit.Brush.Material = Air; // (resolved by name when applied)
        edit.MaterialName = brush.Operation == BrushOperation::Subtract ? std::string() : materialName;
        next->Edits.push_back(std::move(edit));
        return next;
    }

    std::shared_ptr<const VoxelEdits> VoxelEdits::Compacted(const VoxelWorld& world, const std::vector<glm::ivec3>& touched,
                                                           const std::function<const std::vector<uint8_t>*(const glm::ivec3&)>& stored) const
    {
        auto next = std::make_shared<VoxelEdits>();
        next->GeneratorHash = GeneratorHash;
        next->Seed = Seed;
        next->VoxelSize = VoxelSize;
        std::vector<glm::ivec3> chunks = touched;
        for (const ChunkSnapshot& snapshot : Chunks)
            chunks.push_back(snapshot.Chunk);
        std::sort(chunks.begin(), chunks.end(), [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x); });
        chunks.erase(std::unique(chunks.begin(), chunks.end()), chunks.end());
        for (const glm::ivec3& chunk : chunks)
        {
            // Every one, even one dug empty (without its snapshot the generator would fill it again).
            ChunkSnapshot snapshot;
            snapshot.Chunk = chunk;
            if (const VoxelChunk* data = world.Find(chunk))
                snapshot.Encoded = data->Encode();
            else if (const std::vector<uint8_t>* encoded = stored ? stored(chunk) : nullptr)
                snapshot.Encoded = *encoded; // (streamed out: as it was kept)
            else
                snapshot.Encoded = VoxelChunk().Encode();
            next->Chunks.push_back(std::move(snapshot));
        }
        return next;
    }

    std::vector<glm::ivec3> VoxelEdits::ApplyTo(VoxelWorld& world, const VoxelMaterialTable& table, const std::function<bool(const glm::ivec3&)>& mayLoad,
                                                uint32_t& missingMaterials) const
    {
        std::vector<glm::ivec3> touched;
        missingMaterials = 0;
        for (const ChunkSnapshot& snapshot : Chunks)
        {
            auto chunk = std::make_unique<VoxelChunk>();
            std::string error;
            if (VoxelChunk::Decode(snapshot.Encoded, *chunk, error) && world.Insert(snapshot.Chunk, std::move(chunk)))
                touched.push_back(snapshot.Chunk);
        }
        for (const Edit& edit : Edits)
        {
            VoxelBrush brush = edit.Brush;
            if (brush.Operation != BrushOperation::Subtract)
            {
                brush.Material = table.Find(edit.MaterialName);
                if (brush.Material == Air)
                {
                    ++missingMaterials;
                    continue;
                }
            }
            const BrushResult result = ApplyBrush(world, brush, mayLoad);
            touched.insert(touched.end(), result.ChangedChunks.begin(), result.ChangedChunks.end());
            touched.insert(touched.end(), result.LoadedChunks.begin(), result.LoadedChunks.end());
        }
        std::sort(touched.begin(), touched.end(), [](const glm::ivec3& a, const glm::ivec3& b) { return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x); });
        touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
        return touched;
    }
}
