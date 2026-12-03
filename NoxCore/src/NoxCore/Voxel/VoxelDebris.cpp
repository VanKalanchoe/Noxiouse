#include "VoxelDebris.h"

#include "VoxelMaterialTable.h"
#include "VoxelWorld.h"

#include <algorithm>
#include <cmath>

namespace Nox::Voxel
{
    namespace
    {
        constexpr float GravityMeters = 9.81f;   // m/s^2
        constexpr float TerminalMeters = 20.0f;  // m/s: the fastest fall
        constexpr float RestSpeedMeters = 0.25f; // m/s: slower than this against the ground, a piece lies still

        glm::ivec3 VoxelAt(const glm::dvec3& position)
        {
            return glm::ivec3(glm::floor(position));
        }
    }

    float VoxelDebris::Random()
    {
        // xorshift64*: cosmetic, any machine may differ.
        m_Random ^= m_Random >> 12;
        m_Random ^= m_Random << 25;
        m_Random ^= m_Random >> 27;
        return static_cast<float>((m_Random * 0x2545F4914F6CDD1Dull) >> 40) / static_cast<float>(1ull << 24);
    }

    void VoxelDebris::Spawn(const std::vector<std::pair<glm::ivec3, MaterialId>>& removed, uint64_t removedTotal, const glm::dvec3& center,
                            const VoxelMaterialTable& materials, float voxelsPerMeter)
    {
        if (removed.empty() || m_Settings.MaxPieces == 0)
            return;
        // A piece for about every 4 removed voxels (a pinprick still throws a few), at most MaxPiecesPerEdit.
        const uint32_t count = static_cast<uint32_t>(std::clamp<uint64_t>(removedTotal / 4, 4, m_Settings.MaxPiecesPerEdit));
        const float speed = m_Settings.Speed * voxelsPerMeter;
        for (uint32_t i = 0; i < count; ++i)
        {
            const auto& [voxel, material] = removed[i % removed.size()];
            Piece piece;
            // Inside the voxel it was (air now: the hole), a little off its centre.
            piece.Position = glm::dvec3(voxel) + glm::dvec3(0.5 + (Random() - 0.5f) * 0.6f, 0.5 + (Random() - 0.5f) * 0.6f, 0.5 + (Random() - 0.5f) * 0.6f);
            piece.Previous = piece.Position;
            // Away from the brush's centre and up.
            glm::vec3 away = glm::vec3(piece.Position - center);
            away.y = std::max(away.y, 0.0f);
            const float length = glm::length(away);
            away = length > 1e-3f ? away / length : glm::vec3(0.0f, 1.0f, 0.0f);
            piece.Velocity = away * speed * (0.4f + 0.8f * Random()) + glm::vec3(0.0f, speed * (0.6f + 0.6f * Random()), 0.0f);
            const glm::vec4 base = materials.Get(material).BaseColor;
            const float shade = 0.85f + 0.3f * Random();
            piece.Color = glm::vec4(glm::vec3(base) * shade, 1.0f);
            piece.Size = 0.35f + 0.45f * Random();
            piece.Life = m_Settings.MinLife + (m_Settings.MaxLife - m_Settings.MinLife) * Random();
            m_Pieces.push_back(piece);
        }
        // Over the budget: the oldest go (they are first).
        if (m_Pieces.size() > m_Settings.MaxPieces)
            m_Pieces.erase(m_Pieces.begin(), m_Pieces.begin() + static_cast<std::ptrdiff_t>(m_Pieces.size() - m_Settings.MaxPieces));
    }

    void VoxelDebris::Update(float dt, const VoxelWorld& world, float voxelsPerMeter)
    {
        if (m_Pieces.empty() || dt <= 0.0f)
            return;
        dt = std::min(dt, 0.1f); // (a hitch does not throw pieces through the ground)
        const float gravity = GravityMeters * voxelsPerMeter;
        const float terminal = TerminalMeters * voxelsPerMeter;
        const float rest = RestSpeedMeters * voxelsPerMeter;
        auto solid = [&world](const glm::dvec3& position) { return world.GetVoxel(VoxelAt(position)) != Air; };

        for (Piece& piece : m_Pieces)
        {
            piece.Age += dt;
            piece.Previous = piece.Position;
            if (piece.Resting)
            {
                // Lying on a voxel: wakes up when it is dug away.
                if (solid(piece.Position - glm::dvec3(0.0, 0.5, 0.0)))
                    continue;
                piece.Resting = false;
            }
            piece.Velocity.y = std::max(piece.Velocity.y - gravity * dt, -terminal);
            // Sub-steps of at most half a voxel, each axis on its own: a face it would enter turns that axis back.
            const float fastest = std::max({ std::abs(piece.Velocity.x), std::abs(piece.Velocity.y), std::abs(piece.Velocity.z) }) * dt;
            const int steps = std::clamp(static_cast<int>(std::ceil(fastest / 0.5f)), 1, 32);
            const float h = dt / static_cast<float>(steps);
            for (int step = 0; step < steps && !piece.Resting; ++step)
                for (int axis = 0; axis < 3; ++axis)
                {
                    glm::dvec3 next = piece.Position;
                    next[axis] += static_cast<double>(piece.Velocity[axis] * h);
                    if (!solid(next))
                    {
                        piece.Position = next;
                        continue;
                    }
                    const bool landed = axis == 1 && piece.Velocity.y < 0.0f;
                    piece.Velocity[axis] = -piece.Velocity[axis] * m_Settings.Bounce;
                    if (landed)
                    {
                        piece.Velocity.x *= m_Settings.Friction;
                        piece.Velocity.z *= m_Settings.Friction;
                        if (glm::length(piece.Velocity) < rest)
                        {
                            piece.Velocity = glm::vec3(0.0f);
                            piece.Resting = true;
                            break;
                        }
                    }
                }
        }
        std::erase_if(m_Pieces, [](const Piece& piece) { return piece.Age >= piece.Life; });
    }

    float VoxelDebris::SizeOf(const Piece& piece) const
    {
        const float left = piece.Life - piece.Age;
        return piece.Size * std::clamp(left / std::max(m_Settings.FadeSeconds, 1e-3f), 0.0f, 1.0f);
    }

    float VoxelDebris::OpacityOf(const Piece& piece) const
    {
        const float left = piece.Life - piece.Age;
        return std::clamp(left / std::max(m_Settings.FadeSeconds, 1e-3f), 0.0f, 1.0f);
    }
}
