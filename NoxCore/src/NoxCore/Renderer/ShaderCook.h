#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "NoxCore/Renderer/CustomLitShaders.h"
#include "NoxCore/Renderer/MaterialGraph.h"

namespace nri
{
    class ShaderCompiler;
}

// A game's shaders compiled ahead, all of them, without a window or a graphics card (Unreal's cooker compiles a platform's shaders the same
// way): from the shader sources, not from what this computer's shader cache happens to hold. Package Game and NoxEditor --package use it.
namespace Nox
{
    // The search paths of every shader compiler of the engine: a shader's cache key hashes the files it includes, so whoever compiles or
    // looks for a binary has to find the same ones.
    void SetEngineShaderSearchPaths(nri::ShaderCompiler& compiler);

    // A packaged game's Shaders.npak: from here on every shader is read out of it (NoxRHI's shader archive). False: it cannot be read.
    bool MountShaderPack(const std::filesystem::path& pack);
    // What goes into that pack beside the binaries, so that the game needs no shader sources: for each source its key, read from the names
    // of its files (`files`, relative to the shader cache). Path in the pack -> text.
    std::map<std::string, std::string> ShaderPackHashes(const std::vector<std::filesystem::path>& files);
    // The source is on disk, or its binaries are in the mounted pack.
    bool ShaderSourceAvailable(const std::filesystem::path& source);

    // The project's Material Shaders and material graphs as the generated shaders take them: which code has which slot.
    struct ProjectShaderSet
    {
        std::vector<std::string> ShaderPaths;            // by slot (an empty one: a slot without a shader)
        std::vector<CustomLitSource> ShaderSources;
        std::vector<std::string> GraphPaths;             // by slot
        std::vector<MaterialGraphSource> GraphSources;
        std::unordered_map<std::string, MaterialGraphProgram> Programs; // the graphs (and surface shaders) that compile
        std::map<std::string, std::string> GraphErrors;  // path -> why it does not

        size_t ShaderCount() const; // slots with a shader
    };
    // `previousShaders` / `previousGraphs`: the slots given before, which are kept (a running editor's materials name them).
    ProjectShaderSet BuildProjectShaderSet(const std::vector<CustomLitSource>& shaders, const std::vector<ProjectMaterialGraph>& graphs,
                                           const std::vector<std::string>& previousShaders = {}, const std::vector<std::string>& previousGraphs = {});
    // Whether rays see any of these graphs (a mask cuts them, a surface colours their hits): the ray tracing shaders' graph variants are needed.
    bool GraphsUseRayTracing(const std::unordered_map<std::string, MaterialGraphProgram>& programs);

    struct ShaderCookRequest
    {
        std::filesystem::path CacheFolder; // the shader cache the files go into (those already there are kept)
        bool Vulkan = true;
        bool D3D12 = false;
        bool RayTracing = true;            // the project has ray tracing (ProjectConfig::RayTracing); off: none of the shaders only it needs
        bool MaterialShaders = false;      // the project has Material Shaders ...
        bool MaterialGraphs = false;       // ... material graphs (their generated sources are written: CustomLitShaders::WriteGenerated) ...
        bool RayTracedGraphs = false;      // ... that rays see
        bool VoxelWorlds = false;          // a scene has a voxel world: the ray tracing shaders with its boxes
        std::function<void(size_t done, size_t total)> Progress; // from the working threads
        const std::atomic<bool>* Cancel = nullptr;
    };

    struct ShaderCookResult
    {
        std::vector<std::filesystem::path> Files;     // relative to CacheFolder, sorted
        std::vector<std::filesystem::path> Generated; // the generated sources the game needs in its shaders/Generated (the files' keys hash them)
        std::vector<std::string> Errors;              // one a shader of the engine that does not compile
        std::vector<std::string> ProjectErrors;       // ... of the project (its materials are lit as Default Lit)
        size_t Sources = 0;
    };

    // Writes the generated sources of the project's Material Shaders, material graphs and (`request.VoxelWorlds`) voxel worlds into
    // CustomLitShaders::GeneratedFolder(), and says in `request` which there are. False: one could not be written.
    bool WriteProjectShaders(const ProjectShaderSet& set, ShaderCookRequest& request);

    // The sources a game may use, by the paths the renderer names them with; `generated` gets the ones made from the project.
    std::vector<std::string> GameShaderSources(const ShaderCookRequest& request, std::vector<std::filesystem::path>* generated = nullptr);
    // Compiles them on up to six threads. The working directory is the engine folder (EngineFolder.h), as for the renderer.
    ShaderCookResult CookGameShaders(const ShaderCookRequest& request);
}
