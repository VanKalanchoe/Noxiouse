// Tilemaps (docs/plans/2D_Systems_Plan_2026-12.md, T1-T3): the cells' text, grids, tile set files, terrains, editing and colliders.
#include "NoxCore/Tilemap/PolygonDecompose.h"
#include "NoxCore/Tilemap/TileGrid.h"
#include "NoxCore/Tilemap/TilemapCollision.h"
#include "NoxCore/Tilemap/TilemapData.h"
#include "NoxCore/Tilemap/TilemapEdit.h"
#include "NoxCore/Tilemap/TileTerrain.h"

#include <box2d/box2d.h>

#include <chrono>
#include <cmath>
#include <bit>
#include <cfloat>
#include <map>
#include <random>
#include <set>

namespace
{
    using Nox::TileCell;
    using Nox::TilemapData;

    // A tile set with one source; `masks` gives one tile each of terrain 0 (own-terrain bits), from cell 0 on.
    Nox::TileSetData MakeTerrainSet(Nox::TerrainMode mode, const std::vector<int>& masks, Nox::TileShape shape = Nox::TileShape::Square)
    {
        Nox::TileSetData set;
        set.Shape = shape;
        set.Terrains.push_back({ "Grass", glm::vec4(1.0f), mode });
        Nox::TileSource& source = set.AddSource("Ground");
        source.Columns = 16;
        for (size_t i = 0; i < masks.size(); ++i)
        {
            Nox::TileInfo& info = source.Tiles[static_cast<uint16_t>(i)];
            info.Terrain = 0;
            info.SetPeeringMask(static_cast<uint8_t>(masks[i]));
        }
        return set;
    }

    // The 47 pictures of a blob set: every mask whose corners have both their sides.
    std::vector<int> BlobMasks()
    {
        std::vector<int> masks;
        for (int mask = 0; mask < 256; ++mask)
        {
            bool valid = true;
            for (int corner : { 1, 3, 5, 7 })
                if (mask >> corner & 1)
                    valid &= (mask >> (corner - 1) & 1) && (mask >> ((corner + 1) & 7) & 1);
            if (valid)
                masks.push_back(mask);
        }
        return masks;
    }

    int MaskAt(const TilemapData& data, const Nox::TileSetData& set, glm::ivec2 cell)
    {
        const Nox::TileInfo* info = set.GetInfo(data.Get(cell).Id);
        return info ? info->GetPeeringMask() : -1;
    }

    double PolygonArea(const std::vector<glm::vec2>& polygon)
    {
        double area = 0.0;
        for (size_t i = 0; i < polygon.size(); ++i)
        {
            const glm::dvec2 a(polygon[i]), b(polygon[(i + 1) % polygon.size()]);
            area += a.x * b.y - a.y * b.x;
        }
        return area * 0.5;
    }

    double MillisecondsSince(std::chrono::steady_clock::time_point start)
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
}

static void TestTilemapCells()
{
    SECTION("tilemaps: cells");
    TilemapData data;
    std::mt19937 random(7);
    std::map<std::pair<int, int>, TileCell> expected;
    for (int i = 0; i < 5000; ++i)
    {
        const glm::ivec2 cell(static_cast<int>(random() % 200) - 100, static_cast<int>(random() % 200) - 100);
        TileCell tile;
        if (random() % 4 != 0)
            tile = { Nox::MakeTileId(random() % 3, random() % 500), static_cast<uint8_t>(random() % 8) };
        data.Set(cell, tile);
        if (tile.IsEmpty())
            expected.erase({ cell.x, cell.y });
        else
            expected[{ cell.x, cell.y }] = tile;
    }
    const auto same = [&](const TilemapData& map)
    {
        size_t found = 0;
        map.ForEach([&](glm::ivec2 cell, const TileCell& tile)
        {
            const auto it = expected.find({ cell.x, cell.y });
            found += it != expected.end() && it->second == tile ? 1 : 0;
        });
        return found == expected.size() && map.Count() == expected.size();
    };
    const std::string text = data.Encode();
    TilemapData read;
    const bool decoded = read.Decode(text);
    CHECK(same(data) && decoded && same(read) && read.Encode() == text, "{} random cells (negative ones too) come back from {} characters of text, the same text again",
          expected.size(), text.size());

    TilemapData damaged;
    const std::string broken = text.substr(0, text.size() / 2);
    const bool refused = !damaged.Decode(broken) && damaged.Empty() && damaged.GetUnreadText() == broken;
    damaged.Set({ 1, 1 }, { 5, 0 });
    CHECK(refused && damaged.GetUnreadText() == broken && damaged.Count() == 1, "unreadable cells: refused, their text kept, also after painting");

    const uint64_t before = read.GetVersion();
    TilemapData::ChunkMap chunks = read.GetChunks();
    read.Set({ 3, 3 }, read.Get({ 3, 3 })); // nothing changes
    const bool still = read.GetVersion() == before;
    read.Set({ 3, 3 }, { 77, 1 });
    size_t changed = 0;
    for (const auto& [key, chunk] : read.GetChunks())
        changed += !chunks.contains(key) || chunks.at(key).Version != chunk.Version ? 1 : 0;
    CHECK(still && read.GetVersion() > before && changed == 1, "setting a cell changes one chunk's version, setting the same tile none");

    TilemapData copy = read;
    copy.Set({ 3, 3 }, {});
    CHECK(read.Get({ 3, 3 }).Id == 77 && copy.Get({ 3, 3 }).IsEmpty(), "a copy has cells of its own");
    copy.Assign(read);
    CHECK(copy.Encode() == read.Encode(), "Assign takes the other's cells");

    const auto start = std::chrono::steady_clock::now();
    TilemapData large;
    Nox::TilemapEdit::PaintRect(large, { -256, -256 }, { 255, 255 }, { 3, 0 });
    glm::ivec2 low, high;
    const bool bounds = large.GetBounds(low, high) && low == glm::ivec2(-256) && high == glm::ivec2(255);
    CHECK(bounds && large.Count() == 512 * 512 && large.GetChunks().size() == 1024, "512 x 512 cells filled in {:.1f} ms, 1024 chunks", MillisecondsSince(start));
    Nox::TilemapEdit::PaintRect(large, { 255, 255 }, { -256, -256 }, {});
    CHECK(large.Empty() && large.Encode().empty(), "erased again: no chunk left");
}

static void TestTileGrids()
{
    SECTION("tilemaps: grids");
    using enum Nox::TileShape;
    const char* shapes[] = { "square", "isometric", "pointy hexagons", "flat hexagons" };
    std::mt19937 random(11);
    std::uniform_real_distribution<double> unit(-1.0, 1.0);
    for (Nox::TileShape shape : { Square, Isometric, HexagonPointy, HexagonFlat })
    {
        bool roundTrip = true, inside = true, neighbors = true, bounds = true;
        for (int layout = 0; layout < 6; ++layout)
        {
            const Nox::TileGrid grid(shape, static_cast<Nox::TileLayout>(layout), { 32.0f, shape == Isometric ? 16.0f : 28.0f });
            const std::vector<glm::vec2> outline = grid.GetOutline();
            for (int y = -9; y <= 9; ++y)
                for (int x = -9; x <= 9; ++x)
                {
                    const glm::ivec2 cell(x, y);
                    const glm::dvec2 center = grid.CellToLocal(cell);
                    roundTrip &= grid.LocalToCell(center) == cell && grid.FromLattice(grid.ToLattice(cell)) == cell;
                    // Every point inside the outline belongs to the cell, points just outside to another one.
                    for (size_t i = 0; i < outline.size(); ++i)
                    {
                        const glm::dvec2 edge = glm::mix(glm::dvec2(outline[i]), glm::dvec2(outline[(i + 1) % outline.size()]), 0.5 + 0.45 * unit(random));
                        inside &= grid.LocalToCell(center + edge * 0.98) == cell && grid.LocalToCell(center + edge * 1.02) != cell;
                    }
                    // Neighbours are mutual, and those over a side touch.
                    for (int d = 0; d < 8; ++d)
                        if (glm::ivec2 next, back; grid.GetNeighbor(cell, static_cast<Nox::TileDirection>(d), next))
                            neighbors &= next != cell && grid.GetNeighbor(next, static_cast<Nox::TileDirection>((d + 4) & 7), back) && back == cell;
                    std::set<std::pair<int, int>> touching;
                    for (size_t i = 0; i < outline.size(); ++i)
                    {
                        const glm::dvec2 middle = glm::dvec2(outline[i] + outline[(i + 1) % outline.size()]) * 0.5;
                        const glm::ivec2 over = grid.LocalToCell(center + middle * 1.01);
                        touching.insert({ over.x, over.y });
                    }
                    for (const glm::ivec2& next : grid.GetNeighbors(cell))
                        neighbors &= touching.erase({ next.x, next.y }) == 1;
                    neighbors &= touching.empty();
                }
            glm::dvec2 low, high;
            grid.GetBounds({ -3, 2 }, { 6, 7 }, low, high);
            for (const glm::ivec2& cell : Nox::TilemapEdit::RectCells({ -3, 2 }, { 6, 7 }))
                for (const glm::vec2& point : outline)
                {
                    const glm::dvec2 at = grid.CellToLocal(cell) + glm::dvec2(point);
                    bounds &= at.x >= low.x - 1e-6 && at.y >= low.y - 1e-6 && at.x <= high.x + 1e-6 && at.y <= high.y + 1e-6;
                }
        }
        CHECK(roundTrip && inside, "{}, all six layouts: position -> cell -> position, up to the outline", shapes[static_cast<int>(shape)]);
        CHECK(neighbors && bounds, "{}: neighbours are mutual and touch, the box of a rectangle holds it", shapes[static_cast<int>(shape)]);
    }
    const Nox::TileGrid square(Square, Nox::TileLayout::Stacked, glm::vec2(16.0f));
    CHECK(square.CellToLocal({ 0, 0 }) == glm::dvec2(8.0) && square.LocalToCell({ -0.1, 16.0 }) == glm::ivec2(-1, 1), "cell (0, 0) starts at the entity");
    const Nox::TileGrid diamond(Isometric, Nox::TileLayout::DiamondUp, { 32.0f, 16.0f });
    CHECK(diamond.CellToLocal({ 1, 0 }) - diamond.CellToLocal({ 0, 0 }) == glm::dvec2(16.0, 8.0)
              && diamond.CellToLocal({ 0, 1 }) - diamond.CellToLocal({ 0, 0 }) == glm::dvec2(-16.0, 8.0), "Diamond Up: x goes up right, y up left");
}

static void TestTileSetFiles()
{
    SECTION("tilemaps: tile set files");
    Nox::TileSetData set;
    set.Shape = Nox::TileShape::HexagonFlat;
    set.Layout = Nox::TileLayout::DiamondUp;
    set.TileSize = { 24, 20 };
    set.Terrains.push_back({ "Grass: \"wild\"", { 0.1f, 0.2f, 0.3f, 1.0f }, Nox::TerrainMode::Corners });
    set.Terrains.push_back({ "Dirt", glm::vec4(1.0f), Nox::TerrainMode::Sides });
    set.AddSource("A").Texture = 123456789012345ull;
    set.AddSource("Trees").Margin = { 2, 3 };
    Nox::TileSource& trees = *set.FindSource(1);
    trees.Separation = { 1, 2 };
    trees.Columns = 7;
    trees.TileSize = { 48, 64 };
    Nox::TileInfo& info = trees.Tiles[9];
    info.Size = { 2, 3 };
    info.TextureOffset = { 1.5f, -4.0f };
    info.Collision = Nox::TileCollision::Polygon;
    info.Polygons = { { { -8, -8 }, { 8, -8 }, { 0, 4.25f } }, { { 1, 2 }, { 3, 2 }, { 3, 4 }, { 1, 4 } } };
    info.OneWay = info.Occluder = info.AnimationRandomStart = true;
    info.Friction = 0.05f;
    info.Restitution = 0.7f;
    info.AnimationCells = { 9, 11, 13 };
    info.AnimationFPS = 8.0f;
    info.AnimationDurations = { 1.0f, 2.5f };
    info.Terrain = 1;
    info.Peering = { 1, -1, 0, -1, 1, 1, -1, 0 };
    info.Probability = 0.25f;
    info.YSortOrigin = -6.0f;
    info.OrderOffset = 3;
    info.Color = { 0.5f, 0.6f, 0.7f, 0.8f };
    info.Custom = { { "spawn", "chicken" }, { "yes", "no: #1" } };
    Nox::TileSetData read;
    std::string error;
    const std::string text = Nox::SerializeTileSet(set);
    const bool parsed = Nox::DeserializeTileSet(text, read, &error);
    const Nox::TileInfo* back = parsed ? read.GetInfo(Nox::MakeTileId(1, 9)) : nullptr;
    CHECK(back && *back == info && read.Shape == set.Shape && read.Layout == set.Layout && read.TileSize == set.TileSize && read.Terrains.size() == 2
              && read.Terrains[0].Name == set.Terrains[0].Name && read.Terrains[0].Mode == Nox::TerrainMode::Corners && read.Sources[0].Texture == set.Sources[0].Texture
              && read.Sources[1].Margin == trees.Margin && read.Sources[1].Columns == 7 && Nox::SerializeTileSet(read) == text,
          "every setting of a tile set comes back from its file {}", error);
    Nox::TileSetData untouched = set;
    CHECK(!Nox::DeserializeTileSet("Scene: 5", untouched, &error) && !Nox::DeserializeTileSet("TileSet: {Version: 99}", untouched, &error)
              && !Nox::DeserializeTileSet("TileSet: [", untouched, &error) && untouched.Sources.size() == 2, "other files, newer versions and broken ones are refused: {}", error);

    // 2 x 3 cells of 48 x 64 at column 2, row 1, margin 2 / 3, separation 1 / 2.
    CHECK(set.GetRegion(Nox::MakeTileId(1, 9), 0) == glm::vec4(2 + 2 * 49, 3 + 66, 2 * 48 + 1, 3 * 64 + 2 * 2), "a tile of several cells: margin and separation counted");
    Nox::TileSource wide;
    wide.TileSize = { 16, 16 };
    wide.Margin = { 1, 1 };
    wide.Separation = { 1, 1 };
    CHECK(Nox::TileSetData::GetColumns(wide, 1 + 4 * 17) == 4 && Nox::TileSetData::GetColumns(wide, 1 + 4 * 17 - 1) == 4, "columns from the texture's width");
    CHECK(Nox::TileSetData::GetAnimationCell(info, 9, 0.0) == 9 && Nox::TileSetData::GetAnimationCell(info, 9, 1.1 / 8.0) == 11
              && Nox::TileSetData::GetAnimationCell(info, 9, 3.4 / 8.0) == 11 && Nox::TileSetData::GetAnimationCell(info, 9, 3.6 / 8.0) == 13
              && Nox::TileSetData::GetAnimationCell(info, 9, 4.6 / 8.0) == 9 && Nox::TileSetData::GetAnimationCell(info, 9, 0.0, 0.5f) == 11,
          "animation frames by their lengths, around again, and from a phase");

    set.Sources.erase(set.Sources.begin());
    const bool stays = set.GetInfo(Nox::MakeTileId(1, 9)) != nullptr && set.GetSource(Nox::MakeTileId(0, 0)) == nullptr;
    CHECK(stays && set.AddSource("New").Id == 2, "a source removed: the others keep their ids, a new one gets a fresh one");
}

static void TestTileTerrains()
{
    SECTION("tilemaps: terrains");
    const std::vector<int> blob = BlobMasks();
    CHECK(blob.size() == 47, "a blob set has {} pictures", blob.size());
    const Nox::TileSetData set = MakeTerrainSet(Nox::TerrainMode::CornersAndSides, blob);
    TilemapData data;
    const std::vector<glm::ivec2> block = Nox::TilemapEdit::RectCells({ 0, 0 }, { 2, 2 });
    CHECK(Nox::TilemapEdit::SetTerrain(data, set, 0, block), "3 x 3 cells painted");
    // N 1, NE 2, E 4, SE 8, S 16, SW 32, W 64, NW 128; y up
    CHECK(MaskAt(data, set, { 1, 1 }) == 255 && MaskAt(data, set, { 0, 0 }) == 1 + 2 + 4 && MaskAt(data, set, { 1, 0 }) == 1 + 2 + 4 + 64 + 128
              && MaskAt(data, set, { 2, 2 }) == 16 + 32 + 64 && MaskAt(data, set, { 0, 1 }) == 1 + 2 + 4 + 8 + 16,
          "its middle, corners and sides have the pictures they should");
    const glm::ivec2 hole(1, 1);
    Nox::TilemapEdit::SetTerrain(data, set, -1, { &hole, 1 });
    CHECK(data.Get(hole).IsEmpty() && MaskAt(data, set, { 0, 0 }) == 1 + 4 && MaskAt(data, set, { 1, 0 }) == 4 + 64, "a hole in it: the neighbours change, inner corners too");

    // Any shape painted cell by cell in any order equals the shape painted at once, and every picture is the exact one.
    std::mt19937 random(3);
    std::vector<glm::ivec2> cells;
    for (const glm::ivec2& cell : Nox::TilemapEdit::RectCells({ -12, -12 }, { 12, 12 }))
        if (random() % 5 < 3)
            cells.push_back(cell);
    TilemapData atOnce, oneByOne;
    Nox::TilemapEdit::SetTerrain(atOnce, set, 0, cells);
    std::shuffle(cells.begin(), cells.end(), random);
    for (const glm::ivec2& cell : cells)
        Nox::TilemapEdit::SetTerrain(oneByOne, set, 0, { &cell, 1 });
    bool exact = true;
    for (const glm::ivec2& cell : cells)
    {
        int mask = 0;
        const glm::ivec2 steps[] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 1, -1 }, { 0, -1 }, { -1, -1 }, { -1, 0 }, { -1, 1 } };
        for (int d = 0; d < 8; ++d)
            mask |= atOnce.Get(cell + steps[d]).IsEmpty() ? 0 : 1 << d;
        for (int corner : { 1, 3, 5, 7 })
            if (!(mask >> (corner - 1) & 1) || !(mask >> ((corner + 1) & 7) & 1))
                mask &= ~(1 << corner);
        exact &= MaskAt(atOnce, set, cell) == mask;
    }
    CHECK(exact && atOnce.Encode() == oneByOne.Encode(), "a random shape of {} cells: every picture exact, in any order of painting", cells.size());

    // Sixteen pictures by sides, and sets with holes: the closest picture.
    std::vector<int> sides;
    for (int i = 0; i < 16; ++i)
        sides.push_back((i & 1) | (i & 2) << 1 | (i & 4) << 2 | (i & 8) << 3);
    const Nox::TileSetData sixteen = MakeTerrainSet(Nox::TerrainMode::Sides, sides);
    TilemapData sideMap;
    Nox::TilemapEdit::SetTerrain(sideMap, sixteen, 0, block);
    CHECK(MaskAt(sideMap, sixteen, { 1, 1 }) == 1 + 4 + 16 + 64 && MaskAt(sideMap, sixteen, { 2, 0 }) == 1 + 64, "sixteen pictures by their sides");
    const Nox::TileSetData few = MakeTerrainSet(Nox::TerrainMode::CornersAndSides, { 255, 0, 1 + 2 + 4, 4 + 8 + 16, 16 + 32 + 64, 64 + 128 + 1,
                                                                                    255 & ~(16 | 8 | 32), 255 & ~(1 | 2 | 128), 255 & ~(4 | 2 | 8), 255 & ~(64 | 32 | 128) });
    TilemapData fewMap;
    Nox::TilemapEdit::SetTerrain(fewMap, few, 0, block);
    const Nox::TerrainLookup fewLookup(few);
    Nox::TerrainNeighbors inner;
    inner.fill(0);
    inner[1] = -1; // an inner corner this set has no picture for
    CHECK(MaskAt(fewMap, few, { 0, 0 }) == 7 && MaskAt(fewMap, few, { 1, 1 }) == 255 && !fewLookup.HasExact(0, inner)
              && fewLookup.Pick(0, inner, 0) == Nox::MakeTileId(0, 0), "a nine-picture set: exact where it can, the full picture for an inner corner it does not have");

    // Corners: a picture's corner is filled only where all four cells are.
    std::vector<int> corners;
    for (int i = 0; i < 16; ++i)
        corners.push_back((i & 1) << 1 | (i & 2) << 2 | (i & 4) << 3 | (i & 8) << 4);
    const Nox::TileSetData cornerSet = MakeTerrainSet(Nox::TerrainMode::Corners, corners);
    TilemapData cornerMap;
    Nox::TilemapEdit::SetTerrain(cornerMap, cornerSet, 0, block);
    CHECK(MaskAt(cornerMap, cornerSet, { 1, 1 }) == 2 + 8 + 32 + 128 && MaskAt(cornerMap, cornerSet, { 0, 0 }) == 2 && MaskAt(cornerMap, cornerSet, { 1, 0 }) == 2 + 128,
          "sixteen pictures by their corners");

    // Two terrains with a picture for the way from one to the other.
    Nox::TileSetData two = MakeTerrainSet(Nox::TerrainMode::Sides, sides);
    two.Terrains.push_back({ "Water", glm::vec4(1.0f), Nox::TerrainMode::Sides });
    Nox::TileInfo& shore = two.Sources[0].Tiles[100];
    shore.Terrain = 0;
    shore.Peering = { 0, -1, 1, -1, 0, -1, 0, -1 }; // water to the right
    two.Sources[0].Tiles[101].Terrain = 1;
    TilemapData coast;
    Nox::TilemapEdit::SetTerrain(coast, two, 0, Nox::TilemapEdit::RectCells({ 0, 0 }, { 4, 4 }));
    const bool dry = coast.Get({ 4, 2 }).Id != Nox::MakeTileId(0, 100);
    const glm::ivec2 water(5, 2);
    Nox::TilemapEdit::SetTerrain(coast, two, 1, { &water, 1 });
    CHECK(dry && coast.Get({ 4, 2 }).Id == Nox::MakeTileId(0, 100) && coast.Get({ 4, 1 }).Id != Nox::MakeTileId(0, 100), "a transition picture where the other terrain is beside it");

    // Equal pictures: by weight, the same every time, and one chosen by hand stays.
    Nox::TileSetData several = MakeTerrainSet(Nox::TerrainMode::Sides, sides);
    Nox::TileInfo variant = several.Sources[0].Tiles[15];
    variant.Probability = 0.25f;
    several.Sources[0].Tiles[50] = variant;
    TilemapData field, again;
    Nox::TilemapEdit::SetTerrain(field, several, 0, Nox::TilemapEdit::RectCells({ 0, 0 }, { 101, 101 }));
    Nox::TilemapEdit::SetTerrain(again, several, 0, Nox::TilemapEdit::RectCells({ 0, 0 }, { 101, 101 }));
    int rare = 0;
    field.ForEach([&](glm::ivec2, const TileCell& cell) { rare += cell.Id == 50 ? 1 : 0; });
    CHECK(rare > 1800 && rare < 2200 && field.Encode() == again.Encode(), "a variant with weight 0.25 beside one of 1: {} of 10000 cells (2000 expected), the same again", rare);
    const glm::ivec2 chosen(50, 50), beside(51, 50);
    field.Set(chosen, { 50, 0 });
    Nox::TilemapEdit::SetTerrain(field, several, 0, { &beside, 1 });
    CHECK(field.Get(chosen).Id == 50, "a variant placed by hand stays when a neighbour is painted");

    // A path joins along itself only.
    const std::vector<glm::ivec2> path = { { 0, 0 }, { 1, 0 }, { 2, 0 }, { 2, 1 }, { 1, 1 }, { 0, 1 } };
    TilemapData road;
    Nox::TilemapEdit::SetTerrainPath(road, sixteen, Nox::TerrainLookup(sixteen), 0, path);
    CHECK(MaskAt(road, sixteen, { 0, 0 }) == 4 && MaskAt(road, sixteen, { 1, 0 }) == 4 + 64 && MaskAt(road, sixteen, { 2, 0 }) == 1 + 64
              && MaskAt(road, sixteen, { 1, 1 }) == 4 + 64, "a path that turns back beside itself is not joined to itself");

    // Hexagons: six sides.
    std::vector<int> hexagons;
    for (int mask = 0; mask < 256; ++mask)
        if ((mask & ~0xEE) == 0)
            hexagons.push_back(mask);
    const Nox::TileSetData hexSet = MakeTerrainSet(Nox::TerrainMode::CornersAndSides, hexagons, Nox::TileShape::HexagonPointy);
    TilemapData hexMap;
    const Nox::TileGrid hexGrid(hexSet, glm::vec2(0.0f), 1.0f);
    std::vector<glm::ivec2> flower = hexGrid.GetNeighbors({ 4, 4 });
    flower.emplace_back(4, 4);
    Nox::TilemapEdit::SetTerrain(hexMap, hexSet, 0, flower);
    int joined = 0;
    for (const glm::ivec2& cell : hexGrid.GetNeighbors({ 4, 4 }))
        joined += std::popcount(static_cast<unsigned>(MaskAt(hexMap, hexSet, cell))) == 3 ? 1 : 0;
    CHECK(MaskAt(hexMap, hexSet, { 4, 4 }) == 0xEE && joined == 6, "hexagons: the middle one joined on six sides, those around it on three");

    TilemapData wide;
    const Nox::TerrainLookup lookup(set);
    const Nox::TileGrid grid(set, glm::vec2(0.0f), 1.0f);
    const auto start = std::chrono::steady_clock::now();
    Nox::TilemapEdit::SetTerrainRect(wide, grid, lookup, 0, { 0, 0 }, { 199, 199 });
    const double milliseconds = MillisecondsSince(start);
    CHECK(milliseconds < 100.0 && MaskAt(wide, set, { 100, 100 }) == 255 && MaskAt(wide, set, { 199, 199 }) == 16 + 32 + 64, "200 x 200 cells of a terrain in {:.1f} ms", milliseconds);
}

static void TestTilemapEditing()
{
    SECTION("tilemaps: editing");
    const Nox::TileSetData set = MakeTerrainSet(Nox::TerrainMode::CornersAndSides, BlobMasks());
    TilemapData data;
    Nox::TilemapEdit::PaintRect(data, { 0, 0 }, { 9, 9 }, { 5, 1 });
    const std::string before = data.Encode();
    Nox::TileEditRecorder recorder;
    Nox::TilemapEdit::PaintRect(data, { 2, 2 }, { 4, 4 }, { 6, 0 }, &recorder);
    Nox::TilemapEdit::PaintRect(data, { 3, 3 }, { 12, 3 }, {}, &recorder);
    Nox::TilemapEdit::PaintRect(data, { 2, 2 }, { 2, 2 }, { 5, 1 }, &recorder); // as it was: no change left
    Nox::TilemapEdit::SetTerrain(data, set, 0, Nox::TilemapEdit::RectCells({ 20, 20 }, { 23, 23 }), &recorder);
    const std::string after = data.Encode();
    const std::vector<Nox::TileChange> changes = recorder.Finish(data);
    Nox::ApplyTileChanges(data, changes, true);
    const bool undone = data.Encode() == before;
    Nox::ApplyTileChanges(data, changes, false);
    CHECK(undone && data.Encode() == after && changes.size() == 8 + 5 + 16 && recorder.Empty(), "a stroke of several edits: undone and done again as {} cell changes", changes.size());
    Nox::TilemapEdit::Paint(data, Nox::TilemapEdit::RectCells({ 0, 0 }, { 30, 30 }), {}, &recorder);
    recorder.Cancel(data);
    CHECK(data.Encode() == after, "a cancelled stroke leaves nothing");

    TilemapData room;
    Nox::TilemapEdit::PaintRect(room, { 0, 0 }, { 10, 10 }, { 1, 0 });
    Nox::TilemapEdit::PaintRect(room, { 1, 1 }, { 9, 9 }, {});
    Nox::TilemapEdit::PaintRect(room, { 5, 0 }, { 5, 10 }, { 1, 0 });
    const Nox::TileGrid square(Nox::TileShape::Square, Nox::TileLayout::Stacked, glm::vec2(16.0f));
    CHECK(Nox::TilemapEdit::BucketCells(room, square, { 2, 2 }, { 0, 0 }, { 10, 10 }).size() == 4 * 9
              && Nox::TilemapEdit::BucketCells(room, square, { 2, 2 }, { 0, 0 }, { 10, 10 }, false).size() == 8 * 9
              && Nox::TilemapEdit::BucketCells(room, square, { 50, 50 }, { 0, 0 }, { 10, 10 }).empty(), "bucket: one of two rooms, both when not contiguous");
    const Nox::TileGrid hexagons(Nox::TileShape::HexagonPointy, Nox::TileLayout::Stacked, glm::vec2(16.0f));
    TilemapData ring;
    Nox::TilemapEdit::Paint(ring, hexagons.GetNeighbors({ 0, 0 }), { 1, 0 });
    CHECK(Nox::TilemapEdit::BucketCells(ring, hexagons, { 0, 0 }, { -5, -5 }, { 5, 5 }).size() == 1, "bucket on hexagons: six cells close a room");

    const std::vector<glm::ivec2> line = Nox::TilemapEdit::LineCells(square, { 0, 0 }, { 7, -3 });
    bool lines = line.size() == 8 && line.front() == glm::ivec2(0) && line.back() == glm::ivec2(7, -3);
    for (Nox::TileShape shape : { Nox::TileShape::Isometric, Nox::TileShape::HexagonPointy, Nox::TileShape::HexagonFlat })
    {
        const Nox::TileGrid grid(shape, Nox::TileLayout::Stacked, { 32.0f, 24.0f });
        const std::vector<glm::ivec2> cells = Nox::TilemapEdit::LineCells(grid, { -3, 5 }, { 9, -8 });
        lines &= cells.front() == glm::ivec2(-3, 5) && cells.back() == glm::ivec2(9, -8);
        for (size_t i = 0; i + 1 < cells.size(); ++i)
        {
            const std::vector<glm::ivec2> next = grid.GetNeighbors(cells[i]);
            lines &= std::find(next.begin(), next.end(), cells[i + 1]) != next.end();
        }
    }
    CHECK(lines, "lines: from end to end without a gap, on every grid");

    // Turning a tile: the same as turning its picture's corners.
    const auto corner = [](TileCell tile, glm::vec2 at) // where the picture's point is shown
    {
        if (tile.Flags & TileCell::kTranspose)
            at = { -at.y, -at.x };
        if (tile.Flags & TileCell::kFlipH)
            at.x = -at.x;
        if (tile.Flags & TileCell::kFlipV)
            at.y = -at.y;
        return at;
    };
    bool turns = true;
    for (uint8_t flags = 0; flags < 8; ++flags)
    {
        const TileCell tile{ 1, flags };
        const glm::vec2 point(0.25f, 0.75f), shown = corner(tile, point);
        turns &= corner(Nox::TilemapEdit::RotateTile(tile, true), point) == glm::vec2(shown.y, -shown.x);
        turns &= corner(Nox::TilemapEdit::RotateTile(tile, false), point) == glm::vec2(-shown.y, shown.x);
        turns &= corner(Nox::TilemapEdit::FlipTile(tile, true), point) == glm::vec2(-shown.x, shown.y);
        turns &= corner(Nox::TilemapEdit::FlipTile(tile, false), point) == glm::vec2(shown.x, -shown.y);
    }
    CHECK(turns, "turning and flipping a tile, from all eight ways it can lie");
    TilemapData stamp;
    stamp.Set({ 0, 0 }, { 1, 0 });
    stamp.Set({ 1, 0 }, { 2, 0 });
    stamp.Set({ 2, 1 }, { 3, 0 });
    const Nox::TilePattern pattern = Nox::TilemapEdit::Copy(stamp, { 0, 0 }, { 2, 1 });
    Nox::TilePattern turned = Nox::TilemapEdit::RotatePattern(pattern, true);
    const bool clockwise = turned.Size == glm::ivec2(2, 3) && turned.Get({ 0, 2 }).Id == 1 && turned.Get({ 0, 1 }).Id == 2 && turned.Get({ 1, 0 }).Id == 3;
    for (int i = 0; i < 3; ++i)
        turned = Nox::TilemapEdit::RotatePattern(turned, true);
    CHECK(clockwise && turned.Cells == pattern.Cells && Nox::TilemapEdit::FlipPattern(pattern, true).Get({ 2, 0 }).Id == 1
              && Nox::TilemapEdit::RotatePattern(Nox::TilemapEdit::RotatePattern(pattern, true), false).Cells == pattern.Cells, "patterns turned (four times: as before) and flipped");
    TilemapData pasted;
    pasted.Set({ 11, 11 }, { 9, 0 });
    Nox::TilemapEdit::Paste(pasted, pattern, { 10, 10 });
    CHECK(pasted.Count() == 4 && pasted.Get({ 12, 11 }).Id == 3 && pasted.Get({ 11, 11 }).Id == 9, "pasting leaves what is under the pattern's empty cells");
}

static void TestPolygonDecompose()
{
    SECTION("tilemaps: polygons in convex pieces");
    const auto check = [](const std::vector<glm::vec2>& polygon, size_t atMost)
    {
        double area = 0.0;
        const std::vector<std::vector<glm::vec2>> pieces = Nox::DecomposeConvex(polygon);
        for (const std::vector<glm::vec2>& piece : pieces)
        {
            if (piece.size() < 3 || piece.size() > 8 || PolygonArea(piece) <= 0.0)
                return false;
            for (size_t i = 0; i < piece.size(); ++i)
            {
                const glm::vec2 a = piece[i], b = piece[(i + 1) % piece.size()], c = piece[(i + 2) % piece.size()];
                if ((b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x) < -1e-3f)
                    return false;
            }
            area += PolygonArea(piece);
        }
        return std::abs(area - std::abs(PolygonArea(polygon))) < 1e-3 * std::abs(PolygonArea(polygon)) && pieces.size() <= atMost;
    };
    const std::vector<glm::vec2> box = { { 0, 0 }, { 4, 0 }, { 4, 4 }, { 0, 4 } };
    std::vector<glm::vec2> clockwise(box.rbegin(), box.rend());
    CHECK(check(box, 1) && check(clockwise, 1), "a box is one piece, whichever way it is drawn");
    CHECK(check({ { 0, 0 }, { 2, 0 }, { 2, 0 }, { 4, 0 }, { 4, 2 }, { 4, 4 }, { 0, 4 }, { 0, 0 } }, 1), "repeated points and points on a side do not matter");
    CHECK(check({ { 0, 0 }, { 6, 0 }, { 6, 2 }, { 2, 2 }, { 2, 6 }, { 0, 6 } }, 2), "an L is two");
    CHECK(check({ { 0, 0 }, { 6, 0 }, { 6, 6 }, { 4, 6 }, { 4, 2 }, { 2, 2 }, { 2, 6 }, { 0, 6 } }, 3), "a U is three");
    std::vector<glm::vec2> circle, star;
    for (int i = 0; i < 24; ++i)
        circle.emplace_back(std::cos(i * 6.2831853f / 24) * 10.0f, std::sin(i * 6.2831853f / 24) * 10.0f);
    for (int i = 0; i < 20; ++i)
        star.emplace_back(std::cos(i * 6.2831853f / 20) * (i % 2 ? 4.0f : 10.0f), std::sin(i * 6.2831853f / 20) * (i % 2 ? 4.0f : 10.0f));
    CHECK(check(circle, 5) && check(star, 13), "a circle of 24 points: {} pieces, a star of ten rays: {}", Nox::DecomposeConvex(circle).size(), Nox::DecomposeConvex(star).size());
    std::mt19937 random(5);
    bool all = true;
    for (int i = 0; i < 300; ++i)
    {
        std::vector<glm::vec2> polygon;
        const int count = 3 + static_cast<int>(random() % 30);
        for (int k = 0; k < count; ++k)
        {
            const float radius = 2.0f + static_cast<float>(random() % 1000) * 0.02f, angle = k * 6.2831853f / static_cast<float>(count);
            polygon.emplace_back(std::cos(angle) * radius, std::sin(angle) * radius);
        }
        all &= check(polygon, static_cast<size_t>(count));
    }
    CHECK(all, "300 random jagged polygons: convex pieces of at most 8 points with the same area");
    const std::vector<glm::vec2> flat = { { 0, 0 }, { 5, 5 }, { 9, 9 } };
    CHECK(Nox::DecomposeConvex(flat).empty() && Nox::DecomposeConvex({}).empty(), "a flat one has none");
}

static void TestTilemapColliders()
{
    SECTION("tilemaps: colliders");
    // 0 full, 1 lower half, 2 slope up to the right, 3 slope up to the left, 4 platform (one-way, 4 pixels at the top), 5 full, slippery
    Nox::TileSetData set;
    Nox::TileSource& source = set.AddSource("Ground");
    source.Columns = 8;
    const auto polygon = [&](uint16_t cell, std::vector<glm::vec2> points)
    {
        source.Tiles[cell].Collision = Nox::TileCollision::Polygon;
        source.Tiles[cell].Polygons = { std::move(points) };
    };
    source.Tiles[0].Collision = Nox::TileCollision::Full;
    polygon(1, { { -8, -8 }, { 8, -8 }, { 8, 0 }, { -8, 0 } });
    polygon(2, { { -8, -8 }, { 8, -8 }, { 8, 8 } });
    polygon(3, { { -8, -8 }, { 8, -8 }, { -8, 8 } });
    polygon(4, { { -8, 4 }, { 8, 4 }, { 8, 8 }, { -8, 8 } });
    source.Tiles[4].OneWay = true;
    source.Tiles[5].Collision = Nox::TileCollision::Full;
    source.Tiles[5].Friction = 0.0f;
    const Nox::TileGrid grid(set, glm::vec2(0.0f), 1.0f);

    TilemapData floor;
    Nox::TilemapEdit::PaintRect(floor, { -40, -2 }, { 39, -1 }, { 0, 0 });
    size_t points = 0, loops = 0, solids = 0;
    double floorLength = 0.0;
    bool insideEdge = false;
    for (const auto& [key, chunk] : floor.GetChunks())
    {
        const Nox::TileCollisionMesh mesh = Nox::BuildTileCollision(floor, set, grid, key);
        solids += mesh.Solids.size();
        for (const Nox::TileCollisionMesh::Outline& outline : mesh.Outlines)
        {
            points += outline.Points.size();
            loops += outline.Loop ? 1 : 0;
            for (size_t i = 0; i < outline.Materials.size(); ++i)
            {
                const glm::vec2 a = outline.Points[i], b = outline.Points[(i + 1) % outline.Points.size()];
                if (a.y == 0.0f && b.y == 0.0f)
                    floorLength += a.x - b.x; // the free side is on the right: the floor runs to the left
                insideEdge |= a.x == b.x && std::abs(a.x) < 639.0f;
            }
        }
    }
    CHECK(floorLength == 80 * 16 && !insideEdge && loops == 0 && solids == floor.GetChunks().size(),
          "a floor of 80 x 2 tiles over {} chunks: one straight top, no edge between tiles or chunks ({} points, {} boxes)", floor.GetChunks().size(), points, solids);

    TilemapData island;
    Nox::TilemapEdit::PaintRect(island, { 2, 2 }, { 6, 6 }, { 0, 0 });
    island.Set({ 4, 4 }, {});
    island.Set({ 7, 7 }, { 0, 0 }); // touches a corner only
    const Nox::TileCollisionMesh mesh = Nox::BuildTileCollision(island, set, grid, { 0, 0 });
    std::vector<double> areas;
    for (const Nox::TileCollisionMesh::Outline& outline : mesh.Outlines)
        areas.push_back(outline.Loop && outline.Points.size() == 4 ? PolygonArea(outline.Points) / 256.0 : 0.0);
    std::sort(areas.begin(), areas.end());
    CHECK(areas == std::vector<double>({ -1.0, 1.0, 25.0 }), "a block with a hole and a tile at its corner: three outlines of four points, the hole's the other way round");
    double covered = 0.0;
    for (const Nox::TileCollisionMesh::Solid& solid : mesh.Solids)
        covered += PolygonArea(solid.Points) / 256.0;
    CHECK(covered == 25.0, "and {} boxes that cover its 25 tiles once", mesh.Solids.size());

    TilemapData steps;
    steps.Set({ 0, 0 }, { 0, 0 });
    steps.Set({ 1, 0 }, { 1, 0 });
    steps.Set({ -1, 0 }, { 2, 0 });
    steps.Set({ 2, 0 }, { 1, TileCell::kFlipV });
    std::vector<Nox::TileCollisionMesh::Outline> outlines;
    for (const glm::ivec2 key : { glm::ivec2(-1, 0), glm::ivec2(0, 0) })
        for (const Nox::TileCollisionMesh::Outline& outline : Nox::BuildTileCollision(steps, set, grid, key).Outlines)
            outlines.push_back(outline);
    // The slope's chunk: from (0, 16) down to (-16, 0) and along the bottom to (0, 0); the tile's left side is gone.
    bool slope = false, half = false;
    for (const Nox::TileCollisionMesh::Outline& outline : outlines)
    {
        slope |= outline.Points == std::vector<glm::vec2>({ { 0, 16 }, { -16, 0 }, { 0, 0 } }) && outline.Before == glm::vec2(16, 16);
        for (size_t i = 0; i + 1 < outline.Points.size() || (outline.Loop && i < outline.Points.size()); ++i)
            half |= outline.Points[i] == glm::vec2(16, 8) && outline.Points[(i + 1) % outline.Points.size()] == glm::vec2(16, 16);
    }
    CHECK(slope && half, "a slope beside a full tile goes on into it over the chunk's border; a half tile hides half of the side it touches");

    TilemapData platform;
    platform.Set({ 0, 0 }, { 0, 0 });
    platform.Set({ 1, 0 }, { 4, 0 });
    platform.Set({ 2, 0 }, { 4, 0 });
    const Nox::TileCollisionMesh joined = Nox::BuildTileCollision(platform, set, grid, { 0, 0 });
    bool oneWay = false, trimmed = false, floorJoined = false;
    for (const Nox::TileCollisionMesh::Outline& outline : joined.Outlines)
    {
        if (outline.OneWay)
            oneWay = outline.Points == std::vector<glm::vec2>({ { 48, 16 }, { 16, 16 } }) && outline.After == glm::vec2(0, 16);
        else
        {
            trimmed |= outline.Points.back() == glm::vec2(16, 15);
            floorJoined |= outline.Points.front() == glm::vec2(16, 16) && outline.Before == glm::vec2(32, 16);
        }
    }
    CHECK(oneWay && trimmed && floorJoined, "a platform beside a floor: only its top, joined to the floor, and no wall end to catch on");

    // In Box2D: the shapes as the scene makes them. A box slides over 80 tiles of floor and platforms without catching.
    const auto simulate = [&](const TilemapData& map, b2Vec2 position, b2Vec2 velocity, bool box, float seconds, float gravity = -160.0f)
    {
        b2SetLengthUnitsPerMeter(16.0f);
        b2WorldDef worldDef = b2DefaultWorldDef();
        worldDef.gravity = { 0.0f, gravity };
        const b2WorldId world = b2CreateWorld(&worldDef);
        const b2BodyDef groundDef = b2DefaultBodyDef();
        const b2BodyId ground = b2CreateBody(world, &groundDef);
        for (const auto& [key, chunk] : map.GetChunks())
        {
            const Nox::TileCollisionMesh collision = Nox::BuildTileCollision(map, set, grid, key);
            for (const Nox::TileCollisionMesh::Outline& outline : collision.Outlines)
            {
                std::vector<b2Vec2> chain;
                for (const glm::vec2& point : outline.Points)
                    chain.push_back({ point.x, point.y });
                b2SurfaceMaterial material = b2DefaultSurfaceMaterial();
                material.friction = 0.0f;
                b2ChainDef def = b2DefaultChainDef();
                def.points = chain.data();
                def.pointCount = static_cast<int>(chain.size());
                def.isLoop = outline.Loop;
                def.ghost1 = { outline.Before.x, outline.Before.y };
                def.ghost2 = { outline.After.x, outline.After.y };
                def.materials = &material;
                def.materialCount = 1;
                b2CreateChain(ground, &def);
            }
        }
        b2BodyDef bodyDef = b2DefaultBodyDef();
        bodyDef.type = b2_dynamicBody;
        bodyDef.position = position;
        bodyDef.linearVelocity = velocity;
        bodyDef.motionLocks.angularZ = true;
        const b2BodyId body = b2CreateBody(world, &bodyDef);
        b2ShapeDef shapeDef = b2DefaultShapeDef();
        shapeDef.material.friction = 0.0f;
        if (box)
        {
            const b2Polygon shape = b2MakeBox(5.0f, 7.0f);
            b2CreatePolygonShape(body, &shapeDef, &shape);
        }
        else
        {
            const b2Circle shape = { { 0.0f, 0.0f }, 6.0f };
            b2CreateCircleShape(body, &shapeDef, &shape);
        }
        glm::vec4 result(0.0f, 0.0f, FLT_MAX, -FLT_MAX); // where it is, the slowest it went sideways, the highest it was
        for (int step = 0; step < static_cast<int>(seconds * 60.0f); ++step)
        {
            b2World_Step(world, 1.0f / 60.0f, 4);
            const b2Vec2 at = b2Body_GetPosition(body);
            result.x = at.x;
            result.y = at.y;
            result.z = std::min(result.z, std::abs(b2Body_GetLinearVelocity(body).x));
            result.w = std::max(result.w, at.y);
        }
        b2DestroyWorld(world);
        return result;
    };
    TilemapData way = floor; // the floor's middle is platforms
    for (int x = -10; x < 10; ++x)
        for (int y : { -2, -1 })
            way.Set({ x, y }, y == -1 ? TileCell{ 4, 0 } : TileCell{});
    for (const bool box : { true, false })
        for (const float direction : { 1.0f, -1.0f })
        {
            const float rest = box ? 7.0f : 6.0f;
            const glm::vec4 plain = simulate(floor, { -500.0f * direction, rest + 0.1f }, { 300.0f * direction, 0.0f }, box, 3.0f);
            const glm::vec4 mixed = simulate(way, { -500.0f * direction, rest + 0.1f }, { 300.0f * direction, 0.0f }, box, 3.0f);
            CHECK(plain.z > 299.0f && std::abs(plain.y - rest) < 0.3f && mixed.z > 299.0f && std::abs(mixed.y - rest) < 0.3f && mixed.w < rest + 0.3f,
                  "a {} going {}: over 56 tiles, chunk borders and platforms without a bump (slowest {:.1f} and {:.1f} of 300)", box ? "box" : "ball",
                  direction > 0 ? "right" : "left", plain.z, mixed.z);
        }
    CHECK(simulate(floor, { 8.0f, 200.0f }, { 0.0f, -4000.0f }, true, 1.0f).y > 6.5f, "a box shot down at 250 m/s stops on the floor");
    CHECK(simulate(island, { 72.0f, 72.0f }, { 0.0f, 0.0f }, false, 1.0f).y > 69.0f, "a ball in the block's hole stays in it");

    TilemapData noise;
    std::mt19937 random(9);
    for (const glm::ivec2& cell : Nox::TilemapEdit::RectCells({ 0, 0 }, { 255, 255 }))
        if (random() % 2)
            noise.Set(cell, { random() % 6, static_cast<uint8_t>(random() % 8) });
    const auto start = std::chrono::steady_clock::now();
    size_t open = 0, edges = 0;
    for (const auto& [key, chunk] : noise.GetChunks())
        for (const Nox::TileCollisionMesh::Outline& outline : Nox::BuildTileCollision(noise, set, grid, key).Outlines)
        {
            open += outline.Loop ? 0 : 1;
            edges += outline.Materials.size();
            for (size_t i = 0; i + 1 < outline.Points.size(); ++i)
                if (glm::length(outline.Points[i] - outline.Points[i + 1]) < 0.1f)
                    edges = 0;
        }
    CHECK(edges > 0, "256 x 256 cells of random shapes and turns: {} edges in {} open outlines, {:.2f} ms per chunk", edges, open,
          MillisecondsSince(start) / static_cast<double>(noise.GetChunks().size()));

    // Isometric and hexagonal blocks: only the outline is left.
    bool shapes = true;
    for (const Nox::TileShape shape : { Nox::TileShape::Isometric, Nox::TileShape::HexagonPointy, Nox::TileShape::HexagonFlat })
    {
        Nox::TileSetData other;
        other.Shape = shape;
        other.TileSize = { 32, shape == Nox::TileShape::Isometric ? 16 : 28 };
        other.AddSource("A").Tiles[0].Collision = Nox::TileCollision::Full;
        const Nox::TileGrid otherGrid(other, glm::vec2(0.0f), 1.0f);
        TilemapData map;
        Nox::TilemapEdit::PaintRect(map, { -20, -20 }, { 20, 20 }, { 0, 0 });
        double area = 0.0;
        size_t sides = 0;
        for (const auto& [key, chunk] : map.GetChunks())
            for (const Nox::TileCollisionMesh::Outline& outline : Nox::BuildTileCollision(map, other, otherGrid, key).Outlines)
                for (size_t i = 0; i < outline.Materials.size(); ++i)
                {
                    const glm::dvec2 a(outline.Points[i]), b(outline.Points[(i + 1) % outline.Points.size()]);
                    area += (a.x * b.y - a.y * b.x) * 0.5;
                    ++sides;
                }
        const double expected = 41.0 * 41.0 * PolygonArea(otherGrid.GetOutline());
        shapes &= std::abs(area - expected) < expected * 1e-4 && sides < 41 * 4 * 4;
    }
    CHECK(shapes, "41 x 41 isometric and hexagonal tiles: the outlines of all chunks together enclose exactly them");
}

static void TestTilemaps()
{
    TestTilemapCells();
    TestTileGrids();
    TestTileSetFiles();
    TestTileTerrains();
    TestTilemapEditing();
    TestPolygonDecompose();
    TestTilemapColliders();
}
