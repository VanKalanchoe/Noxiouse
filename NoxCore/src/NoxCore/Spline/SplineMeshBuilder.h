#pragma once

#include "NoxCore/Spline/SplineCurve.h"

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Nox
{
    enum class SplineForwardAxis : uint8_t
    {
        PosZ = 0,
        NegZ = 1,
        PosX = 2,
        NegX = 3,
        PosY = 4,
        NegY = 5
    };

    enum class SplineMeshTileMode : uint8_t
    {
        Stretch = 0, // Stretch one copy across [StartDistance, EndDistance]
        Repeat  = 1  // Tile integer copies along the span to preserve source aspect ratio
    };

    enum class SplineProfileKind : uint8_t
    {
        SourceMesh = 0, // Deform an imported StaticMesh along the spline
        Ribbon     = 1, // Flat procedural strip (roads, trails, 2D/3D bands)
        Tube       = 2, // Circular procedural extrusion (pipes, cables, tunnels)
        Box        = 3  // Rectangular procedural beam / wall / track bed
    };

    struct SplineSourceSubmesh
    {
        std::vector<glm::vec3> Positions;
        std::vector<glm::vec3> Normals;
        std::vector<glm::vec2> UVs;
        std::vector<glm::vec4> Colors;
        std::vector<uint32_t>  Indices;
        uint32_t               MaterialIndex = 0;
    };

    struct SplineMeshBuildResult
    {
        std::vector<glm::vec3> Positions;
        std::vector<glm::vec3> Normals;
        std::vector<glm::vec2> UVs;
        std::vector<glm::vec4> Colors;
        std::vector<uint32_t>  Indices;
        uint32_t               MaterialIndex = 0;
        uint32_t               RepeatCount = 0;       // how often the source was laid along the span
        uint32_t               WantedRepeatCount = 0; // how often it would be without MaxRepeatCount (more: the copies are stretched)

        bool Empty() const { return Positions.empty() || Indices.empty(); }
    };

    struct SplineMeshDeformParams
    {
        SplineForwardAxis  ForwardAxis = SplineForwardAxis::PosZ;
        SplineMeshTileMode TileMode = SplineMeshTileMode::Repeat;
        float              StartDistance = 0.0f;
        float              EndDistance = 0.0f; // <= 0 means full curve length
        glm::vec2          CrossSectionScale{ 1.0f, 1.0f };
        float              RollStartDegrees = 0.0f;
        float              RollEndDegrees = 0.0f;
        glm::vec2          UvScale{ 1.0f, 1.0f };
        uint32_t           MaxRepeatCount = 65536; // Guards memory; the caller lowers it for heavy source meshes
        // The whole source mesh's extent along ForwardAxis (MeasureForwardExtent over all its submeshes), so every submesh is laid
        // out in the same tiles and keeps its place in them. Max <= Min: measured from the submesh alone.
        float              SourceForwardMin = 0.0f;
        float              SourceForwardMax = 0.0f;
    };

    struct SplineProfileParams
    {
        SplineProfileKind Kind = SplineProfileKind::Ribbon;
        float             StartDistance = 0.0f;
        float             EndDistance = 0.0f; // <= 0 means full curve length
        float             Width = 100.0f;     // World units (cross-section right axis)
        float             Height = 25.0f;     // World units (cross-section up axis; diameter for Tube when Height == Width)
        uint32_t          RadialSegments = 12;
        float             MaxError = 2.0f;    // Adaptive chord error along spline
        float             MaxSegmentLength = 100.0f;
        float             RollStartDegrees = 0.0f;
        float             RollEndDegrees = 0.0f;
        glm::vec2         UvScale{ 1.0f, 1.0f };
        bool              CapEnds = true;
    };

    struct SplineInstanceParams
    {
        float     Spacing = 200.0f;          // World units between instances when Count == 0
        uint32_t  Count = 0;                 // 0 = derive from Spacing, >0 = exact count
        float     StartOffset = 0.0f;
        float     EndOffset = 0.0f;
        glm::vec3 LocalOffset{ 0.0f };       // (Right, Up, Forward) offset in spline frame
        glm::vec3 LocalRotationDegrees{ 0.0f };
        glm::vec3 InstanceScale{ 1.0f };
        bool      AlignToSpline = true;
        uint32_t  MaxInstances = 2048;
    };

    struct SplineInstanceTransform
    {
        glm::dvec3 Position{ 0.0 };
        glm::vec3  RotationEulerRadians{ 0.0f };
        glm::vec3  Scale{ 1.0f };
        double     DistanceAlongSpline = 0.0;
    };

    class SplineMeshBuilder
    {
    public:
        // Widens [min, max] by the positions' extent along the forward axis (start with min > max).
        static void MeasureForwardExtent(const std::vector<glm::vec3>& positions, SplineForwardAxis axis, float& min, float& max);

        // Deforms a source CPU submesh along `curve` in curve-local space. Safe on any thread (JobSystem-friendly).
        static SplineMeshBuildResult DeformSubmeshAlongSpline(
            const SplineCurve& curve,
            const SplineSourceSubmesh& source,
            const SplineMeshDeformParams& params);

        // Generates a procedural Ribbon / Tube / Box mesh extruded along `curve`. Safe on any thread.
        static SplineMeshBuildResult BuildProceduralProfile(
            const SplineCurve& curve,
            const SplineProfileParams& params);

        // Samples deduplicated local 2D points suitable for Box2D b2ChainDef (handles PlaneXY and PlaneXZ).
        // `outGhostStart` / `outGhostEnd` receive valid extrapolated ghost vertices for open chains.
        static std::vector<glm::vec2> BuildCollider2DPoints(
            const SplineCurve& curve,
            float maxError,
            float maxSegmentLength,
            const glm::vec2& scale,
            bool isLoop,
            glm::vec2* outGhostStart = nullptr,
            glm::vec2* outGhostEnd = nullptr);

        // Computes evenly-spaced or fixed-count instance transforms in curve-local space.
        static std::vector<SplineInstanceTransform> EvaluateInstances(
            const SplineCurve& curve,
            const SplineInstanceParams& params);
    };
}
