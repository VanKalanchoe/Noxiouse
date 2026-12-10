#include "Utils.h"

#include <atomic>
#include <cstring>
#include <memory>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <unordered_map>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>

#include "NoxCore/Core/Application.h"

namespace Nox
{
     /*static const SDL_DialogFileFilter filters[] = {
        { "Nox Scene *.nox", "nox" },  // Your custom filter
        { "All files",   "*" },
        { "PNG images",  "png" },
        { "JPEG images", "jpg;jpeg" },
        { "All images",  "png;jpg;jpeg" }
    };*/

    // Atomic flag to indicate when the callback is done
    std::atomic<bool> callbackDone(false);
    std::string selectedFile;

    // SDL's dialogs take extensions only ("gltf;glb;png") and refuse anything else in a pattern ("Invalid dialog file filters").
    // Windows-style patterns ("*.gltf;*.glb") are turned into that form, so either way of writing a filter works.
    static std::string NormalizeFilterPattern(const char* pattern)
    {
        std::string result;
        std::string_view rest(pattern ? pattern : "");
        while (!rest.empty())
        {
            const size_t end = rest.find(';');
            std::string_view part = rest.substr(0, end);
            rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
            while (!part.empty() && part.front() == ' ')
                part.remove_prefix(1);
            if (part.starts_with("*."))
                part.remove_prefix(2);
            else if (part.starts_with("."))
                part.remove_prefix(1);
            if (part.empty())
                continue;
            if (!result.empty())
                result += ';';
            result += part;
        }
        return result.empty() ? std::string("*") : result;
    }
    
    static void SDLCALL callback(void* userdata, const char* const* filelist, int filter)
    {
        // Cast userdata back to SDL_DialogFileFilter array
        SDL_DialogFileFilter* filters = (SDL_DialogFileFilter*)userdata;
        
        // Set the callbackDone flag to true when the callback is called
        callbackDone = true;
        
        if (!filelist) {
            SDL_Log("An error occured: %s", SDL_GetError());
            return;
        } else if (!*filelist) {
            SDL_Log("The user did not select any file.");
            SDL_Log("Most likely, the dialog was canceled.");
            return;
        }

        while (*filelist) {
            SDL_Log("Full path to selected file: '%s'", *filelist);
            selectedFile = filelist[0];
            filelist++;
        }

        if (filter < 0) {
            SDL_Log("The current platform does not support fetching "
                    "the selected filter, or the user did not select"
                    " any filter.");
        } else if (filters && filter < 2) { // (the dialogs pass two filters: theirs and "All files"; the folder dialog none)
            SDL_Log("The filter selected by the user is '%s' (%s).",
                    filters[filter].pattern, filters[filter].name);
        }
    }
    
    std::string Utility::OpenFile(const char* filter)
    {
        callbackDone = false;  // Reset the flag before opening the dialog
        selectedFile.clear();  // Clear any previous file path

        // Split the filter string by '\0'
        const char* filterName = filter;
        const std::string filterPatternText = NormalizeFilterPattern(filter + strlen(filter) + 1);
        const char* filterPattern = filterPatternText.c_str();

        // Define the filter array. Not `static`: a static local's initializer only runs on the very first call this
        // function ever makes, so every OpenFile call after the first kept showing whichever filter (e.g. "*.hdr")
        // happened to be passed in that very first call, no matter what filter later callers (Import Model, etc.)
        // actually asked for. This array only needs to live for this call, so a plain local is correct here.
        const SDL_DialogFileFilter filters[] = {
            { filterName, filterPattern },  // Use the parts from the split filter string
            { "All files", "*" }
        };

        // Show the open file dialog
        SDL_ShowOpenFileDialog(callback, (void*)filters, Application::Get().getWindow()->getHandle(), filters, SDL_arraysize(filters), SDL_GetBasePath(), false);
        
        // Loop until the callback is done (the user has made a selection)
        while (!callbackDone) {
            // Pump events to ensure the callback gets called
            SDL_PumpEvents();
            SDL_Delay(10);  // Small delay to avoid busy-waiting
        }

        // Return the selected file
        return selectedFile;
    }

    std::string Utility::SaveFile(const char* filter)
    {
        callbackDone = false;  // Reset the flag before opening the dialog
        selectedFile.clear();  // Clear any previous file path

        // Split the filter string by '\0'
        const char* filterName = filter;
        const std::string filterPatternText = NormalizeFilterPattern(filter + strlen(filter) + 1);
        const char* filterPattern = filterPatternText.c_str();

        // Define the filter array. Not `static` -- see the matching comment in OpenFile above; same bug, same fix.
        const SDL_DialogFileFilter filters[] = {
            { filterName, filterPattern },  // Use the parts from the split filter string
            { "All files", "*" }
        };

        // Show the open file dialog

        SDL_ShowSaveFileDialog(callback, nullptr, Application::Get().getWindow()->getHandle(), filters, SDL_arraysize(filters), nullptr);
        
        // Loop until the callback is done (the user has made a selection)
        while (!callbackDone) {
            // Pump events to ensure the callback gets called
            SDL_PumpEvents();
            SDL_Delay(10);  // Small delay to avoid busy-waiting
        }

        // Return the selected file
        return selectedFile;
    }

    std::string Utility::OpenFolder(const char* defaultLocation)
    {
        callbackDone = false;
        selectedFile.clear();
        SDL_ShowOpenFolderDialog(callback, nullptr, Application::Get().getWindow()->getHandle(), defaultLocation, false);
        while (!callbackDone)
        {
            SDL_PumpEvents();
            SDL_Delay(10);
        }
        return selectedFile;
    }

    namespace
    {
        // One dialog waiting for its answer: what SDL must keep until it calls back (the filters' strings), and who to tell.
        struct AsyncDialog
        {
            std::string FilterName;
            std::string FilterPattern;
            std::string DefaultLocation; // (kept until SDL calls back)
            SDL_DialogFileFilter Filters[2]{};
            std::function<void(std::vector<std::string>)> Done;
        };
        std::mutex s_DialogMutex;
        std::vector<std::pair<std::function<void(std::vector<std::string>)>, std::vector<std::string>>> s_DialogResults; // (SDL may answer on another thread)

        void SDLCALL AsyncDialogCallback(void* userdata, const char* const* filelist, int)
        {
            std::unique_ptr<AsyncDialog> dialog(static_cast<AsyncDialog*>(userdata));
            std::vector<std::string> paths;
            if (!filelist)
                SDL_Log("File dialog failed: %s", SDL_GetError());
            else
                for (const char* const* file = filelist; *file; ++file)
                    paths.emplace_back(*file);
            std::lock_guard lock(s_DialogMutex);
            s_DialogResults.emplace_back(std::move(dialog->Done), std::move(paths));
        }

        AsyncDialog* MakeDialog(const char* filter, std::function<void(std::string)> done)
        {
            auto* dialog = new AsyncDialog();
            dialog->Done = [done = std::move(done)](std::vector<std::string> paths) { if (done) done(paths.empty() ? std::string() : std::move(paths.front())); };
            if (filter)
            {
                dialog->FilterName = filter;
                dialog->FilterPattern = NormalizeFilterPattern(filter + std::strlen(filter) + 1);
            }
            dialog->Filters[0] = { dialog->FilterName.c_str(), dialog->FilterPattern.c_str() };
            dialog->Filters[1] = { "All files", "*" };
            return dialog;
        }
    }

    void Utility::OpenFileAsync(const char* filter, std::function<void(std::string)> done)
    {
        AsyncDialog* dialog = MakeDialog(filter, std::move(done));
        SDL_ShowOpenFileDialog(AsyncDialogCallback, dialog, Application::Get().getWindow()->getHandle(), dialog->Filters, 2, SDL_GetBasePath(), false);
    }

    void Utility::OpenFilesAsync(const char* filter, const std::string& defaultLocation, std::function<void(std::vector<std::string>)> done)
    {
        AsyncDialog* dialog = MakeDialog(filter, {});
        dialog->Done = std::move(done);
        dialog->DefaultLocation = defaultLocation;
        SDL_ShowOpenFileDialog(AsyncDialogCallback, dialog, Application::Get().getWindow()->getHandle(), dialog->Filters, 2,
                               dialog->DefaultLocation.empty() ? SDL_GetBasePath() : dialog->DefaultLocation.c_str(), true);
    }

    void Utility::SaveFileAsync(const char* filter, std::function<void(std::string)> done)
    {
        AsyncDialog* dialog = MakeDialog(filter, std::move(done));
        SDL_ShowSaveFileDialog(AsyncDialogCallback, dialog, Application::Get().getWindow()->getHandle(), dialog->Filters, 2, SDL_GetBasePath());
    }

    void Utility::SaveFileAsync(const char* filter, const std::string& defaultLocation, std::function<void(std::string)> done)
    {
        AsyncDialog* dialog = MakeDialog(filter, std::move(done));
        dialog->DefaultLocation = defaultLocation;
        SDL_ShowSaveFileDialog(AsyncDialogCallback, dialog, Application::Get().getWindow()->getHandle(), dialog->Filters, 2,
                               dialog->DefaultLocation.empty() ? SDL_GetBasePath() : dialog->DefaultLocation.c_str());
    }

    void Utility::OpenFolderAsync(const char* defaultLocation, std::function<void(std::string)> done)
    {
        AsyncDialog* dialog = MakeDialog(nullptr, std::move(done));
        SDL_ShowOpenFolderDialog(AsyncDialogCallback, dialog, Application::Get().getWindow()->getHandle(), defaultLocation, false);
    }

    void Utility::DeliverDialogResults()
    {
        std::vector<std::pair<std::function<void(std::vector<std::string>)>, std::vector<std::string>>> results;
        {
            std::lock_guard lock(s_DialogMutex);
            results.swap(s_DialogResults);
        }
        for (auto& [done, paths] : results)
            if (done)
                done(std::move(paths));
    }

    // load file without dialog

    std::string Utility::LoadFileFromPath(const std::string& path)
    {
        size_t dataSize;
        void* data = SDL_LoadFile(path.c_str(), &dataSize);
        if (data == nullptr)
        {
            /*VK_ERROR("Failed to load file: {}", SDL_GetError());*/
            return "";
        }

        std::string result(static_cast<char*>(data), dataSize);
        SDL_free(data);
        return result;
    }

    std::vector<uint32_t> Utility::LoadSpvFromPath(const std::string& path)
    {
        size_t dataSize;
        void* data = SDL_LoadFile(path.c_str(), &dataSize);
        if (!data || dataSize % sizeof(uint32_t) != 0)
        {
            SDL_Log("Failed to load SPIR-V file '%s': %s", path.c_str(), SDL_GetError());
            return {};
        }

        std::vector<uint32_t> result(static_cast<uint32_t*>(data), static_cast<uint32_t*>(data) + dataSize / sizeof(uint32_t));
        
        SDL_free(data);
        return result;
    }

    void Utility::SaveToFile(const char* filename, const void* data, size_t size)
    {
        if (!SDL_SaveFile(filename, data, size))
        {
            /*VK_ERROR("Failed to save file: {}", SDL_GetError());  */
        }
    }

    std::string Utility::GetCachePath()
    {
        const char* basePath  = SDL_GetBasePath();
        if (!basePath)
        {
            SDL_Log("Failed to get base path: %s", SDL_GetError());
                
        }
        std::string cachePath = std::string(basePath) + "cache/"; // no slash at start
        if (!SDL_CreateDirectory(cachePath.c_str()))
        {
            SDL_Log("Failed to create directory: %s", SDL_GetError());
        }

        return cachePath;
    }

    std::string Utility::GetCachePath(std::string name)
    {
        const char* basePath  = SDL_GetBasePath();
        if (!basePath)
        {
            SDL_Log("Failed to get base path: %s", SDL_GetError());
                
        }
        std::string cachePath = std::string(basePath) + "cache/" + name; // no slash at start
        if (!SDL_CreateDirectory(cachePath.c_str()))
        {
            SDL_Log("Failed to create directory: %s", SDL_GetError());
        }

        return cachePath;
    }

    // xxhash functions ----------------------------------
    XXH128_hash_t Utility::calcul_hash_streaming(const std::string& path)
    {
        // One asset load hashed the same source file several times (the importer's cooked-is-current
        // check, then the asset manager's change-detection baseline) - ~2s of re-reading .dds files
        // for Bistro. Reuse the result while the file's size and last-write time are unchanged; any
        // real edit changes the write time and re-hashes.
        struct CachedHash
        {
            std::uintmax_t size = 0;
            std::filesystem::file_time_type writeTime{};
            XXH128_hash_t hash{};
        };
        static std::mutex cacheMutex;
        static std::unordered_map<std::string, CachedHash> cache;

        std::error_code statError;
        const std::uintmax_t fileSize = std::filesystem::file_size(path, statError);
        const std::filesystem::file_time_type writeTime = statError ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(path, statError);
        const bool canCache = !statError;

        if (canCache)
        {
            std::scoped_lock lock(cacheMutex);
            auto cached = cache.find(path);
            if (cached != cache.end() && cached->second.size == fileSize && cached->second.writeTime == writeTime)
                return cached->second.hash;
        }

        XXH128_hash_t hash = HashFileContents(path);

        if (canCache)
        {
            std::scoped_lock lock(cacheMutex);
            cache[path] = CachedHash{ fileSize, writeTime, hash };
        }
        return hash;
    }

    XXH128_hash_t Utility::HashFileContents(const std::string& path)
    {
        constexpr size_t bufferSize = 1 * 1024 * 1024; // 1MB
        std::vector<char> buffer(bufferSize); // RAII-safe buffer

        // Open file
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) {
            std::cerr << "Failed to open file: " << path << '\n';
            return {};
        }

        // Initialize XXH3 state
        auto state = std::unique_ptr<XXH3_state_t, decltype(&XXH3_freeState)>(
            XXH3_createState(), &XXH3_freeState
        );

        if (!state) {
            std::cerr << "Failed to create XXH3 state\n";
            return {};
        }

        if (XXH3_128bits_reset(state.get()) == XXH_ERROR) {
            std::cerr << "Failed to reset XXH3 state\n";
            return {};
        }

        // Read and hash file in chunks
        while (file) {
            file.read(buffer.data(), buffer.size());
            std::streamsize readBytes = file.gcount();

            if (readBytes > 0) {
                if (XXH3_128bits_update(state.get(), buffer.data(), static_cast<size_t>(readBytes)) == XXH_ERROR) {
                    std::cerr << "Failed to update hash for file: " << path << '\n';
                    return {};
                }
            }
        }

        return XXH3_128bits_digest(state.get());
    }

    // Save hash to file
    void Utility::saveHashToFile(const std::string& hashFile, const XXH128_hash_t& hash) {
        std::ofstream out(hashFile, std::ios::binary);
        out.write(reinterpret_cast<const char*>(&hash), sizeof(hash));
    }

    // Load hash from file
    bool Utility::loadHashFromFile(const std::string& hashFile, XXH128_hash_t& hash) {
        std::ifstream in(hashFile, std::ios::binary);
        if (!in) return false;
        in.read(reinterpret_cast<char*>(&hash), sizeof(hash));
        return in.good();
    }
}
