#pragma once
#include "NoxCore/Renderer/Camera.h"
#include "NoxCore/Core/WorldUnits.h"

namespace Nox
{
    class SceneCamera : public Camera
    {
    public:
        enum class ProjectionType { Perspective = 0, Orthographic = 1 };
        
        SceneCamera();
        virtual ~SceneCamera() = default;
        
        void SetOrthographic(float size, float nearClip, float farClip);
        void SetPerspective(float verticalFOV, float nearClip, float farClip);

        void SetViewportSize(uint32_t width, uint32_t height);

        float GetPerspectiveVerticalFOV() const { return m_PerspectiveFOV; }
        void SetPerspectiveVerticalFOV(float verticalFov) { m_PerspectiveFOV = verticalFov; RecalculateProjection(); }
        float GetPerspectiveNearClip() const { return m_PerspectiveNear; }
        float GetPerspectiveFarClip() const { return m_PerspectiveFar; }
        void SetPerspectiveNearClip(float nearClip) { m_PerspectiveNear = nearClip; RecalculateProjection(); }
        void SetPerspectiveFarClip(float farClip) { m_PerspectiveFar = farClip; RecalculateProjection(); }

        float GetOrthographicSize() const { return m_OrthographicSize; }
        void SetOrthographicSize(float size) { m_OrthographicSize = size; RecalculateProjection(); }
        float GetOrthographicNearClip() const { return m_OrthographicNear; }
        float GetOrthographicFarClip() const { return m_OrthographicFar; }
        void SetOrthographicNearClip(float nearClip) { m_OrthographicNear = nearClip; RecalculateProjection(); }
        void SetOrthographicFarClip(float farClip) { m_OrthographicFar = farClip; RecalculateProjection(); }

        ProjectionType GetProjectionType() const { return m_ProjectionType; }
        void SetProjectionType(ProjectionType type) { m_ProjectionType = type; RecalculateProjection(); }
        
    private:
        void RecalculateProjection();

    private:
        // A new camera is a 3D one (as in Unreal and Godot): perspective, 60 degrees vertical -- Unreal's 90 degrees horizontal at 16:9.
        // Scenes store both, so cameras saved before keep theirs.
        ProjectionType m_ProjectionType = ProjectionType::Perspective;
        
        float m_PerspectiveFOV = glm::radians(60.0f);
        // Real 3D lengths (U6): go through WorldUnits so a gameplay camera's clip planes stay the same real distance whatever the
        // project's world unit is. The orthographic values below are 2D/sprite-camera conventions, not physical lengths -- untouched.
        float m_PerspectiveNear = WorldUnits::FromMeters(0.1f), m_PerspectiveFar = WorldUnits::FromMeters(1000.0f);
        
        float m_OrthographicSize = 10.0f;
        float m_OrthographicNear = -1.0f, m_OrthographicFar = 1.0f;
        
        float m_AspectRatio = 0.0f;
    };
}
