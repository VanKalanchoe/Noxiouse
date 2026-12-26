#pragma once
// Falling pieces (docs/plans/Voxel_Plan_2026-11.md VX8): after a dig, the solid voxels around it that are no longer connected to the ground --
// a pillar cut at its foot, an overhang dug free -- found by a flood through face neighbours. Leaves (VoxelMaterial::Leaves) hold nothing
// up: only what is no leaf proves a group attached. A tree the generator planted falls as its whole model, and one it had grown into keeps
// all of its own (VoxelPlant); any other leaf goes with the nearest thing that is none (leaves hold together across edges and corners
// too). A group is attached (stays) when it grows
// past MaxVoxels, reaches farther than MaxReach from the dig, touches a chunk that is not loaded or the world's bottom; otherwise it is a
// loose piece. Only the world's voxels decide (no physics, no randomness): every machine that applies the same brush to the same world
// finds the same pieces, so multiplayer stays in step. The scene world takes the pieces out (VoxelSceneWorld::Apply) and the scene drops
// them as physics bodies.

#include "VoxelBiomeTerrain.h"
#include "VoxelBrush.h"
#include "VoxelWorld.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Nox::Voxel
{
    struct LoosePiece
    {
        std::vector<glm::ivec3> Voxels;      // world voxels, in the order found (deterministic)
        std::vector<MaterialId> Materials;   // each voxel's material
        glm::ivec3 Min{ 0 }, Max{ 0 };       // bounds (inclusive)
        // Voxels of it that are not air in the world without it: a standing plant's, whose crown it had grown into (both are whole then).
        std::vector<std::pair<glm::ivec3, MaterialId>> Left;
    };

    struct LoosePieceLimits
    {
        uint32_t MaxVoxels = 20000; // a larger group counts as attached (cave ceilings, the terrain itself)
        int32_t MaxReach = 64;      // voxels beyond the dig's box a group may reach before it counts as attached
        // The plants in a box (x, z; world voxels, both corners included); none given: the world's generator knows them.
        std::function<std::vector<VoxelPlant>(glm::ivec2 low, glm::ivec2 high)> Plants;
    };

    // Takes a piece out of the world: `set(voxel, material)` for each voxel (air, or what is left there).
    template<typename Set>
    void TakeOut(const LoosePiece& piece, Set&& set)
    {
        for (const glm::ivec3& voxel : piece.Voxels)
            set(voxel, Air);
        for (const auto& [voxel, material] : piece.Left)
            set(voxel, material);
    }

    // The loose pieces next to an edit that changed [editMin, editMax] (the solid voxels within a voxel of that box seed the floods).
    std::vector<LoosePiece> FindLoosePieces(const VoxelWorld& world, const glm::ivec3& editMin, const glm::ivec3& editMax,
                                            const LoosePieceLimits& limits = {});

    // A piece's voxels merged into boxes (greedy: runs along x, grown along z, then y) -- its exact shape for a compound collider.
    struct VoxelBox
    {
        glm::ivec3 Min{ 0 }, Max{ 0 }; // inclusive world voxels
    };
    std::vector<VoxelBox> MergeIntoBoxes(const std::vector<glm::ivec3>& voxels);
    // Leaves as a collider: lumps of `cell` voxels a side that are at least half leaves, whole ones merged, the others as large as the leaves
    // in them (exact boxes have thousands of a crown's single leaves, and each is tested every step). Few leaves: exact.
    std::vector<VoxelBox> LeafLumps(const std::vector<glm::ivec3>& leaves, int32_t cell);

    // ---- A fallen piece's own voxels (VX8 part 2): a small world in the piece's local voxel coordinates (from 0), which moves with its
    // body. The scene maps it to the world with the body's transform: local voxel point p (voxel units) -> world voxel point M p.

    // A piece world holding `voxels` (local, >= 0) with their materials.
    std::shared_ptr<VoxelWorld> MakePieceWorld(const std::vector<glm::ivec3>& voxels, const std::vector<MaterialId>& materials,
                                               const VoxelWorldSettings& settings);
    // Every solid voxel of a piece world (local) and its material, in a fixed order.
    void PieceVoxels(const VoxelWorld& piece, std::vector<glm::ivec3>& voxels, std::vector<MaterialId>* materials = nullptr);

    struct PieceDigResult
    {
        uint64_t Removed = 0;
        std::vector<std::pair<MaterialId, uint32_t>> RemovedByMaterial;           // sorted by material
        std::vector<std::pair<glm::ivec3, MaterialId>> Samples;                   // world voxels (the centres' floors), at most 96
    };
    // A world brush on a piece: every solid local voxel whose centre, mapped by `localToWorld` (local voxel units -> world voxel units),
    // the brush holds (VoxelBrush::ContainsPoint) becomes air.
    PieceDigResult DigPiece(VoxelWorld& piece, const VoxelBrush& brush, const glm::dmat4& localToWorld);
    // The piece's solid voxels in groups that touch by a face (leaves, VoxelWorld::SetLeaves: by an edge or a corner too), the largest
    // first (ties: the first voxel in order).
    std::vector<std::vector<glm::ivec3>> ConnectedGroups(const VoxelWorld& piece);

    // A ray on a piece: origin, direction and distances in world voxel units; `localToWorld` as DigPiece's, a rotation and a move only
    // (a piece is not scaled). The hit: the distance along the ray, the face's normal and the voxel's centre in the world, the local voxel.
    struct PieceRayHit
    {
        bool Found = false;
        double Distance = 0.0;
        glm::dvec3 Normal{ 0.0 };
        glm::dvec3 VoxelCenter{ 0.0 };
        glm::ivec3 Voxel{ 0 };
        MaterialId Material = 0;
    };
    // A piece settling back into the world (2026-12-10): the world voxels it covers as it lies -- each world voxel in its turned bounds
    // whose centre falls inside one of its solid voxels (point sampling: a turned piece fills its outline without holes; one lying on the
    // grid maps voxel for voxel). `localToWorld` as DigPiece's. Sorted by voxel (y, z, x), each once.
    std::vector<std::pair<glm::ivec3, MaterialId>> PieceToWorldVoxels(const VoxelWorld& piece, const glm::dmat4& localToWorld);

    // Multiplayer pieces (server-authoritative, 2026-12-10). PieceKey: a loose piece's identity from its voxels and materials (every
    // machine finds the same pieces, so the same keys): a client's own copy of a piece is matched to the server's by it.
    uint64_t PieceKey(const LoosePiece& piece);
    // A piece's contents as bytes (its grid's chunks, zstd-compressed, with its key and Center) -- what the server replicates; Decode
    // makes the grid again (false with `error` on anything malformed).
    std::vector<uint8_t> EncodePiece(const VoxelWorld& piece, uint64_t key, const glm::dvec3& center);
    bool DecodePiece(std::span<const uint8_t> data, const VoxelWorldSettings& settings, std::shared_ptr<VoxelWorld>& piece, uint64_t& key,
                     glm::dvec3& center, std::string& error);

    PieceRayHit RaycastPiece(const VoxelWorld& piece, const glm::dmat4& localToWorld, const glm::dvec3& origin, const glm::dvec3& direction,
                             double maxDistance);
}
