/* test_performance_cores.cpp - a thread asks for the performance cores
 * (chimera issue 773), and the system is seen to have taken it.
 *
 * Plain asserts, run by `meson test` and, for Windows, by tools/run-tests.py
 * on a Windows machine. Where the system says what it holds, the test reads
 * it back: a call that merely returned is not taken as done. Where the
 * processor has no efficiency cores, this proves the request, not that a
 * thread then ran faster.
 */

#include "chimera/engine.h"

#include <cassert>
#include <cstdio>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace
{
#ifdef _WIN32
struct PowerThrottling
{
	ULONG Version, ControlMask, StateMask;
};
using GetInformation = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);

/* the thread's power throttling as Windows holds it: 1 not throttled (asked),
 * 0 left to the system, -1 Windows will not say */
int threadState()
{
	auto get = reinterpret_cast<GetInformation>(
		reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadInformation")));
	PowerThrottling s{1, 0, 0};
	if (get == nullptr || !get(GetCurrentThread(), 3 /* ThreadPowerThrottling */, &s, sizeof s))
	{
		std::printf("GetThreadInformation: error %lu\n", static_cast<unsigned long>(GetLastError()));
		return -1;
	}
	std::printf("thread power throttling: control %lu, state %lu\n", s.ControlMask, s.StateMask);
	if (s.ControlMask == 1 && s.StateMask == 0) return 1;
	return s.ControlMask == 0 ? 0 : -1;
}
#endif

/* asks on and off on the thread that calls, and checks what the system holds */
void askOnThisThread(const char *where)
{
#ifdef __APPLE__
	qos_class_t before = QOS_CLASS_UNSPECIFIED;
	int priority = 0;
	assert(pthread_get_qos_class_np(pthread_self(), &before, &priority) == 0);
#endif
	const int32_t on = ce_thread_performance_cores(1);
	std::printf("%s: asked for the performance cores: %d\n", where, on);
#ifdef _WIN32
	/* Windows 10 1709 and later take it; an older one refuses, and says nothing */
	assert(on == 1 || on == -1);
	if (on == 1)
	{
		const int held = threadState();
		assert(held == 1 || held == -1);
	}
#elif defined(__APPLE__)
	assert(on == 1);
	qos_class_t qos = QOS_CLASS_UNSPECIFIED;
	assert(pthread_get_qos_class_np(pthread_self(), &qos, &priority) == 0);
	assert(qos == QOS_CLASS_USER_INTERACTIVE);
#else
	/* nothing to ask on Linux, and nothing is done */
	assert(on == 0);
#endif
	const int32_t off = ce_thread_performance_cores(0);
	std::printf("%s: left to the system again: %d\n", where, off);
	assert(off == on);
#ifdef _WIN32
	if (off == 1)
	{
		const int held = threadState();
		assert(held == 0 || held == -1);
	}
#elif defined(__APPLE__)
	assert(pthread_get_qos_class_np(pthread_self(), &qos, &priority) == 0);
	/* the class it had before (an unspecified one is taken as the default) */
	assert(qos == before || (before == QOS_CLASS_UNSPECIFIED && qos == QOS_CLASS_DEFAULT));
#endif
}
} // namespace

int main()
{
	askOnThisThread("the main thread");
	/* and on a thread of its own, as the machine's is */
	std::thread other([] { askOnThisThread("another thread"); });
	other.join();
	std::printf("performance cores: ok\n");
	return 0;
}
