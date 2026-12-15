#pragma once

#include <stdint.h>

// Stable C ABI for optional per-project native plugins under <Project>/Plugins/ (GS8).
// Mirrors Godot's GDExtension / Unreal's Project Plugin escape hatch without exposing C++ STL or NoxCore internals.
#ifdef __cplusplus
extern "C" {
#endif

#define NOX_PLUGIN_ABI_VERSION 1u

typedef struct NoxPluginInfo
{
    uint32_t AbiVersion;
    const char* Name;
    const char* Version;
    const char* Author;
} NoxPluginInfo;

typedef struct NoxEngineAPI
{
    uint32_t AbiVersion;
    const char* EngineVersion;
    void (*LogInfo)(const char* message);
    void (*LogWarn)(const char* message);
    void (*LogError)(const char* message);
} NoxEngineAPI;

// Required exported C entry points for a native Nox plugin shared library:
//   NOX_PLUGIN_EXPORT int32_t NoxPluginRegister(const NoxEngineAPI* api, NoxPluginInfo* outInfo);
//   NOX_PLUGIN_EXPORT void    NoxPluginShutdown(void);
typedef int32_t (*NoxPluginRegisterFn)(const NoxEngineAPI* api, NoxPluginInfo* outInfo);
typedef void (*NoxPluginShutdownFn)(void);

#define NOX_PLUGIN_REGISTER_SYMBOL "NoxPluginRegister"
#define NOX_PLUGIN_SHUTDOWN_SYMBOL "NoxPluginShutdown"

#ifdef __cplusplus
}
#endif
