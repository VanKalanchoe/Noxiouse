#include "ProjectSerializer.h"

#include <fstream>
#include <yaml-cpp/yaml.h>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Version.h"
#include "NoxCore/Core/WorldUnits.h"

namespace Nox
{
    ProjectSerializer::ProjectSerializer(Ref<Project> project) : m_Project(project)
    {
    }

    bool ProjectSerializer::Serialize(const std::filesystem::path& filePath)
    {
        std::ofstream fout(filePath);
        fout << SerializeToString();
        return true;
    }

    std::string ProjectSerializer::SerializeToString() const
    {
        const auto& config = m_Project->GetConfig();
        
        YAML::Emitter out;
        {
            out << YAML::BeginMap; // Root
            out << YAML::Key << "Project" << YAML::Value;
            {
                out << YAML::BeginMap; // Project
                out << YAML::Key << "Name" << YAML::Value << config.Name;
                out << YAML::Key << "FormatVersion" << YAML::Value << kProjectFormatVersion;
                out << YAML::Key << "EngineVersion" << YAML::Value << kEngineVersion;
                out << YAML::Key << "StartScene" << YAML::Value << (uint64_t)config.StartScene;
                out << YAML::Key << "AssetDirectory" << YAML::Value << config.AssetDirectory.string();
                out << YAML::Key << "AssetRegistryPath" << YAML::Value << config.AssetRegistryPath.string();
                if (!config.ScriptsDirectory.empty())
                    out << YAML::Key << "ScriptsDirectory" << YAML::Value << config.ScriptsDirectory.generic_string();
                out << YAML::Key << "ScriptModulePath" << YAML::Value << config.ScriptModulePath.generic_string();
                if (!config.EditorScriptModulePath.empty())
                    out << YAML::Key << "EditorScriptModulePath" << YAML::Value << config.EditorScriptModulePath.generic_string();
                if (!config.Modules.empty())
                    out << YAML::Key << "Modules" << YAML::Value << YAML::Flow << config.Modules;
                if (!config.Plugins.empty())
                    out << YAML::Key << "Plugins" << YAML::Value << YAML::Flow << config.Plugins;
                out << YAML::Key << "WorldUnitsPerMeter" << YAML::Value << config.WorldUnitsPerMeter;
                out << YAML::Key << "DisplayUnit" << YAML::Value << config.DisplayUnit;
                out << YAML::Key << "RenderQuality" << YAML::Value << config.RenderQuality;
                if (!config.RayTracing)
                    out << YAML::Key << "RayTracing" << YAML::Value << false;
                out << YAML::Key << "RenderingStyle" << YAML::Value << config.RenderingStyle;
                out << YAML::Key << "SpriteFilter" << YAML::Value << config.SpriteFilter;
                out << YAML::Key << "WindowMode" << YAML::Value << config.WindowMode;
                out << YAML::Key << "AudioMixer" << YAML::Value << config.AudioMixer.generic_string();
                out << YAML::Key << "PhysicalSurfaces" << YAML::Value << YAML::Flow << config.PhysicalSurfaces;
                if (!config.Company.empty())
                    out << YAML::Key << "Company" << YAML::Value << config.Company;
                if (!config.DisplayName.empty())
                    out << YAML::Key << "DisplayName" << YAML::Value << config.DisplayName;
                out << YAML::Key << "Version" << YAML::Value << config.Version;
                if (!config.Copyright.empty())
                    out << YAML::Key << "Copyright" << YAML::Value << config.Copyright;
                if (!config.Icon.empty())
                    out << YAML::Key << "Icon" << YAML::Value << config.Icon.generic_string();
                out << YAML::Key << "Resolution" << YAML::Value << YAML::Flow << YAML::BeginSeq << config.ResolutionWidth << config.ResolutionHeight << YAML::EndSeq;
                if (!config.InputContexts.empty())
                {
                    out << YAML::Key << "InputContexts" << YAML::Value << YAML::BeginSeq;
                    for (const ProjectInputContext& context : config.InputContexts)
                        out << YAML::Flow << YAML::BeginMap << YAML::Key << "Context" << YAML::Value << static_cast<uint64_t>(context.Context)
                            << YAML::Key << "Priority" << YAML::Value << context.Priority << YAML::EndMap;
                    out << YAML::EndSeq;
                }
                const ProjectRendererSettings& renderer = config.Renderer;
                if (renderer.RayTracingResolution >= 0 || renderer.DiffuseGI >= 0 || renderer.ShadowedLights >= 0 || renderer.OIT >= 0 || renderer.Upscaler >= 0 || renderer.TAA >= 0 ||
                    renderer.Shadows >= 0 || renderer.SunShadows >= 0 || renderer.LocalShadows >= 0 || renderer.ContactShadows >= 0 ||
                    renderer.SSAOMethod >= 0 || renderer.SSR >= 0 || renderer.SSGI >= 0 || renderer.VariableRateLighting >= 0 || renderer.VolumetricFog >= 0 ||
                    renderer.Bloom >= 0 || renderer.DepthOfField >= 0 || renderer.MotionBlur >= 0)
                {
                    out << YAML::Key << "Renderer" << YAML::Value << YAML::BeginMap;
                    if (renderer.RayTracingResolution >= 0) out << YAML::Key << "RayTracingResolution" << YAML::Value << renderer.RayTracingResolution;
                    if (renderer.DiffuseGI >= 0) out << YAML::Key << "DiffuseGI" << YAML::Value << renderer.DiffuseGI;
                    if (renderer.ShadowedLights >= 0) out << YAML::Key << "ShadowedLights" << YAML::Value << renderer.ShadowedLights;
                    if (renderer.OIT >= 0) out << YAML::Key << "OIT" << YAML::Value << renderer.OIT;
                    if (renderer.Upscaler >= 0) out << YAML::Key << "Upscaler" << YAML::Value << renderer.Upscaler;
                    if (renderer.TAA >= 0) out << YAML::Key << "TAA" << YAML::Value << renderer.TAA;
                    if (renderer.Shadows >= 0) out << YAML::Key << "Shadows" << YAML::Value << renderer.Shadows;
                    if (renderer.SunShadows >= 0) out << YAML::Key << "SunShadows" << YAML::Value << renderer.SunShadows;
                    if (renderer.LocalShadows >= 0) out << YAML::Key << "LocalShadows" << YAML::Value << renderer.LocalShadows;
                    if (renderer.ContactShadows >= 0) out << YAML::Key << "ContactShadows" << YAML::Value << renderer.ContactShadows;
                    if (renderer.SSAOMethod >= 0) out << YAML::Key << "SSAOMethod" << YAML::Value << renderer.SSAOMethod;
                    if (renderer.SSR >= 0) out << YAML::Key << "SSR" << YAML::Value << renderer.SSR;
                    if (renderer.SSGI >= 0) out << YAML::Key << "SSGI" << YAML::Value << renderer.SSGI;
                    if (renderer.VariableRateLighting >= 0) out << YAML::Key << "VariableRateLighting" << YAML::Value << renderer.VariableRateLighting;
                    if (renderer.VolumetricFog >= 0) out << YAML::Key << "VolumetricFog" << YAML::Value << renderer.VolumetricFog;
                    if (renderer.Bloom >= 0) out << YAML::Key << "Bloom" << YAML::Value << renderer.Bloom;
                    if (renderer.DepthOfField >= 0) out << YAML::Key << "DepthOfField" << YAML::Value << renderer.DepthOfField;
                    if (renderer.MotionBlur >= 0) out << YAML::Key << "MotionBlur" << YAML::Value << renderer.MotionBlur;
                    out << YAML::EndMap;
                }
                if (config.Packaging != ProjectPackagingSettings{})
                {
                    const ProjectPackagingSettings& packaging = config.Packaging;
                    out << YAML::Key << "Packaging" << YAML::Value << YAML::BeginMap;
                    out << YAML::Key << "DLSS" << YAML::Value << packaging.DLSS;
                    out << YAML::Key << "RayReconstruction" << YAML::Value << packaging.RayReconstruction;
                    out << YAML::Key << "RayTracingDenoiser" << YAML::Value << packaging.RayTracingDenoiser;
                    out << YAML::Key << "Networking" << YAML::Value << packaging.Networking;
                    out << YAML::Key << "SpatialAudio" << YAML::Value << packaging.SpatialAudio;
                    out << YAML::Key << "DirectX12" << YAML::Value << packaging.DirectX12;
                    out << YAML::Key << "CompressSounds" << YAML::Value << packaging.CompressSounds;
                    out << YAML::Key << "SelfContainedDotNet" << YAML::Value << packaging.SelfContainedDotNet;
                    out << YAML::EndMap;
                }
                out << YAML::EndMap; // Project
            }
            out << YAML::EndMap; // Root
        }
        return out.c_str();
    }

    bool ProjectSerializer::Deserialize(const std::filesystem::path& filePath)
    {
        auto& config = m_Project->GetConfig();

        YAML::Node data;
        try
        {
            data = YAML::LoadFile(filePath.string());
        }
        catch (const YAML::Exception& e)
        {
            NOX_CORE_ERROR("Failed to load project file '{0}'\n    {1}", filePath.string(), e.what());
            return false;
        }

        auto projectNode = data["Project"];
        if (!projectNode)
            return false;

        config.FormatVersion = projectNode["FormatVersion"] ? projectNode["FormatVersion"].as<int>() : 0;
        config.EngineVersion = projectNode["EngineVersion"] ? projectNode["EngineVersion"].as<std::string>() : std::string();
        if (config.FormatVersion > kProjectFormatVersion)
        {
            NOX_CORE_ERROR("The project '{}' was saved by a newer Nox ({}, project format {}); this one ({}) reads format {} at most: open it with "
                           "that version or newer", filePath.string(), config.EngineVersion.empty() ? std::string("unknown") : config.EngineVersion,
                           config.FormatVersion, kEngineVersion, kProjectFormatVersion);
            return false;
        }

        config.Name = projectNode["Name"].as<std::string>();
        config.StartScene = projectNode["StartScene"].as<uint64_t>();
        config.AssetDirectory = projectNode["AssetDirectory"].as<std::string>();
        if (projectNode["AssetRegistryPath"])
            config.AssetRegistryPath = projectNode["AssetRegistryPath"].as<std::string>();
        config.ScriptsDirectory = projectNode["ScriptsDirectory"] ? std::filesystem::path(projectNode["ScriptsDirectory"].as<std::string>()) : std::filesystem::path();
        config.ScriptModulePath = projectNode["ScriptModulePath"].as<std::string>();
        config.EditorScriptModulePath = projectNode["EditorScriptModulePath"]
            ? std::filesystem::path(projectNode["EditorScriptModulePath"].as<std::string>())
            : std::filesystem::path();
        config.Modules.clear();
        if (const YAML::Node modules = projectNode["Modules"]; modules && modules.IsSequence())
        {
            for (const YAML::Node& mod : modules)
                if (auto name = mod.as<std::string>(); !name.empty())
                    config.Modules.push_back(std::move(name));
        }
        config.Plugins.clear();
        if (const YAML::Node plugins = projectNode["Plugins"]; plugins && plugins.IsSequence())
        {
            for (const YAML::Node& plugin : plugins)
                if (auto name = plugin.as<std::string>(); !name.empty())
                    config.Plugins.push_back(std::move(name));
        }
        if (projectNode["WorldUnitsPerMeter"])
            config.WorldUnitsPerMeter = projectNode["WorldUnitsPerMeter"].as<float>();
        config.DisplayUnit = projectNode["DisplayUnit"] ? projectNode["DisplayUnit"].as<std::string>() : WorldUnits::DefaultDisplayUnit(config.WorldUnitsPerMeter);
        if (projectNode["RenderQuality"])
            config.RenderQuality = projectNode["RenderQuality"].as<std::string>();
        if (projectNode["RenderingStyle"])
            config.RenderingStyle = projectNode["RenderingStyle"].as<std::string>();
        if (projectNode["SpriteFilter"])
            config.SpriteFilter = projectNode["SpriteFilter"].as<std::string>() == "Nearest" ? "Nearest" : "Linear";
        if (projectNode["WindowMode"])
            config.WindowMode = projectNode["WindowMode"].as<std::string>();
        if (projectNode["AudioMixer"])
            config.AudioMixer = projectNode["AudioMixer"].as<std::string>();
        if (const YAML::Node surfaces = projectNode["PhysicalSurfaces"]; surfaces && surfaces.IsSequence())
        {
            config.PhysicalSurfaces.clear();
            for (const YAML::Node& surface : surfaces)
                config.PhysicalSurfaces.push_back(surface.as<std::string>());
        }
        if (projectNode["Company"])
            config.Company = projectNode["Company"].as<std::string>();
        config.DisplayName = projectNode["DisplayName"] ? projectNode["DisplayName"].as<std::string>() : std::string();
        config.Version = projectNode["Version"] ? projectNode["Version"].as<std::string>() : std::string("1.0.0");
        config.Copyright = projectNode["Copyright"] ? projectNode["Copyright"].as<std::string>() : std::string();
        config.Icon = projectNode["Icon"] ? std::filesystem::path(projectNode["Icon"].as<std::string>()) : std::filesystem::path();
        if (const YAML::Node resolution = projectNode["Resolution"]; resolution && resolution.IsSequence() && resolution.size() == 2)
        {
            const uint32_t width = resolution[0].as<uint32_t>(0), height = resolution[1].as<uint32_t>(0);
            if (width >= 320 && height >= 240 && width <= 16384 && height <= 16384)
            {
                config.ResolutionWidth = width;
                config.ResolutionHeight = height;
            }
        }
        config.InputContexts.clear();
        if (const YAML::Node contexts = projectNode["InputContexts"]; contexts && contexts.IsSequence())
        {
            for (const YAML::Node& context : contexts)
            {
                ProjectInputContext entry;
                entry.Context = context["Context"].as<uint64_t>(0);
                entry.Priority = context["Priority"].as<int>(0);
                if (entry.Context)
                    config.InputContexts.push_back(entry);
            }
        }
        if (config.PhysicalSurfaces.empty() || config.PhysicalSurfaces.front() != "Default")
        {
            std::erase(config.PhysicalSurfaces, std::string("Default"));
            config.PhysicalSurfaces.insert(config.PhysicalSurfaces.begin(), "Default");
        }
        config.RayTracing = projectNode["RayTracing"] ? projectNode["RayTracing"].as<bool>(true) : true;
        config.Renderer = {};
        if (const YAML::Node renderer = projectNode["Renderer"]; renderer && renderer.IsMap())
        {
            auto read = [&](const char* key, int32_t& value) { if (renderer[key]) value = renderer[key].as<int32_t>(); };
            read("RayTracingResolution", config.Renderer.RayTracingResolution);
            read("DiffuseGI", config.Renderer.DiffuseGI);
            read("ShadowedLights", config.Renderer.ShadowedLights);
            read("OIT", config.Renderer.OIT);
            read("Upscaler", config.Renderer.Upscaler);
            read("TAA", config.Renderer.TAA);
            read("Shadows", config.Renderer.Shadows);
            read("SunShadows", config.Renderer.SunShadows);
            read("LocalShadows", config.Renderer.LocalShadows);
            read("ContactShadows", config.Renderer.ContactShadows);
            read("SSAOMethod", config.Renderer.SSAOMethod);
            read("SSR", config.Renderer.SSR);
            read("SSGI", config.Renderer.SSGI);
            read("VariableRateLighting", config.Renderer.VariableRateLighting);
            read("VolumetricFog", config.Renderer.VolumetricFog);
            read("Bloom", config.Renderer.Bloom);
            read("DepthOfField", config.Renderer.DepthOfField);
            read("MotionBlur", config.Renderer.MotionBlur);
        }
        config.Packaging = {};
        if (const YAML::Node packaging = projectNode["Packaging"]; packaging && packaging.IsMap())
        {
            auto read = [&](const char* key, bool& value) { if (packaging[key]) value = packaging[key].as<bool>(value); };
            read("DLSS", config.Packaging.DLSS);
            read("RayReconstruction", config.Packaging.RayReconstruction);
            read("RayTracingDenoiser", config.Packaging.RayTracingDenoiser);
            read("Networking", config.Packaging.Networking);
            read("SpatialAudio", config.Packaging.SpatialAudio);
            read("DirectX12", config.Packaging.DirectX12);
            read("CompressSounds", config.Packaging.CompressSounds);
            read("SelfContainedDotNet", config.Packaging.SelfContainedDotNet);
        }

        return true;
    }
}
