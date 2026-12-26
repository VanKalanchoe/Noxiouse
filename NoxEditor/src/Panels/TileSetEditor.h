#pragma once

#include <set>
#include <vector>

#include "NoxCore/Tilemap/TileSetAsset.h"
#include "NoxCore/Tilemap/TileTerrain.h"
#include "Panels/Asset2DEditor.h"

namespace NoxUI
{
    class UIPropertyRows;
}

namespace Nox
{
    // The window of a Tile Set (Godot's TileSet editor): its sources (textures cut into tiles), the sheet of the selected source with
    // three tools -- pick tiles, paint terrains, pick an animation's frames --, the selected tile enlarged with its collision
    // polygons to draw, and the details of the set, the source, the terrains and the selected tiles.
    class TileSetEditor final : public Asset2DEditor
    {
    public:
        explicit TileSetEditor(AssetHandle handle);

        const char* GetKind() const override { return "tile set"; }
        std::string GetWindowTitle() const override { return "Tile Set: " + m_Name; }
        NoxUI::UIVec2 GetDefaultSize() const override { return { 1240.0f, 800.0f }; }

        enum class Tool : uint8_t { Select, Terrain, Animation };

        // The surroundings a terrain's pictures can be asked for, in its mode, and how many of them have no picture of their own (a
        // corner only counts between two joined sides). For the "x of y" note.
        static std::pair<int, int> CountMissing(const TileSetData& data, const TerrainLookup& lookup, int32_t terrain);
        // The directions a terrain of this mode matches on this grid (bits by TileDirection).
        static uint8_t PeeringDirections(const TileSetData& data, TerrainMode mode);
        // Where a direction's mark sits in a tile, -1..1 from the middle, +y down (as the sheet is drawn).
        static glm::vec2 DirectionOffset(const TileSetData& data, TileDirection direction);

    protected:
        std::string Serialized() const override { return SerializeTileSet(m_Data); }
        bool Deserialize(const std::string& text, std::string* error) override;
        void ApplyToAsset() override;
        bool WriteFile(const std::filesystem::path& path) const override { return TileSetAsset::Save(path, m_Data); }
        void BuildPanels(NoxUI::UIStackBox& toolbar) override;
        void RebuildDetails() override;
        bool OnKey(const NoxUI::UIKeyEvent& e) override;
        void DataReplaced() override;

    private:
        TileSource* Source() { return m_Source >= 0 && m_Source < static_cast<int>(m_Data.Sources.size()) ? &m_Data.Sources[static_cast<size_t>(m_Source)] : nullptr; }
        const TileSource* Source() const { return const_cast<TileSetEditor*>(this)->Source(); }
        SheetGrid Grid() const;
        // A tile's settings to change (made when it has none yet) / to read (null: a plain tile).
        TileInfo& Edit(uint16_t cell) { return Source()->Tiles[cell]; }
        const TileInfo* Info(uint16_t cell) const;
        uint16_t Primary() const { return m_Primary; }
        bool HasSelection() const { return Source() && !m_Selected.empty(); }
        // Every selected tile gets the change; tiles left with nothing set are dropped from the asset again.
        void EditSelected(const std::function<void(TileInfo&)>& change, bool rebuild = false);
        void DropPlainTiles();

        void AddSource(AssetHandle texture);
        void SetSourceTexture(AssetHandle texture);
        void RemoveSource();
        void SelectSource(int index);

        bool SheetPointer(SheetCanvas::Pointer what, glm::vec2 pixel, const NoxUI::UIPointerEvent& e);
        void PaintSheet(NoxUI::UIDrawList& drawList, const SheetCanvas& canvas) const;
        void PaintTerrainMarks(NoxUI::UIDrawList& drawList, const SheetCanvas& canvas, const SheetGrid& grid, glm::ivec2 count) const;
        // The terrain part of a tile under a pixel: -1 its middle, else a TileDirection; false: none.
        bool TerrainPartAt(glm::vec2 pixel, glm::ivec2 cell, int& part) const;
        void PaintTerrainPart(uint16_t cell, int part, bool set);

        // The selected tile's collision polygons: points in pixels from the tile's middle, +y up.
        bool ShapePointer(SheetCanvas::Pointer what, glm::vec2 pixel, const NoxUI::UIPointerEvent& e);
        void PaintShape(NoxUI::UIDrawList& drawList, const SheetCanvas& canvas) const;
        glm::vec4 PrimaryRegion() const;
        glm::vec2 ShapeOrigin() const; // the cell's middle in the sheet's pixels
        void AddPolygon(bool full);
        void RemovePolygonPoint();

        void BuildSetDetails(NoxUI::UIPropertyRows& rows);
        void BuildSourceDetails(NoxUI::UIPropertyRows& rows);
        void BuildTerrainDetails(NoxUI::UIPropertyRows& rows);
        void BuildTileDetails(NoxUI::UIPropertyRows& rows);

        TileSetData m_Data;
        int m_Source = 0;
        Tool m_Tool = Tool::Select;
        std::set<uint16_t> m_Selected;
        std::set<uint16_t> m_SelectedBefore;
        uint16_t m_Primary = 0;
        glm::ivec2 m_DragFrom{ -1 }, m_HoverCell{ -1 };
        int m_Terrain = 0;
        bool m_PaintSets = true; // the stroke gives (or takes) the terrain
        int m_HoverPart = -2;

        int m_Polygon = -1, m_Point = -1;
        int m_HoverPolygon = -1, m_HoverPoint = -1, m_HoverEdge = -1;
        glm::vec2 m_HoverOnEdge{ 0.0f };
        bool m_DraggingPoint = false;
        bool m_SnapPoints = true;
        glm::vec4 m_TileColor{ 1.0f }; // the colour field's

        Ref<SheetCanvas> m_Sheet, m_Shape;
        Ref<NoxUI::UIStackBox> m_SourceList;
        Ref<NoxUI::UIStackBox> m_Details;
    };
}
