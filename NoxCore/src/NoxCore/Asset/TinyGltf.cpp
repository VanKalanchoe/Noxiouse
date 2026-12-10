// tinygltf v3's implementation in a translation unit of its own (2026-12-10). It used to be compiled inside MeshImporter.cpp, so anything
// that only reads glTF (Asset/GltfFiles, Asset/GltfVoxelizer, NoxToolsTest) pulled in the whole mesh importer -- and through it the
// renderer and Application.obj, whose SDL_main gave NoxToolsTest a second main().
#define TINYGLTF3_IMPLEMENTATION
#define TINYGLTF3_ENABLE_FS
#include <cstring>

#include "tiny_gltf_v3.h"
