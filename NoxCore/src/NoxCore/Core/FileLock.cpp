#include "FileLock.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace Nox
{
    std::unique_ptr<FileLock> FileLock::TryLock(const std::filesystem::path& path)
    {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
#ifdef _WIN32
        // Shared with nobody; Windows deletes the file with the last handle.
        const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return nullptr;
        return std::unique_ptr<FileLock>(new FileLock(reinterpret_cast<intptr_t>(handle)));
#else
        // (The file stays: deleting it would let another program lock a new one of the same name while this one is held.)
        const int file = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (file < 0)
            return nullptr;
        if (flock(file, LOCK_EX | LOCK_NB) != 0)
        {
            close(file);
            return nullptr;
        }
        return std::unique_ptr<FileLock>(new FileLock(file));
#endif
    }

    FileLock::~FileLock()
    {
#ifdef _WIN32
        CloseHandle(reinterpret_cast<HANDLE>(m_Handle));
#else
        close(static_cast<int>(m_Handle));
#endif
    }
}
