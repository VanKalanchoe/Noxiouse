cmake_minimum_required(VERSION 3.31)

project(Noxiouse VERSION 1.0 LANGUAGES C CXX)

# `cmake --install <build folder> --config Release --component NoxEditor` puts a stand-alone editor (NoxEditor, NoxRuntime, the .NET script core and the
# engine's assets in one folder, which runs from anywhere: NoxEditor/CMakeLists.txt) into <build folder>/NoxEditorInstall unless
# --prefix names another folder (the component keeps out the headers and libraries the vendored libraries install). Not Program Files: the shader cache and the log are written next to the program.
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/NoxEditorInstall" CACHE PATH "Where cmake --install puts the stand-alone editor" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Compile the source files in parallel. With the Visual Studio generator and the ClangCL toolset MSBuild compiles a project's
# files one after another unless its multi-tool task is on (clang-cl has no /MP); with MSVC's own compiler /MP does it. Every
# target created below gets these (CMAKE_VS_GLOBALS sets their VS_GLOBAL_* properties).
if(CMAKE_GENERATOR MATCHES "Visual Studio")
    set(CMAKE_VS_GLOBALS "UseMultiToolTask=true" "EnforceProcessCountAcrossBuilds=true")
endif()
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/MP>)
endif()

include(NoxCore/CMake/Dependencies.cmake)

set(MSDF_ATLAS_DYNAMIC_RUNTIME ON CACHE BOOL "Use dynamic runtime for msdf-atlas-gen" FORCE)
set(MSDFGEN_DYNAMIC_RUNTIME ON CACHE BOOL "Use dynamic runtime for msdfgen" FORCE)
add_subdirectory(NoxCore/vendors/msdf-atlas-gen EXCLUDE_FROM_ALL)

# Jolt Physics
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
set(CROSS_PLATFORM_DETERMINISTIC ON CACHE BOOL "" FORCE)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64|i.86")
    set(USE_AVX2 ON CACHE BOOL "" FORCE)
else()
    set(USE_AVX2 OFF CACHE BOOL "" FORCE)
endif()
# Large world coordinates (docs/plans/Engine_Architecture_Plan_2026.md §5.14a): body positions in double precision (JPH_DOUBLE_PRECISION,
# public on the Jolt target, so the engine's Jolt code sees the same RVec3 = DVec3).
set(DOUBLE_PRECISION ON CACHE BOOL "" FORCE)
add_subdirectory(NoxCore/vendors/JoltPhysics/Build NoxCore/vendors/JoltPhysics/Build EXCLUDE_FROM_ALL)

# Voxels (docs/plans/Voxel_Plan_2026-11.md §3), all from submodules, nothing downloaded at configure time:
# FastNoise2 generates the world -- strict floating point: every SIMD level (SSE2 .. AVX-512, NEON) gives bit-identical noise, so
# every machine generates the same chunks (§3a) -- with its FastSIMD from NoxCore/vendors/FastSIMD (CPM's local-source override);
# zstd compresses chunks; unordered_dense (header-only) is the chunk index.
set(FASTNOISE2_STRICT_FP ON CACHE BOOL "" FORCE)
set(FASTNOISE2_TOOLS OFF CACHE BOOL "" FORCE)
set(FASTNOISE2_TESTS OFF CACHE BOOL "" FORCE)
set(FASTNOISE2_UTILITY OFF CACHE BOOL "" FORCE)
set(CPM_FastSIMD_SOURCE "${CMAKE_SOURCE_DIR}/NoxCore/vendors/FastSIMD" CACHE PATH "" FORCE)
add_subdirectory(NoxCore/vendors/FastNoise2 NoxCore/vendors/FastNoise2 EXCLUDE_FROM_ALL)
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZSTD_LEGACY_SUPPORT OFF CACHE BOOL "" FORCE)
add_subdirectory(NoxCore/vendors/zstd/build/cmake NoxCore/vendors/zstd EXCLUDE_FROM_ALL)
add_subdirectory(NoxCore/vendors/unordered_dense NoxCore/vendors/unordered_dense EXCLUDE_FROM_ALL)

# The shipping build of a game (docs/plans/Runtime_And_Packaging_Plan_2026-10.md R7): build the Release configuration with it on.
# NoxRuntime then has no console window, no stats overlay / profiler, and logs into the user's folder (SDL_GetPrefPath)
# instead of the working directory; asserts are already off outside Debug. It builds NoxRuntime alone, without the editor -- as Unreal's
# UnrealGame-Win64-Shipping and Godot's export templates are programs of their own beside the editor. The target NoxRuntimeShipping of an
# ordinary build configures and builds it in <build>/shipping and puts it next to the editor, where Package Game takes it.
option(NOX_DIST "Shipping build of the runtime: no console, no profiler, log in the user's folder" OFF)
if(NOX_DIST)
    set(NOX_PROFILE_STATS OFF CACHE BOOL "" FORCE)
    set(NOX_ENABLE_TRACY OFF CACHE BOOL "" FORCE)
    set(NOX_BUILD_RUNTIME ON CACHE BOOL "" FORCE)
endif()

# The MCP server (docs/plans/MCP_Plan_2026-11.md): AI tools read and use the running editor -- and the games it starts (NoxRuntime --mcp,
# not in NOX_DIST builds) -- over the Model Context Protocol. The shared part is the NoxMcp library, the editor's own tools are
# NoxEditor/src/Mcp; OFF leaves both out of the build (and the few NOX_WITH_MCP lines in the editor and the runtime).
option(NOX_WITH_MCP "Build the MCP server (editor: Tools > MCP Server, off at run time until enabled; NoxRuntime: --mcp)" ON)

# Standalone NoxTasks library (NoxCore/vendors/NoxTasks), reusing NoxCore/vendors/taskflow.
set(NOXTASKS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(NOXTASKS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TASKFLOW_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/taskflow" CACHE PATH "" FORCE)
add_subdirectory(NoxCore/vendors/NoxTasks)

# Standalone NoxNet library (NoxCore/vendors/NoxNet).
set(NOXNET_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(NoxCore/vendors/NoxNet)

# Standalone NoxAudio library (NoxCore/vendors/NoxAudio), reusing NoxCore/vendors/{miniaudio,steamaudio}.
set(NOXAUDIO_BUILD_TESTS "${NOX_BUILD_TESTS}" CACHE BOOL "" FORCE) # NoxAudioTest comes with the engine's own tests
set(NOXAUDIO_MINIAUDIO_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/miniaudio" CACHE PATH "" FORCE)
set(NOXAUDIO_STEAMAUDIO_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/steamaudio" CACHE PATH "" FORCE)
add_subdirectory(NoxCore/vendors/NoxAudio)

# Standalone NoxRHI library (NoxCore/vendors/NoxRHI), reusing centralized NoxCore/vendors/* SDKs.
set(NRI_STATIC_LIBRARY ON CACHE BOOL "" FORCE)
set(NRI_BUILD_HPP ON CACHE BOOL "" FORCE)
set(NRI_BUILD_RENDERGRAPH ON CACHE BOOL "" FORCE)
set(NRI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_NONE ON CACHE BOOL "" FORCE)
set(NRI_ENABLE_SLANG ON CACHE BOOL "" FORCE)
set(NOXRHI_SLANG_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang" CACHE PATH "" FORCE)
if(APPLE)
    set(NRI_ENABLE_METAL ON CACHE BOOL "" FORCE)
    set(NRI_ENABLE_VULKAN OFF CACHE BOOL "" FORCE)
    set(NRI_ENABLE_D3D12 OFF CACHE BOOL "" FORCE)
    set(NRI_ENABLE_STREAMLINE OFF CACHE BOOL "" FORCE)
    set(NRI_ENABLE_NRD OFF CACHE BOOL "" FORCE)
    set(NOXRHI_METAL_CPP_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/metal-cpp" CACHE PATH "" FORCE)
else()
    set(NRI_ENABLE_METAL OFF CACHE BOOL "" FORCE)
    set(NRI_ENABLE_VULKAN ON CACHE BOOL "" FORCE)
    set(NRI_ENABLE_D3D12 ON CACHE BOOL "" FORCE)
    set(NRI_ENABLE_STREAMLINE ON CACHE BOOL "" FORCE)
    set(NRI_ENABLE_NRD ON CACHE BOOL "" FORCE)
    set(NOXRHI_VMA_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/VulkanMemoryAllocator-Hpp" CACHE PATH "" FORCE)
    set(NOXRHI_STREAMLINE_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/Streamline" CACHE PATH "" FORCE)
    set(NOXRHI_NRD_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/NRD" CACHE PATH "" FORCE)
endif()
add_subdirectory(NoxCore/vendors/NoxRHI)

# Standalone NoxUI library (NoxCore/vendors/NoxUI), reusing root msdf-atlas-gen and NoxRHI.
set(NOXUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(NOXUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NOXUI_BUILD_EDITOR ON CACHE BOOL "" FORCE)
set(NOXUI_BUILD_EDITOR_APP OFF CACHE BOOL "" FORCE)
set(NOXUI_BUILD_SDL3_BACKEND ON CACHE BOOL "" FORCE)
set(NOXUI_BUILD_NOXRHI_BACKEND ON CACHE BOOL "" FORCE)
set(NOXUI_BUILD_FFMPEG_VIDEO_BACKEND ON CACHE BOOL "" FORCE)
set(NOXRHI_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/NoxRHI" CACHE PATH "" FORCE)
add_subdirectory(NoxCore/vendors/NoxUI)

add_subdirectory(NoxCore)
if(NOX_WITH_MCP AND NOT NOX_DIST)
    find_package(yaml-cpp REQUIRED)
    set(NOXMCP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(NOXMCP_HTTPLIB_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/cpp-httplib" CACHE PATH "" FORCE)
    if(DEFINED VCPKG_TARGET_TRIPLET AND EXISTS "${CMAKE_SOURCE_DIR}/NoxCore/vendors/vcpkg/installed/${VCPKG_TARGET_TRIPLET}/include/nlohmann/json.hpp")
        set(NOXMCP_JSON_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/vcpkg/installed/${VCPKG_TARGET_TRIPLET}/include/nlohmann" CACHE PATH "" FORCE)
    elseif(EXISTS "${CMAKE_SOURCE_DIR}/NoxCore/vendors/vcpkg/installed/x64-windows/include/nlohmann/json.hpp")
        set(NOXMCP_JSON_DIR "${CMAKE_SOURCE_DIR}/NoxCore/vendors/vcpkg/installed/x64-windows/include/nlohmann" CACHE PATH "" FORCE)
    else()
        find_package(nlohmann_json CONFIG QUIET)
        if(TARGET nlohmann_json::nlohmann_json)
            get_target_property(_noxmcp_json_inc nlohmann_json::nlohmann_json INTERFACE_INCLUDE_DIRECTORIES)
            set(NOXMCP_JSON_DIR "${_noxmcp_json_inc}/nlohmann" CACHE PATH "" FORCE)
        endif()
    endif()
    add_subdirectory(NoxCore/vendors/NoxMCP)
    target_compile_definitions(NoxMcp PUBLIC NOXMCP_HAS_YAML_CPP=1)
    target_link_libraries(NoxMcp PUBLIC yaml-cpp::yaml-cpp)
    add_subdirectory(NoxMcp)
endif()
if(NOT NOX_DIST)
    add_subdirectory(NoxEditor)
endif()

# The standalone player (docs/plans/Runtime_And_Packaging_Plan_2026-10.md, R1). Off by default until it has been built and tried.
option(NOX_BUILD_RUNTIME "Build NoxRuntime, the standalone player (no editor)" ON)
if(NOX_BUILD_RUNTIME)
    add_subdirectory(NoxRuntime)
endif()

# Engine tests that run without a window or GPU (Tests/): NoxNetTest (servers and clients over loopback and UDP, NET1).
option(NOX_BUILD_TESTS "Build the engine's command-line tests (NoxNetTest, NoxToolsTest)" OFF)
if(NOX_BUILD_TESTS)
    enable_testing()
    add_subdirectory(Tests)
endif()

