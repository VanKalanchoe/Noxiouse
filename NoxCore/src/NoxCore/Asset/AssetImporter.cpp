#include "AssetImporter.h"

#include "TextureImporter.h"
#include "SceneImporter.h"
#include "MeshImporter.h"

#include <map>

#include "AnimationImporter.h"
#include "SkeletalMeshImporter.h"
#include "SkeletonImporter.h"
#include "MaterialImporter.h"
#include "NodeGraphImporter.h"
#include "PrefabImporter.h"
#include "TimelineImporter.h"
#include "VolumeImporter.h"
#include "VfxAsset.h"
#include "UIDocumentAsset.h"
#include "NoxCore/Sprite2D/SpriteFramesAsset.h"
#include "NoxCore/Tilemap/TileSetAsset.h"
#include "NoxCore/Voxel/VoxelWorldGenAsset.h"
#include "NoxCore/Input/InputAssets.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Renderer/Font.h"
#include "NoxCore/Audio/AudioClip.h"
#include "NoxCore/Audio/AcousticData.h"

namespace Nox
{
    using AssetImportFunction = std::function<Ref<Asset>(AssetHandle, const AssetMetadata&)>;
    /*static std::map<AssetType, AssetImportFunction> s_AssetImportFunctions = 
    {
        { AssetType::Texture2D, TextureImporter::ImportTexture2D },
        { AssetType::Scene, SceneImporter::ImportScene }
    };*/
    
    static std::map<AssetType, AssetImportFunction> s_AssetImportFunctions = 
    {
        { AssetType::Texture2D, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(TextureImporter::ImportTexture2D(h, meta));
        }},
        { AssetType::Scene, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(SceneImporter::ImportScene(h, meta));
        }},
        { AssetType::MeshSource, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset>
        {
            return Ref<Asset>(MeshImporter::ImportMesh(h, meta));
        }},
        { AssetType::Mesh, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset>
        {
            return Ref<Asset>(MeshImporter::ImportMesh(h, meta));
        }},
        { AssetType::StaticMesh, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset>
        {
            return Ref<Asset>(MeshImporter::ImportStaticMesh(h, meta));
        }},
        { AssetType::Skeleton, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(SkeletonImporter::ImportSkeleton(h, meta));
        }},
        { AssetType::AnimationSequence, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(AnimationImporter::ImportAnimation(h, meta));
        }},
        { AssetType::SkeletalMesh, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(SkeletalMeshImporter::ImportSkeletalMesh(h, meta));
        }},
        { AssetType::Material, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(MaterialImporter::ImportMaterial(h, meta));
        }},
        { AssetType::AnimationGraph, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(NodeGraphImporter::ImportNodeGraph(h, meta));
        }},
        { AssetType::AudioGraph, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(NodeGraphImporter::ImportNodeGraph(h, meta));
        }},
        { AssetType::MaterialGraph, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(NodeGraphImporter::ImportNodeGraph(h, meta));
        }},
        { AssetType::Prefab, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(PrefabImporter::ImportPrefab(h, meta));
        }},
        { AssetType::Timeline, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(TimelineImporter::ImportTimeline(h, meta));
        }},
        { AssetType::Font, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            Ref<Font> font = CreateRef<Font>(Project::GetActiveAssetDirectory() / meta.FilePath);
            if (!font->IsValid())
                return {};
            font->Handle = h;
            return Ref<Asset>(font);
        }},
        { AssetType::AudioClip, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            Ref<AudioClip> clip = AudioClip::Load(Project::GetActiveAssetDirectory() / meta.FilePath, meta.AudioSettings.LoadType);
            if (!clip)
                return {};
            clip->Handle = h;
            return Ref<Asset>(clip);
        }},
        { AssetType::AcousticData, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            Ref<AcousticData> data = LoadAcousticData(Project::GetActiveAssetDirectory() / meta.FilePath);
            if (!data)
                return {};
            data->Handle = h;
            return Ref<Asset>(data);
        }},
        { AssetType::Volume, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(VolumeImporter::ImportVolume(h, meta));
        }},
        { AssetType::Vfx, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            Ref<VfxAsset> vfx = CreateRef<VfxAsset>();
            if (!vfx->Load(Project::GetActiveAssetDirectory() / meta.FilePath))
                return {};
            vfx->Handle = h;
            return Ref<Asset>(vfx);
        }},
        { AssetType::UIDocument, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            Ref<UIDocumentAsset> doc = CreateRef<UIDocumentAsset>();
            if (!doc->Load(Project::GetActiveAssetDirectory() / meta.FilePath))
                return {};
            doc->Handle = h;
            return Ref<Asset>(doc);
        }},
        { AssetType::InputAction, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(InputAssetIO::ImportAction(h, meta));
        }},
        { AssetType::InputMappingContext, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(InputAssetIO::ImportContext(h, meta));
        }},
        { AssetType::SpriteFrames, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(SpriteFramesAsset::Import(h, meta));
        }},
        { AssetType::TileSet, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(TileSetAsset::Import(h, meta));
        }},
        { AssetType::VoxelWorldGenerator, [](AssetHandle h, const AssetMetadata& meta) -> Ref<Asset> {
            return Ref<Asset>(VoxelWorldGenAsset::Import(h, meta));
        }}
    };
    
    
    Ref<Asset> AssetImporter::ImportAsset(AssetHandle handle, const AssetMetadata& metadata)
    {
        if (s_AssetImportFunctions.find(metadata.Type) == s_AssetImportFunctions.end())
        {
            NOX_CORE_ERROR("No importer available for asset type: {}", (uint16_t)metadata.Type);
            return {};
        }
        
        return s_AssetImportFunctions.at(metadata.Type)(handle, metadata);
    }
}
