// Offline unit tests for ModelInstance::NodeWorldTransforms -- where a placed model's node entities end up, and where the Mesh window's
// preview draws each node's geometry (one function for both, so the preview cannot drift from the scene).
#include "NoxCore/Scene/ModelInstance.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

static void TestModelNodeWorldTransforms()
{
    SECTION("ModelInstance::NodeWorldTransforms: parent chains, children before parents, roots, file layout, outside scene, loops");

    auto local = [](const Nox::MeshNodeData& node)
    { return glm::translate(glm::mat4(1.0f), node.Translation) * glm::mat4_cast(node.Rotation) * glm::scale(glm::mat4(1.0f), node.Scale); };
    // (5e-2: the scene keeps Euler angles, so a 90 degree turn goes through the same quaternion -> Euler round trip here)
    auto matricesClose = [](const glm::mat4& a, const glm::mat4& b)
    {
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                if (std::abs(a[column][row] - b[column][row]) > 5e-2f)
                    return false;
        return true;
    };

    std::vector<Nox::MeshNodeData> nodes(6);
    nodes[0].Translation = { 100.0f, 0.0f, 0.0f };
    nodes[0].Rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    nodes[1].Parent = 2; // a grandchild listed before its parent
    nodes[1].Translation = { 10.0f, 0.0f, 0.0f };
    nodes[2].Parent = 0;
    nodes[2].Translation = { 0.0f, 50.0f, 0.0f };
    nodes[2].Scale = glm::vec3(2.0f);
    nodes[3].Parent = Nox::MeshNodeData::OutsideScene;
    nodes[3].Translation = glm::vec3(7.0f);
    nodes[4].Parent = Nox::MeshNodeData::FileLayoutParent;
    nodes[4].Translation = { 1.0f, 2.0f, 3.0f };
    nodes[5].Parent = 5; // its own parent
    nodes[5].Translation = { 0.0f, 0.0f, 9.0f };

    const std::vector<glm::mat4> world = Nox::ModelInstance::NodeWorldTransforms(nodes);
    CHECK(world.size() == nodes.size(), "one matrix per node (got {})", world.size());
    CHECK(matricesClose(world[0], local(nodes[0])), "a root keeps its local transform");
    CHECK(matricesClose(world[2], local(nodes[0]) * local(nodes[2])), "a child = its parent's world * its local");
    CHECK(matricesClose(world[1], local(nodes[0]) * local(nodes[2]) * local(nodes[1])), "a grandchild listed before its parent still gets the whole chain");
    const glm::vec3 origin = glm::vec3(world[1] * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    CHECK(glm::length(origin - glm::vec3(100.0f, 50.0f, -20.0f)) < 5e-2f, "the grandchild's origin is at (100, 50, -20) (got {:.2f}, {:.2f}, {:.2f})",
          origin.x, origin.y, origin.z);
    CHECK(matricesClose(world[3], local(nodes[3])), "a node outside the glTF scene keeps its local transform");
    CHECK(matricesClose(world[4], local(nodes[4])), "a file-layout node keeps its (world) transform");
    CHECK(matricesClose(world[5], local(nodes[5])), "a node that is its own parent is cut loose");

    std::vector<Nox::MeshNodeData> loop(2);
    loop[0].Parent = 1;
    loop[1].Parent = 0;
    CHECK(Nox::ModelInstance::NodeWorldTransforms(loop).size() == 2, "a two-node parent loop terminates");
}
