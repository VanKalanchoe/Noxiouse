#pragma once
#include "NoxCore/Core/Application.h"

namespace Nox
{
    // NoxEditor --import <project.nproj>: cooks every changed model and texture of the project and ends, without a window or the graphics card
    // (Godot's --import). --import-new: also models in the asset folder that were never imported, with the import dialog's own settings.
    // 0 when everything was imported, 1 when something failed or the project could not be used.
    int RunImportCommand(const ApplicationCommandLineArgs& args);
}
