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
 * no record. Whether a window still runs is told by its folder's name: a
 * window reads the record of its own folder only to see that it has one,
 * and the Cache Manager reads a record for the project it names and, for a
 * folder whose name does not say (one kept by a build before 2026-12-15),
 * for the window that wrote it. On Windows a record that is there but will
 * not open is tried again for up to about 50 ms; it is read once everywhere
 * else. */
std::string readProcessRecord(const std::filesystem::path &file);

/* Each window keeps its unsaved work against a crash in a folder of its own,
 * inside its project's recovery folder, named for the window's process and
 * when that process started: "<id>-<start>". This window's name. */
std::string ownWorkFolderName();

/* Whether the window a folder of that name belongs to is running, its
 * process id and start put in pid and started. False for a process that has
 * ended, and for a name that is not of that form (then pid is 0). A name
 * whose start is negative (a window that could not read its own start
 * time) is not of that form: whether its window runs cannot be told, so it
 * is never taken for an ended window's. */
bool workFolderWriterRunning(const std::string &name, int64_t &pid, int64_t &started);

} // namespace chimera::vm
