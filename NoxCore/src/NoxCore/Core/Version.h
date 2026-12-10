#pragma once

// The engine's version (Unreal's FEngineVersion / Godot's VERSION_FULL_CONFIG): written into every project the editor saves (the .nproj's
// EngineVersion, "last saved with"), shown by the Project Manager, and the packaged game's file version.
namespace Nox
{
    inline constexpr int kEngineVersionMajor = 0;
    inline constexpr int kEngineVersionMinor = 1;
    inline constexpr int kEngineVersionPatch = 0;
    inline constexpr const char* kEngineVersion = "0.1.0";

    // The .nproj's layout (Unreal's FileVersionUE / Godot's config_version): raised when a change needs an upgrade step. A project with a
    // higher number was saved by a newer engine and is not opened (its settings could be lost on the next save); a lower one is read
    // and saved in the current layout. 0: a project from before the number existed.
    inline constexpr int kProjectFormatVersion = 1;
}
