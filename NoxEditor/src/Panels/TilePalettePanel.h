#pragma once

#include <functional>

#include "Panels/Asset2DEditor.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Tilemap/TilemapEdit.h"
#include "NoxCore/Tilemap/TileSetAsset.h"

namespace NoxUI
{
    class UIDropdown;
}

namespace Nox
{
    // Window > Tile Palette: the tiles of the selected tilemap's Tile Set to paint with in the viewport (Godot's TileMap panel): the tools
    // and their switches, the source's sheet to pick a tile or a block of tiles from, and the terrains for the terrain brush. What is picked
    // is kept in Editor2D, which does the painting.
    class TilePalettePanel
    {
    public:
        std::function<Entity()> Target; // the selected entity (null: none)
        std::function<void(AssetHandle)> OpenAsset;

        void Build();
        void Update(); // once a frame while its window is open
        const Ref<NoxUI::UIElement>& GetRoot() const { return m_Root; }

        // The tiles of a box of cells in a sheet as a brush: the sheet counts rows down, a brush counts them up.
        static TilePattern MakeBrush(int32_t source, glm::ivec2 from, glm::ivec2 to, int32_t columns);

    private:
        const TileSetAsset* TileSet() const; // the target's, loaded; null: none
        const TileSource* Source() const;
        void Rebuild();
        void PickTiles(glm::ivec2 from, glm::ivec2 to);

        Ref<NoxUI::UIElement> m_Root;
        Ref<NoxUI::UIElement> m_Tiles, m_Terrains;
        Ref<NoxUI::UIStackBox> m_TerrainList;
        Ref<NoxUI::UIDropdown> m_Sources;
        Ref<SheetCanvas> m_Sheet;

        AssetHandle m_TileSet = 0;
        uint64_t m_Version = ~0ull;
        int32_t m_Source = -1; // its id
        glm::ivec2 m_DragFrom{ -1 }, m_Hover{ -1 };
    };
}
