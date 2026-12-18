#include "NodeGraphSerializer.h"
#include "NoxCore/Core/VirtualFileSystem.h"

#include <fstream>
#include <type_traits>

#include <yaml-cpp/yaml.h>

#include "NoxCore/Core/Log.h"
#include "NoxCore/NodeGraph/NodeType.h"

namespace YAML
{
    template <>
    struct convert<glm::vec2>
    {
        static Node encode(const glm::vec2& rhs)
        {
            Node node;
            node.push_back(rhs.x);
            node.push_back(rhs.y);
            node.SetStyle(EmitterStyle::Flow);
            return node;
        }

        static bool decode(const Node& node, glm::vec2& rhs)
        {
            if (!node.IsSequence() || node.size() != 2)
                return false;

            rhs.x = node[0].as<float>();
            rhs.y = node[1].as<float>();
            return true;
        }
    };
}

namespace Nox
{
    // Without this, `out << someGlmVec2` doesn't go through YAML::convert<glm::vec2> above at all -- Emitter's
    // operator<< has no overload for glm::vec2, so ADL falls through to GLM's own templated stream operator
    // (found via the vec2 argument, matching any stream-like type including Emitter&) and silently writes
    // "vec2(x, y)" text instead of a YAML sequence, which then fails to parse back on load. An exact, non-
    // template overload in this same namespace wins over that ADL candidate. SceneSerializer.cpp needs the
    // identical fix for the identical reason and already has its own copy -- `static` here (internal linkage)
    // so the two definitions don't collide at link time; ordinary unqualified lookup still finds this one from
    // anywhere in this translation unit, which is all it needs to do.
    static YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec2& v)
    {
        out << YAML::Flow;
        out << YAML::BeginSeq << v.x << v.y << YAML::EndSeq;
        return out;
    }

    // NodeGraphValue's alternatives, one short tag each, so a value round-trips to the exact variant
    // alternative it was -- a bare scalar like "1" is ambiguous between Int/U64/Float/Bool without this.
    void NodeGraphSerializer::EmitValue(YAML::Emitter& out, const NodeGraphValue& value)
    {
        out << YAML::BeginMap;
        std::visit([&out](auto&& v)
        {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, bool>)
                out << YAML::Key << "Bool" << YAML::Value << v;
            else if constexpr (std::is_same_v<T, int32_t>)
                out << YAML::Key << "Int" << YAML::Value << v;
            else if constexpr (std::is_same_v<T, float>)
                out << YAML::Key << "Float" << YAML::Value << v;
            else if constexpr (std::is_same_v<T, glm::vec2>)
                out << YAML::Key << "Vec2" << YAML::Value << v;
            else if constexpr (std::is_same_v<T, uint64_t>)
                out << YAML::Key << "U64" << YAML::Value << v;
            else if constexpr (std::is_same_v<T, std::string>)
                out << YAML::Key << "Str" << YAML::Value << v;
            else if constexpr (std::is_same_v<T, NodeGraphCurve>)
            {
                out << YAML::Key << "Curve" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                for (const glm::vec2& key : v.Keys)
                    out << YAML::Flow << YAML::BeginSeq << key.x << key.y << YAML::EndSeq;
                out << YAML::EndSeq;
                if (v.Smooth)
                    out << YAML::Key << "Smooth" << YAML::Value << true;
            }
            else if constexpr (std::is_same_v<T, glm::vec4>)
                out << YAML::Key << "Vec4" << YAML::Value << YAML::Flow << YAML::BeginSeq << v.x << v.y << v.z << v.w << YAML::EndSeq;
        }, value);
        out << YAML::EndMap;
    }

    bool NodeGraphSerializer::ReadValue(const YAML::Node& node, NodeGraphValue& value)
    {
        if (node["Bool"]) { value = node["Bool"].as<bool>(); return true; }
        if (node["Int"]) { value = node["Int"].as<int32_t>(); return true; }
        if (node["Float"]) { value = node["Float"].as<float>(); return true; }
        if (node["Vec2"]) { value = node["Vec2"].as<glm::vec2>(); return true; }
        if (node["U64"]) { value = node["U64"].as<uint64_t>(); return true; }
        if (const YAML::Node v = node["Vec4"]; v && v.IsSequence() && v.size() == 4)
        {
            value = glm::vec4(v[0].as<float>(), v[1].as<float>(), v[2].as<float>(), v[3].as<float>());
            return true;
        }
        if (node["Str"]) { value = node["Str"].as<std::string>(); return true; }
        if (const YAML::Node keys = node["Curve"])
        {
            NodeGraphCurve curve;
            for (const YAML::Node& key : keys)
                if (key.IsSequence() && key.size() >= 2)
                    curve.Keys.emplace_back(key[0].as<float>(), key[1].as<float>());
            std::sort(curve.Keys.begin(), curve.Keys.end(), [](const glm::vec2& a, const glm::vec2& b) { return a.x < b.x; });
            curve.Smooth = node["Smooth"] && node["Smooth"].as<bool>();
            value = std::move(curve);
            return true;
        }
        return false;
    }

    namespace
    {
        void EmitGraph(YAML::Emitter& out, const NodeGraph& graph, const std::string& parentDomain = {});
        void ReadGraph(const YAML::Node& data, NodeGraph& graph);

        void EmitNode(YAML::Emitter& out, const GraphNode& node, const std::string& domain)
        {
            out << YAML::BeginMap;
            out << YAML::Key << "Id" << YAML::Value << node.Id;
            out << YAML::Key << "Type" << YAML::Value << node.TypeName;
            // The version of its type (written from version 2 on: a file without one holds version 1, so older files stay as they
            // were and a node whose type changed its pins is upgraded when read).
            uint32_t version = node.TypeVersion;
            if (version == 0)
                if (const NodeTypeDesc* type = NodeTypeRegistry::Find(domain, node.TypeName))
                    version = type->Version;
            if (version > 1)
                out << YAML::Key << "Version" << YAML::Value << version;
            out << YAML::Key << "Position" << YAML::Value << node.EditorPosition;

            out << YAML::Key << "Properties" << YAML::Value << YAML::BeginSeq;
            for (const auto& [name, value] : node.Properties)
            {
                out << YAML::BeginMap;
                out << YAML::Key << "Name" << YAML::Value << name;
                out << YAML::Key << "Value";
                NodeGraphSerializer::EmitValue(out, value);
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;

            // A state machine's states and the transitions between them; absent for ordinary nodes.
            if (!node.SubGraphs.empty())
            {
                out << YAML::Key << "SubGraphs" << YAML::Value << YAML::BeginSeq;
                for (const NodeSubGraph& subGraph : node.SubGraphs)
                {
                    out << YAML::BeginMap;
                    out << YAML::Key << "Id" << YAML::Value << subGraph.Id;
                    out << YAML::Key << "Name" << YAML::Value << subGraph.Name;
                    out << YAML::Key << "Position" << YAML::Value << subGraph.EditorPosition;
                    out << YAML::Key << "Graph" << YAML::Value;
                    EmitGraph(out, subGraph.Graph, domain);
                    out << YAML::EndMap;
                }
                out << YAML::EndSeq;
            }
            if (!node.Transitions.empty())
            {
                out << YAML::Key << "Transitions" << YAML::Value << YAML::BeginSeq;
                for (const NodeTransition& transition : node.Transitions)
                {
                    out << YAML::BeginMap;
                    out << YAML::Key << "From" << YAML::Value << transition.FromState;
                    out << YAML::Key << "To" << YAML::Value << transition.ToState;
                    out << YAML::Key << "Duration" << YAML::Value << transition.Duration;
                    out << YAML::Key << "EaseInOut" << YAML::Value << transition.EaseInOut;
                    if (transition.AtStateEnd)
                        out << YAML::Key << "AtStateEnd" << YAML::Value << true;
                    out << YAML::Key << "Rules" << YAML::Value << YAML::BeginSeq;
                    for (const TransitionRule& rule : transition.Rules)
                    {
                        out << YAML::BeginMap;
                        out << YAML::Key << "Parameter" << YAML::Value << rule.Parameter;
                        out << YAML::Key << "Compare" << YAML::Value << static_cast<int>(rule.Compare);
                        out << YAML::Key << "Value";
                        NodeGraphSerializer::EmitValue(out, rule.Value);
                        out << YAML::EndMap;
                    }
                    out << YAML::EndSeq;
                    out << YAML::EndMap;
                }
                out << YAML::EndSeq;
            }

            out << YAML::EndMap;
        }

        // One graph as a YAML map (the file's root, or a state machine state's nested graph).
        void EmitGraph(YAML::Emitter& out, const NodeGraph& graph, const std::string& parentDomain)
        {
            const std::string& domain = graph.Domain.empty() ? parentDomain : graph.Domain;
            out << YAML::BeginMap;
            out << YAML::Key << "Domain" << YAML::Value << graph.Domain;
            out << YAML::Key << "OutputNode" << YAML::Value << graph.OutputNode;
            out << YAML::Key << "NextNodeId" << YAML::Value << graph.NextNodeId;

            out << YAML::Key << "Nodes" << YAML::Value << YAML::BeginSeq;
            for (const GraphNode& node : graph.Nodes)
                EmitNode(out, node, domain);
            out << YAML::EndSeq;

            out << YAML::Key << "Links" << YAML::Value << YAML::BeginSeq;
            for (const GraphLink& link : graph.Links)
            {
                out << YAML::BeginMap;
                out << YAML::Key << "FromNode" << YAML::Value << link.FromNode;
                out << YAML::Key << "FromPin" << YAML::Value << link.FromPin;
                out << YAML::Key << "ToNode" << YAML::Value << link.ToNode;
                out << YAML::Key << "ToPin" << YAML::Value << link.ToPin;
                if (!link.Route.empty())
                    out << YAML::Key << "Route" << YAML::Value << YAML::Flow << link.Route;
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;

            out << YAML::Key << "Parameters" << YAML::Value << YAML::BeginSeq;
            for (const GraphParameter& param : graph.Parameters)
            {
                out << YAML::BeginMap;
                out << YAML::Key << "Name" << YAML::Value << param.Name;
                if (param.IsTrigger)
                    out << YAML::Key << "Trigger" << YAML::Value << true;
                out << YAML::Key << "Default";
                NodeGraphSerializer::EmitValue(out, param.DefaultValue);
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;

            out << YAML::EndMap;
        }

        void ReadNode(const YAML::Node& nodeData, GraphNode& node)
        {
            node.Id = nodeData["Id"].as<uint32_t>();
            node.TypeName = nodeData["Type"].as<std::string>();
            node.TypeVersion = nodeData["Version"] ? nodeData["Version"].as<uint32_t>() : 1u;
            if (nodeData["Position"])
                node.EditorPosition = nodeData["Position"].as<glm::vec2>();

            if (auto props = nodeData["Properties"])
            {
                for (const auto& propData : props)
                {
                    std::string name = propData["Name"].as<std::string>();
                    NodeGraphValue value;
                    if (propData["Value"] && NodeGraphSerializer::ReadValue(propData["Value"], value))
                        node.Properties[name] = value;
                }
            }

            if (auto subGraphs = nodeData["SubGraphs"])
            {
                for (const auto& subData : subGraphs)
                {
                    NodeSubGraph subGraph;
                    subGraph.Id = subData["Id"].as<uint32_t>();
                    if (subData["Name"])
                        subGraph.Name = subData["Name"].as<std::string>();
                    if (subData["Position"])
                        subGraph.EditorPosition = subData["Position"].as<glm::vec2>();
                    if (subData["Graph"])
                        ReadGraph(subData["Graph"], subGraph.Graph);
                    node.SubGraphs.push_back(std::move(subGraph));
                }
            }
            if (auto transitions = nodeData["Transitions"])
            {
                for (const auto& transitionData : transitions)
                {
                    NodeTransition transition;
                    transition.FromState = transitionData["From"].as<uint32_t>();
                    transition.ToState = transitionData["To"].as<uint32_t>();
                    if (transitionData["Duration"])
                        transition.Duration = transitionData["Duration"].as<float>();
                    if (transitionData["EaseInOut"])
                        transition.EaseInOut = transitionData["EaseInOut"].as<bool>();
                    if (transitionData["AtStateEnd"])
                        transition.AtStateEnd = transitionData["AtStateEnd"].as<bool>();
                    if (auto rules = transitionData["Rules"])
                    {
                        for (const auto& ruleData : rules)
                        {
                            TransitionRule rule;
                            rule.Parameter = ruleData["Parameter"].as<std::string>();
                            if (ruleData["Compare"])
                                rule.Compare = static_cast<TransitionCompare>(ruleData["Compare"].as<int>());
                            if (ruleData["Value"])
                                NodeGraphSerializer::ReadValue(ruleData["Value"], rule.Value);
                            transition.Rules.push_back(std::move(rule));
                        }
                    }
                    node.Transitions.push_back(std::move(transition));
                }
            }
        }

        // Can throw YAML::Exception (a bad field); the callers catch it.
        void ReadGraph(const YAML::Node& data, NodeGraph& graph)
        {
            graph = NodeGraph{};
            if (data["Domain"])
                graph.Domain = data["Domain"].as<std::string>();
            if (data["OutputNode"])
                graph.OutputNode = data["OutputNode"].as<uint32_t>();
            if (data["NextNodeId"])
                graph.NextNodeId = data["NextNodeId"].as<uint32_t>();

            if (auto nodes = data["Nodes"])
            {
                for (const auto& nodeData : nodes)
                {
                    GraphNode node;
                    ReadNode(nodeData, node);
                    graph.Nodes.push_back(std::move(node));
                }
            }

            if (auto links = data["Links"])
            {
                for (const auto& linkData : links)
                {
                    GraphLink link;
                    link.FromNode = linkData["FromNode"].as<uint32_t>();
                    link.FromPin = linkData["FromPin"].as<uint32_t>();
                    link.ToNode = linkData["ToNode"].as<uint32_t>();
                    link.ToPin = linkData["ToPin"].as<uint32_t>();
                    if (const auto route = linkData["Route"]; route && route.IsSequence())
                        link.Route = route.as<std::vector<float>>();
                    graph.Links.push_back(link);
                }
            }

            if (auto parameters = data["Parameters"])
            {
                for (const auto& paramData : parameters)
                {
                    GraphParameter param;
                    param.Name = paramData["Name"].as<std::string>();
                    if (paramData["Default"])
                        NodeGraphSerializer::ReadValue(paramData["Default"], param.DefaultValue);
                    if (paramData["Trigger"])
                        param.IsTrigger = paramData["Trigger"].as<bool>();
                    graph.Parameters.push_back(std::move(param));
                }
            }
        }
    }

    bool NodeGraphSerializer::Serialize(const std::filesystem::path& path, const NodeGraph& graph)
    {
        YAML::Emitter out;
        EmitGraph(out, graph);

        std::ofstream fout(path);
        if (!fout.is_open())
        {
            NOX_CORE_ERROR("NodeGraphSerializer::Serialize - could not open {} for writing", path.string());
            return false;
        }
        fout << out.c_str();
        return true;
    }

    bool NodeGraphSerializer::Deserialize(const std::filesystem::path& path, NodeGraph& graph)
    {
        YAML::Node data;
        try
        {
            data = YAML::Load(VFS::ReadTextOrEmpty(path));
        }
        catch (const YAML::Exception& e)
        {
            NOX_CORE_ERROR("NodeGraphSerializer::Deserialize - failed to parse {}: {}", path.string(), e.what());
            return false;
        }

        // Every .as<T>() can throw YAML::TypedBadConversion (e.g. a corrupted or hand-edited field) -- caught the same
        // way as the LoadFile parse above, so a bad file logs an error instead of crashing whatever triggered the load
        // (an auto-reimport off the asset watcher, in particular, runs with nothing upstream expecting an exception).
        try
        {
            ReadGraph(data, graph);
        }
        catch (const YAML::Exception& e)
        {
            NOX_CORE_ERROR("NodeGraphSerializer::Deserialize - malformed data in {}: {}", path.string(), e.what());
            graph = NodeGraph{};
            return false;
        }

        // Nodes saved with an older version of their type (the audio Mixer before Volume / Mute / Solo): their wires to the pins of
        // the same name now. The file itself changes when it is saved next.
        if (const uint32_t upgraded = UpgradeGraphNodes(graph))
            NOX_CORE_INFO("NodeGraphSerializer: {} node(s) in {} upgraded to their type's current version", upgraded, path.string());
        return true;
    }
}
