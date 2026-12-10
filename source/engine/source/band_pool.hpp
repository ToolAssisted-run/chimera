/* band_pool.hpp - a few worker threads that share one job split into pieces.
 *
 * WHY THIS EXISTS. A kept picture (kept_pictures.hpp) is cut into horizontal
 * bands, each compressed on its own, so that showing one can unpack its
 * bands at the same time on several processors instead of one after the
 * other (chimera issue 801, user-decided 2026-12-10). At 1920x1080 a whole
 * picture took about 8 ms to unpack on the thread that runs the machine.
 *
 * WHAT IT IS. run(n, helpers, job) calls job(0, slot) .. job(n - 1, slot)
 * and returns when every one has returned. The thread that calls it takes
 * pieces too, and up to `helpers` workers join it, each taking the next
 * piece nobody has taken. `slot` numbers the threads that took part, from 0
 * and never as many as the pieces, so that a job can give each thread its
 * own things to work with (a zstd context) and reuse them from one piece to
 * the next. A worker busy elsewhere is not waited for: the caller goes on with
 * the pieces left, and with no worker at all it does them all, in order, as
 * one thread did before this existed. So the result never depends on how
 * many workers there are - only how soon it is ready does.
 *
 * WHAT IT COSTS.
 * - No thread is made until a job with more than one piece asks for help,
 *   so a session that keeps no large picture never has one.
 * - A worker with nothing to do sleeps; it never spins.
 * - There are never more workers than the processors this process may run
 *   on, less one (the caller's), and never more than MaxWorkers. On a
 *   machine with one processor, or with CHIMERA_HELPERS=0 (work_thread.hpp),
 *   there are none and everything happens on the caller's thread.
 * - stop() (and the destructor) wakes and joins every worker. A worker only
 *   ever runs pieces of a job whose caller is waiting for it, so stopping
 *   never waits for more than the pieces in hand.
 *
 * A piece must not throw: one that does is counted as done and said on
 * stderr, like a job on a WorkThread.
 */
#ifndef CHIMERA_BAND_POOL_HPP
#define CHIMERA_BAND_POOL_HPP

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace chimera
{

class BandPool
{
public:
	/* A kept picture has at most 8 bands; the caller takes one of them. */
	static constexpr size_t MaxWorkers = 7;

	explicit BandPool(const char *name);
	~BandPool();

	BandPool(const BandPool &) = delete;
	BandPool &operator=(const BandPool &) = delete;

	using Job = std::function<void(size_t piece, size_t slot)>;
	/* job(0, slot) .. job(n - 1, slot), on this thread and up to `helpers`
	 * workers.
	 * `urgent`: its pieces go ahead of any already waiting for a worker (a
	 * thread that has stopped for the result, as the machine's has). Safe to
	 * call from more than one thread at once. */
	void run(size_t n, size_t helpers, const Job &job, bool urgent = false);

	/* Joins every worker. The next run() that wants help starts them again. */
	void stop();

	/* Workers running now (for the tests). */
	size_t workers() const;

	/* The most workers there will ever be: one fewer than the processors the
	 * process may run on, at most MaxWorkers, and 0 when helpers are off. */
	size_t most() const { return m_most; }

	/* The processors this process may run on: on Linux its affinity (so
	 * `taskset -c 0,1` counts 2), elsewhere the machine's. At least 1. */
	static size_t processors();

private:
	struct Batch;
	void grow(size_t want); /* with m_lock held */
	void work();
	static void take(Batch &b);

	const char *m_name;
	size_t m_most = 0;
	mutable std::mutex m_lock;
	std::condition_variable m_wake;
	std::deque<std::shared_ptr<Batch>> m_tickets; /* one per worker asked to help */
	std::vector<std::thread> m_threads;
	bool m_stopping = false;
};

} // namespace chimera

#endif
