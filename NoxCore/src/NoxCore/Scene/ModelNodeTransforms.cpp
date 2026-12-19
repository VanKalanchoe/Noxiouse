// ModelInstance::NodeWorldTransforms on its own: plain math over a model's node list, with no Scene, asset or Application references,
// so NoxToolsTest (Tests/ModelNodeTests.inl) links it without pulling in the engine's start-up (Application.cpp holds SDL's main).
#include "ModelInstance.h"

#include "NoxCore/Math/Math.h"

#include <cstdint>
#include <vector>

namespace Nox
{
    namespace
    {
        // A node's local transform as the scene keeps it (Euler angles, like ModelInstance.cpp's spawn), so the preview and the
        // spawned entities agree.
        TransformComponent nodeTransform(const MeshNodeData& node)
        {
            TransformComponent transform;
            transform.Translation = glm::dvec3(node.Translation);
            transform.Rotation = glm::eulerAngles(node.Rotation);
            transform.Scale = node.Scale;
            return transform;
        }
    }

    std::vector<glm::mat4> ModelInstance::NodeWorldTransforms(const std::vector<MeshNodeData>& nodes)
    {
        const size_t count = nodes.size();
        std::vector<glm::mat4> world(count, glm::mat4(1.0f));
        std::vector<uint8_t> state(count, 0); // 0 not reached, 1 on the current chain, 2 done
        std::vector<size_t> chain;
        for (size_t start = 0; start < count; ++start)
        {
            // Walk up to a done node or a root, then compute downwards: parents before children, without recursion.
            chain.clear();
            size_t at = start;
            while (state[at] == 0)
            {
                state[at] = 1;
                chain.push_back(at);
                const int32_t parent = nodes[at].Parent;
                if (parent < 0 || parent >= static_cast<int32_t>(count) || state[static_cast<size_t>(parent)] == 1)
                    break; // a root (or a loop closing: that link is cut)
                at = static_cast<size_t>(parent);
            }
            for (size_t i = chain.size(); i-- > 0;)
            {
                const size_t index = chain[i];
                const MeshNodeData& node = nodes[index];
                const glm::mat4 local = Math::ToFloat(nodeTransform(node).GetTransform());
                const int32_t parent = node.Parent;
                const bool linked = parent >= 0 && parent < static_cast<int32_t>(count) && state[static_cast<size_t>(parent)] == 2;
                world[index] = linked ? world[static_cast<size_t>(parent)] * local : local;
                state[index] = 2;
            }
        }
        return world;
    }
}
