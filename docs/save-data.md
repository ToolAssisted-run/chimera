# Save data: the core keeps it, the user takes it out

Status: SPEC + first tenant (PPSSPP memstick). User-decided 2026-08-25.
This is the third design for "what a machine keeps" (see design-principles.md,
"Storing progress: cleared to the ground" for the two removed ones).

## The design, in one paragraph

A core that has save data (memory card files, a hard disk image, SRAM the
machine writes) keeps it **inside the guest machine**, in ordinary guest
memory. The frontend never touches it, never writes it to disc on its own,
and never learns what it means. When the user wants their progress out, they
pick `Emulator > Export Save Data...`, the core's own window (miniBox's
ready-made one, issue 610), there whenever the core exposes the capability -
no change detection, no automation, no timer: the user knows when their
progress is worth exporting. The export is the core's own enumeration of
`(relative path, bytes)`, written by the core into the file the user picks
in Chimera's dialog, as a zip. Taking the exported files
back in happens through game inputs - mounted, hash-bound files the movie
header cites - so a movie's starting save data is reproducible by hash,
exactly like its rom and firmware.

## Why in-guest storage costs nothing (the BizHawk/DOSBox lesson)

The proven recipe is BizHawk's DOSBox-X core (`waterbox/dosbox/bizhawk.cpp`):
the 2 GB hard-disk image enters as a read-only file, and guest code copies it
into a memory-backed file **before seal**. That looks wasteful until you
remember what seal means: the whole copy becomes part of the sealed baseline
snapshot, and savestates are page-granular dirty tracking against that
baseline. A savestate therefore carries only the pages the game actually
wrote since boot - dirtied sectors of the disk image, not the 2 GB - and
rewind/loadstate/TAS re-runs are correct by construction, because the save
data rolls back with the rest of the machine. miniBox has the identical
machinery (`source/host/memblock.c`, `MB_SNAP_ZERO` for untouched zero
pages), so no sandbox changes are needed: **a core that wants writable
files builds them in guest memory and declares a heap big enough**.

Consequences a core author must respect:

- Seed writable data from read-only mounts **during Init, before seal**, so
  the copy lands in the baseline, not in every savestate.
- Never keep save data host-side or in `ECL_INVISIBLE` memory: anything the
  machine can change must be captured by whole-machine savestates, or rewind
  silently corrupts it.
- Size the memory layout for the largest image the core accepts. The budget
  is declared, visible, and bounded - unbounded host-disk growth is the thing
  this design kills.

Cores whose persistent state is plain machine memory (NES SRAM and the like)
need none of this MACHINERY: their save data is already machine state, already
rewinds, and is already reachable through savestates. They still export the
group, though - user-decided 2026-08-28, revising the original "they simply do
not". Reproduction was never the question: without an export there is no way to
take a saved game off a cart, and without the import slot below no project can
start from one. What such a core exports is the memory itself (a NES cart's
battery WRAM), and what it refuses is a save for a machine that keeps none.

## The guest ABI group: savedata export

The sixth optional guest export group, probed like the other five (a missing
symbol comes back from `wbx_get_proc_addr` as address 0). All four exports
present = the capability exists; any absent = no capability.

```c
/* Snapshots the exportable file list and returns its length. The list is
 * DYNAMIC (a game creates files while it runs), so this is called at export
 * time, never cached from Init. Index results below refer to the snapshot
 * taken by the most recent call. */
ECL_EXPORT int32_t GetSaveDataFileCount(void);

/* The file's path, relative, '/'-separated, no leading '/', no "..".
 * This is the zip entry name the user sees, and the name a future game
 * input uses to put the file back. Borrowed; valid until the next
 * GetSaveDataFileCount call or guest re-entry. */
ECL_EXPORT const char *GetSaveDataFileName(int32_t index);

ECL_EXPORT int64_t GetSaveDataFileSize(int32_t index);

/* Guest pointer to the file's bytes, contiguous, size bytes long. The host
 * reads it directly (frame boundary, guest halted) - bulk data never crosses
 * as a call per byte. */
ECL_EXPORT const uint8_t *GetSaveDataFileBuffer(int32_t index);
```

Rules:

- Everything happens at a frame boundary, like everything in chimera. The
  host only calls between `FrameAdvance`s, so the guest never snapshots a
  torn mid-frame state.
- The guest decides what "save data" means: the whole memory stick, one disk
  image, a directory tree. The host applies no filter and no interpretation.
- Names are identity: export the same path a seeded input file arrived under,
  so export-then-reimport round-trips.
- Zero files is a valid answer (a memory card with nothing on it yet). The
  capability - and the menu item - exist regardless.

## The engine ABI

```c
/* nonzero when the core exports the savedata group */
int32_t ce_session_savedata_available(const ce_session *s);
/* snapshots the guest's list; names and sizes below refer to this snapshot */
int32_t ce_session_savedata_count(ce_session *s);
const char *ce_session_savedata_name(const ce_session *s, int32_t index);
int64_t ce_session_savedata_size(const ce_session *s, int32_t index);
/* copies out [offset, offset+len) of file index; returns bytes copied */
int64_t ce_session_savedata_read(ce_session *s, int32_t index, int64_t offset, uint8_t *buf, int64_t len);
```

The engine copies names and sizes out of the guest at snapshot time, and
validates every name (relative, no "..", no backslashes; an offending entry
is dropped with a warning on stderr rather than handed to a zip writer). The
ranged read is deliberate: a 2 GB disk image streams out in chunks, never
materialized whole on either side of the boundary.

`chimera-run` grows `--export-savedata <dir>` (writes the tree under dir),
which is how gates compare an export against goldens and against the native
reference build.

## The export: the core's own window (2026-11-17)

Chimera knows no core tool (owner, 2026-11-17, issue 610), so Export Save
Data is no longer Chimera's menu item: it is the core's own window, miniBox's
ready-made `kit.savedata` (`waterbox_windows.h`), offered for every core that
has the exports below and listed in the Emulator menu (`Game` for a game
core) as `Export Save Data...`. It shows the files the machine holds now;
Export... asks Chimera's own file dialog for the file to write. The dialog
opens in the core's own folder of Output, `output/<core id>`, made for it,
as screenshots go there (issue 717). The core writes the file there itself:
always a zip of its files, one file too, each stored as it is under the
core's own name, suggested as `{game} {date}.zip`, which Chimera fills in:
"Legend of Zelda, The (U) (PRG 0) 2026-12-02 14.05.33.zip" (user-decided,
2026-12-02, issue 716). Chimera never sees a byte of it; the core never
sees a path. The earlier Chimera-side export (issue 499's names after the
game and the time, issue 500's Paths "Save data" folder) went with it.

A file of any size is exported (user-decided, 2026-12-10, issue 788): a hard
disk with a system on it is usually more than 2 GiB, and the kit refused any
file over 2 GiB before. A size, or a place in the zip, of 4 GiB - 1 or more
is written in zip64 fields (zip64 is the zip format's extension for files
and zips past 4 GiB), and only such a value, so a zip of smaller files is
byte for byte the one written before. On the computer it was measured on,
the kit writes about 470 MB a second: a disk image of 5 GiB in about 11
seconds.

The zip is written beside the file picked, as `<name>.part`, and put in its
place only when the core's answer says it was written (issue 788). An export
that fails part way - a disk image the core cannot read to its end, a full
disk - leaves no file and no `.part`, and a file of that name that was there
before stays as it was. Before, the file picked was emptied as the export
began, so a failed one left an empty or cut-short zip under the name picked.
Every file a core's window writes goes the same way (`ce_session_window_file`).

`{game}` is the game's file name without its kind (the first file's, for a
project of several), else the project's name for a project with no game
file (its title, else its file's name, else the core's: issue 705), made
fit for a file name on Windows, macOS and Linux (`/` and `|` become `+`,
`:` becomes ` -`, and `"<>\?*` are left out). `{date}` is the date and time
as a screenshot names them, `2026-12-02 14.05.33`. A name a core suggests
without them is used as it is, so every other core window keeps its own.

What each side gets: a core built against miniBox before 2026-12-02 still
writes one file as it is, under its own name, and more as a zip suggested as
`savedata.zip`, until it is rebuilt; nothing changes for it. A core rebuilt
since, in a Chimera from before 2026-12-02, suggests the name with its braces
as they are, `{game} {date}.zip`, which every system takes as a file name.

A zip given back to a save slot is opened (below), so the zip may be named
anything, and a core that takes only its own names (Opera's NVRAM.ram,
Pokket's, DuckStation's memory cards, the RSDK cores' saves) is given its
files under them.

There is no import UI here and none is planned: files go back in as game
inputs.

## A zip given to a save slot (user-decided, 2026-12-02, issue 716)

A `.zip` put in a slot whose id starts with "save" (savedata, savedata2,
save, savedgame, savestate), when the slot's formats are declared and do not
name `zip`, is opened when the machine starts: the core is given each file
in it under its own name, as files given one by one are, and the slot's list
(`wbx_slot_count`, `wbx_slot_name`) holds those names in the zip's place.
New Project takes such a zip whatever kinds the slot names, and the engine's
check of a project does too. The project records the zip itself, its name
and its hash, so it opens on any computer, and a project of plain files is
unchanged. A slot that names `zip` among its formats (PPSSPP's, RPCS3's) or
names none still gets the zip as it is.

The zip is refused, and the machine not started, with why: when it does not
read as a zip, holds no file, holds two files of one name, holds a name that
is not a plain relative one (`..`, a backslash, a leading slash, a drive), or
when its files come to more than 256 MB together (a memory card is 8 MB, and
every file is held in memory while the machine starts), or would make the
slot hold more files than its `max`. A folder's own entry in it is no file.
A name the core does not take is the core's to refuse, as for any file.

## Taking it back in (BUILT, 2026-08-28)

The descriptor this section anticipated is the project's slot declaration
(docs/project.md), so the input side is one more slot. Every core that keeps
save data declares:

```json
{ "id": "savedata", "title": "Save data", "min": 0, "max": 1,
  "formats": ["sav"], "help": "..." }
```

and seeds from it **during Init, before seal**, so the contents land in the
sealed baseline and a savestate carries only what the game wrote since. Each
file is mounted read-only and hash-bound like any input and the movie header
cites it, so a movie's starting save data is reproducible the way its rom and
firmware are.

Three rules, learned building the first six:

- **Names are identity.** A project mounts a file under its recorded name, so
  a core seeds by opening the name it EXPORTS. Export and import are the same
  list read in two directions, and a round trip is the test.
- **Refuse what will not be read.** A core that is handed save data it does
  not recognize - a name it never opens, a cart with no battery, a file the
  wrong size - fails the load and says why. A project carrying someone's
  progress that is silently ignored is worse than one that will not start.
- **Several files, or a tree, become a zip**, because that is what the export
  writes. PPSSPP unpacks one onto its memory stick; libzip reads it from
  MEMORY, since its file source wants fcntl and a sandbox does not answer.

Built for: PCSX2 (memcard1.ps2, memcard2.ps2, bios.nvm), Flycast (vmu_A1.bin,
vmu_A2.bin), Opera (NVRAM.ram), quickerNES and QuickerNesHawk (battery.sav,
and disk.sav on an FDS), RPCS3 (the user's savedata folder, as a zip:
`savedata/<save>/<file>`; 2026-09-17) and PPSSPP (the stick, as a zip;
2026-09-29, issue #161 - this line named PPSSPP from the start, but its slot
was never built until then). PPSSPP takes a second slot beside it, DLC, the
same way: a zip entry under `PSP/` goes where it says, any other is a folder
taken off a stick and goes under `PSP/SAVEDATA` (save data) or `PSP/GAME`
(DLC).

## Tenants

- **PPSSPP** (first, done): the RAM memstick (`ram-filesystem.cpp`) is
  already exactly the in-guest storage this spec requires; the group walks
  its node tree and exports every file (standard empty directories carry no
  entry). `run-wbx.c` grows `--savedata-out <dir>` and the gate compares
  native, sandbox and rerecord exports byte for byte.
- **DOSBox** (future): the BizHawk recipe ported - image seeded from its
  read-only mount pre-seal, one exported file. The 2 GB case is why
  `ce_session_savedata_read` is ranged.
- **NES cores**: not tenants. SRAM is machine state; savestates already
  carry it.
