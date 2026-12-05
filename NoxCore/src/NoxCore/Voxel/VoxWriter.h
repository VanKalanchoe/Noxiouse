#pragma once
// MagicaVoxel .vox files written (VX9: a mesh voxelized at import -- Voxel/MeshVoxelizer -- saved as a .vox, which the .vox import and
// the Voxel World's stamp read as any other). Version 150: MAIN { SIZE, XYZI } per model, then RGBA -- no scene graph: the reader places
// a file without one as its first model at the origin, the importer and the stamp centre it. MagicaVoxel opens it too.

#include "VoxReader.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Nox::Voxel
{
    struct VoxelizedModel;
}

namespace Nox::Vox
{
    // The file's bytes for `models` (each at most 256 along a side) and `palette` (colour index -> 0xAABBGGRR; index 0 unused).
    // False with `error` set when a model is too large or empty.
    bool WriteVox(const std::vector<Model>& models, const std::array<uint32_t, 256>& palette, std::vector<uint8_t>& bytes, std::string& error);
    bool WriteVoxFile(const std::filesystem::path& path, const std::vector<Model>& models, const std::array<uint32_t, 256>& palette, std::string& error);

    // A voxelized mesh (Y up) as one .vox model (Z up: x stays, the mesh's z is -y, its y is z), cropped to its voxels, with its colours
    // quantized to a palette of at most 255. False when it is empty or larger than 256 along a side once cropped.
    bool ModelFromVoxelized(const Voxel::VoxelizedModel& voxelized, Model& model, std::array<uint32_t, 256>& palette, std::string& error);
}
