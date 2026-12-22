#include "Editor2D.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_set>

#include "EditorSelection.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Renderer/EditorCamera.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Renderer/Texture2D.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Scene.h"
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Rendering/UIDrawList.h>

namespace Nox
{
    namespace
    {
        using NoxUI::UIVec2;

        void Line(NoxUI::UIDrawList& d, const glm::vec2& a, const glm::vec2& b, float thickness, const glm::vec4& color)
        {
            d.AddBezier(a, glm::mix(a, b, 1.0f / 3.0f), glm::mix(a, b, 2.0f / 3.0f), b, thickness, color);
        }

        glm::vec4 Accent() { return NoxUI::ThemeColor("ViewportBoxSelectBorder", { 1.0f, 0.63f, 0.16f, 0.86f }); }
        glm::vec4 ColliderColor() { return { 0.0f, 1.0f, 0.0f, 0.9f }; } // (as the other colliders: DrawPhysicsColliders3D)

        std::vector<glm::vec2> CirclePoints(const glm::vec2& centre, float radius, int count = 48)
        {
            std::vector<glm::vec2> points;
            for (int i = 0; i < count; ++i)
            {
                const float angle = static_cast<float>(i) / static_cast<float>(count) * 2.0f * std::numbers::pi_v<float>;
                points.push_back(centre + glm::vec2(std::cos(angle), std::sin(angle)) * radius);
            }
            return points;
        }

        std::vector<glm::vec2> BoxPoints(const glm::vec2& min, const glm::vec2& max) { return { min, { max.x, min.y }, max, { min.x, max.y } }; }

        std::vector<glm::vec2> CapsulePoints(const CapsuleCollider2DComponent& c)
        {
            // Two half circles joined by straight sides; a height below the diameter is a circle.
            const float straight = std::max(c.Height * 0.5f - c.Radius, 0.0f);
            std::vector<glm::vec2> points;
            for (const float end : { 1.0f, -1.0f })
                for (int i = 0; i <= 16; ++i)
                {
                    const float angle = (static_cast<float>(i) / 16.0f + (end > 0.0f ? 0.0f : 1.0f)) * std::numbers::pi_v<float>;
                    points.push_back(glm::vec2(std::cos(angle), std::sin(angle)) * c.Radius + glm::vec2(0.0f, end * straight));
                }
            for (glm::vec2& p : points)
                p = (c.Horizontal ? glm::vec2(p.y, -p.x) : p) + c.Offset;
            return points;
        }

        glm::dmat4 WorldOf(Entity entity)
        {
            return entity.HasComponent<WorldTransformComponent>() ? glm::dmat4(entity.GetComponent<WorldTransformComponent>().WorldMatrix) : glm::dmat4(1.0);
        }

        const TileSetAsset* LoadedTileSet(const TilemapComponent& map)
        {
            if (map.TileSet == 0 || AssetManager::RequestAsset(map.TileSet) != AssetState::Ready)
                return nullptr;
            return AssetManager::FindLoadedAsset<TileSetAsset>(map.TileSet);
        }

        float DistanceToSegment(const glm::vec2& p, const glm::vec2& a, const glm::vec2& b, float& along)
        {
            const glm::vec2 ab = b - a;
            const float length2 = glm::dot(ab, ab);
            along = length2 > 0.0f ? std::clamp(glm::dot(p - a, ab) / length2, 0.0f, 1.0f) : 0.0f;
            return glm::length(p - (a + ab * along));
        }
    }

    struct Editor2D::Projector
    {
        glm::mat4 ViewProj{ 1.0f };
        glm::mat4 Inverse{ 1.0f };
        glm::dvec3 Origin{ 0.0 };
        NoxUI::UIRect Bounds{};
        bool Valid = false;

        explicit Projector(const View& view) : Bounds(view.Bounds)
        {
            if (!view.Render || !view.Camera || Bounds.Width() <= 1.0f || Bounds.Height() <= 1.0f)
                return;
            Origin = view.Render->GetRenderOrigin();
            ViewProj = view.Camera->GetGizmoProjection() * view.Camera->GetGizmoView(Origin);
            Inverse = glm::inverse(ViewProj);
            Valid = true;
        }

        bool ToScreen(const glm::dvec3& world, glm::vec2& out) const
        {
            const glm::vec4 clip = ViewProj * glm::vec4(glm::vec3(world - Origin), 1.0f);
            if (!Valid || clip.w <= 0.01f)
                return false;
            const glm::vec2 ndc = glm::vec2(clip) / clip.w;
            out = { Bounds.Min.x + (ndc.x * 0.5f + 0.5f) * Bounds.Width(), Bounds.Min.y + (0.5f - ndc.y * 0.5f) * Bounds.Height() };
            return true;
        }

        // The point of an entity's own XY plane under the pointer.
        bool ToLocal(const glm::dmat4& world, const UIVec2& screen, glm::dvec2& out) const
        {
            if (!Valid)
                return false;
            const glm::vec2 ndc((screen.x - Bounds.Min.x) / Bounds.Width() * 2.0f - 1.0f, 1.0f - (screen.y - Bounds.Min.y) / Bounds.Height() * 2.0f);
            const glm::vec4 a = Inverse * glm::vec4(ndc, -1.0f, 1.0f), b = Inverse * glm::vec4(ndc, 1.0f, 1.0f);
            if (std::abs(a.w) < 1e-6f || std::abs(b.w) < 1e-6f || std::abs(glm::determinant(world)) < 1e-12)
                return false;
            const glm::dmat4 inverse = glm::inverse(world);
            const glm::dvec3 from(inverse * glm::dvec4(glm::dvec3(a / a.w) + Origin, 1.0));
            const glm::dvec3 to(inverse * glm::dvec4(glm::dvec3(b / b.w) + Origin, 1.0));
            const double dz = to.z - from.z;
            if (std::abs(dz) < 1e-9)
                return false; // (looking along the plane)
            out = glm::dvec2(from + (to - from) * (-from.z / dz));
            return true;
        }

        void Outline(NoxUI::UIDrawList& d, const glm::dmat4& world, const std::vector<glm::vec2>& points, bool closed, float thickness, const glm::vec4& color) const
        {
            for (size_t i = 0; i + (closed ? 0 : 1) < points.size(); ++i)
            {
                glm::vec2 a, b;
                if (ToScreen(glm::dvec3(world * glm::dvec4(points[i], 0.0, 1.0)), a) &&
                    ToScreen(glm::dvec3(world * glm::dvec4(points[(i + 1) % points.size()], 0.0, 1.0)), b))
                    Line(d, a, b, thickness, color);
            }
        }
    };

    Editor2D& Editor2D::Get()
    {
        static Editor2D tool;
        return tool;
    }

    float Editor2D::GridUnits() const { return m_TileCell > 0.0f ? m_TileCell : GridSize; }

    void Editor2D::SetMode(Editor2DMode mode)
    {
        if (Mode == mode)
            return;
        EndStroke(true);
        Mode = mode;
        SelectedPoint = m_HoveredPoint = m_HoveredSegment = -1;
        m_DraggingPoint = false;
        m_HasCell = false;
    }

    std::vector<glm::vec2>* Editor2D::GetPoints(Entity entity, PointsOf which)
    {
        if (!entity)
            return nullptr;
        switch (which)
        {
        case PointsOf::Polygon: return entity.HasComponent<PolygonCollider2DComponent>() ? &entity.GetComponent<PolygonCollider2DComponent>().Points : nullptr;
        case PointsOf::Occluder: return entity.HasComponent<LightOccluder2DComponent>() ? &entity.GetComponent<LightOccluder2DComponent>().Points : nullptr;
        case PointsOf::Line: return entity.HasComponent<LineRenderer2DComponent>() ? &entity.GetComponent<LineRenderer2DComponent>().Points : nullptr;
        }
        return nullptr;
    }

    bool Editor2D::PointsClosed(Entity entity, PointsOf which)
    {
        switch (which)
        {
        case PointsOf::Polygon: return entity.HasComponent<PolygonCollider2DComponent>() && !entity.GetComponent<PolygonCollider2DComponent>().Chain;
        case PointsOf::Occluder: return entity.HasComponent<LightOccluder2DComponent>() && entity.GetComponent<LightOccluder2DComponent>().Closed;
        case PointsOf::Line: return entity.HasComponent<LineRenderer2DComponent>() && entity.GetComponent<LineRenderer2DComponent>().Closed;
        }
        return false;
    }

    bool Editor2D::HasPoints(Entity entity)
    {
        return GetPoints(entity, PointsOf::Polygon) || GetPoints(entity, PointsOf::Occluder) || GetPoints(entity, PointsOf::Line);
    }

    std::vector<glm::vec2> Editor2D::DefaultPoints(Entity entity, PointsOf which)
    {
        glm::vec2 half(WorldUnits::FromMeters(0.5f));
        if (entity && entity.HasComponent<SpriteRendererComponent>())
        {
            // The sprite's picture: a frame of the sheet at its pixels per unit.
            const auto& sprite = entity.GetComponent<SpriteRendererComponent>();
            if (sprite.PixelsPerUnit <= 0.0f)
                half = glm::vec2(0.5f); // (the 1 x 1 quad)
            else if (sprite.Texture != 0)
                if (const Ref<Texture2D> texture = AssetManager::GetAsset<Texture2D>(sprite.Texture))
                    half = glm::vec2(static_cast<float>(texture->GetFullWidth()), static_cast<float>(texture->GetFullHeight())) / sprite.PixelsPerUnit * 0.5f;
        }
        if (which == PointsOf::Line)
            return { { -half.x, 0.0f }, { half.x, 0.0f } };
        return BoxPoints(-half, half);
    }

    // ---- Tiles

    TileCell Editor2D::BrushCell(const TilePattern& brush, glm::ivec2 origin, glm::ivec2 cell)
    {
        if (brush.Cells.empty() || brush.Size.x <= 0 || brush.Size.y <= 0)
            return {};
        return brush.Get(((cell - origin) % brush.Size + brush.Size) % brush.Size);
    }

    bool Editor2D::ApplyTool(TilemapComponent& map, const TileSetAsset& tileSet, TileTool tool, glm::ivec2 from, glm::ivec2 to, TileEditRecorder& recorder)
    {
        if (!map.Data)
            map.Data = std::make_shared<TilemapData>();
        TilemapData& data = *map.Data;
        const TileGrid grid(tileSet.Data, map.CellSize, map.PixelsPerUnit);
        if (tool == TileTool::Terrain)
        {
            if (Terrain < 0 || Terrain >= static_cast<int32_t>(tileSet.Data.Terrains.size()))
                return false;
            const std::vector<glm::ivec2> cells = TilemapEdit::LineCells(grid, from, to);
            if (!TerrainPath)
                return TilemapEdit::SetTerrain(data, grid, tileSet.GetTerrainLookup(), Terrain, cells, &recorder);
            // (the whole way again: how a cell joins depends on the next one)
            recorder.Cancel(data);
            if (!m_Stroking)
                m_StrokePath.clear();
            for (const glm::ivec2& cell : cells)
                if (m_StrokePath.empty() || m_StrokePath.back() != cell)
                    m_StrokePath.push_back(cell);
            return TilemapEdit::SetTerrainPath(data, tileSet.Data, tileSet.GetTerrainLookup(), Terrain, m_StrokePath, &recorder);
        }
        if (tool == TileTool::Eraser)
        {
            const glm::ivec2 size = glm::max(Brush.Size, glm::ivec2(1));
            for (const glm::ivec2& cell : TilemapEdit::LineCells(grid, from, to))
            {
                const glm::ivec2 origin = BrushOrigin(Brush, cell);
                TilemapEdit::PaintRect(data, origin, origin + size - 1, {}, &recorder);
            }
            return true;
        }
        if (Brush.Cells.empty() || tool == TileTool::Picker)
            return false;

        std::vector<glm::ivec2> cells;
        glm::ivec2 origin = BrushOrigin(Brush, from);
        if (tool == TileTool::Bucket)
        {
            // Inside the painted part of the map: an empty area has no other end.
            glm::ivec2 low = from, high = from, mapLow, mapHigh;
            if (data.GetBounds(mapLow, mapHigh))
            {
                low = glm::min(low, mapLow);
                high = glm::max(high, mapHigh);
            }
            cells = TilemapEdit::BucketCells(data, grid, from, low, high, FillContiguous);
        }
        else if (tool == TileTool::Rectangle)
        {
            cells = TilemapEdit::RectCells(from, to);
            origin = glm::min(from, to);
        }
        else
        {
            cells = TilemapEdit::LineCells(grid, from, to);
            if (!Scatter && Brush.Size != glm::ivec2(1))
            {
                // A stamp of several tiles: whole ones side by side, not over each other along the way. Counted from where the stroke
                // began, so a slow and a fast stroke give the same picture.
                const glm::ivec2 base = BrushOrigin(Brush, m_Stroking ? m_StrokeStart : from);
                std::unordered_set<glm::ivec2, TilemapData::CoordHash> stamped;
                for (const glm::ivec2& cell : cells)
                {
                    const glm::ivec2 step(glm::floor(glm::vec2(BrushOrigin(Brush, cell) - base) / glm::vec2(Brush.Size) + 0.5f));
                    if (stamped.insert(step).second)
                        TilemapEdit::Paste(data, Brush, base + step * Brush.Size, &recorder);
                }
                return true;
            }
        }

        if (Scatter)
        {
            std::vector<TileCell> tiles;
            std::copy_if(Brush.Cells.begin(), Brush.Cells.end(), std::back_inserter(tiles), [](const TileCell& tile) { return !tile.IsEmpty(); });
            // (cells this stroke already filled keep their tile while the pointer moves on)
            const bool pencil = tool == TileTool::Pencil && m_Stroking;
            if (pencil)
                std::erase_if(cells, [this](const glm::ivec2& cell) { return std::find(m_StrokePath.begin(), m_StrokePath.end(), cell) != m_StrokePath.end(); });
            TilemapEdit::PaintRandom(data, tileSet.Data, cells, tiles, m_ScatterSeed, &recorder);
            if (pencil)
                m_StrokePath.insert(m_StrokePath.end(), cells.begin(), cells.end());
            return true;
        }
        for (const glm::ivec2& cell : cells)
            if (const TileCell tile = BrushCell(Brush, origin, cell); !tile.IsEmpty())
                recorder.Set(data, cell, tile);
        return true;
    }

    Entity Editor2D::PaintTarget(const View& view) const
    {
        if (Mode != Editor2DMode::Tiles || !view.Editing || !view.Selection || view.Selection->Count() != 1)
            return {};
        Entity entity = view.Selection->GetPrimary();
        return entity && entity.HasComponent<TilemapComponent>() ? entity : Entity{};
    }

    bool Editor2D::PlanePoint(const View& view, const UIVec2& screen, glm::dvec3& out) const
    {
        glm::dvec2 point;
        if (!Projector(view).ToLocal(glm::dmat4(1.0), screen, point))
            return false;
        out = glm::dvec3(SnapsToPixels() ? glm::round(point) : point, 0.0);
        return true;
    }

    bool Editor2D::CellUnder(const View& view, Entity target, const UIVec2& screen, glm::ivec2& cell) const
    {
        const auto& map = target.GetComponent<TilemapComponent>();
        const TileSetAsset* tileSet = LoadedTileSet(map);
        glm::dvec2 local;
        if (!tileSet || !Projector(view).ToLocal(WorldOf(target), screen, local))
            return false;
        cell = TileGrid(tileSet->Data, map.CellSize, map.PixelsPerUnit).LocalToCell(local);
        return true;
    }

    void Editor2D::EndStroke(bool keep)
    {
        if (!m_Stroking)
            return;
        m_Stroking = false;
        m_StrokePath.clear();
        const std::shared_ptr<TilemapData> data = std::move(m_StrokeData);
        m_StrokeData.reset();
        if (!data)
            return;
        if (!keep)
        {
            m_Recorder.Cancel(*data);
            return;
        }
        ++m_ScatterSeed;
        if (!m_Recorder.Finish(*data).empty() && OnEdited)
            OnEdited(m_StrokeTool == TileTool::Eraser ? "Erase Tiles" : m_StrokeTool == TileTool::Bucket ? "Fill Tiles"
                     : m_StrokeTool == TileTool::Terrain ? "Paint Terrain" : "Paint Tiles");
    }

    void Editor2D::Update(const View& view)
    {
        Entity primary = view.Selection ? view.Selection->GetPrimary() : Entity{};
        const uint64_t id = primary ? static_cast<uint64_t>(primary.GetUUID()) : 0;
        if (id != m_LastEntity)
        {
            m_LastEntity = id;
            EndStroke(true);
            SelectedPoint = m_HoveredPoint = m_HoveredSegment = -1;
            m_DraggingPoint = false;
            // The tool goes with what it was for: it ends when something without tiles / points is selected.
            if (Mode == Editor2DMode::Points && !GetPoints(primary, Points))
                SetMode(Editor2DMode::None);
            if (Mode == Editor2DMode::Tiles && primary && !primary.HasComponent<TilemapComponent>())
                SetMode(Editor2DMode::None);
        }
        // (undo, a started game or another scene replaced the cells under a stroke: nothing of it may go into the new ones)
        if (m_Stroking && (!view.Editing || !primary || !primary.HasComponent<TilemapComponent>() || primary.GetComponent<TilemapComponent>().Data != m_StrokeData))
            EndStroke(false);
        // (undo may have taken points away)
        if (Mode == Editor2DMode::Points)
        {
            const std::vector<glm::vec2>* points = GetPoints(primary, Points);
            const int32_t count = points ? static_cast<int32_t>(points->size()) : 0;
            if (SelectedPoint >= count)
                SelectedPoint = -1;
            if (m_HoveredPoint >= count || m_HoveredSegment >= count)
                m_HoveredPoint = m_HoveredSegment = -1;
        }

        m_TileCell = 0.0f;
        if (primary && primary.HasComponent<TilemapComponent>())
        {
            const auto& map = primary.GetComponent<TilemapComponent>();
            if (const TileSetAsset* tileSet = LoadedTileSet(map))
                m_TileCell = TileGrid(tileSet->Data, map.CellSize, map.PixelsPerUnit).CellSize.x;
        }
    }

    bool Editor2D::PointerDown(const View& view, const NoxUI::UIPointerEvent& e)
    {
        if (e.Button != 1 || !view.Editing || Mode == Editor2DMode::None)
            return false;
        const bool ctrl = (e.Modifiers & NoxUI::UIMod::Ctrl) != 0, shift = (e.Modifiers & NoxUI::UIMod::Shift) != 0;
        auto say = [this](const char* message)
        {
            if (Say)
                Say(message);
            return true; // (a click must not select what is under it while the tool is on)
        };

        if (Mode == Editor2DMode::Tiles)
        {
            Entity target = PaintTarget(view);
            if (!target)
                return say("Select one Tilemap to paint.");
            auto& map = target.GetComponent<TilemapComponent>();
            const TileSetAsset* tileSet = LoadedTileSet(map);
            if (!tileSet)
                return say(map.TileSet == 0 ? "This Tilemap has no Tile Set." : "The Tile Set is not loaded.");
            glm::ivec2 cell;
            if (!CellUnder(view, target, e.Position, cell))
                return true;
            // Ctrl picks and Shift draws a line, whatever the tool (Godot's modifiers).
            m_StrokeTool = ctrl ? TileTool::Picker : shift && Tool == TileTool::Pencil ? TileTool::Line : Tool;
            if (m_StrokeTool != TileTool::Picker && m_StrokeTool != TileTool::Eraser && m_StrokeTool != TileTool::Terrain && Brush.Cells.empty())
                return say("Pick a tile in the Tile Palette first.");
            if (m_StrokeTool == TileTool::Terrain)
            {
                if (Terrain < 0 || Terrain >= static_cast<int32_t>(tileSet->Data.Terrains.size()))
                    return say("Pick a terrain in the Tile Palette first.");
                if (!tileSet->GetTerrainLookup().HasTiles(Terrain))
                    return say("No tile of the Tile Set belongs to this terrain yet.");
            }
            if (!map.Data)
                map.Data = std::make_shared<TilemapData>();
            m_Stroking = true;
            m_StrokeData = map.Data;
            m_StrokePath.clear();
            m_StrokeStart = m_StrokeLast = m_Cell = cell;
            m_HasCell = true;
            if (m_StrokeTool != TileTool::Picker)
                ApplyTool(map, *tileSet, m_StrokeTool, cell, cell, m_Recorder);
            return true;
        }

        Entity entity = view.Selection ? view.Selection->GetPrimary() : Entity{};
        std::vector<glm::vec2>* points = GetPoints(entity, Points);
        if (!points)
            return false;
        PointerMove(view, e); // (what is under the pointer now: it may not have moved since the points changed)
        m_PointMoved = m_PointAdded = false;
        if (m_HoveredPoint >= 0)
            SelectedPoint = m_HoveredPoint;
        else if (m_HoveredSegment >= 0)
        {
            points->insert(points->begin() + m_HoveredSegment + 1, m_HoveredOnSegment);
            SelectedPoint = m_HoveredSegment + 1;
            m_PointMoved = m_PointAdded = true;
        }
        else
        {
            SelectedPoint = -1;
            return false; // (empty space: selects entities as usual)
        }
        m_PointBefore = (*points)[static_cast<size_t>(SelectedPoint)];
        m_DraggingPoint = true;
        return true;
    }

    bool Editor2D::PointerMove(const View& view, const NoxUI::UIPointerEvent& e)
    {
        if (!view.Editing || Mode == Editor2DMode::None)
            return false;
        if (Mode == Editor2DMode::Tiles)
        {
            Entity target = PaintTarget(view);
            m_HasCell = target && CellUnder(view, target, e.Position, m_Cell);
            if (!m_Stroking)
                return false;
            if (!m_HasCell || m_Cell == m_StrokeLast)
                return true;
            auto& map = target.GetComponent<TilemapComponent>();
            if (const TileSetAsset* tileSet = LoadedTileSet(map); tileSet && map.Data == m_StrokeData)
            {
                if (m_StrokeTool == TileTool::Line || m_StrokeTool == TileTool::Rectangle)
                {
                    m_Recorder.Cancel(*m_StrokeData);
                    ApplyTool(map, *tileSet, m_StrokeTool, m_StrokeStart, m_Cell, m_Recorder);
                }
                else if (m_StrokeTool != TileTool::Bucket && m_StrokeTool != TileTool::Picker)
                    ApplyTool(map, *tileSet, m_StrokeTool, m_StrokeLast, m_Cell, m_Recorder);
            }
            m_StrokeLast = m_Cell;
            return true;
        }

        Entity entity = view.Selection ? view.Selection->GetPrimary() : Entity{};
        std::vector<glm::vec2>* points = GetPoints(entity, Points);
        const Projector projector(view);
        if (!points || !projector.Valid)
            return false;
        const glm::dmat4 world = WorldOf(entity);
        if (m_DraggingPoint)
        {
            glm::dvec2 local;
            if (SelectedPoint >= 0 && SelectedPoint < static_cast<int32_t>(points->size()) && projector.ToLocal(world, e.Position, local))
            {
                if (SnapsToPixels())
                    local = glm::round(local);
                glm::vec2& point = (*points)[static_cast<size_t>(SelectedPoint)];
                m_PointMoved |= point != glm::vec2(local);
                point = glm::vec2(local);
            }
            return true;
        }
        m_HoveredPoint = m_HoveredSegment = -1;
        std::vector<glm::vec2> screen(points->size());
        for (size_t i = 0; i < points->size(); ++i)
            if (!projector.ToScreen(glm::dvec3(world * glm::dvec4((*points)[i], 0.0, 1.0)), screen[i]))
                return false;
        float best = 10.0f;
        for (size_t i = 0; i < screen.size(); ++i)
            if (const float distance = glm::length(screen[i] - e.Position); distance < best)
            {
                best = distance;
                m_HoveredPoint = static_cast<int32_t>(i);
            }
        if (m_HoveredPoint >= 0)
            return false;
        best = 7.0f;
        for (size_t i = 0; i + (PointsClosed(entity, Points) ? 0 : 1) < screen.size(); ++i)
        {
            const size_t next = (i + 1) % screen.size();
            float along = 0.0f;
            if (const float distance = DistanceToSegment(e.Position, screen[i], screen[next], along); distance < best)
            {
                best = distance;
                m_HoveredSegment = static_cast<int32_t>(i);
                m_HoveredOnSegment = glm::mix((*points)[i], (*points)[next], along);
                if (SnapsToPixels())
                    m_HoveredOnSegment = glm::round(m_HoveredOnSegment);
            }
        }
        return false;
    }

    bool Editor2D::PointerUp(const View& view, const NoxUI::UIPointerEvent& e)
    {
        if (e.Button != 1)
            return false;
        if (m_DraggingPoint)
        {
            m_DraggingPoint = false;
            if (m_PointMoved && OnEdited)
                OnEdited(m_PointAdded ? "Add Point" : "Move Point");
            m_PointMoved = m_PointAdded = false;
            return true;
        }
        if (!m_Stroking)
            return false;
        if (m_StrokeTool == TileTool::Picker && m_StrokeData && PaintTarget(view))
        {
            // What was dragged over becomes the brush (one click: one tile; empty cells: the eraser, as in Godot).
            TilePattern picked = TilemapEdit::Copy(*m_StrokeData, m_StrokeStart, m_StrokeLast);
            if (std::any_of(picked.Cells.begin(), picked.Cells.end(), [](const TileCell& tile) { return !tile.IsEmpty(); }))
            {
                Brush = std::move(picked);
                if (Tool == TileTool::Picker || Tool == TileTool::Eraser || Tool == TileTool::Terrain)
                    Tool = TileTool::Pencil;
            }
            else
                Tool = TileTool::Eraser;
        }
        EndStroke(true);
        return true;
    }

    void Editor2D::PointerLeave()
    {
        m_HasCell = m_Stroking && m_HasCell;
        m_HoveredPoint = m_HoveredSegment = -1;
    }

    void Editor2D::FlipBrush(bool horizontal)
    {
        if (!Brush.Cells.empty())
            Brush = TilemapEdit::FlipPattern(Brush, horizontal);
    }

    void Editor2D::RotateBrush()
    {
        if (!Brush.Cells.empty())
            Brush = TilemapEdit::RotatePattern(Brush, true);
    }

    bool Editor2D::DeleteSelectedPoint(Entity entity)
    {
        std::vector<glm::vec2>* points = Mode == Editor2DMode::Points ? GetPoints(entity, Points) : nullptr;
        if (!points || SelectedPoint < 0 || SelectedPoint >= static_cast<int32_t>(points->size()))
            return false;
        points->erase(points->begin() + SelectedPoint);
        SelectedPoint = points->empty() ? -1 : std::min(SelectedPoint, static_cast<int32_t>(points->size()) - 1);
        m_HoveredPoint = m_HoveredSegment = -1;
        m_DraggingPoint = false;
        if (OnEdited)
            OnEdited("Delete Point");
        return true;
    }

    bool Editor2D::KeyDown(NoxUI::UIKey key, Entity primary)
    {
        using NoxUI::UIKey;
        if (Mode == Editor2DMode::None)
            return false;
        if (key == UIKey::Escape)
        {
            if (m_Stroking)
                EndStroke(false);
            else if (m_DraggingPoint)
            {
                if (std::vector<glm::vec2>* points = GetPoints(primary, Points); points && SelectedPoint >= 0 && SelectedPoint < static_cast<int32_t>(points->size()))
                {
                    if (m_PointAdded)
                        points->erase(points->begin() + SelectedPoint);
                    else
                        (*points)[static_cast<size_t>(SelectedPoint)] = m_PointBefore;
                }
                SelectedPoint = m_PointAdded ? -1 : SelectedPoint;
                m_DraggingPoint = m_PointMoved = m_PointAdded = false;
            }
            else
                SetMode(Editor2DMode::None);
            return true;
        }
        if (Mode == Editor2DMode::Points)
            return key == UIKey::Delete && DeleteSelectedPoint(primary);
        switch (key)
        {
        case UIKey::X: FlipBrush(true); return true;
        case UIKey::Y: FlipBrush(false); return true;
        case UIKey::R: RotateBrush(); return true;
        case UIKey::B: Tool = TileTool::Pencil; return true;
        case UIKey::L: Tool = TileTool::Line; return true;
        case UIKey::U: Tool = TileTool::Rectangle; return true;
        case UIKey::G: Tool = TileTool::Bucket; return true;
        case UIKey::E: Tool = TileTool::Eraser; return true;
        case UIKey::I: Tool = TileTool::Picker; return true;
        case UIKey::T: Tool = TileTool::Terrain; return true;
        case UIKey::Delete: return true; // (while painting it must not delete the tilemap)
        default: return false;
        }
    }

    // ---- Drawing over the picture

    void Editor2D::Paint(const View& view, NoxUI::UIDrawList& drawList)
    {
        if (!view.ActiveScene || !view.Editing)
            return;
        PaintGizmos(view, drawList);
        if (Entity target = PaintTarget(view))
            PaintTilemap(view, target, drawList);
        if (Mode == Editor2DMode::Points && view.Selection)
            if (Entity entity = view.Selection->GetPrimary(); GetPoints(entity, Points))
                PaintPoints(view, entity, drawList);
    }

    void Editor2D::PaintTilemap(const View& view, Entity target, NoxUI::UIDrawList& d) const
    {
        const auto& map = target.GetComponent<TilemapComponent>();
        const TileSetAsset* tileSet = LoadedTileSet(map);
        const Projector projector(view);
        if (!tileSet || !projector.Valid || !m_HasCell)
            return;
        const TileGrid grid(tileSet->Data, map.CellSize, map.PixelsPerUnit);
        const glm::dmat4 world = WorldOf(target);
        const std::vector<glm::vec2> outline = grid.GetOutline();
        auto cellOutline = [&](glm::ivec2 cell)
        {
            const glm::vec2 centre(grid.CellToLocal(cell));
            std::vector<glm::vec2> points = outline;
            for (glm::vec2& p : points)
                p += centre;
            return points;
        };

        if (ShowGrid)
        {
            // The cells around the pointer, fading out: where a tile will land, without covering the picture with lines.
            const glm::vec4 line = NoxUI::ThemeColor("ViewportTileGrid", { 1.0f, 1.0f, 1.0f, 0.30f });
            const glm::dvec2 under = grid.CellToLocal(m_Cell);
            constexpr int kReach = 7;
            for (int y = -kReach; y <= kReach; ++y)
                for (int x = -kReach; x <= kReach; ++x)
                {
                    const glm::ivec2 cell = m_Cell + glm::ivec2(x, y);
                    const float away = static_cast<float>(glm::length((grid.CellToLocal(cell) - under) / glm::dvec2(grid.CellSize))) / static_cast<float>(kReach);
                    if (away >= 1.0f)
                        continue;
                    glm::vec4 color = line;
                    color.a *= 1.0f - away;
                    projector.Outline(d, world, cellOutline(cell), true, 1.0f, color);
                }
        }

        const TileTool tool = m_Stroking ? m_StrokeTool : Tool;
        std::vector<glm::ivec2> marked;
        if (m_Stroking && (tool == TileTool::Rectangle || tool == TileTool::Picker))
        {
            if (grid.Shape == TileShape::Square)
            {
                glm::vec2 low(1e30f), high(-1e30f);
                for (const glm::ivec2& corner : { m_StrokeStart, m_Cell })
                    for (const glm::vec2& p : cellOutline(corner))
                    {
                        low = glm::min(low, p);
                        high = glm::max(high, p);
                    }
                projector.Outline(d, world, BoxPoints(low, high), true, 2.0f, Accent());
                return;
            }
            marked = TilemapEdit::RectCells(m_StrokeStart, m_Cell);
            if (marked.size() > 1024)
                marked.resize(1024); // (a frame's worth of outlines; all the cells themselves are painted)
        }
        else if (tool == TileTool::Pencil || tool == TileTool::Eraser || tool == TileTool::Line)
        {
            const glm::ivec2 size = Scatter && tool != TileTool::Eraser ? glm::ivec2(1) : glm::max(Brush.Size, glm::ivec2(1));
            const glm::ivec2 origin = m_Cell - (size - 1) / 2;
            for (int y = 0; y < size.y; ++y)
                for (int x = 0; x < size.x; ++x)
                    if (tool == TileTool::Eraser || size == glm::ivec2(1) || Brush.Cells.empty() || !Brush.Get({ x, y }).IsEmpty())
                        marked.push_back(origin + glm::ivec2(x, y));
        }
        else
            marked.push_back(m_Cell);
        const glm::vec4 color = tool == TileTool::Eraser ? NoxUI::ThemeColor("ViewportErase", { 0.95f, 0.36f, 0.32f, 0.95f }) : Accent();
        for (const glm::ivec2& cell : marked)
            projector.Outline(d, world, cellOutline(cell), true, 2.0f, color);
    }

    void Editor2D::PaintPoints(const View& view, Entity entity, NoxUI::UIDrawList& d) const
    {
        const std::vector<glm::vec2>& points = *GetPoints(entity, Points);
        const Projector projector(view);
        const glm::dmat4 world = WorldOf(entity);
        projector.Outline(d, world, points, PointsClosed(entity, Points), 2.0f, Accent());
        auto dot = [&](const glm::vec2& local, float radius, const glm::vec4& color)
        {
            glm::vec2 screen;
            if (projector.ToScreen(glm::dvec3(world * glm::dvec4(local, 0.0, 1.0)), screen))
                d.AddRoundedRect(screen - radius, screen + radius, color, glm::vec4(radius), 1.5f, { 0.0f, 0.0f, 0.0f, 0.65f });
        };
        for (size_t i = 0; i < points.size(); ++i)
        {
            const int32_t index = static_cast<int32_t>(i);
            dot(points[i], index == SelectedPoint || index == m_HoveredPoint ? 7.0f : 5.0f, index == SelectedPoint ? Accent() : glm::vec4(1.0f));
        }
        if (m_HoveredSegment >= 0 && !m_DraggingPoint)
            dot(m_HoveredOnSegment, 5.0f, { 1.0f, 1.0f, 1.0f, 0.55f });
    }

    void Editor2D::PaintGizmos(const View& view, NoxUI::UIDrawList& d) const
    {
        const Projector projector(view);
        if (!projector.Valid)
            return;
        Scene& scene = *view.ActiveScene;
        // Colliders as outlines: all of them with Show > Physics Colliders (box and circle are drawn with the scene then), the
        // selected entity's always.
        auto colliders = [&](Entity entity, bool boxAndCircle)
        {
            const glm::dmat4 world = WorldOf(entity);
            if (boxAndCircle && entity.HasComponent<BoxCollider2DComponent>())
            {
                const auto& box = entity.GetComponent<BoxCollider2DComponent>();
                projector.Outline(d, world, BoxPoints(box.Offset - box.Size, box.Offset + box.Size), true, 1.5f, ColliderColor());
            }
            if (boxAndCircle && entity.HasComponent<CircleCollider2DComponent>())
            {
                const auto& circle = entity.GetComponent<CircleCollider2DComponent>();
                projector.Outline(d, world, CirclePoints(circle.Offset, circle.Radius), true, 1.5f, ColliderColor());
            }
            if (entity.HasComponent<CapsuleCollider2DComponent>())
                projector.Outline(d, world, CapsulePoints(entity.GetComponent<CapsuleCollider2DComponent>()), true, 1.5f, ColliderColor());
            if (entity.HasComponent<PolygonCollider2DComponent>())
            {
                const auto& polygon = entity.GetComponent<PolygonCollider2DComponent>();
                projector.Outline(d, world, polygon.Points, !polygon.Chain, 1.5f, ColliderColor());
            }
        };
        if (view.ShowColliders)
        {
            for (auto handle : scene.GetAllEntitiesWith<CapsuleCollider2DComponent>())
                colliders(Entity(handle, &scene), false);
            for (auto handle : scene.GetAllEntitiesWith<PolygonCollider2DComponent>())
                if (Entity entity(handle, &scene); !entity.HasComponent<CapsuleCollider2DComponent>())
                    colliders(entity, false);
        }
        if (!view.ShowGizmos || !view.Selection)
            return;
        for (Entity entity : view.Selection->GetEntities())
        {
            if (!entity)
                continue;
            const glm::dmat4 world = WorldOf(entity);
            const glm::dmat4 at = glm::translate(glm::dmat4(1.0), glm::dvec3(world[3]));
            if (!view.ShowColliders)
                colliders(entity, true);

            if (entity.HasComponent<CameraComponent>() && entity.HasComponent<Camera2DComponent>())
            {
                // What the camera shows, and the limits it never leaves.
                const auto& camera = entity.GetComponent<CameraComponent>().Camera;
                const auto& camera2D = entity.GetComponent<Camera2DComponent>();
                if (camera.GetProjectionType() == SceneCamera::ProjectionType::Orthographic)
                {
                    const float aspect = camera.GetAspectRatio() > 0.0f ? camera.GetAspectRatio() : 16.0f / 9.0f;
                    const float height = camera.GetOrthographicSize() * 0.5f / std::max(camera2D.Zoom, 0.0001f);
                    projector.Outline(d, at, BoxPoints({ -height * aspect, -height }, { height * aspect, height }), true, 1.5f,
                                      NoxUI::ThemeColor("ViewportCamera2D", { 0.78f, 0.52f, 0.95f, 0.95f }));
                }
                if (camera2D.LimitEnabled)
                    projector.Outline(d, glm::dmat4(1.0), BoxPoints(camera2D.LimitMin, camera2D.LimitMax), true, 2.0f,
                                      NoxUI::ThemeColor("ViewportCameraLimits", { 0.95f, 0.85f, 0.30f, 0.95f }));
            }
            if (entity.HasComponent<Light2DComponent>())
            {
                const auto& light = entity.GetComponent<Light2DComponent>();
                const glm::vec4 color(glm::mix(light.Color, glm::vec3(1.0f), 0.25f), 0.9f);
                const float turn = static_cast<float>(std::atan2(world[0].y, world[0].x));
                const glm::vec2 forward(std::cos(turn), std::sin(turn));
                if (light.Type == Light2DComponent::Kind::Point)
                {
                    projector.Outline(d, at, CirclePoints({}, light.Radius), true, 1.5f, color);
                    if (light.InnerRadius > 0.0f)
                        projector.Outline(d, at, CirclePoints({}, light.InnerRadius), true, 1.0f, { glm::vec3(color), 0.45f });
                }
                else if (light.Type == Light2DComponent::Kind::Spot)
                {
                    const float half = glm::radians(light.SpotAngleDegrees) * 0.5f;
                    std::vector<glm::vec2> cone{ glm::vec2(0.0f) };
                    for (int i = 0; i <= 24; ++i)
                    {
                        const float angle = turn - half + 2.0f * half * static_cast<float>(i) / 24.0f;
                        cone.push_back(glm::vec2(std::cos(angle), std::sin(angle)) * light.Radius);
                    }
                    projector.Outline(d, at, cone, true, 1.5f, color);
                }
                else
                {
                    const float length = WorldUnits::FromMeters(1.5f);
                    const glm::vec2 tip = forward * length, side(-forward.y, forward.x), back = tip - forward * length * 0.2f;
                    projector.Outline(d, at, { glm::vec2(0.0f), tip }, false, 2.0f, color);
                    projector.Outline(d, at, { back + side * length * 0.12f, tip, back - side * length * 0.12f }, false, 2.0f, color);
                }
            }
            if (entity.HasComponent<LightOccluder2DComponent>())
            {
                const auto& occluder = entity.GetComponent<LightOccluder2DComponent>();
                projector.Outline(d, world, occluder.Points, occluder.Closed, 1.5f, NoxUI::ThemeColor("ViewportOccluder2D", { 0.45f, 0.80f, 0.95f, 0.95f }));
            }
            if (entity.HasComponent<LineRenderer2DComponent>())
            {
                const auto& line = entity.GetComponent<LineRenderer2DComponent>();
                projector.Outline(d, world, line.Points, line.Closed, 1.0f, { 1.0f, 1.0f, 1.0f, 0.5f });
            }
            if (entity.HasComponent<Particles2DComponent>())
            {
                const auto& particles = entity.GetComponent<Particles2DComponent>();
                const glm::vec4 color = NoxUI::ThemeColor("ViewportParticles2D", { 0.95f, 0.65f, 0.35f, 0.95f });
                if (particles.EmissionShape == Particles2DComponent::Shape::Box)
                    projector.Outline(d, world, BoxPoints(-particles.EmissionExtents, particles.EmissionExtents), true, 1.5f, color);
                else if (particles.EmissionShape != Particles2DComponent::Shape::Point)
                    projector.Outline(d, world, CirclePoints({}, particles.EmissionExtents.x), true, 1.5f, color);
                // The spread around the direction.
                for (const float side : { -1.0f, 1.0f })
                {
                    const float angle = glm::radians(particles.DirectionDegrees + side * particles.SpreadDegrees);
                    projector.Outline(d, world, { glm::vec2(0.0f), glm::vec2(std::cos(angle), std::sin(angle)) * WorldUnits::FromMeters(1.0f) }, false, 1.0f, color);
                }
            }
            if (entity.HasComponent<Joint2DComponent>())
            {
                const auto& joint = entity.GetComponent<Joint2DComponent>();
                const glm::vec4 color = NoxUI::ThemeColor("ViewportJoint2D", { 0.40f, 0.90f, 0.85f, 0.95f });
                glm::dvec3 other(joint.ConnectedAnchor, world[3].z);
                if (joint.ConnectedBody != 0)
                    if (Entity body = scene.GetEntityByUUID(joint.ConnectedBody))
                        other = glm::dvec3(WorldOf(body) * glm::dvec4(joint.ConnectedAnchor, 0.0, 1.0));
                glm::vec2 a, b;
                const bool hasA = projector.ToScreen(glm::dvec3(world * glm::dvec4(joint.Anchor, 0.0, 1.0)), a), hasB = projector.ToScreen(other, b);
                if (hasA && hasB)
                    Line(d, a, b, 1.5f, color);
                if (hasA)
                    d.AddRoundedRect(a - 5.0f, a + 5.0f, color, glm::vec4(5.0f), 1.5f, { 0.0f, 0.0f, 0.0f, 0.65f });
                if (hasB)
                    d.AddRoundedRect(b - 4.0f, b + 4.0f, { 0.0f, 0.0f, 0.0f, 0.0f }, glm::vec4(4.0f), 1.5f, color);
            }
        }
    }
}
