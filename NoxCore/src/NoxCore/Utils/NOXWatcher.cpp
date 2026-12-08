#include "NOXWatcher.h"

#include "NoxCore/Core/Log.h"

namespace Utils
{
#ifdef __APPLE__
    NOXWatcher::~NOXWatcher()
    {
        {
            std::scoped_lock lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        if (m_pollThread.joinable())
            m_pollThread.join();
    }

    void NOXWatcher::ensurePollThreadStartedLocked()
    {
        if (!m_pollThread.joinable())
            m_pollThread = std::thread([this]() { pollLoop(); });
    }

    void NOXWatcher::watch(std::filesystem::path path, std::function<void(const std::filesystem::path&)> onModified)
    {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec))
        {
            NOX_CORE_ERROR("NOXWatcher::watch Cannot watch path because it does not exist: {}", path.string());
            return;
        }

        const std::filesystem::path absPath = std::filesystem::absolute(path, ec);
        if (ec)
            return;
        const bool isDir = std::filesystem::is_directory(absPath, ec);
        const std::filesystem::file_time_type watchStart = std::filesystem::file_time_type::clock::now();

        std::filesystem::file_time_type initialWrite = watchStart;
        if (!isDir)
        {
            const auto wt = std::filesystem::last_write_time(absPath, ec);
            if (!ec)
                initialWrite = wt;
        }

        {
            std::scoped_lock lock(m_mutex);
            const std::string key = absPath.string();
            m_fileTimestamps.try_emplace(key, std::chrono::steady_clock::now());
            if (!isDir)
                m_lastWriteTimes.try_emplace(key, initialWrite);
            m_entries.push_back(PollEntry{ absPath, isDir, std::move(onModified), watchStart });
            ensurePollThreadStartedLocked();
        }
    }

    void NOXWatcher::pollLoop()
    {
        constexpr auto kPollInterval = std::chrono::milliseconds(250);
        while (true)
        {
            std::vector<PollEntry> snapshot;
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait_for(lock, kPollInterval, [this]() { return m_stop; });
                if (m_stop)
                    return;
                snapshot = m_entries;
            }

            std::vector<std::pair<std::function<void(const std::filesystem::path&)>, std::filesystem::path>> pending;

            auto checkFile = [&](const PollEntry& entry, const std::filesystem::path& filePath)
            {
                std::error_code ec;
                if (!std::filesystem::is_regular_file(filePath, ec))
                    return;
                const auto writeTime = std::filesystem::last_write_time(filePath, ec);
                if (ec)
                    return;

                const std::string key = filePath.string();
                {
                    std::scoped_lock lock(m_mutex);
                    auto writeIt = m_lastWriteTimes.find(key);
                    const auto lastWrite = writeIt != m_lastWriteTimes.end() ? writeIt->second : entry.WatchStart;
                    if (writeTime <= lastWrite)
                        return;

                    const auto now = std::chrono::steady_clock::now();
                    auto& lastTime = m_fileTimestamps[key];
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastTime).count() < 300)
                        return;

                    lastTime = now;
                    m_lastWriteTimes[key] = writeTime;
                }

                NOX_CORE_INFO("NOXWatcher: {}", filePath.string());
                if (entry.Callback)
                    pending.emplace_back(entry.Callback, filePath);
            };

            for (const PollEntry& entry : snapshot)
            {
                if (!entry.IsDirectory)
                {
                    checkFile(entry, entry.Path);
                    continue;
                }

                std::error_code ec;
                auto it = std::filesystem::recursive_directory_iterator(
                    entry.Path, std::filesystem::directory_options::skip_permission_denied, ec);
                const auto end = std::filesystem::recursive_directory_iterator();
                for (; !ec && it != end; it.increment(ec))
                {
                    const auto& p = it->path();
                    const std::string name = p.filename().string();
                    if (name.size() > 1 && name[0] == '.' && name != "..")
                    {
                        if (it->is_directory(ec))
                            it.disable_recursion_pending();
                        continue;
                    }
                    if (it->is_regular_file(ec))
                        checkFile(entry, p);
                }
            }

            for (const auto& [cb, modifiedPath] : pending)
                cb(modifiedPath);
        }
    }
#else
    NOXWatcher::~NOXWatcher() = default;

    void NOXWatcher::watch(std::filesystem::path path, std::function<void(const std::filesystem::path&)> onModified)
    {
        if (!std::filesystem::exists(path))
        {
            NOX_CORE_ERROR("NOXWatcher::watch Cannot watch path because it does not exist: {}", path.string());

            return;
        }

        std::filesystem::path absPath = std::filesystem::absolute(path);
        std::string absolutePathStr = absPath.string();
        bool isDir = std::filesystem::is_directory(absPath);

        // Files not written after this point have unchanged content, whatever events arrive for them.
        const std::filesystem::file_time_type watchStart = std::filesystem::file_time_type::clock::now();

        {
            std::scoped_lock lock(m_mutex);
            m_fileTimestamps[absolutePathStr] = std::chrono::steady_clock::now();
        }

        m_activeWatches.push_back(std::make_unique<filewatch::FileWatch<std::string>>(
            absolutePathStr,
            [this, onModified, absPath, isDir, watchStart](const std::string& pathStr, const filewatch::Event change_type)
            {
                if (change_type != filewatch::Event::modified)
                    return;

                // Tool folders inside the watched one (.idea, .vs, .git, .vscode): an IDE rewrites its workspace files there
                // all the time, and nothing in them is an asset or a script.
                if (isDir)
                {
                    for (const auto& part : std::filesystem::path(pathStr))
                    {
                        const std::string name = part.string();
                        if (name.size() > 1 && name[0] == '.' && name != "..")
                            return;
                    }
                }

                // If directory: pathStr is relative to it.
                // If single file: the modified path is the file itself!
                std::filesystem::path modifiedPath = isDir ? (absPath / pathStr) : absPath;
                std::string key = modifiedPath.string();

                // If the file was deleted or removed, do not trigger reimport!
                std::error_code ec;
                if (!std::filesystem::is_regular_file(modifiedPath, ec))
                    return;
                const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(modifiedPath, ec);
                if (ec)
                    return;

                {
                    std::scoped_lock lock(m_mutex);

                    // On Windows FileWatch listens for last-access, attribute and security changes too, and
                    // reports all of them as "modified" - so merely READING a file (an IDE, git, the search
                    // indexer, antivirus, grep) queued a hot-reload/reimport. Only a newer write time means
                    // the content actually changed.
                    auto writeIt = m_lastWriteTimes.find(key);
                    const std::filesystem::file_time_type lastWrite = writeIt != m_lastWriteTimes.end() ? writeIt->second : watchStart;
                    if (writeTime <= lastWrite)
                        return;

                    auto currentTime = std::chrono::steady_clock::now();
                    auto& lastTime = m_fileTimestamps[key];
                    auto elapsedTime = std::chrono::duration_cast<std::chrono::milliseconds>(currentTime - lastTime).count();
                    if (elapsedTime < 300)
                        return;

                    lastTime = currentTime;
                    m_lastWriteTimes[key] = writeTime;
                }

                NOX_CORE_INFO("NOXWatcher: {}", modifiedPath.string());

                if (onModified)
                {
                    onModified(modifiedPath);
                }
            }
        ));
    }
#endif
}
