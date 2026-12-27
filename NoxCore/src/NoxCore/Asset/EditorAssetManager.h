#pragma once
#include <functional>

#include "AssetLoader.h"
#include "TextureStreamer.h"
#include "AssetManagerBase.h"
#include "AssetMetadata.h"
#include "AssetReferenceIndex.h"
#include <NoxTasks/JobSystem.h>

#include <chrono>
#include <map>
#include <set>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <NoxTasks/JobSystem.h>
#include "MeshImporter.h"
#include "NoxCore/Core/FileLock.h"
#include "NoxCore/Scene/ModelInstance.h"
#include "NoxCore/Utils/NOXWatcher.h"
#include "NoxCore/Utils/Utils.h"

namespace Nox
{
    using AssetRegistry = std::map<AssetHandle, AssetMetadata>;

    // EditorAssetManager::ImportChanged: one asset it cooked, or failed to.
    struct ImportedFile
    {
        std::filesystem::path Source; // both relative to the asset directory
        std::filesystem::path File;
        bool Ok = false;
        double Seconds = 0.0;
    };

    struct ImportChangedOptions
    {
        bool NewModels = false;                            // models nobody imported yet too, as the import dialog does untouched
        std::function<void(const ImportedFile&)> Progress; // called as each is done, from the thread that did it (one at a time)
    };

    struct ImportChangedReport
    {
        std::vector<ImportedFile> Files;
        std::vector<std::filesystem::path> NewModels; // models in the asset folder that are not imported (without NewModels above)
        size_t UpToDate = 0;
        size_t Failed = 0;
        double Seconds = 0.0;
    };
    
    class EditorAssetManager : public AssetManagerBase
    {
    public:
        EditorAssetManager() = default;

        virtual Ref<Asset> GetAsset(AssetHandle handle) override;
        virtual AssetState RequestAsset(AssetHandle handle) override;
        virtual Asset* FindLoadedAsset(AssetHandle handle) const override;
        
        virtual bool IsAssetHandleValid(AssetHandle handle) const override;
        virtual bool IsAssetLoaded(AssetHandle handle) const override;
        virtual bool HasAssetFailed(AssetHandle handle) const override { return m_FailedAssets.contains(handle); }
        virtual AssetType GetAssetType(AssetHandle handle) const override;
        virtual void AddMemoryAsset(AssetHandle handle, Ref<Asset> asset) override;
        virtual void RemoveMemoryAsset(AssetHandle handle) override;

        static AssetType GetAssetTypeFromExtension(const std::filesystem::path& extension);
        void Init();
        // Once per frame, main thread: reimports edited sources and publishes the background loads that finished.
        void Update();
        void ReimportAsset(AssetHandle handle, bool force = false);
        // Told every asset whose source file changed on disk (the file watcher: every asset made from that file, loaded or not), after
        // the loaded ones were reimported -- the editor draws their thumbnails again. Main thread.
        using SourcesChangedCallback = std::function<void(const std::vector<AssetHandle>&)>;
        void SetSourcesChangedCallback(SourcesChangedCallback callback) { m_SourcesChanged = std::move(callback); }
        // A sound's Load Type (Audio/AudioTypes.h): saved in the registry, and the clip reloaded with it if it is loaded (playing
        // voices keep the clip they started with).
        void SetAudioImportSettings(AssetHandle handle, const AudioImportSettings& settings);
        // An audio clip's or audio graph's priority and concurrency (AudioImportSettings::Sound).
        void SetSoundSettings(AssetHandle handle, const NoxAudio::AudioSoundSettings& settings);
        // A material's acoustic material (saved in the registry; the playing acoustic scene picks it up).
        void SetAcousticMaterial(AssetHandle handle, NoxAudio::AcousticMaterial material);
        // A material's physical surface (empty: Default); saved in the registry.
        void SetPhysicalSurface(AssetHandle handle, const std::string& surface);
        // A texture's Filter (Linear / Nearest): saved in the registry; the renderer re-packs the materials using it (no reimport).
        void SetTextureFilter(AssetHandle handle, TextureFilter filter);
        // A texture's Pixel Art setting (TextureSpecification::pixelArt), with the filter that goes with it: saved in the registry, the
        // texture is cooked again.
        void SetTexturePixelArt(AssetHandle handle, bool pixelArt);
        // A mesh's material slots set on the asset (the Mesh window, AssetMetadata::MaterialSlots), all of them: per submesh the material
        // it uses in place of its imported .nmat (0: the imported one). Kept in the registry (written within a second); a loaded mesh
        // takes them at once (the scenes then register the entities drawing it again: Scene::RefreshMeshEntities).
        void SetMeshMaterialSlots(AssetHandle handle, std::vector<AssetHandle> slots);
        // A skeleton's sockets (AssetMetadata::Sockets), all of them; kept in the registry (written within a second). Bone Socket
        // components find them by name.
        void SetSkeletonSockets(AssetHandle handle, std::vector<SkeletonSocket> sockets);
        // Unsaved edits of a mesh's material slots and a skeleton's sockets (the Mesh window's Save / Revert, Unreal's dirty
        // package): while an entry is held, the registry file keeps its slots and sockets as they were last saved, while the
        // changes still apply in memory at once (the preview, the scene's entities). A hold is counted: every window showing the
        // entry holds it (two Mesh windows of meshes that share one skeleton hold that skeleton twice and edit the same sockets),
        // and it ends when the last one releases it. SaveHeldEdits writes the current values, RevertHeldEdits puts the saved
        // ones back (the loaded mesh and the scenes too); the hold stays for the next edit. Packaging also takes the saved values.
        void HoldSavedEdits(AssetHandle handle);
        void ReleaseHeldEdits(AssetHandle handle); // the last release ends the hold (unsaved edits then stay in the file's next write)
        uint32_t HeldEditHolders(AssetHandle handle) const;
        bool HasUnsavedEdits(AssetHandle handle) const; // held, and the slots or sockets differ from the saved ones
        void SaveHeldEdits(AssetHandle handle); // (no unsaved edits: nothing is written)
        void RevertHeldEdits(AssetHandle handle);
        
        void ImportAsset(const std::filesystem::path& sourcePath, const std::filesystem::path& destPath, AssetType targetType = AssetType::None, const MeshImportSettings& meshSettings = {});
        // Cooks every model and picture whose source changed since its last cook (or that has none), all of them and at once, and returns when
        // they are done. Needs a JobSystem but no renderer: NoxEditor --import. Main thread; nothing may be loaded or loading.
        ImportChangedReport ImportChanged(const ImportChangedOptions& options = {});
        // The project's registry file is there but could not be read (it is kept as <name>.unreadable).
        bool IsRegistryUnreadable() const { return m_RegistryUnreadable; }
        // Held by the program that edits the project (the editor from Init on, ImportChanged's command): null when another one does.
        static std::unique_ptr<FileLock> LockProject(const std::filesystem::path& projectDirectory);
        // Registers an asset file that already exists (relative to the asset directory) and returns its handle.
        AssetHandle RegisterExistingFile(const std::filesystem::path& relativePath, AssetType type);
        // A background cook of this source file (relative to the asset directory) is still running: its per-mesh assets are not
        // registered yet (PublishSplitImports registers them once it finished).
        bool IsCookingImport(const std::filesystem::path& sourcePath) const;
        // The editor itself just wrote this asset's source file (the Material Editor saving a .nmat on every change, an MCP
        // set_material): the file watcher's event for it is then no change -- the asset in memory already holds what was written,
        // and reimporting it would only replace it with a copy read back from the file.
        void NoteSourceWritten(AssetHandle handle);
        // Registers a file a tool wrote in its final, cooked form (an .nsmesh, an .ntex: no source, it is its own cook), or returns
        // the handle already registered at that path. Without writing the registry: the caller does once after a batch.
        AssetHandle RegisterGeneratedFile(const std::filesystem::path& relativePath, AssetType type);
        // Renames an asset's file (same folder) with its companions (a texture's source and .ntex, the .hash files), keeping its
        // handle; its old path stays an alias (FormerPaths) for what names it by path. False when the name is invalid or taken.
        bool RenameAsset(AssetHandle handle, const std::string& newName);
        // A skeletal mesh asset's skeleton (0: none) -- the one placing it gives its Animator.
        AssetHandle FindSkeletonOf(AssetHandle mesh) const;
        // Prefabs, graphs, timelines, materials, textures and meshes (not scenes, nor a model's skeletons and clips).
        bool CanRename(AssetHandle handle) const;
        // Moves an asset (what CanRename allows) into another folder, relative to the asset directory, the same way.
        bool MoveAsset(AssetHandle handle, const std::filesystem::path& relativeFolder);
        // Deletes the asset's file, its source when nothing else is made from it, and its registry entry; a loaded copy is
        // dropped (entities still using it keep theirs until they let go of it).
        bool DeleteAsset(AssetHandle handle);
        // Every reference to `from` in the project's files (scenes, prefabs, graphs, timelines: they name assets by handle) now
        // names `to`, of the same type; how many files changed. The open scenes are the caller's (Content Browser callback).
        size_t ReplaceReferences(AssetHandle from, AssetHandle to);
        // Who uses an asset, from the project's files: scenes, prefabs, animation graphs and the project name assets by handle;
        // materials and meshes name textures by path; scripts name assets by path; the materials, skeleton and clips cooked
        // from a model belong to its mesh by name. Relative paths of the files that use it (the open scene's unsaved state
        // is the caller's to add). Reads the files: meant for a user's action, not every frame.
        std::vector<std::filesystem::path> FindReferences(AssetHandle handle) const;
        // The same from a copy of the registry: safe on a worker thread (it reads only `registry` and the files), so the editor
        // can look while it keeps drawing. Files that cannot name the asset are not read at all (a cooked mesh carries its
        // materials' textures, never another material), and a file is searched for the asset's handle and file name instead of
        // being indexed whole.
        // `index`: the project's reference cache (GetReferenceIndex); without one, the files are searched.
        static std::vector<std::filesystem::path> FindReferencesIn(const AssetRegistry& registry, AssetHandle handle,
                                                                   const std::filesystem::path& assetDirectory,
                                                                   const std::filesystem::path& projectDirectory,
                                                                   const std::shared_ptr<AssetReferenceIndex>& index = nullptr);
        // What every file that can name assets names, cached (AssetReferenceIndex): built in the background when the project opens.
        const std::shared_ptr<AssetReferenceIndex>& GetReferenceIndex() const { return m_ReferenceIndex; }
        // Registered assets nothing uses, by the same rules (scenes are where use starts, so never listed).
        std::vector<AssetHandle> FindUnusedAssets() const;
        // Every asset the roots need, transitively, by the same rules read forwards (what their files name, what a mesh owns by name),
        // plus the assets cooked from the same model as a mesh (a model instance spawns its siblings) and extra path / handle tokens
        // (scripts naming prefabs). For packaging a game (Build > Package Game).
        // `unnamed`: those that nothing names, taken only because they come from the same model as one that is used.
        std::unordered_set<AssetHandle> CollectDependencies(const std::vector<AssetHandle>& roots, const std::vector<std::filesystem::path>& extraTokenFiles, std::unordered_set<AssetHandle>* unnamed = nullptr) const;
        // The registry with only these assets, written to `path` (a packaged game's registry).
        void SerializeAssetRegistry(const std::filesystem::path& path, const std::unordered_set<AssetHandle>& handles) const;
        // Its text (Package Game reads it on the main thread and writes it from its worker).
        std::string AssetRegistryText(const std::unordered_set<AssetHandle>& handles) const;
        // The registered asset of this type at a path under the asset directory (or as its source), 0 when there is none.
        AssetHandle FindHandleByPath(const std::filesystem::path& path, AssetType type) const override;
        AssetHandle ResolvePath(const std::filesystem::path& path, AssetType type) override;
        // The handle a file found outside the editor is registered under: derived from its path, so every program that registers it
        // (the editor's scan, a runtime resolving a script's path) gives it the same one -- a server and its clients agree on a
        // prefab they never saw in the editor.
        static AssetHandle HandleForPath(const std::filesystem::path& relativePath);
        // Imports a glTF like Unreal: the file's content decides the assets -- skinned meshes become a skeletal mesh
        // (destPath with .nmesh, plus skeleton and clips), the rest a static mesh (.nsmesh); a file with both gets both.
        // False when the settings leave nothing to import. Cooking and loading happen in the background.
        bool ImportModel(const std::filesystem::path& sourcePath, const std::filesystem::path& destPath, const MeshImportSettings& settings);
        // New overload for textures with custom spec (also void)
        void ImportAsset(const std::filesystem::path& sourcePath, const TextureSpecification& spec, const std::filesystem::path& destPath = {});
        
        AssetMetadata GetMetadata(AssetHandle handle) const override;
        size_t GetAssetCount() const override { return m_AssetRegistry.size(); }
        const std::filesystem::path GetFilePath(AssetHandle handle) const;

        const AssetRegistry& GetAssetRegistry() const { return m_AssetRegistry; }

        void Shutdown();

        // Mark-and-sweep: everything reachable from referencedAssets (the handles live scenes use)
        // stays loaded, including dependencies (mesh -> materials -> textures). Every other loaded
        // mesh/material/texture/animation that nothing else holds a Ref to is unloaded, its GPU
        // resources released once in-flight frames are done. Returns the number unloaded.
        size_t UnloadUnusedAssets(const std::unordered_set<AssetHandle>& referencedAssets);
        // True once when the background loads a sweep ran during have all finished: what they loaded may be unused
        // already (e.g. Bistro deleted while it streamed in), so the caller sweeps again.
        bool ConsumeLoadsSettledAfterSweep();

        // For the editor's status bar.
        size_t GetLoadingCount() const { return m_Loader.GetLoadCount(); }
        size_t GetLoadedAssetCount() const { return m_LoadedAssets.size(); }
        // Model imports cooking in the background (Do Not Combine): how many, and the meshes cooked of those known so far.
        struct ImportProgress
        {
            size_t Imports = 0;
            uint32_t Done = 0;
            uint32_t Total = 0;
        };
        ImportProgress GetImportProgress() const;
        // Import Into Level requests whose meshes are cooked and registered: the editor places each in its scene (once).
        std::vector<ModelInstance::LevelDescription> ConsumeLevelImports() { return std::exchange(m_FinishedLevelImports, {}); }
        size_t GetStreamingCount() const { return m_Streamer.GetStreamingCount(); }
        TextureStreamer& GetTextureStreamer() { return m_Streamer; }
        uint64_t GetPendingUploadBytes() const { return m_Loader.GetPendingUploadBytes() + m_Streamer.GetPendingUploadBytes(); }
        
        void SerializeAssetRegistry();
        // The deferred write (Update, once a second while the registry changed): copied here, written on a worker.
        void SerializeAssetRegistryAsync();
        bool DeserializeAssetRegistry();
        // Registers cooked files (.nanim/.nskel/.nmat/...) that aren't in the registry yet. Scans only
        // relativeDirectory (relative to the asset directory) when given, the whole asset tree otherwise.
        void ScanAndRegisterNewAssets(const std::filesystem::path& relativeDirectory = {});

        // RuntimeAssetManager: loads only, never writes or watches the project.
        bool IsReadOnly() const { return m_ReadOnly; }
        // A model was cooked: its skeleton, clips and pictures that were loaded (or asked for and missing) are read again now, before
        // anything draws the new mesh. A mesh with the bones of the file before it is torn apart.
        void RereadCookedWith(const AssetMetadata& mesh);

    protected:
        struct ReadOnlyTag {};
        explicit EditorAssetManager(ReadOnlyTag) : m_ReadOnly(true) {}
        
    private:
        bool RelocateAsset(AssetHandle handle, const std::filesystem::path& relativeFolder, const std::string& newStem);
        void OnAssetModifiedOnDisk(const std::filesystem::path& absolutePath);
        void ImportMeshTextures(const Ref<Asset>& meshAsset);
        void ImportMeshMaterials(const Ref<Asset>& meshAsset, const AssetMetadata& meshMetadata);
        void PublishLoadedAssets();
        // Registers the per-mesh static assets of finished ImportModel split cooks (Do Not Combine).
        void PublishSplitImports();
        // Adds a registry entry without loading anything (the caller writes the registry file).
        AssetHandle RegisterAsset(const AssetMetadata& metadata);
        static AssetMetadata TextureMetadata(const std::filesystem::path& sourcePath, const TextureSpecification& spec, const std::filesystem::path& destPath);
        // The skeleton and clips cooked from the same glTF, for model instances to animate with.
        void LinkImportedAssets(const Ref<Asset>& meshAsset, const AssetMetadata& meshMetadata);
    private:
        Utils::NOXWatcher m_AssetWatcher;
        std::shared_ptr<AssetReferenceIndex> m_ReferenceIndex;
        
        // Filled by the watcher thread, drained by Update() on the main thread.
        std::vector<std::filesystem::path> m_PendingModifiedPaths;
        std::mutex m_ReimportMutex;

        struct LevelGroup
        {
            uint32_t Remaining = 0; // jobs still to finish
            bool HasStructure = false; // the level's nodes, lights and cameras are filled in
            ModelInstance::LevelDescription Level;
        };

        // Do Not Combine imports cooking every static mesh of a file into its own asset in the background.
        struct PendingSplitImport
        {
            NoxTasks::TaskFuture<std::vector<MeshImporter::SplitMesh>> Job;
            AssetMetadata MaterialBase; // only its path (the .nmat files are named after it) and source are used
            std::shared_ptr<std::atomic<uint32_t>> Total; // meshes to cook (0 while the glTF is still being parsed)
            std::shared_ptr<std::atomic<uint32_t>> Done;
            bool Skinned = false; // the meshes being split are skinned ones (skeletal meshes)
            AssetHandle SkeletalAsset = 0;
            std::shared_ptr<MeshImporter::SplitLevel> Level;
            // Import Into Level: the static and the skinned jobs of one file share a group, and the level is placed when the
            // last of them has finished (each adds its per-mesh assets to it).
            std::shared_ptr<LevelGroup> Group;
        };
        std::vector<PendingSplitImport> m_PendingSplitImports;
        std::vector<ModelInstance::LevelDescription> m_FinishedLevelImports;
        
        AssetRegistry m_AssetRegistry;
        // Normalized file / source path -> handle, for every registry entry, kept in step with the registry. A model load
        // used to walk the whole registry (thousands of entries, two path normalizations each) to find its textures and
        // materials; with hundreds of per-mesh assets that was most of the time streaming took.
        std::unordered_map<std::string, AssetHandle> m_HandleByPath;
        // Registrations made while models load (textures, materials) are written to disk once a second, not once per load:
        // hundreds of per-mesh loads each rewriting the whole registry file was most of a big import's time.
        bool m_RegistryDirty = false;
        bool m_RegistryUnreadable = false;
        bool m_CookOnly = false; // ImportChanged is running: a registered asset is not loaded
        std::unique_ptr<FileLock> m_ProjectLock; // (Init)
        bool ReadAssetRegistry();
        // HoldSavedEdits: an entry's slots and sockets as the registry file keeps them while it has unsaved edits.
        struct SavedEdits
        {
            std::vector<AssetHandle> MaterialSlots;
            std::vector<SkeletonSocket> Sockets;
            uint32_t Holders = 0; // HoldSavedEdits calls not yet released
        };
        std::unordered_map<AssetHandle, SavedEdits> m_SavedEdits;
        // The entry as the registry file writes it: with its saved slots and sockets while it has unsaved edits.
        AssetMetadata EntryToWrite(AssetHandle handle, const AssetMetadata& metadata) const;
        std::chrono::steady_clock::time_point m_RegistryWritten = std::chrono::steady_clock::now();
        NoxTasks::TaskFuture<void> m_RegistryWrite; // SerializeAssetRegistryAsync's, until done
        void IndexPath(AssetHandle handle, const AssetMetadata& metadata);
        AssetMap m_LoadedAssets;
        AssetMap m_MemoryAssets; // AddMemoryAsset: no file, no registry entry

        // Background loads (RequestAsset) until they are published into m_LoadedAssets.
        AssetLoader m_Loader;
        // Streamed textures moving between mip residencies (§5.12).
        TextureStreamer m_Streamer;
        // Loads that failed are not retried on every request (entities keep requesting what they miss); a reimport
        // clears the entry.
        std::unordered_set<AssetHandle> m_FailedAssets;
        // Loads that began before their model was cooked again (RereadCookedWith): asked for once more when they finish.
        std::unordered_set<AssetHandle> m_RereadWhenLoaded;
        bool m_SweepDuringLoads = false;

        // Last content-hash seen for each asset's source file. Lets ReimportAsset tell a genuine
        // on-disk edit apart from a spurious file-watcher event caused by our own cooker writing
        // derived files (extracted textures, .nmesh/.hash/.nmat) into the same watched directory tree.
        std::unordered_map<AssetHandle, XXH128_hash_t> m_LastKnownSourceHash;

        // Material texture path -> texture handle, for UnloadUnusedAssets. Resolving a path needs
        // std::filesystem::relative (disk access per call); Bistro alone has ~1500 such paths, so
        // re-resolving them on every sweep froze the editor. Handles are stable, so hits are cached.
        std::unordered_map<std::string, AssetHandle> m_TexturePathCache;
        // Paths with no texture asset yet; only valid while the registry hasn't changed size.
        std::unordered_set<std::string> m_TexturePathMisses;
        size_t m_TexturePathMissesRegistrySize = 0;

        bool m_ReadOnly = false;
        SourcesChangedCallback m_SourcesChanged;
    };
}
