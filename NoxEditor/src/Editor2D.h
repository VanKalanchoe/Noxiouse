#pragma once
// The editor's 2D tools in the viewport (docs/plans/2D_Systems_Plan_2026-12.md): painting a tilemap's cells, dragging the points of a polygon
// collider / light occluder / line, and the outlines of what 2D entities do (colliders, camera limits and view, light radius, emission
// shapes, joints). Editor state only, not saved. The viewport's canvas (EditorViewport.cpp) asks it first for the left button and lets
// it draw over the picture; the settings are shown by the Tile Palette window and the Inspector's 2D cards.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Tilemap/TilemapEdit.h"
#include <NoxUI/Core/UIElement.h>
#include <NoxUI/Core/UIPlatform.h>

namespace NoxUI
{
    class UIDrawList;
}

namespace Nox
{
    class EditorCamera;
    class EditorSelection;
    class Renderer;
    class Scene;
    class TileSetAsset;
    struct TilemapComponent;

    enum class Editor2DMode : uint8_t { None, Tiles, Points };
    enum class TileTool : uint8_t { Pencil, Line, Rectangle, Bucket, Eraser, Picker, Terrain };

    class Editor2D
    {
    public:
        static Editor2D& Get();

        // What the viewport hands in with every call (its canvas knows them).
        struct View
        {
            Renderer* Render = nullptr;
            EditorCamera* Camera = nullptr;
            Scene* ActiveScene = nullptr;
            EditorSelection* Selection = nullptr;
            NoxUI::UIRect Bounds{};
            bool Editing = false;       // Edit mode (not Play)
            bool ShowGizmos = true;     // the viewport's Show > gizmos
            bool ShowColliders = false; // Show > Physics Colliders
        };

        // ---- The 2D view: the front view (looking along -Z) with a pixel grid and snapping to whole units.
        bool View2D = false;
        bool PixelSnap = true;   // moves land on whole world units
        bool SnapsToPixels() const { return View2D && PixelSnap; }
        float GridUnits() const; // the grid's step in world units: the selected tilemap's cell, else GridSize
        float GridSize = 16.0f;

        // ---- Tools
        Editor2DMode Mode = Editor2DMode::None;
        void SetMode(Editor2DMode mode);

        TileTool Tool = TileTool::Pencil;
        TilePattern Brush;              // what the pencil puts down at once: picked in the palette or from the map
        int32_t Terrain = -1;           // painted by TileTool::Terrain
        bool TerrainPath = false;       // the terrain brush joins only along the way it was dragged (roads), not everything beside it
        bool FillContiguous = true;     // the bucket: only cells that touch (off: every such tile in the map's bounds)
        bool Scatter = false;           // the pencil, line, rectangle and bucket put down one random tile of the brush per cell
        bool ShowGrid = true;           // cells around the pointer while painting

        // Which list the point tool edits, when an entity has several of them.
        enum class PointsOf : uint8_t { Polygon, Occluder, Line };
        PointsOf Points = PointsOf::Polygon;
        int32_t SelectedPoint = -1;
        // The entity's list (null: it has no such component), whether it is a closed outline, and whether it has any of the three.
        static std::vector<glm::vec2>* GetPoints(Entity entity, PointsOf which);
        static bool PointsClosed(Entity entity, PointsOf which);
        static bool HasPoints(Entity entity);
        // An outline to start from: the sprite's picture, else a square of a metre around the entity (a line: from left to right).
        static std::vector<glm::vec2> DefaultPoints(Entity entity, PointsOf which);

        // ---- Hooks (EditorLayer)
        std::function<void(const std::string& step)> OnEdited; // one undo step with this name
        std::function<void()> ShowPalette;                     // Window > Tile Palette
        std::function<void(const std::string& message)> Say;   // why nothing happened

        // ---- The viewport's canvas
        void Update(const View& view); // once a frame: follows the selection
        bool PointerDown(const View& view, const NoxUI::UIPointerEvent& e);
        bool PointerMove(const View& view, const NoxUI::UIPointerEvent& e);
        bool PointerUp(const View& view, const NoxUI::UIPointerEvent& e);
        void PointerLeave();
        void Paint(const View& view, NoxUI::UIDrawList& drawList);
        // A key while a 2D tool is on (false: not one of its keys): X / Y flip and R turns the brush, B L U G E I T pick the tool,
        // Delete removes the selected point, Escape takes a stroke back, then ends the tool.
        bool KeyDown(NoxUI::UIKey key, Entity primary);
        void FlipBrush(bool horizontal);
        void RotateBrush();
        bool DeleteSelectedPoint(Entity entity);

        // The point of the 2D plane (Z = 0) at a canvas position, on a whole pixel with Pixel Snapping.
        bool PlanePoint(const View& view, const NoxUI::UIVec2& screen, glm::dvec3& out) const;
        // The selected entity when it is a tilemap that can be painted (one selected, not locked).
        Entity PaintTarget(const View& view) const;
        bool IsStroking() const { return m_Stroking || m_DraggingPoint; }
        bool GetHoveredCell(glm::ivec2& cell) const { cell = m_Cell; return m_HasCell; }

        // The cells a brush covers when its middle is at `cell` (what the pencil does), and one tool action without a pointer: the
        // same edits the viewport's strokes make (tests, MCP).
        static glm::ivec2 BrushOrigin(const TilePattern& brush, glm::ivec2 cell) { return cell - (glm::max(brush.Size, glm::ivec2(1)) - 1) / 2; }
        // The brush's tile for a cell of an area: the pattern repeats from `origin`.
        static TileCell BrushCell(const TilePattern& brush, glm::ivec2 origin, glm::ivec2 cell);
        bool ApplyTool(TilemapComponent& map, const TileSetAsset& tileSet, TileTool tool, glm::ivec2 from, glm::ivec2 to, TileEditRecorder& recorder);

    private:
        // World positions to the canvas and back (one per call: the matrices are the frame's).
        struct Projector;
        bool CellUnder(const View& view, Entity target, const NoxUI::UIVec2& screen, glm::ivec2& cell) const;
        void EndStroke(bool keep);

        void PaintTilemap(const View& view, Entity target, NoxUI::UIDrawList& drawList) const;
        void PaintPoints(const View& view, Entity target, NoxUI::UIDrawList& drawList) const;
        void PaintGizmos(const View& view, NoxUI::UIDrawList& drawList) const;

        // The stroke going on. A dragged line or rectangle takes its last shape back and draws the new one on every move.
        bool m_Stroking = false;
        TileTool m_StrokeTool = TileTool::Pencil;
        glm::ivec2 m_StrokeStart{ 0 };
        glm::ivec2 m_StrokeLast{ 0 };
        std::shared_ptr<TilemapData> m_StrokeData;
        TileEditRecorder m_Recorder;
        std::vector<glm::ivec2> m_StrokePath; // the terrain brush's way; the cells scattered so far
        uint32_t m_ScatterSeed = 1;

        bool m_HasCell = false;
        glm::ivec2 m_Cell{ 0 };

        bool m_DraggingPoint = false;
        bool m_PointMoved = false;
        int32_t m_HoveredPoint = -1;
        int32_t m_HoveredSegment = -1;
        glm::vec2 m_HoveredOnSegment{ 0.0f };
        glm::vec2 m_PointBefore{ 0.0f }; // of a dragged point, for Escape
        bool m_PointAdded = false;       // this drag put it there
        uint64_t m_LastEntity = 0;
        float m_TileCell = 0.0f; // the selected tilemap's cell width (GridUnits)
    };
}
