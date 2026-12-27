#include "GamePackager.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>
#include <map>
#include <cstdlib>
#include <fstream>
#include <regex>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

#include <SDL3/SDL_filesystem.h>
#include <stb_image.h>

#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Asset/TextureImporter.h"
#include "NoxCore/Asset/UIDocumentAsset.h"
#include "NoxCore/Audio/AudioMixer.h"
#include <NoxUI/Core/UIDocument.h>
#include "NoxCore/Core/Application.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Version.h"
#include "NoxCore/Core/VirtualFileSystem.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Project/ProjectSerializer.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Renderer/ShaderCook.h"
#include "NoxCore/Scripting/ScriptEngine.h"
#include "NoxCore/Voxel/VoxelWorldGen.h"
#include "Packaging/AudioCook.h"
#include "Packaging/ExecutableResources.h"

namespace Nox
{
    namespace
    {
        double Now()
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        struct CopyItem
        {
            std::filesystem::path Source;
            std::filesystem::path Destination;
            uint64_t Bytes = 0;
        };

        // Collects what the worker copies (the copy step then knows its total and shows its progress).
        struct Lister
        {
            std::vector<CopyItem>& Items;

            void File(const std::filesystem::path& source, const std::filesystem::path& destination)
            {
                Items.push_back({ source, destination, 0 });
            }

            template <typename Skip>
            void Tree(const std::filesystem::path& source, const std::filesystem::path& destination, Skip&& skip)
            {
                std::error_code error;
                for (auto it = std::filesystem::recursive_directory_iterator(source, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
                {
                    const std::filesystem::path relative = it->path().lexically_relative(source);
                    if (skip(relative, it->is_directory(error)))
                    {
                        if (it->is_directory(error))
                            it.disable_recursion_pending();
                        continue;
                    }
                    if (it->is_regular_file(error))
                        File(it->path(), destination / relative);
                }
            }
        };

        bool CopyOne(const std::filesystem::path& source, const std::filesystem::path& destination, PackageReport& report)
        {
            std::error_code error;
            std::filesystem::create_directories(destination.parent_path(), error);
            std::filesystem::copy_file(source, destination, std::filesystem::copy_options::overwrite_existing, error);
            if (error)
            {
                report.Warnings.push_back("Could not copy " + source.generic_string() + ": " + error.message());
                return false;
            }
            ++report.Files;
            report.Bytes += std::filesystem::file_size(destination, error);
            return true;
        }

        std::string Lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

#ifdef __APPLE__
        // Parses a portable precompiled shader filename inside shader_cache/<stem>/:
        //   <stem>.<stage>.<entry>.<uint64_hash>.spv        (Vulkan SPIR-V)
        //   <stem>.<stage>.<entry>.<uint64_hash>.dxil.bin   (D3D12 DXIL)
        //   <stem>.<stage>.<entry>.<uint64_hash>.nrmtl      (Metal metallib)
        // Returns false for GPU-specific driver caches (.bin) and temporary files so they are never shipped.
        bool ParsePortableShaderCacheFile(const std::string& filename, uint64_t& outHash)
        {
            const std::string lower = Lower(filename);
            size_t suffixLen = 0;
            if (lower.ends_with(".dxil.bin"))
                suffixLen = 9;
            else if (lower.ends_with(".spv"))
                suffixLen = 4;
            else if (lower.ends_with(".nrmtl"))
                suffixLen = 6;
            else
                return false;

            const size_t baseLen = filename.size() - suffixLen;
            const size_t lastDot = filename.rfind('.', baseLen - 1);
            if (lastDot == std::string::npos || lastDot + 1 >= baseLen)
                return false;

            const char* begin = filename.data() + lastDot + 1;
            const char* end = filename.data() + baseLen;
            uint64_t parsed = 0;
            const auto [ptr, ec] = std::from_chars(begin, end, parsed);
            if (ec != std::errc{} || ptr != end)
                return false;
            outHash = parsed;
            return true;
        }
#endif

        bool IsWithin(const std::filesystem::path& path, const std::filesystem::path& directory)
        {
            std::error_code error;
            const std::filesystem::path relative = std::filesystem::weakly_canonical(path, error).lexically_relative(std::filesystem::weakly_canonical(directory, error));
            return !relative.empty() && *relative.begin() != "..";
        }

        // In a package's folder while it is being written (one that was cancelled keeps it).
        constexpr const char* kUnfinishedMark = "PackageUnfinished.txt";
        constexpr const char* kReleaseList = "Before you release.txt"; // beside the game, for its maker

        // Whether `folder` was written by the packager: only then is it emptied for the next package.
        bool IsPackage(const std::filesystem::path& folder)
        {
            std::error_code error;
            if (std::filesystem::exists(folder / kUnfinishedMark, error))
                return true;
            for (const auto& entry : std::filesystem::directory_iterator(folder / "Game", error))
                if (entry.path().extension() == ".nproj")
                    return true;
            return false;
        }

        std::vector<std::string> GltfUris(const std::filesystem::path& gltf)
        {
            std::vector<std::string> uris;
            std::ifstream stream(gltf);
            const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
            static const std::regex uriPattern("\"uri\"\\s*:\\s*\"([^\"]+)\"");
            for (auto it = std::sregex_iterator(text.begin(), text.end(), uriPattern); it != std::sregex_iterator(); ++it)
            {
                const std::string uri = (*it)[1].str();
                if (uri.rfind("data:", 0) != 0)
                    uris.push_back(uri);
            }
            return uris;
        }

        // Project Settings > Description in the copied executable (Windows: its icon and Details tab) and the icon PNG next to the game
        // (NoxRuntime sets it as the window's icon on every platform).
        void WriteExecutableDetails(const ProjectConfig& config, const std::filesystem::path& projectDirectory, const std::filesystem::path& executable,
                                    const std::filesystem::path& gameFolder, bool server, PackageReport& report)
        {
            std::array<uint16_t, 4> numbers{};
            if (!ParseVersionNumbers(config.Version, numbers))
                report.Warnings.push_back("The project's Version \"" + config.Version + "\" is not major.minor[.patch[.build]] numbers (Project Settings > "
                                          "Description): the executable's version numbers are 0.0.0.0");
            Packaging::VersionInfoStrings strings;
            strings.CompanyName = config.Company;
            strings.FileDescription = config.GetDisplayName();
            strings.FileVersion = config.Version;
            strings.InternalName = config.Name;
            strings.LegalCopyright = config.Copyright;
            strings.OriginalFilename = executable.filename().string();
            strings.ProductName = config.GetDisplayName();
            strings.ProductVersion = config.Version;
            const std::vector<uint8_t> versionInfo = Packaging::BuildVersionInfo(strings, numbers);

            Packaging::IconResources icon;
            if (!config.Icon.empty())
            {
                const std::filesystem::path source = projectDirectory / config.Icon;
                int width = 0, height = 0, channels = 0;
                if (config.Icon.is_absolute() || config.Icon.lexically_normal().string().starts_with(".."))
                    report.Warnings.push_back("The project's Icon (" + config.Icon.generic_string() + ") is outside the project folder: pick it again in Project "
                                              "Settings > Description (it is copied into the project)");
                else if (stbi_uc* pixels = stbi_load(source.string().c_str(), &width, &height, &channels, 4))
                {
                    if (width < 256 || height < 256)
                        report.Warnings.push_back("The project's Icon is " + std::to_string(width) + " x " + std::to_string(height) +
                                                  " pixels: the large sizes (up to 256 x 256) look blurry -- use a square PNG of 256 x 256 or more");
                    icon = Packaging::BuildIconResources(pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
                    stbi_image_free(pixels);
                    if (!server)
                        CopyOne(source, gameFolder / config.Icon, report); // (the window's icon)
                }
                else
                    report.Warnings.push_back("The project's Icon " + source.generic_string() + " could not be read (" + stbi_failure_reason() +
                                              "): the game has the default icon");
            }
#ifdef _WIN32
            std::string error;
            if (!Packaging::WriteExecutableResources(executable, icon.Images.empty() ? nullptr : &icon, &versionInfo, error))
                report.Warnings.push_back("The executable's icon and details could not be written (" + error + ")");
#else
            (void)versionInfo;
#endif
        }
    }

    struct PackageJob::Plan
    {
        ProjectConfig Config;
        std::filesystem::path ProjectDirectory;
        std::filesystem::path AssetDirectory;
        std::filesystem::path BinaryDirectory;
        std::filesystem::path EngineFolder;
        std::filesystem::path Top;    // the folder the user chose ...
        std::filesystem::path Output; // ... and the one in it with the game's files (Windows: Data, beside the program that starts it)
        std::filesystem::path Launcher;
        std::filesystem::path Runtime;
        std::string BaseName;
        std::string ExecutableName;
        std::string AssemblyName;
        std::vector<std::filesystem::path> AssemblyFiles; // the project's script assembly (.dll, .deps.json, .runtimeconfig.json)
        std::vector<AssetMetadata> Assets;                 // copies: the worker never reads the asset manager
        std::vector<std::filesystem::path> CellFiles;
        std::string RegistryText;
        std::string ProjectText;
        bool CookShaders = false;
        ShaderCookRequest Shaders;
        std::filesystem::path GeneratedShaders; // this package's generated shader sources (CustomLitShaders::GeneratedFolderScope)
#ifdef __APPLE__
        // Metal's shader files are made by the device only: those the editor's renderer has compiled are shipped. Lowercased shader stem ->
        // the hashes of the current sources, which leave out old versions.
        std::unordered_map<std::string, std::unordered_set<uint64_t>> CurrentShaderHashes;
        std::function<void()> PathTracerShaders; // compiles what the shader cache lacks (Renderer::GetPathTracerPackagingBuild)
#endif
    };

    std::shared_ptr<PackageJob> PackageJob::Start(const PackageSettings& settings)
    {
        std::shared_ptr<PackageJob> job(new PackageJob());
        job->m_Settings = settings;
        job->m_StartTime = Now();
        PackageReport& report = job->m_Report;
        auto refuse = [&](std::string error)
        {
            report.Error = std::move(error);
            job->m_Done.store(true, std::memory_order_release);
            NOX_CORE_ERROR("Package Game: {}", report.Error);
            return job;
        };

        Ref<Project> project = Project::GetActive();
        if (!project)
            return refuse("No project is open.");
        auto plan = std::make_unique<Plan>();
        plan->Config = project->GetConfig();
        const ProjectConfig& config = plan->Config;
        auto assetManager = project->GetEditorAssetManager();
        plan->ProjectDirectory = project->GetProjectDirectory();
        plan->AssetDirectory = Project::GetActiveAssetDirectory();
        plan->BinaryDirectory = SDL_GetBasePath() ? std::filesystem::path(SDL_GetBasePath()) : std::filesystem::current_path();
        plan->EngineFolder = std::filesystem::current_path();
        plan->Top = plan->Output = settings.OutputDirectory;
        plan->BaseName = settings.Server ? config.Name + "Server" : config.Name;
        const bool shipping = !settings.Server && !settings.Development;
#ifdef _WIN32
        plan->Runtime = plan->BinaryDirectory / (shipping ? "NoxRuntimeShipping.exe" : "NoxRuntime.exe");
        plan->ExecutableName = plan->BaseName + ".exe";
        if (!settings.Server) // (a server is started in a console, which its own program needs)
        {
            plan->Launcher = plan->BinaryDirectory / "NoxGameLauncher.exe";
            if (!plan->Output.empty())
                plan->Output /= "Data";
        }
#else
        plan->Runtime = plan->BinaryDirectory / (shipping ? "NoxRuntimeShipping" : "NoxRuntime");
        plan->ExecutableName = plan->BaseName;
#endif
        if (!settings.Server && Lower(config.Name).ends_with("server"))
            report.Warnings.push_back("The project's name ends with \"Server\": its game executable would start as a dedicated server "
                                      "(an executable named <Name>Server always does) -- rename the project");
        if (!std::filesystem::exists(plan->Runtime))
            return refuse(shipping ? "The released game's program is not built (" + plan->Runtime.generic_string() + "). Build the CMake target NoxRuntimeShipping "
                                     "(cmake --build build --config Release --target NoxRuntimeShipping), or package a Development build."
                                   : "NoxRuntime is not built next to the editor (" + plan->Runtime.generic_string() +
                                     "). Configure CMake with -DNOX_BUILD_RUNTIME=ON and build it first.");
        if (!plan->Launcher.empty() && !std::filesystem::exists(plan->Launcher))
            return refuse("The game's starter program is not built next to the editor (" + plan->Launcher.generic_string() + "). Build the CMake target NoxRuntime.");
        if (shipping)
        {
            std::error_code timeError;
            const std::filesystem::path development = plan->BinaryDirectory / plan->Runtime.filename().replace_filename("NoxRuntime").replace_extension(plan->Runtime.extension());
            const auto shippingTime = std::filesystem::last_write_time(plan->Runtime, timeError);
            const auto developmentTime = std::filesystem::last_write_time(development, timeError);
            if (!timeError && shippingTime + std::chrono::minutes(1) < developmentTime)
                report.Warnings.push_back("The released game's program is older than NoxRuntime: build the CMake target NoxRuntimeShipping again to have the engine's "
                                          "latest changes in the game");
        }
        if (plan->Output.empty())
            return refuse("Choose an output folder.");
        if (IsWithin(plan->AssetDirectory, plan->Top) || IsWithin(plan->Top, plan->AssetDirectory))
            return refuse("The output folder cannot be inside the project's assets (or contain them).");
        if (config.StartScene == 0)
            return refuse("The project has no start scene (set one by saving a scene as the start scene).");

        std::error_code error;
        plan->AssemblyName = ScriptEngine::GetProjectAssemblyName();
        {
            std::filesystem::path core, game;
            if (ScriptEngine::FindAssemblies(core, game))
            {
                for (const char* extension : { ".dll", ".deps.json", ".runtimeconfig.json" })
                {
                    std::filesystem::path source = game;
                    source.replace_extension(extension);
                    if (std::filesystem::exists(source, error))
                        plan->AssemblyFiles.push_back(source);
                }
            }
            else
                report.Warnings.push_back("The project's script assembly was not found (build its scripts first): scripts will not run");
        }

        if (!settings.Server)
        {
            // A scene (or prefab) with a voxel world: the game needs the ray tracing shaders' voxel versions.
            const auto hasVoxelWorld = [&]()
            {
                for (const auto& [_, metadata] : assetManager->GetAssetRegistry())
                {
                    if (metadata.Type != AssetType::Scene && metadata.Type != AssetType::Prefab)
                        continue;
                    std::ifstream file(plan->AssetDirectory / metadata.FilePath, std::ios::binary);
                    for (std::string line; std::getline(file, line);)
                        if (line.find("VoxelWorldComponent") != std::string::npos)
                            return true;
                }
                return false;
            };
#ifdef __APPLE__
            if (Renderer* renderer = Application::Get().GetRenderer(); renderer)
            {
                const Renderer::CustomLitStatus& status = renderer->GetCustomLitStatus();
                if (status.ShaderCount > 0 && !status.Ready)
                    report.Warnings.push_back("The project's Material Shaders do not compile (" + status.Message +
                                              "): Custom Lit materials are lit as Default Lit in the game until they do and it is packaged again");
                if (status.Building)
                    report.Warnings.push_back("The project's Material Shaders / material graphs are still compiling: package again once the "
                                              "editor says Built, or the game may lack them");
                if (status.GraphCount > 0 && !status.GraphsReady)
                    report.Warnings.push_back("The project's material graphs are not built (" + (status.Building ? std::string("still building") : status.Message) +
                                              "): their materials show their own values in the game until they are and it is packaged again");
                for (const auto& [path, err] : status.GraphErrors)
                    report.Warnings.push_back("Material graph " + path + " does not compile (" + err + "): its materials show their own values");

                // Compute current source hashes for all active shaders (engine shaders, generated material-graph/custom-lit shaders,
                // and built-in NoxUI shaders) so packaging only ships portable bytecode matching the current sources.
                auto collectShaderHashes = [&](const std::filesystem::path& root)
                {
                    std::error_code scanEc;
                    if (!std::filesystem::exists(root, scanEc))
                        return;
                    for (auto it = std::filesystem::recursive_directory_iterator(root, scanEc);
                         !scanEc && it != std::filesystem::recursive_directory_iterator();
                         it.increment(scanEc))
                    {
                        if (!it->is_regular_file(scanEc) || Lower(it->path().extension().string()) != ".slang")
                            continue;
                        const uint64_t hash = renderer->ComputeShaderSourceHash(it->path());
                        if (hash != 0)
                            plan->CurrentShaderHashes[Lower(it->path().stem().string())].insert(hash);
                    }
                };
                plan->PathTracerShaders = renderer->GetPathTracerPackagingBuild(hasVoxelWorld());
                collectShaderHashes(plan->EngineFolder / "assets" / "shaders");
                collectShaderHashes(plan->BinaryDirectory / "shaders");
                collectShaderHashes(plan->BinaryDirectory / "shader_cache_noxui");
#else
            // Everything the game may draw with, compiled from the sources (ShaderCook.h): what this computer's editor has drawn so far, or can
            // draw with its graphics card, has no part in it. The project's own shaders are written for this package alone.
            plan->CookShaders = true;
            plan->GeneratedShaders = plan->ProjectDirectory / "Intermediate" / "PackageShaders" / "Generated";
            const CustomLitShaders::GeneratedFolderScope generated(plan->GeneratedShaders);
            bool shadersComplete = true, graphsComplete = true;
            const std::vector<CustomLitSource> materialShaders = CustomLitShaders::GatherProjectSources(shadersComplete);
            const std::vector<ProjectMaterialGraph> graphs = GatherProjectMaterialGraphs(graphsComplete);
            if (!shadersComplete || !graphsComplete)
                report.Warnings.push_back("A Material Shader or material graph of the project could not be read: its materials show their own values in the game");
            const ProjectShaderSet set = BuildProjectShaderSet(materialShaders, graphs);
            for (const auto& [path, problem] : set.GraphErrors)
                report.Warnings.push_back("Material graph " + path + " does not compile (" + problem + "): its materials show their own values");
            plan->Shaders.CacheFolder = plan->BinaryDirectory / "shader_cache";
            plan->Shaders.D3D12 = config.Packaging.DirectX12;
            plan->Shaders.VoxelWorlds = hasVoxelWorld();
            if (!WriteProjectShaders(set, plan->Shaders))
                return refuse("The project's generated shaders could not be written to " + plan->GeneratedShaders.generic_string());
#endif
        }

        // The assets the game needs (the asset manager belongs to the main thread).
        std::vector<AssetHandle> roots{ config.StartScene };
        // The mixer the game loads (AudioMixer::LoadProjectMixer). A file on disk the registry does not list yet (a project opened by
        // an older editor, which made the file without registering it) is registered here, as EditorLayer::OpenProject does now.
        const std::filesystem::path mixerPath = AudioMixer::ProjectMixerPath(config.AudioMixer);
        AssetHandle mixer = assetManager->FindHandleByPath(mixerPath, AssetType::AudioMixer);
        std::error_code mixerError;
        if (!mixer && std::filesystem::exists(Project::GetActiveAssetDirectory() / mixerPath, mixerError))
            mixer = assetManager->RegisterExistingFile(mixerPath, AssetType::AudioMixer);
        if (mixer)
            roots.push_back(mixer);
        else
            report.Warnings.push_back("The project has no audio mixer file (" + mixerPath.generic_string() + "): the game uses the default buses");
        // The default input mapping contexts (Project Settings > Input) and, through them, their actions.
        for (const ProjectInputContext& input : config.InputContexts)
            if (input.Context && assetManager->IsAssetHandleValid(input.Context))
                roots.push_back(input.Context);
        if (settings.AllScenes)
        {
            for (const auto& [handle, metadata] : assetManager->GetAssetRegistry())
            {
                if (metadata.Type == AssetType::Scene)
                    roots.push_back(handle);
            }
        }
        const std::filesystem::path& assetDirectory = plan->AssetDirectory;
        std::vector<std::filesystem::path> scripts;
        // The C# sources name assets too: the scripts folder (Scripts/ beside Assets since 2026-12-18, Assets/Scripts before) and any
        // .cs among the assets. GS0: editor-only scripts (<scripts>/Editor/) are left out of packaged dependency scans.
        const std::filesystem::path scriptsDirectory = Project::GetActiveScriptsDirectory().lexically_normal();
        std::vector<std::filesystem::path> scanned = { assetDirectory };
        if (!scriptsDirectory.empty())
        {
            const std::filesystem::path inside = scriptsDirectory.lexically_relative(assetDirectory.lexically_normal());
            if (inside.empty() || *inside.begin() == "..")
                scanned.push_back(scriptsDirectory);
        }
        for (const std::filesystem::path& root : scanned)
        {
            for (auto it = std::filesystem::recursive_directory_iterator(root, error); !error && it != std::filesystem::recursive_directory_iterator();
                 it.increment(error))
            {
                if (it->is_directory(error))
                {
                    const std::string folder = Lower(it->path().filename().string());
                    const std::string parent = Lower(it->path().parent_path().filename().string());
                    if (folder == "editor" && (parent == "scripts" || it->path().parent_path().lexically_normal() == scriptsDirectory))
                    {
                        it.disable_recursion_pending();
                        continue;
                    }
                    if (folder == "bin" || folder == "obj")
                    {
                        it.disable_recursion_pending();
                        continue;
                    }
                }
                if (it->is_regular_file(error) && it->path().extension() == ".cs")
                    scripts.push_back(it->path());
            }
            error.clear();
        }
        std::unordered_set<AssetHandle> unnamed; // (AssetManager: taken to be safe)
        std::unordered_set<AssetHandle> assets = assetManager->CollectDependencies(roots, scripts, &unnamed);
        for (size_t found = 0;;)
        {
            plan->CellFiles.clear();
            for (AssetHandle handle : assets)
            {
                const AssetMetadata& metadata = assetManager->GetMetadata(handle);
                if (metadata.Type != AssetType::Scene)
                    continue;
                std::filesystem::path cellDirectory;
                try
                {
                    const YAML::Node scene = YAML::LoadFile((assetDirectory / metadata.FilePath).string());
                    if (const YAML::Node world = scene["WorldPartition"]; world && world["CellDirectory"])
                        cellDirectory = world["CellDirectory"].as<std::string>();
                }
                catch (const YAML::Exception&)
                {
                    continue;
                }
                if (cellDirectory.empty())
                    continue;
                for (const auto& entry : std::filesystem::directory_iterator(assetDirectory / cellDirectory, error))
                {
                    if (entry.is_regular_file(error) && entry.path().extension() == ".noxcell")
                        plan->CellFiles.push_back(entry.path());
                }
            }
            if (plan->CellFiles.size() == found)
                break;
            found = plan->CellFiles.size();
            std::vector<std::filesystem::path> tokenFiles = scripts;
            tokenFiles.insert(tokenFiles.end(), plan->CellFiles.begin(), plan->CellFiles.end());
            assets = assetManager->CollectDependencies(roots, tokenFiles, &unnamed);
        }
        if (settings.Server)
        {
            std::erase_if(assets, [&](AssetHandle handle)
            {
                const AssetType type = assetManager->GetMetadata(handle).Type;
                return type == AssetType::Texture2D || type == AssetType::Font || type == AssetType::AudioClip ||
                       type == AssetType::AcousticData || type == AssetType::UIDocument;
            });
        }
        report.Assets = assets.size();
        plan->Assets.reserve(assets.size());
        for (AssetHandle handle : assets)
            plan->Assets.push_back(assetManager->GetMetadata(handle));
        for (AssetHandle handle : assets)
        {
            const AssetMetadata& metadata = assetManager->GetMetadata(handle);
            if (!unnamed.contains(handle) && std::find(settings.NotImported.begin(), settings.NotImported.end(), metadata.FilePath) != settings.NotImported.end())
                return refuse("The game uses " + metadata.FilePath.generic_string() + ", which could not be imported from " + metadata.SourceFilePath.generic_string() + " (the log says why).");
        }
        plan->RegistryText = assetManager->AssetRegistryText(assets);
        plan->ProjectText = ProjectSerializer(project).SerializeToString();

        job->m_Plan = std::move(plan);
        job->SetStep("Starting");
        NOX_CORE_INFO("Package Game: {} assets found in {:.0f} ms; copying, cooking and packing on a worker thread (the editor keeps running)",
                      report.Assets, (Now() - job->m_StartTime) * 1000.0);
        PackageJob* raw = job.get(); // (the worker ends before the job: ~PackageJob waits for it)
        job->m_Worker = std::thread([raw]() { raw->Run(); });
        return job;
    }

    PackageJob::~PackageJob()
    {
        if (m_Worker.joinable())
        {
            if (!IsDone())
                NOX_CORE_WARN("Package Game: cancelled (the editor or the project closed while it ran); the output folder holds a partial package");
            Cancel();
            m_Worker.join();
        }
    }

    void PackageJob::Wait()
    {
        if (m_Worker.joinable())
            m_Worker.join();
    }

    void PackageJob::SetStep(std::string step)
    {
        std::lock_guard lock(m_StepMutex);
        m_Step = std::move(step);
    }

    PackageProgress PackageJob::GetProgress() const
    {
        PackageProgress progress;
        {
            std::lock_guard lock(m_StepMutex);
            progress.Step = m_Step;
        }
        progress.BytesDone = m_BytesDone.load(std::memory_order_relaxed);
        progress.BytesTotal = m_BytesTotal.load(std::memory_order_relaxed);
        progress.FilesDone = m_FilesDone.load(std::memory_order_relaxed);
        progress.FilesTotal = m_FilesTotal.load(std::memory_order_relaxed);
        progress.Seconds = IsDone() ? m_Report.Seconds : Now() - m_StartTime;
        return progress;
    }

    void PackageJob::Run()
    {
        const Plan& plan = *m_Plan;
        const PackageSettings& settings = m_Settings;
        const ProjectConfig& config = plan.Config;
        PackageReport& report = m_Report;
        const std::filesystem::path& output = plan.Output;
        const ProjectPackagingSettings& offers = config.Packaging;
        const std::filesystem::path& assetDirectory = plan.AssetDirectory;
        const std::filesystem::path& binaryDirectory = plan.BinaryDirectory;
        const std::filesystem::path engineAssets = plan.EngineFolder / "assets";
        const std::filesystem::path gameAssets = output / "Game" / config.AssetDirectory;
        std::error_code error;
        auto stopped = [&]()
        {
            if (!Cancelled())
                return false;
            report.Cancelled = true;
            report.Error = "Cancelled: the output folder holds a partial package (package again to finish it).";
            return true;
        };

        try
        {
            SetStep("Preparing the output folder");
            // An earlier package's files go first: a library the game no longer offers must not stay behind. Only a folder that is one.
            if (output != plan.Top && std::filesystem::exists(output, error))
            {
                if (!IsPackage(output) && !std::filesystem::is_empty(output, error))
                    throw std::runtime_error("the folder " + output.generic_string() + " is not from an earlier package (no project file in its Game folder): choose another "
                                             "output folder, or move it away");
                std::filesystem::remove_all(output, error);
            }
            if (output != plan.Top && std::filesystem::exists(plan.Top / "Game", error))
                report.Warnings.push_back("The output folder also holds a package of an older kind (its Game folder and libraries lie beside the Data folder now used): "
                                          "delete everything in it but " + plan.ExecutableName + " and Data before giving it to players");
            std::filesystem::create_directories(output, error);
            std::ofstream(output / kUnfinishedMark) << "Written by NoxEditor while it packages; a finished package has no such file.\n";
            std::filesystem::remove_all(output / "Game", error);
            std::filesystem::remove_all(output / "shader_cache", error);
            std::filesystem::remove(output / "Shaders.npak", error);

            // 1. Textures not cooked yet (the game reads only cooked textures).
            std::vector<const AssetMetadata*> toCook;
            for (const AssetMetadata& metadata : plan.Assets)
            {
                if (metadata.Type != AssetType::Texture2D)
                    continue;
                std::filesystem::path cooked = metadata.FilePath;
                if (cooked.extension() != ".ntex")
                    cooked.replace_extension(".ntex");
                if (!std::filesystem::exists(assetDirectory / cooked, error))
                    toCook.push_back(&metadata);
            }
            m_FilesTotal.store(toCook.size());
            for (size_t i = 0; i < toCook.size() && !stopped(); ++i)
            {
                SetStep(std::format("Cooking textures ({} of {})", i + 1, toCook.size()));
                if (TextureImporter::CookTexture(assetDirectory, *toCook[i]))
                    ++report.Cooked;
                m_FilesDone.store(i + 1);
            }
            if (stopped())
                return Finish();

            // 2. Everything to copy.
            SetStep("Listing files");
            std::vector<CopyItem> items;
            Lister list{ items };
            list.Tree(binaryDirectory, output, [&](const std::filesystem::path& relative, bool directory)
            {
                if (directory && relative.parent_path() == "Scripts" && relative.filename() != "Core" && relative.filename() != plan.AssemblyName)
                    return true;
                if (directory)
                {
                    if (IsWithin(binaryDirectory / relative, output))
                        return true;
                    if (relative.parent_path().empty())
                    {
                        const std::string dirName = Lower(relative.filename().string());
                        if (dirName == "assets" || dirName == "shader_cache" || dirName == "shaders" || dirName == "vcruntime")
                            return true;
                        if ((settings.PrecompiledShadersOnly || settings.Server) && dirName.rfind("slang-standard-module", 0) == 0)
                            return true;
                        if (dirName == "agilitysdk" && (settings.Server || !offers.DirectX12))
                            return true;
                        if (settings.Server && dirName == "shader_cache_noxui")
                            return true;
                    }
                    return false;
                }
                const std::string name = Lower(relative.filename().string());
                const std::string extension = Lower(relative.extension().string());
                // Windows delay-loads slang.dll (and dxcompiler/dxil are loaded dynamically); macOS hard-links libslang*.dylib
                // and libmetalirconverter.dylib via dyld, so only skip Windows compiler DLLs here (slang-standard-module-* is
                // pure data and safely skipped on all platforms above).
                if ((settings.PrecompiledShadersOnly || settings.Server) &&
                    ((name.rfind("slang", 0) == 0 || name == "dxcompiler.dll" || name == "dxil.dll") &&
                     (extension == ".dll" || extension == ".so" || extension == ".dylib")))
                    return true;
                // Never ship debug layers, profiler hooks, test binaries, or editor-only volume-cooking DLLs (OpenVDB is delay-loaded in NoxRuntime).
                if (name == "d3d12sdklayers.dll" || name == "sl.nvperf.dll" ||
                    name.rfind("noxtoolstest", 0) == 0 || name.rfind("noxnettest", 0) == 0 ||
                    name == "vorbis.dll" || name == "vorbisenc.dll" || name == "ogg.dll" || // (the encoder of AudioCook)
                    name == "openvdb.dll" || name == "tbb12.dll" || name == "blosc.dll" || name == "lz4.dll" ||
                    (name.rfind("imath-", 0) == 0 && extension == ".dll"))
                    return true;
                // Optional DLSS / Streamline runtime binaries (delay-loaded via sl.interposer.dll).
                if (!offers.DLSS || settings.Server)
                {
                    if ((name.rfind("sl.", 0) == 0 && extension == ".dll") ||
                        name == "nvngx_dlss.dll" || name == "nvngx_dlssd.dll" || name == "nvlowlatencyvk.dll" ||
                        name == "streamline_3rd_party_licenses.md" || name == "nvngx_dlss.license.txt" ||
                        name == "reflex.license.txt" || name == "nis.license.txt")
                        return true;
                }
                else if (!offers.RayReconstruction || !config.RayTracing)
                {
                    if (name == "nvngx_dlssd.dll" || name == "sl.dlss_d.dll")
                        return true;
                }
                // Optional NRD denoiser binaries (delay-loaded via NRD.dll / NRI.dll).
                if ((!offers.RayTracingDenoiser || !config.RayTracing || settings.Server) && (name == "nrd.dll" || name == "nri.dll"))
                    return true;
                // Optional GameNetworkingSockets binaries (delay-loaded in NoxRuntime; always kept for dedicated servers).
                if (!offers.Networking && !settings.Server)
                {
                    if (name == "gamenetworkingsockets.dll" || name == "libprotobuf.dll" || name == "abseil_dll.dll" ||
                        (name.rfind("libcrypto-", 0) == 0 && extension == ".dll"))
                        return true;
                }
                // Steam Audio (delay-loaded; a server plays no sound).
                if ((!offers.SpatialAudio || settings.Server) && name == "phonon.dll")
                    return true;
                return name.rfind("noxeditor", 0) == 0 || name.rfind("noxgamelauncher", 0) == 0 || name.rfind("noxruntime", 0) == 0 || extension == ".pdb" || extension == ".ilk" ||
                       extension == ".exp" || extension == ".lib" || extension == ".log" || name == "imgui.ini";
            });
            const size_t binaryItems = items.size();
            const std::filesystem::path program = output / plan.ExecutableName;
            report.Executable = plan.Launcher.empty() ? program : plan.Top / plan.ExecutableName;
            list.File(plan.Runtime, program);
            if (!plan.Launcher.empty())
                list.File(plan.Launcher, report.Executable);
#ifdef _WIN32
            if (std::filesystem::exists(binaryDirectory / "VCRuntime", error))
                list.Tree(binaryDirectory / "VCRuntime", output, [](const std::filesystem::path&, bool) { return false; });
            else
                report.Warnings.push_back("Visual C++'s runtime libraries are not next to the editor (VCRuntime): players need the Visual C++ Redistributable installed");
#endif
            for (const std::filesystem::path& source : plan.AssemblyFiles)
                list.File(source, output / "Scripts" / plan.AssemblyName / source.filename());

            if (offers.SelfContainedDotNet)
            {
                std::vector<std::filesystem::path> roots;
                if (const char* dotnetRoot = std::getenv("DOTNET_ROOT"))
                    roots.emplace_back(dotnetRoot);
#ifdef _WIN32
                if (const char* programFiles = std::getenv("ProgramFiles"))
                    roots.push_back(std::filesystem::path(programFiles) / "dotnet");
#else
                roots.insert(roots.end(), { "/usr/share/dotnet", "/usr/lib/dotnet", "/usr/local/share/dotnet" });
#endif
                bool copied = false;
                for (const std::filesystem::path& root : roots)
                {
                    auto newest10 = [&](const std::filesystem::path& folder)
                    {
                        std::filesystem::path best;
                        for (const auto& entry : std::filesystem::directory_iterator(folder, error))
                        {
                            const std::string name = entry.path().filename().string();
                            if (entry.is_directory(error) && name.rfind("10.", 0) == 0 && (best.empty() || name > best.filename().string()))
                                best = entry.path();
                        }
                        return best;
                    };
                    const std::filesystem::path fxr = newest10(root / "host/fxr");
                    const std::filesystem::path framework = newest10(root / "shared/Microsoft.NETCore.App");
                    if (fxr.empty() || framework.empty())
                        continue;
                    auto all = [](const std::filesystem::path&, bool) { return false; };
                    list.Tree(fxr, output / "dotnet/host/fxr" / fxr.filename(), all);
                    list.Tree(framework, output / "dotnet/shared/Microsoft.NETCore.App" / framework.filename(), all);
                    for (const char* text : { "LICENSE.txt", "ThirdPartyNotices.txt" }) // (its licence asks for them in every copy)
                    {
                        if (std::filesystem::exists(root / text, error))
                            list.File(root / text, output / "dotnet" / text);
                        else
                            report.Warnings.push_back(".NET's " + std::string(text) + " was not found in " + root.generic_string() + ": the game must come with it, add it to the package's dotnet folder");
                    }
                    copied = true;
                    break;
                }
                if (!copied)
                    report.Warnings.push_back("Self-contained .NET: no .NET 10 runtime found (DOTNET_ROOT, Program Files/dotnet): the game needs one installed");
            }

            // The shaders' sources stay home, the game's own among them, unless the game compiles or its shaders are loose files.
            const bool shaderSources = !plan.CookShaders || !settings.PackFiles || !settings.PrecompiledShadersOnly;
            for (const char* folder : { "shaders", "fonts", "Icons/lucide" })
            {
                if (settings.Server)
                    break;
                if (std::string_view(folder) == "shaders" && !shaderSources)
                    continue;
                if (std::string_view(folder) == "Icons/lucide" && settings.PackFiles)
                    continue; // (in a pack of their own, below)
                if (std::filesystem::exists(engineAssets / folder))
                {
                    if (std::string_view(folder) == "fonts")
                    {
                        // Runtime UI uses Inter (EngineUIAssets.cpp) and OpenSans-Regular (Font::GetDefault); skip the 39 unused
                        // OpenSans weight/condensed variants to save ~5.5 MB.
                        list.Tree(engineAssets / folder, output / "assets" / folder, [](const std::filesystem::path& rel, bool dir)
                        {
                            if (dir)
                                return false;
                            const std::string relStr = Lower(rel.generic_string());
                            if (relStr.rfind("inter/", 0) == 0)
                                return false;
                            if (relStr == "opensans/static/opensans-regular.ttf" || relStr.ends_with("ofl.txt") || relStr.ends_with("license.txt"))
                                return false;
                            return true;
                        });
                    }
                    else
                    {
                        list.Tree(engineAssets / folder, output / "assets" / folder, [](const std::filesystem::path&, bool) { return false; });
                    }
                }
                else
                {
                    report.Warnings.push_back(std::string("The engine's assets/") + folder + " folder was not found in the engine folder " + plan.EngineFolder.generic_string() +
                                              " (see the \"Engine folder\" line at the top of the Output Log; --engine-folder=<path> picks one)");
                }
            }

            const std::filesystem::path shaderCacheRoot = binaryDirectory / "shader_cache";
            std::vector<std::filesystem::path> portableShaderFiles;
            if (plan.CookShaders)
            {
                SetStep("Compiling shaders");
                const CustomLitShaders::GeneratedFolderScope generated(plan.GeneratedShaders);
                ShaderCookRequest request = plan.Shaders;
                request.RayTracing = config.RayTracing;
                request.Cancel = &m_Cancel;
                request.Progress = [this](size_t done, size_t total)
                {
                    m_FilesTotal.store(total, std::memory_order_relaxed);
                    m_FilesDone.store(done, std::memory_order_relaxed);
                };
                const double began = Now();
                ShaderCookResult cooked = CookGameShaders(request);
                if (stopped())
                    return Finish();
                if (!cooked.Errors.empty())
                {
                    std::string text = std::format("{} of the engine's shaders do not compile, the game could not draw everything:", cooked.Errors.size());
                    for (const std::string& problem : cooked.Errors)
                        text += "\n" + problem;
                    throw std::runtime_error(text);
                }
                for (const std::string& problem : cooked.ProjectErrors)
                    report.Warnings.push_back("A shader of the project does not compile, its materials are lit as Default Lit or show their own values: " + problem);
                portableShaderFiles = std::move(cooked.Files);
                for (const std::filesystem::path& source : cooked.Generated)
                    if (shaderSources || source.extension() == ".txt") // (the list of which material has which slot)
                    list.File(source, output / "shaders" / "Generated" / source.lexically_relative(plan.GeneratedShaders));
                NOX_CORE_INFO("Package Game: {} shader files of {} sources, compiled or checked in {:.1f} s", portableShaderFiles.size(), cooked.Sources, Now() - began);
                if (!settings.PackFiles)
                    for (const std::filesystem::path& rel : portableShaderFiles)
                        list.File(shaderCacheRoot / rel, output / "shader_cache" / rel);
            }
#ifdef __APPLE__
            // The path tracer's shaders are compiled when path tracing is first used: here when that never happened in this editor.
            if (plan.PathTracerShaders)
            {
                SetStep("Compiling the ray tracing shaders");
                try
                {
                    plan.PathTracerShaders();
                }
                catch (const std::exception& e)
                {
                    report.Warnings.push_back(std::string("The path tracer's or the voxel worlds' ray tracing shaders do not compile (") + e.what() +
                                              "): in the game Path Tracing shows the normal image, or rays pass through voxel worlds");
                }
            }
            if (!settings.Server && std::filesystem::exists(binaryDirectory / "shaders", error))
                list.Tree(binaryDirectory / "shaders", output / "shaders", [](const std::filesystem::path&, bool) { return false; });
            if (!settings.Server && std::filesystem::exists(shaderCacheRoot, error))
            {
                for (auto it = std::filesystem::recursive_directory_iterator(shaderCacheRoot, error);
                     !error && it != std::filesystem::recursive_directory_iterator();
                     it.increment(error))
                {
                    if (!it->is_regular_file(error))
                        continue;
                    uint64_t fileHash = 0;
                    if (!ParsePortableShaderCacheFile(it->path().filename().string(), fileHash))
                        continue;
                    const std::filesystem::path rel = it->path().lexically_relative(shaderCacheRoot);
                    const std::string stemFolder = Lower(rel.begin()->string());
                    if (!plan.CurrentShaderHashes.empty())
                    {
                        const auto found = plan.CurrentShaderHashes.find(stemFolder);
                        if (found == plan.CurrentShaderHashes.end() || !found->second.contains(fileHash))
                            continue;
                    }
                    portableShaderFiles.push_back(rel);
                }
                std::sort(portableShaderFiles.begin(), portableShaderFiles.end());
                if (!settings.PackFiles)
                {
                    for (const std::filesystem::path& rel : portableShaderFiles)
                        list.File(shaderCacheRoot / rel, output / "shader_cache" / rel);
                }
            }
#endif

            if (!settings.Server)
            {
                const std::filesystem::path licence = plan.EngineFolder / "../NoxCore/vendors/RTXDI/LICENSE.txt";
                const std::filesystem::path installed = engineAssets / "shaders/ThirdParty/RTXDI/LICENSE.txt";
                if (std::filesystem::exists(licence, error) || std::filesystem::exists(installed, error))
                    list.File(std::filesystem::exists(licence, error) ? licence : installed, output / "RTXDI.license.txt");
                else
                    report.Warnings.push_back("RTXDI's licence (NoxCore/vendors/RTXDI/LICENSE.txt) was not found: a game with the engine's ray tracing shaders must come with it");
            }

            // RTXDI's headers (ReSTIR DI / GI / PT and their material graph variants include them). A shader's cache key hashes the files
            // it includes, so a game that cannot find them computes other keys than the editor and finds no binary -- the packaged game's
            // "No precompiled binary for 'assets/shaders/RTXDI/...'" on 2026-12-11. The editor reads them from the source tree; an
            // installed editor has them in assets/shaders/ThirdParty (listed above). The game finds them there (Renderer::createCompiler).
            if (!settings.Server && shaderSources && !std::filesystem::exists(engineAssets / "shaders/ThirdParty/RTXDI/Include"))
            {
                bool found = false;
                for (const char* candidate : { "../NoxCore/vendors/RTXDI/Include", "../../NoxCore/vendors/RTXDI/Include", "../../../NoxCore/vendors/RTXDI/Include" })
                {
                    const std::filesystem::path include = plan.EngineFolder / candidate;
                    if (!std::filesystem::exists(include / "Rtxdi"))
                        continue;
                    list.Tree(include, output / "assets/shaders/ThirdParty/RTXDI/Include", [](const std::filesystem::path&, bool) { return false; });
                    found = true;
                    break;
                }
                if (!found)
                    report.Warnings.push_back("RTXDI's shader headers (NoxCore/vendors/RTXDI/Include) were not found next to the engine folder " +
                                              plan.EngineFolder.generic_string() +
                                              ": the game cannot find the ReSTIR shaders' binaries and runs without ReSTIR (its fallbacks)");
            }

            auto listAsset = [&](const std::filesystem::path& relative)
            {
                const std::filesystem::path source = assetDirectory / relative;
                if (std::filesystem::exists(source, error))
                    list.File(source, gameAssets / relative);
            };
            auto listWithCompanions = [&](const std::filesystem::path& relative)
            {
                listAsset(relative);
                const std::filesystem::path folder = (assetDirectory / relative).parent_path();
                const std::string prefix = relative.filename().string() + ".";
                for (const auto& entry : std::filesystem::directory_iterator(folder, error))
                {
                    const std::string name = entry.path().filename().string();
                    if (entry.is_regular_file(error) && name.size() > prefix.size() && name.rfind(prefix, 0) == 0)
                        listAsset(relative.parent_path() / name);
                }
            };
            std::vector<const AssetMetadata*> uiDocuments;
            for (const AssetMetadata& metadata : plan.Assets)
            {
                switch (metadata.Type)
                {
                case AssetType::Texture2D:
                {
                    std::filesystem::path cooked = metadata.FilePath;
                    if (cooked.extension() != ".ntex")
                        cooked.replace_extension(".ntex");
                    if (std::filesystem::exists(assetDirectory / cooked, error))
                        listWithCompanions(cooked);
                    else
                    {
                        listAsset(metadata.SourceFilePath.empty() ? metadata.FilePath : metadata.SourceFilePath);
                        report.Warnings.push_back("Not cooked yet, shipped as source: " + metadata.FilePath.generic_string());
                    }
                    break;
                }
                case AssetType::MeshSource:
                {
                    listWithCompanions(metadata.FilePath);
                    const std::filesystem::path folder = metadata.FilePath.parent_path();
                    for (const std::string& uri : GltfUris(assetDirectory / metadata.FilePath))
                        listAsset(folder / uri);
                    break;
                }
                case AssetType::UIDocument:
                {
                    if (metadata.FilePath.extension() == ".nuib")
                        listAsset(metadata.FilePath);
                    else
                        uiDocuments.push_back(&metadata); // (cooked straight into the game after the copy)
                    // Any referenced UI media (images, SVGs, Lottie JSONs, videos) too.
                    UIDocumentAsset probe;
                    if (probe.Load(assetDirectory / metadata.FilePath))
                    {
                        for (const std::string& media : probe.CollectReferencedMediaPaths())
                        {
                            const std::filesystem::path relMedia(media);
                            if (std::filesystem::exists(assetDirectory / relMedia, error))
                                listAsset(relMedia);
                        }
                    }
                    break;
                }
                case AssetType::VoxelWorldGenerator:
                {
                    listWithCompanions(metadata.FilePath);
                    std::string text, readError;
                    Voxel::VoxelWorldGen generator;
                    if (VFS::ReadText(assetDirectory / metadata.FilePath, text) && Voxel::VoxelWorldGen::Deserialize(text, generator, readError))
                        for (const std::string& model : generator.ModelFiles()) // (named by path: no asset of the game refers to them)
                            listAsset(std::filesystem::u8path(model));
                    else
                        report.Warnings.push_back("World generator not readable, its models were left out: " + metadata.FilePath.generic_string());
                    break;
                }
                default:
                    listWithCompanions(metadata.FilePath);
                    break;
                }
            }
            for (const std::filesystem::path& cell : plan.CellFiles)
                listWithCompanions(cell.lexically_relative(assetDirectory));

            // Baked Navigation Mesh (.nnav) files ship in both client and dedicated server packages.
            if (std::filesystem::exists(assetDirectory, error))
            {
                for (auto it = std::filesystem::recursive_directory_iterator(assetDirectory, error);
                     !error && it != std::filesystem::recursive_directory_iterator();
                     it.increment(error))
                {
                    if (it->is_regular_file(error) && Lower(it->path().extension().string()) == ".nnav")
                        listAsset(it->path().lexically_relative(assetDirectory));
                }
            }

            // Sounds as Ogg Vorbis, under their own names (AudioCook.h).
            if (settings.PackFiles && offers.CompressSounds && !settings.Server)
            {
                std::vector<std::filesystem::path> sounds;
                for (const CopyItem& item : items)
                    if (IsWithin(item.Destination, gameAssets))
                        sounds.push_back(item.Source);
                SetStep("Converting sounds");
                const AudioCookResult cooked = CookAudio(sounds, plan.ProjectDirectory / "Intermediate" / "PackageAudio", &m_Cancel, [this](size_t done, size_t count)
                {
                    m_FilesTotal.store(count, std::memory_order_relaxed);
                    m_FilesDone.store(done, std::memory_order_relaxed);
                });
                if (stopped())
                    return Finish();
                for (CopyItem& item : items)
                    if (const auto found = cooked.Files.find(item.Source); found != cooked.Files.end())
                        item.Source = found->second;
                for (const std::string& problem : cooked.Problems)
                    report.Warnings.push_back(problem);
                if (!cooked.Files.empty())
                    NOX_CORE_INFO("Package Game: {} sounds as Ogg Vorbis, {:.2f} MB instead of {:.2f} MB", cooked.Files.size(),
                                  static_cast<double>(cooked.CookedBytes) / (1024.0 * 1024.0), static_cast<double>(cooked.SourceBytes) / (1024.0 * 1024.0));
            }

            // Sizes, and where the editor's folder's bytes come from (the user's package was 2.6 GB: the log says what makes it up).
            uint64_t total = 0;
            std::map<std::string, uint64_t> binaryShare;
            for (size_t i = 0; i < items.size(); ++i)
            {
                items[i].Bytes = std::filesystem::file_size(items[i].Source, error);
                if (error)
                    items[i].Bytes = 0;
                total += items[i].Bytes;
                if (i < binaryItems)
                {
                    const std::filesystem::path relative = items[i].Source.lexically_relative(binaryDirectory);
                    const std::string top = std::distance(relative.begin(), relative.end()) > 1 ? relative.begin()->string() + "/" : std::string("(files next to the editor)");
                    binaryShare[top] += items[i].Bytes;
                }
            }
            {
                std::vector<std::pair<std::string, uint64_t>> shares(binaryShare.begin(), binaryShare.end());
                std::sort(shares.begin(), shares.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
                std::string text;
                for (size_t i = 0; i < shares.size() && i < 8; ++i)
                    text += std::format("{}{} {:.1f} MB", i ? ", " : "", shares[i].first, static_cast<double>(shares[i].second) / (1024.0 * 1024.0));
                NOX_CORE_INFO("Package Game: {} files, {:.1f} MB to copy; the editor's folder {} ({} files): {}", items.size(),
                              static_cast<double>(total) / (1024.0 * 1024.0), binaryDirectory.generic_string(), binaryItems, text);
            }

            // 3. Copy.
            SetStep("Copying files");
            m_FilesDone.store(0);
            m_BytesDone.store(0);
            m_FilesTotal.store(items.size());
            m_BytesTotal.store(total);
            for (const CopyItem& item : items)
            {
                if (stopped())
                    return Finish();
                CopyOne(item.Source, item.Destination, report);
                m_FilesDone.fetch_add(1, std::memory_order_relaxed);
                m_BytesDone.fetch_add(item.Bytes, std::memory_order_relaxed);
            }

            // 4. The executable's icon and details (Project Settings > Description).
            SetStep("Writing the executable's icon and details");
            WriteExecutableDetails(config, plan.ProjectDirectory, program, output / "Game", settings.Server, report);
            if (!plan.Launcher.empty())
            {
                PackageReport launcher; // (the same details: what they warn of is said once)
                WriteExecutableDetails(config, plan.ProjectDirectory, report.Executable, output / "Game", settings.Server, launcher);
            }

            // 5. UI documents, cooked into the game.
            for (size_t i = 0; i < uiDocuments.size() && !stopped(); ++i)
            {
                const AssetMetadata& metadata = *uiDocuments[i];
                SetStep(std::format("Cooking UI documents ({} of {})", i + 1, uiDocuments.size()));
                std::filesystem::path cookedRel = metadata.FilePath;
                cookedRel.replace_extension(".nuib");
                const std::filesystem::path dstNuib = gameAssets / cookedRel;
                std::string cookErr;
                if (NoxUI::UIDocument::CookFile(assetDirectory / metadata.FilePath, dstNuib, &cookErr, true))
                {
                    ++report.Cooked;
                    ++report.Files;
                    report.Bytes += std::filesystem::file_size(dstNuib, error);
                }
                else
                {
                    CopyOne(assetDirectory / metadata.FilePath, gameAssets / metadata.FilePath, report);
                    report.Warnings.push_back("Could not cook UI document " + metadata.FilePath.generic_string() + " (" + cookErr + "); shipped as XML");
                }
            }
            if (stopped())
                return Finish();

            // 6. The game's asset registry (only its assets) and project file, as Start read them.
            SetStep("Writing the asset registry and project file");
            {
                const std::filesystem::path registry = gameAssets / config.AssetRegistryPath;
                std::filesystem::create_directories(registry.parent_path(), error);
                std::ofstream(registry, std::ios::binary | std::ios::trunc) << plan.RegistryText;
                const std::filesystem::path projectFile = output / "Game" / (config.Name + ".nproj");
                std::filesystem::create_directories(projectFile.parent_path(), error);
                std::ofstream file(projectFile, std::ios::binary | std::ios::trunc);
                file << plan.ProjectText;
                if (!file)
                    report.Warnings.push_back("Could not write the project file");
            }

            // 7. The packs (Content.npak, Shaders.npak and the UI icons, Zstd-compressed).
            if (settings.PackFiles)
            {
                if (!settings.Server && std::filesystem::exists(engineAssets / "Icons/lucide", error))
                {
                    std::vector<std::filesystem::path> icons;
                    for (const auto& icon : std::filesystem::directory_iterator(engineAssets / "Icons/lucide", error))
                        if (icon.path().extension() == ".svg")
                            icons.push_back(icon.path().filename());
                    CopyOne(engineAssets / "Icons/lucide/LICENSE.txt", output / "assets/Icons/lucide-LICENSE.txt", report); // (stays readable)
                    std::sort(icons.begin(), icons.end());
                    std::string iconError;
                    uint64_t iconBytes = 0;
                    if (!VFS::WritePack(output / "assets/Icons/lucide.npak", engineAssets / "Icons/lucide", icons, iconError, &iconBytes, true, settings.Development ? 6 : 19))
                        throw std::runtime_error("the UI icons could not be packed: " + iconError);
                    ++report.Files;
                    report.Bytes += iconBytes;
                }
                SetStep("Writing Content.npak");
                std::vector<std::filesystem::path> files;
                uint64_t looseContentBytes = 0;
                for (auto it = std::filesystem::recursive_directory_iterator(gameAssets, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
                {
                    if (it->is_regular_file(error))
                    {
                        files.push_back(it->path().lexically_relative(gameAssets));
                        looseContentBytes += std::filesystem::file_size(it->path(), error);
                    }
                }
                std::sort(files.begin(), files.end());
                std::string packError;
                uint64_t packBytes = 0;
                if (VFS::WritePack(output / "Game" / "Content.npak", gameAssets, files, packError, &packBytes, true, settings.Development ? 6 : 19))
                {
                    std::filesystem::remove_all(gameAssets, error);
                    report.Files = report.Files - std::min(report.Files, files.size()) + 1;
                    report.Bytes = report.Bytes - std::min(report.Bytes, looseContentBytes) + packBytes;
                    NOX_CORE_INFO("Packed {} files into Content.npak ({:.1f} MB)", files.size(), static_cast<double>(packBytes) / (1024.0 * 1024.0));
                }
                else
                    report.Warnings.push_back("Could not write the pack (" + packError + "): the assets stay loose");

                if (!settings.Server && !portableShaderFiles.empty() && !stopped())
                {
                    SetStep("Writing Shaders.npak");
                    std::string shaderPackError;
                    uint64_t shaderPackBytes = 0;
                    if (VFS::WritePack(output / "Shaders.npak", shaderCacheRoot, portableShaderFiles, shaderPackError, &shaderPackBytes, true, settings.Development ? 6 : 19,
                                       ShaderPackHashes(portableShaderFiles)))
                    {
                        ++report.Files;
                        report.Bytes += shaderPackBytes;
                        NOX_CORE_INFO("Packed {} portable shaders into Shaders.npak ({:.1f} MB)", portableShaderFiles.size(),
                                      static_cast<double>(shaderPackBytes) / (1024.0 * 1024.0));
                    }
                    else if (!shaderSources)
                        throw std::runtime_error("Shaders.npak could not be written: " + shaderPackError);
                    else
                    {
                        report.Warnings.push_back("Could not write Shaders.npak ("+ shaderPackError + "): copying shaders loose");
                        for (const std::filesystem::path& rel : portableShaderFiles)
                            CopyOne(shaderCacheRoot / rel, output / "shader_cache" / rel, report);
                    }
                }
            }

            // What the licences ask of whoever releases it, as a list beside the game.
            if (!settings.Server)
            {
                report.BeforeRelease = ReleaseDuties(offers, config.RayTracing);
                std::ofstream list(plan.Top / kReleaseList, std::ios::binary | std::ios::trunc);
                list << ReleaseDutiesText(report.BeforeRelease, config.GetDisplayName());
                if (!list)
                    report.Warnings.push_back(std::string("Could not write ") + kReleaseList);
            }

            std::filesystem::remove(output / kUnfinishedMark, error);
            report.Success = true;
        }
        catch (const std::exception& exception)
        {
            report.Error = std::string("Packaging stopped: ") + exception.what();
        }
        Finish();
    }

    void PackageJob::Finish()
    {
        PackageReport& report = m_Report;
        report.Seconds = Now() - m_StartTime;
        SetStep(report.Success ? "Done" : report.Cancelled ? "Cancelled" : "Failed");
        if (report.Success)
        {
            if (report.Cooked > 0)
                NOX_CORE_INFO("Package Game: cooked {} textures / UI documents that were not cooked yet", report.Cooked);
            NOX_CORE_INFO("Packaged {}: {} assets, {} files, {:.1f} MB in {:.1f} s -> {}", m_Plan->BaseName, report.Assets, report.Files,
                          static_cast<double>(report.Bytes) / (1024.0 * 1024.0), report.Seconds, m_Plan->Top.generic_string());
        }
        else if (report.Cancelled)
            NOX_CORE_WARN("Package Game: {}", report.Error);
        else
            NOX_CORE_ERROR("Package Game: {}", report.Error);
        m_Done.store(true, std::memory_order_release);
    }

    PackageReport PackageGame(const PackageSettings& settings)
    {
        std::shared_ptr<PackageJob> job = PackageJob::Start(settings);
        job->Wait();
        return job->GetReport();
    }
}
