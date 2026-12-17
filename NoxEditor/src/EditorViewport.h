#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/Core/Ref.h"
#include "NoxCore/Renderer/EditorCamera.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Scene.h"
#include <NoxUI/Widgets/UIIconButton.h>
#include <NoxUI/Core/UIElement.h>

namespace NoxUI
{
        class UIButton;
    }

namespace Nox
{
    class Renderer;
    class EditorSelection;


    enum class ViewportGizmoMode : int
    {
        Select = -1,
        Translate = 0,
        Rotate = 1,
        Scale = 2
    };

    enum class GizmoPivotMode : uint8_t
    {
        Center = 0,
        Pivot = 1
    };

    enum class EditorIconKind : uint8_t
    {
        SelectArrow = 0,
        MoveArrows,
        RotateRing,
        ScaleBox,
        SnapMagnet,
        ToFloor,
        ToGrid,
        MeasureRuler,
        GridMesh,
        WireframeMesh,
        Cogwheel
    };

    // An icon button (UI::UIIconButton) showing one of the editor's vector icons: the viewport's tools, the cogwheel menus.
    class UIVectorIconButton : public NoxUI::UIIconButton
    {
    public:
        explicit UIVectorIconButton(EditorIconKind icon, std::string tooltip = {}, std::function<void()> onClick = {});

        EditorIconKind Icon = EditorIconKind::SelectArrow;
        float IconScale = 1.0f;
    };

    struct ViewportToolState
    {
        static constexpr float kLocationSnapsCm[] = { 1.0f, 5.0f, 10.0f, 50.0f, 100.0f, 500.0f, 1000.0f, 5000.0f, 10000.0f };
        static constexpr float kRotationSnaps[] = { 5.0f, 10.0f, 15.0f, 30.0f, 45.0f, 60.0f, 90.0f, 120.0f };
        static constexpr float kScaleSnaps[] = { 0.1f, 0.25f, 0.5f, 1.0f };

        ViewportGizmoMode GizmoMode = ViewportGizmoMode::Translate;
        GizmoPivotMode PivotMode = GizmoPivotMode::Center;
        bool SnapEnabled = false;
        int LocationSnapIndex = 2; // 10 cm
        int RotationSnapIndex = 2; // 15 degrees
        int ScaleSnapIndex = 1;    // 0.25

        bool ShowGrid = true;
        bool ShowPhysicsColliders = false;
        bool ShowSplines = true;
        bool ShowNavMesh = true;
        bool ShowLightGizmos = true;
        bool ShowReferenceFigure = false;
        bool ReferenceFigureAtCursor = false;
        glm::dvec3 ReferenceFigurePosition{ 0.0 };

        bool MeasureTool = false;
        int MeasureStage = 0; // 0 none, 1 placing second, 2 locked
        glm::dvec3 MeasureA{ 0.0 };
        glm::dvec3 MeasureB{ 0.0 };

        struct ViewTurnState
        {
            bool Active = false;
            float FromPitch = 0.0f;
            float FromYaw = 0.0f;
            float ToPitch = 0.0f;
            float ToYaw = 0.0f;
            float Time = 0.0f;
        } ViewTurn;

        bool AxisIndicatorHovered = false;
        bool GizmoHovered = false;
        bool GizmoUsing = false;
        bool GizmoWasUsing = false;
        glm::mat4 GizmoDragStart{ 1.0f };

        bool IsBoxSelecting = false;
        NoxUI::UIVec2 BoxSelectStart{ 0.0f, 0.0f };
        NoxUI::UIVec2 BoxSelectEnd{ 0.0f, 0.0f };

        float LocationSnapWorldUnits() const;
        glm::dvec3 SnapLocation(const glm::dvec3& point) const;
    };

    class ViewportCanvas : public NoxUI::UIElement
    {
    public:
        struct Context
        {
            Renderer* Render = nullptr;
            EditorCamera* Camera = nullptr;
            Ref<Scene>* ActiveScene = nullptr;
            EditorSelection* Selection = nullptr;
            Entity* HoveredEntity = nullptr;
            ViewportToolState* Tools = nullptr;
            std::function<bool()> IsPlayModeFn;
            std::function<bool()> IsEditModeFn;
            std::function<bool()> ShowCameraPositionFn;
            std::function<bool()> ShowActiveFrameFn;
            std::function<int()> GridPlaneAxisFn;
            std::function<void()> OnSceneMutated;
            std::function<void(bool captured, int button)> OnCaptureChanged;
            // The Voxel Brush applied (true: an undo step to take) or not (the reason, for a notification).
            std::function<void(bool applied, const std::string& message)> OnVoxelBrush;
        };

        void Bind(const Context& ctx) { m_Ctx = ctx; }

        bool PickWorldPoint(glm::dvec3& out) const;
        void MeasureClick();
        // The Voxel Brush tool's click: the ray from the camera through the pointer into Scene::ApplyEditorVoxelBrush.
        void VoxelBrushClick();
        bool GizmoTakesMouse() const;
        // Render pixels per UI unit in the window this viewport is in (display scale x the editor's UI scale; 1 at 100 %):
        // the renderer, picking and the camera work in pixels, the UI in units. Read from its own context each update.
        float PixelScale() const { return m_PixelScale; }

        bool OnPointerMove(const NoxUI::UIPointerEvent& e) override;
        bool OnPointerLeave(const NoxUI::UIPointerEvent& e) override;
        bool OnPointerDown(const NoxUI::UIPointerEvent& e) override;
        bool OnPointerUp(const NoxUI::UIPointerEvent& e) override;

    protected:
        void OnUpdate(float dt) override;
        void OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme& theme) override;

    private:
        float m_PixelScale = 1.0f;

        enum class GizmoPart : uint8_t
        {
            None = 0,
            AxisX, AxisY, AxisZ,
            PlaneYZ, PlaneXZ, PlaneXY,
            FreeCenter
        };

        bool ComputeGizmoTransform(Entity selected, glm::mat4& outWorldRender) const;
        bool IsSplineKnotGizmoActive(Entity selected, glm::dvec3& outWorldPos) const;
        bool ClosestPointOnRotateRing(const NoxUI::UIVec2& mousePos, const glm::vec3& origin,
                                      const glm::vec3& u, const glm::vec3& v, float radius,
                                      const glm::mat4& viewProj, glm::vec3& outWorldPoint, float& inOutBestDistSq) const;
        bool RayFromScreen(const NoxUI::UIVec2& screenPos, glm::vec3& outOrigin, glm::vec3& outDir) const;
        bool ProjectPoint(const glm::vec3& renderPoint, const glm::mat4& viewProj, NoxUI::UIVec2& outScreen, float* outClipW = nullptr) const;
        float ComputeGizmoWorldScale(const glm::vec3& pivotRender, const glm::mat4& viewProj) const;
        GizmoPart HitTestGizmo(const NoxUI::UIVec2& mousePos, const glm::mat4& worldTransform) const;
        int HitTestAxisIndicator(const NoxUI::UIVec2& mousePos) const;
        void UpdateGizmoDrag(const NoxUI::UIVec2& mousePos);
        void ApplyEntityDelta(const glm::mat4& deltaRender, const glm::mat4& primaryWorldRender);
        void DrawTransformGizmo(NoxUI::UIDrawList& drawList) const;
        void DrawSceneIconsOverlay(NoxUI::UIDrawList& drawList) const;
        void DrawCameraPreviewPiP(NoxUI::UIDrawList& drawList) const;
        Entity HitTestSceneIcon(const NoxUI::UIVec2& mousePos, std::string* outLabel = nullptr) const;
        void DrawSplineEditOverlay(NoxUI::UIDrawList& drawList) const;
        bool HandleSplineEditPointerDown(const NoxUI::UIPointerEvent& e);
        bool HandleSplineEditPointerMove(const NoxUI::UIPointerEvent& e);
        bool HandleSplineEditPointerUp(const NoxUI::UIPointerEvent& e);
        void DrawAxisIndicator(NoxUI::UIDrawList& drawList) const;
        void DrawMeasureOverlay(NoxUI::UIDrawList& drawList) const;
        void DrawMeasureLine(NoxUI::UIDrawList& drawList, const glm::mat4& view, const glm::mat4& projection,
                             const glm::vec3& startRender, const glm::vec3& endRender, float minimumLength) const;
        void CommitClickSelection(bool shift, bool ctrl);
        void CommitBoxSelection(bool shift, bool ctrl);

        Context m_Ctx{};
        int m_HoveredAxisIdx = -1;
        Entity m_HoveredSceneIcon{};
        std::string m_HoveredSceneIconLabel;
        GizmoPart m_HoveredGizmo = GizmoPart::None;
        GizmoPart m_ActiveGizmo = GizmoPart::None;

        bool m_LeftTracking = false;
        NoxUI::UIVec2 m_LeftDownPos{ 0.0f, 0.0f };

        glm::mat4 m_DragInitialWorldRender{ 1.0f };
        glm::mat4 m_DragInitialEntityWorldRender{ 1.0f };
        glm::mat4 m_DragPrevWorldRender{ 1.0f };
        glm::vec3 m_DragOriginRender{ 0.0f };
        glm::vec3 m_DragAxisDirs[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
        glm::vec3 m_DragPlaneNormal{ 0.0f, 1.0f, 0.0f };
        glm::vec3 m_DragStartHit{ 0.0f };
        glm::vec2 m_DragPrevMousePos{ 0.0f, 0.0f };
        glm::vec3 m_DragRotateStartRadial{ 1.0f, 0.0f, 0.0f };
        glm::vec2 m_DragRotateScreenTangent{ 1.0f, 0.0f };
        float m_DragRotatePixelRadius = 100.0f;
        float m_DragRotateScreenSign = 1.0f;
        bool m_DragRotateCircularMode = true;
        float m_DragRotateAccumRad = 0.0f;
        float m_DragRotateAppliedDeg = 0.0f;
        float m_DragStartScalar = 0.0f;
        float m_DragStartMouseX = 0.0f;
        bool m_DraggingSplineGizmo = false;
    };

    // Overlay for non-active extra viewports (axis indicator, mini gizmo axes, status badge, click-to-activate).
    class ExtraViewportCanvas : public NoxUI::UIElement
    {
    public:
        struct Context
        {
            int Index = 0;
            Renderer* Render = nullptr;
            EditorCamera* Camera = nullptr;
            EditorSelection* Selection = nullptr;
            ViewportGizmoMode* GizmoMode = nullptr;
            bool* ShowCameraPosition = nullptr;
            uint32_t* ShowFlags = nullptr;
            int* ResolutionIndex = nullptr;
            bool* Realtime = nullptr;
            std::function<bool()> IsPlayModeFn;
            std::function<bool()> HasImageFn;
            std::function<void(int)> OnActivate;
        };

        void Bind(const Context& ctx) { m_Ctx = ctx; }

        bool OnPointerDown(const NoxUI::UIPointerEvent& e) override;
        bool OnMouseWheel(const NoxUI::UIPointerEvent& e) override;
        // Render pixels per UI unit in this viewport's window (as ViewportCanvas::PixelScale).
        float PixelScale() const { return m_PixelScale; }

    protected:
        void OnUpdate(float dt) override;
        void OnPaint(NoxUI::UIDrawList& drawList, const NoxUI::UITheme& theme) override;

    private:
        Context m_Ctx{};
        float m_PixelScale = 1.0f;
    };

    class ViewportOverlayToolbar
    {
    public:
        struct Callbacks
        {
            std::function<void(EditorViewMode)> SetViewMode;
            std::function<void()> SnapToFloor;
            std::function<void()> SnapToGrid;
            std::function<bool()> GetShowCameraPosition;
            std::function<void(bool)> SetShowCameraPosition;
        };

        Ref<NoxUI::UIElement> Build(Renderer* renderer, EditorCamera* camera, ViewportToolState* tools, Callbacks callbacks);
        void Sync();

    private:
        Renderer* m_Renderer = nullptr;
        EditorCamera* m_Camera = nullptr;
        ViewportToolState* m_Tools = nullptr;
        Callbacks m_Callbacks;

        std::array<Ref<UIVectorIconButton>, 4> m_GizmoButtons;
        Ref<UIVectorIconButton> m_SnapBtn;
        Ref<UIVectorIconButton> m_MeasureBtn;
        Ref<UIVectorIconButton> m_GridBtn;
        Ref<UIVectorIconButton> m_WireframeBtn;
        Ref<NoxUI::UIButton> m_ViewModeBtn;
        Ref<UIVectorIconButton> m_SettingsCogBtn;
        Ref<NoxUI::UIButton> m_UnfreezeBtn;
    };
}
