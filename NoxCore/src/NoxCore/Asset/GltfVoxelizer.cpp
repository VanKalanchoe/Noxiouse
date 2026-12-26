#include "GltfVoxelizer.h"

#include "NoxCore/Asset/MeshImporter.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Voxel/MeshVoxelizer.h"
#include "NoxCore/Voxel/VoxWriter.h"

#include "NoxCore/Renderer/tinyddsloader.h"
#include "tiny_gltf_v3.h"
#include <bcdec.h>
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

        const tg3_value* Member(const tg3_value* object, std::string_view name)
        {
            if (object && object->type == TG3_VALUE_OBJECT)
                for (uint32_t i = 0; i < object->object_count; ++i)
                    if (KeyIs(object->object_data[i].key, name))
                        return &object->object_data[i].value;
            return nullptr;
        }

        float Number(const tg3_value* value, float fallback)
        {
            return !value ? fallback : value->type == TG3_VALUE_REAL ? static_cast<float>(value->real_val) : value->type == TG3_VALUE_INT ? static_cast<float>(value->int_val) : fallback;
        }

        template <typename Extended>
        const tg3_value* Extension(const Extended& of, std::string_view name)
        {
            for (uint32_t i = 0; i < of.ext.extensions_count; ++i)
                if (KeyIs(of.ext.extensions[i].name, name))
                    return &of.ext.extensions[i].value;
            return nullptr;
        }

        // A .dds with block-compressed colours: its first copy no larger than `maxSide` (every one of its smaller copies is in the file).
        bool DecodeDds(const std::vector<uint8_t>& bytes, int32_t maxSide, Voxel::VoxelizerTexture& out)
        {
            using Dds = tinyddsloader::DDSFile;
            Dds dds;
            if (dds.Load(bytes.data(), bytes.size()) != tinyddsloader::Result::Success)
                return false;
            uint32_t level = 0;
            while (level + 1 < dds.GetMipCount() && std::max(dds.GetWidth() >> level, dds.GetHeight() >> level) > static_cast<uint32_t>(maxSide))
                ++level;
            const Dds::ImageData* image = dds.GetImageData(level, 0);
            if (!image)
                return false;
            void (*decode)(const void*, void*, int) = nullptr;
            size_t blockBytes = 16;
            switch (dds.GetFormat())
            {
            case Dds::DXGIFormat::BC1_Typeless:
            case Dds::DXGIFormat::BC1_UNorm:
            case Dds::DXGIFormat::BC1_UNorm_SRGB: decode = bcdec_bc1; blockBytes = 8; break;
            case Dds::DXGIFormat::BC2_Typeless:
            case Dds::DXGIFormat::BC2_UNorm:
            case Dds::DXGIFormat::BC2_UNorm_SRGB: decode = bcdec_bc2; break;
            case Dds::DXGIFormat::BC3_Typeless:
            case Dds::DXGIFormat::BC3_UNorm:
            case Dds::DXGIFormat::BC3_UNorm_SRGB: decode = bcdec_bc3; break;
            case Dds::DXGIFormat::BC7_Typeless:
            case Dds::DXGIFormat::BC7_UNorm:
            case Dds::DXGIFormat::BC7_UNorm_SRGB: decode = bcdec_bc7; break;
            default: return false;
            }
            out.Width = static_cast<int32_t>(image->m_width);
            out.Height = static_cast<int32_t>(image->m_height);
            const int32_t blocksX = (out.Width + 3) / 4, blocksY = (out.Height + 3) / 4;
            if (image->m_memSlicePitch < static_cast<size_t>(blocksX) * blocksY * blockBytes)
                return false;
            out.Rgba.assign(static_cast<size_t>(out.Width) * out.Height * 4, 0);
            const uint8_t* block = static_cast<const uint8_t*>(image->m_mem);
            uint8_t texels[64];
            for (int32_t by = 0; by < blocksY; ++by)
                for (int32_t bx = 0; bx < blocksX; ++bx, block += blockBytes)
                {
                    decode(block, texels, 16);
                    for (int32_t y = 0; y < 4 && by * 4 + y < out.Height; ++y)
                        std::memcpy(out.Rgba.data() + (static_cast<size_t>(by * 4 + y) * out.Width + bx * 4) * 4, texels + y * 16,
                                    static_cast<size_t>(std::min(4, out.Width - bx * 4)) * 4);
                }
            return true;
        }

        // Halved (each texel the average of four) until it is no larger than `maxSide`: a voxel covers many texels anyway.
        void ShrinkTo(Voxel::VoxelizerTexture& texture, int32_t maxSide)
        {
            while (std::max(texture.Width, texture.Height) > maxSide && texture.Width > 1 && texture.Height > 1)
            {
                Voxel::VoxelizerTexture half;
                half.Width = texture.Width / 2;
                half.Height = texture.Height / 2;
                half.Rgba.resize(static_cast<size_t>(half.Width) * half.Height * 4);
                for (int32_t y = 0; y < half.Height; ++y)
                    for (int32_t x = 0; x < half.Width; ++x)
                        for (int c = 0; c < 4; ++c)
                        {
                            const uint8_t* p = texture.Rgba.data() + (static_cast<size_t>(y * 2) * texture.Width + x * 2) * 4 + c;
                            const size_t row = static_cast<size_t>(texture.Width) * 4;
                            half.Rgba[(static_cast<size_t>(y) * half.Width + x) * 4 + c] = static_cast<uint8_t>((p[0] + p[4] + p[row] + p[row + 4] + 2) / 4);
                        }
                texture = std::move(half);
            }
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

        // Materials and their textures (decoded once each, by image; many textures: smaller copies of them, for the memory).
        std::vector<Voxel::VoxelizerMaterial> materials(model.materials_count);
        std::vector<Voxel::VoxelizerTexture> textures;
        std::map<int32_t, int32_t> textureOfImage;
        const int32_t maxSide = model.textures_count > 64 ? 512 : 1024;
        auto textureAt = [&](int32_t textureIndex) -> int32_t
        {
            if (textureIndex < 0 || textureIndex >= static_cast<int32_t>(model.textures_count))
                return -1;
            const tg3_texture& source = model.textures[textureIndex];
            const int32_t dds = static_cast<int32_t>(Number(Member(Extension(source, "MSFT_texture_dds"), "source"), -1.0f));
            for (const int32_t imageIndex : { source.source, dds })
            {
                if (imageIndex < 0 || imageIndex >= static_cast<int32_t>(model.images_count))
                    continue;
                if (const auto found = textureOfImage.find(imageIndex); found != textureOfImage.end())
                {
                    if (found->second >= 0)
                        return found->second;
                    continue;
                }
                std::vector<uint8_t> bytes = ImageBytes(model, model.images[imageIndex], gltf.parent_path());
                if (const tg3_str& uri = model.images[imageIndex].uri; bytes.empty() && uri.data && uri.len > 0)
                {
                    // (A .dds of the same name in place of a missing .png, as the mesh import takes it.)
                    std::filesystem::path other = gltf.parent_path() / std::filesystem::u8path(DecodeUri(std::string_view(uri.data, uri.len)));
                    other.replace_extension(".dds");
                    if (std::ifstream file(other, std::ios::binary); file)
                        bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
                }
                Voxel::VoxelizerTexture texture;
                if (bytes.size() > 4 && std::memcmp(bytes.data(), "DDS ", 4) == 0)
                {
                    if (!DecodeDds(bytes, maxSide, texture))
                        texture = {};
                }
                else if (!bytes.empty())
                {
                    int width = 0, height = 0, channels = 0;
                    if (stbi_uc* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, STBI_rgb_alpha))
                    {
                        texture.Width = width;
                        texture.Height = height;
                        texture.Rgba.assign(pixels, pixels + static_cast<size_t>(width) * height * 4);
                        stbi_image_free(pixels);
                    }
                }
                if (texture.Rgba.empty())
                {
                    textureOfImage[imageIndex] = -1; // (KTX2 / WebP / a missing file)
                    continue;
                }
                ShrinkTo(texture, maxSide);
                textureOfImage[imageIndex] = static_cast<int32_t>(textures.size());
                textures.push_back(std::move(texture));
                ++result.TexturesRead;
                return static_cast<int32_t>(textures.size()) - 1;
            }
            ++result.TexturesMissing; // (the factor alone)
            return -1;
        };
        for (uint32_t m = 0; m < model.materials_count; ++m)
        {
            const tg3_material& source = model.materials[m];
            Voxel::VoxelizerMaterial& material = materials[m];
            const tg3_pbr_metallic_roughness& pbr = source.pbr_metallic_roughness;
            material.BaseColor = glm::vec4(static_cast<float>(pbr.base_color_factor[0]), static_cast<float>(pbr.base_color_factor[1]),
                                           static_cast<float>(pbr.base_color_factor[2]), static_cast<float>(pbr.base_color_factor[3]));
            material.BaseColorTexture = textureAt(pbr.base_color_texture.index);
            material.Metallic = static_cast<float>(pbr.metallic_factor);
            material.Roughness = static_cast<float>(pbr.roughness_factor);
            if (material.Metallic > 0.0f)
                material.MetallicTexture = textureAt(pbr.metallic_roughness_texture.index);
            if (const tg3_value* gloss = Extension(source, "KHR_materials_pbrSpecularGlossiness"))
            {
                // (The older workflow: a diffuse colour, and a reflection colour and gloss -- a metal is black but for its reflection.)
                material.BaseColor = glm::vec4(1.0f);
                material.Metallic = 0.0f;
                material.MetallicTexture = -1;
                material.Specular = glm::vec3(1.0f);
                if (const tg3_value* factor = Member(gloss, "specularFactor"); factor && factor->type == TG3_VALUE_ARRAY && factor->array_count >= 3)
                    for (int k = 0; k < 3; ++k)
                        material.Specular[k] = Number(&factor->array_data[k], 1.0f);
                material.Roughness = 1.0f - Number(Member(gloss, "glossinessFactor"), 1.0f);
                material.SpecularTexture = textureAt(static_cast<int32_t>(Number(Member(Member(gloss, "specularGlossinessTexture"), "index"), -1.0f)));
                if (const tg3_value* factor = Member(gloss, "diffuseFactor"); factor && factor->type == TG3_VALUE_ARRAY && factor->array_count >= 4)
                    for (int k = 0; k < 4; ++k)
                        material.BaseColor[k] = Number(&factor->array_data[k], 1.0f);
                material.BaseColorTexture = textureAt(static_cast<int32_t>(Number(Member(Member(gloss, "diffuseTexture"), "index"), -1.0f)));
            }
            if (KeyIs(source.alpha_mode, "MASK"))
                material.AlphaCutoff = static_cast<float>(source.alpha_cutoff);
            else if (!KeyIs(source.alpha_mode, "BLEND"))
                material.IgnoreAlpha = true;
            // Glass: seen through, but never so clear that its voxels cannot be seen.
            if (const float transmission = Number(Member(Extension(source, "KHR_materials_transmission"), "transmissionFactor"), 0.0f); transmission > 0.3f)
                material.Transparency = std::min(transmission, 0.8f);
            const float strength = Number(Member(Extension(source, "KHR_materials_emissive_strength"), "emissiveStrength"), 1.0f);
            material.Emission = glm::vec3(static_cast<float>(source.emissive_factor[0]), static_cast<float>(source.emissive_factor[1]), static_cast<float>(source.emissive_factor[2])) * strength;
            if (glm::any(glm::greaterThan(material.Emission, glm::vec3(0.0f))))
                material.EmissionTexture = textureAt(source.emissive_texture.index);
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
        settings.MaxSide = 2002; // (MagicaVoxel's world is 2000 voxels wide; and the room around them)
        Voxel::VoxelizedScene voxelized;
        if (!Voxel::VoxelizeScene(triangles, materials, textures, settings, voxelized, error))
            return false;
        triangles = {};
        textures = {};
        if (!Vox::WriteVoxSceneFile(vox, Vox::SceneFromVoxelized(voxelized), error))
            return false;
        result.Size = voxelized.Size;
        result.Voxels = voxelized.Voxels;
        result.SurfaceVoxels = voxelized.SurfaceVoxels;
        result.InsideVoxels = voxelized.InsideVoxels;
        result.Pieces = static_cast<uint32_t>(voxelized.Pieces.size());
        result.Colors = voxelized.Colors;
        NOX_CORE_INFO("glTF to voxels: {} -> {} ({} x {} x {} voxels, {} solid: {} on the surface, {} inside; {} models, {} colours; {} triangles; {} textures read{})",
                      gltf.filename().string(), vox.filename().string(), result.Size.x, result.Size.y, result.Size.z, result.Voxels,
                      result.SurfaceVoxels, result.InsideVoxels, result.Pieces, result.Colors, result.Triangles, result.TexturesRead,
                      result.TexturesMissing ? std::format(", {} not readable (their factor used)", result.TexturesMissing) : std::string());
        return true;
    }
}
