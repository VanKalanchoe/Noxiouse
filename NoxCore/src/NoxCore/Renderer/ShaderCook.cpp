#include "NoxCore/Renderer/ShaderCook.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>

#include <NRIHPP/NRI.hpp>
#include <NoxUI/Backends/noxui_impl_noxrhi.h>
#include <SDL3/SDL_filesystem.h>

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/VirtualFileSystem.h"

namespace Nox
{
    void SetEngineShaderSearchPaths(nri::ShaderCompiler& compiler)
    {
        // RTXDI's headers: from the source tree next to the editor, else from assets/shaders/ThirdParty/RTXDI (a packaged game and an
        // installed editor get them there -- GamePackager / the install rules). Last on the list, so the editor's own resolution and
        // with it the shader cache's keys stay the same: the key hashes the included files' contents, which are the same files.
        static constexpr std::array<std::string_view, 18> searchPaths = {
            "../NoxCore/src/NoxCore/Renderer",
            "shaders",
            "../shaders",
            "../../shaders",
            "assets/shaders",
            "../assets/shaders",
            "../../assets/shaders",
            "../NoxCore/vendors/RTXDI/Include",
            "../../NoxCore/vendors/RTXDI/Include",
            "../../../NoxCore/vendors/RTXDI/Include",
            "../NoxCore/vendors/RTXDI/Include/Rtxdi",
            "../../NoxCore/vendors/RTXDI/Include/Rtxdi",
            "../../../NoxCore/vendors/RTXDI/Include/Rtxdi",
            "../NoxCore/vendors/RTXDI/shaders",
            "../../NoxCore/vendors/RTXDI/shaders",
            "../../../NoxCore/vendors/RTXDI/shaders",
            "assets/shaders/ThirdParty/RTXDI/Include",
            "assets/shaders/ThirdParty/RTXDI/Include/Rtxdi"
        };
        compiler.setSearchPaths(searchPaths);
    }

    size_t ProjectShaderSet::ShaderCount() const
    {
        return static_cast<size_t>(std::count_if(ShaderPaths.begin(), ShaderPaths.end(), [](const std::string& path) { return !path.empty(); }));
    }

    ProjectShaderSet BuildProjectShaderSet(const std::vector<CustomLitSource>& shaders, const std::vector<ProjectMaterialGraph>& graphs,
                                           const std::vector<std::string>& previousShaders, const std::vector<std::string>& previousGraphs)
    {
        ProjectShaderSet set;
        // The Material Shaders (those defining light()/ambient()), and the material graphs whose Custom Light / Custom Ambient light a
        // Custom Lit material (step 4c part 5): each takes a slot of the same dispatcher.
        set.ShaderSources.reserve(shaders.size());
        for (const CustomLitSource& shader : shaders)
            if (shader.Graph || CustomLitShaders::HasLightFunctions(shader.Code) || !CustomLitShaders::HasSurfaceFunction(shader.Code))
                set.ShaderSources.push_back(shader);
        for (const ProjectMaterialGraph& graph : graphs)
            if (graph.Program.Valid && !graph.Program.LightCode.empty())
                set.ShaderSources.push_back({ graph.Path, graph.Program.LightCode, std::string(), true });
        set.ShaderPaths = CustomLitShaders::AssignSlots(previousShaders, set.ShaderSources);
        // Every graph has a slot, compiling or not (a graph fixed later keeps it); one that does not compile has no case in the shader.
        std::vector<std::string> names;
        for (const ProjectMaterialGraph& graph : graphs)
        {
            names.push_back(graph.Path);
            // A graph that connects no Material Output pin changes nothing: no case, no build (a new graph is one -- creating it
            // compiled every variant again, the user's test).
            if (graph.Program.Valid && graph.Program.Outputs == 0 && graph.Program.Outputs2 == 0)
                continue;
            if (graph.Program.Valid)
            {
                set.GraphSources.push_back({ graph.Path, graph.Program.Code, graph.Program.MaskCode, graph.Program.SurfaceCode, graph.Program.VertexCode });
                set.Programs.emplace(graph.Path, graph.Program);
            }
            else
                set.GraphErrors.emplace(graph.Path, graph.Program.Error);
        }
        // Step 5: hand-written surface() in Material Shaders (.slang) takes a slot in the same surface dispatcher.
        for (const CustomLitSource& shader : shaders)
        {
            if (shader.Graph || !CustomLitShaders::HasSurfaceFunction(shader.Code))
                continue;
            uint32_t outputs = 0, outputs2 = 0;
            CustomLitShaders::DetectSurfaceOutputs(shader.Code, outputs, outputs2);
            names.push_back(shader.Path);
            set.GraphSources.push_back(CustomLitShaders::BuildShaderSurfaceSource(shader, outputs));
            MaterialGraphProgram program;
            program.Valid = true;
            program.Outputs = outputs;
            program.Outputs2 = outputs2;
            set.Programs.emplace(shader.Path, std::move(program));
        }
        set.GraphPaths = CustomLitShaders::AssignPathSlots(previousGraphs, names);
        return set;
    }

    bool GraphsUseRayTracing(const std::unordered_map<std::string, MaterialGraphProgram>& programs)
    {
        // A graph's mask cuts ray hits, its surface colours them (reflections, the path tracer, GI): any graph built.
        return std::any_of(programs.begin(), programs.end(), [](const auto& entry)
        {
            return !entry.second.MaskCode.empty() || (entry.second.Outputs & ~(MaterialGraphOutputOpacityMask | MaterialGraphOutputWorldPositionOffset)) != 0u;
        });
    }

    namespace
    {
        constexpr std::string_view kShaderFolder = "assets/shaders";

        // Shaders no game uses: the editor's own (their pipelines are made with Renderer::m_isEditor only) and those no pipeline names. One
        // missing here only makes a package a little larger.
        constexpr std::array<std::string_view, 13> kNotInGames = {
            "Wireframe.slang", "SelectionMask.slang", "EditorProxy.slang", "CircleMesh.slang", "QuadMesh.slang", "TextMesh.slang",
            "VisibilityDebug.slang", "PathTracer.slang", "quad.slang", "shader.slang", "UI/UIPrimitives.slang", "EditorRaycast.slang",
            "RayTracingOffset.slang" // (only a template: its variant with the project's material graphs is the one that runs)
        };

        // What only ray tracing runs (Renderer::isRayTracingAvailable): the passes that trace, and those around them that do not (resampling,
        // probes, denoiser guides). DeferredLighting, Material_TransparentLit_Mesh, Particles and VolumetricFog are the versions with rays;
        // their ...Raster.slang light without.
        bool IsRayTracingShader(std::string_view relative)
        {
            constexpr std::array<std::string_view, 15> kFiles = {
                "ShadowMask.slang", "Reflection.slang", "RTAO.slang", "RTUpsample.slang", "NRDGuides.slang", "RRGuides.slang", "YCoCgDecodeInPlace.slang",
                "PTComposite.slang", "EmissiveLightGrid.slang", "DeferredLighting.slang", "Material_TransparentLit_Mesh.slang", "Particles.slang",
                "VolumetricFog.slang", "PathTracerSignals.slang", "EditorRaycast.slang"
            };
            return relative.starts_with("RTXDI/") || relative.starts_with("PathTracer/") || relative.starts_with("DDGI") || relative.starts_with("ScreenProbe") ||
                   std::find(kFiles.begin(), kFiles.end(), relative) != kFiles.end();
        }

        bool HasEntryPoint(const std::filesystem::path& source)
        {
            if (source.stem().string().ends_with("Raster")) // (NOX_NO_RAYS and the include of the file with the entry points)
                return true;
            std::ifstream file(source, std::ios::binary);
            for (std::string line; std::getline(file, line);)
            {
                const size_t first = line.find_first_not_of(" \t");
                if (first != std::string::npos && line.compare(first, 8, "[shader(") == 0)
                    return true;
            }
            return false;
        }
    }

    namespace
    {
        std::filesystem::path s_shaderPackRoot; // (a folder that is only in the pack)
    }

    bool MountShaderPack(const std::filesystem::path& pack)
    {
        const std::filesystem::path root = pack.parent_path() / "Shaders.npak.files";
        if (!VFS::MountPack(pack, root))
            return false;
        s_shaderPackRoot = root;
        nriSetShaderArchive([](const char* file, void (NRI_CALL* accept)(const void*, size_t, void*), void* target, void*)
        {
            std::vector<char> bytes;
            if (!VFS::ReadBytes(s_shaderPackRoot / file, bytes))
                return false;
            accept(bytes.data(), bytes.size(), target);
            return true;
        }, nullptr);
        return true;
    }

    std::map<std::string, std::string> ShaderPackHashes(const std::vector<std::filesystem::path>& files)
    {
        std::map<std::string, std::string> hashes;
        for (const std::filesystem::path& file : files)
        {
            const std::string stem = file.parent_path().generic_string();
            std::string name = file.filename().string();
            for (const std::string_view extension : { ".dxil.bin", ".spv" })
                if (name.ends_with(extension))
                {
                    name.resize(name.size() - extension.size());
                    const auto [entry, added] = hashes.emplace(stem + "/" + stem + ".hash", name.substr(name.rfind('.') + 1));
                    if (!added && entry->second != name.substr(name.rfind('.') + 1))
                        throw std::runtime_error("two shader sources are called " + stem + ": the game could not tell them apart");
                    break;
                }
        }
        return hashes;
    }

    bool ShaderSourceAvailable(const std::filesystem::path& source)
    {
        const std::string stem = source.stem().string();
        std::error_code error;
        return (!s_shaderPackRoot.empty() && VFS::Exists(s_shaderPackRoot / stem / (stem + ".hash"))) || std::filesystem::exists(source, error);
    }

    bool WriteProjectShaders(const ProjectShaderSet& set, ShaderCookRequest& request)
    {
        request.MaterialShaders = set.ShaderCount() > 0;
        request.MaterialGraphs = !set.Programs.empty();
        request.RayTracedGraphs = GraphsUseRayTracing(set.Programs);
        std::error_code error;
        std::filesystem::create_directories(CustomLitShaders::GeneratedFolder(), error);
        if (request.MaterialShaders || request.MaterialGraphs)
            CustomLitShaders::WriteGenerated(set.ShaderPaths, set.ShaderSources, set.GraphPaths, set.GraphSources);
        if (request.VoxelWorlds && request.RayTracing && !CustomLitShaders::WriteVoxelRayVariants())
            return false;
        std::vector<std::filesystem::path> generated;
        const std::vector<std::string> sources = GameShaderSources(request, &generated);
        return std::all_of(sources.begin(), sources.end(), [&](const std::string& source) { return std::filesystem::exists(source, error); });
    }

    std::vector<std::string> GameShaderSources(const ShaderCookRequest& request, std::vector<std::filesystem::path>* generated)
    {
        std::vector<std::string> sources;
        std::error_code error;
        for (std::filesystem::recursive_directory_iterator it(kShaderFolder, error), end; !error && it != end; it.increment(error))
        {
            if (!it->is_regular_file(error) || it->path().extension() != ".slang")
                continue;
            const std::string relative = it->path().lexically_relative(kShaderFolder).generic_string();
            if (relative.starts_with("ThirdParty/") || std::find(kNotInGames.begin(), kNotInGames.end(), relative) != kNotInGames.end() ||
                (!request.RayTracing && IsRayTracingShader(relative)))
                continue;
            if (HasEntryPoint(it->path()))
                sources.push_back(it->path().generic_string());
        }

        namespace Lit = CustomLitShaders;
        std::vector<std::string> made;
        const bool materials = request.MaterialShaders || request.MaterialGraphs;
        if (request.MaterialShaders)
            made.push_back(Lit::DeferredRasterSourcePath().generic_string());
        if (materials)
            made.push_back(Lit::ForwardRasterSourcePath().generic_string());
        if (request.MaterialShaders && request.RayTracing)
            made.push_back(Lit::DeferredSourcePath().generic_string());
        if (materials && request.RayTracing)
            made.push_back(Lit::ForwardSourcePath().generic_string());
        if (request.MaterialGraphs)
            for (const std::filesystem::path& path : { Lit::ForwardMeshSourcePath(), Lit::GBufferSourcePath(), Lit::VisibilitySourcePath(),
                                                       Lit::RayTracingOffsetSourcePath() })
                made.push_back(path.generic_string());
        if (request.RayTracedGraphs && request.RayTracing)
            for (const Lit::RayTracingMaskVariant& variant : Lit::RayTracingMaskVariants())
                made.push_back(variant.Variant);
        if (request.VoxelWorlds && request.RayTracing)
        {
            std::vector<std::string> voxel;
            for (const char* source : { "assets/shaders/RTXDI/GI/ReSTIRGISpatial.slang", "assets/shaders/VolumetricFog.slang",
                                        "assets/shaders/Particles.slang", "assets/shaders/Material_TransparentLit_Mesh.slang" })
                voxel.push_back(Lit::VoxelRayVariant(source));
            for (const Lit::RayTracingMaskVariant& variant : Lit::RayTracingMaskVariants())
            {
                voxel.push_back(Lit::VoxelRayVariant(variant.Source));
                if (request.RayTracedGraphs)
                    voxel.push_back(Lit::VoxelRayVariant(variant.Variant));
            }
            if (request.MaterialShaders)
                voxel.push_back(Lit::VoxelRayVariant(Lit::DeferredSourcePath().generic_string()));
            if (materials)
                voxel.push_back(Lit::VoxelRayVariant(Lit::ForwardSourcePath().generic_string()));
            if (request.RayTracedGraphs)
                voxel.push_back((Lit::GeneratedFolder() / "PathTracerVoxelGraphMask.slang").generic_string());
            made.insert(made.end(), voxel.begin(), voxel.end());
        }
        sources.insert(sources.end(), made.begin(), made.end());

        // The game finds a binary by its source's hash, so it needs the generated sources with every generated file they include.
        if (generated)
        {
            std::set<std::filesystem::path> needed;
            if (materials)
                needed.insert(Lit::GeneratedFolder() / "CustomLitShaders.txt"); // (the manifest: which slot is which)
            std::vector<std::filesystem::path> open(made.begin(), made.end());
            while (!open.empty())
            {
                const std::filesystem::path path = open.back();
                open.pop_back();
                if (!needed.insert(path).second)
                    continue;
                std::ifstream file(path, std::ios::binary);
                for (std::string line; std::getline(file, line);)
                {
                    if (!line.starts_with("#include \""))
                        continue;
                    const std::filesystem::path included = path.parent_path() / line.substr(10, line.find('"', 10) - 10);
                    if (std::filesystem::exists(included, error))
                        open.push_back(included);
                }
            }
            generated->assign(needed.begin(), needed.end());
        }
        std::sort(sources.begin(), sources.end());
        return sources;
    }

    ShaderCookResult CookGameShaders(const ShaderCookRequest& request)
    {
        ShaderCookResult result;
        std::vector<std::string> sources = GameShaderSources(request, &result.Generated);
        // NoxUI's shader is in its code: written to the file the game writes it to as well (Renderer::InitNoxUI).
        const char* base = SDL_GetBasePath();
        const std::string ui = (std::filesystem::path(base ? base : "") / "shader_cache_noxui" / "noxui_primitives_builtin.slang").string();
        try
        {
            sources.push_back(NoxUI::Detail::EnsureShaderFile({}, ui));
        }
        catch (const std::exception& e)
        {
            result.Errors.push_back(e.what());
        }
        result.Sources = sources.size();
        // The slowest first, so that no thread is left alone with them at the end.
        std::stable_sort(sources.begin(), sources.end(), [](const std::string& a, const std::string& b)
        {
            const auto slow = [](const std::string& s) { return s.find("TransparentLit") != std::string::npos ? 0 : s.find("RTXDI") != std::string::npos || s.find("PathTracer") != std::string::npos ? 1 : 2; };
            return slow(a) < slow(b);
        });

        std::vector<nri::GraphicsAPI> apis;
        if (request.Vulkan)
            apis.push_back(NRI_GRAPHICS_API_VULKAN);
        if (request.D3D12)
            apis.push_back(NRI_GRAPHICS_API_D3D12);
        const size_t total = sources.size() * apis.size();
        const std::string cache = request.CacheFolder.string();
        size_t finished = 0;
        std::mutex mutex;
        for (const nri::GraphicsAPI api : apis)
        {
            nri::ShaderCompiler compiler = nri::createSlangCompiler();
            compiler.setTargetAPI(api);
            SetEngineShaderSearchPaths(compiler);
            std::atomic<size_t> next{ 0 };
            const auto work = [&]()
            {
                for (size_t i = next.fetch_add(1); i < sources.size() && !(request.Cancel && request.Cancel->load()); i = next.fetch_add(1))
                {
                    std::vector<std::string> files;
                    std::string failure;
                    try
                    {
                        files = compiler.cook(sources[i], cache);
                    }
                    catch (const std::exception& e)
                    {
                        failure = sources[i] + (api == NRI_GRAPHICS_API_D3D12 ? " (DirectX 12): " : " (Vulkan): ") + e.what();
                    }
                    size_t done = 0;
                    {
                        std::lock_guard lock(mutex);
                        for (std::string& file : files)
                            result.Files.emplace_back(std::move(file));
                        if (!failure.empty())
                            (sources[i].starts_with(kShaderFolder) ? result.Errors : result.ProjectErrors).push_back(std::move(failure));
                        done = ++finished;
                    }
                    if (request.Progress)
                        request.Progress(done, total);
                }
            };
            std::vector<std::thread> threads;
            const unsigned count = std::clamp(std::thread::hardware_concurrency() / 2u, 1u, 6u); // (the compiler has as many sessions)
            for (unsigned i = 1; i < count; ++i)
                threads.emplace_back(work);
            work();
            for (std::thread& thread : threads)
                thread.join();
        }
        std::sort(result.Files.begin(), result.Files.end());
        result.Files.erase(std::unique(result.Files.begin(), result.Files.end()), result.Files.end());
        return result;
    }
}
