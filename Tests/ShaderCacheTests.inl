// The shader cache's clean-up (NoxRHI, nriPruneShaderCache): old versions go, the ones in use and foreign files stay.
#include <NRI/Extensions/NRIShaderCompiler.h>
#include <NRIHPP/NRI.hpp>

void TestShaderCachePrune()
{
    std::printf("Shader cache\n");
    namespace fs = std::filesystem;
    const fs::path cache = fs::temp_directory_path() / "NoxShaderCacheTest";
    std::error_code error;
    fs::remove_all(cache, error);
    fs::create_directories(cache / "SSGI");
    fs::create_directories(cache / "Water");
    const auto write = [&](const char* name, int daysOld)
    {
        std::ofstream(cache / name, std::ios::binary) << "1234567890";
        fs::last_write_time(cache / name, fs::file_time_type::clock::now() - std::chrono::hours(24 * daysOld));
    };
    const auto exists = [&](const char* name) { return fs::exists(cache / name); };
    write("SSGI/SSGI.frag.traceMain.11.bin", 60);
    write("SSGI/SSGI.frag.traceMain.11.spv", 60);
    write("SSGI/SSGI.frag.traceMain.12.bin", 50);
    write("SSGI/SSGI.frag.traceMain.12.spv", 1);       // still used: its other file stays with it
    write("SSGI/SSGI.frag.traceMain.13.dxil.bin", 40);
    write("SSGI/SSGI.frag.traceMain.14.bin", 3);
    write("SSGI/SSGI.frag.traceMain.15.bin", 0);
    write("SSGI/SSGI.frag.denoiseMain.11.bin", 90);    // the stage's only versions: never the last two
    write("SSGI/SSGI.frag.denoiseMain.12.bin", 80);
    write("SSGI/SSGI.frag.denoiseMain.13.nrmtl", 100);
    write("SSGI/notes.txt", 90);
    write("SSGI/SSGI.frag.traceMain.old.bin", 90);     // (no hash)
    write("Water/Water.comp.main.7.bin", 200);
    write("pipeline_count.txt", 90);
    uint64_t bytes = 0;
    const uint32_t files = nriPruneShaderCache(cache.string().c_str(), 14, 2, &bytes);
    Check(files == 4 && bytes == 40, "four old files deleted, their size told");
    Check(!exists("SSGI/SSGI.frag.traceMain.11.bin") && !exists("SSGI/SSGI.frag.traceMain.11.spv") && !exists("SSGI/SSGI.frag.traceMain.13.dxil.bin"), "a stage's unused versions are deleted, all their files");
    Check(exists("SSGI/SSGI.frag.traceMain.12.bin") && exists("SSGI/SSGI.frag.traceMain.12.spv") && exists("SSGI/SSGI.frag.traceMain.14.bin") && exists("SSGI/SSGI.frag.traceMain.15.bin"), "every version used in the last days stays, also the third");
    Check(exists("SSGI/SSGI.frag.denoiseMain.11.bin") && exists("SSGI/SSGI.frag.denoiseMain.12.bin") && !exists("SSGI/SSGI.frag.denoiseMain.13.nrmtl") && exists("Water/Water.comp.main.7.bin"), "a stage's two newest versions stay, however old");
    Check(exists("SSGI/notes.txt") && exists("SSGI/SSGI.frag.traceMain.old.bin") && exists("pipeline_count.txt"), "files that are not cached shaders stay");
    Check(nriPruneShaderCache(cache.string().c_str(), 14, 2, nullptr) == 0 && nriPruneShaderCache((cache / "none").string().c_str(), 14, 2, nullptr) == 0 && nriPruneShaderCache(nullptr, 14, 2, nullptr) == 0, "nothing left to delete; a cache that is not there");
    fs::remove_all(cache, error);
}

// Shaders compiled into the cache without a graphics card (NoxRHI, nriShaderCompilerCook): what packaging a game uses.
void TestShaderCook()
{
    std::printf("Shader cook\n");
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "NoxShaderCookTest";
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder);
    const auto write = [&](const char* name, const char* text) { std::ofstream(folder / name, std::ios::binary) << text; };
    write("Shared.slang", "static const float Scale = 2.0;\n");
    write("Cooked.slang", "#include \"Shared.slang\"\n"
                          "[shader(\"vertex\")] float4 vertMain(uint id : SV_VertexID) : SV_Position { return float4(id * Scale, 0, 0, 1); }\n"
                          "[shader(\"fragment\")] float4 fragMain() : SV_Target { return float4(Scale, 0, 0, 1); }\n");
    write("Broken.slang", "[shader(\"fragment\")] float4 fragMain() : SV_Target { return missing; }\n");
    const std::string source = (folder / "Cooked.slang").string(), cache = (folder / "cache").string();
    for (const nri::GraphicsAPI api : { NRI_GRAPHICS_API_VULKAN, NRI_GRAPHICS_API_D3D12 })
    {
        const char* extension = api == NRI_GRAPHICS_API_D3D12 ? ".dxil.bin" : ".spv";
        nri::ShaderCompiler compiler = nri::createSlangCompiler();
        compiler.setTargetAPI(api);
        const std::string hash = std::to_string(compiler.sourceHash(source));
        const std::vector<std::string> expected = { "Cooked/Cooked.vert.vertMain." + hash + extension, "Cooked/Cooked.frag.fragMain." + hash + extension };
        const std::vector<std::string> files = compiler.cook(source, cache);
        Check(files == expected && fs::file_size(folder / "cache" / files[0]) > 100, "every entry point is compiled to the file a pipeline looks for");
        // A cooked source is not compiled again; one with a missing file is.
        std::ofstream(folder / "cache" / files[0], std::ios::binary | std::ios::trunc) << "kept";
        Check(compiler.cook(source, cache) == expected && fs::file_size(folder / "cache" / files[0]) == 4, "a source that is cooked is not compiled again");
        fs::remove(folder / "cache" / files[1]);
        Check(compiler.cook(source, cache) == expected && fs::exists(folder / "cache" / files[1]), "one with a missing file is");
        // A game with its shaders in an archive: the key comes from there, though the source is gone (only without a compiler: this one has it).
        static std::string s_key;
        s_key = hash;
        nriSetShaderArchive([](const char* file, void (NRI_CALL* accept)(const void*, size_t, void*), void* target, void*)
        {
            if (std::string_view(file) != "Cooked/Cooked.hash")
                return false;
            accept(s_key.data(), s_key.size(), target);
            return true;
        }, nullptr);
        Check(std::to_string(compiler.sourceHash(source)) == hash, "with a compiler the key is the source's own");
        nriSetShaderArchive(nullptr, nullptr);
        const std::vector<fs::path> names(files.begin(), files.end());
        const auto keys = Nox::ShaderPackHashes(names);
        Check(keys.size() == 1 && keys.contains("Cooked/Cooked.hash") && keys.at("Cooked/Cooked.hash") == hash, "the pack gets the key a source's files have");
        write("Shared.slang", api == NRI_GRAPHICS_API_VULKAN ? "static const float Scale = 3.0;\n" : "static const float Scale = 4.0;\n");
        Check(compiler.cook(source, cache) != expected, "a changed include gives new files");
        bool failed = false;
        try
        {
            compiler.cook((folder / "Broken.slang").string(), cache);
        }
        catch (const std::exception&)
        {
            failed = true;
        }
        Check(failed && !fs::exists(folder / "cache/Broken"), "one that does not compile is an error and leaves no file");
    }
    fs::remove_all(folder, error);
}

// Which shaders a game gets with ray tracing (Project Settings > Rendering) on and off, and that the ones without rays really have none: a
// graphics card without ray tracing refuses a shader with a ray query anywhere in it.
void TestRayTracingShaders()
{
    std::printf("Ray tracing shaders\n");
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path before = fs::current_path();
    const Nox::EngineFolderSearch engine = Nox::FindEngineFolder({}, before, before);
    if (engine.Folder.empty())
    {
        std::printf("  (no engine folder: skipped)\n");
        return;
    }
    fs::current_path(engine.Folder, error);
    const auto has = [](const std::vector<std::string>& sources, std::string_view name)
    {
        return std::any_of(sources.begin(), sources.end(), [&](const std::string& source) { return source.ends_with(name); });
    };
    Nox::ShaderCookRequest request;
    request.MaterialShaders = request.MaterialGraphs = request.RayTracedGraphs = request.VoxelWorlds = true;
    const std::vector<std::string> on = Nox::GameShaderSources(request);
    request.RayTracing = false;
    const std::vector<std::string> off = Nox::GameShaderSources(request);
    Check(std::includes(on.begin(), on.end(), off.begin(), off.end()) && off.size() < on.size(), "a game without ray tracing gets a part of the shaders of one with it");
    for (const char* name : { "/ShadowMask.slang", "/Reflection.slang", "/PathTracerCompute.slang", "/ReSTIRDIInitial.slang", "/DDGIRadiance.slang",
                              "/ScreenProbeTrace.slang", "/DeferredLighting.slang", "/Material_TransparentLit_Mesh.slang", "/DeferredLightingCustomLit.slang" })
        Check(has(on, name) && !has(off, name), "{}", name);
    for (const char* name : { "/DeferredLightingRaster.slang", "/Material_TransparentLit_MeshRaster.slang", "/ParticlesRaster.slang", "/VolumetricFogRaster.slang",
                              "/DeferredLightingCustomLitRaster.slang", "/TransparentLitCustomLitRaster.slang", "/PostProcess.slang", "/Voxel.slang" })
        Check(has(on, name) && has(off, name), "{}", name);

    // Two of them compiled (the smallest; an export compiles them all): their SPIR-V needs no ray tracing capability (4472 RayQueryKHR,
    // 4479 RayTracingKHR), the version with rays does.
    const fs::path cache = fs::temp_directory_path() / "NoxRayTracingShaderTest";
    fs::remove_all(cache, error);
    nri::ShaderCompiler compiler = nri::createSlangCompiler();
    compiler.setTargetAPI(NRI_GRAPHICS_API_VULKAN);
    Nox::SetEngineShaderSearchPaths(compiler);
    const auto traces = [&](const char* source)
    {
        bool found = false;
        for (const std::string& file : compiler.cook(source, cache.string()))
        {
            std::ifstream in(cache / file, std::ios::binary);
            std::vector<uint32_t> words(static_cast<size_t>(fs::file_size(cache / file) / 4));
            in.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(words.size() * 4));
            for (size_t at = 5; at < words.size() && (words[at] & 0xFFFF) == 17 /* OpCapability */; at += words[at] >> 16)
                found |= words[at + 1] == 4472 || words[at + 1] == 4479;
        }
        return found;
    };
    try
    {
        Check(!traces("assets/shaders/ParticlesRaster.slang") && traces("assets/shaders/Particles.slang"), "particles: rays only in the version for ray tracing");
        Check(!traces("assets/shaders/VolumetricFogRaster.slang") && traces("assets/shaders/VolumetricFog.slang"), "fog: rays only in the version for ray tracing");
    }
    catch (const std::exception& e)
    {
        Check(false, "{}", e.what());
    }
    fs::remove_all(cache, error);
    fs::current_path(before, error);
}
