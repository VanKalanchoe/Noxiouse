#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "NoxCore/Plugin/NoxPluginAPI.h"

namespace Nox
{
    struct LoadedPlugin
    {
        std::string Name;
        std::string Version;
        std::string Author;
        std::filesystem::path LibraryPath;
        void* NativeHandle = nullptr;
        NoxPluginShutdownFn ShutdownFn = nullptr;
    };

    // Loads and manages optional per-project native C ABI plugins declared in .nproj Plugins: (GS8).
    class PluginManager
    {
    public:
        ~PluginManager() { UnloadAll(); }

        // Loads a single native plugin DLL/.so/.dylib and invokes NoxPluginRegister.
        bool LoadPlugin(const std::filesystem::path& libraryPath, std::string* outError = nullptr);

        // Loads all plugins listed in a project's `Plugins:` manifest from `<projectDir>/Plugins/`.
        size_t LoadProjectPlugins(const std::filesystem::path& projectDirectory, const std::vector<std::string>& pluginNames);

        bool UnloadPlugin(std::string_view name);
        void UnloadAll();

        bool IsLoaded(std::string_view name) const;
        const std::vector<LoadedPlugin>& GetLoadedPlugins() const { return m_Plugins; }

        static std::filesystem::path ResolvePluginPath(const std::filesystem::path& projectDirectory, std::string_view pluginName);

    private:
        std::vector<LoadedPlugin> m_Plugins;
    };
}
