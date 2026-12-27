---
name: game-project
description: Keeps a game project's Design.md, local git and editable asset files (.blend, .aseprite, .nsong) current, so anyone can see what was done, what works, what is broken and what comes next. Use it whenever a game made with Noxiouse is started, continued, changed, tested, fixed or shelved (anything in GameProjects/, such as Closing Time, the voxel world or the factory game), before the first change and again after every finished part. Also use it when the user asks where a game stands.
---

# Game project: Design.md and commits

Every game has one `Design.md` in its own folder. Somebody who has never seen the project must be able to continue from
that file alone. The user asked for this so that work is never lost, whether or not a session was reset.

## When you start

1. Read the game's `Design.md` completely, then `git log --oneline -15` and `git status --short` in the game's folder.
2. If they disagree (a finished part missing in the file, uncommitted work nobody mentions), find out what is true from the
   files and correct `Design.md` first.
3. No `Design.md` yet: create it from the template below. Take the state from an existing README, handoff or plan and leave a
   link there, so the state is written in one place only.
4. No git in the game's folder yet: `git init -b main` there, with a `.gitignore` for `Binaries/`, `Cache/`, `Intermediate/`,
   `Saved/`, `obj/`, `*.blend1`, cooked `*.nsmesh` / `*.ntex` and `.nox/` (it holds the access token of this computer).

## While you work

Update `Design.md` at each of these moments, not at the end of the session:

| What happened | What to write |
|---|---|
| A part is finished | **Works**, with how it was checked; one line in **Progress** |
| Something is broken, slow or looks wrong | **Problems**: what one sees, where, the cause if known, what was tried |
| A problem is solved | Remove it from **Problems**; the fix goes into **Progress** |
| The user decides or rejects something | **Decided** or **Rejected**, with the date |
| The user gives feedback | **Problems** or **Next**, in the user's meaning |
| You stop, or wait for the user | **Next**, and what waits for the user's answer |

Then commit in the game's own git, `Design.md` in the same commit as the work it describes:

- One commit per finished part. The title says what changed for the player or the maker, not "update".
- Only files you changed: `git add <paths>`, never `git add .` or `-A`. Other sessions may work in the same folder.
- Commit before a risky change, so the state before can be brought back. No copies, no `.bak` files, no second project.
- The game's git is local: no remote and no push unless the user asks.
- Game files never go into the engine's git. An engine change made for the game is committed there on its own, and
  `Design.md` names it with its commit, or says that it is not committed yet.

## Concepts stay cheap until the user has picked one

The user, 2026-12-27: building models in Blender for an idea that is then dropped uses up a session's context for nothing.

- While a look, a level, a character or a rule is still an idea, show it in the cheapest form that lets the user decide: a few
  sentences, a sketch or simple drawing (SVG, HTML), pictures of existing games as a reference, or simple blocks in a scene that already exists.
- Two or three directions side by side, small. Then ask which one, and wait for the answer.
- No Blender, Aseprite or NoxStudio work, no scripts and no new scenes for a direction that is not picked. Leaving it out of the game
  does not make it cheap: the work itself is what costs.
- After the pick: one piece first (one wall, one creature), shown to the user, then the rest.
- Pick and rejected directions go into `Design.md` (**Decided**, **Rejected**), so nobody makes them again.

## Before building or changing a system

The user's rule (2026-12-27): never build a system just to have it done. It is built the way that is proven to work well in other engines.

1. **Look it up first:** how Unreal, Godot and, where it fits, Unity, id Tech or the library's own documentation solve it. Read the source, the documentation or a talk; do not go from memory.
2. **Write down** in the plan or `Design.md`: who does it how, with the link, which way was chosen and why it fits here, and what is different from theirs.
3. **Build the whole thing**, no "works for now". When the right way is much bigger or changes a decision, ask the user before building less.
4. **Prove it:** a test that would fail if it were wrong, and numbers measured before and after. For memory: the budget, the peak and what happens when it runs out. For speed: the slow frames, not only the average.
5. What is not proven is named as not proven.

## Every asset keeps its editable project file

The user opens and changes the assets themselves later. So whatever program makes an asset, its own project file is saved in the game's
folder, not only the exported result:

| Asset | Project file | Where | The game uses |
|---|---|---|---|
| Models, rigs, animations | Blender `.blend` | `Art/` | exported `.glb` in `Assets/` |
| Pixel art, sprites, icons, painted textures | Aseprite `.aseprite`, with its layers, frames and tags | `Art/` | exported `.png` in `Assets/` |
| Music and sound effects | NoxStudio `.nsong` | beside the exported sound in `Assets/Audio/` | exported `.wav` |
| Voxel models | MagicaVoxel `.vox` | in `Assets/`, the engine reads it directly | the same file |
| Anything from another program | that program's own project file | `Art/` | its export |

- Make it so it can be edited: objects, materials, bones, layers, tracks and instruments have names; modifiers stay unapplied where the
  export allows it; pictures a `.blend` uses are packed into it or lie in `Art/` with relative paths.
- An asset made by a script is opened from its saved project file afterwards: the project file is the source from then on, not the script. A later
  change is made in that file and exported again, so the user's own edits are never overwritten. Before changing one, look whether
  the user has changed it since the last commit.
- Same name for the project file and its export. Project file and export go into the same commit (`*.blend1` backups go into `.gitignore`).
- A downloaded asset: keep the original file, with its source and licence noted in `Design.md`.
- `Design.md`, **Where things are**, names the project files and how each is exported (program, menu, settings).
- An asset without a project file is not finished: write it under **Problems** until it has one.

## Rules for the text

- **Works** means seen or measured. Write how: played by the user, picture from NoxRuntime, test program. Anything else is
  marked "not tested".
- Frame rates come with graphics card, quality preset (raster or ray traced), resolution, upscaler and date.
- Plain words and exact names: file paths, scene names, setting names as the editor shows them.
- Replace outdated text, do not add a second version below it. Only **Progress** grows; when it has more than about 30 lines,
  shorten the oldest ones.
- Long material (a full plan, research, concept pictures) stays in files of its own, linked from `Design.md`.

## Template

```markdown
# <Game>: design and progress

<One or two sentences: what the game is.>

## Where we are (<date>)

**Works:** <what can be played or used today, and how it was checked>

**Problems:** <what is broken, slow or ugly, with the cause if known; "none known" if so>

**Not tested:** <...>

**Next:** <the next step, and what waits for the user>

## Run and build

<Which program opens which file, controls, how scripts and assets are built, console commands for tests>

## Decided

| Date | Decision |
|---|---|

## Rejected

<So nobody brings it back>

## The game

<Loop, rules, numbers, look, sound: whatever this game needs>

## Where things are

| What | Where |
|---|---|

## Engine changes for this game

<What, and the engine commit, or "not committed yet">

## Progress

- <date>: <finished part> (<commit title or number>)
```

An older `Design.md` with more or other sections keeps them, as long as **Where we are** (with Works, Problems, Not tested and
Next) is at the top and **Progress** exists.

## Before you end

Check: `Design.md` describes what is in the folder now, every new asset has its project file (`.blend`, `.aseprite`, `.nsong`), `git status` shows nothing of yours, and **Next** says what to do first.
Tell the user in a few sentences what changed, what is broken and what comes next.
