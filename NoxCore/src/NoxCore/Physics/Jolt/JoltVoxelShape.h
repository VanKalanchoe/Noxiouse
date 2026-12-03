#pragma once
// A voxel world chunk's Jolt shape (VX4, docs/Voxel_Plan_2026-11.md): its collision triangles (Voxel::VoxelCollision) as a static mesh,
// each triangle carrying its voxel material as a Jolt physics material. A mesh shape holds at most 32 materials (MeshShape's 5 material
// bits), so a chunk with more is split into mesh shapes of 32 materials each under one static compound. Thread-safe: it reads only its
// arguments (JoltPhysics3DScene::SetVoxelColliders builds the chunks on worker threads; the offline tests call it directly).

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/PhysicsMaterial.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <string>

namespace Nox
{
    struct JoltVoxelChunkShape
    {
        JPH::RefConst<JPH::Shape> Shape; // null on failure
        std::string Error;
    };

    // `positions` world units relative to the body's position, scaled by `nativePerWorld`; `materials` one per triangle, `joltMaterialOf`
    // the Jolt material of each voxel material id (made beforehand on one thread: Jolt materials are shared and reference counted).
    JoltVoxelChunkShape CreateVoxelChunkShape(std::span<const glm::vec3> positions, std::span<const uint32_t> indices,
                                              std::span<const uint16_t> materials, std::span<const JPH::PhysicsMaterial* const> joltMaterialOf,
                                              float nativePerWorld);
}
