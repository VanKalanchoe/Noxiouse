#pragma once
// The voxel world in the ray tracing scene (docs/plans/Voxel_Plan_2026-11.md, VX11): a chunk is one acceleration structure of boxes, one per
// surface brick of the level it is traced at, and a ray that enters a box walks the brick's voxels in the shader (VoxelRays.slang) -- no
// triangles. This is the part without the GPU: a chunk's boxes from the packed world, and a CPU copy of the shader's walk that the offline
// tests compare with the world walk. The renderer builds the structures (Renderer/VoxelRayScene.h).

#include "VoxelGpuData.h"

#include <span>

namespace Nox::Voxel::Gpu
{
    // A box in its chunk's own space: voxel units, 0..64 -- the build input of the acceleration structure (six floats, min then max).
    struct RayBox
    {
        glm::vec3 Min{ 0.0f };
        glm::vec3 Max{ 0.0f };
    };
    static_assert(sizeof(RayBox) == 24);

    // Appends the boxes of chunk slot `slot`'s surface bricks of level `lod` (`surfaceBricks`: the slot's surface bricks of every level),
    // each as tight as the brick's solid cells and a thousandth of a voxel wider (a ray along a face must not miss it), and per box its
    // surface entry (SurfaceEntry(slot, brick)), which tells the shader what to walk. Returns how many.
    uint32_t AppendRayBoxes(const PackedWorld& world, uint32_t slot, uint32_t lod, std::span<const uint16_t> surfaceBricks, std::vector<RayBox>& boxes,
                            std::vector<uint32_t>& entries);

    // What a ray finds in one box's brick (VoxelRays.slang voxel_ray_candidate, the same steps): origin and direction in the chunk's own
    // space. The voxel the ray starts in is not hit. `sides`: a ray inside the ground finds where it comes out (Back: that voxel's face from
    // behind). T: the face's (without VoxelRayDepth).
    struct RayBoxHit
    {
        bool Found = false;
        bool Back = false;
        glm::ivec3 Voxel{ 0 }; // the solid cell's low corner, in the chunk's voxels
        int32_t Face = -1;     // its outward normal: 0..5 = +X, -X, +Y, -Y, +Z, -Z
        float T = 0.0f;
    };
    RayBoxHit TraceRayBox(const PackedWorld& world, uint32_t surfaceEntry, const glm::vec3& origin, const glm::vec3& direction, float minT, float maxT,
                          bool sides);
    // Whether the ray meets the box between minT and maxT (what the hardware tests before the shader runs).
    bool RayMeetsBox(const RayBox& box, const glm::vec3& origin, const glm::vec3& direction, float minT, float maxT);
}
