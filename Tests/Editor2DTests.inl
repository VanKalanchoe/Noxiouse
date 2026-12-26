// The editor's 2D side (docs/plans/2D_Systems_Plan_2026-12.md, E1-E3) without its windows: new assets, ready-made entities, the project
// template's scene, and what the tile tools do to a map (Editor2D::ApplyTool, the function the viewport's strokes call).
#include "Assets2D.h"
#include "Editor2D.h"
#include "Entities2D.h"

#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"
#include <NoxTasks/JobSystem.h>

static void TestEditor2DAssets()
{
    SECTION("2D editor: new assets");
    CHECK(Assets2D::GuessCell({ 256, 128 }) == glm::ivec2(16) && Assets2D::GuessCell({ 192, 32 }) == glm::ivec2(32) && Assets2D::GuessCell({ 12, 9 }) == glm::ivec2(12, 9),
          "a sheet's cells are guessed: 16 x 16, a strip's height, a small picture whole");

    std::error_code error;
    const std::filesystem::path folder = std::filesystem::temp_directory_path(error) / "NoxEditor2DTests";
    std::filesystem::remove_all(folder, error);
    std::filesystem::create_directories(folder, error);
    const std::filesystem::path frames = folder / "Hero.nspriteframes", tiles = folder / "Ground.ntileset";
    CHECK(Assets2D::CreateAssetFile(frames, AssetType::SpriteFrames, 0) && Assets2D::CreateAssetFile(tiles, AssetType::TileSet, 0), "empty Sprite Frames and Tile Set files are written");
    auto read = [](const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    SpriteFramesData framesData;
    TileSetData tileData;
    std::string message;
    CHECK(DeserializeSpriteFrames(read(frames), framesData, &message) && DeserializeTileSet(read(tiles), tileData, &message), "both files are read back ({})", message);
    { std::ofstream(frames, std::ios::binary | std::ios::trunc) << "mine"; }
    CHECK(!Assets2D::CreateAssetFile(frames, AssetType::SpriteFrames, 0) && read(frames) == "mine", "a file that is there is never written over");
    std::filesystem::remove_all(folder, error);
}

static void TestEditor2DEntities()
{
    SECTION("2D editor: entities");
    const NoxTasks::JobSystem jobs; // (a scene builds its systems' graphs on it, as in the application)
    Scene scene;
    CHECK(!Entities2D::IsScene2D(scene), "an empty scene is not a 2D one");
    for (const Entities2D::Entry& entry : Entities2D::List())
    {
        Entity entity = Entities2D::Create(scene, entry.Type, { 10.0, 20.0, 0.0 });
        CHECK(entity && entity.GetComponent<TransformComponent>().Translation == glm::dvec3(10.0, 20.0, 0.0), "Add > 2D > {} is made where it is asked for", entry.Label);
    }
    CHECK(Entities2D::IsScene2D(scene), "with them the scene is a 2D one");

    Scene game;
    Entities2D::BuildTemplate(game);
    int cameras = 0, bodies = 0;
    bool view = false;
    for (auto handle : game.GetAllEntitiesWith<CameraComponent>())
    {
        const auto& camera = Entity(handle, &game).GetComponent<CameraComponent>();
        ++cameras;
        view = camera.Primary && camera.Camera.GetProjectionType() == SceneCamera::ProjectionType::Orthographic;
    }
    for ([[maybe_unused]] auto handle : game.GetAllEntitiesWith<RigidBody2DComponent, BoxCollider2DComponent, SpriteRendererComponent>())
        ++bodies;
    CHECK(cameras == 1 && view && bodies == 2 && Entities2D::IsScene2D(game), "the 2D template: one primary orthographic camera, a floor and a box");
}

static void TestEditor2DTiles()
{
    SECTION("2D editor: tile tools");
    Ref<TileSetAsset> tileSet = CreateRef<TileSetAsset>();
    TileSource& source = tileSet->Data.AddSource("Ground");
    source.Columns = 8;
    tileSet->Data.Terrains.push_back({ "Grass", glm::vec4(1.0f), TerrainMode::Sides });
    for (int mask = 0; mask < 16; ++mask) // (one picture per case of the four sides: N, E, S, W)
    {
        TileInfo& info = source.Tiles[static_cast<uint16_t>(16 + mask)];
        info.Terrain = 0;
        for (int side = 0; side < 4; ++side)
            info.Peering[static_cast<size_t>(side) * 2] = (mask >> side & 1) ? 0 : -1;
    }
    ++tileSet->Version;
    const auto tile = [&](uint32_t cell) { return TileCell{ MakeTileId(static_cast<uint32_t>(source.Id), cell), 0 }; };

    TilemapComponent map;
    map.Data = std::make_shared<TilemapData>();
    Editor2D tool;
    TileEditRecorder recorder;
    // A 2 x 2 brush: y counts up, the sheet's rows count down.
    tool.Brush.Size = { 2, 2 };
    tool.Brush.Cells = { tile(8), tile(9), tile(0), tile(1) };

    tool.ApplyTool(map, *tileSet, TileTool::Rectangle, { 3, 2 }, { 0, 0 }, recorder);
    bool pattern = map.Data->Count() == 12;
    for (int y = 0; y <= 2; ++y)
        for (int x = 0; x <= 3; ++x)
            pattern &= map.Data->Get({ x, y }) == tool.Brush.Get({ x % 2, y % 2 });
    CHECK(pattern, "a rectangle of 4 x 3 repeats the 2 x 2 brush from its lower left corner, whichever corners it was dragged between");
    const std::vector<TileChange> edits = recorder.Finish(*map.Data);
    CHECK(edits.size() == 12, "the stroke is one step of 12 cells");

    tool.Brush.Size = { 1, 1 };
    tool.Brush.Cells = { tile(5) };
    tool.ApplyTool(map, *tileSet, TileTool::Bucket, { 0, 0 }, { 0, 0 }, recorder);
    CHECK(map.Data->Get({ 0, 0 }) == tile(5) && map.Data->Get({ 2, 0 }) == tile(8) && recorder.Finish(*map.Data).size() == 1,
          "Fill with Connected on takes only the same tiles that touch");
    tool.FillContiguous = false;
    tool.ApplyTool(map, *tileSet, TileTool::Bucket, { 2, 0 }, { 2, 0 }, recorder);
    CHECK(map.Data->Get({ 2, 0 }) == tile(5) && map.Data->Get({ 0, 2 }) == tile(5) && map.Data->Get({ 2, 2 }) == tile(5), "Fill with Connected off takes every such tile");
    recorder.Finish(*map.Data);

    tool.ApplyTool(map, *tileSet, TileTool::Eraser, { 0, 0 }, { 3, 0 }, recorder);
    CHECK(map.Data->Get({ 1, 0 }).IsEmpty() && map.Data->Count() == 8, "the eraser takes a line away");
    recorder.Cancel(*map.Data);
    CHECK(map.Data->Count() == 12, "Escape gives the cells of the stroke back");

    *map.Data = TilemapData();
    tool.Terrain = 0;
    tool.ApplyTool(map, *tileSet, TileTool::Terrain, { 0, 0 }, { 2, 0 }, recorder);
    CHECK(map.Data->Get({ 0, 0 }) == tile(16 + 2) && map.Data->Get({ 1, 0 }) == tile(16 + 10) && map.Data->Get({ 2, 0 }) == tile(16 + 8),
          "the terrain brush picks the left end, the middle and the right end");
    recorder.Finish(*map.Data);

    // Flip and rotate the brush: four quarters are none.
    tool.Brush.Size = { 2, 1 };
    tool.Brush.Cells = { tile(0), tile(1) };
    const TilePattern before = tool.Brush;
    tool.RotateBrush();
    const bool turned = tool.Brush.Size == glm::ivec2(1, 2) && tool.Brush.Cells[0].Flags != 0;
    for (int i = 0; i < 3; ++i)
        tool.RotateBrush();
    CHECK(turned && tool.Brush.Size == before.Size && tool.Brush.Cells == before.Cells, "R turns a 2 x 1 brush upright with its pictures; four times is back where it was");
    tool.FlipBrush(true);
    CHECK(tool.Brush.Cells[0].Id == tile(1).Id && tool.Brush.Cells[0].Flags == TileCell::kFlipH, "X mirrors the order and the pictures");
}

static void TestEditor2DUnits()
{
    SECTION("2D editor: lengths in the world's own units");
    CHECK(WorldUnits::ParseDisplayUnit("units") == WorldUnits::DisplayUnit::Units && WorldUnits::ParseDisplayUnit("m") == WorldUnits::DisplayUnit::Meters &&
              WorldUnits::ParseDisplayUnit("?") == WorldUnits::DisplayUnit::Centimeters, "the setting's names are read");
    CHECK(std::string(WorldUnits::DefaultDisplayUnit(16.0f)) == "units" && std::string(WorldUnits::DefaultDisplayUnit(100.0f)) == "cm",
          "a project of 16 units a meter shows its units, one in centimeters centimeters");
    const WorldUnits::DisplayUnit before = WorldUnits::GetDisplayUnit();
    WorldUnits::SetDisplayUnit(WorldUnits::DisplayUnit::Units);
    CHECK(WorldUnits::Format(48.0f) == "48 units" && WorldUnits::Format(1.5f) == "1.50 units", "written as they are stored");
    WorldUnits::SetDisplayUnit(before);
}

static void TestEditor2D()
{
    TestEditor2DUnits();
    TestEditor2DAssets();
    TestEditor2DEntities();
    TestEditor2DTiles();
}
