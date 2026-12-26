// The file watcher (Utils/NOXWatcher): a file that changed is reported once, whole, however the program that wrote it did that.
#include "NoxCore/Utils/NOXWatcher.h"

#include <atomic>
#include <condition_variable>
#include <mutex>

void TestFileWatcher()
{
    std::printf("File watcher\n");
    namespace fs = std::filesystem;
    using namespace std::chrono_literals;
    const fs::path folder = fs::temp_directory_path() / "NoxFileWatcherTest";
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder / "Models");
    const auto write = [](const fs::path& path, size_t bytes, char fill)
    {
        std::ofstream file(path, std::ios::binary);
        file << std::string(bytes, fill);
    };
    const fs::path model = folder / "Models" / "Hunter.glb";
    write(model, 1000, 'a');

    std::mutex mutex;
    std::condition_variable wake;
    std::vector<std::pair<std::string, uintmax_t>> reports; // the file's name and its size when it was reported
    {
        std::atomic<int> first = 0, second = 0; // (outlive the watcher)
        Utils::NOXWatcher watcher;
        std::this_thread::sleep_for(50ms); // (written before the watch began)
        watcher.watch(folder, [&](const fs::path& path)
        {
            std::error_code ignored;
            std::scoped_lock lock(mutex);
            reports.emplace_back(path.filename().string(), fs::file_size(path, ignored));
            wake.notify_all();
        });
        std::this_thread::sleep_for(100ms);
        // The reports of what was just done: waits for the first, then as long as a second one could take.
        const auto taken = [&](std::chrono::milliseconds limit = 3000ms)
        {
            std::unique_lock lock(mutex);
            if (wake.wait_for(lock, limit, [&]() { return !reports.empty(); }))
                wake.wait_for(lock, 700ms, [&]() { return reports.size() > 1; });
            return std::exchange(reports, {});
        };

        {
            std::ifstream file(model, std::ios::binary);
            std::string text(1000, ' ');
            file.read(text.data(), 1000);
        }
        Check(taken(900ms).empty(), "a file that is only read is not reported");

        write(model, 2000, 'b');
        auto got = taken();
        Check(got.size() == 1 && got[0] == std::pair<std::string, uintmax_t>("Hunter.glb", 2000), "a file written in place is reported once");

        // One file watched twice (a shader two pipelines are built from): both watches hear of every change.
        const fs::path shader = folder.parent_path() / "NoxFileWatcherTest.slang";
        write(shader, 100, 's');
        std::this_thread::sleep_for(50ms);
        watcher.watch(shader, [&](const fs::path&) { ++first; });
        watcher.watch(shader, [&](const fs::path&) { ++second; });
        std::this_thread::sleep_for(100ms);
        bool bothEveryTime = true;
        for (int change = 1; change <= 3; ++change)
        {
            write(shader, 100 + change, 's');
            for (int wait = 0; wait < 60 && (first < change || second < change); ++wait)
                std::this_thread::sleep_for(50ms);
            std::this_thread::sleep_for(400ms); // (a second report would come now)
            bothEveryTime = bothEveryTime && first == change && second == change;
        }
        Check(bothEveryTime, "a file watched twice is reported to both watches, once each");

        write(folder / "Models" / ".Hunter.part", 3000, 'c');
        fs::rename(folder / "Models" / ".Hunter.part", model);
        got = taken();
        Check(got.size() == 1 && got[0] == std::pair<std::string, uintmax_t>("Hunter.glb", 3000), "a file replaced by another one moved over it is reported once");

        write(folder / "Models" / ".Hunter.old", 2500, 'd');
        fs::last_write_time(folder / "Models" / ".Hunter.old", fs::file_time_type::clock::now() - 48h);
        fs::rename(folder / "Models" / ".Hunter.old", model);
        got = taken();
        Check(got.size() == 1 && got[0].second == 2500, "also by an older one");

        {
            std::ofstream file(model, std::ios::binary);
            for (int piece = 0; piece < 6; ++piece)
            {
                file << std::string(500000, static_cast<char>('0' + piece));
                file.flush();
                std::this_thread::sleep_for(200ms);
            }
            // Quiet for longer than the watcher waits, but not closed yet.
            std::this_thread::sleep_for(800ms);
            file << "end";
        }
        got = taken();
        Check(got.size() == 1 && got[0].second == 3000003, "a file written in pieces is reported once, when it is whole");

        write(folder / "Models" / "New.glb", 700, 'e');
        got = taken();
        Check(got.size() == 1 && got[0] == std::pair<std::string, uintmax_t>("New.glb", 700), "a new file is reported");

        write(model, 10, 'f');
        fs::remove(model);
        Check(taken(900ms).empty(), "a file that is gone again is not");
    }
    fs::remove_all(folder, error);
    fs::remove(folder.parent_path() / "NoxFileWatcherTest.slang", error);
}
