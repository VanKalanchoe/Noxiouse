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
}
