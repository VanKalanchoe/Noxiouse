// The scene's side of the 2D physics (Physics/Physics2DWorld.h): when it starts, steps and stops, and its events to the scripts.
#include "Scene.h"

#include "Components.h"
#include "Entity.h"
#include "NoxCore/Physics/Physics2DWorld.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Scripting/ScriptEngine.h"

namespace Nox
{
    void Scene::OnPhysics2DStart()
    {
        m_Physics2D = std::make_unique<Physics2DWorld>(*this, m_Registry);
        UpdateTilemapColliders();
    }

    void Scene::OnPhysics2DStop() { m_Physics2D.reset(); }

    void Scene::OnPhysics2DComponentChanged(entt::registry&, entt::entity entity)
    {
        if (m_Physics2D)
            m_Physics2D->MarkChanged(entity);
    }

    // Main thread, before the update systems: the frame's last tick after the scripts' OnUpdate (the ones before it ran between the
    // OnFixedUpdates), then the transforms between the last two ticks.
    void Scene::UpdatePhysics2D()
    {
        if (!m_Physics2D)
            return;
        NOX_PROFILE_SCOPE("Physics 2D");
        UpdateTilemapColliders();
        m_Physics2D->FinishFrame(m_PendingTicks, static_cast<float>(m_SimScheduler.GetAccumulator() / m_SimScheduler.GetFixedDelta()));
    }

    void Scene::DispatchPhysics2DEvents()
    {
        if (!m_Physics2D)
            return;
        // (a handler may make, switch off or destroy anything: the list is the frame's own, and every target is looked at again)
        for (const Physics2DEvent& event : m_Physics2D->TakeEvents())
        {
            if (!m_Registry.valid(event.Target) || !m_Registry.all_of<ScriptComponent>(event.Target) || !IsActiveInHierarchy(event.Target))
                continue;
            ScriptEngine::OnPhysicsEvent(Entity(event.Target, this), event.Type, event.Other, glm::dvec3(event.Point, 0.0), glm::vec3(event.Normal, 0.0f), event.ImpactSpeed);
        }
    }
}
