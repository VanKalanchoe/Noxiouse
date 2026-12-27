# NoxRuntime: the standalone player (docs/plans/Runtime_And_Packaging_Plan_2026-10.md, R1). Built with -DNOX_BUILD_RUNTIME=ON.
set (PROJECT_NAME "NoxRuntime")

add_executable(${PROJECT_NAME})

file(GLOB_RECURSE NOXRUNTIME_FILES
    CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)

# The MCP server (--mcp; docs/plans/MCP_Plan_2026-11.md, MCP5): AI tools read and drive the running game. Never in a shipping build
# (NOX_DIST): a packaged game has no MCP server at all.
if(NOX_WITH_MCP AND NOT NOX_DIST)
    target_compile_definitions(${PROJECT_NAME} PRIVATE NOX_RUNTIME_MCP=1)
    target_link_libraries(${PROJECT_NAME} PRIVATE NoxEngineMcp)
else()
    list(FILTER NOXRUNTIME_FILES EXCLUDE REGEX ".*/src/McpRuntime\\..*")
    target_compile_definitions(${PROJECT_NAME} PRIVATE NOX_RUNTIME_MCP=0)
endif()

target_sources(${PROJECT_NAME} PRIVATE ${NOXRUNTIME_FILES})
# Windows: the engine version in the executable's Details tab (a packaged game's copy gets the game's own at packaging).
include("${CMAKE_SOURCE_DIR}/cmake/NoxVersionInfo.cmake")
nox_add_version_info(${PROJECT_NAME} "Nox Runtime")
target_link_libraries(${PROJECT_NAME} PRIVATE NoxCore)
# NoxCore's precompiled header (NoxCore/src/NoxPCH.h), built for this target's own compile flags.
target_precompile_headers(${PROJECT_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/NoxCore/src/NoxPCH.h")
target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

# Next to NoxEditor.exe: its build puts the managed scripts (Scripts/Core), Coral, slang,
# Streamline, NRD and AgilitySDK binaries there, and the runtime loads the same ones.
if(TARGET NoxEditor)
    set_target_properties(${PROJECT_NAME} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:NoxEditor>")
    add_dependencies(${PROJECT_NAME} NoxEditor)

    # The program a released game is (NOX_DIST: no console, no stats or profiler, no MCP), built from a build folder of its own and put next
    # to the editor as NoxRuntimeShipping. Always Release, whatever this build's configuration is. Not part of ALL: it compiles the engine
    # a second time.
    set(NOX_SHIPPING_GENERATOR -G "${CMAKE_GENERATOR}")
    if(CMAKE_GENERATOR_PLATFORM)
        list(APPEND NOX_SHIPPING_GENERATOR -A "${CMAKE_GENERATOR_PLATFORM}")
    endif()
    if(CMAKE_GENERATOR_TOOLSET)
        list(APPEND NOX_SHIPPING_GENERATOR -T "${CMAKE_GENERATOR_TOOLSET}")
    endif()
    if(CMAKE_TOOLCHAIN_FILE)
        list(APPEND NOX_SHIPPING_GENERATOR "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
    endif()
    if(NOT CMAKE_CONFIGURATION_TYPES)
        list(APPEND NOX_SHIPPING_GENERATOR -DCMAKE_BUILD_TYPE=Release "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}")
    endif()
    add_custom_target(NoxRuntimeShipping
        COMMAND ${CMAKE_COMMAND} -S "${CMAKE_SOURCE_DIR}" -B "${CMAKE_BINARY_DIR}/shipping" ${NOX_SHIPPING_GENERATOR}
            -DNOX_DIST=ON -DNOX_BUILD_TESTS=OFF -DNOX_WITH_ML=${NOX_WITH_ML}
            "-DNOX_SHIPPING_OUTPUT=$<TARGET_FILE_DIR:NoxEditor>/NoxRuntimeShipping${CMAKE_EXECUTABLE_SUFFIX}"
        COMMAND ${CMAKE_COMMAND} --build "${CMAKE_BINARY_DIR}/shipping" --config Release --target NoxRuntime
        # (its date says when it was last brought up to date, also when nothing had to be compiled: Package Game compares it with NoxRuntime's)
        COMMAND ${CMAKE_COMMAND} -E touch "$<TARGET_FILE_DIR:NoxEditor>/NoxRuntimeShipping${CMAKE_EXECUTABLE_SUFFIX}"
        COMMENT "Building NoxRuntimeShipping, the program of a released game"
        USES_TERMINAL VERBATIM)

    if(WIN32)
        # What starts a packaged game: next to it stands only the folder with everything else (Launcher/Launcher.cpp).
        add_executable(NoxGameLauncher WIN32 Launcher/Launcher.cpp)
        nox_add_version_info(NoxGameLauncher "Nox Game Launcher")
        target_compile_definitions(NoxGameLauncher PRIVATE UNICODE _UNICODE)
        set_target_properties(NoxGameLauncher PROPERTIES
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" # (no DLL beside it)
            RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:NoxEditor>")
        add_dependencies(${PROJECT_NAME} NoxGameLauncher)

        # Visual C++'s runtime libraries, for the packager: a game with them beside its program needs no installer on the player's computer
        # (Microsoft's "local deployment").
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
        include(InstallRequiredSystemLibraries)
        if(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
            add_custom_command(TARGET NoxGameLauncher POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:NoxEditor>/VCRuntime"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} "$<TARGET_FILE_DIR:NoxEditor>/VCRuntime"
                VERBATIM)
        else()
            message(WARNING "Visual C++'s runtime libraries were not found: packaged games need them installed on the player's computer")
        endif()
    endif()
elseif(NOX_SHIPPING_OUTPUT)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${PROJECT_NAME}>" "${NOX_SHIPPING_OUTPUT}")
endif()

# Shipping: a windowed application (no console next to the game); SDL_main.h supplies WinMain.
if(NOX_DIST AND WIN32)
    set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE ON)
endif()

if(WIN32)
    # Delay-load editor-only (OpenVDB volume cooker) and optional runtime (GameNetworkingSockets) DLLs so packaged games
    # can safely omit them without failing Windows loader startup, and strip unreferenced editor/cooker code in Release.
    target_link_libraries(${PROJECT_NAME} PRIVATE delayimp)
    target_link_options(${PROJECT_NAME} PRIVATE
        "/DELAYLOAD:openvdb.dll"
        "/DELAYLOAD:GameNetworkingSockets.dll"
        "/DELAYLOAD:phonon.dll"
        "$<$<NOT:$<CONFIG:Debug>>:/OPT:REF>"
        "$<$<NOT:$<CONFIG:Debug>>:/OPT:ICF>"
    )
endif()

set(NOX_DEBUG_PROJECT "")
if(EXISTS "${CMAKE_SOURCE_DIR}/Facerun/Facerun.nproj")
    set(NOX_DEBUG_PROJECT "${CMAKE_SOURCE_DIR}/Facerun/Facerun.nproj")
endif()

if(WIN32 AND (MSVC OR ${CMAKE_GENERATOR} MATCHES "Visual Studio.*"))
    # Engine assets (shaders, fonts) are found relative to NoxEditor/ like for the editor; the debugger plays the test project when it is there.
    set_target_properties(${PROJECT_NAME} PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/NoxEditor"
        VS_DEBUGGER_COMMAND_ARGUMENTS "${NOX_DEBUG_PROJECT}"
    )
elseif(APPLE)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        BUILD_RPATH "@loader_path;${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang/lib;${CMAKE_SOURCE_DIR}/NoxCore/vendors/steamaudio/lib/osx;/usr/local/lib"
        INSTALL_RPATH "@loader_path"
        XCODE_GENERATE_SCHEME ON
        XCODE_SCHEME_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/NoxEditor"
        XCODE_SCHEME_ARGUMENTS "${NOX_DEBUG_PROJECT}"
    )
endif()
