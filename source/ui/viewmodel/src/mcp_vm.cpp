#include "chimera/vm/mcp_vm.hpp"
#include "chimera/vm/lua_bridge.hpp"
#include "chimera/vm/tr.hpp"

#include <algorithm>
#include <iterator>
#include <cctype>
#include <chrono>
#include <ctime>
#include <fstream>
#include <filesystem>

#include "chimera/engine.h"

namespace chimera::vm {

using json::Json;

namespace {
/* the most frames one call may write, which keeps a slip of the agent's small */
constexpr int64_t kMostFrames = 100000;

Json object() { Json j; j.kind = Json::Kind::Object; return j; }
void add(Json &o, const char *name, Json v) { o.members.emplace_back(name, std::move(v)); }

/* a whole-number argument in [low, high]; the fallback when it is left out and one is given */
bool number(const Json &arguments, const char *name, int64_t low, int64_t high, const int64_t *fallback, int64_t &value)
{
	value = fallback != nullptr ? *fallback : 0;
	const Json *token = arguments.find(name);
	if (token == nullptr || token->kind == Json::Kind::Null) return fallback != nullptr;
	if (token->kind != Json::Kind::Number || token->text.find_first_of(".eE") != std::string::npos) return false;
	char *end = nullptr;
	const long long asked = std::strtoll(token->text.c_str(), &end, 10);
	if (end == token->text.c_str() || asked < low || asked > high) return false;
	value = asked;
	return true;
}

/* a path the agent gave, in UTF-8 */
std::filesystem::path pathOf(const std::string &text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }

std::string textOf(const Json &arguments, const char *name)
{
	const Json *t = arguments.find(name);
	return t != nullptr && t->kind == Json::Kind::String ? t->text : std::string();
}

bool flagOf(const Json &arguments, const char *name)
{
	const Json *t = arguments.find(name);
	return t != nullptr && t->kind == Json::Kind::Bool && t->boolean;
}

std::string localNow(const char *format)
{
	const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
	std::tm local{};
#ifdef _WIN32
	localtime_s(&local, &t);
#else
	localtime_r(&t, &local);
#endif
	char buf[40];
	std::strftime(buf, sizeof buf, format, &local);
	return buf;
}
} // namespace

McpViewModel::McpViewModel(Dispatcher &dispatcher, SessionViewModel &session, PianoRollViewModel &roll, BranchesViewModel &branches)
	: ViewModel("mcp", dispatcher), session_(session), roll_(roll), branches_(branches)
{
	expose("state", "the server: \"stopped\", \"waiting\" (no agent connected) or \"connected\"", state);
	expose("stateText", "what the window says the server is doing", stateText);
	expose("allowChanges", "the agent may make changes (edit input, move the playback position, write memory); remembered, "
		"applied every time the server is started", allowChanges, true);
	expose("allowedNow", "what the tick box shows: started, what the engine allows; stopped, what the next start applies", allowedNow);
	expose("started", "the server is started", started);
	expose("setupCommand", "the command that sets an agent up (Claude Code's)", setupCommand);
	expose("log", "what happened, one line a call", log);
	expose("note", "the line under the log", note, true);
	expose("toolsOff", "the tools the agent may not use (issue 732), by name, separated by commas: not listed to the agent, "
		"and refused; remembered, applied at once", toolsOff, true);
	expose("toolsText", "how many of the tools the agent may use", toolsText);
	rows("tools", "the tools to tick: a row a group, then one each of its tools; kind (group or tool), name (the group's id "
		"or the tool's), label, changes (refused unless changes are allowed), on, partly (a group some of whose tools are on)",
		toolRows_);
	command("setTool", "turns a tool on or off for the agent", {"name", "on"}, [this](const Args &a, std::string &error) -> Value {
		std::string name;
		bool on = true;
		if (!arg(a, 0, name, error) || !arg(a, 1, on, error)) return {};
		turn({name}, on);
		return {};
	});
	command("setGroup", "turns every tool of a group on or off for the agent", {"group", "on"},
		[this](const Args &a, std::string &error) -> Value {
			std::string group;
			bool on = true;
			if (!arg(a, 0, group, error) || !arg(a, 1, on, error)) return {};
			std::vector<std::string> names;
			bool inGroup = false;
			for (const ToolRow &r : tools_)
			{
				if (r.kind == "group") inGroup = r.name == group;
				else if (inGroup) names.push_back(r.name);
			}
			/* a group there is none of turns nothing */
			if (!names.empty()) turn(names, on);
			return {};
		});
	command("setAll", "turns every tool on or off for the agent", {"on"}, [this](const Args &a, std::string &error) -> Value {
		bool on = true;
		if (!arg(a, 0, on, error)) return {};
		std::vector<std::string> names;
		for (const ToolRow &r : tools_)
			if (r.kind == "tool") names.push_back(r.name);
		turn(names, on);
		return {};
	});
	command("toggle", "starts the server when it is stopped, stops it when it is started", {}, [this](const Args &, std::string &) -> Value {
		startError_.clear();
		if (ce_mcp_state() == CE_MCP_STOPPED)
		{
			const char *error = nullptr;
			if (ce_mcp_start(&error) != 1) startError_ = error != nullptr ? error : tr("common.no_reason");
			else
			{
				ce_mcp_allow_changes(allowChanges.get() ? 1 : 0);
				session_.mcpServing(true);
			}
		}
		else
		{
			ce_mcp_stop();
			session_.mcpServing(false);
			/* what the agent drew and held goes with the server (issues 731, 876) */
			agentKept_.clear();
			agentFrame_.clear();
			showAgentShapes();
			if (hostInput != nullptr) hostInput->clearAgentInput();
		}
		refresh();
		return {};
	});
	command("startForRun", "--mcp-server: started as by the button, for a run nobody clicks in; with --mcp-allow-changes "
		"the agent may make changes for this run, not remembered", {"changes"}, [this](const Args &a, std::string &error) -> Value {
		bool changes = false;
		if (!arg(a, 0, changes, error)) return {};
		const char *why = nullptr;
		if (ce_mcp_start(&why) != 1)
		{
			error = why != nullptr ? why : tr("mcp.not_started");
			return {};
		}
		ce_mcp_allow_changes(allowChanges.get() || changes ? 1 : 0);
		session_.mcpServing(true);
		refresh();
		return std::string(ce_mcp_endpoint() != nullptr ? ce_mcp_endpoint() : "");
	});
	command("refresh", "brings the window up to date with the engine: the state, the tick box, new log lines", {},
		[this](const Args &, std::string &) -> Value {
			refresh();
			return {};
		});
	command("saveLog", "writes the log as shown to a file", {"path"}, [this](const Args &a, std::string &error) -> Value {
		std::string path;
		if (!arg(a, 0, path, error)) return {};
		std::ofstream out(path, std::ios::binary);
		out << log.get();
		note.set(out ? tr("mcp.log_saved", {std::filesystem::path(path).filename().string()}) : tr("mcp.log_not_saved", {path}));
		return {};
	});
	/* the person's choice, remembered for every later start; started, it applies at once */
	allowWatch_ = allowChanges.changed.connect([this] {
		if (ce_mcp_state() != CE_MCP_STOPPED) ce_mcp_allow_changes(allowChanges.get() ? 1 : 0);
		refresh();
	});
	/* the person's choice, remembered; it applies at once, started or not (issue 732) */
	toolsWatch_ = toolsOff.changed.connect([this] { readTools(); });
	session_.setMcpHost([this](uint64_t id, std::string tool, std::string arguments) { host(id, tool, arguments); });
	/* what the agent drew for one frame goes when the machine is on another, as a script's does */
	agentFrameWatch_ = session_.frame.changed.connect([this] {
		if (agentFrame_.empty() || session_.frame.get() == agentFrameAt_) return;
		agentFrame_.clear();
		showAgentShapes();
	});
	readTools();
	refresh();
}

namespace {
/* the areas the tools are grouped by in the window, in its order, and the
 * names it gives them; a group the engine names that is not here is shown
 * with the last */
struct ToolGroup
{
	const char *id, *key;
};
const ToolGroup kToolGroups[] = {
	{"status", "mcp.group_status"}, {"movie", "mcp.group_movie"}, {"branches", "mcp.group_branches"},
	{"memory", "mcp.group_memory"}, {"search", "mcp.group_search"}, {"lua", "mcp.group_lua"},
	{"projects", "mcp.group_projects"}, {"other", "mcp.group_other"},
};
} // namespace

std::set<std::string> McpViewModel::offNow() const
{
	std::set<std::string> off;
	const std::string &list = toolsOff.get();
	for (size_t at = 0; at <= list.size();)
	{
		size_t end = list.find(',', at);
		if (end == std::string::npos) end = list.size();
		std::string name = list.substr(at, end - at);
		name.erase(0, name.find_first_not_of(" \t"));
		name.erase(name.find_last_not_of(" \t") + 1);
		if (!name.empty()) off.insert(name);
		at = end + 1;
	}
	return off;
}

void McpViewModel::turn(const std::vector<std::string> &names, bool on)
{
	std::set<std::string> off = offNow();
	for (const std::string &name : names)
	{
		if (on) off.erase(name);
		else off.insert(name);
	}
	std::string list;
	for (const std::string &name : off) list += (list.empty() ? "" : ",") + name;
	toolsOff.set(list);
}

void McpViewModel::readTools()
{
	ce_mcp_tools_off(toolsOff.get().c_str());
	Json list;
	std::string error;
	if (!json::parse(ce_mcp_tools(), list, error)) list = Json{};
	const int64_t before = static_cast<int64_t>(tools_.size());
	tools_.clear();
	size_t on = 0, all = 0;
	for (const ToolGroup &g : kToolGroups)
	{
		const bool last = &g == &kToolGroups[std::size(kToolGroups) - 1];
		const size_t header = tools_.size();
		size_t groupOn = 0, groupAll = 0;
		for (const Json &t : list.items)
		{
			const std::string group = textOf(t, "group");
			bool known = false;
			for (const ToolGroup &k : kToolGroups) known = known || group == k.id;
			if (group != g.id && !(last && !known)) continue;
			if (groupAll == 0) tools_.push_back({"group", g.id, tr(g.key)});
			ToolRow row{"tool", textOf(t, "name"), textOf(t, "name")};
			row.changes = flagOf(t, "changes");
			row.on = flagOf(t, "on");
			groupAll++;
			if (row.on) groupOn++;
			tools_.push_back(std::move(row));
		}
		if (groupAll == 0) continue;
		tools_[header].on = groupOn == groupAll;
		tools_[header].partly = groupOn > 0 && groupOn < groupAll;
		on += groupOn;
		all += groupAll;
	}
	toolsOn_ = on;
	toolsAll_ = all;
	toolsText.set(tr("mcp.tools_allowed", {std::to_string(on), std::to_string(all)}));
	toolRows_.refreshed(before);
}

void McpViewModel::relabelTools()
{
	/* the language may have been changed since (Customize) */
	toolsText.set(tr("mcp.tools_allowed", {std::to_string(toolsOn_), std::to_string(toolsAll_)}));
	bool changed = false;
	for (ToolRow &r : tools_)
	{
		if (r.kind != "group") continue;
		for (const ToolGroup &g : kToolGroups)
		{
			if (r.name != g.id) continue;
			std::string label = tr(g.key);
			if (label != r.label) r.label = std::move(label), changed = true;
		}
	}
	if (changed) toolRows_.refreshed(static_cast<int64_t>(tools_.size()));
}

std::string McpViewModel::ToolRows::columnName(int32_t column) const
{
	static const char *const names[] = {"kind", "name", "label", "changes", "on", "partly"};
	return column >= 0 && column < 6 ? names[column] : "";
}

Value McpViewModel::ToolRows::cell(int64_t row, int32_t column) const
{
	if (row < 0 || row >= rowCount()) return {};
	const ToolRow &r = vm_.tools_[static_cast<size_t>(row)];
	switch (column)
	{
	case 0: return r.kind;
	case 1: return r.name;
	case 2: return r.label;
	case 3: return r.changes;
	case 4: return r.on;
	case 5: return r.partly;
	default: return {};
	}
}

void McpViewModel::refresh()
{
	const int32_t s = ce_mcp_state();
	if (wasConnected_ && s != CE_MCP_CONNECTED && hostInput != nullptr) hostInput->clearAgentInput();
	wasConnected_ = s == CE_MCP_CONNECTED;
	const char *client = ce_mcp_client();
	state.set(s == CE_MCP_CONNECTED ? "connected" : s == CE_MCP_WAITING ? "waiting" : "stopped");
	/* the connected chimera-mcp's place and build, and whether it is this Chimera's (issue 571) */
	const std::string build = s == CE_MCP_CONNECTED ? ce_mcp_client_build() : "";
	const std::string program = s == CE_MCP_CONNECTED ? ce_mcp_client_program() : "";
	const std::string named = client != nullptr ? client : "";
	stateText.set(s == CE_MCP_CONNECTED && !program.empty()
			? tr(ce_mcp_client_same_build() != 0 ? "mcp.connected_build" : "mcp.connected_other_build", {named, program, build})
		: s == CE_MCP_CONNECTED ? tr("mcp.connected", {named})
		: s == CE_MCP_WAITING ? tr("mcp.waiting")
		: startError_.empty() ? tr("mcp.stopped") : tr("mcp.start_failed", {startError_}));
	started.set(s != CE_MCP_STOPPED);
	relabelTools();
	allowedNow.set(s != CE_MCP_STOPPED ? ce_mcp_changes_allowed() != 0 : allowChanges.get());
	const uint64_t total = ce_mcp_log_total();
	if (total == logRead_) return;
	for (uint64_t i = logRead_; i < total; i++)
	{
		const char *line = ce_mcp_log_line(i);
		/* a line the engine no longer keeps (more than 5000 since the last look) */
		if (line == nullptr || *line == '\0') continue;
		lines_.emplace_back(line);
	}
	logRead_ = total;
	while (lines_.size() > 5000) lines_.pop_front();
	std::string text;
	for (const std::string &l : lines_) text += l + "\n";
	log.set(text);
}

RowModel *McpViewModel::rowsOf(ViewModel &vm, const std::string &name)
{
	for (const auto &r : vm.rowLists())
		if (r.name == name) return r.model;
	return nullptr;
}

void McpViewModel::createProject(uint64_t id, const Json &arguments)
{
	auto refuse = [this, id](const std::string &why) { session_.mcpAnswer(id, why, true); };
	if (newProject == nullptr) return refuse("Chimera's main window cannot be asked.");
	std::string core = textOf(arguments, "core");
	while (!core.empty() && std::isspace(static_cast<unsigned char>(core.back()))) core.pop_back();
	while (!core.empty() && std::isspace(static_cast<unsigned char>(core.front()))) core.erase(core.begin());
	if (core.empty()) return refuse("Give 'core': a core's name or file, as list_cores gives them.");
	const bool discard = flagOf(arguments, "discard_unsaved");
	if (session_.hasProject.get() && session_.unsaved.get() && !discard)
		return refuse("The project open now has changes that are not saved, so no other was made. Save it with save_project, or give discard_unsaved: true to let them go.");
	NewProjectViewModel::AgentRequest request;
	request.core = core;
	if (const Json *slots = arguments.find("files"))
	{
		bool read = slots->kind == Json::Kind::Object;
		for (const auto &[slot, list] : slots->members)
		{
			read = read && list.kind == Json::Kind::Array;
			for (const Json &f : list.items)
			{
				read = read && f.kind == Json::Kind::String;
				request.files.emplace_back(slot, f.text);
			}
		}
		if (!read) return refuse("'files' is an object from slots to lists of paths, such as {\"rom\": [\"game.nes\"]}.");
	}
	if (const Json *game = arguments.find("game"))
	{
		bool read = game->kind == Json::Kind::String || game->kind == Json::Kind::Array;
		if (game->kind == Json::Kind::String) request.games.push_back(game->text);
		for (const Json &g : game->items)
		{
			read = read && g.kind == Json::Kind::String;
			request.games.push_back(g.text);
		}
		if (!read) return refuse("'game' is a path, or a list of paths.");
	}
	if (const Json *given = arguments.find("settings"))
	{
		bool read = given->kind == Json::Kind::Object;
		for (const auto &[name, value] : given->members)
			read = read && value.kind != Json::Kind::Null && value.kind != Json::Kind::Array && value.kind != Json::Kind::Object;
		if (!read) return refuse("'settings' is an object from settings' names to their values.");
		request.settings = *given;
	}
	if (const Json *ids = arguments.find("firmware"))
	{
		bool read = ids->kind == Json::Kind::Object;
		for (const auto &[fid, path] : ids->members)
		{
			read = read && path.kind == Json::Kind::String;
			request.firmware.emplace_back(fid, path.text);
		}
		if (!read) return refuse("'firmware' is an object from firmware ids to paths.");
	}
	request.firmwareFolder = textOf(arguments, "firmware_folder");
	std::error_code ec;
	if (!request.firmwareFolder.empty() && !std::filesystem::is_directory(pathOf(request.firmwareFolder), ec))
		return refuse(std::string("There is no folder at '") + request.firmwareFolder + "'.");
	request.system = textOf(arguments, "system");
	newProject->completeForAgent(request, [this, id, refuse](NewProjectViewModel::AgentOutcome made) {
		if (made.missing.kind == Json::Kind::Array && !made.missing.items.empty())
		{
			Json missing = object();
			add(missing, "error", Json::string("missing_firmware"));
			add(missing, "message", Json::string(made.refusal));
			add(missing, "missing", made.missing);
			add(missing, "searched", made.searched);
			return session_.mcpAnswer(id, json::write(missing), true);
		}
		if (!made.made) return refuse(!made.refusal.empty() ? made.refusal : std::string("No project was made."));
		/* the project open now gave way to it; what it had not saved the agent said may go */
		session_.mcpAnswerOpened(id);
	});
}

void McpViewModel::luaTool(const std::string &tool, const Json &arguments, const std::function<void(const std::string &, bool)> &answer)
{
	auto refuse = [&](const std::string &why) { answer(why, true); };
	if (lua == nullptr) return refuse("Lua cannot run in this Chimera: its library could not be loaded.");
	auto trimmed = [](std::string t) {
		while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
		while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
		return t;
	};
	if (tool == "lua_functions")
	{
		std::string error;
		std::string listText;
		fromValue(lua->run("functionsList", {}, error).value_or(Value()), listText);
		Json all;
		if (!json::parse(listText, all, error) || all.kind != Json::Kind::Array) return refuse("Lua cannot run in this Chimera: its library could not be loaded.");
		const Json *libraryToken = arguments.find("library");
		const Json *searchToken = arguments.find("search");
		const bool byLibrary = libraryToken != nullptr && libraryToken->kind == Json::Kind::String;
		const bool bySearch = searchToken != nullptr && searchToken->kind == Json::Kind::String;
		const int64_t fallback = 200;
		int64_t limit = 0;
		if (!number(arguments, "limit", 1, 1000, &fallback, limit)) return refuse("'limit' must be between 1 and 1000.");
		auto lower = [](std::string t) { for (char &c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return t; };
		auto field = [](const Json &f, const char *k) { const Json *j = f.find(k); return j != nullptr ? j->text : std::string(); };
		auto flag = [](const Json &f, const char *k) { const Json *j = f.find(k); return j != nullptr && j->boolean; };
		std::vector<const Json *> matching;
		std::vector<std::string> libraries;
		for (const Json &f : all.items)
		{
			const std::string library = field(f, "library");
			if (std::find(libraries.begin(), libraries.end(), library) == libraries.end()) libraries.push_back(library);
			if (byLibrary && lower(library) != lower(libraryToken->text)) continue;
			if (bySearch && lower(library + "." + field(f, "name") + " " + field(f, "description")).find(lower(searchToken->text)) == std::string::npos) continue;
			matching.push_back(&f);
		}
		std::stable_sort(matching.begin(), matching.end(), [&](const Json *a, const Json *b) {
			const std::string la = field(*a, "library"), lb = field(*b, "library");
			return la != lb ? la < lb : field(*a, "name") < field(*b, "name");
		});
		std::sort(libraries.begin(), libraries.end());
		Json out = object(), listed, names;
		listed.kind = names.kind = Json::Kind::Array;
		for (size_t i = 0; i < matching.size() && static_cast<int64_t>(i) < limit; i++)
		{
			const Json &f = *matching[i];
			Json item = object();
			add(item, "name", Json::string(field(f, "library") + "." + field(f, "name")));
			add(item, "parameters", Json::string(field(f, "params")));
			add(item, "returns", Json::string(field(f, "returns")));
			add(item, "description", Json::string(field(f, "description")));
			if (!field(f, "example").empty()) add(item, "example", Json::string(field(f, "example")));
			if (flag(f, "unavailable")) add(item, "unavailable", Json::string("it raises an error in every core"));
			if (flag(f, "deprecated")) add(item, "deprecated", Json::boolean_(true));
			listed.items.push_back(std::move(item));
		}
		for (const std::string &l : libraries) names.items.push_back(Json::string(l));
		add(out, "total", Json::integer(static_cast<long long>(matching.size())));
		add(out, "libraries", names);
		add(out, "functions", listed);
		return answer(json::write(out), false);
	}
	if (tool == "run_lua")
	{
		const std::string code = textOf(arguments, "code");
		if (trimmed(code).empty()) return refuse("Give 'code': the Lua to run, such as \"return emu.framecount()\".");
		const std::string scriptName = trimmed(textOf(arguments, "script"));
		if (showLuaConsole) showLuaConsole();
		std::string results, error;
		double seconds = LuaBridge::kAgentSeconds;
		const Json *given = arguments.find("seconds");
		if (given != nullptr && given->kind == Json::Kind::Number) seconds = std::clamp(given->number(), 1.0, 300.0);
		/* with frames (issue 571): the code may wait for frames, the movie is played that
		 * many, and the answer comes once they are; a second a frame more, unless given */
		if (const Json *f = arguments.find("frames"); f != nullptr && f->kind == Json::Kind::Number)
		{
			const int64_t frames = std::clamp<int64_t>(static_cast<int64_t>(f->number()), 1, 600);
			if (given == nullptr) seconds = std::min(300.0, seconds + static_cast<double>(frames));
			const int64_t script = scriptName.empty()
				? lua->startForAgent(code, error, seconds)
				: lua->startInScriptForAgent(scriptName, code, error, seconds);
			if (script == 0)
			{
				Json out = object();
				add(out, "error", Json::string(error));
				add(out, "output", Json::string(lua->takeOutputForAgent()));
				return answer(json::write(out), true);
			}
			session_.mcpPlayFrames(frames, [this, script, answer](int64_t played) {
				bool ended = false;
				std::string results, failed;
				lua->finishForAgent(script, ended, results, failed);
				Json out = object();
				Json values;
				std::string why;
				if (!json::parse(results, values, why)) values.kind = Json::Kind::Array;
				add(out, "frames_played", Json::integer(std::max<int64_t>(played, 0)));
				add(out, "ended", Json::boolean_(ended));
				if (ended && failed.empty()) add(out, "results", values);
				if (!failed.empty()) add(out, "error", Json::string(failed));
				add(out, "frame", Json::integer(session_.frame.get()));
				add(out, "output", Json::string(lua->takeOutputForAgent()));
				answer(json::write(out), !failed.empty());
			});
			return;
		}
		const bool ran = scriptName.empty()
			? lua->runForAgent(code, results, error, seconds)
			: lua->runInScriptForAgent(scriptName, code, results, error, seconds);
		Json out = object();
		if (!ran)
		{
			add(out, "error", Json::string(error));
			add(out, "output", Json::string(lua->takeOutputForAgent()));
			return answer(json::write(out), true);
		}
		Json values;
		std::string why;
		if (!json::parse(results, values, why)) values.kind = Json::Kind::Array;
		add(out, "results", values);
		add(out, "output", Json::string(lua->takeOutputForAgent()));
		return answer(json::write(out), false);
	}
	if (tool == "lua_input")
	{
		if (hostInput == nullptr) return refuse("Chimera's main window cannot be asked.");
		auto readKeys = [&](const char *field, std::vector<std::string> &out) -> bool {
			const Json *list = arguments.find(field);
			if (list == nullptr || list->kind == Json::Kind::Null) return true;
			if (list->kind != Json::Kind::Array) return false;
			for (const Json &k : list->items)
			{
				if (k.kind != Json::Kind::String || trimmed(k.text).empty()) return false;
				out.push_back(k.text);
			}
			return true;
		};
		auto buttonBit = [](const std::string &name) -> int64_t {
			if (name == "left") return HostInputViewModel::kLeft;
			if (name == "middle") return HostInputViewModel::kMiddle;
			if (name == "right") return HostInputViewModel::kRight;
			if (name == "x1") return HostInputViewModel::kX1;
			if (name == "x2") return HostInputViewModel::kX2;
			return 0;
		};
		const Json *clearTok = arguments.find("clear");
		if (clearTok != nullptr && clearTok->kind != Json::Kind::Null && clearTok->kind != Json::Kind::Bool)
			return refuse("'clear' must be true or false.");
		const bool doClear = clearTok != nullptr && clearTok->boolean;
		std::vector<std::string> keysDown, keysUp, press;
		if (!readKeys("keys_down", keysDown)) return refuse("'keys_down' must be a list of non-empty key names.");
		if (!readKeys("keys_up", keysUp)) return refuse("'keys_up' must be a list of non-empty key names.");
		if (!readKeys("press", press)) return refuse("'press' must be a list of non-empty key names.");

		bool hasMouse = false;
		std::optional<int64_t> mx, my, mWheel, mWheelDelta;
		int64_t btnSet = 0, btnClear = 0, clickBit = 0;
		if (const Json *m = arguments.find("mouse"); m != nullptr && m->kind != Json::Kind::Null)
		{
			if (m->kind != Json::Kind::Object) return refuse("'mouse' must be an object.");
			hasMouse = true;
			int64_t v = 0;
			if (m->find("x") != nullptr)
			{
				if (!number(*m, "x", INT32_MIN, INT32_MAX, nullptr, v)) return refuse("'mouse.x' must be a whole number.");
				mx = v;
			}
			if (m->find("y") != nullptr)
			{
				if (!number(*m, "y", INT32_MIN, INT32_MAX, nullptr, v)) return refuse("'mouse.y' must be a whole number.");
				my = v;
			}
			if (m->find("wheel") != nullptr)
			{
				if (!number(*m, "wheel", INT32_MIN, INT32_MAX, nullptr, v)) return refuse("'mouse.wheel' must be a whole number.");
				mWheel = v;
			}
			if (m->find("wheel_delta") != nullptr)
			{
				if (!number(*m, "wheel_delta", INT32_MIN, INT32_MAX, nullptr, v)) return refuse("'mouse.wheel_delta' must be a whole number.");
				mWheelDelta = v;
			}
			if (const Json *btns = m->find("buttons"); btns != nullptr && btns->kind != Json::Kind::Null)
			{
				if (btns->kind != Json::Kind::Object) return refuse("'mouse.buttons' must be an object of button names to booleans.");
				for (const auto &[bname, bval] : btns->members)
				{
					const int64_t bit = buttonBit(bname);
					if (bit == 0 || bval.kind != Json::Kind::Bool)
						return refuse("'mouse.buttons' takes left, middle, right, x1, x2 with true or false.");
					if (bval.boolean) btnSet |= bit;
					else btnClear |= bit;
				}
			}
			if (const Json *clk = m->find("click"); clk != nullptr && clk->kind != Json::Kind::Null)
			{
				if (clk->kind != Json::Kind::String || (clickBit = buttonBit(clk->text)) == 0)
					return refuse("'mouse.click' must be one of left, middle, right, x1, x2.");
			}
		}
		const bool hasFrames = arguments.find("frames") != nullptr && arguments.find("frames")->kind != Json::Kind::Null;
		int64_t frames = 0;
		if (hasFrames)
		{
			if (!number(arguments, "frames", 1, 600, nullptr, frames)) return refuse("'frames' must be between 1 and 600.");
			if (!session_.isOpen.get()) return refuse("No project is open in Chimera.");
		}
		const int64_t defaultYields = hasFrames ? 0 : 1;
		int64_t yields = 0;
		if (!number(arguments, "yields", 0, 60, &defaultYields, yields)) return refuse("'yields' must be between 0 and 60.");

		if (doClear) hostInput->clearAgentInput();
		for (const std::string &k : keysUp) hostInput->setAgentKey(k, false);
		for (const std::string &k : keysDown) hostInput->setAgentKey(k, true);
		std::vector<std::string> tapKeys;
		for (const std::string &k : press)
		{
			if (!hostInput->hasAgentKey(k)) tapKeys.push_back(k);
			hostInput->setAgentKey(k, true);
		}
		int64_t tapButtonBit = 0;
		if (hasMouse)
		{
			if (clickBit != 0 && (btnSet & clickBit) == 0) tapButtonBit = clickBit;
			hostInput->setAgentMouse(mx, my, btnSet | clickBit, btnClear, mWheel, mWheelDelta);
		}

		auto releaseTap = [this, tapKeys, tapButtonBit]() {
			if (hostInput == nullptr) return;
			for (const std::string &k : tapKeys) hostInput->setAgentKey(k, false);
			if (tapButtonBit != 0)
				hostInput->setAgentMouse(std::nullopt, std::nullopt, 0, tapButtonBit, std::nullopt, std::nullopt);
		};
		auto buildAnswer = [this](bool withFrames, int64_t framesPlayed, int64_t yieldsRun) -> std::string {
			Json out = object();
			Json keys;
			keys.kind = Json::Kind::Array;
			for (const std::string &k : hostInput->effectiveKeys()) keys.items.push_back(Json::string(k));
			add(out, "keys", std::move(keys));
			const int64_t b = hostInput->effectiveMouseButtons();
			Json mouse = object();
			add(mouse, "x", Json::integer(hostInput->effectiveMouseX()));
			add(mouse, "y", Json::integer(hostInput->effectiveMouseY()));
			add(mouse, "left", Json::boolean_((b & HostInputViewModel::kLeft) != 0));
			add(mouse, "middle", Json::boolean_((b & HostInputViewModel::kMiddle) != 0));
			add(mouse, "right", Json::boolean_((b & HostInputViewModel::kRight) != 0));
			add(mouse, "x1", Json::boolean_((b & HostInputViewModel::kX1) != 0));
			add(mouse, "x2", Json::boolean_((b & HostInputViewModel::kX2) != 0));
			add(mouse, "wheel", Json::integer(hostInput->effectiveMouseWheel()));
			add(mouse, "agent_active", Json::boolean_(hostInput->agentMouseActive()));
			add(out, "mouse", std::move(mouse));
			if (session_.isOpen.get()) add(out, "frame", Json::integer(session_.frame.get()));
			if (withFrames) add(out, "frames_played", Json::integer(framesPlayed));
			if (yieldsRun > 0) add(out, "yields_run", Json::integer(yieldsRun));
			add(out, "output", Json::string(lua->takeOutputForAgent()));
			return json::write(out);
		};
		if (hasFrames)
		{
			session_.mcpPlayFrames(frames, [releaseTap, buildAnswer, answer](int64_t played) {
				releaseTap();
				answer(buildAnswer(true, std::max<int64_t>(played, 0), 0), false);
			});
			return;
		}
		int64_t totalYields = 0;
		for (int64_t i = 0; i < yields; i++)
		{
			lua->yieldTurnForAgent();
			totalYields++;
		}
		if (!tapKeys.empty() || tapButtonBit != 0)
		{
			releaseTap();
			if (yields > 0)
			{
				lua->yieldTurnForAgent();
				totalYields++;
			}
		}
		return answer(buildAnswer(false, 0, totalYields), false);
	}
	if (tool == "lua_console")
	{
		const int64_t usual = 200, oldest = 0;
		int64_t since = 0, limit = 0;
		if (!number(arguments, "limit", 1, 1000, &usual, limit)) return refuse("'limit' must be between 1 and 1000.");
		/* a line before the oldest kept is the oldest kept */
		if (!number(arguments, "since", 0, INT64_MAX, &oldest, since)) since = 0;
		return answer(lua->consoleForAgent(since, limit), false);
	}
	if (tool == "lua_scripts") return answer(lua->scriptsForAgent(), false);
	/* lua_script */
	const std::string path = textOf(arguments, "path");
	if (trimmed(path).empty()) return refuse("Give 'path': the .lua file to run.");
	const bool stop = flagOf(arguments, "stop");
	std::error_code ec;
	if (!stop && !std::filesystem::is_regular_file(pathOf(path), ec)) return refuse(std::string("There is no file at '") + path + "'.");
	if (showLuaConsole) showLuaConsole();
	std::string failed;
	const bool running = lua->scriptForAgent(path, stop, &failed);
	Json out = object();
	add(out, "script", Json::string(path));
	add(out, "running", Json::boolean_(running));
	if (!running && !stop && !failed.empty()) add(out, "error", Json::string(failed));
	add(out, "output", Json::string(lua->takeOutputForAgent()));
	answer(json::write(out), false);
}

void McpViewModel::showAgentShapes()
{
	if (overlay == nullptr) return;
	std::string list = "[";
	for (const std::vector<std::string> *part : {&agentKept_, &agentFrame_})
		for (const std::string &shape : *part) list += (list.size() > 1 ? "," : "") + shape;
	overlay->agentShapes.set(list + "]");
}

std::string McpViewModel::draw(const Json &step)
{
	/* the most kept at once: a bot that keeps a shape every frame loses its oldest */
	constexpr size_t kMostKept = 10000;
	if (flagOf(step, "clear"))
	{
		agentKept_.clear();
		agentFrame_.clear();
	}
	const int64_t none = -1;
	int64_t frame = -1;
	number(step, "frame", -1, INT64_MAX, &none, frame);
	/* shapes of a frame the machine has left are gone */
	if (frame != agentFrameAt_) agentFrame_.clear();
	agentFrameAt_ = frame;
	const bool keep = flagOf(step, "keep");
	size_t drawn = 0, dropped = 0;
	if (const Json *shapes = step.find("shapes"))
		for (const Json &shape : shapes->items)
		{
			(keep ? agentKept_ : agentFrame_).push_back(json::write(shape));
			drawn++;
		}
	for (std::vector<std::string> *part : {&agentKept_, &agentFrame_})
		if (part->size() > kMostKept)
		{
			dropped += part->size() - kMostKept;
			part->erase(part->begin(), part->begin() + static_cast<std::ptrdiff_t>(part->size() - kMostKept));
		}
	showAgentShapes();
	Json out = object();
	add(out, "drawn", Json::integer(static_cast<long long>(drawn)));
	add(out, "kept", Json::integer(static_cast<long long>(agentKept_.size())));
	add(out, "this_frame", Json::integer(static_cast<long long>(agentFrame_.size())));
	add(out, "frame", Json::integer(frame));
	if (dropped > 0) add(out, "dropped_oldest", Json::integer(static_cast<long long>(dropped)));
	return json::write(out);
}

void McpViewModel::answerAfter(std::function<void()> then)
{
	/* after the jobs the window's last commands queued for the machine, and what they told the window */
	session_.onMachine([this, then](ce_session *) { later(then); });
}

void McpViewModel::host(uint64_t id, const std::string &tool, const std::string &argumentsJson)
{
	auto answer = [this, id](const std::string &text, bool refused) { session_.mcpAnswer(id, text, refused); };
	auto refuse = [&](const std::string &why) { answer(why, true); };
	const bool movie = session_.hasProject.get() && session_.isOpen.get();
	const int64_t length = roll_.frameCount.get();
	/* nobody waits for it any more (the agent's program cancelled it, or went)
	 * before the window got to it: not run (issue 808) */
	if (ce_mcp_cancelled(id) == 1) return refuse(""); /* the engine words it, for the log */
	auto done = [&](Json facts) {
		/* a step that changed the movie's length says so, and that it is unsaved now (issue 571) */
		if (roll_.frameCount.get() != length) add(facts, "movie_length_before", Json::integer(length));
		add(facts, "movie_length", Json::integer(roll_.frameCount.get()));
		add(facts, "unsaved_changes", Json::boolean_(true));
		answer(json::write(facts), false);
	};
	/* before the agent's first change: a branch of the movie as it is now */
	if (tool == "keep_work")
	{
		if (!session_.hasProject.get()) return answer("no project is open, so there is no work to keep", false);
		if (!session_.isOpen.get()) return refuse("TAStudio is not open, so a branch could not be saved");
		std::string error;
		Value made = branches_.run("create", {tr("mcp.branch_before_agent", {localNow("%Y-%m-%d %H:%M")})}, error).value_or(Value());
		int64_t at = -1;
		if (!fromValue(made, at)) return refuse(std::string("a branch could not be saved: ") + error);
		return answer(std::string("branch ") + std::to_string(at + 1), false);
	}
	Json arguments;
	std::string error;
	if (!json::parse(argumentsJson, arguments, error) || arguments.kind != Json::Kind::Object) return refuse("The arguments are not a JSON object.");

	/* the tools of the main window: they need no project, or only the project as a file */
	if (tool == "server_info") return serverInfo ? answer(serverInfo(), false) : refuse("Chimera's main window cannot be asked.");
	/* the picture as the window shows it: the engine handed it here (layers with_lua) */
	if (tool == "screenshot")
	{
		if (shownPicture) return shownPicture(id);
		return session_.mcpAnswerPicture(id, {}, {});
	}
	if (tool == "pause" || tool == "resume")
	{
		if (!session_.isOpen.get()) return refuse("No project is open in Chimera.");
		session_.run(tool == "pause" ? "pause" : "play", {}, error);
		return session_.mcpAnswerRunState(id);
	}
	if (tool == "save_project")
	{
		if (!session_.hasProject.get()) return refuse("No project is open in Chimera.");
		namespace fs = std::filesystem;
		const std::string own = session_.projectPath.get();
		std::string path, asked = textOf(arguments, "path");
		while (!asked.empty() && std::isspace(static_cast<unsigned char>(asked.back()))) asked.pop_back();
		while (!asked.empty() && std::isspace(static_cast<unsigned char>(asked.front()))) asked.erase(asked.begin());
		std::error_code ec;
		if (!asked.empty())
		{
			const std::string ext = ".chimeraProject";
			auto lower = [](std::string t) { for (char &c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return t; };
			if (asked.size() < ext.size() || lower(asked.substr(asked.size() - ext.size())) != lower(ext)) asked += ext;
			const fs::path p(asked);
			path = fs::absolute(p.is_absolute() ? p : fs::path(projectsFolder ? projectsFolder() : std::string()) / p, ec).lexically_normal().string();
		}
		else if (!own.empty() && fs::exists(own, ec))
			path = own;
		else
			return refuse("This project has not been saved yet: give 'path'.");
		if (!flagOf(arguments, "overwrite") && path != own && fs::exists(path, ec))
			return refuse(std::string("A file is already at '") + path + "', so the project was not saved. Give overwrite: true to replace it.");
		const fs::path folder = fs::path(path).parent_path();
		if (!folder.empty() && !fs::is_directory(folder, ec)) return refuse(std::string("The folder '") + folder.string() + "' does not exist, so the project was not saved.");
		session_.run("saveProject", {path}, error);
		return answerAfter([this, answer, path] {
			if (session_.projectPath.get() != path || session_.unsaved.get())
				return answer(std::string("The project was not saved: ") + session_.status.get(), true);
			Json saved = object();
			add(saved, "saved", Json::string(path));
			add(saved, "movie_length", Json::integer(roll_.frameCount.get()));
			add(saved, "unsaved_changes", Json::boolean_(session_.unsaved.get()));
			answer(json::write(saved), false);
		});
	}
	if (tool == "close_tastudio")
	{
		if (!session_.hasProject.get()) return refuse("No project is open in Chimera.");
		const bool lost = session_.unsaved.get();
		if (lost && !flagOf(arguments, "discard_unsaved"))
			return refuse("The project has changes that are not saved, so it was not closed. Save it with save_project, or give discard_unsaved: true to close it without them.");
		session_.run("close", {}, error);
		return answerAfter([this, answer, lost] {
			Json closed = object();
			add(closed, "closed", Json::boolean_(!session_.hasProject.get()));
			add(closed, "machine_open", Json::boolean_(session_.isOpen.get()));
			if (lost) add(closed, "note", Json::string("The changes that were not saved are lost."));
			answer(json::write(closed), false);
		});
	}
	if (tool == "create_project") return createProject(id, arguments);
	/* drawing over the picture (issue 731), with a project open or not */
	if (tool == "draw")
	{
		if (overlay == nullptr) return refuse("Chimera's main window cannot be asked.");
		return answer(draw(arguments), false);
	}
	if (tool == "lua_functions" || tool == "run_lua" || tool == "lua_input" || tool == "lua_script" || tool == "lua_console" || tool == "lua_scripts")
		return luaTool(tool, arguments, answer);
	if (!movie) return refuse("No project is open in Chimera.");

	if (tool == "list_markers")
	{
		Json list;
		list.kind = Json::Kind::Array;
		if (RowModel *rows = rowsOf(roll_, "markers"))
			for (int64_t i = 0; i < rows->rowCount(); i++)
			{
				int64_t frame = 0;
				std::string text;
				bool permanent = false;
				fromValue(rows->cell(i, 0), frame);
				fromValue(rows->cell(i, 1), text);
				fromValue(rows->cell(i, 3), permanent);
				Json m = object();
				add(m, "frame", Json::integer(frame));
				add(m, "text", Json::string(text));
				/* every movie has three of its own (the run's start, its last input, its end) */
				add(m, "placed_by_user", Json::boolean_(!permanent));
				list.items.push_back(std::move(m));
			}
		Json out = object();
		add(out, "markers", std::move(list));
		return answer(json::write(out), false);
	}
	if (tool == "list_branches")
	{
		Json list;
		list.kind = Json::Kind::Array;
		if (RowModel *rows = rowsOf(branches_, "branches"))
			for (int64_t i = 0; i < rows->rowCount(); i++)
			{
				std::string name, time;
				int64_t frame = 0;
				fromValue(rows->cell(i, 0), name);
				fromValue(rows->cell(i, 1), frame);
				fromValue(rows->cell(i, 2), time);
				Json b = object();
				/* numbered as the Branches box numbers them, from 1 */
				add(b, "number", Json::integer(i + 1));
				add(b, "frame", Json::integer(frame));
				add(b, "taken", Json::string(time));
				add(b, "note", Json::string(name));
				add(b, "current", Json::boolean_(branches_.current.get() == i));
				list.items.push_back(std::move(b));
			}
		Json out = object();
		add(out, "branches", std::move(list));
		return answer(json::write(out), false);
	}
	/* the engine has checked these against the movie and the controls: a plain step, with its name for the undo history */
	const std::string label = textOf(arguments, "label").empty() ? tr("mcp.agent") : textOf(arguments, "label");
	if (tool == "set_input")
	{
		int64_t frame = 0;
		const Json *entries = arguments.find("entries");
		bool good = number(arguments, "frame", 0, INT32_MAX - kMostFrames, nullptr, frame) && entries != nullptr &&
			entries->kind == Json::Kind::Array && !entries->items.empty();
		std::string lines;
		if (good)
			for (const Json &e : entries->items)
			{
				if (e.kind != Json::Kind::String) good = false;
				lines += (lines.empty() && &e == &entries->items.front() ? "" : "\n") + e.text;
			}
		if (!good || !roll_.run("agentLines", {frame, lines, label}, error)) return refuse("The step to apply is not one the engine makes.");
		Json facts = object();
		add(facts, "frame", Json::integer(frame));
		add(facts, "count", Json::integer(static_cast<int64_t>(entries->items.size())));
		return done(std::move(facts));
	}
	if (tool == "insert_frames")
	{
		int64_t frame = 0, count = 0;
		if (!number(arguments, "frame", 0, length, nullptr, frame) || !number(arguments, "count", 1, kMostFrames, nullptr, count) ||
			!roll_.run("agentInsert", {frame, count, label}, error))
			return refuse("The step to apply is not one the engine makes.");
		Json facts = object();
		add(facts, "frame", Json::integer(frame));
		add(facts, "inserted", Json::integer(count));
		return done(std::move(facts));
	}
	if (tool == "delete_frames")
	{
		int64_t frame = 0, count = 0;
		if (!number(arguments, "frame", 0, std::max<int64_t>(0, length - 1), nullptr, frame) ||
			!number(arguments, "count", 1, std::max<int64_t>(1, length - frame), nullptr, count) || !roll_.run("agentDelete", {frame, count, label}, error))
			return refuse("The step to apply is not one the engine makes.");
		Json facts = object();
		add(facts, "frame", Json::integer(frame));
		add(facts, "deleted", Json::integer(count));
		return done(std::move(facts));
	}
	if (tool == "undo")
	{
		if (!roll_.canUndo.get()) return refuse("There is nothing to undo.");
		roll_.run("undo", {}, error);
		Json facts = object();
		add(facts, "undone", Json::boolean_(true));
		return done(std::move(facts));
	}
	if (tool == "add_marker")
	{
		int64_t frame = 0;
		if (!number(arguments, "frame", 0, INT32_MAX - 1, nullptr, frame)) return refuse("'frame' must be a frame number, 0 or more.");
		const std::string text = textOf(arguments, "text");
		roll_.run("addMarker", {frame, text}, error);
		Json facts = object();
		add(facts, "frame", Json::integer(frame));
		add(facts, "text", Json::string(text));
		return answer(json::write(facts), false);
	}
	if (tool == "snapshot")
	{
		Value made = session_.run("saveCoreState", {}, error).value_or(Value());
		std::string kept;
		if (!fromValue(made, kept) || kept.empty()) return refuse(error);
		Json out = object();
		add(out, "id", Json::string(kept));
		add(out, "frame", Json::integer(session_.frame.get()));
		return answer(json::write(out), false);
	}
	if (tool == "restore")
	{
		if (!session_.run("loadCoreState", {textOf(arguments, "id")}, error)) return refuse(error);
		return answerAfter([this, answer] {
			Json out = object();
			add(out, "frame", Json::integer(session_.frame.get()));
			answer(json::write(out), false);
		});
	}
	if (tool == "seek")
	{
		int64_t frame = 0;
		const bool extend = flagOf(arguments, "extend");
		if (!number(arguments, "frame", 0, extend ? length + kMostFrames : length, nullptr, frame))
			return refuse(std::string("'frame' must be between 0 and the movie's length, ") + std::to_string(length) + ".");
		if (frame > length)
		{
			/* empty frames up to it first, one step (issue 571) */
			if (!roll_.run("agentInsert", {length, frame - length, label}, error)) return refuse("The step to apply is not one the engine makes.");
			return session_.mcpSeek(id, frame, length);
		}
		if (session_.frame.get() == frame && !session_.running.get())
		{
			Json at = object();
			add(at, "frame", Json::integer(frame));
			return answer(json::write(at), false);
		}
		return session_.mcpSeek(id, frame);
	}
	if (tool == "diff_memory")
	{
		int64_t frameA = 0, frameB = 0;
		if (!number(arguments, "frame_a", 0, length, nullptr, frameA) || !number(arguments, "frame_b", 0, length, nullptr, frameB))
			return refuse(std::string("'frame' must be between 0 and the movie's length, ") + std::to_string(length) + ".");
		return session_.mcpDiffMemory(id, frameA, frameB, argumentsJson);
	}
	if (tool == "search_steps")
	{
		/* each step's frame here; the rest of it is the engine's search_filter's to read */
		const Json *list = arguments.find("steps");
		std::vector<std::pair<int64_t, std::string>> steps;
		for (const Json &step : list != nullptr && list->kind == Json::Kind::Array ? list->items : std::vector<Json>{})
		{
			int64_t frame = 0;
			if (!number(step, "frame", 0, length, nullptr, frame)) return refuse(std::string("'frame' must be between 0 and the movie's length, ") + std::to_string(length) + ".");
			Json filter = object();
			for (const auto &[name, value] : step.members)
				if (name != "frame") filter.members.emplace_back(name, value);
			steps.emplace_back(frame, json::write(filter));
		}
		if (steps.empty()) return refuse("The step to apply is not one the engine makes.");
		return session_.mcpSearchSteps(id, std::move(steps));
	}
	if (tool == "advance_until")
	{
		const int64_t usual = 600;
		int64_t most = 0;
		if (!number(arguments, "max_frames", 1, kMostFrames, &usual, most))
			return refuse(std::string("'max_frames' must be between 1 and ") + std::to_string(kMostFrames) + ".");
		return session_.mcpPlayUntil(id, argumentsJson, most);
	}
	if (tool == "capture_series")
	{
		const Json *list = arguments.find("frames");
		std::vector<int64_t> frames;
		if (list != nullptr && list->kind == Json::Kind::Array)
			for (const Json &f : list->items)
			{
				if (f.kind != Json::Kind::Number) { frames.clear(); break; }
				frames.push_back(static_cast<int64_t>(f.number()));
			}
		if (frames.empty()) return refuse("The step to apply is not one the engine makes.");
		/* frames past the movie's end added first, empty and in one step, so that playing reaches every one */
		const int64_t last = *std::max_element(frames.begin(), frames.end());
		if (last > length) roll_.run("agentInsert", {length, last - length, label}, error);
		return session_.mcpPictures(id, frames);
	}
	if (tool == "save_branch")
	{
		Value made = branches_.run("create", {textOf(arguments, "note")}, error).value_or(Value());
		int64_t at = -1;
		if (!fromValue(made, at)) return refuse(std::string("a branch could not be saved: ") + error);
		Json out = object();
		add(out, "number", Json::integer(at + 1));
		return answer(json::write(out), false);
	}
	if (tool == "load_branch")
	{
		const int64_t count = branches_.count.get();
		int64_t n = 0;
		if (!number(arguments, "number", 1, count, nullptr, n))
			return refuse(count == 0 ? std::string("The project has no branches.") : (std::string("'number' must be between 1 and ") + std::to_string(count) + ", the branches list_branches gives."));
		if (!branches_.run("load", {n - 1}, error)) return refuse(std::string("The branch was not loaded: ") + error);
		return answerAfter([this, answer, n, length] {
			Json out = object();
			add(out, "number", Json::integer(n));
			add(out, "frame", Json::integer(session_.frame.get()));
			add(out, "movie_length_before", Json::integer(length));
			add(out, "movie_length", Json::integer(roll_.frameCount.get()));
			answer(json::write(out), false);
		});
	}
	refuse(std::string("Chimera does not run the tool '") + tool + "' yet.");
}

} // namespace chimera::vm
