#include "VoxWriter.h"

#include "MeshVoxelizer.h"

#include <format>
#include <fstream>

namespace Nox::Vox
{
    namespace
    {
        void Put32(std::vector<uint8_t>& out, uint32_t value)
        {
            for (int i = 0; i < 4; ++i)
                out.push_back(static_cast<uint8_t>(value >> (8 * i)));
        }

        void PutId(std::vector<uint8_t>& out, const char (&id)[5])
        {
            out.insert(out.end(), id, id + 4);
        }

        // A chunk with content and no children.
        void PutChunk(std::vector<uint8_t>& out, const char (&id)[5], const std::vector<uint8_t>& content)
        {
            PutId(out, id);
            Put32(out, static_cast<uint32_t>(content.size()));
            Put32(out, 0);
            out.insert(out.end(), content.begin(), content.end());
        }
    }

    bool WriteVox(const std::vector<Model>& models, const std::array<uint32_t, 256>& palette, std::vector<uint8_t>& bytes, std::string& error)
    {
        std::vector<uint8_t> children;
        for (const Model& model : models)
        {
            if (model.SizeX <= 0 || model.SizeY <= 0 || model.SizeZ <= 0 || model.SizeX > 256 || model.SizeY > 256 || model.SizeZ > 256)
            {
                error = std::format("a .vox model is at most 256 voxels along a side (this one is {} x {} x {})", model.SizeX, model.SizeY, model.SizeZ);
                return false;
            }
            if (model.Voxels.size() != static_cast<size_t>(model.SizeX) * model.SizeY * model.SizeZ)
            {
                error = "a model's voxels do not match its size";
                return false;
            }
            std::vector<uint8_t> size;
            Put32(size, static_cast<uint32_t>(model.SizeX));
            Put32(size, static_cast<uint32_t>(model.SizeY));
            Put32(size, static_cast<uint32_t>(model.SizeZ));
            PutChunk(children, "SIZE", size);
            std::vector<uint8_t> xyzi;
            Put32(xyzi, 0);
            uint32_t count = 0;
            for (int32_t z = 0; z < model.SizeZ; ++z)
                for (int32_t y = 0; y < model.SizeY; ++y)
                    for (int32_t x = 0; x < model.SizeX; ++x)
                        if (const uint8_t index = model.At(x, y, z); index != 0)
                        {
                            xyzi.insert(xyzi.end(), { static_cast<uint8_t>(x), static_cast<uint8_t>(y), static_cast<uint8_t>(z), index });
                            ++count;
                        }
            for (int i = 0; i < 4; ++i)
                xyzi[i] = static_cast<uint8_t>(count >> (8 * i));
            PutChunk(children, "XYZI", xyzi);
        }
        // RGBA: entry k is colour index k + 1 (the 256th unused).
        std::vector<uint8_t> rgba;
        for (int k = 0; k < 256; ++k)
            Put32(rgba, k + 1 < 256 ? palette[k + 1] : 0u);
        PutChunk(children, "RGBA", rgba);

        bytes.clear();
        PutId(bytes, "VOX ");
        Put32(bytes, 150);
        PutId(bytes, "MAIN");
        Put32(bytes, 0);
        Put32(bytes, static_cast<uint32_t>(children.size()));
        bytes.insert(bytes.end(), children.begin(), children.end());
        return true;
    }

    bool WriteVoxFile(const std::filesystem::path& path, const std::vector<Model>& models, const std::array<uint32_t, 256>& palette, std::string& error)
    {
        std::vector<uint8_t> bytes;
        if (!WriteVox(models, palette, bytes, error))
            return false;
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            error = "cannot write " + path.string();
            return false;
        }
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!file)
        {
            error = "cannot write " + path.string();
            return false;
        }
        return true;
    }

    bool ModelFromVoxelized(const Voxel::VoxelizedModel& voxelized, Model& model, std::array<uint32_t, 256>& palette, std::string& error)
    {
        glm::ivec3 lo(std::numeric_limits<int32_t>::max()), hi(std::numeric_limits<int32_t>::min());
        for (int32_t z = 0; z < voxelized.Size.z; ++z)
            for (int32_t y = 0; y < voxelized.Size.y; ++y)
                for (int32_t x = 0; x < voxelized.Size.x; ++x)
                    if (voxelized.At(x, y, z) != 0)
                    {
                        lo = glm::min(lo, glm::ivec3(x, y, z));
                        hi = glm::max(hi, glm::ivec3(x, y, z));
                    }
        if (lo.x > hi.x)
        {
            error = "the model has no voxels";
            return false;
        }
        const glm::ivec3 extent = hi - lo + 1; // (mesh axes)
        if (glm::any(glm::greaterThan(extent, glm::ivec3(256))))
        {
            error = std::format("the model is {} x {} x {} voxels, a .vox model at most 256 along a side: choose fewer voxels", extent.x, extent.y, extent.z);
            return false;
        }
        std::vector<uint32_t> colors;
        std::vector<uint8_t> indices;
        Voxel::QuantizeColors(voxelized, 255, colors, indices);
        palette = DefaultPalette();
        for (size_t i = 0; i < colors.size() && i < 255; ++i)
            palette[i + 1] = colors[i];
        // Z up: .vox (x, y, z) = mesh (x, extent.z - 1 - z, y).
        model = {};
        model.SizeX = extent.x;
        model.SizeY = extent.z;
        model.SizeZ = extent.y;
        model.Voxels.assign(static_cast<size_t>(model.SizeX) * model.SizeY * model.SizeZ, 0);
        for (int32_t z = lo.z; z <= hi.z; ++z)
            for (int32_t y = lo.y; y <= hi.y; ++y)
                for (int32_t x = lo.x; x <= hi.x; ++x)
                {
                    const size_t cell = static_cast<size_t>(x) + static_cast<size_t>(voxelized.Size.x) * (static_cast<size_t>(y) + static_cast<size_t>(voxelized.Size.y) * static_cast<size_t>(z));
                    const uint8_t index = indices[cell];
                    if (index == 0)
                        continue;
                    const int32_t vx = x - lo.x, vy = extent.z - 1 - (z - lo.z), vz = y - lo.y;
                    model.Voxels[static_cast<size_t>(vx) + static_cast<size_t>(model.SizeX) * (static_cast<size_t>(vy) + static_cast<size_t>(model.SizeY) * static_cast<size_t>(vz))] = index;
                    ++model.VoxelCount;
                }
        return true;
    }
}
