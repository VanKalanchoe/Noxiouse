#include "ChunkField.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace Nox
{
    namespace
    {
        int32_t FloorDiv(int32_t a, int32_t b)
        {
            const int32_t q = a / b;
            const int32_t r = a % b;
            return (r != 0 && ((r < 0) != (b < 0))) ? (q - 1) : q;
        }

        int32_t FloorMod(int32_t a, int32_t b)
        {
            const int32_t r = a % b;
            return r < 0 ? (r + b) : r;
        }
    }

    void ChunkField2D::Split(int32_t cx, int32_t cy, ChunkKey& outKey, size_t& outIdx)
    {
        outKey.X = FloorDiv(cx, kChunkSize);
        outKey.Y = FloorDiv(cy, kChunkSize);
        const int32_t lx = FloorMod(cx, kChunkSize);
        const int32_t ly = FloorMod(cy, kChunkSize);
        outIdx = static_cast<size_t>(lx + ly * kChunkSize);
    }

    void ChunkField2D::SetCell(int32_t cx, int32_t cy, float value)
    {
        ChunkKey key;
        size_t idx = 0;
        Split(cx, cy, key, idx);
        auto it = m_Chunks.find(key);
        if (it == m_Chunks.end())
        {
            if (value == m_DefaultValue)
                return;
            auto [inserted, _] = m_Chunks.emplace(key, Chunk{});
            inserted->second.Values.fill(m_DefaultValue);
            it = inserted;
        }
        it->second.Values[idx] = value;
    }

    void ChunkField2D::AddCell(int32_t cx, int32_t cy, float delta)
    {
        SetCell(cx, cy, GetCell(cx, cy) + delta);
    }

    float ChunkField2D::GetCell(int32_t cx, int32_t cy) const
    {
        ChunkKey key;
        size_t idx = 0;
        Split(cx, cy, key, idx);
        auto it = m_Chunks.find(key);
        return it != m_Chunks.end() ? it->second.Values[idx] : m_DefaultValue;
    }

    float ChunkField2D::Sample(double wx, double wy) const
    {
        const double gx = wx / m_CellSize - 0.5;
        const double gy = wy / m_CellSize - 0.5;
        const int32_t x0 = static_cast<int32_t>(std::floor(gx));
        const int32_t y0 = static_cast<int32_t>(std::floor(gy));
        const float tx = static_cast<float>(gx - x0);
        const float ty = static_cast<float>(gy - y0);

        const float c00 = GetCell(x0, y0);
        const float c10 = GetCell(x0 + 1, y0);
        const float c01 = GetCell(x0, y0 + 1);
        const float c11 = GetCell(x0 + 1, y0 + 1);

        const float a = c00 + (c10 - c00) * tx;
        const float b = c01 + (c11 - c01) * tx;
        return a + (b - a) * ty;
    }

    void ChunkField2D::StampCircle(double wx, double wy, double radius, float amount, float minClamp, float maxClamp)
    {
        if (radius <= 0.0)
            return;
        const int32_t minX = static_cast<int32_t>(std::floor((wx - radius) / m_CellSize));
        const int32_t maxX = static_cast<int32_t>(std::floor((wx + radius) / m_CellSize));
        const int32_t minY = static_cast<int32_t>(std::floor((wy - radius) / m_CellSize));
        const int32_t maxY = static_cast<int32_t>(std::floor((wy + radius) / m_CellSize));

        for (int32_t y = minY; y <= maxY; ++y)
        {
            const double cy = (static_cast<double>(y) + 0.5) * m_CellSize;
            const double dy = cy - wy;
            for (int32_t x = minX; x <= maxX; ++x)
            {
                const double cx = (static_cast<double>(x) + 0.5) * m_CellSize;
                const double dx = cx - wx;
                const double dist = std::sqrt(dx * dx + dy * dy);
                if (dist > radius)
                    continue;
                const float falloff = static_cast<float>(1.0 - (dist / radius));
                const float next = std::clamp(GetCell(x, y) + amount * falloff, minClamp, maxClamp);
                SetCell(x, y, next);
            }
        }
    }

    void ChunkField2D::StepDiffusionDecay(float diffusionRate, float decayRate, float dt, float pruneEpsilon)
    {
        if (m_Chunks.empty() || dt <= 0.0f)
            return;

        // Stability clamp for explicit 4-neighbor Laplacian stencil (<= 0.25)
        const float diff = std::clamp(diffusionRate * dt, 0.0f, 0.24f);
        const float decayMul = std::exp(-std::max(decayRate, 0.0f) * dt);

        std::unordered_map<ChunkKey, Chunk, ChunkKeyHash> nextChunks;
        nextChunks.reserve(m_Chunks.size());

        for (const auto& [key, chunk] : m_Chunks)
        {
            Chunk next;
            bool anyActive = false;
            const int32_t baseX = key.X * kChunkSize;
            const int32_t baseY = key.Y * kChunkSize;

            for (int32_t ly = 0; ly < kChunkSize; ++ly)
            {
                for (int32_t lx = 0; lx < kChunkSize; ++lx)
                {
                    const int32_t gx = baseX + lx;
                    const int32_t gy = baseY + ly;
                    const float c = chunk.Values[static_cast<size_t>(lx + ly * kChunkSize)];
                    const float n = GetCell(gx, gy - 1);
                    const float s = GetCell(gx, gy + 1);
                    const float w = GetCell(gx - 1, gy);
                    const float e = GetCell(gx + 1, gy);

                    float v = c + diff * ((n + s + w + e) - 4.0f * c);
                    v = m_DefaultValue + (v - m_DefaultValue) * decayMul;
                    if (std::abs(v - m_DefaultValue) <= pruneEpsilon)
                        v = m_DefaultValue;
                    else
                        anyActive = true;

                    next.Values[static_cast<size_t>(lx + ly * kChunkSize)] = v;
                }
            }
            if (anyActive)
                nextChunks.emplace(key, std::move(next));
        }

        m_Chunks = std::move(nextChunks);
    }

    void ChunkField2D::SeedRegion(int32_t minX, int32_t minY, int32_t maxX, int32_t maxY,
                                  const std::function<float(double wx, double wy)>& generator)
    {
        if (!generator)
            return;
        for (int32_t y = minY; y <= maxY; ++y)
        {
            const double wy = (static_cast<double>(y) + 0.5) * m_CellSize;
            for (int32_t x = minX; x <= maxX; ++x)
            {
                const double wx = (static_cast<double>(x) + 0.5) * m_CellSize;
                SetCell(x, y, generator(wx, wy));
            }
        }
    }

    void ChunkField3D::Split(int32_t cx, int32_t cy, int32_t cz, ChunkKey& outKey, size_t& outIdx)
    {
        outKey.X = FloorDiv(cx, kChunkSize);
        outKey.Y = FloorDiv(cy, kChunkSize);
        outKey.Z = FloorDiv(cz, kChunkSize);
        const int32_t lx = FloorMod(cx, kChunkSize);
        const int32_t ly = FloorMod(cy, kChunkSize);
        const int32_t lz = FloorMod(cz, kChunkSize);
        outIdx = static_cast<size_t>(lx + ly * kChunkSize + lz * kChunkSize * kChunkSize);
    }

    void ChunkField3D::SetCell(int32_t cx, int32_t cy, int32_t cz, float value)
    {
        ChunkKey key;
        size_t idx = 0;
        Split(cx, cy, cz, key, idx);
        auto it = m_Chunks.find(key);
        if (it == m_Chunks.end())
        {
            if (value == m_DefaultValue)
                return;
            auto [inserted, _] = m_Chunks.emplace(key, Chunk{});
            inserted->second.Values.fill(m_DefaultValue);
            it = inserted;
        }
        it->second.Values[idx] = value;
    }

    float ChunkField3D::GetCell(int32_t cx, int32_t cy, int32_t cz) const
    {
        ChunkKey key;
        size_t idx = 0;
        Split(cx, cy, cz, key, idx);
        auto it = m_Chunks.find(key);
        return it != m_Chunks.end() ? it->second.Values[idx] : m_DefaultValue;
    }

    float ChunkField3D::Sample(const glm::dvec3& worldPos) const
    {
        const glm::dvec3 g = worldPos / m_CellSize - glm::dvec3(0.5);
        const int32_t x0 = static_cast<int32_t>(std::floor(g.x));
        const int32_t y0 = static_cast<int32_t>(std::floor(g.y));
        const int32_t z0 = static_cast<int32_t>(std::floor(g.z));
        const float tx = static_cast<float>(g.x - x0);
        const float ty = static_cast<float>(g.y - y0);
        const float tz = static_cast<float>(g.z - z0);

        auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
        const float c00 = lerp(GetCell(x0, y0, z0), GetCell(x0 + 1, y0, z0), tx);
        const float c10 = lerp(GetCell(x0, y0 + 1, z0), GetCell(x0 + 1, y0 + 1, z0), tx);
        const float c01 = lerp(GetCell(x0, y0, z0 + 1), GetCell(x0 + 1, y0, z0 + 1), tx);
        const float c11 = lerp(GetCell(x0, y0 + 1, z0 + 1), GetCell(x0 + 1, y0 + 1, z0 + 1), tx);
        return lerp(lerp(c00, c10, ty), lerp(c01, c11, ty), tz);
    }

    void ChunkField3D::StampSphere(const glm::dvec3& worldCenter, double radius, float amount, float minClamp, float maxClamp)
    {
        if (radius <= 0.0)
            return;
        const glm::ivec3 minC(
            static_cast<int32_t>(std::floor((worldCenter.x - radius) / m_CellSize)),
            static_cast<int32_t>(std::floor((worldCenter.y - radius) / m_CellSize)),
            static_cast<int32_t>(std::floor((worldCenter.z - radius) / m_CellSize)));
        const glm::ivec3 maxC(
            static_cast<int32_t>(std::floor((worldCenter.x + radius) / m_CellSize)),
            static_cast<int32_t>(std::floor((worldCenter.y + radius) / m_CellSize)),
            static_cast<int32_t>(std::floor((worldCenter.z + radius) / m_CellSize)));

        for (int32_t z = minC.z; z <= maxC.z; ++z)
        {
            for (int32_t y = minC.y; y <= maxC.y; ++y)
            {
                for (int32_t x = minC.x; x <= maxC.x; ++x)
                {
                    const glm::dvec3 center = (glm::dvec3(x, y, z) + glm::dvec3(0.5)) * m_CellSize;
                    const double dist = glm::length(center - worldCenter);
                    if (dist > radius)
                        continue;
                    const float falloff = static_cast<float>(1.0 - (dist / radius));
                    const float next = std::clamp(GetCell(x, y, z) + amount * falloff, minClamp, maxClamp);
                    SetCell(x, y, z, next);
                }
            }
        }
    }
}
