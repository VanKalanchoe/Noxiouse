#pragma once
// MagicaVoxel .vox files written (VX9: a mesh voxelized at import -- Voxel/MeshVoxelizer -- saved as a .vox, which the .vox import and
// the Voxel World's stamp read as any other). Version 150: MAIN { SIZE, XYZI } per model, then RGBA. MagicaVoxel opens it too.
// WriteVox: models alone, no scene graph (the reader places such a file's first model at the origin). WriteVoxScene: a scene -- several
// models placed by transform nodes, and the materials (glass, lights).

#include "VoxReader.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Nox::Voxel
{
    struct VoxelizedScene;
}

namespace Nox::Vox
{
    // The file's bytes for `models` (each at most 256 along a side) and `palette` (colour index -> 0xAABBGGRR; index 0 unused).
    // False with `error` set when a model is too large or empty.
    bool WriteVox(const std::vector<Model>& models, const std::array<uint32_t, 256>& palette, std::vector<uint8_t>& bytes, std::string& error);
    bool WriteVoxFile(const std::filesystem::path& path, const std::vector<Model>& models, const std::array<uint32_t, 256>& palette, std::string& error);

    // `scene`'s models, instances (each under one group, in MagicaVoxel's coordinates), palette and materials.
    bool WriteVoxScene(const Scene& scene, std::vector<uint8_t>& bytes, std::string& error);
    bool WriteVoxSceneFile(const std::filesystem::path& path, const Scene& scene, std::string& error);

    // A voxelized mesh or scene (Y up) as a .vox scene (Z up: x stays, the mesh's z is -y, its y is z), standing on the ground around
    // MagicaVoxel's origin: a model per piece.
    Scene SceneFromVoxelized(const Voxel::VoxelizedScene& voxelized);
}
