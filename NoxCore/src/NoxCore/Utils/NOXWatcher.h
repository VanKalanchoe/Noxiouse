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
        std::unordered_map<std::string, std::chrono::steady_clock::time_point> m_fileTimestamps;
        std::unordered_map<std::string, std::filesystem::file_time_type> m_lastWriteTimes;
#else
        std::vector<std::unique_ptr<filewatch::FileWatch<std::string>>> m_activeWatches;

        // Every FileWatch runs its callback on its own thread, all touching these.
        std::mutex m_mutex;
        std::unordered_map<std::string, std::chrono::steady_clock::time_point> m_fileTimestamps;
        std::unordered_map<std::string, std::filesystem::file_time_type> m_lastWriteTimes;
#endif
    };
}
