/* state_format.hpp - one number for the shape of a machine state, and the
 * layout that number stands for.
 *
 * Issue #115, split out of #111: a savestate problem there turned out to be a
 * frontend and a core from different weeks. The state layout genuinely changed
 * three times in the week of 2026-09-14 - the memory filesystem, the sandbox's
 * delta format, and greenzone packing - and nothing in a state said so. What a
 * person saw was "core stopped", or a state that loaded into nonsense, or a
 * corrupt-file error naming a file that was not corrupt.
 *
 * So every state this engine writes carries CE_STATE_FORMAT, and every state it
 * reads is checked against it BEFORE a byte reaches the machine. The number is
 * the exact answer; the build-date comparison next to it (ce_version_skew) is a
 * guess for humans.
 *
 * THE RULE: bump kStateFormat whenever ANYTHING in kStateLayout changes - this
 * engine's own framing, the greenzone history's, or the sandbox's. Forgetting is
 * meant to be hard: test_state_format hashes kStateLayout and compares it with
 * kStateLayoutDigest, so a layout change that leaves the number alone fails the
 * engine gate. The magic strings below are the ones the writers actually write
 * (they are defined here and used there), so renaming one moves the digest on
 * its own; the field orders are spelled out in prose, which a layout change has
 * to be honest enough to edit.
 *
 * What the number does NOT catch: a sandbox change that alters the bytes without
 * renaming any of its magics. miniBox's layout is miniBox's, and the engine
 * cannot hash what it never sees. That case is a hand bump, and it is exactly
 * why the date heuristic exists beside this.
 */
#ifndef CHIMERA_STATE_FORMAT_HPP
#define CHIMERA_STATE_FORMAT_HPP

#include <cstdint>
#include <string>
#include <vector>

/* ---- the magics, defined once, written by the writers, hashed by the test ---- */

/* A state kept in a file (ce_session_state_save_file): a TAStudio branch's
 * state, and anything else too big to hand across in one buffer. */
#define CE_STATE_FILE_MAGIC "CESTATE2"
/* The same file before it carried a format number, which is format 1. No
 * longer read: such a file is refused by this name (format 3). */
#define CE_STATE_FILE_MAGIC_V1 "CESTATE1"

/* The greenzone history (state_history.cpp). */
#define CE_HISTORY_MAGIC "ChimeraHistory5"

/* The sandbox's own framing, which the engine passes through and never parses.
 * Listed so that renaming one of them moves this engine's layout digest: a
 * miniBox that renames its format has changed it. */
#define CE_SANDBOX_SAVE_MAGIC "ActivatedWaterboxHost_v1"
#define CE_SANDBOX_DELTA_MAGIC "MiniBoxHostDelta_v1"
#define CE_SANDBOX_BLOCK_DELTA_MAGIC "MiniBoxDelta1"
#define CE_SANDBOX_BLOCK_MAGIC "ActivatedMemoryBlock"
/* records inside the sandbox's state that its reader takes as optional */
#define CE_SANDBOX_FPU_MAGIC "GuestFpuState1"
#define CE_SANDBOX_FILES_MAGIC "OpenFileTable1"

namespace chimera
{

/* The shape of a machine state as THIS build writes and reads it.
 *
 * 1: the first numbered format. Everything written before this existed is
 *    counted as a 1, because 1 is what the layout was on the day the number
 *    arrived.
 * 2: the sandbox's state holds the core's floating-point control words
 *    (GuestFpuState1, before the thread set) and its open files and random
 *    stream (OpenFileTable1, after it): miniBox 1c10a81 and c0c2ebc,
 *    2026-10-18. A build before them cannot read either and, seeing format 2,
 *    refuses the file by its number before it touches the machine; this build
 *    reads format 1 still, the records being optional to its reader.
 * 3: nothing in a state changed. Format 1 is no longer read, which reaches
 *    every state written before 2026-10-18: one from before states carried a
 *    number ("CESTATE1", written before 2026-09-20) is refused by that name,
 *    and one that says "CESTATE2" and then the number 1 (written from
 *    2026-09-20 to 2026-10-18) by that number. A branch whose state it is
 *    replays from the movie instead. The history files "ChimeraHistory3" and
 *    "ChimeraHistory4" are no longer read either: they are dropped as a
 *    history of a version no longer read is, and rebuilt by playing. This
 *    applies the rule of 2026-10-28, no code for old formats (user-decided,
 *    2026-12-15: the recommended answer, accepted with the others). A build
 *    before this refuses
 *    format 3's states by their number. And a saved history keeps, after its
 *    stretches, the states of pinned frames (markers) kept beside the history
 *    (user-decided, 2026-12-15); a history saved under format 2 ends after its
 *    stretches, and is read as keeping none. */
constexpr uint32_t kStateFormat = 3;

/* The oldest format this build still reads. A change that only adds to a state,
 * which the new reader takes as optional, raises kStateFormat and leaves this
 * where it was; a change the new reader cannot take raises both. */
constexpr uint32_t kOldestReadableStateFormat = 2;

/* Two builds far enough apart that their pairing is worth a word. The states in
 * #111 came from builds a week apart; a fortnight is loose enough not to nag at
 * somebody who updates one side on a Friday and the other on a Monday. */
constexpr int kVersionSkewDays = 14;

/* Everything kStateFormat stands for. The test hashes this. */
constexpr char kStateLayout[] =
	"chimera state layout\n"
	"state file: \"" CE_STATE_FILE_MAGIC "\" u32 format, u32 writerLen, writer,"
	" u8 compressed, u32 tagLen, tag, then the machine (zstd when compressed) to EOF\n"
	"state file, refused by name: \"" CE_STATE_FILE_MAGIC_V1 "\", format 1, from before states"
	" carried a number\n"
	"history: \"" CE_HISTORY_MAGIC "\" u64 idLen, id, u64 segCount,"
	" per segment u64 anchorFrame, body, u64 noteLen, note, u64 linkCount,"
	" per link u64 endFrame, u64 noteLen, note, body;"
	" body = u64 rawLen, u64 heldLen, bytes (held < raw means a zstd frame);"
	" then u64 keptCount, per kept state u64 frame (ascending), body, u64 noteLen, note,"
	" absent in a history of format 2\n"
	"history id: <caller's machine id>@<32-byte machine hash, lowercase hex>#f<format>;"
	" a history of any readable format is read\n"
	"readable formats: oldest to current, each named by its number\n"
	"history note cap: 4096 bytes\n"
	"sandbox framing (miniBox's, passed through): \"" CE_SANDBOX_SAVE_MAGIC "\","
	" \"" CE_SANDBOX_DELTA_MAGIC "\", \"" CE_SANDBOX_BLOCK_DELTA_MAGIC "\","
	" \"" CE_SANDBOX_BLOCK_MAGIC "\"; inside it, read as optional:"
	" \"" CE_SANDBOX_FPU_MAGIC "\" before the thread set, \"" CE_SANDBOX_FILES_MAGIC "\" after it\n";

/* SHA1 of kStateLayout, recorded the last time kStateFormat was set. When the
 * engine gate says this no longer matches, the layout moved: bump kStateFormat
 * and paste the digest the test printed. */
constexpr char kStateLayoutDigest[] = "CF8B67818080633A2209BC22F0F18A79CD4A1779";

/* ---- the state file's header ---- */

struct StateFileHeader
{
	uint32_t format = kStateFormat;
	std::string writer;    /* the build that wrote it; "" when it did not say */
	bool compressed = false;
	std::vector<uint8_t> tag;
	size_t length = 0;     /* bytes of file the header occupies */
};

/* Appends a header for `h` to `out`. */
void writeStateFileHeader(const StateFileHeader &h, std::vector<uint8_t> &out);

/* Reads one out of `data`. Returns
 *   0 read, and this build can load what follows;
 *   1 a state file, but of another format - `why` names both numbers and the
 *     build that wrote it, and nothing may be fed to a machine;
 *   2 not a state file at all (or cut short) - `why` says so.
 * A short read is 2, never 1: a file that is not one cannot disagree about its
 * format. */
int readStateFileHeader(const uint8_t *data, size_t len, StateFileHeader &h, std::string &why);

/* The build that wrote a state this engine writes. The engine and the frontend
 * come out of one repository at one commit, so naming the engine's commit names
 * the frontend that wrote it too. */
const char *stateWriterId();

/* The greenzone history's id for a format (this build's by default): a history
 * written under a format this build cannot read is another machine's as far
 * as a load is concerned. */
std::string historyFormatSuffix(uint32_t format = kStateFormat);

/* "Chimera was built on X, the core on Y, and that is N days apart" - or "" when
 * they are close enough, or when either side does not say. Dates are
 * YYYY-MM-DD; anything else is "does not say". */
std::string versionSkewMessage(
	const std::string &frontendDate, const std::string &frontendBuild,
	const std::string &coreDate, const std::string &coreBuild, const std::string &coreName);

} // namespace chimera

#endif
