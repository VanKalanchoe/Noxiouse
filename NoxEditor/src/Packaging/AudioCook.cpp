#include "AudioCook.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <mutex>
#include <system_error>
#include <thread>

#include <NoxAudio/AudioClip.h>

#include "NoxCore/Utils/Utils.h"

#ifdef NOX_HAS_VORBIS
#include <vorbis/vorbisenc.h>
#endif

namespace Nox
{
    bool EncodeVorbis(const std::vector<float>& samples, uint32_t channels, uint32_t sampleRate, float quality, std::vector<char>& file)
    {
        file.clear();
#ifdef NOX_HAS_VORBIS
        if (channels == 0 || channels > 2 || samples.empty() || samples.size() % channels != 0)
            return false;
        vorbis_info info;
        vorbis_info_init(&info);
        if (vorbis_encode_init_vbr(&info, static_cast<long>(channels), static_cast<long>(sampleRate), quality) != 0)
        {
            vorbis_info_clear(&info);
            return false;
        }
        vorbis_comment comment;
        vorbis_comment_init(&comment);
        vorbis_dsp_state state;
        vorbis_analysis_init(&state, &info);
        vorbis_block block;
        vorbis_block_init(&state, &block);
        ogg_stream_state stream;
        ogg_stream_init(&stream, 1); // (a fixed number: the same sound gives the same file)

        const auto append = [&](const ogg_page& page)
        {
            file.insert(file.end(), reinterpret_cast<const char*>(page.header), reinterpret_cast<const char*>(page.header) + page.header_len);
            file.insert(file.end(), reinterpret_cast<const char*>(page.body), reinterpret_cast<const char*>(page.body) + page.body_len);
        };
        ogg_page page;
        ogg_packet header, headerComment, headerCode;
        vorbis_analysis_headerout(&state, &comment, &header, &headerComment, &headerCode);
        ogg_stream_packetin(&stream, &header);
        ogg_stream_packetin(&stream, &headerComment);
        ogg_stream_packetin(&stream, &headerCode);
        while (ogg_stream_flush(&stream, &page) != 0) // (the sound begins on a page of its own, as the format asks)
            append(page);

        constexpr size_t kPiece = 1024;
        const size_t frames = samples.size() / channels;
        for (size_t at = 0; at <= frames; at += kPiece)
        {
            const size_t count = std::min(kPiece, frames - at);
            if (count > 0)
            {
                float** buffer = vorbis_analysis_buffer(&state, static_cast<int>(count));
                for (size_t i = 0; i < count; ++i)
                    for (uint32_t c = 0; c < channels; ++c)
                        buffer[c][i] = samples[(at + i) * channels + c];
                vorbis_analysis_wrote(&state, static_cast<int>(count));
            }
            if (count < kPiece)
                vorbis_analysis_wrote(&state, 0); // (the end: the last page says how many frames there are)
            while (vorbis_analysis_blockout(&state, &block) == 1)
            {
                vorbis_analysis(&block, nullptr);
                vorbis_bitrate_addblock(&block);
                ogg_packet packet;
                while (vorbis_bitrate_flushpacket(&state, &packet) != 0)
                {
                    ogg_stream_packetin(&stream, &packet);
                    while (ogg_stream_pageout(&stream, &page) != 0)
                        append(page);
                }
            }
        }
        while (ogg_stream_flush(&stream, &page) != 0)
            append(page);

        ogg_stream_clear(&stream);
        vorbis_block_clear(&block);
        vorbis_dsp_clear(&state);
        vorbis_comment_clear(&comment);
        vorbis_info_clear(&info);
        return true;
#else
        (void)samples, (void)channels, (void)sampleRate, (void)quality;
        return false;
#endif
    }

    AudioCookResult CookAudio(const std::vector<std::filesystem::path>& sources, const std::filesystem::path& cache, const std::atomic<bool>* cancel,
                              const std::function<void(size_t, size_t)>& progress)
    {
        namespace fs = std::filesystem;
        AudioCookResult result;
        std::vector<fs::path> work;
        for (const fs::path& source : sources)
        {
            std::string extension = source.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (extension == ".wav" || extension == ".flac") // (.ogg and .mp3 lost what they lose already: again would only cost quality)
                work.push_back(source);
        }
        std::sort(work.begin(), work.end());
        work.erase(std::unique(work.begin(), work.end()), work.end());
#ifndef NOX_HAS_VORBIS
        if (!work.empty())
            result.Problems.push_back("NoxEditor was built without libvorbis: sounds stay as large as they are in the project");
        return result;
#endif
        std::error_code error;
        fs::create_directories(cache, error);

        std::mutex mutex;
        std::atomic<size_t> next{ 0 };
        size_t finished = 0;
        const auto cook = [&](const fs::path& source, fs::path& cooked) -> std::string // (the problem, or nothing)
        {
            std::error_code fileError;
            const uint64_t size = fs::file_size(source, fileError);
            const XXH128_hash_t hash = Utility::calcul_hash_streaming(source.string());
            const std::string name = std::format("{:016x}{:016x}-q{:.0f}", hash.high64, hash.low64, kPackageAudioQuality * 100.0f);
            const fs::path file = cache / (name + ".ogg"), keep = cache / (name + ".keep"); // (.keep: it does not get smaller)
            if (fs::exists(keep, fileError))
                return {};
            if (fs::file_size(file, fileError) > 0 && !fileError)
            {
                cooked = file;
                return {};
            }
            const NoxAudio::Ref<NoxAudio::AudioClip> clip = NoxAudio::AudioClip::Load(source, NoxAudio::AudioLoadType::DecompressOnLoad);
            if (!clip || clip->GetSamples().empty())
                return "not a sound that can be read, shipped as it is: " + source.generic_string();
            std::vector<char> bytes;
            const bool smaller = EncodeVorbis(clip->GetSamples(), clip->GetChannels(), clip->GetSampleRate(), kPackageAudioQuality, bytes) &&
                                 bytes.size() * 10 <= size * 9;
            if (!smaller)
                bytes.clear();
            const fs::path target = smaller ? file : keep;
            fs::path temporary = target;
            temporary += ".new";
            {
                std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
                out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                out.close();
                if (!out)
                    return "could not be written: " + target.generic_string();
            }
            fs::rename(temporary, target, fileError); // (whole or not at all)
            if (fileError)
                return "could not be written: " + target.generic_string();
            if (smaller)
                cooked = file;
            return {};
        };
        const auto run = [&]()
        {
            for (size_t i = next.fetch_add(1); i < work.size() && !(cancel && cancel->load()); i = next.fetch_add(1))
            {
                fs::path cooked;
                std::string problem = cook(work[i], cooked);
                size_t done = 0;
                {
                    std::lock_guard lock(mutex);
                    if (!problem.empty())
                        result.Problems.push_back("Sound " + problem);
                    if (!cooked.empty())
                    {
                        std::error_code sizeError;
                        result.SourceBytes += fs::file_size(work[i], sizeError);
                        result.CookedBytes += fs::file_size(cooked, sizeError);
                        result.Files.emplace(work[i], std::move(cooked));
                    }
                    done = ++finished;
                }
                if (progress)
                    progress(done, work.size());
            }
        };
        std::vector<std::thread> threads;
        const size_t count = std::min<size_t>(work.size(), std::clamp(std::thread::hardware_concurrency() / 2u, 1u, 6u));
        for (size_t i = 1; i < count; ++i)
            threads.emplace_back(run);
        run();
        for (std::thread& thread : threads)
            thread.join();
        return result;
    }
}
