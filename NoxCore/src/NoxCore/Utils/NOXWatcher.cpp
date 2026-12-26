#include "NOXWatcher.h"

#include "NoxCore/Core/Log.h"

#include <cstdio>
#ifdef _WIN32
#include <share.h>
#endif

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

                const uintmax_t size = std::filesystem::file_size(filePath, ec);
                if (ec)
                    return;

                const std::string key = filePath.string();
                {
                    std::scoped_lock lock(m_mutex);
                    auto writeIt = m_lastWriteTimes.find(key);
                    const auto lastWrite = writeIt != m_lastWriteTimes.end() ? writeIt->second : entry.WatchStart;
                    if (writeIt != m_lastWriteTimes.end() ? writeTime == lastWrite : writeTime <= lastWrite)
                        return;

                    // Written once two looks in a row find the same: a large file arrives in pieces.
                    const auto [seen, first] = m_seen.try_emplace(key, writeTime, size);
                    if (first || seen->second != std::pair(writeTime, size))
                    {
                        seen->second = { writeTime, size };
                        return;
                    }
                    m_seen.erase(seen);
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
    namespace
    {
        // How long a file's size and write time have to stand still before it counts as written, and how often that is looked at.
        constexpr auto QuietTime = std::chrono::milliseconds(300);
        constexpr auto SettleInterval = std::chrono::milliseconds(50);
        // A file that was moved away again, or that a program never lets go of, is given up after this long.
        constexpr auto SettleLimit = std::chrono::seconds(60);

        // False while a program still has it open for writing.
        bool IsFinished(const std::filesystem::path& path)
        {
#ifdef _WIN32
            FILE* file = _wfsopen(path.c_str(), L"rb", _SH_DENYWR);
#else
            FILE* file = std::fopen(path.c_str(), "rb");
#endif
            if (!file)
                return false;
            std::fclose(file);
            return true;
        }
    }

    NOXWatcher::~NOXWatcher()
    {
        m_activeWatches.clear(); // no more events
        {
            std::scoped_lock lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        if (m_settleThread.joinable())
            m_settleThread.join();
    }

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
            if (!m_settleThread.joinable())
                m_settleThread = std::thread([this]() { SettleLoop(); });
        }

        // One file may be watched more than once (a shader two pipelines are built from): every watch hears of a change.
        const std::string watchKey = std::to_string(m_activeWatches.size()) + '|';
        m_activeWatches.push_back(std::make_unique<filewatch::FileWatch<std::string>>(
            absolutePathStr,
            [this, onModified, absPath, isDir, watchStart, watchKey](const std::string& pathStr, const filewatch::Event change_type)
            {
                // Many programs write a new file and move it over the old one, so that nobody ever sees half of it: no "modified" comes
                // for that, only the new name (or, across volumes, a file added).
                const bool moved = change_type == filewatch::Event::renamed_new || change_type == filewatch::Event::added;
                if (!moved && change_type != filewatch::Event::modified)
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
                const std::filesystem::path modifiedPath = isDir ? (absPath / pathStr) : absPath;

                // If the file was deleted or removed, do not trigger reimport!
                std::error_code ec;
                if (!std::filesystem::is_regular_file(modifiedPath, ec))
                    return;
                const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(modifiedPath, ec);
                if (ec)
                    return;
                const uintmax_t size = std::filesystem::file_size(modifiedPath, ec);
                if (ec)
                    return;

                const auto now = std::chrono::steady_clock::now();
                std::scoped_lock lock(m_mutex);
                const std::string key = watchKey + modifiedPath.string();
                const auto known = m_reported.find(key);
                // On Windows FileWatch listens for last-access, attribute and security changes too, and reports all of them as
                // "modified" - so merely READING a file (an IDE, git, the search indexer, antivirus, grep) queued a
                // hot-reload/reimport. Only another write time or size means the content actually changed. One moved here may be
                // older than what it replaces.
                if (known != m_reported.end() ? known->second.WriteTime == writeTime && known->second.Size == size : !moved && writeTime <= watchStart)
                    return;
                // Reported once it stands still (SettleLoop): a large file arrives in pieces, with an event for each.
                Unsettled& entry = m_unsettled[key];
                if (!entry.Callback)
                    entry.Since = now;
                entry.Path = modifiedPath;
                entry.Callback = onModified;
                if (entry.Seen.WriteTime != writeTime || entry.Seen.Size != size)
                {
                    entry.Seen = { writeTime, size };
                    entry.QuietSince = now;
                }
                m_wake.notify_all();
            }
        ));
    }

    void NOXWatcher::SettleLoop()
    {
        std::unique_lock lock(m_mutex);
        while (!m_stop)
        {
            if (m_unsettled.empty())
            {
                m_wake.wait(lock, [this]() { return m_stop || !m_unsettled.empty(); });
                continue;
            }
            m_wake.wait_for(lock, SettleInterval, [this]() { return m_stop; });

            const auto now = std::chrono::steady_clock::now();
            std::vector<Unsettled> settled;
            for (auto it = m_unsettled.begin(); it != m_unsettled.end();)
            {
                Unsettled& entry = it->second;
                std::error_code timeError, sizeError;
                const FileState state{ std::filesystem::last_write_time(entry.Path, timeError), std::filesystem::file_size(entry.Path, sizeError) };
                if (timeError || sizeError || state.WriteTime != entry.Seen.WriteTime || state.Size != entry.Seen.Size)
                {
                    entry.QuietSince = now; // still being written, or gone for a moment while it is replaced
                    if (!timeError && !sizeError)
                        entry.Seen = state;
                }
                else if (now - entry.QuietSince >= QuietTime && IsFinished(entry.Path))
                {
                    m_reported[it->first] = entry.Seen;
                    settled.push_back(std::move(entry));
                    it = m_unsettled.erase(it);
                    continue;
                }
                if (now - entry.Since > SettleLimit && (timeError || now - entry.QuietSince >= QuietTime))
                {
                    if (!timeError)
                        NOX_CORE_WARN("NOXWatcher: {} was changed but another program keeps it open; it is not read again", entry.Path.string());
                    it = m_unsettled.erase(it);
                    continue;
                }
                ++it;
            }

            lock.unlock();
            for (const Unsettled& entry : settled)
            {
                NOX_CORE_INFO("NOXWatcher: {}", entry.Path.string());
                if (entry.Callback)
                    entry.Callback(entry.Path);
            }
            lock.lock();
        }
    }
#endif
}
