#include "BlueprintSnapshot.h"

#include <cstring>
#include <zstd.h>

namespace Nox
{
    namespace
    {
        constexpr uint32_t kBpMagic = 0x4E4F5842u; // "NOXB"
        constexpr uint32_t kBpVersion = 1u;
        constexpr std::string_view kBase64Prefix = "NOXBP1:";
        constexpr const char kB64Table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        struct ByteWriter
        {
            std::vector<uint8_t> Buf;
            template<typename T>
            void Write(const T& v)
            {
                const size_t off = Buf.size();
                Buf.resize(off + sizeof(T));
                std::memcpy(Buf.data() + off, &v, sizeof(T));
            }
            void WriteString(const std::string& s)
            {
                Write<uint32_t>(static_cast<uint32_t>(s.size()));
                if (!s.empty())
                {
                    const size_t off = Buf.size();
                    Buf.resize(off + s.size());
                    std::memcpy(Buf.data() + off, s.data(), s.size());
                }
            }
        };

        struct ByteReader
        {
            const uint8_t* Data = nullptr;
            size_t Size = 0;
            size_t Pos = 0;

            template<typename T>
            bool Read(T& out)
            {
                if (Pos + sizeof(T) > Size)
                    return false;
                std::memcpy(&out, Data + Pos, sizeof(T));
                Pos += sizeof(T);
                return true;
            }

            bool ReadString(std::string& out)
            {
                uint32_t len = 0;
                if (!Read(len) || Pos + len > Size)
                    return false;
                out.assign(reinterpret_cast<const char*>(Data + Pos), len);
                Pos += len;
                return true;
            }
        };

        std::string Base64Encode(const std::vector<uint8_t>& bytes)
        {
            std::string out;
            out.reserve(((bytes.size() + 2) / 3) * 4);
            for (size_t i = 0; i < bytes.size(); i += 3)
            {
                const uint32_t n = (static_cast<uint32_t>(bytes[i]) << 16) |
                                   (i + 1 < bytes.size() ? (static_cast<uint32_t>(bytes[i + 1]) << 8) : 0u) |
                                   (i + 2 < bytes.size() ? static_cast<uint32_t>(bytes[i + 2]) : 0u);
                out.push_back(kB64Table[(n >> 18) & 63u]);
                out.push_back(kB64Table[(n >> 12) & 63u]);
                out.push_back(i + 1 < bytes.size() ? kB64Table[(n >> 6) & 63u] : '=');
                out.push_back(i + 2 < bytes.size() ? kB64Table[n & 63u] : '=');
            }
            return out;
        }

        bool Base64Decode(std::string_view input, std::vector<uint8_t>& out)
        {
            out.clear();
            auto decodeChar = [](char c) -> int
            {
                if (c >= 'A' && c <= 'Z') return c - 'A';
                if (c >= 'a' && c <= 'z') return c - 'a' + 26;
                if (c >= '0' && c <= '9') return c - '0' + 52;
                if (c == '+') return 62;
                if (c == '/') return 63;
                return -1;
            };

            int val = 0, valb = -8;
            for (char c : input)
            {
                if (c == '=') break;
                if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
                const int d = decodeChar(c);
                if (d < 0) return false;
                val = (val << 6) + d;
                valb += 6;
                if (valb >= 0)
                {
                    out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
                    valb -= 8;
                }
            }
            return true;
        }
    }

    bool BlueprintSnapshot::EncodeBinary(std::vector<uint8_t>& outBytes) const
    {
        ByteWriter w;
        w.Write(kBpMagic);
        w.Write(kBpVersion);
        w.WriteString(Name);
        w.Write<uint32_t>(static_cast<uint32_t>(Nodes.size()));
        for (const BlueprintNode& n : Nodes)
        {
            w.Write(n.LocalId);
            w.WriteString(n.TypeId);
            w.Write(n.RelativePosition);
            w.Write(n.RelativeRotation);
            w.Write(n.Scale);
            w.Write<uint32_t>(static_cast<uint32_t>(n.Properties.size()));
            for (const auto& [k, v] : n.Properties)
            {
                w.WriteString(k);
                w.WriteString(v);
            }
        }
        w.Write<uint32_t>(static_cast<uint32_t>(Edges.size()));
        for (const BlueprintEdge& e : Edges)
        {
            w.Write(e.FromLocalId);
            w.Write(e.ToLocalId);
            w.WriteString(e.EdgeType);
            w.Write(e.FromSocket);
            w.Write(e.ToSocket);
        }

        const size_t bound = ZSTD_compressBound(w.Buf.size());
        outBytes.resize(sizeof(uint32_t) + bound);
        const uint32_t rawSize = static_cast<uint32_t>(w.Buf.size());
        std::memcpy(outBytes.data(), &rawSize, sizeof(uint32_t));
        const size_t compressed = ZSTD_compress(outBytes.data() + sizeof(uint32_t), bound, w.Buf.data(), w.Buf.size(), 3);
        if (ZSTD_isError(compressed))
        {
            outBytes.clear();
            return false;
        }
        outBytes.resize(sizeof(uint32_t) + compressed);
        return true;
    }

    bool BlueprintSnapshot::DecodeBinary(const uint8_t* data, size_t size)
    {
        if (!data || size <= sizeof(uint32_t))
            return false;

        uint32_t rawSize = 0;
        std::memcpy(&rawSize, data, sizeof(uint32_t));
        if (rawSize == 0 || rawSize > (64u * 1024u * 1024u))
            return false;

        std::vector<uint8_t> raw(rawSize);
        const size_t res = ZSTD_decompress(raw.data(), rawSize, data + sizeof(uint32_t), size - sizeof(uint32_t));
        if (ZSTD_isError(res) || res != rawSize)
            return false;

        ByteReader r{ raw.data(), raw.size(), 0 };
        uint32_t magic = 0, version = 0, nodeCount = 0, edgeCount = 0;
        if (!r.Read(magic) || magic != kBpMagic || !r.Read(version) || version != kBpVersion)
            return false;

        BlueprintSnapshot parsed;
        if (!r.ReadString(parsed.Name) || !r.Read(nodeCount))
            return false;
        parsed.Nodes.resize(nodeCount);
        for (uint32_t i = 0; i < nodeCount; ++i)
        {
            BlueprintNode& n = parsed.Nodes[i];
            uint32_t propCount = 0;
            if (!r.Read(n.LocalId) || !r.ReadString(n.TypeId) || !r.Read(n.RelativePosition) ||
                !r.Read(n.RelativeRotation) || !r.Read(n.Scale) || !r.Read(propCount))
                return false;
            for (uint32_t p = 0; p < propCount; ++p)
            {
                std::string k, v;
                if (!r.ReadString(k) || !r.ReadString(v))
                    return false;
                n.Properties.emplace(std::move(k), std::move(v));
            }
        }
        if (!r.Read(edgeCount))
            return false;
        parsed.Edges.resize(edgeCount);
        for (uint32_t i = 0; i < edgeCount; ++i)
        {
            BlueprintEdge& e = parsed.Edges[i];
            if (!r.Read(e.FromLocalId) || !r.Read(e.ToLocalId) || !r.ReadString(e.EdgeType) ||
                !r.Read(e.FromSocket) || !r.Read(e.ToSocket))
                return false;
        }

        *this = std::move(parsed);
        return true;
    }

    std::string BlueprintSnapshot::EncodeBase64() const
    {
        std::vector<uint8_t> bytes;
        if (!EncodeBinary(bytes))
            return {};
        return std::string(kBase64Prefix) + Base64Encode(bytes);
    }

    bool BlueprintSnapshot::DecodeBase64(std::string_view encoded)
    {
        if (encoded.substr(0, kBase64Prefix.size()) != kBase64Prefix)
            return false;
        std::vector<uint8_t> bytes;
        if (!Base64Decode(encoded.substr(kBase64Prefix.size()), bytes))
            return false;
        return DecodeBinary(bytes.data(), bytes.size());
    }

    void BlueprintSnapshot::StampAt(const glm::dvec3& worldOrigin, double yawRadians,
                                    const std::function<uint64_t()>& idGenerator,
                                    std::vector<StampedBlueprintNode>& outNodes,
                                    std::vector<StampedBlueprintEdge>& outEdges) const
    {
        outNodes.clear();
        outEdges.clear();
        if (!idGenerator)
            return;

        const glm::dquat yawQ = glm::angleAxis(yawRadians, glm::dvec3(0.0, 1.0, 0.0));
        std::unordered_map<uint32_t, uint64_t> localToWorldId;
        localToWorldId.reserve(Nodes.size());
        outNodes.reserve(Nodes.size());

        for (const BlueprintNode& n : Nodes)
        {
            const uint64_t newId = idGenerator();
            localToWorldId[n.LocalId] = newId;

            StampedBlueprintNode sn;
            sn.WorldId = newId;
            sn.SourceLocalId = n.LocalId;
            sn.TypeId = n.TypeId;
            sn.WorldPosition = worldOrigin + (yawQ * n.RelativePosition);
            sn.WorldRotation = glm::normalize(yawQ * n.RelativeRotation);
            sn.Scale = n.Scale;
            sn.Properties = n.Properties;
            outNodes.push_back(std::move(sn));
        }

        outEdges.reserve(Edges.size());
        for (const BlueprintEdge& e : Edges)
        {
            auto itA = localToWorldId.find(e.FromLocalId);
            auto itB = localToWorldId.find(e.ToLocalId);
            if (itA == localToWorldId.end() || itB == localToWorldId.end())
                continue;
            outEdges.push_back(StampedBlueprintEdge{ itA->second, itB->second, e.EdgeType, e.FromSocket, e.ToSocket });
        }
    }
}
