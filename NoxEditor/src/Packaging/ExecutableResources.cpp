#include "ExecutableResources.h"

#include <algorithm>
#include <cmath>

#include <stb_image_write.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace Nox::Packaging
{
    namespace
    {
        constexpr uint32_t kIconSizes[] = { 16, 24, 32, 48, 64, 128, 256 };

        void Put16(std::vector<uint8_t>& out, uint32_t value)
        {
            out.push_back(static_cast<uint8_t>(value & 0xFF));
            out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
        }

        void Put32(std::vector<uint8_t>& out, uint32_t value)
        {
            Put16(out, value & 0xFFFF);
            Put16(out, value >> 16);
        }

        void Set16(std::vector<uint8_t>& out, size_t at, uint32_t value)
        {
            out[at] = static_cast<uint8_t>(value & 0xFF);
            out[at + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
        }

        void PadTo4(std::vector<uint8_t>& out)
        {
            while (out.size() % 4 != 0)
                out.push_back(0);
        }

        // A 32-bit icon bitmap as an RT_ICON holds it: BITMAPINFOHEADER (the height doubled: the colour rows and then the mask's),
        // BGRA rows bottom to top, then the 1-bit AND mask (set where the pixel is fully transparent; rows padded to 4 bytes).
        std::vector<uint8_t> EncodeIconBitmap(const std::vector<uint8_t>& rgba, uint32_t size)
        {
            const uint32_t maskRow = ((size + 31) / 32) * 4;
            const uint32_t colorBytes = size * size * 4;
            const uint32_t maskBytes = maskRow * size;
            std::vector<uint8_t> out;
            out.reserve(40 + colorBytes + maskBytes);
            Put32(out, 40);       // biSize
            Put32(out, size);     // biWidth
            Put32(out, size * 2); // biHeight
            Put16(out, 1);        // biPlanes
            Put16(out, 32);       // biBitCount
            Put32(out, 0);        // biCompression (BI_RGB)
            Put32(out, colorBytes + maskBytes);
            Put32(out, 0);
            Put32(out, 0);
            Put32(out, 0);
            Put32(out, 0);
            for (uint32_t row = 0; row < size; ++row)
            {
                const uint8_t* source = rgba.data() + static_cast<size_t>(size - 1 - row) * size * 4;
                for (uint32_t x = 0; x < size; ++x)
                {
                    out.push_back(source[x * 4 + 2]);
                    out.push_back(source[x * 4 + 1]);
                    out.push_back(source[x * 4 + 0]);
                    out.push_back(source[x * 4 + 3]);
                }
            }
            for (uint32_t row = 0; row < size; ++row)
            {
                const uint8_t* source = rgba.data() + static_cast<size_t>(size - 1 - row) * size * 4;
                std::vector<uint8_t> bits(maskRow, 0);
                for (uint32_t x = 0; x < size; ++x)
                    if (source[x * 4 + 3] == 0)
                        bits[x / 8] |= static_cast<uint8_t>(0x80u >> (x % 8));
                out.insert(out.end(), bits.begin(), bits.end());
            }
            return out;
        }

        std::vector<uint8_t> EncodePng(const std::vector<uint8_t>& rgba, uint32_t size)
        {
            std::vector<uint8_t> out;
            stbi_write_png_to_func([](void* context, void* data, int length)
            {
                auto* bytes = static_cast<std::vector<uint8_t>*>(context);
                bytes->insert(bytes->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + length);
            }, &out, static_cast<int>(size), static_cast<int>(size), 4, rgba.data(), static_cast<int>(size * 4));
            return out;
        }

        // UTF-8 to the UTF-16 (little-endian, as Windows keeps it) of a resource's keys and strings; a broken sequence reads as U+FFFD.
        std::u16string Utf16(const std::string& text)
        {
            std::u16string out;
            for (size_t i = 0; i < text.size();)
            {
                const uint8_t lead = static_cast<uint8_t>(text[i]);
                uint32_t code = 0xFFFD;
                size_t length = 1;
                if (lead < 0x80)
                    code = lead;
                else if ((lead & 0xE0) == 0xC0)
                    length = 2, code = lead & 0x1F;
                else if ((lead & 0xF0) == 0xE0)
                    length = 3, code = lead & 0x0F;
                else if ((lead & 0xF8) == 0xF0)
                    length = 4, code = lead & 0x07;
                if (length > 1)
                {
                    bool valid = i + length <= text.size();
                    for (size_t k = 1; valid && k < length; ++k)
                    {
                        const uint8_t next = static_cast<uint8_t>(text[i + k]);
                        valid = (next & 0xC0) == 0x80;
                        code = (code << 6) | (next & 0x3F);
                    }
                    if (!valid)
                        code = 0xFFFD, length = 1;
                }
                i += length;
                if (code >= 0x10000)
                {
                    code -= 0x10000;
                    out.push_back(static_cast<char16_t>(0xD800 + (code >> 10)));
                    out.push_back(static_cast<char16_t>(0xDC00 + (code & 0x3FF)));
                }
                else
                    out.push_back(static_cast<char16_t>(code));
            }
            return out;
        }

        // One node of VS_VERSIONINFO: wLength, wValueLength, wType, the key (UTF-16, null-terminated), padding to 4 bytes, the value,
        // then the children each starting on 4 bytes. wLength covers the node up to the end of its last child (not the padding after).
        struct VersionNode
        {
            std::u16string Key;
            std::vector<uint8_t> Value;
            uint16_t ValueLength = 0; // bytes for binary values, characters (with the null) for text
            uint16_t Type = 0;        // 0 binary, 1 text
            std::vector<VersionNode> Children;
        };

        void WriteNode(std::vector<uint8_t>& out, const VersionNode& node)
        {
            const size_t start = out.size();
            Put16(out, 0);
            Put16(out, node.ValueLength);
            Put16(out, node.Type);
            for (char16_t c : node.Key)
                Put16(out, c);
            Put16(out, 0);
            PadTo4(out);
            out.insert(out.end(), node.Value.begin(), node.Value.end());
            for (const VersionNode& child : node.Children)
            {
                PadTo4(out);
                WriteNode(out, child);
            }
            Set16(out, start, static_cast<uint32_t>(out.size() - start));
        }

        VersionNode TextNode(const char16_t* key, const std::string& value)
        {
            VersionNode node;
            node.Key = key;
            node.Type = 1;
            const std::u16string text = Utf16(value);
            for (char16_t c : text)
                Put16(node.Value, c);
            Put16(node.Value, 0);
            node.ValueLength = static_cast<uint16_t>(text.size() + 1);
            return node;
        }
    }

    std::vector<uint8_t> ResampleIcon(const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t size)
    {
        std::vector<uint8_t> out(static_cast<size_t>(size) * size * 4, 0);
        if (!rgba || width == 0 || height == 0 || size == 0)
            return out;
        // The picture fitted inside the square, centred: destination pixel d covers source [(d - offset) / scale, (d + 1 - offset) / scale).
        const double scale = static_cast<double>(size) / static_cast<double>(std::max(width, height));
        const double offsetX = (size - width * scale) * 0.5;
        const double offsetY = (size - height * scale) * 0.5;
        const double area = 1.0 / (scale * scale); // one destination pixel, in source pixels
        for (uint32_t dy = 0; dy < size; ++dy)
        {
            const double y0 = std::clamp((dy - offsetY) / scale, 0.0, static_cast<double>(height));
            const double y1 = std::clamp((dy + 1 - offsetY) / scale, 0.0, static_cast<double>(height));
            for (uint32_t dx = 0; dx < size; ++dx)
            {
                const double x0 = std::clamp((dx - offsetX) / scale, 0.0, static_cast<double>(width));
                const double x1 = std::clamp((dx + 1 - offsetX) / scale, 0.0, static_cast<double>(width));
                if (x1 <= x0 || y1 <= y0)
                    continue;
                double sum[4] = { 0.0, 0.0, 0.0, 0.0 };
                for (uint32_t sy = static_cast<uint32_t>(y0); sy < height && sy < y1; ++sy)
                {
                    const double wy = std::min(y1, sy + 1.0) - std::max(y0, static_cast<double>(sy));
                    for (uint32_t sx = static_cast<uint32_t>(x0); sx < width && sx < x1; ++sx)
                    {
                        const double w = wy * (std::min(x1, sx + 1.0) - std::max(x0, static_cast<double>(sx)));
                        const uint8_t* p = rgba + (static_cast<size_t>(sy) * width + sx) * 4;
                        const double alpha = p[3] / 255.0;
                        sum[0] += w * alpha * p[0];
                        sum[1] += w * alpha * p[1];
                        sum[2] += w * alpha * p[2];
                        sum[3] += w * alpha;
                    }
                }
                uint8_t* d = out.data() + (static_cast<size_t>(dy) * size + dx) * 4;
                const double alpha = sum[3] / area;
                d[3] = static_cast<uint8_t>(std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0));
                if (sum[3] > 0.0)
                    for (int c = 0; c < 3; ++c)
                        d[c] = static_cast<uint8_t>(std::lround(std::clamp(sum[c] / sum[3], 0.0, 255.0)));
            }
        }
        return out;
    }

    IconResources BuildIconResources(const uint8_t* rgba, uint32_t width, uint32_t height, uint16_t firstId)
    {
        IconResources icon;
        icon.FirstId = firstId;
        if (!rgba || width == 0 || height == 0)
            return icon;
        for (uint32_t size : kIconSizes)
        {
            const std::vector<uint8_t> pixels = ResampleIcon(rgba, width, height, size);
            icon.Sizes.push_back(size);
            icon.Images.push_back(size >= 256 ? EncodePng(pixels, size) : EncodeIconBitmap(pixels, size));
        }
        // GRPICONDIR + GRPICONDIRENTRY (14 bytes each: width, height (0 = 256), colours, reserved, planes, bits, bytes, id).
        Put16(icon.Group, 0);
        Put16(icon.Group, 1);
        Put16(icon.Group, static_cast<uint32_t>(icon.Images.size()));
        for (size_t i = 0; i < icon.Images.size(); ++i)
        {
            icon.Group.push_back(static_cast<uint8_t>(icon.Sizes[i] >= 256 ? 0 : icon.Sizes[i]));
            icon.Group.push_back(static_cast<uint8_t>(icon.Sizes[i] >= 256 ? 0 : icon.Sizes[i]));
            icon.Group.push_back(0);
            icon.Group.push_back(0);
            Put16(icon.Group, 1);
            Put16(icon.Group, 32);
            Put32(icon.Group, static_cast<uint32_t>(icon.Images[i].size()));
            Put16(icon.Group, static_cast<uint32_t>(firstId + i));
        }
        return icon;
    }

    std::vector<uint8_t> BuildIcoFile(const IconResources& icon)
    {
        std::vector<uint8_t> out;
        Put16(out, 0);
        Put16(out, 1);
        Put16(out, static_cast<uint32_t>(icon.Images.size()));
        uint32_t offset = static_cast<uint32_t>(6 + 16 * icon.Images.size());
        for (size_t i = 0; i < icon.Images.size(); ++i)
        {
            out.push_back(static_cast<uint8_t>(icon.Sizes[i] >= 256 ? 0 : icon.Sizes[i]));
            out.push_back(static_cast<uint8_t>(icon.Sizes[i] >= 256 ? 0 : icon.Sizes[i]));
            out.push_back(0);
            out.push_back(0);
            Put16(out, 1);
            Put16(out, 32);
            Put32(out, static_cast<uint32_t>(icon.Images[i].size()));
            Put32(out, offset);
            offset += static_cast<uint32_t>(icon.Images[i].size());
        }
        for (const std::vector<uint8_t>& image : icon.Images)
            out.insert(out.end(), image.begin(), image.end());
        return out;
    }

    std::vector<uint8_t> BuildVersionInfo(const VersionInfoStrings& strings, const std::array<uint16_t, 4>& numbers)
    {
        VersionNode root;
        root.Key = u"VS_VERSION_INFO";
        root.Type = 0;
        root.ValueLength = 52;
        const uint32_t versionMS = (static_cast<uint32_t>(numbers[0]) << 16) | numbers[1];
        const uint32_t versionLS = (static_cast<uint32_t>(numbers[2]) << 16) | numbers[3];
        Put32(root.Value, 0xFEEF04BD); // dwSignature
        Put32(root.Value, 0x00010000); // dwStrucVersion
        Put32(root.Value, versionMS);  // dwFileVersionMS
        Put32(root.Value, versionLS);
        Put32(root.Value, versionMS);  // dwProductVersionMS
        Put32(root.Value, versionLS);
        Put32(root.Value, 0x3F);       // dwFileFlagsMask
        Put32(root.Value, 0);          // dwFileFlags
        Put32(root.Value, 0x00040004); // dwFileOS: VOS_NT_WINDOWS32
        Put32(root.Value, 1);          // dwFileType: VFT_APP
        Put32(root.Value, 0);          // dwFileSubtype
        Put32(root.Value, 0);          // dwFileDateMS
        Put32(root.Value, 0);

        VersionNode table;
        table.Key = u"040904B0"; // US English, Unicode (code page 1200)
        table.Type = 1;
        const std::pair<const char16_t*, const std::string*> fields[] = {
            { u"CompanyName", &strings.CompanyName },       { u"FileDescription", &strings.FileDescription },
            { u"FileVersion", &strings.FileVersion },       { u"InternalName", &strings.InternalName },
            { u"LegalCopyright", &strings.LegalCopyright }, { u"OriginalFilename", &strings.OriginalFilename },
            { u"ProductName", &strings.ProductName },       { u"ProductVersion", &strings.ProductVersion },
        };
        for (const auto& [key, value] : fields)
            if (!value->empty())
                table.Children.push_back(TextNode(key, *value));
        VersionNode stringInfo;
        stringInfo.Key = u"StringFileInfo";
        stringInfo.Type = 1;
        stringInfo.Children.push_back(std::move(table));

        VersionNode translation;
        translation.Key = u"Translation";
        translation.Type = 0;
        translation.ValueLength = 4;
        Put16(translation.Value, 0x0409);
        Put16(translation.Value, 1200);
        VersionNode varInfo;
        varInfo.Key = u"VarFileInfo";
        varInfo.Type = 1;
        varInfo.Children.push_back(std::move(translation));

        root.Children.push_back(std::move(stringInfo));
        root.Children.push_back(std::move(varInfo));
        std::vector<uint8_t> out;
        WriteNode(out, root);
        return out;
    }

#ifdef _WIN32
    namespace
    {
        // A resource the executable already has (its name an id or a string), to be removed before ours go in.
        struct ExistingResource
        {
            WORD Type = 0;
            bool IsId = true;
            WORD Id = 0;
            std::wstring Name;
            WORD Language = 0;
            LPCWSTR NamePointer() const { return IsId ? MAKEINTRESOURCEW(Id) : Name.c_str(); }
        };

        struct Enumeration
        {
            std::vector<ExistingResource>* Found = nullptr;
            WORD Type = 0;
        };

        BOOL CALLBACK OnLanguage(HMODULE, LPCWSTR, LPCWSTR name, WORD language, LONG_PTR parameter)
        {
            const Enumeration& enumeration = *reinterpret_cast<const Enumeration*>(parameter);
            ExistingResource resource;
            resource.Type = enumeration.Type;
            resource.IsId = IS_INTRESOURCE(name);
            if (resource.IsId)
                resource.Id = static_cast<WORD>(reinterpret_cast<ULONG_PTR>(name));
            else
                resource.Name = name;
            resource.Language = language;
            enumeration.Found->push_back(std::move(resource));
            return TRUE;
        }

        BOOL CALLBACK OnName(HMODULE module, LPCWSTR type, LPWSTR name, LONG_PTR parameter)
        {
            EnumResourceLanguagesW(module, type, name, OnLanguage, parameter);
            return TRUE;
        }

        std::string LastError(const char* what)
        {
            const DWORD code = GetLastError();
            char* message = nullptr;
            FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                           reinterpret_cast<LPSTR>(&message), 0, nullptr);
            std::string text = std::string(what) + " (error " + std::to_string(code) + (message ? std::string(": ") + message : std::string()) + ")";
            if (message)
                LocalFree(message);
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
                text.pop_back();
            return text;
        }
    }

    bool WriteExecutableResources(const std::filesystem::path& executable, const IconResources* icon, const std::vector<uint8_t>* versionInfo,
                                  std::string& error)
    {
        constexpr WORD kIcon = 3, kGroupIcon = 14, kVersion = 16; // RT_ICON, RT_GROUP_ICON, RT_VERSION
        if (icon && icon->Images.empty())
            icon = nullptr;
        if (!icon && !versionInfo)
            return true;

        // What it has now (NoxRuntime's own version info, an icon a previous packaging wrote): removed first, every language.
        std::vector<ExistingResource> existing;
        if (HMODULE module = LoadLibraryExW(executable.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE))
        {
            std::vector<WORD> types;
            if (icon)
                types.insert(types.end(), { kIcon, kGroupIcon });
            if (versionInfo)
                types.push_back(kVersion);
            for (WORD type : types)
            {
                Enumeration enumeration{ &existing, type };
                EnumResourceNamesW(module, MAKEINTRESOURCEW(type), OnName, reinterpret_cast<LONG_PTR>(&enumeration));
            }
            FreeLibrary(module);
        }
        else
        {
            error = LastError("could not open the executable to read its resources");
            return false;
        }

        HANDLE update = BeginUpdateResourceW(executable.c_str(), FALSE);
        if (!update)
        {
            error = LastError("could not open the executable to write its resources");
            return false;
        }
        bool ok = true;
        for (const ExistingResource& resource : existing)
            ok = ok && UpdateResourceW(update, MAKEINTRESOURCEW(resource.Type), resource.NamePointer(), resource.Language, nullptr, 0);
        if (ok && icon)
        {
            const WORD neutral = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
            for (size_t i = 0; ok && i < icon->Images.size(); ++i)
                ok = UpdateResourceW(update, MAKEINTRESOURCEW(kIcon), MAKEINTRESOURCEW(icon->FirstId + i), neutral,
                                     const_cast<uint8_t*>(icon->Images[i].data()), static_cast<DWORD>(icon->Images[i].size()));
            ok = ok && UpdateResourceW(update, MAKEINTRESOURCEW(kGroupIcon), MAKEINTRESOURCEW(1), neutral, const_cast<uint8_t*>(icon->Group.data()),
                                       static_cast<DWORD>(icon->Group.size()));
        }
        if (ok && versionInfo)
            ok = UpdateResourceW(update, MAKEINTRESOURCEW(kVersion), MAKEINTRESOURCEW(1), MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
                                 const_cast<uint8_t*>(versionInfo->data()), static_cast<DWORD>(versionInfo->size()));
        if (!ok)
        {
            error = LastError("could not write a resource");
            EndUpdateResourceW(update, TRUE); // (nothing written)
            return false;
        }
        if (!EndUpdateResourceW(update, FALSE))
        {
            error = LastError("could not save the executable's resources");
            return false;
        }
        return true;
    }
#else
    bool WriteExecutableResources(const std::filesystem::path&, const IconResources*, const std::vector<uint8_t>*, std::string& error)
    {
        error = "an executable's icon and version details are written on Windows only";
        return false;
    }
#endif
}
