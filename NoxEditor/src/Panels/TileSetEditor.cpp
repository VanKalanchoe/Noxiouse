#include "TileSetEditor.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <numeric>

#include "Assets2D.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Tilemap/TileGrid.h"
#include "Panels/InspectorWidgets.h"
#include "Panels/PanelChrome.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Rendering/UIDrawList.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UIDragScalar.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIPropertyRows.h>

namespace Nox
{
    namespace
    {
        glm::vec4 Accent() { return NoxUI::ThemeColor("ViewportBoxSelectBorder", { 1.0f, 0.63f, 0.16f, 0.95f }); }
        glm::vec4 AccentFill() { return NoxUI::ThemeColor("ViewportBoxSelect", { 0.90f, 0.55f, 0.12f, 0.20f }); }
        const glm::vec4 kShapeColor{ 0.35f, 0.85f, 1.0f, 1.0f };

        void Line(NoxUI::UIDrawList& d, const glm::vec2& a, const glm::vec2& b, float thickness, const glm::vec4& color)
        {
            d.AddBezier(a, glm::mix(a, b, 1.0f / 3.0f), glm::mix(a, b, 2.0f / 3.0f), b, thickness, color);
        }

        // Colours a new terrain gets, one after another.
        constexpr glm::vec4 kTerrainColors[] = { { 0.36f, 0.76f, 0.38f, 1.0f }, { 0.85f, 0.62f, 0.32f, 1.0f }, { 0.35f, 0.62f, 0.92f, 1.0f },
                                                 { 0.85f, 0.38f, 0.40f, 1.0f }, { 0.70f, 0.48f, 0.88f, 1.0f }, { 0.88f, 0.82f, 0.36f, 1.0f } };
    }

    // ---- Data

    TileSetEditor::TileSetEditor(AssetHandle handle) : Asset2DEditor(handle, "TileSetEditor") { Load(); }

    bool TileSetEditor::Deserialize(const std::string& text, std::string* error)
    {
        TileSetData data;
        if (!DeserializeTileSet(text, data, error))
            return false;
        m_Data = std::move(data);
        return true;
    }

    void TileSetEditor::ApplyToAsset()
    {
        if (auto* asset = AssetManager::FindLoadedAsset<TileSetAsset>(m_Handle))
        {
            asset->Data = m_Data;
            ++asset->Version; // (every tilemap with it draws and collides anew)
        }
    }

    void TileSetEditor::DataReplaced()
    {
        m_Source = std::clamp(m_Source, 0, std::max(static_cast<int>(m_Data.Sources.size()) - 1, 0));
        m_Terrain = std::clamp(m_Terrain, 0, std::max(static_cast<int>(m_Data.Terrains.size()) - 1, 0));
        m_Polygon = m_Point = m_HoverPolygon = m_HoverPoint = m_HoverEdge = -1;
        m_DraggingPoint = false;
    }

    SheetGrid TileSetEditor::Grid() const
    {
        const TileSource* source = Source();
        return source ? SheetGrid{ source->TileSize, source->Margin, source->Separation, source->Columns } : SheetGrid{};
    }

    const TileInfo* TileSetEditor::Info(uint16_t cell) const
    {
        const TileSource* source = Source();
        if (!source)
            return nullptr;
        const auto found = source->Tiles.find(cell);
        return found == source->Tiles.end() ? nullptr : &found->second;
    }

    void TileSetEditor::DropPlainTiles()
    {
        for (TileSource& source : m_Data.Sources)
            std::erase_if(source.Tiles, [](const auto& entry) { return entry.second == TileInfo{}; });
    }

    void TileSetEditor::EditSelected(const std::function<void(TileInfo&)>& change, bool rebuild)
    {
        if (!HasSelection())
            return;
        for (const uint16_t cell : m_Selected)
            change(Edit(cell));
        DropPlainTiles();
        Changed(rebuild);
    }

    uint8_t TileSetEditor::PeeringDirections(const TileSetData& data, TerrainMode mode)
    {
        const TileGrid grid(data.Shape, data.Layout, glm::vec2(1.0f));
        switch (mode)
        {
        case TerrainMode::Sides: return grid.GetSideMask();
        case TerrainMode::Corners: return grid.GetCornerMask();
        default: return static_cast<uint8_t>(grid.GetSideMask() | grid.GetCornerMask());
        }
    }

    glm::vec2 TileSetEditor::DirectionOffset(const TileSetData& data, TileDirection direction)
    {
        static constexpr glm::vec2 kWays[8] = { { 0, -1 }, { 1, -1 }, { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 } };
        const glm::vec2 way = kWays[static_cast<size_t>(direction)];
        // A square's thirds; in a diamond or a hexagon the slanted ones lie nearer to the middle.
        if (data.Shape == TileShape::Square)
            return way * (2.0f / 3.0f);
        return way.x != 0.0f && way.y != 0.0f ? way * 0.42f : way * 0.68f;
    }

    std::pair<int, int> TileSetEditor::CountMissing(const TileSetData& data, const TerrainLookup& lookup, int32_t terrain)
    {
        if (terrain < 0 || terrain >= static_cast<int32_t>(data.Terrains.size()))
            return { 0, 0 };
        const TerrainMode mode = data.Terrains[static_cast<size_t>(terrain)].Mode;
        const uint8_t directions = PeeringDirections(data, mode);
        // Corners between two sides (squares: the diagonals; diamonds: the points) are only joined where both sides are.
        const bool betweenSides = mode == TerrainMode::CornersAndSides && (data.Shape == TileShape::Square || data.Shape == TileShape::Isometric);
        const uint8_t corners = data.Shape == TileShape::Square ? 0xAA : 0x55;
        int all = 0, missing = 0;
        for (uint32_t mask = 0; mask < 256; ++mask)
        {
            if (mask & ~static_cast<uint32_t>(directions))
                continue;
            bool possible = true;
            for (int d = 0; betweenSides && d < 8; ++d)
                if ((corners >> d & 1) && (mask >> d & 1) && (!(mask >> ((d + 7) & 7) & 1) || !(mask >> ((d + 1) & 7) & 1)))
                    possible = false;
            if (!possible)
                continue;
            TerrainNeighbors around;
            for (int d = 0; d < 8; ++d)
                around[static_cast<size_t>(d)] = (mask >> d & 1) ? static_cast<int8_t>(terrain) : static_cast<int8_t>(-1);
            ++all;
            missing += lookup.HasExact(terrain, around) ? 0 : 1;
        }
        return { missing, all };
    }

    // ---- Sources

    void TileSetEditor::SelectSource(int index)
    {
        m_Source = index;
        m_Selected.clear();
        m_Polygon = m_Point = -1;
        m_Rebuild = true;
        if (m_Sheet)
            m_Sheet->FitView();
    }

    void TileSetEditor::AddSource(AssetHandle texture)
    {
        TileSource& source = m_Data.AddSource(texture != 0 ? AssetDisplayName(texture) : "Source " + std::to_string(m_Data.Sources.size() + 1));
        source.TileSize = m_Data.TileSize;
        SelectSource(static_cast<int>(m_Data.Sources.size()) - 1);
        if (texture != 0)
            SetSourceTexture(texture);
        Changed(true);
    }

    void TileSetEditor::SetSourceTexture(AssetHandle texture)
    {
        TileSource* source = Source();
        if (!source)
            return;
        source->Texture = texture;
        // The columns are the asset's from now on: a texture made wider later must not give the placed tiles other numbers.
        source->Columns = 0;
        if (const glm::ivec2 size = Assets2D::TextureSize(texture); size.x > 0)
            source->Columns = TileSetData::GetColumns(*source, size.x);
        Changed(true);
    }

    void TileSetEditor::RemoveSource()
    {
        if (!Source())
            return;
        m_Data.Sources.erase(m_Data.Sources.begin() + m_Source);
        SelectSource(std::max(std::min(m_Source, static_cast<int>(m_Data.Sources.size()) - 1), 0));
        Changed(true);
    }

    // ---- The sheet

    bool TileSetEditor::TerrainPartAt(glm::vec2 pixel, glm::ivec2 cell, int& part) const
    {
        if (cell.x < 0 || m_Terrain >= static_cast<int>(m_Data.Terrains.size()))
            return false;
        const glm::vec4 region = Grid().Region(cell.x, cell.y);
        const glm::vec2 at = (pixel - glm::vec2(region.x, region.y)) / glm::vec2(region.z, region.w) * 2.0f - 1.0f;
        const uint8_t directions = PeeringDirections(m_Data, m_Data.Terrains[static_cast<size_t>(m_Terrain)].Mode);
        part = -1;
        float best = glm::length(at);
        for (int d = 0; d < 8; ++d)
            if (directions >> d & 1)
                if (const float distance = glm::length(at - DirectionOffset(m_Data, static_cast<TileDirection>(d))); distance < best)
                {
                    best = distance;
                    part = d;
                }
        return true;
    }

    void TileSetEditor::PaintTerrainPart(uint16_t cell, int part, bool set)
    {
        const TileInfo* now = Info(cell);
        const int8_t own = static_cast<int8_t>(m_Terrain);
        if (part < 0)
        {
            if (set ? now && now->Terrain == m_Terrain : !now || now->Terrain != m_Terrain)
                return;
            TileInfo& info = Edit(cell);
            info.Terrain = set ? m_Terrain : -1;
            if (!set)
                info.Peering.fill(-1);
        }
        else
        {
            // A side of a tile that has no terrain yet: the tile gets it too, as painting the side alone would do nothing.
            if (set ? now && now->Terrain >= 0 && now->Peering[static_cast<size_t>(part)] == own : !now || now->Peering[static_cast<size_t>(part)] != own)
                return;
            TileInfo& info = Edit(cell);
            if (set && info.Terrain < 0)
                info.Terrain = m_Terrain;
            info.Peering[static_cast<size_t>(part)] = set ? own : static_cast<int8_t>(-1);
        }
        DropPlainTiles();
        Changed();
    }

    bool TileSetEditor::SheetPointer(SheetCanvas::Pointer what, glm::vec2 pixel, const NoxUI::UIPointerEvent& e)
    {
        TileSource* source = Source();
        if (!source)
            return false;
        const SheetGrid grid = Grid();
        const glm::ivec2 texture = m_Sheet->Shown().Size, cell = grid.CellAt(pixel, texture), count = grid.Count(texture);
        m_HoverCell = what == SheetCanvas::Pointer::Leave ? glm::ivec2(-1) : cell;
        m_HoverPart = -2;
        int part = -1;
        const bool onPart = TerrainPartAt(pixel, cell, part);
        if (onPart)
            m_HoverPart = part;
        const auto index = static_cast<uint16_t>(std::max(cell.y * count.x + cell.x, 0));
        const bool down = what == SheetCanvas::Pointer::Down;
        if (what == SheetCanvas::Pointer::Up)
        {
            m_DragFrom = glm::ivec2(-1);
            m_Rebuild |= m_Tool != Tool::Select;
            return true;
        }
        if (what != SheetCanvas::Pointer::Down && what != SheetCanvas::Pointer::Move)
            return false;

        if (m_Tool == Tool::Terrain)
        {
            if (!onPart)
            {
                if (down && m_Data.Terrains.empty() && Notify)
                    Notify({ NoxUI::UINotificationSeverity::Info, "Tile Set", "Add a terrain in Details first." });
                return true;
            }
            if (down)
            {
                // The first part decides: a stroke that starts on a painted one takes away (Shift always takes away).
                const TileInfo* info = Info(index);
                const bool has = info && (part < 0 ? info->Terrain == m_Terrain : info->Peering[static_cast<size_t>(part)] == m_Terrain);
                m_PaintSets = !has && (e.Modifiers & NoxUI::UIMod::Shift) == 0;
            }
            PaintTerrainPart(index, part, m_PaintSets);
            return true;
        }
        if (m_Tool == Tool::Animation && HasSelection())
        {
            // Cells become the tile's frames in the order they are clicked; its own first. A click on the last one takes it back.
            if (down && cell.x >= 0)
            {
                std::vector<uint16_t>& frames = Edit(Primary()).AnimationCells;
                if (frames.empty())
                    frames.push_back(Primary());
                if (frames.size() > 1 && frames.back() == index)
                    frames.pop_back();
                else if (index != Primary() || frames.size() > 1)
                    frames.push_back(index);
                if (frames.size() < 2)
                    frames.clear();
                DropPlainTiles();
                Changed(true);
            }
            return true;
        }

        if (down)
        {
            m_DragFrom = cell;
            m_SelectedBefore = (e.Modifiers & (NoxUI::UIMod::Ctrl | NoxUI::UIMod::Shift)) != 0 ? m_Selected : std::set<uint16_t>();
            if (cell.x < 0)
                m_Selected = m_SelectedBefore;
        }
        if (m_DragFrom.x >= 0 && cell.x >= 0)
        {
            m_Selected = m_SelectedBefore;
            const glm::ivec2 low = glm::min(m_DragFrom, cell), high = glm::max(m_DragFrom, cell);
            for (int y = low.y; y <= high.y; ++y)
                for (int x = low.x; x <= high.x; ++x)
                    if (const auto id = static_cast<uint16_t>(y * count.x + x); !m_Selected.insert(id).second && low == high)
                        m_Selected.erase(id);
            m_Primary = m_Selected.contains(index) || m_Selected.empty() ? index : *m_Selected.begin();
        }
        m_Polygon = m_Point = -1;
        m_Rebuild = true;
        return true;
    }

    void TileSetEditor::PaintTerrainMarks(NoxUI::UIDrawList& d, const SheetCanvas& canvas, const SheetGrid& grid, glm::ivec2 count) const
    {
        const TileSource* source = Source();
        auto part = [&](const glm::vec4& region, int direction, const glm::vec4& color, bool filled)
        {
            const glm::vec2 middle(region.x + region.z * 0.5f, region.y + region.w * 0.5f), half = glm::vec2(region.z, region.w) * 0.5f;
            const glm::vec2 at = direction < 0 ? middle : middle + DirectionOffset(m_Data, static_cast<TileDirection>(direction)) * half;
            const glm::vec2 size = half * (direction < 0 ? 0.32f : 0.30f);
            d.AddRoundedRect(canvas.ToScreen(at - size), canvas.ToScreen(at + size), filled ? color : glm::vec4(0.0f), glm::vec4(3.0f), 1.0f,
                             filled ? glm::vec4(0.0f, 0.0f, 0.0f, 0.7f) : color);
        };
        for (const auto& [cell, info] : source->Tiles)
        {
            if (info.Terrain < 0 || info.Terrain >= static_cast<int32_t>(m_Data.Terrains.size()) || cell / count.x >= count.y)
                continue;
            const glm::vec4 region = grid.Region(cell % count.x, cell / count.x);
            const TileTerrain& terrain = m_Data.Terrains[static_cast<size_t>(info.Terrain)];
            const glm::vec4 color(glm::vec3(terrain.Color), 0.85f);
            part(region, -1, color, true);
            const uint8_t directions = PeeringDirections(m_Data, terrain.Mode);
            for (int direction = 0; direction < 8; ++direction)
                if (const int8_t other = info.Peering[static_cast<size_t>(direction)];
                    (directions >> direction & 1) && other >= 0 && other < static_cast<int>(m_Data.Terrains.size()))
                    part(region, direction, glm::vec4(glm::vec3(m_Data.Terrains[static_cast<size_t>(other)].Color), 0.85f), true);
        }
        if (m_Tool == Tool::Terrain && m_HoverCell.x >= 0 && m_HoverPart > -2)
            part(grid.Region(m_HoverCell.x, m_HoverCell.y), m_HoverPart, glm::vec4(1.0f), false);
    }

    void TileSetEditor::PaintSheet(NoxUI::UIDrawList& d, const SheetCanvas& canvas) const
    {
        const TileSource* source = Source();
        const SheetGrid grid = Grid();
        const glm::ivec2 count = grid.Count(canvas.Shown().Size);
        if (!source || count.x <= 0 || count.y <= 0)
            return;
        auto region = [&](uint16_t cell) { return grid.Region(cell % count.x, cell / count.x); };

        if (m_Tool == Tool::Terrain)
            PaintTerrainMarks(d, canvas, grid, count);
        else
            for (const auto& [cell, info] : source->Tiles)
            {
                // What a tile has, at its corner: collision outlined, a film mark for animation.
                const glm::vec4 box = region(cell);
                const glm::vec2 middle(box.x + box.z * 0.5f, box.y + box.w * 0.5f);
                if (info.Collision == TileCollision::Full)
                {
                    const glm::vec2 half = glm::vec2(m_Data.TileSize) * 0.5f;
                    canvas.Mark(d, { middle - half, half * 2.0f }, { glm::vec3(kShapeColor), 0.55f }, { glm::vec3(kShapeColor), 0.10f }, 1.0f);
                }
                else if (info.Collision == TileCollision::Polygon)
                    for (const std::vector<glm::vec2>& polygon : info.Polygons)
                        for (size_t i = 0; i < polygon.size(); ++i)
                        {
                            const glm::vec2 a = polygon[i], b = polygon[(i + 1) % polygon.size()];
                            Line(d, canvas.ToScreen(middle + glm::vec2(a.x, -a.y)), canvas.ToScreen(middle + glm::vec2(b.x, -b.y)), 1.5f, { glm::vec3(kShapeColor), 0.7f });
                        }
                if (info.AnimationCells.size() > 1)
                {
                    const glm::vec2 corner = canvas.ToScreen({ box.x + box.z, box.y });
                    d.AddRoundedRect(corner + glm::vec2(-9.0f, 3.0f), corner + glm::vec2(-3.0f, 9.0f), Accent(), glm::vec4(3.0f));
                }
                if (info.Size != glm::ivec2(1))
                    canvas.Mark(d, { box.x, box.y, glm::vec2(info.Size * (grid.Cell + grid.Separation) - grid.Separation) }, { 1.0f, 1.0f, 1.0f, 0.6f }, glm::vec4(0.0f), 1.0f);
            }

        for (const uint16_t cell : m_Selected)
            if (cell / count.x < count.y)
                canvas.Mark(d, region(cell), Accent(), m_Tool == Tool::Select ? AccentFill() : glm::vec4(0.0f), cell == m_Primary ? 2.5f : 1.5f);
        if (m_Tool == Tool::Animation && HasSelection())
            if (const TileInfo* info = Info(Primary()))
                for (size_t i = 0; i < info->AnimationCells.size(); ++i)
                    if (const glm::vec4 box = region(info->AnimationCells[i]); box.y < static_cast<float>(canvas.Shown().Size.y))
                    {
                        canvas.Mark(d, box, { 1.0f, 1.0f, 1.0f, 0.8f }, glm::vec4(0.0f), 1.0f);
                        d.AddText(std::to_string(i + 1), nullptr, canvas.ToScreen({ box.x, box.y }) + 4.0f, 13.0f, glm::vec4(1.0f), { 0.0f, 0.0f, 0.0f, 0.9f }, 2.0f);
                    }
        if (m_HoverCell.x >= 0 && m_Tool != Tool::Terrain)
            canvas.Mark(d, grid.Region(m_HoverCell.x, m_HoverCell.y), { 1.0f, 1.0f, 1.0f, 0.7f }, glm::vec4(0.0f), 1.0f);
    }

    // ---- The collision shape of the selected tile

    glm::vec4 TileSetEditor::PrimaryRegion() const
    {
        const TileSource* source = Source();
        const glm::ivec2 count = Grid().Count(SheetTexture::Find(source ? source->Texture : AssetHandle(0)).Size);
        if (!HasSelection() || count.x <= 0)
            return glm::vec4(0.0f);
        const SheetGrid grid = Grid();
        glm::vec4 region = grid.Region(m_Primary % count.x, m_Primary / count.x);
        if (const TileInfo* info = Info(m_Primary))
            region = { region.x, region.y, glm::vec2(info->Size * (grid.Cell + grid.Separation) - grid.Separation) };
        return region;
    }

    glm::vec2 TileSetEditor::ShapeOrigin() const
    {
        const glm::vec4 region = PrimaryRegion();
        const TileInfo* info = Info(m_Primary);
        // The picture's middle sits TextureOffset away from the cell's middle (+y up; the sheet is +y down).
        const glm::vec2 offset = info ? info->TextureOffset : glm::vec2(0.0f);
        return glm::vec2(region.x + region.z * 0.5f, region.y + region.w * 0.5f) - glm::vec2(offset.x, -offset.y);
    }

    void TileSetEditor::AddPolygon(bool full)
    {
        if (!HasSelection())
            return;
        const TileGrid grid(m_Data.Shape, m_Data.Layout, glm::vec2(m_Data.TileSize));
        std::vector<glm::vec2> outline = grid.GetOutline();
        if (!full) // (a second one starts smaller, so both can be seen and grabbed)
            for (glm::vec2& p : outline)
                p = glm::round(p * 0.5f);
        EditSelected([&](TileInfo& info)
        {
            if (full || info.Collision != TileCollision::Polygon)
                info.Polygons.clear();
            info.Collision = TileCollision::Polygon;
            info.Polygons.push_back(outline);
        }, true);
        m_Polygon = m_Point = -1;
    }

    void TileSetEditor::RemovePolygonPoint()
    {
        if (!HasSelection() || m_Polygon < 0)
            return;
        TileInfo& info = Edit(m_Primary);
        if (m_Polygon >= static_cast<int>(info.Polygons.size()))
            return;
        std::vector<glm::vec2>& polygon = info.Polygons[static_cast<size_t>(m_Polygon)];
        if (m_Point >= 0 && m_Point < static_cast<int>(polygon.size()) && polygon.size() > 3)
            polygon.erase(polygon.begin() + m_Point);
        else // (a polygon of two points is none: the last three go together)
        {
            info.Polygons.erase(info.Polygons.begin() + m_Polygon);
            m_Polygon = -1;
            if (info.Polygons.empty())
                info.Collision = TileCollision::None;
        }
        m_Point = -1;
        m_HoverPolygon = m_HoverPoint = m_HoverEdge = -1;
        DropPlainTiles();
        Changed(true);
    }

    bool TileSetEditor::ShapePointer(SheetCanvas::Pointer what, glm::vec2 pixel, const NoxUI::UIPointerEvent&)
    {
        const TileInfo* info = HasSelection() ? Info(m_Primary) : nullptr;
        const glm::vec2 origin = ShapeOrigin();
        glm::vec2 local(pixel.x - origin.x, origin.y - pixel.y);
        const bool hasPolygons = info && info->Collision == TileCollision::Polygon;
        if (m_DraggingPoint)
        {
            if (what == SheetCanvas::Pointer::Up)
            {
                m_DraggingPoint = false;
                return true;
            }
            if (hasPolygons && m_Polygon >= 0 && m_Polygon < static_cast<int>(info->Polygons.size()))
            {
                std::vector<glm::vec2>& polygon = Edit(m_Primary).Polygons[static_cast<size_t>(m_Polygon)];
                if (m_Point >= 0 && m_Point < static_cast<int>(polygon.size()))
                {
                    if (m_SnapPoints)
                        local = glm::round(local * 2.0f) * 0.5f; // (half pixels: the middle of an odd tile lies on one)
                    if (polygon[static_cast<size_t>(m_Point)] != local)
                    {
                        polygon[static_cast<size_t>(m_Point)] = local;
                        Changed();
                    }
                }
            }
            return true;
        }
        m_HoverPolygon = m_HoverPoint = m_HoverEdge = -1;
        if (!hasPolygons || what == SheetCanvas::Pointer::Leave)
            return false;
        const float perPixel = 1.0f / std::max(m_Shape->View().Zoom, 0.01f);
        float best = 11.0f * perPixel;
        for (size_t p = 0; p < info->Polygons.size(); ++p)
            for (size_t i = 0; i < info->Polygons[p].size(); ++i)
                if (const float distance = glm::length(info->Polygons[p][i] - local); distance < best)
                {
                    best = distance;
                    m_HoverPolygon = static_cast<int>(p);
                    m_HoverPoint = static_cast<int>(i);
                }
        if (m_HoverPoint < 0)
        {
            best = 8.0f * perPixel;
            for (size_t p = 0; p < info->Polygons.size(); ++p)
                for (size_t i = 0; i < info->Polygons[p].size(); ++i)
                {
                    const glm::vec2 a = info->Polygons[p][i], ab = info->Polygons[p][(i + 1) % info->Polygons[p].size()] - a;
                    const float t = glm::dot(ab, ab) > 0.0f ? std::clamp(glm::dot(local - a, ab) / glm::dot(ab, ab), 0.0f, 1.0f) : 0.0f;
                    if (const float distance = glm::length(local - a - ab * t); distance < best)
                    {
                        best = distance;
                        m_HoverPolygon = static_cast<int>(p);
                        m_HoverEdge = static_cast<int>(i);
                        m_HoverOnEdge = m_SnapPoints ? glm::round((a + ab * t) * 2.0f) * 0.5f : a + ab * t;
                    }
                }
        }
        if (what != SheetCanvas::Pointer::Down)
            return false;
        m_Polygon = m_HoverPolygon;
        m_Point = m_HoverPoint;
        if (m_HoverEdge >= 0)
        {
            std::vector<glm::vec2>& polygon = Edit(m_Primary).Polygons[static_cast<size_t>(m_Polygon)];
            polygon.insert(polygon.begin() + m_HoverEdge + 1, m_HoverOnEdge);
            m_Point = m_HoverEdge + 1;
            Changed();
        }
        m_DraggingPoint = m_Point >= 0;
        return true;
    }

    void TileSetEditor::PaintShape(NoxUI::UIDrawList& d, const SheetCanvas& canvas) const
    {
        if (!HasSelection())
            return;
        const TileInfo* info = Info(m_Primary);
        const glm::vec2 origin = ShapeOrigin();
        auto at = [&](const glm::vec2& p) { return canvas.ToScreen({ origin.x + p.x, origin.y - p.y }); };
        // The cell the tile stands on, and its middle.
        const std::vector<glm::vec2> cell = TileGrid(m_Data.Shape, m_Data.Layout, glm::vec2(m_Data.TileSize)).GetOutline();
        for (size_t i = 0; i < cell.size(); ++i)
            Line(d, at(cell[i]), at(cell[(i + 1) % cell.size()]), 1.0f, { 1.0f, 1.0f, 1.0f, 0.45f });
        const glm::vec2 middle = at(glm::vec2(0.0f));
        Line(d, middle - glm::vec2(5.0f, 0.0f), middle + glm::vec2(5.0f, 0.0f), 1.0f, { 1.0f, 1.0f, 1.0f, 0.6f });
        Line(d, middle - glm::vec2(0.0f, 5.0f), middle + glm::vec2(0.0f, 5.0f), 1.0f, { 1.0f, 1.0f, 1.0f, 0.6f });
        if (!info)
            return;
        if (info->Collision == TileCollision::Full)
            for (size_t i = 0; i < cell.size(); ++i)
                Line(d, at(cell[i]), at(cell[(i + 1) % cell.size()]), 2.0f, kShapeColor);
        if (info->Collision != TileCollision::Polygon)
            return;
        auto dot = [&](const glm::vec2& p, float radius, const glm::vec4& color)
        {
            d.AddRoundedRect(at(p) - radius, at(p) + radius, color, glm::vec4(radius), 1.5f, { 0.0f, 0.0f, 0.0f, 0.65f });
        };
        for (size_t p = 0; p < info->Polygons.size(); ++p)
        {
            const std::vector<glm::vec2>& polygon = info->Polygons[p];
            for (size_t i = 0; i < polygon.size(); ++i)
                Line(d, at(polygon[i]), at(polygon[(i + 1) % polygon.size()]), static_cast<int>(p) == m_Polygon ? 2.5f : 2.0f, kShapeColor);
            for (size_t i = 0; i < polygon.size(); ++i)
            {
                const bool selected = static_cast<int>(p) == m_Polygon && static_cast<int>(i) == m_Point;
                const bool hovered = static_cast<int>(p) == m_HoverPolygon && static_cast<int>(i) == m_HoverPoint;
                dot(polygon[i], selected || hovered ? 7.0f : 5.0f, selected ? Accent() : glm::vec4(1.0f));
            }
        }
        if (m_HoverEdge >= 0 && !m_DraggingPoint)
            dot(m_HoverOnEdge, 5.0f, { 1.0f, 1.0f, 1.0f, 0.55f });
    }

    bool TileSetEditor::OnKey(const NoxUI::UIKeyEvent& e)
    {
        using NoxUI::UIKey;
        switch (static_cast<UIKey>(e.KeyCode))
        {
        case UIKey::Delete:
            RemovePolygonPoint();
            return true;
        case UIKey::Escape:
            if (m_Tool == Tool::Select)
                return false;
            m_Tool = Tool::Select;
            m_Rebuild = true;
            return true;
        case UIKey::A:
            if ((e.Modifiers & NoxUI::UIMod::Ctrl) == 0 || !Source())
                return false;
            {
                const glm::ivec2 count = Grid().Count(m_Sheet->Shown().Size);
                m_Selected.clear();
                for (int i = 0; i < std::min(count.x * count.y, 65535); ++i)
                    m_Selected.insert(static_cast<uint16_t>(i));
                m_Rebuild = true;
            }
            return true;
        default: return false;
        }
    }

    // ---- Panels

    void TileSetEditor::BuildPanels(NoxUI::UIStackBox&)
    {
        using namespace PanelChrome;
        auto takesTexture = [](const NoxUI::UIDragPayload& payload)
        {
            return payload.Type == "CONTENT_BROWSER_ITEM" && AssetManager::GetAssetType(AssetHandle(payload.UserId)) == AssetType::Texture2D;
        };

        m_Sheet = NoxUI::MakeUI<SheetCanvas>();
        m_Sheet->Texture = [this]() { return Source() ? Source()->Texture : AssetHandle(0); };
        m_Sheet->Grid = [this]() { return Grid(); };
        m_Sheet->EmptyText = [this]() { return std::string(Source() ? "Pick a texture in Details, or drop one here" : "Drop a texture here to add it as a source"); };
        m_Sheet->CanDrop = takesTexture;
        m_Sheet->OnDrop = [this](const NoxUI::UIDragPayload& payload)
        {
            if (Source() && Source()->Texture == 0)
                SetSourceTexture(AssetHandle(payload.UserId));
            else
                AddSource(AssetHandle(payload.UserId));
            return true;
        };
        m_Sheet->OnPointer = [this](SheetCanvas::Pointer what, glm::vec2 pixel, const NoxUI::UIPointerEvent& e) { return SheetPointer(what, pixel, e); };
        m_Sheet->PaintOver = [this](NoxUI::UIDrawList& d, const SheetCanvas& canvas) { PaintSheet(d, canvas); };

        auto sheetTools = Row("PanelToolbar");
        auto tool = [&](const char* text, const char* icon, const char* tooltip, Tool which)
        {
            sheetTools->AddChild(ToggleButton(text, icon, tooltip, false, [this, which]() { return m_Tool == which; }, [this, which](bool) { m_Tool = which; m_Rebuild = true; }));
        };
        tool("Select", "lucide:mouse-pointer-2", "Pick tiles: click or drag a box, Ctrl adds. Their settings are in Details.", Tool::Select);
        tool("Terrain", "lucide:shapes", "Paint what each tile is for: its middle says which terrain it belongs to, its edges where that terrain goes on. "
             "Click a painted part (or hold Shift) to take it away.", Tool::Terrain);
        tool("Animation", "lucide:film", "Click the cells the selected tile plays, in order; a click on the last one takes it back.", Tool::Animation);
        sheetTools->AddChild(Filler());
        sheetTools->AddChild(ToggleButton("Grid", "lucide:grid-3x3", "Show the grid.", true, [this]() { return m_Sheet->ShowGrid; }, [this](bool on) { m_Sheet->ShowGrid = on; }));
        sheetTools->AddChild(ToolButton("Fit", "lucide:maximize", "The whole sheet in view.", true, [this]() { m_Sheet->FitView(); }));

        m_Shape = NoxUI::MakeUI<SheetCanvas>();
        m_Shape->ShowGrid = false;
        m_Shape->Texture = [this]() { return HasSelection() ? Source()->Texture : AssetHandle(0); };
        m_Shape->EmptyText = []() { return std::string("Select a tile"); };
        m_Shape->Window = [this]() { return PrimaryRegion(); };
        m_Shape->OnPointer = [this](SheetCanvas::Pointer what, glm::vec2 pixel, const NoxUI::UIPointerEvent& e) { return ShapePointer(what, pixel, e); };
        m_Shape->PaintOver = [this](NoxUI::UIDrawList& d, const SheetCanvas& canvas) { PaintShape(d, canvas); };
        auto shapeTools = Row("PanelToolbar");
        auto shapeButton = [&](const char* text, const char* icon, const char* tooltip, bool iconOnly, std::function<void()> run)
        {
            const Ref<NoxUI::UIButton> button = ToolButton(text, icon, tooltip, iconOnly, std::move(run));
            NoxUI::AppendSync(*button, [this, raw = button.get()]() { raw->SetEnabled(HasSelection()); });
            shapeTools->AddChild(button);
        };
        shapeButton("Whole Tile", "lucide:square", "One polygon around the whole cell, for every selected tile.", false, [this]() { AddPolygon(true); });
        shapeButton("Add Polygon", "lucide:plus", "Another polygon: a tile may have several.", true, [this]() { AddPolygon(false); });
        shapeButton("Remove", "lucide:trash-2", "The selected point, or its polygon when only three are left (Delete).", true, [this]() { RemovePolygonPoint(); });
        shapeTools->AddChild(ToggleButton("Snap", "lucide:magnet", "Points land on half pixels.", true, [this]() { return m_SnapPoints; }, [this](bool on) { m_SnapPoints = on; }));

        auto listTools = Row("PanelToolbar");
        listTools->AddChild(ToolButton("Add Source", "lucide:plus", "Another texture cut into tiles.", true, [this]() { AddSource(0); }));
        listTools->AddChild(ToolButton("Remove Source", "lucide:trash-2", "Remove the selected source. Placed tiles of it show nothing until it is back (Undo).", true,
                                       [this]() { RemoveSource(); }));
        const auto [sourcePanel, sources] = MakeColumn(listTools);
        m_SourceList = sources;
        const auto [detailsPanel, details] = MakeColumn();
        m_Details = details;

        using NoxUI::UIDockDropZone;
        m_Layout.AddPanel("Sheet", MakeCanvasPanel(sheetTools, m_Sheet), UIDockDropZone::Center, {}, 0.5f, "The source's texture: pick tiles, paint terrains");
        m_Layout.AddPanel("Sources", sourcePanel, UIDockDropZone::Left, "Sheet", 0.18f, "The textures of this tile set");
        m_Layout.AddPanel("Details", detailsPanel, UIDockDropZone::Right, "Sheet", 0.40f, "The set, the source, the terrains and the selected tiles");
        m_Layout.AddPanel("Collision", MakeCanvasPanel(shapeTools, m_Shape), UIDockDropZone::Bottom, "Sheet", 0.42f, "The selected tile's collision shape");
    }

    namespace
    {
        // Two whole numbers in one row.
        void PairRow(NoxUI::UIPropertyRows& rows, const std::string& label, std::function<glm::ivec2()> get, std::function<void(glm::ivec2)> set, int min,
                     const std::string& tooltip, bool onRelease = false)
        {
            auto part = [&](int axis)
            {
                return NoxUI::UIPropertyRows::IntField([get, axis]() { return get()[axis]; },
                    [get, set, axis](int v) { glm::ivec2 value = get(); value[axis] = v; set(value); }, min, 8192, onRelease);
            };
            rows.Row(label, { part(0), part(1) }, tooltip);
        }
    }

    void TileSetEditor::BuildSetDetails(NoxUI::UIPropertyRows& rows)
    {
        NoxUI::UIPropertyRows set = rows.Section("Tile Set", true, m_Expanded.Get());
        set.Choice("Shape", { "Square", "Isometric", "Hexagon, Pointy Top", "Hexagon, Flat Top" }, [this]() { return static_cast<int>(m_Data.Shape); },
                   [this](int v) { m_Data.Shape = static_cast<TileShape>(v); Changed(true); }, "The shape of a cell on the map.");
        if (m_Data.Shape != TileShape::Square)
            set.Choice("Layout", { "Stacked", "Stacked Offset", "Stairs Right", "Stairs Up", "Diamond Right", "Diamond Up" }, [this]() { return static_cast<int>(m_Data.Layout); },
                       [this](int v) { m_Data.Layout = static_cast<TileLayout>(v); Changed(); }, "How the cells are counted. Diamond Up is the usual isometric one.");
        PairRow(set, "Tile Size", [this]() { return m_Data.TileSize; }, [this](glm::ivec2 v) { m_Data.TileSize = v; Changed(); }, 1,
                "The size of a cell on the map, in pixels. A source's pictures may be larger (trees).");
    }

    void TileSetEditor::BuildSourceDetails(NoxUI::UIPropertyRows& rows)
    {
        if (!Source())
            return;
        NoxUI::UIPropertyRows section = rows.Section("Source", true, m_Expanded.Get());
        section.Row("Name", NoxUI::MakeUI<CommitTextInput>(Source()->Name, "Source", [this, index = m_Source](const std::string& text)
        {
            if (index < static_cast<int>(m_Data.Sources.size()))
            {
                m_Data.Sources[static_cast<size_t>(index)].Name = text;
                Changed(true);
            }
        }));
        AssetFieldDesc texture;
        texture.Current = Source()->Texture;
        texture.Types = { AssetType::Texture2D };
        texture.OnAssign = [this](AssetHandle handle) { SetSourceTexture(handle); };
        section.Row("Texture", CreateAssetField(std::move(texture)));
        // Another grid counts the cells anew: the columns follow the texture again.
        auto grid = [&](const char* label, glm::ivec2 TileSource::*field, int min, const char* tooltip)
        {
            PairRow(section, label, [this, field]() { return Source() ? Source()->*field : glm::ivec2(0); },
                    [this, field](glm::ivec2 v)
                    {
                        if (TileSource* source = Source())
                        {
                            source->*field = v;
                            source->Columns = 0;
                            if (const glm::ivec2 size = Assets2D::TextureSize(source->Texture); size.x > 0)
                                source->Columns = TileSetData::GetColumns(*source, size.x);
                            Changed();
                        }
                    }, min, tooltip, true);
        };
        grid("Tile Size", &TileSource::TileSize, 1, "One picture of this texture, in pixels.");
        grid("Margin", &TileSource::Margin, 0, "Pixels before the first tile.");
        grid("Separation", &TileSource::Separation, 0, "Pixels between two tiles.");
        section.Int("Columns", [this]() { return Source() ? Source()->Columns : 0; }, [this](int v) { if (Source()) { Source()->Columns = v; Changed(); } }, 1, 4096,
                    "How many tiles are side by side. Tiles are numbered row by row: another number gives placed tiles other pictures.", true);
    }

    void TileSetEditor::BuildTerrainDetails(NoxUI::UIPropertyRows& rows)
    {
        NoxUI::UIPropertyRows section = rows.Section("Terrains", true, m_Expanded.Get());
        for (int i = 0; i < static_cast<int>(m_Data.Terrains.size()); ++i)
        {
            auto pick = NoxUI::Button(m_Data.Terrains[static_cast<size_t>(i)].Name.empty() ? "(no name)" : m_Data.Terrains[static_cast<size_t>(i)].Name, [this, i]()
            {
                m_Terrain = i;
                m_Tool = Tool::Terrain;
                m_Rebuild = true;
            });
            pick->StyleClass = "PopoverRow";
            pick->StyleVariant = i == m_Terrain ? "on" : "";
            pick->Icon = "lucide:shapes";
            pick->AlignStart = true;
            pick->WidthMode = NoxUI::UISizeMode::Fill;
            pick->Tooltip = "Paint this terrain in the sheet.";
            section.GetBody()->AddChild(pick);
        }
        section.Button("Add Terrain", [this]()
        {
            TileTerrain& terrain = m_Data.Terrains.emplace_back();
            terrain.Name = "Terrain " + std::to_string(m_Data.Terrains.size());
            terrain.Color = kTerrainColors[(m_Data.Terrains.size() - 1) % std::size(kTerrainColors)];
            m_Terrain = static_cast<int>(m_Data.Terrains.size()) - 1;
            m_Tool = Tool::Terrain;
            Changed(true);
        }, "Ground, water, walls: painted with one brush, the edges and corners pick themselves.");
        if (m_Terrain >= static_cast<int>(m_Data.Terrains.size()))
            return;

        auto at = [this, index = static_cast<size_t>(m_Terrain)]() -> TileTerrain* { return index < m_Data.Terrains.size() ? &m_Data.Terrains[index] : nullptr; };
        section.Row("Name", NoxUI::MakeUI<CommitTextInput>(at()->Name, "Terrain", [this, at](const std::string& text) { if (at()) { at()->Name = text; Changed(true); } }));
        section.Color4("Color", &at()->Color, [this]() { Changed(); }, "The colour of its marks in this window and the palette.");
        section.Choice("Match", { "Corners And Sides", "Sides", "Corners" }, [at]() { return at() ? static_cast<int>(at()->Mode) : 0; },
                       [this, at](int v) { if (at()) { at()->Mode = static_cast<TerrainMode>(v); Changed(true); } },
                       "What a picture is chosen by: all neighbours (47 square tiles), the four sides (16), or the four corners (16).");
        // How complete it is. (Counted when the details are built and after painting, not every frame.)
        const TerrainLookup lookup(m_Data);
        if (const auto [missing, all] = CountMissing(m_Data, lookup, m_Terrain); lookup.HasTiles(m_Terrain))
            section.Note(missing == 0 ? std::format("Complete: a picture for each of the {} cases.", all)
                                      : std::format("{} of {} cases have a picture of their own; the others take the closest.", all - missing, all));
        else
            section.Note("No tile belongs to it yet: paint the middle of its tiles.");
        section.Button("Remove Terrain", [this, index = m_Terrain]()
        {
            if (index >= static_cast<int>(m_Data.Terrains.size()))
                return;
            m_Data.Terrains.erase(m_Data.Terrains.begin() + index);
            // The later ones move down by one, in every tile.
            for (TileSource& source : m_Data.Sources)
                for (auto& [cell, info] : source.Tiles)
                {
                    if (info.Terrain == index)
                    {
                        info.Terrain = -1;
                        info.Peering.fill(-1);
                    }
                    else if (info.Terrain > index)
                        --info.Terrain;
                    for (int8_t& other : info.Peering)
                        other = other == index ? static_cast<int8_t>(-1) : other > index ? static_cast<int8_t>(other - 1) : other;
                }
            DropPlainTiles();
            DataReplaced();
            Changed(true);
        });
    }

    void TileSetEditor::BuildTileDetails(NoxUI::UIPropertyRows& rows)
    {
        if (!HasSelection())
        {
            rows.Note("Select tiles in the sheet to edit them.");
            return;
        }
        NoxUI::UIPropertyRows tile = rows.Section(m_Selected.size() == 1 ? "Tile" : "Tiles", true, m_Expanded.Get());
        tile.Note(m_Selected.size() == 1 ? std::format("Tile {}", m_Primary) : std::format("{} tiles: a change goes to all of them.", m_Selected.size()));
        // What the rows show: the tile clicked last.
        auto shown = [this]() -> TileInfo { const TileInfo* info = HasSelection() ? Info(m_Primary) : nullptr; return info ? *info : TileInfo{}; };
        auto number = [&](const char* label, float TileInfo::*field, float speed, float min, float max, const char* format, const char* tooltip)
        {
            tile.Drag(label, [shown, field]() { return shown().*field; }, [this, field](float v) { EditSelected([&](TileInfo& info) { info.*field = v; }); },
                      speed, min, max, format, tooltip);
        };
        tile.Choice("Collision", { "None", "Whole Tile", "Polygon" }, [shown]() { return static_cast<int>(shown().Collision); },
            [this](int v)
            {
                if (v == static_cast<int>(TileCollision::Polygon))
                {
                    // (tiles that have polygons already get them back)
                    const std::vector<glm::vec2> outline = TileGrid(m_Data.Shape, m_Data.Layout, glm::vec2(m_Data.TileSize)).GetOutline();
                    EditSelected([&](TileInfo& info)
                    {
                        info.Collision = TileCollision::Polygon;
                        if (info.Polygons.empty())
                            info.Polygons.push_back(outline);
                    }, true);
                }
                else
                    EditSelected([v](TileInfo& info) { info.Collision = static_cast<TileCollision>(v); }, true);
            }, "What bodies collide with. Polygon: drawn in the Collision panel.");
        if (shown().Collision != TileCollision::None)
        {
            tile.Check("One Way", [shown]() { return shown().OneWay; }, [this](bool v) { EditSelected([v](TileInfo& info) { info.OneWay = v; }); }, "Bodies pass from below and land on top.");
            number("Friction", &TileInfo::Friction, 0.01f, 0.0f, 10.0f, "{:.2f}", "How much bodies are held back on it.");
            number("Bounciness", &TileInfo::Restitution, 0.01f, 0.0f, 1.0f, "{:.2f}", "0: no bounce. 1: thrown back as fast as it came.");
        }
        tile.Check("Blocks Light", [shown]() { return shown().Occluder; }, [this](bool v) { EditSelected([v](TileInfo& info) { info.Occluder = v; }); },
                   "Casts shadows of 2D lights: its collision shape, the whole cell without one.");
        PairRow(tile, "Size In Cells", [shown]() { return shown().Size; }, [this](glm::ivec2 v) { EditSelected([v](TileInfo& info) { info.Size = v; }); }, 1,
                "A picture over several cells of the sheet, to the right and down (a tree of 2 x 3).");
        auto offset = [&](int axis)
        {
            Ref<NoxUI::UIDragScalar> field = NoxUI::UIPropertyRows::IntField([shown, axis]() { return static_cast<int>(shown().TextureOffset[axis]); },
                [this, axis](int v) { EditSelected([&](TileInfo& info) { info.TextureOffset[axis] = static_cast<float>(v); }); }, -4096, 4096);
            return field;
        };
        tile.Row("Picture Offset", { offset(0), offset(1) }, "Pixels the picture is moved from the cell's middle, +y up (a tree standing on its foot).");
        number("Probability", &TileInfo::Probability, 0.05f, 0.0f, 100.0f, "{:.2f}", "How often it is taken among tiles that fit equally, and in Scatter.");
        number("Y Sort Origin", &TileInfo::YSortOrigin, 0.5f, -4096.0f, 4096.0f, "{:.0f} px", "Where the tile stands when rows sort by height, from the cell's middle.");
        tile.Int("Order Offset", [shown]() { return shown().OrderOffset; }, [this](int v) { EditSelected([v](TileInfo& info) { info.OrderOffset = v; }); }, -100, 100,
                 "Added to the tilemap's Order In Layer: roofs and tree tops over the player.");
        // (a colour needs an address: the primary tile's, copied to the others)
        m_TileColor = shown().Color;
        tile.Color4("Color", &m_TileColor, [this]() { EditSelected([this](TileInfo& info) { info.Color = m_TileColor; }); }, "Multiplied with the picture.");

        NoxUI::UIPropertyRows animation = rows.Section("Animation", false, m_Expanded.Get());
        const size_t frames = shown().AnimationCells.size();
        animation.Int("Frames", [shown]() { return std::max(static_cast<int>(shown().AnimationCells.size()), 1); },
            [this](int v)
            {
                // The cells after each tile, side by side -- as animated tiles are usually drawn.
                const glm::ivec2 count = Grid().Count(SheetTexture::Find(Source()->Texture).Size);
                for (const uint16_t cell : m_Selected)
                {
                    TileInfo& info = Edit(cell);
                    std::vector<uint16_t>& cells = info.AnimationCells;
                    if (v <= 1)
                        cells.clear();
                    else
                    {
                        if (cells.empty())
                            cells.push_back(cell);
                        while (static_cast<int>(cells.size()) > v)
                            cells.pop_back();
                        while (static_cast<int>(cells.size()) < v && cells.back() + 1 < count.x * count.y)
                            cells.push_back(static_cast<uint16_t>(cells.back() + 1));
                    }
                }
                DropPlainTiles();
                Changed(true);
            }, 1, 256, "How many cells it plays, counted from its own to the right. Any others: the Animation tool over the sheet.", true);
        if (frames > 1)
        {
            animation.Drag("Speed", [shown]() { return shown().AnimationFPS; }, [this](float v) { EditSelected([v](TileInfo& info) { info.AnimationFPS = v; }); },
                           0.1f, 0.0f, 120.0f, "{:.1f} fps");
            animation.Check("Random Start", [shown]() { return shown().AnimationRandomStart; },
                            [this](bool v) { EditSelected([v](TileInfo& info) { info.AnimationRandomStart = v; }); }, "Every placed tile starts somewhere else (water, grass).");
            for (size_t i = 0; i < frames; ++i)
                animation.Drag(std::format("Frame {} Duration", i + 1),
                    [shown, i]() { const TileInfo info = shown(); return i < info.AnimationDurations.size() ? info.AnimationDurations[i] : 1.0f; },
                    [this, i](float v)
                    {
                        EditSelected([&](TileInfo& info)
                        {
                            if (info.AnimationCells.size() <= i)
                                return;
                            if (info.AnimationDurations.size() <= i)
                                info.AnimationDurations.resize(i + 1, 1.0f);
                            info.AnimationDurations[i] = v;
                            while (!info.AnimationDurations.empty() && info.AnimationDurations.back() == 1.0f)
                                info.AnimationDurations.pop_back(); // (missing ones are 1)
                        });
                    }, 0.05f, 0.05f, 100.0f, "x {:.2f}", "2 stays twice as long.");
        }

        NoxUI::UIPropertyRows custom = rows.Section("Custom Data", false, m_Expanded.Get());
        for (const auto& [key, value] : shown().Custom)
        {
            auto name = NoxUI::MakeUI<CommitTextInput>(key, "Name", [this, key = key](const std::string& text)
            {
                // (a name that is taken already keeps its value: nothing is written over)
                EditSelected([&](TileInfo& info)
                {
                    const auto found = info.Custom.find(key);
                    if (found == info.Custom.end() || text.empty() || info.Custom.contains(text))
                        return;
                    const std::string kept = found->second;
                    info.Custom.erase(found);
                    info.Custom.emplace(text, kept);
                }, true);
            });
            auto text = NoxUI::MakeUI<CommitTextInput>(value, "Value", [this, key = key](const std::string& typed)
            {
                EditSelected([&](TileInfo& info) { info.Custom[key] = typed; });
            });
            auto remove = PanelChrome::ToolButton("Remove", "lucide:trash-2", "Remove " + key, true, [this, key = key]() { EditSelected([&](TileInfo& info) { info.Custom.erase(key); }, true); });
            auto row = NoxUI::HStack(6.0f, { name, text, remove });
            row->WidthMode = NoxUI::UISizeMode::Fill;
            custom.GetBody()->AddChild(row);
        }
        custom.Button("Add Value", [this]()
        {
            EditSelected([](TileInfo& info)
            {
                std::string key = "value";
                for (int i = 2; info.Custom.contains(key); ++i)
                    key = "value" + std::to_string(i);
                info.Custom.emplace(key, "");
            }, true);
        }, "A name and a text scripts read from the tile under them: \"damage\" = \"10\".");
    }

    void TileSetEditor::RebuildDetails()
    {
        m_SourceList->ClearChildren();
        for (int i = 0; i < static_cast<int>(m_Data.Sources.size()); ++i)
        {
            const TileSource& source = m_Data.Sources[static_cast<size_t>(i)];
            auto row = NoxUI::Button(source.Name.empty() ? AssetDisplayName(source.Texture, "Source") : source.Name, [this, i]() { SelectSource(i); });
            row->StyleClass = "PopoverRow";
            row->StyleVariant = i == m_Source ? "on" : "";
            row->Icon = "lucide:image";
            row->AlignStart = true;
            row->WidthMode = NoxUI::UISizeMode::Fill;
            m_SourceList->AddChild(row);
        }
        m_Details->ClearChildren();
        NoxUI::UIPropertyRows rows(m_Details, NoxUI::UIContext::GetCurrent());
        if (m_Tool == Tool::Terrain)
            BuildTerrainDetails(rows);
        BuildTileDetails(rows);
        if (m_Tool != Tool::Terrain)
            BuildTerrainDetails(rows);
        BuildSourceDetails(rows);
        BuildSetDetails(rows);
    }
}
