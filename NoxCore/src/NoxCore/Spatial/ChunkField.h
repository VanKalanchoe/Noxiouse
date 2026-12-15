#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <unordered_map>

#include <glm/glm.hpp>

namespace Nox
{
    // Sparse chunked 2D scalar field (32x32 float cells per chunk) for heat, pollution,
    // fog-of-war, resource density, biome weights, and AI influence maps (GS5).
    class ChunkField2D
    {
    public:
        static constexpr int32_t kChunkSize = 32;
        static constexpr size_t kChunkCells = static_cast<size_t>(kChunkSize * kChunkSize);

        explicit ChunkField2D(double cellSize = 100.0, float defaultValue = 0.0f)
            : m_CellSize(cellSize > 1e-6 ? cellSize : 100.0), m_DefaultValue(defaultValue) {}

        double GetCellSize() const { return m_CellSize; }
        float GetDefaultValue() const { return m_DefaultValue; }
        size_t GetChunkCount() const { return m_Chunks.size(); }

        void SetCell(int32_t cx, int32_t cy, float value);
        void AddCell(int32_t cx, int32_t cy, float delta);
        float GetCell(int32_t cx, int32_t cy) const;

        // Bilinear sample at world coordinates (x, y) — e.g. world (X, Z) for top-down maps.
        float Sample(double wx, double wy) const;

        // Stamps a smooth radial brush at world coordinates (wx, wy) with world-unit radius.
        void StampCircle(double wx, double wy, double radius, float amount, float minClamp = 0.0f, float maxClamp = 1e9f);

        // Runs one explicit 4-neighbor diffusion + exponential decay step across allocated chunks.
        void StepDiffusionDecay(float diffusionRate, float decayRate, float dt, float pruneEpsilon = 1e-4f);

        // Seeds a world-space cell rectangle using a user-supplied generator (e.g. FastNoise2).
        void SeedRegion(int32_t minX, int32_t minY, int32_t maxX, int32_t maxY,
                        const std::function<float(double wx, double wy)>& generator);

        void Clear() { m_Chunks.clear(); }

    private:
        struct ChunkKey
        {
            int32_t X = 0, Y = 0;
            bool operator==(const ChunkKey&) const = default;
        };
        struct ChunkKeyHash
        {
            size_t operator()(const ChunkKey& k) const noexcept
            {
                return (static_cast<size_t>(k.X) * 73856093u) ^ (static_cast<size_t>(k.Y) * 19349663u);
            }
        };

        struct Chunk
        {
            std::array<float, kChunkCells> Values;
        };

        static void Split(int32_t cx, int32_t cy, ChunkKey& outKey, size_t& outIdx);

        double m_CellSize = 100.0;
        float m_DefaultValue = 0.0f;
        std::unordered_map<ChunkKey, Chunk, ChunkKeyHash> m_Chunks;
    };

    // Sparse chunked 3D scalar field (16x16x16 float cells per chunk) (GS5).
    class ChunkField3D
    {
    public:
        static constexpr int32_t kChunkSize = 16;
        static constexpr size_t kChunkCells = static_cast<size_t>(kChunkSize * kChunkSize * kChunkSize);

        explicit ChunkField3D(double cellSize = 100.0, float defaultValue = 0.0f)
            : m_CellSize(cellSize > 1e-6 ? cellSize : 100.0), m_DefaultValue(defaultValue) {}

        double GetCellSize() const { return m_CellSize; }
        size_t GetChunkCount() const { return m_Chunks.size(); }

        void SetCell(int32_t cx, int32_t cy, int32_t cz, float value);
        float GetCell(int32_t cx, int32_t cy, int32_t cz) const;
        float Sample(const glm::dvec3& worldPos) const;
        void StampSphere(const glm::dvec3& worldCenter, double radius, float amount, float minClamp = 0.0f, float maxClamp = 1e9f);
        void Clear() { m_Chunks.clear(); }

    private:
        struct ChunkKey
        {
            int32_t X = 0, Y = 0, Z = 0;
            bool operator==(const ChunkKey&) const = default;
        };
        struct ChunkKeyHash
        {
            size_t operator()(const ChunkKey& k) const noexcept
            {
                return (static_cast<size_t>(k.X) * 73856093u) ^
                       (static_cast<size_t>(k.Y) * 19349663u) ^
                       (static_cast<size_t>(k.Z) * 83492791u);
            }
        };

        struct Chunk
        {
            std::array<float, kChunkCells> Values;
        };

        static void Split(int32_t cx, int32_t cy, int32_t cz, ChunkKey& outKey, size_t& outIdx);

        double m_CellSize = 100.0;
        float m_DefaultValue = 0.0f;
        std::unordered_map<ChunkKey, Chunk, ChunkKeyHash> m_Chunks;
    };
}
