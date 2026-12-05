#include "GltfVoxelizer.h"

#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Voxel/MeshVoxelizer.h"
#include "NoxCore/Voxel/VoxWriter.h"

#include "tiny_gltf_v3.h"
#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <map>

namespace Nox
{
    // MeshImporter.cpp (the same accessor reading: float and normalized integer components, sparse accessors).
    std::vector<float> GltfAccessorFloats(const tg3_model& model, int64_t accessorIndex, uint32_t components);

    namespace
    {
        bool KeyIs(const tg3_str& key, std::string_view name)
        {
            return key.len == name.size() && std::strncmp(key.data, name.data(), name.size()) == 0;
        }

        int32_t Attribute(const tg3_primitive& primitive, std::string_view name)
        {
            for (uint32_t a = 0; a < primitive.attributes_count; ++a)
                if (KeyIs(primitive.attributes[a].key, name))
                    return primitive.attributes[a].value;
            return -1;
        }

        // An index accessor (unsigned byte / short / int) as uint32s; empty when it cannot be read.
        std::vector<uint32_t> ReadIndices(const tg3_model& model, int32_t accessorIndex)
        {
            std::vector<uint32_t> out;
            if (accessorIndex < 0 || accessorIndex >= static_cast<int32_t>(model.accessors_count))
                return out;
            const tg3_accessor& accessor = model.accessors[accessorIndex];
            const uint32_t size = accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_BYTE ? 1u
                                : accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_SHORT ? 2u
                                : accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_INT ? 4u : 0u;
            if (size == 0 || accessor.buffer_view < 0 || accessor.buffer_view >= static_cast<int32_t>(model.buffer_views_count))
                return out;
            const tg3_buffer_view& view = model.buffer_views[accessor.buffer_view];
            if (view.buffer < 0 || view.buffer >= static_cast<int32_t>(model.buffers_count))
                return out;
            const tg3_buffer& buffer = model.buffers[view.buffer];
            const uint64_t stride = view.byte_stride != 0 ? view.byte_stride : size;
            const uint64_t start = view.byte_offset + accessor.byte_offset;
            if (accessor.count == 0 || start + stride * (accessor.count - 1) + size > buffer.data.count)
                return out;
            out.resize(accessor.count);
            for (uint64_t i = 0; i < accessor.count; ++i)
            {
                uint32_t value = 0;
                std::memcpy(&value, buffer.data.data + start + stride * i, size); // (little endian: the low bytes)
                out[i] = value;
            }
            return out;
        }

        glm::mat4 LocalMatrix(const tg3_node& node)
        {
            if (node.has_matrix)
            {
                glm::mat4 matrix(1.0f);
                for (int column = 0; column < 4; ++column)
                    for (int row = 0; row < 4; ++row)
                        matrix[column][row] = static_cast<float>(node.matrix[column * 4 + row]);
                return matrix;
            }
            const glm::quat rotation(static_cast<float>(node.rotation[3]), static_cast<float>(node.rotation[0]), static_cast<float>(node.rotation[1]),
                                     static_cast<float>(node.rotation[2]));
            return glm::translate(glm::mat4(1.0f), glm::vec3(static_cast<float>(node.translation[0]), static_cast<float>(node.translation[1]),
                                                             static_cast<float>(node.translation[2]))) *
                   glm::mat4_cast(rotation) *
                   glm::scale(glm::mat4(1.0f), glm::vec3(static_cast<float>(node.scale[0]), static_cast<float>(node.scale[1]), static_cast<float>(node.scale[2])));
        }

        std::vector<uint8_t> DecodeBase64(std::string_view text)
        {
            static constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::vector<uint8_t> out;
            uint32_t bits = 0;
            int count = 0;
            for (char c : text)
            {
                const size_t value = alphabet.find(c);
                if (value == std::string_view::npos)
                    continue; // (padding, line breaks)
                bits = (bits << 6) | static_cast<uint32_t>(value);
                count += 6;
                if (count >= 8)
                {
                    count -= 8;
                    out.push_back(static_cast<uint8_t>((bits >> count) & 0xFFu));
                }
            }
            return out;
        }

        std::string DecodeUri(std::string_view uri)
        {
            std::string out;
            for (size_t i = 0; i < uri.size(); ++i)
            {
                if (uri[i] == '%' && i + 2 < uri.size())
                {
                    out.push_back(static_cast<char>(std::stoi(std::string(uri.substr(i + 1, 2)), nullptr, 16)));
                    i += 2;
                }
                else
                    out.push_back(uri[i]);
            }
            return out;
        }

        // An image's encoded bytes: in the file (a .glb's buffer view, a data: URI) or beside it (a relative URI).
        std::vector<uint8_t> ImageBytes(const tg3_model& model, const tg3_image& image, const std::filesystem::path& folder)
        {
            if (image.image.data && image.image.count > 0)
                return std::vector<uint8_t>(image.image.data, image.image.data + image.image.count);
            if (image.buffer_view >= 0 && image.buffer_view < static_cast<int32_t>(model.buffer_views_count))
            {
                const tg3_buffer_view& view = model.buffer_views[image.buffer_view];
                if (view.buffer >= 0 && view.buffer < static_cast<int32_t>(model.buffers_count) &&
                    view.byte_offset + view.byte_length <= model.buffers[view.buffer].data.count)
                {
                    const uint8_t* data = model.buffers[view.buffer].data.data + view.byte_offset;
                    return std::vector<uint8_t>(data, data + view.byte_length);
                }
                return {};
            }
            if (!image.uri.data || image.uri.len == 0)
                return {};
            const std::string_view uri(image.uri.data, image.uri.len);
            if (uri.starts_with("data:"))
            {
                const size_t comma = uri.find(',');
                return comma == std::string_view::npos ? std::vector<uint8_t>{} : DecodeBase64(uri.substr(comma + 1));
            }
            std::ifstream file(folder / std::filesystem::u8path(DecodeUri(uri)), std::ios::binary);
            return file ? std::vector<uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()) : std::vector<uint8_t>{};
        }
    }

    bool GltfModelSize(const std::filesystem::path& gltf, glm::vec3& size)
    {
        const MeshImporter::GltfContent content = MeshImporter::InspectGltf(gltf);
        if (!content.HasBounds)
            return false;
        size = content.BoundsMax - content.BoundsMin;
        return true;
    }

    bool VoxelizeGltfToVox(const std::filesystem::path& gltf, const std::filesystem::path& vox, const GltfVoxelizeOptions& options,
                           GltfVoxelizeResult& result, std::string& error)
    {
        result = {};
        tg3_parse_options parseOptions;
        tg3_error_stack errors;
        tg3_model model;
        tg3_parse_options_init(&parseOptions);
        tg3_error_stack_init(&errors);
        parseOptions.images_as_is = 1; // (decoded here, only the base colour textures)
        if (tg3_parse_file(&model, &errors, gltf.string().c_str(), gltf.string().size(), &parseOptions) != TG3_OK)
        {
            tg3_error_stack_free(&errors);
            error = "cannot read " + gltf.filename().string();
            return false;
        }

        // Materials and their base colour textures (decoded once each, by image).
        std::vector<Voxel::VoxelizerMaterial> materials(model.materials_count);
        std::vector<Voxel::VoxelizerTexture> textures;
        std::map<int32_t, int32_t> textureOfImage;
        for (uint32_t m = 0; m < model.materials_count; ++m)
        {
            const tg3_pbr_metallic_roughness& pbr = model.materials[m].pbr_metallic_roughness;
            materials[m].BaseColor = glm::vec4(static_cast<float>(pbr.base_color_factor[0]), static_cast<float>(pbr.base_color_factor[1]),
                                               static_cast<float>(pbr.base_color_factor[2]), static_cast<float>(pbr.base_color_factor[3]));
            const int32_t textureIndex = pbr.base_color_texture.index;
            if (textureIndex < 0 || textureIndex >= static_cast<int32_t>(model.textures_count))
                continue;
            const int32_t imageIndex = model.textures[textureIndex].source;
            if (imageIndex < 0 || imageIndex >= static_cast<int32_t>(model.images_count))
            {
                ++result.TexturesMissing;
                continue;
            }
            if (const auto found = textureOfImage.find(imageIndex); found != textureOfImage.end())
            {
                materials[m].BaseColorTexture = found->second;
                continue;
            }
            const std::vector<uint8_t> bytes = ImageBytes(model, model.images[imageIndex], gltf.parent_path());
            int width = 0, height = 0, channels = 0;
            stbi_uc* pixels = bytes.empty() ? nullptr
                                            : stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, STBI_rgb_alpha);
            if (!pixels)
            {
                ++result.TexturesMissing; // (KTX2 / WebP / a missing file: the factor alone)
                textureOfImage[imageIndex] = -1;
                continue;
            }
            Voxel::VoxelizerTexture texture;
            texture.Width = width;
            texture.Height = height;
            texture.Rgba.assign(pixels, pixels + static_cast<size_t>(width) * height * 4);
            stbi_image_free(pixels);
            textureOfImage[imageIndex] = static_cast<int32_t>(textures.size());
            materials[m].BaseColorTexture = static_cast<int32_t>(textures.size());
            textures.push_back(std::move(texture));
            ++result.TexturesRead;
        }

        // The imported scene's meshes through their node transforms (as the mesh import takes them), in metres x ImportScale.
        std::vector<Voxel::VoxelizerTriangle> triangles;
        const glm::mat4 scale = glm::scale(glm::mat4(1.0f), glm::vec3(options.ImportScale));
        auto addMesh = [&](int32_t meshIndex, const glm::mat4& world)
        {
            const tg3_mesh& mesh = model.meshes[meshIndex];
            for (uint32_t p = 0; p < mesh.primitives_count; ++p)
            {
                const tg3_primitive& primitive = mesh.primitives[p];
                if (primitive.mode != -1 && primitive.mode != TG3_MODE_TRIANGLES)
                    continue; // (points, lines, strips: not surfaces here)
                const std::vector<float> positions = GltfAccessorFloats(model, Attribute(primitive, "POSITION"), 3);
                if (positions.empty())
                    continue;
                const std::vector<float> uvs = GltfAccessorFloats(model, Attribute(primitive, "TEXCOORD_0"), 2);
                const int32_t colorAccessor = Attribute(primitive, "COLOR_0");
                const uint32_t colorComponents = colorAccessor >= 0 && colorAccessor < static_cast<int32_t>(model.accessors_count) &&
                                                         model.accessors[colorAccessor].type == TG3_TYPE_VEC3 ? 3u : 4u;
                const std::vector<float> colors = GltfAccessorFloats(model, colorAccessor, colorComponents);
                const size_t vertexCount = positions.size() / 3;
                std::vector<uint32_t> indices = primitive.indices >= 0 ? ReadIndices(model, primitive.indices) : std::vector<uint32_t>{};
                if (primitive.indices < 0)
                {
                    indices.resize(vertexCount);
                    for (size_t i = 0; i < vertexCount; ++i)
                        indices[i] = static_cast<uint32_t>(i);
                }
                const bool mirrored = glm::determinant(glm::mat3(world)) < 0.0f; // (a negative scale turns the winding over)
                for (size_t i = 0; i + 2 < indices.size(); i += 3)
                {
                    Voxel::VoxelizerTriangle triangle;
                    triangle.Material = primitive.material;
                    bool valid = true;
                    for (int k = 0; k < 3; ++k)
                    {
                        const uint32_t v = indices[i + (mirrored && k > 0 ? 3 - k : k)];
                        if (v >= vertexCount)
                        {
                            valid = false;
                            break;
                        }
                        triangle.Positions[k] = glm::vec3(world * glm::vec4(positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2], 1.0f));
                        if (v * 2 + 1 < uvs.size())
                            triangle.UVs[k] = glm::vec2(uvs[v * 2], uvs[v * 2 + 1]);
                        if ((v + 1) * colorComponents <= colors.size())
                            triangle.Colors[k] = glm::vec4(colors[v * colorComponents], colors[v * colorComponents + 1], colors[v * colorComponents + 2],
                                                           colorComponents == 4 ? colors[v * colorComponents + 3] : 1.0f);
                    }
                    if (valid)
                        triangles.push_back(triangle);
                }
            }
        };
        std::function<void(int32_t, const glm::mat4&, int)> visit = [&](int32_t nodeIndex, const glm::mat4& parent, int depth)
        {
            if (nodeIndex < 0 || nodeIndex >= static_cast<int32_t>(model.nodes_count) || depth > 64)
                return;
            const tg3_node& node = model.nodes[nodeIndex];
            const glm::mat4 world = parent * LocalMatrix(node);
            if (node.mesh >= 0 && node.mesh < static_cast<int32_t>(model.meshes_count))
                addMesh(node.mesh, world);
            for (uint32_t c = 0; c < node.children_count; ++c)
                visit(node.children[c], world, depth + 1);
        };
        if (model.nodes_count == 0)
        {
            for (uint32_t m = 0; m < model.meshes_count; ++m)
                addMesh(static_cast<int32_t>(m), scale);
        }
        else
        {
            const int32_t sceneIndex = model.scenes_count == 0 ? -1 : (model.default_scene >= 0 && model.default_scene < static_cast<int32_t>(model.scenes_count) ? model.default_scene : 0);
            if (sceneIndex >= 0)
                for (uint32_t n = 0; n < model.scenes[sceneIndex].nodes_count; ++n)
                    visit(model.scenes[sceneIndex].nodes[n], scale, 0);
            else
            {
                std::vector<bool> isChild(model.nodes_count, false);
                for (uint32_t n = 0; n < model.nodes_count; ++n)
                    for (uint32_t c = 0; c < model.nodes[n].children_count; ++c)
                        if (model.nodes[n].children[c] >= 0 && model.nodes[n].children[c] < static_cast<int32_t>(model.nodes_count))
                            isChild[model.nodes[n].children[c]] = true;
                for (uint32_t n = 0; n < model.nodes_count; ++n)
                    if (!isChild[n])
                        visit(static_cast<int32_t>(n), scale, 0);
            }
        }
        tg3_model_free(&model);
        tg3_error_stack_free(&errors);
        result.Triangles = static_cast<uint32_t>(triangles.size());

        Voxel::VoxelizeSettings settings;
        settings.VoxelSize = options.VoxelSizeMeters;
        settings.SolidInside = options.SolidInside;
        settings.MaxSide = 258; // (256 voxels and the room around them)
        Voxel::VoxelizedModel voxelized;
        if (!Voxel::VoxelizeMesh(triangles, materials, textures, settings, voxelized, error))
            return false;
        Vox::Model voxModel;
        std::array<uint32_t, 256> palette{};
        if (!Vox::ModelFromVoxelized(voxelized, voxModel, palette, error))
            return false;
        if (!Vox::WriteVoxFile(vox, { voxModel }, palette, error))
            return false;
        result.Size = glm::ivec3(voxModel.SizeX, voxModel.SizeZ, voxModel.SizeY); // (engine axes: .vox z is up)
        result.Voxels = voxModel.VoxelCount;
        result.SurfaceVoxels = voxelized.SurfaceVoxels;
        result.InsideVoxels = voxelized.InsideVoxels;
        std::array<bool, 256> used{};
        for (uint8_t index : voxModel.Voxels)
            used[index] = true;
        for (int i = 1; i < 256; ++i)
            result.Colors += used[i] ? 1u : 0u;
        NOX_CORE_INFO("glTF to voxels: {} -> {} ({} x {} x {} voxels, {} solid: {} on the surface, {} inside; {} colours; {} triangles; {} textures read{})",
                      gltf.filename().string(), vox.filename().string(), result.Size.x, result.Size.y, result.Size.z, result.Voxels,
                      result.SurfaceVoxels, result.InsideVoxels, result.Colors, result.Triangles, result.TexturesRead,
                      result.TexturesMissing ? std::format(", {} not readable (their factor used)", result.TexturesMissing) : std::string());
        return true;
    }
}
