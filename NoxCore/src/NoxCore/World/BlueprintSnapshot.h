#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Nox
{
    struct BlueprintNode
    {
        uint32_t LocalId = 0;
        std::string TypeId;
        glm::dvec3 RelativePosition{ 0.0 };
        glm::dquat RelativeRotation{ 1.0, 0.0, 0.0, 0.0 };
        glm::vec3 Scale{ 1.0f };
        std::unordered_map<std::string, std::string> Properties;
    };

    struct BlueprintEdge
    {
        uint32_t FromLocalId = 0;
        uint32_t ToLocalId = 0;
        std::string EdgeType;
        uint32_t FromSocket = 0;
        uint32_t ToSocket = 0;
    };

    struct StampedBlueprintNode
    {
        uint64_t WorldId = 0;
        uint32_t SourceLocalId = 0;
        std::string TypeId;
        glm::dvec3 WorldPosition{ 0.0 };
        glm::dquat WorldRotation{ 1.0, 0.0, 0.0, 0.0 };
        glm::vec3 Scale{ 1.0f };
        std::unordered_map<std::string, std::string> Properties;
    };

    struct StampedBlueprintEdge
    {
        uint64_t FromWorldId = 0;
        uint64_t ToWorldId = 0;
        std::string EdgeType;
        uint32_t FromSocket = 0;
        uint32_t ToSocket = 0;
    };

    // Runtime sub-graph blueprint snapshot (GS7): serializes arbitrary entity/node sets + internal
    // link topology into a zstd-compressed base64 string and stamps them at any world transform + yaw
    // with automatic internal ID remapping.
    struct BlueprintSnapshot
    {
        std::string Name;
        std::vector<BlueprintNode> Nodes;
        std::vector<BlueprintEdge> Edges;

        // Encodes to a compact zstd-compressed binary blob.
        bool EncodeBinary(std::vector<uint8_t>& outBytes) const;
        bool DecodeBinary(const uint8_t* data, size_t size);

        // Encodes/decodes as a shareable base64 string (prefixed with "NOXBP1:").
        std::string EncodeBase64() const;
        bool DecodeBase64(std::string_view encoded);

        // Stamps the blueprint at (worldOrigin, yawRadians), generating fresh world IDs and remapping all edges.
        void StampAt(const glm::dvec3& worldOrigin, double yawRadians,
                     const std::function<uint64_t()>& idGenerator,
                     std::vector<StampedBlueprintNode>& outNodes,
                     std::vector<StampedBlueprintEdge>& outEdges) const;
    };
}
