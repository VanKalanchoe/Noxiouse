#pragma once

#include <algorithm>
#include <cmath>

#include "NoxCore/Core/Input.h"
#include "Panels/AssetPreviewRenderer.h"
#include "Panels/PreviewScene.h"
#include <NoxUI/Widgets/UIImage.h>

namespace Nox
{
    // A live preview's picture (AssetPreviewRenderer::GetLivePreview) that turns its camera: the Material window's and the material
    // graph window's. Left drag turns the shape, L + left drag turns the preview's own lights (UE's Material Editor), the wheel zooms.
    // The window sets TextureId each frame.
    class LivePreviewImage final : public NoxUI::UIImage
    {
    public:
        explicit LivePreviewImage(LivePreviewOptions* view)
            : NoxUI::UIImage(~0u, { 64.0f, 64.0f }), m_View(view)
        {
            HitTestMode = NoxUI::UIHitTestMode::Self;
            Stretch = NoxUI::UIImageStretch::Fill;
            Tooltip = "Drag to turn, L + drag to turn the light, mouse wheel to zoom";
        }

        bool OnPointerDown(const NoxUI::UIPointerEvent& e) override
        {
            if (e.Button != 1)
                return false;
            m_Dragging = true;
            m_Last = e.Position;
            return true;
        }
        bool OnPointerMove(const NoxUI::UIPointerEvent& e) override
        {
            if (!m_Dragging)
                return false;
            const float dx = (e.Position.x - m_Last.x) * 0.4f;
            const float dy = (e.Position.y - m_Last.y) * 0.4f;
            m_Last = e.Position;
            // L held: the preview's own lights turn instead (UE's Material Editor: "Hold down L and drag"), right / down
            // taking the key light right / down.
            if (Input::IsKeyDown(Key::L) && !m_View->Lighting.SceneLights && m_View->Scene)
            {
                // In the preview scene: its directional light, fixed in the world (the Preview Scene Settings profile's).
                TurnPreviewSceneLight(dx, -dy);
                return true;
            }
            if (Input::IsKeyDown(Key::L) && !m_View->Lighting.SceneLights)
            {
                m_View->Lighting.LightYaw = std::fmod(m_View->Lighting.LightYaw + dx, 360.0f);
                m_View->Lighting.LightPitch = std::clamp(m_View->Lighting.LightPitch + dy, -89.0f, 89.0f);
                return true;
            }
            // (0.4 degree per pixel; the camera never goes over the top). Dragging right turns the shape to the right, its front
            // following the mouse -- the camera goes the other way round (the user's test: the other way felt reversed).
            m_View->Yaw += dx;
            m_View->Pitch = std::clamp(m_View->Pitch + dy, -85.0f, 85.0f);
            return true;
        }
        bool OnPointerUp(const NoxUI::UIPointerEvent& e) override
        {
            if (e.Button == 1)
                m_Dragging = false;
            return true;
        }
        bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override
        {
            if (e.ScrollDelta.y == 0.0f)
                return false;
            m_View->Zoom = std::clamp(m_View->Zoom * (e.ScrollDelta.y > 0.0f ? 0.9f : 1.0f / 0.9f), 0.35f, 4.0f);
            return true;
        }

    protected:
        NoxUI::UIVec2 ComputeDesiredSize() override { return { 0.0f, 0.0f }; } // (it fills what the layout gives it)

    private:
        LivePreviewOptions* m_View = nullptr;
        bool m_Dragging = false;
        NoxUI::UIVec2 m_Last{ 0.0f, 0.0f };
    };
}
