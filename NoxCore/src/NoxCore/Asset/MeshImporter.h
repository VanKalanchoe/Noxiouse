#pragma once
#include <atomic>
#include <optional>

#include "Asset.h"
#include "AssetMetadata.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Animation/Skeleton.h"
#include "NoxCore/Animation/AnimationSequence.h"

namespace Nox
{
    // A cooked mesh as a background load reads it.
    struct CookedMesh
    {
        std::vector<MeshData> Submeshes;
        std::vector<MaterialData> Materials;
        std::vector<LightNodeData> Lights;
        std::vector<MeshNodeData> Nodes;
        std::vector<CameraNodeData> Cameras;
    };

    // A submesh whose clusters are not built yet: its triangles, and whether a glTF skin deforms it.
    struct PendingGeometry
    {
        std::vector<uint32_t> Indices;
        bool Skinned = false;
    };

    struct ParsedModel; // (MeshImporter.cpp)

    class MeshImporter
    {
    public:
        // Any thread. The asset's cooked mesh (.nmesh, or .nsmesh for a StaticMesh) when it is current; empty when it
        // has to be cooked first (that loads synchronously). streamPages: geometry that streams (§5.7.2) comes with its
        // root pages only, the rest is read from the cooked file as it is wanted.
        static std::optional<CookedMesh> ReadCookedMesh(const std::filesystem::path& assetDirectory, const AssetMetadata& metadata,
                                                        bool streamPages = false);
        // Main thread. The Mesh / StaticMesh asset around cooked data (its CPU data moves in), without geometry: each
        // submesh is set once its upload is published.
        static Ref<Asset> CreateMeshAsset(AssetType type, CookedMesh& cooked);
        static void SetSubMesh(Asset& mesh, size_t index, const MeshHandle& handle);
        // What a glTF contains, read before importing so the content decides the asset types (Unreal: skinned meshes
        // become skeletal meshes, everything else static meshes). Reads the whole file; call once per import.
        struct GltfContent
        {
            bool HasSkinnedMeshes = false;   // a node with a mesh and a skin
            bool HasStaticMeshes = false;    // a node with a mesh and no skin (or a mesh no node uses)
            uint32_t SkinnedMeshCount = 0;   // distinct glTF meshes skinned by a skin
            uint32_t StaticMeshCount = 0;    // distinct glTF meshes without one
            // The size of what the default scene draws, in the file's own units (glTF says meters, a model from a cm-based tool
            // is 100x that): the meshes' POSITION accessor bounds through the node transforms. The import dialog shows it.
            bool HasBounds = false;
            glm::vec3 BoundsMin{ 0.0f };
            glm::vec3 BoundsMax{ 0.0f };
        };
        static GltfContent InspectGltf(const std::filesystem::path& sourcePath);

        // Any thread. Cooks the asset's glTF source into its .nmesh / .nsmesh (with .hash), the skeleton and clips, and
        // one .nmat per material that does not exist yet; false when the source cannot be read.
        static bool CookMesh(const std::filesystem::path& assetDirectory, const AssetMetadata& metadata);
        // The same for several assets of one source file, in turn, which of them succeeded; the per-mesh assets of Do Not Combine share one
        // reading of the file.
        static std::vector<bool> CookMeshes(const std::filesystem::path& assetDirectory, const std::vector<const AssetMetadata*>& assets);
        // Any thread. Whether the asset's cooked mesh is there, in this version's layout, and made from its source as it is now (the .bin
        // beside a .gltf too).
        static bool IsCookCurrent(const std::filesystem::path& assetDirectory, const AssetMetadata& metadata);
        // Do Not Combine (Unreal): every static glTF mesh of the file cooked as an asset of its own (.nsmesh) in `directory`
        // (relative to the asset directory), sharing the materials named after `materialBase`. Any thread; one glTF parse for all.
        struct SplitMesh
        {
            std::string Name;
            std::filesystem::path FilePath; // relative to the asset directory
            int32_t MeshIndex = -1;
        };
        // `skinned`: split the skinned meshes (each becomes a .nmesh, with the skeleton and clips written once next to them)
        // instead of the static ones.
        // What Import Into Level needs of the file: its nodes (hierarchy, transforms, which glTF mesh each holds), lights, cameras.
        struct SplitLevel
        {
            std::vector<MeshNodeData> Nodes;
            std::vector<LightNodeData> Lights;
            std::vector<CameraNodeData> Cameras;
            // The file's node animation clips, cooked next to the meshes: where they are (relative to the asset directory)
            // and which nodes each one animates, so the level can attach them without loading them first.
            struct Clip
            {
                std::filesystem::path FilePath;
                std::vector<int32_t> Nodes;
            };
            std::vector<Clip> Clips;
        };

        // `total` / `done` (optional) report progress in meshes: total is set once the file is parsed.
        static std::vector<SplitMesh> CookSplitMeshes(const std::filesystem::path& assetDirectory, const AssetMetadata& materialBase,
                                                      const std::filesystem::path& directory, bool skinned, std::atomic<uint32_t>* total = nullptr,
                                                      std::atomic<uint32_t>* done = nullptr, SplitLevel* level = nullptr);
        // Where a model's material asset lives (relative to the asset directory), from the model's cooked file path.
        static std::filesystem::path MaterialAssetPath(const std::filesystem::path& meshFilePath, const MaterialData& material, size_t index);

        // AssetMetadata filepath is relative to project asset directory
        static Ref<Mesh> ImportMesh(AssetHandle handle, const AssetMetadata& metadata);
        
        static Ref<StaticMesh> ImportStaticMesh(AssetHandle handle, const AssetMetadata& metadata);

        // Any thread. The clusters of geometry made at run time (DynamicMeshes): one level, no LOD chain (cheap to rebuild).
        // With `generateTangents` the tangents come from the UVs (MikkTSpace, may split vertices along UV seams); data.Vertices
        // must hold the vertices `indices` refer to. With `fastClusters` the clusters are cut along the vertex-cache-optimised triangle
        // order (meshopt_buildMeshletsScan, ~30x faster than the spatial build; nearly the same count on voxel parts -- they are rebuilt
        // while an endless world streams, VoxelChunkMeshes) instead of grown by proximity.
        static void BuildRuntimeGeometry(MeshData& data, std::vector<uint32_t> indices, bool generateTangents, bool fastClusters = false);
        // Any thread. The clusters an import cooks (the cluster LOD DAG, §5.7), for geometry made by a tool and written cooked
        // (MeshSerializer::SerializeStaticMesh) -- an asset without a source file (an empty SourceFilePath) is its own cook.
        static void BuildCookedGeometry(MeshData& data, std::vector<uint32_t> indices, bool generateTangents);
        
    private:
        static bool CookParsed(const std::filesystem::path& assetDirectory, const AssetMetadata& metadata, ParsedModel& model);
        // Main thread: uploads every submesh now (synchronous loads).
        static Ref<Asset> uploadMeshAsset(AssetType type, CookedMesh& cooked);
        // With outPending the meshlets/clusters are NOT built: each submesh keeps its index buffer there (parallel to the
        // result), so the cook can merge submeshes before building them.
        static std::vector<MeshData> ParseGltfToMeshData(const std::filesystem::path& path, std::vector<MaterialData>& outMaterials, Skeleton& outSkeleton, std::vector<Ref<AnimationSequence>>& outAnimations, std::vector<LightNodeData>& outLights, std::vector<MeshNodeData>& outNodes, std::vector<CameraNodeData>& outCameras, std::vector<PendingGeometry>* outPending = nullptr);
    };
}
