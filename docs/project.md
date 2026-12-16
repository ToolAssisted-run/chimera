# The Chimera project: TAS-only refocus

Decided with the user 2026-08-26. Chimera is a TAS tool, not a frontend for
casual gaming. There is exactly one use case: open a project, work in
TAStudio. Everything below follows from that.

## The entry point

Chimera's entry point is not "load core" nor "load rom": it is the project.
The GUI opens on a start screen - New Chimera Project, Open Project, recent
projects - and nothing else. Creating or opening a project leads directly
into TAStudio; TAStudio is no longer a tool among others, it is the
application. The casual paths are fully removed: no Load ROM menu, no
runtime Emulator > Core picker, no live settings dialogs. Core
development and debugging needs are covered headlessly by chimera-run,
which learns to take a project file.

## What a project is

One file (extension `.chimeraProject`) that contains literally everything
required to reproduce the work, except the data bytes themselves, which are
named by their SHA1. The file is a zip (owner, 2026-11-02) of:

- `project.json`: everything below but the input's lines - the identity,
  the files, the settings, the input's columns, markers, branches.
- `input.input`: the input, one frame a line, exactly as TAStudio's Copy
  puts frames on the clipboard (`|..|U.......|`): nothing before or after
  the lines, no quotes, no commas between them.
- `branches/<n>.input`: each branch's input the same way, numbered from 1
  in the branches' order.

A part the format does not have is refused when the project opens, saying
which. A project saved before 2026-11-02 is a single JSON file; this
Chimera refuses it with a sentence saying so and keeps no reader for it
(owner, 2026-11-02). What the project holds:

- **Core identity**: package name, version, hash - pinned at creation, and
  re-pinned by a save to the core that actually ran. Opening a project on
  another build warns and starts the greenzone empty (the cached states were
  another machine's); saving then records the build in use (its version and
  its hash, those of the package the session opened, read once when it
  opened and not again at each save, so a file put in its place meanwhile is
  not what a save names; the core's name stays), so the
  question is asked once rather than at every open (issue 614: the save did
  not do this before, and the note came back at every open). The Chimera build
  is recorded by every save from the window the same way, in the header
  `EmuVersion`, with the first build that recorded itself kept beside it
  (`OriginalEmuVersion`, written only when the project has none).
- **What the cached states are** (issue #115): `StateFormat`, the savestate
  format number the engine was on when this project was last saved from the
  window, and `StateWrittenBy`, the build that wrote them. Read at the next
  open: when the number is one this build cannot read (outside the range from
  the oldest format it reads to its own), the line that says the project
  opened says once that those states cannot be loaded and are made again by
  playing, instead of the person finding out one refused branch at a time. A
  restart of the same project does not say it again. The engine still checks
  every state file for itself - this is the same news, said earlier and about
  the whole cache (docs/state-manager.md, "The savestate format number"). A
  project saved before these headers were written again (2026-12-15), one made
  by `chimera-run --new-project` and not yet saved from the window, and one
  whose number does not read, say nothing: silence is not a disagreement, and
  the project is never refused for them.
- **File manifest**: names + SHA1 + the core-defined slot id each file
  fills (cdrom, floppy, hdd, config, ...), order within a slot = swap
  order, cue-referenced bins auto-added as support, cue closure enforced.
  The generic image/support/savedata role triple retires; opening
  validates the manifest against the core's slot declaration. It replaced
  the `.chimeraMultiFile` descriptor of 2026-08, whose engine code was
  removed on 2026-12-15 (docs/design-principles.md); chimera-run refuses a
  descriptor by name.
- **Firmware**: resolved at creation, pinned by hash.
- **Compiled code**: for a core that translates the machine's code before
  running it, the list of objects it compiled for this game - names and
  SHA1s, never the files, which regenerate from the game and the package
  (docs/compile-cache.md). The wizard will not create a project until they
  all exist.
- **The clock's start** (user-decided, 2026-10-24, issue #366): the second
  the machine's clock starts at, the same on every run, so a movie replays.
  It is the sandbox's own, 2017-05-27 12:44:28 UTC, unless the creation
  wizard was given another ("The machine's clock starts at", under the
  settings); a game that takes its luck from the date and time then deals
  other luck. The file says `clockStart` (`2030-01-02T03:04:05Z`) only for
  another start, so a project at the default still opens in an older
  Chimera, and one with another start is refused there rather than run at
  the wrong time. It is part of the machine: the cached states of one start
  are not used for another. The machine is made with it, so the core's
  start-up code reads it too (2026-12-15; before, only what the core read
  after it had started saw it, and the cached states of a project with its
  own start were made again once). A core whose clock is its own and not the
  sandbox's (an emulated real-time clock set some other way, Ruffle's own
  virtual date) does not follow it yet.
- **Settings**: defined once, in the creation wizard. There is ONE kind
  of setting: every setting shapes the machine, so all of them are part
  of the reproduction contract. (The BizHawk lineage's "settings"
  vs "non-settings" split does not exist here; a knob that cannot
  desync a run is not worth declaring.)
- **The TAS work itself**: input log, markers, branches. The project IS
  the movie; publishing a finished TAS means handing over the project
  file, and anyone holding files matching the SHA1s can reproduce
  everything. The input's columns are the `inputs` object of
  `project.json` (owner, 2026-10-28): `columns`, the movie's groups of
  columns in order (the console's first, then each player's), each a list
  of the columns' names. Its frames are the lines of `input.input`, one a
  frame, `|..|........|`, in the same groups (owner, 2026-11-02). A branch
  has its own `inputs` and its own `branches/<n>.input`, and `userdata`: the
  Lua scripts' userdata when it was made, as text (issue 534), which loading
  the branch puts back. A branch without it leaves the scripts' userdata as
  it is. A movie with no
  columns named has no `inputs`, and its lines are in the machine's own
  order. A build from before cannot open a project saved after.
  The groups and names are split from the movie's key, and joined back to
  it byte for byte: a control whose name holds a `#` or `|` of its own
  (a keypad's "P1 #", a keyboard's "| @") is still read whole by the
  machine, but looks split in `columns`. A key that cannot be split that
  way is kept as `key`, one string.
- **TAStudio's layout** (user-decided, 2026-09-15, issue #83): which
  piano-roll columns are shown, their order and widths, the orientation
  and how lag frames are shown - the `tastudio` object, written by the
  frontend and kept verbatim by the engine. It is not a sync setting; it
  is here because it is part of the work somebody set up. It used to live
  in the greenzone cache, which is set aside whenever the machine changes
  (a new core, a new Chimera) and holds only what the last save wrote, so
  people set their columns up again after every update. A project saved
  before the move still has it in its cache, which is read once.
  The same object keeps the value Auto-hold holds each analog axis at
  (user-decided, 2026-10-17, issue #298), asked for when Auto-hold is
  turned on for the axis's column.

Not in the project:

- **Paths.** Never stored. Only names and SHA1s. A game that was dumped as a
  FOLDER therefore cannot be named at all - a directory has no SHA1 - and has
  to become one file first, reproducibly, so that everyone who packs it gets
  the same hash (docs/media-maker.md).
- **Greenzone / cached states.** Kept in the per-user cache, keyed by the
  project's id (docs/state-manager.md; an id is hex digits only, see "Where
  this machine last found the files" below), not beside the project: a project
  folder is the folder people sync, and a multi-gigabyte sibling there is
  uploaded again on every save. It is written there when the project
  closes - Close, another project opened or made, Chimera quit - and not
  by a save (owner, 2026-11-02): a save no longer waits on gigabytes going
  to the disk. Closed with edits not saved, the states after the first
  frame where the movie differs from the project's file are left out,
  since they were made for input the file does not hold. A project never
  saved keeps none, and a session that did not end (a crash) keeps none.
  If present it is loaded, otherwise the session starts from a clean
  state-memory slate. A greenzone left beside
  an older project is moved into the cache the first time it is opened.
  A project saved under another name gets an id of its own, and so a
  cache folder of its own; its branches' states and budgets go with it
  (user-decided, 2026-10-29). The cache also records the path the project
  was last opened or saved from (user-decided, 2026-10-15): a file copied
  by hand or a backup keeps its original's id, so a project opened from
  any other path has its cached greenzone and branch states discarded
  and starts with an empty one. Losing it costs recomputation, never work. It records
  which machine made its states (core build, settings, firmware pins, file
  hashes) and is used only when the project still describes that machine:
  a savestate is the memory of one exact machine, and the sandbox checks
  only the core binary when it loads one.
  A branch's state is kept the same way, in the cache folder (not in the
  project file, which holds only the branch's input), with a note naming its
  machine. A branch whose state is another machine's (made on another build
  of the core) is replayed when loaded, and once the replay is on the
  branch's frame a state of the running machine is stored over the old one,
  so the next load comes from it. A replay that is cancelled or stops short
  of the frame stores nothing (issue 614).
  A branch's input and its state are of one moment: an edit the machine had
  not caught up with when the branch was made is played first, and the
  branch keeps it (user-decided, 2026-12-02). Once the machine has been
  changed in a way its movie does not hold (an address frozen, memory
  written, a state a script loaded), a branch made after that keeps no
  state, and none is stored when it is replayed to: a load plays it
  (user-decided, 2026-12-02).
- **Per-user preferences.** Keybinds, window positions, hotkeys and
  TAStudio's own preferences (font, autosave, scrolling) stay in user
  config; the project holds what affects sync and reproduction, and the
  one exception above.

## Creation

One wizard, everything at once. Step one asks the project title and the
emulation core. Step two asks for the files - and it is
NOT a blind "add any files" dialog: it is a fully core-informed form.
The core declares categories (CD-ROMs, floppy disks, hard disk,
configuration files, save states, ...), each rendered as empty slots with
a cardinality (exactly 1, 0-N, 1+), the accepted formats, and a small
circled question-mark tooltip explaining what is expected there and in
what format. The form's content is fully decided, populated and formatted
by each core; Chimera only provides the interface and the execution. Files
are hashed as they are added, and order within a category is the swap
order. The form ADAPTS within the step: a slot may carry "exposedWhen"
over the current picks, so providing a Famicom disk greys the cartridge
slot until the disk is unloaded and vice versa - greyed, never hidden,
so the person still sees what the machine could also take. An
unavailable slot's minimum does not bind, which is how two mutually
exclusive min-1 slots together say "exactly one of either". Then the settings - themselves GATED by the files just chosen: a
declaration entry may carry "exposedWhen" (the same condition language
as firmware), so a Game Gear cart exposes its sound chip where a
Genesis cart exposes its own, a Famicom disk exposes the FDS BIOS
choice where a cartridge shows nothing, and a setting may gate further
settings (re-evaluated live as values change). Same-name variants are
separate entries with disjoint conditions, exactly like firmware. The
project records every EXPOSED sync setting explicitly at its effective
value - the settings section is exactly the knobs the decisions
offered, nothing else. A project made some other way (by an AI agent
through the MCP server, or by hand) may leave settings out; the machine
then starts with its own default for each setting left out (see "One
core, several machines" below), and the engine checks the project's files
against the slots with those same values (2026-10-18, 2026-12-15).
Before, a slot shown only for one machine setting refused such a project
although the machine would have started. And LAST, the firmware - last because everything
before it has a say: the core itself may need a file regardless of
anything else, the chosen game files may trigger a need (a Famicom disk
needs the FDS bios where a cartridge does not; a CD image needs the CD
bios where a cart does not), and the settings may too (a region
choice selects between region bioses; a font-source choice turns a
bundled freebie into a real-BIOS requirement). The core dictates that
logic entirely, as a decision tree in its waterbox.config "firmware"
declaration; the wizard only renders the result and collects the files.
On create, TAStudio opens at frame 0.

### One core, several machines

A package need not be one machine. Genesis Plus GX is a Mega Drive, a Master
System, a Game Gear and an SG-1000 - the same `core.wbx` with different
hardware selected - so its `waterbox.config` declares a `machines` array and
names the setting that picks between them (`machineSetting`). Each machine
carries what makes it a different machine: its id, the controller it has, the picture it draws, and the rom extensions that
belong to it. What they share - the binary, the guest heap, and the audio
rate unless a machine states its own - stays at the top level, and a package
with no `machines` is one machine exactly as before.

A project or movie no longer records the machine's id in a `Platform` header
(owner, 2026-11-26, issue 655). One that has the header still opens; the header
is ignored.

A machine whose sound chip runs at another rate says so with `audioRate`, in
Hz (issue 226). A Namco System 256 is a PlayStation 2 with every clock a
third faster, so its chip mixes 64000 samples a second where the console's
mixes 48000: its machine entry carries `"audioRate": 64000`. A machine that
says nothing has the package's `audio.rate`.

The choice belongs with the core, on step one, because everything after it
depends on it: the files it takes (a Sega CD drive is not a Master System's),
the settings it has, the values those settings may take (a Mega Drive port
takes a mouse, an Activator and a Team Player; a Master System port takes a
pad or nothing - a machine may narrow a setting with `settingOverrides`), and
the firmware it wants. Because the machine IS a setting, the project pins it
and the movie cites it like every other structural choice, and the condition
language already understood it: `{"setting": "systemHardware", "is": "sms"}`
gates slots, settings and firmware alike.

A setting that only some machines have says so in its own `when` list: the
values of the machine setting it belongs to. `exposedWhen` is not a
substitute. It decides whether a person is shown the setting; `when` decides
whether the setting applies to the machine at all. This matters most when two
declarations share a name, for example a console's Boot ROM and an arcade
board's: each must name its machines in `when`, so that every machine is left
with exactly one declaration. The package tests refuse a package that
leaves a machine with two declarations of one setting.

A machine needs no `when` list of its own (2026-12-15). One without it is
named by its `id`: the machine setting's value chooses it when the value is
its `id`, and a setting's `when` names it by its `id`. The package tests
read such a machine the same way, so a package whose machines have only an
`id` passes them.

The settings a core starts with are worked out by the engine
(`ce_package_settings`), the same for every project however it was made
(2026-12-15). The machine setting's value chooses the machine: the machine
whose `when` holds the value, or for a machine with no `when` the one whose
`id` is the value, and the first machine when none does. Every setting that
applies to that machine is then given to the core once: one with no `when`,
or one whose `when` names the machine (one of its `when` values, or its `id`
when it has none). A package that lists no machines is one machine, and
every setting applies to it. A setting the project leaves out starts at the
machine's default: its `settingOverrides` default when it gives one, else
the declaration's. If a package still leaves a machine with two declarations of
one name, the first one counts. The project's own values go over these
defaults, and a value for a setting the package no longer declares is
passed on as it is.

A choice setting (`"type": "enum"`) may give its values words to be shown
by: `"optionLabels": { "ps2-0230a-20080220": "USA v2.30 (2008-02-20)" }`.
Only the words change. The project, the movie and the core keep the value
itself, so a label can be reworded without changing any machine, and a
value with no label is shown as it is (issue 293). On the wizard's settings
page, a setting whose values call for different firmware files (a
PlayStation 2's Boot ROM: one BIOS per value) lists first the values whose
file is on hand, in the Firmware folder or at a path remembered for the
core, each marked "(found)". The engine's own firmware decision tree is
asked once per value, so this needs nothing more from a package than its
firmware conditions.

Loading a plain rom with no project has no pin, so the extension decides: the
package's machines claim their own extensions, and a `.sms` opened with this
package is a Master System.

The alternative - one package per machine - was tried and is worse. It ships
copies of one binary, and since a package registers its core by name, four
packages all called "Genesis Plus GX" meant three were silently dropped when
all four were installed.

### Configuration presets

A core may suggest whole machines: "1981 IBM PC/XT 5150", "Windows 98 with a
Voodoo 2". These are declared in `waterbox.config` beside the settings, and the
settings page offers them in a selector above the grid with an Apply button -
absent entirely, not disabled and not empty, for a core that suggests nothing.

```json
"presets": [
  { "id": "xt_1981", "label": "1981 IBM PC/XT 5150",
    "description": "an 8088 at 4.77 MHz, CGA, no sound card",
    "when": ["ibm"],
    "values": { "cputype": "8086", "cycles": 315, "memsize": 1, "sbtype": "none" } }
]
```

- `when` gates the preset by machine, exactly as a setting's `when` does, so a
  PC-98 is not offered an IBM PC's machine.
- `values` is a setting name to value map. Names are coerced through the
  setting's own declaration, so a value written by hand cannot put a string
  where the core declared an int; a name the chosen machine does not have is
  ignored and NAMED on the status line, because a core that misdeclares a
  preset should not do it quietly.
- The machine setting and the renderer are not a preset's to move: both are
  asked on page one, and changing the machine changes which files the project
  takes.

**Apply WRITES the values into the settings, and then the preset is finished
with.** Nothing about it is stored: the project pins the resolved values and
the movie cites them, exactly as if each had been typed in by hand, and every
one of them is sitting in the grid where it can be read and changed afterwards.

This is the whole point, and it is a correction. DOSBox-X shipped the other
design: a "Configuration Preset" SETTING that the core resolved for itself at
boot by appending a `.conf` file AFTER everything the user had chosen, so the
preset silently won. Seven settings then had to describe themselves as "Auto
uses the configuration preset's default" - the grid no longer said what the
machine would be - and a movie recorded a preset NAME whose meaning the next
core build could change under it. A preset is a starting point somebody else
has already got working, not a layer that outranks the user.

### The firmware decision tree

A firmware entry in waterbox.config may carry "requiredWhen", a
condition over the slot map and the EFFECTIVE (defaults-overlaid)
settings:

```json
{ "id": "bios_cd_us", "display": "Sega CD BIOS (US)",
  "requiredWhen": { "all": [
    { "slot": "cd" },
    { "setting": "region", "is": "us" }
  ] } }
```

- `{"slot": id}`: the slot holds at least one file;
  `{"slot": id, "extension": "cue"}`: ...a file with that extension.
- `{"setting": name, "is": v}`: the setting has that value (compared by
  its declared type); `{"setting": name, "in": [v...]}`: one of those.
- `{"all": [...]}`, `{"any": [...]}`, `{"not": {...}}` combine freely.
- A conditional entry applies when its condition holds and is absent
  otherwise; an entry without a condition always applies. A malformed
  condition evaluates false - a core that misdeclares asks for nothing,
  never for everything.
- An entry that applies is required, unless it says `"required": false`:
  then it is optional, and the core starts without it (user-decided,
  2026-12-15). Only the JSON value `false` makes an entry optional; any
  other value, or none, leaves it required. New Project and the Firmware
  window show such an entry as optional, and neither they nor a project's
  open ask for it.

The engine evaluates (ce_firmware_evaluate, which says of each entry it
returns whether it is required) wherever the question is asked: New
Project's firmware page, the Firmware window, and a project's open in the
window, which asks in Locate Project Files for a required file it does not
find. `chimera-run` and the MCP server without a window ask for no firmware.

The decisions nail each requirement to ONE exact file, or to nothing.
There is nothing to choose between: variants of one file are separate
declaration entries sharing an id, with disjoint conditions a setting
selects between ("FDS BIOS to Use: Nintendo", "System Fonts: sony") - a
choice that needs no firmware simply produces no requirement ("System
Fonts: bundled"). An entry names its one dump openly: {"sha1", "name", "label"} - the SHA1 is the
identity, the name only a hint of what the file is usually called. An
entry may omit the hash only for a file no one can pin (a dump only
the user can own); the chosen file's actual hash is recorded.

The wizard's firmware page inspects the Firmware folder (a path entry)
FIRST, so a dump dropped there once satisfies wizards forever: every
plausible file is hashed and matched, and a satisfied requirement
shows its checkmark and the file in use. Config > Firmware is the same
question asked of every installed core at once, before any project: it
surveys the packages present, says what the folder already answers, and
takes a file for the rest - remembered where it lives, never copied.
Scan Folder, on both, hashes a folder the person picks. When it finds
firmware there and the Firmware folder named in Config > Paths does not
exist (as on a new install: nothing creates it), the scanned folder
becomes the Firmware folder (issue 293), so the next scan opens there and
Config > Paths says where the files are. A folder the person made and
named is never replaced. In Config > Firmware, Scan Folder, Rescan and Set
File keep the list where it was scrolled, so the row being looked at stays
in view (issue 348). A per-item Select File button
covers what the folder could not - allowed even when something was
found - and only the exact file satisfies, except for a game core, whose
firmware may be a file of the project's own (docs/game-cores.md): that is
taken, said to be the project's own, and its hash is the pin. Create stays
DISABLED until every requirement is satisfied.

The project records the chosen files as pins ("firmware": [{"id",
"sha1"}]), actual hashes as always; the frontend remembers paths
per-user in its config, never in the project. REOPENING is stricter
than creation: each pin must be matched exactly, by hash, from the
Firmware folder or the remembered paths - whichever file matches is
what the session mounts, even when the pin is not the declared hash and
the declared dump is also on hand (2026-09-29: until then the declared
dump won, and a game core's project booted on the original instead of its
own file) - and a pin nothing satisfies takes a severe
are-you-sure (different firmware is a different machine: expect
desync) to get past. Without a window (chimera-run --project, the MCP
server's open_project) nobody can be asked: the engine's project opening
compares the firmware it is given with the pins and says which differ or
are missing, on stderr and in the MCP answer, and opens the project anyway
(2026-10-18). "Plausible" is by size alone, and the bar is a
gigabyte: a PS3 system software update is 206 MB and is firmware, and
the bar it replaced (64 MiB) let no PS3 project ever find its own,
while a disc image is bigger still. That check is also the one that
does the mounting: for a while it existed but nothing called it, so a
project whose config remembered no path booted its disc with no system
software and no word about it - a machine that ran, polled nothing and
drew nothing (2026-09-03).

The declaration lives in a static file generated at core build time and
shipped in the core package - the same pattern as `waterbox.config` for
settings and `default_keybinds.json` for binds. The wizard reads it with
no guest boot, and the declaration is versioned with the core.

**Firmware that depends on the game** (user-decided, 2026-10-12, issue
164). A package of thousands of games cannot declare each game's other
files: an arcade game needs its board's BIOS set, its parent's set if it
is a clone, the sets of the devices its board has. Such a package
declares "gameFirmware": true, and its core lists what THIS game needs
in the answer it already gives the wizard before a machine exists
(SuggestSettings, under "firmware", in the same format, conditions
included). The wizard adds those entries to the package's own and puts
the whole list through the same decision tree, so the firmware page
asks for them like any other firmware and the firmware store remembers
them for the next game. At load the core factory asks the core the same
question before it resolves firmware - a rom opened with no project is
completed the same way, and a project cannot carry a list the core no
longer agrees with. What the project pins is unchanged: the id and
hash of each file it was made with.

### The slot declaration: file_slots.json

One file per core package, beside `waterbox.config`. Read by the wizard
to build the form, and by `ce_project_*` to validate a manifest:

```json
{
  "slots": [
    {
      "id": "floppy",
      "title": "Floppy disks",
      "min": 0,
      "max": -1,
      "formats": ["img", "ima", "xdf", "fdi", "hdm", "nfd", "d88"],
      "help": "what belongs here and in which format (the tooltip text)"
    }
  ],
  "atLeastOneOf": [["floppy", "cdrom", "hdd", "conf"]]
}
```

- `id`: bare lowercase token, unique within the core. This is what a
  manifest entry records as its slot, and what mount naming derives
  from.
- `title`: the category heading the form shows.
- `min` / `max`: cardinality; `max` -1 means unbounded. Exactly one =
  1/1, zero or more = 0/-1, one or more = 1/-1.
- `formats`: accepted file extensions, lowercase without the dot; the
  wizard filters file pickers by them and validation checks membership.
  The empty string is a file with no extension, for a machine that keeps a
  game as one file with a long name and nothing after it: without it such a
  file is refused when the project is made. The wizard shows it as "no
  extension".
  An empty list, or no `formats` at all, takes any file: the wizard's
  file picker shows every file and validation checks none. It is for a
  slot whose files the core cannot name in advance, such as the files a
  game engine's game reads from beside itself (owner, 2026-11-14, issue
  567).
  An extension may legitimately appear in several slots (`.img` is a
  floppy or a hard disk - the user's slot choice resolves what
  sniffing had to guess).
- `help`: the circled-question-mark tooltip text.
- `namePattern` / `nameHelp` (optional): a regular expression the FILE
  NAME must match, for a slot whose files the core reads by name (a
  Dreamcast's memory cards are `vmu_A1.bin`..`vmu_D1.bin` and nothing
  else). The wizard refuses a file that does not match when it is
  picked, saying `nameHelp` (or `help`), instead of the core refusing
  the whole project at boot. The engine does not enforce it: the core
  still says no at load, which is what a hand-written project meets.
- `exposedWhen` (optional): the condition language above, evaluated over
  the CURRENT slot map (settings do not take part - the files come
  first in the wizard). The form re-evaluates after every add and
  remove, greying slots the condition rules out; `ce_project_validate`
  enforces the same rule (a file in an unexposed slot is a structural
  error), and exposure is decided before cardinality so an unexposed
  slot's `min` does not bind.
- `atLeastOneOf` (optional): groups of slot ids; across each group at
  least one file must be present, for requirements no single slot's
  `min` can express ("some bootable medium").
- `support` is a reserved id: files referenced by a listed cue are
  auto-added to the manifest with slot `support`; a core never declares
  it.

### A core's own tools

A core may offer tools of its own (owner, 2026-11-01): a job whose result is
files, such as a compressed game decompressed or a demo made into a project.
The window offers every installed core's tools under Tools > Core-Specific
Tools, a submenu a core, whatever is open - a project or none, since such a
job often comes before the project (a game has to be decompressed before a
project can hold it). The Emulator menu is there only with a project open
and holds only what applies to it. Chimera knows nothing of what any tool
does. A package declares them in `waterbox.config`, and the window draws each
tool's window from the declaration, the way it draws settings:

```json
"tools": [{
  "id": "decompress_nsz",
  "menu": "tool.decompress_nsz.menu",
  "description": "tool.decompress_nsz.help",
  "inputs": [{"name": "input", "label": "...", "extensions": ["nsz"], "required": true}],
  "options": [{"name": "...", "display": "...", "description": "...", "default": false}],
  "outputs": [{"name": "output", "label": "...", "extension": "nsp", "nameFrom": "input"}]
}]
```

- `id`: the tool, to the core. `menu`: its item in the core's submenu, in
  the core's own words ("Decompress NSZ..."); the window's title is the
  core's name and the same words ("Eden: Decompress NSZ"). `description`: what it does, shown at the top of its window. These
  and every `label`, `display` and `description` are keys of the package's
  language tables.
- `inputs`: the files it reads. `required` must be given; `multiple` takes
  several, in an order the person sets (Up and Down), mounted as
  `<name>.0`, `<name>.1`, ...; one that takes one is mounted as `<name>`.
  A file of the tool's may have any name but `tool` and `settings`, the two
  files Chimera gives every tool run (user-decided, 2026-11-02; the package
  contract tests refuse them). A tool run is given no game, so `rom` is
  free.
- `options`: boxes to tick, each sent as true or false (`default` is how it
  starts).
- `outputs`: the files it writes, each where the person chooses; `nameFrom`
  names an input whose name, with `extension`, is suggested beside it.
  An output with `"project": true` is a project (owner, 2026-11-02): the
  core writes its two parts, `<name>.json` (what `project.json` holds) and
  `<name>.input` (its input's lines), and Chimera makes them into the
  project's zip when the tool is done. A part Chimera would refuse when the
  project opens is refused there, saying which, and nothing is written. The
  core never needs to know the zip's layout.

Run picks nothing for the person: what is missing is said in the tool's own
words. The tool runs in a process of its own (`chimera-run --run-tool`, which
calls `ce_package_run_tool`): the machine is made with no game, the core's
`RunTool` export is called instead of `Init`, and the machine is thrown away.
The core finds each input under its name, writes each output under its name
(what it writes goes straight to the disk, so a result of gigabytes never
waits in memory: into `<file>.part`, put in the file's place only when the
core says it is done, so a refusal, a failure or Cancel leaves what was
there), and reads a file
`tool`: `{"tool": "<id>", "package": {"sha1", "version"}, "options": {...},
"inputs": {"<mount name>": "<the file's own name>"}, "outputs": {...}}` (the
package's hash and version are there for a tool that writes a project, which
pins its core as New Project does). It answers `{"done": "<a
sentence>"}` or `{"refused": "<a sentence>"}`, keys of its tables with their
arguments; the window shows the sentence, a refusal in the error colour.
Cancel stops the process, and what it wrote is left as it was.

### A core's own windows

A tool's job is files in and files out, with no game. A core that wants a
window over the running game (a debugger, a memory map) declares one under
`"windows"` in `waterbox.config` (issue 610, user-decided 2026-11-17): its
design is QML in the package, under `windows/`, and the core itself is its
view model, answering Chimera's requests while the game runs. Each is an
item of the Emulator menu while a project of the core is open. The core may
also hold its own frame part way through, for a breakpoint or a step of its
own. Chimera knows nothing of what any such window is for, and runs its QML
locked down: its code only from the core's own window files, no network, and
a file of the computer only as the person picks it in Chimera's own dialog,
which Chimera opens and gives to the core.
docs/porting-a-core.md ("A core's own windows") has the declaration, the
requests and the rules.

## Editing

Anything in a project can be changed after it is opened, with one
exception: the core. The core selection is fixed at creation - a
different core means a new project. A **structural** change - one that
affects sync: settings, the file manifest - first asks: "this will
erase the greenzone and possibly desync your current inputs, are you
sure?". On yes: the greenzone is cleared, the core restarts, and the
frame selector returns to frame 0. The input log is kept (it may no
longer sync; that is the user's informed call). Non-structural changes
(title, markers, ...) apply freely.

The settings are changed in File > Project Settings (issue 370,
user-decided 2026-10-25). The window shows the settings the New Project
wizard shows for the project's files, plus the renderer, and the start
of the machine's clock. The machine (the System box of a core with
several) is not there: it decides which files the project takes. After
the question above, the new settings are the project's and the movie's,
and the machine restarts with them; a save writes them. When the
machine does not start with the new settings - the core refuses them, stops
or does not come back while starting, or a file they need is not found and
Locate Project Files is cancelled - it starts again with the settings it
had (user-decided, 2026-12-02). The changes not saved are still there and
still marked so, and the status line says why the new settings did not
start. While a file the new settings need is looked for, nothing is said to
have failed yet. Only when the settings it had do not start either does the
project close, as a restart that fails closes it, and both reasons are
said. A core's settings applied by a script, which restart the machine, go
the same way. Before, the project closed, while Project Settings said it
kept the settings it had.

Every change of a core's settings starts the machine again with them, on
every core (user-decided, 2026-12-15). A core that exports
`GetSettingsCapacity`, `GetSettingsBuffer` and `PutSettings` once took a
script's change while it ran; those exports are no longer called, because a
machine whose settings changed part way through is not the one the movie
makes from power-on. The question before the restart says what it does, as
every restart of the same project does it: the project goes back to frame 0,
the greenzone is cleared, TAStudio's undo history and selection are cleared,
recording mode is turned off, running Lua scripts start over, and an open
RAM Search starts a new search. The states kept for branches were made with
the old settings, so a branch is played from its inputs when it is next
loaded. The inputs, markers, branches and changes not saved are kept.
New settings are a change of the project, from a script too: a saved project
is marked as not saved, unless the settings are the ones it had. A script and
the MCP server are not asked, as below, and neither is a line typed in the
Lua Console. On the two cores that exported those functions (quickernes and
quickerneshawk), a script that changes a setting no longer runs on: the
machine starts again, and that script, every other running script and an
agent's Lua code start over, as they already did on every other core.

## Opening

Opening a project resolves its files in three steps, and only asks for
what is left: beside the project file first, then where THIS machine last
found them, then the file-resolution dialog. As each file is provided its
SHA1 is checked and divergence is warned about immediately, in the dialog.
A differing file NAME on disk is fine - the project's recorded name is the
canonical label and mount name, the hash is the identity.

### Where this machine last found the files

The project carries names and hashes and never a path, because it is meant
to be handed to someone else and a path is true of one machine only. But
the machine that made it knows where those files are, and asking it again
every time you open your own work is friction for nothing.

So the paths are remembered: `{"files": {"<name>": "<path>"}, "firmware":
{"<id>": "<path>"}}`, written whenever the project is saved and whenever
one is opened. They are never distributed, and never authority - HINTS.
Every path is checked: the file must still be there and still hash to what
the project records, and a path that now holds something else is put back
to unresolved so the dialog asks rather than mounting the wrong bytes
quietly. Losing them costs nothing but the asking, and a machine that has
never seen the project behaves exactly as before.

They live in the PER-USER CACHE, keyed by the project's id
(docs/state-manager.md), not in a file beside the project. A
`.chimeraProject` is the one file that exists as far as anyone else is
concerned: it is what gets handed over, and what a cloud folder syncs, so
nothing that can be recomputed belongs in the folder with it. The key is
the id rather than the path because a path stops being true the moment the
file is renamed, moved, or opened on another machine through a synced
folder - and because two attempts at the same game must not share a cache,
which anything derived from the contents would have got wrong. A project
written before ids existed is given one when it opens and keeps it from
its next save; a `<project>.chimeraLocal` left beside an older project is
read once, moved into the cache, and taken out of the folder.

**The id is hex digits and nothing else** (2026-12-14). It is the name of
the project's folder in the cache folder and in the recovery folder, and
Chimera writes into those folders and removes them whole. So an id is
taken from a project file only when it is 1 to 64 hex digits (`0-9`,
`a-f`, `A-F`), and it is kept in lowercase. Any other id - `..`, a path
such as `/home/someone` or `C:\Users\someone`, a name with a slash, an
empty one - is treated as no id: the project still opens, with the id
made from where its file is (the same at every open), and its next save
writes that id. Every id Chimera makes is 16 lowercase hex digits, so no
project Chimera wrote is affected. The engine applies the rule when it
reads a project (`ce_project_id_is_plain` in `engine.h`), and the window's
view models apply it again before they make a folder name of an id: an id
that is not plain gets no folder at all.

The engine keeps each file's source path in memory (`ce_project_file_source_path`)
so a frontend can write one, and never serializes it: the distributable
file stays free of paths by construction, not by convention.

The pinned build runs whenever it is installed, beside any other builds of the
same core (issue #63): several builds of one core can be loaded in a session as
long as their packages are different bytes, and a project is never booted on
whichever of them happened to load first.

Core pin mismatch (the pinned build is not installed, and another build of the
core is): refuse by default with a clear pinned-vs-installed message,
with a knowing override - and the project then records what actually ran,
mirroring the file-hash posture.

Build skew (issue #115): once the core is running, the date this Chimera was
built on is held against the date the core package says it was built on
(`versionDate`, issue #67). More than a fortnight apart and an on-screen message
names both dates, both builds and what to do. It is a heuristic and nothing
more: it never refuses, never asks, and says nothing at all when either side
does not date itself. What actually decides whether a state can be read is the
savestate format number, checked state by state in the engine
(docs/state-manager.md).

Opening boots the machine EXACTLY ONCE. The movie (which is the project)
is queued before the rom load, so the single boot already runs with the
project's core and its recorded settings - never a throwaway boot
on config settings followed by a reboot, and never a re-init when
TAStudio engages (the BizHawk lineage cost three full core inits: rom
load, TAStudio open, tasproj load - seconds each on a machine with a
2GB hard disk image). The witness gate's P leg counts the boots and
checks a project-recorded setting is live in the guest. Headless runs
skip the TAStudio landing (it opens paused, and nobody is there to
operate it): they just play the project.

## Saving

A save never writes over the project file. It writes the whole project
beside it (`<name>.chimeraProject.writing`), waits until those bytes are on
the disk, and then moves the new file over the old one in one step. A save
that fails part way - a full disk, the process dying, a power cut - leaves
the project as it was last saved, and nothing half-written behind. On
Windows a virus scanner or the indexer may hold the old file for a moment;
the move is tried again for up to a second. When the project file is a link,
the file it names is the one replaced.

## Recovery

The work in a project survives any end of the process - a GPU driver that
fast-fails, a kill, a power cut - because none of it waits for a crash to be
saved (docs/design-principles.md, "A crash takes nothing that was entered").

A project's recovery folder is `<data>/recovery/<id>/` - its own root, never
inside the project's cache, so removing a greenzone cannot take it (the id is
hex digits only, so this is always a folder inside `<data>/recovery`; see
"Where this machine last found the files"). In it, each window that has the
project open keeps its work in a folder of its own,
`<data>/recovery/<id>/<process>-<start>/`, named for the window's process id
and the time that process started, so that a later process given the same id
is told apart (user-decided, 2026-12-15). Two windows on one project each
keep their own work, and no window writes into another's folder or into the
folder of a window that has ended. A window's folder holds:

- `work.journal` - one journal for all of the work. The engine writes the
  movie's input log into it (`ce_movie_log_journal_open_with`), and the frontend
  writes its markers and branches in the same fresh file; then every change is
  appended as it happens - an input by the engine, a marker or branch by the
  frontend (`ce_movie_log_journal_note`: `M` the markers, `B` one branch whole,
  `O` the branch order) - flushed to the OS at once (an edit of many frames,
  a paste, an insert or the undoing of one, is one write and one flush for
  every 65,536 of its frames, made before the edit returns; a crash during
  that write can leave the first part of the edit in the journal, its last,
  torn line dropped when it is read back, as a crash part way through the
  old frame-by-frame writes could: 2026-12-15) and synced to the disk by
  a thread of its own, at most once a second and never more than a second
  after a change, the last one before a pause included (the sync used to wait
  for the next change, on TAStudio's thread). It is rewritten only when it has
  grown well past its last image; if another program holds it open so that it
  cannot be replaced, the changes go on into the journal as it is. On Windows
  the files the engine opens are not handed to the programs Chimera starts
  (FFmpeg, the precompile sessions), which once held the journal open.
- `snapshot.chimeraProject` - the whole project: the rest of the project
  (settings, headers; never the greenzone) with its movie, markers and
  branches. It is written at the first copy, then only now and then: each
  time the journal is started again from the start (it has grown to three
  times what it started with, or the machine started a new movie), after a
  whole copy that could not be written, when the work is kept after the core
  stopped, and every time while there is no journal. A copy kept by Chimera
  before issue 746 is this file alone beside its journal.
- `details.chimeraProject` - the rest of the project without its movie and
  branches, small whatever the movie's length (536 and 846 bytes in the
  tests here): what each copy after the first writes (issue 746). Before, the whole project was
  written every five seconds; a movie of a million frames with four branches
  as long took about five seconds to write each time, longer as the movie
  grew. Removed when a whole snapshot is written after it.

  The copy is written every so many seconds while there is unsaved work,
  the first at once: TAStudio Settings > Misc, "Crash copy every ... seconds"
  (user-decided, 2026-12-07, issue 746: 60 by default, 5 before; 0 keeps no
  copy and no journal, and the copy this window kept goes). It is written on a
  thread of its own from a copy of the project, so the machine runs on while it
  is written (issue 696). The movie and the branches are put in the project
  only for a whole copy, and only when they changed since they were last put
  there; the copy shares their text with the project instead of copying it
  (issue 744). Each file is written beside as `<name>.new` and then put in
  place, so a crash while one is written leaves the last whole one. Letting the
  folder go, starting a journal, saving the project, keeping the work after
  the core stopped, and opening a project (which looks for a crash's work)
  wait for a write that is still going.
- `session.json` - the process that writes the folder and the project file's
  path, which the cache manager shows. Whether the window still runs is told
  by the folder's name, so a folder whose record is not written yet is told
  apart too. Each write puts a new one in place by renaming it over the old one. On
  Windows a reader can be refused at that moment, so there a record that is
  there but will not open is tried again for up to about 50 ms before it is
  taken for no record (2026-12-10).

Each window's folder is a cache entry of its own ("Unsaved work" in the cache
manager), locked by default: the auto-clean never takes it, it is in use while
its window runs, and removing it by hand is a person's decision. Closing the
project removes the window's own folder, and the project's folder once no
window has work in it. Starting the same project again (System > Reboot Core, a
script's reboot, a setting that restarts the core) does not: changes not
saved stay marked as not saved, so closing still asks to save them, the
autosave still saves them, and what is recorded next is kept too. A restart
that has to wait for a missing firmware file has nothing open meanwhile, and
the mark is back once the project is open again.

Another project opened while one waits to open - for a file it needs
(Locate Project Files), or for the answer about a crash's work - ends that
wait (user-decided, 2026-12-02): Locate Project Files or the question
closes, and the project that waited never starts over the one now open.
What was kept against a crash for it stays: its folder after a restart that
waited, the copy among the backups after the question. Before, its Open went
on over the other project, and the program stopped.

A restart with changes not saved asks first, as closing the project does
(user-decided, 2026-12-02). System > Reboot Core, its hotkey, the core log's
reboot and Project Settings' Restart with these ask "Save Chimera Project?",
with Yes, No and Cancel, under the name of what restarts it. Yes saves first,
and restarts once the project is saved; a project with no file of its own
asks where with Save As, and cancelling that cancels the restart. A save
that fails restarts nothing, and a box says why. No restarts with the
changes still in memory and still not saved; the copy kept against a crash
stays, so a restart that then fails leaves them to be recovered at the next
start of Chimera. A project never saved has no such copy. Cancel restarts
nothing. Customize's "never ask to save" skips the question. A script's
reboot (`client.reboot_core`) and a script's settings are not asked about,
nor is the MCP server, which restarts only through a script: they restart
as before. Before any restart with changes not saved, the copy's journal is
begun if it was not yet, so changes made the moment before a restart that
fails are kept too.

Opening a project first rebuilds the work of every window of that project
that ended: each folder in the project's recovery folder whose process is no
longer running. A folder whose process still runs is another window's work
in progress, or this window's own when the project is opened over itself,
and is left alone. So is a folder whose name has no start time (its window
could not read its own; whether it runs cannot be told). Each folder is
rebuilt from the newer of the copy's rest of the project
(`details.chimeraProject` when it is newer than the snapshot, else the
snapshot) and the saved file, with the journal's inputs, markers and branches,
written to the backups folder as `<name>.recovered <time>.chimeraProject`. A
journal that does not read, or none, leaves the snapshot, movie and branches
and all, whatever the file times say; with no snapshot either the folder is
kept and the status line says why. A journal's last line cut short by the
crash is not read back. A project file saved after the work was last kept is
not taken to hold its movie, markers and branches: another window may have
saved it, or the file may have been copied or synced since. The work is
rebuilt all the same, and only when the file holds the same movie, markers
and branches (each branch with its movie and markers) is the folder removed,
with no copy written and nothing asked. Before 2026-12-15 the folder was
removed whenever the file was newer. Everything else of the project (the
settings the movie plays with, the rerecord count, TAStudio's part, the title)
is still taken from the file when it is newer than the copy, so a crash's
session that changed only those is dropped unasked.
Each folder is rebuilt into a copy of its own among the backups. The person is
then asked about the newest whether to open that work in place of the file's (it
opens unsaved; saving writes it to the project) or the project as last saved
(the copy stays); when more than one window ended, the question also names the
other copies, and any window's folder that could not be rebuilt, with why (it
stays where it is) (chosen by the maintainer, 2026-12-15). Each folder is removed
once its copy is written,
and the boot that follows still treats the greenzone and branch states the
crashed session saved as not trusted: the crash is remembered until the
project's next session begins. A recovered copy never overwrites a project. Headless runs do
not ask; they report the copies' paths.

Work kept by a build from before 2026-12-15, whose files lie straight in
`<data>/recovery/<id>/`, is not read (no code reads old formats): opening the
project says nothing of it. It stays where it is, and the cache manager lists
those files as an unsaved-work entry of their own, beside any window's folder,
so they can be removed there. To get such work back, open the project in the
build that kept it before saving the project in a newer one (that build
deletes the copy when the project file is newer, and removes the whole
`<data>/recovery/<id>/`); or copy its `snapshot.chimeraProject` beside the
project file and open that: it holds the work as last copied, without the
journal's later changes.

## Crash notes

Recovery keeps the work; a crash note says why it was needed. A crash that no
handler sees - a graphics driver that fast-fails, an access violation nothing
catches - still leaves `<data>/Crashes/<time> pid<id>.txt` and a minidump
(`.dmp`) beside it, on Windows.

Nothing in the dying process writes them. At start Chimera registers
`lib\chimera_crash.dll` (in the bundle, beside the window's other libraries)
with Windows Error Reporting
(`WerRegisterRuntimeExceptionModule`; the per-user registry list
`HKCU\Software\Microsoft\Windows\Windows Error Reporting\RuntimeExceptionHelperModules`
allows it, so no administrator is needed). When the process dies, WER loads that
module into WerFault.exe and hands it the dead process. The module reads a
block Chimera keeps in its own memory - the folder to write to, the frame (set
every loop), and a few lines about the session (the project, the machine and the
movie header, set when a project boots) - and writes:

- the note: time, process id, exception code and kind (a fast fail's own code
  too), the address and the module and offset it is in, the frame, the session
  lines, and the faulting thread's stack, symbolized as far as the modules'
  exports allow. Each line is flushed as it is written, so a note is never lost
  to the dump that follows it.
- the minidump: threads, modules and the memory the stacks reference; enough to
  open in WinDbg.
- in the note, when a GPU drew: the last calls that crossed the GPU bridge,
  named, oldest first, with where frames took and gave back the context and
  where a state was loaded (docs/gpu-bridge.md, "The flight recorder").

The module claims nothing; Windows still records the crash as it always does.
Registry values naming a `chimera_crash.dll` that no longer exists (a moved or
deleted install) are removed at start, and only the newest 20 notes are kept.

Opening a project whose recovery folder outlived its process looks for the note
that process left (the same process id, written after it started) and says what
ended it - "a fast fail in nvoglv64.dll+0x108eb9d (the NVIDIA graphics driver)
at frame 21" - and where the note is. Help > Report an Issue attaches the newest
note and its dump.

Linux has no equivalent here: the journal still keeps the work, and the kernel's
core dump settings decide what else is kept.

### One place starts the machine

Finding the files is the caller's work, because only the caller knows where
to look and whom to ask: the window has its dialog and its remembered paths,
`chimera-run` has the project's folder and its `--files` folders. Everything
after that is one engine call, `ce_session_open_project` (engine.h), used by
both and by anything else that opens a project:

- a file that was not found is refused, and so is a file that does not match
  its recorded hash, unless the caller says a person saw the difference and
  went on (the window, after its dialog);
- a package that is not the build the project names is refused, unless the
  caller allows it (`chimera-run --allow-core-mismatch`; the window, after
  asking);
- the project's files are checked against the slots the package declares;
- the core is given its files: the slot map as `slots`, every file under its
  own name, and the game - the first file that is not a support file
  (`ce_project_game_file`) - as the rom, with its name as `rom.name` and the
  later files of its slot as `rom2`..`romN`;
- the machine starts with the project's settings.

Before 2026-10-12 these steps were written twice, in `chimera-run.cpp` and in
the window's `RomLoader`, and the window did not check the slots when it
opened a project. It does now, with the engine's sentence as the refusal.

## Architecture decisions

- **Serializer in the engine**: `ce_project_*` in libchimera reads,
  writes and validates the project (manifest, core pin, settings, input
  log, markers, branches). The file list's rules (bare names, slot ids,
  SHA1s, cue closure) are in `project.cpp` and `manifest_util.cpp`.
  chimera-run and every gate consume projects for free; the window only
  shows it.
- **Movie code is absorbed**: the engine's input-log/movie code becomes
  the project's input-log section and the standalone movie format retires
  from the GUI. Headless chimera-run and the gates keep old movie files
  working during the transition, then migrate to projects.

## Status

- Decided: everything above.
- DONE: file_slots.json in all four core packages; ce_project_* in the
  engine (open/save/resolve/validate/slots map) with test_project;
  chimera-run --project (resolution, core pin, declaration validation,
  transitional rom mounts); cores consume the "slots" mount through the
  guest kit's waterbox_slots.h - DOSBox-X mounts mixed media (floppies +
  CDs + hard disk + conf, gated: the slots leg, 12/12), PPSSPP boots the
  disc slot, both NES cores read the rom slot.
- DONE (2026-10-26): `chimera-run --new-project`, which makes a project
  from the command line, as New Project makes one; a game runs only in a
  project (user-decided, 2026-10-26; docs/design-principles.md), so this is
  how the gates make theirs. The game-file form of chimera-run is gone, and
  so is the engine's call that opened a machine from files alone
  (`ce_session_open`): every machine is opened by
  `ce_session_open_project`. The questions asked of a core before a
  project is final - its suggested settings, a compile session - are asked
  of a project made from the choices so far (`ce_project_suggest_settings`,
  `chimera-run --project ... --suggest | --precompile`). A core's own tools
  (2026-11-01) need no project (`chimera-run --run-tool`).
- DONE (2026-12-15): `chimera-run --new-project` and New Project record the
  same project. One set of engine calls gives both the settings a new project
  records and the slot a game goes in (`ce_package_new_project_settings`,
  `ce_package_slot_for_file`, with `ce_package_settings_shown`,
  `ce_package_slot_kinds` and `ce_package_machine`).
- TODO: the frontend (start screen, creation wizard rendering
  file_slots.json, resolution dialog, TAStudio-as-application, removal
  of the casual paths); PPSSPP memstick-zip import and NES SRAM import
  as future savedata-consuming slots; retiring the transitional
  rom/rom.name/rom2..N mounts once nothing legacy needs them.
