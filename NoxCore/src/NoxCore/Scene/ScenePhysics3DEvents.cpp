#include "Scene.h"

#include "Components.h"
#include "Entity.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Physics/Physics3DScene.h"
#include "NoxCore/Scripting/ScriptEngine.h"

#include <algorithm>

namespace Nox
{
    // OnTriggerEnter / Exit and OnCollisionEnter / Exit (C#), after the frame's physics steps and before the scripts' OnUpdate.
    void Scene::DispatchPhysics3DEvents(uint32_t ticks)
    {
        m_FrameContacts3D.clear();
        if (!m_Physics3DScene)
            return;
        m_Physics3DScene->TakeContacts(m_FrameContacts3D); // (PlayEventSounds takes them from here)
        std::vector<std::pair<UUID, UUID>> ended;
        m_Physics3DScene->TakeContactEnds(ended);

        // A callback may destroy either entity: by their IDs, looked up again before each call. `other` may be gone (it was destroyed
        // while it touched, or inside): the exit is still sent.
        auto send = [this](UUID id, PhysicsScriptEvent event, UUID other, const glm::dvec3& point = glm::dvec3(0.0),
                           const glm::vec3& normal = glm::vec3(0.0f), float speed = 0.0f)
        {
            const Entity entity = GetEntityByUUID(id);
            if (entity && m_Registry.all_of<ScriptComponent>(entity))
                ScriptEngine::OnPhysicsEvent(entity, event, other, point, normal, speed);
        };

        struct Begin
        {
            UUID A, B;
            glm::dvec3 Position;
            glm::vec3 Normal;
            float Speed;
        };
        std::vector<Begin> begun;
        for (const PhysicsContact3D& contact : m_FrameContacts3D)
            if (contact.Began && contact.A && contact.B && m_Registry.valid(contact.A) && m_Registry.valid(contact.B))
                begun.push_back({ Entity(contact.A).GetUUID(), Entity(contact.B).GetUUID(), contact.Position, contact.Normal,
                                  WorldUnits::FromMeters(contact.ApproachSpeed) });
        for (const Begin& contact : begun)
        {
            send(contact.A, PhysicsScriptEvent::CollisionEnter, contact.B, contact.Position, -contact.Normal, contact.Speed);
            send(contact.B, PhysicsScriptEvent::CollisionEnter, contact.A, contact.Position, contact.Normal, contact.Speed);
        }
        for (const auto& [first, second] : ended)
        {
            send(first, PhysicsScriptEvent::CollisionExit, second);
            send(second, PhysicsScriptEvent::CollisionExit, first);
        }

        // Triggers: what is inside now against what was after the last step. (Queried rather than taken from the solver's contacts: a
        // character is no body, and a body asleep inside a trigger is still inside.)
        if (ticks == 0)
            return;
        std::vector<std::pair<Entity, Entity>> overlaps;
        m_Physics3DScene->GetTriggerOverlaps(overlaps);
        std::map<uint64_t, std::vector<uint64_t>> inside;
        for (auto& [trigger, entity] : overlaps)
            if (m_Registry.valid(trigger) && m_Registry.valid(entity))
                inside[trigger.GetUUID()].push_back(entity.GetUUID());
        for (auto& [trigger, entities] : inside)
            std::ranges::sort(entities);
        const std::map<uint64_t, std::vector<uint64_t>> before = std::move(m_InsideTriggers3D);
        m_InsideTriggers3D = inside; // (before the callbacks: they may end Play)

        static const std::vector<uint64_t> nothing;
        auto difference = [&](const auto& from, const auto& without, PhysicsScriptEvent event)
        {
            for (const auto& [trigger, entities] : from)
            {
                const auto other = without.find(trigger);
                const std::vector<uint64_t>& known = other != without.end() ? other->second : nothing;
                for (uint64_t entity : entities)
                {
                    if (std::ranges::binary_search(known, entity))
                        continue;
                    send(UUID(trigger), event, UUID(entity));
                    send(UUID(entity), event, UUID(trigger));
                }
            }
        };
        difference(before, inside, PhysicsScriptEvent::TriggerExit);
        difference(inside, before, PhysicsScriptEvent::TriggerEnter);
    }
}
