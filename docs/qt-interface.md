# Chimera's window (issue 142)

Chimera's window: Qt 6.12, QML views over C++ view models. The code is in
`source/ui`; how it is built and run is in
[source/ui/README.md](../source/ui/README.md).

## What was decided

- Qt 6.12 (a long-term-support release), with the windows written in Qt
  Quick (QML) (owner, 2026-10-22).
- The logic behind each window lives in C++ "view models" with no Qt in
  them. A window only lays things out and binds to them (owner,
  2026-10-22).
- **The engine owns the movie** (owner, 2026-10-22). The window reads
  and edits a frame's input through the engine (`ce_session_movie_get`,
  `_set`, `_resize`, `_text`), which writes every line in the movie's own
  columns; the window never writes one. A frame's buttons go both ways as
  one byte a button, every one of them, and the window keeps them as a set
  of any width (vm::Buttons): a keyboard is a hundred keys and Mednafen's
  controllers are 594 buttons (issue 411: everything stopped at the 64th). Those calls may come from any
  thread while another runs the machine: the movie has a lock of its own.
  An edit is honoured before the machine next moves: the engine drops the
  states after the earliest frame edited and, when the machine is already
  past it, goes back before it and plays the movie up to where it was. As
  in Chimera's TAStudio, "where it was" is the frame the machine was on at
  the first of a run of edits, kept until the machine is moved some other
  way; going back adds no frames to the movie (one made shorter is followed
  to its end, and an undo that gives the frames back lets the machine go
  on). The window edits while the machine thread seeks, so a seek may find
  frames taken out under it: it then stops quietly, since the edit that
  took them sends the machine where it belongs next. The
  window plays and seeks with the engine's own calls
  (`ce_session_movie_advance`, `ce_session_seek`). The other ways - an
  export of the engine's line writer to the window, or a copy of the
  format in the window - were set aside. One more call
  follows from it: `ce_session_movie_at` says that a state the window
  loaded itself (a branch's) put the machine on a frame of the movie, so
  the engine counts from there instead of replaying to it. And the rule
  for which machine a project makes (core build, settings, firmware,
  files), which decides whether kept states may be loaded, is the engine's
  (`ce_project_machine_id`); frames are put in and
  taken out of the engine's movie by `ce_session_movie_insert` and
  `_remove`; and so did rerecord
  counting (`ce_session_rerecords`): an edit counts one when it drops a
  stored state, a stroke counts once, a branch loaded over the movie
  counts one, as Chimera's TAStudio counts them.
- **Recording mode follows Chimera's** (owner, 2026-10-24). A project
  opens read only: the machine plays its movie as it is, and the keys held
  reach the movie only past its end, and there only through autohold,
  autofire and the Auto-hold columns. In recording mode (TAStudio's
  "Recording mode" box, the "Toggle read-only" hotkey, Q, or a script's
  tastudio.setrecording) each frame the machine plays with the person's
  input becomes what is held, the analog controls left alone at rest and,
  when hidden columns are not edited, the hidden ones as they were except
  where a key or gamepad button the person holds presses them (a key bound
  to a hidden column is still recorded: owner, 2026-12-09, issue 762). Each
  frame recorded is a "Record Frame" step of the undo history; the frames
  recorded while the machine runs are one step. An edit by hand, or an
  undo or redo, ends recording, as Chimera's TAStudio does; a script's
  edits (tastudio.applyinputchanges) leave it on. A seek (a row clicked,
  Go to Frame, a marker, the seek hotkeys, a branch's Jump To, a script's
  tastudio.setplayback) plays the movie's own frames as they are, recording
  or not; the frames it reaches past the movie's end are added as playing
  adds them: recording, from what is held, read only, from autohold,
  autofire and the Auto-hold columns (issue 95; user-decided, 2026-12-01).
  With Turbo seek the movie's frames go at once and the new ones one by one,
  only the last drawn. A branch's Jump To, and a load in the old control
  scheme, are seeks like these (user-decided, 2026-12-02); the way back after
  an edit and a branch's load of its own movie add nothing from what is held.
- **Frozen addresses are for this session only** (owner, 2026-10-24:
  "Frozen values should be only used for investigation, not movie
  production. So they should only survive the session."). The engine
  keeps the list (`ce_session_freeze`, `_freeze_property`, `_unfreeze`,
  `_unfreeze_all`, `_freeze_enable`, `_frozen`) and writes each freeze
  before every frame it runs, its own replays included; nothing is saved
  in a project, a movie or a state. RAM Watch, RAM Search and the Hex
  Editor freeze and unfreeze as Chimera's do (Freeze Address, Unfreeze
  All, the Hex Editor's Space, Delete and Shift+Delete; frozen rows and
  values in Chimera's colours; a poke of a frozen address, or the Hex
  Editor's increment, freezes the new value). Toggle All Freezes switches
  them on or off, and the status bar shows Chimera's freeze icon while
  any is on. As in Chimera, they stay while the same game runs again (a
  restart, a project of it), go for another game and when the game is
  closed, and are switched off, not removed, when the machine stops.
  Chimera's question when a project starts with freezes on is here
  ("Continue playback with cheats enabled?": No switches them off, Cancel
  opens nothing). A freeze has no name: Chimera names one made in the
  Hex Editor where a game property starts after the property, which only
  its Cheats window shows, and there is no Cheats window here.
- **Lua scripts run on the machine's thread** (owner, 2026-10-24), before
  and after every frame, as Chimera's do. Before a frame the person plays,
  the OnFrameStart functions are called (what a script holds there is that
  frame's input); after it, the OnFrameEnd functions, and the scripts
  waiting for a frame go on. A seek's landing is a frame's end too. The
  window's view models are the window's: a script reaches them by waiting
  on the window (the bridge's toWindow), and the window reaches a script
  by waiting on the machine (toScripts). Neither waits for ever: while the
  machine's thread waits on the window it does the jobs other threads wait
  on it for, and while the window's thread waits on the machine it does
  the jobs the machine waits on it for; the machine's other jobs (a frame,
  a seek) wait until the script's turn is over. What only the machine
  answers is asked of it directly, without the window: memory read and
  written, its domains, a SHA-256, the frame number, and what a script
  holds for the next frame (joypad.set and its kin). Measured off-screen
  with the synthetic core running as fast as the window lets it: 172 to
  183 frames a second with a script doing nothing, reading 100 bytes a
  frame, or calling joypad.set 100 times a frame (as much apart as two
  runs of the same script), and 37 with one asking the window 100 times a
  frame (emu.getcorename): a round trip to the window costs about 0.2 ms.
  Before, scripts ran on the window's thread after each report the window
  drew, so a script that sets the next frame's input missed frames
  whenever the machine ran faster than the window drew; a test now runs
  the machine unthrottled for 600 frames with a script that holds a
  button on every third frame and counts the frames it sees, and both
  come out exact. What the scripts drew is handed to the window at the
  end of a frame only when it is not what the window already has: with no
  script, or nothing new drawn, the machine does not wait for the window
  at all, so a window busy for a moment does not slow the game (issue 726;
  before, every frame waited for it).
- **The session journals its own movie** (owner, 2026-10-24). The engine
  writes every change to a movie log into a journal file the moment it is
  made (`ce_movie_log_journal_open`); the engine owns the movie inside the
  session, so the session has the same call for it: `ce_session_movie_journal_open` (with `_note`, `_close` and
  `_journaling`). From the first change not saved, the window keeps
  `work.journal` beside the snapshot in the project's recovery folder: the
  engine appends every edit, every frame recorded and every movie loaded
  over the old one (a branch) as it happens, and the window adds Chimera's
  records for the markers and branches (M, B and O) whenever they change. A
  crash's work is rebuilt on the newer of the snapshot and the saved
  project, with the movie, markers and branches the journal ends on, so it
  is never more than the last change old; it was up to five seconds old
  with the snapshot alone. The journal is written again from the start
  once it has grown past three times its last start (16 MB at least), as
  Chimera's is. The snapshot and session.json (which process keeps the
  folder) are each written beside and then put in place, so a crash while
  one is written leaves the last whole one, never an empty file
  (2026-10-30).
- **Qt for Windows is built from source** (owner, 2026-10-24) with
  Chimera's own mingw (posix threading), without the network module, as
  it is now; Qt's prebuilt Windows libraries were set aside.
- **The Windows folder is kept clean** (owner, 2026-10-24): it holds the
  program (chimera.exe) and the themes; every DLL, Qt's plugins and QML
  go in lib\, and the other programs (chimera-run, ffmpeg, the tests) in
  bin\. Windows looks for a program's DLLs only beside it, so chimera.exe
  is a small launcher (source/ui/qt/launcher.c): it adds lib\ to where
  Windows looks and to PATH (which the programs in bin\ inherit), then
  loads the window from lib\chimera-qt-app.dll. A qt.conf built into that
  DLL sends Qt to lib\ for its plugins and QML, and a program in bin\ finds
  miniBox's DLLs in ..\lib. tools/stage-qt-windows.py lays the folder out.
  chimera.exe carries the version information every program has, which
  Windows shows in the file's Properties: Chimera, the version and the
  commit it was built from (0.1 (c1abf86d)), and the licence.
- **Folders are named as the old window named them** (owner, 2026-11-01,
  issue 435; lower case from 2026-10-24 until then): beside the program
  Cores, Firmware and Themes; Config > Paths' Movies (with backup and
  Macros), Tools, Lua and Reports. What a core writes by itself
  (screenshots) goes in one Output folder, in a folder of the core's id
  (output/flycast); no folder is named for a system (owner, 2026-11-26, issue
  655), and Output is made when something is first written there. In the data folder the names are still projects,
  recovery and cache/precompiled (a project's branches in branches): they
  are not shown in Paths, and the precompiled code's folder was another
  word before, not another case. On Linux, a folder made under the
  lower-case name is not found under the new one: rename it.
- **Chimera's TAStudio prevails** (owner, 2026-10-25): where the Qt
  window looks or works differently from Chimera's TAStudio and main
  window, Chimera's way is taken. Done so far: the side as Chimera's
  (Playback, Greenzone and Branches above, Markers below, a bar between
  them; the side keeping its width, never less than its widest row of
  buttons with a margin on each side, and the window never narrower than
  that and the roll's least, issue 729; both bars remembered and put back by
  Restore Defaults), its boxes framed, Branches and Markers as Chimera's
  grids (column titles, grid lines, bold text, its colours), their icon
  buttons and tooltips (the hotkeys named), inactive branch rows coloured
  from each branch's own saved state and lag flag rather than the active
  movie's greenzone (green when saved and not lag, red when lag, plain
  without a saved state; user-decided, 2026-12-16, issue 840), a branch dragged by its number
  into another's place, a new branch named with the number after the
  highest any branch of the project has had ("Branch 7"; never a number a
  removed branch had; the count kept in the project's TAStudio part as
  LastBranchNumber; user-decided, 2026-12-07, issue 733), Edit Marker
  Frame, Turbo seek (on at first, a config that set it keeping its own:
  user-decided, 2026-12-07, issue 738; off, a seek
  past the greenzone plays there at the machine's own speed, as Chimera's;
  the jump to the stored state it starts from adds no frame to the movie, and
  a state at the movie's end is loaded itself (user-decided, 2026-12-01);
  the way back after an edit and the green arrow go the same way, so the
  window is answered on the way: issue 406; a drag over many frames, each
  frame an edit of its own, goes back once, to the earliest frame edited,
  from the nearest kept state at or before it, with Turbo seek on or off:
  issue 689), a long seek (user-decided,
  2026-11-15, issue 595: a seek the person asks for - a row, a marker,
  Go to Frame, the frame back button, the seek hotkeys, the wheel, a
  branch's Jump To or a Load of a branch whose state cannot be used -
  that would replay for longer than TAStudio Settings' "Ask before a seek
  longer than" (user-decided, 2026-11-15: 10 seconds at first, 0 never
  asks, kept in the person's config), estimated from where the replay
  sets off and the speed the session has measured, asks first (with Turbo
  seek off, the question says where Turbo seek is and, once the machine
  has replayed frames, how long the seek would take with it: user-decided,
  2026-12-07, issue 739; a replay with nothing drawn - Turbo seek on, or a
  branch's load - gives no speed and no time in its question until the
  machine has replayed frames this session, as only that says how fast it
  goes: 2026-12-09, issue 739), then shows
  a dialog with a progress bar, the frames remaining, the speed and the
  time remaining, whose Cancel or Escape puts the machine, the movie and
  the piano roll back as they were before it began, and whose Stop here
  ends it where it has got to, paused on the frame reached with that
  frame's picture (user-decided, 2026-12-10, issue 802: the view model's
  `stopLongSeek`; a branch's load keeps the branch's movie; one whose
  replay has not got past the frame it set off from goes back as Cancel
  does); in TAStudio, or in the main window while TAStudio is hidden. It asks only when the
  machine's state fits in memory to go back to, and otherwise goes as
  before; Pause and Cancel Seek stop it where it has got to, as before; a
  script's or an agent's seek never asks),
  and the status line (what was said, a seek's progress, the frames picked,
  states held and frames copied; what the branches said goes when the
  project closes or another opens, issue 648). The main window's status bar is Chimera's:
  icons for the movie (played back or recorded), paused or playing to a
  frame, a video being made, each drive's light with the image in it (cut
  in the middle, as Chimera's), frozen addresses, the sound and the key
  priority (each a click to change), then the core's name; what the session
  says, errors too, goes over the picture as Chimera's messages.
  The piano roll is drawn as Chimera's: its font (Arial 8.25 bold) and its
  cell sizes, the titles on the roll's column colour (Frame#, and each
  button by the package's header or its letter: U, SEL), a pressed button's
  cell showing its title, the frame numbers zero-padded, grid lines between
  every row, the whole row of a frame picked tinted, the row a seek is
  going to in the current frame's colour, the arrows (the machine's frame,
  and the frame edits go back to), a marker's or a held state's corner,
  branch numbers before the frame numbers, the title under the pointer lit
  and an empty cell under it naming its column.
  The menus are Chimera's: Edit has its Selection Undo and Selection Redo
  (never enabled, as in Chimera) and nothing more (markers moving with the
  frames is in TAStudio Settings, as Chimera's; making the inputs long is
  the command line's --fill), Columns has no Show All (Restore Defaults
  shows every column), and the menu on the frames picked has Cancel Seek,
  Remove Markers only when a marker is among them, and Branch only on the
  machine's own frame.
  The roll's drags are Chimera's too: on the frame numbers with the right
  button, Shift extends the input pressed on (or the frames picked) over
  the frames passed, Ctrl and Shift put copies of it in, Ctrl puts a copy
  where the pointer is and Alt moves it there, each drag one undo step
  named as Chimera's ("Right-Click Edit: Move"); Alt and the left button on
  a marker's frame number drags the marker to another frame; and the left
  button held in the column before the frame numbers takes the machine
  along with the pointer.
  A tool window's Stay on Top keeps its title bar, and Float From Main
  Window takes effect while the window is open: Windows takes a window's
  owner when it is shown, so the window is shown again (issue 441).
  Controller Config builds only the page shown, while it is open, and its
  rows change in place: every player's page of every kind was built even
  while it was hidden, and made again for each key pressed, the window
  opened or closed, or a TAStudio column changed (about 700 boxes and
  1.5 seconds a time for a Nintendo 64, issues 438 and 443). A key box's
  menu of special bindings is made when its arrow is clicked.
  The menus are the window's own style's (source/ui/qt/style/Menu.qml): a
  menu is as wide as its widest row (Fusion's were always 200 pixels and
  cut a longer row short, issue 452). Each menu is a window of its own, so
  it reaches past the edges of a short window, as the old WinForms menus
  did (user-decided, 2026-11-15, issue 593). It opens below the menu bar
  (issues 450, 463), is no taller than its screen, closes when its window
  loses the keyboard to another (issue 449) and when its name in the menu
  bar is clicked again. When its rows do not all fit on the screen, a strip
  at the top and the bottom has an arrow, bright while there are rows past
  that end, and the rows scroll while the pointer rests on it; the menu
  opens at its first row (issue 588). Where the system cannot show a menu as
  a window, Qt draws it inside the window, below the bar, its rows scrolled
  when they do not fit. A menu's window is opaque, not the transparent one
  Qt makes for a menu by default, so that on Windows it is drawn the way
  the main window is, not as a layered window through DirectComposition:
  menus that went invisible after a while, with a real graphics card and a
  core using it hard, are why (issue 687). A menu's window, and a
  tooltip's, also lets go of what it draws with once it is hidden: its
  graphics device (on Windows a Direct3D 11 device of its own), its
  picture buffers and the thread that draws it, all made anew when it shows
  again (source/ui/qt/popup_graphics.hpp). Qt keeps them for a hidden
  window by default, so every menu ever opened, in every window, kept a
  device for the rest of the session; menus went invisible for people with
  many tool windows open, RAM Watch and the Lua Console among them (issue
  687, 2026-12-13). A tooltip over a menu's row
  is a window of its own too, opaque as a menu's, shown whole above the
  row: drawn inside the menu's window, which is only as big as its rows,
  Qt pushed it over the row it was about and cut it off (File > Recent
  Projects with one project, issue 756). A tooltip anywhere else is drawn
  inside its window, as before. A tooltip's own window is hidden when the
  tooltip closes, and when the item it is about leaves its window: a
  recent project clicked while its tooltip showed left that window on the
  screen, an empty grey box, because the row left the menu's window before
  the tooltip closed and Qt then no longer hid it (issue 791). A recent
  project's row shows its tooltip, the path whole, only when the menu cuts
  the path short (the menu is at most 70% of the screen wide); a path the
  menu shows whole has none, since the tooltip only said it again (issue
  791, user-decided, 2026-12-10). A menu's window, and a tooltip's, is
  raised over every other window each time it opens: Qt makes it once and
  then hides and shows it, and on Windows it came back behind a window
  set to stay on top (TAStudio's Settings > Stay on Top) that had been
  clicked since, showing only where it reached past that window (issue
  755). A tab
  is as wide as its name (TAStudio Settings' were cut short, issue 452).
  The main window's menu bar items (MenuBarEntry.qml) take their width from
  their menu, not from whether they are visible: full screen hides the bar,
  and an item's width that went to 0 there came back narrower than its
  text, which was cut or not drawn (issue 451).
  Check boxes and radio buttons are drawn as Chimera's, which leaves them to
  the system: a light box or circle with a dark edge whatever the theme
  (Fusion's own went dark with a dark theme and could not be seen). This is
  a small style of the window's own (source/ui/qt/style) over Fusion.
- **A setting may be a uint, a long, a ulong or a date and time** (Chimera
  issue 358): the whole numbers hold their C types' ranges exactly (as
  digits in the window, whose numbers are doubles), a type left out is
  inferred wider past an int's range, and a date and time is typed as
  2000-01-01 00:00:00 in UTC (or without the seconds, or a date alone) and
  kept as its seconds since 1970. A value out of range is refused, as
  Chimera's settings grid refuses it.
- **Chimera's MCP server is in the window** (Chimera issue 355; the owner
  asked on 2026-10-25 for every commit of Chimera's to be brought here): the
  same Tools > MCP Server... window, the same tools in the same words, and
  the same test - the witness's own agent (tests/synth/mcp-agent.py), which
  the build runs against this window in both of its modes. To pass it, the
  window's scripts had to be given their turns as Chimera gives them, which
  they were not: a script waiting in emu.yield goes on at the window's next
  turn whether a frame runs or not (about sixty times a second while paused
  or with nothing open), where it used to wait for a frame as
  emu.frameadvance does; and a machine opened or closed starts the running
  scripts again from their beginning, as Chimera's Lua Console restarts on
  a core change. A script that waited in emu.yield for something while
  paused never went on before.
- **Qt is patched where it faults** (owner, 2026-10-24): fixes to Qt go in
  tools/qt-patches and tools/build-qt-windows.sh applies them as it unpacks
  the source. The first: a Qt thread that ended after its data was let go
  read through a null pointer in Qt's clean-up (qthread_win.cpp). Windows
  swallows a fault at thread exit, so nothing broke, but miniBox's fault
  log said "a fault in host code" every time an idle Qt thread ended.
- **Lua's gettool and getconfig give the window's own** (owner,
  2026-10-26). gettool opens the tool by Chimera's name for it and gives
  the window's own object (`chimera.ramWatch` for "ramwatch",
  `chimera.pianoRoll` for "tastudio"; the Log Window has none, so an empty
  table), or nil when the machine open cannot use it, as Chimera's;
  getavailabletools lists the tools the machine open can use, open or not,
  as Chimera's does (its help text says "currently open", and the window
  had followed the text). getconfig gives 116 of Chimera's setting names,
  each read from the window's matching setting when it is read, and none
  can be changed through it; McpAllowChanges is left out, as scripts are
  not given the MCP server's object (an agent's script would change what
  it may do). createinstance stays out.
- **A game runs only in a project** (owner, 2026-10-26: "Both GUI and
  command line should provide a project file, if a game needs loading.
  This unifies the path to execution."). Nothing opens a game alone any
  more: the command line takes a project (and its core package when it is
  not installed; two files that are not a project and a package are
  refused); a game file named alone, or handed over by a second start in
  single instance mode, starts New Project from it, as a file dropped on
  the window does; Lua's client.openrom is gone, as it is from Chimera
  (client.openproject opens a project).
  The Batch Runner, which ran game files, is gone (Chimera never shows
  its menu item). Stop Movie, which let the project go and ran its game
  alone, starts a new project of the same core, files, settings and
  firmware with an empty movie, written nowhere until its first save. The
  machine's held keys go into the movie only in TAStudio's recording mode,
  as in a project they always did. The tests play their games in projects
  they write (qt/tests/game-project.py; gameProject in the view models'
  tests). The same rule came to Chimera and to chimera-run, and to every
  core's tests. What the window asks a core before a project is made is
  asked of one too: the suggested settings and a compile session each make
  a project of the files picked so far (in their slots) and the settings
  chosen so far (suggestion.cpp, askingProject), and chimera-run is given
  it with --project. A core's own tools need no project: chimera-run
  --run-tool runs one.
- **The settings file is beside the program** (owner, 2026-10-29, issue
  403): settings.json next to the program, so each Chimera folder keeps
  its own settings, as the old window's config.ini did. When the
  program's folder cannot be written (Program Files, a system install),
  the file is in the system's folder for the person's settings instead.
  --config names another file. Nothing is carried over from an earlier
  file or program (owner, 2026-10-27); Config > Load Config From... reads
  a settings file of this window's, wherever it is.
- **The work stays private** (owner, 2026-10-24): no public branch, CI or
  preview build until the owner says otherwise.
- **macOS is a target** (owner, 2026-10-24): the code is kept portable to
  it, and a macOS CI runner is added when the branch goes public (there
  is no Mac here; cores also need miniBox on macOS).
- Slint was considered and set aside for now. It is the closest fit to
  this pattern, but it has no docking, fewer desktop controls, and its
  licence is GPLv3 or an attribution licence, against Chimera's MIT.

## What the window does

Each window binds to view models through one generic adapter that knows
none of them. Lua scripts reach the same view models by the same names;
the list of names (`--describe`) is what an MCP server's tools would be
made from.

A key combination such as Ctrl+S goes to a shortcut of the window in
front, the one with the keyboard (issue 754). When that window has no
shortcut on the combination, it goes to the window that owns it: the main
window owns TAStudio and the other tool windows, and a menu or a dialog
belongs to the window it opened over. So Ctrl+S saves the project in the
main window and in TAStudio, the Lua session in the Lua Console, and the
watch list in RAM Watch; Ctrl+O in TAStudio does nothing, as neither
TAStudio nor the main window has a shortcut on it. A shortcut counts for
its window even while it is greyed out: Ctrl+S in RAM Search with no file
open does nothing, and does not save the project. Every other window's
shortcut on that combination waits until its own window is in front.
`qt/shortcut_owners.cpp` holds the rule for every window, so a window's
QML declares its shortcuts as before (an Action's `shortcut`, a
`Shortcut`) and nothing more. A window that floats from the main window
is owned by none, so the main window's shortcuts do not reach it, as
before.

The main window is Chimera's: its menus are Chimera's, in its order
(File, System, View, Config, Tools, Emulator, Help), with System,
Emulator and the status bar there only while a machine runs. The Emulator
menu (Game for a game core) is there only with a project open and holds
only what applies to it, nothing greyed out (owner, 2026-10-31, issue 428):
Chimera's Display Game Time when the game has a timer, then the core's own
windows, each named by its package (issue 610: their design QML in the
package, the core their view model, run locked down by `core_windows.cpp`;
docs/porting-a-core.md). Chimera knows no core tool (owner, 2026-11-17):
Export Save Data, CPU Registers, the Trace Logger and the Surface Viewer are
the cores' own windows, most of them miniBox's ready-made ones
(`waterbox_windows.h`). Every installed core's own
tools are under Tools > Core-Specific Tools, whatever is open (owner,
2026-11-01, docs/project.md), in one list, each named after its core
("DSDA-Doom: Import Demo (LMP)...", owner, 2026-11-05). As in Chimera, the way in is a project: File has New
Chimera Project and Open Project, and no way to open a game alone, and
there is no window to change a machine's settings once it runs (they are
chosen when the project is made). With nothing open the window shows
Chimera's idle eye: its mark, very faint and colourless, blinking now and
then, its eye following the pointer across the window (a view model makes
the picture, only when it would change). Files dropped on the window open
by their kind, in Chimera's order: a game starts a new project from it, a
watch list opens in RAM Watch, a Lua session or script in the Lua Console,
a project opens; several of one kind open none, and a state or cheat file
does not open by dropping, both said over the picture. A game named on the
command line or handed over by a second start starts a new project too; a
project handed over opens with the package named after it. The command
line is Chimera's: --project and --core (or a project and its package
named), --config, --firmware <id>=<path>, --fullscreen, --chromeless,
--lua and --luaconsole, --mmf, --userdata, --mcp-server and
--mcp-allow-changes, and --version; --config naming Chimera's own settings
file is refused rather than written over (Load Config From... carries it
over). Chimera's --headless, --audiosync and --dump-* are not taken yet.
When the core stops, the window asks what now as Chimera's does (The core
stopped): back to the latest safe point, run again from frame 0, save the
inputs and close, or close without saving with the work kept against a
crash for the next open. It says why, starting with a capital, and the
core's last lines one to a line with an empty line between them; a
terminal's colour codes the core printed (ESC [ ... m) and other control
characters but new lines and tabs are left out there and in the status bar.
The core log keeps them as the core printed them (issue 745). Capture OSD
puts the counters and messages over the picture into screenshots, as Chimera's does. A screenshot (Screenshot,
Screenshot As, a script's client.screenshot) is saved in the shape the
picture is shown in, and no pixel is lost: one side stays as the machine
drew it and the other is grown. A 768x272 picture shown at 4:3 is saved
768x576. The Display window's choice of raw pixels, a size or a ratio gives
the shape too; its crop is left out. A picture already in the shown shape
is saved pixel for pixel. Screen Raw to Clipboard stays the raw pixels
(issue 697). Config > Speed/Skip has
Chimera's three throttles, one at a time or none: the clock (the
machine's rate, at the speed asked for), the sound as it is heard (the
machine waits while the sound queued is ahead), and vsync (a frame for
each picture the window shows); VSync Enabled sets the window to the
screen's refresh from the next start (Qt sets that when the window is
made). The clock keeps a timetable of when each frame is due. A machine
that falls more than four frames behind it has the timetable moved to four
frames behind, so no more than four frames are ever made up in a rush, and
a machine that cannot keep up never waits: a quick frame after a slow one
goes at once, and a game plays as fast at 100% as unthrottled when it
cannot reach 100% (issue 768). One speed is always ticked while the clock
throttles: clicking the one ticked keeps it (issue 767).

Each window of Chimera's is a window here too, under
Chimera's title: Controller Config and Configure Hotkeys are two windows
(they were one, with tabs). Chimera's Header Info, Edit Comments and Edit
Subtitles, and TAStudio's Metadata menu that opened them, are gone (owner,
2026-11-01, issues 439 and 440): a project keeps no subtitles, and Lua's
movie.getcomments and movie.getsubtitles are gone with them.

The main window shows the picture alone, and nothing of a machine that
closed or of the last one before a new machine draws (issues 432, 464). TAStudio is a window of its own,
as in Chimera: it opens when a project opens, at the main window's right
side with their tops level (moved left as far as needed to stay on the
screen), and closes with the project. Closing it closes the project, as
Chimera's TAStudio did: unsaved changes are asked about first, and Cancel
keeps both open (issue 400). Its menus are Chimera's TAStudio
menus (Edit, Metadata, Settings, Columns, Window) with "<< Hide" at their
right; hidden or minimized, the main window shows "Show TAStudio >>" at the
right of its menus, and Tools > TAStudio (or its hotkey) brings it back
however it was lost: shown, no longer minimized, moved whole onto a screen,
over the other windows (issue 704). Beside the roll are Chimera's boxes: Playback (previous
marker, a frame back, pause or run, a frame on, next marker, follow
cursor, auto-restore - off until ticked, as Chimera's, issue 426), Greenzone (every frame, every N frames, off),
Branches and Markers, each with a few buttons and a right-click menu for
the rest; each has a Delete button for the rows picked in its list;
selected rows in Branches and Markers use solid `RollSelection` so
selection text stays readable over colored rows, and permanent markers use
muted lavender `TasPermanentMarker` (`#E4DCFA` light, `#382B4A` dark;
owner, 2026-12-16, issue 850)
(Branches got its own in issue 692), and a branch deleted comes back with
the branch Undo button. Every movie has Chimera's three markers of its own: Run start
on frame 0, Last input on the last frame anything is pressed on, Run end
on the movie's last frame. They follow every edit and every frame
recorded (worked out as Chimera does: after an edit, walking back from
the end no further than the edit unless it could have erased the
answer), are never saved, cannot be moved, renamed or removed, count
for next and previous marker, keep their states as a marker does, and
are coloured apart from the person's in the roll and the list. TAStudio
Settings' Rotate input roll turns the roll on its side as Chimera's
does: the frames run across with their numbers turned, the buttons down
the left by name, the scroll bar along the bottom; it is kept in the
project, as Chimera keeps it. A right
click on the frames picked opens the menu for them, with the editing
actions first (user-decided, 2026-12-15, issue 836): copy, paste, paste
insert, cut, clear, delete, insert, insert # of frames, clone, clone # of
times, set markers (more than 50 asks first), a marker with text, remove
markers, deselect, select between markers, clear greenzone, cancel seek,
truncate, and branch.
Keys pressed in TAStudio reach the machine and the hotkeys, as Chimera's
TAStudio passes them on, except a key with Ctrl held: that is a menu's
shortcut unless a hotkey is bound to it, so Ctrl+C copies where C is a
button (issue 453). Up, Down, Page Up, Page Down, Home and End move the
frames picked while the roll has the keyboard, even when a button or a
hotkey is bound to them: the frame above or below, a page away, the first
or the last, Shift reaching there from where picking began, the frame kept
in view (owner, 2026-11-07, issue 542; bound keys too, owner, 2026-11-29,
issue 672). While an analog cell is picked, Up and Down change its value
instead, by one or by ten with Shift held, as the analog keys do, and the
other four keys still move the picked frame (user-decided, 2026-12-15);
double-clicking the cell opens an inline text box inside the cell (Enter
saves and clamps, Escape cancels, clicking elsewhere saves before handling
the click; owner, 2026-12-16, issue 849).
With the keyboard anywhere else they are the game's and the
hotkeys'. The wheel and a trackpad keep what they turned short
of a notch or a row for the next step, so a trackpad's small steps scroll
the roll as they add up (issue 542). A click in the roll takes the keyboard back from a
field such as the greenzone's period, so the hotkeys work again (issue
462).
An input roll with more columns than room scrolls along them, the frame
numbers with them, by a scroll bar at its foot (at its right when turned on
its side) or a sideways turn of the wheel. Its rows end where that bar
begins, and the frames counted in view are the ones above it, so the last
frame scrolled to is whole above the bar (issue 795). A click on a button's cell picks
that frame as a click on its number does, Shift extending from where
picking began, as the window of Chimera's TAStudio did. A click in the thin
column left of the numbers moves the machine to that frame and picks it
too, Shift extending the same way; while the button is held the machine
follows the pointer, and the frames picked stay (issue 828). A drag that goes
past the top or bottom of the roll, on a cell, a frame number or the thin
column, scrolls the rows on while it is held, faster the further the pointer
is past, and goes on setting what it reaches. The middle button plays or
pauses, as the Play/Pause button's tooltip says (issue 621). A small
window that asks for a number or a line of text has its box ready to type
in when it opens, whether a button, a hotkey or a right-click menu opened
it: the box has the keyboard with its whole text selected, so what is typed
replaces that text, and Enter is OK (issue 621; from a menu too,
user-decided, 2026-12-08, issue 747). These are TAStudio's Go to Frame,
Insert # Frames, Clone # Times, Auto-hold's value, a branch's or a marker's
text and a marker's frame, and the main window's Go to Frame and Autofire
(whose first box has the keyboard; Enter there is the box's own). They are
made from `FieldDialog.qml`, which gives the box the keyboard only once the
click that opened the window is done: a menu's row opens the window before
the menu closes, and Qt, closing the menu, gave the keyboard back to what
had it before (the piano roll, a list), so the box had to be clicked first.
The window test `menu prompts` opens each from a right-click menu on an X
server (Xvfb; skipped where there is none, since Qt's offscreen platform did
not show the problem), and `tastudio menu prompts` checks that TAStudio's
rows open these windows and that no window with a box is made another way.
A small window that only says something and offers buttons (Help > Export
Core Log...'s questions, a long seek's question, Recover unsaved work?,
Close without saving and the others) is made from `MessageBox.qml`: it is
as wide as its text up to 480 pixels, where the text wraps onto more lines,
never wider than the window it opens over less 24 pixels a side, and it
opens in the middle of that window (issue 764). Its title and buttons can
make it wider than its text. Before, such a window held a text box of a
fixed width, and Qt sized the window to the text's length on one line, so
the Export Core Log question was as wide as the main window. The window
test `message box sizes` opens them over a window 1600 pixels wide and
measures them, and `message boxes` checks that no window holding only a
text is made another way.
The roll has no columns for a player nothing is bound to, whatever the core declares (issue 622): no key, gamepad button or analog control bound for the player in Controller Config, and its columns are left out, not hidden; binding one adds them all. The movie keeps every control. There is no exception: input the movie has for an unbound player stays in the movie without columns, and with nothing bound at all no player has columns (owner, 2026-11-20). Only a control the machine has counts: a key on a control of a device that is not plugged in (the core's IsButtonActive and IsAxisActive) binds nothing here. The `unboundColumns` property lists them for scripts and the MCP server. TAStudio's Edit menu shows each item's keys beside it, as the main window's A control the core says the machine lacks has no column at all (issue 635, owner, 2026-11-21): a button or analog control of a device that is not plugged in (the core's IsButtonActive and IsAxisActive say no) is not hidden, it is not there. The roll's columns, the Columns menu's rows and groups, each input roll's columns, the patterns' rows, the macros' columns and the boxes in Config > Controllers leave it out, and a column's place in the roll is its place among the controls the machine has (the `columns` and `patterns` lists, `press` and `drag` go by it; `pickedColumn` says the picked analog control's). The rule has no exception: what the movie holds for such a control stays in the movie file untouched, but the window does not show it, and no edit of the window writes there (a paste, Clear, a frame recorded; the MCP server's own `set_input` still can). A name in a project's hidden columns that has no column stays in the project and shifts nothing, since columns are kept by name. A core that does not say which controls the machine has keeps every column.
menus do, Copy, Cut and Paste with the fixed keys they use (issue 625). A double click on a frame number opens the person's marker there
to edit its text, or sets a marker with no text where there is none
(issue 436). A double click on a button's cell is two clicks, so the
button changes twice and ends as it was (issue 582). A branch's or a marker's text is asked for in a small window
whose field fits inside it, and Enter is OK (issues 437, 455). An edit
before the machine's frame sends it back; one that was running by itself
runs on from there (issue 454). Move with Main Window (on at first, as
in Chimera) brings TAStudio along when the main window is dragged (not with Shift
held, as Chimera's).

| View model | What it does | Window |
|---|---|---|
| session | open, save and make projects (a game runs only in one; one that does not open says why in Chimera's "Cannot open the project" box, issue 422; while a core starts the machine, which may load its game for a minute or more, "Opening <project>..." with a spinner over the idle picture until it is up or refused, issue 566), recent projects, play, pause, frame advance, restart, seek, keys and gamepads, sound, the greenzone (kept with the project in its cache folder and loaded when the project opens, unless the last session did not end; TAStudio's Greenzone box - every frame, one in N, none - saved in the project's TAStudio part as Chimera saves it), settings applied by starting the machine again; the project's changes not saved yet (a star in the title, and Chimera's "Save Chimera Project?" before it is closed, another opened or the program quit; quitting asks it first and then what closing RAM Watch, the Lua Console with a saved session and Macro Input asks, each window shown for its question, Cancel at any of them stopping the quit, and so do a question closed with Escape and a save that fails; the main window's close button asks the same and then quits the program with every window, one floating on its own too; the restart that keeps a core's memory asks before it starts the new Chimera: user-decided, 2026-12-15, window tests `quit questions` and `quit questions headless`); TAStudio's playing and saving settings (pause at the movie's end, the rewind steps, "Keep playing after rewinding" off at first and kept in the person's config - user-decided, 2026-12-24, issue 868: on, the Rewind hotkey, TAStudio's `<` button and right-click + wheel up go on playing when used while the game plays, and stay paused when used while paused - the autosave and its backups, a backup with every save by hand); the View menu's displays: the average speed since it was turned on (the engine's count, on the speed's line), the rerecord count, messages over the picture a moment each, the status bar shown or not, the window sized 1x to 10x the picture as Chimera's Window Size does (each core's scale by its id, 2 at first, remembered; a scale kept for a system before issue 655 is not read; the window following the picture's size unless Static Size is ticked; a branch's picture shown at the size the machine's frames are, so a branch loaded from its state sizes the window as any frame does: its state's note keeps the size it was shown at, and an older note's picture is shown at the machine's own height at its shape, issue 688, window test `branch window size`; a scale the screen cannot hold said "(larger than this screen)" and not offered, a smaller one taken while the window would not fit; Larger and Smaller Window change the system's scale and say "Screensize set to Nx"), a project's files not found beside it nor where this machine last had them (local-paths.json in its cache, checked by hash) asked for in Chimera's Locate Project Files, laid out as it is (File, Slot and Status, a missing file in the warning colour and a mismatch in the error colour, what the file picked is under them, a dialog of the main window, Enter opens and Escape cancels; 780 wide at first, its File column 460, so a firmware's name with its file's shows whole; a column's heading dragged by its right edge makes the column wider or narrower, a name a column cuts short is shown whole in a tooltip under the pointer and a name shown whole has none, and columns wider than the list scroll sideways: user-decided, 2026-12-10, issue 799, window test `project files window`): located one by one (a file that cannot be read said in Chimera's message box) or found by scanning a folder, with Include sub-folders a box in the folder dialog (by hash, then by name; "the scan resolved 1 file" as Chimera says it), a file that is not the recorded one opened only when asked (Open Anyway), or the project left unopened; firmware the project needs and that was not found is asked for in the same window, after the files, with "firmware" as its slot (issue 397): a located file must have the hash the project pins (else the package's; a game core takes a file of the person's own where the project pins none), a folder scanned is looked through as the firmware folder is, and the file is remembered for the core as New Project remembers one, so the next open asks nothing, and a log window of every message the window has shown (Chimera's shows its console instead); Chimera's Emulator menu (Game for a game core): a game's own timer over the picture, the save data written out (one file as it is, more in a zip); Chimera's File > Screenshot (the Screenshot key's file, Screenshot As to a PNG or a JPEG named where asked, the picture or the window to the clipboard); Chimera's Save Config (the settings are written as they change, so it says where), Save Config As (a copy), Load Config (the file read again) and Load Config From (a file's settings set, and kept as the window's own; Chimera's own config.ini is read too, as at the first start); Chimera's greenzone budgets (from the Cache Manager): what the history of states may keep in memory (4 GB at first; it was a fixed 1 GB here before), how close it stays behind the playhead (one frame in 4) and how many frames after a load show kept pictures (3), every project's and remembered, and a project's own memory and closeness in budgets.json beside its cache (Chimera's file and names), each applied to the machine open as soon as it changes, a smaller memory budget thinning what the history holds at once (owner, 2026-11-07, issue 543); File > Reopen Tools With This Project (a project's own switch, kept on this computer in windows.json beside its cache, never in the project): the tool windows open (TAStudio, RAM Watch, RAM Search, the Lua Console, the Hex Editor, the Macro Tool), RAM Watch's file and the Lua Console's scripts are kept as they change, and when the project opens again its windows are shown, the watch file opened and each script not already listed opened (owner, 2026-11-14, issue 587); Chimera's Sound window: the sound device (the ones OpenAL lists, or the system's own), the buffer in milliseconds (100 at first; a frame's sound further ahead than that is dropped), the sound at the machine's own speed and while fast forwarding each on or off, the fast-forward volume as a share (50%), frame advance muted (until frame advance is let go, even when a rewind pressed while it was held took the machine over: issue 718), each remembered (only the OpenAL output method is here, as it is Chimera's only one); a sound device lost while it plays (OpenAL says it is no longer connected: unplugged, or gone with a display's sound) is opened again, the one chosen or else the system's own, tried every second until one opens, and that is said once on standard error (issue 718); the window laid out as Chimera's (the two volumes as upright sliders down the left, Normal's moved by hand turning it on or off, RW & FF greyed while Normal is off, the buffer from 30 to 250 milliseconds), each change heard at once, kept by OK and put back as the window found it by Cancel or by closing the window any other way (user-decided, 2026-12-13, issue 813; window test `sound window`); Chimera's Speed/Skip: fast forward at its alternate speed (400%, remembered; it was unthrottled here before), no frame skip (its 0 to 9 menu, auto-minimize and Lua's frameskip calls are gone, as from Chimera: owner, 2026-10-24): the machine's speed and fast forward draw every frame, and Turbo and unthrottled draw one frame in N, Speed/Skip's "Turbo/Unthrottled Draws" (every frame, or 1 in 2 to 1 in 10; 1 in 3 at first, as Chimera's) while the machine runs, a frame advanced by hand is drawn whatever the speed, and a pause on a frame they did not draw runs that frame again with its picture before the pause is told, the machine left as it was (issue 794; user-decided, 2026-12-10) - Turbo drew nothing here before; unsaved work kept against a crash as Chimera keeps it (a journal the engine writes every change to the movie into as it is made, with the markers and branches beside it, and a copy of the rest of the project every so many seconds while it has changes, the whole project now and then: TAStudio Settings > Misc, "Crash copy every ... seconds", 60 at first and 0 for none, kept in the person's config, user-decided, 2026-12-07, issue 746; in a recovery folder beside the caches, a folder per window inside the project's, gone when it is saved or closed), and a crash's work rebuilt as a copy among the backups and offered when the project next opens ("Recover unsaved work?": yes opens it unsaved under the project's name; when more than one window ended, the newest is asked about and the others' copies, or their folders that could not be rebuilt, are named in the question, 2026-12-15), a folder whose writer still runs left alone as another window's | main window, TAStudio Settings, Log Window |
| pianoRoll | a row a frame and a column a button; press, drag, paint, fill; frames picked (on the frame numbers, as in TAStudio, the thin column before them moving the machine there and picking the frame too, issue 828), put in, taken out, cloned, cleared, copied, cut and pasted (over or in) through the system's clipboard as the movie's lines (set once, read back, and set again when another program holds the clipboard open, said in the status line when it never takes: issue 485) (with their frame numbers when asked; a line that is not a frame's input pastes nothing), cut off, with TAStudio's keys; analog controls a column each with their values, a cell picked to edit and a drag painting its value; markers that can move with the frames, and keep their frame's state or not by default, several picked in the Markers list with Ctrl or Shift and removed at once as one undo step, the run's own staying (issue 494); undo and redo (a stroke is one step), and the undo history by Chimera's step names (undone or redone to a step, forgotten up to one, the most kept chosen, and the oldest forgotten while the history holds more than 1 GiB, the newest always kept: user-decided, 2026-12-15); follows the current frame the four ways TAStudio scrolls to it (into view, to the top, the bottom or the middle; every frame or only when it is out of view) and scrolls the wheel's frames a notch; edits that leave the hidden columns alone when asked (Chimera's "allow editing hidden columns" off: clear, paste, put in, take out and cut off change only the columns shown, and recording writes a hidden column only where a key or gamepad button held presses it, issue 762); a column painted with its pattern (Alt held, or always, or on the Auto-hold columns only, as TAStudio's Paint Patterns say), each control's own pattern kept in the project as Chimera keeps it (runs of values, the one it goes back to, lag frames passed over), the columns shown chosen in Config > Controllers, a box beside each control and a tab's at once (issue 391: TAStudio's Columns menu was too long with many buttons; Settings > Columns and the column menu's Show columns open it; a column shown or hidden marks the project changed), a column's menu on its name (Auto-hold, hide, show columns) with the Auto-hold columns marked: while the game plays an Auto-hold column's button is held, fired or follows its own pattern as "Choose pattern" says, and an analog one holds the value asked for when it was turned on (chimera issue 298), all kept in the project as Chimera keeps them; rows coloured as Chimera colours them (the current frame, the greenzone and its lag frames apart where a state is held, the frames an edit took out of it, every second player's columns striped), states and markers told by colour or by an icon, the roll's own colours over the theme's and its own font (TAStudio's Set Colors and Set Font); lag frames hidden as Chimera hides them (of a run, the first N; frames that were lag before an edit too, when asked; kept in the project); macros saved from the frames picked and placed at them, as .chimeraMacro files Chimera reads and writes (only the macro's columns written; pressed over, or put in before, when the file says so), and the recent ones; TAStudio Settings laid out as Chimera's form (Appearance, Autosave, Paint Patterns, Input Roll, Misc, in Chimera's words and number ranges), read when it opens and written only by Apply, with Chimera's warning for markers bound to input while hidden columns are not edited; its pattern editor as Chimera's (a control, its runs "0: On (x2)" and Loop to, Value and Count, Insert, Delete, Account for lag frames); Set Colors as Chimera's Edit TAStudio Colors (its twelve colours on swatches, OK, Cancel, Defaults the theme's; the two Frame# Column colours drawn on the frame numbers of frames the greenzone holds, lag or not, the current frame and frames not run as they stand keeping the wash, as Chimera's roll now does (owner, 2026-10-24), and Analog Edit Mode fills the analog cell being edited); Chimera's several input rolls: the column menu's New input roll puts another beside the one used (showing the columns hidden in any roll, when there are some, else the used roll's), each roll with columns of its own and as wide as they are, but no wider than its share of the room (the last taking the rest; stacked when turned; issue 442: a roll with more columns than the window had room for pushed the others out and drew under the side's boxes), the one clicked the one used (Config > Controllers says which roll its boxes are for), Delete input roll, Hide column and Show columns as Chimera's names them, and the rolls scrolling together unless Sync scroll across all input rolls is off; the project keeps the first roll's columns, and a project opened has one roll, as Chimera's; Undo History laid out as Chimera's (ID and Undo Step, the last done in the greenzone's input colour and those taken back in the lag colour, TAStudio's own colours; double-click undoes to a step; the right button's Undo To Selection, Redo To Selection, Clear History To Selection; Undo, Redo, Auto Scroll, Max:, Clear) | TAStudio (a C++ item draws the roll) |
| branches | other versions of the movie, kept in the project, each with its state in a file in the project's cache folder and the picture it had; loading one loads that state, or replays from where the two movies differ when the state is missing or is another machine's; loaded by a double click, or only gone to with the old control scheme (as Chimera does when not recording); a person loading another branch (the Load button, the menu, a double click, a hotkey) while the movie holds inputs or markers of their own the current branch (the one last loaded, made or updated) does not is told so in the message after the load, which Undo Branch Load undoes, and asked nothing; a script's load says nothing of it (owner, 2026-10-28, issue 395); a load pauses the game, and with TAStudio Settings' "Keep playing after loading a branch" on (off at first, kept in the person's config; user-decided, 2026-12-09, issue 786) a person's load (the Load button, the menu, a double click, a hotkey, Undo Branch Load) made while the game plays leaves it playing from the branch's frame, once a replay to it has landed, and one made while paused leaves it paused, as BizHawk's TAStudio does; a script's load (Lua's tastudio.loadbranch, MCP's load_branch) pauses either way, and the old control scheme's load is a seek, which pauses as every seek does; a branch's picture shown while the pointer is over it, no side longer than the branch screenshot size; with TAStudio Settings' "Branch screenshots show the OSD" on (off at first; user-decided, 2026-12-09, issue 766), that picture is the picture area as the window draws it when the branch is made or updated, with the counters, messages, RAM Watch's values, the input display and what scripts draw, taken at no side longer than the branch screenshot size, for the preview only (a state load still puts back the machine's own picture, and nothing of it is saved in the project); several picked in the list with Ctrl (one more or one less) or Shift (every branch from the one clicked before) and removed at once, one Undo putting them all back in their places (issue 494) | TAStudio's Branches box, TAStudio Settings |
| ramSearch | the engine's RAM Search, updated after every frame, of the machine's domains and its buses after them (the engine lists a bus as a domain, as the old window did: Ruffle's memory is a bus alone, issue 456), a search started when the window opens with none open and again with each machine opened while it is open, as Chimera's; laid out as Chimera's (its list with lines between its rows and columns in the theme's grid colour, RollGridLines, as Chimera's list draws them): its menus (File, Options, Search, Settings, Columns), toolbar and right-click menu; Compare To / By with a box each (previous value, specific value, address, changes, difference) and the Comparison Operator in Chimera's order; Detailed or Fast (a domain of 1 MiB or more starts Fast, and Fast hides the change counts), Check Mis-aligned, the domain, size (1, 2, 4 or 8 bytes; 8 shown unsigned, signed, in hex or as a double, issue 474), byte order and display (a new size reads the search again), Define Previous Value; the preview colours the rows the next search would remove; Auto-Search after every frame, not after a lag frame when told so; undo and redo, Copy Value to Prev, Clear Change Counts, Remove Selected, Go to Address, Add to RAM Watch, RAM Poke (the same window as RAM Watch's), View in Hex Editor, sorting by any column; a search kept in, read from, added from and truncated by .wch files; the warning for addresses past the end and the button for a setting that needs a new search; Chimera's messages and its question before acting on more than 1,000 rows; Freeze Address and Unfreeze All (the frozen addresses, below). The side keeps a margin from the bar beside the list and from the window's edges, and the window is never smaller than the side needs, the Search button whole (issue 742) | RAM Search |
| ramWatch | addresses kept an eye on, read after every frame, in a list with lines between its rows and columns in the theme's grid colour (RollGridLines), as Chimera's list draws them, shown unsigned, signed, in hex, in binary, as fixed point or as a float exactly as Chimera writes them, and 8 bytes unsigned, signed, in hex or as a double (issue 474; a .wch file names them q and F, Chimera's own letters); the previous value three ways, changes counted; Chimera's .wch files both ways (other emulators' too); a game core's properties watched by name, read and written as text by the engine; the marked ones shown over the picture where Chimera shows them. The window is laid out as Chimera's: its menus (Files, Edit, Watches, Settings, Columns), toolbar and right-click menu; rows picked one, several or a range at a time; New, Edit and Duplicate Watch in Chimera's editor (several watches edited at once, the byte order left as it is when they differ); Split Watch (a word or double word in hex or binary into halves), RAM Poke, Edit Separator, Add Game Properties, Purge Duplicate Watches; copy and paste as .wch lines; moves up, down, to the top and bottom; Default Domain; a click on a heading sorts the stretch between separators as Chimera does; Define Previous Value, On Double-Clicking a Watch, which columns show, recent files, all remembered; the warning for addresses past the end of their domain, clicked to take them off; Chimera's status line; Freeze Address and Unfreeze All (the frozen addresses, below). A separator spans its row, its text with no column lines through it, and Edit Separator starts from the separator's text (issue 690). An Edit menu (issue 682): Undo (Ctrl+Z) and Redo (Ctrl+Y or Ctrl+Shift+Z) take back and do again every change to the list - an add, a removal, an edit, a move, a sort, a separator, a new list, a file opened or appended - each undone list with the file it was in, and not changed when it is the list a file has; the values read and the rows picked are no change; the history is kept by the view model for as long as the window is open, never in the .wch file; Copy, Paste and Select All are in the same menu (window test `ram watch window`). Set Read and Write Breakpoint are not here, as in Chimera no core has memory callbacks. A .wch file dropped on the window opens as File > Open opens it: it asks about unsaved changes first (Yes, No or Cancel), then replaces the list; the first .wch of several is opened, other files are left alone (issue 623; window test `ram watch drop`) | RAM Watch |
| settings | the package's declared settings, those that apply, edits applied by starting the machine again with them, at frame 0 with the inputs kept, on every core (user-decided, 2026-12-15); the package's presets for the machine, written in as if typed (never the machine's own setting; a name the machine lacks named); shown, here and in New Project, in Chimera's settings grid: the name and the value side by side, a line between rows, the chosen row's description in a box under the grid, and a value set keeps the list where it was scrolled to (issue 417) | none: Chimera has no window for a machine's settings once it runs (they are chosen in the New Project window); scripts reach this one |
| luaConsole | Chimera's Lua Console, laid out as Chimera's: a list of scripts with lines between its rows and columns in the theme's grid colour (RollGridLines), as Chimera's list draws them, each started and stopped (toggled; a script stuck in a loop that never waits, even inside a pcall, is stopped too by Stop, Toggle or Stop All once it has waited for a frame at least once, or inside a function it registered: when a stop has not been taken within 0.15 seconds, a check is put on every known Lua thread of the scripts' until it is, and nothing is checked while no stop waits; a script's first run before its first wait and a console line that never ends still freeze the window while it waits for them, a Stop on another row or Pause still waits for the scripts' thread so press Stop All when unsure which script hangs, a Stop waiting past 0.15 seconds during a slow job cuts a busy healthy script short with that error and slows scripts until taken, a script's own debug.sethook hook is overwritten across such a wait, and a coroutine a script created itself stops only once it gives control back; Stop All also stops any registered function that a console line added; a click on a row waits for nothing, so a hanging script can be picked and stopped; owner, 2026-12-15), paused, moved, duplicated, edited in the person's editor or taken out, with separators between them; the Script column widened or narrowed by dragging its heading's right edge, 40 pixels at least, its width kept in the settings (issue 586); the count of scripts above the list; sessions (.luases) written and read as Chimera writes them, the paths beside the session's file relative to it; scripts (.lua) and a session dropped on the window opened as Open Script and Open Session open them, other files left alone (issue 561); New Script from the Lua folder's .template.lua; recent sessions and scripts; Chimera's settings (Disable Scripts on Load, Toggle All if None Selected, Reload When Script File Changes; what scripts print goes to standard output too with --headless, where nobody sees the window, and Duplicate to Stdout is gone from the menu, owner 2026-11-06, issue 529); the output, at most 100 writes a frame as Chimera's, its lines picked and copied; the line typed into, an expression's values printed and Up and Down through the lines typed before; Active Registered Functions (call, remove, remove all) and the Lua Functions List (each library's functions with their parameters). Closing it stops every script, as Chimera's | Lua Console |
| mcp | Chimera's MCP server (docs/mcp-server.md), in Tools > MCP Server... laid out as Chimera's: started and stopped, the tick box that lets the agent change the project (remembered; --mcp-allow-changes for one run), the command that sets Claude Code up with the program it starts (bin/chimera-mcp, which needs no DLL of the folder's), the log of every call and Save Log...; the title bar and the menu's icon say when it is started, and --mcp-server starts it from the command line. The engine answers what needs only the machine; the window answers the rest as Chimera does, in its words: the work kept as a branch before the first change, server_info, pause and resume, save_project, close_tastudio, the markers and branches listed, set_input, insert_frames, delete_frames, undo, add_marker, save_branch and load_branch (each change made by TAStudio's own calls, so it is in the piano roll and a step of its undo history), seek, advance_until, capture_series, create_project (the agent's answers through a New Project form of its own, never shown, as Chimera's wizard takes them; what is missing said, firmware not found listed with the files that would do), and Lua: lua_functions (as the Lua Functions List lists them), run_lua (shown in the Lua Console and run there as a script of its own; what it returned given back as JSON, waiting for a frame refused) and lua_script (a file started as Open Script starts one, or stopped and taken out) | MCP Server |
| toolWindows | what Chimera puts at the end of every tool window's Settings menu (in a Window menu where the tool has one, as TAStudio does): Save Window Position (on at first: the window opens where it was left, at its size; TAStudio keeps only its size, as it opens beside the main window), Stay on Top (Windows only, as Chimera's), Float From Main Window, Restore Defaults (the tool's own settings too); File > Close where the tool has a File menu. The Lua Console and TAStudio have them; the other tool windows get them as each takes Chimera's menus | every tool window |
| newProject | a project made before any machine runs, as Chimera's New Project window makes one: the core among the installed packages, the cores folder looked at again each time the window opens (a package put in the place of another while the program runs is the one used, and a chosen core whose package went starts over with its new one, issue 423) - emulators or game cores (remembered), a line a package with its version dated in Chimera's clock (issue 331), the package's hash where two are of one core, and its systems -, its machine, its renderer (asked beside the machine and named for what it is, with what a hardware one costs, as Chimera asks it), files in the slots its package declares (kinds - narrowed to those the chosen machine claims, as Chimera does -, how many, the ones a choice rules out, at least one of a group, names a slot asks for, a cue's tracks checked at once), the settings that apply (with the options and default the chosen machine narrows a setting to, its `settingOverrides`, as Chimera has them), when the machine's clock starts (the last row of the settings list, scrolled with them like any other, owner 2026-10-27; Chimera's row sat under the list: UTC, written as 2017-05-27 12:44:28, the sandbox's own at first, from 1970 to 2200; kept in the project as clockStart only when it is another, given to the machine before it first runs, and part of which machine a project makes, so states of one start are not used for another: owner, 2026-10-24, issue 366), the firmware found by the engine's rules or chosen by hand (a file whose hash is not the declared one is refused, except by a game core, whose project then pins that file's own hash; a file chosen by hand is remembered, as Chimera remembers it, so the project finds it when it opens; Scan Folder looks through a folder, with its subfolders or not, for what is still missing - by hash where the package gives one, else by the declared name - and that folder becomes the firmware folder when the one set is not there, as in Chimera (issue 293)); the settings a core suggests for the game (asked the same way, once a game, with the files, slot map and settings chosen so far, taken back for another game), and what the game has of its own: settings after the package's and, for a package that says `gameFirmware`, firmware after the package's (one by a package setting's name or a package firmware's id is dropped); the core is asked for its suggestions again whenever any picked file changes, in any slot (what it suggested and the person has not changed is taken back first, a value the person changed is left as theirs); a project's open asks the core again what its game needs, as Chimera does; what is missing said a line at a time; made and opened, written nowhere until its first save, which asks where it goes (as Chimera does); Create waits, its buttons off, until the project is made, as Chimera's waited behind its progress window: the window then closes, and a project the engine refuses (a file of a format its slot does not take) is said on the wizard's line with the files page shown, as Chimera's went back to it (issue 422); opened on the last project's answers - its core, machine, settings and the files still where they were found, the firmware where this core last had it - with the core still asked about the game but its values not put over the project's own; a setting holding a value the chosen machine does not offer (one chosen for another machine, or the last project's under a package that has changed) is put back to that machine's own default, the one the engine starts it with, and the wizard's line says so (2026-12-15); another game then takes back the settings that still hold what the core suggested for the project's game (Chimera issue 214), and a game's own setting values go when another game comes; a file dropped on the main window starts it, as in Chimera: the first core that takes its kind (on the last project's answers when they are that core's, its files too only when the file dropped is one of them, so another game does not get the last game's disks: issue 398), the file in the slot that takes it - in place of what a full slot held, where Chimera adds it beside and complains. Laid out as Chimera's wizard, a page at a time with its headings, < Back, Next > (Create on the last) and Cancel beside a line in the error colour: the kind, core, system (a box that is not a choice for one) and renderer with what a hardware one costs and Chimera's issues link; the files, a box a slot titled with how many it takes in Chimera's words (exactly one, 1 to 8), its formats, a list that takes dropped files (every one of several dropped together, issue 425, added in the order of their names with numbers read as numbers, so "Disc 2" comes before "Disc 10", issue 658), Add..., Remove and the swap-order arrows (the file moved stays picked so an arrow can be pressed again, and after Remove the file that took its place stays picked, issue 657; the view model keeps the pick: `pickFile`, and the slots' `picked` column), a slot only settings open and the machine closes left off, one the files close greyed and said unavailable; the settings, the machine's presets above them (Applied "name": n settings, as Chimera says) and what the core suggests; the firmware, Chimera's four columns green or red (each made wider or narrower by dragging its heading's right edge, and a name cut short shown whole in the tip under the pointer, issue 706; the headings end where the table does, cut there when the columns are wider and the last column taking the rest when they are narrower, issue 723), Select File..., Clear (until the page is shown again) and Scan Folder..., whose folder dialog carries Include sub-folders. A page goes on only when Chimera's would ("Disks: needs at least 1, has 0", "X is required and not provided"); the files page is skipped for a package with no slots and the firmware page when nothing is called for. A file whose kind the slot does not take is refused, naming the slot that takes it, else the kinds this slot takes (issue 664, user-decided 2026-11-27: Chimera added it and said so); more files than a slot takes are said at Next, as in Chimera. Chimera's compile step, its last page, for a package that says "precompile" (RPCS3): the game's code compiled before the project is made, by compile sessions of the headless runner side by side (chimera-run --project <the files and settings so far> --precompile I/N, as many as the engine says the machine can spare), each a share; what they store is the game's manifest.json in its folder under the compiled code's root, named by the game's SHA1, listed with each module's state (the list follows the module stored last while the sessions run, until the person scrolls up from the end, and shows the end again when Compile is pressed), a progress bar (busy, not empty, until the first piece of work is done, which for a big game's executable is minutes), the count "Compiling D of T modules..." and Compile and Stop; the count is what the sessions say, added up, and never shows more done than the game has nor a total lower than one it showed (issue 618, user-decided 2026-11-20: it said "116 of 95", the bar sat still for minutes and the list stayed at its top); Create (and Next) wait, in Chimera's words, until every module is there, and a module gone is said. Tested with the synthetic core's own compile session (six modules) and with stand-in sessions that count wrongly (the view models' test `compileStep`) and that stall and then store eighty modules (the window's test `compile page`); tried by hand with RPCS3 and two PlayStation 3 games (Bejeweled 3, Sonic Unleashed), as the design log says. A large file picked (16 MB or more: a game of twelve gigabytes, a disc image as firmware) is read for its hash away from the window, so the window keeps answering (user-decided, 2026-11-17, issue 611): a bar over the Back and Next buttons shows how much has been read (`hashDone` of `hashTotal`, the file named, told a few times a second), with Cancel (`cancelHash`). Cancel keeps the file where it was picked, marked "(not read)" in its slot; Create or Compile reads it again with the same bar and goes on when it is known, and picking it again does the same. The engine's `ce_sha1_file_progress` does the reading and honours the stop within a megabyte, and a hash already known (`ce_sha1_file_known`) or a small file is taken at once as before. While it reads, the compile page says so and looks again by itself when the hash is known. The firmware folder is read the same way: Scan Folder reads the files it must hash away from the window and goes on when they are known; Cancel stops it and keeps what the files read so far matched, and the firmware found by the rules at each look is not held up by a large file in the folder (it is found once that file is read). Putting the window away stops the reading. Create's own reads already run on the machine's thread under "Making the project...". As Chimera's: the sessions halved and run again when memory runs out, with Chimera's words when one alone runs out, and the sessions' memory setting in Pre-Compiled Modules. The line at the bottom is in the error colour only when the view model says its text stops the wizard going on (statusIsError: a file that cannot be read, a project not made, and what Next refuses); information and progress (a core chosen, Making..., what a scan found) are in the text colour (issue 620). With no core to choose, a note under the boxes says to download a core (a .chimeraCore file) and put it in the cores folder, with a link to the list of cores in Chimera's README, which only opens the person's browser (Chimera downloads nothing), and Open cores folder, which makes the folder first if it is not there, as the Core Manager's does; the folder is looked at again when the window comes back to the front (user-decided, 2026-12-07, issue 736). The line with the link for issues wraps where the window is too narrow for it, instead of being cut off (issue 737) | New Project |
| hexEditor | Chimera's Hex Editor, laid out as Chimera's: its menus (File, Edit, Options, Settings) and right-click menu; a box titled with the system, the domain, its addresses and what is being typed; the column numbers, the addresses, the values 1, 2 or 4 bytes at a time in either byte order, and the text they spell (as ASCII, or through a .tbl file); only the lines on screen read, after every frame while the window is open. One address highlighted and others beside it (Ctrl, Shift, a drag), the keys moving as Chimera's (arrows, Page Up and Down, Home, End, Tab, Escape, with Shift taking in what they pass); hex digits typed written in once a value's worth is in; Increment and Decrement; Copy (the bytes), Export (the values), Paste; Find (hex or text) with Find Next and Find Prev, as Chimera looks; Go to Address, Add to RAM Watch, RAM Poke; Save as binary, Save as text, Import as binary; File on Disk (the game opened by itself, edited in memory and saved back); Custom Colors, remembered with the domain, size, byte order and recent tables; Freeze Address, Unfreeze Address and Unfreeze All (the frozen addresses, below) | Hex Editor |
| controls | Chimera's Controller Config: the buttons' keys and gamepad inputs (Normal Controls), the keys that fire a button while held (Autofire Controls: pressed on the frame the key goes down and then as the autofire pattern says, counted from that frame), and what moves each analog control (Analog Controls: a gamepad axis caught by wiggling it - 20000 of movement, as Chimera's - or the pointer over the picture, Bind!, Unbind!, Flip Axis, sensitivity -200% to 200%, dead zone 0% to 50%, and a key for either end, worked out as Chimera's latch from physical); the package's at first, from its default_keybinds.json groups, the section named for the machine's controller as Chimera reads it (else the one that names most of its buttons). Laid out as Chimera's: the three kinds in tabs (Analog only when the controller has analog controls; Feedbacks left out: the engine has no rumble), a tab a player inside each when there is more than one ("Player N" for "PN ...", else "Console"), a box and its name down columns, the box taking the next key or gamepad input pressed while it has the focus (a gamepad's face buttons are kept by their place, as on an Xbox pad - "X1 A" is the bottom one on every pad - and shown as the pad in use prints them: "X1 Cross" on a PlayStation pad, "X1 B" on a Nintendo pad, the pads looked at while the window is open so this shows at once; under the controller's picture, a Gamepads group with each gamepad open: its name, a Swap A/B and X/Y box, for a pad that reports its face buttons by their letters so SDL has their places wrong (padSwapped), and a Button labels list - Automatic, what SDL says, or Xbox, Nintendo or PlayStation - for a pad SDL labels wrongly (padLayouts), both kept per pad model by its USB id; Escape empties it; Auto Tab: the key replaces the box's keys and the next box takes the next, off it is one more), its arrow giving Escape and the pointer's buttons (which hold what they are bound to while pressed over the picture; a button let go is told where the pointer was, not where Qt's emptied point says, issue 424), and in a button's box or an analog control's key box (not an autofire box's, nor Configure Hotkeys') the wheel turned up or down, `WMouse WheelUp` and `WMouse WheelDown` (issue 757): each notch turned over the picture presses what it is bound to for one frame, with a frame let go between two notches so a game that acts on a press sees each, recorded in the movie as a key's press is; a trackpad's small steps add up to notches; at most 35 notches wait; a wheel binding alone does not make Capture Mouse capture, the package's picture of the controller beside them (its "picture", the machine's own when the package is more than one), the tips, Auto Tab, Misc... (Load Defaults, Clear), Save and Cancel; the window's title is the controller's name and "Configuration", and it works on a copy, kept by Save. Which controls TAStudio shows as columns is chosen here too, in the same copy (issue 391): a box at each button's and analog control's left, and above them the sentence "A ticked box makes the control a column in TAStudio." with Show all and Hide all for the tab shown (issue 418); with several input rolls, the boxes are for the one used, and the sentence names it. What differs from the package is remembered per core. The pointer as a relative axis, as Chimera's: catching the pointer's axis where it is already bound goes from where it is (WMouse X/Y) to how far it moves (RMouse X/Y) and back, the movement added up and read once a live frame (a frame replayed leaves it), scaled as Chimera scales it: at 100%, 120 pixels in a frame push the control all the way and more push it no further (the movement went in unscaled before 2026-10-26, about 83 times too weak). The percentage is Chimera's relative mouse sensitivity, 1% to 1000%, a box at the foot of the Analog tab (Chimera has it only in its settings file; owner, 2026-10-26), part of the window's copy kept by Save, and carried over from Chimera's settings. Chimera's Capture Mouse (its hotkey, the middle button by default, routed as keys are by Key Priority; "Nothing is bound to the mouse, so the cursor is not captured. Bind an analog control to the mouse in Config > Controllers > Analog Controls." for ten seconds when no analog control is bound to the pointer, in every language by the words of its own menus (issue 757); "Mouse cursor captured, press <key> to uncapture" for seven seconds; remembered): while the window is active the pointer is hidden over the picture, and the machine is told of a pointer of its own (WMouse X and Y, the pointer's buttons) that moves as the real one does and stops a pixel inside the picture's edges. Qt has no cursor clip and no raw mouse input, so the real pointer is looked at every 8 ms: how far it moved is the movement (RMouse X and Y), and it is put back in the middle of the picture once it is a quarter of the picture from there, so the movement goes on past the picture's edges as Chimera's raw mouse does (issue 703). Where the pointer cannot be put back (a system that does not let a program move it, or moves it only later), and while a menu or a dialog is open over the window, the real pointer is the machine's and is kept a pixel inside the picture, as before: its movement stops at the edges. Capture Mouse ended with the window active, the real pointer is put where the machine's was. A game's own names for its controls (the core's labels) show where Chimera shows them, in the tooltip over a TAStudio column's title ("P1 A (Jump)"); Chimera's Controller Config does not show them either | Controller Config |
| help | Chimera's Help menu: the site in the browser, the build and the core open, with the system it runs and its renderer setting, in a bug report's words (Copy Version Info), a report's first lines filled in from the session (build, core and version, the system the core runs, the computer's system and card, processor and memory, the project's files, the renderer setting at its default too and the settings off their defaults, issue 698) with the files worth attaching (the project's save data among them, the files of its slots whose id starts with "save", so the project in the zip opens: issue 719) and a zip of them all and the game's picture (Report an Issue, laid out as Chimera's form and a dialog of the main window: the link with Open in Browser and Copy Link, the text with Copy Text, the files each ticked, the game as it was when the window opened first, Save as Zip... deflated as Chimera's and said in its words, into Config > Paths' Bug reports folder (Reports), made if it is not there yet (issue 435), the sandbox's log looked for beside the program first; nothing is sent, and the core log is listed while it is kept; a crash note is listed only when it was written since a report was last saved and, with a project open, is that project's (issue 659); Chimera's newest crash note is not, as the window writes none), Export Core Log, and About. Export Core Log is Chimera's Tools > Export Core Log, moved beside Report an Issue (owner, 2026-10-27) and drawn as a log page with a bug, with a green dot while the log is kept, as MCP Server's icon has while its server runs (tools/draw-core-log-icon.py); the session's: the engine keeps what the cores write in a file only when asked, never remembered, a restart offered so it covers the core from its start; it says what the log is before asking where to save it, offers the open core's own folder of Output, made as the dialog opens and removed again if it is still empty when the dialog closes (user-decided, 2026-12-15; the Output folder itself while no core is open, issue 722; Config > Paths' Debug Logs folder before), and brings the main window up so its questions are not behind TAStudio (issue 498) | Help menu, Report an Issue |
| mediaMaker | Chimera's Reproducible Media Maker, laid out as its form and a dialog of the main window: a folder packed into one file the same on anybody's machine (a stored zip, an ISO 9660 + Joliet disc, a FAT12 floppy), named beside the folder, how far it has got (Stopping... when cancelled; closing the window cancels), its SHA1 and size said as Chimera's (1,474,560 bytes); an installed core's disc recipe used for a folder it is for (the engine packs: ce_media_make). The window is as tall as what it shows needs (never under 380 pixels): the result, with its SHA1 and size, wraps over as many lines as it takes and the buttons stay under it, whatever the font's size (issue 619; window test `media maker`, at 9, 12 and 16 points) | Reproducible Media Maker |
| customize | Chimera's Customize window, for what the window has: start paused (ticked at first: every project opened or made waits paused, owner 2026-11-02; unticked, a project opened runs unless the person paused the last one; the same project started again - Restart, a change that restarts it - runs or waits as it was left; a --headless run is never held, as nobody is there to press Play), start full screen, background input and skipping lag frames (the session's), never ask to save (on quitting it skips RAM Watch's, the Lua Console's and Macro Input's questions too: user-decided, 2026-12-15), scripts during turbo, the key priority cycle without "both", Enable Context Menu, the machine's thread and the picture's run on the processor's performance cores (Advanced, on at first; Windows and macOS, issue 773, docs/platforms.md); laid out as Chimera's (General with Startup Options, Advanced; Chimera's words), the boxes a copy kept by OK and let go by Cancel, and remembered. "From controller only" is shown ticked and greyed: here the keyboard is only ever the window's in front. Keys are named as Chimera names them, by their place on the keyboard as the key there on a US keyboard, whatever the layout makes it (a French keyboard's A key, where a US keyboard has Q, is "Q"; Shift+1 is Shift and Number1): the scan code on Windows, the XKB key code of the evdev rules on Linux (X11 and Wayland), the virtual key code on macOS, from tables (key_codes.inc), which give a key the name it has on a PC on every system, so that a binding means the same key wherever it was made (a Mac's Backspace, labelled delete, is "Backspace" and its forward delete "Delete"; the key beside the left Shift on a European keyboard is "OEM102" everywhere; 2026-12-15); a key no table names, and a key event no keyboard sent, by Qt's key. Handle alternate keyboard layouts names a key on Windows by what the layout makes it, the keypad and the modifier keys still by place (Chimera's names both Alt keys Windows keys there; here they stay Alt), and does nothing elsewhere, as Chimera's. Merge L+R modifier keys (on at first) names both Shift keys "Shift", else "LeftShift" and "RightShift", likewise Ctrl and Alt, with a combination written in Chimera's order from the sides held ("LeftCtrl+LeftShift+S"); changing it asks Chimera's question, and Yes rewrites the keys bound as Chimera's does, in the hotkeys and in every core's controls remembered and the open machine's (Chimera's rewrite missed every key after the first of a list, for the space after the comma; here each is rewritten, and a key there twice kept once). A core never configured keeps its package's keys, which name both ("Shift, LeftShift"). Single instance mode, on Windows only as Chimera's (greyed elsewhere; read when the program starts): a second start finds the first's named mutex, hands the files it was given to the first through a named pipe (Chimera's payload, each argument's UTF-8 in hex joined by '|'; the pipe refuses other machines) and ends; the first opens the first file as the window opens one, asking about the open project's changes first. The mutex and pipe names are Chimera's own (owner, 2026-10-26), so that the window and Chimera's own program never run as two single instances at once, and they stay so (user-decided, 2026-12-15: the recommended answer, accepted with the others). The mutex is one per Windows session but the pipe's name is one per computer, so a second person signed in on the same Windows computer cannot have a single instance of their own while the first person's Chimera runs: it is accepted that each of the second person's starts then opens a window of its own. Read from the code and not tried on Windows: today such a start may instead end without opening anything, because it finds the mutex of the second person's first window and then hands its files to the pipe of that name, which is the first person's and refuses it; making the start open its own window is a fix still to be made. Enable Wii U/Switch GameCube Adapter Support, as Chimera's, decides whether SDL reads USB devices itself (off, SDL_HIDAPI_LIBUSB=0 is set before SDL starts; read when the program starts). Gone, as from Chimera (owner, 2026-10-24): Skip waterbox integrity checks (a flag nothing read), and Run in background and Pause when menu activated - nothing pauses the machine but the person, whatever window is in front or menu open | Customize |
| messages | Chimera's Messages window: where each of the ten things over the picture goes (the speed, frame counter, lag counter, input, watches, messages, rerecords, autohold, game time, real time), as a corner and a distance from it, Chimera's places at first; Game Time is listed only while the open core has a timer of its own, its place kept either way (issue 470); the four colours (a colour left at Chimera's default is the theme's, as Chimera's OSDManager decides); how long a message stays; messages stacked (the newest at their corner) or only the newest; Restore Defaults; remembered. Laid out as Chimera's: Message Type (each with where it is) and Message Colors (a swatch to click and its hex) down the left, Position on the right (a small screen to click or drag the mark on, 244 by 180 as Chimera's, a corner to count from at each of its corners, x and y); changes show at once and Cancel, or closing, puts back what was there. The input display is drawn in the Previous Frame Input colour while TAStudio's recording mode is on, because the input shown is then the person's own, and in the Movie Input colour otherwise (user-decided, 2026-12-15) | Configure On Screen Messages |
| display | Chimera's Display Configuration, in Chimera's three tabs (Scaling & Filtering, Misc, Window; the values a copy kept by OK and let go by Cancel), each a grid as a core's settings are (owner 2026-11-06, issue 527): a row an option, its name on the left and its control on the right, under headings, and what the row under the pointer, or the row chosen, does and takes in a box under the grid; the Windows-only rows shown on Windows only: the picture's shape (its raw pixels, the machine's own, a size or a ratio; the machine's own is the size the package declares, as Chimera's virtual size, or the picture's height at the shape a core reports while it runs, so a 640x400 picture declared 640x480 is 640x480 at 1x, issue 414; the choices greyed unless the ratio is kept, as Chimera's), kept with bars or stretched, grown by whole steps only or freely, its edges cropped, drawn sharp or smoothed (bilinear), Defaults; Display Features (Full, Minimal - drawn as Full, as Chimera's -, Absolute Zero), titles kept static and the words every title ends with (Chimera's title: the speed while nothing is drawn, the game and its system, the project's file marked when changed, then those words); windowed, the caption's buttons, the menu, the status bar, the frame (none, thin or thick: thin is drawn as thick, Qt has no thin frame for a main window), the place and size kept, stay on top (Windows only, as Chimera's window shows it); full screen, the menu, the status bar, the pointer hidden after two seconds still; double-click full screen; all remembered. The fitting is worked out in the view model and tested; the window draws the rectangle it gets, worked out in the screen's own pixels and with its edges on them, so that on a screen scaled to 125% or 150% integer scale gives every game pixel the same whole number of screen pixels, while View > Window Size's 1x to 10x stay in Qt's scaled units (user-decided, 2026-12-15; window tests `picture scale`, `picture scale 125` and `picture scale 150`). User Prescale (1 to 16) and Auto Prescale as Chimera's: the picture grown pixel by pixel by whole steps before it is drawn, and with Bilinear first grown by the largest whole steps that fit where it is drawn (each side its own, the crop not counted), so that smoothing blurs only the last, smaller step; drawn sharp by a graphics card the picture is not grown at all, as it gives the same pixels (measured on Direct3D 11 and OpenGL; Qt's software renderer samples otherwise and is grown, issue 568); a side never past 8192 pixels, the steps taken back as Chimera's are; Defaults turns Auto Prescale on, as Chimera's. Scale OSD text with system scale (on at first, as Chimera's): off, what is drawn over the picture (the counters, the messages, the watches) and its distances from the corners keep their size at 100% on a scaled screen. Scale OSD text with the window (on at first; owner, 2026-10-29, issue 401; Chimera's stays the same size): that text, a script's gui.text with it, and their distances from the corners grow with the window, 12 pixels being a 480-pixel-tall picture area's, never smaller; with it off, they are the size OSD text size gives, in pixels (8 to 64, 12 at first; owner, 2026-11-04, issue 488), greyed while the text grows with the window; Encode Video's Capture OSD writes them as the window shows them. The snowy null core as Chimera's (Misc), as falling snow instead of Chimera's white noise (2026-12-20): with nothing open, flakes of three depths drift down and sway over the idle mark, a new picture every sixtieth of a second (the idle picture's turns follow the screen's frames, not a timer); never, always, or the week of Christmas (December 20th to 26th, days 354 to 360 of the year, Chimera's default, the same names as its SnowyNullCore setting); the far flakes (small and dim) fall behind the eye, which hides them, and the near ones (large and bright) in front of it; and an option, on at first, that snow lands on whatever the mark covers, settles into drifts and rides the eyelid and the glance; the mark is drawn brighter while it snows, so that a hidden flake is plainly hidden; both remembered. Enable Windows Fullscreen Hacks with Chimera's note (Windows only): a border kept round the window in full screen (Qt's own way, its Windows window's setHasBorderInFullScreen), so that Windows does not take the screen for the window alone; Chimera puts a 1-pixel border round its picture for the same reason; Mouse Capture Forces Stay on Top as Chimera's (shown on Windows only) | Display |
| paths | Chimera's Path Configuration: its global folders, in its order (Base, ROM, Firmware, Movies, Movie backups, A/V Dumps - where Encode Video suggests a video goes -, Tools, Lua, Themes, Watch, Debug Logs, Bug reports, Macros, Temp Files; Save data went with Export Save Data, a core's own window now, issue 610), and Output, where a core's own files go by default, each core in a folder of its id (the package's file name without .chimeraCore, never its version: output/flycast); nothing is made until a file is written there, screenshots go there, a file a core's own window saves (Export Save Data's) and Help > Export Core Log's log are first offered there, the core's folder made as the dialog opens (issues 717, 722) and removed again, with Output if it was made too, when the dialog closes with nothing saved there (user-decided, 2026-12-15; a folder that holds anything, or was there before, is never removed), and there is no folder for a system (issue 655). A path is absolute, or starts with "." for the base (which starts from the program's folder), ".." for the folder above it, or %exe%, %rom% or %recent%; anything else is the program's folder, as Chimera does; a relative Watch or Debug Logs folder is under Tools. Changed ones are remembered; the backups, the firmware folder (both ways with the Cores window), screenshots and themes follow them, and the file dialogs open in their folder, or the nearest one above it that is there (nothing is made): New Project's game files in ROM's (where the last game picked there came from, while Always use recent path for ROMs is on) and its firmware in Firmware's (issue 402); the Reproducible Media Maker's Browse... in ROM's when one is set, else where its last folder was picked (issue 702). The Movies folder is made at the start and whenever the paths change, as Chimera makes it, and Save Project As proposes the game's name there until the project has a file of its own, which it proposes after (issue 399); a project with no game file of its own (a game core's, as OpenSamurai's) is proposed under its title, else its core's name, and never under a name the dialog had for another project (issue 705). Temp Files, when set, is the program's temporary folder (TMPDIR, TMP, TEMP and TEMPDIR, as Chimera sets them), and emptied it is the system's own again. Laid out as Chimera's: Always use recent path for ROMs (the ROM rows greyed while it is on), Special Commands (a window as wide and as tall as its texts need in the language in use, its OK button in view, issue 827), one list (no tab by system, issue 655), a row a folder with its browse button (a folder picked is made relative to its base when under it), Save, Defaults, OK and Cancel over a copy. One difference from Chimera's code, on purpose: ".." is the folder above the base (Chimera's makes it the base itself, the trailing dot dropped by Windows). Chimera has Base, ROM, Savestates and Screenshots for each system; this one has none (issue 655), and a saved setting for one is ignored | Paths |
| firmware | Chimera's Firmware window: every installed core's declared firmware, asked of the packages when the window opens, one group a core (its versions together, the emulators before the game cores) with Chimera's line for it, a line a declaration (an id declared for many releases is a line each, and more than eight show only those on hand until "Show every release" is ticked), each with Chimera's mark, words and colour - found and its hash matches, found by name, or by size and name; the right size but a dump the core has never seen; not the size the core expects; a chosen file that is gone; not found, or optional for a declaration the core starts without (`"required": false`, which is not counted among the missing files: user-decided, 2026-12-15) - where it was found (the Firmware folder, or chosen), and what the line picked says in full (what it is, what the core expects, when it is needed, what is on hand and its hash). Show: All, Emulators, Games (remembered). Chimera's Find box: a line stays when its core, the firmware's name, id or release, the file name asked for or the file found holds the text, any case; a core's files fold to one line ("+ Synth Bios: 10 files"), opened by a double click or +, folded by -, and the right-click menu folds or opens one core or all; Open Folder shows the folder of the file found for the line picked; the hashes of the files read are kept in file-hashes.txt in the data folder, so a rescan reads only new or changed files (owner, 2026-10-24, issue 368), and files written less than two seconds before they were read, whose hashes are not kept (2026-12-03). Set File... (or a double click) remembers a file where it is, a pinned dump under its own hash as Chimera keys it; Clear forgets a chosen one; Scan Folder... hashes a folder, and below it while the folder dialog's Include sub-folders is ticked (it starts ticked), and remembers every declaration it answers, and a folder that answered any becomes the firmware folder when the one named is not there (Chimera issue 293); Rescan. A requirement with no hash whose size and name hints point at several files says so, as Chimera's ("2 candidates - choose one with Set..."), and the list keeps its scroll place across a rescan. The window opens as wide as its columns need, so they are all in view with no scroll bar along the list's bottom, and the last column (Status) takes the room left in a line, its heading and its text alike, so no text runs on under the scroll bar (issue 826) | Firmware |
| dataFolder | Chimera's Data Directory: where everything the window keeps for the person lives (each project's cache, the unsaved work kept against a crash), how much is there and free on its drive (as Chimera writes sizes), and a way to send it elsewhere: recorded here, done at the next start before any of it is open (a rename where it can be, else a copy checked before the old is deleted; a failure leaves the old whole). Laid out as Chimera's: what it holds, where it is, the figures, the change waiting, Change..., Use Default, Keep Current, Open Folder, Close; picking a folder asks Chimera's questions (use one that already holds data as it is, or move what is here, with a warning when it may not fit). CHIMERA_DATA_HOME decides it when set, as Chimera's (the window says so and changes nothing) | Data Directory |
| precompiled | Chimera's compile cache and its Pre-Compiled Modules window: for a core whose package says "precompile" (RPCS3), the engine is given a folder for the game, named by its SHA1 under Cache/PrecompiledCode in the data folder (before, the window gave none, so such a core compiled at every boot); the window lists those folders, named, dated and counted by their manifest.json when there is one, and removes the ticked ones, never the open machine's. Laid out as Chimera's: how many games and how much, and what removing costs, at the top; a row a game with a box to tick (Game, Compiled by, When in local time, Modules, Size in Chimera's words; a game nothing can name greyed, one missing pieces in the error colour); what the row picked means under it; Remove (with what it frees, asked first), Open folder and Close. and Chimera's Memory per compile session (GB), 1 to 256, 8 at first, remembered: as many compile sessions run side by side as the computer can give that much each | Pre-Compiled Modules |
| registers | the registers Lua's emu library reads and sets (emu.getregisters, setregister, totalexecutedcycles), as the core gives them; no window of Chimera's (a core's CPU Registers is its own, issue 610) | none |
| coreTool | one of an installed core's own tools (its package's `tools`, docs/project.md; the cores view model lists them, `coreTools`): its window drawn from the declaration - what it does, each file it reads (Up and Down for one that takes several), its options, each file it writes where the person chooses (suggested beside the file it is named from) - run in a process of its own (chimera-run --run-tool) with Cancel, and what the core said, or what it refused in the error colour | CoreTool.qml (Tools > Core-Specific Tools > the core > the tool) |
| coreWindow.<id> | one of the open core's own windows (issue 610): the properties, commands and lists the core described when it opened, their values what the core last answered (asked again after each frame, each change and each wait while the core holds its frame), a change or command sent to the core; `coreError` what it refused. The session lists the core's windows (`coreWindows`) and says when the core holds its frame (`held`) | the core's own QML from its package, in a locked-down engine (core_windows.cpp; Emulator > the window) |
| macroTool | Chimera's Macro Tool (Macro Input): the entire movie and zones of it (a start and an end frame, or a .chimeraMacro loaded), each named, with Overlay and Replace and the columns it carries; placed at a frame (one undo step), saved as a .chimeraMacro Chimera reads - a zone of some columns written as Chimera writes one (grouped by player, axes before buttons) - and zones not saved asked about on closing. The piano roll's Save Selection to Macro and Place Macro share its code. The window is a step-by-step wizard (owner, 2026-11-05, issue 511), with the File menu kept (Save Selected As..., Load Macro..., Recent, shared with TAStudio's Recent Macros): it says what a macro is and offers two ways through - make one (its first and last frame, or TAStudio's selection; the controls it carries, ticked in a grid; its name; then Save as File..., Place It..., or both) or place one (a zone of this session, the entire movie first, or one loaded from a file; the frame it goes to, with Current; written over the frames there or inserted before them; its buttons pressed on top of what is there or not; Place). Back before the controls lets go of the zone that pass made; asked on closing, Yes saves each macro not saved. Every row of its menus starts its text in one column, File > Recent too (issue 741), as in RAM Search, RAM Watch, the Hex Editor and the Lua Console, whose rows without a picture keep the picture's column | Macro Input |
| encoder | Chimera's File > Encode Video, as Chimera's own design has it (its docs/encode-video.md): a video is an encode of a run, made in one act. The window asks for everything at once: the file, the ffmpeg command (typed, or one of Chimera's nine presets; the box names the preset the command is, and the file takes the extension of the container the command names), the two markers to encode between, both included (it opens on Run start to Run end), a size of its own (padded or stretched, nearest pixel; otherwise written in the shape the machine shows, issue 375) and whether to sync to the sound (on at first, as Chimera's). Start Encode keeps where the machine is as a state file the engine writes in the project's cache folder, winds the run to the first marker, plays it read only as fast as it goes, keeping no state, pipes every frame and its sound to ffmpeg as a NUT stream (Chimera's muxer, ported), and gives the machine back on its frame, paused or running as it was. A video already at that name is not replaced without asking; progress, recent and average frames a second, time left and the sound's levels are shown in Chimera's words (frame 1,234 / 5,000   42 fps (avg 60 fps)   about 1m 3s remaining), and View > Display FPS updates with the live encoding speed every half second (user-decided, 2026-12-21, issue 864); what the window refuses (a start the encoder turns down, a video kept rather than replaced, a folder or video gone) is said in the status line in the error colour, as Chimera's, and with no project the menu says Chimera's "Open a project first"; Stop and closing the window end it; a picture whose size changes starts a new file (name_1.mp4, name_2.mp4...), unless a size of its own is set or One file at the largest size is ticked: then the range is played once first without encoding, to find the largest picture, and written as one file at that size, a smaller picture in the middle with black borders (Pad) or stretched to fill it; the window says "Step 1 of 2" and "Step 2 of 2", and the box is greyed while a size is set (user-decided, 2026-12-13, issue 815; docs/encode-video.md). The ffmpeg is the one the bundle ships in its bin folder (the build's in build/dll). Scripts have client.encodevideo and client.encodingvideo, as Chimera's. A project's run of frames 5 to 14 was encoded and counted by that ffmpeg: 10 frames, both ends included, the machine back on its frame. Chimera's File > AVI/WAV, which the window had copied from the BizHawk lineage, is gone, as it is from Chimera. Capture OSD and Capture Lua as Chimera's (OSD takes Lua with it, and Lua off takes the OSD): each frame is handed to the window. Capture Lua paints over it, at the machine's own size, what scripts draw with the gui library. Capture OSD writes the frame as the picture area shows it, at that area's size (its shape, bars, crop and filter; the window's 2x or 3x is the video's), with what scripts draw on both surfaces and the counters, messages and watches laid out as the window lays them out, as Chimera's wrote it (owner, 2026-10-30); its pixels are square. The "now" beside Current size is the size written: the picture area's with Capture OSD, else the machine's own pixels. Scripts have their turns around every frame encoded, as each is a frame played, and the counters follow the machine. Checked with the real window: a script's box and text, the frame counter (13 on the encode's fourth frame from 10) and the messages were in the video. | Encode Video |
| Lua libraries | Chimera's Lua libraries as a layer of Lua over the view models (lua_libraries.cpp); Settings > Register To Text Editors (completions for Sublime Text 2, an editor last updated in 2013) is gone (owner 2026-11-06, issue 530); Help > Lua Functions List as Chimera's (Return, Library, Name, Parameters, Description in Chimera's own words and types, kept in lua_docs.inc; those the window lacks marked [Not available], deprecated ones [Deprecated]; sorted by a column's name, filtered by name or description, Copy puts the call and its example on the clipboard), with Chimera's names, arguments and table numbering (from 0 where Chimera's are): console, bit (byteswap_64 too), bizstring (Chimera's string methods: positions, lengths and widths counted in UTF-16 units, encode and decode by the encodings' usual names, such as shift_jis, through Windows' converters or iconv), emu (no getsystemid: removed with the system ids, issue 655; frameadvance and yield, framecount, lagcount, islagged, setlagcount and setislagged, the system and core, registers read and set, cycles, the frame rate limit), memory and mainmemory (domains, bytes, ranges as tables, every size, sign and byte order, floats, 8-byte values and doubles (read_u64_le, readdouble and the rest, issue 474; an unsigned one past 2^63 reads below zero, as a Lua integer has a sign), hash_region's SHA-256 as Chimera gives it; the default domain the system bus when there is one), joypad (get, set for the next frame, setaxis for an analog value on the next frame, setanalog for one held until let go, setfrommnemonicstr for a movie line's buttons and values), movie (loaded, file, length, mode, rerecords read, set and whether they are counted, input of a frame by full or controller names and as its movie line, the header, save, play from start, stop), client (pause and play, speed (client.speedmode: the script's own, in effect until the script that set it stops and then the person's own speed again, never kept in the settings, issue 775), reboot, open and close, sound, messages, autohold, turbo, seeking and rewinding, the picture's size, the window's scale and place, screenshots to a file or the clipboard with Capture OSD, the tools the machine can use and their windows opened, encoding paused, sleep and exactsleep, the functions list, the picture area's size, where a point of the machine's picture is shown and the bars beside it, the game's and the client's extra padding (gone once no script runs, issue 562), and show_future: after each frame, frames played ahead with the movie's input until the script's function says enough, their picture shown and the machine put back), gameinfo (a game's database status: Chimera has no database, so "NotInDatabase"), event (onframestart before each frame and onframeend after it, on the machine's thread; onexit; onconsoleclose; unregisterbyid and unregisterbyname on the script's own; the events part way through a frame - oninputpoll at each read of the controls, and on_bus_exec, on_bus_exec_any, on_bus_read and on_bus_write (and their old onmemory* names) at the memory a core watches, its scopes listed by availableScopes (issue 496) - called on a core that offers them and refused by any other with Chimera's words, so that a script can guard them with pcall; each given the address, the value and the access's flags, and a read's or a write's value changed by a whole number a function gives back, the last one given used, where the core lets it (can_replace_value; issue 534); none of them may save or load a state or close the core; onloadstate, after a branch is loaded and its userdata put back, given the branch's name), memorysavestate (the core's own state kept in memory by an id, and loaded back on its frame), userdata (values kept for the session, shared by every script, as Chimera's, in memory; Chimera's --userdata k1:v1;k2:v2 fills it at the start, read as Chimera reads them; each branch made keeps it, in the project, and loading the branch puts it back, issue 534), SQL (a SQLite database made, opened, written and read, every value keyed "column row" and every answer in Chimera's words; the SQLite Chimera builds), comm (data shared with other programs on this machine through named memory-mapped files - a Windows file mapping's name, on Linux /dev/shm/<name> - written, read, copied to and from memory, and the picture as a PNG to the file --mmf or mmfSetFilename names; no network, as Chimera's), forms (a script's own windows, "Lua Dialog" when unnamed, over the main window and in the platform's own colours whatever the theme, as Chimera leaves its Lua forms unthemed: forms with buttons, labels, text boxes, check boxes, dropdowns sorted as Chimera's, and picture boxes drawn on as gui draws, shown on refresh; clicks and a form closed by the person call the script's functions; text, place, size and the common properties read and set; openfile shows the window's file dialog and waits for it, as Chimera's: in the folder asked, else the named file's, else the Lua folder, with Chimera's filter text ("Images (*.bmp;*.png)|*.bmp;*.png") read as the dialog's filters, and "" back when cancelled; each form's window holds only that form's controls, closing a form takes away only its own window, and forms.destroyall closes every form at once, so that a script with many forms open closes them in a moment (with 80 forms it ran for minutes, its memory growing by gigabytes, until 2026-12-13)), tastudio (engaged when a project is open; the edit queue - buttons, analog values, frames put in, taken out and cleared - applied together, each edit its own undo step where Chimera makes them one; the lag log read and set; whether a frame has a state; clearing the greenzone (memory given back, frame 0's, the markers' and the current frame's states kept, the machine left where it is, issue 564); going to a frame or a marker by its text; the frames picked; markers set, read, found and removed, the run's own among them; branches listed with an id, frame and text, renamed, the next one's text given, loaded, and a frame of one's input read; recording mode read, set and toggled, as Chimera's, a script's own edits leaving it on; functions called when the greenzone is invalidated (every edit and frame recorded, with its first frame) and when a branch is loaded, made or updated, or removed (with its place); a script's own columns (addcolumn: one column a name, however many times or scripts add it, gone when the last script that added it stops, issue 475) and the colour and text it gives any cell (onqueryitembg, onqueryitemtext; the first answer winning), asked while the roll is drawn, every cell shown asked at once - the window's thread waits on the machine's then, once a drawing, between two frames (a wait for each cell slowed the roll and the machine, issue 476); a kind of question no script answers is not asked - and gone when the script stops; and an icon from an image file for any cell (onqueryitemicon), each file read once until clearIconCache), game (a game core's properties by name, in the core's order: read and set by the engine's rules, an array by its own name as a table, bytes as a table of byte values, and described; a name the core lacks said in the console, as Chimera's), input (the keys held whatever they are bound to, the gamepads' buttons, the pointer over the picture in the machine's pixels with its buttons and wheel; the gamepads' sticks are not followed), gui (in the pixels of the surface Chimera's scripts draw on: the machine's picture with its crop taken off and the game padding put around it, so (0, 0) is the corner of what is shown, as Chimera's; rectangles, boxes, ellipses, lines, axes, pixels, polygons, Bezier curves, pie slices, text - its font, style and alignment as Chimera's, its background an outline around the letters - and in the window's from a corner, images and parts of them read from files - a relative path from the script's folder, as Chimera runs a script in its folder -, the default colours, messages; drawn over the picture by the window, scaled with it, and gone when the next frame begins, as Chimera's; createcanvas, a window of the script's own drawn on with Chimera's LuaCanvas functions and saved as a picture); each script runs as a coroutine of its own: where it waits for a frame (emu.frameadvance) it goes on after the next, and where it yields (emu.yield) it goes on at the window's next turn, a frame run or not (about sixty times a second while paused or with nothing open), as Chimera's loop resumes it; a machine opened or closed starts the running scripts again from their beginning, as Chimera's Lua Console restarts on a core change; what a script registers is its own (the event functions, tastudio's, its forms), called as that script and gone when it stops, and a script whose code has ended runs on while it has any, as Chimera's; a script's code runs in its own folder, so its dofile, require and io.open find files beside it; console.log and print put tabs between values and write a table a key a line, as Chimera's; Chimera's Toggle Last Lua Script. gui's client surface too (named last in each drawing function, or by gui.use_surface; the picture area's own pixels), and an image drawn with cache false read again once its file has changed (so it shows what the file holds now, as Chimera's reading it at every call does); what is drawn on the client surface is in an encoded video only with Capture OSD. A text drawn (gui.drawText, gui.pixelText, gui.text, a form's drawString) breaks at each new line, a line a row from the text's left, the text as a whole put at the point, as Chimera's. getavailabletools lists the tools the machine open can use, open or not, as Chimera's; gettool opens one by that name and gives the window's own object for it (chimera.ramWatch, chimera.pianoRoll for TAStudio); getconfig gives Chimera's setting names read from the window's settings when read, the choices by their names in Chimera's lists, colours as Chimera's numbers, the places over the picture as {X, Y, Anchor}, and Movies' greenzone settings, none of them changed through it (a name the window has no setting for is nil). Not here: client.createinstance; sizes are in the window's own units, which are the screen's pixels unless the system scales the window. | Lua Console |
| cacheManager | Chimera's Cache Manager for the project caches and the unsaved work kept against a crash: each named as its project says (about.json, which the session writes beside the cache when a project is saved or opened), its size, the projects no longer where they were last seen picked out, what is in use kept, the ticked ones removed after a question naming them; Chimera's limit (100 GB, and 20 GB of the disk left free, never below 1 GB for the disk's sake) held by the auto-clean at the start and when a project closes, the oldest unlocked first, never the newest or the project just closed; Lock / Unlock (project caches start unlocked, unsaved work locked; cache-locks.json in the cache folder), Clean Now, and the line saying why the cache is over its limit Laid out as Chimera does: what is cached, the orphans and whether it is over its limit at the top, Select all (how many ticked and how much) and the limit over the list, a row an entry with a box to tick (an entry in use is greyed and cannot be) and Chimera's padlock (red and open: the auto-clean may take it; green and shut: it may not), What, Name, System, Core, Game, Project id, Project file, Cache location, Size, Last modified (a heading click sorts; size and date start largest and newest), what the row picked means in full, the line of what was done, and Remove Ticked and Clean Now (each asked first with what it costs and frees), Lock / Unlock, Select all orphans, Greenzone budgets..., Open Folder and Close; sizes written as Chimera writes them. Open Folder has a place of its own, as Chimera's now does. With nothing picked by hand, the row picked is the project open now, else the project used most recently, as Chimera picks it (issue 369; it picked the first row, the largest, and Greenzone budgets... then named a project nobody was working on). Greenzone budgets... opens Chimera's window for every project's budgets and, when the row picked is a project's cache, that project's own (kept beside its cache), OK keeping them. The header is as tall as its text; the list is as wide as its columns, and scrolls sideways only when the window is narrower than they are; the window is that wide at first; and the list stays where it was scrolled to when entries are removed, locked or unlocked, or cleaned (issue 743) | Cache Manager |
| contextMenu (main window) | Chimera's right-click menu on the picture: Restart Movie, Stop Movie, Backup Movie, Stop Movie without Saving, Save Movie, Save Movie As... while a project is open; Config while full screen; Screenshot and Close Project while a game runs; always Show Menu or Hide Menu, so the menu is never empty and a menu bar turned off in Display has a way back (issue 526). Off with Customize's Enable Context Menu; not opened when the right button holds one of the machine's buttons, unless Shift is held (a button of a device the machine does not have does not count: a core declares the buttons of every device its ports can hold, a mouse's right button among them, and says which the machine has; issue 616); the keyboard's menu key opens it too. A double click on the picture goes full screen and back, as Chimera's (Display's Allow Double-Click Fullscreen, not when the left button holds a button, unless Shift). Chimera's own Restart, Stop and Save items do nothing (no handler is attached to them); here they do what their hotkeys do. The pointer's buttons over the picture now hold what they are bound to | main window |
| hotkeys | the window's actions on keys, with Chimera's names, keys and order: frame advance (held half a second it runs on), rewind (held it goes on back), pause, fast forward, toggle throttle, screenshot (a PNG named and numbered as Chimera names one), full screen, open, close, load last, reboot, volume up and down, faster, slower and its own speed (Chimera's steps, 1% to 6400%), sound on or off, exit, the tool windows, RAM Search's six, branches (add, slots F1-F10 and Shift+F1-F10), seek to a frame, follow, auto-restore, greenzone, undo and redo, markers (to the previous or next, set, delete, select between), select all, and the frame edits (clear, delete, insert, insert a number, clone, clone a number of times, paste insert), show the current frame, select it, seek to the frame picked, back to where the edits began (Chimera's green arrow), pick the copied frames again, the screen or the window to the clipboard, hide the menu, stay on top, TAStudio shown again; changed in Configure Hotkeys and remembered. That window is laid out as Chimera's: Find (a name in any case, the names that start with what is typed suggested), a tab a group in Chimera's order with the actions in Chimera's order, a name and its box down columns (the names in a column as wide as the widest action's name in the language and font in use, the same in every tab, then a small gap, so no name is cut and the boxes stand in line; the window opens wide enough for three whole columns, or as wide as the screen it is on has room for, and a tab with more columns scrolls sideways; it is never narrower than its Find row and its row of buttons need, with some 240 pixels for the tips, which wrap onto more lines when there is no room for them on one, its buttons as wide as their words, issue 825; the box as Controller Config's, taking combinations such as Ctrl+S: a key is bound when it is let go, so Ctrl alone can be; every key pressed while a box has the keyboard is the box's, a window's or a menu's shortcut on it notwithstanding, so Escape empties it, issue 431), Chimera's note at the end of the TAStudio tab, the tips, Auto Tab, Misc... (Restore Defaults, Restore Current Tab Defaults, Clear All, Clear Current Tab), Save and Cancel; it works on a copy, kept by Save; a key that is a hotkey and a button does both, as in Chimera. A gamepad input bound to a hotkey runs it as a key does (issue 466; it did nothing before): the pads are read sixty times a second while a hotkey has one, the machine running or paused, Key Priority deciding between the hotkey and a button as for a key, and a pad behind other windows heard only with background input on; a pad input is bound alone, never with a keyboard modifier. A key a hotkey or a control takes is theirs and not the menus' (issue 405): Alt+V bound to a hotkey runs it and does not open the View menu (unbound, it opens it), and Alt let go after another key, or Alt that is itself bound, does not take the keyboard to the menus, as Windows and the old window had it - held too, through its repeats (issue 573: each repeat set Qt's menu bar on Windows waiting again, and a bound Alt held as a game button gave it the keyboard, so plain letters opened menus); Alt that is not bound, pressed and let go alone, takes the keyboard to the menus as Windows has it (user-decided, 2026-11-12); the letters that open menus are underlined only from Alt pressed until the menus are left, as the old window showed them. A menu's action is run by its hotkey, and the menu shows the keys bound to it (a relay hands the window what is the window's: a menu, a dialog, a window). the counters over the picture (speed, frame counter, lag counter, input display: where and as Chimera draws them, each on or off and remembered; the speed is kept while paused, as measured last, issue 448; the frame counter says "(Finished)" past the movie's last input, but not while TAStudio is recording, where every frame is the movie's new end, issue 433). View > Display Real Time (owner, 2026-10-31): the time from the movie's start to the current frame, "RTA 01:02.345" ("RTA 1:02:03.456" from an hour on) under the game's own timer, each frame as long as the rate the core gave after it ran (a fixed rate for most machines; DOSBox's follows its video mode), and a frame not run since the machine opened as long as the last one run; remembered. Turbo (held: as fast as it goes, nothing drawn or heard, the speed marked >>>>), the window a size larger or smaller (1x to 10x), Frame Inch (paused a frame, running a pause), messages on or off, Skip Lag Frames (a frame advance that lands after a lag frame runs on to one that is not, 600 at most; remembered), Display Nothing (frames run undrawn, the picture and counters black, the speed in the title; remembered), background input (a gamepad heard while the window is behind others; remembered; the keyboard is only ever the window's in front). Chimera's Key Priority for a key that is a hotkey and a button (both act, the button wins or the hotkey wins, each giving way only for a key the other side has, as Chimera's input manager decides), from the Emulation menu, the status bar (a click is the next one) or its hotkey; remembered. Toggle read-only turns TAStudio's recording mode on or off (with no project, Chimera's "No movie active"). Toggle All Freezes switches every freeze on or off, said as Chimera says it. Chimera's Movie group as TAStudio answers it: Play Movie (open a project), Record Movie (New Project), Stop Movie (the project let go and its game opened alone, a new empty movie), Play from beginning (the project read again from its file), Save Movie (the project saved). Toggle Turbo Seek (Shift+S) and Cancel Seek, as TAStudio's box and row menu. A key held on a button or check box of any window clicks it once, when it is let go, as a Windows button does: its repeats are kept from it (issue 494). TAStudio's buttons and boxes leave the keyboard with the roll and the hotkeys when clicked; Tab still reaches them | Configure Hotkeys |
| themes | Chimera's colour themes: its built-in Light (the desktop's own colours) and Dark, and every theme file in the themes folder (the built-in two first, then the files by their themes' names); one chosen (Dark at first, as Chimera's default) and remembered; the window's palette and the piano roll's TAStudio colours follow it immediately on change (custom-painted items repaint and cached popup/tooltip windows update their background clear color, issue 851). The Theme window is laid out as Chimera does: the list (Theme, Look; a theme's description as its tooltip), a drawing of Chimera in the theme picked - menus, tool strip, a form with its fields, coloured words and marks, a level meter, an analog range box, a hex editor, a list, a piano roll with every kind of row, the status bar - where pointing at a part names its colour and value, the theme's name ("in use"), its lines and who made it, how many themes there are and what would not load ("why?" lists them), Open Themes Folder, Write a Copy to Edit (a file of its own, the desktop's colours painted, never over a file that is there), Reload Themes, OK and Cancel. Picking only shows a theme; OK or a double click puts it on | Theme |
| menus | Chimera's menu icons beside each entry (by name under menu/ in ui.qrc, those drawn for Chimera kept as PNGs in source/ui/qt/menu-icons, with RAM Watch's icon read from its .ico and Config > Language's globe drawn by tools/draw-language-icon.py), and none on what can be ticked, on labels, or on Exit, by Chimera's rule; TAStudio's branch and marker menus with theirs; a row without an icon keeps its text in line with those that have one (MenuEntry.qml); a row that is one choice among a few (a speed, Key Priority, a language, Turbo/Unthrottled Draws, RAM Search's, RAM Watch's and the Hex Editor's sizes, modes and previous values) stays ticked when it is clicked while ticked (ChoiceAction.qml, ChoiceEntry.qml; issue 767: a click unticked it and nothing was ticked), while a throttle's row turns it off, one throttle or none, as Chimera's (window test `menu choices`); every menu's dividers in the theme's MenuSeparator colour (MenuDivider.qml; Fusion's own are near black and cannot be seen on a dark menu), and the three Chimera has that were missing (before Speed/Skip, and around Tools' managers; the one over Export Core Log is gone, as that entry is now in Help, owner 2026-10-27) | the menus |
| scroll bars | seen all the time there is more to scroll to, with their groove drawn, as a desktop's (owner, 2026-10-27; Fusion's own show only while used and fade away); a list whose rows pass under its bars (one that scrolls sideways, issue 796) says what colour its rows lie on, underBars, and its bars draw that colour under their groove, so the rows are not seen through a bar (issue 826): the window's style (style/ScrollBar.qml), so every list, table and text in every window has them; a scroll view keeps its content clear of its bars (style/ScrollView.qml), and text that wraps never scrolls sideways; a list's rows end where its bar begins while the bar is shown, so a row picked or coloured is not drawn under it (issue 724; checked for every list by source/ui/qt/tests/list-rows.py); a list whose columns can be wider than it (RAM Watch, RAM Search, the Firmware window, New Project's firmware table, Pre-Compiled Modules, Project Files, Lua Functions List, TAStudio's Branches and Markers) has a scroll bar along its bottom while they are, its headings moving sideways with its rows, its last row scrolling above that bar and its last column out from under the bar down the side (issue 796, issue 861) | every window |
| number boxes | a value as a plain number, "-1000", never with the locale's thousands separator ("-1,000"), which was in the way of every edit: a digit in front of it could not be deleted, as what was left was no number. While typing, a minus and digits are taken; a box left empty keeps its value. The window's style (style/SpinBox.qml), so every number box in every window is so; a box that shows its number its own way (Display's snow brightness and bias, in tenths and quarters) keeps it | every window |
| project settings | Chimera's File > Project Settings (issue 370, owner 2026-10-25): the open project's settings changed after it was made. The settings the New Project window shows for the project's files, the renderer among them, the game's own after them, and when the machine's clock starts (UTC); not the machine, which goes with the project's files. Restart with these is offered only when what the machine is made from changed (each setting at its value or default, so the default typed back is no change; the clock counts), asks once more, and then the project takes the settings and the clock (unsaved, so a save writes them) and the machine starts again at frame 0, the inputs kept, as Reboot Core in a project; a greenzone kept with the old settings is not used. When the machine does not start with them, the old ones are put back and it starts with those, and the window says so. Not here (as in Chimera): a setting changed at a frame inside the movie | File > Project Settings |
| cores | the installed core packages and the files each takes, the cores and firmware folders; a project's core is found here, and its firmware by the engine's rules. The Core Manager is laid out as Chimera's: the folder and how a core arrives, Select all (how many ticked) and Show (All, Emulators, Games; remembered), a row a core with a box to tick (Core, Type, Systems, Version - the newest and how many more -, Size), the versions of the core picked newest first with Remove version and what the version says (where it is, when it was built, its terms from the package's licenses.json, or that it states none; scrolled when longer than the room, issue 461), the line under the list, and Open cores folder, Change folder..., Refresh List, Remove (every version of the cores ticked, asked first with what it costs), Show Systems... (Chimera's Supported Systems: a filter, each system by name with its id and the cores that run it) and Close. Only files in the cores folder itself are deleted. Not here: the note about a folder earlier Chimera versions downloaded cores to (the window never downloaded any) | Core Manager |

The tests drive the view models with no window: 1,029 checks on the
synthetic core (and on four packages made from it at build time: one under
another name, one of two machines with declared slots and a firmware, and
two whose firmware declares the hash of its file, one of them a game core). They include a project whose movie ends with the machine's
memory byte for byte as the witness recorded it. One more test loads the
whole window off-screen and runs it for a second, and fails on any QML
warning (a binding to a name no view model has reads as nothing and only
warns: Unfreeze All was never shown in RAM Search, RAM Watch and the Hex
Editor for that reason until 2026-10-24). Every new check was
broken on purpose once and seen to fail.

## What was measured

- A project saved with the greenzone every 5 frames opens with that choice
  and its columns; saved again with another choice, every other field it
  had is kept.
- A real DOSBox-X project made with the New Project window from a script
  (a configuration file whose autoexec prints a line and the DOS version)
  boots and runs it, at the machine's own 70 frames a second (Linux,
  off-screen).

Linux, headless, Qt's software drawing:

- **Full speed while the piano roll scrolls.** Snes9x, Genesis Plus GX
  and the synthetic core ran at their own rate (60 frames a second) while
  the piano roll scrolled through 1,000,000 frames. Each redraw took
  0.24 to 0.52 ms.
- **Running without the picture:** about 3,850 frames a second (Genesis
  Plus GX) and 3,950 (Snes9x).
- **The picture on its way to the window** (1920x1080, the view models'
  test `view models, picture handover`): the machine makes each picture
  with no lock held and hands it over under the lock, and the window takes
  it the same way, so neither waits out the other's pass over 8 MB (issue
  771). With pictures being handed over, the window's wait for one went
  from 1.4 to 2.1 ms (at most 4.3) to 0.5 to 0.8 ms (at most 1.0). The
  window then draws from the picture's own pixels (its image is made over
  them, and holds them until the texture made from it is gone), so it
  copies nothing: taking a picture went from 0.24 to 0.31 ms to under
  0.01 ms (issue 776).
- **Seeking:**
  - jumping back 1,500 frames, to a stored state: 9 to 10 ms;
  - an edit 2,900 frames back, replayed to where the machine was: 0.7 s.

Windows (the GTX 1060, through WSL, screen locked):

- **Tests and speed:**
  - the view-model tests pass natively;
  - Qt chose Direct3D 11 on the GTX 1060;
  - the machine held 59.9 frames a second while the piano roll scrolled.
- **Download size:** 69 MB with debug information stripped, of which Qt
  is 57 MB.
- **The window on screen (issue 404, 2026-10-29):** FreeJ2ME playing a
  new project's empty movie past its end, as a person recording does, with
  TAStudio open. Before: the main window drew 286 of 1,037 frames (a
  window frame every 58 ms). After: 1,339 of 1,344, both windows a frame
  every 16.6 ms (median), the roll drawn in 1.0 ms (7.7 ms before). What
  is left are a few pauses of QML's script memory clean-up, 15 to 37 ms,
  about one every two seconds. Windows lets no Direct3D window present
  frames while the screen is locked, so these runs need it unlocked.

## What went wrong, and what was done

- **Qt's threading variant on Windows.** Qt built for Windows with the
  compiler's "win32" threading variant (the one the rest of Chimera's
  Windows build uses) crashed in `libstdc++-6.dll` as a Qt thread ended at
  exit. Built with the "posix" variant, as Qt supports, the crash is gone.
  The Qt window's Windows build uses its own cross file
  (`extern/meson/mingw-w64-qt.ini`).
- **OPEN: the exit hang.** On Windows, a program that has shown a Qt
  Quick window does not finish exiting; it stays listed, holding memory,
  and cannot be stopped. A minimal Qt Quick program built the same way
  does too, while one with no window exits cleanly. To be retried with
  the screen unlocked, and then against Qt's own prebuilt Windows
  libraries.
- **zstd in resources.** The Linux Qt's resource compiler packs with
  zstd, which the Windows Qt (built without it) cannot unpack:
  `--no-zstd`.
- **Network code.** The Linux Qt downloaded from Qt has its network
  module inside QML; the Windows one built here leaves it out, since
  Chimera has no network code. A shipped Linux build would need the same.
- **Caches in Chimera's folder.** Qt keeps caches under the application's
  name. Named "Chimera", the window once wrote two cache files into the
  real Chimera's data folder, and was given a name of its own. As the
  window that replaces Chimera's it is named "Chimera" again (owner,
  2026-10-26), its settings and caches under that name, and its single
  instance found by Chimera's own mutex and pipe names, so the two never
  run as two single instances at once. What it kept under its old name is
  left where it is, not moved.
- **Frame numbers.** The engine counts frames only for a movie it plays
  itself, and a seek away and back within one report changes no frame
  number. The view models count their own frames, and scripts have their
  turn after every frame and after every seek, on the machine's thread.
- **Lua and C++ destructors.** Lua reports errors by jumping out of the C
  function, past C++ destructors, so the bridge raises its errors only
  after its C++ objects have ended.
- **RAM Watch's floats and previous values.** A float is written as the
  shortest text that reads back as the same float (checked over 200,000
  values), so two different floats never look alike. And with "before the
  last change" chosen, the previous value is the one before the change.
- **Column names are not Qt's.** A table column called "display" took
  every cell's text, because Qt calls a cell's text "display". The adapter
  no longer lets a column name shadow one of Qt's.
- **The piano roll was put in the main window.** At first the roll sat beside the picture in the main window, with
  TAStudio's menus in the main menu bar. In Chimera, TAStudio is a window
  of its own; the owner pointed this out on 2026-10-23. The roll, its
  menus, the side boxes and TAStudio's own windows (Header Info, Edit
  Comments, Edit Subtitles, Undo History, TAStudio Settings) are now in a TAStudio window, and the
  separate Branches window is gone: the branches are TAStudio's Branches
  box, as in Chimera.
- **Copies of a project shared a cache folder** (fixed 2026-10-29). The
  cache folder is by id, and a copy kept its original's id, so opening one
  could load the other's state history. A project saved under another name
  now gets an id of its own; a file copied by hand, a moved one or a backup
  still keeps the id, and opened from another path than the one its cache
  recorded, it drops the cache's history and branch states (the 2026-10-15
  rule, now in the window too).

- **A project's columns before its buttons** (2026-10-26). A project
  with no piano roll columns saved (every one New Project makes) was
  given its default columns before the window had the machine's buttons:
  nothing was hidden, and its first save wrote a roll of the cursor and
  frame columns alone, so the Auto-hold columns and the keyboard keys
  hidden at first were lost when it next opened. Games opened alone came
  first through another path and hid it; the columns now wait for the
  machine's buttons.

## What the window does not do

Taken from Chimera's menus, dialogs and tools on 2026-10-23, and ticked off
as each lands here. Parts that wait on a question to the owner say so.

- TAStudio: nothing. Cancel Seek stops any seek part way: one that plays
  (Turbo seek off) between frames, a turbo seek between the pieces it goes
  in (about a tenth of a second each). (Chimera's Selection Undo and Redo
  are always greyed out and do nothing, so there is nothing of theirs to
  bring.)
- Tools: nothing. (Chimera offers no disassembly or breakpoints of its
  own: the Debugger became CPU Registers, issue 428. Since issue 610 a core
  may draw its own debugger in a window of its own and hold its frame part
  way through for its breakpoints and steps; see docs/porting-a-core.md.)
- Customize and Display: nothing (2026-10-25: keys named by place and
  the two key options, single instance mode, the GameCube adapter,
  prescaling, OSD scaling, the snowy null core as falling snow, the fullscreen hacks).
- Lua: client.createinstance, which built objects of the program by their
  class names, is not here (owner, 2026-10-26); gettool and getconfig give
  the window's own objects (see "What was decided").
- Projects: nothing. Chimera's Cache Manager also lists unpacked cores;
  the Qt window opens a core's package without unpacking it, so it has
  none to list. Compiled code is in Pre-Compiled Modules in both.
- Nothing for jump lists: on Windows each project or game opened goes on
  the taskbar's Recent list (not seen working
  on the test PC, whose Windows has recently opened items switched off).

## Found in the engine on the way

- **A picture's shape when a core declares none** (2026-10-24). The engine
  answered the largest picture's size as the virtual size, so a Flash game
  (Ruffle declares none: its pixels are square) was shown too wide. Chimera's
  window uses the picture as it is now; ce_session_virtual_width and
  ce_session_virtual_height now say that too. Only the Qt window reads them.
- A state put back from the greenzone onto a machine far ahead of it can
  keep pages the state does not have (seen 2026-10-23, synthetic core:
  frame 0 put back from frame 30, then saved after a frame, carried two
  pages more than the history's own frame 1). Put back from a machine on
  the history's own line, it does not. Nothing desynced in that test, but
  a state put back should arguably be the whole machine; Chimera's own
  state history check reported it as bad data. The window's check
  puts frame 0 back twice before it walks, and says so. Since 2026-12-13
  the check calls a difference bad data only when a memory domain differs,
  and notes one outside them (docs/state-manager.md, "TAStudio's State
  History Integrity Check").
- Chimera's run_lua (the MCP server, issue 355) puts the agent's code in a
  Lua long string, `[[` code `]]`, choosing more `=` only when the code
  holds `]]`; code that ends in `]` (`return t[1]`) closes the string one
  bracket early and fails to compile. The Qt window puts a line break
  before the closing brackets (seen 2026-10-25; Chimera's is not changed).
- Chimera's TAStudio, and the engine's line reader, read a pasted line by
  place: a line copied with "include frame numbers when copying input"
  ("00002 |..U.....|") pasted its digits as buttons held (seen
  2026-10-23). Both now drop a frame number before the '|' (chimera
  630186d, owner 2026-10-24), and the window still refuses any other
  line that does not start with '|'.


## Yours to decide

Nothing open: the last three questions were answered on 2026-10-24 (see
"What was decided").
