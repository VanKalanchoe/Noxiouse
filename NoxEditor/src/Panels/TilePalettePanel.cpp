#include "TilePalettePanel.h"

#include <algorithm>

#include "Editor2D.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Application.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Tilemap/TileSetAsset.h"
#include "NoxCore/UI/Core/UILayer.h"
#include "Panels/InspectorWidgets.h"
#include "Panels/PanelChrome.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Core/UITheme.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIDropdown.h>
#include <NoxUI/Widgets/UILabel.h>

namespace Nox
{
    namespace
    {
        int32_t SourceOf(TileId id) { return static_cast<int32_t>(id >> 16); }
        const TileSource* SourceWithId(const TileSetData& data, int32_t id)
        {
            const auto found = std::ranges::find(data.Sources, id, &TileSource::Id);
            return found == data.Sources.end() ? nullptr : &*found;
        }
        int32_t CellOf(TileId id) { return static_cast<int32_t>(id & 0xFFFFu); }
    }

    TilePattern TilePalettePanel::MakeBrush(int32_t source, glm::ivec2 from, glm::ivec2 to, int32_t columns)
    {
        const glm::ivec2 low = glm::min(from, to), high = glm::max(from, to);
        TilePattern brush;
        brush.Size = high - low + 1;
        for (int y = high.y; y >= low.y; --y)
            for (int x = low.x; x <= high.x; ++x)
                brush.Cells.push_back({ MakeTileId(static_cast<uint32_t>(source), static_cast<uint32_t>(y * columns + x)), 0 });
        return brush;
    }

    const TileSetAsset* TilePalettePanel::TileSet() const
    {
        Entity target = Target ? Target() : Entity{};
        if (!target || !target.HasComponent<TilemapComponent>())
            return nullptr;
        const AssetHandle handle = target.GetComponent<TilemapComponent>().TileSet;
        return handle != 0 && AssetManager::RequestAsset(handle) == AssetState::Ready ? AssetManager::FindLoadedAsset<TileSetAsset>(handle) : nullptr;
    }

    const TileSource* TilePalettePanel::Source() const
    {
        const TileSetAsset* tileSet = TileSet();
        return tileSet ? SourceWithId(tileSet->Data, m_Source) : nullptr;
    }

    void TilePalettePanel::PickTiles(glm::ivec2 from, glm::ivec2 to)
    {
        const TileSource* source = Source();
        if (!source)
            return;
        Editor2D& tool = Editor2D::Get();
        tool.Brush = MakeBrush(source->Id, from, to, std::max(m_Sheet->Grid().Count(m_Sheet->Shown().Size).x, 1));
        tool.SetMode(Editor2DMode::Tiles);
        if (tool.Tool == TileTool::Eraser || tool.Tool == TileTool::Picker || tool.Tool == TileTool::Terrain)
            tool.Tool = TileTool::Pencil;
    }

    void TilePalettePanel::Build()
    {
        using namespace PanelChrome;
        auto root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        root->WidthMode = NoxUI::UISizeMode::Fill;
        root->HeightMode = NoxUI::UISizeMode::Fill;
        // (the tools' keys work here as they do over the viewport)
        root->OnKey = [this](const NoxUI::UIKeyEvent& e)
        {
            return Editor2D::Get().Mode == Editor2DMode::Tiles && (e.Modifiers & NoxUI::UIMod::Ctrl) == 0 &&
                   Editor2D::Get().KeyDown(static_cast<NoxUI::UIKey>(e.KeyCode), Target ? Target() : Entity{});
        };
        m_Root = root;

        auto tools = Row("PanelToolbar");
        auto tool = [&](const char* text, const char* icon, const char* tooltip, TileTool which)
        {
            tools->AddChild(ToggleButton(text, icon, tooltip, true,
                [which]() { return Editor2D::Get().Mode == Editor2DMode::Tiles && Editor2D::Get().Tool == which; },
                [which](bool on)
                {
                    Editor2D::Get().Tool = which;
                    Editor2D::Get().SetMode(on ? Editor2DMode::Tiles : Editor2DMode::None);
                }));
        };
        tool("Pencil", "lucide:pencil", "Pencil (B): puts the picked tiles down. Ctrl picks from the map, Shift draws a line.", TileTool::Pencil);
        tool("Line", "lucide:slash", "Line (L)", TileTool::Line);
        tool("Rectangle", "lucide:square", "Rectangle (U): a filled box; several picked tiles repeat.", TileTool::Rectangle);
        tool("Fill", "lucide:paint-bucket", "Fill (G): the area of the same tile under the pointer.", TileTool::Bucket);
        tool("Eraser", "lucide:eraser", "Eraser (E)", TileTool::Eraser);
        tool("Picker", "lucide:pipette", "Picker (I): takes tiles from the map; drag a box for several.", TileTool::Picker);
        tool("Terrain", "lucide:shapes", "Terrain brush (T): edges and corners pick themselves.", TileTool::Terrain);
        tools->AddChild(Filler());
        tools->AddChild(ToolButton("Flip Horizontal", "lucide:flip-horizontal-2", "Flip the picked tiles left to right (X).", true, []() { Editor2D::Get().FlipBrush(true); }));
        tools->AddChild(ToolButton("Flip Vertical", "lucide:flip-vertical-2", "Flip the picked tiles upside down (Y).", true, []() { Editor2D::Get().FlipBrush(false); }));
        tools->AddChild(ToolButton("Rotate", "lucide:rotate-cw", "Turn the picked tiles a quarter to the right (R).", true, []() { Editor2D::Get().RotateBrush(); }));

        auto options = Row("PanelToolbar");
        m_Sources = NoxUI::MakeUI<NoxUI::UIDropdown>(&Application::Get().GetUILayer()->GetContext(), std::vector<std::string>{}, 0, [this](int index)
        {
            if (const TileSetAsset* tileSet = TileSet(); tileSet && index >= 0 && index < static_cast<int>(tileSet->Data.Sources.size()))
            {
                m_Source = tileSet->Data.Sources[static_cast<size_t>(index)].Id;
                m_Sheet->FitView();
            }
        });
        m_Sources->WidthMode = NoxUI::UISizeMode::Fill;
        m_Sources->Tooltip = "The source of the tile set to pick from.";
        options->AddChild(m_Sources);
        options->AddChild(ToggleButton("Scatter", "lucide:dices", "One of the picked tiles at random in each cell, by their Probability.", true,
                                       []() { return Editor2D::Get().Scatter; }, [](bool on) { Editor2D::Get().Scatter = on; }));
        options->AddChild(ToggleButton("Connected", "lucide:link-2", "Fill only cells that touch. Off: every such tile of the map.", true,
                                       []() { return Editor2D::Get().FillContiguous; }, [](bool on) { Editor2D::Get().FillContiguous = on; }));
        options->AddChild(ToggleButton("Grid", "lucide:grid-3x3", "Show the cells around the pointer in the viewport.", true,
                                       []() { return Editor2D::Get().ShowGrid; }, [](bool on) { Editor2D::Get().ShowGrid = on; }));
        options->AddChild(ToolButton("Edit Tile Set", "lucide:settings-2", "Open the tile set: collision, terrains, animation.", true, [this]()
        {
            if (OpenAsset && m_TileSet != 0)
                OpenAsset(m_TileSet);
        }));

        m_Sheet = NoxUI::MakeUI<SheetCanvas>();
        m_Sheet->Texture = [this]() { const TileSource* source = Source(); return source ? source->Texture : AssetHandle(0); };
        m_Sheet->Grid = [this]()
        {
            const TileSource* source = Source();
            return source ? SheetGrid{ source->TileSize, source->Margin, source->Separation, source->Columns } : SheetGrid{};
        };
        m_Sheet->EmptyText = [this]()
        {
            Entity target = Target ? Target() : Entity{};
            if (!target || !target.HasComponent<TilemapComponent>())
                return std::string("Select a Tilemap in the scene");
            return std::string(target.GetComponent<TilemapComponent>().TileSet == 0 ? "Pick a Tile Set in the Inspector" : "This tile set has no picture yet: open it to add one");
        };
        m_Sheet->OnPointer = [this](SheetCanvas::Pointer what, glm::vec2 pixel, const NoxUI::UIPointerEvent&)
        {
            const SheetGrid grid = m_Sheet->Grid();
            const glm::ivec2 cell = grid.CellAt(pixel, m_Sheet->Shown().Size);
            m_Hover = what == SheetCanvas::Pointer::Leave ? glm::ivec2(-1) : cell;
            if (what == SheetCanvas::Pointer::Down)
                m_DragFrom = cell;
            if (what == SheetCanvas::Pointer::Up)
                m_DragFrom = glm::ivec2(-1);
            else if (m_DragFrom.x >= 0 && cell.x >= 0)
                PickTiles(m_DragFrom, cell);
            return what != SheetCanvas::Pointer::Hover;
        };
        m_Sheet->PaintOver = [this](NoxUI::UIDrawList& d, const SheetCanvas& canvas)
        {
            const SheetGrid grid = m_Sheet->Grid();
            const glm::ivec2 count = grid.Count(canvas.Shown().Size);
            if (count.x <= 0)
                return;
            const glm::vec4 border = NoxUI::ThemeColor("ViewportBoxSelectBorder", { 1.0f, 0.63f, 0.16f, 0.95f });
            const glm::vec4 fill = NoxUI::ThemeColor("ViewportBoxSelect", { 0.90f, 0.55f, 0.12f, 0.20f });
            for (const TileCell& tile : Editor2D::Get().Brush.Cells)
                if (!tile.IsEmpty() && SourceOf(tile.Id) == m_Source && CellOf(tile.Id) / count.x < count.y)
                    canvas.Mark(d, grid.Region(CellOf(tile.Id) % count.x, CellOf(tile.Id) / count.x), border, fill);
            if (m_Hover.x >= 0)
                canvas.Mark(d, grid.Region(m_Hover.x, m_Hover.y), { 1.0f, 1.0f, 1.0f, 0.7f }, glm::vec4(0.0f), 1.0f);
        };

        m_Tiles = m_Sheet;
        auto terrainTools = Row("PanelToolbar");
        terrainTools->AddChild(ToggleButton("Join All", "lucide:combine", "Painted cells join every neighbour of the same terrain (ground, water).", false,
                                            []() { return !Editor2D::Get().TerrainPath; }, [](bool) { Editor2D::Get().TerrainPath = false; }));
        terrainTools->AddChild(ToggleButton("Path", "lucide:route", "Painted cells join only along the way you drag (roads, fences side by side).", false,
                                            []() { return Editor2D::Get().TerrainPath; }, [](bool) { Editor2D::Get().TerrainPath = true; }));
        terrainTools->AddChild(Filler());
        const auto [column, list] = Asset2DEditor::MakeColumn(terrainTools);
        m_Terrains = column;
        m_TerrainList = list;

        m_Root->AddChild(tools);
        m_Root->AddChild(options);
        m_Root->AddChild(m_Tiles);
        m_Root->AddChild(m_Terrains);
        m_TileSet = 0;
        m_Version = ~0ull;
        Update();
    }

    void TilePalettePanel::Rebuild()
    {
        const TileSetAsset* tileSet = TileSet();
        std::vector<std::string> names;
        int shown = 0;
        if (tileSet)
            for (const TileSource& source : tileSet->Data.Sources)
            {
                if (source.Id == m_Source)
                    shown = static_cast<int>(names.size());
                names.push_back(source.Name.empty() ? AssetDisplayName(source.Texture, "Source") : source.Name);
            }
        m_Source = tileSet && !tileSet->Data.Sources.empty() ? tileSet->Data.Sources[static_cast<size_t>(shown)].Id : -1;
        m_Sources->SetItems(names.empty() ? std::vector<std::string>{ "No Source" } : std::move(names));
        m_Sources->SetSelectedIndex(shown);

        m_TerrainList->ClearChildren();
        Editor2D& tool = Editor2D::Get();
        const int count = tileSet ? static_cast<int>(tileSet->Data.Terrains.size()) : 0;
        if (tool.Terrain >= count || (tool.Terrain < 0 && count > 0))
            tool.Terrain = count > 0 ? 0 : -1;
        for (int i = 0; i < count; ++i)
        {
            const TileTerrain& terrain = tileSet->Data.Terrains[static_cast<size_t>(i)];
            auto row = NoxUI::Button(terrain.Name.empty() ? "(no name)" : terrain.Name, [i]()
            {
                Editor2D::Get().Terrain = i;
                Editor2D::Get().Tool = TileTool::Terrain;
                Editor2D::Get().SetMode(Editor2DMode::Tiles);
            });
            row->StyleClass = "PopoverRow";
            row->Icon = "lucide:shapes";
            row->IconColor = glm::vec4(glm::vec3(terrain.Color), 1.0f);
            row->AlignStart = true;
            row->WidthMode = NoxUI::UISizeMode::Fill;
            PanelChrome::SyncOn(row, [i]() { return Editor2D::Get().Terrain == i; });
            m_TerrainList->AddChild(row);
        }
        if (count == 0)
            m_TerrainList->AddChild(PanelChrome::MutedLabel(tileSet ? "This tile set has no terrains. Open it to add one." : "Select a Tilemap in the scene."));
    }

    void TilePalettePanel::Update()
    {
        if (!m_Root)
            return;
        const TileSetAsset* tileSet = TileSet();
        const AssetHandle handle = tileSet ? tileSet->Handle : AssetHandle(0);
        const uint64_t version = tileSet ? tileSet->Version : 0;
        if (handle != m_TileSet || version != m_Version)
        {
            const bool other = handle != m_TileSet;
            m_TileSet = handle;
            m_Version = version;
            if (other)
            {
                // Tiles of another set mean nothing here.
                Editor2D::Get().Brush = {};
                m_Sheet->FitView();
            }
            Rebuild();
        }
        const bool terrain = Editor2D::Get().Tool == TileTool::Terrain;
        m_Tiles->Visible = !terrain;
        m_Terrains->Visible = terrain;
        // The picker took tiles of another source from the map: show that one.
        if (const TilePattern& brush = Editor2D::Get().Brush; tileSet && m_DragFrom.x < 0 && !brush.Cells.empty() && !brush.Cells.front().IsEmpty())
            if (const int32_t source = SourceOf(brush.Cells.front().Id); source != m_Source && Editor2D::Get().Tool == TileTool::Picker && SourceWithId(tileSet->Data, source))
            {
                m_Source = source;
                Rebuild();
                m_Sheet->FitView();
            }
    }
}
