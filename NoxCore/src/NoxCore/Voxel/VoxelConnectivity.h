#pragma once
// Falling pieces (docs/Voxel_Plan_2026-11.md VX8): after a dig, the solid voxels around it that are no longer connected to the ground --
// a pillar cut at its foot, an overhang dug free -- found by a flood through face neighbours. A group is attached (stays) when it grows
// past MaxVoxels, reaches farther than MaxReach from the dig, touches a chunk that is not loaded or the world's bottom; otherwise it is a
// loose piece. Only the world's voxels decide (no physics, no randomness): every machine that applies the same brush to the same world
// finds the same pieces, so multiplayer stays in step. The scene world takes the pieces out (VoxelSceneWorld::Apply) and the scene drops
// them as physics bodies.

#include "VoxelWorld.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace Nox::Voxel
{
    struct LoosePiece
    {
        std::vector<glm::ivec3> Voxels;      // world voxels, in the order found (deterministic)
        std::vector<MaterialId> Materials;   // each voxel's material
        glm::ivec3 Min{ 0 }, Max{ 0 };       // bounds (inclusive)
    };

    struct LoosePieceLimits
    {
        uint32_t MaxVoxels = 20000; // a larger group counts as attached (cave ceilings, the terrain itself)
        int32_t MaxReach = 64;      // voxels beyond the dig's box a group may reach before it counts as attached
    };

    // The loose pieces next to an edit that changed [editMin, editMax] (the solid voxels within a voxel of that box seed the floods).
    std::vector<LoosePiece> FindLoosePieces(const VoxelWorld& world, const glm::ivec3& editMin, const glm::ivec3& editMax,
                                            const LoosePieceLimits& limits = {});

    // A piece's voxels merged into boxes (greedy: runs along x, grown along z, then y) -- its exact shape for a compound collider.
    struct VoxelBox
    {
        glm::ivec3 Min{ 0 }, Max{ 0 }; // inclusive world voxels
    };
    std::vector<VoxelBox> MergeIntoBoxes(const std::vector<glm::ivec3>& voxels);
}
