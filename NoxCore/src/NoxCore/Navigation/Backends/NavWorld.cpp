#include "NoxCore/Navigation/NavWorld.h"
#include "NoxCore/Navigation/Backends/RecastBackend.h"
#include "NoxCore/Navigation/Backends/Clipper2DBackend.h"

#if defined(ZSTD_DLL_IMPORT) && (ZSTD_DLL_IMPORT == 1)
#error "ZSTD_DLL_IMPORT is defined: NoxCore links zstd statically (NoxCore/vendors/zstd)"
#endif
#include "../../../../vendors/zstd/lib/zstd.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <shared_mutex>
#include <vector>

#include <DetourAlloc.h>
#include <DetourCommon.h>
#include <DetourCrowd.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>
#include <DetourObstacleAvoidance.h>
#include <DetourTileCache.h>

namespace Nox
{
    namespace
    {
        constexpr char kNavMagic[8] = { 'N', 'O', 'X', 'N', 'A', 'V', '0', '1' };
        constexpr uint32_t kNavVersion = 1;
        constexpr int kDefaultQueryNodes = 2048;
        constexpr int kMaxObstaclesPerProfile = 256;
        constexpr int kMaxCrowdAgentsPerProfile = 512;

        dtQueryFilter MakeDetourFilter(const NavQueryFilter& filter)
        {
            dtQueryFilter dtFilter;
            dtFilter.setIncludeFlags(filter.IncludeFlags);
            dtFilter.setExcludeFlags(filter.ExcludeFlags);
            for (uint32_t i = 0; i < kNavMaxAreas; ++i)
                dtFilter.setAreaCost(static_cast<int>(i), std::max(filter.AreaCosts[i], 0.001f));
            return dtFilter;
        }

        // Little-endian binary serialization helpers.
        struct BinWriter
        {
            std::vector<uint8_t> Data;

            template <typename T>
            void Write(const T& v)
            {
                const auto* ptr = reinterpret_cast<const uint8_t*>(&v);
                Data.insert(Data.end(), ptr, ptr + sizeof(T));
            }
            void WriteBytes(const void* ptr, size_t len)
            {
                const auto* b = reinterpret_cast<const uint8_t*>(ptr);
                Data.insert(Data.end(), b, b + len);
            }
            void WriteString(const std::string& s)
            {
                const uint32_t len = static_cast<uint32_t>(s.size());
                Write(len);
                if (len > 0)
                    WriteBytes(s.data(), len);
            }
        };

        struct BinReader
        {
            const uint8_t* Ptr = nullptr;
            size_t Size = 0;
            size_t Offset = 0;

            template <typename T>
            bool Read(T& out)
            {
                if (Offset + sizeof(T) > Size)
                    return false;
                std::memcpy(&out, Ptr + Offset, sizeof(T));
                Offset += sizeof(T);
                return true;
            }
            bool ReadBytes(void* out, size_t len)
            {
                if (Offset + len > Size)
                    return false;
                if (len > 0)
                    std::memcpy(out, Ptr + Offset, len);
                Offset += len;
                return true;
            }
            bool ReadString(std::string& out)
            {
                uint32_t len = 0;
                if (!Read(len) || len > 4096 || Offset + len > Size)
                    return false;
                out.assign(reinterpret_cast<const char*>(Ptr + Offset), len);
                Offset += len;
                return true;
            }
        };

        struct DetourDynamicObstacle
        {
            bool  IsCylinder = false;
            float Center[3] = { 0.0f, 0.0f, 0.0f };
            float HalfExtents[3] = { 0.5f, 1.0f, 0.5f };
            float YawRadians = 0.0f;
            float Radius = 0.5f;
            float MinY = -1e6f;
            float MaxY = 1e6f;
            float Vel[3] = { 0.0f, 0.0f, 0.0f };
            float BoundingRadius = 0.5f;
        };

        struct ProfileRuntime
        {
            NavAgentProfile Config;
            dtNavMesh*      NavMesh = nullptr;
            dtTileCache*    TileCache = nullptr;
            dtCrowd*        Crowd = nullptr;
            dtObstacleAvoidanceQuery* DynamicAvoidanceQuery = nullptr;
            std::vector<DetourDynamicObstacle> DynamicObstacles;

            NavBackend::ZstdTileCacheCompressor Compressor;
            NavBackend::DefaultTileCacheAlloc   Alloc;
            NavBackend::NoxTileCacheMeshProcess MeshProcess;

            float  GridOrigin[3] = { 0.0f, 0.0f, 0.0f };
            float  TileWorldSize = 16.0f;
            double PlaneHeightWorld = 0.0;
            bool   HasTileCache = false;

            mutable std::shared_mutex        MeshMutex;
            mutable std::mutex               QueryPoolMutex;
            mutable std::vector<dtNavMeshQuery*> QueryPool;

            ProfileRuntime() = default;
            explicit ProfileRuntime(const NavAgentProfile& cfg) : Config(cfg) {}
            ~ProfileRuntime() { Clear(); }

            ProfileRuntime(const ProfileRuntime&) = delete;
            ProfileRuntime& operator=(const ProfileRuntime&) = delete;

            void ClearQueryPool()
            {
                std::lock_guard<std::mutex> lock(QueryPoolMutex);
                for (dtNavMeshQuery* q : QueryPool)
                    dtFreeNavMeshQuery(q);
                QueryPool.clear();
            }

            void Clear()
            {
                ClearQueryPool();
                DynamicObstacles.clear();
                if (DynamicAvoidanceQuery)
                {
                    dtFreeObstacleAvoidanceQuery(DynamicAvoidanceQuery);
                    DynamicAvoidanceQuery = nullptr;
                }
                if (Crowd)
                {
                    dtFreeCrowd(Crowd);
                    Crowd = nullptr;
                }
                if (TileCache)
                {
                    dtFreeTileCache(TileCache);
                    TileCache = nullptr;
                }
                if (NavMesh)
                {
                    dtFreeNavMesh(NavMesh);
                    NavMesh = nullptr;
                }
                HasTileCache = false;
            }

            dtCrowd* EnsureCrowd()
            {
                if (Crowd)
                    return Crowd;
                if (!NavMesh)
                    return nullptr;
                dtCrowd* c = dtAllocCrowd();
                if (!c || !c->init(kMaxCrowdAgentsPerProfile, std::max(Config.RadiusMeters * 2.0f, 1.0f), NavMesh))
                {
                    dtFreeCrowd(c);
                    return nullptr;
                }
                dtObstacleAvoidanceParams oa{};
                oa.velBias = 0.4f;
                oa.weightDesVel = 2.0f;
                oa.weightCurVel = 0.75f;
                oa.weightSide = 0.75f;
                oa.weightToi = 2.5f;
                oa.horizTime = 2.5f;
                oa.gridSize = 33;
                oa.adaptiveDivs = 7;
                oa.adaptiveRings = 2;
                oa.adaptiveDepth = 5;
                c->setObstacleAvoidanceParams(0, &oa);
                Crowd = c;
                return Crowd;
            }

            dtObstacleAvoidanceQuery* EnsureDynamicAvoidanceQuery()
            {
                if (DynamicAvoidanceQuery)
                    return DynamicAvoidanceQuery;
                dtObstacleAvoidanceQuery* q = dtAllocObstacleAvoidanceQuery();
                if (!q || !q->init(64, 32))
                {
                    dtFreeObstacleAvoidanceQuery(q);
                    return nullptr;
                }
                DynamicAvoidanceQuery = q;
                return DynamicAvoidanceQuery;
            }

            dtNavMeshQuery* AcquireQuery() const
            {
                {
                    std::lock_guard<std::mutex> lock(QueryPoolMutex);
                    if (!QueryPool.empty())
                    {
                        dtNavMeshQuery* q = QueryPool.back();
                        QueryPool.pop_back();
                        return q;
                    }
                }
                if (!NavMesh)
                    return nullptr;
                dtNavMeshQuery* q = dtAllocNavMeshQuery();
                if (!q || dtStatusFailed(q->init(NavMesh, kDefaultQueryNodes)))
                {
                    dtFreeNavMeshQuery(q);
                    return nullptr;
                }
                return q;
            }

            void ReleaseQuery(dtNavMeshQuery* q) const
            {
                if (!q)
                    return;
                std::lock_guard<std::mutex> lock(QueryPoolMutex);
                if (QueryPool.size() < 16)
                    QueryPool.push_back(q);
                else
                    dtFreeNavMeshQuery(q);
            }
        };

        struct ScopedNavQuery
        {
            const ProfileRuntime& Profile;
            dtNavMeshQuery* Query = nullptr;

            explicit ScopedNavQuery(const ProfileRuntime& p) : Profile(p), Query(p.AcquireQuery()) {}
            ~ScopedNavQuery() { Profile.ReleaseQuery(Query); }
        };
    }

    struct NavWorld::Impl
    {
        NavSpaceMode Mode = NavSpaceMode::Mode3D;
        float        WorldUnitsPerMeter = WorldUnits::PerMeter();
        glm::dvec3   Origin{ 0.0 };
        std::atomic<uint64_t> Revision{ 1 };
        std::vector<std::unique_ptr<ProfileRuntime>> Profiles;

        glm::vec3 DetourVelToWorld(const float v[3]) const
        {
            const float s = WorldUnitsPerMeter;
            if (Mode == NavSpaceMode::Mode3D)
                return glm::vec3(v[0] * s, v[1] * s, v[2] * s);
            if (Mode == NavSpaceMode::PlaneXY)
                return glm::vec3(v[0] * s, v[2] * s, 0.0f);
            return glm::vec3(v[0] * s, 0.0f, v[2] * s);
        }

        void WorldVelToDetour(const glm::vec3& v, float out[3]) const
        {
            const float inv = 1.0f / WorldUnitsPerMeter;
            if (Mode == NavSpaceMode::Mode3D)
            {
                out[0] = v.x * inv;
                out[1] = v.y * inv;
                out[2] = v.z * inv;
            }
            else if (Mode == NavSpaceMode::PlaneXY)
            {
                out[0] = v.x * inv;
                out[1] = 0.0f;
                out[2] = v.y * inv;
            }
            else
            {
                out[0] = v.x * inv;
                out[1] = 0.0f;
                out[2] = v.z * inv;
            }
        }

        dtCrowdAgentParams ToDetourCrowdParams(const NavCrowdAgentParams& p) const
        {
            const float inv = 1.0f / WorldUnitsPerMeter;
            dtCrowdAgentParams ap{};
            ap.radius = std::max(p.RadiusWorld * inv, 0.05f);
            ap.height = std::max(p.HeightWorld * inv, 0.2f);
            ap.maxAcceleration = std::max(p.MaxAccelerationWorld * inv, 0.1f);
            ap.maxSpeed = std::max(p.MaxSpeedWorld * inv, 0.05f);
            ap.collisionQueryRange = ap.radius * 12.0f;
            ap.pathOptimizationRange = ap.radius * 30.0f;
            ap.separationWeight = std::max(p.SeparationWeight, 0.0f);
            ap.obstacleAvoidanceType = 0;
            ap.queryFilterType = 0;
            ap.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO | DT_CROWD_SEPARATION;
            if (p.ObstacleAvoidance)
                ap.updateFlags |= DT_CROWD_OBSTACLE_AVOIDANCE;
            return ap;
        }

        Impl(NavSpaceMode mode, float unitsPerMeter)
            : Mode(mode), WorldUnitsPerMeter(std::max(unitsPerMeter, 1e-4f))
        {
            Profiles.push_back(std::make_unique<ProfileRuntime>(NavAgentProfile{}));
        }

        void WorldToDetour(const ProfileRuntime& prof, const glm::dvec3& worldPos, float out[3]) const
        {
            const double inv = 1.0 / static_cast<double>(WorldUnitsPerMeter);
            if (Mode == NavSpaceMode::Mode3D)
            {
                const glm::dvec3 rel = (worldPos - Origin) * inv;
                out[0] = static_cast<float>(rel.x);
                out[1] = static_cast<float>(rel.y);
                out[2] = static_cast<float>(rel.z);
            }
            else if (Mode == NavSpaceMode::PlaneXY)
            {
                out[0] = static_cast<float>((worldPos.x - Origin.x) * inv);
                out[1] = static_cast<float>((prof.PlaneHeightWorld - Origin.z) * inv);
                out[2] = static_cast<float>((worldPos.y - Origin.y) * inv);
            }
            else // PlaneXZ
            {
                out[0] = static_cast<float>((worldPos.x - Origin.x) * inv);
                out[1] = static_cast<float>((prof.PlaneHeightWorld - Origin.y) * inv);
                out[2] = static_cast<float>((worldPos.z - Origin.z) * inv);
            }
        }

        void WorldExtentsToDetour(const glm::dvec3& extentsWorld, float out[3]) const
        {
            const double inv = 1.0 / static_cast<double>(WorldUnitsPerMeter);
            if (Mode == NavSpaceMode::Mode3D)
            {
                out[0] = std::max(static_cast<float>(std::abs(extentsWorld.x) * inv), 0.1f);
                out[1] = std::max(static_cast<float>(std::abs(extentsWorld.y) * inv), 0.1f);
                out[2] = std::max(static_cast<float>(std::abs(extentsWorld.z) * inv), 0.1f);
            }
            else if (Mode == NavSpaceMode::PlaneXY)
            {
                out[0] = std::max(static_cast<float>(std::abs(extentsWorld.x) * inv), 0.1f);
                out[1] = 2.0f;
                out[2] = std::max(static_cast<float>(std::abs(extentsWorld.y) * inv), 0.1f);
            }
            else // PlaneXZ
            {
                out[0] = std::max(static_cast<float>(std::abs(extentsWorld.x) * inv), 0.1f);
                out[1] = 2.0f;
                out[2] = std::max(static_cast<float>(std::abs(extentsWorld.z) * inv), 0.1f);
            }
        }

        glm::dvec3 DetourToWorld(const ProfileRuntime& prof, const float p[3]) const
        {
            const double s = static_cast<double>(WorldUnitsPerMeter);
            if (Mode == NavSpaceMode::Mode3D)
                return Origin + glm::dvec3(p[0], p[1], p[2]) * s;
            if (Mode == NavSpaceMode::PlaneXY)
                return glm::dvec3(Origin.x + static_cast<double>(p[0]) * s,
                                  Origin.y + static_cast<double>(p[2]) * s,
                                  prof.PlaneHeightWorld);
            return glm::dvec3(Origin.x + static_cast<double>(p[0]) * s,
                              prof.PlaneHeightWorld,
                              Origin.z + static_cast<double>(p[2]) * s);
        }

        glm::vec3 DetourNormalToWorld(const float n[3]) const
        {
            if (Mode == NavSpaceMode::Mode3D)
                return glm::vec3(n[0], n[1], n[2]);
            if (Mode == NavSpaceMode::PlaneXY)
                return glm::vec3(n[0], n[2], 0.0f);
            return glm::vec3(n[0], 0.0f, n[2]);
        }

        NavBackend::NoxTileCacheMeshProcess::LinkData PackOffMeshLinks(
            const ProfileRuntime& prof,
            const std::vector<NavOffMeshLinkDesc>& links) const
        {
            NavBackend::NoxTileCacheMeshProcess::LinkData out;
            out.Verts.reserve(links.size() * 6);
            out.Radii.reserve(links.size());
            out.Flags.reserve(links.size());
            out.Areas.reserve(links.size());
            out.Dirs.reserve(links.size());
            out.UserIds.reserve(links.size());

            for (const NavOffMeshLinkDesc& link : links)
            {
                float a[3], b[3];
                WorldToDetour(prof, link.Start, a);
                WorldToDetour(prof, link.End, b);
                out.Verts.insert(out.Verts.end(), { a[0], a[1], a[2], b[0], b[1], b[2] });
                out.Radii.push_back(std::max(link.RadiusMeters, 0.1f));
                out.Flags.push_back(link.Flags);
                out.Areas.push_back(link.AreaId);
                out.Dirs.push_back(link.Bidirectional ? DT_OFFMESH_CON_BIDIR : 0);
                out.UserIds.push_back(link.UserId);
            }
            return out;
        }
    };

    NavWorld::NavWorld(NavSpaceMode mode, float worldUnitsPerMeter)
        : m_Impl(std::make_unique<Impl>(mode, worldUnitsPerMeter))
    {
    }

    NavWorld::~NavWorld() = default;
    NavWorld::NavWorld(NavWorld&&) noexcept = default;
    NavWorld& NavWorld::operator=(NavWorld&&) noexcept = default;

    NavSpaceMode NavWorld::GetSpaceMode() const { return m_Impl->Mode; }
    void NavWorld::SetSpaceMode(NavSpaceMode mode) { m_Impl->Mode = mode; }

    float NavWorld::GetWorldUnitsPerMeter() const { return m_Impl->WorldUnitsPerMeter; }
    void NavWorld::SetWorldUnitsPerMeter(float unitsPerMeter) { m_Impl->WorldUnitsPerMeter = std::max(unitsPerMeter, 1e-4f); }

    const glm::dvec3& NavWorld::GetOrigin() const { return m_Impl->Origin; }
    void NavWorld::SetOrigin(const glm::dvec3& origin) { m_Impl->Origin = origin; }

    uint32_t NavWorld::AddProfile(const NavAgentProfile& profile)
    {
        m_Impl->Profiles.push_back(std::make_unique<ProfileRuntime>(profile));
        return static_cast<uint32_t>(m_Impl->Profiles.size() - 1);
    }

    uint32_t NavWorld::GetProfileCount() const { return static_cast<uint32_t>(m_Impl->Profiles.size()); }

    const NavAgentProfile* NavWorld::GetProfile(uint32_t profileIndex) const
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return nullptr;
        return &m_Impl->Profiles[profileIndex]->Config;
    }

    void NavWorld::SetProfile(uint32_t profileIndex, const NavAgentProfile& profile)
    {
        if (profileIndex < m_Impl->Profiles.size())
            m_Impl->Profiles[profileIndex]->Config = profile;
    }

    void NavWorld::ClearProfile(uint32_t profileIndex)
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        prof.Clear();
        m_Impl->Revision.fetch_add(1, std::memory_order_relaxed);
    }

    void NavWorld::ClearAll()
    {
        for (uint32_t i = 0; i < m_Impl->Profiles.size(); ++i)
            ClearProfile(i);
    }

    bool NavWorld::IsBaked(uint32_t profileIndex) const
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return false;
        const ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::shared_lock<std::shared_mutex> lock(prof.MeshMutex);
        return prof.NavMesh != nullptr;
    }

    uint32_t NavWorld::GetTileCount(uint32_t profileIndex) const
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return 0;
        const ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::shared_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh)
            return 0;
        uint32_t count = 0;
        const dtNavMesh* nm = prof.NavMesh;
        const int maxTiles = nm->getMaxTiles();
        for (int i = 0; i < maxTiles; ++i)
        {
            const dtMeshTile* tile = nm->getTile(i);
            if (tile && tile->header)
                ++count;
        }
        return count;
    }

    bool NavWorld::Bake3D(uint32_t profileIndex, const NavInputGeometry3D& input)
    {
        if (profileIndex >= m_Impl->Profiles.size() || input.Positions.empty() || input.Indices.size() < 3)
            return false;

        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        prof.Clear();
        m_Impl->Mode = NavSpaceMode::Mode3D;

        const NavBackend::LocalMesh3D localMesh = NavBackend::PrepareLocalMesh3D(input, m_Impl->Origin, m_Impl->WorldUnitsPerMeter);
        if (localMesh.Verts.empty() || localMesh.Tris.size() < 3)
            return false;

        const float cs = std::max(prof.Config.CellSizeMeters, 0.05f);
        const float ch = std::max(prof.Config.CellHeightMeters, 0.05f);
        const int tileCells = std::max(8, static_cast<int>(std::round(prof.Config.TileSizeMeters / cs)));
        const float tileWorldSize = static_cast<float>(tileCells) * cs;

        prof.GridOrigin[0] = std::floor(localMesh.BoundsMin[0] / tileWorldSize) * tileWorldSize;
        prof.GridOrigin[1] = localMesh.BoundsMin[1];
        prof.GridOrigin[2] = std::floor(localMesh.BoundsMin[2] / tileWorldSize) * tileWorldSize;
        prof.TileWorldSize = tileWorldSize;

        const int txMin = static_cast<int>(std::floor((localMesh.BoundsMin[0] - prof.GridOrigin[0]) / tileWorldSize));
        const int txMax = static_cast<int>(std::floor((localMesh.BoundsMax[0] - prof.GridOrigin[0]) / tileWorldSize));
        const int tyMin = static_cast<int>(std::floor((localMesh.BoundsMin[2] - prof.GridOrigin[2]) / tileWorldSize));
        const int tyMax = static_cast<int>(std::floor((localMesh.BoundsMax[2] - prof.GridOrigin[2]) / tileWorldSize));

        const int gridW = std::max(1, txMax - txMin + 1);
        const int gridH = std::max(1, tyMax - tyMin + 1);
        const int expectedLayers = std::max<int>(static_cast<int>(prof.Config.MaxTiles), gridW * gridH * 4);

        prof.MeshProcess.SetOffMeshLinks(m_Impl->PackOffMeshLinks(prof, input.OffMeshLinks));

        dtNavMesh* navMesh = dtAllocNavMesh();
        if (!navMesh)
            return false;

        dtNavMeshParams nmParams{};
        std::memcpy(nmParams.orig, prof.GridOrigin, sizeof(float) * 3);
        nmParams.tileWidth = tileWorldSize;
        nmParams.tileHeight = tileWorldSize;
        nmParams.maxTiles = expectedLayers;
        nmParams.maxPolys = static_cast<int>(std::max<uint32_t>(prof.Config.MaxPolysPerTile, 256u));

        if (dtStatusFailed(navMesh->init(&nmParams)))
        {
            dtFreeNavMesh(navMesh);
            return false;
        }

        dtTileCache* tileCache = dtAllocTileCache();
        if (!tileCache)
        {
            dtFreeNavMesh(navMesh);
            return false;
        }

        dtTileCacheParams tcParams{};
        std::memcpy(tcParams.orig, prof.GridOrigin, sizeof(float) * 3);
        tcParams.cs = cs;
        tcParams.ch = ch;
        tcParams.width = tileCells;
        tcParams.height = tileCells;
        tcParams.walkableHeight = prof.Config.HeightMeters;
        tcParams.walkableRadius = prof.Config.RadiusMeters;
        tcParams.walkableClimb = prof.Config.MaxClimbMeters;
        tcParams.maxSimplificationError = 1.3f;
        tcParams.maxTiles = expectedLayers;
        tcParams.maxObstacles = kMaxObstaclesPerProfile;

        if (dtStatusFailed(tileCache->init(&tcParams, &prof.Alloc, &prof.Compressor, &prof.MeshProcess)))
        {
            dtFreeTileCache(tileCache);
            dtFreeNavMesh(navMesh);
            return false;
        }

        int builtTileCount = 0;
        for (int ty = tyMin; ty <= tyMax; ++ty)
        {
            for (int tx = txMin; tx <= txMax; ++tx)
            {
                auto layers = NavBackend::BuildTileCacheLayers3D(localMesh, prof.Config, tx, ty, prof.GridOrigin, prof.Compressor);
                for (auto& layer : layers)
                {
                    if (layer.Data.empty())
                        continue;
                    unsigned char* buf = static_cast<unsigned char*>(dtAlloc(layer.Data.size(), DT_ALLOC_PERM));
                    if (!buf)
                        continue;
                    std::memcpy(buf, layer.Data.data(), layer.Data.size());
                    dtCompressedTileRef tileRef = 0;
                    const dtStatus st = tileCache->addTile(buf, static_cast<int>(layer.Data.size()), DT_COMPRESSEDTILE_FREE_DATA, &tileRef);
                    if (dtStatusFailed(st))
                    {
                        dtFree(buf);
                        continue;
                    }
                    if (dtStatusSucceed(tileCache->buildNavMeshTile(tileRef, navMesh)))
                        ++builtTileCount;
                }
            }
        }

        prof.NavMesh = navMesh;
        prof.TileCache = tileCache;
        prof.HasTileCache = true;
        m_Impl->Revision.fetch_add(1, std::memory_order_relaxed);
        return builtTileCount > 0;
    }

    bool NavWorld::BakeTile3D(uint32_t profileIndex, int32_t tx, int32_t tz, const NavInputGeometry3D& input)
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return false;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh || !prof.TileCache)
            return false;

        const NavBackend::LocalMesh3D localMesh = NavBackend::PrepareLocalMesh3D(input, m_Impl->Origin, m_Impl->WorldUnitsPerMeter);

        // Remove any existing compressed tiles at (tx, tz).
        dtCompressedTileRef existing[32];
        const int nExisting = prof.TileCache->getTilesAt(tx, tz, existing, 32);
        for (int i = 0; i < nExisting; ++i)
        {
            unsigned char* data = nullptr;
            int dataSize = 0;
            prof.TileCache->removeTile(existing[i], &data, &dataSize);
            dtFree(data);
        }
        // Remove existing dtNavMesh tiles at (tx, tz).
        for (int layer = 0; layer < 32; ++layer)
        {
            const dtTileRef ref = prof.NavMesh->getTileRefAt(tx, tz, layer);
            if (ref)
                prof.NavMesh->removeTile(ref, nullptr, nullptr);
        }

        auto layers = NavBackend::BuildTileCacheLayers3D(localMesh, prof.Config, tx, tz, prof.GridOrigin, prof.Compressor);
        bool anyBuilt = false;
        for (auto& layer : layers)
        {
            if (layer.Data.empty())
                continue;
            unsigned char* buf = static_cast<unsigned char*>(dtAlloc(layer.Data.size(), DT_ALLOC_PERM));
            if (!buf)
                continue;
            std::memcpy(buf, layer.Data.data(), layer.Data.size());
            dtCompressedTileRef tileRef = 0;
            if (dtStatusFailed(prof.TileCache->addTile(buf, static_cast<int>(layer.Data.size()), DT_COMPRESSEDTILE_FREE_DATA, &tileRef)))
            {
                dtFree(buf);
                continue;
            }
            if (dtStatusSucceed(prof.TileCache->buildNavMeshTile(tileRef, prof.NavMesh)))
                anyBuilt = true;
        }
        if (anyBuilt)
            m_Impl->Revision.fetch_add(1, std::memory_order_relaxed);
        return anyBuilt;
    }

    bool NavWorld::Bake2D(uint32_t profileIndex, const NavInputGeometry2D& input)
    {
        if (profileIndex >= m_Impl->Profiles.size() || input.WalkablePolygons.empty())
            return false;
        if (m_Impl->Mode == NavSpaceMode::Mode3D)
            m_Impl->Mode = NavSpaceMode::PlaneXY;

        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        prof.Clear();
        prof.PlaneHeightWorld = input.PlaneHeight;

        float gridOrigin[3] = { 0.0f, 0.0f, 0.0f };
        float tileWorldSize = prof.Config.TileSizeMeters;
        auto builtTiles = NavBackend::BuildNavTiles2D(
            input, prof.Config, m_Impl->Mode, m_Impl->Origin, m_Impl->WorldUnitsPerMeter,
            gridOrigin, tileWorldSize);
        if (builtTiles.empty())
            return false;

        dtNavMesh* navMesh = dtAllocNavMesh();
        if (!navMesh)
            return false;

        dtNavMeshParams nmParams{};
        std::memcpy(nmParams.orig, gridOrigin, sizeof(float) * 3);
        nmParams.tileWidth = tileWorldSize;
        nmParams.tileHeight = tileWorldSize;
        nmParams.maxTiles = std::max<int>(static_cast<int>(prof.Config.MaxTiles), static_cast<int>(builtTiles.size()) * 2 + 16);
        nmParams.maxPolys = static_cast<int>(std::max<uint32_t>(prof.Config.MaxPolysPerTile, 1024u));

        if (dtStatusFailed(navMesh->init(&nmParams)))
        {
            dtFreeNavMesh(navMesh);
            return false;
        }

        int added = 0;
        for (const auto& t : builtTiles)
        {
            unsigned char* buf = static_cast<unsigned char*>(dtAlloc(t.Data.size(), DT_ALLOC_PERM));
            if (!buf)
                continue;
            std::memcpy(buf, t.Data.data(), t.Data.size());
            if (dtStatusSucceed(navMesh->addTile(buf, static_cast<int>(t.Data.size()), DT_TILE_FREE_DATA, 0, nullptr)))
                ++added;
            else
                dtFree(buf);
        }

        std::memcpy(prof.GridOrigin, gridOrigin, sizeof(float) * 3);
        prof.TileWorldSize = tileWorldSize;
        prof.NavMesh = navMesh;
        prof.HasTileCache = false;
        m_Impl->Revision.fetch_add(1, std::memory_order_relaxed);
        return added > 0;
    }

    bool NavWorld::BakeTile2D(uint32_t profileIndex, int32_t tx, int32_t tz, const NavInputGeometry2D& input)
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return false;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh)
            return false;

        const dtTileRef oldRef = prof.NavMesh->getTileRefAt(tx, tz, 0);
        if (oldRef)
            prof.NavMesh->removeTile(oldRef, nullptr, nullptr);

        float tileWorldSize = prof.TileWorldSize;
        auto builtTiles = NavBackend::BuildNavTiles2D(
            input, prof.Config, m_Impl->Mode, m_Impl->Origin, m_Impl->WorldUnitsPerMeter,
            prof.GridOrigin, tileWorldSize, tx, tz);
        bool anyAdded = false;
        for (const auto& t : builtTiles)
        {
            unsigned char* buf = static_cast<unsigned char*>(dtAlloc(t.Data.size(), DT_ALLOC_PERM));
            if (!buf)
                continue;
            std::memcpy(buf, t.Data.data(), t.Data.size());
            if (dtStatusSucceed(prof.NavMesh->addTile(buf, static_cast<int>(t.Data.size()), DT_TILE_FREE_DATA, 0, nullptr)))
                anyAdded = true;
            else
                dtFree(buf);
        }
        if (anyAdded)
            m_Impl->Revision.fetch_add(1, std::memory_order_relaxed);
        return anyAdded;
    }

    NavSampleResult NavWorld::FindNearestPoint(
        uint32_t profileIndex,
        const glm::dvec3& position,
        const glm::dvec3& searchExtents,
        const NavQueryFilter& filter) const
    {
        NavSampleResult out;
        if (profileIndex >= m_Impl->Profiles.size())
            return out;

        const ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::shared_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh)
            return out;

        ScopedNavQuery scoped(prof);
        if (!scoped.Query)
            return out;

        float center[3], extents[3], nearest[3];
        m_Impl->WorldToDetour(prof, position, center);
        m_Impl->WorldExtentsToDetour(searchExtents, extents);
        const dtQueryFilter dtFilter = MakeDetourFilter(filter);

        dtPolyRef polyRef = 0;
        const dtStatus st = scoped.Query->findNearestPoly(center, extents, &dtFilter, &polyRef, nearest);
        if (dtStatusSucceed(st) && polyRef != 0)
        {
            out.Valid = true;
            out.PolyRef = static_cast<uint64_t>(polyRef);
            out.Position = m_Impl->DetourToWorld(prof, nearest);
            unsigned char area = kNavAreaNull;
            if (dtStatusSucceed(prof.NavMesh->getPolyArea(polyRef, &area)))
                out.AreaId = area;
        }
        return out;
    }

    NavPathResult NavWorld::FindPath(
        uint32_t profileIndex,
        const glm::dvec3& start,
        const glm::dvec3& end,
        const NavQueryFilter& filter,
        uint32_t maxPoints) const
    {
        NavPathResult out;
        if (profileIndex >= m_Impl->Profiles.size() || maxPoints == 0)
            return out;

        const ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::shared_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh)
            return out;

        ScopedNavQuery scoped(prof);
        if (!scoped.Query)
            return out;

        float startPos[3], endPos[3], startNearest[3], endNearest[3];
        m_Impl->WorldToDetour(prof, start, startPos);
        m_Impl->WorldToDetour(prof, end, endPos);

        const float searchExtents[3] = {
            std::max(prof.Config.RadiusMeters * 6.0f, 4.0f),
            std::max(prof.Config.HeightMeters * 4.0f, 6.0f),
            std::max(prof.Config.RadiusMeters * 6.0f, 4.0f)
        };
        const dtQueryFilter dtFilter = MakeDetourFilter(filter);

        dtPolyRef startRef = 0, endRef = 0;
        if (dtStatusFailed(scoped.Query->findNearestPoly(startPos, searchExtents, &dtFilter, &startRef, startNearest)) || startRef == 0)
            return out;
        if (dtStatusFailed(scoped.Query->findNearestPoly(endPos, searchExtents, &dtFilter, &endRef, endNearest)) || endRef == 0)
            return out;

        const int maxPolys = static_cast<int>(std::clamp<uint32_t>(maxPoints * 2, 64u, 4096u));
        std::vector<dtPolyRef> polys(static_cast<size_t>(maxPolys));
        int polyCount = 0;

        const dtStatus pathStatus = scoped.Query->findPath(startRef, endRef, startNearest, endNearest, &dtFilter, polys.data(), &polyCount, maxPolys);
        if (dtStatusFailed(pathStatus) || polyCount <= 0)
            return out;

        out.Partial = dtStatusDetail(pathStatus, DT_PARTIAL_RESULT) || (polys[static_cast<size_t>(polyCount - 1)] != endRef);

        float clampedEnd[3] = { endNearest[0], endNearest[1], endNearest[2] };
        if (out.Partial)
            scoped.Query->closestPointOnPoly(polys[static_cast<size_t>(polyCount - 1)], endNearest, clampedEnd, nullptr);

        const int maxStraight = static_cast<int>(std::clamp<uint32_t>(maxPoints, 2u, 2048u));
        std::vector<float> straightPts(static_cast<size_t>(maxStraight) * 3);
        std::vector<unsigned char> straightFlags(static_cast<size_t>(maxStraight));
        std::vector<dtPolyRef> straightPolys(static_cast<size_t>(maxStraight));
        int straightCount = 0;

        const dtStatus straightStatus = scoped.Query->findStraightPath(
            startNearest, clampedEnd, polys.data(), polyCount,
            straightPts.data(), straightFlags.data(), straightPolys.data(),
            &straightCount, maxStraight, 0);
        if (dtStatusFailed(straightStatus) || straightCount <= 0)
            return out;

        out.Valid = true;
        out.Points.reserve(static_cast<size_t>(straightCount));
        for (int i = 0; i < straightCount; ++i)
        {
            const glm::dvec3 pt = m_Impl->DetourToWorld(prof, &straightPts[static_cast<size_t>(i) * 3]);
            if (!out.Points.empty())
                out.TotalLength += glm::length(pt - out.Points.back());
            out.Points.push_back(pt);
        }
        return out;
    }

    NavRaycastResult NavWorld::Raycast(
        uint32_t profileIndex,
        const glm::dvec3& start,
        const glm::dvec3& end,
        const NavQueryFilter& filter) const
    {
        NavRaycastResult out;
        if (profileIndex >= m_Impl->Profiles.size())
            return out;

        const ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::shared_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh)
            return out;

        ScopedNavQuery scoped(prof);
        if (!scoped.Query)
            return out;

        float startPos[3], endPos[3], startNearest[3];
        m_Impl->WorldToDetour(prof, start, startPos);
        m_Impl->WorldToDetour(prof, end, endPos);

        const float extents[3] = {
            std::max(prof.Config.RadiusMeters * 4.0f, 2.0f),
            std::max(prof.Config.HeightMeters * 3.0f, 4.0f),
            std::max(prof.Config.RadiusMeters * 4.0f, 2.0f)
        };
        const dtQueryFilter dtFilter = MakeDetourFilter(filter);

        dtPolyRef startRef = 0;
        if (dtStatusFailed(scoped.Query->findNearestPoly(startPos, extents, &dtFilter, &startRef, startNearest)) || startRef == 0)
            return out;

        float t = 0.0f;
        float hitNormal[3] = { 0.0f, 0.0f, 0.0f };
        dtPolyRef visited[256];
        int nVisited = 0;

        const dtStatus st = scoped.Query->raycast(startRef, startNearest, endPos, &dtFilter, &t, hitNormal, visited, &nVisited, 256);
        if (dtStatusFailed(st))
            return out;

        out.Valid = true;
        if (t > 1.0f)
        {
            out.Hit = false;
            out.HitFraction = 1.0f;
            out.HitPosition = end;
        }
        else
        {
            out.Hit = true;
            out.HitFraction = std::clamp(t, 0.0f, 1.0f);
            float hitDt[3] = {
                startNearest[0] + (endPos[0] - startNearest[0]) * out.HitFraction,
                startNearest[1] + (endPos[1] - startNearest[1]) * out.HitFraction,
                startNearest[2] + (endPos[2] - startNearest[2]) * out.HitFraction
            };
            out.HitPosition = m_Impl->DetourToWorld(prof, hitDt);
            out.HitNormal = m_Impl->DetourNormalToWorld(hitNormal);
        }
        return out;
    }

    NavObstacleId NavWorld::AddCylinderObstacle(
        uint32_t profileIndex,
        const glm::dvec3& position,
        float radiusWorld,
        float heightWorld)
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return 0;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.TileCache)
            return 0;

        float pos[3];
        m_Impl->WorldToDetour(prof, position, pos);
        const float inv = 1.0f / m_Impl->WorldUnitsPerMeter;
        dtObstacleRef ref = 0;
        if (dtStatusFailed(prof.TileCache->addObstacle(pos, std::max(radiusWorld * inv, 0.05f), std::max(heightWorld * inv, 0.1f), &ref)))
            return 0;
        return static_cast<NavObstacleId>(ref);
    }

    NavObstacleId NavWorld::AddBoxObstacle(
        uint32_t profileIndex,
        const glm::dvec3& center,
        const glm::dvec3& halfExtentsWorld,
        float yawRadians)
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return 0;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.TileCache)
            return 0;

        float c[3];
        m_Impl->WorldToDetour(prof, center, c);
        const float inv = 1.0f / m_Impl->WorldUnitsPerMeter;
        const float he[3] = {
            std::max(static_cast<float>(std::abs(halfExtentsWorld.x)) * inv, 0.05f),
            std::max(static_cast<float>(std::abs(halfExtentsWorld.y)) * inv, 0.05f),
            std::max(static_cast<float>(std::abs(halfExtentsWorld.z)) * inv, 0.05f)
        };
        dtObstacleRef ref = 0;
        if (dtStatusFailed(prof.TileCache->addBoxObstacle(c, he, yawRadians, &ref)))
            return 0;
        return static_cast<NavObstacleId>(ref);
    }

    void NavWorld::RemoveObstacle(uint32_t profileIndex, NavObstacleId obstacleId)
    {
        if (profileIndex >= m_Impl->Profiles.size() || obstacleId == 0)
            return;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (prof.TileCache)
            prof.TileCache->removeObstacle(static_cast<dtObstacleRef>(obstacleId));
    }

    bool NavWorld::UpdateObstacles(uint32_t profileIndex, uint32_t maxUpdates)
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return true;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.TileCache || !prof.NavMesh)
            return true;

        bool upToDate = false;
        const uint32_t steps = std::max<uint32_t>(1u, maxUpdates);
        for (uint32_t i = 0; i < steps && !upToDate; ++i)
            prof.TileCache->update(0.0f, prof.NavMesh, &upToDate);
        m_Impl->Revision.fetch_add(1, std::memory_order_relaxed);
        return upToDate;
    }

    NavCrowdAgentId NavWorld::AddCrowdAgent(uint32_t profileIndex, const glm::dvec3& position, const NavCrowdAgentParams& params)
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return kInvalidNavCrowdAgent;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        dtCrowd* crowd = prof.EnsureCrowd();
        if (!crowd)
            return kInvalidNavCrowdAgent;

        float pos[3];
        m_Impl->WorldToDetour(prof, position, pos);
        const dtCrowdAgentParams ap = m_Impl->ToDetourCrowdParams(params);
        return crowd->addAgent(pos, &ap);
    }

    void NavWorld::RemoveCrowdAgent(uint32_t profileIndex, NavCrowdAgentId agentId)
    {
        if (profileIndex >= m_Impl->Profiles.size() || agentId < 0)
            return;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (prof.Crowd)
            prof.Crowd->removeAgent(agentId);
    }

    void NavWorld::UpdateCrowdAgentParams(uint32_t profileIndex, NavCrowdAgentId agentId, const NavCrowdAgentParams& params)
    {
        if (profileIndex >= m_Impl->Profiles.size() || agentId < 0)
            return;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (prof.Crowd)
        {
            const dtCrowdAgentParams ap = m_Impl->ToDetourCrowdParams(params);
            prof.Crowd->updateAgentParameters(agentId, &ap);
        }
    }

    bool NavWorld::SetCrowdAgentTarget(uint32_t profileIndex, NavCrowdAgentId agentId, const glm::dvec3& target)
    {
        if (profileIndex >= m_Impl->Profiles.size() || agentId < 0)
            return false;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.Crowd || !prof.NavMesh)
            return false;

        const dtNavMeshQuery* q = prof.Crowd->getNavMeshQuery();
        const dtQueryFilter* filter = prof.Crowd->getFilter(0);
        if (!q || !filter)
            return false;

        float targetPos[3], nearest[3];
        m_Impl->WorldToDetour(prof, target, targetPos);
        const float* ext = prof.Crowd->getQueryHalfExtents();
        dtPolyRef targetRef = 0;
        if (dtStatusFailed(q->findNearestPoly(targetPos, ext, filter, &targetRef, nearest)) || targetRef == 0)
            return false;
        return prof.Crowd->requestMoveTarget(agentId, targetRef, nearest);
    }

    void NavWorld::StopCrowdAgent(uint32_t profileIndex, NavCrowdAgentId agentId)
    {
        if (profileIndex >= m_Impl->Profiles.size() || agentId < 0)
            return;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (prof.Crowd)
            prof.Crowd->resetMoveTarget(agentId);
    }

    bool NavWorld::TeleportCrowdAgent(uint32_t profileIndex, NavCrowdAgentId agentId, const glm::dvec3& position, const NavCrowdAgentParams& params)
    {
        if (profileIndex >= m_Impl->Profiles.size() || agentId < 0)
            return false;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.Crowd)
            return false;
        prof.Crowd->removeAgent(agentId);
        float pos[3];
        m_Impl->WorldToDetour(prof, position, pos);
        const dtCrowdAgentParams ap = m_Impl->ToDetourCrowdParams(params);
        return prof.Crowd->addAgent(pos, &ap) >= 0;
    }

    void NavWorld::SetDynamicAvoidanceObstacles(uint32_t profileIndex, const std::vector<NavDynamicObstacle>& obstacles)
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        prof.DynamicObstacles.clear();
        prof.DynamicObstacles.reserve(obstacles.size());

        const float inv = 1.0f / m_Impl->WorldUnitsPerMeter;
        for (const NavDynamicObstacle& src : obstacles)
        {
            DetourDynamicObstacle dst;
            dst.IsCylinder = src.IsCylinder;
            m_Impl->WorldToDetour(prof, src.Center, dst.Center);
            m_Impl->WorldVelToDetour(src.VelocityWorld, dst.Vel);
            dst.YawRadians = src.YawRadians;

            if (src.IsCylinder)
            {
                dst.Radius = std::max(src.RadiusWorld * inv, 0.05f);
                const float halfH = std::max(src.HeightWorld * 0.5f * inv, 0.1f);
                dst.HalfExtents[0] = dst.Radius;
                dst.HalfExtents[1] = halfH;
                dst.HalfExtents[2] = dst.Radius;
                dst.BoundingRadius = dst.Radius;
            }
            else
            {
                m_Impl->WorldExtentsToDetour(src.HalfExtentsWorld, dst.HalfExtents);
                dst.Radius = std::min(dst.HalfExtents[0], dst.HalfExtents[2]);
                dst.BoundingRadius = std::hypot(dst.HalfExtents[0], dst.HalfExtents[2]);
            }

            if (m_Impl->Mode == NavSpaceMode::Mode3D)
            {
                dst.MinY = dst.Center[1] - dst.HalfExtents[1] - 0.25f;
                dst.MaxY = dst.Center[1] + dst.HalfExtents[1] + 0.25f;
            }
            else
            {
                dst.MinY = -1e6f;
                dst.MaxY = 1e6f;
            }
            prof.DynamicObstacles.push_back(dst);
        }
    }

    void NavWorld::UpdateCrowd(uint32_t profileIndex, float deltaTimeSeconds)
    {
        if (profileIndex >= m_Impl->Profiles.size() || deltaTimeSeconds <= 0.0f)
            return;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.Crowd)
            return;

        const float stepDt = std::min(deltaTimeSeconds, 0.1f);
        if (prof.DynamicObstacles.empty())
        {
            prof.Crowd->update(stepDt, nullptr);
            return;
        }

        // Snapshot pre-step positions/velocities so agents near moving obstacles can re-plan RVO smoothly.
        const int maxAgents = prof.Crowd->getAgentCount();
        struct AgentSnapshot
        {
            float Pos[3] = { 0, 0, 0 };
            float Vel[3] = { 0, 0, 0 };
            bool  Walking = false;
        };
        std::vector<AgentSnapshot> pre(static_cast<size_t>(maxAgents));
        for (int i = 0; i < maxAgents; ++i)
        {
            const dtCrowdAgent* ag = prof.Crowd->getAgent(i);
            if (ag && ag->active && ag->state == DT_CROWDAGENT_STATE_WALKING)
            {
                dtVcopy(pre[static_cast<size_t>(i)].Pos, ag->npos);
                dtVcopy(pre[static_cast<size_t>(i)].Vel, ag->vel);
                pre[static_cast<size_t>(i)].Walking = true;
            }
        }

        prof.Crowd->update(stepDt, nullptr);

        dtObstacleAvoidanceQuery* oa = prof.EnsureDynamicAvoidanceQuery();
        ScopedNavQuery scoped(prof);
        if (!oa || !scoped.Query)
            return;

        std::vector<const DetourDynamicObstacle*> nearby;
        nearby.reserve(prof.DynamicObstacles.size());

        for (int i = 0; i < maxAgents; ++i)
        {
            dtCrowdAgent* ag = prof.Crowd->getEditableAgent(i);
            if (!ag || !ag->active || ag->state != DT_CROWDAGENT_STATE_WALKING || !pre[static_cast<size_t>(i)].Walking)
                continue;
            if ((ag->params.updateFlags & DT_CROWD_OBSTACLE_AVOIDANCE) == 0)
                continue;

            const dtObstacleAvoidanceParams* oaParams = prof.Crowd->getObstacleAvoidanceParams(ag->params.obstacleAvoidanceType);
            const dtQueryFilter* filter = prof.Crowd->getFilter(ag->params.queryFilterType);
            if (!oaParams || !filter)
                continue;

            const float* prevPos = pre[static_cast<size_t>(i)].Pos;
            const float* prevVel = pre[static_cast<size_t>(i)].Vel;

            nearby.clear();
            for (const DetourDynamicObstacle& obs : prof.DynamicObstacles)
            {
                if (prevPos[1] + ag->params.height < obs.MinY || prevPos[1] > obs.MaxY)
                    continue;
                const float dx = prevPos[0] - obs.Center[0];
                const float dz = prevPos[2] - obs.Center[2];
                const float obsSpeed = std::hypot(obs.Vel[0], obs.Vel[2]);
                const float range = std::max(ag->params.collisionQueryRange, (ag->params.maxSpeed + obsSpeed) * oaParams->horizTime)
                                  + obs.BoundingRadius + ag->params.radius + 0.5f;
                if (dx * dx + dz * dz <= range * range)
                    nearby.push_back(&obs);
            }
            if (nearby.empty())
                continue;

            float safeVel[3] = { 0.0f, 0.0f, 0.0f };
            float newVel[3] = { 0.0f, 0.0f, 0.0f };

            if (ag->desiredSpeed > 1e-4f)
            {
                oa->reset();

                // Include neighbor crowd agents so dynamic obstacle avoidance still respects crowd separation.
                for (int j = 0; j < ag->nneis; ++j)
                {
                    const dtCrowdAgent* nei = prof.Crowd->getAgent(ag->neis[j].idx);
                    if (nei && nei->active)
                        oa->addCircle(nei->npos, nei->params.radius, nei->vel, nei->dvel);
                }

                // Include local NavMesh boundary segments.
                for (int j = 0; j < ag->boundary.getSegmentCount(); ++j)
                {
                    const float* s = ag->boundary.getSegment(j);
                    if (dtTriArea2D(prevPos, s, s + 3) < 0.0f)
                        continue;
                    oa->addSegment(s, s + 3);
                }

                // Approximate each nearby moving obstacle with velocity-aware RVO circles.
                for (const DetourDynamicObstacle* obs : nearby)
                {
                    if (obs->IsCylinder)
                    {
                        oa->addCircle(obs->Center, obs->Radius, obs->Vel, obs->Vel);
                    }
                    else
                    {
                        const float hx = obs->HalfExtents[0];
                        const float hz = obs->HalfExtents[2];
                        const float narrow = std::min(hx, hz);
                        const float wide = std::max(hx, hz);
                        const int count = std::clamp(static_cast<int>(std::ceil(wide / std::max(narrow, 0.25f))), 1, 5);
                        if (count == 1)
                        {
                            const float r = std::max(narrow, std::hypot(hx, hz) * 0.85f);
                            oa->addCircle(obs->Center, r, obs->Vel, obs->Vel);
                        }
                        else
                        {
                            const float cosY = std::cos(obs->YawRadians);
                            const float sinY = std::sin(obs->YawRadians);
                            const float axisX = (hx >= hz) ? cosY : sinY;
                            const float axisZ = (hx >= hz) ? -sinY : cosY;
                            const float span = std::max(wide - narrow, 0.0f);
                            const float r = narrow * 1.05f;
                            for (int k = 0; k < count; ++k)
                            {
                                const float t = -1.0f + 2.0f * (static_cast<float>(k) / static_cast<float>(count - 1));
                                const float c[3] = {
                                    obs->Center[0] + axisX * (t * span),
                                    obs->Center[1],
                                    obs->Center[2] + axisZ * (t * span)
                                };
                                oa->addCircle(c, r, obs->Vel, obs->Vel);
                            }
                        }
                    }
                }

                oa->sampleVelocityAdaptive(prevPos, ag->params.radius, ag->desiredSpeed,
                                           prevVel, ag->dvel, safeVel, oaParams, nullptr);

                // Smoothly accelerate from prevVel toward safeVel (mirrors dtCrowd::integrate).
                float dv[3];
                dtVsub(dv, safeVel, prevVel);
                const float maxDelta = ag->params.maxAcceleration * stepDt;
                const float dvLen = dtVlen(dv);
                if (dvLen > maxDelta && dvLen > 1e-6f)
                    dtVscale(dv, dv, maxDelta / dvLen);
                dtVadd(newVel, prevVel, dv);
                newVel[1] = 0.0f;
            }

            float nextPos[3] = {
                prevPos[0] + newVel[0] * stepDt,
                prevPos[1],
                prevPos[2] + newVel[2] * stepDt
            };

            // Exact OBB / Cylinder non-penetration slide so a moving gate smoothly pushes an agent aside
            // instead of ever letting it clip through or teleporting it across the obstacle.
            const float pad = ag->params.radius + 0.05f;
            for (int iter = 0; iter < 2; ++iter)
            {
                for (const DetourDynamicObstacle* obs : nearby)
                {
                    const float obsSpeed = std::hypot(obs->Vel[0], obs->Vel[2]);
                    const float maxPush = (ag->params.maxSpeed + obsSpeed) * stepDt * 3.0f + 0.08f;
                    float nx = 0.0f;
                    float nz = 0.0f;
                    float pen = 0.0f;

                    if (obs->IsCylinder)
                    {
                        const float dx = nextPos[0] - obs->Center[0];
                        const float dz = nextPos[2] - obs->Center[2];
                        const float dist = std::hypot(dx, dz);
                        const float minDist = obs->Radius + pad;
                        if (dist < minDist)
                        {
                            pen = minDist - dist;
                            if (dist > 1e-4f)
                            {
                                nx = dx / dist;
                                nz = dz / dist;
                            }
                            else if (obsSpeed > 1e-3f)
                            {
                                nx = -obs->Vel[2] / obsSpeed;
                                nz = obs->Vel[0] / obsSpeed;
                            }
                            else
                            {
                                nx = 1.0f;
                                nz = 0.0f;
                            }
                        }
                    }
                    else
                    {
                        const float dx = nextPos[0] - obs->Center[0];
                        const float dz = nextPos[2] - obs->Center[2];
                        const float cosY = std::cos(obs->YawRadians);
                        const float sinY = std::sin(obs->YawRadians);
                        const float lx = cosY * dx - sinY * dz;
                        const float lz = sinY * dx + cosY * dz;
                        const float hx = obs->HalfExtents[0];
                        const float hz = obs->HalfExtents[2];
                        const float qx = std::clamp(lx, -hx, hx);
                        const float qz = std::clamp(lz, -hz, hz);
                        const float rx = lx - qx;
                        const float rz = lz - qz;
                        const float distSq = rx * rx + rz * rz;

                        float nlx = 0.0f;
                        float nlz = 0.0f;
                        if (distSq > 1e-8f)
                        {
                            const float dist = std::sqrt(distSq);
                            if (dist < pad)
                            {
                                pen = pad - dist;
                                nlx = rx / dist;
                                nlz = rz / dist;
                            }
                        }
                        else
                        {
                            const float penX = hx - std::abs(lx);
                            const float penZ = hz - std::abs(lz);
                            if (penX < penZ)
                            {
                                pen = penX + pad;
                                nlx = (lx >= 0.0f) ? 1.0f : -1.0f;
                            }
                            else
                            {
                                pen = penZ + pad;
                                nlz = (lz >= 0.0f) ? 1.0f : -1.0f;
                            }
                        }

                        if (pen > 0.0f)
                        {
                            nx = cosY * nlx + sinY * nlz;
                            nz = -sinY * nlx + cosY * nlz;
                        }
                    }

                    if (pen > 0.0f)
                    {
                        const float push = std::min(pen, maxPush);
                        nextPos[0] += nx * push;
                        nextPos[2] += nz * push;

                        const float vRelN = (newVel[0] - obs->Vel[0]) * nx + (newVel[2] - obs->Vel[2]) * nz;
                        if (vRelN < 0.0f)
                        {
                            newVel[0] -= nx * vRelN;
                            newVel[2] -= nz * vRelN;
                        }
                    }
                }
            }

            // Constrain back onto the walkable NavMesh surface cleanly.
            ag->corridor.movePosition(nextPos, scoped.Query, filter);
            dtVcopy(ag->npos, ag->corridor.getPos());
            dtVcopy(ag->vel, newVel);
            dtVcopy(ag->nvel, safeVel);
        }
    }

    NavCrowdAgentState NavWorld::GetCrowdAgentState(uint32_t profileIndex, NavCrowdAgentId agentId) const
    {
        NavCrowdAgentState out;
        if (profileIndex >= m_Impl->Profiles.size() || agentId < 0)
            return out;
        const ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::shared_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.Crowd)
            return out;

        const dtCrowdAgent* ag = prof.Crowd->getAgent(agentId);
        if (!ag || !ag->active)
            return out;

        out.Valid = true;
        out.Active = ag->active;
        out.Position = m_Impl->DetourToWorld(prof, ag->npos);
        out.Velocity = m_Impl->DetourVelToWorld(ag->vel);
        out.DesiredVelocity = m_Impl->DetourVelToWorld(ag->dvel);
        out.Target = m_Impl->DetourToWorld(prof, ag->targetPos);
        out.HasTarget = (ag->targetState == DT_CROWDAGENT_TARGET_VALID ||
                         ag->targetState == DT_CROWDAGENT_TARGET_REQUESTING ||
                         ag->targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_QUEUE ||
                         ag->targetState == DT_CROWDAGENT_TARGET_WAITING_FOR_PATH);
        return out;
    }

    uint64_t NavWorld::GetRevision() const
    {
        return m_Impl->Revision.load(std::memory_order_relaxed);
    }

    NavDebugMesh NavWorld::BuildDebugMesh(uint32_t profileIndex) const
    {
        NavDebugMesh mesh;
        if (profileIndex >= m_Impl->Profiles.size())
            return mesh;

        const ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::shared_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh)
            return mesh;

        const dtNavMesh* nm = prof.NavMesh;
        const int maxTiles = nm->getMaxTiles();
        for (int ti = 0; ti < maxTiles; ++ti)
        {
            const dtMeshTile* tile = nm->getTile(ti);
            if (!tile || !tile->header)
                continue;

            const int polyCount = tile->header->polyCount;
            for (int pi = 0; pi < polyCount; ++pi)
            {
                const dtPoly& poly = tile->polys[pi];
                if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION || poly.vertCount < 3)
                    continue;

                const uint32_t baseVert = static_cast<uint32_t>(mesh.Vertices.size());
                for (unsigned char v = 0; v < poly.vertCount; ++v)
                {
                    const float* vp = &tile->verts[poly.verts[v] * 3];
                    mesh.Vertices.push_back(m_Impl->DetourToWorld(prof, vp));
                }

                const NavAreaId area = poly.getArea();
                for (unsigned char v = 2; v < poly.vertCount; ++v)
                {
                    mesh.Indices.push_back(baseVert);
                    mesh.Indices.push_back(baseVert + v - 1);
                    mesh.Indices.push_back(baseVert + v);
                    mesh.TriangleAreas.push_back(area);
                }

                for (unsigned char e = 0; e < poly.vertCount; ++e)
                {
                    if (poly.neis[e] == 0)
                    {
                        const uint32_t a = baseVert + e;
                        const uint32_t b = baseVert + ((e + 1) % poly.vertCount);
                        mesh.BoundaryEdges.push_back(mesh.Vertices[a]);
                        mesh.BoundaryEdges.push_back(mesh.Vertices[b]);
                    }
                }
            }
        }
        return mesh;
    }

    std::vector<uint8_t> NavWorld::SerializeBinary() const
    {
        BinWriter w;
        w.Write(kNavVersion);
        w.Write(static_cast<uint8_t>(m_Impl->Mode));
        w.Write(m_Impl->WorldUnitsPerMeter);
        w.Write(m_Impl->Origin.x);
        w.Write(m_Impl->Origin.y);
        w.Write(m_Impl->Origin.z);

        const uint32_t profileCount = static_cast<uint32_t>(m_Impl->Profiles.size());
        w.Write(profileCount);

        for (const auto& profPtr : m_Impl->Profiles)
        {
            const ProfileRuntime& prof = *profPtr;
            std::shared_lock<std::shared_mutex> lock(prof.MeshMutex);

            w.WriteString(prof.Config.Name);
            w.Write(prof.Config.RadiusMeters);
            w.Write(prof.Config.HeightMeters);
            w.Write(prof.Config.MaxClimbMeters);
            w.Write(prof.Config.MaxSlopeDegrees);
            w.Write(prof.Config.TileSizeMeters);
            w.Write(prof.Config.CellSizeMeters);
            w.Write(prof.Config.CellHeightMeters);
            w.Write(prof.Config.MaxTiles);
            w.Write(prof.Config.MaxPolysPerTile);

            w.Write(prof.PlaneHeightWorld);
            w.Write(prof.TileWorldSize);
            w.WriteBytes(prof.GridOrigin, sizeof(float) * 3);

            const uint8_t hasNavMesh = (prof.NavMesh != nullptr) ? 1u : 0u;
            const uint8_t hasTileCache = (prof.HasTileCache && prof.TileCache != nullptr) ? 1u : 0u;
            w.Write(hasNavMesh);
            w.Write(hasTileCache);

            if (hasNavMesh)
            {
                const dtNavMesh* nm = prof.NavMesh;
                const dtNavMeshParams* nmParams = nm->getParams();
                w.Write(*nmParams);

                std::vector<const dtMeshTile*> liveTiles;
                for (int i = 0; i < nm->getMaxTiles(); ++i)
                {
                    const dtMeshTile* tile = nm->getTile(i);
                    if (tile && tile->header && tile->data && tile->dataSize > 0)
                        liveTiles.push_back(tile);
                }
                const uint32_t tileCount = static_cast<uint32_t>(liveTiles.size());
                w.Write(tileCount);
                for (const dtMeshTile* tile : liveTiles)
                {
                    const uint32_t sz = static_cast<uint32_t>(tile->dataSize);
                    w.Write(sz);
                    w.WriteBytes(tile->data, sz);
                }
            }

            if (hasTileCache)
            {
                const dtTileCache* tc = prof.TileCache;
                const dtTileCacheParams* tcParams = tc->getParams();
                w.Write(*tcParams);

                std::vector<const dtCompressedTile*> liveLayers;
                for (int i = 0; i < tc->getTileCount(); ++i)
                {
                    const dtCompressedTile* tile = tc->getTile(i);
                    if (tile && tile->header && tile->data && tile->dataSize > 0)
                        liveLayers.push_back(tile);
                }
                const uint32_t layerCount = static_cast<uint32_t>(liveLayers.size());
                w.Write(layerCount);
                for (const dtCompressedTile* tile : liveLayers)
                {
                    const uint32_t sz = static_cast<uint32_t>(tile->dataSize);
                    w.Write(sz);
                    w.WriteBytes(tile->data, sz);
                }
            }
        }

        // Frame: [8B magic "NOXNAV01"][8B rawSize][Zstd-compressed payload]
        const uint64_t rawSize = static_cast<uint64_t>(w.Data.size());
        const size_t bound = ZSTD_compressBound(w.Data.size());
        std::vector<uint8_t> out(16 + bound);
        std::memcpy(out.data(), kNavMagic, 8);
        std::memcpy(out.data() + 8, &rawSize, 8);
        const size_t compSize = ZSTD_compress(out.data() + 16, bound, w.Data.data(), w.Data.size(), 3);
        if (ZSTD_isError(compSize))
            return {};
        out.resize(16 + compSize);
        return out;
    }

    bool NavWorld::DeserializeBinary(const uint8_t* data, size_t size)
    {
        if (!data || size < 16 || std::memcmp(data, kNavMagic, 8) != 0)
            return false;

        uint64_t rawSize = 0;
        std::memcpy(&rawSize, data + 8, 8);
        if (rawSize == 0 || rawSize > 512ULL * 1024ULL * 1024ULL)
            return false;

        std::vector<uint8_t> raw(static_cast<size_t>(rawSize));
        const size_t decomp = ZSTD_decompress(raw.data(), raw.size(), data + 16, size - 16);
        if (ZSTD_isError(decomp) || decomp != raw.size())
            return false;

        BinReader r{ raw.data(), raw.size(), 0 };
        uint32_t version = 0;
        uint8_t modeByte = 0;
        float unitsPerMeter = WorldUnits::PerMeter();
        glm::dvec3 origin{ 0.0 };
        uint32_t profileCount = 0;
        if (!r.Read(version) || version != kNavVersion ||
            !r.Read(modeByte) || !r.Read(unitsPerMeter) ||
            !r.Read(origin.x) || !r.Read(origin.y) || !r.Read(origin.z) ||
            !r.Read(profileCount) || profileCount == 0 || profileCount > 64)
            return false;

        std::vector<std::unique_ptr<ProfileRuntime>> newProfiles;
        newProfiles.reserve(profileCount);

        for (uint32_t p = 0; p < profileCount; ++p)
        {
            auto prof = std::make_unique<ProfileRuntime>();
            if (!r.ReadString(prof->Config.Name) ||
                !r.Read(prof->Config.RadiusMeters) ||
                !r.Read(prof->Config.HeightMeters) ||
                !r.Read(prof->Config.MaxClimbMeters) ||
                !r.Read(prof->Config.MaxSlopeDegrees) ||
                !r.Read(prof->Config.TileSizeMeters) ||
                !r.Read(prof->Config.CellSizeMeters) ||
                !r.Read(prof->Config.CellHeightMeters) ||
                !r.Read(prof->Config.MaxTiles) ||
                !r.Read(prof->Config.MaxPolysPerTile) ||
                !r.Read(prof->PlaneHeightWorld) ||
                !r.Read(prof->TileWorldSize) ||
                !r.ReadBytes(prof->GridOrigin, sizeof(float) * 3))
                return false;

            uint8_t hasNavMesh = 0, hasTileCache = 0;
            if (!r.Read(hasNavMesh) || !r.Read(hasTileCache))
                return false;

            if (hasNavMesh)
            {
                dtNavMeshParams nmParams{};
                uint32_t tileCount = 0;
                if (!r.Read(nmParams) || !r.Read(tileCount))
                    return false;

                dtNavMesh* nm = dtAllocNavMesh();
                if (!nm || dtStatusFailed(nm->init(&nmParams)))
                {
                    dtFreeNavMesh(nm);
                    return false;
                }
                for (uint32_t ti = 0; ti < tileCount; ++ti)
                {
                    uint32_t sz = 0;
                    if (!r.Read(sz) || sz == 0 || r.Offset + sz > r.Size)
                    {
                        dtFreeNavMesh(nm);
                        return false;
                    }
                    unsigned char* buf = static_cast<unsigned char*>(dtAlloc(sz, DT_ALLOC_PERM));
                    if (!buf || !r.ReadBytes(buf, sz))
                    {
                        dtFree(buf);
                        dtFreeNavMesh(nm);
                        return false;
                    }
                    if (dtStatusFailed(nm->addTile(buf, static_cast<int>(sz), DT_TILE_FREE_DATA, 0, nullptr)))
                        dtFree(buf);
                }
                prof->NavMesh = nm;
            }

            if (hasTileCache)
            {
                dtTileCacheParams tcParams{};
                uint32_t layerCount = 0;
                if (!r.Read(tcParams) || !r.Read(layerCount))
                    return false;

                dtTileCache* tc = dtAllocTileCache();
                if (!tc || dtStatusFailed(tc->init(&tcParams, &prof->Alloc, &prof->Compressor, &prof->MeshProcess)))
                {
                    dtFreeTileCache(tc);
                    return false;
                }
                for (uint32_t li = 0; li < layerCount; ++li)
                {
                    uint32_t sz = 0;
                    if (!r.Read(sz) || sz == 0 || r.Offset + sz > r.Size)
                    {
                        dtFreeTileCache(tc);
                        return false;
                    }
                    unsigned char* buf = static_cast<unsigned char*>(dtAlloc(sz, DT_ALLOC_PERM));
                    if (!buf || !r.ReadBytes(buf, sz))
                    {
                        dtFree(buf);
                        dtFreeTileCache(tc);
                        return false;
                    }
                    dtCompressedTileRef ref = 0;
                    if (dtStatusFailed(tc->addTile(buf, static_cast<int>(sz), DT_COMPRESSEDTILE_FREE_DATA, &ref)))
                        dtFree(buf);
                }
                prof->TileCache = tc;
                prof->HasTileCache = true;
            }

            newProfiles.push_back(std::move(prof));
        }

        m_Impl->Mode = static_cast<NavSpaceMode>(std::min<uint8_t>(modeByte, 2));
        m_Impl->WorldUnitsPerMeter = std::max(unitsPerMeter, 1e-4f);
        m_Impl->Origin = origin;
        m_Impl->Profiles = std::move(newProfiles);
        m_Impl->Revision.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    std::vector<uint8_t> NavWorld::ExportTilesInBounds(uint32_t profileIndex, const glm::dvec3& boundsMin, const glm::dvec3& boundsMax) const
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return {};
        const ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::shared_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh)
            return {};

        float bmin[3], bmax[3];
        m_Impl->WorldToDetour(prof, boundsMin, bmin);
        m_Impl->WorldToDetour(prof, boundsMax, bmax);
        const float minX = std::min(bmin[0], bmax[0]);
        const float maxX = std::max(bmin[0], bmax[0]);
        const float minZ = std::min(bmin[2], bmax[2]);
        const float maxZ = std::max(bmin[2], bmax[2]);

        const dtNavMesh* nm = prof.NavMesh;
        std::vector<const dtMeshTile*> matching;
        for (int i = 0; i < nm->getMaxTiles(); ++i)
        {
            const dtMeshTile* tile = nm->getTile(i);
            if (!tile || !tile->header || !tile->data || tile->dataSize <= 0)
                continue;
            const float cx = 0.5f * (tile->header->bmin[0] + tile->header->bmax[0]);
            const float cz = 0.5f * (tile->header->bmin[2] + tile->header->bmax[2]);
            if (cx >= minX && cx <= maxX && cz >= minZ && cz <= maxZ)
                matching.push_back(tile);
        }
        if (matching.empty())
            return {};

        BinWriter w;
        w.Write(kNavVersion);
        w.Write(static_cast<uint8_t>(m_Impl->Mode));
        w.Write(m_Impl->WorldUnitsPerMeter);
        w.Write(m_Impl->Origin.x);
        w.Write(m_Impl->Origin.y);
        w.Write(m_Impl->Origin.z);
        w.Write(prof.PlaneHeightWorld);
        w.Write(prof.TileWorldSize);
        w.WriteBytes(prof.GridOrigin, sizeof(float) * 3);
        w.Write(*nm->getParams());

        const uint32_t count = static_cast<uint32_t>(matching.size());
        w.Write(count);
        for (const dtMeshTile* tile : matching)
        {
            const uint32_t sz = static_cast<uint32_t>(tile->dataSize);
            w.Write(sz);
            w.WriteBytes(tile->data, sz);
        }

        const uint64_t rawSize = static_cast<uint64_t>(w.Data.size());
        const size_t bound = ZSTD_compressBound(w.Data.size());
        std::vector<uint8_t> out(16 + bound);
        std::memcpy(out.data(), "NOXNVT01", 8);
        std::memcpy(out.data() + 8, &rawSize, 8);
        const size_t compSize = ZSTD_compress(out.data() + 16, bound, w.Data.data(), w.Data.size(), 3);
        if (ZSTD_isError(compSize))
            return {};
        out.resize(16 + compSize);
        return out;
    }

    uint32_t NavWorld::AddTilesFromBinary(uint32_t profileIndex, const uint8_t* data, size_t size)
    {
        if (profileIndex >= m_Impl->Profiles.size() || !data || size < 16 || std::memcmp(data, "NOXNVT01", 8) != 0)
            return 0;

        uint64_t rawSize = 0;
        std::memcpy(&rawSize, data + 8, 8);
        if (rawSize == 0 || rawSize > 256ULL * 1024ULL * 1024ULL)
            return 0;

        std::vector<uint8_t> raw(static_cast<size_t>(rawSize));
        const size_t decomp = ZSTD_decompress(raw.data(), raw.size(), data + 16, size - 16);
        if (ZSTD_isError(decomp) || decomp != raw.size())
            return 0;

        BinReader r{ raw.data(), raw.size(), 0 };
        uint32_t version = 0;
        uint8_t modeByte = 0;
        float upm = WorldUnits::PerMeter();
        glm::dvec3 origin{ 0.0 };
        double planeHeight = 0.0;
        float tileWorldSize = 16.0f;
        float gridOrigin[3] = { 0, 0, 0 };
        dtNavMeshParams nmParams{};
        uint32_t count = 0;
        if (!r.Read(version) || version != kNavVersion ||
            !r.Read(modeByte) || !r.Read(upm) ||
            !r.Read(origin.x) || !r.Read(origin.y) || !r.Read(origin.z) ||
            !r.Read(planeHeight) || !r.Read(tileWorldSize) ||
            !r.ReadBytes(gridOrigin, sizeof(float) * 3) ||
            !r.Read(nmParams) || !r.Read(count))
            return 0;

        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh)
        {
            dtNavMesh* nm = dtAllocNavMesh();
            if (!nm || dtStatusFailed(nm->init(&nmParams)))
            {
                dtFreeNavMesh(nm);
                return 0;
            }
            prof.NavMesh = nm;
            prof.PlaneHeightWorld = planeHeight;
            prof.TileWorldSize = tileWorldSize;
            std::memcpy(prof.GridOrigin, gridOrigin, sizeof(float) * 3);
            m_Impl->Mode = static_cast<NavSpaceMode>(std::min<uint8_t>(modeByte, 2));
            m_Impl->WorldUnitsPerMeter = std::max(upm, 1e-4f);
            m_Impl->Origin = origin;
        }

        uint32_t added = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t sz = 0;
            if (!r.Read(sz) || sz < sizeof(dtMeshHeader) || r.Offset + sz > r.Size)
                break;
            unsigned char* buf = static_cast<unsigned char*>(dtAlloc(sz, DT_ALLOC_PERM));
            if (!buf || !r.ReadBytes(buf, sz))
            {
                dtFree(buf);
                break;
            }
            const auto* hdr = reinterpret_cast<const dtMeshHeader*>(buf);
            if (const dtTileRef existing = prof.NavMesh->getTileRefAt(hdr->x, hdr->y, hdr->layer))
                prof.NavMesh->removeTile(existing, nullptr, nullptr);
            if (dtStatusSucceed(prof.NavMesh->addTile(buf, static_cast<int>(sz), DT_TILE_FREE_DATA, 0, nullptr)))
                ++added;
            else
                dtFree(buf);
        }
        if (added > 0)
            m_Impl->Revision.fetch_add(1, std::memory_order_relaxed);
        return added;
    }

    uint32_t NavWorld::RemoveTilesInBounds(uint32_t profileIndex, const glm::dvec3& boundsMin, const glm::dvec3& boundsMax)
    {
        if (profileIndex >= m_Impl->Profiles.size())
            return 0;
        ProfileRuntime& prof = *m_Impl->Profiles[profileIndex];
        std::unique_lock<std::shared_mutex> lock(prof.MeshMutex);
        if (!prof.NavMesh)
            return 0;

        float bmin[3], bmax[3];
        m_Impl->WorldToDetour(prof, boundsMin, bmin);
        m_Impl->WorldToDetour(prof, boundsMax, bmax);
        const float minX = std::min(bmin[0], bmax[0]);
        const float maxX = std::max(bmin[0], bmax[0]);
        const float minZ = std::min(bmin[2], bmax[2]);
        const float maxZ = std::max(bmin[2], bmax[2]);

        std::vector<dtTileRef> toRemove;
        const dtNavMesh* nm = prof.NavMesh;
        for (int i = 0; i < nm->getMaxTiles(); ++i)
        {
            const dtMeshTile* tile = nm->getTile(i);
            if (!tile || !tile->header)
                continue;
            const float cx = 0.5f * (tile->header->bmin[0] + tile->header->bmax[0]);
            const float cz = 0.5f * (tile->header->bmin[2] + tile->header->bmax[2]);
            if (cx >= minX && cx <= maxX && cz >= minZ && cz <= maxZ)
                toRemove.push_back(nm->getTileRef(tile));
        }

        uint32_t removed = 0;
        for (dtTileRef ref : toRemove)
        {
            if (dtStatusSucceed(prof.NavMesh->removeTile(ref, nullptr, nullptr)))
                ++removed;
        }
        if (removed > 0)
            m_Impl->Revision.fetch_add(1, std::memory_order_relaxed);
        return removed;
    }
}
