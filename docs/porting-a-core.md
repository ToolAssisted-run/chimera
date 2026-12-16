# Porting a core

What one person learned building sixteen of them. This is the practical
companion to [design-principles.md](design-principles.md) (why Chimera is the
way it is) and [waterbox-analysis.md](waterbox-analysis.md) (what the sandbox
is): the order the work actually goes in, and the traps that cost days.

Per-core reasoning lives in each core's own `docs/PLAN.md`. Read the closest
one before starting a new port - a Symbian port and a PS2 port share more than
you would think.

[new-core.md](new-core.md) is the route this craft is used on: what a core
request has to answer before any code, which existing core to start from,
what proves each step, and the publishing checklist.

## What you are building

Two builds of the same machine, and the claim that they are the same machine:

- **The native reference** - the emulator and a harness, built for the host, no
  sandbox. It is where you debug: gdb works, printf works, the GPU works.
- **The core** - the same emulator built for the miniBox guest toolchain and
  linked into `core.wbx`, plus the package that declares it.

Everything the gate does is comparing those two. If they agree instruction for
instruction on a real game, the core is deterministic in the only sense that
matters, because the sandbox is the thing that makes it reproducible and the
reference is the thing that says the sandbox did not change the answer.

## The shape of a core repository

    extern/<upstream>        submodule, pinned, never edited in place
    patches/                 numbered series, applied by waterbox/apply-patches.sh
    waterbox/                the adapter, the builds, the gate
      machine.{h,cpp}        the emulator, its clock, and the stepping loop
      wbx-entry.cpp          the guest ABI: Init, FrameAdvance, GetVideoBgra...
      run-native.cpp         the reference harness (flags for every diagnostic)
      run-wbx.c              the host driver that runs core.wbx like the engine does
      run-gate.sh            the legs
      waterbox.config        what the frontend is told about this machine
      file_slots.json        what the project wizard asks for
      package-licenses.json  what the bundle's LICENSES.md is computed from
    docs/PLAN.md             milestones, and the reasoning behind every decision

**Patches are all-or-nothing.** A clean upstream tree gets the whole series; a
dirty one is taken to already have it. Do not try to detect them one by one -
`git apply --reverse --check` on one patch fails the moment a neighbour moves
its lines. Every patch is a build option or a hook, never a deletion.

**Regenerating one patch in the middle of a series is a trap.** `git diff` on a
file two patches touch produces a patch containing both. Snapshot the files
before your edit and `diff -u` against that instead.

**Check the submodule is really there.** `git -C extern/<upstream> status` in an
empty directory answers for the repository ABOVE it, so a clone made without
`--recursive` will happily apply the whole series to your own working tree and
say nothing. Compare `rev-parse --show-toplevel` with the path you meant.

## The order it actually goes in

0. **Skeleton and a native build.** Get upstream building headless with no
   frontend, no host devices, no window system. Usually two or three patches
   (build options) and a stub for whatever backend picks a platform at compile
   time.
1. **Virtual time.** Find the one place the emulator asks the wall what time it
   is and make it a seam. Time must be bought with executed instructions, and
   idle must jump to the next scheduled deadline. The gate leg is: stall the
   host for 300 ms and prove the machine did not notice - and prove the check
   has teeth by running the same thing on the host clock and seeing it fail.
2. **The guest build.** The emulator through the musl guest toolchain. Expect a
   week of link errors and the traps below.
3. **The machine's filesystem.** Almost every emulator wants directories on a
   host. A core has files mounted by name and nothing else. Serving the
   machine's drives out of its own memory is usually less work than teaching
   upstream about a virtual filesystem, and it makes what a game writes part of
   the savestate for free.
4. **The picture.** See below - there are three ways and they are not equal.
5. **Input and audio.** Levels, not events: the host says what is held this
   frame. Audio is pulled at the end of the frame; pulling is not passive, it
   runs the machine's own callbacks, so the reference must pull too or the two
   flavors diverge.
6. **Savestates.** Usually free if everything else was done right.
7. **The package.** Declarations, keybinds, licences.
8. **Speed, if it needs any.** Measure before believing - see below.

## The guest toolchain, and what it refuses

- **Thread-local variables need an image that declares them.** A linked image
  with thread-local variables has a TLS segment, and miniBox gives each guest
  thread its own. `check-wbx.sh` fails an image that uses `%fs` without a
  non-empty TLS segment, and it is right to: a write there does not fault, it
  lands wherever `%fs` happens to point. An Intel Mac needs two more things, as
  macOS gives a program no way to set `%fs`. Compile with the guest
  toolchain's flags, which carry `-mno-tls-direct-seg-refs`, so the code always
  loads the thread pointer first. After the link, run
  `python3 <miniBox>/source/guest/wbx-tp-rewrite.py core.wbx`: it lists in the
  image where the code loads the thread pointer, and an Intel Mac rewrites
  those loads as the core loads. An Intel Mac refuses an image with
  thread-local variables and no list, or with any other use of `%fs`, such as
  hand-written assembly (Mesa's x86-64 GL dispatch: turn Mesa's x86-64
  assembly off). For an x86-64 image, `check-wbx.sh` enforces both rules at build
  and package time unless `waterbox.config` excludes `macos-x86_64` from
  `runsOn`.
- **An aarch64 package.** A core is built for aarch64 on an aarch64 machine
  (CI: ubuntu-24.04-arm), never cross-built, with miniBox's flags for that
  CPU (miniBox's meson.build, `waterbox_cpu_flags`: among them
  `-ffixed-x18`, `-ffp-contract=off` and `-mbranch-protection=none`). After
  the link, `wbx-tp-rewrite.py` must run on `core.wbx`: on aarch64 it points
  the code's thread-pointer reads at the machine's slot, and the host refuses
  an image it has not rewritten ("reads its thread pointer from TPIDR_EL0").
  It also turns into nops (instructions that do nothing) the return-address
  signing that Ubuntu's libgcc brings: a signed address is a different number
  in each process, so two runs of a movie would save different states (issue
  721). `check-wbx.sh` refuses an aarch64 image that still signs. Run the
  rewrite wherever `core.wbx` is built, a CI step that calls ninja directly
  included.
  The native reference build on aarch64 needs `-ffp-contract=off` too: GCC
  fuses multiply-adds there by default, and the two builds' sound then
  differ. x86-only code goes per CPU: `-msse2` and other x86 flags, a
  `config.h`'s ARCH defines, a hand-written stack switch (a coroutine or
  libco's `amd64.c`), a recompiler that only emits x86 code. A
  `waterbox.config` written by a generator needs `runsOn` in the generator.
  The x86_64 `core.wbx` should be the same file before and after; check it.
- **One thread.** The machine's scheduler is the only scheduler. Thread pools,
  lazy background workers and "spawn a thread to do the IO" all have to go or
  become synchronous.
- **No timed waits.** A futex wait with a timeout parks the only thread and
  nothing ever wakes it: miniBox prints `all threads fell asleep. states: t1=W`
  and traps. Any queue an owner drives must have a non-blocking take. This one
  cost an afternoon on a one-microsecond `pop(1)`.
- **Weak symbols resolve to zero.** A library that declares
  `pthread_mutexattr_init` weak as a build workaround gets address zero in a
  static guest link and calls it. Force them with `-Wl,-u,<name>`.
- **musl's `open()` asks the kernel for `O_CLOEXEC` with a second raw syscall**
  that no libc-level definition can shadow. If the sandbox does not implement
  it, wrap `open` and strip the flag before the syscall.
- **Syscall gaps are normal.** `closefrom`, `clock_getres`, `getcwd`, `mkdir`,
  `lstat`, `fcntl`, `sched_getaffinity`... each shows up as an ENOSYS crash the
  first time a new upstream reaches for it. Add them to a `guest-syscalls.cpp`
  as they appear.
- **Arena sizing: grow the MMAP arena, not sbrk.** musl sends every large
  allocation to mmap, so that is the one that runs out; miniBox prints
  `sbrk heap exhausted` when the heap really is the problem, and the ABSENCE of
  that message with an out-of-memory failure means mmap. The layout is
  `{sbrk, sealed, invisible, plain, mmap}` in `waterbox.config`.

## Debugging inside the sandbox

- A guest fault prints a `rip=0x36f0...`. The guest links at `0x36f00000000`;
  `addr2line -f -C -e core.wbx <rip>` names the function.
- gdb works on the host driver, but miniBox uses SIGSEGV for its own memory
  tricks: `handle SIGSEGV nostop noprint pass` first, or you will "catch" the
  sandbox working correctly.
- A guest that hangs rather than faults is usually the timed-wait trap above.
- Chimera stops a core that does not finish a frame in 20 seconds, or does
  not finish starting in 2 minutes, and shows "the core did not finish a
  frame in 20 seconds". The first frame after starting, and the first after
  every state load, has the 2 minutes too: a core may analyse or compile a
  game's code there, or rebuild what a load threw away. A core that is working is not stopped: every system
  call other than a sleep, a yield, a clock read or a futex call counts as
  work and starts the time again, and so does every call through the GPU
  bridges or to the compile cache, once it has been answered (a shader
  compile that took long is not a stuck core). What is stopped is a core
  spinning in its own code, or one only polling a clock or yielding. While you debug, `CHIMERA_FRAME_TIMEOUT_MS=0` and
  `CHIMERA_START_TIMEOUT_MS=0` turn the limits off; other values set them in
  milliseconds.
- Build the reference with the same change and reproduce there first. Most
  "sandbox bugs" are ordinary bugs that the sandbox merely made visible.

## Three ways to get a picture, in order of preference

1. **Read the machine's own memory.** If the emulated machine has a
   framebuffer the guest paints (any direct-screen-access console, most
   handhelds), read it and convert. No graphics driver, no GPU, and the
   sandbox's picture is the reference's byte for byte by construction.
2. **Compile an OpenGL into the core.** Mesa's OSMesa front end with the
   **softpipe** driver and LLVM off: plain C, no JIT, no dispatch on host CPU
   features, so every machine draws the same picture. This is what a core needs
   when the emulator composes on the GPU. It costs a few MB of package and is
   slower than a hardware path, and it is the only way a window-server-style
   renderer works in a sandbox at all.

   **The core builds its own Mesa** - Chimera carried one as a submodule and
   does not any more, for the same reason it stopped carrying cores. Copy a
   `waterbox/setup-mesa.sh` from a core that has one: they all pin mesa 24.0.9
   by SHA256 and build it into `build/mesa`. There are two flavours, and which
   you want depends on how the core draws:

   - **eka2l1's** additionally applies five small patches (no thread pointer,
     one CPU, no x86-64 dispatch stubs) that a window-server compositor needs;
   - **pcsx2's and flycast's** build it unpatched, which is what a core linking
     the GL renderer through `-Dmesa_guest_dir` uses.
3. **The GPU bridge** - the guest's GL calls leave the sandbox onto a real
   driver. Fast, and [gpu-bridge.md](gpu-bridge.md) explains it, but note what
   it costs: **a savestate made with GPU state alive is good only in the
   session that made it**. For a TAS core that is a serious constraint, not a
   detail.

Whichever you choose: **prove the renderer does not perturb the machine.** Run
the same game with the renderer and without and compare the instruction count.
If it changes, the picture is part of the machine and the core is not portable.

## Savestates

In a waterbox they are arena snapshots, so they usually work the day the core
works. Two legs prove it and both are worth having:

- **Rerecord**: save and load before EVERY frame; the run must be identical to
  one that did not. Anything of the machine living outside the arena shows up
  here.
- **Session**: save in one process, load in another, and land where the
  uninterrupted run did. This is what a movie asks of a core, and it is the leg
  a core holding a graphics context fails.

Things that break them: host pointers stored in guest memory (some emulators do
this deliberately - it is fine inside the arena, but it makes raw memory differ
between flavors), GPU objects, and anything the core caches across `Init`.

**Keep the picture you hand out out of the state** (2026-12-10). With Turbo
seek on, Chimera runs the frames of a seek without drawing them
(`SetRenderingEnabled(0)`) and stores states on the way. If the buffer
`GetVideoBgra` returns is ordinary guest memory, a state stored on such a
frame holds the last picture drawn before the seek rather than its own
frame's, and a state stored while playing holds the right one. The machine is
the same, but the two states are not the same bytes. The turbo states check
below fails on them, and TAStudio's state history check, which plays every
frame drawn and compares whole states and then the memory domains, notes
that the emulator's own memory differed (it fails only when a memory domain
differs, since 2026-12-13). A drawing switch kept in ordinary memory does the
same. When every frame drawn writes the whole picture again, declare the
buffer and the switch `ECL_INVISIBLE`: no state holds them, and the states get smaller (the
synthetic core's went from 155 to 94 KB). A buffer that a later frame reads
to draw (a renderer that redraws only the rows that changed) is not only
output: it stays in the state, and turbo must not skip writing it.

**Every core's test script runs the turbo states check** (user-decided,
2026-12-10), with the core's own test project, a movie whose picture
changes:

    chimera-run --project <p.chimeraProject> <package> --check-turbo-states <frame>[,<frame>...]

It plays the movie from power-on to the last frame given, once drawing every
frame and once drawing none (as a Turbo seek runs them), stores a state on
each frame given, and compares the two states byte for byte. (It plays the
movie four times in all, so that the two runs compared start from the same
machine.) Each frame gets a line, `turbo-states frame <n>: the same` or
`differs`, with the addresses in the guest's memory where the bytes differ
and the names the core's symbol table gives them (`g_render (of 1 byte)`). A
page of memory written in only one of the runs is in only one of the states,
and is counted whole. The run exits with an error when any frame differs, so a
core with this problem fails its own CI. Give it frames after the picture has
changed at least once; a few hundred frames is enough for most games, and
600 frames of a Game Boy game take about 2.5 seconds.

**A core that draws on the card keeps the context id out of its state**
(owner, 2026-12-11). Of the four runs of the check, the last three each
start with a load, and after every load Chimera gives a core that draws
through the GPU bridge a new context with a new id (`chimera_gl_context_id`,
`chimera_vk_context_id`). A core that keeps that id in ordinary memory, to
see when it must make its renderer's objects again, stores a different id
after each load of the same state, and the check fails on those 8 bytes.
Declare the variable `ECL_INVISIBLE`. After a load it then still holds the
id from before the load, which is never the new one, so the core still sees
the change. In a fresh process it holds the id that process started with, or
0, so read it together with the flag the optional `StateLoaded()` export
sets (docs/gpu-bridge.md, "the frame-0 anchor"), as every bridged core
already does. One exception: a core that declares `video.rebuildOnStateLoad`
false keeps its OpenGL objects across a load, its id does not move on a load
in the same session, and the id a state brings back is what tells it the state
came from another process; it keeps the id in its state. The names and
handles the bridge gives a core after a load are the same after every load
of one state (docs/gpu-bridge.md, "Two loads of one state give the core the
same names"); for the Vulkan bridge only in a package built with miniBox's
context mark (2026-12-11), so build the core again. Run the check with
`--gpu` and the core's renderer that draws on the card (`--settings
'{"renderer":"opengl-hw"}'` when the project is made) as well as with its
default one.

**A core that makes its OpenGL objects again after a load deletes the names
it held first** (user-decided, 2026-12-15). After a load the bridge gives the
core a fresh context and takes again, empty, every name up to the highest of
each kind the core's memory holds (its "marks", which miniBox's guest kit
keeps in the core's memory, so in every state). A renderer that forgets its
old objects without deleting them makes the new ones above the marks, so the
marks rise by about its object count with every load, play and save, and the
states keep the rise. Every later load then takes all of those names again:
the work grows, and a program taken again is a real, empty object in the
driver. So before making its objects again, a renderer calls
`glDeleteTextures`, `glDeleteProgram` and the others on the names its
restored memory holds. In the fresh context those are the bridge's empty
stand-ins: deleting them frees the numbers, the new objects get them, and the
marks stop rising. A shader's name is deleted with `glDeleteShader` as usual:
the bridge's stand-in for it is an empty program (shaders and programs share
one set of numbers), and the bridge deletes a stand-in as what it is, so the
number is freed whichever of the two calls names it. Rebuilding against a
current miniBox also tracks live names in `ChimeraGlNameMarksLive` so temporary
shaders or scratch objects deleted before a state save do not keep growing the
marks across loads (user-decided, 2026-12-16). Every OpenGL core measured on 2026-12-15 grows (Azahar,
Dolphin, Ruffle, PCSX2, DuckStation, Flycast: docs/gpu-bridge.md, "The marks
grow when a core does not delete its names"). As a safety net, a load whose
marks reach 1,048,576 names of one kind keeps the old context instead and
says so once (`chimera gl: the restored machine holds ... names up to ...`);
that load does not give the same names as another load of the state, and at
the session's end standard error says how many loads did that.

A core that draws on a real card needs a third comparison, and the two above
do not make it: **a run with a rewind in it against a straight run, on the
card**. Play a movie straight; play it again with a state taken every few
hundred frames and none loaded; play it a third time with one rewind
(`chimera-run ... --gpu --greenzone 32768 --greenzone-period 300
--rewind-loop <frame>,1`). All three must end with the same machine. Compare
a memory domain (`--dump <domain>=<file>`), or, for a core that has only a
bus, the fingerprints `--dump <bus>=<file>` writes: eight bytes for every
64 KiB of the address space, so two files differ exactly where the machines
do; `--dump '<bus>@<hex address>+<hex length>=<file>'` then gives the bytes
of one place to read.

**Count frames from 0** when you compare a loaded state with a straight
run. `chimera-run` numbers frames from 0, so `--save-state 149=<file>`
stores the machine after 150 frames, and a fresh process that loads it
(`--state <file>`) and plays `--frames 150` ends where a straight run of 300
frames does. Played with `--save-state 150`, the load runs one frame too
many and the machines differ: Flycast, Odin and DuckStation each reported
such a difference (2026-12-12), and it was this alone. Also, `--state`
starts the movie again at its first line, so the input after the load is
the movie's first lines: compare only where that input is the same (an idle
stretch), or rewind with the greenzone instead, which keeps the movie's
place.

What that comparison found in two cores (2026-10-13), each a thing to look
for in a new one:

- **The card's answer in the machine's memory.** An emulator that asks the
  real card how many pixels were visible (an occlusion query) and writes the
  answer when it arrives has a machine that depends on the card and on the
  moment. Give the made-up answer, or wait for the real one at a fixed place.
- **The host's random numbers.** In the sandbox `getrandom` is a fixed
  sequence, but C++'s `std::random_device` does not ask it: built for x86 it
  uses the processor's own instruction (RDRAND), which nothing can stand in
  front of. Two runs of one movie then differ. Give the emulator a sequence
  of its own, kept in guest memory, and check that no object of the guest
  build refers to `std::random_device`.
- **Turns handed out by the renderer's rebuild.** After a load the renderer
  is made again; if that waits through the emulator's own scheduler, the
  machine's threads run beside it and the rewound run is no longer the
  straight one.

**A guest that reads its dead stack runs differently on Windows unless the
package says so** (issue 555). On Windows the sandbox learns that the guest
wrote a page by letting the write fault, and Windows puts the fault's
record, about 2 KB of it, in the guest's stack just below where it is
running. Linux puts nothing there. Code reads that memory when it reads a
local it never set, a frame's padding, or, above all, when a conservative
garbage collector scans its stack for pointers: a saved register left there
can keep an object alive in one run and not in another. Where the faults
fall depends on the greenzone's settings, so the same movie plays differently
on Windows with different settings. A core whose guest does this declares
`"readsDeadStack": true` at the top of `waterbox.config`. On Windows its
writes are then found by comparing pages instead, so nothing is written into
its stack. That costs speed while the greenzone captures frames: Mesen
marked this way fell from 644 to 140 frames a second capturing every frame
on a GTX 1060 PC. Declare it only for a guest that needs it. To find out:
play one movie on Windows with the greenzone off and with it capturing
every frame (`chimera-run ... --greenzone-period 1`), and compare the
domains or the final states (`--final-state`).

## The gate

One command, and every leg says what it compared.

**Read [gates.md](gates.md) before writing a leg.** It is the seven ways a gate
goes green on a broken thing, each one taken from a mistake this project
actually shipped, and the rule they all come down to: a leg that has never been
seen to fail is a leg that has not been tested. Breaking the thing on purpose
and watching the leg go red takes minutes and is the highest-value act in
testing.

Advice earned the hard way:

- **Name the test content.** A leg that takes "the first `.rar` in the folder"
  changes meaning the day the user adds a game, and three legs go red for
  reasons that have nothing to do with the commit. Name the game, fall back to
  a glob, and print which one ran.
- **A game that does not work is a finding about that game**, not a broken
  gate. Keep the gate on content that works and record the rest in PLAN.md.
- **Compare the machine, not just the picture.** Instruction counts catch
  divergence long before pixels do.
- **Upstream's own test suite is a leg.** So is its differential CPU harness if
  it has one: it tests the interpreter you actually ship.

## A Linux program at a fixed address

A core that runs a Linux program as it is (a game's own program, with
stand-ins for its libraries, as chimera-core-openraven does) must put it
where it was linked: a 64-bit program usually at 0x400000, a 32-bit one at
0x8048000. The sandbox's memory starts where the core's image does, so the
core links itself low (`-Wl,-Ttext-segment=<base>`, or a section of its own
with `--section-start` for the program's room). miniBox allows it since
2026-12-07 (its `docs/MACHINE-SPEC.md`, "Memory below 4 GiB"): below 4 GiB the
memory starts on a 64 KiB boundary, x86-64 cores only, and it may not cover
0x7ffe0000-0x7fff0000, where Windows keeps a page of its own in every
process. A core whose program is at 0x400000 therefore has about 2 GiB in
all, layout included; check-wbx.sh refuses an image that starts off the
rule, and the host refuses a layout that crosses the page.

Such a core runs on Linux. On Windows the range must also be free in
Chimera's process when the project opens; when it is not, Chimera says what
holds it and offers to start again with it kept from its first moment
([fixed-addresses.md](fixed-addresses.md)). macOS cannot give it at all.
Leave the systems it cannot run on out of `runsOn`. A program built with
the red zone, as every program built for Linux is, needs `"readsDeadStack":
true` for Windows (see Savestates above).

## What the package declares

- **`waterbox.config`** - the machine: name, system id, video (buffer capacity
  and the live size the core reports per frame), audio, vsync as a rational,
  the memory layout, the button list, settings, firmware. A package with no
  vsync (or a zero in it) runs at 60/1. A picture larger than the declared
  buffer is cropped to it, and said once on stderr: declare the largest the
  core can draw. It is room, not a buffer held (2026-10-19): the engine and
  the window keep as much as the largest picture the core has drawn, so a
  core with an internal resolution (DuckStation's 16x, 12288x9216) costs a
  session at 1x nothing for it. That needs `GetVideoWidth`/`GetVideoHeight`:
  without them the declared size is the picture. The engine refuses a package whose sizes are outside what it
  can hold (2026-10-18): width and height 1 to 16384 (the virtual size too),
  `audio.samplesPerFrame` 0 to 1048576, `audio.channels` 1 or 2.
- **The sound's rate is the chip's.** `audio.rate` is the rate the core mixes
  at, and Chimera converts it to the 44100 Hz it plays and encodes at (the
  engine's `ce_session_sound`; `ce_session_audio` stays the core's own). In a package of several machines, one whose
  chip runs at another rate states its own: `"audioRate": 64000` in its entry
  of `machines` (issue 226). Check it by counting: the samples a run produces
  over its frames must be the rate over the frame rate.
- **Every text a person reads is a key** of the package's language tables,
  `waterbox/languages/<code>.json` copied into the package as
  `languages/<code>.json`, one for every language Chimera has (owner,
  2026-10-28). That covers the declarations' names, descriptions and labels
  and what the code returns: the load error, a suggestion's note, an
  import's notes and refusal, the game's settings, its properties'
  descriptions. A key's arguments follow it after a 0x1F byte. How, and what
  stays a name: [translations.md](translations.md), "A core's texts".
  `tools/check-core-texts.py <core checkout>` checks the code's keys
  against the English table.
- **Descriptions are written in plain language** (issue 241). A user reads
  the `description` of a setting, a firmware entry and a machine preset, and
  the `help` of a file slot, in Chimera's windows. Write short sentences,
  use no project term without saying what it means, and say the same fact
  the same way every time: "It is part of the machine, so a movie needs the
  same value." or "It changes the picture only.".
- **What things are called is yours to say.** Chimera keeps no table of
  systems or of controls; a package that says nothing is shown by its ids.
  - `"systemNames": { "PSV": "PlayStation Vita" }` at the top - the name of
    every system id the package answers to (its own and each machine's).
    The same names go in the core's row of `official-cores.json`, which
    Chimera does not read: it is what CI and the documentation go by.
  - `"mnemonics": { "Select": "s" }` in each input declaration (the
    package's, and each machine's) - the one character a button writes into
    a movie's text and heads its input column with. Keyed by the button's
    whole name, or by its name without the player ("P2 Up" is found under
    "Up"). One printable ASCII character, never `.` or `|`. Declare one for
    every button: a button left out gets the rule's guess (the first letter
    of its last word), which is how two columns of one pad come to share a
    letter. An entry is read by position, so a letter may change without
    harming a movie made before.
  - `"headers": { "Keyboard CAPS SHIFT": "CS" }` beside the mnemonics, for a
    machine whose buttons one character cannot tell apart - a keyboard. It
    is what heads the button's column in TAStudio and fills its pressed
    cells; the movie's text still carries the mnemonic and nothing else.
    Keyed as a mnemonic is. One to eight printable characters, counted as
    characters and not bytes, so a symbol such as the PlayStation's triangle
    (U+25B3) is one (owner, 2026-11-17, issue 607). Any script or symbol is
    welcome; control characters, spaces of any width, invisible marks and
    text that is not valid UTF-8 are refused. No space at either end, and not
    the header of another column of the same player. A button given none is
    headed by its letter, so a pad needs none of this. The movie's text
    still carries the ASCII mnemonic, so a header may change without harming
    a movie. Pick symbols a common font has (Geometric Shapes, Dingbats):
    Chimera draws with the system's font and its fallback fonts.
  - `"header": "LX"` on each axis - its column's header, five characters at
    most.
  - `"players": [ ["P1 Up", "P1 A"], ["P2 Up", "P2 A"] ]` in each input
    declaration - whose each control is: the first list is player 1's
    controls, the next player 2's, and any control in no list is the
    console's (owner, 2026-10-28). It decides the `|` groups of a movie
    entry (the console's first, then each player's), the thick lines
    between players in TAStudio's piano roll, and the tabs of Config >
    Controllers. Axes are named here as buttons are. A package that
    declares none keeps the old rule: the `P<n> ` in front of a name, else
    the console. Declaring it differently from the names changes the groups
    new movies are written with; a movie made before is still read by the
    columns its own header names.
  - `"tastudioColumns": ["Key ESC", "Key RETURN", "Reset"]` in an input
    declaration (the package's, and each machine's) - the controls
    TAStudio's piano roll shows when a project has no piano roll of its own
    yet; every other button and axis starts hidden, and a person shows it
    from the Columns menu (owner, 2026-11-07, issue 544). Without it,
    Chimera's rule decides: it hides power, reset, disk and tape controls
    and every control whose name starts with `Key `, which on a computer
    hides nearly every key a game uses. A project's saved piano roll wins
    over both. The contract tests refuse a name that is not one of that
    input's buttons or axes.
  - `"picture": "pictures/pad.png"` in an input declaration (the package's,
    and each machine's) - a PNG of the controller inside the package, shown
    beside the bindings in Config > Controls (issue 338). Draw it yourself or
    take one that is free to redistribute, and name its file in a component
    of `package-licenses.json` with its licence and source; the contract
    tests refuse a picture that is missing, not a PNG, or unlicensed.
  - `"media": [ ... ]` - what a disc of yours needs that a plain image does
    not have, for Tools > Media Maker: `{ "id", "label", "format":
    "iso9660", "when": { "rootFile": "PS3_DISC.SFB" }, "systemArea": [ {
    "at": 0, "u32be": 1 }, { "at": 12, "u32be": "lastSector" } ] }`. The
    recipe is offered when the folder has the root file; the engine writes
    the patches into the image's system area.
- **Analog controls, and which way they go.** An analog control is one of
  the input's `"axes"` in `waterbox.config`:
  `{"name": "P1 Forward Speed", "min": -128, "max": 127, "neutral": 0, "header": "Fwd"}`.
  The core is given a whole number from `min` to `max` each frame, and
  `neutral` when nothing moves it. Its default binding is in
  `default_keybinds.json`, under `"AllTrollersAnalog"`, the controller's
  name and the control's name:
  `{"Value": "X1 LeftThumbY Axis", "Mult": -0.4, "Deadzone": 0.1, "ButtonBindPositive": null, "ButtonBindNegative": null}`.
  Chimera does not know which way your game wants a control to go, and it
  does not turn any axis round for you: you say the way with the sign of
  `Mult`. What Chimera reads, before the binding's arithmetic, is a number
  from -10000 to 10000:
  - A game controller's stick (`X1 LeftThumbX Axis`, `X1 LeftThumbY Axis`,
    and `RightThumb` the same): X grows to the right, from -10000 full left
    to 9999 full right. **Y grows downwards**: the stick pushed up reads
    -10000 and pulled down 9999. This is how SDL, the library Chimera reads
    gamepads with, gives it, and Chimera passes it on unchanged
    (source/ui/viewmodel/src/gamepads.cpp).
  - A trigger (`X1 LeftTrigger Axis`): 0 let go, 9999 pressed fully; never
    negative.
  - A plain joystick's axis (`J1 X Axis`, `J1 Y Axis`): as the device
    reports it through SDL. Most read Y negative when pushed up too.
  - `WMouse X` and `WMouse Y`, where the pointer is over the picture: -10000
    at the left or top edge, 10000 at the right or bottom. Y grows
    downwards here as well.
  - `RMouse X` and `RMouse Y`, how far the pointer moved during the frame:
    right and down are positive; at the mouse sensitivity's 100%, 120 pixels
    is 10000, and more is no more.
  - The keys: `ButtonBindPositive` held reads as 10000 and
    `ButtonBindNegative` as -10000, in place of the axis (both held: 0).
    They go through `Mult` as the axis does.

  From that number Chimera works out the control's value
  (source/ui/viewmodel/src/bindings.cpp, `analogValue`). Write `v` for the
  number divided by 10000 (so -1 to 1), `d` for `Deadzone` and `m` for
  `Mult`:
  1. The dead zone: when `v` is between `-d` and `d`, nothing moved the
     control, and it keeps its `neutral` value. Otherwise `v` comes `d`
     closer to 0 and is divided by `1 - d`, so a full push is still 1:
     `(v - d) / (1 - d)` above, `(v + d) / (1 - d)` below.
  2. Times `m`. Controller Config shows `m` as the sensitivity, -200% to
     200% (`m` from -2 to 2); its Flip Axis turns the sign of `m`.
  3. Times the larger side of the range around the rest value,
     `max(neutral - min, max - neutral)`, plus `neutral`.
  4. Rounded to the nearest whole number, and kept from `min` to `max`.

  An example. The game's forward speed is positive when the player walks
  forward and negative walking back, from -128 to 127 with 0 at rest, and
  the left stick pushed up should walk forward. Up reads negative, so `Mult`
  is negative: `"Mult": -0.4, "Deadzone": 0.1`. Then:
  - stick fully up: `v` = -1, still -1 after the dead zone, times -0.4 is
    0.4, times 128 is 51.2: the core gets **51**, forward;
  - stick halfway up (-5000): (-0.5 + 0.1) / 0.9 = -0.444, times -0.4 is
    0.178, times 128 is 22.8: **23**;
  - stick fully down (9999): (0.9999 - 0.1) / 0.9 = 0.9999, times -0.4,
    times 128: **-51**, back;
  - stick within 1000 of the centre: the control stays at **0**.

  With `"Mult": 0.4` the same stick walks backwards when pushed up. The
  UZDoom core shipped that by mistake, for walking and for looking up and
  down (Chimera issue 748, fixed in the core's commit 8cdbc5c). Keys on such
  a control follow the same sign: with `Mult` negative, the key that walks
  forward is `ButtonBindNegative`. Check every axis, not only Y, against
  what the game's own number means (Doom's turn is positive to the left, so
  its X binding is negative too), and test each direction: hold it and see
  that the game goes the way the key for that direction goes. The UZDoom
  core's `waterbox/tests/sticks.py` does that.
- **`runsOn` is required.** In the top level of the packaged `waterbox.config`,
  declare a nonempty array of host systems, for example
  `"runsOn": ["windows-x86_64", "linux-x86_64"]`. The only accepted names are
  `windows-x86_64`, `windows-aarch64`, `linux-x86_64`, `linux-aarch64`,
  `macos-x86_64` and `macos-aarch64`. Chimera refuses a package when the array
  is missing, empty, or contains an unknown name, and opens it only on a host
  it lists. The Linux container used to build a package is not necessarily the
  host it runs on, and the package's filename does not declare its systems.
  List only what the core has been built for and is meant to run on: one
  `waterbox.config` can serve both CPUs' packages, so it names both CPUs if
  the core is built for both. Leave a system out when the core cannot run
  there (Ikemen GO has no `macos-x86_64`: its Go code reads thread-local
  variables in a way an Intel Mac cannot rewrite). If the config is generated,
  add `runsOn` to the generator, and check the `waterbox.config` inside the
  finished `.chimeraCore` archive. `publish-core.sh` refuses a package that
  lists no system for its own CPU.
- **`version` and `versionDate`** are not yours to write: `build-package.sh`
  stamps both into the packaged `waterbox.config` - the commit, and the date of
  that commit in UTC (never the build's date, which would make one commit two
  packages). The frontend shows them together wherever a version is listed.
- **`file_slots.json`** - what the wizard asks for. Think about what the
  project IS: usually the game, with the machine's ROM as firmware, because one
  ROM serves every game.
- **Firmware** is declared by the core, resolved and remembered by the
  frontend, and mounted in the guest under its ID - `fopen("sym.rom")`. A
  firmware needed only in some cases carries `requiredWhen`
  (`{"slot": "game", "extension": "blz"}`, a setting's value, `any`/`all`/`not`).
  A file the core can start without (a memory chip's contents it makes up
  when none is given) says `"required": false`: New Project and the Firmware
  window show it as optional, and nothing asks for it.
  Only the JSON value `false` makes it optional. A file needed in some
  cases and not others is a `requiredWhen` condition, not an optional file.
  An entry that pins no `sha1` (a dump every console writes differently) can
  list `nameHints`, pieces of a file name that mark it (`["7i"]`, `["nand"]`):
  when its `name` finds nothing, the one file of its `size` whose name holds a
  hint answers it, and with several the person chooses (issue 349).
  An entry that pins a `sha1` may also list `sha1s`, the hashes of other dumps
  of the same file (`"sha1s": ["DF5A0D2D..."]`), for a ROM that dumpers write
  in more than one way: a file with any of them is found and is taken as the
  core's own. `sha1` stays the one the core was tested with; the core must
  then load every listed dump correctly (ares trims a Game Boy Color boot ROM
  dumped with the cartridge header's gap).
  An item of `sha1s` may also be `{"sha1": "...", "label": "<key>"}`: a known
  dump with its name, a key of the package's tables like the entry's own
  `label` (docs/translations.md). Chimera finds it like any other, and New
  Project and the Firmware window show the name of the dump they found. An older
  Chimera skips such an item, so a file with that hash is refused there.
  An entry with `"acceptAny": true` takes any file the person gives, as long
  as it is the entry's `size` (user-decided, 2026-12-04). Use it for a BIOS
  that exists in many versions and dumps, where no list of hashes can be
  complete. Its `sha1` and `sha1s` are then the known good dumps, each of
  the entry's `size`: found by hash, taken as the core's own, and named (the
  `sha1` by the entry's `label`). Any other file of the right size is used as the person's own:
  New Project says so in one line, the project pins that file's hash so a
  movie replays with the same file, and Chimera remembers it under that hash.
  A file of another size is refused. The core must then run with whatever
  file it is given, and say plainly when it cannot. The contract tests
  require such an entry to declare its `size` and at least one known dump.
  An older Chimera ignores the key and takes only the listed dumps. An entry
  without `acceptAny` takes only its listed dumps, as before.
- **`package-licenses.json` is not optional.** Every component, its terms, its
  source link, and its licence text travel with the package; the bundle's
  LICENSES.md is computed from them, and a package that declares nothing stops
  the build. If you compile someone's code in - a whole Mesa, say - declare it.
- **A setting's `type`** decides what the settings grid lets a person enter
  and what the core reads from the `settings` file (issue 358):
  - `bool`, `string`, `float`, and `enum` (one of its `options`).
  - The whole numbers hold what their C types hold: `int` from -2147483648
    to 2147483647, `uint` from 0 to 4294967295, `long` and `ulong` 64 bits
    with and without a sign. `min` and `max` narrow any of them. Every
    digit reaches the core, past the 2^53 a JSON reader that turns numbers
    into doubles keeps. Read them with `wbx_setting_long`, and a `ulong`
    with `wbx_setting_ulong`.
  - `datetime` is a date and time in UTC. The grid shows it, and takes it
    typed, as `2000-01-01 00:00:00`. The core reads the number of seconds
    since 1970-01-01 00:00:00, a 64-bit whole number, so 2038 is no limit.
    Its `default`, `min` and `max` are written as that number. A core that
    already reads a clock as seconds in an `int` setting can change the
    type to `datetime` and nothing else: the values stay the same.
  - With no `type`, it is inferred: `enum` when there are `options`,
    otherwise from the default (a whole number past an `int` is a `long`).
    The package tests refuse a type Chimera does not know, which used to be
    taken for text.
- Settings that shape the machine are part of the reproduction contract. There
  is no such thing as a cosmetic setting here.
- **A declared default must not override an emulator's own settings for a
  game** (user-decided, 2026-12-15: the recommended answer, accepted with the
  others). Each setting that applies to the machine reaches the core on every
  start: the value the project recorded, or the declared `default` when it
  recorded none. The window records every setting it shows, at its default
  when the person changed nothing, so a core cannot tell "left alone" from
  "chose the default". Many emulators keep settings of their own for the
  games that need them: Dolphin's `GameSettings` files, Cemu's game
  profiles, PCSX2's game database, PPSSPP's `compat.ini`. A core that
  applies its declared default over such a list runs those games on a
  machine their emulator would never use for them, and nothing in the core's
  tests shows it, because the run is still the same every time. So:
  - Where the emulator has a value of its own for some games, the setting
    gets a choice that pins nothing, usually `"default"` and labelled
    something like "As Cemu decides for the game", and that choice is the
    declared default. With it the core leaves the emulator's own value in
    place, game by game. Every other choice pins its value as before, so a
    project that recorded one keeps its machine.
  - A value the core sets without declaring a setting overrides the list in
    the same way. Leave the emulator's own value in place there too, unless
    the run cannot be the same every time without the forced value, and say
    why in the code.
  - The setting's description says what the emulator does for the games on
    its list. The core logs once, at start, the value the machine got, read
    from the machine (the Dolphin core prints
    `[driver] game WR9E01 runs with mmu=0 texture_cache=512 dsp=hle`), and its test
    script boots a title whose id is on the list with the declared defaults
    and checks that line.
  - A new default moves every project that did not record the setting, so
    the commit that makes it says in its `For TASers:` line which games run
    differently and that their movies may no longer play back.
  - `SuggestSettings` (below) is the other tool: the wizard writes the
    values it returns into a new project, where the person sees them. It
    does not reach a project made without the wizard, and it leaves the
    package's default as it is, so it does not replace this rule.

  The Dolphin core (issue 820) and the Cemu core (its CPU mode) are the
  examples. The reverse also happens: an emulator may apply its list over a
  value the person chose, as DuckStation's game database does. There the
  setting's description says so, because the project then records a value
  the machine does not run with.
- A change of a setting starts the machine again with the new settings, which
  the core reads in `Init` (user-decided, 2026-12-15). Chimera no longer calls
  `GetSettingsCapacity`, `GetSettingsBuffer` or `PutSettings`, which once
  handed a change to a running core: a core that exports them keeps working,
  and a new core leaves them out. A setting's `sync` key means nothing.
- Two places to keep in step: the vsync rate in `waterbox.config` and whatever
  the guest returns from `GetVsyncNumerator`/`Denominator`.

## Optional tooling the frontend will use if you export it

Probed once after `Init`; absent exports simply mean the tool is not offered.

- **Calls during a frame: each read of the controls** (issue 344) -
  `void SetInputPollCallback(uint64_t fn)`. The engine hands over a function
  in one of miniBox's callback slots before `Init`; keep it in an
  `ECL_INVISIBLE` variable (it is the same slot address in every session and
  no savestate carries it) and call it - as
  `((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
  uintptr_t))fn)(0, 0, 0, 0, 0, 0)` - each time the machine reads its
  controls, where the core already notes the read for lag frames. A Lua
  script's `event.oninputpoll` then runs there, part way through the frame;
  a core without the export refuses it. The call costs nothing when no
  script listens: the engine returns at once. The synthetic core
  (`tests/synth/package-box/synth_wbx.c`) is the example.
- **Calls during a frame: memory the machine runs, reads or writes** (issues
  496 and 534) - four exports, all of them or none, and a fifth that is
  optional.
  - `const char *GetMemoryCallbackScopes(void)` names the address spaces the
    core can watch, its "scopes" (a CPU's bus, a kind of memory), a line each,
    its main one first.
  - `void SetMemoryCallback(uint64_t fn)` is handed a function in callback
    slot 4; keep it as the input poll's is (`ECL_INVISIBLE`).
  - `int32_t AddMemoryWatch(int32_t kind, int32_t scope, uint64_t address)`
    and `void RemoveMemoryWatch(...)`, with the same arguments, start and
    stop watching an address of a scope (`UINT64_MAX`: every address) for a
    kind of access: 0 an instruction about to run, 1 a read, 2 a write. Add
    gives 1 when the core watches it, and 0 when it cannot (a kind or scope
    it lacks, or more places than it keeps); a script that asks for it then
    gets an error. The engine adds a place once however many scripts watch
    it, and removes it when the last one stops. Keep what is watched in
    `ECL_INVISIBLE` memory too, so a load leaves it as it is.
  - `int32_t GetMemoryCallbackReplaceable(void)`, optional: the kinds of
    access whose value a script may change, bit `1 << kind` each (2 reads, 4
    writes, 6 both). Without it, or with 0, the core only reports.
  - `const uint64_t *GetMemoryCallbackPc(void)`, optional (issue 571): the
    address of a `uint64_t` in the core's memory that holds, at each call,
    the address of the instruction making the access (for an instruction,
    its own), in the address space the core's traces and registers use.
    Keep it `ECL_INVISIBLE`. The MCP server's `trace_memory` then says which
    instruction wrote a value; registers read during the call may already
    be past it. The synthetic core sets it in its step hook.

  At each watched access, call `fn(kind, scope, address, value, size,
  replacement)` through the same six-argument signature as the input poll:
  - **address**: the place the program used, in the scope's own numbering,
    as the bus sees it after any mirroring the core does. A watch on an
    address matches an access whose first byte is there; a wider access over
    it does not.
  - **value**: the number read or about to be written, as the CPU holds it
    (not as its bytes lie in memory), 0 for an instruction.
  - **size**: the access's width in bytes (1, 2, 4 or 8), 0 when the core
    does not know it. An older core passes 0.
  - **replacement**: 0 when this access's value cannot be changed (always for
    an instruction, and for a kind the core did not name in
    `GetMemoryCallbackReplaceable`). Otherwise the address of a `uint64_t` in
    the core's memory holding the value; after the call the machine goes on
    with what it holds, which a script may have changed. The engine cuts a
    new value to `size` bytes.
  - **when**: an instruction before it runs, with every register as it is
    then (the program counter and flags too, where an interpreter keeps them
    in locals: write them back first). A read once its value is fetched and
    before the CPU uses it; a write before memory changes. A core that offers
    no replacement may report a write after memory changed.
  - **order**: calls come in the order the machine makes the accesses. Say in
    the core's notes what is not covered: another processor, a DMA copy, an
    instruction fetch.

  A Lua script's `event.on_bus_exec`, `on_bus_exec_any`, `on_bus_read` and
  `on_bus_write` run there, part way through the frame, given the address,
  the value and flags made from the kind and size; a core without the
  exports refuses them. A function there may read and write memory, but
  cannot advance, save or load a state, or close the core: Chimera refuses
  that with an error. Look for a watched place only while something is
  watched, since every access pays for the look. A core whose CPU recompiles
  the game's code can watch only what its recompiler lets it reach; offering
  reads and writes without instructions is fine. The synthetic core is the
  example (`tests/synth/package-box/synth_wbx.c`: scopes Code and RAM, sizes,
  reads and writes changeable).
- **A core's own windows** (issue 610, user-decided 2026-11-17) - a core may
  add windows of its own to Chimera's: a debugger, a memory map, a sprite
  list, anything. Chimera knows nothing of what they are for. Their design is
  QML in the package, and the core itself is their view model, as each of
  Chimera's own windows is QML over a view model.
  - **The declaration**: `"windows": [{"id": "monitor", "menu":
    "window.monitor.menu", "qml": "windows/Monitor.qml"}]` in
    `waterbox.config`. `menu` is a key of the package's tables: the window's
    item in the Emulator menu (Game for a game core), shown while a project
    of the core is open. `qml` is a file under `windows/`; every file the
    window uses (other QML files, pictures) goes in that folder too. The
    package contract tests check each window has an id of its own and its
    file under `windows/`.
  - **The QML**: its root is an `Item` (Chimera puts it in a window titled
    with the core's name and the menu item). Two objects are given to it:
    `core`, the view model (`core.<property>` to read, an assignment to a
    writable one to change it, `core.run("<command>", [args])`,
    `core.rows("<list>")` as a model whose roles are the list's columns,
    `core.coreError` for what the core refused), `texts`, the package's
    texts in the language in use (`texts["window.monitor.step"]`), and
    `files`, the one way to a file of the computer. It runs locked down
    (owner, 2026-11-17):
    - Its code, QML and scripts, and its pictures come only from its own
      files under `windows/`, and it may import Qt Quick, its Controls and
      Layouts (and the styles they are made of), and nothing else.
    - Neither the window nor the core ever opens a file of the computer on
      its own. Any file may be read or written, but only one the person picks
      in Chimera's own file dialog: `files.choose(purpose, mode, title,
      nameFilters, name)` asks for it (mode `"read"` to open one, `"write"` to
      save one, `name` a name to suggest, never a place). A file to save is
      offered in the core's own folder of Output (`output/<core id>`, issue
      717), and in `name` Chimera fills in `{game}` (the game's file name
      without its kind, else the project's name) and `{date}` (the date and
      time as a screenshot has them, `2026-12-02 14.05.33`); any other text
      is kept as it is, and a Chimera from before 2026-12-02 shows the braces
      as they are (issue 716). Chimera opens the
      file picked and gives it to the core, not to the QML (see "file"
      below); `files` then says `chosen(purpose, name)` with the file's own
      name, or `cancelled(purpose)`.
    - It reaches nothing over the network: every request by address
      (XMLHttpRequest, an `Image` or `Loader` with a web address, a link for
      the browser) goes nowhere.
    - A module that reads or writes files on its own (`QtQuick.Dialogs`,
      `QtQuick.LocalStorage`, `QtCore`, `Qt.labs`) does not load.

    Chimera says on standard error what it refused.
  - **The view model**, two exports, both or neither:
    `uintptr_t WindowRequestBuffer(int32_t size)` gives the address of a
    buffer in the core's memory that can take a request of `size` bytes (0
    when none that big), and `uintptr_t WindowRequest(int32_t length)` reads
    the request written there and returns the address of its answer, a JSON
    text ending in a zero byte, kept until the next call. The requests are
    JSON objects with `"op"` and `"window"` (the id):
    - `describe`, once when the window opens: answer `{"properties":
      [{"name": "pc"}, {"name": "stopAt", "writable": true}], "commands":
      [{"name": "step"}], "lists": [{"name": "ram", "columns": ["address",
      "value"]}]}`. `help` may be given for each.
    - `get`, after every frame run, after every change or command, and at
      every wait while the core holds its frame: answer `{"properties":
      {"pc": 4660, ...}, "lists": {"ram": [["00", "7F"], ...]}}`. Numbers,
      strings, true and false are given to the QML as they are; an array or
      an object as its JSON text.
    - `set` (`"name"`, `"value"`) and `run` (`"command"`, `"args"`): answer
      `{}`, or `{"error": "<key>"}` for one the core refuses.
    - `opened` and `closed`, as the window opens and closes: answer `{}`.
    - `file` (`"purpose"`, `"mode"` `read` or `write`, `"file"`, `"name"`): a
      file the person picked in Chimera's dialog for the window's
      `files.choose`. It is open in the sandbox under the name `"file"` gives
      (`window-file`) for this request only: read it, or write it (it starts
      empty, and what is written goes to the disk), with the C library's own
      calls, before answering. A file written is put where the person picked
      only when the answer has no `"error"`: answer with one when the file
      was not written whole, and nothing is left there (a file that was
      there before stays as it was). `"name"` is the file's own name, for the
      window to show; where it is, the core is never told.

    Every string in an answer that is a key of the package's tables is put
    into the language in use, as the core's other answers are; arguments
    follow a key after 0x1F bytes. Keep what the windows hold (a stop place,
    a list of breakpoints, the request buffer) in `ECL_INVISIBLE` memory: a
    savestate does not carry it, and loading one leaves the windows as they
    were.
  - **Holding the frame** - `void SetStopCallback(uint64_t fn)` is handed a
    function in callback slot 5. Part way through a frame (at a breakpoint of
    the core's own, or after one instruction for its Step), the core calls it
    as `((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
    uintptr_t, uintptr_t))fn)(0, 0, 0, 0, 0, 0)` in a loop, until its own
    window's command lets it go on:

    ```c
    holding = 1;
    while (holding)
        if (stop(0, 0, 0, 0, 0, 0) != 0) holding = 0; /* Chimera: go on */
    ```

    Each call does one thing a window asked (the core's `WindowRequest` is
    called then, inside the frame, so a "continue" command can clear
    `holding`) or a reading of the machine Chimera's own windows make (CPU
    Registers, the Hex Editor), and returns 0. It returns 1 when the frame
    must go on to its end: the project is closing, or Chimera is replaying
    frames (a seek, a rewind, frames played aside), where nothing is held.
    After a 1, every call in that frame returns 1 at once. While held, no
    frame runs and no state is saved or loaded (the engine refuses both),
    the frame watchdog does not count the wait, and Chimera's status bar says
    the core holds the frame.
  - **miniBox's ready-made windows.** Chimera has no tool of its own for a
    core (owner, 2026-11-17): Export Save Data, CPU Registers, the Trace
    Logger and the Surface Viewer are the core's own windows. miniBox's guest
    kit has them ready, built on exports a core may already have:
    `waterbox_windows.h` answers Chimera's requests for them (and for the
    core's own windows, added with `wbx_windows_add`), and
    `source/guest/windows/add-windows.py` puts their QML and texts in the
    package. In one C or C++ file of the core:

    ```c
    #define WBX_WINDOWS_IMPLEMENTATION
    #include <waterbox_windows.h>
    ```

    and, in `build-package.sh`, once `core.wbx`, `waterbox.config` and
    `languages/` are staged:

    ```sh
    python3 "$mb/source/guest/windows/add-windows.py" "$staging"
    ```

    It reads the core.wbx and adds the windows its exports allow: Export
    Save Data (`GetSaveDataFile*`, or `ReadSaveDataFile` with
    `GetSaveDataScratch`), CPU Registers (`GetRegister*`, `SetRegisterValue`
    to set one), the Trace Logger (`TraceSetEnabled`, `TraceGetLineCount`,
    `TraceGetBuffer`, `TraceClear`; it logs live to a file the person picks
    once, which Chimera hands to the core again after every frame) and the
    Surface Viewer (`GetSurface*`, `RenderSurface`; the picture is drawn by
    Chimera's picture item). The kit keeps its state in invisible memory.
    Export Save Data takes files of any size (issue 788): a size or place
    in the zip past 4 GiB goes in its zip64 fields (the zip format's
    extension for big files). A `ReadSaveDataFile` that gives nothing
    before a file's end fails the export, and no file is left where the
    person picked. Its exports are found through weak references (`weakref`), so the
    core's own definitions stay global, as the host needs them.
  - The synthetic core is the example: its window "monitor"
    (`tests/synth/package-box/windows/Monitor.qml` and the `WindowRequest`
    code in `synth_wbx.c`) shows the registers, the instruction running and
    the first bytes of RAM, and holds the frame at an instruction until Step
    or Continue.
- **A core's own Lua functions** (issue 711, user-decided 2026-12-02) - a
  core may give Lua scripts functions of its own, for what Chimera's
  libraries cannot know: Azahar reads memory the way the game sees it, at its
  virtual addresses. Scripts call them as `core.<name>(...)`. Chimera knows
  nothing of what any of them does; it checks each call and each answer
  against the declaration and passes values back and forth.
  - **The declaration**, in `waterbox.config`:

    ```json
    "luaFunctions": [{
      "name": "read_virtual", "help": "fn.read_virtual",
      "args": [{"name": "address", "type": "int", "help": "fn.read_virtual.address"},
               {"name": "length", "type": "int", "help": "fn.read_virtual.length"}],
      "returns": [{"name": "bytes", "type": "bytes", "help": "fn.read_virtual.bytes", "optional": true}],
      "writes": false, "example": [1048576, 16]
    }]
    ```

    A name is one a script can call: letters, digits and `_`, not starting
    with a digit or `__`, not a Lua keyword, at most 64 characters, once in
    the package. The types are `int` (a 64-bit whole number), `number` (a
    double), `bool`, `text` (UTF-8) and `bytes` (any bytes; a Lua string).
    There are no tables (user-decided, 2026-12-02). At most 16 arguments and
    16 values returned. An argument marked `optional` may be left out, and
    only the last ones may be; a value returned marked `optional` may be nil.
    Every `help` is a key of the package's tables, so it is in all 26
    languages: the Lua Functions List and the MCP server's `lua_functions`
    show it under the library `core`. `writes` says the function changes the
    machine (see below). `example` is arguments a checker may call it with,
    bytes written as hex pairs (`"00ff"`). The package tests refuse a
    declaration with any of this wrong, and Chimera leaves such a function
    out and says why on standard error.
  - **The core's side**: two exports, both or neither.
    `uintptr_t FunctionRequestBuffer(int32_t size)` gives where to write a
    request of `size` bytes (0 when it has no room that big), and
    `uintptr_t FunctionRequest(int32_t length)` reads the request written
    there and returns the address of its answer, kept until the next call.
    miniBox's guest kit has both, in `waterbox_functions.h`; in one C or C++
    file of the core:

    ```c
    #define WBX_FUNCTIONS_IMPLEMENTATION
    #include <waterbox_functions.h>

    static int read_virtual(wbx_fn_call *c)
    {
        const int64_t at = wbx_fn_int(c, 0), n = wbx_fn_int(c, 1);
        uint8_t *out = wbx_fn_put_space(c, (uint32_t)n);   /* the bytes, filled in place */
        if (!out) return 0;                                /* too big: Chimera says so */
        if (!copy_from_game(at, out, n)) return wbx_fn_refuse(c, "fn.read_virtual.unmapped");
        return 0;
    }
    /* in Init */
    wbx_functions_add("read_virtual", read_virtual);
    ```

    The values returned are written in the declared order; a refusal is a
    key of the package's tables, its arguments after 0x1F bytes, which
    Chimera raises in the script in the language in use. The kit's buffers
    take a request of 64 KiB and an answer of 1 MiB; define
    `WBX_FUNCTIONS_IN` or `WBX_FUNCTIONS_OUT` before the include for more
    (Chimera takes a request of 1 MiB and an answer of 16 MiB at most). The
    format itself is in the header's comment.
  - **A function that only reads** (`writes` false, the default) must leave
    the machine exactly as it was: a state saved before the call and one
    saved after are the same, byte for byte. Keep everything it uses in
    invisible memory (the kit does), allocate nothing on the core's heap, and
    flush no cache into the machine's memory. Its answer must depend on the
    machine and its arguments alone: a cache it keeps in invisible memory is
    dropped in `StateLoaded`. Check it with
    `chimera-run --project <p> <package> --check-functions`, which calls
    every function with its `example` where the run ends and compares the
    states.
  - **A function that changes the machine** (`writes` true) is a change
    outside the movie, as a memory write from a script is: the states stored
    after the frame it is called on are dropped, and the movie does not
    replay it.
  - **When it is called**: between frames only, on the machine's thread.
    Part way through a frame - a script's memory or input event, or a frame
    the core holds - a call is refused (user-decided, 2026-12-02). A call is
    watched as a frame is: one that does not come back within the frame's
    time limit (20 s, `CHIMERA_FRAME_TIMEOUT_MS`) is stopped, and the core is
    stopped with it, as after a frame that never ends.
  - The synthetic core is the example (`tests/synth/package-box/synth_wbx.c`
    and its `waterbox.config`): a read, a write, one value of each type, a
    refusal, and functions that misbehave for the tests.
- **Registers** - `int32_t GetRegisterCount(void)`, `const char
  *GetRegisterName(int32_t)` and `int64_t GetRegisterValue(int32_t)`, with
  `GetRegisterBits` and `SetRegisterValue` optional: the core's CPU
  Registers window (miniBox's ready-made one, below), Lua's `emu.getregister`
  and the MCP server's `registers`. And
  optionally (issue 571) `const char *GetRegisterRoles(void)`, a line each,
  `role register [segment [base]]`: which register is the program counter
  (`pc`), the stack pointer (`sp`) and the flags (`flags`), by the names
  `GetRegisterName` gives; on a segmented processor the segment register
  paired with it, and a register holding that segment's linear base, so the
  linear address is base plus value without Chimera knowing the processor's
  rule (give the base as a register the core works out, real mode or not).
  `pc EIP CS CSBASE` is a line of a PC-98's. An agent and a script then ask
  for "pc" on any core that says. The synthetic core says `pc PC`.
- **Memory domains** - a pointer and a size, published once. The memory tools
  read a domain through a second view of the core's memory that never faults,
  so a core that watches pages by protecting them (`GuestFaultHandler`, as
  RPCS3's texture cache does) is not told of a tool's read; a tool's write
  goes through the core's own pointer, and is. If the machine's
  memory is not a block (paged, per-chunk, or not allocated until the game
  runs), export a **bus** instead: `GetBusCount/Name/Size/Writable`,
  `PeekBus`, `PokeBus`, resolved per access. Cache one page of translation,
  and export `ReadBus` as well: `const uint8_t *ReadBus(int32_t bus, int64_t
  addr, int32_t len)` fills up to 64 KiB at once and answers a pointer to it,
  in an `ECL_INVISIBLE` buffer so what a tool read is no part of a savestate.
  RAM Search reads the whole bus, and without it every byte is a call into the
  sandbox: EKA2L1's 64 MB bus took 3 s a search that way and 0.2 s with it
  (chimera#180). A core without it still works; the engine peeks for it.
  The memory tools and scripts list a bus as a domain, after the domains
  (chimera#456): RAM Search, RAM Watch, the Hex Editor, freezes and Lua's
  memory library read it through `ReadBus` or `PeekBus` and write it through
  `PokeBus`. A bus with the name of one of your domains is left out of that
  list.
  **A bus that is mostly nothing says what is live**: a bus's size is read
  once, so one over a heap arena is a gigabyte whatever is mapped in it, and a
  RAM search pays for every byte. Export `const int64_t *GetBusRanges(int32_t
  bus)` - (address, length) pairs in an `ECL_INVISIBLE` buffer, ended by a pair
  of length 0, null for a bus you have no word on - and a search covers those
  ranges alone, as they were when it started (chimera#218). Reads and pokes
  are unchanged: an address outside them still reads as you read it.
- **A domain that is only a mailbox** - somewhere you copy a value a game
  property points at, because it has no one place in the machine - is marked
  with `int32_t GetMemoryDomainHidden(int32_t index)`. Properties read and
  write through it; no memory tool lists it. Keep its bytes in memory that is
  in no state, like every answer to a tool. The same export hides **a block a
  bus already shows**: ares publishes the Nintendo 64's memory as blocks in
  its own storage order, for its tests, and as buses in the console's order,
  under the same names; listing both put RDRAM in the lists twice, with the
  two disagreeing on every value wider than a byte (chimera#288). Hide the
  copy a person should not search, and list the buses in the order a person
  wants them, the main memory first: a tool opens on the first one.
- **Which stack a tool's call runs on.** Every export the host calls - a
  frame, and everything asked between frames - runs on the guest's one main
  stack, from its top (miniBox, docs/MACHINE-SPEC.md: both guest stacks are
  invisible, in no savestate, and never cleared). So what a call leaves below
  the stack pointer is there for the next call to find, and it is NOT what was
  there when a state was saved. A machine must never depend on it. If the code
  you wrap reads stack it did not write - a binary blob can - give every
  host-called export a stack of your own in invisible memory, or the run in
  which a tool asked something is not the run in which it did not.
- **Drives** - `GetDriveCount/Name/Light`: one entry per medium the PROJECT
  put in the machine, lit on a frame it was read or written. Report none rather
  than a light that can never come on. **If a drive swaps between images, say
  what it holds**: `GetDriveMediaCount/Name/Selected/Inserted`, all four. The
  status bar then shows which image is in the drive and, when it is another
  one, which the selector is on. SELECTED and INSERTED are separate because
  machines keep them separate - a changer whose Next moves a selector and whose
  Swap inserts is, in between, reading one disc and pointing at another - and
  Inserted is -1 for an empty drive. A core whose swap is one step returns the
  same index for both. Keep both in guest memory like any other machine state:
  a rewind has to take them back.
- **`StateLoaded()`** - told after every load of the machine: a savestate, a
  branch file, a greenzone restore (anchor and deltas applied), with the
  machine stopped and before it runs again. For a core that keeps something
  DERIVED from guest memory in memory a state does not carry (`alloc_invisible`)
  and has to throw it away when what it was derived from is replaced. xemu's
  translated-code cache is the case: 215 MB of every state was TCG output
  that any restore can regenerate, so the buffer is invisible and this export
  flushes it. Nothing a state needs may live there - only what the machine can
  rebuild from its own memory - or a state loaded in another session runs on
  a cache of the wrong machine. What it writes to memory a state carries
  while doing so (the QEMU core frees and allocates in its heap as it throws
  its code away) is part of the machine from then on: the engine marks the
  next frame's delta before it calls this, so those writes are stored with
  the frames that follow (issue 759).
- **`StateSaving()`** - the other end: told before every state the engine
  takes of the machine - a greenzone capture, a savestate, a branch's state
  file - with the machine stopped between frames, and not for a frame the
  history decides not to store. A core that dies in it gets no state taken:
  the capture stores nothing and the save fails with the core's reason. For a core part of whose machine is somewhere
  a state does not reach until it is brought back. xemu is the case: its GPU
  draws into surfaces that live in the driver, and writes one into the
  console's RAM only when the processor reads it, so a state taken without
  this held the RAM of a machine whose screen was elsewhere and a load lost
  what had been drawn (chimera#190). What the export writes is in the state
  that follows, and in the delta. It may draw on the GPU bridge to do it; the
  engine gives the context back afterwards as it does after a frame. It must
  leave the machine one the guest cannot tell apart from the one it would
  have been untold - whether a state is taken is the frontend's business,
  and a movie has to play the same with a greenzone and without.
  `CHIMERA_NO_STATE_SAVING=1` leaves every core untold, for measuring.
- **`SuggestSettings()`** - what the core would choose for a game before one
  boots, declared with `"suggestSettings": true` in `waterbox.config` so the
  frontend never loads a core that has nothing to say. It is called INSTEAD of
  `Init`, on exactly the mounts a run would have, of the project the New
  Project window has made so far (`ce_project_suggest_settings`;
  `chimera-run --project <p> <package> --suggest` asks it from a shell), and
  returns a JSON object: `{"values": {setting: value, ...}, "note": "..."}`.
  The new-project wizard asks when it reaches the settings page, puts the
  values into the settings the way a preset is applied, and shows the note
  above the grid - so the note must say where the values come from, or that
  the game was not found. The RPCS3 core answers from the RPCS3 wiki's per-game
  recommendations it carries; its note names the page, the compatibility
  status and the licence. Read the files, answer, return: nothing that boots,
  and nothing a later `Init` would find changed. **What is mounted when you
  are asked**: the game, the other files picked for the project under their
  names, the slot map (`slots`), the track files of every `.cue` among them,
  and the settings chosen so far - the machine among them, in a package of
  several. So a disc can be read: the Mednafen core reads a Saturn disc's
  region to say which BIOS it needs. Firmware is not mounted then (the
  wizard asks before it is chosen).
- **`RunTool()`** - the core's own tools, declared under `"tools"` in
  `waterbox.config` (docs/project.md, "A core's own tools"): each is an item
  of the window's Tools > Core-Specific Tools, offered whether a project is
  open or not, a job whose result is files. It is called
  INSTEAD of `Init`, with no game, in a process of its own
  (`ce_package_run_tool`; `chimera-run --run-tool <id> <package> --input
  <name>=<path> --output <name>=<path>` runs one from a shell). The file
  `tool` says which tool and which options, and the name each picked file
  had; each input is mounted under its name, and each output is a writable
  file the core opens and writes, which goes straight to the disk. No game
  is mounted, not even an empty `rom`: name the files anything but `tool`
  and `settings`. Return
  `{"done": "<key>"}` or `{"refused": "<key>"}`, keys of the package's tables
  with their arguments after 0x1F. Close what you write before returning.
  The Eden core's Decompress NSZ is one; the DSDA core's demo import, which
  writes a project, is another. An output declared `"project": true` is
  written as two files, `<name>.json` (a project's `project.json`, its
  `inputs` holding `columns` only) and `<name>.input` (one frame's input a
  line), which Chimera makes into the project's zip (docs/project.md).
- **`GetGameSettings()`** - the settings THIS GAME has beyond the package's
  declaration, for a core whose games carry their own (an arcade game's dip
  switches differ game to game, so they cannot be declared once per package).
  A JSON array of declarations in `waterbox.config`'s own setting format,
  read once after `Init`; the settings grid of a loaded project shows them
  after the package's. The same array returned from `SuggestSettings` under
  `"settings"` puts them in the new-project wizard before any machine runs,
  and a different game takes them away again. Their values are ordinary
  settings: mounted for `Init`, recorded in the project, cited by a movie. A
  declaration may not reuse a package setting's name - it is dropped. The
  FBNeo core names its switches `dip.<group>`.
- **The firmware THIS GAME needs** - for a core of thousands of games whose
  other files depend on the game (an arcade game's BIOS set, its parent's set,
  the sets of the devices its board has), which cannot be declared once per
  package. Declare `"gameFirmware": true` in `waterbox.config` beside
  `"suggestSettings": true`, and return the declarations from
  `SuggestSettings` under `"firmware"`: an array in `waterbox.config`'s own
  firmware format (`id`, `display`, `description`, `name`, and `requiredWhen`
  where an entry is needed with some settings only - a BIOS set that the
  game's own file already holds for the default BIOS and not for another).
  The new-project wizard asks for them on its firmware page with the
  package's own, and a load asks the core again before it builds the
  machine, so a game opened with no project is completed from the firmware
  the person has already given. A file is mounted under its id, so make the
  id the name the emulator looks for. Three rules: the answer must not depend
  on whether the firmware is already mounted (the wizard asks before it is,
  a load asks after); an id the package declares is the package's; and
  firmware is read into memory, so a disc image is a slot's file, never
  firmware. The MAME core is the example (`mame_game_firmware`).
- **`GetButtonLabel(index)` / `GetAxisLabel(index)`** - what THIS GAME calls
  a control: "Weak Punch" for the control the package declares as "P1 Button
  1". The declared name stays the control's identity - a movie's column, a
  key binding and a script go by it, so it cannot change from game to game -
  and the label is shown beside it: in the hover text of the control's
  TAStudio column and after its name in the key configuration. Asked once
  after `Init`, with the control's index in the declaration; return `""` for
  a control the game has no word of its own for. Leave the player out
  ("Attack", not "P1 Attack"): the name beside it already says which
  player's.
- Registers, trace, core-rendered surfaces, save-data export, turbo
  (`SetRenderingEnabled`). **Turbo means "skip what is pure OUTPUT", not "skip
  the renderer".** If the export can only be implemented by skipping drawing -
  which is the case for a renderer whose picture lives on a GPU outside the
  sandbox, because what it draws persists there and a frame skipped is a
  picture lost - then declare `video.drawEveryFrame` and let it skip the
  readback alone. docs/gpu-bridge.md has the measurements. The picture handed
  out and the switch belong in `ECL_INVISIBLE` memory (see "Savestates").
- **`video.glProfile`** - `"compatibility"` for a renderer written for the
  old OpenGL (immediate mode, the matrix stacks, fixed-function lighting,
  display lists, the assembly shader programs): the GPU bridge then makes a
  context of the compatibility profile, 2.1 or later, instead of the core
  profile, 3.3 or later, which is what a core gets by default (`"core"`).
  The core's glad must be generated with the compatibility profile for the
  old entry points to have wrappers. docs/gpu-bridge.md, "The compatibility
  profile".
- **`video.rebuildOnStateLoad`** - `false` for an OpenGL renderer that keeps
  its picture in its GL objects and must keep them, and its context, across
  a load in the same session. Absent means `true`: after every load the
  bridge gives the core a fresh context and the core makes its objects again.
  It is for OpenGL renderers only (user-decided, 2026-12-15): the Vulkan
  bridge makes a new device after every load whatever the package says, so a
  Vulkan renderer must make its objects again after every load. No core
  declares it today. docs/gpu-bridge.md, "...unless the core says otherwise".

## Publishing it

Chimera ships no cores, builds none and downloads none: a core is a repository
that publishes itself, and a user downloads its package and puts it in the
cores folder (docs/core-manager.md). Joining the official set is therefore four
things:

1. Push the core repository (`ToolAssisted-run/chimera-core-<name>`, branch
   `main`).
2. Give it a `chimera.yml` that gates the package on a public runner and
   uploads it as an artifact named `<name>-${{ github.sha }}`. **This is the
   part to think about**, and it is a content problem before it is a CI
   problem: a gate needing a BIOS or a commercial rom cannot run there, so what
   CI proves has to be designed around what may be distributed. The published
   cores split three ways, and it is worth checking which one you are in before
   assuming the worst:

   - **the machine is its own content** - DOSBox-X boots to a DOS prompt with
     no disk and its gate builds the disks it needs, so the whole gate runs;
   - **upstream ships a test suite** - Ruffle's own `tests/tests/swfs` are
     vendored and free, so the whole gate runs against those;
   - **nothing may be distributed** - an Xbox has no HLE bios, so xemu's CI
     proves both flavors build and the guest is sandbox-clean, and nothing
     more. That is a small claim, honestly made, and still catches most of what
     breaks.

   Whichever it is, run **Chimera's contract tests against the package** with
   `CHIMERA_CORES_DIR` pointing at it: readable, ABI supported, becomes a
   factory, binds only declared buttons, stamps a version. It costs seconds and
   needs no content at all.
3. Add the `publish` job and a daily `schedule:` trigger, which is three lines
   calling `ToolAssisted-run/chimera/.github/workflows/publish-core.yml@main` -
   see any wired core, or docs/core-manager.md.
4. A row in Chimera's `official-cores.json` (which CI fetches published
   packages by; the frontend does not read it) and in the README's table of
   cores, which is where a user finds the core: its name linked to the
   repository's main page, and the systems it runs beside it.

**The publish job runs `./waterbox/build-package.sh -r <chimera>` in a fresh
recursive checkout, and nothing else.** Two consequences, both of which have
cost a red release:

- **Everything the package needs, that script must build.** A dependency you
  built by hand on your machine a month ago does not exist on a runner. The PS3
  core's LLVM was like this: the package failed in four tenths of a second with
  "Can't find LLVM libraries", on every release, for weeks.
- **No absolute paths anywhere.** A guest toolchain file with
  `-I/home/<you>/chimera-core-<name>/waterbox` in it works on your machine -
  from whichever clone that path names, not the one being built - and nowhere
  else. Use `${CMAKE_CURRENT_LIST_DIR}` and friends. Grep for your home
  directory before pushing.
- **Do not guess at `$HOME`.** A build step that falls back to
  `$HOME/chimera/extern/...` for the guest toolchain works on the machine
  that wrote the fallback and nowhere else; on a runner `$HOME` is not the
  checkout. Pass the miniBox path down from `build-package.sh` and stop with a
  message if the toolchain is not there.
- **The bundle sends each core's stdout to `/dev/null`.** cmake and autoconf
  write their errors there, so a build that fails for a stdout reason fails
  SILENTLY - a step that takes four tenths of a second and prints nothing is
  this, every time. Reproduce with
  `env HOME=/tmp/empty ./waterbox/build-package.sh -r <chimera> > /dev/null`.
- If a dependency takes hours (an LLVM, a Mesa), give it a cache key of its own
  in `.github/workflows/release.yml`. The broad core cache is keyed on every
  core's pin, so bumping any core throws it away.
