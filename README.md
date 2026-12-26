# Noxiouse

[![CI](https://github.com/VanKalanchoe/Noxiouse/actions/workflows/ci.yml/badge.svg)](https://github.com/VanKalanchoe/Noxiouse/actions/workflows/ci.yml)

A game engine and editor written from scratch in C++20, with C# for games. Vulkan 1.4 and Direct3D 12 on Windows, Metal on macOS.

| Folder | What it is |
|---|---|
| `NoxCore` | The engine: renderer (raster and ray traced), scenes, 2D and 3D physics, animation, audio, voxel worlds, assets, networking |
| `NoxEditor` | The editor |
| `NoxRuntime` | Plays a project without the editor; File > Package Game builds games with it |
| `NoxScriptCore` | The C# interface for game scripts (.NET 10) |
| `NoxMcp` | Lets AI tools read and use the running editor or game; off until switched on |
| `Tests` | Tests without a window or a graphics card |
| `NoxCore/vendors` | Libraries. Our own: NoxRHI (graphics), NoxUI (interface), NoxAudio, NoxNet, NoxTasks, NoxMCP |

## Documentation

- **Using the engine:** open `docs-site/manual.html` in a browser.
- **How the code works:** `docs-site/index.html` (technical pages, a list of every file) and [docs/Architecture.md](docs/Architecture.md).
- **What changed:** [CHANGELOG.md](CHANGELOG.md). **What is open:** [docs/Backlog.md](docs/Backlog.md).
- **All documents and plans:** [docs/README.md](docs/README.md).

## Building on Windows

1. Install [Visual Studio 2026](https://visualstudio.microsoft.com/) with *Desktop development with C++* and the *C++ Clang tools for Windows*, the
   [Vulkan SDK](https://vulkan.lunarg.com/) 1.4.363.1 or newer and the [.NET 10 SDK](https://dotnet.microsoft.com/download).
2. Get the code with its libraries:

   ```
   git clone --recursive https://github.com/VanKalanchoe/Noxiouse.git
   ```

3. Run `scripts/install_windows_dependencies.bat`. It builds the packages with vcpkg and downloads the SDKs (Slang, Streamline, NRD, RTXDI, Steam
   Audio, Agility SDK) into `NoxCore/vendors`. The first time takes long, hours on a slow computer.
4. Run `scripts/setup_windows_build.bat`. It writes the Visual Studio solution into `build/`.
5. Build **NoxEditor** in the *Release* configuration, and **NoxRuntime** for playing and packaging games.

On macOS: `scripts/install_macos_dependencies.sh`, then `scripts/setup_macos_build.sh`.

| CMake option | Default | Effect |
|---|---|---|
| `NOX_BUILD_RUNTIME` | `ON` | Build NoxRuntime |
| `NOX_BUILD_TESTS` | `OFF` | Build the tests (`scripts/setup_windows_build_test.bat` switches it on) |
| `NOX_WITH_MCP` | `ON` | Build the MCP server |
| `NOX_DIST` | `OFF` | Shipping runtime: no console, no profiler, the log in the user's folder. Use it with *Release* |
| `NOX_PROFILE_STATS` | `ON` | The statistics overlay (F3) |
| `NOX_ENABLE_TRACY` | `OFF` | Tracy profiler client |

## Running

Start NoxEditor from Visual Studio; the Project Manager opens: **New Project > Basic**. `NoxRuntime <project.nproj>` plays a project's start scene.
Switches start with `--`: `--vk` (the default on Windows) or `--dx12` choose the graphics API, `--windowed` keeps the game in a window,
`NoxEditor --import <project.nproj>` cooks changed assets without a window.

## Tests

`ctest --test-dir build -C Release` runs everything. The C++ tests use [Catch2](https://github.com/catchorg/Catch2); one topic:
`NoxToolsTest [voxel]`, one test: `NoxToolsTest "Audio"`, the list: `NoxToolsTest --list-tests`. GitHub runs them after every push to `main`.

## Third-Party Notices

Portions of this software are copyright © 2026 The FreeType Project (https://www.freetype.org). All rights reserved.  
This software contains source code provided by NVIDIA Corporation.

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the complete list of third-party libraries, SDK licenses (including NVIDIA RTX SDKs, Steam Audio / Intel IPP, and optional LGPL FFmpeg), and distribution requirements.
