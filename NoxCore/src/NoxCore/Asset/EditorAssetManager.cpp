#include "EditorAssetManager.h"

#include <functional>
#include "NoxCore/NodeGraph/NodeGraphAsset.h"

#include <unordered_set>
#include "NoxCore/Core/VirtualFileSystem.h"

#include <entt/entt.hpp>

#include "AssetManager.h"

#include <algorithm>
#include <array>
#include <atomic>
#include "AssetImporter.h"
#include "MeshImporter.h"
#include "MeshSerializer.h"
#include "VoxImporter.h"
#include "NoxCore/Renderer/Mesh.h"
#include "NoxCore/Scene/Scene.h"
#include "NoxCore/Scene/Entity.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Scene/SceneSerializer.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Core/Application.h"
#include "Material.h"
#include "MaterialSerializer.h"

#include <fstream>
#include <cstring>
#include <cctype>
#include <charconv>
#include <yaml-cpp/yaml.h>

#include "NoxCore/Core/Hash.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Profiling/Profiler.h"

namespace Nox
{
    // What a headless server never loads (docs/plans/Networking_Plan_2026-11.md, NET0): what only a GPU draws (textures, fonts' atlases) or
    // a speaker plays (sounds, baked acoustics). The server's world has every entity and component as the client's; only these assets
    // stay unloaded (a material keeps its texture handles, a font component its font handle).
    static bool SkippedWhileHeadless(AssetType type)
    {
        return type == AssetType::Texture2D || type == AssetType::Font || type == AssetType::AudioClip || type == AssetType::AcousticData ||
               type == AssetType::MaterialShader || type == AssetType::UIDocument;
    }

    static std::string_view ImageFormatToString(nri::ImageFormat format)
    {
        switch (format)
        {
        case NRI_FORMAT_RGBA8:              return "RGBA8";
        case NRI_FORMAT_SRGBA8:             return "SRGBA8";
        case NRI_FORMAT_RGB8:               return "RGB8";
        case NRI_FORMAT_SRGB8:              return "SRGB8";
        case NRI_FORMAT_R16G16_SFLOAT:      return "R16G16_SFLOAT";
        case NRI_FORMAT_R16G16B16A16_SFLOAT:return "R16G16B16A16_SFLOAT";
        case NRI_FORMAT_BC1_UNORM:          return "BC1_UNorm";
        case NRI_FORMAT_BC1_UNORM_SRGB:     return "BC1_UNorm_SRGB";
        case NRI_FORMAT_BC2_UNORM:          return "BC2_UNorm";
        case NRI_FORMAT_BC2_UNORM_SRGB:     return "BC2_UNorm_SRGB";
        case NRI_FORMAT_BC3_UNORM:          return "BC3_UNorm";
        case NRI_FORMAT_BC3_UNORM_SRGB:     return "BC3_UNorm_SRGB";
        case NRI_FORMAT_BC4_UNORM:          return "BC4_UNorm";
        case NRI_FORMAT_BC4_SNORM:          return "BC4_SNorm";
        case NRI_FORMAT_BC5_UNORM:          return "BC5_UNorm";
        case NRI_FORMAT_BC5_SNORM:          return "BC5_SNorm";
        case NRI_FORMAT_BC6H_UF16:          return "BC6H_UF16";
        case NRI_FORMAT_BC6H_SF16:          return "BC6H_SF16";
        case NRI_FORMAT_BC7_UNORM:          return "BC7_UNorm";
        case NRI_FORMAT_BC7_UNORM_SRGB:     return "BC7_UNorm_SRGB";
        default:                                   return "RGBA8";
        }
    }

    static nri::ImageFormat ImageFormatFromString(std::string_view str)
    {
        if (str == "SRGBA8")             return NRI_FORMAT_SRGBA8;
        if (str == "RGBA8")              return NRI_FORMAT_RGBA8;
        if (str == "SRGB8")              return NRI_FORMAT_SRGB8;
        if (str == "RGB8")               return NRI_FORMAT_RGB8;
        if (str == "R16G16_SFLOAT")      return NRI_FORMAT_R16G16_SFLOAT;
        if (str == "R16G16B16A16_SFLOAT")return NRI_FORMAT_R16G16B16A16_SFLOAT;
        if (str == "BC1_UNorm")          return NRI_FORMAT_BC1_UNORM;
        if (str == "BC1_UNorm_SRGB")     return NRI_FORMAT_BC1_UNORM_SRGB;
        if (str == "BC2_UNorm")          return NRI_FORMAT_BC2_UNORM;
        if (str == "BC2_UNorm_SRGB")     return NRI_FORMAT_BC2_UNORM_SRGB;
        if (str == "BC3_UNorm")          return NRI_FORMAT_BC3_UNORM;
        if (str == "BC3_UNorm_SRGB")     return NRI_FORMAT_BC3_UNORM_SRGB;
        if (str == "BC4_UNorm")          return NRI_FORMAT_BC4_UNORM;
        if (str == "BC4_SNorm")          return NRI_FORMAT_BC4_SNORM;
        if (str == "BC5_UNorm")          return NRI_FORMAT_BC5_UNORM;
        if (str == "BC5_SNorm")          return NRI_FORMAT_BC5_SNORM;
        if (str == "BC6H_UF16")          return NRI_FORMAT_BC6H_UF16;
        if (str == "BC6H_SF16")          return NRI_FORMAT_BC6H_SF16;
        if (str == "BC7_UNorm")          return NRI_FORMAT_BC7_UNORM;
        if (str == "BC7_UNorm_SRGB")     return NRI_FORMAT_BC7_UNORM_SRGB;
        return NRI_FORMAT_RGBA8;
    }

    static std::filesystem::path GeneratedAssetPath(
        const std::filesystem::path& sourcePath,
        const char* folder,
        const char* extension)
    {
        auto parent = sourcePath.parent_path();
        std::string parentFolder = parent.filename().string();
        std::string expectedFolder = folder;
        std::transform(parentFolder.begin(), parentFolder.end(), parentFolder.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        std::transform(expectedFolder.begin(), expectedFolder.end(), expectedFolder.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });

        if (parentFolder == expectedFolder)
            return parent / (sourcePath.stem().string() + extension);
        return parent / folder / (sourcePath.stem().string() + extension);
    }

    static std::map<std::filesystem::path, AssetType> s_AssetExtensionMap = 
    {
        { ".nox", AssetType::Scene },
        { ".png", AssetType::Texture2D },
        { ".jpg", AssetType::Texture2D },
        { ".jpeg", AssetType::Texture2D },
        { ".ktx2", AssetType::Texture2D },
        { ".ntex", AssetType::Texture2D },
        { ".gltf", AssetType::MeshSource },
        { ".glb", AssetType::MeshSource },
        { ".vox", AssetType::MeshSource }, // MagicaVoxel (VoxImporter)
        { ".nmesh", AssetType::Mesh },
        { ".nsmesh", AssetType::StaticMesh },
        { ".nmat", AssetType::Material },
        
        { ".nskel",   AssetType::Skeleton },
        { ".nanim",   AssetType::AnimationSequence },
        { ".nskmesh", AssetType::SkeletalMesh },
        { ".nanimgraph", AssetType::AnimationGraph },
        { ".naudiograph", AssetType::AudioGraph },
        { ".nmixer", AssetType::AudioMixer },
        { ".nacoustics", AssetType::AcousticData },
        { ".nprefab", AssetType::Prefab },
        { ".ntimeline", AssetType::Timeline },
        { ".ttf", AssetType::Font },
        { ".otf", AssetType::Font },
        { ".wav", AssetType::AudioClip },
        { ".ogg", AssetType::AudioClip },
        { ".flac", AssetType::AudioClip },
        { ".mp3", AssetType::AudioClip },
        { ".slang", AssetType::MaterialShader },
        { ".nmatgraph", AssetType::MaterialGraph },
        { ".nvdb", AssetType::Volume },
        { ".vdb", AssetType::Volume },
        { ".nvfx", AssetType::Vfx },
        { ".nui", AssetType::UIDocument },
        { ".nuib", AssetType::UIDocument },
        { ".ninputaction", AssetType::InputAction },
        { ".ninputcontext", AssetType::InputMappingContext },
        { ".nspriteframes", AssetType::SpriteFrames },
        { ".ntileset", AssetType::TileSet },
        { ".nvoxgen", AssetType::VoxelWorldGenerator }
    };

    AssetType EditorAssetManager::GetAssetTypeFromExtension(const std::filesystem::path& extension)
    {
        // Case-insensitive: Windows tools write ".WAV" and ".PNG" as often as not.
        std::string lower = extension.string();
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const auto found = s_AssetExtensionMap.find(lower);
        if (found == s_AssetExtensionMap.end())
        {
            NOX_CORE_WARN("Could not find AssetType for {}", extension.string());
            return AssetType::None;
        }
        return found->second;
    }
    
    /*YAML::Emitter& operator<<(YAML::Emitter& out, const std::string_view& v)
    {
        out << std::string(v.data(), v.size());
        return out;
    }*/
    
    bool EditorAssetManager::IsAssetHandleValid(AssetHandle handle) const
    {
        return handle != 0 && (m_AssetRegistry.find(handle) != m_AssetRegistry.end() || m_MemoryAssets.contains(handle));
    }

    Asset* EditorAssetManager::FindLoadedAsset(AssetHandle handle) const
    {
        auto found = m_LoadedAssets.find(handle);
        if (found != m_LoadedAssets.end())
            return found->second.get();
        auto memory = m_MemoryAssets.find(handle);
        return memory != m_MemoryAssets.end() ? memory->second.get() : nullptr;
    }

    bool EditorAssetManager::IsAssetLoaded(AssetHandle handle) const
    {
        return m_LoadedAssets.find(handle) != m_LoadedAssets.end() || m_MemoryAssets.contains(handle);
    }

    AssetType EditorAssetManager::GetAssetType(AssetHandle handle) const
    {
        if (auto memory = m_MemoryAssets.find(handle); memory != m_MemoryAssets.end())
            return memory->second->GetType();
        if (!IsAssetHandleValid(handle))
            return AssetType::None;

        return m_AssetRegistry.at(handle).Type;
    }

    void EditorAssetManager::AddMemoryAsset(AssetHandle handle, Ref<Asset> asset)
    {
        if (handle == 0 || !asset)
            return;
        asset->Handle = handle;
        m_MemoryAssets[handle] = std::move(asset);
    }

    void EditorAssetManager::RemoveMemoryAsset(AssetHandle handle)
    {
        m_MemoryAssets.erase(handle);
    }

    namespace
    {
        // (Defined with the reference helpers further down.)
        AssetReferenceTokens ReadReferenceTokens(const std::filesystem::path& file);
        std::vector<std::pair<std::filesystem::path, AssetHandle>> ReferencingFiles(const AssetRegistry& registry);
    }

    void EditorAssetManager::Init()
    {
        if (m_ReadOnly)
            return;
        // Files added while the editor was closed (a pull, the file manager): registered now, as Unreal's asset registry scans at
        // startup -- not only when the Content Browser opens their folder.
        m_ProjectLock = LockProject(Project::GetProjectDirectory());
        if (!m_ProjectLock)
            NOX_CORE_WARN("The project is open in another NoxEditor too, or an import runs on it: the asset registry holds what is written last");
        ScanAndRegisterNewAssets({});
        m_AssetWatcher.watch(Project::GetActiveAssetDirectory(), [this](const std::filesystem::path& path) 
        {
            OnAssetModifiedOnDisk(path);
        });

        // The reference cache: what every file that can name assets names, read in the background (only the files that changed
        // since the last session), so Delete / Find References / unused assets are lookups.
        m_ReferenceIndex = std::make_shared<AssetReferenceIndex>(
            Project::GetActiveAssetDirectory(), Project::GetProjectDirectory() / "Cache" / "AssetReferences.nrefs",
            [](const std::filesystem::path& file) { return ReadReferenceTokens(file); });
        std::vector<std::filesystem::path> referencingFiles;
        for (const auto& [file, handle] : ReferencingFiles(m_AssetRegistry))
            referencingFiles.push_back(file);
        m_ReferenceIndex->StartBuild(std::move(referencingFiles));
    }

    void EditorAssetManager::Update()
    {
        std::vector<std::filesystem::path> modifiedPaths;
        {
            std::lock_guard<std::mutex> lock(m_ReimportMutex);
            modifiedPaths.swap(m_PendingModifiedPaths);
        }

        // Resolved here and not on the watcher thread: the registry is only ever touched by the main thread.
        const std::filesystem::path assetDir = Project::GetActiveAssetDirectory();
        std::set<AssetHandle> toReimport;
        for (const std::filesystem::path& absolutePath : modifiedPaths)
        {
            const std::filesystem::path relativePath = absolutePath.lexically_relative(assetDir).lexically_normal();
            // Through the path index (every source path is in it): a scan of the registry per changed file cost milliseconds in
            // a large project, and every file written under the asset directory comes here (the registry itself too).
            const auto indexed = m_HandleByPath.find(relativePath.generic_string());
            if (indexed == m_HandleByPath.end())
                continue;
            if (const auto entry = m_AssetRegistry.find(indexed->second);
                entry != m_AssetRegistry.end() && entry->second.SourceFilePath.lexically_normal() == relativePath)
            {
                toReimport.insert(indexed->second);
                continue;
            }
            // The path is another asset's file (or former path) as well: the one whose source it is.
            for (const auto& [handle, metadata] : m_AssetRegistry)
            {
                if (metadata.SourceFilePath.lexically_normal() == relativePath)
                {
                    toReimport.insert(handle);
                    break;
                }
            }
        }

        // Now we are on the MAIN THREAD, we can safely invoke the importer and Vulkan code
        for (AssetHandle handle : toReimport)
        {
            ReimportAsset(handle);
        }
        // Every asset made from a changed file (a model's meshes and materials share its source; an unloaded one is not reimported but
        // its thumbnail is out of date all the same), for the editor's thumbnails.
        if (!toReimport.empty() && m_SourcesChanged)
        {
            std::set<std::filesystem::path> sources;
            for (AssetHandle handle : toReimport)
                if (const auto entry = m_AssetRegistry.find(handle); entry != m_AssetRegistry.end())
                    sources.insert(entry->second.SourceFilePath.lexically_normal());
            std::vector<AssetHandle> changed;
            for (const auto& [handle, metadata] : m_AssetRegistry)
                if (sources.contains(metadata.SourceFilePath.lexically_normal()))
                    changed.push_back(handle);
            m_SourcesChanged(changed);
        }

        PublishLoadedAssets();
        PublishSplitImports();

        if (m_RegistryDirty && !m_ReadOnly && std::chrono::steady_clock::now() - m_RegistryWritten >= std::chrono::seconds(1) &&
            (!m_RegistryWrite.IsValid() || m_RegistryWrite.IsReady()))
        {
            SerializeAssetRegistryAsync();
            m_RegistryDirty = false;
            m_RegistryWritten = std::chrono::steady_clock::now();
        }
    }

    void EditorAssetManager::PublishLoadedAssets()
    {
        NOX_PROFILE_SCOPE("Publish Loaded Assets");
        std::vector<LoadedAsset> finished;
        uint64_t uploadBudget = AssetLoader::UploadBytesPerFrame;
        m_Loader.Update(uploadBudget, finished);

        bool texturesLoaded = false;
        for (LoadedAsset& loaded : finished)
        {
            const AssetMetadata& metadata = m_AssetRegistry.at(loaded.Handle);
            if (m_RereadWhenLoaded.erase(loaded.Handle) > 0)
            {
                // Its model was cooked again while it was being read: what was read may be the file from before.
                if (loaded.Loaded)
                    Renderer::DeferAssetRelease(std::move(loaded.Loaded));
                RequestAsset(loaded.Handle);
                continue;
            }
            // However it ends, materials that asked for the texture while it loaded drew without it: re-pack them.
            texturesLoaded |= metadata.Type == AssetType::Texture2D;
            if (loaded.NeedsImport)
            {
                // No current cooked data: cooked and loaded here, synchronously (cooking moves to workers in 5c).
                GetAsset(loaded.Handle);
                continue;
            }
            if (!loaded.Loaded)
            {
                NOX_CORE_ERROR("EditorAssetManager: loading {} failed", metadata.FilePath.generic_string());
                m_FailedAssets.insert(loaded.Handle);
                continue;
            }
            if (IsAssetLoaded(loaded.Handle))
            {
                // Loaded synchronously meanwhile (GetAsset): that copy stays, this one goes once frames are done with it.
                Renderer::DeferAssetRelease(std::move(loaded.Loaded));
                continue;
            }

            loaded.Loaded->Handle = loaded.Handle;
            m_LoadedAssets[loaded.Handle] = loaded.Loaded;
            if (loaded.SourceHash)
                m_LastKnownSourceHash[loaded.Handle] = *loaded.SourceHash;
            if (loaded.Streamed)
                m_Streamer.Register(loaded.Handle, *loaded.Streamed, loaded.StreamedFirstMip,
                                    static_cast<Texture2D*>(loaded.Loaded.get())->GetDescriptorIndexSlot());
            if (loaded.Virtual)
                if (Renderer* renderer = Application::Get().GetRenderer())
                    renderer->RegisterVirtualTexture(*static_cast<Texture2D*>(loaded.Loaded.get()), *loaded.Virtual);

            if (metadata.Type == AssetType::Mesh || metadata.Type == AssetType::StaticMesh || metadata.Type == AssetType::MeshSource)
            {
                NOX_PROFILE_SCOPE("Register Model Assets");
                ImportMeshTextures(loaded.Loaded);
                ImportMeshMaterials(loaded.Loaded, metadata);
                // New files appear next to a model only when it is cooked (skeleton, clips, extracted textures).
                if (loaded.Cooked && !m_ReadOnly)
                {
                    ScanAndRegisterNewAssets(metadata.FilePath.parent_path().parent_path());
                    RereadCookedWith(metadata);
                }
                LinkImportedAssets(loaded.Loaded, metadata);
            }

            NOX_CORE_INFO("[AssetLoad] {} ({}) streamed in {:.1f} ms", metadata.FilePath.generic_string(), AssetTypeToString(metadata.Type),
                          loaded.Milliseconds);
        }

        if (texturesLoaded)
            Renderer::MarkTexturesLoaded();

        // Textures that moved to a new image (more or fewer mips): swapped in like a reload -- materials resolve to the
        // new image's slot, the old image leaves once frames in flight are done with it.
        Renderer* renderer = Application::Get().GetRenderer();
        if (!renderer)
            return; // headless: nothing streams to a GPU
        std::vector<std::pair<AssetHandle, Ref<Texture2D>>> streamed;
        m_Streamer.Update(*renderer, uploadBudget, streamed);
        // Geometry pages (§5.7.2) and virtual texture tiles (§5.12.2) within what the loads and textures left of the upload budget.
        renderer->UpdateGeometryStreaming(uploadBudget);
        renderer->UpdateVirtualTextures(uploadBudget);
        renderer->ReserveMemory(!m_Loader.IsIdle() || !m_Streamer.IsIdle());
        std::vector<uint32_t> replacedSlots;
        for (auto& [handle, texture] : streamed)
        {
            auto loaded = m_LoadedAssets.find(handle);
            if (loaded == m_LoadedAssets.end())
            {
                Renderer::DeferAssetRelease(Ref<Asset>(texture));
                continue;
            }
            replacedSlots.push_back(static_cast<Texture2D*>(loaded->second.get())->GetDescriptorIndexSlot());
            Renderer::DeferAssetRelease(std::move(loaded->second));
            texture->Handle = handle;
            loaded->second = Ref<Asset>(texture);
        }
        Renderer::InvalidateTextureDescriptorSlots(replacedSlots);
    }
    
    void EditorAssetManager::ReimportAsset(AssetHandle handle, bool force)
    {
        if (m_ReadOnly || !IsAssetHandleValid(handle) || m_MemoryAssets.contains(handle)) return;

        const AssetMetadata& metadata = GetMetadata(handle);
        auto sourcePath = Project::GetActiveAssetDirectory() / metadata.SourceFilePath;
        if (!std::filesystem::exists(sourcePath))
        {
            NOX_CORE_WARN("Skipping auto-reimport: source file no longer exists: {}", sourcePath.string());
            return;
        }
        // A reimport refreshes what is loaded. An asset not loaded yet (or still loading) reads its source when it loads,
        // and its cook is checked against the source then: a watcher event for it changes nothing (the files of a model
        // copied in and imported at once, the .nmat files its cook writes), and reimporting it here cooked it a second
        // time on the main thread next to its background load. One that failed to load is tried again on its next request.
        m_FailedAssets.erase(handle);
        
        if (!m_LoadedAssets.contains(handle))
            return;

        m_Streamer.Unregister(handle);
        if (auto* texture = dynamic_cast<Texture2D*>(m_LoadedAssets.at(handle).get()))
            if (Renderer* renderer = Application::Get().GetRenderer()) renderer->UnregisterVirtualTexture(texture->GetDescriptorIndexSlot());

        // The file watcher can fire on this source file even though its content never actually
        // changed -- e.g. our own cooker rewrites extracted embedded textures unconditionally on
        // every recook, and that write is picked up by the same recursive watch. Verify against the
        // last known content hash before doing anything destructive; a spurious event is a no-op.
        XXH128_hash_t currentHash = Utility::calcul_hash_streaming(sourcePath.string());
        auto knownHashIt = m_LastKnownSourceHash.find(handle);
        if (!force && knownHashIt != m_LastKnownSourceHash.end() && XXH128_isEqual(currentHash, knownHashIt->second))
        {
            NOX_CORE_INFO("Skipping auto-reimport, source content unchanged: {}", metadata.SourceFilePath.string());
            return;
        }
        m_LastKnownSourceHash[handle] = currentHash;

        NOX_CORE_INFO("Auto-Reimporting asset from source: {}", metadata.SourceFilePath.string());

        // 1. Without its hash the old cook (.nsmesh / .nmesh) is out of date: the importer cooks the source again. The cook itself stays
        // until then -- its materials tell what was edited in the engine since (MeshImporter: FollowSource).
        if (metadata.Type == AssetType::Mesh || metadata.Type == AssetType::StaticMesh ||
            metadata.Type == AssetType::MeshSource || metadata.Type == AssetType::SkeletalMesh)
        {
            auto cookedPath = Project::GetActiveAssetDirectory() / metadata.FilePath;
            auto ext = cookedPath.extension();
            std::error_code error;
            if (ext == ".nsmesh" || ext == ".nmesh")
                std::filesystem::remove(cookedPath.string() + ".hash", error);
        }
        else if (metadata.Type == AssetType::Texture2D && metadata.FilePath.lexically_normal() != metadata.SourceFilePath.lexically_normal())
        {
            // (A .ntex that is its own source -- a .vox's palette textures, generated textures -- is read again as it is: deleting it
            // would delete the texture.)
            auto cookedPath = Project::GetActiveAssetDirectory() / metadata.FilePath;
            if (cookedPath.extension() == ".ntex" && std::filesystem::exists(cookedPath))
            {
                std::filesystem::remove(cookedPath);
                if (std::filesystem::exists(cookedPath.string() + ".hash"))
                    std::filesystem::remove(cookedPath.string() + ".hash");
            }
        }

        // 2. Re-run the importer on the GLTF
        Ref<Asset> reimportedAsset = AssetImporter::ImportAsset(handle, metadata);
        
        // A node graph is reimported in place: animators and graph editor windows hold the asset object itself (a replaced one would
        // leave them on the old graph until the scene reloads). The new graph goes into it and is compiled -- CompileVersion tells its
        // holders -- unless a graph editor window has unsaved edits of it: then it waits in DiskGraph for the window to ask.
        if (auto* existing = reimportedAsset && m_LoadedAssets.contains(handle) ? dynamic_cast<NodeGraphAsset*>(m_LoadedAssets.at(handle).get()) : nullptr)
        {
            NodeGraph& incoming = static_cast<NodeGraphAsset*>(reimportedAsset.get())->Graph;
            if (existing->HasUnsavedEdits)
                existing->DiskGraph = std::move(incoming);
            else
            {
                existing->Graph = std::move(incoming);
                existing->DiskGraph.reset();
                existing->Recompile();
            }
            existing->DiskVersion++;
            return;
        }

        // 3. Overwrite the loaded asset. (If your ECS holds a Ref<Asset> to this, 
        // it will automatically update in the viewport!)
        if (reimportedAsset)
        {
            reimportedAsset->Handle = handle;
            // A texture swapped like the streamer swaps one: materials resolve to the new image's slot (the renderer caches slots by
            // path), the old image leaves once the frames in flight are done with it. (Replaced in place, materials kept sampling the
            // old slot -- a texture edited on disk did not change on screen -- while the image behind it was freed.)
            if (auto* oldTexture = m_LoadedAssets.contains(handle) ? dynamic_cast<Texture2D*>(m_LoadedAssets.at(handle).get()) : nullptr)
            {
                const uint32_t oldSlot = oldTexture->GetDescriptorIndexSlot();
                Renderer::DeferAssetRelease(std::move(m_LoadedAssets.at(handle)));
                Renderer::InvalidateTextureDescriptorSlots({ oldSlot });
            }
            m_LoadedAssets[handle] = reimportedAsset;

            if (metadata.Type == AssetType::Mesh ||
                metadata.Type == AssetType::StaticMesh ||
                metadata.Type == AssetType::MeshSource)
            {
                ImportMeshTextures(reimportedAsset);
                ImportMeshMaterials(reimportedAsset, metadata);
            }
        }

        // 4. Scan and register any new .nanim / .nskel files generated during cooking (they land
        // next to the model: <Model>/Meshes, <Model>/Materials, <Model>/Textures).
        ScanAndRegisterNewAssets(metadata.FilePath.parent_path().parent_path());
        if (reimportedAsset && (metadata.Type == AssetType::Mesh || metadata.Type == AssetType::StaticMesh || metadata.Type == AssetType::MeshSource))
        {
            RereadCookedWith(metadata);
            LinkImportedAssets(reimportedAsset, metadata); // (a clip added in the source is one of the model's from now on)
        }
    }

    void EditorAssetManager::RereadCookedWith(const AssetMetadata& mesh)
    {
        const std::filesystem::path& base = mesh.MeshSettings.MaterialBasePath.empty() ? mesh.FilePath : mesh.MeshSettings.MaterialBasePath;
        std::filesystem::path skeletonPath = base;
        skeletonPath.replace_extension(".nskel");
        const std::string clipPrefix = base.stem().string() + "_";
        const std::string texturePrefix = mesh.SourceFilePath.stem().string() + "_tex_"; // (what MeshImporter names a .glb's own pictures)

        std::vector<AssetHandle> files;
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            if ((metadata.Type == AssetType::Skeleton && metadata.FilePath == skeletonPath) ||
                (metadata.Type == AssetType::AnimationSequence && metadata.FilePath.parent_path() == base.parent_path() &&
                 metadata.FilePath.filename().string().starts_with(clipPrefix)) ||
                (metadata.Type == AssetType::Texture2D && metadata.SourceFilePath.filename().string().starts_with(texturePrefix)))
                files.push_back(handle);
        }
        for (AssetHandle handle : files)
        {
            m_FailedAssets.erase(handle); // (asked for before the first cook wrote it)
            if (m_Loader.IsLoading(handle))
            {
                m_RereadWhenLoaded.insert(handle);
                continue;
            }
            if (!m_LoadedAssets.contains(handle))
                continue;
            const AssetMetadata& metadata = m_AssetRegistry.at(handle);
            if (metadata.Type == AssetType::Texture2D)
            {
                ReimportAsset(handle); // (nothing when the picture is the same)
                continue;
            }
            const std::filesystem::path path = Project::GetActiveAssetDirectory() / metadata.FilePath;
            std::error_code error;
            if (!std::filesystem::exists(path, error))
                continue; // a clip the source no longer has: what plays it keeps it
            if (Ref<Asset> read = AssetImporter::ImportAsset(handle, metadata))
            {
                read->Handle = handle;
                m_LoadedAssets[handle] = std::move(read);
                m_LastKnownSourceHash[handle] = Utility::calcul_hash_streaming(path.string());
            }
        }
    }

    void EditorAssetManager::SetAudioImportSettings(AssetHandle handle, const AudioImportSettings& settings)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (m_ReadOnly || found == m_AssetRegistry.end() || found->second.Type != AssetType::AudioClip)
            return;
        if (found->second.AudioSettings.LoadType == settings.LoadType)
            return;
        found->second.AudioSettings.LoadType = settings.LoadType; // (its sound settings kept)
        SerializeAssetRegistry();
        ReimportAsset(handle, true);
    }

    void EditorAssetManager::SetSoundSettings(AssetHandle handle, const NoxAudio::AudioSoundSettings& settings)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (m_ReadOnly || found == m_AssetRegistry.end() || (found->second.Type != AssetType::AudioClip && found->second.Type != AssetType::AudioGraph) ||
            found->second.AudioSettings.Sound == settings)
            return;
        found->second.AudioSettings.Sound = settings;
        SerializeAssetRegistry(); // (read when a sound starts: nothing to reload)
    }

    void EditorAssetManager::SetAcousticMaterial(AssetHandle handle, NoxAudio::AcousticMaterial material)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (m_ReadOnly || found == m_AssetRegistry.end() || found->second.Type != AssetType::Material || found->second.AudioSettings.Acoustic == material)
            return;
        found->second.AudioSettings.Acoustic = material;
        SerializeAssetRegistry();
    }

    void EditorAssetManager::SetPhysicalSurface(AssetHandle handle, const std::string& surface)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (m_ReadOnly || found == m_AssetRegistry.end() || found->second.Type != AssetType::Material || found->second.PhysicalSurface == surface)
            return;
        found->second.PhysicalSurface = surface;
        SerializeAssetRegistry();
    }

    namespace
    {
        std::atomic<uint32_t> s_SkeletonSocketsVersion{ 1 };
    }

    uint32_t SkeletonSocketsVersion() { return s_SkeletonSocketsVersion.load(std::memory_order_relaxed); }
    void BumpSkeletonSocketsVersion() { s_SkeletonSocketsVersion.fetch_add(1, std::memory_order_relaxed); }

    void EditorAssetManager::SetMeshMaterialSlots(AssetHandle handle, std::vector<AssetHandle> slots)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (m_ReadOnly || found == m_AssetRegistry.end() || (found->second.Type != AssetType::Mesh && found->second.Type != AssetType::StaticMesh))
            return;
        for (AssetHandle& slot : slots)
        {
            if (slot != 0 && GetMetadata(slot).Type != AssetType::Material)
                slot = 0;
        }
        while (!slots.empty() && slots.back() == 0)
            slots.pop_back();
        if (found->second.MaterialSlots == slots)
            return;
        found->second.MaterialSlots = std::move(slots);
        m_RegistryDirty = true; // (written by Update, once a second at most)
        // The loaded mesh takes the slots at once (the scenes then register the entities drawing it again: Scene::RefreshMeshEntities).
        if (const auto loaded = m_LoadedAssets.find(handle); loaded != m_LoadedAssets.end() && loaded->second)
            ImportMeshMaterials(loaded->second, found->second);
    }

    void EditorAssetManager::SetSkeletonSockets(AssetHandle handle, std::vector<SkeletonSocket> sockets)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (m_ReadOnly || found == m_AssetRegistry.end() || found->second.Type != AssetType::Skeleton)
            return;
        found->second.Sockets = std::move(sockets);
        BumpSkeletonSocketsVersion();
        m_RegistryDirty = true; // (written by Update, once a second at most: a socket's offset changes on every step of a drag)
    }

    namespace
    {
        bool SameSockets(const std::vector<SkeletonSocket>& a, const std::vector<SkeletonSocket>& b)
        {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
            {
                if (a[i].Name != b[i].Name || a[i].Bone != b[i].Bone || a[i].Offset != b[i].Offset || a[i].RotationOffset != b[i].RotationOffset ||
                    a[i].Scale != b[i].Scale)
                    return false;
            }
            return true;
        }
    }

    void EditorAssetManager::HoldSavedEdits(AssetHandle handle)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (m_ReadOnly || found == m_AssetRegistry.end())
            return;
        if (const auto held = m_SavedEdits.find(handle); held != m_SavedEdits.end())
        {
            ++held->second.Holders; // (another window of the same entry: it sees the same unsaved edits)
            return;
        }
        m_SavedEdits[handle] = { found->second.MaterialSlots, found->second.Sockets, 1 };
    }

    void EditorAssetManager::ReleaseHeldEdits(AssetHandle handle)
    {
        const auto held = m_SavedEdits.find(handle);
        if (held == m_SavedEdits.end())
            return;
        if (held->second.Holders > 1)
        {
            --held->second.Holders;
            return;
        }
        const bool changed = HasUnsavedEdits(handle);
        m_SavedEdits.erase(held);
        if (changed)
            m_RegistryDirty = true; // (the edits nobody saved nor reverted are the entry's values now)
    }

    uint32_t EditorAssetManager::HeldEditHolders(AssetHandle handle) const
    {
        const auto held = m_SavedEdits.find(handle);
        return held == m_SavedEdits.end() ? 0u : held->second.Holders;
    }

    bool EditorAssetManager::HasUnsavedEdits(AssetHandle handle) const
    {
        const auto held = m_SavedEdits.find(handle);
        const auto found = m_AssetRegistry.find(handle);
        if (held == m_SavedEdits.end() || found == m_AssetRegistry.end())
            return false;
        return held->second.MaterialSlots != found->second.MaterialSlots || !SameSockets(held->second.Sockets, found->second.Sockets);
    }

    void EditorAssetManager::SaveHeldEdits(AssetHandle handle)
    {
        const auto held = m_SavedEdits.find(handle);
        const auto found = m_AssetRegistry.find(handle);
        if (held == m_SavedEdits.end() || found == m_AssetRegistry.end() || !HasUnsavedEdits(handle))
            return; // (nothing to write)
        held->second.MaterialSlots = found->second.MaterialSlots; // (the saved values are the current ones from now on)
        held->second.Sockets = found->second.Sockets;
        SerializeAssetRegistry(); // (now: Save writes at once, as a saved file is on disk when the toast says so)
        m_RegistryDirty = false;
        m_RegistryWritten = std::chrono::steady_clock::now();
    }

    void EditorAssetManager::RevertHeldEdits(AssetHandle handle)
    {
        const auto held = m_SavedEdits.find(handle);
        const auto found = m_AssetRegistry.find(handle);
        if (held == m_SavedEdits.end() || found == m_AssetRegistry.end())
            return;
        const SavedEdits saved = held->second; // (a copy: the setters below leave the hold as it is)
        if (found->second.Type == AssetType::Skeleton)
        {
            if (!SameSockets(found->second.Sockets, saved.Sockets))
                SetSkeletonSockets(handle, saved.Sockets);
        }
        else
            SetMeshMaterialSlots(handle, saved.MaterialSlots);
    }

    AssetMetadata EditorAssetManager::EntryToWrite(AssetHandle handle, const AssetMetadata& metadata) const
    {
        AssetMetadata written = metadata;
        if (const auto held = m_SavedEdits.find(handle); held != m_SavedEdits.end())
        {
            written.MaterialSlots = held->second.MaterialSlots;
            written.Sockets = held->second.Sockets;
        }
        return written;
    }

    void EditorAssetManager::SetTextureFilter(AssetHandle handle, TextureFilter filter)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (m_ReadOnly || found == m_AssetRegistry.end() || found->second.Type != AssetType::Texture2D || found->second.TextureSpec.filter == filter)
            return;
        found->second.TextureSpec.filter = filter;
        SerializeAssetRegistry();
        Renderer::OnTextureSettingsChanged(); // (the materials and voxel worlds sample it with the new filter from the next frame)
    }

    void EditorAssetManager::SetTexturePixelArt(AssetHandle handle, bool pixelArt)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (m_ReadOnly || found == m_AssetRegistry.end() || found->second.Type != AssetType::Texture2D || found->second.TextureSpec.pixelArt == pixelArt)
            return;
        TextureSpecification& spec = found->second.TextureSpec;
        const bool defaultFilter = spec.filter == spec.DefaultFilter();
        spec.pixelArt = pixelArt;
        if (defaultFilter)
            spec.filter = spec.DefaultFilter();
        SerializeAssetRegistry();
        ReimportAsset(handle, true);
        Renderer::OnTextureSettingsChanged();
    }

    void EditorAssetManager::OnAssetModifiedOnDisk(const std::filesystem::path& absolutePath)
    {
        // Runs on the watcher thread: only queue the path, Update() matches it against the registry.
        if (absolutePath.extension() == ".nsmesh" || absolutePath.extension() == ".nmesh")
            return;

        std::lock_guard<std::mutex> lock(m_ReimportMutex);
        m_PendingModifiedPaths.push_back(absolutePath);
    }

    void EditorAssetManager::ImportAsset(const std::filesystem::path& sourcePath, const std::filesystem::path& destPath, AssetType targetType, const MeshImportSettings& meshSettings)
    {
        AssetMetadata metadata;
        metadata.FilePath = destPath.empty() ? sourcePath : destPath;
        metadata.SourceFilePath = sourcePath;
        metadata.MeshSettings = meshSettings;

        // If a target type was provided (e.g. from a UI menu), use it.
        // Otherwise, fall back to whatever the file extension is.
        metadata.Type = (targetType != AssetType::None) ? targetType : GetAssetTypeFromExtension(sourcePath.extension());
        if (metadata.Type == AssetType::None)
        {
            NOX_CORE_ERROR("EditorAssetManager::ImportAsset - could not determine the asset type of '{}' from its extension", sourcePath.string());
            return;
        }

        if (destPath.empty() && metadata.Type == AssetType::MeshSource)
            metadata.FilePath = GeneratedAssetPath(sourcePath, "Meshes", ".nmesh");

        if (metadata.Type == AssetType::Texture2D && destPath.empty() &&
            sourcePath.extension() != ".ntex" && sourcePath.extension() != ".ktx2")
        {
            metadata.FilePath = GeneratedAssetPath(sourcePath, "Textures", ".ntex");
        }

        // Registered now; cooked and loaded in the background (a model's textures, materials, skeleton and clips are
        // registered when it is published).
        const AssetHandle handle = RegisterAsset(metadata);
        SerializeAssetRegistry();
        if (AssetLoader::IsStreamable(metadata.Type))
            RequestAsset(handle);
    }

    EditorAssetManager::ImportProgress EditorAssetManager::GetImportProgress() const
    {
        ImportProgress progress;
        for (const PendingSplitImport& pending : m_PendingSplitImports)
        {
            ++progress.Imports;
            progress.Total += pending.Total->load();
            progress.Done += pending.Done->load();
        }
        return progress;
    }

    bool EditorAssetManager::IsCookingImport(const std::filesystem::path& sourcePath) const
    {
        const std::string wanted = sourcePath.lexically_normal().generic_string();
        return std::any_of(m_PendingSplitImports.begin(), m_PendingSplitImports.end(), [&](const PendingSplitImport& pending)
        {
            return pending.MaterialBase.SourceFilePath.lexically_normal().generic_string() == wanted;
        });
    }

    void EditorAssetManager::NoteSourceWritten(AssetHandle handle)
    {
        if (m_ReadOnly || !IsAssetHandleValid(handle) || m_MemoryAssets.contains(handle))
            return;
        const std::filesystem::path sourcePath = Project::GetActiveAssetDirectory() / GetMetadata(handle).SourceFilePath;
        std::error_code error;
        if (std::filesystem::exists(sourcePath, error))
            m_LastKnownSourceHash[handle] = Utility::calcul_hash_streaming(sourcePath.string()); // (ReimportAsset compares against it)
    }

    void EditorAssetManager::PublishSplitImports()
    {
        bool registryChanged = false;
        for (auto it = m_PendingSplitImports.begin(); it != m_PendingSplitImports.end();)
        {
            if (!it->Job.IsReady())
            {
                ++it;
                continue;
            }

            const std::vector<MeshImporter::SplitMesh> meshes = it->Job.Get();
            std::unordered_map<int32_t, AssetHandle> handleOfMesh;
            for (const MeshImporter::SplitMesh& mesh : meshes)
            {
                const AssetType meshType = it->Skinned ? AssetType::Mesh : AssetType::StaticMesh;
                // Imported before (the dialog again): the same asset with the new settings, reloaded from the fresh cook.
                if (const AssetHandle existing = FindHandleByPath(mesh.FilePath, meshType); existing != 0)
                {
                    AssetMetadata& entry = m_AssetRegistry.at(existing);
                    entry.SourceFilePath = it->MaterialBase.SourceFilePath;
                    entry.MeshSettings.SourceMeshIndex = mesh.MeshIndex;
                    entry.MeshSettings.MaterialBasePath = it->MaterialBase.FilePath;
                    entry.MeshSettings.ImportScale = it->MaterialBase.MeshSettings.ImportScale;
                    entry.MeshSettings.VoxelOrigin = it->MaterialBase.MeshSettings.VoxelOrigin;
                    entry.MeshSettings.VoxelMergeFaces = it->MaterialBase.MeshSettings.VoxelMergeFaces;
                    entry.MeshSettings.VoxelEmissionScale = it->MaterialBase.MeshSettings.VoxelEmissionScale;
                    handleOfMesh[mesh.MeshIndex] = existing;
                    registryChanged = true;
                    if (m_LoadedAssets.contains(existing))
                        ReimportAsset(existing, true);
                    continue;
                }
                AssetMetadata metadata;
                metadata.Type = meshType;
                metadata.FilePath = mesh.FilePath;
                metadata.SourceFilePath = it->MaterialBase.SourceFilePath;
                metadata.MeshSettings.ImportStaticMeshes = !it->Skinned;
                metadata.MeshSettings.ImportSkeletalMeshes = it->Skinned;
                metadata.MeshSettings.ImportAnimations = false;
                metadata.MeshSettings.SourceMeshIndex = mesh.MeshIndex;
                metadata.MeshSettings.MaterialBasePath = it->MaterialBase.FilePath;
                metadata.MeshSettings.ImportScale = it->MaterialBase.MeshSettings.ImportScale;
                metadata.MeshSettings.VoxelOrigin = it->MaterialBase.MeshSettings.VoxelOrigin;
                metadata.MeshSettings.VoxelMergeFaces = it->MaterialBase.MeshSettings.VoxelMergeFaces;
                metadata.MeshSettings.VoxelEmissionScale = it->MaterialBase.MeshSettings.VoxelEmissionScale;
                handleOfMesh[mesh.MeshIndex] = RegisterAsset(metadata);
                registryChanged = true;
            }
            // The job also wrote the shared .nmat files and the clips (they are not registered by loading a mesh that was
            // cooked here).
            ScanAndRegisterNewAssets(it->MaterialBase.FilePath.parent_path().parent_path());
            if (it->Group)
            {
                LevelGroup& group = *it->Group;
                ModelInstance::LevelDescription& level = group.Level;
                if (!group.HasStructure && it->Level)
                {
                    group.HasStructure = true;
                    level.Name = it->MaterialBase.SourceFilePath.stem().string();
                    level.Scale = it->MaterialBase.MeshSettings.ImportScale;
                    level.Nodes = it->Level->Nodes;
                    level.Lights = it->Level->Lights;
                    level.Cameras = it->Level->Cameras;
                }
                if (it->SkeletalAsset != 0)
                    level.SkeletalAsset = it->SkeletalAsset;
                // Static and skinned meshes are entries of one glTF mesh list, so one map holds both kinds.
                for (const MeshImporter::SplitMesh& mesh : meshes)
                {
                    auto handle = handleOfMesh.find(mesh.MeshIndex);
                    if (handle != handleOfMesh.end())
                        level.MeshAssets[mesh.MeshIndex] = handle->second;
                }
                if (it->Level)
                {
                    for (const MeshImporter::SplitLevel::Clip& clip : it->Level->Clips)
                    {
                        const AssetHandle handle = FindHandleByPath(clip.FilePath, AssetType::AnimationSequence);
                        if (handle != 0)
                            level.Clips.push_back({ handle, clip.Nodes });
                    }
                }
                if (--group.Remaining == 0)
                    m_FinishedLevelImports.push_back(std::move(level));
            }

            NOX_CORE_INFO("[EditorAssetManager] Registered {} {} mesh assets cooked from {}", meshes.size(), it->Skinned ? "skeletal" : "static", it->MaterialBase.SourceFilePath.generic_string());
            it = m_PendingSplitImports.erase(it);
        }
        if (registryChanged)
            m_RegistryDirty = true; // written by Update(), not per load
    }

    bool EditorAssetManager::ImportModel(const std::filesystem::path& sourcePath, const std::filesystem::path& destPath, const MeshImportSettings& settings)
    {
        const MeshImporter::GltfContent content = MeshImporter::InspectGltf(Project::GetActiveAssetDirectory() / sourcePath);
        // Geometry Only: skinned meshes count as static ones (and there is no skeleton).
        const bool skinnedAsStatic = !settings.ImportSkinWeights && settings.ImportSkeletalMeshes && content.HasSkinnedMeshes;
        const bool skeletal = settings.ImportSkeletalMeshes && settings.ImportSkinWeights && content.HasSkinnedMeshes;
        // Import Into Level places every mesh node, so it needs the static meshes as per-mesh assets whatever the toggles say.
        const bool intoLevel = settings.ImportIntoLevel;
        const bool statics = (settings.ImportStaticMeshes && content.HasStaticMeshes) || skinnedAsStatic || (intoLevel && content.HasStaticMeshes);
        if (!skeletal && !statics)
        {
            NOX_CORE_WARN("[EditorAssetManager] Nothing to import from {} with these settings (skinned meshes: {}, static meshes: {})",
                          sourcePath.generic_string(), content.HasSkinnedMeshes, content.HasStaticMeshes);
            return false;
        }

        auto registerAsset = [&](AssetType type, const char* extension, const MeshImportSettings& assetSettings) -> AssetHandle
        {
            AssetMetadata metadata;
            metadata.Type = type;
            metadata.FilePath = destPath;
            metadata.FilePath.replace_extension(extension);
            metadata.SourceFilePath = sourcePath;
            metadata.MeshSettings = assetSettings;
            // Imported before (the dialog again, other settings -- a .vox's voxel size, a glTF's scale): the same asset, cooked again
            // with the new settings. A second entry for the file would keep using the old cook (its source did not change).
            if (const AssetHandle existing = FindHandleByPath(metadata.FilePath, type); existing != 0)
            {
                AssetMetadata& entry = m_AssetRegistry.at(existing);
                entry.SourceFilePath = sourcePath;
                entry.MeshSettings = assetSettings;
                SerializeAssetRegistry();
                if (m_LoadedAssets.contains(existing))
                    ReimportAsset(existing, true); // deletes the cook, cooks again, swaps the loaded asset
                else
                {
                    std::error_code error;
                    const std::filesystem::path cooked = Project::GetActiveAssetDirectory() / metadata.FilePath;
                    std::filesystem::remove(cooked, error);
                    std::filesystem::remove(cooked.string() + ".hash", error);
                    RequestAsset(existing);
                }
                return existing;
            }
            const AssetHandle handle = RegisterAsset(metadata);
            SerializeAssetRegistry();
            RequestAsset(handle);
            return handle;
        };

        // Do Not Combine (Unreal): every mesh of that kind is an asset of its own -- import the meshes, drag them in. No
        // whole-file asset. Cooked in one background job, registered when it is done. `materialBase` only names the shared
        // .nmat files (and, for skinned meshes, the skeleton and clips written next to them). With `intoLevel` the job also
        // hands back the file's node structure, and the finished import places it in the level (ConsumeLevelImports).
        auto startSplit = [&](AssetType type, const char* extension, const MeshImportSettings& assetSettings, bool skinnedMeshes,
                              const std::shared_ptr<LevelGroup>& levelGroup, AssetHandle skeletalAsset)
        {
            AssetMetadata materialBase;
            materialBase.Type = type;
            materialBase.FilePath = destPath;
            materialBase.FilePath.replace_extension(extension);
            materialBase.SourceFilePath = sourcePath;
            materialBase.MeshSettings = assetSettings;
            const std::filesystem::path directory = destPath.parent_path();
            auto total = std::make_shared<std::atomic<uint32_t>>(0);
            auto done = std::make_shared<std::atomic<uint32_t>>(0);
            auto level = std::make_shared<MeshImporter::SplitLevel>();
            const bool placeInLevel = levelGroup != nullptr;
            if (levelGroup)
                ++levelGroup->Remaining;
            PendingSplitImport pending;
            pending.Job = NoxTasks::JobSystem::Get().Async("Cook Split Meshes", NoxTasks::JobPriority::Background,
                [assetDirectory = Project::GetActiveAssetDirectory(), materialBase, directory, skinnedMeshes, total, done, level, placeInLevel](const NoxTasks::CancellationToken&)
                {
                    return MeshImporter::CookSplitMeshes(assetDirectory, materialBase, directory, skinnedMeshes, total.get(), done.get(),
                                                         placeInLevel ? level.get() : nullptr);
                });
            pending.MaterialBase = materialBase;
            pending.Total = total;
            pending.Done = done;
            pending.Skinned = skinnedMeshes;
            pending.Group = levelGroup;
            pending.Level = level;
            pending.SkeletalAsset = skeletalAsset;
            m_PendingSplitImports.push_back(std::move(pending));
        };

        // Clips are cooked by one of the two, so recooking never has both write the same files.
        const auto levelGroup = intoLevel ? std::make_shared<LevelGroup>() : std::shared_ptr<LevelGroup>();
        AssetHandle skeletalAsset = 0;
        if (skeletal)
        {
            MeshImportSettings skeletalSettings = settings;
            skeletalSettings.ImportStaticMeshes = false;
            // One skinned mesh is just the asset itself; several become one asset each, sharing the skeleton and clips.
            if (settings.SkeletalCombine == MeshCombineMode::DoNotCombine && content.SkinnedMeshCount >= 2)
                startSplit(AssetType::Mesh, ".nmesh", skeletalSettings, true, levelGroup, 0);
            else
                skeletalAsset = registerAsset(AssetType::Mesh, ".nmesh", skeletalSettings);
        }
        // A file with only skinned meshes still needs the level job (the file's nodes, lights and cameras) when it is placed
        // as a level and the whole-file skeletal asset is what the skinned nodes use.
        const bool levelOnly = intoLevel && !statics && skeletalAsset != 0;
        if (statics || levelOnly)
        {
            MeshImportSettings staticSettings = settings;
            staticSettings.ImportSkeletalMeshes = false;
            if (skinnedAsStatic)
                staticSettings.ImportStaticMeshes = true; // the skinned meshes are what it holds
            // Clips are split by what they move (MeshImporter::CharacterNodes): the skeleton's go with the skeletal asset, the other
            // nodes' (a door, a fan next to the character) with the static meshes or the level.
            staticSettings.ImportAnimations = settings.ImportAnimations;

            if (settings.StaticCombine != MeshCombineMode::DoNotCombine && !intoLevel)
                registerAsset(AssetType::StaticMesh, ".nsmesh", staticSettings);
            else
                startSplit(AssetType::StaticMesh, ".nsmesh", staticSettings, false, levelGroup, skeletalAsset);
        }
        return true;
    }

    void EditorAssetManager::ImportMeshTextures(const Ref<Asset>& meshAsset)
    {
        const std::vector<MaterialData>* materials = nullptr;
        const std::vector<std::vector<MaterialVariantMapping>>* variants = nullptr;
        if (meshAsset->GetType() == AssetType::Mesh)
        {
            materials = &static_cast<Mesh*>(meshAsset.get())->GetMaterials();
            variants = &static_cast<Mesh*>(meshAsset.get())->GetMaterialVariants();
        }
        else if (meshAsset->GetType() == AssetType::StaticMesh)
        {
            materials = &static_cast<StaticMesh*>(meshAsset.get())->GetMaterials();
            variants = &static_cast<StaticMesh*>(meshAsset.get())->GetMaterialVariants();
        }

        if (!materials)
            return;

        // Bistro: 254 materials x 6 slots = 1524 paths, all usually already imported. Checking each
        // with std::filesystem::relative + a linear registry scan measured 2.1s per load. Index the
        // registry once, resolve paths lexically, and handle each distinct path only once.
        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
        // (Registered textures are found through m_HandleByPath, which every registration keeps current.)
        std::unordered_set<std::string> processedPaths;
        std::vector<AssetHandle> texturesNeedingRecook;
        bool registryChanged = false;

        auto importTexture = [&](const std::string& texturePath, bool sRGB, TextureCompression compression = TextureCompression::Default)
        {
            if (texturePath.empty() || !processedPaths.insert(texturePath).second)
                return;

            std::filesystem::path sourcePath(texturePath);
            std::filesystem::path relativePath;
            if (sourcePath.is_absolute())
            {
                relativePath = sourcePath.lexically_normal().lexically_relative(assetDirectory.lexically_normal());
                if (relativePath.empty() || *relativePath.begin() == "..")
                {
                    std::error_code ec;
                    relativePath = std::filesystem::relative(sourcePath, assetDirectory, ec);
                    if (ec)
                        return;
                }
            }
            else
            {
                relativePath = sourcePath;
            }

            std::filesystem::path cookedPath = GeneratedAssetPath(relativePath, "Textures", ".ntex");

            AssetHandle registered = FindHandleByPath(cookedPath, AssetType::Texture2D);
            if (registered == 0)
                registered = FindHandleByPath(relativePath, AssetType::Texture2D);
            if (registered != 0)
            {
                AssetMetadata& metadata = m_AssetRegistry.at(registered);
                // Registered as its own source although it is what the picture was cooked into (found on disk before the model named the
                // picture): a changed picture would never be read. The picture is its source.
                const bool ownSource = !m_ReadOnly && metadata.SourceFilePath.lexically_normal() == metadata.FilePath.lexically_normal() &&
                                       metadata.FilePath.extension() == ".ntex" && relativePath.extension() != ".ntex" &&
                                       std::filesystem::exists(assetDirectory / relativePath);
                if (ownSource)
                {
                    metadata.SourceFilePath = relativePath;
                    IndexPath(registered, metadata);
                    texturesNeedingRecook.push_back(registered);
                    registryChanged = true;
                }
                const nri::ImageFormat expectedFormat = sRGB ? NRI_FORMAT_SRGBA8 : NRI_FORMAT_RGBA8;
                // (Read-only: the cooked texture is taken as it is; correcting it means cooking again.) A normal map registered
                // before compression settings existed becomes BC5 here, once; a compression chosen by hand otherwise stays.
                // (A picture taken out of the model keeps its number, not its content: one that was the normal map before the model
                // was exported again is color data now.)
                const bool extracted = relativePath.filename().string().find("_tex_") != std::string::npos;
                const bool compressionChanges =
                    (compression == TextureCompression::Normalmap && metadata.TextureSpec.compression == TextureCompression::Default) ||
                    (extracted && compression == TextureCompression::Default && metadata.TextureSpec.compression == TextureCompression::Normalmap);
                if ((metadata.TextureSpec.format != expectedFormat || compressionChanges) && !m_ReadOnly)
                {
                    metadata.TextureSpec.format = expectedFormat;
                    if (compressionChanges)
                        metadata.TextureSpec.compression = compression;
                    if (!ownSource)
                        texturesNeedingRecook.push_back(registered);
                    registryChanged = true;
                }
                return;
            }

            std::filesystem::path fullSourcePath =
                Project::GetActiveAssetDirectory() / relativePath;
            if (!std::filesystem::exists(fullSourcePath))
            {
                // Donut/RTXPT searches for a same-name DDS whenever an uncompressed glTF image is absent.
                // Do this here too so already-cooked meshes/materials repair themselves when linked, without
                // requiring hand edits to the registry or every existing .nmat file.
                std::filesystem::path ddsRelativePath = relativePath;
                ddsRelativePath.replace_extension(".dds");
                const std::filesystem::path ddsSourcePath = Project::GetActiveAssetDirectory() / ddsRelativePath;
                if (!std::filesystem::exists(ddsSourcePath))
                    return;

                relativePath = std::move(ddsRelativePath);
                fullSourcePath = ddsSourcePath;
                cookedPath = GeneratedAssetPath(relativePath, "Textures", ".ntex");
            }

            // Registered only: it is cooked and loaded in the background when a material first requests it.
            TextureSpecification spec;
            spec.format = sRGB ? NRI_FORMAT_SRGBA8 : NRI_FORMAT_RGBA8;
            spec.compression = compression;
            const AssetHandle newHandle = RegisterAsset(TextureMetadata(relativePath, spec, {}));
            registryChanged = true;

        };

        auto importMaterialTextures = [&](const MaterialData& material)
        {
            importTexture(material.BaseColorTexturePath, true);
            // In the legacy specular-glossiness workflow this slot contains sRGB specular color
            // in RGB and linear glossiness in alpha. An sRGB image view decodes RGB only, which is
            // exactly what KHR_materials_pbrSpecularGlossiness requires.
            importTexture(material.MetallicRoughnessTexturePath, material.Workflow == 1.0f);
            importTexture(material.NormalTexturePath, false, TextureCompression::Normalmap);
            importTexture(material.OcclusionTexturePath, false);
            importTexture(material.EmissiveTexturePath, true);
            importTexture(material.TransmissionTexturePath, false);
            for (const MaterialLobeTextureSlot& slot : MaterialLobeTextures)
                importTexture((material.*slot.Member).Path, slot.SRGB, slot.NormalMap ? TextureCompression::Normalmap : TextureCompression::Default);
        };
        for (const MaterialData& material : *materials)
            importMaterialTextures(material);
        // The variants' materials name textures the submeshes' own may not (MaterialsVariantsShoe: each variant's base color).
        for (const std::vector<MaterialVariantMapping>& mappings : *variants)
            for (const MaterialVariantMapping& mapping : mappings)
                importMaterialTextures(mapping.Material);

        if (registryChanged)
            m_RegistryDirty = true; // written by Update(), not per load

        // Import settings are part of the cooked texture. A content hash cannot detect a color-space
        // correction, so explicitly force a recook for already loaded textures whose role changed.
        for (AssetHandle handle : texturesNeedingRecook)
        {
            if (m_LoadedAssets.contains(handle))
            {
                ReimportAsset(handle, true);
                continue;
            }

            // An unloaded texture will be cooked on demand. Remove only its derived cache so the
            // corrected registry format is used when that happens; the source asset is untouched.
            const AssetMetadata& metadata = m_AssetRegistry.at(handle);
            const std::filesystem::path cookedPath = Project::GetActiveAssetDirectory() / metadata.FilePath;
            std::error_code ec;
            std::filesystem::remove(cookedPath, ec);
            std::filesystem::remove(cookedPath.string() + ".hash", ec);
        }
    }

    void EditorAssetManager::ImportMeshMaterials(const Ref<Asset>& meshAsset, const AssetMetadata& meshMetadata)
    {
        const std::vector<MaterialData>* materials = nullptr;
        const std::vector<std::vector<MaterialVariantMapping>>* variants = nullptr;
        std::vector<AssetHandle> materialAssets;

        if (meshAsset->GetType() == AssetType::Mesh)
        {
            auto* mesh = static_cast<Mesh*>(meshAsset.get());
            materials = &mesh->GetMaterials();
            variants = &mesh->GetMaterialVariants();
        }
        else if (meshAsset->GetType() == AssetType::StaticMesh)
        {
            auto* mesh = static_cast<StaticMesh*>(meshAsset.get());
            materials = &mesh->GetMaterials();
            variants = &mesh->GetMaterialVariants();
        }

        if (!materials)
            return;

        materialAssets.reserve(materials->size());

        // Materials come per primitive (Bistro: 2909 entries, 254 unique), so the same .nmat repeats many
        // times; a material is found through m_HandleByPath (kept current by every registration).

        bool registryChanged = false;
        // Per primitive, but each .nmat is checked on disk once (a check per entry cost Bistro ~2909 file system calls).
        std::unordered_set<std::string> checkedPaths;
        const std::filesystem::path materialBase = meshMetadata.MeshSettings.MaterialBasePath.empty() ? meshMetadata.FilePath : meshMetadata.MeshSettings.MaterialBasePath;
        // The .nmat of one material (0 when there is none to use).
        auto resolve = [&](const MaterialData& material, size_t index) -> AssetHandle
        {
            const std::filesystem::path materialPath = MeshImporter::MaterialAssetPath(materialBase, material, index);

            const std::string materialKey = materialPath.lexically_normal().generic_string();
            AssetHandle materialHandle = FindHandleByPath(materialPath, AssetType::Material);

            // Where the material is now: a renamed or moved one is found by its former path (FormerPaths) and lives elsewhere.
            const auto materialEntry = materialHandle != 0 ? m_AssetRegistry.find(materialHandle) : m_AssetRegistry.end();
            const auto fullMaterialPath = Project::GetActiveAssetDirectory() /
                                          (materialEntry != m_AssetRegistry.end() ? materialEntry->second.FilePath : materialPath);
            if (materialHandle == 0 || (checkedPaths.insert(materialKey).second && !VFS::Exists(fullMaterialPath)))
            {
                // Read-only: a material file that is not there leaves the slot to the mesh's embedded material.
                if (m_ReadOnly)
                    return AssetHandle(0);
                // The cook writes the .nmat files (MeshImporter::CookMesh); one deleted since is written again here.
                if (!std::filesystem::exists(fullMaterialPath) && !MaterialSerializer::Serialize(fullMaterialPath, material))
                    return AssetHandle(0);

                if (materialHandle != 0)
                {
                    ReimportAsset(materialHandle);
                }
                else
                {
                    // Registered only: entities request (and load) the materials they draw with.
                    AssetMetadata metadata;
                    metadata.FilePath = materialPath;
                    metadata.SourceFilePath = materialPath;
                    metadata.Type = AssetType::Material;
                    materialHandle = RegisterAsset(metadata);
                    registryChanged = true;
                }
            }
            return materialHandle;
        };

        // The material slots set on the asset (the Mesh window, AssetMetadata::MaterialSlots) replace the imported .nmat of their submesh.
        std::vector<AssetHandle> importedAssets;
        importedAssets.reserve(materials->size());
        bool slotsApplied = false;
        for (size_t index = 0; index < materials->size(); ++index)
        {
            const AssetHandle handle = resolve((*materials)[index], index);
            // Read-only keeps the slot (0: the embedded material); a material that could not be written leaves it out, as before.
            if (handle != 0 || m_ReadOnly)
            {
                importedAssets.push_back(handle);
                AssetHandle chosen = handle;
                if (index < meshMetadata.MaterialSlots.size() && meshMetadata.MaterialSlots[index] != 0)
                {
                    const auto slot = m_AssetRegistry.find(meshMetadata.MaterialSlots[index]);
                    if (slot != m_AssetRegistry.end() && slot->second.Type == AssetType::Material)
                    {
                        chosen = slot->first;
                        slotsApplied = true;
                    }
                }
                materialAssets.push_back(chosen);
            }
        }
        // (Without a slot set the two lists are the same: the second is kept only when they differ.)
        if (!slotsApplied)
            importedAssets.clear();

        // The materials of the variants, per submesh and mapping (0 where none could be found: the slot keeps its own material).
        std::vector<std::vector<AssetHandle>> variantAssets(variants ? variants->size() : 0);
        for (size_t submesh = 0; submesh < variantAssets.size(); ++submesh)
        {
            for (const MaterialVariantMapping& mapping : (*variants)[submesh])
                variantAssets[submesh].push_back(resolve(mapping.Material, submesh));
        }

        if (registryChanged)
            m_RegistryDirty = true; // written by Update(), not per load

        if (meshAsset->GetType() == AssetType::Mesh)
        {
            static_cast<Mesh*>(meshAsset.get())->SetMaterialAssets(std::move(materialAssets), std::move(importedAssets));
            static_cast<Mesh*>(meshAsset.get())->SetVariantMaterialAssets(std::move(variantAssets));
        }
        else
        {
            static_cast<StaticMesh*>(meshAsset.get())->SetMaterialAssets(std::move(materialAssets), std::move(importedAssets));
            static_cast<StaticMesh*>(meshAsset.get())->SetVariantMaterialAssets(std::move(variantAssets));
        }
    }
    
    void EditorAssetManager::ImportAsset(const std::filesystem::path& sourcePath, const TextureSpecification& spec, const std::filesystem::path& destPath)
    {
        // Registered only: the texture is cooked and loaded in the background when something first requests it.
        RegisterAsset(TextureMetadata(sourcePath, spec, destPath));
        SerializeAssetRegistry();
    }

    AssetMetadata EditorAssetManager::TextureMetadata(const std::filesystem::path& sourcePath, const TextureSpecification& spec, const std::filesystem::path& destPath)
    {
        AssetMetadata metadata;
        if (!destPath.empty())
            metadata.FilePath = destPath;
        else if (sourcePath.extension() == ".ntex" || sourcePath.extension() == ".ktx2")
            metadata.FilePath = sourcePath;
        else
            metadata.FilePath = GeneratedAssetPath(sourcePath, "Textures", ".ntex");
        metadata.SourceFilePath = sourcePath;
        metadata.Type = AssetType::Texture2D;
        metadata.TextureSpec = spec;
        return metadata;
    }

    void EditorAssetManager::IndexPath(AssetHandle handle, const AssetMetadata& metadata)
    {
        if (!metadata.FilePath.empty())
            m_HandleByPath[metadata.FilePath.lexically_normal().generic_string()] = handle;
        if (!metadata.SourceFilePath.empty())
            m_HandleByPath[metadata.SourceFilePath.lexically_normal().generic_string()] = handle;
        // Former paths only where nothing else lives now.
        for (const std::filesystem::path& former : metadata.FormerPaths)
            m_HandleByPath.try_emplace(former.lexically_normal().generic_string(), handle);
    }

    AssetHandle EditorAssetManager::FindHandleByPath(const std::filesystem::path& path, AssetType type) const
    {
        const auto found = m_HandleByPath.find(path.lexically_normal().generic_string());
        if (found == m_HandleByPath.end())
            return 0;
        const auto entry = m_AssetRegistry.find(found->second);
        return entry != m_AssetRegistry.end() && entry->second.Type == type ? found->second : AssetHandle(0);
    }

    AssetHandle EditorAssetManager::HandleForPath(const std::filesystem::path& relativePath)
    {
        const std::string key = relativePath.lexically_normal().generic_string();
        const uint64_t hash = Hash::compute(key, 0x4e6f78417373ull); // ("NoxAss")
        return AssetHandle(hash != 0 ? hash : 1);
    }

    AssetHandle EditorAssetManager::ResolvePath(const std::filesystem::path& path, AssetType type)
    {
        if (const AssetHandle found = FindHandleByPath(path, type))
            return found;
        std::filesystem::path relativePath = path.lexically_normal();
        if (!relativePath.has_extension() || relativePath.is_absolute() || GetAssetTypeFromExtension(relativePath.extension()) != type)
            return 0;
        if (m_HandleByPath.contains(relativePath.generic_string()))
            return 0; // (registered as another type)
        if (!VFS::Exists(Project::GetActiveAssetDirectory() / relativePath))
            return 0;
        // Windows finds a file in any letter case: "audio/night.flac" is Audio/Night.flac, and must not become a second asset of it.
        std::error_code error;
        const std::filesystem::path spelled = std::filesystem::canonical(Project::GetActiveAssetDirectory() / relativePath, error);
        const std::filesystem::path folder = error ? std::filesystem::path() : std::filesystem::canonical(Project::GetActiveAssetDirectory(), error);
        if (!error)
            if (const std::filesystem::path real = spelled.lexically_relative(folder); !real.empty() && *real.begin() != ".." && real != relativePath)
            {
                relativePath = real;
                if (const AssetHandle found = FindHandleByPath(relativePath, type))
                    return found;
                if (m_HandleByPath.contains(relativePath.generic_string()))
                    return 0;
            }
        AssetHandle handle = HandleForPath(relativePath);
        if (m_AssetRegistry.contains(handle))
            handle = AssetHandle(); // (another path with the same hash: a random handle)
        AssetMetadata metadata;
        metadata.Type = type;
        metadata.FilePath = relativePath;
        metadata.SourceFilePath = relativePath;
        m_AssetRegistry[handle] = metadata;
        IndexPath(handle, metadata);
        if (!m_ReadOnly)
            m_RegistryDirty = true; // the editor keeps it (written by Update); a runtime only knows it while it runs
        NOX_CORE_INFO("[AssetManager] '{}' was not registered: registered on first use", relativePath.generic_string());
        return handle;
    }

    AssetHandle EditorAssetManager::RegisterExistingFile(const std::filesystem::path& relativePath, AssetType type)
    {
        AssetMetadata metadata;
        metadata.Type = type;
        metadata.FilePath = relativePath;
        metadata.SourceFilePath = relativePath;
        const AssetHandle handle = RegisterAsset(metadata);
        SerializeAssetRegistry();
        return handle;
    }

    AssetHandle EditorAssetManager::RegisterGeneratedFile(const std::filesystem::path& relativePath, AssetType type)
    {
        if (const AssetHandle existing = FindHandleByPath(relativePath, type))
            return existing;
        AssetMetadata metadata;
        metadata.Type = type;
        metadata.FilePath = relativePath;
        if (type == AssetType::Material) // as a mesh's load registers the .nmat files it writes: edits on disk reload it
            metadata.SourceFilePath = relativePath;
        return RegisterAsset(metadata);
    }

    bool EditorAssetManager::CanRename(AssetHandle handle) const
    {
        const auto found = m_AssetRegistry.find(handle);
        if (found == m_AssetRegistry.end() || m_ReadOnly)
            return false;
        const AssetMetadata& metadata = found->second;
        // Not scenes (the editor keeps the open scene's path) and not what a model made beside its meshes (skeletons, clips:
        // found by the model's name). Textures, materials and meshes keep their old paths as aliases (FormerPaths): materials
        // name textures by path, meshes derive their materials' paths from their own name.
        switch (metadata.Type)
        {
        case AssetType::Prefab:
        case AssetType::MaterialShader: // (materials name it by path: the old one stays an alias, Renderer::GetCustomLitSlot)
        case AssetType::MaterialGraph:
        case AssetType::AnimationGraph:
        case AssetType::AudioGraph:
        case AssetType::AudioClip:
        case AssetType::AcousticData:
        case AssetType::Timeline:
        case AssetType::InputAction: // (contexts name actions by handle; scripts by name, which a rename changes)
        case AssetType::InputMappingContext:
        case AssetType::SpriteFrames:
        case AssetType::TileSet:
        case AssetType::VoxelWorldGenerator:
        case AssetType::Material:
        case AssetType::Texture2D:
        case AssetType::StaticMesh:
        case AssetType::Mesh:
            return true;
        default:
            return false;
        }
    }

    namespace
    {
        // A file and the companions named after it ("x.ntex.hash", "x.nsmesh.hash"): what moves together.
        std::vector<std::filesystem::path> FileWithCompanions(const std::filesystem::path& assetDirectory, const std::filesystem::path& relative)
        {
            std::vector<std::filesystem::path> files;
            std::error_code error;
            if (relative.empty() || !std::filesystem::exists(assetDirectory / relative, error))
                return files;
            files.push_back(relative);
            const std::string prefix = relative.filename().string() + ".";
            for (const auto& entry : std::filesystem::directory_iterator((assetDirectory / relative).parent_path(), error))
            {
                const std::string name = entry.path().filename().string();
                if (entry.is_regular_file(error) && name.size() > prefix.size() && name.rfind(prefix, 0) == 0)
                    files.push_back(relative.parent_path() / name);
            }
            return files;
        }
    }

    bool EditorAssetManager::RelocateAsset(AssetHandle handle, const std::filesystem::path& relativeFolder, const std::string& newStem)
    {
        if (!CanRename(handle) || newStem.empty() || newStem.find_first_of("\\/:*?\"<>|") != std::string::npos)
            return false;
        AssetMetadata& metadata = m_AssetRegistry.find(handle)->second;
        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
        const std::string oldStem = metadata.FilePath.stem().string();

        // The files it is: its file; a texture's source and its cooked .ntex beside it (same name); never a model's source,
        // which other assets are made from too.
        std::vector<std::filesystem::path> files = FileWithCompanions(assetDirectory, metadata.FilePath);
        if (metadata.Type == AssetType::Texture2D)
        {
            std::filesystem::path cooked = metadata.FilePath;
            cooked.replace_extension(".ntex");
            for (const std::filesystem::path& extra : { metadata.SourceFilePath, cooked })
            {
                if (extra.empty() || extra == metadata.FilePath || extra.parent_path() != metadata.FilePath.parent_path() || extra.stem() != metadata.FilePath.stem())
                    continue;
                for (const std::filesystem::path& file : FileWithCompanions(assetDirectory, extra))
                {
                    if (std::find(files.begin(), files.end(), file) == files.end())
                        files.push_back(file);
                }
            }
        }
        if (files.empty())
            return false;

        // Each file: the same name after the stem ("x.ntex.hash" -> "y.ntex.hash"), in the new folder.
        auto target = [&](const std::filesystem::path& file)
        {
            const std::string name = file.filename().string();
            const std::string rest = name.rfind(oldStem, 0) == 0 ? name.substr(oldStem.size()) : file.extension().string();
            return relativeFolder / (newStem + rest);
        };
        std::error_code error;
        for (const std::filesystem::path& file : files)
        {
            if (target(file).lexically_normal() != file.lexically_normal() && std::filesystem::exists(assetDirectory / target(file), error))
                return false; // taken
        }
        std::filesystem::create_directories(assetDirectory / relativeFolder, error);
        for (const std::filesystem::path& file : files)
        {
            std::filesystem::rename(assetDirectory / file, assetDirectory / target(file), error);
            if (error)
            {
                NOX_CORE_ERROR("Could not move {}: {}", file.generic_string(), error.message());
                return false;
            }
        }

        // A mesh's materials (and skeleton, clips) are named after the path it was cooked under: that name stays their base.
        if ((metadata.Type == AssetType::StaticMesh || metadata.Type == AssetType::Mesh) && metadata.MeshSettings.MaterialBasePath.empty())
            metadata.MeshSettings.MaterialBasePath = metadata.FilePath;
        auto remember = [&](const std::filesystem::path& former)
        {
            if (!former.empty() && std::find(metadata.FormerPaths.begin(), metadata.FormerPaths.end(), former) == metadata.FormerPaths.end())
                metadata.FormerPaths.push_back(former);
        };
        m_HandleByPath.erase(metadata.FilePath.lexically_normal().generic_string());
        remember(metadata.FilePath);
        const bool sourceMoved = !metadata.SourceFilePath.empty() &&
                                 std::find(files.begin(), files.end(), metadata.SourceFilePath) != files.end();
        if (metadata.SourceFilePath == metadata.FilePath || sourceMoved)
        {
            if (metadata.SourceFilePath != metadata.FilePath)
            {
                m_HandleByPath.erase(metadata.SourceFilePath.lexically_normal().generic_string());
                remember(metadata.SourceFilePath);
            }
            metadata.SourceFilePath = target(metadata.SourceFilePath);
        }
        metadata.FilePath = target(metadata.FilePath);
        IndexPath(handle, metadata);
        SerializeAssetRegistry();
        return true;
    }

    bool EditorAssetManager::MoveAsset(AssetHandle handle, const std::filesystem::path& relativeFolder)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (found == m_AssetRegistry.end())
            return false;
        if (relativeFolder.lexically_normal() == found->second.FilePath.parent_path().lexically_normal())
            return true;
        return RelocateAsset(handle, relativeFolder, found->second.FilePath.stem().string());
    }

    bool EditorAssetManager::DeleteAsset(AssetHandle handle)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (found == m_AssetRegistry.end())
            return false;
        const AssetMetadata metadata = found->second;
        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
        std::error_code error;
        if (!metadata.FilePath.empty())
            std::filesystem::remove(assetDirectory / metadata.FilePath, error);

        // The source too (a .png of a texture, a .gltf of a model) when it is in the project and no other asset is made from
        // it (a model's static mesh, skeletal mesh, skeleton and clips share one source).
        const std::string source = metadata.SourceFilePath.lexically_normal().generic_string();
        if (!source.empty() && metadata.SourceFilePath != metadata.FilePath)
        {
            bool shared = false;
            for (const auto& [otherHandle, other] : m_AssetRegistry)
            {
                if (otherHandle != handle && other.SourceFilePath.lexically_normal().generic_string() == source)
                {
                    shared = true;
                    break;
                }
            }
            if (!shared)
                std::filesystem::remove(assetDirectory / metadata.SourceFilePath, error);
        }

        if (auto loadedAsset = m_LoadedAssets.find(handle); loadedAsset != m_LoadedAssets.end())
        {
            if (auto* texture = dynamic_cast<Texture2D*>(loadedAsset->second.get()))
                if (Renderer* renderer = Application::Get().GetRenderer()) renderer->UnregisterVirtualTexture(texture->GetDescriptorIndexSlot());
        }
        m_LoadedAssets.erase(handle);
        m_FailedAssets.erase(handle);
        for (auto it = m_HandleByPath.begin(); it != m_HandleByPath.end();)
            it = it->second == handle ? m_HandleByPath.erase(it) : std::next(it);
        m_AssetRegistry.erase(handle);
        SerializeAssetRegistry();
        return true;
    }

    namespace
    {
        // A path as files mention it: forward slashes, lower case (Windows paths ignore case).
        std::string NormalizeReferencePath(std::string_view text)
        {
            std::string path(text);
            std::replace(path.begin(), path.end(), '\\', '/');
            path.erase(std::unique(path.begin(), path.end(), [](char a, char b) { return a == '/' && b == '/'; }), path.end());
            std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            while (path.rfind("./", 0) == 0)
                path.erase(0, 2);
            return path;
        }

        // What one file mentions: numbers that can be handles, and path-like strings with every tail that starts after a '/'
        // (a material may hold an absolute path; the registry's paths are relative to the asset directory).
        using ReferenceTokens = AssetReferenceTokens;

        // What of a file can name assets: all of it, but for a cooked mesh only its metadata block (descriptors, materials,
        // lights, nodes) -- the geometry pages behind it are most of the file and name nothing.
        std::string ReadReferenceContent(const std::filesystem::path& file)
        {
            std::ifstream stream(file, std::ios::binary);
            if (!stream)
                return {};
            char header[MeshSerializer::MetadataHeaderBytes] = {};
            if (stream.read(header, sizeof(header)))
            {
                if (const uint64_t metadataEnd = MeshSerializer::MetadataEnd(header); metadataEnd > 0)
                {
                    std::error_code error;
                    const uint64_t fileSize = std::filesystem::file_size(file, error);
                    if (!error && metadataEnd <= fileSize)
                    {
                        std::string content(static_cast<size_t>(metadataEnd), '\0');
                        stream.seekg(0);
                        if (stream.read(content.data(), static_cast<std::streamsize>(metadataEnd)))
                            return content;
                    }
                }
            }
            stream.clear();
            stream.seekg(0);
            return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        }

        void AddPathToken(std::string_view raw, ReferenceTokens& tokens)
        {
            while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
                raw.remove_prefix(1);
            while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
                raw.remove_suffix(1);
            // A file name, or a path in a folder (scripts name sounds without their extension: "Sounds/Explosion").
            if (raw.size() < 3 || (raw.find('.') == std::string_view::npos && raw.find('/') == std::string_view::npos))
                return;
            const std::string path = NormalizeReferencePath(raw);
            tokens.Paths.insert(path);
            for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', slash + 1))
            {
                if (slash + 1 < path.size())
                    tokens.Paths.insert(path.substr(slash + 1));
            }
        }

        ReferenceTokens ReadReferenceTokens(const std::filesystem::path& file)
        {
            ReferenceTokens tokens;
            const std::string content = ReadReferenceContent(file);

            // Handles: runs of 6+ digits (YAML writes them as decimal numbers).
            for (size_t i = 0; i < content.size();)
            {
                if (content[i] < '0' || content[i] > '9')
                {
                    ++i;
                    continue;
                }
                size_t end = i;
                while (end < content.size() && content[end] >= '0' && content[end] <= '9')
                    ++end;
                if (end - i >= 6)
                {
                    uint64_t value = 0;
                    const auto [unused, errorCode] = std::from_chars(content.data() + i, content.data() + end, value);
                    if (errorCode == std::errc())
                        tokens.Handles.insert(AssetHandle(value));
                }
                i = end;
            }

            // Paths: printable runs (binary files: materials and meshes write length-prefixed strings), cut at what a path does
            // not hold or what separates YAML values (": " after a key, "- " of a list item, quotes, brackets, commas).
            size_t start = 0;
            auto flush = [&](size_t end)
            {
                if (end > start)
                    AddPathToken(std::string_view(content).substr(start, end - start), tokens);
                start = end + 1;
            };
            for (size_t i = 0; i < content.size(); ++i)
            {
                const unsigned char c = static_cast<unsigned char>(content[i]);
                const bool separator = c < 0x20 || c > 0x7E || c == '"' || c == '\'' || c == ',' || c == '[' || c == ']' ||
                                       c == '{' || c == '}' || ((c == ':' || c == '-') && i + 1 < content.size() && content[i + 1] == ' ');
                if (separator)
                    flush(i);
            }
            flush(content.size());
            return tokens;
        }

        bool IsReferencingType(AssetType type)
        {
            return type == AssetType::Scene || type == AssetType::Prefab || type == AssetType::AnimationGraph || type == AssetType::AudioGraph ||
                   type == AssetType::MaterialGraph || type == AssetType::InputMappingContext ||
                   type == AssetType::AudioMixer || type == AssetType::Material ||
                   type == AssetType::Mesh || type == AssetType::StaticMesh || type == AssetType::SkeletalMesh;
        }

        // The model's mesh owns, by name, the materials, skeleton and clips cooked from the same file (MeshImporter::MaterialAssetPath,
        // EditorAssetManager::LinkImportedAssets).
        bool OwnsByName(const AssetMetadata& mesh, const AssetMetadata& asset)
        {
            if (mesh.Type != AssetType::Mesh && mesh.Type != AssetType::StaticMesh && mesh.Type != AssetType::SkeletalMesh)
                return false;
            const std::filesystem::path base = mesh.MeshSettings.MaterialBasePath.empty() ? mesh.FilePath : mesh.MeshSettings.MaterialBasePath;
            const std::string prefix = NormalizeReferencePath(base.stem().string() + "_");
            const std::string stem = NormalizeReferencePath(asset.FilePath.stem().string());
            const std::string folder = NormalizeReferencePath(asset.FilePath.parent_path().lexically_normal().generic_string());
            switch (asset.Type)
            {
            case AssetType::Material:
                return folder == NormalizeReferencePath((base.parent_path().parent_path() / "Materials").lexically_normal().generic_string()) &&
                       stem.rfind(prefix, 0) == 0;
            case AssetType::Skeleton:
                return NormalizeReferencePath(asset.FilePath.lexically_normal().generic_string()) ==
                       NormalizeReferencePath(std::filesystem::path(base).replace_extension(".nskel").lexically_normal().generic_string());
            case AssetType::AnimationSequence:
                return folder == NormalizeReferencePath(base.parent_path().lexically_normal().generic_string()) && stem.rfind(prefix, 0) == 0;
            default:
                return false;
            }
        }

        bool MentionsAsset(const ReferenceTokens& tokens, AssetHandle handle, const AssetMetadata& metadata)
        {
            if (tokens.Handles.contains(handle))
                return true;
            for (const std::filesystem::path& path : { metadata.FilePath, metadata.SourceFilePath })
            {
                if (!path.empty() && tokens.Paths.contains(NormalizeReferencePath(path.lexically_normal().generic_string())))
                    return true;
            }
            return false;
        }

        // Files that can name assets: the referencing asset types, world cells (scene files that are not assets), the project's scripts
        // and the project file.
        std::vector<std::pair<std::filesystem::path, AssetHandle>> ReferencingFiles(const AssetRegistry& registry,
                                                                                   const std::filesystem::path& assetDirectory,
                                                                                   const std::filesystem::path& projectDirectory)
        {
            std::vector<std::pair<std::filesystem::path, AssetHandle>> files;
            for (const auto& [handle, metadata] : registry)
            {
                if (IsReferencingType(metadata.Type) && !metadata.FilePath.empty())
                    files.emplace_back(metadata.FilePath, handle);
            }
            std::error_code error;
            for (auto it = std::filesystem::recursive_directory_iterator(assetDirectory, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
            {
                if (it->is_regular_file(error) && (it->path().extension() == ".cs" || it->path().extension() == ".noxcell"))
                    files.emplace_back(it->path().lexically_relative(assetDirectory), AssetHandle(0));
            }
            for (const auto& entry : std::filesystem::directory_iterator(projectDirectory, error))
            {
                if (entry.path().extension() == ".nproj")
                    files.emplace_back(entry.path().lexically_relative(assetDirectory), AssetHandle(0));
            }
            return files;
        }

        std::vector<std::pair<std::filesystem::path, AssetHandle>> ReferencingFiles(const AssetRegistry& registry)
        {
            return ReferencingFiles(registry, Project::GetActiveAssetDirectory(), Project::GetProjectDirectory());
        }

        bool IsReferenceSeparator(const std::string& content, size_t i)
        {
            const unsigned char c = static_cast<unsigned char>(content[i]);
            return c < 0x20 || c > 0x7E || c == '"' || c == '\'' || c == ',' || c == '[' || c == ']' || c == '{' || c == '}' ||
                   ((c == ':' || c == '-') && i + 1 < content.size() && content[i + 1] == ' ');
        }

        // Does one file name the asset? The same answer as MentionsAsset(ReadReferenceTokens(file), ...), found by searching the
        // file for the handle's digits and the asset's file name (case ignored) and judging only the text around each hit --
        // instead of indexing every number and string of the file (a cooked mesh is mostly binary geometry).
        bool FileMentionsAsset(const std::filesystem::path& file, AssetHandle handle, const AssetMetadata& metadata)
        {
            const std::string content = ReadReferenceContent(file);
            if (content.empty())
                return false;

            // The handle: its digits, not part of a longer number.
            const std::string digits = std::to_string(static_cast<uint64_t>(handle));
            for (size_t at = content.find(digits); at != std::string::npos; at = content.find(digits, at + 1))
            {
                const bool digitBefore = at > 0 && std::isdigit(static_cast<unsigned char>(content[at - 1]));
                const bool digitAfter = at + digits.size() < content.size() && std::isdigit(static_cast<unsigned char>(content[at + digits.size()]));
                if (!digitBefore && !digitAfter)
                    return true;
            }

            // A path: where the file name appears, the whole token around it read as ReadReferenceTokens would.
            for (const std::filesystem::path& path : { metadata.FilePath, metadata.SourceFilePath })
            {
                const std::string name = NormalizeReferencePath(path.filename().string());
                if (name.size() < 3)
                    continue;
                const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
                const std::boyer_moore_horspool_searcher searcher(name.begin(), name.end(),
                    [lower](char c) { return std::hash<char>{}(lower(c)); }, [lower](char a, char b) { return lower(a) == lower(b); });
                for (auto hit = std::search(content.begin(), content.end(), searcher); hit != content.end();
                     hit = std::search(hit + 1, content.end(), searcher))
                {
                    size_t begin = static_cast<size_t>(hit - content.begin());
                    size_t end = begin + name.size();
                    while (begin > 0 && !IsReferenceSeparator(content, begin - 1))
                        --begin;
                    while (end < content.size() && !IsReferenceSeparator(content, end))
                        ++end;
                    ReferenceTokens tokens;
                    AddPathToken(std::string_view(content).substr(begin, end - begin), tokens);
                    if (MentionsAsset(tokens, handle, metadata))
                        return true;
                }
            }
            return false;
        }
    }

    std::vector<std::filesystem::path> EditorAssetManager::FindReferencesIn(const AssetRegistry& registry, AssetHandle handle,
                                                                            const std::filesystem::path& assetDirectory,
                                                                            const std::filesystem::path& projectDirectory,
                                                                            const std::shared_ptr<AssetReferenceIndex>& index)
    {
        std::vector<std::filesystem::path> referencing;
        const auto found = registry.find(handle);
        if (found == registry.end())
            return referencing;
        const AssetMetadata& target = found->second;
        // What a material or a cooked mesh can name inside it: textures, material graphs and shaders (a mesh carries its materials'
        // fields). Anything else is never in them -- those files are not read for it (a model's meshes are hundreds of MB).
        const bool embeddable = target.Type == AssetType::Texture2D || target.Type == AssetType::MaterialGraph ||
                                target.Type == AssetType::MaterialShader;
        for (const auto& [file, fileHandle] : ReferencingFiles(registry, assetDirectory, projectDirectory))
        {
            if (fileHandle == handle)
                continue;
            const auto owner = registry.find(fileHandle);
            if (owner != registry.end() && OwnsByName(owner->second, target))
            {
                referencing.push_back(file);
                continue;
            }
            const AssetType fileType = owner != registry.end() ? owner->second.Type : AssetType::None;
            const bool carriesMaterials = fileType == AssetType::Material || fileType == AssetType::Mesh || fileType == AssetType::StaticMesh ||
                                          fileType == AssetType::SkeletalMesh;
            if (carriesMaterials && !embeddable)
                continue;
            // The cache when there is one (a lookup; the file is read again only if it changed), else a search of the file.
            const bool mentions = index ? MentionsAsset(*index->Get(file), handle, target) : FileMentionsAsset(assetDirectory / file, handle, target);
            if (mentions)
                referencing.push_back(file);
        }
        // Assets made from this one (a model's meshes from its .gltf).
        for (const auto& [otherHandle, other] : registry)
        {
            if (otherHandle != handle && !other.SourceFilePath.empty() && other.SourceFilePath != other.FilePath &&
                other.SourceFilePath.lexically_normal() == target.FilePath.lexically_normal())
                referencing.push_back(other.FilePath);
        }
        return referencing;
    }

    std::vector<std::filesystem::path> EditorAssetManager::FindReferences(AssetHandle handle) const
    {
        return FindReferencesIn(m_AssetRegistry, handle, Project::GetActiveAssetDirectory(), Project::GetProjectDirectory(), m_ReferenceIndex);
    }

    size_t EditorAssetManager::ReplaceReferences(AssetHandle from, AssetHandle to)
    {
        const auto fromEntry = m_AssetRegistry.find(from);
        const auto toEntry = m_AssetRegistry.find(to);
        if (m_ReadOnly || from == to || fromEntry == m_AssetRegistry.end() || toEntry == m_AssetRegistry.end() ||
            fromEntry->second.Type != toEntry->second.Type)
            return 0;

        // The text files that name assets by handle (YAML: a handle is a run of digits on its own).
        std::vector<std::filesystem::path> files;
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            if ((metadata.Type == AssetType::Scene || metadata.Type == AssetType::Prefab || metadata.Type == AssetType::AnimationGraph ||
                 metadata.Type == AssetType::AudioGraph || metadata.Type == AssetType::AudioMixer || metadata.Type == AssetType::Timeline ||
                 metadata.Type == AssetType::MaterialGraph || metadata.Type == AssetType::InputMappingContext || metadata.Type == AssetType::SpriteFrames ||
                 metadata.Type == AssetType::TileSet) && !metadata.FilePath.empty())
                files.push_back(Project::GetActiveAssetDirectory() / metadata.FilePath);
        }
        // World cells: a world's entities that are not in its scene file.
        {
            std::error_code error;
            const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
            for (auto it = std::filesystem::recursive_directory_iterator(assetDirectory, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
            {
                if (it->is_regular_file(error) && it->path().extension() == ".noxcell")
                    files.push_back(it->path());
            }
        }
        const std::string fromText = std::to_string(static_cast<uint64_t>(from));
        const std::string toText = std::to_string(static_cast<uint64_t>(to));
        size_t changedFiles = 0;
        for (const std::filesystem::path& file : files)
        {
            std::string content;
            {
                std::ifstream in(file, std::ios::binary);
                if (!in)
                    continue;
                content.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
            bool changed = false;
            for (size_t at = content.find(fromText); at != std::string::npos; at = content.find(fromText, at))
            {
                const bool digitBefore = at > 0 && std::isdigit(static_cast<unsigned char>(content[at - 1]));
                const bool digitAfter = at + fromText.size() < content.size() && std::isdigit(static_cast<unsigned char>(content[at + fromText.size()]));
                if (digitBefore || digitAfter)
                {
                    at += fromText.size();
                    continue;
                }
                content.replace(at, fromText.size(), toText);
                at += toText.size();
                changed = true;
            }
            if (!changed)
                continue;
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << content;
            ++changedFiles;
        }
        NOX_CORE_INFO("Replace References: {} -> {} in {} files", fromEntry->second.FilePath.generic_string(), toEntry->second.FilePath.generic_string(), changedFiles);
        return changedFiles;
    }

    std::vector<AssetHandle> EditorAssetManager::FindUnusedAssets() const
    {
        std::unordered_set<AssetHandle> used;
        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
        for (const auto& [file, fileHandle] : ReferencingFiles(m_AssetRegistry))
        {
            std::shared_ptr<const ReferenceTokens> cached = m_ReferenceIndex ? m_ReferenceIndex->Get(file) : nullptr;
            if (!cached)
                cached = std::make_shared<const ReferenceTokens>(ReadReferenceTokens(assetDirectory / file));
            const ReferenceTokens& tokens = *cached;
            const auto owner = m_AssetRegistry.find(fileHandle);
            for (const auto& [handle, metadata] : m_AssetRegistry)
            {
                if (handle == fileHandle || used.contains(handle))
                    continue;
                if ((owner != m_AssetRegistry.end() && OwnsByName(owner->second, metadata)) || MentionsAsset(tokens, handle, metadata))
                    used.insert(handle);
            }
        }
        // Sources assets are made from.
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            if (!metadata.SourceFilePath.empty() && metadata.SourceFilePath != metadata.FilePath)
            {
                for (const auto& [sourceHandle, source] : m_AssetRegistry)
                {
                    if (source.FilePath.lexically_normal() == metadata.SourceFilePath.lexically_normal())
                        used.insert(sourceHandle);
                }
            }
        }

        std::vector<AssetHandle> unused;
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            if (metadata.Type != AssetType::Scene && !used.contains(handle))
                unused.push_back(handle);
        }
        return unused;
    }

    std::unordered_set<AssetHandle> EditorAssetManager::CollectDependencies(const std::vector<AssetHandle>& roots,
                                                                         const std::vector<std::filesystem::path>& extraTokenFiles,
                                                                         std::unordered_set<AssetHandle>* unnamed) const
    {
        const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();

        // Path index (both the file and the source a cooked asset names) and the assets each model source made.
        std::unordered_map<std::string, std::vector<AssetHandle>> byPath;
        std::unordered_map<std::string, std::vector<AssetHandle>> bySource;
        std::vector<std::pair<AssetHandle, const AssetMetadata*>> ownable; // materials, skeletons, clips (owned by name by meshes)
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            byPath[NormalizeReferencePath(metadata.FilePath.lexically_normal().generic_string())].push_back(handle);
            // Scripts name sounds with the extension optional (Audio.PlayOneShot("Sounds/Explosion")).
            if (metadata.Type == AssetType::AudioClip || metadata.Type == AssetType::AudioGraph)
            {
                const std::filesystem::path sound = std::filesystem::path(metadata.FilePath).replace_extension().lexically_normal();
                byPath[NormalizeReferencePath(sound.generic_string())].push_back(handle);
                // A piece of music brings its layers: Music.Play("Audio/Night") plays Night.combat.flac too, which nothing names.
                const std::string name = sound.filename().string();
                if (const size_t dot = name.find('.'); dot != std::string::npos && dot > 0)
                {
                    const std::string piece = (sound.parent_path() / name.substr(0, dot)).generic_string();
                    byPath[NormalizeReferencePath(piece)].push_back(handle);
                    byPath[NormalizeReferencePath(piece + metadata.FilePath.extension().string())].push_back(handle);
                }
            }
            // ... and input actions and contexts by their file name alone (Input.Action("Jump"), Input.AddMappingContext("Vehicle")).
            if (metadata.Type == AssetType::InputAction || metadata.Type == AssetType::InputMappingContext)
                byPath[NormalizeReferencePath(metadata.FilePath.stem().generic_string())].push_back(handle);
            if (!metadata.SourceFilePath.empty() && metadata.SourceFilePath != metadata.FilePath)
            {
                const std::string source = NormalizeReferencePath(metadata.SourceFilePath.lexically_normal().generic_string());
                bySource[source].push_back(handle);
                if (metadata.Type == AssetType::Texture2D)
                    byPath[source].push_back(handle);
            }
            if (metadata.Type == AssetType::Material || metadata.Type == AssetType::Skeleton || metadata.Type == AssetType::AnimationSequence)
                ownable.emplace_back(handle, &metadata);
        }

        std::unordered_set<AssetHandle> result;
        std::vector<AssetHandle> pending;
        std::unordered_set<AssetHandle> siblings;
        auto add = [&](AssetHandle handle)
        {
            siblings.erase(handle);
            if (handle != 0 && m_AssetRegistry.contains(handle) && result.insert(handle).second)
                pending.push_back(handle);
        };
        auto addTokens = [&](const ReferenceTokens& tokens)
        {
            for (AssetHandle handle : tokens.Handles)
                add(handle);
            for (const std::string& path : tokens.Paths)
            {
                if (auto found = byPath.find(path); found != byPath.end())
                    for (AssetHandle handle : found->second)
                        add(handle);
            }
        };

        for (AssetHandle root : roots)
            add(root);
        for (const std::filesystem::path& file : extraTokenFiles)
        {
            addTokens(ReadReferenceTokens(file));
            const std::string content = ReadReferenceContent(file);
            // A path put together while the game runs ("Audio/" + name, $"Audio/{name}.wav"): which files it will name is not in the
            // script, so all that it can name are taken -- a sound too many in the package, never one too few. (From every quote on,
            // opening or closing: an escaped one in between does not turn the rest of the file inside out.)
            for (size_t quote = content.find('"'); quote != std::string::npos; quote = content.find('"', quote + 1))
            {
                const std::string_view text = std::string_view(content).substr(quote + 1, 130);
                const size_t end = text.find_first_of("\"{\n");
                if (end == std::string_view::npos || end == 0 || text[end] == '\n')
                    continue;
                if (text[end] == '"' && text[end - 1] != '/') // ("Audio/Smg" + number goes on, "Audio/Smg" is whole: a token above)
                {
                    const size_t next = content.find_first_not_of(" \t\r\n", quote + 1 + end + 1);
                    if (next == std::string::npos || content[next] != '+')
                        continue;
                }
                const std::string start = NormalizeReferencePath(text.substr(0, end));
                if (start.size() < 2 || start.find('/') == std::string::npos)
                    continue;
                for (const auto& [path, handles] : byPath)
                    if (path.starts_with(start))
                        for (AssetHandle handle : handles)
                            add(handle);
            }
            // A script's bare quoted names ("Jump"): input actions and contexts are named by their file name alone (indexed above).
            for (size_t open = content.find('"'); open != std::string::npos; open = content.find('"', open + 1))
            {
                const size_t close = content.find('"', open + 1);
                if (close == std::string::npos)
                    break;
                const std::string_view word = std::string_view(content).substr(open + 1, close - open - 1);
                if (!word.empty() && word.size() <= 128 && word.find_first_of("./\\\n") == std::string_view::npos)
                    if (auto found = byPath.find(NormalizeReferencePath(word)); found != byPath.end())
                        for (AssetHandle handle : found->second)
                            add(handle);
                open = close;
            }
        }

        while (!pending.empty())
        {
            const AssetHandle handle = pending.back();
            pending.pop_back();
            const AssetMetadata& metadata = m_AssetRegistry.at(handle);

            // What its file names (scenes, prefabs, graphs, timelines by handle; materials and meshes name textures by path).
            if (IsReferencingType(metadata.Type) || metadata.Type == AssetType::Timeline)
                addTokens(ReadReferenceTokens(assetDirectory / metadata.FilePath));

            const bool meshLike = metadata.Type == AssetType::Mesh || metadata.Type == AssetType::StaticMesh ||
                                  metadata.Type == AssetType::SkeletalMesh || metadata.Type == AssetType::MeshSource;
            if (!meshLike)
                continue;
            // The materials its slots were set to on the asset (the Mesh window).
            for (AssetHandle slot : metadata.MaterialSlots)
                add(slot);
            // The materials, skeleton and clips cooked from its model, which it owns by name.
            for (const auto& [owned, ownedMetadata] : ownable)
            {
                if (!result.contains(owned) && OwnsByName(metadata, *ownedMetadata))
                    add(owned);
            }
            // The other assets cooked from the same model (a model instance spawns them), or made from this source.
            const std::filesystem::path& source = metadata.SourceFilePath.empty() || metadata.SourceFilePath == metadata.FilePath
                ? metadata.FilePath : metadata.SourceFilePath;
            if (auto found = bySource.find(NormalizeReferencePath(source.lexically_normal().generic_string())); found != bySource.end())
            {
                for (AssetHandle sibling : found->second)
                    if (!result.contains(sibling))
                    {
                        add(sibling);
                        siblings.insert(sibling);
                    }
            }
        }
        if (unnamed)
            *unnamed = std::move(siblings);
        return result;
    }

    bool EditorAssetManager::RenameAsset(AssetHandle handle, const std::string& newName)
    {
        const auto found = m_AssetRegistry.find(handle);
        if (found == m_AssetRegistry.end())
            return false;
        if (newName == found->second.FilePath.stem().string())
            return true;
        return RelocateAsset(handle, found->second.FilePath.parent_path(), newName);
    }

    AssetHandle EditorAssetManager::RegisterAsset(const AssetMetadata& metadata)
    {
        AssetHandle handle;
        m_AssetRegistry[handle] = metadata;
        IndexPath(handle, metadata);
        return handle;
    }

    AssetHandle EditorAssetManager::FindSkeletonOf(AssetHandle mesh) const
    {
        // The rule LinkImportedAssets links a model's skeleton by: <base>.nskel next to the mesh (a per-mesh asset's base is the whole
        // file's, MaterialBasePath).
        const auto found = m_AssetRegistry.find(mesh);
        if (found == m_AssetRegistry.end())
            return 0;
        const AssetMetadata& meshMetadata = found->second;
        std::filesystem::path skeletonPath = meshMetadata.MeshSettings.MaterialBasePath.empty() ? meshMetadata.FilePath : meshMetadata.MeshSettings.MaterialBasePath;
        skeletonPath.replace_extension(".nskel");
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            if (metadata.Type == AssetType::Skeleton && (metadata.FilePath == skeletonPath || metadata.SourceFilePath == skeletonPath))
                return handle;
        }
        return 0;
    }

    void EditorAssetManager::LinkImportedAssets(const Ref<Asset>& meshAsset, const AssetMetadata& meshMetadata)
    {
        // Cooked next to the model: <Model>/Meshes/<model>.nskel and <model>_<clip>.nanim (sorted by path, so the default
        // clip does not depend on the registry's order).
        // Per-mesh assets (Do Not Combine) share the whole file's skeleton and clips, named after MaterialBasePath.
        const std::filesystem::path& base = meshMetadata.MeshSettings.MaterialBasePath.empty() ? meshMetadata.FilePath : meshMetadata.MeshSettings.MaterialBasePath;
        std::filesystem::path skeletonPath = base;
        skeletonPath.replace_extension(".nskel");
        const std::filesystem::path animationDirectory = base.parent_path();
        const std::string animationPrefix = base.stem().string() + "_";

        // A mesh asset with clips of its own (a static per-mesh asset's retargeted clips) lists them in <asset>.clips: exactly those,
        // so a "Cube" never takes "Cube_Large"'s clips. Otherwise the clips are found by name next to the base.
        std::unordered_set<std::string> ownClips;
        if (std::ifstream manifest(Project::GetActiveAssetDirectory() / (meshMetadata.FilePath.generic_string() + ".clips")); manifest)
        {
            std::string name;
            while (std::getline(manifest, name))
                if (!name.empty())
                    ownClips.insert((meshMetadata.FilePath.parent_path() / name).generic_string());
        }

        AssetHandle skeleton = 0;
        std::vector<std::pair<std::string, AssetHandle>> animations;
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            if (metadata.Type == AssetType::Skeleton && (metadata.FilePath == skeletonPath || metadata.SourceFilePath == skeletonPath))
                skeleton = handle;
            else if (metadata.Type == AssetType::AnimationSequence &&
                     (!ownClips.empty() ? ownClips.contains(metadata.FilePath.generic_string())
                                        : metadata.FilePath.parent_path() == animationDirectory && metadata.FilePath.stem().string().starts_with(animationPrefix)))
                animations.emplace_back(metadata.FilePath.generic_string(), handle);
        }
        std::sort(animations.begin(), animations.end());

        std::vector<AssetHandle> animationHandles;
        for (const auto& [path, handle] : animations)
            animationHandles.push_back(handle);

        if (meshAsset->GetType() == AssetType::Mesh)
            static_cast<Mesh*>(meshAsset.get())->SetImportedAssets(skeleton, std::move(animationHandles));
        else if (meshAsset->GetType() == AssetType::StaticMesh)
            static_cast<StaticMesh*>(meshAsset.get())->SetImportedAssets(skeleton, std::move(animationHandles));
    }

    AssetMetadata EditorAssetManager::GetMetadata(AssetHandle handle) const
    {
        static AssetMetadata s_NullMetadata;
        auto it = m_AssetRegistry.find(handle);
        if (it == m_AssetRegistry.end())
            return s_NullMetadata;

        return it->second;
    }

    const std::filesystem::path EditorAssetManager::GetFilePath(AssetHandle handle) const
    {
        return GetMetadata(handle).FilePath;
    }

    Ref<Asset> EditorAssetManager::GetAsset(AssetHandle handle)
    {
        if (auto memory = m_MemoryAssets.find(handle); memory != m_MemoryAssets.end())
            return memory->second;
        // 1. check if handle is valid
        if (!IsAssetHandleValid(handle))
            return {};
        if (Application::IsHeadless() && SkippedWhileHeadless(GetAssetType(handle)))
            return {}; // (quietly: not a failure)
        
        // 2. check if asset needs load (and if so, load)
        Ref<Asset> asset;
        if (IsAssetLoaded(handle))
        {
            asset = m_LoadedAssets.at(handle);
        }
        else
        {
            // load asset
            NOX_PROFILE_SCOPE("Asset Load");
            using Clock = std::chrono::steady_clock;
            auto elapsedMs = [](Clock::time_point from, Clock::time_point to)
            {
                return std::chrono::duration<double, std::milli>(to - from).count();
            };
            const Clock::time_point loadStart = Clock::now();

            const AssetMetadata& metadata = GetMetadata(handle);
            {
                NOX_PROFILE_SCOPE("Asset Import");
                asset = AssetImporter::ImportAsset(handle, metadata);
            }
            if (!asset)
            {
                // A missing or broken file on disk, not a programming error: log it, the null asset is kept so it is not
                // imported again every frame.
                NOX_CORE_ERROR("EditorAssetManager::GetAsset - importing '{}' failed", metadata.FilePath.string());
            }
            m_LoadedAssets[handle] = asset;
            const Clock::time_point importDone = Clock::now();

            if (asset && !metadata.SourceFilePath.empty() && !m_ReadOnly)
            {
                NOX_PROFILE_SCOPE("Asset Source Hash");
                auto sourcePath = Project::GetActiveAssetDirectory() / metadata.SourceFilePath;
                if (std::filesystem::exists(sourcePath))
                    m_LastKnownSourceHash[handle] = Utility::calcul_hash_streaming(sourcePath.string());
            }
            const Clock::time_point hashDone = Clock::now();

            Clock::time_point texturesDone = hashDone, materialsDone = hashDone, scanDone = hashDone;
            if (asset && (metadata.Type == AssetType::Mesh ||
                          metadata.Type == AssetType::StaticMesh ||
                          metadata.Type == AssetType::MeshSource))
            {
                {
                    NOX_PROFILE_SCOPE("Mesh Textures");
                    ImportMeshTextures(asset);
                }
                texturesDone = Clock::now();
                {
                    NOX_PROFILE_SCOPE("Mesh Materials");
                    ImportMeshMaterials(asset, metadata);
                }
                materialsDone = Clock::now();
                if (!m_ReadOnly)
                {
                    NOX_PROFILE_SCOPE("Asset Folder Scan");
                    ScanAndRegisterNewAssets(metadata.FilePath.parent_path().parent_path());
                }
                LinkImportedAssets(asset, metadata);
                scanDone = Clock::now();
            }

            // Main-thread asset loads stall the editor; log the slow ones with a phase breakdown.
            const double totalMs = elapsedMs(loadStart, scanDone);
            if (totalMs >= 5.0)
            {
                NOX_CORE_INFO("[AssetLoad] {} ({}) took {:.1f} ms: import {:.1f}, source hash {:.1f}, mesh textures {:.1f}, materials {:.1f}, scan {:.1f}",
                              metadata.FilePath.generic_string(), AssetTypeToString(metadata.Type), totalMs,
                              elapsedMs(loadStart, importDone), elapsedMs(importDone, hashDone),
                              elapsedMs(hashDone, texturesDone), elapsedMs(texturesDone, materialsDone),
                              elapsedMs(materialsDone, scanDone));
            }
        }
        // 3. return asset
        return asset;
    }

    AssetState EditorAssetManager::RequestAsset(AssetHandle handle)
    {
        if (!IsAssetHandleValid(handle))
            return AssetState::Failed;
        if (Application::IsHeadless() && SkippedWhileHeadless(GetAssetType(handle)))
            return AssetState::Failed;
        if (IsAssetLoaded(handle))
            return AssetState::Ready;
        if (m_Loader.IsLoading(handle))
            return AssetState::Loading;
        if (m_FailedAssets.contains(handle))
            return AssetState::Failed;

        if (m_CookOnly)
            return AssetState::Failed;

        const AssetMetadata& metadata = m_AssetRegistry.at(handle);
        if (AssetLoader::IsStreamable(metadata.Type))
        {
            m_Loader.Begin(handle, metadata);
            return AssetState::Loading;
        }

        // The other types import right here.
        return GetAsset(handle) ? AssetState::Ready : AssetState::Failed;
    }

    void EditorAssetManager::Shutdown()
    {
        m_ReferenceIndex.reset(); // stops its build, saves it
        m_RegistryWrite.Wait();
        if (m_RegistryDirty && !m_ReadOnly)
        {
            SerializeAssetRegistry();
            m_RegistryDirty = false;
        }
        m_Streamer.Shutdown();
        m_Loader.Shutdown();
        m_LoadedAssets.clear();
        m_ProjectLock.reset();
    }

    bool EditorAssetManager::ConsumeLoadsSettledAfterSweep()
    {
        if (!m_SweepDuringLoads || !m_Loader.IsIdle() || !m_Streamer.IsIdle())
            return false;
        m_SweepDuringLoads = false;
        return true;
    }

    size_t EditorAssetManager::UnloadUnusedAssets(const std::unordered_set<AssetHandle>& referencedAssets)
    {
        // Loads in flight publish after this sweep; they are swept once they have all finished.
        // (A streamed texture being moved to a new image is held by the move and skipped below.)
        if (!m_Loader.IsIdle() || !m_Streamer.IsIdle())
            m_SweepDuringLoads = true;

        // Materials reference textures by path, not handle. Cached hits skip the filesystem entirely; a path not cached yet is looked
        // up in the registry's path index (every file and source path, and former paths). Building an index of the whole registry
        // for it -- on every sweep that met a new path, i.e. every sweep while a world streams in new tiles -- was most of the
        // sweep's time.

        if (m_TexturePathMissesRegistrySize != m_AssetRegistry.size())
        {
            m_TexturePathMisses.clear();
            m_TexturePathMissesRegistrySize = m_AssetRegistry.size();
        }

        auto resolveTexture = [&](const std::string& texturePath) -> AssetHandle
        {
            if (texturePath.empty())
                return 0;

            if (auto cached = m_TexturePathCache.find(texturePath); cached != m_TexturePathCache.end())
                return cached->second;
            if (m_TexturePathMisses.contains(texturePath))
                return 0;


            std::filesystem::path relativePath(texturePath);
            if (relativePath.is_absolute())
            {
                // Material paths are built from the project's asset directory string, so a lexical
                // relative path almost always works; std::filesystem::relative (disk access) is the fallback.
                std::filesystem::path lexical = relativePath.lexically_normal().lexically_relative(
                    Project::GetActiveAssetDirectory().lexically_normal());
                if (!lexical.empty() && *lexical.begin() != "..")
                {
                    relativePath = lexical;
                }
                else
                {
                    std::error_code ec;
                    relativePath = std::filesystem::relative(relativePath, Project::GetActiveAssetDirectory(), ec);
                    if (ec)
                    {
                        m_TexturePathMisses.insert(texturePath);
                        return 0;
                    }
                }
            }

            AssetHandle found = FindHandleByPath(relativePath, AssetType::Texture2D);
            if (found == 0)
                found = FindHandleByPath(GeneratedAssetPath(relativePath, "Textures", ".ntex"), AssetType::Texture2D);
            if (found == 0)
            {
                m_TexturePathMisses.insert(texturePath);
                return 0;
            }

            m_TexturePathCache.emplace(texturePath, found);
            return found;
        };

        // --- Mark ---
        std::unordered_set<AssetHandle> marked;
        std::vector<AssetHandle> pending(referencedAssets.begin(), referencedAssets.end());

        auto markMaterialTextures = [&](const MaterialData& material)
        {
            for (const std::string* path : { &material.BaseColorTexturePath, &material.MetallicRoughnessTexturePath,
                                             &material.NormalTexturePath, &material.OcclusionTexturePath,
                                             &material.EmissiveTexturePath, &material.TransmissionTexturePath })
            {
                if (AssetHandle textureHandle = resolveTexture(*path))
                    pending.push_back(textureHandle);
            }
            for (const MaterialLobeTextureSlot& slot : MaterialLobeTextures)
            {
                if (AssetHandle textureHandle = resolveTexture((material.*slot.Member).Path))
                    pending.push_back(textureHandle);
            }
            if (AssetHandle textureHandle = resolveTexture(material.SubsurfaceColorTexture.Path))
                pending.push_back(textureHandle);
            // Its material graph's textures: the material's own and the graph's defaults (they were left out: every sweep unloaded
            // them while they were drawn, and the surfaces flashed white until they were loaded again).
            for (const MaterialGraphParameterValue& parameter : material.GraphParameters)
            {
                if (AssetHandle textureHandle = parameter.IsTexture ? resolveTexture(parameter.Texture) : AssetHandle(0))
                    pending.push_back(textureHandle);
            }
            const std::string& surfacePath = !material.SurfaceGraph.empty() ? material.SurfaceGraph : material.CustomShader; // (as PackMaterial)
            const MaterialGraphProgram* program = nullptr;
            if (!surfacePath.empty() && Renderer::FindMaterialGraph(surfacePath, &program) != 0xFFFFFFFFu && program)
            {
                for (const MaterialGraphParameter& parameter : program->Parameters)
                {
                    if (parameter.Type == MaterialGraphParameter::Kind::Texture)
                        pending.push_back(parameter.DefaultTexture);
                }
            }
        };

        while (!pending.empty())
        {
            AssetHandle handle = pending.back();
            pending.pop_back();
            if (handle == 0 || !marked.insert(handle).second)
                continue;

            auto loaded = m_LoadedAssets.find(handle);
            if (loaded == m_LoadedAssets.end() || !loaded->second)
                continue;

            const Ref<Asset>& asset = loaded->second;
            switch (asset->GetType())
            {
                case AssetType::Mesh:
                {
                    const auto* mesh = static_cast<Mesh*>(asset.get());
                    pending.insert(pending.end(), mesh->GetMaterialAssets().begin(), mesh->GetMaterialAssets().end());
                    for (const MaterialData& material : mesh->GetMaterials())
                        markMaterialTextures(material);
                    break;
                }
                case AssetType::StaticMesh:
                {
                    const auto* mesh = static_cast<StaticMesh*>(asset.get());
                    pending.insert(pending.end(), mesh->GetMaterialAssets().begin(), mesh->GetMaterialAssets().end());
                    for (const MaterialData& material : mesh->GetMaterials())
                        markMaterialTextures(material);
                    break;
                }
                case AssetType::Material:
                    markMaterialTextures(static_cast<Material*>(asset.get())->GetData());
                    break;
                default:
                    break;
            }
        }

        // --- Sweep ---
        auto isUnloadable = [](AssetType type)
        {
            switch (type)
            {
                case AssetType::Mesh:
                case AssetType::StaticMesh:
                case AssetType::MeshSource:
                case AssetType::Material:
                case AssetType::Texture2D:
                case AssetType::Skeleton:
                case AssetType::AnimationSequence:
                    return true;
                default:
                    return false;
            }
        };

        size_t unloadedCount = 0;
        std::vector<uint32_t> unloadedTextureSlots;
        std::string unloadedNames; // (the first few, for the log)
        for (auto it = m_LoadedAssets.begin(); it != m_LoadedAssets.end();)
        {
            const Ref<Asset>& asset = it->second;

            // RefCount > 1: something outside the registry still holds this asset (renderer,
            // thumbnail cache, an open editor panel) - it's in use even if no scene references it.
            if (marked.contains(it->first) || !asset || !isUnloadable(asset->GetType()) || asset->GetRefCount() > 1)
            {
                ++it;
                continue;
            }

            if (asset->GetType() == AssetType::Texture2D)
            {
                if (auto* texture = dynamic_cast<Texture2D*>(asset.get()))
                {
                    unloadedTextureSlots.push_back(texture->GetDescriptorIndexSlot());
                    if (Renderer* renderer = Application::Get().GetRenderer()) renderer->UnregisterVirtualTexture(texture->GetDescriptorIndexSlot());
                }
            }
            if (unloadedCount < 6)
            {
                const auto metadata = m_AssetRegistry.find(it->first);
                unloadedNames += (unloadedNames.empty() ? "" : ", ") +
                                 (metadata != m_AssetRegistry.end() ? metadata->second.FilePath.generic_string() : std::to_string(static_cast<uint64_t>(it->first)));
            }
            m_Streamer.Unregister(it->first);
            Renderer::DeferAssetRelease(asset);
            it = m_LoadedAssets.erase(it);
            ++unloadedCount;
        }

        // Only evict cache entries for the unloaded textures' slots: clearing the whole cache made
        // every remaining textured draw (all of Bistro) re-resolve its paths on the next frame.
        Renderer::InvalidateTextureDescriptorSlots(unloadedTextureSlots);

        if (unloadedCount > 0)
            NOX_CORE_INFO("EditorAssetManager: unloaded {} unused asset(s): {}{}", unloadedCount, unloadedNames, unloadedCount > 6 ? ", ..." : "");

        return unloadedCount;
    }

    namespace
    {
        // One registry entry, as the registry file has it.
        void EmitRegistryEntry(YAML::Emitter& out, AssetHandle handle, const AssetMetadata& metadata)
        {
            out << YAML::BeginMap;
            out << YAML::Key << "Handle" << YAML::Value << handle;
            std::string filepathStr = metadata.FilePath.generic_string();
            out << YAML::Key << "FilePath" << YAML::Value << filepathStr;
            if (!metadata.SourceFilePath.empty())
                out << YAML::Key << "SourceFilePath" << YAML::Value << metadata.SourceFilePath.generic_string();
            out << YAML::Key << "Type" << YAML::Value << AssetTypeToString(metadata.Type);
            if (!metadata.FormerPaths.empty())
            {
                out << YAML::Key << "FormerPaths" << YAML::Value << YAML::BeginSeq;
                for (const std::filesystem::path& former : metadata.FormerPaths)
                    out << former.generic_string();
                out << YAML::EndSeq;
        }
        
        // TextureSpecification for Texture2D assets
        if (metadata.Type == AssetType::Texture2D)
        {
            out << YAML::Key << "TextureSpec" << YAML::Value;
            out << YAML::BeginMap;
            out << YAML::Key << "Format" << YAML::Value << std::string(ImageFormatToString(metadata.TextureSpec.format));
            out << YAML::Key << "GenerateMips" << YAML::Value << metadata.TextureSpec.generateMips;
            out << YAML::Key << "Flip" << YAML::Value << metadata.TextureSpec.flip;
            if (metadata.TextureSpec.compression != TextureCompression::Default)
                out << YAML::Key << "Compression" << YAML::Value
                    << (metadata.TextureSpec.compression == TextureCompression::Normalmap ? "Normalmap" : "Grayscale");
            if (metadata.TextureSpec.virtualTexture != VirtualTextureMode::Auto)
                out << YAML::Key << "VirtualTexture" << YAML::Value
                    << (metadata.TextureSpec.virtualTexture == VirtualTextureMode::On ? "On" : "Off");
            if (metadata.TextureSpec.pixelArt)
                out << YAML::Key << "PixelArt" << YAML::Value << true;
            if (metadata.TextureSpec.filter != metadata.TextureSpec.DefaultFilter())
                out << YAML::Key << "Filter" << YAML::Value << (metadata.TextureSpec.filter == TextureFilter::Nearest ? "Nearest" : "Linear");
            out << YAML::EndMap;
        }

        if (metadata.Type == AssetType::Material && !metadata.PhysicalSurface.empty())
            out << YAML::Key << "PhysicalSurface" << YAML::Value << metadata.PhysicalSurface;
        // A mesh's material slots set on the asset (the Mesh window); a skeleton's sockets.
        if ((metadata.Type == AssetType::Mesh || metadata.Type == AssetType::StaticMesh) &&
            std::any_of(metadata.MaterialSlots.begin(), metadata.MaterialSlots.end(), [](AssetHandle slot) { return slot != 0; }))
        {
            out << YAML::Key << "MaterialSlots" << YAML::Value << YAML::Flow << YAML::BeginSeq;
            for (AssetHandle slot : metadata.MaterialSlots)
                out << static_cast<uint64_t>(slot);
            out << YAML::EndSeq;
        }
        if (metadata.Type == AssetType::Skeleton && !metadata.Sockets.empty())
        {
            auto vec3 = [&out](const char* key, const glm::vec3& value)
            {
                out << YAML::Key << key << YAML::Value << YAML::Flow << YAML::BeginSeq << value.x << value.y << value.z << YAML::EndSeq;
            };
            out << YAML::Key << "Sockets" << YAML::Value << YAML::BeginSeq;
            for (const SkeletonSocket& socket : metadata.Sockets)
            {
                out << YAML::BeginMap;
                out << YAML::Key << "Name" << YAML::Value << socket.Name;
                out << YAML::Key << "Bone" << YAML::Value << socket.Bone;
                vec3("Offset", socket.Offset);
                vec3("RotationOffset", socket.RotationOffset);
                vec3("Scale", socket.Scale);
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;
        }
        if (metadata.Type == AssetType::Material && metadata.AudioSettings.Acoustic != NoxAudio::AcousticMaterial::Auto)
        {
            out << YAML::Key << "AudioSettings" << YAML::Value << YAML::BeginMap;
            out << YAML::Key << "AcousticMaterial" << YAML::Value << std::string(NoxAudio::AcousticMaterialToString(metadata.AudioSettings.Acoustic));
            out << YAML::EndMap;
        }

        const bool soundAsset = metadata.Type == AssetType::AudioClip || metadata.Type == AssetType::AudioGraph;
        const bool customLoad = metadata.Type == AssetType::AudioClip && metadata.AudioSettings.LoadType != NoxAudio::AudioLoadType::Auto;
        const bool customSound = soundAsset && !(metadata.AudioSettings.Sound == NoxAudio::AudioSoundSettings{});
        if (customLoad || customSound)
        {
            out << YAML::Key << "AudioSettings" << YAML::Value << YAML::BeginMap;
            if (customLoad)
                out << YAML::Key << "LoadType" << YAML::Value << std::string(NoxAudio::AudioLoadTypeToString(metadata.AudioSettings.LoadType));
            if (customSound)
            {
                const NoxAudio::AudioSoundSettings& sound = metadata.AudioSettings.Sound;
                out << YAML::Key << "Priority" << YAML::Value << sound.Priority;
                out << YAML::Key << "MaxCount" << YAML::Value << sound.MaxCount;
                out << YAML::Key << "ConcurrencyRule" << YAML::Value << std::string(NoxAudio::AudioConcurrencyRuleToString(sound.Rule));
                out << YAML::Key << "RetriggerTime" << YAML::Value << sound.RetriggerTime;
            }
            out << YAML::EndMap;
        }

        if (metadata.Type == AssetType::Mesh || metadata.Type == AssetType::StaticMesh)
        {
            out << YAML::Key << "MeshSettings" << YAML::Value;
            out << YAML::BeginMap;
            out << YAML::Key << "ImportStaticMeshes" << YAML::Value << metadata.MeshSettings.ImportStaticMeshes;
            out << YAML::Key << "ImportSkeletalMeshes" << YAML::Value << metadata.MeshSettings.ImportSkeletalMeshes;
            out << YAML::Key << "ImportAnimations" << YAML::Value << metadata.MeshSettings.ImportAnimations;
            out << YAML::Key << "ImportSkinWeights" << YAML::Value << metadata.MeshSettings.ImportSkinWeights;
            out << YAML::Key << "StaticCombine" << YAML::Value << static_cast<int>(metadata.MeshSettings.StaticCombine);
            out << YAML::Key << "SkeletalCombine" << YAML::Value << static_cast<int>(metadata.MeshSettings.SkeletalCombine);
            out << YAML::Key << "SourceMeshIndex" << YAML::Value << metadata.MeshSettings.SourceMeshIndex;
            out << YAML::Key << "ImportScale" << YAML::Value << metadata.MeshSettings.ImportScale;
            if (VoxImporter::IsVoxFile(metadata.SourceFilePath))
            {
                out << YAML::Key << "VoxelOrigin" << YAML::Value << static_cast<int>(metadata.MeshSettings.VoxelOrigin);
                out << YAML::Key << "VoxelMergeFaces" << YAML::Value << metadata.MeshSettings.VoxelMergeFaces;
                out << YAML::Key << "VoxelEmissionScale" << YAML::Value << metadata.MeshSettings.VoxelEmissionScale;
            }
            if (!metadata.MeshSettings.MaterialBasePath.empty())
                out << YAML::Key << "MaterialBasePath" << YAML::Value << metadata.MeshSettings.MaterialBasePath.generic_string();
            out << YAML::EndMap;
        }
        
        out << YAML::EndMap;
        }

        // Written beside it and moved over it: a write cut short (a crash, a full disk) leaves the old registry, not half of one.
        void WriteRegistryFile(const std::filesystem::path& path, const char* text)
        {
            std::filesystem::path temporary = path;
            temporary += ".tmp";
            {
                std::ofstream fout(temporary, std::ios::binary | std::ios::trunc);
                fout << text;
                if (!fout)
                {
                    NOX_CORE_ERROR("Could not write the asset registry `{}`", temporary.string());
                    return;
                }
            }
            std::error_code error;
            std::filesystem::rename(temporary, path, error);
            if (error)
                NOX_CORE_ERROR("Could not replace the asset registry `{}`: {}", path.string(), error.message());
        }
    }

    void EditorAssetManager::SerializeAssetRegistry()
    {
        m_RegistryWrite.Wait(); // (the deferred write still running: this one is newer)
        std::unordered_set<AssetHandle> all;
        for (const auto& [handle, metadata] : m_AssetRegistry)
            all.insert(handle);
        SerializeAssetRegistry(Project::GetActiveAssetRegistryPath(), all);
    }

    void EditorAssetManager::SerializeAssetRegistry(const std::filesystem::path& path, const std::unordered_set<AssetHandle>& handles) const
    {
        WriteRegistryFile(path, AssetRegistryText(handles).c_str());
    }

    std::string EditorAssetManager::AssetRegistryText(const std::unordered_set<AssetHandle>& handles) const
    {
        YAML::Emitter out;
        out << YAML::BeginMap; // Root
        out << YAML::Key << "AssetRegistry" << YAML::Value << YAML::BeginSeq;
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            if (handles.contains(handle))
                EmitRegistryEntry(out, handle, m_SavedEdits.contains(handle) ? EntryToWrite(handle, metadata) : metadata);
        }
        out << YAML::EndSeq;
        out << YAML::EndMap; // Root
        return out.c_str();
    }

    void EditorAssetManager::SerializeAssetRegistryAsync()
    {
        // A copy of the entries here (a few ms for tens of thousands); the YAML and the file on a worker. Written on the main thread,
        // a large registry stalled the frame: the 6c test world's 20k entries took ~400 ms, every second cells registered assets.
        std::vector<std::pair<AssetHandle, AssetMetadata>> entries(m_AssetRegistry.begin(), m_AssetRegistry.end());
        for (auto& [handle, metadata] : entries) // (unsaved slot / socket edits: the saved values)
            if (m_SavedEdits.contains(handle))
                metadata = EntryToWrite(handle, metadata);
        m_RegistryWrite = NoxTasks::JobSystem::Get().Async("Write Asset Registry", NoxTasks::JobPriority::Background,
                                                 [entries = std::move(entries), path = Project::GetActiveAssetRegistryPath()](const NoxTasks::CancellationToken&)
        {
            YAML::Emitter out;
            out << YAML::BeginMap;
            out << YAML::Key << "AssetRegistry" << YAML::Value << YAML::BeginSeq;
            for (const auto& [handle, metadata] : entries)
                EmitRegistryEntry(out, handle, metadata);
            out << YAML::EndSeq;
            out << YAML::EndMap;
            WriteRegistryFile(path, out.c_str());
        });
    }

    void EditorAssetManager::ScanAndRegisterNewAssets(const std::filesystem::path& relativeDirectory)
    {
        // This runs on the main thread whenever a mesh is loaded or imported. The old version walked
        // the entire asset tree, called std::filesystem::relative (disk access) per cooked file and
        // compared each against the whole registry - measured ~150ms+ per call on this project,
        // sometimes several calls per drag-in. Now: only the imported model's folder, a lexical
        // relative path (entries are already prefixed by the scan root), and a hash set lookup.
        const std::filesystem::path assetDir = Project::GetActiveAssetDirectory();
        const std::filesystem::path scanRoot = relativeDirectory.empty() ? assetDir : assetDir / relativeDirectory;

        std::error_code ec;
        if (!std::filesystem::is_directory(scanRoot, ec)) return;

        std::unordered_set<std::string> registeredPaths;
        registeredPaths.reserve(m_AssetRegistry.size() * 2);
        for (const auto& [handle, metadata] : m_AssetRegistry)
        {
            registeredPaths.insert(metadata.FilePath.lexically_normal().generic_string());
            if (!metadata.SourceFilePath.empty())
                registeredPaths.insert(metadata.SourceFilePath.lexically_normal().generic_string());
        }

        bool registryChanged = false;

        // Moved outside the editor (Explorer, version control): an unregistered file while an asset of the same file name and type
        // is registered at a path that no longer exists is that asset, moved -- it keeps its handle, so whatever refers to it (an
        // Animator's graph, a mesh's material) keeps working, as Godot finds a moved resource by its UID. Built on first need.
        // An imported mesh (a cooked .nsmesh / .nmesh of a .gltf / .vox) moves with its model folder: its source and material base
        // path move by the same step (a model folder moved into Models/ keeps its mesh -- it used to be left unregistered).
        bool missingBuilt = false;
        std::unordered_map<std::string, std::vector<AssetHandle>> missingByName;
        auto adoptMoved = [&](const std::filesystem::path& relativePath, AssetType type)
        {
            if (!missingBuilt)
            {
                missingBuilt = true;
                for (const auto& [handle, metadata] : m_AssetRegistry)
                {
                    const bool selfContained = metadata.SourceFilePath.empty() || metadata.SourceFilePath == metadata.FilePath;
                    const bool importedMesh = !selfContained && (metadata.Type == AssetType::StaticMesh || metadata.Type == AssetType::Mesh);
                    std::error_code missingError;
                    if ((selfContained || importedMesh) && !metadata.FilePath.empty() && !std::filesystem::exists(assetDir / metadata.FilePath, missingError))
                        missingByName[metadata.FilePath.filename().generic_string()].push_back(handle);
                }
            }
            const auto found = missingByName.find(relativePath.filename().generic_string());
            if (found == missingByName.end())
                return false;
            AssetHandle match = 0;
            for (AssetHandle candidate : found->second)
            {
                if (m_AssetRegistry.at(candidate).Type != type)
                    continue;
                if (match != 0)
                    return false; // two missing assets of that name: which one moved here is not known
                match = candidate;
            }
            if (match == 0)
                return false;

            AssetMetadata& metadata = m_AssetRegistry.at(match);
            const bool imported = !metadata.SourceFilePath.empty() && metadata.SourceFilePath != metadata.FilePath;
            m_HandleByPath.erase(metadata.FilePath.lexically_normal().generic_string());
            if (std::find(metadata.FormerPaths.begin(), metadata.FormerPaths.end(), metadata.FilePath) == metadata.FormerPaths.end())
                metadata.FormerPaths.push_back(metadata.FilePath);
            NOX_CORE_INFO("[EditorAssetManager] '{}' was moved to '{}' outside the editor: it keeps its asset handle",
                          metadata.FilePath.generic_string(), relativePath.generic_string());
            if (imported)
            {
                // The step of the move: the folders before the part both paths end in (chr_knight/Meshes/x.nsmesh ->
                // Models/chr_knight/Meshes/x.nsmesh: "" -> "Models"), applied to the source and the material base.
                const std::filesystem::path oldPath = metadata.FilePath.lexically_normal();
                std::vector<std::filesystem::path> from(oldPath.begin(), oldPath.end());
                std::vector<std::filesystem::path> to(relativePath.begin(), relativePath.end());
                while (!from.empty() && !to.empty() && from.back() == to.back())
                {
                    from.pop_back();
                    to.pop_back();
                }
                auto rebase = [&](const std::filesystem::path& path) -> std::filesystem::path
                {
                    const std::filesystem::path normal = path.lexically_normal();
                    std::vector<std::filesystem::path> parts(normal.begin(), normal.end());
                    if (parts.size() < from.size() || !std::equal(from.begin(), from.end(), parts.begin()))
                        return path;
                    std::filesystem::path result;
                    for (const std::filesystem::path& part : to)
                        result /= part;
                    for (size_t i = from.size(); i < parts.size(); ++i)
                        result /= parts[i];
                    return result;
                };
                const std::filesystem::path movedSource = rebase(metadata.SourceFilePath);
                std::error_code sourceError;
                if (movedSource != metadata.SourceFilePath && std::filesystem::exists(assetDir / movedSource, sourceError))
                {
                    if (const auto old = m_HandleByPath.find(metadata.SourceFilePath.lexically_normal().generic_string());
                        old != m_HandleByPath.end() && old->second == match)
                        m_HandleByPath.erase(old);
                    NOX_CORE_INFO("[EditorAssetManager] its source '{}' moved to '{}'", metadata.SourceFilePath.generic_string(), movedSource.generic_string());
                    metadata.SourceFilePath = movedSource;
                }
                if (!metadata.MeshSettings.MaterialBasePath.empty())
                    metadata.MeshSettings.MaterialBasePath = rebase(metadata.MeshSettings.MaterialBasePath);
                metadata.FilePath = relativePath;
            }
            else
            {
                metadata.FilePath = relativePath;
                metadata.SourceFilePath = relativePath;
            }
            IndexPath(match, metadata);
            std::erase(found->second, match);
            return true;
        };

        for (const auto& entry : std::filesystem::recursive_directory_iterator(scanRoot, ec))
        {
            if (!entry.is_regular_file(ec)) continue;

            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".nox" || ext == ".nanim" || ext == ".nskel" || ext == ".nmat" ||
                ext == ".ntex" || ext == ".nanimgraph" || ext == ".naudiograph" || ext == ".nprefab" || ext == ".ntimeline" ||
                ext == ".ttf" || ext == ".otf" || ext == ".wav" || ext == ".ogg" || ext == ".flac" || ext == ".mp3" || ext == ".slang" || ext == ".nmatgraph" || ext == ".nvdb" || ext == ".vdb" || ext == ".nvfx" || ext == ".nui" || ext == ".nuib" ||
                ext == ".nspriteframes" || ext == ".ntileset" || ext == ".nvoxgen")
            {
                std::filesystem::path relativePath = entry.path().lexically_relative(assetDir).lexically_normal();

                // What a registered picture beside it was cooked into (Hero.png -> Hero.ntex) is that texture, not one of its own.
                if (ext == ".ntex" && std::ranges::any_of(std::array{ ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".hdr", ".dds", ".ktx2" }, [&](const char* source)
                    {
                        // (On disk is enough: the model that names the picture may be registered after this scan. A picture's cook lies
                        // beside it or in the Textures folder below it: GeneratedAssetPath.)
                        const std::filesystem::path beside = std::filesystem::path(relativePath).replace_extension(source);
                        std::error_code pictureError;
                        return registeredPaths.contains(beside.generic_string()) || std::filesystem::exists(assetDir / beside, pictureError) ||
                               (beside.parent_path().filename() == "Textures" &&
                                std::filesystem::exists(assetDir / beside.parent_path().parent_path() / beside.filename(), pictureError));
                    }))
                    continue;

                // insert() returning false means it was already registered.
                if (registeredPaths.insert(relativePath.generic_string()).second)
                {
                    if (adoptMoved(relativePath, GetAssetTypeFromExtension(ext)))
                    {
                        registryChanged = true;
                        continue;
                    }
                    // The same handle a runtime gives it when a script names the file first (HandleForPath).
                    AssetHandle newHandle = HandleForPath(relativePath);
                    if (m_AssetRegistry.contains(newHandle))
                        newHandle = AssetHandle(); // (a hash collision: random)
                    AssetMetadata metadata;
                    metadata.FilePath = relativePath;
                    metadata.SourceFilePath = relativePath;
                    metadata.Type = GetAssetTypeFromExtension(ext);

                    m_AssetRegistry[newHandle] = metadata;
                    IndexPath(newHandle, metadata);
                    registryChanged = true;
                    NOX_CORE_INFO("[EditorAssetManager] Auto-registered newly discovered asset: {}", relativePath.string());
                }
            }
            else if (ext == ".nsmesh" || ext == ".nmesh")
            {
                // A cooked mesh is registered by its import; an unregistered one here can only be a moved one (above). Anything else
                // (a cook in progress whose split import is not published yet) is left to its import.
                const std::filesystem::path relativePath = entry.path().lexically_relative(assetDir).lexically_normal();
                if (!registeredPaths.contains(relativePath.generic_string()) && adoptMoved(relativePath, GetAssetTypeFromExtension(ext)))
                {
                    registeredPaths.insert(relativePath.generic_string());
                    registryChanged = true;
                }
            }
        }

        if (registryChanged)
        {
            m_RegistryDirty = true; // written by Update(), not per load
        }
    }

    std::unique_ptr<FileLock> EditorAssetManager::LockProject(const std::filesystem::path& projectDirectory)
    {
        return FileLock::TryLock(projectDirectory / "Cache" / "Project.lock");
    }

    bool EditorAssetManager::DeserializeAssetRegistry()
    {
        try
        {
            return ReadAssetRegistry();
        }
        catch (const std::exception& e)
        {
            // The next registration writes the registry: what is in this one (every handle the scenes use) must not go with it.
            const std::filesystem::path path = Project::GetActiveAssetRegistryPath();
            std::filesystem::path kept = path;
            kept += ".unreadable";
            m_AssetRegistry.clear();
            m_HandleByPath.clear();
            m_RegistryUnreadable = true;
            std::error_code error;
            if (!m_ReadOnly)
                std::filesystem::copy_file(path, kept, std::filesystem::copy_options::overwrite_existing, error);
            NOX_CORE_ERROR("The asset registry '{}' cannot be read: {}{}", path.string(), e.what(),
                           m_ReadOnly ? std::string() : error ? ". It could not be copied: " + error.message() : ". It is kept as " + kept.filename().string());
            return false;
        }
    }

    bool EditorAssetManager::ReadAssetRegistry()
    {
        auto path = Project::GetActiveAssetRegistryPath();

        if (!VFS::Exists(path))
        {
            NOX_CORE_ERROR("Asset Registry file does not exist: {0}", path.string());
            return false;
        }
        
        const YAML::Node data = YAML::Load(VFS::ReadTextOrEmpty(path));
        auto rootNode = data["AssetRegistry"];
        if (!rootNode)
            return false;

        for (const auto& node : rootNode)
        {
            AssetHandle handle = node["Handle"].as<uint64_t>();
            auto& metadata = m_AssetRegistry[handle];
            metadata.FilePath = node["FilePath"].as<std::string>();
            if (node["SourceFilePath"])
                metadata.SourceFilePath = node["SourceFilePath"].as<std::string>();
            metadata.Type = AssetTypeFromString(node["Type"].as<std::string>());
            if (const YAML::Node former = node["FormerPaths"]; former && former.IsSequence())
            {
                for (const YAML::Node& path : former)
                    metadata.FormerPaths.emplace_back(path.as<std::string>());
            }
            
            // --- ADD THIS: Load TextureSpecification if present ---
            if (node["TextureSpec"])
            {
                auto specNode = node["TextureSpec"];
                if (specNode["Format"])
                    metadata.TextureSpec.format = ImageFormatFromString(specNode["Format"].as<std::string>());
                if (specNode["GenerateMips"])
                    metadata.TextureSpec.generateMips = specNode["GenerateMips"].as<bool>();
                if (specNode["Flip"])
                    metadata.TextureSpec.flip = specNode["Flip"].as<bool>();
                if (specNode["Compression"])
                {
                    const std::string compression = specNode["Compression"].as<std::string>();
                    metadata.TextureSpec.compression = compression == "Normalmap" ? TextureCompression::Normalmap
                                                     : compression == "Grayscale" ? TextureCompression::Grayscale
                                                                                  : TextureCompression::Default;
                }
                if (specNode["VirtualTexture"])
                {
                    const std::string mode = specNode["VirtualTexture"].as<std::string>();
                    metadata.TextureSpec.virtualTexture = mode == "On" ? VirtualTextureMode::On
                                                        : mode == "Off" ? VirtualTextureMode::Off
                                                                        : VirtualTextureMode::Auto;
                }
                metadata.TextureSpec.pixelArt = specNode["PixelArt"].as<bool>(false);
                metadata.TextureSpec.filter = metadata.TextureSpec.DefaultFilter();
                if (specNode["Filter"])
                    metadata.TextureSpec.filter = specNode["Filter"].as<std::string>() == "Nearest" ? TextureFilter::Nearest : TextureFilter::Linear;
            }
            // A picture registered as it is (no import into Textures/): it is its own source, so a change on disk cooks it again.
            if (metadata.Type == AssetType::Texture2D && metadata.SourceFilePath.empty() && metadata.FilePath.extension() != ".ntex")
                metadata.SourceFilePath = metadata.FilePath;

            if (const YAML::Node surface = node["PhysicalSurface"])
                metadata.PhysicalSurface = surface.as<std::string>();
            if (const YAML::Node slots = node["MaterialSlots"]; slots && slots.IsSequence())
            {
                for (const YAML::Node& slot : slots)
                    metadata.MaterialSlots.push_back(AssetHandle(slot.as<uint64_t>(0)));
            }
            if (const YAML::Node sockets = node["Sockets"]; sockets && sockets.IsSequence())
            {
                auto vec3 = [](const YAML::Node& value, glm::vec3 fallback)
                {
                    if (!value || !value.IsSequence() || value.size() != 3)
                        return fallback;
                    return glm::vec3(value[0].as<float>(fallback.x), value[1].as<float>(fallback.y), value[2].as<float>(fallback.z));
                };
                for (const YAML::Node& entry : sockets)
                {
                    SkeletonSocket socket;
                    socket.Name = entry["Name"].as<std::string>("");
                    socket.Bone = entry["Bone"].as<std::string>("");
                    socket.Offset = vec3(entry["Offset"], socket.Offset);
                    socket.RotationOffset = vec3(entry["RotationOffset"], socket.RotationOffset);
                    socket.Scale = vec3(entry["Scale"], socket.Scale);
                    if (!socket.Name.empty())
                        metadata.Sockets.push_back(std::move(socket));
                }
            }
            if (!metadata.Sockets.empty())
                BumpSkeletonSocketsVersion();
            if (const YAML::Node audioNode = node["AudioSettings"])
            {
                if (audioNode["LoadType"])
                    metadata.AudioSettings.LoadType = NoxAudio::AudioLoadTypeFromString(audioNode["LoadType"].as<std::string>());
                if (audioNode["AcousticMaterial"])
                    metadata.AudioSettings.Acoustic = NoxAudio::AcousticMaterialFromString(audioNode["AcousticMaterial"].as<std::string>());
                NoxAudio::AudioSoundSettings& sound = metadata.AudioSettings.Sound;
                sound.Priority = audioNode["Priority"].as<float>(sound.Priority);
                sound.MaxCount = audioNode["MaxCount"].as<uint32_t>(sound.MaxCount);
                if (audioNode["ConcurrencyRule"])
                    sound.Rule = NoxAudio::AudioConcurrencyRuleFromString(audioNode["ConcurrencyRule"].as<std::string>());
                sound.RetriggerTime = audioNode["RetriggerTime"].as<float>(sound.RetriggerTime);
            }

            if (auto settingsNode = node["MeshSettings"])
            {
                if (settingsNode["ImportStaticMeshes"])
                    metadata.MeshSettings.ImportStaticMeshes = settingsNode["ImportStaticMeshes"].as<bool>();
                if (settingsNode["ImportSkeletalMeshes"])
                    metadata.MeshSettings.ImportSkeletalMeshes = settingsNode["ImportSkeletalMeshes"].as<bool>();
                if (settingsNode["ImportAnimations"])
                    metadata.MeshSettings.ImportAnimations = settingsNode["ImportAnimations"].as<bool>();
                if (settingsNode["ImportSkinWeights"])
                    metadata.MeshSettings.ImportSkinWeights = settingsNode["ImportSkinWeights"].as<bool>();
                if (settingsNode["StaticCombine"])
                    metadata.MeshSettings.StaticCombine = static_cast<MeshCombineMode>(settingsNode["StaticCombine"].as<int>());
                if (settingsNode["SkeletalCombine"])
                    metadata.MeshSettings.SkeletalCombine = static_cast<MeshCombineMode>(settingsNode["SkeletalCombine"].as<int>());
                if (settingsNode["SourceMeshIndex"])
                    metadata.MeshSettings.SourceMeshIndex = settingsNode["SourceMeshIndex"].as<int32_t>();
                if (settingsNode["ImportScale"])
                    metadata.MeshSettings.ImportScale = settingsNode["ImportScale"].as<float>();
                if (settingsNode["MaterialBasePath"])
                    metadata.MeshSettings.MaterialBasePath = settingsNode["MaterialBasePath"].as<std::string>();
                if (settingsNode["VoxelOrigin"])
                    metadata.MeshSettings.VoxelOrigin = static_cast<VoxelPivot>(std::clamp(settingsNode["VoxelOrigin"].as<int>(), 0, 2));
                if (settingsNode["VoxelMergeFaces"])
                    metadata.MeshSettings.VoxelMergeFaces = settingsNode["VoxelMergeFaces"].as<bool>();
                if (settingsNode["VoxelEmissionScale"])
                    metadata.MeshSettings.VoxelEmissionScale = std::max(settingsNode["VoxelEmissionScale"].as<float>(), 0.0f);
            }
        }

        // Stale entries (docs/archive/Future.md item 14), as Unity treats a deleted source: what came from it goes with it.
        //  - neither the asset's file nor its source exists any more (deleted in the file explorer, left by an older import);
        //  - an imported asset (cooked mesh / texture) whose source is gone: the cooked file is a cache of something that no longer
        //    exists -- dropped, and the cooked file deleted;
        //  - the materials a deleted model's import generated (<model folder>/../Materials/<mesh>_*.nmat, MeshImporter::
        //    MaterialAssetPath): they live outside the model's folder, so deleting the folder left hundreds behind.
        // Deleting an entity never unregisters its assets (other entities, scenes, prefabs and the undo history may use them; their
        // memory is freed by UnloadUnusedAssets). Only when nothing of the registry exists at all is it a moved or unreachable asset
        // folder, left as it is (this used to apply as soon as half was missing -- deleting a model that was most of the project
        // removed nothing). The registry before the clean-up is kept next to it as .bak.
        bool registryPruned = false;
        if (!m_ReadOnly)
        {
            const std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
            std::error_code error;
            auto existsInAssets = [&](const std::filesystem::path& relative)
            {
                return !relative.empty() && std::filesystem::exists(assetDirectory / relative, error);
            };
            auto isMeshType = [](AssetType type)
            {
                return type == AssetType::Mesh || type == AssetType::StaticMesh || type == AssetType::MeshSource || type == AssetType::SkeletalMesh;
            };
            // The generated materials of a mesh: their folder and file name prefix (MeshImporter::MaterialAssetPath).
            auto materialPrefix = [](const AssetMetadata& mesh)
            {
                const std::filesystem::path base = mesh.MeshSettings.MaterialBasePath.empty() ? mesh.FilePath : std::filesystem::path(mesh.MeshSettings.MaterialBasePath);
                return std::make_pair((base.parent_path().parent_path() / "Materials").lexically_normal().generic_string(), base.stem().string() + "_");
            };

            std::unordered_set<AssetHandle> stale;
            std::vector<std::filesystem::path> orphanedFiles; // cooked caches and generated materials of deleted sources
            size_t existing = 0;
            for (const auto& [handle, metadata] : m_AssetRegistry)
            {
                const bool fileExists = existsInAssets(metadata.FilePath);
                const bool sourceExists = existsInAssets(metadata.SourceFilePath);
                if (fileExists || sourceExists)
                    ++existing;
                const bool imported = !metadata.SourceFilePath.empty() && metadata.SourceFilePath != metadata.FilePath;
                if (!fileExists && !sourceExists)
                    stale.insert(handle);
                else if (imported && fileExists && !sourceExists && (isMeshType(metadata.Type) || metadata.Type == AssetType::Texture2D))
                {
                    stale.insert(handle);
                    orphanedFiles.push_back(metadata.FilePath);
                }
            }

            if (existing == 0 && !m_AssetRegistry.empty())
            {
                NOX_CORE_WARN("Asset registry: none of its {} entries has a file in '{}' -- is the asset folder moved? Nothing was removed.",
                              m_AssetRegistry.size(), assetDirectory.generic_string());
                stale.clear();
                orphanedFiles.clear();
            }
            else if (!stale.empty())
            {
                // The generated materials of the meshes that went, unless a mesh that stays generates the same names.
                std::vector<std::pair<std::string, std::string>> gonePrefixes;
                std::vector<std::pair<std::string, std::string>> keptPrefixes;
                for (const auto& [handle, metadata] : m_AssetRegistry)
                {
                    if (isMeshType(metadata.Type))
                        (stale.contains(handle) ? gonePrefixes : keptPrefixes).push_back(materialPrefix(metadata));
                }
                if (!gonePrefixes.empty())
                {
                    for (const auto& [handle, metadata] : m_AssetRegistry)
                    {
                        if (metadata.Type != AssetType::Material || stale.contains(handle))
                            continue;
                        const std::string folder = metadata.FilePath.parent_path().lexically_normal().generic_string();
                        const std::string name = metadata.FilePath.filename().string();
                        auto matches = [&](const std::pair<std::string, std::string>& prefix)
                        {
                            return prefix.first == folder && name.rfind(prefix.second, 0) == 0;
                        };
                        if (std::none_of(gonePrefixes.begin(), gonePrefixes.end(), matches) ||
                            std::any_of(keptPrefixes.begin(), keptPrefixes.end(), matches))
                            continue;
                        stale.insert(handle);
                        if (existsInAssets(metadata.FilePath))
                            orphanedFiles.push_back(metadata.FilePath);
                    }
                }

                std::filesystem::path backup = path;
                backup += ".bak";
                std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing, error);
                size_t logged = 0;
                for (AssetHandle handle : stale)
                {
                    if (logged++ < 20)
                        NOX_CORE_INFO("Asset registry: removed '{}' (its source no longer exists)", m_AssetRegistry[handle].FilePath.generic_string());
                    m_AssetRegistry.erase(handle);
                }
                // The orphaned files themselves: only inside the asset folder, with a cooked file's hash beside it.
                size_t deleted = 0;
                for (const std::filesystem::path& relative : orphanedFiles)
                {
                    const std::filesystem::path file = (assetDirectory / relative).lexically_normal();
                    const std::string fileString = file.generic_string();
                    if (fileString.rfind(assetDirectory.lexically_normal().generic_string(), 0) != 0)
                        continue;
                    if (std::filesystem::remove(file, error))
                        ++deleted;
                    std::filesystem::remove(fileString + ".hash", error);
                }
                NOX_CORE_INFO("Asset registry: removed {} entries whose source no longer exists, deleted {} files left from them "
                              "(previous registry kept as {})", stale.size(), deleted, backup.filename().string());
                registryPruned = true;
            }
        }

        m_HandleByPath.clear();
        for (const auto& [indexedHandle, indexedMetadata] : m_AssetRegistry)
            IndexPath(indexedHandle, indexedMetadata);

        if (registryPruned)
            SerializeAssetRegistry();
        return true;
    }
}
