#include "PluginManager.h"

#include "NoxCore/Core/Log.h"
#include "NoxCore/Core/Version.h"

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <Windows.h>
#else
    #include <dlfcn.h>
#endif

namespace Nox
{
    namespace
    {
        void PluginLogInfo(const char* msg) { if (msg) NOX_CORE_INFO("[Plugin] {}", msg); }
        void PluginLogWarn(const char* msg) { if (msg) NOX_CORE_WARN("[Plugin] {}", msg); }
        void PluginLogError(const char* msg) { if (msg) NOX_CORE_ERROR("[Plugin] {}", msg); }

        NoxEngineAPI MakeEngineAPI()
        {
            return NoxEngineAPI{
                NOX_PLUGIN_ABI_VERSION,
                kEngineVersion,
                &PluginLogInfo,
                &PluginLogWarn,
                &PluginLogError
            };
        }

        void* OpenSharedLib(const std::filesystem::path& path)
        {
#ifdef _WIN32
            return reinterpret_cast<void*>(LoadLibraryW(path.c_str()));
#else
            return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        }

        void* GetSymbol(void* handle, const char* name)
        {
#ifdef _WIN32
            return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
#else
            return dlsym(handle, name);
#endif
        }

        void CloseSharedLib(void* handle)
        {
            if (!handle)
                return;
#ifdef _WIN32
            FreeLibrary(reinterpret_cast<HMODULE>(handle));
#else
            dlclose(handle);
#endif
        }
    }

    std::filesystem::path PluginManager::ResolvePluginPath(const std::filesystem::path& projectDirectory, std::string_view pluginName)
    {
        std::filesystem::path p(pluginName);
        if (!p.has_extension())
        {
#ifdef _WIN32
            p.replace_extension(".dll");
#elif defined(__APPLE__)
            p.replace_extension(".dylib");
#else
            p.replace_extension(".so");
#endif
        }
        if (p.is_absolute())
            return p;
        return projectDirectory / "Plugins" / p;
    }

    bool PluginManager::LoadPlugin(const std::filesystem::path& libraryPath, std::string* outError)
    {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(libraryPath, ec))
        {
            const std::string err = "Plugin library not found: " + libraryPath.generic_string();
            NOX_CORE_WARN("PluginManager: {}", err);
            if (outError) *outError = err;
            return false;
        }

        void* handle = OpenSharedLib(libraryPath);
        if (!handle)
        {
            const std::string err = "Failed to load shared library: " + libraryPath.generic_string();
            NOX_CORE_ERROR("PluginManager: {}", err);
            if (outError) *outError = err;
            return false;
        }

        auto registerFn = reinterpret_cast<NoxPluginRegisterFn>(GetSymbol(handle, NOX_PLUGIN_REGISTER_SYMBOL));
        auto shutdownFn = reinterpret_cast<NoxPluginShutdownFn>(GetSymbol(handle, NOX_PLUGIN_SHUTDOWN_SYMBOL));
        if (!registerFn)
        {
            const std::string err = "Plugin missing symbol '" NOX_PLUGIN_REGISTER_SYMBOL "': " + libraryPath.generic_string();
            NOX_CORE_ERROR("PluginManager: {}", err);
            CloseSharedLib(handle);
            if (outError) *outError = err;
            return false;
        }

        const NoxEngineAPI api = MakeEngineAPI();
        NoxPluginInfo info{};
        const int32_t rc = registerFn(&api, &info);
        if (rc != 0 || info.AbiVersion != NOX_PLUGIN_ABI_VERSION)
        {
            const std::string err = "Plugin registration failed or ABI mismatch (expected " +
                                    std::to_string(NOX_PLUGIN_ABI_VERSION) + ", got " + std::to_string(info.AbiVersion) + ")";
            NOX_CORE_ERROR("PluginManager: {} ({})", err, libraryPath.generic_string());
            if (shutdownFn)
                shutdownFn();
            CloseSharedLib(handle);
            if (outError) *outError = err;
            return false;
        }

        LoadedPlugin loaded;
        loaded.Name = (info.Name && info.Name[0] != '\0') ? info.Name : libraryPath.stem().string();
        loaded.Version = (info.Version && info.Version[0] != '\0') ? info.Version : "1.0.0";
        loaded.Author = (info.Author && info.Author[0] != '\0') ? info.Author : "";
        loaded.LibraryPath = libraryPath;
        loaded.NativeHandle = handle;
        loaded.ShutdownFn = shutdownFn;

        NOX_CORE_INFO("PluginManager: loaded '{}' v{} from {}", loaded.Name, loaded.Version, libraryPath.generic_string());
        m_Plugins.push_back(std::move(loaded));
        return true;
    }

    size_t PluginManager::LoadProjectPlugins(const std::filesystem::path& projectDirectory, const std::vector<std::string>& pluginNames)
    {
        size_t loadedCount = 0;
        for (const std::string& name : pluginNames)
        {
            if (name.empty())
                continue;
            const std::filesystem::path path = ResolvePluginPath(projectDirectory, name);
            if (LoadPlugin(path))
                ++loadedCount;
        }
        return loadedCount;
    }

    bool PluginManager::UnloadPlugin(std::string_view name)
    {
        for (auto it = m_Plugins.begin(); it != m_Plugins.end(); ++it)
        {
            if (it->Name == name)
            {
                if (it->ShutdownFn)
                    it->ShutdownFn();
                CloseSharedLib(it->NativeHandle);
                m_Plugins.erase(it);
                return true;
            }
        }
        return false;
    }

    void PluginManager::UnloadAll()
    {
        for (size_t i = m_Plugins.size(); i-- > 0;)
        {
            if (m_Plugins[i].ShutdownFn)
                m_Plugins[i].ShutdownFn();
            CloseSharedLib(m_Plugins[i].NativeHandle);
        }
        m_Plugins.clear();
    }

    bool PluginManager::IsLoaded(std::string_view name) const
    {
        for (const auto& p : m_Plugins)
            if (p.Name == name)
                return true;
        return false;
    }
}
