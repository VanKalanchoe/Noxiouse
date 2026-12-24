#pragma once
#include <string>
#include <utility>

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Renderer/DataTypes.h"

namespace Nox
{
    class StaticMesh : public Asset
    {
    public:
        StaticMesh() = default;
        ~StaticMesh();
        
        AssetType GetType() const override { return AssetType::StaticMesh; }
        
        // Mesh
        const std::vector<MeshHandle>& GetSubMeshes() const { return m_SubMeshes; }
        const MeshHandle& GetSubMesh(size_t index) const { return m_SubMeshes[index]; }
        size_t GetSubMeshCount() const { return m_SubMeshes.size(); }
        
        const std::string& GetSubmeshName(size_t index) const 
        { 
            static std::string empty = "";
            return index < m_SubmeshNames.size() ? m_SubmeshNames[index] : empty; 
        }
        
        // Material
        const std::vector<MaterialData>& GetMaterials() const { return m_Materials; }
        const MaterialData& GetMaterial(size_t index) const
        {
            static const MaterialData defaultMaterial;
            return index < m_Materials.size() ? m_Materials[index] : defaultMaterial;
        }
        const std::vector<AssetHandle>& GetMaterialAssets() const { return m_MaterialAssets; }
        // `imported`: the .nmat each submesh was imported with, when slots set on the asset (AssetMetadata::MaterialSlots) replaced
        // some (empty: the same as the material assets).
        void SetMaterialAssets(std::vector<AssetHandle> assets, std::vector<AssetHandle> imported = {})
        {
            m_MaterialAssets = std::move(assets);
            m_ImportedMaterialAssets = std::move(imported);
        }
        // The .nmat a submesh was imported with (what the slot goes back to), whatever the asset's slots say.
        const std::vector<AssetHandle>& GetImportedMaterialAssets() const
        {
            return m_ImportedMaterialAssets.empty() ? m_MaterialAssets : m_ImportedMaterialAssets;
        }
        // Material variants (KHR_materials_variants): per submesh its mappings (empty when the mesh has none), and the .nmat of each
        // mapping (same shape, linked by the asset manager like the materials).
        const std::vector<std::vector<MaterialVariantMapping>>& GetMaterialVariants() const { return m_MaterialVariants; }
        const std::vector<std::vector<AssetHandle>>& GetVariantMaterialAssets() const { return m_VariantMaterialAssets; }
        void SetVariantMaterialAssets(std::vector<std::vector<AssetHandle>> assets) { m_VariantMaterialAssets = std::move(assets); }

        // Assets cooked from the same glTF (0 / empty when it has none): what a model instance's nodes animate with.
        AssetHandle GetSkeletonAsset() const { return m_SkeletonAsset; }
        const std::vector<AssetHandle>& GetAnimationAssets() const { return m_AnimationAssets; }
        void SetImportedAssets(AssetHandle skeleton, std::vector<AssetHandle> animations)
        {
            m_SkeletonAsset = skeleton;
            m_AnimationAssets = std::move(animations);
        }
        
        // Lights
        const std::vector<LightNodeData>& GetLights() const { return m_Lights; }

        // Cameras
        const std::vector<CameraNodeData>& GetCameras() const { return m_Cameras; }

        // glTF scene hierarchy
        const std::vector<MeshNodeData>& GetNodes() const { return m_Nodes; }
        
        static AssetType GetStaticType() { return AssetType::StaticMesh; }
        virtual AssetType GetAssetType() const { return GetStaticType(); }

        // Frees the GPU geometry now (its ranges are returned once frames in flight are done with them) and leaves the mesh
        // empty: entities drawing it register again, with whatever replaced it (DynamicMeshes swapping in new geometry).
        void ReleaseGeometry();
        // A mesh made in memory, not loaded from a file (the asset windows' preview floor): one submesh (Renderer::UploadMesh's)
        // with its material. The mesh owns the geometry from here (freed with it).
        void SetGeometry(const MeshHandle& submesh, std::string name, MaterialData material)
        {
            ReleaseGeometry();
            m_SubMeshes = { submesh };
            m_SubmeshNames = { std::move(name) };
            m_Materials = { std::move(material) };
            m_MaterialAssets = { AssetHandle(0) };
        }

    private:
        friend class MeshImporter;
        friend class DynamicMeshes;
        friend class VoxelChunkMeshes;
        friend class VoxelFarLandMeshes;
        std::vector<MeshHandle> m_SubMeshes;
        std::vector<MaterialData> m_Materials;
        std::vector<AssetHandle> m_MaterialAssets;
        std::vector<AssetHandle> m_ImportedMaterialAssets;
        std::vector<std::vector<MaterialVariantMapping>> m_MaterialVariants;
        std::vector<std::vector<AssetHandle>> m_VariantMaterialAssets;
        AssetHandle m_SkeletonAsset = 0;
        std::vector<AssetHandle> m_AnimationAssets;
        std::vector<LightNodeData> m_Lights;
        std::vector<CameraNodeData> m_Cameras;
        std::vector<MeshNodeData> m_Nodes;
        std::vector<std::string> m_SubmeshNames;
    };
    
    class Mesh : public Asset
    {
    public:
        Mesh() = default;
        ~Mesh();
        
        AssetType GetType() const override { return AssetType::Mesh; }
        
        // Mesh
        const std::vector<MeshHandle>& GetSubMeshes() const { return m_SubMeshes; }
        const MeshHandle& GetSubMesh(size_t index) const { return m_SubMeshes[index]; }
        size_t GetSubMeshCount() const { return m_SubMeshes.size(); }
        
        const std::string& GetSubmeshName(size_t index) const 
        { 
            static std::string empty = "";
            return index < m_SubmeshNames.size() ? m_SubmeshNames[index] : empty; 
        }
        
        // Material
        const std::vector<MaterialData>& GetMaterials() const { return m_Materials; }
        const MaterialData& GetMaterial(size_t index) const
        {
            static const MaterialData defaultMaterial;
            return index < m_Materials.size() ? m_Materials[index] : defaultMaterial;
        }
        const std::vector<AssetHandle>& GetMaterialAssets() const { return m_MaterialAssets; }
        // `imported`: the .nmat each submesh was imported with, when slots set on the asset (AssetMetadata::MaterialSlots) replaced
        // some (empty: the same as the material assets).
        void SetMaterialAssets(std::vector<AssetHandle> assets, std::vector<AssetHandle> imported = {})
        {
            m_MaterialAssets = std::move(assets);
            m_ImportedMaterialAssets = std::move(imported);
        }
        // The .nmat a submesh was imported with (what the slot goes back to), whatever the asset's slots say.
        const std::vector<AssetHandle>& GetImportedMaterialAssets() const
        {
            return m_ImportedMaterialAssets.empty() ? m_MaterialAssets : m_ImportedMaterialAssets;
        }
        // Material variants (KHR_materials_variants): per submesh its mappings (empty when the mesh has none), and the .nmat of each
        // mapping (same shape, linked by the asset manager like the materials).
        const std::vector<std::vector<MaterialVariantMapping>>& GetMaterialVariants() const { return m_MaterialVariants; }
        const std::vector<std::vector<AssetHandle>>& GetVariantMaterialAssets() const { return m_VariantMaterialAssets; }
        void SetVariantMaterialAssets(std::vector<std::vector<AssetHandle>> assets) { m_VariantMaterialAssets = std::move(assets); }

        // Assets cooked from the same glTF (0 / empty when it has none): what a model instance's nodes animate with.
        AssetHandle GetSkeletonAsset() const { return m_SkeletonAsset; }
        const std::vector<AssetHandle>& GetAnimationAssets() const { return m_AnimationAssets; }
        void SetImportedAssets(AssetHandle skeleton, std::vector<AssetHandle> animations)
        {
            m_SkeletonAsset = skeleton;
            m_AnimationAssets = std::move(animations);
        }
        
        // Lights
        const std::vector<LightNodeData>& GetLights() const { return m_Lights; }

        // Cameras
        const std::vector<CameraNodeData>& GetCameras() const { return m_Cameras; }

        // glTF scene hierarchy
        const std::vector<MeshNodeData>& GetNodes() const { return m_Nodes; }
        
        static AssetType GetStaticType() { return AssetType::Mesh; }
        virtual AssetType GetAssetType() const { return GetStaticType(); }
        
    private:
        friend class MeshImporter;
        std::vector<MeshHandle> m_SubMeshes;
        std::vector<MaterialData> m_Materials;
        std::vector<AssetHandle> m_MaterialAssets;
        std::vector<AssetHandle> m_ImportedMaterialAssets;
        std::vector<std::vector<MaterialVariantMapping>> m_MaterialVariants;
        std::vector<std::vector<AssetHandle>> m_VariantMaterialAssets;
        AssetHandle m_SkeletonAsset = 0;
        std::vector<AssetHandle> m_AnimationAssets;
        std::vector<LightNodeData> m_Lights;
        std::vector<CameraNodeData> m_Cameras;
        std::vector<MeshNodeData> m_Nodes;
        std::vector<std::string> m_SubmeshNames;
    };

    // The morph targets of a loaded mesh asset (skeletal or static) over its submeshes, by name, each once, with its default weight.
    // Empty when it has none or is not loaded.
    std::vector<std::pair<std::string, float>> GetMeshMorphTargets(AssetHandle mesh);
}
