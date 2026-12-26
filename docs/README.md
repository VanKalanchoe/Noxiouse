# Documents: what is where

| I want to know | File |
|---|---|
| what still has to be done | [Backlog.md](Backlog.md) |
| what was finished, and when | [CHANGELOG.md](../CHANGELOG.md) |
| how the engine works | [Architecture.md](Architecture.md) |
| how to use the engine | the user manual: open `docs-site/manual.html` in a browser |
| what a class or file does | the technical pages: open `docs-site/index.html` in a browser |
| how C# scripting is built | [Scripting.md](Scripting.md) |
| how an editor panel must look | [Editor_Style_Guide.md](Editor_Style_Guide.md), pictures in `ui-concepts/` |
| why something is built the way it is | the plans below |
| the rules for coding assistants | [CLAUDE.md](../CLAUDE.md) |

A thing is written in **one** place. The backlog holds only open work and links the plan for details; a finished item leaves the backlog and gets a
line in the changelog. Backlog and changelog are two files because they answer two questions: what is left, and what happened.

## Plans (`plans/`)

A plan is the design of one big feature: decisions, reasons, measurements. It stays when the feature is finished. The state is written here;
where a plan's own text says something else, this table is right.

| Plan | State (2026-12-26) |
|---|---|
| [2D systems](plans/2D_Systems_Plan_2026-12.md) | built; editor tools and Direct3D 12 not tried by hand |
| [Animation graph](plans/Animation_Graph_Architecture_Plan_2026.md) | built |
| [Audio](plans/Audio_Architecture_Plan_2026.md) | built; the engine's sound is NoxAudio now |
| [Editor features](plans/Editor_Features_Plan_2026-10.md) | built |
| [Editor UI overhaul](plans/Editor_UI_Overhaul_Plan_2026-12.md) | **active**: built up to U12, the rest in the backlog |
| [Editor workspaces, round by round](plans/Editor_Workspace_Iterations.md) | **active**: rounds 1 and 2 built, 3 to 9 open; the interface that was added for function first |
| [Engine architecture](plans/Engine_Architecture_Plan_2026.md) | built; open points in the backlog |
| [Generic simulation and world systems](plans/Generic_Simulation_And_World_Systems_Plan_2026-12.md) | **active**: GS0 to GS7 built in most parts, open parts in the backlog |
| [Hybrid renderer, sky, particles](plans/Hybrid_Renderer_Plan_2026-10.md) | built |
| [MCP](plans/MCP_Plan_2026-11.md) | built; console leftovers in the backlog |
| [Music studio](plans/Music_Studio_Plan_2026-12.md) | **active**, continues in the NoxStudio repository |
| [Networking](plans/Networking_Plan_2026-11.md) | built up to NET6 part 1; Steam and a Linux server open |
| [NoxUI](plans/Custom_GUI_System_Plan_2026-11.md) | built: replaced Dear ImGui in the editor and draws the games' UI |
| [Prefabs](plans/Prefab_Architecture_Plan_2026.md) | built |
| [Raster performance](plans/Raster_Performance_Plan_2026-12.md) | **active**: 113-122 FPS at the slowest place, the goal is a steady 120 |
| [Ray tracing](plans/RayTracing_Architecture_Plan_2026.md) | built; Reflex not |
| [Runtime and packaging](plans/Runtime_And_Packaging_Plan_2026-10.md) | built, with compressed packs; no installer |
| [Splines and navigation](plans/Splines_And_Navigation_Plan_2026-12.md) | built; behavior trees not |
| [Standalone libraries](plans/Standalone_Libraries_Integration_Plan_2026-11.md) | done: all six are submodules |
| [Stylized rendering and material graph](plans/Stylized_Rendering_And_Material_Graph_Plan_2026-11.md) | built; extras in the backlog |
| [Units and world tools](plans/Units_And_World_Tools_Plan_2026.md) | built |
| [VFX and volumes](plans/VFX_And_Volumes_Plan_2026-11.md) | built |
| [Voxels](plans/Voxel_Plan_2026-11.md) | **active** with the voxel game |
| [Voxel world generator](plans/Voxel_World_Generator_Plan_2026-12.md) | built, grows with the voxel game |

`archive/` keeps what is only history: the first wish list, the audit of October, the notes of finished editor rounds and the long progress log
of 2026. Nothing there is current.

Games have one `Design.md` each in their own folder (skill `game-project`). How these documents are kept is the skill `engine-docs`
(`.claude/skills/engine-docs/SKILL.md`).
