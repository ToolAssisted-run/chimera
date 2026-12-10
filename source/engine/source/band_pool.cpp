/* band_pool.cpp - see band_pool.hpp */
#include "band_pool.hpp"

#include "work_thread.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <exception>

#ifdef __linux__
#include <sched.h>
#endif

namespace chimera
{

struct BandPool::Batch
{
	const Job *job = nullptr;
	size_t n = 0;
	std::atomic<size_t> next{ 0 }; /* the next piece nobody has taken */
	std::atomic<size_t> slots{ 0 }; /* threads that have taken a piece */
	std::atomic<size_t> done{ 0 };
	std::mutex lock;               /* for the caller's wait on the last piece */
	std::condition_variable finished;
	const char *name = nullptr;
};

size_t BandPool::processors()
{
#ifdef __linux__
	cpu_set_t set;
	CPU_ZERO(&set);
	if (sched_getaffinity(0, sizeof set, &set) == 0)
	{
		const int n = CPU_COUNT(&set);
		if (n > 0) return static_cast<size_t>(n);
	}
#endif
	const unsigned n = std::thread::hardware_concurrency();
	return n > 0 ? n : 1;
}

BandPool::BandPool(const char *name) : m_name(name != nullptr ? name : "bands")
{
	if (WorkThread::allowed()) m_most = std::min(MaxWorkers, processors() - 1);
}

BandPool::~BandPool()
{
	stop();
}

size_t BandPool::workers() const
{
	std::lock_guard<std::mutex> hold(m_lock);
	return m_threads.size();
}

void BandPool::grow(size_t want)
{
	want = std::min(want, m_most);
	while (m_threads.size() < want)
	{
		try
		{
			m_threads.emplace_back([this] { work(); });
		}
		catch (const std::exception &)
		{
			/* a thread that will not start is not an error: fewer help, and
			 * no more are tried (want was worked out from the old m_most) */
			m_most = m_threads.size();
			std::fprintf(stderr, "[helpers] %s could not start a thread; %zu help\n", m_name, m_most);
			std::fflush(stderr);
			break;
		}
	}
}

/* Takes pieces of `b` until none is left. */
void BandPool::take(Batch &b)
{
	size_t slot = SIZE_MAX;
	for (;;)
	{
		const size_t i = b.next.fetch_add(1);
		if (i >= b.n) return;
		if (slot == SIZE_MAX) slot = b.slots.fetch_add(1);
		try
		{
			(*b.job)(i, slot);
		}
		catch (...)
		{
			std::fprintf(stderr, "[helpers] a piece of a job on %s failed\n", b.name);
			std::fflush(stderr);
		}
		if (b.done.fetch_add(1) + 1 == b.n)
		{
			/* under the lock, so the caller cannot check and then sleep past it */
			std::lock_guard<std::mutex> hold(b.lock);
			b.finished.notify_all();
		}
	}
}

void BandPool::run(size_t n, size_t helpers, const Job &job, bool urgent)
{
	if (n == 0) return;
	auto b = std::make_shared<Batch>();
	b->job = &job;
	b->n = n;
	b->name = m_name;
	size_t asked = 0;
	if (n > 1 && helpers > 0)
	{
		std::lock_guard<std::mutex> hold(m_lock);
		if (!m_stopping)
		{
			grow(std::min(helpers, n - 1));
			asked = std::min({ helpers, n - 1, m_threads.size() });
			for (size_t i = 0; i < asked; i++)
			{
				if (urgent) m_tickets.push_front(b);
				else m_tickets.push_back(b);
			}
		}
	}
	if (asked == 1) m_wake.notify_one();
	else if (asked > 1) m_wake.notify_all();
	take(*b);
	/* Pieces still in a worker's hands are finished there: the job they run
	 * is this caller's, and lives until this returns. A ticket no worker has
	 * picked up yet finds nothing left to take and is dropped. */
	std::unique_lock<std::mutex> hold(b->lock);
	b->finished.wait(hold, [&] { return b->done.load() == b->n; });
}

void BandPool::work()
{
	for (;;)
	{
		std::shared_ptr<Batch> b;
		{
			std::unique_lock<std::mutex> hold(m_lock);
			m_wake.wait(hold, [this] { return m_stopping || !m_tickets.empty(); });
			if (m_stopping) return;
			b = std::move(m_tickets.front());
			m_tickets.pop_front();
		}
		take(*b);
	}
}

void BandPool::stop()
{
	std::vector<std::thread> mine;
	{
		std::lock_guard<std::mutex> hold(m_lock);
		if (m_threads.empty()) return;
		m_stopping = true;
		mine.swap(m_threads);
	}
	m_wake.notify_all();
	for (std::thread &t : mine) t.join();
	std::lock_guard<std::mutex> hold(m_lock);
	/* tickets left belong to batches whose callers finish them themselves */
	m_tickets.clear();
	m_stopping = false;
}

} // namespace chimera
