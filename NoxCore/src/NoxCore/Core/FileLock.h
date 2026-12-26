#pragma once
// A lock between programs: a file held open by one at a time (the editor on a project, against a command that writes its files). The system
// lets go of it however the program ends, so a crash leaves nothing locked.

#include <filesystem>
#include <memory>

namespace Nox
{
    class FileLock
    {
    public:
        // Null when another program holds it, or when the file cannot be made (its folder is created).
        static std::unique_ptr<FileLock> TryLock(const std::filesystem::path& path);
        ~FileLock();

        FileLock(const FileLock&) = delete;
        FileLock& operator=(const FileLock&) = delete;

    private:
        explicit FileLock(intptr_t handle) : m_Handle(handle) {}
        intptr_t m_Handle;
    };
}
