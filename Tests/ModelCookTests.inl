// A model cooked again while its skeleton and clips are loaded: they are read again with it (EditorAssetManager::RereadCookedWith).
#include "NoxCore/Animation/AnimationSequence.h"
#include "NoxCore/Animation/Skeleton.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Asset/MaterialSerializer.h"
#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Project/Project.h"

namespace ModelCookTests
{
    using namespace Nox;

    // A triangle on a chain of `joints` bones, and the clip "Wave" of `seconds` that moves the last one.
    void WriteModel(const std::filesystem::path& path, int joints, float seconds)
    {
        std::string bin;
        const auto put = [&](const auto& values) { bin.append(reinterpret_cast<const char*>(values.data()), sizeof(values[0]) * values.size()); };
        put(std::array<float, 9>{ 0, 0, 0, 1, 0, 0, 0, 1, 0 });                          // 0: positions
        put(std::array<float, 9>{ 0, 0, 1, 0, 0, 1, 0, 0, 1 });                          // 36: normals
        put(std::array<uint8_t, 12>{});                                                 // 72: joints
        put(std::array<float, 12>{ 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 });                // 84: weights
        put(std::array<uint16_t, 4>{ 0, 1, 2, 0 });                                     // 132: indices
        put(std::array<float, 2>{ 0.0f, seconds });                                     // 140: times
        put(std::array<float, 6>{ 0, 1, 0, 0, 2, 0 });                                   // 148: values
        for (int i = 0; i < joints; ++i)                                                // 172: inverse bind matrices
            put(std::array<float, 16>{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 });
        std::string nodes = R"({"mesh":0,"skin":0})", list, roots = "0,1";
        for (int i = 0; i < joints; ++i)
        {
            nodes += std::format(R"(,{{"name":"Bone{}"{}}})", i, i + 1 < joints ? std::format(R"(,"children":[{}])", i + 2) : "");
            list += std::format("{}{}", i ? "," : "", i + 1);
        }
        std::string json = std::format(
            R"({{"asset":{{"version":"2.0"}},"scene":0,"scenes":[{{"nodes":[{}]}}],"nodes":[{}],"skins":[{{"joints":[{}],"inverseBindMatrices":7}}],)"
            R"("meshes":[{{"primitives":[{{"attributes":{{"POSITION":0,"NORMAL":1,"JOINTS_0":2,"WEIGHTS_0":3}},"indices":4}}]}}],)"
            R"("animations":[{{"name":"Wave","channels":[{{"sampler":0,"target":{{"node":{},"path":"translation"}}}}],"samplers":[{{"input":5,"output":6}}]}}],)"
            R"("buffers":[{{"byteLength":{}}}],"bufferViews":[{{"buffer":0,"byteOffset":0,"byteLength":36}},{{"buffer":0,"byteOffset":36,"byteLength":36}},)"
            R"({{"buffer":0,"byteOffset":72,"byteLength":12}},{{"buffer":0,"byteOffset":84,"byteLength":48}},{{"buffer":0,"byteOffset":132,"byteLength":6}},)"
            R"({{"buffer":0,"byteOffset":140,"byteLength":8}},{{"buffer":0,"byteOffset":148,"byteLength":24}},{{"buffer":0,"byteOffset":172,"byteLength":{}}}],)"
            R"("accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},{{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"}},)"
            R"({{"bufferView":2,"componentType":5121,"count":3,"type":"VEC4"}},{{"bufferView":3,"componentType":5126,"count":3,"type":"VEC4"}},)"
            R"({{"bufferView":4,"componentType":5123,"count":3,"type":"SCALAR"}},{{"bufferView":5,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[{}]}},)"
            R"({{"bufferView":6,"componentType":5126,"count":2,"type":"VEC3"}},{{"bufferView":7,"componentType":5126,"count":{},"type":"MAT4"}}]}})",
            roots, nodes, list, joints, bin.size(), joints * 64, seconds, joints);
        json.resize((json.size() + 3) / 4 * 4, ' ');
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        const auto word = [&](uint32_t value) { file.write(reinterpret_cast<const char*>(&value), 4); };
        word(0x46546C67);
        word(2);
        word(static_cast<uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
        word(static_cast<uint32_t>(json.size()));
        word(0x4E4F534A);
        file << json;
        word(static_cast<uint32_t>(bin.size()));
        word(0x004E4942);
        file << bin;
    }

    // A triangle with the material "Clay": its color and its normal map, the pictures in the file in this order.
    void WriteTile(const std::filesystem::path& path, bool colorFirst, float roughness)
    {
        std::ofstream bin(std::filesystem::path(path).replace_extension(".bin"), std::ios::binary | std::ios::trunc);
        const auto put = [&](const auto& values) { bin.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(sizeof(values[0]) * values.size())); };
        put(std::array<float, 9>{ 0, 0, 0, 1, 0, 0, 0, 1, 0 });
        put(std::array<float, 9>{ 0, 0, 1, 0, 0, 1, 0, 0, 1 });
        put(std::array<float, 6>{ 0, 0, 1, 0, 0, 1 });
        put(std::array<uint16_t, 4>{ 0, 1, 2, 0 });
        const char* color = R"({"uri":"data:image/png;base64,Q09MT1I="})"; // "COLOR"
        const char* normal = R"({"uri":"data:image/png;base64,Tk9STUFM"})"; // "NORMAL"
        std::ofstream(path, std::ios::trunc) << std::format(
            R"({{"asset":{{"version":"2.0"}},"scene":0,"scenes":[{{"nodes":[0]}}],"nodes":[{{"mesh":0}}],)"
            R"("meshes":[{{"primitives":[{{"attributes":{{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2}},"indices":3,"material":0}}]}}],)"
            R"("materials":[{{"name":"Clay","pbrMetallicRoughness":{{"baseColorTexture":{{"index":{}}},"roughnessFactor":{}}},"normalTexture":{{"index":{}}}}}],)"
            R"("textures":[{{"source":0}},{{"source":1}}],"images":[{},{}],"buffers":[{{"uri":"{}","byteLength":104}}],)"
            R"("bufferViews":[{{"buffer":0,"byteOffset":0,"byteLength":36}},{{"buffer":0,"byteOffset":36,"byteLength":36}},{{"buffer":0,"byteOffset":72,"byteLength":24}},{{"buffer":0,"byteOffset":96,"byteLength":6}}],)"
            R"("accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},{{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"}},)"
            R"({{"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"}},{{"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}}]}})",
            colorFirst ? 0 : 1, roughness, colorFirst ? 1 : 0, colorFirst ? color : normal, colorFirst ? normal : color,
            std::filesystem::path(path).replace_extension(".bin").filename().string());
    }
}

// EditorAssetManager::ImportChanged (NoxEditor --import): a project of its own, its files changed between the runs.
void TestBatchImport()
{
    using namespace Nox;
    std::error_code error;
    const std::filesystem::path root = std::filesystem::temp_directory_path(error) / "NoxBatchImportTest";
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root / "Assets/Models", error);
    std::ofstream(root / "Batch.nproj") << "Project:\n  Name: Batch\n  FormatVersion: 1\n  AssetDirectory: Assets\n  AssetRegistryPath: AssetRegistry.nxr\n"
                                           "  ScriptsDirectory: Scripts\n  ScriptModulePath: Binaries/Scripts/Batch.dll\n  StartScene: 0\n  WorldUnitsPerMeter: 100\n";
    std::ofstream(root / "Assets/AssetRegistry.nxr") << "AssetRegistry:\n"
        "  - Handle: 21\n    FilePath: Models/Beast.nmesh\n    Type: AssetType::Mesh\n    SourceFilePath: Models/Beast.glb\n"
        "  - Handle: 22\n    FilePath: Textures/Wall.ntex\n    Type: AssetType::Texture2D\n    SourceFilePath: Wall.bmp.png\n";
    // A picture of 4 x 4 pixels: an uncompressed DDS would do as well, a PNG is what projects have. (stb reads a BMP by its content.)
    const auto picture = [&](uint8_t red)
    {
        std::vector<uint8_t> bytes = { 'B', 'M', 102, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 4, 0, 0, 0, 4, 0, 0, 0, 1, 0, 24, 0, 0, 0, 0, 0, 48, 0, 0, 0,
                                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        for (int i = 0; i < 16; ++i)
            bytes.insert(bytes.end(), { 10, 20, red });
        std::ofstream(root / "Assets/Wall.bmp.png", std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    const auto touch = [&](const char* file) // (two writes in one clock tick look the same to the hash cache)
    {
        static int step = 0;
        std::filesystem::last_write_time(root / "Assets" / file, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(++step), error);
    };
    const auto run = [&](bool newModels = false)
    {
        ImportChangedReport report;
        if (Project::Load(root / "Batch.nproj"))
            report = Project::GetActive()->GetEditorAssetManager()->ImportChanged({ newModels, {} });
        return report;
    };
    const auto imported = [](const ImportChangedReport& report, const char* source)
    {
        return std::ranges::any_of(report.Files, [&](const ImportedFile& file) { return file.Ok && file.Source.generic_string() == source; });
    };

    ModelCookTests::WriteModel(root / "Assets/Models/Beast.glb", 3, 1.0f);
    picture(200);
    ImportChangedReport report = run();
    Check(imported(report, "Models/Beast.glb") && imported(report, "Wall.bmp.png") && report.Failed == 0, "import: everything the first time");
    Check(std::filesystem::exists(root / "Assets/Models/Beast.nmesh") && std::filesystem::exists(root / "Assets/Models/Beast.nskel") &&
          std::filesystem::exists(root / "Assets/Textures/Wall.ntex"), "import: the cooked files are there");
    report = run();
    Check(report.Files.empty() && report.UpToDate == 2, "import: nothing the second time");
    Check(Project::GetActive()->GetEditorAssetManager()->FindHandleByPath("Models/Beast.nskel", AssetType::Skeleton) != 0,
          "import: the skeleton that came with the model is in the registry");

    ModelCookTests::WriteModel(root / "Assets/Models/Beast.glb", 5, 2.0f);
    touch("Models/Beast.glb");
    report = run();
    Check(report.Files.size() == 1 && imported(report, "Models/Beast.glb"), "import: the changed model alone");
    picture(90);
    touch("Wall.bmp.png");
    report = run();
    Check(report.Files.size() == 1 && imported(report, "Wall.bmp.png"), "import: the changed picture alone");
    Check(Project::GetActive()->GetEditorAssetManager()->GetMetadata(21).FilePath == "Models/Beast.nmesh", "import: the assets keep their handles");

    // A broken file fails, by name, and the others are imported all the same; put right, it is imported.
    std::ofstream(root / "Assets/Models/Beast.glb", std::ios::trunc) << "not a model";
    touch("Models/Beast.glb");
    picture(30);
    touch("Wall.bmp.png");
    report = run();
    Check(report.Failed == 1 && imported(report, "Wall.bmp.png") && !imported(report, "Models/Beast.glb"), "import: a broken model fails, the picture is imported");
    Check(std::filesystem::exists(root / "Assets/Models/Beast.nmesh"), "import: the last good cook of a broken model stays");
    Check(run().Failed == 1, "import: it fails again until it is put right");
    ModelCookTests::WriteModel(root / "Assets/Models/Beast.glb", 4, 1.0f);
    touch("Models/Beast.glb");
    report = run();
    Check(report.Failed == 0 && imported(report, "Models/Beast.glb"), "import: put right, it is imported");

    // A model nobody imported: named, and imported when asked for -- one asset a mesh, its materials registered.
    ModelCookTests::WriteTile(root / "Assets/Models/Tile.gltf", true, 0.5f);
    report = run();
    Check(report.Files.empty() && report.NewModels.size() == 1 && report.NewModels[0] == "Models/Tile.gltf", "import: a new model is only named");
    report = run(true);
    const auto assets = Project::GetActive()->GetEditorAssetManager();
    const AssetHandle tile = assets->FindHandleByPath("Models/Tile/Meshes/Node_0.nsmesh", AssetType::StaticMesh);
    Check(imported(report, "Models/Tile.gltf") && report.NewModels.empty() && tile != 0, "import: a new model when asked for");
    Check(assets->FindHandleByPath("Models/Tile/Materials/Tile_Clay.nmat", AssetType::Material) != 0, "import: with its material");
    report = run(true);
    Check(!imported(report, "Models/Tile.gltf") && Project::GetActive()->GetEditorAssetManager()->FindHandleByPath("Models/Tile/Meshes/Node_0.nsmesh", AssetType::StaticMesh) == tile,
          "import: imported once, with the same handle after");

    // One program at a time on a project's files.
    {
        const auto held = EditorAssetManager::LockProject(root);
        Check(held && !EditorAssetManager::LockProject(root), "import: a project that is open is refused");
    }
    Check(EditorAssetManager::LockProject(root) != nullptr, "import: free again once it is closed");

    // A registry that cannot be read is kept, not written over.
    const char* broken = "AssetRegistry:\n  - Handle: 21\n    FilePath: [\n";
    std::ofstream(root / "Assets/AssetRegistry.nxr", std::ios::trunc) << broken;
    Check(Project::Load(root / "Batch.nproj") && Project::GetActive()->GetEditorAssetManager()->IsRegistryUnreadable(), "import: an unreadable registry is noticed");
    std::ifstream kept(root / "Assets/AssetRegistry.nxr.unreadable");
    Check(std::string(std::istreambuf_iterator<char>(kept), {}) == broken, "import: and kept");
}

void TestModelCook()
{
    using namespace Nox;
    std::printf("Model cook\n");
    const NoxTasks::JobSystem jobs;
    std::error_code error;
    const std::filesystem::path root = std::filesystem::temp_directory_path(error) / "NoxModelCookTest";
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root / "Assets" / "Models", error);
    std::ofstream(root / "ModelCookTest.nproj") << "Project:\n  Name: ModelCookTest\n  FormatVersion: 1\n  AssetDirectory: Assets\n  AssetRegistryPath: AssetRegistry.nxr\n"
                                                   "  ScriptsDirectory: Scripts\n  ScriptModulePath: Binaries/Scripts/ModelCookTest.dll\n  StartScene: 0\n  WorldUnitsPerMeter: 100\n";
    std::ofstream(root / "Assets/AssetRegistry.nxr") << "AssetRegistry:\n"
        "  - Handle: 11\n    FilePath: Models/Beast.nmesh\n    Type: AssetType::Mesh\n    SourceFilePath: Models/Beast.glb\n"
        "  - Handle: 12\n    FilePath: Models/Beast.nskel\n    Type: AssetType::Skeleton\n    SourceFilePath: Models/Beast.nskel\n"
        "  - Handle: 13\n    FilePath: Models/Beast_Wave.nanim\n    Type: AssetType::AnimationSequence\n    SourceFilePath: Models/Beast_Wave.nanim\n";
    Check(Project::Load(root / "ModelCookTest.nproj") != nullptr, "model cook: the test project loads");
    if (!Project::GetActive())
        return;
    const auto assets = Project::GetActive()->GetEditorAssetManager();
    const AssetMetadata mesh = assets->GetMetadata(11);
    const auto bones = [&]
    {
        const Ref<Asset> asset = assets->GetAsset(12);
        const auto* skeleton = asset ? dynamic_cast<const Skeleton*>(&*asset) : nullptr;
        return skeleton && !skeleton->Skins.empty() ? skeleton->Skins[0]->Joints.size() : 0;
    };
    const auto length = [&]
    {
        const Ref<Asset> asset = assets->GetAsset(13);
        const auto* clip = asset ? dynamic_cast<const AnimationSequence*>(&*asset) : nullptr;
        return clip ? clip->Duration : 0.0f;
    };

    // Asked for before the first cook (a fresh copy of a project): missing, and there once the model is cooked.
    ModelCookTests::WriteModel(root / "Assets/Models/Beast.glb", 3, 1.0f);
    Check(bones() == 0 && length() == 0.0f, "model cook: nothing before the first cook");
    Check(MeshImporter::CookMesh(root / "Assets", mesh), "model cook: the model cooks");
    assets->RereadCookedWith(mesh);
    Check(bones() == 3 && length() == 1.0f, "model cook: skeleton and clip are there after it");

    // Changed in Blender: other bones, a longer clip.
    ModelCookTests::WriteModel(root / "Assets/Models/Beast.glb", 5, 2.0f);
    Check(MeshImporter::CookMesh(root / "Assets", mesh), "model cook: the changed model cooks");
    Check(bones() == 3, "model cook: what is loaded is still the old skeleton");
    assets->RereadCookedWith(mesh);
    Check(bones() == 5 && length() == 2.0f, "model cook: the changed skeleton and clip come with the model");

    // The materials of a model exported again, its pictures in another order (they are numbered in the file's order).
    AssetMetadata tile;
    tile.Type = AssetType::StaticMesh;
    tile.FilePath = "Models/Tile.nsmesh";
    tile.SourceFilePath = "Models/Tile.gltf";
    const std::filesystem::path clay = root / "Assets/Materials/Tile_Clay.nmat";
    const auto cook = [&](bool colorFirst, float roughness)
    {
        ModelCookTests::WriteTile(root / "Assets/Models/Tile.gltf", colorFirst, roughness);
        return MeshImporter::CookMesh(root / "Assets", tile);
    };
    const auto read = [&]
    {
        MaterialData material;
        MaterialSerializer::Deserialize(clay, material);
        return material;
    };
    const auto picture = [&](const std::string& path)
    {
        std::ifstream file(root / "Assets" / path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    Check(cook(true, 0.5f) && picture(read().BaseColorTexturePath) == "COLOR" && picture(read().NormalTexturePath) == "NORMAL",
          "model cook: a new model writes its material");
    Check(cook(false, 0.25f) && picture(read().BaseColorTexturePath) == "COLOR" && picture(read().NormalTexturePath) == "NORMAL" && read().RoughnessFactor == 0.25f,
          "model cook: a material nobody edited follows the changed model, whatever the order of its pictures");
    MaterialData edited = read();
    edited.RoughnessFactor = 0.9f;
    edited.NormalTexturePath = "Textures/Mine.png";
    MaterialSerializer::Serialize(clay, edited);
    Check(cook(true, 0.4f) && picture(read().BaseColorTexturePath) == "COLOR" && read().NormalTexturePath == "Textures/Mine.png" && read().RoughnessFactor == 0.9f,
          "model cook: edits made in the engine stay, the untouched color map follows");

    // The .bin beside a .gltf changed, not a character of the .gltf (an exporter moved vertices): not the cook's source any more.
    Check(MeshImporter::IsCookCurrent(root / "Assets", tile), "model cook: a fresh cook is current");
    {
        std::fstream bin(root / "Assets/Models/Tile.bin", std::ios::binary | std::ios::in | std::ios::out);
        const float moved = 0.75f;
        bin.write(reinterpret_cast<const char*>(&moved), sizeof(moved));
    }
    std::filesystem::last_write_time(root / "Assets/Models/Tile.bin", std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2));
    Check(!MeshImporter::IsCookCurrent(root / "Assets", tile), "model cook: a changed .bin makes the cook out of date");

    TestBatchImport();
}
