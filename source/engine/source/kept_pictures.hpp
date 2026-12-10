/* kept_pictures.hpp - the pictures of frames already drawn, kept by frame.
 *
 * A machine put back on a frame it has been on before draws that frame's
 * picture again, and a renderer on the far side of the GPU bridge draws it
 * wrong for a while after a state load: its textures and buffers are rebuilt
 * as the game touches them, and until it has, what comes back is pieces of
 * the picture before the load (chimera#187, chimera#190). The picture a frame
 * had the first time is the same picture, so it is kept here - compressed,
 * within a budget of its own, the least recently used going first - and shown
 * instead.
 *
 * Nothing here is part of a savestate, a history file or a movie: it is what
 * was on the screen, and a session that has none shows what the core draws,
 * as it always did.
 *
 * Packing a picture is the cost - milliseconds for a large one, measured in
 * test_kept_pictures.cpp - and the frame that was just shown has none to
 * spare, so it is done on a helper thread (work_thread.hpp, and by its
 * rules): keep() copies the picture and posts it, the helper packs the copy
 * and leaves the result in an outbox, and the result is taken in the next
 * time this is asked anything. A caller sees none of that: a frame asked for
 * while its picture is still being packed is waited for, anything that
 * forgets pictures waits for what is in flight first, and when the helper is
 * three pictures behind the next one is simply not kept.
 *
 * A large picture is cut into horizontal bands of whole rows, each packed as
 * a zstd frame of its own (chimera issue 801, user-decided 2026-12-10). The
 * thread that shows it unpacks one band and a few workers unpack the others
 * at the same time (band_pool.hpp), and the helper packs them the same way.
 * At 1920x1080 a whole picture took about 8 ms to unpack and 28 ms to pack
 * on one thread. The bands are in memory only, like everything here; how
 * many a picture gets is bandsFor() below, and what is shown is the same
 * bytes whatever the number.
 */
#pragma once

#include "band_pool.hpp"
#include "work_thread.hpp"
#include "zstd_dyn.hpp"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

class CeKeptPictures
{
public:
	/* 0 switches it off and forgets everything. */
	void budget(uint64_t bytes);
	uint64_t budget() const { return m_budget; }
	uint64_t bytes() { settle(); return m_bytes; }
	int64_t count() { settle(); return static_cast<int64_t>(m_byFrame.size()); }
	bool has(int64_t frame) { settle(); return m_byFrame.count(frame) != 0; }
	/* how many times a frame waited for the helper (for the tests) */
	uint64_t waits() const { return m_waits; }
	/* how many picture-sized blocks have had to be made, by keep() to copy a
	 * picture into and by the helper to pack one into (for the tests) */
	uint64_t blocksMade() const { return m_blocksMade + m_packer->made.load(); }

	/* A picture larger than this is not kept: copying it would itself cost
	 * the frame too much. 16 MiB is 2560x1600. */
	static constexpr size_t MaxRawBytes = size_t{ 16 } << 20;

	/* Keeps a frame's picture (BGRA, w x h), replacing one it had. False when
	 * it is off, the picture is empty or would not fit the whole budget, or
	 * there is no compressor to be had. */
	bool keep(int64_t frame, const uint32_t *bgra, int32_t w, int32_t h);

	/* The picture kept for a frame, into `out` (at least capacity pixels):
	 * true, with its size, when there is one and it fits. */
	bool show(int64_t frame, uint32_t *out, size_t capacity, int32_t *w, int32_t *h);

	/* How many bands a w x h picture is cut into: one per BandBytes of it,
	 * at least 1, at most `most` (MaxBands) and never more than its rows.
	 * Both numbers were measured (docs/design-principles.md, issue 801). */
	static constexpr size_t BandBytes = size_t{ 512 } << 10;
	static constexpr int32_t MaxBands = 8;
	/* A picture that packs to less than this a band is packed again whole,
	 * as one band: a flat picture (a loading screen, black) unpacks faster
	 * than workers can be woken, and zstd unpacks it faster in one frame
	 * than in eight (0.55 against 0.82 ms at 1080p, measured). */
	static constexpr size_t WholeBytes = size_t{ 64 } << 10;
	static int32_t bandsFor(int32_t w, int32_t h, int32_t most = MaxBands);
	/* For the tests and measurements: how many bands the frame's picture has
	 * (0: none kept), and at most how many the pictures kept from now on get
	 * (1: one zstd frame a picture, as before 2026-12-10). */
	int32_t bands(int64_t frame);
	void mostBands(int32_t most) { m_mostBands = most < 1 ? 1 : (most > MaxBands ? MaxBands : most); }
	/* the workers that pack and unpack bands (for the tests) */
	const chimera::BandPool &pool() const { return *m_pool; }

	/* The timeline changed after this frame: what was drawn past it was drawn
	 * for input that is no longer the movie's. */
	void dropAfter(int64_t frame);
	void drop(int64_t frame);
	void clear();

private:
	struct Picture
	{
		int32_t w = 0, h = 0;
		std::vector<uint8_t> packed; /* its bands' zstd frames, one after the other */
		std::vector<uint32_t> ends;  /* where each band's frame ends in `packed` */
		int32_t rows = 0;            /* rows a band, the last one's may be fewer */
		uint64_t used = 0; /* when it was last kept or shown */
	};
	/* what the helper hands back: owned by whoever holds it, never the store's */
	struct Packed
	{
		int64_t frame = 0;
		int32_t w = 0, h = 0;
		std::vector<uint8_t> bytes; /* empty: it could not be packed */
		std::vector<uint32_t> ends;
		int32_t rows = 0;
	};
	struct Outbox
	{
		std::mutex lock;
		std::vector<Packed> done;
		/* copies the helper has packed, kept to copy the next pictures into.
		 * A picture is megabytes, and a new block that size is memory the
		 * copy has to fault in page by page; on Windows it comes straight
		 * from the system and goes back after packing, every frame (issue
		 * 770). At most SpareBlocks are kept. */
		std::vector<std::vector<uint32_t>> spare;
	};
	static constexpr size_t SpareBlocks = 3;
	/* What the helper packs with, kept from one picture to the next: the room
	 * each band is packed into, and a zstd context for each thread packing
	 * (the band pool's slots). Made new for every picture they were 9 MB and
	 * more of memory the helper faulted in, and freed again: about a fifth of
	 * the packing's time at 1080p with every block fresh from the system, as
	 * on Windows (issue 772). One picture is packed at a time, band i's room
	 * only by the thread that took band i and a slot's context only by its
	 * thread; clear() frees them once the helper has stopped. */
	struct Packer
	{
		const chimera::ZstdApi *z = nullptr; /* set by the helper before any band is packed */
		std::vector<uint8_t> rooms[MaxBands];
		void *streams[MaxBands] = {};
		std::atomic<uint64_t> made{ 0 }; /* rooms made, for the tests */
		~Packer();
		void release();
		/* `n` bytes packed into band i's room with slot's context: how many it
		 * took, 0 when it could not. `grow` false: in the room it has, 0 when
		 * it does not fit. */
		size_t pack(size_t i, size_t slot, const void *src, size_t n, bool grow = true);
	};

	std::map<int64_t, Picture> m_byFrame;
	std::map<uint64_t, int64_t> m_byUse; /* oldest first */
	uint64_t m_budget = 0, m_bytes = 0, m_clock = 0;
	std::shared_ptr<Outbox> m_outbox = std::make_shared<Outbox>();
	std::shared_ptr<Packer> m_packer = std::make_shared<Packer>();
	/* zstd's contexts that unpack bands, one for each thread unpacking (the
	 * band pool's slots), kept from one picture shown to the next. One
	 * picture is shown at a time; freed by clear(). */
	struct Unpacker
	{
		const chimera::ZstdApi *z = nullptr;
		void *streams[MaxBands] = {};
		~Unpacker() { release(); }
		void release();
		/* a zstd frame unpacked, with slot's context, into exactly `n` bytes at `to` */
		bool unpack(size_t slot, const uint8_t *src, size_t len, void *to, size_t n);
	};
	Unpacker m_unpacker;
	std::set<int64_t> m_packing; /* frames posted and not taken in yet */
	uint64_t m_waits = 0;        /* settles that had something still out, for the tests */
	uint64_t m_blocksMade = 0;   /* copies keep() could not make in a spare block, for the tests */
	int32_t m_mostBands = MaxBands;
	/* declared before the helper, so that it is stopped after it: the helper's jobs use it */
	std::shared_ptr<chimera::BandPool> m_pool = std::make_shared<chimera::BandPool>("picture-bands");
	chimera::WorkThread m_helper{ "pictures" };

	void touch(int64_t frame, Picture &p);
	void evict();
	void takeIn();  /* what the helper has finished */
	void settle();  /* ...after waiting for what it has not */
};
