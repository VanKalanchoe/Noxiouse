#include "NoxCore/Spline/SplineMeshBuilder.h"

#include <algorithm>
#include <cmath>
#include <limits>

#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/euler_angles.hpp>

namespace Nox
{
    namespace
    {
        constexpr float kTwoPi = 6.28318530717958647692f;

        // Decomposes a source mesh vertex into (forward, right, up) scalars according to the chosen ForwardAxis.
        // SplineCurve defines Right = cross(Forward, Up), so cross(Right, Up) = -Forward (det([Right, Up, Forward]) = -1).
        // Each mapping below has det = -1 so the composite transform (v -> outRight*R + outUp*U + outForward*F)
        // has det = +1 (orientation-preserving: CCW triangles remain CCW and normals stay outward!).
        void ExtractAxisCoords(const glm::vec3& v, SplineForwardAxis axis, float& outForward, float& outRight, float& outUp)
        {
            switch (axis)
            {
            case SplineForwardAxis::PosZ: outForward =  v.z; outRight = -v.x; outUp =  v.y; break;
            case SplineForwardAxis::NegZ: outForward = -v.z; outRight =  v.x; outUp =  v.y; break;
            case SplineForwardAxis::PosX: outForward =  v.x; outRight =  v.z; outUp =  v.y; break;
            case SplineForwardAxis::NegX: outForward = -v.x; outRight = -v.z; outUp =  v.y; break;
            case SplineForwardAxis::PosY: outForward =  v.y; outRight =  v.x; outUp =  v.z; break;
            case SplineForwardAxis::NegY: outForward = -v.y; outRight =  v.x; outUp = -v.z; break;
            }
        }

        // Rotates frame (Right, Up) by `rollRad` around Forward.
        void ApplyRoll(const SplineFrame& frame, float rollRad, glm::vec3& outRight, glm::vec3& outUp)
        {
            if (std::abs(rollRad) < 1e-6f)
            {
                outRight = frame.Right;
                outUp = frame.Up;
                return;
            }
            const float c = std::cos(rollRad);
            const float s = std::sin(rollRad);
            outRight = frame.Right * c + frame.Up * s;
            outUp    = -frame.Right * s + frame.Up * c;
        }

        // Builds a smooth Euler (XYZ) rotation from an orthonormal spline frame (+Z = Forward, -X = Right, +Y = Up; det = +1).
        glm::vec3 FrameToEulerRadians(const glm::vec3& right, const glm::vec3& up, const glm::vec3& forward, const glm::vec3& localEulerDeg)
        {
            const glm::mat3 basis(-right, up, forward);
            glm::quat q = glm::quat_cast(basis);
            if (glm::length(localEulerDeg) > 1e-5f)
                q = q * glm::quat(glm::radians(localEulerDeg));
            return glm::eulerAngles(glm::normalize(q));
        }

        void ResolveSpan(const SplineCurve& curve, float startDist, float endDist, double& outStart, double& outEnd)
        {
            const double totalLen = curve.GetTotalLength();
            outStart = std::clamp(static_cast<double>(startDist), 0.0, totalLen);
            outEnd = (endDist <= 0.0f) ? totalLen : std::clamp(static_cast<double>(endDist), outStart, totalLen);
        }

        void AddQuad(std::vector<uint32_t>& indices, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
        {
            indices.push_back(a);
            indices.push_back(b);
            indices.push_back(c);
            indices.push_back(a);
            indices.push_back(c);
            indices.push_back(d);
        }
    }

    void SplineMeshBuilder::MeasureForwardExtent(const std::vector<glm::vec3>& positions, SplineForwardAxis axis, float& min, float& max)
    {
        for (const glm::vec3& p : positions)
        {
            float f = 0.0f, r = 0.0f, u = 0.0f;
            ExtractAxisCoords(p, axis, f, r, u);
            min = std::min(min, f);
            max = std::max(max, f);
        }
    }

    SplineMeshBuildResult SplineMeshBuilder::DeformSubmeshAlongSpline(
        const SplineCurve& curve,
        const SplineSourceSubmesh& source,
        const SplineMeshDeformParams& params)
    {
        SplineMeshBuildResult out;
        out.MaterialIndex = source.MaterialIndex;

        if (!curve.IsValid() || source.Positions.empty() || source.Indices.size() < 3 || (source.Indices.size() % 3) != 0)
            return out;

        double spanStart = 0.0, spanEnd = 0.0;
        ResolveSpan(curve, params.StartDistance, params.EndDistance, spanStart, spanEnd);
        const double spanLen = spanEnd - spanStart;
        if (spanLen <= 1e-4)
            return out;

        // The source's extent along the forward axis: the whole mesh's when the caller gave it, else this submesh's.
        float minF = params.SourceForwardMin;
        float maxF = params.SourceForwardMax;
        if (maxF <= minF)
        {
            minF = std::numeric_limits<float>::max();
            maxF = std::numeric_limits<float>::lowest();
            MeasureForwardExtent(source.Positions, params.ForwardAxis, minF, maxF);
        }
        const float srcLen = maxF - minF;
        if (srcLen <= 1e-5f)
            return out;

        uint32_t repeatCount = 1;
        out.WantedRepeatCount = 1;
        if (params.TileMode == SplineMeshTileMode::Repeat)
        {
            const uint32_t maxRep = std::max<uint32_t>(1u, params.MaxRepeatCount);
            const double wanted = std::clamp(std::round(spanLen / static_cast<double>(srcLen)), 1.0, static_cast<double>(std::numeric_limits<uint32_t>::max()));
            out.WantedRepeatCount = static_cast<uint32_t>(wanted);
            repeatCount = std::min(out.WantedRepeatCount, maxRep);
        }
        out.RepeatCount = repeatCount;

        const double tileLen = spanLen / static_cast<double>(repeatCount);
        const size_t srcVertCount = source.Positions.size();
        const size_t srcIdxCount = source.Indices.size();
        const bool hasNormals = source.Normals.size() == srcVertCount;
        const bool hasUVs = source.UVs.size() == srcVertCount;
        const bool hasColors = source.Colors.size() == srcVertCount;

        out.Positions.reserve(srcVertCount * repeatCount);
        if (hasNormals) out.Normals.reserve(srcVertCount * repeatCount);
        if (hasUVs)     out.UVs.reserve(srcVertCount * repeatCount);
        if (hasColors)  out.Colors.reserve(srcVertCount * repeatCount);
        out.Indices.reserve(srcIdxCount * repeatCount);

        const float scaleR = (std::abs(params.CrossSectionScale.x) > 1e-5f) ? params.CrossSectionScale.x : 1.0f;
        const float scaleU = (std::abs(params.CrossSectionScale.y) > 1e-5f) ? params.CrossSectionScale.y : 1.0f;
        const float invScaleR = 1.0f / scaleR;
        const float invScaleU = 1.0f / scaleU;
        const float forwardScale = static_cast<float>(tileLen / static_cast<double>(srcLen));
        const float invForwardScale = (forwardScale > 1e-5f) ? (1.0f / forwardScale) : 1.0f;
        const float rollStartRad = glm::radians(params.RollStartDegrees);
        const float rollEndRad = glm::radians(params.RollEndDegrees);

        for (uint32_t rep = 0; rep < repeatCount; ++rep)
        {
            const uint32_t baseVert = static_cast<uint32_t>(out.Positions.size());
            const double repStartDist = spanStart + tileLen * static_cast<double>(rep);

            for (size_t v = 0; v < srcVertCount; ++v)
            {
                float f = 0.0f, r = 0.0f, u = 0.0f;
                ExtractAxisCoords(source.Positions[v], params.ForwardAxis, f, r, u);

                const double localT = std::clamp(static_cast<double>(f - minF) / static_cast<double>(srcLen), 0.0, 1.0);
                const double dist = std::clamp(repStartDist + localT * tileLen, 0.0, curve.GetTotalLength());
                const float spanAlpha = static_cast<float>((dist - spanStart) / spanLen);

                const SplineFrame frame = curve.EvaluateFrame(dist);
                const float roll = glm::mix(rollStartRad, rollEndRad, spanAlpha);
                glm::vec3 right, up;
                ApplyRoll(frame, roll, right, up);

                const glm::dvec3 deformedPos = frame.Position
                    + glm::dvec3(right) * static_cast<double>(r * scaleR)
                    + glm::dvec3(up)    * static_cast<double>(u * scaleU);
                out.Positions.push_back(glm::vec3(deformedPos));

                if (hasNormals)
                {
                    float nf = 0.0f, nr = 0.0f, nu = 0.0f;
                    ExtractAxisCoords(source.Normals[v], params.ForwardAxis, nf, nr, nu);
                    glm::vec3 n = frame.Forward * (nf * invForwardScale) + right * (nr * invScaleR) + up * (nu * invScaleU);
                    const float nLen = glm::length(n);
                    out.Normals.push_back(nLen > 1e-6f ? (n / nLen) : up);
                }

                if (hasUVs)
                {
                    glm::vec2 uv = source.UVs[v];
                    uv.x *= params.UvScale.x;
                    uv.y *= params.UvScale.y;
                    out.UVs.push_back(uv);
                }

                if (hasColors)
                    out.Colors.push_back(source.Colors[v]);
            }

            for (uint32_t idx : source.Indices)
                out.Indices.push_back(baseVert + idx);
        }

        return out;
    }

    SplineMeshBuildResult SplineMeshBuilder::BuildProceduralProfile(
        const SplineCurve& curve,
        const SplineProfileParams& params)
    {
        SplineMeshBuildResult out;
        if (!curve.IsValid())
            return out;

        double spanStart = 0.0, spanEnd = 0.0;
        ResolveSpan(curve, params.StartDistance, params.EndDistance, spanStart, spanEnd);
        const double spanLen = spanEnd - spanStart;
        if (spanLen <= 1e-4)
            return out;

        const double maxErr = std::max(0.05, static_cast<double>(params.MaxError));
        const double maxSeg = std::max(1.0, static_cast<double>(params.MaxSegmentLength));

        // Sample full curve adaptively, then slice to [spanStart, spanEnd] so endpoints match exact span distances.
        std::vector<SplineSample> allSamples = curve.SamplePolyline(maxErr, maxSeg);
        std::vector<SplineSample> rings;
        rings.reserve(allSamples.size() + 2);

        const auto makeSample = [&](double dist) -> SplineSample
        {
            SplineSample s;
            s.Distance = dist;
            s.Frame = curve.EvaluateFrame(dist);
            return s;
        };

        rings.push_back(makeSample(spanStart));
        for (const SplineSample& s : allSamples)
        {
            if (s.Distance > spanStart + 1e-3 && s.Distance < spanEnd - 1e-3)
                rings.push_back(s);
        }
        rings.push_back(makeSample(spanEnd));
        if (rings.size() < 2)
            return out;

        const float halfW = std::max(0.01f, params.Width * 0.5f);
        const float halfH = std::max(0.01f, params.Height * 0.5f);
        const float rollStartRad = glm::radians(params.RollStartDegrees);
        const float rollEndRad = glm::radians(params.RollEndDegrees);
        const float uvVScale = params.UvScale.y / std::max(1.0f, params.Width);

        if (params.Kind == SplineProfileKind::Ribbon)
        {
            const size_t ringCount = rings.size();
            out.Positions.reserve(ringCount * 2);
            out.Normals.reserve(ringCount * 2);
            out.UVs.reserve(ringCount * 2);
            out.Indices.reserve((ringCount - 1) * 6);

            for (size_t i = 0; i < ringCount; ++i)
            {
                const float alpha = static_cast<float>((rings[i].Distance - spanStart) / spanLen);
                const float roll = glm::mix(rollStartRad, rollEndRad, alpha);
                glm::vec3 right, up;
                ApplyRoll(rings[i].Frame, roll, right, up);

                const float vCoord = static_cast<float>(rings[i].Distance - spanStart) * uvVScale;
                const glm::vec3 pL = glm::vec3(rings[i].Frame.Position) - right * halfW;
                const glm::vec3 pR = glm::vec3(rings[i].Frame.Position) + right * halfW;

                out.Positions.push_back(pL);
                out.Positions.push_back(pR);
                out.Normals.push_back(up);
                out.Normals.push_back(up);
                out.UVs.push_back({ 0.0f, vCoord });
                out.UVs.push_back({ params.UvScale.x, vCoord });

                if (i > 0)
                {
                    const uint32_t prev = static_cast<uint32_t>((i - 1) * 2);
                    const uint32_t curr = static_cast<uint32_t>(i * 2);
                    // Winding: CCW when viewed from +up (cross(Right, Forward) == +Up)
                    AddQuad(out.Indices, prev, prev + 1, curr + 1, curr);
                }
            }
            return out;
        }

        if (params.Kind == SplineProfileKind::Tube)
        {
            const uint32_t segs = std::clamp<uint32_t>(params.RadialSegments, 3u, 64u);
            const uint32_t stride = segs + 1;
            const size_t ringCount = rings.size();
            out.Positions.reserve(ringCount * stride + (params.CapEnds ? (segs + 1) * 2 : 0));
            out.Normals.reserve(out.Positions.capacity());
            out.UVs.reserve(out.Positions.capacity());
            out.Indices.reserve((ringCount - 1) * segs * 6 + (params.CapEnds ? segs * 6 : 0));

            for (size_t i = 0; i < ringCount; ++i)
            {
                const float alpha = static_cast<float>((rings[i].Distance - spanStart) / spanLen);
                const float roll = glm::mix(rollStartRad, rollEndRad, alpha);
                glm::vec3 right, up;
                ApplyRoll(rings[i].Frame, roll, right, up);
                const glm::vec3 center = glm::vec3(rings[i].Frame.Position);
                const float vCoord = static_cast<float>(rings[i].Distance - spanStart) * uvVScale;

                for (uint32_t s = 0; s <= segs; ++s)
                {
                    const float uFrac = static_cast<float>(s) / static_cast<float>(segs);
                    const float theta = uFrac * kTwoPi;
                    const float cs = std::cos(theta);
                    const float sn = std::sin(theta);

                    const glm::vec3 pos = center + right * (cs * halfW) + up * (sn * halfH);
                    glm::vec3 norm = right * (cs / halfW) + up * (sn / halfH);
                    const float nLen = glm::length(norm);
                    norm = (nLen > 1e-6f) ? (norm / nLen) : up;

                    out.Positions.push_back(pos);
                    out.Normals.push_back(norm);
                    out.UVs.push_back({ uFrac * params.UvScale.x, vCoord });
                }

                if (i > 0)
                {
                    const uint32_t prev = static_cast<uint32_t>((i - 1) * stride);
                    const uint32_t curr = static_cast<uint32_t>(i * stride);
                    for (uint32_t s = 0; s < segs; ++s)
                        AddQuad(out.Indices, prev + s, curr + s, curr + s + 1, prev + s + 1);
                }
            }

            if (params.CapEnds && !curve.IsClosed())
            {
                auto addCap = [&](const SplineSample& sample, float roll, bool isStart)
                {
                    glm::vec3 right, up;
                    ApplyRoll(sample.Frame, roll, right, up);
                    const glm::vec3 center = glm::vec3(sample.Frame.Position);
                    const glm::vec3 capNormal = isStart ? -sample.Frame.Forward : sample.Frame.Forward;

                    const uint32_t centerIdx = static_cast<uint32_t>(out.Positions.size());
                    out.Positions.push_back(center);
                    out.Normals.push_back(capNormal);
                    out.UVs.push_back({ 0.5f, 0.5f });

                    for (uint32_t s = 0; s < segs; ++s)
                    {
                        const float theta = (static_cast<float>(s) / static_cast<float>(segs)) * kTwoPi;
                        const float cs = std::cos(theta);
                        const float sn = std::sin(theta);
                        out.Positions.push_back(center + right * (cs * halfW) + up * (sn * halfH));
                        out.Normals.push_back(capNormal);
                        out.UVs.push_back({ 0.5f + 0.5f * cs, 0.5f + 0.5f * sn });
                    }

                    for (uint32_t s = 0; s < segs; ++s)
                    {
                        const uint32_t a = centerIdx + 1 + s;
                        const uint32_t b = centerIdx + 1 + ((s + 1) % segs);
                        if (isStart)
                        {
                            out.Indices.push_back(centerIdx);
                            out.Indices.push_back(a);
                            out.Indices.push_back(b);
                        }
                        else
                        {
                            out.Indices.push_back(centerIdx);
                            out.Indices.push_back(b);
                            out.Indices.push_back(a);
                        }
                    }
                };
                addCap(rings.front(), rollStartRad, true);
                addCap(rings.back(), rollEndRad, false);
            }
            return out;
        }

        // Box profile: 4 crisp hard-edged faces (top, bottom, left, right) + optional end caps.
        {
            struct FaceDef
            {
                glm::vec2 C0, C1; // In (halfW, halfH) units
                glm::vec2 Normal; // In (Right, Up) basis
            };
            const FaceDef faces[4] = {
                { { -1.0f,  1.0f }, {  1.0f,  1.0f }, {  0.0f,  1.0f } }, // Top (+Up)
                { {  1.0f, -1.0f }, { -1.0f, -1.0f }, {  0.0f, -1.0f } }, // Bottom (-Up)
                { {  1.0f,  1.0f }, {  1.0f, -1.0f }, {  1.0f,  0.0f } }, // Right (+Right)
                { { -1.0f, -1.0f }, { -1.0f,  1.0f }, { -1.0f,  0.0f } }, // Left (-Right)
            };

            const size_t ringCount = rings.size();
            out.Positions.reserve(ringCount * 8 + 8);
            out.Normals.reserve(ringCount * 8 + 8);
            out.UVs.reserve(ringCount * 8 + 8);
            out.Indices.reserve((ringCount - 1) * 4 * 6 + 12);

            for (const FaceDef& face : faces)
            {
                const uint32_t base = static_cast<uint32_t>(out.Positions.size());
                for (size_t i = 0; i < ringCount; ++i)
                {
                    const float alpha = static_cast<float>((rings[i].Distance - spanStart) / spanLen);
                    const float roll = glm::mix(rollStartRad, rollEndRad, alpha);
                    glm::vec3 right, up;
                    ApplyRoll(rings[i].Frame, roll, right, up);
                    const glm::vec3 center = glm::vec3(rings[i].Frame.Position);
                    const glm::vec3 normal = glm::normalize(right * face.Normal.x + up * face.Normal.y);
                    const float vCoord = static_cast<float>(rings[i].Distance - spanStart) * uvVScale;

                    const glm::vec3 p0 = center + right * (face.C0.x * halfW) + up * (face.C0.y * halfH);
                    const glm::vec3 p1 = center + right * (face.C1.x * halfW) + up * (face.C1.y * halfH);

                    out.Positions.push_back(p0);
                    out.Positions.push_back(p1);
                    out.Normals.push_back(normal);
                    out.Normals.push_back(normal);
                    out.UVs.push_back({ 0.0f, vCoord });
                    out.UVs.push_back({ params.UvScale.x, vCoord });

                    if (i > 0)
                    {
                        const uint32_t prev = base + static_cast<uint32_t>((i - 1) * 2);
                        const uint32_t curr = base + static_cast<uint32_t>(i * 2);
                        // Winding: CCW outward matching face.Normal (cross(Right, Forward) == +Up)
                        AddQuad(out.Indices, prev, prev + 1, curr + 1, curr);
                    }
                }
            }

            if (params.CapEnds && !curve.IsClosed())
            {
                auto addBoxCap = [&](const SplineSample& sample, float roll, bool isStart)
                {
                    glm::vec3 right, up;
                    ApplyRoll(sample.Frame, roll, right, up);
                    const glm::vec3 center = glm::vec3(sample.Frame.Position);
                    const glm::vec3 normal = isStart ? -sample.Frame.Forward : sample.Frame.Forward;
                    const uint32_t base = static_cast<uint32_t>(out.Positions.size());

                    out.Positions.push_back(center - right * halfW - up * halfH);
                    out.Positions.push_back(center + right * halfW - up * halfH);
                    out.Positions.push_back(center + right * halfW + up * halfH);
                    out.Positions.push_back(center - right * halfW + up * halfH);
                    for (int k = 0; k < 4; ++k) out.Normals.push_back(normal);
                    out.UVs.push_back({ 0.0f, 0.0f });
                    out.UVs.push_back({ 1.0f, 0.0f });
                    out.UVs.push_back({ 1.0f, 1.0f });
                    out.UVs.push_back({ 0.0f, 1.0f });

                    if (isStart)
                        AddQuad(out.Indices, base + 0, base + 1, base + 2, base + 3);
                    else
                        AddQuad(out.Indices, base + 0, base + 3, base + 2, base + 1);
                };
                addBoxCap(rings.front(), rollStartRad, true);
                addBoxCap(rings.back(), rollEndRad, false);
            }
            return out;
        }
    }

    std::vector<glm::vec2> SplineMeshBuilder::BuildCollider2DPoints(
        const SplineCurve& curve,
        float maxError,
        float maxSegmentLength,
        const glm::vec2& scale,
        bool isLoop,
        glm::vec2* outGhostStart,
        glm::vec2* outGhostEnd)
    {
        std::vector<glm::vec2> pts;
        if (!curve.IsValid())
            return pts;

        const double err = std::max(0.05, static_cast<double>(maxError));
        const double maxSeg = std::max(1.0, static_cast<double>(maxSegmentLength));
        const std::vector<SplineSample> samples = curve.SamplePolyline(err, maxSeg);
        if (samples.size() < 2)
            return pts;

        const bool useXZ = (curve.GetDimension() == SplineDimension::PlaneXZ);
        auto project = [&](const glm::dvec3& p) -> glm::vec2
        {
            return useXZ
                ? glm::vec2(static_cast<float>(p.x) * scale.x, static_cast<float>(p.z) * scale.y)
                : glm::vec2(static_cast<float>(p.x) * scale.x, static_cast<float>(p.y) * scale.y);
        };

        pts.reserve(samples.size());
        constexpr float kMinDistSq = 1e-2f; // Safe above Box2D linear slop
        for (const SplineSample& s : samples)
        {
            const glm::vec2 p = project(s.Frame.Position);
            if (pts.empty() || glm::dot(p - pts.back(), p - pts.back()) > kMinDistSq)
                pts.push_back(p);
        }

        // For loops, drop the closing duplicate vertex if it coincides with pts.front().
        if (isLoop && pts.size() >= 2)
        {
            const glm::vec2 diff = pts.back() - pts.front();
            if (glm::dot(diff, diff) <= kMinDistSq)
                pts.pop_back();
        }

        const size_t minPts = isLoop ? 3u : 2u;
        if (pts.size() < minPts)
        {
            pts.clear();
            return pts;
        }

        // Compute valid extrapolated ghost vertices for open Box2D chains (distance must exceed B2_LINEAR_SLOP).
        if (!isLoop)
        {
            const glm::vec2 dStart = pts[1] - pts[0];
            const float lenStart = glm::length(dStart);
            const glm::vec2 dirStart = (lenStart > 1e-5f) ? (dStart / lenStart) : glm::vec2(1.0f, 0.0f);

            const glm::vec2 dEnd = pts[pts.size() - 1] - pts[pts.size() - 2];
            const float lenEnd = glm::length(dEnd);
            const glm::vec2 dirEnd = (lenEnd > 1e-5f) ? (dEnd / lenEnd) : glm::vec2(1.0f, 0.0f);

            if (outGhostStart) *outGhostStart = pts.front() - dirStart * std::max(1.0f, lenStart * 0.25f);
            if (outGhostEnd)   *outGhostEnd   = pts.back()  + dirEnd   * std::max(1.0f, lenEnd   * 0.25f);
        }

        return pts;
    }

    std::vector<SplineInstanceTransform> SplineMeshBuilder::EvaluateInstances(
        const SplineCurve& curve,
        const SplineInstanceParams& params)
    {
        std::vector<SplineInstanceTransform> out;
        if (!curve.IsValid())
            return out;

        const double totalLen = curve.GetTotalLength();
        const double startD = std::clamp(static_cast<double>(params.StartOffset), 0.0, totalLen);
        const double endD = std::clamp(totalLen - static_cast<double>(std::max(0.0f, params.EndOffset)), startD, totalLen);
        const double span = endD - startD;
        if (span <= 1e-4)
            return out;

        const uint32_t maxCount = std::max<uint32_t>(1u, params.MaxInstances);
        uint32_t count = 0;
        if (params.Count > 0)
        {
            count = std::min(params.Count, maxCount);
        }
        else
        {
            const double spacing = std::max(1.0, static_cast<double>(params.Spacing));
            count = static_cast<uint32_t>(std::floor(span / spacing)) + (curve.IsClosed() ? 0u : 1u);
            count = std::clamp<uint32_t>(count, 1u, maxCount);
        }

        out.reserve(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            double dist = startD;
            if (params.Count > 0)
            {
                if (curve.IsClosed())
                    dist = startD + (span * static_cast<double>(i)) / static_cast<double>(count);
                else if (count > 1)
                    dist = startD + (span * static_cast<double>(i)) / static_cast<double>(count - 1);
            }
            else
            {
                dist = std::min(endD, startD + static_cast<double>(i) * std::max(1.0, static_cast<double>(params.Spacing)));
            }

            const SplineFrame frame = curve.EvaluateFrame(dist);
            SplineInstanceTransform item;
            item.DistanceAlongSpline = dist;
            item.Position = frame.Position
                + glm::dvec3(frame.Right)   * static_cast<double>(params.LocalOffset.x)
                + glm::dvec3(frame.Up)      * static_cast<double>(params.LocalOffset.y)
                + glm::dvec3(frame.Forward) * static_cast<double>(params.LocalOffset.z);
            item.RotationEulerRadians = params.AlignToSpline
                ? FrameToEulerRadians(frame.Right, frame.Up, frame.Forward, params.LocalRotationDegrees)
                : glm::radians(params.LocalRotationDegrees);
            item.Scale = params.InstanceScale;
            out.push_back(item);
        }

        return out;
    }
}
