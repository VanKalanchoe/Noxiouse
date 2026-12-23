#pragma once

#include <string_view>

#include "NoxCore/Core/Ref.h"
#include "NoxCore/Core/UUID.h"

namespace Nox
{
    using AssetHandle = UUID;

    enum class AssetType : uint16_t
    {
        None = 0,
        Scene,
        Texture2D,
        MeshSource,
        Mesh,
        StaticMesh,
        Material,
        
        Skeleton,
        AnimationSequence,
        SkeletalMesh,

        AnimationGraph, // NodeGraph/NodeGraphAsset.h wrapping a NodeGraph whose Domain is "AnimationGraph" (.nanimgraph)

        Prefab, // Scene/Prefab.h: a saved recipe of entities (.nprefab), instanced in scenes by PrefabInstanceComponent

        Timeline, // Animation/Timeline.h: a sequencer timeline (.ntimeline), played by TimelinePlayerComponent

        Font, // Renderer/Font.h: a TrueType / OpenType font (.ttf, .otf), drawn by TextComponent

        AudioClip, // Audio/AudioClip.h: a sound file (.wav, .ogg, .flac, .mp3), played by AudioSourceComponent

        AudioGraph, // NodeGraph/NodeGraphAsset.h wrapping a NodeGraph whose Domain is "AudioGraph" (.naudiograph): a procedural sound

        AudioMixer, // Audio/AudioMixer.h: the project's buses, effects, sends and snapshots (.nmixer), run by AudioMixer

        AcousticData, // Audio/AcousticData.h: an Acoustic Probe Volume's baked reverb and pathing (.nacoustics), made by its Bake button

        MaterialShader, // Renderer/CustomLitShaders.h: a Custom Lit material's lighting functions (.slang), compiled into the renderer's
                        // Custom Lit passes; never loaded as an asset object (the renderer reads the file)

        MaterialGraph, // NodeGraph/NodeGraphAsset.h wrapping a NodeGraph whose Domain is "MaterialGraph" (.nmatgraph): a surface built from
                       // nodes (Renderer/MaterialGraph.h), used by materials (MaterialData::SurfaceGraph)

        Volume, // Asset/VolumeAsset.h: cooked sparse/FP16 heterogeneous volume or animated sequence (.nvdb, cooked from OpenVDB .vdb)

        Vfx, // Asset/VfxAsset.h: unified multi-layer GPU VFX system (.nvfx) combining particles, meshes, trails, beams, decals, distortion, volumes & lights

        UIDocument, // Asset/UIDocumentAsset.h: NoxUI declarative screen (.nui authoring XML + sidecars, auto-cooked to .nuib v2 binary bundle)

        InputAction, // Input/InputAssets.h: an input action (.ninputaction, YAML): Jump, Move, Look; its value type, triggers, modifiers
        InputMappingContext, // Input/InputAssets.h: an input mapping context (.ninputcontext, YAML): keys bound to actions (by handle)

        SpriteFrames, // Sprite2D/SpriteFramesAsset.h: named frame animations of sprite sheets (.nspriteframes, YAML)
        TileSet,      // Tilemap/TileSetAsset.h: tiles with collision, animation, terrains (.ntileset, YAML), placed by TilemapComponent

        VoxelWorldGenerator // Voxel/VoxelWorldGenAsset.h: a voxel world's biomes, colours, models and ores (.nvoxgen, YAML), used by a
                            // Voxel World component
    };

    // Where an asset is on its way into memory (§5.11.2). A request starts the load once; the asset is usable when Ready.
    enum class AssetState : uint8_t
    {
        Unloaded,
        Loading, // reading, decoding and uploading in the background
        Ready,
        Failed
    };

    std::string_view AssetTypeToString(AssetType type);
    AssetType AssetTypeFromString(std::string_view assetType);

    class Asset : public RefCounted
    {
    public:
        AssetHandle Handle; // generate handle

        virtual AssetType GetType() const = 0;
    };
}
