#pragma once
// A voxel world chunk's Jolt shape (VX4, docs/plans/Voxel_Plan_2026-11.md): its collision triangles (Voxel::VoxelCollision) as a static mesh,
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
    // `roles` (Voxel::VoxelWorld::LeafRole of each material id; may be empty): the leaves' triangles become mesh shapes of their own with
    // the user data VoxelLeafShape, so what goes through leaves passes them over whole (JoltContactEvents::ShouldCollide).
    // `quick`: made while somebody waits for it (a dig): the tree is built for a short build, queries take a little longer.
    constexpr uint64_t VoxelLeafShape = 0x7665614C'6C786F56ull;
    JoltVoxelChunkShape CreateVoxelChunkShape(std::span<const glm::vec3> positions, std::span<const uint32_t> indices,
                                              std::span<const uint16_t> materials, std::span<const JPH::PhysicsMaterial* const> joltMaterialOf,
                                              float nativePerWorld, bool quick = false, std::span<const uint8_t> roles = {});
}
