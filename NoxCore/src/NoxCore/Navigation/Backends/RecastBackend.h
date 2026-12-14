#pragma once

// Strictly private backend header -- never include from public NoxCore headers.
#include "NoxCore/Navigation/NavTypes.h"

#include <cstdint>
#include <vector>

#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourTileCache.h>
#include <DetourTileCacheBuilder.h>

namespace Nox::NavBackend
{
    // Zstd-backed compressor for DetourTileCache layers (uses static libzstd).
    class ZstdTileCacheCompressor final : public dtTileCacheCompressor
    {
    public:
        int maxCompressedSize(const int bufferSize) override;
        dtStatus compress(const unsigned char* buffer, const int bufferSize,
                          unsigned char* compressed, const int maxCompressedSize, int* compressedSize) override;
        dtStatus decompress(const unsigned char* compressed, const int compressedSize,
                            unsigned char* buffer, const int maxBufferSize, int* bufferSize) override;
    };

    // Simple linear / heap allocator for DetourTileCache.
    class DefaultTileCacheAlloc final : public dtTileCacheAlloc
    {
    public:
        void reset() override {}
        void* alloc(const size_t size) override { return dtAlloc(size, DT_ALLOC_TEMP); }
        void free(void* ptr) override { dtFree(ptr); }
    };

    // Sets walkable flags & injects off-mesh connections when DetourTileCache builds a dtNavMesh tile.
    class NoxTileCacheMeshProcess final : public dtTileCacheMeshProcess
    {
    public:
        struct LinkData
        {
            std::vector<float>          Verts; // 6 floats per link (ax, ay, az, bx, by, bz) in local meters
            std::vector<float>          Radii;
            std::vector<unsigned short> Flags;
            std::vector<unsigned char>  Areas;
            std::vector<unsigned char>  Dirs;
            std::vector<unsigned int>   UserIds;
        };

        void SetOffMeshLinks(LinkData links) { m_Links = std::move(links); }
        void process(dtNavMeshCreateParams* params, unsigned char* polyAreas, unsigned short* polyFlags) override;

    private:
        LinkData m_Links;
    };

    struct CompressedTileLayer
    {
        std::vector<uint8_t> Data;
        int32_t Tx = 0;
        int32_t Ty = 0;
        int32_t Layer = 0;
    };

    // Local-meter triangle mesh prepared for Recast tile rasterization.
    struct LocalMesh3D
    {
        std::vector<float>     Verts;         // 3 floats per vertex (local meters relative to NavWorld Origin)
        std::vector<int>       Tris;          // 3 ints per triangle
        std::vector<NavAreaId> TriangleAreas; // empty = auto-classify by walkable slope
        float                  BoundsMin[3] = { 0, 0, 0 };
        float                  BoundsMax[3] = { 0, 0, 0 };

        struct LocalBoxModifier
        {
            float     Min[3];
            float     Max[3];
            NavAreaId AreaId = kNavAreaWalkable;
        };
        std::vector<LocalBoxModifier> Modifiers;
    };

    // Converts double-precision world-unit NavInputGeometry3D into local float meters around `originWorld`.
    LocalMesh3D PrepareLocalMesh3D(
        const NavInputGeometry3D& input,
        const glm::dvec3& originWorld,
        float worldUnitsPerMeter);

    // Rasterizes a single (tx, ty) tile into compressed DetourTileCache layers (thread-safe, no shared state).
    std::vector<CompressedTileLayer> BuildTileCacheLayers3D(
        const LocalMesh3D& mesh,
        const NavAgentProfile& profile,
        int32_t tx,
        int32_t ty,
        const float gridOrigin[3],
        dtTileCacheCompressor& compressor);
}
