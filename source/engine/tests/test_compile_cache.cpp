/* test_compile_cache.cpp - how the compile cache keeps an object and checks
 * it before a core runs it (docs/compile-cache.md).
 *
 * Each object is kept under the name the core gave with ".chimera" after it,
 * followed by a trailer: its length, its CRC-32C and "CEc1". Pinned here:
 * - the bytes on the disk, so the same file is read the same everywhere;
 * - a damaged file of that kind is a miss at the size question already, for
 *   a file cut short, an end that reads back as zeros, a changed byte in
 *   each field of the trailer and in the object, and when the file is
 *   damaged between the size question and the fetch (a core asks the size,
 *   then fetches);
 * - the damage is said once on standard error, and the next store replaces
 *   the file;
 * - a file under the core's own name, kept before the trailer was added, is
 *   taken whole and unchecked, and a store under its name replaces it;
 * - the "[cache] fetched" line's SHA1 is of the object alone;
 * - an object of more than 3 MiB, across the megabyte pieces it is read in;
 * - a buffer too small is told the size and left alone;
 * - a module's SHA1 is remembered, and a damaged one never is;
 * - a core may not name an object ".chimera" or "....chimera.part....", and
 *   a refused name is said once on standard error.
 *
 * A check that fails is printed and counted, not asserted, so one that fails
 * while standard error is captured still leaves its line in the log: it is
 * printed once the stream is back.
 */

#include "chimera/engine.h"
#include "cache-bridge.h"
#include "../source/sha1.hpp"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#ifndef _WIN32
#include <unistd.h>
#else
#include <io.h>
#endif

#if defined(_WIN32) && defined(__GNUC__)
#define CE_BRIDGE_ABI __attribute__((sysv_abi))
#else
#define CE_BRIDGE_ABI
#endif
extern "C" uintptr_t CE_BRIDGE_ABI ce_cache_dispatch(uintptr_t op, uintptr_t a, uintptr_t b, uintptr_t, uintptr_t, uintptr_t);
extern "C" void ce_cache_announce(int32_t precompile);

namespace fs = std::filesystem;

static std::string g_cache;

/* failures: printed at once, or, while a stream is captured, kept until it
 * is put back */
static int g_failures = 0;
static bool g_capturing = false;
static std::string g_held;
static void failed(const char *what, int line)
{
	char text[512];
	std::snprintf(text, sizeof text, "FAIL test_compile_cache.cpp:%d: %s\n", line, what);
	g_failures++;
	if (g_capturing)
		g_held += text;
	else
	{
		std::fputs(text, stdout);
		std::fflush(stdout);
	}
}
#define CHECK(c) \
	do \
	{ \
		if (!(c)) failed(#c, __LINE__); \
	} while (0)

static uintptr_t store(const std::string &name, const std::string &bytes)
{
	CacheStoreArgs a{ (uint64_t)(uintptr_t)name.data(), name.size(), (uint64_t)(uintptr_t)bytes.data(), bytes.size() };
	return ce_cache_dispatch(CACHE_OP_STORE, (uintptr_t)&a, 0, 0, 0, 0);
}

/* the size question alone */
static uintptr_t sizeOf(const std::string &name)
{
	CacheFetchArgs a{ (uint64_t)(uintptr_t)name.data(), name.size(), 0, 0 };
	return ce_cache_dispatch(CACHE_OP_FETCH, (uintptr_t)&a, 0, 0, 0, 0);
}

/* the fetch alone, into a buffer of `cap` bytes that starts as '#' */
static uintptr_t fetchInto(const std::string &name, std::string &buffer, size_t cap)
{
	buffer.assign(cap, '#');
	CacheFetchArgs a{ (uint64_t)(uintptr_t)name.data(), name.size(), (uint64_t)(uintptr_t)&buffer[0], cap };
	return ce_cache_dispatch(CACHE_OP_FETCH, (uintptr_t)&a, 0, 0, 0, 0);
}

/* as a core does it: the size, then the fetch; empty for a miss */
static std::string fetch(const std::string &name)
{
	const uintptr_t size = sizeOf(name);
	if (size == 0) return {};
	std::string out;
	return fetchInto(name, out, size) == size ? out : std::string();
}

static std::string onDisk(const std::string &path)
{
	std::ifstream in(fs::u8path(path), std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static void rewrite(const std::string &path, const std::string &bytes)
{
	std::ofstream out(fs::u8path(path), std::ios::binary | std::ios::trunc);
	out << bytes;
	assert(out.good());
}

static std::string sha1Of(const std::string &name)
{
	char hex[41];
	return ce_cache_object_sha1((g_cache + "/" + name).c_str(), hex) == 1 ? std::string(hex) : std::string();
}

/* What a stream (1 standard output, 2 standard error) says while `what` runs */
template <typename F> static std::string said(int stream, const std::string &into, F what)
{
	std::fflush(stdout);
	std::fflush(stderr);
#ifdef _WIN32
	const int was = _dup(stream);
	FILE *f = std::fopen(into.c_str(), "wb");
	_dup2(_fileno(f), stream);
#else
	const int was = dup(stream);
	FILE *f = std::fopen(into.c_str(), "wb");
	dup2(fileno(f), stream);
#endif
	g_capturing = true;
	what();
	g_capturing = false;
	std::fflush(stdout);
	std::fflush(stderr);
#ifdef _WIN32
	_dup2(was, stream);
	_close(was);
#else
	dup2(was, stream);
	close(was);
#endif
	std::fclose(f);
	if (!g_held.empty())
	{
		std::fputs(g_held.c_str(), stdout);
		std::fflush(stdout);
		g_held.clear();
	}
	return onDisk(into);
}

int main()
{
	const fs::path dir = fs::temp_directory_path() / ("chimera-compile-cache-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::remove_all(dir);
	fs::create_directories(dir);
	g_cache = (dir / "PrecompiledCode" / "0123").string();
	ce_cache_dir(g_cache.c_str());
	ce_cache_announce(0);

	// ---- the bytes kept: the object, then its length, its CRC-32C and
	// "CEc1", little-endian, under the name with ".chimera" after it. The
	// CRC-32C of "123456789" is E3069283, its SHA1 F7C3BC1D... ----
	const std::string name = "ppu/check.obj";
	const std::string kept = g_cache + "/" + name + ".chimera", before = g_cache + "/" + name;
	CHECK(store(name, "123456789") == 1);
	const std::string good = onDisk(kept);
	CHECK(good == std::string("123456789" "\x09\0\0\0\0\0\0\0" "\x83\x92\x06\xe3" "CEc1", 25));
	CHECK(!fs::exists(fs::u8path(before)));
	CHECK(sizeOf(name) == 9);
	CHECK(fetch(name) == "123456789");
	CHECK(sha1Of(name) == "F7C3BC1D808E04732ADF679965CCC34CA7AE3441");

	// ---- a buffer too small: told the size, and nothing written in it ----
	{
		std::string buffer;
		CHECK(fetchInto(name, buffer, 4) == 9 && buffer == "####");
	}

	// ---- the "[cache] fetched" line names the object's SHA1, not the file's ----
	{
		ce_cache_announce(1);
		const std::string out = said(1, (dir / "stdout.txt").string(), [&] { CHECK(fetch(name) == "123456789"); });
		ce_cache_announce(0);
		CHECK(out == "[cache] fetched ppu/check.obj F7C3BC1D808E04732ADF679965CCC34CA7AE3441\n");
	}

	// ---- every way the file can be damaged is a miss, at the size question
	// already; the buffer of a fetch is never handed over; the SHA1 is not
	// given; and it is said once, on standard error ----
	struct Damage
	{
		const char *what;
		std::string bytes;
	};
	auto changed = [&good](size_t at) {
		std::string b = good;
		b[at] = static_cast<char>(b[at] ^ 0x20);
		return b;
	};
	std::string zeroed = good;
	std::memset(&zeroed[zeroed.size() - 8], 0, 8);
	const Damage damages[] = {
		{ "a byte of the object", changed(4) },
		{ "a byte of the length", changed(9 + 1) },
		{ "a byte of the CRC-32C", changed(9 + 8 + 2) },
		{ "a byte of the mark", changed(9 + 12 + 1) },
		{ "cut short by a byte", good.substr(0, good.size() - 1) },
		{ "cut to its first half", good.substr(0, 12) },
		{ "its last bytes zeros", zeroed },
		{ "nothing left", std::string() },
	};
	const std::string err = said(2, (dir / "stderr.txt").string(), [&] {
		for (const Damage &d : damages)
		{
			rewrite(kept, d.bytes);
			std::string buffer;
			const bool miss = sizeOf(name) == 0 && fetchInto(name, buffer, 9) == 0 && fetch(name).empty() && sha1Of(name).empty();
			if (!miss) failed((std::string("a file with ") + d.what + " is a miss").c_str(), __LINE__);
		}
		// damaged between the size question and the fetch: the fetch says 0,
		// which the core takes for a miss
		rewrite(kept, good);
		CHECK(sizeOf(name) == 9);
		rewrite(kept, changed(2));
		std::string buffer;
		CHECK(fetchInto(name, buffer, 9) == 0);
	});
	CHECK(err == "compiled code cache: ppu/check.obj is damaged (it does not match its checksum), so it is compiled again\n");

	// ---- the core compiles the object again and stores it: the damaged
	// file is replaced ----
	CHECK(store(name, "123456789") == 1);
	CHECK(onDisk(kept) == good && fetch(name) == "123456789");

	// ---- an object of 3 MiB and a few bytes, read in pieces of a megabyte:
	// kept, its size told, fetched whole, its SHA1 the same bytes' SHA1 taken
	// another way; one byte changed in its second megabyte is a miss ----
	{
		const std::string big = "ppu/big.obj", bigKept = g_cache + "/" + big + ".chimera";
		std::string bytes(3 * 1024 * 1024 + 5, '\0');
		for (size_t i = 0; i < bytes.size(); i++) bytes[i] = static_cast<char>((i * 2654435761u) >> 11);
		CHECK(store(big, bytes) == 1);
		CHECK(sizeOf(big) == bytes.size());
		CHECK(fetch(big) == bytes);
		rewrite((dir / "big.bin").string(), bytes);
		char other[41];
		CHECK(ce_sha1_file((dir / "big.bin").string().c_str(), other, nullptr) == 1 && sha1Of(big) == other);
		std::string damaged = onDisk(bigKept);
		damaged[1024 * 1024 + 7] = static_cast<char>(damaged[1024 * 1024 + 7] ^ 0x01);
		rewrite(bigKept, damaged);
		std::string buffer;
		CHECK(sizeOf(big) == 0 && fetchInto(big, buffer, bytes.size()) == 0 && sha1Of(big).empty());
	}

	// ---- a module's SHA1 is remembered by the file's identity: a second
	// look reads nothing of the object; a damaged module is never
	// remembered (the clock moved on, so the files count as old enough) ----
	{
		chimera::sha1ClockAheadForTests(10);
		int pieces = 0;
		uint32_t seen = 0;
		auto count = [&pieces, &seen](const uint8_t *piece, uint64_t size) {
			if (piece != nullptr) pieces++, seen += static_cast<uint32_t>(size);
			return true;
		};
		std::string hex;
		CHECK(chimera::sha1HexOfFileHead(kept.c_str(), 9, hex, count) == chimera::Sha1FileResult::Done && pieces == 1 && seen == 9);
		CHECK(chimera::sha1HexOfFileHead(kept.c_str(), 9, hex, count) == chimera::Sha1FileResult::Done && pieces == 1 &&
			hex == "F7C3BC1D808E04732ADF679965CCC34CA7AE3441");
		rewrite(kept, changed(4));
		CHECK(sha1Of(name).empty());
		pieces = 0;
		auto refuse = [&pieces](const uint8_t *piece, uint64_t) {
			if (piece != nullptr) pieces++;
			return piece != nullptr;
		};
		CHECK(chimera::sha1HexOfFileHead(kept.c_str(), 9, hex, refuse) == chimera::Sha1FileResult::Unreadable && pieces == 1);
		CHECK(chimera::sha1HexOfFileHead(kept.c_str(), 9, hex, refuse) == chimera::Sha1FileResult::Unreadable && pieces == 2);
		chimera::sha1ClockAheadForTests(0);
		CHECK(store(name, "123456789") == 1);
	}

	// ---- a file kept before the trailer was added, under the core's own
	// name: taken whole and unchecked, as before, whatever its end looks
	// like; the next store of its name replaces it ----
	{
		const std::string old = "ppu/older.obj", oldFile = g_cache + "/" + old;
		rewrite(oldFile, "compiled before");
		CHECK(sizeOf(old) == 15 && fetch(old) == "compiled before");
		CHECK(sha1Of(old) == "3827E88AA397C5C25D2FDDEE79DBEA3A53267BF9");
		const std::string lookalike = std::string("abc") + std::string("\x03\0\0\0\0\0\0\0" "\0\0\0\0" "CEc1", 16);
		rewrite(oldFile, lookalike);
		CHECK(fetch(old) == lookalike);
		CHECK(store(old, "compiled now") == 1);
		CHECK(!fs::exists(fs::u8path(oldFile)) && fs::exists(fs::u8path(oldFile + ".chimera")));
		CHECK(fetch(old) == "compiled now");
		// where both are there (a store that could not remove the old one),
		// the checked one decides, damaged or not
		rewrite(oldFile, "compiled before");
		CHECK(fetch(old) == "compiled now");
		rewrite(oldFile + ".chimera", "compiled now, cut");
		CHECK(fetch(old).empty());
	}

	// ---- the cache's own names are not a core's: one that ends with
	// ".chimera", or holds ".chimera.part." (a file half written), so a
	// core can never read one; the first refused name is said once ----
	{
		rewrite(kept + ".part.1.2", "half written");
		const std::string refusedErr = said(2, (dir / "refused.txt").string(), [&] {
			for (const char *bad : { "x.chimera", "ppu/check.obj.chimera", "a/B.CHIMERA", "ppu/check.obj.chimera.part.1.2" })
				CHECK(store(bad, "x") == 0 && sizeOf(bad) == 0);
		});
		CHECK(refusedErr == "compiled code cache: the core named an object \"x.chimera\", a name the cache refuses, so that object is never kept\n");
	}

	ce_cache_dir(nullptr);
	std::error_code ec;
	fs::remove_all(dir, ec);
	if (g_failures != 0)
	{
		std::printf("compile cache: %d checks failed\n", g_failures);
		std::fflush(stdout);
		return 1;
	}
	std::printf("compile cache: all checks passed\n");
	return 0;
}
