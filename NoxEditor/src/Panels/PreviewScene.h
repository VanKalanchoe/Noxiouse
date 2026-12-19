#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "NoxCore/Core/Ref.h"

namespace NoxUI
{
    class UIContext;
    class UIStackBox;
}

namespace Nox
{
    // The scene the asset windows show their asset in (the Material, Mesh, Animation Clip and graph windows), as Unreal Engine's
    // asset editors do: a floor under the asset, a directional light that casts shadows, sky lighting from an environment and that
    // environment drawn behind. The fields are UE's Preview Scene Settings (FPreviewSceneProfile): the names of the Lighting
    // section as its docs show them (Use Sky Lighting, Directional Light Intensity / Color, Sky Light Intensity, Rotate Sky and
    // Directional Lighting), and of its Environment section (Show Environment, Show Floor, Environment Cube Map, Lighting Rig
    // Rotation, Rotation Speed). Not built: UE's Environment Color / Environment Intensity (the constant ambient light used when
    // Use Sky Lighting is off) and Post Processing.
    struct PreviewSceneProfile
    {
        std::string Name = "Default";
        // Saved in the project's Config/PreviewSceneProfiles.yaml (for everyone who opens the project: UE's Shared Profile, kept in
        // DefaultEditor.ini), else in Saved/Config/PreviewSceneProfiles.yaml (this machine only).
        bool Shared = false;

        bool UseSkyLighting = true;
        float DirectionalLightIntensity = 10.0f; // lux (a new scene's sun: DefaultSkySunIntensity)
        glm::vec3 DirectionalLightColor{ 1.0f };
        float SkyLightIntensity = 1.0f;
        bool RotateSkyAndDirectionalLighting = false;
        float RotationSpeed = 2.0f;      // degrees a second, while Rotate Sky and Directional Lighting is on
        float LightingRigRotation = 0.0f; // degrees round world up: the environment and the light together
        // Where the directional light comes from, before the rig rotation (degrees: yaw round world up from +Z towards +X, pitch
        // above the horizon). L + drag in a preview turns it. A new scene's sun by default.
        float LightYaw = 0.0f;
        float LightPitch = 0.0f;

        bool ShowEnvironment = true;
        bool ShowFloor = true;
        // UE's Static Mesh editor: "Grid: Toggles visibility of the grid in the Preview panel". Off by default: the floor's own tiles
        // are the grid (PreviewFloor), the editor's lines on top of them doubled them.
        bool ShowGrid = false;
        // An .hdr panorama or a .dds cubemap, relative to the project's Assets folder; empty: the default environment
        // (DefaultPreviewEnvironment), else the sky of a new scene.
        std::string EnvironmentCubeMap;

        PreviewSceneProfile();
        bool operator==(const PreviewSceneProfile&) const = default;
    };

    // The profiles of the open project (UE: the Profile drop-down, Add Profile, Remove Profile under Preview Scene Settings). Every
    // asset window shows the current one. Saved a moment after a change (Update), and when the project closes (Unload).
    class PreviewSceneProfiles
    {
    public:
        static PreviewSceneProfiles& Get();

        // Once per frame (AssetPreviewRenderer::Update): reads the open project's profiles when it changed, advances the rotation of
        // Rotate Sky and Directional Lighting and saves changes half a second after the last one.
        void Update(float deltaSeconds);
        // Saves what is unsaved and forgets the project (it closes).
        void Unload();

        const PreviewSceneProfile& Current() const;
        // The current profile to change (call MarkChanged after).
        PreviewSceneProfile& Edit();
        void MarkChanged();

        const std::vector<PreviewSceneProfile>& Profiles() const { return m_Profiles; }
        size_t CurrentIndex() const { return m_Current; }
        void Select(size_t index);
        // A copy of the current profile under a new name ("Profile_1", ...), made current.
        void Add();
        // The current profile goes (the last one cannot: there is always one).
        void Remove();
        // Gives the current profile another name; false when the name is empty or another profile has it.
        bool Rename(const std::string& name);

        // The rig rotation this frame: Lighting Rig Rotation plus the turning of Rotate Sky and Directional Lighting (degrees).
        float RigRotation() const;
        // The direction towards the directional light this frame (world, unit length).
        glm::vec3 LightDirection() const;

        // A file that could not be read (its profiles are not used, and it is not written over: nothing in it is lost); empty: none.
        const std::string& LoadError() const { return m_LoadError; }
        // Counts the changes to the list (a profile picked, added, removed, renamed; another project): panels showing the rows build
        // them again when it moves.
        uint64_t ListVersion() const { return m_ListVersion; }

    private:
        PreviewSceneProfiles() = default;
        void Load(const std::filesystem::path& projectDirectory);
        void Save();
        static std::filesystem::path LocalPath(const std::filesystem::path& projectDirectory);
        static std::filesystem::path SharedPath(const std::filesystem::path& projectDirectory);

        std::filesystem::path m_ProjectDirectory; // empty: none loaded
        std::vector<PreviewSceneProfile> m_Profiles{ PreviewSceneProfile{} };
        size_t m_Current = 0;
        float m_Turned = 0.0f; // degrees turned by Rotate Sky and Directional Lighting (not saved, as in UE)
        bool m_Dirty = false;
        float m_SinceChange = 0.0f;
        bool m_LocalUnreadable = false;
        bool m_SharedUnreadable = false;
        std::string m_LoadError;
        uint64_t m_ListVersion = 0;
    };

    // UE's Preview Scene Settings tab, filled into `parent` (the Mesh and Material windows' tab beside Details, the Animation Clip and
    // graph windows' panel): the sections Settings (Profile Name, Shared Profile), Lighting, Environment, then the Profile drop-down
    // with Add Profile and Remove Profile. Edits change the current profile at once (every preview shows it the next frame);
    // `rebuild` is called when the rows themselves must change (another profile picked, one added or removed). `filter`: lower case,
    // as the Details tabs' Filter properties.
    void BuildPreviewSceneSettings(const Ref<NoxUI::UIStackBox>& parent, NoxUI::UIContext* context, std::unordered_map<std::string, bool>& expanded,
                                   const std::string& filter, std::function<void()> rebuild);

    // L + drag in a preview showing the preview scene: turns the profile's directional light (degrees of mouse travel; yaw round
    // world up, pitch towards the zenith), as UE's preview viewports do.
    void TurnPreviewSceneLight(float yawDegrees, float pitchDegrees);

    // The environment an empty Environment Cube Map shows, as UE's asset editors show their HDRI: the engine folder's
    // assets/EnvironmentMaps/modern_buildings_2_4k.hdr (the user's choice, 2026-12-19). Empty when the file is not there (the sky of a
    // new scene is shown then).
    std::filesystem::path DefaultPreviewEnvironment();
    // Its path as written in the engine folder (for the panel and the log).
    inline constexpr const char* DefaultPreviewEnvironmentPath = "assets/EnvironmentMaps/modern_buildings_2_4k.hdr";

    // The Preview Scene Settings as a tool window of their own (Window > Preview Scene Settings; the button of that name in the
    // Animation Clip window and the graph windows, which have no Details column to put the tab in).
    class PreviewSceneSettingsWindow
    {
    public:
        Ref<NoxUI::UIStackBox> BuildUI(NoxUI::UIContext* context);
        const Ref<NoxUI::UIStackBox>& GetRoot() const { return m_Root; }
        // While it is shown: built again when the profiles changed elsewhere (another profile picked, one added or removed).
        void Update();

    private:
        void Rebuild();
        Ref<NoxUI::UIStackBox> m_Root;
        Ref<NoxUI::UIStackBox> m_Body;
        NoxUI::UIContext* m_Context = nullptr;
        std::unordered_map<std::string, bool> m_Expanded;
        std::string m_Filter;
        uint64_t m_SeenVersion = ~0ull;
        bool m_Rebuild = true;
    };

    // Opens that window (EditorLayer sets how: its OpenToolWindow).
    void SetPreviewSceneSettingsOpener(std::function<void()> open);
    void OpenPreviewSceneSettingsWindow();
}
