#include "LightGrid.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace Nox
{
    namespace
    {
        constexpr uint32_t Width = shaderio::LIGHT_GRID_WIDTH, Height = shaderio::LIGHT_GRID_HEIGHT, Slices = shaderio::LIGHT_GRID_SLICES;
        constexpr size_t HeaderWords = sizeof(shaderio::GpuLightGrid) / sizeof(uint32_t);
        // The slices between the first (from the eye on) and the last (without end), in meters: each a fixed factor deeper.
        constexpr float FirstMeters = 0.5f, LastMeters = 200.0f;
        // Bounds are widened by this: the shader's own rounding, and the pixels the jitter moves past the edge of the view.
        constexpr float Slack = 1.002f, Edge = 0.02f;

        float SliceEnd(uint32_t slice, float first, float scale)
        {
            return slice + 1 >= Slices ? std::numeric_limits<float>::infinity() : first * std::exp2(static_cast<float>(slice) / scale);
        }
        float SliceStart(uint32_t slice, float first, float scale) { return slice == 0 ? 0.0f : SliceEnd(slice - 1, first, scale); }

        // The tiles between two screen positions (-1 .. 1); first > last: none. What touches the edge counts as inside.
        void TileRange(float low, float high, uint32_t count, int& first, int& last)
        {
            if (high < -1.0f - Edge || low > 1.0f + Edge)
            {
                first = 1;
                last = 0;
                return;
            }
            const float tiles = static_cast<float>(count), slack = 0.02f;
            first = std::clamp(static_cast<int>(std::floor((std::max(low, -1.0f) * 0.5f + 0.5f) * tiles - slack)), 0, static_cast<int>(count) - 1);
            last = std::clamp(static_cast<int>(std::floor((std::min(high, 1.0f) * 0.5f + 0.5f) * tiles + slack)), 0, static_cast<int>(count) - 1);
        }
    }

    void LightGrid::BuildClusters(const glm::vec4& projection)
    {
        if (projection == m_Projection && !m_Clusters.empty())
            return;
        m_Projection = projection;
        m_Clusters.resize(shaderio::LIGHT_GRID_CLUSTERS);
        const float first = WorldUnits::FromMeters(FirstMeters), scale = static_cast<float>(Slices - 2) / std::log2(LastMeters / FirstMeters);
        for (uint32_t slice = 0; slice < Slices; ++slice)
        {
            const float from = SliceStart(slice, first, scale), to = SliceEnd(slice, first, scale);
            for (uint32_t y = 0; y < Height; ++y)
            {
                for (uint32_t x = 0; x < Width; ++x)
                {
                    Cluster& cluster = m_Clusters[(slice * Height + y) * Width + x];
                    if (slice + 1 == Slices)
                    {
                        cluster = { glm::vec3(0.0f), -1.0f };
                        continue;
                    }
                    glm::vec3 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
                    for (uint32_t corner = 0; corner < 8; ++corner)
                    {
                        const float depth = (corner & 4u) ? to : from;
                        float screenX = static_cast<float>(x + (corner & 1u)) / Width * 2.0f - 1.0f;
                        float screenY = static_cast<float>(y + ((corner >> 1) & 1u)) / Height * 2.0f - 1.0f;
                        screenX *= std::abs(screenX) >= 1.0f ? 1.0f + Edge : 1.0f;
                        screenY *= std::abs(screenY) >= 1.0f ? 1.0f + Edge : 1.0f;
                        const glm::vec3 point((screenX - projection.z) / projection.x * depth, (screenY - projection.w) / projection.y * depth, depth);
                        low = glm::min(low, point);
                        high = glm::max(high, point);
                    }
                    cluster = { (low + high) * 0.5f, glm::length(high - low) * 0.5f * Slack };
                }
            }
        }
    }

    const std::vector<uint32_t>& LightGrid::Build(std::span<const shaderio::LightData> lights, const glm::mat4& view, const glm::mat4& proj)
    {
        m_Data.clear();
        // (a perspective projection: the clip w is the depth along the look, whichever way z runs)
        if (lights.empty() || lights.size() > shaderio::LIGHT_GRID_MAX_LIGHTS || proj[3][3] != 0.0f || std::abs(std::abs(proj[2][3]) - 1.0f) > 1e-4f ||
            proj[0][0] == 0.0f || proj[1][1] == 0.0f)
            return m_Data;
        const float forward = proj[2][3];
        const glm::vec4 projection(proj[0][0], proj[1][1], proj[2][0] * forward, proj[2][1] * forward);
        BuildClusters(projection);

        const uint32_t words = static_cast<uint32_t>((lights.size() + 31) / 32);
        const float first = WorldUnits::FromMeters(FirstMeters), scale = static_cast<float>(Slices - 2) / std::log2(LastMeters / FirstMeters);
        m_Data.assign(HeaderWords + size_t(shaderio::LIGHT_GRID_CLUSTERS) * words, 0u);
        shaderio::GpuLightGrid header{};
        header.viewProj = proj * view;
        header.words = words;
        header.firstDepth = first;
        header.sliceScale = scale;
        std::memcpy(m_Data.data(), &header, sizeof(header));
        uint32_t* bits = m_Data.data() + HeaderWords;

        for (uint32_t index = 0; index < lights.size(); ++index)
        {
            const shaderio::LightData& light = lights[index];
            const auto type = static_cast<shaderio::LightType>(static_cast<uint32_t>(light.position.w));
            const uint32_t word = index / 32, bit = 1u << (index % 32);
            float range = light.direction.w;
            if (type == shaderio::LightType::Directional || range <= 0.0f) // (0: without end)
            {
                for (uint32_t cluster = 0; cluster < shaderio::LIGHT_GRID_CLUSTERS; ++cluster)
                    bits[cluster * words + word] |= bit;
                continue;
            }
            if (type == shaderio::LightType::Rect || type == shaderio::LightType::Disc) // (its range runs from its face, not only from the middle)
                range += glm::length(glm::vec3(light.spotParams)) + std::abs(light.spotParams.w);
            range *= Slack;
            glm::vec3 apex(view * glm::vec4(glm::vec3(light.position), 1.0f));
            apex.z *= forward;

            // A spot light: the ball round its cone is smaller than the one of its whole range, and each cluster is tested against the cone.
            glm::vec3 center = apex, axis(0.0f);
            float radius = range, cosOuter = -1.0f, sinOuter = 0.0f;
            const float cone = std::abs(light.spotParams.x);
            if (type == shaderio::LightType::Spot && cone > 0.0f && glm::length(glm::vec3(light.direction)) > 1e-6f)
            {
                // (light_spot_attenuation: nothing where cos * x + y <= 0)
                cosOuter = std::clamp(-light.spotParams.y / cone - 1e-3f, -1.0f, 1.0f);
                sinOuter = std::sqrt(std::max(1.0f - cosOuter * cosOuter, 0.0f));
                axis = glm::normalize(glm::mat3(view) * glm::vec3(light.direction));
                axis.z *= forward;
                if (cosOuter > 0.70710678f)
                {
                    radius = range / (2.0f * cosOuter) * Slack;
                    center = apex + axis * radius;
                }
                else if (cosOuter > 0.0f)
                {
                    radius = range * sinOuter * Slack;
                    center = apex + axis * (range * cosOuter);
                }
            }
            const bool narrow = cosOuter > 0.0f;

            for (uint32_t slice = 0; slice < Slices; ++slice)
            {
                const float from = std::max(SliceStart(slice, first, scale) / Slack, center.z - radius);
                const float to = std::min(SliceEnd(slice, first, scale) * Slack, center.z + radius);
                if (from > to || to <= 0.0f)
                    continue;
                // The ball's widest cross-section between the two depths, on the screen.
                const float nearest = std::clamp(center.z, from, to) - center.z;
                const float across = std::sqrt(std::max(radius * radius - nearest * nearest, 0.0f));
                int x0 = 0, x1 = Width - 1, y0 = 0, y1 = Height - 1;
                if (from > WorldUnits::FromMeters(0.01f))
                {
                    const auto span = [&](float middle, float factor, float shift, uint32_t count, int& a, int& b)
                    {
                        const float ends[4] = { (middle - across) / from, (middle - across) / to, (middle + across) / from, (middle + across) / to };
                        const auto [low, high] = std::minmax_element(std::begin(ends), std::end(ends));
                        const float p = *low * factor + shift, q = *high * factor + shift;
                        TileRange(std::min(p, q), std::max(p, q), count, a, b);
                    };
                    span(center.x, projection.x, projection.z, Width, x0, x1);
                    span(center.y, projection.y, projection.w, Height, y0, y1);
                }
                for (int y = y0; y <= y1; ++y)
                {
                    for (int x = x0; x <= x1; ++x)
                    {
                        const uint32_t cluster = (slice * Height + static_cast<uint32_t>(y)) * Width + static_cast<uint32_t>(x);
                        const Cluster& ball = m_Clusters[cluster];
                        if (ball.Radius >= 0.0f)
                        {
                            const glm::vec3 to = ball.Center - apex;
                            const float reach = range + ball.Radius, distanceSq = glm::dot(to, to);
                            if (distanceSq > reach * reach)
                                continue;
                            if (narrow)
                            {
                                const float along = glm::dot(to, axis), aside = std::sqrt(std::max(distanceSq - along * along, 0.0f));
                                if (cosOuter * aside - sinOuter * along > ball.Radius || along < -ball.Radius)
                                    continue;
                            }
                        }
                        bits[cluster * words + word] |= bit;
                    }
                }
            }
        }
        return m_Data;
    }

    bool LightGrid::Lookup(std::span<const uint32_t> grid, const glm::vec3& position, std::vector<uint32_t>& outLights)
    {
        outLights.clear();
        if (grid.size() < HeaderWords)
            return false;
        shaderio::GpuLightGrid header;
        std::memcpy(&header, grid.data(), sizeof(header));
        const glm::vec4 clip = header.viewProj * glm::vec4(position, 1.0f);
        if (clip.w <= 0.0f)
            return false;
        const glm::vec2 screen(clip.x / clip.w, clip.y / clip.w);
        if (std::max(std::abs(screen.x), std::abs(screen.y)) > 1.0f + 0.5f * Edge)
            return false;
        const auto tile = [](float at, uint32_t count) { return static_cast<uint32_t>(std::clamp((at * 0.5f + 0.5f) * static_cast<float>(count), 0.0f, static_cast<float>(count) - 1.0f)); };
        const uint32_t slice = clip.w < header.firstDepth ? 0u
                                                          : std::min(static_cast<uint32_t>(std::log2(clip.w / header.firstDepth) * header.sliceScale) + 1u, Slices - 1u);
        const size_t cluster = (size_t(slice) * Height + tile(screen.y, Height)) * Width + tile(screen.x, Width);
        for (uint32_t word = 0; word < header.words; ++word)
            for (uint32_t bits = grid[HeaderWords + cluster * header.words + word], i = 0; bits != 0; bits >>= 1, ++i)
                if (bits & 1u)
                    outLights.push_back(word * 32 + i);
        return true;
    }
}
