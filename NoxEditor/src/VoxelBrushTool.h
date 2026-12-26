#pragma once
// The editor's Voxel Brush tool (docs/plans/Voxel_Plan_2026-11.md §2, VX5 part 2): while it is on, a left click in the viewport digs, builds or
// paints the scene's voxel world where the pointer aims (Scene::ApplyEditorVoxelBrush), each click an undo step; the edits are saved
// with the scene. Its settings are shown on the Voxel World card in the Inspector and toggled with the Viewport.VoxelBrush command (V).
// Editor state only (not saved).

#include <cstdint>
#include <string>

namespace Nox
{
    struct VoxelBrushTool
    {
        bool Enabled = false;
        int Operation = 0;           // 0 dig, 1 build, 2 paint
        int Shape = 0;               // 0 sphere, 1 box, 2 cylinder
        float SizeMeters = 0.4f;     // radius / half size
        float NoiseMeters = 0.1f;    // rough edges
        std::string Material = "Stone";
        uint32_t Seed = 1;           // the next click's noise pattern (counts up)

        static VoxelBrushTool& Get()
        {
            static VoxelBrushTool tool;
            return tool;
        }
    };
}
