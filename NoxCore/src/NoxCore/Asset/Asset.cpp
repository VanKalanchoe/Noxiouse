#include "Asset.h"

namespace Nox
{
    std::string_view AssetTypeToString(AssetType type)
    {
        switch (type)
        {
        case AssetType::None: return "AssetType::None";
        case AssetType::Scene: return "AssetType::Scene";
        case AssetType::Texture2D: return "AssetType::Texture2D";
        case AssetType::MeshSource: return "AssetType::MeshSource";
        case AssetType::Mesh: return "AssetType::Mesh";
        case AssetType::StaticMesh: return "AssetType::StaticMesh";
        case AssetType::Material: return "AssetType::Material";
            
        case AssetType::Skeleton: return "AssetType::Skeleton";
        case AssetType::AnimationSequence: return "AssetType::AnimationSequence";
        case AssetType::SkeletalMesh: return "AssetType::SkeletalMesh";

        case AssetType::AnimationGraph: return "AssetType::AnimationGraph";
        case AssetType::Timeline: return "AssetType::Timeline";
        case AssetType::Prefab: return "AssetType::Prefab";
        case AssetType::Font: return "AssetType::Font";
        case AssetType::AudioClip: return "AssetType::AudioClip";
        case AssetType::AudioGraph: return "AssetType::AudioGraph";
        case AssetType::AudioMixer: return "AssetType::AudioMixer";
        case AssetType::AcousticData: return "AssetType::AcousticData";
        case AssetType::MaterialShader: return "AssetType::MaterialShader";
        case AssetType::MaterialGraph: return "AssetType::MaterialGraph";
        case AssetType::Volume: return "AssetType::Volume";
        case AssetType::Vfx: return "AssetType::Vfx";
        case AssetType::UIDocument: return "AssetType::UIDocument";
        case AssetType::InputAction: return "AssetType::InputAction";
        case AssetType::InputMappingContext: return "AssetType::InputMappingContext";
        case AssetType::SpriteFrames: return "AssetType::SpriteFrames";
        case AssetType::TileSet: return "AssetType::TileSet";
        case AssetType::VoxelWorldGenerator: return "AssetType::VoxelWorldGenerator";
        }

        return "AssetType::<Invalid>";
    }

    AssetType AssetTypeFromString(std::string_view assetType)
    {
        if (assetType == "AssetType::None") return AssetType::None;
        if (assetType == "AssetType::Scene") return AssetType::Scene;
        if (assetType == "AssetType::Texture2D") return AssetType::Texture2D;
        if (assetType == "AssetType::MeshSource") return AssetType::MeshSource;
        if (assetType == "AssetType::Mesh") return AssetType::Mesh;
        if (assetType == "AssetType::StaticMesh") return AssetType::StaticMesh;
        if (assetType == "AssetType::Material") return AssetType::Material;
        
        if (assetType == "AssetType::Skeleton") return AssetType::Skeleton;
        if (assetType == "AssetType::AnimationSequence") return AssetType::AnimationSequence;
        if (assetType == "AssetType::SkeletalMesh") return AssetType::SkeletalMesh;

        if (assetType == "AssetType::AnimationGraph") return AssetType::AnimationGraph;
        if (assetType == "AssetType::Timeline") return AssetType::Timeline;
        if (assetType == "AssetType::Prefab") return AssetType::Prefab;
        if (assetType == "AssetType::Font") return AssetType::Font;
        if (assetType == "AssetType::AudioClip") return AssetType::AudioClip;
        if (assetType == "AssetType::AudioGraph") return AssetType::AudioGraph;
        if (assetType == "AssetType::AudioMixer") return AssetType::AudioMixer;
        if (assetType == "AssetType::AcousticData") return AssetType::AcousticData;
        if (assetType == "AssetType::MaterialShader") return AssetType::MaterialShader;
        if (assetType == "AssetType::MaterialGraph") return AssetType::MaterialGraph;
        if (assetType == "AssetType::Volume") return AssetType::Volume;
        if (assetType == "AssetType::Vfx") return AssetType::Vfx;
        if (assetType == "AssetType::UIDocument") return AssetType::UIDocument;
        if (assetType == "AssetType::InputAction") return AssetType::InputAction;
        if (assetType == "AssetType::InputMappingContext") return AssetType::InputMappingContext;
        if (assetType == "AssetType::SpriteFrames") return AssetType::SpriteFrames;
        if (assetType == "AssetType::TileSet") return AssetType::TileSet;
        if (assetType == "AssetType::VoxelWorldGenerator") return AssetType::VoxelWorldGenerator;

        return AssetType::None;
    }
}
