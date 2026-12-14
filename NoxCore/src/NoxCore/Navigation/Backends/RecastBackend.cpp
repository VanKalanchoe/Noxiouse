#include "NoxCore/Navigation/Backends/RecastBackend.h"

#if defined(ZSTD_DLL_IMPORT) && (ZSTD_DLL_IMPORT == 1)
#error "ZSTD_DLL_IMPORT is defined: NoxCore links zstd statically (NoxCore/vendors/zstd)"
#endif
#include "../../../../vendors/zstd/lib/zstd.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include <Recast.h>

namespace Nox::NavBackend
{
    int ZstdTileCacheCompressor::maxCompressedSize(const int bufferSize)
    {
        return static_cast<int>(ZSTD_compressBound(static_cast<size_t>(std::max(bufferSize, 0))));
    }

    dtStatus ZstdTileCacheCompressor::compress(
        const unsigned char* buffer, const int bufferSize,
        unsigned char* compressed, const int maxCompressedSize, int* compressedSize)
    {
        if (!buffer || !compressed || !compressedSize || bufferSize < 0 || maxCompressedSize < 0)
            return DT_FAILURE | DT_INVALID_PARAM;

        const size_t res = ZSTD_compress(compressed, static_cast<size_t>(maxCompressedSize),
                                         buffer, static_cast<size_t>(bufferSize), 1);
        if (ZSTD_isError(res))
            return DT_FAILURE;
        *compressedSize = static_cast<int>(res);
        return DT_SUCCESS;
    }

    dtStatus ZstdTileCacheCompressor::decompress(
        const unsigned char* compressed, const int compressedSize,
        unsigned char* buffer, const int maxBufferSize, int* bufferSize)
    {
        if (!compressed || !buffer || !bufferSize || compressedSize < 0 || maxBufferSize < 0)
            return DT_FAILURE | DT_INVALID_PARAM;

        const size_t res = ZSTD_decompress(buffer, static_cast<size_t>(maxBufferSize),
                                           compressed, static_cast<size_t>(compressedSize));
        if (ZSTD_isError(res))
            return DT_FAILURE;
        *bufferSize = static_cast<int>(res);
        return DT_SUCCESS;
    }

    void NoxTileCacheMeshProcess::process(dtNavMeshCreateParams* params, unsigned char* polyAreas, unsigned short* polyFlags)
    {
        for (int i = 0; i < params->polyCount; ++i)
        {
            if (polyAreas[i] == DT_TILECACHE_WALKABLE_AREA)
                polyAreas[i] = kNavAreaWalkable;

            if (polyAreas[i] != kNavAreaNull)
                polyFlags[i] = kNavFlagWalk;
            else
                polyFlags[i] = 0;
        }

        if (!m_Links.Radii.empty())
        {
            params->offMeshConVerts = m_Links.Verts.data();
            params->offMeshConRad = m_Links.Radii.data();
            params->offMeshConFlags = m_Links.Flags.data();
            params->offMeshConAreas = m_Links.Areas.data();
            params->offMeshConDir = m_Links.Dirs.data();
            params->offMeshConUserID = m_Links.UserIds.data();
            params->offMeshConCount = static_cast<int>(m_Links.Radii.size());
        }
    }

    LocalMesh3D PrepareLocalMesh3D(
        const NavInputGeometry3D& input,
        const glm::dvec3& originWorld,
        float worldUnitsPerMeter)
    {
        LocalMesh3D out;
        const double invScale = 1.0 / std::max(static_cast<double>(worldUnitsPerMeter), 1e-6);

        out.Verts.resize(input.Positions.size() * 3);
        float minB[3] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
        float maxB[3] = { std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest() };

        for (size_t i = 0; i < input.Positions.size(); ++i)
        {
            const glm::dvec3 rel = (input.Positions[i] - originWorld) * invScale;
            const float x = static_cast<float>(rel.x);
            const float y = static_cast<float>(rel.y);
            const float z = static_cast<float>(rel.z);
            out.Verts[i * 3 + 0] = x;
            out.Verts[i * 3 + 1] = y;
            out.Verts[i * 3 + 2] = z;
            minB[0] = std::min(minB[0], x);
            minB[1] = std::min(minB[1], y);
            minB[2] = std::min(minB[2], z);
            maxB[0] = std::max(maxB[0], x);
            maxB[1] = std::max(maxB[1], y);
            maxB[2] = std::max(maxB[2], z);
        }

        out.Tris.resize(input.Indices.size());
        for (size_t i = 0; i < input.Indices.size(); ++i)
            out.Tris[i] = static_cast<int>(input.Indices[i]);

        out.TriangleAreas = input.TriangleAreas;

        const bool hasExplicitBounds = (input.BoundsMax.x > input.BoundsMin.x) &&
                                       (input.BoundsMax.y > input.BoundsMin.y) &&
                                       (input.BoundsMax.z > input.BoundsMin.z);
        if (hasExplicitBounds)
        {
            const glm::dvec3 relMin = (input.BoundsMin - originWorld) * invScale;
            const glm::dvec3 relMax = (input.BoundsMax - originWorld) * invScale;
            out.BoundsMin[0] = static_cast<float>(relMin.x);
            out.BoundsMin[1] = static_cast<float>(relMin.y);
            out.BoundsMin[2] = static_cast<float>(relMin.z);
            out.BoundsMax[0] = static_cast<float>(relMax.x);
            out.BoundsMax[1] = static_cast<float>(relMax.y);
            out.BoundsMax[2] = static_cast<float>(relMax.z);
        }
        else if (!input.Positions.empty())
        {
            for (int k = 0; k < 3; ++k)
            {
                out.BoundsMin[k] = minB[k];
                out.BoundsMax[k] = maxB[k];
            }
        }

        out.Modifiers.reserve(input.AreaModifiers.size());
        for (const NavAreaBoxModifier& mod : input.AreaModifiers)
        {
            LocalMesh3D::LocalBoxModifier lm{};
            const glm::dvec3 rMin = (mod.Min - originWorld) * invScale;
            const glm::dvec3 rMax = (mod.Max - originWorld) * invScale;
            lm.Min[0] = static_cast<float>(std::min(rMin.x, rMax.x));
            lm.Min[1] = static_cast<float>(std::min(rMin.y, rMax.y));
            lm.Min[2] = static_cast<float>(std::min(rMin.z, rMax.z));
            lm.Max[0] = static_cast<float>(std::max(rMin.x, rMax.x));
            lm.Max[1] = static_cast<float>(std::max(rMin.y, rMax.y));
            lm.Max[2] = static_cast<float>(std::max(rMin.z, rMax.z));
            lm.AreaId = mod.AreaId;
            out.Modifiers.push_back(lm);
        }

        return out;
    }

    std::vector<CompressedTileLayer> BuildTileCacheLayers3D(
        const LocalMesh3D& mesh,
        const NavAgentProfile& profile,
        int32_t tx,
        int32_t ty,
        const float gridOrigin[3],
        dtTileCacheCompressor& compressor)
    {
        std::vector<CompressedTileLayer> result;
        if (mesh.Verts.empty() || mesh.Tris.size() < 3)
            return result;

        const float cs = std::max(profile.CellSizeMeters, 0.05f);
        const float ch = std::max(profile.CellHeightMeters, 0.05f);
        const int tileCells = std::max(8, static_cast<int>(std::round(profile.TileSizeMeters / cs)));
        const float tileWorldSize = static_cast<float>(tileCells) * cs;

        rcConfig cfg{};
        cfg.cs = cs;
        cfg.ch = ch;
        cfg.walkableSlopeAngle = std::clamp(profile.MaxSlopeDegrees, 1.0f, 89.0f);
        cfg.walkableHeight = std::max(1, static_cast<int>(std::ceil(profile.HeightMeters / ch)));
        cfg.walkableClimb = std::max(0, static_cast<int>(std::floor(profile.MaxClimbMeters / ch)));
        cfg.walkableRadius = std::max(0, static_cast<int>(std::ceil(profile.RadiusMeters / cs)));
        cfg.maxEdgeLen = std::max(1, static_cast<int>(std::round(12.0f / cs)));
        cfg.maxSimplificationError = 1.3f;
        cfg.minRegionArea = 8 * 8;
        cfg.mergeRegionArea = 20 * 20;
        cfg.maxVertsPerPoly = DT_VERTS_PER_POLYGON;
        cfg.tileSize = tileCells;
        cfg.borderSize = cfg.walkableRadius + 3;
        cfg.width = cfg.tileSize + cfg.borderSize * 2;
        cfg.height = cfg.tileSize + cfg.borderSize * 2;
        cfg.detailSampleDist = 6.0f * cs;
        cfg.detailSampleMaxError = 1.0f * ch;

        cfg.bmin[0] = gridOrigin[0] + static_cast<float>(tx) * tileWorldSize - static_cast<float>(cfg.borderSize) * cs;
        cfg.bmin[1] = mesh.BoundsMin[1] - ch * 2.0f;
        cfg.bmin[2] = gridOrigin[2] + static_cast<float>(ty) * tileWorldSize - static_cast<float>(cfg.borderSize) * cs;

        cfg.bmax[0] = gridOrigin[0] + static_cast<float>(tx + 1) * tileWorldSize + static_cast<float>(cfg.borderSize) * cs;
        cfg.bmax[1] = mesh.BoundsMax[1] + profile.HeightMeters + ch * 2.0f;
        cfg.bmax[2] = gridOrigin[2] + static_cast<float>(ty + 1) * tileWorldSize + static_cast<float>(cfg.borderSize) * cs;

        rcContext ctx(false);

        rcHeightfield* solid = rcAllocHeightfield();
        if (!solid || !rcCreateHeightfield(&ctx, *solid, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch))
        {
            rcFreeHeightField(solid);
            return result;
        }

        const int ntris = static_cast<int>(mesh.Tris.size() / 3);
        const int nverts = static_cast<int>(mesh.Verts.size() / 3);

        // Filter triangles overlapping this tile's expanded XZ bounds to keep per-tile rasterization fast.
        std::vector<int> tileTris;
        std::vector<unsigned char> tileAreas;
        tileTris.reserve(mesh.Tris.size() / 4 + 12);
        tileAreas.reserve(static_cast<size_t>(ntris) / 4 + 4);

        const bool hasPerTriAreas = (mesh.TriangleAreas.size() == static_cast<size_t>(ntris));
        for (int t = 0; t < ntris; ++t)
        {
            const int i0 = mesh.Tris[t * 3 + 0];
            const int i1 = mesh.Tris[t * 3 + 1];
            const int i2 = mesh.Tris[t * 3 + 2];
            if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= nverts || i1 >= nverts || i2 >= nverts)
                continue;

            const float* v0 = &mesh.Verts[i0 * 3];
            const float* v1 = &mesh.Verts[i1 * 3];
            const float* v2 = &mesh.Verts[i2 * 3];
            const float tMinX = std::min({ v0[0], v1[0], v2[0] });
            const float tMaxX = std::max({ v0[0], v1[0], v2[0] });
            const float tMinZ = std::min({ v0[2], v1[2], v2[2] });
            const float tMaxZ = std::max({ v0[2], v1[2], v2[2] });
            if (tMaxX < cfg.bmin[0] || tMinX > cfg.bmax[0] || tMaxZ < cfg.bmin[2] || tMinZ > cfg.bmax[2])
                continue;

            tileTris.push_back(i0);
            tileTris.push_back(i1);
            tileTris.push_back(i2);
            tileAreas.push_back(hasPerTriAreas ? mesh.TriangleAreas[t] : 0);
        }

        if (tileTris.empty())
        {
            rcFreeHeightField(solid);
            return result;
        }

        const int tileTriCount = static_cast<int>(tileTris.size() / 3);
        if (!hasPerTriAreas)
        {
            rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, mesh.Verts.data(), nverts, tileTris.data(), tileTriCount, tileAreas.data());
        }

        if (!rcRasterizeTriangles(&ctx, mesh.Verts.data(), nverts, tileTris.data(), tileAreas.data(), tileTriCount, *solid, cfg.walkableClimb))
        {
            rcFreeHeightField(solid);
            return result;
        }

        rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *solid);
        rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid);
        rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *solid);

        rcCompactHeightfield* chf = rcAllocCompactHeightfield();
        if (!chf || !rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid, *chf))
        {
            rcFreeHeightField(solid);
            rcFreeCompactHeightfield(chf);
            return result;
        }
        rcFreeHeightField(solid);
        solid = nullptr;

        if (!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf))
        {
            rcFreeCompactHeightfield(chf);
            return result;
        }

        for (const auto& mod : mesh.Modifiers)
            rcMarkBoxArea(&ctx, mod.Min, mod.Max, mod.AreaId, *chf);

        rcHeightfieldLayerSet* lset = rcAllocHeightfieldLayerSet();
        if (!lset || !rcBuildHeightfieldLayers(&ctx, *chf, cfg.borderSize, cfg.walkableHeight, *lset))
        {
            rcFreeCompactHeightfield(chf);
            rcFreeHeightfieldLayerSet(lset);
            return result;
        }
        rcFreeCompactHeightfield(chf);
        chf = nullptr;

        for (int i = 0; i < lset->nlayers; ++i)
        {
            const rcHeightfieldLayer& layer = lset->layers[i];
            dtTileCacheLayerHeader header{};
            header.magic = DT_TILECACHE_MAGIC;
            header.version = DT_TILECACHE_VERSION;
            header.tx = tx;
            header.ty = ty;
            header.tlayer = i;
            std::memcpy(header.bmin, layer.bmin, sizeof(float) * 3);
            std::memcpy(header.bmax, layer.bmax, sizeof(float) * 3);
            header.width = static_cast<unsigned char>(layer.width);
            header.height = static_cast<unsigned char>(layer.height);
            header.minx = static_cast<unsigned char>(layer.minx);
            header.maxx = static_cast<unsigned char>(layer.maxx);
            header.miny = static_cast<unsigned char>(layer.miny);
            header.maxy = static_cast<unsigned char>(layer.maxy);
            header.hmin = static_cast<unsigned short>(layer.hmin);
            header.hmax = static_cast<unsigned short>(layer.hmax);

            unsigned char* rawData = nullptr;
            int rawSize = 0;
            const dtStatus st = dtBuildTileCacheLayer(&compressor, &header, layer.heights, layer.areas, layer.cons, &rawData, &rawSize);
            if (dtStatusSucceed(st) && rawData && rawSize > 0)
            {
                CompressedTileLayer outLayer;
                outLayer.Tx = tx;
                outLayer.Ty = ty;
                outLayer.Layer = i;
                outLayer.Data.assign(rawData, rawData + rawSize);
                result.push_back(std::move(outLayer));
            }
            dtFree(rawData);
        }

        rcFreeHeightfieldLayerSet(lset);
        return result;
    }
}
