# The engine's command-line tests (-DNOX_BUILD_TESTS=ON): no window, no GPU; exit code 0 when every check passed.

# NoxNetTest: servers and clients over the loopback and GameNetworkingSockets transports (docs/Networking_Plan_2026-11.md, NET1).
add_executable(NoxNetTest NetTest.cpp)
target_link_libraries(NoxNetTest PRIVATE NoxCore)
target_precompile_headers(NoxNetTest PRIVATE "${CMAKE_SOURCE_DIR}/NoxCore/src/NoxPCH.h")
# Next to NoxEditor.exe, where the DLLs it loads already are (GameNetworkingSockets and its dependencies, copied by vcpkg).
set_target_properties(NoxNetTest PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:NoxEditor>")
add_dependencies(NoxNetTest NoxEditor)

# NoxToolsTest: the engine console's registry (docs/MCP_Plan_2026-11.md §4) and the MCP protocol layer, without the editor.
add_executable(NoxToolsTest ToolsTest.cpp)
target_link_libraries(NoxToolsTest PRIVATE NoxCore)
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
