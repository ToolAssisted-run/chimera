/* fixed_memory.cpp - a core whose memory must be at a fixed address
 * (docs/fixed-addresses.md, user-decided 2026-12-08).
 *
 * A core may hold a program built for a fixed address, and then its memory
 * starts low (miniBox MACHINE-SPEC, "Memory below 4 GiB"). That range must be
 * free in this process. Before a session makes such a core, the engine asks
 * the sandbox whether the range can be had; when it cannot, the open fails
 * saying what holds it, and the frontend can start Chimera again with the
 * range kept from the new process's first moment (on Windows the range is
 * reserved in the new process before any of its code runs). A person may
 * also keep a range at every start: --keep-range, or CHIMERA_KEEP_RANGE. */
#include "chimera/engine.h"
#include "host_dyn.hpp"
#include "language.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <spawn.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
extern char **environ;
#endif

using chimera::lang::tr;

namespace {

/* why the last open on this thread failed, when it was a core's fixed memory */
thread_local bool t_taken = false;
thread_local uint64_t t_takenStart = 0, t_takenSize = 0;
int g_keptAtStart = 0;
int g_askedByArgument = 0;   /* --keep-range given: a run started again to keep a core's memory is one */

std::string hex(uint64_t v)
{
	char b[24];
	std::snprintf(b, sizeof b, "0x%" PRIx64, v);
	return b;
}

bool parseRange(const char *text, uint64_t &start, uint64_t &end)
{
	char *rest = nullptr;
	start = std::strtoull(text, &rest, 0);
	if (rest == nullptr || *rest != '-') return false;
	end = std::strtoull(rest + 1, &rest, 0);
	return rest != nullptr && *rest == '\0' && end > start;
}

void keepOne(const char *text)
{
	uint64_t start = 0, end = 0;
	if (!parseRange(text, start, end))
	{
		std::fprintf(stderr, "chimera: --keep-range %s: a range is <start>-<end>, as 0x3f0000-0x7ffe0000\n", text);
		return;
	}
	char why[1024];
	if (ce_keep_address_range(start, end - start, why, sizeof why))
	{
		g_keptAtStart++;
		std::fprintf(stderr, "chimera: 0x%" PRIx64 "-0x%" PRIx64 " kept for a core's memory\n", start, end);
	}
	else
		std::fprintf(stderr, "chimera: 0x%" PRIx64 "-0x%" PRIx64 " not kept: %s\n", start, end, why[0] ? why : "the sandbox cannot keep a range");
}

/* For the tests alone: hold a range as something else in the process would
 * (a heap, a driver's mapping), so that a core's memory there is taken. */
void holdForTest(const char *text)
{
	uint64_t start = 0, end = 0;
	if (!parseRange(text, start, end)) return;
#if defined(_WIN32)
	const bool held = VirtualAlloc(reinterpret_cast<void *>(start), static_cast<SIZE_T>(end - start), MEM_RESERVE, PAGE_NOACCESS) != nullptr;
#else
	void *p = mmap(reinterpret_cast<void *>(start), static_cast<size_t>(end - start), PROT_NONE,
		MAP_PRIVATE | MAP_ANONYMOUS | 0x100000 /* MAP_FIXED_NOREPLACE */, -1, 0);
	const bool held = p == reinterpret_cast<void *>(start);
	if (p != MAP_FAILED && !held) munmap(p, static_cast<size_t>(end - start));
#endif
	std::fprintf(stderr, "chimera: CHIMERA_HOLD_RANGE_FOR_TEST 0x%" PRIx64 "-0x%" PRIx64 " %s\n", start, end,
		held ? "held, as something else in the process would" : "not held: it was not free");
}

} // namespace

namespace chimera {

void clearFixedMemoryTaken() { t_taken = false; }

/* Asked by a session before it makes its core: "" when the core's memory is
 * not low or can be had, else why not, for a person. */
std::string fixedMemoryTaken(const HostApi *host, const uint8_t *image, uint64_t len, const WbxLayout &layout)
{
	if (host == nullptr || host->wbx_layout_range == nullptr || host->wbx_range_holders == nullptr) return "";
	uintptr_t start = 0, size = 0;
	WbxReturn r{};
	host->wbx_layout_range(image, static_cast<uintptr_t>(len), &layout, &start, &size, &r);
	if (!r.ok() || size == 0 || start >= 0x100000000ull) return "";
	char held[1024] = "";
	host->wbx_range_holders(start, size, held, sizeof held, &r);
	if (r.data != 0) return "";
	t_taken = true;
	t_takenStart = start;
	t_takenSize = size;
	return tr("engine.memory_taken", {hex(start), hex(start + size), held});
}

} // namespace chimera

extern "C" int ce_keep_address_range(uint64_t start, uint64_t size, char *why, uint32_t whyLen)
{
	if (why != nullptr && whyLen > 0) why[0] = 0;
	const char *error = nullptr;
	const chimera::HostApi *h = chimera::hostApi(&error);
	if (h == nullptr || h->wbx_keep_range == nullptr) return 0;
	chimera::WbxReturn r{};
	h->wbx_keep_range(static_cast<uintptr_t>(start), static_cast<uintptr_t>(size), &r);
	if (r.ok()) return 1;
	if (why != nullptr && whyLen > 0) std::snprintf(why, whyLen, "%s", r.errorMessage);
	return 0;
}

extern "C" void ce_process_start(int *argc, char **argv)
{
	std::vector<const char *> ranges;
	if (argc != nullptr && argv != nullptr)
	{
		int out = 1;
		for (int i = 1; i < *argc; i++)
		{
			if (std::strcmp(argv[i], "--keep-range") == 0 && i + 1 < *argc) { ranges.push_back(argv[++i]); continue; }
			if (std::strncmp(argv[i], "--keep-range=", 13) == 0) { ranges.push_back(argv[i] + 13); continue; }
			argv[out++] = argv[i];
		}
		argv[out] = nullptr;
		*argc = out;
	}
	std::string fromEnv;
	if (const char *env = std::getenv("CHIMERA_KEEP_RANGE"); env != nullptr && *env != '\0') fromEnv = env;
	g_askedByArgument = static_cast<int>(ranges.size());
	for (const char *r : ranges) keepOne(r);
	for (size_t at = 0; at < fromEnv.size();)
	{
		const size_t comma = fromEnv.find(',', at);
		const std::string one = fromEnv.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
		if (!one.empty()) keepOne(one.c_str());
		if (comma == std::string::npos) break;
		at = comma + 1;
	}
	/* after what is kept: a range kept at the start is not given away */
	if (const char *hold = std::getenv("CHIMERA_HOLD_RANGE_FOR_TEST"); hold != nullptr && *hold != '\0') holdForTest(hold);
}

extern "C" int32_t ce_kept_at_start(void) { return g_keptAtStart; }
extern "C" int32_t ce_started_keeping_memory(void) { return g_askedByArgument; }

extern "C" int32_t ce_open_failed_for_memory(uint64_t *start, uint64_t *size)
{
	if (!t_taken) return 0;
	if (start != nullptr) *start = t_takenStart;
	if (size != nullptr) *size = t_takenSize;
	return 1;
}

extern "C" int32_t ce_can_restart_keeping_memory(void)
{
#if defined(__APPLE__)
	return 0; /* macOS keeps the first 4 GiB of every program: nothing there can be had */
#else
	return 1;
#endif
}

#if defined(_WIN32)
namespace {
std::wstring wide(const std::string &s)
{
	if (s.empty()) return std::wstring();
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	std::wstring w(static_cast<size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
	return w;
}
/* one argument as CommandLineToArgvW reads it back */
void quote(std::wstring &cmd, const std::wstring &arg)
{
	if (!cmd.empty()) cmd += L' ';
	if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) { cmd += arg; return; }
	cmd += L'"';
	for (size_t i = 0;; i++)
	{
		size_t slashes = 0;
		while (i < arg.size() && arg[i] == L'\\') { i++; slashes++; }
		if (i == arg.size()) { cmd.append(slashes * 2, L'\\'); break; }
		if (arg[i] == L'"') { cmd.append(slashes * 2 + 1, L'\\'); cmd += L'"'; }
		else { cmd.append(slashes, L'\\'); cmd += arg[i]; }
	}
	cmd += L'"';
}
} // namespace
#endif

extern "C" int32_t ce_restart_keeping_memory(uint64_t start, uint64_t size, const char *const *args, int32_t count,
	int32_t wait, int32_t *exit_code, char *why, uint32_t whyLen)
{
	if (why != nullptr && whyLen > 0) why[0] = 0;
	if (exit_code != nullptr) *exit_code = 0;
	const std::string range = hex(start) + "-" + hex(start + size);
	auto said = [&](const std::string &text) {
		if (why != nullptr && whyLen > 0) std::snprintf(why, whyLen, "%s", text.c_str());
		return 0;
	};
#if defined(_WIN32)
	std::wstring exe(32768, L'\0');
	const DWORD n = GetModuleFileNameW(nullptr, &exe[0], static_cast<DWORD>(exe.size()));
	exe.resize(n);
	std::wstring cmd;
	quote(cmd, exe);
	quote(cmd, L"--keep-range");
	quote(cmd, wide(range));
	for (int32_t i = 0; i < count; i++) quote(cmd, wide(args[i] != nullptr ? args[i] : ""));
	STARTUPINFOW si{};
	si.cb = sizeof si;
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
	si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	PROCESS_INFORMATION pi{};
	/* suspended: none of its code runs before the range is kept in it */
	if (!CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi))
		return said(tr("engine.restart_not_started", {std::to_string(GetLastError())}));
	if (VirtualAllocEx(pi.hProcess, reinterpret_cast<void *>(start), static_cast<SIZE_T>(size), MEM_RESERVE, PAGE_NOACCESS)
		!= reinterpret_cast<void *>(start))
	{
		const DWORD e = GetLastError();
		TerminateProcess(pi.hProcess, 1);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		return said(tr("engine.restart_memory_not_kept", {std::to_string(e)}));
	}
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	if (wait != 0)
	{
		WaitForSingleObject(pi.hProcess, INFINITE);
		DWORD code = 0;
		GetExitCodeProcess(pi.hProcess, &code);
		if (exit_code != nullptr) *exit_code = static_cast<int32_t>(code);
	}
	CloseHandle(pi.hProcess);
	return 1;
#else
	/* Linux starts a program with nothing of its parent's: the new process
	 * keeps the range as its very first act (ce_process_start), before
	 * anything it loads can take it */
	std::string exe;
#if defined(__APPLE__)
	uint32_t len = 0;
	_NSGetExecutablePath(nullptr, &len);
	exe.assign(len, '\0');
	if (_NSGetExecutablePath(&exe[0], &len) != 0) return said(tr("engine.restart_not_started", {"-1"}));
	exe.resize(std::strlen(exe.c_str()));
#else
	exe = "/proc/self/exe";
#endif
	std::vector<std::string> keep{exe, "--keep-range", range};
	for (int32_t i = 0; i < count; i++) keep.push_back(args[i] != nullptr ? args[i] : "");
	std::vector<char *> argv;
	for (std::string &a : keep) argv.push_back(&a[0]);
	argv.push_back(nullptr);
	pid_t pid = 0;
	const int e = posix_spawn(&pid, exe.c_str(), nullptr, nullptr, argv.data(), environ);
	if (e != 0) return said(tr("engine.restart_not_started", {std::to_string(e)}));
	if (wait != 0)
	{
		int status = 0;
		waitpid(pid, &status, 0);
		if (exit_code != nullptr) *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
	}
	return 1;
#endif
}
