# An MCP server for Chimera (design)

Status: the design was decided by the owner on 2026-10-12 (the decisions are
listed at the end). The work is in progress; this section says what is built.

Built so far:

- One engine call opens a project (step 1 of the order of work).
- The engine's part of the server: the local pipe, the protocol, the log, and
  `chimera-mcp`, the program an agent starts, on Windows, Linux and macOS.
- In the window: Tools > MCP Server... with start, stop, the state, the tick
  box, the set-up command and the log; the title bar says "MCP server
  started" while it is.
- The tools that look: `status`, `controls`, `get_input`, `screenshot`,
  `list_memory`, `read_memory`, `registers`, `list_properties`,
  `get_property`, `list_branches`, `list_markers`.
- RAM search, the agent's own: `search_start`, `search_filter`,
  `search_results`, `search_undo`.
- `watch`: values named once and told with every answer that lands on a
  frame.
- The tools that change things, refused until the tick box is ticked: `seek`,
  `set_input`, `set_buttons`, `insert_frames`, `delete_frames`, `undo`,
  `advance_until`, `save_branch`, `load_branch`, `add_marker`,
  `write_memory`, `set_property`, `set_register`. A branch of the movie as it
  was is saved before the first of them, and again for each project opened
  while the server runs (2026-10-18: once per server start, a project opened
  later had nothing kept).
- Two command-line flags for runs nobody clicks in: `--mcp-server` and
  `--mcp-allow-changes`.
- For an agent's whole run with no clicking (issue 355): `pause`,
  `resume`, `save_project` and `close_tastudio` in the window,
  `server_info`, and `status` with the controls' names, the project's
  files, the firmware files in use and where each was found, and the speed
  measured. The tick box is remembered.
- `press_buttons`, a schedule of presses written into the input as one
  step, and `capture_series`, pictures on a schedule of the machine's own
  frames, each saying whether it is blank; `screenshot` says so too.
- Every Lua function, in the window: `lua_functions` lists them as the Lua
  Console documents them, `run_lua` runs Lua there (or inside a running or
  paused script's live scope with `script`) and answers what it returned and
  printed, `lua_script` starts or stops a script file, and `lua_input` sends
  host keyboard and pointer input to running Lua scripts without touching
  game controllers (issue 876).
- `create_project` in the window: the New Project window, never shown,
  given the agent's answers; missing firmware is listed instead of asked
  for. `list_cores` (with the kinds of file each core opens) and
  `describe_core` work in the window too.
- Which tools the agent may use (issue 732): Tools > MCP Server... >
  Choose Tools..., by area, remembered. See "Choosing the tools" below.
- For a program of a person's own, such as a bot (issue 731): `get_pixels`,
  the picture as raw pixels, as text or through shared memory, and with
  every answer that lands on a frame if asked; `draw`, the program's own
  drawing over the picture in the window; and each frame's buttons and
  analog controls by name in `set_input` and `try_input`, with each analog
  control's range in `controls`. See "A program of your own" below.

- `chimera-mcp` is in every release bundle, where the dialog's set-up command
  points: `dll/` on Linux, `bin\` on Windows, `Contents/MacOS/bin` in the Mac
  app.

- The windowless mode: `chimera-mcp --cores <dir> --work <dir>` opens a
  machine of its own, with `list_cores`, `describe_core`, `open_game`,
  `open_project`, `save_project`, `export_movie` and `close`, and every tool
  above.

Everything in this document is built. What the windowless mode does not do
is said in its section below.

On Windows: the same test that edits a movie in the window was run against
the Windows build of Chimera, started with no window shown, and passed. The
dialog itself has not been looked at on Windows; only its Linux picture has.

## What it is

A way for an AI agent to work on the movie a person has open in Chimera: look
at the input, the picture and the memory, search RAM, and, if the person
allows it, edit the input. The person starts it from **Tools > MCP Server...**
in the running window and can stop it at any time.

MCP (Model Context Protocol) is an open standard for this. A program that
follows it (a "server") declares a list of tools, each with a name, a
description and typed parameters. An agent's own program (Claude Code, Claude
Desktop, Cursor and others) reads the list, and the model calls the tools and
gets structured answers back, pictures included.

There are two ways to use it, built in this order:

1. **In the window** (the main use). A person is working on a movie and asks
   their agent to analyse or change it. The agent works on the project that
   is open, and the person sees every step in TAStudio.
2. **Without a window.** An agent opens its own machine, with no display, to
   explore a game or check a movie. Same tools, plus opening and saving.

## How the agent reaches Chimera

An agent's program connects to an MCP server by starting it as a child
process and exchanging lines of JSON over that process's standard input and
output. A running Chimera window cannot be started by the agent, so there is a
small program in between:

```
agent's program  <-- standard input/output -->  chimera-mcp  <-- local pipe -->  Chimera window
```

- `chimera-mcp` is a small C++ program in the `bin` folder beside
  `chimera-run`. The agent's program starts it. It passes each request to the
  window and each answer back.
- The local pipe is a named pipe on Windows and a pair of FIFO files in the
  user's runtime folder on Linux, both open to the same user only. No socket
  call is used anywhere.
- After a client leaves, the window closes its end of the FIFOs and opens
  it again. A client that comes in that moment is not refused: it tries for
  up to 0.3 seconds, before it sends any call. A stopped server takes its
  FIFOs with it, so a call is told at once that it is not started.
- Each greeting `chimera-mcp` sends has a random ID of its own, and the
  window gives it back, "" when there was none. With FIFOs a client can be
  given the answer to an earlier client's greeting; one with another ID is
  skipped. An older window's answer has no ID, and is taken as before. So
  two builds that differ still connect, but if either is from before
  2026-12-01 such an answer can still be taken, and then a call said not to
  have run may have run. Both builds being the same, as the warning below
  asks, avoids this.
- A client greets before its first call; `chimera-mcp` does it by itself.
  The server runs no call that comes before the greeting on a connection.
  It answers such a call with an error that says so, never with silence.
  This is so that the rest of a connection that was dropped is never run
  as if it had come on a new one.
- Each greeting starts on a new line. If an earlier client left part of a
  request in the FIFO, that part ends there, the server skips it, and the
  greeting is read whole. Servers from before 2026-12-05 skip the empty
  line too. On Windows each connection has a pipe of its own, so nothing
  is left over from an earlier one.
- `chimera-mcp` keeps reading answers while it sends a request, so a large
  answer and a large request at the same time no longer hold each other
  up. If an answer still cannot be sent whole, because the client has read
  nothing for 5 seconds, the server drops that connection, and its log says
  the call was not answered. A call is logged as answered only once its
  answer has gone whole. The client is told that the server went away while
  its call was running, and that whether it finished is not known. So no
  call waits for ever. This is the same on Windows, Linux and macOS.
- When the server in the window is stopped, or no Chimera is running,
  `chimera-mcp` still lists the tools, and every call answers "Chimera's MCP
  server is not started: Tools > MCP Server... > Start". The agent's program
  therefore does not need restarting when Chimera is.

Nothing here opens a socket, listens on a port or resolves a name, so the rule
that Chimera has no network code (docs/core-manager.md, "Nothing reaches the
network") holds and `tools/check-no-network.sh` passes unchanged. MCP's other
way to connect, over HTTP, is not offered, for the same rule.

A second Chimera of the same user can serve beside the first under another
name: the environment variable `CHIMERA_MCP_NAME`, set to the same word for
that Chimera and for its `chimera-mcp`.

A user sets it up once in their agent. The dialog shows the line to copy, for
example for Claude Code:

```sh
claude mcp add chimera -- /path/to/chimera/bin/chimera-mcp
```

### After an update

Each nightly is a new folder, so the agent's set-up keeps naming the
`chimera-mcp` of the Chimera that was current when it was made. Its tools are
compiled into it: an old one does not offer the tools added since, whatever
window it reaches. An agent once spent a session working round tools it did
not know were there (issue 571). So the two programs say their builds to each
other when they connect (2026-11-12):

- `chimera-mcp` sends its build and the names of its tools in its greeting;
  the window answers with its own, and the path of its own `chimera-mcp`.
- When the builds differ, every answer the agent gets ends with a warning:
  both builds, the tools one side has and the other does not, and the
  `chimera-mcp` to point the set-up at. A `chimera-mcp` from before
  2026-11-12 says no build; the window then adds the warning itself, so even
  an old one is told.
- `server_info` reports `chimera_mcp_build` ("older" for one from before
  2026-11-12), `chimera_mcp_up_to_date`, `chimera_mcp_path` (the path of this
  Chimera's matching `chimera-mcp`), and `chimera_mcp_connected_path` (when
  known). When the builds differ, `server_info` also includes
  `chimera_mcp_missing_tools`, `chimera_mcp_extra_tools` (when non-empty),
  and `chimera_mcp_mismatch` (issue 876).
- `status` in the window also includes `chimera_mcp_mismatch` (with both
  builds, both paths, `tools_reported`, `missing_tools`, `extra_tools` when
  non-empty, and `warning`) whenever the connected `chimera-mcp` is from a
  different build, and omits it when builds match (issue 876).
- `chimera-mcp --version` prints its build without a window running.
- The warning is in the instructions `chimera-mcp` gives at `initialize`
  too: it reaches the window then, when one is serving, so the agent knows
  before its first call.
- The window sends its tools whole in its greeting, and `chimera-mcp` lists
  those in place of its own while it is connected, passes on a call to a
  tool only the window has, declares that its list can change, and sends
  `notifications/tools/list_changed` when the window's tools differ from
  what it listed. An older `chimera-mcp` than the window can then still use
  the window's newer tools (once it is from 2026-11-12 or later).
- Tools > MCP Server... says where the connected `chimera-mcp` is and its
  build, and when that is not this Chimera's build, to set the agent up
  with the command shown and restart the agent's program.

After an update, run the set-up line again from Tools > MCP Server... (with
`claude mcp remove chimera` first for Claude Code) and restart the agent's
program.

## Tools > MCP Server...

One dialog, usable at any time while Chimera runs:

- **Start / Stop.** The server always starts stopped when Chimera starts; its
  state is never remembered. Stopping it ends any call in progress with an
  error to the agent.
- **State.** Stopped, waiting for an agent, or connected, with the name and
  version the agent's program gives.
- **Allow the agent to make changes.** A tick box, remembered and applied
  every time the server is started (user-decided, 2026-10-22, issue 355; it
  was off at every start, and an agent's run stopped at its first change
  until someone ticked it again). Unticked, the agent can only look. Ticked,
  it may edit input, move the playback position, write memory, and save and
  close the project.
- **Choose Tools...** Which of the tools the agent sees and may call, ticked
  by area. Every tool is ticked until the person unticks it. See "Choosing
  the tools" below.
- **The log.** One line per call: time, tool, arguments (shortened), result
  or error, how long it took. It can be saved to a file.
- **The set-up line** to paste into the agent, with a button to copy it.

While the server is started the main window's title says "MCP server
started" and the menu item's icon carries a green dot, so it cannot be left
on unnoticed.
Closing the dialog does not stop the server; closing Chimera does.

Chimera started with `--mcp-server` starts the server at launch, as pressing
Start does, and `--mcp-allow-changes` beside it ticks the box for that run
without remembering it. They exist for runs nobody clicks in (the tests use
them). Nothing else starts the server, and only the person's own tick is
remembered.

## Choosing the tools

The server in the window offers 57 tools. A person may want an agent to have fewer:
a smaller list costs the agent less to read, and keeps it away from what the
person does not want it to touch (issue 732). The owner decided on
2026-12-07 that Chimera itself chooses, so it holds for every agent's
program.

- **Where.** Tools > MCP Server... > Choose Tools... lists the tools with a
  tick box each, grouped by area: status, controls and pictures; movie input
  and playback; branches, markers and snapshots; memory, registers and
  properties; RAM search; Lua; projects and cores. An area's own box ticks or
  unticks all of its tools; All and None do every tool. A tool that changes
  things is marked so: it is still refused unless "Allow the agent to make
  changes" is ticked as well.
- **What the agent sees.** A tool that is unticked is not in the list the
  agent's program is given (`tools/list`). A call of it all the same (an
  agent that listed the tools before, or a `chimera-mcp` older than this
  change) is refused with an error that names Tools > MCP Server... >
  Choose Tools..., and the window's part is never asked to run it.
- **At once.** A change applies at once, whether the server is started or
  not. With an agent connected, the window sends `chimera-mcp` its list
  again, and `chimera-mcp` tells the agent's program
  `notifications/tools/list_changed`, which every version of the protocol
  it speaks has (2024-11-05 and later); the agent's program then asks for
  the list again. A `chimera-mcp` from before this change does not pass the
  new list on, but the window still refuses what is unticked. The log has a
  line for each change, with how many tools are on.
- **Kept.** The choice is in Chimera's settings (`mcp.toolsOff`), not in the
  project, and holds for every project. What is kept is the list of tools
  turned off, so a tool added in a later version of Chimera is on until the
  person turns it off. A name in the list that this Chimera has no tool of
  is kept and does nothing.
- **Not a lock against Lua.** A Lua script can load a settings file
  (`chimera.configFiles.loadFrom`) and so change this choice too. An agent
  that may use `run_lua` or `lua_script` could turn tools back on that way.
  To hold an agent to the ticked tools, leave those two unticked as well
  (they also need "Allow the agent to make changes").
- **Without a window** there is nothing to choose: `chimera-mcp --cores`
  offers every tool of its own, as before.

## What protects the person's work

- With the tick box off, every tool that changes anything is refused, and the
  refusal says which tick box allows it.
- Every edit the agent makes is an ordinary TAStudio edit: it appears in the
  piano roll and in the undo history, and can be undone.
- Before the agent's first change after the server is started, a branch of
  the movie as it was is saved, with a note saying so and the time. If the
  branch cannot be saved, nothing is changed: every change is refused until
  the server is stopped and started again. The engine holds this rule, not
  the window, so no path around the window's code skips it.
- With changes allowed, the agent can save the project to a file it names
  and close it (issue 355). Nothing asks: a file that is already there is
  not replaced unless the agent says `overwrite`, and changes that are not
  saved are lost only when it says `discard_unsaved`. No branch is saved
  before these two, since they change no input: one would itself have been
  an unsaved change.
- A memory write is not input: a movie cannot reproduce it. It is reported in
  the log and in `status` from the first write on, with the frame. It also
  lasts only until the machine goes back before it: a seek back, a branch or
  a rewind loads a state from before the write, and the movie replays
  without it. The answer of the call during which that happened says so
  ("the memory writes made on frames 1200-1260 were thrown away: the machine
  was put back on frame 1100"), once, so the agent does not take a write
  that is gone for one that did nothing (issue 571). A load onto the frame of
  a write undoes it too: that frame's state was kept when the machine
  arrived there, before the write. `freeze` holds a value through all of
  this instead.
- What the agent was told about one machine stays with that machine: when a
  project is closed and another opened (in the window or without one), the
  first write, the watches, the condition `advance_until` waits for and the
  search all start again. The sandbox puts a core's memory at the same
  address every time, so this goes by the session, not by the memory.
- An answer finished after its agent's program has gone is not sent to the
  next one to connect (every program numbers its calls from 1).

## The tools

Names and parameters are a sketch until built. "Changes" marks the tools the
tick box governs.

Looking:

| Tool | What it does |
| --- | --- |
| `status` | Core, game, frame, movie length, picture size, frame rate, whether changes are allowed, whether the core has stopped, and with `controls` the names of the controls plugged in (left out unless asked since issue 571: the call an agent makes most is shorter without them). In the window also: the project's file and whether it is saved, whether the machine is paused, the speed measured, the project's files with their paths, each firmware file in use with its path and where it was found (the project's own, a file chosen for the core before, or the Firmware folder), and `chimera_mcp_mismatch` when the connected `chimera-mcp` is from another build (issue 876). |
| `controls` | The machine's buttons and axes by name, with each axis's rest value, and the lowest and highest value it takes (`min`, `max`) where its package declares them (issue 731). |
| `get_input` | The movie's input over a range of frames. With `with_polled: true` (issue 709; off when left out, and the answer is then as it was before issue 691) it also has `polled`, one value for each line (issue 691): `false` for a frame the core called a lag frame, `true` for one it did not, `null` not known. What a lag frame is, is the core's to say. Most cores mean the game did not read its input there, so input written there changes nothing; some mean a frame that drew no new picture, and a setting of the core may choose (Dolphin's Lag frames setting is "picture" unless changed, and its "controller" marks almost no frame). Chimera passes on what the core says. The engine notes it for every frame of the movie it runs, a seek's replay too, and forgets it from an edited frame on. So `null` means the frame has not run in this session since its input, or an earlier frame's, last changed, or that the core cannot say. A project opened on the saved states of an earlier run starts with `null`, and a seek may load a saved state instead of running the frames; `advance_until` from before them runs them. With and without a window. |
| `screenshot` | With `layers` `with_lua`, the picture as the window shows it: the game, the padding a script asked for and everything Lua draws, brought back to the game's own pixels, with the padding on each side said, so the agent can see its own overlay (issue 571; window only, the window grabs it). Otherwise the picture of the current frame as a PNG, optionally scaled down, with whether it is blank: its commonest colour and how much of it that colour covers (one colour over 99% or more is blank). `region` crops it first; `pixels` answers the colours of the pixels named, as #RRGGBB, and with `image` false no picture is sent (issue 571). |
| `get_pixels` | The picture of the current frame as raw pixels (issue 731): width, height, stride and format (`rgba`, or `bgra`), four bytes a pixel, rows from the top, alpha always 255. As base64 text in the answer, or written into a block of shared memory that the answer names (`transport` `shared_memory`). `region` sends a part only. With `follow`, every later answer that lands on a frame (`status`, `seek`, `advance_until`, `load_branch`) carries the picture too, as `pixels`. With and without a window. See "A program of your own". |
| `draw` | Draws over the picture in the window, as a Lua script's `gui` functions do: text, lines, rectangles, boxes, ellipses and pixels, with colours (issue 731). Gone when the machine moves to another frame, unless kept; `clear` takes it all away. Display only. Window only. |
| `list_memory` | The memory domains and address buses, with sizes. |
| `read_memory` | Bytes or typed values at an address. |
| `registers` | The CPU registers, where the core gives them; `names` reads only those, and a name the core has not is refused with the names it has. A core that names its registers' roles (`GetRegisterRoles`, issue 571) adds them: the program counter, the stack pointer and the flags, with the segment paired with each and the linear address on a segmented processor. |
| `trace_memory` | Who reads, writes or runs an address (or up to 64 from it): watches it, plays some frames of the movie's own input aside and puts the machine back, and lists each hit with its frame, value, size and - for a core that says (`GetMemoryCallbackPc`) - the instruction that made it, and every register if asked. A script watching the same place keeps its watch: the engine counts who watches what. Scripts hear none of the frames played aside (issue 571). |
| `trace_cpu` | The core's own trace of the instructions it runs over some frames played aside, filtered by text, for a core that keeps one (issue 571; it was "not planned" before). |
| `list_properties` / `get_property` | A game core's named values (docs/game-cores.md). |
| `list_branches` / `list_markers` | The project's branches and markers. |
| `server_info` | This build, the folder it runs from, the path of the matching `chimera-mcp` (`chimera_mcp_path`), the connected `chimera-mcp`'s path and build (and `chimera_mcp_missing_tools`, `chimera_mcp_extra_tools`, `chimera_mcp_mismatch` when builds differ, issue 876), and the folders for projects, cores, firmware and Lua scripts. Without a window: the build and the folders it was started with. |
| `pause` | Pauses the machine and says the frame. |
| `lua_functions` | Chimera's Lua functions as the Lua Console documents them: name, parameters, what each returns and does. By library, or by words. The library `core` holds the open core's own functions, in its package's words (issue 711). Window only. |
| `list_cores` / `describe_core` | The core packages in the cores folder, with the machines each is and the kinds of file it opens; and what one declares: settings, firmware, file slots. |
| `watch` | Names up to 32 memory values or properties; `status`, `seek`, `advance_until` and `load_branch` then carry their values every time. An empty list ends it. |
| `list_freezes` | The values held now (Chimera's freezes, the person's own from the Cheats window among them): each one's index, place, value, whether it is on, and its condition. |

Every address a tool takes can be a number or hex text (`"0x2E329"`), and
the answers that give an address give it in hex too (`address_hex`): a slip
between decimal and hex sent a person to the wrong place once (issue 571).

RAM search (the agent's own search, separate from the RAM Search window):

| Tool | What it does |
| --- | --- |
| `search_start` | Starts a search over a domain with a value size of 1, 2, 4 or 8 bytes, aligned or at every address (`misaligned`), over the whole domain or parts of it (`ranges`, widened to whole 8-byte blocks). Every address is a candidate; its value is remembered, and every frame the machine runs counts its changes. |
| `search_filter` | Keeps the candidates that compare as asked: the value now, the previous value, the address, the number of changes, or the difference, with a value or with each one's previous value; equal, different, greater, less, or different by so much. Values unsigned, signed or float. `previous` sets what a previous value is from then on: the last search's (the usual), the original, the last frame's, or the one before the last change. |
| `search_results` | The candidates left, lowest address first, with the value now, the previous one, the difference and the count of changes, up to a limit; where they lie (`clusters`), and the distance that most often separates one from the next (`stride`), a table's record size when they are a field of each record. |
| `search_undo` | Takes the last filter back. |
| `search_steps` | Several rounds in one call: each step goes to its frame, as `seek` does, and filters there. Changes, since it moves the playback position. |

The search is the engine's own, the one the RAM Search window uses (issue
571 asked for all of it): before each filter it catches up with what was
written or loaded since the last frame, which counts as one change, and a
seek forward over kept states loads one rather than running the frames, so
the frames it skips are not counted one by one.

The way it is used: start a search, have the game change the thing looked for
(`seek` to another frame, or the person plays), filter for "different" or
"greater", and repeat until few addresses are left. It only reads, so it
needs no permission. One search at a time; it ends when the project is
closed or the server is stopped.

Changes:

| Tool | What it does |
| --- | --- |
| `seek` | Moves the playback position to a frame, back or forward, and answers when the machine is there. With `extend`, a frame past the movie's end is reached by adding empty frames first, one step in the undo history (issue 571). |
| `try_input` | Plays some frames from where the machine is with input given in the call (input lines, each frame's controls by name as `set_input`'s `inputs`, or buttons and axes held), never written into the movie, reads the values asked for (after every frame if asked) and the picture, then puts the machine back exactly as it was: the movie, its length, its saved states and the playback position are not touched (issue 571). The engine runs the frames as a script's show_future does. |
| `snapshot` / `restore` | Keeps the machine as it is, memory writes and all, by an id, and puts it back on that frame later, without changing the movie: the Lua Console's memorysavestate, for an agent (issue 571). |
| `advance_until` | Plays the movie forward until a memory value or a property meets a condition (equal, greater, changed, ...) and stops on that frame. With `length`, "changed" watches that many bytes and stops when any of them changes: the frame something starts to move, with no byte known yet (issue 571). It stops at the movie's end or after `max_frames` otherwise, and says which. |
| `diff_memory` | Goes to frame_a, then to frame_b, as `seek` does, and lists each run of bytes of a range that changed between them, what it was and what it became; up to 16 MiB, the first 200 runs. It leaves the machine on frame_b. |
| `set_input` | Replaces the input from a frame on, one line a frame as `get_input` returns them, in printable ASCII; or, with `inputs` (issue 731), each frame's controls by name: the buttons pressed and the analog controls' values (sticks, triggers, mouse axes), every control not named released or at rest. Past the movie's end it adds frames, starting at most 100000 frames past it. With `with_polled: true` its answer has `polled` for the lines written, as `get_input` gives it (`null` until the machine runs them with their new input), and `polled_before`, the same just before the edit, which shows the lines that went on lag frames (issues 691 and 709). |
| `set_buttons` | Presses or releases buttons, and sets axes, by name over a range of frames. Controls not named keep what they had. An axis's value must be in its range, as `controls` gives it, and one a movie's line can hold (-9999 to 99999); a wider value used to make a line of another shape (issue 731). Like `set_input` it starts at most 100000 frames past the movie's end. A movie made with an older package may not have a column for a control (its LogKey does not name it): without a window the control is added to the movie, a column on every line; with the window the call is refused and says which control. |
| `press_buttons` | Presses buttons on a schedule: each press its buttons, its frame (or so many frames from the frame the machine is on) and how long it is held. All of it is written into the input as one step; buttons not named keep what they had. |
| `capture_series` | Plays the movie and takes a picture on each of `count` frames, `every` frames (or seconds of the machine's own time) apart. Past the movie's end empty frames are added first, one step. Each picture says whether it is blank; with `folder` each is also written there as a PNG at its own size, and a file already there stops the series before it starts. |
| `insert_frames` / `delete_frames` | Changes the movie's length at a frame. |
| `undo` | Undoes the last step of the undo history, the same as Edit > Undo. |
| `save_branch` / `load_branch` | Keeps or restores a branch. |
| `add_marker` | Places a marker with a text. |
| `write_memory` / `set_property` / `set_register` | Writes to the machine. Reported as said above. |
| `freeze` / `unfreeze` | Holds a memory value (with a condition if asked: only while the value now compares so) or a property, written before every frame the machine runs, a seek's replay included, so it survives going back; or lets go of one by its index, its place, or all. These are Chimera's freezes (Cheats): never saved, never in the movie. In the window the person sees them in the Cheats window: the engine's list is read back into the window's after every call that changed it, so the window keeps them when it puts its list back on the machine (a restart). |
| `resume` | Lets the machine run, as unpausing does; past the movie's end each frame played is added to it. Window only. |
| `save_project` | Saves the project where it was saved, or at a path (a relative one is in the Movies folder; without a window, the path must be inside the work folder). A file already there is replaced only with `overwrite`. |
| `create_project` | Makes a project and opens it, as the New Project window does: the agent gives the core, the machine, the game's files (by slot, or each put where its kind of file goes), settings and firmware. The core's suggested settings for the game are applied first, as on that window's settings page. `renderer` in the settings is one of the machine's renderers; the setting that chooses the machine is refused there, with a pointer to `system`. Firmware is looked for where that window looks and in a folder the agent names; when some is missing nothing is made, and the answer lists each file missing, the files that would do, and where it looked. A project with unsaved changes is replaced only with `discard_unsaved`. Window only; without a window, `open_game`. |
| `run_lua` | Runs Lua in the Lua Console, where the person sees it, and answers what it returned (a table as a list or an object) and what it printed. Every Lua function is there. With `script` (a running or paused script's name or path from `lua_scripts`), runs with live read/write access to that script's local variables, local functions and registered-callback upvalues, falling back to globals, without stopping or disturbing the target script if the snippet raises an error (issue 876). It runs as a script does, in a coroutine of its own; the functions that wait for a frame are refused, as on the console's input line. Code still running after `seconds` (10 when not given, at most 300) is stopped with an error, so a loop that never ends cannot hold the window (issue 571). With `frames`, the code may wait for frames: it runs as a script, the movie is played up to that many frames for it (as advance_until plays, never past the end), and the answer comes after them with what it returned if it ended, or that it was stopped still waiting (issue 571). Window only. |
| `lua_input` | Sends host keyboard and pointer input to running Lua scripts (`input.get`, `input.getmouse`, `input.get_pressed_axes`) without touching game controllers (issue 876). Supports one-shot `press` keys and `mouse.click`, sustained `keys_down` / `keys_up` and `mouse` (`x`, `y`, `buttons`, `wheel`, `wheel_delta`), and `clear` to release agent keys and restore the window's real pointer. Works while emulation is paused (`yields`, default 1, runs `emu.yield` turns so paused scripts receive the input; taps release and run one more yield turn) and while advancing frames (`frames`, 1 to 600). Agent input is cleared automatically when the agent disconnects or the server stops. Window only. |
| `lua_script` | Starts a script file in the Lua Console, as File > Open Script does, or stops it; answers whether it runs and what the console printed since the agent last asked, and for a script that failed to start or stopped on an error, the error with its line (issue 571). Window only. |
| `lua_console` | What the Lua Console printed, whoever wrote it, from a numbered line on (the last 2000 kept), and the number to ask from next: the agent can read the person's scripts too (issue 571). Window only. |
| `lua_scripts` | The scripts in the Lua Console's list, the person's and the agent's: each one's file, whether it runs, is paused or is stopped, and the error it last stopped on. Window only. |
| `close_tastudio` | Closes the project and its machine. Unsaved changes are lost only with `discard_unsaved`. Window only; without a window, `close`. |

Each call that edits the input is one step in TAStudio's undo history, named
"Agent: ...", so a person can undo an agent's edit as they undo their own.
Every step that changes the movie's length says the length before and after,
and that the project now has unsaved changes (issue 571).

`advance_until` plays the movie's own input and never past its end, so it
adds no frames. With `watch` it answers "on which frame does this value first
become that" in one call instead of one call a frame.

Without a window only:

| Tool | What it does |
| --- | --- |
| `open_game` | Starts a project from a core and game files, with an empty movie. |
| `open_project` | Opens a `.chimeraProject`; its files must be the ones it records. |
| `export_movie` | Writes the input alone as a movie file, inside the work folder. |
| `close` | Closes the machine. |

## A program of your own (issue 731)

The server is not only for AI agents. Any program that starts
`chimera-mcp` and writes the same lines can drive Chimera: a bot that
searches for a route, a learning program, a tool with windows of its own.
Issue 731 asked for what BizHawk's external tools have for that: the picture
fast enough to look at every frame, drawing over it, and every analog
control. The owner decided on 2026-12-09 that the MCP server gives these,
not a new way to load code into Chimera (a plugin). Such a program is always
a program of its own, in its own process; Chimera never runs it.

### The picture as pixels

`get_pixels` answers the frame the machine is on as raw pixels: `width`,
`height`, `stride` (the bytes of a row), `format` and `frame`. Each pixel is
four bytes, red, green, blue and alpha (`format` `bgra`: blue, green, red,
alpha), rows from the top, alpha always 255. `region` gives a part only.
Two ways:

- `transport` `base64` (the usual): the pixels are in the answer, as base64
  text in `data`. Simple, and it works anywhere a program can read the
  answers, but every pixel travels as text through two pipes.
- `transport` `shared_memory`: the pixels are written into a block of shared
  memory on the same computer, and the answer says where: `name`, `size`,
  `offset` (where the rows start) and `sequence`. Only those few numbers
  travel. The block is made once, for the largest picture the core declares,
  and kept until the server stops (without a window, until `chimera-mcp`
  ends); a picture larger than it gets a new block under a new name, so a
  program reopens the block when the name changes. It is the computer's
  own: a file under `/dev/shm` on Linux, a named mapping on Windows, POSIX
  shared memory on macOS, open to the same user only. As with the pipe,
  nothing here is a network.

The block starts with 64 bytes that say what is in it, every number
little-endian:

| Offset | Size | What |
| --- | --- | --- |
| 0 | 8 | `CHIMPIX1` |
| 8 | 4 | the header's size, 64: where the rows start |
| 12 | 4 | the block's size |
| 16 | 8 | the sequence: odd while a picture is being written, even once it is whole, 2 more each time |
| 24 | 8 | the frame the picture is of |
| 32 | 4 each | width, height, stride |
| 44 | 4 | `RGBA` or `BGRA` |
| 48 | 4 | the bytes of the picture |

A picture is written only while a call is being answered, so a program that
reads after the answer has it whole: the header's sequence is the answer's.
A program that reads at other times reads the sequence, the rows and the
sequence again, and keeps the rows only when both are the same even number.

**One call a frame.** `get_pixels` with `follow` true also says: from now
on, every answer that lands the machine on a frame - `status`, `seek`,
`advance_until`, `load_branch` - writes the picture as this call asked and
carries its facts as `pixels`, as `watch` makes them carry values. So a
`seek` one frame on is the step and the look in one call. `follow` false
ends it, and so does stopping the server.

On Linux and macOS a block's name outlives the program that made it until
it is removed. Chimera removes it when the server stops and when Chimera or
`chimera-mcp` ends, but one that is killed leaves it behind (in `/dev/shm`
on Linux) until the computer restarts.

### Drawing over the picture

`draw` puts the program's own text, lines, rectangles, boxes (by two
corners), ellipses and pixels over the picture in the window, in the
machine's pixels as a Lua script's `gui` drawing is, and drawn by the same
code, over what scripts draw. Colours are `"#RRGGBB"`, `"#AARRGGBB"`, a
number `0xAARRGGBB` as Lua's, or `""` for none. What is drawn goes when the
machine moves to another frame, as a script's does, unless it is drawn with
`keep`; `clear` takes everything away, and so does stopping the server. At most 10000 shapes are kept of
each kind; past that the oldest go, and the answer says how many.

It is for the person watching only. Nothing drawn is part of the machine,
the movie or the game's picture: `get_pixels` and `screenshot` do not have
it, `screenshot` with `layers` `with_lua` does, and so do Encode Video's
Capture Lua and Capture OSD, as they have a script's drawing. With no window
(`chimera-mcp --cores`) there is nothing to draw on, and `draw` is not
offered. A graph of the program's own is a list of lines; a picture of its
own is not offered yet (Lua's `gui.drawImage` takes a file).

### Every control, frame by frame

`set_input` takes `inputs`, one object a frame, in place of the movie's
lines: `{"buttons": ["P1 A"], "axes": {"P1 X": -64, "P1 Trigger": 200}}`.
Every control not named is released, or at rest. Analog controls are
whatever the core's package declares as axes - sticks, triggers, a mouse's
movement, paddles - by the names `controls` gives, which also gives each
one's rest value and range. A value outside the range is refused and the
range said. `try_input` takes the same `inputs` (the last one held for the
frames after it), and `set_buttons` sets axes over a range of frames as it
always did, now checked the same way.

### Threads

Nothing is needed in Chimera for a program's worker threads: the program is
its own process and runs as many threads as it likes. What it must keep in
order is its own conversation with `chimera-mcp`: one line out, one line
back, as in the example. Calls may be sent from several threads at once
(`chimera-mcp` runs each on a thread of its own, see "A slow call does not
hold up the others"), but the machine runs one call at a time between two
frames, so a second call only waits for the first.

### An example: a bot's loop

In Python, the program starts `chimera-mcp`, asks for the picture through
shared memory with every step, and then, frame after frame, reads pixels,
decides, writes the frame's input and steps on. It works on the project
open in the window, whose server must be started with "Allow the agent to
make changes" ticked (`set_input` and `seek` change the movie). Without a
window, give `chimera-mcp` `--cores`, `--work` and `--files`, call
`open_game` first, and leave out `draw`.

```python
import json, subprocess
from multiprocessing import shared_memory

chimera = subprocess.Popen(["/path/to/chimera/dll/chimera-mcp"], stdin=subprocess.PIPE,
                           stdout=subprocess.PIPE, text=True, bufsize=1)
sent = 0


def send(method, params):
    global sent
    sent += 1
    chimera.stdin.write(json.dumps({"jsonrpc": "2.0", "id": sent, "method": method, "params": params}) + "\n")
    chimera.stdin.flush()
    return json.loads(chimera.stdout.readline())["result"]


def call(tool, **arguments):
    result = send("tools/call", {"name": tool, "arguments": arguments})
    text = result["content"][0]["text"]
    if result["isError"]:
        raise RuntimeError(text)
    return json.loads(text)


send("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "my bot", "version": "1"}})
frame = call("status")["frame"]
shot = call("get_pixels", transport="shared_memory", follow=True)
block = shared_memory.SharedMemory(name=shot["name"])  # Python 3.13 and later: add track=False
while frame < 10000:
    if shot["name"] != block.name:  # a larger picture got a new block
        block = shared_memory.SharedMemory(name=shot["name"])
    at = shot["offset"] + 50 * shot["stride"] + 100 * 4  # the pixel at x 100, y 50
    red, green, blue = block.buf[at], block.buf[at + 1], block.buf[at + 2]
    right = green > 128  # the bot's decision
    call("set_input", frame=frame, inputs=[{"buttons": ["P1 Right"] if right else [], "axes": {}}])
    call("draw", shapes=[{"kind": "text", "x": 2, "y": 2, "text": "right" if right else "wait", "color": "#FFFF00"}])
    shot = call("seek", frame=frame + 1)["pixels"]
    frame += 1
```

Before Python 3.13, on Linux and macOS, Python's `SharedMemory` removes a
block it opened when the program ends, as if it had made it, and Chimera's
next picture then has nowhere to go. Call
`multiprocessing.resource_tracker.unregister(block._name, "shared_memory")`
after opening it, or use 3.13's `track=False`. Without Python, the block is
`/dev/shm/<name>` on Linux, opened with `shm_open("/<name>")` on macOS,
and `OpenFileMapping` of `<name>` on Windows.

### How fast

Measured on 2026-12-09 on jaffanator01 (Ubuntu 24.04 in a container, no
graphics card in use: Dolphin drew with its software renderer) with a
Python client like the one above, in steps a second; each line is 300
steps (Dolphin 60):

| Picture | Where | `get_pixels` base64 | `get_pixels` shared memory | `seek` a frame on with the picture, base64 | the same, shared memory | `set_input` and `seek`, shared memory | `seek` alone |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 128x120 (synthetic core) | no window | 327 | 872 | 352 | 1167 | 1401 | 1566 |
| 256x224 (Snes9x) | no window | 121 | 966 | 95 | 303 | 230 | 313 |
| 640x448 (Dolphin, GameCube) | no window | 26 | 345 | 21 | 74 | 57 | 8 to 47 |
| 128x120 (synthetic core) | window | 148 | 205 | 115 | 80 | 46 | 55 |
| 256x224 (Snes9x) | window | 69 | 199 | 51 | 65 | 41 | 48 |
| 640x480 (Dolphin) | window | 14 | 192 | 12 | 65 | 40 | 50 |

So with shared memory the picture costs about what the step costs without
it: without a window a bot runs about as fast as the core does, and in the
window at 40 to 65 frames a second, whatever the picture's size. Base64
falls with the picture's size (26 a second at 640x448). The window was
shown offscreen, drawn by Qt's software renderer; on a desktop with a
graphics card it was not measured. Runs differ by up to a third from one
to the next (the machine is shared), and Dolphin's own speed varied the
most. A picture of 1920x1080 was not measured: no core here drew one
without a graphics card.

Before the engine woke the window when a call came in, the window's
synthetic core gave 62 `get_pixels` a second through shared memory and 21
bot steps; with it, 205 and 46.

### What it still cannot do that BizHawk's external tools can

BizHawk loads an external tool into its own process, as a .NET library with
a window inside BizHawk, and calls it every frame (ApiHawk). Chimera does
not load anyone's code (owner, 2026-12-09), so:

- The program asks and Chimera answers; Chimera does not call the program
  on every frame while the machine plays by itself. A program that wants
  every frame steps the machine (`seek` a frame on), and each step is a
  round trip between two processes. `resume` plays at full speed, but
  nothing is sent to the program while it does.
- No callbacks reach the program when memory is read, written or run, or
  when a frame starts or ends. `trace_memory` plays frames aside and lists
  what touched an address, after the fact; live callbacks are Lua's
  (`event.onmemorywrite` and the others).
- Input goes through the movie: `set_input` writes it, and `try_input`
  plays it without writing it. There is no `joypad.set` that holds for the
  next frame only while the movie plays on; Lua's `joypad.set` has that.
- The program's window is its own, not one docked in Chimera's Tools menu.
- `draw` has text, lines, rectangles, boxes, ellipses and pixels; Lua's
  `gui` also has polygons, curves, pie slices and pictures from files.
- No sound: nothing gives the program the machine's audio.

## Where the code lives

- **In the engine (C++):** the protocol, the pipe, the list of tools, the log,
  and every tool that only needs the machine: memory, registers, properties,
  pictures, RAM search, conditions. This part is the same with and without a
  window.
- **In the window:** the dialog, and the tools that must go through
  TAStudio so the person sees them and can undo them: input edits, seeking,
  branches, markers. They call the same editing functions the piano roll
  itself calls.
- **How a call runs in the window.** A thread in the engine reads the pipe.
  The window's main loop asks the engine once per pass whether a call is
  waiting, and the engine wakes it when one comes in (`ce_mcp_on_call`,
  issue 731: it used to look sixty times a second, which cost a program
  that calls once a frame up to 16 ms a call); the engine answers the calls it can itself and hands the others to
  the interface. So every call runs on the thread that runs the machine,
  between two frames, never beside it. One call runs at a time. While the
  server is started the loop looks for a call 60 times a second; that, and
  `status` called 2 or 20 times a second while a demanding machine plays,
  were measured to cost no frames (issue 774, docs/design-principles.md). A call that
  arrives while another runs waits for it; when the one running has run for
  10 seconds (a `capture_series` of many frames), the call waiting is
  answered at once that Chimera did not run it and which call it is still
  running; and any call that has waited 25 seconds is answered that it was
  not run (issue 693: such a call used to wait until the agent's program gave
  up on it). The answer says what holds Chimera, as far as the server knows
  (issue 808): the call it is still running, and whether that call's agent
  cancelled it or has gone; the copy of the work it keeps before the agent's
  first change; or, when no call of an agent is running, how long the window
  has not looked for calls, as it is busy with work of its own. It used to
  say "A dialog may be open" even when no dialog was.
- **A slow call does not hold up the others** (issue 693). `chimera-mcp`
  answers what is not a tool call (`ping`, `tools/list`) at once, and runs
  each tool call on a thread of its own, so a call still running holds no
  other line back; its answer, an error too, goes to the agent's program
  when it ends. Before, it answered one line at a time: a `capture_series`
  that ran for 138 seconds and then failed was given up on by the agent's
  program after 60, and every call after it, `status` too, waited behind it
  until each was given up on in turn.
- **A call the agent's program gives up on is stopped.** Its program sends
  `notifications/cancelled`; `chimera-mcp` stops waiting, sends no answer
  (as the protocol asks), and tells the window, which does not run the call
  if it has not begun. A call that moves the machine (`seek`,
  `advance_until`, `capture_series`, `search_steps`, `diff_memory`) is
  stopped where it is, between two frames. A call that only waits for the
  window to read something (`screenshot` with `layers` `with_lua`, waiting for
  the window to draw) is no longer waited for: the window answers it and runs
  the next call (issue 808). Others, such as `try_input`, the traces, `run_lua`
  and the tools that change the movie, run to their end. The log says so.
- **An agent's program that goes frees the server** (issue 808). When
  `chimera-mcp` ends, or its connection drops, the calls the window still runs
  for it are treated as cancelled, as above, and stay in the log, and are
  named to a call that waits, until the window has answered them. When the
  agent's program closes `chimera-mcp`'s input, `chimera-mcp` gives the
  calls it still runs 10 seconds, and writes their answers, as a program may
  send its lines, close its side and still read; then it cancels those still
  running and ends. Before, it waited for them without end, and a call the
  window never answered kept it running and connected, so the next
  `chimera-mcp` was refused as "another agent". The window knows each call it
  runs by a number of the engine's own, never given to another call, so a
  late answer to a call it let go of is not taken for a later call's.
- **The picture as the window shows it** (`screenshot` with `layers`
  `with_lua`) is taken when the window next draws. A minimized or hidden
  window does not draw: it is refused at once, and a picture that has not
  come within 5 seconds is given up on, with an error that says so (issue
  808). Before, such a call waited for ever, and every later call waited
  behind it until a person stopped and started the server.
- **A long call says it is still running**, to an agent's program that asked
  for progress (a `progressToken`): `notifications/progress` every 10
  seconds, with the seconds it has run. Some programs wait longer for a call
  that does.
- **Without a window** the machine is `chimera-mcp`'s own and runs one call
  at a time: a call that waits 25 seconds for it (or its own `timeout_ms`,
  whichever is shorter) is answered that the machine is busy. `ping` answers
  at once, and `status` also answers at once while a call is running with
  live progress (`busy: true`, `tool`, `stage`, `frame`, `target_frame`,
  `elapsed_ms`, `stalled_ms`). `notifications/cancelled` stops a running
  multi-frame call between frames (`seek`, `load_branch`, `advance_until`,
  `try_input`, `capture_series`, `diff_memory`, `search_steps`,
  `trace_memory`, `trace_cpu`), and `notifications/progress` carries the
  live stage and frame count (for example
  `load_branch: seeking to branch frame 2210/3370 (10 s)`). Optional bounds
  and stderr heartbeats can be turned on with `--timeout <ms>`
  (`CHIMERA_MCP_REQUEST_TIMEOUT`), `--stall-timeout <ms>`
  (`CHIMERA_MCP_STALL_TIMEOUT`), `--heartbeat <ms>`
  (`CHIMERA_MCP_HEARTBEAT`), and per-call `timeout_ms` on any tool (issue
  897; all off by default).
- **Nothing system-specific.** No tool names a system, a control or a core.
  Names are whatever the opened core declares.

## One place that opens a project

The steps from a project to a running machine (check that every file is found
and matches its hash, check the core against the one the project names, check
the files against the core's slots, build the list of files the core sees,
start the machine with the project's settings) were written twice: in
`chimera-run.cpp` and in the window. The server would have been a third.

They are now one engine call, `ce_session_open_project` (engine.h;
docs/project.md, "One place starts the machine"). `chimera-run` and the
window use it, the two copies are gone, and the server will use it too.

The same will be done for finding firmware in the user's Firmware folder when
the windowless mode needs it; today only the interface knows how.

## Rules of the design

- **Few round trips.** Every call costs the agent time and money. That is
  why ranges are taken in one call, why `advance_until` and `watch` exist,
  and why a picture is sent only when asked for.
- **Small answers.** Memory reads and search results have a size limit and
  say when they were cut. Pictures can be scaled down.
- **Editing the past behaves as it does by hand.** Changing input before the
  current frame drops the saved states after it, as any TAStudio edit does.
- **Errors are the engine's own words.** A core that stopped, a refused
  write, a frame that does not exist are tool errors with the engine's text.

## Without a window

An agent can also work with no Chimera running at all. Started with a cores
folder, `chimera-mcp` reaches no window: it opens a machine of its own, in its
own process.

```sh
claude mcp add chimera-headless -- /path/to/chimera/dll/chimera-mcp \
    --cores /path/to/chimera/Cores --work /path/to/a/work/folder \
    --files /path/to/my/games
```

The agent then calls `list_cores` and `describe_core` to see what there is,
`open_game` (a core, the game's files by slot, settings, firmware) or
`open_project`, and after that every tool of the window: it writes input,
plays, looks, searches, undoes, branches. `save_project` and `export_movie`
keep the result, and a project saved this way opens in the window like any
other.

What is different from the window:

- **Nothing asks for permission.** The machine is the agent's own, so the
  tools that change things are not refused and no branch is saved first.
- **The movie is held by the engine**, with its own undo history (the last
  100 edits). There is no TAStudio, so nothing of TAStudio's is there: no
  markers of the movie's own, no recording mode, no lag log.
- **A branch keeps the input and the frame, not the machine's state.**
  Loading one plays its input to its frame.
- **A project is made with `open_game`, not `create_project`**: it takes
  the files by slot and the firmware by path, and asks the core for no
  suggestions.
- **Firmware is given by path**, a file for each firmware id
  (`describe_core` lists them), in `open_game` and `open_project`. It does
  not look in Chimera's Firmware folder or its settings; only the window
  knows those. The project `open_game` starts pins the firmware it was given
  (its SHA-1), as the window's projects do. `open_project` given firmware
  other than the pinned one, or none, opens the project anyway and says so
  in `warnings` (2026-10-18): other firmware is another machine, and the
  movie may desync.
- **One machine at a time.** Opening another closes the one before, without
  saving it. An open that fails gives the one before back, its unsaved input
  as it was and its machine started again from frame 0 (2026-10-18: it was
  lost). `export_movie` refuses a link.
- **What the core prints goes to standard error.** The core runs in
  `chimera-mcp`'s own process, and its standard output would be the agent's
  protocol stream: a line of it there broke the agent's reading of every
  answer after it (2026-10-18). `chimera-mcp` keeps standard output for the
  protocol and sends everything else to standard error.
- **Bounds, stall watchdog, and stderr heartbeats (issue 897).** All three
  are off by default (`0`) so slow cores are not interrupted unless asked:
  - `--timeout <ms>` (or `CHIMERA_MCP_REQUEST_TIMEOUT`): default time limit
    for each call in milliseconds. Any tool also accepts an optional
    `timeout_ms` argument that overrides this default for that call (`0`
    disables the default for that call).
  - `--stall-timeout <ms>` (or `CHIMERA_MCP_STALL_TIMEOUT`): stops a call if
    neither the emulated frame count nor the stage advances for that many
    milliseconds.
  - `--heartbeat <ms>` (or `CHIMERA_MCP_HEARTBEAT`): writes a progress line
    to standard error every `<ms>` milliseconds while a call is running.
  When a limit trips, `chimera-mcp` logs a diagnostic line to standard error
  and first requests a clean stop between frames (`ce_session_seek_stop` and
  per-frame checks in `try_input`, `advance_until`, `capture_series`,
  `diff_memory`, `search_steps`, `trace_memory`, and `trace_cpu`). A call
  stopped between frames returns a structured error JSON (`error` set to
  `"timeout"` or `"stall"`, `tool`, `stage`, `frame`, `target_frame`,
  `elapsed_ms`, `stalled_ms`, `recoverable: true`) and leaves the session
  usable. If a core hangs inside a single frame and does not return within
  the stop grace window, `chimera-mcp` asks miniBox (`wbx_stop_guest`) to
  halt the hung guest; if even that does not return, it marks the server
  wedged, returns `recoverable: false`, refuses later calls with
  `error: "wedged"` (while `status` still answers immediately with
  `wedged: true`), and exits without hanging when standard input closes.
- **Windows miniBox `%fs` lines on standard error.** On Windows 11 x64,
  stderr may print `miniBox: the OS does not keep the guest %fs ...;
  reinstalling it` or `miniBox: guest %fs was 0000000000000000 ... -
  something outside a fault took it`. Both messages are expected and
  harmless: Windows clears `%fs` on normal thread switches and miniBox
  restores the guest's thread pointer automatically on the next fault or
  system call. They are printed once per process and do not indicate a hang.

### Which files it may touch

An agent chooses every path it passes, so the limits are set when
`chimera-mcp` is started and cannot be changed by a call:

- core packages are read only from the `--cores` folder;
- games, projects, movies and firmware are read only from the folders named
  with `--files <dir>` (repeatable) and from the work folder;
- everything is written inside the work folder, `--work <dir>`;
- any other path is refused, also one that climbs out with `..` or through a
  link;
- a project's files are checked against the hashes it records, and a
  mismatch is an error, since there is no person to ask.

It downloads nothing. Games and firmware are the user's own files.

## How it is tested

- The shared project-opening call: the existing tests must give the same
  results as before, since `chimera-run` and the window both open every
  project through it. That includes the test that runs the whole product
  with the synthetic core (`tests/synth/`) and the interface tests.
- The server in the window, in the interface tests: start it, connect as an
  agent's program would, read input and memory and compare with what the
  window itself shows; with the tick box off an edit is refused; with it on
  an edit appears in the piano roll, a branch was saved first, and undo
  removes it; stopping the server ends the connection.
- The windowless mode: play a known movie through the tools and compare the
  memory, byte for byte, with what `chimera-run` produces for it.
- The tools turned off (issue 732): the engine's MCP test (the list, the
  refusal, the list sent again while connected), the view models' test (the
  ticks, and the setting kept and read back), and `mcp window tools off`,
  the window started with two tools off in its settings and the test agent
  finding them neither listed nor run.
- A program of its own (issue 731): `mcp-agent.py` asks for the picture with
  `get_pixels` in every mode (chimera-run's, the window's and
  `chimera-mcp --cores`) and compares it, pixel for pixel, with the
  screenshot and with the picture chimera-run wrote; reads it again through
  shared memory, its header and its rows; and has `status` and `seek` carry
  it with `follow`. In the window (`mcp window changes`) it draws, and the
  window's picture (`screenshot` `with_lua`) has the shapes on the frame
  they were drawn on, not on the next, and the kept one until cleared.
  The witness's `E:mcp:analog` opens a copy of the synthetic core with four
  analog controls, writes each frame's values with `inputs`, finds them in
  the movie's lines and, frame by frame, in what the core was given; and a
  value outside a control's range is refused.
- Calls nobody waits for any more (issue 808): `engine_mcp_let_go`, the
  engine's MCP test with a window of its own, has a `chimera-mcp` go while
  the window holds its call and checks that the next one's call runs at
  once; that a call waiting behind a held call is told which call holds
  Chimera and that its agent has gone; and that `chimera-mcp` whose input
  ends while a call is held answers the calls that end within the time it
  gives them, then cancels the held one and ends. `view models, mcp calls let
  go` runs the real `chimera-mcp` against the window's view models, with a
  window that never draws the picture: a cancelled `screenshot` `with_lua`, a
  `chimera-mcp` killed while one is held, late pictures that answer nothing,
  a `chimera-mcp` whose input is closed while one is held, and a last one
  that connects. Not on Windows, as the window's other MCP tests.
- Driving Lua scripts and build mismatch visibility (issue 876): `engine_mcp`
  checks `ce_mcp_program_path`, `ce_mcp_client_mismatch`, and `status`'s
  `chimera_mcp_mismatch` object across pre-2026-11-12, mismatched (reporting
  `missing_tools` and `extra_tools`), and matching clients. `view models,
  mcp lua driving` tests `run_lua` with `script` (coroutine stack locals,
  local functions, callback upvalues for event-only scripts, error isolation,
  unknown/stopped/ambiguous script errors) and `lua_input` (paused hotkey
  taps, pointer clicks, drags, wheel, `clear`, and sustained frame holds
  leaving game controllers untouched). `mcp window changes` drives all three
  features end to end against the real Chimera window and `chimera-mcp`.
- Headless timeouts, stall watchdog, heartbeat, mid-call cancel, and busy
  status (issue 897): `engine_mcp_headless_bounds` checks headless-only
  `timeout_ms` schema advertisement, invalid `timeout_ms` rejection,
  mid-call `notifications/cancelled` recovery, default and per-call
  `timeout_ms` (including `0` disabling the default), `stallTimeoutMs`
  ignoring steadily advancing work and firing once progress stalls,
  enriched `notifications/progress` with stage and frame, stderr heartbeat
  lines, immediate non-blocking `status` while busy, and single-frame wedge
  escalation, refusal, and non-hanging teardown. `mcp-agent.py` checks
  `timeout_ms` schema/validation and `--timeout` CLI parsing against the
  real `chimera-mcp` binary and synthetic core.
- Each check is broken on purpose once and seen to fail (docs/gates.md).
- Linux and the Windows build both.

## Order of work

1. One engine call that opens a project, used by `chimera-run` and the
   window.
2. The engine part of the server: protocol, pipe, log, and the tools that
   only look. `chimera-mcp` as the program in between. Tools > MCP Server...
   with start, stop, state and log.
3. The tools that change things, the tick box, the saved branch, undo.
4. RAM search, `watch`, `advance_until`.
5. The windowless mode and its file limits.
6. Release bundles, README, a note for the website.

The owner changed the order on 2026-10-12, once the window mode was complete
and tested on both systems: `chimera-mcp` ships in the release bundles now,
and the convenience tools and the windowless mode follow.

## Not planned

- Sound, video encoding. (CPU traces were here until 2026-11-12: the owner
  had `trace_cpu` added for issue 571.)
- A disassembler: no core here offers one (Lua's `emu.disassemble` says so),
  and a core would have to declare one first.
- More than one agent connected at once, or one agent on several Chimera
  windows.
- Any connection that is not local to the machine and the user.

## What was decided (owner, 2026-10-12)

1. A program an agent starts and talks to over standard input and output is
   inside the "no network code" rule.
2. `chimera-mcp` ships in the release bundles once it is tested, not before.
3. Opening a project is one piece of C++ in the engine that `chimera-run`,
   the window and the server all use, done now and not postponed. Avoiding
   repeated code comes first.
4. Memory writes are offered, and reported from the first one on.
5. Without a window, files are limited to the folders named at start.
6. Working inside the running window is the main use: Tools > MCP Server...,
   where the server can be started, watched, logged and stopped at any time.
7. The window comes first; the windowless mode follows.
8. In the window, changes are behind a tick box that is off at first.
9. The server always starts stopped; its state is not remembered.

## What was decided (owner, 2026-10-22, issue 355)

The six requests of issue 355 are all built, and every Lua function is
offered through the server too (in the window, where Lua runs; the
windowless server has no Lua). Decision 8 changed: the tick box is
remembered between starts. The server itself still starts stopped (9).

## What was decided (owner, 2026-12-25, issue 876)

All three requests of issue 876 are built:

1. `lua_input` drives host keyboard and pointer state seen by Lua scripts
   (`input.get`, `input.getmouse`, `input.get_pressed_axes`) through an
   isolated agent overlay on `HostInputViewModel`, leaving game controllers
   untouched and working while paused (`emu.yield`) as well as across
   `frames`.
2. `run_lua` accepts an optional `script` parameter (name or path from
   `lua_scripts`) and evaluates the snippet inside a live `_ENV` proxy that
   reads and writes the target script's coroutine stack locals, stack frame
   upvalues, and registered-callback upvalues before falling back to `_G`,
   without disturbing or stopping the target script on error.
3. Build mismatch visibility is exposed in structured form in `status`
   (`chimera_mcp_mismatch`, omitted when builds match) and `server_info`
   (`chimera_mcp_path`, `chimera_mcp_connected_path`,
   `chimera_mcp_missing_tools`, `chimera_mcp_extra_tools`, and
   `chimera_mcp_mismatch`).

## What was decided (owner, 2026-12-30, issue 897)

Headless `chimera-mcp` now makes long calls and stalls visible and bounded:

1. Optional `--timeout <ms>` (`CHIMERA_MCP_REQUEST_TIMEOUT`),
   `--stall-timeout <ms>` (`CHIMERA_MCP_STALL_TIMEOUT`), `--heartbeat <ms>`
   (`CHIMERA_MCP_HEARTBEAT`), and per-call `timeout_ms` on every headless
   tool are supported, all opt-in (`0` = off by default) so slow cores are
   not aborted unexpectedly.
2. `notifications/cancelled` stops running multi-frame calls cleanly between
   frames, `notifications/progress` includes live stage and frame counts,
   and `status` answers immediately while busy with live tool, stage, frame,
   and elapsed time.
3. A call stopped between frames returns structured error JSON with
   `recoverable: true` and keeps the session usable. A core wedged inside a
   single frame is first asked to halt through miniBox; if it still does not
   return, the server logs to stderr, returns `recoverable: false`, refuses
   later calls until restarted, and exits without hanging when stdin closes.
4. The Windows miniBox `%fs` messages are documented as expected and
   harmless without modifying the miniBox submodule.
