#pragma once
// Which lights reach which part of the view (Unreal's light grid; clustered shading, Olsson 2012): the camera's view cut into
// GridWidth x GridHeight tiles and GridSlices depth slices, each cluster with one bit per light. A pixel, a fog cell or a particle then
// shades with the few lights that reach its cluster instead of asking every light of the level (LightGrid.slang light_cursor).
//
// Built on the CPU (a few dozen lights: well under a millisecond) into a buffer written once a frame, so no pass has to wait for it. A
// point outside the grid (another view, a reflection's hit behind the camera) finds that out itself and asks every light.
#include "DataTypes.h"
#include "NoxCore/Core/WorldUnits.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace Nox
{
    class LightGrid
    {
    public:
        // The header and the clusters' bits, ready to be copied into the buffer; empty when there is no grid (no light, more than
        // LIGHT_GRID_MAX_LIGHTS, or an orthographic view): every light is asked then. view / proj: the camera's, without jitter.
        const std::vector<uint32_t>& Build(std::span<const shaderio::LightData> lights, const glm::mat4& view, const glm::mat4& proj);

        // The most words Build gives.
        static constexpr size_t MaxWords = sizeof(shaderio::GpuLightGrid) / sizeof(uint32_t) +
                                           size_t(shaderio::LIGHT_GRID_CLUSTERS) * (shaderio::LIGHT_GRID_MAX_LIGHTS / 32);

        // The lights of a point's cluster as LightGrid.slang finds them, for the tests: false when the point is outside the grid.
        static bool Lookup(std::span<const uint32_t> grid, const glm::vec3& position, std::vector<uint32_t>& outLights);

    private:
        struct Cluster
        {
            glm::vec3 Center; // view space, z along the look
            float Radius;     // < 0: without end (the last slice)
        };
        void BuildClusters(const glm::vec4& projection);

        glm::vec4 m_Projection{ 0.0f }; // what m_Clusters are for
        std::vector<Cluster> m_Clusters;
        std::vector<uint32_t> m_Data;
    };
}
