#pragma once
#include "NoxCore/Core/Application.h"

namespace Nox
{
    // NoxEditor --package <project.nproj> --output=<folder>: builds the scripts, imports what changed, compiles the shaders and writes the
    // packaged game, without a window or a graphics card (Unreal's BuildCookRun, Godot's --headless --export-release).
    // --server: the dedicated server; --development: the program with console and statistics; --all-scenes: every scene, not only what the
    // start scene uses; --loose: files instead of packs. What the game offers (DLSS, multiplayer, ...) is in the project.
    // 0 when the package was written, 1 when not.
    int RunPackageCommand(const ApplicationCommandLineArgs& args);
}
