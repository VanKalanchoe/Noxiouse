#include "NoxCore/Voxel/VoxelEdits.h"
#include "SceneSerializer.h"
#include "NoxCore/Core/VirtualFileSystem.h"


#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <unordered_set>

#include <yaml-cpp/yaml.h>

/*#include "VanK/Scripting/ScriptEngine.h"*/
#include "NoxCore/Core/core.h"
#include "NoxCore/Core/Log.h"
#include <iostream>

#include "NoxCore/Core/Hash.h"
#include "NoxCore/Core/UUID.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/NodeGraphSerializer.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/ModelInstance.h"
#include "NoxCore/Scene/PrefabInstance.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Reflection/ReflectionYaml.h"
#include "SceneSerializer2D.h"
#include "NoxCore/Renderer/Mesh.h"

namespace
{
    std::string EncodeBase64Bytes(const std::vector<uint8_t>& bytes)
    {
        static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve(((bytes.size() + 2) / 3) * 4);
        for (size_t i = 0; i < bytes.size(); i += 3)
        {
            const uint32_t b0 = bytes[i];
            const uint32_t b1 = (i + 1 < bytes.size()) ? bytes[i + 1] : 0u;
            const uint32_t b2 = (i + 2 < bytes.size()) ? bytes[i + 2] : 0u;
            const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
            out.push_back(kTable[(triple >> 18) & 0x3F]);
            out.push_back(kTable[(triple >> 12) & 0x3F]);
            out.push_back((i + 1 < bytes.size()) ? kTable[(triple >> 6) & 0x3F] : '=');
            out.push_back((i + 2 < bytes.size()) ? kTable[triple & 0x3F] : '=');
        }
        return out;
    }

    bool DecodeBase64Bytes(const std::string& text, std::vector<uint8_t>& out)
    {
        out.clear();
        auto valOf = [](unsigned char c) -> int
        {
            if (c >= 'A' && c <= 'Z') return c - 'A';
            if (c >= 'a' && c <= 'z') return c - 'a' + 26;
            if (c >= '0' && c <= '9') return c - '0' + 52;
            if (c == '+') return 62;
            if (c == '/') return 63;
            return -1;
        };
        int val = 0;
        int bits = -8;
        for (unsigned char c : text)
        {
            if (c == '=' || std::isspace(c))
                continue;
            const int d = valOf(c);
            if (d < 0)
                return false;
            val = (val << 6) + d;
            bits += 6;
            if (bits >= 0)
            {
                out.push_back(static_cast<uint8_t>((val >> bits) & 0xFF));
                bits -= 8;
            }
        }
        return true;
    }
}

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

    // World positions (large world coordinates): written at full double precision (yaml-cpp's default for doubles), read from
    // files written either way.
    template <>
    struct convert<glm::dvec3>
    {
        static Node encode(const glm::dvec3& rhs)
        {
            Node node;
            node.push_back(rhs.x);
            node.push_back(rhs.y);
            node.push_back(rhs.z);
            node.SetStyle(EmitterStyle::Flow);
            return node;
        }

        static bool decode(const Node& node, glm::dvec3& rhs)
        {
            if (!node.IsSequence() || node.size() != 3)
                return false;

            rhs.x = node[0].as<double>();
            rhs.y = node[1].as<double>();
            rhs.z = node[2].as<double>();
            return true;
        }
    };

    template <>
    struct convert<glm::vec3>
    {
        static Node encode(const glm::vec3& rhs)
        {
            Node node;
            node.push_back(rhs.x);
            node.push_back(rhs.y);
            node.push_back(rhs.z);
            node.SetStyle(EmitterStyle::Flow);
            return node;
        }

        static bool decode(const Node& node, glm::vec3& rhs)
        {
            if (!node.IsSequence() || node.size() != 3)
                return false;

            rhs.x = node[0].as<float>();
            rhs.y = node[1].as<float>();
            rhs.z = node[2].as<float>();
            return true;
        }
    };

    template <>
    struct convert<glm::vec4>
    {
        static Node encode(const glm::vec4& rhs)
        {
            Node node;
            node.push_back(rhs.x);
            node.push_back(rhs.y);
            node.push_back(rhs.z);
            node.push_back(rhs.w);
            node.SetStyle(EmitterStyle::Flow);
            return node;
        }

        static bool decode(const Node& node, glm::vec4& rhs)
        {
            if (!node.IsSequence() || node.size() != 4)
                return false;

            rhs.x = node[0].as<float>();
            rhs.y = node[1].as<float>();
            rhs.z = node[2].as<float>();
            rhs.w = node[3].as<float>();
            return true;
        }
    };

    template <>
    struct convert<Nox::UUID>
    {
        static Node encode(const Nox::UUID& uuid)
        {
            Node node;
            node.push_back((uint64_t)uuid);

            node.SetStyle(EmitterStyle::Flow);
            return node;
        }

        static bool decode(const Node& node, Nox::UUID& uuid)
        {
            uuid = node.as<uint64_t>();
            return true;
        }
    };
}

namespace Nox
{
#define WRITE_SCRIPT_FIELD(FieldType, Type) \
                case ScriptFieldType::FieldType:\
                    out << scriptField.GetValue<Type>();\
                    break

#define READ_SCRIPT_FIELD(FieldType, Type) \
    case ScriptFieldType::FieldType: \
    {\
        Type data = scriptField["Data"].as<Type>();\
        fieldInstance.SetValue(data);\
        break;\
    }

    YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec2& v)
    {
        out << YAML::Flow;
        out << YAML::BeginSeq << v.x << v.y << YAML::EndSeq;
        return out;
    }

    YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec3& v)
    {
        out << YAML::Flow;
        out << YAML::BeginSeq << v.x << v.y << v.z << YAML::EndSeq;
        return out;
    }

    YAML::Emitter& operator<<(YAML::Emitter& out, const glm::dvec3& v)
    {
        out << YAML::Flow;
        out << YAML::BeginSeq << v.x << v.y << v.z << YAML::EndSeq;
        return out;
    }

    YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec4& v)
    {
        out << YAML::Flow;
        out << YAML::BeginSeq << v.x << v.y << v.z << v.w << YAML::EndSeq;
        return out;
    }

    SceneSerializer::SceneSerializer(const Ref<Scene>& scene) : m_Scene(scene)
    {
    }

    // A node spawned by a model instance that still exists: saved through the instance (overrides), never itself.
    static bool IsSpawnedModelNode(Scene& scene, UUID id)
    {
        Entity entity = scene.GetEntityByUUID(id);
        if (!entity || !entity.HasComponent<ModelNodeComponent>())
            return false;
        Entity root = scene.GetEntityByUUID(entity.GetComponent<ModelNodeComponent>().Instance);
        return root && root.HasComponent<ModelInstanceComponent>();
    }

    // The changes of a prefab instance (fields, structure, nested instances), written into an open map.
    void SceneSerializer::WritePrefabChanges(YAML::Emitter& out, const std::vector<PrefabPropertyOverride>& overrides, const std::vector<PrefabStructureChange>& structure,
                                             const std::vector<PrefabNestedChange>& nested)
    {
        if (!overrides.empty())
        {
            out << YAML::Key << "Overrides" << YAML::Value << YAML::BeginSeq;
            for (const PrefabPropertyOverride& propertyOverride : overrides)
            {
                out << YAML::BeginMap;
                out << YAML::Key << "Entity" << YAML::Value << propertyOverride.Entity;
                out << YAML::Key << "Component" << YAML::Value << propertyOverride.Component;
                out << YAML::Key << "Field" << YAML::Value << propertyOverride.Field;
                out << YAML::Key << "Value" << YAML::Value << propertyOverride.Value;
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;
        }

        if (!structure.empty())
        {
            out << YAML::Key << "Structure" << YAML::Value << YAML::BeginSeq;
            for (const PrefabStructureChange& change : structure)
            {
                const char* kind = change.Kind == PrefabStructureChange::ChangeKind::RemovedEntity ? "RemovedEntity"
                                 : change.Kind == PrefabStructureChange::ChangeKind::RemovedComponent ? "RemovedComponent" : "AddedComponent";
                out << YAML::BeginMap;
                out << YAML::Key << "Kind" << YAML::Value << kind;
                out << YAML::Key << "Entity" << YAML::Value << change.Entity;
                out << YAML::Key << "Component" << YAML::Value << change.Component;
                out << YAML::Key << "Value" << YAML::Value << change.Value;
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;
        }

        if (!nested.empty())
        {
            out << YAML::Key << "Nested" << YAML::Value << YAML::BeginSeq;
            for (const PrefabNestedChange& change : nested)
            {
                out << YAML::BeginMap;
                out << YAML::Key << "Entity" << YAML::Value << change.Entity;
                WritePrefabChanges(out, change.Overrides, change.Structure, change.Nested);
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;
        }
    }

    // An entity spawned by a prefab instance that still exists: saved through the instance, never itself.
    static bool IsSpawnedPrefabNode(Scene& scene, UUID id)
    {
        Entity entity = scene.GetEntityByUUID(id);
        if (!entity || !entity.HasComponent<PrefabNodeComponent>())
            return false;
        Entity root = scene.GetEntityByUUID(entity.GetComponent<PrefabNodeComponent>().Instance);
        return root && root.HasComponent<PrefabInstanceComponent>();
    }

    // A 3D sound's spatial settings (Audio Source): keys in the component's map via reflected AudioSpatialSettings.
    static void EmitSpatialSettings(YAML::Emitter& out, const AudioSpatialSettings& spatial)
    {
        EnsureCoreComponentReflectionRegistered();
        if (const TypeDesc* desc = TypeRegistry::Get().Find<AudioSpatialSettings>())
            ReflectionYaml::SerializeFields(out, *desc, &spatial);
    }

    static void ReadSpatialSettings(const YAML::Node& node, AudioSpatialSettings& spatial)
    {
        EnsureCoreComponentReflectionRegistered();
        if (const TypeDesc* desc = TypeRegistry::Get().Find<AudioSpatialSettings>())
            ReflectionYaml::DeserializeFields(node, *desc, &spatial);
    }

    template <typename T>
    static void SerializeReflectedComponent(YAML::Emitter& out, Entity entity)
    {
        EnsureCoreComponentReflectionRegistered();
        if (const TypeDesc* desc = TypeRegistry::Get().Find<T>())
            ReflectionYaml::SerializeComponent(out, entity, *desc);
    }

    template <typename T>
    static void DeserializeReflectedComponent(const YAML::Node& entityNode, Entity entity)
    {
        EnsureCoreComponentReflectionRegistered();
        if (const TypeDesc* desc = TypeRegistry::Get().Find<T>())
            ReflectionYaml::DeserializeComponent(entityNode, entity, *desc);
    }

    static void SerializeEntity(YAML::Emitter& out, Scene& scene, Entity entity, bool full = false)
    {
        NOX_CORE_ASSERT(entity.HasComponent<IDComponent>(), "Entity does not have an ID component!");

        out << YAML::BeginMap; // Corrected: No parentheses
        out << YAML::Key << "Entity" << YAML::Value << entity.GetUUID(); // guid

        if (entity.HasComponent<TagComponent>())
        {
            out << YAML::Key << "TagComponent";
            out << YAML::BeginMap;

            auto& tag = entity.GetComponent<TagComponent>().Tag;
            out << YAML::Key << "Tag" << YAML::Value << tag;

            out << YAML::EndMap;
        }
        if (entity.HasComponent<InactiveComponent>())
            out << YAML::Key << "Active" << YAML::Value << false;

        if (entity.HasComponent<TransformComponent>())
        {
            out << YAML::Key << "TransformComponent";
            out << YAML::BeginMap; // TransformComponent

            auto& tc = entity.GetComponent<TransformComponent>();
            out << YAML::Key << "Translation" << YAML::Value << tc.Translation;
            out << YAML::Key << "Rotation" << YAML::Value << tc.Rotation;
            out << YAML::Key << "Scale" << YAML::Value << tc.Scale;

            out << YAML::EndMap; // TransformComponent
        }

        if (entity.HasComponent<RelationshipComponent>())
        {
            out << YAML::Key << "RelationshipComponent";
            out << YAML::BeginMap; // RelationshipComponent

            auto& relationship = entity.GetComponent<RelationshipComponent>();
            out << YAML::Key << "Parent" << YAML::Value << (uint64_t)relationship.Parent;
            out << YAML::Key << "Children" << YAML::Value;
            out << YAML::BeginSeq;
            for (auto childID : relationship.Children)
            {
                if (!IsSpawnedModelNode(scene, childID) && !IsSpawnedPrefabNode(scene, childID))
                    out << childID;
            }
            out << YAML::EndSeq;

            out << YAML::EndMap; // RelationshipComponent
        }

        // A prefab instance root saves its own placement only (name, transform, parent, folder above and here): every other
        // component comes from the prefab when it spawns, so an edit of the prefab reaches the instance.
        if (!full && entity.HasComponent<PrefabInstanceComponent>())
        {
            if (entity.HasComponent<FolderComponent>() && !entity.GetComponent<FolderComponent>().Path.empty())
            {
                out << YAML::Key << "FolderComponent";
                out << YAML::BeginMap;
                out << YAML::Key << "Path" << YAML::Value << entity.GetComponent<FolderComponent>().Path;
                out << YAML::EndMap;
            }

            out << YAML::Key << "PrefabInstanceComponent";
            out << YAML::BeginMap;
            out << YAML::Key << "Prefab" << YAML::Value << entity.GetComponent<PrefabInstanceComponent>().Prefab;

            // What differs from the prefab (worked out from the spawned entities, or what was captured while they are not there), and
            // the same for the prefab instances inside this one.
            SceneSerializer::WritePrefabChanges(out, PrefabInstance::CollectOverrides(scene, entity), PrefabInstance::CollectStructureChanges(scene, entity),
                                                PrefabInstance::CollectNested(scene, entity));
            out << YAML::EndMap;

            out << YAML::EndMap; // entity
            return;
        }

        if (entity.HasComponent<MeshComponent>())
        {
            out << YAML::Key << "MeshComponent";
            out << YAML::BeginMap; // MeshComponent

            auto& meshComponent = entity.GetComponent<MeshComponent>();
            out << YAML::Key << "MeshHandle" << YAML::Value << meshComponent.Mesh;
            out << YAML::Key << "SubmeshIndex" << YAML::Value << meshComponent.SubmeshIndex;
            out << YAML::Key << "SubmeshCount" << YAML::Value << meshComponent.SubmeshCount;
            if (meshComponent.FirstPerson)
                out << YAML::Key << "FirstPerson" << YAML::Value << true;
            if (!meshComponent.MorphWeights.empty())
            {
                out << YAML::Key << "MorphWeights" << YAML::Value << YAML::BeginMap;
                for (const auto& [target, weight] : meshComponent.MorphWeights)
                    out << YAML::Key << target << YAML::Value << weight;
                out << YAML::EndMap;
            }

            out << YAML::EndMap; // MeshComponent
        }

        if (entity.HasComponent<FolderComponent>() && !entity.GetComponent<FolderComponent>().Path.empty())
        {
            out << YAML::Key << "FolderComponent";
            out << YAML::BeginMap;
            out << YAML::Key << "Path" << YAML::Value << entity.GetComponent<FolderComponent>().Path;
            out << YAML::EndMap;
        }

        if (entity.HasComponent<ModelInstanceComponent>())
        {
            out << YAML::Key << "ModelInstanceComponent";
            out << YAML::BeginMap;

            const auto& instance = entity.GetComponent<ModelInstanceComponent>();
            out << YAML::Key << "Model" << YAML::Value << static_cast<uint64_t>(instance.Model);
            if (instance.AtFileLayout)
                out << YAML::Key << "AtFileLayout" << YAML::Value << true;
            if (!instance.RemovedNodes.empty())
            {
                out << YAML::Key << "RemovedNodes" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                for (uint32_t node : instance.RemovedNodes)
                    out << node;
                out << YAML::EndSeq;
            }

            const std::vector<ModelNodeOverride> overrides = ModelInstance::CollectOverrides(scene, entity);
            if (!overrides.empty())
            {
                out << YAML::Key << "Overrides" << YAML::Value << YAML::BeginSeq;
                for (const ModelNodeOverride& nodeOverride : overrides)
                {
                    out << YAML::BeginMap;
                    out << YAML::Key << "Node" << YAML::Value << nodeOverride.NodeIndex;
                    if (nodeOverride.Name)
                        out << YAML::Key << "Name" << YAML::Value << *nodeOverride.Name;
                    if (nodeOverride.Transform)
                    {
                        out << YAML::Key << "Translation" << YAML::Value << nodeOverride.Transform->Translation;
                        out << YAML::Key << "Rotation" << YAML::Value << nodeOverride.Transform->Rotation;
                        out << YAML::Key << "Scale" << YAML::Value << nodeOverride.Transform->Scale;
                    }
                    if (!nodeOverride.MaterialAssets.empty())
                    {
                        out << YAML::Key << "MaterialAssets" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                        for (AssetHandle handle : nodeOverride.MaterialAssets)
                            out << static_cast<uint64_t>(handle);
                        out << YAML::EndSeq;
                    }
                    out << YAML::EndMap;
                }
                out << YAML::EndSeq;
            }

            out << YAML::EndMap;
        }

        if (entity.HasComponent<MaterialComponent>())
        {
            out << YAML::Key << "MaterialComponent";
            out << YAML::BeginMap; // MaterialComponent

            auto& mc = entity.GetComponent<MaterialComponent>();

            // Overrides only (a zero entry keeps the mesh's material); none, and the key is left out.
            if (!mc.MaterialAssets.empty())
            {
                out << YAML::Key << "MaterialAssets" << YAML::Value << YAML::BeginSeq;
                for (auto handle : mc.MaterialAssets) out << (uint64_t)handle;
                out << YAML::EndSeq;
            }
            if (!mc.Parameters.empty())
            {
                out << YAML::Key << "Parameters" << YAML::Value << YAML::BeginSeq;
                for (const MaterialComponent::Parameter& parameter : mc.Parameters)
                {
                    out << YAML::Flow << YAML::BeginMap;
                    out << YAML::Key << "Name" << YAML::Value << MaterialParameters::Name(parameter.Name);
                    out << YAML::Key << "Value" << YAML::Value << parameter.Value;
                    if (parameter.Slot != UINT32_MAX)
                        out << YAML::Key << "Slot" << YAML::Value << parameter.Slot;
                    out << YAML::EndMap;
                }
                out << YAML::EndSeq;
            }
            if (!mc.GraphParameters.empty())
            {
                // A material graph's parameters by name (Scalar / Vector Parameter, a Texture Sample's Parameter Name).
                out << YAML::Key << "GraphParameters" << YAML::Value << YAML::BeginSeq;
                for (const MaterialComponent::GraphParameter& parameter : mc.GraphParameters)
                {
                    out << YAML::Flow << YAML::BeginMap;
                    out << YAML::Key << "Name" << YAML::Value << parameter.Name;
                    if (parameter.IsTexture)
                        out << YAML::Key << "Texture" << YAML::Value << parameter.Texture;
                    else
                        out << YAML::Key << "Value" << YAML::Value << parameter.Value;
                    if (parameter.Slot != UINT32_MAX)
                        out << YAML::Key << "Slot" << YAML::Value << parameter.Slot;
                    out << YAML::EndMap;
                }
                out << YAML::EndSeq;
            }

            out << YAML::EndMap; // MaterialComponent
        }

        SerializeReflectedComponent<DirectionalLightComponent>(out, entity);
        SerializeReflectedComponent<PointLightComponent>(out, entity);
        SerializeReflectedComponent<SpotLightComponent>(out, entity);
        SerializeReflectedComponent<RectLightComponent>(out, entity);
        SerializeReflectedComponent<ReflectionProbeComponent>(out, entity);
        SerializeReflectedComponent<IrradianceVolumeComponent>(out, entity);
        SerializeReflectedComponent<DiscLightComponent>(out, entity);
        SerializeReflectedComponent<EnvironmentLightComponent>(out, entity);

        if (entity.HasComponent<AnimatorComponent>())
        {
            out << YAML::Key << "AnimatorComponent";
            out << YAML::BeginMap; // AnimatorComponent

            auto& animatorComponent = entity.GetComponent<AnimatorComponent>();
            out << YAML::Key << "Animation" << YAML::Value << animatorComponent.Animation;
            out << YAML::Key << "Skeleton" << YAML::Value << animatorComponent.Skeleton;
            out << YAML::Key << "Playing" << YAML::Value << animatorComponent.Playing;
            out << YAML::Key << "Looping" << YAML::Value << animatorComponent.Animator.IsLooping();
            out << YAML::Key << "PlaybackSpeed" << YAML::Value << animatorComponent.Animator.GetPlaybackSpeed();
            out << YAML::Key << "NodeEntities" << YAML::Value << YAML::BeginSeq;
            for (UUID nodeID : animatorComponent.NodeEntities)
                out << (uint64_t)nodeID;
            out << YAML::EndSeq;

            // Graph mode (docs/plans/Animation_Graph_Architecture_Plan_2026.md); 0 = single-clip mode above.
            out << YAML::Key << "Graph" << YAML::Value << animatorComponent.Graph;
            out << YAML::Key << "RootMotion" << YAML::Value << animatorComponent.RootMotion;
            out << YAML::Key << "RootBone" << YAML::Value << animatorComponent.RootBone;
            // Only what was set on this entity: the rest follows the graph's defaults.
            out << YAML::Key << "GraphParameterOverrides" << YAML::Value << YAML::BeginSeq;
            for (const auto& [name, value] : animatorComponent.GraphInstance.Overrides)
            {
                out << YAML::BeginMap;
                out << YAML::Key << "Name" << YAML::Value << name;
                out << YAML::Key << "Value";
                NodeGraphSerializer::EmitValue(out, value);
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;

            out << YAML::EndMap; // AnimatorComponent
        }

        SerializeReflectedComponent<TimelinePlayerComponent>(out, entity);
        SerializeReflectedComponent<UIDocumentComponent>(out, entity);

        if (entity.HasComponent<AudioSourceComponent>())
        {
            const auto& source = entity.GetComponent<AudioSourceComponent>();
            out << YAML::Key << "AudioSourceComponent";
            out << YAML::BeginMap;
            out << YAML::Key << "Sound" << YAML::Value << source.Sound;
            out << YAML::Key << "Volume" << YAML::Value << source.Volume;
            out << YAML::Key << "Pitch" << YAML::Value << source.Pitch;
            out << YAML::Key << "Loop" << YAML::Value << source.Loop;
            out << YAML::Key << "PlayOnStart" << YAML::Value << source.PlayOnStart;
            out << YAML::Key << "Bus" << YAML::Value << source.Bus;
            out << YAML::Key << "Spatial" << YAML::Value << source.Spatial;
            EmitSpatialSettings(out, source.Spatialization);
            if (!source.GraphParameters.empty())
            {
                out << YAML::Key << "GraphParameters" << YAML::Value << YAML::BeginSeq;
                for (const auto& [name, value] : source.GraphParameters)
                {
                    out << YAML::BeginMap;
                    out << YAML::Key << "Name" << YAML::Value << name;
                    out << YAML::Key << "Value";
                    NodeGraphSerializer::EmitValue(out, value);
                    out << YAML::EndMap;
                }
                out << YAML::EndSeq;
            }
            out << YAML::EndMap;
        }

        SerializeReflectedComponent<AudioListenerComponent>(out, entity);
        SerializeReflectedComponent<ImpactSoundComponent>(out, entity);
        SerializeReflectedComponent<PostProcessVolumeComponent>(out, entity);
        SerializeReflectedComponent<AudioVolumeComponent>(out, entity);
        SerializeReflectedComponent<AcousticProbeVolumeComponent>(out, entity);

        if (entity.HasComponent<LevelStreamingVolumeComponent>())
        {
            const auto& volume = entity.GetComponent<LevelStreamingVolumeComponent>();
            out << YAML::Key << "LevelStreamingVolumeComponent";
            out << YAML::BeginMap;
            out << YAML::Key << "Levels" << YAML::Value << YAML::Flow << YAML::BeginSeq;
            for (AssetHandle level : volume.Levels)
                out << level;
            out << YAML::EndSeq;
            out << YAML::Key << "HalfExtents" << YAML::Value << volume.HalfExtents;
            out << YAML::Key << "UnloadDelay" << YAML::Value << volume.UnloadDelay;
            out << YAML::EndMap;
        }

        SerializeReflectedComponent<WorldPartitionComponent>(out, entity);

        if (entity.HasComponent<HLODComponent>())
        {
            const WorldCellCoord& source = entity.GetComponent<HLODComponent>().Source;
            out << YAML::Key << "HLODComponent" << YAML::BeginMap;
            out << YAML::Key << "Source" << YAML::Value << YAML::Flow << YAML::BeginSeq << source.Level << source.X << source.Z << YAML::EndSeq;
            out << YAML::EndMap;
        }

        SerializeReflectedComponent<WorldStreamingSourceComponent>(out, entity);
        SerializeReflectedComponent<NetworkIdentityComponent>(out, entity);

        if (entity.HasComponent<ParticleEmitterComponent>())
        {
            const auto& emitter = entity.GetComponent<ParticleEmitterComponent>();
            static const char* shapeNames[] = { "Point", "Sphere", "Box", "Cone", "MeshSurface" };
            out << YAML::Key << "ParticleEmitterComponent";
            out << YAML::BeginMap;
            out << YAML::Key << "GpuSimulated" << YAML::Value << emitter.GpuSimulated;
            out << YAML::Key << "Emitting" << YAML::Value << emitter.Emitting;
            out << YAML::Key << "Looping" << YAML::Value << emitter.Looping;
            out << YAML::Key << "Duration" << YAML::Value << emitter.Duration;
            out << YAML::Key << "SpawnRate" << YAML::Value << emitter.SpawnRate;
            out << YAML::Key << "Burst" << YAML::Value << emitter.Burst;
            out << YAML::Key << "MaxParticles" << YAML::Value << emitter.MaxParticles;
            out << YAML::Key << "Shape" << YAML::Value << shapeNames[static_cast<int>(emitter.Shape)];
            out << YAML::Key << "ShapeSize" << YAML::Value << emitter.ShapeSize;
            out << YAML::Key << "ConeAngle" << YAML::Value << emitter.ConeAngle;
            out << YAML::Key << "LifetimeMin" << YAML::Value << emitter.LifetimeMin;
            out << YAML::Key << "LifetimeMax" << YAML::Value << emitter.LifetimeMax;
            out << YAML::Key << "Velocity" << YAML::Value << emitter.Velocity;
            out << YAML::Key << "VelocityRandom" << YAML::Value << emitter.VelocityRandom;
            out << YAML::Key << "Gravity" << YAML::Value << emitter.Gravity;
            out << YAML::Key << "Drag" << YAML::Value << emitter.Drag;
            out << YAML::Key << "SpinMin" << YAML::Value << emitter.SpinMin;
            out << YAML::Key << "SpinMax" << YAML::Value << emitter.SpinMax;
            out << YAML::Key << "SizeStart" << YAML::Value << emitter.SizeStart;
            out << YAML::Key << "SizeEnd" << YAML::Value << emitter.SizeEnd;
            out << YAML::Key << "SizeRandom" << YAML::Value << emitter.SizeRandom;
            out << YAML::Key << "ColorStart" << YAML::Value << emitter.ColorStart;
            out << YAML::Key << "ColorEnd" << YAML::Value << emitter.ColorEnd;
            if (!emitter.ColorOverLife.empty())
            {
                out << YAML::Key << "ColorOverLife" << YAML::Value << YAML::BeginSeq;
                for (const ParticleColorKey& key : emitter.ColorOverLife)
                    out << YAML::Flow << YAML::BeginSeq << key.Time << key.Color.r << key.Color.g << key.Color.b << key.Color.a << YAML::EndSeq;
                out << YAML::EndSeq;
            }
            if (!emitter.SizeOverLife.empty())
            {
                out << YAML::Key << "SizeOverLife" << YAML::Value << YAML::BeginSeq;
                for (const ParticleSizeKey& key : emitter.SizeOverLife)
                    out << YAML::Flow << YAML::BeginSeq << key.Time << key.Size << YAML::EndSeq;
                out << YAML::EndSeq;
            }
            out << YAML::Key << "Intensity" << YAML::Value << emitter.Intensity;
            out << YAML::Key << "Texture" << YAML::Value << emitter.Texture;
            out << YAML::Key << "FlipbookColumns" << YAML::Value << emitter.FlipbookColumns;
            out << YAML::Key << "FlipbookRows" << YAML::Value << emitter.FlipbookRows;
            out << YAML::Key << "FlipbookFPS" << YAML::Value << emitter.FlipbookFPS;
            if (emitter.FlipbookBlend)
                out << YAML::Key << "FlipbookBlend" << YAML::Value << emitter.FlipbookBlend;
            out << YAML::Key << "Blend" << YAML::Value << (emitter.Blend == ParticleBlend::Additive ? "Additive" : "Alpha");
            out << YAML::Key << "Lit" << YAML::Value << emitter.Lit;
            out << YAML::Key << "SoftParticles" << YAML::Value << emitter.SoftParticles;
            out << YAML::Key << "SoftDistance" << YAML::Value << emitter.SoftDistance;
            out << YAML::Key << "LocalSpace" << YAML::Value << emitter.LocalSpace;
            if (emitter.BurstSound != 0)
            {
                out << YAML::Key << "BurstSound" << YAML::Value << emitter.BurstSound;
                out << YAML::Key << "BurstSoundVolume" << YAML::Value << emitter.BurstSoundVolume;
            }
            // Step V2 GPU VFX module stack
            if (emitter.CurlNoiseEnabled)
            {
                out << YAML::Key << "CurlNoiseEnabled" << YAML::Value << emitter.CurlNoiseEnabled;
                out << YAML::Key << "CurlNoiseStrength" << YAML::Value << emitter.CurlNoiseStrength;
                out << YAML::Key << "CurlNoiseFrequency" << YAML::Value << emitter.CurlNoiseFrequency;
                out << YAML::Key << "CurlNoiseScrollSpeed" << YAML::Value << emitter.CurlNoiseScrollSpeed;
            }
            if (emitter.VortexEnabled)
            {
                out << YAML::Key << "VortexEnabled" << YAML::Value << emitter.VortexEnabled;
                out << YAML::Key << "VortexStrength" << YAML::Value << emitter.VortexStrength;
                out << YAML::Key << "VortexRadialPull" << YAML::Value << emitter.VortexRadialPull;
                out << YAML::Key << "VortexRadius" << YAML::Value << emitter.VortexRadius;
                out << YAML::Key << "VortexAxis" << YAML::Value << emitter.VortexAxis;
            }
            if (emitter.AttractorEnabled)
            {
                out << YAML::Key << "AttractorEnabled" << YAML::Value << emitter.AttractorEnabled;
                out << YAML::Key << "AttractorOffset" << YAML::Value << emitter.AttractorOffset;
                out << YAML::Key << "AttractorStrength" << YAML::Value << emitter.AttractorStrength;
                out << YAML::Key << "AttractorRadius" << YAML::Value << emitter.AttractorRadius;
                out << YAML::Key << "AttractorKillRadius" << YAML::Value << emitter.AttractorKillRadius;
            }
            if (emitter.DepthCollisionEnabled)
            {
                out << YAML::Key << "DepthCollisionEnabled" << YAML::Value << emitter.DepthCollisionEnabled;
                out << YAML::Key << "CollisionRestitution" << YAML::Value << emitter.CollisionRestitution;
                out << YAML::Key << "CollisionFriction" << YAML::Value << emitter.CollisionFriction;
                out << YAML::Key << "CollisionThickness" << YAML::Value << emitter.CollisionThickness;
                out << YAML::Key << "CollisionKillOnHit" << YAML::Value << emitter.CollisionKillOnHit;
            }
            if (emitter.Shape == ParticleShape::MeshSurface)
                out << YAML::Key << "MeshSurfaceNormalSpeed" << YAML::Value << emitter.MeshSurfaceNormalSpeed;
            if (emitter.RenderMode == ParticleRenderMode::Mesh)
            {
                out << YAML::Key << "RenderMode" << YAML::Value << "Mesh";
                out << YAML::Key << "ParticleMesh" << YAML::Value << emitter.ParticleMesh;
            }
            if (emitter.AlignToVelocity)
                out << YAML::Key << "AlignToVelocity" << YAML::Value << emitter.AlignToVelocity;
            if (emitter.VelocityStretch != 0.0f)
                out << YAML::Key << "VelocityStretch" << YAML::Value << emitter.VelocityStretch;
            out << YAML::EndMap;
        }

        SerializeReflectedComponent<TrailRendererComponent>(out, entity);
        SerializeReflectedComponent<BeamRendererComponent>(out, entity);
        SerializeReflectedComponent<DecalComponent>(out, entity);
        SerializeReflectedComponent<DistortionComponent>(out, entity);
        SerializeReflectedComponent<VolumeComponent>(out, entity);
        SerializeReflectedComponent<LocalFogVolumeComponent>(out, entity);
        SerializeReflectedComponent<WaterComponent>(out, entity);
        SerializeReflectedComponent<VoxelWorldComponent>(out, entity);
        // The editor's edits of the voxel world (VX5 part 2): binary (zstd) as base64 -- the scene text carries them, so undo and packaged
        // games have them too.
        if (entity.HasComponent<VoxelWorldComponent>())
            if (const auto& edits = entity.GetComponent<VoxelWorldComponent>().Edits; edits && !edits->Empty())
                out << YAML::Key << "VoxelWorldEdits" << YAML::Value << edits->EncodeText();
        if (entity.HasComponent<VoxelWorldComponent>())
            if (const auto& blocks = entity.GetComponent<VoxelWorldComponent>().BlockTextures; !blocks.empty())
            {
                out << YAML::Key << "VoxelBlockTextures" << YAML::Value << YAML::BeginSeq;
                for (const Voxel::VoxelBlockTexture& block : blocks)
                    out << YAML::BeginMap << YAML::Key << "Material" << YAML::Value << block.Material << YAML::Key << "Top" << YAML::Value << block.Top
                        << YAML::Key << "Side" << YAML::Value << block.Side << YAML::Key << "Bottom" << YAML::Value << block.Bottom << YAML::EndMap;
                out << YAML::EndSeq;
            }

        SerializeReflectedComponent<SplineComponent>(out, entity);
        if (entity.HasComponent<SplineComponent>())
        {
            const auto& knots = entity.GetComponent<SplineComponent>().Curve.GetKnots();
            if (!knots.empty())
            {
                out << YAML::Key << "SplineKnots" << YAML::Value << YAML::BeginSeq;
                for (const SplineKnot& k : knots)
                {
                    out << YAML::BeginMap;
                    out << YAML::Key << "Pos" << YAML::Value << k.Position;
                    out << YAML::Key << "In" << YAML::Value << k.TangentIn;
                    out << YAML::Key << "Out" << YAML::Value << k.TangentOut;
                    out << YAML::Key << "Scale" << YAML::Value << k.Scale;
                    out << YAML::Key << "Roll" << YAML::Value << k.Roll;
                    out << YAML::Key << "Mode" << YAML::Value << static_cast<int>(k.Mode);
                    if (k.UserFlags != 0)
                        out << YAML::Key << "Flags" << YAML::Value << k.UserFlags;
                    out << YAML::EndMap;
                }
                out << YAML::EndSeq;
            }
        }
        SerializeReflectedComponent<SplineGraphComponent>(out, entity);
        if (entity.HasComponent<SplineGraphComponent>())
        {
            const auto& sg = entity.GetComponent<SplineGraphComponent>();
            if (sg.Graph && (sg.Graph->GetLiveNodeCount() > 0 || sg.Graph->GetLiveEdgeCount() > 0))
                out << YAML::Key << "SplineGraphBinary" << YAML::Value << EncodeBase64Bytes(sg.Graph->SerializeBinary());
        }
        SerializeReflectedComponent<SplineEdgeRefComponent>(out, entity);
        SerializeReflectedComponent<SplineFollowerComponent>(out, entity);
        SerializeReflectedComponent<SplineMeshComponent>(out, entity);
        SerializeReflectedComponent<SplineInstancerComponent>(out, entity);
        SerializeReflectedComponent<SplineCollider2DComponent>(out, entity);
        SerializeReflectedComponent<NavBoundsComponent>(out, entity);
        SerializeReflectedComponent<NavModifierComponent>(out, entity);
        SerializeReflectedComponent<NavLinkComponent>(out, entity);
        SerializeReflectedComponent<NavObstacleComponent>(out, entity);
        SerializeReflectedComponent<NavAgentComponent>(out, entity);
        SerializeComponents2D(out, entity);

        if (entity.HasComponent<VfxComponent>())
        {
            const auto& vfx = entity.GetComponent<VfxComponent>();
            out << YAML::Key << "VfxComponent";
            out << YAML::BeginMap;
            out << YAML::Key << "Vfx" << YAML::Value << vfx.Vfx;
            out << YAML::Key << "Playing" << YAML::Value << vfx.Playing;
            out << YAML::Key << "Looping" << YAML::Value << vfx.Looping;
            out << YAML::Key << "PlaybackSpeed" << YAML::Value << vfx.PlaybackSpeed;
            out << YAML::Key << "Scale" << YAML::Value << vfx.Scale;
            out << YAML::Key << "ColorTint" << YAML::Value << vfx.ColorTint;
            out << YAML::EndMap;
        }

        if (entity.HasComponent<CameraComponent>())
        {
            out << YAML::Key << "CameraComponent";
            out << YAML::BeginMap; // CameraComponent

            auto& cameraComponent = entity.GetComponent<CameraComponent>();
            auto& camera = cameraComponent.Camera;

            out << YAML::Key << "Camera" << YAML::Value;
            out << YAML::BeginMap; // Camera
            out << YAML::Key << "ProjectionType" << YAML::Value << (int)camera.GetProjectionType();
            out << YAML::Key << "PerspectiveFOV" << YAML::Value << camera.GetPerspectiveVerticalFOV();
            out << YAML::Key << "PerspectiveNear" << YAML::Value << camera.GetPerspectiveNearClip();
            out << YAML::Key << "PerspectiveFar" << YAML::Value << camera.GetPerspectiveFarClip();
            out << YAML::Key << "OrthographicSize" << YAML::Value << camera.GetOrthographicSize();
            out << YAML::Key << "OrthographicNear" << YAML::Value << camera.GetOrthographicNearClip();
            out << YAML::Key << "OrthographicFar" << YAML::Value << camera.GetOrthographicFarClip();
            out << YAML::EndMap; // Camera

            out << YAML::Key << "Primary" << YAML::Value << cameraComponent.Primary;
            out << YAML::Key << "FixedAspectRatio" << YAML::Value << cameraComponent.FixedAspectRatio;
            out << YAML::Key << "AutoExposure" << YAML::Value << cameraComponent.AutoExposure;
            out << YAML::Key << "ManualEV100" << YAML::Value << cameraComponent.ManualEV100;
            out << YAML::Key << "ExposureCompensation" << YAML::Value << cameraComponent.ExposureCompensation;
            out << YAML::Key << "AutoExposureMinEV" << YAML::Value << cameraComponent.AutoExposureMinEV;
            out << YAML::Key << "AutoExposureMaxEV" << YAML::Value << cameraComponent.AutoExposureMaxEV;
            if (cameraComponent.FirstPersonFOV != 0.0f)
                out << YAML::Key << "FirstPersonFOV" << YAML::Value << cameraComponent.FirstPersonFOV;
            if (cameraComponent.FirstPersonScale != 1.0f)
                out << YAML::Key << "FirstPersonScale" << YAML::Value << cameraComponent.FirstPersonScale;

            out << YAML::EndMap; // CameraComponent
        }

        if (entity.HasComponent<ScriptComponent>())
        {
            const auto& scriptComponent = entity.GetComponent<ScriptComponent>();
            out << YAML::Key << "ScriptComponent";
            out << YAML::BeginMap;
            out << YAML::Key << "Classes" << YAML::Value << YAML::BeginSeq;
            for (const std::string& className : scriptComponent.ClassNames)
                out << className;
            out << YAML::EndSeq;

            out << YAML::Key << "EntityReferences" << YAML::Value << YAML::BeginSeq;
            for (const auto& [className, fields] : scriptComponent.EntityReferences)
            {
                for (const auto& [fieldName, reference] : fields)
                {
                    out << YAML::BeginMap;
                    out << YAML::Key << "Class" << YAML::Value << className;
                    out << YAML::Key << "Field" << YAML::Value << fieldName;
                    if (reference.IsModelNode())
                    {
                        out << YAML::Key << "ModelInstance" << YAML::Value << reference.ModelInstance;
                        out << YAML::Key << "ModelNode" << YAML::Value << reference.ModelNodeIndex;
                    }
                    else
                    {
                        out << YAML::Key << "Entity" << YAML::Value << reference.Entity;
                    }
                    out << YAML::EndMap;
                }
            }
            out << YAML::EndSeq;

            out << YAML::Key << "FieldOverrides" << YAML::Value << YAML::BeginSeq;
            for (const auto& [className, fields] : scriptComponent.FieldOverrides)
            {
                for (const auto& [fieldName, value] : fields)
                {
                    out << YAML::BeginMap;
                    out << YAML::Key << "Class" << YAML::Value << className;
                    out << YAML::Key << "Field" << YAML::Value << fieldName;
                    std::visit([&](const auto& data)
                    {
                        using T = std::decay_t<decltype(data)>;
                        if constexpr (std::is_same_v<T, bool>) out << YAML::Key << "Type" << YAML::Value << "Bool" << YAML::Key << "Value" << YAML::Value << data;
                        else if constexpr (std::is_same_v<T, int32_t>) out << YAML::Key << "Type" << YAML::Value << "Int" << YAML::Key << "Value" << YAML::Value << data;
                        else if constexpr (std::is_same_v<T, uint32_t>) out << YAML::Key << "Type" << YAML::Value << "UInt" << YAML::Key << "Value" << YAML::Value << data;
                        else if constexpr (std::is_same_v<T, int64_t>) out << YAML::Key << "Type" << YAML::Value << "Long" << YAML::Key << "Value" << YAML::Value << data;
                        else if constexpr (std::is_same_v<T, uint64_t>) out << YAML::Key << "Type" << YAML::Value << "ULong" << YAML::Key << "Value" << YAML::Value << data;
                        else if constexpr (std::is_same_v<T, float>) out << YAML::Key << "Type" << YAML::Value << "Float" << YAML::Key << "Value" << YAML::Value << data;
                        else if constexpr (std::is_same_v<T, double>) out << YAML::Key << "Type" << YAML::Value << "Double" << YAML::Key << "Value" << YAML::Value << data;
                        else if constexpr (std::is_same_v<T, std::string>) out << YAML::Key << "Type" << YAML::Value << "String" << YAML::Key << "Value" << YAML::Value << data;
                        else if constexpr (std::is_same_v<T, glm::vec3>) out << YAML::Key << "Type" << YAML::Value << "Vector3" << YAML::Key << "Value" << YAML::Value << data;
                    }, value);
                    out << YAML::EndMap;
                }
            }
            out << YAML::EndSeq;

            if (!scriptComponent.EventBindings.empty())
            {
                out << YAML::Key << "EventBindings" << YAML::Value << YAML::BeginSeq;
                for (const auto& [className, events] : scriptComponent.EventBindings)
                {
                    for (const auto& [eventName, bindings] : events)
                    {
                        for (const auto& binding : bindings)
                        {
                            out << YAML::BeginMap;
                            out << YAML::Key << "Class" << YAML::Value << className;
                            out << YAML::Key << "Event" << YAML::Value << eventName;
                            out << YAML::Key << "TargetEntity" << YAML::Value << binding.TargetEntity;
                            out << YAML::Key << "TargetClass" << YAML::Value << binding.TargetClass;
                            out << YAML::Key << "TargetMethod" << YAML::Value << binding.TargetMethod;
                            out << YAML::EndMap;
                        }
                    }
                }
                out << YAML::EndSeq;
            }
            out << YAML::EndMap;
        }

        /*if (entity.HasComponent<ScriptComponent>())
        {
            auto& scriptComponent = entity.GetComponent<ScriptComponent>();

            out << YAML::Key << "ScriptComponent";
            out << YAML::BeginMap; // ScriptComponent
            out << YAML::Key << "ClassName" << YAML::Value << scriptComponent.ClassName;

            // Fields
            Ref<ScriptClass> entityClass = ScriptEngine::GetEntityClass(scriptComponent.ClassName);
            const auto& fields = entityClass->GetFields();
            if (fields.size() > 0)
            {
                out << YAML::Key << "ScriptFields" << YAML::Value;
                auto& entityFields = ScriptEngine::GetScriptFieldMap(entity);
                out << YAML::BeginSeq;
                for (const auto& [name, field] : fields)
                {
                    if (entityFields.find(name) == entityFields.end())
                        continue;

                    out << YAML::BeginMap; // ScriptField
                    out << YAML::Key << "Name" << YAML::Value << name;
                    out << YAML::Key << "Type" << YAML::Value << Utils::ScriptFieldTypeToString(field.Type);

                    out << YAML::Key << "Data" << YAML::Value;
                    ScriptFieldInstance& scriptField = entityFields.at(name);

                    switch (field.Type)
                    {
                        WRITE_SCRIPT_FIELD(Float,   float     );
                        WRITE_SCRIPT_FIELD(Double,  double    );
                        WRITE_SCRIPT_FIELD(Bool,    bool      );
                        WRITE_SCRIPT_FIELD(Char,    char      );
                        WRITE_SCRIPT_FIELD(Byte,    int8_t    );
                        WRITE_SCRIPT_FIELD(Short,   int16_t   );
                        WRITE_SCRIPT_FIELD(Int,     int32_t   );
                        WRITE_SCRIPT_FIELD(Long,    int64_t   );
                        WRITE_SCRIPT_FIELD(UByte,   uint8_t   );
                        WRITE_SCRIPT_FIELD(UShort,  uint16_t  );
                        WRITE_SCRIPT_FIELD(UInt,    uint32_t  );
                        WRITE_SCRIPT_FIELD(ULong,   uint64_t  );
                        WRITE_SCRIPT_FIELD(Vector2, glm::vec2 );
                        WRITE_SCRIPT_FIELD(Vector3, glm::vec3 );
                        WRITE_SCRIPT_FIELD(Vector4, glm::vec4 );
                        WRITE_SCRIPT_FIELD(Entity,  UUID      );
                    }
                    out << YAML::EndMap; // ScriptFields
                }
                out << YAML::EndSeq;
            }

            out << YAML::EndMap; // ScriptComponent
        }*/

        SerializeReflectedComponent<SpriteRendererComponent>(out, entity);
        SerializeReflectedComponent<CircleRendererComponent>(out, entity);
        SerializeReflectedComponent<RigidBody2DComponent>(out, entity);
        SerializeReflectedComponent<BoxCollider2DComponent>(out, entity);
        SerializeReflectedComponent<CircleCollider2DComponent>(out, entity);
        SerializeReflectedComponent<RigidBody3DComponent>(out, entity);
        SerializeReflectedComponent<BoxCollider3DComponent>(out, entity);
        SerializeReflectedComponent<SphereCollider3DComponent>(out, entity);
        SerializeReflectedComponent<CapsuleCollider3DComponent>(out, entity);
        SerializeReflectedComponent<CylinderCollider3DComponent>(out, entity);
        SerializeReflectedComponent<PlaneCollider3DComponent>(out, entity);

        if (entity.HasComponent<PhysicsJoint3DComponent>())
        {
            const auto& joint = entity.GetComponent<PhysicsJoint3DComponent>();
            out << YAML::Key << "PhysicsJoint3DComponent" << YAML::BeginMap;
            out << YAML::Key << "ConnectedEntity" << YAML::Value << static_cast<uint64_t>(joint.ConnectedEntity);
            out << YAML::Key << "EnableCollision" << YAML::Value << joint.EnableCollision;
            out << YAML::Key << "Axes" << YAML::Value << YAML::BeginSeq;
            for (int axis = 0; axis < 6; ++axis)
            {
                const PhysicsJoint3DComponent::Drive& drive = joint.Drives[axis];
                out << YAML::Flow << YAML::BeginMap;
                out << YAML::Key << "Motion" << YAML::Value << static_cast<int>(joint.Axes[axis]);
                out << YAML::Key << "Min" << YAML::Value << joint.Min[axis] << YAML::Key << "Max" << YAML::Value << joint.Max[axis];
                if (axis < 3)
                    out << YAML::Key << "LimitStiffness" << YAML::Value << joint.LimitStiffness[axis] << YAML::Key << "LimitDamping" << YAML::Value << joint.LimitDamping[axis];
                if (drive.Enabled)
                {
                    out << YAML::Key << "DrivePosition" << YAML::Value << drive.PositionTarget << YAML::Key << "DriveVelocity" << YAML::Value << drive.VelocityTarget;
                    out << YAML::Key << "DriveStiffness" << YAML::Value << drive.Stiffness << YAML::Key << "DriveDamping" << YAML::Value << drive.Damping;
                    out << YAML::Key << "DriveMaxForce" << YAML::Value << drive.MaxForce;
                }
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;
            out << YAML::EndMap;
        }

        if (entity.HasComponent<CollisionFilter3DComponent>())
        {
            const auto& filter = entity.GetComponent<CollisionFilter3DComponent>();
            out << YAML::Key << "CollisionFilter3DComponent" << YAML::BeginMap;
            out << YAML::Key << "Systems" << YAML::Value << YAML::Flow << filter.Systems;
            out << YAML::Key << "CollideWith" << YAML::Value << YAML::Flow << filter.CollideWith;
            out << YAML::Key << "NotCollideWith" << YAML::Value << YAML::Flow << filter.NotCollideWith;
            out << YAML::EndMap;
        }

        SerializeReflectedComponent<MeshCollider3DComponent>(out, entity);
        SerializeReflectedComponent<CharacterController3DComponent>(out, entity);

        if (entity.HasComponent<MetadataComponent>())
        {
            // A list of pairs: the order is kept (a map would sort it).
            out << YAML::Key << "MetadataComponent" << YAML::Value << YAML::BeginSeq;
            for (const auto& [key, value] : entity.GetComponent<MetadataComponent>().Values)
                out << YAML::Flow << YAML::BeginSeq << key << value << YAML::EndSeq;
            out << YAML::EndSeq;
        }

        SerializeReflectedComponent<TextComponent>(out, entity);
        SerializeReflectedComponent<BoneSocketComponent>(out, entity);

        out << YAML::EndMap; // Corrected: No parentheses
    }

    std::string SceneSerializer::EmitScene(size_t& scriptComponentCount, size_t& scriptClassCount, const std::unordered_set<UUID>* exclude, bool forFile)
    {
        YAML::Emitter out;
        scriptComponentCount = 0;
        scriptClassCount = 0;
        out << YAML::BeginMap; // Corrected: No parentheses
        out << YAML::Key << "Scene" << YAML::Value << "Untitled";
        out << YAML::Key << "Entities" << YAML::Value << YAML::BeginSeq; // Corrected: No parentheses
        m_Scene->m_Registry.view<TagComponent>().each([&](auto entityID, TagComponent&)
        {
            Entity entity(entityID, m_Scene.get());
            if (!entity || IsSpawnedModelNode(*m_Scene, entity.GetUUID()) || IsSpawnedPrefabNode(*m_Scene, entity.GetUUID()))
                return;
            if (exclude && exclude->contains(entity.GetUUID()))
                return; // in a world cell's file
            if (entity.HasComponent<HLODComponent>())
                return; // generated (Build HLODs), kept in the HLOD grid's cells
            if (entity.HasComponent<TransientSplineInstanceComponent>())
                return; // generated deterministically by SplineInstancerComponent
            if (forFile && m_Scene->GetEntityLevel(entity) != 0)
                return; // in a sub-level's file

            if (entity.HasComponent<ScriptComponent>())
            {
                ++scriptComponentCount;
                scriptClassCount += entity.GetComponent<ScriptComponent>().ClassNames.size();
            }

            SerializeEntity(out, *m_Scene, entity);
        });
        // An undo state keeps the hidden sub-levels' entities too (kept aside while hidden: hidden again once read).
        if (!forFile)
        {
            for (auto& [level, stash] : m_Scene->m_HiddenSubLevels)
            {
                for (UUID id : stash.Order)
                {
                    Entity entity = stash.Entities->GetEntityByUUID(id);
                    if (entity && !IsSpawnedModelNode(*stash.Entities, id) && !IsSpawnedPrefabNode(*stash.Entities, id) &&
                        !entity.HasComponent<TransientSplineInstanceComponent>())
                        SerializeEntity(out, *stash.Entities, entity);
                }
            }
        }
        out << YAML::EndSeq; // Corrected: No parentheses
        if (!m_Scene->m_Folders.empty())
        {
            out << YAML::Key << "Folders" << YAML::Value << YAML::BeginSeq;
            for (const std::string& folder : m_Scene->m_Folders)
                out << folder;
            out << YAML::EndSeq;
        }
        if (!m_Scene->m_CollapsedFolders.empty())
        {
            out << YAML::Key << "CollapsedFolders" << YAML::Value << YAML::Flow << YAML::BeginSeq;
            for (const std::string& folder : m_Scene->m_CollapsedFolders)
                out << folder;
            out << YAML::EndSeq;
        }
        WriteWorldPartition(out, *m_Scene);
        WriteSubLevels(out, *m_Scene, forFile);
        out << YAML::EndMap; // Corrected: No parentheses
        return std::string(out.c_str(), out.size());
    }

    void SceneSerializer::WriteSubLevels(YAML::Emitter& out, Scene& scene, bool forFile)
    {
        if (scene.m_SubLevels.empty())
            return;
        out << YAML::Key << "SubLevels" << YAML::Value << YAML::BeginSeq;
        for (const Scene::SubLevel& subLevel : scene.m_SubLevels)
        {
            out << YAML::BeginMap;
            out << YAML::Key << "Level" << YAML::Value << static_cast<uint64_t>(subLevel.Level);
            out << YAML::Key << "AlwaysLoaded" << YAML::Value << subLevel.AlwaysLoaded;
            out << YAML::Key << "Visible" << YAML::Value << subLevel.Visible;
            out << YAML::Key << "Locked" << YAML::Value << subLevel.Locked;
            if (subLevel.HasTransform())
            {
                out << YAML::Key << "Offset" << YAML::Value << YAML::Flow << YAML::BeginSeq << subLevel.Offset.x << subLevel.Offset.y << subLevel.Offset.z << YAML::EndSeq;
                out << YAML::Key << "Yaw" << YAML::Value << subLevel.Yaw;
            }
            if (!forFile && subLevel.Loaded)
            {
                Scene* from = nullptr;
                out << YAML::Key << "Roots" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                for (Entity root : scene.GetSubLevelRoots(subLevel.Level, from))
                    out << static_cast<uint64_t>(root.GetUUID());
                out << YAML::EndSeq;
            }
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
        if (!forFile && scene.m_CurrentLevel != 0)
            out << YAML::Key << "CurrentLevel" << YAML::Value << static_cast<uint64_t>(scene.m_CurrentLevel);
    }

    void SceneSerializer::ReadSubLevels(Scene& scene, const YAML::Node& data)
    {
        const YAML::Node list = data["SubLevels"];
        if (!list || !list.IsSequence())
            return;
        scene.m_SubLevels.clear();
        bool undoState = false;
        for (const YAML::Node& node : list)
        {
            if (!node["Level"])
                continue;
            Scene::SubLevel subLevel;
            subLevel.Level = node["Level"].as<uint64_t>();
            subLevel.AlwaysLoaded = node["AlwaysLoaded"] ? node["AlwaysLoaded"].as<bool>() : true;
            subLevel.Visible = node["Visible"] ? node["Visible"].as<bool>() : true;
            subLevel.Locked = node["Locked"] ? node["Locked"].as<bool>() : false;
            if (const YAML::Node offset = node["Offset"]; offset && offset.IsSequence() && offset.size() == 3)
                subLevel.Offset = { offset[0].as<double>(), offset[1].as<double>(), offset[2].as<double>() };
            if (node["Yaw"])
                subLevel.Yaw = node["Yaw"].as<float>();
            if (subLevel.Level == 0 || scene.FindSubLevel(subLevel.Level))
                continue;
            // An undo state: the sub-level's entities were read with the rest; its roots say which.
            if (const YAML::Node roots = node["Roots"])
            {
                undoState = true;
                subLevel.Loaded = true;
                for (const YAML::Node& root : roots)
                {
                    if (Entity entity = scene.GetEntityByUUID(root.as<uint64_t>()))
                        scene.TagLevelTree(entity, subLevel.Level);
                }
            }
            scene.m_SubLevels.push_back(subLevel);
        }
        if (!undoState)
            return;
        scene.m_SubLevelEditing = true;
        for (const Scene::SubLevel& subLevel : std::vector<Scene::SubLevel>(scene.m_SubLevels))
        {
            if (subLevel.Loaded && !subLevel.Visible)
                scene.HideSubLevel(subLevel.Level);
        }
        if (data["CurrentLevel"])
            scene.SetCurrentLevel(data["CurrentLevel"].as<uint64_t>());
    }

    std::string SceneSerializer::SubLevelText(Scene& scene, const std::vector<Entity>& roots, const std::string& name)
    {
        std::vector<Entity> entities;
        std::set<std::string> folders;
        for (UUID id : Scene::TreeOrder(scene, roots))
        {
            Entity entity = scene.GetEntityByUUID(id);
            if (!entity || IsSpawnedModelNode(scene, id) || IsSpawnedPrefabNode(scene, id))
                continue;
            entities.push_back(entity);
            if (entity.HasComponent<FolderComponent>())
            {
                // The folder and the ones above it ("a/b": "a" too).
                const std::string& path = entity.GetComponent<FolderComponent>().Path;
                for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', slash + 1))
                    folders.insert(path.substr(0, slash));
                if (!path.empty())
                    folders.insert(path);
            }
        }
        std::sort(entities.begin(), entities.end(), [](Entity a, Entity b) { return static_cast<uint64_t>(a.GetUUID()) < static_cast<uint64_t>(b.GetUUID()); });

        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "Scene" << YAML::Value << name;
        out << YAML::Key << "Entities" << YAML::Value << YAML::BeginSeq;
        for (Entity entity : entities)
            SerializeEntity(out, scene, entity);
        out << YAML::EndSeq;
        if (!folders.empty())
        {
            out << YAML::Key << "Folders" << YAML::Value << YAML::BeginSeq;
            for (const std::string& folder : folders)
                out << folder;
            out << YAML::EndSeq;
        }
        out << YAML::EndMap;
        return std::string(out.c_str(), out.size());
    }

    bool SceneSerializer::SaveSubLevels(Scene& scene)
    {
        bool written = true;
        for (const Scene::SubLevel& subLevel : scene.m_SubLevels)
        {
            if (!subLevel.Loaded || !AssetManager::IsAssetHandleValid(subLevel.Level))
                continue; // never read: its file is left as it is
            const AssetMetadata& metadata = AssetManager::GetMetadata(subLevel.Level);
            const std::filesystem::path path = Project::GetActiveAssetDirectory() / metadata.FilePath;
            Scene* from = nullptr;
            std::vector<Entity> roots = scene.GetSubLevelRoots(subLevel.Level, from);
            // The file keeps the level in its own space: the level transform taken out for the text, the roots' exact values put back.
            std::vector<TransformComponent> placed;
            if (subLevel.HasTransform())
            {
                for (Entity root : roots)
                    placed.push_back(root.HasComponent<TransformComponent>() ? root.GetComponent<TransformComponent>() : TransformComponent());
                Scene::TransformRoots(roots, glm::inverse(subLevel.GetTransform()));
            }
            const std::string text = SubLevelText(*from, roots, metadata.FilePath.stem().string());
            for (size_t index = 0; index < placed.size(); ++index)
            {
                if (roots[index].HasComponent<TransformComponent>())
                {
                    roots[index].GetComponent<TransformComponent>() = placed[index];
                    roots[index].MarkTransformDirty();
                }
            }
            {
                std::ifstream in(path, std::ios::binary);
                std::string current((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                if (in.good() || in.eof())
                {
                    if (current == text)
                        continue; // unchanged
                }
            }
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << text;
            out.close();
            if (!out)
            {
                NOX_CORE_ERROR("Level `{}` could not be written ({})", metadata.FilePath.stem().string(), path.string());
                written = false;
                continue;
            }
            NOX_CORE_INFO("Saved level '{}' ({} root entities)", path.string(), roots.size());
        }
        return written;
    }

    void SceneSerializer::WriteWorldPartition(YAML::Emitter& out, Scene& scene)
    {
        const WorldPartition& world = scene.GetWorldPartition();
        if (!world.Settings.Enabled)
            return;
        out << YAML::Key << "WorldPartition" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "CellSize" << YAML::Value << world.Settings.CellSize;
        out << YAML::Key << "LoadingRange" << YAML::Value << world.Settings.LoadingRange;
        out << YAML::Key << "HLODCellSize" << YAML::Value << world.Settings.HLODCellSize;
        out << YAML::Key << "HLODLoadingRange" << YAML::Value << world.Settings.HLODLoadingRange;
        out << YAML::Key << "HLODError" << YAML::Value << world.Settings.HLODError;
        out << YAML::Key << "HLODMaxTriangles" << YAML::Value << world.Settings.HLODMaxTriangles;
        out << YAML::Key << "HLODTexelsPerMeter" << YAML::Value << world.Settings.HLODTexelsPerMeter;
        out << YAML::Key << "CellDirectory" << YAML::Value << world.CellDirectory.generic_string();
        // One line a cell: level, x, z, entities, bounds min, bounds max (world units), and the grid when not the world's (HLODs: 1).
        out << YAML::Key << "Cells" << YAML::Value << YAML::BeginSeq;
        for (const auto& [cell, info] : world.Cells)
        {
            out << YAML::Flow << YAML::BeginSeq << cell.Level << cell.X << cell.Z << info.Entities
                << info.BoundsMin.x << info.BoundsMin.y << info.BoundsMin.z << info.BoundsMax.x << info.BoundsMax.y << info.BoundsMax.z;
            if (cell.Grid != WorldGrid::WorldGridIndex)
                out << cell.Grid;
            out << YAML::EndSeq;
        }
        out << YAML::EndSeq;
        out << YAML::EndMap;
    }

    void SceneSerializer::ReadWorldPartition(Scene& scene, const YAML::Node& data)
    {
        const YAML::Node node = data["WorldPartition"];
        if (!node)
            return;
        WorldPartition& world = scene.GetWorldPartition();
        world.Settings.Enabled = true;
        if (node["CellSize"])
            world.Settings.CellSize = node["CellSize"].as<float>();
        if (node["LoadingRange"])
            world.Settings.LoadingRange = node["LoadingRange"].as<float>();
        if (node["HLODCellSize"])
            world.Settings.HLODCellSize = node["HLODCellSize"].as<float>();
        if (node["HLODLoadingRange"])
            world.Settings.HLODLoadingRange = node["HLODLoadingRange"].as<float>();
        if (node["HLODError"])
            world.Settings.HLODError = node["HLODError"].as<float>();
        if (node["HLODMaxTriangles"])
            world.Settings.HLODMaxTriangles = node["HLODMaxTriangles"].as<uint32_t>();
        if (node["HLODTexelsPerMeter"])
            world.Settings.HLODTexelsPerMeter = node["HLODTexelsPerMeter"].as<float>();
        if (node["CellDirectory"])
            world.CellDirectory = node["CellDirectory"].as<std::string>();
        world.Cells.clear();
        if (const YAML::Node cells = node["Cells"])
        {
            for (const YAML::Node& entry : cells)
            {
                if (!entry.IsSequence() || entry.size() < 10)
                    continue;
                const WorldCellCoord cell{ entry[0].as<int32_t>(), entry[1].as<int32_t>(), entry[2].as<int32_t>(),
                                           entry.size() > 10 ? entry[10].as<int32_t>() : WorldGrid::WorldGridIndex };
                WorldCellInfo& info = world.Cells[cell];
                info.Entities = entry[3].as<uint32_t>();
                info.BoundsMin = { entry[4].as<double>(), entry[5].as<double>(), entry[6].as<double>() };
                info.BoundsMax = { entry[7].as<double>(), entry[8].as<double>(), entry[9].as<double>() };
            }
        }
    }

    std::string SceneSerializer::WorldCellText(Scene& scene, const std::vector<Entity>& roots, const std::string& name, uint32_t* outCount)
    {
        // The roots' trees in the order of their IDs: the same entities give the same text, so whether a loaded cell changed is a
        // comparison with its file. The order does not matter to reading (entities find each other by ID).
        std::vector<Entity> entities;
        for (Entity root : roots)
        {
            std::function<void(Entity)> visit = [&](Entity entity)
            {
                if (!IsSpawnedModelNode(scene, entity.GetUUID()) && !IsSpawnedPrefabNode(scene, entity.GetUUID()))
                    entities.push_back(entity);
                if (!entity.HasComponent<RelationshipComponent>())
                    return;
                for (UUID childID : entity.GetComponent<RelationshipComponent>().Children)
                {
                    if (Entity child = scene.GetEntityByUUID(childID))
                        visit(child);
                }
            };
            visit(root);
        }
        std::sort(entities.begin(), entities.end(), [](Entity a, Entity b) { return static_cast<uint64_t>(a.GetUUID()) < static_cast<uint64_t>(b.GetUUID()); });

        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "Scene" << YAML::Value << name;
        out << YAML::Key << "Entities" << YAML::Value << YAML::BeginSeq;
        for (Entity entity : entities)
            SerializeEntity(out, scene, entity);
        out << YAML::EndSeq;
        out << YAML::EndMap;
        if (outCount)
            *outCount = static_cast<uint32_t>(entities.size());
        return std::string(out.c_str(), out.size());
    }

    std::string SceneSerializer::MergeWorldCellText(Scene& scene, const std::string& fileText, const std::vector<Entity>& roots, const std::string& name,
                                                    uint32_t& outCount)
    {
        // The file's entities with the given trees put in: one already there is replaced, the others kept; in the order of IDs.
        std::map<uint64_t, YAML::Node> entities;
        if (!fileText.empty())
        {
            try
            {
                std::string text = fileText;
                if (IsRuntimeScene(text) && !RuntimeSceneText(fileText, name, text))
                    text.clear();
                const YAML::Node file = YAML::Load(text);
                if (const YAML::Node list = file["Entities"])
                {
                    for (const YAML::Node& entity : list)
                        entities[entity["Entity"].as<uint64_t>()] = entity;
                }
            }
            catch (const YAML::Exception& exception)
            {
                NOX_CORE_ERROR("World cell `{}`: its file could not be read ({}); it is written with the moved entities only", name, exception.what());
            }
        }
        if (!roots.empty())
        {
            const YAML::Node added = YAML::Load(WorldCellText(scene, roots, name, nullptr));
            for (const YAML::Node& entity : added["Entities"])
                entities[entity["Entity"].as<uint64_t>()] = entity;
        }

        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "Scene" << YAML::Value << name;
        out << YAML::Key << "Entities" << YAML::Value << YAML::BeginSeq;
        for (const auto& [id, entity] : entities)
            out << entity;
        out << YAML::EndSeq;
        out << YAML::EndMap;
        outCount = static_cast<uint32_t>(entities.size());
        return std::string(out.c_str(), out.size());
    }

    std::string SceneSerializer::SerializeToText()
    {
        size_t scriptComponentCount = 0;
        size_t scriptClassCount = 0;
        return EmitScene(scriptComponentCount, scriptClassCount, nullptr, false);
    }

    void SceneSerializer::Serialize(const std::filesystem::path& filepath)
    {
        size_t scriptComponentCount = 0;
        size_t scriptClassCount = 0;
        // A world: the cells' files first (they update the index the scene file holds), and their entities stay out of it.
        std::unordered_set<UUID> inCells;
        if (m_Scene->IsWorldPartitioned() && !m_Scene->SaveWorldCells(filepath, inCells))
            NOX_CORE_ERROR("Saving scene '{}': some world cells could not be written", filepath.string());
        // Sub-levels: each into its own file (its entities stay out of this one).
        if (!m_Scene->m_SubLevels.empty() && !SaveSubLevels(*m_Scene))
            NOX_CORE_ERROR("Saving scene '{}': some sub-levels could not be written", filepath.string());
        const std::string text = EmitScene(scriptComponentCount, scriptClassCount, inCells.empty() ? nullptr : &inCells, true);

        const std::filesystem::path filePath(filepath);
        std::ofstream fout(filePath);
        if (!fout)
        {
            NOX_CORE_ERROR("Failed to save scene '{}': could not open the file", filePath.string());
            return;
        }

        fout << text;
        fout.close();
        if (!fout)
        {
            NOX_CORE_ERROR("Failed to save scene '{}': write failed", filePath.string());
            return;
        }

        NOX_CORE_INFO("Saved scene '{}' with {} script component(s) and {} script class assignment(s)",
                      filePath.string(), scriptComponentCount, scriptClassCount);
    }

    YAML::Node SceneSerializer::EntityToNode(Scene& scene, Entity entity)
    {
        YAML::Emitter out;
        SerializeEntity(out, scene, entity, true);
        return YAML::Load(out.c_str());
    }

    std::string SceneSerializer::EntityToText(Scene& scene, Entity entity)
    {
        YAML::Emitter out;
        SerializeEntity(out, scene, entity, true);
        return std::string(out.c_str(), out.size());
    }

    std::string SceneSerializer::PrefabToText(Scene& scene, const std::vector<Entity>& entities, const std::string& name)
    {
        std::unordered_set<UUID> chosen;
        for (Entity entity : entities)
        {
            if (entity && !IsSpawnedModelNode(scene, entity.GetUUID()) && !IsSpawnedPrefabNode(scene, entity.GetUUID()) &&
                !entity.HasComponent<TransientSplineInstanceComponent>())
                chosen.insert(entity.GetUUID());
        }

        // Selected entities whose parent is not selected: the tops of the prefab. Everything below them comes along.
        std::vector<Entity> tops;
        for (Entity entity : entities)
        {
            if (!entity || !chosen.contains(entity.GetUUID()))
                continue;
            const bool parentChosen = entity.HasComponent<RelationshipComponent>() && chosen.contains(entity.GetComponent<RelationshipComponent>().Parent);
            if (!parentChosen && std::find(tops.begin(), tops.end(), entity) == tops.end())
                tops.push_back(entity);
        }
        if (tops.empty())
            return std::string();

        // The entities a prefab instance spawned are not written (the instance is), but what hangs below them and is not theirs is:
        // it names the spawned parent by its UUID, derived from the instance's (which is its id in the file), and the spawn links it up.
        std::vector<Entity> written; // depth first, parents before children
        std::function<void(Entity, bool)> collect = [&](Entity entity, bool write)
        {
            if (write)
                written.push_back(entity);
            if (!entity.HasComponent<RelationshipComponent>())
                return;
            for (UUID childID : entity.GetComponent<RelationshipComponent>().Children)
            {
                Entity child = scene.GetEntityByUUID(childID);
                if (child && !IsSpawnedModelNode(scene, childID))
                    collect(child, !IsSpawnedPrefabNode(scene, childID));
            }
        };
        for (Entity top : tops)
            collect(top, true);

        auto worldPosition = [](Entity entity) -> glm::dvec3
        {
            if (entity.HasComponent<WorldTransformComponent>())
                return entity.GetComponent<WorldTransformComponent>().GetPosition();
            return entity.GetComponent<TransformComponent>().Translation;
        };

        // Several tops hang from a new empty root. So does a single prefab instance: a prefab whose own root were an instance would be a
        // variant of that prefab (P6c); this makes the instance a nested one.
        const bool synthesizedRoot = tops.size() > 1 || tops.front().HasComponent<PrefabInstanceComponent>();
        const UUID rootID = synthesizedRoot ? UUID() : tops.front().GetUUID();
        const glm::dvec3 pivot = worldPosition(tops.front());

        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "Prefab" << YAML::Value << name;
        out << YAML::Key << "Root" << YAML::Value << static_cast<uint64_t>(rootID);
        out << YAML::Key << "Entities" << YAML::Value << YAML::BeginSeq;

        if (synthesizedRoot)
        {
            out << YAML::BeginMap;
            out << YAML::Key << "Entity" << YAML::Value << static_cast<uint64_t>(rootID);
            out << YAML::Key << "TagComponent" << YAML::Value << YAML::BeginMap << YAML::Key << "Tag" << YAML::Value << name << YAML::EndMap;
            out << YAML::Key << "TransformComponent" << YAML::Value << YAML::BeginMap;
            out << YAML::Key << "Translation" << YAML::Value << glm::vec3(0.0f);
            out << YAML::Key << "Rotation" << YAML::Value << glm::vec3(0.0f);
            out << YAML::Key << "Scale" << YAML::Value << glm::vec3(1.0f);
            out << YAML::EndMap;
            out << YAML::Key << "RelationshipComponent" << YAML::Value << YAML::BeginMap;
            out << YAML::Key << "Parent" << YAML::Value << uint64_t(0);
            out << YAML::Key << "Children" << YAML::Value << YAML::BeginSeq;
            for (Entity top : tops)
                out << static_cast<uint64_t>(top.GetUUID());
            out << YAML::EndSeq << YAML::EndMap;
            out << YAML::EndMap;
        }

        // Script fields that point at an entity which does not end up in the file would point into the scene the prefab was made from: they are
        // cleared in the file (the scene's entity keeps its reference).
        std::unordered_set<UUID> inPrefab;
        for (Entity entity : written)
            inPrefab.insert(entity.GetUUID());
        inPrefab.insert(rootID);
        auto serializeEntry = [&](Entity entity)
        {
            if (!entity.HasComponent<ScriptComponent>())
            {
                SerializeEntity(out, scene, entity);
                return;
            }
            auto& references = entity.GetComponent<ScriptComponent>().EntityReferences;
            const auto saved = references;
            for (auto& [className, fields] : references)
            {
                for (auto& [fieldName, reference] : fields)
                {
                    if (reference.IsModelNode() || reference.Entity == 0 || inPrefab.contains(reference.Entity))
                        continue;
                    NOX_CORE_INFO("Prefab '{}': {}.{} of '{}' points at an entity outside the prefab; it is cleared in the file", name, className, fieldName, entity.GetName());
                    reference.Entity = 0;
                }
            }
            SerializeEntity(out, scene, entity);
            references = saved;
        };

        for (Entity entity : written)
        {
            const bool isTop = std::find(tops.begin(), tops.end(), entity) != tops.end();
            if (synthesizedRoot && isTop)
            {
                // Under the new root at the place it had relative to the first selected entity (its transform is put back).
                auto& transform = entity.GetComponent<TransformComponent>();
                const glm::dvec3 original = transform.Translation;
                transform.Translation = worldPosition(entity) - pivot;
                serializeEntry(entity);
                transform.Translation = original;
            }
            else
            {
                serializeEntry(entity);
            }
        }
        out << YAML::EndSeq << YAML::EndMap;
        return out.c_str();
    }

    bool SceneSerializer::SerializePrefab(Scene& scene, const std::vector<Entity>& entities, const std::string& name, const std::filesystem::path& filepath)
    {
        const std::string text = PrefabToText(scene, entities, name);
        if (text.empty())
            return false;

        std::error_code error;
        std::filesystem::create_directories(filepath.parent_path(), error);
        std::ofstream fout(filepath);
        if (!fout)
        {
            NOX_CORE_ERROR("Failed to save prefab '{}': could not open the file", filepath.string());
            return false;
        }
        fout << text;
        fout.close();
        if (!fout)
        {
            NOX_CORE_ERROR("Failed to save prefab '{}': write failed", filepath.string());
            return false;
        }

        NOX_CORE_INFO("Saved prefab '{}'", filepath.string());
        return true;
    }

    namespace
    {
        // The runtime form of a scene (SerializeRuntime): a header that says what the file is and how long its scene is, then the
        // scene as Serialize writes it. A packaged game can tell a cut-off or foreign file from a scene before it parses a byte; a
        // binary encoding of the components can replace the body later (a new version) without changing the callers.
        constexpr char RuntimeSceneMagic[8] = { 'N', 'O', 'X', 'S', 'C', 'E', 'N', 'E' };
        constexpr uint32_t RuntimeSceneVersion = 1; // body: the scene's YAML text
    }

    bool SceneSerializer::SerializeRuntime(const std::filesystem::path& filepath)
    {
        const std::string text = SerializeToText();
        std::ofstream out(filepath, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            NOX_CORE_ERROR("Failed to save runtime scene '{}': could not open the file", filepath.string());
            return false;
        }
        const uint64_t size = text.size();
        out.write(RuntimeSceneMagic, sizeof(RuntimeSceneMagic));
        out.write(reinterpret_cast<const char*>(&RuntimeSceneVersion), sizeof(RuntimeSceneVersion));
        out.write(reinterpret_cast<const char*>(&size), sizeof(size));
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out)
        {
            NOX_CORE_ERROR("Failed to save runtime scene '{}': write failed", filepath.string());
            return false;
        }
        return true;
    }

    bool SceneSerializer::IsRuntimeScene(const std::string& bytes)
    {
        return bytes.size() >= sizeof(RuntimeSceneMagic) && std::equal(std::begin(RuntimeSceneMagic), std::end(RuntimeSceneMagic), bytes.begin());
    }

    void SceneSerializer::ReadPrefabChanges(const YAML::Node& node, std::vector<PrefabPropertyOverride>& overrides, std::vector<PrefabStructureChange>& structure,
                                            std::vector<PrefabNestedChange>& nested)
    {
        if (auto overridesNode = node["Overrides"])
        {
            for (const auto& item : overridesNode)
            {
                PrefabPropertyOverride& propertyOverride = overrides.emplace_back();
                propertyOverride.Entity = item["Entity"].as<uint64_t>();
                propertyOverride.Component = item["Component"].as<std::string>();
                propertyOverride.Field = item["Field"].as<std::string>();
                propertyOverride.Value = item["Value"].as<std::string>();
            }
        }
        if (auto structureNode = node["Structure"])
        {
            for (const auto& item : structureNode)
            {
                PrefabStructureChange& change = structure.emplace_back();
                const std::string kind = item["Kind"].as<std::string>();
                change.Kind = kind == "RemovedEntity" ? PrefabStructureChange::ChangeKind::RemovedEntity
                            : kind == "RemovedComponent" ? PrefabStructureChange::ChangeKind::RemovedComponent : PrefabStructureChange::ChangeKind::AddedComponent;
                change.Entity = item["Entity"].as<uint64_t>();
                change.Component = item["Component"].as<std::string>();
                change.Value = item["Value"].as<std::string>();
            }
        }
        if (auto nestedNode = node["Nested"])
        {
            for (const auto& item : nestedNode)
            {
                PrefabNestedChange& change = nested.emplace_back();
                change.Entity = item["Entity"].as<uint64_t>();
                ReadPrefabChanges(item, change.Overrides, change.Structure, change.Nested);
            }
        }
    }

    YAML::Node SceneSerializer::PrefabChangesToNode(const std::vector<PrefabPropertyOverride>& overrides, const std::vector<PrefabStructureChange>& structure,
                                                    const std::vector<PrefabNestedChange>& nested)
    {
        YAML::Emitter out;
        out << YAML::BeginMap;
        WritePrefabChanges(out, overrides, structure, nested);
        out << YAML::EndMap;
        return YAML::Load(out.c_str());
    }

    void SceneSerializer::DeserializeEntityComponents(Scene& scene, const YAML::Node& entity, Entity deserializedEntity, bool keepPlacement)
    {
        // Switched off (the Inspector's Active box): written only then, so most entities carry nothing.
        if (const YAML::Node active = entity["Active"]; active && !active.as<bool>() && !deserializedEntity.HasComponent<InactiveComponent>())
            deserializedEntity.AddComponent<InactiveComponent>();

        auto transformComponent = entity["TransformComponent"];
        if (transformComponent && !keepPlacement)
        {
            // Entities always have transforms
            auto& tc = deserializedEntity.GetComponent<TransformComponent>();
            tc.Translation = transformComponent["Translation"].as<glm::dvec3>();
            tc.Rotation = transformComponent["Rotation"].as<glm::vec3>();
            tc.Scale = transformComponent["Scale"].as<glm::vec3>();
        }

        auto relationshipComponent = entity["RelationshipComponent"];
        if (relationshipComponent && !keepPlacement)
        {
            auto& rc = deserializedEntity.AddComponent<RelationshipComponent>();
            rc.Parent = relationshipComponent["Parent"].as<uint64_t>(); // Or uses UUID converter if registered

            auto childrenSeq = relationshipComponent["Children"];
            if (childrenSeq)
            {
                for (auto child : childrenSeq)
                {
                    rc.Children.push_back(child.as<uint64_t>());
                }
            }
        }

        auto meshComponent = entity["MeshComponent"];
        if (meshComponent)
        {
            auto& mc = deserializedEntity.AddComponent<MeshComponent>();
            if (meshComponent["MeshHandle"])
                mc.Mesh = meshComponent["MeshHandle"].as<AssetHandle>();
            if (meshComponent["SubmeshIndex"])
                mc.SubmeshIndex = meshComponent["SubmeshIndex"].as<uint32_t>();
            if (meshComponent["SubmeshCount"])
                mc.SubmeshCount = meshComponent["SubmeshCount"].as<uint32_t>();
            if (meshComponent["FirstPerson"])
                mc.FirstPerson = meshComponent["FirstPerson"].as<bool>();
            if (const YAML::Node weights = meshComponent["MorphWeights"]; weights && weights.IsMap())
            {
                for (const auto& weight : weights)
                    mc.MorphWeights[weight.first.as<std::string>()] = weight.second.as<float>();
            }
        }

        if (auto folderComponent = entity["FolderComponent"])
        {
            if (folderComponent["Path"])
                deserializedEntity.AddComponent<FolderComponent>(folderComponent["Path"].as<std::string>());
        }

        // (An instance root spawned from a prefab keeps its own component: a prefab does not nest itself in P1.)
        if (auto prefabInstance = entity["PrefabInstanceComponent"]; prefabInstance && !deserializedEntity.HasComponent<PrefabInstanceComponent>())
        {
            auto& instance = deserializedEntity.AddComponent<PrefabInstanceComponent>();
            instance.Prefab = prefabInstance["Prefab"].as<uint64_t>();
            ReadPrefabChanges(prefabInstance, instance.Overrides, instance.Structure, instance.Nested);
        }

        if (auto modelInstance = entity["ModelInstanceComponent"])
        {
            auto& instance = deserializedEntity.AddComponent<ModelInstanceComponent>();
            instance.Model = modelInstance["Model"].as<uint64_t>();
            if (modelInstance["AtFileLayout"])
                instance.AtFileLayout = modelInstance["AtFileLayout"].as<bool>();
            if (auto removedNodes = modelInstance["RemovedNodes"])
            {
                for (auto node : removedNodes)
                    instance.RemovedNodes.push_back(node.as<uint32_t>());
            }
            if (auto overrides = modelInstance["Overrides"])
            {
                for (auto node : overrides)
                {
                    ModelNodeOverride& nodeOverride = instance.Overrides.emplace_back();
                    nodeOverride.NodeIndex = node["Node"].as<uint32_t>();
                    if (node["Name"])
                        nodeOverride.Name = node["Name"].as<std::string>();
                    if (node["Translation"])
                    {
                        TransformComponent transform;
                        transform.Translation = node["Translation"].as<glm::dvec3>();
                        transform.Rotation = node["Rotation"].as<glm::vec3>();
                        transform.Scale = node["Scale"].as<glm::vec3>();
                        nodeOverride.Transform = transform;
                    }
                    if (auto materials = node["MaterialAssets"])
                    {
                        for (auto material : materials)
                            nodeOverride.MaterialAssets.push_back(material.as<uint64_t>());
                    }
                }
            }
        }

        auto materialComponent = entity["MaterialComponent"];
        if (materialComponent)
        {
            auto& mc = deserializedEntity.AddComponent<MaterialComponent>();

            auto materialAssetsSeq = materialComponent["MaterialAssets"];
            if (materialAssetsSeq)
            {
                mc.MaterialAssets.clear();
                for (auto node : materialAssetsSeq)
                    mc.MaterialAssets.push_back(node.as<uint64_t>());
            }
            if (auto parameters = materialComponent["Parameters"]; parameters && parameters.IsSequence())
            {
                for (const YAML::Node& node : parameters)
                {
                    MaterialComponent::Parameter parameter;
                    parameter.Name = MaterialParameters::FromName(node["Name"].as<std::string>(std::string()));
                    if (parameter.Name == MaterialParameter::Count)
                        continue;
                    parameter.Value = node["Value"].as<glm::vec4>(glm::vec4(1.0f));
                    parameter.Slot = node["Slot"].as<uint32_t>(UINT32_MAX);
                    mc.Parameters.push_back(parameter);
                }
            }
            if (auto graphParameters = materialComponent["GraphParameters"]; graphParameters && graphParameters.IsSequence())
            {
                for (const YAML::Node& node : graphParameters)
                {
                    MaterialComponent::GraphParameter parameter;
                    parameter.Name = node["Name"].as<std::string>(std::string());
                    if (parameter.Name.empty())
                        continue;
                    parameter.IsTexture = static_cast<bool>(node["Texture"]);
                    if (parameter.IsTexture)
                        parameter.Texture = node["Texture"].as<std::string>(std::string());
                    else
                        parameter.Value = node["Value"].as<glm::vec4>(glm::vec4(0.0f));
                    parameter.Slot = node["Slot"].as<uint32_t>(UINT32_MAX);
                    mc.GraphParameters.push_back(parameter);
                }
            }
        }

        DeserializeReflectedComponent<DirectionalLightComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<PointLightComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<SpotLightComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<RectLightComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<ReflectionProbeComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<IrradianceVolumeComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<DiscLightComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<EnvironmentLightComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<TimelinePlayerComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<UIDocumentComponent>(entity, deserializedEntity);

        if (auto audioSource = entity["AudioSourceComponent"])
        {
            auto& source = deserializedEntity.AddComponent<AudioSourceComponent>();
            if (audioSource["Sound"])
                source.Sound = audioSource["Sound"].as<AssetHandle>();
            if (audioSource["Volume"])
                source.Volume = audioSource["Volume"].as<float>();
            if (audioSource["Pitch"])
                source.Pitch = audioSource["Pitch"].as<float>();
            if (audioSource["Loop"])
                source.Loop = audioSource["Loop"].as<bool>();
            if (audioSource["PlayOnStart"])
                source.PlayOnStart = audioSource["PlayOnStart"].as<bool>();
            if (audioSource["Bus"])
                source.Bus = audioSource["Bus"].as<uint64_t>(NoxAudio::kAudioBusSFX); // the mixer bus's id
            if (audioSource["Spatial"])
                source.Spatial = audioSource["Spatial"].as<bool>();
            ReadSpatialSettings(audioSource, source.Spatialization);
            if (const YAML::Node parameters = audioSource["GraphParameters"])
            {
                for (const auto& parameter : parameters)
                {
                    NodeGraphValue value;
                    if (parameter["Name"] && parameter["Value"] && NodeGraphSerializer::ReadValue(parameter["Value"], value))
                        source.GraphParameters[parameter["Name"].as<std::string>()] = value;
                }
            }
        }

        DeserializeReflectedComponent<AudioListenerComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<ImpactSoundComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<PostProcessVolumeComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<AudioVolumeComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<AcousticProbeVolumeComponent>(entity, deserializedEntity);

        if (auto levelVolume = entity["LevelStreamingVolumeComponent"])
        {
            auto& volume = deserializedEntity.AddComponent<LevelStreamingVolumeComponent>();
            if (const YAML::Node levels = levelVolume["Levels"])
            {
                for (const YAML::Node& level : levels)
                    volume.Levels.push_back(level.as<AssetHandle>());
            }
            if (levelVolume["HalfExtents"])
                volume.HalfExtents = levelVolume["HalfExtents"].as<glm::vec3>();
            if (levelVolume["UnloadDelay"])
                volume.UnloadDelay = levelVolume["UnloadDelay"].as<float>();
        }

        DeserializeReflectedComponent<WorldPartitionComponent>(entity, deserializedEntity);

        if (auto hlod = entity["HLODComponent"])
        {
            auto& component = deserializedEntity.AddComponent<HLODComponent>();
            if (const YAML::Node source = hlod["Source"]; source && source.IsSequence() && source.size() >= 3)
                component.Source = WorldCellCoord{ source[0].as<int32_t>(), source[1].as<int32_t>(), source[2].as<int32_t>() };
        }

        DeserializeReflectedComponent<WorldStreamingSourceComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<NetworkIdentityComponent>(entity, deserializedEntity);

        if (auto particleEmitter = entity["ParticleEmitterComponent"])
        {
            auto& emitter = deserializedEntity.AddComponent<ParticleEmitterComponent>();
            auto read = [&particleEmitter](const char* key, auto& value)
            {
                if (particleEmitter[key])
                    value = particleEmitter[key].as<std::remove_reference_t<decltype(value)>>();
            };
            read("GpuSimulated", emitter.GpuSimulated);
            read("Emitting", emitter.Emitting);
            read("Looping", emitter.Looping);
            read("Duration", emitter.Duration);
            read("SpawnRate", emitter.SpawnRate);
            read("Burst", emitter.Burst);
            read("MaxParticles", emitter.MaxParticles);
            if (particleEmitter["Shape"])
            {
                const std::string shape = particleEmitter["Shape"].as<std::string>();
                emitter.Shape = shape == "Sphere" ? ParticleShape::Sphere
                              : shape == "Box" ? ParticleShape::Box
                              : shape == "Cone" ? ParticleShape::Cone
                              : shape == "MeshSurface" ? ParticleShape::MeshSurface
                              : ParticleShape::Point;
            }
            read("ShapeSize", emitter.ShapeSize);
            read("ConeAngle", emitter.ConeAngle);
            read("LifetimeMin", emitter.LifetimeMin);
            read("LifetimeMax", emitter.LifetimeMax);
            read("Velocity", emitter.Velocity);
            read("VelocityRandom", emitter.VelocityRandom);
            read("Gravity", emitter.Gravity);
            read("Drag", emitter.Drag);
            read("SpinMin", emitter.SpinMin);
            read("SpinMax", emitter.SpinMax);
            read("SizeStart", emitter.SizeStart);
            read("SizeEnd", emitter.SizeEnd);
            read("SizeRandom", emitter.SizeRandom);
            read("ColorStart", emitter.ColorStart);
            read("ColorEnd", emitter.ColorEnd);
            // Keys as [time, r, g, b, a] / [time, meters].
            emitter.ColorOverLife.clear();
            if (const YAML::Node keys = particleEmitter["ColorOverLife"]; keys && keys.IsSequence())
            {
                for (const YAML::Node& key : keys)
                {
                    if (key.IsSequence() && key.size() == 5)
                        emitter.ColorOverLife.push_back({ key[0].as<float>(), glm::vec4(key[1].as<float>(), key[2].as<float>(), key[3].as<float>(), key[4].as<float>()) });
                }
            }
            emitter.SizeOverLife.clear();
            if (const YAML::Node keys = particleEmitter["SizeOverLife"]; keys && keys.IsSequence())
            {
                for (const YAML::Node& key : keys)
                {
                    if (key.IsSequence() && key.size() == 2)
                        emitter.SizeOverLife.push_back({ key[0].as<float>(), key[1].as<float>() });
                }
            }
            read("Intensity", emitter.Intensity);
            read("Texture", emitter.Texture);
            read("FlipbookColumns", emitter.FlipbookColumns);
            read("FlipbookRows", emitter.FlipbookRows);
            read("FlipbookFPS", emitter.FlipbookFPS);
            read("FlipbookBlend", emitter.FlipbookBlend);
            if (particleEmitter["Blend"])
                emitter.Blend = particleEmitter["Blend"].as<std::string>() == "Alpha" ? ParticleBlend::Alpha : ParticleBlend::Additive;
            read("Lit", emitter.Lit);
            read("SoftParticles", emitter.SoftParticles);
            read("SoftDistance", emitter.SoftDistance);
            read("LocalSpace", emitter.LocalSpace);
            read("BurstSound", emitter.BurstSound);
            read("BurstSoundVolume", emitter.BurstSoundVolume);
            read("CurlNoiseEnabled", emitter.CurlNoiseEnabled);
            read("CurlNoiseStrength", emitter.CurlNoiseStrength);
            read("CurlNoiseFrequency", emitter.CurlNoiseFrequency);
            read("CurlNoiseScrollSpeed", emitter.CurlNoiseScrollSpeed);
            read("VortexEnabled", emitter.VortexEnabled);
            read("VortexStrength", emitter.VortexStrength);
            read("VortexRadialPull", emitter.VortexRadialPull);
            read("VortexRadius", emitter.VortexRadius);
            read("VortexAxis", emitter.VortexAxis);
            read("AttractorEnabled", emitter.AttractorEnabled);
            read("AttractorOffset", emitter.AttractorOffset);
            read("AttractorStrength", emitter.AttractorStrength);
            read("AttractorRadius", emitter.AttractorRadius);
            read("AttractorKillRadius", emitter.AttractorKillRadius);
            read("DepthCollisionEnabled", emitter.DepthCollisionEnabled);
            read("CollisionRestitution", emitter.CollisionRestitution);
            read("CollisionFriction", emitter.CollisionFriction);
            read("CollisionThickness", emitter.CollisionThickness);
            read("CollisionKillOnHit", emitter.CollisionKillOnHit);
            read("MeshSurfaceNormalSpeed", emitter.MeshSurfaceNormalSpeed);
            if (particleEmitter["RenderMode"])
                emitter.RenderMode = particleEmitter["RenderMode"].as<std::string>() == "Mesh" ? ParticleRenderMode::Mesh : ParticleRenderMode::Sprite;
            read("ParticleMesh", emitter.ParticleMesh);
            read("AlignToVelocity", emitter.AlignToVelocity);
            read("VelocityStretch", emitter.VelocityStretch);
        }

        DeserializeReflectedComponent<TrailRendererComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<BeamRendererComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<DecalComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<DistortionComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<VolumeComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<VoxelWorldComponent>(entity, deserializedEntity);
        if (const YAML::Node edits = entity["VoxelWorldEdits"]; edits && deserializedEntity.HasComponent<VoxelWorldComponent>())
        {
            auto decoded = std::make_shared<Voxel::VoxelEdits>();
            std::string error;
            if (Voxel::VoxelEdits::DecodeText(edits.as<std::string>(), *decoded, error))
                deserializedEntity.GetComponent<VoxelWorldComponent>().Edits = std::move(decoded);
            else
                NOX_CORE_ERROR("Voxel World: the scene's saved voxel edits cannot be read ({}); the world is built without them", error);
        }
        if (const YAML::Node blocks = entity["VoxelBlockTextures"]; blocks && blocks.IsSequence() && deserializedEntity.HasComponent<VoxelWorldComponent>())
        {
            auto& list = deserializedEntity.GetComponent<VoxelWorldComponent>().BlockTextures;
            list.clear();
            for (const YAML::Node& node : blocks)
            {
                Voxel::VoxelBlockTexture block;
                if (node["Material"]) block.Material = node["Material"].as<std::string>();
                if (node["Top"]) block.Top = node["Top"].as<uint64_t>();
                if (node["Side"]) block.Side = node["Side"].as<uint64_t>();
                if (node["Bottom"]) block.Bottom = node["Bottom"].as<uint64_t>();
                list.push_back(std::move(block));
            }
        }
        DeserializeReflectedComponent<LocalFogVolumeComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<WaterComponent>(entity, deserializedEntity);

        DeserializeReflectedComponent<SplineComponent>(entity, deserializedEntity);
        if (deserializedEntity.HasComponent<SplineComponent>())
        {
            auto& sc = deserializedEntity.GetComponent<SplineComponent>();
            sc.SyncCurveSettings();
            if (const YAML::Node knotsNode = entity["SplineKnots"]; knotsNode && knotsNode.IsSequence())
            {
                sc.Curve.Clear();
                sc.Curve.Reserve(knotsNode.size());
                for (const YAML::Node& kn : knotsNode)
                {
                    SplineKnot k;
                    if (kn["Pos"])   k.Position = kn["Pos"].as<glm::dvec3>();
                    if (kn["In"])    k.TangentIn = kn["In"].as<glm::vec3>();
                    if (kn["Out"])   k.TangentOut = kn["Out"].as<glm::vec3>();
                    if (kn["Scale"]) k.Scale = kn["Scale"].as<glm::vec2>();
                    if (kn["Roll"])  k.Roll = kn["Roll"].as<float>();
                    if (kn["Mode"])  k.Mode = static_cast<SplineKnotMode>(kn["Mode"].as<int>());
                    if (kn["Flags"]) k.UserFlags = kn["Flags"].as<uint32_t>();
                    sc.Curve.AddKnot(k);
                }
            }
        }
        DeserializeReflectedComponent<SplineGraphComponent>(entity, deserializedEntity);
        if (deserializedEntity.HasComponent<SplineGraphComponent>())
        {
            auto& sg = deserializedEntity.GetComponent<SplineGraphComponent>();
            sg.SyncGraphSettings();
            if (const YAML::Node binNode = entity["SplineGraphBinary"]; binNode)
            {
                std::vector<uint8_t> decoded;
                if (DecodeBase64Bytes(binNode.as<std::string>(), decoded) && !decoded.empty())
                {
                    if (!sg.Graph->DeserializeBinary(decoded.data(), decoded.size()))
                        NOX_CORE_ERROR("SplineGraphComponent: failed to deserialize SplineGraphBinary");
                }
            }
        }
        DeserializeReflectedComponent<SplineEdgeRefComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<SplineFollowerComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<SplineMeshComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<SplineInstancerComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<SplineCollider2DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<NavBoundsComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<NavModifierComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<NavLinkComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<NavObstacleComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<NavAgentComponent>(entity, deserializedEntity);
        DeserializeComponents2D(entity, deserializedEntity);

        if (auto vfxNode = entity["VfxComponent"])
        {
            auto& vfx = deserializedEntity.AddComponent<VfxComponent>();
            auto read = [&](const char* key, auto& val) { if (vfxNode[key]) val = vfxNode[key].as<std::remove_reference_t<decltype(val)>>(); };
            read("Vfx", vfx.Vfx);
            read("Playing", vfx.Playing);
            read("Looping", vfx.Looping);
            read("PlaybackSpeed", vfx.PlaybackSpeed);
            read("Scale", vfx.Scale);
            read("ColorTint", vfx.ColorTint);
        }

        auto animatorComponent = entity["AnimatorComponent"];
        if (animatorComponent)
        {
            auto& ac = deserializedEntity.AddComponent<AnimatorComponent>();
            if (animatorComponent["Animation"])
                ac.Animation = animatorComponent["Animation"].as<AssetHandle>();
            if (animatorComponent["Skeleton"])
                ac.Skeleton = animatorComponent["Skeleton"].as<AssetHandle>();
            if (animatorComponent["Playing"])
                ac.Playing = animatorComponent["Playing"].as<bool>();
            if (animatorComponent["Looping"])
                ac.Animator.SetLooping(animatorComponent["Looping"].as<bool>());
            if (animatorComponent["PlaybackSpeed"])
                ac.Animator.SetPlaybackSpeed(animatorComponent["PlaybackSpeed"].as<float>());
            if (auto nodeEntities = animatorComponent["NodeEntities"])
            {
                for (auto nodeID : nodeEntities)
                    ac.NodeEntities.push_back(nodeID.as<uint64_t>());
            }
            if (animatorComponent["Graph"])
                ac.Graph = animatorComponent["Graph"].as<AssetHandle>();
            if (animatorComponent["RootMotion"])
                ac.RootMotion = animatorComponent["RootMotion"].as<bool>();
            if (animatorComponent["RootBone"])
                ac.RootBone = animatorComponent["RootBone"].as<std::string>();
            if (auto parameters = animatorComponent["GraphParameterOverrides"])
            {
                for (const auto& paramData : parameters)
                {
                    std::string name = paramData["Name"].as<std::string>();
                    NodeGraphValue value;
                    if (paramData["Value"] && NodeGraphSerializer::ReadValue(paramData["Value"], value))
                    {
                        ac.GraphInstance.Overrides[name] = value;
                        ac.GraphInstance.Parameters[name] = value;
                    }
                }
            }
        }

        auto cameraComponent = entity["CameraComponent"];
        if (cameraComponent)
        {
            auto& cc = deserializedEntity.AddComponent<CameraComponent>();

            YAML::Node cameraProps = cameraComponent["Camera"];

            cc.Camera.SetProjectionType((SceneCamera::ProjectionType)cameraProps["ProjectionType"].as<int>());

            cc.Camera.SetPerspectiveVerticalFOV(cameraProps["PerspectiveFOV"].as<float>());
            cc.Camera.SetPerspectiveNearClip(cameraProps["PerspectiveNear"].as<float>());
            cc.Camera.SetPerspectiveFarClip(cameraProps["PerspectiveFar"].as<float>());

            cc.Camera.SetOrthographicSize(cameraProps["OrthographicSize"].as<float>());
            cc.Camera.SetOrthographicNearClip(cameraProps["OrthographicNear"].as<float>());
            cc.Camera.SetOrthographicFarClip(cameraProps["OrthographicFar"].as<float>());

            cc.Primary = cameraComponent["Primary"].as<bool>();
            cc.FixedAspectRatio = cameraComponent["FixedAspectRatio"].as<bool>();
            if (cameraComponent["AutoExposure"])
                cc.AutoExposure = cameraComponent["AutoExposure"].as<bool>();
            if (cameraComponent["ManualEV100"])
                cc.ManualEV100 = cameraComponent["ManualEV100"].as<float>();
            if (cameraComponent["ExposureCompensation"])
                cc.ExposureCompensation = cameraComponent["ExposureCompensation"].as<float>();
            if (cameraComponent["AutoExposureMinEV"])
                cc.AutoExposureMinEV = cameraComponent["AutoExposureMinEV"].as<float>();
            if (cameraComponent["AutoExposureMaxEV"])
                cc.AutoExposureMaxEV = cameraComponent["AutoExposureMaxEV"].as<float>();
            if (cameraComponent["FirstPersonFOV"])
                cc.FirstPersonFOV = cameraComponent["FirstPersonFOV"].as<float>();
            if (cameraComponent["FirstPersonScale"])
                cc.FirstPersonScale = cameraComponent["FirstPersonScale"].as<float>();
        }

        auto scriptComponent = entity["ScriptComponent"];
        if (scriptComponent)
        {
            auto& sc = deserializedEntity.AddComponent<ScriptComponent>();
            for (const auto& classNode : scriptComponent["Classes"])
                sc.ClassNames.push_back(classNode.as<std::string>());

            for (const auto& referenceNode : scriptComponent["EntityReferences"])
            {
                const std::string className = referenceNode["Class"].as<std::string>();
                const std::string fieldName = referenceNode["Field"].as<std::string>();
                auto& reference = sc.EntityReferences[className][fieldName];
                if (referenceNode["ModelInstance"])
                {
                    reference.ModelInstance = referenceNode["ModelInstance"].as<UUID>();
                    reference.ModelNodeIndex = referenceNode["ModelNode"].as<uint32_t>();
                }
                else
                {
                    reference.Entity = referenceNode["Entity"].as<UUID>();
                }
            }

            for (const auto& fieldNode : scriptComponent["FieldOverrides"])
            {
                const std::string className = fieldNode["Class"].as<std::string>();
                const std::string fieldName = fieldNode["Field"].as<std::string>();
                const std::string type = fieldNode["Type"].as<std::string>();
                const YAML::Node value = fieldNode["Value"];
                auto& overrideValue = sc.FieldOverrides[className][fieldName];
                if (type == "Bool") overrideValue = value.as<bool>();
                else if (type == "Int") overrideValue = value.as<int32_t>();
                else if (type == "UInt") overrideValue = value.as<uint32_t>();
                else if (type == "Long" || type == "Enum") overrideValue = value.as<int64_t>();
                else if (type == "ULong") overrideValue = value.as<uint64_t>();
                else if (type == "Float") overrideValue = value.as<float>();
                else if (type == "Double") overrideValue = value.as<double>();
                else if (type == "String") overrideValue = value.as<std::string>();
                else if (type == "Vector3") overrideValue = value.as<glm::vec3>();
            }

            if (auto bindingsNode = scriptComponent["EventBindings"])
            {
                for (const auto& bindingNode : bindingsNode)
                {
                    const std::string className = bindingNode["Class"].as<std::string>();
                    const std::string eventName = bindingNode["Event"].as<std::string>();
                    ScriptComponent::EventBinding binding;
                    binding.TargetEntity = bindingNode["TargetEntity"].as<UUID>();
                    binding.TargetClass = bindingNode["TargetClass"].as<std::string>();
                    binding.TargetMethod = bindingNode["TargetMethod"].as<std::string>();
                    sc.EventBindings[className][eventName].push_back(std::move(binding));
                }
            }
        }

        /*auto scriptComponent = entity["ScriptComponent"];
        if (scriptComponent)
        {
            auto& sc = deserializedEntity.AddComponent<ScriptComponent>();
            sc.ClassName = scriptComponent["ClassName"].as<std::string>();

            auto scriptFields = scriptComponent["ScriptFields"];
            if (scriptFields)
            {
                Ref<ScriptClass> entityClass = ScriptEngine::GetEntityClass(sc.ClassName);
                if (entityClass)
                {
                    const auto& fields = entityClass->GetFields();
                    auto& entityFields = ScriptEngine::GetScriptFieldMap(deserializedEntity);

                    for (auto scriptField : scriptFields)
                    {
                        std::string name = scriptField["Name"].as<std::string>();
                        std::string typeString = scriptField["Type"].as<std::string>();
                        ScriptFieldType type = Utils::ScriptFieldTypeFromString(typeString);

                        ScriptFieldInstance& fieldInstance = entityFields[name];

                        // A field the script no longer has (renamed or removed since the scene was saved): its value is dropped.
                        if (fields.find(name) == fields.end())
                        {
                            NOX_CORE_WARN("SceneSerializer: script field '{}' is no longer on the entity's script, its saved value is dropped", name);
                            continue;
                        }

                        fieldInstance.Field = fields.at(name);

                        switch (type)
                        {
                            READ_SCRIPT_FIELD(Float, float);
                            READ_SCRIPT_FIELD(Double, double);
                            READ_SCRIPT_FIELD(Bool, bool);
                            READ_SCRIPT_FIELD(Char, char);
                            READ_SCRIPT_FIELD(Byte, int8_t);
                            READ_SCRIPT_FIELD(Short, int16_t);
                            READ_SCRIPT_FIELD(Int, int32_t);
                            READ_SCRIPT_FIELD(Long, int64_t);
                            READ_SCRIPT_FIELD(UByte, uint8_t);
                            READ_SCRIPT_FIELD(UShort, uint16_t);
                            READ_SCRIPT_FIELD(UInt, uint32_t);
                            READ_SCRIPT_FIELD(ULong, uint64_t);
                            READ_SCRIPT_FIELD(Vector2, glm::vec2);
                            READ_SCRIPT_FIELD(Vector3, glm::vec3);
                            READ_SCRIPT_FIELD(Vector4, glm::vec4);
                            READ_SCRIPT_FIELD(Entity, UUID);
                        }
                    }
                }
            }

        }
        */

        DeserializeReflectedComponent<SpriteRendererComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<CircleRendererComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<RigidBody2DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<BoxCollider2DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<CircleCollider2DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<RigidBody3DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<BoxCollider3DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<SphereCollider3DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<CapsuleCollider3DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<CylinderCollider3DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<PlaneCollider3DComponent>(entity, deserializedEntity);

        if (auto node = entity["PhysicsJoint3DComponent"])
        {
            auto& joint = deserializedEntity.AddComponent<PhysicsJoint3DComponent>();
            joint.ConnectedEntity = node["ConnectedEntity"].as<uint64_t>(0);
            joint.EnableCollision = node["EnableCollision"].as<bool>(false);
            if (auto axes = node["Axes"]; axes && axes.IsSequence())
            {
                for (size_t axis = 0; axis < 6 && axis < axes.size(); ++axis)
                {
                    const YAML::Node a = axes[axis];
                    joint.Axes[axis] = static_cast<PhysicsJoint3DComponent::Motion>(a["Motion"].as<int>(0));
                    joint.Min[axis] = a["Min"].as<float>(0.0f);
                    joint.Max[axis] = a["Max"].as<float>(0.0f);
                    if (axis < 3)
                    {
                        joint.LimitStiffness[axis] = a["LimitStiffness"].as<float>(0.0f);
                        joint.LimitDamping[axis] = a["LimitDamping"].as<float>(0.0f);
                    }
                    PhysicsJoint3DComponent::Drive& drive = joint.Drives[axis];
                    drive.Enabled = static_cast<bool>(a["DriveStiffness"]);
                    drive.PositionTarget = a["DrivePosition"].as<float>(0.0f);
                    drive.VelocityTarget = a["DriveVelocity"].as<float>(0.0f);
                    drive.Stiffness = a["DriveStiffness"].as<float>(0.0f);
                    drive.Damping = a["DriveDamping"].as<float>(0.0f);
                    drive.MaxForce = a["DriveMaxForce"].as<float>(0.0f);
                }
            }
        }

        if (auto node = entity["CollisionFilter3DComponent"])
        {
            auto& filter = deserializedEntity.AddComponent<CollisionFilter3DComponent>();
            filter.Systems = node["Systems"].as<std::vector<std::string>>(std::vector<std::string>{});
            filter.CollideWith = node["CollideWith"].as<std::vector<std::string>>(std::vector<std::string>{});
            filter.NotCollideWith = node["NotCollideWith"].as<std::vector<std::string>>(std::vector<std::string>{});
        }

        DeserializeReflectedComponent<MeshCollider3DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<CharacterController3DComponent>(entity, deserializedEntity);
        DeserializeReflectedComponent<BoneSocketComponent>(entity, deserializedEntity);

        if (auto metadata = entity["MetadataComponent"]; metadata && metadata.IsSequence())
        {
            auto& component = deserializedEntity.AddComponent<MetadataComponent>();
            for (const auto& pair : metadata)
            {
                if (pair.IsSequence() && pair.size() == 2)
                    component.Values.emplace_back(pair[0].as<std::string>(), pair[1].as<std::string>());
            }
        }

        DeserializeReflectedComponent<TextComponent>(entity, deserializedEntity);
    }

    bool SceneSerializer::Deserialize(const std::filesystem::path& filepath)
    {
        std::string bytes;
        if (!VFS::ReadText(filepath, bytes)) // a loose file, else a mounted pack's entry
        {
            NOX_CORE_ERROR("Failed to load .nox file `{0}`: could not open it", filepath.string());
            return false;
        }
        // A scene saved in its runtime form (a packaged game's) under the same name reads the same way.
        if (IsRuntimeScene(bytes))
            return DeserializeRuntimeBytes(bytes, filepath.string());

        YAML::Node data;
        try
        {
            data = YAML::Load(bytes);
        }
        catch (YAML::ParserException& e)
        {
            NOX_CORE_ERROR("Failed to load .nox file `{0}`\n       {1}", filepath.string(), e.what());
            return false;
        }

        return ReadScene(data);
    }

    bool SceneSerializer::DeserializeText(const std::string& text)
    {
        YAML::Node data;
        try
        {
            data = YAML::Load(text);
        }
        catch (YAML::ParserException& e)
        {
            NOX_CORE_ERROR("Failed to read scene text\n       {0}", e.what());
            return false;
        }

        return ReadScene(data);
    }

    void SceneSerializer::ReadFolders(Scene& scene, const YAML::Node& data)
    {
        if (const YAML::Node folders = data["Folders"])
        {
            for (const YAML::Node& folder : folders)
                scene.AddFolder(folder.as<std::string>());
        }
        if (const YAML::Node collapsed = data["CollapsedFolders"])
        {
            for (const YAML::Node& folder : collapsed)
                scene.SetFolderCollapsed(folder.as<std::string>(), true);
        }
    }

    bool SceneSerializer::ReadScene(const YAML::Node& data)
    {
        if (!data["Scene"])
            return false;

        std::string sceneName = data["Scene"].as<std::string>();
        NOX_CORE_TRACE("Deserializing scene '{0}'", sceneName);

        ReadFolders(*m_Scene, data);
        ReadWorldPartition(*m_Scene, data);

        auto entities = data["Entities"];
        if (entities)
        {
            for (auto entity : entities)
            {
                uint64_t uuid = entity["Entity"].as<uint64_t>();

                std::string name;
                auto tagComponent = entity["TagComponent"];
                if (tagComponent)
                    name = tagComponent["Tag"].as<std::string>();

                Entity deserializedEntity = m_Scene->CreateEntityWithUUID(uuid, name);

                DeserializeEntityComponents(*m_Scene, entity, deserializedEntity, false);
            }
        }
        ReadSubLevels(*m_Scene, data);

        return true;
    }

    bool SceneSerializer::DeserializeRuntime(const std::filesystem::path& filepath)
    {
        std::string bytes;
        if (!VFS::ReadText(filepath, bytes))
        {
            NOX_CORE_ERROR("Failed to load runtime scene '{}': could not open the file", filepath.string());
            return false;
        }
        return DeserializeRuntimeBytes(bytes, filepath.string());
    }

    bool SceneSerializer::RuntimeSceneText(const std::string& bytes, const std::string& name, std::string& outText)
    {
        constexpr size_t headerSize = sizeof(RuntimeSceneMagic) + sizeof(uint32_t) + sizeof(uint64_t);
        if (!IsRuntimeScene(bytes) || bytes.size() < headerSize)
        {
            NOX_CORE_ERROR("'{}' is not a runtime scene", name);
            return false;
        }
        uint32_t version = 0;
        uint64_t size = 0;
        std::memcpy(&version, bytes.data() + sizeof(RuntimeSceneMagic), sizeof(version));
        std::memcpy(&size, bytes.data() + sizeof(RuntimeSceneMagic) + sizeof(version), sizeof(size));
        if (version != RuntimeSceneVersion)
        {
            NOX_CORE_ERROR("Runtime scene '{}' is version {}, this build reads version {}", name, version, RuntimeSceneVersion);
            return false;
        }
        if (size != bytes.size() - headerSize)
        {
            NOX_CORE_ERROR("Runtime scene '{}' is cut off or padded ({} bytes of scene, {} expected)", name, bytes.size() - headerSize, size);
            return false;
        }
        outText = bytes.substr(headerSize);
        return true;
    }

    bool SceneSerializer::DeserializeRuntimeBytes(const std::string& bytes, const std::string& name)
    {
        std::string text;
        return RuntimeSceneText(bytes, name, text) && DeserializeText(text);
    }

    // --- Cooked world cells (§5.13.4) ---

    namespace
    {
        constexpr char CookedCellMagic[8] = { 'N', 'O', 'X', 'C', 'E', 'L', 'L', 'B' };
        constexpr uint32_t CookedCellVersion = 2; // 2: translations in double precision (large world coordinates)
        constexpr size_t CookedCellHeaderSize = sizeof(CookedCellMagic) + sizeof(uint32_t) + sizeof(uint64_t) + sizeof(uint32_t);

        enum CookedEntityKind : uint8_t { CookedBinary = 0, CookedText = 1 };
        enum CookedComponents : uint8_t
        {
            CookedTag = 1 << 0,
            CookedTransform = 1 << 1,
            CookedRelationship = 1 << 2,
            CookedMesh = 1 << 3,
            CookedMaterial = 1 << 4,
            CookedFolder = 1 << 5,
        };
        // Optional fields inside a component, as the text has them or not.
        enum CookedFields : uint8_t
        {
            CookedChildren = 1 << 0,     // RelationshipComponent: Children
            CookedMeshHandle = 1 << 1,   // MeshComponent: MeshHandle, SubmeshIndex, SubmeshCount
            CookedSubmeshIndex = 1 << 2,
            CookedSubmeshCount = 1 << 3,
            CookedMaterialAssets = 1 << 4, // MaterialComponent: MaterialAssets
            CookedFolderPath = 1 << 5,     // FolderComponent: Path
        };

        struct ByteWriter
        {
            std::string Bytes;
            template <typename T> void Put(const T& value) { Bytes.append(reinterpret_cast<const char*>(&value), sizeof(T)); }
            void PutString(const std::string& text)
            {
                Put(static_cast<uint32_t>(text.size()));
                Bytes.append(text);
            }
        };

        struct ByteReader
        {
            const std::string& Bytes;
            size_t Offset = 0;
            bool Failed = false;
            template <typename T> T Get()
            {
                T value{};
                if (Offset + sizeof(T) > Bytes.size())
                {
                    Failed = true;
                    return value;
                }
                std::memcpy(&value, Bytes.data() + Offset, sizeof(T));
                Offset += sizeof(T);
                return value;
            }
            std::string GetString()
            {
                const uint32_t size = Get<uint32_t>();
                if (Failed || Offset + size > Bytes.size())
                {
                    Failed = true;
                    return {};
                }
                std::string text(Bytes.data() + Offset, size);
                Offset += size;
                return text;
            }
        };

        // Whether a map's keys are all among `allowed`.
        bool OnlyKeys(const YAML::Node& map, std::initializer_list<const char*> allowed)
        {
            if (!map.IsMap())
                return false;
            for (const auto& entry : map)
            {
                const std::string key = entry.first.as<std::string>();
                if (std::none_of(allowed.begin(), allowed.end(), [&](const char* name) { return key == name; }))
                    return false;
            }
            return true;
        }

        // One entity's text as values, when it has nothing else (any other key: false, it stays text). The fields are those
        // DeserializeEntityComponents reads, with the same optional ones.
        bool EncodeCookedEntity(const YAML::Node& entity, ByteWriter& out)
        {
            if (!OnlyKeys(entity, { "Entity", "TagComponent", "TransformComponent", "RelationshipComponent", "MeshComponent", "MaterialComponent", "FolderComponent" }))
                return false;
            uint8_t components = 0, fields = 0;
            const YAML::Node tag = entity["TagComponent"], transform = entity["TransformComponent"], relationship = entity["RelationshipComponent"];
            const YAML::Node mesh = entity["MeshComponent"], material = entity["MaterialComponent"], folder = entity["FolderComponent"];
            if (tag && !OnlyKeys(tag, { "Tag" }) || transform && !OnlyKeys(transform, { "Translation", "Rotation", "Scale" }) ||
                relationship && !OnlyKeys(relationship, { "Parent", "Children" }) ||
                mesh && !OnlyKeys(mesh, { "MeshHandle", "SubmeshIndex", "SubmeshCount" }) || material && !OnlyKeys(material, { "MaterialAssets" }) ||
                folder && !OnlyKeys(folder, { "Path" }))
                return false;
            if (tag) components |= CookedTag;
            if (transform) components |= CookedTransform;
            if (relationship) components |= CookedRelationship;
            if (mesh) components |= CookedMesh;
            if (material) components |= CookedMaterial;
            if (folder) components |= CookedFolder;
            if (relationship && relationship["Children"]) fields |= CookedChildren;
            if (mesh && mesh["MeshHandle"]) fields |= CookedMeshHandle;
            if (mesh && mesh["SubmeshIndex"]) fields |= CookedSubmeshIndex;
            if (mesh && mesh["SubmeshCount"]) fields |= CookedSubmeshCount;
            if (material && material["MaterialAssets"]) fields |= CookedMaterialAssets;
            if (folder && folder["Path"]) fields |= CookedFolderPath;

            out.Put(entity["Entity"].as<uint64_t>());
            out.Put(components);
            out.Put(fields);
            if (tag)
                out.PutString(tag["Tag"].as<std::string>());
            if (transform)
            {
                out.Put(transform["Translation"].as<glm::dvec3>()); // double: large world coordinates (version 2)
                out.Put(transform["Rotation"].as<glm::vec3>());
                out.Put(transform["Scale"].as<glm::vec3>());
            }
            if (relationship)
            {
                out.Put(relationship["Parent"].as<uint64_t>());
                if (fields & CookedChildren)
                {
                    const YAML::Node children = relationship["Children"];
                    out.Put(static_cast<uint32_t>(children.size()));
                    for (const YAML::Node& child : children)
                        out.Put(child.as<uint64_t>());
                }
            }
            if (fields & CookedMeshHandle) out.Put(mesh["MeshHandle"].as<uint64_t>());
            if (fields & CookedSubmeshIndex) out.Put(mesh["SubmeshIndex"].as<uint32_t>());
            if (fields & CookedSubmeshCount) out.Put(mesh["SubmeshCount"].as<uint32_t>());
            if (fields & CookedMaterialAssets)
            {
                const YAML::Node assets = material["MaterialAssets"];
                out.Put(static_cast<uint32_t>(assets.size()));
                for (const YAML::Node& asset : assets)
                    out.Put(asset.as<uint64_t>());
            }
            if (fields & CookedFolderPath)
                out.PutString(folder["Path"].as<std::string>());
            return true;
        }

        // A binary entity into a scene, as DeserializeEntityComponents makes it from its text. Null when the bytes run out.
        Entity DecodeCookedEntity(ByteReader& in, Scene& scene, UUID& outID, bool& outSkipped)
        {
            outSkipped = false;
            outID = in.Get<uint64_t>();
            const uint8_t components = in.Get<uint8_t>();
            const uint8_t fields = in.Get<uint8_t>();
            std::string name;
            if (components & CookedTag)
                name = in.GetString();
            glm::dvec3 translation{};
            glm::vec3 rotation{}, scale{};
            if (components & CookedTransform)
            {
                translation = in.Get<glm::dvec3>();
                rotation = in.Get<glm::vec3>();
                scale = in.Get<glm::vec3>();
            }
            uint64_t parent = 0;
            std::vector<UUID> children;
            if (components & CookedRelationship)
            {
                parent = in.Get<uint64_t>();
                if (fields & CookedChildren)
                {
                    const uint32_t count = in.Get<uint32_t>();
                    if (!in.Failed && count <= (in.Bytes.size() - in.Offset) / sizeof(uint64_t))
                    {
                        children.reserve(count);
                        for (uint32_t index = 0; index < count; ++index)
                            children.push_back(in.Get<uint64_t>());
                    }
                    else
                        in.Failed = true;
                }
            }
            const uint64_t meshHandle = (fields & CookedMeshHandle) ? in.Get<uint64_t>() : 0;
            const uint32_t submeshIndex = (fields & CookedSubmeshIndex) ? in.Get<uint32_t>() : 0;
            const uint32_t submeshCount = (fields & CookedSubmeshCount) ? in.Get<uint32_t>() : 0;
            std::vector<AssetHandle> materials;
            if (fields & CookedMaterialAssets)
            {
                const uint32_t count = in.Get<uint32_t>();
                if (!in.Failed && count <= (in.Bytes.size() - in.Offset) / sizeof(uint64_t))
                {
                    materials.reserve(count);
                    for (uint32_t index = 0; index < count; ++index)
                        materials.push_back(in.Get<uint64_t>());
                }
                else
                    in.Failed = true;
            }
            const std::string folderPath = (fields & CookedFolderPath) ? in.GetString() : std::string();
            if (in.Failed)
                return {};
            if (scene.GetEntityByUUID(outID))
            {
                outSkipped = true;
                return {};
            }

            Entity entity = scene.CreateEntityWithUUID(outID, name);
            if (components & CookedTransform)
            {
                TransformComponent& transform = entity.GetComponent<TransformComponent>();
                transform.Translation = translation;
                transform.Rotation = rotation;
                transform.Scale = scale;
            }
            if (components & CookedRelationship)
            {
                RelationshipComponent& relationship = entity.AddComponent<RelationshipComponent>();
                relationship.Parent = parent;
                relationship.Children = std::move(children);
            }
            if (components & CookedMesh)
            {
                MeshComponent& mesh = entity.AddComponent<MeshComponent>();
                if (fields & CookedMeshHandle) mesh.Mesh = meshHandle;
                if (fields & CookedSubmeshIndex) mesh.SubmeshIndex = submeshIndex;
                if (fields & CookedSubmeshCount) mesh.SubmeshCount = submeshCount;
            }
            if (fields & CookedFolderPath)
                entity.AddComponent<FolderComponent>(folderPath);
            if (components & CookedMaterial)
            {
                MaterialComponent& material = entity.AddComponent<MaterialComponent>();
                if (fields & CookedMaterialAssets)
                    material.MaterialAssets = std::move(materials);
            }
            return entity;
        }
    }

    std::string SceneSerializer::CookWorldCell(const std::string& cellText, size_t* outBinaryEntities, size_t* outEntities)
    {
        YAML::Node document;
        try
        {
            document = YAML::Load(cellText);
        }
        catch (const YAML::Exception&)
        {
            return {};
        }
        const YAML::Node entities = document["Entities"];
        const uint32_t count = entities && entities.IsSequence() ? static_cast<uint32_t>(entities.size()) : 0;

        ByteWriter out;
        out.Bytes.reserve(cellText.size() / 3);
        out.Bytes.append(CookedCellMagic, sizeof(CookedCellMagic));
        out.Put(CookedCellVersion);
        out.Put(Hash::compute(cellText));
        out.Put(count);

        // The check: each binary entity built from its text and from its values (scenes of their own), written back as text.
        Ref<Scene> fromText = CreateRef<Scene>(), fromValues = CreateRef<Scene>();
        size_t binary = 0;
        for (uint32_t index = 0; index < count; ++index)
        {
            const YAML::Node entity = entities[index];
            ByteWriter values;
            bool same = false;
            try
            {
                if (EncodeCookedEntity(entity, values))
                {
                    std::string name;
                    if (const YAML::Node tag = entity["TagComponent"])
                        name = tag["Tag"].as<std::string>();
                    Entity expected = fromText->CreateEntityWithUUID(entity["Entity"].as<uint64_t>(), name);
                    DeserializeEntityComponents(*fromText, entity, expected, false);
                    ByteReader reader{ values.Bytes };
                    UUID id;
                    bool skipped = false;
                    Entity decoded = DecodeCookedEntity(reader, *fromValues, id, skipped);
                    same = decoded && !reader.Failed && reader.Offset == values.Bytes.size() &&
                           EntityToText(*fromText, expected) == EntityToText(*fromValues, decoded);
                    fromText->DestroyEntity(expected);
                    if (decoded)
                        fromValues->DestroyEntity(decoded);
                }
            }
            catch (const YAML::Exception&)
            {
                same = false;
            }
            if (same)
            {
                out.Put(static_cast<uint8_t>(CookedBinary));
                out.Bytes.append(values.Bytes);
                ++binary;
                continue;
            }
            YAML::Emitter text;
            text << entity;
            out.Put(static_cast<uint8_t>(CookedText));
            out.PutString(std::string(text.c_str(), text.size()));
        }
        if (outBinaryEntities)
            *outBinaryEntities = binary;
        if (outEntities)
            *outEntities = count;
        return std::move(out.Bytes);
    }

    bool SceneSerializer::IsCookedWorldCellFor(const std::string& cooked, uint64_t textHash)
    {
        if (cooked.size() < CookedCellHeaderSize || !std::equal(std::begin(CookedCellMagic), std::end(CookedCellMagic), cooked.begin()))
            return false;
        uint32_t version = 0;
        uint64_t hash = 0;
        std::memcpy(&version, cooked.data() + sizeof(CookedCellMagic), sizeof(version));
        std::memcpy(&hash, cooked.data() + sizeof(CookedCellMagic) + sizeof(version), sizeof(hash));
        return version == CookedCellVersion && hash == textHash;
    }

    bool SceneSerializer::ReadCookedWorldCell(const std::string& cooked, Scene& scene, AssetHandle level, const std::string& name,
                                              std::vector<UUID>& outCreated, std::string& outError, const std::function<bool()>& cancelled)
    {
        ByteReader in{ cooked, sizeof(CookedCellMagic) + sizeof(uint32_t) + sizeof(uint64_t) };
        const uint32_t count = in.Get<uint32_t>();
        if (in.Failed)
        {
            outError = "cut off";
            return false;
        }
        outCreated.reserve(count);
        for (uint32_t index = 0; index < count; ++index)
        {
            if ((index & 63) == 0 && cancelled && cancelled())
            {
                outError = "cancelled";
                return false;
            }
            const uint8_t kind = in.Get<uint8_t>();
            Entity created;
            UUID id = 0;
            if (kind == CookedBinary)
            {
                bool skipped = false;
                created = DecodeCookedEntity(in, scene, id, skipped);
                if (skipped)
                {
                    NOX_CORE_WARN("World cell `{}`: entity {} is in the scene already, kept as it is", name, static_cast<uint64_t>(id));
                    continue;
                }
            }
            else if (kind == CookedText)
            {
                const std::string text = in.GetString();
                if (in.Failed)
                    break;
                try
                {
                    const YAML::Node entity = YAML::Load(text);
                    id = entity["Entity"].as<uint64_t>();
                    if (scene.GetEntityByUUID(id))
                    {
                        NOX_CORE_WARN("World cell `{}`: entity {} is in the scene already, kept as it is", name, static_cast<uint64_t>(id));
                        continue;
                    }
                    std::string tag;
                    if (const YAML::Node tagNode = entity["TagComponent"])
                        tag = tagNode["Tag"].as<std::string>();
                    created = scene.CreateEntityWithUUID(id, tag);
                    DeserializeEntityComponents(scene, entity, created, false);
                }
                catch (const YAML::Exception& exception)
                {
                    outError = exception.what();
                    return false;
                }
            }
            else
                in.Failed = true;
            if (in.Failed || !created)
            {
                outError = "damaged (entity " + std::to_string(index) + ")";
                return false;
            }
            if (level != 0)
            {
                created.AddComponent<LevelComponent>().Level = level;
                outCreated.push_back(id);
            }
        }
        if (in.Failed)
        {
            outError = "cut off";
            return false;
        }
        return true;
    }
}
