// The host's side of the compile-cache bridge (miniBox source/cache/
// cache-bridge.h): a directory of files a core names, kept between sessions.
// The core promises the bytes are a pure function of its inputs; this keeps
// them. Names are relative paths with '/' between folders; an absolute
// prefix, a '..' segment, a backslash or a name Windows gives a meaning is
// refused. A store writes beside and renames, so a reader never sees half.
#include "chimera/engine.h"
#include "language.hpp"
#include "cache-bridge.h"
#include "file_io.hpp"
#include "progress.hpp"
#include "sha1.hpp"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <climits>
#include <filesystem>
#include <string>
#include <system_error>
#include <algorithm>
#include <atomic>
#include <memory>
#include <new>
#include <vector>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace
{
std::string s_dir;
uint64_t s_fetched, s_stored;

/* whether each object is announced on stdout with its hash: only a precompile
 * session has anyone reading (the wizard, collecting a game's manifest), and
 * hashing everything a core boots from costs seconds on a CPU without the SHA
 * instructions. CHIMERA_CACHE_ANNOUNCE=1 asks for it in any session. */
bool s_announce;

/* the relative name the caller gave, once it has been found acceptable */
std::string s_rel;

/* One folder or file name of a cache name. The core makes the name, perhaps
 * from what a game image says, so every way a name could reach something other
 * than a file in the cache is refused: a segment of dots (".." climbs out), a
 * trailing dot or space (Windows drops them, so two names could reach one
 * file), control characters, and the Windows device names (CON, NUL, COM1,
 * ...), which open a device whatever extension follows them. */
bool segment_ok(const std::string &seg)
{
	if (seg.empty() || seg.back() == '.' || seg.back() == ' ') return false;
	for (char c : seg)
	{
		if (static_cast<unsigned char>(c) < 0x20) return false;
	}
	std::string stem = seg.substr(0, seg.find('.'));
	while (!stem.empty() && stem.back() == ' ') stem.pop_back();
	for (char &c : stem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	static const char *const devices[] = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
	for (const char *d : devices)
	{
		if (stem == d) return false;
	}
	if (stem.size() == 4 && (stem.compare(0, 3, "COM") == 0 || stem.compare(0, 3, "LPT") == 0)
		&& std::isdigit(static_cast<unsigned char>(stem[3])))
	{
		return false;
	}
	return true;
}

std::string refused_or_path(const char *name, uint64_t len);

/* a name refused is said once a process on standard error, so a core's
 * author learns why the cache never keeps that object */
std::atomic<bool> s_saidRefused{ false };

std::string safe_path(const char *name, uint64_t len)
{
	std::string full = refused_or_path(name, len);
	if (full.empty() && name != nullptr && len != 0 && !s_saidRefused.exchange(true))
	{
		std::string shown(name, static_cast<size_t>(std::min<uint64_t>(len, 200)));
		for (char &c : shown)
			if (static_cast<unsigned char>(c) < 0x20) c = '?';
		std::fprintf(stderr, "compiled code cache: the core named an object \"%s\", a name the cache refuses, so that object is never kept\n", shown.c_str());
	}
	return full;
}

std::string refused_or_path(const char *name, uint64_t len)
{
	if (!name || !len || len > 1024) return {};
	std::string rel(name, static_cast<size_t>(len));
	/* a backslash is a folder separator on Windows, so ..\x would climb out */
	if (rel.find_first_of(":\\") != std::string::npos || rel.find('\0') != std::string::npos) return {};
	size_t start = 0;
	while (start <= rel.size())
	{
		size_t end = rel.find('/', start);
		if (end == std::string::npos) end = rel.size();
		if (!segment_ok(rel.substr(start, end - start))) return {};
		start = end + 1;
	}
	/* the names a checked copy is kept and written under are the cache's own
	 * (see kChecked): a core's name may not end with ".chimera" or hold
	 * ".chimera.part.", so it can never reach another process's file half
	 * written */
	{
		std::string lower = rel;
		for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		const std::string mark = ".chimera";
		if (lower.size() >= mark.size() && lower.compare(lower.size() - mark.size(), mark.size(), mark) == 0) return {};
		if (lower.find(mark + ".part.") != std::string::npos) return {};
	}
	s_rel = rel;
	return s_dir + "/" + rel;
}

/* A stored object is kept under the name the core gave with ".chimera"
 * after it, and ends with a trailer of 16 bytes, so that a damaged file is
 * compiled again rather than run as code (user-decided, 2026-12-15):
 *   the object's length in bytes, 8 bytes, little-endian
 *   the object's CRC-32C, 4 bytes, little-endian
 *   the four letters "CEc1"
 * Every file under that name was stored with its trailer, so one whose
 * trailer is gone or wrong (a file cut short, an end that reads back as
 * zeros, a changed byte anywhere) is damaged, like one whose bytes do not
 * match the checksum. A file under the core's own name was stored before the
 * trailer was added, and is taken whole and unchecked, as it was then: the
 * owner chose to keep such caches working, an exception to having no code
 * for old formats. An older Chimera never looks for the new name, so it
 * never hands a core a trailer as code; it compiles the object again. */
constexpr int64_t kTrailer = 16;
constexpr char kTrailerMagic[4] = {'C', 'E', 'c', '1'};
/* (the window's Pre-Compiled Modules looks for a module by the same rule:
 * compiled::moduleThere, compiled_code.cpp; a change here is one there) */
constexpr char kChecked[] = ".chimera";
constexpr int64_t kPiece = 1 << 20;

/* CRC-32C (the Castagnoli polynomial, reflected 0x82F63B78), eight bytes a
 * step. It is defined bit by bit, so it gives the same answer on every
 * computer, and a cache folder may be copied between them. */
struct Crc32cTables
{
	uint32_t t[8][256];
	Crc32cTables()
	{
		for (uint32_t i = 0; i < 256; i++)
		{
			uint32_t c = i;
			for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0x82F63B78u & (0u - (c & 1u)));
			t[0][i] = c;
		}
		for (uint32_t i = 0; i < 256; i++)
			for (int s = 1; s < 8; s++) t[s][i] = (t[s - 1][i] >> 8) ^ t[0][t[s - 1][i] & 0xFF];
	}
};

/* the running state: start at 0xFFFFFFFF, end by flipping every bit */
uint32_t crc32c_more(uint32_t c, const uint8_t *p, uint64_t n)
{
	static const Crc32cTables tables;
	const auto &t = tables.t;
	while (n >= 8)
	{
		const uint32_t lo = c ^ (uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24);
		c = t[7][lo & 0xFF] ^ t[6][(lo >> 8) & 0xFF] ^ t[5][(lo >> 16) & 0xFF] ^ t[4][lo >> 24] ^ t[3][p[4]] ^ t[2][p[5]] ^ t[1][p[6]] ^
			t[0][p[7]];
		p += 8;
		n -= 8;
	}
	while (n-- > 0) c = (c >> 8) ^ t[0][(c ^ *p++) & 0xFF];
	return c;
}

uint32_t crc32c(const uint8_t *p, uint64_t n) { return crc32c_more(0xFFFFFFFFu, p, n) ^ 0xFFFFFFFFu; }

void trailer_of(const uint8_t *data, uint64_t size, uint8_t out[kTrailer])
{
	const uint32_t crc = crc32c(data, size);
	for (int i = 0; i < 8; i++) out[i] = static_cast<uint8_t>(size >> (8 * i));
	for (int i = 0; i < 4; i++) out[8 + i] = static_cast<uint8_t>(crc >> (8 * i));
	std::memcpy(out + 12, kTrailerMagic, 4);
}

int64_t size_of(FILE *f)
{
	if (!chimera::seekFile(f, 0, SEEK_END)) return -1;
#ifdef _WIN32
	return _ftelli64(f);
#else
	return ftello(f);
#endif
}

/* The trailer of a file stored with one, `size` bytes long: false when it is
 * not a whole, well-formed trailer naming the file's own length */
bool trailer_in(FILE *f, int64_t size, int64_t &payload, uint32_t &crc)
{
	uint8_t t[kTrailer];
	if (size < kTrailer || !chimera::seekFile(f, size - kTrailer, SEEK_SET) || fread(t, 1, kTrailer, f) != static_cast<size_t>(kTrailer))
		return false;
	if (std::memcmp(t + 12, kTrailerMagic, 4) != 0) return false;
	uint64_t length = 0;
	for (int i = 7; i >= 0; i--) length = length << 8 | t[i];
	if (length != static_cast<uint64_t>(size - kTrailer)) return false;
	payload = static_cast<int64_t>(length);
	crc = uint32_t(t[8]) | uint32_t(t[9]) << 8 | uint32_t(t[10]) << 16 | uint32_t(t[11]) << 24;
	return true;
}

/* What reading a kept object through found */
enum class Read { Good, Mismatch, Unreadable };

/* The payload of the file open in f read from its start a piece at a time,
 * into dst when one is given, and its CRC-32C compared with crc. Without dst
 * the bytes go through a piece of a megabyte made for this call, without
 * throwing (the core entered this callback, and an exception here would end
 * its session; and nothing with a destructor may be thread_local in the
 * engine, thread_string.hpp): never a buffer the size of an object. */
Read read_checked(FILE *f, int64_t payload, uint32_t crc, uint8_t *dst)
{
	std::unique_ptr<uint8_t[]> piece;
	if (dst == nullptr)
	{
		piece.reset(new (std::nothrow) uint8_t[kPiece]);
		if (!piece) return Read::Unreadable;
	}
	rewind(f);
	uint32_t c = 0xFFFFFFFFu;
	for (int64_t done = 0; done < payload;)
	{
		const size_t want = static_cast<size_t>(std::min<int64_t>(payload - done, kPiece));
		uint8_t *to = dst != nullptr ? dst + done : piece.get();
		if (fread(to, 1, want, f) != want) return Read::Unreadable;
		c = crc32c_more(c, to, want);
		done += static_cast<int64_t>(want);
	}
	return (c ^ 0xFFFFFFFFu) == crc ? Read::Good : Read::Mismatch;
}

/* a damaged object is said once a process: the core compiles it again */
std::atomic<bool> s_saidDamaged{ false };

void make_dirs(const std::string &full)
{
	std::error_code ec;
	std::filesystem::create_directories(std::filesystem::u8path(full).parent_path(), ec);
}
}  // namespace

extern "C" void ce_cache_dir(const char *dir)
{
	s_dir = dir ? dir : "";
	while (!s_dir.empty() && (s_dir.back() == '/' || s_dir.back() == '\\')) s_dir.pop_back();
	// the whole chain: the caller names a directory by core and package
	std::error_code ec;
	if (!s_dir.empty()) std::filesystem::create_directories(std::filesystem::u8path(s_dir), ec);
}

extern "C" const char *ce_cache_dir_get(void)
{
	return s_dir.c_str();
}

/* said by the session as it opens (session.cpp) */
extern "C" void ce_cache_announce(int32_t precompile)
{
	const char *env = getenv("CHIMERA_CACHE_ANNOUNCE");
	s_announce = precompile != 0 || (env != nullptr && env[0] == '1');
}

#if defined(_WIN32) && defined(__GNUC__)
#define CE_BRIDGE_ABI __attribute__((sysv_abi))
#else
#define CE_BRIDGE_ABI
#endif

// The work, in the host's own ABI: a sysv-ABI function may carry no C++
// unwind data under mingw (".seh_handlerdata used outside of .seh_proc"),
// and std::string has destructors.
static __attribute__((noinline)) uintptr_t dispatch_impl(uintptr_t op, uintptr_t a, uintptr_t b)
{
	if (s_dir.empty()) return 0;
	switch (op)
	{
	case CACHE_OP_FETCH:
	{
		auto *args = reinterpret_cast<CacheFetchArgs *>(a);
		const std::string full = safe_path(reinterpret_cast<const char *>(static_cast<uintptr_t>(args->name)), args->name_len);
		if (full.empty()) return 0;
		const std::string rel = s_rel;
		uint8_t *dst = reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(args->dst));
		int64_t payload = 0;
		bool filled = false;
		if (FILE *f = chimera::openFile((full + kChecked).c_str(), "rb"))
		{
			/* kept with a trailer: the size is said, and the bytes given, only
			 * for an object whose every byte matches it. The size question
			 * reads the whole object through to check it, so a core that takes
			 * the size and does not look at what the fetch after it answers
			 * still never runs a buffer nobody filled; the second read comes
			 * from the system's page cache. A damaged object is a miss: the
			 * core compiles it again, and its store replaces the file. */
			uint32_t crc = 0;
			const int64_t size = size_of(f);
			const bool whole = trailer_in(f, size, payload, crc) && payload > 0;
			const bool fill = whole && dst != nullptr && args->cap >= static_cast<uint64_t>(payload);
			const Read read = whole ? read_checked(f, payload, crc, fill ? dst : nullptr) : Read::Mismatch;
			fclose(f);
			if (read != Read::Good)
			{
				if (!s_saidDamaged.exchange(true))
					std::fprintf(stderr, "compiled code cache: %s %s, so it is compiled again\n", rel.c_str(),
						read == Read::Mismatch ? "is damaged (it does not match its checksum)" : "could not be read whole");
				return 0;
			}
			filled = fill;
		}
		else
		{
			/* kept before the trailer was added: taken whole, as then */
			f = chimera::openFile(full.c_str(), "rb");
			if (!f) return 0;
			payload = size_of(f);
			if (payload <= 0) { fclose(f); return 0; }
			if (dst != nullptr && args->cap >= static_cast<uint64_t>(payload))
			{
				rewind(f);
				if (fread(dst, 1, static_cast<size_t>(payload), f) != static_cast<size_t>(payload)) { fclose(f); return 0; }
				filled = true;
			}
			fclose(f);
		}
		if (filled)
		{
			s_fetched++;
			chimera::progress(chimera::lang::tr("cache.progress_loading").c_str(), s_fetched, 0);
			/* one line per object, for whoever is watching this process fill a
			 * cache (the wizard's precompile step reads exactly these): the
			 * SHA1 of the object, never of its trailer */
			if (s_announce)
			{
				printf("[cache] fetched %s %s\n", rel.c_str(), chimera::sha1Hex(dst, static_cast<uint64_t>(payload)).c_str());
				fflush(stdout);
			}
		}
		return static_cast<uintptr_t>(payload);
	}
	case CACHE_OP_PROGRESS:
	{
		/* said by the guest as it works, because it cannot be asked meanwhile */
		static uintptr_t lastDone = SIZE_MAX, lastTotal = SIZE_MAX;
		if (a != lastDone || b != lastTotal)
		{
			lastDone = a;
			lastTotal = b;
			printf("Precompiled %llu/%llu modules\n", (unsigned long long)a, (unsigned long long)b);
			fflush(stdout);
		}
		return 1;
	}
	case CACHE_OP_STORE:
	{
		auto *args = reinterpret_cast<CacheStoreArgs *>(a);
		const std::string full = safe_path(reinterpret_cast<const char *>(static_cast<uintptr_t>(args->name)), args->name_len);
		if (full.empty() || !args->size) return 0;
		const std::string rel = s_rel;
		make_dirs(full);
		/* A temporary name of this process's own, and the bytes on the disk
		 * before the name is taken: two processes storing one object (a second
		 * Chimera on the same game) opened one ".part" and one cut the other's
		 * short, and after a power cut a renamed object could hold zeros, which
		 * a fetch hands the core as code (engine analysis, 2026-10-18). */
		static std::atomic<uint64_t> made{ 0 };
#ifdef _WIN32
		const unsigned long pid = static_cast<unsigned long>(GetCurrentProcessId());
#else
		const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
		const std::string kept = full + kChecked;
		const std::string tmp = kept + ".part." + std::to_string(pid) + "." + std::to_string(made++);
		FILE *f = chimera::openFile(tmp.c_str(), "wb");
		if (!f) return 0;
		const uint8_t *data = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(args->data));
		uint8_t trailer[kTrailer];
		trailer_of(data, args->size, trailer);
		bool ok = fwrite(data, 1, static_cast<size_t>(args->size), f) == static_cast<size_t>(args->size) &&
			fwrite(trailer, 1, sizeof trailer, f) == sizeof trailer;
#ifdef _WIN32
		ok = ok && fflush(f) == 0 && _commit(_fileno(f)) == 0;
#else
		ok = ok && fflush(f) == 0 && fsync(fileno(f)) == 0;
#endif
		ok = fclose(f) == 0 && ok;
		if (!ok || !chimera::replaceFile(tmp.c_str(), kept.c_str())) { chimera::removeFile(tmp.c_str()); return 0; }
		/* the same object kept before the trailer was added, if any: no longer read */
		chimera::removeFile(full.c_str());
		s_stored++;
		chimera::progress(chimera::lang::tr("cache.progress_keeping").c_str(), s_stored, 0);
		if (s_announce)
		{
			printf("[cache] stored %s %s\n", rel.c_str(),
				chimera::sha1Hex(reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(args->data)), args->size).c_str());
			fflush(stdout);
		}
		return 1;
	}
	}
	return 0;
}

// entered from guest code: sysv on every host, the sandbox's callback shape
extern "C" uint64_t ce_guest_work;   /* session.cpp */

extern "C" uintptr_t CE_BRIDGE_ABI ce_cache_dispatch(uintptr_t op, uintptr_t a, uintptr_t b, uintptr_t, uintptr_t, uintptr_t)
{
	const uintptr_t r = dispatch_impl(op, a, b);
	/* a core using its compile cache is compiling, not stuck: its work, once
	 * answered (session.cpp, ce_guest_work) */
	__atomic_store_n(&ce_guest_work, __atomic_load_n(&ce_guest_work, __ATOMIC_RELAXED) + 1, __ATOMIC_RELAXED);
	return r;
}

extern "C" int32_t ce_cache_object_sha1(const char *path, char out_hex[41])
{
	if (out_hex != nullptr) out_hex[0] = '\0';
	if (path == nullptr || out_hex == nullptr) return 0;
	std::string hex;
	const std::string kept = std::string(path) + kChecked;
	if (FILE *f = chimera::openFile(kept.c_str(), "rb"))
	{
		int64_t payload = 0;
		uint32_t crc = 0;
		const bool whole = trailer_in(f, size_of(f), payload, crc) && payload > 0;
		fclose(f);
		if (!whole) return 0;
		/* hashed a megabyte at a time, checked on the way, and remembered by
		 * the file's identity, so a second look at a compiled game opens each
		 * module and reads only its last 16 bytes (sha1.hpp) */
		uint32_t c = 0xFFFFFFFFu;
		const auto each = [&c, crc](const uint8_t *piece, uint64_t size) {
			if (piece == nullptr) return (c ^ 0xFFFFFFFFu) == crc;
			c = crc32c_more(c, piece, size);
			return true;
		};
		if (chimera::sha1HexOfFileHead(kept.c_str(), static_cast<uint64_t>(payload), hex, each) != chimera::Sha1FileResult::Done) return 0;
	}
	else if (!chimera::sha1HexOfFile(path, nullptr, hex))
		return 0;
	std::memcpy(out_hex, hex.c_str(), 41);
	return 1;
}

extern "C" uint64_t ce_cache_host_stored(void) { return s_stored; }
extern "C" uint64_t ce_cache_host_fetched(void) { return s_fetched; }
