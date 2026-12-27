#include "VirtualFileSystem.h"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <streambuf>
#include <thread>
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
        constexpr char kMagicV3[8] = { 'N', 'O', 'X', 'P', 'A', 'K', '0', '3' };
        constexpr uint32_t kVersionV1 = 1;
        constexpr uint32_t kVersionV2 = 2;
        constexpr uint32_t kVersionV3 = 3;
        constexpr uint32_t kFlagZstd = 1u << 0;
        constexpr uint32_t kFlagBlocks = 1u << 1;
        // Unreal's containers compress in blocks of the same size: large enough to compress well, small enough that a streamed mip or mesh
        // cluster page reads little more than itself.
        constexpr uint64_t kBlockSize = 64 * 1024;

        struct Entry
        {
            uint64_t Offset = 0;
            uint64_t UncompressedSize = 0;
            uint64_t StoredSize = 0;
            uint32_t Flags = 0;

            bool IsCompressed() const { return (Flags & kFlagZstd) != 0; }
            // Blocks of kBlockSize compressed each on its own. Stored: one uint64 a block (where it ends, from the table's end), then them.
            // One as long as its content is stored as it is.
            bool HasBlocks() const { return (Flags & kFlagBlocks) != 0; }
            uint64_t BlockCount() const { return (UncompressedSize + kBlockSize - 1) / kBlockSize; }
        };

        std::string LowerExtension(const std::filesystem::path& path)
        {
            std::string ext = path.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return ext;
        }

        bool ShouldCompressExtension(const std::string& ext)
        {
            // Compressed already.
            return ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".webp" && ext != ".ogg" && ext != ".mp3" && ext != ".mp4" &&
                   ext != ".mkv" && ext != ".webm" && ext != ".flac" && ext != ".aac" && ext != ".zst" && ext != ".zip" && ext != ".gz" && ext != ".7z";
        }

        // Read in pieces while the game runs (ReadRange).
        bool IsRangeStreamed(const std::string& ext)
        {
            return ext == ".ntex" || ext == ".ktx2" || ext == ".nsmesh" || ext == ".nmesh";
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

        bool ReadStored(std::istream& stream, uint64_t offset, void* destination, uint64_t size)
        {
            if (size == 0)
                return true;
            stream.clear();
            stream.seekg(static_cast<std::streamoff>(offset));
            stream.read(static_cast<char*>(destination), static_cast<std::streamsize>(size));
            return static_cast<uint64_t>(stream.gcount()) == size;
        }

        // `size` bytes from `offset` of an entry stored in blocks: reads and unpacks the blocks they lie in. `streamMutex` (optional) is held
        // only while the file is read.
        bool ReadBlocks(std::istream& stream, std::mutex* streamMutex, const Entry& entry, uint64_t offset, uint64_t size, char* destination)
        {
            if (size == 0)
                return true;
            const uint64_t first = offset / kBlockSize, last = (offset + size - 1) / kBlockSize;
            std::vector<uint64_t> ends(static_cast<size_t>(last - first + 2), 0); // [0]: where the first block begins
            std::vector<char> stored;
            {
                std::unique_lock<std::mutex> lock;
                if (streamMutex)
                    lock = std::unique_lock(*streamMutex);
                const uint64_t tableBegin = first > 0 ? first - 1 : 0;
                if (!ReadStored(stream, entry.Offset + tableBegin * sizeof(uint64_t), ends.data() + (first > 0 ? 0 : 1), (last - tableBegin + 1) * sizeof(uint64_t)))
                    return false;
                const uint64_t data = entry.BlockCount() * sizeof(uint64_t);
                for (size_t i = 1; i < ends.size(); ++i)
                    if (ends[i] < ends[i - 1] || ends[i] - ends[i - 1] > kBlockSize || data + ends[i] > entry.StoredSize)
                        return false; // damaged
                stored.resize(static_cast<size_t>(ends.back() - ends.front()));
                if (!ReadStored(stream, entry.Offset + data + ends.front(), stored.data(), stored.size()))
                    return false;
            }
            std::vector<char> unpacked;
            for (uint64_t block = first; block <= last; ++block)
            {
                const size_t index = static_cast<size_t>(block - first);
                const char* source = stored.data() + (ends[index] - ends.front());
                const size_t storedSize = static_cast<size_t>(ends[index + 1] - ends[index]);
                const uint64_t begin = block * kBlockSize;
                const size_t blockSize = static_cast<size_t>(std::min(kBlockSize, entry.UncompressedSize - begin));
                const uint64_t from = std::max(begin, offset), to = std::min(begin + blockSize, offset + size);
                char* target = destination + (from - offset);
                const bool whole = to - from == blockSize;
                if (storedSize == blockSize)
                {
                    std::memcpy(target, source + (from - begin), static_cast<size_t>(to - from));
                    continue;
                }
                if (!whole)
                    unpacked.resize(blockSize);
                if (ZSTD_decompress(whole ? target : unpacked.data(), blockSize, source, storedSize) != blockSize)
                    return false;
                if (!whole)
                    std::memcpy(target, unpacked.data() + (from - begin), static_cast<size_t>(to - from));
            }
            return true;
        }

        bool ReadEntry(std::istream& stream, std::mutex* streamMutex, const Entry& entry, std::vector<char>& out)
        {
            out.resize(static_cast<size_t>(entry.UncompressedSize));
            if (entry.HasBlocks())
                return ReadBlocks(stream, streamMutex, entry, 0, entry.UncompressedSize, out.data());
            std::vector<char> stored;
            if (entry.IsCompressed())
                stored.resize(static_cast<size_t>(entry.StoredSize));
            {
                std::unique_lock<std::mutex> lock;
                if (streamMutex)
                    lock = std::unique_lock(*streamMutex);
                if (!ReadStored(stream, entry.Offset, entry.IsCompressed() ? stored.data() : out.data(), entry.StoredSize))
                    return false;
            }
            return !entry.IsCompressed() || ZSTD_decompress(out.data(), out.size(), stored.data(), stored.size()) == out.size();
        }

        bool ReadEntry(Pack& pack, const Entry& entry, std::vector<char>& out)
        {
            if (ReadEntry(pack.Stream, &pack.StreamMutex, entry, out))
                return true;
            NOX_CORE_ERROR("VFS: an entry of '{}' could not be read or unpacked", pack.Path.generic_string());
            out.clear();
            return false;
        }

        // A file as the pack stores it.
        struct StoredFile
        {
            std::vector<char> Bytes;
            uint64_t UncompressedSize = 0;
            uint32_t Flags = 0;
            bool Read = false;
        };

        StoredFile StoreFile(const std::filesystem::path& path, bool compress, int level)
        {
            StoredFile file;
            std::vector<char> raw;
            {
                std::ifstream in(path, std::ios::binary | std::ios::ate);
                if (!in)
                    return file;
                raw.resize(static_cast<size_t>(std::max<std::streamoff>(in.tellg(), 0)));
                in.seekg(0);
                in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
                if (static_cast<size_t>(in.gcount()) != raw.size())
                    return file;
            }
            file.Read = true;
            file.UncompressedSize = raw.size();
            const std::string extension = LowerExtension(path);
            if (compress && raw.size() >= 64 && ShouldCompressExtension(extension))
            {
                std::vector<char> packed;
                const bool blocks = raw.size() > kBlockSize && IsRangeStreamed(extension);
                bool good = true;
                if (blocks)
                {
                    const size_t count = static_cast<size_t>((raw.size() + kBlockSize - 1) / kBlockSize), table = count * sizeof(uint64_t);
                    packed.resize(table);
                    std::vector<char> block(ZSTD_compressBound(kBlockSize));
                    for (size_t i = 0; i < count; ++i)
                    {
                        const char* source = raw.data() + i * kBlockSize;
                        const size_t size = std::min<size_t>(kBlockSize, raw.size() - i * kBlockSize);
                        const size_t result = ZSTD_compress(block.data(), block.size(), source, size, level);
                        if (ZSTD_isError(result) || result >= size)
                            packed.insert(packed.end(), source, source + size);
                        else
                            packed.insert(packed.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(result));
                        const uint64_t end = packed.size() - table;
                        std::memcpy(packed.data() + i * sizeof(uint64_t), &end, sizeof(end));
                    }
                }
                else
                {
                    packed.resize(ZSTD_compressBound(raw.size()));
                    const size_t result = ZSTD_compress(packed.data(), packed.size(), raw.data(), raw.size(), level);
                    good = !ZSTD_isError(result);
                    packed.resize(good ? result : 0);
                }
                if (good && packed.size() < raw.size() * 95 / 100)
                {
                    file.Bytes = std::move(packed);
                    file.Flags = blocks ? kFlagZstd | kFlagBlocks : kFlagZstd;
                    return file;
                }
            }
            file.Bytes = std::move(raw);
            return file;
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
        const bool isV3 = std::memcmp(magic, kMagicV3, sizeof(magic)) == 0;
        if (!pack->Stream || (!isV1 && !isV2 && !isV3) || !ReadValue(pack->Stream, version) ||
            (isV1 && version != kVersionV1) || (isV2 && version != kVersionV2) || (isV3 && version != kVersionV3) ||
            !ReadValue(pack->Stream, count) || !ReadValue(pack->Stream, tocOffset))
        {
            NOX_CORE_ERROR("VFS: '{}' is not a readable pack (expected NOXPAK01 to NOXPAK03)", packPath.string());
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
        if (entry->HasBlocks())
            return ReadBlocks(pack->Stream, &pack->StreamMutex, *entry, offset, size, static_cast<char*>(destination));
        if (entry->IsCompressed())
        {
            std::vector<char> full;
            if (!ReadEntry(*pack, *entry, full))
                return false;
            std::memcpy(destination, full.data() + offset, static_cast<size_t>(size));
            return true;
        }
        std::scoped_lock streamLock(pack->StreamMutex);
        return ReadStored(pack->Stream, entry->Offset + offset, destination, size);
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
                   std::string& error, uint64_t* bytesWritten, bool compress, int level, const std::map<std::string, std::string>& texts)
    {
        error.clear();
        std::error_code fsError;
        std::filesystem::create_directories(packPath.parent_path(), fsError);
        std::ofstream out(packPath, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            error = "cannot write " + packPath.generic_string();
            return false;
        }
        out.write(kMagicV3, sizeof(kMagicV3));
        WriteValue(out, kVersionV3);
        WriteValue(out, static_cast<uint32_t>(files.size() + texts.size()));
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
        // Compressed on several threads, written in the files' order: the same files give the same pack. The threads stay at most `window`
        // files ahead of the writer, so the memory used stays small.
        std::vector<StoredFile> stored(files.size());
        std::vector<char> ready(files.size(), 0);
        std::mutex mutex;
        std::condition_variable changed;
        size_t next = 0, writtenCount = 0;
        bool stop = false;
        const size_t threadCount = std::min<size_t>(std::max(1u, std::thread::hardware_concurrency() / 2u), std::max<size_t>(files.size(), 1));
        const size_t window = threadCount * 4;
        std::vector<std::thread> threads;
        for (size_t t = 0; t < threadCount; ++t)
            threads.emplace_back([&]()
            {
                std::unique_lock lock(mutex);
                while (true)
                {
                    changed.wait(lock, [&]() { return stop || next >= files.size() || next < writtenCount + window; });
                    if (stop || next >= files.size())
                        return;
                    const size_t index = next++;
                    lock.unlock();
                    StoredFile file = StoreFile(root / files[index], compress, level);
                    lock.lock();
                    stored[index] = std::move(file);
                    ready[index] = 1;
                    changed.notify_all();
                }
            });
        for (size_t index = 0; index < files.size() && error.empty(); ++index)
        {
            StoredFile file;
            {
                std::unique_lock lock(mutex);
                changed.wait(lock, [&]() { return ready[index] != 0; });
                file = std::move(stored[index]);
                writtenCount = index + 1;
            }
            changed.notify_all();
            if (!file.Read)
            {
                error = "cannot read " + (root / files[index]).generic_string();
                break;
            }
            uint64_t offset = static_cast<uint64_t>(out.tellp());
            const uint64_t padding = (16 - offset % 16) % 16;
            static const char zeros[16] = {};
            out.write(zeros, static_cast<std::streamsize>(padding));
            offset += padding;
            out.write(file.Bytes.data(), static_cast<std::streamsize>(file.Bytes.size()));
            if (!out)
            {
                error = "writing " + packPath.generic_string() + " failed (is the disk full?)";
                break;
            }
            written.push_back({ files[index].lexically_normal().generic_string(), offset, file.UncompressedSize, file.Bytes.size(), file.Flags });
        }
        {
            std::lock_guard lock(mutex);
            stop = true;
        }
        changed.notify_all();
        for (std::thread& thread : threads)
            thread.join();
        if (!error.empty())
            return false;

        for (const auto& [path, text] : texts)
        {
            written.push_back({ path, static_cast<uint64_t>(out.tellp()), text.size(), text.size(), 0 });
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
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
        out.seekp(sizeof(kMagicV3) + sizeof(uint32_t) * 2);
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
        const bool isV3 = std::memcmp(magic, kMagicV3, sizeof(magic)) == 0;
        if (!in || (!isV1 && !isV2 && !isV3) || !ReadValue(in, version) ||
            (isV1 && version != kVersionV1) || (isV2 && version != kVersionV2) || (isV3 && version != kVersionV3) ||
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

            if (!ReadEntry(in, nullptr, item.Meta, raw))
            {
                error = "failed reading or unpacking the entry " + item.Path;
                return false;
            }
            const char* outPtr = raw.data();
            const size_t outSize = raw.size();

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
