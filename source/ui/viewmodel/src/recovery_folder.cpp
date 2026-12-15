/* recovery_folder.cpp - the folder a window keeps its unsaved work in
 * against a crash (recovery_folder.hpp) */
#include "chimera/vm/recovery_folder.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <optional>
#include <string>

#include "chimera/vm/process_stamp.hpp"

namespace chimera::vm {

bool RecoveryFolder::readRecoveryRecord(const std::filesystem::path &dir, RecoveryRecord &r)
{
	const std::string text = readProcessRecord(dir / "session.json");
	json::Json j;
	std::string err;
	if (text.empty() || !json::parse(text, j, err) || j.kind != json::Json::Kind::Object) return false;
	/* read as written: a start time does not fit a double */
	auto whole = [](const json::Json *v, int64_t otherwise) -> int64_t {
		if (v == nullptr || v->kind != json::Json::Kind::Number) return otherwise;
		try
		{
			return static_cast<int64_t>(std::stoll(v->text));
		}
		catch (...)
		{
			return otherwise;
		}
	};
	r.processId = whole(j.find("processId"), 0);
	r.processStarted = whole(j.find("processStarted"), -1);
	r.lastWork = whole(j.find("lastWork"), 0);
	if (const json::Json *v = j.find("projectPath")) r.projectPath = v->text;
	return true;
}

/* Chimera's records for the markers and branches in the journal:
 * "M [[frame, keepsState, "message"], ...]" every
 * marker a person placed, "B {...}" one branch whole, "O [ids]" the
 * branches in order - the list is these */
json::Json RecoveryFolder::markersJson(const std::vector<Marker> &markers)
{
	json::Json a;
	a.kind = json::Json::Kind::Array;
	for (const Marker &m : markers)
	{
		json::Json one;
		one.kind = json::Json::Kind::Array;
		one.items = {json::Json::integer(m.frame), json::Json::boolean_(m.keepState), json::Json::string(m.text)};
		a.items.push_back(std::move(one));
	}
	return a;
}

std::string RecoveryFolder::markersRecord(const std::vector<Marker> &markers)
{
	return "M " + json::write(markersJson(markers));
}

/* a branch's id in the records: the window's own for it, or, for the
 * branches a project opened with until the window has given them theirs, its
 * place in that list */
std::string RecoveryFolder::recordIdOf(const SessionViewModel::Branch &b, size_t at)
{
	return b.id != 0 ? std::to_string(b.id) : "p" + std::to_string(at);
}

std::string RecoveryFolder::branchRecord(const SessionViewModel::Branch &b, const std::string &id)
{
	json::Json r;
	r.kind = json::Json::Kind::Object;
	r.members.emplace_back("id", json::Json::string(id));
	r.members.emplace_back("text", json::Json::string(b.name));
	r.members.emplace_back("frame", json::Json::integer(b.frame));
	r.members.emplace_back("time", json::Json::string(b.time));
	r.members.emplace_back("log", json::Json::string(b.text));
	r.members.emplace_back("markers", markersJson(b.markers));
	if (b.userdata) r.members.emplace_back("userdata", json::Json::string(*b.userdata));
	return "B " + json::write(r);
}

std::string RecoveryFolder::orderRecord(const std::vector<SessionViewModel::Branch> &branches)
{
	json::Json a;
	a.kind = json::Json::Kind::Array;
	for (size_t i = 0; i < branches.size(); i++) a.items.push_back(json::Json::string(recordIdOf(branches[i], i)));
	return "O " + json::write(a);
}

int64_t RecoveryFolder::wholeOf(const json::Json &v)
{
	if (v.kind != json::Json::Kind::Number) return 0;
	try
	{
		return static_cast<int64_t>(std::stoll(v.text));
	}
	catch (...)
	{
		return 0;
	}
}

/* the markers and branches a journal's records end on, written into the
 * project, as Chimera does: a journal with no
 * marker record, or no order record, leaves the project's own, and a record
 * that does not read ends the reading, as the engine's replay ends at a line
 * it cannot read */
void RecoveryFolder::applyMarkRecords(ce_project *p, const ce_movie_log *log)
{
	std::optional<json::Json> markers, order;
	std::map<std::string, json::Json> branches;
	const int64_t n = ce_movie_log_journal_note_count(log);
	for (int64_t i = 0; i < n; i++)
	{
		const char *note = ce_movie_log_journal_note_at(log, i);
		if (note == nullptr || note[0] == '\0' || note[1] != ' ') continue;
		json::Json j;
		std::string err;
		if (!json::parse(note + 2, j, err)) break;
		if (note[0] == 'M' && j.kind == json::Json::Kind::Array) markers = std::move(j);
		else if (note[0] == 'O' && j.kind == json::Json::Kind::Array) order = std::move(j);
		else if (note[0] == 'B' && j.kind == json::Json::Kind::Object)
		{
			const json::Json *id = j.find("id");
			if (id != nullptr && id->kind == json::Json::Kind::String) branches[id->text] = std::move(j);
		}
	}
	auto marker = [](const json::Json &m, auto add) {
		if (m.kind == json::Json::Kind::Array && m.items.size() >= 3) add(wholeOf(m.items[0]), m.items[2].text, m.items[1].boolean);
	};
	if (markers)
	{
		for (int32_t i = ce_project_marker_count(p) - 1; i >= 0; i--) ce_project_marker_remove(p, i);
		for (const json::Json &m : markers->items)
			marker(m, [p](int64_t frame, const std::string &text, bool keep) { ce_project_marker_add(p, frame, text.c_str(), keep ? 1 : 0); });
	}
	if (!order) return;
	for (int32_t i = ce_project_branch_count(p) - 1; i >= 0; i--) ce_project_branch_remove(p, i);
	for (const json::Json &id : order->items)
	{
		const auto it = branches.find(id.text);
		if (it == branches.end()) continue;
		const json::Json &b = it->second;
		auto text = [&b](const char *name) {
			const json::Json *v = b.find(name);
			return v != nullptr ? v->text : std::string();
		};
		const json::Json *frame = b.find("frame");
		const std::string movie = text("log");
		ce_project_branch_add(p, text("text").c_str(), frame != nullptr ? wholeOf(*frame) : 0, text("time").c_str(), movie.data(), movie.size());
		const int32_t at = ce_project_branch_count(p) - 1;
		if (const json::Json *u = b.find("userdata"); u != nullptr && u->kind == json::Json::Kind::String)
			ce_project_branch_set_userdata(p, at, u->text.c_str());
		if (const json::Json *ms = b.find("markers"); ms != nullptr && ms->kind == json::Json::Kind::Array)
			for (const json::Json &m : ms->items)
				marker(m, [p, at](int64_t f, const std::string &t, bool keep) { ce_project_branch_marker_add(p, at, f, t.c_str(), keep ? 1 : 0); });
	}
}

void RecoveryFolder::writeRecoveryRecord(const std::filesystem::path &dir, const std::string &projectPath)
{
	json::Json r;
	r.kind = json::Json::Kind::Object;
	r.members.emplace_back("processId", json::Json::integer(currentProcessId()));
	r.members.emplace_back("processStarted", json::Json::integer(processStarted(currentProcessId())));
	r.members.emplace_back("projectPath", json::Json::string(projectPath));
	r.members.emplace_back("lastWork", json::Json::integer(static_cast<int64_t>(std::time(nullptr))));
	/* written beside, then put in place, as the snapshot is: a crash (or a
	 * copy) while it is written finds the last whole one, never an empty one */
	const std::filesystem::path fresh = dir / "session.json.new";
	{
		std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
		out << json::write(r);
		if (!out) return;
	}
	std::error_code ec;
	std::filesystem::rename(fresh, dir / "session.json", ec);
}

/* when a file was last written, as the clock here reads it; 0 when it is not there */
int64_t RecoveryFolder::writtenAt(const std::filesystem::path &file)
{
	std::error_code ec;
	const auto t = std::filesystem::last_write_time(file, ec);
	if (ec) return 0;
	/* the file clock's reading as the system clock's, by the two clocks' difference now
	 * (std::chrono::clock_cast, which Apple's C++ library does not have) */
	const auto sinceThen = std::chrono::file_clock::now() - t;
	return static_cast<int64_t>(std::chrono::system_clock::to_time_t(
		std::chrono::time_point_cast<std::chrono::system_clock::duration>(std::chrono::system_clock::now() - sinceThen)));
}

/* a movie as the engine writes it, so that two texts of one movie compare equal */
std::string RecoveryFolder::movieAsWritten(const char *text, uint64_t len)
{
	if (text == nullptr) return {};
	ce_movie_log *log = ce_movie_log_new();
	std::string out(text, static_cast<size_t>(len));
	uint64_t n = 0;
	if (ce_movie_log_parse(log, text, len) == 0)
		if (const char *written = ce_movie_log_serialize(log, 0, &n)) out.assign(written, static_cast<size_t>(n));
	ce_movie_log_free(log);
	return out;
}

/* whether two projects hold the same work a person entered: the movie, the
 * markers, and the branches with their movies and markers */
bool RecoveryFolder::sameWork(const ce_project *a, const ce_project *b)
{
	uint64_t la = 0, lb = 0;
	const char *ta = ce_project_log_text(a, &la), *tb = ce_project_log_text(b, &lb);
	if (movieAsWritten(ta, la) != movieAsWritten(tb, lb)) return false;
	auto text = [](const char *t) { return std::string(t != nullptr ? t : ""); };
	if (ce_project_marker_count(a) != ce_project_marker_count(b)) return false;
	for (int32_t i = 0; i < ce_project_marker_count(a); i++)
		if (ce_project_marker_frame(a, i) != ce_project_marker_frame(b, i) || text(ce_project_marker_text(a, i)) != text(ce_project_marker_text(b, i)) ||
			ce_project_marker_keep_state(a, i) != ce_project_marker_keep_state(b, i))
			return false;
	if (ce_project_branch_count(a) != ce_project_branch_count(b)) return false;
	for (int32_t i = 0; i < ce_project_branch_count(a); i++)
	{
		ta = ce_project_branch_log_text(a, i, &la);
		tb = ce_project_branch_log_text(b, i, &lb);
		if (text(ce_project_branch_name(a, i)) != text(ce_project_branch_name(b, i)) ||
			ce_project_branch_frame(a, i) != ce_project_branch_frame(b, i) || movieAsWritten(ta, la) != movieAsWritten(tb, lb) ||
			text(ce_project_branch_userdata(a, i)) != text(ce_project_branch_userdata(b, i)) ||
			ce_project_branch_marker_count(a, i) != ce_project_branch_marker_count(b, i))
			return false;
		for (int32_t m = 0; m < ce_project_branch_marker_count(a, i); m++)
			if (ce_project_branch_marker_frame(a, i, m) != ce_project_branch_marker_frame(b, i, m) ||
				text(ce_project_branch_marker_text(a, i, m)) != text(ce_project_branch_marker_text(b, i, m)) ||
				ce_project_branch_marker_keep_state(a, i, m) != ce_project_branch_marker_keep_state(b, i, m))
				return false;
	}
	return true;
}

} // namespace chimera::vm
