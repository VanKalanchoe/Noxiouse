set(PROJECT_NAME "NoxEditor")

add_executable(${PROJECT_NAME})

file(GLOB_RECURSE NOXEDITOR_FILES
    CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)

if(NOX_WITH_MCP)
    target_compile_definitions(${PROJECT_NAME} PRIVATE NOX_WITH_MCP=1)
    target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/Mcp")
    target_link_libraries(${PROJECT_NAME} PRIVATE NoxEngineMcp)
else()
    list(FILTER NOXEDITOR_FILES EXCLUDE REGEX ".*/src/Mcp/.*")
    target_compile_definitions(${PROJECT_NAME} PRIVATE NOX_WITH_MCP=0)
endif()

target_sources(${PROJECT_NAME} PRIVATE
    ${NOXEDITOR_FILES}
)
# Windows: the engine version in the executable's Details tab (Explorer > Properties > Details).
include("${CMAKE_SOURCE_DIR}/cmake/NoxVersionInfo.cmake")
nox_add_version_info(${PROJECT_NAME} "Nox Editor")
target_link_libraries(${PROJECT_NAME} PRIVATE NoxCore NoxUI::EditorTools)
target_precompile_headers(${PROJECT_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/NoxCore/src/NoxPCH.h")
# Package Game turns .wav and .flac into Ogg Vorbis (Packaging/AudioCook.cpp). Games play it with NoxAudio's own decoder and get no library of it.
find_package(Vorbis CONFIG QUIET)
if(TARGET Vorbis::vorbisenc)
    target_link_libraries(${PROJECT_NAME} PRIVATE Vorbis::vorbisenc)
    target_compile_definitions(${PROJECT_NAME} PRIVATE NOX_HAS_VORBIS=1)
else()
    message(WARNING "libvorbis is not installed (vcpkg install libvorbis): Package Game leaves sounds as large as they are.")
endif()

target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}")

# (PATHS: the folders below only when the PATH has none; a dotnet in the user folder may be an older one)
find_program(NOX_DOTNET_EXECUTABLE dotnet
    PATHS
        /usr/local/share/dotnet
        /opt/homebrew/bin
        "$ENV{HOME}/.dotnet"
)
if(NOT NOX_DOTNET_EXECUTABLE)
    set(NOX_DOTNET_EXECUTABLE dotnet)
endif()

set(NOX_SCRIPT_CORE_OUTPUT "${CMAKE_BINARY_DIR}/managed/Nox.ScriptCore")
# Facerun, the engine developer's test project: not part of the repository, its scripts are built when the folder is there.
set(NOX_FACERUN_SCRIPT_OUTPUT "${CMAKE_BINARY_DIR}/managed/Facerun")
set(NOX_FACERUN_COMMANDS)
if(EXISTS "${CMAKE_SOURCE_DIR}/Facerun/Scripts/Facerun.csproj")
    set(NOX_FACERUN_COMMANDS
        COMMAND ${CMAKE_COMMAND} -E env --unset=TARGETNAME --unset=TARGET_NAME --unset=PRODUCT_NAME
            "${NOX_DOTNET_EXECUTABLE}" build "${CMAKE_SOURCE_DIR}/Facerun/Scripts/Facerun.csproj"
            --configuration $<CONFIG>
            --output "${NOX_FACERUN_SCRIPT_OUTPUT}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${NOX_FACERUN_SCRIPT_OUTPUT}"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/Scripts/Facerun")
endif()
add_custom_target(NoxManagedScripts ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
    COMMAND ${CMAKE_COMMAND} -E env --unset=TARGETNAME --unset=TARGET_NAME --unset=PRODUCT_NAME
        "${NOX_DOTNET_EXECUTABLE}" build "${CMAKE_SOURCE_DIR}/NoxScriptCore/Nox.ScriptCore.csproj"
        --configuration $<CONFIG>
        --output "${NOX_SCRIPT_CORE_OUTPUT}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${NOX_CORAL_RUNTIME_DIR}/Coral.Managed.dll"
        "${NOX_CORAL_RUNTIME_DIR}/Coral.Managed.deps.json"
        "${NOX_CORAL_RUNTIME_DIR}/Coral.Managed.runtimeconfig.json"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
        "${NOX_SCRIPT_CORE_OUTPUT}"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/Scripts/Core"
    ${NOX_FACERUN_COMMANDS}
    DEPENDS Coral.Managed
    COMMENT "Building the Nox managed scripting API (and Facerun's scripts when the test project is there)"
    VERBATIM
)
add_dependencies(${PROJECT_NAME} NoxManagedScripts)

# The stand-alone editor (`cmake --install <build folder> --config Release --component NoxEditor [--prefix <folder>]`, after a build): everything the build
# put next to NoxEditor (NoxRuntime, the DLLs, Scripts/Core, the Slang modules) and the engine's assets folder, side by side -- the
# folder Godot or an Unreal binary build ships. The program finds its assets next to itself (EngineFolder.h), so it runs from any
# folder, a shortcut or a double-click. Left out: debug files, logs, the tests, and what the editor makes on its own (shader caches,
# generated shaders, the window layout); NOX_INSTALL_SKIP_ASSET_FOLDERS lists asset folders no code reads.
set(NOX_INSTALL_SKIP_ASSET_FOLDERS "modelsold" CACHE STRING "NoxEditor/assets folders cmake --install leaves out (a ; list)")
install(DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>/" DESTINATION . COMPONENT NoxEditor USE_SOURCE_PERMISSIONS
    PATTERN "*.pdb" EXCLUDE
    PATTERN "*.ilk" EXCLUDE
    PATTERN "*.exp" EXCLUDE
    PATTERN "*.lib" EXCLUDE
    PATTERN "*.log" EXCLUDE
    PATTERN "*.dot" EXCLUDE
    PATTERN "imgui.ini" EXCLUDE
    PATTERN "shader_cache*" EXCLUDE
    PATTERN "shaders" EXCLUDE
    PATTERN "NoxToolsTest*" EXCLUDE
    PATTERN "NoxNetTest*" EXCLUDE
    PATTERN "Facerun" EXCLUDE
    # (single-configuration generators -- Ninja, Makefiles -- build into the folder that also holds CMake's own files)
    PATTERN "CMakeFiles" EXCLUDE
    PATTERN "*.cmake" EXCLUDE
    PATTERN "Makefile" EXCLUDE
    PATTERN "*.ninja" EXCLUDE
    PATTERN "CMakeCache.txt" EXCLUDE
    PATTERN "NoxEditorInstall" EXCLUDE)
set(NOX_INSTALL_ASSET_EXCLUDES)
foreach(NOX_SKIPPED_FOLDER ${NOX_INSTALL_SKIP_ASSET_FOLDERS})
    list(APPEND NOX_INSTALL_ASSET_EXCLUDES PATTERN "${NOX_SKIPPED_FOLDER}" EXCLUDE)
endforeach()
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets" DESTINATION . COMPONENT NoxEditor ${NOX_INSTALL_ASSET_EXCLUDES})
# RTXDI's shader headers, which the ReSTIR shaders include: the installed editor (and the games it packages) find them through the
# renderer's search path assets/shaders/ThirdParty/RTXDI/Include (the source tree's NoxCore/vendors/RTXDI is not next to an install).
install(DIRECTORY "${CMAKE_SOURCE_DIR}/NoxCore/vendors/RTXDI/Include" DESTINATION assets/shaders/ThirdParty/RTXDI COMPONENT NoxEditor)

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/assets/Templates"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/Templates/CSharpBehaviour.cs.template"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/Templates/Basic.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/Templates/Blank.png"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/assets/Templates"
)
if(EXISTS "${CMAKE_SOURCE_DIR}/NoxCore/vendors/steamaudio/THIRDPARTY.md")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/NoxCore/vendors/steamaudio/THIRDPARTY.md"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/STEAMAUDIO_THIRDPARTY.md"
    )
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/THIRD_PARTY_NOTICES.md"
    )
endif()
if(NOXUI_HAS_FFMPEG AND EXISTS "${CMAKE_SOURCE_DIR}/NoxCore/vendors/NoxUI/LICENSES/LGPL-2.1.txt")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/NoxCore/vendors/NoxUI/LICENSES/LGPL-2.1.txt"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/LGPL-2.1.txt"
    )
endif()

if(WIN32)
    if(MSVC OR ${CMAKE_GENERATOR} MATCHES "Visual Studio.*")
        set_target_properties(${PROJECT_NAME} PROPERTIES
            VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/NoxEditor"
        )
    endif()

    if(DEFINED NETHOST)
        get_filename_component(NOX_NETHOST_DIR "${NETHOST}" DIRECTORY)
        if(EXISTS "${NOX_NETHOST_DIR}/nethost.dll")
            add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${NOX_NETHOST_DIR}/nethost.dll"
                    "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
            )
        endif()
    endif()

    file(GLOB NOX_SLANG_DLLS "${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang/bin/slang*.dll")
    list(FILTER NOX_SLANG_DLLS EXCLUDE REGEX "slang-llvm\\.dll$")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${NOX_SLANG_DLLS}
            $<TARGET_FILE_DIR:${PROJECT_NAME}>
    )
    file(GLOB NOX_SLANG_STD_MODULES LIST_DIRECTORIES true "${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang/bin/slang-standard-module-*")
    foreach(SLANG_MOD_DIR ${NOX_SLANG_STD_MODULES})
        get_filename_component(SLANG_MOD_NAME "${SLANG_MOD_DIR}" NAME)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${SLANG_MOD_DIR}"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/${SLANG_MOD_NAME}"
        )
    endforeach()
    if(DEFINED CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION)
        set(NOX_WINSDK_X64_BIN "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64")
        if(EXISTS "${NOX_WINSDK_X64_BIN}/dxcompiler.dll" AND EXISTS "${NOX_WINSDK_X64_BIN}/dxil.dll")
            add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${NOX_WINSDK_X64_BIN}/dxcompiler.dll"
                    "${NOX_WINSDK_X64_BIN}/dxil.dll"
                    $<TARGET_FILE_DIR:${PROJECT_NAME}>
            )
        endif()
    endif()

    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${CMAKE_SOURCE_DIR}/NoxCore/vendors/Streamline/bin/x64/$<IF:$<CONFIG:Debug>,development,>"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        COMMAND ${CMAKE_COMMAND} -E rm -rf
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/development"
        # Exclude NVIDIA Nsight Perf SDK binary (governed by separate proprietary SDK license).
        COMMAND ${CMAKE_COMMAND} -E rm -f
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/sl.nvperf.dll"
    )
    # The Streamline binaries NoxRHI never loads (frame generation, Reflex, NIS, DeepDVC, DirectSR; NoxRHI's list): Streamline maps
    # every sl.*.dll next to the editor and NGX validates every nvngx_*.dll there when the device is created (about 0.3 s of the
    # start-up in the user's log), and Package Game would ship them.
    set(NOX_STREAMLINE_UNUSED "")
    foreach(unused ${NOXRHI_STREAMLINE_UNUSED_DLLS})
        list(APPEND NOX_STREAMLINE_UNUSED "$<TARGET_FILE_DIR:${PROJECT_NAME}>/${unused}")
    endforeach()
    if(NOX_STREAMLINE_UNUSED)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD COMMAND ${CMAKE_COMMAND} -E rm -f ${NOX_STREAMLINE_UNUSED})
    endif()
    if(EXISTS "${CMAKE_SOURCE_DIR}/NoxCore/vendors/Streamline/3rd-party-licenses.md")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/NoxCore/vendors/Streamline/3rd-party-licenses.md"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/STREAMLINE_3RD_PARTY_LICENSES.md"
        )
    endif()

    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/NoxCore/vendors/steamaudio/lib/windows-x64/phonon.dll"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
    )
    if(COMMAND noxui_copy_thorvg_dll)
        noxui_copy_thorvg_dll(${PROJECT_NAME})
    endif()
    if(COMMAND noxui_copy_ffmpeg_dlls)
        noxui_copy_ffmpeg_dlls(${PROJECT_NAME})
    endif()

    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${CMAKE_SOURCE_DIR}/NoxCore/vendors/NRD/Lib/$<IF:$<CONFIG:Debug>,Debug,Release>"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
    )
    if(EXISTS "${CMAKE_SOURCE_DIR}/NoxCore/vendors/AgilitySDK/D3D12Core.dll")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/AgilitySDK"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/NoxCore/vendors/AgilitySDK/D3D12Core.dll"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/AgilitySDK"
        )
        if(NOT NOX_DIST AND EXISTS "${CMAKE_SOURCE_DIR}/NoxCore/vendors/AgilitySDK/d3d12SDKLayers.dll")
            add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_SOURCE_DIR}/NoxCore/vendors/AgilitySDK/d3d12SDKLayers.dll"
                    "$<TARGET_FILE_DIR:${PROJECT_NAME}>/AgilitySDK"
            )
        endif()
    endif()
elseif(APPLE)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        BUILD_RPATH "@loader_path;${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang/lib;${CMAKE_SOURCE_DIR}/NoxCore/vendors/steamaudio/lib/osx;/usr/local/lib"
        INSTALL_RPATH "@loader_path"
        XCODE_GENERATE_SCHEME ON
        XCODE_SCHEME_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/NoxEditor"
    )

    if(DEFINED NETHOST)
        get_filename_component(NOX_NETHOST_DIR "${NETHOST}" DIRECTORY)
        if(EXISTS "${NOX_NETHOST_DIR}/libnethost.dylib")
            add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${NOX_NETHOST_DIR}/libnethost.dylib"
                    "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
            )
        endif()
    endif()

    file(GLOB NOX_SLANG_DYLIBS
        "${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang/lib/libslang*.dylib"
        "${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang/lib/libdxcompiler.dylib"
    )
    list(FILTER NOX_SLANG_DYLIBS EXCLUDE REGEX "libslang-llvm\\.dylib$")
    if(NOX_SLANG_DYLIBS)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${NOX_SLANG_DYLIBS}
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        )
    endif()
    if(EXISTS "/usr/local/lib/libmetalirconverter.dylib")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "/usr/local/lib/libmetalirconverter.dylib"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        )
    endif()
    file(GLOB NOX_SLANG_STD_MODULES LIST_DIRECTORIES true
        "${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang/lib/slang-standard-module-*"
        "${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang/bin/slang-standard-module-*"
    )
    foreach(SLANG_MOD_DIR ${NOX_SLANG_STD_MODULES})
        get_filename_component(SLANG_MOD_NAME "${SLANG_MOD_DIR}" NAME)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${SLANG_MOD_DIR}"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/${SLANG_MOD_NAME}"
        )
    endforeach()

    if(EXISTS "${CMAKE_SOURCE_DIR}/NoxCore/vendors/steamaudio/lib/osx/libphonon.dylib")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/NoxCore/vendors/steamaudio/lib/osx/libphonon.dylib"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        )
    endif()
endif()
