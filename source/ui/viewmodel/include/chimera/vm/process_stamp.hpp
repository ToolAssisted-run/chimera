#pragma once
/* A running process, told apart from a later one that was given the same
 * number: its id and when it started, as Chimera records
 * the session that wrote a recovery folder. A folder whose writer is still
 * running is another window's work in progress, not a crash's. */

#include <cstdint>
#include <filesystem>
#include <string>

namespace chimera::vm {

/* this process's id */
int64_t currentProcessId();

/* when the process with this id started, in the system's own units (clock
 * ticks since boot on Linux, a FILETIME on Windows), or -1 when no such
 * process is running */
int64_t processStarted(int64_t pid);

/* The text of a recovery folder's record (session.json), "" when there is
 * none. Its writer puts a new one in place by renaming it over the old one.
 * On Linux and macOS that is one step and a reader always finds one whole
 * record. On Windows a reader can be refused while the old file is being
 * replaced, and a record that is there but will not open looks the same as
 * no record: another window's work in progress would look like a crash's.
 * There, a record that is there but will not open is tried again for up to
 * about 50 ms; it is read once everywhere else. */
std::string readProcessRecord(const std::filesystem::path &file);

} // namespace chimera::vm
