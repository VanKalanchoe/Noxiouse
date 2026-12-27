#include "EditorViewport.h"
#include <NoxUI/Rendering/UIFont.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "NoxCore/Core/Input.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Renderer/Font.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/EntityBounds.h"
#include "NoxCore/Scene/Scene.h"
#include "VoxelBrushTool.h"
#include "SplineEditTool.h"
#include "Editor2D.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Rendering/UISvgIcons.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UIPopup.h>
#include <NoxUI/Widgets/UISegmentedControl.h>
#include <NoxUI/Widgets/UISlider.h>
#include <NoxUI/Widgets/UIToggleSwitch.h>
#include "EditorSelection.h"
#include "Panels/RendererSettingsPanel.h"

namespace Nox
{
    namespace
    {
        constexpr const char* kViewModeNames[] = { "Perspective", "Top", "Bottom", "Front", "Back", "Left", "Right" };
        constexpr const char* kFigureNames[] = { "No Figure", "Figure at Origin", "Figure at Cursor" };
        constexpr const char* kPivotModeNames[] = { "Center (Bounds)", "Pivot (Origin)" };
        constexpr float kRotateRingRadiusFactor = 0.88f;

        void DrawLine(NoxUI::UIDrawList& drawList, const glm::vec2& a, const glm::vec2& b, float thickness, const glm::vec4& color)
        {
            drawList.AddBezier(a, glm::mix(a, b, 1.0f / 3.0f), glm::mix(a, b, 2.0f / 3.0f), b, thickness, color);
        }

        void DrawCircleFill(NoxUI::UIDrawList& drawList, const glm::vec2& center, float radius, const glm::vec4& color)
        {
            drawList.AddRoundedRect(center - glm::vec2(radius), center + glm::vec2(radius), color, glm::vec4(radius));
        }

        void DrawCircleRing(NoxUI::UIDrawList& drawList, const glm::vec2& center, float radius, float thickness, const glm::vec4& color)
        {
            drawList.AddRoundedRect(
                center - glm::vec2(radius),
                center + glm::vec2(radius),
                { 0.0f, 0.0f, 0.0f, 0.0f },
                glm::vec4(radius),
                thickness,
                color
            );
        }

        void DrawArcApprox(NoxUI::UIDrawList& drawList, const glm::vec2& center, float radius,
                           float startRad, float endRad, int segments, float thickness, const glm::vec4& color)
        {
            glm::vec2 prev = center + glm::vec2(std::cos(startRad), std::sin(startRad)) * radius;
            for (int i = 1; i <= segments; ++i)
            {
                const float t = static_cast<float>(i) / static_cast<float>(segments);
                const float a = glm::mix(startRad, endRad, t);
                const glm::vec2 cur = center + glm::vec2(std::cos(a), std::sin(a)) * radius;
                DrawLine(drawList, prev, cur, thickness, color);
                prev = cur;
            }
        }

        void DrawVectorIcon(NoxUI::UIDrawList& drawList, EditorIconKind kind, const glm::vec2& c, const glm::vec4& col, float scale = 1.0f)
        {
            switch (kind)
            {
            case EditorIconKind::SelectArrow:
            {
                const glm::vec2 tip = c + glm::vec2(-4.0f, -6.5f);
                const glm::vec2 btm = c + glm::vec2(-4.0f, 5.0f);
                const glm::vec2 notch = c + glm::vec2(-0.8f, 2.2f);
                const glm::vec2 tailEnd = c + glm::vec2(2.2f, 6.2f);
                const glm::vec2 wing = c + glm::vec2(4.8f, 0.8f);
                DrawLine(drawList, tip, btm, 1.7f, col);
                DrawLine(drawList, tip, wing, 1.7f, col);
                DrawLine(drawList, wing, notch, 1.5f, col);
                DrawLine(drawList, notch, btm, 1.5f, col);
                DrawLine(drawList, notch + glm::vec2(0.5f, 0.0f), tailEnd, 1.8f, col);
                break;
            }
            case EditorIconKind::MoveArrows:
            {
                DrawLine(drawList, c - glm::vec2(6.5f, 0.0f), c + glm::vec2(6.5f, 0.0f), 1.6f, col);
                DrawLine(drawList, c - glm::vec2(0.0f, 6.5f), c + glm::vec2(0.0f, 6.5f), 1.6f, col);
                DrawLine(drawList, c + glm::vec2(0.0f, -7.0f), c + glm::vec2(-2.4f, -4.4f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(0.0f, -7.0f), c + glm::vec2(2.4f, -4.4f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(0.0f, 7.0f), c + glm::vec2(-2.4f, 4.4f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(0.0f, 7.0f), c + glm::vec2(2.4f, 4.4f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(-7.0f, 0.0f), c + glm::vec2(-4.4f, -2.4f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(-7.0f, 0.0f), c + glm::vec2(-4.4f, 2.4f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(7.0f, 0.0f), c + glm::vec2(4.4f, -2.4f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(7.0f, 0.0f), c + glm::vec2(4.4f, 2.4f), 1.5f, col);
                break;
            }
            case EditorIconKind::RotateRing:
            {
                DrawArcApprox(drawList, c, 5.5f, -0.4f, 4.35f, 16, 1.7f, col);
                const glm::vec2 head = c + glm::vec2(std::cos(-0.4f), std::sin(-0.4f)) * 5.5f;
                DrawLine(drawList, head, head + glm::vec2(-3.2f, 0.2f), 1.5f, col);
                DrawLine(drawList, head, head + glm::vec2(0.2f, -3.2f), 1.5f, col);
                DrawCircleFill(drawList, c, 1.4f, col);
                break;
            }
            case EditorIconKind::ScaleBox:
            {
                drawList.AddRoundedRect(c - glm::vec2(5.5f), c + glm::vec2(5.5f), { 0, 0, 0, 0 }, glm::vec4(1.5f), 1.4f, col);
                DrawLine(drawList, c - glm::vec2(2.5f, -2.5f), c + glm::vec2(3.0f, -3.0f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(3.2f, -3.2f), c + glm::vec2(0.2f, -3.2f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(3.2f, -3.2f), c + glm::vec2(3.2f, -0.2f), 1.5f, col);
                break;
            }
            case EditorIconKind::SnapMagnet:
            {
                DrawArcApprox(drawList, c + glm::vec2(0.0f, -1.0f), 4.5f, 0.0f, glm::pi<float>(), 12, 1.8f, col);
                DrawLine(drawList, c + glm::vec2(-4.5f, -1.0f), c + glm::vec2(-4.5f, -5.8f), 1.8f, col);
                DrawLine(drawList, c + glm::vec2(4.5f, -1.0f), c + glm::vec2(4.5f, -5.8f), 1.8f, col);
                DrawLine(drawList, c + glm::vec2(-5.4f, -3.5f), c + glm::vec2(-3.6f, -3.5f), 1.4f, col);
                DrawLine(drawList, c + glm::vec2(3.6f, -3.5f), c + glm::vec2(5.4f, -3.5f), 1.4f, col);
                break;
            }
            case EditorIconKind::ToFloor:
            {
                DrawLine(drawList, c + glm::vec2(0.0f, -6.2f), c + glm::vec2(0.0f, 2.5f), 1.7f, col);
                DrawLine(drawList, c + glm::vec2(0.0f, 2.5f), c + glm::vec2(-3.0f, -0.8f), 1.6f, col);
                DrawLine(drawList, c + glm::vec2(0.0f, 2.5f), c + glm::vec2(3.0f, -0.8f), 1.6f, col);
                DrawLine(drawList, c + glm::vec2(-6.0f, 5.5f), c + glm::vec2(6.0f, 5.5f), 1.8f, col);
                break;
            }
            case EditorIconKind::ToGrid:
            {
                DrawLine(drawList, c + glm::vec2(-5.5f, -2.5f), c + glm::vec2(5.5f, -2.5f), 1.1f, { col.r, col.g, col.b, col.a * 0.55f });
                DrawLine(drawList, c + glm::vec2(-5.5f, 2.5f), c + glm::vec2(5.5f, 2.5f), 1.1f, { col.r, col.g, col.b, col.a * 0.55f });
                DrawLine(drawList, c + glm::vec2(-2.5f, -5.5f), c + glm::vec2(-2.5f, 5.5f), 1.1f, { col.r, col.g, col.b, col.a * 0.55f });
                DrawLine(drawList, c + glm::vec2(2.5f, -5.5f), c + glm::vec2(2.5f, 5.5f), 1.1f, { col.r, col.g, col.b, col.a * 0.55f });
                drawList.AddRoundedRect(c - glm::vec2(2.2f), c + glm::vec2(2.2f), col, glm::vec4(1.0f));
                break;
            }
            case EditorIconKind::MeasureRuler:
            {
                const glm::vec2 a = c + glm::vec2(-5.5f, 5.0f);
                const glm::vec2 b = c + glm::vec2(5.5f, -5.0f);
                DrawLine(drawList, a, b, 1.8f, col);
                DrawLine(drawList, a + glm::vec2(-1.5f, -2.0f), a + glm::vec2(2.0f, 1.5f), 1.5f, col);
                DrawLine(drawList, b + glm::vec2(-2.0f, -1.5f), b + glm::vec2(1.5f, 2.0f), 1.5f, col);
                DrawLine(drawList, c + glm::vec2(-1.4f, -1.4f), c + glm::vec2(1.4f, 1.4f), 1.4f, col);
                break;
            }
            case EditorIconKind::GridMesh:
            {
                DrawLine(drawList, c + glm::vec2(-6.0f, -2.0f), c + glm::vec2(6.0f, -2.0f), 1.2f, col);
                DrawLine(drawList, c + glm::vec2(-6.0f, 2.0f), c + glm::vec2(6.0f, 2.0f), 1.2f, col);
                DrawLine(drawList, c + glm::vec2(-2.0f, -6.0f), c + glm::vec2(-2.0f, 6.0f), 1.2f, col);
                DrawLine(drawList, c + glm::vec2(2.0f, -6.0f), c + glm::vec2(2.0f, 6.0f), 1.2f, col);
                drawList.AddRoundedRect(c - glm::vec2(6.0f), c + glm::vec2(6.0f), { 0, 0, 0, 0 }, glm::vec4(1.5f), 1.2f, col);
                break;
            }
            case EditorIconKind::WireframeMesh:
            {
                const glm::vec2 top = c + glm::vec2(0.0f, -6.2f);
                const glm::vec2 bl = c + glm::vec2(-6.0f, 4.8f);
                const glm::vec2 br = c + glm::vec2(6.0f, 4.8f);
                const glm::vec2 mid = c + glm::vec2(0.0f, 0.2f);
                DrawLine(drawList, top, bl, 1.4f, col);
                DrawLine(drawList, bl, br, 1.4f, col);
                DrawLine(drawList, br, top, 1.4f, col);
                DrawLine(drawList, top, mid, 1.2f, col);
                DrawLine(drawList, bl, mid, 1.2f, col);
                DrawLine(drawList, br, mid, 1.2f, col);
                break;
            }
            case EditorIconKind::Cogwheel:
            {
                DrawCircleRing(drawList, c, 3.8f * scale, 1.7f * scale, col);
                for (int i = 0; i < 8; ++i)
                {
                    const float a = glm::two_pi<float>() * static_cast<float>(i) / 8.0f;
                    const glm::vec2 dir(std::cos(a), std::sin(a));
                    DrawLine(drawList, c + dir * (4.2f * scale), c + dir * (6.4f * scale), 2.1f * scale, col);
                }
                break;
            }
            }
        }

        float DistPointToSegmentSq(const glm::vec2& p, const glm::vec2& a, const glm::vec2& b, float* outT = nullptr)
        {
            const glm::vec2 ab = b - a;
            const float lenSq = glm::dot(ab, ab);
            if (lenSq <= 1e-6f)
            {
                if (outT)
                    *outT = 0.0f;
                return glm::dot(p - a, p - a);
            }
            const float t = std::clamp(glm::dot(p - a, ab) / lenSq, 0.0f, 1.0f);
            if (outT)
                *outT = t;
            const glm::vec2 proj = a + ab * t;
            return glm::dot(p - proj, p - proj);
        }

        float ClosestRayAxisParameter(const glm::vec3& rayOrig, const glm::vec3& rayDir,
                                      const glm::vec3& axisOrig, const glm::vec3& axisDir)
        {
            const glm::vec3 w0 = axisOrig - rayOrig;
            const float a = glm::dot(axisDir, axisDir);
            const float b = glm::dot(axisDir, rayDir);
            const float c = glm::dot(rayDir, rayDir);
            const float d = glm::dot(axisDir, w0);
            const float e = glm::dot(rayDir, w0);
            const float denom = a * c - b * b;
            if (std::abs(denom) < 1e-6f)
                return 0.0f;
            return (b * e - c * d) / denom;
        }

        bool IntersectRayPlane(const glm::vec3& rayOrig, const glm::vec3& rayDir,
                               const glm::vec3& planePoint, const glm::vec3& planeNormal,
                               glm::vec3& outHit)
        {
            const float denom = glm::dot(rayDir, planeNormal);
            if (std::abs(denom) < 1e-5f)
                return false;
            const float t = glm::dot(planePoint - rayOrig, planeNormal) / denom;
            if (t < 0.0f)
                return false;
            outHit = rayOrig + rayDir * t;
            return true;
        }

        float SnapValue(float value, float step)
        {
            if (step <= 0.0f)
                return value;
            return std::round(value / step) * step;
        }
    }

    UIVectorIconButton::UIVectorIconButton(EditorIconKind icon, std::string tooltip, std::function<void()> onClick)
        : NoxUI::UIIconButton({}, std::move(tooltip), std::move(onClick)), Icon(icon)
    {
        DrawIcon = [this](NoxUI::UIDrawList& drawList, const NoxUI::UIRect& b, const NoxUI::UIColor& color)
        {
            DrawVectorIcon(drawList, Icon, (b.Min + b.Max) * 0.5f, color, IconScale);
        };
    }

    Editor2D::View ViewportCanvas::View2D() const
    {
        return { .Render = m_Ctx.Render, .Camera = m_Ctx.Camera, .ActiveScene = m_Ctx.ActiveScene ? m_Ctx.ActiveScene->get() : nullptr,
                 .Selection = m_Ctx.Selection, .Bounds = GetBounds(), .Editing = m_Ctx.IsEditModeFn && m_Ctx.IsEditModeFn(),
                 .ShowGizmos = !m_Ctx.Tools || m_Ctx.Tools->ShowLightGizmos,
                 .ShowColliders = m_Ctx.Tools && m_Ctx.Tools->ShowPhysicsColliders };
    }

    float ViewportToolState::LocationSnapWorldUnits() const
    {
        // The 2D view: whole pixels, the grid's cells with Snapping on.
        if (Editor2D::Get().SnapsToPixels())
            return SnapEnabled ? Editor2D::Get().GridUnits() : 1.0f;
        // (the list's numbers are centimetres, or the world's units when the project shows those)
        return (WorldUnits::GetDisplayUnit() == WorldUnits::DisplayUnit::Units ? 1.0f : WorldUnits::FromCentimeters(1.0f)) * (kLocationSnapsCm[std::clamp(LocationSnapIndex, 0, static_cast<int>(std::size(kLocationSnapsCm)) - 1)]);
    }

    glm::dvec3 ViewportToolState::SnapLocation(const glm::dvec3& point) const
    {
        if (!SnapEnabled)
            return point;
        const double step = LocationSnapWorldUnits();
        return glm::round(point / step) * step;
    }

    bool ViewportCanvas::GizmoTakesMouse() const
    {
        if (!m_Ctx.Tools)
            return false;
        return m_Ctx.Tools->AxisIndicatorHovered || m_Ctx.Tools->GizmoUsing || m_Ctx.Tools->GizmoHovered;
    }

    bool ViewportCanvas::RayFromScreen(const NoxUI::UIVec2& screenPos, glm::vec3& outOrigin, glm::vec3& outDir) const
    {
        if (!m_Ctx.Camera || !m_Ctx.Render)
            return false;
        const NoxUI::UIRect& b = GetBounds();
        const float w = b.Width();
        const float h = b.Height();
        if (w <= 1.0f || h <= 1.0f)
            return false;

        const glm::vec2 ndc(
            ((screenPos.x - b.Min.x) / w) * 2.0f - 1.0f,
            1.0f - ((screenPos.y - b.Min.y) / h) * 2.0f
        );
        const glm::mat4 invVP = glm::inverse(
            m_Ctx.Camera->GetGizmoProjection() * m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin()));
        glm::vec4 nearP = invVP * glm::vec4(ndc, -1.0f, 1.0f);
        glm::vec4 farP = invVP * glm::vec4(ndc, 1.0f, 1.0f);
        if (std::abs(nearP.w) < 1e-6f || std::abs(farP.w) < 1e-6f)
            return false;
        nearP /= nearP.w;
        farP /= farP.w;
        outOrigin = glm::vec3(nearP);
        const glm::vec3 diff = glm::vec3(farP - nearP);
        const float len = glm::length(diff);
        if (len < 1e-6f)
            return false;
        outDir = diff / len;
        return true;
    }

    bool ViewportCanvas::ProjectPoint(const glm::vec3& renderPoint, const glm::mat4& viewProj,
                                      NoxUI::UIVec2& outScreen, float* outClipW) const
    {
        const NoxUI::UIRect& b = GetBounds();
        const float w = b.Width();
        const float h = b.Height();
        if (w <= 1.0f || h <= 1.0f)
            return false;

        const glm::vec4 clip = viewProj * glm::vec4(renderPoint, 1.0f);
        if (clip.w <= 0.01f)
            return false;
        if (outClipW)
            *outClipW = clip.w;
        const glm::vec2 ndc = glm::vec2(clip.x, clip.y) / clip.w;
        outScreen = {
            b.Min.x + (ndc.x * 0.5f + 0.5f) * w,
            b.Min.y + (1.0f - (ndc.y * 0.5f + 0.5f)) * h
        };
        return true;
    }

    bool ViewportCanvas::IsSplineKnotGizmoActive(Entity selected, glm::dvec3& outWorldPos) const
    {
        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        const auto& tool = SplineEditTool::Get();
        if (isPlay || !tool.Enabled || !selected)
            return false;

        if (selected.HasComponent<SplineComponent>() && selected.HasComponent<WorldTransformComponent>())
        {
            const auto& sc = selected.GetComponent<SplineComponent>();
            const auto& knots = sc.Curve.GetKnots();
            if (tool.SelectedKnot >= 0 && static_cast<size_t>(tool.SelectedKnot) < knots.size())
            {
                const glm::dmat4 worldMat = selected.GetComponent<WorldTransformComponent>().WorldMatrix;
                outWorldPos = glm::dvec3(worldMat * glm::dvec4(knots[static_cast<size_t>(tool.SelectedKnot)].Position, 1.0));
                return true;
            }
        }
        else if (selected.HasComponent<SplineGraphComponent>())
        {
            const auto& sg = selected.GetComponent<SplineGraphComponent>();
            if (sg.Graph && tool.SelectedGraphNode.IsValid())
            {
                if (const SplineGraphNode* node = sg.Graph->GetNode(tool.SelectedGraphNode))
                {
                    outWorldPos = node->Position;
                    return true;
                }
            }
        }
        return false;
    }

    bool ViewportCanvas::ComputeGizmoTransform(Entity selected, glm::mat4& outWorldRender) const
    {
        if (!selected || !selected.HasComponent<WorldTransformComponent>() || !m_Ctx.Render)
            return false;

        glm::dvec3 knotWorldPos{};
        if (IsSplineKnotGizmoActive(selected, knotWorldPos))
        {
            outWorldRender = glm::translate(glm::mat4(1.0f), m_Ctx.Render->ToRenderSpace(knotWorldPos));
            return true;
        }

        outWorldRender = m_Ctx.Render->ToRenderSpace(selected.GetComponent<WorldTransformComponent>().WorldMatrix);
        // World (the tool strip's World / Local): the scene's axes at the entity; Scale keeps the entity's own axes in both.
        if (m_Ctx.Tools && m_Ctx.Tools->Space == GizmoSpace::World && m_Ctx.Tools->GizmoMode != ViewportGizmoMode::Scale)
        {
            const glm::vec4 origin = outWorldRender[3];
            outWorldRender = glm::mat4(1.0f);
            outWorldRender[3] = origin;
        }
        if (!m_Ctx.Tools || m_Ctx.Tools->PivotMode != GizmoPivotMode::Center || !m_Ctx.ActiveScene || !*m_Ctx.ActiveScene)
            return true;

        if (m_Ctx.Selection && m_Ctx.Selection->GetEntities().size() > 1)
        {
            glm::dvec3 lowest(std::numeric_limits<double>::max());
            glm::dvec3 highest(std::numeric_limits<double>::lowest());
            bool any = false;
            for (Entity entity : m_Ctx.Selection->GetEntities())
            {
                if (!entity || !entity.HasComponent<WorldTransformComponent>())
                    continue;
                const WorldBounds bounds = ComputeWorldBounds(**m_Ctx.ActiveScene, entity, true);
                if (bounds.Valid)
                {
                    lowest = glm::min(lowest, bounds.Min);
                    highest = glm::max(highest, bounds.Max);
                }
                else
                {
                    const glm::dvec3 pos = entity.GetComponent<WorldTransformComponent>().GetPosition();
                    lowest = glm::min(lowest, pos);
                    highest = glm::max(highest, pos);
                }
                any = true;
            }
            if (any)
                outWorldRender[3] = glm::vec4(m_Ctx.Render->ToRenderSpace((lowest + highest) * 0.5), 1.0f);
            return true;
        }

        const WorldBounds bounds = ComputeWorldBounds(**m_Ctx.ActiveScene, selected, true);
        if (bounds.Valid)
            outWorldRender[3] = glm::vec4(m_Ctx.Render->ToRenderSpace(bounds.Center()), 1.0f);
        return true;
    }

    bool ViewportCanvas::ClosestPointOnRotateRing(const NoxUI::UIVec2& mousePos, const glm::vec3& origin,
                                                  const glm::vec3& u, const glm::vec3& v, float radius,
                                                  const glm::mat4& viewProj, glm::vec3& outWorldPoint, float& inOutBestDistSq) const
    {
        constexpr int kSegments = 64;
        NoxUI::UIVec2 prevScr{};
        glm::vec3 prevWorld{};
        bool hasPrev = false;
        bool improved = false;
        for (int s = 0; s <= kSegments; ++s)
        {
            const float ang = glm::two_pi<float>() * static_cast<float>(s) / kSegments;
            const glm::vec3 pWorld = origin + (u * std::cos(ang) + v * std::sin(ang)) * radius;
            NoxUI::UIVec2 curScr{};
            const bool ok = ProjectPoint(pWorld, viewProj, curScr);
            if (ok && hasPrev)
            {
                float segT = 0.0f;
                const float dSq = DistPointToSegmentSq(mousePos, prevScr, curScr, &segT);
                if (dSq < inOutBestDistSq)
                {
                    inOutBestDistSq = dSq;
                    outWorldPoint = glm::mix(prevWorld, pWorld, segT);
                    improved = true;
                }
            }
            prevScr = curScr;
            prevWorld = pWorld;
            hasPrev = ok;
        }
        return improved;
    }

    float ViewportCanvas::ComputeGizmoWorldScale(const glm::vec3& pivotRender, const glm::mat4& viewProj) const
    {
        const NoxUI::UIRect& b = GetBounds();
        const float vpH = std::max(b.Height(), 100.0f);
        // Constant screen-space size (~13% of viewport height with a comfortable floor so close-up and smaller viewports stay crisp).
        const float targetRadiusPx = std::clamp(vpH * 0.13f, 96.0f, 150.0f);
        if (m_Ctx.Camera && m_Ctx.Camera->IsOrthographic())
            return m_Ctx.Camera->GetOrthoHalfHeight() * (2.0f * targetRadiusPx / vpH);

        const glm::vec4 clip = viewProj * glm::vec4(pivotRender, 1.0f);
        const float tanHalfFov = std::tan(glm::radians(m_Ctx.Camera ? m_Ctx.Camera->GetFOV() : 30.0f) * 0.5f);
        const float minDist = m_Ctx.Camera ? std::max(m_Ctx.Camera->GetNearClip() * 2.0f, 0.05f) : 0.05f;
        const float dist = std::max(clip.w, minDist);
        return dist * tanHalfFov * (2.0f * targetRadiusPx / vpH);
    }

    int ViewportCanvas::HitTestAxisIndicator(const NoxUI::UIVec2& mousePos) const
    {
        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        if (!m_Ctx.Camera || isPlay || m_Ctx.Camera->IsOrthographic())
            return -1;
        const NoxUI::UIRect& b = GetBounds();
        if (b.Width() < 90.0f || b.Height() < 90.0f || !b.Contains(mousePos))
            return -1;

        const glm::mat3 view(m_Ctx.Camera->GetGizmoView(m_Ctx.Camera->GetPosition()));
        const glm::vec2 center(b.Min.x + 40.0f, b.Max.y - 40.0f);
        constexpr float kLength = 24.0f;
        constexpr float kLabelRadius = 8.5f;

        const glm::vec3 worldAxes[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
        int bestIdx = -1;
        float nearest = kLabelRadius + 3.0f;
        float bestZ = -1e9f;
        for (int i = 0; i < 3; ++i)
        {
            const glm::vec3 inView = view * worldAxes[i];
            const glm::vec2 end(center.x + inView.x * kLength, center.y - inView.y * kLength);
            const float d = std::hypot(mousePos.x - end.x, mousePos.y - end.y);
            if (d < nearest && inView.z >= bestZ - 0.01f)
            {
                nearest = d;
                bestZ = inView.z;
                bestIdx = i;
            }
        }
        return bestIdx;
    }

    ViewportCanvas::GizmoPart ViewportCanvas::HitTestGizmo(const NoxUI::UIVec2& mousePos, const glm::mat4& worldTransform) const
    {
        glm::dvec3 knotPos{};
        const bool knotGizmo = m_Ctx.Selection && IsSplineKnotGizmoActive(m_Ctx.Selection->GetPrimary(), knotPos);
        if (!m_Ctx.Tools || (!knotGizmo && m_Ctx.Tools->GizmoMode == ViewportGizmoMode::Select) || !m_Ctx.Camera || !m_Ctx.Render)
            return GizmoPart::None;
        const ViewportGizmoMode mode = knotGizmo ? ViewportGizmoMode::Translate : m_Ctx.Tools->GizmoMode;

        const glm::mat4 viewProj = m_Ctx.Camera->GetGizmoProjection() * m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin());
        const glm::vec3 origin(worldTransform[3]);
        NoxUI::UIVec2 originScreen{};
        if (!ProjectPoint(origin, viewProj, originScreen))
            return GizmoPart::None;

        const float scale = ComputeGizmoWorldScale(origin, viewProj);
        glm::vec3 axes[3];
        for (int i = 0; i < 3; ++i)
        {
            const glm::vec3 col(worldTransform[i]);
            const float len = glm::length(col);
            axes[i] = len > 1e-6f ? (col / len) : glm::vec3(i == 0 ? 1.f : 0.f, i == 1 ? 1.f : 0.f, i == 2 ? 1.f : 0.f);
        }

        const GizmoPart axisParts[3] = { GizmoPart::AxisX, GizmoPart::AxisY, GizmoPart::AxisZ };

        if (mode == ViewportGizmoMode::Rotate)
        {
            const float radius = scale * kRotateRingRadiusFactor;
            float bestDistSq = 121.0f;
            GizmoPart best = GizmoPart::None;

            for (int a = 0; a < 3; ++a)
            {
                const glm::vec3 u = axes[(a + 1) % 3];
                const glm::vec3 v = axes[(a + 2) % 3];
                glm::vec3 hitWorld{};
                if (ClosestPointOnRotateRing(mousePos, origin, u, v, radius, viewProj, hitWorld, bestDistSq))
                    best = axisParts[a];
            }
            return best;
        }

        if (glm::dot(mousePos - originScreen, mousePos - originScreen) <= 11.0f * 11.0f)
            return GizmoPart::FreeCenter;

        if (mode == ViewportGizmoMode::Translate)
        {
            struct PlaneSpec { int A; int B; GizmoPart Part; };
            const PlaneSpec planes[3] = {
                { 1, 2, GizmoPart::PlaneYZ },
                { 0, 2, GizmoPart::PlaneXZ },
                { 0, 1, GizmoPart::PlaneXY }
            };
            const float p0 = scale * 0.24f;
            const float p1 = scale * 0.44f;
            for (const PlaneSpec& ps : planes)
            {
                NoxUI::UIVec2 c{};
                if (ProjectPoint(origin + (axes[ps.A] + axes[ps.B]) * ((p0 + p1) * 0.5f), viewProj, c))
                {
                    if (glm::dot(mousePos - c, mousePos - c) <= 12.0f * 12.0f)
                        return ps.Part;
                }
            }
        }

        float bestDistSq = 100.0f;
        GizmoPart best = GizmoPart::None;
        for (int a = 0; a < 3; ++a)
        {
            NoxUI::UIVec2 endScreen{};
            if (!ProjectPoint(origin + axes[a] * scale, viewProj, endScreen))
                continue;
            const float dSq = DistPointToSegmentSq(mousePos, originScreen, endScreen);
            if (dSq < bestDistSq)
            {
                bestDistSq = dSq;
                best = axisParts[a];
            }
        }
        return best;
    }

    bool ViewportCanvas::PickWorldPoint(glm::dvec3& out) const
    {
        if (!m_Ctx.Render || !m_Ctx.Camera)
            return false;
        const nri::Extent2D outputSize = m_Ctx.Render->getViewPortSize();
        const glm::vec2 viewportSize(static_cast<float>(outputSize.width), static_cast<float>(outputSize.height));
        if (viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
            return false;

        int32_t pickedX = 0, pickedY = 0;
        float depth = 0.0f;
        bool hasDepth = m_Ctx.Render->getPickedDepth(pickedX, pickedY, depth, 4);

        const NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        const glm::vec2 mouse = ctx ? ctx->GetLastMousePos() : Input::GetMousePosition();
        const glm::vec2 mousePixel = glm::vec2(mouse.x - GetBounds().Min.x, mouse.y - GetBounds().Min.y) * m_PixelScale;
        // The depth read back belongs to the last pick request. When the pointer has moved away since (pick requests pause while
        // an asset is dragged over the viewport), it is not the surface under the pointer: the ground plane is used instead.
        if (hasDepth && glm::length(glm::vec2(static_cast<float>(pickedX), static_cast<float>(pickedY)) - mousePixel) > 6.0f * m_PixelScale)
            hasDepth = false;

        glm::vec2 pixel = hasDepth ? glm::vec2(static_cast<float>(pickedX) + 0.5f, static_cast<float>(pickedY) + 0.5f) : mousePixel;

        const glm::vec2 ndc((pixel.x / viewportSize.x) * 2.0f - 1.0f, 1.0f - (pixel.y / viewportSize.y) * 2.0f);
        const glm::mat4 invVP = glm::inverse(
            m_Ctx.Camera->GetGizmoProjection() * m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin()));
        glm::vec4 nearPoint = invVP * glm::vec4(ndc, -1.0f, 1.0f);
        glm::vec4 farPoint = invVP * glm::vec4(ndc, 1.0f, 1.0f);
        nearPoint /= nearPoint.w;
        farPoint /= farPoint.w;

        const glm::vec3 origin = glm::vec3(nearPoint);
        const glm::vec3 direction = glm::normalize(glm::vec3(farPoint - nearPoint));

        if (hasDepth && depth > 0.0f)
        {
            const glm::dmat4 inverse = glm::inverse(
                glm::dmat4(m_Ctx.Camera->GetProjection()) * glm::dmat4(m_Ctx.Camera->GetViewMatrix(m_Ctx.Render->GetRenderOrigin())));
            const glm::dvec4 world = inverse * glm::dvec4(ndc.x, ndc.y, depth, 1.0);
            if (std::abs(world.w) > 1e-12)
            {
                out = m_Ctx.Render->GetRenderOrigin() + glm::dvec3(world / world.w);
                return true;
            }
        }

        const int axis = m_Ctx.GridPlaneAxisFn ? m_Ctx.GridPlaneAxisFn() : 1;
        if (std::abs(direction[axis]) > 1e-4f)
        {
            const float plane = static_cast<float>(-m_Ctx.Render->GetRenderOrigin()[axis]);
            const float distance = (plane - origin[axis]) / direction[axis];
            if (distance > 0.0f)
            {
                out = m_Ctx.Render->FromRenderSpace(origin + direction * distance);
                return true;
            }
        }
        return false;
    }

    void ViewportCanvas::MeasureClick()
    {
        if (!m_Ctx.Tools)
            return;
        glm::dvec3 point{ 0.0 };
        if (!PickWorldPoint(point))
            return;
        if (m_Ctx.Tools->SnapEnabled != Input::IsKeyDown(Key::LeftControl))
        {
            const double step = m_Ctx.Tools->LocationSnapWorldUnits();
            point = glm::round(point / step) * step;
        }
        if (m_Ctx.Tools->MeasureStage == 1)
        {
            m_Ctx.Tools->MeasureB = point;
            m_Ctx.Tools->MeasureStage = 2;
        }
        else
        {
            m_Ctx.Tools->MeasureA = point;
            m_Ctx.Tools->MeasureStage = 1;
        }
    }

    void ViewportCanvas::VoxelBrushClick()
    {
        if (!m_Ctx.Render || !m_Ctx.Camera || !m_Ctx.ActiveScene || !*m_Ctx.ActiveScene)
            return;
        // The ray through the pointer (as PickWorldPoint's), from the camera, in world space.
        const nri::Extent2D outputSize = m_Ctx.Render->getViewPortSize();
        const glm::vec2 viewportSize(static_cast<float>(outputSize.width), static_cast<float>(outputSize.height));
        if (viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
            return;
        const NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        const glm::vec2 mouse = ctx ? ctx->GetLastMousePos() : Input::GetMousePosition();
        const glm::vec2 pixel = glm::vec2(mouse.x - GetBounds().Min.x, mouse.y - GetBounds().Min.y) * m_PixelScale;
        const glm::vec2 ndc((pixel.x / viewportSize.x) * 2.0f - 1.0f, 1.0f - (pixel.y / viewportSize.y) * 2.0f);
        const glm::mat4 invVP = glm::inverse(m_Ctx.Camera->GetGizmoProjection() * m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin()));
        glm::vec4 nearPoint = invVP * glm::vec4(ndc, -1.0f, 1.0f);
        glm::vec4 farPoint = invVP * glm::vec4(ndc, 1.0f, 1.0f);
        nearPoint /= nearPoint.w;
        farPoint /= farPoint.w;
        const glm::dvec3 origin = m_Ctx.Render->FromRenderSpace(glm::vec3(nearPoint));
        const glm::vec3 direction = glm::normalize(glm::vec3(farPoint - nearPoint));

        VoxelBrushTool& tool = VoxelBrushTool::Get();
        std::string message;
        const bool applied = (*m_Ctx.ActiveScene)->ApplyEditorVoxelBrush(origin, direction, tool.Operation, tool.Shape,
                                                                         WorldUnits::FromMeters(tool.SizeMeters), WorldUnits::FromMeters(tool.NoiseMeters),
                                                                         tool.Material, tool.Seed++, message);
        if (m_Ctx.OnVoxelBrush)
            m_Ctx.OnVoxelBrush(applied, message);
    }

    void ViewportCanvas::CommitClickSelection(bool shift, bool ctrl)
    {
        if (!m_Ctx.Selection || !m_Ctx.ActiveScene || !*m_Ctx.ActiveScene)
            return;

        Entity picked = m_Ctx.HoveredEntity ? *m_Ctx.HoveredEntity : Entity{};
        while (picked && !ctrl && picked.HasComponent<PrefabNodeComponent>())
        {
            Entity instance = (*m_Ctx.ActiveScene)->GetEntityByUUID(picked.GetComponent<PrefabNodeComponent>().Instance);
            if (!instance)
                break;
            picked = instance;
        }

        // Unreal's viewport: click selects, Shift+click adds, Ctrl+click toggles, a click on nothing clears. (It was a range by
        // the hierarchy's row order, which means nothing in the viewport.)
        if (picked)
        {
            if (shift)
                m_Ctx.Selection->Add(picked);
            else if (ctrl)
                m_Ctx.Selection->Toggle(picked);
            else
                m_Ctx.Selection->Select(picked);
        }
        else if (!shift && !ctrl)
        {
            m_Ctx.Selection->Clear();
        }
    }

    void ViewportCanvas::CommitBoxSelection(bool shift, bool ctrl)
    {
        if (!m_Ctx.Render || !m_Ctx.Selection || !m_Ctx.ActiveScene || !*m_Ctx.ActiveScene)
            return;

        std::vector<Entity> boxed;
        for (int32_t id : m_Ctx.Render->getPickedEntityIDs())
        {
            if (id < 0)
                continue;
            Entity entity{ static_cast<entt::entity>(id), (*m_Ctx.ActiveScene).get() };
            if (entity)
                boxed.push_back(entity);
        }
        // A box replaces the selection; Shift adds to it; Ctrl toggles what it covers.
        if (!shift && !ctrl)
        {
            m_Ctx.Selection->Set(boxed);
            return;
        }
        for (Entity entity : boxed)
        {
            if (ctrl)
                m_Ctx.Selection->Toggle(entity);
            else
                m_Ctx.Selection->Add(entity);
        }
    }

    void ViewportCanvas::ApplyEntityDelta(const glm::mat4& deltaRender, const glm::mat4& primaryWorldRender)
    {
        if (!m_Ctx.Selection || !m_Ctx.ActiveScene || !*m_Ctx.ActiveScene || !m_Ctx.Render)
            return;
        const auto& selected = m_Ctx.Selection->GetEntities();
        Entity primary = m_Ctx.Selection->GetPrimary();
        if (!primary)
            return;

        if (selected.size() > 1)
        {
            for (Entity entity : selected)
            {
                if (!entity)
                    continue;
                if (entity.HasComponent<RelationshipComponent>())
                {
                    const UUID parentUUID = entity.GetComponent<RelationshipComponent>().Parent;
                    if (parentUUID != 0)
                    {
                        Entity parent = (*m_Ctx.ActiveScene)->GetEntityByUUID(parentUUID);
                        if (parent && m_Ctx.Selection->Contains(parent))
                            continue;
                    }
                }
                const glm::mat4 currentWorld = m_Ctx.Render->ToRenderSpace(entity.GetComponent<WorldTransformComponent>().WorldMatrix);
                entity.SetWorldTransform(m_Ctx.Render->FromRenderSpace(deltaRender * currentWorld));
            }
        }
        else
        {
            primary.SetWorldTransform(m_Ctx.Render->FromRenderSpace(primaryWorldRender));
        }
    }

    void ViewportCanvas::UpdateGizmoDrag(const NoxUI::UIVec2& mousePos)
    {
        if (!m_Ctx.Tools || !m_Ctx.Camera || !m_Ctx.Render || !m_Ctx.Selection)
            return;
        Entity selected = m_Ctx.Selection->GetPrimary();
        if (!selected)
            return;

        glm::vec3 rayOrig{}, rayDir{};
        if (!RayFromScreen(mousePos, rayOrig, rayDir))
            return;

        const bool snapKey = m_Ctx.Tools->SnapEnabled != Input::IsKeyDown(Key::LeftControl);
        glm::mat4 newWorld = m_DragInitialEntityWorldRender;

        auto axisIndex = [](GizmoPart part) -> int
        {
            if (part == GizmoPart::AxisX) return 0;
            if (part == GizmoPart::AxisY) return 1;
            if (part == GizmoPart::AxisZ) return 2;
            return -1;
        };

        const ViewportGizmoMode effectiveMode = m_DraggingSplineGizmo ? ViewportGizmoMode::Translate : m_Ctx.Tools->GizmoMode;
        const bool pixelSnap = Editor2D::Get().SnapsToPixels();
        const bool snap = pixelSnap && effectiveMode == ViewportGizmoMode::Translate ? true : snapKey;
        if (effectiveMode == ViewportGizmoMode::Translate)
        {
            if (const int idx = axisIndex(m_ActiveGizmo); idx >= 0)
            {
                const glm::vec3 axis = m_DragAxisDirs[idx];
                const float s = ClosestRayAxisParameter(rayOrig, rayDir, m_DragOriginRender, axis);
                float delta = s - m_DragStartScalar;
                if (snap)
                    delta = SnapValue(delta, m_Ctx.Tools->LocationSnapWorldUnits());
                newWorld = glm::translate(glm::mat4(1.0f), axis * delta) * m_DragInitialEntityWorldRender;
            }
            else if (m_ActiveGizmo == GizmoPart::FreeCenter)
            {
                glm::vec3 hit{};
                if (IntersectRayPlane(rayOrig, rayDir, m_DragOriginRender, m_DragPlaneNormal, hit))
                {
                    glm::vec3 delta = hit - m_DragStartHit;
                    if (snap)
                    {
                        const float step = m_Ctx.Tools->LocationSnapWorldUnits();
                        delta = glm::round(delta / step) * step;
                    }
                    newWorld = glm::translate(glm::mat4(1.0f), delta) * m_DragInitialEntityWorldRender;
                }
            }
            else
            {
                int a0 = 1, a1 = 2;
                if (m_ActiveGizmo == GizmoPart::PlaneXZ) { a0 = 0; a1 = 2; }
                else if (m_ActiveGizmo == GizmoPart::PlaneXY) { a0 = 0; a1 = 1; }
                glm::vec3 hit{};
                if (IntersectRayPlane(rayOrig, rayDir, m_DragOriginRender, m_DragPlaneNormal, hit))
                {
                    const glm::vec3 dVec = hit - m_DragStartHit;
                    float c0 = glm::dot(dVec, m_DragAxisDirs[a0]);
                    float c1 = glm::dot(dVec, m_DragAxisDirs[a1]);
                    if (snap)
                    {
                        const float step = m_Ctx.Tools->LocationSnapWorldUnits();
                        c0 = SnapValue(c0, step);
                        c1 = SnapValue(c1, step);
                    }
                    newWorld = glm::translate(glm::mat4(1.0f), m_DragAxisDirs[a0] * c0 + m_DragAxisDirs[a1] * c1) * m_DragInitialEntityWorldRender;
                }
            }
            if (pixelSnap)
            {
                // (the place itself lands on a whole pixel, also when it started between two)
                glm::dvec3 place = m_Ctx.Render->FromRenderSpace(glm::vec3(newWorld[3]));
                place.x = std::round(place.x);
                place.y = std::round(place.y);
                newWorld[3] = glm::vec4(m_Ctx.Render->ToRenderSpace(place), 1.0f);
            }
        }
        else if (effectiveMode == ViewportGizmoMode::Rotate)
        {
            if (const int idx = axisIndex(m_ActiveGizmo); idx >= 0)
            {
                const glm::vec3 axis = m_DragAxisDirs[idx];
                const glm::vec2 mouseDelta = mousePos - m_DragPrevMousePos;
                float stepRad = 0.0f;
                if (m_DragRotateCircularMode)
                {
                    const glm::mat4 viewProj = m_Ctx.Camera->GetGizmoProjection() * m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin());
                    NoxUI::UIVec2 oScr{};
                    if (ProjectPoint(m_DragOriginRender, viewProj, oScr))
                    {
                        const glm::vec2 d0 = m_DragPrevMousePos - oScr;
                        const glm::vec2 d1 = mousePos - oScr;
                        if (glm::length(d0) > 8.0f && glm::length(d1) > 8.0f)
                        {
                            const float cross2d = d0.x * d1.y - d0.y * d1.x;
                            const float dot2d = glm::dot(d0, d1);
                            stepRad = std::atan2(cross2d, dot2d) * m_DragRotateScreenSign;
                        }
                        else
                        {
                            stepRad = glm::dot(mouseDelta, m_DragRotateScreenTangent) / m_DragRotatePixelRadius;
                        }
                    }
                    else
                    {
                        stepRad = glm::dot(mouseDelta, m_DragRotateScreenTangent) / m_DragRotatePixelRadius;
                    }
                }
                else
                {
                    stepRad = glm::dot(mouseDelta, m_DragRotateScreenTangent) / m_DragRotatePixelRadius;
                }
                m_DragRotateAccumRad += stepRad;
                m_DragPrevMousePos = mousePos;

                float angleDeg = glm::degrees(m_DragRotateAccumRad);
                if (snap)
                {
                    const float step = ViewportToolState::kRotationSnaps[std::clamp(m_Ctx.Tools->RotationSnapIndex, 0, static_cast<int>(std::size(ViewportToolState::kRotationSnaps)) - 1)];
                    angleDeg = SnapValue(angleDeg, step);
                }
                m_DragRotateAppliedDeg = angleDeg;
                const glm::mat4 rot = glm::translate(glm::mat4(1.0f), m_DragOriginRender) *
                                      glm::rotate(glm::mat4(1.0f), glm::radians(angleDeg), axis) *
                                      glm::translate(glm::mat4(1.0f), -m_DragOriginRender);
                newWorld = rot * m_DragInitialEntityWorldRender;
            }
        }
        else if (effectiveMode == ViewportGizmoMode::Scale)
        {
            const float step = ViewportToolState::kScaleSnaps[std::clamp(m_Ctx.Tools->ScaleSnapIndex, 0, static_cast<int>(std::size(ViewportToolState::kScaleSnaps)) - 1)];
            const glm::vec3 offsetFromPivot = glm::vec3(m_DragInitialEntityWorldRender[3]) - m_DragOriginRender;
            if (const int idx = axisIndex(m_ActiveGizmo); idx >= 0)
            {
                const glm::vec3 axis = m_DragAxisDirs[idx];
                const float s = ClosestRayAxisParameter(rayOrig, rayDir, m_DragOriginRender, axis);
                const float denom = std::max(std::abs(m_DragStartScalar), 0.1f);
                float factor = 1.0f + (s - m_DragStartScalar) / denom;
                if (snap)
                    factor = SnapValue(factor, step);
                factor = std::max(factor, 0.01f);
                newWorld[idx] = m_DragInitialEntityWorldRender[idx] * factor;
                newWorld[3] = m_DragInitialEntityWorldRender[3] + glm::vec4(axis * (glm::dot(offsetFromPivot, axis) * (factor - 1.0f)), 0.0f);
            }
            else if (m_ActiveGizmo == GizmoPart::FreeCenter)
            {
                float factor = 1.0f + (mousePos.x - m_DragStartMouseX) * 0.01f;
                if (snap)
                    factor = SnapValue(factor, step);
                factor = std::max(factor, 0.01f);
                newWorld[0] = m_DragInitialEntityWorldRender[0] * factor;
                newWorld[1] = m_DragInitialEntityWorldRender[1] * factor;
                newWorld[2] = m_DragInitialEntityWorldRender[2] * factor;
                newWorld[3] = glm::vec4(m_DragOriginRender + offsetFromPivot * factor, 1.0f);
            }
        }

        const glm::mat4 deltaMatrix = newWorld * glm::inverse(m_DragPrevWorldRender);
        m_DragPrevWorldRender = newWorld;

        if (m_DraggingSplineGizmo)
        {
            const auto& tool = SplineEditTool::Get();
            const glm::dvec3 newWorldPos = m_Ctx.Render->FromRenderSpace(glm::vec3(newWorld[3]));
            if (selected.HasComponent<SplineComponent>() && selected.HasComponent<WorldTransformComponent>())
            {
                auto& sc = selected.GetComponent<SplineComponent>();
                if (tool.SelectedKnot >= 0 && static_cast<size_t>(tool.SelectedKnot) < sc.Curve.GetKnotCount())
                {
                    const glm::dmat4 invWorld = glm::inverse(selected.GetComponent<WorldTransformComponent>().WorldMatrix);
                    glm::dvec3 localPos = glm::dvec3(invWorld * glm::dvec4(newWorldPos, 1.0));
                    if (sc.Dimension == SplineDimension::PlaneXY) localPos.z = 0.0;
                    else if (sc.Dimension == SplineDimension::PlaneXZ) localPos.y = 0.0;
                    SplineKnot knot = sc.Curve.GetKnots()[static_cast<size_t>(tool.SelectedKnot)];
                    knot.Position = localPos;
                    sc.Curve.SetKnot(static_cast<size_t>(tool.SelectedKnot), knot);
                }
            }
            else if (selected.HasComponent<SplineGraphComponent>())
            {
                auto& sg = selected.GetComponent<SplineGraphComponent>();
                if (sg.Graph && tool.SelectedGraphNode.IsValid())
                    sg.Graph->MoveNode(tool.SelectedGraphNode, newWorldPos);
            }
            return;
        }

        ApplyEntityDelta(deltaMatrix, newWorld);
    }

    void ViewportCanvas::OnUpdate(float dt)
    {
        if (const NoxUI::UIContext* ui = NoxUI::UIContext::GetCurrent())
            m_PixelScale = std::max(ui->GetEffectiveUIScale(), 0.25f);
        if (!m_Ctx.Tools || !m_Ctx.Camera)
            return;

        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        const bool ctrlL = !isPlay && (Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl)) && Input::IsKeyDown(Key::L);
        if (!ctrlL && m_SunRotateActive)
        {
            m_SunRotateActive = false;
            if (m_Ctx.OnSceneMutated)
                m_Ctx.OnSceneMutated();
        }
        if (!isPlay && !m_Ctx.Camera->IsOrthographic() && m_Ctx.Tools->ViewTurn.Active)
        {
            auto& vt = m_Ctx.Tools->ViewTurn;
            vt.Time = std::min(vt.Time + dt / 0.2f, 1.0f);
            const float t = vt.Time * vt.Time * (3.0f - 2.0f * vt.Time);
            m_Ctx.Camera->SetOrientation(glm::mix(vt.FromPitch, vt.ToPitch, t), glm::mix(vt.FromYaw, vt.ToYaw, t));
            vt.Active = vt.Time < 1.0f;
        }
    }

    bool ViewportCanvas::OnPointerMove(const NoxUI::UIPointerEvent& e)
    {
        if (m_Ctx.Camera)
            m_Ctx.Camera->SetCursorPosition(glm::vec2(e.Position.x - GetBounds().Min.x, e.Position.y - GetBounds().Min.y) * m_PixelScale);

        if (!m_Ctx.Tools)
            return false;

        // UE5-style Ctrl + L + mouse drag: interactively rotate the scene's sun (DirectionalLight).
        const bool isPlayForSun = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        const bool ctrlHeld = Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl);
        if (!isPlayForSun && ctrlHeld && Input::IsKeyDown(Key::L) && m_Ctx.ActiveScene && *m_Ctx.ActiveScene)
        {
            Scene& scene = **m_Ctx.ActiveScene;
            Entity sunEntity{};
            auto dirView = scene.GetAllEntitiesWith<TransformComponent, DirectionalLightComponent>();
            for (auto handle : dirView)
            {
                sunEntity = Entity{ handle, &scene };
                break;
            }
            if (sunEntity)
            {
                auto& tc = sunEntity.GetComponent<TransformComponent>();
                if (!m_SunRotateActive)
                {
                    // Directional light shines along local -Z; vector *toward* the sun is local +Z.
                    const glm::vec3 towardSun = glm::normalize(glm::quat(tc.Rotation) * glm::vec3(0.0f, 0.0f, 1.0f));
                    m_SunRotateAzimuth = std::atan2(towardSun.x, towardSun.z);
                    m_SunRotateElevation = std::asin(glm::clamp(towardSun.y, -1.0f, 1.0f));
                    m_SunRotateLastPos = e.Position;
                    m_SunRotateActive = true;
                }
                else
                {
                    const float dx = e.Position.x - m_SunRotateLastPos.x;
                    const float dy = e.Position.y - m_SunRotateLastPos.y;
                    m_SunRotateLastPos = e.Position;
                    m_SunRotateAzimuth += dx * 0.006f;
                    m_SunRotateElevation = glm::clamp(m_SunRotateElevation - dy * 0.006f, glm::radians(-40.0f), glm::radians(89.0f));
                    const float cosEl = std::cos(m_SunRotateElevation);
                    const glm::vec3 towardSun = glm::normalize(glm::vec3(
                        cosEl * std::sin(m_SunRotateAzimuth),
                        std::sin(m_SunRotateElevation),
                        cosEl * std::cos(m_SunRotateAzimuth)
                    ));
                    tc.Rotation = glm::eulerAngles(glm::quatLookAt(-towardSun, glm::vec3(0.0f, 1.0f, 0.0f)));
                    sunEntity.MarkTransformDirty();
                }
                return true;
            }
        }

        if (m_Ctx.Tools->GizmoUsing)
        {
            UpdateGizmoDrag(e.Position);
            return true;
        }

        if (HandleSplineEditPointerMove(e))
            return true;
        if (Editor2D::Get().PointerMove(View2D(), e))
            return true;

        if (m_LeftTracking)
        {
            if (!m_Ctx.Tools->IsBoxSelecting)
            {
                const NoxUI::UIVec2 diff = e.Position - m_LeftDownPos;
                if (diff.x * diff.x + diff.y * diff.y > 16.0f)
                {
                    m_Ctx.Tools->IsBoxSelecting = true;
                    m_Ctx.Tools->BoxSelectStart = m_LeftDownPos;
                }
            }
            if (m_Ctx.Tools->IsBoxSelecting)
                m_Ctx.Tools->BoxSelectEnd = e.Position;
            return true;
        }

        m_HoveredAxisIdx = HitTestAxisIndicator(e.Position);
        m_Ctx.Tools->AxisIndicatorHovered = (m_HoveredAxisIdx >= 0);

        m_HoveredGizmo = GizmoPart::None;
        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        if (!m_Ctx.Tools->AxisIndicatorHovered && m_Ctx.Selection && m_Ctx.Render && !isPlay)
        {
            if (Entity sel = m_Ctx.Selection->GetPrimary())
            {
                glm::mat4 world{};
                if (ComputeGizmoTransform(sel, world))
                    m_HoveredGizmo = HitTestGizmo(e.Position, world);
            }
        }
        m_Ctx.Tools->GizmoHovered = (m_HoveredGizmo != GizmoPart::None);

        m_HoveredSceneIcon = {};
        m_HoveredSceneIconLabel.clear();
        if (!m_Ctx.Tools->AxisIndicatorHovered && !m_Ctx.Tools->GizmoHovered && !isPlay && m_Ctx.Tools->ShowLightGizmos)
            m_HoveredSceneIcon = HitTestSceneIcon(e.Position, &m_HoveredSceneIconLabel);

        if (m_HoveredAxisIdx >= 0 && m_Ctx.Camera)
        {
            static const glm::vec3 kWorldAxes[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
            static const char* kNames[3] = { "X", "Y", "Z" };
            const glm::mat4 view = m_Ctx.Camera->GetGizmoView(m_Ctx.Camera->GetPosition());
            const glm::vec3 forward = glm::normalize(-glm::vec3(glm::inverse(view)[2]));
            const bool fromOpposite = glm::dot(forward, -kWorldAxes[m_HoveredAxisIdx]) > 0.999f;
            Tooltip = std::string("View from ") + (fromOpposite ? "-" : "+") + kNames[m_HoveredAxisIdx] +
                      " (click again: from " + (fromOpposite ? "+" : "-") + kNames[m_HoveredAxisIdx] + ")";
        }
        else if (m_HoveredSceneIcon && !m_HoveredSceneIconLabel.empty())
        {
            Tooltip = m_HoveredSceneIconLabel;
        }
        else
        {
            Tooltip.clear();
        }
        return false;
    }

    bool ViewportCanvas::OnPointerLeave(const NoxUI::UIPointerEvent&)
    {
        m_HoveredAxisIdx = -1;
        m_HoveredSceneIcon = {};
        m_HoveredSceneIconLabel.clear();
        m_HoveredGizmo = GizmoPart::None;
        Editor2D::Get().PointerLeave();
        Tooltip.clear();
        if (m_Ctx.Tools)
        {
            m_Ctx.Tools->AxisIndicatorHovered = false;
            m_Ctx.Tools->GizmoHovered = false;
        }
        return false;
    }

    bool ViewportCanvas::OnPointerDown(const NoxUI::UIPointerEvent& e)
    {
        if (!m_Ctx.Tools)
            return false;

        if (e.Button != 1)
        {
            if (m_Ctx.OnCaptureChanged)
                m_Ctx.OnCaptureChanged(true, e.Button);
            return true;
        }

        const bool alt = Input::IsKeyDown(Key::LeftAlt) || Input::IsKeyDown(Key::RightAlt);
        if (alt)
        {
            if (m_Ctx.OnCaptureChanged)
                m_Ctx.OnCaptureChanged(true, e.Button);
            return true;
        }

        // While playing the left button is the game's (Unreal's Play In Editor): it neither selects nor drags a box, and the selection
        // stays as it was. The Scene Hierarchy still selects.
        if (m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn())
            return true;

        if (const int axisIdx = HitTestAxisIndicator(e.Position); axisIdx >= 0 && m_Ctx.Camera)
        {
            static const glm::vec3 kWorldAxes[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
            const glm::mat4 view = m_Ctx.Camera->GetGizmoView(m_Ctx.Camera->GetPosition());
            const glm::vec3 forward = glm::normalize(-glm::vec3(glm::inverse(view)[2]));
            const bool fromOpposite = glm::dot(forward, -kWorldAxes[axisIdx]) > 0.999f;
            const glm::vec3 target = fromOpposite ? kWorldAxes[axisIdx] : -kWorldAxes[axisIdx];
            const float a = std::asin(std::clamp(target.y, -1.0f, 1.0f));
            const float b = std::abs(target.y) > 0.999f ? -m_Ctx.Camera->GetYaw() : std::atan2(-target.x, -target.z);
            const float fromYaw = m_Ctx.Camera->GetYaw();
            float toYaw = -b;
            toYaw = fromYaw + std::remainder(toYaw - fromYaw, glm::two_pi<float>());
            m_Ctx.Tools->ViewTurn = { true, m_Ctx.Camera->GetPitch(), fromYaw, -a, toYaw, 0.0f };
            return true;
        }

        if (Editor2D::Get().PointerDown(View2D(), e))
            return true;
        if (VoxelBrushTool::Get().Enabled && m_Ctx.IsEditModeFn && m_Ctx.IsEditModeFn())
        {
            VoxelBrushClick();
            return true;
        }
        if (SplineEditTool::Get().Enabled && m_Ctx.IsEditModeFn && m_Ctx.IsEditModeFn())
        {
            // When a spline knot / graph node is selected, let its 3D XYZ Translate Gizmo take priority!
            Entity sel = m_Ctx.Selection ? m_Ctx.Selection->GetPrimary() : Entity{};
            glm::dvec3 knotWorldPos{};
            if (sel && m_Ctx.Render && IsSplineKnotGizmoActive(sel, knotWorldPos))
            {
                glm::mat4 world{};
                if (ComputeGizmoTransform(sel, world))
                {
                    const GizmoPart hit = HitTestGizmo(e.Position, world);
                    if (hit != GizmoPart::None)
                    {
                        glm::vec3 rayOrig{}, rayDir{};
                        if (RayFromScreen(e.Position, rayOrig, rayDir))
                        {
                            m_ActiveGizmo = hit;
                            m_DraggingSplineGizmo = true;
                            m_DragInitialWorldRender = world;
                            m_DragInitialEntityWorldRender = world;
                            m_DragPrevWorldRender = world;
                            m_DragOriginRender = glm::vec3(world[3]);
                            m_DragPrevMousePos = e.Position;
                            for (int i = 0; i < 3; ++i)
                                m_DragAxisDirs[i] = glm::vec3(i == 0 ? 1.f : 0.f, i == 1 ? 1.f : 0.f, i == 2 ? 1.f : 0.f);
                            m_DragStartMouseX = e.Position.x;

                            const int aIdx = hit == GizmoPart::AxisX ? 0 : hit == GizmoPart::AxisY ? 1 : hit == GizmoPart::AxisZ ? 2 : -1;
                            if (aIdx >= 0)
                            {
                                m_DragStartScalar = ClosestRayAxisParameter(rayOrig, rayDir, m_DragOriginRender, m_DragAxisDirs[aIdx]);
                                IntersectRayPlane(rayOrig, rayDir, m_DragOriginRender, m_DragAxisDirs[aIdx], m_DragStartHit);
                            }
                            else if (hit == GizmoPart::FreeCenter)
                            {
                                m_DragPlaneNormal = m_Ctx.Camera ? -m_Ctx.Camera->GetForwardDirection() : glm::vec3(0, 0, 1);
                                IntersectRayPlane(rayOrig, rayDir, m_DragOriginRender, m_DragPlaneNormal, m_DragStartHit);
                            }
                            else
                            {
                                const int nIdx = hit == GizmoPart::PlaneYZ ? 0 : hit == GizmoPart::PlaneXZ ? 1 : 2;
                                m_DragPlaneNormal = m_DragAxisDirs[nIdx];
                                IntersectRayPlane(rayOrig, rayDir, m_DragOriginRender, m_DragPlaneNormal, m_DragStartHit);
                            }

                            m_Ctx.Tools->GizmoUsing = true;
                            m_Ctx.Tools->GizmoWasUsing = true;
                            m_Ctx.Tools->GizmoDragStart = world;
                            return true;
                        }
                    }
                }
            }

            if (HandleSplineEditPointerDown(e))
                return true;
        }
        if (m_Ctx.Tools->MeasureTool)
        {
            MeasureClick();
            return true;
        }

        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        if (m_Ctx.Tools->GizmoMode != ViewportGizmoMode::Select && m_Ctx.Selection && m_Ctx.Render && !isPlay)
        {
            if (Entity sel = m_Ctx.Selection->GetPrimary(); sel && sel.HasComponent<WorldTransformComponent>())
            {
                glm::mat4 world{};
                if (ComputeGizmoTransform(sel, world))
                {
                    const GizmoPart hit = HitTestGizmo(e.Position, world);
                    if (hit != GizmoPart::None)
                    {
                        glm::vec3 rayOrig{}, rayDir{};
                        if (RayFromScreen(e.Position, rayOrig, rayDir))
                        {
                            const glm::mat4 entityWorld = m_Ctx.Render->ToRenderSpace(sel.GetComponent<WorldTransformComponent>().WorldMatrix);
                            m_ActiveGizmo = hit;
                            m_DragInitialWorldRender = world;
                            m_DragInitialEntityWorldRender = entityWorld;
                            m_DragPrevWorldRender = entityWorld;
                            m_DragOriginRender = glm::vec3(world[3]);
                            m_DragPrevMousePos = e.Position;
                            for (int i = 0; i < 3; ++i)
                            {
                                const glm::vec3 col(world[i]);
                                const float len = glm::length(col);
                                m_DragAxisDirs[i] = len > 1e-6f ? (col / len) : glm::vec3(i == 0 ? 1.f : 0.f, i == 1 ? 1.f : 0.f, i == 2 ? 1.f : 0.f);
                            }
                            m_DragStartMouseX = e.Position.x;

                            int aIdx = hit == GizmoPart::AxisX ? 0 : hit == GizmoPart::AxisY ? 1 : hit == GizmoPart::AxisZ ? 2 : -1;
                            if (m_Ctx.Tools->GizmoMode == ViewportGizmoMode::Rotate && aIdx >= 0 && m_Ctx.Camera)
                            {
                                const glm::vec3 axis = m_DragAxisDirs[aIdx];
                                const glm::vec3 u = m_DragAxisDirs[(aIdx + 1) % 3];
                                const glm::vec3 v = m_DragAxisDirs[(aIdx + 2) % 3];
                                const glm::mat4 viewProj = m_Ctx.Camera->GetGizmoProjection() * m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin());
                                const float scale = ComputeGizmoWorldScale(m_DragOriginRender, viewProj);
                                const float radius = scale * kRotateRingRadiusFactor;
                                glm::vec3 closestWorld{};
                                float bestDistSq = std::numeric_limits<float>::max();
                                if (!ClosestPointOnRotateRing(e.Position, m_DragOriginRender, u, v, radius, viewProj, closestWorld, bestDistSq))
                                    closestWorld = m_DragOriginRender + u * radius;

                                glm::vec3 r0 = closestWorld - m_DragOriginRender;
                                r0 -= axis * glm::dot(r0, axis);
                                r0 = glm::length(r0) > 1e-5f ? glm::normalize(r0) : u;
                                const glm::vec3 tangent3D = glm::normalize(glm::cross(axis, r0));

                                NoxUI::UIVec2 oScr{}, pScr{}, pTanScr{}, tRingScr{};
                                ProjectPoint(m_DragOriginRender, viewProj, oScr);
                                const bool hasP = ProjectPoint(m_DragOriginRender + r0 * radius, viewProj, pScr);
                                const bool hasPTan = ProjectPoint(m_DragOriginRender + r0 * radius + tangent3D * (radius * 0.25f), viewProj, pTanScr);
                                if (hasP && hasPTan && glm::length(pTanScr - pScr) > 1e-3f)
                                    m_DragRotateScreenTangent = glm::normalize(pTanScr - pScr);
                                else
                                    m_DragRotateScreenTangent = { 1.0f, 0.0f };
                                m_DragRotatePixelRadius = hasP ? std::max(glm::length(pScr - oScr), 48.0f) : 96.0f;

                                const glm::vec3 toCam = m_Ctx.Camera->IsOrthographic()
                                    ? -m_Ctx.Camera->GetForwardDirection()
                                    : glm::normalize(glm::vec3(m_Ctx.Camera->GetPosition() - m_Ctx.Render->GetRenderOrigin()) - m_DragOriginRender);
                                m_DragRotateCircularMode = (std::abs(glm::dot(toCam, axis)) > 0.25f);
                                if (m_DragRotateCircularMode && hasP && ProjectPoint(m_DragOriginRender + (r0 + tangent3D) * radius, viewProj, tRingScr))
                                {
                                    const glm::vec2 a = pScr - oScr;
                                    const glm::vec2 b = tRingScr - oScr;
                                    const float cross2d = a.x * b.y - a.y * b.x;
                                    m_DragRotateScreenSign = (cross2d >= 0.0f) ? 1.0f : -1.0f;
                                }
                                else
                                {
                                    m_DragRotateScreenSign = 1.0f;
                                }
                                m_DragRotateStartRadial = r0;
                                m_DragRotateAccumRad = 0.0f;
                                m_DragRotateAppliedDeg = 0.0f;
                            }
                            else if (aIdx >= 0)
                            {
                                m_DragStartScalar = ClosestRayAxisParameter(rayOrig, rayDir, m_DragOriginRender, m_DragAxisDirs[aIdx]);
                                IntersectRayPlane(rayOrig, rayDir, m_DragOriginRender, m_DragAxisDirs[aIdx], m_DragStartHit);
                            }
                            else if (hit == GizmoPart::FreeCenter)
                            {
                                m_DragPlaneNormal = m_Ctx.Camera ? -m_Ctx.Camera->GetForwardDirection() : glm::vec3(0, 0, 1);
                                IntersectRayPlane(rayOrig, rayDir, m_DragOriginRender, m_DragPlaneNormal, m_DragStartHit);
                            }
                            else
                            {
                                const int nIdx = hit == GizmoPart::PlaneYZ ? 0 : hit == GizmoPart::PlaneXZ ? 1 : 2;
                                m_DragPlaneNormal = m_DragAxisDirs[nIdx];
                                IntersectRayPlane(rayOrig, rayDir, m_DragOriginRender, m_DragPlaneNormal, m_DragStartHit);
                            }

                            m_Ctx.Tools->GizmoUsing = true;
                            m_Ctx.Tools->GizmoWasUsing = true;
                            m_Ctx.Tools->GizmoDragStart = world;
                            return true;
                        }
                    }
                }
            }
        }

        const bool shift = Input::IsKeyDown(Key::LeftShift) || Input::IsKeyDown(Key::RightShift);
        const bool ctrl = Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl);

        // Click-to-select on flat viewport light / environment / probe / camera icons.
        if (!isPlay && m_Ctx.Tools->ShowLightGizmos && m_Ctx.Selection)
        {
            if (Entity hitIcon = HitTestSceneIcon(e.Position))
            {
                if (shift)
                    m_Ctx.Selection->Add(hitIcon);
                else if (ctrl)
                    m_Ctx.Selection->Toggle(hitIcon);
                else
                    m_Ctx.Selection->Select(hitIcon);
                return true;
            }
        }

        CommitClickSelection(shift, ctrl);

        m_LeftTracking = true;
        m_LeftDownPos = e.Position;
        m_Ctx.Tools->BoxSelectStart = e.Position;
        m_Ctx.Tools->BoxSelectEnd = e.Position;
        return true;
    }

    bool ViewportCanvas::OnPointerUp(const NoxUI::UIPointerEvent& e)
    {
        if (m_Ctx.OnCaptureChanged)
            m_Ctx.OnCaptureChanged(false, e.Button);

        if (!m_Ctx.Tools)
            return false;

        if (e.Button == 1 && HandleSplineEditPointerUp(e))
            return true;
        if (Editor2D::Get().PointerUp(View2D(), e))
            return true;

        if (e.Button == 1 && m_Ctx.Tools->GizmoUsing)
        {
            m_Ctx.Tools->GizmoUsing = false;
            m_DraggingSplineGizmo = false;
            m_ActiveGizmo = GizmoPart::None;
            if (m_Ctx.OnSceneMutated)
                m_Ctx.OnSceneMutated();
            return true;
        }

        if (e.Button == 1 && m_LeftTracking)
        {
            m_LeftTracking = false;
            if (m_Ctx.Tools->IsBoxSelecting)
            {
                m_Ctx.Tools->IsBoxSelecting = false;
                const bool shift = Input::IsKeyDown(Key::LeftShift) || Input::IsKeyDown(Key::RightShift);
                const bool ctrl = Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl);
                CommitBoxSelection(shift, ctrl);
            }
            return true;
        }
        return false;
    }

    void ViewportCanvas::DrawMeasureLine(NoxUI::UIDrawList& drawList, const glm::mat4& view, const glm::mat4& projection,
                                         const glm::vec3& startRender, const glm::vec3& endRender, float minimumLength) const
    {
        const float distance = glm::length(endRender - startRender);
        if (distance < minimumLength)
            return;

        const glm::mat4 vp = projection * view;
        NoxUI::UIVec2 a{}, b{};
        if (!ProjectPoint(startRender, vp, a) || !ProjectPoint(endRender, vp, b))
            return;

        glm::vec2 dir = b - a;
        const float len = glm::length(dir);
        if (len < 1.0f)
            return;
        dir /= len;
        const glm::vec2 across(-dir.y * 9.0f, dir.x * 9.0f);
        const glm::vec4 yellow = NoxUI::ThemeColor("ViewportMeasure", { 1.0f, 0.88f, 0.27f, 1.0f });
        const glm::vec4 casing = NoxUI::ThemeColor("ViewportMeasureCasing", { 0.0f, 0.0f, 0.0f, 0.63f });

        DrawLine(drawList, a, b, 4.0f, casing);
        DrawLine(drawList, a, b, 2.0f, yellow);
        DrawLine(drawList, a - across, a + across, 2.0f, yellow);
        DrawLine(drawList, b - across, b + across, 2.0f, yellow);

        const std::string text = WorldUnits::Format(distance);
        constexpr float fontSize = 14.0f;
        const NoxUI::UIVec2 textSize = NoxUI::UILabel::MeasureText(text, nullptr, fontSize);
        const glm::vec2 middle = (a + b) * 0.5f;
        const glm::vec2 boxMin(middle.x - textSize.x * 0.5f - 5.0f, middle.y - textSize.y * 0.5f - 3.0f);
        const glm::vec2 boxMax(middle.x + textSize.x * 0.5f + 5.0f, middle.y + textSize.y * 0.5f + 3.0f);
        drawList.AddRoundedRect(boxMin, boxMax, NoxUI::ThemeColor("ViewportMeasureLabelBackground", { 0.0f, 0.0f, 0.0f, 0.78f }), glm::vec4(3.0f));
        drawList.AddText(text, nullptr, { boxMin.x + 5.0f, boxMin.y + 3.0f }, fontSize, yellow);
    }

    void ViewportCanvas::DrawMeasureOverlay(NoxUI::UIDrawList& drawList) const
    {
        if (!m_Ctx.Tools || (!m_Ctx.Tools->MeasureTool && m_Ctx.Tools->MeasureStage == 0) || !m_Ctx.Camera || !m_Ctx.Render)
            return;

        const glm::mat4 view = m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin());
        const glm::mat4 proj = m_Ctx.Camera->GetGizmoProjection();
        const glm::mat4 vp = proj * view;

        glm::dvec3 worldCursor{ 0.0 };
        bool hasCursor = false;
        const bool hovered = NoxUI::HasState(GetState(), NoxUI::UIState::Hovered);
        if (m_Ctx.Tools->MeasureTool && hovered)
        {
            hasCursor = PickWorldPoint(worldCursor);
            if (hasCursor && m_Ctx.Tools->SnapEnabled != Input::IsKeyDown(Key::LeftControl))
            {
                const double step = m_Ctx.Tools->LocationSnapWorldUnits();
                worldCursor = glm::round(worldCursor / step) * step;
            }
        }

        const glm::vec3 cursor = m_Ctx.Render->ToRenderSpace(worldCursor);
        const glm::vec3 measureA = m_Ctx.Render->ToRenderSpace(m_Ctx.Tools->MeasureA);
        const glm::vec3 measureB = m_Ctx.Render->ToRenderSpace(m_Ctx.Tools->MeasureB);

        if (m_Ctx.Tools->MeasureStage == 1 && hasCursor)
            DrawMeasureLine(drawList, view, proj, measureA, cursor, 0.0f);
        else if (m_Ctx.Tools->MeasureStage == 2)
            DrawMeasureLine(drawList, view, proj, measureA, measureB, 0.0f);

        if (hasCursor)
        {
            NoxUI::UIVec2 screen{};
            if (ProjectPoint(cursor, vp, screen))
            {
                DrawCircleRing(drawList, screen, 6.0f, 3.0f, NoxUI::ThemeColor("ViewportMeasurePointCasing", { 0.0f, 0.0f, 0.0f, 0.78f }));
                DrawCircleRing(drawList, screen, 6.0f, 1.5f, NoxUI::ThemeColor("ViewportMeasure", { 1.0f, 0.88f, 0.27f, 1.0f }));
            }
        }
    }

    void ViewportCanvas::DrawTransformGizmo(NoxUI::UIDrawList& drawList) const
    {
        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        if (!m_Ctx.Tools || !m_Ctx.Camera || !m_Ctx.Render || !m_Ctx.Selection || isPlay)
            return;
        Entity selected = m_Ctx.Selection->GetPrimary();
        if (!selected || !selected.HasComponent<WorldTransformComponent>())
            return;
        glm::dvec3 knotWorldPos{};
        const bool knotGizmo = IsSplineKnotGizmoActive(selected, knotWorldPos);
        if (!knotGizmo && m_Ctx.Tools->GizmoMode == ViewportGizmoMode::Select)
            return;
        const ViewportGizmoMode drawMode = knotGizmo ? ViewportGizmoMode::Translate : m_Ctx.Tools->GizmoMode;

        const glm::mat4 view = m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin());
        const glm::mat4 proj = m_Ctx.Camera->GetGizmoProjection();
        const glm::mat4 vp = proj * view;
        glm::mat4 world{};
        if (m_Ctx.Tools->GizmoUsing)
        {
            // While dragging the gizmo follows the entity: its own axes (Local, and Scale always), or the scene's (World).
            const bool worldAxes = m_Ctx.Tools->Space == GizmoSpace::World && drawMode != ViewportGizmoMode::Scale;
            world = worldAxes ? glm::mat4(1.0f) : m_DragPrevWorldRender;
            const glm::vec3 translateOffset = (drawMode == ViewportGizmoMode::Translate)
                ? glm::vec3(m_DragPrevWorldRender[3] - m_DragInitialEntityWorldRender[3])
                : glm::vec3(0.0f);
            world[3] = glm::vec4(m_DragOriginRender + translateOffset, 1.0f);
        }
        else if (!ComputeGizmoTransform(selected, world))
        {
            return;
        }

        const glm::vec3 origin(world[3]);
        NoxUI::UIVec2 oScr{};
        if (!ProjectPoint(origin, vp, oScr))
            return;

        const float scale = ComputeGizmoWorldScale(origin, vp);
        glm::vec3 axes[3];
        for (int i = 0; i < 3; ++i)
        {
            const glm::vec3 col(world[i]);
            const float len = glm::length(col);
            axes[i] = len > 1e-6f ? (col / len) : glm::vec3(i == 0 ? 1.f : 0.f, i == 1 ? 1.f : 0.f, i == 2 ? 1.f : 0.f);
        }

        const GizmoPart activeHighlight = m_Ctx.Tools->GizmoUsing ? m_ActiveGizmo : m_HoveredGizmo;
        const glm::vec4 baseColors[3] = {
            NoxUI::ThemeColor("GizmoAxisX", { 0.92f, 0.28f, 0.28f, 1.0f }),
            NoxUI::ThemeColor("GizmoAxisY", { 0.43f, 0.78f, 0.28f, 1.0f }),
            NoxUI::ThemeColor("GizmoAxisZ", { 0.28f, 0.54f, 0.94f, 1.0f })
        };
        const glm::vec4 highlightCol = NoxUI::ThemeColor("GizmoHighlight", { 1.0f, 0.86f, 0.25f, 1.0f });
        const GizmoPart axisParts[3] = { GizmoPart::AxisX, GizmoPart::AxisY, GizmoPart::AxisZ };

        if (drawMode == ViewportGizmoMode::Rotate)
        {
            constexpr int kSegs = 64;
            const float radius = scale * kRotateRingRadiusFactor;
            const glm::vec3 toCam = m_Ctx.Camera->IsOrthographic()
                ? -m_Ctx.Camera->GetForwardDirection()
                : glm::normalize(glm::vec3(m_Ctx.Camera->GetPosition() - m_Ctx.Render->GetRenderOrigin()) - origin);
            for (int a = 0; a < 3; ++a)
            {
                const bool isActive = (activeHighlight == axisParts[a]);
                const bool dimmedOther = m_Ctx.Tools->GizmoUsing && !isActive;
                glm::vec4 col = isActive ? highlightCol : baseColors[a];
                if (dimmedOther)
                    col.a *= 0.25f;
                const float thick = isActive ? 3.2f : 2.1f;
                const glm::vec3 u = axes[(a + 1) % 3];
                const glm::vec3 v = axes[(a + 2) % 3];
                NoxUI::UIVec2 prev{};
                glm::vec3 prevWorld{};
                bool hasPrev = false;
                for (int s = 0; s <= kSegs; ++s)
                {
                    const float ang = glm::two_pi<float>() * static_cast<float>(s) / kSegs;
                    const glm::vec3 pW = origin + (u * std::cos(ang) + v * std::sin(ang)) * radius;
                    NoxUI::UIVec2 cur{};
                    const bool ok = ProjectPoint(pW, vp, cur);
                    if (ok && hasPrev)
                    {
                        const glm::vec3 midOffset = (prevWorld + pW) * 0.5f - origin;
                        const bool frontFacing = isActive || glm::dot(midOffset, toCam) >= -radius * 0.05f;
                        glm::vec4 segCol = col;
                        if (!frontFacing && !dimmedOther)
                            segCol.a *= 0.34f;
                        DrawLine(drawList, prev, cur, thick, segCol);
                    }
                    prev = cur;
                    prevWorld = pW;
                    hasPrev = ok;
                }
            }

            if (m_Ctx.Tools->GizmoUsing)
            {
                const int activeIdx = m_ActiveGizmo == GizmoPart::AxisX ? 0 : m_ActiveGizmo == GizmoPart::AxisY ? 1 : m_ActiveGizmo == GizmoPart::AxisZ ? 2 : -1;
                if (activeIdx >= 0)
                {
                    const glm::vec3 axis = m_DragAxisDirs[activeIdx];
                    const glm::vec3 u = m_DragRotateStartRadial;
                    const glm::vec3 v = glm::normalize(glm::cross(axis, u));
                    const float clampedRad = glm::clamp(glm::radians(m_DragRotateAppliedDeg), -glm::two_pi<float>(), glm::two_pi<float>());
                    constexpr int kArcSegs = 28;
                    NoxUI::UIVec2 startScr{}, prevScr{};
                    bool hasStart = ProjectPoint(origin + u * radius, vp, startScr);
                    if (hasStart)
                        DrawLine(drawList, oScr, startScr, 1.8f, NoxUI::ThemeColor("GizmoRotateGuide", { 1.0f, 0.86f, 0.25f, 0.75f }));

                    bool hasPrev = false;
                    NoxUI::UIVec2 endScr{};
                    for (int s = 0; s <= kArcSegs; ++s)
                    {
                        const float ang = clampedRad * (static_cast<float>(s) / kArcSegs);
                        const glm::vec3 pW = origin + (u * std::cos(ang) + v * std::sin(ang)) * radius;
                        NoxUI::UIVec2 curScr{};
                        const bool ok = ProjectPoint(pW, vp, curScr);
                        if (ok && hasPrev)
                            DrawLine(drawList, prevScr, curScr, 4.0f, NoxUI::ThemeColor("GizmoRotateArc", { 1.0f, 0.86f, 0.25f, 0.90f }));
                        if (ok)
                            endScr = curScr;
                        prevScr = curScr;
                        hasPrev = ok;
                    }
                    if (hasPrev)
                        DrawLine(drawList, oScr, endScr, 1.8f, NoxUI::ThemeColor("GizmoRotateGuideActive", { 1.0f, 0.86f, 0.25f, 0.95f }));

                    char degBuf[32];
                    std::snprintf(degBuf, sizeof(degBuf), "%+.1f deg", m_DragRotateAppliedDeg);
                    const NoxUI::UIVec2 labelPos{ oScr.x + 14.0f, oScr.y - 24.0f };
                    const NoxUI::UIVec2 textSize = NoxUI::UILabel::MeasureText(degBuf, nullptr, 13.0f);
                    drawList.AddRoundedRect(labelPos - glm::vec2(5.0f, 3.0f), labelPos + textSize + glm::vec2(5.0f, 3.0f),
                                            NoxUI::ThemeColor("GizmoLabelBackground", { 0.08f, 0.09f, 0.11f, 0.85f }), glm::vec4(4.0f));
                    drawList.AddText(degBuf, nullptr, labelPos, 13.0f, NoxUI::ThemeColor("GizmoLabelText", { 1.0f, 0.88f, 0.30f, 1.0f }));
                }
            }
            return;
        }

        if (drawMode == ViewportGizmoMode::Translate)
        {
            struct PlaneDraw { int A; int B; int ColorIdx; GizmoPart Part; };
            const PlaneDraw planes[3] = {
                { 1, 2, 0, GizmoPart::PlaneYZ },
                { 0, 2, 1, GizmoPart::PlaneXZ },
                { 0, 1, 2, GizmoPart::PlaneXY }
            };
            const float p0 = scale * 0.24f;
            const float p1 = scale * 0.44f;
            for (const PlaneDraw& pd : planes)
            {
                const bool lit = (activeHighlight == pd.Part);
                glm::vec4 c = lit ? highlightCol : baseColors[pd.ColorIdx];
                NoxUI::UIVec2 center{};
                if (ProjectPoint(origin + (axes[pd.A] + axes[pd.B]) * ((p0 + p1) * 0.5f), vp, center))
                {
                    drawList.AddRoundedRect(
                        center - glm::vec2(6.0f),
                        center + glm::vec2(6.0f),
                        { c.r, c.g, c.b, lit ? 0.55f : 0.26f },
                        glm::vec4(2.0f),
                        1.4f,
                        c
                    );
                }
            }
        }

        for (int a = 0; a < 3; ++a)
        {
            const bool lit = (activeHighlight == axisParts[a]);
            const glm::vec4 col = lit ? highlightCol : baseColors[a];
            const float thick = lit ? 3.2f : 2.3f;
            NoxUI::UIVec2 endScr{};
            if (!ProjectPoint(origin + axes[a] * scale, vp, endScr))
                continue;

            DrawLine(drawList, oScr + glm::vec2(1.0f), endScr + glm::vec2(1.0f), thick + 0.8f, NoxUI::ThemeColor("GizmoShadow", { 0.0f, 0.0f, 0.0f, 0.4f }));
            DrawLine(drawList, oScr, endScr, thick, col);

            if (drawMode == ViewportGizmoMode::Translate)
            {
                const glm::vec2 dir = glm::length(endScr - oScr) > 1.0f ? glm::normalize(endScr - oScr) : glm::vec2(1, 0);
                const glm::vec2 perp(-dir.y, dir.x);
                const glm::vec2 tip = endScr + dir * 7.0f;
                const glm::vec2 base = endScr - dir * 2.0f;
                DrawLine(drawList, tip, base + perp * 4.5f, 2.2f, col);
                DrawLine(drawList, tip, base - perp * 4.5f, 2.2f, col);
                DrawLine(drawList, base + perp * 4.5f, base - perp * 4.5f, 2.0f, col);
            }
            else
            {
                drawList.AddRoundedRect(endScr - glm::vec2(4.5f), endScr + glm::vec2(4.5f), col, glm::vec4(1.5f));
            }
        }

        const bool centerLit = (activeHighlight == GizmoPart::FreeCenter);
        const glm::vec4 centerCol = centerLit ? highlightCol : NoxUI::ThemeColor("GizmoCenter", { 0.95f, 0.95f, 0.95f, 0.92f });
        if (drawMode == ViewportGizmoMode::Translate)
            DrawCircleFill(drawList, oScr, centerLit ? 5.5f : 4.2f, centerCol);
        else
            drawList.AddRoundedRect(oScr - glm::vec2(4.5f), oScr + glm::vec2(4.5f), centerCol, glm::vec4(1.5f));

        if (m_Ctx.Tools->GizmoUsing && drawMode == ViewportGizmoMode::Translate)
        {
            const bool snap = m_Ctx.Tools->SnapEnabled != Input::IsKeyDown(Key::LeftControl);
            if (snap)
            {
                DrawMeasureLine(drawList, view, proj, glm::vec3(m_Ctx.Tools->GizmoDragStart[3]),
                                origin, m_Ctx.Tools->LocationSnapWorldUnits() * 0.05f);
            }
        }
    }

    bool ViewportCanvas::HandleSplineEditPointerDown(const NoxUI::UIPointerEvent& e)
    {
        auto& tool = SplineEditTool::Get();
        if (!tool.Enabled || !m_Ctx.Selection || !m_Ctx.Camera || !m_Ctx.Render || !m_Ctx.ActiveScene || !*m_Ctx.ActiveScene)
            return false;

        Entity sel = m_Ctx.Selection->GetPrimary();
        if (!sel || (!sel.HasComponent<SplineComponent>() && !sel.HasComponent<SplineGraphComponent>()))
            return false;

        const glm::mat4 view = m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin());
        const glm::mat4 proj = m_Ctx.Camera->GetGizmoProjection();
        const glm::mat4 vp = proj * view;
        const bool ctrl = Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl);
        const bool shift = Input::IsKeyDown(Key::LeftShift) || Input::IsKeyDown(Key::RightShift);

        auto intersectPlaneWorld = [&](const glm::dvec3& planePoint, const glm::dvec3& planeNormal, glm::dvec3& outWorld) -> bool
        {
            glm::vec3 rayOrigRender{}, rayDir{};
            if (!RayFromScreen(e.Position, rayOrigRender, rayDir))
                return false;
            const glm::dvec3 ro = m_Ctx.Render->FromRenderSpace(rayOrigRender);
            const glm::dvec3 rd = glm::normalize(glm::dvec3(rayDir));
            const double denom = glm::dot(rd, planeNormal);
            if (std::abs(denom) < 1e-6)
                return false;
            const double t = glm::dot(planePoint - ro, planeNormal) / denom;
            if (t < 0.0)
                return false;
            outWorld = ro + rd * t;
            return true;
        };

        // 1. SplineComponent interactive editing
        if (sel.HasComponent<SplineComponent>() && sel.HasComponent<WorldTransformComponent>())
        {
            auto& sc = sel.GetComponent<SplineComponent>();
            sc.SyncCurveSettings();
            const glm::dmat4 worldMat = sel.GetComponent<WorldTransformComponent>().WorldMatrix;
            const glm::dmat4 invWorld = glm::inverse(worldMat);

            // Hit-test existing knots in screen space (14 px radius)
            int32_t hitKnot = -1;
            float bestDistSq = 14.0f * 14.0f;
            const auto& knots = sc.Curve.GetKnots();
            for (size_t i = 0; i < knots.size(); ++i)
            {
                const glm::vec3 renderPt = m_Ctx.Render->ToRenderSpace(glm::dvec3(worldMat * glm::dvec4(knots[i].Position, 1.0)));
                NoxUI::UIVec2 scr{};
                if (ProjectPoint(renderPt, vp, scr))
                {
                    const glm::vec2 d = scr - e.Position;
                    const float d2 = glm::dot(d, d);
                    if (d2 < bestDistSq)
                    {
                        bestDistSq = d2;
                        hitKnot = static_cast<int32_t>(i);
                    }
                }
            }

            if (hitKnot >= 0)
            {
                tool.SelectedKnot = hitKnot;
                tool.DraggingKnot = false;
                return true;
            }

            // Pick target world position on the appropriate plane
            glm::dvec3 refWorld = glm::dvec3(worldMat[3]);
            if (!knots.empty())
                refWorld = glm::dvec3(worldMat * glm::dvec4(knots.back().Position, 1.0));

            glm::dvec3 worldHit{ 0.0 };
            bool hasHit = false;
            if (sc.Dimension == SplineDimension::PlaneXY)
                hasHit = intersectPlaneWorld(glm::dvec3(worldMat[3]), glm::normalize(glm::dvec3(worldMat[2])), worldHit);
            else if (sc.Dimension == SplineDimension::PlaneXZ)
                hasHit = intersectPlaneWorld(glm::dvec3(worldMat[3]), glm::normalize(glm::dvec3(worldMat[1])), worldHit);
            else
                hasHit = PickWorldPoint(worldHit) || intersectPlaneWorld(refWorld, { 0.0, 1.0, 0.0 }, worldHit);

            if (!hasHit)
                return false;

            if (m_Ctx.Tools && m_Ctx.Tools->SnapEnabled)
                worldHit = m_Ctx.Tools->SnapLocation(worldHit);

            glm::dvec3 localHit = glm::dvec3(invWorld * glm::dvec4(worldHit, 1.0));
            if (sc.Dimension == SplineDimension::PlaneXY) localHit.z = 0.0;
            else if (sc.Dimension == SplineDimension::PlaneXZ) localHit.y = 0.0;

            if (ctrl && sc.Curve.GetKnotCount() >= 2)
            {
                // Insert knot at closest point on existing curve
                const SplineClosestHit closest = sc.Curve.FindClosestPoint(localHit);
                const size_t insertIdx = std::min<size_t>(static_cast<size_t>(closest.Param.Segment) + 1, sc.Curve.GetKnotCount());
                SplineKnot nk;
                nk.Position = closest.Position;
                nk.Mode = SplineKnotMode::AutoSmooth;
                sc.Curve.InsertKnot(insertIdx, nk);
                tool.SelectedKnot = static_cast<int32_t>(insertIdx);
            }
            else
            {
                SplineKnot nk;
                nk.Position = localHit;
                nk.Mode = SplineKnotMode::AutoSmooth;
                sc.Curve.AddKnot(nk);
                tool.SelectedKnot = static_cast<int32_t>(sc.Curve.GetKnotCount() - 1);
            }
            if (m_Ctx.OnSceneMutated)
                m_Ctx.OnSceneMutated();
            return true;
        }

        // 2. SplineGraphComponent interactive node/edge authoring
        if (sel.HasComponent<SplineGraphComponent>())
        {
            auto& sg = sel.GetComponent<SplineGraphComponent>();
            sg.SyncGraphSettings();
            if (!sg.Graph)
                return false;

            // Hit-test existing graph nodes in screen space
            SplineGraphNodeId hitNode{};
            float bestDistSq = 15.0f * 15.0f;
            sg.Graph->ForEachNode([&](const SplineGraphNode& node)
            {
                NoxUI::UIVec2 scr{};
                if (ProjectPoint(m_Ctx.Render->ToRenderSpace(node.Position), vp, scr))
                {
                    const glm::vec2 d = scr - e.Position;
                    const float d2 = glm::dot(d, d);
                    if (d2 < bestDistSq)
                    {
                        bestDistSq = d2;
                        hitNode = node.Id;
                    }
                }
            });

            if (hitNode.IsValid())
            {
                if (tool.AutoConnectNewNodes && tool.SelectedGraphNode.IsValid() &&
                    tool.SelectedGraphNode != hitNode && sg.Graph->IsValidNode(tool.SelectedGraphNode))
                {
                    const SplineGraphNode* a = sg.Graph->GetNode(tool.SelectedGraphNode);
                    const SplineGraphNode* b = sg.Graph->GetNode(hitNode);
                    if (a && b)
                    {
                        const glm::dvec3 diff = b->Position - a->Position;
                        const glm::vec3 dir = (glm::length(diff) > 1e-4) ? glm::normalize(glm::vec3(diff)) : glm::vec3(0.0f, 0.0f, 1.0f);
                        const SplineCurve curve = SplineCurve::BuildSmoothConnect(a->Position, dir, b->Position, dir, sg.Dimension);
                        sg.Graph->ConnectNodes(tool.SelectedGraphNode, hitNode, curve);
                        if (m_Ctx.OnSceneMutated)
                            m_Ctx.OnSceneMutated();
                    }
                }
                tool.SelectedGraphNode = hitNode;
                return true;
            }

            // Pick target world position
            glm::dvec3 refPos{ 0.0 };
            if (tool.SelectedGraphNode.IsValid())
                if (const SplineGraphNode* n = sg.Graph->GetNode(tool.SelectedGraphNode))
                    refPos = n->Position;

            glm::dvec3 worldHit{ 0.0 };
            bool hasHit = false;
            if (sg.Dimension == SplineDimension::PlaneXY)
                hasHit = intersectPlaneWorld({ 0.0, 0.0, refPos.z }, { 0.0, 0.0, 1.0 }, worldHit);
            else if (sg.Dimension == SplineDimension::PlaneXZ)
                hasHit = intersectPlaneWorld({ 0.0, refPos.y, 0.0 }, { 0.0, 1.0, 0.0 }, worldHit);
            else
                hasHit = PickWorldPoint(worldHit) || intersectPlaneWorld(refPos, { 0.0, 1.0, 0.0 }, worldHit);

            if (!hasHit)
                return false;
            if (m_Ctx.Tools && m_Ctx.Tools->SnapEnabled)
                worldHit = m_Ctx.Tools->SnapLocation(worldHit);

            if (ctrl)
            {
                // Split nearest edge via exact de Casteljau subdivision
                if (const auto snap = sg.Graph->FindNearestPoint(worldHit, WorldUnits::FromMeters(2.0f)))
                {
                    const auto split = sg.Graph->SplitEdge(snap->Edge, snap->DistanceAlongEdge);
                    if (split.Success)
                    {
                        tool.SelectedGraphNode = split.NewNode;
                        if (m_Ctx.OnSceneMutated)
                            m_Ctx.OnSceneMutated();
                        return true;
                    }
                }
            }

            const SplineGraphNodeId newNode = sg.Graph->AddNode(worldHit);
            if (tool.AutoConnectNewNodes && tool.SelectedGraphNode.IsValid() && sg.Graph->IsValidNode(tool.SelectedGraphNode))
            {
                const SplineGraphNode* a = sg.Graph->GetNode(tool.SelectedGraphNode);
                const SplineGraphNode* b = sg.Graph->GetNode(newNode);
                if (a && b)
                {
                    const glm::dvec3 diff = b->Position - a->Position;
                    const glm::vec3 dir = (glm::length(diff) > 1e-4) ? glm::normalize(glm::vec3(diff)) : glm::vec3(0.0f, 0.0f, 1.0f);
                    const SplineCurve curve = SplineCurve::BuildSmoothConnect(a->Position, dir, b->Position, dir, sg.Dimension);
                    sg.Graph->ConnectNodes(tool.SelectedGraphNode, newNode, curve);
                }
            }
            tool.SelectedGraphNode = newNode;
            if (m_Ctx.OnSceneMutated)
                m_Ctx.OnSceneMutated();
            return true;
        }
        return false;
    }

    bool ViewportCanvas::HandleSplineEditPointerMove(const NoxUI::UIPointerEvent& e)
    {
        auto& tool = SplineEditTool::Get();
        if (!tool.Enabled || !m_Ctx.Selection || !m_Ctx.Camera || !m_Ctx.Render || !m_Ctx.ActiveScene || !*m_Ctx.ActiveScene)
            return false;

        Entity sel = m_Ctx.Selection->GetPrimary();
        if (!sel)
            return false;

        const glm::mat4 view = m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin());
        const glm::mat4 proj = m_Ctx.Camera->GetGizmoProjection();
        const glm::mat4 vp = proj * view;

        if (tool.DraggingKnot && sel.HasComponent<SplineComponent>() && sel.HasComponent<WorldTransformComponent>())
        {
            auto& sc = sel.GetComponent<SplineComponent>();
            if (tool.SelectedKnot < 0 || static_cast<size_t>(tool.SelectedKnot) >= sc.Curve.GetKnotCount())
            {
                tool.DraggingKnot = false;
                return false;
            }
            const glm::dmat4 worldMat = sel.GetComponent<WorldTransformComponent>().WorldMatrix;
            const glm::dmat4 invWorld = glm::inverse(worldMat);
            SplineKnot knot = sc.Curve.GetKnots()[static_cast<size_t>(tool.SelectedKnot)];
            const glm::dvec3 knotWorld = glm::dvec3(worldMat * glm::dvec4(knot.Position, 1.0));

            glm::dvec3 planeNormal{ 0.0, 1.0, 0.0 };
            if (sc.Dimension == SplineDimension::PlaneXY)
                planeNormal = glm::normalize(glm::dvec3(worldMat[2]));
            else if (sc.Dimension == SplineDimension::PlaneXZ)
                planeNormal = glm::normalize(glm::dvec3(worldMat[1]));
            else if (Input::IsKeyDown(Key::LeftShift) || Input::IsKeyDown(Key::RightShift))
                planeNormal = glm::normalize(glm::dvec3(-glm::inverse(view)[2])); // Shift+Drag lifts vertically in 3D!

            glm::vec3 rayOrigRender{}, rayDir{};
            if (RayFromScreen(e.Position, rayOrigRender, rayDir))
            {
                const glm::dvec3 ro = m_Ctx.Render->FromRenderSpace(rayOrigRender);
                const glm::dvec3 rd = glm::normalize(glm::dvec3(rayDir));
                const double denom = glm::dot(rd, planeNormal);
                if (std::abs(denom) > 1e-6)
                {
                    const double t = glm::dot(knotWorld - ro, planeNormal) / denom;
                    if (t >= 0.0)
                    {
                        glm::dvec3 hitWorld = ro + rd * t;
                        if (m_Ctx.Tools && m_Ctx.Tools->SnapEnabled)
                            hitWorld = m_Ctx.Tools->SnapLocation(hitWorld);
                        glm::dvec3 localPos = glm::dvec3(invWorld * glm::dvec4(hitWorld, 1.0));
                        if (sc.Dimension == SplineDimension::PlaneXY) localPos.z = 0.0;
                        else if (sc.Dimension == SplineDimension::PlaneXZ) localPos.y = 0.0;
                        knot.Position = localPos;
                        sc.Curve.SetKnot(static_cast<size_t>(tool.SelectedKnot), knot);
                    }
                }
            }
            return true;
        }

        // Update hover feedback for knots / graph nodes
        tool.HoveredKnot = -1;
        tool.HoveredGraphNode = {};
        if (sel.HasComponent<SplineComponent>() && sel.HasComponent<WorldTransformComponent>())
        {
            const auto& sc = sel.GetComponent<SplineComponent>();
            const glm::dmat4 worldMat = sel.GetComponent<WorldTransformComponent>().WorldMatrix;
            float bestD2 = 14.0f * 14.0f;
            const auto& knots = sc.Curve.GetKnots();
            for (size_t i = 0; i < knots.size(); ++i)
            {
                NoxUI::UIVec2 scr{};
                if (ProjectPoint(m_Ctx.Render->ToRenderSpace(glm::dvec3(worldMat * glm::dvec4(knots[i].Position, 1.0))), vp, scr))
                {
                    const float d2 = glm::dot(scr - e.Position, scr - e.Position);
                    if (d2 < bestD2)
                    {
                        bestD2 = d2;
                        tool.HoveredKnot = static_cast<int32_t>(i);
                    }
                }
            }
        }
        else if (sel.HasComponent<SplineGraphComponent>())
        {
            const auto& sg = sel.GetComponent<SplineGraphComponent>();
            if (sg.Graph)
            {
                float bestD2 = 15.0f * 15.0f;
                sg.Graph->ForEachNode([&](const SplineGraphNode& node)
                {
                    NoxUI::UIVec2 scr{};
                    if (ProjectPoint(m_Ctx.Render->ToRenderSpace(node.Position), vp, scr))
                    {
                        const float d2 = glm::dot(scr - e.Position, scr - e.Position);
                        if (d2 < bestD2)
                        {
                            bestD2 = d2;
                            tool.HoveredGraphNode = node.Id;
                        }
                    }
                });
            }
        }
        return false;
    }

    bool ViewportCanvas::HandleSplineEditPointerUp(const NoxUI::UIPointerEvent&)
    {
        auto& tool = SplineEditTool::Get();
        if (tool.DraggingKnot)
        {
            tool.DraggingKnot = false;
            if (m_Ctx.OnSceneMutated)
                m_Ctx.OnSceneMutated();
            return true;
        }
        return false;
    }

    void ViewportCanvas::DrawSplineEditOverlay(NoxUI::UIDrawList& drawList) const
    {
        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        if (isPlay || !m_Ctx.Selection || !m_Ctx.Camera || !m_Ctx.Render)
            return;

        Entity sel = m_Ctx.Selection->GetPrimary();
        if (!sel || (!sel.HasComponent<SplineComponent>() && !sel.HasComponent<SplineGraphComponent>()))
            return;

        const auto& tool = SplineEditTool::Get();
        const glm::mat4 view = m_Ctx.Camera->GetGizmoView(m_Ctx.Render->GetRenderOrigin());
        const glm::mat4 proj = m_Ctx.Camera->GetGizmoProjection();
        const glm::mat4 vp = proj * view;

        // Top-left mode banner when Spline Edit Mode is active
        if (tool.Enabled)
        {
            const NoxUI::UIRect& b = GetBounds();
            const std::string banner = sel.HasComponent<SplineGraphComponent>()
                ? "SPLINE GRAPH EDIT  |  Click: Add & Connect Node  |  Drag XYZ Gizmo: Move Node  |  Ctrl+Click Edge: Split  |  Del: Delete Node"
                : "SPLINE EDIT  |  Click: Append Knot  |  Click Knot + Drag XYZ Gizmo: Move 3D  |  Ctrl+Click Curve: Insert  |  Del: Delete Knot";
            const NoxUI::UIVec2 sz = NoxUI::UILabel::MeasureText(banner, nullptr, 12.5f);
            const glm::vec2 boxMin(b.Min.x + 12.0f, b.Min.y + 44.0f);
            const glm::vec2 boxMax(boxMin.x + sz.x + 14.0f, boxMin.y + sz.y + 8.0f);
            drawList.AddRoundedRect(boxMin, boxMax, { 0.08f, 0.14f, 0.22f, 0.86f }, glm::vec4(4.0f), 1.2f, { 0.25f, 0.85f, 1.0f, 0.9f });
            drawList.AddText(banner, nullptr, boxMin + glm::vec2(7.0f, 4.0f), 12.5f, { 0.92f, 0.97f, 1.0f, 1.0f });
        }

        // Draw crisp screen-space knot handles & indices for selected SplineComponent
        if (sel.HasComponent<SplineComponent>() && sel.HasComponent<WorldTransformComponent>())
        {
            const auto& sc = sel.GetComponent<SplineComponent>();
            const glm::dmat4 worldMat = sel.GetComponent<WorldTransformComponent>().WorldMatrix;
            const auto& knots = sc.Curve.GetKnots();
            for (size_t i = 0; i < knots.size(); ++i)
            {
                NoxUI::UIVec2 scr{};
                if (!ProjectPoint(m_Ctx.Render->ToRenderSpace(glm::dvec3(worldMat * glm::dvec4(knots[i].Position, 1.0))), vp, scr))
                    continue;
                const bool isSel = (tool.SelectedKnot == static_cast<int32_t>(i));
                const bool isHov = (tool.HoveredKnot == static_cast<int32_t>(i));
                const float r = isSel ? 7.0f : (isHov ? 6.5f : 5.0f);
                const glm::vec4 fill = isSel ? glm::vec4(1.0f, 0.72f, 0.12f, 1.0f)
                                             : (isHov ? glm::vec4(1.0f, 1.0f, 1.0f, 1.0f) : glm::vec4(0.25f, 0.88f, 1.0f, 0.92f));
                drawList.AddRoundedRect(scr - glm::vec2(r), scr + glm::vec2(r), fill, glm::vec4(r * 0.4f), 1.4f, { 0.05f, 0.05f, 0.08f, 0.95f });
                if (tool.Enabled || isSel)
                    drawList.AddText(std::to_string(i), nullptr, scr + glm::vec2(r + 3.0f, -6.0f), 11.5f, { 1.0f, 0.96f, 0.85f, 0.95f });
            }
        }

        // Draw crisp screen-space junction circles for selected SplineGraphComponent
        if (sel.HasComponent<SplineGraphComponent>())
        {
            const auto& sg = sel.GetComponent<SplineGraphComponent>();
            if (sg.Graph)
            {
                sg.Graph->ForEachNode([&](const SplineGraphNode& node)
                {
                    NoxUI::UIVec2 scr{};
                    if (!ProjectPoint(m_Ctx.Render->ToRenderSpace(node.Position), vp, scr))
                        return;
                    const bool isSel = (tool.SelectedGraphNode == node.Id);
                    const bool isHov = (tool.HoveredGraphNode == node.Id);
                    const float r = isSel ? 7.5f : (isHov ? 6.5f : 5.0f);
                    const glm::vec4 fill = isSel ? glm::vec4(1.0f, 0.78f, 0.15f, 1.0f)
                                                 : (isHov ? glm::vec4(1.0f, 1.0f, 1.0f, 1.0f) : glm::vec4(0.95f, 0.65f, 0.22f, 0.92f));
                    drawList.AddRoundedRect(scr - glm::vec2(r), scr + glm::vec2(r), fill, glm::vec4(r), 1.4f, { 0.05f, 0.05f, 0.08f, 0.95f });
                });
            }
        }
    }

    void ViewportCanvas::DrawAxisIndicator(NoxUI::UIDrawList& drawList) const
    {
        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        if (!m_Ctx.Camera || isPlay)
            return;
        const NoxUI::UIRect& b = GetBounds();
        if (b.Width() < 90.0f || b.Height() < 90.0f)
            return;

        const glm::mat3 view(m_Ctx.Camera->GetGizmoView(m_Ctx.Camera->GetPosition()));
        const glm::vec2 center(b.Min.x + 40.0f, b.Max.y - 40.0f);
        constexpr float kLength = 24.0f;
        constexpr float kLabelRadius = 9.0f;

        struct AxisDraw
        {
            int Index;
            glm::vec3 InView;
            glm::vec4 Color;
            const char* Name;
        };
        AxisDraw axes[3] = {
            { 0, view * glm::vec3(1, 0, 0), NoxUI::ThemeColor("AxisIndicatorX", { 0.886f, 0.290f, 0.290f, 1.0f }), "X" },
            { 1, view * glm::vec3(0, 1, 0), NoxUI::ThemeColor("AxisIndicatorY", { 0.431f, 0.769f, 0.282f, 1.0f }), "Y" },
            { 2, view * glm::vec3(0, 0, 1), NoxUI::ThemeColor("AxisIndicatorZ", { 0.290f, 0.525f, 0.910f, 1.0f }), "Z" }
        };
        std::sort(std::begin(axes), std::end(axes), [](const AxisDraw& a, const AxisDraw& c) { return a.InView.z < c.InView.z; });

        for (const AxisDraw& ax : axes)
        {
            const glm::vec2 end(center.x + ax.InView.x * kLength, center.y - ax.InView.y * kLength);
            const bool isHovered = (ax.Index == m_HoveredAxisIdx);
            DrawLine(drawList, center + glm::vec2(1.0f), end + glm::vec2(1.0f), 2.0f, NoxUI::ThemeColor("AxisIndicatorShadow", { 0.0f, 0.0f, 0.0f, 0.43f }));
            DrawLine(drawList, center, end, 2.0f, ax.Color);

            if (isHovered)
                DrawCircleFill(drawList, end, kLabelRadius, ax.Color);
            else
                DrawCircleFill(drawList, end, kLabelRadius - 1.5f, NoxUI::ThemeColor("AxisIndicatorLabelBackground", { 0.078f, 0.078f, 0.086f, 0.67f }));

            constexpr float fontSize = 13.0f;
            const NoxUI::UIVec2 tSize = NoxUI::UILabel::MeasureText(ax.Name, nullptr, fontSize);
            drawList.AddText(ax.Name, nullptr, { end.x - tSize.x * 0.5f, end.y - tSize.y * 0.5f }, fontSize,
                             isHovered ? glm::vec4(1.0f) : ax.Color);
        }

        if (m_Ctx.ShowCameraPositionFn && m_Ctx.ShowCameraPositionFn())
        {
            const glm::dvec3 pos = m_Ctx.Camera->GetPosition();
            const double meters = static_cast<double>(WorldUnits::ToMeters(1.0f));
            char text[160];
            std::snprintf(text, sizeof(text), "X %.0f  Y %.0f  Z %.0f  (%.1f, %.1f, %.1f m)",
                          pos.x, pos.y, pos.z, pos.x * meters, pos.y * meters, pos.z * meters);
            constexpr float fontSize = 13.0f;
            const NoxUI::UIVec2 size = NoxUI::UILabel::MeasureText(text, nullptr, fontSize);
            const glm::vec2 textPos(center.x + kLength + 22.0f, b.Max.y - 24.0f);
            drawList.AddRoundedRect({ textPos.x - 5.0f, textPos.y - 3.0f }, { textPos.x + size.x + 5.0f, textPos.y + size.y + 3.0f },
                                    NoxUI::ThemeColor("AxisIndicatorLabelBackground", { 0.078f, 0.078f, 0.086f, 0.67f }), glm::vec4(3.0f));
            drawList.AddText(text, nullptr, textPos, fontSize, NoxUI::ThemeColor("AxisIndicatorLabelText", { 0.88f, 0.88f, 0.88f, 1.0f }));
        }
    }

    namespace
    {
        struct ProjectedSceneIcon
        {
            Entity EntityHandle{};
            const char* IconName = nullptr;
            std::string Label;
            NoxUI::UIVec2 Screen{};
            float ClipW = 0.0f;
            float DistanceMeters = 0.0f;
            glm::vec4 Color{ 0.90f, 0.93f, 0.98f, 1.0f };
        };

        void CollectProjectedSceneIcons(const ViewportCanvas::Context& ctx, const NoxUI::UIRect& bounds,
                                        std::vector<ProjectedSceneIcon>& out)
        {
            if (!ctx.ActiveScene || !*ctx.ActiveScene || !ctx.Camera || !ctx.Render)
                return;
            Scene& scene = **ctx.ActiveScene;
            const glm::mat4 vp = ctx.Camera->GetGizmoProjection() * ctx.Camera->GetGizmoView(ctx.Render->GetRenderOrigin());
            const glm::vec3 eyeRender = ctx.Render->ToRenderSpace(ctx.Camera->GetPosition());

            auto project = [&](const glm::vec3& renderPt, NoxUI::UIVec2& outScr, float& outClipW) -> bool
            {
                const glm::vec4 clip = vp * glm::vec4(renderPt, 1.0f);
                if (clip.w <= 1e-4f)
                    return false;
                const glm::vec3 ndc = glm::vec3(clip) / clip.w;
                if (ndc.x < -1.1f || ndc.x > 1.1f || ndc.y < -1.1f || ndc.y > 1.1f)
                    return false;
                outScr = {
                    bounds.Min.x + (ndc.x * 0.5f + 0.5f) * bounds.Width(),
                    bounds.Min.y + (0.5f - ndc.y * 0.5f) * bounds.Height()
                };
                outClipW = clip.w;
                return true;
            };

            auto softLightColor = [](const glm::vec3& rgb, float intensity) -> glm::vec4
            {
                if (intensity <= 1e-4f)
                    return { 0.55f, 0.60f, 0.68f, 0.72f };
                const glm::vec3 c = glm::clamp(rgb, glm::vec3(0.0f), glm::vec3(1.0f));
                return glm::vec4(glm::mix(c, glm::vec3(0.95f, 0.97f, 1.0f), 0.30f), 0.96f);
            };

            // Determine whether the active directional sun is below the horizon (for Sky day vs night icon).
            bool sunBelowHorizon = false;
            {
                auto dirs = scene.GetAllEntitiesWith<WorldTransformComponent, DirectionalLightComponent>();
                for (auto e : dirs)
                {
                    if (!scene.IsActiveInHierarchy(e))
                        continue;
                    const auto& wtc = dirs.get<WorldTransformComponent>(e);
                    const glm::vec3 lightFwd = glm::normalize(-glm::vec3(wtc.WorldMatrix[2]));
                    // Light travels along -Z; if lightFwd.y > 0.04, the sun is below the horizon shining upward.
                    sunBelowHorizon = (lightFwd.y > 0.04f);
                    break;
                }
            }

            auto tagOf = [&](Entity e, const char* typeLabel) -> std::string
            {
                if (e.HasComponent<TagComponent>() && !e.GetComponent<TagComponent>().Tag.empty())
                    return e.GetComponent<TagComponent>().Tag + " (" + typeLabel + ")";
                return typeLabel;
            };

            auto tryAdd = [&](entt::entity raw, const glm::dmat4& worldMat, const char* icon, const char* typeLabel,
                              const glm::vec4& color, float minDistMeters = 0.0f)
            {
                const glm::vec3 pos = ctx.Render->ToRenderSpace(glm::dvec3(worldMat[3]));
                const float distM = WorldUnits::ToMeters(glm::length(pos - eyeRender));
                if (distM < minDistMeters)
                    return;
                NoxUI::UIVec2 scr{};
                float clipW = 0.0f;
                if (!project(pos, scr, clipW))
                    return;
                Entity ent(raw, &scene);
                out.push_back(ProjectedSceneIcon{ ent, icon, tagOf(ent, typeLabel), scr, clipW, distM, color });
            };

            auto dirView = scene.GetAllEntitiesWith<WorldTransformComponent, DirectionalLightComponent>();
            for (auto e : dirView)
            {
                if (!scene.IsShownInEditor(e)) continue;
                const auto& [wtc, l] = dirView.get<WorldTransformComponent, DirectionalLightComponent>(e);
                tryAdd(e, wtc.WorldMatrix, l.Intensity > 1e-4f ? "lucide:sun" : "lucide:sun-dim", "Directional Light",
                       softLightColor(l.Color, l.Intensity));
            }

            for (auto e : scene.GetAllEntitiesWith<WorldTransformComponent, Light2DComponent>())
                if (Entity light(e, &scene); scene.IsShownInEditor(e))
                    tryAdd(e, light.GetComponent<WorldTransformComponent>().WorldMatrix, "lucide:lightbulb", "Light 2D",
                           softLightColor(light.GetComponent<Light2DComponent>().Color, light.GetComponent<Light2DComponent>().Energy));
            for (auto e : scene.GetAllEntitiesWith<WorldTransformComponent, Particles2DComponent>())
                if (Entity particles(e, &scene); scene.IsShownInEditor(e))
                    tryAdd(e, particles.GetComponent<WorldTransformComponent>().WorldMatrix, "lucide:sparkles", "Particles 2D", { 0.95f, 0.75f, 0.45f, 0.96f });

            auto ptView = scene.GetAllEntitiesWith<WorldTransformComponent, PointLightComponent>();
            for (auto e : ptView)
            {
                if (!scene.IsShownInEditor(e)) continue;
                const auto& [wtc, l] = ptView.get<WorldTransformComponent, PointLightComponent>(e);
                tryAdd(e, wtc.WorldMatrix, l.Intensity > 1e-4f ? "lucide:lightbulb" : "lucide:lightbulb-off", "Point Light",
                       softLightColor(l.Color, l.Intensity));
            }

            auto spView = scene.GetAllEntitiesWith<WorldTransformComponent, SpotLightComponent>();
            for (auto e : spView)
            {
                if (!scene.IsShownInEditor(e)) continue;
                const auto& [wtc, l] = spView.get<WorldTransformComponent, SpotLightComponent>(e);
                tryAdd(e, wtc.WorldMatrix, l.Intensity > 1e-4f ? "lucide:flashlight" : "lucide:flashlight-off", "Spot Light",
                       softLightColor(l.Color, l.Intensity));
            }

            auto rcView = scene.GetAllEntitiesWith<WorldTransformComponent, RectLightComponent>();
            for (auto e : rcView)
            {
                if (!scene.IsShownInEditor(e)) continue;
                const auto& [wtc, l] = rcView.get<WorldTransformComponent, RectLightComponent>(e);
                tryAdd(e, wtc.WorldMatrix, "lucide:rectangle-horizontal", "Rect Light",
                       softLightColor(l.Color, l.Intensity));
            }

            auto dcView = scene.GetAllEntitiesWith<WorldTransformComponent, DiscLightComponent>();
            for (auto e : dcView)
            {
                if (!scene.IsShownInEditor(e)) continue;
                const auto& [wtc, l] = dcView.get<WorldTransformComponent, DiscLightComponent>(e);
                tryAdd(e, wtc.WorldMatrix, l.Intensity > 1e-4f ? "lucide:circle-dot" : "lucide:circle-off", "Disc Light",
                       softLightColor(l.Color, l.Intensity));
            }

            auto envView = scene.GetAllEntitiesWith<WorldTransformComponent, EnvironmentLightComponent>();
            for (auto e : envView)
            {
                if (!scene.IsShownInEditor(e)) continue;
                const auto& [wtc, env] = envView.get<WorldTransformComponent, EnvironmentLightComponent>(e);
                const char* icon = !env.Enabled ? "lucide:cloud-off"
                                 : (env.Source == EnvironmentSource::Texture ? "lucide:globe"
                                 : (sunBelowHorizon ? "lucide:moon-star" : "lucide:cloud-sun"));
                const glm::vec4 col = !env.Enabled ? glm::vec4(0.55f, 0.60f, 0.68f, 0.70f)
                                                   : (sunBelowHorizon ? glm::vec4(0.74f, 0.85f, 1.0f, 0.95f) : glm::vec4(0.86f, 0.93f, 1.0f, 0.95f));
                tryAdd(e, wtc.WorldMatrix, icon, "Environment Light", col);
            }

            auto probeView = scene.GetAllEntitiesWith<WorldTransformComponent, ReflectionProbeComponent>();
            for (auto e : probeView)
            {
                if (!scene.IsShownInEditor(e)) continue;
                const auto& wtc = probeView.get<WorldTransformComponent>(e);
                tryAdd(e, wtc.WorldMatrix, "lucide:globe", "Reflection Probe", { 0.56f, 0.86f, 1.0f, 0.92f });
            }

            auto irrView = scene.GetAllEntitiesWith<WorldTransformComponent, IrradianceVolumeComponent>();
            for (auto e : irrView)
            {
                if (!scene.IsShownInEditor(e)) continue;
                const auto& wtc = irrView.get<WorldTransformComponent>(e);
                tryAdd(e, wtc.WorldMatrix, "lucide:grid-3x3", "Irradiance Volume", { 1.0f, 0.80f, 0.44f, 0.92f });
            }

            // Show a flat camera icon only from farther away (up close the UE5 3D cinema camera mesh itself is clean & clickable).
            auto camView = scene.GetAllEntitiesWith<WorldTransformComponent, CameraComponent>();
            for (auto e : camView)
            {
                if (!scene.IsShownInEditor(e)) continue;
                const auto& wtc = camView.get<WorldTransformComponent>(e);
                tryAdd(e, wtc.WorldMatrix, "lucide:video", "Camera", { 0.84f, 0.89f, 0.98f, 0.92f }, 6.0f);
            }

            // Sort back-to-front so closer icons draw on top.
            std::sort(out.begin(), out.end(), [](const ProjectedSceneIcon& a, const ProjectedSceneIcon& b)
            {
                return a.ClipW > b.ClipW;
            });
        }
    }

    Entity ViewportCanvas::HitTestSceneIcon(const NoxUI::UIVec2& mousePos, std::string* outLabel) const
    {
        std::vector<ProjectedSceneIcon> icons;
        CollectProjectedSceneIcons(m_Ctx, GetBounds(), icons);
        // Iterate front-to-back (reverse of back-to-front draw order)
        constexpr float kHitRadiusSq = 15.0f * 15.0f;
        for (auto it = icons.rbegin(); it != icons.rend(); ++it)
        {
            const NoxUI::UIVec2 d = mousePos - it->Screen;
            if (d.x * d.x + d.y * d.y <= kHitRadiusSq)
            {
                if (outLabel)
                    *outLabel = it->Label;
                return it->EntityHandle;
            }
        }
        return {};
    }

    void ViewportCanvas::DrawSceneIconsOverlay(NoxUI::UIDrawList& drawList) const
    {
        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        if (isPlay || !m_Ctx.Tools || !m_Ctx.Tools->ShowLightGizmos)
            return;

        std::vector<ProjectedSceneIcon> icons;
        CollectProjectedSceneIcons(m_Ctx, GetBounds(), icons);
        if (icons.empty())
            return;

        const glm::vec4 accent = NoxUI::ThemeColor("Accent", { 0.259f, 0.529f, 0.961f, 1.0f });
        auto& svg = NoxUI::UISvgIcons::Get();

        for (const ProjectedSceneIcon& ic : icons)
        {
            if (!ic.IconName)
                continue;
            const bool isSel = m_Ctx.Selection && m_Ctx.Selection->Contains(ic.EntityHandle);
            const bool isHov = (m_HoveredSceneIcon && m_HoveredSceneIcon == ic.EntityHandle);

            // Fade smoothly if the editor camera flies right up to the icon so it never obscures work.
            const float nearFade = std::clamp((ic.DistanceMeters - 0.35f) / 0.65f, 0.0f, 1.0f);
            if (nearFade <= 0.02f)
                continue;

            const float sz = (isSel || isHov) ? 24.0f : 20.0f;
            const glm::vec2 half(sz * 0.5f);
            const glm::vec2 pMin = ic.Screen - half;
            const glm::vec2 pMax = ic.Screen + half;

            glm::vec4 col = isSel ? accent : ic.Color;
            if (isHov && !isSel)
                col = glm::mix(col, glm::vec4(1.0f, 1.0f, 1.0f, 1.0f), 0.45f);
            col.a *= nearFade;

            // Pure flat floating Lucide icon (no background circle): subtle 1px dark drop shadow keeps strokes crisp on bright skies.
            // Keep identical strokeWidth on both draws so UISvgIcons caches the rasterized texture once instead of re-uploading per frame.
            svg.Draw(drawList, ic.IconName, pMin + glm::vec2(1.0f, 1.0f), pMax + glm::vec2(1.0f, 1.0f),
                     { 0.0f, 0.0f, 0.0f, 0.60f * col.a }, 2.0f);
            svg.Draw(drawList, ic.IconName, pMin, pMax, col, 2.0f);
        }
    }

    void ViewportCanvas::DrawCameraPreviewPiP(NoxUI::UIDrawList& drawList) const
    {
        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();
        if (isPlay || !m_Ctx.Render || !m_Ctx.Selection)
            return;

        Entity sel = m_Ctx.Selection->GetPrimary();
        if (!sel || !sel.HasComponent<CameraComponent>())
            return;

        Texture2D* tex = m_Ctx.Render->GetExtraViewTexture(Renderer::CameraPreviewView);
        if (!tex)
            return;

        const NoxUI::UIRect& b = GetBounds();
        if (b.Width() < 340.0f || b.Height() < 240.0f)
            return;

        const float imgW = std::clamp(b.Width() * 0.24f, 224.0f, 352.0f);
        const float imgH = std::round(imgW * (9.0f / 16.0f));
        constexpr float kHeaderH = 24.0f;
        constexpr float kMargin = 14.0f;

        const glm::vec2 cardMax(b.Max.x - kMargin, b.Max.y - kMargin);
        const glm::vec2 cardMin(cardMax.x - imgW, cardMax.y - imgH - kHeaderH);
        const glm::vec2 imgMin(cardMin.x + 1.0f, cardMin.y + kHeaderH);
        const glm::vec2 imgMax(cardMax.x - 1.0f, cardMax.y - 1.0f);

        const glm::vec4 surface = NoxUI::ThemeColor("Surface", { 0.11f, 0.13f, 0.18f, 0.96f });
        const glm::vec4 accent = NoxUI::ThemeColor("Accent", { 0.259f, 0.529f, 0.961f, 1.0f });
        const glm::vec4 textCol = NoxUI::ThemeColor("Text", { 0.90f, 0.93f, 0.98f, 1.0f });
        const glm::vec4 mutedCol = NoxUI::ThemeColor("TextMuted", { 0.62f, 0.67f, 0.76f, 1.0f });

        // Flat NoxEditor card frame + crisp 1px cobalt accent border (no glow).
        drawList.AddRoundedRect(cardMin, cardMax, surface, glm::vec4(4.0f), 1.0f, accent,
                                { 0.0f, 0.0f, 0.0f, 0.35f }, { 0.0f, 2.0f }, 8.0f);

        // Header bar: video icon + Camera name + FOV / Ortho info
        const glm::vec2 iconMin(cardMin.x + 7.0f, cardMin.y + 5.0f);
        NoxUI::UISvgIcons::Get().Draw(drawList, "lucide:video", iconMin, iconMin + glm::vec2(14.0f), accent, 2.0f);

        std::string title = sel.HasComponent<TagComponent>() ? sel.GetComponent<TagComponent>().Tag : "Camera";
        const auto& cam = sel.GetComponent<CameraComponent>().Camera;
        char meta[32];
        if (cam.GetProjectionType() == SceneCamera::ProjectionType::Orthographic)
            std::snprintf(meta, sizeof(meta), "Ortho %.1f", cam.GetOrthographicSize());
        else
            std::snprintf(meta, sizeof(meta), "%.0f deg", glm::degrees(cam.GetPerspectiveVerticalFOV()));

        drawList.AddText(title, nullptr, { cardMin.x + 26.0f, cardMin.y + 5.5f }, 12.0f, textCol);
        const NoxUI::UIVec2 metaSz = NoxUI::UILabel::MeasureText(meta, nullptr, 11.5f);
        drawList.AddText(meta, nullptr, { cardMax.x - metaSz.x - 8.0f, cardMin.y + 6.0f }, 11.5f, mutedCol);

        // Live rendered camera texture
        drawList.AddTexturedQuad(imgMin, imgMax, tex->GetDescriptorIndexSlot(),
                                 { 0.0f, 0.0f }, { 1.0f, 1.0f }, glm::vec4(1.0f),
                                 { 0.0f, 0.0f, 3.0f, 3.0f });
    }

    void ViewportCanvas::DrawSunRotationOverlay(NoxUI::UIDrawList& drawList) const
    {
        if (!m_SunRotateActive)
            return;

        const NoxUI::UIRect& b = GetBounds();
        const float elevDeg = glm::degrees(m_SunRotateElevation);
        float azimDeg = std::fmod(glm::degrees(m_SunRotateAzimuth), 360.0f);
        if (azimDeg < 0.0f)
            azimDeg += 360.0f;

        const char* phase = elevDeg < -6.0f ? "Night"
                          : elevDeg < 2.0f  ? "Twilight"
                          : elevDeg < 16.0f ? "Golden Hour"
                                            : "Daylight";

        char label[128];
        std::snprintf(label, sizeof(label), "Sun  El %.0f deg  Az %.0f deg  (%s)", elevDeg, azimDeg, phase);

        const float pillW = 264.0f;
        const float pillH = 26.0f;
        const float x0 = b.Min.x + (b.Width() - pillW) * 0.5f;
        const float y0 = b.Min.y + 44.0f;
        const glm::vec4 bg = { 0.07f, 0.08f, 0.11f, 0.86f };
        const glm::vec4 accent = elevDeg < 0.0f ? glm::vec4(0.55f, 0.72f, 1.0f, 0.95f)
                                                : glm::vec4(1.0f, 0.78f, 0.34f, 0.95f);
        drawList.AddRoundedRect({ x0, y0 }, { x0 + pillW, y0 + pillH }, bg, glm::vec4(13.0f), 1.0f, accent);
        drawList.AddText(label, nullptr, { x0 + 14.0f, y0 + 6.0f }, 12.5f, { 0.95f, 0.96f, 0.99f, 1.0f });
    }

    void ViewportCanvas::OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme&)
    {
        const NoxUI::UIRect& b = GetBounds();
        if (b.Width() <= 1.0f || b.Height() <= 1.0f)
            return;

        drawList.PushClipRect(b.Min, b.Max);
        DrawSceneIconsOverlay(drawList);
        DrawSplineEditOverlay(drawList);
        Editor2D::Get().Paint(View2D(), drawList);
        if (Editor2D::Get().Mode == Editor2DMode::None) // (its arrows would cover the cells and points being edited)
            DrawTransformGizmo(drawList);
        if (m_Ctx.Tools && m_Ctx.Tools->IsBoxSelecting)
        {
            const glm::vec2 pMin(
                std::min(m_Ctx.Tools->BoxSelectStart.x, m_Ctx.Tools->BoxSelectEnd.x),
                std::min(m_Ctx.Tools->BoxSelectStart.y, m_Ctx.Tools->BoxSelectEnd.y)
            );
            const glm::vec2 pMax(
                std::max(m_Ctx.Tools->BoxSelectStart.x, m_Ctx.Tools->BoxSelectEnd.x),
                std::max(m_Ctx.Tools->BoxSelectStart.y, m_Ctx.Tools->BoxSelectEnd.y)
            );
            drawList.AddRoundedRect(pMin, pMax, NoxUI::ThemeColor("ViewportBoxSelect", { 0.90f, 0.55f, 0.12f, 0.16f }), glm::vec4(0.0f),
                                    1.5f, NoxUI::ThemeColor("ViewportBoxSelectBorder", { 1.0f, 0.63f, 0.16f, 0.86f }));
        }
        DrawMeasureOverlay(drawList);
        DrawAxisIndicator(drawList);
        DrawCameraPreviewPiP(drawList);
        DrawSunRotationOverlay(drawList);

        if (m_Ctx.ShowActiveFrameFn && m_Ctx.ShowActiveFrameFn())
        {
            drawList.AddRoundedRect(
                b.Min + glm::vec2(1.0f),
                b.Max - glm::vec2(1.0f),
                { 0.0f, 0.0f, 0.0f, 0.0f },
                glm::vec4(0.0f),
                2.0f,
                NoxUI::ThemeColor("ViewportActiveFrame", { 1.0f, 0.667f, 0.157f, 1.0f })
            );
        }
        drawList.PopClipRect();
    }

    bool ExtraViewportCanvas::OnPointerDown(const NoxUI::UIPointerEvent&)
    {
        if (m_Ctx.OnActivate)
            m_Ctx.OnActivate(m_Ctx.Index);
        return true;
    }

    bool ExtraViewportCanvas::OnMouseWheel(const NoxUI::UIPointerEvent&)
    {
        if (m_Ctx.OnActivate)
            m_Ctx.OnActivate(m_Ctx.Index);
        return false;
    }

    void ExtraViewportCanvas::OnUpdate(float)
    {
        if (const NoxUI::UIContext* ui = NoxUI::UIContext::GetCurrent())
            m_PixelScale = std::max(ui->GetEffectiveUIScale(), 0.25f);
    }

    void ExtraViewportCanvas::OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme&)
    {
        const NoxUI::UIRect& b = GetBounds();
        if (b.Width() <= 1.0f || b.Height() <= 1.0f || !m_Ctx.Camera || !m_Ctx.Render)
            return;

        drawList.PushClipRect(b.Min, b.Max);
        const bool isPlay = m_Ctx.IsPlayModeFn && m_Ctx.IsPlayModeFn();

        // Non-clickable axis indicator in lower-left
        if (!isPlay && b.Width() >= 90.0f && b.Height() >= 90.0f)
        {
            const glm::mat3 view(m_Ctx.Camera->GetGizmoView(m_Ctx.Camera->GetPosition()));
            const glm::vec2 center(b.Min.x + 40.0f, b.Max.y - 40.0f);
            constexpr float kLength = 24.0f;
            constexpr float kLabelRadius = 8.0f;

            struct AxisDraw { glm::vec3 InView; glm::vec4 Color; const char* Name; };
            AxisDraw axes[3] = {
                { view * glm::vec3(1, 0, 0), NoxUI::ThemeColor("AxisIndicatorX", { 0.886f, 0.290f, 0.290f, 1.0f }), "X" },
                { view * glm::vec3(0, 1, 0), NoxUI::ThemeColor("AxisIndicatorY", { 0.431f, 0.769f, 0.282f, 1.0f }), "Y" },
                { view * glm::vec3(0, 0, 1), NoxUI::ThemeColor("AxisIndicatorZ", { 0.290f, 0.525f, 0.910f, 1.0f }), "Z" }
            };
            std::sort(std::begin(axes), std::end(axes), [](const AxisDraw& a, const AxisDraw& c) { return a.InView.z < c.InView.z; });
            for (const AxisDraw& ax : axes)
            {
                const glm::vec2 end(center.x + ax.InView.x * kLength, center.y - ax.InView.y * kLength);
                DrawLine(drawList, center + glm::vec2(1.0f), end + glm::vec2(1.0f), 2.0f, NoxUI::ThemeColor("AxisIndicatorShadow", { 0.0f, 0.0f, 0.0f, 0.43f }));
                DrawLine(drawList, center, end, 2.0f, ax.Color);
                DrawCircleFill(drawList, end, kLabelRadius - 1.5f, NoxUI::ThemeColor("AxisIndicatorLabelBackground", { 0.078f, 0.078f, 0.086f, 0.67f }));
                const NoxUI::UIVec2 tSize = NoxUI::UILabel::MeasureText(ax.Name, nullptr, 13.0f);
                drawList.AddText(ax.Name, nullptr, { end.x - tSize.x * 0.5f, end.y - tSize.y * 0.5f }, 13.0f, ax.Color);
            }

            if (m_Ctx.ShowCameraPosition && *m_Ctx.ShowCameraPosition)
            {
                const glm::dvec3 pos = m_Ctx.Camera->GetPosition();
                const double meters = static_cast<double>(WorldUnits::ToMeters(1.0f));
                char text[160];
                std::snprintf(text, sizeof(text), "X %.0f  Y %.0f  Z %.0f  (%.1f, %.1f, %.1f m)",
                              pos.x, pos.y, pos.z, pos.x * meters, pos.y * meters, pos.z * meters);
                const NoxUI::UIVec2 size = NoxUI::UILabel::MeasureText(text, nullptr, 13.0f);
                const glm::vec2 textPos(center.x + kLength + 22.0f, b.Max.y - 24.0f);
                drawList.AddRoundedRect({ textPos.x - 5.0f, textPos.y - 3.0f }, { textPos.x + size.x + 5.0f, textPos.y + size.y + 3.0f },
                                        NoxUI::ThemeColor("AxisIndicatorLabelBackground", { 0.078f, 0.078f, 0.086f, 0.67f }), glm::vec4(3.0f));
                drawList.AddText(text, nullptr, textPos, 13.0f, NoxUI::ThemeColor("AxisIndicatorLabelText", { 0.88f, 0.88f, 0.88f, 1.0f }));
            }
        }

        // Mini selected entity gizmo axes preview (only once the extra view image has been drawn)
        const bool hasImage = !m_Ctx.HasImageFn || m_Ctx.HasImageFn();
        if (hasImage && m_Ctx.Selection && m_Ctx.GizmoMode && *m_Ctx.GizmoMode != ViewportGizmoMode::Select && !isPlay)
        {
            Entity selected = m_Ctx.Selection->GetPrimary();
            if (selected && selected.HasComponent<WorldTransformComponent>())
            {
                const glm::mat4 world = m_Ctx.Render->ToRenderSpace(selected.GetComponent<WorldTransformComponent>().WorldMatrix);
                const glm::mat4 vp = m_Ctx.Camera->GetProjection() * m_Ctx.Camera->GetViewMatrix(m_Ctx.Render->GetRenderOrigin());
                auto toScreen = [&](const glm::vec3& pt, glm::vec2& out) -> bool
                {
                    const glm::vec4 clip = vp * glm::vec4(pt, 1.0f);
                    if (clip.w <= 1e-6f)
                        return false;
                    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
                    out = { b.Min.x + (ndc.x * 0.5f + 0.5f) * b.Width(), b.Min.y + (0.5f - ndc.y * 0.5f) * b.Height() };
                    return true;
                };
                const glm::vec3 centre = glm::vec3(world[3]);
                glm::vec2 centreScr{};
                if (toScreen(centre, centreScr))
                {
                    const glm::vec4 cols[3] = {
                        NoxUI::ThemeColor("SelectionAxisX", { 0.90f, 0.24f, 0.24f, 0.86f }),
                        NoxUI::ThemeColor("SelectionAxisY", { 0.31f, 0.82f, 0.31f, 0.86f }),
                        NoxUI::ThemeColor("SelectionAxisZ", { 0.27f, 0.47f, 0.94f, 0.86f })
                    };
                    const float length = std::min(b.Width(), b.Height()) * 0.09f;
                    const float probe = WorldUnits::FromMeters(0.01f);
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        const bool worldAxes = m_Ctx.Space && *m_Ctx.Space == GizmoSpace::World && *m_Ctx.GizmoMode != ViewportGizmoMode::Scale;
                        glm::vec3 dir = glm::length(glm::vec3(world[axis])) > 0.0f ? glm::normalize(glm::vec3(world[axis])) : glm::vec3(0.0f);
                        if (worldAxes)
                            dir = glm::vec3(axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, axis == 2 ? 1.0f : 0.0f);
                        glm::vec2 probeScr{};
                        if (!toScreen(centre + dir * probe, probeScr))
                            continue;
                        const glm::vec2 d = probeScr - centreScr;
                        const float dLen = glm::length(d);
                        if (dLen < 1e-4f)
                            continue;
                        const glm::vec2 end = centreScr + (d / dLen) * length;
                        DrawLine(drawList, centreScr, end, 2.0f, cols[axis]);
                        DrawCircleFill(drawList, end, 3.2f, cols[axis]);
                    }
                    DrawCircleFill(drawList, centreScr, 3.0f, NoxUI::ThemeColor("SelectionCenter", { 1.0f, 1.0f, 1.0f, 0.8f }));
                }
            }
        }

        drawList.PopClipRect();
    }

    namespace
    {
        // A button of the tool strip or a viewport's bar: its look comes from the theme class (ToolButton, ViewportBarButton and
        // their "on" variant), its size from the text, icon and the class's padding and height.
        Ref<NoxUI::UIButton> MakeBarButton(const char* styleClass, const std::string& text, const char* icon, const std::string& tooltip,
                                           bool iconOnly, bool chevron, std::function<void()> onClick = {})
        {
            Ref<NoxUI::UIButton> button(new NoxUI::UIButton(text, std::move(onClick)));
            button->StyleClass = styleClass;
            button->Icon = icon ? icon : "";
            button->AutoIcon = false;
            button->IconReplacesText = iconOnly;
            button->Chevron = chevron;
            button->Tooltip = tooltip;
            button->WidthMode = NoxUI::UISizeMode::Auto;
            button->HeightMode = NoxUI::UISizeMode::Auto;
            button->VAlign = NoxUI::UIAlignment::Center;
            return button;
        }

        // A rounded group of buttons (the theme class's fill, padding and gap); it takes the clicks between its buttons.
        Ref<NoxUI::UIStackBox> MakeBarGroup(const char* styleClass, std::vector<Ref<NoxUI::UIElement>> children)
        {
            Ref<NoxUI::UIStackBox> group = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 2.0f);
            for (Ref<NoxUI::UIElement>& child : children)
                group->AddChild(std::move(child));
            group->StyleClass = styleClass;
            group->DrawBackground = true;
            group->PaddingFromStyle = true;
            group->WidthMode = NoxUI::UISizeMode::Auto;
            group->HeightMode = NoxUI::UISizeMode::Auto;
            group->VAlign = NoxUI::UIAlignment::Center;
            group->HitTestMode = NoxUI::UIHitTestMode::Self;
            return group;
        }

        Ref<NoxUI::UIElement> MakeFill()
        {
            auto fill = NoxUI::MakeUI<NoxUI::UIElement>();
            fill->WidthMode = NoxUI::UISizeMode::Fill;
            fill->HitTestMode = NoxUI::UIHitTestMode::None;
            return fill;
        }

        // A menu under (or, alignRight, under and ending at the right of) the button that opens it.
        void MenuUnder(const NoxUI::UIElement* anchor, std::vector<NoxUI::UIMenuItem> items, bool alignRight = false)
        {
            NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent();
            if (!context || !anchor)
                return;
            NoxUI::UIRect rect = anchor->GetBounds();
            rect.Max.y += 3.0f;
            NoxUI::UIMenuPopup::ShowPopupMenu(*context, rect, std::move(items), alignRight);
        }

        // A small card under the button that opens it (theme class Popover): rows of a label and a control, no explanations.
        void PopoverUnder(const NoxUI::UIElement* anchor, const Ref<NoxUI::UIElement>& content, bool alignRight = false)
        {
            NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent();
            if (!context || !anchor)
                return;
            NoxUI::UIRect rect = anchor->GetBounds();
            rect.Max.y += 3.0f;
            NoxUI::UIPopup::Show(*context, rect, content, alignRight);
        }

        Ref<NoxUI::UIStackBox> MakePopover(std::vector<Ref<NoxUI::UIElement>> rows)
        {
            Ref<NoxUI::UIStackBox> card = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 10.0f);
            for (Ref<NoxUI::UIElement>& row : rows)
                card->AddChild(std::move(row));
            card->StyleClass = "Popover";
            card->DrawBackground = true;
            card->PaddingFromStyle = true;
            card->WidthMode = NoxUI::UISizeMode::Auto;
            card->HeightMode = NoxUI::UISizeMode::Auto;
            return card;
        }

        Ref<NoxUI::UILabel> MakePopoverText(const std::string& text, const char* styleClass)
        {
            Ref<NoxUI::UILabel> label(new NoxUI::UILabel(text));
            label->StyleClass = styleClass;
            label->VAlign = NoxUI::UIAlignment::Center;
            return label;
        }

        // A row: the label at the left, the control at the right.
        Ref<NoxUI::UIStackBox> MakePopoverRow(const std::string& label, const Ref<NoxUI::UIElement>& control, const std::string& tooltip = {})
        {
            Ref<NoxUI::UILabel> text = MakePopoverText(label, "PopoverLabel");
            text->Tooltip = tooltip;
            Ref<NoxUI::UIStackBox> row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 10.0f);
            row->StyleClass = "PopoverRow";
            row->WidthMode = NoxUI::UISizeMode::Fill;
            row->HeightMode = NoxUI::UISizeMode::Auto;
            row->AddChild(text);
            row->AddChild(MakeFill());
            control->VAlign = NoxUI::UIAlignment::Center;
            row->AddChild(control);
            return row;
        }

        // The viewport layouts as pictures of the windows (Lucide): one, two side by side, two stacked, one big and two, two by two.
        constexpr const char* kLayoutIcons[] = { "lucide:square", "lucide:columns-2", "lucide:rows-2", "lucide:layout-panel-left", "lucide:grid-2x2" };
        constexpr const char* kLayoutNames[] = { "1 Viewport", "2 Side by Side", "2 Stacked", "3 Viewports", "4 Viewports (2 x 2)" };

        void SetTextIfChanged(NoxUI::UIButton* button, const std::string& text)
        {
            if (button && button->GetText() != text)
                button->SetText(text);
        }

        void SetOn(NoxUI::UIButton* button, bool on)
        {
            if (button)
                button->StyleVariant = on ? "on" : "";
        }

        constexpr const char* kDegree = "\xC2\xB0";

        std::string FormatSnapStep(ViewportGizmoMode mode, const ViewportToolState& tools)
        {
            char text[32];
            if (mode == ViewportGizmoMode::Rotate)
                std::snprintf(text, sizeof(text), "%g%s", ViewportToolState::kRotationSnaps[std::clamp(tools.RotationSnapIndex, 0, static_cast<int>(std::size(ViewportToolState::kRotationSnaps)) - 1)], kDegree);
            else if (mode == ViewportGizmoMode::Scale)
                std::snprintf(text, sizeof(text), "%g", ViewportToolState::kScaleSnaps[std::clamp(tools.ScaleSnapIndex, 0, static_cast<int>(std::size(ViewportToolState::kScaleSnaps)) - 1)]);
            else
            {
                const float cm = ViewportToolState::kLocationSnapsCm[std::clamp(tools.LocationSnapIndex, 0, static_cast<int>(std::size(ViewportToolState::kLocationSnapsCm)) - 1)];
                if (WorldUnits::GetDisplayUnit() == WorldUnits::DisplayUnit::Units)
                    std::snprintf(text, sizeof(text), "%g", cm);
                else if (cm >= 100.0f)
                    std::snprintf(text, sizeof(text), "%g m", cm / 100.0f);
                else
                    std::snprintf(text, sizeof(text), "%g cm", cm);
            }
            return text;
        }

        std::string FormatSpeed(float worldUnitsPerSecond)
        {
            const float metres = WorldUnits::ToMeters(worldUnitsPerSecond);
            char text[32];
            std::snprintf(text, sizeof(text), metres < 10.0f ? "%.1f m/s" : "%.0f m/s", metres);
            return text;
        }
    }

    Ref<NoxUI::UIElement> ViewportToolStrip::Build(Renderer* renderer, ViewportToolState* tools, Callbacks callbacks)
    {
        m_Renderer = renderer;
        m_Tools = tools;
        m_Callbacks = std::move(callbacks);

        const auto setMode = [this](ViewportGizmoMode mode) { return [this, mode]() { m_Tools->GizmoMode = mode; Sync(); }; };
        m_GizmoButtons[0] = MakeBarButton("ToolButton", "Select", "lucide:mouse-pointer-2", "Select Mode: click and box-select, no gizmo", true, false, setMode(ViewportGizmoMode::Select));
        m_GizmoButtons[1] = MakeBarButton("ToolButton", "Move", "lucide:move", "Move Gizmo", true, false, setMode(ViewportGizmoMode::Translate));
        m_GizmoButtons[2] = MakeBarButton("ToolButton", "Rotate", "lucide:rotate-cw", "Rotate Gizmo", true, false, setMode(ViewportGizmoMode::Rotate));
        m_GizmoButtons[3] = MakeBarButton("ToolButton", "Scale", "lucide:scaling", "Scale Gizmo", true, false, setMode(ViewportGizmoMode::Scale));

        m_SpaceBtn = MakeBarButton("ToolButton", "World", "lucide:globe",
            "Gizmo axes (Ctrl+`): World moves and rotates along the scene's X / Y / Z, Local along the selected entity's own. "
            "Scale always uses the entity's own axes.", false, false,
            [this]() { m_Tools->Space = m_Tools->Space == GizmoSpace::World ? GizmoSpace::Local : GizmoSpace::World; Sync(); });

        m_PivotBtn = MakeBarButton("ToolButton", "Center", "lucide:crosshair",
            "Gizmo Pivot: where the gizmo sits -- the middle of the selection's bounds (Center) or the entity's origin (Pivot)", false, true);
        NoxUI::UIButton* pivotPtr = m_PivotBtn.get();
        m_PivotBtn->OnClick = [this, pivotPtr]()
        {
            std::vector<NoxUI::UIMenuItem> items;
            for (int i = 0; i < 2; ++i)
                items.push_back({ kPivotModeNames[i], "", [this, i]() { m_Tools->PivotMode = static_cast<GizmoPivotMode>(i); Sync(); }, false, true,
                                  static_cast<int>(m_Tools->PivotMode) == i });
            MenuUnder(pivotPtr, std::move(items));
        };

        m_SnapBtn = MakeBarButton("ToolButton", "Snap", "lucide:magnet", "Toggle Snapping (hold Ctrl to invert temporarily)", true, false,
            [this]() { m_Tools->SnapEnabled = !m_Tools->SnapEnabled; Sync(); });
        m_SnapStepBtn = MakeBarButton("ToolButton", "10 cm", nullptr, "Snap steps: Location, Rotation and Scale (the one of the tool in use is shown)", false, true);
        NoxUI::UIButton* stepPtr = m_SnapStepBtn.get();
        m_SnapStepBtn->OnClick = [this, stepPtr]()
        {
            std::vector<NoxUI::UIMenuItem> location;
            for (int i = 0; i < static_cast<int>(std::size(ViewportToolState::kLocationSnapsCm)); ++i)
            {
                ViewportToolState probe = *m_Tools;
                probe.LocationSnapIndex = i;
                location.push_back({ FormatSnapStep(ViewportGizmoMode::Translate, probe), "", [this, i]() { m_Tools->LocationSnapIndex = i; Sync(); },
                                     false, true, m_Tools->LocationSnapIndex == i });
            }
            std::vector<NoxUI::UIMenuItem> rotation;
            for (int i = 0; i < static_cast<int>(std::size(ViewportToolState::kRotationSnaps)); ++i)
            {
                ViewportToolState probe = *m_Tools;
                probe.RotationSnapIndex = i;
                rotation.push_back({ FormatSnapStep(ViewportGizmoMode::Rotate, probe), "", [this, i]() { m_Tools->RotationSnapIndex = i; Sync(); },
                                     false, true, m_Tools->RotationSnapIndex == i });
            }
            std::vector<NoxUI::UIMenuItem> scale;
            for (int i = 0; i < static_cast<int>(std::size(ViewportToolState::kScaleSnaps)); ++i)
            {
                ViewportToolState probe = *m_Tools;
                probe.ScaleSnapIndex = i;
                scale.push_back({ FormatSnapStep(ViewportGizmoMode::Scale, probe), "", [this, i]() { m_Tools->ScaleSnapIndex = i; Sync(); },
                                  false, true, m_Tools->ScaleSnapIndex == i });
            }
            std::vector<NoxUI::UIMenuItem> items = {
                { "Snapping", "", [this]() { m_Tools->SnapEnabled = !m_Tools->SnapEnabled; Sync(); }, false, true, m_Tools->SnapEnabled, false,
                  "On: the gizmos move, turn and scale in these steps (Ctrl held inverts it)." },
                { "", "", {}, true },
                { "Location Step", "", {}, false, true, false, false, "", std::move(location) },
                { "Rotation Step", "", {}, false, true, false, false, "", std::move(rotation) },
                { "Scale Step", "", {}, false, true, false, false, "", std::move(scale) }
            };
            MenuUnder(stepPtr, std::move(items));
        };

        auto toGridBtn = MakeBarButton("ToolButton", "Snap to Grid", "lucide:grid-2x2-check", "Snap Selection to Grid (the location step)", true, false,
            [this]() { if (m_Callbacks.SnapToGrid) m_Callbacks.SnapToGrid(); });

        m_MeasureBtn = MakeBarButton("ToolButton", "Measure", "lucide:ruler", "Measure Tool (M): click two points; Esc clears", true, false,
            [this]()
            {
                m_Tools->MeasureTool = !m_Tools->MeasureTool;
                if (!m_Tools->MeasureTool)
                    m_Tools->MeasureStage = 0;
                else
                    VoxelBrushTool::Get().Enabled = false; // one click tool at a time (the Inspector card shows it on its next refresh)
                Sync();
            });

        m_UnfreezeBtn = MakeBarButton("ToolButton", "Unfreeze Culling", "lucide:snowflake", "Culling view is frozen; click to unfreeze", false, false,
            [this]()
            {
                if (m_Renderer)
                    m_Renderer->setFrozen(false);
                Sync();
            });
        m_UnfreezeBtn->Visible = false;

        m_LayoutBtn = MakeBarButton("ToolButton", "Layout", "lucide:layout-grid", "Viewport Layout (also Window > Viewports)", true, true);
        NoxUI::UIButton* layoutPtr = m_LayoutBtn.get();
        m_LayoutBtn->OnClick = [this, layoutPtr]()
        {
            // The layouts as pictures in one row; the one in use lit. Picking one closes the card.
            const int current = m_Callbacks.CurrentLayout ? m_Callbacks.CurrentLayout() : -1;
            std::vector<Ref<NoxUI::UIElement>> buttons;
            for (int i = 0; i < 5; ++i)
            {
                Ref<NoxUI::UIButton> pick = MakeBarButton("ToolButton", kLayoutNames[i], kLayoutIcons[i], kLayoutNames[i], true, false, [this, i]()
                {
                    if (NoxUI::UIContext* context = NoxUI::UIContext::GetCurrent())
                        context->PopOverlay();
                    if (m_Callbacks.ApplyLayout)
                        m_Callbacks.ApplyLayout(i);
                    Sync();
                });
                SetOn(pick.get(), i == current);
                buttons.push_back(pick);
            }
            Ref<NoxUI::UIStackBox> row = MakeBarGroup("ToolGroup", std::move(buttons));
            row->DrawBackground = false;
            PopoverUnder(layoutPtr, MakePopover({ row }), true);
        };

        auto sep = []()
        {
            auto line = NoxUI::MakeUI<NoxUI::UIElement>();
            line->StyleClass = "ToolSeparator";
            line->DrawBackground = true;
            line->WidthMode = NoxUI::UISizeMode::Fixed;
            line->HeightMode = NoxUI::UISizeMode::Fixed;
            line->FixedSize = { 1.0f, 18.0f };
            line->Margin = NoxUI::UIThickness::Symmetric(4.0f, 0.0f);
            line->VAlign = NoxUI::UIAlignment::Center;
            line->HitTestMode = NoxUI::UIHitTestMode::None;
            return line;
        };

        auto toolGroup = MakeBarGroup("ToolGroup", {
            m_GizmoButtons[0], m_GizmoButtons[1], m_GizmoButtons[2], m_GizmoButtons[3],
            sep(),
            m_SpaceBtn, m_PivotBtn,
            sep(),
            m_SnapBtn, m_SnapStepBtn, toGridBtn, m_MeasureBtn
        });
        auto right = MakeBarGroup("ToolGroup", { m_LayoutBtn });

        auto strip = NoxUI::HStack(6.0f, { toolGroup, m_UnfreezeBtn, MakeFill(), right }).Get();
        strip->StyleClass = "ToolStrip";
        strip->DrawBackground = true;
        strip->PaddingFromStyle = true;
        strip->WidthMode = NoxUI::UISizeMode::Fill;
        strip->HeightMode = NoxUI::UISizeMode::Auto;
        strip->ClipChildren = true;

        Sync();
        return strip;
    }

    void ViewportToolStrip::Sync()
    {
        if (!m_Tools)
            return;
        const int activeIdx = static_cast<int>(m_Tools->GizmoMode) + 1;
        for (int i = 0; i < 4; ++i)
            SetOn(m_GizmoButtons[i].get(), i == activeIdx);
        const bool world = m_Tools->Space == GizmoSpace::World;
        if (m_SpaceBtn)
        {
            SetTextIfChanged(m_SpaceBtn.get(), world ? "World" : "Local");
            m_SpaceBtn->Icon = world ? "lucide:globe" : "lucide:box";
        }
        SetTextIfChanged(m_PivotBtn.get(), m_Tools->PivotMode == GizmoPivotMode::Center ? "Center" : "Pivot");
        SetOn(m_SnapBtn.get(), m_Tools->SnapEnabled);
        SetTextIfChanged(m_SnapStepBtn.get(), FormatSnapStep(m_Tools->GizmoMode, *m_Tools));
        SetOn(m_MeasureBtn.get(), m_Tools->MeasureTool);
        if (m_UnfreezeBtn)
            m_UnfreezeBtn->Visible = (m_Renderer && m_Renderer->getFrozen());
        if (m_LayoutBtn)
        {
            const int layout = m_Callbacks.CurrentLayout ? m_Callbacks.CurrentLayout() : -1;
            m_LayoutBtn->Icon = (layout >= 0 && layout < 5) ? kLayoutIcons[layout] : "lucide:layout-grid";
        }
    }

    Ref<NoxUI::UIElement> ViewportHeaderBar::Build(Hooks hooks)
    {
        m_Hooks = std::move(hooks);

        m_ViewBtn = MakeBarButton("ViewportBarButton", "Perspective", nullptr, "Camera view (Numpad 7 / 1 / 3, 5 = Perspective; Ctrl for the other side)", false, true,
            [this]() { ShowViewMenu(); });
        m_ModeBtn = MakeBarButton("ViewportBarButton", "Lit", nullptr, "View mode: Lit, Unlit, Wireframe (and the debug views on the viewport in use)", false, true,
            [this]() { ShowModeMenu(); });
        m_ShowBtn = MakeBarButton("ViewportBarButton", "Show", "lucide:eye", "What this viewport shows: grid, sky, particles, outline, the editor's helpers", false, true,
            [this]() { ShowShowMenu(); });
        m_SpeedBtn = MakeBarButton("ViewportBarButton", "5.0 m/s", "lucide:camera", "Camera speed: how fast right-click flying moves (the mouse wheel while flying changes it too)", false, true,
            [this]() { ShowSpeedMenu(); });
        m_MoreBtn = MakeBarButton("ViewportBarButton", "More", "lucide:ellipsis-vertical", "Viewport options: Realtime and resolution (while this is not the viewport in use)", true, false,
            [this]() { ShowMoreMenu(); });

        auto left = MakeBarGroup("ViewportBar", { m_ViewBtn, m_ModeBtn, m_ShowBtn });
        auto right = MakeBarGroup("ViewportBar", { m_SpeedBtn, m_MoreBtn });

        // The row spans the viewport's top edge; only its two groups take clicks (the gap between them is the viewport's).
        auto row = NoxUI::HStack(6.0f, { left, MakeFill(), right }).Get();
        row->HitTestMode = NoxUI::UIHitTestMode::PassThrough;
        row->StyleClass = "ViewportBarRow";
        row->PaddingFromStyle = true;
        row->WidthMode = NoxUI::UISizeMode::Fill;
        row->HeightMode = NoxUI::UISizeMode::Auto;
        row->ClipChildren = true;
        row->AnchorMin = { 0.0f, 0.0f };
        row->AnchorMax = { 1.0f, 0.0f };
        row->AnchorOffsets = { 0.0f, 0.0f, 0.0f, 0.0f };

        Sync();
        return row;
    }

    std::string ViewportHeaderBar::ViewModeLabel() const
    {
        const bool active = m_Hooks.IsActive && m_Hooks.IsActive();
        if (active && m_Hooks.Render)
        {
            const uint32_t mode = m_Hooks.Render->getDebugMode();
            if (mode == 0)
                return "Lit";
            if (mode == 1)
                return "Unlit";
            const std::vector<std::string>& names = RendererDebugViewNames();
            return mode < names.size() ? names[mode] : std::string("Debug View");
        }
        const uint32_t flags = m_Hooks.ShowFlags ? *m_Hooks.ShowFlags : 0u;
        return (flags & Renderer::ExtraViewUnlit) ? "Unlit" : "Lit";
    }

    void ViewportHeaderBar::Sync()
    {
        EditorCamera* camera = m_Hooks.Camera ? m_Hooks.Camera() : nullptr;
        if (!camera)
            return;
        const bool view2D = Editor2D::Get().View2D && camera->GetViewMode() == EditorViewMode::Front && m_Hooks.IsActive && m_Hooks.IsActive();
        SetTextIfChanged(m_ViewBtn.get(), view2D ? "2D" : kViewModeNames[std::clamp(static_cast<int>(camera->GetViewMode()), 0, 6)]);
        const uint32_t flags = m_Hooks.ShowFlags ? *m_Hooks.ShowFlags : 0u;
        std::string mode = ViewModeLabel();
        if (flags & Renderer::ExtraViewWireframe)
            mode += " + Wireframe";
        SetTextIfChanged(m_ModeBtn.get(), mode);
        SetTextIfChanged(m_SpeedBtn.get(), FormatSpeed(camera->GetFlySpeed()));
        // (Only the perspective view flies: the ortho views pan.)
        if (m_SpeedBtn)
            m_SpeedBtn->Visible = !camera->IsOrthographic();
    }

    void ViewportHeaderBar::ShowViewMenu()
    {
        EditorCamera* camera = m_Hooks.Camera ? m_Hooks.Camera() : nullptr;
        if (!camera)
            return;
        std::vector<NoxUI::UIMenuItem> items;
        const bool view2D = Editor2D::Get().View2D && camera->GetViewMode() == EditorViewMode::Front;
        items.push_back({ "2D", "", [this]()
        {
            if (m_Hooks.SetViewMode)
                m_Hooks.SetViewMode(EditorViewMode::Front);
            Editor2D::Get().View2D = true;
            Sync();
        }, false, m_Hooks.IsActive && m_Hooks.IsActive(), view2D, false,
            "The 2D plane from the front: right or middle drag pans, the wheel zooms to the pointer, moves land on whole pixels." });
        items.push_back({ "Pixel Snapping", "", []() { Editor2D::Get().PixelSnap = !Editor2D::Get().PixelSnap; }, false, view2D, Editor2D::Get().PixelSnap, false,
                          "In the 2D view, moved things land on whole pixels (world units); with Snapping on, on the grid." });
        items.push_back({ "", "", {}, true });
        for (int i = 0; i < 7; ++i)
        {
            items.push_back({ kViewModeNames[i], "", [this, i]()
            {
                if (m_Hooks.SetViewMode)
                    m_Hooks.SetViewMode(static_cast<EditorViewMode>(i));
                Sync();
            }, false, true, static_cast<int>(camera->GetViewMode()) == i && !view2D });
            if (i == 0)
                items.push_back({ "", "", {}, true });
        }
        MenuUnder(m_ViewBtn.get(), std::move(items));
    }

    void ViewportHeaderBar::ShowModeMenu()
    {
        if (!m_Hooks.ShowFlags)
            return;
        uint32_t* flags = m_Hooks.ShowFlags;
        const bool active = m_Hooks.IsActive && m_Hooks.IsActive();
        Renderer* render = m_Hooks.Render;
        const uint32_t debugMode = (active && render) ? render->getDebugMode() : 0u;
        const bool unlit = active ? debugMode == 1 : (*flags & Renderer::ExtraViewUnlit) != 0;
        const bool lit = active ? debugMode == 0 : !unlit;

        std::vector<NoxUI::UIMenuItem> items = {
            { "Lit", "", [this, flags, active, render]()
            {
                *flags &= ~Renderer::ExtraViewUnlit;
                if (active && render)
                    render->setDebugMode(0);
                Sync();
            }, false, true, lit, false, "The lit image." },
            { "Unlit", "", [this, flags, active, render]()
            {
                *flags |= Renderer::ExtraViewUnlit;
                if (active && render)
                    render->setDebugMode(1);
                Sync();
            }, false, true, unlit, false, "Base colors without lighting or exposure." },
            { "", "", {}, true },
            { "Wireframe", "", [this, flags]() { *flags ^= Renderer::ExtraViewWireframe; Sync(); }, false, true,
              (*flags & Renderer::ExtraViewWireframe) != 0, false, "The triangles' edges over the image." }
        };
        if (active && render)
        {
            // The renderer's other debug views (Renderer Settings > View > Debug View): only the viewport in use draws them.
            std::vector<NoxUI::UIMenuItem> debug;
            const std::vector<std::string>& names = RendererDebugViewNames();
            for (uint32_t i = 2; i < names.size(); ++i)
                debug.push_back({ names[i], "", [this, flags, render, i]() { *flags &= ~Renderer::ExtraViewUnlit; render->setDebugMode(i); Sync(); },
                                  false, true, debugMode == i });
            items.push_back({ "", "", {}, true });
            items.push_back({ "Debug Views", "", {}, false, true, debugMode >= 2, false,
                              "Buffers and passes of the renderer (as Renderer Settings > View > Debug View); only the viewport in use draws them.",
                              std::move(debug) });
        }
        MenuUnder(m_ModeBtn.get(), std::move(items));
    }

    void ViewportHeaderBar::ShowShowMenu()
    {
        if (!m_Hooks.ShowFlags || !m_Hooks.Tools)
            return;
        uint32_t* flags = m_Hooks.ShowFlags;
        ViewportToolState* tools = m_Hooks.Tools;
        auto flag = [flags](uint32_t bit, bool inverted, const char* label, const char* tooltip) -> NoxUI::UIMenuItem
        {
            const bool shown = ((*flags & bit) != 0) != inverted;
            return { label, "", [flags, bit]() { *flags ^= bit; }, false, true, shown, false, tooltip };
        };
        const int figure = !tools->ShowReferenceFigure ? 0 : tools->ReferenceFigureAtCursor ? 2 : 1;
        std::vector<NoxUI::UIMenuItem> figures;
        for (int i = 0; i < 3; ++i)
            figures.push_back({ kFigureNames[i], "", [tools, i]() { tools->ShowReferenceFigure = (i != 0); tools->ReferenceFigureAtCursor = (i == 2); },
                                false, true, figure == i });

        bool* grid = m_Hooks.ShowGrid;
        bool* cameraPosition = m_Hooks.ShowCameraPosition;
        std::vector<NoxUI::UIMenuItem> items = {
            { "This viewport", "", {}, false, false, false, true },
            { "Grid", "", [grid]() { if (grid) *grid = !*grid; }, false, grid != nullptr, grid && *grid, false, "The world grid (its cells follow the location snap step)." },
            flag(Renderer::ExtraViewNoSky, true, "Sky", "The sky behind the geometry (off: black)."),
            flag(Renderer::ExtraViewNoParticles, true, "Particles", "The scene's particle systems."),
            flag(Renderer::ExtraViewOutline, false, "Selection Outline", "The outline of the selected entities."),
            { "Camera Position", "", [cameraPosition]() { if (cameraPosition) *cameraPosition = !*cameraPosition; }, false, cameraPosition != nullptr,
              cameraPosition && *cameraPosition, false, "The camera's position next to the axis indicator." },
            { "", "", {}, true },
            { "Every viewport", "", {}, false, false, false, true },
            { "Physics Colliders", "", [tools]() { tools->ShowPhysicsColliders = !tools->ShowPhysicsColliders; }, false, true, tools->ShowPhysicsColliders },
            { "Light & Camera Gizmos", "", [tools]() { tools->ShowLightGizmos = !tools->ShowLightGizmos; }, false, true, tools->ShowLightGizmos },
            { "Probe Grid", "", [tools]() { tools->ShowProbeGrid = !tools->ShowProbeGrid; }, false, true, tools->ShowProbeGrid, false, "Show sample locations for the selected irradiance volume. Dense grids show a subset." },
            { "Splines", "", [tools]() { tools->ShowSplines = !tools->ShowSplines; }, false, true, tools->ShowSplines },
            { "NavMesh", "", [tools]() { tools->ShowNavMesh = !tools->ShowNavMesh; }, false, true, tools->ShowNavMesh },
            { "Reference Figure", "", {}, false, true, false, false, "A 180 cm person for scale, at the origin or under the mouse.", std::move(figures) }
        };
        MenuUnder(m_ShowBtn.get(), std::move(items));
    }

    void ViewportHeaderBar::ShowSpeedMenu()
    {
        // Unreal's way: one slider over fixed speeds (the wheel while flying still sets any speed between them).
        EditorCamera* camera = m_Hooks.Camera ? m_Hooks.Camera() : nullptr;
        if (!camera)
            return;
        const float metres = WorldUnits::ToMeters(camera->GetFlySpeed());
        int nearest = 0;
        for (int i = 0; i < static_cast<int>(std::size(kSpeedsMetersPerSecond)); ++i)
            if (std::abs(std::log(kSpeedsMetersPerSecond[i] / metres)) < std::abs(std::log(kSpeedsMetersPerSecond[nearest] / metres)))
                nearest = i;

        Ref<NoxUI::UILabel> value = MakePopoverText(FormatSpeed(camera->GetFlySpeed()), "PopoverValue");
        NoxUI::UILabel* valuePtr = value.get();
        Ref<NoxUI::UISlider> slider(new NoxUI::UISlider(static_cast<float>(nearest), 0.0f, static_cast<float>(std::size(kSpeedsMetersPerSecond) - 1)));
        slider->Step = 1.0f;
        slider->ShowValue = false;
        slider->StyleClasses = { "PopoverSlider" };
        slider->WidthMode = NoxUI::UISizeMode::Auto;
        slider->OnChanged = [this, valuePtr](float v)
        {
            const int index = std::clamp(static_cast<int>(std::lround(v)), 0, static_cast<int>(std::size(kSpeedsMetersPerSecond)) - 1);
            if (EditorCamera* cam = m_Hooks.Camera ? m_Hooks.Camera() : nullptr)
            {
                cam->SetFlySpeed(WorldUnits::FromMeters(kSpeedsMetersPerSecond[index]));
                valuePtr->Text = FormatSpeed(cam->GetFlySpeed());
            }
            Sync();
        };
        Ref<NoxUI::UIStackBox> head = MakePopoverRow("Camera Speed", value);
        PopoverUnder(m_SpeedBtn.get(), MakePopover({ head, slider }), true);
    }

    void ViewportHeaderBar::ShowMoreMenu()
    {
        // Unreal's viewport options menu has Realtime and Screen Percentage; here the same two, as controls.
        int* resolution = m_Hooks.ResolutionIndex;
        bool* realtime = m_Hooks.Realtime;
        if (!resolution || !realtime)
            return;
        Ref<NoxUI::UIToggleSwitch> live(new NoxUI::UIToggleSwitch({}, *realtime, [realtime](bool on) { *realtime = on; }));
        Ref<NoxUI::UISegmentedControl> scale(new NoxUI::UISegmentedControl({ "100%", "50%", "25%" }, std::clamp(*resolution, 0, 2),
            [resolution](int index) { *resolution = index; }));
        scale->StyleClasses = { "PopoverSegments" };
        scale->WidthMode = NoxUI::UISizeMode::Auto;
        const char* note = "While this is not the viewport in use (that one draws every frame at full resolution).";
        PopoverUnder(m_MoreBtn.get(), MakePopover({
            MakePopoverRow("Realtime", live, std::string("Off: drawn again only when its camera, the scene or the selection change. ") + note),
            MakePopoverRow("Resolution", scale, note)
        }), true);
    }
}
