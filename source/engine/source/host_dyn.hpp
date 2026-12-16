/* host_dyn.hpp - libminiboxhost, loaded at runtime from beside the engine,
 * plus the calling-convention bridge into the guest.
 *
 * A waterbox guest is ALWAYS sysv64 - it is a Linux ELF, whatever the host
 * runs on. On Linux that matches us and guest entry points are called
 * directly. On Windows the engine speaks win64, so a guest entry point is
 * wrapped in a stub that routes through the host's departN trampolines.
 */

#ifndef CHIMERA_HOST_DYN_HPP
#define CHIMERA_HOST_DYN_HPP

#include <cstddef>
#include <cstdint>
#include <string>

namespace chimera {

/* mb_return: a 1024-byte error string plus a result word. */
struct WbxReturn
{
	char errorMessage[1024];
	uintptr_t data;

	bool ok() const { return errorMessage[0] == '\0'; }
};

using WbxReadCb = intptr_t (*)(uintptr_t userdata, void *data, uintptr_t size);
using WbxWriteCb = int32_t (*)(uintptr_t userdata, const void *data, uintptr_t size);

/* Page-aligned guest heap sizes (mirrors mb_memory_layout_template). */
struct WbxLayout
{
	uintptr_t sbrkSize, sealedSize, invisSize, plainSize, mmapSize;
};

/* What a machine is made with beyond the layout (mirrors mb_host_options):
 * `size` is this struct's size, so miniBox reads only the fields the engine
 * knows, and `flags` says which are given. */
struct WbxHostOptions
{
	uint32_t size;
	uint32_t flags;
	uint64_t clockStart;   /* kWbxClockStart: the second the machine's clock starts at */
};
constexpr uint32_t kWbxClockStart = 1u;

struct HostApi
{
	const char *(*wbx_build_info)(void);
	void (*wbx_create_host)(const WbxLayout *layout, const char *moduleName, WbxReadCb cb, uintptr_t userdata, WbxReturn *ret);
	void (*wbx_destroy_host)(void *obj, WbxReturn *ret);
	void (*wbx_activate_host)(void *obj, WbxReturn *ret);
	void (*wbx_deactivate_host)(void *obj, WbxReturn *ret);
	void (*wbx_get_proc_addr)(void *obj, const char *name, WbxReturn *ret);
	/* Registers a host callback the guest can call, answering with its
	 * guest-visible address. The callback must be sysv64 on every host (miniBox
	 * calls that MB_GUEST_ABI); the GPU bridge is the only user. */
	void (*wbx_get_callback_addr)(void *obj, void *callback, uintptr_t slot, WbxReturn *ret);
	void (*wbx_seal)(void *obj, WbxReturn *ret);
	/* the sealed machine's 32-byte identity; optional (older hosts lack it) */
	void (*wbx_machine_hash)(void *obj, uint8_t *out, WbxReturn *ret);
	/* page introspection: how many pages, and one page's status with 0x80 for
	 * dirty and 0x40 for invisible; optional, and only CHIMERA_HISTORY_VERIFY asks */
	void (*wbx_get_page_len)(void *obj, WbxReturn *ret);
	void (*wbx_get_page_data)(void *obj, uintptr_t index, WbxReturn *ret);
	/* whether a range of guest memory may be read or written by host code
	 * (data 1/0); optional - the GPU bridge asks it before following a
	 * pointer the core handed GL, and an older host is not asked */
	void (*wbx_guest_range_ok)(void *obj, uintptr_t addr, uintptr_t len, bool write, WbxReturn *ret);
	/* a pointer for READING a range of guest memory that never faults, so it
	 * never runs the guest's own fault handler (data, or an error); optional -
	 * an older host is read through the guest's pointer, as before */
	void (*wbx_guest_read_view)(void *obj, uintptr_t addr, uintptr_t len, WbxReturn *ret);
	/* the same bytes COPIED into a buffer of the caller's own (never the
	 * guest's memory), keeping nothing: on Windows a big core's memory keeps
	 * no piece back from the OS for a copy, unlike a read view's pointer,
	 * which keeps the pieces under it (2026-12-15); optional - with an older
	 * host the bytes are copied out of a read view */
	void (*wbx_guest_read_copy)(void *obj, uintptr_t addr, uintptr_t len, void *dest, WbxReturn *ret);
	/* Whether the guest has died - aborted, halted, faulted, exited - and why.
	 * A dead guest returns from the call it died in, runs nothing until a state
	 * is loaded, and the session reports it as an error. Optional: an older host
	 * has no such thing, and its guest takes the process down as it always did. */
	void (*wbx_get_death)(void *obj, char *out, uintptr_t cap, WbxReturn *ret);
	/* Stopping a guest that does not come back (2026-10-19): the thread that
	 * calls it, a stop asked for from another, and a stop cancelled once the
	 * call came back. Optional: an older host has no such thing. */
	void (*wbx_stop_from_here)(void *obj, WbxReturn *ret);
	void (*wbx_stop_guest)(void *obj, const char *why, WbxReturn *ret);
	void (*wbx_stop_cancel)(void *obj, WbxReturn *ret);
	/* the guest's working system calls, counted (a sign of life) */
	void (*wbx_guest_activity)(void *obj, WbxReturn *ret);
	/* a count of the frontend's own work for the guest, added into that */
	void (*wbx_count_work_from)(void *obj, const uint64_t *counter, WbxReturn *ret);
	void (*wbx_mount_file)(void *obj, const char *name, WbxReadCb cb, uintptr_t userdata, uint8_t writable, WbxReturn *ret);
	/* read-only, read from the host's disk as the guest asks - no copy */
	void (*wbx_mount_file_path)(void *obj, const char *name, const char *host_path, WbxReturn *ret);
	void (*wbx_save_state)(void *obj, WbxWriteCb cb, uintptr_t userdata, WbxReturn *ret);
	void (*wbx_load_state)(void *obj, WbxReadCb cb, uintptr_t userdata, WbxReturn *ret);

	/* Epochs and deltas: what changed since a moment, rather than since the
	 * seal. OPTIONAL - a host older than these leaves them null, and the state
	 * history then stores whole states as it always did. The engine loads the
	 * host from beside itself, so an older one beside a newer libchimera is an
	 * ordinary situation and must not stop a session opening. */
	void (*wbx_epoch_begin)(void *obj, WbxReturn *ret);
	void (*wbx_save_delta)(void *obj, bool forward, WbxWriteCb cb, uintptr_t userdata, WbxReturn *ret);
	void (*wbx_load_delta)(void *obj, WbxReadCb cb, uintptr_t userdata, WbxReturn *ret);
	void (*wbx_get_epoch_page_count)(void *obj, WbxReturn *ret);

	/* Two adjacent deltas as one that spans both, which is how the history
	 * thins itself. Takes no host: a delta is bytes, and this is a transform on
	 * them, so stored states can be merged with no machine loaded. Bound apart
	 * from the four above because a host can have epochs without it, in which
	 * case the history keeps every link it captured and simply costs more. */
	void (*wbx_compose_delta)(WbxReadCb a, uintptr_t aUserdata, WbxReadCb b, uintptr_t bUserdata,
		WbxWriteCb out, uintptr_t outUserdata, WbxReturn *ret);

	/* The same, for two deltas the caller already holds contiguously - which
	 * the history always does, and which it does every frame. The streaming
	 * one above has to read both into buffers of its own before it can merge
	 * them, so it copies megabytes to look at megabytes; this walks them where
	 * they lie. Optional: an older host has only the one above, and the answer
	 * is the same either way. */
	void (*wbx_compose_delta_mem)(const uint8_t *a, uintptr_t aLen, const uint8_t *b, uintptr_t bLen,
		WbxWriteCb out, uintptr_t outUserdata, WbxReturn *ret);

	/* ---- a whole machine, taken while it runs ----
	 *
	 * Taking a state is 95 to 98% memcpy, and the copy does not need the
	 * machine to stand still - only the bytes. These hold the pages a state
	 * will carry, let anybody fill them, and lift the holds at the end; a guest
	 * write to a page nobody has copied yet is copied by the fault handler
	 * before the write lands. `size` first, then a buffer of exactly that, then
	 * `plan`; `fill` on any thread; `finish` on the thread that runs the
	 * machine. Optional as a set: a host without them takes states the old way,
	 * which is correct and slower. */
	void (*wbx_state_size)(void *obj, WbxReturn *ret);
	void (*wbx_state_plan)(void *obj, uint8_t *dest, uint64_t size, WbxReturn *ret);
	void (*wbx_state_pages)(void *obj, WbxReturn *ret);
	void (*wbx_state_fill)(void *obj, uint64_t from, uint64_t to, WbxReturn *ret);
	void (*wbx_state_finish)(void *obj, WbxReturn *ret);
	/* The core log: every guest stdout/stderr write also appended to this
	 * file, or stopped with nullptr. Process-wide. Optional: an older host
	 * has no way to keep a core's log, and says so through ce_core_log. */
	void (*wbx_set_output_file)(const char *path, WbxReturn *ret);
	/* wbx_create_host with options: the clock's start, told before the
	 * core's start-up code runs (issue 366, 2026-12-15). Optional: an older
	 * host has none, and a project with a clock start is refused there. */
	void (*wbx_create_host_with)(const WbxLayout *layout, const char *moduleName, WbxReadCb cb, uintptr_t userdata,
	                             const WbxHostOptions *options, WbxReturn *ret);
	/* For the hosts made from now on: on Windows, the guest's writes found by
	 * comparing pages instead of by faults (a package's readsDeadStack, issue
	 * 555). Process-wide. Optional: an older host faults for every core. */
	void (*wbx_set_compare_writes)(bool on);
	/* A core's memory at a fixed address (docs/fixed-addresses.md): keep a
	 * range from the process's start, ask whether a range can be had and what
	 * holds it, and the range an image takes. Optional: an older host cannot. */
	void (*wbx_keep_range)(uintptr_t start, uintptr_t size, WbxReturn *ret);
	void (*wbx_range_holders)(uintptr_t start, uintptr_t size, char *out, uintptr_t outsz, WbxReturn *ret);
	void (*wbx_layout_range)(const uint8_t *image, uintptr_t len, const WbxLayout *layout, uintptr_t *start, uintptr_t *size, WbxReturn *ret);
	/* A core's tool writes its files on the disk as it goes, and they are
	 * closed (and a failed close said) by unmounting them. Optional: a host
	 * older than tools (2026-11-01) runs none. */
	void (*wbx_mount_file_path_writable)(void *obj, const char *name, const char *host_path, WbxReturn *ret);
	void (*wbx_unmount_file)(void *obj, const char *name, WbxWriteCb cb, uintptr_t userdata, WbxReturn *ret);
	/* A file kept as it is and written at its end, for one call (a core's
	 * window's log, issue 610). Optional: an older host cannot. */
	void (*wbx_mount_file_path_appending)(void *obj, const char *name, const char *host_path, WbxReturn *ret);
};

/* fixed_memory.cpp: a core whose memory must be at a fixed address. Asked by
 * a session before it makes its core: "" when its memory is not low or can
 * be had, else why not, for a person (and ce_open_failed_for_memory says so) */
void clearFixedMemoryTaken();
std::string fixedMemoryTaken(const HostApi *host, const uint8_t *image, uint64_t len, const WbxLayout &layout);

/* The loaded host, or nullptr with *error set. Loads once, then cached. */
const HostApi *hostApi(const char **error);

/* Returns an entry point callable with OUR convention that lands on the
 * guest's with sysv64 - identity on Unix, a depart stub on Windows.
 * argCount <= 6. Stubs live for the process; there are finitely many guest
 * entry points. Returns 0 on failure (see hostApi error / stub exhaustion). */
uintptr_t bridgeGuestCall(uintptr_t guestEntry, int argCount);

/* A library of ours, opened from the folder libchimera itself was loaded from
 * (the bundle's dll folder), or by name from the program's folder and the
 * system's on Windows - never the current folder or PATH - and the loader's
 * search on Linux. Null with the system's reason in `why` when it would not
 * load. `deepBind`: on Linux, the library's own symbols before the process's. */
void *openLibraryBesideUs(const char *name, bool deepBind, std::string &why);

/* The folder libchimera itself was loaded from (the bundle's dll folder; a
 * test's own folder, where the engine is linked into it), UTF-8, ending in
 * a slash; "" when the system will not say. */
std::string folderOfUs();

/* Whether a library that would not load is worth trying again now: at most
 * once every two seconds, so a library that is simply not there costs a
 * search per two seconds and not one per call. `last` is the caller's. */
bool retryLibraryLoad(int64_t &lastMs);

} // namespace chimera

#endif
