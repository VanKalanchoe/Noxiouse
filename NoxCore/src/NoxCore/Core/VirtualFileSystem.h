#pragma once

#include <cstdint>
#include <filesystem>
#include <istream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Nox
{
    // How the engine reads asset files (docs/plans/Runtime_And_Packaging_Plan_2026-10.md R4): a loose file on disk when there is one,
    // else the entry of a mounted pack file (.npak) that holds it. The editor mounts nothing, so every read is the loose file;
    // a packaged game mounts Game/*.npak over its asset directory and reads assets out of them, only the table of contents
    // staying in memory.
    //
    // .npak (little endian):
    //   v1 ("NOXPAK01", version 1): uncompressed entries; TOC record = path + uint64 offset + uint64 size.
    //   v2 ("NOXPAK02", version 2): per-entry optional Zstd compression; TOC record = path + uint64 offset +
    //                               uint64 uncompressedSize + uint64 storedSize + uint32 flags (bit 0 = Zstd).
    //   v3 ("NOXPAK03", version 3): v2's TOC; flags bit 1 = the entry is compressed in blocks of 64 KB, each on its own (a table of where
    //                               they end, uint64 each, then the blocks), as Unreal's containers are.
    // Files read in pieces while the game runs (.ntex, .ktx2, .nsmesh, .nmesh) are stored in blocks, so ReadRange unpacks only those it needs;
    // the others are compressed whole, and formats that are compressed already (.png, .ogg, .mp4, ...) are stored as they are.
    namespace VFS
    {
        // Mounts a pack: its entries appear as files under `root`. False when it is not a readable pack.
        bool MountPack(const std::filesystem::path& pack, const std::filesystem::path& root);
        // Every *.npak in `directory`, over `root`; how many mounted.
        size_t MountPacks(const std::filesystem::path& directory, const std::filesystem::path& root);
        void UnmountAll();
        bool HasMounts();

        bool Exists(const std::filesystem::path& path);
        std::optional<uint64_t> FileSize(const std::filesystem::path& path);
        bool ReadBytes(const std::filesystem::path& path, std::vector<char>& out);
        bool ReadText(const std::filesystem::path& path, std::string& out);
        // The text, or empty when the file is in neither place (a YAML document that then parses as empty).
        std::string ReadTextOrEmpty(const std::filesystem::path& path);
        // `size` bytes from `offset` into `destination` (a streamed texture's mips): only that range, from a pack as from a file.
        bool ReadRange(const std::filesystem::path& path, uint64_t offset, uint64_t size, void* destination);
        // A stream over the file: the loose file itself, or an in-memory stream of the pack entry's bytes. Null if neither exists.
        std::unique_ptr<std::istream> Open(const std::filesystem::path& path);

        // Writes a pack of `files` (paths relative to `root`); false and `error` when it could not be written.
        // `compress`: with Zstd at `level` (1-22: a higher one takes longer to write and makes a smaller file; reading is as fast).
        // `texts`: files that are only in the pack (path -> content).
        bool WritePack(const std::filesystem::path& pack, const std::filesystem::path& root, const std::vector<std::filesystem::path>& files,
                       std::string& error, uint64_t* bytesWritten = nullptr, bool compress = true, int level = 6,
                       const std::map<std::string, std::string>& texts = {});

        // Unpacks every entry of `pack` into `destinationRoot` (used for Shaders.npak -> player local cache).
        bool ExtractPack(const std::filesystem::path& pack, const std::filesystem::path& destinationRoot,
                         std::string& error, size_t* filesExtracted = nullptr, uint64_t* bytesExtracted = nullptr);
    }
}
