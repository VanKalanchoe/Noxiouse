#pragma once

#ifndef __APPLE__
#include <FileWatch.hpp>
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Utils
{
    class NOXWatcher
    {
    public:
        NOXWatcher() = default;
        ~NOXWatcher();

        NOXWatcher(const NOXWatcher&) = delete;
        NOXWatcher& operator=(const NOXWatcher&) = delete;

        // Calls onModified (on a thread of the watcher's) with a file whose content changed: `path` itself, or any in it when it is a
        // folder. Written in place or replaced by another one moved over it, and only once it is whole: when its size and write time
        // have not changed for a moment and nobody has it open for writing.
        void watch(std::filesystem::path path, std::function<void(const std::filesystem::path&)> onModified);

    private:
#ifdef __APPLE__
        struct PollEntry
        {
            std::filesystem::path Path;
            bool IsDirectory = false;
            std::function<void(const std::filesystem::path&)> Callback;
            std::filesystem::file_time_type WatchStart;
        };

        void ensurePollThreadStartedLocked();
        void pollLoop();

        std::mutex m_mutex;
        std::condition_variable m_wake;
        bool m_stop = false;
        std::thread m_pollThread;
        std::vector<PollEntry> m_entries;
        std::unordered_map<std::string, std::filesystem::file_time_type> m_lastWriteTimes;
        std::unordered_map<std::string, std::pair<std::filesystem::file_time_type, uintmax_t>> m_seen; // changed, not reported yet
#else
        struct FileState
        {
            std::filesystem::file_time_type WriteTime{};
            uintmax_t Size = 0;
        };
        // A changed file that is not reported yet: it may still be written.
        struct Unsettled
        {
            std::filesystem::path Path;
            std::function<void(const std::filesystem::path&)> Callback;
            FileState Seen;
            std::chrono::steady_clock::time_point Since, QuietSince;
        };

        void SettleLoop();

        std::vector<std::unique_ptr<filewatch::FileWatch<std::string>>> m_activeWatches;

        // Every FileWatch runs its callback on its own thread, all touching these; m_settleThread calls the watches' callbacks.
        std::mutex m_mutex;
        std::condition_variable m_wake;
        bool m_stop = false;
        std::thread m_settleThread;
        std::unordered_map<std::string, Unsettled> m_unsettled; // by watch and path, like the next
        std::unordered_map<std::string, FileState> m_reported;
#endif
    };
}
