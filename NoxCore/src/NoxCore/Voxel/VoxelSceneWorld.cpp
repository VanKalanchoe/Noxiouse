#include "VoxelSceneWorld.h"

#include "VoxReader.h"
#include "VoxelStamp.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <tuple>

namespace Nox::Voxel
{
    VoxelSceneWorld::VoxelSceneWorld(const VoxelSceneWorldDesc& desc)
        : m_Desc(desc)
    {
        m_Thread = std::thread([this]() { Build(); });
    }

    VoxelSceneWorld::~VoxelSceneWorld()
    {
        if (m_Thread.joinable())
            m_Thread.join();
    }

    void VoxelSceneWorld::Build()
    {
        const auto start = std::chrono::steady_clock::now();
        VoxelWorldSettings settings;
        settings.VoxelSize = std::clamp(m_Desc.VoxelSize, 0.05f, 1.0f);
        settings.Seed = m_Desc.Seed;

        std::shared_ptr<const VoxelGenerator> generator;
        if (m_Desc.Terrain)
            generator = std::make_shared<VoxelGenerator>(MakeDefaultTerrain(m_Table), settings.VoxelSize, settings.Seed);
        m_World = std::make_unique<VoxelWorld>(settings, generator);

        // The region: every column of it, from one chunk below its lowest surface to its highest (chunks above are empty, chunks further
        // down solid and enclosed -- nothing to draw until digging reaches them, VX5).
        const int32_t radius = std::clamp(m_Desc.RegionRadius, 1, 32);
        if (generator)
        {
            int32_t lowest = std::numeric_limits<int32_t>::max(), highest = std::numeric_limits<int32_t>::min();
            for (int32_t z = -radius; z < radius; ++z)
                for (int32_t x = -radius; x < radius; ++x)
                    if (const ColumnHeights* column = m_World->Column(x, z))
                    {
                        lowest = std::min(lowest, column->MinSurface);
                        highest = std::max(highest, column->MaxSurface);
                    }
            if (lowest <= highest)
                m_World->LoadRegion(glm::ivec3(-radius, FloorDiv(lowest, ChunkSize) - 1, -radius),
                                    glm::ivec3(radius - 1, FloorDiv(highest, ChunkSize), radius - 1));
        }

        if (!m_Desc.StampFile.empty())
        {
            Vox::Scene scene;
            std::string error;
            if (!Vox::ReadVoxFile(m_Desc.StampFile, scene, error))
                m_Warning = "the stamp " + m_Desc.StampFile.filename().string() + " could not be read: " + error;
            else
            {
                StampOptions options;
                options.Origin = m_Desc.StampPosition;
                options.Pivot = StampPivot::BottomCenter;
                options.Materials = StampMaterials::AddEntries;
                options.NamePrefix = m_Desc.StampFile.stem().string();
                if (m_Desc.StampOnTerrain && generator)
                {
                    const glm::ivec3 chunk = ChunkOf(glm::ivec3(m_Desc.StampPosition.x, 0, m_Desc.StampPosition.z));
                    const glm::ivec3 local = LocalOf(glm::ivec3(m_Desc.StampPosition.x, 0, m_Desc.StampPosition.z));
                    if (const ColumnHeights* column = m_World->Column(chunk.x, chunk.z))
                        options.Origin.y += column->Heights[local.x + local.z * ChunkSize] + 1; // on top of the surface voxel
                }
                m_StampedVoxels = StampVoxScene(*m_World, m_Table, scene, options).Voxels;
            }
        }

        // Chunks nearest the origin first: they are uploaded first (a few a frame), so the middle of the world appears first.
        std::vector<glm::ivec3> positions;
        m_World->ForEachChunk([&positions](const glm::ivec3& chunk, const VoxelChunk& data)
        {
            if (!data.IsEmpty())
                positions.push_back(chunk);
        });
        std::sort(positions.begin(), positions.end(), [](const glm::ivec3& a, const glm::ivec3& b)
        {
            const int64_t da = int64_t(a.x) * a.x + int64_t(a.z) * a.z, db = int64_t(b.x) * b.x + int64_t(b.z) * b.z;
            return da != db ? da < db : std::tie(a.y, a.x, a.z) < std::tie(b.y, b.x, b.z);
        });
        std::vector<Gpu::PackedChunk> chunks;
        chunks.reserve(positions.size());
        for (const glm::ivec3& chunk : positions)
            if (std::optional<Gpu::PackedChunk> packed = Gpu::PackChunk(*m_World, chunk))
                chunks.push_back(std::move(*packed));
        m_Packed = Gpu::AssembleWorld(chunks);
        m_Materials = Gpu::PackMaterials(m_Table);
        m_BuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        m_Ready.store(true, std::memory_order_release);
    }
}
