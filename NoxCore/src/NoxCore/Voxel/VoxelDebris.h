#pragma once
// Debris of voxel edits (docs/plans/Voxel_Plan_2026-11.md §2, VX5 part 4b): a dig throws small pieces out of the hole, each in the colour of a
// voxel it removed (BrushResult::RemovedSamples: where they were and what they were made of). They fly up and out, fall, bounce off the
// voxels (and come to rest on them), and fade. Cosmetic and local: every machine makes its own from the edits it applies (nothing is
// sent), a dedicated server none. Positions in world voxels (double), so the collision is a voxel lookup.

#include "VoxelTypes.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <utility>
#include <vector>

namespace Nox::Voxel
{
    class VoxelWorld;
    class VoxelMaterialTable;

    class VoxelDebris
    {
    public:
        struct Settings
        {
            uint32_t MaxPieces = 3000;      // alive at once (the oldest go first)
            uint32_t MaxPiecesPerEdit = 48;
            float MinLife = 1.4f, MaxLife = 2.6f; // seconds
            float FadeSeconds = 0.5f;       // shrinking and fading at the end of a life
            float Speed = 3.0f;             // m/s out of the hole (with some up)
            float Bounce = 0.3f;            // velocity kept against a voxel face
            float Friction = 0.55f;         // velocity kept along the ground per bounce
        };
        struct Piece
        {
            glm::dvec3 Position{ 0.0 };     // world voxels
            glm::dvec3 Previous{ 0.0 };     // last step's (motion vectors)
            glm::vec3 Velocity{ 0.0f };     // voxels a second
            glm::vec4 Color{ 1.0f };        // linear
            float Size = 0.5f;              // voxels (the quad's edge at full life)
            float Age = 0.0f, Life = 2.0f;
            bool Resting = false;
        };

        void SetSettings(const Settings& settings) { m_Settings = settings; }
        // Pieces from an edit's removed voxels (`center`: the brush's centre, world voxels -- they fly away from it). `removedTotal`: how
        // many voxels the edit removed (more pieces for a bigger hole, up to MaxPiecesPerEdit).
        void Spawn(const std::vector<std::pair<glm::ivec3, MaterialId>>& removed, uint64_t removedTotal, const glm::dvec3& center,
                   const VoxelMaterialTable& materials, float voxelsPerMeter);
        // One step: gravity, the voxels as obstacles, ageing (the dead go).
        void Update(float dt, const VoxelWorld& world, float voxelsPerMeter);
        void Clear() { m_Pieces.clear(); }

        const std::vector<Piece>& Pieces() const { return m_Pieces; }
        // A piece's size and opacity now (shrinks and fades over the last FadeSeconds).
        float SizeOf(const Piece& piece) const;
        float OpacityOf(const Piece& piece) const;

    private:
        float Random(); // [0, 1)
        Settings m_Settings;
        std::vector<Piece> m_Pieces;
        uint64_t m_Random = 0x2545F4914F6CDD1Dull;
    };
}
