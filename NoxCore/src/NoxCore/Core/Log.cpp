#include "Log.h"
#include "LogBuffer.h"
#include "core.h"

#include <cstdlib>
#include <exception>
#include <format>
#if defined(__APPLE__) && !NOX_DIST
#include <thread>
#include <unistd.h>
#endif

#include "spdlog/sinks/stdout_color_sinks.h"
#include <spdlog/sinks/basic_file_sink.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

namespace Nox
{
    std::shared_ptr<spdlog::logger> Log::s_CoreLogger;
    std::shared_ptr<spdlog::logger> Log::s_ClientLogger;

    void Log::OpenPlayerLog(const std::filesystem::path& folder)
    {
#if NOX_DIST
        static bool s_Open = false;
        if (s_Open)
            return;
        s_Open = true;
        std::filesystem::path target = folder;
        if (target.empty())
        {
            if (char* prefPath = SDL_GetPrefPath("Nox", "Game"))
            {
                target = std::filesystem::path(reinterpret_cast<const char8_t*>(prefPath));
                SDL_free(prefPath);
            }
        }
        try
        {
            auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((target / "Game.log").string(), true);
            sink->set_pattern("%v");
            std::vector<LogEntry> earlier;
            LogBuffer::Get().CopySince(0, earlier);
            for (const LogEntry& entry : earlier)
                sink->log(spdlog::details::log_msg(entry.Logger, entry.Level, std::format("[{}] {}: {}", entry.Clock, entry.Logger, entry.Text)));
            sink->set_pattern("%^[%T.%e] %n: %v%$");
            s_CoreLogger->sinks().push_back(sink); // (the program's start: no other thread writes yet)
            s_ClientLogger->sinks().push_back(sink);
        }
        catch (const std::exception&)
        {
            // (a folder that cannot be written: the game runs without a log)
        }
#else
        (void)folder;
#endif
    }

    void Log::Init(const std::string& fileName)
    {
        std::vector<spdlog::sink_ptr> logSinks;
#if NOX_DIST
        // A shipped game: no console, and its folder may be read-only (Program Files): the log goes to the player's folder of the game
        // (OpenPlayerLog, once its project was read). Until then the lines are in memory (LogBuffer below).
        (void)fileName;
#else
        logSinks.emplace_back(std::make_shared<spdlog::sinks::stdout_color_sink_mt>());
        logSinks.emplace_back(std::make_shared<spdlog::sinks::basic_file_sink_mt>(fileName, true));
#endif
        for (const spdlog::sink_ptr& sink : logSinks)
            sink->set_pattern("%^[%T.%e] %n: %v%$"); // (milliseconds: start-up and hitches are read from the log)
        // The recent lines in memory: the editor's Output Log (and tools) read them from there (LogBuffer).
        logSinks.push_back(LogBuffer::CreateSink());
        
        s_CoreLogger = std::make_shared<spdlog::logger>("NOX", logSinks.begin(), logSinks.end());
        spdlog::register_logger(s_CoreLogger);
        s_CoreLogger->set_level(spdlog::level::trace);

        s_ClientLogger = std::make_shared<spdlog::logger>("APP", logSinks.begin(), logSinks.end());
        spdlog::register_logger(s_ClientLogger);
        s_ClientLogger->set_level(spdlog::level::trace);

        // Warnings and errors are written through (a buffered tail is lost in a crash); flushing every info line made
        // asset loads crawl.
        s_CoreLogger->flush_on(spdlog::level::warn);
        s_ClientLogger->flush_on(spdlog::level::warn);
        // The rest at least once a second: a process ended from outside (the editor closing its multiplayer Play's players, the task
        // manager) keeps its log up to then.
        spdlog::flush_every(std::chrono::seconds(1));

#if defined(__APPLE__) && !NOX_DIST
        // Apple's Metal API validation layer writes failed assertions directly to stderr rather than through a user
        // callback. Only forward genuine Metal API validation failures into Nox.log so unrelated macOS OSLOG noise
        // (AppIntents, ViewBridge, MTLCompiler XPC retry lines, etc.) does not pollute the Editor Output Log.
        static bool s_stderrTeeInstalled = false;
        if (!s_stderrTeeInstalled)
        {
            int pipeFds[2] = { -1, -1 };
            const int origStderr = dup(STDERR_FILENO);
            if (origStderr != -1 && pipe(pipeFds) == 0 && dup2(pipeFds[1], STDERR_FILENO) != -1)
            {
                close(pipeFds[1]);
                s_stderrTeeInstalled = true;
                std::thread([readFd = pipeFds[0], origStderr]()
                {
                    char buf[2048];
                    std::string line;
                    while (true)
                    {
                        const ssize_t n = read(readFd, buf, sizeof(buf));
                        if (n <= 0)
                            break;
                        ssize_t written = 0;
                        while (written < n)
                        {
                            const ssize_t w = write(origStderr, buf + written, static_cast<size_t>(n - written));
                            if (w <= 0)
                                break;
                            written += w;
                        }
                        for (ssize_t i = 0; i < n; ++i)
                        {
                            const char c = buf[i];
                            if (c == '\n')
                            {
                                if (!line.empty() && s_CoreLogger)
                                {
                                    const bool isMetalValidation =
                                        line.find("MTLDebug") != std::string::npos ||
                                        line.find("MTL4Debug") != std::string::npos ||
                                        line.find("failed assertion") != std::string::npos ||
                                        line.find("Assertion failed") != std::string::npos;
                                    if (isMetalValidation)
                                        s_CoreLogger->error("[MetalValidation] {}", line);
                                }
                                line.clear();
                            }
                            else if (c != '\r')
                            {
                                line.push_back(c);
                            }
                        }
                    }
                    close(readFd);
                    close(origStderr);
                }).detach();
            }
            else
            {
                if (origStderr != -1) close(origStderr);
                if (pipeFds[0] != -1) close(pipeFds[0]);
                if (pipeFds[1] != -1) close(pipeFds[1]);
            }
        }
#endif

        // An exception nothing caught (e.g. vk::DeviceLostError) otherwise ends the process without a word, taking the
        // buffered tail of the log with it: log what it was and flush, then terminate as before.
        std::set_terminate([]
        {
            if (const std::exception_ptr exception = std::current_exception())
            {
                try
                {
                    std::rethrow_exception(exception);
                }
                catch (const std::exception& error)
                {
                    s_CoreLogger->critical("Unhandled exception: {}", error.what());
                }
                catch (...)
                {
                    s_CoreLogger->critical("Unhandled exception of unknown type");
                }
            }
            s_CoreLogger->flush();
            std::abort();
        });
    }

    namespace Detail
    {
        void ReportAssertFailure(bool core, const std::string& message)
        {
            const std::shared_ptr<spdlog::logger>& logger = core ? Log::GetCoreLogger() : Log::GetClientLogger();
            if (logger)
                logger->error("{}", message);
        }
    }
}
