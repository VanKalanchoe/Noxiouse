// The shader cache's clean-up (NoxRHI, nriPruneShaderCache): old versions go, the ones in use and foreign files stay.
#include <NRI/Extensions/NRIShaderCompiler.h>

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
