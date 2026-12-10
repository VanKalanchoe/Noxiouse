#include "GltfFiles.h"

#include <algorithm>
#include <string_view>

#include "tiny_gltf_v3.h"

namespace Nox
{
    namespace
    {
        // A URI's %XX escapes (glTF URIs are RFC 3986: a space is %20).
        std::string DecodeUri(std::string_view uri)
        {
            std::string out;
            out.reserve(uri.size());
            auto hex = [](char c) -> int
            {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            for (size_t i = 0; i < uri.size(); ++i)
            {
                if (uri[i] == '%' && i + 2 < uri.size() && hex(uri[i + 1]) >= 0 && hex(uri[i + 2]) >= 0)
                {
                    out.push_back(static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2])));
                    i += 2;
                }
                else
                    out.push_back(uri[i]);
            }
            return out;
        }
    }

    bool GltfReferencedFiles(const std::filesystem::path& gltf, std::vector<GltfReferencedFile>& files, std::string& error)
    {
        files.clear();
        tg3_parse_options options;
        tg3_error_stack errors;
        tg3_model model;
        tg3_parse_options_init(&options);
        tg3_error_stack_init(&errors);
        options.images_as_is = 1; // (not decoded: only their names are wanted)
        const std::string path = gltf.string();
        if (tg3_parse_file(&model, &errors, path.c_str(), static_cast<uint32_t>(path.size()), &options) != TG3_OK)
        {
            error = "not readable as glTF";
            tg3_error_stack_free(&errors);
            return false;
        }
        auto add = [&files](const tg3_str& uri, bool image)
        {
            if (!uri.data || uri.len == 0)
                return;
            const std::string_view text(uri.data, uri.len);
            if (text.starts_with("data:"))
                return; // (embedded)
            std::filesystem::path relative = std::filesystem::path(DecodeUri(text)).lexically_normal();
            if (std::none_of(files.begin(), files.end(), [&relative](const GltfReferencedFile& f) { return f.Relative == relative; }))
                files.push_back({ relative, image });
        };
        for (uint32_t i = 0; i < model.buffers_count; ++i)
            add(model.buffers[i].uri, false);
        for (uint32_t i = 0; i < model.images_count; ++i)
            add(model.images[i].uri, true);
        tg3_model_free(&model);
        tg3_error_stack_free(&errors);
        return true;
    }
}
