#pragma once
/* Finding the firmware a machine needs, as Chimera always has: which of a
 * package's declared files a project calls for is the engine's to say
 * (ce_firmware_evaluate); each is then looked for in the firmware folder - by
 * its hash when one is pinned (the project's pin first, else the package's),
 * which is the only thing that counts then; without a hash by the name the
 * package gives it, and failing that by the one file whose size and name the
 * package's hints point at - never one of several (chimera issue 349). */

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "chimera/vm/json.hpp"

namespace chimera::vm {

struct FirmwareFile
{
	std::string path, name;
	int64_t size = 0;
	/* hashed only when a hash is asked of it (a firmware folder can hold
	 * gigabytes, and a file the wrong size is never asked) */
	mutable std::string sha1;
	const std::string &hash() const;
};

/* The size from which a file's hash is read away from the window (issue 611):
 * under it, the read is a blink. */
constexpr int64_t kLargeFile = 16ll << 20;

/* While one of these lives on a thread, FirmwareFile::hash() does not read a
 * file of kLargeFile or more whose hash is not yet known: it notes the path
 * (paths()) and answers a text beginning "?" that matches nothing, and
 * neededFirmware() leaves a file it could only answer so out. The caller reads
 * the noted files away from the window and asks again when they are known. */
class DeferLargeHashes
{
public:
	DeferLargeHashes();
	~DeferLargeHashes();
	DeferLargeHashes(const DeferLargeHashes &) = delete;
	DeferLargeHashes &operator=(const DeferLargeHashes &) = delete;
	const std::vector<std::string> &paths() const { return paths_; }
	void note(const std::string &path) { paths_.push_back(path); }

private:
	std::vector<std::string> paths_;
	DeferLargeHashes *outer_;
};

/* every file in these folders (and below, unless recurse is false), names
 * and sizes, nothing read, at most `most` of them; a path that is a file is
 * that file */
std::vector<FirmwareFile> indexFirmware(const std::vector<std::string> &folders, bool recurse = true, size_t most = SIZE_MAX);

/* the hashes a declared entry accepts, upper case: its "sha1" first, then
 * each of its "sha1s", the other dumps of the same file (a ROM some dumpers
 * write with a gap filled and others without, so its files hash differently).
 * An item of "sha1s" is a hash, or {"sha1", "label"}: a known dump with its
 * name. Empty when the entry pins no hash. */
std::vector<std::string> acceptedSha1s(const json::Json &decl);
/* whether a file of this hash is one the entry accepts; false when it pins none */
bool acceptsSha1(const json::Json &decl, const std::string &sha1);
/* whether the entry says "acceptAny": its hashes are the known good dumps, and
 * any other file of its size is taken as the person's own (2026-12-04) */
bool acceptsAnyFile(const json::Json &decl);
/* the name of the known dump this hash is, for an entry that names its
 * dumps: a labelled item of "sha1s", or "sha1" with the entry's "label" when
 * the entry says "acceptAny" (the label of an entry without it names the
 * release the entry stands for, and is shown as that). "" otherwise. */
std::string knownDumpLabel(const json::Json &decl, const std::string &sha1);

/* What a file is to a declared entry, by its hash and its size, in every
 * place a person gives one: New Project, a file remembered for the core, a
 * file located when a project opens. */
enum class FirmwareTake
{
	Known,     /* one of the dumps the entry names */
	Unpinned,  /* the entry pins no hash, so any file is the one */
	Own,       /* another file, taken as the person's own and pinned by its
	              hash: a game core's, or one of the size of an entry that
	              says "acceptAny" */
	WrongSize, /* another file, for an entry that says "acceptAny", that is not its size */
	Refused,   /* another file, for an entry that names exact files only */
};
FirmwareTake takeFirmware(const json::Json &decl, const std::string &sha1, int64_t size, bool gameCore);

/* the file that answers one declared entry, or nullptr; `how` says by what.
 * A declared size rules out every file of another size before any is read. */
const FirmwareFile *findFirmware(const json::Json &decl, const std::string &pinnedSha1,
	const std::vector<FirmwareFile> &index, std::string &how);
/* the different files a declaration's size and name hints point at (one dump
 * in two places is one), for one that pins no hash: two or more, and the
 * person chooses (issue 349) */
std::vector<const FirmwareFile *> hintCandidates(const json::Json &decl, const std::vector<FirmwareFile> &index);

struct FirmwareNeed
{
	std::string id, display;
	/* which entry of the package's "firmware" array this is: entries may
	 * share an id and differ in when they are needed (one dump per version
	 * of a program a setting picks) */
	size_t declIndex = 0;
	/* the file found, empty when none, and its hash */
	std::string path, how, sha1;
	/* false: the package says the core starts without it ("required":
	 * false, an optional file), so none found is no reason to refuse; the
	 * engine's answer (ce_firmware_evaluate) */
	bool required = true;
};

/* Whether each entry of a package's "firmware" array is required when it
 * applies, by the engine's rule (ce_firmware_evaluate): false for an entry
 * that says "required": false, which the core starts without. For the
 * Firmware window, which lists every entry whatever its condition. */
std::vector<bool> firmwareRequired(const json::Json &firmwareDecl);

/* What a machine with this package, these game files and these settings
 * needs, each with the file found for it. firmwareDecl: the package's
 * "firmware" array; settingsDecl its "settings" array (their defaults fill
 * what `settings` leaves out); pins: a project's "firmware" array of
 * {"id", "sha1"}, or empty. config: the package's waterbox.config as the
 * engine reads it (not translated: ce_package_entry); when given, the
 * settings `settings` leaves out are the ones the engine starts the machine
 * with (its machine's own defaults: ce_package_settings), a package setting
 * that does not apply to the machine is not there at all, and settingsDecl
 * fills only a game's own declarations. */
std::vector<FirmwareNeed> neededFirmware(const json::Json &firmwareDecl, const json::Json &settingsDecl,
	const std::string &slotsJson, const json::Json &settings, const json::Json &pins,
	const std::vector<FirmwareFile> &index, const json::Json *config = nullptr);

} // namespace chimera::vm
