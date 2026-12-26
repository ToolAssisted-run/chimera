# macOS

This is the state of the macOS port: what is built, what has been tested, and
what has not. It is built for both kinds of Mac, each on its own kind:
x86-64 for an Intel Mac (an Apple silicon Mac can run it too, under Rosetta 2)
and aarch64 for Apple silicon. The cross file names the processor:
`extern/meson/macos-x86_64.ini` or `extern/meson/macos-aarch64.ini`, and the
build folders below are named after it. What this page says was measured on
x86-64; the aarch64 build is new (2026-11-04) and has so far been built and
tested only by CI's macOS job, on GitHub's Apple silicon runner (macOS 26).
The release publishes both as apps; [platforms.md](platforms.md) compares
them with the Windows and Linux builds. The macOS test workflow
(`.github/workflows/macos.yml`) is optional and runs only when started manually
(`workflow_dispatch`), so hosted macOS runner capacity failures do not mark
commits failed or block nightly releases (user-decided, 2026-12-26).

## Which macOS

The build asks for macOS 14.4 or later, which is what Qt 6.12 asks (the cross
file's `-mmacosx-version-min`). Without it the oldest version is the one of the
Mac that builds, and a build made on macOS 27 starts on no other; an Intel Mac
stops at macOS 26. Apple's C++ library has the floating-point `from_chars` and
`to_chars` only from macOS 26, so the code that reads and writes numbers as
text has a macOS path of its own (strtod_l and snprintf_l in the "C" locale:
`plain_numbers.hpp` in the engine, `charconv_apple.hpp` in the view models). The
latter was compared with `std::to_chars` over 801,056 values, floats and
doubles, plain and scientific, with no difference.

## What builds and runs

The engine, `chimera-run`, `chimera-mcp` and every native library the engine
loads (Lua, SQLite, zstd, SDL3, OpenAL Soft, miniBox) build with the same
meson build as Linux, given a cross file that names the processor:

```sh
git submodule update --init --recursive
meson setup build/meson-macos-x86_64 --prefix "$PWD/build/x86_64-macos" --libdir dll \
  --cross-file extern/meson/macos-x86_64.ini --cross-file <qt file> -Dqt_ui=enabled
meson compile -C build/meson-macos-x86_64
meson install -C build/meson-macos-x86_64
meson test -C build/meson-macos-x86_64
```

Requirements: Xcode's command line tools, meson, ninja and cmake (and
coreutils, nasm and pkg-config for the app and its ffmpeg), from Homebrew or
elsewhere. On an Intel Mac Homebrew no longer has ready-made packages and
compiles each one, which for meson means compiling Python: install meson with
pipx (`pipx install meson`) instead, as CI does. The cross file works on an Intel Mac as well. On either kind of Mac the
tests run, because the result can be run (on Apple silicon through Rosetta 2).

## The window (Qt)

The window needs Qt 6.12 with an x86-64 part. Qt's own macOS download is one
build for both processors (Homebrew's is the machine's own, aarch64 on an Apple
silicon Mac, and cannot be linked into an x86-64 program). Get it the way
tools/ci-chimera.sh does for Linux:

```sh
python3 -m venv <folder>/aqt-venv && <folder>/aqt-venv/bin/pip install aqtinstall==3.3.0
<folder>/aqt-venv/bin/aqt install-qt mac desktop 6.12.0 clang_64 -m qtshadertools -O <folder>
```

and point meson at it with a second cross file (kept outside git, since the
folder is yours), so that its pkg-config finds that Qt and Homebrew's is
never seen:

```ini
[binaries]
qmake6 = '<folder>/6.12.0/macos/bin/qmake'
[properties]
pkg_config_libdir = '<folder>/6.12.0/macos/lib/pkgconfig'
```

Run it with `build/x86_64-macos/dll/chimera --project <project> --core <package>`.
Encoding a video needs the ffmpeg beside the program:
`tools/build-ffmpeg.sh macos build/x86_64-macos/dll` (docs/encode-video.md).
The window finds Qt's frameworks where they were installed (an rpath); the app
below carries its own.

The menus are in the menu bar at the top of the screen, as on every Mac
program, and the windows have no bar of their own (a window's menu bar shows
while that window is the one in front: the main window's or a tool's). Qt does
this for a `MenuBar` that is the window's own menu bar, so the main window and
TAStudio, whose bar shared a row with a button, use the bar itself on a Mac. The
"Show TAStudio" button is at the right of the main window's status bar, and
TAStudio's "Hide" at the right of its status strip. The system draws these
menus: an item's hotkey is not written beside it (a key given to an item as its
shortcut is), the System and Emulator menus are greyed rather than left out
while no game runs, and a tool window's menu bar colour setting has no effect.

The Window menu's Move & Resize items and their keys (Fn-Control-arrows to
tile, Fn-Control-C to centre, Fn-Control-F to fill) work in every window. AppKit
puts them in the application's windows menu, which Qt makes once, hidden, in the
first menu bar it shows: the main window's. When a window with a menu bar of its
own came to the front (TAStudio, the RAM tools, the Hex Editor, the Lua Console),
Qt showed that bar instead, the windows menu stayed behind in the main window's,
and the keys did nothing. `source/ui/qt/mac_window_menu.mm` moves the windows
menu into whichever menu bar is shown, each time a window comes to the front;
the "mac windows menu" test checks it.

Two things are different on a Mac and the tests know it: Qt's Control key is
the Command key (Chimera's Ctrl is Qt's Meta there), and a Mac's menus have
no Alt letters.

Keys are shown by a Mac's own names (issue 538): Ctrl is Control, Alt is
Option, and the keys Chimera names LeftWin and RightWin are Left Command and
Right Command, in the binding boxes and beside the menus' actions
(`shownKeys` in source/ui/qt/key_names.cpp). Only the shown text changes:
settings, projects and movies keep Chimera's names, which are the same on
every system, so a binding made on a Mac is the same binding elsewhere. The file chooser of docs/file-picker.md is Qt's own dialog on a
Mac, so the test of the Linux chooser is not built.

A window that blocks the rest of Chimera while it is open (Config's windows,
New Project, the RAM tools' small prompts) is a sheet on a Mac (issue 541):
it hangs from the window it belongs to and blocks only that window. macOS
keeps an application-modal window over every other app's windows while
Chimera is the active app, so on a Mac they are window-modal instead. Windows
and Linux keep them application-modal. The "mac sheets" test reads every QML
file and fails on a modal window that would not be a sheet on a Mac.

## The app

`tools/build-app-macos.sh` makes `Chimera.app` from an installed build: the
window, Chimera's libraries, Qt's frameworks, plugins and QML (put in by Qt's
`macdeployqt`, then cut to the x86-64 half, since Qt's download is one build
for both processors), the helper programs and ffmpeg, and `LICENSES.md` with
the licence texts, as every bundle has (Qt's from its source archives, which
`tools/fetch-qt-source.sh` downloads), signed ad hoc.

```sh
tools/build-ffmpeg.sh macos build/x86_64-macos/dll
PATH="$(brew --prefix coreutils)/libexec/gnubin:$PATH" tools/fetch-qt-source.sh build/qt-src
tools/build-app-macos.sh --dll build/x86_64-macos/dll --qt <qt folder>/6.12.0/macos \
  --qt-source build/qt-src --out build/Chimera.app
```

The icon is `docs/Chimera.icon`, made in Icon Composer (Xcode 26 or later): the
mark in two layers, `icon.svg` for light and `icon-dark.svg` for dark, whose
opacity is set per appearance, so each shows in its own. The script compiles it
with `actool` into `Assets.car` (light, dark and tinted, which the system makes
from the light one) and an `.icns` for the rest, and names it in `Info.plist`.
`--icon` names another. `ACTOOL=<path>` uses another actool in place of an
Xcode's, such as the clean-room [P-AS/actool](https://github.com/P-AS/actool);
the workflows use Apple's (owner, 2026-11-05). Without an actool that can
compile it, the app gets a plain icon drawn from its `icon.svg`, with no dark
one, and says so. Icon Composer
cannot be run from a terminal, so a change to the icon is made in the app and
saved in `docs/Chimera.icon`. The two SVGs are kept once, inside it, in
`Chimera.icon/Assets`, and the README shows them from there. They are not links
to or from `docs/`: `actool` refuses an icon whose assets are links, and GitHub
serves a link's target path instead of the picture, which broke the README's image.

What a person keeps is in `~/Library/Application Support/Chimera`, as other
Mac programs keep theirs (owner, 2026-11-03), and not beside the program as on
Linux and Windows: `cores/`, `Firmware/`, `settings.json`, the folders of
Config > Paths (`Movies/` and the rest, which are relative to it), and the
sandbox's log, `minibox-diag.log`, written when a core dies (elsewhere it is
written in the folder Chimera runs in; the `MINIBOX_LOG` environment variable
names another file on every system). That is the
folder that already held the projects and the recovery files. It is the same
for the window run from a build folder, so a core put in `cores/` there is
found by both. The app carries no cores: put a core's package in
`~/Library/Application Support/Chimera/cores`, or give the Core Manager another
folder. What ships in the app stays in it: `Contents/MacOS/bin` (the helper
programs and ffmpeg), the libraries, and `themes/`, whose themes are shown
until the person's own Themes folder has one.

Sound and gamepads need no setup: OpenAL Soft and SDL3 are in
`Contents/Frameworks` and found there.

It is ad hoc signed, not notarised, so another Mac asks before opening it the
first time: on macOS 15 and later it is allowed in System Settings > Privacy &
Security (Open Anyway), before that with right-click, Open. The release
publishes both apps, `chimera-macos-x86_64-<commit>.zip` and
`chimera-macos-aarch64-<commit>.zip`. Chimera writes nothing into the app, so its signature
keeps verifying (`codesign --verify --deep --strict` passes after a run).

## miniBox on macOS

miniBox is the sandbox every core runs in. Two things are different on macOS.

**Memory.** Linux makes a block of the guest's memory with a memory file mapped
twice (the guest's view, whose protection miniBox manages, and the host's view,
which is always writable). macOS has no such file, so the block is one mapping
that nobody touches, and each view is a `mach_vm_remap` of it. Both views see
every write, and each has a protection of its own.

**The `gs` register.** A guest finds its context through `gs:0x18`. On Linux
nothing else uses `gs`, so miniBox points it at its own block for good. On
macOS the operating system uses `gs` for the thread's own data (`gs:0` is the
`pthread_t`, `gs:0x18` is the Mach thread port), and a program cannot read or
write the `gs` base with `rdgsbase` and `wrgsbase` (they are illegal
instructions, Rosetta 2 included). So the `gs` base is swapped every time
control crosses between the guest and the host: the guest's block while guest
code runs, the operating system's whenever host code runs. The swap is made
with the system call that libsystem itself makes to set a thread's data
pointer. It happens when a guest is entered and left, when the guest makes a
system call, when it calls back into the host, and in every signal handler.

Measured under Rosetta 2 (macOS 27, an M1): the swap works and restores
exactly, and a swap in and out costs about 530 ns. A real Intel Mac has not
been tried.

A guest that uses `%fs` for its thread-local storage (a Rust guest does)
cannot run on macOS, because `%fs` cannot be set from a program either. The C
and C++ guests miniBox's own toolchain makes use `gs` and are not affected.

A write to a protected page raises `SIGBUS` on macOS, where Linux raises
`SIGSEGV`. miniBox handles both the same way.

## The GPU bridge

The bridge uses Mesa's OpenGL when Mesa is installed (Homebrew's, for one),
and Apple's otherwise ([gpu-bridge.md](gpu-bridge.md), "On a Mac"; kept as
it is, user-decided, 2026-12-15):

- **Mesa's** is zink on KosmicKrisp, Mesa's Vulkan on Metal, reached through
  Mesa's EGL with a context of no window. Before Mesa starts, the bridge sets
  `MESA_GL_VERSION_OVERRIDE=4.6` and `MESA_GLSL_VERSION_OVERRIDE=460` in
  Chimera's environment, unless they are set already, so that zink, which
  has no geometry shaders or transform feedback there and calls itself 2.1,
  says 4.6. Every program Chimera starts after that has the two variables
  too.
- **Apple's** is a CGL context with no window. It stops at OpenGL 4.1 (2.1
  for the compatibility profile), so the entry points of 4.2 to 4.6 are
  refused, as the bridge refuses any entry point a driver does not have.
  `CHIMERA_GL_APPLE=1` keeps to it.

Neither Mesa nor a Vulkan loader comes with the app: the bridges use what
the person has installed.

## What has been tested

On an Apple M1, macOS 27, the x86-64 build under Rosetta 2:

- miniBox's unit tests: all 13 pass.
- The engine's tests: all 33 pass.
- All 59 of Chimera's tests, one at a time, with the synthetic test core
  (`synth-box` and its test game) built on Linux and copied in: the window, the
  view models, TAStudio, the MCP server and Lua, with the core run by miniBox
  under the gs swap. The CI workflow (`.github/workflows/macos.yml`) does the
  same on an Intel runner and an Apple silicon one: a Linux job builds the core
  for each CPU, the macOS jobs the rest.
  Run side by side, three window tests that measure for one second spent it
  starting up, so the workflow runs them one at a time.
- Cores, published x86-64 packages with a game of the user's own: quickerNES
  (Super Mario Bros.), Mesen (the same), Snes9x (Plok) and Genesis Plus GX
  (Sonic, Master System) each ran 200 to 300 frames with a save and a load of
  the whole machine around every frame (`--rerecord`). Two runs of quickerNES
  gave the same memory byte for byte, and so did a run with the round trip.
- The window plays Super Mario Bros. through quickerNES at 61.5 frames a
  second (the machine's own rate is 60.1), drawn by Qt's software renderer
  (offscreen).

Not tried: a real Intel Mac, the window on the screen (Cocoa) and with a GPU
renderer, a core that uses threads heavily or a GPU, Mesa's OpenGL (the
bridge's first choice when Mesa is installed, above), and the published apps
on a person's Mac (the release only starts each one).

## What a core needs on each Mac

- **Intel: thread-local variables.** A core reaches them through `%fs`, which
  macOS on Intel lets no program set. The guest toolchain lists where a core
  loads its thread pointer, and miniBox patches those loads as the core loads
  (MACHINE-SPEC, "TLS"). A core built before that, or one that reaches its
  thread-local variables some other way (built without
  `-mno-tls-direct-seg-refs`, or Mesa's hand-written x86-64 GL dispatch), is
  refused with the reason. Cores need building again with the new miniBox.
- **Apple silicon: no GuestFaultHandler.** Its pages are 16 KiB, and a core
  that asks for the faults of single 4 KiB pages (RPCS3 and Xenia do) is
  refused with the reason. The synthetic test core is built without its
  handler for that Mac (`SYNTH_NO_GUEST_FAULT_HANDLER`).

## On GitHub's runners

- The Apple silicon app is built on macOS 26 (owner, 2026-11-05): on the
  macOS 15 image every Xcode 26's `actool` died compiling the icon (its asset
  agent wants macOS 26's system frameworks). The Intel one is built on macOS 15.
- The tests run with timer coalescing off: a runner's timers woke a 16.7 ms
  wait 58 to 91 ms late, which made the throttle checks fail; with coalescing
  off they wake within a fraction of a millisecond, and every test passes.
