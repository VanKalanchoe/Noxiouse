# Noxiouse / Nox engine -- rules for coding assistants

Rules only. What exists and how it works: `docs/Architecture.md`. What is open: `docs/Backlog.md`. Map of all documents: `docs/README.md`.

## How the user wants the work done
- Build it the Unreal Engine 5 way: data-verified, no hacks, never half-baked. Say plainly what is tested and what is not.
- **No "known limits" handed over** (the user hates it, 2026-12-18): a limitation found while building is fixed in the same work, or the
  user is told plainly that it is impossible / needs a different design decision, with the options -- never shipped as a footnote.
- Never lose the user's data: a file that cannot be read is never overwritten with defaults (keep it, log it, ask).
- Test guides: very explicit, step by step, and **every step names the program it runs in** -- NoxRuntime, NoxEditor or NoxNetTest
  (server and client are both NoxRuntime; scripts are rebuilt by opening the project in NoxEditor once).
- **Never shorthand in a guide** (the user got lost at "Texture Coordinate -> Panner -> Texture Sample"): one action per line, the
  exact menu path / button label, how to do it (e.g. graph editor: right-click the empty canvas > type in *Search nodes...* > click
  the node; inputs are pins on a node's left, outputs on its right; drag from an output pin to an input pin to connect), the exact
  field and pin names as the UI shows them, the values to type, and what the user should see after. **Check every name in the code
  before writing it** (node type names, pin names, property labels, menu items) -- and that the thing is really reachable in the UI.
  Say what each node / setting does in a few words.
- The user writes English (sometimes German); answer in English.
- **UI work is polish, not debug UI** (the user: "we are trying to polish not debug, fast ugly ui"): every window looks finished
  -- numbers formatted for people (no `6.44e-06`: fixed decimals, near-zero shown as 0, units), text never cut mid-word (ellipsis
  or room), panels with real detail (sections, icons, aligned columns), and a window modelled on another engine (Unreal first,
  when the user says so) follows that engine's layout closely, from its official screenshots. Check every render for unformatted
  text before showing it. The user likely types on a German QWERTZ keyboard: shortcuts named by a letter use the key's letter
  (SDL keycode), not its position (scancode).
- **Documents are part of the work** (the user asked for this always): the skill `engine-docs`
  (`.claude/skills/engine-docs/SKILL.md`) says what goes where -- open work in `docs/Backlog.md`, finished work in `CHANGELOG.md`, how the
  engine works in `docs/Architecture.md`, the user manual and the technical pages in `docs-site/`. `docs/README.md` is the map. An agent
  without skills reads that file. Only what is built, and say what is not yet.
- **Every game project keeps a `Design.md` and commits in its own local git** (the user, 2026-12-25; Closing Time, the voxel world, the
  factory game and every new one; all in `GameProjects/`): what was done, what works, what is broken, what comes next, updated with each finished part and
  committed together with it. Before starting or continuing work on a game, use the skill `game-project`
  (`.claude/skills/game-project/SKILL.md`); an agent without skills reads that file. Agents started for a game are told the same.
- **Checklist before every commit of a feature or fix** (the user asked for this in every session -- do not skip it):
  1. the user manual (`docs-site/assets/manual-pages.js`): steps name the program; troubleshooting for what the user hit;
  2. the technical page (`docs-site/*.md`), new or moved source files in `docs-site/assets/file-db.js`;
  3. `CHANGELOG.md` gets the entry, `docs/Backlog.md` loses the row (or gets what is left);
  4. `python scripts/docs.py build`, then `python scripts/docs.py check` with 0 problems; new pages opened in a browser;
  5. the tests: `NoxToolsTest`, for network work `NoxNetTest`;
  6. commit, push when the user said so, and a test guide naming every program.
- Branch: **`main` is the only branch** (the user, 2026-12-26). Its history was rewritten that day (sounds removed): never merge or
  push a branch or clone from before. No pull requests unless asked. No model ids in commits, code or docs.

## Standing permissions and rules (the user said these more than once -- never lose them)
- **The user's own libraries may be changed and pushed** (the user: "its my library so you can push in it", "i gave you permission to
  noxrhi and all my other modules"): **NoxRHI, NoxUI, NoxMCP, NoxNet, NoxAudio, NoxTasks** (submodules under `NoxCore/vendors/`,
  repositories `VanKalanchoe/<Name>`). When the right fix is in one of them, fix it there -- never a workaround in the engine because
  "it is outside this repository". Attach it with `add_repo` (access `push`), commit on **`main` and push straight to `main`** (the
  user: "push to main directly" -- no side branches in the libraries; this session's proxy cannot delete remote branches), then
  commit the engine's new submodule pointer together with the engine change (stage that submodule on purpose, nothing else under
  `NoxCore/vendors`).
- **Systems are built the proven way, never for the sake of being done** (the user, 2026-12-27): before building or changing one, look up how Unreal, Godot
  or the library's own documentation do it, write down the source and the choice, and prove the result with a test and measured numbers. The steps are in both
  skills, section *Before building or changing a system*.
- **Never half-baked.** When something does not work the right way, or the right fix is unclear, **ask the user** instead of shipping a
  partial fix or a workaround.
- Do not change `Renderer::createTextureImage` / `TEXTURE_PATH_FOX` (loads `assets/models/Fox/Texture.png` at every start) unless the
  user says so.
- Never move, delete or add things in `NoxEditor/assets` (the engine's assets) unless asked; "project folder" means the game project.
- File dialogs: SDL's (`Utility::OpenFileAsync` / `SaveFileAsync`, like the importer), never `IFileOpenDialog`.
- **Voxel work is checked against current research first** (the user, 2026-12-26): before building or changing how voxels are stored, drawn,
  lit or traced, look up recent papers and talks (SIGGRAPH and its Advances in Real-Time Rendering course, HPG, I3D, Eurographics) for a way
  that gives the same picture with less memory or time. Name the sources, what they measured and what was chosen in
  `docs/plans/Voxel_Plan_2026-11.md`, section *Research*, and measure our own numbers; a paper's numbers are never given as ours.
- **Never claim that something matches** Unreal, Godot or an older picture without comparing it: from the source, the documentation or
  pictures side by side, and name every difference that is left.
- **Editor UI rules** (the user's, `docs/plans/Editor_UI_Overhaul_Plan_2026-12.md`): flat + rounded, no blue, every button the same neutral
  look with an icon (red only on the confirm button of "Are you sure?"), no black text, no "..." on any label ("Open", not "Open..."), text at least 13 px (body 16-17 px), no nested
  collapsing sections or boxes inside boxes, help text in tooltips. Show concepts and ask before changing the look.
- **Editor style guide `docs/Editor_Style_Guide.md` is binding for every panel** (the user, 2026-12-12, after U8 still looked unlike
  concept F: "write that down ... so you keep staying on that path"). Its colours, sizes (control heights 40 page / 34 panel, chips
  32, labels, gaps, radii), text and layout rules come from concept F's CSS; never type a size or colour into a panel's code that is
  not in it. **Anything the guide does not cover: draw concept pictures first (HTML with the guide's values, rendered in Chromium,
  like `docs/ui-concepts/u9-*.png`), let the user pick, write the pick into the guide, then build.** Controls in one row have the
  same height; button and chip text is centred; tooltips wrap at 320 px; no tutorial or debug text in panels (one sub line per page,
  script names as code chips where they are used). Every panel must respond to its size (wrap, stack, drop a column, min widths)
  and look the same at 1080p, 1440p and 4K (the editor scales by the monitor's Windows scaling). Before committing a look change,
  draw it with the CPU preview and measure heights and colours; say what was measured.

## Working on this computer
- **One program with a window at a time** (NoxEditor, NoxRuntime, NoxStudio, Godot, Unreal): the graphics card cannot take more. No
  measurements while something is being built.
- Several sessions may work in this folder: commit by path (`git add <files>`), never `git add -A`, never touch files another session has open.
- **No temporary project copies** (the user, 2026-12-26): work and test in the real project folder, never in a second copy or a folder of links to
  it in Temp, `.codex` or anywhere else. They stay behind in NoxEditor's project list, and deleting a folder of links can delete the real
  files. To be able to go back, commit in the project's own git first. A test that needs a scene of its own gets one in `Facerun/`.
- Building NoxEditor does not build NoxRuntime. When the user tests something in the runtime, say to build **NoxRuntime** too.
- Speed is always given with: raster or ray traced preset, resolution, upscaler, graphics card.
- `Facerun/` is the user's test project (its `README.md` lists the characters, graphs and handles to test with). It and `GameProjects/` are on
  the user's disk only, each with a git of its own without a remote. A fresh clone builds and tests without them.
