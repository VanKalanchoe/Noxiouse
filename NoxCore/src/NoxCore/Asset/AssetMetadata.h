#pragma once
#include <filesystem>
#include <vector>

#include "Asset.h"
#include <NoxAudio/AudioTypes.h>
#include "NoxCore/Renderer/Texture2D.h"
#include <glm/glm.hpp>
#include <string>

namespace Nox
{
    // How a PNG / JPG source is block-compressed when cooked (Unreal's texture Compression Settings). DDS and KTX2 keep the
    // compression they ship with.
    enum class TextureCompression : uint8_t
    {
        Default = 0, // BC7: color (sRGB) or packed data (linear), 4 channels
        Normalmap,   // BC5: the X and Y of a tangent-space normal map, each at a single channel's full precision; Z is rebuilt
                     // in the shaders (tangent_normal_from_map), as every engine stores normal maps
        Grayscale    // BC4: one channel (red), for masks and height maps
    };

    // Whether a texture is cooked as a virtual texture (§5.12.2, Unreal's Virtual Texture Streaming flag): its mips in tiles that
    // stream as the view samples them, instead of whole mips.
    enum class VirtualTextureMode : uint8_t
    {
        Auto = 0, // virtual from VirtualTextureAutoSize² texels up (Unreal's Auto Virtual Texturing Size)
        Off,
        On
    };
    inline constexpr uint32_t VirtualTextureAutoSize = 4096;

    // How a texture is filtered where it is drawn (Unreal's texture Filter): Linear blends the texels (photos, painted textures);
    // Nearest keeps each texel a sharp square (pixel art, block textures). Mips are kept either way (no shimmer far away). Not cooked
    // into the texels: changing it needs no reimport.
    enum class TextureFilter : uint8_t
    {
        Linear = 0,
        Nearest
    };

    struct TextureSpecification
    {
        bool flip = false;
        bool generateMips = true;
        nri::ImageFormat format = NRI_FORMAT_SRGBA8; // Default to sRGB
        TextureCompression compression = TextureCompression::Default;
        VirtualTextureMode virtualTexture = VirtualTextureMode::Auto;
        TextureFilter filter = TextureFilter::Linear;
        // Pixel art (Godot's Lossless import): cooked exactly as drawn -- uncompressed RGBA8, one level, never a virtual texture, whatever the
        // settings above say -- and read with hard pixels unless its filter says otherwise.
        bool pixelArt = false;

        bool CooksMips() const { return generateMips && !pixelArt; }
        // The filter a texture has when nothing else was chosen for it.
        TextureFilter DefaultFilter() const { return pixelArt ? TextureFilter::Nearest : TextureFilter::Linear; }
    };
    
    // Unreal Interchange: merge the imported meshes of a kind into fewer submeshes (one per material). glTF has no
    // visibility flag, so CombineVisible and CombineAll do the same for now.
    enum class MeshCombineMode : uint8_t
    {
        DoNotCombine = 0,
        CombineVisible,
        CombineAll
    };

    // Where a MagicaVoxel import (VoxImporter) puts the origin of each mesh and of the file's scene.
    enum class VoxelPivot : uint8_t
    {
        BottomCenter = 0, // the centre of the voxels' bounds, at their bottom: stands on the ground where it is placed
        Center,           // the centre of the voxels' bounds
        FileOrigin        // MagicaVoxel's own: each model at the centre of its box, the scene at the file's origin
    };

    // What a glTF import brings in (Unreal Interchange's Import Static Meshes / Skeletal Meshes / Animations).
    struct MeshImportSettings
    {
        bool ImportStaticMeshes = true;   // meshes not skinned by a glTF skin
        bool ImportSkeletalMeshes = true; // skinned meshes, plus the skeleton
        bool ImportAnimations = true;     // animation clips
        // Unreal's content type "Geometry Only": off, skinned meshes are imported as plain geometry (static meshes, no skeleton,
        // no skinning). ("Skin Weights Only" needs an existing mesh to apply them to; there is no such import.)
        bool ImportSkinWeights = true;
        MeshCombineMode StaticCombine = MeshCombineMode::DoNotCombine;   // static meshes: merged with their node transforms baked in
        MeshCombineMode SkeletalCombine = MeshCombineMode::DoNotCombine; // skinned meshes (same skeleton): merged in bind pose
        // One glTF mesh of the file as its own static mesh (Do Not Combine gives every mesh an asset); -1 = the whole file.
        // Unreal's Import Uniform Scale: glTF is defined in meters, but a model authored in centimeters (the Khronos Fox)
        // claims meters too and comes in 100x too big -- nothing in the file says so, you tell the importer. Applied as the
        // scale of the entity a drag-in creates (the model itself is untouched).
        float ImportScale = 1.0f;
        // Unreal's Import into Level: also place the file's scene (node hierarchy, lights, cameras) in the level. An action of
        // this import, not a property of the assets, so it is not saved with them.
        bool ImportIntoLevel = false;
        int32_t SourceMeshIndex = -1;
        // A .vox import (VoxImporter): ImportScale is the voxel size (world units per voxel); where the origin sits; whether the faces
        // of one palette entry in one plane merge into rectangles (off: a quad per voxel face).
        VoxelPivot VoxelOrigin = VoxelPivot::BottomCenter;
        bool VoxelMergeFaces = true;
        float VoxelEmissionScale = 1.0f; // multiplies the palette's emission (_emit x 2^(_flux + 1))
        // file's materials): the whole-file mesh path; empty = this asset's own path.
        std::filesystem::path MaterialBasePath;
    };

    // How a sound file is held while it plays (Audio/AudioTypes.h; Unity's Load Type).
    struct AudioImportSettings
    {
        NoxAudio::AudioLoadType LoadType = NoxAudio::AudioLoadType::Auto;
        // Material assets: what the surface does to sound (Steam Audio's acoustic scene; Audio/AudioTypes.h).
        NoxAudio::AcousticMaterial Acoustic = NoxAudio::AcousticMaterial::Auto;
        // Audio clips and audio graphs: priority and concurrency (Content Browser > Sound Settings).
        NoxAudio::AudioSoundSettings Sound;
    };

    // A named attach point on a skeleton (Unreal's skeleton sockets: "Right-click on a Bone in the Skeleton Tree and select Add
    // Socket"): a bone and an offset in its space. Saved with the skeleton asset's registry entry (kept through reimports, shipped
    // with the game); a Bone Socket component attaches to it by Name.
    struct SkeletonSocket
    {
        std::string Name;
        std::string Bone;                  // the skeleton node's name
        glm::vec3 Offset{ 0.0f };          // in the bone's space (world units)
        glm::vec3 RotationOffset{ 0.0f };  // radians
        glm::vec3 Scale{ 1.0f };
    };

    // Changes whenever a skeleton's sockets may have changed (EditorAssetManager::SetSkeletonSockets, a registry read): Bone Socket
    // components look their socket up again then, not every frame.
    uint32_t SkeletonSocketsVersion();
    void BumpSkeletonSocketsVersion();

    struct AssetMetadata
    {
        AssetType Type = AssetType::None;
        std::filesystem::path FilePath;
        std::filesystem::path SourceFilePath;
        TextureSpecification TextureSpec; // Import settings for Texture2D assets
        MeshImportSettings MeshSettings;  // Import settings for Mesh / StaticMesh assets
        AudioImportSettings AudioSettings; // Import settings for AudioClip assets
        // Material assets: the physical surface it is (a name from the project's Physical Surfaces: "Grass", "Wood" ...; empty =
        // Default), as Unreal's physical material's Surface Type -- footstep and impact sounds pick their sound by it.
        std::string PhysicalSurface;
        // Where the asset was before it was renamed or moved (EditorAssetManager::MoveAsset): still found by those paths, which
        // materials (their textures) and meshes (their materials, derived from the mesh's name) name it by.
        std::vector<std::filesystem::path> FormerPaths;
        // Mesh / StaticMesh assets: the material each submesh uses in place of its imported .nmat (Unreal's material slots, set on the
        // asset in its mesh editor), indexed by submesh; 0 or past the end: the imported one. An entity's Material component still
        // overrides it. Saved in the registry (kept through reimports).
        std::vector<AssetHandle> MaterialSlots;
        // Skeleton assets: its sockets (SkeletonSocket).
        std::vector<SkeletonSocket> Sockets;

        operator bool () const { return Type != AssetType::None; }
    };
}
