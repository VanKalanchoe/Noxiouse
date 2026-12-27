# pragma once

#include <string>
#include <string_view>
#include <vector>

#include "NoxCore/Core/core.h"
#include "NoxCore/Core/Version.h"

#include "NoxCore/Asset/RuntimeAssetManager.h"
#include "NoxCore/Asset/EditorAssetManager.h"
#include "NoxCore/Project/ProjectRendererSettings.h"

namespace Nox
{
    // Where a project's mixer is when its .nproject does not say (docs/plans/Audio_Architecture_Plan_2026.md §7).
    inline constexpr const char* kDefaultAudioMixerPath = "Audio/Mixer.nmixer";

    // A mapping context every scene of the game starts with (Project Settings > Input; Unreal's default mapping contexts).
    struct ProjectInputContext
    {
        AssetHandle Context = 0; // an input mapping context (.ninputcontext)
        int Priority = 0;
        bool operator==(const ProjectInputContext&) const = default;
    };

    // What the packaged game offers its players (File > Package Game, NoxEditor --package): it belongs to the project, never to the computer
    // that packages it -- a game made on a computer without an NVIDIA card still has DLSS for the players who have one.
    struct ProjectPackagingSettings
    {
        bool DLSS = true;                // NVIDIA DLSS and Reflex; on other cards the game runs without them
        bool RayReconstruction = true;   // DLSS Ray Reconstruction (needs DLSS)
        bool RayTracingDenoiser = true;  // NRD: ray-traced shadows, reflections and GI without Ray Reconstruction
        bool Networking = true;          // multiplayer (a dedicated server always has it)
        bool SpatialAudio = true;        // Steam Audio: sounds behind walls, reverb, headphone 3D; without it 3D sounds are panned
        bool DirectX12 = false;          // --dx12 works in the game: its shaders are there twice, for Vulkan and DirectX 12
        bool CompressSounds = true;      // .wav and .flac are Ogg Vorbis in the game
        bool SelfContainedDotNet = true; // the .NET runtime comes with the game; off: players must have installed .NET 10
        bool operator==(const ProjectPackagingSettings&) const = default;
    };

    struct ProjectConfig
    {
        std::string Name = "Untitled";
        // What the file says (kProjectFormatVersion when it is saved) and the engine version that last saved it (Version.h).
        int FormatVersion = kProjectFormatVersion;
        std::string EngineVersion;

        AssetHandle StartScene;

        std::filesystem::path AssetDirectory;
        std::filesystem::path AssetRegistryPath; // Relative to AssetDirectory
        // The C# scripts' folder, relative to the project folder (Unreal's Source/ beside Content/): its .csproj and .cs files, never
        // build output (obj goes to Intermediate/Scripts/, the dll to Binaries/Scripts/). Empty: a project made before 2026-12-18,
        // whose scripts are still in Assets/Scripts (NoxEditor moves them when it opens the project).
        std::filesystem::path ScriptsDirectory;
        // The game's script assembly. Its file name names the assembly; the path is relative to the project folder when
        // ScriptsDirectory is set (Binaries/Scripts/<Name>.dll), else to the asset folder (the old Scripts/Binaries/<Name>.dll).
        std::filesystem::path ScriptModulePath;
        // Optional editor-only script assembly (GS0: <Scripts>/Editor/; relative like ScriptModulePath); empty auto-discovers <AssemblyName>.Editor.dll.
        std::filesystem::path EditorScriptModulePath;
        // Optional engine modules enabled for this project (GS0: e.g. Navigation, Spline, PlacementGrid, DistributionGraph, Voxel).
        // Empty means all built-in optional modules are available (backward-compatible default; subsystems stay lazy-initialized).
        std::vector<std::string> Modules;
        // Optional per-project native plugins (GS0/GS8: shared library names/paths under <Project>/Plugins/).
        std::vector<std::string> Plugins;

        // World units per meter (docs/plans/Units_And_World_Tools_Plan_2026.md, U6): 100 = 1 unit is 1 cm (like UE5), the project default.
        // 1 (meters) was the default through U1-U5 while the tools were being built; existing scenes/prefabs built under it are not
        // converted (no compatibility tooling) -- re-place / re-tune them by hand after re-importing assets.
        float WorldUnitsPerMeter = 100.0f;
        // How the editor writes lengths in its readouts (Inspector, Content Browser, Measure Tool): "cm", "m", "auto" (cm below one
        // metre, m above) or "units" (the world's own, a 2D game's pixels). Project Settings > Editor > Units.
        std::string DisplayUnit = "cm";

        // The renderer's quality preset the project opens with (Renderer::RenderQuality by name): "Auto" picks the one this GPU
        // should run (Renderer::GetRecommendedQuality); "Custom" leaves the renderer's own defaults.
        std::string RenderQuality = "Auto";
        // Whether the game has ray tracing (Unreal's Support Hardware Ray Tracing). On: its shaders are in the package beside the raster ones,
        // and each player's graphics card and quality decide at the start which are prepared. Off: they are not in the package, and the ray
        // traced presets run as raster ones.
        bool RayTracing = true;
        // Rendering style (docs/plans/Stylized_Rendering_And_Material_Graph_Plan_2026-11.md step 6): "Physical" (PBR default, flags Toon /
        // Custom Lit materials in Project Settings and the Material Editor) or "Stylized".
        std::string RenderingStyle = "Physical";
        // How sprites, tiles and 2D particles read their textures when neither they nor the texture say (SpriteFilter::ProjectDefault):
        // "Linear" (smooth) or "Nearest" (hard pixels). Pixel art textures are read with hard pixels either way.
        std::string SpriteFilter = "Linear";
        // Settings kept on top of the preset (ray tracing resolution, GI, ...), and the packaged game's window mode.
        ProjectRendererSettings Renderer;
        std::string WindowMode = kDefaultWindowMode;
        ProjectPackagingSettings Packaging;
        // The mixer every sound plays through (.nmixer, relative to AssetDirectory): its buses, effects and snapshots.
        std::filesystem::path AudioMixer = kDefaultAudioMixerPath;
        // Unreal's Physical Surface types (Project Settings > Physics): the names materials and bodies pick from; "Default" is
        // always there (what a surface without one is).
        std::vector<std::string> PhysicalSurfaces = { "Default", "Concrete", "Stone", "Grass", "Dirt", "Sand", "Gravel", "Wood",
                                                      "Metal", "Water", "Snow", "Carpet", "Tile", "Glass" };
        // Input (NoxCore/Input/InputSystem.h): the mapping contexts active when a scene starts playing.
        std::vector<ProjectInputContext> InputContexts;
        // Who makes the game: with the name, where a player's settings and saves go (GetPlayerDataDirectory). Empty: "Nox".
        std::string Company;

        // Project Settings > Description (Unreal's Project > Description): what players see of the packaged game.
        std::string DisplayName;      // the game's name in its window title and executable details; empty: Name
        std::string Version = "1.0.0"; // major.minor[.patch[.build]] (ParseVersionNumbers): the executable's version, C# Game.Version
        std::string Copyright;        // the executable's copyright line ("(c) 2026 My Studio")
        // A PNG relative to the project folder (Icon.png at the project's root when picked from elsewhere): the game window's icon and, on Windows, the
        // packaged executable's (written into it at packaging, sizes 16 to 256). Empty: none.
        std::filesystem::path Icon;
        // The game window's size in pixels when it is Windowed, until the player picks another (PlayerSettings); fitted to the screen.
        uint32_t ResolutionWidth = 1920;
        uint32_t ResolutionHeight = 1080;

        const std::string& GetDisplayName() const { return DisplayName.empty() ? Name : DisplayName; }
        bool IsModuleEnabled(std::string_view moduleName) const
        {
            if (Modules.empty())
                return true;
            for (const std::string& mod : Modules)
                if (mod == moduleName)
                    return true;
            return false;
        }
    };
    
    class Project : public RefCounted
    {
    public:
        static const std::filesystem::path& GetProjectDirectory()
        {
            NOX_CORE_ASSERT(s_ActiveProject, "No active project");
            return s_ActiveProject->m_ProjectDirectory;
        }
        
        static std::filesystem::path GetAssetDirectory()
        {
            NOX_CORE_ASSERT(s_ActiveProject, "No active project");
            return GetProjectDirectory() / s_ActiveProject->m_Config.AssetDirectory;
        }

        static std::filesystem::path GetAssetRegistryPath()
        {
            NOX_CORE_ASSERT(s_ActiveProject, "No active project");
            return GetAssetDirectory() / s_ActiveProject->m_Config.AssetRegistryPath;
        }
        
        // todo move to asset manager when we have one
        static std::filesystem::path GetAssetFileSystemPath(const std::filesystem::path& path)
        {
            NOX_CORE_ASSERT(s_ActiveProject, "No active project");
            return GetAssetDirectory() / path;
        }

        std::filesystem::path GetAssetAbsolutePath(const std::filesystem::path& path);

        static const std::filesystem::path& GetActiveProjectDirectory()
        {
            NOX_CORE_ASSERT(s_ActiveProject);
            return s_ActiveProject->GetProjectDirectory();
        }

        static std::filesystem::path GetActiveAssetDirectory()
        {
            NOX_CORE_ASSERT(s_ActiveProject);
            return s_ActiveProject->GetAssetDirectory();
        }

        static std::filesystem::path GetActiveAssetRegistryPath()
        {
            NOX_CORE_ASSERT(s_ActiveProject);
            return s_ActiveProject->GetAssetRegistryPath();
        }

        // The C# scripts' folder (ProjectConfig::ScriptsDirectory; the old Assets/Scripts for a project not moved yet).
        static std::filesystem::path GetActiveScriptsDirectory()
        {
            NOX_CORE_ASSERT(s_ActiveProject);
            const std::filesystem::path& scripts = s_ActiveProject->m_Config.ScriptsDirectory;
            return scripts.empty() ? GetAssetDirectory() / "Scripts" : GetProjectDirectory() / scripts;
        }
        // What ScriptModulePath / EditorScriptModulePath are relative to: the project folder in the 2026-12-18 layout, else the asset folder.
        static std::filesystem::path GetActiveScriptModuleBase()
        {
            NOX_CORE_ASSERT(s_ActiveProject);
            return s_ActiveProject->m_Config.ScriptsDirectory.empty() ? GetAssetDirectory() : GetProjectDirectory();
        }

        // TODO(Yan): move to asset manager when we have one
        static std::filesystem::path GetActiveAssetFileSystemPath(const std::filesystem::path& path)
        {
            NOX_CORE_ASSERT(s_ActiveProject);
            return s_ActiveProject->GetAssetFileSystemPath(path);
        }
        
        ProjectConfig& GetConfig() { return m_Config; }
        // The .nproj it was loaded from or last saved to (empty for a project made with New() and never saved).
        const std::filesystem::path& GetProjectFile() const { return m_ProjectFile; }

        static Ref<Project> GetActive() { return s_ActiveProject; }
        static bool IsActiveModuleEnabled(std::string_view moduleName)
        {
            return !s_ActiveProject || s_ActiveProject->m_Config.IsModuleEnabled(moduleName);
        }
        // No Ref/shared_ptr copies: asset lookups run from many tasks per frame, and copying those handles writes the
        // same two reference counts from every thread.
        static AssetManagerBase& GetActiveAssetManager()
        {
            NOX_CORE_ASSERT(s_ActiveProject);
            return *s_ActiveProject->m_AssetManager;
        }
        std::shared_ptr<AssetManagerBase> GetAssetManager() { return m_AssetManager; }
        std::shared_ptr<RuntimeAssetManager> GetRuntimeAssetManager() { return std::static_pointer_cast<RuntimeAssetManager>(m_AssetManager); }
        std::shared_ptr<EditorAssetManager> GetEditorAssetManager() { return std::static_pointer_cast<EditorAssetManager>(m_AssetManager); }

        // True when loaded for a game (NoxRuntime: the read-only RuntimeAssetManager), false in the editor.
        bool IsRuntime() const { return m_IsRuntime; }
        // The folder a player's own files go in -- key bindings (InputBindings.yaml), settings, save games: in a game, the OS's
        // per-user folder for it (SDL_GetPrefPath(Company, Name): %APPDATA%/<Company>/<Name>/ on Windows, ~/.local/share/<Company>/<Name>/
        // on Linux); in the editor, <Project>/Saved/Player/ (Play does not touch a player's real files; Unreal's Saved/ too). Made
        // when missing; empty without a project or when the folder cannot be made.
        static std::filesystem::path GetPlayerDataDirectory();
        // The same for a project that is not loaded (NoxRuntime reads its player's settings before the window exists).
        static std::filesystem::path GetPlayerDataDirectory(const ProjectConfig& config, const std::filesystem::path& projectDirectory, bool runtime);

        static Ref<Project> New();
        // `runtime`: the player's read-only RuntimeAssetManager instead of the editor's.
        static Ref<Project> Load(const std::filesystem::path& path, bool runtime = false);
        static bool SaveActive(const std::filesystem::path& path);
        // Back into the file it was loaded from.
        static bool SaveActive();
        // No project is active any more (the editor going back to the Project Manager). The caller shut its asset manager down first.
        static void CloseActive() { s_ActiveProject = nullptr; }

    private:
        ProjectConfig m_Config;
        std::filesystem::path m_ProjectDirectory;
        std::filesystem::path m_ProjectFile;
        std::shared_ptr<AssetManagerBase> m_AssetManager;
        bool m_IsRuntime = false;

        inline static Ref<Project> s_ActiveProject;
    };
}
