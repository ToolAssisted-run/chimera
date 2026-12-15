/* test_state_history.cpp - the history's shape, without a machine.
 *
 * A link spans one frame when it is captured and more once the history has
 * thinned it, so "which frames can this produce" stopped being arithmetic on
 * the anchor and became a search. That search, and the file format that has to
 * carry the strides, is what this pins. Capturing and restoring need a sandbox
 * and are proven end to end by the synthetic witness.
 */

#include "../source/state_history.hpp"
#include "../source/greenzone_shape.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <random>
#include <climits>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <unistd.h>
#include <csignal>
#ifndef _WIN32
#include <sys/resource.h>
#endif
#include <map>
#include <string>
#include <new>
#include <vector>
#include <thread>
#include <chrono>
#include <atomic>
#include <cstdlib>
#ifdef __APPLE__
#include <malloc/malloc.h>
#elif !defined(_WIN32)
#include <malloc.h>
#endif

/* What the engine takes from the heap, counted while a test asks (issue 718):
 * every operator new, on any thread. The history's bodies are vectors of
 * bytes, so this sees each one it allocates. */
std::atomic<bool> g_countHeap{ false };
std::atomic<uint64_t> g_heapTaken{ 0 };
void *operator new(std::size_t n)
{
	if (g_countHeap.load(std::memory_order_relaxed)) g_heapTaken.fetch_add(n, std::memory_order_relaxed);
	if (void *p = std::malloc(n != 0 ? n : 1)) return p;
	throw std::bad_alloc();
}

/* The blocks of 16 KB or more given back, counted while a test asks (issue
 * 727): on the thread the test captures on, or on another. Not on Windows,
 * where a body that size is a region of the system's and is not given back
 * through operator delete. */
std::atomic<bool> g_countFrees{ false };
std::thread::id g_capturingThread;
std::atomic<uint64_t> g_bigFreesHere{ 0 }, g_bigFreesElsewhere{ 0 };
static void noteFree(void *p)
{
#ifdef _WIN32
	(void)p;
#else
	if (p == nullptr || !g_countFrees.load(std::memory_order_relaxed)) return;
#ifdef __APPLE__
	const size_t size = malloc_size(p);
#else
	const size_t size = malloc_usable_size(p);
#endif
	if (size < 16 * 1024) return;
	(std::this_thread::get_id() == g_capturingThread ? g_bigFreesHere : g_bigFreesElsewhere).fetch_add(1, std::memory_order_relaxed);
#endif
}
void operator delete(void *p) noexcept { noteFree(p); std::free(p); }
void operator delete(void *p, std::size_t) noexcept { noteFree(p); std::free(p); }

namespace
{

const char kPath[] = "test_state_history.tmp";

void put64(std::vector<uint8_t> &out, uint64_t v)
{
	const uint8_t *p = reinterpret_cast<const uint8_t *>(&v);
	out.insert(out.end(), p, p + sizeof v);
}

void putStr(std::vector<uint8_t> &out, const char *s)
{
	out.insert(out.end(), s, s + std::strlen(s));
}

void write(const std::vector<uint8_t> &bytes)
{
	std::FILE *f = std::fopen(kPath, "wb");
	assert(f != nullptr);
	if (!bytes.empty()) assert(std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size());
	std::fclose(f);
}

/* One segment with an anchor at `anchorFrame` and links landing exactly where
 * `landings` says - which is how a thinned history looks on disk. The layout
 * is ChimeraHistory5's, whatever `magic` says: each body raw length, held
 * length (the same: not packed), bytes. */
std::vector<uint8_t> historyFile(const char *magic, const char *machineId,
	int64_t anchorFrame, const std::vector<int64_t> &landings)
{
	std::vector<uint8_t> out;
	putStr(out, magic);
	put64(out, std::strlen(machineId));
	putStr(out, machineId);
	put64(out, 1);                      /* one segment */
	put64(out, static_cast<uint64_t>(anchorFrame));
	put64(out, 4);                      /* an anchor of four bytes; nothing loads it here */
	put64(out, 4);
	out.insert(out.end(), { 1, 2, 3, 4 });
	put64(out, 0);                      /* and no note */
	put64(out, landings.size());
	for (int64_t at : landings)
	{
		put64(out, static_cast<uint64_t>(at));
		put64(out, 0);                  /* no note */
		put64(out, 2);
		put64(out, 2);
		out.insert(out.end(), { 9, 9 });
	}
	return out;
}

} // namespace

/* ---- a machine small enough to check by hand ----
 *
 * The history's own logic - which landings a band keeps, what a merge does to
 * the tiling, which links a restore walks - can be wrong in ways no core will
 * show you. The synthetic witness cannot: its core rewrites its whole writable
 * set every frame, so every delta fully determines the machine and any
 * subsequence of them lands in the right place. That makes it blind to exactly
 * the mistakes this file is for.
 *
 * So: a machine of numbered cells, where a frame writes only SOME of them. Now
 * a chain that skips a link, or merges the wrong pair, or mislabels where a
 * link lands, produces a machine that differs - and says so.
 *
 * The merge here is the obvious one (union, later value wins) rather than
 * miniBox's. What miniBox's does is its own to prove, and its unit tests do;
 * what is under test here is everything the engine decides around it.
 */
namespace
{

struct Machine
{
	static constexpr size_t kCells = 64;
	uint8_t cell[kCells] = { 0 };
	std::vector<uint8_t> epochBase;      /* the machine as the open epoch found it */
};

Machine g_machine;

using Cells = std::vector<std::pair<uint8_t, uint8_t>>;   /* index -> value, ascending */

/* Zero bytes every state and delta carries after its cells, when a test asks:
 * this machine is 64 bytes, and a body that small packs to nothing or not at
 * all, so a test of packed bodies pads them out to something zstd can bite. */
size_t g_pad = 0;
/* The padding made of bytes that do not pack instead of zeros, when a test
 * needs bodies that stay the size they are. */
bool g_padNoise = false;

/* Kept from call to call, a thread's own: what this fake sandbox takes from
 * the heap is not the history's, and a test counts the history's. */
void readPad(chimera::WbxReadCb cb, uintptr_t ud)
{
	thread_local std::vector<uint8_t> pad;
	if (pad.size() < g_pad) pad.resize(g_pad);
	if (g_pad != 0) cb(ud, pad.data(), g_pad);
}

void writePad(chimera::WbxWriteCb cb, uintptr_t ud)
{
	thread_local std::vector<uint8_t> pad;
	thread_local bool noisy = false;
	if (pad.size() < g_pad || noisy != g_padNoise)
	{
		pad.assign(std::max(pad.size(), g_pad), 0);
		uint32_t x = 2463534242u;   /* xorshift: the same bytes every time, none of them packable */
		if (g_padNoise)
			for (uint8_t &c : pad) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; c = static_cast<uint8_t>(x); }
		noisy = g_padNoise;
	}
	if (g_pad != 0) cb(ud, pad.data(), g_pad);
}

Cells readCells(chimera::WbxReadCb cb, uintptr_t ud)
{
	uint32_t n = 0;
	cb(ud, &n, sizeof n);
	Cells out(n);
	for (auto &c : out) { cb(ud, &c.first, 1); cb(ud, &c.second, 1); }
	readPad(cb, ud);
	return out;
}

void writeCells(chimera::WbxWriteCb cb, uintptr_t ud, const Cells &c)
{
	const uint32_t n = static_cast<uint32_t>(c.size());
	cb(ud, &n, sizeof n);
	for (const auto &e : c) { cb(ud, &e.first, 1); cb(ud, &e.second, 1); }
	writePad(cb, ud);
}

/* Set to have the next delta load refuse, the way a damaged one would. Nothing
 * else here can produce that, and what the history does about it - leave the
 * machine somewhere real rather than half way along a chain - is the point. */
int g_refuseDeltaLoadIn = -1;

/* Set to have the next N captures fail the way a machine out of memory fails.
 * Nothing else here can produce that, and it is the one condition the history
 * is expected to survive rather than report. */
int g_outOfMemoryFor = 0;

/* When set, a capture fails the way a machine does that can hold only so much:
 * once the history holds this many bytes, and until it holds fewer. This is
 * what a computer with less memory than the budget does (issue 577). */
const chimera::StateHistory *g_limitedHistory = nullptr;
uint64_t g_heldLimit = 0;
int64_t g_limitFailures = 0;
void failWhenFull()
{
	if (g_limitedHistory == nullptr || g_limitedHistory->bytes() < g_heldLimit) return;
	g_limitFailures++;
	throw std::bad_alloc();
}

/* Every call that captures: a state, an epoch, a delta, a composition. A
 * history that is off must make none of them - the point of turning it off is
 * that the sandbox does no greenzone work at all. And the epochs alone, which
 * a sparse history must open once per stored frame and not once per frame. */
int64_t g_captureCalls = 0;
int64_t g_epochBegins = 0;

void fakeSaveState(void *, chimera::WbxWriteCb cb, uintptr_t ud, chimera::WbxReturn *r)
{
	g_captureCalls++;
	if (g_outOfMemoryFor > 0) { g_outOfMemoryFor--; throw std::bad_alloc(); }
	failWhenFull();
	*r = {};
	cb(ud, g_machine.cell, Machine::kCells);
	writePad(cb, ud);
}

/* Set to have the Nth whole-machine load from now refuse (0: the next one),
 * after writing part of the machine, as a half load does. */
int g_refuseStateLoadIn = -1;

void fakeLoadState(void *, chimera::WbxReadCb cb, uintptr_t ud, chimera::WbxReturn *r)
{
	*r = {};
	if (g_refuseStateLoadIn == 0)
	{
		g_refuseStateLoadIn = -1;
		g_machine.cell[0] = 0xBA;
		g_machine.cell[1] = 0xD0;
		std::snprintf(r->errorMessage, sizeof r->errorMessage, "memory block load failed");
		return;
	}
	if (g_refuseStateLoadIn > 0) g_refuseStateLoadIn--;
	cb(ud, g_machine.cell, Machine::kCells);
	readPad(cb, ud);
}

void fakeEpochBegin(void *, chimera::WbxReturn *r)
{
	g_captureCalls++;
	g_epochBegins++;
	*r = {};
	g_machine.epochBase.assign(g_machine.cell, g_machine.cell + Machine::kCells);
}

void fakeSaveDelta(void *, bool forward, chimera::WbxWriteCb cb, uintptr_t ud, chimera::WbxReturn *r)
{
	g_captureCalls++;
	if (g_outOfMemoryFor > 0) { g_outOfMemoryFor--; throw std::bad_alloc(); }
	failWhenFull();
	*r = {};
	if (g_machine.epochBase.empty()) { std::snprintf(r->errorMessage, sizeof r->errorMessage, "no epoch"); return; }
	Cells changed;
	for (size_t i = 0; i < Machine::kCells; i++)
	{
		if (g_machine.cell[i] == g_machine.epochBase[i]) continue;
		// forward: as the frame left it. reverse: as the frame found it.
		changed.emplace_back(static_cast<uint8_t>(i), forward ? g_machine.cell[i] : g_machine.epochBase[i]);
	}
	writeCells(cb, ud, changed);
}

void fakeLoadDelta(void *, chimera::WbxReadCb cb, uintptr_t ud, chimera::WbxReturn *r)
{
	*r = {};
	if (g_refuseDeltaLoadIn == 0)
	{
		g_refuseDeltaLoadIn = -1;
		/* a damaged delta is not a no-op: it writes part of the machine and
		 * then gives up, which is exactly what makes this worth containing */
		g_machine.cell[0] = 0xDE;
		g_machine.cell[1] = 0xAD;
		std::snprintf(r->errorMessage, sizeof r->errorMessage, "memory delta apply failed");
		return;
	}
	if (g_refuseDeltaLoadIn > 0) g_refuseDeltaLoadIn--;
	for (const auto &c : readCells(cb, ud)) g_machine.cell[c.first] = c.second;
	g_machine.epochBase.clear();
}

void fakeComposeDelta(chimera::WbxReadCb a, uintptr_t aud, chimera::WbxReadCb b, uintptr_t bud,
	chimera::WbxWriteCb out, uintptr_t oud, chimera::WbxReturn *r)
{
	g_captureCalls++;
	*r = {};
	Cells merged = readCells(a, aud);
	for (const auto &c : readCells(b, bud))
	{
		auto it = std::lower_bound(merged.begin(), merged.end(), c.first,
			[](const std::pair<uint8_t, uint8_t> &e, uint8_t v) { return e.first < v; });
		if (it != merged.end() && it->first == c.first) it->second = c.second;   /* the later wins */
		else merged.insert(it, c);
	}
	writeCells(out, oud, merged);
}

chimera::HostApi fakeHost()
{
	chimera::HostApi api{};
	api.wbx_save_state = fakeSaveState;
	api.wbx_load_state = fakeLoadState;
	api.wbx_epoch_begin = fakeEpochBegin;
	api.wbx_save_delta = fakeSaveDelta;
	api.wbx_load_delta = fakeLoadDelta;
	api.wbx_compose_delta = fakeComposeDelta;
	return api;
}

/* The spill file, whatever it is called: the name carries the process and the
 * instance now, so that two histories handed the same directory cannot open the
 * same file. Tests ask the directory, not the name. */
/* A folder taken away, tried again for a while: on Windows a scanner (the
 * antivirus) may hold a file that was just written for a moment, and the
 * removal fails while it does - "used by another process", in CI. */
void removeTree(const std::filesystem::path &path)
{
	for (int i = 0; i < 50; i++)
	{
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
		if (!ec) return;
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
	std::filesystem::remove_all(path);   /* the last try says why it failed */
}

/* A file's size as a handle opened now sees it. Windows' directory entry,
 * which std::filesystem::file_size reads, lags behind a file another handle
 * still has open for writing (the history's own spill file). */
uint64_t sizeNow(const std::filesystem::path &path)
{
	std::ifstream in(path, std::ios::binary | std::ios::ate);
	assert(in);
	return static_cast<uint64_t>(in.tellg());
}

std::filesystem::path spillFileIn(const std::string &dir)
{
	std::error_code ec;
	for (const auto &entry : std::filesystem::directory_iterator(dir, ec))
	{
		const std::string name = entry.path().filename().string();
		if (name.rfind("history-spill-", 0) == 0) return entry.path();
	}
	return {};
}

/* Every history here keeps the near band's stride at one frame. The history
 * widens that stride when captures take milliseconds (stride_tuner.h, tested
 * in test_stride_tuner.cpp), and on a busy machine a capture of this tiny
 * machine can take that long when its thread is made to wait: the stride then
 * moved in one pass of a comparison and not in the other, and the comparison
 * failed. What these tests check is which frames are kept. */
struct History : chimera::StateHistory
{
	History() { fixNearStride(1); }
};

/* Frame n writes three cells, which cells depending on n - so a delta is a
 * PART of the machine and the order they are applied in matters. */
void advance(int64_t frame)
{
	for (int k = 0; k < 3; k++)
	{
		g_machine.cell[(frame * 7 + k * 11) % Machine::kCells] = static_cast<uint8_t>(frame);
	}
}

} // namespace

int main(void)
{
	std::string error;

	{ // an empty history round trips, and an absent one is a cold cache
		History h;
		assert(h.saveTo(kPath, "machine", error));
		assert(h.loadFrom(kPath, "machine", error));
		assert(h.count() == 0);
		assert(h.nearest(0) == -1);

		std::remove(kPath);
		assert(h.loadFrom(kPath, "machine", error));   /* no file at all is not a failure */
	}

	{ // strides above one: every landing is offered, nothing between them is
		write(historyFile("ChimeraHistory5", "machine", 8, { 10, 12, 16 }));
		History h;
		assert(h.loadFrom(kPath, "machine", error));
		assert(h.count() == 4);                        /* the anchor and three links */

		assert(h.nearest(7) == -1);                    /* before the anchor there is nothing */
		assert(h.nearest(8) == 8);
		assert(h.nearest(9) == 8);                     /* inside a span, not at its end */
		assert(h.nearest(10) == 10);
		assert(h.nearest(11) == 10);
		assert(h.nearest(12) == 12);
		assert(h.nearest(15) == 12);                   /* the four frame span */
		assert(h.nearest(16) == 16);
		assert(h.nearest(1000) == 16);                 /* past the end is the end */
	}

	{ // a history of another machine is dropped rather than refused
		write(historyFile("ChimeraHistory5", "one machine", 0, { 1, 2 }));
		History h;
		assert(h.loadFrom(kPath, "another machine", error));
		assert(h.count() == 0);
	}

	{ // and the states held already stay: a session opens on its first frame,
	  // and one that kept nothing could seek back nowhere (2026-10-29)
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64ull << 20);
		h.capture(0);
		assert(h.count() == 1);
		write(historyFile("ChimeraHistory5", "one machine", 0, { 1, 2 }));
		assert(h.loadFrom(kPath, "another machine", error));
		assert(h.count() == 1 && h.nearest(0) == 0);
		for (const char *older : { "ChimeraHistory1", "ChimeraHistory2", "ChimeraHistory3", "ChimeraHistory4" })
		{
			write(historyFile(older, "machine", 0, { 1, 2 }));   /* a format no longer read */
			error.clear();
			assert(h.loadFrom(kPath, "machine", error) && h.count() == 1 && error.empty());
		}
		write(historyFile("NotAHistory!!!!", "machine", 0, { 1, 2 }));   /* not a history: said, and nothing lost */
		assert(!h.loadFrom(kPath, "machine", error) && h.count() == 1);
	}

	{ // one written in an older format this build still reads is kept (2026-10-18)
		write(historyFile("ChimeraHistory5", "machine#f2", 0, { 1, 2 }));
		History h;
		assert(h.loadFrom(kPath, "machine#f3", error, { "machine#f2" }));
		assert(h.count() == 3);
		assert(h.loadFrom(kPath, "machine#f3", error));   /* and without the list, not taken: */
		assert(h.count() == 3);                            /* what is held stays */
	}

	{ // and so is one an older build wrote: losing a cache costs replaying.
	  // 3 and 4 too, which were still read until 2026-12-15 (no code for old
	  // formats): dropped, with no error
		for (const char *older : { "ChimeraHistory1", "ChimeraHistory2", "ChimeraHistory3", "ChimeraHistory4" })
		{
			write(historyFile(older, "machine", 0, { 1, 2 }));
			History h;
			assert(h.loadFrom(kPath, "machine", error));
			assert(h.count() == 0);
		}
	}

	{ // the id a file was saved under, read without its states
		using SavedId = History::SavedId;
		std::string id = "left from before";
		error.clear();
		std::remove(kPath);
		assert(History::savedId(kPath, id, error) == SavedId::Absent && id.empty() && error.empty());
		for (const char *older : { "ChimeraHistory1", "ChimeraHistory2", "ChimeraHistory3", "ChimeraHistory4" })
		{
			write(historyFile(older, "machine", 0, { 1, 2 }));
			assert(History::savedId(kPath, id, error) == SavedId::Superseded && id.empty() && error.empty());
		}
		for (const char *read : { "ChimeraHistory5" })
		{
			const std::vector<uint8_t> whole = historyFile(read, "machine#movie=1", 0, { 1, 2 });
			write(whole);
			assert(History::savedId(kPath, id, error) == SavedId::Named && id == "machine#movie=1" && error.empty());
			/* its end is all that is asked of the file: cut after the id, it still answers */
			const size_t end = 15 + 8 + id.size();
			write(std::vector<uint8_t>(whole.begin(), whole.begin() + static_cast<long>(end)));
			assert(History::savedId(kPath, id, error) == SavedId::Named && id == "machine#movie=1");
			for (size_t cut : { size_t{0}, size_t{7}, size_t{15}, size_t{22}, size_t{23}, end - 1 })
			{
				write(std::vector<uint8_t>(whole.begin(), whole.begin() + static_cast<long>(cut)));
				error.clear();
				assert(History::savedId(kPath, id, error) == SavedId::Unreadable && !error.empty());
			}
			error.clear();
		}
	}

	{ // something that is not a history at all is worth saying out loud
		write(historyFile("NotAHistory!!!!", "machine", 0, { 1, 2 }));
		History h;
		error.clear();
		assert(!h.loadFrom(kPath, "machine", error));
		assert(!error.empty());
		assert(h.count() == 0);
	}

	{ // links that stand still or go backwards would offer frames they cannot
	  // walk to, so the file is damaged rather than merely odd
		write(historyFile("ChimeraHistory5", "machine", 0, { 4, 4 }));
		History h;
		assert(!h.loadFrom(kPath, "machine", error));
		assert(h.count() == 0);

		write(historyFile("ChimeraHistory5", "machine", 0, { 6, 3 }));
		assert(!h.loadFrom(kPath, "machine", error));
		assert(h.count() == 0);

		write(historyFile("ChimeraHistory5", "machine", 10, { 9 }));
		assert(!h.loadFrom(kPath, "machine", error));
		assert(h.count() == 0);
	}

	{ // a file that stops in the middle is damage, not a short history
		auto bytes = historyFile("ChimeraHistory5", "machine", 0, { 1, 2, 3 });
		bytes.resize(bytes.size() - 5);
		write(bytes);
		History h;
		assert(!h.loadFrom(kPath, "machine", error));
		assert(h.count() == 0);
	}

	{ // Under its budget a greenzone keeps every frame it captured: nothing is
	  // thinned by distance any more (user-decided, 2026-09-15). A 16 GB
	  // greenzone used to sit at 3 GB while long rewinds replayed 1200 frames.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64ull << 20);
		h.bands(2, 6, 3, 12, 1000);   /* the old narrow bands: they must do nothing now */
		h.capture(0);
		for (int64_t f = 1; f <= 120; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}
		assert(h.count() == 121);
		for (int64_t f = 0; f <= 120; f++) assert(h.nearest(f) == f);
	}

	{ // Over its budget it gives frames up toward the shape - bands measured back
	  // from the frontier that double in length, the fullest band giving one up,
	  // never a band's last - and every frame it still offers is one it can
	  // actually produce, with the note of the frame it lands on.
		const chimera::HostApi api = fakeHost();
		const int64_t kFrames = 240;

		/* what those frames weigh kept whole, so the budget below really bites */
		g_machine = Machine{};
		History probe;
		probe.configure(&api, nullptr, 64ull << 20);
		probe.bands(0, 0, 0, 0, 1000);
		probe.capture(0);
		for (int64_t f = 1; f <= kFrames; f++) { probe.beforeAdvance(); advance(f); probe.capture(f); }
		const uint64_t whole = probe.bytes();

		g_machine = Machine{};
		History h;
		const uint64_t budget = whole / 3;
		h.configure(&api, nullptr, budget);
		h.bands(0, 0, 0, 0, 1000);   /* one stretch: every link may be merged */
		h.bandGoal(2);               /* bands of 8, 24, 56, 120, 248 frames */

		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		h.capture(0);
		for (int64_t f = 1; f <= kFrames; f++)
		{
			h.beforeAdvance();
			advance(f);
			const uint8_t note[2] = { static_cast<uint8_t>(f & 0xFF), 0xA5 };
			h.capture(f, note, sizeof note);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
			assert(h.bytes() <= budget);            /* the budget is met at every step */
			assert(h.nearest(0) == 0);              /* frame 0 never goes */
			assert(h.nearest(f) == f);              /* nor the frontier */
		}

		int64_t checked = 0;
		for (int64_t f = 0; f <= kFrames; f++)
		{
			if (h.nearest(f) != f) continue;
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			size_t len = 0;
			const uint8_t *note = h.noteFor(f, len);
			if (f > 0)
			{
				assert(note != nullptr && len == 2);
				assert(note[0] == static_cast<uint8_t>(f & 0xFF) && note[1] == 0xA5);
			}
			checked++;
		}
		assert(checked > 4);
		assert(h.count() < kFrames / 2);            /* it really did thin */
		assert(h.bytes() <= budget);                /* and the budget is met at the end */
	}
	{ // A pinned frame (a marker's) is stored whatever the period or the near
	  // band's stride (owner, 2026-11-08): a history storing every 20th frame
	  // stores frame 33 because it is pinned, and the machine restored there
	  // is frame 33's; with no pin, 33 is not stored. Off (period 0), nothing.
		const chimera::HostApi api = fakeHost();
		for (int pass = 0; pass < 3; pass++)
		{
			g_machine = Machine{};
			History h;
			h.helpers(false);
			h.configure(&api, nullptr, 64ull << 20);
			if (pass == 2) { h.capturePeriod(1); h.maxNearStride(8); }
			else h.capturePeriod(20);
			if (pass != 1) h.pin(33, true);
			std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			h.capture(0);
			for (int64_t f = 1; f <= 60; f++)
			{
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
				h.capture(f);
			}
			if (pass == 1)
			{
				assert(h.nearest(33) == 20);
				continue;
			}
			assert(h.nearest(33) == 33);
			assert(h.restore(33, error));
			assert(std::memcmp(g_machine.cell, truth[33].data(), Machine::kCells) == 0);
		}
	}
	{ // A marker set on the frame the machine stands on (issue 578): with a
	  // period of 20 the machine on frame 45 has no state there, and pinning
	  // 45 stores it at once, the machine restored there being frame 45's.
	  // A pin of a frame the machine is not on stores nothing now. Off
	  // (period 0), a pin on the machine's frame stores it too (issue 660).
		const chimera::HostApi api = fakeHost();
		for (int pass = 0; pass < 2; pass++)
		{
			g_machine = Machine{};
			History h;
			h.helpers(false);
			h.configure(&api, nullptr, 64ull << 20);
			h.capturePeriod(pass == 0 ? 20 : 0);
			std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			h.capture(0);
			for (int64_t f = 1; f <= 45; f++)
			{
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
				h.capture(f);
			}
			assert(h.nearest(45) != 45);
			h.pin(33, true);
			assert(h.nearest(33) != 33);
			h.pin(45, true);
			if (pass == 1) assert(h.nearest(33) != 33);   /* off: 33 is not where the machine is */
			assert(h.nearest(45) == 45);
			if (pass == 1) continue;
			/* the machine runs on from there as before, and 45 comes back as itself */
			for (int64_t f = 46; f <= 60; f++)
			{
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
				h.capture(f);
			}
			assert(h.nearest(60) == 60);
			assert(h.restore(45, error));
			assert(std::memcmp(g_machine.cell, truth[45].data(), Machine::kCells) == 0);
			assert(h.restore(60, error));
			assert(std::memcmp(g_machine.cell, truth[60].data(), Machine::kCells) == 0);
		}
	}
	{ // A marker behind the history's end (user-decided, 2026-12-15). The
	  // history only grows at its end, so a pinned frame the machine stands on
	  // behind it, after a seek back, had no state: it is kept beside the
	  // history as a whole state. Three ways to be behind the end: a period
	  // of 20, the greenzone off (with 90 pinned and stored first), and every
	  // frame with the near band's stride skipping 45. Each time: pinned on
	  // the machine's frame, 45 is offered and restores as itself; pinned
	  // again it takes no second copy; a frame pinned ahead and then played
	  // through (47) is kept too; it comes back from a saved history; an edit
	  // at 45 keeps it and one before drops both.
		const chimera::HostApi api = fakeHost();
		for (int pass = 0; pass < 3; pass++)
		{
			g_machine = Machine{};
			History h;
			h.helpers(false);
			h.configure(&api, nullptr, 64ull << 20);
			if (pass == 0) h.capturePeriod(20);
			if (pass == 2) { h.capturePeriod(1); h.fixNearStride(8); }
			std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			auto step = [&](int64_t f) {
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				if (truth.size() <= static_cast<size_t>(f)) truth.resize(static_cast<size_t>(f) + 1);
				truth[static_cast<size_t>(f)] = at;
				const uint8_t note[2] = { static_cast<uint8_t>(f & 0xFF), 0x5A };
				h.capture(f, note, sizeof note);
			};
			h.capture(0);
			if (pass == 1)
			{
				h.capturePeriod(0);
				h.pin(90, true);
			}
			for (int64_t f = 1; f <= 100; f++) step(f);
			if (pass == 1) assert(h.nearest(100) == 90);
			assert(h.nearest(45) != 45 && h.nearest(47) != 47);
			/* back to the stored frame before 45, and played to it: a replay */
			const int64_t from = h.nearest(44);
			assert(from >= 0 && from < 44);
			assert(h.restore(from, error));
			for (int64_t f = from + 1; f <= 45; f++) step(f);
			assert(h.nearest(45) != 45);
			const uint64_t before = h.bytes();
			const int64_t counted = h.count();
			h.pin(45, true);
			assert(h.nearest(45) == 45);
			assert(h.count() == counted + 1);
			assert(h.bytes() > before);             /* counted in what the history holds */
			const uint64_t once = h.bytes();
			h.unpinAll();                            /* the window pins every marker again */
			h.pin(45, true);
			assert(h.bytes() == once && h.count() == counted + 1);
			/* pinned ahead, then played through */
			h.pin(47, true);
			assert(h.nearest(47) != 47);
			step(46);
			step(47);
			assert(h.nearest(47) == 47);
			/* each restores as itself, and plays on as the movie */
			for (int64_t f : { int64_t{45}, int64_t{47} })
			{
				assert(h.restore(f, error));
				assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
				/* the note the capture was given rides along (a pin gives none) */
				size_t len = 0;
				const uint8_t *note = h.noteFor(f, len);
				if (f == 47) assert(note != nullptr && len == 2 && note[0] == 47 && note[1] == 0x5A);
				else assert(note == nullptr);
			}
			assert(h.restore(45, error));
			step(46);
			assert(std::memcmp(g_machine.cell, truth[46].data(), Machine::kCells) == 0);
			/* saved with the history, and read back */
			assert(h.saveTo("work-history-kept.bin", "fake", error));
			History back;
			back.helpers(false);
			back.configure(&api, nullptr, 64ull << 20);
			assert(back.loadFrom("work-history-kept.bin", "fake", error));
			assert(back.nearest(45) == 45 && back.nearest(47) == 47 && back.count() == h.count());
			assert(back.restore(45, error));
			assert(std::memcmp(g_machine.cell, truth[45].data(), Machine::kCells) == 0);
			{
				size_t len = 0;
				const uint8_t *note = back.noteFor(47, len);
				assert(note != nullptr && len == 2 && note[0] == 47);
			}
			/* a file cut inside those states is damage */
			{
				std::ifstream in("work-history-kept.bin", std::ios::binary);
				std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
				all.resize(all.size() - 3);
				std::ofstream out("work-history-kept.bin", std::ios::binary | std::ios::trunc);
				out.write(all.data(), static_cast<std::streamsize>(all.size()));
			}
			History cut;
			cut.configure(&api, nullptr, 64ull << 20);
			assert(!cut.loadFrom("work-history-kept.bin", "fake", error) && cut.count() == 0);
			std::remove("work-history-kept.bin");
			/* an edit at 45 keeps it, and drops 47; one before 45 drops it */
			h.invalidateAfter(45);
			assert(h.nearest(45) == 45 && h.nearest(47) == 45);
			h.invalidateAfter(44);
			assert(h.nearest(45) != 45);
			if (pass == 1) assert(h.nearest(100) == from);
		}
	}
	{ // Clear Greenzone keeps a pinned frame's kept state, and gives back one
	  // whose frame is no longer pinned (user-decided, 2026-12-15)
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.helpers(false);
		h.configure(&api, nullptr, 64ull << 20);
		h.capturePeriod(20);
		h.capture(0);
		for (int64_t f = 1; f <= 60; f++) { h.beforeAdvance(); advance(f); h.capture(f); }
		assert(h.restore(20, error));
		for (int64_t f = 21; f <= 25; f++) { h.beforeAdvance(); advance(f); h.capture(f); }
		h.pin(25, true);
		for (int64_t f = 26; f <= 30; f++) { h.beforeAdvance(); advance(f); h.capture(f); }
		h.pin(30, true);
		assert(h.nearest(25) == 25 && h.nearest(30) == 30);
		h.pin(30, false);
		h.clearKeeping(60);
		assert(h.nearest(25) == 25 && h.nearest(30) == 25);
		h.clear();
		assert(h.nearest(25) == -1 && h.count() == 0 && h.bytes() == 0);
	}
	{ // A kept state outlives no marker (2026-12-15): a frame unpinned lets its
	  // kept state go at the next frame played, with its bytes, and a save
	  // writes only the pinned ones. The window's way of pinning (every marker
	  // unpinned, then pinned again one by one, the machine's own frame among
	  // them, which captures and evicts in the middle) loses none.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.helpers(false);
		h.configure(&api, nullptr, 64ull << 20);
		h.capturePeriod(20);
		auto step = [&](int64_t f) { h.beforeAdvance(); advance(f); h.capture(f); };
		h.capture(0);
		for (int64_t f = 1; f <= 100; f++) step(f);
		assert(h.restore(40, error));
		for (int64_t f = 41; f <= 45; f++) step(f);
		h.pin(45, true);
		h.pin(47, true);
		h.pin(50, true);
		for (int64_t f = 46; f <= 50; f++) step(f);
		assert(h.nearest(45) == 45 && h.nearest(47) == 47 && h.nearest(50) == 50);
		const uint64_t three = h.bytes();
		const int64_t counted = h.count();
		/* unpinned and pinned again, the machine standing on 50: none lost, none taken twice */
		h.unpinAll();
		h.pin(45, true);
		h.pin(47, true);
		h.pin(50, true);
		step(51);
		assert(h.nearest(45) == 45 && h.nearest(47) == 47 && h.nearest(50) == 50);
		assert(h.bytes() == three && h.count() == counted);
		/* 47 unpinned: kept until a frame is played, and not saved meanwhile */
		h.pin(47, false);
		assert(h.nearest(47) == 47);
		assert(h.saveTo("work-history-unpinned.bin", "fake", error));
		{
			History back;
			back.helpers(false);
			back.configure(&api, nullptr, 64ull << 20);
			assert(back.loadFrom("work-history-unpinned.bin", "fake", error));
			assert(back.nearest(45) == 45 && back.nearest(50) == 50 && back.nearest(47) == 45);
			assert(back.count() == counted - 1);
		}
		std::remove("work-history-unpinned.bin");
		step(52);
		assert(h.nearest(47) == 45 && h.nearest(45) == 45 && h.nearest(50) == 50);
		assert(h.bytes() < three && h.count() == counted - 1);
		/* all unpinned: all go, and the bytes are what the stretches hold */
		h.unpinAll();
		step(53);
		assert(h.nearest(50) == 40 && h.count() == counted - 3);
	}
	{ // A kept state restored behind the history's end leaves no hole
	  // (2026-12-15). Off, 90 stored and then unpinned, the state kept for 45
	  // restored and played on to a marker at 120 past the end: nothing was
	  // skipped, so
	  // the history on again, 90 restored and 91 played, keeps 120.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.helpers(false);
		h.configure(&api, nullptr, 64ull << 20);
		auto step = [&](int64_t f) { h.beforeAdvance(); advance(f); h.capture(f); };
		h.capture(0);
		h.capturePeriod(0);
		h.pin(90, true);
		for (int64_t f = 1; f <= 100; f++) step(f);
		assert(h.nearest(100) == 90);
		/* 90 no longer pinned: played through, it is passed over (Off) and
		 * does not reach the code that would forget the load */
		h.pin(90, false);
		assert(h.restore(0, error));
		for (int64_t f = 1; f <= 45; f++) step(f);
		h.pin(45, true);
		assert(h.nearest(45) == 45);
		assert(h.restore(45, error));
		h.pin(120, true);
		for (int64_t f = 46; f <= 120; f++) step(f);
		assert(h.nearest(125) == 120);
		h.capturePeriod(1);
		assert(h.restore(90, error));
		step(91);
		assert(h.nearest(125) == 120);
	}
	{ // Off, a pinned frame is stored when the machine plays it, and nothing else
	  // is (issue 660): an edit far behind the machine goes back to the nearest
	  // pinned frame instead of frame 0. An edit before it drops it as it drops
	  // any state, and playing it again stores it again. The bytes are counted.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.helpers(false);
		h.configure(&api, nullptr, 64ull << 20);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		auto step = [&](int64_t f) {
			h.beforeAdvance();
			advance(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			if (truth.size() <= static_cast<size_t>(f)) truth.resize(static_cast<size_t>(f) + 1);
			truth[static_cast<size_t>(f)] = at;
			h.capture(f);
		};
		h.capture(0);
		h.capturePeriod(0);
		h.pin(33, true);
		h.pin(50, true);
		const uint64_t bytesAtStart = h.bytes();
		for (int64_t f = 1; f <= 60; f++) step(f);
		assert(h.nearest(32) == 0);
		assert(h.nearest(33) == 33);
		assert(h.nearest(49) == 33);
		assert(h.nearest(60) == 50);
		assert(h.nearest(20) == 0);                   /* an unpinned frame is not stored */
		assert(h.bytes() > bytesAtStart);             /* and what is stored is in the budget's count */
		assert(h.restore(33, error));
		assert(std::memcmp(g_machine.cell, truth[33].data(), Machine::kCells) == 0);
		assert(h.restore(50, error));
		assert(std::memcmp(g_machine.cell, truth[50].data(), Machine::kCells) == 0);
		/* an edit at 40 keeps 33 and drops 50; playing 50 again stores it again */
		h.invalidateAfter(40);
		assert(h.nearest(60) == 33);
		assert(h.restore(33, error));
		for (int64_t f = 34; f <= 55; f++) step(f);
		assert(h.nearest(55) == 50);
		assert(h.restore(50, error));
		assert(std::memcmp(g_machine.cell, truth[50].data(), Machine::kCells) == 0);
		/* an edit at 20 drops both */
		h.invalidateAfter(20);
		assert(h.nearest(60) == 0);
		/* states kept in files outside the history: the nearest at or before a
		 * frame, dropped past an edit, gone when cleared */
		h.external(30, "a.state");
		h.external(45, "b.state");
		assert(h.externalNearest(29) == -1);
		assert(h.externalNearest(44) == 30);
		assert(h.externalNearest(100) == 45);
		assert(h.externalAt(45) != nullptr && *h.externalAt(45) == "b.state");
		h.invalidateAfter(45);
		assert(h.externalNearest(100) == 45);
		h.invalidateAfter(44);
		assert(h.externalNearest(100) == 30);
		h.clearExternal();
		assert(h.externalNearest(100) == -1);
	}
	{ // A budget changed while the history runs (issue 543): it keeps what
	  // it holds, a smaller one thins it down to the new budget at once
	  // (frame 0 and the frontier kept), and a larger one lets it keep every
	  // frame from then on.
		const chimera::HostApi api = fakeHost();
		const int64_t kFrames = 240;
		g_machine = Machine{};
		History probe;
		probe.configure(&api, nullptr, 64ull << 20);
		probe.bands(0, 0, 0, 0, 1000);
		probe.capture(0);
		for (int64_t f = 1; f <= kFrames; f++) { probe.beforeAdvance(); advance(f); probe.capture(f); }
		const uint64_t whole = probe.bytes();

		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64ull << 20);
		h.bands(0, 0, 0, 0, 1000);
		h.bandGoal(2);
		h.capture(0);
		for (int64_t f = 1; f <= kFrames; f++) { h.beforeAdvance(); advance(f); h.capture(f); }
		const int64_t all = h.count();
		assert(all == kFrames + 1);                 /* room for every frame */
		/* a third of what it holds: thinned now, with no frame captured */
		h.setBudget(whole / 3);
		assert(h.budget() == whole / 3);
		assert(h.bytes() <= whole / 3);   /* as the thinning test above holds it */
		assert(h.count() < all);
		assert(h.nearest(0) == 0 && h.nearest(kFrames) == kFrames);
		/* larger again: nothing goes, and the frames that follow are all kept */
		const int64_t thinned = h.count();
		h.setBudget(64ull << 20);
		assert(h.count() == thinned);
		for (int64_t f = kFrames + 1; f <= kFrames + 40; f++) { h.beforeAdvance(); advance(f); h.capture(f); }
		assert(h.count() == thinned + 40);
		/* 0 changes nothing */
		h.setBudget(0);
		assert(h.budget() == (64ull << 20));
	}
	{ // Under its budget, from 95% of it, the history thins a little every
	  // frame, and the merges that takes are worked out on the merger and taken
	  // at the next capture, not made on the capturing thread (issue 482: an N64
	  // delta's merge is milliseconds, and several in one frame stalled the
	  // game). Threaded and in line alike: what is kept, and that every frame it
	  // offers is the frame it was.
		const chimera::HostApi api = fakeHost();
		const int64_t kFrames = 400;
		g_machine = Machine{};
		History probe;
		probe.configure(&api, nullptr, 64ull << 20);
		probe.bands(0, 0, 0, 0, 1000);
		probe.capture(0);
		for (int64_t f = 1; f <= kFrames; f++) { probe.beforeAdvance(); advance(f); probe.capture(f); }
		const uint64_t whole = probe.heldAgainstBudget();

		std::vector<int64_t> keptBy[2];
		for (int pass = 0; pass < 2; pass++)
		{
			const bool threaded = pass == 0;
			g_machine = Machine{};
			History h;
			const uint64_t budget = whole / 2;
			h.configure(&api, nullptr, budget);
			h.helpers(threaded);
			h.bands(0, 0, 0, 0, 1000);
			h.bandGoal(4);
			std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			h.capture(0);
			for (int64_t f = 1; f <= kFrames; f++)
			{
				h.beforeAdvance();
				advance(f);
				h.capture(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
				assert(h.heldAgainstBudget() <= budget);   /* the budget is met at every step */
			}
			const auto costs = h.costs();
			if (costs.mergesHere != 0 || costs.mergesOnMerger < 20)
				std::fprintf(stderr, "%s: %llu merges on the capturing thread, %llu taken from the merger\n",
					threaded ? "threaded" : "in line", (unsigned long long)costs.mergesHere,
					(unsigned long long)costs.mergesOnMerger);
			assert(costs.mergesOnMerger >= 20);   /* it thinned by merging, on the merger */
			assert(costs.mergesHere == 0);        /* and never on the capturing thread */
			assert(h.count() < kFrames / 2);      /* it really did thin */
			for (int64_t f = 0; f <= kFrames; f++)
			{
				if (h.nearest(f) != f) continue;
				keptBy[pass].push_back(f);
				assert(h.restore(f, error));
				assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			}
		}
		assert(keptBy[0] == keptBy[1]);   /* the same frames kept, threaded or not */
	}

	{ // Thinning chooses from what each stretch remembers, and chooses exactly
	  // what looking at every stored frame chooses (issue 696): the same random
	  // run of captures, edits, pins, budgets and clears keeps the same frames
	  // after every step, in one long stretch and in many short ones. In every
	  // mode that thins another way: merges made in line or by the helper
	  // thread, stretches packed, stretches spilled to disk (the newest is then
	  // not thinned), and one frame in three stored.
		const chimera::HostApi api = fakeHost();
		struct Mode { const char *name; bool helpers; const char *spill; size_t pad; int64_t period; uint64_t budget; };
		const Mode modes[] = {
			{ "in line", false, nullptr, 0, 1, 14000 }, { "threaded", true, nullptr, 0, 1, 14000 },
			{ "packed, in line", false, nullptr, 2048, 1, 60000 }, { "packed, threaded", true, nullptr, 2048, 1, 60000 },
			{ "spilling, in line", false, "work-history-thin", 0, 1, 14000 },
			{ "spilling, threaded", true, "work-history-thin", 0, 1, 14000 },
			{ "spilling failed", true, "work-history-thin/not-there", 0, 1, 14000 },
			{ "one in three", true, nullptr, 0, 3, 8000 },
		};
		removeTree("work-history-thin");
		std::filesystem::create_directories("work-history-thin");
		for (const Mode &mode : modes)
		{
			uint64_t checked = 0, quickLooked = 0, fullLooked = 0, onMerger = 0, spilled = 0, packed = 0;
			for (const int64_t spacing : { int64_t{ 1000 }, int64_t{ 12 }, int64_t{ 40 } })
				for (uint32_t seed = 1; seed <= 4; seed++)
				{
					std::vector<std::vector<int64_t>> kept[2];
					for (int pass = 0; pass < 2; pass++)
					{
						g_machine = Machine{};
						g_pad = mode.pad;
						History h;
						h.configure(&api, nullptr, mode.budget);
						h.helpers(mode.helpers);
						if (mode.spill != nullptr) h.spillTo(mode.spill);
						h.quickThinning(pass == 0);
						h.checkThinning(pass == 0);
						h.bands(0, 0, 0, 0, spacing);
						h.bandGoal(1 + seed % 4);
						h.capturePeriod(mode.period);
						std::mt19937 rng(seed);
						h.capture(0);
						int64_t f = 0;
						for (int step = 0; step < 700; step++)
						{
							const uint32_t r = rng() % 200, arg = rng();
							if (r < 6 && f > 20)
							{
								/* back to a frame it holds, and an edit there */
								const int64_t to = h.nearest(f - 1 - static_cast<int64_t>(arg % (f / 2)));
								if (!h.restore(to, error)) { std::fprintf(stderr, "%s: %s\n", mode.name, error.c_str()); assert(false); }
								h.invalidateAfter(to);
								f = to;
							}
							else if (r < 12) h.pin(static_cast<int64_t>(arg % (f + 1)), arg % 3 != 0);
							else if (r < 14) h.unpinAll();
							else if (r < 17) h.setBudget(mode.budget / 2 + arg % mode.budget);
							else if (r == 17 && step > 300 && arg % 4 == 0) h.clearKeeping(f);
							else
							{
								h.beforeAdvance();
								f++;
								advance(f);
								h.capture(f);
							}
							std::vector<int64_t> now;
							for (int64_t k = 0; k <= f; k++) if (h.nearest(k) == k) now.push_back(k);
							kept[pass].push_back(std::move(now));
						}
						(pass == 0 ? quickLooked : fullLooked) += h.costs().thinLooked;
						checked += h.costs().thinChecked;
						assert(h.costs().thinDiffered == 0);
						onMerger += h.costs().mergesOnMerger;
						spilled += h.costs().spilledRaw;
						packed += h.costs().packedRaw;
					}
					for (size_t step = 0; step < kept[0].size(); step++)
						if (kept[0][step] != kept[1][step])
						{
							std::fprintf(stderr, "thinning differs: %s, spacing %lld, seed %u, step %zu\n", mode.name, (long long)spacing,
								seed, step);
							assert(false);
						}
				}
			std::fprintf(stderr, "thinning, %s: the same frames kept, %llu choices checked; looked at %llu, the full way %llu; %llu merges taken from the merger,"
				" %llu bytes spilled, %llu packed\n", mode.name, (unsigned long long)checked, (unsigned long long)quickLooked, (unsigned long long)fullLooked,
				(unsigned long long)onMerger, (unsigned long long)spilled, (unsigned long long)packed);
			/* the mode did what it is here for */
			const bool spills = mode.spill != nullptr && std::filesystem::exists(mode.spill);
			assert((spilled != 0) == spills);
			assert(spills || (checked > 100 && quickLooked < fullLooked && onMerger != 0));
		}
		g_pad = 0;
		removeTree("work-history-thin");
	}

	{ // A full history of many frames looks at few of them for each one captured
	  // (issue 696). A light core fills 4 GB in about 98,000 frames, and looking
	  // at them all, several times a frame, took 7.5 ms of every captured frame.
	  // Counted, not timed.
		const chimera::HostApi api = fakeHost();
		const int64_t kFrames = 12000;
		g_machine = Machine{};
		History probe;
		probe.configure(&api, nullptr, 64ull << 20);
		probe.bands(0, 0, 0, 0, 100);
		probe.capture(0);
		for (int64_t f = 1; f <= kFrames; f++) { probe.beforeAdvance(); advance(f); probe.capture(f); }
		assert(probe.costs().thinLooked == 0);   /* under its budget it looks at none */
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, probe.heldAgainstBudget() * 9 / 10);
		h.helpers(false);
		h.bands(0, 0, 0, 0, 100);
		h.capture(0);
		uint64_t before = 0;
		for (int64_t f = 1; f <= kFrames; f++)
		{
			if (f == kFrames - 200) before = h.costs().thinLooked;
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}
		const uint64_t each = (h.costs().thinLooked - before) / 200;
		std::fprintf(stderr, "thinning a full history of %lld frames looks at %llu of them a capture\n",
			(long long)h.count(), (unsigned long long)each);
		assert(h.count() > 8000 && h.count() < kFrames);
		assert(each > 0 && each < 3000);

		/* The same with every pin taken off and set again at each frame, as the
		 * window does: some markers that stay, and the movie's end, which moves.
		 * Each choice is compared as well */
		before = h.costs().thinLooked;
		h.checkThinning(true);
		for (int64_t f = kFrames + 1; f <= kFrames + 200; f++)
		{
			h.unpinAll();
			for (const int64_t marker : { int64_t{ 0 }, int64_t{ 5000 }, f }) h.pin(marker, true);
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}
		const uint64_t repinned = (h.costs().thinLooked - before) / 200;
		std::fprintf(stderr, "with its pins set again at each frame, %llu of them; %llu choices checked, %llu differed\n",
			(unsigned long long)repinned, (unsigned long long)h.costs().thinChecked, (unsigned long long)h.costs().thinDiffered);
		assert(repinned > 0 && repinned < 3000);
		assert(h.costs().thinChecked > 100 && h.costs().thinDiffered == 0);
	}

	{ // What a frame takes from the C heap once a full history thins (issue 718).
	  //
	  // On Windows the heap took longer to give out a delta the more the
	  // history held: in a virtual machine, storing a frame's delta went from
	  // 0.15 ms to 4.9 ms over 200,000 frames of Mesen, and each merge took 11
	  // ms. Two things changed.
	  // A merge decoded its two links, wrote their union and packed it, each
	  // into a block taken from the heap and given back, and a pack took a
	  // frame bigger than the body it made: now each thread keeps those
	  // buffers, and a merge or a pack takes one block, the size of what it
	  // keeps. And on Windows a block of 16 KB or more (64 KB until issue
	  // 727) is a region of its own (bigBlockNew), not taken from the heap at
	  // all.
	  //
	  // Counted in bytes, not timed, threaded and in line, with bodies padded
	  // to 128 KB: a frame takes less than three times its own delta from the C
	  // heap, and on Windows less than 16 KB.
		chimera::HostApi api = fakeHost();
		/* the pages a delta will hold, as miniBox says them: the delta's room
		 * is then asked for once */
		api.wbx_get_epoch_page_count = [](void *, chimera::WbxReturn *r) {
			*r = {};
			r->data = static_cast<uintptr_t>((g_pad + 2 * Machine::kCells + 4) / 4096 + 1);
		};
		g_pad = 128 * 1024;
		const bool packing = !(getenv("CHIMERA_HISTORY_PACK") != nullptr && getenv("CHIMERA_HISTORY_PACK")[0] == '0');
		for (int pass = 0; pass < 2 && packing; pass++)
		{
			const bool threaded = pass == 0;
			const int64_t kFrames = 4000, kMeasured = 500;
			g_machine = Machine{};
			History h;
			h.configure(&api, nullptr, 4u << 20);
			h.helpers(threaded);
			h.anchorWalkFloor(1);
			h.bands(1000, 1000, 1, 1, 20);   /* a stretch every 20 frames */
			h.capture(0);
			uint64_t merges = 0;
			for (int64_t f = 1; f <= kFrames; f++)
			{
				if (f == kFrames - kMeasured + 1)
				{
					merges = h.costs().mergesOnMerger + h.costs().mergesHere;
					g_heapTaken = 0;
					g_countHeap = true;
				}
				h.beforeAdvance();
				advance(f);
				h.capture(f);
			}
			g_countHeap = false;
			merges = h.costs().mergesOnMerger + h.costs().mergesHere - merges;
			const uint64_t each = g_heapTaken.load() / kMeasured;
			std::fprintf(stderr, "%s: a full history's frame took %llu bytes from the C heap (its delta %zu), %llu merges in %lld frames\n",
				threaded ? "threaded" : "in line", (unsigned long long)each, g_pad, (unsigned long long)merges, (long long)kMeasured);
			assert(merges > static_cast<uint64_t>(kMeasured) / 2);   /* it thinned by merging all along */
#ifdef _WIN32
			assert(each < 16 * 1024);
#else
			assert(each < 3 * g_pad);
#endif
		}
		g_pad = 0;
#ifdef _WIN32
		/* a body of 16 KB or more is a region of the system's; a smaller one is
		 * not. A packed link of a light core is a few dozen KB, and from the
		 * heap such links made it slower as the history aged (issue 727) */
		chimera::StateHistory::Bytes big(1u << 20), packedLink(32 * 1024), small(4096);
		assert(chimera::bigBlockIsRegion(big.data(), big.capacity()));
		assert(chimera::bigBlockIsRegion(packedLink.data(), packedLink.capacity()));
		assert(!chimera::bigBlockIsRegion(small.data(), small.capacity()));
#endif
	}

	{ // The two bodies a merge replaces are given back on the merger, not on the
	  // thread that captures (issue 727). They were given back where the
	  // merge's result was taken in, on the machine's thread at the next
	  // capture: in a Windows 11 virtual machine, with a full 4 GB history of
	  // Mesen, that cost the thread 0.4 ms a capture at frame 120,000 and 3.6
	  // ms by frame 360,000. The packer gives back what it replaced the same
	  // way (issue 548).
	  //
	  // Counted, not timed, threaded, with bodies of 32 KB that do not pack:
	  // the blocks of 16 KB or more given back on another thread, against the
	  // merges taken in. Not on Windows, where such a body is a region of the
	  // system's and is not given back through operator delete.
#ifndef _WIN32
		const chimera::HostApi api = fakeHost();
		g_pad = 32 * 1024;
		g_padNoise = true;
		const int64_t kFrames = 2000, kMeasured = 500;
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 4u << 20);
		h.helpers(true);
		h.anchorWalkFloor(1);
		h.bands(1000, 1000, 1, 1, 20);   /* a stretch every 20 frames */
		h.capture(0);
		g_capturingThread = std::this_thread::get_id();
		uint64_t merges = 0;
		for (int64_t f = 1; f <= kFrames; f++)
		{
			if (f == kFrames - kMeasured + 1)
			{
				merges = h.costs().mergesOnMerger;
				g_bigFreesHere = 0;
				g_bigFreesElsewhere = 0;
				g_countFrees = true;
			}
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}
		g_countFrees = false;
		merges = h.costs().mergesOnMerger - merges;
		std::fprintf(stderr, "a full history took in %llu merges in %lld frames; blocks of 16 KB or more given back: %llu on the"
			" capturing thread, %llu on another\n", (unsigned long long)merges, (long long)kMeasured,
			(unsigned long long)g_bigFreesHere.load(), (unsigned long long)g_bigFreesElsewhere.load());
		assert(merges > static_cast<uint64_t>(kMeasured) / 2);   /* it thinned by merging all along */
		/* Two for each merge, most of them on the merger. Not every one: the
		 * last capture's may still be waiting there, and a body that another
		 * helper (the packer, the writer) still holds is given back where that
		 * helper's job ends, which can be the capturing thread. On a busy CI
		 * runner 754 of 762 were given back elsewhere (2026-12-05), where the
		 * check asked for all but 4. Given back on the capturing thread as
		 * before issue 727, it was 288 of about 760, so three quarters still
		 * tells the two apart. */
		assert(g_bigFreesElsewhere.load() * 4 >= 2 * merges * 3);
		g_pad = 0;
		g_padNoise = false;
#endif
	}

	{ // A budget too small for even one snapshot in every band is MISSED rather
	  // than a band emptied: whatever the budget, every band behind the frontier
	  // still holds a frame to replay from (user-decided, 2026-09-15).
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64);   /* less than the anchor alone */
		h.bands(0, 0, 0, 0, 1000);
		h.bandGoal(1);                    /* bands of 4, 12, 28, 60, 124, 252 frames */
		const int64_t kFrames = 240;
		h.capture(0);
		for (int64_t f = 1; f <= kFrames; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}
		assert(h.bytes() > 64);           /* missed, and knowingly */
		assert(h.nearest(0) == 0);
		assert(h.nearest(kFrames) == kFrames);
		std::vector<int64_t> members;
		for (int64_t f = 1; f < kFrames; f++)   /* frame 0 and the frontier are kept on their own account */
		{
			if (h.nearest(f) != f) continue;
			const int band = CeGreenzoneShape::bandOf(kFrames - f, 4, 1);
			if (static_cast<size_t>(band) >= members.size()) members.resize(static_cast<size_t>(band) + 1, 0);
			members[static_cast<size_t>(band)]++;
		}
		/* The tail stays exponential even when the budget cannot be met: between
		 * any two frames it keeps, the gap is at most twice the width of the band
		 * the older one is in. A band can be empty for a moment - its one frame
		 * ages into the next before another arrives - but never a run of them:
		 * counting frame 0 and the frontier as members once collapsed this to
		 * just those two frames, a gap of the whole run. */
		std::vector<int64_t> kept;
		for (int64_t f = 0; f <= kFrames; f++) if (h.nearest(f) == f) kept.push_back(f);
		assert(kept.size() >= 5);
		for (size_t i = 0; i + 1 < kept.size(); i++)
		{
			const int band = CeGreenzoneShape::bandOf(kFrames - kept[i], 4, 1);
			const int64_t width = CeGreenzoneShape::bandEnd(band, 4, 1) - (band == 0 ? 0 : CeGreenzoneShape::bandEnd(band - 1, 4, 1));
			assert(kept[i + 1] - kept[i] <= 2 * width);
		}
		/* and it did thin as far as the rule lets it: at most two in any band */
		for (int64_t m : members) assert(m <= 2);
	}

	{ // A pinned frame stays reachable however hard the budget thins around it -
	  // the marker somebody wants to jump to instantly.
		const chimera::HostApi api = fakeHost();
		const int64_t kFrames = 240;
		g_machine = Machine{};
		History probe;
		probe.configure(&api, nullptr, 64ull << 20);
		probe.bands(0, 0, 0, 0, 1000);
		probe.capture(0);
		for (int64_t f = 1; f <= kFrames; f++) { probe.beforeAdvance(); advance(f); probe.capture(f); }
		const uint64_t budget = probe.bytes() / 4;

		const int64_t wanted[] = { 7, 13, 31, 55 };
		const auto run = [&](chimera::StateHistory &h, bool pin, std::vector<std::array<uint8_t, Machine::kCells>> &truth) {
			g_machine = Machine{};
			h.configure(&api, nullptr, budget);
			h.bands(0, 0, 0, 0, 1000);
			h.bandGoal(2);
			if (pin) for (int64_t f : wanted) h.pin(f, true);
			truth.assign(1, {});
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			h.capture(0);
			for (int64_t f = 1; f <= kFrames; f++)
			{
				h.beforeAdvance();
				advance(f);
				h.capture(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
			}
		};

		History h;
		std::vector<std::array<uint8_t, Machine::kCells>> truth;
		run(h, true, truth);
		for (int64_t f : wanted)
		{
			assert(h.nearest(f) == f);      /* still there */
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
		}

		/* and unpinned, the budget has them: the pin was doing the work, not luck */
		History loose;
		std::vector<std::array<uint8_t, Machine::kCells>> looseTruth;
		run(loose, false, looseTruth);
		int64_t survived = 0;
		for (int64_t f : wanted) if (loose.nearest(f) == f) survived++;
		assert(survived < 4);
	}


	{ // A history whose links have been merged still survives a round trip to
	  // disk, landings and all.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};

		History h;
		h.configure(&api, nullptr, 64ull << 20);
		h.bands(2, 6, 3, 12, 1000);
		h.capture(0);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		for (int64_t f = 1; f <= 60; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
		}
		assert(h.saveTo(kPath, "fake", error));

		History back;
		back.configure(&api, nullptr, 64ull << 20);
		assert(back.loadFrom(kPath, "fake", error));
		assert(back.count() == h.count());
		for (int64_t f = 0; f <= 60; f++)
		{
			if (back.nearest(f) != f) continue;
			assert(back.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
		}
	}

	{ // A spill that cannot be written says so, and carries on. The history's
	  // fallback is to thin in memory, which is right and completely silent -
	  // from a piano roll it looks like the greenzone going sparse for no
	  // reason, so the fact has to be somewhere a frontend can ask for it.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};

		History h;
		h.configure(&api, nullptr, 512);
		h.bands(2, 6, 3, 12, 8);
		/* a directory that is not there: fopen fails exactly as it does on a
		 * disk with nothing left, without needing one */
		h.spillTo("work-history-nowhere/nor-here");
		h.capture(0);
		assert(!h.spillFailed());   /* nothing has been asked of it yet */

		for (int64_t f = 1; f <= 60; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}

		assert(h.spillFailed());
		assert(h.bytes() <= 512);          /* it kept its budget the other way */
		assert(h.count() > 0);             /* and it is still a history */
		assert(h.nearest(60) == 60);       /* with the work still in it */

		/* somewhere it can write is a fresh chance, and the flag says so */
		std::filesystem::create_directories("work-history-elsewhere");
		h.spillTo("work-history-elsewhere");
		assert(!h.spillFailed());
		/* its spill file let go first: Windows will not remove a file held open */
		h.spillTo(nullptr);
		removeTree("work-history-elsewhere");
	}

#ifndef _WIN32
	// (POSIX only: Windows has no cap on a process's file size to make the
	// write fail with)
	{ // A spill whose WRITE fails - the file opened, then the disk filled - gives
	  // its stretch back whole. The writer used to throw the stretch's bodies
	  // away before saying the write had failed, so the stretch came back empty
	  // and its frames could not be restored. A cap on file size makes every
	  // write to the spill file fail.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		std::filesystem::create_directories("work-history-capped");

		History h;
		h.configure(&api, nullptr, 512);
		h.bands(2, 6, 3, 12, 8);
		h.spillTo("work-history-capped");
		struct rlimit old;
		assert(getrlimit(RLIMIT_FSIZE, &old) == 0);
		struct rlimit capped = old;
		capped.rlim_cur = 1;
		void (*prev)(int) = std::signal(SIGXFSZ, SIG_IGN);
		assert(setrlimit(RLIMIT_FSIZE, &capped) == 0);
		h.capture(0);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		for (int64_t f = 1; f <= 60; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
		}
		std::string waited;
		h.saveWait(waited);   /* every write reported, and taken in */
		assert(setrlimit(RLIMIT_FSIZE, &old) == 0);
		std::signal(SIGXFSZ, prev);

		assert(h.spillFailed());
		int64_t restored = 0;
		for (int64_t f = 0; f <= 60; f++)
		{
			if (h.nearest(f) != f) continue;
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			restored++;
		}
		assert(restored > 0);
		removeTree("work-history-capped");
	}
#endif

	{ // Running out of memory halves the budget instead of ending the session.
	  //
	  // The history is the biggest thing Chimera holds that it does not need, so
	  // it is where the end of memory is met first - and a greenzone that has
	  // quietly become half as deep is a run that continues, where a throw out of
	  // a capture is a session lost.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};

		History h;
		/* high enough that four halvings still clear the floor */
		h.configure(&api, nullptr, 1024ull * 1024 * 1024);
		h.bands(2, 6, 3, 12, 8);
		h.capture(0);
		const uint64_t before = h.budget();

		/* one failure: the budget goes to what the history held, not
		 * to a fraction of what was set, and the capture is tried again. Here
		 * the history holds little (one state, a few hundred bytes), so the
		 * floor is what it lands on. */
		g_outOfMemoryFor = 1;
		h.beforeAdvance();
		advance(1);
		h.capture(1);
		assert(g_outOfMemoryFor == 0);        /* it was answered */
		assert(h.budget() < before);
		assert(h.budget() != 0);              /* and never off: zero is "no history" */

		/* the frame that provoked it is stored, because the last try succeeded */
		assert(h.nearest(1) == 1);

		/* and it stops at the floor rather than going towards nothing */
		g_outOfMemoryFor = 1000;
		h.beforeAdvance();
		advance(2);
		h.capture(2);
		assert(h.budget() >= 1);
		assert(g_outOfMemoryFor > 0);         /* it gave up rather than spin */
		g_outOfMemoryFor = 0;
	}

	{ // A computer that holds less than the budget: the budget lands near what
	  // it held, a clear keeps that, a new budget replaces it, and the
	  // greenzone then keeps states at the period it was set to (issue 577).
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};

		History h;
		const uint64_t kSet = 64ull * 1024 * 1024;   /* far more than the "computer" holds */
		h.configure(&api, nullptr, kSet);
		h.smallestBudget(1024);
		h.bands(2, 6, 3, 12, 8);
		h.capturePeriod(2);
		g_limitedHistory = &h;
		g_heldLimit = 2000;                           /* what this computer can hold */
		g_limitFailures = 0;
		for (int64_t f = 0; f < 3000; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}
		fprintf(stderr, "[test] limit %llu: failures %lld, budget %llu, held %llu, states %lld\n",
			(unsigned long long)g_heldLimit, (long long)g_limitFailures,
			(unsigned long long)h.budget(), (unsigned long long)h.bytes(), (long long)h.count());
		assert(g_limitFailures > 0);                 /* memory did run out */
		const uint64_t fit = h.budget();
		/* near what was held when it failed (the limit), not a fraction of the
		 * 64 MB set and not the floor. Halving from 64 MB takes the limit
		 * down by half at a time and lands at 1 KB: this must be above. */
		assert(fit <= g_heldLimit);
		assert(fit >= g_heldLimit / 2);
		assert(h.budgetSet() == kSet);
		assert(h.bytes() <= g_heldLimit);

		/* a clear keeps the fit; it does not give back the 64 MB */
		h.clearKeeping(2999);
		assert(h.budget() == fit);
		/* and the same budget applied again (another setting changed) keeps it */
		h.setBudget(kSet);
		assert(h.budget() == fit);

		/* the period is kept: every second frame from here on is stored, and
		 * the run did not run out again while it filled the fit */
		const int64_t failures = g_limitFailures;
		for (int64_t f = 3000; f < 3040; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
			if (f % 2 == 0) assert(h.nearest(f) == f);
			else assert(h.nearest(f) == f - 1);
		}
		assert(g_limitFailures == failures);
		assert(h.budget() == fit);

		/* a new value from the person is taken whole, even above the fit */
		h.setBudget(kSet / 2);
		assert(h.budget() == kSet / 2);
		h.clearKeeping(3039);
		assert(h.budget() == kSet / 2);
		g_limitedHistory = nullptr;
	}

	{ // The spill file has a budget of its own, and the oldest goes first.
	  //
	  // The memory budget is met by MOVING bytes to disk, so without this one
	  // half of what a history costs was bounded and the other half was not: six
	  // thousand Game Boy frames put 1.5GB in the file and nothing ever took any
	  // of it back.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};

		removeTree("work-history-disk");
		std::filesystem::create_directories("work-history-disk");
		History h;
		h.configure(&api, nullptr, 512);
		h.bands(2, 6, 3, 12, 8);
		h.spillTo("work-history-disk");
		const uint64_t kDisk = 8192;   /* what the FILE may weigh */
		h.diskBudget(kDisk);
		h.capture(0);
		for (int64_t f = 1; f <= 400; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
			/* held every frame, not merely at the end: a limit that is only true
			 * once is a limit nobody can rely on while they work */
			assert(h.diskBytes() <= kDisk / 2);
		}
		/* and the FILE is held too, not just the count of what is live in it -
		 * dropping the oldest without reclaiming the room it held would be a
		 * limit on paper only */
		h.flushWrites();
		const uint64_t onDisk = sizeNow(spillFileIn("work-history-disk"));
		assert(onDisk <= kDisk);   /* the number given, on the number `ls` shows */
		/* and the budget counts the FILE: what is live in it is part of it */
		assert(h.diskBytes() <= onDisk);

		/* what is left still works: the newest frames are reachable, which is
		 * the half of the run the oldest was dropped to protect */
		assert(h.restore(h.nearest(400), error));
		assert(h.nearest(1) < h.nearest(400));

		/* and no limit means no limit - the behaviour a year of runs had */
		History u;
		u.configure(&api, nullptr, 512);
		u.bands(2, 6, 3, 12, 8);
		removeTree("work-history-nolimit");
		std::filesystem::create_directories("work-history-nolimit");
		u.spillTo("work-history-nolimit");
		u.capture(0);
		for (int64_t f = 1; f <= 400; f++) { u.beforeAdvance(); advance(f); u.capture(f); }
		/* the same run with no limit keeps everything it ever spilled, which is
		 * the behaviour this budget exists to bound */
		u.flushWrites();
		fprintf(stderr, "  [disk budget] bounded %llu, unbounded %llu\n",
			(unsigned long long)h.diskBytes(), (unsigned long long)u.diskBytes());
		assert(u.diskBytes() > h.diskBytes());
	}
	removeTree("work-history-disk");
	removeTree("work-history-nolimit");

	{ // A budget too small to hold the run: the far end goes to disk, and the
	  // frames out there are still frames the history can produce.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};

		std::filesystem::create_directories("work-history-spill");
		History h;
		/* small enough that it must spill within a few segments, and anchors
		 * often enough that there are segments to spill */
		h.configure(&api, nullptr, 512);
		h.bands(2, 6, 3, 12, 8);
		h.spillTo("work-history-spill");
		h.capture(0);

		const int64_t kFrames = 120;
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		for (int64_t f = 1; f <= kFrames; f++)
		{
			h.beforeAdvance();
			advance(f);
			const uint8_t note[2] = { static_cast<uint8_t>(f & 0xFF), 0xA5 };
			h.capture(f, note, sizeof note);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
		}

		/* it really did spill, or this proves only that nothing broke. The
		 * FILE is asked rather than the history, so the writer has to have
		 * caught up first - it is allowed to lag, and everything that needs
		 * the bytes waits for them on its own. */
		h.flushWrites();
		assert(!spillFileIn("work-history-spill").empty());
		assert(h.bytes() <= 512);
		assert(sizeNow(spillFileIn("work-history-spill")) > 512);

		/* an early frame, which can only be out on disk by now */
		const int64_t old = h.nearest(12);
		assert(old >= 0 && old <= 12);
		assert(h.restore(old, error));
		assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(old)].data(), Machine::kCells) == 0);

		/* and every frame it offers, wherever it is being kept */
		int64_t checked = 0;
		for (int64_t f = 0; f <= kFrames; f++)
		{
			if (h.nearest(f) != f) continue;
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			checked++;
		}
		assert(checked > 4);

		/* a saved history carries the spilled stretches through, and what comes
		 * back produces the same frames */
		assert(h.saveTo(kPath, "fake", error));
		History back;
		back.configure(&api, nullptr, 64ull << 20);
		assert(back.loadFrom(kPath, "fake", error));
		for (int64_t f = 0; f <= kFrames; f++)
		{
			if (h.nearest(f) != f) continue;
			assert(back.nearest(f) == f);
			assert(back.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			/* the notes came through the spill file and the saved history alike */
			size_t len = 0;
			const uint8_t *note = back.noteFor(f, len);
			if (f == 0) continue;
			assert(note != nullptr && len == 2);
			assert(note[0] == static_cast<uint8_t>(f & 0xFF) && note[1] == 0xA5);
		}
	}
	{ // A stretch spilled before the far band reached it is settled onto the far
	  // grid once the band does: read back, composed a few merges a frame, and
	  // rewritten. The same run with a far stride of one - keep everything -
	  // is the control: it offers more old frames and weighs more on disk.
		const chimera::HostApi api = fakeHost();
		auto run = [&](const char *dir, int64_t farStride, chimera::StateHistory &h,
			std::vector<std::array<uint8_t, Machine::kCells>> &truth, uint64_t budget = 512)
		{
			g_machine = Machine{};
			removeTree(dir);
			std::filesystem::create_directories(dir);
			h.configure(&api, nullptr, budget);
			h.bands(2, 6, 3, farStride, 8);
			h.spillTo(dir);
			h.capture(0);
			truth.assign(1, {});
			for (int64_t f = 1; f <= 160; f++)
			{
				h.beforeAdvance();
				advance(f);
				h.capture(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
			}
		};
		History settled, dense;
		std::vector<std::array<uint8_t, Machine::kCells>> truthS, truthD;
		run("work-history-settle", 12, settled, truthS);
		run("work-history-settle-control", 1, dense, truthD);

		/* the far band - everything older than near + mid - offers fewer frames
		 * once settled, and the file is lighter for it. "The file" is what has
		 * been written: the disk count is taken when the writer reports, so both
		 * wait for their writers before they are weighed against each other. */
		settled.flushWrites();
		dense.flushWrites();
		int64_t offeredS = 0, offeredD = 0;
		for (int64_t f = 8; f < 160 - 2 - 6 - 8; f++)
		{
			if (settled.nearest(f) == f) offeredS++;
			if (dense.nearest(f) == f) offeredD++;
		}
		assert(offeredS > 0 && offeredS < offeredD);
		assert(settled.diskBytes() < dense.diskBytes());

		/* and every frame either still offers is exact, wherever it is kept */
		for (int64_t f = 0; f <= 160; f++)
		{
			if (settled.nearest(f) == f)
			{
				assert(settled.restore(f, error));
				assert(std::memcmp(g_machine.cell, truthS[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			}
			if (dense.nearest(f) == f)
			{
				assert(dense.restore(f, error));
				assert(std::memcmp(g_machine.cell, truthD[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			}
		}

		/* A stretch whose anchor is bigger than the whole memory budget is left
		 * as it is: settling decodes the anchor whole, outside the budget. With
		 * a budget smaller than one anchor, settling changes nothing - the run
		 * offers what the same run that keeps everything offers. */
		History tight, tightDense;
		std::vector<std::array<uint8_t, Machine::kCells>> truthT, truthTD;
		run("work-history-settle-tight", 12, tight, truthT, Machine::kCells / 2);
		run("work-history-settle-tight-control", 1, tightDense, truthTD, Machine::kCells / 2);
		tight.flushWrites();
		tightDense.flushWrites();
		for (int64_t f = 0; f <= 160; f++) assert(tight.nearest(f) == tightDense.nearest(f));
	}
	removeTree("work-history-settle");
	removeTree("work-history-settle-control");
	removeTree("work-history-settle-tight");
	removeTree("work-history-settle-tight-control");

	{ // Clear Greenzone (issue 564): what the history holds is given back, but
	  // frame 0, the pinned frames and the machine's frame each still restore
	  // exactly - one of them in a stretch on disk - and the history goes on
	  // storing from the machine's frame afterwards.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		removeTree("work-history-clear");
		std::filesystem::create_directories("work-history-clear");
		History h;
		h.configure(&api, nullptr, 64ull << 20);
		h.bands(2, 6, 3, 12, 8);
		h.spillTo("work-history-clear");
		h.capture(0);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		auto run = [&](int64_t to) {
			for (int64_t f = static_cast<int64_t>(truth.size()); f <= to; f++)
			{
				h.beforeAdvance();
				advance(f);
				h.capture(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
			}
		};
		/* the markers' frames, pinned as TAStudio pins them */
		h.pin(5, true);
		h.pin(37, true);
		h.pin(70, true);
		run(100);
		/* the first stretches to disk, as a full budget would put them */
		h.setBudget(512);
		h.setBudget(64ull << 20);
		const int64_t countBefore = h.count();
		const uint64_t bytesBefore = h.bytes();
		h.clearKeeping(100);
		std::fprintf(stderr, "clear: %lld frames and %llu bytes before, %lld and %llu after\n", static_cast<long long>(countBefore),
			static_cast<unsigned long long>(bytesBefore), static_cast<long long>(h.count()), static_cast<unsigned long long>(h.bytes()));
		assert(h.count() < countBefore / 3 && h.bytes() <= bytesBefore);
		for (const int64_t f : {int64_t{0}, int64_t{5}, int64_t{37}, int64_t{70}, int64_t{100}})
		{
			assert(h.nearest(f) == f);
		}
		/* the rest gone: what is left is the kept frames and the starts of their stretches */
		assert(h.count() <= 5 + h.anchors());
		/* from the machine's frame the history stores on, and every kept frame and a new one restore exactly */
		run(110);
		assert(h.nearest(110) == 110);
		for (const int64_t f : {int64_t{110}, int64_t{0}, int64_t{5}, int64_t{37}, int64_t{70}, int64_t{100}, int64_t{105}})
		{
			const int64_t at = h.nearest(f);
			assert(at >= 0 && h.restore(at, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(at)].data(), Machine::kCells) == 0);
		}
	}
	removeTree("work-history-clear");

	{ // An edit that lands on the last frame of a spilled stretch starts a new
	  // stretch. A delta pushed onto the spilled one would sit in memory while
	  // every restore reads the file, where the old timeline's links still are.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		removeTree("work-history-edit");
		std::filesystem::create_directories("work-history-edit");
		History h;
		h.configure(&api, nullptr, 512);
		h.bands(2, 6, 3, 12, 8);
		h.spillTo("work-history-edit");
		h.capture(0);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		for (int64_t f = 1; f <= 40; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
		}
		/* frame 8 closes the first stretch, which a 512 byte budget has spilled */
		assert(h.nearest(8) == 8);
		assert(h.restore(8, error));
		/* an edit says so: a capture of a frame the history already reaches past
		 * is a replay, and keeps what is ahead */
		h.invalidateAfter(8);
		h.beforeAdvance();
		g_machine.cell[3] ^= 0x5C;   /* the edit */
		advance(9);
		std::array<uint8_t, Machine::kCells> edited{};
		std::memcpy(edited.data(), g_machine.cell, Machine::kCells);
		h.capture(9);
		assert(h.nearest(INT64_MAX) == 9);
		/* back to 8 and forward to the edited 9: the old 9 must not come back */
		assert(h.restore(8, error));
		assert(std::memcmp(g_machine.cell, truth[8].data(), Machine::kCells) == 0);
		assert(h.restore(9, error));
		assert(std::memcmp(g_machine.cell, edited.data(), Machine::kCells) == 0);

		/* and a saved history does not carry what the edit removed: an edit
		 * inside a spilled stretch, then save and load */
		const int64_t cut = h.nearest(6);   /* a landing the bands kept inside the first stretch */
		assert(cut >= 0 && cut <= 6);
		assert(h.restore(cut, error));
		h.invalidateAfter(cut);
		assert(h.nearest(INT64_MAX) == cut);
		assert(h.saveTo(kPath, "fake", error));
		History back;
		back.configure(&api, nullptr, 64ull << 20);
		assert(back.loadFrom(kPath, "fake", error));
		assert(back.nearest(INT64_MAX) == cut);
		assert(back.restore(cut, error));
		assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(cut)].data(), Machine::kCells) == 0);
	}
	removeTree("work-history-edit");

	{ // A chain that will not walk leaves the machine on a frame that DID exist,
	  // says which, and gives up the stretch - rather than leaving a machine
	  // that never existed for the session to record a movie against.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64ull << 20);
		h.bands(4, 8, 1, 1, 1000);   /* one long stretch, every landing kept */
		h.capture(0);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		for (int64_t f = 1; f <= 30; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
		}
		/* the fourth delta of the walk refuses */
		g_refuseDeltaLoadIn = 3;
		int64_t landed = -1;
		assert(!h.restore(25, error, &landed));
		assert(landed == 0);                                   /* the anchor it walked from */
		assert(std::memcmp(g_machine.cell, truth[0].data(), Machine::kCells) == 0);
		assert(g_refuseDeltaLoadIn == -1);
		/* and the stretch is gone rather than waiting to fail again */
		assert(h.count() == 0);
		assert(h.nearest(25) == -1);
		g_refuseDeltaLoadIn = -1;
	}

	{ // When the stretch's anchor will not load either, the machine goes back
	  // onto an earlier stretch's anchor, the nearest that loads, rather than
	  // being left a mix of two (owner's decision, 2026-10-18).
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64ull << 20);
		h.bands(4, 8, 1, 1, 10);   /* a stretch every ten frames */
		h.capture(0);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		for (int64_t f = 1; f <= 30; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
		}
		const int64_t anchor = h.nearest(25) - (h.nearest(25) % 10);
		assert(anchor >= 10);
		/* the walk's first delta refuses, and then so does the anchor's reload */
		g_refuseDeltaLoadIn = 0;
		g_refuseStateLoadIn = 1;
		int64_t landed = -1;
		assert(!h.restore(25, error, &landed));
		assert(g_refuseStateLoadIn == -1 && g_refuseDeltaLoadIn == -1);
		std::printf("history: an anchor that would not reload, at %lld: landed on %lld\n",
			(long long)anchor, (long long)landed);
		assert(landed >= 0 && landed < anchor);
		assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(landed)].data(), Machine::kCells) == 0);
		g_refuseDeltaLoadIn = -1;
		g_refuseStateLoadIn = -1;
	}

	{ // A core that dies while it is told a state is coming (StateSaving): the
	  // capture stores nothing - a dead machine is not a frame (2026-10-18).
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64ull << 20);
		bool dies = false;
		h.beforeState([&dies] { return !dies; });
		h.capture(0);
		h.beforeAdvance();
		advance(1);
		h.capture(1);
		assert(h.nearest(1) == 1);
		h.beforeAdvance();
		advance(2);
		dies = true;
		h.capture(2);
		assert(h.nearest(2) == 1);   /* frame 2 not stored */
	}

	{ // Frame zero is always reachable, whatever the budgets do. Going back to a
	  // frame the greenzone no longer covers means starting from the beginning
	  // and replaying, and that is only possible if the beginning is still
	  // there; the encode path says so in as many words. The disk budget used to
	  // drop the oldest stretch in the file whichever it was, the first one
	  // included, and then nothing could reach the early movie at all.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		removeTree("work-history-zero");
		std::filesystem::create_directories("work-history-zero");
		History h;
		h.configure(&api, nullptr, 256);            /* tiny: it must spill at once */
		h.bands(2, 6, 3, 12, 6);
		h.spillTo("work-history-zero");
		h.diskBudget(4096);                          /* and the file must overflow too */
		std::array<uint8_t, Machine::kCells> atZero{};
		std::memcpy(atZero.data(), g_machine.cell, Machine::kCells);
		h.capture(0);
		for (int64_t f = 1; f <= 400; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
			assert(h.nearest(0) == 0);           /* at every step, not just the end */
		}
		assert(h.restore(0, error));
		assert(std::memcmp(g_machine.cell, atZero.data(), Machine::kCells) == 0);

		/* and the frames it does keep are spread over the run rather than all
		 * huddled at the end: going back to the middle must not mean replaying
		 * everything from zero */
		int64_t covered = 0;
		for (int64_t f = 0; f <= 400; f += 20)
		{
			if (h.nearest(f) >= 0 && f - h.nearest(f) <= 100) covered++;
		}
		assert(covered >= 12);
	}
	removeTree("work-history-zero");

	{ // Spill files a dead session left behind are swept when a history is
	  // pointed at the directory: they are named for the process that made
	  // them, so nothing else would ever remove them, and they are gigabytes.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		removeTree("work-history-stale");
		std::filesystem::create_directories("work-history-stale");
		{
			std::ofstream dead("work-history-stale/history-spill-999999-1.bin");
			dead << "what a session that died left";
		}
		{
			std::ofstream other("work-history-stale/keep-me.bin");
			other << "not a spill file";
		}
		History h;
		h.configure(&api, nullptr, 512);
		h.bands(2, 6, 3, 12, 8);
		h.spillTo("work-history-stale");
		assert(!std::filesystem::exists("work-history-stale/history-spill-999999-1.bin"));
		assert(std::filesystem::exists("work-history-stale/keep-me.bin"));

		/* and the one this history is using is not swept from under it */
		h.capture(0);
		for (int64_t f = 1; f <= 60; f++) { h.beforeAdvance(); advance(f); h.capture(f); }
		const auto mine = spillFileIn("work-history-stale");
		assert(!mine.empty());
		h.spillTo("work-history-stale");                 /* the same directory again */
		assert(std::filesystem::exists(mine));
		assert(h.nearest(0) == 0 && h.restore(0, error));
	}
	removeTree("work-history-stale");

	{ // Turning the greenzone on again - a budget changed, a project reattached -
	  // starts from nothing, the spill file included. It used to keep the file
	  // open and its live count, so the disk budget was then held against
	  // stretches that no longer existed and the room was never given back.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		removeTree("work-history-again");
		std::filesystem::create_directories("work-history-again");
		History h;
		h.configure(&api, nullptr, 512);
		h.bands(2, 6, 3, 12, 8);
		h.spillTo("work-history-again");
		h.capture(0);
		for (int64_t f = 1; f <= 60; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}
		h.flushWrites();
		assert(h.diskBytes() > 0);
		assert(!spillFileIn("work-history-again").empty());

		h.configure(&api, nullptr, 4096);
		assert(h.count() == 0);
		assert(h.bytes() == 0);
		assert(h.diskBytes() == 0);           /* nothing is out there any more */
		assert(spillFileIn("work-history-again").empty());
		/* and it works from cold: a fresh anchor, frames, and every one exact */
		g_machine = Machine{};
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		h.capture(0);
		for (int64_t f = 1; f <= 40; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
		}
		for (int64_t f = 0; f <= 40; f++)
		{
			if (h.nearest(f) != f) continue;
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
		}
	}
	removeTree("work-history-again");

	{ // The history under random use, against the truth. Every other block asks
	  // one question of one path; this asks the only one that matters of all
	  // of them at once: after any sequence of frames, restores, edits, pins,
	  // budgets, spills and save/load round trips, does every frame the history
	  // still offers come back exactly as it was? Tiny budgets and small bands,
	  // so that every path runs every few operations. Deterministic per seed.
		const chimera::HostApi api = fakeHost();
		/* the history says so on stderr when its own arithmetic goes wrong;
		 * that is a failure here, not a note */
		std::fflush(stderr);
		/* the trace is somebody debugging: let it through rather than filing it */
		const bool captureErr = getenv("CHIMERA_HISTORY_TRACE") == nullptr;
		const int savedErr = captureErr ? dup(2) : -1;
		const int errFile = captureErr ? open("work-history-fuzz.err", O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
		if (captureErr) { assert(errFile >= 0); dup2(errFile, 2); }
		for (int seed = 0; seed < 16; seed++)
		{
			uint64_t rng = 0x9E3779B97F4A7C15ull * static_cast<uint64_t>(seed + 1);
			auto rnd = [&]() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return static_cast<uint32_t>(rng >> 11); };
			g_machine = Machine{};
			removeTree("work-history-fuzz");
			removeTree("work-history-fuzz-b");
			std::filesystem::create_directories("work-history-fuzz");
			std::filesystem::create_directories("work-history-fuzz-b");
			History h;
			const uint64_t budget = 200 + rnd() % 1500;
			const int64_t near = 1 + rnd() % 4, mid = 2 + rnd() % 8, midStride = 1 + rnd() % 3,
				farStride = 1 + rnd() % 16, spacing = seed % 2 ? -(2 + static_cast<int64_t>(rnd() % 60)) : 2 + static_cast<int64_t>(rnd() % 10);
			h.configure(&api, nullptr, budget);
			h.bands(near, mid, midStride, farStride, spacing);
			if (rnd() % 4 != 0) h.spillTo("work-history-fuzz");
			if (rnd() % 2) h.diskBudget(2048 + rnd() % 8192);

			std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			h.capture(0);
			int64_t frame = 0;
			int op = 0;
			std::string story;   /* what happened, for the seed that fails */
			auto must = [&](bool ok, const char *what, int64_t f) {
				if (ok) return;
				std::fprintf(stderr, "seed %d op %d frame %lld: %s (frame %lld): %s\nstory:%s\n", seed, op, (long long)frame, what, (long long)f, error.c_str(), story.c_str());
				std::fflush(stderr);
				std::abort();
			};
			auto machineIs = [&](int64_t f) { return std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0; };
			auto putBack = [&]() { std::memcpy(g_machine.cell, truth[static_cast<size_t>(frame)].data(), Machine::kCells); g_machine.epochBase.clear(); };
			auto checkAll = [&](chimera::StateHistory &x) {
				/* nothing beyond the truth: a frame from a timeline an edit ended */
				must(x.nearest(INT64_MAX) < static_cast<int64_t>(truth.size()), "offers a frame past the run's end", x.nearest(INT64_MAX));
				for (int64_t f = 0; f < static_cast<int64_t>(truth.size()); f++)
				{
					if (x.nearest(f) != f) continue;
					must(x.restore(f, error), &x == &h ? "check: restore refused" : "check of the loaded copy: restore refused", f);
					must(machineIs(f), &x == &h ? "check: came back wrong" : "check of the loaded copy: came back wrong", f);
					size_t len = 0;
					const uint8_t *note = x.noteFor(f, len);
					if (f != 0) assert(note != nullptr && len == 2 && note[0] == static_cast<uint8_t>(f & 0xFF) && note[1] == 0x5A);
				}
				putBack();
			};

			for (op = 0; op < 500; op++)
			{
				switch (rnd() % 14)
				{
				case 0:
				case 1:
				{ // back to a frame it offers
					const int64_t f = h.nearest(static_cast<int64_t>(rnd() % truth.size()));
					if (f < 0) break;
					story += " restore" + std::to_string(f);
					must(h.restore(f, error), "restore refused", f);
					must(machineIs(f), "restored wrong", f);
					frame = f;
					break;
				}
				case 2:
				{ // an edit: back to a frame it offers, the input there changes,
				  // and every frame after it is a timeline that never happens
					const int64_t f = h.nearest(static_cast<int64_t>(rnd() % truth.size()));
					if (f < 0) break;
					story += " edit@" + std::to_string(f);
					must(h.restore(f, error), "restore for the edit refused", f);
					must(machineIs(f), "restored wrong before the edit", f);
					frame = f;
					h.invalidateAfter(f);
					truth.resize(static_cast<size_t>(f) + 1);
					/* the edit itself diverges the NEXT frame's state, the way a
					 * changed input does - so it happens inside the epoch, after
					 * beforeAdvance, and lands in the delta that frame records */
					truth.push_back({});
					frame++;
					h.beforeAdvance();
					advance(frame);
					g_machine.cell[rnd() % Machine::kCells] ^= static_cast<uint8_t>(1 + rnd() % 255);
					std::memcpy(truth[static_cast<size_t>(frame)].data(), g_machine.cell, Machine::kCells);
					const uint8_t note[2] = { static_cast<uint8_t>(frame & 0xFF), 0x5A };
					h.capture(frame, note, sizeof note);
					break;
				}
				case 3:
				{
					const int64_t f = static_cast<int64_t>(rnd() % truth.size());
					const bool on = rnd() % 2 == 0;
					story += (on ? " pin" : " unpin") + std::to_string(f);
					h.pin(f, on);
					break;
				}
				case 4:
				{ // saved and loaded back: what comes back must be right
					story += " save";
					assert(h.saveTo(kPath, "fake", error));
					History back;
					back.configure(&api, nullptr, budget);
					back.bands(near, mid, midStride, farStride, spacing);
					if (rnd() % 2) back.spillTo("work-history-fuzz-b");
					assert(back.loadFrom(kPath, "fake", error));
					checkAll(back);
					break;
				}
				case 5:
					story += " disk";
					h.diskBudget(rnd() % 2 ? 0 : 1024 + rnd() % 16384);
					break;
				case 6:
					if (rnd() % 8 == 0) { story += " spillto"; h.spillTo(rnd() % 2 ? "work-history-fuzz-b" : "work-history-fuzz"); }
					break;
				default:
				{ // a frame
					story += " f";
					h.beforeAdvance();
					frame++;
					advance(frame);
					if (frame < static_cast<int64_t>(truth.size()))
					{
						/* a frame the run already has: the same input replayed, which
						 * reproduces that timeline - an edit's change included, the
						 * way the movie's log would - and changes nothing */
						std::memcpy(g_machine.cell, truth[static_cast<size_t>(frame)].data(), Machine::kCells);
					}
					else
					{
						truth.resize(static_cast<size_t>(frame) + 1);
						std::memcpy(truth[static_cast<size_t>(frame)].data(), g_machine.cell, Machine::kCells);
					}
					const uint8_t note[2] = { static_cast<uint8_t>(frame & 0xFF), 0x5A };
					h.capture(frame, note, sizeof note);
					break;
				}
				}
				if (op % 40 == 39) checkAll(h);
			}
			checkAll(h);
		}
		std::fflush(stderr);
		if (captureErr)
		{
			dup2(savedErr, 2);
			close(savedErr);
			close(errFile);
		}
		if (captureErr)
		{
			std::ifstream err("work-history-fuzz.err");
			std::string line;
			while (std::getline(err, line))
			{
				if (line.find("count was wrong") != std::string::npos || line.find("gave back") != std::string::npos)
				{
					std::fprintf(stderr, "the history's accounting complained: %s\n", line.c_str());
					assert(false);
				}
			}
		}
		std::filesystem::remove("work-history-fuzz.err");
		removeTree("work-history-fuzz");
		removeTree("work-history-fuzz-b");
	}


	{ // The same run, threaded and in line, compared step by step.
	  //
	  // The fuzz above asks whether the history is RIGHT. This asks the
	  // question a helper thread raises: is it the SAME? The claim the design
	  // makes is not "close enough" but identical - a spill settles all of its
	  // metadata the moment it is queued, so the budget's arithmetic and every
	  // decision that follows from it are what they always were, and the only
	  // thing that happens later is the write itself. Where that claim breaks,
	  // the two signatures diverge at the operation that broke it.
	  //
	  // The signature is what a caller can see: how many frames are offered,
	  // what is held in memory, what is on disk, and which frames answer.
		const chimera::HostApi api = fakeHost();
		auto signatureOf = [](chimera::StateHistory &x, int64_t upTo) {
			/* Not the disk bytes. The disk budget counts what the file really
			 * holds (user-decided, 2026-09-13), which is known when the writer
			 * reports - and a report lands whenever the writer gets there, so
			 * the disk count moves at different moments threaded and in line.
			 * What is compared step by step is what the history DECIDED; what
			 * the disk ends up holding is compared once, after a flush. */
			std::string sig = std::to_string(x.count()) + "/" + std::to_string(x.bytes()) + ":";
			for (int64_t f = 0; f <= upTo; f++)
			{
				if (x.nearest(f) == f) sig += std::to_string(f) + ",";
			}
			return sig;
		};

		int spilledIn[2] = { 0, 0 }, queuedWrites = 0;
		for (int seed = 0; seed < 8; seed++)
		{
			std::string signature[2];
			for (int pass = 0; pass < 2; pass++)
			{
				const bool threaded = pass == 0;
				const char *dir = threaded ? "work-history-diff-t" : "work-history-diff-s";
				removeTree(dir);
				std::filesystem::create_directories(dir);

				uint64_t rng = 0x27BB2EE687B0B0FDull * static_cast<uint64_t>(seed + 1);
				auto rnd = [&]() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return static_cast<uint32_t>(rng >> 11); };
				g_machine = Machine{};

				History h;
				const uint64_t budget = 200 + (rnd() % 500);
				const int64_t near = 1 + rnd() % 4, mid = 2 + rnd() % 8, midStride = 1 + rnd() % 3,
					farStride = 1 + rnd() % 16, spacing = seed % 2 ? -(2 + static_cast<int64_t>(rnd() % 60)) : 2 + static_cast<int64_t>(rnd() % 10);
				h.configure(&api, nullptr, budget);
				h.helpers(threaded);
				h.bands(near, mid, midStride, farStride, spacing);
				h.spillTo(dir);
				/* No disk budget here, on purpose: dropping from disk follows the
				 * writer's reports now, so the two modes would drop at different
				 * moments and hold different frames - correctly, and not the same.
				 * The disk budget's correctness is the fuzz above's to prove. The
				 * random draw stays, so the rest of the sequence is unchanged. */
				(void)(2048 + rnd() % 8192);

				int64_t frame = 0, newest = 0;
				bool sawDisk = false, sawWrites = false;
				h.capture(0);
				std::string sig;
				/* Where somebody works: near the playhead, not uniformly over the
				 * run. A uniform edit point walks the run back towards zero
				 * faster than frames push it forward, and then nothing is ever
				 * big enough to spill - which would compare two histories that
				 * never touched the writer at all. */
				auto somewhereRecent = [&]() {
					const int64_t back = static_cast<int64_t>(rnd() % 12);
					return h.nearest(newest > back ? newest - back : 0);
				};
				for (int op = 0; op < 400; op++)
				{
					switch (rnd() % 24)
					{
					case 0:
					case 1:
					case 2:
					{ // a seek back, which is where a pending write is met
						const int64_t f = somewhereRecent();
						if (f < 0) break;
						assert(h.restore(f, error));
						frame = f;
						break;
					}
					case 3:
					{ // an edit: everything after this frame stops being true
						const int64_t f = somewhereRecent();
						if (f < 0) break;
						assert(h.restore(f, error));
						frame = f;
						h.invalidateAfter(f);
						newest = f;
						break;
					}
					case 4:
						h.pin(static_cast<int64_t>(rnd() % static_cast<uint32_t>(newest + 1)), rnd() % 2 == 0);
						break;
					case 5:
						(void)(rnd() % 2 ? 0 : 1024 + rnd() % 16384);   /* see above */
						break;
					default:
					{ // a frame
						h.beforeAdvance();
						frame++;
						advance(frame);
						if (frame > newest) newest = frame;
						const uint8_t note[2] = { static_cast<uint8_t>(frame & 0xFF), 0x5A };
						h.capture(frame, note, sizeof note);
						break;
					}
					}
					sig += signatureOf(h, newest) + "|";
					if (h.diskBytes() != 0 || h.writesInFlight() != 0) sawDisk = true;
					/* that the writer wrote at all. Catching a write still IN FLIGHT
					 * used to be the sign, and a capture now applies what the writer
					 * reported before it returns - so a quick writer is never caught
					 * mid-write, and with helpers off it never could be */
					if (h.costs().spilledRaw != 0) sawWrites = true;
				}
				/* a run that never spilled would compare two histories that
				 * never used the writer, and prove nothing about it. Asked after
				 * the writer has caught up: a pass whose only spills came in its
				 * last few operations has written them and not yet said so, and
				 * that pass used the writer as much as any other. The same flush
				 * happens in both passes, and moves no frame. */
				h.flushWrites();
				if (h.costs().spilledRaw != 0) sawWrites = true;
				if (h.diskBytes() != 0) sawDisk = true;
				if (sawDisk) spilledIn[pass]++;
				if (threaded && sawWrites) queuedWrites++;
				/* and what a save sees, which is the other reader of the file */
				assert(h.saveTo(kPath, "fake", error));
				sig += signatureOf(h, newest);
				/* and what the disk holds, once everything has landed: the same
				 * stretches compress to the same bytes either way */
				h.flushWrites();
				sig += " disk " + std::to_string(h.diskBytes());
				signature[pass] = std::move(sig);
				/* (the folder is taken away by the next pass and after the
				 * last, once h is gone: removed here, with h still holding its
				 * spill file open, Windows refuses where Linux lets go) */
			}
			if (signature[0] != signature[1])
			{
				/* say WHERE, not just that: the first difference is the decision
				 * the threading changed, and its neighbourhood names the op */
				size_t at = 0;
				while (at < signature[0].size() && at < signature[1].size()
					&& signature[0][at] == signature[1][at]) at++;
				const size_t from = at > 120 ? at - 120 : 0;
				std::fprintf(stderr, "seed %d: threaded and in line diverged at %zu\n"
					"  threaded: ...%s\n  in line:  ...%s\n",
					seed, at, signature[0].substr(from, 240).c_str(),
					signature[1].substr(from, 240).c_str());
				std::fflush(stderr);
				assert(false);
			}
		}
		/* A run that never spilled would be comparing two histories that never
		 * used the writer, which would prove nothing about it. Not every random
		 * budget forces one, so the bar is most of them - and the threaded pass
		 * must have had writes actually in flight, or the comparison is between
		 * two synchronous paths. */
		assert(spilledIn[0] >= 6 && spilledIn[1] >= 6);
		assert(spilledIn[0] == spilledIn[1]);
		assert(queuedWrites >= 6);
		removeTree("work-history-diff-t");
		removeTree("work-history-diff-s");
	}

	{ // Every offset in the spill file is one the reservation chose.
	  //
	  // A spill reserves its range before its bytes are written, so the length
	  // reserved and the length written have to agree exactly: one byte short
	  // and the next stretch lands on this one's tail, which nothing notices
	  // until a restore comes back as somebody else's frames. So: a budget too
	  // small to hold the run, everything driven onto disk, and then every
	  // frame the history still offers read back off it and compared.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		removeTree("work-history-reserve");
		std::filesystem::create_directories("work-history-reserve");
		History h;
		h.configure(&api, nullptr, 512);      /* smaller than the run: it must spill */
		h.bands(2, 4, 1, 2, 6);
		h.spillTo("work-history-reserve");

		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		h.capture(0);
		for (int64_t f = 1; f <= 60; f++)
		{
			h.beforeAdvance();
			advance(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
			h.capture(f);
		}
		h.flushWrites();
		assert(h.diskBytes() > 0);   /* if nothing spilled this proves nothing */
		int read = 0;
		for (int64_t f = 0; f <= 60; f++)
		{
			if (h.nearest(f) != f) continue;
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			read++;
		}
		assert(read > 4);
		h.spillTo(nullptr);
		removeTree("work-history-reserve");
	}


	{ // A save on the writer writes the same file as a save in line.
	  //
	  // This is the one with seconds on it: the budgets a project is saved
	  // against are four gigabytes in memory and ten on disk, so a save can be
	  // fourteen gigabytes on the thread that runs the machine - and TAStudio
	  // fires one every thirty minutes without being asked. Moving it is only
	  // allowed if the bytes are the same bytes, so that is what is compared,
	  // including the part that has to be read back out of the spill file.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		removeTree("work-history-save");
		std::filesystem::create_directories("work-history-save");

		History h;
		h.configure(&api, nullptr, 700);      /* small enough that stretches go to disk */
		h.bands(2, 6, 1, 3, 5);
		h.spillTo("work-history-save");

		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		h.capture(0);
		for (int64_t f = 1; f <= 90; f++)
		{
			h.beforeAdvance();
			advance(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
			const uint8_t note[2] = { static_cast<uint8_t>(f & 0xFF), 0x5A };
			h.capture(f, note, sizeof note);
		}
		h.flushWrites();
		assert(h.diskBytes() > 0);   /* the spilled half is the interesting half */

		/* in line first, for the answer to compare against */
		assert(h.saveTo("work-history-save/in-line.bin", "fake", error));

		/* then queued, and it must not have finished by the time we are back */
		assert(h.saveToLater("work-history-save/queued.bin", "fake", error));
		const bool sawPending = h.savePending();
		assert(h.saveWait(error));
		assert(!h.savePending());

		auto slurp = [](const char *path) {
			std::ifstream in(path, std::ios::binary);
			return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		};
		const std::string inLine = slurp("work-history-save/in-line.bin");
		const std::string queued = slurp("work-history-save/queued.bin");
		assert(!inLine.empty());
		assert(inLine == queued);

		/* and what comes back out of it is the run, frame for frame */
		History back;
		back.configure(&api, nullptr, 1u << 20);
		assert(back.loadFrom("work-history-save/queued.bin", "fake", error));
		int checked = 0;
		for (int64_t f = 0; f <= 90; f++)
		{
			if (back.nearest(f) != f) continue;
			assert(back.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			checked++;
		}
		assert(checked > 8);

		/* The run carries on while a save is in flight, and what the file says
		 * is the history as it was ASKED about - not as it ended up. Frames
		 * captured after the request are somebody else's business. */
		assert(h.saveToLater("work-history-save/during.bin", "fake", error));
		for (int64_t f = 91; f <= 140; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}
		assert(h.saveWait(error));
		History during;
		during.configure(&api, nullptr, 1u << 20);
		assert(during.loadFrom("work-history-save/during.bin", "fake", error));
		assert(during.nearest(INT64_MAX) <= 90);

		/* A save that fails in the background is heard of at the next one,
		 * which is still made: its result used to overwrite the failure. */
		assert(h.saveToLater("work-history-save/no-such-folder/h.bin", "fake", error));
		error.clear();
		assert(!h.saveToLater("work-history-save/after.bin", "fake", error));
		assert(error.find("previous save") != std::string::npos);
		assert(h.saveWait(error));
		assert(std::filesystem::exists("work-history-save/after.bin"));

		(void)sawPending;   /* a fast enough writer may have finished already */
		h.spillTo(nullptr);
		back.spillTo(nullptr);
		during.spillTo(nullptr);
		removeTree("work-history-save");
	}

	{ // A save asked for while a spill is still being written is a whole save.
	  //
	  // A stretch handed to the writer does not know where its bytes will land
	  // until the write reports back, and the save's snapshot is taken the moment
	  // it is asked for. On a machine that spills every second or two - Ruffle,
	  // hundreds of megabytes a stretch - that is most saves.
		const chimera::HostApi api = fakeHost();
		int attempts = 0, failed = 0, checked = 0, wrong = 0;
		for (int round = 0; round < 20; round++)
		{
			g_machine = Machine{};
			std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			removeTree("work-history-inflight");
			std::filesystem::create_directories("work-history-inflight");
			History h;
			h.helpers(true);
			h.configure(&api, nullptr, 700);
			h.bands(2, 6, 1, 3, 5);
			h.spillTo("work-history-inflight");
			h.capture(0);
			for (int64_t f = 1; f <= 90; f++)
			{
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
				h.capture(f);
				if (f < 40 || h.writesInFlight() == 0) continue;
				/* a spill this thread has not heard back about: ask for the save now */
				attempts++;
				assert(h.saveToLater("work-history-inflight/h.bin", "fake", error));
				std::string why;
				if (!h.saveWait(why))
				{
					failed++;
					if (failed == 1) std::fprintf(stderr, "in-flight save failed: %s\n", why.c_str());
					break;
				}
				/* and what it wrote is the run, frame for frame */
				History back;
				back.configure(&api, nullptr, 1u << 20);
				if (!back.loadFrom("work-history-inflight/h.bin", "fake", why)) { wrong++; break; }
				for (int64_t k = 0; k <= f; k++)
				{
					if (back.nearest(k) != k) continue;
					checked++;
					if (!back.restore(k, why)
						|| std::memcmp(g_machine.cell, truth[static_cast<size_t>(k)].data(), Machine::kCells) != 0)
					{
						if (wrong == 0) std::fprintf(stderr, "in-flight save: frame %lld came back wrong\n", (long long)k);
						wrong++;
					}
				}
				break;
			}
		}
		std::fprintf(stderr, "saves asked for mid-spill: %d, failed: %d, frames checked: %d, wrong: %d\n",
			attempts, failed, checked, wrong);
		assert(attempts > 0);
		assert(failed == 0);
		assert(checked > 0);
		assert(wrong == 0);
		removeTree("work-history-inflight");
	}

	{ // Nothing is spilled behind a save that is being written.
	  //
	  // The save is one job on the writer, as big as the history. A spill queued
	  // behind it lands when the save does, and the spill after that - finding
	  // the queue over its cap - waited for both on the thread that runs the
	  // machine: a 42 second frame on nss102. While a save is pending the budget
	  // is kept by thinning instead, and that is neither a failure nor a wait.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		removeTree("work-history-saving");
		std::filesystem::create_directories("work-history-saving");
		History h;
		h.helpers(true);
		h.checkThinning(true);   /* it thins beside stretches on disk here (issue 696) */
		h.configure(&api, nullptr, 700);
		h.bands(2, 6, 1, 3, 5);
		h.spillTo("work-history-saving");
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		h.capture(0);
		int64_t f = 1;
		auto play = [&](int64_t until) {
			for (; f <= until; f++)
			{
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
				h.capture(f);
			}
		};
		play(60);
		h.flushWrites();
		assert(h.diskBytes() > 0);

		int watched = 0;
		for (int round = 0; round < 10; round++)
		{
			assert(h.saveToLater("work-history-saving/h.bin", "fake", error));
			for (int k = 0; k < 20; k++)
			{
				const bool before = h.savePending();
				const uint64_t queued = h.writesInFlight();
				play(f);
				/* pending on both sides means pending throughout: it only ever clears */
				if (before && h.savePending())
				{
					watched++;
					assert(h.writesInFlight() <= queued);
				}
			}
			assert(h.saveWait(error));
		}
		assert(!h.spillFailed());
		std::fprintf(stderr, "captures watched while a save was pending: %d, thinning choices checked: %llu\n", watched,
			(unsigned long long)h.costs().thinChecked);
		assert(h.costs().thinDiffered == 0);

		/* and the thinned history is still the run wherever it answers */
		int restored = 0;
		for (int64_t k = 0; k < f; k++)
		{
			if (h.nearest(k) != k) continue;
			assert(h.restore(k, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(k)].data(), Machine::kCells) == 0);
			restored++;
		}
		assert(restored > 8);
		h.spillTo(nullptr);
		removeTree("work-history-saving");
	}

	{ // Going back and playing forward over the same input keeps what is ahead.
	  //
	  // A capture used to drop every stored frame after the one it stored, so a
	  // seek back followed by play threw the greenzone ahead away, and the way
	  // back to the end was emulated frame by frame - 3000 frames in 99 s on
	  // nss102. A replay changes nothing (user-decided, 2026-09-13); what
	  // changes the timeline calls invalidateAfter itself.
		const chimera::HostApi api = fakeHost();
		for (int pass = 0; pass < 2; pass++)
		{
			const bool threaded = pass == 0;
			g_machine = Machine{};
			const char *dir = threaded ? "work-history-replay-t" : "work-history-replay-s";
			removeTree(dir);
			std::filesystem::create_directories(dir);
			History h;
			h.helpers(threaded);
			h.configure(&api, nullptr, 900);   /* small enough that the far end spills */
			h.bands(4, 8, 2, 4, 6);
			h.spillTo(dir);
			std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			h.capture(0);
			for (int64_t f = 1; f <= 120; f++)
			{
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
				h.capture(f);
			}
			h.flushWrites();
			const int64_t end = h.nearest(INT64_MAX);
			assert(end > 100);
			std::vector<int64_t> held;
			for (int64_t f = 0; f <= 120; f++)
			{
				if (h.nearest(f) == f) held.push_back(f);
			}

			/* back, from several places, and the same input played forward */
			for (int64_t back : { end - 3, int64_t(90), int64_t(40) })
			{
				const int64_t from = h.nearest(back);
				assert(from >= 0);
				assert(h.restore(from, error));
				for (int64_t f = from + 1; f <= back + 10 && f <= 120; f++)
				{
					h.beforeAdvance();
					advance(f);
					assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
					h.capture(f);
				}
				assert(h.nearest(INT64_MAX) == end);
			}
			h.flushWrites();
			for (int64_t f : held)
			{
				assert(h.nearest(f) == f);
				assert(h.restore(f, error));
				assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			}

			/* and playing on from the end after all that still extends it exactly */
			assert(h.restore(end, error));
			for (int64_t f = end + 1; f <= 120 + 30; f++)
			{
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				if (f >= static_cast<int64_t>(truth.size())) truth.push_back(at);
				h.capture(f);
			}
			int checkedAhead = 0;
			for (int64_t f = end + 1; f <= 150; f++)
			{
				if (h.nearest(f) != f) continue;
				assert(h.restore(f, error));
				assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
				checkedAhead++;
			}
			assert(checkedAhead > 0);

			/* an edit, which says so, still drops what is ahead of it */
			assert(h.restore(h.nearest(60), error));
			h.invalidateAfter(60);
			assert(h.nearest(INT64_MAX) <= 60);
			h.spillTo(nullptr);
			removeTree(dir);
		}
	}

	{ // Loading a branch leaves a hole in the history, and playing through
	  // the hole fills it (issue 238).
	  //
	  // A branch load cuts the history at the last frame the two timelines
	  // share and puts the machine at the branch's own frame, further on. The
	  // frames in between were never run in this session, so no state of them
	  // is stored. When they were played later, nothing was stored either:
	  // a state of a LATER frame existed, and every frame below the newest
	  // stored one was taken for a replay of frames already held. The hole
	  // stayed for good, and every seek into it replayed from its near side.
		const chimera::HostApi api = fakeHost();
		for (int64_t period : { int64_t(1), int64_t(7) })
		{
			g_machine = Machine{};
			History h;
			h.helpers(false);
			h.configure(&api, nullptr, 4u << 20);
			h.capturePeriod(period);
			/* what the machine is on every frame of this timeline */
			std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			for (int64_t f = 1; f <= 200; f++)
			{
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
			}
			const auto machineIs = [&](int64_t f) {
				return std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0;
			};
			const auto play = [&](int64_t from, int64_t to) {
				for (int64_t f = from + 1; f <= to; f++)
				{
					h.beforeAdvance();
					advance(f);
					assert(machineIs(f));
					h.capture(f);
				}
			};

			/* the first 60 frames, stored as the period says */
			std::memcpy(g_machine.cell, truth[0].data(), Machine::kCells);
			h.capture(0);
			play(0, 60);
			/* the branch: the timelines part after frame 42, and the branch's
			 * own state is frame 120's */
			h.invalidateAfter(42);
			h.beforeLoad();
			std::memcpy(g_machine.cell, truth[120].data(), Machine::kCells);
			play(120, 150);
			h.flushWrites();
			const int64_t nearSide = h.nearest(119);
			assert(nearSide <= 42);                  /* the hole: nothing between 42 and 120 */
			assert(h.nearest(150) > 150 - period);   /* and frames after the branch frame are held */

			/* back to the near side of the hole, and forward through it */
			assert(h.restore(nearSide, error));
			assert(machineIs(nearSide));
			play(nearSide, 119);
			h.flushWrites();
			/* every frame of the hole now has a state within one period below it */
			for (int64_t f = nearSide + period; f <= 119; f++)
			{
				assert(h.nearest(f) > f - period);
			}
			/* and each stored one is the machine it says it is */
			int checked = 0;
			for (int64_t f = nearSide + 1; f <= 119; f++)
			{
				if (h.nearest(f) != f) continue;
				assert(h.restore(f, error));
				assert(machineIs(f));
				checked++;
			}
			assert(checked > 0);
			/* playing on across the far side and beyond keeps storing */
			const int64_t resume = h.nearest(119);
			assert(h.restore(resume, error));
			play(resume, 170);
			h.flushWrites();
			assert(h.nearest(170) > 170 - period);
			for (int64_t f = 120; f <= 170; f++)
			{
				if (h.nearest(f) != f) continue;
				assert(h.restore(f, error));
				assert(machineIs(f));
			}
		}
	}

	{ // An edit BEHIND the machine, and the machine goes on (issue #68).
	  //
	  // TAStudio can change a frame before the playhead and let a frame run
	  // before it seeks back. The epoch that frame's delta measures was marked
	  // where the machine stood, past the edit - and the invalidation had just
	  // cut the stretch back to the edit. The delta was pushed onto it anyway,
	  // so a restore through it applied what one frame changed onto a machine
	  // many frames earlier: on Ruffle a heap musl then aborted on, a few ops
	  // later, reproducibly. And what those frames are is the OLD timeline, so
	  // even stored whole they would not belong.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 1u << 20);
		h.bands(1000, 1000, 1, 1, 0);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		h.capture(0);
		auto step = [&](int64_t f) {
			h.beforeAdvance();
			advance(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			if (f < static_cast<int64_t>(truth.size())) truth[static_cast<size_t>(f)] = at;
			else truth.push_back(at);
			h.capture(f);
		};
		for (int64_t f = 1; f <= 30; f++) step(f);

		/* the playhead on 30, the epoch for 31 already marked, and the edit at 10 */
		h.beforeAdvance();
		h.invalidateAfter(10);
		advance(31);
		std::array<uint8_t, Machine::kCells> at31{};
		std::memcpy(at31.data(), g_machine.cell, Machine::kCells);
		truth.push_back(at31);
		h.capture(31);
		step(32);
		step(33);
		assert(h.nearest(INT64_MAX) == 10);    /* nothing of the old timeline is kept */
		for (int64_t f = 0; f <= 33; f++)
		{
			if (h.nearest(f) != f) continue;
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
		}

		/* back on the timeline, what follows is stored again - as deltas */
		assert(h.restore(10, error));
		for (int64_t f = 11; f <= 16; f++)
		{
			step(f);
			assert(h.nearest(f) == f);
		}
		assert(h.anchors() == 1);
		for (int64_t f = 0; f <= 16; f++)
		{
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
		}
	}

	{ // A capture with no frame run, after an edit behind the machine (engine
	  // analysis, 2026-10-18). Turning the greenzone back on, resuming a
	  // capture period and making a branch capture the machine where it stands.
	  // With the machine on N and an edit at N - 1, such a capture used to clear
	  // the guard the edit set, as a restore does, and store the old timeline's
	  // N under the new one.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 1u << 20);
		h.bands(1000, 1000, 1, 1, 0);
		h.capture(0);
		auto step = [&](int64_t f) { h.beforeAdvance(); advance(f); h.capture(f); };
		for (int64_t f = 1; f <= 30; f++) step(f);
		h.invalidateAfter(29);
		h.capture(30);                      /* a branch made where the machine stands */
		assert(h.nearest(INT64_MAX) == 29);
		h.capturePeriod(0);
		h.capturePeriod(1);
		h.capture(30);                      /* a capture period resumed */
		assert(h.nearest(INT64_MAX) == 29);
		h.configure(&api, nullptr, 1u << 20);
		h.capture(30);                      /* the greenzone turned back on */
		assert(h.count() == 0);
		/* a load puts the machine back: stored again from where it lands */
		h.beforeLoad();
		h.capture(29);
		step(30);
		assert(h.nearest(INT64_MAX) == 30);

		/* An edit while a load left the machine's frame unknown. After a frame,
		 * the machine was on the frame before the capture when the edit came;
		 * with none, it is on the capture's frame. */
		h.beforeLoad();                     /* the machine loaded on 30 */
		h.invalidateAfter(29);
		h.capture(30);
		assert(h.nearest(INT64_MAX) == 29);
		h.beforeLoad();                     /* and on 29, then a frame */
		h.invalidateAfter(29);
		step(30);
		assert(h.nearest(INT64_MAX) == 30);
	}

	{ // TAStudio-shaped use at random, every restore checked (issue #68).
	  //
	  // A frame here depends on the input just before it and on the machine it
	  // starts from, so a frame kept from a timeline an edit replaced, a delta
	  // pushed across a gap, a merge of the wrong pair and a spilled stretch read
	  // back wrong all come back as a machine the current inputs do not give.
	  //
	  // The NOISY configurations are a GPU core: emulating a frame again does not
	  // write the same bytes (the picture read back into guest memory), so the
	  // machine at a frame differs between passes. There the check is against
	  // what was STORED at that frame, and what it catches is a delta measured on
	  // one pass pushed onto a frame stored by another - a machine that is half
	  // of each, which is what a guest heap aborts on.
		const chimera::HostApi api = fakeHost();
		struct Config { uint64_t budget; int64_t stride; bool spill; bool noisy; };
		const Config configs[] = {
			{ 1u << 20, 1, false, false }, { 1u << 20, 3, false, false },
			{ 6000, 1, true, false }, { 6000, 4, true, false },
			{ 1u << 20, 1, false, true }, { 6000, 3, true, true },
		};
		for (const Config &cfg : configs)
		{
			const std::string dir = "work-history-fuzz";
			removeTree(dir);
			std::filesystem::create_directories(dir);
			g_machine = Machine{};
			std::vector<uint8_t> input(4096, 0);
			uint8_t pass = 1;   /* which emulation pass the machine is on: a restore or a load starts another */
			auto stepCells = [&](uint8_t *cell, int64_t f, bool live) {
				const uint8_t in = input[static_cast<size_t>(f - 1)];
				for (int k = 0; k < 3; k++)
				{
					const size_t at = static_cast<size_t>((f * 7 + k * 11 + in * 5) % Machine::kCells);
					cell[at] = static_cast<uint8_t>(cell[(at + 13) % Machine::kCells] + f + in);
				}
				if (live && cfg.noisy) cell[static_cast<size_t>((f * 29) % Machine::kCells)] = pass;
			};
			auto truthAt = [&](int64_t f) {
				std::array<uint8_t, Machine::kCells> m{};
				for (int64_t i = 1; i <= f; i++) stepCells(m.data(), i, false);
				return m;
			};
			History h;
			h.configure(&api, nullptr, cfg.budget);
			h.bands(8, 40, 4, 16, 50);
			if (cfg.spill) h.spillTo(dir.c_str());
			h.fixNearStride(cfg.stride);
			int64_t frame = 0;
			h.capture(0);
			/* what the machine WAS when each frame was stored */
			std::map<int64_t, std::array<uint8_t, Machine::kCells>> storedAs;
			storedAs[0] = std::array<uint8_t, Machine::kCells>{};
			auto play = [&](int64_t to) {
				while (frame < to)
				{
					h.beforeAdvance();
					frame++;
					stepCells(g_machine.cell, frame, true);
					const int64_t reached = h.nearest(INT64_MAX);
					h.capture(frame);
					if (frame > reached && h.nearest(frame) == frame)
					{
						std::array<uint8_t, Machine::kCells> now{};
						std::memcpy(now.data(), g_machine.cell, Machine::kCells);
						storedAs[frame] = now;
					}
				}
			};
			uint32_t rng = 0x68u + static_cast<uint32_t>(cfg.budget) + static_cast<uint32_t>(cfg.stride) + (cfg.noisy ? 7u : 0u);
			auto rnd = [&](int64_t lo, int64_t hi) {
				rng = rng * 1664525u + 1013904223u;
				return lo + static_cast<int64_t>((rng >> 8) % static_cast<uint32_t>(hi - lo + 1));
			};
			std::vector<std::string> said;   /* what was done, for when a restore is wrong */
			auto did = [&](const std::string &t) { said.push_back(t); };
			auto checkRestore = [&](int64_t s) {
				assert(h.restore(s, error));
				frame = s;
				pass++;
				const auto was = storedAs.find(s);
				const bool built = was != storedAs.end()
					&& std::memcmp(was->second.data(), g_machine.cell, Machine::kCells) != 0;
				const bool timeline = !cfg.noisy
					&& std::memcmp(g_machine.cell, truthAt(s).data(), Machine::kCells) != 0;
				if (!built && !timeline) return;
				std::fprintf(stderr, "fuzz (budget %llu, stride %lld, spill %d, noisy %d): restore %lld is wrong - %s\n",
					(unsigned long long)cfg.budget, (long long)cfg.stride, cfg.spill ? 1 : 0, cfg.noisy ? 1 : 0,
					(long long)s, built ? "not the machine that was stored" : "a machine from another timeline");
				for (size_t i = said.size() > 14 ? said.size() - 14 : 0; i < said.size(); i++)
					std::fprintf(stderr, "  %s\n", said[i].c_str());
				assert(!"a restore built a machine that was never there");
			};
			int restores = 0;
			for (int op = 0; op < 3000; op++)
			{
				switch (rnd(0, 7))
				{
				case 0: case 1: { /* a seek the way TAStudio does it: from the state before the target */
					const int64_t target = rnd(1, 1500);
					const int64_t s = h.nearest(target - 1);
					did("seek " + std::to_string(target) + " from " + std::to_string(frame) + " via " + std::to_string(s));
					if (s >= 0 && (target < frame || s > frame)) { checkRestore(s); restores++; }
					if (target > frame) play(target);
					break;
				}
				case 2: { /* an edit, behind the machine or ahead of it, and maybe a frame or two before anything else;
				           * often the frame just behind it, where a capture of the machine as it stands is the old timeline */
					const int64_t f = frame > 0 && rnd(0, 2) == 0 ? frame - 1 : rnd(frame > 100 ? frame - 100 : 0, frame + 100);
					input[static_cast<size_t>(f)] = static_cast<uint8_t>(input[static_cast<size_t>(f)] + 1 + rnd(0, 2));
					h.invalidateAfter(f);
					storedAs.erase(storedAs.upper_bound(f), storedAs.end());
					did("edit " + std::to_string(f) + " at " + std::to_string(frame));
					if (rnd(0, 1) == 1) { play(frame + rnd(1, 3)); did("  played on to " + std::to_string(frame)); }
					break;
				}
				case 3: { /* a branch: the machine from outside the history, on the current timeline */
					const int64_t x = rnd(0, 1500);
					h.beforeLoad();
					const auto m = truthAt(x);
					std::memcpy(g_machine.cell, m.data(), Machine::kCells);
					frame = x;
					pass++;
					did("branch " + std::to_string(x));
					break;
				}
				case 4:
					play(frame + rnd(1, 200));
					did("play to " + std::to_string(frame));
					break;
				case 7: { /* a capture with no frame run: the greenzone turned back on, a branch made */
					const int64_t reached = h.nearest(INT64_MAX);
					h.capture(frame);
					if (frame > reached && h.nearest(frame) == frame)
					{
						std::array<uint8_t, Machine::kCells> now{};
						std::memcpy(now.data(), g_machine.cell, Machine::kCells);
						storedAs[frame] = now;
					}
					did("capture standing on " + std::to_string(frame));
					break;
				}
				default: { /* one back */
					const int64_t back = frame - 1;
					const int64_t s = h.nearest(back > 0 ? back - 1 : 0);
					did("back to " + std::to_string(back) + " via " + std::to_string(s));
					if (s >= 0 && back > 0) { checkRestore(s); restores++; play(back); }
					break;
				}
				}
			}
			assert(restores > 100);
			/* and everything it still claims, merged, spilled or not */
			for (int64_t f = 0; f <= 1800; f++)
			{
				if (h.nearest(f) != f) continue;
				checkRestore(f);
			}
			h.spillTo(nullptr);
			removeTree(dir);
		}
	}

	{ // A saved history is compressed, and it comes back exactly as it went.
	  //
	  // A project's history is a machine's worth of mostly unwritten memory per
	  // anchor. It is saved with each body as it is HELD (ChimeraHistory5),
	  // packed on the way out where it was not, so a save of packed stretches
	  // is a copy and a load takes them as they are. This is the half that
	  // proves the file is a history rather than just a smaller file.
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 1u << 20);
		h.bands(2, 6, 1, 3, 8);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		h.capture(0);
		for (int64_t f = 1; f <= 60; f++)
		{
			h.beforeAdvance();
			advance(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
			const uint8_t note[2] = { static_cast<uint8_t>(f & 0xFF), 0x3C };
			h.capture(f, note, sizeof note);
		}
		assert(h.saveTo("work-history-v4.bin", "fake", error));
		{
			std::ifstream in("work-history-v4.bin", std::ios::binary);
			char magic[15] = {};
			in.read(magic, sizeof magic);
			const std::string m(magic, sizeof magic);
			assert(m == "ChimeraHistory5");
		}
		History back;
		back.configure(&api, nullptr, 1u << 20);
		assert(back.loadFrom("work-history-v4.bin", "fake", error));
		int checked = 0;
		for (int64_t f = 0; f <= 60; f++)
		{
			if (h.nearest(f) != f) continue;
			assert(back.nearest(f) == f);
			assert(back.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			size_t len = 0;
			const uint8_t *note = back.noteFor(f, len);
			if (f != 0) assert(note != nullptr && len == 2 && note[1] == 0x3C);
			checked++;
		}
		assert(checked > 8);

		/* and a compressed file cut short is damage, refused, not a crash */
		{
			std::ifstream in("work-history-v4.bin", std::ios::binary);
			std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			all.resize(all.size() / 2);
			std::ofstream out("work-history-v4-cut.bin", std::ios::binary);
			out.write(all.data(), static_cast<std::streamsize>(all.size()));
		}
		History cut;
		cut.configure(&api, nullptr, 1u << 20);
		assert(!cut.loadFrom("work-history-v4-cut.bin", "fake", error));
		assert(cut.count() == 0);
		std::remove("work-history-v4.bin");
		std::remove("work-history-v4-cut.bin");
	}

	{ // The anchor spacing, chosen by weight.
	  //
	  // A positive spacing is exact: one stretch for as long as it allows. A
	  // negative one is a ceiling, and a stretch closes sooner once its links
	  // weigh as much as its anchor AND as much as the walk floor - never before
	  // thirty frames, and never later than the ceiling. This machine's anchor is
	  // 64 bytes and a frame's delta 10, so weight alone would close a stretch
	  // every seven frames; the frame floor is what holds it to thirty. With the
	  // walk floor left at its 64 MB, a machine this light never closes one early
	  // at all, which is the point of it. And whichever way the stretches were
	  // cut, every frame they offer comes back exact.
		const chimera::HostApi api = fakeHost();
		auto run = [&](int64_t spacing, chimera::StateHistory &h,
			std::vector<std::array<uint8_t, Machine::kCells>> &truth, uint64_t walkFloor = 1) {
			g_machine = Machine{};
			h.configure(&api, nullptr, 1u << 20);
			h.anchorWalkFloor(walkFloor);
			h.bands(1000, 1000, 1, 1, spacing);   /* every frame kept, nothing coarsened */
			truth.assign(1, {});
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			h.capture(0);
			for (int64_t f = 1; f <= 200; f++)
			{
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
				h.capture(f);
			}
		};
		std::vector<std::array<uint8_t, Machine::kCells>> truth;

		History fixed;
		run(1000, fixed, truth);
		assert(fixed.anchors() == 1);

		History capped;
		run(50, capped, truth);
		assert(capped.anchors() == 4);   /* 0, 51, 102, 153 */

		History weighed;
		run(-1000, weighed, truth);
		/* 200 frames at a stretch of 31 (the floor, then the frame that closes it) */
		assert(weighed.anchors() >= 6 && weighed.anchors() <= 7);
		for (int64_t f = 0; f <= 200; f++)
		{
			assert(weighed.nearest(f) == f);
			assert(weighed.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
		}

		/* a ceiling below the floor is still the ceiling */
		History tight;
		run(-10, tight, truth);
		assert(tight.anchors() >= 18 && tight.anchors() <= 19);

		/* a light machine under the real walk floor keeps its whole ceiling */
		History light;
		run(-1000, light, truth, 64ull << 20);
		assert(light.anchors() == 1);

		/* and the default is weighed */
		History byDefault;
		g_machine = Machine{};
		byDefault.configure(&api, nullptr, 1u << 20);
		byDefault.anchorWalkFloor(1);
		byDefault.bands(1000, 1000, 1, 1, 0);
		byDefault.capture(0);
		for (int64_t f = 1; f <= 200; f++)
		{
			byDefault.beforeAdvance();
			advance(f);
			byDefault.capture(f);
		}
		assert(byDefault.anchors() == weighed.anchors());
	}

	{ // A closed stretch is packed in memory, and nothing can tell.
	  //
	  // Once the next anchor is taken a stretch is only ever read or shortened,
	  // so its bodies are held as zstd frames (user-asked, 2026-09-18: a PS3
	  // anchor is 1.2 GB and packs seven times). The packer is a helper whose
	  // result is taken when the NEXT stretch closes, so the differential above
	  // holds; here, threaded and in line alike: every frame of every packed
	  // stretch restores exactly, a merge inside one stays packed and exact, a
	  // save comes back as it went, and the packer was actually handed bodies.
	  // This machine is 64 bytes and a delta 10, which zstd cannot shrink, so
	  // every body is padded with 4 KB of zeros here (g_pad) - the ratio itself
	  // is measured on real machines, not here.
		const chimera::HostApi api = fakeHost();
		g_pad = 4096;
		/* CHIMERA_HISTORY_PACK=0 is the A of the A/B: then nothing packs, and
		 * what is asserted is only that everything still restores */
		const bool packing = !(getenv("CHIMERA_HISTORY_PACK") != nullptr && getenv("CHIMERA_HISTORY_PACK")[0] == '0');
		for (int pass = 0; pass < 2; pass++)
		{
			const bool threaded = pass == 0;
			g_machine = Machine{};
			History h;
			h.configure(&api, nullptr, 4u << 20);
			h.helpers(threaded);
			h.anchorWalkFloor(1);
			h.bands(1000, 1000, 1, 1, 20);   /* a stretch every 20 frames */
			std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
			std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
			h.capture(0);
			for (int64_t f = 1; f <= 200; f++)
			{
				h.beforeAdvance();
				advance(f);
				std::array<uint8_t, Machine::kCells> at{};
				std::memcpy(at.data(), g_machine.cell, Machine::kCells);
				truth.push_back(at);
				h.capture(f);
			}
			assert(h.anchors() >= 9);
			assert(!packing || h.costs().packedRaw != 0);
			/* nine packed stretches and one raw: well under what raw would be -
			 * 201 bodies of 4 KB and more */
			const uint64_t held = h.bytes();
			assert(!packing || held < 201 * 4096);
			for (int64_t f = 0; f <= 200; f++)
			{
				assert(h.nearest(f) == f);
				assert(h.restore(f, error));
				assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			}
			/* a restore changes nothing about what is held */
			assert(h.bytes() == held);
			/* the budget forces merges inside stretches that are already packed:
			 * what remains still answers exactly */
			assert(h.saveTo(kPath, "fake", error));
			History back;
			back.configure(&api, nullptr, 4u << 20);
			back.helpers(threaded);
			assert(back.loadFrom(kPath, "fake", error));
			assert(back.count() == h.count());
			for (int64_t f = 0; f <= 200; f++)
			{
				assert(back.nearest(f) == f);
				assert(back.restore(f, error));
				assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
			}
			/* and it came back no heavier: a loaded history is packed in line
			 * before the budget sees it, while the live one still holds the
			 * stretch before the newest raw, whose packing is taken at the next
			 * close - so the loaded one is lighter, never heavier */
			assert(back.bytes() <= held);
			assert(!packing || back.bytes() < 201 * 4096);
		}
		g_pad = 0;
	}

	{ // Packed stretches under a budget that forces merges and pops inside them:
	  // a merge decodes its two inputs, composes, and packs the result again.
		const chimera::HostApi api = fakeHost();
		g_pad = 4096;
		g_machine = Machine{};
		History h;
		/* the newest stretch is raw: ten frames of 4 KB. The budget holds that
		 * and a handful of packed stretches, so the rest thins */
		h.configure(&api, nullptr, 64u << 10);
		h.anchorWalkFloor(1);
		h.bands(1000, 1000, 1, 1, 10);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		h.capture(0);
		for (int64_t f = 1; f <= 300; f++)
		{
			h.beforeAdvance();
			advance(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			truth.push_back(at);
			h.capture(f);
		}
		assert(h.anchors() >= 2);
		assert(h.bytes() <= 64u << 10);
		int64_t offered = 0;
		for (int64_t f = 0; f <= 300; f++)
		{
			if (h.nearest(f) != f) continue;
			offered++;
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
		}
		assert(offered > 0 && offered < 301);
		g_pad = 0;
	}

	{ // Off (TAStudio's "Greenzone" box, capturePeriod 0): nothing is stored
	  // while it lasts, what was stored stays, turning it on stores a whole
	  // state at the frame it resumes on, and an edit made meanwhile still keeps
	  // the timeline it replaced out. No epoch, state or delta is asked of the
	  // sandbox meanwhile, so it surveys no pages (user request, 2026-09-23).
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64u << 20);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		auto step = [&](int64_t f) {
			h.beforeAdvance();
			advance(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			if (truth.size() <= static_cast<size_t>(f)) truth.resize(static_cast<size_t>(f) + 1);
			truth[static_cast<size_t>(f)] = at;
			h.capture(f);
		};
		h.capture(0);
		for (int64_t f = 1; f <= 20; f++) step(f);
		const int64_t anchorsBefore = h.anchors();
		const uint64_t bytesBefore = h.bytes();

		h.capturePeriod(0);
		const int64_t callsBefore = g_captureCalls;
		for (int64_t f = 21; f <= 40; f++) step(f);
		assert(g_captureCalls == callsBefore);        /* and nothing asked of the sandbox */
		assert(h.nearest(40) == 20);                  /* nothing stored meanwhile */
		assert(h.bytes() == bytesBefore);
		assert(h.anchors() == anchorsBefore);

		h.capturePeriod(1);
		h.capture(40);                                /* what TAStudio does on resuming */
		assert(h.nearest(40) == 40);
		assert(h.anchors() == anchorsBefore + 1);     /* a whole state, not a delta across the gap */
		for (int64_t f = 41; f <= 50; f++) step(f);
		assert(h.nearest(50) == 50);
		assert(h.anchors() == anchorsBefore + 1);     /* and deltas again after it */
		for (const int64_t f : { 5, 20, 40, 45, 50 })
		{
			assert(h.nearest(f) == f);
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
		}

		/* an edit behind the machine while suspended: the machine plays the old
		 * timeline on, and resuming there must not store it */
		assert(h.restore(50, error));
		h.capturePeriod(0);
		for (int64_t f = 51; f <= 60; f++) step(f);
		h.invalidateAfter(54);
		h.capturePeriod(1);
		h.capture(60);
		assert(h.nearest(60) <= 54);
		/* brought back to the edit, the machine is on the new timeline and resuming stores again */
		assert(h.restore(h.nearest(54), error));
		const int64_t back = h.nearest(54);
		for (int64_t f = back + 1; f <= 58; f++) step(f);
		assert(h.nearest(58) == 58);
	}

	{ // A long capture period still stores deltas: a stretch's length is
	  // counted in stored frames, not frames. With the period at 600 every
	  // other stored frame was an anchor (engine analysis, 2026-10-18).
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64u << 20);
		h.capturePeriod(600);
		h.capture(0);
		for (int64_t f = 1; f <= 6000; f++)
		{
			h.beforeAdvance();
			advance(f);
			h.capture(f);
		}
		assert(h.nearest(6000) == 6000 && h.count() == 11);
		assert(h.anchors() == 1);
	}

	{ // Sparse (capturePeriod N): only multiples of N are stored, as deltas that
	  // span the frames between - one epoch per stored frame, not per frame -
	  // and every stored frame restores exactly. Turning it on from off stores
	  // the current frame whatever N is (user request, 2026-09-23).
		const chimera::HostApi api = fakeHost();
		g_machine = Machine{};
		History h;
		h.configure(&api, nullptr, 64u << 20);
		std::vector<std::array<uint8_t, Machine::kCells>> truth(1);
		std::memcpy(truth[0].data(), g_machine.cell, Machine::kCells);
		auto step = [&](int64_t f) {
			h.beforeAdvance();
			advance(f);
			std::array<uint8_t, Machine::kCells> at{};
			std::memcpy(at.data(), g_machine.cell, Machine::kCells);
			if (truth.size() <= static_cast<size_t>(f)) truth.resize(static_cast<size_t>(f) + 1);
			truth[static_cast<size_t>(f)] = at;
			h.capture(f);
		};
		h.capture(0);
		for (int64_t f = 1; f <= 10; f++) step(f);
		assert(h.nearest(10) == 10);

		h.capturePeriod(8);
		const int64_t anchorsBefore = h.anchors();
		const int64_t epochsBefore = g_epochBegins;
		for (int64_t f = 11; f <= 100; f++) step(f);
		for (int64_t f = 11; f <= 100; f++) assert(h.nearest(f) == (f < 16 ? 10 : f / 8 * 8));
		assert(h.anchors() == anchorsBefore);               /* deltas, not whole states */
		assert(g_epochBegins - epochsBefore <= 12);         /* 11 stored frames, not 90 */
		for (const int64_t f : { 10, 16, 56, 96 })
		{
			assert(h.restore(f, error));
			assert(std::memcmp(g_machine.cell, truth[static_cast<size_t>(f)].data(), Machine::kCells) == 0);
		}

		/* off, then on again at a frame that is no multiple: stored there at once */
		assert(h.restore(96, error));
		for (int64_t f = 97; f <= 100; f++) step(f);
		h.capturePeriod(0);
		for (int64_t f = 101; f <= 110; f++) step(f);
		h.capturePeriod(32);
		h.capture(110);                                       /* what the session does on turning it on */
		assert(h.nearest(110) == 110);
		for (int64_t f = 111; f <= 140; f++) step(f);
		assert(h.nearest(127) == 110);
		assert(h.nearest(140) == 128);
		assert(h.restore(128, error));
		assert(std::memcmp(g_machine.cell, truth[128].data(), Machine::kCells) == 0);

		/* and back to every frame */
		for (int64_t f = 129; f <= 140; f++) step(f);
		h.capturePeriod(1);
		for (int64_t f = 141; f <= 150; f++) step(f);
		assert(h.nearest(150) == 150);
		assert(h.nearest(145) == 145);
	}

	/* the spill file belongs to the history and goes with it */
	assert(spillFileIn("work-history-spill").empty());
	removeTree("work-history-spill");

	std::remove(kPath);
	std::printf("test_state_history: ok\n");
	return 0;
}
