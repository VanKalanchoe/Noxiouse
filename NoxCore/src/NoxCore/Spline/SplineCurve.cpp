#include "SplineCurve.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <limits>

namespace Nox
{
    namespace
    {
        constexpr double kEpsilon = 1e-9;

        glm::dvec3 EvalBezierPos(const glm::dvec3& p0, const glm::dvec3& p1,
                                 const glm::dvec3& p2, const glm::dvec3& p3, double t)
        {
            const double u = 1.0 - t;
            const double uu = u * u;
            const double tt = t * t;
            return (uu * u) * p0 + (3.0 * uu * t) * p1 + (3.0 * u * tt) * p2 + (tt * t) * p3;
        }

        glm::dvec3 EvalBezierDeriv1(const glm::dvec3& p0, const glm::dvec3& p1,
                                    const glm::dvec3& p2, const glm::dvec3& p3, double t)
        {
            const double u = 1.0 - t;
            return (3.0 * u * u) * (p1 - p0) + (6.0 * u * t) * (p2 - p1) + (3.0 * t * t) * (p3 - p2);
        }

        glm::dvec3 EvalBezierDeriv2(const glm::dvec3& p0, const glm::dvec3& p1,
                                    const glm::dvec3& p2, const glm::dvec3& p3, double t)
        {
            const double u = 1.0 - t;
            return (6.0 * u) * (p2 - 2.0 * p1 + p0) + (6.0 * t) * (p3 - 2.0 * p2 + p1);
        }

        glm::vec3 SafeNormalize(const glm::dvec3& v, const glm::vec3& fallback)
        {
            const double len2 = glm::dot(v, v);
            if (len2 <= kEpsilon * kEpsilon)
                return fallback;
            return glm::vec3(v / std::sqrt(len2));
        }

        glm::vec3 SafeNormalizeF(const glm::vec3& v, const glm::vec3& fallback)
        {
            const float len2 = glm::dot(v, v);
            if (len2 <= 1e-12f)
                return fallback;
            return v / std::sqrt(len2);
        }

        // Orthonormalize `up` against `forward` (returns a unit vector perpendicular to `forward`).
        glm::vec3 OrthogonalUp(const glm::vec3& forward, const glm::vec3& referenceUp)
        {
            glm::vec3 proj = referenceUp - forward * glm::dot(referenceUp, forward);
            if (glm::dot(proj, proj) > 1e-8f)
                return glm::normalize(proj);
            // Fallback when forward is parallel to referenceUp.
            const glm::vec3 alt = std::abs(forward.x) < 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
            proj = alt - forward * glm::dot(alt, forward);
            return SafeNormalizeF(proj, glm::vec3(0.0f, 1.0f, 0.0f));
        }

        // Wang et al. (2008) Double-Reflection Rotation-Minimizing Frame transport step.
        glm::vec3 TransportRmfUp(const glm::dvec3& p0, const glm::vec3& t0, const glm::vec3& u0,
                                 const glm::dvec3& p1, const glm::vec3& t1)
        {
            const glm::dvec3 v1 = p1 - p0;
            const double c1 = glm::dot(v1, v1);
            if (c1 <= kEpsilon * kEpsilon)
                return OrthogonalUp(t1, u0);

            const glm::vec3 v1f = glm::vec3(v1);
            const float c1f = static_cast<float>(c1);
            const glm::vec3 uL = u0 - (2.0f / c1f) * glm::dot(v1f, u0) * v1f;
            const glm::vec3 tL = t0 - (2.0f / c1f) * glm::dot(v1f, t0) * v1f;

            const glm::vec3 v2 = t1 - tL;
            const float c2 = glm::dot(v2, v2);
            if (c2 <= 1e-10f)
                return OrthogonalUp(t1, uL);

            const glm::vec3 u1 = uL - (2.0f / c2) * glm::dot(v2, uL) * v2;
            return OrthogonalUp(t1, u1);
        }

        glm::vec3 RotateAroundAxis(const glm::vec3& v, const glm::vec3& unitAxis, float radians)
        {
            if (std::abs(radians) < 1e-7f)
                return v;
            const float c = std::cos(radians);
            const float s = std::sin(radians);
            return v * c + glm::cross(unitAxis, v) * s + unitAxis * glm::dot(unitAxis, v) * (1.0f - c);
        }

        double PointToAabbSqDist(const glm::dvec3& p, const glm::dvec3& bMin, const glm::dvec3& bMax)
        {
            const glm::dvec3 clamped = glm::clamp(p, bMin, bMax);
            const glm::dvec3 diff = p - clamped;
            return glm::dot(diff, diff);
        }

        // Centripetal Catmull-Rom tangent at P1 given neighbors (P0, P1, P2) with alpha = 0.5.
        // Converted to a cubic Bezier handle (divided by 3 inside caller via chord weighting).
        glm::vec3 ComputeCatmullRomTangent(const glm::dvec3& p0, const glm::dvec3& p1, const glm::dvec3& p2)
        {
            const double d01 = std::sqrt(std::max(glm::length(p1 - p0), 1e-6));
            const double d12 = std::sqrt(std::max(glm::length(p2 - p1), 1e-6));
            const double denom = d01 + d12;
            if (denom <= kEpsilon)
                return glm::vec3(0.0f);
            // Non-uniform centripetal derivative scaled to unit segment interval:
            const glm::dvec3 v01 = (p1 - p0) / (d01 * d01);
            const glm::dvec3 v12 = (p2 - p1) / (d12 * d12);
            const glm::dvec3 deriv = (d12 * v01 + d01 * v12) * ((d01 * d12) / denom);
            return glm::vec3(deriv);
        }
    }

    void SplineCurve::SetDimension(SplineDimension dim)
    {
        if (m_Dimension == dim)
            return;
        m_Dimension = dim;
        if (dim != SplineDimension::Space3D)
        {
            for (SplineKnot& knot : m_Knots)
                knot = ConstrainToDimension(knot);
            if (m_UpMode == SplineUpMode::WorldUp || m_UpMode == SplineUpMode::ParallelTransport)
                m_UpMode = SplineUpMode::PlaneNormal;
        }
        MarkDirty();
    }

    void SplineCurve::SetUpMode(SplineUpMode mode)
    {
        if (m_UpMode == mode)
            return;
        m_UpMode = mode;
        MarkDirty();
    }

    void SplineCurve::SetClosed(bool closed)
    {
        if (m_Closed == closed)
            return;
        m_Closed = closed;
        MarkDirty();
    }

    void SplineCurve::Clear()
    {
        m_Knots.clear();
        MarkDirty();
    }

    SplineKnot SplineCurve::ConstrainToDimension(SplineKnot knot) const
    {
        if (m_Dimension == SplineDimension::PlaneXY)
        {
            knot.Position.z = 0.0;
            knot.TangentIn.z = 0.0f;
            knot.TangentOut.z = 0.0f;
            knot.Roll = 0.0f;
        }
        else if (m_Dimension == SplineDimension::PlaneXZ)
        {
            knot.Position.y = 0.0;
            knot.TangentIn.y = 0.0f;
            knot.TangentOut.y = 0.0f;
            knot.Roll = 0.0f;
        }
        if (knot.Mode == SplineKnotMode::BezierAligned)
        {
            const float outLen = glm::length(knot.TangentOut);
            const float inLen = glm::length(knot.TangentIn);
            if (outLen > 1e-6f && inLen > 1e-6f)
                knot.TangentIn = -glm::normalize(knot.TangentOut) * inLen;
        }
        return knot;
    }

    uint32_t SplineCurve::AddKnot(const SplineKnot& knot)
    {
        m_Knots.push_back(ConstrainToDimension(knot));
        MarkDirty();
        return static_cast<uint32_t>(m_Knots.size() - 1);
    }

    void SplineCurve::InsertKnot(uint32_t index, const SplineKnot& knot)
    {
        const uint32_t clamped = std::min(index, static_cast<uint32_t>(m_Knots.size()));
        m_Knots.insert(m_Knots.begin() + clamped, ConstrainToDimension(knot));
        MarkDirty();
    }

    void SplineCurve::SetKnot(uint32_t index, const SplineKnot& knot)
    {
        if (index >= m_Knots.size())
            return;
        m_Knots[index] = ConstrainToDimension(knot);
        MarkDirty();
    }

    void SplineCurve::RemoveKnot(uint32_t index)
    {
        if (index >= m_Knots.size())
            return;
        m_Knots.erase(m_Knots.begin() + index);
        MarkDirty();
    }

    void SplineCurve::SetKnots(std::vector<SplineKnot> knots)
    {
        m_Knots = std::move(knots);
        if (m_Dimension != SplineDimension::Space3D)
        {
            for (SplineKnot& knot : m_Knots)
                knot = ConstrainToDimension(knot);
        }
        MarkDirty();
    }

    uint32_t SplineCurve::GetSegmentCount() const
    {
        if (m_Knots.size() < 2)
            return 0;
        return m_Closed ? static_cast<uint32_t>(m_Knots.size())
                        : static_cast<uint32_t>(m_Knots.size() - 1);
    }

    glm::vec3 SplineCurve::DefaultUpVector() const
    {
        if (m_Dimension == SplineDimension::PlaneXY)
            return glm::vec3(0.0f, 0.0f, 1.0f);
        return glm::vec3(0.0f, 1.0f, 0.0f);
    }

    double SplineCurve::ComputeSegmentArcLength(const glm::dvec3& p0, const glm::dvec3& p1,
                                                const glm::dvec3& p2, const glm::dvec3& p3,
                                                double t0, double t1) const
    {
        // 5-point Gauss-Legendre quadrature on [t0, t1]: exact up to degree-9 polynomials, <1e-7 relative error on cubics.
        static constexpr double kNodes[5] = {
            -0.9061798459386640, -0.5384693101056831, 0.0, 0.5384693101056831, 0.9061798459386640
        };
        static constexpr double kWeights[5] = {
            0.2369268850561891, 0.4786286704993665, 0.5688888888888889, 0.4786286704993665, 0.2369268850561891
        };
        const double half = 0.5 * (t1 - t0);
        const double mid = 0.5 * (t0 + t1);
        double sum = 0.0;
        for (int i = 0; i < 5; ++i)
        {
            const double t = mid + half * kNodes[i];
            sum += kWeights[i] * glm::length(EvalBezierDeriv1(p0, p1, p2, p3, t));
        }
        return half * sum;
    }

    void SplineCurve::EnsureCache() const
    {
        if (m_Cache.BuiltVersion == m_Version)
            return;

        m_Cache.BuiltVersion = m_Version;
        m_Cache.TotalLength = 0.0;
        m_Cache.Bounds = {};
        m_Cache.Segments.clear();
        m_Cache.Samples.clear();

        const uint32_t knotCount = static_cast<uint32_t>(m_Knots.size());
        const uint32_t segCount = GetSegmentCount();
        if (segCount == 0)
        {
            if (knotCount == 1)
            {
                m_Cache.Bounds.Min = m_Knots[0].Position;
                m_Cache.Bounds.Max = m_Knots[0].Position;
                m_Cache.Bounds.Valid = true;
            }
            return;
        }

        // Precompute effective outgoing/incoming handles for each knot.
        std::vector<glm::dvec3> handleIn(knotCount, glm::dvec3(0.0));
        std::vector<glm::dvec3> handleOut(knotCount, glm::dvec3(0.0));

        for (uint32_t i = 0; i < knotCount; ++i)
        {
            const SplineKnot& k = m_Knots[i];
            const bool hasPrev = m_Closed || i > 0;
            const bool hasNext = m_Closed || (i + 1 < knotCount);
            const uint32_t prevIdx = (i + knotCount - 1) % knotCount;
            const uint32_t nextIdx = (i + 1) % knotCount;

            switch (k.Mode)
            {
            case SplineKnotMode::Linear:
                if (hasPrev)
                    handleIn[i] = (m_Knots[prevIdx].Position - k.Position) / 3.0;
                if (hasNext)
                    handleOut[i] = (m_Knots[nextIdx].Position - k.Position) / 3.0;
                break;

            case SplineKnotMode::AutoSmooth:
            {
                if (hasPrev && hasNext)
                {
                    const glm::dvec3 tangent = glm::dvec3(ComputeCatmullRomTangent(
                        m_Knots[prevIdx].Position, k.Position, m_Knots[nextIdx].Position));
                    const double dPrev = glm::length(k.Position - m_Knots[prevIdx].Position);
                    const double dNext = glm::length(m_Knots[nextIdx].Position - k.Position);
                    const double tLen = glm::length(tangent);
                    if (tLen > kEpsilon)
                    {
                        const glm::dvec3 dir = tangent / tLen;
                        // Scale Bezier handles to 1/3 of local chord length (smooth, bounded, zero loops).
                        handleIn[i] = -dir * (dPrev / 3.0);
                        handleOut[i] = dir * (dNext / 3.0);
                    }
                    else
                    {
                        handleIn[i] = (m_Knots[prevIdx].Position - k.Position) / 3.0;
                        handleOut[i] = (m_Knots[nextIdx].Position - k.Position) / 3.0;
                    }
                }
                else if (hasNext)
                {
                    handleOut[i] = (m_Knots[nextIdx].Position - k.Position) / 3.0;
                }
                else if (hasPrev)
                {
                    handleIn[i] = (m_Knots[prevIdx].Position - k.Position) / 3.0;
                }
                break;
            }

            case SplineKnotMode::BezierAligned:
            case SplineKnotMode::BezierBroken:
                handleIn[i] = glm::dvec3(k.TangentIn);
                handleOut[i] = glm::dvec3(k.TangentOut);
                break;
            }
        }

        m_Cache.Segments.resize(segCount);
        m_Cache.Samples.reserve(static_cast<size_t>(segCount) * (kSamplesPerSegment + 1));

        glm::dvec3 globalMin(std::numeric_limits<double>::max());
        glm::dvec3 globalMax(std::numeric_limits<double>::lowest());

        double runningDist = 0.0;
        glm::vec3 prevUp = DefaultUpVector();
        glm::vec3 prevTangent(0.0f, 0.0f, 1.0f);
        glm::dvec3 prevPos(0.0);
        bool hasPrevSample = false;

        for (uint32_t s = 0; s < segCount; ++s)
        {
            const uint32_t i0 = s;
            const uint32_t i1 = (s + 1) % knotCount;

            SegmentCache& seg = m_Cache.Segments[s];
            seg.P0 = m_Knots[i0].Position;
            seg.P3 = m_Knots[i1].Position;

            // If either endpoint is Linear, enforce straight-line segment handles for that side.
            seg.P1 = (m_Knots[i0].Mode == SplineKnotMode::Linear)
                         ? glm::mix(seg.P0, seg.P3, 1.0 / 3.0)
                         : (seg.P0 + handleOut[i0]);
            seg.P2 = (m_Knots[i1].Mode == SplineKnotMode::Linear)
                         ? glm::mix(seg.P0, seg.P3, 2.0 / 3.0)
                         : (seg.P3 + handleIn[i1]);

            seg.StartDistance = runningDist;
            seg.LutOffset = static_cast<uint32_t>(m_Cache.Samples.size());

            // Conservative Bezier convex-hull AABB (refined by samples below, convex hull guarantees containment).
            seg.BoundsMin = glm::min(glm::min(seg.P0, seg.P1), glm::min(seg.P2, seg.P3));
            seg.BoundsMax = glm::max(glm::max(seg.P0, seg.P1), glm::max(seg.P2, seg.P3));
            globalMin = glm::min(globalMin, seg.BoundsMin);
            globalMax = glm::max(globalMax, seg.BoundsMax);

            const glm::vec3 chordFallback = SafeNormalize(seg.P3 - seg.P0, glm::vec3(0.0f, 0.0f, 1.0f));
            double segDist = 0.0;

            for (uint32_t k = 0; k <= kSamplesPerSegment; ++k)
            {
                const double t = static_cast<double>(k) / static_cast<double>(kSamplesPerSegment);
                if (k > 0)
                {
                    const double tPrev = static_cast<double>(k - 1) / static_cast<double>(kSamplesPerSegment);
                    segDist += ComputeSegmentArcLength(seg.P0, seg.P1, seg.P2, seg.P3, tPrev, t);
                }

                LutSample sample;
                sample.T = static_cast<float>(t);
                sample.CumulativeDistance = runningDist + segDist;
                sample.Position = EvalBezierPos(seg.P0, seg.P1, seg.P2, seg.P3, t);
                sample.Tangent = SafeNormalize(EvalBezierDeriv1(seg.P0, seg.P1, seg.P2, seg.P3, t), chordFallback);

                if (!hasPrevSample)
                {
                    sample.RmfUp = OrthogonalUp(sample.Tangent, DefaultUpVector());
                    hasPrevSample = true;
                }
                else
                {
                    sample.RmfUp = TransportRmfUp(prevPos, prevTangent, prevUp, sample.Position, sample.Tangent);
                }

                prevPos = sample.Position;
                prevTangent = sample.Tangent;
                prevUp = sample.RmfUp;
                m_Cache.Samples.push_back(sample);
            }

            seg.Length = segDist;
            runningDist += segDist;
        }

        m_Cache.TotalLength = runningDist;
        m_Cache.Bounds.Min = globalMin;
        m_Cache.Bounds.Max = globalMax;
        m_Cache.Bounds.Valid = true;
    }

    double SplineCurve::GetTotalLength() const
    {
        EnsureCache();
        return m_Cache.TotalLength;
    }

    SplineBounds SplineCurve::GetBounds() const
    {
        EnsureCache();
        return m_Cache.Bounds;
    }

    SplineParam SplineCurve::DistanceToParam(double distance) const
    {
        EnsureCache();
        if (m_Cache.Segments.empty())
            return {};

        const double total = m_Cache.TotalLength;
        if (total <= kEpsilon)
            return { 0u, 0.0f };

        if (m_Closed)
        {
            distance = std::fmod(distance, total);
            if (distance < 0.0)
                distance += total;
        }
        else
        {
            if (distance <= 0.0)
                return { 0u, 0.0f };
            if (distance >= total)
                return { static_cast<uint32_t>(m_Cache.Segments.size() - 1), 1.0f };
        }

        // Binary search segment
        uint32_t lo = 0;
        uint32_t hi = static_cast<uint32_t>(m_Cache.Segments.size() - 1);
        while (lo < hi)
        {
            const uint32_t mid = lo + (hi - lo + 1) / 2;
            if (m_Cache.Segments[mid].StartDistance <= distance)
                lo = mid;
            else
                hi = mid - 1;
        }

        const SegmentCache& seg = m_Cache.Segments[lo];
        const uint32_t base = seg.LutOffset;

        // Binary search LUT sample within segment
        uint32_t sLo = 0;
        uint32_t sHi = kSamplesPerSegment;
        while (sLo + 1 < sHi)
        {
            const uint32_t sMid = (sLo + sHi) / 2;
            if (m_Cache.Samples[base + sMid].CumulativeDistance <= distance)
                sLo = sMid;
            else
                sHi = sMid;
        }

        const LutSample& a = m_Cache.Samples[base + sLo];
        const LutSample& b = m_Cache.Samples[base + sHi];
        const double span = b.CumulativeDistance - a.CumulativeDistance;
        if (span <= kEpsilon)
            return { lo, a.T };

        const double alpha = std::clamp((distance - a.CumulativeDistance) / span, 0.0, 1.0);
        double t = static_cast<double>(a.T) + alpha * static_cast<double>(b.T - a.T);

        // 2-step Newton refinement using Gauss-Legendre arc length for sub-millimeter precision.
        const double targetLocal = distance - a.CumulativeDistance;
        for (int iter = 0; iter < 2; ++iter)
        {
            const double curLen = ComputeSegmentArcLength(seg.P0, seg.P1, seg.P2, seg.P3, a.T, t);
            const double speed = glm::length(EvalBezierDeriv1(seg.P0, seg.P1, seg.P2, seg.P3, t));
            if (speed <= kEpsilon)
                break;
            t = std::clamp(t + (targetLocal - curLen) / speed, static_cast<double>(a.T), static_cast<double>(b.T));
        }

        return { lo, static_cast<float>(t) };
    }

    double SplineCurve::ParamToDistance(SplineParam param) const
    {
        EnsureCache();
        if (m_Cache.Segments.empty())
            return 0.0;
        const uint32_t segIdx = std::min(param.Segment, static_cast<uint32_t>(m_Cache.Segments.size() - 1));
        const double t = std::clamp(static_cast<double>(param.T), 0.0, 1.0);
        const SegmentCache& seg = m_Cache.Segments[segIdx];
        const double scaled = t * static_cast<double>(kSamplesPerSegment);
        const uint32_t idx = std::min(static_cast<uint32_t>(scaled), kSamplesPerSegment);
        const LutSample& baseSample = m_Cache.Samples[seg.LutOffset + idx];
        if (idx == kSamplesPerSegment)
            return baseSample.CumulativeDistance;
        return baseSample.CumulativeDistance + ComputeSegmentArcLength(seg.P0, seg.P1, seg.P2, seg.P3, baseSample.T, t);
    }

    glm::dvec3 SplineCurve::EvaluatePositionAtParam(SplineParam param) const
    {
        EnsureCache();
        if (m_Cache.Segments.empty())
            return m_Knots.empty() ? glm::dvec3(0.0) : m_Knots[0].Position;
        const uint32_t segIdx = std::min(param.Segment, static_cast<uint32_t>(m_Cache.Segments.size() - 1));
        const SegmentCache& seg = m_Cache.Segments[segIdx];
        return EvalBezierPos(seg.P0, seg.P1, seg.P2, seg.P3, std::clamp(static_cast<double>(param.T), 0.0, 1.0));
    }

    glm::dvec3 SplineCurve::EvaluateDerivativeAtParam(SplineParam param) const
    {
        EnsureCache();
        if (m_Cache.Segments.empty())
            return glm::dvec3(0.0, 0.0, 1.0);
        const uint32_t segIdx = std::min(param.Segment, static_cast<uint32_t>(m_Cache.Segments.size() - 1));
        const SegmentCache& seg = m_Cache.Segments[segIdx];
        return EvalBezierDeriv1(seg.P0, seg.P1, seg.P2, seg.P3, std::clamp(static_cast<double>(param.T), 0.0, 1.0));
    }

    glm::dvec3 SplineCurve::EvaluateSecondDerivativeAtParam(SplineParam param) const
    {
        EnsureCache();
        if (m_Cache.Segments.empty())
            return glm::dvec3(0.0);
        const uint32_t segIdx = std::min(param.Segment, static_cast<uint32_t>(m_Cache.Segments.size() - 1));
        const SegmentCache& seg = m_Cache.Segments[segIdx];
        return EvalBezierDeriv2(seg.P0, seg.P1, seg.P2, seg.P3, std::clamp(static_cast<double>(param.T), 0.0, 1.0));
    }

    glm::dvec3 SplineCurve::EvaluatePosition(double distance) const
    {
        return EvaluatePositionAtParam(DistanceToParam(distance));
    }

    glm::vec3 SplineCurve::EvaluateTangent(double distance) const
    {
        EnsureCache();
        if (m_Cache.Segments.empty())
            return m_Dimension == SplineDimension::PlaneXY ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);

        const SplineParam param = DistanceToParam(distance);
        const SegmentCache& seg = m_Cache.Segments[param.Segment];
        const glm::vec3 fallback = SafeNormalize(seg.P3 - seg.P0,
                                                 m_Dimension == SplineDimension::PlaneXY ? glm::vec3(1.0f, 0.0f, 0.0f)
                                                                                         : glm::vec3(0.0f, 0.0f, 1.0f));
        glm::vec3 tangent = SafeNormalize(EvalBezierDeriv1(seg.P0, seg.P1, seg.P2, seg.P3, param.T), fallback);
        if (m_Dimension == SplineDimension::PlaneXY)
            tangent = SafeNormalizeF(glm::vec3(tangent.x, tangent.y, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
        else if (m_Dimension == SplineDimension::PlaneXZ)
            tangent = SafeNormalizeF(glm::vec3(tangent.x, 0.0f, tangent.z), glm::vec3(0.0f, 0.0f, 1.0f));
        return tangent;
    }

    SplineFrame SplineCurve::EvaluateFrame(double distance) const
    {
        EnsureCache();
        SplineFrame frame;
        if (m_Cache.Segments.empty())
        {
            frame.Position = m_Knots.empty() ? glm::dvec3(0.0) : m_Knots[0].Position;
            frame.Up = DefaultUpVector();
            frame.Forward = m_Dimension == SplineDimension::PlaneXY ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
            frame.Right = SafeNormalizeF(glm::cross(frame.Forward, frame.Up), glm::vec3(1.0f, 0.0f, 0.0f));
            return frame;
        }

        const SplineParam param = DistanceToParam(distance);
        const SegmentCache& seg = m_Cache.Segments[param.Segment];
        const uint32_t knotCount = static_cast<uint32_t>(m_Knots.size());
        const SplineKnot& k0 = m_Knots[param.Segment];
        const SplineKnot& k1 = m_Knots[(param.Segment + 1) % knotCount];

        frame.Position = EvalBezierPos(seg.P0, seg.P1, seg.P2, seg.P3, param.T);
        frame.Forward = EvaluateTangent(distance);
        frame.Scale = glm::mix(k0.Scale, k1.Scale, param.T);

        glm::vec3 up = DefaultUpVector();
        if (m_Dimension == SplineDimension::PlaneXY || m_UpMode == SplineUpMode::PlaneNormal)
        {
            up = DefaultUpVector();
        }
        else if (m_UpMode == SplineUpMode::WorldUp)
        {
            up = OrthogonalUp(frame.Forward, DefaultUpVector());
        }
        else // ParallelTransport (RMF)
        {
            const float fIdx = param.T * static_cast<float>(kSamplesPerSegment);
            const uint32_t i0 = std::min(static_cast<uint32_t>(fIdx), kSamplesPerSegment - 1);
            const uint32_t i1 = i0 + 1;
            const float frac = std::clamp(fIdx - static_cast<float>(i0), 0.0f, 1.0f);
            const LutSample& s0 = m_Cache.Samples[seg.LutOffset + i0];
            const LutSample& s1 = m_Cache.Samples[seg.LutOffset + i1];
            const glm::vec3 blendedUp = SafeNormalizeF(glm::mix(s0.RmfUp, s1.RmfUp, frac), s0.RmfUp);
            up = OrthogonalUp(frame.Forward, blendedUp);
        }

        if (m_Dimension == SplineDimension::Space3D)
        {
            const float roll = glm::mix(k0.Roll, k1.Roll, param.T);
            up = OrthogonalUp(frame.Forward, RotateAroundAxis(up, frame.Forward, roll));
        }

        frame.Up = up;
        frame.Right = SafeNormalizeF(glm::cross(frame.Forward, frame.Up), glm::vec3(1.0f, 0.0f, 0.0f));
        // Re-orthogonalize Up in 3D to eliminate any accumulated float drift.
        if (m_Dimension == SplineDimension::Space3D)
            frame.Up = SafeNormalizeF(glm::cross(frame.Right, frame.Forward), frame.Up);
        return frame;
    }

    float SplineCurve::EvaluateCurvature(double distance) const
    {
        EnsureCache();
        if (m_Cache.Segments.empty())
            return 0.0f;
        const SplineParam param = DistanceToParam(distance);
        const glm::dvec3 d1 = EvaluateDerivativeAtParam(param);
        const glm::dvec3 d2 = EvaluateSecondDerivativeAtParam(param);
        const double speed = glm::length(d1);
        if (speed <= kEpsilon)
            return 0.0f;
        const double crossLen = glm::length(glm::cross(d1, d2));
        return static_cast<float>(crossLen / (speed * speed * speed));
    }

    float SplineCurve::EvaluateTurningRadius(double distance) const
    {
        const float k = EvaluateCurvature(distance);
        if (k <= 1e-7f)
            return FLT_MAX;
        return 1.0f / k;
    }

    float SplineCurve::EvaluateSlopeRadians(double distance) const
    {
        const glm::vec3 t = EvaluateTangent(distance);
        if (m_Dimension == SplineDimension::PlaneXY)
            return std::atan2(t.y, std::abs(t.x));
        if (m_Dimension == SplineDimension::PlaneXZ)
            return 0.0f;
        const float horiz = std::sqrt(t.x * t.x + t.z * t.z);
        return std::atan2(t.y, horiz);
    }

    SplineClosestHit SplineCurve::FindClosestPoint(const glm::dvec3& rawQuery) const
    {
        EnsureCache();
        SplineClosestHit best;
        if (m_Cache.Segments.empty())
        {
            if (!m_Knots.empty())
            {
                best.Position = m_Knots[0].Position;
                const glm::dvec3 d = rawQuery - best.Position;
                best.SqDistance = glm::dot(d, d);
            }
            return best;
        }

        glm::dvec3 query = rawQuery;
        if (m_Dimension == SplineDimension::PlaneXY)
            query.z = 0.0;
        else if (m_Dimension == SplineDimension::PlaneXZ)
            query.y = 0.0;

        best.SqDistance = std::numeric_limits<double>::max();

        // Coarse pass over segments with AABB pruning + LUT sample search.
        uint32_t bestSeg = 0;
        double bestT = 0.0;
        for (uint32_t s = 0; s < m_Cache.Segments.size(); ++s)
        {
            const SegmentCache& seg = m_Cache.Segments[s];
            if (PointToAabbSqDist(query, seg.BoundsMin, seg.BoundsMax) > best.SqDistance)
                continue;

            uint32_t localBestK = 0;
            double localBestSq = std::numeric_limits<double>::max();
            for (uint32_t k = 0; k <= kSamplesPerSegment; ++k)
            {
                const LutSample& sample = m_Cache.Samples[seg.LutOffset + k];
                const glm::dvec3 diff = sample.Position - query;
                const double sq = glm::dot(diff, diff);
                if (sq < localBestSq)
                {
                    localBestSq = sq;
                    localBestK = k;
                }
            }

            // Local Newton-Raphson refinement on f(t) = dot(P(t) - Q, P'(t)) = 0
            double t = static_cast<double>(localBestK) / static_cast<double>(kSamplesPerSegment);
            const double tMin = std::max(0.0, t - 1.0 / static_cast<double>(kSamplesPerSegment));
            const double tMax = std::min(1.0, t + 1.0 / static_cast<double>(kSamplesPerSegment));
            for (int iter = 0; iter < 5; ++iter)
            {
                const glm::dvec3 pos = EvalBezierPos(seg.P0, seg.P1, seg.P2, seg.P3, t);
                const glm::dvec3 d1 = EvalBezierDeriv1(seg.P0, seg.P1, seg.P2, seg.P3, t);
                const glm::dvec3 d2 = EvalBezierDeriv2(seg.P0, seg.P1, seg.P2, seg.P3, t);
                const glm::dvec3 diff = pos - query;
                const double f = glm::dot(diff, d1);
                const double df = glm::dot(d1, d1) + glm::dot(diff, d2);
                if (std::abs(df) <= kEpsilon)
                    break;
                const double nextT = std::clamp(t - f / df, tMin, tMax);
                if (std::abs(nextT - t) < 1e-7)
                {
                    t = nextT;
                    break;
                }
                t = nextT;
            }

            const glm::dvec3 refinedPos = EvalBezierPos(seg.P0, seg.P1, seg.P2, seg.P3, t);
            const glm::dvec3 diff = refinedPos - query;
            const double sq = glm::dot(diff, diff);
            if (sq < best.SqDistance)
            {
                best.SqDistance = sq;
                best.Position = refinedPos;
                bestSeg = s;
                bestT = t;
            }
        }

        best.Param = { bestSeg, static_cast<float>(bestT) };
        best.Distance = ParamToDistance(best.Param);
        return best;
    }

    void SplineCurve::GetSegmentBezier(uint32_t segmentIndex, glm::dvec3& p0, glm::dvec3& p1,
                                       glm::dvec3& p2, glm::dvec3& p3) const
    {
        EnsureCache();
        if (segmentIndex >= m_Cache.Segments.size())
            return;
        const SegmentCache& seg = m_Cache.Segments[segmentIndex];
        p0 = seg.P0;
        p1 = seg.P1;
        p2 = seg.P2;
        p3 = seg.P3;
    }

    std::pair<SplineCurve, SplineCurve> SplineCurve::SubdivideAt(double distance) const
    {
        EnsureCache();
        SplineCurve first;
        SplineCurve second;
        first.SetDimension(m_Dimension);
        first.SetUpMode(m_UpMode);
        second.SetDimension(m_Dimension);
        second.SetUpMode(m_UpMode);

        const uint32_t segCount = static_cast<uint32_t>(m_Cache.Segments.size());
        if (segCount == 0)
            return { *this, second };

        const SplineParam param = DistanceToParam(distance);
        const uint32_t splitSeg = param.Segment;
        const double t = std::clamp(static_cast<double>(param.T), 0.0, 1.0);
        const uint32_t knotCount = static_cast<uint32_t>(m_Knots.size());

        // Bake explicit Bezier handles for every segment so splitting preserves exact curve shape regardless of original knot modes.
        auto makeExplicitKnot = [&](uint32_t knotIdx, const glm::dvec3& inHandle, const glm::dvec3& outHandle) -> SplineKnot
        {
            SplineKnot k = m_Knots[knotIdx % knotCount];
            k.Mode = SplineKnotMode::BezierBroken;
            k.TangentIn = glm::vec3(inHandle);
            k.TangentOut = glm::vec3(outHandle);
            return k;
        };

        // De Casteljau split of segment `splitSeg` at parameter `t`:
        const SegmentCache& seg = m_Cache.Segments[splitSeg];
        const glm::dvec3 q0 = glm::mix(seg.P0, seg.P1, t);
        const glm::dvec3 q1 = glm::mix(seg.P1, seg.P2, t);
        const glm::dvec3 q2 = glm::mix(seg.P2, seg.P3, t);
        const glm::dvec3 r0 = glm::mix(q0, q1, t);
        const glm::dvec3 r1 = glm::mix(q1, q2, t);
        const glm::dvec3 midPos = glm::mix(r0, r1, t);

        const SplineKnot& sk0 = m_Knots[splitSeg];
        const SplineKnot& sk1 = m_Knots[(splitSeg + 1) % knotCount];
        SplineKnot splitKnot;
        splitKnot.Position = midPos;
        splitKnot.TangentIn = glm::vec3(r0 - midPos);
        splitKnot.TangentOut = glm::vec3(r1 - midPos);
        splitKnot.Scale = glm::mix(sk0.Scale, sk1.Scale, static_cast<float>(t));
        splitKnot.Roll = glm::mix(sk0.Roll, sk1.Roll, static_cast<float>(t));
        splitKnot.Mode = SplineKnotMode::BezierAligned;
        splitKnot.UserFlags = sk0.UserFlags;

        // Build `first` curve: segments [0 .. splitSeg] ending at `splitKnot`.
        for (uint32_t i = 0; i <= splitSeg; ++i)
        {
            const glm::dvec3 inH = (i > 0) ? (m_Cache.Segments[i - 1].P2 - m_Cache.Segments[i - 1].P3) : glm::dvec3(0.0);
            const glm::dvec3 outH = (i == splitSeg) ? (q0 - seg.P0) : (m_Cache.Segments[i].P1 - m_Cache.Segments[i].P0);
            first.AddKnot(makeExplicitKnot(i, inH, outH));
        }
        {
            SplineKnot endFirst = splitKnot;
            endFirst.TangentOut = glm::vec3(0.0f);
            first.AddKnot(endFirst);
        }

        // Build `second` curve: starting at `splitKnot`, segments [splitSeg .. segCount - 1].
        {
            SplineKnot startSecond = splitKnot;
            startSecond.TangentIn = glm::vec3(0.0f);
            second.AddKnot(startSecond);
        }
        for (uint32_t s = splitSeg; s < segCount; ++s)
        {
            const uint32_t nextKnotIdx = (s + 1) % knotCount;
            const glm::dvec3 inH = (s == splitSeg) ? (q2 - seg.P3) : (m_Cache.Segments[s].P2 - m_Cache.Segments[s].P3);
            const glm::dvec3 outH = (s + 1 < segCount) ? (m_Cache.Segments[s + 1].P1 - m_Cache.Segments[s + 1].P0) : glm::dvec3(0.0);
            second.AddKnot(makeExplicitKnot(nextKnotIdx, inH, outH));
        }

        return { std::move(first), std::move(second) };
    }

    std::vector<SplineSample> SplineCurve::SamplePolyline(double maxChordError, double maxStepLength) const
    {
        EnsureCache();
        std::vector<SplineSample> result;
        if (m_Cache.Segments.empty())
            return result;

        const double total = m_Cache.TotalLength;
        const double errLimit = std::max(maxChordError, 1e-4);

        auto pushSample = [&](double dist)
        {
            result.push_back({ dist, EvaluateFrame(dist) });
        };

        pushSample(0.0);

        // Adaptive recursive chord subdivision per segment (depth-limited to avoid runaway on cusps).
        auto subdivide = [&](auto&& self, double d0, const glm::dvec3& p0,
                             double d1, const glm::dvec3& p1, int depth) -> void
        {
            const double span = d1 - d0;
            if (span <= 1e-6)
                return;
            const double dm = 0.5 * (d0 + d1);
            const glm::dvec3 pm = EvaluatePosition(dm);
            const glm::dvec3 lineMid = 0.5 * (p0 + p1);
            const double chordErr = glm::length(pm - lineMid);
            const bool tooLong = (maxStepLength > 0.0 && span > maxStepLength);
            if ((chordErr > errLimit || tooLong) && depth < 10)
            {
                self(self, d0, p0, dm, pm, depth + 1);
                self(self, dm, pm, d1, p1, depth + 1);
            }
            else
            {
                pushSample(d1);
            }
        };

        for (const SegmentCache& seg : m_Cache.Segments)
        {
            const double d0 = seg.StartDistance;
            const double d1 = seg.StartDistance + seg.Length;
            subdivide(subdivide, d0, seg.P0, d1, seg.P3, 0);
        }

        if (!result.empty() && std::abs(result.back().Distance - total) > 1e-5)
            pushSample(total);
        return result;
    }

    SplineCurve SplineCurve::BuildLine(const glm::dvec3& p0, const glm::dvec3& p1,
                                       SplineDimension dim, SplineUpMode upMode)
    {
        SplineCurve curve;
        curve.SetDimension(dim);
        curve.SetUpMode(upMode);
        SplineKnot k0;
        k0.Position = p0;
        k0.Mode = SplineKnotMode::Linear;
        SplineKnot k1;
        k1.Position = p1;
        k1.Mode = SplineKnotMode::Linear;
        curve.AddKnot(k0);
        curve.AddKnot(k1);
        return curve;
    }

    SplineCurve SplineCurve::BuildSmoothConnect(const glm::dvec3& p0, const glm::vec3& dir0,
                                                const glm::dvec3& p1, const glm::vec3& dir1,
                                                SplineDimension dim, SplineUpMode upMode, float handleScale)
    {
        SplineCurve curve;
        curve.SetDimension(dim);
        curve.SetUpMode(upMode);

        const glm::dvec3 chord = p1 - p0;
        const double chordLen = glm::length(chord);
        const glm::vec3 fallback = SafeNormalize(chord, glm::vec3(0.0f, 0.0f, 1.0f));
        const glm::vec3 d0 = SafeNormalizeF(dir0, fallback);
        const glm::vec3 d1 = SafeNormalizeF(dir1, fallback);
        const float hLen = static_cast<float>(chordLen) * std::clamp(handleScale, 0.05f, 0.65f);

        SplineKnot k0;
        k0.Position = p0;
        k0.Mode = SplineKnotMode::BezierBroken;
        k0.TangentIn = -d0 * hLen;
        k0.TangentOut = d0 * hLen;

        SplineKnot k1;
        k1.Position = p1;
        k1.Mode = SplineKnotMode::BezierBroken;
        k1.TangentIn = -d1 * hLen;
        k1.TangentOut = d1 * hLen;

        curve.AddKnot(k0);
        curve.AddKnot(k1);
        return curve;
    }

    SplineCurve SplineCurve::BuildParallelOffset(const SplineCurve& base, double lateralOffset, double sampleStep)
    {
        SplineCurve out;
        out.SetDimension(base.GetDimension());
        out.SetUpMode(base.GetUpMode());
        out.SetClosed(base.IsClosed());

        const double total = base.GetTotalLength();
        if (!base.IsValid() || total <= kEpsilon)
            return out;

        const double step = sampleStep > 0.0 ? sampleStep : std::max(total / 16.0, 1e-2);
        const auto samples = base.SamplePolyline(std::max(std::abs(lateralOffset) * 0.01, 0.05), step);
        if (samples.size() < 2)
            return out;

        const size_t count = base.IsClosed() ? samples.size() - 1 : samples.size();
        for (size_t i = 0; i < count; ++i)
        {
            SplineKnot k;
            k.Position = samples[i].Frame.Position + glm::dvec3(samples[i].Frame.Right) * lateralOffset;
            k.Mode = SplineKnotMode::AutoSmooth;
            k.Scale = samples[i].Frame.Scale;
            out.AddKnot(k);
        }
        return out;
    }
}
