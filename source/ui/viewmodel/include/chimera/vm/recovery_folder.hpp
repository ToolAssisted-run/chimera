#pragma once
/* recovery_folder.hpp - the folder a window keeps its unsaved work in
 * against a crash (docs/project.md, "Recovery"): its record, the records its
 * journal carries for the markers and branches beside the engine's movie,
 * and whether a project already holds the work it keeps.
 *
 * It stays in the window, not in the engine (user-decided, 2026-12-15: the
 * recommended answer, accepted with the others): the crash copy is the
 * window's by the design of 2026-09-13, and chimera-run and the windowless
 * MCP server keep none. No engine function is added for it. */

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "chimera/engine.h"
#include "chimera/vm/json.hpp"
#include "chimera/vm/session_vm.hpp"

namespace chimera::vm {

class RecoveryFolder
{
public:
	/* who wrote a recovery folder: enough to tell a crash from another window
	 * that has the project open now */
	struct RecoveryRecord
	{
		int64_t processId = 0, processStarted = -1, lastWork = 0;
		std::string projectPath;
	};
	static bool readRecoveryRecord(const std::filesystem::path &dir, RecoveryRecord &r);
	static void writeRecoveryRecord(const std::filesystem::path &dir, const std::string &projectPath);
	/* the journal's records: "M" the markers, "B" one branch, "O" the order */
	static std::string markersRecord(const std::vector<Marker> &markers);
	static std::string recordIdOf(const SessionViewModel::Branch &b, size_t at);
	static std::string branchRecord(const SessionViewModel::Branch &b, const std::string &id);
	static std::string orderRecord(const std::vector<SessionViewModel::Branch> &branches);
	static void applyMarkRecords(ce_project *p, const ce_movie_log *log);
	static int64_t writtenAt(const std::filesystem::path &file);
	static bool sameWork(const ce_project *a, const ce_project *b);

private:
	static json::Json markersJson(const std::vector<Marker> &markers);
	static int64_t wholeOf(const json::Json &v);
	static std::string movieAsWritten(const char *text, uint64_t len);
};

} // namespace chimera::vm
