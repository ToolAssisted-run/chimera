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
#include <atomic>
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

std::string safe_path(const char *name, uint64_t len)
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
	s_rel = rel;
	return s_dir + "/" + rel;
}

/* A stored object ends with a trailer of 16 bytes, so that a damaged file
 * (a bad sector, a data folder copied in part) is compiled again rather than
 * run as code (user-decided, 2026-12-15):
 *   the object's length in bytes, 8 bytes, little-endian
 *   the object's CRC-32C, 4 bytes, little-endian
 *   the four letters "CEc1"
 * A file that does not end with a trailer naming its own length was stored
 * before the trailer was added, and is taken whole, as it was then. */
constexpr int64_t kTrailer = 16;
constexpr char kTrailerMagic[4] = {'C', 'E', 'c', '1'};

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

uint32_t crc32c(const uint8_t *p, uint64_t n)
{
	static const Crc32cTables tables;
	const auto &t = tables.t;
	uint32_t c = 0xFFFFFFFFu;
	while (n >= 8)
	{
		const uint32_t lo = c ^ (uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24);
		c = t[7][lo & 0xFF] ^ t[6][(lo >> 8) & 0xFF] ^ t[5][(lo >> 16) & 0xFF] ^ t[4][lo >> 24] ^ t[3][p[4]] ^ t[2][p[5]] ^ t[1][p[6]] ^
			t[0][p[7]];
		p += 8;
		n -= 8;
	}
	while (n-- > 0) c = (c >> 8) ^ t[0][(c ^ *p++) & 0xFF];
	return c ^ 0xFFFFFFFFu;
}

void trailer_of(const uint8_t *data, uint64_t size, uint8_t out[kTrailer])
{
	const uint32_t crc = crc32c(data, size);
	for (int i = 0; i < 8; i++) out[i] = static_cast<uint8_t>(size >> (8 * i));
	for (int i = 0; i < 4; i++) out[8 + i] = static_cast<uint8_t>(crc >> (8 * i));
	std::memcpy(out + 12, kTrailerMagic, 4);
}

/* What a stored file holds: how many bytes of it are the object, and, for a
 * file with a trailer, the checksum they must have */
struct Stored
{
	int64_t payload = 0;
	bool checked = false;
	uint32_t crc = 0;
};

/* the file open in f, `size` bytes long */
Stored stored_in(FILE *f, int64_t size)
{
	Stored s;
	s.payload = size;
	uint8_t t[kTrailer];
	if (size < kTrailer || !chimera::seekFile(f, size - kTrailer, SEEK_SET) || fread(t, 1, kTrailer, f) != static_cast<size_t>(kTrailer))
		return s;
	if (std::memcmp(t + 12, kTrailerMagic, 4) != 0) return s;
	uint64_t length = 0;
	for (int i = 7; i >= 0; i--) length = length << 8 | t[i];
	if (length != static_cast<uint64_t>(size - kTrailer)) return s;
	s.payload = static_cast<int64_t>(length);
	s.checked = true;
	s.crc = uint32_t(t[8]) | uint32_t(t[9]) << 8 | uint32_t(t[10]) << 16 | uint32_t(t[11]) << 24;
	return s;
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
		FILE *f = chimera::openFile(full.c_str(), "rb");
		if (!f) return 0;
		/* the 64-bit calls: Windows' long is 32 bits */
#ifdef _WIN32
		_fseeki64(f, 0, SEEK_END);
		const int64_t size = _ftelli64(f);
#else
		fseeko(f, 0, SEEK_END);
		const int64_t size = ftello(f);
#endif
		if (size <= 0) { fclose(f); return 0; }
		/* the object without its trailer: what the core asks the size of, and gets */
		const Stored st = stored_in(f, size);
		const int64_t payload = st.payload;
		if (payload <= 0) { fclose(f); return 0; }
		if (args->dst && args->cap >= static_cast<uint64_t>(payload))
		{
			uint8_t *dst = reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(args->dst));
			rewind(f);
			if (!st.checked)
			{
				if (fread(dst, 1, static_cast<size_t>(payload), f) != static_cast<size_t>(payload)) { fclose(f); return 0; }
			}
			else
			{
				/* read and checked beside the core's buffer, so a damaged
				 * object leaves the buffer as it was and counts as not kept */
				std::vector<uint8_t> bytes(static_cast<size_t>(payload));
				if (fread(bytes.data(), 1, bytes.size(), f) != bytes.size()) { fclose(f); return 0; }
				if (crc32c(bytes.data(), bytes.size()) != st.crc)
				{
					fclose(f);
					if (!s_saidDamaged.exchange(true))
						std::fprintf(stderr, "compiled code cache: %s is damaged (its checksum does not match), so it is compiled again\n", rel.c_str());
					return 0;
				}
				std::memcpy(dst, bytes.data(), bytes.size());
			}
			s_fetched++;
			chimera::progress(chimera::lang::tr("cache.progress_loading").c_str(), s_fetched, 0);
			/* one line per object, for whoever is watching this process fill a
			 * cache (the wizard's precompile step reads exactly these) */
			if (s_announce)
			{
				printf("[cache] fetched %s %s\n", rel.c_str(),
					chimera::sha1Hex(reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(args->dst)), static_cast<uint64_t>(payload)).c_str());
				fflush(stdout);
			}
		}
		fclose(f);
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
		const std::string tmp = full + ".part." + std::to_string(pid) + "." + std::to_string(made++);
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
		if (!ok || !chimera::replaceFile(tmp.c_str(), full.c_str())) { chimera::removeFile(tmp.c_str()); return 0; }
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
	FILE *f = chimera::openFile(path, "rb");
	if (!f) return 0;
	int64_t size = -1;
	if (chimera::seekFile(f, 0, SEEK_END))
	{
#ifdef _WIN32
		size = _ftelli64(f);
#else
		size = ftello(f);
#endif
	}
	const Stored st = size > 0 ? stored_in(f, size) : Stored();
	std::vector<uint8_t> bytes(static_cast<size_t>(st.payload > 0 ? st.payload : 0));
	rewind(f);
	const bool read = size >= 0 && fread(bytes.data(), 1, bytes.size(), f) == bytes.size();
	fclose(f);
	if (!read || (st.checked && crc32c(bytes.data(), bytes.size()) != st.crc)) return 0;
	const std::string hex = chimera::sha1Hex(bytes.data(), bytes.size());
	std::memcpy(out_hex, hex.c_str(), 41);
	return 1;
}

extern "C" uint64_t ce_cache_host_stored(void) { return s_stored; }
extern "C" uint64_t ce_cache_host_fetched(void) { return s_fetched; }
