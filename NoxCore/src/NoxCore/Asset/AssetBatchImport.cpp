// EditorAssetManager::ImportChanged: every changed model and texture of the project cooked at once, without a renderer or a window (NoxEditor --import;
// Godot's --import, Unreal's ImportAssets commandlet). While the editor runs the same files are cooked when they load or change.
#include "EditorAssetManager.h"

#include <algorithm>
#include <mutex>
#include <thread>

#include "NoxCore/Asset/MeshSerializer.h"
#include "NoxCore/Asset/TextureImporter.h"
#include "NoxCore/Asset/VoxImporter.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/WorldUnits.h"
#include "NoxCore/Project/Project.h"

namespace Nox
{
    namespace
    {
        bool IsModel(AssetType type) { return type == AssetType::Mesh || type == AssetType::StaticMesh || type == AssetType::MeshSource; }

        bool IsImported(const AssetMetadata& metadata)
        {
            return !metadata.SourceFilePath.empty() && metadata.SourceFilePath.lexically_normal() != metadata.FilePath.lexically_normal();
        }

        double SecondsSince(std::chrono::steady_clock::time_point start)
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        }

        // What the import dialog starts with, and where it puts a model: <folder>/<model>/Meshes/, unless the folder has the model's name.
        std::pair<std::filesystem::path, MeshImportSettings> DefaultImport(const std::filesystem::path& source)
        {
            MeshImportSettings settings;
            const bool vox = VoxImporter::IsVoxFile(source);
            if (vox)
            {
                settings.ImportSkeletalMeshes = false;
                settings.ImportAnimations = false;
                settings.StaticCombine = MeshCombineMode::CombineAll;
                settings.ImportScale = WorldUnits::FromCentimeters(DefaultVoxelCentimeters);
            }
            const auto lower = [](std::string text)
            {
                std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return text;
            };
            std::filesystem::path folder = source.parent_path();
            const std::string stem = source.stem().string();
            if (lower(folder.filename().string()) != lower(stem))
                folder /= stem;
            return { folder / "Meshes" / (stem + (vox ? ".nsmesh" : ".nmesh")), settings };
        }
    }

    ImportChangedReport EditorAssetManager::ImportChanged(const ImportChangedOptions& options)
    {
        const auto start = std::chrono::steady_clock::now();
        ImportChangedReport report;
        if (m_ReadOnly)
            return report;
        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
        std::mutex reportMutex;
        const auto add = [&](const std::filesystem::path& source, const std::filesystem::path& file, bool ok, double seconds)
        {
            const std::scoped_lock lock(reportMutex);
            report.Files.push_back({ source, file, ok, seconds });
            if (options.Progress)
                options.Progress(report.Files.back());
        };
        m_CookOnly = true; // (a registered model is cooked here, not loaded: there is nothing to load it into)
        ScanAndRegisterNewAssets({});

        // 1. Models nobody imported yet: listed, or imported as the dialog would with its settings untouched.
        std::unordered_set<std::string> sources;
        for (const auto& [handle, metadata] : m_AssetRegistry)
            sources.insert(metadata.SourceFilePath.lexically_normal().generic_string());
        std::error_code error;
        for (auto entry = std::filesystem::recursive_directory_iterator(assetDirectory, error); !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error))
        {
            std::string extension = entry->path().extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (extension != ".glb" && extension != ".gltf" && extension != ".vox")
                continue;
            const std::filesystem::path source = entry->path().lexically_relative(assetDirectory).lexically_normal();
            if (!sources.contains(source.generic_string()))
                report.NewModels.push_back(source);
        }
        std::sort(report.NewModels.begin(), report.NewModels.end());
        std::unordered_set<AssetHandle> meshes; // whose pictures are registered below
        if (options.NewModels)
        {
            std::unordered_set<AssetHandle> before;
            for (const auto& [handle, metadata] : m_AssetRegistry)
                before.insert(handle);
            for (const std::filesystem::path& source : std::exchange(report.NewModels, {}))
            {
                const auto [destination, settings] = DefaultImport(source);
                if (!ImportModel(source, destination, settings))
                    add(source, destination, false, 0.0);
            }
            while (!m_PendingSplitImports.empty()) // (one asset a mesh: cooked by a job each)
            {
                for (PendingSplitImport& pending : m_PendingSplitImports)
                {
                    pending.Job.Wait();
                    if (pending.Total->load() == 0 || pending.Done->load() < pending.Total->load())
                        add(pending.MaterialBase.SourceFilePath, pending.MaterialBase.FilePath, false, SecondsSince(start));
                }
                try
                {
                    PublishSplitImports();
                }
                catch (const std::exception& exception)
                {
                    NOX_CORE_ERROR("Import: {}", exception.what());
                    m_PendingSplitImports.clear();
                }
            }
            for (const auto& [handle, metadata] : m_AssetRegistry)
            {
                if (before.contains(handle) || !IsModel(metadata.Type))
                    continue;
                meshes.insert(handle);
                if (metadata.MeshSettings.SourceMeshIndex >= 0)
                    add(metadata.SourceFilePath, metadata.FilePath, true, SecondsSince(start));
            }
        }

        // 2. Changed models. The assets of one file by one job, in turn: they share its reading, its materials and its pictures.
        std::map<std::string, std::vector<AssetHandle>> bySource;
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            if (!IsModel(metadata.Type) || !IsImported(metadata))
                continue;
            if (std::filesystem::exists(assetDirectory / metadata.SourceFilePath, error))
                bySource[metadata.SourceFilePath.lexically_normal().generic_string()].push_back(handle);
        }
        std::vector<NoxTasks::TaskFuture<std::vector<AssetHandle>>> modelJobs;
        std::atomic<size_t> upToDate = 0;
        for (const auto& [source, handles] : bySource)
        {
            modelJobs.push_back(NoxTasks::JobSystem::Get().Async("Import Model", NoxTasks::JobPriority::Background, [&, handles](const NoxTasks::CancellationToken&)
            {
                const auto begin = std::chrono::steady_clock::now();
                std::vector<const AssetMetadata*> changed;
                std::vector<AssetHandle> changedHandles, cooked;
                for (AssetHandle handle : handles)
                {
                    const AssetMetadata& metadata = m_AssetRegistry.at(handle);
                    if (MeshImporter::IsCookCurrent(assetDirectory, metadata))
                    {
                        ++upToDate;
                        continue;
                    }
                    changed.push_back(&metadata);
                    changedHandles.push_back(handle);
                }
                if (changed.empty())
                    return cooked;
                std::vector<bool> done;
                try
                {
                    done = MeshImporter::CookMeshes(assetDirectory, changed);
                }
                catch (const std::exception& exception)
                {
                    NOX_CORE_ERROR("Import: {}: {}", changed.front()->SourceFilePath.generic_string(), exception.what());
                }
                done.resize(changed.size(), false);
                for (size_t i = 0; i < changed.size(); ++i)
                {
                    if (done[i])
                        cooked.push_back(changedHandles[i]);
                    add(changed[i]->SourceFilePath, changed[i]->FilePath, done[i], SecondsSince(begin));
                }
                return cooked;
            }));
        }
        for (auto& job : modelJobs)
            for (AssetHandle handle : job.Get())
                meshes.insert(handle);

        // 3. What came with them: skeletons, clips and materials are files of their own; pictures are named by the materials, which also say
        // how each is cooked (color, normal map).
        ScanAndRegisterNewAssets({});
        for (AssetHandle handle : meshes)
        {
            const AssetMetadata metadata = m_AssetRegistry.at(handle);
            if (std::optional<CookedMesh> cooked = MeshImporter::ReadCookedMesh(assetDirectory, metadata, true))
            {
                const Ref<Asset> mesh = MeshImporter::CreateMeshAsset(metadata.Type, *cooked);
                ImportMeshTextures(mesh);
                ImportMeshMaterials(mesh, metadata);
            }
        }

        // 4. Changed pictures, each cooked file once.
        std::map<std::string, AssetHandle> byFile;
        for (const auto& [handle, metadata] : m_AssetRegistry)
            if (metadata.Type == AssetType::Texture2D)
                byFile.try_emplace(std::filesystem::path(metadata.FilePath).replace_extension(".ntex").lexically_normal().generic_string(), handle);
        std::vector<NoxTasks::TaskFuture<void>> textureJobs;
        for (const auto& [file, handle] : byFile)
        {
            textureJobs.push_back(NoxTasks::JobSystem::Get().Async("Import Texture", NoxTasks::JobPriority::Background,
                [&, metadata = &m_AssetRegistry.at(handle)](const NoxTasks::CancellationToken&)
            {
                const auto begin = std::chrono::steady_clock::now();
                bool done = false;
                try
                {
                    if (!TextureImporter::NeedsCook(assetDirectory, *metadata))
                    {
                        ++upToDate;
                        return;
                    }
                    done = TextureImporter::CookTexture(assetDirectory, *metadata);
                }
                catch (const std::exception& exception)
                {
                    NOX_CORE_ERROR("Import: {}: {}", metadata->SourceFilePath.generic_string(), exception.what());
                }
                add(metadata->SourceFilePath.empty() ? metadata->FilePath : metadata->SourceFilePath,
                    std::filesystem::path(metadata->FilePath).replace_extension(".ntex"), done, SecondsSince(begin));
            }));
        }
        for (auto& job : textureJobs)
            job.Get();

        if (std::exchange(m_RegistryDirty, false))
            SerializeAssetRegistry();
        m_CookOnly = false;
        report.UpToDate = upToDate.load();
        report.Failed = static_cast<size_t>(std::count_if(report.Files.begin(), report.Files.end(), [](const ImportedFile& file) { return !file.Ok; }));
        report.Seconds = SecondsSince(start);
        return report;
    }
}
