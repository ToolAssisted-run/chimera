#pragma once
/* The machine running: open a core package with a game, play, pause, go one
 * frame at a time, hold buttons. The machine runs on a thread of its own, so
 * a slow frame never holds up the window; what it learns is posted to the
 * view's thread and shows up here as properties. */

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <tuple>
#include <optional>
#include <map>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "chimera/vm/bindings.hpp"
#include "chimera/vm/buttons.hpp"
#include "chimera/vm/tr.hpp"
#include "chimera/vm/gamepads.hpp"
#include "chimera/vm/sound.hpp"
#include "chimera/vm/input_log.hpp"
#include "chimera/vm/json.hpp"
#include "chimera/vm/core_window_vm.hpp"
#include "chimera/vm/view_model.hpp"

struct ce_session;
struct ce_movie_log;
struct ce_project;
struct ce_average_fps;

namespace chimera::vm {

namespace branch_state {
struct Note;
}


/* The renderer a project runs with: its own "renderer" setting, or else the
 * package's default for the project's machine - the machine's own
 * (settingOverrides) before the setting's - and none when the setting does not
 * apply to that machine (its "when"). config is the package's waterbox.config,
 * settings the project's. */
std::string projectRenderer(const json::Json &config, const json::Json &settings);

/* Text a core printed, made fit to show (issue 745): a terminal's colour and
 * other escape codes (ESC [ ... m) and every other control character taken
 * out, except new lines and tabs. The core log keeps what the core printed. */
std::string printableCoreText(const std::string &text);

/* Why the core stopped, as The core stopped window shows it (issue 745):
 * printable, the first letter a capital, and the core's last lines, which
 * miniBox joins after "It said:" with " | ", each on a line of its own with
 * an empty line between them. */
std::string stoppedReasonText(const std::string &death);

/* A named frame of the movie: a place to come back to. keepState asks the
 * greenzone to keep that frame's state whatever it thins. */
struct Marker
{
	int64_t frame = 0;
	std::string text;
	bool keepState = true;
	bool operator==(const Marker &) const = default;
};

class SessionViewModel : public ViewModel
{
public:
	SessionViewModel(Dispatcher &dispatcher, InputLog &inputs);
	~SessionViewModel() override;

	Property<bool> isOpen{false};
	/* how many times a machine has been opened: a view that keeps anything
	 * of the last one knows to start again */
	Property<int64_t> opens{0};
	/* the machine opened last is the same project started again (Restart, a
	 * change that restarts it, a script's reboot), not a project opened or
	 * made: set before opens counts it */
	Property<bool> restarted{false};
	/* how many opens failed; the status says why (a run nobody watches ends on one) */
	Property<int64_t> openFailures{0};
	Property<int64_t> saveFailures{0};
	/* while a core starts a project's machine, what the window says about it
	 * ("Opening <project>..."); "" otherwise. A core may load its game for a
	 * minute or more before the first frame (issue 566) */
	Property<std::string> starting{""};
	/* how many times the movie could not be played (an entry that does not read); the status says why */
	Property<int64_t> unplayableMovies{0};
	Property<bool> running{false};
	/* the frame the machine is about to run (frames 0..frame-1 have run) */
	Property<int64_t> frame{0};
	Property<double> fps{0.0};
	Property<std::string> status{tr("session.nothing_open")};
	Property<std::string> coreName;
	Property<std::string> systemName;
	/* the machine's id, as the core names it (Chimera's "Loaded core: name (id)") */
	Property<std::string> systemId;
	/* the open core's id: its name in lower case with dashes for spaces (genesis-plus-gx); never its version or its
	 * package's file name; "" with none open. What is kept per core, and where its own files go by default
	 * (Paths' Output) */
	Property<std::string> coreId;
	Property<int64_t> buttonCount{0};
	/* the gamepads in use, or why there are none */
	Property<std::string> gamepads{tr("session.no_gamepads_yet")};
	/* what the open gamepads print on their face buttons (Gamepads::faces),
	 * for showing a binding by the pad in use (Gamepads::shown) */
	Property<std::string> padFaces;
	/* the gamepads open, as JSON (Gamepads::models), for choosing a layout */
	Property<std::string> padModels{"[]"};
	/* the button layout chosen for each pad model, as JSON ({"2dc8:5112":
	 * "nintendo"}): the labels shown for a pad SDL labels wrongly. A setting */
	Property<std::string> padLayouts{"{}"};
	/* the pad models that report their face buttons by their printed
	 * letters, as JSON (["2dc8:5112"]): A and B, and X and Y, taken the other
	 * way round, so a binding gets the button at its place. A setting */
	Property<std::string> padSwapped{"[]"};
	/* How fast the machine runs, as Chimera has it: a percent of its own
	 * rate (1 to 6400, in Chimera's steps), or as fast as it can
	 * (unthrottled); and its sound, on or off and its volume (0 to 100) */
	Property<int64_t> speedPercent{100};
	/* the person's own speed, the one the settings keep: speedPercent, but
	 * for a speed a Lua script set (client.speedmode), which is in effect
	 * until that script stops and is never kept (issue 775) */
	Property<int64_t> ownSpeedPercent{100};
	Property<bool> unthrottled{false};
	/* how often a frame is drawn while Turbo is held or the machine is
	 * unthrottled: 1 every frame, else one in N (2 to 10); one in three at
	 * first, as Chimera's (owner, 2026-10-24: the frame skip goes, and this
	 * is its one setting left) */
	Property<int64_t> fastDrawOneIn{3};
	/* what keeps the machine to its speed, as Chimera's Config > Speed/Skip:
	 * "clock" (its own rate, at the speed asked for), "audio" (the sound as
	 * it is heard), "vsync" (a frame each picture the window shows), or ""
	 * for nothing (as fast as it goes). Remembered */
	Property<std::string> throttle{"clock"};
	/* the window's pictures given to the screen at its refresh (Chimera's VSync Enabled; from the next start) */
	Property<bool> vsyncEnabled{true};
	/* a picture shown by the window (any thread): what the vsync throttle waits for */
	void vsyncTick();
	/* the vsync throttle is on (any thread): the window keeps drawing for it */
	bool wantsVsync() const { return throttleM_.load() == 2; }
	Property<bool> soundOn{true};
	Property<int64_t> volume{100};
	/* Chimera's fast forward runs at its alternate speed (400%), not as
	 * fast as it can; and its Speed/Skip: frames not drawn while running,
	 * 0 to 9 of every one drawn, only when behind when auto-minimized (as
	 * Chimera's, on by default); unthrottled draws one in four. Remembered */
	Property<int64_t> fastForwardPercent{400};
	/* Chimera's Sound window: the sound device ("" the system's), the buffer
	 * in milliseconds, the sound at the machine's own speed on or off, while
	 * fast forwarding on or off and its volume (a share of the volume), and
	 * frame advance muted; and the devices there are. Remembered */
	Property<std::string> soundDevice;
	Property<int64_t> soundBufferMs{100};
	Property<bool> soundNormalOn{true}, soundFastOn{true}, muteFrameAdvance{true};
	Property<int64_t> fastVolume{50};
	Property<std::string> soundDevices{"[]"};
	/* Chimera's greenzone budgets: what the history of states may keep in
	 * memory (MB, 64 at least), how close it stays behind the playhead (one
	 * frame in 1 to 32) and how many frames after a load show kept pictures
	 * (0 to 10); every project's, remembered. A project may ask for its own
	 * memory and closeness, kept in budgets.json beside its cache (a fact
	 * about this computer, not the project's file): projectBudgetMb and
	 * projectNearStride, 0 when it asks for nothing. What the machine open
	 * got: budgetMbApplied, nearStrideApplied. Each takes effect when a
	 * machine opens */
	Property<int64_t> greenzoneBudgetMb{4096}, greenzoneNearStride{4}, pictureSettleFrames{3};
	Property<int64_t> projectBudgetMb{0}, projectNearStride{0}, budgetMbApplied{0}, nearStrideApplied{0};
	/* Chimera's compile cache (docs/compile-cache.md): for a core that
	 * translates its machine's code (its package says "precompile"), what
	 * it compiled is kept between sessions in a folder for the game, named
	 * by the game's own SHA1 under compileCacheRoot; compileCacheDir is the
	 * open machine's, "" for none */
	Property<std::string> compileCacheRoot, compileCacheDir;
	static std::string compileDirFor(const std::string &root, bool compiles, const std::string &gameSha1);
	/* the volume a frame is heard at, by Chimera's rule: the volume when the
	 * sound is on; while fast forwarding a share of it, or none; none for a
	 * frame advanced by hand when that is muted */
	static int64_t frameVolume(bool soundOn, int64_t volume, bool fast, bool fastOn, int64_t fastVolume, bool advanced,
		bool muteAdvance);
	/* the volume the machine plays its next frame at, by that rule, from the
	 * settings it has been given: at its own speed, or fast forwarding (any
	 * thread; the Sound window's test asks it) */
	int64_t heardVolume(bool fast) const;
	/* the size the machine's picture is shown at, at 1x, as Chimera's: its
	 * own height at the shape the machine says it is now, else its declared
	 * virtual size (a 640x400 picture declared 640x480 is shown 640x480,
	 * issue 414) */
	static void shownSize(ce_session *s, double &width, double &height);
	/* Chimera's Skip Lag Frames: a frame advance that lands after a lag
	 * frame runs on until one that is not (remembered) */
	Property<bool> skipLagFrames{false};
	/* Chimera's Display Nothing: the frames are run without being drawn, and
	 * the speed goes to the window's title (remembered) */
	Property<bool> displayNothing{false};
	/* Chimera's background input: a gamepad is heard while the window is
	 * not the one in front (remembered); windowActive says whether it is */
	Property<bool> acceptBackgroundInput{false};
	Property<bool> windowActive{true};
	/* the machine's thread kept on the processor's performance cores,
	 * where it has them and efficiency cores too (issue 773, user-decided
	 * 2026-12-09): on at first, remembered. Scheduling only: what the
	 * machine computes is the same */
	Property<bool> performanceCores{true};
	/* what asks the system, for the thread that calls: the engine's
	 * ce_thread_performance_cores. A test puts its own in before a session
	 * is made, to see it called, and on the machine's thread */
	static int32_t (*performanceCoresCall)(int32_t on);
	/* What Chimera shows over the picture, each on or off (remembered): the
	 * speed ("60 fps", with >> fast forwarding and << rewinding), the frame
	 * counter (the frame, then the last frame with input, "(Finished)" past
	 * it), the lag counter (lag frames so far, and whether the frame just run
	 * was one), and the input of the frame just run, a mnemonic a button
	 * pressed, player by player and the console's last, as Chimera writes it */
	Property<bool> showFps{false}, showFrameCounter{false}, showLagCounter{false}, showInput{false};
	Property<std::string> fpsText{"0 fps"}, frameCounterText, inputText;
	Property<int64_t> lagCount{0};
	Property<bool> lagFrame{false};
	/* Chimera's View menu, the rest: the average speed since it was turned
	 * on or reset (counted by the engine: frames run freely over the time
	 * they took; "avg 59.9 fps", "" until something counted), shown on the
	 * speed's line; the rerecord count, 56 down; messages over the picture
	 * (the window shows each status a moment), and the status bar */
	Property<bool> showAverageFps{false}, showRerecords{false}, showMessages{true}, showStatusBar{true};
	/* Chimera's File > Screenshot > Capture OSD: a screenshot has what is drawn over the picture too */
	Property<bool> captureOsd{false};
	/* Chimera's Capture Mouse (remembered) and whether anything is bound to
	 * the pointer to capture it for: an analog control bound to WMouse X or
	 * Y (where it is) or RMouse X or Y (how far it moved), as Chimera's
	 * Controller.IsMouseBound */
	Property<bool> captureMouse{false};
	Property<bool> mouseBound{false};
	Property<std::string> averageFpsText;
	/* Chimera's Emulator menu ("Game" for a game core) and what it offers
	 * for the core open: a game core's own timer, shown at the top right 14
	 * down ("IGT 01:02.345"); the user's save data, written out */
	Property<bool> isGameCore{false}, hasGameTimer{false};
	/* the core shows its registers: Lua's emu.getregisters and the like (a
	 * core's CPU Registers window is its own, issue 610) */
	Property<bool> hasRegisters{false};
	/* the registers now, by the machine (the debugger's box): name, value, bits */
	struct Register
	{
		std::string name;
		int64_t value = 0;
		int32_t bits = 32;
	};
	std::vector<Register> readRegisters(int64_t &cycles, bool &hasCycles);
	/* the register the core names for a role (pc, sp, flags: issue 571), "" for none */
	std::string registerForRole(const std::string &role);
	/* a register set, by its place; false when the core does not take it */
	bool writeRegister(int32_t index, int64_t value);
	/* The core's own windows (issue 610, user-decided 2026-11-17): their
	 * design QML in its package, the core their view model. Those the open
	 * core has, as [{"id", "menu", "qml"}] (the menu in the language in use),
	 * "[]" with none or no machine. */
	Property<std::string> coreWindows{"[]"};
	/* the core holds the frame it is in, part way through (its windows'
	 * stepping): no frame runs and no state is saved or loaded until it goes on */
	Property<bool> held{false};
	/* one of them opened: its view model, which the core described; null with
	 * error said when the core gave nothing usable. Asked again after every
	 * frame, every change and every wait while held. The window's thread */
	std::shared_ptr<CoreWindowViewModel> openCoreWindow(const std::string &id, std::string &error);
	void closeCoreWindow(const std::string &id);
	/* the machine went, and with it every core window open */
	Signal<> coreWindowsClosed;
	Property<bool> showGameTime{false};
	Property<std::string> gameTimeText;
	/* View > Display Real Time (owner, 2026-10-31): the time from the
	 * movie's start to the current frame, each frame as long as the rate
	 * the core gave after it ran, as shown: "RTA 01:02.345" */
	Property<bool> showRealTime{false};
	Property<std::string> realTimeText;
	/* a time in milliseconds as Real Time shows it: "01:02.345", and
	 * "1:02:03.456" from an hour on */
	static std::string realTime(int64_t ms);
	/* Export Core Log (Help > Export Core Log...): what the cores write, kept in a
	 * file only when asked and never remembered (each run starts with it
	 * off; the engine keeps it, ce_core_log). The file while it is on, ""
	 * while it is off */
	Property<std::string> coreLogPath;
	/* the input of a frame as the input display writes it */
	std::string inputDisplay(int64_t frame) const;
	/* Chimera's autohold and autofire: while one is armed (its hotkey held),
	 * a button newly pressed - a key's or a pad's - toggles being held, or
	 * firing: on for autofireOn frames, off for autofireOff, lag frames not
	 * counted unless autofireSkipsLag is off. Both last until cleared, and go
	 * into the frames the machine runs as a press held does. */
	Property<std::string> autoheld, autofired;
	/* as Chimera shows them while arming: "Held: P1 A Auto-P1 B " */
	Property<std::string> stickyText{tr("session.held", {""})};
	Property<bool> stickyArmed{false};
	Property<int64_t> autofireOn{1}, autofireOff{1};
	Property<bool> autofireSkipsLag{true};
	void armAutohold(bool down);
	void armAutofire(bool down);
	/* A gamepad input caught for a binding (catchPad): waiting, and the
	 * name of the input pressed ("X1 A", "J1 POV0U"; "" while waiting) */
	Property<bool> catchingPad{false};
	Property<std::string> caughtPad;
	/* "Sound on", or why there is none */
	Property<std::string> sound{tr("session.no_sound_yet")};
	/* sample pairs sent to the speakers, and those dropped for running ahead */
	Property<int64_t> soundQueued{0};
	Property<int64_t> soundDropped{0};
	/* frames before this one were run with the inputs they have now */
	Property<int64_t> greenEnd{0};
	/* machine states the greenzone holds */
	Property<int64_t> greenzoneStates{0};
	/* the memory budget the greenzone works to now, MB: budgetMbApplied, or
	 * less once the computer ran out of memory and it was fitted (issue 577) */
	Property<int64_t> greenzoneBudgetNowMb{0};
	/* how many times the movie was changed over work already done, saved
	 * with the project */
	Property<int64_t> rerecords{0};
	/* after an edit before the current frame, go back to the edit and run
	 * forward to where the machine was, with the new inputs; off until
	 * asked, as Chimera's TAStudio had it (issue 426) */
	Property<bool> autoRestore{false};
	/* TAStudio's Turbo seek: on, a seek goes to its frame at once, drawing
	 * nothing on the way; off, what the greenzone holds is gone to at once and
	 * the rest is played at the machine's own speed, every frame drawn,
	 * stopping on the frame. On at first (user-decided, 2026-12-07, issue
	 * 738); a config that has it keeps its own */
	Property<bool> turboSeek{true};
	/* every marker's frame kept in the greenzone, whatever the greenzone's
	 * period, unless it is off; off, each marker's own "keeps its state"
	 * decides (owner, 2026-11-08) */
	Property<bool> markerFramesInGreenzone{true};
	/* rewind or turbo held */
	Property<bool> rewinding{false}, turbo{false};
	/* the machine's drives, for the status bar's lights, as Chimera's: a JSON array
	 * of {name, on, short, long}, the image in each drive and the one its
	 * selector is on said shortly (short) and in full (long); [] for none */
	Property<std::string> drives{"[]"};
	/* the frame the machine goes back to after edits (Chimera's green arrow), -1 for none */
	Property<int64_t> restoreFrame{-1};
	/* what the status bar says of a drive that swaps, by Chimera's rule:
	 * shortly ("1/2 Disc 1.iso | selected 2/2 Disc 2.iso"), and in full, led by the
	 * drive's name, for its tooltip; inserted -1 is an empty drive */
	static std::string driveMediaShort(const std::vector<std::string> &names, int32_t selected, int32_t inserted);
	static std::string driveMediaLong(const std::string &drive, const std::vector<std::string> &names, int32_t selected, int32_t inserted);
	/* a seek that plays: the frame it goes to (-1 when none is) and where it set off */
	Property<int64_t> seekingTo{-1};
	Property<int64_t> seekFrom{-1};
	/* A long seek (user-decided, 2026-11-15, issue 595). A seek the person
	 * asks for in the window (seekAsking, a branch loaded by hand) whose
	 * replay is estimated to take more than longSeekAskSeconds asks first,
	 * when the machine's state as it is fits in memory to go back to (else it
	 * goes as a seek did before: no question, no dialog). The question: its
	 * words ("" while none is asked), the frame, where the replay would set
	 * off, how many frames it runs and the seconds that would take. Answered
	 * with answerLongSeek; no does nothing. */
	/* TAStudio's setting (user-decided, 2026-11-15), in the person's config:
	 * the seconds a seek must be estimated to take before it asks, 10 at
	 * first; 0 never asks */
	Property<int64_t> longSeekAskSeconds{10};
	Property<std::string> longSeekQuestion;
	Property<int64_t> askedSeekTo{-1}, askedSeekFrom{0}, askedSeekFrames{0};
	Property<double> askedSeekSeconds{0.0};
	/* Then, while it runs (its dialog): the frame it goes to (-1 while none
	 * runs), where its replay set off, the frame reached, the share done (0
	 * to 1), frames left, frames a second and seconds left, and the last
	 * three as the dialog shows them. cancelLongSeek puts everything back as
	 * it was before it began; longSeekCancelled is said once it has (the
	 * piano roll scrolls back where it was). stopLongSeek ("Stop here",
	 * user-decided, 2026-12-10, issue 802) ends it where it has got to,
	 * paused there. */
	Property<int64_t> longSeekTo{-1}, longSeekFrom{0}, longSeekAt{0}, longSeekRemaining{0};
	Property<double> longSeekProgress{0.0}, longSeekFps{0.0}, longSeekSecondsLeft{0.0};
	Property<std::string> longSeekRemainingText, longSeekSpeedText, longSeekTimeText;
	Signal<> longSeekCancelled;
	/* longSeekAskSeconds at first; a seek estimated at more than the
	 * threshold is long, and with a threshold of 0 none is */
	static constexpr double kLongSeekSeconds = 10.0;
	static bool isLongSeek(double seconds, double threshold = kLongSeekSeconds) { return threshold > 0 && seconds > threshold; }
	/* For the tests: a threshold below a second, as the synthetic core
	 * replays faster than any real one; and the most bytes a long seek may
	 * keep the machine's state in (-1: no limit), a stand-in for memory
	 * that refuses it */
	void longSeekSecondsForTests(double seconds) { longSeekSecondsM_.store(seconds); }
	void longSeekMemoryForTests(int64_t bytes) { longSeekMemoryM_.store(bytes); }
	/* For the tests: how many frames the frame counter has looked at for the
	 * last input, all told (issue 734) */
	int64_t frameCounterLooksForTests() const { return lastInputLooks_; }
	/* how many times a movie or a list of branches was put in the project, all
	 * told (a save, the copy kept against a crash; issue 744) */
	int64_t projectFillsForTests() const { return projectFillsM_.load(); }
	/* For a measurement: what the copies kept against a crash cost, all told
	 * (issue 746). The machine's time making them, the time the thread that
	 * writes them took, the bytes of the files that thread wrote, the bytes
	 * of the journals started from the start, and how many copies were
	 * written. */
	struct KeptCopyCost
	{
		int64_t machineUs = 0, writeUs = 0, bytes = 0, journalBytes = 0, copies = 0;
	};
	KeptCopyCost keptCopyCostForTests() const
	{
		return {keptMachineUsM_.load(), keptWriteUsM_.load(), keptBytesM_.load(), keptJournalBytesM_.load(), keptCopiesM_.load()};
	}
	/* What a seek costs: from the frame the machine is on (`at`) to `target`,
	 * with `stored` the nearest state kept at or before the frame before it
	 * (and before any edit the machine has not gone back for) and `onTheWay`
	 * whether the machine itself may be played on from. The frame the replay
	 * sets off from, the frames it runs, and the seconds at `fps`. */
	struct SeekCost
	{
		int64_t from = 0, frames = 0;
		double seconds = 0;
	};
	static SeekCost seekCost(int64_t target, int64_t at, int64_t stored, bool onTheWay, double fps);
	/* the frames a second a seek is estimated at: with Turbo seek the
	 * replay's as measured (without pictures, else with them, else the
	 * machine's own rate); without it, played, the machine's own rate at the
	 * speed asked for, no faster than frames with pictures have run
	 * (unthrottled: as fast as they have run) */
	static double seekRate(bool turbo, double replayFps, double drawnFps, double ownFps, int64_t speedPercent, bool unthrottled);
	/* a duration as the window says it ("2m 05s"), and a count ("12,345") */
	static std::string durationText(double seconds);
	static std::string countText(int64_t n);
	/* what a long seek's question adds about Turbo seek (issue 739): nothing
	 * while it is on; off, that it would go much faster with it on, and how
	 * long it would take when the machine has replayed frames this session
	 * (`replayFps`, 0 when it has not), as that is how fast a turbo seek goes */
	static std::string turboNote(bool turbo, double replayFps, int64_t frames);
	/* the question a long seek (branch false) or a branch's load (true)
	 * asks: the frames it replays from where, and, at `fps`, how long that
	 * takes (`seconds`). A replay with nothing drawn - a branch's load, a
	 * seek with Turbo seek - gives no speed and no time until the machine
	 * has replayed frames this session (`replayFps` 0), as only that says how
	 * fast one goes (issue 739) */
	static std::string seekQuestion(bool branch, bool turbo, double replayFps, int64_t target, int64_t from, int64_t frames,
		double fps, double seconds);
	/* TAStudio's recording mode (Chimera's "Recording mode" box and its
	 * "Toggle read-only" hotkey). Off, the machine plays the movie as it
	 * is, and past its end only autohold, autofire and the Auto-hold columns
	 * extend it; on, each frame the machine plays with the person's input
	 * becomes what is held. Off whenever a project opens, as Chimera's
	 * TAStudio starts read only. */
	Property<bool> recordingMode{false};

	/* Frozen addresses, Chimera's freezes: values the engine writes before
	 * every frame, its replays included, for this session only - never
	 * saved, never in a movie (the owner, 2026-10-24: they are for looking
	 * into a game, not for making a movie). A domain's bytes, or a game
	 * property's element by name. As Chimera's, they stay while the same
	 * game runs again (a restart, a project of it) and go for another game,
	 * and they are switched off when the machine stops. */
	struct Freeze
	{
		std::string domain;
		int64_t address = 0;
		int32_t size = 1;
		bool bigEndian = false;
		uint64_t value = 0;
		/* a game property instead, by its name as a watch has it (an
		 * element's included), set from text */
		std::string property;
		std::string text;
		bool enabled = true;
		/* written only while `compare OP the value now` holds, OP by kind as
		 * ce_session_freeze has it (1 ==, 2 !=, 3 >, 4 >=, 5 <, 6 <=); 0 always.
		 * The MCP server's freezes can have one (issue 571) */
		int32_t compareKind = 0;
		uint64_t compare = 0;
	};
	const std::vector<Freeze> &freezes() const { return freezes_; }
	/* an enabled freeze writes this address of the domain */
	bool frozen(const std::string &domain, int64_t address) const;
	bool propertyFrozen(const std::string &name) const;
	/* added, or put in place of the one at the same address or element; this
	 * waits for the machine, and says why when it refuses */
	bool freeze(const Freeze &f, std::string &error);
	/* every freeze writing this address, or on this element, goes */
	void unfreeze(const std::string &domain, int64_t address);
	void unfreezeProperty(const std::string &name);
	void unfreezeAll();
	/* the freezes on: Chimera's status bar shows its icon then */
	Property<int64_t> frozenCount{0};
	/* the core stopped: the frame it stopped on
	 * (-1 while it runs), what the sandbox said, the newest state at or
	 * before it (-1: none), whether frame 0 is still held, and how many
	 * frozen addresses were switched off; asked until stoppedChoice answers */
	Property<int64_t> stoppedAt{-1};
	Property<std::string> stoppedReason;
	Property<int64_t> stoppedSafePoint{-1};
	Property<bool> stoppedCanRestart{false};
	Property<int64_t> stoppedFreezesOff{0};
	Signal<> freezesChanged;
	/* which frames the greenzone stores: 1 every frame, N one in N, 0 none
	 * (TAStudio's Greenzone box; saved with the project, 1 for one saved
	 * before it was), and the N the "every N frames" choice uses */
	Property<int64_t> greenzonePeriod{1};
	Property<int64_t> greenzoneEvery{2};
	/* how long the last seek took, in milliseconds, and how many frames it ran */
	Property<double> lastSeekMs{0.0};
	Property<int64_t> lastSeekFrames{0};
	/* the open project's file, "" while it has not been saved yet */
	Property<std::string> projectPath;
	Property<bool> hasProject{false};
	/* the open project's id (its cache folder's name), "" for none */
	Property<std::string> projectId;
	/* the open project reopens its tool windows, and their files, when it is
	 * opened again (issue 587): kept on this computer beside the project's
	 * cache, never in the project; setReopenWindows changes it */
	Property<bool> reopenWindows{false};
	/* what the project just opened reopens: its tool windows and their files,
	 * as windowsNow was given them (JSON); "" for none */
	Property<std::string> windowsKept;
	/* a project waiting for its files to be found: its files are the
	 * "projectFiles" rows, located one by one or by scanning a folder */
	Property<bool> resolvingFiles{false};
	/* The project did not open because the memory its core must have (a core
	 * whose memory is at a fixed address) is held by something else in this
	 * process; status says by what. Chimera can start again with that memory
	 * kept from its first moment and open the project there
	 * (restartKeepingMemory; docs/fixed-addresses.md, user-decided 2026-12-08). */
	Property<bool> restartOffered{false};
	/* What Chimera was started with, but the project and its core: what it
	 * starts again with (the window gives them as it starts) */
	static void setRestartArguments(std::vector<std::string> args);
	static std::vector<std::string> restartArguments();
	/* for the tests: what starts Chimera again, in place of the engine's
	 * ce_restart_keeping_memory (start, size, arguments; false and why when it did not) */
	using RestartLauncher = std::function<bool(uint64_t start, uint64_t size, const std::vector<std::string> &args, std::string &why)>;
	void setRestartLauncher(RestartLauncher launcher) { restartLauncher_ = std::move(launcher); }
	/* Work a crash left behind: while a project
	 * has unsaved changes it is kept every so many seconds in recoveryFolder,
	 * a folder per project and in it one for each window, and let go when it
	 * is saved or closed cleanly. A project with no file yet has nowhere to
	 * be offered back, and is not kept.
	 * Found when the project opens again, the work of every window that
	 * ended is rebuilt as a copy among the backups, and the newest is
	 * offered: recoveredCopy names it ("" when nothing is offered),
	 * recoveredUpTo says when its last work was, recoveredOthers names the
	 * other copies, one a line, then any folder that could not be rebuilt,
	 * and the open waits for the answer (recoverWork) */
	Property<std::string> recoveryFolder, recoveredCopy, recoveredUpTo, recoveredOthers;
	/* for a test: called on the thread that writes the copy kept, before it
	 * does; set before a project opens */
	std::function<void()> beforeRecoveryWrite;
	/* where crash notes are (docs/project.md, "Crash notes"), and, beside
	 * recovered work, what ended the session that left it and its note
	 * ("" when no note says) */
	Property<std::string> crashFolder, recoveredCrash, recoveredCrashNote;
	struct ProjectFile
	{
		std::string name, slot, sha1, actualSha1;
		/* 0 found and matching, 1 not found, 2 found but not the recorded bytes */
		int32_t status = 1;
		/* firmware the project needs, listed after its files (issue 397):
		 * its name, "firmware" as its slot, the hash it must have, if any */
		bool firmware = false;
	};
	const std::vector<ProjectFile> &projectFiles() const { return projectFiles_; }
	Property<std::string> projectTitle;
	/* the game's name: its file's, without the kind (a project's first file) */
	Property<std::string> gameName;
	/* the open project's name, as TAStudio's title shows it and Save Project As
	 * suggests it: its title, else its file's name without the kind, else the
	 * game's, else the core's. A game core's project may have no file and no
	 * title (issue 705); "" while no project is open */
	Property<std::string> projectName;
	/* where a project's backups go (Chimera's "Movie backups" path) */
	Property<std::string> backupFolder;
	/* projects opened, newest first, a line each (ten kept) */
	Property<std::string> recentProjects;
	/* the open project was changed since it was opened or last saved: its
	 * inputs, markers, branches or details (Chimera asks before closing it) */
	Property<bool> unsaved{false};
	/* TAStudio's settings for playing and saving: pause on the frame the
	 * movie runs out; how many frames a step of rewind goes back, and
	 * while fast forwarding; save the project by itself every so many
	 * seconds when it has changes (0 never), as a backup instead if asked;
	 * and a backup as well every time it is saved by hand */
	Property<bool> pauseAtEnd{false};
	Property<int64_t> rewindStep{1};
	Property<int64_t> rewindStepFast{4};
	/* TAStudio's "Keep playing after rewinding" (user-decided, 2026-12-24,
	 * issue 868): off at first. On, rewinding while the game plays (the Rewind
	 * hotkey, TAStudio's < button, or right-click + wheel up) goes on playing
	 * once let go or landed; rewinding while paused stays paused. */
	Property<bool> keepPlayingAfterRewind{false};
	Property<int64_t> autosaveSeconds{1800};
	Property<bool> autosaveAsBackup{false};
	Property<bool> backupOnSave{false};
	/* how often the copy kept against a crash is written while a project has
	 * changes not saved, in seconds; 0 keeps no copy (user-decided,
	 * 2026-12-07, issue 746: 60 by default, every 5 seconds before) */
	Property<int64_t> crashCopySeconds{60};

	Picture screen;
	Signal<> screenChanged;

	/* the machine's buttons, and the one-letter name a movie gives each */
	const std::vector<std::string> &buttonNames() const { return buttonNames_; }
	/* the machine's analog controls, as its package declares them */
	struct Axis
	{
		std::string name, header;
		int64_t min = -32768, max = 32767, neutral = 0;
		/* its player, 0 the console's, as the core declares */
		int32_t player = 0;
		/* this machine has it (the core's IsAxisActive): a device not plugged in has its axes declared but absent */
		bool active = true;
	};
	const std::vector<Axis> &axes() const { return axes_; }
	/* each button's player (0 the console's), as the core declares it
	 * (ce_session_player_of), in the buttons' order */
	const std::vector<int32_t> &buttonPlayers() const { return buttonPlayers_; }
	/* which of the declared buttons this machine has (the core's IsButtonActive): a package declares
	 * the buttons of every device its ports can hold, and the machine has those of the ones plugged in */
	const std::vector<bool> &buttonActive() const { return buttonActive_; }
	/* a control's player by its name, 0 for the console's or one the machine lacks */
	int32_t playerOf(const std::string &name) const;
	/* the players (1 and up) that have no key, gamepad button or analog control bound (Config > Controllers, or the
	 * package's defaults), as the TAStudio roll leaves their columns out (issue 622). Empty when no player at all
	 * has anything bound: there is nothing then to tell them apart by. */
	const std::set<int32_t> &unboundPlayers() const { return unboundPlayers_; }
	/* The rule behind unboundPlayers (issue 622): the players (1 and up) that have no binding on a
	 * control this machine has. A binding on a button or axis of a device that is not plugged in (an
	 * inactive control) does not make its player bound. `active` empty: every button is the machine's. */
	static std::set<int32_t> unboundPlayersOf(const std::vector<int32_t> &buttonPlayers, const std::vector<bool> &active,
		const std::vector<std::string> &texts, const std::vector<Axis> &axes, const std::vector<AnalogBind> &analogBinds);
	/* The names of the controls the core says this machine lacks (a button's IsButtonActive or an axis's
	 * IsAxisActive is false): those of a device that is not plugged in. TAStudio makes no column for them
	 * (issue 635). `active` empty: the core did not say, and every button is the machine's. */
	static std::set<std::string> inactiveControlsOf(const std::vector<std::string> &buttonNames, const std::vector<bool> &active,
		const std::vector<Axis> &axes);
	std::set<std::string> inactiveControls() const { return inactiveControlsOf(buttonNames_, buttonActive_, axes_); }
	/* unboundPlayers() changed */
	Signal<> boundPlayersChanged;
	/* the controller's name as the package declares it (Chimera's
	 * ControllerDefinition name; "Waterbox Controller" when it says none) */
	const std::string &controllerName() const { return controllerName_; }
	/* the picture of the controller the package ships (a PNG's bytes; "" for none) */
	const std::string &controllerPicture() const { return controllerPicture_; }
	/* the package the machine open runs ("" for none) */
	const std::string &packagePath() const { return packagePath_; }
	/* an input as Chimera's input display writes it: for each player in turn
	 * (1, 2... and the console's last), its buttons - the mnemonic of one
	 * pressed, a space for one not - then its analog controls, five places
	 * and a comma off neutral, six spaces at it */
	static std::string inputDisplay(const std::vector<std::string> &buttons, const std::string &mnemonics,
		const std::vector<Axis> &axes, const Buttons &pressed, const std::vector<int32_t> &values);
	/* each button's keys ("Down, J1 POV0D"), by index: as they are, as the
	 * package has them, and given again (the view's thread) */
	const std::vector<std::string> &bindingTexts() const { return bindings_.texts(); }
	/* the autofire keys of each button (the package's, and as set), and the analog controls' bindings */
	const std::vector<std::string> &defaultAutofireTexts() const { return defaultAutofire_; }
	const std::vector<std::string> &autofireTexts() const { return autofireBindings_.texts(); }
	void setAutofireTexts(std::vector<std::string> texts);
	const std::vector<AnalogBind> &defaultAnalogBinds() const { return defaultAnalog_; }
	const std::vector<AnalogBind> &analogBinds() const { return analogBinds_; }
	void setAnalogBinds(std::vector<AnalogBind> binds);
	/* how hard the pointer's movement pushes an analog control, in percent */
	void setMouseSensitivity(int64_t percent);
	/* each pad axis now, by Chimera's names, -10000..10000 (catching an analog binding) */
	std::vector<std::pair<std::string, int>> padAxesNow() const;
	const std::vector<std::string> &defaultBindingTexts() const { return defaultBindings_; }
	void setBindingTexts(std::vector<std::string> texts);
	const std::string &mnemonics() const { return mnemonics_; }
	/* what heads each button's column in TAStudio: the package's header, else its letter */
	const std::vector<std::string> &buttonHeaders() const { return buttonHeaders_; }
	Signal<> buttonsChanged;

	/* the inputs of frames first..last were changed, or frames were added
	 * at the end, by the machine (recording what was held) */
	Signal<int64_t, int64_t> inputsChanged;
	Signal<int64_t, int64_t> inputsAppended;
	/* frames the person's input wrote, in order: as each was and as it
	 * became (appended: past the end), and whether the machine was running
	 * then (Chimera's undo history keeps a run's frames as one step) */
	struct RecordedFrame
	{
		int64_t frame = 0, length = 0;
		bool appended = false, running = false;
		Buttons before, after;
		std::vector<int32_t> axesBefore, axesAfter;
	};
	Signal<std::vector<RecordedFrame>> framesRecorded;
	/* the movie changed from this frame on, so states after it may no longer hold (Lua's
	 * tastudio.ongreenzoneinvalidated): every edit, and every frame recorded */
	Signal<int64_t> greenzoneInvalidated;
	/* every frame's inputs were replaced (a project opened) */
	Signal<> inputsReset;
	/* a project opened with these markers */
	Signal<std::vector<Marker>> markersLoaded;
	/* the piano roll's hidden columns, by control name, as the project (or
	 * Chimera's defaults, for one without its own) has them */
	Signal<std::vector<std::string>> hiddenColumnsLoaded;
	/* the hidden columns now, to save with the project in Chimera's shape */
	void setHiddenColumns(const std::vector<std::string> &names);
	/* TAStudio's other settings kept in a project (members of its TAStudio
	 * part, as Chimera does: "BoolPatterns"...): each as
	 * JSON text, when a project opens; and given back, to be saved with it
	 * (a member not given is saved as the project had it) */
	Signal<std::map<std::string, std::string>> tastudioLoaded;
	void setTastudioMember(const std::string &name, const std::string &json);
	/* The piano roll's Auto-hold columns (Chimera's column "emphasis"), by
	 * name: as the project had them, and the ones now, to save with it */
	Signal<std::vector<std::string>> autoHeldColumnsLoaded;
	void setAutoHeldColumns(const std::vector<std::string> &names);
	/* What each Auto-hold column presses while the game plays, on the UI's
	 * thread: its values in turn (1 or 0 for a button, the value for an
	 * analog control), back to `loop` after the last, a lag frame not
	 * counted when skipLag; a button or an analog control by its index */
	struct ColumnPattern
	{
		bool isAxis = false;
		int32_t index = 0;
		std::vector<int32_t> values;
		bool skipLag = true;
		int64_t loop = 0;
	};
	void setColumnPatterns(std::vector<ColumnPattern> patterns);
	/* Which frames the greenzone holds a state for, of those the piano
	 * roll shows: the UI's thread says which it shows, the machine answers
	 * with every report; hasState reads the last answer (false for a frame
	 * outside it), and statesShown says when it changed */
	void watchStates(int64_t first, int64_t count);
	bool hasState(int64_t frame) const;
	Signal<> statesShown;
	/* the controls Chimera's piano roll hides until shown (the console's
	 * power and reset, keyboard keys, disk and tape controls...) */
	static bool hiddenByDefault(const std::string &name);
	/* the controls a project with no columns of its own hides: the package's own list of shown
	 * ones, else hiddenByDefault, except that never every control (issue 654) */
	static std::vector<std::string> defaultHiddenColumns(const std::vector<std::string> &controls, bool shownDeclared,
		const std::set<std::string> &shown);
	/* the movie's markers, from whoever edits them: saved with the project,
	 * and the frames of those that keep a state pinned in the greenzone */
	void setMarkers(std::vector<Marker> markers);
	/* the gamepads' buttons held at the last frame, by Chimera's names (any thread) */
	std::vector<std::string> padsHeld() const
	{
		std::lock_guard<std::mutex> lock(padHeldCopyM_);
		return padHeldCopy_;
	}
	/* the keys the hotkeys have and Key Priority (HotkeysViewModel's), so a
	 * gamepad input bound to a hotkey runs it as a key does, the machine
	 * running or not (issue 466); any thread */
	void setPadHotkeys(const std::vector<std::string> &keys, int64_t priority);
	/* a gamepad input bound to a hotkey went down or up: for HotkeysViewModel::key */
	Signal<std::string, bool> padHotkey;
	/* where the gamepad inputs held go, by Key Priority as a key's: the
	 * presses and lets-go for the hotkeys, and the inputs left to the
	 * machine's buttons. `sent` holds the inputs whose press went to the
	 * hotkeys and whose letting go has not yet */
	struct PadRoute
	{
		std::vector<std::pair<std::string, bool>> hotkeys;
		std::vector<std::string> machine;
	};
	static PadRoute routePads(const std::vector<std::string> &held, std::set<std::string> &sent,
		const std::set<std::string> &hotkeyKeys, int64_t priority, const std::function<bool(const std::string &)> &isControl);
	/* the run's own markers' frames: their states are kept as a marker's are, never saved */
	void setRunMarkers(std::vector<int64_t> frames);

	/* A branch: another version of the movie, kept to come back to. */
	struct Branch
	{
		std::string name, time;
		int64_t frame = 0;
		/* the movie, as the engine writes it, and how many frames it has */
		std::string text;
		int64_t frames = 0;
		std::vector<Marker> markers;
		/* the scripts' userdata when it was made, as their text; none for a
		 * branch made with no scripts to ask, or before Chimera kept it */
		std::optional<std::string> userdata;
		/* its state's file name in the project's cache folder, "" when it
		 * has none (it is then replayed to), and the picture it had */
		std::string state;
		bool hasState = false;
		bool lag = false;
		std::shared_ptr<const Picture::Frame> picture;
		/* the picture as the window showed it, with what it drew over it (the
		 * counters, RAM Watch's values, what scripts draw), for its preview
		 * only: none unless TAStudio Settings asks for it (issue 766). Kept
		 * apart from `picture`, which a state load puts back on the screen
		 * for the window to draw over again; not saved anywhere */
		std::shared_ptr<const Picture::Frame> shot;
		/* which branch this is while the window is open (not saved) */
		uint64_t id = 0;
	};
	/* a project opened with these branches */
	Signal<std::vector<Branch>> branchesLoaded;
	/* the branches to save with the project */
	void setBranches(std::vector<Branch> branches);
	/* another movie becomes the machine's, and the machine goes to `frame`:
	 * the engine keeps the states before the first frame where the two
	 * differ, and replays from there */
	void loadMovie(std::string text, int64_t frame);
	/* A branch of the movie as it is, made on the machine's thread: its
	 * frame, movie and picture, and with a project open its state kept in a
	 * file in the cache folder. done gets it on the view's thread, with why
	 * its state could not be kept ("" when it was, or there is no project). */
	void makeBranch(std::string name, std::string time, std::function<void(Branch, std::string why)> done);
	/* A branch put back: its movie, and the machine on its frame - by its
	 * state file when it has one this machine can take, else by replaying
	 * from where the two movies differ. done says which, on the view's
	 * thread, with why a state it had could not be loaded. The machine is
	 * paused by the load; with `playOn` (TAStudio's "Keep playing after
	 * loading a branch", user-decided, 2026-12-09, issue 786) a machine that
	 * was playing by itself plays on from the branch's frame once it is
	 * there, and one that was paused stays paused. */
	void loadBranch(Branch branch, std::function<void(bool fromState, bool hasState, bool lag, std::string why)> done,
		bool playOn = false);
	/* A branch the person loads (issue 595): asked first when its state
	 * cannot be used and replaying to it would be long; `go` runs on the
	 * view's thread when it is not, or once the person says yes, and never
	 * when they say no. */
	void askBranchLoad(Branch branch, std::function<void()> go);
	/* loadBranch, for the load the person agreed to: a long replay to it goes
	 * as a long seek, with its dialog, and that seek's Cancel puts the movie
	 * and the machine back as they were and calls `cancelled` on the view's
	 * thread instead of `done`; with `playOn`, as above, once the replay has
	 * landed on the branch's frame, and back playing after a Cancel when it
	 * was playing */
	void loadBranch(Branch branch, std::function<void(bool fromState, bool hasState, bool lag, std::string why)> done,
		std::function<void()> cancelled, bool playOn = false);
	/* a branch is gone, and its state file with it */
	void forgetBranch(Branch branch);

	/* where what a project can make again is kept (its branches' states), a
	 * folder per project; "" keeps nothing */
	Property<std::string> cacheFolder;

	/* Where packages and firmware are found (the cores view model's), asked
	 * on the machine's thread: a project that names no package runs the one
	 * found for its core, and every machine gets the firmware it needs. */
	using PackageFinder = std::function<std::string(const std::string &coreName, const std::string &sha1, std::string &note)>;
	using FolderFinder = std::function<std::vector<std::string>()>;
	void setFinders(PackageFinder packages, FolderFinder firmwareFolders);
	/* Chimera's --firmware <id>=<path>: files for this run, ahead of what is
	 * remembered - used by its hash where the project pins one, else as given */
	void setRunFirmware(std::map<std::string, std::string> byId);
	/* a firmware file located for a waiting project, remembered for its core
	 * as New Project remembers one (the cores view model's); on the window's thread */
	using FirmwareKeeper = std::function<void(const std::string &core, const std::string &id, const std::string &path)>;
	void setFirmwareKeeper(FirmwareKeeper keep) { keepFirmware_ = std::move(keep); }

	/* for the window: a key went down or up, by Chimera's key names */
	void key(const std::string &name, bool down);

	/* Held keys, as Chimera's hotkeys work: frame advance runs a frame, and
	 * held half a second runs on until let go; rewind goes a frame back, and
	 * held goes on back a frame a frame; fast forward runs as fast as the
	 * machine can while held. */
	void holdFrameAdvance(bool down);
	void holdRewind(bool down);
	/* The UI's thread: another view model changed the open project (its
	 * markers, branches or details); it is unsaved until saved */
	void markChanged();
	/* The UI's thread: the buttons and analog controls recording writes into
	 * the movie - the piano roll's columns shown, when hidden ones are not to
	 * be edited (nullopt and axes empty: all) - and, besides them, those a key
	 * or pad the person holds may still write: a hidden column's (issue 762).
	 * The controls the machine lacks are in neither. */
	void setRecordMask(std::optional<Buttons> shown, std::vector<bool> axes = {}, Buttons pressable = {},
		std::vector<bool> pressableAxes = {});
	void holdFastForward(bool down);
	/* whether a key presses any of the machine's buttons */
	bool keyIsBound(const std::string &name) const { return !bindings_.buttonsOf(name).empty(); }
	/* Chimera's Turbo, held: fast forward with nothing drawn or heard */
	void holdTurbo(bool down);
	bool turboHeld() const { return turboHeld_; }

	/* the inputs of frame `first` (and maybe later ones) were edited: the
	 * machine's states after it no longer hold */
	void edited(int64_t first);

	/* A memory domain's bytes, read on the machine's thread; this waits for
	 * it. Empty when there is no such domain or no machine. For tools and
	 * tests, not for every frame. */
	std::vector<uint8_t> readDomain(const std::string &name);

	/* On the machine's thread: the machine was changed by hand (a poke) at
	 * the frame it is on, so the stored states after it no longer hold */
	void dropStatesAfterOnMachine(int64_t frame);
	/* On the machine's thread: memory was written by hand (a poke from RAM
	 * Watch, RAM Search, or Hex Editor), so open memory tools refresh their
	 * displayed values right away without moving previous values or counts */
	void notifyMemoryChangedOnMachine(ce_session *s);

	/* For other view models (RAM Search, RAM Watch, a hex editor) whose
	 * work is the machine's: run it on the machine's thread, with the open
	 * session or nullptr. */
	using MachineJob = std::function<void(ce_session *)>;
	void onMachine(MachineJob job);
	/* the same, and waits for it */
	void onMachineWait(MachineJob job);
	/* the open project, on the machine's thread (nullptr for none), waited
	 * for: what is changed in it is saved with it */
	using ProjectJob = std::function<void(ce_project *)>;
	void onProjectWait(ProjectJob job);

	/* Scripts run on the machine's thread, before and after every frame, as
	 * Chimera's do, and reach the window's view models by waiting on the
	 * window (owner, 2026-10-24). These are the two waits. Each thread, while
	 * it waits on the other, does what the other waits on it for, so that
	 * neither waits for ever: the machine's thread does the jobs a thread
	 * waits on (onMachineWait and the rest), the window's thread the jobs the
	 * machine's thread waits on.
	 * onMachineThreadWait: job on the machine's thread, waited for (at once
	 * when called there). onWindowWait: from the machine's thread, job on the
	 * window's thread, waited for (at once when called there); false, and
	 * the job not run, when the program is closing. */
	bool onMachineThread() const { return std::this_thread::get_id() == machineThread_; }
	bool onMachineThreadWait(const std::function<void()> &job);
	bool onWindowWait(const std::function<void()> &job);
	/* the scripts' turns, on the machine's thread: `before` before every
	 * frame played with the person's input (what a script holds there is that
	 * frame's), `after` after it and after the machine was moved another way
	 * (a seek lands, a state is loaded). Waits until the machine's thread has
	 * them; empty functions let go of the old ones. While turbo is held they
	 * are left out unless scriptsDuringTurbo (Customize's Run Lua scripts
	 * when turbo is held). */
	void setScriptTurns(std::function<void()> before, std::function<void()> after);
	/* The scripts' turns when no frame is run - paused, or nothing open -
	 * about sixty times a second while `wanted` says any script is there, as
	 * Chimera's loop resumes scripts every pass: `idle` (those that wait in
	 * emu.yield go on). With nothing open and not paused the turns are whole
	 * frames' (before and after), as Chimera's empty machine still runs
	 * frames. Both are called on the machine's thread. */
	void setScriptIdle(std::function<bool()> wanted, std::function<void()> idle);
	/* Chimera's client.show_future: after each frame played, frames are
	 * played ahead - the movie's input, none past its end - while `turn`,
	 * asked with how many were played so far, says false (setFutureFrames'
	 * most at the most); the last one's picture is shown and the machine is
	 * put back as it was. On the machine's thread. */
	void setFutureTurn(std::function<bool(int64_t played)> turn);
	/* the scripts' functions called at each read of the controls a core
	 * reports, part way through a frame (event.oninputpoll, issue 344): on
	 * the machine's thread, inside the frame */
	void setInputPollTurn(std::function<void()> turn);
	/* the scripts' functions called at memory the core watches, part way
	 * through a frame (event.on_bus_exec, on_bus_read, on_bus_write; issue
	 * 496), with the kind of access, the scope, the address, the value, its
	 * size in bytes (0 unknown) and whether the core lets the value be
	 * changed: on the machine's thread, inside the frame. What it gives back
	 * is the value the machine goes on with, when one of the functions
	 * changed it (issue 534) */
	using MemoryTurn = std::function<std::optional<uint64_t>(int32_t kind, int32_t scope, uint64_t address, uint64_t value, int32_t size,
		bool replaceable)>;
	void setMemoryTurn(MemoryTurn turn);
	/* the scripts' userdata kept with a branch made (issue 534): asked on the
	 * machine's thread as the branch is made, as text the scripts read back */
	void setUserdataTurn(std::function<std::string()> turn);
	/* a branch loaded (issue 534), on the machine's thread once the machine
	 * is on its frame: the userdata it kept (none for a branch that kept
	 * none), and its name, for the scripts' event.onloadstate */
	void setBranchLoadedTurn(std::function<void(const std::optional<std::string> &userdata, const std::string &name)> turn);
	void scriptsDuringTurbo(bool on) { scriptsDuringTurboM_.store(on); }
	/* the machine was opened by a script (client.reboot_core, or
	 * client.openproject): the scripts go on, rather than start again as
	 * they do when a person opens one (asked once when it opens: the answer
	 * is taken) */
	bool takeScriptReboot() { return scriptRebootM_.exchange(false); }
	/* no frame runs while held: a script named on the command line starts
	 * before the machine's first frame, as Chimera's does */
	void holdFramesForScript(bool hold)
	{
		holdForScriptM_.store(hold);
		cv_.notify_all();
	}
	bool scriptRebooting() const { return scriptRebootM_.load(); }
	/* What made the project last opened, kept after it closes, for New
	 * Project to open on as Chimera's does (closing a project is most often
	 * the step before changing one setting and going again): its core and
	 * the package it ran with, its settings, and where each of its files was
	 * found, as {slot, path}. Paths are this session's knowledge: a project
	 * carries names and hashes only. The window's thread. */
	struct ProjectAnswers
	{
		std::string coreName, package, settings;
		std::vector<std::pair<std::string, std::string>> files;
	};
	const ProjectAnswers &lastAnswers() const { return lastAnswers_; }
	/* From a job on the machine's thread: opens a project made in memory
	 * and never written (New Project's), taking it over. It has no file
	 * until it is first saved, which is when it is asked where it goes. */
	void openMadeProjectOnMachine(ce_project *p, const std::string &package);
	/* frame runs after every frame (seeks' too), closing just before a
	 * machine goes (its memory with it), and memoryChanged after a hand write
	 * to memory while the machine is open. removeMachineHooks waits until the
	 * machine's thread has let go of them. */
	int addMachineHooks(MachineJob frame, MachineJob closing, MachineJob memoryChanged = {});
	/* the machine's thread, in a frame hook: whether the frame just run was a lag frame */
	bool lastFrameLagOnMachine() const { return lastLagM_; }
	void removeMachineHooks(int id);

	/* Chimera's encode borrows the machine: it is wound to frame `from` and
	 * plays the movie read only to `to`, both included, as fast as it goes,
	 * every frame drawn and handed to `frame` on the machine's thread (false,
	 * with why, stops it), no state kept on the way; then `finishing` (on the
	 * machine's thread: the file closed), and the machine given back on the
	 * frame it was on, its picture, running or paused as it was. `done`
	 * comes on the view's thread: 0 every frame written, 1 stopped, 2 failed,
	 * with why. Nothing else moves the machine meanwhile. With `passes` 2 the
	 * stretch is played twice in the one borrowing, from `from` each time and
	 * the same way: between the two, `between` runs on the machine's thread
	 * (false, with why, fails it) and the count of frames starts again (Encode
	 * Video's One file at the largest size measures the pictures in the first,
	 * issue 815). */
	using BorrowFrame = std::function<bool(ce_session *, std::string &why)>;
	void borrowMachine(int64_t from, int64_t to, BorrowFrame frame, std::function<void()> finishing,
		std::function<void(int, std::string)> done, int passes = 1, std::function<bool(std::string &why)> between = {});
	/* the borrowed run ends after the frame it is on */
	void stopBorrow() { borrowStopM_.store(true); }
	/* frames run since the borrowed run reached `from`, for its progress */
	int64_t borrowedFrames() const { return borrowFramesM_.load(); }

	/* Settings, for the settings view model. On the machine's thread: what
	 * the machine was opened with (a JSON object; the project's own when
	 * a project is open), and the slot map the settings' conditions read.
	 * Changing them opens the machine again with them, at frame 0, its
	 * inputs kept, on every core (user-decided, 2026-12-15). The answer
	 * comes back on the view's thread: true when it started with them, with
	 * what happened. */
	std::string settingsOnMachine() const;
	std::string packageOnMachine() const { return package_; }
	std::string slotsOnMachine() const;
	void changeSettings(std::string json, std::function<void(bool, std::string)> done);
	/* The open project's settings and the start of its machine's clock, changed
	 * (Chimera's File > Project Settings, issue 370): they become the project's,
	 * and the machine starts again with them at frame 0, the inputs kept; a
	 * greenzone kept with the old ones is not used. When it does not start, the
	 * old ones are put back and it starts with those (user-decided,
	 * 2026-12-02); done(false) then. The answer comes once the machine has
	 * started or not, after a wait for a file the new settings need too; with
	 * what happened, in the language in use. */
	void changeProjectSettings(std::string json, int64_t clockStart, std::function<void(bool, std::string)> done);
	/* The MCP server (Tools > MCP Server..., docs/mcp-server.md). While it is
	 * started the machine's thread runs the agent's calls between frames; the
	 * engine answers what needs only the machine and hands the rest to `host`,
	 * on the window's thread, whose answer comes back through mcpAnswer.
	 * Nothing else of the agent's runs until a call is answered. */
	using McpHost = std::function<void(uint64_t id, std::string tool, std::string arguments)>;
	void setMcpHost(McpHost host) { mcpHost_ = std::move(host); }
	void mcpServing(bool on);
	/* what the engine calls when a call comes in: the machine's thread woken (issue 731) */
	static void mcpCallCame(void *self);
	void mcpAnswer(uint64_t id, std::string text, bool isError);
	/* answers with whether the machine is paused and its frame, once the jobs before are done */
	void mcpAnswerRunState(uint64_t id);
	/* create_project's answer, once the project made before it has opened:
	 * what get_status says of the window, with the core, the system, the
	 * frame and the movie's length; or that its machine did not start */
	void mcpAnswerOpened(uint64_t id);
	/* seek: the machine goes to the frame as TAStudio sends it; answered when it stops */
	void mcpSeek(uint64_t id, int64_t frame, int64_t lengthBefore = -1);
	/* advance_until: the condition the engine reads from the arguments; played
	 * forward until it is met, or for at most this many frames, or to the movie's end */
	void mcpPlayUntil(uint64_t id, std::string arguments, int64_t most);
	/* capture_series: each frame gone to in turn and its picture taken */
	void mcpPictures(uint64_t id, std::vector<int64_t> frames);
	/* search_steps (issue 571): to each step's frame, as seek goes, and the
	 * engine's search_filter there with the step's other arguments */
	void mcpSearchSteps(uint64_t id, std::vector<std::pair<int64_t, std::string>> steps);
	/* diff_memory (issue 571): to frame_a, the engine keeps the range; to frame_b, it answers what changed */
	void mcpDiffMemory(uint64_t id, int64_t frameA, int64_t frameB, std::string arguments);
	/* screenshot with layers with_lua: the window's picture as a PNG and its
	 * facts, or none (no window shown) */
	void mcpAnswerPicture(uint64_t id, std::string png, std::string facts);
	/* run_lua with frames (issue 571): the movie played up to `frames` frames
	 * from where the machine is, as advance_until plays it (not past its end),
	 * then `done` on the view's thread with how many were played (-1: no
	 * machine). The call stays the window's until it is answered. */
	void mcpPlayFrames(int64_t frames, std::function<void(int64_t)> done);
	/* the machine's thread: the start of the open project's clock */
	int64_t clockOnMachine() const;

private:
	/* the open the restart is offered for (window thread) */
	struct RestartPending
	{
		uint64_t start = 0, size = 0;
		std::string project, package;
	} restartPending_;
	RestartLauncher restartLauncher_;
	using Clock = std::chrono::steady_clock;

	void submit(std::function<void()> job);
	void loop();
	std::string movieTextOnMachine() const;
	/* the movie replaced by this one; where the two part, or -1 */
	int64_t replaceMovieOnMachine(const std::string &text);
	/* the open project's folder in the cache, and its branch states' folder
	 * in that; empty when there is no project or no cache */
	std::filesystem::path projectCacheOnMachine() const;
	std::filesystem::path branchDirOnMachine() const;
	/* A project's session starts: the greenzone the last one kept is
	 * loaded when that session ended cleanly (not on a restart, whose
	 * movie may have been edited since the save), and the session is
	 * marked as running until it ends. */
	void startProjectSessionOnMachine(bool loadHistory);
	/* ce_session_history_load's answer, for the movie in the project's file:
	 * only states made from it are loaded */
	int32_t loadHistoryOnMachine(const std::filesystem::path &history);
	/* the greenzone kept with the project, when it may outlive the session:
	 * written in the background. True when a GPU drew the machine and its
	 * core does not say its states load in a later session, so a greenzone
	 * past frame 0 was thrown away (the file "history-not-kept.txt" in the
	 * project's cache says so until the next close). Kept as the states of
	 * `movie`, and only those it makes. */
	bool keepHistoryOnMachine(const ce_movie_log *movie);
	/* The same, as the project closes (owner, 2026-11-02: written when a
	 * project closes, not on every save - a save no longer waits on gigabytes
	 * going to the disk). A project never saved has no file to come back to,
	 * and keeps none; states past the first frame where the movie differs
	 * from the project's file (edits closed without saving) are not kept. */
	bool keepHistoryAtCloseOnMachine();
	/* a project just saved under a name of its own, with an id of its own:
	 * what its old id's cache held that a save does not write again comes
	 * along, and the work kept against a crash under the old id goes */
	void becameAnotherOnMachine(const std::filesystem::path &cacheWas, const std::filesystem::path &recoveryWas);
	/* who the project's cache belongs to, beside it ("about.json", as
	 * Chimera's project cache writes it: title, the project's path, core,
	 * system, games), so the Cache Manager can name it */
	void rememberAboutOnMachine(const std::string &projectPath);
	/* which machine this is, as a state of it needs: core, settings, files */
	std::string machineIdOnMachine();
	/* the state files no branch of the project has any more go */
	void tidyBranchStatesOnMachine();
	/* a project opened from another path than its cache last knew it at:
	 * the greenzone and the branches' states kept there go */
	void forgetElsewhereCacheOnMachine(const std::string &path);
	static void loadMovieOnMachine(ce_session *s, const std::string &text);
	void openProjectOnMachine(const std::string &path, const std::string &package, bool keepInputs,
		ce_project *reuse = nullptr);
	/* the rest of opening a project, once its files are found; extraFlags
	 * lets a file that is not the recorded one be opened anyway */
	void bootProjectOnMachine(ce_project *p, const std::string &path, const std::string &packageGiven, bool keepInputs,
		ce_project *reuse, const std::string &kept, uint64_t keptRerecords, uint32_t extraFlags);
	/* a project waiting for its files to be found (Chimera's resolution
	 * window): what opening it was asked with */
	struct PendingOpen
	{
		ce_project *project = nullptr;
		std::string path, package;
		bool keepInputs = false;
		ce_project *reuse = nullptr;
		std::string kept;
		uint64_t keptRerecords = 0;
		/* the work a crash left, opened instead: unsaved once open */
		bool recovered = false;
	};
	/* the files looked for, then the rest of opening (or the project waits for its files) */
	void findFilesAndBootOnMachine(PendingOpen open);
	/* the project waits for files to be located (Locate Project Files), saying why */
	void waitForFilesOnMachine(PendingOpen open, const std::string &said);
	/* A project waiting to open, for its files or for the answer about a
	 * crash's work, let go as another project opens: it never starts over
	 * one that is open. What was kept against a crash for it stays. */
	void dropPendingOpenOnMachine();
	/* A restart with settings changed (Project Settings, a core's settings
	 * applied) keeps the project as it was before them: when the machine does
	 * not start with the new ones - refused, stopped, out of time, or its wait
	 * for a file they need cancelled - it starts again with the ones it had
	 * (user-decided, 2026-12-02). */
	enum class SettingsOutcome { Started, PutBack, Closed, Left, Refused };
	struct SettingsTry
	{
		ce_project *before = nullptr; /* the project as it was, settings and all; nobody's once tried */
		std::string path, package, kept;
		uint64_t rerecords = 0;
		bool fallingBack = false;     /* the settings it had, being tried */
		std::string why;              /* why the new ones did not start */
		std::function<void(SettingsOutcome, const std::string &)> done; /* on the machine's thread */
	};
	SettingsTry settingsTryM_;
	void restartWithSettingsOnMachine(const std::string &json, std::optional<int64_t> clock,
		std::function<void(SettingsOutcome, const std::string &)> done);
	/* the machine started (or not) in a restart with new settings: told how it
	 * went, or the settings it had tried; false when nothing was tried, and
	 * when the settings it had did not start either (why then says both) */
	bool settingsStartedOnMachine();
	bool settingsFailedOnMachine(std::string &why);
	/* another project opened while the new settings waited for a file */
	void settingsLeftOnMachine();
	bool recoveredM_ = false;
	std::string recoveryFolderM_, backupFolderM_, crashFolderM_;
	/* this window's own folder of a project's work kept against a crash */
	std::filesystem::path recoveryDirOf(ce_project *p) const;
	/* the work kept for a crash, written now (quietly) or let go; `whole`
	 * writes the whole project into it whatever changed */
	void keepRecoveryOnMachine(bool whole = false);
	/* the whole project is written into the copy at the next one: the
	 * journal was started from the start, or the last whole one was not
	 * written (issue 746) */
	std::atomic<bool> fullCopyDueM_{true};
	void dropRecoveryOnMachine(const std::filesystem::path &dir);
	/* the work of each window of this project that ended, rebuilt as a copy
	 * among the backups: the newest copy's path and the time of its last
	 * work, the other copies one a line, or false for none */
	bool recoveredCopyOnMachine(ce_project *p, const std::string &projectPath, std::string &copy, std::string &upTo,
		std::string &crash, std::string &crashNote, std::string &others);
	/* one window's folder rebuilt so; false when it held nothing to offer,
	 * or could not be rebuilt (then notRebuilt says why, and it is kept) */
	struct RecoveredWork
	{
		std::string copy, upTo, crash, crashNote, notRebuilt;
		int64_t when = 0;
	};
	bool recoverFolderOnMachine(const std::filesystem::path &dir, int64_t writer, int64_t writerStarted, ce_project *p,
		const std::string &projectPath, RecoveredWork &out);
	Clock::time_point recoveryDue_{};
	/* the journal beside the snapshot (work.journal, as Chimera's): the
	 * engine writes every change to the movie into it as it is made, and the
	 * markers and branches follow as records of their own (Chimera's M, B
	 * and O). Opened, or written again from the start, by journalOnMachine;
	 * what the records last said, so that only a change is written. */
	void journalOnMachine();
	void journalMarksOnMachine();
	Clock::time_point journalRetryDue_{};
	uintmax_t journalImageBytes_ = 0;
	std::string journaledMarkers_, journaledOrder_;
	std::map<std::string, std::string> journaledBranches_;
	Connection recoveryWatch_, backupWatch_, crashWatch_;
	/* projectName follows the title, the file, the game and the core */
	std::vector<Connection> projectNameWatches_;
	std::string nameOfProject() const;
	PendingOpen pendingOpenM_;
	void publishProjectFilesOnMachine();
	/* where this machine found a project's files, kept in its cache folder
	 * (local-paths.json, as Chimera keeps them): read
	 * as hints, each checked by its hash; written once they are found */
	void applyLocalPathsOnMachine(ce_project *p);
	void rememberLocalPathsOnMachine();
	std::filesystem::path cacheDirOf(ce_project *p) const;
	/* the project's file, first in the recent projects */
	void addRecent(const std::string &given);
	/* a backup: written there, the project's own file and greenzone left as they are */
	/* true when written */
	bool saveProjectOnMachine(const std::string &path, bool backup = false, bool quiet = false);
	/* what the machine and the view models hold, put in the project for a
	 * save; with `work` false, all but the movie and the branches, which
	 * the copy kept against a crash then leaves out (issue 746) */
	void prepareProjectOnMachine(bool work = true);
	/* TAStudio's part of the project file (its "o": the Greenzone box's
	 * GreenzonePeriod, the piano roll's Columns, and what the view models
	 * keep there): read when a project opens, returning what gives the
	 * columns once the window has the machine's buttons; and put in the
	 * project for a save */
	std::function<void()> readTastudioPartOnMachine(ce_project *p);
	void writeTastudioPartOnMachine();
	/* what it last put there: for which project, the movie's change stamp
	 * (ce_session_movie_changes) and the branches' (branchesGenM_, one more
	 * for every new list of them) */
	const ce_project *preparedForM_ = nullptr;
	uint64_t preparedMovieM_ = 0, preparedBranchesM_ = 0, branchesGenM_ = 0;
	std::atomic<int64_t> projectFillsM_{0};
	std::atomic<int64_t> keptMachineUsM_{0}, keptWriteUsM_{0}, keptBytesM_{0}, keptJournalBytesM_{0}, keptCopiesM_{0};
	/* waits for the copy being kept against a crash, if one is being written */
	void finishRecoveryWriteOnMachine();
	std::future<void> recoveryWrite_;
	/* the UI's thread: the project saved to its own file (or the one
	 * given) and, to back it up, a backup named for it and the time */
	void saveTo(const std::string &path);
	std::string backupPathFor(const std::string &projectFile) const;
	/* the changes counted since the project was opened; the count a save
	 * covered, once it is written */
	uint64_t changeGen_ = 0;
	void savedAt(uint64_t gen);
	/* another project is open, or none; not the same one started again,
	 * whose changes not saved stay so */
	void projectSwitched();
	/* the UI's thread: the restart waiting for files had changes not saved */
	bool unsavedWaiting_ = false;
	void autosave();
	std::atomic<bool> unsavedM_{false}, pauseAtEndM_{false};
	/* the buttons recording may change (Chimera's "allow editing hidden
	 * columns" off): all, or only these; and the hidden ones a key or pad
	 * held still writes (issue 762) */
	std::atomic<bool> recordAllM_{true};
	SharedButtons recordShownM_, recordPressableM_;
	std::vector<bool> recordAxesM_, recordPressableAxesM_;
	std::atomic<bool> recordingModeM_{false};
	std::vector<int32_t> loggedAxes_;
	/* a frame's buttons as the engine reads and writes them, a byte each */
	std::vector<uint8_t> statesBuf_;
	Connection recordingWatch_;
	std::atomic<int64_t> rewindStepM_{1}, rewindStepFastM_{4}, autosaveMsM_{1800000}, crashCopyMsM_{60000};
	std::atomic<bool> keepPlayingAfterRewindM_{false};
	Clock::time_point autosaveDue_{};
	/* the last frame run was not the movie's end (pausing there is once) */
	bool doPauseM_ = false;
	Connection pauseWatch_, rewindWatch_, rewindFastWatch_, keepPlayingAfterRewindWatch_, autosaveWatch_, crashCopyWatch_;
	/* Chimera's state history check: from frame 0, at each frame the
	 * history holds, the machine saved, put back from the history and saved
	 * again, the two compared; the first that differ said, and written to
	 * `keepIn` when one is given */
	void checkHistoryOnMachine(const std::string &keepIn);
	void freeProjectOnMachine();
	/* what every open shares, once the session exists; `withOpen` runs on
	 * the window just before it says the machine is open, in the same turn */
	void adoptOnMachine(ce_session *s, const std::string &package, const std::string &label, bool inputsReplaced,
		std::function<void()> withOpen = {});
	void closeOnMachine();
	/* a frame run as the window runs it: drawn unless turbo or Display
	 * Nothing says not; its lag (1), or not (0), or below 0 when it failed */
	int32_t advanceOnMachine();
	/* the frame a seek that plays stops on, -1 for none */
	int64_t pauseOnFrameM_ = -1;
	/* the MCP server: started, a call handed to the window and not answered
	 * (the engine's id for it, 0 for none, and its tool), and the machine
	 * moving for one (where it set off, where it goes, how) */
	std::atomic<bool> mcpOnM_{false};
	uint64_t mcpBusyM_ = 0;
	std::string mcpBusyToolM_;
	McpHost mcpHost_;
	struct McpMove
	{
		uint64_t id = 0;
		int64_t start = 0, target = 0;
		enum Kind { Seek, Until, Pictures, Steps, Diff, Play } kind = Seek;
		std::deque<int64_t> pictures;
		/* search_steps: the steps left (frame, filter), how many are done, and their answers */
		std::deque<std::pair<int64_t, std::string>> steps;
		int32_t stepsDone = 0;
		std::string stepAnswers;
		/* diff_memory: its arguments, and frame_b once frame_a is done (-1 after) */
		std::string arguments;
		int64_t then = -1;
		/* seek with extend: the movie's length before the frames were added, -1 when none were */
		int64_t lengthBefore = -1;
		/* run_lua with frames: told how many were played, instead of an answer */
		std::function<void(int64_t)> played;
	};
	std::optional<McpMove> mcpMoveM_;
	/* playing for advance_until with Turbo seek on: as fast as it goes */
	bool mcpFastM_ = false;
	/* the frames a second last measured, for the status tool */
	double lastFpsM_ = 0;
	void mcpOnMachine();
	/* the call the window holds only reads, and nobody waits for it any more (issue 808) */
	bool mcpHeldLetGoOnMachine() const;
	/* the moving call's state: true when it is answered (or there is none) */
	bool mcpMoveOnMachine();
	void mcpAnswerOnMachine(uint64_t id, const std::string &text, bool isError);
	std::string mcpStatusOnMachine() const;
	/* TAStudio's seek: what greenzone holds at once, the rest played unless Turbo seek;
	 * playOn (issue 868): a rewind step made while the game plays resumes playing once landed */
	void seekAsAskedOnMachine(int64_t target, bool playOn = false);
	/* A long seek (issue 595). What a seek to `target` would cost now, with
	 * Turbo seek or played; a branch's movie parting from this one at
	 * `parts` keeps only the states up to there. Nothing for frame 0, the
	 * frame the machine is on, or a frame past the movie's end (a seek there
	 * lengthens the movie, an edit rather than a replay) */
	struct SeekPlan
	{
		int64_t target = -1, from = 0, frames = 0;
		double fps = 0, seconds = 0;
	};
	SeekPlan planSeekOnMachine(int64_t target, bool turbo, int64_t parts = -1) const;
	/* the window's seek: asked first when long, else as seekAsAskedOnMachine */
	void seekAskingOnMachine(int64_t target, bool playOn = false);
	/* the question waiting for the person: a seek's frame, or a branch's load
	 * (its `go`, run on the view's thread on a yes) */
	struct Asked
	{
		int64_t target = -1;
		bool playOn = false;
		std::function<void()> go;
	};
	std::optional<Asked> askedM_;
	void askOnMachine(Asked asked, const std::string &question, const SeekPlan &plan);
	/* the question let go unanswered (a new one, the machine closing) */
	void dropQuestionOnMachine();
	void answerOnMachine(bool go);
	/* The long seek under way: where it goes, how (in pieces, or played),
	 * and what puts everything back as it was when it is cancelled - the
	 * machine's state, in memory (owner, 2026-11-15: "memory only, if it
	 * fits, otherwise behave as before"), its frame and picture, whether it
	 * ran, the moves and rerecords counted, and for a branch's load the movie
	 * before it. `landed` runs on the machine's thread when it ends any way
	 * but cancelled (a branch's load said done), `cancelled` on the view's
	 * thread when it is. */
	struct LongSeek
	{
		int64_t target = -1, from = 0, startFrame = 0;
		bool turbo = true, wasRunning = false, resumeAfter = false;
		std::vector<uint8_t> state;
		Picture::Frame picture;
		uint64_t moves = 0, rerecords = 0;
		std::optional<std::string> movie;
		std::function<void()> landed, cancelled;
		/* what the dialog was last told: when, at which frame, the speed */
		Clock::time_point saidAt{};
		int64_t saidFrame = 0;
		double fps = 0;
		bool measured = false;
	};
	std::optional<LongSeek> longSeekM_;
	std::atomic<double> longSeekSecondsM_{kLongSeekSeconds};
	std::atomic<int64_t> longSeekMemoryM_{-1};
	Connection longSeekAskWatch_;
	/* the person said yes to a seek: asked again, then gone as a long seek */
	void longSeekOnMachine(int64_t target, bool playOn = false);
	/* the machine's state, copied into memory: false when it does not fit
	 * (it cannot be saved, or its copy cannot be had) */
	bool stateInMemoryOnMachine(std::vector<uint8_t> &out);
	/* what puts everything back, kept now; false when the state does not fit */
	bool keepStartOnMachine(LongSeek &ls);
	/* the long seek begins: from the state the plan sets off from, at once */
	void beginLongSeekOnMachine(LongSeek ls, const SeekPlan &plan);
	/* each pass of the machine's loop: the dialog told how far it is, or the
	 * seek's end seen (landed, or ended another way: a pause, an edit,
	 * another seek, the machine closing) */
	void longSeekWatchOnMachine();
	void endLongSeekOnMachine();
	void cancelLongSeekOnMachine();
	/* Stop here (issue 802): paused on the frame reached, with its picture;
	 * as Cancel while the replay has not got past where it set off */
	void stopLongSeekOnMachine();
	void sayLongSeekOnMachine(const LongSeek &ls, int64_t at);
	/* the window's long seek properties back to none */
	void clearLongSeek();
	/* a branch's load on the machine's thread; `cancelled` given: the
	 * person's, which may go as a long seek */
	/* A branch loaded by replaying, now on its frame with its movie, gets a state of this machine
	 * to load from next time (issue 614): its .state and .note are written over, as making the
	 * branch wrote them. Nothing when the machine is not on the branch's frame or the branch
	 * has no state name. */
	void offerBranchStatesOnMachine();
	bool branchLagOnMachine(int64_t frame) const;
	bool readBranchNoteOnMachine(const Branch &b, branch_state::Note &note);
	bool refreshBranchStateOnMachine(const Branch &b, const Picture::Frame &fallback, bool &lagOut);
	void loadBranchOnMachine(const Branch &b, const std::function<void(bool, bool, bool, std::string)> &done,
		const std::function<void()> &cancelled, bool playOn);
	/* after a branch's load with playOn (issue 786): on the branch's frame, a
	 * machine that was playing by itself plays on; elsewhere (a replay that
	 * stopped short) it stays paused */
	void playOnAfterBranchOnMachine(int64_t frame);
	/* machine playing by itself, not on its way to a frame or held by Frame Advance */
	bool playingByItselfOnMachine() const;
	/* play on from the frame the machine is on (issues 786, 868) */
	void resumePlayingOnMachine();
	/* where two movies part (ce_movie_log_divergent_point), -1 for nowhere */
	static int64_t partsAt(const std::string &now, const std::string &next);
	/* a turbo seek's frame when it began, to know whether it moved */
	int64_t turboStartAt_ = -1;
	/* the frame a seek that plays (Turbo seek off) goes to (-1 none): the
	 * frames the movie has are played as they are, recording or not, as
	 * Chimera's TAStudio plays them with recording off */
	int64_t playedSeekToM_ = -1;
	/* the frames that seek reaches past the movie's end are added from what
	 * is held, as playing adds them (issue 95; owner, 2026-12-01): false for
	 * a way back after an edit and a branch's load of its own movie */
	bool seekAuthorsM_ = false;
	/* Turbo seek's frames past the end: as fast as they go, only the last drawn */
	bool seekFastM_ = false;
	/* the seek that plays, from here to target, for the frames past the end */
	void extendOnMachine(int64_t target, bool fast);
	bool playedSeekOnMachine() const { return runningM_ && pauseOnFrameM_ >= 0 && pauseOnFrameM_ == playedSeekToM_; }
	/* The way back after an edit (issue 406), gone as a seek asked for goes
	 * so the machine's thread answers the window on the way: the target, no
	 * further than the movie's end. restoreToM_ is where it goes while it is
	 * under way (-1 none); restoredOnMachine is its landing, after which the
	 * edits that follow keep its frame. */
	void restoreOnMachine(int64_t target);
	int64_t restoreToM_ = -1;
	/* the edit found the machine running by itself: once back, it runs on (issue 454) */
	bool runOnAfterRestoreM_ = false;
	bool restoringOnMachine() const
	{
		return restoreToM_ >= 0 && ((runningM_ && pauseOnFrameM_ == restoreToM_) || turboSeekToM_ == restoreToM_);
	}
	void restoredOnMachine();
	/* the drives as last told to the window */
	std::string drivesSaidM_ = "[]";
	int64_t restoreSaidM_ = -1;
	void drivesOnMachine();
	std::atomic<bool> turboSeekM_{true};
	Connection turboSeekWatch_;
	/* one frame: `live` takes the keys and pads held and plays the sound
	 * (a replay does neither); `render` makes the picture. The lag result. */
	/* runs one frame; grow false: a frame past the movie's end is not
	 * played (the window took it out since the machine was sent there) */
	int32_t stepOnMachine(bool live, bool render, bool grow = true, bool seekPlayed = false);
	/* the machine stopped (a frame, or a core function, that died; `death`
	 * the core's reason, "" for a movie that could not be played): the
	 * window says so and asks what now, as Chimera's */
	void machineStoppedOnMachine(const char *death);
	/* puts the machine on a frame; past the movie's end the movie grows to
	 * it, unless grow is false (going back after an edit): then it stops at
	 * the end. drawn false: it lands by a seek of the engine's alone, so a
	 * state stored on the target is loaded and no frame is run */
	void seekOnMachine(int64_t target, bool grow = true, bool drawn = true);
	/* the machine was put on a frame without running the one before it;
	 * newPicture: the engine had that frame's picture kept, and shows it */
	void landedOnMachine(bool newPicture);
	void report(int64_t changedFirst, int64_t changedLast, int64_t appendedFrom, int64_t appendedTo, double fpsNow);
	void tick();

	InputLog &inputs_;
	std::vector<std::string> buttonNames_;
	std::vector<bool> buttonActive_;
	std::vector<int32_t> buttonPlayers_;
	std::vector<Axis> axes_;
	/* the package's "tastudioColumns": declared, and the controls it lists (issue 544) */
	bool shownDeclared_ = false;
	std::set<std::string> shownColumns_;
	std::string controllerName_, controllerPicture_, packagePath_;
	std::vector<ProjectFile> projectFiles_;
	class ProjectFileRows : public RowModel
	{
	public:
		explicit ProjectFileRows(SessionViewModel &vm) : vm_(vm) {}
		int64_t rowCount() const override { return static_cast<int64_t>(vm_.projectFiles_.size()); }
		int32_t columnCount() const override { return 6; }
		std::string columnName(int32_t column) const override;
		Value cell(int64_t row, int32_t column) const override;

	private:
		SessionViewModel &vm_;
	};
	ProjectFileRows projectFileRows_{*this};
	std::vector<std::string> defaultBindings_;
	std::string mnemonics_;
	std::vector<std::string> buttonHeaders_;
	Bindings bindings_;
	std::set<int32_t> unboundPlayers_;
	/* force: say it changed even when the players are the same (a machine opened: the columns are other ones) */
	void updateUnboundPlayers(bool force = false);
	Bindings autofireBindings_;
	std::vector<std::string> defaultAutofire_;
	std::vector<AnalogBind> analogBinds_, defaultAnalog_;
	/* the keys held, for the machine's thread */
	std::mutex keysHeldM_;
	std::vector<std::string> keysHeld_;
	std::map<std::string, bool> keysDown_;

	/* the machine's thread; everything below it is that thread's alone,
	 * except what is atomic or behind pendingM_ */
	std::thread thread_;
	std::mutex m_;
	std::condition_variable cv_;
	/* the machine's jobs in order; `waited` for one a thread waits on, which
	 * the machine's thread also does while it waits on the window, unless it
	 * is `betweenTurns`: one that replaces the scripts' turns waits until the
	 * script that waits on the window is done (one replaced while it ran was
	 * freed under it, and the scripts went while the machine was in one) */
	struct Job
	{
		bool waited;
		std::function<void()> run;
		bool betweenTurns = false;
		/* it may run while the core holds its frame (a core window's
		 * request): only it and the jobs a thread waits on run then */
		bool midFrame = false;
	};
	/* The core's own windows, on the machine's thread: those open, asked
	 * again after every frame and every wait while held; a request sent */
	std::vector<std::string> openWindowsM_;
	/* files kept for them (a log), given again after every frame to add to:
	 * window, then purpose: where, and its own name */
	std::map<std::string, std::map<std::string, std::pair<std::string, std::string>>> keptFilesM_;
	void refreshCoreWindowsOnMachine();
	std::string windowRequestOnMachine(const std::string &request);
	void submitMidFrame(std::function<void()> job);
	/* the core waits in its frame (issue 610): one job served, or the word
	 * to go on (a frame replayed, the machine closing) */
	static int32_t stopCalled(void *self);
	int32_t stopOnMachine();
	/* the frame being run is one played, which the core may hold (not one
	 * replayed by a seek); the hold shown; the word to go on at once */
	bool playingM_ = false, heldShownM_ = false;
	/* the frame the core windows were last asked at */
	int64_t windowsFrameM_ = -1;
	std::atomic<bool> endHoldM_{false};
	/* the window's thread: the core windows open, by id */
	std::map<std::string, std::weak_ptr<CoreWindowViewModel>> coreWindowsOpen_;
	std::deque<Job> jobs_;
	/* behind m_ too: the jobs the machine's thread waits on the window for */
	struct WindowJob
	{
		std::shared_ptr<bool> done;
		std::function<void()> run;
	};
	std::deque<WindowJob> windowJobs_;
	std::thread::id windowThread_ = std::this_thread::get_id(), machineThread_;
	/* the window's jobs, done on its thread (from the dispatcher, or while it waits) */
	void serveWindowJobs();
	/* job on the machine's thread, waited for */
	void waitOnMachine(const std::function<void()> &job, bool betweenTurns = false);
	std::function<void()> scriptsBeforeM_, scriptsAfterM_;
	std::function<bool()> scriptsWantedM_;
	std::function<bool(int64_t)> futureTurnM_;
	/* event.oninputpoll's: asked of the core while a script has one (it costs the core a call each read) */
	std::function<void()> inputPollTurnM_;
	std::atomic<bool> inputPollsWantedM_{false};
	static void inputPollCalled(void *ctx);
	void applyInputPollsOnMachine();
	/* the memory functions': what the core is asked to watch for them (kind,
	 * scope, address), asked again of a core opened again; on the machine's thread */
	MemoryTurn memoryTurnM_;
	std::set<std::tuple<int32_t, int32_t, uint64_t>> memoryWatchesM_;
	/* the places asked to be forgotten whose job has not run yet (under m_) */
	std::set<std::tuple<int32_t, int32_t, uint64_t>> removingMemoryWatches_;
	static int32_t memoryCalled(void *ctx, int32_t kind, int32_t scope, uint64_t address, uint64_t value, int32_t size, uint64_t *replacement);
	/* the scripts' userdata asked of them as a branch is made, and a branch
	 * loaded told to them (issue 534); on the machine's thread */
	std::function<std::string()> userdataTurnM_;
	std::function<void(const std::optional<std::string> &, const std::string &)> branchLoadedTurnM_;
	void applyMemoryWatchesOnMachine();
	/* a turbo seek going in pieces: where to (-1 none), and the next piece's size in frames */
	static constexpr int64_t kTurboPieceFrames = 60;
	int64_t turboSeekToM_ = -1, turboPiece_ = kTurboPieceFrames;
	/* where it started from and when, for what the seek is said to have run */
	int64_t turboFrom_ = 0;
	/* the game's file (a project's first), and its SHA-1 once asked */
	std::string romFileM_, romSha1_, romSha1For_;
	Clock::time_point turboBegan_{};
	void turboSeekPieceOnMachine();
	void endTurboSeekOnMachine();
	/* a seek stopped on the way lands where it is: one frame more run for its picture */
	void landHereOnMachine();
	std::atomic<int64_t> futureMaxM_{0};
	void showFutureOnMachine();
	/* the machine's last picture, to the window */
	void publishPictureOnMachine();
	/* Paused after a frame Turbo or unthrottled ran without drawing: that
	 * frame run again with its picture, the machine left as it was (issue
	 * 794). undrawnAt_ is the frame the machine stood on after such a frame,
	 * -1 when the picture shown is the frame's own or the machine has moved */
	void drawStoppedFrameOnMachine();
	/* the machine just stopped where it is: that frame drawn now, if it was
	 * not, before the stop is told to the window or a command behind it runs */
	void drawPausedFrameOnMachine();
	int64_t undrawnAt_ = -1;
	std::function<void()> scriptsIdleM_;
	Clock::time_point idleDue_{};
	std::atomic<bool> scriptsDuringTurboM_{true};
	std::atomic<bool> scriptRebootM_{false}, holdForScriptM_{false};
	/* the buttons the core was handed on the frame just run */
	SharedButtons playedM_;
	/* lent to an encode, from the asking until it is given back */
	std::atomic<bool> borrowedM_{false};
	bool scriptsNowOnMachine() const { return !turboM_.load() || scriptsDuringTurboM_.load(); }
	/* a turn of the scripts' runs now (one is not started inside another:
	 * a script's own call can move the machine) */
	bool inScriptTurnM_ = false;
	void scriptTurnOnMachine(const std::function<void()> &turn);

	bool quit_ = false;

	ce_session *s_ = nullptr;
	struct Hooks
	{
		int id;
		MachineJob frame, closing, memoryChanged;
	};
	std::vector<Hooks> hooksM_;
	std::atomic<int> nextHook_{1};
	void freeSessionOnMachine();
	ce_project *projectM_ = nullptr;
	std::string projectPathM_;
	/* the movie as the project's own file holds it: as opened, then as each
	 * save to that file wrote it (a backup is another file) */
	std::string savedLogM_;
	std::vector<int32_t> axesBuf_;
	std::vector<Marker> markersM_;
	std::vector<int64_t> runMarkersM_;
	std::atomic<bool> borrowStopM_{false};
	/* Lua's memorysavestate: the core's own state, kept in memory by an id,
	 * with the frame it was on */
	struct MemoryState
	{
		std::vector<uint8_t> bytes;
		int64_t frame = 0;
	};
	std::map<std::string, MemoryState> memoryStatesM_;
	uint64_t memoryStateCount_ = 0;
	std::atomic<int64_t> borrowFramesM_{0};
	int64_t borrowCount_ = 0;
	/* an encode that starts on frame 0 powers the machine on again (issue 639):
	 * the machine closed, without telling the window, and opened from the
	 * project as it is in memory. The flags are those it was last opened with
	 * (a core or file that differs from the project's, accepted by the person).
	 * Both on the machine's thread; false, with why, when the machine did not
	 * open (s_ is then null) */
	uint32_t openFlagsM_ = 0;
	void closeEngineOnMachine();
	bool openEngineAgainOnMachine(const std::string &movieText, uint64_t rerecords, std::string &why);
	PackageFinder findPackageM_;
	FolderFinder firmwareFoldersM_;
	std::map<std::string, std::string> runFirmwareM_;
	/* Close without saving after the core stopped: the work kept against a
	 * crash stays, to be offered at the next open */
	bool keepWorkM_ = false;
	struct Firmware
	{
		std::vector<std::string> ids;
		std::vector<std::vector<uint8_t>> data;
		std::string pins; /* {"id","sha1"} of what was found, as a project records it */
	};
	/* firmware a project needs that was not found when it opened: what it
	 * must be (the project's pin, else the package's hash; a game core takes
	 * a file of the person's own where the project pins none), and the file
	 * located for it (issue 397) */
	struct MissingFirmware
	{
		std::string core, id, display, pinned, declared;
		std::vector<std::string> accepted; /* every hash the entry accepts, `declared` first */
		json::Json decl;
		bool gameCore = false;
		std::string path, sha1;
	};
	/* the firmware a machine needs, found: the package's and, for a package
	 * whose games have their own ("gameFirmware"), what the core says this
	 * game needs - asked again at every open, with the game (`game`, a path)
	 * and its other files ({name, path}), as Chimera asks. False with why
	 * when some is missing, and what is missing in `missing` */
	bool firmwareOnMachine(const std::string &package, const std::string &slots, const std::string &settings,
		const std::string &pins, const std::string &game, const std::vector<std::pair<std::string, std::string>> &files,
		Firmware &out, std::string &why, std::vector<MissingFirmware> *missing = nullptr);
	/* the waiting project's missing firmware, and the files located for it
	 * by id (used as given at the next try, let go when the open ends) */
	std::vector<MissingFirmware> missingFirmwareM_;
	std::map<std::string, std::string> locatedFirmwareM_;
	/* a file for a missing firmware: "" when it is taken, else why not */
	std::string locateFirmwareOnMachine(MissingFirmware &m, const std::string &path);
	FirmwareKeeper keepFirmware_;
	std::vector<Branch> branchesM_;
	std::string cacheFolderM_;
	Connection cacheFolderWatch_;
	std::string packageSha1M_;
	/* its waterbox.config "version", read with the SHA-1 when the machine opened */
	std::string packageVersionM_;
	/* and its waterbox.config, for the machine id (ce_project_machine_id) */
	std::string packageConfigM_;
	void readPackageOnMachine(const std::string &package);
	void pinRunningPackageOnMachine(ce_project *p);
	/* the mark that a project's session is running, removed when it ends */
	std::filesystem::path runningMarkM_;
	/* the machine died in this session: what it stored is not kept */
	bool diedM_ = false;

	void pinMarkersOnMachine();
	/* frames run since the machine opened: the engine counts only the
	 * frames of a movie it plays, and this plays frames by hand */
	int64_t frameM_ = 0;
	int64_t greenEndM_ = 0;
	/* the frame just run was a lag frame (the machine's thread) */
	bool lastLagM_ = false;
	std::atomic<int64_t> speedM_{100}, volumeM_{100}, fastSpeedM_{400}, fastDrawM_{3};
	std::atomic<bool> soundNormalOnM_{true}, soundFastOnM_{true}, muteAdvanceM_{true}, steppingM_{false};
	std::atomic<bool> recordingM_{false};
	std::atomic<bool> markerFramesM_{true};
	std::atomic<int64_t> fastVolumeM_{50}, budgetMbM_{4096}, nearStrideM_{4}, pictureSettleM_{3};
	/* a project's own budgets, from budgets.json in its cache folder: 0 for none */
	void readBudgetsOnMachine(ce_project *p, int64_t &memoryMb, int64_t &nearStride) const;
	/* the open project's windows.json (issue 587): read when it opens, written
	 * or removed as its windows or its switch change. The machine's thread */
	void readWindowsOnMachine();
	void writeWindowsOnMachine(bool reopen, const std::string &layout);
	/* the tool windows open now, as windowsNow last gave them (window's thread) */
	std::string windowsNow_;
	/* the budgets applied to the machine open: making its history when opening, else changing it (issue 543) */
	void applyBudgetsOnMachine(ce_session *s, bool opening);
	Connection budgetWatch_, strideWatch_, settleWatch_, markerFramesWatch_;
	std::string soundDeviceM_, compileRootM_;
	/* the lines the core traced since the last drain, to the sink */
	/* the compile cache folder for the session about to open: the engine's
	 * (ce_cache_dir) is the whole process's, so it is set before each open */
	void compileCacheOnMachine(const std::string &package, const std::string &gamePath, const std::string &knownSha1);
	Connection compileRootWatch_;
	int64_t soundBufferMsM_ = 100;
	/* the sound opened again on the device and buffer asked for; the devices said */
	void reopenSoundOnMachine();
	Connection soundDeviceWatch_, soundBufferWatch_, soundNormalWatch_, soundFastWatch_, muteAdvanceWatch_, fastVolumeWatch_;
	/* the sound settings as the Sound window found them when it opened, put
	 * back unless it is closed by OK (issue 813) */
	struct HeldSound
	{
		bool on = true, muteAdvance = true, normalOn = true, fastOn = true;
		int64_t volume = 100, fastVolume = 50, bufferMs = 100;
		std::string device;
	};
	HeldSound heldSound_;
	bool holdingSound_ = false;
	Connection fastSpeedWatch_, fastDrawWatch_;
	/* frames run fast since the last one drawn (fastDrawOneIn) */
	int64_t fastUndrawn_ = 0;
	std::atomic<bool> unthrottledM_{false}, soundOnM_{true}, turboM_{false}, skipLagM_{false}, displayNothingM_{false},
		padsHeardM_{true};
	bool turboHeld_ = false;
	Connection skipLagWatch_, displayNothingWatch_, backgroundWatch_, activeWatch_, padLayoutsWatch_, padSwappedWatch_;
	Connection speedWatch_, unthrottledWatch_, soundOnWatch_, volumeWatch_, throttleWatch_;
	/* a Lua script's speed in effect (issue 775): the script that set it,
	 * -1 for none; and a speed being set for a script, not by the person */
	int64_t scriptSpeedBy_ = -1;
	bool settingScriptSpeed_ = false;
	Connection ownSpeedWatch_;
	/* 0 clock, 1 audio, 2 vsync, 3 none */
	std::atomic<int> throttleM_{0};
	std::atomic<uint64_t> vsyncTicks_{0};
	uint64_t vsyncSeen_ = 0;
	/* Where an edit sends the machine back to, as Chimera's TAStudio does: the
	 * frame it was on at the first edit, kept through the edits that follow
	 * until the machine is moved some other way (-1: none). movesM_ counts
	 * the machine's moves; restoredMovesM_ and restoredAtM_ say how many there
	 * had been, and where it was, when the last edit had moved it. */
	int64_t restoreFrameM_ = -1, restoredAtM_ = -1;
	/* the frame a run of edits goes back to once its last edit has come, -1 for none (issue 689) */
	int64_t pendingRestoreM_ = -1;
	/* where the last wheel seek was going (wheelSeek) */
	int64_t wheelTarget_ = -1;
	uint64_t movesM_ = 0, restoredMovesM_ = 0;
	/* edits the window has made (counted on its thread as each is sent), and
	 * the count the edit job now running was sent at: more since means a
	 * later edit's job is on its way */
	std::atomic<uint64_t> editsSent_{0};
	ProjectAnswers lastAnswers_;
	/* the hidden columns and the piano roll's columns, in Chimera's shape
	 * (written when the project had none of its own), for the machine's thread */
	std::vector<std::string> hiddenColumnsM_;
	std::map<std::string, std::string> tastudioMembersM_;
	std::vector<std::string> autoHeldColumnsM_;
	/* the Auto-hold columns' patterns, and where each is */
	std::vector<ColumnPattern> columnPatternsM_;
	/* the frames the piano roll shows, and the states among them */
	std::atomic<int64_t> watchFirstM_{0}, watchCountM_{0};
	int64_t pendingStatedFrom_ = 0;
	std::vector<uint8_t> pendingStated_;
	bool statedFresh_ = false;
	int64_t statedFrom_ = 0;
	std::vector<uint8_t> stated_;
	std::vector<size_t> columnAtM_;
	std::string freshColumnsM_;
	/* the defaults, sent once a machine's controls are known */
	void loadDefaultColumns();
	/* what the counters over the picture last worked out, so a frame run
	 * costs a frame's work: the last frame with input (for a movie of this
	 * length), and the lag frames counted up to a frame */
	void updateOverlay(int64_t frame);
	int64_t lastInputFor_ = -1, lastInput_ = 0, lags_ = 0;
	/* the frames that changed since the last frame with input was worked
	 * out, first to last, -1 for none: an edit (to the end: frames put in or
	 * taken out move the rest), a frame recorded, a frame run */
	int64_t inputsFrom_ = -1, inputsThrough_ = -1;
	void inputsChangedFrom(int64_t first, int64_t last)
	{
		inputsFrom_ = inputsFrom_ < 0 ? first : std::min(inputsFrom_, first);
		inputsThrough_ = std::max(inputsThrough_, last);
	}
	/* the last frame from first to last with input, -1 for none */
	int64_t lastInputIn(int64_t first, int64_t last) const;
	mutable int64_t lastInputLooks_ = 0;
	/* what a script's emu.setlagcount added to the count, from which frame */
	int64_t lagOffset_ = 0, lagOffsetFrom_ = INT64_MAX;
	bool fastHeld_ = false, rewindHeld_ = false;
	/* the session a seek can be stopped on from the window's thread (stopSeek) */
	std::mutex seekStopLock_;
	ce_session *seekStopS_ = nullptr;
	void stopSeek();
	std::vector<Connection> overlayWatches_;
	uint64_t editRunningM_ = 0;
	bool runningM_ = false;
	/* what a held key is doing (the machine's thread) */
	enum class Hold { None, Advance, Rewind };
	Hold holdM_ = Hold::None;
	Clock::time_point holdSince_{};
	bool holdRunning_ = false, fastM_ = false;
	/* Keep playing after rewinding (issue 868): whether releasing Rewind or
	 * landing a rewind step/wheel-up seek resumes playing */
	bool rewindResumeM_ = false, resumeAfterSeekM_ = false;
	Clock::time_point due_{};
	Clock::duration period_ = std::chrono::microseconds(16667);
	int64_t fpsFrames_ = 0;
	Clock::time_point fpsSince_{};
	std::string package_;
	/* gamepads are read on this thread, just before each frame */
	std::unique_ptr<Gamepads> padsM_;
	/* catching a pad input: when to look next, and what was held already */
	bool catchingM_ = false;
	/* catching an axis: where each was, and how far each has moved since */
	bool catchingAxisM_ = false;
	std::vector<std::pair<std::string, int>> catchAxesFromM_;
	std::map<std::string, int> catchMovedM_;
	/* the pointer over the picture, -10000..10000 each way (WMouse X, WMouse Y) */
	std::atomic<int> pointerXM_{0}, pointerYM_{0};
	/* how far the pointer moved since the last frame read it (Chimera's RMouse X and Y) */
	std::atomic<int> movedXM_{0}, movedYM_{0};
	/* the wheel's notches not yet pressed (WMouse WheelUp, WheelDown), whether the last frame
	 * pressed one, and what is short of a notch (the window's) */
	static constexpr const char *kWheelUp = "WMouse WheelUp", *kWheelDown = "WMouse WheelDown";
	static constexpr int kWheelWaiting = 35;
	std::atomic<int> wheelUpM_{0}, wheelDownM_{0};
	bool wheelUpOnM_ = false, wheelDownOnM_ = false;
	int64_t wheelRest_ = 0;
	/* how hard that movement pushes, in percent */
	std::atomic<int> mouseSensitivityM_{100};
	Clock::time_point catchDue_{};
	std::vector<std::string> catchHeldM_;
	void catchPollOnMachine();
	/* padFaces, told when the pads open now print other faces */
	void padFacesOnMachine();
	Bindings bindingsM_;
	Bindings autofireBindingsM_;
	std::vector<AnalogBind> analogBindsM_;
	std::vector<Axis> axesM_;
	std::vector<std::string> buttonNamesM_;
	Buttons autofireWasM_;
	/* the frame each button's autofire key went down, by its place */
	std::vector<int64_t> autofireStartM_;
	std::vector<std::pair<std::string, int>> padAxes_, padAxesCopy_;
	/* the keys and pad inputs held this frame */
	std::vector<std::string> keysThisFrameM_;
	Connection periodWatch_;
	std::atomic<int64_t> periodM_{1};
	std::vector<std::string> padHeld_;
	/* the pad inputs held that the machine's buttons take (not those Key Priority gives a hotkey) */
	std::vector<std::string> padForMachine_;
	mutable std::mutex padHeldCopyM_;
	std::vector<std::string> padHeldCopy_;
	size_t padCount_ = 0;
	std::string padFacesM_, padModelsM_;
	/* padLayouts read, for the machine's thread */
	std::mutex padLayoutsLock_;
	std::map<std::string, std::string> padLayoutsCopy_;
	std::set<std::string> padSwappedCopy_;
	/* the hotkeys' keys and Key Priority (setPadHotkeys), and whether any key is a gamepad's */
	std::mutex padHotkeysLock_;
	std::set<std::string> padHotkeyKeys_;
	int64_t padPriority_ = 0;
	std::atomic<bool> padHotkeysOnM_{false};
	/* performanceCores, for the machine's thread; and asked of the system there */
	std::atomic<bool> performanceCoresM_{true};
	Connection performanceCoresWatch_;
	void performanceCoresOnMachine();
	/* a window showing bindings is open (watchPads): the pads looked at with no game running */
	std::atomic<bool> padWatchM_{false};
	/* how many such windows are open (the window's thread) */
	int padWatchers_ = 0;
	/* the inputs whose press went to the hotkeys, and when the pads are looked
	 * at next for them while no frame is run (sixty times a second) */
	std::set<std::string> padSentM_;
	Clock::time_point padDue_{};
	/* the pads held, their hotkeys' presses and lets-go sent; what is left to the machine */
	std::vector<std::string> padHotkeysOnMachine(const std::vector<std::string> &held);
	std::unique_ptr<Sound> soundM_;

	SharedButtons held_;
	/* buttons a script holds for the next frame run (Lua's joypad.set), let go after it */
	SharedButtons scriptHeld_;
	/* what a script let go for the next frame (joypad.set with false) */
	SharedButtons scriptReleased_;
	/* a script's analog values: for the next frame (joypad.setaxis), and held
	 * until let go (joypad.setanalog), by the control's place */
	std::mutex scriptAxesM_;
	std::map<size_t, int32_t> scriptAxesOnce_, scriptAxesHeld_;
	/* the sticky buttons, a bit each, and which arming is on (1 hold, 2 fire) */
	SharedButtons autoholdMask_, autofireMask_;
	std::atomic<int> armed_{0};
	std::atomic<int64_t> fireOnM_{1}, fireOffM_{1};
	std::atomic<bool> fireSkipsLagM_{true};
	/* each firing button's place in its pattern, and the pads' buttons held
	 * at the last frame (a pad's press arms a toggle too) - the machine's */
	std::vector<int64_t> fireAtM_;
	Buttons padWasM_;
	void toggleSticky(const Buttons &pressed);
	void stickyChanged();
	std::vector<Connection> stickyWatches_;

	/* what the next tick on the view's thread reports */
	std::mutex pendingM_;
	bool tickPosted_ = false;
	int64_t pendingFrame_ = 0;
	double pendingFps_ = -1;
	/* the average speed: the engine's count, what the loop's last pass did */
	ce_average_fps *averageM_ = nullptr;
	Clock::time_point passAt_{};
	bool pausedSincePassM_ = true;
	/* the average speed shown and the one waiting to be shown, gone (the UI thread) */
	void forgetAverage();
	void passOnMachine(int64_t frames, bool stepping, bool goingBack);
	double pendingAverage_ = 0;
	std::atomic<bool> averageResetM_{false};
	/* the game's timer, read with each report when shown */
	std::atomic<bool> showGameTimeM_{false};
	/* the length of the frame the machine ran last, in picoseconds: a frame
	 * not run since the machine opened is counted as this long */
	std::atomic<int64_t> frameLengthM_{0};
	bool gameTimerM_ = false;
	/* the game's timer after each frame the machine ran (kNoGameTime where it
	 * has not been since), forgotten past an edit as the stored states are:
	 * what the project's GameTime headers are written from */
	static constexpr int64_t kNoGameTime = INT64_MIN;
	std::vector<int64_t> gameTimeLogM_;
	void forgetGameTimeAfterOnMachine(int64_t frame);
	void gameTimeHeadersOnMachine(ce_project *p, int64_t length);
	int64_t pendingGameMs_ = -1;
	int64_t pendingQueued_ = 0, pendingDropped_ = 0;
	int64_t pendingGreenEnd_ = 0, pendingStates_ = 0, pendingRerecords_ = 0;
	uint64_t pendingBudgetNow_ = 0, pendingBudgetSet_ = 0;
	int64_t changedFirst_ = -1, changedLast_ = -1;
	int64_t appendedFirst_ = -1, appendedLast_ = -1;
	std::vector<RecordedFrame> recordedM_;
	/* the freezes: the window's list, and the machine's copy with the game they belong to */
	std::vector<Freeze> freezes_, freezesM_;
	std::string freezeGameM_;
	void freezesUpdated();
	void syncFreezes();
	/* the engine given the list again; those it refuses are left out */
	std::vector<Freeze> syncFreezesOnMachine(const std::vector<Freeze> &list);
	/* the engine's freezes, read back into the window's list (the MCP server changed them) */
	void readFreezesOnMachine();
	int32_t addFreezeOnMachine(const Freeze &f);
	/* a new machine: the freezes stay for the same game, else go */
	void carryFreezesOnMachine(const std::string &game);
};

} // namespace chimera::vm
