// EditorLayer: File > Package Game / Package Server and Create > Streaming Test World (D1).
#include "EditorLayer.h"

#include <format>

#include <NoxUI/Widgets/UIPropertyRows.h>
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include "ProjectManager/ProjectLibrary.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include "NoxCore/UI/Core/UILayer.h"
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIModal.h>
#include <NoxUI/Widgets/UIProgressBar.h>
#include <SDL3/SDL_misc.h>

namespace Nox
{
    namespace
    {
        std::string FormatBytes(uint64_t bytes)
        {
            const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
            return mb >= 1024.0 ? std::format("{:.2f} GB", mb / 1024.0) : std::format("{:.1f} MB", mb);
        }

        std::string FormatCount(size_t count)
        {
            std::string digits = std::to_string(count);
            for (int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
                digits.insert(static_cast<size_t>(i), ",");
            return digits;
        }

        void ShowFolder(const std::filesystem::path& folder)
        {
            SDL_OpenURL(("file:///" + folder.generic_string()).c_str());
        }
    }

    std::shared_ptr<PackageJob> EditorLayer::StartPackageJob(const PackageSettings& settings, std::string& error)
    {
        if (m_PackageJob && !m_PackageJob->IsDone())
        {
            error = "a package is still being written (File > Package Game shows its progress; Cancel stops it)";
            return nullptr;
        }
        if (m_SceneState != SceneState::Edit)
        {
            error = "packaging is done in Edit mode: stop Play first";
            return nullptr;
        }
        m_AssetEditors.EndPreviews(); // (the package cooks the scenes from disk; a preview's poses are not part of them)
        SaveScene();                  // the scene as edited is what ships
        m_PackageJob = PackageJob::Start(settings);
        m_PackageAnnounced = false;
        return m_PackageJob;
    }

    void EditorLayer::PollPackageJob()
    {
        if (!m_PackageJob || m_PackageAnnounced || !m_PackageJob->IsDone())
            return;
        m_PackageAnnounced = true;
        const PackageReport& report = m_PackageJob->GetReport();
        const char* what = m_PackageJob->GetSettings().Server ? "Package Server" : "Package Game";
        if (report.Success)
            Notify(report.Warnings.empty() ? NoxUI::UINotificationSeverity::Success : NoxUI::UINotificationSeverity::Warning,
                   std::string(what) + (report.Warnings.empty() ? ": done" : std::format(": done, {} warnings", report.Warnings.size())),
                   report.Executable.generic_string());
        else if (report.Cancelled)
            Notify(NoxUI::UINotificationSeverity::Warning, std::string(what) + ": cancelled", report.Error);
        else
            Notify(NoxUI::UINotificationSeverity::Error, std::string(what) + ": failed", report.Error);
    }

    void EditorLayer::ShowPackageDialog(bool server)
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer || !Project::GetActive())
            return;
        NoxUI::UIContext* context = &uiLayer->GetContext();
        // Each target its own folder by default (Build/<Project>, Build/<Project>Server); a folder typed for this target is kept.
        if (m_PackageOutputText.empty() || server != m_PackageSettings.Server)
        {
            const std::string name = Project::GetActive()->GetConfig().Name + (server ? "Server" : "");
            m_PackageOutputText = (Project::GetProjectDirectory() / "Build" / name).generic_string();
        }
        m_PackageSettings.Server = server;

        // What the dialog shows below its options: the job of this target, running or finished (one of the other target: nothing).
        auto job = [this, server]() -> PackageJob*
        {
            return m_PackageJob && m_PackageJob->GetSettings().Server == server ? m_PackageJob.get() : nullptr;
        };
        auto running = [this]() { return m_PackageJob && !m_PackageJob->IsDone(); };

        auto content = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        content->WidthMode = NoxUI::UISizeMode::Fill;
        NoxUI::UIPropertyRows rows(content, context);
        rows.Note(server ? "A dedicated server (Unreal's server target): the runtime named <Project>Server -- it starts as a dedicated server, no "
                           "window, GPU or sound, its console takes the server's commands -- with the scenes' cooked assets but no textures, fonts, "
                           "sound clips, baked acoustics or shaders. Clients join it with --connect=<its address>."
                         : "A folder that runs the game on its own: the runtime (NoxRuntime, renamed after the project), the engine's libraries, "
                           "scripts and shaders, and only the assets the scenes need, cooked, without their sources.");
        rows.String("Output Folder", &m_PackageOutputText, "a folder (made if missing)");
        PackageSettings* settings = &m_PackageSettings;
        rows.Check("Every Scene", [settings]() { return settings->AllScenes; }, [settings](bool v) { settings->AllScenes = v; },
                   "The start scene and what it uses is the game; tick this when scripts load other scenes.");
        rows.Check("Pack Files (Content.npak + Shaders.npak)", [settings]() { return settings->PackFiles; }, [settings](bool v) { settings->PackFiles = v; },
                   "Packs game assets into Content.npak and portable precompiled shaders into Zstd-compressed Shaders.npak. Off: loose folders, easier to inspect.");
        Ref<NoxUI::UIElement> shaders = rows.Check("Precompiled Shaders Only (no Slang)", [settings]() { return settings->PrecompiledShadersOnly; },
                   [settings](bool v) { settings->PrecompiledShadersOnly = v; },
                   "Ships only current portable shader bytecode (.spv / .dxil.bin / .nrmtl) without the Slang compiler (~38 MB saved). The player's GPU driver compiles local .bin caches on first run.");
        rows.EnableWhen(shaders, [server]() { return !server; }, []() { return std::string("a server has no shaders"); });
        rows.Check("Self-Contained .NET", [settings]() { return settings->SelfContainedDotNet; }, [settings](bool v) { settings->SelfContainedDotNet = v; },
                   "Copies the .NET 10 runtime into the game (~77 MB): it runs where .NET 10 is not installed. Off: players need .NET 10 Runtime installed.");
#ifdef _WIN32
        Ref<NoxUI::UIElement> dlss = rows.Check("Include DLSS / Streamline (~59 MB)", [settings]() { return settings->IncludeDLSS; },
                   [settings](bool v) { settings->IncludeDLSS = v; },
                   "Ships NVIDIA Streamline and DLSS Super Resolution DLLs. Uncheck to reduce package size if your game does not use DLSS.");
        rows.EnableWhen(dlss, [server]() { return !server; }, []() { return std::string("a server has no upscaler"); });
        Ref<NoxUI::UIElement> dlssRR = rows.Check("Include DLSS Ray Reconstruction (~46 MB)", [settings]() { return settings->IncludeDLSSRayReconstruction; },
                   [settings](bool v) { settings->IncludeDLSSRayReconstruction = v; },
                   "Ships NVIDIA DLSS Ray Reconstruction (nvngx_dlssd.dll). Requires DLSS / Streamline.");
        rows.EnableWhen(dlssRR, [server, settings]() { return !server && settings->IncludeDLSS; },
                        [server]() { return server ? std::string("a server has no denoiser") : std::string("requires DLSS / Streamline"); });
        Ref<NoxUI::UIElement> nrd = rows.Check("Include NRD Denoiser (~14 MB)", [settings]() { return settings->IncludeNRD; },
                   [settings](bool v) { settings->IncludeNRD = v; },
                   "Ships NVIDIA Real-Time Denoisers (NRD.dll / NRI.dll) for ray-traced shadows, reflections, and GI.");
        rows.EnableWhen(nrd, [server]() { return !server; }, []() { return std::string("a server has no denoiser"); });
        Ref<NoxUI::UIElement> networking = rows.Check("Include Networking (~19 MB)", [settings, server]() { return server ? true : settings->IncludeNetworking; },
                   [settings](bool v) { settings->IncludeNetworking = v; },
                   "Ships GameNetworkingSockets and its crypto/protobuf dependencies. Uncheck for single-player games to save ~19 MB.");
        rows.EnableWhen(networking, [server]() { return !server; }, []() { return std::string("a dedicated server always requires networking"); });
#endif

        // What the game takes from Window > Project Settings (kept there, as Unreal and Godot do: the editor's Play uses them too).
        rows.Header("From Project Settings", "Set in Window > Project Settings > Description and Packaged Game (the Project Settings... button below).");
        rows.Text([]()
        {
            const Ref<Project> project = Project::GetActive();
            if (!project)
                return std::string();
            const ProjectConfig& config = project->GetConfig();
            std::string text = config.GetDisplayName() + "  " + (config.Version.empty() ? std::string("(no version)") : config.Version);
            text += "   |   " + config.WindowMode;
            if (config.WindowMode == "Windowed")
                text += std::format(" {} x {}", config.ResolutionWidth, config.ResolutionHeight);
            text += config.Icon.empty() ? "   |   default icon" : "   |   icon " + config.Icon.filename().generic_string();
            return text;
        });

        // The button, and Cancel while it runs.
        auto buttonRow = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 8.0f);
        Ref<NoxUI::UIButton> package(new NoxUI::UIButton(server ? "Package Server" : "Package Game", [this]()
        {
            PackageSettings run = m_PackageSettings;
            run.OutputDirectory = std::filesystem::path(m_PackageOutputText);
            std::string error;
            if (!StartPackageJob(run, error))
                Notify(NoxUI::UINotificationSeverity::Warning, "Package Game", error);
        }));
        package->StyleVariant = "primary";
        package->Tooltip = "Saves the scene, then cooks, copies and packs on a worker thread: the editor keeps running, and closing this dialog "
                           "does not stop it (a notification says when it is done).";
        rows.EnableWhen(package, [running]() { return !running(); }, []() { return std::string("a package is being written"); });
        buttonRow->AddChild(package);
        Ref<NoxUI::UIButton> cancel(new NoxUI::UIButton("Cancel", [this]()
        {
            if (m_PackageJob)
                m_PackageJob->Cancel();
        }));
        cancel->Tooltip = "Stops after the file being copied; the output folder keeps a partial package.";
        rows.ShowWhen(cancel, [job]() { PackageJob* current = job(); return current && !current->IsDone(); });
        buttonRow->AddChild(cancel);
        content->AddChild(buttonRow);

        // Progress while it runs.
        Ref<NoxUI::UIProgressBar> bar(new NoxUI::UIProgressBar(0.0f));
        bar->WidthMode = NoxUI::UISizeMode::Fill;
        NoxUI::UIProgressBar* barRaw = bar.get();
        NoxUI::AppendSync(*barRaw, [job, barRaw]()
        {
            if (PackageJob* current = job())
            {
                const PackageProgress progress = current->GetProgress();
                barRaw->SetFraction(progress.BytesTotal > 0 ? static_cast<float>(static_cast<double>(progress.BytesDone) / static_cast<double>(progress.BytesTotal))
                                    : progress.FilesTotal > 0 ? static_cast<float>(progress.FilesDone) / static_cast<float>(progress.FilesTotal) : 0.0f);
            }
        });
        rows.ShowWhen(bar, [job]() { PackageJob* current = job(); return current && !current->IsDone(); });
        content->AddChild(bar);
        Ref<NoxUI::UIElement> step = rows.Text([job]()
        {
            PackageJob* current = job();
            if (!current)
                return std::string();
            const PackageProgress progress = current->GetProgress();
            std::string text = current->IsCancelling() ? "Cancelling" : progress.Step;
            if (progress.Step == "Copying files")
                text += std::format(": {} of {} files, {} of {}", FormatCount(progress.FilesDone), FormatCount(progress.FilesTotal),
                                    FormatBytes(progress.BytesDone), FormatBytes(progress.BytesTotal));
            return text + std::format("   ({:.0f} s)", progress.Seconds);
        });
        rows.ShowWhen(step, [job]() { PackageJob* current = job(); return current && !current->IsDone(); });

        // The result once it is done: one line saying how it ended, the executable with Show in Folder, the size, the warnings. (Their
        // text is asked for every frame, also while hidden: `done()` is null until there is a finished job.)
        auto done = [job]() -> const PackageReport* { PackageJob* current = job(); return current && current->IsDone() ? &current->GetReport() : nullptr; };
        auto finished = [done](auto test) { return [done, test]() { const PackageReport* report = done(); return report && test(*report); }; };
        Ref<NoxUI::UIElement> succeeded = rows.Text([done]()
        {
            const PackageReport* report = done();
            return !report ? std::string()
                           : std::format("Packaged in {:.1f} s{}", report->Seconds, report->Warnings.empty() ? "" : std::format(" with {} warnings", report->Warnings.size()));
        }, { 0.42f, 0.82f, 0.50f, 1.0f });
        rows.ShowWhen(succeeded, finished([](const PackageReport& report) { return report.Success; }));
        Ref<NoxUI::UIElement> failed = rows.Text([done]() { const PackageReport* report = done(); return report ? "Failed: " + report->Error : std::string(); },
                                                 { 0.95f, 0.45f, 0.42f, 1.0f });
        rows.ShowWhen(failed, finished([](const PackageReport& report) { return !report.Success && !report.Cancelled; }));
        Ref<NoxUI::UIElement> cancelled = rows.Text([done]() { const PackageReport* report = done(); return report ? report->Error : std::string(); },
                                                    { 0.95f, 0.75f, 0.35f, 1.0f });
        rows.ShowWhen(cancelled, finished([](const PackageReport& report) { return report.Cancelled; }));

        Ref<NoxUI::UILabel> executablePath = NoxUI::Label("", 13.0f);
        executablePath->WordWrap = true;
        executablePath->WidthMode = NoxUI::UISizeMode::Fill;
        NoxUI::UILabel* executablePathRaw = executablePath.get();
        NoxUI::AppendSync(*executablePathRaw, [done, executablePathRaw]()
        {
            if (const PackageReport* report = done(); report && executablePathRaw->Text != report->Executable.generic_string())
                executablePathRaw->Text = report->Executable.generic_string();
        });
        Ref<NoxUI::UIElement> executable = rows.Row("Executable", executablePath, "Start this file to run the game.");
        rows.ShowWhen(executable, finished([](const PackageReport& report) { return report.Success; }));
        Ref<NoxUI::UIElement> size = rows.Text([done]()
        {
            const PackageReport* report = done();
            if (!report)
                return std::string();
            return std::format("{} assets, {} files, {}", FormatCount(report->Assets), FormatCount(report->Files), FormatBytes(report->Bytes)) +
                   (report->Cooked > 0 ? std::format(" ({} cooked now)", report->Cooked) : std::string());
        });
        rows.ShowWhen(size, finished([](const PackageReport& report) { return report.Success; }));
        Ref<NoxUI::UIElement> show = rows.Button("Show in Folder", [this, done]()
        {
            if (const PackageReport* report = done())
                ShowFolder(report->Executable.empty() ? std::filesystem::path(m_PackageOutputText) : report->Executable.parent_path());
        }, "Opens the output folder in the file manager.");
        rows.ShowWhen(show, finished([](const PackageReport& report) { return report.Success || report.Cancelled; }));
        Ref<NoxUI::UIElement> warnings = rows.Text([done]()
        {
            const PackageReport* report = done();
            if (!report)
                return std::string();
            std::string text = std::format("Warnings ({}):", report->Warnings.size());
            for (const std::string& warning : report->Warnings)
                text += "\n- " + warning;
            return text;
        }, { 0.95f, 0.75f, 0.35f, 1.0f });
        rows.ShowWhen(warnings, finished([](const PackageReport& report) { return !report.Warnings.empty(); }));

        NoxUI::UIModal::ShowCustom(*context, server ? "Package Server" : "Package Game", content,
                                   { { "Project Settings", [this, uiLayer]()
                                       {
                                           if (!m_ProjectSettings.GetRoot())
                                               m_ProjectSettings.BuildUI(&uiLayer->GetContext());
                                           OpenToolWindow("Project Settings", m_ProjectSettings.GetRoot(), { 1400.0f, 900.0f }, { 1100.0f, 700.0f });
                                       } },
                                     { "Close", {} } },
                                   640.0f);
    }

    void EditorLayer::ShowSaveTemplateDialog()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer || !Project::GetActive())
            return;
        if (m_SceneState != SceneState::Edit)
        {
            Notify(NoxUI::UINotificationSeverity::Warning, "Save Project as Template", "Stop Play first.");
            return;
        }
        NoxUI::UIContext* context = &uiLayer->GetContext();
        // (Kept by the closures for as long as the dialog is open.)
        auto name = std::make_shared<std::string>(Project::GetActive()->GetConfig().Name);
        auto description = std::make_shared<std::string>();

        auto content = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        content->WidthMode = NoxUI::UISizeMode::Fill;
        NoxUI::UIPropertyRows rows(content, context);
        rows.Note("Copies this project -- Assets, scenes, the C# scripts folder, Config and the .nproj -- into your templates folder ("
                  + ProjectLibrary::UserTemplatesDirectory().generic_string() + "). Intermediate, Binaries, Saved, Build, .nox, .git, bin and obj "
                  "are left out. A project made from it gets its own name: the .nproj, the scripts project, the C# namespace and the "
                  "scripts named in scenes and prefabs are renamed. Its picture is <Project>.png next to the .nproj, else Saved/Thumbnail.png (the project's thumbnail). Saving under a "
                  "name that exists replaces that template.");
        rows.String("Template Name", name.get(), "a folder name, e.g. Factory Base");
        rows.String("Description", description.get(), "one line shown under the name");

        auto result = NoxUI::Label("", 13.5f);
        Ref<NoxUI::UILabel> resultRef = result;
        resultRef->WordWrap = true;
        resultRef->WidthMode = NoxUI::UISizeMode::Fill;
        Ref<NoxUI::UIButton> save(new NoxUI::UIButton("Save Template", [this, resultRef, name, description]()
        {
            SaveScene(); // the scene as edited is what the template holds
            Project::SaveActive();
            std::string error;
            const std::filesystem::path folder =
                ProjectLibrary::SaveProjectAsTemplate(Project::GetActive()->GetProjectFile(), *name, *description, error);
            if (folder.empty())
            {
                resultRef->Text = "Failed: " + error;
                Notify(NoxUI::UINotificationSeverity::Error, "Save Project as Template failed", error);
                return;
            }
            resultRef->Text = "Saved to " + folder.generic_string() + ". File > Project Manager > New Project lists it.";
            Notify(NoxUI::UINotificationSeverity::Success, "Template saved", folder.generic_string());
        }));
        save->StyleVariant = "primary";
        save->HAlign = NoxUI::UIAlignment::Start;
        save->Tooltip = "Saves the scene and the project, then copies the project into your templates.";
        content->AddChild(save);
        content->AddChild(resultRef);
        NoxUI::UIModal::ShowCustom(*context, "Save Project as Template", content, { { "Close", {} } }, 640.0f);
    }

    void EditorLayer::ShowStreamingTestWorldDialog()
    {
        UILayer* uiLayer = Application::Get().GetUILayer();
        if (!uiLayer || m_TestWorldGeneration || m_SceneState != SceneState::Edit)
            return;
        NoxUI::UIContext* context = &uiLayer->GetContext();
        auto content = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 6.0f);
        content->WidthMode = NoxUI::UISizeMode::Fill;
        NoxUI::UIPropertyRows rows(content, context);
        StreamingTestWorldGenerator::Settings* s = &m_TestWorldSettings;
        rows.Note("A world of N x N cells, each with its own terrain mesh and texture (nothing shared), so its data is larger than RAM and VRAM. "
                  "It is written into the project as cooked assets and opened.");
        rows.Drag("Size on Disk (GB)", [s]() { return s->TargetGigabytes; }, [s](float v) { s->TargetGigabytes = v; }, 0.25f, 0.25f, 200.0f, "{:.2f}",
                  "N is chosen for it from the first tile's size. Larger than RAM plus VRAM shows that only what is near the camera is in memory. "
                  "Start small (2 GB) to try it.");
        rows.Drag("Cell Size (m)", [s]() { return s->CellSizeMeters; }, [s](float v) { s->CellSizeMeters = v; }, 1.0f, 8.0f, 1024.0f, "{:.0f}");
        rows.Drag("Loading Range (m)", [s]() { return s->LoadingRangeMeters; }, [s](float v) { s->LoadingRangeMeters = v; }, 1.0f, 16.0f, 8192.0f, "{:.0f}");
        rows.Int("Tile Quads", [s]() { return static_cast<int>(s->TileQuads); }, [s](int v) { s->TileQuads = static_cast<uint32_t>(v); }, 8, 512,
                 "Per side: 128 is 33k triangles a tile.");
        rows.Int("Props per Cell", [s]() { return static_cast<int>(s->PropsPerCell); }, [s](int v) { s->PropsPerCell = static_cast<uint32_t>(v); }, 0, 5000,
                 "Rocks, pines and stumps: an entity each (sharing three meshes), so that cells are as dense as an open world's. 0: only the ground.");
        rows.Drag("World Offset (km)", [s]() { return s->WorldOffsetKm; }, [s](float v) { s->WorldOffsetKm = v; }, 10.0f, 0.0f, 100000.0f, "{:.0f}",
                  "Large world coordinates test: the whole world this far out along X and Z. 1000 km is far past where float positions jitter: "
                  "anything that drifts, shakes or snaps out there and not at 0 is a precision bug.");
        rows.Choice("Texture Size", { "256", "512", "1024", "2048", "4096" },
                    [s]() { int index = 0; while (index < 4 && (256u << index) < s->TextureSize) ++index; return index; },
                    [s](int index) { s->TextureSize = 256u << index; });
        rows.String("Folder", &s->Folder, "a folder under Assets");
        rows.String("Camera Script", &s->CameraScript, "e.g. Facerun.StreamingWorldTest",
                    {}, "A script class put on the camera, e.g. Facerun.StreamingWorldTest (the fly-through test) or Facerun.FlyCamera; empty: none.");
        auto error = NoxUI::Label("", 13.0f);
        Ref<NoxUI::UILabel> errorRef = error;
        Ref<NoxUI::UIButton> generate(new NoxUI::UIButton("Generate", [this, errorRef]()
        {
            if (m_TestWorldSettings.Folder.empty())
            {
                errorRef->Text = "Give it a folder.";
                return;
            }
            m_TestWorldGeneration = CreateScope<StreamingTestWorldGenerator>(m_TestWorldSettings);
            Notify(NoxUI::UINotificationSeverity::Info, "Generating the streaming test world", "Its progress is in the status bar; Create > Cancel Streaming Test World stops it.");
            if (UILayer* ui = Application::Get().GetUILayer())
                ui->GetContext().ClearOverlay();
        }));
        generate->StyleVariant = "primary";
        generate->HAlign = NoxUI::UIAlignment::Start;
        content->AddChild(generate);
        content->AddChild(errorRef);
        NoxUI::UIModal::ShowCustom(*context, "Streaming Test World", content, { { "Cancel", {} } }, 560.0f);
    }

    void EditorLayer::CancelStreamingTestWorld()
    {
        if (!m_TestWorldGeneration)
            return;
        m_TestWorldGeneration.reset(); // (what was written stays on disk, unregistered)
        NOX_CORE_WARN("Streaming test world: cancelled");
        Notify(NoxUI::UINotificationSeverity::Warning, "Streaming test world cancelled", "What was written stays on disk, not registered as assets.");
    }
}
