/* kept_pictures.cpp - see kept_pictures.hpp */
#include "kept_pictures.hpp"

#include "zstd_dyn.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>

namespace
{
/* The workers that may join the helper in packing: with it, half the
 * processors at most. Packing is work in the background, beside the machine,
 * the window and the GPU's driver, and on a small machine it must not crowd
 * them; showing a picture, the machine's thread is waiting for it, and every
 * worker may help. On two processors no worker packs, as before. */
size_t packingHelpers(size_t bands)
{
	const size_t half = chimera::BandPool::processors() / 2;
	return half > 1 ? std::min(bands - 1, half - 1) : 0;
}
} // namespace

void CeKeptPictures::Unpacker::release()
{
	for (void *&s : streams)
	{
		if (s != nullptr && z != nullptr) z->freeDStream(s);
		s = nullptr;
	}
}

bool CeKeptPictures::Unpacker::unpack(size_t slot, const uint8_t *src, size_t len, void *to, size_t n)
{
	void *&stream = streams[slot];
	if (stream == nullptr) stream = z->createDStream();
	if (stream == nullptr) return false;
	z->initDStream(stream);
	chimera::ZstdApi::Buffer in{ src, len, 0 };
	chimera::ZstdApi::OutBuffer out{ to, n, 0 };
	bool ok = true;
	while (in.pos < in.size && ok)
	{
		const size_t before = in.pos + out.pos;
		const size_t r = z->decompressStream(stream, &out, &in);
		ok = z->isError(r) == 0 && in.pos + out.pos != before;
	}
	return ok && out.pos == n;
}

int32_t CeKeptPictures::bandsFor(int32_t w, int32_t h, int32_t most)
{
	if (w <= 0 || h <= 0) return 1;
	const size_t raw = static_cast<size_t>(w) * static_cast<size_t>(h) * sizeof(uint32_t);
	size_t n = std::max<size_t>(1, raw / BandBytes);
	n = std::min<size_t>(n, static_cast<size_t>(std::max<int32_t>(1, std::min(most, MaxBands))));
	n = std::min<size_t>(n, static_cast<size_t>(h));
	return static_cast<int32_t>(n);
}

int32_t CeKeptPictures::bands(int64_t frame)
{
	settle();
	auto it = m_byFrame.find(frame);
	return it == m_byFrame.end() ? 0 : static_cast<int32_t>(it->second.ends.size());
}

void CeKeptPictures::budget(uint64_t bytes)
{
	settle();
	m_budget = bytes;
	if (bytes == 0) clear();
	else evict();
}

/* What the helper has finished goes into the store. The helper never touches
 * the store itself: it leaves results in the outbox, and they are taken in
 * here, on the thread that owns everything else. */
void CeKeptPictures::takeIn()
{
	std::vector<Packed> done;
	{
		std::lock_guard<std::mutex> hold(m_outbox->lock);
		done.swap(m_outbox->done);
	}
	for (Packed &r : done)
	{
		m_packing.erase(r.frame);
		if (r.bytes.empty() || r.bytes.size() > m_budget) continue;
		drop(r.frame);
		Picture &p = m_byFrame[r.frame];
		p.w = r.w;
		p.h = r.h;
		p.rows = r.rows;
		m_bytes += r.bytes.size();
		p.packed = std::move(r.bytes);
		p.ends = std::move(r.ends);
		touch(r.frame, p);
	}
	if (!done.empty()) evict();
}

void CeKeptPictures::settle()
{
	if (!m_packing.empty())
	{
		m_waits++;
		m_helper.drain();
	}
	takeIn();
}

void CeKeptPictures::clear()
{
	settle();
	m_byFrame.clear();
	m_byUse.clear();
	m_bytes = 0;
	m_helper.drain(); /* the helper stopped: its rooms are this thread's to free */
	m_packer->release();
	m_unpacker.release();
	m_pool->stop();   /* switched off, no worker waits for bands that will not come */
	std::lock_guard<std::mutex> hold(m_outbox->lock);
	m_outbox->spare.clear();
}

CeKeptPictures::Packer::~Packer()
{
	release();
}

void CeKeptPictures::Packer::release()
{
	for (void *&s : streams)
	{
		if (s != nullptr && z != nullptr) z->freeCStream(s);
		s = nullptr;
	}
	for (std::vector<uint8_t> &room : rooms) room = std::vector<uint8_t>();
}

size_t CeKeptPictures::Packer::pack(size_t i, size_t slot, const void *src, size_t n, bool grow)
{
	std::vector<uint8_t> &room = rooms[i];
	void *&stream = streams[slot];
	const size_t bound = z->compressBound(n);
	if (room.size() < bound && grow)
	{
		room = std::vector<uint8_t>(); /* not copied into the larger one */
		room.resize(bound);
		made++;
	}
	if (z->createCStream != nullptr && stream == nullptr) stream = z->createCStream();
	if (stream != nullptr && z->isError(z->initCStream(stream, 1)) == 0)
	{
		/* all of it at once into room enough: zstd packs it in one pass, as
		 * ZSTD_compress does, with the context it had */
		chimera::ZstdApi::Buffer in{ src, n, 0 };
		chimera::ZstdApi::OutBuffer out{ room.data(), room.size(), 0 };
		const size_t left = z->compressStream2(stream, &out, &in, 2 /* ZSTD_e_end */);
		return z->isError(left) == 0 && left == 0 ? out.pos : 0;
	}
	const size_t packed = z->compress(room.data(), room.size(), src, n, 1);
	return z->isError(packed) == 0 ? packed : 0;
}

void CeKeptPictures::touch(int64_t frame, Picture &p)
{
	if (p.used != 0) m_byUse.erase(p.used);
	p.used = ++m_clock;
	m_byUse[p.used] = frame;
}

void CeKeptPictures::drop(int64_t frame)
{
	if (m_packing.count(frame) != 0) settle();
	auto it = m_byFrame.find(frame);
	if (it == m_byFrame.end()) return;
	m_bytes -= it->second.packed.size();
	m_byUse.erase(it->second.used);
	m_byFrame.erase(it);
}

void CeKeptPictures::dropAfter(int64_t frame)
{
	/* A picture still being packed is waited for only when it is one of those
	 * to forget. Recording calls this on every frame, and the picture in hand
	 * then is the previous frame's - kept, not forgotten - so waiting for it
	 * put the packing in line with the core: about 17 ms a frame at 1080p. */
	bool forgetting = false;
	for (const int64_t f : m_packing) forgetting = forgetting || f > frame;
	if (forgetting) settle();
	else takeIn();
	while (!m_byFrame.empty() && m_byFrame.rbegin()->first > frame) drop(m_byFrame.rbegin()->first);
}

void CeKeptPictures::evict()
{
	while (m_bytes > m_budget && !m_byUse.empty()) drop(m_byUse.begin()->second);
}

bool CeKeptPictures::keep(int64_t frame, const uint32_t *bgra, int32_t w, int32_t h)
{
	if (m_budget == 0 || bgra == nullptr || w <= 0 || h <= 0) return false;
	const size_t raw = static_cast<size_t>(w) * static_cast<size_t>(h) * sizeof(uint32_t);
	if (raw > MaxRawBytes) return false;
	const char *why = nullptr;
	const chimera::ZstdApi *z = chimera::zstdApi(&why);
	if (z == nullptr) return false;
	takeIn();
	/* the helper is behind: this frame's picture is not worth making it later */
	if (m_helper.pending() >= 3) return false;
	if (m_packing.count(frame) != 0) settle(); /* the same frame twice in a row: in order */

	/* copied into a block the helper is done with, when there is one */
	std::shared_ptr<Outbox> outbox = m_outbox;
	const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
	std::vector<uint32_t> block;
	{
		std::lock_guard<std::mutex> hold(outbox->lock);
		if (!outbox->spare.empty())
		{
			block = std::move(outbox->spare.back());
			outbox->spare.pop_back();
		}
	}
	if (block.capacity() < pixels) m_blocksMade++;
	block.assign(bgra, bgra + pixels);
	auto copy = std::make_shared<std::vector<uint32_t>>(std::move(block));
	m_packing.insert(frame);
	std::shared_ptr<Packer> packer = m_packer;
	std::shared_ptr<chimera::BandPool> pool = m_pool;
	/* whole rows a band; with rows rounded up, the last band may have fewer
	 * and there may be fewer bands than asked (9 rows in 8 is 5 bands of 2) */
	const int32_t asked = bandsFor(w, h, m_mostBands);
	const int32_t rows = (h + asked - 1) / asked;
	const size_t n = static_cast<size_t>((h + rows - 1) / rows);
	m_helper.post([z, copy, outbox, packer, pool, frame, w, h, rows, n]() {
		Packed r;
		r.frame = frame;
		r.w = w;
		r.h = h;
		r.rows = rows;
		packer->z = z;
		/* each band into its own room, on the helper and on workers at once */
		const size_t row = static_cast<size_t>(w) * sizeof(uint32_t);
		size_t sizes[MaxBands] = {};
		pool->run(n, packingHelpers(n), [&](size_t i, size_t slot) {
			const size_t first = i * static_cast<size_t>(rows);
			const size_t count = std::min(static_cast<size_t>(rows), static_cast<size_t>(h) - first);
			try
			{
				sizes[i] = packer->pack(i, slot, reinterpret_cast<const uint8_t *>(copy->data()) + first * row, count * row);
			}
			catch (const std::bad_alloc &)
			{
				sizes[i] = 0;
			}
		});
		/* a band that could not be packed (no room, or zstd said no): the
		 * frame is reported with no picture, as a picture that would not
		 * compress is, so nothing waits for it */
		bool whole = true;
		size_t total = 0;
		for (size_t i = 0; i < n; i++)
		{
			whole = whole && sizes[i] != 0;
			total += sizes[i];
		}
		try
		{
			if (whole && total <= UINT32_MAX)
			{
				r.bytes.resize(total);
				r.ends.resize(n);
				size_t at = 0;
				for (size_t i = 0; i < n; i++)
				{
					std::memcpy(r.bytes.data() + at, packer->rooms[i].data(), sizes[i]);
					at += sizes[i];
					r.ends[i] = static_cast<uint32_t>(at);
				}
				/* packed to almost nothing: again, whole, in the room band 0
				 * has (larger than this will take); the bands stay when it
				 * does not fit */
				if (n > 1 && total < n * WholeBytes)
				{
					const size_t one = packer->pack(0, 0, copy->data(), static_cast<size_t>(w) * static_cast<size_t>(h) * sizeof(uint32_t), false);
					if (one != 0)
					{
						r.bytes.assign(packer->rooms[0].begin(), packer->rooms[0].begin() + static_cast<std::ptrdiff_t>(one));
						r.ends.assign(1, static_cast<uint32_t>(one));
						r.rows = h;
					}
				}
			}
		}
		catch (const std::bad_alloc &)
		{
			r.bytes = std::vector<uint8_t>();
			r.ends = std::vector<uint32_t>();
		}
		std::lock_guard<std::mutex> hold(outbox->lock);
		outbox->done.push_back(std::move(r));
		if (outbox->spare.size() < SpareBlocks) outbox->spare.push_back(std::move(*copy));
	});
	return true;
}

bool CeKeptPictures::show(int64_t frame, uint32_t *out, size_t capacity, int32_t *w, int32_t *h)
{
	/* a frame whose picture is still being packed is waited for; any other is not */
	if (m_packing.count(frame) != 0) settle();
	else takeIn();
	auto it = m_byFrame.find(frame);
	if (it == m_byFrame.end() || out == nullptr) return false;
	Picture &p = it->second;
	const size_t pixels = static_cast<size_t>(p.w) * static_cast<size_t>(p.h);
	if (pixels > capacity) return false;
	const char *why = nullptr;
	const chimera::ZstdApi *z = chimera::zstdApi(&why);
	if (z == nullptr) return false;
	/* one band here, the others on workers at once; the machine's thread is
	 * waiting for them, so they go ahead of any band being packed */
	const size_t n = p.ends.size(), rows = static_cast<size_t>(p.rows), height = static_cast<size_t>(p.h);
	const size_t row = static_cast<size_t>(p.w) * sizeof(uint32_t);
	/* every row in exactly one band, as keep() cut them */
	std::atomic<bool> ok{ n != 0 && rows != 0 && (n - 1) * rows < height && n * rows >= height };
	m_unpacker.z = z;
	if (ok.load())
	{
		m_pool->run(n, n - 1, [&](size_t i, size_t slot) {
			const size_t from = i == 0 ? 0 : p.ends[i - 1];
			const size_t first = i * rows, count = std::min(rows, height - first);
			if (!m_unpacker.unpack(slot, p.packed.data() + from, p.ends[i] - from, reinterpret_cast<uint8_t *>(out) + first * row, count * row)) ok = false;
		}, true);
	}
	if (!ok.load())
	{
		drop(frame); /* a picture that does not come back is not one to offer again */
		return false;
	}
	if (w != nullptr) *w = p.w;
	if (h != nullptr) *h = p.h;
	touch(frame, p);
	return true;
}
