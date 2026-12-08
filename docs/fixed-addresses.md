# A core's memory at a fixed address

A sandboxed core's memory is one block, and the block starts where the
core's image starts (miniBox's `docs/MACHINE-SPEC.md`, section 1). Most cores
are linked at 0x36f00000000, an address nothing else in a process uses.

Some cores hold a program built for a fixed address that cannot be moved: a
64-bit Linux program at 0x400000, a 32-bit one at 0x8048000. Such a core
links itself low, and its block starts there. miniBox allows it (since
2026-12-07): below 4 GiB the block starts on a 64 KiB boundary, x86-64 cores
only, and it may not cover 0x7ffe0000-0x7fff0000, where Windows keeps a page
of its own in every process. The core is made only if that whole range is
free in Chimera's process when the project opens.

- **Linux**: it is, in practice. Chimera is position independent and the
  kernel puts its libraries, heap and threads' stacks far above 4 GiB.
- **macOS**: never. macOS reserves the first 4 GiB of every 64-bit program
  (its `__PAGEZERO` segment), and miniBox refuses such a core there. Such a
  core leaves `macos-*` out of its `runsOn`. Linking Chimera with a smaller
  `__PAGEZERO` could lift this later; it is not done.
- **Windows**: most of the time. Windows may put a heap, a thread's stack or
  a driver's mapping anywhere from the bottom of the address space, so a
  range free when Chimera started may be taken when a project opens.

## What a core declares

Nothing new. The core's image says where its memory starts and
`memoryLayoutMiB` how much it needs; the sandbox works the range out from
them (miniBox `wbx_layout_range`). Chimera knows no core by name.

## What Chimera does (user-decided, 2026-12-08)

1. **It tries in place.** Before it makes such a core, the engine asks the
   sandbox whether the range can be had (`wbx_range_holders`). Free, the core
   is made as any other.
2. **Taken, it says what holds it, and offers to start again.** The project
   does not open, and the message names the range and each thing in it (a
   region, with its file or module when it has one). The window then asks:
   "Start Chimera again?" Yes starts Chimera again with the range kept from
   the new process's first moment, with the options it was started with, and
   opens the project there; this Chimera then quits. On Windows the new
   process is started suspended and the range reserved in it before any of
   its code runs; on
   Linux the new process keeps the range as its very first act. A Chimera
   started again this way is not offered it a second time: nothing loops.
3. **Kept at every start, as an option, off by default.** A person whose
   machine needs it can have Chimera keep a range from every start:
   `--keep-range <start>-<end>` on its command line, or the environment
   variable `CHIMERA_KEEP_RANGE` (ranges apart by commas). A kept range is a
   reservation of address space, not memory; it is given to a core whose
   memory falls in it and to nothing else. Not the default: something else
   in the process that wanted those addresses (some drivers ask for memory
   below 4 GiB) would not get them, in every project.

The red zone needs nothing new: a program built for Linux uses it, and a
core that runs one declares `"readsDeadStack": true`, so that on Windows the
sandbox finds its writes by comparing pages instead of by faults
(design-principles.md, "readsDeadStack").

## Where it is

- miniBox: `wbx_keep_range`, `wbx_range_holders`, `wbx_layout_range`
  (`source/host/kept.c`, and each system's part in `pal_*.c`). A block mapped
  over a kept range lets it go just before and takes it back once it is
  gone. A guest whose range is held is refused with what holds it, before
  the block is mapped (which was fatal).
- The engine: `ce_process_start` (first thing in every program's main:
  `--keep-range`, `CHIMERA_KEEP_RANGE`), `ce_open_failed_for_memory`,
  `ce_restart_keeping_memory`, `ce_can_restart_keeping_memory`,
  `ce_started_keeping_memory` (`source/engine/source/fixed_memory.cpp`).
- The view model: `restartOffered`, `restartKeepingMemory`, `declineRestart`
  (session). The window shows the question (Main.qml) and quits once the new
  Chimera has started.
- chimera-run: `--keep-range`, and `--restart-if-taken`, which starts it
  again keeping the range, waits for it and ends with its exit code.
- For the tests: `CHIMERA_HOLD_RANGE_FOR_TEST=<start>-<end>` holds a range
  as something else in the process would, after the ranges kept at the start.

## Tests

- miniBox `conformance-keep`: the range `wbx_layout_range` says is the one
  the host makes; a page held there is named and the guest refused; a kept
  range is free for the guest and for nothing else, and kept again after it;
  on Windows a reservation made already is taken over.
- Chimera `view models, held memory`: the open fails saying what holds the
  memory, the restart is offered with the options, the project and the core;
  declined, nothing starts; a start that failed says why; let go, the project
  opens.
- Chimera `kept memory`: chimera-run says what holds the memory; with
  `--restart-if-taken` it starts again, the new process keeps the range from
  its first moment, and the movie plays to the same memory as with nothing
  held; `--keep-range` given, the same; the window asks to start again.
