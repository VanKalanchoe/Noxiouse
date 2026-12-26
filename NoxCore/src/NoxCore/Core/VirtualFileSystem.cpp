#include "VirtualFileSystem.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <streambuf>
#include <unordered_map>

#include "NoxCore/Core/Log.h"

// Static zstd from NoxCore/vendors/zstd (matches VoxelChunk.cpp; avoids vcpkg DLL import header).
#if defined(ZSTD_DLL_IMPORT) && (ZSTD_DLL_IMPORT == 1)
#error "ZSTD_DLL_IMPORT is defined: NoxCore links zstd statically (NoxCore/vendors/zstd)"
#endif
#include "../../../vendors/zstd/lib/zstd.h"

namespace Nox::VFS
{
    namespace
    {
        constexpr char kMagicV1[8] = { 'N', 'O', 'X', 'P', 'A', 'K', '0', '1' };
        constexpr char kMagicV2[8] = { 'N', 'O', 'X', 'P', 'A', 'K', '0', '2' };
        constexpr uint32_t kVersionV1 = 1;
        constexpr uint32_t kVersionV2 = 2;
        constexpr uint32_t kFlagZstd = 1u << 0;

        struct Entry
        {
            uint64_t Offset = 0;
            uint64_t UncompressedSize = 0;
            uint64_t StoredSize = 0;
            uint32_t Flags = 0;

            bool IsCompressed() const { return (Flags & kFlagZstd) != 0; }
        };

        bool ShouldCompressExtension(const std::filesystem::path& path)
        {
            std::string ext = path.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            // Keep range-streamed / already-compressed formats uncompressed so ReadRange stays O(1) direct seek.
            return ext != ".ntex" && ext != ".ktx2" && ext != ".png" && ext != ".jpg" && ext != ".jpeg" &&
                   ext != ".webp" && ext != ".ogg" && ext != ".mp3" && ext != ".mp4" && ext != ".mkv" &&
                   ext != ".webm" && ext != ".flac" && ext != ".aac" && ext != ".zst" && ext != ".zip" &&
                   ext != ".gz" && ext != ".7z";
        }

        struct Pack
        {
            std::filesystem::path Path;
            std::filesystem::path Root; // lexically normal, generic
            std::unordered_map<std::string, Entry> Entries; // relative path, generic, lowercase on Windows
            std::ifstream Stream;
            std::mutex StreamMutex;
        };

        std::shared_mutex s_MountMutex;
        std::vector<std::unique_ptr<Pack>> s_Packs;

        std::string Key(const std::filesystem::path& relative)
        {
            std::string key = relative.lexically_normal().generic_string();
#ifdef _WIN32
            std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
            return key;
        }

        // The pack entry holding `path` (a file under a pack's root), with its pack.
        std::pair<Pack*, const Entry*> Find(const std::filesystem::path& path)
        {
            const std::filesystem::path normal = std::filesystem::absolute(path).lexically_normal();
            for (const std::unique_ptr<Pack>& pack : s_Packs)
            {
                const std::filesystem::path relative = normal.lexically_relative(pack->Root);
                if (relative.empty() || *relative.begin() == "..")
                    continue;
                auto entry = pack->Entries.find(Key(relative));
                if (entry != pack->Entries.end())
                    return { pack.get(), &entry->second };
            }
            return { nullptr, nullptr };
        }

        bool ReadEntry(Pack& pack, const Entry& entry, std::vector<char>& out)
        {
            std::vector<char> stored;
            std::vector<char>& dst = entry.IsCompressed() ? stored : out;
            dst.resize(static_cast<size_t>(entry.StoredSize));
            {
                std::scoped_lock lock(pack.StreamMutex);
                pack.Stream.clear();
                pack.Stream.seekg(static_cast<std::streamoff>(entry.Offset));
                pack.Stream.read(dst.data(), static_cast<std::streamsize>(entry.StoredSize));
                if (static_cast<uint64_t>(pack.Stream.gcount()) != entry.StoredSize)
                    return false;
            }
            if (!entry.IsCompressed())
                return true;
            out.resize(static_cast<size_t>(entry.UncompressedSize));
            const size_t result = ZSTD_decompress(out.data(), out.size(), stored.data(), stored.size());
            if (ZSTD_isError(result) || result != out.size())
            {
                NOX_CORE_ERROR("VFS: Zstd decompression failed in '{}': {}", pack.Path.generic_string(), ZSTD_getErrorName(result));
                out.clear();
                return false;
            }
            return true;
        }

        // An istream over bytes it owns, seekable (the importers seek within their files).
        class MemoryBuffer : public std::streambuf
        {
        public:
            explicit MemoryBuffer(std::vector<char>&& bytes) : m_Bytes(std::move(bytes))
            {
                char* begin = m_Bytes.data();
                setg(begin, begin, begin + m_Bytes.size());
            }

        protected:
            pos_type seekoff(off_type offset, std::ios_base::seekdir direction, std::ios_base::openmode) override
            {
                off_type base = 0;
                if (direction == std::ios_base::cur)
                    base = gptr() - eback();
                else if (direction == std::ios_base::end)
                    base = static_cast<off_type>(m_Bytes.size());
                return seekpos(pos_type(base + offset), std::ios_base::in);
            }
            pos_type seekpos(pos_type position, std::ios_base::openmode) override
            {
                const off_type target = static_cast<off_type>(position);
                if (target < 0 || target > static_cast<off_type>(m_Bytes.size()))
                    return pos_type(off_type(-1));
                setg(eback(), eback() + target, egptr());
                return position;
            }

        private:
            std::vector<char> m_Bytes;
        };

        class MemoryStream : public std::istream
        {
        public:
            explicit MemoryStream(std::vector<char>&& bytes) : std::istream(nullptr), m_Buffer(std::move(bytes)) { rdbuf(&m_Buffer); }

        private:
            MemoryBuffer m_Buffer;
        };

        template <typename T>
        bool ReadValue(std::istream& stream, T& value)
        {
            stream.read(reinterpret_cast<char*>(&value), sizeof(T));
            return static_cast<bool>(stream);
        }

        template <typename T>
        void WriteValue(std::ostream& stream, const T& value)
        {
            stream.write(reinterpret_cast<const char*>(&value), sizeof(T));
        }
    }

    bool MountPack(const std::filesystem::path& packPath, const std::filesystem::path& root)
    {
        auto pack = std::make_unique<Pack>();
        pack->Path = packPath;
        pack->Root = std::filesystem::absolute(root).lexically_normal();
        pack->Stream.open(packPath, std::ios::binary);
        if (!pack->Stream)
        {
            NOX_CORE_ERROR("VFS: cannot open the pack '{}'", packPath.string());
            return false;
        }
        char magic[8];
        uint32_t version = 0, count = 0;
        uint64_t tocOffset = 0;
        pack->Stream.read(magic, sizeof(magic));
        const bool isV1 = std::memcmp(magic, kMagicV1, sizeof(magic)) == 0;
        const bool isV2 = std::memcmp(magic, kMagicV2, sizeof(magic)) == 0;
        if (!pack->Stream || (!isV1 && !isV2) || !ReadValue(pack->Stream, version) ||
            (isV1 && version != kVersionV1) || (isV2 && version != kVersionV2) ||
            !ReadValue(pack->Stream, count) || !ReadValue(pack->Stream, tocOffset))
        {
            NOX_CORE_ERROR("VFS: '{}' is not a readable pack (expected NOXPAK01 or NOXPAK02)", packPath.string());
            return false;
        }
        pack->Stream.seekg(static_cast<std::streamoff>(tocOffset));
        for (uint32_t index = 0; index < count; ++index)
        {
            uint32_t length = 0;
            Entry entry;
            if (!ReadValue(pack->Stream, length) || length > 4096)
                break;
            std::string path(length, '\0');
            pack->Stream.read(path.data(), length);
            if (isV1)
            {
                uint64_t size = 0;
                if (!pack->Stream || !ReadValue(pack->Stream, entry.Offset) || !ReadValue(pack->Stream, size))
                    break;
                entry.UncompressedSize = size;
                entry.StoredSize = size;
                entry.Flags = 0;
            }
            else
            {
                if (!pack->Stream || !ReadValue(pack->Stream, entry.Offset) ||
                    !ReadValue(pack->Stream, entry.UncompressedSize) ||
                    !ReadValue(pack->Stream, entry.StoredSize) ||
                    !ReadValue(pack->Stream, entry.Flags))
                    break;
            }
            pack->Entries.emplace(Key(path), entry);
        }
        if (pack->Entries.size() != count)
        {
            NOX_CORE_ERROR("VFS: the table of contents of '{}' is damaged ({} of {} entries)", packPath.string(), pack->Entries.size(), count);
            return false;
        }
        NOX_CORE_INFO("VFS: mounted {} ({} files) over {}", packPath.filename().string(), count, pack->Root.generic_string());
        std::unique_lock lock(s_MountMutex);
        s_Packs.push_back(std::move(pack));
        return true;
    }

    size_t MountPacks(const std::filesystem::path& directory, const std::filesystem::path& root)
    {
        std::vector<std::filesystem::path> packs;
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(directory, error))
        {
            if (entry.is_regular_file(error) && entry.path().extension() == ".npak")
                packs.push_back(entry.path());
        }
        std::sort(packs.begin(), packs.end()); // a stable order: the first pack holding a path wins
        size_t mounted = 0;
        for (const std::filesystem::path& pack : packs)
            mounted += MountPack(pack, root) ? 1 : 0;
        return mounted;
    }

    void UnmountAll()
    {
        std::unique_lock lock(s_MountMutex);
        s_Packs.clear();
    }

    bool HasMounts()
    {
        std::shared_lock lock(s_MountMutex);
        return !s_Packs.empty();
    }

    bool Exists(const std::filesystem::path& path)
    {
        std::error_code error;
        if (std::filesystem::exists(path, error))
            return true;
        std::shared_lock lock(s_MountMutex);
        return Find(path).second != nullptr;
    }

    std::optional<uint64_t> FileSize(const std::filesystem::path& path)
    {
        std::error_code error;
        if (std::filesystem::is_regular_file(path, error))
        {
            const uint64_t size = std::filesystem::file_size(path, error);
            if (!error)
                return size;
        }
        std::shared_lock lock(s_MountMutex);
        if (const Entry* entry = Find(path).second)
            return entry->UncompressedSize;
        return std::nullopt;
    }

    bool ReadBytes(const std::filesystem::path& path, std::vector<char>& out)
    {
        std::error_code error;
        if (std::filesystem::is_regular_file(path, error))
        {
            std::ifstream stream(path, std::ios::binary | std::ios::ate);
            if (!stream)
                return false;
            const std::streamsize size = stream.tellg();
            out.resize(static_cast<size_t>(std::max<std::streamsize>(size, 0)));
            stream.seekg(0);
            stream.read(out.data(), size);
            return static_cast<bool>(stream) || stream.gcount() == size;
        }
        std::shared_lock lock(s_MountMutex);
        auto [pack, entry] = Find(path);
        return pack && ReadEntry(*pack, *entry, out);
    }

    bool ReadText(const std::filesystem::path& path, std::string& out)
    {
        std::vector<char> bytes;
        if (!ReadBytes(path, bytes))
            return false;
        out.assign(bytes.begin(), bytes.end());
        return true;
    }

    std::string ReadTextOrEmpty(const std::filesystem::path& path)
    {
        std::string text;
        ReadText(path, text);
        return text;
    }

    bool ReadRange(const std::filesystem::path& path, uint64_t offset, uint64_t size, void* destination)
    {
        std::error_code error;
        if (std::filesystem::is_regular_file(path, error))
        {
            std::ifstream stream(path, std::ios::binary);
            stream.seekg(static_cast<std::streamoff>(offset));
            stream.read(static_cast<char*>(destination), static_cast<std::streamsize>(size));
            return !stream.fail();
        }
        std::shared_lock lock(s_MountMutex);
        auto [pack, entry] = Find(path);
        if (!pack || offset + size > entry->UncompressedSize)
            return false;
        if (entry->IsCompressed())
        {
            std::vector<char> full;
            if (!ReadEntry(*pack, *entry, full) || offset + size > full.size())
                return false;
            std::memcpy(destination, full.data() + offset, static_cast<size_t>(size));
            return true;
        }
        std::scoped_lock streamLock(pack->StreamMutex);
        pack->Stream.clear();
        pack->Stream.seekg(static_cast<std::streamoff>(entry->Offset + offset));
        pack->Stream.read(static_cast<char*>(destination), static_cast<std::streamsize>(size));
        return static_cast<uint64_t>(pack->Stream.gcount()) == size;
    }

    std::unique_ptr<std::istream> Open(const std::filesystem::path& path)
    {
        std::error_code error;
        if (std::filesystem::is_regular_file(path, error))
        {
            auto stream = std::make_unique<std::ifstream>(path, std::ios::binary);
            if (*stream)
                return stream;
            return nullptr;
        }
        std::vector<char> bytes;
        {
            std::shared_lock lock(s_MountMutex);
            auto [pack, entry] = Find(path);
            if (!pack || !ReadEntry(*pack, *entry, bytes))
                return nullptr;
        }
        return std::make_unique<MemoryStream>(std::move(bytes));
    }

    bool WritePack(const std::filesystem::path& packPath, const std::filesystem::path& root, const std::vector<std::filesystem::path>& files,
                   std::string& error, uint64_t* bytesWritten, bool compress)
    {
        std::error_code fsError;
        std::filesystem::create_directories(packPath.parent_path(), fsError);
        std::ofstream out(packPath, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            error = "cannot write " + packPath.generic_string();
            return false;
        }
        out.write(kMagicV2, sizeof(kMagicV2));
        WriteValue(out, kVersionV2);
        WriteValue(out, static_cast<uint32_t>(files.size()));
        WriteValue(out, uint64_t(0)); // the table of contents' offset, written at the end

        struct Written
        {
            std::string Path;
            uint64_t Offset = 0;
            uint64_t UncompressedSize = 0;
            uint64_t StoredSize = 0;
            uint32_t Flags = 0;
        };
        std::vector<Written> written;
        written.reserve(files.size());
        std::vector<char> buffer;
        std::vector<char> compressed;
        for (const std::filesystem::path& relative : files)
        {
            std::ifstream in(root / relative, std::ios::binary | std::ios::ate);
            if (!in)
            {
                error = "cannot read " + (root / relative).generic_string();
                return false;
            }
            const std::streamsize rawSizeSigned = in.tellg();
            const uint64_t rawSize = static_cast<uint64_t>(std::max<std::streamsize>(rawSizeSigned, 0));
            buffer.resize(static_cast<size_t>(rawSize));
            in.seekg(0);
            if (rawSize > 0)
                in.read(buffer.data(), static_cast<std::streamsize>(rawSize));

            const char* payload = buffer.data();
            uint64_t storedSize = rawSize;
            uint32_t flags = 0;
            if (compress && rawSize >= 64 && ShouldCompressExtension(relative))
            {
                const size_t bound = ZSTD_compressBound(static_cast<size_t>(rawSize));
                compressed.resize(bound);
                const size_t cSize = ZSTD_compress(compressed.data(), bound, buffer.data(), static_cast<size_t>(rawSize), 6);
                if (!ZSTD_isError(cSize) && cSize < (rawSize * 95) / 100)
                {
                    payload = compressed.data();
                    storedSize = static_cast<uint64_t>(cSize);
                    flags = kFlagZstd;
                }
            }

            uint64_t offset = static_cast<uint64_t>(out.tellp());
            const uint64_t padding = (16 - offset % 16) % 16;
            static const char zeros[16] = {};
            out.write(zeros, static_cast<std::streamsize>(padding));
            offset += padding;
            if (storedSize > 0)
                out.write(payload, static_cast<std::streamsize>(storedSize));
            written.push_back({ relative.lexically_normal().generic_string(), offset, rawSize, storedSize, flags });
        }

        const uint64_t tocOffset = static_cast<uint64_t>(out.tellp());
        for (const Written& entry : written)
        {
            WriteValue(out, static_cast<uint32_t>(entry.Path.size()));
            out.write(entry.Path.data(), static_cast<std::streamsize>(entry.Path.size()));
            WriteValue(out, entry.Offset);
            WriteValue(out, entry.UncompressedSize);
            WriteValue(out, entry.StoredSize);
            WriteValue(out, entry.Flags);
        }
        const uint64_t total = static_cast<uint64_t>(out.tellp());
        out.seekp(sizeof(kMagicV2) + sizeof(uint32_t) * 2);
        WriteValue(out, tocOffset);
        out.close();
        if (!out)
        {
            error = "writing " + packPath.generic_string() + " failed";
            return false;
        }
        if (bytesWritten)
            *bytesWritten = total;
        return true;
    }

    bool ExtractPack(const std::filesystem::path& packPath, const std::filesystem::path& destinationRoot,
                     std::string& error, size_t* filesExtracted, uint64_t* bytesExtracted)
    {
        std::ifstream in(packPath, std::ios::binary);
        if (!in)
        {
            error = "cannot open " + packPath.generic_string();
            return false;
        }
        char magic[8];
        uint32_t version = 0, count = 0;
        uint64_t tocOffset = 0;
        in.read(magic, sizeof(magic));
        const bool isV1 = std::memcmp(magic, kMagicV1, sizeof(magic)) == 0;
        const bool isV2 = std::memcmp(magic, kMagicV2, sizeof(magic)) == 0;
        if (!in || (!isV1 && !isV2) || !ReadValue(in, version) ||
            (isV1 && version != kVersionV1) || (isV2 && version != kVersionV2) ||
            !ReadValue(in, count) || !ReadValue(in, tocOffset))
        {
            error = "invalid pack header: " + packPath.generic_string();
            return false;
        }

        struct TocEntry
        {
            std::string Path;
            Entry Meta;
        };
        std::vector<TocEntry> entries;
        entries.reserve(count);
        in.seekg(static_cast<std::streamoff>(tocOffset));
        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t length = 0;
            if (!ReadValue(in, length) || length > 4096)
                break;
            TocEntry item;
            item.Path.resize(length);
            in.read(item.Path.data(), length);
            if (isV1)
            {
                uint64_t size = 0;
                if (!in || !ReadValue(in, item.Meta.Offset) || !ReadValue(in, size))
                    break;
                item.Meta.UncompressedSize = size;
                item.Meta.StoredSize = size;
                item.Meta.Flags = 0;
            }
            else
            {
                if (!in || !ReadValue(in, item.Meta.Offset) ||
                    !ReadValue(in, item.Meta.UncompressedSize) ||
                    !ReadValue(in, item.Meta.StoredSize) ||
                    !ReadValue(in, item.Meta.Flags))
                    break;
            }
            entries.push_back(std::move(item));
        }
        if (entries.size() != count)
        {
            error = "truncated table of contents in " + packPath.generic_string();
            return false;
        }

        std::error_code fsError;
        std::filesystem::create_directories(destinationRoot, fsError);
        std::vector<char> stored;
        std::vector<char> raw;
        size_t extractedCount = 0;
        uint64_t extractedBytes = 0;
        for (const TocEntry& item : entries)
        {
            const std::filesystem::path rel = std::filesystem::path(item.Path).lexically_normal();
            if (rel.empty() || rel.is_absolute() || *rel.begin() == "..")
                continue;
            const std::filesystem::path dstPath = destinationRoot / rel;
            std::filesystem::create_directories(dstPath.parent_path(), fsError);

            stored.resize(static_cast<size_t>(item.Meta.StoredSize));
            in.clear();
            in.seekg(static_cast<std::streamoff>(item.Meta.Offset));
            if (item.Meta.StoredSize > 0)
            {
                in.read(stored.data(), static_cast<std::streamsize>(item.Meta.StoredSize));
                if (static_cast<uint64_t>(in.gcount()) != item.Meta.StoredSize)
                {
                    error = "failed reading entry " + item.Path;
                    return false;
                }
            }

            const char* outPtr = stored.data();
            size_t outSize = stored.size();
            if (item.Meta.IsCompressed())
            {
                raw.resize(static_cast<size_t>(item.Meta.UncompressedSize));
                const size_t res = ZSTD_decompress(raw.data(), raw.size(), stored.data(), stored.size());
                if (ZSTD_isError(res) || res != raw.size())
                {
                    error = "Zstd decompress failed for " + item.Path + ": " + ZSTD_getErrorName(res);
                    return false;
                }
                outPtr = raw.data();
                outSize = raw.size();
            }

            std::ofstream outFile(dstPath, std::ios::binary | std::ios::trunc);
            if (!outFile)
            {
                error = "cannot write " + dstPath.generic_string();
                return false;
            }
            if (outSize > 0)
                outFile.write(outPtr, static_cast<std::streamsize>(outSize));
            if (!outFile)
            {
                error = "write failed for " + dstPath.generic_string();
                return false;
            }
            ++extractedCount;
            extractedBytes += outSize;
        }
        if (filesExtracted)
            *filesExtracted = extractedCount;
        if (bytesExtracted)
            *bytesExtracted = extractedBytes;
        return true;
    }
}
