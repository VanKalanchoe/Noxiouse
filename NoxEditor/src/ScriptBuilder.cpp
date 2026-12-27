#include "ScriptBuilder.h"

#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Scripting/ScriptEngine.h"
#include "NoxCore/Utils/NOXWatcher.h"

namespace Nox
{
    namespace
    {
        constexpr std::chrono::milliseconds kDebounce{ 750 };

#ifdef NDEBUG
        constexpr const char* kConfiguration = "Release";
#else
        constexpr const char* kConfiguration = "Debug";
#endif

        std::string BuildCommand(const std::filesystem::path& project, const std::filesystem::path& editorProject, const std::filesystem::path& log)
        {
            std::error_code ignored;
            std::string dotnetExe = "dotnet";
#ifdef __APPLE__
            // GUI launches (e.g. Xcode) omit /usr/local/share/dotnet and /opt/homebrew/bin from PATH.
            {
                std::vector<std::filesystem::path> candidates;
                if (const char* dotnetRoot = std::getenv("DOTNET_ROOT"); dotnetRoot && dotnetRoot[0] != '\0')
                    candidates.push_back(std::filesystem::path(dotnetRoot) / "dotnet");
                candidates.emplace_back("/usr/local/share/dotnet/dotnet");
                candidates.emplace_back("/opt/homebrew/bin/dotnet");
                candidates.emplace_back("/usr/local/bin/dotnet");
                for (const auto& candidate : candidates)
                {
                    if (std::filesystem::exists(candidate, ignored))
                    {
                        dotnetExe = "\"" + candidate.string() + "\"";
                        break;
                    }
                }
            }
#endif
            std::string command = dotnetExe + " build \"" + project.string() + "\" --configuration " + kConfiguration +
                                  " -nologo -verbosity:quiet > \"" + log.string() + "\" 2>&1";
            if (!editorProject.empty())
            {
                command += " && " + dotnetExe + " build \"" + editorProject.string() + "\" --configuration " + kConfiguration +
                           " -nologo -verbosity:quiet >> \"" + log.string() + "\" 2>&1";
            }
#ifdef _WIN32
            command = "\"" + command + "\"";
#endif
            return command;
        }

        void LogErrors(const std::vector<ScriptDiagnostic>& diagnostics)
        {
            for (const ScriptDiagnostic& diagnostic : diagnostics)
            {
                if (diagnostic.Severity != "error")
                    continue;
                const std::string place = diagnostic.File.empty() ? std::string()
                                        : std::format("{}({},{}): ", diagnostic.File, diagnostic.Line, diagnostic.Column);
                NOX_CORE_ERROR("[C# build] {}{} {}", place, diagnostic.Code, diagnostic.Message);
            }
        }
    }

    bool ScriptBuilder::BuildNow()
    {
        const std::filesystem::path project = ScriptEngine::GetProjectScriptsProject();
        if (project.empty())
            return true;
        const std::filesystem::path log = project.parent_path() / "obj" / "NoxBuild.log";
        std::error_code ignored;
        std::filesystem::create_directories(log.parent_path(), ignored);
        const auto began = std::chrono::steady_clock::now();
        const int result = std::system(BuildCommand(project, {}, log).c_str());
        if (result == 0)
        {
            NOX_CORE_INFO("Scripts: built {} ({:.1f} s)", project.filename().string(), std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count());
            return true;
        }
        std::ifstream file(log, std::ios::binary);
        LogErrors(ParseScriptBuildOutput(std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>())));
        NOX_CORE_ERROR("Scripts: the build failed; its full output is in {}", log.generic_string());
        return false;
    }

    ScriptBuilder::ScriptBuilder() = default;
    ScriptBuilder::~ScriptBuilder()
    {
        m_Watcher.reset();
        if (m_Build.valid())
            m_Build.wait();
    }

    void ScriptBuilder::SetProject(const std::filesystem::path& csproj, const std::filesystem::path& editorCsproj)
    {
        const std::filesystem::path resolvedEditor = editorCsproj.empty() ? ScriptEngine::GetProjectEditorScriptsProject() : editorCsproj;
        if (csproj == m_Project && resolvedEditor == m_EditorProject)
            return;
        m_Project = csproj;
        m_EditorProject = resolvedEditor;
        m_Watcher.reset();
        m_Changed = false;
        if (m_Project.empty())
            return;
        m_Log = m_Project.parent_path() / "obj" / "NoxBuild.log";
        m_Watcher = std::make_unique<Utils::NOXWatcher>();
        m_Watcher->watch(m_Project.parent_path(), [this](const std::filesystem::path& path)
        {
            if (path.extension() != ".cs")
                return;
            const std::string generic = path.generic_string();
            if (generic.find("/bin/") != std::string::npos || generic.find("/obj/") != std::string::npos)
                return;
            m_ChangedAt = std::chrono::steady_clock::now().time_since_epoch().count();
            m_Changed = true;
        });
    }

    void ScriptBuilder::RequestBuild()
    {
        m_BuildRequested = true;
    }

    void ScriptBuilder::StartBuild()
    {
        if (m_Project.empty())
        {
            m_Status = "No C# project in the project's scripts folder (" + Project::GetActiveScriptsDirectory().generic_string() + ")";
            NOX_CORE_WARN("Scripts: {}", m_Status);
            return;
        }
        std::error_code ignored;
        std::filesystem::create_directories(m_Log.parent_path(), ignored);
        // Refresh editor project discovery in case <scripts folder>/Editor/*.csproj was added while the editor was open.
        if (m_EditorProject.empty() || !std::filesystem::exists(m_EditorProject, ignored))
            m_EditorProject = ScriptEngine::GetProjectEditorScriptsProject();
        const std::string command = BuildCommand(m_Project, m_EditorProject, m_Log);
        m_Status = "Building " + m_Project.filename().string() + (m_EditorProject.empty() ? "..." : " + Editor...");
        NOX_CORE_INFO("Scripts: building {}{}", m_Project.generic_string(),
                      m_EditorProject.empty() ? std::string() : " + " + m_EditorProject.generic_string());
        m_BuildStarted = std::chrono::steady_clock::now();
        m_Build = std::async(std::launch::async, [command]() { return std::system(command.c_str()); });
    }

    void ScriptBuilder::Update()
    {
        if (m_Build.valid())
        {
            if (m_Build.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;
            const int result = m_Build.get();
            std::string output;
            {
                std::ifstream log(m_Log, std::ios::binary);
                output.assign(std::istreambuf_iterator<char>(log), std::istreambuf_iterator<char>());
            }
            BuildResult built;
            built.Number = m_LastResult.Number + 1;
            built.Succeeded = result == 0;
            built.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_BuildStarted).count();
            built.Diagnostics = ParseScriptBuildOutput(output);
            built.Log = m_Log;
            size_t errors = 0, warnings = 0;
            for (const ScriptDiagnostic& diagnostic : built.Diagnostics)
                (diagnostic.Severity == "error" ? errors : warnings)++;
            if (built.Succeeded)
            {
                built.Reloaded = ScriptEngine::ReloadAssembly();
                m_Status = built.Reloaded ? "Scripts built and reloaded" : "Scripts built; the reload failed (see the log)";
                NOX_CORE_INFO("Scripts: {} ({:.1f} s{})", m_Status, built.Seconds, warnings ? std::format(", {} warnings", warnings) : std::string());
            }
            else
            {
                LogErrors(built.Diagnostics);
                if (errors == 0)
                    NOX_CORE_ERROR("[C# build] the build failed without a compiler error; see {}", m_Log.generic_string());
                m_Status = "Script build failed (" + std::to_string(errors) + " errors)";
                NOX_CORE_ERROR("Scripts: build failed, the scripts that were running stay; full output in {}", m_Log.generic_string());
            }
            m_LastResult = std::move(built);
        }

        bool due = m_BuildRequested;
        if (!due && AutoBuild && m_Changed)
        {
            const auto changedAt = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(m_ChangedAt.load()));
            due = std::chrono::steady_clock::now() - changedAt >= kDebounce;
        }
        if (!due)
            return;
        m_BuildRequested = false;
        m_Changed = false;
        StartBuild();
    }
}
