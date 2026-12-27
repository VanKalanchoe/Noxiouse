#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Packaging/ReleaseDuties.h"

namespace Nox
{
    struct PackageSettings
    {
        std::filesystem::path OutputDirectory;
        bool AllScenes = false;
        bool PackFiles = true;
        bool PrecompiledShadersOnly = true;
        bool Server = false;
        // The runtime without the released game's program (NoxRuntimeShipping): with console, F3 statistics and log lines, for testing.
        // A server is always one, as its console takes the server's commands.
        bool Development = false;
        // Files that could not be imported just now (relative to the asset directory): the package is refused when the game uses one of them.
        std::vector<std::filesystem::path> NotImported;
        // (What the game offers its players -- DLSS, multiplayer, ... -- is the project's: ProjectPackagingSettings.)
    };

    struct PackageReport
    {
        bool Success = false;
        bool Cancelled = false;
        std::string Error;
        size_t Assets = 0;
        size_t Files = 0;
        size_t Cooked = 0;
        uint64_t Bytes = 0;
        double Seconds = 0.0;
        std::filesystem::path Executable;
        std::vector<std::string> Warnings;
        std::vector<ReleaseDuty> BeforeRelease; // what the libraries' licences ask of the user (also written beside the game)
    };

    // What a running package does now (PackageJob::GetProgress).
    struct PackageProgress
    {
        std::string Step;          // e.g. "Copying files"
        uint64_t BytesDone = 0;    // of the copy step
        uint64_t BytesTotal = 0;
        size_t FilesDone = 0;
        size_t FilesTotal = 0;
        double Seconds = 0.0;      // since the start
    };

    // File > Package Game / Package Server, the editor kept running (Unreal packages in a process of its own while the editor stays
    // usable; this packaged on the main thread and froze the editor -- 17.9 s in the user's log of 2026-12-11). Start runs on the main
    // thread and reads what belongs to the editor: the settings checked, the scenes' assets and their metadata, the registry and project
    // file as text, the script assembly, the renderer's shader state. A worker thread then cooks the textures not cooked yet, copies,
    // writes the executable's details, cooks the UI documents and writes the pack. Files saved in the editor while it copies are copied
    // as they are on disk at that moment.
    class PackageJob
    {
    public:
        // Never null. A start that is refused (no project, no runtime, a bad output folder) gives a job that is done, with the error.
        static std::shared_ptr<PackageJob> Start(const PackageSettings& settings);
        ~PackageJob(); // cancels a job still running and waits for its worker

        PackageJob(const PackageJob&) = delete;
        PackageJob& operator=(const PackageJob&) = delete;

        bool IsDone() const { return m_Done.load(std::memory_order_acquire); }
        PackageProgress GetProgress() const;
        // Stops between two files; the output folder keeps what was written (a partial package).
        void Cancel() { m_Cancel.store(true, std::memory_order_relaxed); }
        bool IsCancelling() const { return m_Cancel.load(std::memory_order_relaxed) && !IsDone(); }
        void Wait();
        const PackageReport& GetReport() const { return m_Report; } // valid once IsDone()
        const PackageSettings& GetSettings() const { return m_Settings; }

        struct Plan; // (what Start read on the main thread; GamePackager.cpp)

    private:
        PackageJob() = default;
        void Run();
        void Finish();
        void SetStep(std::string step);
        bool Cancelled() const { return m_Cancel.load(std::memory_order_relaxed); }

        PackageSettings m_Settings;
        PackageReport m_Report;
        std::unique_ptr<Plan> m_Plan;
        std::thread m_Worker;
        std::atomic<bool> m_Done{ false };
        std::atomic<bool> m_Cancel{ false };
        std::atomic<uint64_t> m_BytesDone{ 0 };
        std::atomic<uint64_t> m_BytesTotal{ 0 };
        std::atomic<size_t> m_FilesDone{ 0 };
        std::atomic<size_t> m_FilesTotal{ 0 };
        mutable std::mutex m_StepMutex;
        std::string m_Step;
        double m_StartTime = 0.0;

        friend struct PackageWorker;
    };

    // Start + Wait: the package written before it returns (tools and tests).
    PackageReport PackageGame(const PackageSettings& settings);
}
