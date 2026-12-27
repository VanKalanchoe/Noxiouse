---
name: engine-docs
description: Keeps the Noxiouse engine's own documents current - Backlog.md (open work), CHANGELOG.md (finished work), Architecture.md, the plans, the user manual and the technical pages. Use it whenever engine code, shaders, the editor, the runtime or one of the own libraries changes, when a bug is found or fixed, when the user has a wish, decides, or tests something, before every commit of the engine, before and after every push of main to GitHub (its build must be green), and when the user asks what is open, what was done or where something is written. Games in GameProjects/ use the skill game-project instead.
---

# Engine documents: what goes where

`docs/README.md` is the map. Every fact has one home; other files link to it.

| What happened | Where it goes |
|---|---|
| A bug, wish or missing part is found | one row in `docs/Backlog.md`: what one sees, where, what the code has today. Look in the code first: many "open" things were built already |
| An item is finished | delete its row in `docs/Backlog.md`, add an entry at the top of `CHANGELOG.md` |
| Finished, but the user has not tried it | also a line under **Waiting for the user's test** in the backlog; delete it when the user says it works |
| The user decides or rejects something | the plan it belongs to, with the date; no plan: the backlog row |
| A big feature begins | a plan in `docs/plans/`, a row in the table of `docs/README.md` |
| A plan's state changes | that table, and only that table |
| How a part works changes | `docs/Architecture.md` if it is named there, and the technical page in `docs-site/*.md` |
| Something new to use, or used differently | the user manual, `docs-site/assets/manual-pages.js`: step by step, every step names its program |
| A source file is added, moved or removed | `docs-site/assets/file-db.js` |
| A rule for assistants | `CLAUDE.md`. Only rules: no state, no lists of what is built |

## Changelog entry

One entry per finished feature or fix, newest first, under its month: `- **Title (2026-12-26).** Two to four plain sentences: what is new for
somebody who uses the engine, where it is found, how it was tested.` Speed is given with graphics card, preset (raster or ray traced),
resolution, upscaler. No code details: those are in the commit and on the technical page.

## Technical pages

`docs-site/*.md` are the source. `docs-site/assets/docs-pages.js` is generated from them: never edit it by hand.

## Before a commit

1. `python scripts/docs.py build` writes the website's pages from the `.md` files.
2. `python scripts/docs.py check` must end with `0 problems`: links to files that do not exist, `|` inside table cells, pages that do not
   load, files missing in the file list. GitHub runs the same check after every push.
3. New manual or technical pages: open them once in a browser.
4. Documents go into the same commit as the work they describe.

## Before building or changing a system

The user's rule (2026-12-27): never build a system just to have it done. It is built the way that is proven to work well in other engines.

1. **Look it up first:** how Unreal, Godot and, where it fits, Unity, id Tech or the library's own documentation solve it. Read the source, the documentation or a talk; do not go from memory.
2. **Write down** in the plan or `Design.md`: who does it how, with the link, which way was chosen and why it fits here, and what is different from theirs.
3. **Build the whole thing**, no "works for now". When the right way is much bigger or changes a decision, ask the user before building less.
4. **Prove it:** a test that would fail if it were wrong, and numbers measured before and after. For memory: the budget, the peak and what happens when it runs out. For speed: the slow frames, not only the average.
5. What is not proven is named as not proven.

## Pushing `main` to GitHub

Only when the user said so. The push is finished when GitHub's build is green, not when `git push` returns.

**Before the push:**
1. Does a fresh computer get everything the new commits need? A new package, SDK, tool or library belongs into `scripts/install_windows_dependencies.bat`
   (and `scripts/install_macos_dependencies.sh`), a new submodule into `.gitmodules` with its commit pushed to its own repository, a new test or build option into
   `.github/workflows/ci.yml`. It builds on this computer although something is missing there: old packages stay installed (`nlohmann-json`, 2026-12-27).
2. The files the commits need are committed: `git status` shows no new source file that a committed one uses.
3. `python scripts/docs.py check` ends with `0 problems`, and the engine's tests pass here.

**After the push:**
1. Open `https://github.com/VanKalanchoe/Noxiouse/actions` and take the run whose commit is the one just pushed (`git rev-parse origin/main`). An older run says nothing about it, and a new
   push cancels the one before.
2. Wait until **both** jobs have ended: **Documents** takes seconds, **Windows x64 (Release)** about 30 minutes, longer when packages are built anew. A green tick beside
   **Documents** alone is not a green build. Without `gh`, the state is public: `https://api.github.com/repos/VanKalanchoe/Noxiouse/actions/runs/<run id>/jobs`.
3. Failed: find the cause, fix it, and ask before pushing again unless the user already allowed it. The log can only be read signed in: ask the user for its end if the failed step's name does not say enough.
4. Tell the user the result of each job by name. While one is still running, say that it is running, never "passed".

## Style

Plain words, exact names as the editor shows them. Replace outdated text instead of adding a second version. "Tested" says how: by the user, picture
from NoxRuntime, NoxToolsTest. Nothing is deleted from a plan because it is finished; it is the record of why.
