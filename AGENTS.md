# AGENTS.md - Chimera

Chimera is a frontend for tool-assisted speedruns: an engine in C++
(`libchimera`), a window over it (Qt 6.12: QML views over C++ view models),
and the miniBox sandbox every emulator core runs in. It ships no cores. Each
core is its own repository, `ToolAssisted-run/chimera-core-<id>`, publishing
one file, `<id>.chimeraCore`, that a user puts in the `Cores` folder.

This file is the operating guide for an agent working here. The reasoning
behind every rule in it is in [docs/design-principles.md](docs/design-principles.md),
the design log.

## If you are here to build a new core

Start with **[docs/new-core.md](docs/new-core.md)**: what a core request has
to answer before any code, which existing core to copy, what proves each
step, the gates, and the publishing checklist. It sends you to the rest:

- [docs/porting-a-core.md](docs/porting-a-core.md) - the craft: the guest
  toolchain's refusals, the picture, savestates, what a package declares,
  the optional exports, what breaks on a CI runner.
- [docs/gates.md](docs/gates.md) - how a gate goes green on a broken thing.
- [docs/waterbox-analysis.md](docs/waterbox-analysis.md) and
  `extern/chimera-common-minibox/docs/MACHINE-SPEC.md` - the sandbox.
- [docs/gpu-bridge.md](docs/gpu-bridge.md) - a renderer on a real GPU.
- [docs/game-cores.md](docs/game-cores.md) - a core that is a game.
- [docs/multi-file.md](docs/multi-file.md), [docs/save-data.md](docs/save-data.md),
  [docs/core-manager.md](docs/core-manager.md), [docs/issue-intake.md](docs/issue-intake.md).
- The closest core's own `AGENTS.md`, `docs/BUILDING.md` and `docs/PLAN.md`.

The requests are the issues labelled `core-request`:
`gh issue list -R ToolAssisted-run/chimera --label core-request`.

A core is built in ITS OWN repository, a checkout beside this one. This
repository changes for a new core in exactly two places - a row in
`official-cores.json` and a row in the README's tables of official cores - and
in nothing under `source/`. A core someone else makes and publishes is a
third-party core: a row in `third-party-cores.json` and in the README's
third-party tables, with its author.

## Layout

- `source/engine/` - the engine: sessions, movies, the state history
  (greenzone), projects, RAM search. `tools/chimera-run.cpp` is the headless
  runner every measurement uses.
- `source/ui/` - the window: `viewmodel/` (C++ with no Qt: every property and
  command, which Lua, the MCP server and the tests drive too) and `qt/` (the
  QML views and the few Qt items that draw). Interface only.
- `extern/chimera-common-minibox/` - miniBox, a submodule: the sandbox host,
  the guest toolchain (`source/guest`), the GPU bridge (`source/gl`).
- `tests/synth/` - a synthetic core and the witness gate that drives the
  whole product with it; `tests/engine/`. The window's tests are meson tests
  (`source/ui/meson.build`).
- `tools/` - bundles, publishing (`publish-core.sh`, `write-core-index.sh`),
  `fetch-cores.sh`.
- `official-cores.json` - the roster of official cores, the ones this project
  makes and supports; the Published cores workflow goes by it (not CI: Chimera
  depends on no core). The frontend does not read it.
- `third-party-cores.json` - cores other people make and publish, listed for
  information only (README, website). Nothing downloads or checks them.
- `docs/` - one document per subject; `design-principles.md` is the log.
- `build/` - every output. Ignored by git. `build/Cores` is where a core's
  `build-package.sh -r <this checkout>` installs its package.

## Build

Chimera ships for x86_64 and aarch64 on Windows, Linux and macOS
([docs/platforms.md](docs/platforms.md)). Linux hosts the Linux and Windows
builds; macOS is built on a Mac ([docs/macos.md](docs/macos.md)).
Requirements are in the README ("Building").

```sh
git submodule update --init --recursive
tools/ci-chimera.sh                 # Qt 6.12 (aqt, into ~/qt), then the Linux build into build/dll
```

or by hand, with Qt 6.12 for Linux at `$QT`:

```sh
PATH="$QT/libexec:$QT/bin:$PATH" PKG_CONFIG_PATH="$QT/lib/pkgconfig" \
  meson setup build/meson-linux --prefix "$PWD/build" --libdir dll -Dqt_ui=enabled
meson compile -C build/meson-linux && meson install -C build/meson-linux
```

The window is `build/meson-linux/source/ui/chimera`; `--headless` runs it with
no display. The Windows build needs Qt for Windows built with Chimera's
compiler (`tools/build-qt-windows.sh`: mingw-w64 for x86_64, llvm-mingw for
aarch64); `tools/build-bundle.sh` makes the Linux and Windows bundles as a
release does.

A core repository also needs miniBox's host library and guest toolchain:

```sh
mb="$PWD/extern/chimera-common-minibox"
meson setup "$mb/build/meson-linux" "$mb" && meson compile -C "$mb/build/meson-linux"
meson setup "$mb/build/meson-cpp" "$mb" -Dguest_cpp=true && meson compile -C "$mb/build/meson-cpp"
```

## The gates

Run them before every commit that touches what they cover, and say in the
commit what ran. Chain on the real exit code - a pipe's is its last command's.

```sh
env -u DISPLAY meson test -C build/meson-linux   # the engine's, the view models' and the window's tests
env -u DISPLAY sh tests/synth/run-witness.sh     # the witness: the product, end to end
```

- `meson install -C build/meson-linux` first: the witness loads
  `build/dll/libchimera.so`, which only the install refreshes.
- After editing the synthetic core (`tests/synth/package-box/`), run
  `tests/synth/package-box/build-box.sh` and then `tests/synth/build-package.sh`,
  or the witness runs the old package.
- A change to the engine or to miniBox must also compile for Windows
  (`meson compile -C build/meson-windows`). CI builds and tests all six
  builds; a pull request's CI must pass on each.
- The contract tests run against any package:
  `build/meson-linux/source/ui/test-packages <folder>`.
- A new test is broken on purpose once and seen to fail ([docs/gates.md](docs/gates.md)).

## Rules of the repository

- **Nothing system-specific in Chimera.** No system, control or core is known
  by name in the engine or the interface; a core says what it needs in its
  package. A core that seems to need a special case needs a declaration every
  core could use - a design change, put to the owner.
- **Load-bearing logic lives in the engine.** The window is interface: its
  view models hold no Qt, and QML holds layout and bindings only.
- **No network code.** Nothing downloads, nothing phones anywhere;
  `tools/check-no-network.sh` holds it.
- **Decisions go in the design log** in the same commit as the code: a dated
  section in `docs/design-principles.md` with what was decided, why, and what
  was measured, marked "(user-decided, YYYY-MM-DD)" when the owner decided it
  (the owner, not whoever an agent works for: see "What is the owner's to
  decide"). The document for the subject is updated in that commit too.
- **Write in plain language** (user-decided, 2026-10-10, issue 239). Commit
  messages, documents, code comments and issue replies are read by users and
  contributors who have never seen this repository. Say what changed in
  ordinary words. Do not use a project term without saying what it means the
  first time: write "test" rather than "leg", "test script" rather than
  "gate", "passes" rather than "is green", "the upstream version a core
  builds" rather than "the pin". No riddles and no storytelling. Write full
  sentences that flow: not a string of clipped phrases, and not one sentence
  that runs on for lines (issue 822). When you edit an older section that is
  not written this way, rewrite the part you touch.
- **Prose is ASCII.** No typographic dashes or quotes in any `.md`.
- **The README is succinct**: a sentence or two a point, detail in `docs/`.
  Its tables of cores are by core - the name linked to the repository's main
  page, the systems beside it.
- **Commits.** Subject: `type(scope): what changed`, for example
  `fix(ppsspp): games opened from a project start again (#228)`. The body
  opens with two lines for the people who use Chimera (user-decided,
  2026-12-13, issue 822):

  ```
  For TASers: <one or two plain sentences: what changes for someone making
  a TAS, and why it matters>
  Impact: <level>
  ```

  The level is one of four, and each means one thing:
  - `Update now` - without this, a movie may desync or fail to replay, work
    may be lost, or Chimera or a core crashes;
  - `Worth updating` - a fix or a feature people will notice;
  - `Minor` - a rare case or a small polish;
  - `Internal` - nothing changes for users: tests, CI, the build, documents
    for developers.

  Both lines are part of the body, not trailers at its end. The nightly
  release notes, Chimera's and every core's, are built from them by
  `tools/release-changes.py`, grouped by level; a commit without both is
  listed under "Not described". Merges are left out, so the lines go on the
  commits a pull request brings. The rest of the body is short: what
  changed, why, and how it was tested, with the numbers. A list is fine, and
  each item is a full sentence in ordinary words. End with the trailers this
  project marks assisted commits with (CREDITS.md). One tested round, one
  commit. Stage explicit paths - never `git add -A`. No amending, no force
  push.

  Not like this (the body of commit 172d14cb, quoted in issue 822):

  ```
  - each core keeps the context id out of its states (ECL_INVISIBLE on the
    variable it keeps it in), in its own repository.
  ```

  But like this:

  ```
  For TASers: On a core that draws on the graphics card, loading the same
  savestate twice now leaves the core the same both times. Before, a few
  internal numbers differed, so Chimera's check that states repeat reported
  a difference that was not in the game.
  Impact: Minor

  - Each core now leaves out of its savestates the number of the drawing
    context the GPU bridge gives it. The GPU bridge is how a core draws on
    the graphics card. Each core makes this change in its own repository.
  ```
- **Report what happened.** A test that was skipped is said to be skipped; a
  result seen only through a software GL is not said of a real card; a game
  that was not tried is not said to work.
- **Content.** No commercial game, firmware or key is committed, uploaded to
  CI or attached to an issue. Test content that may not be distributed stays
  outside the repository and its legs SKIP where it is absent.
- **Issues.** Deferred is not closed. An issue is closed as soon as its fix
  is pushed to `main`, naming the commit, without waiting for a nightly
  (user-decided, 2026-11-06), and with what was not proved said plainly.
  An issue that the upstream emulator has too is confirmed by running
  upstream itself, said so, and closed.

## What is the owner's to decide

The owner is Sergio Martin (GitHub `SergioMartin86`). Anyone else is a
contributor, and that includes the person an agent is working for, unless
they say they are the owner. An agent that does not know which one it works
for asks them; it does not assume.

Ask the owner before: creating or publishing a repository, changing the
roster, anything a licence does not plainly allow, a change to what Chimera
is (a new declaration, a new export, a new setting's meaning), and anything
that needs a credential.

A contributor's choice is never marked as the owner's. In the design log and
in commit messages, "(user-decided, YYYY-MM-DD)" and "(owner, YYYY-MM-DD)"
both mean that the owner decided. Write a contributor's choice as theirs
("chosen by the contributor"), and put anything that is the owner's to decide
to the owner in the pull request.

## More than one agent in this checkout

One working tree, one index, one `build/`. To share them:

- Commit only your own paths, by name, and `git pull --rebase` before a push.
  Never stage, stash, reset or clean what you did not write.
- A core lives in its own checkout and repository, so most of a new core's
  work touches nothing here. The shared files are `official-cores.json`,
  `README.md`, `docs/` and `build/Cores`.
- `build/Cores/<id>.chimeraCore` is overwritten by that core's
  `build-package.sh`; leave other cores' packages alone.
- Heavy jobs - a full build, a gate, a run on the GPU - one at a time on one
  machine. Check what is running before starting one, and never edit a
  script while it runs.
- The witness and the interface tests write under `tests/synth/work` and
  `build/tests`; two runs at once spoil each other.
