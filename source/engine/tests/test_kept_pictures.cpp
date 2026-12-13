/* test_kept_pictures.cpp - the pictures of frames already drawn (chimera#190).
 *
 * A picture kept comes back bit for bit and with its size; the least recently
 * used go first when the budget is full; what was drawn past an edit is
 * forgotten; and switched off it keeps nothing. A large picture is kept in
 * bands, unpacked and packed on a few workers at once (issue 801), and comes
 * back the same bytes as one kept whole; the workers start only when a
 * picture needs them, never outnumber the processors, and stop with the
 * pictures.
 *
 * Plain asserts, run by `meson test -C build/meson-linux`.
 * `test_kept_pictures --measure [picture.bgra]` measures keeping and showing
 * a 1920x1080 picture with 1, 2, 4 and 8 bands instead (a few minutes): a
 * detailed picture (the file, raw BGRA, when given) and a flat one.
 */

#include "../source/kept_pictures.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifdef __linux__
#include <dirent.h>
#include <sched.h>
#include <sys/resource.h>
#endif

namespace
{
/* pages this thread has faulted in so far (Linux; 0 elsewhere) */
long faultsHere()
{
#if defined(__linux__) && defined(RUSAGE_THREAD)
	struct rusage u = {};
	return getrusage(RUSAGE_THREAD, &u) == 0 ? u.ru_minflt + u.ru_majflt : 0;
#else
	return 0;
#endif
}

std::vector<uint32_t> picture(uint32_t seed, int32_t w, int32_t h, bool noisy)
{
	std::vector<uint32_t> p((size_t)w * (size_t)h);
	std::mt19937 rng(seed);
	for (size_t i = 0; i < p.size(); i++) p[i] = noisy ? (uint32_t)rng() : 0xFF000000u | (seed * 97u + (uint32_t)(i / 64));
	return p;
}

/* Keeps a picture and waits for it, the way a test wants it: a frame of a
 * game is followed by a sixtieth of a second, a line of a test by nothing,
 * and a helper three pictures behind is told to keep no more. */
bool keepNow(CeKeptPictures &kept, int64_t frame, const std::vector<uint32_t> &p, int32_t w, int32_t h)
{
	return kept.keep(frame, p.data(), w, h) && kept.has(frame);
}

/* A picture like a game's detailed scene: smooth shading, flat tiles, and
 * fine noise over two fifths of it. zstd level 1 packs it to about 40% at
 * 1920x1080 (3,222 KiB), as it did the game frame of issue 801 (3,127 KiB of
 * 8,100). */
std::vector<uint32_t> detailed(int32_t w, int32_t h, uint32_t seed)
{
	std::vector<uint32_t> p((size_t)w * (size_t)h);
	std::mt19937 rng(seed);
	for (int32_t y = 0; y < h; y++)
		for (int32_t x = 0; x < w; x++)
		{
			const double u = x / 1920.0, v = y / 1080.0;
			const int tile = ((x / 48) + (y / 32)) & 3;
			const bool grainy = ((x / 40) * 7 + (y / 40) * 13) % 100 < 40;
			int c[3];
			for (int k = 0; k < 3; k++)
			{
				const double a = 128 + 70 * std::sin(6.0 * u + 2.0 * k + 3.0 * v) + 40 * std::cos(9.0 * v - 1.5 * k) + tile * 9;
				c[k] = (int)a + (grainy ? (int)(rng() % 3) - 1 : 0);
				c[k] = c[k] < 0 ? 0 : (c[k] > 255 ? 255 : c[k]);
			}
			p[(size_t)y * w + x] = 0xFF000000u | (uint32_t)c[2] << 16 | (uint32_t)c[1] << 8 | (uint32_t)c[0];
		}
	return p;
}

/* A mostly flat picture: a loading screen, a dark corridor. */
std::vector<uint32_t> flat(int32_t w, int32_t h)
{
	std::vector<uint32_t> p((size_t)w * (size_t)h, 0xFF101018u);
	for (int32_t y = h / 2 - 20; y < h / 2 + 20; y++)
		for (int32_t x = w / 3; x < 2 * w / 3; x++) p[(size_t)y * w + x] = 0xFFE0E0E0u;
	return p;
}

#ifdef __linux__
/* threads of this process now */
int threadsNow()
{
	int n = 0;
	if (DIR *d = opendir("/proc/self/task"))
	{
		while (dirent *e = readdir(d)) n += e->d_name[0] != '.' ? 1 : 0;
		closedir(d);
	}
	return n;
}

/* ...once threads already joined have left the list too: the system takes a
 * thread out of it a moment after its join has returned */
int threadsSettled(int want)
{
	int n = threadsNow();
	for (int i = 0; i < 200 && n > want; i++)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		n = threadsNow();
	}
	return n;
}

/* the count once threads joined before it have left the list: the same for
 * 100 ms (at most 2 s). Counted at once, a thread the test before joined
 * can still be listed, and the count after then never comes down to it
 * (seen on the x64 runner, 2026-12-13) */
int threadsSteady()
{
	int n = threadsNow(), same = 0;
	for (int i = 0; i < 200 && same < 10; i++)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		const int m = threadsNow();
		same = m == n ? same + 1 : 0;
		n = m;
	}
	return n;
}
#endif

void aPictureComesBackWhole()
{
	CeKeptPictures kept;
	const auto a = picture(1, 320, 240, false), b = picture(2, 640, 480, true);
	assert(!kept.keep(5, a.data(), 320, 240) && kept.count() == 0); /* off until given a budget */
	kept.budget(64u << 20);
	assert(keepNow(kept, 5, a, 320, 240) && keepNow(kept, 9, b, 640, 480));
	assert(kept.count() == 2 && kept.has(5) && kept.has(9) && !kept.has(6));
	assert(kept.bytes() > 0 && kept.bytes() < (a.size() + b.size()) * 4 + 4096);

	std::vector<uint32_t> out(640 * 480, 0x12345678u);
	int32_t w = 0, h = 0;
	assert(kept.show(5, out.data(), out.size(), &w, &h) && w == 320 && h == 240);
	assert(std::memcmp(out.data(), a.data(), a.size() * 4) == 0 && out[a.size()] == 0x12345678u);
	assert(kept.show(9, out.data(), out.size(), &w, &h) && w == 640 && h == 480);
	assert(std::memcmp(out.data(), b.data(), b.size() * 4) == 0);
	assert(!kept.show(6, out.data(), out.size(), &w, &h));
	/* a buffer too small for it gets nothing, and the picture stays */
	assert(!kept.show(9, out.data(), 100, &w, &h) && kept.has(9));

	/* kept again, a frame has the new picture */
	assert(keepNow(kept, 5, b, 640, 480) && kept.count() == 2);
	assert(kept.show(5, out.data(), out.size(), &w, &h) && w == 640 && std::memcmp(out.data(), b.data(), b.size() * 4) == 0);

	kept.budget(0);
	assert(kept.count() == 0 && kept.bytes() == 0 && !kept.keep(5, a.data(), 320, 240));
}

void theLeastRecentlyUsedGoFirst()
{
	CeKeptPictures kept;
	/* noise does not compress: each picture is about its own size, 64 KiB */
	const int32_t w = 128, h = 128;
	kept.budget(5 * 70000);
	for (int64_t f = 0; f < 5; f++)
	{
		const auto p = picture((uint32_t)f + 10, w, h, true);
		assert(keepNow(kept, f, p, w, h));
	}
	assert(kept.count() == 5);
	std::vector<uint32_t> out((size_t)w * h);
	int32_t gw, gh;
	assert(kept.show(0, out.data(), out.size(), &gw, &gh)); /* 0 was the oldest; now it is the newest */
	const auto more = picture(99, w, h, true);
	assert(keepNow(kept, 7, more, w, h) && keepNow(kept, 8, more, w, h));
	assert(kept.bytes() <= kept.budget());
	assert(kept.has(0) && !kept.has(1) && !kept.has(2) && kept.has(3) && kept.has(4) && kept.has(7) && kept.has(8));

	/* one larger than the whole budget is not kept, and costs nothing that was */
	const auto huge = picture(5, 512, 512, true);
	const int64_t before = kept.count();
	kept.keep(20, huge.data(), 512, 512);
	assert(kept.count() == before && !kept.has(20));
	/* and one too large to copy in a frame's time is refused outright */
	std::vector<uint32_t> vast(CeKeptPictures::MaxRawBytes / 4 + 16);
	assert(!kept.keep(21, vast.data(), (int32_t)vast.size() / 16, 16) && !kept.has(21));
}

void whatWasDrawnPastAnEditIsForgotten()
{
	CeKeptPictures kept;
	kept.budget(16u << 20);
	const auto p = picture(3, 64, 64, false);
	for (int64_t f : { 10, 11, 12, 30, 31 }) assert(keepNow(kept, f, p, 64, 64));
	kept.dropAfter(12);
	assert(kept.count() == 3 && kept.has(12) && !kept.has(30) && !kept.has(31));
	const uint64_t left = kept.bytes();
	kept.dropAfter(100);
	assert(kept.count() == 3 && kept.bytes() == left);
	kept.drop(11);
	kept.drop(11);
	assert(kept.count() == 2 && !kept.has(11));
	kept.dropAfter(-1);
	assert(kept.count() == 0 && kept.bytes() == 0);
}

/* What keeping a picture costs the frame it is kept on: printed, not held to
 * a number - the machine running the test is not the one running a game. The
 * picture is a game's kind: smooth areas, edges, some noise. */
/* The helper is never more than three pictures behind: the frame that would
 * make it four keeps none, and nothing is lost but that picture. Forgetting
 * waits for what is being packed, so a picture posted before an edit cannot
 * come back after it. */
void aHelperThatIsBehindKeepsNoMore()
{
	CeKeptPictures kept;
	kept.budget(512u << 20);
	const auto big = picture(8, 1600, 1200, true);
	int taken = 0;
	for (int64_t f = 0; f < 40; f++) taken += kept.keep(f, big.data(), 1600, 1200) ? 1 : 0;
	assert(taken >= 1 && taken <= 40);
	assert(kept.count() == taken); /* every one taken in is there, once waited for */
	kept.keep(100, big.data(), 1600, 1200);
	kept.keep(101, big.data(), 1600, 1200);
	kept.dropAfter(50); /* while they are being packed */
	assert(!kept.has(100) && !kept.has(101) && kept.count() == taken);
	std::printf("a helper kept %d of 40 pictures posted with no time between them\n", taken);
}

/* Recording forgets what is past the frame being recorded, every frame, and
 * the picture still being packed then is the previous frame's own - which
 * stays. Waiting for it anyway put the packing in line with the core. */
void recordingDoesNotWaitForThePictureItKeeps()
{
	CeKeptPictures kept;
	kept.budget(256u << 20);
	const auto big = picture(3, 1600, 1200, true);
	assert(kept.keep(5, big.data(), 1600, 1200));
	const uint64_t before = kept.waits();
	kept.dropAfter(5);   /* recording frame 6: frame 5's picture is kept */
	assert(kept.waits() == before);
	kept.dropAfter(4);   /* an edit at 5: that picture is forgotten, done or not */
	assert(!kept.has(5));
}

/* A picture is copied into a block the helper is done with, not a new one:
 * a 1080p picture is 8 MB, and a new block that size is memory the copy
 * faults in page by page, every frame - on Windows straight from the system
 * (issue 770). A larger picture needs a larger block; forgetting everything
 * gives the blocks back. */
void aPictureIsCopiedIntoABlockAlreadyMade()
{
	CeKeptPictures kept;
	kept.budget(256u << 20);
	const auto small = picture(4, 320, 240, true), large = picture(5, 640, 480, true);
	/* blocks a size: the copy, and the room the helper packs each band into
	 * (issue 772; one band at 320x240, issue 801) */
	assert(CeKeptPictures::bandsFor(320, 240) == 1);
	const uint64_t largeBlocks = 1 + (uint64_t)CeKeptPictures::bandsFor(640, 480);
	for (int64_t f = 0; f < 20; f++) assert(keepNow(kept, f, small, 320, 240));
	assert(kept.count() == 20 && kept.blocksMade() == 2);
	/* the larger picture's first band is packed into the room the small one
	 * had, made larger */
	assert(keepNow(kept, 20, large, 640, 480) && kept.blocksMade() == 2 + largeBlocks);
	for (int64_t f = 21; f < 30; f++) assert(keepNow(kept, f, f % 2 == 0 ? small : large, f % 2 == 0 ? 320 : 640, f % 2 == 0 ? 240 : 480));
	assert(kept.blocksMade() == 2 + largeBlocks);
	/* and what was copied into an old block is the new picture, bit for bit */
	std::vector<uint32_t> out(large.size());
	int32_t w = 0, h = 0;
	assert(kept.show(28, out.data(), out.size(), &w, &h) && w == 320 && std::memcmp(out.data(), small.data(), small.size() * 4) == 0);
	assert(kept.show(29, out.data(), out.size(), &w, &h) && w == 640 && std::memcmp(out.data(), large.data(), large.size() * 4) == 0);
	kept.budget(0);
	kept.budget(256u << 20);
	assert(keepNow(kept, 0, small, 320, 240) && kept.blocksMade() == 4 + largeBlocks);
}

/* A picture kept in bands comes back the same bytes as one kept whole, and
 * as it was given: for pictures whose rows do not divide by the bands, with
 * fewer rows than bands, flat (which is packed again whole) and detailed
 * (issue 801). */
void bandsComeBackTheSameBytes()
{
	/* how many: one per 512 KiB, 8 at most, never more than the rows */
	assert(CeKeptPictures::bandsFor(320, 240) == 1);
	assert(CeKeptPictures::bandsFor(640, 480) == 2);
	assert(CeKeptPictures::bandsFor(1280, 720) == 7);
	assert(CeKeptPictures::bandsFor(1920, 1080) == 8);
	assert(CeKeptPictures::bandsFor(1920, 1080, 1) == 1);
	assert(CeKeptPictures::bandsFor(262144, 3) == 3);
	assert(CeKeptPictures::bandsFor(0, 0) == 1);

	struct Case
	{
		int32_t w, h, bands;
		std::vector<uint32_t> p;
	};
	std::vector<Case> cases;
	cases.push_back({ 1920, 1080, 8, detailed(1920, 1080, 1) });
	cases.push_back({ 1920, 1080, 1, flat(1920, 1080) }); /* packs to almost nothing: kept whole */
	cases.push_back({ 1001, 777, 5, picture(6, 1001, 777, true) }); /* 5 bands of 156 rows, the last 153 */
	cases.push_back({ 116509, 9, 5, picture(7, 116509, 9, true) }); /* 8 asked: 5 bands of 2 rows, the last 1 */
	cases.push_back({ 262144, 3, 3, picture(8, 262144, 3, true) });  /* a row a band */
	cases.push_back({ 33, 7, 1, picture(9, 33, 7, true) });
	CeKeptPictures banded, whole;
	banded.budget(512u << 20);
	whole.budget(512u << 20);
	whole.mostBands(1);
	for (size_t i = 0; i < cases.size(); i++)
	{
		const Case &c = cases[i];
		const int64_t f = (int64_t)i;
		assert(keepNow(banded, f, c.p, c.w, c.h) && keepNow(whole, f, c.p, c.w, c.h));
		assert(banded.bands(f) == c.bands && whole.bands(f) == 1);
		std::vector<uint32_t> a(c.p.size() + 16, 0xA5A5A5A5u), b(c.p.size() + 16, 0x5A5A5A5Au);
		int32_t w = 0, h = 0;
		assert(banded.show(f, a.data(), a.size(), &w, &h) && w == c.w && h == c.h);
		assert(whole.show(f, b.data(), b.size(), &w, &h) && w == c.w && h == c.h);
		assert(std::memcmp(a.data(), c.p.data(), c.p.size() * 4) == 0);
		assert(std::memcmp(b.data(), c.p.data(), c.p.size() * 4) == 0);
		assert(a[c.p.size()] == 0xA5A5A5A5u && a.back() == 0xA5A5A5A5u); /* and nothing past it */
	}
	assert(banded.bands(99) == 0);
	/* shown again and again, from any thread's band, the same */
	std::vector<uint32_t> out(1920 * 1080);
	int32_t w = 0, h = 0;
	for (int k = 0; k < 20; k++)
	{
		std::fill(out.begin(), out.end(), (uint32_t)k);
		assert(banded.show(0, out.data(), out.size(), &w, &h) && std::memcmp(out.data(), cases[0].p.data(), out.size() * 4) == 0);
	}
}

/* The pool does every piece once, on threads numbered from 0 and fewer
 * than the pieces, with or without workers to help, and from two threads
 * at once (the helper packing while the machine's thread shows). */
void thePoolDoesEveryPieceOnce()
{
	chimera::BandPool pool("test");
	for (const size_t helpers : { 0u, 1u, 3u, 7u })
		for (const size_t n : { 1u, 2u, 5u, 8u, 100u })
		{
			std::vector<std::atomic<int>> done(n);
			std::vector<std::atomic<int>> slotOf(n);
			pool.run(n, helpers, [&](size_t i, size_t slot) {
				done[i]++;
				slotOf[i] = (int)slot;
			});
			for (size_t i = 0; i < n; i++) assert(done[i] == 1 && (size_t)slotOf[i] < std::min(n, helpers + 1));
		}
	std::atomic<int> total{ 0 };
	std::thread other([&] { for (int k = 0; k < 200; k++) pool.run(8, 7, [&](size_t, size_t) { total++; }); });
	for (int k = 0; k < 200; k++) pool.run(8, 7, [&](size_t, size_t) { total++; }, true);
	other.join();
	assert(total == 2 * 200 * 8);
	assert(pool.workers() <= pool.most());
	pool.stop();
	assert(pool.workers() == 0);
}

/* The workers start only for a picture that has bands, are never more than
 * the processors less one, and are gone with the pictures: switched off,
 * and with the session's pictures themselves (issue 801). */
void theWorkersComeAndGoWithThePictures()
{
	const size_t cpus = chimera::BandPool::processors();
#ifdef __linux__
	const int before = threadsSteady();
#endif
	{
		CeKeptPictures kept;
		const chimera::BandPool &pool = kept.pool();
		assert(pool.most() <= chimera::BandPool::MaxWorkers && pool.most() <= cpus - 1);
		assert(pool.workers() == 0);
		kept.budget(256u << 20);
		const auto small = picture(1, 320, 240, true);
		assert(keepNow(kept, 1, small, 320, 240));
		std::vector<uint32_t> out(1920 * 1080);
		int32_t w = 0, h = 0;
		assert(kept.show(1, out.data(), out.size(), &w, &h));
		assert(pool.workers() == 0); /* one band: nobody to help */
		const auto big = detailed(1920, 1080, 2);
		assert(keepNow(kept, 2, big, 1920, 1080) && kept.show(2, out.data(), out.size(), &w, &h));
		assert(pool.workers() <= pool.most());
		if (pool.most() > 0) assert(pool.workers() >= 1);
		kept.budget(0); /* switched off: the workers are gone */
		assert(pool.workers() == 0);
		kept.budget(256u << 20);
		assert(keepNow(kept, 3, big, 1920, 1080) && kept.show(3, out.data(), out.size(), &w, &h));
		assert(std::memcmp(out.data(), big.data(), out.size() * 4) == 0);
	}
#ifdef __linux__
	/* the helper and every worker joined: no thread left behind */
	const int after = threadsSettled(before);
	/* to stderr: a failed assert aborts, and printf's buffer is lost */
	if (after != before) std::fprintf(stderr, "threads: %d before, %d after\n", before, after);
	assert(after <= before);

	/* on two processors, one worker; on one, none, and the picture still
	 * comes back whole (the process is put on fewer processors for this) */
	cpu_set_t all;
	CPU_ZERO(&all);
	assert(sched_getaffinity(0, sizeof all, &all) == 0);
	std::vector<int> mine;
	for (int c = 0; c < CPU_SETSIZE && mine.size() < 2; c++)
		if (CPU_ISSET(c, &all)) mine.push_back(c);
	for (size_t keepOn = 1; keepOn <= mine.size(); keepOn++)
	{
		cpu_set_t few;
		CPU_ZERO(&few);
		for (size_t i = 0; i < keepOn; i++) CPU_SET(mine[i], &few);
		assert(sched_setaffinity(0, sizeof few, &few) == 0);
		assert(chimera::BandPool::processors() == keepOn);
		{
			CeKeptPictures kept;
			kept.budget(256u << 20);
			assert(kept.pool().most() <= keepOn - 1);
			const auto big = detailed(1920, 1080, 3);
			std::vector<uint32_t> out(big.size());
			int32_t w = 0, h = 0;
			assert(keepNow(kept, 0, big, 1920, 1080) && kept.show(0, out.data(), out.size(), &w, &h));
			assert(std::memcmp(out.data(), big.data(), out.size() * 4) == 0);
			assert(kept.pool().workers() <= keepOn - 1);
		}
		assert(sched_setaffinity(0, sizeof all, &all) == 0);
	}
	std::printf("the workers: %zu at most on %zu processors, none left behind\n", std::min(cpus - 1, chimera::BandPool::MaxWorkers), cpus);
#endif
}

void whatAFrameCosts()
{
	for (const auto &size : { std::pair<int32_t, int32_t>{ 640, 480 }, { 1280, 720 }, { 1920, 1080 } })
	{
		const int32_t w = size.first, h = size.second;
		std::vector<uint32_t> p((size_t)w * (size_t)h);
		std::mt19937 rng(7);
		for (int32_t y = 0; y < h; y++)
			for (int32_t x = 0; x < w; x++)
				p[(size_t)y * w + x] = 0xFF000000u | (uint32_t)((x / 3 + y / 5) & 0xFF) << 16 | (uint32_t)((x ^ y) & 0xF0) << 8
					| (uint32_t)((x * y / 97) & 0xFF) | ((rng() & 7) == 0 ? rng() & 0x0F0F0F : 0);
		CeKeptPictures kept;
		kept.budget(256u << 20);
		const auto t0 = std::chrono::steady_clock::now();
		/* one at a time, as frames come: what the frame pays is the copy, and
		 * the helper's part is waited for apart */
		double paid = 0;
		long faults = 0;
		for (int64_t f = 0; f < 10; f++)
		{
			p[(size_t)f] ^= 1;
			const long f0 = faultsHere();
			const auto k0 = std::chrono::steady_clock::now();
			assert(kept.keep(f, p.data(), w, h));
			paid += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - k0).count();
			faults += faultsHere() - f0;
			assert(kept.has(f));
		}
		const auto t1 = std::chrono::steady_clock::now();
		std::vector<uint32_t> out(p.size());
		int32_t gw, gh;
		for (int64_t f = 0; f < 10; f++) assert(kept.show(f, out.data(), out.size(), &gw, &gh));
		const auto t2 = std::chrono::steady_clock::now();
		const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count() / 10; };
		std::printf("%dx%d: a frame pays %.2f ms and %ld new pages to keep its picture (packing takes %.1f ms on the helper), %.1f ms to show one, %llu KiB each\n",
			w, h, paid / 10, faults / 10, ms(t0, t1), ms(t1, t2), (unsigned long long)(kept.bytes() / 10 / 1024));
	}
}
/* Pictures as a game at 30 frames a second hands them in: how many of them
 * the helper keeps (issue 772). Printed, not held to a number. */
void howManyAreKeptAt30Fps()
{
	const int32_t w = 1920, h = 1080;
	std::vector<uint32_t> p((size_t)w * (size_t)h);
	std::mt19937 rng(9);
	for (int32_t y = 0; y < h; y++)
		for (int32_t x = 0; x < w; x++)
			p[(size_t)y * w + x] = 0xFF000000u | (uint32_t)((x / 3 + y / 5) & 0xFF) << 16 | (uint32_t)((x ^ y) & 0xF0) << 8
				| (uint32_t)((x * y / 97) & 0xFF) | ((rng() & 7) == 0 ? rng() & 0x0F0F0F : 0);
	CeKeptPictures kept;
	kept.budget(1024u << 20);
	const int frames = 60;
	int taken = 0;
	const auto start = std::chrono::steady_clock::now();
	for (int f = 0; f < frames; f++)
	{
		p[(size_t)f * 977] ^= 0x10101;
		taken += kept.keep(f, p.data(), w, h) ? 1 : 0;
		std::this_thread::sleep_until(start + std::chrono::microseconds(33333) * (f + 1));
	}
	std::printf("1920x1080 at 30 pictures a second: %d of %d kept (%lld once the helper was waited for)\n", taken, frames, (long long)kept.count());
}

double median(std::vector<double> v)
{
	std::sort(v.begin(), v.end());
	return v.empty() ? 0 : v[v.size() / 2];
}

/* --measure: keeping and showing a 1920x1080 picture, by the number of bands
 * (issue 801). For each: what the frame pays to keep one (the copy), how long
 * the helper takes to pack it, how long showing one takes, its packed size,
 * and how many of 240 pictures handed in at 60 a second are kept while the
 * machine's thread is busy 8 ms of every frame. Medians. */
int measure(const char *file)
{
	const int32_t w = 1920, h = 1080;
	std::vector<uint32_t> scene = detailed(w, h, 5);
	if (file != nullptr)
	{
		FILE *f = std::fopen(file, "rb");
		assert(f != nullptr);
		const size_t got = std::fread(scene.data(), 4, scene.size(), f);
		std::fclose(f);
		assert(got == scene.size());
	}
	const std::vector<uint32_t> plain = flat(w, h);
	std::printf("%zu processors, %zu workers at most\n", chimera::BandPool::processors(), std::min(chimera::BandPool::processors() - 1, chimera::BandPool::MaxWorkers));
	for (int kind = 0; kind < 2; kind++)
	{
		const std::vector<uint32_t> &base = kind == 0 ? scene : plain;
		for (const int32_t most : { 1, 2, 4, 8 })
		{
			std::vector<uint32_t> p = base;
			CeKeptPictures kept;
			kept.budget(2048u << 20);
			kept.mostBands(most);
			std::vector<double> paid, packing, showing;
			for (int64_t f = 0; f < 31; f++)
			{
				p[(size_t)f * 7919] ^= 0x010101;
				const auto k0 = std::chrono::steady_clock::now();
				assert(kept.keep(f, p.data(), w, h));
				const auto k1 = std::chrono::steady_clock::now();
				assert(kept.has(f));
				const auto k2 = std::chrono::steady_clock::now();
				paid.push_back(std::chrono::duration<double, std::milli>(k1 - k0).count());
				packing.push_back(std::chrono::duration<double, std::milli>(k2 - k0).count());
			}
			std::vector<uint32_t> out(p.size());
			int32_t gw = 0, gh = 0;
			for (int k = 0; k < 101; k++)
			{
				const auto s0 = std::chrono::steady_clock::now();
				assert(kept.show(k % 31, out.data(), out.size(), &gw, &gh));
				showing.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s0).count());
			}
			const uint64_t kib = kept.bytes() / 31 / 1024;

			/* 60 a second, the machine's thread busy 8 ms of each */
			CeKeptPictures live;
			live.budget(2048u << 20);
			live.mostBands(most);
			int taken = 0;
			const int frames = 240;
			const auto start = std::chrono::steady_clock::now();
			for (int f = 0; f < frames; f++)
			{
				const auto tick = start + std::chrono::microseconds(16667) * f;
				while (std::chrono::steady_clock::now() < tick + std::chrono::milliseconds(8)) {}
				p[(size_t)f * 977] ^= 0x10101;
				taken += live.keep(f, p.data(), w, h) ? 1 : 0;
				std::this_thread::sleep_until(tick + std::chrono::microseconds(16667));
			}
			std::printf("%s, at most %d band(s), %d kept: keep %.2f ms on the frame + packing %.1f ms on the helper, show %.2f ms, %llu KiB; at 60 a second %d of %d kept\n",
				kind == 0 ? "detailed" : "flat", most, kept.bands(0), median(paid), median(packing), median(showing),
				(unsigned long long)kib, taken, frames);
			std::fflush(stdout);
		}
	}
	return 0;
}
} // namespace

int main(int argc, char **argv)
{
	if (argc > 1 && std::string(argv[1]) == "--measure") return measure(argc > 2 ? argv[2] : nullptr);
	aPictureComesBackWhole();
	theLeastRecentlyUsedGoFirst();
	whatWasDrawnPastAnEditIsForgotten();
	aHelperThatIsBehindKeepsNoMore();
	recordingDoesNotWaitForThePictureItKeeps();
	aPictureIsCopiedIntoABlockAlreadyMade();
	bandsComeBackTheSameBytes();
	thePoolDoesEveryPieceOnce();
	theWorkersComeAndGoWithThePictures();
	whatAFrameCosts();
	howManyAreKeptAt30Fps();
	std::printf("test_kept_pictures: ok\n");
	return 0;
}
