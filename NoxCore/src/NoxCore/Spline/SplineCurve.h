#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

namespace Nox
{
    enum class SplineDimension : uint8_t
    {
        Space3D = 0, // Full 3D (Y-up)
        PlaneXY = 1, // 2D XY plane (Z locked to knot/origin plane; matches Box2D & Renderer2D)
        PlaneXZ = 2  // 2.5D XZ plane (Y locked to knot/origin plane)
    };

    enum class SplineKnotMode : uint8_t
    {
        Linear = 0,        // Straight segment between knots
        AutoSmooth = 1,    // Centripetal Catmull-Rom (no cusps/overshoot on uneven knot spacing)
        BezierAligned = 2, // Mirrored handle direction, independent lengths (G1/C1 smooth)
        BezierBroken = 3   // Independent incoming/outgoing handles (sharp corners allowed)
    };

    enum class SplineUpMode : uint8_t
    {
        WorldUp = 0,           // Keeps local +Y aligned toward world +Y (roads, tracks, upright conveyors)
        ParallelTransport = 1, // Rotation-Minimizing Frame (double reflection; twist-free on loops/vertical curves)
        PlaneNormal = 2        // Fixed plane normal (+Z for PlaneXY, +Y for PlaneXZ)
    };

    struct SplineKnot
    {
        glm::dvec3 Position{ 0.0 };
        glm::vec3  TangentIn{ 0.0f };  // Relative incoming cubic Bezier handle (control point = Position + TangentIn)
        glm::vec3  TangentOut{ 0.0f }; // Relative outgoing cubic Bezier handle (control point = Position + TangentOut)
        glm::vec2  Scale{ 1.0f };      // Cross-section width/height scale
        float      Roll = 0.0f;        // Extra roll around Forward axis (radians)
        SplineKnotMode Mode = SplineKnotMode::AutoSmooth;
        uint32_t   UserFlags = 0;
    };

    struct SplineFrame
    {
        glm::dvec3 Position{ 0.0 };
        glm::vec3  Forward{ 0.0f, 0.0f, 1.0f };
        glm::vec3  Right{ 1.0f, 0.0f, 0.0f };
        glm::vec3  Up{ 0.0f, 1.0f, 0.0f };
        glm::vec2  Scale{ 1.0f };
    };

    struct SplineParam
    {
        uint32_t Segment = 0;
        float    T = 0.0f; // [0, 1] within Segment
    };

    struct SplineClosestHit
    {
        double     Distance = 0.0;
        glm::dvec3 Position{ 0.0 };
        double     SqDistance = 0.0;
        SplineParam Param{};
    };

    struct SplineBounds
    {
        glm::dvec3 Min{ 0.0 };
        glm::dvec3 Max{ 0.0 };
        bool       Valid = false;
    };

    struct SplineSample
    {
        double      Distance = 0.0;
        SplineFrame Frame{};
    };

    // Unified 2D & 3D piecewise-cubic parametric spline with exact arc-length LUT, twist-free framing,
    // curvature/slope queries, closest-point projection, de Casteljau subdivision, and parallel offset construction.
    class SplineCurve
    {
    public:
        SplineCurve() = default;

        // Configuration
        void SetDimension(SplineDimension dim);
        SplineDimension GetDimension() const { return m_Dimension; }

        void SetUpMode(SplineUpMode mode);
        SplineUpMode GetUpMode() const { return m_UpMode; }

        void SetClosed(bool closed);
        bool IsClosed() const { return m_Closed; }

        // Knot manipulation (automatically projects into active 2D plane if PlaneXY/PlaneXZ)
        void Clear();
        void Reserve(size_t count) { m_Knots.reserve(count); }
        uint32_t AddKnot(const SplineKnot& knot);
        void InsertKnot(uint32_t index, const SplineKnot& knot);
        void SetKnot(uint32_t index, const SplineKnot& knot);
        void RemoveKnot(uint32_t index);
        void SetKnots(std::vector<SplineKnot> knots);

        const std::vector<SplineKnot>& GetKnots() const { return m_Knots; }
        uint32_t GetKnotCount() const { return static_cast<uint32_t>(m_Knots.size()); }
        uint32_t GetSegmentCount() const;
        bool IsValid() const { return m_Knots.size() >= 2; }
        uint64_t GetVersion() const { return m_Version; }

        // Arc-length & bounds
        double GetTotalLength() const;
        SplineBounds GetBounds() const;
        SplineParam DistanceToParam(double distance) const;
        double ParamToDistance(SplineParam param) const;

        // Continuous evaluation by arc-length distance
        glm::dvec3 EvaluatePosition(double distance) const;
        glm::vec3  EvaluateTangent(double distance) const;
        SplineFrame EvaluateFrame(double distance) const;
        float      EvaluateCurvature(double distance) const;     // kappa (1 / world units)
        float      EvaluateTurningRadius(double distance) const; // 1 / kappa (FLT_MAX on straight segments)
        float      EvaluateSlopeRadians(double distance) const;  // angle above horizontal plane (XZ in 3D, X in XY)

        // Direct segment evaluation
        glm::dvec3 EvaluatePositionAtParam(SplineParam param) const;
        glm::dvec3 EvaluateDerivativeAtParam(SplineParam param) const;
        glm::dvec3 EvaluateSecondDerivativeAtParam(SplineParam param) const;

        // Spatial & geometric utilities
        SplineClosestHit FindClosestPoint(const glm::dvec3& queryPoint) const;

        // Exact de Casteljau subdivision at arc-length `distance`: splits into two splines whose concatenation is
        // mathematically identical to the original curve.
        std::pair<SplineCurve, SplineCurve> SubdivideAt(double distance) const;

        // Adaptive polyline sampling: emits minimal samples on straight segments and denser samples where curvature is high.
        std::vector<SplineSample> SamplePolyline(double maxChordError, double maxStepLength = 0.0) const;

        // Returns the effective 4 cubic Bezier control points (P0, P1, P2, P3) of segment `segmentIndex`.
        void GetSegmentBezier(uint32_t segmentIndex, glm::dvec3& p0, glm::dvec3& p1, glm::dvec3& p2, glm::dvec3& p3) const;

        // Generic curve constructors
        static SplineCurve BuildLine(const glm::dvec3& p0, const glm::dvec3& p1,
                                     SplineDimension dim = SplineDimension::Space3D,
                                     SplineUpMode upMode = SplineUpMode::WorldUp);

        // Builds a C1-smooth cubic Bezier segment connecting (p0, dir0) to (p1, dir1) with automatic chord-scaled handles.
        static SplineCurve BuildSmoothConnect(const glm::dvec3& p0, const glm::vec3& dir0,
                                              const glm::dvec3& p1, const glm::vec3& dir1,
                                              SplineDimension dim = SplineDimension::Space3D,
                                              SplineUpMode upMode = SplineUpMode::WorldUp,
                                              float handleScale = 0.35f);

        // Generates a smooth parallel spline offset laterally along each sample's Right vector (positive = right, negative = left).
        static SplineCurve BuildParallelOffset(const SplineCurve& base, double lateralOffset, double sampleStep = 0.0);

    private:
        struct SegmentCache
        {
            glm::dvec3 P0{ 0.0 };
            glm::dvec3 P1{ 0.0 };
            glm::dvec3 P2{ 0.0 };
            glm::dvec3 P3{ 0.0 };
            glm::dvec3 BoundsMin{ 0.0 };
            glm::dvec3 BoundsMax{ 0.0 };
            double     StartDistance = 0.0;
            double     Length = 0.0;
            uint32_t   LutOffset = 0; // Index into m_Cache.Samples
        };

        struct LutSample
        {
            float      T = 0.0f;
            double     CumulativeDistance = 0.0;
            glm::dvec3 Position{ 0.0 };
            glm::vec3  Tangent{ 0.0f, 0.0f, 1.0f };
            glm::vec3  RmfUp{ 0.0f, 1.0f, 0.0f };
        };

        struct CacheData
        {
            uint64_t                  BuiltVersion = 0;
            double                    TotalLength = 0.0;
            SplineBounds              Bounds{};
            std::vector<SegmentCache> Segments;
            std::vector<LutSample>    Samples; // (kSamplesPerSegment + 1) per segment
        };

        static constexpr uint32_t kSamplesPerSegment = 16;

        void MarkDirty() { ++m_Version; }
        SplineKnot ConstrainToDimension(SplineKnot knot) const;
        void EnsureCache() const;
        double ComputeSegmentArcLength(const glm::dvec3& p0, const glm::dvec3& p1,
                                       const glm::dvec3& p2, const glm::dvec3& p3,
                                       double t0, double t1) const;
        glm::vec3 DefaultUpVector() const;

        std::vector<SplineKnot> m_Knots;
        SplineDimension         m_Dimension = SplineDimension::Space3D;
        SplineUpMode            m_UpMode = SplineUpMode::WorldUp;
        bool                    m_Closed = false;
        uint64_t                m_Version = 1;
        mutable CacheData       m_Cache;
    };
}
