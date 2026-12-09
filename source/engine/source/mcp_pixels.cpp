/* mcp_pixels.cpp - see mcp_pixels.hpp. */

#include "mcp_pixels.hpp"

#include "chimera/engine.h"

#include "../../extern/cjson/cJSON.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace chimera
{

namespace
{

constexpr size_t kHeader = 64;

std::string base64Of(const uint8_t *data, size_t len)
{
	static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out((len + 2) / 3 * 4, '=');
	size_t o = 0, i = 0;
	for (; i + 2 < len; i += 3)
	{
		const uint32_t triple = (uint32_t{ data[i] } << 16) | (uint32_t{ data[i + 1] } << 8) | data[i + 2];
		out[o++] = table[(triple >> 18) & 63];
		out[o++] = table[(triple >> 12) & 63];
		out[o++] = table[(triple >> 6) & 63];
		out[o++] = table[triple & 63];
	}
	if (i < len)
	{
		const uint32_t a = data[i], b = i + 1 < len ? data[i + 1] : 0;
		const uint32_t triple = (a << 16) | (b << 8);
		out[o++] = table[(triple >> 18) & 63];
		out[o++] = table[(triple >> 12) & 63];
		if (i + 1 < len) out[o++] = table[(triple >> 6) & 63];
	}
	return out;
}

/* the rows asked for, in the order of bytes asked for, into `to`: alpha is
 * always 255, since the machine's picture is opaque and cores leave that byte
 * as they like */
void copyRows(const uint32_t *bgra, int32_t pictureWidth, const PixelAsk &ask, int32_t width, int32_t height, uint8_t *to)
{
	for (int32_t row = 0; row < height; row++)
	{
		const uint32_t *from = bgra + static_cast<size_t>(ask.y + row) * static_cast<size_t>(pictureWidth) + static_cast<size_t>(ask.x);
		uint8_t *line = to + static_cast<size_t>(row) * static_cast<size_t>(width) * 4;
		if (ask.bgra)
		{
			for (int32_t x = 0; x < width; x++)
			{
				const uint32_t c = from[x] | 0xFF000000u;
				std::memcpy(line + static_cast<size_t>(x) * 4, &c, 4);
			}
		}
		else
		{
			for (int32_t x = 0; x < width; x++)
			{
				const uint32_t c = from[x];
				uint8_t *p = line + static_cast<size_t>(x) * 4;
				p[0] = static_cast<uint8_t>(c >> 16);
				p[1] = static_cast<uint8_t>(c >> 8);
				p[2] = static_cast<uint8_t>(c);
				p[3] = 0xFF;
			}
		}
	}
}

void put32(uint8_t *at, uint32_t v)
{
	for (int i = 0; i < 4; i++) at[i] = static_cast<uint8_t>(v >> (8 * i));
}

void put64(uint8_t *at, uint64_t v)
{
	for (int i = 0; i < 8; i++) at[i] = static_cast<uint8_t>(v >> (8 * i));
}

/* the sequence, seen whole by a reader in another process: a plain store
 * with the order of the stores around it kept */
void storeSequence(uint8_t *block, uint64_t value)
{
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	uint64_t *at = reinterpret_cast<uint64_t *>(block + 16);
	__atomic_store_n(at, value, __ATOMIC_SEQ_CST);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
}

#ifndef _WIN32
/* The names of the blocks this process has made and not yet removed. On
 * Linux and macOS a name outlives its process, so those still here when the
 * process ends are removed then: the server's are never closed otherwise,
 * since it is never destroyed (mcp.cpp, Service). A process that is killed
 * leaves its block in /dev/shm until the computer restarts. */
std::mutex g_namesLock;
std::set<std::string> *g_names = nullptr;

void removeNamesLeft()
{
	std::lock_guard<std::mutex> hold(g_namesLock);
	if (g_names == nullptr) return;
	for (const std::string &name : *g_names) shm_unlink(("/" + name).c_str());
	g_names->clear();
}

void nameMade(const std::string &name)
{
	std::lock_guard<std::mutex> hold(g_namesLock);
	if (g_names == nullptr)
	{
		g_names = new std::set<std::string>();
		std::atexit(removeNamesLeft);
	}
	g_names->insert(name);
}

void nameGone(const std::string &name)
{
	std::lock_guard<std::mutex> hold(g_namesLock);
	if (g_names != nullptr) g_names->erase(name);
}
#endif

uint64_t processNumber()
{
#ifdef _WIN32
	return GetCurrentProcessId();
#else
	return static_cast<uint64_t>(getpid());
#endif
}

} // namespace

SharedBlock::~SharedBlock() { close(); }

bool SharedBlock::create(const std::string &name, size_t bytes, std::string &why)
{
	close();
#ifdef _WIN32
	std::wstring wide(name.begin(), name.end());
	HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, static_cast<DWORD>(static_cast<uint64_t>(bytes) >> 32),
		static_cast<DWORD>(bytes & 0xFFFFFFFFu), wide.c_str());
	if (h == nullptr || GetLastError() == ERROR_ALREADY_EXISTS)
	{
		if (h != nullptr) CloseHandle(h);
		why = "the shared memory '" + name + "' could not be made";
		return false;
	}
	void *view = MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, bytes);
	if (view == nullptr)
	{
		CloseHandle(h);
		why = "the shared memory '" + name + "' could not be mapped";
		return false;
	}
	handle = h;
#else
	const std::string path = "/" + name;
	const int opened = shm_open(path.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
	if (opened < 0)
	{
		why = "the shared memory '" + name + "' could not be made: " + std::strerror(errno);
		return false;
	}
	if (ftruncate(opened, static_cast<off_t>(bytes)) != 0)
	{
		why = "the shared memory '" + name + "' could not be given its size: " + std::strerror(errno);
		::close(opened);
		shm_unlink(path.c_str());
		return false;
	}
	void *view = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, opened, 0);
	if (view == MAP_FAILED)
	{
		why = "the shared memory '" + name + "' could not be mapped: " + std::strerror(errno);
		::close(opened);
		shm_unlink(path.c_str());
		return false;
	}
	fd = opened;
	nameMade(name);
#endif
	base = static_cast<uint8_t *>(view);
	length = bytes;
	made = name;
	std::memset(base, 0, kHeader);
	return true;
}

void SharedBlock::close()
{
	if (base == nullptr) return;
#ifdef _WIN32
	UnmapViewOfFile(base);
	CloseHandle(static_cast<HANDLE>(handle));
	handle = nullptr;
#else
	munmap(base, length);
	::close(fd);
	fd = -1;
	shm_unlink(("/" + made).c_str());
	nameGone(made);
#endif
	base = nullptr;
	length = 0;
	made.clear();
}

bool mcpReadPixelAsk(const cJSON *arguments, PixelAsk &ask, std::string &why)
{
	ask = PixelAsk();
	const cJSON *transport = cJSON_GetObjectItemCaseSensitive(arguments, "transport");
	const cJSON *format = cJSON_GetObjectItemCaseSensitive(arguments, "format");
	if (transport != nullptr && !(cJSON_IsString(transport) &&
		(std::strcmp(transport->valuestring, "base64") == 0 || std::strcmp(transport->valuestring, "shared_memory") == 0)))
	{
		why = "'transport' is 'base64' or 'shared_memory'.";
		return false;
	}
	if (format != nullptr && !(cJSON_IsString(format) &&
		(std::strcmp(format->valuestring, "rgba") == 0 || std::strcmp(format->valuestring, "bgra") == 0)))
	{
		why = "'format' is 'rgba' or 'bgra'.";
		return false;
	}
	ask.shared = transport != nullptr && std::strcmp(transport->valuestring, "shared_memory") == 0;
	ask.bgra = format != nullptr && std::strcmp(format->valuestring, "bgra") == 0;
	const cJSON *region = cJSON_GetObjectItemCaseSensitive(arguments, "region");
	if (region != nullptr)
	{
		const char *names[] = { "x", "y", "width", "height" };
		int32_t *into[] = { &ask.x, &ask.y, &ask.width, &ask.height };
		for (int i = 0; i < 4; i++)
		{
			const cJSON *v = cJSON_GetObjectItemCaseSensitive(region, names[i]);
			if (!cJSON_IsNumber(v) || v->valuedouble != static_cast<double>(static_cast<int32_t>(v->valuedouble))
				|| v->valuedouble < (i < 2 ? 0 : 1))
			{
				why = "'region' is {x, y, width, height}: whole numbers, the width and height 1 or more.";
				return false;
			}
			*into[i] = static_cast<int32_t>(v->valuedouble);
		}
	}
	return true;
}

bool mcpPixelsInto(ce_session *s, int64_t frame, const PixelAsk &asked, std::unique_ptr<SharedBlock> &block,
	uint64_t &sequence, cJSON *out, std::string &why)
{
	const uint32_t *bgra = s != nullptr ? ce_session_video(s) : nullptr;
	const int32_t pictureWidth = s != nullptr ? ce_session_video_width(s) : 0;
	const int32_t pictureHeight = s != nullptr ? ce_session_video_height(s) : 0;
	if (bgra == nullptr || pictureWidth <= 0 || pictureHeight <= 0)
	{
		why = "The machine has not drawn a picture yet.";
		return false;
	}
	PixelAsk ask = asked;
	if (ask.width == 0)
	{
		ask.x = ask.y = 0;
		ask.width = pictureWidth;
		ask.height = pictureHeight;
	}
	else if (static_cast<int64_t>(ask.x) + ask.width > pictureWidth || static_cast<int64_t>(ask.y) + ask.height > pictureHeight)
	{
		why = "'region' must lie inside the picture, which is " + std::to_string(pictureWidth) + " by " + std::to_string(pictureHeight) + ".";
		return false;
	}
	const int32_t width = ask.width, height = ask.height;
	const size_t stride = static_cast<size_t>(width) * 4;
	const size_t bytes = stride * static_cast<size_t>(height);
	cJSON_AddNumberToObject(out, "frame", static_cast<double>(frame));
	cJSON_AddNumberToObject(out, "width", width);
	cJSON_AddNumberToObject(out, "height", height);
	cJSON_AddNumberToObject(out, "stride", static_cast<double>(stride));
	cJSON_AddStringToObject(out, "format", ask.bgra ? "bgra" : "rgba");
	if (ask.x != 0 || ask.y != 0 || width != pictureWidth || height != pictureHeight)
	{
		cJSON *region = cJSON_AddObjectToObject(out, "region");
		cJSON_AddNumberToObject(region, "x", ask.x);
		cJSON_AddNumberToObject(region, "y", ask.y);
		cJSON_AddNumberToObject(region, "picture_width", pictureWidth);
		cJSON_AddNumberToObject(region, "picture_height", pictureHeight);
	}
	if (!ask.shared)
	{
		std::vector<uint8_t> rows(bytes);
		copyRows(bgra, pictureWidth, ask, width, height, rows.data());
		cJSON_AddStringToObject(out, "transport", "base64");
		cJSON_AddStringToObject(out, "data", base64Of(rows.data(), rows.size()).c_str());
		return true;
	}
	/* a block large enough for the largest picture the machine declares, so
	 * that one is made once; made again, larger and under a new name, only
	 * for a picture past that */
	if (block == nullptr || block->size() < kHeader + bytes)
	{
		const int64_t most = static_cast<int64_t>(ce_session_width(s)) * ce_session_height(s) * 4;
		const size_t want = kHeader + std::max<size_t>(bytes, most > 0 ? static_cast<size_t>(most) : 0);
		static uint64_t made = 0;
		auto next = std::make_unique<SharedBlock>();
		std::string failed;
		bool ok = false;
		/* a name a process before this one left behind (one that was killed) is passed over */
		for (int tries = 0; tries < 8 && !ok; tries++)
			ok = next->create("chimera-px-" + std::to_string(processNumber()) + "-" + std::to_string(++made), want, failed);
		if (!ok)
		{
			why = "The picture could not be put in shared memory: " + failed + ".";
			return false;
		}
		block = std::move(next);
	}
	uint8_t *b = block->data();
	storeSequence(b, sequence + 1);
	std::memcpy(b, "CHIMPIX1", 8);
	put32(b + 8, static_cast<uint32_t>(kHeader));
	put32(b + 12, static_cast<uint32_t>(block->size()));
	put64(b + 24, static_cast<uint64_t>(frame));
	put32(b + 32, static_cast<uint32_t>(width));
	put32(b + 36, static_cast<uint32_t>(height));
	put32(b + 40, static_cast<uint32_t>(stride));
	std::memcpy(b + 44, ask.bgra ? "BGRA" : "RGBA", 4);
	put32(b + 48, static_cast<uint32_t>(bytes));
	copyRows(bgra, pictureWidth, ask, width, height, b + kHeader);
	sequence += 2;
	storeSequence(b, sequence);
	cJSON_AddStringToObject(out, "transport", "shared_memory");
	cJSON_AddStringToObject(out, "name", block->name().c_str());
	cJSON_AddNumberToObject(out, "size", static_cast<double>(block->size()));
	cJSON_AddNumberToObject(out, "offset", static_cast<double>(kHeader));
	cJSON_AddNumberToObject(out, "sequence", static_cast<double>(sequence));
	return true;
}

} // namespace chimera
