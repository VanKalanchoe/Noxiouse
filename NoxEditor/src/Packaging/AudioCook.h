#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

// The sounds of a packaged game: .wav and .flac become Ogg Vorbis (Xiph's encoder), as a picture becomes a .ntex. The project keeps its files, and the
// game finds a sound by the same path: what a file is, is read from its first bytes, not from its name. Only the editor has the encoder.
namespace Nox
{
    // Vorbis' quality scale, 0 to 1: 0.6 is about 190 kbit/s in stereo at 44.1 kHz (quieter and simpler sounds take less).
    inline constexpr float kPackageAudioQuality = 0.6f;

    // Interleaved samples (-1 to 1) as an Ogg Vorbis file. The same samples give the same file; it decodes to as many frames as went in, so a loop
    // stays a loop. False: this build has no encoder, or it does not take the format.
    bool EncodeVorbis(const std::vector<float>& samples, uint32_t channels, uint32_t sampleRate, float quality, std::vector<char>& file);

    struct AudioCookResult
    {
        std::map<std::filesystem::path, std::filesystem::path> Files; // source -> its Ogg file in the cache; a source that is not in it ships as it is
        uint64_t SourceBytes = 0; // of those files, before ...
        uint64_t CookedBytes = 0; // ... and after
        std::vector<std::string> Problems;
    };
    // Converts those of `sources` that are .wav or .flac and get at least a tenth smaller, on up to six threads. `cache` keeps the results by content, so
    // a second package converts only what changed.
    AudioCookResult CookAudio(const std::vector<std::filesystem::path>& sources, const std::filesystem::path& cache, const std::atomic<bool>* cancel = nullptr,
                              const std::function<void(size_t done, size_t total)>& progress = {});
}
