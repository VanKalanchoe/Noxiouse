# The engine's command-line tests (-DNOX_BUILD_TESTS=ON): no window, no GPU, written with Catch2; exit code 0 when every check passed.
# All of them: ctest --test-dir build -C Release. One topic: NoxToolsTest [voxel]. The list: NoxToolsTest --list-tests, --list-tags.
find_package(Catch2 3 CONFIG REQUIRED)

# NoxNetTest: servers and clients over the loopback and GameNetworkingSockets transports (docs/plans/Networking_Plan_2026-11.md, NET1).
add_executable(NoxNetTest NetTest.cpp)
target_link_libraries(NoxNetTest PRIVATE NoxCore Catch2::Catch2)
target_precompile_headers(NoxNetTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxCore/src/NoxPCH.h")
# Next to NoxEditor.exe, where the DLLs it loads already are (GameNetworkingSockets and its dependencies, copied by vcpkg).
set_target_properties(NoxNetTest PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:NoxEditor>")
add_dependencies(NoxNetTest NoxEditor)

# NoxToolsTest: the engine console's registry (docs/plans/MCP_Plan_2026-11.md §4) and the MCP protocol layer, without the editor.
add_executable(NoxToolsTest ToolsTest.cpp)
target_link_libraries(NoxToolsTest PRIVATE NoxCore Catch2::Catch2)
target_precompile_headers(NoxToolsTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxCore/src/NoxPCH.h")
set_target_properties(NoxToolsTest PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:NoxEditor>")
add_dependencies(NoxToolsTest NoxEditor)
# The Project Manager's file side (ProjectLibrary: New Project, templates, the scripts project's engine reference) -- files only.
target_sources(NoxToolsTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxEditor/src/ProjectManager/ProjectLibrary.cpp")
# The 2D tools (Editor2DTests.inl): tile painting, ready-made entities, new assets.
target_sources(NoxToolsTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxEditor/src/Editor2D.cpp" "${CMAKE_SOURCE_DIR}/NoxEditor/src/EditorSelection.cpp"
                                    "${CMAKE_SOURCE_DIR}/NoxEditor/src/Entities2D.cpp" "${CMAKE_SOURCE_DIR}/NoxEditor/src/Assets2D.cpp")
# The packaged executable's Windows resources (icon, version info): built as plain data, compared with the resource compiler's bytes.
target_sources(NoxToolsTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxEditor/src/Packaging/ExecutableResources.cpp")
# A packaged game's sounds (Ogg Vorbis) and what the licences ask before a release.
target_sources(NoxToolsTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxEditor/src/Packaging/AudioCook.cpp" "${CMAKE_SOURCE_DIR}/NoxEditor/src/Packaging/ReleaseDuties.cpp")
find_package(Vorbis CONFIG QUIET)
if(TARGET Vorbis::vorbisenc)
    target_link_libraries(NoxToolsTest PRIVATE Vorbis::vorbisenc)
    target_compile_definitions(NoxToolsTest PRIVATE NOX_HAS_VORBIS=1)
endif()
# Which editor sections are open, saved per project (EditorUIState): files only.
target_sources(NoxToolsTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxEditor/src/EditorUIState.cpp")
target_include_directories(NoxToolsTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxEditor/src" "${CMAKE_SOURCE_DIR}/Tests")
# The repository, for tests that compare generated files with checked-in ones (the Basic template's FlyCamera.cs with Tests/Data's).
target_compile_definitions(NoxToolsTest PRIVATE NOX_TESTS_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# (with the editor's MCP protocol layer when it is built: NOX_WITH_MCP)
if(APPLE)
    set_target_properties(NoxNetTest NoxToolsTest PROPERTIES
        BUILD_RPATH "@loader_path;${CMAKE_SOURCE_DIR}/NoxCore/vendors/slang/lib;${CMAKE_SOURCE_DIR}/NoxCore/vendors/steamaudio/lib/osx"
        INSTALL_RPATH "@loader_path"
    )
endif()
if(NOX_WITH_MCP)
    # (the shared server: the NoxMcp library; the editor's plain-data parts compiled in)
    target_link_libraries(NoxToolsTest PRIVATE NoxEngineMcp)
    target_sources(NoxToolsTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxEditor/src/Mcp/McpMaterial.cpp" "${CMAKE_SOURCE_DIR}/NoxEditor/src/ScriptDiagnostics.cpp"
                                        "${CMAKE_SOURCE_DIR}/NoxEditor/src/Mcp/McpGraph.cpp")
    target_include_directories(NoxToolsTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxEditor/src/Mcp" "${CMAKE_SOURCE_DIR}/NoxEditor/src" "${CMAKE_SOURCE_DIR}/Tests"
                               "${CMAKE_SOURCE_DIR}/NoxCore/vendors/cpp-httplib")
    target_compile_definitions(NoxToolsTest PRIVATE NOX_TOOLS_TEST_MCP=1 NOX_TOOLS_TEST_MCP_SERVER=1)
endif()

# What ctest runs. Each part has a folder of its own: the programs write their log into the working folder.
function(nox_add_test name target)
    set(folder "${CMAKE_CURRENT_BINARY_DIR}/run/${name}")
    file(MAKE_DIRECTORY "${folder}")
    add_test(NAME ${name} COMMAND ${target} ${ARGN} WORKING_DIRECTORY "${folder}")
    set_tests_properties(${name} PROPERTIES TIMEOUT 900)
endfunction()
nox_add_test(Voxels NoxToolsTest "[voxel]")
nox_add_test(Editor NoxToolsTest "[editor],[mcp]")
nox_add_test(Engine NoxToolsTest "~[voxel]~[editor]~[mcp]")
nox_add_test(Network NoxNetTest)
# The scripting interface's plain .NET parts.
if(NOX_DOTNET_EXECUTABLE)
    nox_add_test(Scripts "${NOX_DOTNET_EXECUTABLE}" run --project "${CMAKE_CURRENT_SOURCE_DIR}/ScriptCoreTests" -c Release)
endif()
