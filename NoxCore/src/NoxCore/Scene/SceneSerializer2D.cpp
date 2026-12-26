#include "SceneSerializer2D.h"

#include "Components.h"
#include "Entity.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Reflection/ReflectionYaml.h"
#include "NoxCore/Tilemap/TilemapData.h"

#include <yaml-cpp/yaml.h>

namespace Nox
{
    namespace
    {
        void EmitPoints(YAML::Emitter& out, const char* key, const std::vector<glm::vec2>& points)
        {
            if (points.empty())
                return;
            out << YAML::Key << key << YAML::Value << YAML::Flow << YAML::BeginSeq;
            for (const glm::vec2& point : points)
                out << point.x << point.y;
            out << YAML::EndSeq;
        }

        void ReadPoints(const YAML::Node& node, std::vector<glm::vec2>& points)
        {
            points.clear();
            if (!node || !node.IsSequence())
                return;
            for (size_t i = 0; i + 1 < node.size(); i += 2)
                points.emplace_back(node[i].as<float>(0.0f), node[i + 1].as<float>(0.0f));
        }

        template <typename... T>
        void SerializeAll(ComponentGroup<T...>, YAML::Emitter& out, Entity entity)
        {
            EnsureCoreComponentReflectionRegistered();
            const auto write = [&](const TypeDesc* desc) { if (desc) ReflectionYaml::SerializeComponent(out, entity, *desc); };
            (write(TypeRegistry::Get().Find<T>()), ...);
        }

        template <typename... T>
        void DeserializeAll(ComponentGroup<T...>, const YAML::Node& node, Entity entity)
        {
            EnsureCoreComponentReflectionRegistered();
            const auto read = [&](const TypeDesc* desc) { if (desc) ReflectionYaml::DeserializeComponent(node, entity, *desc); };
            (read(TypeRegistry::Get().Find<T>()), ...);
        }
    }

    void SerializeComponents2D(YAML::Emitter& out, Entity entity)
    {
        SerializeAll(ComponentGroup<NOX_COMPONENTS_2D>{}, out, entity);
        if (entity.HasComponent<LineRenderer2DComponent>())
            EmitPoints(out, "LineRenderer2DPoints", entity.GetComponent<LineRenderer2DComponent>().Points);
        if (entity.HasComponent<PolygonCollider2DComponent>())
            EmitPoints(out, "PolygonCollider2DPoints", entity.GetComponent<PolygonCollider2DComponent>().Points);
        if (entity.HasComponent<LightOccluder2DComponent>())
            EmitPoints(out, "LightOccluder2DPoints", entity.GetComponent<LightOccluder2DComponent>().Points);
        if (entity.HasComponent<TilemapComponent>())
        {
            const auto& tilemap = entity.GetComponent<TilemapComponent>();
            if (tilemap.Data && !tilemap.Data->Empty())
                out << YAML::Key << "TilemapCells" << YAML::Value << tilemap.Data->Encode();
            // Cells this build could not read go back as they were, beside whatever was painted since.
            if (tilemap.Data && tilemap.Data->HasUnreadText())
                out << YAML::Key << (tilemap.Data->Empty() ? "TilemapCells" : "TilemapCellsUnread") << YAML::Value << tilemap.Data->GetUnreadText();
        }
    }

    void DeserializeComponents2D(const YAML::Node& node, Entity entity)
    {
        DeserializeAll(ComponentGroup<NOX_COMPONENTS_2D>{}, node, entity);
        if (entity.HasComponent<LineRenderer2DComponent>())
            ReadPoints(node["LineRenderer2DPoints"], entity.GetComponent<LineRenderer2DComponent>().Points);
        if (entity.HasComponent<PolygonCollider2DComponent>())
            ReadPoints(node["PolygonCollider2DPoints"], entity.GetComponent<PolygonCollider2DComponent>().Points);
        if (entity.HasComponent<LightOccluder2DComponent>())
            ReadPoints(node["LightOccluder2DPoints"], entity.GetComponent<LightOccluder2DComponent>().Points);
        if (entity.HasComponent<TilemapComponent>())
        {
            auto& tilemap = entity.GetComponent<TilemapComponent>();
            tilemap.Data = std::make_shared<TilemapData>();
            if (const YAML::Node cells = node["TilemapCells"]; cells && cells.IsScalar())
            {
                if (!tilemap.Data->Decode(cells.as<std::string>()))
                    NOX_CORE_ERROR("Tilemap '{}': its cells in the scene file could not be read (made by a newer version, or damaged). They are "
                                   "kept in the file as they are.", entity.GetName());
            }
            if (const YAML::Node unread = node["TilemapCellsUnread"]; unread && unread.IsScalar() && !tilemap.Data->HasUnreadText())
                tilemap.Data->SetUnreadText(unread.as<std::string>());
        }
    }
}
