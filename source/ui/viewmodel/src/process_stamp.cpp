#include "chimera/vm/process_stamp.hpp"

#include <charconv>
#include <fstream>
#include <iterator>
#ifdef _WIN32
#include <chrono>
#include <thread>
#endif

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <libproc.h>
#include <sys/proc_info.h>
#include <unistd.h>
#else
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>
#endif

namespace chimera::vm {

#ifdef _WIN32
int64_t currentProcessId() { return static_cast<int64_t>(GetCurrentProcessId()); }

int64_t processStarted(int64_t pid)
{
	if (pid <= 0) return -1;
	HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
	if (h == nullptr) return -1;
	int64_t started = -1;
	DWORD code = 0;
	FILETIME created{}, exited{}, kernel{}, user{};
	if (GetExitCodeProcess(h, &code) && code == STILL_ACTIVE && GetProcessTimes(h, &created, &exited, &kernel, &user))
		started = static_cast<int64_t>((static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime);
	CloseHandle(h);
	return started;
}
#elif defined(__APPLE__)
int64_t currentProcessId() { return static_cast<int64_t>(getpid()); }

/* macOS has no /proc: the kernel's own record of the process, with when it started
 * (to the microsecond, so a pid taken by another program is told apart) */
int64_t processStarted(int64_t pid)
{
	if (pid <= 0) return -1;
	struct proc_bsdinfo info = {};
	if (proc_pidinfo(static_cast<int>(pid), PROC_PIDTBSDINFO, 0, &info, sizeof info) != static_cast<int>(sizeof info)) return -1;
	/* a process that has ended but not been collected is not running (SZOMB, in the kernel's own header) */
	const uint32_t zombie = 5;
	if (info.pbi_status == zombie) return -1;
	return static_cast<int64_t>(info.pbi_start_tvsec) * 1000000 + static_cast<int64_t>(info.pbi_start_tvusec);
}
#else
int64_t currentProcessId() { return static_cast<int64_t>(getpid()); }

int64_t processStarted(int64_t pid)
{
	if (pid <= 0) return -1;
	std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
	std::string line;
	if (!std::getline(in, line)) return -1;
	/* the name, in brackets, may hold spaces: the fields after it are counted
	 * from its last bracket; the start time is the 22nd field, the 20th after */
	const size_t close = line.rfind(')');
	if (close == std::string::npos) return -1;
	std::istringstream rest(line.substr(close + 1));
	std::string field;
	for (int i = 0; i < 20; i++)
		if (!(rest >> field)) return -1;
	/* a process that has ended but not been collected is not running */
	std::istringstream state(line.substr(close + 1));
	std::string s;
	state >> s;
	if (s == "Z" || s == "X") return -1;
	try
	{
		return static_cast<int64_t>(std::stoll(field));
	}
	catch (...)
	{
		return -1;
	}
}
#endif

std::string readProcessRecord(const std::filesystem::path &file)
{
	for (int tries = 1;; tries++)
	{
		std::ifstream in(file, std::ios::binary);
		if (in) return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
#ifdef _WIN32
		/* not there at all: no record. There and refused: most likely being
		 * renamed over this moment, which takes far less than the wait */
		std::error_code ec;
		if (tries >= 5 || std::filesystem::status(file, ec).type() == std::filesystem::file_type::not_found) return {};
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
#else
		(void)tries;
		return {};
#endif
	}
}

std::string ownWorkFolderName()
{
	/* the same all the process's life */
	static const std::string name = std::to_string(currentProcessId()) + "-" + std::to_string(processStarted(currentProcessId()));
	return name;
}

bool workFolderWriterRunning(const std::string &name, int64_t &pid, int64_t &started)
{
	pid = 0;
	started = -1;
	const char *at = name.data(), *end = name.data() + name.size();
	int64_t id = 0, start = -1;
	auto [afterId, idError] = std::from_chars(at, end, id);
	if (idError != std::errc() || id <= 0 || afterId == end || *afterId != '-') return false;
	auto [afterStart, startError] = std::from_chars(afterId + 1, end, start);
	/* a start that could not be read when the folder was named (-1) says
	 * nothing of whether its window runs: not taken for a window's name */
	if (startError != std::errc() || afterStart != end || start < 0) return false;
	pid = id;
	started = start;
	return start >= 0 && processStarted(id) == start;
}

} // namespace chimera::vm
