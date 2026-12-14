#include "CameraProxyMesh.h"

#include <cmath>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Renderer/DynamicMesh.h"

namespace Nox
{
    namespace
    {
        using Section = DynamicMeshes::Section;

        void PushVertex(Section& s, const glm::vec3& pos, const glm::vec3& n)
        {
            s.Positions.push_back(pos);
            s.Normals.push_back(glm::length(n) > 1e-6f ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f));
            s.UVs.push_back({ 0.0f, 0.0f });
        }

        // Emits a flat-shaded quad guaranteed CCW against `expectedNormal`.
        void AddFlatQuad(Section& s, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d,
                         const glm::vec3& expectedNormal)
        {
            glm::vec3 n = glm::cross(b - a, c - a);
            const float nLen = glm::length(n);
            if (nLen < 1e-7f)
                return;
            n /= nLen;

            const bool flip = glm::dot(n, expectedNormal) < 0.0f;
            if (flip)
                n = -n;

            const uint32_t base = static_cast<uint32_t>(s.Positions.size());
            PushVertex(s, a, n);
            PushVertex(s, flip ? d : b, n);
            PushVertex(s, c, n);
            PushVertex(s, flip ? b : d, n);

            s.Indices.push_back(base + 0);
            s.Indices.push_back(base + 1);
            s.Indices.push_back(base + 2);
            s.Indices.push_back(base + 0);
            s.Indices.push_back(base + 2);
            s.Indices.push_back(base + 3);
        }

        // Smooth-edged chamfered box (beveled octagonal profile along Z with beveled front/rear caps).
        void AddChamferedBox(Section& s, const glm::vec3& minP, const glm::vec3& maxP, float bevel)
        {
            const glm::vec3 center = (minP + maxP) * 0.5f;
            const glm::vec3 half = (maxP - minP) * 0.5f;
            const float b = std::min({ bevel, half.x * 0.45f, half.y * 0.45f, half.z * 0.45f });

            // 8-point chamfered XY profile in CCW order (looking from +Z)
            const float x0 = half.x - b, x1 = half.x;
            const float y0 = half.y - b, y1 = half.y;
            const glm::vec2 prof[8] = {
                {  x0, -y1 }, {  x1, -y0 }, {  x1,  y0 }, {  x0,  y1 },
                { -x0,  y1 }, { -x1,  y0 }, { -x1, -y0 }, { -x0, -y1 }
            };

            const float zVals[4] = { minP.z, minP.z + b, maxP.z - b, maxP.z };
            const float zScale[4] = { 1.0f - b / std::max(half.x, 1e-4f), 1.0f, 1.0f, 1.0f - b / std::max(half.x, 1e-4f) };
            const float yScale[4] = { 1.0f - b / std::max(half.y, 1e-4f), 1.0f, 1.0f, 1.0f - b / std::max(half.y, 1e-4f) };

            auto ringPt = [&](int rz, int i) -> glm::vec3
            {
                return { center.x + prof[i].x * zScale[rz], center.y + prof[i].y * yScale[rz], zVals[rz] };
            };

            // Side and bevel bands between consecutive Z rings
            for (int rz = 0; rz < 3; ++rz)
            {
                for (int i = 0; i < 8; ++i)
                {
                    const int j = (i + 1) % 8;
                    const glm::vec3 a = ringPt(rz, i);
                    const glm::vec3 bPt = ringPt(rz, j);
                    const glm::vec3 c = ringPt(rz + 1, j);
                    const glm::vec3 d = ringPt(rz + 1, i);
                    const glm::vec3 mid = (a + bPt + c + d) * 0.25f;
                    AddFlatQuad(s, a, bPt, c, d, glm::normalize(mid - center));
                }
            }

            // Front (-Z) and Rear (+Z) octagonal caps
            auto addCap = [&](int rz, float zDir)
            {
                const glm::vec3 capCenter(center.x, center.y, zVals[rz]);
                const glm::vec3 capN(0.0f, 0.0f, zDir);
                const uint32_t cIdx = static_cast<uint32_t>(s.Positions.size());
                PushVertex(s, capCenter, capN);
                for (int i = 0; i < 8; ++i)
                    PushVertex(s, ringPt(rz, i), capN);
                for (int i = 0; i < 8; ++i)
                {
                    const uint32_t v1 = cIdx + 1 + static_cast<uint32_t>(i);
                    const uint32_t v2 = cIdx + 1 + static_cast<uint32_t>((i + 1) % 8);
                    if (zDir > 0.0f)
                    {
                        s.Indices.push_back(cIdx);
                        s.Indices.push_back(v1);
                        s.Indices.push_back(v2);
                    }
                    else
                    {
                        s.Indices.push_back(cIdx);
                        s.Indices.push_back(v2);
                        s.Indices.push_back(v1);
                    }
                }
            };
            addCap(0, -1.0f);
            addCap(3, +1.0f);
        }

        // Smooth lathe revolved around an arbitrary axis (for lens barrels, focus rings, film reels, viewfinder, rods).
        struct LatheRing
        {
            float Axial;  // coordinate along `axis`
            float Radius; // radius perpendicular to `axis`
        };

        void AddLathe(Section& s, const glm::vec3& origin, const glm::vec3& axisIn, const glm::vec3& uIn,
                      const std::vector<LatheRing>& rings, int segments, bool capStart = true, bool capEnd = true)
        {
            if (rings.size() < 2 || segments < 3)
                return;
            const glm::vec3 axis = glm::normalize(axisIn);
            const glm::vec3 u = glm::normalize(uIn - axis * glm::dot(uIn, axis));
            const glm::vec3 v = glm::normalize(glm::cross(axis, u));

            // Emit crisp smooth-curved bands between consecutive profile rings (hard crease when radius jumps sharply).
            for (size_t r = 0; r + 1 < rings.size(); ++r)
            {
                const float z0 = rings[r].Axial;
                const float r0 = rings[r].Radius;
                const float z1 = rings[r + 1].Axial;
                const float r1 = rings[r + 1].Radius;
                const float dz = z1 - z0;
                const float dr = r1 - r0;
                if (std::abs(dz) < 1e-6f && std::abs(dr) < 1e-6f)
                    continue;

                const uint32_t base = static_cast<uint32_t>(s.Positions.size());
                // Outward normal in (radial, axial) plane: perpendicular to tangent (dr, dz) pointing outward (+r when dz > 0)
                const float signAxial = (dz >= 0.0f) ? 1.0f : -1.0f;
                const float nRad = std::abs(dz);
                const float nAx = -dr * signAxial;
                const float nLen = std::hypot(nRad, nAx);
                const float nr = (nLen > 1e-6f) ? (nRad / nLen) : 1.0f;
                const float na = (nLen > 1e-6f) ? (nAx / nLen) : 0.0f;

                for (int i = 0; i <= segments; ++i)
                {
                    const float a = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(segments);
                    const glm::vec3 radDir = u * std::cos(a) + v * std::sin(a);
                    const glm::vec3 normal = glm::normalize(radDir * nr + axis * na);
                    PushVertex(s, origin + axis * z0 + radDir * r0, normal);
                    PushVertex(s, origin + axis * z1 + radDir * r1, normal);
                }

                for (int i = 0; i < segments; ++i)
                {
                    const uint32_t i00 = base + static_cast<uint32_t>(i * 2);
                    const uint32_t i01 = i00 + 1;
                    const uint32_t i10 = i00 + 2;
                    const uint32_t i11 = i00 + 3;

                    // Verify winding against vertex normal
                    const glm::vec3& p0 = s.Positions[i00];
                    const glm::vec3& p1 = s.Positions[i10];
                    const glm::vec3& p2 = s.Positions[i11];
                    const bool ccw = glm::dot(glm::cross(p1 - p0, p2 - p0), s.Normals[i00]) >= 0.0f;
                    if (ccw)
                    {
                        s.Indices.insert(s.Indices.end(), { i00, i10, i11, i00, i11, i01 });
                    }
                    else
                    {
                        s.Indices.insert(s.Indices.end(), { i00, i11, i10, i00, i01, i11 });
                    }
                }
            }

            auto addDiskCap = [&](float axial, float radius, float dirSign)
            {
                if (radius <= 1e-5f)
                    return;
                const glm::vec3 capCenter = origin + axis * axial;
                const glm::vec3 capN = axis * dirSign;
                const uint32_t cIdx = static_cast<uint32_t>(s.Positions.size());
                PushVertex(s, capCenter, capN);
                for (int i = 0; i < segments; ++i)
                {
                    const float a = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(segments);
                    PushVertex(s, capCenter + (u * std::cos(a) + v * std::sin(a)) * radius, capN);
                }
                for (int i = 0; i < segments; ++i)
                {
                    const uint32_t v1 = cIdx + 1 + static_cast<uint32_t>(i);
                    const uint32_t v2 = cIdx + 1 + static_cast<uint32_t>((i + 1) % segments);
                    const bool ccw = glm::dot(glm::cross(s.Positions[v1] - capCenter, s.Positions[v2] - capCenter), capN) >= 0.0f;
                    if (ccw)
                        s.Indices.insert(s.Indices.end(), { cIdx, v1, v2 });
                    else
                        s.Indices.insert(s.Indices.end(), { cIdx, v2, v1 });
                }
            };

            const float dir = (rings.back().Axial >= rings.front().Axial) ? 1.0f : -1.0f;
            if (capStart)
                addDiskCap(rings.front().Axial, rings.front().Radius, -dir);
            if (capEnd)
                addDiskCap(rings.back().Axial, rings.back().Radius, dir);
        }

        // Flared hollow cinema matte box hood (with real outer walls, inner light-baffle walls, and front rim).
        void AddHollowMatteBox(Section& s, float zFront, float zBack,
                               float frontHalfW, float frontHalfH,
                               float backHalfW, float backHalfH, float wallThick)
        {
            const glm::vec3 fOut[4] = {
                { -frontHalfW, -frontHalfH, zFront }, {  frontHalfW, -frontHalfH, zFront },
                {  frontHalfW,  frontHalfH, zFront }, { -frontHalfW,  frontHalfH, zFront }
            };
            const glm::vec3 bOut[4] = {
                { -backHalfW, -backHalfH, zBack }, {  backHalfW, -backHalfH, zBack },
                {  backHalfW,  backHalfH, zBack }, { -backHalfW,  backHalfH, zBack }
            };
            const float fInW = frontHalfW - wallThick, fInH = frontHalfH - wallThick;
            const float bInW = backHalfW - wallThick,  bInH = backHalfH - wallThick;
            const glm::vec3 fIn[4] = {
                { -fInW, -fInH, zFront }, {  fInW, -fInH, zFront },
                {  fInW,  fInH, zFront }, { -fInW,  fInH, zFront }
            };
            const glm::vec3 bIn[4] = {
                { -bInW, -bInH, zBack }, {  bInW, -bInH, zBack },
                {  bInW,  bInH, zBack }, { -bInW,  bInH, zBack }
            };
            const glm::vec3 outHints[4] = { { 0, -1, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { -1, 0, 0 } };

            for (int i = 0; i < 4; ++i)
            {
                const int j = (i + 1) % 4;
                AddFlatQuad(s, fOut[i], fOut[j], bOut[j], bOut[i], outHints[i]);
                AddFlatQuad(s, fIn[j], fIn[i], bIn[i], bIn[j], -outHints[i]);
                AddFlatQuad(s, fOut[i], fIn[i], fIn[j], fOut[j], { 0, 0, -1 });
                AddFlatQuad(s, bOut[j], bIn[j], bIn[i], bOut[i], { 0, 0,  1 });
            }
        }

        // Smooth convex glass dome facing -Z inside the telephoto lens.
        void AddLensGlassDome(Section& s, const glm::vec3& baseCenter, float radius, float domeDepth, int segs, int rings)
        {
            const uint32_t apexIdx = static_cast<uint32_t>(s.Positions.size());
            PushVertex(s, baseCenter + glm::vec3(0.0f, 0.0f, -domeDepth), glm::vec3(0.0f, 0.0f, -1.0f));

            for (int r = 1; r <= rings; ++r)
            {
                const float phi = (glm::half_pi<float>() * 0.65f) * (static_cast<float>(r) / static_cast<float>(rings));
                const float ringR = radius * (std::sin(phi) / std::sin(glm::half_pi<float>() * 0.65f));
                const float zOff = -domeDepth * (std::cos(phi) - std::cos(glm::half_pi<float>() * 0.65f))
                                   / (1.0f - std::cos(glm::half_pi<float>() * 0.65f));
                for (int i = 0; i < segs; ++i)
                {
                    const float a = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(segs);
                    const glm::vec3 pos = baseCenter + glm::vec3(std::cos(a) * ringR, std::sin(a) * ringR, zOff);
                    const glm::vec3 n = glm::normalize(glm::vec3(std::cos(a) * std::sin(phi), std::sin(a) * std::sin(phi), -std::cos(phi)));
                    PushVertex(s, pos, n);
                }
            }

            // Apex fan
            for (int i = 0; i < segs; ++i)
            {
                const uint32_t v1 = apexIdx + 1 + static_cast<uint32_t>(i);
                const uint32_t v2 = apexIdx + 1 + static_cast<uint32_t>((i + 1) % segs);
                const bool ccw = glm::dot(glm::cross(s.Positions[v1] - s.Positions[apexIdx], s.Positions[v2] - s.Positions[apexIdx]),
                                          glm::vec3(0, 0, -1)) >= 0.0f;
                if (ccw)
                    s.Indices.insert(s.Indices.end(), { apexIdx, v1, v2 });
                else
                    s.Indices.insert(s.Indices.end(), { apexIdx, v2, v1 });
            }

            // Ring quads
            for (int r = 1; r < rings; ++r)
            {
                const uint32_t row0 = apexIdx + 1 + static_cast<uint32_t>((r - 1) * segs);
                const uint32_t row1 = apexIdx + 1 + static_cast<uint32_t>(r * segs);
                for (int i = 0; i < segs; ++i)
                {
                    const uint32_t nI = static_cast<uint32_t>((i + 1) % segs);
                    const uint32_t a = row0 + static_cast<uint32_t>(i);
                    const uint32_t b = row0 + nI;
                    const uint32_t c = row1 + nI;
                    const uint32_t d = row1 + static_cast<uint32_t>(i);
                    const bool ccw = glm::dot(glm::cross(s.Positions[b] - s.Positions[a], s.Positions[c] - s.Positions[a]), s.Normals[a]) >= 0.0f;
                    if (ccw)
                        s.Indices.insert(s.Indices.end(), { a, b, c, a, c, d });
                    else
                        s.Indices.insert(s.Indices.end(), { a, c, b, a, d, c });
                }
            }
        }
    }

    AssetHandle CreateStudioCameraProxyMesh()
    {
        const AssetHandle handle = DynamicMeshes::Create();
        if (handle == 0)
            return 0;

        const float m = WorldUnits::FromMeters(1.0f);

        // 5 PBR material sections
        std::vector<Section> sections(5);

        // 0: UE5 CineCamera / concept-art dark matte charcoal-graphite body & film magazines (linear RGB, sRGB ~#26282D)
        sections[0].Material.Name = "StudioCamera_Chassis";
        sections[0].Material.BaseColorFactor = { 0.020f, 0.021f, 0.025f, 1.0f };
        sections[0].Material.MetallicFactor = 0.25f;
        sections[0].Material.RoughnessFactor = 0.44f;

        // 1: Dark brushed gunmetal hardware (lens barrel, reel hubs, 15mm rods, dovetail plate; sRGB ~#42464E)
        sections[1].Material.Name = "StudioCamera_Metal";
        sections[1].Material.BaseColorFactor = { 0.058f, 0.062f, 0.070f, 1.0f };
        sections[1].Material.MetallicFactor = 0.78f;
        sections[1].Material.RoughnessFactor = 0.30f;

        // 2: Deep matte near-black rubber matte box, focus/zoom grips, rear battery & eyecup (sRGB ~#17181B)
        sections[2].Material.Name = "StudioCamera_Rubber";
        sections[2].Material.BaseColorFactor = { 0.008f, 0.0085f, 0.010f, 1.0f };
        sections[2].Material.MetallicFactor = 0.04f;
        sections[2].Material.RoughnessFactor = 0.78f;

        // 3: Deep dark obsidian optical glass dome
        sections[3].Material.Name = "StudioCamera_Glass";
        sections[3].Material.BaseColorFactor = { 0.003f, 0.005f, 0.009f, 1.0f };
        sections[3].Material.MetallicFactor = 0.18f;
        sections[3].Material.RoughnessFactor = 0.05f;

        // 4: Crisp pure red REC tally LED
        sections[4].Material.Name = "StudioCamera_Tally";
        sections[4].Material.BaseColorFactor = { 0.65f, 0.008f, 0.008f, 1.0f };
        sections[4].Material.MetallicFactor = 0.05f;
        sections[4].Material.RoughnessFactor = 0.20f;
        sections[4].Material.EmissiveFactor = { 0.78f, 0.006f, 0.006f };
        sections[4].Material.emissiveStrength = 1.0f;

        Section& chassis = sections[0];
        Section& metal   = sections[1];
        Section& rubber  = sections[2];
        Section& glass   = sections[3];
        Section& tally   = sections[4];

        // --- 1. Main Chamfered Cinema Camera Body (Z: +0.22 m .. +0.49 m) ---
        AddChamferedBox(chassis, glm::vec3(-0.095f, -0.082f, 0.22f) * m, glm::vec3(0.095f, 0.092f, 0.49f) * m, 0.018f * m);
        // Front lens-mount collar housing
        AddChamferedBox(chassis, glm::vec3(-0.078f, -0.068f, 0.20f) * m, glm::vec3(0.078f, 0.072f, 0.225f) * m, 0.012f * m);
        // Rear V-mount battery pack
        AddChamferedBox(rubber,  glm::vec3(-0.072f, -0.066f, 0.49f) * m, glm::vec3(0.072f, 0.070f, 0.555f) * m, 0.012f * m);
        // Bottom cinema dovetail tripod baseplate
        AddChamferedBox(metal,   glm::vec3(-0.088f, -0.106f, 0.21f) * m, glm::vec3(0.088f, -0.080f, 0.47f) * m, 0.008f * m);

        // --- 2. Iconic Twin Studio Film Magazines / Reels on top (UE5 cine-camera silhouette) ---
        auto addFilmMagazine = [&](float zCenter)
        {
            const glm::vec3 drumCenter(0.0f, 0.172f * m, zCenter * m);
            // Outer beveled film reel drum (axis along +X)
            const std::vector<LatheRing> drumRings = {
                { -0.032f * m, 0.078f * m },
                { -0.028f * m, 0.088f * m },
                {  0.028f * m, 0.088f * m },
                {  0.032f * m, 0.078f * m }
            };
            AddLathe(chassis, drumCenter, { 1, 0, 0 }, { 0, 1, 0 }, drumRings, 32, true, true);

            // Recessed chrome center hubs + decorative metal trim rings on both sides of the reel
            const std::vector<LatheRing> hubRings = {
                { -0.038f * m, 0.022f * m },
                { -0.034f * m, 0.028f * m },
                {  0.034f * m, 0.028f * m },
                {  0.038f * m, 0.022f * m }
            };
            AddLathe(metal, drumCenter, { 1, 0, 0 }, { 0, 1, 0 }, hubRings, 24, true, true);

            // Subtle raised metallic outer flange ring
            const std::vector<LatheRing> rimL = {
                { -0.035f * m, 0.056f * m },
                { -0.032f * m, 0.062f * m }
            };
            const std::vector<LatheRing> rimR = {
                {  0.032f * m, 0.062f * m },
                {  0.035f * m, 0.056f * m }
            };
            AddLathe(metal, drumCenter, { 1, 0, 0 }, { 0, 1, 0 }, rimL, 28, false, false);
            AddLathe(metal, drumCenter, { 1, 0, 0 }, { 0, 1, 0 }, rimR, 28, false, false);
        };
        addFilmMagazine(0.275f);
        addFilmMagazine(0.445f);
        // Magazine bridge pedestal joining both reels cleanly to the camera top
        AddChamferedBox(chassis, glm::vec3(-0.028f, 0.088f, 0.255f) * m, glm::vec3(0.028f, 0.135f, 0.465f) * m, 0.008f * m);

        // --- 3. Lathe-Turned Multi-Ring Cinema Telephoto Lens (Z: +0.085 m .. +0.205 m) ---
        const std::vector<LatheRing> metalLens = {
            { 0.205f * m, 0.066f * m }, // PL mount flange
            { 0.195f * m, 0.066f * m },
            { 0.192f * m, 0.056f * m }, // rear barrel
            { 0.168f * m, 0.056f * m },
            { 0.164f * m, 0.062f * m }, // chrome focus gear ring
            { 0.152f * m, 0.062f * m },
            { 0.149f * m, 0.058f * m }, // mid barrel
            { 0.118f * m, 0.062f * m }, // tapered front barrel
            { 0.090f * m, 0.068f * m }, // front filter thread ring
            { 0.082f * m, 0.065f * m }
        };
        AddLathe(metal, { 0, 0, 0 }, { 0, 0, 1 }, { 1, 0, 0 }, metalLens, 32, true, true);

        // Matte knurled rubber zoom & focus grip sleeves around the lens barrel
        const std::vector<LatheRing> rubberGrip1 = {
            { 0.146f * m, 0.0625f * m },
            { 0.143f * m, 0.0655f * m },
            { 0.124f * m, 0.0655f * m },
            { 0.121f * m, 0.0625f * m }
        };
        AddLathe(rubber, { 0, 0, 0 }, { 0, 0, 1 }, { 1, 0, 0 }, rubberGrip1, 32, false, false);

        const std::vector<LatheRing> rubberGrip2 = {
            { 0.190f * m, 0.059f * m },
            { 0.187f * m, 0.062f * m },
            { 0.172f * m, 0.062f * m },
            { 0.169f * m, 0.059f * m }
        };
        AddLathe(rubber, { 0, 0, 0 }, { 0, 0, 1 }, { 1, 0, 0 }, rubberGrip2, 32, false, false);

        // Convex coated front optical lens glass element facing -Z
        AddLensGlassDome(glass, glm::vec3(0.0f, 0.0f, 0.084f * m), 0.058f * m, 0.016f * m, 28, 8);

        // --- 4. Hollow Flared Cinema Matte Box + Top French Flag Visor (Z: +0.02 m .. +0.095 m) ---
        AddHollowMatteBox(rubber, 0.022f * m, 0.096f * m, 0.112f * m, 0.082f * m, 0.074f * m, 0.068f * m, 0.008f * m);
        // Angled top French Flag sunshade hinged over the matte box
        {
            const glm::vec3 p0(-0.112f * m, 0.082f * m, 0.022f * m);
            const glm::vec3 p1( 0.112f * m, 0.082f * m, 0.022f * m);
            const glm::vec3 p2( 0.118f * m, 0.112f * m, 0.002f * m);
            const glm::vec3 p3(-0.118f * m, 0.112f * m, 0.002f * m);
            const glm::vec3 t(0.0f, 0.005f * m, 0.004f * m);
            AddFlatQuad(rubber, p0 + t, p1 + t, p2 + t, p3 + t, { 0,  1,  0.3f });
            AddFlatQuad(rubber, p0, p3, p2, p1, { 0, -1, -0.3f });
            AddFlatQuad(rubber, p3, p3 + t, p2 + t, p2, { 0, 0.3f, -1 });
        }

        // --- 5. Dual 15 mm Stainless-Steel Matte-Box Support Rods ---
        for (float sx : { -0.042f, 0.042f })
        {
            const std::vector<LatheRing> rod = {
                { 0.045f * m, 0.008f * m },
                { 0.230f * m, 0.008f * m }
            };
            AddLathe(metal, glm::vec3(sx * m, -0.078f * m, 0.0f), { 0, 0, 1 }, { 1, 0, 0 }, rod, 14, true, true);
        }

        // --- 6. Left-Side Operator Optical Viewfinder & Flared Rubber Eyecup ---
        const std::vector<LatheRing> vfMount = {
            { -0.095f * m, 0.014f * m },
            { -0.145f * m, 0.014f * m }
        };
        AddLathe(metal, glm::vec3(0.0f, 0.042f * m, 0.30f * m), { 1, 0, 0 }, { 0, 1, 0 }, vfMount, 16, true, true);

        const std::vector<LatheRing> vfBarrel = {
            { 0.28f * m, 0.022f * m },
            { 0.42f * m, 0.022f * m },
            { 0.43f * m, 0.026f * m },
            { 0.46f * m, 0.026f * m }
        };
        AddLathe(chassis, glm::vec3(-0.145f * m, 0.042f * m, 0.0f), { 0, 0, 1 }, { 1, 0, 0 }, vfBarrel, 20, true, true);

        const std::vector<LatheRing> vfEyecup = {
            { 0.46f * m, 0.025f * m },
            { 0.50f * m, 0.036f * m },
            { 0.51f * m, 0.034f * m }
        };
        AddLathe(rubber, glm::vec3(-0.145f * m, 0.042f * m, 0.0f), { 0, 0, 1 }, { 1, 0, 0 }, vfEyecup, 20, false, true);

        // --- 7. Subtle Red Emissive REC Tally Indicator LED on Front Brow ---
        AddChamferedBox(tally, glm::vec3(-0.016f, 0.072f, 0.212f) * m, glm::vec3(0.016f, 0.084f, 0.222f) * m, 0.002f * m);

        if (!DynamicMeshes::SetSections(handle, sections))
        {
            DynamicMeshes::Destroy(handle);
            return 0;
        }
        return handle;
    }
}
