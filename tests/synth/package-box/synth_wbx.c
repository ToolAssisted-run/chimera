/* synth.wbx - the waterboxed flavor (c) of the Synth machine.
 *
 * The machine itself is the SAME reference implementation as flavors (a)/(b):
 * native/synthcore.c, compiled unchanged for the guest. This file is only the
 * thin waterbox ABI layer over it. The whole machine state lives in guest
 * memory, so the miniBox host savestates it automatically - there is no
 * explicit serialize/deserialize here, unlike the native runner.
 * That is the point of the waterbox flavor: reproducibility by construction.
 *
 * The rom arrives as a mounted file "rom" (read at Init, per the side-effect
 * rule - all data through the host interface, never a host path).
 */
#include <emulibc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#include <sched.h>

#include <waterbox_settings.h>  /* miniBox guest kit: read the host settings channel */
#include <waterbox_slots.h>     /* the project's slots, by their names */

/* synthcore.c public API (see tests/synth/SPEC.md). */
typedef struct synth synth_t;
extern synth_t *synth_create(const uint8_t *rom, uint32_t romSize);
extern void synth_reset(synth_t *s);
extern void synth_frame(synth_t *s, uint8_t pad);
extern uint8_t *synth_get_ram(synth_t *s);
extern const uint8_t *synth_get_framebuffer(synth_t *s);
extern const int16_t *synth_get_audio(synth_t *s);
extern uint8_t synth_input_was_read(synth_t *s);
extern void synth_get_video_bgra(synth_t *s, uint32_t *out);  /* palette-resolved 128x120 BGRA */
extern int32_t *synth_get_registers(synth_t *s);
extern uint32_t synth_get_frame_counter(synth_t *s);
extern void (*synth_on_step)(uint32_t pc, const uint8_t *insn, const int32_t *r);
extern uint32_t (*synth_on_access)(int write, uint32_t addr, uint32_t value, int size);

#define FB_W 128
#define FB_H 120

static synth_t *g_synth;
/* The picture handed out (GetVideoBgra), written whole on every frame drawn:
 * in no state. In a state, one stored on a frame run without drawing (a Turbo
 * seek's) held the last picture drawn before it, and one stored while playing
 * the frame's own, so the two were not the same bytes and the state history
 * check failed on the first (2026-12-10). */
ECL_INVISIBLE static uint32_t g_video[FB_W * FB_H];

/* Reads the whole mounted "rom" file into a buffer (caller frees). */
static uint8_t *read_rom(uint32_t *out_len) {
	FILE *f = fopen("rom", "rb");
	if (!f) return 0;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *buf = (uint8_t *)malloc(n > 0 ? (size_t)n : 1);
	if (fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); fclose(f); return 0; }
	fclose(f);
	*out_len = (uint32_t)n;
	return buf;
}

/* A page no tool may disturb (leg E:tools:core-not-run). The core makes it
 * no-access the way RPCS3's texture cache watches memory, and its fault
 * handler counts every access that reaches it, opens the page, and the next
 * frame closes it again. The engine's tools read a domain through miniBox's
 * read view, which never reaches the handler: before that, a tool's read
 * between frames ran the handler on the tool's thread, and a handler that
 * writes memory (RPCS3's writes the picture back) changed the machine
 * (engine analysis, 2026-10-18). The page holds byte i = i * 7 + 3; the count
 * is in the Mailbox. Both are in every state, as RPCS3's memory is. */
static uint8_t *g_watchedPage;
static uint32_t g_handlerRuns;
static int g_watchedOpen;

/* A host whose pages are larger than the machine's 4 KiB (Apple silicon's are
 * 16 KiB) cannot give a core the faults this handler waits for, and refuses a
 * core that exports it (MACHINE-SPEC, guest fault forwarding). For that Mac
 * the core is built with SYNTH_NO_GUEST_FAULT_HANDLER: no handler, and the
 * page left readable, so everything else the core does is tested there. */
#ifndef SYNTH_NO_GUEST_FAULT_HANDLER
ECL_EXPORT int GuestFaultHandler(uint64_t addr, uint64_t is_write)
{
	(void)is_write;
	if (g_watchedPage == 0 || addr < (uintptr_t)g_watchedPage || addr >= (uintptr_t)g_watchedPage + 4096) return 0;
	g_handlerRuns++;
	g_watchedOpen = 1;
	return mprotect(g_watchedPage, 4096, PROT_READ) == 0;
}
#endif

static volatile uint64_t g_spun;
static uint32_t g_spinFrame;   /* SPINFRAME: the frame that never ends, or 0 */

/* The compile cache's bridge, handed over when the frontend keeps a cache
 * (SetCacheBridge). A rom ending in CACHEWORK spends its third frame only
 * asking it for an object it never stored, and yielding: work the frontend
 * does for the core, which its watchdog must count as the core working, not
 * stuck (2026-10-19). */
typedef ECL_ENTRY uint64_t (*cache_bridge_fn)(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e);
static cache_bridge_fn g_cache;
static uint32_t g_cacheWorkFrame;

/* A rom ending in SLOWFIRST makes the first frame after starting, and the
 * first after every state load, long: half a second or so in the core's own
 * code, with no system call, as RPCS3's first frame is while it analyses and
 * compiles a game. The watchdog gives those frames the start's time, not a
 * frame's (2026-10-21, issue 332). Invisible: the flag is in no state. */
static int g_slowFirst;
ECL_INVISIBLE static int g_slowNext;
static void slow_first(void) {
	if (!g_slowNext) return;
	g_slowNext = 0;
	fprintf(stderr, "synth: a long first frame\n");
	for (uint32_t i = 0; i < (1u << 31); i++) g_spun++;
}
/* A rom ending in STOPONCE: the frame the session stops partway, and what it
 * left behind (chimera#330). In frame 5 the core scribbles over the
 * machine's RAM and leaves a block of its heap allocated and written, then
 * loops in its own code until the session's watchdog stops it - the first
 * time only (invisible: no state remembers it). Every frame also allocates
 * and frees a block whose size changes, so the heap's own bookkeeping is in
 * every state. A machine put back on an earlier stored frame must carry none
 * of the dead frame's writes: played on, it ends on the goldens. */
static uint32_t g_framesRun;           /* defined with StateSaving, below */
static int g_stopOnce;
/* CLOCKTEST: the second the machine's clock reads is kept in the last eight
 * bytes of RAM, at start-up and after every frame, for the witness to read: a
 * project's start for the clock reaches the machine (issue 366) */
static int g_clockTest;
/* and the second it read while the core started, in a static constructor,
 * before any export runs, as a game's start-up code may: kept in the eight
 * bytes before (2026-12-15, the start given as the machine is made) */
static uint64_t g_clockAtStart;
__attribute__((constructor)) static void clock_at_start(void)
{
	struct timespec ts;
	timespec_get(&ts, TIME_UTC);
	g_clockAtStart = (uint64_t)ts.tv_sec;
}
static void clock_test(void)
{
	if (!g_clockTest) return;
	struct timespec ts;
	timespec_get(&ts, TIME_UTC);   /* C11's: this file is built -std=c11, which hides clock_gettime */
	uint64_t seconds = (uint64_t)ts.tv_sec;
	memcpy(synth_get_ram(g_synth) + 4088, &seconds, 8);
	memcpy(synth_get_ram(g_synth) + 4080, &g_clockAtStart, 8);
}
ECL_INVISIBLE static int g_stoppedOnce;
static void *g_leftBehind;
static void heap_churn(void) {
	if (!g_stopOnce) return;
	size_t n = 100 + (g_framesRun % 50) * 64;
	uint8_t *q = malloc(n);
	if (q) { memset(q, (int)g_framesRun, n); free(q); }
}
static void stop_once(void) {
	if (!g_stopOnce || g_stoppedOnce || g_framesRun != 5) return;
	g_stoppedOnce = 1;
	memset(synth_get_ram(g_synth), 0xA5, 4096);
	g_leftBehind = malloc(65536);
	if (g_leftBehind) memset(g_leftBehind, 0x5A, 65536);
	fprintf(stderr, "synth: frame 5 scribbled and stuck on purpose\n");
	for (;;) g_spun++;
}
ECL_EXPORT void SetCacheBridge(uint64_t fn) { g_cache = (cache_bridge_fn)(uintptr_t)fn; }
/* --- the GPU bridge, taken and never used ---
 * Offered the bridge (a project whose renderer setting ends in "-hw", on a
 * computer that gives Chimera a GL context), the synth takes it, so the
 * session is one a GPU drew, and it goes on drawing in software. For the
 * tests of what Chimera does with such a session: its greenzone is not kept
 * when the project closes unless the package says its states outlive it. */
ECL_INVISIBLE static uint64_t g_gpuBridge;
ECL_EXPORT void SetGpuBridge(uint64_t dispatch) { g_gpuBridge = dispatch; }
static void cache_work(void) {
	static const char name[] = "synth/never-stored";
	struct { uint64_t name, name_len, dst, cap; } fetch = { (uintptr_t)name, sizeof name - 1, 0, 0 };
	for (uint32_t i = 0; i < 1000000; i++) {
		if (g_cache) g_cache(1 /* CACHE_OP_FETCH */, (uintptr_t)&fetch, 0, 0, 0, 0);
		sched_yield();
	}
}

/* A compile session (a New Project window's compile step, engine.h
 * ce_precompile_request): the synthetic game has six "modules", each eight
 * bytes made from the game's own bytes and the module's number; a session
 * stores, one a frame, those whose number modulo its count is its index, and
 * never runs the game */
#define SYNTH_MODULES 6
static int32_t g_preCount, g_preNext;
static uint32_t g_preDone;
static uint64_t g_romSum;
ECL_EXPORT void SetPrecompile(int32_t index, int32_t count, int32_t firmwareToo)
{
	(void)firmwareToo;
	g_preCount = count;
	g_preNext = index;
}
ECL_EXPORT int32_t IsPrecompileDone(void) { return g_preCount > 0 && g_preNext >= SYNTH_MODULES; }
ECL_EXPORT uint32_t GetPrecompileDone(void) { return g_preDone; }
ECL_EXPORT uint32_t GetPrecompileTotal(void) { return SYNTH_MODULES; }
static void precompile_step(void)
{
	if (g_preNext >= SYNTH_MODULES) return;
	char name[32];
	snprintf(name, sizeof name, "synth/module%d.bin", (int)g_preNext);
	uint64_t bytes = g_romSum ^ (0x9E3779B97F4A7C15ull * (uint64_t)(g_preNext + 1));
	struct { uint64_t name, name_len, data, size; } store = { (uintptr_t)name, strlen(name), (uintptr_t)&bytes, sizeof bytes };
	if (g_cache) g_cache(2 /* CACHE_OP_STORE */, (uintptr_t)&store, 0, 0, 0, 0);
	g_preDone++;
	g_preNext += g_preCount;
}

static int moving(void); /* the movingProperties setting, read once here */
static void memory_stepped(uint32_t pc); /* calls at memory, below */
/* The trace group (a trace logger): a line for each instruction run while
 * tracing is on - where, its bytes, then the registers after a tab - kept in
 * a buffer the host drains each frame. Invisible: the buffer and the flag are
 * in no state, and the engine says again after a load whether to trace. */
#define TRACE_BYTES (1 << 20)
ECL_INVISIBLE static char g_trace[TRACE_BYTES];
ECL_INVISIBLE static int32_t g_traceUsed, g_traceLines, g_traceOverflow, g_traceOn;
static void traced(uint32_t pc, const uint8_t *insn, const int32_t *r)
{
	memory_stepped(pc);
	if (!g_traceOn) return;
	char line[192];
	const uint32_t imm = (uint32_t)insn[4] | ((uint32_t)insn[5] << 8) | ((uint32_t)insn[6] << 16) | ((uint32_t)insn[7] << 24);
	int n = snprintf(line, sizeof line, "%04X: %02X %d %d %d %08X\tR0:%08X R1:%08X R2:%08X R3:%08X R4:%08X R5:%08X R6:%08X R7:%08X",
		(unsigned)pc, insn[0], insn[1] & 7, insn[2] & 7, insn[3] & 7, (unsigned)imm, (unsigned)r[0], (unsigned)r[1], (unsigned)r[2],
		(unsigned)r[3], (unsigned)r[4], (unsigned)r[5], (unsigned)r[6], (unsigned)r[7]);
	if (n < 0 || n >= (int)sizeof line) return;
	if (g_traceUsed + n + 1 > TRACE_BYTES)
	{
		g_traceOverflow = 1;
		return;
	}
	memcpy(g_trace + g_traceUsed, line, (size_t)n + 1);
	g_traceUsed += n + 1;
	g_traceLines++;
}
ECL_EXPORT void TraceSetEnabled(int32_t on) { g_traceOn = on != 0; }
ECL_EXPORT int32_t TraceGetLineCount(void) { return g_traceLines; }
ECL_EXPORT const char *TraceGetBuffer(void) { return g_trace; }
ECL_EXPORT int32_t TraceGetOverflow(void) { return g_traceOverflow; }
ECL_EXPORT int32_t TraceGetUsedBytes(void) { return g_traceUsed; }
ECL_EXPORT void TraceClear(void) { g_traceUsed = g_traceLines = g_traceOverflow = 0; }
ECL_EXPORT const char *TraceGetHeader(void) { return "Where: opcode a b c immediate\tthe registers"; }

/* Why Init refused, for GetLoadError: a key of languages/en.json, each of its
 * arguments after a TEXT_ARG (docs/translations.md). TEXT_ARG is a string of
 * its own so the byte after it is never read as more of its hex. */
#define TEXT_ARG "\x1f"
static char g_loadError[256];
ECL_EXPORT const char *GetLoadError(void) { return g_loadError; }

static void add_windows(void); /* the core's own window, below */
/* the note the save data exports (notes.txt): its own, or the one a project gave it */
static char g_note[256] = "gridWalker was here\n";
static size_t g_noteLen = sizeof "gridWalker was here\n" - 1;
static int32_t g_saveCount = 2;
static int g_noteBroken; /* the note served no further than its first window */
static void add_functions(void); /* its own Lua functions, below */
ECL_EXPORT int Init(void) {
	add_windows();
	add_functions();
	g_loadError[0] = 0;
	/* A package that declares the setting startTrouble (the view models'
	 * tests make one; the synthetic core's own package does not) starts
	 * badly with it: 1 refused, 2 stopped on purpose, 3 never coming back,
	 * for settings that do not start (user-decided, 2026-12-02). */
	switch (wbx_setting_long("startTrouble", 0)) {
	case 1:
		snprintf(g_loadError, sizeof g_loadError, "the core refuses to start with startTrouble 1");
		return 0;
	case 2:
		fprintf(stderr, "synth: dying in Init on purpose (startTrouble 2)\n");
		abort();
	case 3:
		for (;;) g_spun++;
	default:
		break;
	}
	/* A game's own firmware (SuggestSettings answers it, with the game's own
	 * setting that calls for it): with that setting on, the game does not
	 * start unless the file is mounted under its id. */
	char logo[8];
	if (wbx_setting_str("gameLogo", logo, (int)sizeof logo) > 0 && strcmp(logo, "on") == 0) {
		FILE *l = fopen("gamelogo", "rb");
		if (!l) {
			fprintf(stderr, "synth: the game logo is not mounted\n");
			return 0;
		}
		fclose(l);
	}
	/* How many save files it holds: 2, or 1 (its card alone) where a package's
	 * setting "saveFiles" says so, for an export of one file; 3 is the two
	 * with the note served no further than its first 7 bytes, as a disk that
	 * cannot be read, for an export that fails part way. And save data
	 * given back (issue 716): a package made from this one may declare a
	 * "savedata" slot. It takes only the names this core exports, as Opera's
	 * and Pokket's take only theirs - notes.txt, card/slot1.sav, or slot1.sav
	 * given as a file of its own - and refuses any other with a sentence of
	 * its own. notes.txt is the note exported from then on. */
	g_saveCount = wbx_setting_long("saveFiles", 2) == 1 ? 1 : 2;
	g_noteBroken = wbx_setting_long("saveFiles", 2) == 3;
	for (int i = 0, n = wbx_slot_count("savedata"); i < n; i++) {
		char entry[256];
		if (!wbx_slot_name("savedata", i, entry, (int)sizeof entry)) continue;
		if (strcmp(entry, "notes.txt") != 0 && strcmp(entry, "card/slot1.sav") != 0 && strcmp(entry, "slot1.sav") != 0) {
			snprintf(g_loadError, sizeof g_loadError, "error.save_name" TEXT_ARG "%.200s", entry);
			return 0;
		}
		if (strcmp(entry, "notes.txt") == 0) {
			FILE *f = fopen(entry, "rb");
			if (!f) {
				snprintf(g_loadError, sizeof g_loadError, "error.save_unread" TEXT_ARG "%.200s", entry);
				return 0;
			}
			g_noteLen = fread(g_note, 1, sizeof g_note, f);
			fclose(f);
		}
	}
	uint32_t len = 0;
	uint8_t *rom = read_rom(&len);
	if (!rom) return 0;
	/* A rom of the four bytes DIE! makes the core die in Init: the engine must
	 * say the core stopped, with its reason, not that it could not load the
	 * file (2026-10-18). */
	if (len == 4 && memcmp(rom, "DIE!", 4) == 0) {
		fprintf(stderr, "synth: dying in Init on purpose\n");
		abort();
	}
	/* A rom of the four bytes NO!! is refused with a sentence of the
	 * package's tables and an argument, which the engine puts into the
	 * language in use (docs/translations.md). */
	if (len == 4 && memcmp(rom, "NO!!", 4) == 0) {
		snprintf(g_loadError, sizeof g_loadError, "error.refused" TEXT_ARG "%u", (unsigned)len);
		free(rom);
		return 0;
	}
	/* A core that never comes back (2026-10-19): a rom of the four bytes
	 * SPIN loops forever in Init, and a rom ending in SPINFRAME loops forever
	 * in its third frame - in its own code, making no system call, so only the
	 * session's watchdog (wbx_stop_guest) can end it. */
	if (len == 4 && memcmp(rom, "SPIN", 4) == 0)
		for (;;) g_spun++;
	if (len >= 9 && memcmp(rom + len - 9, "SPINFRAME", 9) == 0) g_spinFrame = 3;
	if (len >= 9 && memcmp(rom + len - 9, "CACHEWORK", 9) == 0) g_cacheWorkFrame = 3;
	if (len >= 9 && memcmp(rom + len - 9, "SLOWFIRST", 9) == 0) g_slowFirst = g_slowNext = 1;
	if (len >= 8 && memcmp(rom + len - 8, "STOPONCE", 8) == 0) g_stopOnce = 1;
	if (len >= 9 && memcmp(rom + len - 9, "CLOCKTEST", 9) == 0) g_clockTest = 1;
	g_romSum = 1469598103934665603ull;
	for (size_t i = 0; i < (size_t)len; i++) g_romSum = (g_romSum ^ rom[i]) * 1099511628211ull;
	g_synth = synth_create(rom, len);   /* copies the rom internally */
	/* the trace hook is always in place, so a state is the same traced or
	 * not; whether it writes anything is the invisible flag below */
	synth_on_step = traced;
	free(rom);
	if (!g_synth) return 0;
	synth_reset(g_synth);

	/* Demonstration setting: pre-fill RAM with a byte before the program runs.
	 * Default 0 leaves the machine identical to flavors a/b (goldens hold); a
	 * non-zero value proves the setting reached the guest (observable in RAM). */
	long fill = wbx_setting_long("initFillByte", 0);
	if (fill != 0) {
		uint8_t *ram = synth_get_ram(g_synth);
		for (int i = 0; i < 4096; i++) ram[i] = (uint8_t)fill;
	}
	clock_test();
	moving();
	g_watchedPage = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (g_watchedPage == MAP_FAILED) return 0;
	for (int i = 0; i < 4096; i++) g_watchedPage[i] = (uint8_t)(i * 7 + 3);
#ifndef SYNTH_NO_GUEST_FAULT_HANDLER
	if (mprotect(g_watchedPage, 4096, PROT_NONE) != 0) return 0;
#endif
	/* one line on standard output, as real cores print: without a window the
	 * MCP server runs the core in its own process, and this line must not
	 * reach the agent's protocol stream */
	printf("synth: started\n");
	fflush(stdout);
	return 1;
}

/* --- settings handed over while the machine runs ---
 * GetSettingsCapacity, GetSettingsBuffer and PutSettings are the exports a
 * core once had to take a change of its settings without starting again.
 * Chimera no longer calls them: every change of a core's settings starts the
 * machine again with the new ones (2026-12-15). Two published cores still
 * export them, so the synthetic core does too, and the tests show that a
 * settings change restarts it all the same. Were PutSettings called, the
 * RAM would be filled with the new initFillByte at once, with no restart. The
 * buffer is in no savestate: settings are not the machine's memory. */
#define SYNTH_SETTINGS_BYTES 4096
ECL_INVISIBLE static char g_settingsGiven[SYNTH_SETTINGS_BYTES];
ECL_EXPORT int32_t GetSettingsCapacity(void) { return SYNTH_SETTINGS_BYTES; }
ECL_EXPORT char *GetSettingsBuffer(void) { return g_settingsGiven; }
ECL_EXPORT void PutSettings(int32_t len)
{
	wbx_settings_use_buffer(g_settingsGiven, len);
	const long fill = wbx_setting_long("initFillByte", 0);
	wbx_settings_use_file();
	if (g_synth) memset(synth_get_ram(g_synth), (int)(uint8_t)fill, 4096);
}

/* The button mask is 64-bit (guest ABI): button i of waterbox.config is bit i.
 * The synth machine has 8 buttons, so only the low byte is meaningful here. */
/* All eight buttons at once is not a game input: it is how a test makes this
 * core die on cue - it says so, then abort()s the way a panicking core does;
 * all but Up follows a wild pointer instead -
 * so that everything above the sandbox can be tested against a core that stops
 * (miniBox hands control back; Chimera offers what to do next). No witness movie
 * presses all eight. */
/* --- a picture that is wrong for a while after a state load (chimera#190) ---
 * A renderer on the far side of the GPU bridge rebuilds what a load threw
 * away as the game touches it, and until it has, the picture it hands back is
 * wrong. The synth draws in software and never is; with its garbleAfterLoad
 * setting it pretends, for that many frames it draws after every load, so the witness
 * can hold the engine's kept pictures to something (leg E:kept-pictures). The
 * machine does not notice: none of this is in a state, and only the picture
 * handed out is touched - not the framebuffer the witness hashes. */
ECL_INVISIBLE static int g_render = 1;      /* SetRenderingEnabled: the core is drawing */
ECL_INVISIBLE static int g_garbleFor = -1; /* the setting, once asked */
ECL_INVISIBLE static int g_garbleLeft;     /* frames still to garble */
ECL_INVISIBLE static int g_garbleNow;      /* the frame just run is one of them */

/* --- what a core writes when told of a load (issue 759) ---
 * The QEMU core throws its translated code away in StateLoaded, and that frees
 * and allocates in its heap: memory a state carries, written after the load
 * and before the next frame. The synth does the same on a smaller scale with
 * its countLoads setting: it counts the loads it has heard of in memory a state
 * carries, on a page of its own that no frame writes, so that only
 * StateLoaded's write can put it in a delta. Handed out through the Mailbox
 * (leg E:state-loaded): a frame restored from the history after a load must
 * still hold that load's count. Off by default, because a machine that
 * changes on every load is not handed back as it was (the view models' test
 * of a borrowed machine compares the state before and after). */
static uint32_t g_loadsHeard[1024] __attribute__((aligned(4096)));
ECL_INVISIBLE static int g_countLoads = -1;   /* the setting, once asked */

ECL_EXPORT void StateLoaded(void)
{
	if (g_garbleFor < 0) g_garbleFor = (int)wbx_setting_long("garbleAfterLoad", 0);
	g_garbleLeft = g_garbleFor;
	g_slowNext = g_slowFirst;
	if (g_countLoads < 0) g_countLoads = (int)wbx_setting_long("countLoads", 0);
	if (g_countLoads) g_loadsHeard[0]++;
}

/* --- told before a state is taken (StateSaving; chimera#190) ---
 * A core part of whose machine is somewhere a state does not reach - xemu's
 * surfaces, which live in the GPU driver until the processor reads them -
 * brings it into the machine when told a state is about to be taken. The
 * synth has no such part, so it keeps a note instead: the number of frames it
 * had run the last time it was told, in memory a state carries, as a renderer
 * would write a surface into the console's RAM. The witness (leg
 * E:state-saving) reads it back through the Mailbox with the two counts
 * beside it and asks what matters: a state that is restored holds the note of
 * ITS OWN frame - so the core was told before the state was read, and what it
 * wrote went into the delta - and a frame that was not stored was not told. */
static uint32_t g_framesRun;           /* in a state, like the machine */
static uint32_t g_toldAt;              /* in a state: frames run when last told */
ECL_INVISIBLE static uint32_t g_told;  /* times told this session: in no state */

/* Three more ways to die on cue, each armed by a frame's buttons and taken in
 * the next call of one export: all but Down in GetVideoBgra (the picture's
 * readback), all but Left in StateSaving, all but Right in InputWasRead. The
 * engine must notice a core that dies after its frame and not count, record or
 * store that frame (2026-10-18). Invisible: an armed cue is in no state. */
ECL_INVISIBLE static int g_dieIn;   /* 0 none, 1 GetVideoBgra, 2 StateSaving, 3 InputWasRead */
static void die_if_armed(int where, const char *name)
{
	if (g_dieIn != where) return;
	fprintf(stderr, "synth: dying in %s on purpose\n", name);
	abort();
}

ECL_EXPORT void StateSaving(void)
{
	die_if_armed(2, "StateSaving");
	g_told++;
	g_toldAt = g_framesRun;
}

ECL_INVISIBLE static uintptr_t (*g_inputPoll)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

ECL_EXPORT void FrameAdvance(uint64_t pad) {
	/* frames DRAWN, not frames run: a renderer rebuilds what a load threw away
	 * by drawing, so one told not to draw through a seek is as wrong on the
	 * first frame it draws afterwards as it would have been at once */
	g_garbleNow = g_render && g_garbleLeft > 0;
	if (g_garbleNow) g_garbleLeft--;
	/* a compile session compiles and never runs the game */
	if (g_preCount > 0) {
		precompile_step();
		return;
	}
	g_framesRun++;
	if (g_spinFrame != 0 && g_framesRun == g_spinFrame)
		for (;;) g_spun++;
	if (g_cacheWorkFrame != 0 && g_framesRun == g_cacheWorkFrame) cache_work();
	slow_first();
	heap_churn();
	stop_once();
	if (g_watchedOpen) {
		mprotect(g_watchedPage, 4096, PROT_NONE);
		g_watchedOpen = 0;
	}
	if ((uint8_t)pad == 0xFF) {
		fprintf(stderr, "synth: all eight buttons at once - stopping on purpose\n");
		abort();
	}
	/* all but Up: the other way a core dies - a wild pointer, which arrives as
	 * a fault in the host (the vectored handler on Windows, SIGSEGV on Linux)
	 * rather than as a syscall */
	if ((uint8_t)pad == 0xFE) {
		volatile uintptr_t wild = 0x10;
		*(volatile uint32_t *)wild = 1;
	}
	if ((uint8_t)pad == 0xFD) g_dieIn = 1;
	if ((uint8_t)pad == 0xFB) g_dieIn = 2;
	if ((uint8_t)pad == 0xF7) g_dieIn = 3;
	synth_frame(g_synth, (uint8_t)pad);
	clock_test();
}

/* Calls during a frame (issue 344): the host's function, in a callback slot,
 * called at each INPUT the machine executes - part way through the advance,
 * as a core that reports its input reads does. Invisible: it is the same fixed
 * slot address in every session, and no state carries it. */
extern void (*synth_on_input)(void);
static void input_polled(void) { if (g_inputPoll != 0) g_inputPoll(0, 0, 0, 0, 0, 0); }
ECL_EXPORT void SetInputPollCallback(uint64_t fn)
{
	g_inputPoll = (uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))(uintptr_t)fn;
	synth_on_input = g_inputPoll != 0 ? input_polled : 0;
}

/* Calls at memory (issue 496): the host's function, in callback slot 4,
 * called as fn(kind, scope, address, value, size, replacement) part way
 * through the advance at each access the host watches - kind 0 an
 * instruction about to run (scope 0, "Code": where it is, value 0, size 0,
 * no replacement), 1 a read and 2 a write of RAM (scope 1, "RAM": the first
 * byte's place, the byte or word, its size, and the place of a word holding
 * it, which the host may change: the machine goes on with what the word
 * holds once the call returns, issue 534). The host watches an address, or
 * every address of a kind. Invisible, as the input poll's: the same slot in
 * every session, and no state carries it or what is watched, so a load
 * leaves the watches as they are. */
#define WATCHES 64
ECL_INVISIBLE static uintptr_t (*g_memoryCall)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
ECL_INVISIBLE static uint64_t g_watched[3][WATCHES];
ECL_INVISIBLE static int32_t g_watchedCount[3], g_watchedAll[3];
static int watching(int kind, uint64_t address)
{
	if (g_watchedAll[kind]) return 1;
	for (int i = 0; i < g_watchedCount[kind]; i++)
		if (g_watched[kind][i] == address) return 1;
	return 0;
}
/* the instruction running now, which every access it makes is reported
 * with (GetMemoryCallbackPc, issue 571) and the PC register shows; not
 * machine state, so invisible like the callback */
ECL_INVISIBLE static uint64_t g_accessPc;
static void held_here(uint32_t pc); /* the core's own window, below */
static void memory_stepped(uint32_t pc)
{
	g_accessPc = pc;
	if (g_memoryCall != 0 && watching(0, pc)) g_memoryCall(0, 0, pc, 0, 0, 0);
	held_here(pc);
}
static uint32_t memory_accessed(int write, uint32_t addr, uint32_t value, int size)
{
	if (g_memoryCall == 0 || !watching(write ? 2 : 1, addr)) return value;
	uint64_t now = value;
	g_memoryCall(write ? 2 : 1, 1, addr, value, (uintptr_t)size, (uintptr_t)&now);
	return (uint32_t)now;
}
/* only a machine that watches a read or a write pays for the hook */
static void memory_hook(void)
{
	const int any = g_watchedAll[1] || g_watchedAll[2] || g_watchedCount[1] > 0 || g_watchedCount[2] > 0;
	synth_on_access = any ? memory_accessed : 0;
}
ECL_EXPORT const char *GetMemoryCallbackScopes(void) { return "Code\nRAM"; }
/* the reads and writes may be given another value; an instruction may not */
ECL_EXPORT int32_t GetMemoryCallbackReplaceable(void) { return (1 << 1) | (1 << 2); }
/* where the address of the instruction making each reported access is kept */
ECL_EXPORT const uint64_t *GetMemoryCallbackPc(void) { return &g_accessPc; }
ECL_EXPORT void SetMemoryCallback(uint64_t fn)
{
	g_memoryCall = (uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))(uintptr_t)fn;
}
ECL_EXPORT int32_t AddMemoryWatch(int32_t kind, int32_t scope, uint64_t address)
{
	/* instructions run from the code, and reads and writes go to the RAM */
	if (kind < 0 || kind > 2 || scope != (kind == 0 ? 0 : 1)) return 0;
	if (address == UINT64_MAX)
		g_watchedAll[kind] = 1;
	else if (!watching(kind, address))
	{
		if (g_watchedCount[kind] >= WATCHES) return 0;
		g_watched[kind][g_watchedCount[kind]++] = address;
	}
	memory_hook();
	return 1;
}
ECL_EXPORT void RemoveMemoryWatch(int32_t kind, int32_t scope, uint64_t address)
{
	if (kind < 0 || kind > 2 || scope != (kind == 0 ? 0 : 1)) return;
	if (address == UINT64_MAX)
		g_watchedAll[kind] = 0;
	else
		for (int i = 0; i < g_watchedCount[kind]; i++)
			if (g_watched[kind][i] == address)
			{
				g_watched[kind][i] = g_watched[kind][--g_watchedCount[kind]];
				break;
			}
	memory_hook();
}

/* The core's own windows (issue 610), through miniBox's kit
 * (waterbox_windows.h): the four ready-made ones it brings for this core's
 * exports (Export Save Data, CPU Registers, Trace Logger, Surface Viewer),
 * and one of its own, "monitor", whose design is windows/Monitor.qml in the
 * package. It shows the registers, the instruction running and the first
 * bytes of RAM, holds the frame at an instruction until Step or Continue,
 * reads a file the person picks and writes the registers into another.
 * Nothing of it is the machine's: all invisible, in no state, so a load
 * leaves the window as it was. */
#define WBX_WINDOWS_IMPLEMENTATION
#include <waterbox_windows.h>

ECL_INVISIBLE static int64_t g_stopAt = -1;
ECL_INVISIBLE static int32_t g_holding, g_stepping, g_heldCount;
/* what the last file the person gave the window was: read, its name and
 * size and first line; written, the registers put in it */
ECL_INVISIBLE static char g_lastFile[256];
static void held_here(uint32_t pc)
{
	if (!(g_stepping || (g_stopAt >= 0 && (uint64_t)g_stopAt == pc))) return;
	g_stepping = 0;
	g_holding = 1;
	g_heldCount++;
	/* each wait does one thing the window asked; Continue or Step (run
	 * inside a wait) end the hold, and so does Chimera's word to go on */
	if (wbx_windows_hold()) g_stepping = 0;
	g_holding = 0;
}
static int monitor_describe(wbx_json *o)
{
	wbx_json_raw(o, "\"properties\":[{\"name\":\"pc\"},{\"name\":\"registers\"},{\"name\":\"held\"},{\"name\":\"heldCount\"},"
		"{\"name\":\"stopAt\",\"writable\":true},{\"name\":\"lastFile\"}],"
		"\"commands\":[{\"name\":\"continue\"},{\"name\":\"step\"}],"
		"\"lists\":[{\"name\":\"ram\",\"columns\":[\"address\",\"value\"]}]");
	return 0;
}
static int monitor_get(wbx_json *o)
{
	const int32_t *r = g_synth ? synth_get_registers(g_synth) : 0;
	const uint8_t *ram = g_synth ? synth_get_ram(g_synth) : 0;
	char regs[160];
	snprintf(regs, sizeof regs, "R0=%d R1=%d R2=%d R3=%d R4=%d R5=%d R6=%d R7=%d", r ? r[0] : 0, r ? r[1] : 0, r ? r[2] : 0,
		r ? r[3] : 0, r ? r[4] : 0, r ? r[5] : 0, r ? r[6] : 0, r ? r[7] : 0);
	wbx_json_raw(o, "\"properties\":{\"pc\":");
	wbx_json_int(o, (int64_t)g_accessPc);
	wbx_json_raw(o, ",\"registers\":");
	wbx_json_str(o, regs);
	wbx_json_raw(o, g_holding ? ",\"held\":true" : ",\"held\":false");
	wbx_json_raw(o, ",\"heldCount\":");
	wbx_json_int(o, g_heldCount);
	wbx_json_raw(o, ",\"stopAt\":");
	wbx_json_int(o, g_stopAt);
	wbx_json_raw(o, ",\"lastFile\":");
	wbx_json_str(o, g_lastFile);
	wbx_json_raw(o, "},\"lists\":{\"ram\":[");
	for (int i = 0; i < 16 && ram; i++)
	{
		char row[32];
		snprintf(row, sizeof row, "%s[\"%02X\",\"%02X\"]", i ? "," : "", i, ram[i]);
		wbx_json_raw(o, row);
	}
	wbx_json_raw(o, "]}");
	return 0;
}
static int monitor_set(const char *name, const char *value, wbx_json *o)
{
	(void)o;
	if (strcmp(name, "stopAt") != 0) { wbx_window_error("window.not_settable"); return -1; }
	g_stopAt = strtoll(value, 0, 10);
	return 0;
}
static int monitor_run(const char *command, const char *args, wbx_json *o)
{
	(void)args; (void)o;
	if (!strcmp(command, "continue")) wbx_windows_release();
	else if (!strcmp(command, "step")) g_stepping = 1, wbx_windows_release();
	else { wbx_window_error("window.no_command"); return -1; }
	return 0;
}
/* a file the person picked in Chimera's dialog, open here under the name
 * given, for this request only: the core knows no path */
static int monitor_file(const char *purpose, const char *mode, const char *file, const char *own, wbx_json *o)
{
	(void)purpose; (void)o;
	FILE *f = fopen(file, strcmp(mode, "write") ? "rb" : "wb");
	if (!f) { wbx_window_error("window.file_unopened"); return -1; }
	if (!strcmp(mode, "write"))
	{
		const int32_t *r = g_synth ? synth_get_registers(g_synth) : 0;
		fprintf(f, "PC %u\n", (unsigned)g_accessPc);
		for (int i = 0; i < 8; i++) fprintf(f, "R%d %d\n", i, r ? r[i] : 0);
		snprintf(g_lastFile, sizeof g_lastFile, "wrote %s", own);
	}
	else
	{
		/* its first line and its size */
		char line[64] = {0};
		if (fgets(line, sizeof line, f)) line[strcspn(line, "\r\n")] = 0;
		fseek(f, 0, SEEK_END);
		const long size = ftell(f);
		snprintf(g_lastFile, sizeof g_lastFile, "read %s: %ld bytes, %s", own, size, line);
	}
	fclose(f);
	return 0;
}
static const wbx_window g_monitor = {"monitor", monitor_describe, monitor_get, monitor_set, monitor_run, monitor_file};
static void add_windows(void) { wbx_windows_add(&g_monitor); }

/* An analog control's value, set before each frame. The synthetic game reads
 * none, so the values are only kept: the export is here so that a package
 * made from this one may declare analog controls (the engine refuses axes a
 * core cannot take). Invisible, and in no state, like the callback above.
 * They are the hidden domain "Axes" (below), which the property "Axes" reads
 * when the axesProperty setting is on: the witness checks through it that
 * the values an agent gives reach the core (issue 731). */
ECL_INVISIBLE static int32_t g_axes[8];
ECL_EXPORT void SetAxis(int32_t index, int32_t value)
{
	if (index >= 0 && index < 8) g_axes[index] = value;
}

/* Which declared controls this machine has (issue 635): the first "activeButtons" buttons and the first
 * "activeAxes" analog controls, by the settings of those names, which a package made from this one may
 * declare. With none declared, every control is the machine's, as before. The answers are read once, after
 * Init, as the engine asks. */
ECL_EXPORT int32_t IsButtonActive(int32_t index) { return index < wbx_setting_long("activeButtons", 1 << 20); }
ECL_EXPORT int32_t IsAxisActive(int32_t index) { return index < wbx_setting_long("activeAxes", 1 << 20); }

/* A button past the 64 FrameAdvance's mask carries, as the engine hands one
 * over when it changes. The synthetic game reads none, so they are only
 * kept: the export is here so that a package made from this one may declare
 * more than 64 buttons (the engine refuses such a package without it; issue
 * 411). Invisible, and in no state, like the axes above. */
ECL_INVISIBLE static uint8_t g_wideButtons[1024];
ECL_EXPORT void SetButton(int32_t index, int32_t pressed)
{
	if (index >= 0 && index < 1024) g_wideButtons[index] = pressed != 0;
}

/* The registers group (the debugger's register box): R0-R7, which a debugger
 * may set, the frame counter, and the last instruction run (PC), which it
 * may only read. PC is named as the program counter (issue 571). */
static const char *const g_registerNames[10] = {"R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "Frame", "PC"};
ECL_EXPORT int32_t GetRegisterCount(void) { return g_synth ? 10 : 0; }
ECL_EXPORT const char *GetRegisterName(int32_t i) { return i >= 0 && i < 10 ? g_registerNames[i] : 0; }
ECL_EXPORT int32_t GetRegisterBits(int32_t i) { (void)i; return 32; }
ECL_EXPORT const char *GetRegisterRoles(void) { return "pc PC\n"; }
ECL_EXPORT int64_t GetRegisterValue(int32_t i)
{
	if (!g_synth || i < 0 || i > 9) return 0;
	if (i == 9) return (int64_t)g_accessPc;
	return i == 8 ? (int64_t)synth_get_frame_counter(g_synth) : (int64_t)(uint32_t)synth_get_registers(g_synth)[i];
}
ECL_EXPORT void SetRegisterValue(int32_t i, int64_t v)
{
	if (g_synth && i >= 0 && i < 8) synth_get_registers(g_synth)[i] = (int32_t)v;
}

/* The surfaces group (the Surface Viewer): RAM drawn as a 64x64 picture, a
 * byte a pixel in grey, so a frontend's viewer has something to show. Drawn
 * when asked; the buffer is in no state. */
ECL_INVISIBLE static uint32_t g_ramPicture[64 * 64];
ECL_EXPORT int32_t GetSurfaceCount(void) { return g_synth ? 1 : 0; }
ECL_EXPORT const char *GetSurfaceName(int32_t i) { return i == 0 ? "RAM" : 0; }
ECL_EXPORT int32_t GetSurfaceWidth(int32_t i) { return i == 0 ? 64 : 0; }
ECL_EXPORT int32_t GetSurfaceHeight(int32_t i) { return i == 0 ? 64 : 0; }
ECL_EXPORT uint32_t *RenderSurface(int32_t i)
{
	if (i != 0 || !g_synth) return 0;
	const uint8_t *ram = synth_get_ram(g_synth);
	for (int p = 0; p < 64 * 64; p++) g_ramPicture[p] = 0xFF000000u | (uint32_t)ram[p] * 0x010101u;
	return g_ramPicture;
}

/* Guest-memory pointers the host reads while active (RAM/VRAM/audio domains). */
ECL_EXPORT uint8_t *GetRam(void)         { return synth_get_ram(g_synth); }
ECL_EXPORT uint8_t *GetFramebuffer(void) { return (uint8_t *)synth_get_framebuffer(g_synth); }
ECL_EXPORT int16_t *GetAudio(void)       { return (int16_t *)synth_get_audio(g_synth); }
ECL_EXPORT int      InputWasRead(void)   { die_if_armed(3, "InputWasRead"); return synth_input_was_read(g_synth); }

/* Save data (docs/save-data.md, the savedata group): two files the window's
 * Export Save Data writes out - the first 16 bytes of RAM as a card's slot,
 * and a note - so a frontend can take the whole export path. They are served
 * a window of 7 bytes at a time (ReadSaveDataFile and GetSaveDataScratch),
 * and the whole-file pointer answers null, as the 86box, PCem and DOSBox-X
 * cores do, so the reading in windows is what every export here takes. */
static uint8_t g_saveWindow[7];
static const uint8_t *save_bytes(int32_t i) { return i == 0 ? synth_get_ram(g_synth) : i == 1 ? (const uint8_t *)g_note : 0; }
ECL_EXPORT int32_t GetSaveDataFileCount(void) { return g_synth ? g_saveCount : 0; }
ECL_EXPORT const char *GetSaveDataFileName(int32_t i) { return i == 0 ? "card/slot1.sav" : i == 1 ? "notes.txt" : 0; }
ECL_EXPORT int64_t GetSaveDataFileSize(int32_t i) { return i == 0 ? 16 : i == 1 ? (int64_t)g_noteLen : 0; }
ECL_EXPORT const uint8_t *GetSaveDataFileBuffer(int32_t i) { (void)i; return 0; }
ECL_EXPORT const uint8_t *GetSaveDataScratch(void) { return g_saveWindow; }
ECL_EXPORT int64_t ReadSaveDataFile(int32_t i, int64_t offset, int64_t len)
{
	const uint8_t *from = save_bytes(i);
	const int64_t size = GetSaveDataFileSize(i);
	if (!from || offset < 0 || offset >= size || len <= 0) return 0;
	if (i == 1 && g_noteBroken && offset >= (int64_t)sizeof g_saveWindow) return 0;
	int64_t n = size - offset < len ? size - offset : len;
	if (n > (int64_t)sizeof g_saveWindow) n = (int64_t)sizeof g_saveWindow;
	memcpy(g_saveWindow, from + offset, (size_t)n);
	return n;
}

/* Turbo (optional guest ABI group): the host says nobody will look at the next
 * frames. The synth machine's picture IS its VRAM domain, which the witness
 * hashes, so the DRAWING is machine state and is never skipped; what this core
 * can skip is the palette resolution below, which exists only for the display.
 * Exporting it at all is deliberate: it puts the engine's turbo path - the
 * delta send, and the re-send after a state load - under every witness run. */
ECL_EXPORT void SetRenderingEnabled(int on) { g_render = on != 0; }

/* Palette-resolved presentation for the frontend's IVideoProvider (the raw
 * palette-index framebuffer is what the witness hashes; this is display only). */
ECL_INVISIBLE static uint32_t g_read;  /* pictures handed over while drawing, this session: in no state */

/* The mistake chimera-run's --check-turbo-states finds (2026-12-10), made on
 * purpose with the drawnInState setting: a count of the pictures handed over,
 * kept where a state holds it, on a page of its own. A frame run without
 * drawing does not count, so a state stored after undrawn frames is not the
 * one stored after them drawn, and the check must name g_drawnInState. Off by
 * default. */
static uint32_t g_drawnInState[1024] __attribute__((aligned(4096)));
ECL_INVISIBLE static int g_drawnInStateOn = -1;   /* the setting, once asked */

/* A picture whose size changes as the machine runs, as a PlayStation's does
 * between its menus and its game, for Encode Video's One file at the largest
 * size (issue 815). By the changingSize setting: 0, the default, never; 1 the
 * whole 128x120 and half of it, 64x60 (every other pixel of every other row),
 * by turns, ten frames each; 2 those two and 128x60 (every other row: its
 * pixels shown twice as tall as wide), by turns. It goes by the frames run,
 * which a state keeps, so a frame's size is the same however it is reached. */
ECL_INVISIBLE static int g_sizesOn = -1;   /* the setting, once asked */
static int size_phase(void)
{
	if (g_sizesOn < 0) g_sizesOn = (int)wbx_setting_long("changingSize", 0);
	if (g_sizesOn <= 0) return 0;
	return (int)(g_framesRun / 10 % (g_sizesOn == 2 ? 3u : 2u));
}

ECL_EXPORT uint32_t *GetVideoBgra(void)
{
	die_if_armed(1, "GetVideoBgra");
	if (g_render) g_read++;
	if (g_drawnInStateOn < 0) g_drawnInStateOn = (int)wbx_setting_long("drawnInState", 0);
	if (g_render && g_drawnInStateOn) g_drawnInState[0]++;
	if (g_render) synth_get_video_bgra(g_synth, g_video);
	if (g_render && g_garbleNow)
		for (int i = 0; i < FB_W * FB_H; i++) g_video[i] ^= 0x00FFFFFFu ^ (uint32_t)(i * 2654435761u >> 8 & 0x00FFFFFFu);
	/* a smaller picture, its rows as long as its width (GetVideoWidth below);
	 * each pixel moves to an earlier place, so it is done in place */
	const int phase = g_render ? size_phase() : 0;
	if (phase == 1)
		for (int y = 0; y < FB_H / 2; y++)
			for (int x = 0; x < FB_W / 2; x++) g_video[y * (FB_W / 2) + x] = g_video[2 * y * FB_W + 2 * x];
	else if (phase == 2)
		for (int y = 0; y < FB_H / 2; y++)
			for (int x = 0; x < FB_W; x++) g_video[y * FB_W + x] = g_video[2 * y * FB_W + x];
	return g_video;
}

/* The picture's live size. The same as the package declares, so nothing reads
 * the picture differently; it is here so a package can declare more room than
 * the core draws, as a core with an internal resolution does (leg
 * B:box:picture-room). */
/* The frame rate: 60 a second, or as many as RAM's last byte says when it is
 * not 0, so a test can make the machine change its rate as it runs, as a
 * machine does with its video mode (issue 569). Asked after every frame. */
ECL_EXPORT int32_t GetVsyncNumerator(void)
{
	const uint8_t r = g_synth ? synth_get_ram(g_synth)[4095] : 0;
	return r != 0 ? r : 60;
}
ECL_EXPORT int32_t GetVsyncDenominator(void) { return 1; }
ECL_EXPORT int GetVideoWidth(void)  { return size_phase() == 1 ? FB_W / 2 : FB_W; }
ECL_EXPORT int GetVideoHeight(void) { return size_phase() == 0 ? FB_H : FB_H / 2; }

/* --- self-described memory domains (guest ABI v1) ---
 * The generic Chimera adapter queries these AFTER Init, because a core's domain
 * sizes/count can depend on runtime settings (synth's are fixed, but the ABI is
 * uniform). Domain 0 is RAM (writable), domain 1 is VRAM (the palette-index
 * framebuffer, read-only). Domain 2, "Mailbox", is no memory of the machine's:
 * it is where a core puts what a game property points at when the value has
 * no place of its own (chimera#218). It is HIDDEN (GetMemoryDomainHidden) -
 * the engine reads properties through it, and no memory tool lists it. It
 * lives in memory that is in no state, and holds the four letters the Letter
 * property reads, followed by the three numbers of the StateSaving note
 * (above), by how many pictures the frontend has read, and by how many times
 * the fault handler ran for the Watched page (above), and by the loads
 * StateLoaded heard of (above), filled in whenever it is asked for. The
 * pictures read are what tell a frame that was read from one that was only run (leg E:settle-probe, --settle-probe-unseen). Domain
 * 3, "Watched", is that page, hidden too. Domain 4, "Axes", hidden, is the
 * analog controls' values as SetAxis last set them (above). */
#define MD_COUNT 5
static const char *const md_names[MD_COUNT] = { "RAM", "VRAM", "Mailbox", "Watched", "Axes" };
ECL_INVISIBLE static uint8_t g_mailbox[28];

ECL_EXPORT int GetMemoryDomainCount(void) { return MD_COUNT; }

ECL_EXPORT const char *GetMemoryDomainName(int i) { return (i >= 0 && i < MD_COUNT) ? md_names[i] : 0; }

ECL_EXPORT uint8_t *GetMemoryDomainPtr(int i) {
	if (i == 0) return synth_get_ram(g_synth);
	if (i == 1) return (uint8_t *)synth_get_framebuffer(g_synth);
	if (i == 2) {
		/* the four letters, then the StateSaving note: when last told, frames run, times told;
		 * then pictures read, handler runs and the loads StateLoaded heard of */
		memcpy(g_mailbox, "MAIL", 4);
		memcpy(g_mailbox + 4, &g_toldAt, 4);
		memcpy(g_mailbox + 8, &g_framesRun, 4);
		memcpy(g_mailbox + 12, &g_told, 4);
		memcpy(g_mailbox + 16, &g_read, 4);
		memcpy(g_mailbox + 20, &g_handlerRuns, 4);
		memcpy(g_mailbox + 24, &g_loadsHeard[0], 4);
		return g_mailbox;
	}
	if (i == 3) return g_watchedPage;
	if (i == 4) return (uint8_t *)g_axes;
	return 0;
}

ECL_EXPORT int64_t GetMemoryDomainSize(int i) {
	if (i == 0) return 4096;
	if (i == 1) return FB_W * FB_H;
	if (i == 2) return sizeof g_mailbox;
	if (i == 3) return 4096;
	if (i == 4) return sizeof g_axes;
	return 0;
}

ECL_EXPORT int GetMemoryDomainWritable(int i) { return i == 0 ? 1 : 0; }
ECL_EXPORT int GetMemoryDomainHidden(int i) { return i >= 2 ? 1 : 0; }

/* --- buses (engine.h, ce_session_bus_*) ---
 * An address space the core resolves itself: three times 64 KiB, so a bulk
 * read crosses the engine's chunks, each byte RAM mirrored and stirred by its
 * own address, so an offset wrong by any amount reads something else. "Bus"
 * answers runs through ReadBus; "Bus (peeks)" declines them, and the engine
 * peeks it a byte at a time - both must read what PeekBus says (witness leg
 * E:bus-read). "Bus" can be written: a byte poked there goes into the RAM
 * byte it mirrors, so that the bus reads it back (the memory tools write a
 * bus, chimera#456); "Bus (peeks)" cannot. */
#define BUS_SIZE 0x30000
static uint8_t bus_byte(int64_t addr)
{
	const uint8_t *ram = synth_get_ram(g_synth);
	return (uint8_t)(ram[addr & 4095] ^ (uint8_t)(addr >> 12) ^ (uint8_t)(addr * 7));
}

ECL_EXPORT int32_t GetBusCount(void) { return g_synth ? 2 : 0; }
ECL_EXPORT const char *GetBusName(int32_t b) { return b == 0 ? "Bus" : "Bus (peeks)"; }
ECL_EXPORT int64_t GetBusSize(int32_t b) { (void)b; return BUS_SIZE; }
ECL_EXPORT int32_t PeekBus(int32_t b, int32_t addr) { (void)b; return addr >= 0 && addr < BUS_SIZE ? bus_byte(addr) : 0; }
ECL_EXPORT int32_t GetBusWritable(int32_t b) { return b == 0; }
ECL_EXPORT void PokeBus(int32_t b, int32_t addr, int32_t value)
{
	if (b != 0 || addr < 0 || addr >= BUS_SIZE) return;
	synth_get_ram(g_synth)[addr & 4095] = (uint8_t)((uint8_t)value ^ (uint8_t)(addr >> 12) ^ (uint8_t)(addr * 7));
}

ECL_INVISIBLE static uint8_t g_busRun[65536];
ECL_EXPORT const uint8_t *ReadBus(int32_t b, int64_t addr, int32_t len)
{
	if (b != 0 || len < 0 || len > (int32_t)sizeof g_busRun) return 0;
	for (int32_t i = 0; i < len; i++) g_busRun[i] = addr + i >= 0 && addr + i < BUS_SIZE ? bus_byte(addr + i) : 0;
	return g_busRun;
}

/* Which of a bus is live (engine.h, ce_session_bus_ranges). Nothing on the
 * synth's bus is ever unmapped; it says three pieces are live anyway - out of
 * order, at addresses that are no multiple of four, the last running off the
 * end - so the witness can hold a search to them (leg E:bus-ranges). "Bus
 * (peeks)" has no word on it, which is "all of it". */
ECL_EXPORT const int64_t *GetBusRanges(int32_t b)
{
	static const int64_t live[] = { 0x20001, 0x0ff0, 0x1000, 0x0801, BUS_SIZE - 6, 64, 0, 0 };
	return b == 0 ? live : 0;
}

/* --- the core's own Lua functions (issue 711), through miniBox's kit ---
 * (waterbox_functions.h). The package declares them (waterbox.config,
 * "luaFunctions") and scripts call them as core.<name>; Chimera knows none of
 * them. Each is here for a test:
 *   read_stirred(address, length)  "Bus" read as the bus reads it, RAM
 *                                  mirrored and stirred by its address: a
 *                                  function that only reads, which a test
 *                                  compares with the domain; nil past the end
 *   set_ram(offset, bytes)         bytes written into RAM, what was there
 *                                  given back: a function that changes the
 *                                  machine
 *   mixed(n, [label])              one value of each type, made from n
 *   refuse(n)                      refused with a key of the tables and n
 *   hang()                         never comes back: the time limit stops it
 *   bad_answer(kind)               an answer Chimera must refuse: 1 outside
 *                                  the core's memory, 2 longer than it is,
 *                                  3 of a type the declaration does not say
 *   dirty_read()                   declared as one that only reads, it counts
 *                                  its calls in RAM: the checker must find it
 * The kit's FunctionRequest is wrapped, so bad_answer can spoil what it
 * gives; what the wrapper keeps is invisible, as the kit's own is. */
#define FunctionRequest synth_kit_FunctionRequest
#define WBX_FUNCTIONS_IMPLEMENTATION
#include <waterbox_functions.h>
#undef FunctionRequest

ECL_INVISIBLE static int g_badAnswer;
#define SYNTH_DIRTY_AT 0xF00

static int fn_read_stirred(wbx_fn_call *c)
{
	const int64_t at = wbx_fn_int(c, 0), n = wbx_fn_int(c, 1);
	if (n < 0 || n > 65536) return wbx_fn_refuse(c, "fn.too_long\x1f" "65536");
	if (!g_synth || at < 0 || at + n > BUS_SIZE)
	{
		wbx_fn_put_nil(c);
		return 0;
	}
	uint8_t *p = wbx_fn_put_space(c, (uint32_t)n);
	for (int64_t i = 0; p && i < n; i++) p[i] = bus_byte(at + i);
	return 0;
}

static int fn_set_ram(wbx_fn_call *c)
{
	const int64_t at = wbx_fn_int(c, 0);
	uint32_t n = 0;
	const uint8_t *bytes = wbx_fn_data(c, 1, &n);
	if (!g_synth || at < 0 || at + (int64_t)n > 4096) return wbx_fn_refuse(c, "fn.too_long\x1f" "4096");
	uint8_t *ram = synth_get_ram(g_synth);
	wbx_fn_put_bytes(c, ram + at, n);
	memcpy(ram + at, bytes, n);
	return 0;
}

static int fn_mixed(wbx_fn_call *c)
{
	const int64_t n = wbx_fn_int(c, 0);
	uint32_t len = 0;
	const uint8_t *label = wbx_fn_data(c, 1, &len);
	char text[160];
	snprintf(text, sizeof text, "%.*s%lld", (int)(len < 100 ? len : 100), (const char *)label, (long long)n);
	uint8_t bytes[4] = { (uint8_t)n, (uint8_t)(n >> 8), 0, 0xFF };
	wbx_fn_put_int(c, n * 2);
	wbx_fn_put_number(c, (double)n / 2);
	wbx_fn_put_bool(c, (int)(n & 1));
	wbx_fn_put_text(c, text);
	wbx_fn_put_bytes(c, bytes, sizeof bytes);
	return 0;
}

static int fn_refuse(wbx_fn_call *c)
{
	ECL_INVISIBLE static char key[64];
	snprintf(key, sizeof key, "fn.refused\x1f%lld", (long long)wbx_fn_int(c, 0));
	return wbx_fn_refuse(c, key);
}

static int fn_hang(wbx_fn_call *c)
{
	(void)c;
	for (volatile int spin = 1; spin;)
		;
	return 0;
}

static int fn_bad_answer(wbx_fn_call *c)
{
	g_badAnswer = (int)wbx_fn_int(c, 0);
	if (g_badAnswer == 3) wbx_fn_put_text(c, "not an int");
	else wbx_fn_put_int(c, 1);
	return 0;
}

static int fn_dirty_read(wbx_fn_call *c)
{
	uint8_t *ram = g_synth ? synth_get_ram(g_synth) : 0;
	if (ram) ram[SYNTH_DIRTY_AT]++;
	wbx_fn_put_int(c, ram ? ram[SYNTH_DIRTY_AT] : 0);
	return 0;
}

static void add_functions(void)
{
	wbx_functions_add("read_stirred", fn_read_stirred);
	wbx_functions_add("set_ram", fn_set_ram);
	wbx_functions_add("mixed", fn_mixed);
	wbx_functions_add("refuse", fn_refuse);
	wbx_functions_add("hang", fn_hang);
	wbx_functions_add("bad_answer", fn_bad_answer);
	wbx_functions_add("dirty_read", fn_dirty_read);
}

ECL_EXPORT uintptr_t FunctionRequest(int32_t length)
{
	g_badAnswer = 0;
	const uintptr_t answer = synth_kit_FunctionRequest(length);
	if (g_badAnswer == 1) return 8;
	if (g_badAnswer == 2)
	{
		/* says it is longer than it is, and longer than Chimera takes */
		uint8_t *p = (uint8_t *)answer;
		p[0] = 0x10; p[1] = 0x00; p[2] = 0x00; p[3] = 0x01;
	}
	return answer;
}

/* --- a game core's property table (docs/game-cores.md) ---
 * Names for places in RAM, which the frontend's tools watch, poke and freeze by
 * name and Lua reaches through game.*. The synth is an emulator, not a game
 * core; it carries a table anyway so the witness can drive the whole path - the
 * engine reading the export, the frontend checking it against the domains, and
 * the tools and scripts using it - without a game core in the tree. Status is
 * every test rom's convention (SPEC.md, "Test goals"); the rest is gridWalker's
 * layout (roms/gridWalker.sasm). */
/* --- the same, as a DYNAMIC table (engine.h, "A DYNAMIC table") ---
 * With the movingProperties setting on, the table is the core's answer for
 * now: properties that move and come and go as the game runs, which is what a
 * Flash movie's variables do on its emulator's heap. Nothing here is on a
 * heap; the cursor's row stands in for whatever makes a real one move:
 *   Wanderer   a byte at RAM 0x200 + 4 * row: it is somewhere else whenever
 *              the cursor changes row, and what was written at the old place
 *              stays behind there;
 *   Sometimes  a byte at RAM 0x240, there only while the row is odd;
 *   Mirror     a byte on "Bus", which has no pointer: read through the bus;
 *   Origin     the byte at RAM 0x200, which does not move: where Wanderer is
 *              while the row is 0, and what tells a write that followed
 *              Wanderer from one that went where it used to be;
 *   wanderer   a byte at RAM 0x244, which is not Wanderer: a game's own names
 *              are exact, and two that differ by case are two (chimera#218);
 *   Row, Steps where the others' places and values are worked out from.
 * The engine asks for the list (GetGameProperties) when told to, and for one
 * property by name (GetGameProperty) before every use; witness leg
 * E:dynamic-properties follows them through a whole game. The text is made in
 * memory that is in no state: asking must not change the machine. */
ECL_INVISIBLE static char g_propsNow[1536];
ECL_INVISIBLE static int g_moving; /* 0 not asked yet, 1 off, 2 on */

static int moving(void)
{
	if (g_moving == 0) g_moving = wbx_setting_long("movingProperties", 0) != 0 ? 2 : 1;
	return g_moving == 2;
}

static int moving_entry(char *out, size_t cap, const char *name)
{
	const uint8_t *ram = synth_get_ram(g_synth);
	const char *shape = "{ \"name\": \"%s\", \"domain\": \"%s\", \"offset\": %d, \"type\": \"%s\", \"group\": \"Moving\" }";
	if (!strcmp(name, "Wanderer")) return snprintf(out, cap, shape, name, "RAM", 0x200 + 4 * ram[2], "u8");
	if (!strcmp(name, "Sometimes") && (ram[2] & 1)) return snprintf(out, cap, shape, name, "RAM", 0x240, "u8");
	if (!strcmp(name, "Mirror")) return snprintf(out, cap, shape, name, "Bus", 4, "u8");
	if (!strcmp(name, "Origin")) return snprintf(out, cap, shape, name, "RAM", 0x200, "u8");
	if (!strcmp(name, "wanderer")) return snprintf(out, cap, shape, name, "RAM", 0x244, "u8");
	if (!strcmp(name, "Row")) return snprintf(out, cap, shape, name, "RAM", 2, "u8");
	if (!strcmp(name, "Steps")) return snprintf(out, cap, shape, name, "RAM", 4, "u32");
	return 0;
}

/* What this "game" calls a control, beside the name the package declares:
 * the witness checks it reaches the engine (ce_session_button_label). One
 * control has a name of its own; the rest have none, which is what "" says. */
ECL_EXPORT const char *GetButtonLabel(int32_t index) { return index == 4 ? "Jump" : ""; }

ECL_EXPORT const char *GetGameProperty(const char *name)
{
	g_propsNow[0] = 0;
	if (g_synth && moving() && name) moving_entry(g_propsNow, sizeof g_propsNow, name);
	return g_propsNow;
}

ECL_EXPORT const char *GetGameProperties(void)
{
	if (moving())
	{
		static const char *const names[] = { "Wanderer", "Sometimes", "Mirror", "Origin", "wanderer", "Row", "Steps" };
		size_t at = (size_t)snprintf(g_propsNow, sizeof g_propsNow, "{ \"dynamic\": true, \"properties\": [");
		int listed = 0;
		for (int k = 0; g_synth && k < (int)(sizeof names / sizeof names[0]); k++)
		{
			char one[256];
			if (moving_entry(one, sizeof one, names[k]) <= 0) continue;
			at += (size_t)snprintf(g_propsNow + at, sizeof g_propsNow - at, "%s%s", listed++ ? ", " : "", one);
		}
		snprintf(g_propsNow + at, sizeof g_propsNow - at, "] }");
		return g_propsNow;
	}
	/* the steps taken stand in for a game's own timer (docs/game-cores.md, "gameTimer") */
	static const char fixed[] = "{ \"gameTimer\": \"Steps\", \"properties\": ["
		"{ \"name\": \"Status\", \"domain\": \"RAM\", \"offset\": 0, \"type\": \"u8\", \"group\": \"Game\","
		" \"values\": { \"0\": \"Playing\", \"1\": \"Won\", \"2\": \"Lost\" },"
		" \"description\": \"property.status\" },"
		"{ \"name\": \"Cursor.X\", \"domain\": \"RAM\", \"offset\": 1, \"type\": \"u8\", \"group\": \"Cursor\","
		" \"description\": \"property.cursor_x\" },"
		"{ \"name\": \"Cursor.Y\", \"domain\": \"RAM\", \"offset\": 2, \"type\": \"u8\", \"group\": \"Cursor\" },"
		"{ \"name\": \"Steps\", \"domain\": \"RAM\", \"offset\": 4, \"type\": \"u32\", \"group\": \"Game\","
		" \"description\": \"property.steps\" },"
		"{ \"name\": \"Started\", \"domain\": \"RAM\", \"offset\": 8, \"type\": \"bool\", \"group\": \"Game\" },"
		/* every other kind of property, over RAM gridWalker leaves alone (0x100 on),
		 * so the witness can put each through the engine and read the bytes back */
		"{ \"name\": \"Test.Frames\", \"domain\": \"RAM\", \"offset\": 256, \"type\": \"u64\", \"group\": \"Test\" },"
		"{ \"name\": \"Test.Balance\", \"domain\": \"RAM\", \"offset\": 264, \"type\": \"s64\", \"group\": \"Test\" },"
		"{ \"name\": \"Test.Gravity\", \"domain\": \"RAM\", \"offset\": 272, \"type\": \"f64\", \"group\": \"Test\" },"
		"{ \"name\": \"Test.Name\", \"domain\": \"RAM\", \"offset\": 280, \"type\": \"string\", \"length\": 8, \"group\": \"Test\" },"
		"{ \"name\": \"Test.Wide\", \"domain\": \"RAM\", \"offset\": 288, \"type\": \"string\", \"length\": 8,"
		" \"encoding\": \"utf16le\", \"group\": \"Test\" },"
		"{ \"name\": \"Test.Key\", \"domain\": \"RAM\", \"offset\": 296, \"type\": \"bytes\", \"length\": 4, \"group\": \"Test\" },"
		"{ \"name\": \"Test.Score\", \"domain\": \"RAM\", \"offset\": 300, \"type\": \"u32\", \"endian\": \"big\", \"group\": \"Test\" },"
		"{ \"name\": \"Test.Row\", \"domain\": \"RAM\", \"offset\": 304, \"type\": \"s16\", \"count\": 4, \"stride\": 4, \"group\": \"Test\" },"
		"{ \"name\": \"Test.Col\", \"domain\": \"RAM\", \"offset\": 306, \"type\": \"u8\", \"count\": 4, \"stride\": 4, \"group\": \"Test\" },"
		"{ \"name\": \"Test.Flag\", \"domain\": \"RAM\", \"offset\": 320, \"type\": \"u8\", \"bit\": 2, \"bits\": 1, \"group\": \"Test\" },"
		"{ \"name\": \"Test.Nibble\", \"domain\": \"RAM\", \"offset\": 320, \"type\": \"u8\", \"bit\": 4, \"bits\": 4, \"group\": \"Test\" },"
		/* a value with no place of its own, read through the hidden domain */
		"{ \"name\": \"Letter\", \"domain\": \"Mailbox\", \"offset\": 0, \"type\": \"string\", \"length\": 4, \"group\": \"Test\","
		" \"description\": \"property.letter\" }"
		"] }";
	/* with the axesProperty setting on, the analog controls' values too (issue 731) */
	ECL_INVISIBLE static char withAxes[sizeof fixed + 160];
	if (wbx_setting_long("axesProperty", 0) == 0) return fixed;
	if (!withAxes[0])
		snprintf(withAxes, sizeof withAxes, "%.*s, { \"name\": \"Axes\", \"domain\": \"Axes\", \"offset\": 0, \"type\": \"s32\","
			" \"count\": 8, \"stride\": 4, \"group\": \"Test\" }] }", (int)(sizeof fixed - 4), fixed);
	return withAxes;
}

/* One of this core's own tools (engine.h, ce_package_run_tool): called
 * INSTEAD of Init, with no game. "join" writes the parts picked (mounted as
 * part.0, part.1, ...) one after another into "joined", each backwards when
 * the "backwards" option is ticked; a part that is empty is refused by its
 * own name, which the request file "tool" says. Enough of a tool for the
 * witness and the window to take the whole path - several inputs in their
 * order, an option, a file written straight to the disk, a refusal - with no
 * core that has a real one. */
static char g_tool[1024];

/* the name the person's file had, for a mount name, from the request's
 * "inputs" ("" when it is not there) */
static void request_input_name(const char *req, const char *mount, char *out, size_t cap)
{
	out[0] = 0;
	char key[64];
	snprintf(key, sizeof key, "\"%s\":\"", mount);
	const char *at = strstr(req, key);
	if (!at) return;
	at += strlen(key);
	const char *end = strchr(at, '"');
	if (!end) return;
	size_t len = (size_t)(end - at);
	if (len >= cap) len = cap - 1;
	memcpy(out, at, len);
	out[len] = 0;
}

/* "make_project" writes a project as a core's tool does, for an output
 * declared "project" (its waterbox.config): the two parts, project.json and
 * the input's lines, as "project.json" and "project.input", which the engine
 * makes into the project's zip. It pins the package by the hash and version
 * the request gives. With the "broken" option ticked, one line of its input
 * is not a frame's, which the engine refuses. */
static void request_string(const char *req, const char *name, char *out, size_t cap)
{
	request_input_name(req, name, out, cap);
}

static const char *make_project(const char *req)
{
	const int broken = strstr(req, "\"broken\":true") != NULL;
	char sha1[64], version[128];
	request_string(req, "sha1", sha1, sizeof sha1);
	request_string(req, "version", version, sizeof version);
	FILE *json = fopen("project.json", "wb");
	FILE *input = fopen("project.input", "wb");
	if (!json || !input) {
		if (json) fclose(json);
		if (input) fclose(input);
		return "{\"refused\": \"tool.no_output\"}";
	}
	fprintf(json, "{\"title\": \"made by a tool\", \"core\": {\"name\": \"Synth\", \"version\": \"%s\", \"sha1\": \"%s\"},"
		" \"files\": [], \"settings\": {\"initFillByte\": 9}, \"inputs\": {\"columns\": [[\"P1 Up\", \"P1 Down\"]]}}\n",
		version, sha1);
	fputs(broken ? "|U.|\nnot a frame\n|UD|\n" : "|U.|\n|.D|\n|UD|\n", input);
	fclose(json);
	fclose(input);
	return "{\"done\": \"tool.made_project\\u001f3\"}";
}

ECL_EXPORT const char *RunTool(void)
{
	static char req[4096];
	FILE *r = fopen("tool", "rb");
	size_t n = r ? fread(req, 1, sizeof req - 1, r) : 0;
	if (r) fclose(r);
	req[n] = 0;
	if (strstr(req, "\"tool\":\"make_project\"")) return make_project(req);
	if (!strstr(req, "\"tool\":\"join\"")) {
		char id[64] = "";
		const char *t = strstr(req, "\"tool\":\"");
		if (t) sscanf(t + 8, "%63[^\"]", id);
		snprintf(g_tool, sizeof g_tool, "{\"refused\": \"tool.unknown\\u001f%s\"}", id);
		return g_tool;
	}
	const int backwards = strstr(req, "\"backwards\":true") != NULL;
	FILE *out = fopen("joined", "wb");
	if (!out) return "{\"refused\": \"tool.no_output\"}";
	static uint8_t buf[256 * 1024];
	long total = 0;
	int parts = 0;
	for (;; parts++) {
		char mount[32];
		snprintf(mount, sizeof mount, "part.%d", parts);
		FILE *in = fopen(mount, "rb");
		if (!in) break;
		size_t got = fread(buf, 1, sizeof buf, in);
		fclose(in);
		if (got == 0) {
			fclose(out);
			char name[256];
			request_input_name(req, mount, name, sizeof name);
			snprintf(g_tool, sizeof g_tool, "{\"refused\": \"tool.empty_part\\u001f%s\"}", name[0] ? name : mount);
			return g_tool;
		}
		if (backwards)
			for (size_t i = 0; i < got / 2; i++) {
				uint8_t c = buf[i];
				buf[i] = buf[got - 1 - i];
				buf[got - 1 - i] = c;
			}
		fwrite(buf, 1, got, out);
		total += (long)got;
	}
	fclose(out);
	if (parts == 0) return "{\"refused\": \"tool.no_parts\"}";
	snprintf(g_tool, sizeof g_tool, "{\"done\": \"tool.joined\\u001f%d\\u001f%ld\"}", parts, total);
	return g_tool;
}

/* What this core would choose for a game before a project is final
 * (ce_project_suggest_settings): called INSTEAD of Init, for a package that declares
 * "suggestSettings". The synth suggests one value, with a note saying where
 * it comes from, so a frontend's suggestion step can be tested. The note
 * also says what it was shown - the disks in the slot map, a cue's track,
 * the disk speed chosen so far - since a core is asked with the files and
 * settings picked so far. And the game has a setting of its own and, with
 * that setting on, a firmware file of its own; each answer also repeats a
 * package setting and a package firmware, which a frontend drops. A game
 * whose file ends in NOFILL gets none of it: nothing suggested, nothing of
 * its own - so a frontend can be seen taking back another game's. */
static char g_suggestion[2048];
ECL_EXPORT const char *SuggestSettings(void)
{
	uint32_t romLen = 0;
	uint8_t *rom = read_rom(&romLen);
	const int nofill = rom && romLen >= 6 && memcmp(rom + romLen - 6, "NOFILL", 6) == 0;
	free(rom);
	if (nofill) return "{\"values\": {}, \"note\": \"suggest.nothing\"}";
	char slots[512] = "";
	FILE *f = fopen("slots", "rb");
	if (f) {
		size_t n = fread(slots, 1, sizeof slots - 1, f);
		slots[n] = 0;
		fclose(f);
	}
	/* the note: a key, and with disks in the slot map its arguments (how
	 * many, the first, which also chooses the plural form; the disk speed) */
	char note[160] = "suggest.fill";
	const char *disks = strstr(slots, "\"disk\"");
	if (disks) {
		int count = 0;
		for (const char *p = strchr(disks, '['); p && *p && *p != ']'; p++)
			if (*p == '.') count++;
		FILE *track = fopen("disk1.bin", "rb");
		if (track) fclose(track);
		snprintf(note, sizeof note, "%s\\u001f%d\\u001f%ld", track ? "suggest.fill_disks_track" : "suggest.fill_disks", count,
			wbx_setting_long("diskSpeed", 1));
	}
	/* what reached it, for a test to see: the game the project gave it, its
	 * size, and the fill byte in the project's settings (a frontend ignores it) */
	char name[128] = "";
	f = fopen("rom.name", "rb");
	if (f) {
		size_t n = fread(name, 1, sizeof name - 1, f);
		name[n] = 0;
		fclose(f);
	}
	long size = 0;
	f = name[0] ? fopen(name, "rb") : NULL;
	if (f) {
		fseek(f, 0, SEEK_END);
		size = ftell(f);
		fclose(f);
	}
	snprintf(g_suggestion, sizeof g_suggestion,
		"{\"values\": {\"initFillByte\": 9}, \"note\": \"%s\","
		" \"settings\": [{\"name\": \"gameLogo\", \"display\": \"game_setting.gamelogo\", \"type\": \"enum\","
		" \"options\": [\"off\", \"on\"], \"default\": \"off\", \"sync\": true,"
		" \"description\": \"game_setting.gamelogo.about\"},"
		" {\"name\": \"initFillByte\", \"display\": \"game_setting.not_the_package_s\", \"type\": \"int\", \"default\": 1}],"
		" \"firmware\": [{\"id\": \"gamelogo\", \"display\": \"game_firmware.gamelogo\", \"name\": \"gamelogo.bin\","
		" \"requiredWhen\": {\"setting\": \"gameLogo\", \"is\": \"on\"}},"
		" {\"id\": \"bios\", \"display\": \"game_setting.not_the_package_s\", \"name\": \"other.bin\", \"required\": true}],"
		" \"seen\": \"game %s, %ld bytes, fill %ld\"}",
		note, name[0] ? name : "none", size, wbx_setting_long("initFillByte", 0));
	return g_suggestion;
}

int main(void) { return 0; }
