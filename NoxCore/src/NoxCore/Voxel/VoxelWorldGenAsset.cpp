#include "VoxelWorldGenAsset.h"

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Project/Project.h"

#include <fstream>

namespace Nox
{
    Ref<VoxelWorldGenAsset> VoxelWorldGenAsset::Import(AssetHandle handle, const AssetMetadata& metadata)
    {
        std::string text, error;
        if (!VFS::ReadText(Project::GetActiveAssetDirectory() / metadata.FilePath, text))
        {
            NOX_CORE_ERROR("World generator {} could not be read", metadata.FilePath.generic_string());
            return {};
        }
        Voxel::VoxelWorldGen data;
        if (!Voxel::VoxelWorldGen::Deserialize(text, data, error))
        {
            NOX_CORE_ERROR("World generator {}: {}", metadata.FilePath.generic_string(), error);
            return {};
        }
        Ref<VoxelWorldGenAsset> asset = CreateRef<VoxelWorldGenAsset>();
        asset->Data = std::make_shared<const Voxel::VoxelWorldGen>(std::move(data));
        asset->Handle = handle;
        return asset;
    }

    bool VoxelWorldGenAsset::Save(const std::filesystem::path& path, const Voxel::VoxelWorldGen& data)
    {
        std::filesystem::path temporary = path;
        temporary += ".tmp";
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            if (!out)
                return false;
            out << data.Serialize();
            out.flush();
            if (!out)
                return false;
        }
        std::error_code error;
        std::filesystem::rename(temporary, path, error); // replaces the old one
        if (error)
        {
            NOX_CORE_ERROR("World generator {} could not be saved: {}", path.generic_string(), error.message());
            std::filesystem::remove(temporary, error);
            return false;
        }
        return true;
    }
}
