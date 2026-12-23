#pragma once
// The World Generator asset (.nvoxgen): VoxelWorldGen.h's data as an asset of the project, named by a Voxel World component's Generator.

#include "NoxCore/Asset/Asset.h"
#include "NoxCore/Asset/AssetMetadata.h"
#include "VoxelWorldGen.h"

#include <filesystem>
#include <memory>

namespace Nox
{
    class VoxelWorldGenAsset : public Asset
    {
    public:
        // Replaced whole by an edit, never changed in place: the worlds being built from it keep theirs.
        std::shared_ptr<const Voxel::VoxelWorldGen> Data = std::make_shared<Voxel::VoxelWorldGen>();

        static AssetType GetStaticType() { return AssetType::VoxelWorldGenerator; }
        AssetType GetType() const override { return GetStaticType(); }

        static Ref<VoxelWorldGenAsset> Import(AssetHandle handle, const AssetMetadata& metadata);
        // Written beside the file first: a failed save leaves the old one.
        static bool Save(const std::filesystem::path& path, const Voxel::VoxelWorldGen& data);
    };
}
