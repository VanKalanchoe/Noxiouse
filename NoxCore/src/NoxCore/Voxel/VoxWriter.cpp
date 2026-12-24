#include "VoxWriter.h"

#include "MeshVoxelizer.h"

#include <algorithm>
#include <cmath>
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

        void PutString(std::vector<uint8_t>& out, const std::string& text)
        {
            Put32(out, static_cast<uint32_t>(text.size()));
            out.insert(out.end(), text.begin(), text.end());
        }

        void PutDict(std::vector<uint8_t>& out, const std::vector<std::pair<std::string, std::string>>& entries)
        {
            Put32(out, static_cast<uint32_t>(entries.size()));
            for (const auto& [key, value] : entries)
            {
                PutString(out, key);
                PutString(out, value);
            }
        }

        // SIZE and XYZI per model.
        bool PutModels(std::vector<uint8_t>& children, const std::vector<Model>& models, std::string& error);

        void PutPalette(std::vector<uint8_t>& children, const std::array<uint32_t, 256>& palette)
        {
            // RGBA: entry k is colour index k + 1 (the 256th unused).
            std::vector<uint8_t> rgba;
            for (int k = 0; k < 256; ++k)
                Put32(rgba, k + 1 < 256 ? palette[k + 1] : 0u);
            PutChunk(children, "RGBA", rgba);
        }

        void PutFile(std::vector<uint8_t>& bytes, const std::vector<uint8_t>& children)
        {
            bytes.clear();
            bytes.reserve(children.size() + 20);
            PutId(bytes, "VOX ");
            Put32(bytes, 150);
            PutId(bytes, "MAIN");
            Put32(bytes, 0);
            Put32(bytes, static_cast<uint32_t>(children.size()));
            bytes.insert(bytes.end(), children.begin(), children.end());
        }

        bool WriteBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes, std::string& error)
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (file)
                file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            file.close();
            if (!file)
                error = "cannot write " + path.string();
            return !!file;
        }
    }

    bool WriteVox(const std::vector<Model>& models, const std::array<uint32_t, 256>& palette, std::vector<uint8_t>& bytes, std::string& error)
    {
        std::vector<uint8_t> children;
        if (!PutModels(children, models, error))
            return false;
        PutPalette(children, palette);
        PutFile(bytes, children);
        return true;
    }

    bool WriteVoxFile(const std::filesystem::path& path, const std::vector<Model>& models, const std::array<uint32_t, 256>& palette, std::string& error)
    {
        std::vector<uint8_t> bytes;
        return WriteVox(models, palette, bytes, error) && WriteBytes(path, bytes, error);
    }

    bool WriteVoxScene(const Scene& scene, std::vector<uint8_t>& bytes, std::string& error)
    {
        std::vector<uint8_t> children;
        if (!PutModels(children, scene.Models, error))
            return false;
        // The scene graph: the root transform (0), a group (1), and per instance a transform and a shape.
        auto transform = [&children](uint32_t id, uint32_t child, const std::string& name, uint32_t layer, const std::vector<std::pair<std::string, std::string>>& frame)
        {
            std::vector<uint8_t> node;
            Put32(node, id);
            PutDict(node, name.empty() ? std::vector<std::pair<std::string, std::string>>{} : std::vector<std::pair<std::string, std::string>>{ { "_name", name } });
            Put32(node, child);
            Put32(node, 0xFFFFFFFFu); // reserved
            Put32(node, layer);
            Put32(node, 1);
            PutDict(node, frame);
            PutChunk(children, "nTRN", node);
        };
        transform(0, 1, "", 0xFFFFFFFFu, {});
        std::vector<uint8_t> group;
        Put32(group, 1);
        PutDict(group, {});
        Put32(group, static_cast<uint32_t>(scene.Instances.size()));
        for (size_t i = 0; i < scene.Instances.size(); ++i)
            Put32(group, static_cast<uint32_t>(2 + i * 2));
        PutChunk(children, "nGRP", group);
        for (size_t i = 0; i < scene.Instances.size(); ++i)
        {
            const Instance& instance = scene.Instances[i];
            if (instance.ModelIndex >= scene.Models.size())
            {
                error = "an instance names a model the scene does not have";
                return false;
            }
            const uint32_t id = static_cast<uint32_t>(2 + i * 2);
            transform(id, id + 1, instance.Name, 0, { { "_r", std::to_string(instance.Rotate.ToByte()) },
                                                      { "_t", std::format("{} {} {}", instance.Translation[0], instance.Translation[1], instance.Translation[2]) } });
            std::vector<uint8_t> shape;
            Put32(shape, id + 1);
            PutDict(shape, {});
            Put32(shape, 1);
            Put32(shape, instance.ModelIndex);
            PutDict(shape, {});
            PutChunk(children, "nSHP", shape);
        }
        PutPalette(children, scene.Palette);
        for (int index = 1; index < 256; ++index)
        {
            const Material& material = scene.Materials[index];
            std::vector<std::pair<std::string, std::string>> values;
            if (material.Type == MaterialType::Glass)
                values = { { "_type", "_glass" }, { "_trans", std::format("{:.3f}", material.Transparency) }, { "_rough", std::format("{:.3f}", material.Roughness) },
                           { "_ri", std::format("{:.3f}", material.IOR) }, { "_ior", std::format("{:.3f}", material.IOR - 1.0f) } };
            else if (material.Type == MaterialType::Emit)
                values = { { "_type", "_emit" }, { "_emit", std::format("{:.4f}", material.Emission) }, { "_flux", std::format("{:g}", material.Flux) } };
            else if (material.Type == MaterialType::Metal)
                values = { { "_type", "_metal" }, { "_metal", std::format("{:.3f}", material.Metallic) }, { "_rough", std::format("{:.3f}", material.Roughness) } };
            else
                continue; // (MagicaVoxel's default: diffuse)
            std::vector<uint8_t> chunk;
            Put32(chunk, static_cast<uint32_t>(index));
            PutDict(chunk, values);
            PutChunk(children, "MATL", chunk);
        }
        PutFile(bytes, children);
        return true;
    }

    bool WriteVoxSceneFile(const std::filesystem::path& path, const Scene& scene, std::string& error)
    {
        std::vector<uint8_t> bytes;
        return WriteVoxScene(scene, bytes, error) && WriteBytes(path, bytes, error);
    }

    namespace
    {
    bool PutModels(std::vector<uint8_t>& children, const std::vector<Model>& models, std::string& error)
    {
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
        return true;
    }
    }

    Scene SceneFromVoxelized(const Voxel::VoxelizedScene& voxelized)
    {
        Scene scene;
        scene.Version = 150;
        scene.HasPaletteChunk = scene.HasSceneGraph = true;
        scene.Palette = DefaultPalette();
        for (uint32_t i = 1; i <= voxelized.Colors && i < 256; ++i)
        {
            const uint32_t color = voxelized.Palette[i];
            scene.Palette[i] = color | 0xFF000000u;
            Material& material = scene.Materials[i];
            const Voxel::VoxelKind kind = Voxel::KindOf(color);
            if (kind == Voxel::VoxelKind::Glass)
            {
                material.Type = MaterialType::Glass;
                material.Transparency = Voxel::GlassTransparency(color);
                material.Roughness = 0.05f;
                material.IOR = 1.5f;
            }
            else if (kind == Voxel::VoxelKind::Metal)
            {
                material.Type = MaterialType::Metal;
                material.Metallic = 1.0f;
                material.Roughness = Voxel::MetalRoughness(color);
            }
            else if (kind == Voxel::VoxelKind::Light)
            {
                // strength = _emit x 2^(_flux + 1), _emit at most 1 and _flux a whole number 0 .. 4 (MagicaVoxel's Emission and Power).
                const float strength = Voxel::LightStrength(color);
                material.Type = MaterialType::Emit;
                material.Flux = 0.0f;
                while (material.Flux < 4.0f && strength > std::exp2(material.Flux + 1.0f))
                    material.Flux += 1.0f;
                material.Emission = std::min(strength / std::exp2(material.Flux + 1.0f), 1.0f);
            }
            scene.HasMaterials = scene.HasMaterials || kind != Voxel::VoxelKind::Surface;
        }
        // Z up: .vox (x, y, z) = mesh (x, -z - 1, y), the whole centred on the origin with its lowest voxels at 0.
        const glm::ivec3 middle(voxelized.Low.x + voxelized.Size.x / 2, voxelized.Low.y, voxelized.Low.z + voxelized.Size.z / 2);
        for (const Voxel::VoxelizedPiece& piece : voxelized.Pieces)
        {
            Model& model = scene.Models.emplace_back();
            model.SizeX = piece.Size.x;
            model.SizeY = piece.Size.z;
            model.SizeZ = piece.Size.y;
            model.VoxelCount = static_cast<uint32_t>(piece.Voxels);
            model.Voxels.assign(piece.Indices.size(), 0);
            size_t from = 0;
            for (int32_t z = 0; z < piece.Size.z; ++z)
                for (int32_t y = 0; y < piece.Size.y; ++y, from += static_cast<size_t>(piece.Size.x))
                    std::copy_n(piece.Indices.begin() + static_cast<std::ptrdiff_t>(from), piece.Size.x,
                                model.Voxels.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(model.SizeX) *
                                    (static_cast<size_t>(piece.Size.z - 1 - z) + static_cast<size_t>(model.SizeY) * static_cast<size_t>(y))));
            Instance& instance = scene.Instances.emplace_back();
            instance.ModelIndex = static_cast<uint32_t>(scene.Models.size() - 1);
            instance.Layer = 0;
            const glm::ivec3 low = piece.Low - middle;
            instance.Translation = { low.x + model.SizeX / 2, -(low.z + piece.Size.z) + model.SizeY / 2, low.y + model.SizeZ / 2 };
        }
        return scene;
    }
}
