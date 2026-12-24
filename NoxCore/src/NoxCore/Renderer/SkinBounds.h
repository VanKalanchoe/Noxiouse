#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "DataTypes.h"

namespace Nox
{
    // Where a skinned mesh really is in any pose (Unreal keeps bounds per bone for the same reason): a sphere around the vertices each bone
    // moves, in the bind pose. A skinned vertex is a weighted average of where its bones would put it, so the box around the spheres as
    // their bones move them holds every vertex. Morph targets reach at most their longest offset times their weight farther.
    struct SkinBounds
    {
        struct Bone
        {
            uint32_t Index = 0;
            glm::vec3 Center{ 0.0f };
            float Radius = 0.0f;
        };
        std::vector<Bone> Bones;
        std::vector<float> MorphReach; // per morph target: its longest offset

        struct Box
        {
            glm::vec3 Min{ std::numeric_limits<float>::max() };
            glm::vec3 Max{ std::numeric_limits<float>::lowest() };
            bool IsValid() const { return Min.x <= Max.x && Min.y <= Max.y && Min.z <= Max.z; }
        };

        static SkinBounds Build(std::span<const shaderio::Vertex> vertices, std::span<const MorphTarget> morphs)
        {
            SkinBounds result;
            std::vector<Box> boxes;
            const auto influences = [&](const shaderio::Vertex& vertex, auto&& take)
            {
                for (int i = 0; i < 4; ++i)
                    if (vertex.boneWeights[i] > 0.0f)
                        take(vertex.boneIDs[i]);
            };
            for (const shaderio::Vertex& vertex : vertices)
                influences(vertex, [&](uint32_t bone)
                {
                    if (boxes.size() <= bone)
                        boxes.resize(bone + 1);
                    boxes[bone].Min = glm::min(boxes[bone].Min, vertex.pos);
                    boxes[bone].Max = glm::max(boxes[bone].Max, vertex.pos);
                });
            std::vector<float> radii(boxes.size(), 0.0f);
            for (const shaderio::Vertex& vertex : vertices)
                influences(vertex, [&](uint32_t bone) { radii[bone] = std::max(radii[bone], glm::distance(vertex.pos, 0.5f * (boxes[bone].Min + boxes[bone].Max))); });
            for (uint32_t bone = 0; bone < boxes.size(); ++bone)
                if (boxes[bone].IsValid())
                    result.Bones.push_back({ bone, 0.5f * (boxes[bone].Min + boxes[bone].Max), radii[bone] });
            for (const MorphTarget& morph : morphs)
            {
                float reach = 0.0f;
                for (const glm::vec3& offset : morph.Positions)
                    reach = std::max(reach, glm::length(offset));
                result.MorphReach.push_back(reach);
            }
            return result;
        }

        // The box around the mesh as `bones` pose it (its joint matrices), in the mesh's space. Invalid when a bone has no matrix.
        Box Pose(std::span<const glm::mat4> bones, std::span<const float> morphWeights) const
        {
            float reach = 0.0f;
            for (size_t target = 0; target < std::min(MorphReach.size(), morphWeights.size()); ++target)
                reach += std::abs(morphWeights[target]) * MorphReach[target];
            Box box;
            for (const Bone& bone : Bones)
            {
                if (bone.Index >= bones.size())
                    return {};
                const glm::mat4& matrix = bones[bone.Index];
                const glm::vec3 center(matrix * glm::vec4(bone.Center, 1.0f));
                // A sphere through any linear map: along each axis as far as the map's row is long (0.1 % for the packed weights' rounding).
                const glm::vec3 extent = 1.001f * (bone.Radius + reach) *
                                         glm::vec3(glm::length(glm::vec3(matrix[0].x, matrix[1].x, matrix[2].x)), glm::length(glm::vec3(matrix[0].y, matrix[1].y, matrix[2].y)),
                                                   glm::length(glm::vec3(matrix[0].z, matrix[1].z, matrix[2].z)));
                box.Min = glm::min(box.Min, center - extent);
                box.Max = glm::max(box.Max, center + extent);
            }
            return box;
        }
    };
}
