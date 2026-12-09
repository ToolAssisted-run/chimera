/* performance_cores.cpp - Chimera's busy threads kept on a processor's
 * performance cores (chimera issue 773, user-decided 2026-12-09).
 *
 * On a processor with performance cores and efficiency cores (Intel's from
 * the 12th generation, ARM's big and little), the system decides where each
 * thread runs. A demanding core ran about 1.8 times slower when Windows put
 * the machine's thread on the efficiency cores. This asks the system to
 * prefer the fast cores for the thread that calls. It only changes where and
 * how fast a thread is run: what the machine computes is the same, so a movie
 * plays back the same. No thread is tied to a core (no affinity): when the
 * performance cores are busy with other work, the system may still use the
 * others.
 *
 * Windows: the thread is taken out of power throttling (EcoQoS), and so is
 * the whole process, which covers the threads Chimera does not start itself
 * (a core's own, the sound's). A thread that is not throttled is "high QoS"
 * to Windows 11's scheduler, which prefers performance cores for it. On a
 * processor without efficiency cores it changes nothing that matters. Turned
 * off, both are left to the system again, as they were.
 * macOS: the thread's quality of service is user-interactive, the class the
 * system runs on performance cores; turned off, the class it had before.
 * Linux: nothing. Its scheduler already moves a busy thread to the faster
 * cores where it knows them (Intel's ITMT, ARM's energy-aware scheduling);
 * the only levers left are a hard tie to some cores, which was decided
 * against, and utilisation clamps, which a normal user may not be allowed to
 * set and which not every kernel has. */

#include "chimera/engine.h"

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace
{
#ifdef _WIN32
/* Windows' THREAD_POWER_THROTTLING_STATE and PROCESS_POWER_THROTTLING_STATE,
 * which are the same three numbers. Declared here, as the functions are
 * looked up, so that neither the headers nor the import libraries of the
 * compiler have to be new enough to have them. */
struct PowerThrottling
{
	ULONG Version;
	ULONG ControlMask;
	ULONG StateMask;
};
constexpr ULONG kThrottlingVersion = 1;    /* ..._POWER_THROTTLING_CURRENT_VERSION */
constexpr ULONG kExecutionSpeed = 0x1;     /* ..._POWER_THROTTLING_EXECUTION_SPEED */
constexpr int kThreadPowerThrottling = 3;  /* THREAD_INFORMATION_CLASS */
constexpr int kProcessPowerThrottling = 4; /* PROCESS_INFORMATION_CLASS */
using SetInformation = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);

SetInformation kernel32(const char *name)
{
	HMODULE k = GetModuleHandleW(L"kernel32.dll");
	return k != nullptr ? reinterpret_cast<SetInformation>(reinterpret_cast<void *>(GetProcAddress(k, name))) : nullptr;
}

/* on: execution speed never throttled (the mask says it is controlled, the
 * state says not throttled); off: neither bit, the system decides */
PowerThrottling throttling(bool on)
{
	PowerThrottling s{};
	s.Version = kThrottlingVersion;
	s.ControlMask = on ? kExecutionSpeed : 0;
	s.StateMask = 0;
	return s;
}
#elif defined(__APPLE__)
/* the class the thread had before it was first asked, to go back to */
thread_local bool g_kept = false;
thread_local qos_class_t g_before = QOS_CLASS_DEFAULT;
#endif
} // namespace

int32_t ce_thread_performance_cores(int32_t on)
{
#ifdef _WIN32
	SetInformation setThread = kernel32("SetThreadInformation");
	SetInformation setProcess = kernel32("SetProcessInformation");
	if (setThread == nullptr || setProcess == nullptr) return -1;
	PowerThrottling thread = throttling(on != 0), process = throttling(on != 0);
	const BOOL threadDone = setThread(GetCurrentThread(), kThreadPowerThrottling, &thread, sizeof thread);
	const BOOL processDone = setProcess(GetCurrentProcess(), kProcessPowerThrottling, &process, sizeof process);
	return threadDone && processDone ? 1 : -1;
#elif defined(__APPLE__)
	if (!g_kept)
	{
		int priority = 0;
		qos_class_t now = QOS_CLASS_DEFAULT;
		if (pthread_get_qos_class_np(pthread_self(), &now, &priority) == 0 && now != QOS_CLASS_UNSPECIFIED) g_before = now;
		g_kept = true;
	}
	return pthread_set_qos_class_self_np(on != 0 ? QOS_CLASS_USER_INTERACTIVE : g_before, 0) == 0 ? 1 : -1;
#else
	(void)on;
	return 0;
#endif
}
