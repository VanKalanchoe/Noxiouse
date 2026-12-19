#include "PreviewScene.h"

#include <chrono>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>

#include <glm/gtc/quaternion.hpp>
#include <yaml-cpp/yaml.h>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Scene/Components.h"
#include "NoxCore/Utils/Utils.h"
#include "Panels/AssetPreviewRenderer.h"
#include "Panels/InspectorWidgets.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Layout/UILayout.h>
#include <NoxUI/Widgets/UIButton.h>
#include <NoxUI/Widgets/UILabel.h>
#include <NoxUI/Widgets/UIScrollView.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include <NoxUI/Widgets/UITextInput.h>

namespace Nox
{
    namespace
    {
        constexpr float SaveDelaySeconds = 0.5f;

        template <typename T>
        void Read(const YAML::Node& node, const char* key, T& value)
        {
            if (const YAML::Node field = node[key]; field && field.IsScalar())
            {
                try
                {
                    value = field.as<T>();
                }
                catch (const YAML::Exception&)
                {
                    // A field that does not parse keeps its default; the others are read.
                }
            }
        }

        void ReadColor(const YAML::Node& node, const char* key, glm::vec3& value)
        {
            if (const YAML::Node field = node[key]; field && field.IsSequence() && field.size() == 3)
            {
                try
                {
                    value = glm::vec3(field[0].as<float>(), field[1].as<float>(), field[2].as<float>());
                }
                catch (const YAML::Exception&)
                {
                }
            }
        }

        PreviewSceneProfile ReadProfile(const YAML::Node& node, bool shared)
        {
            PreviewSceneProfile profile;
            Read(node, "Name", profile.Name);
            profile.Shared = shared;
            Read(node, "UseSkyLighting", profile.UseSkyLighting);
            Read(node, "DirectionalLightIntensity", profile.DirectionalLightIntensity);
            ReadColor(node, "DirectionalLightColor", profile.DirectionalLightColor);
            Read(node, "SkyLightIntensity", profile.SkyLightIntensity);
            Read(node, "RotateSkyAndDirectionalLighting", profile.RotateSkyAndDirectionalLighting);
            Read(node, "RotationSpeed", profile.RotationSpeed);
            Read(node, "LightingRigRotation", profile.LightingRigRotation);
            Read(node, "LightYaw", profile.LightYaw);
            Read(node, "LightPitch", profile.LightPitch);
            Read(node, "ShowEnvironment", profile.ShowEnvironment);
            Read(node, "ShowFloor", profile.ShowFloor);
            Read(node, "ShowGrid", profile.ShowGrid);
            Read(node, "EnvironmentCubeMap", profile.EnvironmentCubeMap);
            if (profile.Name.empty())
                profile.Name = "Profile";
            return profile;
        }

        void WriteProfile(YAML::Emitter& out, const PreviewSceneProfile& profile)
        {
            out << YAML::BeginMap;
            out << YAML::Key << "Name" << YAML::Value << profile.Name;
            out << YAML::Key << "UseSkyLighting" << YAML::Value << profile.UseSkyLighting;
            out << YAML::Key << "DirectionalLightIntensity" << YAML::Value << profile.DirectionalLightIntensity;
            out << YAML::Key << "DirectionalLightColor" << YAML::Value << YAML::Flow << YAML::BeginSeq << profile.DirectionalLightColor.r
                << profile.DirectionalLightColor.g << profile.DirectionalLightColor.b << YAML::EndSeq;
            out << YAML::Key << "SkyLightIntensity" << YAML::Value << profile.SkyLightIntensity;
            out << YAML::Key << "RotateSkyAndDirectionalLighting" << YAML::Value << profile.RotateSkyAndDirectionalLighting;
            out << YAML::Key << "RotationSpeed" << YAML::Value << profile.RotationSpeed;
            out << YAML::Key << "LightingRigRotation" << YAML::Value << profile.LightingRigRotation;
            out << YAML::Key << "LightYaw" << YAML::Value << profile.LightYaw;
            out << YAML::Key << "LightPitch" << YAML::Value << profile.LightPitch;
            out << YAML::Key << "ShowEnvironment" << YAML::Value << profile.ShowEnvironment;
            out << YAML::Key << "ShowFloor" << YAML::Value << profile.ShowFloor;
            out << YAML::Key << "ShowGrid" << YAML::Value << profile.ShowGrid;
            out << YAML::Key << "EnvironmentCubeMap" << YAML::Value << profile.EnvironmentCubeMap;
            out << YAML::EndMap;
        }

        // Written beside the file and moved over it: a crash while writing leaves the old file whole.
        bool WriteFile(const std::filesystem::path& path, const std::string& text)
        {
            std::error_code error;
            std::filesystem::create_directories(path.parent_path(), error);
            std::filesystem::path temporary = path;
            temporary += ".tmp";
            {
                std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
                file << text;
                if (!file)
                    return false;
            }
            std::filesystem::rename(temporary, path, error);
            if (error)
            {
                std::filesystem::remove(temporary, error);
                return false;
            }
            return true;
        }
    }

    PreviewSceneProfile::PreviewSceneProfile()
    {
        // A new scene's sun (its intensity and where it comes from).
        DirectionalLightIntensity = DefaultSkySunIntensity;
        const glm::vec3 sun = DefaultSkySunDirection();
        LightYaw = glm::degrees(std::atan2(sun.x, sun.z));
        LightPitch = glm::degrees(std::asin(std::clamp(sun.y, -1.0f, 1.0f)));
    }

    PreviewSceneProfiles& PreviewSceneProfiles::Get()
    {
        static PreviewSceneProfiles instance;
        return instance;
    }

    std::filesystem::path PreviewSceneProfiles::LocalPath(const std::filesystem::path& projectDirectory)
    {
        return projectDirectory / "Saved" / "Config" / "PreviewSceneProfiles.yaml";
    }

    std::filesystem::path PreviewSceneProfiles::SharedPath(const std::filesystem::path& projectDirectory)
    {
        return projectDirectory / "Config" / "PreviewSceneProfiles.yaml";
    }

    void PreviewSceneProfiles::Update(float deltaSeconds)
    {
        const std::filesystem::path directory = Project::GetActive() ? Project::GetProjectDirectory() : std::filesystem::path();
        if (directory != m_ProjectDirectory)
        {
            Unload();
            if (!directory.empty())
                Load(directory);
        }

        const PreviewSceneProfile& profile = Current();
        if (profile.RotateSkyAndDirectionalLighting)
            m_Turned = std::fmod(m_Turned + profile.RotationSpeed * deltaSeconds, 360.0f);

        if (m_Dirty)
        {
            m_SinceChange += deltaSeconds;
            if (m_SinceChange >= SaveDelaySeconds)
                Save();
        }
    }

    void PreviewSceneProfiles::Unload()
    {
        if (m_Dirty)
            Save();
        m_ProjectDirectory.clear();
        m_Profiles = { PreviewSceneProfile{} };
        m_Current = 0;
        m_Turned = 0.0f;
        m_Dirty = false;
        m_LocalUnreadable = false;
        m_SharedUnreadable = false;
        m_LoadError.clear();
        ++m_ListVersion;
    }

    void PreviewSceneProfiles::Load(const std::filesystem::path& projectDirectory)
    {
        m_ProjectDirectory = projectDirectory;
        m_Profiles.clear();
        m_LoadError.clear();
        std::string currentName;

        // Shared profiles first (UE lists them with the local ones in one drop-down), then this machine's.
        auto readFile = [&](const std::filesystem::path& path, bool shared, bool& unreadable)
        {
            std::error_code error;
            if (!std::filesystem::is_regular_file(path, error))
                return;
            try
            {
                const YAML::Node root = YAML::LoadFile(path.string());
                if (const YAML::Node list = root["Profiles"]; list && list.IsSequence())
                {
                    for (const YAML::Node& node : list)
                    {
                        if (node.IsMap())
                            m_Profiles.push_back(ReadProfile(node, shared));
                    }
                }
                if (!shared)
                    Read(root, "CurrentProfile", currentName);
            }
            catch (const YAML::Exception& exception)
            {
                unreadable = true;
                m_LoadError = path.generic_string() + ": " + exception.what();
                NOX_CORE_ERROR("Preview Scene Settings: {} could not be read ({}); it is not written over until it can be read", path.generic_string(),
                               exception.what());
            }
        };
        readFile(SharedPath(projectDirectory), true, m_SharedUnreadable);
        readFile(LocalPath(projectDirectory), false, m_LocalUnreadable);

        if (m_Profiles.empty())
            m_Profiles.push_back(PreviewSceneProfile{});
        m_Current = 0;
        for (size_t index = 0; index < m_Profiles.size(); ++index)
        {
            if (m_Profiles[index].Name == currentName)
                m_Current = index;
        }
        m_Dirty = false;
        m_Turned = 0.0f;
        ++m_ListVersion;
    }

    void PreviewSceneProfiles::Save()
    {
        m_Dirty = false;
        m_SinceChange = 0.0f;
        if (m_ProjectDirectory.empty())
            return;

        auto write = [&](bool shared)
        {
            YAML::Emitter out;
            out << YAML::BeginMap;
            if (!shared)
                out << YAML::Key << "CurrentProfile" << YAML::Value << Current().Name;
            out << YAML::Key << "Profiles" << YAML::Value << YAML::BeginSeq;
            for (const PreviewSceneProfile& profile : m_Profiles)
            {
                if (profile.Shared == shared)
                    WriteProfile(out, profile);
            }
            out << YAML::EndSeq << YAML::EndMap;
            return std::string(out.c_str());
        };

        if (!m_LocalUnreadable && !WriteFile(LocalPath(m_ProjectDirectory), write(false)))
            NOX_CORE_ERROR("Preview Scene Settings: could not write {}", LocalPath(m_ProjectDirectory).generic_string());
        // The project's Config folder only gets the file once a profile is shared (or when it is there already: a profile was
        // shared before and may have been unshared since).
        const bool anyShared = std::any_of(m_Profiles.begin(), m_Profiles.end(), [](const PreviewSceneProfile& profile) { return profile.Shared; });
        std::error_code error;
        if (!m_SharedUnreadable && (anyShared || std::filesystem::exists(SharedPath(m_ProjectDirectory), error)) &&
            !WriteFile(SharedPath(m_ProjectDirectory), write(true)))
            NOX_CORE_ERROR("Preview Scene Settings: could not write {}", SharedPath(m_ProjectDirectory).generic_string());
    }

    const PreviewSceneProfile& PreviewSceneProfiles::Current() const
    {
        return m_Profiles[std::min(m_Current, m_Profiles.size() - 1)];
    }

    PreviewSceneProfile& PreviewSceneProfiles::Edit()
    {
        m_Current = std::min(m_Current, m_Profiles.size() - 1);
        return m_Profiles[m_Current];
    }

    void PreviewSceneProfiles::MarkChanged()
    {
        m_Dirty = true;
        m_SinceChange = 0.0f;
    }

    void PreviewSceneProfiles::Select(size_t index)
    {
        if (index < m_Profiles.size() && index != m_Current)
        {
            m_Current = index;
            ++m_ListVersion;
            MarkChanged(); // (the current profile is remembered in the local file)
        }
    }

    void PreviewSceneProfiles::Add()
    {
        PreviewSceneProfile copy = Current();
        for (int number = 1;; ++number)
        {
            const std::string name = "Profile_" + std::to_string(number);
            if (std::none_of(m_Profiles.begin(), m_Profiles.end(), [&](const PreviewSceneProfile& profile) { return profile.Name == name; }))
            {
                copy.Name = name;
                break;
            }
        }
        copy.Shared = false;
        m_Profiles.push_back(std::move(copy));
        m_Current = m_Profiles.size() - 1;
        ++m_ListVersion;
        MarkChanged();
    }

    void PreviewSceneProfiles::Remove()
    {
        if (m_Profiles.size() <= 1)
            return;
        m_Profiles.erase(m_Profiles.begin() + static_cast<std::ptrdiff_t>(std::min(m_Current, m_Profiles.size() - 1)));
        m_Current = std::min(m_Current, m_Profiles.size() - 1);
        ++m_ListVersion;
        MarkChanged();
    }

    bool PreviewSceneProfiles::Rename(const std::string& name)
    {
        if (name.empty())
            return false;
        for (size_t index = 0; index < m_Profiles.size(); ++index)
        {
            if (index != m_Current && m_Profiles[index].Name == name)
                return false;
        }
        Edit().Name = name;
        ++m_ListVersion;
        MarkChanged();
        return true;
    }

    float PreviewSceneProfiles::RigRotation() const
    {
        return Current().LightingRigRotation + m_Turned;
    }

    glm::vec3 PreviewSceneProfiles::LightDirection() const
    {
        const PreviewSceneProfile& profile = Current();
        const float yaw = glm::radians(profile.LightYaw + RigRotation());
        const float pitch = glm::radians(profile.LightPitch);
        return glm::normalize(glm::vec3(std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)));
    }

    namespace
    {
        Ref<NoxUI::UIButton> SceneButton(const std::string& text, const char* icon, const std::string& tooltip, std::function<void()> onClick)
        {
            Ref<NoxUI::UIButton> button(new NoxUI::UIButton(text, std::move(onClick)));
            button->StyleClass = "Button";
            button->Icon = icon;
            button->AutoIcon = false;
            button->Tooltip = tooltip;
            button->WidthMode = NoxUI::UISizeMode::Auto;
            button->HeightMode = NoxUI::UISizeMode::Auto;
            button->VAlign = NoxUI::UIAlignment::Center;
            return button;
        }

        Ref<NoxUI::UIStackBox> ButtonRow(std::vector<Ref<NoxUI::UIElement>> children)
        {
            auto row = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Horizontal, 4.0f);
            row->WidthMode = NoxUI::UISizeMode::Fill;
            row->HeightMode = NoxUI::UISizeMode::Auto;
            for (Ref<NoxUI::UIElement>& child : children)
                row->AddChild(std::move(child));
            return row;
        }

    }

    void BuildPreviewSceneSettings(const Ref<NoxUI::UIStackBox>& parent, NoxUI::UIContext* context, std::unordered_map<std::string, bool>& expanded,
                                   const std::string& filter, std::function<void()> rebuild)
    {
        parent->ClearChildren();
        PreviewSceneProfiles& profiles = PreviewSceneProfiles::Get();
        PreviewSceneProfile& profile = profiles.Edit();
        auto changed = []() { PreviewSceneProfiles::Get().MarkChanged(); };

        if (!profiles.LoadError().empty())
        {
            InspectorCardBuilder note{ parent, {}, context };
            note.AddStatusNote("Could not read " + profiles.LoadError() + ". Its profiles are not shown, and the file is left as it is.", "error");
        }

        DetailsSections sections(parent, context, expanded, "PreviewScene_", filter);
        sections.Add({ "Settings", true });
        sections.Add({ "Lighting", true });
        sections.Add({ "Environment", true });
        sections.Add({ "Profile", true });

        {
            InspectorCardBuilder rows = sections.Builder("Settings");
            if (rows.Shows("Profile Name"))
            {
                // Taken when Enter is pressed (renamed while typing, the panels would be built again under the cursor); a name
                // another profile has is not taken and the field shows the old name again.
                Ref<NoxUI::UITextInput> name(new NoxUI::UITextInput(profile.Name, "Profile"));
                name->WidthMode = NoxUI::UISizeMode::Fill;
                NoxUI::UITextInput* nameRaw = name.get();
                name->OnSubmit = [nameRaw, rebuild](const std::string& text)
                {
                    if (!PreviewSceneProfiles::Get().Rename(text))
                        nameRaw->Text = PreviewSceneProfiles::Get().Current().Name;
                    else if (rebuild)
                        rebuild();
                };
                rows.AddRow("Profile Name", name, "The profile's name: type it and press Enter (another profile's name is not taken)");
            }
            rows.AddBool("Shared Profile", &profile.Shared, [rebuild]()
            {
                PreviewSceneProfiles::Get().MarkChanged();
                if (rebuild)
                    rebuild(); // (the Profile drop-down marks shared ones)
            },
                         "On: saved in the project's Config/PreviewSceneProfiles.yaml, for everyone who opens the project. Off: Saved/Config, this machine only.");
        }
        {
            InspectorCardBuilder rows = sections.Builder("Lighting");
            rows.AddBool("Use Sky Lighting", &profile.UseSkyLighting, changed, "Ambient light and reflections from the environment");
            rows.AddFloat("Directional Light Intensity", &profile.DirectionalLightIntensity, 0.1f, 0.0f, 200000.0f, "{:.2f}", changed,
                          "The directional light's illuminance in lux (a new scene's sun: 10)");
            rows.AddColor3("Directional Light Color", &profile.DirectionalLightColor, changed);
            rows.AddFloat("Sky Light Intensity", &profile.SkyLightIntensity, 0.01f, 0.0f, 100.0f, "{:.2f}", changed,
                          "Scales the environment's light and its picture behind the asset");
            rows.AddBool("Rotate Sky and Directional Lighting", &profile.RotateSkyAndDirectionalLighting, changed,
                         "Turns the environment and the light round the asset at Rotation Speed (not saved: where it turned to)");
            rows.AddFloat("Rotation Speed", &profile.RotationSpeed, 0.1f, -360.0f, 360.0f, "{:.1f}", changed, "Degrees a second");
            rows.AddFloat("Lighting Rig Rotation", &profile.LightingRigRotation, 0.5f, -360.0f, 360.0f, "{:.1f}", changed,
                          "Turns the environment and the directional light together round world up (degrees). L + drag in a preview turns the light alone.");
        }
        {
            InspectorCardBuilder rows = sections.Builder("Environment");
            rows.AddBool("Show Environment", &profile.ShowEnvironment, changed, "The environment drawn behind the asset (off: a dark backdrop)");
            rows.AddBool("Show Floor", &profile.ShowFloor, changed, "A tiled concrete slab under the asset, receiving its shadow");
            rows.AddBool("Show Grid", &profile.ShowGrid, changed, "The editor's grid lines over the floor's tiles");
            if (rows.Shows("Environment Cube Map"))
            {
                const bool hasDefault = !DefaultPreviewEnvironment().empty();
                const std::string shown = !profile.EnvironmentCubeMap.empty() ? profile.EnvironmentCubeMap
                    : hasDefault ? std::string("Default (") + DefaultPreviewEnvironmentPath + ")"
                                 : std::string("None (the sky of a new scene: ") + DefaultPreviewEnvironmentPath + " is not in the engine folder)";
                auto label = NoxUI::Label(shown);
                label->StyleClass = "InspectorReadonly";
                label->WidthMode = NoxUI::UISizeMode::Fill;
                auto browse = SceneButton("Browse...", "lucide:folder-open", "Pick an .hdr panorama or a .dds cubemap inside the project's Assets folder", [rebuild]()
                {
                    Utility::OpenFileAsync("Environment map\0hdr;dds\0", [rebuild](std::string chosen)
                    {
                        if (chosen.empty() || !Project::GetActive())
                            return;
                        std::error_code error;
                        const std::filesystem::path assets = std::filesystem::weakly_canonical(Project::GetActiveAssetDirectory(), error);
                        const std::filesystem::path picked = std::filesystem::weakly_canonical(chosen, error);
                        const std::filesystem::path relative = picked.lexically_relative(assets);
                        if (relative.empty() || relative.native().starts_with(std::filesystem::path("..").native()))
                        {
                            // Outside the project the profile would point at a file other people do not have (a shared profile).
                            NOX_CORE_WARN("Preview Scene Settings: {} is outside the project's Assets folder; copy it in first", picked.generic_string());
                            return;
                        }
                        PreviewSceneProfiles::Get().Edit().EnvironmentCubeMap = relative.generic_string();
                        PreviewSceneProfiles::Get().MarkChanged();
                        AssetPreviewRenderer::Get().RetryEnvironment();
                        if (rebuild)
                            rebuild();
                    });
                });
                auto clear = SceneButton("Clear", "lucide:x", "Back to the default environment", [rebuild]()
                {
                    PreviewSceneProfiles::Get().Edit().EnvironmentCubeMap.clear();
                    PreviewSceneProfiles::Get().MarkChanged();
                    if (rebuild)
                        rebuild();
                });
                auto field = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 4.0f);
                field->WidthMode = NoxUI::UISizeMode::Fill;
                field->HeightMode = NoxUI::UISizeMode::Auto;
                field->AddChild(label);
                field->AddChild(ButtonRow({ browse, clear }));
                rows.AddRow("Environment Cube Map", field, "An .hdr panorama or a .dds cubemap: the light and the picture of the preview's environment");
                const std::filesystem::path& failed = AssetPreviewRenderer::Get().GetFailedEnvironment();
                if (!failed.empty())
                    rows.AddStatusNote("Could not read " + failed.generic_string() + " (see the Output Log); the sky of a new scene is shown.", "warning");
            }
        }
        {
            // UE has these under the panel: the Profile drop-down, Add Profile, Remove Profile.
            InspectorCardBuilder rows = sections.Builder("Profile");
            std::vector<std::string> names;
            for (const PreviewSceneProfile& entry : profiles.Profiles())
                names.push_back(entry.Shared ? entry.Name + " (Shared)" : entry.Name);
            rows.AddEnum("Profile", std::move(names), static_cast<int>(profiles.CurrentIndex()), [rebuild](int index)
            {
                PreviewSceneProfiles::Get().Select(static_cast<size_t>(index));
                if (rebuild)
                    rebuild();
            }, "The profile every asset window's preview shows");
            if (rows.Shows("Profile"))
            {
                auto add = SceneButton("Add Profile", "lucide:plus", "A copy of this profile under a new name, made current", [rebuild]()
                {
                    PreviewSceneProfiles::Get().Add();
                    if (rebuild)
                        rebuild();
                });
                auto remove = SceneButton("Remove Profile", "lucide:trash-2", "Removes this profile (there is always one)", [rebuild]()
                {
                    PreviewSceneProfiles::Get().Remove();
                    if (rebuild)
                        rebuild();
                });
                remove->SetEnabled(profiles.Profiles().size() > 1);
                rows.AddRow("", ButtonRow({ add, remove }));
            }
        }
        sections.Finish();
    }

    void TurnPreviewSceneLight(float yawDegrees, float pitchDegrees)
    {
        PreviewSceneProfile& profile = PreviewSceneProfiles::Get().Edit();
        profile.LightYaw = std::fmod(profile.LightYaw + yawDegrees, 360.0f);
        profile.LightPitch = std::clamp(profile.LightPitch + pitchDegrees, -89.0f, 89.0f);
        PreviewSceneProfiles::Get().MarkChanged();
    }

    namespace
    {
        std::function<void()>& PreviewSceneOpener()
        {
            static std::function<void()> open;
            return open;
        }
    }

    void SetPreviewSceneSettingsOpener(std::function<void()> open)
    {
        PreviewSceneOpener() = std::move(open);
    }

    void OpenPreviewSceneSettingsWindow()
    {
        if (PreviewSceneOpener())
            PreviewSceneOpener()();
    }

    Ref<NoxUI::UIStackBox> PreviewSceneSettingsWindow::BuildUI(NoxUI::UIContext* context)
    {
        m_Context = context;
        // As the Material window's details column: the filter, then the sections in a scroll view.
        m_Root = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_Root->StyleClass = "InspectorRoot";
        m_Root->PaddingFromStyle = true;
        m_Root->DrawBackground = true;
        m_Root->WidthMode = NoxUI::UISizeMode::Fill;
        m_Root->HeightMode = NoxUI::UISizeMode::Fill;

        auto filter = NoxUI::MakeUI<NoxUI::UISearchBar>("Filter properties");
        filter->WidthMode = NoxUI::UISizeMode::Fill;
        filter->OnSearchChanged = [this](const std::string& text)
        {
            m_Filter = text;
            std::transform(m_Filter.begin(), m_Filter.end(), m_Filter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            m_Rebuild = true;
        };
        auto header = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        header->StyleClass = "InspectorHeader";
        header->PaddingFromStyle = true;
        header->WidthMode = NoxUI::UISizeMode::Fill;
        header->HeightMode = NoxUI::UISizeMode::Auto;
        header->AddChild(filter);
        m_Root->AddChild(header);

        auto scroll = NoxUI::MakeUI<NoxUI::UIScrollView>();
        scroll->WidthMode = NoxUI::UISizeMode::Fill;
        scroll->HeightMode = NoxUI::UISizeMode::Fill;
        scroll->ChildSpacing = 0.0f;
        m_Root->AddChild(scroll);
        m_Body = NoxUI::MakeUI<NoxUI::UIStackBox>(NoxUI::UIOrientation::Vertical, 0.0f);
        m_Body->StyleClass = "InspectorSections";
        m_Body->WidthMode = NoxUI::UISizeMode::Fill;
        m_Body->HeightMode = NoxUI::UISizeMode::Auto;
        scroll->AddChild(m_Body);
        m_Rebuild = true;
        Update();
        return m_Root;
    }

    void PreviewSceneSettingsWindow::Update()
    {
        if (!m_Body)
            return;
        if (PreviewSceneProfiles::Get().ListVersion() != m_SeenVersion)
            m_Rebuild = true;
        if (m_Rebuild)
            Rebuild();
    }

    void PreviewSceneSettingsWindow::Rebuild()
    {
        m_Rebuild = false;
        m_SeenVersion = PreviewSceneProfiles::Get().ListVersion();
        BuildPreviewSceneSettings(m_Body, m_Context, m_Expanded, m_Filter, [this]() { m_Rebuild = true; });
    }

    std::filesystem::path DefaultPreviewEnvironment()
    {
        // The working directory is the engine folder (EngineFolder.h). Looked for again every 2 s (every preview asks each frame), so
        // a file copied in while the editor runs is found.
        static std::filesystem::path found;
        static std::chrono::steady_clock::time_point checked{};
        const auto now = std::chrono::steady_clock::now();
        if (checked == std::chrono::steady_clock::time_point{} || now - checked > std::chrono::seconds(2))
        {
            checked = now;
            std::error_code error;
            const std::filesystem::path path = std::filesystem::absolute(DefaultPreviewEnvironmentPath, error);
            found = !error && std::filesystem::is_regular_file(path, error) ? path : std::filesystem::path();
        }
        return found;
    }
}
