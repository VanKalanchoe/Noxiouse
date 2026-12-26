#pragma once
// glTF to voxels at import (docs/plans/Voxel_Plan_2026-11.md VX9): a .gltf / .glb's static meshes, through their node transforms, voxelized
// (Voxel/MeshVoxelizer: solid inside, colours from the base colour textures and factors) and written as a MagicaVoxel .vox
// (Voxel/VoxWriter): a model of any size, in pieces of 256 voxels, its glass and lights as MagicaVoxel materials -- then the .vox is what the Content Browser imports (Import Voxel Model) and what a Voxel World stamps.

#include <filesystem>
#include <string>

#include <glm/glm.hpp>

namespace Nox
{
    struct GltfVoxelizeOptions
    {
        float VoxelSizeMeters = 0.1f; // the edge of one voxel, in the model's metres (after ImportScale)
        float ImportScale = 1.0f;     // glTF metres x this (a model authored in centimetres: 0.01)
        bool SolidInside = true;      // fill the enclosed volume; off: only the surface's voxels (for a whole scene: its walls enclose nothing)
    };

    struct GltfVoxelizeResult
    {
        glm::ivec3 Size{ 0 };          // the .vox model's size in voxels (width x height x depth, engine axes)
        uint64_t Voxels = 0;
        uint64_t SurfaceVoxels = 0, InsideVoxels = 0;
        uint32_t Pieces = 0;           // models in the .vox (1: at most 256 voxels a side)
        uint32_t Colors = 0;           // palette entries used
        uint32_t Triangles = 0;
        uint32_t TexturesRead = 0, TexturesMissing = 0;
    };

    // The model's size in metres (its imported scene's bounds) -- what the dialog shows to choose a voxel size. False when unreadable.
    bool GltfModelSize(const std::filesystem::path& gltf, glm::vec3& size);

    // Voxelizes `gltf` into `vox`. False with `error` set (unreadable, no triangles, more than 2000 voxels
    // along a side). Takes about half a minute for a street of 100 m at 10 cm: call it on another thread.
    bool VoxelizeGltfToVox(const std::filesystem::path& gltf, const std::filesystem::path& vox, const GltfVoxelizeOptions& options,
                           GltfVoxelizeResult& result, std::string& error);
}
